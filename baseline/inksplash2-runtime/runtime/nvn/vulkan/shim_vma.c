// TotK: dedicated-allocation stand-in for the VMA calls the LASRecomp Vulkan backend makes (shim/vma/vk_mem_alloc.h).
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <vma/vk_mem_alloc.h>

struct VmaAllocator_T {
    VkDevice dev; VkPhysicalDevice phys; VkPhysicalDeviceMemoryProperties mp; uint64_t vram_cap; uint32_t vram_heap;
    bool budget;                   // no LARECOMP_VRAM_CAP_MB: the limit follows the system's budget (VK_EXT_memory_budget)
    _Atomic uint64_t budget_cap;   // that limit, in terms of our own live bytes (heap_bytes), refreshed by budget_limit()
    _Atomic uint64_t budget_at_ms;
    uint64_t att_extra;            // render targets may go this far past the limit (they take part of the margin)
};
struct Block;
struct VmaAllocation_T { VkDeviceMemory mem; void *mapped; uint32_t type; VkDeviceSize size; uint32_t tag;
                         struct Block *blk; VkDeviceSize off, held; bool dirty, att_sys; };   // (blk: a part of a shared block, below)
// Live bytes per caller tag (Deck d16 2026-10-16: 3 GB asked for in a 1 GB VRAM carve-out; which kind of image holds it?).
// The caller sets vma_shim_tag around a create (textures.c: 1 ASTC decoded to RGBA8, 2 other texture images, 3 block shadows).
_Thread_local int vma_shim_tag;
static _Atomic uint64_t tag_bytes[8];
static _Atomic uint32_t tag_count[8];
uint64_t vma_shim_tag_bytes(int tag, uint32_t *count) { if (count) *count = tag_count[tag & 7]; return tag_bytes[tag & 7]; }
// Images a pass can draw to that ended up in system memory: the GPU then draws across PCIe (session of 2026-12-23, VRAM shared with a
// screen share: ~30 fps in matches, ~20 ms of GPU wait per frame). They get VRAM first, compressed textures go to the other heap.
static _Thread_local bool want_tex;   // (vmaCreateImage) any other image
static _Thread_local bool want_att;   // (vmaCreateImage) the image being created is one
static _Atomic uint64_t att_sys_bytes;
uint64_t vma_shim_att_sys(void) { return att_sys_bytes; }
VkDeviceSize vma_shim_size(VmaAllocation al) { return al ? al->size : 0; }
// live bytes / allocations per memory heap (device.c vk_mem_report, LARECOMP_MEMREPORT_AT)
static _Atomic uint64_t heap_bytes[VK_MAX_MEMORY_HEAPS];
static _Atomic uint32_t heap_count[VK_MAX_MEMORY_HEAPS];
// Live bytes of GPU-only memory outside VRAM: images (and buffers) the VRAM limit sent to the other heap.
static _Atomic uint64_t spill_bytes, last_limit;
static _Atomic bool spill_counted;
static bool is_spill(VmaAllocator a, uint32_t type) {
    return a->vram_cap && a->mp.memoryTypes[type].heapIndex != a->vram_heap && !(a->mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
}
uint64_t vma_shim_spill(uint64_t *limit, bool *counted) { *limit = last_limit; *counted = spill_counted; return spill_bytes; }   // (device.c "[vram]" line)
// NVIDIA's Windows driver counts that memory as VRAM use all the same (RTX 3070 8 GB, log of 2026-12-25: 4.1 GB sent away, the
// process usage did not move; usage - ours - spilled stayed at 0.8 GB for 8 min). Read as "the others take more", every image
// sent away lowered our limit by its size and sent the next ones after it: 5.6 GB of images in VRAM at first, 2.2 GB at the end
// with the same scene, the GPU drawing the rest across PCIe, then the other heap full and the game stopped. What the usage
// grew by since nothing was spilled, up to the spilled bytes, is ours: returned here, to be taken off the usage. Linux drivers do not count
// it (checked: 512 MB of that type, usage unchanged). LARECOMP_VRAM_SPILL_FIX=0: off; LARECOMP_VRAM_SPILL_SIM=1: Linux
// behaves like that driver (tests).
static uint64_t spill_in_usage(uint64_t *u, uint64_t ours) {
    static int fix = -1, sim;
    if (fix < 0) {
        const char *e = getenv("LARECOMP_VRAM_SPILL_SIM"), *f = getenv("LARECOMP_VRAM_SPILL_FIX");
        sim = e && atoi(e);
#ifdef _WIN32
        fix = !(f && !atoi(f));
#else
        fix = sim && !(f && !atoi(f));
#endif
    }
    uint64_t s = spill_bytes;
    if (sim) *u += s;
    static uint64_t base;   // the others' part (driver, pipelines) while nothing was spilled
    uint64_t others = *u > ours ? *u - ours : 0, grown;
    if (!s) base = others;
    grown = others > base ? others - base : 0;
    if (!fix || s < (128ull << 20) || grown < s / 2) return 0;
    if (!atomic_exchange(&spill_counted, true))
        fprintf(stderr, "[vma] this driver counts images in system memory as VRAM use (%llu MB there, usage up by %llu MB): left out of the limit\n",
                (unsigned long long)(s >> 20), (unsigned long long)(grown >> 20));
    return grown < s ? grown : s;
}
uint32_t vma_shim_heaps(VmaAllocator a, uint64_t *bytes, uint32_t *count, uint64_t *size, uint32_t *flags) {
    for (uint32_t h = 0; h < a->mp.memoryHeapCount; h++) {
        bytes[h] = heap_bytes[h]; count[h] = heap_count[h];
        size[h] = a->mp.memoryHeaps[h].size; flags[h] = a->mp.memoryHeaps[h].flags;
    }
    return a->mp.memoryHeapCount;
}

VkResult vmaCreateAllocator(const VmaAllocatorCreateInfo *ci, VmaAllocator *out) {
    VmaAllocator a = calloc(1, sizeof *a);
    a->dev = ci->device;
    vkGetPhysicalDeviceMemoryProperties(ci->physicalDevice, &a->mp);
    // VRAM cap on an integrated GPU (Steam Deck: a 1 GB carve-out of the shared RAM). amdgpu does not fail a VRAM allocation
    // when the carve-out is full: it evicts other buffers (ours and the compositor's) to GTT and moves them back at later
    // submits. Deck v2 log (2026-10-16): VRAM 1016/1024 MB, then a 6 s stall inside vkQueueSubmit2 with the whole Deck lagging.
    // There VRAM is the same memory as GTT, so past the cap allocations simply take the other heap's types.
    // LARECOMP_VRAM_CAP_MB=<MB> (0 = no cap); default on an integrated GPU: the device-local heap minus 384 MB, at least half of it;
    // on a discrete GPU 56 % of the heap.
    VkPhysicalDeviceProperties pp;
    vkGetPhysicalDeviceProperties(ci->physicalDevice, &pp);
    for (uint32_t h = 0; h < a->mp.memoryHeapCount; h++)
        if ((a->mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) &&
            (!a->vram_cap || a->mp.memoryHeaps[h].size > a->mp.memoryHeaps[a->vram_heap].size))
            a->vram_heap = h, a->vram_cap = 1;
    uint64_t hs = a->vram_cap ? a->mp.memoryHeaps[a->vram_heap].size : 0, cap = 0;
    a->phys = ci->physicalDevice;
    fprintf(stderr, "[vma] the driver allows %u memory allocations\n", pp.limits.maxMemoryAllocationCount);
    const char *e = getenv("LARECOMP_VRAM_CAP_MB");
    if (e) cap = strtoull(e, NULL, 0) << 20;
    else if (pp.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU && hs) cap = hs - (hs / 2 < (384ull << 20) ? hs / 2 : 384ull << 20);
    else if (hs) {
        // Discrete GPU: left uncapped the game fills VRAM (textures it keeps alive) until the NVIDIA driver fails (a hang on
        // Linux, an access violation inside vkQueueSubmit on Windows: tester log 2026-11-27, usage 7.3 GB > budget 7.2 GB).
        // The limit follows what the system gives this process (VK_EXT_memory_budget: VRAM minus what the desktop and the
        // other programs use, updated as they change), minus a margin for the driver; 56 % of VRAM without that extension.
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties(a->phys, NULL, &n, NULL);
        VkExtensionProperties *ex = calloc(n ? n : 1, sizeof *ex);
        vkEnumerateDeviceExtensionProperties(a->phys, NULL, &n, ex);
        for (uint32_t i = 0; i < n; i++) if (!strcmp(ex[i].extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) a->budget = true;
        free(ex);
        cap = a->budget ? ~0ull : hs / 100 * 56;
    }
    a->vram_cap = cap;
    if (a->budget) fprintf(stderr, "[vma] VRAM limit: the system's budget for this process (VK_EXT_memory_budget) minus a margin; LARECOMP_VRAM_CAP_MB=<MB> to fix it\n");
    else if (cap) fprintf(stderr, "[vma] VRAM cap %llu MB of the %llu MB device-local heap %u (LARECOMP_VRAM_CAP_MB): allocations past it go to the other heap\n",
                     (unsigned long long)(cap >> 20), (unsigned long long)(hs >> 20), a->vram_heap);
    *out = a;
    return VK_SUCCESS;
}

// best memory type: all `need` flags, as many `want` flags as possible, fewest unwanted flags
static int pick_type(VmaAllocator a, uint32_t bits, VkMemoryPropertyFlags need, VkMemoryPropertyFlags want) {
    int best = -1, best_score = -1000;
    for (uint32_t i = 0; i < a->mp.memoryTypeCount; i++) {
        if (!(bits & (1u << i))) continue;
        VkMemoryPropertyFlags f = a->mp.memoryTypes[i].propertyFlags;
        if ((f & need) != need) continue;
        int score = __builtin_popcount(f & want) * 4 - __builtin_popcount(f & ~(need | want));
        if (score > best_score) best_score = score, best = (int)i;
    }
    return best;
}

static uint64_t now_ms(void) { struct timespec ts; timespec_get(&ts, TIME_UTC); return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }
// The VRAM limit in terms of our live bytes. Budget mode: re-read the budget at most every 250 ms; allowed = what we hold now
// + (budget - process usage - margin), margin = max(512 MB, 8 % of the heap) for the driver's own allocations.
static uint64_t vram_limit(VmaAllocator a) {
    if (!a->budget) return a->vram_cap;
    uint64_t t = now_ms();
    if (a->budget_cap && t - a->budget_at_ms < 250) return a->budget_cap;
    a->budget_at_ms = t;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT bud = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 mp = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, .pNext = &bud};
    vkGetPhysicalDeviceMemoryProperties2(a->phys, &mp);
    static int64_t fake = -1;   // LARECOMP_VRAM_BUDGET_MB=<MB>: as if the system gave only that (tests of a crowded GPU)
    if (fake < 0) { const char *e = getenv("LARECOMP_VRAM_BUDGET_MB"); fake = e ? atoll(e) << 20 : 0; }
    if (fake && bud.heapBudget[a->vram_heap] > (uint64_t)fake) bud.heapBudget[a->vram_heap] = (uint64_t)fake;
    uint64_t hs = a->mp.memoryHeaps[a->vram_heap].size, b = bud.heapBudget[a->vram_heap], u = bud.heapUsage[a->vram_heap];
    uint64_t margin = hs / 100 * 8 > (512ull << 20) ? hs / 100 * 8 : 512ull << 20, ours = heap_bytes[a->vram_heap];
    uint64_t mine = spill_in_usage(&u, ours);   // (may raise u: tests)
    u -= mine;
    uint64_t cap = b == 0 ? hs / 100 * 56 : b > u + margin ? ours + (b - u - margin) : (ours > (u + margin - b) ? ours - (u + margin - b) : 0);
    static int logged;
    if (!logged++) fprintf(stderr, "[vma] VRAM budget %llu MB (heap %llu MB), process usage %llu MB: limit for our allocations %llu MB\n",
                           (unsigned long long)(b >> 20), (unsigned long long)(hs >> 20), (unsigned long long)(u >> 20),
                           (unsigned long long)(cap >> 20));
    a->att_extra = b ? margin - (192ull << 20) : 0;
    a->budget_cap = last_limit = cap ? cap : 1;
    return a->budget_cap;
}

static bool over_limit(VmaAllocator a, uint64_t size) {
    if (!a->vram_cap) return false;
    uint64_t lim = vram_limit(a);
    if (want_att) lim += a->att_extra;
    else if (want_tex && a->budget) lim = lim > (256ull << 20) ? lim - (256ull << 20) : 0;   // (textures stop earlier: room for the targets)
    return heap_bytes[a->vram_heap] + size > lim;
}
bool vma_shim_in_sys(VmaAllocation al) { return al && al->att_sys; }
bool vma_shim_room(VmaAllocator a, uint64_t size) { return !a->vram_cap || heap_bytes[a->vram_heap] + size + (64ull << 20) <= vram_limit(a) + a->att_extra; }
bool vma_shim_tight(VmaAllocator a) { return a->budget && heap_bytes[a->vram_heap] + (64ull << 20) > vram_limit(a); }

static VkResult alloc_for(VmaAllocator a, VkMemoryRequirements req, const VmaAllocationCreateInfo *ai, VmaAllocation *out,
                          VmaAllocationInfo *info) {
    bool host = ai->flags & (VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                             VMA_ALLOCATION_CREATE_MAPPED_BIT);
    VkMemoryPropertyFlags need = ai->requiredFlags, want = ai->preferredFlags;
    if (host) need |= VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (ai->flags & VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT) want |= VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    else if (ai->usage != VMA_MEMORY_USAGE_AUTO_PREFER_HOST) want |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    // A full memory heap fails the allocation of its best type (a Steam Deck has a 1 GB VRAM carve-out next to ~8 GB of GTT): the
    // next best type of the same request is tried before giving up (`need` flags stay required, so the alias mirror's
    // DEVICE_LOCAL buffer still fails cleanly and exec.c falls back).
    uint32_t bits = req.memoryTypeBits, spill_back = 0;   // spill_back: the VRAM types, when the limit sent us elsewhere
    VkMemoryPropertyFlags want0 = want;
    if (!(need & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) && over_limit(a, req.size)) {
        uint32_t other = 0;
        for (uint32_t i = 0; i < a->mp.memoryTypeCount; i++)
            if (a->mp.memoryTypes[i].heapIndex != a->vram_heap) other |= 1u << i;
        if (bits & other) {
            static int logged;
            if (!logged++) fprintf(stderr, "[vma] VRAM limit reached (%llu MB in use): further allocations in the other heap\n",
                                   (unsigned long long)(heap_bytes[a->vram_heap] >> 20));
            spill_back = bits & ~other;
            bits &= other;
            want &= ~VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        }
    }
    VkResult r;
    VmaAllocation al = NULL;
    int t;
    for (bool first = true;; first = false) {
        t = pick_type(a, bits, need, want);
        if (first) {   // (first try only: a retry keeps every required flag)
            if (t < 0 && host) t = pick_type(a, bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, want);
            if (t < 0) t = pick_type(a, bits, 0, want);
        }
        if (t < 0) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        VkMemoryAllocateInfo mi = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = (uint32_t)t};
        al = calloc(1, sizeof *al);
        r = vkAllocateMemory(a->dev, &mi, NULL, &al->mem);
        if (r == VK_SUCCESS) break;
        free(al);
        if (r != VK_ERROR_OUT_OF_DEVICE_MEMORY && r != VK_ERROR_OUT_OF_HOST_MEMORY) return r;
        {   // (the Deck's VRAM carve-out is 1-4 GB: the log shows when a heap filled and allocations moved to the next type)
            static int logged;
            if (logged++ < 8)
                fprintf(stderr, "[vma] memory type %d (heap %u, %llu MB in use) full for %llu KB: trying the next type\n", t,
                        a->mp.memoryTypes[t].heapIndex, (unsigned long long)(heap_bytes[a->mp.memoryTypes[t].heapIndex] >> 20),
                        (unsigned long long)(req.size >> 10));
        }
        bits &= ~(1u << t);
        if (!bits && spill_back) {
            // The other heap is full too (2026-12-06, AMD RX 7900 GRE on Windows: system memory for the GPU refused past
            // 3.5 GB while 4+ GB of the 16 GB of VRAM were still free; the game stopped on a fatal image creation): our limit
            // is a preference, the real end is the driver's, so back to VRAM past the limit.
            static int logged;
            if (logged++ < 4)
                fprintf(stderr, "[vma] other heap full for %llu KB: back to VRAM past our limit (%llu MB in use there)\n",
                        (unsigned long long)(req.size >> 10), (unsigned long long)(heap_bytes[a->vram_heap] >> 20));
            bits = spill_back;
            spill_back = 0;
            want = want0;
        }
        if (!bits) return r;
    }
    al->type = (uint32_t)t; al->size = req.size; al->tag = (uint32_t)vma_shim_tag & 7;
    tag_bytes[al->tag] += req.size; tag_count[al->tag]++;
    heap_bytes[a->mp.memoryTypes[t].heapIndex] += req.size;
    heap_count[a->mp.memoryTypes[t].heapIndex]++;
    if (is_spill(a, (uint32_t)t)) spill_bytes += req.size;
    if (host) {
        r = vkMapMemory(a->dev, al->mem, 0, VK_WHOLE_SIZE, 0, &al->mapped);
        if (r != VK_SUCCESS) { vkFreeMemory(a->dev, al->mem, NULL); free(al); return r; }
    }
    if (info) *info = (VmaAllocationInfo){.memoryType = al->type, .deviceMemory = al->mem, .size = req.size, .pMappedData = al->mapped};
    *out = al;
    return VK_SUCCESS;
}

VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *bi, const VmaAllocationCreateInfo *ai, VkBuffer *buf,
                         VmaAllocation *alloc, VmaAllocationInfo *info) {
    VkResult r = vkCreateBuffer(a->dev, bi, NULL, buf);
    if (r != VK_SUCCESS) return r;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(a->dev, *buf, &req);
    if ((r = alloc_for(a, req, ai, alloc, info)) != VK_SUCCESS) { vkDestroyBuffer(a->dev, *buf, NULL); return r; }
    return vkBindBufferMemory(a->dev, *buf, (*alloc)->mem, 0);
}
// ---- shared blocks for images. One vkAllocateMemory per image gave 4000-5300 live allocations (reports of 2026-12-06); drivers on
// Windows usually allow 4096 (maxMemoryAllocationCount; Linux: no real limit), past it anything may happen, and each one is an
// object the Windows memory manager has to make resident at every submission. Images up to 16 MB now share 64 MB blocks (first
// fit). Only optimal-tiling images live there, so bufferImageGranularity does not matter.
// LARECOMP_VMA_BLOCK_MB=<n>: block size, 0 = one allocation per image (the old way).
typedef struct Region { struct Region *next; VkDeviceSize off, size; } Region;   // free ranges, by offset, never touching
typedef struct Block { bool att, drain; struct Block *next; VmaAllocation al; Region *free; VkDeviceSize size, avail, high; } Block;   // high: end of the part ever used
static Block *blocks;
static pthread_mutex_t blocks_mu = PTHREAD_MUTEX_INITIALIZER;
static VkDeviceSize block_size(void) {
    static int64_t v = -1;
    if (v < 0) { const char *e = getenv("LARECOMP_VMA_BLOCK_MB"); v = (int64_t)(e ? strtoull(e, NULL, 0) : 64) << 20; }
    return (VkDeviceSize)v;
}
bool vma_shim_dirty(VmaAllocation al) { return al && al->dirty; }   // the memory held another image before (new allocations read as zero)
uint32_t vma_shim_blocks(uint64_t *bytes, uint64_t *avail) {   // (device.c "[vram]" line)
    uint32_t n = 0;
    *bytes = *avail = 0;
    pthread_mutex_lock(&blocks_mu);
    for (Block *b = blocks; b; b = b->next) n++, *bytes += b->size, *avail += b->avail;
    pthread_mutex_unlock(&blocks_mu);
    return n;
}
static VmaAllocation block_take(Block *b, VkDeviceSize size, VkDeviceSize align) {   // (blocks_mu held)
    if (b->avail < size) return NULL;
    for (Region **p = &b->free; *p; p = &(*p)->next) {
        Region *f = *p;
        VkDeviceSize off = (f->off + align - 1) / align * align, pad = off - f->off;
        if (f->size < pad + size) continue;
        VmaAllocation al = calloc(1, sizeof *al);
        // the padding goes with the allocation: `off` is where the image is bound, [f->off, off + size) what comes back
        *al = (struct VmaAllocation_T){.mem = b->al->mem, .type = b->al->type, .size = size, .blk = b, .off = off, .held = pad + size, .dirty = f->off < b->high};
        if (off + size > b->high) b->high = off + size;
        b->avail -= pad + size;
        f->off += pad + size;
        f->size -= pad + size;
        if (!f->size) { *p = f->next; free(f); }
        return al;
    }
    return NULL;
}
static void free_alloc(VmaAllocator a, VmaAllocation al);
static void block_give(VmaAllocator a, VmaAllocation al) {
    pthread_mutex_lock(&blocks_mu);
    Block *b = al->blk;
    VkDeviceSize start = al->off + al->size - al->held, end = al->off + al->size;
    b->avail += al->held;
    Region **p = &b->free, *prev = NULL;
    while (*p && (*p)->off < start) { prev = *p; p = &(*p)->next; }
    Region *n = *p;
    if (prev && prev->off + prev->size == start) {
        prev->size += end - start;
        if (n && n->off == end) { prev->size += n->size; prev->next = n->next; free(n); }
    } else if (n && n->off == end) n->off = start, n->size += end - start;
    else { Region *f = malloc(sizeof *f); *f = (Region){n, start, end - start}; *p = f; }
    VmaAllocation drop = NULL;
    if (b->avail == b->size) {   // empty: one per memory type is kept for the next images, the others go back
        for (Block *o = blocks; o; o = o->next)
            if (o != b && o->att == b->att && o->avail == o->size && o->al->type == b->al->type) { drop = b->al; break; }
        if (b->drain) drop = b->al;
        if (drop) {
            for (Block **q = &blocks; *q; q = &(*q)->next) if (*q == b) { *q = b->next; break; }
            free(b->free);
            free(b);
        }
    }
    pthread_mutex_unlock(&blocks_mu);
    free(al);
    if (drop) free_alloc(a, drop);
}
// Blocks thinned out by a change of scene keep their 64 MB for a few images (Salmon Run's results, 2026-12-29: 426 of 1152 MB free
// while targets sat in system memory). At the VRAM limit the emptiest one is emptied: no new image goes there, textures.c
// (vk_rehome) moves those it holds into the others, and it goes back to the driver.
bool vma_shim_drain(VmaAllocator a) {   // true: a block is being emptied
    pthread_mutex_lock(&blocks_mu);
    Block *best = NULL, *cur = NULL;
    for (Block *b = blocks; b; b = b->next) {
        if (b->drain) cur = b;
        if (a->mp.memoryTypes[b->al->type].heapIndex == a->vram_heap && b->avail != b->size && b->avail >= b->size / 2 && (!best || b->avail > best->avail)) best = b;
    }
    if (!cur && best) {
        VkDeviceSize room = 0;
        for (Block *b = blocks; b; b = b->next) if (b != best && b->att == best->att && b->al->type == best->al->type) room += b->avail;
        if (room >= (best->size - best->avail) * 2) (cur = best)->drain = true;
    }
    pthread_mutex_unlock(&blocks_mu);
    return cur != NULL;
}
void vma_shim_drain_stop(void) {
    pthread_mutex_lock(&blocks_mu);
    for (Block *b = blocks; b; b = b->next) b->drain = false;
    pthread_mutex_unlock(&blocks_mu);
}
bool vma_shim_draining(VmaAllocation al) { return al && al->blk && al->blk->drain; }
void vma_shim_trim(VmaAllocator a) {   // (out of memory) the kept empty blocks go too
    for (;;) {
        VmaAllocation drop = NULL;
        pthread_mutex_lock(&blocks_mu);
        for (Block **q = &blocks; *q; q = &(*q)->next)
            if ((*q)->avail == (*q)->size) { Block *b = *q; *q = b->next; drop = b->al; free(b->free); free(b); break; }
        pthread_mutex_unlock(&blocks_mu);
        if (!drop) return;
        free_alloc(a, drop);
    }
}
// Render targets (re-made all the time) and textures (kept for a whole scene) have their own blocks: mixed, a third of the blocks'
// memory was holes too small for a target (session of 2026-12-23: 916 of 2496 MB). cls: 0 / 1 textures / targets, -1 any block.
static VmaAllocation block_find(VmaAllocator a, const VkMemoryRequirements *req, bool vram, int cls) {   // (blocks_mu held)
    // The fullest block with room, so the others drain and go back to the driver. (First fit from the newest block spread the
    // images thin: after a 24 min session, 2026-12-23, 47 blocks = 3 GB were held with 1.2-1.6 GB of them free.)
    VkDeviceSize floor = 0;   // blocks with this much free or less were tried
    for (;;) {
        VkDeviceSize best = ~0ull;
        for (Block *b = blocks; b; b = b->next)
            if (!b->drain && (cls < 0 || b->att == cls) && b->avail >= req->size && b->avail > floor && b->avail < best && (req->memoryTypeBits & (1u << b->al->type)) &&
                (a->mp.memoryTypes[b->al->type].heapIndex == a->vram_heap) == vram) best = b->avail;
        if (best == ~0ull) return NULL;
        for (Block *b = blocks; b; b = b->next) {
            if (b->drain || (cls >= 0 && b->att != cls) || b->avail != best || !(req->memoryTypeBits & (1u << b->al->type)) ||
                (a->mp.memoryTypes[b->al->type].heapIndex == a->vram_heap) != vram) continue;
            VmaAllocation al = block_take(b, req->size, req->alignment);
            if (al) return al;
        }
        floor = best;
    }
}
static VkResult block_alloc(VmaAllocator a, VkMemoryRequirements req, const VmaAllocationCreateInfo *ai, VmaAllocation *out) {
    VkDeviceSize bs = block_size();
    pthread_mutex_lock(&blocks_mu);
    VmaAllocation al = block_find(a, &req, true, want_att);
    if (!al && over_limit(a, bs)) {
        al = block_find(a, &req, true, -1);
        if (!al) al = block_find(a, &req, false, -1);
    }
    VkResult r = VK_SUCCESS;
    if (!al) {
        VkMemoryRequirements br = req;
        br.size = bs;
        VmaAllocation mem;
        int tag = vma_shim_tag;
        vma_shim_tag = 0;   // (the images are counted per tag, not the block)
        r = alloc_for(a, br, ai, &mem, NULL);
        vma_shim_tag = tag;
        if (r == VK_SUCCESS) {
            Block *b = calloc(1, sizeof *b);
            b->att = want_att;
            b->al = mem; b->size = b->avail = bs;
            b->free = malloc(sizeof *b->free);
            *b->free = (Region){NULL, 0, bs};
            b->next = blocks;
            blocks = b;
            al = block_take(b, req.size, req.alignment);
        } else al = block_find(a, &req, false, -1);   // (no room for a block: whatever is left in the others)
    }
    pthread_mutex_unlock(&blocks_mu);
    if (!al) return r;
    al->tag = (uint32_t)vma_shim_tag & 7;
    tag_bytes[al->tag] += al->size; tag_count[al->tag]++;
    *out = al;
    return VK_SUCCESS;
}
VkResult vmaCreateImage(VmaAllocator a, const VkImageCreateInfo *ii, const VmaAllocationCreateInfo *ai, VkImage *img,
                        VmaAllocation *alloc, VmaAllocationInfo *info) {
    VkResult r = vkCreateImage(a->dev, ii, NULL, img);
    if (r != VK_SUCCESS) return r;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(a->dev, *img, &req);
    bool share = !info && !ai->flags && ii->tiling == VK_IMAGE_TILING_OPTIMAL && req.size <= (16u << 20) && req.size * 4 <= block_size();
    want_att = (ii->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ||
               ((ii->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && ii->mipLevels == 1 && ii->extent.width * ii->extent.height >= 64 * 64);
    want_tex = !want_att;
    if (!share || block_alloc(a, req, ai, alloc) != VK_SUCCESS) r = alloc_for(a, req, ai, alloc, info);
    bool att = want_att;
    want_att = want_tex = false;
    if (r != VK_SUCCESS) { vkDestroyImage(a->dev, *img, NULL); return r; }
    if (att && a->mp.memoryTypes[(*alloc)->type].heapIndex != a->vram_heap) { (*alloc)->att_sys = true; att_sys_bytes += (*alloc)->size; }
    return vkBindImageMemory(a->dev, *img, (*alloc)->mem, (*alloc)->off);
}
static void free_alloc(VmaAllocator a, VmaAllocation al) {
    if (!al) return;
    if (al->att_sys) att_sys_bytes -= al->size;
    if (al->blk) { tag_bytes[al->tag] -= al->size; tag_count[al->tag]--; block_give(a, al); return; }
    heap_bytes[a->mp.memoryTypes[al->type].heapIndex] -= al->size;
    heap_count[a->mp.memoryTypes[al->type].heapIndex]--;
    if (is_spill(a, al->type)) spill_bytes -= al->size;
    tag_bytes[al->tag] -= al->size; tag_count[al->tag]--;
    if (al->mapped) vkUnmapMemory(a->dev, al->mem);
    vkFreeMemory(a->dev, al->mem, NULL);
    free(al);
}
void vmaDestroyBuffer(VmaAllocator a, VkBuffer buf, VmaAllocation al) { if (buf) vkDestroyBuffer(a->dev, buf, NULL); free_alloc(a, al); }
void vmaDestroyImage(VmaAllocator a, VkImage img, VmaAllocation al) { if (img) vkDestroyImage(a->dev, img, NULL); free_alloc(a, al); }

// The floor's ink of an online match, for the website's replays. Included by exec.c. hle_inkrec.cpp says when to take a picture and
// keeps them; here the last layer of the game's paint map (two channels, one per team; layers 0-3 are the walls') is copied to
// memory the CPU can read, without waiting for the GPU: the copy is handed over at a later present, once its submission is done.
int inkrec_due(uint32_t *frame);   // (hle_inkrec.cpp)
void inkrec_take(uint32_t frame, const uint8_t *px, uint32_t w, uint32_t h, _Atomic int *busy);   // busy = 0 when it has read px
NvnTexture *vk_paint_map(void);    // (textures.c)
void vk_inkmap_present(void) {     // (device.c: once per present, outside any pass)
    static struct { VkBuffer buf; VmaAllocation mem; const uint8_t *ptr; uint64_t cap, seq; uint32_t w, h, frame; _Atomic int busy; } k;
    if (k.busy == 2) return;       // (being read)
    if (k.busy == 1) {
        if (vk_completed_seq() < k.seq) return;
        k.busy = 2;
        inkrec_take(k.frame, k.ptr, k.w, k.h, &k.busy);
        return;
    }
    if (!inkrec_due(&k.frame)) return;
    NvnTexture *t = vk_paint_map();
    TexBackend *b = t ? vk_render_backend(t) : NULL;
    if (!b || !b->image || b->format != VK_FORMAT_R8G8_UNORM || b->samples > 1) return;
    uint64_t size = (uint64_t)b->width * b->height * 2;
    if (size > k.cap) {
        if (k.buf) vk_defer_buffer(k.buf, k.mem);
        k.buf = VK_NULL_HANDLE; k.cap = 0;
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo info;
        if (vmaCreateBuffer(g_vk.vma, &bi, &ai, &k.buf, &k.mem, &info) != VK_SUCCESS) { k.buf = VK_NULL_HANDLE; return; }
        k.ptr = info.pMappedData; k.cap = size;
    }
    vk_end_pass();
    VkCommandBuffer cb = vk_cmd();
    vk_full_barrier(cb);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, b->layers - 1, 1}, .imageExtent = {b->width, b->height, 1}};
    vkCmdCopyImageToBuffer(cb, b->image, VK_IMAGE_LAYOUT_GENERAL, k.buf, 1, &c);
    vk_full_barrier(cb);
    k.w = b->width; k.h = b->height;
    k.seq = submit_seq + 1;        // (the submission being recorded)
    k.busy = 1;
}

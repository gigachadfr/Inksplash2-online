// Frames in between (INKSPLASH_FRAMEGEN=<fps>, or "auto" = the display's rate; 0 / unset = off). Included by device.c.
//
// Splatoon 2 advances one fixed step per frame (60 a second, 30 in the hub), so its own frame rate cannot be raised. Here the
// game's pictures and the window's are independent: vk_frame_begin / vk_frame_end draw each picture into a slot instead of a
// swapchain image, with the time it belongs to on the game's clock (hle_vi.cpp vi_steady_pace), and one thread with a queue of
// its own shows the window at a constant rate. At every tick it takes the two pictures around "now - latency" and shows the
// moment between them: per pair, hierarchical block matching on the luma finds each spot's motion around the middle moment
// (compute, a few 1/10 ms), and per tick the window pass follows it back into the older picture and on into the newer one.
// Late or left-out pictures only make a pair longer. A cut (matching fails over the whole screen) shows the nearer picture.
// That is for pictures without a 3D scene (menus, loading); with one, framegen_geo.h computes the scenery from camera and depth.
// The latency follows what the last frames needed (one game step + the time the renderer takes).
//
// Rules: fg.mu guards everything shared; queue2 is used under fg.mu only; the thread calls the real vkCmd* (parenthesised), the
// deferred recorder (vkq.h) belongs to the render thread.
enum { FG_SLOTS = 16, FG_SLOTS_GEN = 6, FG_LV = 5, FG_RING = 4, FG_NEEDS = 48, FG_DUMP = 16 };
typedef struct {
    VkImage img, luma;
    VmaAllocation mem, luma_mem;
    VkImageView view, luma_mip[FG_LV];
    int64_t t;          // game clock, ns
    uint64_t seq;       // render submission that finishes it
    uint64_t used;      // last queue2 submission that reads it
    bool busy, has_luma;
} FgSlot;
static struct {
    int on;             // -1 unknown, 0 off, 1 on
    bool redraw;        // redraw.h makes the pictures: shown one after the other, nothing computed from them
    int held[FG_SLOTS], nheld;   // (redraw) this step's pictures, not yet in q: {slot, time, submission}
    int64_t held_t[FG_SLOTS]; uint64_t held_seq[FG_SLOTS];
    double fps;
    VkQueue queue;
    pthread_mutex_t mu;
    bool started, stale;   // stale: the swapchain no longer fits, the render thread makes a new one
    FgSlot s[FG_SLOTS];
    int q[FG_SLOTS], nq;   // pictures in time order: shown pair first, then ready / still rendering ones
    int nready;            // the first nready of q are finished
    VkExtent2D ext, base;
    VkImage flow[FG_LV];
    VmaAllocation flow_mem[FG_LV];
    VkImageView flow_v[FG_LV];
    VkBuffer err;
    VmaAllocation err_mem;
    VkSemaphore tl;
    uint64_t seq;
    VkCommandPool pool;
    VkCommandBuffer cb[FG_RING];
    VkDescriptorPool dp[FG_RING];
    uint64_t cb_seq[FG_RING];
    VkSemaphore acq[FG_RING], done[8];
    VkDescriptorSetLayout sl;
    VkPipelineLayout pl;
    VkPipeline p_luma, p_flow, p_warp;
    VkSampler samp;
} fg = {.on = -1, .mu = PTHREAD_MUTEX_INITIALIZER};
static _Atomic uint64_t fg_presented;   // frames given to the window so far (fps readout)
int64_t g_frame_due;   // (objects.c, render thread: game-clock time of the frame being rendered)
extern int64_t vi_clock_ns(void);

static const char *fg_luma_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D src;\n"
    "layout(binding = 3, r16f) uniform writeonly image2D dst;\n"
    "layout(push_constant) uniform P { vec4 a; vec4 b; } pc;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  vec2 c = vec2(p) + 0.5; float y = 0.0;\n"
    "  if (pc.b.x > 0.5) {\n"
    "    for (int i = 0; i < 4; i++) y += dot(textureLod(src, (c + vec2(i & 1, i >> 1) * 0.5 - 0.25) * pc.a.zw, 0.0).rgb, vec3(0.3, 0.55, 0.15));\n"
    "    y *= 0.25;\n"
    "  } else y = textureLod(src, c * pc.a.zw, 0.0).r;\n"
    "  imageStore(dst, p, vec4(y));\n"
    "}\n";
// Motion v (pixels of this level, older -> newer picture) at each spot of the middle moment: the spot was at -v/2 and goes to +v/2.
static const char *fg_flow_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D A;\n"
    "layout(binding = 1) uniform sampler2D B;\n"
    "layout(binding = 2) uniform sampler2D coarse;\n"
    "layout(binding = 3, rg16f) uniform writeonly image2D dst;\n"
    "layout(std430, binding = 4) buffer E { uint err; } e;\n"
    "layout(push_constant) uniform P { vec4 a; vec4 b; } pc;\n"   // a: size, 1/size; b.x: coarsest, b.y: finest
    "const vec2 K[13] = vec2[](vec2(0,0), vec2(1,0), vec2(-1,0), vec2(0,1), vec2(0,-1), vec2(2,2), vec2(-2,2), vec2(2,-2),\n"
    "                          vec2(-2,-2), vec2(3,0), vec2(-3,0), vec2(0,3), vec2(0,-3));\n"
    "vec2 c, pred;\n"
    "float cost(vec2 v) {\n"
    "  float s = 0.0;\n"
    "  for (int i = 0; i < 13; i++) {\n"
    "    vec2 o = c + K[i];\n"
    "    s += abs(textureLod(A, (o - v * 0.5) * pc.a.zw, 0.0).r - textureLod(B, (o + v * 0.5) * pc.a.zw, 0.0).r);\n"
    "  }\n"
    "  return s / 13.0 + 0.0012 * min(length(v - pred), 6.0);\n"
    "}\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  c = vec2(p) + 0.5; pred = vec2(0.0);\n"
    "  vec2 v = vec2(0.0); float m;\n"
    "  if (pc.b.x > 0.5) {\n"
    "    m = cost(v) - 0.003;\n"
    "    for (int y = -5; y <= 5; y++) for (int x = -5; x <= 5; x++) { vec2 w = vec2(x, y); float k = cost(w); if (k < m) { m = k; v = w; } }\n"
    "  } else {\n"
    "    vec2 uv = c * pc.a.zw, st = 1.0 / vec2(textureSize(coarse, 0));\n"
    "    pred = textureLod(coarse, uv, 0.0).xy * 2.0;\n"
    "    v = pred; m = cost(v);\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "      vec2 o = i < 4 ? vec2(i & 1, i >> 1) * 2.0 - 1.0 : (i < 6 ? vec2(i * 4 - 18, 0) : vec2(0, i * 4 - 26));\n"
    "      vec2 w = textureLod(coarse, uv + o * st, 0.0).xy * 2.0; float k = cost(w); if (k < m) { m = k; v = w; }\n"
    "    }\n"
    "    float z = cost(vec2(0.0)) - 0.003; if (z < m) { m = z; v = vec2(0.0); }\n"
    "    for (float s = 1.0; s > 0.2; s *= 0.5) {\n"
    "      vec2 b = v;\n"
    "      for (int i = 0; i < 8; i++) {\n"
    "        vec2 w = b + s * (i < 4 ? vec2(i & 1, i >> 1) * 2.0 - 1.0 : (i < 6 ? vec2(i * 2 - 9, 0) : vec2(0, i * 2 - 13)));\n"
    "        float k = cost(w); if (k < m) { m = k; v = w; }\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  imageStore(dst, p, vec4(v, 0.0, 0.0));\n"
    "  if (pc.b.y > 0.5) atomicAdd(e.err, uint(clamp(m, 0.0, 0.25) * 1024.0));\n"
    "}\n";
static const char *fg_vert_src =
    "#version 450\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) * 4.0 - 1.0, 0.0, 1.0); }\n";
static const char *fg_warp_src =
    "#version 450\n"
    "layout(binding = 0) uniform sampler2D A;\n"
    "layout(binding = 1) uniform sampler2D B;\n"
    "layout(binding = 2) uniform sampler2D flow;\n"
    "layout(std430, binding = 4) readonly buffer E { uint err; } e;\n"
    "layout(push_constant) uniform P { vec4 a; vec4 b; } pc;\n"   // a: 1/window, 1/flow size; b.x: moment 0..1, b.y: one picture only
    "layout(location = 0) out vec4 o;\n"
    "float diff(vec2 u, vec2 w) {\n"
    "  float s = 0.0;\n"
    "  for (int i = 0; i < 5; i++) {\n"
    "    vec2 k = (i == 0 ? vec2(0.0) : (vec2((i - 1) & 1, (i - 1) >> 1) * 2.0 - 1.0) * 1.5) * pc.a.xy;\n"
    "    vec3 d = abs(textureLod(A, u + k, 0.0).rgb - textureLod(B, w + k, 0.0).rgb); s += d.r + d.g + d.b;\n"
    "  }\n"
    "  return s / 15.0;\n"
    "}\n"
    "void main() {\n"
    "  ivec2 px = ivec2(gl_FragCoord.xy); float t = pc.b.x;\n"
    "  if (pc.b.y > 0.5 || t <= 0.001) { o = vec4(texelFetch(A, px, 0).rgb, 1.0); return; }\n"
    "  if (t >= 0.999) { o = vec4(texelFetch(B, px, 0).rgb, 1.0); return; }\n"
    "  if (float(e.err) * pc.a.z * pc.a.w / 1024.0 > 0.03) { o = vec4(t < 0.5 ? texelFetch(A, px, 0).rgb : texelFetch(B, px, 0).rgb, 1.0); return; }\n"
    "  vec2 uv = gl_FragCoord.xy * pc.a.xy, v = vec2(0.0);\n"
    "  float m = diff(uv, uv) - 0.012;\n"                             // (HUD and still scenery keep every pixel)
    "  for (int i = 0; i < 9 && m > 0.0; i++) {\n"
    "    vec2 f = textureLod(flow, uv + vec2(i % 3 - 1, i / 3 - 1) * 1.5 * pc.a.zw, 0.0).xy * pc.a.zw;\n"
    "    float k = diff(uv - f * t, uv + f * (1.0 - t)) + (i == 4 ? 0.0 : 0.004);\n"
    "    if (k < m) { m = k; v = f; }\n"
    "  }\n"
    "  vec2 ua = uv - v * t, ub = uv + v * (1.0 - t);\n"
    "  vec3 a = textureLod(A, ua, 0.0).rgb, b = textureLod(B, ub, 0.0).rgb, d = abs(a - b);\n"
    "  bool oa = any(lessThan(ua, vec2(0.0))) || any(greaterThan(ua, vec2(1.0))), ob = any(lessThan(ub, vec2(0.0))) || any(greaterThan(ub, vec2(1.0)));\n"
    "  float w = mix(t, t < 0.5 ? 0.0 : 1.0, smoothstep(0.12, 0.4, max(d.r, max(d.g, d.b))));\n"   // (no match, uncovered: the nearer picture)
    "  if (oa && !ob) w = 1.0; else if (ob && !oa) w = 0.0;\n"
    "  o = vec4(mix(a, b, w), 1.0);\n"
    "}\n";

static double fg_rate(double fps) {   // < 0: the display's
    if (fps < 0) {
        const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
        fps = m && m->refresh_rate >= 30 ? m->refresh_rate : 120;
    }
    return fps < 30 ? 30 : fps > 500 ? 500 : fps;
}
static bool fg_on(void) {
    if (fg.on >= 0) return fg.on;
    extern double vi_framegen_fps(void);   // (hle_vi.cpp: INKSPLASH_FRAMEGEN; < 0 = the display's rate)
    extern double vi_redraw_fps(void);
    fg.redraw = vi_redraw_fps() != 0;
    fg.fps = fg.redraw ? vi_redraw_fps() : vi_framegen_fps();
    fg.on = fg.fps != 0;
    fg.queue = g_queue2;
    if (fg.on && !fg.queue) { LOG("[framegen] off: this GPU driver has a single graphics queue\n"); fg.on = 0; }
    if (!fg.on) return false;
    fg.fps = fg_rate(fg.fps);
    return true;
}
// Render thread, between two frames: the extra pictures were switched on, off or to another rate in the game's menu (hle_menu.cpp).
// Off keeps the window's thread, which then only shows the game's own pictures; the next start goes without it.
static void fg_live(void) {
    extern double vi_redraw_fps(void);
    static double now = -2;
    double want = vi_redraw_fps();
    if (fg.on < 0) { now = want; return; }   // (nothing shown yet)
    if (now == want || !g_queue2 || (fg.on && !fg.redraw)) return;
    now = want;
    if (fg.on) fg.fps = want ? fg_rate(want) : 60;
    else if (want) {   // the window was drawn into directly: its images are the thread's from now on
        fg.on = -1;
        fg.stale = true;
        fg_on();
    }
    LOG("[framegen] %s, the window at %.0f fps\n", want ? "on" : "off", fg.on ? fg.fps : 60);
}

static VkImageView fg_view(VkImage im, VkFormat f, uint32_t mip) {
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = f, .subresourceRange = {f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 1}};
    VkImageView v;
    VK_CHECK(vkCreateImageView(g_vk.dev, &vi, NULL, &v));
    return v;
}
static void fg_image(VkFormat f, uint32_t w, uint32_t h, uint32_t mips, VkImageUsageFlags use, VkImage *im, VmaAllocation *mem) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {w, h, 1},
                            .mipLevels = mips, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = use | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VK_CHECK(vmaCreateImage(g_vk.vma, &ci, &ai, im, mem, NULL));
}
static uint32_t fg_lw(int l) { uint32_t v = fg.base.width >> l; return v ? v : 1; }
static void fg_geo_resize(void);
static uint32_t fg_lh(int l) { uint32_t v = fg.base.height >> l; return v ? v : 1; }

// Images of the window's size (render thread, fg.mu held, device idle)
static void fg_resize(void) {
    for (int i = 0; i < FG_SLOTS; i++) {
        FgSlot *s = &fg.s[i];
        if (s->img) {
            vkDestroyImageView(g_vk.dev, s->view, NULL);
            for (int l = 0; l < FG_LV; l++) vkDestroyImageView(g_vk.dev, s->luma_mip[l], NULL);
            vmaDestroyImage(g_vk.vma, s->img, s->mem);
            vmaDestroyImage(g_vk.vma, s->luma, s->luma_mem);
        }
        memset(s, 0, sizeof *s);
    }
    for (int l = 0; l < FG_LV; l++)
        if (fg.flow[l]) { vkDestroyImageView(g_vk.dev, fg.flow_v[l], NULL); vmaDestroyImage(g_vk.vma, fg.flow[l], fg.flow_mem[l]); }
    fg.nq = fg.nready = fg.nheld = 0;
    fg.ext = g_vk.sc_extent;
    fg.base = (VkExtent2D){(fg.ext.width + 3) / 4, (fg.ext.height + 3) / 4};
    if (fg.base.width < 1u << (FG_LV - 1)) fg.base.width = 1u << (FG_LV - 1);
    if (fg.base.height < 1u << (FG_LV - 1)) fg.base.height = 1u << (FG_LV - 1);
    for (int i = 0; i < (fg.redraw ? FG_SLOTS : FG_SLOTS_GEN); i++) {
        FgSlot *s = &fg.s[i];
        fg_image(g_vk.sc_format, fg.ext.width, fg.ext.height, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT, &s->img, &s->mem);
        s->view = fg_view(s->img, g_vk.sc_format, 0);
        fg_image(VK_FORMAT_R16_SFLOAT, fg.base.width, fg.base.height, FG_LV, VK_IMAGE_USAGE_STORAGE_BIT, &s->luma, &s->luma_mem);
        for (int l = 0; l < FG_LV; l++) s->luma_mip[l] = fg_view(s->luma, VK_FORMAT_R16_SFLOAT, (uint32_t)l);
    }
    for (int l = 0; l < FG_LV; l++) {
        fg_image(VK_FORMAT_R16G16_SFLOAT, fg_lw(l), fg_lh(l), 1, VK_IMAGE_USAGE_STORAGE_BIT, &fg.flow[l], &fg.flow_mem[l]);
        fg.flow_v[l] = fg_view(fg.flow[l], VK_FORMAT_R16G16_SFLOAT, 0);
    }
    if (!fg.redraw) fg_geo_resize();
    fg.stale = false;
}

static VkPipeline fg_compute(const char *src, const char *name, VkPipelineLayout pl) {
    VkShaderModule m = vk_compile_glsl(src, STAGE_COMPUTE, name);
    if (!m) FATAL("%s failed to compile\n", name);
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"}};
    VkPipeline p;
    VK_CHECK(vkCreateComputePipelines(g_vk.dev, VK_NULL_HANDLE, 1, &ci, NULL, &p));
    vkDestroyShaderModule(g_vk.dev, m, NULL);
    return p;
}
static void *fg_main(void *arg);
static VkPipeline fg_draw_pipe(const char *vsrc, const char *src, const char *name, VkPipelineLayout pl, VkFormat color, bool depth) {
    VkPipeline p;
    VkShaderModule vs = vk_compile_glsl(vsrc, STAGE_VERTEX, "framegen_vert"), fs = vk_compile_glsl(src, STAGE_FRAGMENT, name);
    if (!vs || !fs) FATAL("framegen shaders failed to compile\n");
    VkPipelineShaderStageCreateInfo ss[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 15};
    VkPipelineColorBlendStateCreateInfo bs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    VkDynamicState ds[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = ds};
    VkPipelineRenderingCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &color,
                                        .depthAttachmentFormat = depth ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED};
    VkPipelineDepthStencilStateCreateInfo zs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = depth, .depthWriteEnable = depth,
                                                .depthCompareOp = VK_COMPARE_OP_LESS};
    VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rc, .stageCount = 2, .pStages = ss,
                                       .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pColorBlendState = &bs, .pDepthStencilState = &zs, .pDynamicState = &dy, .layout = pl};
    VK_CHECK(vkCreateGraphicsPipelines(g_vk.dev, VK_NULL_HANDLE, 1, &gi, NULL, &p));
    vkDestroyShaderModule(g_vk.dev, vs, NULL);
    vkDestroyShaderModule(g_vk.dev, fs, NULL);
    return p;
}
static VkPipeline fg_window_pipe(const char *src, const char *name, VkPipelineLayout pl) {   // one triangle over the window
    return fg_draw_pipe(fg_vert_src, src, name, pl, g_vk.sc_format, false);
}
static void fg_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 m = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m};
    (vkCmdPipelineBarrier2)(cb, &di);
}
static void fg_layout(VkCommandBuffer cb, VkImage im, uint32_t mips, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    (vkCmdPipelineBarrier2)(cb, &di);
}
static void fg_bind(VkCommandBuffer cb, int ring, VkPipelineBindPoint bp, VkImageView a, VkImageView b, VkImageView c, VkImageView dst, const float pc[8]) {
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = fg.dp[ring],
                                      .descriptorSetCount = 1, .pSetLayouts = &fg.sl};
    VkDescriptorSet ds;
    VK_CHECK(vkAllocateDescriptorSets(g_vk.dev, &ai, &ds));
    VkDescriptorImageInfo ii[4] = {{fg.samp, a, VK_IMAGE_LAYOUT_GENERAL}, {fg.samp, b, VK_IMAGE_LAYOUT_GENERAL},
                                   {fg.samp, c, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, dst, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi = {fg.err, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[5];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 5; i++) {
        if (i == 3 && !dst) continue;
        w[n++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = i, .descriptorCount = 1,
                                        .descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                                                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pImageInfo = i < 4 ? &ii[i] : NULL,
                                        .pBufferInfo = i == 4 ? &bi : NULL};
    }
    vkUpdateDescriptorSets(g_vk.dev, n, w, 0, NULL);
    (vkCmdBindDescriptorSets)(cb, bp, fg.pl, 0, 1, &ds, 0, NULL);
    (vkCmdPushConstants)(cb, fg.pl, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32, pc);
}
static void fg_luma(VkCommandBuffer cb, int ring, FgSlot *s, VkImageView from) {
    fg_layout(cb, s->luma, FG_LV, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    (vkCmdBindPipeline)(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fg.p_luma);
    for (int l = 0; l < FG_LV; l++) {
        uint32_t w = fg_lw(l), h = fg_lh(l);
        float pc[8] = {(float)w, (float)h, 1.0f / w, 1.0f / h, l == 0};
        VkImageView src = l ? s->luma_mip[l - 1] : from;
        fg_bind(cb, ring, VK_PIPELINE_BIND_POINT_COMPUTE, src, src, src, s->luma_mip[l], pc);
        (vkCmdDispatch)(cb, (w + 7) / 8, (h + 7) / 8, 1);
        fg_barrier(cb);
    }
    s->has_luma = true;
}
#include "framegen_geo.h"
static void fg_start(void) {   // (render thread, once, swapchain made)
    fg.started = true;
    VkSamplerCreateInfo sa = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VK_CHECK(vkCreateSampler(g_vk.dev, &sa, NULL, &fg.samp));
    VkDescriptorSetLayoutBinding b[5];
    const VkShaderStageFlags st = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    for (uint32_t i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){i, i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, i == 3 ? VK_SHADER_STAGE_COMPUTE_BIT : st, NULL};
    VkDescriptorSetLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 5, .pBindings = b};
    VK_CHECK(vkCreateDescriptorSetLayout(g_vk.dev, &li, NULL, &fg.sl));
    VkPushConstantRange pr = {st, 0, 32};
    VkPipelineLayoutCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &fg.sl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VK_CHECK(vkCreatePipelineLayout(g_vk.dev, &pi, NULL, &fg.pl));
    fg.p_luma = fg_compute(fg_luma_src, "framegen_luma", fg.pl);
    fg.p_flow = fg_compute(fg_flow_src, "framegen_flow", fg.pl);
    fg.p_warp = fg_window_pipe(fg_warp_src, "framegen_warp", fg.pl);
    if (!fg.redraw) fg_geo_start();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 16, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VK_CHECK(vmaCreateBuffer(g_vk.vma, &bi, &ai, &fg.err, &fg.err_mem, NULL));
    VkSemaphoreTypeCreateInfo ty = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ty};
    VK_CHECK(vkCreateSemaphore(g_vk.dev, &si, NULL, &fg.tl));
    VkCommandPoolCreateInfo cp = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                  .queueFamilyIndex = g_vk.qfam};
    VK_CHECK(vkCreateCommandPool(g_vk.dev, &cp, NULL, &fg.pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = fg.pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FG_RING};
    VK_CHECK(vkAllocateCommandBuffers(g_vk.dev, &ca, fg.cb));
    for (int i = 0; i < FG_RING; i++) {
        VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 240}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 100}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 100}};
        VkDescriptorPoolCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 48, .poolSizeCount = 3, .pPoolSizes = ps};
        VK_CHECK(vkCreateDescriptorPool(g_vk.dev, &di, NULL, &fg.dp[i]));
        fg.acq[i] = binary_semaphore();
    }
    LOG("[framegen] on: the window at %.0f fps, frames in between %s\n", fg.fps, fg.redraw ? "drawn by the game's own commands" : "computed");
    pthread_t th;
    pthread_create(&th, NULL, fg_main, NULL);
    pthread_detach(th);
}

// ---- render thread
// A free slot for the picture about to be drawn (index), or -1.
static bool fg_nowait;   // (redraw: no free slot = no picture)
static int fg_acquire(void) {
    int w, h;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    pthread_mutex_lock(&fg.mu);
    if (!g_vk.swapchain || fg.stale || (uint32_t)w != fg.ext.width || (uint32_t)h != fg.ext.height) {
        recreate_swapchain();   // (waits for both queues: fg.mu keeps queue2 still)
        if (g_vk.swapchain) fg_resize();
    }
    if (!g_vk.swapchain) { pthread_mutex_unlock(&fg.mu); return -1; }
    if (!fg.started) fg_start();
    int k = -1;
    for (int tries = 0; tries < (fg_nowait ? 1 : 200); tries++) {   // (at most ~0.2 s: then the picture is left out)
        for (int i = 0; i < (fg.redraw ? FG_SLOTS : FG_SLOTS_GEN) && k < 0; i++) if (!fg.s[i].busy) k = i;
        if (k >= 0 || fg_nowait) break;
        pthread_mutex_unlock(&fg.mu);
        SDL_Delay(1);
        pthread_mutex_lock(&fg.mu);
    }
    uint64_t used = 0;
    if (k >= 0) { fg.s[k].busy = true; fg.s[k].has_luma = false; used = fg.s[k].used; }
    pthread_mutex_unlock(&fg.mu);
    if (used) {
        VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &fg.tl, .pValues = &used};
        VK_CHECK(vkWaitSemaphores(g_vk.dev, &wi, UINT64_MAX));
    }
    return k;
}
static int64_t fg_time;   // (redraw: the moment of the picture being drawn, 0: the frame's own)
static void fg_queue(int k, uint64_t seq) {
    if (fg.redraw) {   // (render thread only)
        fg.held[fg.nheld] = k; fg.held_t[fg.nheld] = fg_time ? fg_time : g_frame_due ? g_frame_due : vi_clock_ns(); fg.held_seq[fg.nheld++] = seq;
        return;
    }
    pthread_mutex_lock(&fg.mu);
    FgSlot *s = &fg.s[k];
    s->seq = seq;
    s->t = g_frame_due ? g_frame_due : vi_clock_ns();
    if (fg.nq && s->t <= fg.s[fg.q[fg.nq - 1]].t) s->t = fg.s[fg.q[fg.nq - 1]].t + 1000;
    fg_scene_give(k);
    fg.q[fg.nq++] = k;
    pthread_mutex_unlock(&fg.mu);
}

static void fg_release(int64_t before) {   // (redraw) the step's pictures of moments before that one, in time order: each as soon as no earlier one can come
    pthread_mutex_lock(&fg.mu);
    int left = 0;
    for (;;) {
        int b = -1;
        for (int j = 0; j < fg.nheld; j++) if (fg.held[j] >= 0 && fg.held_t[j] < before && (b < 0 || fg.held_t[j] < fg.held_t[b])) b = j;
        if (b < 0) break;
        FgSlot *s = &fg.s[fg.held[b]];
        s->seq = fg.held_seq[b]; s->t = fg.held_t[b];
        if (fg.nq && s->t <= fg.s[fg.q[fg.nq - 1]].t) s->t = fg.s[fg.q[fg.nq - 1]].t + 1000;
        fg.q[fg.nq++] = fg.held[b];
        fg.held[b] = -1;
    }
    for (int j = 0; j < fg.nheld; j++) if (fg.held[j] >= 0) { fg.held[left] = fg.held[j]; fg.held_t[left] = fg.held_t[j]; fg.held_seq[left++] = fg.held_seq[j]; }
    fg.nheld = left;
    pthread_mutex_unlock(&fg.mu);
}
static void fg_cam_of(const float *u, float c[4][4]) { memcpy(c, u, 48); c[3][0] = u[7 * 4]; c[3][1] = u[8 * 4 + 1]; c[3][2] = c[3][3] = 0; }
bool fg_cut(const float *a, const float *b) {   // (redraw.h; a, b: the game's camera blocks)
    float x[4][4], y[4][4], w[3];
    fg_cam_of(a, x); fg_cam_of(b, y);
    return !fg_turn((const float (*)[4])x, (const float (*)[4])y, w);
}
bool fg_cam_mid(const float *a, const float *b, float t, float o[4][4]) {
    float x[4][4], y[4][4], w[3];
    fg_cam_of(a, x); fg_cam_of(b, y);
    if (!fg_turn((const float (*)[4])x, (const float (*)[4])y, w)) return false;
    fg_cam_at((const float (*)[4])x, (const float (*)[4])y, w, t, o);
    return true;
}

// ---- framegen thread
static void fg_flow(VkCommandBuffer cb, int ring, FgSlot *a, FgSlot *b) {
    fg_barrier(cb);
    if (!a->has_luma) fg_luma(cb, ring, a, a->view);
    if (!b->has_luma) fg_luma(cb, ring, b, b->view);
    vkCmdFillBuffer(cb, fg.err, 0, VK_WHOLE_SIZE, 0);
    fg_barrier(cb);
    (vkCmdBindPipeline)(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fg.p_flow);
    for (int l = FG_LV - 1; l >= 0; l--) {
        uint32_t w = fg_lw(l), h = fg_lh(l);
        fg_layout(cb, fg.flow[l], 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        float pc[8] = {(float)w, (float)h, 1.0f / w, 1.0f / h, l == FG_LV - 1, l == 0};
        fg_bind(cb, ring, VK_PIPELINE_BIND_POINT_COMPUTE, a->luma_mip[l], b->luma_mip[l], l == FG_LV - 1 ? a->luma_mip[l] : fg.flow_v[l + 1],
                fg.flow_v[l], pc);
        (vkCmdDispatch)(cb, (w + 7) / 8, (h + 7) / 8, 1);
        fg_barrier(cb);
    }
}
// INKSPLASH_FRAMEGEN_DUMP=<n>: from the n-th picture on, the next FG_DUMP computed window pictures -> build/fg_NN.png (written at the end)
static struct { long at; int n; VkBuffer buf[FG_DUMP]; VmaAllocation mem[FG_DUMP]; void *ptr[FG_DUMP]; float t[FG_DUMP]; long src[FG_DUMP]; } fgd = {.at = -1};

static void *fg_main(void *arg) {
    (void)arg;
#ifndef _WIN32
    extern int pthread_setname_np(pthread_t, const char *);
    pthread_setname_np(pthread_self(), "framegen");
#endif
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    int64_t period = (int64_t)(1e9 / fg.fps);
    int64_t next = vi_clock_ns(), lat = 0, need[FG_NEEDS] = {0}, last_t = 0, last_p = 0, t_log = next;
    uint32_t nneed = 0;
    int pa = -1, pb = -1, ring = 0;       // (pair the flow images hold: slot numbers and their times)
    int64_t pat = 0, pbt = 0, shown_a = -1;
    float shown_ph = -1;
    uint64_t outs = 0, pairs = 0, mids = 0, late = 0, fails = 0;
    long nsrc = 0;
    int geo = 0;                          // the pair: 1 camera and distances known, 0 pictures only, -1 a cut
    float turn[3] = {0};
    uint64_t geos = 0;
    { const char *e = getenv("INKSPLASH_FRAMEGEN_DUMP"); fgd.at = e ? atol(e) : 0; }
    for (;;) {
        period = (int64_t)(1e9 / fg.fps);   // (fg_live)
        next += period;
        int64_t now = vi_clock_ns();
        if (next > now) SDL_DelayPrecise((Uint64)(next - now));
        else if (now - next > 4 * period) next = now;
        pthread_mutex_lock(&fg.mu);
        now = vi_clock_ns();
        if (now - t_log > 10000000000ll) {
            double s = (now - t_log) / 1e9;
            LOG("[framegen] %.1f fps in the window (%.1f in between, %.1f with the camera), %.1f game pictures/s, latency %.1f ms, %llu ticks without a new moment\n",
                outs / s, mids / s, geos / s, pairs / s, lat / 1e6, (unsigned long long)late);
            outs = mids = geos = pairs = late = 0; t_log = now;
        }
        if (!g_vk.swapchain || fg.stale || !fg.nq) { pthread_mutex_unlock(&fg.mu); continue; }
        uint64_t rdone = 0;
        vkGetSemaphoreCounterValue(g_vk.dev, g_vk.timeline, &rdone);
        while (fg.nready < fg.nq && fg.s[fg.q[fg.nready]].seq <= rdone) {   // newly finished pictures
            int64_t t = fg.s[fg.q[fg.nready]].t;
            if (last_t && t - last_t < 150000000) need[nneed++ % FG_NEEDS] = (fg.redraw ? 0 : t - last_t) + (now - t);   // (in between two pictures: the next one must be there; redraw: only itself)
            last_t = t; fg.nready++; nsrc++; pairs++;
        }
        if (!fg.nready) { pthread_mutex_unlock(&fg.mu); continue; }
        {   // latency: what all but the two worst of the last frames needed, approached slowly (no visible speed change)
            int64_t a = 0, b = 0, c = 0;
            for (int i = 0; i < FG_NEEDS; i++) { int64_t v = need[i]; if (v > a) { c = b; b = a; a = v; } else if (v > b) { c = b; b = v; } else if (v > c) c = v; }
            int64_t want = c + 1000000;
            if (want > 70000000) want = 70000000;   // (beyond: a stall, the last picture stays)
            if (!lat) lat = want;
            int64_t up = period / 12, down = period / 30;
            lat += want > lat ? (want - lat < up ? want - lat : up) : (lat - want < down ? want - lat : -down);
        }
        int64_t p = next - lat;
        if (p < last_p && last_p - p < 200000000) p = last_p;
        last_p = p;
        while (fg.nready > 1 && fg.s[fg.q[1]].t <= p) {   // past the pair: its older picture is free
            fg.s[fg.q[0]].busy = false;
            memmove(fg.q, fg.q + 1, sizeof fg.q[0] * (size_t)(--fg.nq));
            fg.nready--;
        }
        int ia = fg.q[0], ib = fg.nready > 1 && !fg.redraw ? fg.q[1] : -1;
        FgSlot *A = &fg.s[ia], *B = ib >= 0 ? &fg.s[ib] : NULL;
        float ph = 0;
        if (B && p > A->t) ph = B->t - A->t > 150000000 ? 0 : (float)((double)(p - A->t) / (double)(B->t - A->t));
        if (A->t == shown_a && fabsf(ph - shown_ph) < 1e-4f) { late++; pthread_mutex_unlock(&fg.mu); continue; }   // (nothing new to show)
        ring = (ring + 1) % FG_RING;
        if (fg.cb_seq[ring]) {
            VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &fg.tl, .pValues = &fg.cb_seq[ring]};
            VK_CHECK(vkWaitSemaphores(g_vk.dev, &wi, UINT64_MAX));
        }
        uint32_t img;
        VkResult r = vkAcquireNextImageKHR(g_vk.dev, g_vk.swapchain, 100000000ull, fg.acq[ring], VK_NULL_HANDLE, &img);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
            if (r == VK_ERROR_OUT_OF_DATE_KHR) fg.stale = true;
            else if (r != VK_TIMEOUT && r != VK_NOT_READY && fails++ < 5) LOG("[framegen] acquire: %d\n", r);
            pthread_mutex_unlock(&fg.mu);
            continue;
        }
        if (r == VK_SUBOPTIMAL_KHR) fg.stale = true;   // (this picture is still shown)
        VkCommandBuffer cb = fg.cb[ring];
        VK_CHECK(vkResetDescriptorPool(g_vk.dev, fg.dp[ring], 0));
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VK_CHECK((vkBeginCommandBuffer)(cb, &bi));
        bool mid = B && ph > 0.001f && ph < 0.999f;
        if (mid && !(pa == ia && pb == ib && pat == A->t && pbt == B->t)) {
            geo = 0;
            if (fgg.s[ia].valid && fgg.s[ib].valid) {
                geo = fg_turn(fgg.s[ia].cam, fgg.s[ib].cam, turn) ? 1 : -1;   // (-1: a cut)
                if (geo > 0) fg_geo_pair(cb, ring, ia, ib);
            } else fg_flow(cb, ring, A, B);
            pa = ia; pb = ib; pat = A->t; pbt = B->t;
        }
        float cam[4][4];
        if (mid && geo > 0) { geos++; fg_cam_at(fgg.s[ia].cam, fgg.s[ib].cam, turn, ph, cam); fg_geo_tick(cb, ring, ph, cam); }
        fg_layout(cb, g_vk.sc_images[img], 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = g_vk.sc_views[img],
                                        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                        .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, fg.ext}, .layerCount = 1,
                              .colorAttachmentCount = 1, .pColorAttachments = &ca};
        (vkCmdBeginRendering)(cb, &ri);
        VkViewport vp = {0, 0, (float)fg.ext.width, (float)fg.ext.height, 0, 1};
        VkRect2D sc = {{0, 0}, fg.ext};
        (vkCmdSetViewport)(cb, 0, 1, &vp);
        (vkCmdSetScissor)(cb, 0, 1, &sc);
        if (mid && geo > 0) {
            fg_geo_bind(cb, ring, VK_PIPELINE_BIND_POINT_GRAPHICS, fgg.p_show, 6, (VkImageView[]){fgg.world[ia].view, fgg.world[ib].view, fgg.seen[0].view,
                        fgg.seen[1].view, A->view, B->view}, 0xc, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, cam,
                        (float[8]){1.0f / fg.ext.width, 1.0f / fg.ext.height, 0, 0, 0, ph, 0, 0});
        } else {
            (vkCmdBindPipeline)(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, fg.p_warp);
            float t = mid && geo < 0 ? (ph < 0.5f ? 0.0f : 1.0f) : ph;
            float pc[8] = {1.0f / fg.ext.width, 1.0f / fg.ext.height, 1.0f / fg.base.width, 1.0f / fg.base.height, t, !B};
            fg_bind(cb, ring, VK_PIPELINE_BIND_POINT_GRAPHICS, A->view, B ? B->view : A->view, mid && !geo ? fg.flow_v[0] : A->view, VK_NULL_HANDLE, pc);
        }
        (vkCmdDraw)(cb, 3, 1, 0, 0);
        (vkCmdEndRendering)(cb);
        int dn = -1;
        if (fgd.at && (mid || fg.redraw) && nsrc >= fgd.at && fgd.n < FG_DUMP) {
            dn = fgd.n++;
            VkBufferCreateInfo b2 = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)fg.ext.width * fg.ext.height * 4,
                                     .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
            VmaAllocationCreateInfo a2 = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                          .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
            VmaAllocationInfo inf;
            VK_CHECK(vmaCreateBuffer(g_vk.vma, &b2, &a2, &fgd.buf[dn], &fgd.mem[dn], &inf));
            fgd.ptr[dn] = inf.pMappedData; fgd.t[dn] = ph; fgd.src[dn] = nsrc;
            fg_layout(cb, g_vk.sc_images[img], 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy rg = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {fg.ext.width, fg.ext.height, 1}};
            (vkCmdCopyImageToBuffer)(cb, g_vk.sc_images[img], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, fgd.buf[dn], 1, &rg);
        }
        fg_layout(cb, g_vk.sc_images[img], 1, dn >= 0 ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        VK_CHECK((vkEndCommandBuffer)(cb));
        if (!fg.done[img]) fg.done[img] = binary_semaphore();
        fg.seq++;
        fg.cb_seq[ring] = fg.seq;
        A->used = fg.seq;
        if (B) B->used = fg.seq;
        VkCommandBufferSubmitInfo cs = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
        VkSemaphoreSubmitInfo wt[2] = {
            {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = fg.acq[ring], .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
            {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_vk.timeline, .value = B ? B->seq : A->seq,
             .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT}};
        VkSemaphoreSubmitInfo sg[2] = {
            {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = fg.done[img], .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
            {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = fg.tl, .value = fg.seq, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT}};
        VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 2, .pWaitSemaphoreInfos = wt,
                            .commandBufferInfoCount = 1, .pCommandBufferInfos = &cs, .signalSemaphoreInfoCount = 2, .pSignalSemaphoreInfos = sg};
        VK_CHECK(vkQueueSubmit2(fg.queue, 1, &si, VK_NULL_HANDLE));
        VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &fg.done[img],
                               .swapchainCount = 1, .pSwapchains = &g_vk.swapchain, .pImageIndices = &img};
        r = vkQueuePresentKHR(fg.queue, &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) fg.stale = true;
        outs++; mids += mid; fg_presented++;
        shown_a = A->t; shown_ph = ph;
        uint64_t dseq = fg.seq;
        pthread_mutex_unlock(&fg.mu);
        if (dn == FG_DUMP - 1) {
            VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &fg.tl, .pValues = &dseq};
            VK_CHECK(vkWaitSemaphores(g_vk.dev, &wi, UINT64_MAX));
            mkdir("build", 0755);
            uint32_t w = fg.ext.width, h = fg.ext.height;
            for (int i = 0; i < FG_DUMP; i++) {
                uint8_t *px = malloc((size_t)w * h * 4);
                memcpy(px, fgd.ptr[i], (size_t)w * h * 4);
                for (size_t k = 0; k < (size_t)w * h; k++) { uint8_t t = px[k * 4]; px[k * 4] = px[k * 4 + 2]; px[k * 4 + 2] = t; px[k * 4 + 3] = 255; }
                char path[64];
                snprintf(path, sizeof path, "build/fg_%02d_s%ld_t%02d.png", i, fgd.src[i], (int)(fgd.t[i] * 100));
                vk_save_png(path, px, w, h);
                free(px);
                vmaDestroyBuffer(g_vk.vma, fgd.buf[i], fgd.mem[i]);
            }
        }
    }
    return NULL;
}

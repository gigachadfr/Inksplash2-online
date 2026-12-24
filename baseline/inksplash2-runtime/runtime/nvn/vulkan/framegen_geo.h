// Frames in between from what the game knows (included by framegen_impl.h). Splatoon 2's scene pass binds a uniform block with the
// camera (view matrix, projection), and its depth is still there when the HUD pass begins: exec.c finds both and hands over that
// moment's picture (scene without HUD), depth and camera (fg_scene). With them the scenery's place at any moment is computed, not
// guessed; only what moves by itself (players, passers-by) is searched, as a motion on top of the camera's.
//
// Per picture: "world" = the window's picture with the HUD taken out (alpha = where the HUD is), every pixel's distance, and the
// nearest distance around on a 640x360 grid. What the game fades out at the camera (the player) is drawn after the solid scenery:
// there the depth kept before it counts, the scene's behind it.
// Per pair: each spot's own motion, both ways (block matching over 3 levels, weighted by distance, then a vote between neighbours).
// Only near things may move easily: far off, the search mostly finds false motion on thin things (cables, lattices).
// Per window frame: either picture is drawn as a sheet of cells with the scene's relief, seen from the moment's camera. Cells between
// two surfaces are torn: they only fill what nothing else covers. The window pass blends the two pictures where both sheets saw the
// same surface, else takes the one that saw the nearer one. The HUD is the nearer picture's.
// k = 0 older / 1 newer picture; cam[k * 4 ...] = view rows and projection x, y; t[] = the same for the moment shown.
#define FG_GEO_GLSL \
    "layout(std430, binding = 8) readonly buffer C { vec4 cam[8]; } c;\n" \
    "layout(push_constant) uniform P { vec4 t[4]; vec4 a; vec4 b; } pc;\n" \
    "vec3 world(int k, vec2 uv, float z) {\n" \
    "  vec4 q = c.cam[k * 4 + 3]; vec3 v = vec3((uv * vec2(2.0, -2.0) + vec2(-1.0, 1.0)) * z / q.xy, -z);\n" \
    "  vec4 r0 = c.cam[k * 4], r1 = c.cam[k * 4 + 1], r2 = c.cam[k * 4 + 2]; v -= vec3(r0.w, r1.w, r2.w);\n" \
    "  return r0.xyz * v.x + r1.xyz * v.y + r2.xyz * v.z;\n" \
    "}\n" \
    "vec3 view(vec4 r0, vec4 r1, vec4 r2, vec4 q, vec3 w) {\n" \
    "  vec4 p = vec4(w, 1.0); vec3 v = vec3(dot(r0, p), dot(r1, p), dot(r2, p));\n" \
    "  return v.z > -0.5 ? vec3(-9.0, -9.0, 1.0) : vec3(v.xy * q.xy / -v.z * vec2(0.5, -0.5) + 0.5, -v.z);\n" \
    "}\n" \
    "vec3 toward(int k, vec3 w) { return view(c.cam[k * 4], c.cam[k * 4 + 1], c.cam[k * 4 + 2], c.cam[k * 4 + 3], w); }\n" \
    "vec3 now(vec3 w) { return view(pc.t[0], pc.t[1], pc.t[2], pc.t[3], w); }\n" \
    "bool off(vec2 u) { return any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0))); }\n"
static const char *fg_world_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D F;\n"
    "layout(binding = 1) uniform sampler2D S;\n"
    "layout(binding = 6, rgba8) uniform writeonly image2D dst;\n"
    FG_GEO_GLSL
    "vec3 enc(vec3 x) { return mix(12.92 * x, 1.055 * pow(max(x, vec3(1e-5)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), x)); }\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  vec2 uv = (vec2(p) + 0.5) * pc.a.zw;\n"
    "  vec3 f = texelFetch(F, p, 0).rgb, s = enc(textureLod(S, uv, 0.0).rgb), lo = s, hi = s;\n"
    "  for (int i = 0; i < 8; i++) {\n"
    "    vec2 o = i < 4 ? vec2(i & 1, i >> 1) * 2.0 - 1.0 : (i < 6 ? vec2(i * 2 - 9, 0) : vec2(0, i * 2 - 13));\n"
    "    vec3 x = enc(textureLod(S, uv + o * pc.b.xy, 0.0).rgb); lo = min(lo, x); hi = max(hi, x);\n"
    "  }\n"
    "  vec3 d = max(max(lo - f, f - hi), vec3(0.0)); float h = smoothstep(0.03, 0.08, max(d.r, max(d.g, d.b)));\n"
    "  imageStore(dst, p, vec4(mix(f, s, step(0.01, h)), h));\n"
    "}\n";
static const char *fg_close_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D W;\n"
    "layout(binding = 6, rgba8) uniform writeonly image2D dst;\n"
    FG_GEO_GLSL
    "void main() {\n"   // HUD parts of the scenery's own colour (dark panel, dark wall): HUD on two opposite sides means HUD here
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  vec4 c = texelFetch(W, p, 0); vec2 u = (vec2(p) + 0.5) * pc.a.zw;\n"
    "  for (int i = 0; i < 16 && c.a < 1.0; i++) {\n"
    "    vec2 d = (i % 4 == 0 ? vec2(1, 0) : i % 4 == 1 ? vec2(0, 1) : i % 4 == 2 ? vec2(0.7, 0.7) : vec2(0.7, -0.7)) * pc.a.y / 1080.0 * (i < 4 ? 4.0 : i < 8 ? 9.0 : i < 12 ? 16.0 : 26.0);\n"
    "    c.a = max(c.a, min(textureLod(W, u + d * pc.a.zw, 0.0).a, textureLod(W, u - d * pc.a.zw, 0.0).a));\n"
    "  }\n"
    "  imageStore(dst, p, c);\n"
    "}\n";
static const char *fg_full_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 6, r32f) uniform writeonly image2D dst;\n"
    "layout(std430, binding = 9) readonly buffer D { uint d[]; } d;\n"
    FG_GEO_GLSL
    "float far(float d) { return clamp(pc.b.y / min(d * 2.0 - 1.0 + pc.b.x, -1e-6), 0.1, 60000.0); }\n"
    "float at(ivec2 p, int k) {\n"   // k: 0 the finished scene's depth, 1 before the see-through things
    "  ivec2 n = ivec2(pc.t[0].xy), e = min(ivec2((vec2(p) + 0.5) * pc.a.zw * pc.t[0].xy), n - 1); uint v = d.d[(e.y + k * n.y) * n.x + e.x];\n"
    "  return far(pc.b.z > 0.5 ? float(v & 0xffffffu) / 16777215.0 : uintBitsToFloat(v));\n"
    "}\n"
    "void main() {\n"   // near things drawn after the solid scenery are faded out by the game (the player at the camera): what is behind them counts
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  float z = at(p, 0), e = at(p, 1);\n"
    "  imageStore(dst, p, vec4(z < 35.0 && e > z * 1.01 ? e : z));\n"
    "}\n";
static const char *fg_dist_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D D;\n"
    "layout(binding = 6, r32f) uniform writeonly image2D dst;\n"
    FG_GEO_GLSL
    "void main() {\n"   // the nearest distance around: things take their outline (and the gaps of a lattice) along
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  vec2 u = (vec2(p) + 0.5) * pc.a.zw, s = 1.0 / vec2(textureSize(D, 0)); float z = 60000.0;\n"
    "  for (int i = 0; i < 25; i++) z = min(z, textureLod(D, u + (vec2(i % 5, i / 5) - 2.0) * 1.5 * s, 0.0).r);\n"
    "  imageStore(dst, p, vec4(z));\n"
    "}\n";
static const char *fg_own_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D LA;\n"
    "layout(binding = 1) uniform sampler2D LB;\n"
    "layout(binding = 2) uniform sampler2D ZA;\n"
    "layout(binding = 3) uniform sampler2D ZB;\n"
    "layout(binding = 4) uniform sampler2D coarse;\n"
    "layout(binding = 6, rgba16f) uniform writeonly image2D dst;\n"
    FG_GEO_GLSL
    "const vec2 K[13] = vec2[](vec2(0,0), vec2(1,0), vec2(-1,0), vec2(0,1), vec2(0,-1), vec2(2,2), vec2(-2,2), vec2(2,-2),\n"
    "                          vec2(-2,-2), vec2(3,0), vec2(-3,0), vec2(0,3), vec2(0,-3));\n"
    "vec2 u; vec3 q; float la[13], w[13], ws;\n"
    "float cost(vec2 r) {\n"
    "  vec2 e = q.xy + r; if (off(e)) return 0.06;\n"
    "  float s = 0.0;\n"
    "  for (int i = 0; i < 13; i++) s += w[i] * abs(la[i] - textureLod(LB, e + K[i] * pc.a.zw, 0.0).r);\n"
    "  return s / ws + 0.04 * min(abs(log(textureLod(ZB, e, 0.0).r / q.z)) * 3.0, 1.0) + 0.0004 * min(length(r * pc.a.xy), 12.0);\n"
    "}\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  int k = int(pc.b.x); u = (vec2(p) + 0.5) * pc.a.zw; ws = 0.0;\n"
    "  float z = textureLod(ZA, u, 0.0).r; q = toward(1 - k, world(k, u, z));\n"
    "  for (int i = 0; i < 13; i++) {\n"
    "    vec2 e = u + K[i] * pc.a.zw; la[i] = textureLod(LA, e, 0.0).r;\n"
    "    w[i] = exp(-6.0 * abs(log(textureLod(ZA, e, 0.0).r / z))) + 0.02; ws += w[i];\n"
    "  }\n"
    "  vec2 r = vec2(0.0), h, st = u - q.xy; float m = cost(r) - (mix(0.04, 0.15, smoothstep(75.0, 110.0, q.z)) + smoothstep(140.0, 200.0, q.z)), n;\n"   // (scenery: what the camera alone explains comes first)
    "  if (off(q.xy)) m = 0.0;\n"   // (left the picture)
    "  else if (textureLod(ZB, q.xy, 0.0).r < q.z * 0.93) m = min(m, 0.0);\n"   // (hidden behind something nearer)
    "  if (pc.b.y > 0.5) {\n"
    "    if (m > 0.004) for (int y = -4; y <= 4; y++) for (int x = -4; x <= 4; x++) {\n"
    "      h = vec2(x, y) * pc.a.zw; n = cost(h); if (n < m) { m = n; r = h; }\n"
    "      h += st; n = cost(h) - 0.002; if (n < m) { m = n; r = h; }\n"
    "    }\n"
    "  } else if (m > 0.002) {\n"
    "    n = cost(st) - 0.004; if (n < m) { m = n; r = st; }\n"
    "    vec2 cs = 1.0 / vec2(textureSize(coarse, 0));\n"
    "    for (int i = 0; i < 9; i++) { h = textureLod(coarse, u + vec2(i % 3 - 1, i / 3 - 1) * cs, 0.0).xy; n = cost(h); if (n < m) { m = n; r = h; } }\n"
    "    for (float s = 1.0; s > 0.2; s *= 0.5) {\n"
    "      vec2 b = r;\n"
    "      for (int i = 0; i < 8; i++) {\n"
    "        h = b + s * pc.a.zw * (i < 4 ? vec2(i & 1, i >> 1) * 2.0 - 1.0 : (i < 6 ? vec2(i * 2 - 9, 0) : vec2(0, i * 2 - 13)));\n"
    "        n = cost(h); if (n < m) { m = n; r = h; }\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  imageStore(dst, p, vec4(r, max(m, 0.0), z));\n"
    "}\n";
static const char *fg_vote_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D M;\n"
    "layout(binding = 6, rgba16f) uniform writeonly image2D dst;\n"
    FG_GEO_GLSL
    "void main() {\n"   // the motion that agrees best with the neighbours at the same distance
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy), n = ivec2(pc.a.xy);\n"
    "  if (any(greaterThanEqual(p, n))) return;\n"
    "  vec4 c = texelFetch(M, p, 0), x[25]; float w[25], best = 1e9; vec2 r = c.xy; int R = 2;\n"
    "  for (int i = 0; i < 25; i++) {\n"
    "    x[i] = texelFetch(M, clamp(p + ivec2(i % 5 - 2, i / 5 - 2) * int(pc.b.x), ivec2(0), n - 1), 0);\n"
    "    w[i] = exp(-12.0 * abs(log(x[i].w / c.w))) / (0.01 + x[i].z);\n"
    "  }\n"
    "  for (int i = 0; i < 25; i++) {\n"
    "    if (w[i] < 0.5) continue;\n"
    "    float s = 0.0;\n"
    "    for (int j = 0; j < 25; j++) s += w[j] * min(length((x[i].xy - x[j].xy) * pc.a.xy), 6.0);\n"
    "    if (i == 12) s *= 0.9;\n"
    "    if (s < best) { best = s; r = x[i].xy; }\n"
    "  }\n"
    "  vec3 g = vec3(0.0);\n"   // (then smooth, among those that agree)
    "  for (int j = 0; j < 25; j++) { float q = w[j] * smoothstep(4.0, 1.0, length((x[j].xy - r) * pc.a.xy)); g += vec3(x[j].xy, 1.0) * q; }\n"
    "  if (g.z > 0.0 && r != vec2(0.0)) r = g.xy / g.z;\n"
    "  imageStore(dst, p, vec4(r, c.zw));\n"
    "}\n";
static const char *fg_spread_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D Z;\n"
    "layout(binding = 1) uniform sampler2D M;\n"
    "layout(binding = 6, rgba16f) uniform writeonly image2D dst;\n"
    FG_GEO_GLSL
    "void main() {\n"   // each spot's own motion (of the neighbour at its distance) and distance, side by side
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  vec2 u = (vec2(p) + 0.5) * pc.a.zw; float z = texelFetch(Z, p, 0).r, g = 1e9; vec2 m = vec2(0.0);\n"
    "  ivec2 ms = textureSize(M, 0); vec2 f = u * vec2(ms) - 0.5; ivec2 i0 = ivec2(floor(f + 0.5));\n"
    "  for (int i = 0; i < 9; i++) {\n"
    "    ivec2 q = clamp(i0 + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), ms - 1); vec4 x = texelFetch(M, q, 0);\n"
    "    float d = abs(log(x.w / z)) + 0.02 * length(vec2(q) - f); if (d < g) { g = d; m = x.xy; }\n"
    "  }\n"
    "  imageStore(dst, p, vec4(m, z, 0.0));\n"
    "}\n";
static const char *fg_mesh_vert_src =
    "#version 450\n"
    "layout(binding = 0) uniform sampler2D G;\n"
    FG_GEO_GLSL
    "layout(location = 0) out vec3 s;\n"
    "layout(location = 1) flat out float torn;\n"
    "void main() {\n"   // picture k as a sheet of cells with the scene's relief, seen from the camera of the moment shown
    "  ivec2 n = ivec2(pc.a.xy) - 1; int c = gl_VertexIndex / 6, i = gl_VertexIndex % 6, k = int(pc.b.x); float t = k == 0 ? pc.b.y : 1.0 - pc.b.y;\n"
    "  ivec2 e = ivec2(c % n.x, c / n.x); float lo = 1e9, hi = 0.0; vec2 u = vec2(0.0); vec4 g = vec4(0.0);\n"
    "  ivec2 me = i == 0 ? ivec2(0) : i == 1 || i == 3 ? ivec2(1, 0) : i == 2 || i == 4 ? ivec2(0, 1) : ivec2(1);\n"
    "  for (int j = 0; j < 4; j++) {\n"
    "    ivec2 o = ivec2(j & 1, j >> 1); ivec2 y = e + o; vec4 x = texelFetch(G, y, 0); vec2 v = mix((vec2(y) + 0.5) * pc.a.zw, vec2(y) / vec2(n), vec2(equal(y, ivec2(0))) + vec2(equal(y, n))); lo = min(lo, x.z); hi = max(hi, x.z);\n"
    "    if (o == me) { u = v; g = x; }\n"
    "  }\n"
    "  torn = hi > lo * 1.1 ? 1.0 : 0.0;\n"   // (a cell between two surfaces: only where nothing else is)
    "  vec3 q = now(world(k, u, g.z)); q.xy += g.xy * t; s = vec3(u, q.z);\n"
    "  gl_Position = vec4(q.xy * 2.0 - 1.0, clamp(log2(q.z * 4.0) / 40.0, 0.0, 0.49) + 0.5 * torn, 1.0);\n"
    "}\n";
static const char *fg_mesh_src =
    "#version 450\n"
    "layout(location = 0) in vec3 s;\n"
    "layout(location = 1) flat in float torn;\n"
    "layout(location = 0) out vec4 o;\n"
    FG_GEO_GLSL
    "void main() { o = vec4(s.xy - gl_FragCoord.xy * pc.b.zw, s.z, 1.0 + torn); }\n";
static const char *fg_geo_show_src =
    "#version 450\n"
    "layout(binding = 0) uniform sampler2D A;\n"
    "layout(binding = 1) uniform sampler2D B;\n"
    "layout(binding = 2) uniform sampler2D MA;\n"
    "layout(binding = 3) uniform sampler2D MB;\n"
    "layout(binding = 4) uniform sampler2D FA;\n"
    "layout(binding = 5) uniform sampler2D FB;\n"
    FG_GEO_GLSL
    "layout(location = 0) out vec4 o;\n"
    "float edge(vec2 u) { vec2 e = min(u, 1.0 - u); return min(e.x, e.y); }\n"
    "void main() {\n"
    "  ivec2 px = ivec2(gl_FragCoord.xy); vec2 uv = gl_FragCoord.xy * pc.a.xy; float t = pc.b.y, s;\n"
    "  vec4 a = texelFetch(MA, px, 0), b = texelFetch(MB, px, 0); vec2 ua = uv + a.xy, ub = uv + b.xy;\n"   // w: 0 outside the picture, 1 seen, 2 torn
    "  vec3 ca = textureLod(A, ua, 0.0).rgb, cb = textureLod(B, ub, 0.0).rgb, d = abs(ca - cb); float l = log(max(a.z, 0.1) / max(b.z, 0.1));\n"
    "  if (a.w < 0.5 || b.w < 0.5) s = a.w > 0.5 ? 0.0 : b.w > 0.5 ? 1.0 : step(0.5, t);\n"
    "  else if (a.w != b.w) s = a.w < b.w ? 0.0 : 1.0;\n"
    "  else if (abs(l) > 0.1) s = (l < 0.0) == (a.w < 1.5) ? 0.0 : 1.0;\n"   // (the nearer surface; torn in both: what lies behind)
    "  else {\n"
    "    vec2 e = smoothstep(vec2(0.0), vec2(0.08), vec2(edge(ua), edge(ub))) + 0.001;\n"   // (no visible step where one picture ends)
    "    s = mix(t, smoothstep(0.4, 0.6, t), smoothstep(0.06, 0.2, max(d.r, max(d.g, d.b)))); s = s * e.y / (s * e.y + (1.0 - s) * e.x);\n"
    "  }\n"
    "  vec3 r = mix(ca, cb, s);\n"
    "  float h = t < 0.5 ? textureLod(A, uv, 0.0).a : textureLod(B, uv, 0.0).a;\n"
    "  if (h > 0.0) r = mix(r, t < 0.5 ? textureLod(FA, uv, 0.0).rgb : textureLod(FB, uv, 0.0).rgb, h);\n"
    "  o = vec4(r, 1.0);\n"
    "}\n";

enum { FG_GW = 640, FG_GH = 360, FG_ML = 3, FG_FW = 1920, FG_FH = 1080 };
typedef struct { VkImage img; VmaAllocation mem; VkImageView view; } FgImg;
typedef struct {   // what fg_scene kept of a picture
    FgImg s;                    // the scene without HUD
    VkFormat sf;
    uint32_t sw, sh, dw, dh;
    VkBuffer d;                 // its depth, texel by texel; then the depth before the see-through things
    VmaAllocation d_mem;
    uint64_t d_size;
    bool d24, early, valid;
    float cam[4][4], pz[2];     // view rows + (projection x, y); projection z terms
} FgScene;
static struct {
    FgScene next, s[FG_SLOTS];  // next: the frame being rendered (render thread)
    FgImg raw, world[FG_SLOTS], full[FG_SLOTS], dist[FG_SLOTS];
    bool ready[FG_SLOTS];       // world + dist made
    FgImg own[2][FG_ML], tmp[FG_ML], grid[2], seen[2], z;   // grid: motion + distance side by side; seen: what the sheets show (window size)
    VkBuffer cams;
    VmaAllocation cams_mem;
    VkDescriptorSetLayout sl;
    VkPipelineLayout pl;
    VkPipeline p_world, p_close, p_full, p_dist, p_own, p_vote, p_spread, p_mesh, p_show;
    VkSampler nst;
} fgg;

static void fg_img_free(FgImg *i) {
    if (!i->img) return;
    vkDestroyImageView(g_vk.dev, i->view, NULL);
    vmaDestroyImage(g_vk.vma, i->img, i->mem);
    memset(i, 0, sizeof *i);
}
static void fg_img(FgImg *i, VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags use) {
    fg_img_free(i);
    fg_image(f, w, h, 1, use, &i->img, &i->mem);
    i->view = fg_view(i->img, f, 0);
}
static void fg_geo_resize(void) {   // (fg_resize: device idle)
    for (int i = 0; i < FG_SLOTS; i++) {
        fg_img(&fgg.world[i], VK_FORMAT_R8G8B8A8_UNORM, fg.ext.width, fg.ext.height, VK_IMAGE_USAGE_STORAGE_BIT);
        if (!fgg.full[i].img) fg_img(&fgg.full[i], VK_FORMAT_R32_SFLOAT, FG_FW, FG_FH, VK_IMAGE_USAGE_STORAGE_BIT);
        if (!fgg.dist[i].img) fg_img(&fgg.dist[i], VK_FORMAT_R32_SFLOAT, FG_GW, FG_GH, VK_IMAGE_USAGE_STORAGE_BIT);
        fgg.s[i].valid = fgg.ready[i] = false;
    }
    fg_img(&fgg.raw, VK_FORMAT_R8G8B8A8_UNORM, fg.ext.width, fg.ext.height, VK_IMAGE_USAGE_STORAGE_BIT);
    for (int l = 0; l < FG_ML; l++) {
        for (int k = 0; k < 2; k++) fg_img(&fgg.own[k][l], VK_FORMAT_R16G16B16A16_SFLOAT, fg_lw(l), fg_lh(l), VK_IMAGE_USAGE_STORAGE_BIT);
        fg_img(&fgg.tmp[l], VK_FORMAT_R16G16B16A16_SFLOAT, fg_lw(l), fg_lh(l), VK_IMAGE_USAGE_STORAGE_BIT);
    }
    for (int k = 0; k < 2; k++) {
        if (!fgg.grid[k].img) fg_img(&fgg.grid[k], VK_FORMAT_R16G16B16A16_SFLOAT, FG_GW, FG_GH, VK_IMAGE_USAGE_STORAGE_BIT);
        fg_img(&fgg.seen[k], VK_FORMAT_R16G16B16A16_SFLOAT, fg.ext.width, fg.ext.height, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    }
    fg_img_free(&fgg.z);
    fg_image(VK_FORMAT_D32_SFLOAT, fg.ext.width, fg.ext.height, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &fgg.z.img, &fgg.z.mem);
    fgg.z.view = fg_view(fgg.z.img, VK_FORMAT_D32_SFLOAT, 0);
}
static void fg_buffer(uint64_t size, VkBufferUsageFlags use, VkBuffer *b, VmaAllocation *m) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = use | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VK_CHECK(vmaCreateBuffer(g_vk.vma, &bi, &ai, b, m, NULL));
}
#define FG_GEO_STAGES (VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
static void fg_geo_start(void) {
    const VkShaderStageFlags st = FG_GEO_STAGES;
    VkDescriptorSetLayoutBinding b[10];
    for (uint32_t i = 0; i < 10; i++)
        b[i] = (VkDescriptorSetLayoutBinding){i, i < 6 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i < 8 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                                              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, i == 6 || i == 7 ? VK_SHADER_STAGE_COMPUTE_BIT : st, NULL};
    VkDescriptorSetLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 10, .pBindings = b};
    VK_CHECK(vkCreateDescriptorSetLayout(g_vk.dev, &li, NULL, &fgg.sl));
    VkPushConstantRange pr = {st, 0, 96};
    VkPipelineLayoutCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &fgg.sl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VK_CHECK(vkCreatePipelineLayout(g_vk.dev, &pi, NULL, &fgg.pl));
    VkSamplerCreateInfo sa = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VK_CHECK(vkCreateSampler(g_vk.dev, &sa, NULL, &fgg.nst));
    fgg.p_world = fg_compute(fg_world_src, "framegen_world", fgg.pl);
    fgg.p_close = fg_compute(fg_close_src, "framegen_close", fgg.pl);
    fgg.p_full = fg_compute(fg_full_src, "framegen_full", fgg.pl);
    fgg.p_dist = fg_compute(fg_dist_src, "framegen_dist", fgg.pl);
    fgg.p_own = fg_compute(fg_own_src, "framegen_own", fgg.pl);
    fgg.p_vote = fg_compute(fg_vote_src, "framegen_vote", fgg.pl);
    fgg.p_spread = fg_compute(fg_spread_src, "framegen_spread", fgg.pl);
    fgg.p_mesh = fg_draw_pipe(fg_mesh_vert_src, fg_mesh_src, "framegen_mesh", fgg.pl, VK_FORMAT_R16G16B16A16_SFLOAT, true);
    fgg.p_show = fg_window_pipe(fg_geo_show_src, "framegen_geo_show", fgg.pl);
    fg_buffer(128, 0, &fgg.cams, &fgg.cams_mem);
}

// ---- render thread
static bool fg_depth_ok(TexBackend *d, bool *d24) {
    *d24 = d && (d->format == VK_FORMAT_X8_D24_UNORM_PACK32 || d->format == VK_FORMAT_D24_UNORM_S8_UINT);
    return d && d->image && d->samples <= 1 && (*d24 || d->format == VK_FORMAT_D32_SFLOAT_S8_UINT || d->format == VK_FORMAT_D32_SFLOAT);
}
static void fg_depth_copy(FgScene *n, TexBackend *d, int k) {   // (after a barrier) k: 0 finished scene, 1 before the see-through things
    VkBufferImageCopy bc = {.bufferOffset = k ? n->d_size / 2 : 0, .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .imageExtent = {d->width, d->height, 1}};
    vkCmdCopyImageToBuffer(vk_cmd(), d->image, VK_IMAGE_LAYOUT_GENERAL, n->d, 1, &bc);
}
static void fg_depth_room(FgScene *n, TexBackend *d) {
    uint64_t need = (uint64_t)d->width * d->height * 8;
    if (n->d && n->d_size == need) return;   // (not in use: fg_scene_give)
    if (n->d) vmaDestroyBuffer(g_vk.vma, n->d, n->d_mem);
    fg_buffer(need, 0, &n->d, &n->d_mem);
    n->d_size = need;
}
// The solid scenery is drawn (exec.c: first blended draw of the scene pass, or its depth left): keep the depth so far.
bool fg_scene_early(TexBackend *d) {
    bool d24;
    if (fg.on != 1 || !fg_depth_ok(d, &d24)) return false;
    FgScene *n = &fgg.next;
    fg_depth_room(n, d);
    vk_end_pass();
    vk_full_barrier(vk_cmd());
    fg_depth_copy(n, d, 1);
    n->early = true;
    return true;
}
// The HUD pass begins (exec.c): keep the scene's picture, its depth and camera. u = the scene pass's uniform block.
void fg_scene(TexBackend *c, TexBackend *d, const float *u) {
    bool d24;
    if (fg.on != 1 || !c || !c->image || c->samples > 1 || !fg_depth_ok(d, &d24)) return;
    FgScene *n = &fgg.next;
    if (!n->s.img || n->sw != c->width || n->sh != c->height || n->sf != c->format) {   // (not in use: fg_scene_give)
        fg_img(&n->s, c->format, c->width, c->height, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        n->sw = c->width; n->sh = c->height; n->sf = c->format;
    }
    fg_depth_room(n, d);
    n->dw = d->width; n->dh = d->height; n->d24 = d24;
    memcpy(n->cam, u, 48);
    n->cam[3][0] = u[7 * 4]; n->cam[3][1] = u[8 * 4 + 1]; n->cam[3][2] = n->cam[3][3] = 0;
    n->pz[0] = u[9 * 4 + 2]; n->pz[1] = u[9 * 4 + 3];
    vk_end_pass();
    VkCommandBuffer cb = vk_cmd();
    vk_full_barrier(cb);
    image_barrier(cb, n->s.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    VkImageCopy ic = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                      .extent = {c->width, c->height, 1}};
    vkCmdCopyImage(cb, c->image, VK_IMAGE_LAYOUT_GENERAL, n->s.img, VK_IMAGE_LAYOUT_GENERAL, 1, &ic);
    fg_depth_copy(n, d, 0);
    if (!n->early) fg_depth_copy(n, d, 1);
    n->valid = true;
}
void fg_scene_reset(void) { fgg.next.valid = fgg.next.early = false; }   // (a new frame begins)
static void fg_scene_give(int k) {   // (fg_queue, fg.mu held: slot k was free, so nothing reads its old scene any more)
    FgScene t = fgg.s[k];
    fgg.s[k] = fgg.next;
    fgg.next = t;
    fgg.next.valid = fgg.next.early = false;
    fgg.ready[k] = false;
}

// ---- framegen thread
static void fg_geo_bind(VkCommandBuffer cb, int ring, VkPipelineBindPoint bp, VkPipeline p, int nt, const VkImageView *tex, uint32_t nst,
                        VkImageView d0, VkImageView d1, VkBuffer b9, const float (*t)[4], const float ab[8]) {
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = fg.dp[ring],
                                      .descriptorSetCount = 1, .pSetLayouts = &fgg.sl};
    VkDescriptorSet ds;
    VK_CHECK(vkAllocateDescriptorSets(g_vk.dev, &ai, &ds));
    VkDescriptorImageInfo ii[8];
    VkDescriptorBufferInfo bi[2] = {{fgg.cams, 0, VK_WHOLE_SIZE}, {b9 ? b9 : fgg.cams, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[10];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 10; i++) {
        if ((i < 6 && (int)i >= nt) || (i == 6 && !d0) || (i == 7 && !d1)) continue;
        if (i < 6) ii[i] = (VkDescriptorImageInfo){nst >> i & 1 ? fgg.nst : fg.samp, tex[i], VK_IMAGE_LAYOUT_GENERAL};
        else if (i < 8) ii[i] = (VkDescriptorImageInfo){VK_NULL_HANDLE, i == 6 ? d0 : d1, VK_IMAGE_LAYOUT_GENERAL};
        w[n++] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = i, .descriptorCount = 1,
                                        .descriptorType = i < 6 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i < 8 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
                                                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                        .pImageInfo = i < 8 ? &ii[i] : NULL, .pBufferInfo = i >= 8 ? &bi[i - 8] : NULL};
    }
    vkUpdateDescriptorSets(g_vk.dev, n, w, 0, NULL);
    float pc[24] = {0};
    if (t) memcpy(pc, t, 64);
    memcpy(pc + 16, ab, 32);
    (vkCmdBindPipeline)(cb, bp, p);
    (vkCmdBindDescriptorSets)(cb, bp, fgg.pl, 0, 1, &ds, 0, NULL);
    (vkCmdPushConstants)(cb, fgg.pl, FG_GEO_STAGES, 0, 96, pc);
}
static void fg_geo_run(VkCommandBuffer cb, int ring, VkPipeline p, int nt, const VkImageView *tex, uint32_t nst, FgImg *d0, FgImg *d1, VkBuffer b9,
                       uint32_t w, uint32_t h, const float (*t)[4], float b0, float b1, float b2) {
    if (d0) fg_layout(cb, d0->img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    if (d1) fg_layout(cb, d1->img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    fg_geo_bind(cb, ring, VK_PIPELINE_BIND_POINT_COMPUTE, p, nt, tex, nst, d0 ? d0->view : VK_NULL_HANDLE, d1 ? d1->view : VK_NULL_HANDLE, b9, t,
                (float[8]){(float)w, (float)h, 1.0f / w, 1.0f / h, b0, b1, b2, 0});
    (vkCmdDispatch)(cb, (w + 7) / 8, (h + 7) / 8, 1);
}
static void fg_v3(const float (*c)[4], float o[3]) {   // camera position: -R^T t
    for (int i = 0; i < 3; i++) o[i] = -(c[0][i] * c[0][3] + c[1][i] * c[1][3] + c[2][i] * c[2][3]);
}
// The turn from camera a to b as axis * angle; false: a cut (too far apart to be one movement).
static bool fg_turn(const float (*a)[4], const float (*b)[4], float w[3]) {
    float r[3][3], p[3], q[3], d = 0;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) r[i][j] = b[i][0] * a[j][0] + b[i][1] * a[j][1] + b[i][2] * a[j][2];
    float c = (r[0][0] + r[1][1] + r[2][2] - 1) * 0.5f, an = acosf(c > 1 ? 1 : c < -1 ? -1 : c);
    float s = an < 1e-4f ? 0.5f : an / (2 * sinf(an));
    w[0] = (r[2][1] - r[1][2]) * s; w[1] = (r[0][2] - r[2][0]) * s; w[2] = (r[1][0] - r[0][1]) * s;
    fg_v3(a, p); fg_v3(b, q);
    for (int i = 0; i < 3; i++) d += (p[i] - q[i]) * (p[i] - q[i]);
    float z = a[3][1] / b[3][1];
    return an < 0.9f && d < 60.0f * 60.0f && z > 0.7f && z < 1.4f;
}
static void fg_cam_at(const float (*a)[4], const float (*b)[4], const float w[3], float t, float o[4][4]) {
    float an = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]) * t, k[3] = {0, 0, 1}, p[3], q[3];
    if (an > 1e-6f) for (int i = 0; i < 3; i++) k[i] = w[i] * t / an;
    float s = sinf(an), c = cosf(an), v = 1 - c;
    float r[3][3] = {{c + k[0] * k[0] * v, k[0] * k[1] * v - k[2] * s, k[0] * k[2] * v + k[1] * s},
                     {k[1] * k[0] * v + k[2] * s, c + k[1] * k[1] * v, k[1] * k[2] * v - k[0] * s},
                     {k[2] * k[0] * v - k[1] * s, k[2] * k[1] * v + k[0] * s, c + k[2] * k[2] * v}};
    fg_v3(a, p); fg_v3(b, q);
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) o[i][j] = r[i][0] * a[0][j] + r[i][1] * a[1][j] + r[i][2] * a[2][j];
        o[i][3] = 0;
        for (int j = 0; j < 3; j++) o[i][3] -= o[i][j] * (p[j] * (1 - t) + q[j] * t);
        o[3][i] = a[3][i] * (1 - t) + b[3][i] * t;
    }
    o[3][3] = 0;
}
static void fg_geo_pair(VkCommandBuffer cb, int ring, int ia, int ib) {
    int id[2] = {ia, ib};
    fg_barrier(cb);
    for (int k = 0; k < 2; k++) {
        int i = id[k];
        FgScene *s = &fgg.s[i];
        if (fgg.ready[i]) continue;
        fg_geo_run(cb, ring, fgg.p_world, 2, (VkImageView[]){fg.s[i].view, s->s.view}, 0, &fgg.raw, NULL, VK_NULL_HANDLE, fg.ext.width, fg.ext.height,
                   NULL, 1.0f / s->sw, 1.0f / s->sh, 0);
        fg_geo_run(cb, ring, fgg.p_full, 0, NULL, 0, &fgg.full[i], NULL, s->d, FG_FW, FG_FH,
                   (const float[4][4]){{(float)s->dw, (float)s->dh}}, s->pz[0], s->pz[1], s->d24);
        fg_barrier(cb);
        fg_geo_run(cb, ring, fgg.p_close, 1, &fgg.raw.view, 0, &fgg.world[i], NULL, VK_NULL_HANDLE, fg.ext.width, fg.ext.height, NULL, 0, 0, 0);
        fg_geo_run(cb, ring, fgg.p_dist, 1, &fgg.full[i].view, 1, &fgg.dist[i], NULL, VK_NULL_HANDLE, FG_GW, FG_GH, NULL, 0, 0, 0);
        fg_barrier(cb);
        fg_luma(cb, ring, &fg.s[i], fgg.world[i].view);
        fgg.ready[i] = true;
    }
    float c[8][4];
    memcpy(c, fgg.s[ia].cam, 64); memcpy(c + 4, fgg.s[ib].cam, 64);
    vkCmdUpdateBuffer(cb, fgg.cams, 0, sizeof c, c);
    fg_barrier(cb);
    for (int l = FG_ML - 1; l >= 0; l--) {
        uint32_t w = fg_lw(l), h = fg_lh(l);
        for (int k = 0; k < 2; k++) {
            int i = id[k], j = id[1 - k];
            fg_geo_run(cb, ring, fgg.p_own, 5, (VkImageView[]){fg.s[i].luma_mip[l], fg.s[j].luma_mip[l], fgg.full[i].view, fgg.full[j].view,
                       l < FG_ML - 1 ? fgg.own[k][l + 1].view : fg.s[i].luma_mip[l]}, 0xc, &fgg.tmp[l], NULL, VK_NULL_HANDLE, w, h, NULL, (float)k, l == FG_ML - 1, 0);
            fg_barrier(cb);
            fg_geo_run(cb, ring, fgg.p_vote, 1, &fgg.tmp[l].view, 0, &fgg.own[k][l], NULL, VK_NULL_HANDLE, w, h, NULL, 1, 0, 0);
            fg_barrier(cb);
        }
    }
    for (int k = 0; k < 2; k++)
        fg_geo_run(cb, ring, fgg.p_spread, 2, (VkImageView[]){fgg.dist[id[k]].view, fgg.own[k][0].view}, 3, &fgg.grid[k], NULL, VK_NULL_HANDLE, FG_GW, FG_GH, NULL, 0, 0, 0);
}
static void fg_geo_tick(VkCommandBuffer cb, int ring, float t, const float (*c)[4]) {   // before the window pass
    fg_barrier(cb);
    for (int k = 0; k < 2; k++) {
        VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                   .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                   .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = fgg.z.img,
                                   .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
        (vkCmdPipelineBarrier2)(cb, &di);
        fg_layout(cb, fgg.seen[k].img, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = fgg.seen[k].view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingAttachmentInfo za = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = fgg.z.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .clearValue.depthStencil.depth = 1};
        VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, fg.ext}, .layerCount = 1,
                              .colorAttachmentCount = 1, .pColorAttachments = &ca, .pDepthAttachment = &za};
        VkViewport vp = {0, 0, (float)fg.ext.width, (float)fg.ext.height, 0, 1};
        VkRect2D sc = {{0, 0}, fg.ext};
        (vkCmdBeginRendering)(cb, &ri);
        (vkCmdSetViewport)(cb, 0, 1, &vp);
        (vkCmdSetScissor)(cb, 0, 1, &sc);
        fg_geo_bind(cb, ring, VK_PIPELINE_BIND_POINT_GRAPHICS, fgg.p_mesh, 1, &fgg.grid[k].view, 1, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, c,
                    (float[8]){FG_GW, FG_GH, 1.0f / FG_GW, 1.0f / FG_GH, (float)k, t, 1.0f / fg.ext.width, 1.0f / fg.ext.height});
        (vkCmdDraw)(cb, (FG_GW - 1) * (FG_GH - 1) * 6, 1, 0, 0);
        (vkCmdEndRendering)(cb);
    }
    fg_barrier(cb);
}

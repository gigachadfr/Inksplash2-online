// Frames in between from what the game knows (included by framegen_impl.h). Splatoon 2's scene pass binds a uniform block with the
// camera (view matrix, projection), and its depth is still there when the HUD pass begins: exec.c finds both and hands over that
// moment's picture (scene without HUD), depth and camera (fg_scene). With them the scenery's place at any moment is computed, not
// guessed; only what moves by itself (players, passers-by) is searched, as a motion on top of the camera's.
//
// Per picture: "world" = the window's picture with the HUD taken out (alpha = where the HUD is), and distances on a 960x540 grid.
// Per pair: each spot's own motion, both ways (block matching over 3 levels, weighted by distance, then a vote between neighbours).
// Per window frame: both grids are thrown to the moment's camera (nearest wins), read back as "where was this spot in either
// picture", and the window pass blends the two; spots only one picture saw come from that one, spots
// neither saw continue the scenery behind. The HUD is the nearer picture's.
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
static const char *fg_dist_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 6, r32f) uniform writeonly image2D dst;\n"
    "layout(std430, binding = 9) readonly buffer D { uint d[]; } d;\n"
    FG_GEO_GLSL
    "float dist(ivec2 p) {\n"   // the nearest of the texels this cell covers (thin things keep their distance)
    "  ivec2 n = ivec2(pc.t[0].xy); float m = 1.0;\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    ivec2 e = min(ivec2((vec2(p) + vec2(i & 1, i >> 1) * 0.5 + 0.25) * pc.a.zw * pc.t[0].xy), n - 1); uint v = d.d[e.y * n.x + e.x];\n"
    "    m = min(m, pc.b.z > 0.5 ? float(v & 0xffffffu) / 16777215.0 : uintBitsToFloat(v));\n"
    "  }\n"
    "  return clamp(pc.b.y / min(m * 2.0 - 1.0 + pc.b.x, -1e-6), 0.1, 60000.0);\n"
    "}\n"
    "void main() {\n"   // b: projection z terms, b.z: 24-bit integers / floats; t[0].xy: the depth picture's size
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  float z = dist(p);\n"
    "  if (z < 20.0) {\n"   // right at the camera the game fades things out: take the distances around them
    "    float s = 0.0, w = 0.0;\n"
    "    for (int i = 0; i < 16; i++) {\n"
    "      vec2 d = vec2(cos(float(i) * 0.3927), sin(float(i) * 0.3927));\n"
    "      for (float r = 4.0; r < 700.0; r = r * 1.15 + 2.0) {\n"
    "        ivec2 e = ivec2(vec2(p) + d * r); if (any(lessThan(e, ivec2(0))) || any(greaterThanEqual(vec2(e), pc.a.xy))) break;\n"
    "        float x = dist(e); if (x >= 20.0) { s += 1.0 / (x * r); w += 1.0 / r; break; }\n"
    "      }\n"
    "    }\n"
    "    z = w > 0.0 ? w / s : 60000.0;\n"
    "  }\n"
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
    "  vec2 r = vec2(0.0), h, st = u - q.xy; float m = cost(r) - 0.025, n;\n"   // (scenery: what the camera alone explains comes first)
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
    "  imageStore(dst, p, vec4(r, c.zw));\n"
    "}\n";
static const char *fg_throw_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D Z;\n"
    "layout(binding = 1) uniform sampler2D M;\n"
    "layout(std430, binding = 9) buffer O { uint o[]; } o;\n"
    FG_GEO_GLSL
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy), n = ivec2(pc.a.xy);\n"
    "  if (any(greaterThanEqual(p, n))) return;\n"
    "  int k = int(pc.b.x); vec2 u = (vec2(p) + 0.5) * pc.a.zw; float z = texelFetch(Z, p, 0).r, t = pc.b.y;\n"
    "  ivec2 ms = textureSize(M, 0); vec2 f = u * vec2(ms) - 0.5; ivec2 i0 = ivec2(floor(f)); vec4 m = vec4(0.0); float g = 1e9;\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    ivec2 q = clamp(i0 + ivec2(i & 1, i >> 1), ivec2(0), ms - 1); vec4 x = texelFetch(M, q, 0);\n"
    "    float d = abs(log(x.w / z)) + 0.02 * length(vec2(q) - f); if (d < g) { g = d; m = x; }\n"
    "  }\n"
    "  vec3 q = now(world(k, u, z)); q.xy += m.xy * (k == 0 ? t : 1.0 - t);\n"
    "  ivec2 e = ivec2(floor(q.xy * pc.a.xy)); if (q.z < 0.0 || any(lessThan(e, ivec2(0))) || any(greaterThanEqual(e, n))) return;\n"
    "  uint d = uint(clamp(log2(q.z * 4.0) * 240.0, 0.0, 4095.0));\n"
    "  atomicMin(o.o[(k * n.y + e.y) * n.x + e.x], d << 20 | uint(p.y * n.x + p.x));\n"
    "}\n";
static const char *fg_where_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D ZA;\n"
    "layout(binding = 1) uniform sampler2D ZB;\n"
    "layout(binding = 2) uniform sampler2D MA;\n"
    "layout(binding = 3) uniform sampler2D MB;\n"
    "layout(binding = 6, rgba16f) uniform writeonly image2D dst;\n"
    "layout(binding = 7, rg16f) uniform writeonly image2D dz;\n"
    "layout(std430, binding = 9) readonly buffer O { uint o[]; } o;\n"
    FG_GEO_GLSL
    "ivec2 n;\n"
    "vec3 side(int k, ivec2 p) {\n"   // where this spot is in picture k (offset), its distance
    "  uint v = o.o[(k * n.y + p.y) * n.x + p.x];\n"
    "  for (int i = 0; i < 4; i++) {\n"   // (a crack: nearer things on both sides of it cover it)
    "    ivec2 d = i == 0 ? ivec2(1, 0) : i == 1 ? ivec2(0, 1) : i == 2 ? ivec2(1, 1) : ivec2(1, -1), e = p + d, f = p - d;\n"
    "    if (any(lessThan(min(e, f), ivec2(0))) || any(greaterThanEqual(max(e, f), n))) continue;\n"
    "    uint x = o.o[(k * n.y + e.y) * n.x + e.x], y = o.o[(k * n.y + f.y) * n.x + f.x];\n"
    "    if (x == 0xffffffffu || y == 0xffffffffu || abs(int(x >> 20) - int(y >> 20)) > 40) continue;\n"
    "    x = max(x, y); if (v == 0xffffffffu || (x >> 20) + 24u < (v >> 20)) v = x;\n"
    "  }\n"
    "  if (v == 0xffffffffu) return vec3(0.0, 0.0, 65000.0);\n"
    "  uint id = v & 0xfffffu; ivec2 s = ivec2(int(id) % n.x, int(id) / n.x);\n"
    "  vec2 u = (vec2(s) + 0.5) * pc.a.zw; float t = pc.b.y;\n"
    "  float z = k == 0 ? texelFetch(ZA, s, 0).r : texelFetch(ZB, s, 0).r;\n"
    "  ivec2 ms = textureSize(MA, 0); vec2 f = u * vec2(ms) - 0.5; ivec2 i0 = ivec2(floor(f)); vec4 m = vec4(0.0); float g = 1e9;\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    ivec2 q = clamp(i0 + ivec2(i & 1, i >> 1), ivec2(0), ms - 1); vec4 x = k == 0 ? texelFetch(MA, q, 0) : texelFetch(MB, q, 0);\n"
    "    float d = abs(log(x.w / z)) + 0.02 * length(vec2(q) - f); if (d < g) { g = d; m = x; }\n"
    "  }\n"
    "  vec3 q = now(world(k, u, z)); q.xy += m.xy * (k == 0 ? t : 1.0 - t);\n"
    "  return vec3(u - q.xy, min(q.z, 60000.0));\n"
    "}\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy); n = ivec2(pc.a.xy);\n"
    "  if (any(greaterThanEqual(p, n))) return;\n"
    "  vec3 a = side(0, p), b = side(1, p);\n"
    "  imageStore(dst, p, vec4(a.xy, b.xy)); imageStore(dz, p, vec4(a.z, b.z, 0.0, 0.0));\n"
    "}\n";
static const char *fg_fill_src =
    "#version 450\n"
    "layout(local_size_x = 8, local_size_y = 8) in;\n"
    "layout(binding = 0) uniform sampler2D M;\n"
    "layout(binding = 1) uniform sampler2D Z;\n"
    "layout(binding = 6, rgba16f) uniform writeonly image2D dst;\n"
    "layout(binding = 7, rg16f) uniform writeonly image2D dz;\n"
    FG_GEO_GLSL
    "bool seen(ivec2 e, out vec2 z, out vec4 m) {\n"
    "  if (any(lessThan(e, ivec2(0))) || any(greaterThanEqual(vec2(e), pc.a.xy))) return false;\n"
    "  z = texelFetch(Z, e, 0).rg; m = texelFetch(M, e, 0); vec2 uv = (vec2(e) + 0.5) * pc.a.zw;\n"
    "  if (off(uv + m.xy)) z.x = 65000.0;\n"
    "  if (off(uv + m.zw)) z.y = 65000.0;\n"
    "  return min(z.x, z.y) < 64000.0;\n"
    "}\n"
    "void main() {\n"   // spots neither picture saw: the scenery behind, continued from the farthest side
    "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
    "  if (any(greaterThanEqual(vec2(p), pc.a.xy))) return;\n"
    "  vec2 z, bz = vec2(65000.0); vec4 m, bm = vec4(0.0);\n"
    "  if (seen(p, z, m)) { bz = z; bm = m; }\n"
    "  else {\n"
    "    float best = -1.0;\n"
    "    for (int i = 0; i < 16; i++) {\n"
    "      vec2 d = vec2(cos(float(i) * 0.3927), sin(float(i) * 0.3927));\n"
    "      for (float r = 1.0; r < 160.0; r += 1.0 + r * 0.12) {\n"
    "        ivec2 e = p + ivec2(round(d * r)); if (!seen(e, z, m)) continue;\n"
    "        float s = floor(log2(min(z.x, z.y))) - 0.3 * log2(r + 1.0);\n"
    "        if (s > best) {\n"
    "          best = s;\n"
    "          bz = z; bm = m + (vec2(e - p) * pc.a.zw).xyxy;\n"
    "        }\n"
    "        break;\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  imageStore(dst, p, bm); imageStore(dz, p, vec4(bz, 0.0, 0.0));\n"
    "}\n";
static const char *fg_geo_show_src =
    "#version 450\n"
    "layout(binding = 0) uniform sampler2D A;\n"
    "layout(binding = 1) uniform sampler2D B;\n"
    "layout(binding = 2) uniform sampler2D M;\n"
    "layout(binding = 3) uniform sampler2D Z;\n"
    "layout(binding = 4) uniform sampler2D FA;\n"
    "layout(binding = 5) uniform sampler2D FB;\n"
    FG_GEO_GLSL
    "layout(location = 0) out vec4 o;\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy * pc.a.xy; float t = pc.b.y;\n"
    "  vec2 ms = vec2(textureSize(M, 0)), f = uv * ms - 0.5; ivec2 i0 = ivec2(floor(f)); f -= vec2(i0);\n"
    "  vec3 r = vec3(0.0); float best = 1e9;\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    ivec2 k = ivec2(i & 1, i >> 1), q = clamp(i0 + k, ivec2(0), ivec2(ms) - 1);\n"
    "    vec4 m = texelFetch(M, q, 0); vec2 z = texelFetch(Z, q, 0).rg, ua = uv + m.xy, ub = uv + m.zw;\n"
    "    bool va = z.x < 64000.0 && !off(ua), vb = z.y < 64000.0 && !off(ub);\n"
    "    vec2 w = abs(vec2(k) - f); float e = 0.1 * (w.x + w.y) + 0.03 * log2(min(z.x, z.y)); vec3 x;\n"
    "    vec3 ca = textureLod(A, ua, 0.0).rgb, cb = textureLod(B, ub, 0.0).rgb;\n"
    "    if (va && vb) {\n"
    "      vec3 d = abs(ca - cb); float g = max(d.r, max(d.g, d.b)), l = log(z.x / z.y); e += g;\n"
    "      float s = mix(t, smoothstep(0.35, 0.65, t), smoothstep(0.06, 0.2, g));\n"
    "      if (abs(l) > 0.08) s = l < 0.0 ? 0.0 : 1.0;\n"
    "      x = mix(ca, cb, s);\n"
    "    } else if (va) { x = ca; e += 0.15; }\n"
    "    else if (vb) { x = cb; e += 0.15; }\n"
    "    else { x = mix(textureLod(A, uv, 0.0).rgb, textureLod(B, uv, 0.0).rgb, step(0.5, t)); e += 1.0; }\n"
    "    if (e < best) { best = e; r = x; }\n"
    "  }\n"
    "  float h = t < 0.5 ? textureLod(A, uv, 0.0).a : textureLod(B, uv, 0.0).a;\n"
    "  if (h > 0.0) {\n"
    "    vec3 a = textureLod(FA, uv, 0.0).rgb, b = textureLod(FB, uv, 0.0).rgb; r = mix(r, t < 0.5 ? a : b, h);\n"
    "  }\n"
    "  o = vec4(r, 1.0);\n"
    "}\n";

enum { FG_GW = 960, FG_GH = 540, FG_ML = 3 };
typedef struct { VkImage img; VmaAllocation mem; VkImageView view; } FgImg;
typedef struct {   // what fg_scene kept of a picture
    FgImg s;                    // the scene without HUD
    VkFormat sf;
    uint32_t sw, sh, dw, dh;
    VkBuffer d;                 // its depth, texel by texel
    VmaAllocation d_mem;
    uint64_t d_size;
    bool d24, valid;
    float cam[4][4], pz[2];     // view rows + (projection x, y); projection z terms
} FgScene;
static struct {
    FgScene next, s[FG_SLOTS];  // next: the frame being rendered (render thread)
    FgImg raw, world[FG_SLOTS], dist[FG_SLOTS];
    bool ready[FG_SLOTS];       // world + dist made
    FgImg own[2][FG_ML], tmp[FG_ML], where[2], whz[2];   // where: read back, then with the unseen spots filled
    VkBuffer cams, grid;
    VmaAllocation cams_mem, grid_mem;
    VkDescriptorSetLayout sl;
    VkPipelineLayout pl;
    VkPipeline p_world, p_close, p_dist, p_own, p_vote, p_throw, p_where, p_fill, p_show;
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
        if (!fgg.dist[i].img) fg_img(&fgg.dist[i], VK_FORMAT_R32_SFLOAT, FG_GW, FG_GH, VK_IMAGE_USAGE_STORAGE_BIT);
        fgg.s[i].valid = fgg.ready[i] = false;
    }
    fg_img(&fgg.raw, VK_FORMAT_R8G8B8A8_UNORM, fg.ext.width, fg.ext.height, VK_IMAGE_USAGE_STORAGE_BIT);
    for (int l = 0; l < FG_ML; l++) {
        for (int k = 0; k < 2; k++) fg_img(&fgg.own[k][l], VK_FORMAT_R16G16B16A16_SFLOAT, fg_lw(l), fg_lh(l), VK_IMAGE_USAGE_STORAGE_BIT);
        fg_img(&fgg.tmp[l], VK_FORMAT_R16G16B16A16_SFLOAT, fg_lw(l), fg_lh(l), VK_IMAGE_USAGE_STORAGE_BIT);
    }
    for (int k = 0; k < 2 && !fgg.where[k].img; k++) {
        fg_img(&fgg.where[k], VK_FORMAT_R16G16B16A16_SFLOAT, FG_GW, FG_GH, VK_IMAGE_USAGE_STORAGE_BIT);
        fg_img(&fgg.whz[k], VK_FORMAT_R16G16_SFLOAT, FG_GW, FG_GH, VK_IMAGE_USAGE_STORAGE_BIT);
    }
}
static void fg_buffer(uint64_t size, VkBufferUsageFlags use, VkBuffer *b, VmaAllocation *m) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = use | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VK_CHECK(vmaCreateBuffer(g_vk.vma, &bi, &ai, b, m, NULL));
}
static void fg_geo_start(void) {
    const VkShaderStageFlags st = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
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
    fgg.p_dist = fg_compute(fg_dist_src, "framegen_dist", fgg.pl);
    fgg.p_own = fg_compute(fg_own_src, "framegen_own", fgg.pl);
    fgg.p_vote = fg_compute(fg_vote_src, "framegen_vote", fgg.pl);
    fgg.p_throw = fg_compute(fg_throw_src, "framegen_throw", fgg.pl);
    fgg.p_where = fg_compute(fg_where_src, "framegen_where", fgg.pl);
    fgg.p_fill = fg_compute(fg_fill_src, "framegen_fill", fgg.pl);
    fgg.p_show = fg_window_pipe(fg_geo_show_src, "framegen_geo_show", fgg.pl);
    fg_buffer(128, 0, &fgg.cams, &fgg.cams_mem);
    fg_buffer((uint64_t)FG_GW * FG_GH * 8, 0, &fgg.grid, &fgg.grid_mem);
}

// ---- render thread
// The HUD pass begins (exec.c): keep the scene's picture, its depth and camera. u = the scene pass's uniform block.
void fg_scene(TexBackend *c, TexBackend *d, const float *u) {
    if (fg.on != 1 || !c || !d || !c->image || !d->image || c->samples > 1 || d->samples > 1) return;
    bool d24 = d->format == VK_FORMAT_X8_D24_UNORM_PACK32 || d->format == VK_FORMAT_D24_UNORM_S8_UINT;
    if (!d24 && d->format != VK_FORMAT_D32_SFLOAT_S8_UINT && d->format != VK_FORMAT_D32_SFLOAT) return;
    FgScene *n = &fgg.next;
    if (!n->s.img || n->sw != c->width || n->sh != c->height || n->sf != c->format) {   // (not in use: fg_scene_give)
        fg_img(&n->s, c->format, c->width, c->height, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        n->sw = c->width; n->sh = c->height; n->sf = c->format;
    }
    uint64_t need = (uint64_t)d->width * d->height * 4;
    if (!n->d || n->d_size != need) {
        if (n->d) vmaDestroyBuffer(g_vk.vma, n->d, n->d_mem);
        fg_buffer(need, 0, &n->d, &n->d_mem);
        n->d_size = need;
    }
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
    VkBufferImageCopy bc = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .imageExtent = {d->width, d->height, 1}};
    vkCmdCopyImageToBuffer(cb, d->image, VK_IMAGE_LAYOUT_GENERAL, n->d, 1, &bc);
    n->valid = true;
}
void fg_scene_reset(void) { fgg.next.valid = false; }   // (a new frame begins)
static void fg_scene_give(int k) {   // (fg_queue, fg.mu held: slot k was free, so nothing reads its old scene any more)
    FgScene t = fgg.s[k];
    fgg.s[k] = fgg.next;
    fgg.next = t;
    fgg.next.valid = false;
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
    VkDescriptorBufferInfo bi[2] = {{fgg.cams, 0, VK_WHOLE_SIZE}, {b9 ? b9 : fgg.grid, 0, VK_WHOLE_SIZE}};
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
    (vkCmdPushConstants)(cb, fgg.pl, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 96, pc);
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
        fg_geo_run(cb, ring, fgg.p_dist, 0, NULL, 0, &fgg.dist[i], NULL, s->d, FG_GW, FG_GH,
                   (const float[4][4]){{(float)s->dw, (float)s->dh}}, s->pz[0], s->pz[1], s->d24);
        fg_barrier(cb);
        fg_geo_run(cb, ring, fgg.p_close, 1, &fgg.raw.view, 0, &fgg.world[i], NULL, VK_NULL_HANDLE, fg.ext.width, fg.ext.height, NULL, 0, 0, 0);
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
            fg_geo_run(cb, ring, fgg.p_own, 5, (VkImageView[]){fg.s[i].luma_mip[l], fg.s[j].luma_mip[l], fgg.dist[i].view, fgg.dist[j].view,
                       l < FG_ML - 1 ? fgg.own[k][l + 1].view : fg.s[i].luma_mip[l]}, 0xc, &fgg.tmp[l], NULL, VK_NULL_HANDLE, w, h, NULL, (float)k, l == FG_ML - 1, 0);
            fg_barrier(cb);
            fg_geo_run(cb, ring, fgg.p_vote, 1, &fgg.tmp[l].view, 0, &fgg.own[k][l], NULL, VK_NULL_HANDLE, w, h, NULL, 1, 0, 0);
            fg_barrier(cb);
        }
    }
}
static void fg_geo_tick(VkCommandBuffer cb, int ring, int ia, int ib, float t, const float (*c)[4]) {   // before the window pass
    fg_barrier(cb);
    vkCmdFillBuffer(cb, fgg.grid, 0, VK_WHOLE_SIZE, 0xffffffffu);
    fg_barrier(cb);
    for (int k = 0; k < 2; k++)
        fg_geo_run(cb, ring, fgg.p_throw, 2, (VkImageView[]){fgg.dist[k ? ib : ia].view, fgg.own[k][0].view}, 3, NULL, NULL, VK_NULL_HANDLE, FG_GW, FG_GH, c, (float)k, t, 0);
    fg_barrier(cb);
    fg_geo_run(cb, ring, fgg.p_where, 4, (VkImageView[]){fgg.dist[ia].view, fgg.dist[ib].view, fgg.own[0][0].view, fgg.own[1][0].view}, 15, &fgg.where[0], &fgg.whz[0],
               VK_NULL_HANDLE, FG_GW, FG_GH, c, 0, t, 0);
    fg_barrier(cb);
    fg_geo_run(cb, ring, fgg.p_fill, 2, (VkImageView[]){fgg.where[0].view, fgg.whz[0].view}, 3, &fgg.where[1], &fgg.whz[1], VK_NULL_HANDLE, FG_GW, FG_GH, c, 0, t, 0);
    fg_barrier(cb);
}

# Ink (paint) and swimming — investigation notes (2026-11-25)

Local Arch Linux build (no Podman), RTX 3060 Ti, NVIDIA 615. Work tree: `~/Documents/splat/work`
(`data/`, `gen/`, `build/`, `deps/`, `re/` = analysis scripts), launcher `~/Documents/splat/inksplash2.sh`
(state + log: `~/.local/share/inksplash2/run/splat2.log`).

## Fixed

1. **Vertical aim with a gyro-less pad** (`runtime/hle_hid.cpp`): Splatoon 2's default motion controls take the
   camera pitch from the gyro only. `stick_gyro()` turns the right stick's vertical axis (and mouse) into a pad
   pitch. `GetSixAxisSensorStates` must fill **all n (16) states**: `sead::NinSixAxisSensorAddon::calc`
   (`main 0x13979e0`) drops the whole batch if any state has a zero accelerometer or an exact identity
   direction. Env: `TOTK_STICK_GYRO=0`, `TOTK_STICK_GYRO_SPEED`, `TOTK_STICK_GYRO_INVERT`. Also `TOTK_PAD_NAME`.
2. **Ink never stuck / dotted / erased when re-painted** (`runtime/nvn/vulkan/exec.c`, feedback views):
   the paint shaders (`fs 8e03e6621cbfdbca` floor = layer 4, `8ed985604de955d3` etc. walls = layers 0-3) read the
   1600x1600x5 RGBA8 paint map they render into as a `sampler2DArray`. A live colour-attachment feedback read got
   a 2D view of layer 0, or `vk_dummy_view(2D_ARRAY)` for array samplers ("rare" in TotK) -> old ink read as 0.
   Now `feedback_view_arr[]` = a 2D-array view of all layers. **Confirmed by the user: ink paints and stays.**
3. **Real occlusion queries** (`LARECOMP_OCCLUSION=real`, default in the launcher): `nvnCommandBufferResetCounter`
   was a stub and `SAMPLES_PASSED` reports were faked (+4096). Now `CMD_RESET_COUNTER`, every draw while counting
   is wrapped in a Vulkan occlusion query (ring of 65536, host reset, `occlusionQueryPrecise`, queued through vkq
   `QOP_QBEGIN/QEND`), reports are summed once their submission finished (`occl_resolve`: after every GPU wait,
   at the end of `renderer_wait_seq`, at present). No provisional 0 any more.
   Query result timing (2026-11-25, second session): `Lp::Utl::QueryInfoBuffer` (`reserveGPUInfo 0x12bc9d0` zeroes the
   16-byte slot, `hasValidResult 0x12bc7d4` = timestamp at +8 != 0, `popResult 0x12bc85c` reads +0 then zeroes the
   slot). The runtime wrote the timestamp (and the old fake value) at translation time and the real count later -> the
   game took fake/early values ("squid tries to sink at random"). Now value + timestamp are written together when the
   submission has finished (`occl_resolve`), never earlier.
   Floor ink detection = queries on the field paint map itself (layer 4: `fs 8e03e6...` full-layer quad, stencil EQUAL
   team 1 / 2, the field D24S8 is 1600x1600x5, one layer per paint layer — the runtime binds the right layer). The
   32x192 / 80x384 / 104x400 targets are ObjPaint textures of objects (boxes), not the player's monitor.
4. `LARECOMP_VRAM_CAP_MB=4500` in the launcher: without it the game filled VRAM and the NVIDIA driver wedged
   (NV_ERR_NO_MEMORY then NV_ERR_STATE_IN_USE: no Vulkan device until reboot).

## Still broken: the squid does not sink into ink (only "tries" at random moments)

How detection works (static RE of `main`):
- `Game::PaintMgr::createJobPixelMonitor_` -> `PaintDrawJob::drawTexturePixelMonitor_` (`0x84b2a0`) iterates the
  job's monitors and calls `PixelMonitorDiskBase::checkPixel` (`0x86b7a0`): an `Lp::Utl::QueryScope` (occlusion
  query) around `drawForMonitor` -> `PaintDrawCommandMgr::drawPaintCommand` with the monitor's own command.
- The observed monitor draws: RT 32x192 / 80x384 / 104x400 f0xd (+ D24S8 e.g. `1098bf8800`), colour mask 0,
  stencil EQUAL ref 1 / 2 (cm 3, ops keep), fs `8e03e6621cbfdbca`, textures t0 = 32x192 f0x1 (`1098c06000`,
  rendered only at load), t1 = 4x4, t2 = the monitor RT itself. Reports go to `1098c2a000 + 0x120*i` (+0x40).
- During play nothing writes these monitor textures (no colour, no stencil writes, no copies: TEX_WATCH run),
  only the 2 query draws per frame. So either the counts come from the monitor's stencil set by a clear, or the
  monitor data must be refreshed by a path not seen yet (CPU writes into a texture the backend thinks GPU-owned?
  `1098c06000` is "owned 1 up 0" after its load-time renders -> later CPU writes would never be uploaded).

Next steps: read the `[occlr]` per-report log (address, draws, sum, frame) while the squid stands in ink; check
whether the monitor's t0 (32x192 R8) guest memory changes during play (CPU-written) -> if so, re-upload
GPU-owned textures whose guest memory changed (`upload_texture` is skipped for `gpu_owned`).

## Debug tools added (all env, off by default)
- `LARECOMP_LOG_PAINT=1` `[paint]` colour/stencil-writing draws into big square or monitor-shaped targets.
- `LARECOMP_OCCL_LOG=1` `[occlr]` resolved query reports.
- `LARECOMP_LOG_CHMASK=1` `[chmask]` channel-mask binders (lr).
- `LARECOMP_PAINT_DUMP=<fs hash>:<layer>[:<tex>]` saves that shader's texture at present -> `build/paint_*.png`.
- `[draw]   dsfull ...` line in debug frames (full depth/stencil state + depth address).
- `LARECOMP_VK_WB_ALWAYS=1` write back re-rendered targets every frame (no effect on ink; off).
- `work/re/`: `dis.py`, `syms.py`, `grepsym.py`, `xref.py` (capstone + dynsym of `main`), `passes.py`
  (debug-frame pass/texture summary), `scen*.txt` (input_sequencer scripts to reach the tutorial).

## Session 3 (2026-11-25): tutorial finished; sound; shadows

- Ink / swim / wall climb confirmed working by the user (tutorial completed). Open: the game will not leave the end of
  the two idols' dialogue in Inkopolis (no freeze). Also: face randomly not drawn at some launches (user: random).
- **Sound** (`runtime/hle_audio.cpp`): Splatoon 2's older SDK calls `AcquireVoiceSlot` WITHOUT the BehaviorOptions
  argument (different mangled name) -> no voice ever existed. Added it + `GetVoicePlayState`, `GetVoiceNodeId`,
  `GetSinkNodeId`, `GetSubMixNodeId`, `GetAuxSampleRate` (48000), rendering-time-limit, PerformanceInfo, circular
  sink stubs. The game's Aux effects (sub mix + final mix; game-side DSP, ReadAuxSendBuffer/WriteAuxReturnBuffer)
  return silence -> `TOTK_AUX=bypass` in the launcher (sound OK, game-side reverb/limiter lost). TODO: why the
  aux return is silent (send rms logged 0; in/out channel map via SetAuxInputOutput, 6 ch).
- **Shadows**: `TOTK_SHADOW_SCALE` defaults to 2 in the runtime (TotK); Splatoon's shadow filtering then blackens
  self-shadowed areas (left eye under the hair on the PlayerMake screen). Launcher sets 1. World still too dark ->
  ambient. Ambient light probes = 14-cube array 256x256x84 R11G11B10F (`10905bd000`) filled at load by copies
  face by face with CopyRegion z ("z 72+1"): `copy_texture` ignored region z -> fixed (A/B env
  `LARECOMP_COPY_IGNORE_Z=1`). No visible change in the tutorial alley.
- Script tip (user): press Y in the gyro tutorial (camera reset aims at the target) -> `work/re/scen_y.txt` reaches
  "Shoot with ZR". PlayerMake (first A) shows a character up close: `work/re/scen_pm.txt`.
- **Dark world in shadow — FIXED** (`textures.c vk_view`): shaders declare `samplerCubeArray` but the game binds single
  cubes (256x256x6 RGBA16F / fmt 0x44 environment cubes) -> "[tex] type mismatch: want 6 have 3" -> black dummy view.
  Now a CUBE_ARRAY view of the cube's 6 faces (and CUBE from a cube array). Tutorial alley much brighter.
  Still open: eyes black in shadow (girl's eyes fully black on PlayerMake), ink-tank glow draws a red rectangle.
- **Town ran 2x fast — FIXED (launcher)**: `TOTK_FPS=60` forced present interval 1; Inkopolis runs at interval 2
  (30 fps) on hardware and the game steps per frame. Launcher now `TOTK_FPS=0` (game's own pacing: 30 town, 60 battle).
- Test save: copy of the user's save in `work/re/save_backup/save/save.dat`; `work/re/scen_town.txt` (title needs
  ZL+ZR, then A) reaches the plaza. Always run tests on a COPY (`TOTK_STATE=<dir>` with `<dir>/userdata/save`).
- **Shadow-compare reads of colour textures** (`exec.c shadow_copies_prepare / shadow_copy_update`): lights without a
  shadow map bind a 4x4 R32F (fmt 0xa, all zero) to a `sampler2DShadow` (eye shader fs `0c4205d03481fb90`, t8;
  also material shaders). Vulkan compare on a colour image is undefined (NVIDIA -> 0 = light off). Now sampled
  through a D32F (R16 -> D16) copy made before the pass, once per frame (`LARECOMP_NO_SHADOW_COPY=1` = off).
  Boy's shadowed eye now visible on PlayerMake. Girl's eyes still black: the eye surface IS drawn (specular
  highlight), its colour is exactly 0. Not the probe array (83/84 faces filled), not t9 (64x64x2 RGBA16F, both
  layers filled). Per-character eye textures t0 (128x128 fmt 0x4c) / t5 (fmt 0x48) differ only in content.
- Debug: `LARECOMP_PAINT_DUMP=<fs>:<layer>:<tex>` + `LARECOMP_PAINT_DUMP_ALL=1` (all layers once),
  `LARECOMP_LOG_COPYZ=1`, eye/hair identified with `LARECOMP_SKIP_FSHASH`.
- **Black eyes / dark characters in shadow — FIXED (launcher `LARECOMP_SYNC_SHADERS=1`)**: the game renders a 128x128
  RG16 BRDF LUT (`108fbae000`, its own GPU-only pool) ONCE at load (frame ~455). The runtime skips draws whose program
  is not compiled yet ("[hold] ... skipped: program N") -> that one-shot draw was lost, the LUT stayed 0 -> no
  image-based (environment) light -> everything in shadow black, eyes first. Sync compile renders it. Better runtime
  fix for upstream: never skip draws into off-screen targets (or replay them) instead of a global sync.
- **Characters ignored building shadows (cloud shadows worked) — FIXED** (`objects.c nvnChannelMaskStateSetChannelMask`):
  characters read the B channel of the screen-space shadow mask (fs `36d4490c2adee991`: G = cascades, B = VSM from a
  2048x2048 RG32 static shadow map rendered once at load). Its per-channel blur goes through an R32F temp and writes
  back with colour mask R (1) then G (2); `sead::GraphicsContext::apply` passes the packed r,g,b,a word as the r
  argument and the HLE tested the whole register -> r always true -> mask 3 -> G copied into R (moments R == G ->
  variance huge -> no shadow). Now only the low byte of each NVNboolean counts. User found it (clouds vs buildings).

## Session 4 (2026-11-25): ambient light — the real cause of dark shadows / invisible eyes / "oily" characters

- **FIXED** (`exec.c`, viewport of point draws, `LARECOMP_POINT_NUDGE`, default 1/64 px): the whole diffuse ambient light
  is a spherical-harmonics set in the world/character shaders' cb (GLSL `cb8[32..38]` = guest fs cb slot 5). The game
  computes it on the GPU: `fs 583aef3acd040401` clears 7 linear 8x8 RGBA32F targets (`1090d52000 + i*0x400`, flags 0x40),
  then `fs c48363d9c13ec84a` draws **98304 points** (instanced, `gl_Position = (0,0,0,1)`) with additive blending, each
  sampling the environment cube. `Cmn::IrradianceMap::readSHTextures_` (`main 0xa1ab4`) -> `Cmn::SH2RgbTexture::
  getTextureColor` (`0xa28f4`) reads **texel (4,4)** of each target from memory -> `Cmn::AppUBOMgr::updateSHParam`.
  NDC (0,0) is the corner between texels 3 and 4: Maxwell covers (4,4), Vulkan/NVIDIA covered (3,3) -> the CPU read 0
  -> SH all zero after load (only the boot default at frame ~55 was non-zero) -> no diffuse ambient anywhere: shadows
  ~15x too dark, eyes black in shadow, only specular left ("oily"). Points are now shifted +1/64 px in window x/y.
  Verified: SH cb non-zero in town, PlayerMake girl's eyes visible, town shadows much lighter.
- Ruled out on the way: probe cube array (14 cubes, 13 = empty slot), the BC3 RGBM env capture (decode `rgb * a^4 * 1024`,
  self-consistent with the main view's sky HDR ~0.05/0.11/0.21), BRDF LUT, LTC LUT (64x64x2), BC5 signedness (UNORM = noise),
  t6 2x2x5 RG8 (= ink coverage, 0 without ink is correct), `LARECOMP_VK_WB_ALWAYS`.
- New debug tools: `LARECOMP_PAINT_DUMP_LEVELS=1` (every mip, float `[passstat]`; note: alpha of those dumps is forced 1),
  `LARECOMP_PAINT_DUMP_AFTER=<frame>`, `LARECOMP_GLSL_SWAP_TEXT=<dir>` (`N.from.glsl` exact text -> `N.to.glsl`; works for
  short shaders whose prog hash differs from the draw "fs hash"), `LARECOMP_GLSL_SWAP` also tries the draw-time hash,
  `LARECOMP_GLSL_SWAP_LOG`, `LARECOMP_CB_DUMP=<fs hash>:<stage>:<slot>`, `LARECOMP_LOG_CLEARTEX`, TEX_WATCH now logs the
  drawing shader ("draw into"), guest nonzero bytes, and RGBA32F linear write-back texels. `LARECOMP_DEBUG_PROBE=x,yr`
  (existing) + R11G11B10 decode = per-draw pixel values (hex printed byte-wise: decode little-endian).
- Still open: lights drawn as rectangles (ink tank glow etc.), random missing face, jellyfish stretch, aux audio.

## Session 5 (2026-11-25): lights drawn as rectangles — FIXED (sampler dedup)

- Ink tank glow (tutorial) = one effect quad, fs `7eaeacab2b2f12df` (vs `1021c78800`): alpha = tex0.a + tex1.a. tex1 = 128x128
  R8 star (view swizzle RRRR), tex0 = 32x32 BC5 (`101f1e2000`, view RRRG) holding a QUARTER of a radial glow (centre at
  UV (1,1)); the VS maps the quad to UV 0..2 (cb9[53] = 2,2,1,1) and the emitter's sampler is mirror/mirror -> a full
  round glow on the console. We sampled it with sampler id 258 = clamp/clamp, border black -> the quarter stretched into
  a rectangle (user spotted "the gradient starts from the rectangle's corner = the light's centre").
- Cause: `agl::driver::NVNMgr::registerSampler` (`main 0xec5b3c`) dedups samplers by `sead::HashCRC16` of the guest
  NVNsampler bytes +8..+0x60 and `nvnSamplerCompare` against copies it keeps. The HLE stored only a host pointer in the
  guest object (same CRC for all; compare of host pointers that can be freed/reused) -> the effect sampler table
  (ids 258+: all wrap combinations, W mirror, border white) lost its mirror/mirror entry. Fix (`objects.c`): the sampler
  state is serialized into the guest object at +8 (`SMP_STATE_BYTES`), `nvnSamplerCompare` compares it,
  `nvnSamplerPoolRegisterSampler` registers from it. After: 260 = 6/6/6 present, tank glow round, no rectangle.
- Also checked: gfx->NVN wrap table (`main 0x28cc930`: Repeat 1, Mirror 6, ClampToEdge 7, ClampToBorder 5,
  MirrorClampToEdge 3), border table (`0x291dbb8`: white, transparent black, opaque black). nn::gfx sampler init 0x135df98.
- Debug: `LARECOMP_LOG_SMPREG=<lo>-<hi>` (sampler registrations + caller lr), `LARECOMP_LOG_TEXHANDLES=1` (debug frames:
  handle, pool neighbours, sampler per texture), `LARECOMP_WRAP_OVERRIDE=<fs>:<stage>:<tex>:<nvn wrap>` (A/B).
- Perf note: the user's < 60 fps in story mode was a hung Ryujinx eating CPU/GPU (killed): back to 59.8 avg, render
  thread ~7 us/draw. Spare optimisations found: `TOTK_HEAP_WW=1` (write watch, off on NVIDIA) cut uploads 1.3 GB -> 36 MB
  per 2 s in the tutorial (fps gain unproven, correctness untested); the game's "Lp::Sys::Vibrat..." thread spins on
  SleepThread(0) (~4.5 M yields/s, one core).

## Session 6 (2026-11-26): DLC (add-on content)

- The game imports only `nn::aoc::Initialize/Finalize/ListAddOnContent` and NEVER mounts a DLC (no
  `nn::fs::MountAddOnContent` in main or any subsdk; subsdk0 = NVIDIA driver, subsdk3 = curl). It lists owned DLC
  (index = title id & 0xFFF: 1, 2, 5 = gear bonuses, 100 = Octo gear, 101 = Octo Expansion) in `Cmn::AddOnContent`
  (ctor `main 0x23d18`, gear applied by `applyStaticMemAndSaveData 0x23de4`) and opens Octo Expansion files (Layout/Oct*,
  Model/*_Octa, EventFlow/*_Octa, Sound streams, Map) by name on its rom mount. Gear DLC romfs = a lone `aoc_data.dat`.
- Runtime (`hle_fs.cpp`): `nn::aoc` HLE (owned list = folders in `TOTK_AOC_DIR`, launcher: `work/data/aoc/<title id>/romfs`,
  override `TOTK_AOC=<i,j,..>`), and a rom-mount fallback to the DLC romfs folders when a file is not in the romfs.
- Extraction: hactool PFS0 + NCA with the ticket's titlekey (`.tik` +0x180); hactool refuses the full prod.keys (non-32-hex
  entries) -> filtered keyset (32-hex entries + header_key), deleted after use. Never print hactool output unmasked.
- Verified: `[aoc] add-on content 1, 2, 5, 100, 101` and ListAddOnContent called at boot. Octo Expansion itself not yet
  entered by a test (no Octo file opened in the town).

## Session 6b (2026-11-26): the port ran the BASE game (1.0); now 5.5.2

- `work/data` had been extracted from the base program NCA only (title 0100f8f0000a2000 v0, SDK 1.6.0). All main
  addresses quoted ABOVE in these notes are 1.0 addresses. The 5.5.2 build lives in `work/data552` (exefs, romfs, img),
  `work/gen552`, `work/obj552`, `work/build552`; the launcher uses it by default (`TOTK_GAME=1.0` = old one).
- Extraction: hactool 1.4.0 silently stops extracting the BKTR-patched romfs (7,275 of 10,141 files, no System/). Used
  LibHac from Ryujinx's build cache instead: `work/deps/patchromfs` (C#, `OpenFileSystemWithPatch`), 10,141 files.
  ExeFS of the update NCA is complete (main, sdk, rtld; no subsdk in 5.5.2). Update NCA = 57ae09d8..., base = 8a2abd70...
- Generator (`tools/recomp/gen.py`) for the 3.4.1 sdk: (1) PLT scan: capstone `skipdata` (data words before the PLT
  stopped the scan -> 0 of 6,268 stubs mapped, every PLT call became a "synthesized cold function"); (2) synthesized
  cold functions bounded by the next synthesized target too; (3) `umsubl`; (4) ARMv8 crypto `aese/aesd/aesmc/aesimc`,
  `sha256h/h2/su0/su1`, `sha1c/p/m/h/su0/su1` (runtime `rt.h rt_aes* / rt_sha*`, checked against FIPS-197, SHA-1/256
  "abc"), halfword `ldxrh/ldaxrh/stxrh/stlxrh/ldarh/stlrh`, vector `rev32`, `dsb`. 5.5.2 main: 0 unhandled; sdk: 167
  left (`pmull/pmull2` GCM, `sqrshrn`, `smull`...). The game decrypts `*.release.pack` data with nn::crypto AES-CBC.
- Runtime: `nn::settings::LanguageCode::Make` / `operator==` HLE (stubs made 5.5.2 fall back to Japanese);
  `GetDesiredLanguage` = `TOTK_LANG` or the host locale (en_US here -> en-US).
- Verified on 5.5.2: title, the update's free gear gift and the DLC gear gift ("Octo Layered LS"), town, shadows/ambient.
- The user's 1.0 save was backed up to `work/re/save_backup_v1.0_*` before switching (5.5.2 upgrades it).
- **Blank button labels (Yes/No, Girl/Boy, Octo prompt) — FIXED** (`exec.c blk_copy_back`): the game renders each label,
  then BC5-compresses it on the GPU into a 260x190 texture (block shadow 65x48). The copy-back required bw == sw*4 and
  bh == sh*4; 190 px = 48 block rows (last one partial) -> skipped ("block shadow copy skipped") -> empty label texture.
  Now one shadow texel per block incl. partial edge blocks ((bw+3)/4).
- TotK's "Skip opening" title banner and F2/Minus toggle are off unless `TOTK_TITLE_SKIP=1` (Splatoon never left the
  "title phase": banner always shown, Minus toggled it in game).

## Session 7 (2026-11-26): online, own server (Go) — state
- Client HLE: hle_net.cpp (nifm, BSD sockets, DNS redirect *.nintendo.net -> INKSPLASH_SERVER_IP, nncs2-* -> INKSPLASH_NAT_IP,
  INKSPLASH_PORT_MAP 443=8443, nnsocketGetHostByNameCancel for libcurl), hle_ssl.cpp (nnssl C API on OpenSSL, would-block
  0x1987b; the game hands a *blocking* fd + IoMode 2 -> we force O_NONBLOCK; INKSPLASH_CA to verify), hle_account.cpp
  (NSA id/token from INKSPLASH_ACCOUNT_FILE), hle_online.cpp (friends/pctl stubs, BCAT from INKSPLASH_BCAT_DIR, ldn
  minimal, err logging + guest backtrace + source result at [x19+4], os GenerateRandomBytes), hle_time.cpp additions.
- Launcher: INKSPLASH_ONLINE=local (127.0.0.1, port map, NAT ip 127.0.0.2, account ~/.local/share/inksplash2/online/).
- BCAT: vsdata/VSSetting_0/1, coopdata/CoopSetting, fesdata from Prelude-Nro v2.1.5 (work/server/bcat_prelude);
  work/server/tools/byaml.py reader.
- Server: work/server (Go 1.27, module inksplash2/server): prudp (WebSocket "NEX" + PRUDP Lite), nex (stream, RMC,
  Kerberos), cmd/inksplash2-server: accounts/tokens (isk1.*), auth (TicketGranting 2/6/3; Splatoon uses 2 = WithCustomData),
  secure (Register/RegisterEx/ReplaceURL/SendReport, RVCID assigned), utility (110: 1-10), matchmaking (109 ext, 21, 50,
  notifications 14 incl. 3001 to the owner for itself), datastore stubs (115), NAT traversal (3), nncs UDP 10025/10125
  (+33334/33335 receive only: NEVER reply there). Run: ./bin/inksplash2-server -data data -listen 127.0.0.1:8443 -v;
  local account: ./bin/inksplash2-server account -id local1 -name TestInk -out <account file>.
- Error decoding: 2306-xxxx = NEX result (Core 0x8001000X -> 0100+X+1), 2618-xxxx = Pia result table at main 0x1a64b8c;
  Pia result 0xc406 = NEX Transport::Unknown inside nn::pia::inet::NexMatchmakeSession (vtable 0x2c860b8, fn 0x1579ed4).
- Progress: login, secure, utility, lobby menu, AutoMatchmake (session create/unregister loop), NAT check OK; current
  blocker: 2618-0006 right after ReplaceURL (testing the 33334 no-reply fix). Next: second client for a real match,
  Discord OAuth web login, deploy on "jesus" (needs 2 public IPs for nncs1/nncs2 or a fallback).
- FIX (2026-11-26): nn::socket errno numbers are LINUX's (EAGAIN 11...), not FreeBSD's: Pia's recv thread got 35 for
  "no data" (MSG_DONTWAIT) -> result 0x10c08 -> job error -> flag at [global+0x4c] -> 2618-0006. fcntl O_NONBLOCK = 0x800.
  Socket levels/options (0xffff, SO_BROADCAST 0x20), msg flags (0x80 DONTWAIT) and sockaddr stay BSD.
- Debug method that found it: probes inserted in gen552/main/tu_*.cpp (printf after lifted lines), then removed.

## Session 8 (2026-11-26/27): Windows port + Discord login
- Discord login: server web routes (web.go: /api/device, /login, /auth/discord/{start,callback}, /api/token, /api/config,
  /api/bcat, /bcat/..., -dev-login for loopback tests), credentials isr1.* (180 d) -> game tokens isk1.* (24 h).
  Client tool work/server/cmd/inksplash2-login (Linux + .exe): device flow, account.txt, online.env (INKSPLASH_SERVER_IP,
  INKSPLASH_NAT_IP, INKSPLASH_NCS_IP, INKSPLASH_TLS_PIN = SHA-256 of the server SPKI), BCAT sync. Runtime pins the key.
  Launcher: INKSPLASH_ONLINE=https://server (or local).
- Windows build = mingw-w64 ABI (clang --target=x86_64-w64-mingw32 + lld), tools/recomp/mkninja_windows.py; runtime/win/
  plat_win.{h,cpp}; SDL3 shim (linux/shim_sdl3.c) now used on Windows too; pads on Windows = the native XInput/raw-HID path.
  Deps: Inksplash2/tools/windows/build_windeps.sh (SDL3 mingw release, opus, libvpx, OpenSSL 3.0.15) + shaderc v2024.1 as
  libshaderc_shared.dll (mingw g++, static libstdc++; glslang needs -include cstdint), vulkan-1 import lib from a .def
  (llvm-dlltool). Prefix: work/windeps/prefix. Objects: work/objwin, work/buildwin/totk.exe (162 MB).
- Fixes for Windows: glue.h Cpu.v as struct (mingw puts __uint128 on 16 bytes), RETF memset, compat_posix.h (lean
  windows.h, mkdir, strlcpy), hle_svc gettid, BCryptGenRandom, hle_net Winsock layer (Linux errno map, DONTWAIT emulation,
  WSAPoll with converted pollfd, FIONBIO + own O_NONBLOCK table, SIO_UDP_CONNRESET off, SO_*TIMEO ms, guest hostent),
  hle_ssl (WSAPoll/ioctlsocket), paths from TOTK_IMG/ROMFS/USERDATA/AOC_DIR (defaults <exe dir>/data/...).
- Tested under Wine (WINEPREFIX in scratch, WINEDLLOVERRIDES=mscoree,mshtml=): boots, Vulkan on the RTX 3060 Ti, title
  screen renders (version text "ver.Js" glitch to check).
- tools/extract (C#, LibHac = Ryujinx.LibHac 0.21.0-alpha.133 DLL): inksplash2-extract <dir with prod.keys + NSPs> <out>:
  exefs (update), romfs (base+update), aoc/<tid>/romfs, info.txt; verified identical to work/data552 (17 s).

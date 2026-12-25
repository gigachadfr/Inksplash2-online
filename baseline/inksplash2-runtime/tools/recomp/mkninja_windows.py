"""Write build.ninja for the Windows x86-64 build (mingw-w64 ABI: clang/lld targeting x86_64-w64-mingw32, on Windows with
llvm-mingw or on Linux as a cross build): generated TUs + runtime + NVN/Vulkan backend -> inksplash2.exe.

usage: python mkninja_windows.py --gen DIR --out DIR --obj DIR --windeps DIR [--vkh DIR] [--march ARCH] [--gen-pool N]

  --gen      generated C++ (gen.py output; the sdk output is next to it, ../sdk)
  --out      build directory (build.ninja, runtime + backend objects, inksplash2.exe)
  --obj      generated-TU objects
  --windeps  prefix of the Windows libraries (tools/windows/build_windeps.sh): include/, lib/ (SDL3, opus, vpx, ssl, crypto,
             shaderc_shared, vulkan-1 import libraries), bin/ (SDL3.dll, shaderc_shared.dll)
  --vkh      Vulkan headers include dir (default: WINDEPS/include)
  --march    -march for every object (default x86-64-v3 = AVX2: every Ryzen, Intel since Haswell; x86-64-v2 for older CPUs)
  --gen-pool generated TUs compiled at the same time (default 2; ~1.3-2 GB of RAM each)
  env CC / CXX: compilers (default: clang / clang++ with --target=x86_64-w64-mingw32 added)
"""
import glob, os, shutil, struct, sys

args = sys.argv[1:]
def opt(name, default=None):
    if name in args:
        i = args.index(name); v = args[i + 1]; del args[i:i + 2]; return v
    return default
here = os.path.dirname(os.path.abspath(__file__))
root = os.path.abspath(opt('--root', os.path.join(here, '..', '..')))
gen = os.path.abspath(opt('--gen', os.path.join(root, 'gen', 'main')))
out = os.path.abspath(opt('--out', 'build-win'))
obj = os.path.abspath(opt('--obj', 'obj-win'))
wd = os.path.abspath(opt('--windeps', 'windeps'))
vkh = os.path.abspath(opt('--vkh', os.path.join(wd, 'include')))
march = opt('--march', 'x86-64-v3')
gen_pool = int(opt('--gen-pool', '2'))
RT = os.path.join(root, 'runtime')
def P(p):   # forward slashes: fine for clang and ninja on Windows too
    return p.replace('\\', '/')
def q(p):   # a path in a command: quoted only when it has spaces (C:/Program Files (x86)/...), so that the command, and what
    return f'"{p}"' if ' ' in p else p   # ninja already compiled with it, stays the same everywhere else
def tool(p):   # (CC / CXX: a program, or a command with options)
    return q(p) if os.path.isfile(p) else p
tgt = '' if 'mingw32' in os.environ.get('CXX', '') else ' --target=x86_64-w64-mingw32'
CC = tool(os.environ.get('CC', 'clang')) + tgt
CXX = tool(os.environ.get('CXX', 'clang++')) + tgt
win_host = os.name == 'nt'

def esc(p):
    return p.replace('$', '$$').replace(' ', '$ ').replace(':', '$:')

rt_cpp = sorted(glob.glob(os.path.join(RT, '*.cpp'))) + [os.path.join(RT, 'win', 'plat_win.cpp')]
nvn_c = [s for s in sorted(glob.glob(os.path.join(RT, 'nvn', '*.c'))) if os.path.basename(s) != 'backend_null.c']
vk_c = [s for s in sorted(glob.glob(os.path.join(RT, 'nvn', 'vulkan', '*.c'))) if os.path.basename(s) != 'shim_win.c']
vk_c.append(os.path.join(RT, 'linux', 'shim_sdl3.c'))
mw_c = sorted(glob.glob(os.path.join(RT, 'nvn', 'maxwell', '*.c')))

os.makedirs(out, exist_ok=True)
sdk_dir = os.path.join(os.path.dirname(gen), 'sdk')
common = f'-O2 -march={march} -mtune=generic -Wno-everything -D_WIN32_WINNT=0x0A00 -DNOMINMAX -I{q(P(wd) + "/include")}'
cxxflags = f'-std=c++20 {common} -fno-exceptions -I{q(P(RT))} -I{q(P(RT) + "/win")}'
cflags = f'-std=gnu17 {common} -I{q(P(RT) + "/nvn")} -I{q(P(RT) + "/win")}'
cvkflags = f'$cflags -I{q(P(vkh))} -I{q(P(RT) + "/linux/vmashim")} -include {q(P(RT) + "/linux/compat_posix.h")}'

def retry(cmd):   # clang crashed on some generated functions with SLP + AVX2: retry such a TU without SLP
    alt = cmd.replace(' -c ', ' -fno-slp-vectorize -c ', 1)
    return f'cmd /c "{cmd} || {alt}"' if win_host else f"sh -c '{cmd} || {alt}'"

with open(os.path.join(out, 'build.ninja'), 'w') as f:
    f.write(f'cxx = {CXX}\ncc_ = {CC}\ncxxflags = {cxxflags}\ncflags = {cflags}\ncvkflags = {cvkflags}\n')
    f.write(f'pool gen\n  depth = {gen_pool}\n')
    f.write('rule cxx\n  command = $cxx $cxxflags -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n  description = CXX $out\n')
    f.write('rule gen\n  command = ' + retry('$cxx $cxxflags -MD -MF $out.d -c $in -o $out') +
            '\n  depfile = $out.d\n  deps = gcc\n  description = GEN $out\n  pool = gen\n')
    f.write('rule c\n  command = $cc_ $cflags -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n  description = CC $out\n')
    f.write('rule cvk\n  command = $cc_ $cvkflags -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n  description = CVK $out\n')
    gen_objs, objs = [], []
    for sub, d in (('gen', gen), ('sdk', sdk_dir)):
        for src in sorted(glob.glob(os.path.join(d, '*.cpp'))):
            o = os.path.join(obj, sub, os.path.splitext(os.path.basename(src))[0] + '.o')
            f.write(f'build {esc(P(o))}: gen {esc(P(src))}\n'); gen_objs.append(o)
    for src in rt_cpp:
        o = os.path.join(out, 'rt', os.path.splitext(os.path.basename(src))[0] + '.o')
        f.write(f'build {esc(P(o))}: cxx {esc(P(src))}\n'); objs.append(o)
    for src in nvn_c:
        o = os.path.join(out, 'nvn', os.path.splitext(os.path.basename(src))[0] + '.o')
        f.write(f'build {esc(P(o))}: c {esc(P(src))}\n'); objs.append(o)
    for src in vk_c + mw_c:
        sub = os.path.basename(os.path.dirname(src))
        o = os.path.join(out, 'nvn', sub, os.path.splitext(os.path.basename(src))[0] + '.o')
        f.write(f'build {esc(P(o))}: cvk {esc(P(src))}\n'); objs.append(o)
    f.write('build objs-gen: phony ' + ' '.join(esc(P(o)) for o in gen_objs) + '\n')
    f.write('build objs-rt: phony ' + ' '.join(esc(P(o)) for o in objs) + '\n')
    # everything static except SDL3.dll, shaderc_shared.dll (C API, libstdc++ inside) and the system's vulkan-1.dll
    libs = (f'-L{q(P(wd) + "/lib")} {q(P(wd) + "/lib/libSDL3.dll.a")} {q(P(wd) + "/lib/libshaderc_shared.dll.a")} -lvulkan-1 -lopus -lvpx -lssl -lcrypto '
            '-lws2_32 -liphlpapi -lcrypt32 -lbcrypt -lwinmm -lole32 -loleaut32 -luuid -lshell32 -luser32 -lgdi32 -ladvapi32 '
            '-ldbghelp -lpsapi -lntdll -lsetupapi -lversion -limm32 -lmfplat -lmfuuid -lmf -lmfreadwrite -lstrmiids -lwinpthread')
    f.write('rule link\n  command = $cxx -fuse-ld=lld -static -Wl,--error-limit=0 -Wl,--stack,16777216 -Wl,-Map=$out.map -o $out @$out.rsp ' + libs + '\n'
            '  rspfile = $out.rsp\n  rspfile_content = $in\n  description = LINK $out\n')
    # the taskbar / window icon: <repo>/branding/app-icon.ico, or app-icon.png (256x256 at most: stored as a PNG icon
    # entry), compiled into the exe as icon resource 1 (shim_win.c loads it); none: the Windows default icon
    icon_objs = []
    brand = os.path.abspath(os.path.join(root, '..', '..', 'branding'))
    ico = os.path.join(brand, 'app-icon.ico')
    png = os.path.join(brand, 'app-icon.png')
    windres = os.environ.get('WINDRES') or shutil.which('llvm-windres') or shutil.which('x86_64-w64-mingw32-windres')
    if not os.path.exists(ico) and os.path.exists(png):
        data = open(png, 'rb').read()
        w, h = struct.unpack('>II', data[16:24]) if data[:8] == b'\x89PNG\r\n\x1a\n' else (0, 0)
        if 0 < w <= 256 and 0 < h <= 256:
            ico = os.path.join(out, 'app-icon.ico')
            os.makedirs(out, exist_ok=True)
            with open(ico, 'wb') as fi:   # ICONDIR + one ICONDIRENTRY (0 = 256) + the PNG itself
                fi.write(struct.pack('<HHH', 0, 1, 1) + struct.pack('<BBBBHHII', w % 256, h % 256, 0, 0, 1, 32, len(data), 22) + data)
        else:
            print(f'branding/app-icon.png is {w}x{h}: the exe icon needs 256x256 at most (or an app-icon.ico); no icon')
            ico = ''
    if os.path.exists(ico or '') and windres:
        rc = os.path.join(out, 'app.rc')
        os.makedirs(out, exist_ok=True)
        open(rc, 'w').write('1 ICON "' + P(ico) + '"\n')
        res = os.path.join(out, 'app-res.o')
        f.write(f'rule rc\n  command = {q(P(windres))} --target=pe-x86-64 -O coff -i $in -o $out\n  description = RC $out\n')
        f.write(f'build {esc(P(res))}: rc {esc(P(rc))} | {esc(P(ico))}\n')
        icon_objs.append(res)
    elif os.path.exists(ico or ''):
        print('no llvm-windres / windres found: the exe keeps the default icon')
    exe = os.path.join(out, 'inksplash2.exe')
    f.write(f'build {esc(P(exe))}: link ' + ' '.join(esc(P(o)) for o in gen_objs + objs + icon_objs) + '\n')
    f.write(f'default {esc(P(exe))}\n')
print('windows build:', len(gen_objs), 'generated objects,', len(objs), 'runtime objects ->', out)

"""Write build.ninja for the Windows x86-64 build (mingw-w64 ABI: clang/lld targeting x86_64-w64-mingw32, on Windows with
llvm-mingw or on Linux as a cross build): generated TUs + runtime + NVN/Vulkan backend -> totk.exe.

usage: python mkninja_windows.py --gen DIR --out DIR --obj DIR --windeps DIR [--vkh DIR] [--march ARCH] [--gen-pool N]

  --gen      generated C++ (gen.py output; the sdk output is next to it, ../sdk)
  --out      build directory (build.ninja, runtime + backend objects, totk.exe)
  --obj      generated-TU objects
  --windeps  prefix of the Windows libraries (tools/windows/build_windeps.sh): include/, lib/ (SDL3, opus, vpx, ssl, crypto,
             shaderc_shared, vulkan-1 import libraries), bin/ (SDL3.dll, shaderc_shared.dll)
  --vkh      Vulkan headers include dir (default: WINDEPS/include)
  --march    -march for every object (default x86-64-v3 = AVX2: every Ryzen, Intel since Haswell; x86-64-v2 for older CPUs)
  --gen-pool generated TUs compiled at the same time (default 2; ~1.3-2 GB of RAM each)
  env CC / CXX: compilers (default: clang / clang++ with --target=x86_64-w64-mingw32 added)
"""
import glob, os, sys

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
tgt = '' if 'mingw32' in os.environ.get('CXX', '') else ' --target=x86_64-w64-mingw32'
CC = os.environ.get('CC', 'clang') + tgt
CXX = os.environ.get('CXX', 'clang++') + tgt
win_host = os.name == 'nt'

def esc(p):
    return p.replace('$', '$$').replace(' ', '$ ').replace(':', '$:')
def P(p):   # forward slashes: fine for clang and ninja on Windows too
    return p.replace('\\', '/')

rt_cpp = sorted(glob.glob(os.path.join(RT, '*.cpp'))) + [os.path.join(RT, 'win', 'plat_win.cpp')]
nvn_c = [s for s in sorted(glob.glob(os.path.join(RT, 'nvn', '*.c'))) if os.path.basename(s) != 'backend_null.c']
vk_c = [s for s in sorted(glob.glob(os.path.join(RT, 'nvn', 'vulkan', '*.c'))) if os.path.basename(s) != 'shim_win.c']
vk_c.append(os.path.join(RT, 'linux', 'shim_sdl3.c'))
mw_c = sorted(glob.glob(os.path.join(RT, 'nvn', 'maxwell', '*.c')))

os.makedirs(out, exist_ok=True)
sdk_dir = os.path.join(os.path.dirname(gen), 'sdk')
common = f'-O2 -march={march} -mtune=generic -Wno-everything -D_WIN32_WINNT=0x0A00 -DNOMINMAX -I{P(wd)}/include'
cxxflags = f'-std=c++20 {common} -fno-exceptions -I{P(RT)} -I{P(RT)}/win'
cflags = f'-std=gnu17 {common} -I{P(RT)}/nvn -I{P(RT)}/win'
cvkflags = f'$cflags -I{P(vkh)} -I{P(RT)}/linux/vmashim -include {P(RT)}/linux/compat_posix.h'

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
    libs = (f'-L{P(wd)}/lib {P(wd)}/lib/libSDL3.dll.a {P(wd)}/lib/libshaderc_shared.dll.a -lvulkan-1 -lopus -lvpx -lssl -lcrypto '
            '-lws2_32 -liphlpapi -lcrypt32 -lbcrypt -lwinmm -lole32 -loleaut32 -luuid -lshell32 -luser32 -lgdi32 -ladvapi32 '
            '-ldbghelp -lpsapi -lntdll -lsetupapi -lversion -limm32 -lmfplat -lmfuuid -lmf -lmfreadwrite -lstrmiids -lwinpthread')
    f.write('rule link\n  command = $cxx -fuse-ld=lld -static -Wl,--error-limit=0 -Wl,--stack,16777216 -Wl,-Map=$out.map -o $out @$out.rsp ' + libs + '\n'
            '  rspfile = $out.rsp\n  rspfile_content = $in\n  description = LINK $out\n')
    exe = os.path.join(out, 'totk.exe')
    f.write(f'build {esc(P(exe))}: link ' + ' '.join(esc(P(o)) for o in gen_objs + objs) + '\n')
    f.write(f'default {esc(P(exe))}\n')
print('windows build:', len(gen_objs), 'generated objects,', len(objs), 'runtime objects ->', out)

"""The game for the player's own phone: the code generated from their copy of the game (work/gen, made by setup.py), compiled for
Android with the compiler already installed for the PC's version. Nothing else is needed: the rest of the game on the phone, the
runtime, comes with the app (android/), and the data is the PC's.

  android.py --install DIR [--progress] [--cable]     -> DIR/work/android/libgame.so

--cable: also adb, Google's tool for the USB cable (the one of the PATH, else downloaded): "@@adb PATH".

Run by the launcher ("Play on a phone"), which then sends it with game/data (inksplash2-login -send). Like the PC's game, it is for
this player only.
"""
import hashlib, os, re, subprocess, sys, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import setup as S

APP = os.path.join(S.ROOT, 'android', 'game')     # game_abi.h, rt_arm64.h, exports.txt, headers.zip
RT = os.path.join(S.TR, 'runtime')
TARGET = '--target=aarch64-linux-android33'


def step(key):
    t = S.T(key)
    S.say(t)
    S.emit(f'step 0 0 {t[:1].upper()}{t[1:]}')   # (not counted: the first one is nothing when the PC's game was made here)


def esc(p):
    return p.replace('$', '$$').replace(' ', '$ ').replace(':', '$:')


def quote(p):
    return '"' + p + '"' if ' ' in p else p


def compiler(t):
    """(the folder of clang++ and ld.lld)"""
    d = os.path.join(t['llvm'], 'bin') if S.WIN else os.path.join(t['kit'], 'toolchain', 'bin')
    return os.path.join(d, 'clang++' + S.EXE)


def headers(out):
    """The few headers of Android's that the generated code includes (headers.zip), once."""
    z = os.path.join(APP, 'headers.zip')
    stamp = hashlib.sha256(open(z, 'rb').read()).hexdigest()
    d = os.path.join(out, 'headers')
    mark = os.path.join(d, 'stamp')
    if not os.path.exists(mark) or open(mark).read() != stamp:
        S.shutil.rmtree(d, ignore_errors=True)
        with zipfile.ZipFile(z) as f:
            for n in f.namelist():
                if n.startswith('/') or '..' in n.split('/'):
                    S.die(S.T('bad_path', name='headers.zip', entry=n))
            f.extractall(d)
        open(mark, 'w').write(stamp)
    return d


def write(path, text):
    """Only when it changed: ninja goes by the dates."""
    if not os.path.exists(path) or open(path, encoding='utf-8').read() != text:
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)


def ninja_file(t, out, pool):
    gen = os.path.join(S.WORK, 'gen')
    inc = os.path.join(headers(out), 'usr', 'include')
    names = [l.strip() for l in open(os.path.join(APP, 'exports.txt')) if l.strip()]
    # the names the game's code takes from the app's runtime and from Android, to link against
    write(os.path.join(out, 'runtime.c'), ''.join(f'void {n}(void) {{}}\n' for n in names))
    write(os.path.join(out, 'm.c'), 'void ldexp(void) {}\nvoid ldexpf(void) {}\n')
    write(os.path.join(out, 'game.map'), '{ global: inksplash_game_abi; g_*ftab_init; g_*ftab_count; g_*imp_names; g_*imp_count; '
                                         + ''.join(f'_Z{len(h) + 7}f_{h}_origP3Ctx; ' for h in S.GEN_HOOKS.split(',')) + 'local: *; };\n')
    base = f'{TARGET} -O2 -march=armv8.2-a -fPIC -w -nostdlibinc'
    cxx = (f'{base} -std=c++20 -fno-exceptions -nostdinc++ -isystem {quote(os.path.join(inc, "c++", "v1"))} '
           f'-isystem {quote(os.path.join(inc, "aarch64-linux-android"))} -isystem {quote(inc)} -I{quote(RT)} -include {quote(os.path.join(APP, "rt_arm64.h"))}')
    link = f'{TARGET} -shared -nostdlib -fuse-ld=lld -Wl,-z,max-page-size=16384 -Wl,-s'
    objs = []
    with open(os.path.join(out, 'build.ninja'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(f'cxx = {quote(compiler(t)).replace("$", "$$")}\npool gen\n  depth = {pool}\n')
        f.write(f'rule gen\n  command = $cxx {cxx} -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n  description = GEN $out\n  pool = gen\n')
        f.write(f'rule stub\n  command = $cxx -x c {base} -ffreestanding -fno-builtin {link} -Wl,-soname,$so -o $out $in\n  description = STUB $out\n')
        # (a list of 140 files is too long for a Windows command)
        f.write(f'rule link\n  command = $cxx {link} -Wl,-soname,libgame.so -Wl,-Bsymbolic -Wl,--no-undefined -Wl,--version-script=game.map -o $out @$out.rsp $libs\n'
                '  rspfile = $out.rsp\n  rspfile_content = $in\n  description = LINK $out\n')
        for sub in ('main', 'sdk'):
            for src in sorted(n for n in os.listdir(os.path.join(gen, sub)) if n.endswith('.cpp')):
                o = f'{sub}/{src[:-4]}.o'
                f.write(f'build {o}: gen {esc(os.path.join(gen, sub, src))}\n')
                objs.append(o)
        f.write(f'build abi.o: gen {esc(os.path.join(APP, "game_abi.cpp"))}\n')
        f.write('build libinksplash2.so: stub runtime.c\n  so = libinksplash2.so\nbuild libm.so: stub m.c\n  so = libm.so\n')
        f.write(f'build libgame.so: link {" ".join(objs)} abi.o | libinksplash2.so libm.so game.map\n  libs = libinksplash2.so libm.so\ndefault libgame.so\n')


def adb():
    """Google's platform-tools; what this PC has already is preferred (two versions of adb stop each other's server)."""
    p = S.shutil.which('adb')
    if p:
        return p
    d = os.path.join(S.unpack(S.fetch('adb'), os.path.join(S.CACHE, 'adb')), 'platform-tools')
    return S.make_exec(os.path.join(d, 'adb' + S.EXE))


def main():
    args = sys.argv[1:]
    S.parse_args([a for a in args if a != '--cable'])
    S.LOG = open(os.path.join(S.CACHE, 'android.log'), 'w', encoding='utf-8')
    step('phone_step1')
    gen = os.path.join(S.WORK, 'gen')
    if not (S.done('gen', S.recomp_stamp()) and all(os.path.isfile(os.path.join(gen, m, 'ftab.cpp')) for m in ('main', 'sdk'))):
        S.die(S.T('phone_update'))   # (the PC's game itself has to be made or updated first)
    out = os.path.join(S.WORK, 'android')
    os.makedirs(out, exist_ok=True)
    if S.shutil.disk_usage(out).free < 1 << 30 and not os.path.exists(os.path.join(out, 'libgame.so')):
        S.die(S.T('phone_space'))
    t = {'ninja': S.make_exec(os.path.join(S.unpack(S.fetch('ninja'), os.path.join(S.CACHE, 'ninja')), 'ninja' + S.EXE))}
    if S.WIN:
        root = S.unpack(S.fetch('llvm'), os.path.join(S.CACHE, 'llvm'))
        inner = [d for d in os.listdir(root) if os.path.isdir(os.path.join(root, d, 'bin'))]
        t['llvm'] = os.path.join(root, inner[0]) if inner else root
    else:
        kit = S.unpack(S.fetch('linuxkit'), os.path.join(S.CACHE, 'linuxkit'))
        inner = [d for d in os.listdir(kit) if os.path.isdir(os.path.join(kit, d, 'toolchain'))]
        t['kit'] = os.path.join(kit, inner[0]) if inner else kit
    step('phone_step2')
    ram, cores = S.ram_gb(), os.cpu_count() or 4
    pool = max(1, min(cores // 2, int((ram - 4) // 1.2)))   # (750 MB each at most)
    S.say('  ' + S.T('jobs', ram=f'{ram:.0f}', cores=cores, pool=pool))
    ninja_file(t, out, pool)
    log = os.path.join(S.CACHE, 'android-ninja.log')
    env = dict(os.environ)
    env['PATH'] = os.path.dirname(compiler(t)) + os.pathsep + env.get('PATH', '')
    with open(log, 'w', encoding='utf-8', errors='replace') as lf:
        p = subprocess.Popen([t['ninja'], '-C', out, '-j', str(pool + 1)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, text=True, errors='replace')
        for line in p.stdout:
            lf.write(line)
            m = re.match(r'\[(\d+)/(\d+)\]', line)
            if m:
                S.emit(f'progress {m[1]} {m[2]}') if S.PROGRESS else print('\r  ' + m[0], end='', flush=True)
        p.wait()
    if p.returncode != 0:
        S.say(open(log, encoding='utf-8', errors='replace').read()[-3000:])
        S.die(S.T('build_failed', log=log))
    if '--cable' in args:
        S.emit('adb ' + adb())
    S.emit('done')


if __name__ == '__main__':
    main()

"""Inksplash2 installer (Windows and Linux): builds Splatoon 2 for this PC from the player's own dump.

Run by the Inksplash2 launcher (install wizard, "Repair", updates) or, on Windows, by windows\\setup.bat (old layout).

  setup.py --install DIR --keys prod.keys --base GAME.nsp|xci --update UPDATE.nsp [--dlc DLC.nsp ...] [--progress]
           [--launcher PROGRAM]   (the launcher to install; default: the one of the release, manifest.json)
      DIR/cache (downloads, logs), DIR/work (extraction, generated code, objects), DIR/game (the game), DIR/install.json
      The files are only needed until the extraction is done: later runs ("Repair", updates) leave them out.
  setup.py --legacy-windows DIR        (windows\\setup.py: DIR\\cache, DIR\\work, DIR\\Splatoon2, inputs from DIR\\game)

--progress adds machine-readable lines for the launcher: "@@step N 5 text", "@@progress done total", "@@error text",
"@@done". Steps (each one is skipped when already done, so the installer can be re-run after an error):
  1. tools (every download is SHA-256 checked, manifest.json)
       Windows: LLVM-mingw, ninja, capstone, the Windows libraries, extraction and login tools of the release
       Linux:   ninja, capstone, the Linux kit of the release (clang + lld, a glibc 2.35 sysroot, SDL3, Opus, shaderc,
                libvpx, OpenSSL, Vulkan headers), extraction and login tools
  2. extraction of the dump (inksplash2-extract: exefs of the update, romfs with the update applied, DLC)
  3. NSO images, function list, recompilation of the game code to C++ (tools/recomp/gen.py)
  4. compilation (ninja + clang): 15 min to 1 h depending on the PC, about 1.5-2 GB of RAM per parallel job
  5. the game folder, the launcher, install.json
Nothing built from the game may be shared: the game folder is for this player only.
"""
import ctypes, glob, hashlib, json, os, shutil, stat, subprocess, sys, tarfile, time, urllib.request, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
TR = os.path.join(ROOT, 'baseline', 'inksplash2-runtime')
WIN = os.name == 'nt'
OSKEY = 'windows' if WIN else 'linux'
EXE = '.exe' if WIN else ''
MANIFEST = json.load(open(os.path.join(HERE, 'manifest.json'), encoding='utf-8'))
FILES = MANIFEST[OSKEY]['files']
# game functions the runtime wraps (gen.py --hook; runtime hook_f_<addr>, hle_online.cpp): 36e150 is the online matching
# sequence's cMatching state (matchmaking countdown)
GEN_HOOKS = '36e150'

CACHE = WORK = OUT = GAME_DIR = INSTALL = None
INPUTS = {}          # --keys / --title-keys / --base / --update / --dlc
LEGACY = False
PROGRESS = False
LOG = None


def say(*a):
    msg = ' '.join(str(x) for x in a)
    print(msg, flush=True)
    if LOG:
        LOG.write(msg + '\n'); LOG.flush()


def emit(line):
    if PROGRESS:
        print('@@' + line, flush=True)


def die(msg):
    say('\nERREUR : ' + msg)
    emit('error ' + msg)
    sys.exit(1)


def step(n, text):
    say(f'[{n}/5] {text}')
    emit(f'step {n} 5 {text}')


def done(name, stamp=None):
    p = os.path.join(WORK, '.done_' + name)
    if not os.path.exists(p):
        return False
    return stamp is None or stamp in open(p).read()


def mark(name, stamp=None):
    open(os.path.join(WORK, '.done_' + name), 'w').write(time.ctime() + '\n' + (stamp + '\n' if stamp else ''))


def recomp_stamp():
    """Empreinte du recompilateur : si une mise à jour le change, le code du jeu est regénéré."""
    h = hashlib.sha256()
    files = [os.path.join(TR, 'tools', 'nso.py'), os.path.join(TR, 'tools', 'funcs.py')]
    files += [f for f in sorted(glob.glob(os.path.join(TR, 'tools', 'recomp', '*.py'))) if 'mkninja' not in f]
    for f in files:
        if os.path.exists(f):
            h.update(open(f, 'rb').read())
    return 'recomp ' + h.hexdigest()


# ---------------------------------------------------------------- machine checks
def has_avx2():
    if WIN:
        return bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(40))   # PF_AVX2_INSTRUCTIONS_AVAILABLE
    try:
        return ' avx2 ' in open('/proc/cpuinfo').read().replace('\n', ' ')
    except OSError:
        return True


def ram_gb():
    if WIN:
        class MS(ctypes.Structure):
            _fields_ = [('len', ctypes.c_ulong), ('load', ctypes.c_ulong), ('total', ctypes.c_ulonglong),
                        ('avail', ctypes.c_ulonglong), ('tp', ctypes.c_ulonglong), ('ap', ctypes.c_ulonglong),
                        ('tv', ctypes.c_ulonglong), ('av', ctypes.c_ulonglong), ('ae', ctypes.c_ulonglong)]
        m = MS(); m.len = ctypes.sizeof(MS)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
        return m.total / 2**30
    return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / 2**30


def system_language():
    """The game language from the system's display language (INKSPLASH_LANG codes of the runtime)."""
    name = ''
    if WIN:
        buf = ctypes.create_unicode_buffer(85)
        if ctypes.windll.kernel32.GetUserDefaultLocaleName(buf, 85):
            name = buf.value
    else:
        name = (os.environ.get('LC_ALL') or os.environ.get('LC_MESSAGES') or os.environ.get('LANG', '')).split('.')[0].replace('_', '-')
    low = name.lower()
    for pre, code in (('fr-ca', 'fr-CA'), ('fr', 'fr'), ('en-us', 'en-US'), ('en', 'en-GB'), ('de', 'de'), ('it', 'it'),
                      ('es-es', 'es'), ('es', 'es-419'), ('nl', 'nl'), ('ru', 'ru'), ('ja', 'ja'), ('ko', 'ko'),
                      ('zh-tw', 'zh-TW'), ('zh', 'zh-CN'), ('pt', 'pt')):
        if low.startswith(pre):
            return code
    return 'en-US'


# ---------------------------------------------------------------- downloads
def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def fetch(key):
    ent = FILES[key]
    url = ent.get('url') or MANIFEST['release_base'].rstrip('/') + '/' + ent['release']
    dst = os.path.join(CACHE, url.rsplit('/', 1)[1])
    want = ent.get('sha256', '').lower()
    if os.path.exists(dst) and (not want or sha256(dst) == want):
        return dst
    dev = os.environ.get('INKSPLASH_DEV_RELEASE')   # (tests before a release is published: local copies of its files)
    local = os.path.join(dev, os.path.basename(dst).replace('%2B', '+')) if dev else None
    if local and os.path.isfile(local):
        say(f'  (copie locale : {local})')
        shutil.copy2(local, dst + '.part')
        if want and sha256(dst + '.part') != want:
            die(f'{local} : empreinte SHA-256 incorrecte')
        os.replace(dst + '.part', dst)
        return dst
    say(f'  téléchargement : {url}')
    tmp = dst + '.part'
    req = urllib.request.Request(url, headers={'User-Agent': 'Inksplash2-setup'})
    with urllib.request.urlopen(req, timeout=60) as r, open(tmp, 'wb') as f:
        total = int(r.headers.get('Content-Length') or 0); got = 0; last = 0
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b); got += len(b)
            if total and time.time() - last > 1:
                last = time.time()
                if PROGRESS:
                    emit(f'progress {got} {total}')
                else:
                    print(f'\r    {got >> 20} / {total >> 20} Mo', end='', flush=True)
    if not PROGRESS:
        print()
    if want and sha256(tmp) != want:
        os.remove(tmp)
        die(f'{os.path.basename(dst)} : empreinte SHA-256 incorrecte (téléchargement corrompu ou modifié)')
    if not want:
        say(f'  (pas d\'empreinte connue pour {os.path.basename(dst)} : non vérifié)')
    os.replace(tmp, dst)
    return dst


def unpack(archive, dst):
    """A .zip or .tar.* archive into dst (once: dst exists afterwards). Entries leaving dst are refused."""
    if os.path.isdir(dst):
        return dst
    tmp = dst + '.tmp'
    shutil.rmtree(tmp, ignore_errors=True)
    if archive.endswith('.zip') or archive.endswith('.whl'):
        with zipfile.ZipFile(archive) as z:
            for n in z.namelist():
                if n.startswith('/') or '..' in n.replace('\\', '/').split('/'):
                    die(f'{os.path.basename(archive)} : chemin refusé dans l\'archive ({n})')
            z.extractall(tmp)
            if not WIN:   # (zipfile drops the permissions: keep the executable bits)
                for i in z.infolist():
                    mode = (i.external_attr >> 16) & 0o777
                    if mode:
                        os.chmod(os.path.join(tmp, i.filename), mode)
    else:
        with tarfile.open(archive) as t:
            t.extractall(tmp, filter='tar')
    os.replace(tmp, dst)
    return dst


def make_exec(p):
    if not WIN:
        os.chmod(p, os.stat(p).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return p


def tools():
    step(1, 'outils')
    t = {}
    ninja_dir = unpack(fetch('ninja'), os.path.join(CACHE, 'ninja'))
    t['ninja'] = make_exec(os.path.join(ninja_dir, 'ninja' + EXE))
    # capstone (for the recompiler). Windows: the embedded python only reads its own folder (python312._pth lists ".");
    # Linux: a folder given to gen.py through PYTHONPATH
    if WIN:
        pydir = os.path.dirname(sys.executable)
        if not os.path.isdir(os.path.join(pydir, 'capstone')):
            with zipfile.ZipFile(fetch('capstone')) as z:
                z.extractall(pydir)
        t['pypath'] = None
    else:
        t['pypath'] = unpack(fetch('capstone'), os.path.join(CACHE, 'pylib'))
    if WIN:
        llvm_root = unpack(fetch('llvm'), os.path.join(CACHE, 'llvm'))
        inner = [d for d in os.listdir(llvm_root) if os.path.isdir(os.path.join(llvm_root, d, 'bin'))]
        t['llvm'] = os.path.join(llvm_root, inner[0]) if inner else llvm_root
        t['windeps'] = unpack(fetch('windeps'), os.path.join(CACHE, 'windeps'))
    else:
        kit = unpack(fetch('linuxkit'), os.path.join(CACHE, 'linuxkit'))
        inner = [d for d in os.listdir(kit) if os.path.isdir(os.path.join(kit, d, 'toolchain'))]
        t['kit'] = os.path.join(kit, inner[0]) if inner else kit
    t['extract'] = make_exec(fetch('extract'))
    t['login'] = make_exec(fetch('login'))
    if INPUTS.get('launcher'):   # (the install wizard gives its own program: it is the launcher)
        t['launcher'] = INPUTS['launcher']
    else:
        t['launcher'] = fetch('launcher') if 'launcher' in FILES and not LEGACY else None
    return t


def run(cmd, log_name, env=None, cwd=None, on_line=None):
    """Runs a tool, its output in cache/<log_name>; on_line(line) sees each line (progress)."""
    say('  > ' + ' '.join(os.path.basename(c) if i == 0 else c for i, c in enumerate(cmd)))
    log_path = os.path.join(CACHE, log_name)
    with open(log_path, 'w', encoding='utf-8', errors='replace') as lf:
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, cwd=cwd, text=True,
                             encoding='utf-8', errors='replace')
        for line in p.stdout:
            lf.write(line)
            if on_line:
                on_line(line)
        p.wait()
    if p.returncode != 0:
        tail = open(log_path, encoding='utf-8', errors='replace').read()[-3000:]
        say(tail)
        die(f'{os.path.basename(cmd[0])} a échoué (journal : {log_path})')


def py_env(t):
    env = dict(os.environ)
    if t.get('pypath'):
        env['PYTHONPATH'] = t['pypath'] + (os.pathsep + env['PYTHONPATH'] if env.get('PYTHONPATH') else '')
    return env


# ---------------------------------------------------------------- steps
def extract(t):
    step(2, 'extraction du jeu')
    data = os.path.join(WORK, 'data')
    if not done('extract'):
        if INPUTS.get('base'):
            keys = INPUTS.get('keys')
            if not keys or not os.path.isfile(keys):
                die('prod.keys introuvable (les clés de TA Switch)')
            files = [INPUTS['base']] + ([INPUTS['update']] if INPUTS.get('update') else []) + INPUTS.get('dlc', [])
            for f in files:
                if not os.path.isfile(f):
                    die(f'fichier introuvable : {f}')
            cmd = [t['extract'], '--keys', keys] + (['--title-keys', INPUTS['title_keys']] if INPUTS.get('title_keys') else []) + \
                  ['--out', data] + files
        else:
            if not GAME_DIR or not os.path.isfile(os.path.join(GAME_DIR, 'prod.keys')):
                die(f'mets prod.keys (les clés de TA Switch) dans {GAME_DIR}' if GAME_DIR else
                    'le jeu n\'est pas encore extrait : il faut les fichiers du jeu (--base, --update, --keys)')
            if not any(f.lower().endswith(('.nsp', '.xci')) for f in os.listdir(GAME_DIR)):
                die(f'mets les fichiers .nsp de Splatoon 2 (jeu, mise à jour 5.5.2, DLC) dans {GAME_DIR}')
            cmd = [t['extract'], GAME_DIR, data]
        shutil.rmtree(data, ignore_errors=True)

        def line(l):
            if l.startswith('@@progress '):
                emit(l.strip()[2:])
            elif PROGRESS:
                print(l, end='', flush=True)
        run(cmd, 'extract.log', on_line=line)
        mark('extract')
    info = dict(l.strip().split('=', 1) for l in open(os.path.join(data, 'info.txt')) if '=' in l)
    bid = info.get('main_build_id', '')
    if bid not in MANIFEST['main_build_ids']:
        say(f'ATTENTION : version du jeu non testée (build id {bid[:16]}…) : seule la 5.5.2 (Europe) a été testée.')
    return data


def lift(t, data):
    step(3, 'recompilation du code du jeu (quelques minutes)')
    py = sys.executable
    env = py_env(t)
    img = os.path.join(WORK, 'img')
    gen = os.path.join(WORK, 'gen')
    moved = os.path.join(OUT, 'data', 'img')   # (assemble() moved the images into the game folder)
    if not os.path.exists(os.path.join(img, 'main.json')) and os.path.exists(os.path.join(moved, 'main.json')):
        shutil.rmtree(img, ignore_errors=True)
        shutil.move(moved, img)
    if not os.path.exists(os.path.join(img, 'main.json')):   # images gone: redo them (needs work/data/exefs)
        for st in ('nso', 'funcs'):
            if done(st):
                os.remove(os.path.join(WORK, '.done_' + st))
    if not done('nso'):
        os.makedirs(img, exist_ok=True)
        for m in ('main', 'sdk', 'rtld'):
            run([py, os.path.join(TR, 'tools', 'nso.py'), os.path.join(data, 'exefs', m), os.path.join(img, m)], f'nso_{m}.log', env=env)
        mark('nso')
    if not done('funcs'):
        for m in ('main', 'sdk'):
            run([py, os.path.join(TR, 'tools', 'funcs.py'), os.path.join(img, m), os.path.join(img, f'funcs_{m}.json')], f'funcs_{m}.log', env=env)
        mark('funcs')
    stamp = recomp_stamp()
    if not done('gen', stamp) and done('gen') and not open(os.path.join(WORK, '.done_gen')).read().count('recomp '):
        mark('gen', stamp)   # (installé avant l'empreinte : on suppose le code à jour)
    if done('gen') and not (os.path.isdir(os.path.join(gen, 'main')) and os.listdir(os.path.join(gen, 'main'))):
        os.remove(os.path.join(WORK, '.done_gen'))   # (an older setup.py deleted work/gen after building)
    g = os.path.join(TR, 'tools', 'recomp', 'gen.py')
    gen_main = [py, g, os.path.join(img, 'main'), os.path.join(img, 'funcs_main.json'), os.path.join(gen, 'main'), '--hook', GEN_HOOKS]
    if not done('gen', stamp):
        shutil.rmtree(gen, ignore_errors=True)
        run(gen_main, 'gen_main.log', env=env)
        run([py, g, os.path.join(img, 'sdk'), os.path.join(img, 'funcs_sdk.json'), os.path.join(gen, 'sdk'),
             '--base', '0x7180000000', '--prefix', 's', '--plt-all'], 'gen_sdk.log', env=env)
        mark('gen', stamp + '\nhooks ' + GEN_HOOKS)
    elif not done('gen', 'hooks ' + GEN_HOOKS + '\n'):
        # only the hook list changed: regenerate main in place (gen.py rewrites only the files that change, so only
        # those are compiled again)
        run(gen_main, 'gen_main.log', env=env)
        mark('gen', stamp + '\nhooks ' + GEN_HOOKS)
    return img, gen


def build(t, gen):
    step(4, 'compilation (le plus long : de 15 min à 1 h)')
    avx2 = has_avx2()
    march = 'x86-64-v3' if avx2 else 'x86-64-v2'
    if not avx2:
        say('  (processeur sans AVX2 : version plus lente x86-64-v2)')
    ram = ram_gb()
    cores = os.cpu_count() or 4
    pool = max(1, min(cores // 2, int((ram - 4) // 2)))
    say(f'  {ram:.0f} Go de RAM, {cores} coeurs : {pool} fichier(s) compilé(s) à la fois')
    if ram < 12:
        say('  ATTENTION : moins de 12 Go de RAM, la compilation risque d\'échouer (ferme les autres programmes)')
    bdir, obj = os.path.join(WORK, 'build'), os.path.join(WORK, 'obj')
    env = dict(os.environ)
    if WIN:
        bin_ = os.path.join(t['llvm'], 'bin')
        env['PATH'] = bin_ + os.pathsep + env.get('PATH', '')
        env['CC'] = os.path.join(bin_, 'x86_64-w64-mingw32-clang.exe')
        env['CXX'] = os.path.join(bin_, 'x86_64-w64-mingw32-clang++.exe')
        run([sys.executable, os.path.join(TR, 'tools', 'recomp', 'mkninja_windows.py'), '--root', TR,
             '--gen', os.path.join(gen, 'main'), '--out', bdir, '--obj', obj, '--windeps', t['windeps'],
             '--march', march, '--gen-pool', str(pool)], 'mkninja.log', env=env)
    else:
        kit = t['kit']
        bin_ = os.path.join(kit, 'toolchain', 'bin')
        sysroot = os.path.join(kit, 'sysroot')
        env['PATH'] = bin_ + os.pathsep + env.get('PATH', '')
        env['CC'] = f'{bin_}/clang --sysroot={sysroot}'
        env['CXX'] = f'{bin_}/clang++ --sysroot={sysroot}'
        run([sys.executable, os.path.join(TR, 'tools', 'recomp', 'mkninja_linux.py'), '--root', TR,
             '--gen', os.path.join(gen, 'main'), '--out', bdir, '--obj', obj, '--deps', os.path.join(kit, 'deps'),
             '--syslib', os.path.join(kit, 'syslib', 'lib'), '--sysinc', os.path.join(kit, 'syslib', 'include'),
             '--march', march, '--gen-pool', str(pool)], 'mkninja.log', env=env)
    say(f'  compilation en cours… (journal : {os.path.join(CACHE, "ninja.log")})')
    with open(os.path.join(CACHE, 'ninja.log'), 'w', encoding='utf-8', errors='replace') as lf:
        p = subprocess.Popen([t['ninja'], '-C', bdir, '-j', str(max(pool, min(cores, 8)))], stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, env=env, text=True, errors='replace')
        for line in p.stdout:
            lf.write(line)
            if line.startswith('['):
                head = line.split(' ', 1)[0]
                if PROGRESS:
                    try:
                        a, b = head.strip('[]').split('/')
                        emit(f'progress {int(a)} {int(b)}')
                    except ValueError:
                        pass
                else:
                    print('\r  ' + head, end='', flush=True)
        p.wait()
    if not PROGRESS:
        print()
    if p.returncode != 0:
        say(open(os.path.join(CACHE, 'ninja.log'), encoding='utf-8', errors='replace').read()[-3000:])
        die(f'la compilation a échoué (journal : {os.path.join(CACHE, "ninja.log")})')
    return os.path.join(bdir, 'inksplash2' + EXE)


def install_launcher(t):
    """The prebuilt launcher (release, manifest.json) as INSTALL/Inksplash2(.exe); a running one is renamed first
    (Windows allows renaming a running program; the launcher deletes the .old copy at its next start)."""
    if not t.get('launcher') or not INSTALL:
        return None
    dst = os.path.join(INSTALL, 'Inksplash2' + EXE)
    if os.path.exists(dst) and sha256(dst) == sha256(t['launcher']):
        return dst
    if os.path.exists(dst):
        old = dst + '.old'
        try:
            if os.path.exists(old):
                os.remove(old)
        except OSError:
            pass
        try:
            os.replace(dst, old)
        except OSError:
            say('  (lanceur en cours d\'utilisation : il sera mis à jour la prochaine fois)')
            return dst
    shutil.copy2(t['launcher'], dst)
    make_exec(dst)
    say('  lanceur installé : ' + dst)
    return dst


def assemble(t, data, img, exe):
    step(5, 'dossier du jeu')
    os.makedirs(os.path.join(OUT, 'data'), exist_ok=True)
    for f in (exe, os.path.join(ROOT, 'tools', 'logsum.py')):
        shutil.copy2(f, OUT)
    shutil.copy2(t['login'], os.path.join(OUT, 'inksplash2-login' + EXE))   # (the release file name carries a version)
    make_exec(os.path.join(OUT, 'inksplash2-login' + EXE))
    if WIN:
        for dll in os.listdir(os.path.join(t['windeps'], 'bin')):
            if dll.lower().endswith('.dll'):
                shutil.copy2(os.path.join(t['windeps'], 'bin', dll), OUT)
    else:
        os.makedirs(os.path.join(OUT, 'lib'), exist_ok=True)   # (the game's rpath: $ORIGIN/lib)
        shutil.copy2(os.path.join(t['kit'], 'deps', 'sdl3-install', 'lib', 'libSDL3.so.0'), os.path.join(OUT, 'lib'))
    for name, src in (('img', img), ('romfs', os.path.join(data, 'romfs')), ('aoc', os.path.join(data, 'aoc'))):
        dst = os.path.join(OUT, 'data', name)
        if os.path.isdir(src) and not os.path.isdir(dst):
            shutil.move(src, dst)
    if LEGACY:
        import importlib.util
        spec = importlib.util.spec_from_file_location('play_bat', os.path.join(HERE, 'play_bat.py'))
        pb = importlib.util.module_from_spec(spec); spec.loader.exec_module(pb)
        bat = pb.PLAY_BAT.replace('__SERVER__', MANIFEST.get('server', '')).replace('__LANG__', system_language())
        open(os.path.join(OUT, 'Play.bat'), 'w', newline='\r\n').write(bat)
        for old in ('Jouer.bat', 'totk.exe', 'totk.exe.map'):   # (old names: the exe was totk.exe before the rename)
            if os.path.exists(os.path.join(OUT, old)):
                os.remove(os.path.join(OUT, old))
        say(f'  jeu prêt : {OUT}\\Play.bat')
        return
    launcher = install_launcher(t)
    # install.json: what the launcher needs to start the game (paths relative to the install folder when inside it)
    def rel(p):
        try:
            r = os.path.relpath(p, INSTALL)
            return r if not r.startswith('..') else p
        except ValueError:
            return p
    py = sys.executable
    info = {
        'version': 1,
        'os': OSKEY,
        'source': rel(ROOT),
        'python': rel(py),
        'game': rel(OUT),
        'exe': rel(os.path.join(OUT, 'inksplash2' + EXE)),
        'login': rel(os.path.join(OUT, 'inksplash2-login' + EXE)),
        'server': MANIFEST.get('server', ''),
        'repo': MANIFEST.get('repo', ''),
        'language': system_language(),
        'built': time.strftime('%Y-%m-%d %H:%M:%S'),
    }
    old = {}
    try:
        old = json.load(open(os.path.join(INSTALL, 'install.json'), encoding='utf-8'))
    except (OSError, ValueError):
        pass
    if old.get('language'):
        info['language'] = old['language']   # (the launcher's choice, if any, stays)
    tmp = os.path.join(INSTALL, 'install.json.tmp')
    json.dump(info, open(tmp, 'w', encoding='utf-8'), indent=1)
    os.replace(tmp, os.path.join(INSTALL, 'install.json'))
    say(f'  jeu prêt : {OUT}')
    if launcher:
        say(f'  lanceur : {launcher}')


def parse_args(argv):
    global CACHE, WORK, OUT, GAME_DIR, INSTALL, LEGACY, PROGRESS
    a = list(argv)
    dlc = []

    def take(i):
        if i + 1 >= len(a):
            die(f'{a[i]} : valeur manquante')
        return a[i + 1]
    i = 0
    while i < len(a):
        k = a[i]
        if k == '--install':
            INSTALL = os.path.abspath(take(i)); i += 2
        elif k == '--legacy-windows':
            LEGACY = True; INSTALL = os.path.abspath(take(i)); i += 2
        elif k in ('--keys', '--title-keys', '--base', '--update', '--launcher'):
            INPUTS[k[2:].replace('-', '_')] = os.path.abspath(take(i)); i += 2
        elif k == '--dlc':
            dlc.append(os.path.abspath(take(i))); i += 2
        elif k == '--progress':
            PROGRESS = True; i += 1
        else:
            die(f'option inconnue : {k}')
    if dlc:
        INPUTS['dlc'] = dlc
    if not INSTALL:
        die('usage : setup.py --install DOSSIER [--keys prod.keys --base JEU --update MAJ [--dlc DLC ...]] [--progress]')
    CACHE, WORK = os.path.join(INSTALL, 'cache'), os.path.join(INSTALL, 'work')
    if LEGACY:
        OUT, GAME_DIR = os.path.join(INSTALL, 'Splatoon2'), os.path.join(INSTALL, 'game')
        old_game = os.path.join(INSTALL, 'jeu')   # (first installs used the French name)
        if os.path.isdir(old_game) and not os.path.isdir(GAME_DIR):
            os.rename(old_game, GAME_DIR)
        os.makedirs(GAME_DIR, exist_ok=True)
    else:
        OUT = os.path.join(INSTALL, 'game')


def main(argv=None):
    global LOG
    parse_args(sys.argv[1:] if argv is None else argv)
    os.makedirs(CACHE, exist_ok=True); os.makedirs(WORK, exist_ok=True)
    LOG = open(os.path.join(CACHE, 'setup.log'), 'a', encoding='utf-8')
    say(f'Inksplash2 - installation de Splatoon 2 ({"Windows" if WIN else "Linux"}) dans {INSTALL}')
    free = shutil.disk_usage(INSTALL).free / 2**30
    if free < 25 and not done('extract'):
        die(f'il faut environ 25 Go libres sur ce disque (il en reste {free:.0f})')
    t = tools()
    data = extract(t)
    img, gen = lift(t, data)
    exe = build(t, gen)
    assemble(t, data, img, exe)
    emit('done')
    # (work/gen and work/obj are kept: ~700 MB, and updates only rebuild what changed thanks to them)


if __name__ == '__main__':
    main()

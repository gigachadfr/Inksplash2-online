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
import ctypes, glob, hashlib, json, os, re, shutil, ssl, stat, subprocess, sys, tarfile, time, urllib.request, zipfile

# UTF-8 output whatever the system's code page: the launcher reads it as UTF-8, and Windows gives a pipe its ANSI code
# page (cp1252 cannot write Japanese or Russian: the first message failed); -I makes Python ignore PYTHONUTF8
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding='utf-8', errors='replace')
    except (AttributeError, ValueError):
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
TR = os.path.join(ROOT, 'baseline', 'inksplash2-runtime')
WIN = os.name == 'nt'
OSKEY = 'windows' if WIN else 'linux'
EXE = '.exe' if WIN else ''
MANIFEST = json.load(open(os.path.join(HERE, 'manifest.json'), encoding='utf-8'))
FILES = MANIFEST[OSKEY]['files']
# game functions the runtime wraps (gen.py --hook; runtime hook_f_<addr>, hle_online.cpp): 36e150 is the online matching
# sequence's cMatching state (matchmaking countdown), f4448c the Square's people lists (plaza posts of recent players); the others are
# the Great War's (hle_greatwar.cpp), with the changes of tools/recomp/patches_main.txt. android.py gives the same list to the phone
GEN_HOOKS = '36e150,f4448c,1b3ec8,64b140,64b2d4,715974,7003e8,36aa74,73c3fc,73f994,1491304,1745278,750404,1299190,128e57c,73c6f4,1298b08,1298b1c,14cf7dc,14cf288,14cf390,14cf3c0,14cf2a4,1293ce4,1294004,1294030,129405c,12940a0,12940f4,1294120,1295b0c,1b2e64,37a33c,37a55c,a27c50,64b1e8'

CACHE = WORK = OUT = GAME_DIR = INSTALL = None
INPUTS = {}          # --keys / --title-keys / --base / --update / --dlc
LEGACY = False
PROGRESS = False
LOG = None

# messages (messages.txt): the launcher's language (INKSPLASH_UI_LANG, the game's language codes), else French
_COLS = ('fr', 'en', 'de', 'it', 'es', 'nl', 'ru', 'ja')
_MSG = {}
for _l in open(os.path.join(HERE, 'messages.txt'), encoding='utf-8'):
    _f = _l.rstrip('\n').split(' | ')
    if len(_f) == 1 + len(_COLS) and not _l.startswith('#'):
        _MSG[_f[0].strip()] = [x.strip() for x in _f[1:]]
_UI = (os.environ.get('INKSPLASH_UI_LANG') or 'fr').split('-')[0].lower()
_COL = _COLS.index(_UI) if _UI in _COLS else 1


def T(key, **kw):
    m = _MSG.get(key)
    if not m:
        return key
    return (m[_COL] or m[1]).format(**kw)


def say(*a):
    msg = ' '.join(str(x) for x in a)
    print(msg, flush=True)
    if LOG:
        LOG.write(msg + '\n'); LOG.flush()


def emit(line):
    if PROGRESS:
        print('@@' + line, flush=True)


def die(msg):
    say('\n' + T('error', msg=msg))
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


# ---------------------------------------------------------------- a folder Windows protects (Program Files)
def check_folder():
    """There, without administrator rights, updates fail and the game cannot keep its compiled shaders (it compiles them
    again at every start). Run once as administrator, the installer gives the player's own account the right to write in
    the install folder, and in it only: nothing needs those rights afterwards."""
    if not WIN:
        return
    p = os.path.join(INSTALL, '.inksplash2-write')
    try:
        open(p, 'w').close()
        os.remove(p)
    except PermissionError:
        die(T('protected', dir=INSTALL))
    except OSError:
        return   # (another problem: reported where it matters)
    roots = {os.path.normcase(os.path.abspath(os.environ[k])) for k in ('ProgramFiles', 'ProgramFiles(x86)', 'ProgramW6432') if os.environ.get(k)}
    if not any(os.path.normcase(INSTALL).startswith(r + os.sep) for r in roots) or not ctypes.windll.shell32.IsUserAnAdmin():
        return
    tool = lambda n: os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', n)
    try:
        who = subprocess.run([tool('whoami.exe'), '/user', '/fo', 'csv', '/nh'], capture_output=True, text=True, errors='replace').stdout
        sid = re.search(r'S-1-5-[0-9-]+', who).group(0)
        # (OI)(CI): inherited by everything in the folder, what is there and what comes; M: modify
        r = subprocess.run([tool('icacls.exe'), INSTALL, '/grant', f'*{sid}:(OI)(CI)M', '/Q'], capture_output=True, text=True, errors='replace')
        say('  ' + (T('rights', dir=INSTALL) if r.returncode == 0 else f'icacls: {r.returncode} {(r.stdout + r.stderr).strip()[:300]}'))
    except (OSError, AttributeError) as e:
        say(f'  icacls: {e!r}')


# ---------------------------------------------------------------- downloads
def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def ssl_problem(e):
    return isinstance(e, ssl.SSLError) or isinstance(getattr(e, 'reason', None), ssl.SSLError)


def curl(url, dst, headers=(), timeout=600):
    """The same download by the system's curl (certificates checked by Windows itself): on some PCs Python finds no root certificate
    and refuses GitHub, while everything else reaches it (2026-12-28)."""
    exe = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', 'curl.exe') if os.name == 'nt' else 'curl'
    argv = [exe, '-sSL', '--fail', '--proto', '=https', '--retry', '2', '--max-time', str(timeout), '-o', dst]
    for h in headers:
        argv += ['-H', h]
    r = subprocess.run(argv + [url], stdin=subprocess.DEVNULL, stderr=subprocess.PIPE, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if r.returncode:
        raise OSError('curl %d: %s' % (r.returncode, r.stderr.decode('utf-8', 'replace').strip()[:300]))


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
        say('  ' + T('local', path=local))
        shutil.copy2(local, dst + '.part')
        if want and sha256(dst + '.part') != want:
            die(T('bad_sha_local', path=local))
        os.replace(dst + '.part', dst)
        return dst
    say('  ' + T('download', url=url))
    tmp = dst + '.part'
    req = urllib.request.Request(url, headers={'User-Agent': 'Inksplash2-setup'})
    try:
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
                        print('\r    ' + T('mb', got=got >> 20, total=total >> 20), end='', flush=True)
    except OSError as e:
        if not ssl_problem(e):
            raise
        curl(url, tmp, timeout=3600)
    if not PROGRESS:
        print()
    if want and sha256(tmp) != want:
        os.remove(tmp)
        die(T('bad_sha', name=os.path.basename(dst)))
    if not want:
        say('  ' + T('no_sha', name=os.path.basename(dst)))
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
                    die(T('bad_path', name=os.path.basename(archive), entry=n))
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
    step(1, T('step1'))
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
    t['extract'] = make_exec(fetch('extract')) if not done('extract') else None   # (an update does not need it)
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
        die(T('failed', tool=os.path.basename(cmd[0]), log=log_path))


def py_env(t):
    env = dict(os.environ)
    if t.get('pypath'):
        env['PYTHONPATH'] = t['pypath'] + (os.pathsep + env['PYTHONPATH'] if env.get('PYTHONPATH') else '')
    return env


# ---------------------------------------------------------------- steps
def extract(t):
    step(2, T('step2'))
    data = os.path.join(WORK, 'data')
    if not done('extract'):
        if INPUTS.get('base'):
            keys = INPUTS.get('keys')
            if not keys or not os.path.isfile(keys):
                die(T('no_keys'))
            files = [INPUTS['base']] + ([INPUTS['update']] if INPUTS.get('update') else []) + INPUTS.get('dlc', [])
            for f in files:
                if not os.path.isfile(f):
                    die(T('missing', path=f))
            cmd = [t['extract'], '--keys', keys] + (['--title-keys', INPUTS['title_keys']] if INPUTS.get('title_keys') else []) + \
                  ['--out', data] + files
        else:
            if not GAME_DIR or not os.path.isfile(os.path.join(GAME_DIR, 'prod.keys')):
                die(T('put_keys', dir=GAME_DIR) if GAME_DIR else T('not_extracted'))
            if not any(f.lower().endswith(('.nsp', '.xci')) for f in os.listdir(GAME_DIR)):
                die(T('put_nsp', dir=GAME_DIR))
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
        say(T('untested', bid=bid[:16]))
    return data


def lift(t, data):
    step(3, T('step3'))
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
    patches = os.path.join(TR, 'tools', 'recomp', 'patches_main.txt')
    hooks = 'hooks ' + GEN_HOOKS + ' patches ' + hashlib.sha256(open(patches, 'rb').read()).hexdigest()
    gen_main = [py, g, os.path.join(img, 'main'), os.path.join(img, 'funcs_main.json'), os.path.join(gen, 'main'), '--hook', GEN_HOOKS, '--patch', patches]
    if not done('gen', stamp):
        # regenerated in place: gen.py rewrites only the files whose code changed, so an update that fixes the recompiler
        # recompiles only the parts of the game it touches (rmtree made every player rebuild the whole game)
        run(gen_main, 'gen_main.log', env=env)
        run([py, g, os.path.join(img, 'sdk'), os.path.join(img, 'funcs_sdk.json'), os.path.join(gen, 'sdk'),
             '--base', '0x7180000000', '--prefix', 's', '--plt-all'], 'gen_sdk.log', env=env)
        mark('gen', stamp + '\n' + hooks)
    elif not done('gen', hooks + '\n'):
        # only the hooks or the patches changed: regenerate main in place (gen.py rewrites only the files that change, so only
        # those are compiled again)
        run(gen_main, 'gen_main.log', env=env)
        mark('gen', stamp + '\n' + hooks)
    return img, gen


def follow_move(t, bdir, env):
    """The install folder was moved since the last build: what is compiled stays valid (moved.py)."""
    if LEGACY:
        return
    try:
        import importlib.util
        spec = importlib.util.spec_from_file_location('moved', os.path.join(HERE, 'moved.py'))
        m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
        r = m.follow(t['ninja'], bdir, INSTALL, env)
    except Exception as e:   # (only a matter of time: without it ninja compiles everything again)
        say(f'  moved.py: {e!r}')
        return
    if r:
        say('  ' + T('moved', old=r[0], n=r[1]))


def build(t, gen):
    step(4, T('step4'))
    avx2 = has_avx2()
    march = 'x86-64-v3' if avx2 else 'x86-64-v2'
    if not avx2:
        say('  ' + T('no_avx2'))
    ram = ram_gb()
    cores = os.cpu_count() or 4
    pool = max(1, min(cores // 2, int((ram - 4) // 2)))
    say('  ' + T('jobs', ram=f'{ram:.0f}', cores=cores, pool=pool))
    if ram < 12:
        say('  ' + T('low_ram'))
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
    follow_move(t, bdir, env)
    say('  ' + T('building', log=os.path.join(CACHE, 'ninja.log')))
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
        die(T('build_failed', log=os.path.join(CACHE, 'ninja.log')))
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
            say('  ' + T('launcher_busy'))
            return dst
    shutil.copy2(t['launcher'], dst)
    make_exec(dst)
    say('  ' + T('launcher_installed', path=dst))
    return dst


def put(src, dst):
    """Copies src to dst (a file, or a folder to put it in) in one go. A program that runs keeps its own copy: it is
    renamed or unlinked, never written over (the game may be running while an update is being installed)."""
    if os.path.isdir(dst):
        dst = os.path.join(dst, os.path.basename(src))
    tmp, old = dst + '.new', dst + '.old'
    shutil.copy2(src, tmp)
    if WIN and os.path.exists(dst):   # (Windows refuses to replace a running file, but lets it be renamed)
        try:
            if os.path.exists(old):
                os.remove(old)
        except OSError:   # (that one still runs too)
            old = dst + '.%d.old' % os.getpid()
        try:
            os.replace(tmp, dst)
            return dst
        except OSError:
            os.replace(dst, old)
    os.replace(tmp, dst)
    return dst


def clean_old(folder):
    for n in os.listdir(folder):
        if n.endswith('.old'):
            try:
                os.remove(os.path.join(folder, n))
            except OSError:
                pass   # (still running: next time)


def assemble(t, data, img, exe):
    step(5, T('step5'))
    os.makedirs(os.path.join(OUT, 'data'), exist_ok=True)
    clean_old(OUT)
    for f in (exe, os.path.join(ROOT, 'tools', 'logsum.py')):
        put(f, OUT)
    lst = os.path.join(ROOT, 'tools', 'shaders', 'shaders.list.xz')   # (the launcher's "Prepare the shaders": which ones, no code)
    if os.path.exists(lst):
        try:
            import lzma
            with lzma.open(lst) as f, open(os.path.join(OUT, 'shaders.list.new'), 'wb') as o:
                shutil.copyfileobj(f, o)
            os.replace(os.path.join(OUT, 'shaders.list.new'), os.path.join(OUT, 'shaders.list'))
        except (ImportError, OSError) as e:   # (the game works without it)
            say('  shaders.list: %s' % e)
    if os.path.exists(exe + '.map'):   # (Windows: the hang report names the game's functions from it)
        put(exe + '.map', OUT)
    put(t['login'], os.path.join(OUT, 'inksplash2-login' + EXE))   # (the release file name carries a version)
    make_exec(os.path.join(OUT, 'inksplash2-login' + EXE))
    if WIN:
        for dll in os.listdir(os.path.join(t['windeps'], 'bin')):
            if dll.lower().endswith('.dll'):
                put(os.path.join(t['windeps'], 'bin', dll), OUT)
    else:
        os.makedirs(os.path.join(OUT, 'lib'), exist_ok=True)   # (the game's rpath: $ORIGIN/lib)
        put(os.path.join(t['kit'], 'deps', 'sdl3-install', 'lib', 'libSDL3.so.0'), os.path.join(OUT, 'lib'))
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
        say('  ' + T('ready', path=OUT + '\\Play.bat'))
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
    say('  ' + T('ready', path=OUT))
    if launcher:
        say('  ' + T('launcher', path=launcher))


def parse_args(argv):
    global CACHE, WORK, OUT, GAME_DIR, INSTALL, LEGACY, PROGRESS
    a = list(argv)
    dlc = []

    def take(i):
        if i + 1 >= len(a):
            die(T('arg_missing', opt=a[i]))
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
            die(T('arg_unknown', opt=k))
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
    check_folder()
    os.makedirs(CACHE, exist_ok=True); os.makedirs(WORK, exist_ok=True)
    LOG = open(os.path.join(CACHE, 'setup.log'), 'a', encoding='utf-8')
    say(T('title', os='Windows' if WIN else 'Linux', dir=INSTALL))
    free = shutil.disk_usage(INSTALL).free / 2**30
    if free < 25 and not done('extract'):
        die(T('space', free=T('gb', n=f'{free:.0f}')))
    t = tools()
    data = extract(t)
    img, gen = lift(t, data)
    exe = build(t, gen)
    assemble(t, data, img, exe)
    emit('done')
    # (work/gen and work/obj are kept: ~700 MB, and updates only rebuild what changed thanks to them)


if __name__ == '__main__':
    main()

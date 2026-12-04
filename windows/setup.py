"""Inksplash2 Windows installer: builds Splatoon 2 for Windows from the player's own dump.

Put prod.keys (from your Switch) and the Splatoon 2 .nsp files (base game, update 5.5.2, DLC) in windows\\game, then run
setup.bat. Steps (each one is skipped when already done, so the installer can be re-run after an error):
  1. tools: LLVM-mingw (compiler), ninja, capstone (for the recompiler), the Windows libraries and tools of the Inksplash2
     release (no game code in them) - every download is SHA-256 checked
  2. extraction of the dump (inksplash2-extract.exe: exefs of the update, romfs with the update applied, DLC)
  3. NSO images, function list, recompilation of the game code to C++ (tools/recomp/gen.py)
  4. compilation (ninja + clang): 15 min to 1 h depending on the PC, about 1.5-2 GB of RAM per parallel job
  5. the game folder: windows\\Splatoon2 (Play.bat starts the game)
Nothing built from the game may be shared: the Splatoon2 folder is for you only.
"""
import ctypes, hashlib, json, os, shutil, subprocess, sys, time, urllib.request, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TR = os.path.join(ROOT, 'baseline', 'inksplash2-runtime')
CACHE = os.path.join(HERE, 'cache')
GAME = os.path.join(HERE, 'game')
OLD_GAME = os.path.join(HERE, 'jeu')   # (first installs used the French name)
WORK = os.path.join(HERE, 'work')
OUT = os.path.join(HERE, 'Splatoon2')
WIN = os.name == 'nt'
MANIFEST = json.load(open(os.path.join(HERE, 'manifest.json')))
LOG = None
# game functions the runtime wraps (gen.py --hook; runtime hook_f_<addr>, hle_online.cpp): 312260 and 312284 return the
# player's level (INKSPLASH_TEST_LEVEL), 36e150 is the online matching sequence's cMatching state (matchmaking countdown)
GEN_HOOKS = '312260,312284,36e150'


def say(*a):
    msg = ' '.join(str(x) for x in a)
    print(msg, flush=True)
    if LOG:
        LOG.write(msg + '\n'); LOG.flush()


def die(msg):
    say('\nERREUR : ' + msg)
    sys.exit(1)


def done(step, stamp=None):
    p = os.path.join(WORK, '.done_' + step)
    if not os.path.exists(p):
        return False
    return stamp is None or stamp in open(p).read()


def mark(step, stamp=None):
    open(os.path.join(WORK, '.done_' + step), 'w').write(time.ctime() + '\n' + (stamp + '\n' if stamp else ''))


def recomp_stamp():
    """Empreinte du recompilateur : si une mise à jour (update.bat) le change, le code du jeu est regénéré."""
    import glob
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
    """The game language from the Windows display language (INKSPLASH_LANG codes of the runtime)."""
    name = ''
    if WIN:
        buf = ctypes.create_unicode_buffer(85)
        if ctypes.windll.kernel32.GetUserDefaultLocaleName(buf, 85):
            name = buf.value
    else:
        name = os.environ.get('LANG', '').split('.')[0].replace('_', '-')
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
    ent = MANIFEST['files'][key]
    url = ent.get('url') or MANIFEST['release_base'].rstrip('/') + '/' + ent['release']
    dst = os.path.join(CACHE, url.rsplit('/', 1)[1])
    want = ent.get('sha256', '').lower()
    if os.path.exists(dst) and (not want or sha256(dst) == want):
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
                last = time.time(); print(f'\r    {got >> 20} / {total >> 20} Mo', end='', flush=True)
    print()
    if want and sha256(tmp) != want:
        os.remove(tmp)
        die(f'{os.path.basename(dst)} : empreinte SHA-256 incorrecte (téléchargement corrompu ou modifié)')
    if not want:
        say(f'  (pas d\'empreinte connue pour {os.path.basename(dst)} : non vérifié)')
    os.replace(tmp, dst)
    return dst


def unzip(zpath, dst):
    if os.path.isdir(dst):
        return dst
    tmp = dst + '.tmp'
    shutil.rmtree(tmp, ignore_errors=True)
    with zipfile.ZipFile(zpath) as z:
        z.extractall(tmp)
    os.replace(tmp, dst)
    return dst


def tools():
    say('[1/5] outils')
    llvm_root = unzip(fetch('llvm'), os.path.join(CACHE, 'llvm'))
    inner = [d for d in os.listdir(llvm_root) if os.path.isdir(os.path.join(llvm_root, d, 'bin'))]
    llvm = os.path.join(llvm_root, inner[0]) if inner else llvm_root
    ninja_dir = unzip(fetch('ninja'), os.path.join(CACHE, 'ninja'))
    # capstone: the wheel is a zip; its package goes next to the embedded python (python312._pth lists ".")
    pydir = os.path.dirname(sys.executable)
    if not os.path.isdir(os.path.join(pydir, 'capstone')):
        with zipfile.ZipFile(fetch('capstone')) as z:
            z.extractall(pydir)
    windeps = unzip(fetch('windeps'), os.path.join(CACHE, 'windeps'))
    extract = fetch('extract')
    login = fetch('login')
    return {'llvm': llvm, 'ninja': os.path.join(ninja_dir, 'ninja.exe' if WIN else 'ninja'), 'windeps': windeps,
            'extract': extract, 'login': login}


def run(cmd, log_name, env=None, cwd=None):
    say('  > ' + ' '.join(os.path.basename(c) if i == 0 else c for i, c in enumerate(cmd)))
    with open(os.path.join(CACHE, log_name), 'w') as lf:
        p = subprocess.run(cmd, stdout=lf, stderr=subprocess.STDOUT, env=env, cwd=cwd)
    if p.returncode != 0:
        tail = open(os.path.join(CACHE, log_name), errors='replace').read()[-3000:]
        say(tail)
        die(f'{os.path.basename(cmd[0])} a échoué (journal : cache\\{log_name})')


# ---------------------------------------------------------------- steps
def extract(t):
    say('[2/5] extraction du jeu')
    data = os.path.join(WORK, 'data')
    if not done('extract'):
        if not os.path.isfile(os.path.join(GAME, 'prod.keys')):
            die(f'mets prod.keys (les clés de TA Switch) dans {GAME}')
        if not any(f.lower().endswith('.nsp') for f in os.listdir(GAME)):
            die(f'mets les fichiers .nsp de Splatoon 2 (jeu, mise à jour 5.5.2, DLC) dans {GAME}')
        shutil.rmtree(data, ignore_errors=True)
        run([t['extract'], GAME, data], 'extract.log')
        mark('extract')
    info = dict(l.strip().split('=', 1) for l in open(os.path.join(data, 'info.txt')) if '=' in l)
    bid = info.get('main_build_id', '')
    if bid not in MANIFEST['main_build_ids']:
        say(f'ATTENTION : version du jeu non testée (build id {bid[:16]}…) : seule la 5.5.2 (Europe) a été testée.')
    return data


def lift(data):
    say('[3/5] recompilation du code du jeu (quelques minutes)')
    py = sys.executable
    img = os.path.join(WORK, 'img')
    gen = os.path.join(WORK, 'gen')
    moved = os.path.join(OUT, 'data', 'img')   # (assemble() moved the images into the game folder)
    if not os.path.exists(os.path.join(img, 'main.json')) and os.path.exists(os.path.join(moved, 'main.json')):
        shutil.rmtree(img, ignore_errors=True)
        shutil.move(moved, img)
    if not os.path.exists(os.path.join(img, 'main.json')):   # images gone: redo them (needs work\data\exefs)
        for st in ('nso', 'funcs'):
            if done(st):
                os.remove(os.path.join(WORK, '.done_' + st))
    if not done('nso'):
        os.makedirs(img, exist_ok=True)
        for m in ('main', 'sdk', 'rtld'):
            run([py, os.path.join(TR, 'tools', 'nso.py'), os.path.join(data, 'exefs', m), os.path.join(img, m)], f'nso_{m}.log')
        mark('nso')
    if not done('funcs'):
        for m in ('main', 'sdk'):
            run([py, os.path.join(TR, 'tools', 'funcs.py'), os.path.join(img, m), os.path.join(img, f'funcs_{m}.json')], f'funcs_{m}.log')
        mark('funcs')
    stamp = recomp_stamp()
    if not done('gen', stamp) and done('gen') and not open(os.path.join(WORK, '.done_gen')).read().count('recomp '):
        mark('gen', stamp)   # (installé avant l'empreinte : on suppose le code à jour)
    if done('gen') and not (os.path.isdir(os.path.join(gen, 'main')) and os.listdir(os.path.join(gen, 'main'))):
        os.remove(os.path.join(WORK, '.done_gen'))   # (an older setup.py deleted work\gen after building)
    g = os.path.join(TR, 'tools', 'recomp', 'gen.py')
    if not done('gen', stamp):
        shutil.rmtree(gen, ignore_errors=True)
        run([py, g, os.path.join(img, 'main'), os.path.join(img, 'funcs_main.json'), os.path.join(gen, 'main'),
             '--hook', GEN_HOOKS], 'gen_main.log')
        run([py, g, os.path.join(img, 'sdk'), os.path.join(img, 'funcs_sdk.json'), os.path.join(gen, 'sdk'),
             '--base', '0x7180000000', '--prefix', 's', '--plt-all'], 'gen_sdk.log')
        mark('gen', stamp + '\nhooks ' + GEN_HOOKS)
    elif not done('gen', 'hooks ' + GEN_HOOKS + '\n'):
        # only the hook list changed: regenerate main in place (gen.py rewrites only the files that change, so only
        # those are compiled again)
        run([py, g, os.path.join(img, 'main'), os.path.join(img, 'funcs_main.json'), os.path.join(gen, 'main'),
             '--hook', GEN_HOOKS], 'gen_main.log')
        mark('gen', stamp + '\nhooks ' + GEN_HOOKS)
    return img, gen


def build(t, gen):
    say('[4/5] compilation (le plus long : de 15 min à 1 h)')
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
    bin_ = os.path.join(t['llvm'], 'bin')
    env['PATH'] = bin_ + os.pathsep + env.get('PATH', '')
    ext = '.exe' if WIN else ''
    env['CC'] = os.path.join(bin_, 'x86_64-w64-mingw32-clang' + ext)
    env['CXX'] = os.path.join(bin_, 'x86_64-w64-mingw32-clang++' + ext)
    run([sys.executable, os.path.join(TR, 'tools', 'recomp', 'mkninja_windows.py'), '--root', TR,
         '--gen', os.path.join(gen, 'main'), '--out', bdir, '--obj', obj, '--windeps', t['windeps'],
         '--march', march, '--gen-pool', str(pool)], 'mkninja.log', env=env)
    say('  compilation en cours… (journal : cache\\ninja.log)')
    with open(os.path.join(CACHE, 'ninja.log'), 'w') as lf:
        p = subprocess.Popen([t['ninja'], '-C', bdir, '-j', str(max(pool, min(cores, 8)))], stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, env=env, text=True, errors='replace')
        for line in p.stdout:
            lf.write(line)
            if line.startswith('['):
                print('\r  ' + line.split(' ', 1)[0], end='', flush=True)
        p.wait()
    print()
    if p.returncode != 0:
        say(open(os.path.join(CACHE, 'ninja.log'), errors='replace').read()[-3000:])
        die('la compilation a échoué (journal : cache\\ninja.log)')
    return os.path.join(bdir, 'inksplash2.exe')


PLAY_BAT = r'''@echo off
rem Splatoon 2 (Inksplash2). Sauvegardes et journaux : %APPDATA%\Inksplash2
setlocal
cd /d "%~dp0"
set "ST=%APPDATA%\Inksplash2"
if not exist "%ST%\userdata" mkdir "%ST%\userdata"
set "INKSPLASH_IMG=%~dp0data\img"
set "INKSPLASH_ROMFS=%~dp0data\romfs"
set "INKSPLASH_AOC_DIR=%~dp0data\aoc"
set "INKSPLASH_USERDATA=%ST%\userdata"
if not defined INKSPLASH_LANG set "INKSPLASH_LANG=__LANG__"
set INKSPLASH_LIFT_ALL=1
set INKSPLASH_NVN_INT=0=53
set INKSPLASH_FPS=0
set INKSPLASH_AUX=bypass
set INKSPLASH_SHADOW_SCALE=1
set LARECOMP_SYNC_SHADERS=persistent
set LARECOMP_OCCLUSION=real
rem options personnelles : %APPDATA%\Inksplash2\options.txt, une ligne NOM=valeur par option (# = commentaire) ;
rem elles remplacent les reglages ci-dessus (ex. LARECOMP_NO_GPL=1)
if exist "%ST%\options.txt" for /f "usebackq eol=# tokens=1,* delims==" %%a in ("%ST%\options.txt") do set "%%a=%%b"
rem mise a jour : si GitHub a une version plus recente que celle installee, proposer update.bat (dans une autre fenetre :
rem il reecrit ce fichier) ; GitHub injoignable ou INKSPLASH_NO_UPDATE_CHECK=1 : le jeu demarre directement
set "PY=%~dp0..\cache\python\python.exe"
if not defined INKSPLASH_NO_UPDATE_CHECK if exist "%PY%" if exist "%~dp0..\update.py" if exist "%~dp0..\update.bat" (
  "%PY%" -I "%~dp0..\update.py" --check
  if errorlevel 10 (
    choice /c ON /n /m "Installer la mise a jour maintenant ? [O/N] "
    if not errorlevel 2 (
      echo La mise a jour s'ouvre dans une autre fenetre : relance Play.bat quand elle est terminee.
      start "Inksplash2 - mise a jour" "%~dp0..\update.bat"
      exit /b 0
    )
  )
)
rem en ligne : serveur Inksplash2 (connexion Discord dans le navigateur la premiere fois) ; SERVER= (vide) pour jouer hors ligne
if not defined SERVER set "SERVER=__SERVER__"
if not "%SERVER%"=="" (
  "%~dp0inksplash2-login.exe" -server %SERVER% -state "%ST%\online" && (
    for /f "usebackq tokens=1,* delims==" %%a in ("%ST%\online\online.env") do set "%%a=%%b"
    set "INKSPLASH_ACCOUNT_FILE=%ST%\online\account.txt"
    set "INKSPLASH_BCAT_DIR=%ST%\online\bcat"
  ) || echo Connexion au serveur impossible : le jeu demarre hors ligne.
)
rem logo de l'ecran titre pendant les festivals speciaux (le jeu n'a que celui d'Halloween) : une copie de l'ecran titre
rem par type de festival, faite depuis tes fichiers du jeu (refaite seulement si besoin) ; le jeu prend celle du festival en cours
if exist "%PY%" if exist "%~dp0..\..\tools\patch\title_logo.py" (
  "%PY%" -I "%~dp0..\..\tools\patch\title_logo.py" build "%~dp0data\romfs" "%ST%\titlelogo" && set "INKSPLASH_TITLELOGO_DIR=%ST%\titlelogo"
)
rem un journal de plus d'1 Go (ancienne version sans limite) est supprime ; les suites (.more) du lancement d'avant aussi
for %%F in ("%ST%\splat2*.log") do if %%~zF GEQ 1000000000 del /q "%%~fF"
del /q "%ST%\splat2.more*.log" "%ST%\splat2.short.log" 2>nul
if exist "%ST%\splat2.log" move /y "%ST%\splat2.log" "%ST%\splat2.prev.log" >nul
echo Journal : %ST%\splat2.log
"%~dp0inksplash2.exe" > "%ST%\splat2.log" 2>&1
set "CODE=%ERRORLEVEL%"
rem resume court du journal (quelques dizaines de Ko) : c'est lui qu'il faut envoyer
set "PY=%~dp0..\cache\python\python.exe"
if exist "%PY%" if exist "%~dp0logsum.py" "%PY%" -I "%~dp0logsum.py" "%ST%\splat2.log" "%ST%\splat2.more.prev.log" "%ST%\splat2.more.log" -o "%ST%\splat2.short.log"
set "SEND=%ST%\splat2.short.log"
if not exist "%SEND%" set "SEND=%ST%\splat2.log"
echo.
echo En cas de probleme, envoie ce fichier : %SEND%
rem un crash se voit aussi dans le journal : un code de sortie 0 malgre un crash (tester 2026-12-03) fermait la fenetre
if "%CODE%"=="0" findstr /l /c:"[crash] " "%ST%\splat2.log" "%ST%\splat2.more.log" >nul 2>&1 && set "CODE=crash"
if "%CODE%"=="0" goto :eof
echo.
echo Le jeu s'est arrete avec une erreur ^(code %CODE%^).
rem rapport de crash : le resume et le journal (sa fin, 8 Mo au plus) envoyes au serveur, si le joueur est d'accord
if "%SERVER%"=="" goto :nosend
if not exist "%ST%\online\credential" goto :nosend
choice /c ON /n /m "Envoyer le rapport de crash au serveur Inksplash2 ? [O/N] "
if errorlevel 2 goto :nosend
"%~dp0inksplash2-login.exe" -server %SERVER% -state "%ST%\online" -report "%ST%\splat2.short.log" -report "%ST%\splat2.log" && (
  echo Rapport envoye, merci !
  pause
  goto :eof
)
echo L'envoi a echoue.
:nosend
echo Envoie ce fichier pour le debogage : %SEND%
echo ^(le journal complet splat2.log seulement si on te le demande^)
explorer /select,"%SEND%"
pause
'''


def assemble(t, data, img, exe):
    say('[5/5] dossier du jeu')
    os.makedirs(os.path.join(OUT, 'data'), exist_ok=True)
    for f in (exe, os.path.join(ROOT, 'tools', 'logsum.py')):
        shutil.copy2(f, OUT)
    shutil.copy2(t['login'], os.path.join(OUT, 'inksplash2-login.exe'))   # (the release file name carries a version)
    for dll in os.listdir(os.path.join(t['windeps'], 'bin')):
        if dll.lower().endswith('.dll'):
            shutil.copy2(os.path.join(t['windeps'], 'bin', dll), OUT)
    for name, src in (('img', img), ('romfs', os.path.join(data, 'romfs')), ('aoc', os.path.join(data, 'aoc'))):
        dst = os.path.join(OUT, 'data', name)
        if os.path.isdir(src) and not os.path.isdir(dst):
            shutil.move(src, dst)
    bat = PLAY_BAT.replace('__SERVER__', MANIFEST.get('server', '')).replace('__LANG__', system_language())
    open(os.path.join(OUT, 'Play.bat'), 'w', newline='\r\n').write(bat)
    for old in ('Jouer.bat', 'totk.exe', 'totk.exe.map'):   # (old names: the exe was totk.exe before the rename)
        if os.path.exists(os.path.join(OUT, old)):
            os.remove(os.path.join(OUT, old))
    say(f'  jeu prêt : {OUT}\\Play.bat')


def main():
    global LOG
    if os.path.isdir(OLD_GAME) and not os.path.isdir(GAME):
        os.rename(OLD_GAME, GAME)
    os.makedirs(CACHE, exist_ok=True); os.makedirs(WORK, exist_ok=True); os.makedirs(GAME, exist_ok=True)
    LOG = open(os.path.join(CACHE, 'setup.log'), 'a')
    say('Inksplash2 - installation de Splatoon 2 pour Windows')
    free = shutil.disk_usage(HERE).free / 2**30
    if free < 25 and not done('extract'):
        die(f'il faut environ 25 Go libres sur ce disque (il en reste {free:.0f})')
    t = tools()
    data = extract(t)
    img, gen = lift(data)
    exe = build(t, gen)
    assemble(t, data, img, exe)
    # (work\gen and work\obj are kept: ~700 MB, and update.bat only rebuilds what changed thanks to them)



if __name__ == '__main__':
    main()

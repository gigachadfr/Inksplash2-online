"""Inksplash2 launcher installs: updates the project's source (DIR/src) to the newest commit of the main branch.

  update.py --install DIR [--check] [--force]
    --check   exit code 10 when GitHub has a newer version than the installed one, 0 when up to date or unreachable
              (prints "@@update <sha> <installed sha>"); downloads nothing
The launcher runs it from a copy (DIR/cache/update.py), then tools/install/setup.py --install DIR, which only rebuilds what
changed. DIR/src only holds the project's files (the repository): it is replaced as a whole, nothing personal is in it.
The commit of the source is in DIR/src/.version.
"""
import io, json, os, shutil, ssl, subprocess, sys, tempfile, urllib.request, zipfile

# UTF-8 output whatever the system's code page: the launcher reads it as UTF-8, and Windows gives a pipe its ANSI code
# page (cp1252 cannot write Japanese or Russian: the first message failed); -I makes Python ignore PYTHONUTF8
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding='utf-8', errors='replace')
    except (AttributeError, ValueError):
        pass

BRANCH = 'main'

# messages in the launcher's language (INKSPLASH_UI_LANG; this file runs alone, from the launcher's copy: the table is here)
_COLS = ('fr', 'en', 'de', 'it', 'es', 'nl', 'ru', 'ja')
_MSG = {
    'download': ('Téléchargement de la version {v}...', 'Downloading version {v}...', 'Version {v} wird heruntergeladen...',
                 'Download della versione {v}...', 'Descargando la versión {v}...', 'Versie {v} downloaden...',
                 'Загрузка версии {v}...', 'バージョン {v} をダウンロード中...'),
    'updated': ('Source mise à jour vers {v} ({n} fichiers).', 'Source updated to {v} ({n} files).',
                'Quellen auf {v} aktualisiert ({n} Dateien).', 'Sorgenti aggiornate a {v} ({n} file).',
                'Fuentes actualizadas a {v} ({n} archivos).', 'Bronnen bijgewerkt naar {v} ({n} bestanden).',
                'Исходники обновлены до {v} (файлов: {n}).', 'ソースを {v} に更新しました（{n} ファイル）。'),
    'up_to_date': ('Déjà à jour (version {v}).', 'Already up to date (version {v}).', 'Bereits aktuell (Version {v}).',
                   'Già aggiornato (versione {v}).', 'Ya está actualizado (versión {v}).', 'Al bijgewerkt (versie {v}).',
                   'Уже обновлено (версия {v}).', 'すでに最新です（バージョン {v}）。'),
    'failed': ('Mise à jour impossible : {e}', 'Update failed: {e}', 'Update fehlgeschlagen: {e}',
               'Aggiornamento non riuscito: {e}', 'No se pudo actualizar: {e}', 'Bijwerken mislukt: {e}',
               'Не удалось обновить: {e}', 'アップデートに失敗しました：{e}'),
    'protected': ("Windows protège le dossier {dir} : impossible d'y écrire. Ferme le launcher, fais un clic droit dessus, « Exécuter en tant qu'administrateur », puis recommence.",
                  'Windows protects the folder {dir}: nothing can be written there. Close the launcher, right-click it, "Run as administrator", then try again.',
                  'Windows schützt den Ordner {dir}: Schreiben ist dort nicht möglich. Schließe den Launcher, klicke ihn mit der rechten Maustaste an, „Als Administrator ausführen“, und versuche es erneut.',
                  'Windows protegge la cartella {dir}: non è possibile scriverci. Chiudi il launcher, fai clic destro su di esso, "Esegui come amministratore", poi riprova.',
                  'Windows protege la carpeta {dir}: no se puede escribir en ella. Cierra el launcher, haz clic derecho en él, «Ejecutar como administrador», y vuelve a intentarlo.',
                  'Windows beschermt de map {dir}: schrijven is daar niet mogelijk. Sluit de launcher, klik er met de rechtermuisknop op, "Als administrator uitvoeren", en probeer het opnieuw.',
                  'Windows защищает папку {dir}: запись в неё невозможна. Закрой лаунчер, нажми на него правой кнопкой мыши, «Запуск от имени администратора», и попробуй ещё раз.',
                  'Windows がフォルダー {dir} を保護しているため、書き込めません。ランチャーを閉じ、右クリックして「管理者として実行」を選び、もう一度試してください。'),
}
_UI = (os.environ.get('INKSPLASH_UI_LANG') or 'fr').split('-')[0].lower()


def T(key, **kw):
    return _MSG[key][_COLS.index(_UI) if _UI in _COLS else 1].format(**kw)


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


def get(url, accept=None, timeout=120):
    h = {'User-Agent': 'Inksplash2-update'}
    if accept:
        h['Accept'] = accept
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=timeout) as r:
            return r.read()
    except OSError as e:
        if not ssl_problem(e):
            raise
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, 'f')
        curl(url, p, ['%s: %s' % kv for kv in h.items()], timeout)
        with open(p, 'rb') as f:
            return f.read()


def read(p):
    try:
        return open(p, encoding='utf-8').read().strip()
    except OSError:
        return ''


def protected(d):
    """Windows refuses to write in this folder (Program Files without administrator rights)."""
    if os.name != 'nt':
        return False
    p = os.path.join(d, '.inksplash2-write')
    try:
        open(p, 'w').close()
        os.remove(p)
    except PermissionError:
        return True
    except OSError:
        pass   # (another problem: reported where it matters)
    return False


def latest(repo, timeout):
    sha = get(f'https://api.github.com/repos/{repo}/commits/{BRANCH}', 'application/vnd.github.sha', timeout=timeout).decode().strip()
    if len(sha) != 40 or any(c not in '0123456789abcdef' for c in sha):
        raise RuntimeError(f'réponse inattendue de GitHub : {sha[:80]!r}')
    return sha


def install(repo, sha, src):
    """The repository at commit sha into src (via src.new, then swapped)."""
    print(T('download', v=sha[:7]), flush=True)
    z = zipfile.ZipFile(io.BytesIO(get(f'https://codeload.github.com/{repo}/zip/{sha}', timeout=600)))
    new = src + '.new'
    shutil.rmtree(new, ignore_errors=True)
    n = 0
    for info in z.infolist():
        name = info.filename
        if info.is_dir() or '/' not in name:
            continue
        rel = name.split('/', 1)[1]   # (the zip has one root folder "<repo>-<commit>/")
        parts = rel.split('/')
        if not rel or rel.startswith('/') or '..' in parts or ':' in rel:
            continue
        dst = os.path.join(new, *parts)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        data = z.read(info)
        # an unchanged file keeps its date: the build (ninja) compiles again what is newer than its output, and every
        # file of the game's code includes the runtime's headers (a new date on all of them = everything again)
        cur = os.path.join(src, *parts)
        try:
            same = os.path.getsize(cur) == len(data) and open(cur, 'rb').read() == data
        except OSError:
            same = False
        if same:
            shutil.copy2(cur, dst)
            n += 1
            continue
        with open(dst, 'wb') as f:
            f.write(data)
        mode = (info.external_attr >> 16) & 0o777
        if mode and os.name != 'nt':
            os.chmod(dst, mode)
        n += 1
    open(os.path.join(new, '.version'), 'w', encoding='utf-8').write(sha + '\n')
    old = src + '.old'
    shutil.rmtree(old, ignore_errors=True)
    if os.path.isdir(src):
        os.replace(src, old)
    os.replace(new, src)
    shutil.rmtree(old, ignore_errors=True)
    print(T('updated', v=sha[:7], n=n), flush=True)


def main(argv):
    if '--install' not in argv:
        sys.exit('usage : update.py --install DOSSIER [--check] [--force]')
    inst = os.path.abspath(argv[argv.index('--install') + 1])
    src = os.path.join(inst, 'src')
    repo = 'gigachadfr/Inksplash2-online'
    try:
        repo = json.load(open(os.path.join(src, 'tools', 'install', 'manifest.json'), encoding='utf-8')).get('repo', repo)
    except (OSError, ValueError):
        pass
    have = read(os.path.join(src, '.version'))
    if '--check' in argv:
        try:
            sha = latest(repo, 6)
        except Exception:
            return 0
        if sha == have:
            return 0
        print(f'@@update {sha} {have or "-"}', flush=True)
        return 10
    if protected(inst):   # (before the download)
        print('@@error ' + T('protected', dir=inst), flush=True)
        sys.exit(T('protected', dir=inst))
    try:
        sha = latest(repo, 30)
        if sha == have and '--force' not in argv:
            print(T('up_to_date', v=sha[:7]))
            return 0
        install(repo, sha, src)
    except Exception as e:   # (network, GitHub unreachable...)
        print('@@error ' + T('failed', e=e), flush=True)
        sys.exit(T('failed', e=e))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

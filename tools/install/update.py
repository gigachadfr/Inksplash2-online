"""Inksplash2 launcher installs: updates the project's source (DIR/src) to the newest commit of the main branch.

  update.py --install DIR [--check] [--force]
    --check   exit code 10 when GitHub has a newer version than the installed one, 0 when up to date or unreachable
              (prints "@@update <sha> <installed sha>"); downloads nothing
The launcher runs it from a copy (DIR/cache/update.py), then tools/install/setup.py --install DIR, which only rebuilds what
changed. DIR/src only holds the project's files (the repository): it is replaced as a whole, nothing personal is in it.
The commit of the source is in DIR/src/.version.
"""
import io, json, os, shutil, sys, urllib.request, zipfile

BRANCH = 'main'


def get(url, accept=None, timeout=120):
    h = {'User-Agent': 'Inksplash2-update'}
    if accept:
        h['Accept'] = accept
    with urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=timeout) as r:
        return r.read()


def read(p):
    try:
        return open(p, encoding='utf-8').read().strip()
    except OSError:
        return ''


def latest(repo, timeout):
    sha = get(f'https://api.github.com/repos/{repo}/commits/{BRANCH}', 'application/vnd.github.sha', timeout=timeout).decode().strip()
    if len(sha) != 40 or any(c not in '0123456789abcdef' for c in sha):
        raise RuntimeError(f'réponse inattendue de GitHub : {sha[:80]!r}')
    return sha


def install(repo, sha, src):
    """The repository at commit sha into src (via src.new, then swapped)."""
    print(f'Téléchargement de la version {sha[:7]}...', flush=True)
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
        with open(dst, 'wb') as f:
            f.write(z.read(info))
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
    print(f'Source mise à jour vers {sha[:7]} ({n} fichiers).', flush=True)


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
    try:
        sha = latest(repo, 30)
        if sha == have and '--force' not in argv:
            print(f'Déjà à jour (version {sha[:7]}).')
            return 0
        install(repo, sha, src)
    except Exception as e:   # (network, GitHub unreachable...)
        print(f'@@error Mise à jour impossible : {e}', flush=True)
        sys.exit(f'Mise à jour impossible : {e}')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

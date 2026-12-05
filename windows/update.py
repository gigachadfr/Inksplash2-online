"""Inksplash2 : mise à jour depuis GitHub (dernière version de la branche main), sans toucher à tes fichiers.

Remplace les fichiers du dépôt par ceux de la dernière version. Ne touche jamais à windows\\game (tes .nsp / clés),
windows\\work, windows\\cache ni windows\\Splatoon2. Les fichiers supprimés dans la nouvelle version sont supprimés
aussi (seulement ceux que la mise à jour précédente avait installés). update.bat relance ensuite setup.bat, qui ne
recompile que ce qui a changé.
"""
import io
import json
import os
import sys
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CACHE = os.path.join(HERE, 'cache')
REPO = json.load(open(os.path.join(ROOT, 'tools', 'install', 'manifest.json'), encoding='utf-8')).get('repo', 'gigachadfr/Inksplash2-online')
BRANCH = 'main'
KEEP = ('windows/game/', 'windows/jeu/', 'windows/work/', 'windows/cache/', 'windows/Splatoon2/')   # jamais modifiés
VERSION = os.path.join(CACHE, 'version.txt')    # commit installé
FILES = os.path.join(CACHE, 'files.txt')        # fichiers installés par la dernière mise à jour


def get(url, accept=None, timeout=120):
    h = {'User-Agent': 'Inksplash2-update'}
    if accept:
        h['Accept'] = accept
    with urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=timeout) as r:
        return r.read()


def check():
    """--check (Play.bat at start): exit code 10 when GitHub has a newer version than the installed one, 0 when up to
    date or when GitHub can't be reached (the game then starts as usual). Downloads nothing."""
    try:
        sha = get(f'https://api.github.com/repos/{REPO}/commits/{BRANCH}', 'application/vnd.github.sha', timeout=6).decode().strip()
    except Exception:
        return 0
    if len(sha) != 40 or any(c not in '0123456789abcdef' for c in sha):
        return 0
    have = read(VERSION).strip()
    if have == sha:
        return 0
    # (no version file: installed without update.bat, version unknown -> offered once; the update writes the file)
    print(f'Nouvelle version disponible : {sha[:7]} (installee : {have[:7] if have else "inconnue"}).')
    return 10


def read(p):
    try:
        return open(p, encoding='utf-8').read()
    except OSError:
        return ''


def main():
    os.makedirs(CACHE, exist_ok=True)
    print(f'Recherche de la dernière version ({REPO})...')
    sha = get(f'https://api.github.com/repos/{REPO}/commits/{BRANCH}', 'application/vnd.github.sha').decode().strip()
    if len(sha) != 40 or any(c not in '0123456789abcdef' for c in sha):
        sys.exit(f'réponse inattendue de GitHub : {sha[:80]!r}')
    if read(VERSION).strip() == sha and '--force' not in sys.argv:
        print(f'Déjà à jour (version {sha[:7]}).')
        return
    print(f'Téléchargement de la version {sha[:7]}...')
    data = get(f'https://codeload.github.com/{REPO}/zip/{sha}')
    z = zipfile.ZipFile(io.BytesIO(data))
    new = {}
    for info in z.infolist():
        name = info.filename
        if info.is_dir() or '/' not in name:
            continue
        rel = name.split('/', 1)[1]   # (le zip a un dossier racine "<dépôt>-<commit>/")
        parts = rel.split('/')
        if not rel or rel.startswith('/') or '..' in parts or ':' in rel or rel.startswith(KEEP):
            continue
        new[rel] = info
    changed = 0
    for rel, info in new.items():
        dst = os.path.join(ROOT, *rel.split('/'))
        b = z.read(info)
        try:
            if open(dst, 'rb').read() == b:
                continue
        except OSError:
            pass
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        tmp = dst + '.maj'
        with open(tmp, 'wb') as f:
            f.write(b)
        os.replace(tmp, dst)
        changed += 1
    removed = 0
    for rel in read(FILES).splitlines():
        rel = rel.strip()
        if rel and rel not in new and not rel.startswith(KEEP) and '..' not in rel.split('/'):
            p = os.path.join(ROOT, *rel.split('/'))
            if os.path.isfile(p):
                os.remove(p)
                removed += 1
    open(FILES, 'w', encoding='utf-8').write('\n'.join(sorted(new)) + '\n')
    open(VERSION, 'w', encoding='utf-8').write(sha + '\n')
    print(f'Mis à jour vers {sha[:7]} : {changed} fichier(s) modifié(s), {removed} supprimé(s).')


if __name__ == '__main__':
    if '--check' in sys.argv:
        sys.exit(check())
    try:
        main()
    except Exception as e:   # (réseau, GitHub indisponible...)
        sys.exit(f'Mise à jour impossible : {e}')

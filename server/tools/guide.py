#!/usr/bin/env python3
"""The pictures of the website's install guide (/installer), in the 8 languages: the installer and the launcher themselves,
drawn off screen by a test build of the launcher (tools/release/build_launcher.sh dev), with nothing of a real game or account.

    guide.py LAUNCHER_DEV [--login INKSPLASH2_LOGIN] [--only LANG,...] [--pictures NAME,...]

--login: the sign-in program, so that the Play page shows the server's schedules (public pages: no account). Needs ImageMagick. Writes, for the server,
site/static/guide/<lang>/<picture>.webp and site/guide.txt: "lang picture width height x,y ...", where x,y are the places of the
numbers the page puts over the picture (in percent; their meaning: site/installer.html).
"""
import concurrent.futures, json, os, pathlib, shutil, subprocess, sys, tempfile

LANGS = {'fr': 'fr', 'en': 'en-US', 'de': 'de', 'it': 'it', 'es': 'es', 'nl': 'nl', 'ru': 'ru', 'ja': 'ja'}   # catalogue column: launcher's code
SITE = pathlib.Path(__file__).resolve().parent.parent / 'cmd/inksplash2-server/site'
# name: (size, launcher's arguments, environment, cut x y w h, marks: a place, or 'ink' = the corner of the green button under y)
W, N = ['--wizard', '--page'], ['--page']
SHOTS = {
    'folder-windows': ('960x540', W + ['1'], {'INKSPLASH_SHOT_WIZARD': 'windows'}, None, [(266, 157), ('ink', 400)]),
    'folder-linux': ('960x540', W + ['1'], {'INKSPLASH_SHOT_WIZARD': 'linux'}, None, [(266, 157), ('ink', 400)]),
    'files': ('960x850', W + ['2'], {'INKSPLASH_SHOT_WIZARD': 'linux'}, None, 'cards'),
    'install': ('960x540', W + ['3'], {'INKSPLASH_SHOT_WIZARD': 'linux'}, None, []),
    'done-windows': ('960x640', W + ['4'], {'INKSPLASH_SHOT_WIZARD': 'windows'}, None, ['check', ('ink', 540)]),
    'done-linux': ('960x640', W + ['4'], {'INKSPLASH_SHOT_WIZARD': 'linux'}, None, ['check', ('ink', 540)]),
    'play': ('1100x720', N + ['0'], {'INKSPLASH_SHOT_NET': '1'}, None, [(262, 486)]),
    'make': ('1100x1080', N + ['8', '--tab', 'install'], {'INKSPLASH_SHOT_PHONE': '0', 'INKSPLASH_SHOT_NET': '1'}, None, [(18, 529), (248, 490), ('ink', 700)]),
    'code': ('1100x980', N + ['8', '--tab', 'install'], {'INKSPLASH_SHOT_PHONE': '3'}, (492, 'sticker', 568, 324), [(506, 110)]),
}


def pixels(png):
    w, h = map(int, subprocess.run(['magick', 'identify', '-format', '%w %h', png], capture_output=True, text=True, check=True).stdout.split())
    return w, h, subprocess.run(['magick', png, '-depth', '8', 'rgb:-'], capture_output=True, check=True).stdout


def ink(px, x, y):   # the green of the buttons
    w, _, d = px
    r, g, b = d[(y * w + x) * 3:(y * w + x) * 3 + 3]
    return g > 215 and b < 170 and 40 < r < 215 and g - b > 80


def corner(px, x0, y0):   # the first unbroken line of green under y0, right of x0 (green words have holes)
    w, h, _ = px
    for y in range(y0, h):
        run = 0
        for x in range(x0, w):
            run = run + 1 if ink(px, x, y) else 0
            if run > 90:
                return x - run - 9, y
    raise SystemExit('no green button under %d' % y0)


def cards(px):   # the four boxes of the files page: the places of their "Browse" buttons, by the change of colour on their left edge
    w, h, d = px
    at = lambda y: sum(d[(y * w + 292) * 3:(y * w + 292) * 3 + 3]) - sum(d[(y * w + 274) * 3:(y * w + 274) * 3 + 3])
    rows, on = [], None
    for y in range(120, h - 100):
        if at(y) > 9:
            on = y if on is None else on
        elif on is not None:
            if y - on > 70:
                rows.append((on + y) // 2)
            on = None
    if len(rows) != 4:
        raise SystemExit('files: %d boxes' % len(rows))
    return [(268, y) for y in rows] + [corner(px, 600, 720)]


def shot(launcher, login, lang, name):
    size, args, env, cut, marks = SHOTS[name]
    with tempfile.TemporaryDirectory(prefix='guide-') as t:
        t = pathlib.Path(t)
        for d in ('home/.config', 'home/.local/share', 'run', 'install/game'):
            (t / d).mkdir(parents=True)
        (t / 'run').chmod(0o700)
        if login:
            shutil.copy(login, t / 'install/game/inksplash2-login')
        (t / 'install/install.json').write_text(json.dumps({'version': 1, 'os': 'linux', 'source': 'src', 'game': 'game', 'exe': 'game/inksplash2',
            'login': 'game/inksplash2-login', 'server': 'https://splat.giga-chad.eu', 'repo': 'gigachadfr/Inksplash2-online'}))
        e = {k: v for k, v in os.environ.items() if k not in ('DISPLAY', 'WAYLAND_DISPLAY', 'DBUS_SESSION_BUS_ADDRESS')}
        e.update(env, HOME=str(t / 'home'), XDG_DATA_HOME=str(t / 'home/.local/share'), XDG_CONFIG_HOME=str(t / 'home/.config'),
                 XDG_RUNTIME_DIR=str(t / 'run'), SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy')
        png = str(t / 'a.png')
        subprocess.run(['nice', launcher, '--dir', str(t / 'install'), '--lang', LANGS[lang], *args, '--size', size,
                        '--frames', '300' if 'INKSPLASH_SHOT_NET' in env else '50', '--shot', png], env=e, timeout=40, check=True, capture_output=True)
        px = pixels(png)
        if marks == 'cards':
            at = cards(px)
        else:
            at = []
            if cut and cut[1] == 'sticker':   # (the card's green title: the cards above it are not as high in every language)
                y = next(y for y in range(440, px[1]) if sum(ink(px, x, y) for x in range(515, 760)) > 60)
                cut = (cut[0], y - 27, *cut[2:])
                marks = [(a, b + cut[1]) for a, b in marks]
            for m in marks:
                if m == 'check':   # (the two boxes of the last page)
                    y = next(y for y in range(330, 540) if sum(ink(px, x, y) for x in range(284, 304)) > 12)
                    at.append((266, y))
                else:
                    at.append(corner(px, 500, m[1]) if m[0] == 'ink' else m)
        x, y, w, h = cut or (0, 0, px[0], px[1])
        out = SITE / 'static/guide' / lang / (name + '.webp')
        out.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(['magick', png, '-crop', '%dx%d+%d+%d' % (w, h, x, y), '+repage', '-define', 'webp:method=6', '-quality', '82', str(out)], check=True)
    return ' '.join([lang, name, str(w), str(h)] + ['%.1f,%.1f' % ((a - x) * 100 / w, (b - y) * 100 / h) for a, b in at])


def main():
    a = sys.argv[1:]
    if not a or a[0].startswith('-'):
        sys.exit(__doc__)
    login = a[a.index('--login') + 1] if '--login' in a else None
    only = a[a.index('--only') + 1].split(',') if '--only' in a else list(LANGS)
    lst = SITE / 'guide.txt'
    have = {tuple(l.split()[:2]): l for l in (lst.read_text().splitlines() if lst.exists() else []) if l and l[0] != '#'}
    names = a[a.index('--pictures') + 1].split(',') if '--pictures' in a else list(SHOTS)
    jobs = [(l, n) for l in only for n in names]
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get('JOBS', '3'))) as ex:
        for k, line in zip(jobs, ex.map(lambda k: shot(os.path.abspath(a[0]), login, *k), jobs)):
            have[k] = line
    lst.write_text('# made by server/tools/guide.py: lang picture width height, places of the numbers in percent\n' +
                   ''.join(have[k] + '\n' for k in ((l, n) for l in LANGS for n in SHOTS) if k in have))
    print(len(jobs), 'pictures,', sum(f.stat().st_size for f in (SITE / 'static/guide').rglob('*.webp')) // 1024, 'KB in all')


main()

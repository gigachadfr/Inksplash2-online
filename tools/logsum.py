"""Inksplash2 : résumé court d'un journal du jeu (splat2.log), à envoyer à la place du journal complet.

    python logsum.py splat2.log [splat2.more.log ...] [-o splat2.short.log]
    python logsum.py -json splat2.log [...]     (les chiffres de performance seulement, sur une ligne)

Garde : le matériel (GPU, version), la connexion (compte, réseau, TLS, matchmaking), les erreurs et le crash complet
(avec les lignes juste avant), un relevé des performances toutes les ~60 s et la fin du journal. Les lignes répétées ne
sont montrées que quelques fois, avec le nombre total à la fin. Le résultat fait au plus ~64 Ko.
"""
import os
import re
import sys
from collections import Counter, deque

MAX_BYTES = 64 * 1024
MAX_LINE = 260
SAME_SHAPE = 3          # occurrences shown per kind of line
BEFORE = 12             # lines kept before an error or a crash
TAIL = 40

KEEP_TAGS = ('boot', 'account', 'net', 'ssl', 'err', 'crash', 'stack', 'fatal', 'aoc', 'bcat', 'vi', 'oe', 'pl',
             'shadowcopy', 'precompile', 'shader', 'match', 'nex', 'pia', 'nifm', 'friends', 'save')
NOISE_TAGS = ('nvn', 'vram', 'audio', 'vk', 'drs', 'hitch', 'sleep', 'vsync', 'hid', 'smp', 'tex', 'occl', 'wb',
              'vma', 'os', 'imp', 'trace', 'fs', 'ld', 'cmd', 'vkq', 'sys', 'mem', 'cpu')
IMPORTANT = re.compile(r'error|fail|fatal|crash|abort|assert|panic|exception|device lost|lost device|timeout|timed out|'
                       r'out of memory|unknown instruction|refused|unreachable|denied|corrupt|not found', re.I)
HARDWARE = re.compile(r'^\[vk\] (gpu \d|using |driver|GPU checkpoints|layers installed)|^\[vk\] .*(version|api 1\.)|^\[boot\] nnMain')
TAG = re.compile(r'^\[([a-z]+)[\] 0-9]')
ALWAYS = re.compile(r'^\[hid\] (rumble (on|source|target|direct)|VibrationWriter .* rewritten|SDL_RumbleGamepad failed|SDL gamepad |Pro Controller|stick-to-gyro)')


def shape(line):
    s = re.sub(r'0x[0-9a-fA-F]+|[0-9a-fA-F]{6,}', 'H', line)
    s = re.sub(r'\d+(\.\d+)?', 'N', s)
    return s[:90]


def tag(line):
    m = TAG.match(line)
    return m.group(1) if m else ''


def summarize(paths):
    out, shapes, shown = [], Counter(), Counter()
    before = deque(maxlen=BEFORE)
    tail = deque(maxlen=TAIL)
    crash_left = 0
    last_perf_t = -1e9
    total = size = 0
    first_t = last_t = None
    status = 'fin normale du journal'
    user = gpu = None

    def emit(n, line):
        out.append(f'{n:6d}  {line[:MAX_LINE]}')

    for path in paths:
        size += os.path.getsize(path)
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                total += 1
                n = total
                line = line.rstrip('\r\n')
                if not line:
                    continue
                t = tag(line)
                sh = shape(line)
                shapes[sh] += 1
                tail.append((n, line))
                if gpu is None and line.startswith('[vk] using '):
                    gpu = line[len('[vk] using '):]
                if user is None and 'online account ready:' in line:
                    user = line.split('online account ready:', 1)[1].strip()
                if line == 'window closed':
                    status = 'fenêtre fermée par le joueur'
                m = re.match(r'^\[vk\] t=([\d.]+) frame (\d+) ([\d.]+) fps', line)
                if m:
                    last_t = float(m.group(1))
                    if first_t is None:
                        first_t = last_t
                    if last_t - last_perf_t >= 60:
                        last_perf_t = last_t
                        lv = re.search(r'level (\S+)', line)
                        out.append(f'{n:6d}  [perf] t={m.group(1)} s, frame {m.group(2)}, {m.group(3)} fps'
                                   + (f', niveau {lv.group(1)}' if lv else ''))
                    continue
                if crash_left > 0:      # the crash report, whole
                    emit(n, line)
                    crash_left -= 1
                    continue
                if t == 'crash' and 'code' in line:
                    status = 'CRASH'
                    out.append('        ---- (lignes juste avant le crash)')
                    for bn, bl in before:
                        emit(bn, bl)
                    out.append('        ----')
                    emit(n, line)
                    crash_left = 60
                    continue
                if t == 'err' and 'error code' in line:
                    status = 'erreur ' + line.split('error code', 1)[1].split('(')[0].strip()
                    out.append('        ---- (lignes juste avant l\'erreur)')
                    for bn, bl in before:
                        if tag(bl) not in ('vram', 'audio', 'vk', 'hitch', 'sleep', 'vsync', 'hid', 'drs'):
                            emit(bn, bl)
                    out.append('        ----')
                    emit(n, line)
                    shown[sh] += 1
                    continue
                keep = HARDWARE.search(line) or ALWAYS.search(line) or t in KEEP_TAGS or (t not in NOISE_TAGS and not t) \
                    or (t not in ('imp', 'trace', 'ld', 'sleep', 'vsync', 'vram', 'hid', 'audio') and IMPORTANT.search(line))
                if keep and shown[sh] < SAME_SHAPE:
                    shown[sh] += 1
                    emit(n, line)
                if t not in ('vram', 'audio', 'hitch', 'sleep', 'vsync', 'hid', 'drs', 'vk') and \
                        not line.startswith('[nvn] present') and not line.startswith('[nvn] command shadows'):
                    before.append((n, line))

    head = [
        '== Inksplash2 : résumé du journal (tools/logsum.py)',
        f'   fichier(s) : {", ".join(os.path.basename(p) for p in paths)} ({size / 1048576:.1f} Mo, {total} lignes)',
        f'   GPU : {gpu or "?"}    compte : {user or "?"}',
        f'   durée : {f"{last_t:.0f} s" if last_t is not None else "?"}    fin : {status}',
        '',
    ]
    foot = ['', f'== fin du journal ({TAIL} dernières lignes)']
    foot += [f'{n:6d}  {l[:MAX_LINE]}' for n, l in tail]
    foot += ['', '== lignes les plus répétées (nombre, forme)']
    foot += [f'{c:8d}  {s}' for s, c in shapes.most_common(25)]

    # cap: keep the head of the body (boot, connection) and its end (what led to the end), drop the middle
    def size_of(lines):
        return sum(len(x.encode('utf-8')) + 1 for x in lines)
    budget = MAX_BYTES - size_of(head) - size_of(foot)
    if size_of(out) > budget:
        keep_head, keep_tail, used = [], [], 0
        for x in out:
            if used + len(x) + 1 > budget * 0.4:
                break
            keep_head.append(x); used += len(x) + 1
        for x in reversed(out[len(keep_head):]):
            if used + len(x) + 1 > budget - 80:
                break
            keep_tail.append(x); used += len(x) + 1
        out = keep_head + [f'        ... ({len(out) - len(keep_head) - len(keep_tail)} lignes coupées) ...'] + keep_tail[::-1]
    return '\n'.join(head + out + foot) + '\n'


def figures(paths):
    """The game's performance in figures, for the players who share them (launcher/telemetry.cpp): no name, no account, no path."""
    fps, peaks, cpu = [], [], []
    d = {'gpu': '', 'driver': '', 'seconds': 0, 'stalls': 0, 'stall_ms': 0, 'programs': 0, 'translate_ms': 0, 'vram_mb': 0, 'crash': False}
    for path in paths:
        with open(path, encoding='utf-8', errors='replace') as f:
            for l in f:
                if l.startswith('[vk] t='):
                    m = re.match(r'\[vk\] t=([\d.]+) frame \d+ ([\d.]+) fps max (\d+)ms', l)
                    if m:
                        d['seconds'] = max(d['seconds'], round(float(m.group(1))))
                        fps.append(float(m.group(2)))
                        peaks.append(int(m.group(3)))
                    m = re.search(r'new programs (\d+) \(translate (\d+) ms', l)
                    if m:
                        d['programs'] += int(m.group(1))
                        d['translate_ms'] += int(m.group(2))
                elif l.startswith('[hitch] '):
                    m = re.match(r'\[hitch\] frame \d+: (\d+)', l)
                    if m and int(m.group(1)) >= 100:
                        d['stalls'] += 1
                        d['stall_ms'] += int(m.group(1))
                elif l.startswith('[cpu] process '):
                    m = re.match(r'\[cpu\] process (\d+)', l)
                    if m:
                        cpu.append(int(m.group(1)))
                elif l.startswith('[vram] heap '):
                    m = re.match(r'\[vram\] heap \d+: usage (\d+) MB', l)
                    if m:
                        d['vram_mb'] = max(d['vram_mb'], int(m.group(1)))
                elif l.startswith('[vk] using ') and not d['gpu']:
                    d['gpu'] = l[11:].strip()[:80]
                elif l.startswith('[vk] driver ') and not d['driver']:
                    d['driver'] = re.sub(r' \(.*', '', l[12:].strip())[:60]
                elif l.startswith('[vk] ') and 'swapchain ' in l and 'screen' not in d:
                    m = re.search(r'swapchain (\d+x\d+)', l)
                    if m:
                        d['screen'] = m.group(1)
                elif l.startswith('[crash] ') and not d['crash']:
                    d['crash'] = True
                    m = re.search(r'signal \d+|0x[0-9a-fA-F]{8}\b', l)
                    if m:
                        d['crash_code'] = m.group(0)
    if fps:
        o = sorted(fps)
        d['fps'] = round(sum(fps) / len(fps), 1)
        d['fps_low'] = o[len(o) // 20]
        d['fps_high'] = o[-1 - len(o) // 20]
        d['frame_ms_max'] = sorted(peaks)[len(peaks) // 2]     # (the usual longest frame of a half minute)
    if cpu:
        d['cpu'] = sorted(cpu)[len(cpu) // 2]
    return d


def main():
    args = sys.argv[1:]
    if args[:1] == ['-json']:
        import json
        print(json.dumps(figures([p for p in args[1:] if os.path.isfile(p)]), separators=(',', ':')))
        return
    dst = None
    if '-o' in args:
        i = args.index('-o')
        dst = args[i + 1]
        del args[i:i + 2]
    paths = [p for p in args if os.path.isfile(p)]
    if not paths:
        sys.exit(__doc__)
    text = summarize(paths)
    if dst:
        with open(dst, 'w', encoding='utf-8') as f:
            f.write(text)
    else:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
        sys.stdout.write(text)


if __name__ == '__main__':
    main()

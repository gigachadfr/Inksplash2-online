"""An install folder that was moved (the launcher's Tools page, or by hand): the build in DIR/work goes on where it was.

ninja knows its outputs by their full path and by a hash of their command line, which holds the install folder's path
too: after a move it would compile the whole game again (15 min to 1 h) at the next update. follow() rewrites ninja's two
files (.ninja_log, .ninja_deps) from the old folder to the new one, after build.ninja was written for the new folder.
An output whose command changed for another reason (new compiler options) is left out, so ninja compiles it again: the
hash of its command with the old paths must be the one ninja recorded. For the pinned ninja (1.13: log version 7,
rapidhash); any other version is left alone, everything is then compiled again.
"""
import json, os, re, struct, subprocess

M64 = (1 << 64) - 1
SECRET = (0x2d358dccaa6c78a5, 0x8bb84b93962eacc9, 0x4b33a62ed433d4a3)


def _mix(a, b):
    r = a * b
    return (r & M64) ^ (r >> 64)


def rapidhash(d):
    """rapidhash (Nicolas De Carlo, 2024) as ninja 1.13 uses it for command lines."""
    n = len(d)
    r8 = lambda p: int.from_bytes(d[p:p + 8], 'little')
    r4 = lambda p: int.from_bytes(d[p:p + 4], 'little')
    seed = 0xbdd89aa982704029
    seed ^= _mix(seed ^ SECRET[0], SECRET[1]) ^ n
    if n <= 16:
        if n >= 4:
            delta = (n & 24) >> (n >> 3)
            a = (r4(0) << 32) | r4(n - 4)
            b = (r4(delta) << 32) | r4(n - 4 - delta)
        else:
            a = (d[0] << 56) | (d[n >> 1] << 32) | d[n - 1] if n else 0
            b = 0
    else:
        p, i = 0, n
        if i > 48:
            s1 = s2 = seed
            while i >= 48:
                seed = _mix(r8(p) ^ SECRET[0], r8(p + 8) ^ seed)
                s1 = _mix(r8(p + 16) ^ SECRET[1], r8(p + 24) ^ s1)
                s2 = _mix(r8(p + 32) ^ SECRET[2], r8(p + 40) ^ s2)
                p += 48; i -= 48
            seed ^= s1 ^ s2
        if i > 16:
            seed = _mix(r8(p) ^ SECRET[2], r8(p + 8) ^ seed ^ SECRET[1])
            if i > 32:
                seed = _mix(r8(p + 16) ^ SECRET[2], r8(p + 24) ^ seed)
        a, b = r8(p + i - 16), r8(p + i - 8)
    r = (a ^ SECRET[1]) * (b ^ seed)
    a, b = r & M64, r >> 64
    return _mix(a ^ SECRET[0] ^ n, b ^ SECRET[1])


def _swap(s, a, b):
    """The folder a -> b in a path or a command line, with either kind of slash (Windows commands have both)."""
    s = s.replace(a + '/', b + '/')
    if '\\' in s:
        s = s.replace(a.replace('/', '\\') + '\\', b.replace('/', '\\') + '\\')
    return s


def _deps(data, old, new):
    """.ninja_deps with the paths of old changed to new (None: not the known format)."""
    head = b'# ninjadeps\n'
    if data[:len(head)] != head or data[len(head):len(head) + 4] != struct.pack('<i', 4):
        return None
    out, p, ids = [data[:len(head) + 4]], len(head) + 4, 0
    while p + 4 <= len(data):
        size = struct.unpack_from('<I', data, p)[0]
        rec = data[p + 4:p + 4 + (size & 0x7fffffff)]
        p += 4 + len(rec)
        if len(rec) != size & 0x7fffffff:
            break   # (cut at the end: ninja drops it too)
        if not size >> 31:   # a path, padded to 4 bytes, then ~id; the other records only hold ids
            path = _swap(rec[:-4].rstrip(b'\0').decode('utf-8', 'surrogateescape'), old, new).encode('utf-8', 'surrogateescape')
            path += b'\0' * (-len(path) % 4)
            rec = path + struct.pack('<I', ~ids & 0xffffffff)
            ids += 1
            size = len(rec)
        out.append(struct.pack('<I', size) + rec)
    return b''.join(out)


def _write(path, data):
    with open(path + '.tmp', 'wb') as f:
        f.write(data)
    os.replace(path + '.tmp', path)


def follow(ninja, bdir, install, env=None):
    """bdir (DIR/work/build) after build.ninja was written for the folder install. Returns None when the build was
    already there, else (old folder, outputs kept, outputs to compile again)."""
    log = os.path.join(bdir, '.ninja_log')
    try:
        lines = open(log, encoding='utf-8', errors='surrogateescape').read().split('\n')
    except OSError:
        return None
    if lines[0] != '# ninja log v7':
        return None
    ent = [l.split('\t') for l in lines[1:]]
    ent = [e for e in ent if len(e) == 5]
    new = os.path.abspath(install).replace('\\', '/').rstrip('/')
    roots = {m.group(1) for m in (re.match(r'(.+)/work/(?:obj|build)/', e[3]) for e in ent) if m}
    roots.discard(new)
    if len(roots) != 1:
        return None   # (0: not moved; several: an unknown case, ninja decides)
    old = roots.pop()
    r = subprocess.run([ninja, '-C', bdir, '-t', 'compdb'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
    text = r.stdout.decode('utf-8', 'replace')
    cmds = {c['output'].replace('\\', '/'): c['command'] for c in json.loads(text[text.index('['):])}
    # a path is quoted only when it has spaces (mkninja_windows.py): the command as it was written in the old folder
    at = re.escape(new).replace('/', r'[/\\]') + r'[/\\]'
    if ' ' in new and ' ' not in old:
        asold = lambda c: re.sub(f'"({at}[^"]*)"', r'\1', c)
    elif ' ' in old and ' ' not in new:   # ($out.d, $out.map, $out.rsp: "OUT".d...)
        asold = lambda c: re.sub(rf'({at}[^\s"]*?)(\.d|\.map|\.rsp)?(?=[\s"]|$)', r'"\1"\2', c)
    else:
        asold = lambda c: c
    keep, lost = {}, 0
    for e in ent:   # (the last line of an output counts)
        out = _swap(e[3], old, new)
        cmd = cmds.get(out)
        was = cmd and _swap(asold(cmd), new, old)
        if cmd is not None and '%016x' % rapidhash(was.encode()) == e[4].rjust(16, '0'):
            keep[out] = '\t'.join(e[:3] + [out, '%x' % rapidhash(cmd.encode())])
        else:
            keep.pop(out, None)
            lost += 1
    deps = os.path.join(bdir, '.ninja_deps')
    data = _deps(open(deps, 'rb').read(), old, new) if os.path.exists(deps) else None
    if data is None:
        return None
    _write(deps, data)
    _write(log, ('\n'.join([lines[0]] + list(keep.values())) + '\n').encode('utf-8', 'surrogateescape'))   # (last: it tells old from new)
    return old, len(keep), lost

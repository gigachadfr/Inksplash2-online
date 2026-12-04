#!/usr/bin/env python3
"""Title screen logo during special Splatfests.

The game has one special-festival title logo (texture LogoSpecial in Layout/Plz_Title_01): since its last update it is
the Halloween one ("Splatoween"), and the game shows it for every special festival type (Christmas included). This
makes, from the player's own game files, one copy of that layout per special type, with LogoSpecial replaced by the normal game logo (Logo_00).
KAB (the Halloween festival) gets no copy: it keeps the game's own Splatoween logo.
The runtime (hle_fs.cpp) reads the running festival's SpecialType in the BCAT Festival.byaml and serves
INKSPLASH_TITLELOGO_DIR/<TYPE>/Plz_Title_01.Nin_NX_NVN.szs when it exists. Nothing from the game is in this
repository: the copies are made on the player's PC, by the launchers (Play.bat, linux/inksplash2.sh).

  title_logo.py build ROMFS_DIR OUT_DIR   (standard library only; skipped when nothing changed)

Both game logos are ASTC 4x4 (16-byte blocks), 456 px wide. Logo_00's blocks are copied into LogoSpecial's grid,
centred vertically, with transparent blocks around them; nothing else in the file moves.
"""
import hashlib, math, os, struct, sys

REL = 'Layout/Plz_Title_01.Nin_NX_NVN.szs'
TYPES = ['SquidOctopus', 'OME', 'KVW', 'HAR', 'SAI', 'SEL']   # (main.bin's SpecialType names, minus Invalid and KAB)
ASTC_CLEAR = bytes([0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]) + bytes(8)   # ASTC void-extent block, RGBA 0


def yaz0_dec(d):
    n = int.from_bytes(d[4:8], 'big'); out = bytearray(); i = 16
    while len(out) < n:
        c = d[i]; i += 1
        for b in range(8):
            if len(out) >= n: break
            if c & (0x80 >> b): out.append(d[i]); i += 1
            else:
                x = d[i] << 8 | d[i + 1]; i += 2; dist = (x & 0xfff) + 1; l = x >> 12
                if l == 0: l = d[i] + 0x12; i += 1
                else: l += 2
                for _ in range(l): out.append(out[-dist])
    return bytes(out)


def yaz0_enc(d, head):   # (literal-only: a bit bigger, read the same way)
    out = bytearray(b'Yaz0' + len(d).to_bytes(4, 'big') + head)
    for i in range(0, len(d), 8):
        chunk = d[i:i + 8]; out.append((0xFF00 >> len(chunk)) & 0xFF); out += chunk
    return bytes(out)


def textures(d, o):   # BNTX at o -> {name: dict(data offset, w, h, block height, mips, fmt, info offset)}
    count = struct.unpack_from('<I', d, o + 0x24)[0]; arr = struct.unpack_from('<Q', d, o + 0x28)[0]
    res = {}
    for i in range(count):
        ti = o + struct.unpack_from('<Q', d, o + arr + 8 * i)[0]
        mips = struct.unpack_from('<H', d, ti + 0x16)[0]; fmt = struct.unpack_from('<I', d, ti + 0x1c)[0]
        w, h = struct.unpack_from('<ii', d, ti + 0x24); lay = struct.unpack_from('<i', d, ti + 0x34)[0]
        no = o + struct.unpack_from('<Q', d, ti + 0x60)[0]; ptrs = o + struct.unpack_from('<Q', d, ti + 0x70)[0]
        nl = struct.unpack_from('<H', d, no)[0]
        res[d[no + 2:no + 2 + nl].decode()] = dict(off=o + struct.unpack_from('<Q', d, ptrs)[0], w=w, h=h,
                                                    bh=1 << (lay & 7), mips=mips, fmt=fmt, info=ti)
    return res


def addr(x, y, bh, gobs_w, bpp=16):   # Tegra block-linear
    xb = x * bpp
    gob = (y // (8 * bh)) * 512 * bh * gobs_w + (xb // 64) * 512 * bh + ((y % (8 * bh)) // 8) * 512
    return gob + ((xb % 64) // 32) * 256 + ((y % 8) // 2) * 64 + ((xb % 32) // 16) * 32 + (y % 2) * 16 + (xb % 16)


def grid(t):
    wb, hb = (t['w'] + 3) // 4, (t['h'] + 3) // 4
    return wb, hb, math.ceil(wb * 16 / 64)


def variant(base, tex):   # -> the decompressed layout with LogoSpecial replaced
    d = bytearray(base)
    src, dst = tex['Logo_00^w'], tex['LogoSpecial^w']
    dwb, dhb, dgw = grid(dst)
    swb, shb, sgw = grid(src)
    top = (dhb - shb) // 2
    for y in range(dhb):
        for x in range(dwb):
            a = dst['off'] + addr(x, y, dst['bh'], dgw)
            if top <= y < top + shb:
                b = src['off'] + addr(x, y - top, src['bh'], sgw); d[a:a + 16] = d[b:b + 16]
            else:
                d[a:a + 16] = ASTC_CLEAR
    return bytes(d)


def build(romfs, out):
    srcp = os.path.join(romfs, REL)
    h = hashlib.sha256(open(os.path.abspath(__file__), 'rb').read())
    st = os.stat(srcp); h.update(b'%d:%d' % (st.st_size, int(st.st_mtime)))
    stamp = os.path.join(out, 'stamp')
    if os.path.exists(stamp) and open(stamp).read() == h.hexdigest() and \
            all(os.path.exists(os.path.join(out, t, os.path.basename(REL))) for t in TYPES):
        return
    raw = open(srcp, 'rb').read()
    base = yaz0_dec(raw)
    tex = textures(base, base.find(b'BNTX'))
    src, dst = tex.get('Logo_00^w'), tex.get('LogoSpecial^w')
    if not src or not dst or src['fmt'] >> 8 != 0x2d or dst['fmt'] >> 8 != 0x2d or src['mips'] != 1 or dst['mips'] != 1 \
            or src['w'] != dst['w'] or src['h'] > dst['h']:
        raise SystemExit('title logo: unexpected Plz_Title_01 (another game version?): not changed')
    data = yaz0_enc(variant(base, tex), raw[8:16])
    for t in TYPES:
        p = os.path.join(out, t, os.path.basename(REL))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p + '.tmp', 'wb').write(data); os.replace(p + '.tmp', p)
    open(stamp, 'w').write(h.hexdigest())
    print('title logos (special Splatfests: normal logo, Splatoween for Halloween) -> %s' % out)


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) == 3 and a[0] == 'build':
        build(a[1], a[2])
    else:
        raise SystemExit(__doc__)

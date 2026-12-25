"""fest.py: build a Splatfest's BCAT folder (fesdata/) from a small description and two team pictures.

    python3 fest.py build FEST.json OUT_DIR --base BASE_FESDATA_DIR

FEST.json: {"id": 4901, "special": "SEL" (optional, see build), "announce": "...Z", "start": "...Z", "end": "...Z", "result": "...Z",
            "teams": [{"name": {"fr": "NEIGE", "en": "SNOW"}, "short": {...}, "color": "#8fd8ff", "art": "snow.png"}, {...}],
            "news": {"Announce": [["Left", "Happy", {"fr": "...", "en": "..."}], ...], "Start": [...], "ResultA": [...], "ResultB": [...]}}
or, one script per language (the web editor's format; a language without one, or without one news: English, else
French): "script": {"fr": {"Announce": [["Left", "Happy", "..."], ...], ...}, "de": {...}}; team "name" / "short":
{"fr": ..., "en": ..., "de": ...}. Languages: fr en de es it nl ru ja (the game's EU and US versions share them).
news: Left = Pearl, Right = Marina; emotions seen in the game's own files: Happy, Talk. In FEST.json, ResultA is the
dialogue for the SECOND team's victory and ResultB for the first one's. The game's own names are the other way round (main
0x115f738: winner 0 = ResultA; seen in the results show, 2026-12-25): they are exchanged when Festival.byaml is written.
art: one picture per team (PNG; transparent, or on a plain light background that is cut out). The tool styles both the
same way (flat colours, sticker outline) and makes the five textures from fixed templates: the vote panel (910x540), the
two team icons (128x128), the two Splatfest tee prints (480x480, our own tee template). BASE_FESDATA_DIR: an existing
fesdata folder whose Festival.byaml / *.bfres give the file layout (formats, sizes, mip counts, other settings); only
their texture data, the festival id in the texture names, the dates, teams and announcement texts are replaced.
"""
import json, math, os, re, shutil, struct, sys
from datetime import datetime, timezone
from PIL import Image, ImageDraw, ImageFilter, ImageChops

# ---------------------------------------------------------------- BYAML (typed: values keep their node type)
class T:   # a typed scalar
    __slots__ = ('t', 'v')
    def __init__(self, t, v): self.t, self.v = t, v
    def __repr__(self): return 'T(%#x, %r)' % (self.t, self.v)

def u24(b, o): return b[o] | b[o + 1] << 8 | b[o + 2] << 16

def byml_load(b):
    assert b[:2] == b'YB'
    ver, keyo, stro, rooto = struct.unpack_from('<HIII', b, 2)
    def strtab(o):
        if not o: return []
        n = u24(b, o + 1)
        offs = struct.unpack_from('<%dI' % (n + 1), b, o + 4)
        return [b[o + offs[i]:o + offs[i + 1]].split(b'\0')[0].decode() for i in range(n)]
    keys, strs = strtab(keyo), strtab(stro)
    def val(t, v):
        if t == 0xA0: return strs[v]
        if t in (0xC0, 0xC1): return node(v)
        if t in (0xD4, 0xD5, 0xD6): return T(t, struct.unpack_from('<q' if t == 0xD4 else '<Q' if t == 0xD5 else '<d', b, v)[0])
        if t == 0xD2: return T(t, struct.unpack('<f', struct.pack('<I', v))[0])
        if t == 0xD1: return T(t, struct.unpack('<i', struct.pack('<I', v))[0])
        return T(t, v)   # D0 bool, D3 uint, FF null
    def node(o):
        t, n = b[o], u24(b, o + 1)
        if t == 0xC0:
            types = b[o + 4:o + 4 + n]; vo = o + 4 + ((n + 3) & ~3)
            return [val(types[i], struct.unpack_from('<I', b, vo + 4 * i)[0]) for i in range(n)]
        d = {}
        for i in range(n):
            e = o + 4 + 8 * i
            d[keys[u24(b, e)]] = val(b[e + 3], struct.unpack_from('<I', b, e + 4)[0])
        return d
    return ver, node(rooto)

def byml_dump(root, ver=2):
    keys, strs = set(), set()
    def scan(x):
        if isinstance(x, dict):
            for k, v in x.items(): keys.add(k); scan(v)
        elif isinstance(x, list):
            for v in x: scan(v)
        elif isinstance(x, str): strs.add(x)
    scan(root)
    keys, strs = sorted(keys, key=lambda s: s.encode()), sorted(strs, key=lambda s: s.encode())
    kidx, sidx = {k: i for i, k in enumerate(keys)}, {s: i for i, s in enumerate(strs)}
    def strtab(lst):
        if not lst: return b''
        enc = [s.encode() + b'\0' for s in lst]
        offs, o = [], 4 + 4 * (len(lst) + 1)
        for e in enc: offs.append(o); o += len(e)
        offs.append(o)
        out = bytes([0xC2]) + len(lst).to_bytes(3, 'little') + struct.pack('<%dI' % len(offs), *offs) + b''.join(enc)
        return out + b'\0' * (-len(out) % 4)
    kt, st = strtab(keys), strtab(strs)
    out = bytearray(16)
    keyo = len(out); out += kt
    stro = len(out) if st else 0; out += st
    big = []   # (64-bit values are stored after the nodes)
    def typeval(x):
        if isinstance(x, dict): return 0xC1, None
        if isinstance(x, list): return 0xC0, None
        if isinstance(x, str): return 0xA0, sidx[x]
        if isinstance(x, bool): return 0xD0, int(x)
        if isinstance(x, T):
            if x.t in (0xD4, 0xD5, 0xD6): return x.t, x
            if x.t == 0xD2: return 0xD2, struct.unpack('<I', struct.pack('<f', x.v))[0]
            if x.t == 0xD1: return 0xD1, x.v & 0xFFFFFFFF
            return x.t, x.v & 0xFFFFFFFF
        if isinstance(x, float): return 0xD2, struct.unpack('<I', struct.pack('<f', x))[0]
        if isinstance(x, int): return 0xD1, x & 0xFFFFFFFF
        if x is None: return 0xFF, 0
        raise TypeError(type(x))
    def write(x):   # -> offset of the container node
        o = len(out)
        if isinstance(x, dict):
            items = sorted(x.items(), key=lambda kv: kv[0].encode())
            out.extend(bytes([0xC1]) + len(items).to_bytes(3, 'little') + b'\0' * 8 * len(items))
            for i, (k, v) in enumerate(items):
                t, val = typeval(v)
                e = o + 4 + 8 * i
                out[e:e + 3] = kidx[k].to_bytes(3, 'little'); out[e + 3] = t
                fix.append((e + 4, v, t, val))
        else:
            n = len(x)
            out.extend(bytes([0xC0]) + n.to_bytes(3, 'little'))
            types = [typeval(v) for v in x]
            out.extend(bytes(t for t, _ in types) + b'\0' * (-n % 4))
            vo = len(out); out.extend(b'\0' * 4 * n)
            for i, (v, (t, val)) in enumerate(zip(x, types)): fix.append((vo + 4 * i, v, t, val))
        return o
    fix = []
    rooto = write(root)
    while fix:
        batch, fix[:] = fix[:], []
        for pos, v, t, val in batch:
            if t in (0xC0, 0xC1): struct.pack_into('<I', out, pos, write(v))
            elif t in (0xD4, 0xD5, 0xD6):
                o = len(out); out.extend(struct.pack('<q' if t == 0xD4 else '<Q' if t == 0xD5 else '<d', val.v))
                struct.pack_into('<I', out, pos, o)
            else: struct.pack_into('<I', out, pos, val)
        while len(out) % 4: out.append(0)
    out[0:2] = b'YB'; struct.pack_into('<HIII', out, 2, ver, keyo, stro, rooto)
    return bytes(out)

# ---------------------------------------------------------------- BNTX textures (in a BFRES)
def bntx_textures(d):
    o = d.find(b'BNTX'); b = memoryview(d)[o:]
    count = struct.unpack_from('<I', b, 0x24)[0]; arr = struct.unpack_from('<Q', b, 0x28)[0]
    for i in range(count):
        ti = struct.unpack_from('<Q', b, arr + 8 * i)[0]
        mips = struct.unpack_from('<H', b, ti + 0x16)[0]; fmt = struct.unpack_from('<I', b, ti + 0x1c)[0]
        w, h = struct.unpack_from('<ii', b, ti + 0x24); lay = struct.unpack_from('<i', b, ti + 0x34)[0]
        no = struct.unpack_from('<Q', b, ti + 0x60)[0]; ptrs = struct.unpack_from('<Q', b, ti + 0x70)[0]
        nl = struct.unpack_from('<H', b, no)[0]
        yield dict(name=bytes(b[no + 2:no + 2 + nl]).decode(), fmt=fmt, w=w, h=h, mips=mips, bh_log=lay & 7,
                   mipoff=[o + struct.unpack_from('<Q', b, ptrs + 8 * m)[0] for m in range(mips)])

def pow2_up(n):
    p = 1
    while p < n: p <<= 1
    return p

def mip_layout(tex):   # per mip: (w, h, blocks w, blocks h, block height log2, swizzled size)
    out, bh_log = [], tex['bh_log']
    for m in range(tex['mips']):
        w, h = max(1, tex['w'] >> m), max(1, tex['h'] >> m)
        wb, hb = (w + 3) // 4, (h + 3) // 4
        while bh_log > 0 and pow2_up(hb) < (1 << bh_log) * 8: bh_log -= 1   # (smaller mips: smaller GOB blocks)
        bpp = 8 if tex['fmt'] >> 8 in (0x1a, 0x1d) else 16
        bh = 1 << bh_log
        gobs_w = math.ceil(wb * bpp / 64)
        size = gobs_w * 512 * bh * math.ceil(hb / (8 * bh))
        out.append((w, h, wb, hb, bh, size, bpp))
    return out

def swizzle_addr(x, y, bpp, bh, gobs_w):
    xb = x * bpp
    gob = (y // (8 * bh)) * 512 * bh * gobs_w + (xb // 64) * 512 * bh + ((y % (8 * bh)) // 8) * 512
    return gob + ((xb % 64) // 32) * 256 + ((y % 8) // 2) * 64 + ((xb % 32) // 16) * 32 + (y % 2) * 16 + (xb % 16)

def swizzle(blocks, wb, hb, bpp, bh, size):
    out = bytearray(size)
    gobs_w = math.ceil(wb * bpp / 64)
    for y in range(hb):
        for x in range(wb):
            a = swizzle_addr(x, y, bpp, bh, gobs_w)
            out[a:a + bpp] = blocks[(y * wb + x) * bpp:(y * wb + x + 1) * bpp]
    return out

def deswizzle(data, base, wb, hb, bpp, bh):
    out = bytearray(wb * hb * bpp)
    gobs_w = math.ceil(wb * bpp / 64)
    for y in range(hb):
        for x in range(wb):
            a = base + swizzle_addr(x, y, bpp, bh, gobs_w)
            out[(y * wb + x) * bpp:(y * wb + x + 1) * bpp] = data[a:a + bpp]
    return out

# ---- BC1 / BC3 (range fit on the colour axis: plenty for flat sticker art)
def to565(c): return (c[0] * 31 + 127) // 255 << 11 | (c[1] * 63 + 127) // 255 << 5 | (c[2] * 31 + 127) // 255
def from565(v): return ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31)

def bc1_encode_block(px, punch=False):   # px: 16 (r,g,b,a)
    opaque = [p for p in px if p[3] >= 128] if punch else px
    if not opaque:
        return struct.pack('<HHI', 0, 0xFFFF, 0xFFFFFFFF)   # (c0 <= c1: index 3 = transparent)
    mean = [sum(p[i] for p in opaque) / len(opaque) for i in range(3)]
    axis = [max(p[i] for p in opaque) - min(p[i] for p in opaque) for i in range(3)]
    k = axis.index(max(axis))
    lo = min(opaque, key=lambda p: (p[k], p[0] + p[1] + p[2])); hi = max(opaque, key=lambda p: (p[k], p[0] + p[1] + p[2]))
    c0, c1 = to565(hi), to565(lo)
    has_t = punch and len(opaque) < 16
    if has_t:
        if c0 > c1: c0, c1 = c1, c0
        a, b = from565(c0), from565(c1)
        pal = [a, b, tuple((a[i] + b[i]) // 2 for i in range(3))]
    else:
        if c0 < c1: c0, c1 = c1, c0
        if c0 == c1:
            return struct.pack('<HHI', c0, c1, 0)
        a, b = from565(c0), from565(c1)
        pal = [a, b, tuple((2 * a[i] + b[i]) // 3 for i in range(3)), tuple((a[i] + 2 * b[i]) // 3 for i in range(3))]
    idx = 0
    for j, p in enumerate(px):
        if has_t and p[3] < 128: i = 3
        else: i = min(range(len(pal)), key=lambda q: sum((pal[q][c] - p[c]) ** 2 for c in range(3)))
        idx |= i << (2 * j)
    return struct.pack('<HHI', c0, c1, idx)

def bc3_encode_block(px):
    al = [p[3] for p in px]
    a0, a1 = max(al), min(al)
    if a0 == a1: ab = bytes([a0, a1]) + b'\0' * 6
    else:
        pal = [a0, a1] + [((6 - i) * a0 + (i + 1) * a1) // 7 for i in range(6)]
        idx = 0
        for j, a in enumerate(al): idx |= min(range(8), key=lambda q: abs(pal[q] - a)) << (3 * j)
        ab = bytes([a0, a1]) + idx.to_bytes(6, 'little')
    return ab + bc1_encode_block([(p[0], p[1], p[2], 255) for p in px])

def encode_mip(img, wb, hb, bpp):
    img = img.convert('RGBA'); w, h = img.size; px = img.load()
    out = bytearray()
    for by in range(hb):
        for bx in range(wb):
            blk = [px[min(bx * 4 + j % 4, w - 1), min(by * 4 + j // 4, h - 1)] for j in range(16)]
            out += bc3_encode_block(blk) if bpp == 16 else bc1_encode_block(blk)
    return out

def srgb_resize(img, size):   # (mips are averaged in linear light, like the GPU's sRGB filtering)
    lin = img.convert('RGBA').point(lambda v: v)   # (kept simple: plain resize; flat art barely shows a difference)
    return lin.resize(size, Image.LANCZOS)

def replace_textures(path_in, path_out, images, old_id, new_id):
    d = bytearray(open(path_in, 'rb').read())
    for tex in bntx_textures(bytes(d)):
        name = tex['name']
        key = name.replace(str(old_id), '{id}')
        if key not in images: raise SystemExit('%s: no picture for texture %s' % (path_in, name))
        lay = mip_layout(tex)
        for m, (w, h, wb, hb, bh, size, bpp) in enumerate(lay):
            room = (tex['mipoff'][m + 1] if m + 1 < len(lay) else len(d)) - tex['mipoff'][m]
            if size > room: raise SystemExit('%s mip %d: %d bytes, room for %d' % (name, m, size, room))
            mip = srgb_resize(images[key], (w, h))
            d[tex['mipoff'][m]:tex['mipoff'][m] + size] = swizzle(encode_mip(mip, wb, hb, bpp), wb, hb, bpp, bh, size)
    old, new = str(old_id).encode(), str(new_id).encode()
    assert len(old) == len(new), 'the festival id keeps its number of digits'
    d = bytes(d).replace(b'_' + old, b'_' + new)   # (texture names: Panel_4064, Icon_4064_TeamA, M_body_4064_TeamA_Alb)
    d = d.replace(b'Texture' + old, b'Texture' + new)   # (the archive's own name: PanelTexture4064)
    open(path_out, 'wb').write(d)

def decode_texture(path, which=0, mip=0):   # (checks) -> PIL image of one texture's mip
    d = open(path, 'rb').read()
    tex = list(bntx_textures(d))[which]
    w, h, wb, hb, bh, size, bpp = mip_layout(tex)[mip]
    lin = deswizzle(d, tex['mipoff'][mip], wb, hb, bpp, bh)
    img = Image.new('RGBA', (w, h)); px = img.load()
    for by in range(hb):
        for bx in range(wb):
            blk = lin[(by * wb + bx) * bpp:(by * wb + bx + 1) * bpp]
            cb = blk[8:] if bpp == 16 else blk
            c0, c1, idx = struct.unpack('<HHI', cb[:8]); a, b = from565(c0), from565(c1)
            if c0 > c1 or bpp == 16: pal = [a + (255,), b + (255,), tuple((2*a[i]+b[i])//3 for i in range(3)) + (255,), tuple((a[i]+2*b[i])//3 for i in range(3)) + (255,)]
            else: pal = [a + (255,), b + (255,), tuple((a[i]+b[i])//2 for i in range(3)) + (255,), (0, 0, 0, 0)]
            if bpp == 16:
                a0, a1 = blk[0], blk[1]; ai = int.from_bytes(blk[2:8], 'little')
                ap = [a0, a1] + ([((6-i)*a0+(i+1)*a1)//7 for i in range(6)] if a0 > a1 else [((4-i)*a0+(i+1)*a1)//5 for i in range(4)] + [0, 255])
            for j in range(16):
                x, y = bx * 4 + j % 4, by * 4 + j // 4
                if x < w and y < h:
                    c = pal[idx >> (2 * j) & 3]
                    px[x, y] = c[:3] + ((ap[ai >> (3 * j) & 7],) if bpp == 16 else (c[3],))
    return img

# ---------------------------------------------------------------- pictures from the two team arts
def hex_rgb(s): s = s.lstrip('#'); return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))

def cut_out(img):   # a picture on a plain light background -> transparent background (flood from the borders)
    img = img.convert('RGBA')
    if img.getextrema()[3][0] < 250: return img   # (already has transparency)
    w, h = img.size
    bg = img.getpixel((0, 0))[:3]
    mask = Image.new('L', (w, h), 0)
    seen = bytearray(w * h); px = img.load(); stack = [(x, 0) for x in range(w)] + [(x, h - 1) for x in range(w)] + [(0, y) for y in range(h)] + [(w - 1, y) for y in range(h)]
    m = mask.load()
    while stack:
        x, y = stack.pop()
        if x < 0 or y < 0 or x >= w or y >= h or seen[y * w + x]: continue
        seen[y * w + x] = 1
        p = px[x, y]
        if sum(abs(p[i] - bg[i]) for i in range(3)) > 60: continue
        m[x, y] = 255
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    alpha = ImageChops.invert(mask.filter(ImageFilter.MaxFilter(3)))
    img.putalpha(ImageChops.multiply(alpha, img.getchannel('A')))
    return img

def sticker(art, size, outline=0.045, ink=(28, 22, 40)):
    """the house style: flat colours, a thick white border then a thin dark one, centred on a transparent square"""
    art = cut_out(art)
    bbox = art.getbbox() or (0, 0) + art.size
    art = art.crop(bbox)
    inner = int(size * (1 - 4 * outline))
    s = inner / max(art.size)
    art = art.resize((max(1, int(art.width * s)), max(1, int(art.height * s))), Image.LANCZOS)
    rgb = art.convert('RGB').quantize(colors=12, method=Image.Quantize.MEDIANCUT).convert('RGB')
    art = Image.merge('RGBA', (*rgb.split(), art.getchannel('A').point(lambda a: 255 if a >= 128 else 0)))
    canvas = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    ox, oy = (size - art.width) // 2, (size - art.height) // 2
    a = Image.new('L', (size, size), 0); a.paste(art.getchannel('A'), (ox, oy))
    r1 = max(1, int(size * outline)); r2 = max(1, int(size * outline * 0.45))
    white = a.filter(ImageFilter.MaxFilter(2 * r1 + 1))
    dark = white.filter(ImageFilter.MaxFilter(2 * r2 + 1))
    canvas.paste(ink + (255,), (0, 0), dark)
    canvas.paste((255, 255, 255, 255), (0, 0), white)
    canvas.alpha_composite(art, (ox, oy))
    return canvas

def splats(draw, rnd, w, h, colour, n):
    for _ in range(n):
        x, y, r = rnd.uniform(0, w), rnd.uniform(0, h), rnd.uniform(8, 34)
        draw.ellipse((x - r, y - r, x + r, y + r), fill=colour)
        for _ in range(4):
            a, d = rnd.uniform(0, 6.28), r + rnd.uniform(6, 22); rr = rnd.uniform(3, 8)
            draw.ellipse((x + math.cos(a) * d - rr, y + math.sin(a) * d - rr, x + math.cos(a) * d + rr, y + math.sin(a) * d + rr), fill=colour)

def shade(c, f): return tuple(max(0, min(255, int(v * f))) for v in c)

def make_panel(arts, colours, size=(910, 540)):
    import random
    w, h = size; img = Image.new('RGB', size, colours[0]); d = ImageDraw.Draw(img)
    d.rectangle((w // 2, 0, w, h), fill=colours[1])
    rnd = random.Random(7)
    splats(d, rnd, w // 2, h, shade(colours[0], 0.85), 10)
    rnd2 = random.Random(11); layer = Image.new('RGBA', (w - w // 2, h), (0, 0, 0, 0))
    splats(ImageDraw.Draw(layer), rnd2, w - w // 2, h, shade(colours[1], 0.85) + (255,), 10); img.paste(layer, (w // 2, 0), layer)
    d.polygon([(w // 2 - 14, 0), (w // 2 + 6, 0), (w // 2 + 14, h), (w // 2 - 6, h)], fill=(250, 250, 250))
    for i, art in enumerate(arts):
        st = sticker(art, 380)
        img.paste(st, (i * w // 2 + (w // 2 - 380) // 2, (h - 380) // 2), st)
    return img

def make_tee(art, colour, tint=0.45, size=480):
    """our own tee template: fabric in a light shade of the team colour (the game draws the tee's albedo as it is, it
    does not tint it), with a fine grain; the team print on the back and the chest, in the places and sizes of the
    game's own tee prints (480 px layout: back centred (110,132) ~104 px, chest centred (305,118) ~92 px; the UV
    islands around them are small, a bigger print spills onto the sleeves and the lower front)"""
    import random
    fabric = tuple(int(240 + (c - 240) * tint) for c in colour)
    img = Image.new('RGB', (size, size), fabric); px = img.load(); rnd = random.Random(3)
    for y in range(size):
        for x in range(size):
            if (x * 7 + y * 13) % 5 == 0:
                v = rnd.randint(-6, 6); p = px[x, y]; px[x, y] = tuple(max(0, min(255, c + v)) for c in p)
    k = size / 480
    for cx, cy, s in ((110, 132, 104), (305, 118, 92)):   # back, chest
        st = sticker(art, int(s * k))
        img.paste(st, (int(cx * k - st.width / 2), int(cy * k - st.height / 2)), st)
    return img

# ---------------------------------------------------------------- Festival.byaml
LANGS = ['EUde', 'EUen', 'EUes', 'EUfr', 'EUit', 'EUnl', 'EUru', 'JPja', 'USen', 'USes', 'USfr']
CODE = {l: l[2:] for l in LANGS}   # (the game's language -> ours: de en es fr it nl ru ja; EU and US share one text)
KINDS = ('Announce', 'Start', 'ResultA', 'ResultB')
NEWS_TYPE = {'ResultA': 'ResultB', 'ResultB': 'ResultA'}   # FEST.json's name -> the game's (see the top)

def pick(text, lang):   # {code: text} -> the text for a game language (else English, else French)
    return text.get(CODE[lang]) or text.get('en') or text.get('fr')

WRAP = 40   # (columns per line in the news box: wider lines are cut off on both sides and overlap the next line)

def cols(t):   # display width: full-width characters (Japanese) take two columns
    import unicodedata
    return sum(2 if unicodedata.east_asian_width(c) in 'WF' else 1 for c in t)

def wrap(text, width):
    """lines of at most `width` columns: at spaces, and anywhere between full-width characters (never before
    Japanese closing punctuation)"""
    words = re.findall(r'[^\s\u3000-\u9fff\uff00-\uffef]+[\u3001\u3002\u300d\uff01\uff1f]*|[\u3000-\u9fff\uff00-\uffef][\u3001\u3002\u300d\uff01\uff1f\u30fc]*', text)
    lines, cur = [], ''
    for w in words:
        sep = ' ' if cur and not (cols(w[0]) == 2 or cols(cur[-1]) == 2) else ''
        if cur and cols(cur + sep + w) > width:
            lines.append(cur); cur = w
        else:
            cur += sep + w
    if cur: lines.append(cur)
    return lines

def bubbles(text, width=WRAP):
    """one line of dialogue -> the texts of its bubbles: at most 2 lines of `width` columns each (joined by "\\n");
    a longer line is split into more bubbles, at a sentence end when there is one"""
    if cols(text) <= width: return [text]
    lines = wrap(text, width)
    if len(lines) <= 2: return ['\n'.join(lines)]
    for ends in r'(?<=[.!?…:]) |(?<=[。！？])', r'(?<=[,;]) |(?<=、)':   # (the last sentence end, else comma, whose first part fits one bubble)
        best = None
        for m in re.finditer(ends, text):
            if m.start() == 0 or m.end() >= len(text): continue
            if len(wrap(text[:m.start()], width)) <= 2 and cols(text[m.end():]) >= 12: best = m
        if best: return bubbles(text[:best.start()].rstrip(), width) + bubbles(text[best.end():].lstrip(), width)
    return ['\n'.join(lines[i:i + 2]) for i in range(0, len(lines), 2)]

def script(spec, kind, lang):
    """the replies of one news for a game language: [(speaker, emotion, text)]. spec "script": {code: {kind: [[speaker,
    emotion, text]]}} (one script per language, any length; a missing one: English, else French); or the older
    "news": {kind: [[speaker, emotion, {code: text}]]}"""
    if 'script' in spec:
        sc = spec['script']
        for code in (CODE[lang], 'en', 'fr'):
            if sc.get(code, {}).get(kind): return [tuple(x) for x in sc[code][kind]]
        return []
    return [(sp, emo, pick(text, lang)) for sp, emo, text in spec['news'][kind]]

def news_lines(lines):
    flat = [(sp, emo if k == 0 else 'Talk', t) for sp, emo, text in lines for k, t in enumerate(bubbles(text))]
    out, n = [], len(flat)
    for i, (speaker, emotion, text) in enumerate(flat):
        cam = 'Invalid' if i == 0 else 'Normal' if i == n - 1 and n > 1 else speaker
        out.append({'CameraType': cam, 'Command': 'Speak', 'Emotion': emotion, 'Speaker': speaker, 'Text': text, 'WaitButton': 'True'})
    return out

def fes_time(s):
    t = datetime.fromisoformat(s.replace('Z', '+00:00')).astimezone(timezone.utc)
    return t.strftime('%Y-%m-%dT%H:%M:%S+00:00')

def build(spec_path, out_dir, base_dir):
    spec = json.load(open(spec_path)); here = os.path.dirname(os.path.abspath(spec_path))
    ver, root = byml_load(open(os.path.join(base_dir, 'Festival.byaml'), 'rb').read())
    old_id = root['FestivalId'].v if isinstance(root['FestivalId'], T) else root['FestivalId']
    root['FestivalId'] = T(root['FestivalId'].t, spec['id']) if isinstance(root['FestivalId'], T) else spec['id']
    root['Time'] = {k: fes_time(spec[k.lower()]) for k in ('Announce', 'Start', 'End', 'Result')}
    # SpecialType: the game's special festival kinds (main: "Invalid, SquidOctopus, KAB, OME, KVW, HAR, SAI, SEL").
    # Seen in game (running festival; with SAI and KAB the title screen shows the game's one special logo, "Splatoween"):
    #   OME = Christmas Square (tree, garlands, snow: Obj_PlazaFesdeco_*OME, VR_SkyOME)
    #   KAB = Halloween Square (full moon, green slime garlands)
    #   HAR = party Square (big patterned discs, party hats)
    #   SAI = Final Fest Square (barbed wire, Order / Chaos flags: Obj_PlazaFesdeco_bigflag_*SAI)
    #   SquidOctopus, KVW, SEL: the normal festival Square.
    # The base file's value is kept unless the spec sets one.
    if 'special' in spec: root['SpecialType'] = spec['special']
    for i, team in enumerate(spec['teams']):
        rgb = hex_rgb(team['color'])
        root['Teams'][i]['Name'] = {l: pick(team['name'], l) for l in LANGS}
        root['Teams'][i]['ShortName'] = {l: pick(team.get('short', team['name']), l) for l in LANGS}
        root['Teams'][i]['Color'] = [T(0xD2, c / 255) for c in rgb] + [T(0xD2, 1.0)]
    news = []
    for kind in KINDS:
        entry = {'NewsType': NEWS_TYPE.get(kind, kind)}
        for l in LANGS: entry[l] = news_lines(script(spec, kind, l))
        news.append(entry)
    root['News'] = news
    os.makedirs(os.path.join(out_dir, 'preview'), exist_ok=True)
    open(os.path.join(out_dir, 'Festival.byaml'), 'wb').write(byml_dump(root, ver))
    # (the bubbles as the game will show them, for the web editor: preview/news.json)
    prev = {kind: {CODE[l]: [[x['Speaker'], x['Text']] for x in news_lines(script(spec, kind, l))] for l in LANGS if not l.startswith('US')}
            for kind in KINDS}
    json.dump(prev, open(os.path.join(out_dir, 'preview', 'news.json'), 'w'), ensure_ascii=False)
    arts = [Image.open(os.path.join(here, t['art'])) for t in spec['teams']]
    colours = [hex_rgb(t['color']) for t in spec['teams']]
    images = {'Panel_{id}': make_panel(arts, colours),
              'Icon_{id}_TeamA': sticker(arts[0], 128), 'Icon_{id}_TeamB': sticker(arts[1], 128),
              'M_body_{id}_TeamA_Alb': make_tee(arts[0], colours[0], spec.get('tee_tint', 0.45)),
              'M_body_{id}_TeamB_Alb': make_tee(arts[1], colours[1], spec.get('tee_tint', 0.45))}
    for k, im in images.items(): im.save(os.path.join(out_dir, 'preview', k.format(id=spec['id']) + '.png'))
    for f in ('PanelTexture.bfres', 'IconTexture.bfres', 'HapTexture.bfres'):
        replace_textures(os.path.join(base_dir, f), os.path.join(out_dir, f), images, old_id, spec['id'])
    for f in os.listdir(base_dir):   # (the special stage files and anything else: as they are)
        if f.endswith('.szs'): shutil.copy2(os.path.join(base_dir, f), os.path.join(out_dir, f))
    print('festival %d -> %s' % (spec['id'], out_dir))

if __name__ == '__main__':
    if len(sys.argv) >= 4 and sys.argv[1] == 'build':
        base = sys.argv[sys.argv.index('--base') + 1] if '--base' in sys.argv else None
        if not base: raise SystemExit('--base BASE_FESDATA_DIR')
        build(sys.argv[2], sys.argv[3], base)
    else:
        print(__doc__)

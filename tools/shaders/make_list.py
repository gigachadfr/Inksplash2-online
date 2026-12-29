#!/usr/bin/env python3
"""The list of the shaders the game uses, for "prepare the shaders" (runtime/nvn/vulkan/exec.c, sl_*; runtime/prep_scan.cpp).

usage: python3 make_list.py CACHE_DIR [CACHE_DIR ...] -o shaders.list.xz [--without HASH,HASH...]

--without: shaders that are not in the game's files (INKSPLASH_PREP_MISSING=1 inksplash2 --prepare-shaders names them): the programs that
use them are left out, or every preparation would look through all the files for them again.

CACHE_DIR: the cache/ folder of an install that has played (precompile.bin + code.pack and / or code/). Several are merged, the first one's order first
(= the order the game asked for them, so what everybody sees early is prepared early).

The list holds no shader code: per shader a hash and a size, which let the program find the code in the player's own game
files; per program the numbers the translator needs; per pipeline its fixed state (formats, blending, vertex layout).

File (little endian): u32 magic 'ISHL', version, shaders, programs, pipelines, compute programs, sizeof(PcProg2), sizeof(PcPipe),
sizeof(PcComp), 0; then shaders x {u64 code hash, u64 fingerprint, u32 code size, u32 constants size, u32 compute, u32 0},
then the records as in cache/precompile.bin.
"""
import argparse, lzma, os, struct

MAGIC, REC = 0x4C485349, 0x31435054
M64 = (1 << 64) - 1
FP_AT, FP_LEN = 0x30, 0x80   # graphics: the shader's header after its zeros + first instructions; compute (no header): 8 bytes at 0x80
PROG2, PIPE, COMP = 160, 696, 48


def words(h, b):   # exec.c hash_words
    n = len(b) & ~7
    for (w,) in struct.iter_unpack('<Q', b[:n]):
        h = ((h ^ w) * 0x9E3779B97F4A7C15) & M64
        h ^= h >> 29
    for c in b[n:]:
        h = ((h ^ c) * 0x100000001B3) & M64
    return h ^ (h >> 32)


def records(path):
    d = open(path, 'rb').read()
    o, info = 0, None
    while o + 16 <= len(d):
        magic, kind, size, _ = struct.unpack_from('<4I', d, o)
        if magic != REC or o + 16 + size > len(d):
            break
        if kind == 1:
            info = struct.unpack_from('<4Q', d, o + 16)
        yield kind, d[o + 16:o + 16 + size], info
        o += 16 + size


def norm_pipe(r):   # exec.c pipekey_norm: colour formats past ncolor are left over from other passes
    k = bytearray(r)
    k[8:16] = bytes(8)   # (the program's pointer)
    ncolor = struct.unpack_from('<I', k, 16 + 40)[0]
    for i in range(ncolor, 8):
        struct.pack_into('<I', k, 16 + 4 * i, 0)
    return bytes(k)


def pack(path):   # code.pack (runtime/nvn/vulkan/diskcache.c): {hash: (offset, size)} of the shaders' code
    r = {}
    try:
        f = open(path, 'rb')
    except OSError:
        return r
    while len(h := f.read(24)) == 24:
        magic, kind, hsh, size, _ = struct.unpack('<2IQ2I', h)
        if magic != 0x44435349:
            break
        if kind == 0:
            r[hsh] = (f.tell(), size)
        f.seek(size, 1)
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cache', nargs='+')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--without', default='')
    a = ap.parse_args()
    without = {int(h, 16) for h in a.without.split(',') if h}
    packs = {c: pack(os.path.join(c, 'code.pack')) for c in a.cache}
    shaders, progs, pipes, comps, lost = {}, {}, {}, {}, 0

    def shader(cache, h, cmax, csize, compute):
        if h in without:
            return False
        if h in shaders:
            s = shaders[h]
            if s[1] != cmax:
                raise SystemExit(f'{h:016x}: two sizes')
            s[2] = max(s[2], csize)
            return True
        try:
            if h in packs[cache]:
                with open(os.path.join(cache, 'code.pack'), 'rb') as f:
                    f.seek(packs[cache][h][0])
                    b = f.read(packs[cache][h][1])
            else:
                b = open(os.path.join(cache, 'code', f'{h:016x}.bin'), 'rb').read()
        except OSError:
            return False
        if len(b) != cmax or words(0x6A09E667F3BCC908 ^ cmax, b) != h:
            return False
        fp = struct.unpack_from('<Q', b, 0x80)[0] if compute else words(0, b[FP_AT:FP_AT + FP_LEN])
        shaders[h] = [fp, cmax, csize, int(compute)]
        return True

    for cache in a.cache:
        plist = []
        for kind, r, info in records(os.path.join(cache, 'precompile.bin')):
            if info is None or info[2] != 0x90 or info[3] != 0x2B0:
                raise SystemExit(f'{cache}: records of another layout {info}')
            if kind == 4 and len(r) == PROG2:
                ck, h0, h1, c0, c1 = struct.unpack_from('<5Q', r)
                s0, s1 = struct.unpack_from('<2Q', r, 0x90)
                if ck in progs:
                    continue
                if min(c0, c1) < FP_AT + FP_LEN or not (shader(cache, h0, c0, s0, False) and shader(cache, h1, c1, s1, False)):
                    lost += 1
                    continue
                progs[ck] = r
            elif kind == 5 and len(r) == COMP:
                ck, h, cmax, csize = struct.unpack_from('<4Q', r)
                if ck not in comps and cmax >= 0x88 and shader(cache, h, cmax, csize, True):
                    comps[ck] = r
            elif kind == 3 and len(r) == PIPE:
                plist.append(norm_pipe(r))
        for r in plist:
            if struct.unpack_from('<Q', r)[0] in progs:
                pipes[r] = 1
    out = struct.pack('<10I', MAGIC, 1, len(shaders), len(progs), len(pipes), len(comps), PROG2, PIPE, COMP, 0)
    out += b''.join(struct.pack('<2Q4I', h, s[0], s[1], s[2], s[3], 0) for h, s in shaders.items())
    out += b''.join(progs.values()) + b''.join(pipes) + b''.join(comps.values())
    x = lzma.compress(out, preset=9 | lzma.PRESET_EXTREME)
    if a.out.endswith('.xz'):
        open(a.out, 'wb').write(x)
    else:
        open(a.out, 'wb').write(out)
    print(f'{len(shaders)} shaders, {len(progs)} programs, {len(pipes)} pipelines, {len(comps)} compute programs '
          f'({lost} without their code); {len(out) / 1e6:.1f} MB, {len(x) / 1e3:.0f} KB compressed')


if __name__ == '__main__':
    main()

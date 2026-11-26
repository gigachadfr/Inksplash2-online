"""Minimal BYAML (little endian, v1-v4) reader/writer -> Python objects. Splatoon 2 BCAT schedule files."""
import struct, sys, json

def _u24(b, o): return b[o] | b[o+1] << 8 | b[o+2] << 16

def load(b):
    assert b[:2] == b'YB', 'little-endian BYAML only'
    ver, keyo, stro, rooto = struct.unpack_from('<HIII', b, 2)
    def strtab(o):
        if not o: return []
        n = _u24(b, o + 1)
        offs = struct.unpack_from('<%dI' % (n + 1), b, o + 4)
        return [b[o + offs[i]: o + offs[i + 1]].split(b'\0')[0].decode('utf-8') for i in range(n)]
    keys, strs = strtab(keyo), strtab(stro)
    def val(t, v):
        if t == 0xA0: return strs[v]
        if t == 0xD0: return bool(v)
        if t == 0xD1: return struct.unpack('<i', struct.pack('<I', v))[0]
        if t == 0xD2: return struct.unpack('<f', struct.pack('<I', v))[0]
        if t == 0xD3: return v
        if t in (0xD4, 0xD5, 0xD6):
            raw = b[v: v + 8]
            return {0xD4: struct.unpack('<q', raw)[0], 0xD5: struct.unpack('<Q', raw)[0], 0xD6: struct.unpack('<d', raw)[0]}[t]
        if t == 0xFF: return None
        if t in (0xC0, 0xC1): return node(v)
        raise ValueError('type %x' % t)
    def node(o):
        t = b[o]; n = _u24(b, o + 1)
        if t == 0xC0:
            types = b[o + 4: o + 4 + n]
            vo = o + 4 + ((n + 3) & ~3)
            return [val(types[i], struct.unpack_from('<I', b, vo + 4 * i)[0]) for i in range(n)]
        if t == 0xC1:
            d = {}
            for i in range(n):
                e = o + 4 + 8 * i
                k = _u24(b, e); ty = b[e + 3]; v = struct.unpack_from('<I', b, e + 4)[0]
                d[keys[k]] = val(ty, v)
            return d
        raise ValueError('node %x' % t)
    return {'version': ver, 'root': node(rooto) if rooto else None}

if __name__ == '__main__':
    print(json.dumps(load(open(sys.argv[1], 'rb').read()), indent=1, ensure_ascii=False))

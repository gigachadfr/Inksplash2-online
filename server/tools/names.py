"""names.py OUT.json ROMFS... [-lang EUfr] [-all]: stage, Salmon Run stage, weapon, gear and ability display names from the player's own game files
(Message/CommonMsg_<LANG>*.szs: Yaz0 > SARC > MSBT), for the website and the bot. The output stays on the server
(data/names.json), never in git.
"images": the names of their pictures in the game's own files (Layout/*.Nin_NX_NVN.szs), by table then id: the launcher shows the
player's own pictures (it cannot read the 5.5.2 id tables, which are encrypted).
-all: also every language of the game under "langs" ({"USen": {...}, "JPja": {...}}, same keys), for the website's
languages; the top level stays the -lang one (the bot)."""
import json, struct, sys, glob, os

def yaz0(b):
    if b[:4] != b'Yaz0': return b
    size = struct.unpack_from('>I', b, 4)[0]
    out = bytearray(); i = 16
    while len(out) < size:
        code = b[i]; i += 1
        for bit in range(8):
            if len(out) >= size: break
            if code & (0x80 >> bit):
                out.append(b[i]); i += 1
            else:
                b1, b2 = b[i], b[i + 1]; i += 2
                dist = ((b1 & 0xF) << 8 | b2) + 1
                n = b1 >> 4
                if n == 0: n = b[i] + 0x12; i += 1
                else: n += 2
                for _ in range(n): out.append(out[-dist])
    return bytes(out)

def sarc(b):
    assert b[:4] == b'SARC'
    bom = '<' if b[6:8] == b'\xff\xfe' else '>'
    data_off = struct.unpack_from(bom + 'I', b, 0xC)[0]
    sfat = 0x14; n = struct.unpack_from(bom + 'H', b, sfat + 6)[0]
    nodes = [struct.unpack_from(bom + 'IIII', b, sfat + 12 + 16 * k) for k in range(n)]
    sfnt = sfat + 12 + 16 * n; names = sfnt + 8
    out = {}
    for h, attr, s, e in nodes:
        name = b[names + (attr & 0xFFFF) * 4:].split(b'\0')[0].decode() if attr >> 24 else '%08x' % h
        out[name] = b[data_off + s: data_off + e]
    return out

def msbt(b):
    assert b[:8] == b'MsgStdBn'
    bom = '<' if b[8:10] == b'\xff\xfe' else '>'
    enc = 'utf-16-le' if bom == '<' else 'utf-16-be'
    nsec = struct.unpack_from(bom + 'H', b, 0xE)[0]
    o = 0x20; labels = {}; texts = []
    for _ in range(nsec):
        magic, size = b[o:o + 4], struct.unpack_from(bom + 'I', b, o + 4)[0]
        d = o + 16
        if magic == b'LBL1':
            nb = struct.unpack_from(bom + 'I', b, d)[0]
            for k in range(nb):
                cnt, off = struct.unpack_from(bom + 'II', b, d + 4 + 8 * k)
                p = d + off
                for _ in range(cnt):
                    ln = b[p]; lab = b[p + 1: p + 1 + ln].decode(); idx = struct.unpack_from(bom + 'I', b, p + 1 + ln)[0]
                    labels[lab] = idx; p += 1 + ln + 4
        elif magic == b'TXT2':
            cnt = struct.unpack_from(bom + 'I', b, d)[0]
            offs = list(struct.unpack_from(bom + '%dI' % cnt, b, d + 4)) + [size]
            for k in range(cnt):
                raw = b[d + offs[k]: d + offs[k + 1]]
                s = ''; j = 0
                while j + 1 < len(raw):
                    ch = struct.unpack_from(bom + 'H', raw, j)[0]; j += 2
                    if ch == 0: break
                    if ch == 0xE:  # control tag: group, type, param size, params
                        _, _, ps = struct.unpack_from(bom + 'HHH', raw, j); j += 6 + ps; continue
                    if ch == 0xF: j += 4; continue
                    s += chr(ch)
                texts.append(s)
        o = (d + size + 15) & ~15
    return {lab: texts[i] for lab, i in labels.items() if i < len(texts)}

_byml_cache = {}

def byml_list(romfs_dirs, name):
    if name not in _byml_cache: _byml_cache[name] = _byml_list(romfs_dirs, name)
    return _byml_cache[name]

def _byml_list(romfs_dirs, name):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import byaml
    for r in romfs_dirs:   # (the update keeps Mush in Pack/Mush*.pack, a SARC; the base game as plain files)
        for pk in sorted(glob.glob(os.path.join(r, 'Pack', 'Mush*.pack'))):
            for k, v in sarc(yaz0(open(pk, 'rb').read())).items():
                if os.path.basename(k).split('.')[0] == name and k.endswith('.byml') and yaz0(v)[:2] == b'YB':
                    return byaml.load(yaz0(v))['root']
        p = os.path.join(r, 'Mush', name + '.byml')
        if os.path.exists(p):
            return byaml.load(open(p, 'rb').read())['root']
    raise SystemExit('no Mush/%s.byml in %s' % (name, romfs_dirs))

LANGS = ('JPja', 'USen', 'EUen', 'EUfr', 'USfr', 'EUde', 'EUit', 'EUes', 'USes', 'EUnl', 'EUru')

def main():
    args = sys.argv[1:]
    lang = 'EUfr'
    if '-lang' in args:
        i = args.index('-lang'); lang = args[i + 1]; del args[i:i + 2]
    every = '-all' in args
    if every: args.remove('-all')
    out, romfs = args[0], args[1:]
    res = table(romfs, lang)
    if every:
        res['langs'] = {}
        for l in LANGS:
            if sorted(p for r in romfs for p in glob.glob(os.path.join(r, 'Message', 'CommonMsg_%s*.szs' % l))):
                t = table(romfs, l)
                t.pop('stage_codes', None)
                res['langs'][l] = t
        print('languages:', ' '.join(res['langs']))
    res['images'] = images(romfs)
    json.dump(res, open(out, 'w'), ensure_ascii=False, indent=1)
    print({k: len(v) for k, v in res.items() if isinstance(v, dict)})

SKILLS = {0: 'MainInk_Save', 1: 'SubInk_Save', 2: 'InkRecovery_Up', 3: 'HumanMove_Up', 4: 'SquidMove_Up', 5: 'SpecialIncrease_Up',
          6: 'RespawnSpecialGauge_Save', 7: 'SpecialTime_Up', 8: 'RespawnTime_Save', 9: 'JumpTime_Save', 10: 'BombDistance_Up',
          11: 'OpInkEffect_Reduction', 12: 'BombDamage_Reduction', 13: 'MarkingTime_Reduction', 100: 'StartAllUp', 101: 'EndAllUp',
          102: 'MinorityUp', 103: 'ComeBack', 104: 'SquidMoveSpatter_Reduction', 105: 'DeathMarking', 106: 'ThermalInk',
          107: 'Exorcist', 108: 'ExSkillDouble', 109: 'SuperJumpSign_Hide', 110: 'ObjectEffect_Up', 111: 'SomersaultLanding'}

def images(romfs):
    res = {'abilities': {str(i): n for i, n in SKILLS.items()}}
    for key, info in (('weapons', 'WeaponInfo_Main'), ('subs', 'WeaponInfo_Sub'), ('specials', 'WeaponInfo_Special'),
                      ('gear_head', 'GearInfo_Head'), ('gear_clothes', 'GearInfo_Clothes'), ('gear_shoes', 'GearInfo_Shoes')):
        res[key] = {str(g['Id']): g['Name'] for g in byml_list(romfs, info) if g.get('Id', -1) >= 0 and g.get('Name')}
    res['stages'] = {}
    for m in byml_list(romfs, 'MapInfo'):
        if m.get('MapFileName', '').startswith('Fld_') and m.get('Id', -1) >= 0: res['stages'][str(m['Id'])] = m['MapFileName'][4:]
    return res

def table(romfs, lang):
    path = sorted(p for r in romfs for p in glob.glob(os.path.join(r, 'Message', 'CommonMsg_%s*.szs' % lang)))[-1]
    files = sarc(yaz0(open(path, 'rb').read()))
    msgs = {os.path.basename(k).rsplit('.', 1)[0]: msbt(v) for k, v in files.items() if k.endswith('.msbt')}
    res = {'lang': lang, 'rules': {k: v for k, v in msgs['VSRuleName'].items() if not k.endswith('_2L')},
           'stages': {}, 'coop_stages': {}, 'weapons': {}, 'subs': {}, 'specials': {}}
    for m in byml_list(romfs, 'MapInfo'):
        fn, i = m.get('MapFileName', ''), m.get('Id', -1)
        if not fn.startswith('Fld_') or i < 0: continue
        code = fn[4:].rsplit('_', 1)[0]           # Fld_Ditch02_Vss -> Ditch02
        if fn.endswith('_Vss') or fn.endswith('_Cop'): res.setdefault('stage_codes', {})[code] = i   # (Rich Presence: model name -> id)
        if fn.endswith('_Vss') and code in msgs['VSStageName']: res['stages'][str(i)] = msgs['VSStageName'][code]
        if fn.endswith('_Cop') and code in msgs['CoopStageName']: res['coop_stages'][str(i)] = msgs['CoopStageName'][code]
    for key, info, msg in (('weapons', 'WeaponInfo_Main', 'WeaponName_Main'), ('subs', 'WeaponInfo_Sub', 'WeaponName_Sub'),
                           ('specials', 'WeaponInfo_Special', 'WeaponName_Special')):
        for w in byml_list(romfs, info):
            if w.get('Id', -1) >= 0 and w.get('Name') in msgs[msg]:
                res[key][str(w['Id'])] = msgs[msg][w['Name']]
    # Salmon Run: grades (masculine form, 0-5) and enemies by the ids the result uploads use
    res['coop_grades'] = {str(i): msgs['CoopGrade'].get('Grade_Boy_%02d' % i, '') for i in range(6)}
    enemy_ids = {0: 'SakelienSmall', 1: 'SakelienStandard', 2: 'SakelienLarge', 3: 'SakelienGolden', 6: 'SakelienBomber',
                 9: 'SakelienCupTwins', 12: 'SakelienShield', 13: 'SakelienSnake', 14: 'SakelienTower', 15: 'Sakediver',
                 16: 'Sakedozer', 21: 'Sakerocket'}
    res['coop_enemies'] = {str(i): msgs['CoopEnemy'][l] for i, l in enemy_ids.items() if l in msgs['CoopEnemy']}
    # gear (match results: head / clothes / shoes ids) and abilities (ids as in the uploads; the id -> internal name table is
    # the game's Mush/SkillInfo, which is encrypted: the 28 ids are listed here, their display names come from the messages)
    # gear_price: the shop price of the gear Murch can order (HowToGet cShop / cOrder; not amiibo, Octo Expansion, Splatfest...
    # gear), by gear kind (0 head, 1 clothes, 2 shoes) then id: the website's SplatNet orders (orders.go)
    res['gear_price'] = {}
    for kind, (key, info, msg) in enumerate((('gear_head', 'GearInfo_Head', 'GearName_Head'), ('gear_clothes', 'GearInfo_Clothes', 'GearName_Clothes'),
                                             ('gear_shoes', 'GearInfo_Shoes', 'GearName_Shoes'))):
        res[key] = {}
        res['gear_price'][str(kind)] = {}
        for g in byml_list(romfs, info):
            if g.get('Id', -1) >= 0 and msgs[msg].get(g.get('Name')):
                res[key][str(g['Id'])] = msgs[msg][g['Name']]
                if g.get('HowToGet') in ('cShop', 'cOrder') and (g.get('Price') or 0) > 0:
                    res['gear_price'][str(kind)][str(g['Id'])] = g['Price']
    res['abilities'] = {str(i): msgs['GearSkillName'][l] for i, l in SKILLS.items() if msgs['GearSkillName'].get(l)}
    return res

main()

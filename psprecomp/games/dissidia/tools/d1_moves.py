#!/usr/bin/env python3
"""Bartz's Dissidia (2008) moves for Dissidia 012: build mods/bartz-dff from your two discs.

    d1_moves.py --d1 "Dissidia Final Fantasy (USA).iso" --iso012 "Dissidia 012 (USA).iso" [--out mods/bartz-dff]   # dev: the mod folder
    d1_moves.py patches --d1 D1.iso --mods work/mods --disc work/disc0    # dev: games/dissidia/d1_moves/ for a release
    d1_moves.py install --d1 D1.iso --work <installed game>              # installer: rebuild the files from the patches

012 dropped eight of the moves Bartz had in the first Dissidia: Ascendant Lance, Climbarrel (ground Bravery), Storm Shot,
Slidehazzard (air Bravery), Soul Eater, Flood (ground HP), Wind Shear and Paladin Force (air HP). This puts them back as
new abilities next to his 012 kit (he keeps everything he has). The result is a "kind": "retail" mod folder, built into
the game by run.sh / charmod.py like any other; Settings > Mods switches the moves on and off (retail_moves.txt).

Steps:
  1. both packages are read straight from the ISOs (PACKAGE.BIN by path CRC);
  2. D1's p_fiv100.objx is rewritten in the 012 layout (d1_objx.py: actions, commands, hits, projectiles, effect
     placements, event ops) and unpacked next to D1's model as a mod folder "d1bartz" (based_on fiv100);
  3. retail Bartz is unpacked as the folder "bartz";
  4. the Move Studio copies the eight commands from d1bartz into bartz in a headless Chrome (d1_moves_studio.js: the
     Studio's own copy-a-move, so animations go into all four costumes, hits, hitboxes, projectiles, effects, sounds,
     voices and face textures come along);
  5. names, D1's help texts, CP / AP and learn levels are set, and the battle voice bank gets D1's lines for the slots 012
     left empty (the banks are slot-for-slot the same; only the English bank: D1 has no Japanese voices).

Needs Python 3, Node.js with playwright-core (npm i playwright-core; NODE_PATH or a node_modules next to this file) and
Chrome / Chromium (CHROME=<binary>, default /usr/bin/google-chrome). Only tested with the USA discs of both games.
The folder holds data from both discs: keep it to yourself (mods/ is not in git).
"""
import argparse
import glob
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

# On Android the bundled Python runs through the app's loader (setup/proc.cpp): child pythons need the same prefix
PYEXE = ([os.environ['PSPRECOMP_PY_LOADER']] if os.environ.get('PSPRECOMP_PY_LOADER') else []) + [sys.executable]
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import discdir  # noqa: E402  (where disc0 is)
import charmod_gmo as G  # noqa: E402
import charmod_objx as co  # noqa: E402
import d1_objx  # noqa: E402
import package_extract as pe  # noqa: E402
import roster_mainbin as rm  # noqa: E402
import voice_bank as vb  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, '..', '..', '..', '..'))
D1_VOICE_BANK = 0xDD2E4D13      # D1 has no package path list for it: Bartz's battle bank (SSCF bank id 18100), by CRC
VOICE_012 = 'voice/en/battle/voice_p_fiv100_00.scd'
VOICE_BASE = 1810000            # voice event ids: bank id * 100 + slot

# D1 command -> (name, type, phase, fallback help (D1's own is read from the disc), CP, CP mastered, AP, learn level). CP / AP: CP is 012 Bartz's own (30, 15 mastered, every one of his abilities); AP from D1's ability records;
# learn levels: D1's for Climbarrel 3, Flood 19, Slidehazzard 28, Paladin Force 38, chosen for the rest.
MOVES = [
    (0x198, 'Ascendant Lance', 'brave', 'ground', "[Ground] A lance lunge. Press\nagain for a flurry that ends in a\nblow. (Dissidia 1)", 30, 15, 120, 6),
    (0x19A, 'Climbarrel', 'brave', 'ground', "[Ground] Rising strikes into a\ncombo that blows the foe away.\n(Dissidia 1)", 30, 15, 120, 3),
    (0x19E, 'Storm Shot', 'brave', 'midair', "[Midair] A gust of strikes. Press\nagain to blow the foe away.\n(Dissidia 1)", 30, 15, 180, 12),
    (0x19F, 'Slidehazzard', 'brave', 'midair', "[Midair] A four-part combo that\ncarries the foe down to the ground.\n(Dissidia 1)", 30, 15, 180, 28),
    (0x19C, 'Soul Eater', 'hp', 'ground', "[Ground] HP attack. A strike, then\ndark slashes and the HP blow.\n(Dissidia 1)", 30, 15, 180, 24),
    (0x19D, 'Flood', 'hp', 'ground', "[Ground] HP attack. A torrent of\nwater sweeps the foe away.\n(Dissidia 1)", 30, 15, 180, 19),
    (0x1A1, 'Wind Shear', 'hp', 'midair', "[Midair] HP attack. A whirlwind\nholds the foe, then blasts it.\n(Dissidia 1)", 30, 15, 300, 46),
    (0x1A2, 'Paladin Force', 'hp', 'midair', "[Midair] HP attack. Holy blades\ncrash down on the foe.\n(Dissidia 1)", 30, 15, 180, 38),
    # 012 has moves with these names too, but they work differently in Dissidia 1 (other hits, timings, motions): added next to them
    (0x199, 'Solid Ascension (D1)', 'brave', 'ground', "[Ground] A rising combo. Dissidia 1\nversion. (Dissidia 1)", 30, 15, 120, 9),
    (0x19B, 'Reel Impulse (D1)', 'brave', 'ground', "[Ground] A spinning strike. Dissidia 1\nversion. (Dissidia 1)", 30, 15, 120, 15),
    (0x1A0, 'Holy (D1)', 'brave', 'midair', "[Midair] A holy blast. Dissidia 1\nversion. (Dissidia 1)", 30, 15, 120, 33),
    (0x25C, 'Flare (D1)', 'hp', 'follow-up', "[Follow-up] HP attack after Holy.\nDissidia 1 version. (Dissidia 1)", 30, 15, 300, 42),
    # D1's EX Mode attack (kind 0x44 there, 012's own copy too), made a plain HP attack so it can be equipped and used outside EX Mode, on the ground and in the air
    (0x25F, 'Goblin Punch (D1)', 'hp', 'ground', "[Ground] HP attack. A blue magic\npunch, any time. (Dissidia 1)", 30, 15, 180, 21),
    (0x1A3, 'Goblin Punch Air (D1)', 'hp', 'midair', "[Midair] HP attack. A blue magic\npunch, any time. (Dissidia 1)", 30, 15, 180, 26),
]
FOLLOW_UP = {'Flare (D1)': 'Holy (D1)'}      # the ability a follow-up comes after



D1_HELP_PACK, D1_HELP_ENTRY = 0xAE729F6B, 2   # D1's ability help texts (a mess pak 012 has no path for), by the ablt +4 id


def d1_help(d1):
    """{D1 command: 012 help text} from D1's own help: its description line and its orange effect line, with the
    record's 012 equip bonus ({bonus}) between them. D1 keeps ability records as {id, name, help, after, ?, command}."""
    import mess_text as mt
    import menu_pack as mp
    texts = mt.records(mp.entry(mp.parse(d1.read_crc(D1_HELP_PACK)), D1_HELP_ENTRY))
    _, ents = rm.mpk_unpack(d1.read_crc(rm.MAIN_CRC))
    _, aents = rm.arc_unpack(next(e for e in ents if e[0] == 'system.bin')[2])
    ab = next(e for e in aents if e[0] == 'ablt')[2]
    out = {}
    for i in range(struct.unpack_from('<I', ab, 8)[0]):
        _id, _nm, hid, _after, _x, cmd = struct.unpack_from('<6H', ab, 16 + 40 * i)
        if hid < len(texts):
            lines = texts[hid].split('\n')
            desc = [ln for ln in lines if '\x10' not in ln]          # D1's bonus and effect lines are coloured
            eff = [ln for ln in lines if ln.startswith(rm.EFFECT_PREFIX)]
            out[cmd] = '\n'.join(mark_d1(desc[:2]) + ['{bonus}'] + eff[:1])
    return out


D1_MARKS = (' (D1)',)      # one form for all eight (longer ones fit only some lines)


def mark_d1(desc):
    """The description lines with a note that the move comes from the first Dissidia, in the longest form that fits the
    help panel's width (the panel's 3 lines are already taken by description, bonus and effect)."""
    desc = list(desc) or ['']
    for m in D1_MARKS:
        if len(rm._shown(desc[-1] + m)) <= rm.HELP_WIDTH:
            desc[-1] += m
            return desc
    desc[-1] = desc[-1][:rm.HELP_WIDTH - len(D1_MARKS[-1])].rstrip() + D1_MARKS[-1]
    return desc


MOD_VERSION = 7          # bump with every change to the mod's files / abilities: installs with a lower installed_version are refreshed by an update (install --if-outdated)
D1_DISC_ID = 'ULUS10437'   # Dissidia Final Fantasy (2008), USA: the release the shipped patches are made from


class IsoPackage(pe.Package):
    """PACKAGE.BIN / PACKAGE_INFO.BIN read in place from an ISO 9660 image."""

    def __init__(self, iso):
        # "fd:N": a descriptor the Android setup app's file picker handed over (as setup_from_iso.py takes it)
        self.iso = os.fdopen(os.dup(int(iso[3:].split(':')[0])), 'rb') if iso.startswith('fd:') else open(iso, 'rb')
        info_lba, info_size = self._find('PSP_GAME/USRDIR/DATA/PACKAGE_INFO.BIN')
        self.pkg_lba, _ = self._find('PSP_GAME/USRDIR/DATA/PACKAGE.BIN')
        self.iso.seek(info_lba * 2048)
        idx = self.iso.read(info_size)
        if idx[4:8] != b'pack':
            raise SystemExit('%s: PACKAGE_INFO.BIN is not a Dissidia package index' % iso)
        n = struct.unpack_from('<I', idx, 8)[0]
        self.entries = {}
        for i in range(n):
            crc, sector, sf = struct.unpack_from('<III', idx, 16 + 12 * i)
            self.entries[crc] = (sector, sf & 0x0FFFFFFF, sf >> 28)

    def _find(self, path):
        self.iso.seek(16 * 2048)
        pvd = self.iso.read(2048)
        if pvd[1:6] != b'CD001':
            raise SystemExit('not an ISO 9660 image')
        rec = pvd[156:190]
        for part in path.split('/'):
            lba, size = struct.unpack_from('<I', rec, 2)[0], struct.unpack_from('<I', rec, 10)[0]
            self.iso.seek(lba * 2048)
            d = self.iso.read(size)
            i, found = 0, None
            while i < len(d):
                ln = d[i]
                if not ln:
                    i = (i // 2048 + 1) * 2048
                    continue
                r = d[i:i + ln]
                if r[33:33 + r[32]].decode('latin1').split(';')[0].upper() == part.upper():
                    found = r
                    break
                i += ln
            if found is None:
                raise SystemExit('%s not found in the ISO' % path)
            rec = found
        return struct.unpack_from('<I', rec, 2)[0], struct.unpack_from('<I', rec, 10)[0]

    def disc_id(self):
        """(DISC_ID, TITLE) from PSP_GAME/PARAM.SFO, e.g. ('ULUS10437', 'DISSIDIA FINAL FANTASY')."""
        lba, size = self._find('PSP_GAME/PARAM.SFO')
        self.iso.seek(lba * 2048)
        s = self.iso.read(size)
        if s[:4] != b'\0PSF':
            return '', ''
        keys, data, n = struct.unpack_from('<III', s, 8)
        out = {}
        for i in range(n):
            ko, fmt, ln, _mx, do = struct.unpack_from('<HHIII', s, 20 + 16 * i)
            if fmt != 0x404:
                k = s[keys + ko:s.index(b'\0', keys + ko)].decode('latin1')
                out[k] = s[data + do:data + do + ln].split(b'\0')[0].decode('utf8', 'replace')
        return out.get('DISC_ID', ''), out.get('TITLE', '')

    def read_crc(self, crc):
        sector, size, _ = self.entries[crc]
        self.iso.seek((self.pkg_lba + sector) * 2048)
        return self.iso.read(size)


def prepare(src, d1, d12, dlc=None):
    """<src>/d1bartz (D1, 012 layout) and <src>/bartz (retail Bartz) for the Studio."""
    os.makedirs(src + '/_template')
    with open(src + '/_template/mod.json', 'w', encoding="utf-8") as f:
        f.write('{}')
    gmo = d1.read('obj/p_fiv100_1p.gmo')
    os.makedirs(src + '/d1bartz/models')
    with open(src + '/d1bartz/models/p_d1b_1p.gmo', 'wb') as f:
        f.write(gmo)
    co.unpack(d1_objx.convert(d1.read('obj/p_fiv100.objx')), src + '/d1bartz/moveset/p_d1b', bones=G.Model(gmo).bone_names())
    names = {'%02X' % (0x60 + i): {'cmd': '0x%X' % c, 'name': n, 'type': t, 'phase': ph}
             for i, (c, n, t, ph, *_r) in enumerate(MOVES)}
    with open(src + '/d1bartz/mod.json', 'w', encoding="utf-8") as f:      # based_on = this character: voices and face textures come along
        json.dump({'character': {'name': 'Bartz (DFF)', 'code': 'd1b', 'based_on': 'fiv100'}, 'move_names': names, 'files': {}}, f, indent=1)
    os.makedirs(src + '/bartz/models')
    files = {}
    for ms, rig in (('p_fiv100', 'p_fiv100_1p'), ('p_fiv100_a', 'p_fiv100_1p_a')):
        g = d12.read('obj/%s.gmo' % rig)
        with open('%s/bartz/models/%s.gmo' % (src, rig), 'wb') as f:
            f.write(g)
        co.unpack(d12.read('obj/%s.objx' % ms), '%s/bartz/moveset/%s' % (src, ms), bones=G.Model(g).bone_names())
        files['obj/%s.objx' % ms] = 'moveset/' + ms
        files['obj/%s.gmo' % rig] = 'models/%s.gmo' % rig
    if dlc:     # Bartz's DLC outfit model rides along as one more costume model, so the Studio gives it the animations too
        shutil.copy(dlc, src + '/bartz/models/p_fiv100_4p.gmo')
        files['obj/p_fiv100_4p.gmo'] = 'models/p_fiv100_4p.gmo'
    with open(src + '/bartz/mod.json', 'w', encoding="utf-8") as f:      # move_names: the retail abilities, filled in by the page from the ISO
        json.dump({'kind': 'retail', 'character': {'name': 'Bartz', 'code': 'fiv100'}, 'move_names': {}, 'files': files}, f, indent=1)


EX_KIND, HP_KIND = 0x44, 2      # plya +0x0F


def make_plain_hp(ms, keys, m):
    """The actions of the copied moves that are EX Mode actions (kind 0x44) become HP attacks (kind 2): the game only
    lets a fighter start an EX action while EX Mode runs, an equipped HP ability needs an HP one."""
    cmds = {int(m['move_names'][k]['cmd'], 16) for k in keys}
    mp = ms + '/moves.json'
    with open(mp, encoding='utf-8') as f:
        steps = {st['action'] for c in json.load(f)['commands'] if int(c['id'], 16) in cmds for st in c['steps']}
    ap = ms + '/actions.json'
    with open(ap, encoding='utf-8') as f:
        j = json.load(f)
    n = 0
    for a in j['actions']:
        if a['action'] in steps:
            raw = bytearray.fromhex(a['raw'])
            if raw[0x0F] == EX_KIND:
                raw[0x0F] = HP_KIND
                raw[0x0E] = 3            # the HP actions of Bartz (both games) have 3..5 here, the EX one 0: the HP attack's own effects (the ring of diamonds)
                raw[0x1B] &= 0x7F        # and not the EX action's flag
                a['raw'] = raw.hex()
                n += 1
    if n:
        with open(ap, 'w', encoding='utf-8') as f:
            json.dump(j, f, indent=1)
            f.write('\n')
        print('%d EX Mode action(s) made HP attacks' % n)


def bind_effects_to_copies(mod, ms):
    """Effects placed on an animation by name (+0xC8) play only with that animation. A copied animation is named <name>_d1b, so the effects
    bound to its source's name (Goblin Punch: the ring of diamonds, GOB_P_EISYOU, on _705A) are bound to the copy as well."""
    import re
    copies = {}                                   # base name -> every copy name of it
    for g in sorted(glob.glob(mod + '/models/p_fiv100_*p.gmo') + glob.glob(mod + '/dlc/*.edat')):
        raw = bytearray(open(g, 'rb').read())
        seen, changed = {}, False
        for mt in re.finditer(rb'(_[0-9]{3}[A-Z])_d1b\x00', bytes(raw)):
            base = mt.group(1).decode()
            k = seen[base] = seen.get(base, -1) + 1
            if k:      # two copies with one name (Goblin Punch's ground and air): the game finds the animation of a name by its first match, so the effects of the second would never play
                raw[mt.end() - 2] = ord('b') + k
                changed = True
            copies.setdefault(base, set()).add('%s_d1%s' % (base, chr(ord('b') + k)))
        if changed:
            open(g, 'wb').write(raw)
    import sys
    sys.path.insert(0, os.path.join(REPO, 'blender', 'io_scene_dissidia', 'dfx'))
    import fep
    sp = ms + '/sections/05_effe_4.bin'                 # the effect package: its placement records (FEPA) carry the motion names the effects play on
    pkg = fep.EffectPackage.from_bytes(open(sp, 'rb').read())
    n = 0
    for i in range(len(pkg.fepa.records)):
        mo = pkg.fepa.info(i)['motion']
        if mo.endswith('_d1b') and mo[:-4] in copies:
            for c_ in sorted(copies[mo[:-4]]):
                if c_ != mo:
                    r = bytearray(pkg.fepa.records[i])
                    r[0xC8:0xE8] = c_.encode().ljust(32, b'\0')
                    if not any(bytes(x) == bytes(r) for x in pkg.fepa.records):
                        pkg.fepa.records.append(r)
                        n += 1
    if n:
        open(sp, 'wb').write(pkg.to_bytes())
        print('%d effect placement(s) copied to the animations that share a name' % n)


def finish(mod, d1, d12):
    """Names, help, costs, learn levels; D1's voice lines in the slots 012's bank left empty."""
    with open(mod + '/mod.json', encoding="utf-8") as f:
        m = json.load(f)
    by_name = {mv[1]: mv for mv in MOVES}
    helps = d1_help(d1)
    for e in m['move_names'].values():
        if 'copy' not in e:
            continue
        cmd, name, _t, _p, help_, cp, cpm, ap, lv = by_name[e['name']]
        help_ = helps.get(cmd, help_)            # D1's own text; the one in MOVES if the disc has none
        rm.expand_help(help_, '')
        e.update(help=help_, cp=cp, cp_mastered=cpm, ap=ap, learn=lv)
        e.pop('status', None)
        e['_note'] = 'Dissidia (2008) Bartz move, command 0x%X there (tools/d1_moves.py)' % cmd
    key_of = {e['name']: k for k, e in m['move_names'].items() if 'copy' in e}
    for name, first in FOLLOW_UP.items():            # a follow-up's record points at the ability it follows (name-map key)
        m['move_names'][key_of[name]]['after'] = key_of[first]
    m['display'] = 'Bartz: Dissidia (2008) moves'
    ms = mod + '/moveset/p_fiv100'
    rj = lambda p: json.load(open(p, encoding="utf-8"))  # noqa: E731
    make_plain_hp(ms, [c for c in key_of.values()], m)
    bind_effects_to_copies(mod, ms)
    acts = {a['action']: a['script'] for a in rj(ms + '/actions.json')['actions']}
    rows = rj(ms + '/motion_map.json')['rows']
    new_cmds = {int(e['cmd'], 16) for e in m['move_names'].values() if 'copy' in e}
    motions = set()
    for c in rj(ms + '/moves.json')['commands']:
        if int(c['id'], 16) in new_cmds:
            for st in c['steps']:
                motions |= {r['motion'] for r in rows if r['script'] == acts.get(st['action'])}
    used = set()
    for p in glob.glob(ms + '/timelines/*.json'):
        t = rj(p)
        if not p.endswith('index.json') and t['motion'] in motions:
            used |= {e['voice'] - VOICE_BASE for e in t['ranged'] + t['keyed'] if e.get('op') == 'voice'}
    b12, b1 = vb.Bank.parse(d12.read(VOICE_012)), vb.Bank.parse(d1.read_crc(D1_VOICE_BANK))
    filled = []
    for i in sorted(used):
        if 0 <= i < min(len(b12.entries), len(b1.entries)) and b12.entries[i]['kind'] == 'empty' and b1.entries[i]['kind'] == 'data':
            b12.entries[i] = {'raw': bytearray(b1.entries[i]['raw']), 'kind': 'data', 'owner': None, 'blob': b1.entries[i]['blob']}
            filled.append(i)
    if filled:
        p = mod + '/files/' + VOICE_012
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            f.write(b12.to_bytes())
        m['files'][VOICE_012] = 'files/' + VOICE_012
    with open(mod + '/mod.json', 'w', encoding="utf-8") as f:
        json.dump(m, f, indent=1, ensure_ascii=False)
        f.write('\n')
    print('voice lines from Dissidia (2008) in slots %s' % ', '.join(map(str, filled)))


# ---------------------------------------------------------------- patches (what a release ships) and install (the wizard)
PATCH_DIR = os.path.join(HERE, '..', 'd1_moves')            # games/dissidia/d1_moves: manifest.json + one .npd per file
DLC_SOURCES = {}     # name -> path of the DLC files a patch may start from (dlc:<name>): the player's DLC mod folder, or --dlc4 in dev
DLC_OUTFIT = 'bddf3ffc.edat'   # Bartz's DLC outfit model (P_FIV100_4P: a plain OMG file with its own copy of his motions)
DONORS = ('for100', 'six100', 'thr100', 'ten100', 'sev100', 'one100', 'two100')   # the moves' owners in 012 (effects)


def sources(spec, d1, d12, cache):
    """The bytes a patch applies to: 012:<path> (the player's own game), d1:<path> / d1crc:<hex> (their Dissidia 1
    disc), d1conv:<path> (a D1 moveset in the 012 layout, d1_objx.convert)."""
    out = []
    for s_ in spec:
        if s_ not in cache:
            kind, arg = s_.split(':', 1)
            if kind == '012':
                cache[s_] = d12.read(arg)
            elif kind == 'd1':
                cache[s_] = d1.read(arg)
            elif kind == 'd1crc':
                cache[s_] = d1.read_crc(int(arg, 16))
            elif kind == 'dlc':
                cache[s_] = open(DLC_SOURCES[arg], 'rb').read()
            elif kind == 'd1conv':
                cache[s_] = d1_objx.convert(d1.read(arg), log=lambda *x: None)
            else:
                raise SystemExit('unknown patch source %r' % s_)
        out.append(cache[s_])
    return b''.join(out)


def file_sources(gp):
    if gp.endswith('.objx'):
        return ['012:' + gp, 'd1conv:obj/p_fiv100.objx'] + ['012:obj/p_%s.objx' % c for c in DONORS]
    if gp.endswith('.gmo'):
        return ['012:' + gp, 'd1:obj/p_fiv100_1p.gmo']
    if gp.endswith('.scd'):
        return ['012:' + gp, 'd1crc:%08x' % D1_VOICE_BANK]
    raise SystemExit('no patch sources for %s' % gp)


def cmd_patches(a):
    """Dev: patches + manifest from a mods dir with bartz-dff built in (charmod.py build), for the release."""
    import netpack as npk
    npk.BLOCK = 8
    d1, d12 = IsoPackage(a.d1), pe.Package(a.disc)
    m = json.load(open(os.path.join(REPO, 'mods', 'bartz-dff', 'mod.json'), encoding="utf-8"))
    owner = json.load(open(os.path.join(a.mods, 'readme_charmod_retail.json'), encoding="utf-8"))
    os.makedirs(PATCH_DIR, exist_ok=True)
    for f in os.listdir(PATCH_DIR):
        if f.endswith('.npd'):
            os.remove(os.path.join(PATCH_DIR, f))
    man = {'version': MOD_VERSION,
           '_info': 'Bartz\'s Dissidia 1 moves: patches that rebuild the mod\'s files from the player\'s own Dissidia 012 and '
                    'Dissidia 1 discs (tools/d1_moves.py install). Made by tools/d1_moves.py patches.',
           'folder': 'bartz-dff', 'code': 'fiv100', 'display': m.get('display', 'Bartz: Dissidia (2008) moves'),
           'files': [], 'move_names': {}}
    cache = {}
    if a.dlc4:
        DLC_SOURCES[os.path.basename(a.dlc4).lower()] = a.dlc4
    for gp in sorted(g for g, n in owner.items() if n == 'bartz-dff'):
        new = open(os.path.join(a.mods, gp), 'rb').read()
        spec = file_sources(gp)
        src = sources(spec, d1, d12, cache)
        d = npk.encode(src, new)
        assert npk.decode(d, src) == new
        name = os.path.basename(gp) + '.npd'
        open(os.path.join(PATCH_DIR, name), 'wb').write(d)
        man['files'].append({'path': gp, 'size': len(new), 'sha256': npk.sha(new), 'patch': name, 'sources': spec,
                             'sources_sha256': [npk.sha(sources([x], d1, d12, cache)) for x in spec]})
        print('%-42s patch %7d B' % (gp, len(d)))
    man['dlc_files'] = []
    if a.dlc4:      # the DLC outfit's model with the animations too (built by d1_moves.py --dlc4): patch from the player's own DLC file
        name = os.path.basename(a.dlc4).lower()
        new = open(os.path.join(REPO, 'mods', 'bartz-dff', 'dlc', name), 'rb').read()
        spec = ['dlc:' + name, 'd1:obj/p_fiv100_1p.gmo']
        src = sources(spec, d1, d12, cache)
        d = npk.encode(src, new)
        assert npk.decode(d, src) == new
        open(os.path.join(PATCH_DIR, name + '.npd'), 'wb').write(d)
        man['dlc_files'].append({'path': 'dlc/' + name, 'size': len(new), 'sha256': npk.sha(new), 'patch': name + '.npd', 'sources': spec,
                                 'sources_sha256': [npk.sha(sources([x], d1, d12, cache)) for x in spec]})
        print('%-42s patch %7d B' % ('dlc/' + name, len(d)))
    for k, e in m['move_names'].items():
        if not k.startswith('_') and 'copy' in e:
            e = {x: v for x, v in e.items() if x != 'help'}
            e['help_d1_cmd'] = next(mv[0] for mv in MOVES if mv[1] == e['name'])   # D1's own text, read at install
            man['move_names'][k] = e
    with open(os.path.join(PATCH_DIR, 'manifest.json'), 'w', encoding="utf-8") as f:
        json.dump(man, f, indent=1)
        f.write('\n')
    print('wrote', os.path.normpath(PATCH_DIR))


ROSTER_OUTPUTS = ['by_crc/93307c1c.bin', 'general_archive/main/main.bin'] + \
    ['general_archive/main/%s/main_lang.bin' % g for g in rm.TEXT_LANGS] + ['text/%s/mess_pk_customize_ability_0.bin' % g for g in rm.TEXT_LANGS]


def note_removed(mods, rel):
    """Remember a loose file the conversion took out of the work folder's mods: the Android copy to the game's folder only adds files,
    so android_local_install.py deletes the same files there (mods/.removed_loose.txt), or the old form stays next to the folder form."""
    with open(os.path.join(mods, '.removed_loose.txt'), 'a', encoding='utf-8') as f:
        f.write(rel.replace(os.sep, '/') + '\n')


def convert_old_install(mods, man):
    """An install made before the folder form (loose files in the mods dir, a retail_moves.txt line, the new abilities built
    into the root main.bin / ability names / help pack): take those out. Returns the folder's old state (True = switched on)
    or None when there was no such install. The root whole files go too when nothing else needs them (no other moves
    line, no added character, no bgm.txt, no other extra_abilities.json entry): they only held this mod's records."""
    rt = os.path.join(mods, 'retail_moves.txt')
    ab_p = os.path.join(mods, 'extra_abilities.json')
    lines = open(rt, encoding='utf-8').read().splitlines() if os.path.exists(rt) else []
    mine = [l for l in lines if l.replace('#off# ', '', 1).split()[:1] == [man['folder']]]
    if not mine:
        return None
    on = not mine[0].startswith('#off# ')
    own = [f['path'] for f in man['files']]
    for tok in mine[0].split():
        if tok.startswith('files='):
            own = sorted(set(own) | {x for x in tok[6:].split(';') if x})
    for f in own:
        p = os.path.join(mods, f)
        if os.path.isfile(p):
            os.remove(p)
            note_removed(mods, f)
            print('old install: removed loose %s' % f, flush=True)
    for st in ('readme_charmod_retail.json', 'readme_charmod_state.json'):     # charmod.py build's records of those files
        sp = os.path.join(mods, st)
        if os.path.exists(sp):
            try:
                j = json.load(open(sp, encoding='utf-8'))
            except ValueError:
                continue
            j = {k: v for k, v in j.items() if k not in own}
            if j:
                json.dump(j, open(sp, 'w', encoding='utf-8'), indent=1)
            else:
                os.remove(sp)
    lines = [l for l in lines if l not in mine and l.strip()]
    ab = {}
    if os.path.exists(ab_p):
        try:
            ab = json.load(open(ab_p, encoding='utf-8'))
        except ValueError:
            ab = {}
    ab.pop(man['code'], None)
    others = bool(lines) or os.path.exists(os.path.join(mods, 'bgm.txt')) or any(not k.startswith('_') for k in ab)
    ros = os.path.join(mods, 'roster.txt')
    if os.path.exists(ros) and any(l.split('#')[0].strip() for l in open(ros, encoding='utf-8')):
        others = True
    if lines:
        open(rt, 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    elif os.path.exists(rt):
        os.remove(rt)
    if not others:
        for f in ROSTER_OUTPUTS + ['roster.txt', 'extra_abilities.json']:
            if os.path.isfile(os.path.join(mods, f)):
                os.remove(os.path.join(mods, f))
                note_removed(mods, f)
                print('old install: removed %s (only held the moves)' % f, flush=True)
    else:
        if ab or os.path.exists(ab_p):
            open(ab_p, 'w', encoding='utf-8').write(json.dumps(ab, indent=2, ensure_ascii=False) + '\n')
        print('old install: %s still holds records of other mods (other roster lines / moves): rebuild it with charmod.py build '
              'so the moves are no longer in it' % 'main.bin', flush=True)
    sp = os.path.join(mods, 'readme_charmod_state.json')
    if not others and os.path.exists(sp):
        try:
            j = {k: v for k, v in json.load(open(sp, encoding='utf-8')).items()
                 if k not in ROSTER_OUTPUTS + ['roster.txt', 'retail_moves.txt']}
            json.dump(j, open(sp, 'w', encoding='utf-8'), indent=1) if j else os.remove(sp)
        except ValueError:
            pass
    for top in ('obj', 'voice', 'by_crc', 'general_archive', 'text'):          # folders the removals left empty
        for dp, _dns, _fns in sorted(os.walk(os.path.join(mods, top)), reverse=True):
            try:
                os.rmdir(dp)
            except OSError:
                pass
    return on


def installed_version(mods, man):
    """The version of the install in <mods>/<folder>: 0 for one made before versions (the folder form without installed_version, or the older
    loose files + retail_moves.txt line), None when the mod is not installed at all."""
    mj = os.path.join(mods, man['folder'], 'mod.json')
    if os.path.exists(mj):
        try:
            return int(json.load(open(mj, encoding='utf-8')).get('installed_version', 0))
        except (ValueError, TypeError):
            return 0
    rt = os.path.join(mods, 'retail_moves.txt')
    if os.path.exists(rt) and any(l.replace('#off# ', '', 1).split()[:1] == [man['folder']] for l in open(rt, encoding='utf-8').read().splitlines()):
        return 0
    return None


def dlc_pending(mods, man):
    """The DLC files the patches can add an outfit model for that the player has in their DLC mod folder but that the install has no
    patched copy of yet (the DLC was installed after the moves)."""
    d = os.path.join(mods, 'dissidia-dlc', 'dlc')
    have = {x.lower() for x in os.listdir(d)} if os.path.isdir(d) else set()
    return [f for f in man.get('dlc_files', [])
            if os.path.basename(f['path']) in have and not os.path.exists(os.path.join(mods, man['folder'], 'install', f['path']))]


def find_d1_disc(near):
    """The Dissidia 1 (USA) image next to `near` (a disc image or folder the player picked earlier, e.g. their Dissidia 012 image), or
    in a folder below it (two levels: ROMs/PSP/Dissidia Final Fantasy (USA)/<image>.iso is a common layout), or ''."""
    if not near:
        return ''
    d = near if os.path.isdir(near) else os.path.dirname(near)
    if not d or not os.path.isdir(d):
        return ''
    cands, dirs = [], [(d, 0)]
    while dirs and len(cands) < 200:       # breadth first: the images in the folder itself are tried before those in its subfolders
        cur, depth = dirs.pop(0)
        try:
            ents = sorted(os.scandir(cur), key=lambda e: e.name.lower())
        except OSError:
            continue
        for e in ents:
            try:
                if e.is_file() and e.name.lower().endswith('.iso'):
                    cands.append(e.path)
                elif depth < 2 and e.is_dir(follow_symlinks=False) and not e.name.startswith('.'):
                    dirs.append((e.path, depth + 1))
            except OSError:
                continue
    for p in cands[:200]:
        try:
            if os.path.getsize(p) > 32768 and IsoPackage(p).disc_id()[0] == D1_DISC_ID:
                return p
        except (OSError, SystemExit, struct.error, KeyError, ValueError):
            continue
    return ''


def need_disc(have, latest, why):
    """The update cannot run without the disc: one line the setup reads (NEED_DISC d1_moves ...) to ask the player for it, then the reason."""
    print('NEED_DISC d1_moves have=%d latest=%d' % (have, latest), flush=True)
    raise SystemExit(why)


def cmd_install(a):
    """The installer's step: the mod folder mods/bartz-dff/{mod.json, install/...} from the shipped patches and the player's
    discs, checked byte for byte (SHA-256). Its files go to install/ (the Settings > Mods row is the folder's own switch); the
    new abilities go to install/abilities.add, the additions to main.bin / the ability names / the help pack that the game
    merges with those of the other mods at start (ability_add.py). An older install (loose files + retail_moves.txt) is
    converted: its loose files and root tables are removed. The online deltas (netpack.py) are made from the folder."""
    import netpack as npk
    import ability_add as aa
    man = json.load(open(os.path.join(PATCH_DIR, 'manifest.json'), encoding="utf-8"))
    if not a.d1 and not a.if_outdated:
        raise SystemExit('install: --d1 <Dissidia 1 disc image> is needed')
    if a.if_outdated:       # run by an app update: refresh an install made by an older release, leave a current (or missing) one alone
        have = installed_version(os.path.join(a.work, 'mods'), man)
        if have is None:
            print('Bartz\'s Dissidia 1 moves are not installed: nothing to update')
            return
        if have >= man.get('version', 1) and not dlc_pending(os.path.join(a.work, 'mods'), man):
            print('Bartz\'s Dissidia 1 moves are up to date (version %d)' % have)
            return
        if not a.d1:        # the disc the install was made from (recorded in its mod.json; the wizard's own copy of the path is dropped after a run)
            try:
                a.d1 = json.load(open(os.path.join(a.work, 'mods', man['folder'], 'mod.json'), encoding='utf-8')).get('source_disc', '')
            except (OSError, ValueError):
                a.d1 = ''
        if not a.d1 or not os.path.exists(a.d1):       # an older install never recorded its disc (or it moved): look next to the 012 one
            a.d1 = find_d1_disc(getattr(a, 'near', '')) or a.d1
        if getattr(a, 'check', False):   # only say whether the update can run by itself (the Android app asks for the disc when it cannot)
            if a.d1 and (os.path.exists(a.d1) or a.d1.startswith('fd:')):
                print('UPDATE_READY d1_moves have=%d latest=%d' % (have, man.get('version', 1)))
            else:
                print('NEED_DISC d1_moves have=%d latest=%d' % (have, man.get('version', 1)))
            return
        if not a.d1:
            need_disc(have, man.get('version', 1), 'Bartz\'s Dissidia 1 moves (version %d) have an update (version %d): the Dissidia 1 disc '
                      'image is needed again (pick it when the setup asks, or in Change extras)' % (have, man.get('version', 1)))
        if not os.path.exists(a.d1) and not a.d1.startswith('fd:'):
            need_disc(have, man.get('version', 1), 'Bartz\'s Dissidia 1 moves (version %d) have an update (version %d), but the Dissidia 1 '
                      'disc image %s is not there any more: pick it again when the setup asks, or in Change extras' % (have, man.get('version', 1), a.d1))
        print('updating Bartz\'s Dissidia 1 moves from version %d to %d%s' % (have, man.get('version', 1),
              ' (and the DLC outfit)' if have >= man.get('version', 1) else ''), flush=True)
    d12 = pe.Package(discdir.disc_dir(a.work))
    d1 = IsoPackage(a.d1)
    disc, title = d1.disc_id()        # Dissidia 012 has obj/p_fiv100.objx too: the disc's own id tells the games apart
    if disc != D1_DISC_ID:
        what = '%s (%s)' % (title or 'this disc', disc or 'no PARAM.SFO')
        if 'duodecim' in title.lower():
            raise SystemExit('%s is Dissidia 012, %s: the moves need the first Dissidia (USA, ULUS-10437)' % (a.d1, what))
        raise SystemExit('%s is %s, not Dissidia Final Fantasy (USA, ULUS-10437)' % (a.d1, what))
    if pe.package_crc('obj/p_fiv100.objx') not in d1.entries:
        raise SystemExit('%s is not a Dissidia Final Fantasy (2008) disc image' % a.d1)
    mods = os.path.join(a.work, 'mods')
    folder = os.path.join(mods, man['folder'])
    inst = os.path.join(folder, 'install')
    cache = {}
    print('PROGRESS 5', flush=True)
    outs = []
    for i, f in enumerate(man['files']):
        for spec, want in zip(f['sources'], f['sources_sha256']):
            got = npk.sha(sources([spec], d1, d12, cache))
            if got != want:
                raise SystemExit('%s differs from the one the patches were made from (%s): the moves need the USA '
                                 'releases of both games' % (spec, 'your Dissidia 012' if spec.startswith('012') else 'your Dissidia 1 disc'))
        out = npk.decode(open(os.path.join(PATCH_DIR, f['patch']), 'rb').read(), sources(f['sources'], d1, d12, cache))
        if len(out) != f['size'] or npk.sha(out) != f['sha256']:
            raise SystemExit('%s did not rebuild to the expected file' % f['path'])
        outs.append((f['path'], out))
        print('rebuilt %s' % f['path'])
        print('PROGRESS %d' % (10 + 50 * (i + 1) // len(man['files'])), flush=True)
    dlc_outs, dlc_note = [], ''
    dlc_dir = os.path.join(mods, 'dissidia-dlc', 'dlc')
    for f in man.get('dlc_files', []):      # the DLC outfit model: only when the player has that very DLC file (their own DLC mod folder)
        name = os.path.basename(f['path'])
        have = next((os.path.join(dlc_dir, x) for x in os.listdir(dlc_dir) if x.lower() == name), None) if os.path.isdir(dlc_dir) else None
        if have is None:
            dlc_note = 'the DLC outfit of Bartz is not installed (Settings > Mods > Install DLC), so the moves have no animations with it: run this update again after installing the DLC'
            continue
        DLC_SOURCES[name] = have
        if any(npk.sha(sources([x], d1, d12, cache)) != w for x, w in zip(f['sources'], f['sources_sha256'])):
            dlc_note = 'the DLC outfit of Bartz in your DLC (%s) is not the version these patches are made for: the moves will not show with that outfit' % name
            continue
        out = npk.decode(open(os.path.join(PATCH_DIR, f['patch']), 'rb').read(), sources(f['sources'], d1, d12, cache))
        if len(out) != f['size'] or npk.sha(out) != f['sha256']:
            dlc_note = '%s did not rebuild to the expected file' % f['path']
            continue
        dlc_outs.append((f['path'], out))
        print('rebuilt %s' % f['path'])
    helps = d1_help(d1)
    names = {}
    for k, e in man['move_names'].items():
        e = dict(e)
        cmd = e.pop('help_d1_cmd')
        e['help'] = helps.get(cmd, next(mv[4] for mv in MOVES if mv[0] == cmd))
        rm.expand_help(e['help'], '')
        names[k] = e
    # the additions: build the tables in a scratch mods dir (as the whole files used to be built) and diff them against retail
    scratch = os.path.join(mods, '.d1_scratch')
    shutil.rmtree(scratch, ignore_errors=True)
    os.makedirs(scratch)
    try:
        with open(os.path.join(scratch, 'extra_abilities.json'), 'w', encoding='utf-8') as fh:
            json.dump({man['code']: names}, fh, indent=2, ensure_ascii=False)
        open(os.path.join(scratch, 'roster.txt'), 'w', encoding='utf-8').close()       # (roster_mainbin would make up a character without one)
        print('PROGRESS 65', flush=True)
        if subprocess.call(PYEXE + [os.path.join(HERE, 'roster_mainbin.py'), discdir.disc_dir(a.work), scratch]):
            raise SystemExit('roster_mainbin.py failed')

        def mod_read(p):
            f_ = os.path.join(scratch, p)
            return open(f_, 'rb').read() if os.path.exists(f_) else d12.read(p)
        built = open(os.path.join(scratch, 'by_crc', '%08x.bin' % rm.MAIN_CRC), 'rb').read()
        txt = aa.diff(bytes(d12.read_crc(rm.MAIN_CRC)), built, d12.read, mod_read)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    print('PROGRESS 80', flush=True)
    old_on = convert_old_install(mods, man)
    enabled = old_on if old_on is not None else True
    mj_p = os.path.join(folder, 'mod.json')
    if old_on is None and os.path.exists(mj_p):          # re-run: keeps the switch where the player left it
        try:
            enabled = json.load(open(mj_p, encoding='utf-8')).get('enabled', True) is not False
        except ValueError:
            pass
    shutil.rmtree(inst, ignore_errors=True)
    for path, data in outs + dlc_outs:
        p = os.path.join(inst, path)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as fh:
            fh.write(data)
    with open(os.path.join(inst, aa.NAME), 'w', encoding='utf-8') as fh:
        fh.write(txt)
    with open(mj_p, 'w', encoding='utf-8') as fh:
        json.dump({'name': man['display'], 'display': man['display'], 'enabled': enabled, 'kind': 'retail',
                   'installed_version': man.get('version', 1),
                   **({'source_disc': os.path.abspath(a.d1)} if not a.d1.startswith('fd:') else {}),
                   'character': {'name': 'Bartz', 'code': man['code']}}, fh, indent=1)
        fh.write('\n')
    print('PROGRESS 90', flush=True)
    subprocess.call(PYEXE + [os.path.join(HERE, 'netpack.py'), 'deltas', mods, '--disc', discdir.disc_dir(a.work), '--files', inst])
    print('PROGRESS 100', flush=True)
    if dlc_note:
        print('NOTE: ' + dlc_note)
    print('Bartz\'s Dissidia 1 moves installed as the mod folder %s (Settings > Mods switches them)%s' % (
        folder, '; the older install was converted' if old_on is not None else ''))


def main(argv):
    if argv and argv[0] in ('install', 'patches'):
        ap = argparse.ArgumentParser(prog='d1_moves.py ' + argv[0])
        ap.add_argument('--d1', help='Dissidia Final Fantasy (2008) disc image (.iso); with install --if-outdated, the one the mod was installed from')
        if argv[0] == 'install':
            ap.add_argument('--work', required=True, help='the installed game folder (disc0/, mods/)')
            ap.add_argument('--near', default='', help='with --if-outdated: a disc image or folder to look next to for the Dissidia 1 disc when the install does not know it')
            ap.add_argument('--check', action='store_true', help='with --if-outdated: only print NEED_DISC / UPDATE_READY, change nothing')
            ap.add_argument('--if-outdated', action='store_true', help='only when the installed mod is older than the shipped patches (app updates)')
            cmd_install(ap.parse_args(argv[1:]))
        else:
            if not any(x == '--d1' for x in argv):
                ap.error('patches: --d1 is needed')
            ap.add_argument('--dlc4', help="the DLC outfit model's original (bddf3ffc.edat) the patch starts from; the built one is mods/bartz-dff/dlc/<name>")
            ap.add_argument('--mods', required=True, help='a mods dir with bartz-dff built in')
            ap.add_argument('--disc', required=True, help='its disc0 folder')
            cmd_patches(ap.parse_args(argv[1:]))
        return
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--d1', required=True, help='Dissidia Final Fantasy (2008) ISO')
    ap.add_argument('--iso012', required=True, help='Dissidia 012 ISO (the one your game was set up from)')
    ap.add_argument('--out', default=os.path.join(REPO, 'mods', 'bartz-dff'))
    ap.add_argument('--keep', action='store_true', help='keep the scratch folder')
    ap.add_argument('--dlc4', help="Bartz's DLC outfit model (the plain OMG file, e.g. bddf3ffc.edat of the US DLC): written, with the new animations, to <out>/dlc/")
    a = ap.parse_args(argv)
    if os.path.exists(a.out):
        raise SystemExit('%s exists: delete it first' % a.out)
    d1, d12 = IsoPackage(a.d1), IsoPackage(a.iso012)
    if not d1.entries or rm.MAIN_CRC not in d12.entries:
        raise SystemExit('not the expected discs')
    tmp = tempfile.mkdtemp(prefix='d1moves_')
    try:
        src, out = tmp + '/src', tmp + '/out'
        prepare(src, d1, d12, a.dlc4)
        js = os.path.join(HERE, 'd1_moves_studio.js')
        env = dict(os.environ)
        env.setdefault('NODE_PATH', os.path.join(HERE, 'node_modules'))
        r = subprocess.run(['node', js, os.path.join(REPO, 'studio', 'index.html'), src, os.path.abspath(a.iso012), out,
                            ','.join('%X' % mv[0] for mv in MOVES)], env=env, capture_output=True, text=True)
        log = r.stdout + r.stderr
        for line in log.splitlines():
            if 'TOAST' in line and 'retail characters' not in line or 'pageerror' in line:
                print(line.replace('[page] TOAST : ', '  '))
        if r.returncode or not os.path.exists(out + '/bartz/mod.json'):
            print(log[-3000:])
            raise SystemExit('the Move Studio step failed')
        finish(out + '/bartz', d1, d12)
        if a.dlc4:      # not a retail file: kept apart as the DLC outfit's model
            os.makedirs(out + '/bartz/dlc', exist_ok=True)
            shutil.move(out + '/bartz/models/p_fiv100_4p.gmo', out + '/bartz/dlc/' + os.path.basename(a.dlc4))
            mj = json.load(open(out + '/bartz/mod.json', encoding='utf-8'))
            mj['files'].pop('obj/p_fiv100_4p.gmo', None)
            json.dump(mj, open(out + '/bartz/mod.json', 'w', encoding='utf-8'), indent=1, ensure_ascii=False)
        shutil.copytree(out + '/bartz', a.out)
        print('wrote %s: start the game (run.sh builds it in), or charmod.py build' % a.out)
    finally:
        if a.keep:
            print('scratch kept in', tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    main(sys.argv[1:])

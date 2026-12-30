"""Build a 012 character mod from Dissidia NT: the character's NT model (body + extra parts) fitted onto the 012
character's skeleton and saved as a skin of a retail-kind mod folder, the face animation made for the NT eyelids, and
(optionally) the NT weapons. Everything is read from the player's own NT install; nothing of NT ships with the tools.

    python3 -m ntmod.build --nt "<...>/DISSIDIA FINAL FANTASY NT Free Edition" --mod <mods>/lightning-nt --recipe lightning

The mod folder holds the 012 models it changes (models/<name>.gmo, copied from the game by charmod) and gets
skins/<skin>/<model>.skin + skins/<skin>/hd/ (texture pack pictures); its mod.json is set to use the skin.

Mod folder form (since the 5 Dec mod-folder format): build into a source folder whose mod.json is "kind": "retail" with
"files" mapping each obj/p_<code>_{1p,1p_a,1p_w,2p,2p_a,3p,3p_a}.gmo to models/ (pristine copies from the disc; leave the
Manikin zako rigs out), then `CHARMOD_SRC=<mods> charmod.py --disc <disc0> package lightning-nt <out>` gives the
installable folder <out>/lightning-nt/{mod.json, install/obj/*.gmo, install/textures/*.png} (Settings > Mods row);
`--package <out> --disc <disc0>` does that after the build and adds the weapons' full-size pictures to install/textures/.
"""
import argparse
import json
import os
import re
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

from . import fit as F, prep, face  # noqa: E402
from .archive import NTArchive, gmpk_split  # noqa: E402
from . import g1m, g1t, layers  # noqa: E402
from .mesh import Mesh, from_world, to_world  # noqa: E402

# What every NT character shares (checked 10 Dec on 34 NT skeletons: the 21 core bones and the finger chains bone_27..57 have the
# same ids and parents in all of them; a few have one more finger bone). A character's recipe starts from this.
NT_RIG = {
    'renames': {'bone_2': 'Hips', 'bone_3': 'LeftUpLeg', 'bone_4': 'RightUpLeg', 'bone_5': 'LeftLeg', 'bone_6': 'RightLeg',
                'bone_7': 'LeftFoot', 'bone_8': 'RightFoot', 'bone_9': 'Spine', 'bone_10': 'Spine1', 'bone_11': 'Neck',
                'bone_12': 'Head', 'bone_13': 'LeftShoulder', 'bone_14': 'RightShoulder', 'bone_15': 'LeftArm',
                'bone_16': 'RightArm', 'bone_17': 'LeftForeArm', 'bone_18': 'RightForeArm', 'bone_19': 'LeftHand',
                'bone_20': 'RightHand', 'bone_23': 'LeftToeBase', 'bone_24': 'RightToeBase'},
    # canonical source bone -> fit name (the add-on's bone_map finds Spine / Chest as the first and last bones between
    # the hips and the neck)
    'canonical': {'Hips': 'Hips', 'Spine': 'Spine', 'Spine1': 'Chest', 'Neck': 'Neck', 'Head': 'Head',
                  **{s + r: s + r for s in ('Left', 'Right')
                     for r in ('Shoulder', 'Arm', 'ForeArm', 'Hand', 'UpLeg', 'Leg', 'Foot')}},
    # NT's finger chains onto 012's two finger bones (fing3b: the four fingers, bending at the knuckles; fing1a: the
    # thumb), so the animations close the hand round the weapon. Right hand's bones; the left's are found mirrored.
    'fingers': {'RightHand': {'r_fing1a': [52, 54, 56],
                              'r_fing3b': [28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48, 50]}},
}

# Lightning (NT p_tht100 -> 012 gst130).
LIGHTNING = {
    **NT_RIG,
    'name': 'Lightning',
    'retail_hands': False,                                    # her hands were fixed by hand before the retail-hand steps
    'package': 'character/p_tht100_1p1c/p_tht100_1p1c.gmpk',
    'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},           # G1Ms in the package, in file order (skeleton, body, p1, p2)
    'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},    # middle / end joints bent in the rest hand (_curl_fingers)
    # hair cards: NT draws them from both sides (its Zc / Zd passes); the back copies are drawn after everything else
    # (_eyelid_material)
    # All 25 cards (66,427 vertices in all): the 65,536-vertex "budget" of 25 Nov (a mirror match on the RP6 never built either
    # fighter) no longer holds on main (9 Dec: a mirror match of two 66,427-vertex fighters draws both on the RP6); the old cut to
    # cards 25..46 left holes at the back of the head.
    'double_sided': list(range(25, 50)),
    'drop': [18, 22, 24, 45],              # inside of the mouth, the eye overlay shells, a duplicate lash card
    'hair': {'texture': 25, 'tint': [0.68, 0.54, 0.48]},
    'face': {'texture': 21, 'part': 16,
             'keep': [(350, 230, 680, 380), (410, 420, 610, 580), (225, 290, 305, 390), (715, 290, 795, 390)]},
    'lashes': [39],
    'lids': {'caps': [21, 23], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
    'tags': {1: 'bone_401'},               # the sword holster
    'rebind': {1: {'case1': 0.35, 'l_femur': 0.65}},
    'cape': {'parts': [19], 'chain': ['mant_1d', 'mant_1c', 'mant_1b', 'mant_1a'], 'top': 0.15},
    # the installable mod (tools/nt_mod.py): its folder in <work>/mods, the 012 character, the retail models it changes
    'mod': {'folder': 'lightning-nt', 'code': 'gst130', 'display': 'Lightning: Dissidia NT model',
            'models': ['obj/p_gst130_1p.gmo', 'obj/p_gst130_1p_a.gmo', 'obj/p_gst130_1p_w.gmo', 'obj/p_gst130_2p.gmo',
                       'obj/p_gst130_2p_a.gmo', 'obj/p_gst130_3p.gmo', 'obj/p_gst130_3p_a.gmo']},
    'rig': 'models/p_gst130_1p.gmo',
    'tex': 4096,
    'skin': 'nt',
    # NT weapons: items (package -> G1M + its texture set), then what goes in each 012 slot, in order
    'weapons': {
        'items': {'sword': 'item/w_tht100_00.gmpk', 'odin_r': 'item/w_tht100_01.gmpk', 'odin_l': 'item/w_tht100_02.gmpk'},
        'slots': [('fit', 'wep0', 'sword'),                   # Blazefire Saber
                  ('copy', 'wep0', 'wep2', 'r_wep'),          # the same sword (the transforming one: all on the hand)
                  ('gun', 'wep0', 'wep1'),                    # gun form: NT has none; folded from the sword
                  ('fit', 'wep3', 'odin_r'), ('fit', 'wep4', 'odin_l'),   # Odin's blade, each hand
                  ('double', 'wep5', 'odin_r')],              # Odin's double blade
        'gun': None,                                          # fold found by a search against 012's gun
    },
}
# Cloud (NT p_sev100 -> 012 sev100). Written from `python -m ntmod.survey sev100` (10-11 Dec).
CLOUD = {
    **NT_RIG,
    'name': 'Cloud',
    'package': 'character/p_sev100_1p1c/p_sev100_1p1c.gmpk',
    'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},           # G1M 2: pauldron, belt, straps (G1M 3 is a variant of it)
    'grip': {'fingers': [30, 70, 50], 'thumb': [0, 40],      # a tight two-handed grip, like retail's fist (user: 0/55/35 looked loose)
             # each fitted to the idle alone: with the guard and EX grips in it the right hand's fingers went through the hilt
             'wrap': {h: {'axis': ((-0.5383, 1.0036, -0.0971), (0.0687, 0.0678, 0.9953)), 'radius': 0.019, 'firm': f, 'wep': 'r_wep', 'motions': {'_000A': 1}}
                      for h, f in (('LeftHand', True), ('RightHand', False))}},
    'double_sided': [20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 39, 43, 45, 48, 49, 50, 51],
    'drop': [18, 38, 40, 41, 42, 44, 46, 47],   # inside of the mouth, an eye overlay shell, exact copies of hair cards
    'hair': {'texture': 27, 'tint': [0.74, 0.65, 0.40]},
    'face': {'texture': 22, 'part': 15, 'keep': []},
    'lashes': [],                               # painted on the face
    'lids': {'caps': [19], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},   # one shell over both eyes
    'tags': {},
    'rebind': {},
    'cape': None,
    'scene_rides': {'shldarmor': ('chest', 'l_uparm', 'bone_300')},   # NT's pauldron goes half with the chest, half with the upper arm; on 012's collarbone it swung into his face
    'mod': {'folder': 'cloud-nt', 'code': 'sev100', 'display': 'Cloud: Dissidia NT model',
            'models': ['obj/p_sev100_1p.gmo', 'obj/p_sev100_1p_a.gmo', 'obj/p_sev100_1p_w.gmo', 'obj/p_sev100_2p.gmo',
                       'obj/p_sev100_2p_a.gmo', 'obj/p_sev100_3p.gmo', 'obj/p_sev100_3p_a.gmo']},
    'rig': 'models/p_sev100_1p.gmo',
    'tex': 4096,
    'skin': 'nt',
    'weapons': {
        'items': {'sword': 'item/w_sev100_00.gmpk', 'ultima': 'item/w_sev100_00_3p1c.gmpk'},   # wep1: his EX sword
        'slots': [('fit', 'wep0', 'sword'), ('fit', 'wep1', 'ultima')],
        'one_sheet': True,
        'costumes': {'2p': {'items': {'sword': 'item/w_sev100_00_ex2p1c.gmpk', 'ultima': 'item/w_sev100_00_ex2p1c.gmpk'}}},   # Advent Children: the fusion swords
    },
}
SQUALL = {
    **NT_RIG,
    'name': 'Squall',
    'package': 'character/p_eht100_1p1c/p_eht100_1p1c.gmpk',
    'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},
    'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
    # hair cards (texture 21); the collar / jacket fur (14, 28, 34: hair shader, texture 16) stays one-sided (~100k triangles)
    'double_sided': [35, 36, 37, 38, 39, 40, 41, 42, 43, 45, 47, 51],
    'drop': [25, 44, 46, 48, 49, 50, 200],     # a shell inside the head, exact copies
    'hair': {'texture': 21, 'tint': [0.22, 0.165, 0.14]},   # dark brown (0.48 0.37 0.31 came out pink, 0.34 0.25 0.19 orange)
    'face': {'texture': 16, 'part': 23, 'keep': []},
    'lashes': [],
    'lids': {'caps': [30, 32], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
    'tags': {},
    'rebind': {},
    'cape': None,
    'mod': {'folder': 'squall-nt', 'code': 'eht100', 'display': 'Squall: Dissidia NT model',
            'models': ['obj/p_eht100_1p.gmo', 'obj/p_eht100_1p_a.gmo', 'obj/p_eht100_1p_w.gmo', 'obj/p_eht100_2p.gmo',
                       'obj/p_eht100_2p_a.gmo', 'obj/p_eht100_3p.gmo', 'obj/p_eht100_3p_a.gmo']},
    'rig': 'models/p_eht100_1p.gmo',
    # the 2nd costume (SeeD uniform) model has no face sheet (_01a), so no NT body of its own: the main build in its place
    'same_model': {'obj/p_eht100_2p.gmo': 'obj/p_eht100_1p.gmo', 'obj/p_eht100_2p_a.gmo': 'obj/p_eht100_1p_a.gmo'},
    'tex': 4096,
    'skin': 'nt',
    'weapons': {
        'items': {'revolver': 'item/w_eht100_00.gmpk'},
        'slots': [('fit', 'wep0', 'revolver')],   # wep1 is his EX gunblade (Lion Heart): NT has none, retail's stays
    },
}
RECIPES = {'lightning': LIGHTNING, 'cloud': CLOUD, 'squall': SQUALL}
from .cast import CAST as _CAST, look_defaults as _look
for _r in RECIPES.values():
    _look(_r)
del _r   # the rest of the 012 cast (survey drafts, tuned in ntmod/cast.py); key = the mod folder without -nt
for _c, _r in _CAST.items():
    RECIPES[_r['mod']['folder'][:-3]] = {**NT_RIG, **_r}
from .cast import resolve_costumes as _costumes
for _r in RECIPES.values():
    _costumes(_r)               # each 012 costume's own NT outfit (cast.COSTUMES), NT's EX forms (cast.EX_OUTFITS)

LID_TEX = (512, 256)
RECT = {1: (0, 0, 256, face.LID), 2: (256, 0, 256, face.LID)}   # face-animation target: eyelid rows per eye
LASH = {2 * k + e: (256 * (e - 1), y, 256, h) for k, (y, h) in enumerate(face.LASHES) for e in (1, 2)}   # lashes: 1, 2 open; 3, 4 half shut; 5, 6 shut
LID_SLOT = 2                                                   # the face animation's marker draw, before the copies it picks
# (the lids themselves: _eyelid_material)                                                 # their draws' place in the body (_eyelid_material)


def log(msg):
    print('[ntmod] ' + msg, flush=True)


def _rig_frame(rig_bytes):
    """the rig's bone names and world head positions (G) / GMO-space bind positions (J)"""
    from .body import Character, bind_worlds, normalised
    ch = Character.load(rig_bytes)
    names = [b.name for b in ch.bones]
    worlds = [normalised(m) for m in bind_worlds(ch)]
    gmo_pos = {n: worlds[i][:3, 3].copy() for i, n in enumerate(names)}
    return names, gmo_pos


WEAR = 1000     # a worn item's part and texture numbers: 1000 x its place in the list (from 1) + its own
COIL = 90       # ... and the wound item's place (coil.py)


def _wear(nt, paths, sk, ren):
    """NT items made on the hands' own finger rig (Tifa's gloves: a pair, 012's wep0 holds both hands too) as parts of
    the body: each vertex moved by its bones from the item's rest pose (hands at the origin) to the body's, on the body's
    bones, so the fit and the grip take them with the hands. A (path, body bone) entry is an item made at the origin of
    that bone, rigid on it (Kefka's plume on his head). -> (meshes, {place: texture set})"""
    at = {b.name: b for b in sk.bones}
    # item bone -> body bone: hands 3 / 4, fingers 5-36, forearm twists 37 / 38 (same offsets from the hand in both)
    to = {'bone_3': 'bone_19', 'bone_4': 'bone_20', 'bone_37': 'bone_308', 'bone_38': 'bone_309',
          **{'bone_%d' % k: 'bone_%d' % (k + 20) for k in range(5, 37)}}
    out, tex = [], {}
    for n, path in enumerate(paths, 1):
        path, on = path if isinstance(path, tuple) else (path, None)
        pkg = gmpk_split(nt.read(path))
        model = g1m.Model(next(b for k, b in pkg if k == 'g1m'))
        tex[n] = next(b for k, b in pkg if k == 'g1t')
        X = {b.name: at[to[b.name]].matrix() @ np.linalg.inv(b.matrix()) for b in model.skeleton.bones if b.name in to}
        if on:
            X = {b.name: at[on].matrix() for b in model.skeleton.bones}
        for m in prep.part_meshes(model, None, WEAR * n):
            P = np.c_[from_world(m.co), np.ones(len(m))]
            lost = set().union(*m.weights) - set(X)
            assert not lost, '%s: not a hand rig (bones %s)' % (path, sorted(lost))
            m.co = to_world(np.array([sum(x * (X[b] @ p)[:3] for b, x in w.items()) / sum(w.values()) for p, w in zip(P, m.weights)]))
            m.weights = [{ren.get(on, on): 1.0} if on else {ren.get(to[b], to[b]): x for b, x in w.items()} for w in m.weights]
            m.images = [WEAR * n + m.images[0]]
            m.maps = {k: WEAR * n + t for k, t in m.maps.items()}
            out.append(m)
        log('worn: %s, %d vertices' % (path, sum(len(m) for m in out)))
    return out, tex


def _colours(nt, variant, package, g1ms, sk):
    """another colour set of an outfit (variant '1p2c'): its pictures under the outfit's own numbers. NT gives both the same
    parts, but often numbers the pictures anew -> decode"""
    name = '_'.join(package.split('/')[-1][:-5].split('_')[:-1] + [variant])
    pkg = gmpk_split(nt.read('character/%s/%s.gmpk' % (name, name)))
    tex = next(b for k, b in pkg if k == 'g1t')
    sk2 = g1m.Skeleton.from_g1m([b for k, b in pkg if k == 'g1m'][0])
    to = {}
    for a, b in list(zip(g1ms, [b for k, b in pkg if k == 'g1m']))[1:]:
        A, Bp = (prep.part_meshes(g1m.Model(x, s), None) for x, s in ((a, sk), (b, sk2)))
        assert [m.attrs['part'][0] for m in A] == [m.attrs['part'][0] for m in Bp], '%s: not the parts of %s' % (name, package)
        for x, y in zip(A, Bp):
            to[x.images[0]] = y.images[0]
            to.update({t: y.maps[k] for k, t in x.maps.items() if k in y.maps})
    return lambda i: g1t.decode(tex, to[i])


def fit_body(nt, recipe, rig_bytes, tex_size=None):
    """-> (Mesh in world on the rig's bones with [eyelid picture, atlas], lid pictures, lash strip, report)"""
    t0 = time.time()
    tex_size = tex_size or recipe['tex']
    pkg = gmpk_split(nt.read(recipe['package']))
    g1ms = [b for k, b in pkg if k == 'g1m']
    g1ts = [b for k, b in pkg if k == 'g1t']
    sk = g1m.Skeleton.from_g1m(g1ms[recipe['g1m']['skeleton']])
    ren = recipe['renames']
    # each G1M's own layer bones (NT's cloth bones), numbered from 0 in every G1M: named apart, and kept with their parents,
    # or what hangs on them counts as the hips' (Tifa's bangs, Yuna's ribbons, Bartz's beads, Zidane's straps)
    layer = []

    def load(k):
        m_ = g1m.Model(g1ms[k], sk)
        for b in m_.skeleton.bones[len(sk.bones):]:
            b.name = 'g%d_%s' % (k, b.name)
        layer.extend((b, m_.skeleton.bones[b.parent] if b.parent >= 0 else None) for b in m_.skeleton.bones[len(sk.bones):])
        return m_
    body = load(recipe['g1m']['body'])
    meshes = prep.part_meshes(body, None, 0, recipe['drop'], ren)
    meshes += _mouth_inside(nt, recipe, sk, ren, body)
    extra = recipe['g1m']['extra']
    if os.environ.get('NTMOD_G1M_EXTRA') is not None:          # debug: try another outfit set (G1Ms "2", "3", "2,3", "")
        extra = [int(x) for x in os.environ['NTMOD_G1M_EXTRA'].split(',') if x.strip()]
        log('G1M extra overridden: %s' % extra)
    for k, e in enumerate(extra):
        meshes += prep.part_meshes(load(e), None, 100 * (k + 1), (), ren)
    if os.environ.get('NTMOD_HIDE'):                           # debug: leave parts out, any G1M ("108,4"), to find a piece
        hide = {int(x) for x in os.environ['NTMOD_HIDE'].split(',') if x.strip()}
        meshes = [m for m in meshes if m.attrs['part'][0] not in hide]
        log('parts left out: %s' % sorted(hide))
    # pictures
    tex = g1ts[0]
    own = lambda i: g1t.decode(tex, i)
    if recipe.get('colours'):
        own = _colours(nt, recipe['colours'], recipe['package'], g1ms, sk)
    decode = own
    if recipe.get('wear'):
        worn, wtex = _wear(nt, recipe['wear'], sk, ren)
        meshes += worn
        decode = lambda i: g1t.decode(wtex[i // WEAR], i % WEAR) if i >= WEAR else own(i)
    if recipe.get('coil'):
        from . import coil
        wound, ctex = coil.add(nt, recipe['coil'], sk, meshes, gmpk_split, WEAR * COIL, log)
        meshes += wound
        body_tex = decode
        decode = lambda i: g1t.decode(ctex, i % WEAR) if i // WEAR == COIL else body_tex(i)
    log('%d parts, %d triangles (%.1f s)' % (len(meshes), sum(len(m.tri) for m in meshes), time.time() - t0))
    ids = prep.tex_ids(meshes)
    pics = {i: decode(i) for i in ids}
    if recipe.get('hue'):                                      # ((from, to) degrees, new hue, picture numbers or None): one colour turned into another
        span, to, only = recipe['hue']
        base = {m.images[0] for m in meshes} if only is None else set(only)
        pics = {i: prep.turn_hue(p, span, to) if i in base and i // WEAR != COIL else p for i, p in pics.items()}
    if os.environ.get('NTMOD_PARTS_DEBUG'):                    # debug: each part's shader, texture, and how much of it is see-through
        for m in meshes:
            t = m.images[0]
            a_ = pics[t][..., 3] if t in pics and pics[t].shape[-1] == 4 else None
            log('  part %d: shader %s, texture %s, alpha<128 %.0f%%%s' % (m.attrs['part'][0], getattr(m, 'shader', ''), t,
                100 * float((a_ < 128).mean()) if a_ is not None else -1, ', cloth' if getattr(m, 'cloth', False) else ''))
    live = bool(recipe.get('lighting'))                      # native build: NT's normal / metal maps go to the live lighting
    maps_of = {m.images[0]: m.maps for m in meshes if live and getattr(m, 'maps', None)}
    if live:                                                 # the relief is lit live (bump), so not painted in as well
        recipe = {**recipe, 'relief': 0.0}
    if recipe.get('ao', 0) or recipe.get('metal', 0) or recipe.get('relief', 0):
        prep.bake_maps(meshes, pics, decode, recipe.get('ao', 0), recipe.get('metal', 0),
                       recipe.get('relief', 0), log=log)
    if recipe.get('skin_gain', 1.0) != 1.0:
        prep.skin_gain(meshes, pics, recipe['skin_gain'], log=log)
    for t, g in (recipe.get('tex_gain') or {}).items():   # a texture NT's shading lifts a lot (Kain's near-black suit: iridescence)
        pics[t] = prep.brighten(pics[t], g)
        log('texture %d x%.2f' % (t, g))
    hair, fc = recipe['hair'], recipe['face']
    has_hair = hair.get('texture') is not None and hair['texture'] in pics   # (helmets, armour: Garland, Exdeath ... have no hair)
    if has_hair:
        pics[hair['texture']], gain = prep.hair_tint(pics[hair['texture']], hair['tint'])
    cards = recipe.get('cards') or {}                        # other hair-card textures (Jecht's beard): texture -> tint
    for t, rgb in cards.items():
        if rgb is not None:                                  # (None: cards that keep their colours, Kefka's plume)
            pics[t], _ = prep.hair_tint(pics[t], rgb)
    for m in meshes:                                         # textures whose alpha is their shape (CoD's body markings: drawn
        if m.images[0] in (recipe.get('cutout') or ()):      # opaque, their grey ground lay in blocks over her skin)
            m.cutout = [True]
    for m in meshes:
        if (has_hair and m.images[0] == hair['texture']) or m.images[0] in cards:
            m.cutout = [True]
            m.attr('hair')[:] = 1                            # hair cards: drawn after the opaque body (_eyelid_material)
    if not recipe['lashes']:
        recipe = {**recipe, 'lashes': _find_lashes(meshes, recipe, pics)}
    lash_meshes = [m for m in meshes if m.attrs['part'][0] in recipe['lashes']]
    prep.resolve_pictures(meshes, pics)
    strip = prep.lashes(meshes, set(recipe['lashes'])) if lash_meshes else None   # no lash cards: lashes painted on the face
    if has_hair and fc.get('texture') in pics:
        face_pic = prep.scalp(pics[fc['texture']], pics[hair['texture']], fc['keep'])
        for m in meshes:                                     # the face's meshes show the baked picture
            if m.images[0] is pics[fc['texture']]:
                m.images = [face_pic]
    extra = None
    if maps_of:
        extra = {}
        for t, mp in maps_of.items():
            if t in pics:
                e = prep.material_pic(mp, decode, pics[t].shape[:2])
                if e is not None:
                    extra[id(pics[t])] = e
        if has_hair and fc.get('texture') in pics and id(pics[fc['texture']]) in extra:
            extra[id(face_pic)] = extra[id(pics[fc['texture']])]
    prep.tag(meshes, recipe['tags'])
    ds = set(recipe.get('double_sided', ()))
    n_ds = sum(m.double_sided(np.ones(len(m), bool), tag='back', skip=m.has_back()) for m in meshes   # (NT's lash cards have their backs already)
               if m.attrs['part'][0] in ds)
    if n_ds:
        log('double-sided: %d triangles' % n_ds)
    lc = recipe['lids']
    lid_pics = prep.lids(meshes, lc['caps'], fc['part'], log=log)
    if lash_meshes:
        prep.close_lashes(meshes, lid_pics, log=log)
    _mouth_copies(nt, recipe, sk, ren, meshes)
    # faces, eyes, lids and skin stay on the body bones: NT's own face bones (eyes, mouth) made the loose-bone pass put
    # them on retail's hair bones, and they swung with the hair (CoD's and the Emperor's faces stretched)
    faces = {fc['part'], *lc['caps']}
    fm = [m for m in meshes if m.attrs['part'][0] == fc['part']]
    near_face = None
    if fm:                                                     # (lashes in the hair mesh: CoD's swung out of her eyes; see _loose_weights)
        from scipy.spatial import cKDTree
        allco = np.concatenate([m.co for m in meshes])
        near_face = cKDTree(np.concatenate([m.co for m in fm])).query(allco)[0] < 0.01 * float(np.ptp(allco, 0).max())
    fixed = np.concatenate([np.full(len(m.co), bool(getattr(m, 'skin', False)) or m.attrs['part'][0] in faces) for m in meshes])
    cl_parts = set(recipe.get('cloth') or ())                 # recipe `cloth`: parts NT swings on its own bones but does not flag
    cloth = np.concatenate([np.full(len(m.co), bool(getattr(m, 'cloth', False)) or m.attrs['part'][0] in cl_parts) for m in meshes])
    log('face and skin kept off the loose bones: %d vertices (parts %s)' % (fixed.sum(), sorted({int(m.attrs['part'][0]) for m in meshes if getattr(m, 'skin', False) or m.attrs['part'][0] in faces})))
    src = Mesh.join(meshes)
    log('source: %d vertices, %d triangles, %d pictures (%.1f s)' % (len(src), len(src.tri), len(src.images), time.time() - t0))
    contacts, still = None, np.zeros(len(src), bool)
    if not os.environ.get('NTMOD_NO_LAYERS'):
        still = np.isin(src.attrs['part'], list(faces))
        for a in ('lash', 'lid', 'hair', 'mouth', 'brow'):
            if a in src.attrs:
                still |= np.asarray(src.attrs[a]).reshape(len(still), -1).any(1)
        contacts = layers.cover(src, still)
    # skeleton frames
    names, gmo_pos = _rig_frame(rig_bytes)
    G = lambda n: to_world(gmo_pos[n])
    canon = {k: v for k, v in recipe['canonical'].items()}
    canon.update(_finger_bones(sk, ren, recipe.get('fingers', {})))
    src_pos = {ren.get(b.name, b.name): to_world(b.abs_pos) for b in sk.bones}
    parent_of = {ren.get(b.name, b.name): (ren.get(sk.bones[b.parent].name, sk.bones[b.parent].name) if b.parent >= 0 else None)
                 for b in sk.bones}
    for b, par in layer:
        src_pos[b.name] = to_world(b.abs_pos)
        parent_of[b.name] = ren.get(par.name, par.name) if par is not None else None
    inv = {v: k for k, v in canon.items()}                    # fit name -> source bone
    P0 = lambda n: src_pos[inv[n]]
    T = F.facing_and_size(P0, G)
    src.co = src.co @ T[:3, :3].T + T[:3, 3]
    P = lambda n: T[:3, :3] @ src_pos[inv[n]] + T[:3, 3]
    # recipe `carry` (NT bone -> canonical bone): moved by that bone's map (Golbez's pads hang on NT's chest bone: carried
    # with the spine they sat high over his arms, which go with retail's shoulders)
    cw = F.canonical_weights(src.weights, parent_of, {**canon, **(recipe.get('carry') or {})})
    rh = recipe.get('retail_hands', True)                     # False: the hands as fitted before (Lightning's, approved)
    maps = F.build_maps(P, G, _hand_points(sk, ren, canon, T) if rh else None, log=log, girth=recipe.get('girth'))
    grip = recipe.get('grip')
    held = _held_hands(rig_bytes, grip) if grip else set()
    fit_grip = bool(grip) and rh and grip.get('fit', True) and not os.environ.get('NTMOD_NO_GRIP_FIT')
    if grip and not fit_grip:                                  # the older guess: fixed bends (_grip_to_retail fits them)
        _curl_fingers(src, sk, ren, canon, T, grip, held, log=log, bone_palm=rh)
    sw0 = src.weights                                          # the source's own bones: what NT itself swings
    co, gw = F.carry(src.co, cw, maps)
    if recipe.get('chest_fit'):
        _shoulder_lift(co, cw, maps, P, G, log)
    repose_w = {}
    if recipe.get('repose'):
        co, repose_w = _repose(co, sw0, gw, recipe['repose'], src_pos, T, parent_of, canon, maps, G, rig_bytes, log)
    src.co, src.weights = co, gw
    # joints in the armature (GMO) space
    gco = from_world(co)
    # both hands copy retail's pose: the empty one rests as retail's does (curling it by a guess made a fist of it)
    fitted, grip_rig = _grip_to_retail(gco, sw0, sk, ren, canon, T, maps, grip, ('LeftHand', 'RightHand'), rig_bytes, log) if fit_grip else (set(), {})
    if rh:
        _thumbs_to_retail(gco, src.weights, rig_bytes, gmo_pos, log, skip=fitted)
    src.co = to_world(gco)
    used = set().union(*gw)
    F.joints(gco, src.weights, lambda n: gmo_pos[n], lambda *b: all(x in used for x in b), hard=recipe.get('hard_wrist', False), tri=src.tri)
    if recipe.get('shoulders'):
        rco, rw = _retail_body(rig_bytes)
        log('shoulders: %d vertices as retail skins them' % sum(F.shoulders(gco, src.weights, lambda n: gmo_pos[n], q, rco, rw) for q in 'lr'))
    _hand_check(gco, src.weights, rig_bytes, gmo_pos, log)
    if recipe.get('loose', True):
        _loose_weights(src, gco, sw0, set(canon), rig_bytes, gmo_pos, log, fixed=fixed, near_face=near_face, cloth=cloth,
                       anchor=_anchors(sw0, set(canon), parent_of, canon),
                       anchor_parts=recipe.get('anchor'), loose_from=recipe.get('loose_from', ()), smooth=recipe.get('cloth_smooth') or 4,
                       swing=np.isin(src.attrs['part'], list(recipe.get('swing') or ())),
                       chain=recipe.get('chain', True) and not os.environ.get('NTMOD_NO_CHAIN'))
    if recipe.get('bone_map'):
        _bone_map(gco, src.weights, sw0, recipe['bone_map'], parent_of, gmo_pos, log)
        src.co = to_world(gco)
    if recipe.get('bind'):
        _bind(gco, src.weights, sw0, recipe['bind'], src_pos, T, parent_of, canon, maps, src.tri, log)
        src.co = to_world(gco)
    if recipe.get('retail_skin'):
        _retail_skin(gco, src.weights, src.attrs['part'], recipe['retail_skin'], rig_bytes, log)
    if recipe.get('skirt'):
        from . import motion
        rch, rco, rtri, rb, rw, _p = motion.load(rig_bytes)
        rn = [b.name for b in rch.bones]
        _skirt(gco, src.weights, src.attrs['part'], recipe['skirt'],
               (rco, rtri, [{rn[b]: float(x) for b, x in zip(bb, ww) if x > 1e-4} for bb, ww in zip(rb, rw)]), log, gmo_pos)
        _dye(gco, src.tri, src.uv, src.mat, src.weights, src.attrs['part'], recipe['skirt'], log)
        src.co = to_world(gco)
    if recipe.get('hang'):
        _hang(gco, src.weights, sw0, src.attrs['part'], recipe['hang'], rig_bytes, gmo_pos, log)
        src.co = to_world(gco)
    _whole_capes(gco, src.weights, src.attrs['part'], log)
    if recipe.get('straight'):
        _hang_straight(gco, src.attrs['part'], recipe['straight'], log)
        src.co = to_world(gco)
    if recipe.get('wrap'):
        _wrap(gco, src.weights, src.attrs['part'], recipe['wrap'], rig_bytes, gmo_pos, log)
        src.co = to_world(gco)
    hold = np.isin(src.attrs['part'], list(recipe.get('pin') or {}))   # what mend and settle must not bend
    if recipe.get('rigid'):
        hold[_rigid(src.weights, gco, src.tri, src.attrs['part'], recipe['rigid'], log)] = True
    if recipe.get('attach'):
        _attach(gco, src.weights, src.attrs['part'], recipe['attach'], log)
        src.co = to_world(gco)
    for k, w in repose_w.items():                              # (the reposed chains' own weights win: _repose)
        src.weights[k] = w
    if os.environ.get('NTMOD_FIT_DUMP'):  # debug: each fit's body and the retail one (GMO space), for a plot (the 1st fit to the path, then .1, .2 ...)
        dump = os.environ['NTMOD_FIT_DUMP']
        k_dump = 0
        while os.path.exists(dump if k_dump == 0 else '%s.%d.npz' % (dump[:-4], k_dump)):
            k_dump += 1
        from .weapons import rig_parts
        rp, _ = rig_parts(rig_bytes, lambda nm: True)
        R = np.concatenate([p[1] for p in rp.values()])
        RW = sum((p[2] for p in rp.values()), [])
        top = lambda W: [max(w, key=w.get) if w else '' for w in W]
        np.savez(dump if k_dump == 0 else '%s.%d.npz' % (dump[:-4], k_dump), pkg=recipe['package'], nt=gco, ntb=top(src.weights), nts=top(sw0), part=src.attrs['part'], rt=R, rtb=top(RW),
                 bones=list(gmo_pos), pos=np.asarray([gmo_pos[k] for k in gmo_pos], float), nj=list(src_pos), njpar=[parent_of.get(b) or '' for b in src_pos],
                 njp=from_world(np.asarray([_joint(b, src_pos, T, parent_of, canon, maps) for b in src_pos])), sw=np.array(sw0, dtype=object),
                 w=np.array(src.weights, dtype=object), rw=np.array(RW, dtype=object), tri=src.tri)
        if os.environ.get('NTMOD_FIT_ONLY'):
            raise SystemExit('fit dumped')
    log('fitted onto the game skeleton (%.1f s)' % (time.time() - t0))
    solid = ~np.array(src.cutout, bool)[src.mat]
    F.atlas(src, tex_size, extra, max(512, tex_size // 2))  # material map at half size: NT's maps are soft
    log('%dx%d texture (%.1f s)' % (tex_size, tex_size, time.time() - t0))
    if recipe.get('cape') and recipe['cape'].get('chain'):   # (a survey draft's cape with no chain yet: the part keeps its own weights)
        _cape(src, recipe['cape'])
    for k, ws in recipe['rebind'].items():
        sel = np.nonzero(src.attrs['tag'] == k)[0]
        for i in sel:
            src.weights[i] = dict(ws)
        log('rebind: %d vertices -> %s' % (len(sel), ws))
    for k, ws in (recipe.get('pin') or {}).items():    # a part as a whole onto game bones (a hair tail the fit spread over the hand)
        sel = np.nonzero(src.attrs['part'] == k)[0]
        for i in sel:
            src.weights[i] = dict(ws)
        log('pin: part %d (%d vertices) -> %s' % (k, len(sel), ws))
    for k, on in (recipe.get('ride') or {}).items():
        _ride(src.co, src.tri, src.weights, src.attrs['part'], k, on, log)
    from .body import Character
    from .motion import lean, mend, weld
    ch, swings = Character.load(rig_bytes), lambda b: _loose_bone(b) and _loose_bone(re.sub('_c$', '', b))
    if not os.environ.get('NTMOD_NO_MEND'):
        src.co = to_world(lean(rig_bytes, from_world(np.asarray(src.co, float)), src.weights, recipe.get('lean', ('mant',)), log))
        mend(ch, from_world(np.asarray(src.co, float)), np.asarray(src.tri), src.weights, swings, log, hold=hold)
    if contacts:
        layers.settle(ch, from_world(np.asarray(src.co, float)), np.asarray(src.tri), src.weights, contacts,
                      still | hold, swings, log)
    weld(from_world(np.asarray(src.co, float)), np.asarray(src.tri), src.weights, still, hold, log)
    _tuck(from_world(np.asarray(src.co, float)), np.asarray(src.tri), src.weights, np.asarray(gmo_pos['neck'], float), np.asarray(gmo_pos['head'], float), log)
    for k, on in (recipe.get('ride') or {}).items():        # again: what they ride on changed (the Ninja's fringe floated off)
        _ride(src.co, src.tri, src.weights, src.attrs['part'], k, on, log)
    if os.environ.get('NTMOD_FIT_DUMP'):  # debug: the finished weights beside the dump above
        np.savez(('%s' if k_dump == 0 else '%s.' + str(k_dump)) % os.environ['NTMOD_FIT_DUMP'][:-4] + '.end.npz', co=from_world(np.asarray(src.co, float)), w=np.array(src.weights, dtype=object),
                 tri=src.tri, part=src.attrs['part'])
    _eyelid_material(src)
    # NT draws them twice itself (Garland's body), or two outfit sets share them (`extra` 2 and 3: the Emperor, Gabranth)
    log('repeated triangles left out: %d of %d' % (src.drop_repeats(solid), len(solid)))
    if recipe.get('covered'):
        _covered(src, recipe['covered'], log)
    if recipe.get('plug'):
        _plug(src, recipe['plug'], log)
    return src, lid_pics, strip, {'gain': gain.tolist() if has_hair else None, 'grip': grip_rig}


def _covered(m, spec, log):
    """skin that clothes always cover, and that came through them in a crouch, is not drawn. spec: {part: (bone, height)}:
    the part's triangles above that height in the bind pose with the bone in every corner"""
    y = from_world(m.co)[:, 1]
    gone = np.zeros(len(m.tri), bool)
    for part, (bone, low) in spec.items():
        k = (m.attrs['part'] == part) & (y > low) & np.array([bone in w for w in m.weights])
        gone |= k[m.tri].all(1)
    m.tri, m.uv, m.mat = m.tri[~gone], m.uv[~gone], m.mat[~gone]
    log('covered skin: %d triangles not drawn' % gone.sum())


def _plug(m, spec, log):
    """lids on open rims: NT's armour is hollow shells pushed into each other, a raised arm pulls them apart, and the game
    draws no inner faces, so one saw through the body. spec: [(part, height of the rim's middle in the bind pose)]"""
    co, part = from_world(m.co), np.asarray(m.attrs['part'])
    _, inv = np.unique(np.round(co * 2e4).astype(np.int64), axis=0, return_inverse=True)
    inv = inv.ravel()
    tri, uv, mat, new = [], [], [], []
    for p, height in spec:
        ts = np.flatnonzero(part[m.tri[:, 0]] == p)
        edge = {}                                            # (from, to) places -> (triangle, corner)
        for t in ts:
            a = inv[m.tri[t]]
            for k in range(3):
                edge[a[k], a[(k + 1) % 3]] = (t, k)
        rim = {a: (b, at) for (a, b), at in edge.items() if (b, a) not in edge}
        n = 0
        while rim:
            a, (b, at) = rim.popitem()
            loop = [at]
            while b in rim:
                b, at = rim.pop(b)
                loop.append(at)
            c = np.array([m.tri[t, k] for t, k in loop])
            if b != a or len(c) < 8 or abs(co[c, 1].mean() - height) > 0.03 or np.linalg.norm(np.ptp(co[c], axis=0)) < 0.3:
                continue
            w = {}
            for i in c:
                for bone, x in m.weights[i].items():
                    w[bone] = w.get(bone, 0) + x
            w = dict(sorted(w.items(), key=lambda q: -q[1])[:4])
            mid = len(m.co) + len(new)
            new.append((m.co[c].mean(0), {bone: x / sum(w.values()) for bone, x in w.items()}, c[0]))
            pic = m.images[0]
            q = np.array([m.uv[t, k] for t, k in loop])
            at = np.clip(np.c_[1 - q[:, 1], q[:, 0]] * pic.shape[:2], 0, np.array(pic.shape[:2]) - 1).astype(int)
            dark = q[pic[at[:, 0], at[:, 1], :3].astype(int).sum(1).argmin()]     # the rim's darkest colour, all over: as shadow
            for t, k in loop:                                # the surface goes on over the rim: the same way round
                tri.append((m.tri[t, (k + 1) % 3], m.tri[t, k], mid)); uv.append((dark, dark, dark)); mat.append(m.mat[t])
            n += 1
        if n != 1:
            raise ValueError('plug: %d open rims of part %d at height %.2f' % (n, p, height))
    m.co = np.concatenate([m.co, [q[0] for q in new]])
    m.weights = list(m.weights) + [q[1] for q in new]
    m.attrs = {k: np.concatenate([v, v[[q[2] for q in new]]]) for k, v in m.attrs.items()}
    m.tri, m.uv, m.mat = np.concatenate([m.tri, tri]), np.concatenate([m.uv, uv]), np.concatenate([m.mat, mat])
    log('plug: %d rims closed with %d triangles' % (len(new), len(tri)))


def _islands(tri, n):
    """the connected piece (shared vertices) of each triangle -> (len(tri),) labels"""
    parent = np.arange(n)

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    for a_, b_, c_ in tri:
        ra, rb, rc = root(a_), root(b_), root(c_)
        parent[rb] = ra
        parent[root(rc)] = ra
    return np.array([root(t[0]) for t in tri])


def _lash_pairs(m, lo, hi, w):
    """the islands of the mesh that lie across an eye like an upper lash strip (caps' box lo..hi, one cap `w` wide) and have a
    mirror image on the other eye, however far out they reach (Kefka's, Cloud's, Kuja's; a strand of hair has no twin)"""
    isl = _islands(m.tri, len(m.co))
    ids, at = np.unique(isl, return_inverse=True)
    t = m.co[m.tri]
    a, b = np.full((len(ids), 3), np.inf), np.full((len(ids), 3), -np.inf)
    np.minimum.at(a, at.ravel(), t.min(1)); np.maximum.at(b, at.ravel(), t.max(1))
    c, d, h = (a + b) / 2, b - a, hi[2] - lo[2]
    ok = np.flatnonzero((d[:, 0] > 0.4 * w) & (d[:, 0] < 1.9 * w) & (d[:, 2] < 0.6 * h) & (np.abs(c[:, 2] - (lo[2] + hi[2]) / 2) < 0.3 * h)
                        & (np.abs(c[:, 0]) > 0.3 * w) & (np.abs(c[:, 0]) < hi[0]) & (c[:, 1] < hi[1]))
    twin = [k for k in ok if any(np.abs(np.r_[a[k] * [-1, 1, 1] - [b[q, 0], *a[q, 1:]], b[k] * [-1, 1, 1] - [a[q, 0], *b[q, 1:]]]).max() < 0.05 * w
                                 for q in ok if c[q, 0] * c[k, 0] < 0)]
    return ids[twin]


def _find_lashes(meshes, recipe, pics):
    """the upper lash cards of a recipe that names none (recipe 'lashes'): see-through parts of the body G1M, not skin,
    around the eye caps (lids 'caps'): within them across and in height, give or take a third of one cap's width (a
    lash card stands out past the eye's corners and above it). Left as they were, the lashes stayed open over a closed
    eye; as lash cards they go onto the face-animation texture with the lids (prep.lashes). -> part ids"""
    caps = [m for m in meshes if int(m.attrs['part'][0]) in (recipe.get('lids', {}).get('caps') or ())]
    if not caps:
        return []
    co = np.concatenate([m.co for m in caps])
    lo, hi = co.min(0), co.max(0)
    w = float(hi[0] - lo[0]) / max(len(caps), 1)             # one cap's width
    m_xy, m_z = 0.35 * w, 0.35 * w
    w1 = float(np.ptp(co[co[:, 0] > 0, 0]))                  # one eye's (Cloud: one shell over both)
    out = []
    def cards():
        for m in meshes:
            pid = int(m.attrs['part'][0])
            if pid >= 100 or m in caps or pid in out or getattr(m, 'skin', False) or len(m.co) < 40:
                continue
            a, b = m.co.min(0), m.co.max(0)
            if (a[0] < lo[0] - m_xy or b[0] > hi[0] + m_xy or a[2] < lo[2] - 0.5 * m_z or b[2] > hi[2] + m_z
                    or a[1] < lo[1] - 2 * m_xy or b[1] > hi[1] + 2 * m_xy):
                continue
            if b[2] - a[2] >= 0.8 * (hi[2] - lo[2]):              # as tall as the eye: another shell over the eyeball, not lashes
                continue
            pic = pics.get(m.images[0]) if isinstance(m.images[0], int) else None
            if pic is None or pic.shape[-1] < 4:
                continue
            uv = m.uv.reshape(-1, 2)
            h, wd = pic.shape[:2]
            px = pic[np.clip(((1 - uv[:, 1]) * h).astype(int), 0, h - 1), np.clip((uv[:, 0] * wd).astype(int), 0, wd - 1), 3]
            if (px < 128).mean() < 0.2:                            # an opaque piece (a brow, an earring)
                continue
            out.append(pid)
    cards()
    for m in list(meshes):                                   # lashes inside a bigger see-through mesh (the Warrior of Light's
        pid = int(m.attrs['part'][0])                        # lower lashes are a strip of his hair mesh): split out
        if pid >= 100 or m in caps or pid in out or getattr(m, 'skin', False) or not isinstance(m.images[0], int):
            continue
        a, b = m.co.min(0), m.co.max(0)
        if b[0] - a[0] <= hi[0] - lo[0] + 2 * m_xy and b[2] - a[2] <= hi[2] - lo[2] + 1.5 * m_z:
            if not len(_lash_pairs(m, lo, hi, w1)):
                continue                                     # a card (below)
        pic = pics.get(m.images[0])
        if pic is None or pic.shape[-1] < 4:
            continue
        t3 = m.co[m.tri]                                     # whole islands of the mesh inside the caps' own box (a strand
        pad = np.array([0.1 * w, 0.15 * w, 0.1 * w])         # of hair that crosses the eyes reaches out: Shantotto's, Yuna's)
        inside = np.all((t3 >= lo - pad) & (t3 <= hi + pad), (1, 2))
        pairs = _lash_pairs(m, lo, hi, w1)
        if not inside.any() and not len(pairs):
            continue
        isl = _islands(m.tri, len(m.co))
        out_isl = set(np.unique(isl[~inside]).tolist())
        for k in set(isl[inside].tolist()) - out_isl:        # a piece spread over the texture: a strand of hair
            if np.prod(np.ptp(m.uv[isl == k].reshape(-1, 2), 0)) > 0.08:
                out_isl.add(k)
        shell = [k for k in set(isl[inside].tolist()) - out_isl if np.ptp(t3[isl == k][..., 2]) >= 0.8 * (hi[2] - lo[2])]
        if shell:                                            # another shell over the eyeball in the hair's mesh (Terra's second
            keep = ~np.isin(isl, shell)                      # outfit, Vaan's): dropped, as the recipes drop it where it is a
            log('lashes: %d triangles of part %d over the eyes dropped (an overlay shell)' % (int((~keep).sum()), pid))
            m.tri, m.uv, inside, isl = m.tri[keep], m.uv[keep], inside[keep], isl[keep]     # part of its own; it hid her eyes
            m.mat = m.mat[keep] if m.mat is not None else None
        sel = (inside & ~np.isin(isl, sorted(out_isl))) | np.isin(isl, pairs)
        if sel.sum() < 8 or (sel.mean() > 0.5 and not len(pairs)):
            continue
        h, wd = pic.shape[:2]
        cu = m.uv[sel].mean(1)
        al = pic[np.clip(((1 - cu[:, 1]) * h).astype(int), 0, h - 1), np.clip((cu[:, 0] * wd).astype(int), 0, wd - 1), 3]
        if (al < 128).mean() < 0.2 and (al < 250).mean() < 0.5:
            continue                                         # opaque
        used = np.unique(m.tri[sel])
        remap = np.full(len(m.co), -1, np.int64)
        remap[used] = np.arange(len(used))
        lm = Mesh(m.co[used], remap[m.tri[sel]], m.uv[sel], m.mat[sel] if m.mat is not None else None,
                  [dict(m.weights[i]) for i in used], {k: v[used].copy() for k, v in m.attrs.items()}, list(m.images), list(m.cutout))
        for k_ in ('shader', 'skin', 'cloth', 'maps'):
            if hasattr(m, k_):
                setattr(lm, k_, getattr(m, k_))
        if sel.all():                                         # a mesh of nothing else
            if pid not in out:
                out.append(pid)
            continue
        lm.attrs['part'][:] = 90 + pid % 10 if 90 + pid % 10 not in {int(x.attrs['part'][0]) for x in meshes} else 99
        m.tri, m.uv = m.tri[~sel], m.uv[~sel]
        if m.mat is not None:
            m.mat = m.mat[~sel]
        meshes.append(lm)
        if len(pairs):
            out.append(int(lm.attrs['part'][0]))
        log('lashes: %d triangles of part %d around the eye caps split off as part %d' % (int(sel.sum()), pid, int(lm.attrs['part'][0])))
    cards()
    if out:
        log('lashes: parts %s found around the eye caps (lash cards: they close with the lids)' % out)
    return out


def _mouth_skins(nt, recipe, sk, quiet=False, brow=False):
    """ntmod.mouth.shape_skins for the recipe's NT face pack, or (None, None) (no pack, or mouth shapes off)"""
    from . import g2a, mouth
    path = mouth.face_pack(recipe['package'])
    if not recipe.get('mouth', True) or os.environ.get('NTMOD_NO_MOUTH') or not path or not nt.has(path):
        return None, None
    return mouth.shape_skins(sk, g2a.gapk(nt.read(path)), log=(lambda *a: None) if quiet else log, brow=brow)


def _mouth_inside(nt, recipe, sk, ren, body):
    """the inside of the mouth (teeth, tongue: a closed part the recipes' 'drop' leaves out, from before the mouth opened)
    back in when the mouth shapes are on: a dropped body part with at least a tenth of its vertices mostly on the bones
    the shapes move (the jaw and lips), below the eye caps (the eye shells, and shells as tall as the head, stay out)
    and not a copy of a part kept (the recipes drop exact copies: the Warrior of Light's second lash card)"""
    from . import mouth
    skins, _ = _mouth_skins(nt, recipe, sk, quiet=True)
    if not skins:
        return []
    moving = set()
    for M in skins.values():
        moving |= {sk.bones[i].name for i in range(len(M)) if not np.allclose(M[i], np.eye(4), atol=1e-6)}
    moving = {ren.get(b, b) for b in moving}
    dropped = set(recipe['drop'])
    cand = prep.part_meshes(body, None, 0, [s_.index for s_ in body.submeshes if s_.index not in dropped], ren)
    caps = set(recipe.get('lids', {}).get('caps') or ())
    kept = prep.part_meshes(body, None, 0, sorted(dropped), ren)
    cz = [m.co[:, 2] for m in kept if int(m.attrs['part'][0]) in caps]
    caps_lo, caps_hi = (min(float(z.min()) for z in cz), max(float(z.max()) for z in cz)) if cz else (None, None)
    out = []
    for m in cand:
        # its middle below the eyes and its top under theirs (the mouth reaches up to the nose; a shell over the head does not)
        if caps_lo is not None and (float(m.co[:, 2].mean()) > caps_lo or float(m.co[:, 2].max()) > caps_hi):
            continue
        if any(len(k.co) == len(m.co) and np.allclose(k.co, m.co, atol=1e-3) for k in kept):   # a copy of a part kept
            continue
        on = np.array([sum(x for b, x in w.items() if b in moving) >= 0.5 * max(sum(w.values()), 1e-9) for w in m.weights])
        if len(on) and on.mean() >= 0.1:
            out.append(m)
            log('mouth: part %d (inside of the mouth, in the drop list) kept: %d%% of it on the mouth bones'
                % (int(m.attrs['part'][0]), round(100 * on.mean())))
    return out


def _mouth_copies(nt, recipe, sk, ren, meshes):
    """NT's mouth shapes (ntmod.mouth): the face's mouth region once per shape, when NT has the face expressions"""
    from . import mouth
    skins, _ = _mouth_skins(nt, recipe, sk)
    if skins:
        n = mouth.add_copies(meshes, sk, ren, skins, log=log)
        log('mouth: %s' % ('%d triangles in %d shapes' % (n, len(mouth.SHAPES)) if n else 'nothing moves'))
        n = mouth.add_copies(meshes, sk, ren, _mouth_skins(nt, recipe, sk, brow=True)[0], mouth.BROWS, 'brow', log=log)
        log('brows: %s' % ('%d triangles in %d shapes' % (n, len(mouth.BROWS)) if n else 'nothing moves'))


def _shoulder_lift(co, cw, maps, P, G, log):
    """the torso's own shoulders moved to the game's: the arms go onto the game's shoulder joints but the chest goes with
    the spine, so where retail's shoulders sit higher on the chest (Golbez) NT's sank under its arms and the cape top
    covered them. Each torso vertex (its Hips / Spine / Chest share) near a shoulder moves by that shoulder's gap, fading
    with distance (a radius of the neck-to-shoulder span); far parts (the cape's hem) stay. co: world, in place."""
    H = maps['Hips']
    on = lambda p: H[:3, :3] @ p + H[:3, 3]
    t = np.array([sum(w.get(k, 0.0) for k in ('Hips', 'Spine', 'Chest')) for w in cw])
    for side, s_ in (('Left', 'l_'), ('Right', 'r_')):
        at = on(P(side + 'Arm'))
        gap = G(s_ + 'uparm') - at
        r = max(float(np.linalg.norm(at - on(P('Neck')))), 1e-6)
        g = np.exp(-((co - at) ** 2).sum(1) / (2 * r * r)) * t
        co += g[:, None] * gap[None]
        log('shoulder lift %s: %.3f (%s), radius %.2f, %d vertices moved > 1 cm' % (side, float(np.linalg.norm(gap)),
            ' '.join('%.2f' % x for x in gap), r, int((g * np.linalg.norm(gap) > 0.01).sum())))


def _joint(b, src_pos, T, parent_of, canon, maps):
    """an NT joint where the fit took it (world)"""
    p = T[:3, :3] @ src_pos[b] + T[:3, 3]
    c = F.canonical_weights([{b: 1.0}], parent_of, canon)[0]
    m = maps.get(max(c, key=c.get).partition('@')[0]) if c else None
    return p if m is None else m[:3, :3] @ p + m[:3, 3]


def _repose(co, sw0, gw, specs, src_pos, T, parent_of, canon, maps, G, rig_bytes, log):
    """NT chains (wings, capes) turned to lie as retail's do at rest: NT keeps them in its own rest shape (Ultimecia's
    wings fold down where retail's spread), and retail's swing bones then swing them from the wrong start. spec:
    {'nt': [NT chain bones, root first], 'mid': NT bone, 'game': (retail root bone, retail bone it hangs to)}; the NT
    root -> mid turns onto the retail root -> next bone, and mid -> the chain's end onto the way retail's mesh on the
    second bone runs. Each vertex moves by its NT weight on the chain (and the chain bones' children), and that weight
    goes onto the two retail bones (root half / the rest), after the loose-bone pass: by nearness alone the lower
    wing stayed on the body and stretched when the wings spread. co: world. -> (co, {vertex: weights})"""
    import re
    from .weapons import rig_parts
    parts, _ = rig_parts(rig_bytes, lambda nm: not re.match(r'^wep\d+$', nm or ''))
    R = to_world(np.concatenate([p[1] for p in parts.values()]))
    RW = sum((p[2] for p in parts.values()), [])

    joint = lambda b: _joint(b, src_pos, T, parent_of, canon, maps)

    def about(Rm, j):
        M = np.eye(4); M[:3, :3] = Rm; M[:3, 3] = j - Rm @ j
        return M

    def owner(b, chain):                                    # the chain bone a bone hangs from (itself), or None
        while b is not None and b not in chain:
            b = parent_of.get(b)
        return b
    co = co.copy()
    over = {}
    for sp in specs:
        chain, mid, (g0, g1) = sp['nt'], sp['mid'], sp['game']
        if any(b not in src_pos for b in chain):
            log('repose %s: NT bones missing' % chain[0])
            continue
        i = chain.index(mid)
        J0, Jm, Jt = joint(chain[0]), joint(mid), joint(chain[-1])
        M1 = about(F._rot3(Jm - J0, G(g1) - G(g0)), J0)
        on = np.array([w.get(g1, 0.0) > 0.5 for w in RW])
        d2 = None
        if on.sum() >= 8:
            Q = R[on]
            dist = np.linalg.norm(Q - G(g1), axis=1)
            far = Q[dist >= np.percentile(dist, 70)]
            d2 = far.mean(0) - G(g1)
        Jm1 = (M1 @ np.append(Jm, 1))[:3]; Jt1 = (M1 @ np.append(Jt, 1))[:3]
        M2 = about(F._rot3(Jt1 - Jm1, d2), Jm1) @ M1 if d2 is not None else M1
        A, Bs = set(chain[:i]), set(chain[i:])
        n = 0
        for k, w in enumerate(sw0):
            a = b = 0.0
            for bn, x in w.items():
                o = owner(bn, A | Bs)
                if o in A:
                    a += x
                elif o in Bs:
                    b += x
            if a + b <= 1e-6:
                continue
            p = np.append(co[k], 1)
            co[k] = (1 - a - b) * co[k] + a * (M1 @ p)[:3] + b * (M2 @ p)[:3]
            rest = max(0.0, 1 - a - b)
            w = {g: rest * x for g, x in gw[k].items() if rest * x > 1e-4}
            w[g0] = w.get(g0, 0.0) + a
            w[g1] = w.get(g1, 0.0) + b
            top = sorted(w.items(), key=lambda kv: -kv[1])[:4]
            t = sum(x for _, x in top)
            over[k] = {g: x / t for g, x in top}
            n += 1
        if not n:
            log('repose %s: no vertices on the chain (this outfit has none)' % chain[0])
            continue
        ang = lambda M: np.degrees(np.arccos(np.clip((np.trace(M[:3, :3]) - 1) / 2, -1, 1)))
        log('repose %s -> %s / %s: root turned %.0f deg, from %s %.0f deg more (%d vertices)'
            % (chain[0], g0, g1, ang(M1), mid, ang(M2 @ np.linalg.inv(M1)), n))
    return co, over


def _hang(co, W, sw0, part, specs, rig_bytes, gmo_pos, log, top=0.25):
    """an NT part turned rigidly about its top (its vertex nearest a retail bone's head) to point the way retail's mesh
    on that bone does, and put on it, its top `top` of its height blended into the weights of the mesh each vertex lies
    on (its nearest vertex off the part), so it stays on (Kain's traveller turban tail: NT's sticks out behind him at
    rest, cloth-simmed down in NT; retail's hangs on b_turban; turned about the bone's head, at his neck, its top had
    slid off the knot). co: GMO space, changed in place."""
    from scipy.spatial import cKDTree
    from .weapons import rig_parts
    for sp in specs:
        if sp.get('path'):
            _braid(co, W, sw0, part, sp, log)
            continue
        if sp.get('chain'):
            _strand(co, W, sw0, part, sp, rig_bytes, gmo_pos, log)
            continue
        b = sp['bone']
        head = np.asarray(gmo_pos[b], float)
        R = [v for _pi, RP, RWp in rig_parts(rig_bytes, lambda nm: True)[0].values() for v, w in zip(RP, RWp) if w.get(b, 0) > 0.3]
        sel = np.flatnonzero(np.isin(part, np.atleast_1d(sp['part'])))
        if not R or not len(sel):
            log('hang: part %s on %s: nothing to hang (%d retail vertices)' % (sp['part'], b, len(R)))
            continue
        R = np.asarray(R)
        piv = co[sel][np.argmin(np.linalg.norm(co[sel] - head, axis=1))].copy()
        tip = co[sel][np.argmax(np.linalg.norm(co[sel] - piv, axis=1))]
        near = R[R[:, 0] * co[sel, 0].mean() > 0]              # retail's locks on both sides of one bone: the part's own side
        near = near if len(near) else R                        # (the Emperor's left one turned onto the right, over his nose)
        want = near[np.argmax(np.linalg.norm(near - head, axis=1))] - piv
        have = tip - piv
        M = F._rot3(have, want) if sp.get('turn', True) else np.eye(3)   # ('turn': False: as it lies)
        co[sel] = (co[sel] - piv) @ M.T + piv
        off = np.setdiff1d(np.arange(len(co)), sel)
        _, hj = cKDTree(co[off]).query(co[sel])            # each vertex's nearest mesh off the part (scalp, knot, collar)
        y = co[sel, 1]; span = max(float(np.ptp(y)), 1e-6)
        host = {}
        for i, h, yy in zip(sel, off[hj], y):
            f = min(1.0, (float(y.max()) - yy) / (sp.get('top', top) * span))   # its top `top` of its height fades from that mesh's weights
            w = {k: (1 - f) * x for k, x in W[h].items()}
            w[b] = w.get(b, 0.0) + f
            W[i] = {k: x for k, x in w.items() if x > 1e-4}
            if f < 0.5:
                for k in W[h]:
                    host[k] = host.get(k, 0) + 1
        ang = np.degrees(np.arccos(np.clip(have @ want / np.linalg.norm(have) / np.linalg.norm(want), -1, 1))) if sp.get('turn', True) else 0.0
        log('hang: part %s (%d vertices) turned %.0f deg about its top onto %s, top blended into %s'
            % (sp['part'], len(sel), ang, b, ' '.join('%s:%.2f' % kv for kv in host.items())))


def _strand(co, W, sw0, part, sp, rig_bytes, gmo_pos, log):
    """hang's `chain` form: NT parts (a ponytail, a tail) that end on a chain of retail bones (root first). What lies past
    the chain's root along the parts' own length turns to retail's direction (unless 'turn': False) and takes the chain's
    bones by its distance along it, each fading into the next; the first `top` of the length fades from `host`. Firion's
    ponytail stood out behind him with its end past the chain's reach (rigid with the head); Zidane's tail changed bone in
    one step at each joint. `nt`: the NT bones that swing it, when the parts hold more than the strand (Tifa's hair and its band:
    one part with her scalp, one with her sleeves). `soft`: laid with its middle on the chain, each bend spread this far (m) to both
    sides of its joint: Zidane's tail lay 5 cm under it with bends from bone to bone, a dent at every joint. co: GMO space, changed in place"""
    from .weapons import rig_parts
    ch, top, host = sp['chain'], sp.get('top', 0.2), sp.get('host', 'head')
    sel = np.flatnonzero(np.isin(part, np.atleast_1d(sp['part'])))
    share = np.ones(len(sel))
    if sp.get('nt'):
        share = np.array([sum(sw0[i].get(b, 0.0) for b in sp['nt']) for i in sel])
        sel, share = sel[share > 0.01], np.minimum(share[share > 0.01], 1.0)
    R = np.asarray([v for _pi, RP, RWp in rig_parts(rig_bytes, lambda nm: True)[0].values() for v, w in zip(RP, RWp) if w.get(ch[-1], 0) > 0.3])
    if not len(sel) or not len(R):
        log('hang: parts %s on %s: nothing to hang' % (sp['part'], ch))
        return
    J = [np.asarray(gmo_pos[b], float) for b in ch]
    J.append(R[np.argmax(np.linalg.norm(R - J[0], axis=1))])
    piv = co[sel][np.argmin(np.linalg.norm(co[sel] - J[0], axis=1))].copy()
    have = co[sel][np.argmax(np.linalg.norm(co[sel] - piv, axis=1))] - piv
    want = J[-1] - J[0]
    L = np.linalg.norm(have); u = have / L; w_ = want / np.linalg.norm(want)
    d = (co[sel] - piv) @ u                                    # distance past the root, along the strand
    f = np.clip(d / (top * L), 0, 1); f = f * f * (3 - 2 * f) * share
    ang = float(np.arccos(np.clip(u @ w_, -1, 1))) if sp.get('turn', True) else 0.0
    if ang > 1e-3:
        ax = np.cross(u, w_); ax /= np.linalg.norm(ax)
        a = (f * ang)[:, None]; v = co[sel] - piv              # (Rodrigues, the angle growing over the top)
        co[sel] = piv + v * np.cos(a) + np.cross(ax, v) * np.sin(a) + ax * (v @ ax)[:, None] * (1 - np.cos(a))
    at = np.r_[0, np.cumsum([np.linalg.norm(b - a) for a, b in zip(J, J[1:])])]   # the joints, along the chain
    if sp.get('soft'):
        beside = (co[sel] - J[0]) - ((co[sel] - J[0]) @ w_)[:, None] * w_
        co[sel] -= f[:, None] * np.median(beside[f == 1], axis=0)
        each = _bends(d, at, sp['soft'])
    else:
        mid = (at[:-1] + at[1:]) / 2
        each = np.stack([np.interp(d, mid, y) for y in np.eye(len(ch))], 1)
    n = 0
    for i, y_, g in zip(sel, each, f):
        if g <= 0:
            continue
        w = {b: float(y) for b, y in zip(ch, y_)}
        w = {b: y * float(g) for b, y in w.items() if y * g > 1e-4}
        w[host] = w.get(host, 0.0) + 1 - float(g)
        W[i] = {b: y for b, y in w.items() if y > 1e-4}
        n += 1
    log('hang: parts %s, %d of %d vertices along %s, turned %.0f deg, %.2f long (retail %.2f)' % (sp['part'], n, len(sel), '-'.join(ch), np.degrees(ang), L, at[-1]))


def _bends(d, at, soft):
    """weights (n, segments) at the distances d along a chain with its joints at `at` (the last one its end), each bend spread `soft` to both sides"""
    u = np.clip((np.asarray(d, float)[:, None] - at[1:-1]) / (2 * soft) + 0.5, 0, 1)
    past = np.c_[np.ones(len(u)), np.cumprod(u * u * (3 - 2 * u), axis=1), np.zeros(len(u))]
    return past[:, :-1] - past[:, 1:]


def _braid(co, W, sw0, part, sp, log):
    """hang's `path` form: a braid down the back, where retail has no bone for it but shares it out by height (gunner Yuna's:
    NT's lies blown back at 34 degrees, and rigid with the head it stood out like a rod). `nt`: the NT bones that swing it;
    `lean`: degrees off the vertical, backwards; `path`: [(y, {bone: weight})], top first. co: GMO space, changed in place"""
    sel = np.flatnonzero(np.isin(part, sp['part']))
    share = np.array([sum(sw0[i].get(b, 0.0) for b in sp['nt']) for i in sel])
    sel, share = sel[share > 0.01], np.minimum(share[share > 0.01], 1.0)
    p = co[sel]
    piv = p[p[:, 1] > p[:, 1].max() - 0.03].mean(0)
    tip = p[np.argmin(p[:, 1])] - piv
    ang = np.radians(sp['lean']) - np.arctan2(-tip[2], -tip[1])     # about x, from its own lean to the one wanted
    a, y, z = ang * share, p[:, 1] - piv[1], p[:, 2] - piv[2]
    co[sel, 1] = piv[1] + y * np.cos(a) - z * np.sin(a)
    co[sel, 2] = piv[2] + z * np.cos(a) + y * np.sin(a)
    at = np.array([h for h, _w in sp['path']])[::-1]
    bones = sorted({b for _h, w in sp['path'] for b in w})
    on = np.array([[w.get(b, 0.0) for b in bones] for _h, w in sp['path']])[::-1]
    for i, f in zip(sel, share):
        w = {b: x * (1 - f) for b, x in W[i].items()}
        for b, col in zip(bones, on.T):
            w[b] = w.get(b, 0.0) + f * float(np.interp(co[i, 1], at, col))
        W[i] = {b: x for b, x in w.items() if x > 1e-4}
    log('hang: braid %s, %d vertices turned %.0f deg, down to y %.2f' % (sp['part'], len(sel), np.degrees(ang), co[sel, 1].min()))


def _wrap(co, W, part, specs, rig_bytes, gmo_pos, log):
    """a cape NT rests spread out flat, laid round the body the way retail's hangs: below the shoulders each vertex goes to
    the same place across retail's cape seen from above (its middle behind, its edges in front of the shoulders) and onto
    its bones there; the part above `y[0]` stays as it is on the shoulders, blended down to `y[1]`. Golbez's stood out
    wide at his sides like a box. `neck` ((x from, to), (y from, to)): its edge at the nape goes with the chest, whole inside the
    first x and above the second y (on the shoulder pads it slid down his back when they tilted). `bones`: retail's chains from the middle to the front edge, each top to bottom, the
    left ones named l_. co: GMO space, changed in place"""
    from .weapons import rig_parts
    for sp in specs:
        cols = sp['bones']
        names = {b for c in cols for b in c} | {'r_' + b[2:] for c in cols for b in c if b.startswith('l_')}
        R = np.asarray([v for _pi, RP, RWp in rig_parts(rig_bytes, lambda nm: True)[0].values() for v, w in zip(RP, RWp)
                        if sum(w.get(b, 0) for b in names) > 0.5])
        sel = np.flatnonzero(part == sp['part'])
        if not len(R) or not len(sel):
            log('wrap: part %s: nothing to wrap (%d retail vertices)' % (sp['part'], len(R)))
            continue
        # retail's cape from above, one half: a line from the middle of the back to the front edge
        q = np.c_[np.abs(R[:, 0]), R[:, 2]]
        a = np.round(np.degrees(np.arctan2(q[:, 0], -q[:, 1])) / 8).astype(int)
        line = np.array([q[a == k].mean(0) for k in np.unique(a)])
        line[0, 0] = 0.0
        at = np.r_[0, np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))]
        half = at[-1]
        on = lambda d: np.c_[np.interp(d, at, line[:, 0]), np.interp(d, at, line[:, 1])]
        fine = np.linspace(0, half, 400)
        across = [float(fine[np.argmin(np.linalg.norm(on(fine) - [abs(gmo_pos[c[0]][0]), gmo_pos[c[0]][2]], axis=1))]) for c in cols]
        y1, y0 = sp['y']
        P = co[sel]
        y = P[:, 1]
        # how far each vertex is across its own row: |x| over the cape's edge there (a line through its outermost vertices)
        out = {}
        for k in np.argsort(np.abs(P[:, 0])):
            out[round(y[k] / 0.04)] = k
        rim = np.array(sorted((y[k], abs(P[k, 0])) for k in out.values()))
        while len(rim) > 2:                                    # rows with no edge vertex of their own
            a, b, c = rim[:-2], rim[1:-1], rim[2:]
            line_ = a[:, 1] + (c[:, 1] - a[:, 1]) * (b[:, 0] - a[:, 0]) / np.maximum(c[:, 0] - a[:, 0], 1e-9)
            k = int(np.argmin(b[:, 1] / np.maximum(line_, 1e-9)))
            if b[k, 1] > 0.98 * line_[k]:
                break
            rim = np.delete(rim, k + 1, 0)
        u = np.clip(np.abs(P[:, 0]) / np.interp(y, rim[:, 0], rim[:, 1]), 0, 1)
        # its depth off the spread cape's smooth surface (folds, lining, trim): flattened, they fought over the same pixels
        A = np.stack([u ** a * y ** b for a in range(5) for b in range(3)], 1)
        deep = 0.15 * np.tanh((A @ np.linalg.lstsq(A, P[:, 2], rcond=None)[0] - P[:, 2]) / 0.15)   # (deep folds would reach his legs)
        d = u * half
        f = np.clip((y1 - y) / (y1 - y0), 0, 1); f = f * f * (3 - 2 * f)
        low = np.clip((y0 - y) / max(y0 - y.min(), 1e-6), 0, 1)
        t = on(d) * (1 + sp.get('flare', 0.12) * low)[:, None]   # a little wider at the hem
        n_ = np.gradient(on(fine), fine, axis=0)
        n_ = np.c_[-n_[:, 1], n_[:, 0]] / np.linalg.norm(n_, axis=1)[:, None]      # along the line, turned to point out
        n_ *= -np.sign(n_[0, 1])
        t += deep[:, None] * np.c_[np.interp(d, fine, n_[:, 0]), np.interp(d, fine, n_[:, 1])]
        side = np.where(P[:, 0] < 0, -1.0, 1.0)
        co[sel, 0] = P[:, 0] * (1 - f) + side * t[:, 0] * f
        co[sel, 2] = P[:, 2] * (1 - f) + t[:, 1] * f
        I = np.eye(len(cols))
        for n, i in enumerate(sel):
            if f[n] <= 0:
                continue
            w = {b: x * (1 - f[n]) for b, x in W[i].items()}
            for k, c in enumerate(cols):
                cx = float(np.interp(d[n], across, I[k]))
                if cx <= 0:
                    continue
                ys = [gmo_pos[b][1] for b in c]                # each bone whole at the middle of its own length
                mids = [(p_ + q_) / 2 for p_, q_ in zip(ys, ys[1:] + [2 * ys[-1] - ys[-2]])]
                for m, b in enumerate(c):
                    x = cx * float(np.interp(-y[n], -np.array(mids), np.eye(len(c))[m])) * f[n]
                    b = 'r_' + b[2:] if side[n] < 0 and b.startswith('l_') else b
                    w[b] = w.get(b, 0.0) + x
            best = sorted(w.items(), key=lambda kv: -kv[1])[:4]
            tot = sum(x for _, x in best)
            W[i] = {b: x / tot for b, x in best if x / tot > 1e-4}
        if sp.get('neck'):
            (x0, x1), (b0, b1) = sp['neck']
            g = np.clip((x1 - np.abs(P[:, 0])) / (x1 - x0), 0, 1) * np.clip((y - b0) / (b1 - b0), 0, 1); g = g * g * (3 - 2 * g)
            for n in np.flatnonzero(g > 0):
                w = {b: x * (1 - g[n]) for b, x in W[sel[n]].items()}
                w['chest'] = w.get('chest', 0.0) + float(g[n])
                W[sel[n]] = {b: x for b, x in w.items() if x > 1e-4}
        log('wrap: part %d, %d of %d vertices round retail\'s cape (half %.2f across, its edge at x %.2f z %.2f)'
            % (sp['part'], int((f > 0).sum()), len(sel), half, line[-1, 0], line[-1, 1]))


def _hang_straight(co, part, specs, log):
    """a cape NT models with its points blown out and back, hung down as retail's is at rest: the game's own motion spreads it,
    and spread twice the Emperor's points curled up. Each spec: part, x (its half width below) and z (how far behind him) in
    metres, y (from, whole at). co: GMO space, changed in place"""
    for sp in specs:
        sel = np.flatnonzero(part == sp['part'])
        x, y, z = co[sel].T
        y1, y0 = sp['y']
        f = np.clip((y1 - y) / (y1 - y0), 0, 1); f = f * f * (3 - 2 * f)
        d = np.maximum(-z - sp['z'], 0)
        back = d - 0.08 * np.tanh(d / 0.08)
        slim = np.abs(x) - np.abs(x) / (1 + (np.abs(x) / sp['x']) ** 4) ** 0.25
        co[sel] = np.c_[x - np.sign(x) * slim * f, y - 0.4 * np.hypot(slim, back) * f, z + back * f]     # (what it loses in width, part goes into length)
        log('straight: part %d, %d vertices hung down (widest %.2f in, %.2f forward)' % (sp['part'], len(sel), (slim * f).max(), (back * f).max()))


def _whole_capes(co, W, part, log):
    """a part that is mostly cape takes nothing from the skirt's or coat's bones: where its hem hung near them it took theirs,
    and the points of the Emperor's cape stayed at his hips when it flew. Those vertices take the nearest cape vertex's weights"""
    from scipy.spatial import cKDTree
    share = lambda sel, pat: np.array([sum(x for b, x in W[i].items() if re.search(pat, b)) for i in sel])
    for k in np.unique(part):
        sel = np.flatnonzero(part == k)
        m, c = share(sel, 'mant'), share(sel, 'cloth|skirt')
        bad, good = sel[c > 0.02], sel[(c <= 0.02) & (m > 0.5)]
        if m.mean() < 0.5 or not len(bad) or not len(good):
            continue
        for i, j in zip(bad, good[cKDTree(co[good]).query(co[bad])[1]]):
            W[i] = dict(W[j])
        log('cape: part %d, %d vertices taken off the skirt\'s bones' % (k, len(bad)))


def _rigid(W, co, tri, part, parts, log, keep=4):
    """each connected piece (UV-seam copies as one) of the recipe's `rigid` parts on its vertices' mean weights, so it
    moves as one solid piece, -> their vertices: metal and stiff plates (Jecht's pauldron bent with his arm between shoulder, clavicle and
    upper arm; Tidus's thigh flap and the Emperor's tabard stretched between hip and leg / cloth bones)"""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    only = {}                                                 # {'part': N, 'bone': B}: only its pieces mostly on B (the pauldron,
    for q in parts:                                           # not the gauntlet's fingers in the same part)
        if isinstance(q, dict):
            only[q['part']] = q['bone']
    parts = [q['part'] if isinstance(q, dict) else q for q in parts]
    sel = np.isin(part, parts)
    _, inv = np.unique(np.round(co / 1e-5).astype(np.int64), axis=0, return_inverse=True)
    inv = inv.ravel(); m = int(inv.max()) + 1
    e = inv[np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]])]
    e = e[sel[np.concatenate([tri[:, 0], tri[:, 1], tri[:, 2]])]]
    _, lab = connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(m, m)), directed=False)
    groups = {}
    for i in np.flatnonzero(sel):
        groups.setdefault(lab[inv[i]], []).append(i)
    nv = []; done = 0
    for g in groups.values():
        mix = {}
        for i in g:
            for b, x in W[i].items():
                mix[b] = mix.get(b, 0.0) + x / len(g)
        top = sorted(mix.items(), key=lambda kv: -kv[1])[:keep]
        q = int(part[g[0]])
        if q in only and top[0][0] != only[q]:
            continue
        t = sum(x for _, x in top)
        w = {b: x / t for b, x in top if x / t > 1e-4}
        for i in g:
            W[i] = dict(w)
        done += 1; nv += g
    log('rigid: parts %s, %d pieces (%d vertices) each on one set of weights' % (sorted(set(parts)), done, len(nv)))
    return nv


def _closest(p, t):
    """the point of each triangle t (n, 3, 3) closest to p, as its corners' shares (n, 3), and its distance (n,)"""
    a, b, c = t[:, 0], t[:, 1], t[:, 2]
    n = np.cross(b - a, c - a); nn = np.maximum((n * n).sum(1), 1e-18)
    sh = np.stack([(np.cross(c - b, p - b) * n).sum(1), (np.cross(a - c, p - c) * n).sum(1), (np.cross(b - a, p - a) * n).sum(1)], 1) / nn[:, None]
    d = np.where((sh >= 0).all(1), np.linalg.norm(p - (sh[..., None] * t).sum(1), axis=1), np.inf)
    for x, y in ((0, 1), (1, 2), (2, 0)):                    # outside the triangle: the closest point of its edges
        e = t[:, y] - t[:, x]
        f = np.clip(((p - t[:, x]) * e).sum(1) / np.maximum((e * e).sum(1), 1e-18), 0, 1)
        de = np.linalg.norm(p - t[:, x] - f[:, None] * e, axis=1)
        q = np.zeros_like(sh); q[:, x], q[:, y] = 1 - f, f
        sh, d = np.where((de < d)[:, None], q, sh), np.minimum(d, de)
    return sh, d


def _ride(co, tri, W, part, k, on, log):
    """part k moves with part `on`, the cloth it lies on: each vertex takes the weights at the closest point of that cloth's
    surface (an ornament split between the swing bones sank into the apron it hangs on); a small piece (a bead) moves as one"""
    from scipy.spatial import cKDTree
    sel, ct = np.flatnonzero(part == k), tri[(part[tri] == on).all(1)]
    if not len(sel) or not len(ct):
        return
    n = min(48, len(ct))
    near = cKDTree(co[ct].mean(1)).query(co[sel], k=n)[1].reshape(len(sel), n)
    ride = {}
    for i, js in zip(sel, near):
        sh, d = _closest(co[i], co[ct[js]])
        q = int(np.argmin(d))
        w = ride[i] = {}
        for v, x in zip(ct[js[q]], sh[q]):
            for b, y in W[v].items():
                if x > 1e-4:
                    w[b] = w.get(b, 0.0) + float(x) * y
    t = tri[(part[tri] == k).all(1)]
    at = np.unique(co.round(6), axis=0, return_inverse=True)[1].reshape(-1)      # (a piece's texture seams don't split it)
    lab = _islands(at[t], len(co))
    for q in np.unique(lab):
        vs = np.unique(t[lab == q])
        if np.ptp(co[vs], axis=0).max() < 0.03 * np.ptp(co, axis=0).max():
            m = {}
            for i in vs:
                for b, y in ride[i].items():
                    m[b] = m.get(b, 0.0) + y / len(vs)
            ride.update((i, dict(m)) for i in vs)
    for i, w in ride.items():
        W[i] = w
    log('ride: part %d (%d vertices) with part %d' % (k, len(sel), on))


def _tuck(co, tri, W, J, H, log, reach=0.05):
    """The skin of the neck under a collar, scarf or shirt goes with the cloth that covers it. NT hangs it on the neck, whose joint lies elsewhere in 012:
    Vaan's looked up and the skin under his scarf swung out over scarf and goggles. J, H: the neck's and the head's joint"""
    from scipy.spatial import cKDTree
    L = np.linalg.norm(H - J)
    up = (H - J) / L
    nk = np.array([w.get('neck', 0.0) for w in W])
    hd = np.array([w.get('head', 0.0) for w in W])
    rel = co - J
    h = rel @ up
    out = rel - h[:, None] * up
    out /= np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-9)
    skin = (nk > 0.05) & (nk >= hd) & (np.linalg.norm(rel, axis=1) < 2 * L)
    lid = tri[((nk + hd < 0.05) & (np.linalg.norm(rel, axis=1) < 2.5 * L))[tri].all(1)]
    if not skin.any() or not len(lid):
        return
    sel, n = np.flatnonzero(skin), min(48, len(lid))
    near = cKDTree(co[lid].mean(1)).query(co[sel], k=n)[1].reshape(len(sel), n)
    at = np.unique(co.round(5), axis=0, return_inverse=True)[1].reshape(-1)
    piece = np.zeros(len(co), int)
    piece[tri.ravel()] = np.repeat(_islands(at[tri], len(co)), 3)
    on = {}
    for i, js in zip(sel, near):
        sh, d = _closest(co[i], co[lid[js]])
        to = (sh[..., None] * co[lid[js]]).sum(1) - co[i]
        ok = (d < reach) & ((piece[lid[js, 0]] != piece[i]) | (d > 0.002)) & (to @ out[i] > 0.8 * d)   # (nearer: the skin's own surface)
        if ok.any():
            q = int(np.argmin(np.where(ok, d, np.inf)))
            on[i] = [(v, x) for v, x in zip(lid[js[q]], sh[q]) if x > 1e-4]
    if not on:
        return
    old, under = [dict(w) for w in W], np.array(sorted(on))
    far, by = cKDTree(co[under]).query(co[sel])
    f = np.clip(1 - far / (0.4 * L), 0, 1)                    # above the cloth's edge it goes over to the neck's own, or the skin folds there
    f = f * f * (3 - 2 * f) * (1 - hd[sel] / nk[sel])
    for i, k, q in zip(sel, f, under[by]):
        if k < 1e-3:
            continue
        w = {b: (1 - k) * x for b, x in old[i].items()}
        for v, x in on[q]:
            for b, y in old[v].items():
                w[b] = w.get(b, 0.0) + k * float(x) * y
        top = sorted(w.items(), key=lambda kv: -kv[1])[:4]
        t = sum(x for _, x in top)
        W[i] = {b: x / t for b, x in top if x / t > 1e-4}
    low = (h < 0) & (nk > 0.01) & (np.linalg.norm(rel, axis=1) < 3 * L)      # (hair has no share of the neck)
    for i in np.flatnonzero(low):                            # and the bare chest below the joint stays put: Squall's rose over his pendant
        k, w = min(1.0, -h[i] / L), W[i]
        x = [k * w.get(b, 0.0) for b in ('neck', 'head')]
        w.update((b, w[b] - y) for b, y in zip(('neck', 'head'), x) if y > 0)
        w['chest'] = w.get('chest', 0.0) + sum(x)
    log('neck: %d vertices under clothes go with them' % len(on))


def _attach(co, W, part, parts, log, top=0.15):
    """the top `top` of each part's height fades from the weights of the mesh each vertex touches (its nearest vertex
    off the part) into its own, so it stays joined (the Emperor's cape hangs from the bottom of his shoulder mantle:
    on the cape bones it came apart from it). A vertex that lies on the other mesh takes just its weights:
    with nearly the same ones the cape still came apart from it when he was hit"""
    from scipy.spatial import cKDTree
    for q in parts:
        sel = np.flatnonzero(part == q)
        off = np.flatnonzero(part != q)
        if not len(sel) or not len(off):
            continue
        hd, hj = cKDTree(co[off]).query(co[sel])
        y = co[sel, 1]; span = max(float(np.ptp(y)), 1e-6)
        n = 0
        for i, h, yy, d in zip(sel, off[hj], y, hd):
            f = (float(y.max()) - yy) / (top * span)
            if d < 1e-3 and f < 2:                            # (not further down, where a cape only lies on a leg)
                W[i] = dict(W[h]); n += 1
                continue
            if f >= 1:
                continue
            w = {k: (1 - f) * x for k, x in W[h].items()}
            for k, x in W[i].items():
                w[k] = w.get(k, 0.0) + f * x
            top4 = sorted(w.items(), key=lambda kv: -kv[1])[:4]
            t = sum(x for _, x in top4)
            W[i] = {k: x / t for k, x in top4 if x / t > 1e-4}
            n += 1
        log('attach: part %d, %d top vertices blended into what they touch' % (q, n))


def _retail_body(rig_bytes):
    """retail's body vertices without its weapons -> (positions, weights)"""
    from .weapons import rig_parts
    rp = rig_parts(rig_bytes, lambda nm: not re.match(r'^wep\d+$', nm or ''))[0]
    return np.concatenate([p[1] for p in rp.values()]), sum((p[2] for p in rp.values()), [])


def _retail_skin(co, W, part, parts, rig_bytes, log, k=4):
    """the recipe's `retail_skin` parts weighted as retail skins the place they lie: the blend of the k nearest retail
    vertices' weights, any bones (Tidus's right-thigh flap, NT cloth on his hips, took retail's chain, 22 vertices
    hanging off that thigh, and swung away from the leg). (part, y0, y1): only its top, fading in from y0 to y1 (Garland's
    collar; his wide cape on the nearest of retail's four rows broke into steps)"""
    from scipy.spatial import cKDTree
    fade = {p[0]: p[1:] for p in parts if isinstance(p, tuple)}
    parts = [p[0] if isinstance(p, tuple) else p for p in parts]
    R, RW = _retail_body(rig_bytes)
    sel = np.flatnonzero(np.isin(part, list(parts)))
    d, j = cKDTree(R).query(co[sel], k=k)
    for i, dd, jj in zip(sel, d, j):
        f = 1.0
        if int(part[i]) in fade:
            y0, y1 = fade[int(part[i])]
            f = min(1.0, max(0.0, (co[i, 1] - y0) / (y1 - y0)))
        iw = 1.0 / np.maximum(dd, 1e-6); iw *= f / iw.sum()
        mix = {b: (1.0 - f) * y for b, y in W[i].items()}
        for x, q in zip(iw, jj):
            for b, y in RW[q].items():
                mix[b] = mix.get(b, 0.0) + x * y
        top = sorted(mix.items(), key=lambda kv: -kv[1])[:4]
        t = sum(y for _, y in top)
        W[i] = {b: y / t for b, y in top if y > 1e-4}
    log('skin: parts %s (%d vertices) as retail skins them' % (sorted(parts), len(sel)))


def _dye(co, tri, uv, mat, W, part, specs, log, low=0.14):
    """the legs a closed gown hides at rest get its picture (specs: `dye`), each triangle that of the cloth nearest to it: 012's strides are made for
    a dress open in front, and a shin that pushes through reads as the cloth over it. From the ankle (`low`) up. `dye`: a number = hips too, and only what
    lies straight under the cloth within that many m (a cloth that ends on the skin: what shows beside it keeps its own picture). uv, mat changed in place"""
    from scipy.spatial import cKDTree
    on = lambda ends: np.array([sum(x for b, x in w.items() if b.endswith(ends)) for w in W]) > .5
    leg, seat = on(('_femur', '_tibia', '_foot')), on(('_femur', '_tibia', 'hip'))
    for sp in specs:
        if not sp.get('dye'):
            continue
        own = np.isin(part, sp['parts'])
        cloth = np.flatnonzero(own[tri].all(1)); c = co[tri].mean(1)
        under = 0 if sp['dye'] is True else sp['dye']; y1, y0 = sp.get('y', (1.02, 0.92))
        body = np.flatnonzero(((seat if under else leg) & ~own)[tri].all(1) & (co[tri][..., 1].min(1) > low) & (c[:, 1] < (y1 if under else y0)))
        if not len(cloth) or not len(body):
            continue
        n = np.cross(co[tri[cloth, 1]] - co[tri[cloth, 0]], co[tri[cloth, 2]] - co[tri[cloth, 0]])
        d, j = cKDTree(c[cloth]).query(c[body], k=min(48, len(cloth))); d, j = d.reshape(len(body), -1), j.reshape(len(body), -1)
        d = np.where(((c[cloth[j]] - c[body][:, None]) * n[j]).sum(-1) > 0, d, np.inf)      # its outside, not the dark lining
        if under:                                             # the cloth's closest point has to lie straight out from it, not off to a side
            t = cloth[j.ravel()]; at = np.repeat(c[body], j.shape[1], 0); sh, _ = _closest(at, co[tri[t]])
            to = (co[tri[t]] * sh[..., None]).sum(1) - at; far = np.linalg.norm(to, axis=1)
            d = np.where((far < under) & ((to * n[j.ravel()]).sum(1) > .8 * far * np.linalg.norm(n[j.ravel()], axis=1)), far, np.inf).reshape(d.shape)
        q = d.argmin(1); r = np.arange(len(body)); near = d[r, q] < .25; body, j = body[near], cloth[j[r, q][near]]
        if not len(body):
            continue
        a, b, q = (co[tri[j, k]] for k in range(3)); e1, e2 = b - a, q - a
        g11, g12, g22 = (e1 * e1).sum(1), (e1 * e2).sum(1), (e2 * e2).sum(1); det = np.maximum(g11 * g22 - g12 * g12, 1e-18)
        mid = c[body]
        for k in range(3):                                    # flat on the cloth's triangle; from its middle, so nothing smears far over the sheet
            v = co[tri[body, k]] - mid; x, y = (v * e1).sum(1), (v * e2).sum(1)
            u = np.clip(np.stack([(g22 * x - g12 * y) / det, (g11 * y - g12 * x) / det], 1), -1, 1)
            new = uv[j].mean(1) + u[:, :1] * (uv[j, 1] - uv[j, 0]) + u[:, 1:] * (uv[j, 2] - uv[j, 0])
            at = new if k == 0 else np.concatenate([at, new])
        uv[body] = at.reshape(3, len(body), 2).transpose(1, 0, 2); mat[body] = mat[j]
        log('dye: %d triangles of the legs in the colours of the cloth over them' % len(body))


def _skirt(co, W, part, specs, retail, log, pos=None):
    """a dress on retail's own skirt bones: each vertex of the parts takes the weights at the closest point of retail's dress
    (the triangles on bones named with `bones`, and those next to them), fading in over `y` (from, whole at). On the thighs and shins, as nearness had
    it, Ultimecia's split round each leg that kicked back. `out`: m further out from the hips, changing co (cloth that lies too
    close on what moves under it). `tuck`: (body parts, m): what lies under the cloth that far in, less near the skin that shows.
    `legs`: the share of the legs' own movement in it (a closed gown: they came through its front in a step and through its back in a kick), going over
    from one leg to the other round the middle. pos: {bone: where it is}. retail: (co, tri, [{bone: weight}]). Sleeves, hands stay"""
    from scipy.spatial import cKDTree
    rco, rtri, RW = retail
    hip = rco[[w.get('hip', 0) > .5 for w in RW]].mean(0) if any(sp.get('out') or sp.get('tuck') for sp in specs) else None
    for sp in specs:
        on = lambda b: sp['bones'] in b
        at = np.unique(rco.round(4), axis=0, return_inverse=True)[1].reshape(-1)[rtri]        # (one place, several vertices)
        own = np.array([any(map(on, w)) for w in RW])[rtri].any(1)
        t = rtri[own | (np.isin(at, at[own]).sum(1) > 1)]    # and the triangles joined to them: its front is on the thighs alone
        y1, y0 = sp.get('y', (1.02, 0.92))
        low = lambda w: sum(x for b, x in w.items() if on(b) or b == 'hip' or b.endswith(('_femur', '_tibia')))
        sel = [i for i in np.flatnonzero(np.isin(part, sp['parts'])) if co[i, 1] < y1 and low(W[i]) > .5]
        if not len(t) or not sel:
            log('skirt: parts %s: nothing to do' % sp['parts'])
            continue
        n = min(24, len(t))
        near = cKDTree(rco[t].mean(1)).query(co[sel], k=n)[1].reshape(len(sel), n)
        for i, js in zip(sel, near):
            sh, d = _closest(co[i], rco[t[js]])
            q = int(np.argmin(d)); f = min(1.0, (y1 - float(co[i, 1])) / (y1 - y0))
            m = {b: (1 - f) * x for b, x in W[i].items()}
            for v, s in zip(t[js[q]], sh[q]):
                for b, y in RW[v].items():
                    m[b] = m.get(b, 0.0) + f * float(s) * float(y)
            if sp.get('legs'):
                ss = lambda x: min(max(x, 0.), 1.) ** 2 * (3 - 2 * min(max(x, 0.), 1.))
                k = pos['l_tibia']
                l, shin = ss(.5 + float(co[i, 0]) * np.sign(k[0]) / .2), ss((k[1] + .1 - float(co[i, 1])) / .2)
                a = sp['legs'] * ss((y1 - float(co[i, 1])) / .25)
                m = {b: (1 - a) * x for b, x in m.items()}
                for side, q in (('l', l), ('r', 1 - l)):
                    for b, x in (('femur', 1 - shin), ('tibia', shin)):
                        m['%s_%s' % (side, b)] = m.get('%s_%s' % (side, b), 0.0) + a * q * x
            W[i] = {b: x for b, x in m.items() if x > 1e-3}
            if sp.get('out'):
                d = (co[i] - hip) * [1, 0, 1]
                co[i] += d * f * sp['out'] / max(np.linalg.norm(d), 1e-6)
        if sp.get('tuck'):
            body = np.flatnonzero(np.isin(part, sp['tuck'][0]))
            r = lambda p: np.linalg.norm((p - hip) * [1, 0, 1], axis=1)
            d, j = cKDTree(co[sel]).query(co[body])
            under = (d < .06) & (r(co[body]) < r(co[sel])[j])
            if under.any() and not under.all():
                b = body[under]
                rest = np.flatnonzero(~np.isin(part, list(sp['tuck'][0]) + list(sp['parts'])))   # and where another part is joined on
                seam = rest[cKDTree(co[body]).query(co[rest])[0] < 2e-4]
                fade = np.minimum(cKDTree(co[np.r_[body[~under], seam]]).query(co[b])[0] / .03, 1.0)
                co[b] -= (co[b] - hip) * [1, 0, 1] * (fade * np.minimum(sp['tuck'][1] / np.maximum(r(co[b]), 1e-6), .5))[:, None]
                log('skirt: %d body vertices tucked in under it' % under.sum())
        log('skirt: parts %s, %d vertices on the bones of retail\'s dress' % (sp['parts'], len(sel)))


def _bind(co, W, sw0, specs, src_pos, T, parent_of, canon, maps, tri, log):
    """whole NT chains (wings, coat skirts, a collar) onto the retail bones that do the same job: 'bones' {NT bone: retail
    bone, or (upper, lower, y0, y1): from the one to the other going down (GMO y)}, each with every NT bone under it up to
    the next one named. By nearness (_loose_weights) half of Sephiroth's and Kefka's EX wings stayed on the chest and the
    coat's hem on the hips, and they tore when the wing moved. 'turn' {NT bone: degrees about the front axis, seen from the
    front, counterclockwise}: that bone and all under it folded there first (NT rests Sephiroth's wing spread, retail's
    hangs). 'smooth': passes over the mesh. co: GMO space, changed in place"""
    for sp in specs:
        bones, turn = sp['bones'], sp.get('turn') or {}
        up = lambda b, named: next((x for x in _line(b, parent_of) if x in named), None)
        names = {b for w in sw0 for b in w}
        J = {b: from_world(_joint(b, src_pos, T, parent_of, canon, maps)) for b in turn}
        M = {}                                              # each bone's fold: its own and all those above it
        for b in names:
            m = np.eye(4)
            for t in _line(b, parent_of):
                if t in turn:
                    a = np.radians(turn[t]); r = np.eye(4)
                    r[:2, :2] = [[np.cos(a), -np.sin(a)], [np.sin(a), np.cos(a)]]
                    r[:3, 3] = J[t] - r[:3, :3] @ J[t]
                    m = r @ m
            M[b] = m
        own = {b: up(b, bones) for b in names}
        on = np.zeros(len(co), bool)
        for i, w in enumerate(sw0):
            f = sum(x for b, x in w.items() if own[b])
            if f <= 0.01:
                continue
            nw = {b: (1 - f) * y for b, y in W[i].items()} if f < 0.99 else {}
            y = co[i, 1]
            for b, x in w.items():
                g = own[b] and bones[own[b]]
                if not g:
                    continue
                if isinstance(g, str):
                    nw[g] = nw.get(g, 0.0) + x
                else:
                    k = float(np.clip((g[2] - y) / (g[2] - g[3]), 0, 1))
                    nw[g[0]] = nw.get(g[0], 0.0) + x * (1 - k)
                    nw[g[1]] = nw.get(g[1], 0.0) + x * k
            if turn:
                p = np.append(co[i], 1)
                co[i] = sum(x * (M[b] @ p)[:3] for b, x in w.items()) / sum(w.values())
            top = sorted(nw.items(), key=lambda kv: -kv[1])[:4]
            t = sum(x for _, x in top)
            W[i] = {b: x / t for b, x in top if x / t > 1e-4}
            on[i] = True
        if on.any() and sp.get('smooth', 6):
            _smooth_cloth(W, co, tri, on, 4, log, iters=sp.get('smooth', 6), what='bound')
        log('bind: %s: %d vertices' % (', '.join('%s -> %s' % kv for kv in list(bones.items())[:8]), int(on.sum())))


def _line(b, parent_of):
    """a bone and all above it"""
    while b is not None:
        yield b
        b = parent_of.get(b)


def _bone_map(co, W, sw0, specs, parent_of, gmo_pos, log, fade=0.08):
    """NT chains onto a retail loose bone the vertex match missed (Ultimecia's side strands: one piece with all her
    hair, so it never went whole; nearer her chest than the hair bones): a vertex's NT share on the chain `nt` (that
    bone and every bone under it) goes to `game`, faded in over `fade` x height below that bone's head (it pivots
    there), or over 'span': (from, to), heights in m. co: GMO space (y up)."""
    height = float(np.ptp(co[:, 1])) or 1.0
    for sp in specs:
        root, game = sp['nt'], sp['game']
        under = {b for b in parent_of if _under(b, root, parent_of)}
        fd = sp.get('fade', fade) * height   # 0: no pivot fade (Golbez's cape over his shoulders: on NT's upper-arm twist bones)
        top, low = sp.get('span') or (gmo_pos[game][1], gmo_pos[game][1] - fd)
        n = 0
        for i, w in enumerate(sw0):
            f = sum(x for b, x in w.items() if b in under) * (float(np.clip((top - co[i, 1]) / (top - low), 0, 1)) if top > low else 1.0)
            if f <= 0.01:
                continue
            nw = {b: (1 - f) * y for b, y in W[i].items()}
            nw[game] = nw.get(game, 0.0) + f
            top4 = sorted(nw.items(), key=lambda kv: -kv[1])[:4]
            t = sum(y for _, y in top4)
            W[i] = {b: y / t for b, y in top4 if y > 1e-4}
            n += 1
        log('bone map: %s -> %s, %d vertices' % (root, game, n))
        if sp.get('front'):
            _over_front(co, W, np.array([sum(x for b, x in w.items() if b in under) for w in sw0]), gmo_pos['head'][1], sp['front'], log)


def _over_front(co, W, share, top, gap, log):
    """A side strand laid over the chest, `gap` in front of it (Ultimecia's: NT rests it inside the body and its cloth simulation brings it out; 012
    has one stiff bone for it). From the head bone's height `top` down it swings forward, and hangs from the foremost place it lies on. co: GMO space, changed"""
    s = share > 0.5
    if not s.any():
        return
    aside = ('head', 'neck', 'hair', 'wing', 'arm', 'hand', 'fing')
    body = np.array([not any(a in max(w, key=w.get) for a in aside) for w in W]) & (share < 0.01)
    ys = np.arange(top, co[s, 1].min() - 0.02, -0.02)
    want, far = np.zeros(len(ys)), -np.inf
    for i, y in enumerate(ys):
        here = s & (abs(co[:, 1] - y) < 0.04)
        if not here.any():
            continue
        x, back = co[here, 0], co[here, 2].min()
        under = body & (abs(co[:, 1] - y) < 0.03) & (co[:, 0] > x.min() - 0.01) & (co[:, 0] < x.max() + 0.01)
        far = max(far - 0.003, co[under, 2].max() + gap if under.any() else -np.inf)     # (below the chest it falls back a little: 15 cm a metre)
        want[i] = max(far - back, 0.0)
    full = int(np.argmax(want > 0.8 * want.max()))
    want[:full + 1] = want[full] * (lambda t: t * t * (3 - 2 * t))(np.linspace(0, 1, full + 1))
    want = np.convolve(np.pad(want, 3, mode='edge'), np.ones(7) / 7, 'valid')
    co[:, 2] += np.interp(-co[:, 1], -ys, want, left=0.0) * share
    log('strand: laid over the chest, up to %.0f cm forward' % (100 * want.max()))


def _under(b, root, parent_of):
    while b is not None:
        if b == root:
            return True
        b = parent_of.get(b)
    return False


def _finger_bones(sk, ren, spec):
    """{source bone: 'Hand@game finger bone'} for the recipe's finger chains, the other hand's found by mirrored
    position (x -> -x)"""
    names = [ren.get(b.name, b.name) for b in sk.bones]
    pos = np.array([b.abs_pos for b in sk.bones])
    out = {}
    for hand, groups in spec.items():
        other = hand.replace('Right', 'Left') if 'Right' in hand else hand.replace('Left', 'Right')
        for game, ids in groups.items():
            ogame = ('l_' + game[2:]) if game.startswith('r_') else ('r_' + game[2:])
            for i in ids:
                b = 'bone_%d' % i
                if b not in names:
                    continue
                out[b] = '%s@%s' % (hand, game)
                m = pos[names.index(b)] * np.array([-1.0, 1, 1])
                j = int(np.argmin(np.linalg.norm(pos - m, axis=1)))
                if np.linalg.norm(pos[j] - m) < 0.5:
                    out[names[j]] = '%s@%s' % (other, ogame)
    return out


def _rot_about(J, axis, deg):
    """4x4: rotation by deg about `axis` through the point J"""
    a = np.asarray(axis, float); a = a / np.linalg.norm(a)
    t = np.radians(deg); c, s_ = np.cos(t), np.sin(t)
    K = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
    R = np.eye(3) * c + s_ * K + (1 - c) * np.outer(a, a)
    M = np.eye(4); M[:3, :3] = R; M[:3, 3] = J - R @ J
    return M


HELPERS = ('arm_help',)                                       # retail twist helpers: the fit's own forearm share does that


def _region(core_name):
    """a retail core bone -> the body region whose loose bones its pieces may take (see _loose_weights)"""
    if core_name in ('head', 'hip'):
        return core_name
    for s_ in ('l_', 'r_'):
        if core_name in (s_ + 'uparm', s_ + 'foarm', s_ + 'hand') or core_name.startswith(s_ + 'fing'):
            return s_ + 'arm'
        if core_name in (s_ + 'femur', s_ + 'tibia', s_ + 'foot', s_ + 'toe'):
            return s_ + 'leg'
    return 'torso'


def _may_take(anchor, region):
    """a piece hung from `anchor` may go onto a loose bone of `region`: a limb's only onto its own limb's (Jecht's pants
    and feathers hang from his thighs, not from the hip cloth), the head's onto the head's or the torso's (Kain's turban
    tail is on retail's chest: 'torso hair'; Terra's ponytail is not on her cape's), the torso's onto any but the head's
    (Terra's cape swung with her ponytail), the hip's onto the hip's and the legs'"""
    if anchor is None or anchor == region:
        return True
    if anchor == 'head':
        return region == 'torso hair'
    if anchor == 'hip':                                           # not the chest's: the Emperor's tabard not onto his
        return region in ('l_leg', 'r_leg')                       # cape's edges, flung out wide (Tidus's chain: r_femur's)
    return anchor == 'torso' and region != 'head'


def _anchors(sw0, own, parent_of, canon):
    """each NT vertex's region (_region): where the NT bone that swings it (its largest outside `own`, else its largest)
    hangs, by its first canonical ancestor"""
    memo = {}

    def up(b):
        if b not in memo:
            x = b
            while x is not None and x not in canon:
                x = parent_of.get(x)
            memo[b] = _region(F.WEIGHT_MAP.get(canon[x], '')) if x is not None else None
        return memo[b]
    out = []
    for w in sw0:
        loose = {b: x for b, x in w.items() if b not in own and 'ToeBase' not in b}
        pick = loose or w
        out.append(up(max(pick, key=pick.get)) if pick else None)
    return np.array(out, dtype=object)


def _loose_bone(b):
    """one of retail's extra bones, the ones the game swings or bends (capes, cloth, hair, tails ...)"""
    core = set(F.WEIGHT_MAP.values()) | {s_ + x for s_ in ('l_', 'r_') for x in ('fing1a', 'fing3b')} | {'root'}
    return b not in core and not any(h in b for h in HELPERS)


def _retail_regions(ch):
    """retail bone name -> the region (_region) of its first core ancestor; a hair bone on the torso (Kain's turban
    tail and back hair hang from his chest) is 'torso hair'"""
    names = [b.name for b in ch.bones]
    core = set(F.WEIGHT_MAP.values())
    out = {}
    for i, b in enumerate(ch.bones):
        j = i
        while j >= 0 and names[j] not in core:
            j = ch.bones[j].parent
        out[names[i]] = _region(names[j]) if j >= 0 else 'torso'
        if out[names[i]] == 'torso' and any(h in names[i] for h in ('hair', 'turban')):
            out[names[i]] = 'torso hair'
    return out


def _loose_weights(src, co, sw0, own, rig_bytes, gmo_pos, log, near=0.035, keep=4, chain=True, fixed=None, near_face=None, cloth=None, anchor=None, anchor_parts=None, loose_from=(), smooth=4, swing=None):
    """retail's extra bones (capes, cloth, skirts, hair, tails, ribbons, toes: the ones the game swings or bends) onto
    the NT vertices that hang there. The fit gives an NT vertex only the core bones and fingers, so NT's own cloth /
    hair bones were folded into their parents and those pieces moved rigidly. Only vertices NT weights to bones of its
    own outside `own` (the recipe's canonical and finger bones) take part, so faces and skin keep their weights. A
    connected piece of the mesh goes over whole or not at all: it does when a third of those vertices are within
    `near` x the rig's height of retail vertices on extra bones; each vertex then takes the blend of its 4 nearest
    such retail vertices' weights (in proportion to its own NT share on extra bones). Toes: NT's ToeBase share goes
    to l_toe / r_toe. `loose_from`: retail weapon-slot parts that are cloth to match too (Cloud of Darkness's cape is her
    wep2, on the mant bones: with every wep part left out her NT cape found no swing bones). `swing`: the vertices of NT's capes that
    hang from the body's bones at the top and flare out past the chain's reach below (the hem of Bartz's stayed on his chest). co: GMO space."""
    import re
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    from scipy.spatial import cKDTree
    from .weapons import rig_parts
    parts, _rch = rig_parts(rig_bytes, lambda nm: not re.match(r'^wep\d+$', nm or '') or nm in loose_from)
    R = np.concatenate([p[1] for p in parts.values()])
    RW = sum((p[2] for p in parts.values()), [])
    reg_of = _retail_regions(_rch)
    is_x = _loose_bone
    xr = np.array([sum(x for b, x in w.items() if is_x(b)) >= 0.25 for w in RW])
    rreg = np.array([reg_of[max(((b, x) for b, x in w.items() if is_x(b)), key=lambda kv: kv[1], default=('root', 0))[0]] for w in RW], dtype=object)
    rtoe = np.array([sum(x for b, x in w.items() if b.endswith('_toe')) >= 0.25 for w in RW])
    W = src.weights
    toes = 0
    for side, s_ in (('Left', 'l_'), ('Right', 'r_')):
        if s_ + 'toe' not in gmo_pos:
            continue
        for i, w in enumerate(sw0):
            t = w.get(side + 'ToeBase', 0.0)
            if t > 0 and s_ + 'foot' in W[i]:
                t = min(t, W[i][s_ + 'foot'])
                W[i][s_ + 'foot'] -= t
                W[i][s_ + 'toe'] = W[i].get(s_ + 'toe', 0.0) + t
                toes += 1
    share = np.array([sum(x for b, x in w.items() if b not in own and 'ToeBase' not in b) for w in sw0])
    W0 = [dict(w) for w in W]                                 # (before the loose bones: _one_region)
    if cloth is not None:                                     # NT cloth-sim parts: NT swings them itself, wholly (Kain's wraps)
        share = np.where(cloth, 1.0, share)
        log('loose bones: %d vertices of NT cloth-sim parts take part' % int(cloth.sum()))
    if not xr.any():
        log('loose bones: retail has none; %d toe vertices' % toes)
        return
    height = float(np.ptp(R[:, 1])) or 1.0
    r1 = near * height
    d_all, j_all = cKDTree(R).query(co)
    if anchor is None:
        anchor = np.full(len(co), None, dtype=object)
    elif cloth is not None and cloth.any():                   # an NT cloth part hangs from where most of it does: Golbez's cape
        from collections import Counter                       # top, on NT shoulder twist bones, counted as the arms' and stayed on them
        anchor = anchor.copy()
        pid = src.attrs['part']
        for q in np.unique(pid[cloth]):
            sel = cloth & (pid == q)
            main = Counter(anchor[sel].tolist()).most_common(1)[0][0]
            if main in ('torso', 'hip', 'head'):              # (not a limb's: Terra's alt sash, mostly on NT thigh bones, then
                anchor[sel] = main                            #  lost her hip cloth bones)
    for q, g in (anchor_parts or {}).items():                 # the recipe's `anchor`: part -> region (Terra's alt sash ends onto
        anchor = anchor.copy(); anchor[src.attrs['part'] == q] = g   # her back cape chain, which NT's alt has no cape for)
    Rx, RWx = R, RW
    dx = np.full((len(co), 4), np.inf); jx = np.zeros((len(co), 4), int)
    ok_r = np.zeros(len(co), bool)                            # the nearest retail vertex is one on loose bones this vertex may take
    for g in set(anchor.tolist()):
        sel = anchor == g
        may = xr & np.array([_may_take(g, r) for r in rreg])
        if not str(g).endswith('_leg'):                       # (a long hem is not the foot's)
            may &= ~rtoe
        if may.sum() < 4:
            continue
        ok_r[sel] = may[j_all[sel]]
        dq, jq = cKDTree(R[may]).query(co[sel], k=4)
        dx[sel], jx[sel] = dq, np.flatnonzero(may)[jq]
    n = len(co)
    e = np.concatenate([src.tri[:, [0, 1]], src.tri[:, [1, 2]], src.tri[:, [2, 0]]])
    k, lab = connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(n, n)), directed=False)
    hang = share > 0.05
    if fixed is not None:                                     # (faces and skin: see fit_body)
        hang &= ~fixed
    if near_face is not None:                                 # small pieces on the face (lashes, brows) stay with the head
        lo = np.full((k, 3), np.inf); hi = np.full((k, 3), -np.inf)
        np.minimum.at(lo, lab, co); np.maximum.at(hi, lab, co)
        on = np.bincount(lab, weights=near_face, minlength=k) / np.maximum(np.bincount(lab, minlength=k), 1)
        face_bits = (on >= 0.8) & ((hi - lo).max(1) < 0.03 * float(np.ptp(R[:, 1]) or 1.0))
        log('loose bones: %d small pieces on the face stay with the head (%d vertices)' % ((face_bits & (np.bincount(lab, weights=hang, minlength=k) > 0)).sum(), (hang & face_bits[lab]).sum()))
        hang &= ~face_bits[lab]
    if os.environ.get('NTMOD_LOOSE_DEBUG'):
        from collections import Counter
        nb = Counter(b for w in sw0 for b, x in w.items() if x > 0.05 and b not in own and 'ToeBase' not in b)
        log('  loose debug: %d hanging NT vertices, %d retail extra vertices; NT extra bones %s'
            % (hang.sum(), xr.sum(), ' '.join('%s:%d' % kv for kv in nb.most_common(20))))
        log('  loose debug: hanging parts %s' % ' '.join('%d:%d' % kv for kv in Counter(src.attrs['part'][hang].tolist()).most_common(30)))
    vote = hang & (d_all < r1) & ok_r
    per = np.bincount(lab, weights=vote, minlength=k) / np.maximum(np.bincount(lab, weights=hang, minlength=k), 1)
    take = hang & (per[lab] >= 1 / 3)
    limb = np.array([a not in (None, 'torso') for a in anchor])   # (a limb's vertex in a piece taken whole: only near its own limb's loose bones)
    take &= ~limb | (dx[:, 0] < 4 * r1)
    used = {}
    for i in np.flatnonzero(take):
        iw = 1.0 / np.maximum(dx[i], 1e-6)
        mix = {}
        for x, j in zip(iw / iw.sum(), jx[i]):
            for b, y in RWx[j].items():
                mix[b] = mix.get(b, 0.0) + x * y
        f = min(1.0, share[i])
        w = {b: (1 - f) * y for b, y in W[i].items()}
        for b, y in mix.items():
            w[b] = w.get(b, 0.0) + f * y
        top = sorted(w.items(), key=lambda kv: -kv[1])[:keep]
        t = sum(y for _, y in top)
        W[i] = {b: y / t for b, y in top if y > 1e-4}
        for b in W[i]:
            if is_x(b):
                used[b] = used.get(b, 0) + 1
    log('loose bones: %d vertices in %d of %d pieces onto %d retail bones (%s), %d toe vertices'
        % (take.sum(), len(set(lab[take])), len(set(lab[hang])), len(used),
           ' '.join('%s:%d' % kv for kv in sorted(used.items(), key=lambda kv: -kv[1])[:12]), toes))
    used_x = {b for w, x_ in zip(RW, xr) if x_ for b, x in w.items() if x > 0.05 and is_x(b)}
    if chain:
        _chain_weights(co, W, sw0, own, rig_bytes, gmo_pos, is_x, used_x, hang & ~take, height, log, keep, share=share, cloth=cloth,
                       anchor=anchor, reg_of=reg_of, piece=(lab, hang, take), swing=swing)
    _one_region(W, W0, lab, is_x, reg_of, log)
    if cloth is not None and cloth.any() and not os.environ.get('NTMOD_NO_SMOOTH'):
        _smooth_cloth(W, co, src.tri, cloth & np.array([any(is_x(b) for b in w) for w in W]), keep, log, iters=smooth)
    hair = src.attrs['hair'] > 0 if 'hair' in src.attrs else np.zeros(n, bool)
    if fixed is not None:
        hair &= ~fixed
    if hair.any() and not os.environ.get('NTMOD_NO_SMOOTH'):
        _smooth_cloth(W, co, src.tri, hair, keep, log, iters=30, what='hair')


def _smooth_cloth(W, co, tri, cloth, keep, log, iters=4, what='cloth'):
    """NT cloth-sim parts' weights averaged with their mesh neighbours': the vertex match and the chain each give a
    vertex one strip of the cape's bones, so side by side strips (the Emperor's b_mant / l_mant2 / r_mant2) tore into
    flat shards when the cape flared. Hair too, with more passes: retail's few long triangles ramp from the head to a
    hair bone, the match's nearest vertices switched in one step (a kink in Sephiroth's and Tifa's locks). Only those on loose bones (not NT's cloth on Kain's arms). Vertices at one place (UV seams) count as one; the rest keep theirs."""
    from scipy.sparse import coo_matrix, identity, diags
    from .motion import places
    inv = places(co, W)[1]; m = int(inv.max()) + 1
    bones = sorted({b for w in W for b in w})
    col = {b: q for q, b in enumerate(bones)}
    M = np.zeros((m, len(bones)))
    for i, w in enumerate(W):
        for b, x in w.items():
            M[inv[i], col[b]] += x
    M /= np.maximum(M.sum(1, keepdims=True), 1e-12)
    e = inv[np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]])]
    on = np.zeros(m, bool); on[inv[cloth]] = True
    e = e[on[e[:, 0]] & on[e[:, 1]]]                          # among themselves: the body's hip not down Kain's tail
    A = coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(m, m)).tocsr()
    A = ((A + A.T) > 0).astype(float) + identity(m)
    A = diags(1.0 / np.asarray(A.sum(1)).ravel()) @ A
    for _ in range(iters):
        M[on] = (A @ M)[on]
    for i in np.flatnonzero(cloth):
        r = M[inv[i]]; top = np.argsort(-r)[:keep]; t = r[top].sum()
        W[i] = {bones[q]: r[q] / t for q in top if r[q] / t > 1e-4}
    log('%s weights smoothed: %d vertices, %d passes' % (what, int(cloth.sum()), iters))


def _one_region(W, W0, lab, is_x, reg_of, log):
    """a piece the loose bones gave both head and torso bones keeps its main one's (Terra's ponytail tip took her cape's,
    and tore off it): the others' share goes back to the vertex's weights from before"""
    tally = {}
    for i, w in enumerate(W):
        for b, x in w.items():
            if is_x(b) and reg_of.get(b) in ('head', 'torso', 'torso hair'):
                t = tally.setdefault(lab[i], {})
                t[reg_of[b]] = t.get(reg_of[b], 0.0) + x
    fixed = 0
    for i, w in enumerate(W):
        t = tally.get(lab[i])
        if not t or len(t) < 2:
            continue
        drop = min(t, key=t.get)
        gone = sum(x for b, x in w.items() if is_x(b) and reg_of.get(b) == drop)
        if gone <= 0:
            continue
        nw = {b: x for b, x in w.items() if not (is_x(b) and reg_of.get(b) == drop)}
        for b, x in W0[i].items():                            # the dropped share back on the bones it had before
            nw[b] = nw.get(b, 0.0) + gone * x / max(sum(W0[i].values()), 1e-9)
        top = sorted(nw.items(), key=lambda kv: -kv[1])[:4]
        tot = sum(x for _, x in top)
        W[i] = {b: x / tot for b, x in top if x > 1e-4}
        fixed += 1
    if fixed:
        log('loose bones: %d vertices of pieces on both head and torso bones kept to one' % fixed)


def _chain_weights(co, W, sw0, own, rig_bytes, gmo_pos, is_x, used_x, rest, height, log, keep, near=0.12, share=None, cloth=None, anchor=None, reg_of=None, piece=None, swing=None):
    """the hanging vertices the vertex match left (NT's cape / coat / ribbon is longer or wider than retail's, so too
    few of its vertices lie on retail's): each goes onto the nearest segment (bone head -> child head) of a retail
    extra bone that retail skins vertices to, within `near` x height, blended with the bone's parent near its head
    and with its child near its tail, in proportion to its NT share on extra bones (`share`: NT's cloth-sim parts
    whole). An NT cloth-sim vertex (`cloth`) goes even when a body bone is nearer: NT swings it (Kain's head-wrap tail,
    lying on his back)."""
    from .body import Character
    from .weapons import rig_parts
    ch = Character.load(rig_bytes)
    names = [b.name for b in ch.bones]
    far_on = {}                                        # bone -> its retail vertex (weight > 0.3) farthest from its head
    for _pi, RP, RWp in rig_parts(rig_bytes, lambda nm: True)[0].values():
        for v, w in zip(RP, RWp):
            for b, x in w.items():
                if x > 0.3 and b in gmo_pos and (b not in far_on or np.linalg.norm(v - gmo_pos[b]) > np.linalg.norm(far_on[b] - gmo_pos[b])):
                    far_on[b] = v
    kids = {}
    for i, b in enumerate(ch.bones):
        if b.parent >= 0:
            kids.setdefault(names[b.parent], []).append(names[i])
    seg, core = [], []                                 # (bone, parent, child or None, head, tail); body bones' (head, tail)
    for i, b in enumerate(ch.bones):
        r = names[i]
        if b.parent < 0:
            continue
        par = names[b.parent]
        h0 = gmo_pos[r]
        if not is_x(r):
            for c in kids.get(r, []) or [None]:
                if c is None or not is_x(c):
                    core.append((h0, gmo_pos[c] if c else h0 + 0.5 * (h0 - gmo_pos[par])))
            continue
        if r not in used_x or r.endswith('_toe'):
            continue
        while ch.bones[names.index(par)].parent >= 0 and np.linalg.norm(gmo_pos[par] - h0) < 1e-4:   # a helper at the same place
            par = names[ch.bones[names.index(par)].parent]                                         # (Kain's b_turban_c): its parent
        cs = [c for c in kids.get(r, []) if is_x(c) and np.linalg.norm(gmo_pos[c] - h0) > 1e-4]
        for c in cs:
            seg.append((r, par, c, h0, gmo_pos[c]))
        if not cs:                                     # no child: to the farthest retail vertex on it; none skinned mostly
            far = far_on.get(r)                        # to it (the Emperor's l/r_mant1a, flung out wide): it takes none
            if far is not None:
                seg.append((r, par, None, h0, far))
    idx = np.flatnonzero(rest)
    if not seg or not len(idx):
        return
    P = co[idx]

    def nearest(H, T):
        A = np.array(H); D = np.array(T) - A
        L2 = np.maximum((D * D).sum(1), 1e-12)
        t = np.clip(((P[:, None, :] - A[None]) * D[None]).sum(2) / L2[None], 0, 1)
        return t, np.linalg.norm(P[:, None, :] - (A[None] + t[..., None] * D[None]), axis=2)
    t, dist = nearest([s_[3] for s_ in seg], [s_[4] for s_ in seg])
    if anchor is not None and reg_of is not None:             # only the loose bones of the vertex's own limb (_may_take)
        sr = [reg_of.get(s_[0], 'torso') for s_ in seg]
        for g in set(anchor[idx].tolist()):
            rows = np.flatnonzero(anchor[idx] == g)
            bad = [q for q, r in enumerate(sr) if not _may_take(g, r)]
            if bad:
                dist[np.ix_(rows, bad)] = np.inf
        if cloth is not None and piece is not None:            # an NT cloth piece on one family only, the cape's or the turban's: the
            sr = np.array(sr, dtype=object); near_r = sr[dist.argmin(1)]   # middle of Kain's traveller cape went onto the turban tail's
            for q in np.unique(piece[0][idx[cloth[idx]]]):     # bone, _one_region sent it back to the chest, and it stood out as a box
                rows = np.flatnonzero(cloth[idx] & (piece[0][idx] == q))
                a, b = ((near_r[rows] == g).sum() for g in ('torso', 'torso hair'))
                if a and b:
                    dist[np.ix_(rows, np.flatnonzero(sr == ('torso hair' if a >= b else 'torso')))] = np.inf
                    log('loose bones by chain: a cloth piece of %d vertices kept to %s bones (%d nearer the others)' % (len(rows), 'torso' if a >= b else 'torso hair', min(a, b)))
    j = dist.argmin(1)
    # a vertex nearer a body bone than any swinging one stays (Tifa's bangs: nearer her head than her back hair's chain)
    dcore = nearest([c[0] for c in core], [c[1] for c in core])[1].min(1) if core else np.full(len(idx), np.inf)
    dj = dist[np.arange(len(idx)), j]
    # an NT cloth-sim vertex has no reach limit while the chain is nearer than the body: NT's capes flare out behind at
    # rest (its sim drops them), so their lower half lay past the reach and stayed on the chest, torn off the top
    far_ok = cloth[idx] if cloth is not None else np.zeros(len(idx), bool)
    if swing is not None:
        far_ok = far_ok | swing[idx]
    if anchor is not None:                                    # (capes hang from the chest: not Tidus's hip chain, torn)
        far_ok = far_ok & (anchor[idx] == 'torso')
    reach = np.full(len(idx), near * height)
    if anchor is not None:                                    # (a sleeve's lowest corner: Yuna's lay 2 cm past it, stayed on her
        reach[np.isin(anchor[idx], ('l_arm', 'r_arm'))] = 0.16 * height   # forearm and stood out as a spike)
    ok = ((dj <= reach) | far_ok) & (dj <= dcore)
    # an NT cloth-sim vertex goes even when a body bone is nearer (Kain's turban tail lies on his back) when retail's own
    # vertices on that bone are near it: not the Emperor's front tabard onto the cape chain behind him
    if cloth is not None:
        from scipy.spatial import cKDTree
        trees = {}
        for _pi, RP, RWp in rig_parts(rig_bytes, lambda nm: True)[0].values():
            for b in {s_[0] for s_ in seg}:
                sel = [q for q, w in enumerate(RWp) if w.get(b, 0) > 0.3]
                if sel:
                    trees.setdefault(b, []).append(RP[sel])
        trees = {b: cKDTree(np.concatenate(v)) for b, v in trees.items()}
        for k in np.flatnonzero(~ok & cloth[idx] & (dj <= near * height)):
            t_ = trees.get(seg[j[k]][0])
            if t_ is not None and t_.query(P[k])[0] < 0.06 * height:
                ok[k] = True
        if os.environ.get('NTMOD_LOOSE_DEBUG'):
            cv = cloth[idx]
            log('  chain debug: cloth %d, near a segment %d, nearer than the body %d, taken %d; segments %s' % (cv.sum(), (cv & (dj <= near * height)).sum(), (cv & (dj <= dcore)).sum(), (cv & ok).sum(), sorted({seg[q][0] for q in j[cv]})))
    if piece is not None and cloth is not None:    # an NT cloth piece half on loose bones goes whole (Terra's alt sash
        lab, hang, take = piece                    # tip stayed on her hip, by her thigh: no physics there)
        got = take.astype(float); got[idx[ok]] = 1.0
        k_ = int(lab.max()) + 1
        frac = np.bincount(lab, weights=got * hang, minlength=k_) / np.maximum(np.bincount(lab, weights=hang, minlength=k_), 1)
        more = ~ok & cloth[idx] & (frac[lab[idx]] >= 0.5) & np.isfinite(dj)
        ok |= more
        if more.any():
            log('loose bones by chain: %d vertices of cloth pieces taken whole' % more.sum())
    moved, on = 0, {}
    for k, i in enumerate(idx):
        if not ok[k]:
            continue
        r, par, c, _, _ = seg[j[k]]
        tt = t[k, j[k]]
        if tt < 0.5:
            mix = {par: 0.5 - tt, r: 0.5 + tt}
        elif c:
            mix = {r: 1.5 - tt, c: tt - 0.5}
        else:
            mix = {r: 1.0}
        f = min(1.0, share[i] if share is not None else sum(x for b, x in sw0[i].items() if b not in own and 'ToeBase' not in b))
        w = {b: (1 - f) * y for b, y in W[i].items()}
        for b, y in mix.items():
            w[b] = w.get(b, 0.0) + f * y
        top = sorted(w.items(), key=lambda kv: -kv[1])[:keep]
        tot = sum(y for _, y in top)
        W[i] = {b: y / tot for b, y in top if y > 1e-4}
        moved += 1
        on[r] = on.get(r, 0) + 1
    log('loose bones by chain: %d more vertices (%s)' % (moved, ' '.join('%s:%d' % kv for kv in sorted(on.items(), key=lambda kv: -kv[1])[:16])))


def _thumbs_to_retail(co, weights, rig_bytes, gmo_pos, log, skip=()):
    """each NT thumb turned about 012's thumb joint (fing1a) to point where retail's does, seen from that joint (the
    centroids of the vertices on fing1a). NT's rest thumb splays ~60 deg out from the hand; retail's lies along the
    index finger, and 012's motions only turn fing1a: on a hand raised to a gunblade the splayed thumb lay along the
    top of the handle. A vertex turns by its weight on fing1a. co: GMO space, changed in place"""
    import re
    from .weapons import rig_parts, _rot
    parts, _ = rig_parts(rig_bytes, lambda nm: not re.match(r'^wep\d+$', nm or ''))
    R = np.concatenate([p[1] for p in parts.values()])
    RW = sum((p[2] for p in parts.values()), [])
    for s_ in ('r_', 'l_'):
        b = s_ + 'fing1a'
        if b not in gmo_pos or s_ in skip:                     # (fitted to retail's pose: _grip_to_retail)
            continue
        j = np.asarray(gmo_pos[b], float)
        nt = np.array([w.get(b, 0.0) for w in weights])
        rt = np.array([w.get(b, 0.0) for w in RW])
        if (nt > 0.5).sum() < 3 or (rt > 0.5).sum() < 3:
            continue
        u = co[nt > 0.5].mean(0) - j
        v = R[rt > 0.5].mean(0) - j
        ax = np.cross(u, v)
        if np.linalg.norm(ax) < 1e-9:
            continue
        ang = np.arccos(np.clip(u @ v / np.linalg.norm(u) / np.linalg.norm(v), -1, 1))
        if np.degrees(ang) > 75:                               # not a thumb to thumb match (Onion Knight's gauntlet: 97-117)
            log('thumb %s: left (retail\'s is %.0f deg away: too different to match)' % (s_[0], np.degrees(ang)))
            continue
        for i in np.flatnonzero(nt > 0):
            co[i] = j + _rot(ax, ang * min(1.0, nt[i])) @ (co[i] - j)
        log('thumb %s: turned %.0f deg about %s to retail\'s' % (s_[0], np.degrees(ang), b))


def _hand_check(co, weights, rig_bytes, gmo_pos, log):
    """logged: how far the fitted hands' fingers and thumbs (the centroids of the vertices on fing3b / fing1a, seen
    from the hand bone, GMO space) point from retail's"""
    import re
    from .weapons import rig_parts
    parts, _ = rig_parts(rig_bytes, lambda nm: not re.match(r'^wep\d+$', nm or ''))
    R = np.concatenate([p[1] for p in parts.values()])
    RW = sum((p[2] for p in parts.values()), [])

    def centroid(P, W, b):
        sel = [i for i, w in enumerate(W) if w.get(b, 0) > 0.5]
        return P[sel].mean(0) if sel else None
    if os.environ.get('NTMOD_HAND_DUMP'):                     # debug: the hands' vertices for a plot
        pick = lambda P, W: [i for i, w in enumerate(W) if any(k[2:] in ('hand', 'fing1a', 'fing3b') for k in w)]
        a, b = pick(co, weights), pick(R, RW)
        np.savez(os.environ['NTMOD_HAND_DUMP'], nt=co[a], ntb=[max(weights[i], key=weights[i].get) for i in a],
                 rt=R[b], rtb=[max(RW[i], key=RW[i].get) for i in b],
                 wep=np.concatenate([p[1] for p in rig_parts(rig_bytes, lambda nm: bool(re.match(r'^wep\d+$', nm or '')))[0].values()] or [np.zeros((0, 3))]),
                 **{k: np.asarray(v, float) for k, v in gmo_pos.items() if k[2:] in ('hand', 'foarm', 'fing1a', 'fing3b', 'wep')})
    for s_ in ('r_', 'l_'):
        h = np.asarray(gmo_pos[s_ + 'hand'], float)
        out = []
        for b in ('fing3b', 'fing1a'):
            a, c = centroid(co, weights, s_ + b), centroid(R, RW, s_ + b)
            if a is None or c is None:
                out.append('%s -' % b)
                continue
            u, v = a - h, c - h
            out.append('%s %.0f deg' % (b, np.degrees(np.arccos(np.clip(u @ v / np.linalg.norm(u) / np.linalg.norm(v), -1, 1)))))
        el = np.asarray(gmo_pos[s_ + 'foarm'], float)
        a = h - el; L = np.linalg.norm(a); a = a / L
        past = [w for p_, w in zip(co, weights) if (p_ - el) @ a / L > 1.05 and (s_ + 'hand' in w or s_ + 'foarm' in w)]
        fa = [w.get(s_ + 'foarm', 0.0) for w in past]
        rpast = [w.get(s_ + 'foarm', 0.0) for p_, w in zip(R, RW) if (p_ - el) @ a / L > 1.05 and (s_ + 'hand' in w or s_ + 'foarm' in w)]
        out.append('past the wrist: NT %d vertices %.2f on the forearm (max %.2f), retail %d %.2f'
                   % (len(fa), np.mean(fa) if fa else 0, max(fa, default=0), len(rpast), np.mean(rpast) if rpast else 0))
        log('hand check %shand: NT vs retail %s' % (s_, ', '.join(out)))


def _hand_points(sk, ren, canon, T):
    """{'Left' / 'Right': (knuckles, thumb root)} of the source hands (world, after T): the roots of the finger chains
    mapped to fing3b (their mean) and of the thumb chain (fing1a). Hands without both are left out."""
    names = [ren.get(b.name, b.name) for b in sk.bones]
    pos = {n: T[:3, :3] @ to_world(b.abs_pos) + T[:3, 3] for n, b in zip(names, sk.bones)}
    parent = {n: names[b.parent] if b.parent >= 0 else None for n, b in zip(names, sk.bones)}
    out = {}
    for side, s in (('Left', 'l_'), ('Right', 'r_')):
        roots = {}
        for key in ('fing3b', 'fing1a'):
            grp = {b for b, t in canon.items() if t == '%sHand@%s%s' % (side, s, key) and b in pos}
            r = [b for b in grp if parent[b] not in grp]
            if r:
                roots[key] = np.mean([pos[b] for b in r], 0)
        if len(roots) == 2:
            out[side] = (roots['fing3b'], roots['fing1a'])
    return out


def _held_hands(rig_bytes, spec):
    """the hands that hold a weapon in the rig (a wepN part on an r_wep* / l_wep* bone); spec['hands'] overrides.
    An empty hand is left open: retail's rests relaxed, and curled NT fingers made a fist of it (Squall's left)"""
    if 'hands' in spec:
        return set(spec['hands'])
    from .weapons import rig_slots, hand_bone
    out = set()
    for _, _, w in rig_slots(rig_bytes)[0].values():
        b = hand_bone(w)
        if 'wep' in b and b[:2] in ('r_', 'l_'):
            out.add('RightHand' if b[0] == 'r' else 'LeftHand')
    return out


def _hand_bones(sk, ren, canon, T):
    """(names, index, J: joint positions (world, after T), groups {'LeftHand@l_fing3b': [source bones]}, handed)"""
    names = [ren.get(b.name, b.name) for b in sk.bones]
    index = {n: i for i, n in enumerate(names)}
    J = {n: T[:3, :3] @ to_world(b.abs_pos) + T[:3, 3] for n, b in zip(names, sk.bones)}
    groups = {}
    for b, tgt in canon.items():
        if '@' in tgt:
            groups.setdefault(tgt, []).append(b)
    # +1 if (up x forward) points left, as in a right-handed frame: forward from the heels to the toes
    fwd = sum(J[s + 'ToeBase'] - J[s + 'Foot'] for s in ('Left', 'Right'))
    lat = J['LeftUpLeg'] - J['RightUpLeg']
    handed = 1.0 if np.cross([0, 0, 1.0], fwd) @ lat >= 0 else -1.0
    return names, index, J, groups, handed


def _finger_chains(sk, names, index, groups, hand):
    """(finger chains, thumb chains) of a hand: root to tip lists of source bones"""
    def chains(ids):
        ids = set(ids)
        out = []
        for r in sorted(ids, key=lambda n: index[n]):
            if names[sk.bones[index[r]].parent] in ids:
                continue
            ch, cur = [r], r
            while True:
                kid = next((n for n in ids if names[sk.bones[index[n]].parent] == cur), None)
                if kid is None:
                    break
                ch.append(kid); cur = kid
            out.append(ch)
        return out
    fingers = sorted(k for k in groups if k.startswith(hand + '@') and not k.endswith('1a'))
    thumbs = sorted(k for k in groups if k.startswith(hand + '@') and k.endswith('1a'))
    if not fingers or not thumbs:
        return [], []
    return chains(sum((groups[k] for k in fingers), [])), chains(sum((groups[k] for k in thumbs), []))


def _tip(J, ch):
    return J[ch[-1]] + (J[ch[-1]] - J[ch[-2]]) * 0.8 if len(ch) > 1 else J[ch[-1]]


def _chain_x(J, ch, N, degs, M=None):
    """{bone: 4x4} bending chain ch toward the palm normal N by degs per joint (the last repeats), after M"""
    M = np.eye(4) if M is None else M
    out = {}
    for k, b in enumerate(ch):
        d = (J[ch[k + 1]] if k + 1 < len(ch) else _tip(J, ch)) - J[b]
        L = np.cross(d, N)
        if np.linalg.norm(L) < 1e-9:
            L = np.cross(d, [0, 0, 1.0])
        Jk = (M @ np.append(J[b], 1))[:3]
        M = _rot_about(Jk, (M[:3, :3] @ L), degs[min(k, len(degs) - 1)]) @ M
        out[b] = M
    return out


def _palm(J, fch, thumb, hand, handed):
    """the palm's side, by anatomy: fingers d (wrist to knuckles) and thumb t give the palm t x d on a right hand,
    d x t on a left one (in a right-handed frame; `handed` corrects for the frame)"""
    d = np.mean([J[ch[0]] for ch in fch], 0) - J[hand]
    t = _tip(J, thumb) - J[hand]
    palm = (np.cross(t, d) if hand == 'RightHand' else np.cross(d, t)) * handed
    # square to the knuckle row: a thumb hangs forward of the palm, and from it alone the palm came out 51 degrees off,
    # so every finger curled slantwise (Kain's never closed round his spear)
    if len(fch) > 1:
        row = np.cross(max((J[a[0]] - J[b[0]] for a in fch for b in fch), key=np.linalg.norm), d)
        if np.linalg.norm(row) > 1e-9:
            palm = row * np.sign(row @ palm)
    return palm / np.linalg.norm(palm)


def _apply_x(co, weights, X, rows=None):
    """co moved by the bone transforms X, blended by each vertex's weights (bones without one stay); -> new array"""
    out = co.copy()
    for i in (range(len(co)) if rows is None else rows):
        w = weights[i]
        if not any(b in X for b in w):
            continue
        acc = np.zeros(3); tot = 0.0
        p = np.append(co[i], 1)
        for b, x in w.items():
            acc += x * ((X[b] @ p)[:3] if b in X else co[i]); tot += x
        if tot > 0:
            out[i] = acc / tot
    return out


def _curl_fingers(src, sk, ren, canon, T, spec, hands=('RightHand', 'LeftHand'), log=print, bone_palm=True):
    """bend the source's fingers at their middle and end joints, so 012's knuckle bend closes the hand. 012 has one bone
    for the four fingers (fing3b) and the motions only turn it at the knuckle: about 30 deg holding a weapon loosely, 67
    gripping (EX Burst), up to 92. The retail fingers are flat stubs, so that reads as a fist; NT's long flat fingers
    turned 67 deg stick out straight (an open hand). Bent here, they wrap round the grip at 67 deg and rest curled at
    30. spec['fingers'] = degrees at the knuckle, middle and end joints (the knuckle stays straight: the motions bend
    it), spec['thumb'] the same for the thumb. A vertex follows its own bone weights, so the joints blend. The palm
    side is the side the finger tips meet the thumb tip on."""
    names, index, J, groups, handed = _hand_bones(sk, ren, canon, T)
    X = {}
    nv = 0
    for hand in hands:
        fch, tch = _finger_chains(sk, names, index, groups, hand)
        if not fch or not tch:
            continue
        # the hand's own vertices are a slab; its thinnest direction (only logged against the palm below)
        hv = np.array([src.co[i] for i, w in enumerate(src.weights) if w.get(hand, 0) > 0.5])
        n = np.linalg.svd(hv - hv.mean(0), full_matrices=False)[2][-1]
        thumb = tch[0]
        idx = min(fch, key=lambda ch: np.linalg.norm(J[ch[0]] - J[thumb[0]]))   # the index finger: nearest the thumb
        # the palm by anatomy (_palm). Picking the side the curled index tip meets the thumb tip on is a toss-up on
        # NT's flat rest hands, whose thumbs lie in the palm's plane; and the mesh's thinnest direction (n) is sideways
        # on a glove with a cuff, which bent Squall's fingers along his gunblade's handle instead of round it
        palm = _palm(J, fch, thumb, hand, handed)
        log('grip: %s palm %.0f deg off the hand mesh\'s thinnest direction' % (hand, np.degrees(np.arccos(min(1.0, abs(palm @ n))))))
        N = palm
        if not bone_palm:                                      # the earlier pick: the side the curled index tip meets the thumb tip on
            best = None
            for sgn in (1.0, -1.0):
                xs = _chain_x(J, idx, sgn * n, spec['fingers'])
                dist = np.linalg.norm((xs[idx[-1]] @ np.append(_tip(J, idx), 1))[:3] - _tip(J, thumb))
                if best is None or dist < best[0]:
                    best = (dist, sgn)
            N = best[1] * n
        for ch in fch:
            X.update(_chain_x(J, ch, N, spec['fingers']))
        # the thumb turns across the palm, toward the index finger's root
        bt = None
        for sgn in (1.0, -1.0):
            xs = _chain_x(J, thumb, sgn * N, spec['thumb'])
            t = (xs[thumb[-1]] @ np.append(_tip(J, thumb), 1))[:3]
            dist = np.linalg.norm(t - J[idx[0]])
            if bt is None or dist < bt[0]:
                bt = (dist, xs)
        X.update(bt[1])
        nv += len(fch)
    if not X:
        return
    co = _apply_x(src.co, src.weights, X)
    moved = int((np.abs(co - src.co).sum(1) > 0).sum())
    src.co = co
    log('grip: %d finger chains curled (%s / thumb %s deg; %s), %d vertices'
        % (nv, spec['fingers'], spec['thumb'], ' '.join(sorted(hands)), moved))


def _hold_poses(rig_bytes, hand, spec):
    """how the game holds a weapon in the grips of spec['motions'] {motion name: weight}: per motion, at its first frame,
    ({'fing3b' / 'fing1a': 4x4, the bone's turn from rest, the hand kept at rest}, a point on the shaft's axis, its
    direction, weight), in the rest pose's GMO space. spec['axis']: the shaft at rest (point, direction); spec['wep']: the
    bone that carries it, when that is the other hand's (Cloud's left)"""
    import copy
    from .body import Character, bind_worlds, normalised
    ch = Character.load(rig_bytes)
    ix = {b.name: i for i, b in enumerate(ch.bones)}
    s_ = 'l_' if hand == 'LeftHand' else 'r_'

    def world(mot):
        at = {}
        for b in mot.bindings if mot else ():
            at.setdefault(b.bone, {})[b.command] = mot.fcurves[b.fcurve].evaluate([mot.frame_start])[0]
        out = []
        for i, b in enumerate(ch.bones):
            b = copy.copy(b); k = at.get(i, {})
            b.translate, b.rotate, b.scale = k.get(0x48, b.translate), k.get(0x4B, b.rotate), k.get(0x4D, b.scale)
            out.append(out[b.parent] @ b.local_matrix() if b.parent >= 0 else b.local_matrix())
        return out
    rest, poses = [normalised(m) for m in bind_worlds(ch)], []   # (the pose the mesh is in: Cloud's bones by themselves stand otherwise)
    wep = spec.get('wep', s_ + 'wep')
    p0, d0 = (np.asarray(x, float) for x in spec['axis'])
    for m in ch.motions:
        if m.name not in spec['motions']:
            continue
        w = world(m)
        back = rest[ix[s_ + 'hand']] @ np.linalg.inv(w[ix[s_ + 'hand']])   # the posed hand laid on the rest one
        X = {k: back @ w[ix[b]] @ np.linalg.inv(rest[ix[b]]) for k, b in (('fing3b', s_ + 'fing3b'), ('fing1a', s_ + 'fing1a'), ('wep', wep))}
        poses.append((X, (X['wep'] @ np.append(p0, 1))[:3], X['wep'][:3, :3] @ d0, spec['motions'][m.name]))
    return poses


def _wrap_hand(gco, sw0, J, fch, thumb, N, poses, radius, firm=True, log=print):
    """the bends that close a hand round a shaft as a person's do: each finger's middle and end joints (and a little of the
    knuckle, which the game turns) so that its three lengths lie on the shaft in every pose of `poses` (_hold_poses),
    none of it inside; then the thumb, from the other side. -> {NT bone: 4x4}. Copied from retail's flat finger piece alone
    the hand stayed open (Kain's idle), and a fixed extra bend drove the finger ends through the spear (user, 23 Dec).
    firm False: a looser curl, for claws (Kain's armour: closed tight, they came through his thumb)"""
    from itertools import product
    rows = {b: [] for ch in list(fch) + [thumb] for b in ch}
    for i, w in enumerate(sw0):
        b = max(w, key=w.get) if w else None
        if b in rows and w[b] > 0.5:
            rows[b].append(i)
    H = lambda ids: np.c_[gco[ids], np.ones(len(ids))]

    def gaps(P, pose, bone):                                   # each vertex's distance from the shaft's surface, posed
        X, p, d, _w = pose
        v = (P @ X[bone].T)[:, :3] - p
        return np.linalg.norm(v - (v @ d)[:, None] * d, axis=1) - radius

    def cost(ch, Xc, bone, share):
        c = 0.0
        for pose in poses:
            for b, y in zip(ch, share):
                if len(rows[b]) and y:
                    g = np.sort(gaps(H(rows[b]) @ Xc[b].T, pose, bone))
                    low = g[:max(1, len(g) // 20)].mean()      # the skin nearest the shaft (its closest 5 %)
                    c += pose[3] * y * (low if low > 0 else 5 * max(0.0, -low - 0.004))   # (4 mm: flesh gives)
        return c

    def descend(p, f, lo, hi, steps=(12, 6, 3, 1)):
        best = f(p)
        for st in steps:
            moved = True
            while moved:
                moved = False
                for k, dq in product(range(len(p)), (st, -st)):
                    q = list(p); q[k] = min(hi[k], max(lo[k], q[k] + dq))
                    c = f(q)
                    if c < best - 1e-7:
                        p, best, moved = q, c, True
        return p, best
    out, last = {}, None
    for n, ch in enumerate(fch):
        bend = lambda p, ch=ch: _chain_x(J, ch, N, p)
        mid = [H(rows[b]).mean(0) if rows[b] else np.append(J[b], 1) for b in ch]
        L = np.cross((J[ch[1]] if len(ch) > 1 else _tip(J, ch)) - J[ch[0]], N)
        def round_(Xc):                                        # how far round the shaft the finger goes, the way it curls
            c = 0.0
            for X, q, d, y in poses:
                v = [(X['fing3b'] @ Xc[b] @ m)[:3] - q for b, m in zip(ch, mid)]
                v = [a - (a @ d) * d for a in v]
                way = d * np.sign(d @ (X['fing3b'][:3, :3] @ L))
                ang = sum(np.degrees(np.arctan2(np.cross(a, b) @ way, a @ b)) for a, b in zip(v, v[1:]))
                c += y * (0.16 * max(0.0, 1 - ang / 200) if firm else 0.08 * max(0.0, 1 - ang / 170))
            return c
        def f(p, ch=ch):                                       # (a hand's end joint bends about half as far as its middle one)
            X = bend(p)
            side = (1.2e-3 if firm else 3e-4) * sum(abs(a - b) for a, b in zip(p[1:], last[1:])) if last else 0.0   # (beside its neighbour)
            return cost(ch, X, 'fing3b', (0.5, 1.0, 1.0)) + round_(X) + side + 2e-4 * abs(p[0]) + (1.5e-3 if firm else 6e-4) * abs(p[2] - 0.6 * p[1])
        # the knuckles by finger: the idle's shaft lies slantwise in the hand, far out under the forefinger, deep under the
        # little one, and the game turns all four knuckles as one
        p, c = min((descend(list(q), f, [-60, 0, 0], [25, 105, 75]) for q in product((-45, -15, 10), (30, 80), (20,))), key=lambda r: r[1])
        out.update(bend(p)); last = p
        log('  finger %d: bends %s, off the shaft %.1f mm' % (n + 1, [round(x) for x in p], 1000 * c / (2.5 * sum(q[3] for q in poses))))

    def thumb_x(p):
        r = np.radians(p[:3]); a = np.linalg.norm(r)
        M0 = np.eye(4) if a < 1e-9 else _rot_about(J[thumb[0]], r / a, np.degrees(a))
        X = {thumb[0]: M0}
        if len(thumb) > 1:
            X.update(_chain_x(J, thumb[1:], N, [p[3]], M0))
        return X
    # the thumb's end closes on the shaft or on the fingers round it, whichever it meets
    from scipy.spatial import cKDTree
    rng = np.random.default_rng(0)
    def solid(ids):                                            # with points inside the piece: a claw's few vertices left gaps
        q = np.asarray(ids)[rng.integers(0, len(ids), (3 * len(ids), 2))]          # that Kain's thumb passed through
        return np.concatenate([H(ids), H(q[:, 0]) * 0.5 + H(q[:, 1]) * 0.5])
    fv = np.concatenate([solid(rows[b]) @ out[b].T for ch in fch for b in ch if rows[b]])
    tv = {b: solid(rows[b]) for b in thumb[-2:]}
    trees = [cKDTree((fv @ q[0]['fing3b'].T)[:, :3]) for q in poses]
    def t(p):
        X, c = thumb_x(p), 0.0
        for pose, tree in zip(poses, trees):
            for b, y in zip(thumb[-2:], (0.5, 1.0)):
                P = tv[b] @ X[b].T
                g = np.sort(gaps(P, pose, 'fing1a'))[:max(1, len(P) // 20)].mean()
                q = np.sort(tree.query((P @ pose[0]['fing1a'].T)[:, :3])[0])[:max(1, len(P) // 20)].mean()
                c += pose[3] * y * ((6 * -g if g < 0 else min(g, q)) + 6 * max(0.0, 0.004 - q))
        return c + 1e-4 * np.abs(p[:3]).sum()
    p, c = min((descend(list(q), t, [-40, -40, -40, -10], [40, 40, 40, 70]) for q in ((0, 0, 0, 0), (0, 0, 0, 35), (0, 20, 0, 15), (0, -20, 0, 15), (20, 0, 0, 15), (-20, 0, 0, 15))), key=lambda r: r[1])
    out.update(thumb_x(p))
    log('  thumb: turn %s bend %d, off %.1f mm' % ([round(x) for x in p[:3]], round(p[3]), 1000 * c / (1.5 * sum(q[3] for q in poses))))
    return out


def _grip_to_retail(gco, sw0, sk, ren, canon, T, maps, spec, hands, rig_bytes, log=print):
    """retail's hand pose copied onto the NT hands that hold a weapon (gco: GMO space, changed in place). 012 has one
    bone for the four fingers (fing3b) and one for the thumb (fing1a), and its motions only turn those; so the NT
    joints are bent so that, at rest, the NT fingers and thumb lie where retail's mesh is: then every motion closes
    both hands the same way. Fingers: one bend per joint (knuckle, middle, end) for all four; thumb: a free turn at its
    root and a bend for the rest. Each is the pose with the least mean distance between the NT and the retail
    vertices on that 012 bone, both ways (a search from spec's bends, 16 -> 1 deg steps). spec['adjust'] = {hand:
    {'fingers': [k, m, e], 'thumb': [x, y, z, bend]}} (the Studio's grip editor) is turned on after the fit, about the
    fitted joints. -> (the sides done, {hand: the joints after it all, GMO space, for the Studio: grip_rig.json})"""
    import re
    from .mesh import from_world
    from .weapons import rig_parts, _rot
    names, index, Jw, groups, handed = _hand_bones(sk, ren, canon, T)
    parts, _ = rig_parts(rig_bytes, lambda nm: not re.match(r'^wep\d+$', nm or ''))
    R = np.concatenate([p[1] for p in parts.values()])
    RW = sum((p[2] for p in parts.values()), [])
    rng = np.random.default_rng(0)
    sub = lambda ids, n=400: ids if len(ids) <= n else rng.choice(ids, n, replace=False)

    def cham(A, B):
        d = np.linalg.norm(A[:, None, :] - B[None, :, :], axis=2)
        return 0.5 * (d.min(1).mean() + d.min(0).mean())
    done, info = set(), {}
    for hand in hands:
        s_ = 'l_' if hand == 'LeftHand' else 'r_'
        fch, tch = _finger_chains(sk, names, index, groups, hand)
        if not fch or not tch or hand not in maps:
            continue
        M = maps[hand]
        J = {b: from_world(M[:3, :3] @ p + M[:3, 3]) for b, p in Jw.items()}   # the joints carried with the hand (GMO space)
        thumb = tch[0]
        N = _palm(J, fch, thumb, hand, handed)                # (from_world is a rotation: the side keeps)
        fb = {b for ch in fch for b in ch}
        tb = {b for ch in tch for b in ch}
        on = lambda bs: [i for i, w in enumerate(sw0) if sum(x for b, x in w.items() if b in bs) > 0.5]
        fi, ti = sub(on(fb)), sub(on(tb))
        rf = np.array([p for p, w in zip(R, RW) if w.get(s_ + 'fing3b', 0) > 0.5])
        rt = np.array([p for p, w in zip(R, RW) if w.get(s_ + 'fing1a', 0) > 0.5])
        if len(fi) < 10 or len(ti) < 10 or len(rf) < 5 or len(rt) < 5:
            log('grip %s: left (too few finger vertices to fit: NT %d / %d, retail %d / %d)' % (hand, len(fi), len(ti), len(rf), len(rt)))
            continue

        def fingers_x(p, J=J):
            X = {}
            for ch in fch:
                X.update(_chain_x(J, ch, N, p))
            return X

        def thumb_x(p, J=J):                                   # p: root turn (x, y, z deg about the joint) + bend
            r = np.radians(p[:3]); a = np.linalg.norm(r)
            M0 = np.eye(4)
            if a > 1e-9:
                Rm = _rot(r / a, a); j = J[thumb[0]]
                M0[:3, :3] = Rm; M0[:3, 3] = j - Rm @ j
            X = {thumb[0]: M0}
            X.update(_chain_x(J, thumb[1:], N, [p[3]], M0) if len(thumb) > 1 else {})
            return X

        def moved(J, X, chs):                                  # the joints where X puts them (a joint turns with its parent)
            out = dict(J)
            for ch in chs:
                for k in range(1, len(ch)):
                    out[ch[k]] = (X[ch[k - 1]] @ np.append(J[ch[k]], 1))[:3]
            return out

        def search(p, cost, lo, hi):
            p = list(map(float, p)); best = cost(p)
            for step in (16, 8, 4, 2, 1):
                better = True
                while better:
                    better = False
                    for k in range(len(p)):
                        for d in (step, -step):
                            q = list(p); q[k] = min(hi[k], max(lo[k], q[k] + d))
                            c = cost(q)
                            if c < best - 1e-6:
                                best, p, better = c, q, True
            return p, best
        fcost = lambda p: cham(_apply_x(gco, sw0, fingers_x(p), fi)[fi], rf)
        tcost = lambda p: cham(_apply_x(gco, sw0, thumb_x(p), ti)[ti], rt)
        f0, t0 = fcost(spec.get('fingers', [0, 0, 0])), tcost([0, 0, 0, 0])
        # no joint bends backwards: retail's fingers are one flat piece, and to lie on it the NT fingers took a backward knuckle
        # and a hooked end (Kain -16 / 39 / 39, Cloud of Darkness -20 / 31 / 100: 'fingers curved in an unnatural way', 18 Dec)
        f_lo = [-20, -10, -10] if os.environ.get('NTMOD_GRIP_BACKBEND_OLD') else [0, 0, 0]
        pf, cf = search([max(a_, b_) for a_, b_ in zip(spec.get('fingers', [0, 0, 0]), f_lo)], fcost, f_lo, [100, 110, 100])
        pt, ct = search([0, 0, 0, spec.get('thumb', [0, 0])[-1]], tcost, [-120] * 3 + [-20], [120] * 3 + [90])
        X = fingers_x(pf); X.update(thumb_x(pt))
        gco[:] = _apply_x(gco, sw0, X)
        Jf = moved(J, X, fch + [thumb])
        ends = {ch[-1]: _tip(J, ch) for ch in fch + [thumb]}
        carry = lambda: ends.update({b: (X[b] @ np.append(p, 1))[:3] for b, p in ends.items() if b in X})
        carry()
        wrap = (spec.get('wrap') or {}).get(hand)
        if wrap:
            log('grip %s: closed round the shaft' % hand)
            X = _wrap_hand(gco, sw0, Jf, fch, thumb, N, _hold_poses(rig_bytes, hand, wrap), wrap['radius'], wrap.get('firm', True), log=log)
            gco[:] = _apply_x(gco, sw0, X)
            Jf = moved(Jf, X, fch + [thumb])
            carry()
        # the grip editor's turns (Studio), about the fitted joints: the same bends the Studio previews on grip_rig's joints
        adj = (spec.get('adjust') or {}).get(hand) or {}
        af, at = list(adj.get('fingers', [0, 0, 0])), list(adj.get('thumb', [0, 0, 0, 0]))
        if any(af) or any(at):
            X = fingers_x(af, Jf); X.update(thumb_x(at, Jf))
            gco[:] = _apply_x(gco, sw0, X)
            Jf = moved(Jf, X, fch + [thumb])
            carry()
        info[hand] = {'palm': N.round(5).tolist(), 'adjust': {'fingers': af, 'thumb': at},
                      'fingers': [[Jf[b].round(5).tolist() for b in ch] for ch in fch], 'thumb': [Jf[b].round(5).tolist() for b in thumb],
                      'tips': [ends[ch[-1]].round(5).tolist() for ch in fch + [thumb]]}
        done.add(s_)
        log('grip %s: retail pose copied: fingers %s deg (%.3f -> %.3f), thumb turn %s bend %d (%.3f -> %.3f)%s'
            % (hand, [round(x) for x in pf], f0, cf, [round(x) for x in pt[:3]], round(pt[3]), t0, ct,
               ' + the grip editor\'s %s / %s' % (af, at) if any(af) or any(at) else ''))
    return done, info


def _cape(m, spec):
    """vertices of the cape parts -> the cape chain by height, the top blended into the bone it hung from"""
    chain, top_blend = spec['chain'], spec['top']
    idx = np.nonzero(np.isin(m.attrs['part'], spec['parts']))[0]
    z = m.co[idx, 2]
    top, hem = z.max(), z.min()
    for i, zz in zip(idx, z):
        old = {b: x for b, x in m.weights[i].items() if x > 0}
        t = (top - zz) / max(top - hem, 1e-6)
        f = t * (len(chain) - 1)
        k = min(int(f), len(chain) - 2); r = f - k
        w = {chain[k]: 1 - r, chain[k + 1]: r}
        if t < top_blend and old:
            s = t / top_blend
            w = {b: x * s for b, x in w.items()}
            tot = sum(old.values())
            for b, x in old.items():
                w[b] = w.get(b, 0) + (1 - s) * x / tot
        m.weights[i] = {b: x for b, x in w.items() if x > 1e-4}
    log('cape: %d vertices on %s' % (len(idx), ', '.join(chain)))


def _eyelid_material(m):
    """eyelid and lash triangles -> material 0 (the face animation's target texture, cells per eye), the rest -> the
    atlas: the opaque body slot 1, after it the hair cards' front faces (attrs 'hair'), last the back copies of double-sided
    cards (attrs 'back'). In one slot with the body, a hair card drawn before the neck / scalp hid them behind its clear
    texels (holes at the back of the head and a missing neck, seen from behind, 9 Dec). Both slots show the
    atlas (one material, body.write_parts) but are their own draws, in slot order: the game's alpha test passes alpha > 4
    and writes depth, so a nearly clear texel of a hair card hides whatever is drawn after it behind it. Drawn first
    or mixed in with the rest, the back copies hid the face and the front cards (the sky showed through, grey streaks);
    drawn last they hide nothing"""
    lid = m.attrs.get('lid', np.zeros(len(m), int)); lash = m.attrs.get('lash', np.zeros(len(m), int))
    luv = m.attrs.get('lid_uv', np.zeros((len(m), 2))); lauv = m.attrs.get('lash_uv', np.zeros((len(m), 2)))
    TW, TH = LID_TEX
    vl, vs = lid[m.tri], lash[m.tri]
    is_lid = vl.min(1) > 0
    is_lash = ~is_lid & (vs.min(1) > 0)
    sel = is_lid | is_lash
    for t in np.nonzero(sel)[0]:
        for c in range(3):
            v = m.tri[t, c]
            x, y, w, h = RECT[lid[v]] if is_lid[t] else LASH[lash[v]]
            s_, t_ = np.clip(luv[v] if is_lid[t] else lauv[v], 0, 1)
            m.uv[t, c] = ((x + 1 + s_ * (w - 2)) / TW, 1 - (y + 1 + (1 - t_) * (h - 2)) / TH)
    back = m.attrs.get('back', np.zeros(len(m), int))[m.tri].min(1) > 0
    hair = m.attrs.get('hair', np.zeros(len(m), int))[m.tri].max(1) > 0
    # the mouth copies (ntmod.mouth), right after the body (before the hair cards, whose clear texels hide what follows)
    mouth = m.attrs.get('mouth', np.zeros(len(m), int))[m.tri].max(1)
    nm = int(mouth.max()) if len(mouth) else 0
    # hair cards in the copies (Jecht's beard) after the copies' skin: in one draw with it the sky showed through the beard
    card = (mouth > 0) & (hair | back)
    nc = nm if card.any() else 0
    brow = np.where(sel, 0, m.attrs.get('brow', np.zeros(len(m), int))[m.tri].max(1))
    nb = int(brow.max()) if len(brow) else 0
    # the opaque body (slot 1), one triangle of the lids (2: the runtime reads the face animation's markers at it), the mouth and
    # brow copies, then the lids and lashes (before the copies the lashes' soft edges blended with the sky and hid the skin), the cards
    lids = 3 + nm + nb
    last = lids + nc
    m.mat = np.where(sel, lids, np.where(card, lids + mouth, np.where(mouth > 0, 2 + mouth, np.where(back, last + 2, np.where(hair, last + 1,
                     np.where(brow > 0, 2 + nm + brow, 1))))))
    if sel.any():
        m.mat[np.flatnonzero(is_lid if is_lid.any() else sel)[0]] = LID_SLOT
    lid_pic, atlas = np.zeros((TH, TW, 4), np.uint8), m.images[0]
    m.images = [lid_pic if s in (0, LID_SLOT, lids) else atlas for s in range(last + 3)]   # (slot 0 draws nothing: it keeps the lid picture's material first)
    m.cutout = [False if s in (0, LID_SLOT, lids) else m.cutout[0] for s in range(last + 3)]
    # their meshes' names (mouth.write_face finds them); soft: see-through edges, which the runtime draws after the solid part
    m.slot_names = {**{2 + k: 'mouth%d' % (k - 1) for k in range(1, nm + 1)}, **{2 + nm + k: 'brow%d' % (k - 1) for k in range(1, nb + 1)},
                    lids: 'softlid', **{lids + k: 'softmouth%d' % (k - 1) for k in range(1, nc + 1)}, last + 1: 'soft', last + 2: 'soft'}
    log('eyelids: %d lid and %d lash triangles on the face-animation texture' % (int(is_lid.sum()), int(is_lash.sum())))


# ---------------------------------------------------------------- the mod folder

def character_models(mod_dir):
    """mod.json body.models (game paths) and the rig file each uses -> [(game path, models/... file)]"""
    m = json.load(open(os.path.join(mod_dir, 'mod.json')))
    files = m.get('files', {})
    out = []
    for gp in (m.get('body') or {}).get('models') or sorted(files):
        if gp.startswith('obj/') and gp.endswith('.gmo') and gp in files:
            out.append((gp, files[gp]))
    return out


def _ex_section(Gm, rig, k, recipe, sheet, body, lidless, path, rel, log=log):
    """section k of the rig (EX Mode / second form) gets an NT body as section 0 does, worked on with the sections swapped
    (Gm.swap_section): the face sheet rewritten, the skin written to path (the install applies it the same way); returns
    the rig with the section's changes, swapped back. body: the section's NT body (bytes, or (body, lidless body))"""
    if isinstance(body, tuple):
        body, lk, own = body
        lidless = lk if lk is not None else lidless
        sheet = own or sheet
    r = Gm.swap_section(rig, k)
    sheetless = True
    try:
        face.sheet_texture(Gm.Model(r))
        sheetless = False
    except StopIteration:
        pass
    if not sheetless:
        r, note = face.rewrite_rig(r, sheet)
        log('%s EX %d: %s' % (rel, k, note))
    one_mat = len(Gm.Model(Gm.own_body_slots(r)[0]).slots()['body']['materials']) < 2
    b = body
    if one_mat and lidless is not None:
        b = lidless() if callable(lidless) else lidless
    sk = Gm.skin_from_body(r, b, 'Dissidia NT: %s (EX %d)' % (recipe['name'], k))
    if os.path.isfile(path):                                # weapons put in before stay
        old = Gm.skin_from_bytes(open(path, 'rb').read())
        if old['slots'].get('weapons'):
            try:
                Gm.apply_weapons(Gm.apply_skin(r, sk), old)
                Gm.add_weapons(sk, {'slots': {'weapons': old['slots']['weapons']},
                                    'blobs': {kk: v for kk, v in old['blobs'].items() if kk.startswith('wep.')}})
            except Exception as ex:
                log('%s EX %d: old weapons left out (%s)' % (rel, k, ex))
    if not sheetless:
        r = face.shared_palette(r, sk, has_lids=bool((recipe.get('lids') or {}).get('caps')) and not one_mat)
    data = Gm.skin_to_bytes(sk)
    Gm.apply_skin(r, Gm.skin_from_bytes(data))
    open(path, 'wb').write(data)
    log('%s EX %d: skin %s' % (rel, k, os.path.basename(path)))
    return Gm.swap_section(r, k)


_png = ThreadPoolExecutor(2)     # (PNG packing leaves Python's lock: it runs beside the fitting)
_saving = []


def save_png(picture, path):
    from PIL import Image
    _saving.append(_png.submit(lambda: Image.fromarray(picture).save(path)))


def pngs_done():
    """wait for save_png's files (before anything reads them, and at the end: a full disk must stop the build)"""
    while _saving:
        _saving.pop().result()


def save_skin(mod_dir, recipe, body_gmo, atlas_hd, lid_pics, strip, log=log, lidless=None, ex_bodies=None, material=None,
              only=None, skip=(), hd_name='hd', grip_rig=None):
    """skins/<skin>/<stem>.skin for every model of the character (weapons already in a skin there stay), the face
    animation (rigs rewritten in place, sheet + eyelid texture on one palette), <hd_name>/1.png (the atlas at full size).
    only / skip: the model stems this body goes on / leaves alone (a costume with an NT outfit of its own: hd_<costume>)"""
    import charmod_gmo as Gm
    skin = recipe['skin']
    out = os.path.join(mod_dir, 'skins', skin)
    os.makedirs(out, exist_ok=True)
    hd = os.path.join(out, hd_name)
    if os.path.isdir(hd):
        import shutil
        shutil.rmtree(hd)
    if atlas_hd.shape[0] > 512:
        os.makedirs(hd, exist_ok=True)
        save_png(atlas_hd, os.path.join(hd, '1.png'))                  # the body's 2nd texture (the 1st is the eyelids)
    if material is not None:                                 # its normal / metal / roughness, for the live lighting
        os.makedirs(hd, exist_ok=True)
        save_png(material, os.path.join(hd, '1_mat.png'))
    sheet = face.make_sheet(lid_pics, strip)
    if lid_pics and os.path.isdir(hd):
        face.save_cells(os.path.join(hd, 'lids.npz'), lid_pics, strip)
    done, rigs = [], {}
    for gp, rel in character_models(mod_dir):
        stem = os.path.splitext(os.path.basename(gp))[0]
        if (only is not None and stem not in only) or stem in skip:
            continue
        rig_path = os.path.join(mod_dir, rel)
        sheetless = b'_01a' not in open(rig_path, 'rb').read()
        # no face sheet (the Manikin rigs, zako): not an NT body. A costume's own outfit (only=) keeps it, without face
        # animation: some costume models have no sheet (Ultimecia's 3P gown, Jecht's 2P, Cloud's 2P assist)
        if sheetless and recipe.get('face_sheet', True) and only is None:
            log('%s: no face sheet (_01a), left out' % rel)
            continue
        if sheetless and rel not in rigs:                    # a helmeted fighter (Garland, Golbez, Exdeath): no face animation to rewrite
            rigs[rel] = open(rig_path, 'rb').read()
            log('%s: no face sheet, rig kept as is' % rel)
        if rel not in rigs:
            rig, note = face.rewrite_rig(open(rig_path, 'rb').read(), sheet)
            rigs[rel] = rig
            log('%s: %s' % (rel, note))
        rig = rigs[rel]
        one_mat = len(Gm.Model(Gm.own_body_slots(rig)[0]).slots()['body']['materials']) < 2
        if one_mat and lidless is not None:              # (Sephiroth's 2p_a, Laguna): the body without the eyelid triangles
            lidless = lidless() if callable(lidless) else lidless
            log('%s: one body material, no eyelids' % rel)
        sk = Gm.skin_from_body(rig, lidless if one_mat and lidless is not None else body_gmo, 'Dissidia NT: %s' % recipe['name'])
        p = os.path.join(out, stem + '.skin')
        if os.path.isfile(p):                                  # weapons put in before stay
            old = Gm.skin_from_bytes(open(p, 'rb').read())
            if old['slots'].get('weapons'):
                try:
                    Gm.apply_weapons(Gm.apply_skin(rig, sk), old)
                    Gm.add_weapons(sk, {'slots': {'weapons': old['slots']['weapons']},
                                        'blobs': {k: v for k, v in old['blobs'].items() if k.startswith('wep.')}})
                except Exception as ex:
                    log('%s: old weapons left out (%s)' % (stem, ex))
        if not sheetless:
            rigs[rel] = face.shared_palette(rig, sk, has_lids=bool((recipe.get('lids') or {}).get('caps')) and not one_mat)
        data = Gm.skin_to_bytes(sk)
        Gm.apply_skin(rigs[rel], Gm.skin_from_bytes(data))     # it must apply to the rig
        open(p, 'wb').write(data)
        done.append(gp)
        for k in range(1, Gm.mesh_sections(rigs[rel])):       # the EX Mode / second form sections: <stem>.ex<k>.skin
            rigs[rel] = _ex_section(Gm, rigs[rel], k, recipe, sheet, ex_bodies(k) if ex_bodies else body_gmo,
                                    lidless, os.path.join(out, '%s.ex%d.skin' % (stem, k)), rel, log)
    for rel, rig in rigs.items():
        open(os.path.join(mod_dir, rel), 'wb').write(rig)
    md = json.load(open(os.path.join(mod_dir, 'mod.json')))
    body = md.setdefault('body', {})
    body['skin'] = skin
    if recipe.get('lighting'):                             # live lighting in the native build (charmod_light: normals + lit FX draw)
        body['lighting'] = recipe['lighting']
    body['models'] = sorted(set(body.get('models') or []) | set(done))
    json.dump(md, open(os.path.join(mod_dir, 'mod.json'), 'w'), indent=1)
    if grip_rig:                                           # the fitted hands' joints, by model file, for the Studio's grip editor
        gp_ = os.path.join(mod_dir, 'grip_rig.json')
        gr = json.load(open(gp_)) if os.path.isfile(gp_) else {}
        gr.update({os.path.basename(g): {'set': hd_name, 'hands': grip_rig} for g in done})
        json.dump(gr, open(gp_, 'w'))
    log('skin %s: %d models' % (skin, len(done)))
    return done


def _weapon_pics(nt, path, recipe):
    """an NT weapon package -> (g1m.Model, colour pictures, material maps or Nones, each submesh's picture). The picture gets the body's bakes
    (occlusion, metal, relief: bake_maps); with live lighting the relief is lit instead and the material map (normal,
    metal, roughness: prep.material_pic, half size) goes to the weapon's lit draw (package)"""
    from types import SimpleNamespace
    pkg = gmpk_split(nt.read(path))
    model = g1m.Model([b for t, b in pkg if t == 'g1m'][0])
    tex = [b for t, b in pkg if t == 'g1t'][0]
    live = bool(recipe.get('lighting'))
    dec = lambda i: g1t.decode(tex, i)
    relief = 0.0 if live else recipe.get('relief', 0)
    pics, mats, place = [], [], {}                            # place: colour picture id -> column
    for sub in model.submeshes:
        if sub.lod != 0 or not len(sub.triangles):
            continue
        kinds = {}
        for t in sub.textures:
            kinds.setdefault(t['kind'], t['id'])              # the first of each kind (the colour picture as before)
        if kinds[1] in place:
            continue
        place[kinds[1]] = len(pics)
        pic = dec(kinds[1])
        maps = {k: v for k, v in kinds.items() if k in (2, 3, 5)}
        if maps and (recipe.get('ao', 0) or recipe.get('metal', 0) or relief):
            one = {0: pic}
            prep.bake_maps([SimpleNamespace(images=[0], maps=maps)], one, dec, recipe.get('ao', 0), recipe.get('metal', 0), relief,
                           log=lambda *a: None)
            pic = one[0]
        h, w = pic.shape[:2]
        pics.append(pic)
        mats.append(prep.material_pic(maps, dec, (max(1, h // 2), max(1, w // 2))) if live else None)
    col = {id(s): place[next(t['id'] for t in s.textures if t['kind'] == 1)] for s in model.submeshes
           if s.lod == 0 and len(s.triangles)}
    return model, pics, mats, col


def _beside(rig, recipe, pics):
    """the picture of the slots kept as retail's (steps ('retail', slot)) under the NT weapon's, on one sheet: they share a texture
    with it and 012 has no other to spare (three of Vaan's 18 weapons with his sword's).
    shortcut: those show 012's own picture, not a texture pack's; match the pack's picture when somebody misses it"""
    import charmod_gim as gim
    import charmod_gmo as Gm
    from PIL import Image
    from . import weapons as W
    slots = [t[1] for t in recipe['weapons']['slots'] if t[0] == 'retail']
    if not slots:
        return pics
    m, S = Gm.Model(rig), W.Slots(rig)
    tex = {t for s in slots for mt in m.part_materials(S.slots[s][0]) for t in m.mat_textures(mt)}
    assert len(tex) == 1 and len(pics) == 1, 'retail weapons beside NT\'s: one NT weapon, one retail texture (%d, %d)' % (len(pics), len(tex))
    (k, (model, pic, mat)), = pics.items()
    h, w = pic.shape[:2]
    old = F._resize_straight(gim.decode(m.texture_image(tex.pop())[4:]), w, h, Image.LANCZOS)
    for sub in model.submeshes:
        sub.uvs = np.clip(sub.uvs.astype(np.float64), 0, 1) / [1, 2]
    if mat is not None:
        flat = np.empty_like(mat); flat[...] = (128, 128, 0, 255)
        mat = np.concatenate([mat, flat])
    return {k: (model, np.concatenate([pic, old]), mat)}


def weapon_pictures(nt, recipe, rig=None):
    """{item: (g1m.Model, colour picture, material map or None)} of the recipe's weapons. One on several pictures (Garland's
    sword and its red plume, the Emperor's staff) gets them in one sheet, its UVs moved to match. weapons['one_sheet']: all the
    items on one sheet: 012 has fewer weapon textures than NT has pictures, and of the slots on one texture the last one
    written won (most of Firion's and Bartz's weapons wore another's picture; build_weapons warns of it)"""
    raw = {k: _weapon_pics(nt, path, recipe) for k, path in recipe['weapons']['items'].items()}
    for k, (path, i) in recipe['weapons'].get('paint', {}).items():     # a blank model that NT colours by an effect (Kuja's orbs): picture i of its effect package
        pack = nt.read(path)
        pic = g1t.decode(pack[pack.index(b'GT1G'):], i).copy()
        pic[..., 3] = 255
        raw[k][1][:] = [pic] * len(raw[k][1])
    out = {}
    for group in ([list(raw)] if recipe['weapons'].get('one_sheet') else [[k] for k in raw]):
        pics, mats, at = [], [], {}                            # at: (item, its picture) -> place in the sheet
        for k in group:
            for c, (p, m) in enumerate(zip(*raw[k][1:3])):
                n = next((q for q, x in enumerate(pics) if np.array_equal(x, p)), len(pics))
                if n == len(pics):
                    pics.append(p); mats.append(m)
                at[k, c] = n
        pic, mat, cols, rows = _sheet(pics, mats)
        for k in group:
            model, _p, _m, col = raw[k]
            for sub in model.submeshes:
                if len(pics) > 1 and id(sub) in col:
                    n = at[k, col[id(sub)]]
                    uv = sub.uvs.astype(np.float64)
                    lo, hi = uv[sub.triangles].min(), uv[sub.triangles].max()
                    if lo < -0.01 or hi > 1.01:
                        log('WARNING: weapon %s tiles its picture (UVs %.2f..%.2f): wrong on a shared sheet' % (k, lo, hi))
                    sub.uvs = (np.clip(uv, 0, 1) + [n % cols, n // cols]) / [cols, rows]
            out[k] = (model, pic, mat)
    return out if rig is None else _beside(rig, recipe, out)


def _sheet(pics, mats):
    """pictures (and their material maps) in one near-square grid, cells as big as the biggest -> (picture, map or None, columns, rows)"""
    from PIL import Image
    if len(pics) == 1:
        return pics[0], mats[0], 1, 1
    h, w = max(p.shape[0] for p in pics), max(p.shape[1] for p in pics)
    two = lambda n: 1 << (n - 1).bit_length()                 # (the game's textures are powers of two; weapon_hd compares the shapes)
    grids = [(c, two(-(-len(pics) // c))) for c in (1, 2, 4, 8, 16)]
    cols, rows = min(grids, key=lambda g: (max(g[0] * w, g[1] * h), g[0] * g[1], g[0]))

    def grid(xs, ch, cw, empty):
        a = np.empty((rows * ch, cols * cw, 4), np.uint8); a[...] = empty
        for n, x in enumerate(xs):
            if x is not None:
                r, c = n // cols * ch, n % cols * cw
                a[r:r + ch, c:c + cw] = x if x.shape[:2] == (ch, cw) else F._resize_straight(x, cw, ch, Image.LANCZOS)
        return a
    live = any(m is not None for m in mats)
    return grid(pics, h, w, 0), grid(mats, h // 2, w // 2, (128, 128, 0, 255)) if live else None, cols, rows   # (flat, as fit.atlas)


def _fill_slots(S, items, spec_w, log):
    """the recipe's slot steps: which NT weapon goes into each 012 slot, and how"""
    for step in spec_w['slots']:
        _slot_step(S, step, items, spec_w, log)
        if step[0] in ('fit', 'best') and S.dangling(step[1]) is not None:   # again, now that its tassel is known: the held part's own length
            _slot_step(S, step, items, spec_w, log, skip=S.dangling(step[1]))


def _slot_step(S, step, items, spec_w, log, skip=None):
    from . import weapons as W
    if step[0] == 'fit':                               # ('fit', slot, item[, way: Slots.fit])
        S.fit(step[1], items[step[2]], log=log, way=step[3] if len(step) > 3 else None)
    elif step[0] == 'best':                            # ('best', slot): whichever NT item fits the old weapon best
        S.fit_best(step[1], items, log=log)
    elif step[0] == 'hold':                            # ('hold', slot, item, bone, slot of the hilt or None): whole, by its grip
        S.hold(step[1], items[step[2]], step[3], step[4], log=log)
    elif step[0] == 'rod':                             # ('rod', slot, slot of the hilt): its shaft stretched over the old rod
        S.rod(step[1], step[2], log=log)
    elif step[0] == 'copy':
        S.copy_slot(step[1], step[2], step[3])
    elif step[0] == 'like':                            # ('like', slot, fitted slot): as retail's pieces lie (Slots.like)
        S.like(step[2], step[1], log=log)
    elif step[0] == 'same':                            # ('same', slot, slot of its original[, item]): retail's second copy (Slots.same)
        S.same(step[1], step[2], items[step[3]] if len(step) > 3 else None, log=log)
    elif step[0] == 'retail':                          # ('retail', slot): retail's stays, on the NT weapon's sheet (_beside)
        S.retail(step[1])
    elif step[0] == 'empty':                           # ('empty', slot): nothing to draw there (the body wears it: _wear)
        S.empty(step[1])
    elif step[0] == 'gun':
        S.gun(step[1], step[2], log=log, search=not spec_w.get('gun'), params=tuple(spec_w.get('gun') or ()))
    elif step[0] == 'double':
        S.fit(step[1], W.double_blade(items[step[2]]), log=log)
    if step[0] in ('fit', 'best', 'gun', 'double'):
        S.match_length(step[2] if step[0] == 'gun' else step[1], log=log, skip=skip)   # the retail weapon's reach (tip to tip): the fit matches shape, not length
    if step[1] in spec_w.get('slide', ()):
        S.slide(step[1], log=log)
    if step[0] in ('fit', 'best') and spec_w.get('tilt_align', True):
        S.tilt_align(step[1], log=log)
    if step[0] in ('fit', 'best', 'double') and spec_w.get('grip_align', True):
        S.grip_align(step[1], log=log)                       # the handle where the retail one lies in the palm
    if step[1] in spec_w.get('seat_handle', ()):
        S.seat_handle(step[1], log=log)
    if step[0] in ('fit', 'best', 'double'):
        S.loose_bones(step[1], log=log)                      # chains etc. on the bones the game swings


def weapon_sets(recipe):
    """[(012 costume or None for the others, the recipe with its weapons)]: weapons['costumes'] = {'2p': {field: value}}, a costume's
    own NT designs (`items` go over the main ones, other fields in their place)"""
    w = recipe['weapons']
    main = {k: v for k, v in w.items() if k != 'costumes'}
    return [(None, {**recipe, 'weapons': main})] + [
        (c, {**recipe, 'rig': 'models/p_%s_%s.gmo' % (recipe['mod']['code'], c),
             'weapons': {**main, **x, 'items': {**main['items'], **x.get('items', {})}}}) for c, x in sorted((w.get('costumes') or {}).items())]


def build_weapons(nt, mod_dir, recipe, log=log):
    """the recipe's NT weapons into every model's skin (the body stays), costumes with their own designs (weapon_sets) apart"""
    sets = weapon_sets(recipe)
    own = set().union(*[costume_stems(recipe, c) for c, _ in sets if c])
    for c, rc in sets:
        if c:
            log('weapons of costume %s' % c)
        _build_weapons(nt, mod_dir, rc, (lambda stem, on=costume_stems(recipe, c): stem in on) if c else (lambda stem: stem not in own), log)


def _build_weapons(nt, mod_dir, recipe, wanted, log):
    """one set of weapons into the skins of the models `wanted` takes; a weapon reaching past a model's position
    range is made a little smaller about its hand until it fits"""
    import re
    import charmod_gmo as Gm
    from . import weapons as W
    from .body import write_parts
    spec_w = recipe['weapons']
    items = {}
    rig_main = open(os.path.join(mod_dir, recipe['rig']), 'rb').read()
    for k, (model, pic, _mat) in weapon_pictures(nt, recipe, rig_main).items():
        items[k] = W.nt_weapon(model, pic)
        log('weapon %s: %d vertices, %d triangles' % (k, len(items[k].co), len(items[k].tri)))
    S = W.Slots(rig_main)
    _fill_slots(S, items, spec_w, log)
    # an EX / second form whose weapons are others: the recipe's 'forms' {section: slot steps}, or the same steps fitted to
    # its own slots where retail's differ in size
    form = {0: (rig_main, S)}
    for k in range(1, Gm.mesh_sections(rig_main)):
        rk = Gm.swap_section(rig_main, k)
        Sk = W.Slots(rk)
        size = lambda T, s_: float(np.linalg.norm(np.ptp(T.old(s_), 0))) if s_ in T.slots else 0.0
        own = spec_w.get('forms', {}).get(k)
        if own or any(size(Sk, s_) > 0.02 and abs(size(Sk, s_) - size(S, s_)) > 0.1 * size(S, s_) + 0.02 for s_ in S.new):
            log('form %d: its own weapons' % k)
            step = own or [t for t in spec_w['slots'] if size(Sk, t[1]) > 0.02]
            _fill_slots(Sk, items, {**spec_w, 'slots': step}, log)
            form[k] = (rk, Sk)
    slots = list(S.new)
    blank = {s_ for _r, T in form.values() for s_, m in T.new.items() if m.images[0] is None}
    _shared_textures(Gm, W, rig_main, S.new, log)
    skin_dir = os.path.join(mod_dir, 'skins', recipe['skin'])
    shrunk = {s_: 1.0 for s_ in slots}
    for attempt in range(10):
        exs = {k: write_parts(r, {T.slots[s_][0]: T.new[s_] for s_ in T.new}, 'ntwep') for k, (r, T) in form.items()}
        ex = exs[0]
        over, done = {}, 0
        for gp, rel in character_models(mod_dir):
            stem = os.path.splitext(os.path.basename(gp))[0]
            p = os.path.join(skin_dir, stem + '.skin')
            if not wanted(stem) or not os.path.isfile(p):
                continue
            rig = open(os.path.join(mod_dir, rel), 'rb').read()
            kept = {s_ for c, ks in spec_w.get('keep', {}).items() if stem in costume_stems(recipe, c) for s_ in ks}   # retail's there
            if kept >= set(slots):
                done += 1
                continue
            spec = W.weapon_spec(Gm, rig, [s_ for s_ in slots if s_ not in kept], blank)
            try:
                data = W.save(Gm, rig, ex, spec, Gm.skin_from_bytes(open(p, 'rb').read()))
            except Exception as e:
                for part, x in re.findall(r"(?:wep\.)?(wep\d+)(?:\.part)?: pos\w* outside the rig.s range by ([0-9.]+)", str(e)):
                    over[part] = max(over.get(part, 0), float(x))
                if not over:
                    raise
                continue
            open(p, 'wb').write(data)
            done += 1
            for k in range(1, Gm.mesh_sections(rig)):             # the EX sections' weapons (the same slots, swapped in)
                pk = os.path.join(skin_dir, '%s.ex%d.skin' % (stem, k))
                if not os.path.isfile(pk):
                    continue
                rk = Gm.swap_section(rig, k)
                try:
                    dk = W.save(Gm, rk, exs.get(k, ex), W.weapon_spec(Gm, rk, list(form[k][1].new) if k in form else slots, blank), Gm.skin_from_bytes(open(pk, 'rb').read()))
                    open(pk, 'wb').write(dk)
                except Exception as e:
                    log('%s EX %d: weapons left out (%s)' % (stem, k, str(e)[:120]))
        if not over:
            break
        for part, x in over.items():
            k = 0.97 / (1.0 + x)
            shrunk[part] *= k
            for _r, T in form.values():
                if part in T.new:
                    T.shrink(part, k)
        log('smaller to fit the models\' range: %s' % ', '.join('%s %d%%' % (k_, round(v * 100)) for k_, v in shrunk.items() if v < 1))
    log('weapons %s in %d skins' % (', '.join(slots), done))
    return slots


def _shared_textures(Gm, W, rig, new, log):
    """slots on one 012 texture that got different pictures: only the last one written is kept"""
    m = Gm.Model(Gm.own_body_slots(rig)[0])
    on = {}
    for s, mats in W.weapon_spec(Gm, rig, list(new))['skin_materials'].items():
        im = new[s].images[0]
        if im is not None and mats:
            on.setdefault(m.mat_textures(mats[0])[0], []).append((s, im))
    for t, us in on.items():
        if any(not np.array_equal(us[0][1], im) for _, im in us[1:]):
            log('WARNING: weapon slots %s share texture %d but show different pictures' % (', '.join(s for s, _ in us), t))


def weapon_hd(nt, mod_dir, recipe, built_obj_dir, textures_dir, log=log):
    """the weapons' NT pictures at full size as texture-pack replacements of the built models' weapon textures.
    -> {texture-pack id: material map} of those that have one (live lighting only)"""
    import charmod_gmo as Gm
    import charmod_gim as gim
    import texpack_id as TP
    from PIL import Image
    from . import weapons as W
    pics = []
    for _model, p, mat in (x for _, rc in weapon_sets(recipe) for x in weapon_pictures(nt, rc, open(os.path.join(mod_dir, rc['rig']), 'rb').read()).values()):
        p[..., 3] = np.where(p[..., 3] >= 128, 255, 0)
        pics.append((p, mat))
    os.makedirs(textures_dir, exist_ok=True)
    retail = set()                                       # a weapon left as retail's (Cloud's Ultima Weapon) keeps its own picture
    for f in os.listdir(os.path.join(mod_dir, 'models')):
        if f.endswith('.gmo'):
            m = Gm.Model(open(os.path.join(mod_dir, 'models', f), 'rb').read())
            retail |= {TP.gim_id(m.texture_image(t)[4:])[0] for t in range(len(m.texs)) if m.texs[t].first(Gm.FILE_IMAGE) is not None}
    seen, mats = set(), {}
    for f in sorted(os.listdir(built_obj_dir)):
        if not f.endswith('.gmo'):
            continue
        m = Gm.Model(open(os.path.join(built_obj_dir, f), 'rb').read())
        body = set(m.slots()['body']['textures'])
        weps = sorted({t for i, p in enumerate(m.parts) if p.name.startswith('wep')
                       for mt in m.part_materials(i) for t in m.mat_textures(mt)} - body)
        for t in weps:
            if m.texs[t].first(Gm.FILE_IMAGE) is None:   # kept in another file (assist / _w models)
                continue
            raw = m.texture_image(t)
            tid = TP.gim_id(raw[4:])[0]
            if tid in seen or tid in retail:
                continue
            rgba = gim.decode(raw[4:])
            h, w = rgba.shape[:2]
            best = None
            for p, mat in pics:
                if abs(p.shape[1] / p.shape[0] - w / h) > 0.01:
                    continue
                small = np.array(Image.fromarray(p).resize((w, h), Image.BILINEAR)).astype(float)
                d = np.abs(small[..., :3] - rgba[..., :3].astype(float)).mean()
                if best is None or d < best[0]:
                    best = (d, p, mat)
            if best is None or best[0] > 40:
                continue
            save_png(best[1], os.path.join(textures_dir, '%016x.png' % tid))
            seen.add(tid)
            if best[2] is not None:
                mats[tid] = best[2]
    log('weapon pictures at full size: %d (%d with a material map)' % (len(seen), len(mats)))
    return mats


def _fit_set(nt, mod_dir, recipe, rig, ex_over, hd_name, t0):
    """one costume's NT bodies: section 0 fitted on rig, and each EX / second form section k with an entry in ex_over
    ({k: recipe fields}) its own form; their full-size atlases in skins/<skin>/<hd_name>_ex<k>/. -> save_skin's args"""
    from .body import write_body
    import charmod_gmo as Gm
    import shutil
    adj = (recipe.get('grip_adjust') or {}).get(hd_name)          # the Studio's grip editor (<mod>/grip.json, by set)
    if adj and recipe.get('grip'):
        recipe = {**recipe, 'grip': {**recipe['grip'], 'adjust': adj}}
    mesh, lid_pics, strip, rep = fit_body(nt, recipe, rig)
    gmo = write_body(rig, mesh)
    log('%s: body model written (%.1f s)' % (hd_name, time.time() - t0))
    flat = _lidless(mesh)                                # for a model whose body has one material (no eyelid texture): no lids
    ex_bodies = {}
    for k, over in sorted((ex_over or {}).items()):     # NT's own form for an EX Mode / second form section
        if k >= Gm.mesh_sections(rig):
            continue
        rk = Gm.swap_section(rig, k)
        mk, lpk, stk, _rep = fit_body(nt, {**recipe, **over}, rk)
        gk = write_body(rk, mk)
        fk = _lidless(mk)
        ex_bodies[k] = (gk, write_body(rk, fk), face.make_sheet(lpk, stk))   # (its own skin's lids: Kefka's EX is purple)
        hdk = os.path.join(mod_dir, 'skins', recipe['skin'], '%s_ex%d' % (hd_name, k))
        shutil.rmtree(hdk, ignore_errors=True)
        if mk.images[1].shape[0] > 512:
            os.makedirs(hdk, exist_ok=True)
            save_png(mk.images[1], os.path.join(hdk, '1.png'))
        if getattr(mk, 'extra_atlas', None) is not None:    # lit like the main body (charmod: hd_ex<k>/1_mat.png), with its own glow
            os.makedirs(hdk, exist_ok=True)
            save_png(mk.extra_atlas, os.path.join(hdk, '1_mat.png'))
            if over.get('glow'):
                json.dump(over['glow'], open(os.path.join(hdk, 'light.json'), 'w'))
        if lpk and os.path.isdir(hdk):
            face.save_cells(os.path.join(hdk, 'lids.npz'), lpk, stk)
        log('%s EX %d: %s body written (%.1f s)' % (hd_name, k, over.get('package', '?').split('/')[-1], time.time() - t0))
    return dict(body_gmo=gmo, atlas_hd=mesh.images[1], lid_pics=lid_pics, strip=strip, grip_rig=rep.get('grip'),
                lidless=lambda: write_body(rig, flat), material=getattr(mesh, 'extra_atlas', None),
                ex_bodies=(lambda k: ex_bodies.get(k, (gmo, None, None))) if ex_bodies else None)


def _lidless(mesh):
    """the body without the eyelids, and with only the first mouth and brow copy (no face animation picks one there)"""
    m = mesh.copy()
    names = getattr(mesh, 'slot_names', {})
    drop = {LID_SLOT} | {s for s, n in names.items() if n not in ('mouth0', 'brow0', 'softmouth0', 'soft')}
    keep = ~np.isin(m.mat, sorted(drop))
    m.tri, m.uv, m.mat = m.tri[keep], m.uv[keep], m.mat[keep]
    return m


def costume_stems(recipe, c):
    """the model stems of 012 costume c ('2p'): the fighter and its assist"""
    code = recipe['mod']['code']
    return {'p_%s_%s' % (code, c), 'p_%s_%s_a' % (code, c)}


def build(nt_root, mod_dir, recipe, weapons=True):
    t0 = time.time()
    nt = NTArchive(nt_root)
    rig = open(os.path.join(mod_dir, recipe['rig']), 'rb').read()
    costumes = recipe.get('costumes') or {}             # {'2p': {section: recipe fields}}: a 012 costume's own NT outfit
    own = set().union(*[costume_stems(recipe, c) for c in costumes]) if costumes else set()
    save_skin(mod_dir, recipe, **_fit_set(nt, mod_dir, recipe, rig, recipe.get('ex'), 'hd', t0), skip=own)
    for c, secs in sorted(costumes.items()):
        rel = 'models/p_%s_%s.gmo' % (recipe['mod']['code'], c)
        rc = {**recipe, **(secs.get(0) or {})}
        ex = {**(recipe.get('ex') or {}), **{k: v for k, v in secs.items() if k}}
        save_skin(mod_dir, rc, **_fit_set(nt, mod_dir, rc, open(os.path.join(mod_dir, rel), 'rb').read(), ex, 'hd_' + c, t0),
                  only=costume_stems(recipe, c), hd_name='hd_' + c)
    if weapons and recipe.get('weapons'):
        build_weapons(nt, mod_dir, recipe)
    pngs_done()
    log('done (%.1f s)' % (time.time() - t0))


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    a.add_argument('--nt', required=True, help='the Dissidia NT install (or a folder with the files the build needs)')
    a.add_argument('--mod', required=True, help='the mod folder (mod.json + models/)')
    a.add_argument('--recipe', default='lightning', choices=sorted(RECIPES))
    a.add_argument('--tex', type=int, help='body texture size (default: the recipe\'s)')
    a.add_argument('--no-weapons', action='store_true', help='leave the weapons as they are')
    a.add_argument('--weapon-hd', nargs=2, metavar=('OBJ_DIR', 'TEXTURES_DIR'),
                   help='after charmod build: the weapons\' full-size pictures for the built models in OBJ_DIR')
    a.add_argument('--package', metavar='OUT_DIR',
                   help='after the build: the installable folder OUT_DIR/<mod name>/ (charmod.py package) with the weapons\' '
                        'full-size pictures in its install/textures/ (needs --disc)')
    a.add_argument('--disc', help='the 012 disc folder (disc0), for --package')
    args = a.parse_args()
    if args.package and not args.disc:
        a.error('--package needs --disc')
    if args.weapon_hd:
        weapon_hd(NTArchive(args.nt), args.mod, RECIPES[args.recipe], *args.weapon_hd)
        pngs_done()
        return
    r = dict(RECIPES[args.recipe])
    if args.tex:
        r['tex'] = args.tex
    build(args.nt, args.mod, r, weapons=not args.no_weapons)
    if args.package:
        package(args.nt, args.mod, r, args.disc, args.package)


def package(nt_dir, mod_dir, recipe, disc, out_dir):
    """charmod.py package of the built mod folder -> out_dir/<name>/{mod.json, install/}, then the weapons' full-size pictures
    as texture-pack replacements in install/textures/ (weapon_hd over the packaged install/obj/)"""
    import subprocess
    mod_dir = os.path.abspath(mod_dir)
    name = os.path.basename(mod_dir.rstrip(os.sep))
    dest = os.path.join(os.path.abspath(out_dir), name)
    if os.path.exists(dest):
        import shutil
        shutil.rmtree(dest)
    env = dict(os.environ, CHARMOD_SRC=os.path.dirname(mod_dir))
    subprocess.run([sys.executable, os.path.join(TOOLS, 'charmod.py'), '--disc', disc, 'package', name, os.path.abspath(out_dir)],
                   env=env, check=True)
    if recipe.get('weapons'):
        inst = os.path.join(dest, 'install')
        mats = weapon_hd(NTArchive(nt_dir), mod_dir, recipe, os.path.join(inst, 'obj'), os.path.join(inst, 'textures'))
        if mats:
            weapon_fx(inst, name, recipe, mats)
        pngs_done()
    obj = os.path.join(dest, 'install', 'obj')
    own = set().union(*[costume_stems(recipe, c) for c in recipe.get('costumes') or {}])
    for dst, src in (recipe.get('same_model') or {}).items():   # a costume whose own build does not draw: the main build in its place
        if os.path.splitext(os.path.basename(dst))[0] in own:     # (one with an NT outfit of its own keeps it)
            continue
        import shutil
        shutil.copyfile(os.path.join(obj, os.path.basename(src)), os.path.join(obj, os.path.basename(dst)))
        log('package: %s = %s' % (dst, src))
    same = {os.path.basename(d): os.path.basename(s) for d, s in (recipe.get('same_model') or {}).items()
            if os.path.splitext(os.path.basename(d))[0] not in own}
    if recipe.get('fill_costumes', True):   # a costume model with no NT body of its own (no face sheet: Squall's SeeD uniform): the 1p build of its kind
        import re as _re
        import shutil
        for gp in recipe['mod'].get('models') or []:
            b = os.path.basename(gp)
            src = _re.sub(r'_\dp(_|\.)', r'_1p\1', b)
            if not os.path.exists(os.path.join(obj, b)) and src != b and os.path.exists(os.path.join(obj, src)):
                shutil.copyfile(os.path.join(obj, src), os.path.join(obj, b))
                same[b] = src
                log('package: %s = %s (no NT body of its own)' % (b, src))
    write_faces(obj)                                     # (before the looks' models move to the DLC folder: theirs stay in obj/)
    if recipe.get('new_looks'):
        dlc_looks(recipe, disc, obj, dest + '-looks')
    write_scenes(nt_dir, recipe, disc, dest)
    write_lods(obj, disc, same)                           # (after the scenes: their finger joints change the hands' draws)
    for f in sorted(os.listdir(obj)):                    # hooks_models.cpp kMaxStaging: a bigger file is not loaded, the original model shows
        if f.endswith('.gmo') and os.path.getsize(os.path.join(obj, f)) > 19 << 20:
            log('WARNING: %s is %.1f MiB, over the game\'s 19 MiB' % (f, os.path.getsize(os.path.join(obj, f)) / 2 ** 20))
    log('package: %s' % dest)


def held_weapons(nt, rig, recipe):
    """{'r_wep': (*Slots.placed, Slots.long, scenes.thickness)} of the first NT weapon on each hand's bone, and of the others on bones of their own
    (Firion has seven), 'slots': {'r_wep': 012's part for it}, 'items': {'r_wep': NT's name for it}"""
    from . import scenes
    from . import weapons as W
    if not recipe.get('weapons'):
        return {}
    S, out, slots, items = W.Slots(rig), {}, {}, {}
    meshes = {k: W.nt_weapon(m, p) for k, (m, p, _) in weapon_pictures(nt, recipe, rig).items()}
    _fill_slots(S, meshes, recipe['weapons'], lambda *a: None)
    key = {t[1]: t[2] for t in recipe['weapons']['slots'] if t[0] in ('fit', 'hold', 'double')}
    for s in sorted(S.new, key=lambda x: int(x[3:])):
        hand = W.hand_bone(S.new[s].weights)
        if re.fullmatch(r'[lr]_wep\d?', hand) and hand not in out and s in S.model and len(S.new[s].co) > 3 and len(S.new[s].co) == len(S.model[s].co):
            k = key.get(s) or next(k for k, m in meshes.items() if np.array_equal(m.co, S.model[s].co))
            item = re.match(r'item/(w_[a-z]{3}\d{3}_\d+)', recipe['weapons']['items'][k])[1]
            if hand not in scenes.WEAPONS and item in items.values():     # (Cecil's r_wep1: the same sword)
                continue
            out[hand], slots[hand], items[hand] = (*S.placed(s), S.long(s), scenes.thickness(S.surface(s), *S.long(s))), s, item
    out['slots'], out['items'] = slots, items
    if recipe.get('joined') and recipe['joined'][1] in S.new:
        out['joined'] = (*S.placed(recipe['joined'][1]), S.long(recipe['joined'][1]))
    return out


def scene_hands(recipe):
    """_hand_points as fit_body has them: without the finger bones the hands of the scenes missed the turn their meshes got"""
    if not recipe.get('retail_hands', True):
        return lambda *a: None
    return lambda sk, ren, canon, T: _hand_points(sk, ren, {**canon, **_finger_bones(sk, ren, recipe.get('fingers', {}))}, T)


def write_scenes(nt_dir, recipe, disc, dest, models=True):
    """NT's intro, victory and defeat (ntmod.scenes): the motions in every costume's model, the camera in p_<code>.scenes and .shots.
    <dest>/scenes/obj/ gets 012's own models with the same motions: what the game shows while the mod is off (or HD Models: Player Only).
    models=False: only those, no NT model was built. False: this fighter has no scenes"""
    import re
    import charmod
    from . import curl, hands, joints, motion, mouth, scenes, sound
    from .effects import Effects
    from .summon import Summon
    from .body import Character
    nt, d, code = NTArchive(nt_dir), charmod.Disc(disc), recipe['mod']['code']
    obj, own = os.path.join(dest, 'install', 'obj'), os.path.join(dest, 'scenes', 'obj')
    objx, rig = (d.try_read('obj/%s_%s%s' % (k, code, e)) for k, e in (('p', '.objx'), ('d', '.gmo')))
    if objx is None or rig is None:
        log('scenes: %s has no moveset or camera file on the disc' % code)
        return False
    g1ms = [b for k, b in gmpk_split(nt.read(recipe['package'])) if k == 'g1m']
    sk = g1m.Skeleton.from_g1m(g1ms[recipe['g1m']['skeleton']])
    sets = weapon_sets(recipe) if recipe.get('weapons') else [(None, recipe)]
    held = {c: held_weapons(nt, bytes(d.read('obj/p_%s_%s.gmo' % (code, c or '1p'))), rc) for c, rc in sets}
    skin = scenes.flesh([g1m.Model(g1ms[i], sk) for i in dict.fromkeys([recipe['g1m']['body'], *recipe['g1m'].get('extra', [])])], sk, recipe)
    built, fingers_of, item, k = {}, {}, None, None
    if recipe.get('item'):
        from .weapons import nt_weapon
        item = nt_weapon(*weapon_pictures(nt, {**recipe, 'weapons': {'items': {'item': recipe['item']['path']}}})['item'][:2])
    if models:
        bodies = {n: open(os.path.join(obj, n), 'rb').read() for n in sorted(os.listdir(obj)) if re.fullmatch(r'p_%s_\dp\.gmo' % code, n)}
    else:
        bodies = {n: bytes(b) for n in ('p_%s_%dp.gmo' % (code, i) for i in range(1, 10)) if (b := d.try_read('obj/' + n)) is not None}
    more = Summon if recipe.get('summon') else Effects if recipe.get('effects') else None      # (one of the two: both would be ITEM)
    summon = more and more(nt, recipe, re.match(r'character/p_([a-z]+\d+)_', recipe['package']).group(1))
    if summon:
        log('scenes: %s' % summon.note())
    for name, body in bodies.items():
        if item is not None or summon is not None:
            k = scenes.Retarget(sk, recipe, Character.load(body), scene_hands(recipe)).k
        if item is not None:
            body = scenes.add_item(body, item, k)
        # made on the disc's model: the same bytes with and without the NT models, which online play needs (a built one's bones are off in the last bit)
        ref = d.try_read('obj/' + name)
        ref = body if ref is None else bytes(ref) if item is None else scenes.add_item(bytes(ref), item, k)
        rest = hands.REST.get(name[2:-4])
        fingers = scenes.Retarget(sk, recipe, Character.load(ref), scene_hands(recipe), None, rest).joints
        hand_joints, ch_ = dict(fingers), Character.load(ref)
        if name[2:-4] in recipe.get('scene_hems', ()):
            fingers.update(joints.hems(np.linalg.inv(motion.bind_rest(ch_)), {b.name: i for i, b in enumerate(ch_.bones)}))
        fingers_of[name] = fingers
        ref = joints.add(ref, fingers, False)
        body = joints.fits(joints.add(body, fingers, models))
        if summon is not None:
            ref, body = summon.add(ref, k, False), summon.add(body, k, models or summon.light)
        motions, new, shots, heard = scenes.convert(nt, code, recipe, sk, ref, bytes(objx), bytes(rig), scene_hands(recipe),
                                             held.get(name[-6:-4], held[None]), lambda s: log('%s: %s' % (name, s)), rest, summon, skin, name[2:-4])
        if new is None:                                  # all or none: the camera is the fighter's, not the costume's
            return False
        if models:
            body = curl.fight(body, hand_joints, bytes(objx), lambda s: log('%s: %s' % (name, s)), recipe.get('hand_reach', 0.6))
        built[name] = scenes.add_to(body, motions)
        if summon is not None and models:
            summon.pictures(body, os.path.join(dest, 'install', 'textures'))
    if not built:
        return False
    os.makedirs(own, exist_ok=True)
    os.makedirs(obj, exist_ok=True)
    for name, data in built.items():
        if models:
            with open(os.path.join(obj, name), 'wb') as f:
                f.write(data)
            if summon is not None and summon.soft and (face := mouth.write_face(os.path.join(obj, name), log=log)):
                with open(os.path.join(obj, name[:-4] + '.face'), 'wb') as f:
                    f.write(face)
            if (body := d.try_read('obj/' + name)) is None:
                continue
            data = scenes.original(bytes(body), data, item, k, fingers_of[name], summon)
        with open(os.path.join(own, name), 'wb') as f:
            f.write(data)
    with open(os.path.join(obj, 'p_%s.scenes' % code), 'wb') as f:
        f.write(new)
    with open(os.path.join(obj, 'p_%s.shots' % code), 'wb') as f:
        f.write(shots)
    if (sounds := sound.table(nt, heard, log)):
        with open(os.path.join(obj, 'p_%s.sounds' % code), 'wb') as f:
            f.write(sounds)
    return True


def dlc_looks(recipe, disc, obj, out):
    """the recipe's new looks (cast.NEW_LOOKS) as a DLC folder out/ (mod.json kind dlc, dlc/<name hash>.edat, plain): per look
    its built models (moved out of the package's obj/), an object table per model (the disc's 1P record with the DLC id
    0x2C0 + slot - 1, the look number, the slot and the model name, as the retail DLC writes them) and the 1P's costume effects
    (cosx), EX Mode effects (exex) and HUD portraits under the look's names"""
    import shutil
    import struct
    import charmod
    import roster_mainbin as RM
    sys.path.insert(0, os.path.normpath(os.path.join(TOOLS, '..', '..', '..', '..', 'blender', 'io_scene_dissidia')))
    from dfx.iso import dhash
    d = charmod.Disc(disc)
    by = {e[0]: e for e in RM.mpk_unpack(bytes(d.read('general_archive/main/main.bin')))[1]}
    ob = by['objentry.bin'][2]
    recs = [ob[8 + RM.OBJ_REC * i: 8 + RM.OBJ_REC * (i + 1)] for i in range(struct.unpack_from('<I', ob, 4)[0])]
    code = recipe['mod']['code']
    dlc = os.path.join(out, 'dlc')
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(dlc)
    name = lambda path: os.path.join(dlc, '%08x.edat' % dhash(path))
    for look, slots in sorted(recipe['new_looks'].items()):
        n = int(look[:-1])
        for suf, slot in zip(('', '_a'), slots):
            src = next(r for r in recs if r[0x24:0x34].rstrip(b'\0').decode().lower() == 'p_%s_1p%s' % (code, suf))
            r = bytearray(src)
            struct.pack_into('<H', r, 0, 0x2C0 + slot - 1)
            r[7], r[9] = n, slot
            r[0x24:0x34] = ('P_%s_%s%s' % (code, look, suf)).upper().encode().ljust(16, b'\0')
            open(name('dlc/obj/dlc_%03doe.bin' % slot), 'wb').write(struct.pack('<II', 0x0C, 1) + bytes(r))
            g = os.path.join(obj, 'p_%s_%s%s.gmo' % (code, look, suf))
            shutil.move(g, name('obj/p_%s_%s%s.gmo' % (code, look, suf)))
        for kind in ('obj/p_%s_%s.cosx', 'obj/p_%s_%s.exex', 'menu/jp/battle/chara_image/p_%s_%s.gim',
                     'menu/jp/battle/chara_image/p_%s_%s_2.gim'):
            data = d.try_read(kind % (code, '1p'))
            if data is not None:
                open(name(kind % (code, look)), 'wb').write(bytes(data))
        log('package: look %d (DLC slots %s) in %s' % (n, '/'.join(map(str, slots)), out))
    json.dump({'kind': 'dlc', 'display': '%s: Dissidia NT looks' % recipe['name'],
               'about': 'The Dissidia NT outfits with no 012 costume of their own, as extra looks (DLC costumes). Built from '
                        'your own NT install: for your own use only.'}, open(os.path.join(out, 'mod.json'), 'w'), indent=1)


def weapon_fx(inst, name, recipe, mats):
    """the weapons' live-lighting draws (lit/<name>/w<k>, matched by their texture-pack ids) and material maps into the
    package's fx_shaders (nt_mod.merge_fx takes them into <mods>/fx_shaders with the body's)"""
    import charmod_light as LT
    fx = os.path.join(inst, 'fx_shaders')
    mp = os.path.join(fx, 'manifest.json')
    if not os.path.isfile(mp):                               # no body draws: lighting is off in this build
        return
    man = json.load(open(mp))
    hexes = {'%016x' % t: m for t, m in mats.items()}
    files = {h: LT.mat_file(name, h) for h in hexes}
    man['draws'] = [d for d in man['draws'] if not d.get('name', '').startswith('lit/%s/w' % name)] + \
        LT.fx_draws(name, list(mats), LT.settings({'lighting': recipe['lighting']}), files, tag='w')
    for h, m in hexes.items():
        os.makedirs(os.path.dirname(os.path.join(fx, files[h])), exist_ok=True)
        save_png(m, os.path.join(fx, files[h]))
    json.dump(man, open(mp, 'w'), indent=1)
    log('weapons lit live: %d texture%s' % (len(mats), '' if len(mats) == 1 else 's'))


def write_faces(obj_dir):
    """a .face file (ntmod.mouth.write_face) next to every model with mouth copies: the runtime draws the one the face animation
    picks"""
    from . import mouth
    for name in sorted(os.listdir(obj_dir)):
        if name.endswith('.gmo'):
            path = os.path.join(obj_dir, name)
            raw = open(path, 'rb').read()
            new = mouth.part_twins(raw, log=log)
            if new != raw:
                with open(path, 'wb') as f:
                    f.write(new)
            data = mouth.write_face(path, log=log)
            if data:
                with open(os.path.join(obj_dir, name[:-4] + '.face'), 'wb') as f:
                    f.write(data)


def write_lods(obj_dir, disc, same=None):
    """A stand-in (.lod, tools/model_lod.py) next to every replaced fighter body model, assists (_a) too: the runtime draws the retail
    model while the fighter is small on screen (Settings > Mods > HD Models: Simple When Far), and small GPUs trace their rays
    against it. The EX Mode / second form sections get their own: <stem>.ex<k>.lod"""
    import re
    import charmod
    import charmod_gmo as Gm
    import model_lod
    d = charmod.Disc(disc)
    for name in sorted(os.listdir(obj_dir)):
        if not re.fullmatch(r'p_[a-z]{3}\d{3}_\dp(_a)?\.gmo', name):
            continue
        retail = d.try_read('obj/' + (same or {}).get(name, name))   # a copied model stands in for the retail model it was built from
        if not retail:
            continue
        with open(os.path.join(obj_dir, name), 'rb') as f:
            hd = f.read()
        for k in range(min(Gm.mesh_sections(hd), Gm.mesh_sections(retail))):
            out = name[:-4] + ('.ex%d' % k if k else '') + '.lod'
            try:
                data, info = model_lod.build(Gm.swap_section(hd, k), Gm.swap_section(retail, k))
            except SystemExit as e:
                log('lod: %s skipped (%s)' % (out, e))
                continue
            with open(os.path.join(obj_dir, out), 'wb') as f:
                f.write(data)
            log('lod: %s (%d stand-in draws, %d KB)' % (out, info['draws'], info['bytes'] // 1024))


if __name__ == '__main__':
    main()

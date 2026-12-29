#!/usr/bin/env python3
"""The draw order of an NT body's slots (ntmod/build.py _eyelid_material): skin, a marker lid, mouth and brow copies, lids and lashes, hair, backs;
and the eyelid sheets' palette (ntmod/face.py sheet_palette): clear, lash steps and mouth markers exact."""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ntmod import build as B, face as FA  # noqa: E402
from ntmod.mesh import Mesh  # noqa: E402

m = Mesh(np.zeros((27, 3)), np.arange(27).reshape(9, 3), np.zeros((9, 3, 2)))
m.images, m.cutout = [np.full((4, 4, 4), 9, np.uint8)], [True]
on = lambda *t: np.isin(np.repeat(np.arange(9), 3), t).astype(int)
# triangles: skin, lash (the marker draw), mouth copy 1, copy 2, a brow copy, lash, a beard card in copy 2, hair, a card's back
m.attrs.update(lash=on(1, 5), mouth=on(2) + 2 * on(3, 6), brow=on(4), hair=on(6, 7), back=on(8))
B._eyelid_material(m)
order = np.argsort(m.mat, kind='stable').tolist()
assert order == list(range(9)), (order, m.mat)
assert len(set(m.mat.tolist())) == 9 and m.mat.max() < len(m.images) == len(m.cutout)
assert m.images[0] is m.images[m.mat[1]] is m.images[m.mat[5]] and m.images[1] is not m.images[0]   # the lids' picture is the first material
assert [m.slot_names.get(s) for s in m.mat] == [None, None, 'mouth0', 'mouth1', 'brow0', 'softlid', 'softmouth1', 'soft', 'soft'], m.slot_names
assert not np.isin([1, 5], np.unique(B._lidless(m).tri // 3)).any()           # a body without face animation: no lashes

# back faces: a triangle NT already has the back of (0, 1) gets none, the next one does
co = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 0], [1, 0, 0], [0, 1, 0], [1, 1, 0]], float)
b = Mesh(co, [[0, 1, 2], [5, 4, 3], [1, 6, 2]], co[[0, 1, 2, 5, 4, 3, 1, 6, 2], :2])
assert b.double_sided(np.ones(7, bool), tag='back', skip=b.has_back()) == 1 and len(b.tri) == 4

# a repeated triangle goes (whichever corner it starts at) unless it is see-through, turned round or weighted otherwise
r = Mesh(co, [[0, 1, 2], [4, 5, 3], [2, 1, 0], [1, 2, 0], [0, 1, 2]], co[[0, 1, 2, 4, 5, 3, 2, 1, 0, 1, 2, 0, 0, 1, 2], :2], weights=[{'a': 1.0}] * 3 + [{'a': 1.0}] * 4)
r2 = r.copy(); r2.weights[3] = {'b': 1.0}
assert r.drop_repeats(np.array([1, 1, 1, 1, 0], bool)) == 2 and r.tri.tolist() == [[0, 1, 2], [2, 1, 0], [0, 1, 2]], r.tri
assert r2.drop_repeats(np.ones(5, bool)) == 2 and [4, 5, 3] in r2.tri.tolist()

sheet = np.random.default_rng(1).integers(120, 256, (64, 64, 4)).astype(np.uint8); sheet[..., 3] = 255   # lid skin
sheet[0] = 0
for k in range(1, 6):
    sheet[k] = (*FA.LASH_RGB, k * FA.LASH_STEP)
for k, c in enumerate(FA.MARK_RGB):
    sheet[10 + k] = (*c, 255)
sheet[0, 1], sheet[0, 2] = FA.BROW_RGBA[1:]                                      # the brow markers: see-through, exact
idx, pal = FA.sheet_palette(sheet)
got = pal[idx]
assert (got[0, :3] == np.array(FA.BROW_RGBA)).all(); got[0], sheet[0] = 0, 0
assert (got[1:5] == sheet[1:5]).all() and (got[10:18] == sheet[10:18]).all() and (got[0] == 0).all() and (got[5:, :, 3] == 255).all()
assert np.abs(got[20:].astype(int) - sheet[20:]).mean() < 12

pics = [np.full((8, 4, 4), 10 * n + 10, np.uint8) for n in range(5)]             # the weapons' shared sheet: every picture in its cell
pic, mat, cols, rows = B._sheet(pics, [None] * 5)
ch, cw = pic.shape[0] // rows, pic.shape[1] // cols
assert mat is None and all(x & (x - 1) == 0 for x in pic.shape[:2]) and cols * rows >= 5
assert all((pic[n // cols * ch:][:ch, n % cols * cw:][:, :cw] == 10 * n + 10).all() for n in range(5))

# an emptied slot on the swords' texture is written before them (its white stand-in made Bartz's swords white)
from types import SimpleNamespace as NS
from ntmod import weapons as W
G = NS(Model=lambda b: NS(parts=[NS(name=n, to_bytes=lambda: b'') for n in ('body', 'wep0', 'wep1', 'wep16')], part_materials=lambda i: [min(i, 1)],
                          mat_textures=lambda mt: [mt]), own_body_slots=lambda b: (b, 0), model_ranges=lambda m: None,
       part_extent=lambda b, r: {'pos': np.array([[0, 0, 0], [1, 1, 1]])}, own_weapon_textures=lambda m, s: [1])
assert list(W.weapon_spec(G, b'', ['wep0', 'wep1', 'wep16'], {'wep16'})['parts']) == ['wep16', 'wep0', 'wep1']

# the shut eye (ntmod.lids, prep.lids / close_lashes, face.lid_cells): a skin-coloured patch over the whole eye that shows, the
# upper lashes on its edge. The face here is a flat sheet with a hole and its rim painted dark, over a ball that bulges out
import importlib.util
if importlib.util.find_spec('scipy'):                                           # (the tools' own venv has it)
    from ntmod import prep, lids as LI
    grid = lambda a, b, c, d, n: [k.ravel() for k in np.meshgrid(np.linspace(a, b, n), np.linspace(c, d, n))]
    quads = lambda n: np.array([[k, k + 1, k + n, k + 1, k + n + 1, k + n] for k in range(n * (n - 1)) if k % n < n - 1]).reshape(-1, 3)
    n = 41
    gx, gz = grid(-1, 7, -4, 4, n)
    tri = quads(n)
    hole = lambda x, z: ((x - 3) / 1.2) ** 2 + (z / 0.6) ** 2 < 1
    tri = tri[~hole(gx, gz)[tri].any(1)]
    uv = np.c_[(gx + 1) / 8, (gz + 4) / 8]
    PX, PZ = np.meshgrid((np.arange(512) + 0.5) / 64 - 1, 4 - (np.arange(512) + 0.5) / 64)
    pic = np.full((512, 512, 4), 255, np.uint8); pic[..., :3] = (200, 160, 140)
    pic[((PX - 3) / 1.3) ** 2 + (PZ / 0.7) ** 2 < 1] = (20, 15, 15, 255)         # NT's painted rim
    face_ = Mesh(np.c_[gx, np.full(n * n, -8.0), gz], tri, uv[tri], images=[pic], attrs={'part': np.full(n * n, 2)})
    ex, ez = grid(1.7, 4.3, -1.3, 1.3, 27)
    r2 = np.clip(1.7 ** 2 - (ex - 3) ** 2 - ez ** 2, 0, None)
    ball = lambda part, out: Mesh(np.c_[ex, -6.45 - out - np.sqrt(r2), ez], quads(27), np.zeros((26 * 26 * 2, 3, 2)), images=[pic],
                                  attrs={'part': np.full(27 * 27, part)}, weights=[{'head': 1.0}] * 27 * 27)
    eye, cap = ball(0, 0.05), ball(18, 0.0)                                     # the eyeball stands out of its shell
    ms = [face_, eye, cap]
    P = prep.lids(ms, [18], 2, log=lambda *_: None)
    assert list(P) == [1] and set(cap.attrs['lid']) == {1}
    p = P[1]
    vis = hole(cap.co[:, 0], cap.co[:, 2])
    assert vis.sum() > 20 and (cap.co[vis, 1] < -6.5 - np.sqrt(1.7 ** 2 - (cap.co[vis, 0] - 3) ** 2 - cap.co[vis, 2] ** 2)).all()   # over the eyeball
    shut = LI.lid_picture(p, 1.0, 256, 64)
    assert (shut[..., 3] == 255).all() and np.abs(np.median(shut[..., :3].reshape(-1, 3), 0) - (200, 160, 140)).max() < 4   # the face's colour
    assert not LI.lid_picture(p, 0.0, 256, 64).any()
    card = lambda z, tip: [[2.7, -8.2, z], [3.3, -8.2, z], [3, -8.8, z + tip]]
    lash = Mesh(card(0.65, 0.3) + card(-0.65, -0.2), [[0, 1, 2], [3, 4, 5]], np.zeros((2, 3, 2)), attrs={'lash': np.ones(6, int)})
    prep.close_lashes([lash], P, log=lambda *_: None)
    half, down = (lash.co[lash.attrs['lash'] == k] for k in (3, 5))
    low = np.interp(3, p['x'], p['low'])
    assert len(half) == 6 and len(down) == 3 and abs(down[:2, 2].mean() - low) < 0.15 and down[2, 2] < down[0, 2], (down, low)   # upper ones only, on the shut lid's edge
    assert low < half[0, 2] < 0.65 - 0.2
    out_ = lash.co[lash.attrs['lash'] == 5]
    assert (out_[:, 1] < p['surf'](out_[:, 0], out_[:, 2])).all(), 'shut lashes inside the lid'
    tall = {**p, 'top': p['top'] * 3, 'low': p['low'] * 3}                      # a tall eye (Zidane's): its lashes turned on into the cheek
    lash = Mesh(card(float(np.interp(3, p['x'], tall['top'])), 0.0), [[0, 1, 2]], np.zeros((1, 3, 2)), attrs={'lash': np.ones(3, int)})
    prep.close_lashes([lash], {1: tall}, log=lambda *_: None)
    tip = lash.co[lash.attrs['lash'] == 5][2]
    assert tip[1] < p['surf'](tip[0], tip[2]) - 0.1, tip
    ex, ez = grid(1.0, 5.0, -2.2, 2.2, 27)                                      # the clear shell over an eyeball counts as one (Zidane's, 4.4 high)
    shell = Mesh(np.c_[ex, -8 + ((ex - 3) ** 2 + ez ** 2) / 8, ez], quads(27), np.zeros((26 * 26 * 2, 3, 2)), attrs={})
    assert len(prep._small_pieces([shell])) == 1
    cells = FA.lid_cells({1: p}, np.full((8, 8, 4), 255, np.uint8))
    shown = lambda e, st: [bool(cells[(e, st)][y:y + h, :, 3].any()) for y, h in FA.LASHES]
    assert shown(0, 'open') == [True, False, False] and shown(0, 'half') == [False, True, False] and shown(0, 'closed') == [False, False, True]
    y, h = FA.LASHES[1]                                                         # a band's picture lies where the mesh samples it: one texel in
    a = cells[(0, 'half')][y:y + h, :, 3]; assert not a[0].any() and not a[-1].any() and a[1:-1, 1:-1].all() and not a[:, 0].any()
    word = lambda u, v: (u // 16) << 2 | (v // 16) << 7                           # Zidane's ANGRY: a cell of its own for one eye, the open one for the other
    pats = lambda ang: [(None, 'EYE_OPEN', [word(0, 0)]), (None, 'EYE_ANGRY', [word(0, ang)]), (None, 'EYE_PAIN', [word(0, 144)])]
    st = [FA._states({'pats': pats(v), 'rect': (0, 0, 64, 48)}, None) for v in (96, 0)]
    assert st[0][(0, 96)] == st[1][(0, 0)] == 'open' and st[0][(0, 144)] == 'pain', st
    two = [{'pats': [(None, 'EX051', [word(0, v)])]} for v in (32, 64)]; st = [{(0, 32): 'pain'}, {(0, 64): 'open'}]   # guesses that differ: no wink
    FA._both_eyes(two, st); assert st == [{(0, 32): 'open'}, {(0, 64): 'open'}], st
    big = FA.lid_cells({1: p}, np.full((8, 8, 4), 255, np.uint8), FA.HD_LID); U, V = FA.HD_LID     # the texture-pack size: the same picture, larger
    for k, c in cells.items():
        small = big[k][V // 2::V, U // 2::U]
        assert big[k].shape == (FA.CH * V, FA.CW * U, 4) and np.abs(small.astype(int) - c).mean() < 6, k
    for k, r in B.LASH.items():
        assert r[1] + r[3] <= FA.CH and r[1] >= FA.LID

# the palm (build.py _palm) is square to the knuckle row, wherever the thumb hangs
J = {'h': np.zeros(3), 'a': np.array([1.0, 0.3, 0]), 'b': np.array([1.0, -0.3, 0]), 't': np.array([0.4, 0.4, 0.5]), 't2': np.array([0.7, 0.5, 0.9])}
n_ = B._palm(J, [['a'], ['b']], ['t', 't2'], 'h', 1)
assert abs(abs(n_[2]) - 1) < 1e-6, n_

# live lighting: an EX section's own settings (light.json) reach only its draws, and every draw sets the glow (one shared program)
import charmod_light as LT
a, b = [d['uniforms'] for d in LT.fx_draws('x', [1, 2], LT.settings({'lighting': True}), over={'%016x' % 2: {'glow': 0.8, 'glow_colour': '#ff0000'}})]
assert (a['u_glow'], b['u_glow'], b['u_glow_colour'], b['u_rim']) == (0.0, 0.8, '#ff0000', a['u_rim'])
lid = LT.fx_draws('x', [1], LT.settings({'lighting': True}), lids=[([5, 6], {'glow': 0.8})])[-1]            # every picture of an eyelid texture
assert lid['hash'] == ['%016x' % 5, '%016x' % 6] and lid['uniforms']['u_glow'] == 0.8 and lid['uniforms']['u_mat_on'] == 0.0

# a wider position range keeps one scale for all axes: the game takes x's for all three (Sephiroth's wing sank his EX form's feet)
import charmod_gmo as Gm
new = Gm.widen_ranges({'pos': ((1.0, 2.0, 1.0), (2.0,) * 3)}, {'pos': (np.array([-2.0, 0, -1.2]), np.array([1.0, 4, 1]), Gm._KLIM['pos'][2])})['pos']
o, sc = map(np.array, new)
assert len(set(new[1])) == 1 and (o - sc <= [-2, 0, -1.2]).all() and (o + sc >= [3, 4, 3]).all(), new

# an ornament rides on its cloth's weights
if importlib.util.find_spec('scipy'):
    c_ = np.array([[0.0, 0, 0], [1, 0, 0], [0.25, -1, 0], [0, 1, 0], [0.5, 0, 0], [0.51, 0, 0], [0.5, 0, 0.01], [0.25, 0.25, 9]])
    W_ = [{'a': 1.0}, {'b': 1.0}, {'z': 1.0}, {'c': 1.0}] + [{'z': 1.0} for _ in range(4)]
    B._ride(c_, np.array([[0, 1, 3], [4, 5, 6]]), W_, np.array([5, 5, 1, 5, 1, 1, 1, 1]), 1, 5, lambda *a: None)
    near = lambda w, **q: set(w) == set(q) and all(abs(w[b] - x) < 1e-9 for b, x in q.items())
    assert near(W_[2], a=0.75, b=0.25) and near(W_[7], a=0.5, b=0.25, c=0.25) and W_[0] == {'a': 1.0}, W_   # off its edge, over its face
    assert W_[4] == W_[5] == W_[6] and abs(sum(W_[4].values()) - 1) < 1e-9, W_                # a bead in one piece
    # a cape's hem next to the coat stays the cape's; the coat keeps its own
    c_ = np.array([[0, 1.0, 0], [0, 0.6, 0], [0.1, 0.5, 0], [0.1, 0.5, 0.1]]); W_ = [{'b_mant2': 1.0}, {'l_mant2a': 1.0}, {'l_cloth': 0.9, 'l_mant2a': 0.1}, {'l_cloth': 1.0}]
    B._whole_capes(c_, W_, np.array([1, 1, 1, 2]), lambda *a: None)
    assert W_[2] == {'l_mant2a': 1.0} and W_[3] == {'l_cloth': 1.0}, W_
    # a cape's point blown out and back hangs down, longer; its top and the other parts stay
    c_ = np.array([[0.2, 1.6, -0.1], [0.75, 0.5, -0.7], [0.75, 0.5, -0.7]]); o_ = c_.copy()
    B._hang_straight(c_, np.array([1, 1, 2]), [{'part': 1, 'x': 0.42, 'z': 0.18, 'y': (1.45, 0.95)}], lambda *a: None)
    assert np.allclose(c_[[0, 2]], o_[[0, 2]]) and 0.3 < c_[1, 0] < 0.43 and -0.3 < c_[1, 2] < -0.17 and c_[1, 1] < 0.4, c_
    # a dress takes the weights of retail's dress where it lies, also from the triangle beside the skirt's; sleeves keep theirs
    r_ = np.array([[0, 0, 0], [1, 0, 0], [0, .9, 0], [1, .9, 0.]]); rt_ = np.array([[0, 1, 2], [1, 3, 2]])
    rw_ = [{'b_cuffs1a': 1.0}, {'l_femur': 1.0}, {'hip': 1.0}, {'l_femur': 1.0}]
    c_ = np.array([[0.5, 0, .02], [.9, .8, .02], [.5, .5, 0]]); W_ = [{'l_tibia': 1.0}, {'r_femur': 1.0}, {'l_hand': 1.0}]
    B._skirt(c_, W_, np.array([1, 1, 1]), [{'parts': [1], 'bones': 'cuffs'}], (r_, rt_, rw_), lambda *a: None)
    assert abs(W_[0]['b_cuffs1a'] - .5) < 1e-6 and W_[1].get('l_femur', 0) > .8 and 'r_femur' not in W_[1] and W_[2] == {'l_hand': 1.0}, W_
    # a closed gown goes part way with the legs: each side with its own, the middle with both
    W_ = [{'hip': 1.0} for _ in range(3)]; pos_ = {'l_tibia': [.07, .5, 0]}
    B._skirt(np.array([[.5, .1, 0], [-.5, .1, 0], [0, .1, 0]]), W_, np.array([1, 1, 1]), [{'parts': [1], 'bones': 'cuffs', 'legs': .7}], (r_, rt_, rw_), lambda *a: None, pos_)
    assert abs(W_[0]['l_tibia'] - .7) < 1e-6 and 'r_tibia' not in W_[0] and abs(W_[1]['r_tibia'] - .7) < 1e-6 and abs(W_[2]['l_tibia'] - .35) < 1e-6, W_
    assert all(abs(sum(w.values()) - 1) < 1e-6 for w in W_), W_
    # the leg under it takes the cloth's picture, at the cloth's scale; the foot keeps its own
    k_ = np.array([[0, .3, 0], [1, .3, 0], [0, .9, 0], [.1, .4, -.1], [.2, .4, -.1], [.1, .5, -.1], [.1, 0, -.1], [.2, 0, -.1], [.1, .1, -.1]])
    t_, u_, m_ = np.arange(9).reshape(3, 3), np.zeros((3, 3, 2)), np.array([1, 0, 0]); u_[0] = [[0, .3], [1, .3], [0, .9]]   # (the cloth faces away from the leg)
    B._dye(k_, t_, u_, m_, [{'hip': 1.0}] * 3 + [{'l_tibia': 1.0}] * 6, np.array([1] * 3 + [0] * 6), [{'parts': [1], 'dye': True}], lambda *a: None)
    assert m_.tolist() == [1, 1, 0] and np.allclose(u_[1, 1] - u_[1, 0], [.1, 0]) and np.allclose(u_[1, 2] - u_[1, 0], [0, .1]) and not u_[2].any(), u_
    # cloth that ends on the skin: what is straight under it, not what lies beside its edge
    k2 = np.array([[0, .3, 0], [1, .3, 0], [0, .9, 0], [.1, .4, -.03], [.2, .4, -.03], [.1, .5, -.03], [.1, .27, -.03], [.2, .27, -.03], [.1, .29, -.03]]); m_ = np.array([1, 0, 0])
    B._dye(k2, t_, np.zeros((3, 3, 2)), m_, [{'hip': 1.0}] * 9, np.array([1] * 3 + [0] * 6), [{'parts': [1], 'dye': .05}], lambda *a: None)
    assert m_.tolist() == [1, 1, 0], m_
    c2, hip_ = np.array([[0.5, 0, .02]]), r_[2]
    B._skirt(c2, [{'l_tibia': 1.0}], np.array([1]), [{'parts': [1], 'bones': 'cuffs', 'out': .1}], (r_, rt_, rw_), lambda *a: None)
    d0, d1 = (np.linalg.norm((x - hip_)[[0, 2]]) for x in (c_[0], c2[0])); assert abs(d1 - d0 - .1) < 1e-6 and c2[0, 1] == 0, c2
    c3 = hip_ + np.array([[.2, -.3, 0], [.18, -.3, 0], [.22, -.3, 0], [.18, -.9, 0]]); c4 = c3.copy()   # cloth; under it, outside it, far below: only the 2nd moves
    B._skirt(c3, [{'l_tibia': 1.0}] * 4, np.array([1, 0, 0, 0]), [{'parts': [1], 'bones': 'cuffs', 'tuck': ([0], .02)}], (r_, rt_, rw_), lambda *a: None)
    assert np.allclose(c4[1] - c3[1], [.02, 0, 0]) and np.allclose(np.delete(c3, 1, 0), np.delete(c4, 1, 0)), c4 - c3
    # a cape's edge that lies on the mantle has the mantle's weights, all of them, also where it is lower than the cape's top
    w0 = {'chest': .5, 'a': .2, 'b': .15, 'c': .1, 'd': .05}; W_ = [dict(w0), {'x': 1.0}, {'x': 1.0}, {'x': 1.0}]
    B._attach(np.array([[0, 1.38, 0], [0, 1.38, 0], [.5, 1.4, 0], [0, .4, 0.]]), W_, np.array([7, 11, 11, 11]), [11], lambda *a: None)
    assert W_[1] == w0 and W_[3] == {'x': 1.0}, W_
# a weapon slot the retail model shrank to a point counts as empty
from ntmod import weapons as WE
assert WE._empty({}) and WE._empty({'pos': (np.zeros(3), np.full(3, 0.002), None)}) and not WE._empty({'pos': (np.zeros(3), np.array([0, 0, 0.3]), None)})
# a slot on a picture that a kept part also shows goes on one only weapons use (Bartz's EX cape and his swords)
from types import SimpleNamespace as NS
mats = {'wep0': [1], 'wep1': [2], 'cape': [1]}
M_ = NS(parts=[NS(name=n, to_bytes=lambda: b'') for n in mats], part_materials=lambda i: list(mats.values())[i], mat_textures=lambda mt: [mt])
G_ = NS(own_body_slots=lambda r: (r,), Model=lambda r: M_, model_ranges=lambda m: {}, own_weapon_textures=Gm.own_weapon_textures,
        part_extent=lambda b, r: {'pos': (np.zeros(3), np.ones(3), None)})
spec = WE.weapon_spec(G_, b'', ['wep0', 'wep1'])
assert spec['skin_materials'] == {'wep0': [2], 'wep1': [2]} and spec['textures'] == [2], spec
# a holstered copy of a weapon is found again, turned and moved, though it lists its vertices in another order
if importlib.util.find_spec('scipy'):
    g_ = np.random.default_rng(3); A_ = g_.random((40, 3)); T_ = g_.permutation(120).reshape(40, 3) % 40; o_ = g_.permutation(40)
    c, s_ = np.cos(2.0), np.sin(2.0); R_ = np.array([[c, -s_, 0], [s_, c, 0], [0, 0, 1]]); t_ = np.array([1.0, -2, 0.5])
    R2, t2, off = WE._copy_move(A_, T_, (A_ @ R_.T + t_)[o_], np.argsort(o_)[T_][::-1])
    assert off < 1e-6 and np.allclose(R2, R_) and np.allclose(t2, t_), (off, R2, t2)
    # a weapon turned about the hand and slid along its length finds retail's handle and place again
    yy, uu = [x.ravel() for x in np.meshgrid(np.linspace(-0.2, 0.9, 111), np.arange(8) * np.pi / 4)]
    rod = np.c_[0.02 * np.cos(uu), yy, np.where(yy > 0.1, 0.05, 0.02) * np.sin(uu)]          # handle below 0.1, a flat blade above
    rt = np.array([[i, i, i] for i in range(len(rod))]); R3 = WE._rot(np.array([1.0, 0, 0]), np.radians(12))
    fake = NS(new={'w': NS(co=(rod @ R3.T) + [0, 0.05, 0.08])}, old=lambda s: rod, tris=lambda s: rt, hand=lambda s: 'h', M=lambda b: np.eye(4))
    WE.Slots.seat_handle(fake, 'w', lambda *_: None)
    assert np.abs(fake.new['w'].co - rod).max() < 0.02, np.abs(fake.new['w'].co - rod).max()
    fake.new['w'].co = rod + [0, 0.4, 0]; WE.Slots.slide(fake, 'w', lambda *_: None)
    assert np.abs(fake.new['w'].co - rod).max() < 0.02
# NT's smoothness goes into the material map as roughness
from ntmod import prep as PR
px = {2: np.uint8([[[230, 0, 255, 255]]]), 3: np.uint8([[[128, 128, 255, 255]]])}
assert PR.material_pic({2: 2, 3: 3}, px.get, (1, 1))[0, 0].tolist() == [128, 128, 255, 25] and PR.material_pic({3: 3}, px.get, (1, 1))[0, 0, 3] == 255
# a cape modelled blown back is bent at its top to hang as the rig's does, as one sheet; the body stays
from ntmod import motion as MO
y_ = np.linspace(1.5, 0.3, 25); hang = np.c_[np.tile([-0.2, 0.0, 0.2], 25), np.repeat(y_, 3), np.full(75, -0.2)]
rig_ = NS(bones=[NS(name='chest', parent=-1), NS(name='b_mant1', parent=0)])
MO_ = MO.load, MO.bind_rest
MO.load = lambda b: (rig_, hang, np.arange(75).reshape(-1, 3), np.full((75, 1), 1), np.ones((75, 1)), [('body', 0)] * 25)
MO.bind_rest = lambda ch: np.array([np.linalg.inv(np.array([[1, 0, 0, 0], [0, 1, 0, 1.5], [0, 0, 1, -0.2], [0, 0, 0, 1.0]]))] * 2)
back = hang.copy(); d_ = 1.5 - hang[:, 1]; back[:, 1], back[:, 2] = 1.5 - d_ * np.cos(0.5), -0.2 - d_ * np.sin(0.5)
out = MO.lean(b'', np.r_[back, [[0, 1.0, 0]]], [{'b_mant1': 1.0}] * 75 + [{'chest': 1.0}], ('mant',), lambda *_: None)
MO.load, MO.bind_rest = MO_
assert np.abs(np.diff(out[45:75, 2])).max() < 0.03 and out[74, 1] < back[74, 1] and (out[75] == [0, 1.0, 0]).all(), out[60:]
if importlib.util.find_spec('scipy'):
    # texture seams are one place; two boots that touch at rest stay two
    pl = MO.places(np.zeros((4, 3)), [{'l_tibia': 1.0}, {'l_tibia': 1.0}, {'r_tibia': 0.9, 'r_femur': 0.1}, {'hip': 1.0}])[1]
    pg = MO.places(np.array([[1.4e-5, 0, 0], [1.6e-5, 0, 0], [1.2e-4, 0, 0], [1e-3, 0, 0]]), [{'chest': 1.0}] * 4)[1]
    assert pg[0] == pg[1] == pg[2] != pg[3], pg   # (0.01 mm grid cells had parted them)
    assert pl[0] == pl[1] != pl[2] and len(set(MO.places(np.zeros((2, 3)), [{'l_femur': 0.4, 'hip': 0.6}, {'r_femur': 0.4, 'hip': 0.6}])[1])) == 1
    # a row of points each near the next is no one place
    pr = MO.places(np.c_[np.arange(9) * 1.5e-4, np.zeros((9, 2))], [{'chest': 1.0}] * 9)[1]
    assert len(set(pr)) == 9, pr
    pr = MO.places(np.c_[np.r_[np.arange(9), 4] * 1.5e-4 + np.r_[np.zeros(9), 6e-6], np.zeros((10, 2))], [{'chest': 1.0}] * 10)[1]
    assert len(set(pr)) == 9 and pr[9] == pr[4], pr   # (but two on each other in it are)
    # two sheets that share a border keep it shut: one set of weights there, a face's own where one is; the rest keeps its own; a solid piece is left out
    qs = [{'a': 1.0}] * 3 + [{'b': 1.0}] * 3; MO.weld(np.zeros((6, 3)), np.array([[0, 1, 2], [3, 5, 4]]), qs, np.zeros(6, bool), np.arange(6) > 2, lambda *_: None)
    assert qs == [{'a': 1.0}] * 3 + [{'b': 1.0}] * 3, qs
    qx = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [1.00001, 0, 0], [0, 1.00001, 0], [1, 1, 0]], float); qt = np.array([[0, 1, 2], [3, 5, 4]])
    for held, want in ((None, .5), (3, 0.0)):
        qw = [{'a': 1.0}] * 3 + [{'b': 1.0}] * 3; h_ = np.zeros(6, bool)
        if held: h_[3:] = True
        MO.weld(qx, qt, qw, h_, np.zeros(6, bool), lambda *_: None)
        assert qw[1] == qw[3] and qw[2] == qw[4] and qw[1].get('a', 0.0) == want and qw[0] == {'a': 1.0} and qw[5] == {'b': 1.0}, qw
# every recipe's weapon steps (each form's too) name an item it has; a form's own list and 'keep' name real slots
for name, r in B.RECIPES.items():
    w = r.get('weapons') or {}
    for step in w.get('slots', []) + [t for v in w.get('forms', {}).values() for t in v]:
        assert step[0] not in ('fit', 'hold', 'double') or step[2] in w['items'], (name, step)
    assert {s for v in w.get('keep', {}).values() for s in v} <= {t[1] for t in w.get('slots', [])}, name
from ntmod.mouth import probe_offset, PROBE_BYTES

# the copies of a mouth: told apart within the bytes the .face file keeps (vertices of 48 bytes start with 16 of weights)
A, C = bytes(48), bytes(20) + b'\1' + bytes(27)
o = probe_offset([A * 3, A + C + A, A * 3])          # (the third: a second body section's)
assert o is not None and (A * 3)[o:o + PROBE_BYTES] != (A + C + A)[o:o + PROBE_BYTES]
assert probe_offset([A, A]) == 0 and probe_offset([A[:8], C[:4]]) is None
# prep.turn_hue: only the given colour turns, as bright as before
from ntmod import prep as _P
_p = np.array([[[200, 120, 20, 255], [90, 90, 90, 255], [20, 60, 200, 255]]], np.uint8)
_q = _P.turn_hue(_p, (12, 60), 268)
assert (_q[0, 1:] == _p[0, 1:]).all() and _q[0, 0, 2] == 200 and _q[0, 0, 1] == 20, _q
print('ok')

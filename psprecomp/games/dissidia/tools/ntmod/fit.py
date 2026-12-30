"""Fit a skinned model onto a 012 character's skeleton: the Blender add-on's "Replace body with my model" for a source
skeleton whose bones are matched by name (blender/io_scene_dissidia/own_model.fit + fit_body.fit_core), without Blender.

Each canonical source bone (Hips, Spine, Chest, Neck, Head, Left/Right Shoulder, Arm, ForeArm, Hand, UpLeg, Leg, Foot)
gets an affine map carrying its segment onto the matching game segment; vertices move by the weight-blended maps (like
skinning), so the mesh lands in the game's bind pose with the game's proportions. Weights go to the game bones by
WEIGHT_MAP; joints get smooth weight ramps (ankles, elbows) and the forearm a share of the hand's twist.

All positions are world coordinates (ntmod.mesh: Z up).
"""
import numpy as np

SIDES = ('Left', 'Right')
WEIGHT_MAP = {'Hips': 'hip', 'Spine': 'waist', 'Chest': 'chest', 'Neck': 'neck', 'Head': 'head'}
for _side, _s in (('Left', 'l_'), ('Right', 'r_')):
    WEIGHT_MAP.update({_side + 'Shoulder': _s + 'clavicle', _side + 'Arm': _s + 'uparm', _side + 'ForeArm': _s + 'foarm',
                       _side + 'Hand': _s + 'hand', _side + 'UpLeg': _s + 'femur', _side + 'Leg': _s + 'tibia',
                       _side + 'Foot': _s + 'foot'})


def _rot3(a, b):
    """shortest-arc rotation taking direction a onto direction b"""
    a = np.asarray(a, float) / np.linalg.norm(a)
    b = np.asarray(b, float) / np.linalg.norm(b)
    v = np.cross(a, b)
    c = float(a @ b)
    if c < -1 + 1e-9:                                    # opposite: half turn about any axis normal to a
        ax = np.cross(a, [1.0, 0, 0])
        if np.linalg.norm(ax) < 1e-6:
            ax = np.cross(a, [0, 1.0, 0])
        ax /= np.linalg.norm(ax)
        return 2 * np.outer(ax, ax) - np.eye(3)
    K = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + K + K @ K / (1 + c)


def _affine(M3=None, t=(0, 0, 0)):
    M = np.eye(4)
    if M3 is not None:
        M[:3, :3] = M3
    M[:3, 3] = t
    return M


def seg_map(an, cn, ab, cb, girth=1.0):
    """4x4 taking segment an->cn onto ab->cb: stretched along to the game's length, girth across, rotated, moved"""
    an, cn, ab, cb = (np.asarray(x, float) for x in (an, cn, ab, cb))
    dn = cn - an
    d = dn / np.linalg.norm(dn)
    along = np.linalg.norm(cb - ab) / np.linalg.norm(dn)
    S = np.eye(3) * girth + (along - girth) * np.outer(d, d)
    return _affine(t=ab) @ _affine(_rot3(dn, cb - ab) @ S) @ _affine(t=-an)


def rigid_map(an, ab, R3, scale):
    S = np.diag(scale) if np.ndim(scale) else np.eye(3) * scale
    return _affine(t=ab) @ _affine(R3 @ S) @ _affine(t=-np.asarray(an, float))


def hand_roll(R, hand_n, fing_n, thumb_n, hand_g, fing_g, thumb_g):
    """R (the forearm-to-hand direction match) turned about the game hand's axis (wrist to knuckles) so the source
    thumb lies on the game thumb's side: the shortest arc leaves the hand's roll as the source's rest pose had it, and
    NT's rest hands are turned against 012's (Squall's fist closed over the top of his gunblade's handle, not round it).
    -> (R, the turn in degrees)"""
    a = fing_g - hand_g
    a = a / np.linalg.norm(a)
    R1 = _rot3(R @ (fing_n - hand_n), a) @ R               # knuckles on the game's knuckles

    def across(v):
        v = v - (v @ a) * a
        return v / np.linalg.norm(v)
    tn, tg = across(R1 @ (thumb_n - hand_n)), across(thumb_g - hand_g)
    ang = np.arctan2(np.cross(tn, tg) @ a, tn @ tg)
    c, sn = np.cos(ang), np.sin(ang)
    K = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
    return (np.eye(3) + sn * K + (1 - c) * K @ K) @ R1, float(np.degrees(ang))


def build_maps(P, G, hands=None, log=None, girth=None):
    """P(canonical source bone) / G(game bone) -> world head position. own_model._maps with girth 1. hands:
    {'Left' / 'Right': (source knuckles, source thumb root)} (world) to turn each hand to the game's (hand_roll).
    girth: {'Arm': 1.15 ...}: that segment (both sides) thicker by this much; one stretched along alone looks drawn out."""
    maps, wide = {}, girth or {}
    an = np.array([P('Hips')[0], P('Hips')[1], P('LeftUpLeg')[2]])
    ab = np.array([G('hip')[0], G('hip')[1], G('l_femur')[2]])
    maps['Hips'] = seg_map(an, P('Neck'), ab, G('neck'))
    maps['Neck'] = maps['Hips']
    maps['Head'] = rigid_map(P('Neck'), G('neck'), np.eye(3), 1.0)
    for side, s in (('Left', 'l_'), ('Right', 'r_')):
        maps[side + 'Shoulder'] = seg_map(P(side + 'Shoulder'), P(side + 'Arm'), G(s + 'clavicle'), G(s + 'uparm'), wide.get('Shoulder', 1.0))
        maps[side + 'Arm'] = seg_map(P(side + 'Arm'), P(side + 'ForeArm'), G(s + 'uparm'), G(s + 'foarm'), wide.get('Arm', 1.0))
        maps[side + 'ForeArm'] = seg_map(P(side + 'ForeArm'), P(side + 'Hand'), G(s + 'foarm'), G(s + 'hand'))
        R = _rot3(P(side + 'Hand') - P(side + 'ForeArm'), G(s + 'hand') - G(s + 'foarm'))
        if hands and side in hands:
            R, deg = hand_roll(R, P(side + 'Hand'), *hands[side], G(s + 'hand'), G(s + 'fing3b'), G(s + 'fing1a'))
            if log:
                log('%s hand turned %.0f deg about its axis to the game hand' % (side, deg))
        maps[side + 'Hand'] = rigid_map(P(side + 'Hand'), G(s + 'hand'), R, 1.0)
        maps[side + 'UpLeg'] = seg_map(P(side + 'UpLeg'), P(side + 'Leg'), G(s + 'femur'), G(s + 'tibia'))
        maps[side + 'Leg'] = seg_map(P(side + 'Leg'), P(side + 'Foot'), G(s + 'tibia'), G(s + 'foot'))
        kz = G(s + 'foot')[2] / P(side + 'Foot')[2] if abs(P(side + 'Foot')[2]) > 1e-6 else 1.0
        maps[side + 'Foot'] = rigid_map(P(side + 'Foot'), G(s + 'foot'), np.eye(3), (1.0, 1.0, kz))
    for n in ('Spine', 'Chest'):                            # the column moves as one piece
        maps[n] = maps['Hips']
    return maps


def facing_and_size(P, G):
    """own_model.fit: the source turned about the vertical to face like the game skeleton and scaled to its height
    (head over the feet). -> 4x4"""
    lat_s = P('LeftUpLeg') - P('RightUpLeg'); lat_g = G('l_femur') - G('r_femur')
    ang = np.arctan2(lat_g[1], lat_g[0]) - np.arctan2(lat_s[1], lat_s[0])
    c, s = np.cos(ang), np.sin(ang)
    R = np.array([[c, -s, 0], [s, c, 0], [0, 0, 1.0]]) if np.hypot(lat_s[0], lat_s[1]) > 1e-6 else np.eye(3)
    hs = np.linalg.norm(P('Head') - (P('LeftFoot') + P('RightFoot')) / 2)
    hg = np.linalg.norm(G('head') - (G('l_foot') + G('r_foot')) / 2)
    k = hg / hs if hs > 1e-9 else 1.0
    return _affine(k * R)


def canonical_weights(weights, parent_of, canon):
    """{source bone: w} per vertex -> {canonical bone: w}: a bone not in `canon` (source name -> canonical) gives its
    weight to its nearest canonical ancestor, else Hips. A canonical name 'LeftHand@l_fing3b' (from `canon`) moves with
    LeftHand and weighs on the game bone l_fing3b."""
    memo = {}

    def target(b):
        if b in memo:
            return memo[b]
        x = b
        while x is not None:
            if x in canon:
                memo[b] = canon[x]
                return canon[x]
            x = parent_of.get(x)
        memo[b] = 'Hips'
        return 'Hips'
    out = []
    for w in weights:
        d = {}
        for b, x in w.items():
            if x > 0:
                t = target(b)
                d[t] = d.get(t, 0.0) + x
        out.append(d)
    return out


def carry(co, cweights, maps):
    """vertices (world) moved by their weight-blended maps; weights renamed to the game bones (normalised)"""
    out = np.empty_like(co)
    gws = []
    H = maps['Hips']
    for i, (p, d) in enumerate(zip(co, cweights)):
        acc = np.zeros(3); tot = 0.0
        g = {}
        for n, w in d.items():
            # 'LeftHand@l_fing3b': moves with LeftHand's map, weighted to the game bone after the @ (fingers)
            mn, _, gname = n.partition('@')
            if w <= 0 or mn not in maps:
                continue
            acc += w * (maps[mn][:3, :3] @ p + maps[mn][:3, 3]); tot += w
            gb = gname or WEIGHT_MAP.get(n)
            if gb:
                g[gb] = g.get(gb, 0.0) + w
        out[i] = acc / tot if tot > 0 else H[:3, :3] @ p + H[:3, 3]
        g = g or {'hip': 1.0}
        s = sum(g.values())
        gws.append({b: w / s for b, w in g.items()})
    return out, gws


def smooth_joint(co, weights, J, parent, child, above=0.05, below=0.04, radius=0.11):
    """fit_body.smooth_joint: weights blended across a joint along the limb (co, J in the armature's space)"""
    jp = J(child)
    a = jp - J(parent); a = a / np.linalg.norm(a)
    n = 0
    for i, (p, w) in enumerate(zip(co, weights)):
        gs = {b for b, x in w.items() if x > 0}
        if not gs or gs - {parent, child} or np.linalg.norm(p - jp) > radius:
            continue
        x = min(1.0, max(0.0, ((p - jp) @ a + above) / (above + below)))
        wc = x * x * (3 - 2 * x)
        d = {parent: 1.0 - wc, child: wc}
        if wc <= 1e-4:
            del d[child]
        if wc >= 1 - 1e-4:
            del d[parent]
        weights[i] = d
        n += 1
    return n


def twist_share(co, weights, J, s, share=0.5):
    """fit_body.twist_share: forearm skin takes part of the hand's twist, rising towards the wrist"""
    fa, hd = s + '_foarm', s + '_hand'
    el, wr = J(fa), J(hd)
    a = wr - el; L = np.linalg.norm(a); a = a / L
    n = 0
    for i, (p, w) in enumerate(zip(co, weights)):
        ws = {b: x for b, x in w.items() if x > 0}
        if set(ws) - {fa, hd} or fa not in ws:
            continue
        t = (p - el) @ a / L
        if t < 0.15 or t > 1.0 or np.linalg.norm(p - el - a * (t * L)) > 0.09:
            continue
        u = (t - 0.15) / 0.85
        wh = max(ws.get(hd, 0.0), share * u * u * (3 - 2 * u))
        weights[i] = {fa: 1 - wh, hd: wh}
        n += 1
    return n


def shoulders(co, weights, J, s, rco, rweights, full=0.10, none=0.18, blur=0.03):
    """the skin and clothes round a shoulder (all of it up to `full` metres from the joint, none past `none`) weighted as
    retail skins that place: its collarbone lifts the armpit and its helper bone (*_arm_help) turns the shoulder part of
    the way. NT's own shoulder bones, all counted as the upper arm, swung the whole shoulder up with a raised arm and
    left the arm long and thin at its root (Vaan, hands behind his head). rco, rweights: retail's vertices. -> how many"""
    from scipy.spatial import cKDTree
    fam = {'chest', 'neck', 'waist'} | {q + b for q in ('l_', 'r_') for b in ('clavicle', 'arm_help', 'uparm')}
    at = J(s + '_uparm')
    own = [i for i, w in enumerate(rweights) if w and set(w) <= fam and np.linalg.norm(rco[i] - at) < none + 3 * blur]
    if not own:
        return 0
    tree, n = cKDTree(rco[own]), 0
    for i, w in enumerate(weights):
        d = np.linalg.norm(co[i] - at)
        if d >= none or not set(w) <= fam:
            continue
        u = max(0.0, (d - full) / (none - full))
        f = 1.0 - u * u * (3 - 2 * u)
        dist, k = tree.query(co[i], k=min(12, len(own)))
        g = np.exp(-(dist ** 2 - dist.min() ** 2) / (2 * blur * blur)); g = f * g / g.sum()
        mix = {b: (1.0 - f) * x for b, x in w.items()}
        for x, q in zip(g, k):
            for b, y in rweights[own[q]].items():
                mix[b] = mix.get(b, 0.0) + x * y
        top = sorted(mix.items(), key=lambda kv: -kv[1])[:4]
        t = sum(x for _, x in top)
        weights[i] = {b: x / t for b, x in top if x > 1e-4}
        n += 1
    return n


def hard_wrist(weights, s):
    """each forearm / hand blend to the stronger of the two, as retail has it: a hand held turned half round (Gabranth's
    lower one on his joined blades) draws every blend between them in to the bone, his sleeve to a point at the wrist"""
    fa, hd = s + '_foarm', s + '_hand'
    for i, w in enumerate(weights):
        if w.get(fa, 0) > 0 and w.get(hd, 0) > 0:
            keep, gone = (fa, hd) if w[fa] >= w[hd] else (hd, fa)
            weights[i] = {**{b: x for b, x in w.items() if b != gone}, keep: w[fa] + w[hd]}


def hard_pieces(co, tri, weights, before, s, most=0.08):
    """a small piece of its own at the wrist (a ring, a bolt, a gem: up to `most` metres across) goes whole with the forearm or the hand, the one it had
    more of `before` the twist was shared out: blended, a turned hand tore Cloud's cuff to spikes. -> how many"""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    fa, hd = s + '_foarm', s + '_hand'
    co = np.asarray(co)
    at = np.unique(np.round(co * 2000).astype(int), axis=0, return_inverse=True)[1].ravel()    # (corners in one place are one: seams)
    t, k = at[np.asarray(tri)], int(at.max()) + 1
    n, lab = connected_components(coo_matrix((np.ones(2 * len(t)), (np.r_[t[:, 0], t[:, 1]], np.r_[t[:, 1], t[:, 2]])), shape=(k, k)), directed=False)
    lab, done = lab[at], 0
    for q in {lab[i] for i, w in enumerate(weights) if w.get(fa, 0) > 0 and w.get(hd, 0) > 0}:
        own = np.flatnonzero(lab == q)
        if np.ptp(co[own], axis=0).max() > most or any(set(weights[i]) - {fa, hd} for i in own):
            continue
        keep = fa if sum(before[i].get(fa, 0) - before[i].get(hd, 0) for i in own) >= 0 else hd
        for i in own:
            weights[i] = {keep: 1.0}
        done += 1
    return done


def joints(co, weights, J, has, hard=False, tri=None):
    """fit_core's joint passes, in the armature's space (hard: hard_wrist in place of the twist's share)"""
    before = [dict(w) for w in weights]
    for s in ('l', 'r'):
        if has(s + '_tibia', s + '_foot'):
            smooth_joint(co, weights, J, s + '_tibia', s + '_foot')
        if has(s + '_uparm', s + '_foarm'):
            smooth_joint(co, weights, J, s + '_uparm', s + '_foarm', 0.04, 0.04, 0.09)
        if has(s + '_foarm', s + '_hand'):
            hard_wrist(weights, s) if hard else twist_share(co, weights, J, s)
            if tri is not None:
                hard_pieces(co, tri, weights, before, s)


# ---------------------------------------------------------------- texture: one atlas for every picture

def _resize_straight(img, w, h, resample=None):
    """RGBA resized with colour and alpha apart: Pillow premultiplies RGBA when resizing, which turns the colour under
    alpha 0 black (an iris drawn under a cut-out, hair fringes)"""
    from PIL import Image
    resample = Image.BILINEAR if resample is None else resample
    rgb = np.array(Image.fromarray(np.ascontiguousarray(img[..., :3])).resize((w, h), resample))
    a = np.array(Image.fromarray(np.ascontiguousarray(img[..., 3])).resize((w, h), resample))
    return np.dstack([rgb, a])


def pad(pic, uv, chan=3):
    """the colour around every UV island becomes that of the island's nearest texel: NT's pictures are darker right outside
    the skin, and the filtered edge texels drew that as a line across the arms. uv: (n, 3, 2), v up. The outermost texel of
    an island is replaced too (it is already mixed with the outside), unless the island is too thin to have an inside.
    chan: how many channels (alpha stays: a cut-out's outline)"""
    from PIL import Image, ImageDraw, ImageFilter
    from scipy.ndimage import distance_transform_edt
    h, w = pic.shape[:2]
    on = Image.new('L', (w, h))
    d = ImageDraw.Draw(on)
    for t in np.asarray(uv) * [w, -h] + [0, h]:
        d.polygon([tuple(q) for q in t], fill=255, outline=255)
    inside = on.filter(ImageFilter.MinFilter(3))
    good = np.array(inside) | (np.array(on) & ~np.array(inside.filter(ImageFilter.MaxFilter(3))))
    if good.any():
        y, x = distance_transform_edt(good == 0, return_distances=False, return_indices=True)
        pic[..., :chan] = pic[y, x, :chan]


def atlas(mesh, size, extra=None, extra_size=None):
    """own_model.one_texture: every slot's picture in one size x size texture, a grid cell per distinct picture (cells
    stretched to fill), the UVs moved into their cell. Slots showing the same picture share a cell. -> (rgba uint8,
    cells, any cut-out). extra ({id(picture): companion picture}): a second extra_size atlas in the same layout, as
    mesh.extra_atlas (live lighting's material map); a picture with no companion gets a flat, non-metal, rough cell"""
    from PIL import Image
    used = sorted(set(mesh.mat.tolist()))
    key = lambda s: id(mesh.images[s]) if mesh.images[s] is not None else ('flat', s)
    cell_of, firsts = {}, []
    for s in range(len(mesh.images)):
        if s not in used and len(mesh.images) > 1:
            continue
        k = key(s)
        if k not in cell_of:
            cell_of[k] = len(firsts); firsts.append(s)
        cell_of[s] = cell_of[k]
    g = 1
    while g * g < len(firsts):
        g += 1
    rows = -(-len(firsts) // g)
    cw, chh = size // g, size // rows
    out = np.zeros((size, size, 4), np.uint8)                    # row 0 = top
    if extra is not None:
        es = extra_size or size
        ex = np.empty((es, es, 4), np.uint8); ex[...] = (128, 128, 0, 255)
        ew, eh = es // g, es // rows
    cut = False
    for k, s in enumerate(firsts):
        col, row_top = k % g, k // g
        img = mesh.images[s]
        if img is None:
            block = np.full((chh, cw, 4), 255, np.uint8)
        else:
            block = _resize_straight(img, cw, chh)
        if not mesh.cutout[s]:
            block[..., 3] = 255
        else:
            cut = True
        out[row_top * chh:(row_top + 1) * chh, col * cw:(col + 1) * cw] = block
        e = extra.get(id(img)) if extra is not None and img is not None else None
        if e is not None:
            ex[row_top * eh:(row_top + 1) * eh, col * ew:(col + 1) * ew] = _resize_straight(e, ew, eh)
    inset = np.array([1.0 / max(cw, 1), 1.0 / max(chh, 1)])
    uv = mesh.uv.copy()
    for t in range(len(mesh.tri)):
        k = cell_of.get(int(mesh.mat[t]), 0)
        col, row = k % g, rows - 1 - k // g                      # Blender v up: the first row is the top
        q = uv[t] - np.floor(uv[t].min(0))                       # tiled UVs: the face's own tile
        q = np.clip(q, inset, 1 - inset)
        uv[t] = (np.array([col, row]) + q) / np.array([g, rows])
    mesh.uv = uv
    mesh.mat[:] = 0
    pad(out, uv)
    mesh.images, mesh.cutout = [out], [cut]
    if extra is not None:
        pad(ex, uv, 4)
        mesh.extra_atlas = ex
    return out, len(firsts), cut

"""NT parts -> one tagged source mesh for the fit (what nt_prep.py did in Blender).

Every vertex carries attrs['part'] = the G1M submesh it came from (extra models: 100 + submesh), so later steps can
find the cape, the eye shells, the lashes. Pictures are RGBA uint8, row 0 = top; UVs Blender orientation (v up).
"""
import numpy as np

from .mesh import Mesh, to_world


def part_meshes(model, textures, part_base=0, drop=(), renames=None):
    """g1m.Model -> [Mesh] (one per submesh, LOD 0 only), weights on bone names (renamed by `renames`)"""
    names = [b.name for b in model.skeleton.bones]
    renames = renames or {}
    out = []
    for s in model.submeshes:
        if s.index in drop or s.lod != 0 or not len(s.triangles):
            continue
        n = len(s.positions)
        uv = s.uvs[s.triangles].astype(np.float64).copy()
        uv[..., 1] = 1.0 - uv[..., 1]                           # Blender v up
        weights = []
        for j, w in zip(s.joints, s.weights):
            d = {}
            for b, x in zip(j, w):
                if x > 1e-5:
                    nm = renames.get(names[b], names[b])
                    d[nm] = d.get(nm, 0.0) + float(x)
            weights.append(d)
        tex = next((t['id'] for t in s.textures if t['kind'] == 1), None)
        m = Mesh(to_world(s.positions), s.triangles, uv, None, weights, {'part': np.full(n, part_base + s.index)},
                 [tex], [False])
        m.shader = s.name or ''
        m.skin = 'Sss' in (s.name or '')                        # NT's skin shader (subsurface): drawn lighter than its texture
        m.cloth = getattr(s, 'cloth', 0) == 1                  # NT's cloth sim moves it (NUNO): its skin weights are a guess
        # material params / normals / occlusion (bake_maps). On the skin shader (faces, hands, eyeballs) kind 2 is subsurface data, not
        # metal / roughness: read as roughness its black made the eyeballs mirrors that showed the sky (blank pale eyes, 17 Dec)
        # The hair shader ('Hha': hair, beards, lash cards) neither: its kind 2 is the hair highlight; as metal the live lighting made
        # Jecht's beard a mirror of the sky (18 Dec)
        m.maps = {t['kind']: t['id'] for t in s.textures if t['kind'] in ((3, 5) if m.skin or 'Hha' in m.shader else (2, 3, 5))}
        out.append(m)
    return out


def tex_ids(meshes):
    return sorted({m.images[0] for m in meshes if isinstance(m.images[0], (int, np.integer))})


def resolve_pictures(meshes, pictures):
    """replace texture ids by the pictures ({id: rgba}); the same id stays the same array object (one atlas cell)"""
    for m in meshes:
        m.images = [pictures.get(i) if isinstance(i, (int, np.integer)) else i for i in m.images]


def hair_tint(img, rgb):
    """the picture's colour scaled so its (alpha-weighted) mean becomes rgb (0..1). -> new picture, gains"""
    p = img.astype(np.float64) / 255.0
    w = p[..., 3:4]
    mean = (p[..., :3] * w).reshape(-1, 3).sum(0) / max(float(w.sum()), 1e-6)
    gain = np.asarray(rgb, float) / np.maximum(mean, 1e-3)
    p[..., :3] = np.clip(p[..., :3] * gain, 0, 1)
    return (p * 255 + 0.5).astype(np.uint8), gain


def scalp_region(alpha, below=0.9):
    """the scalp: the low-alpha texels (< below) connected to the picture's edge (the hairline runs off the face
    sheet); enclosed low-alpha islands are skin-mask features, not hair. -> bool mask"""
    from scipy import ndimage
    lab, _n = ndimage.label(alpha < below)
    edge = np.unique(np.concatenate([lab[0], lab[-1], lab[:, 0], lab[:, -1]]))
    return np.isin(lab, edge[edge > 0])


def scalp(face, hair, keep_boxes=()):
    """NT's shader paints the hair colour over the face where its alpha is low (scalp, hairline); baked in: the face
    colour blended toward the hair's mean colour (a touch darker) by 1 - alpha, except inside keep_boxes (x0, y0, x1,
    y1 picture pixels: brows, eyes, nose, lips, ears, where the alpha is a skin mask). -> opaque picture"""
    h = hair.astype(np.float64) / 255.0
    w = h[..., 3:4]
    hc = (h[..., :3] * w).reshape(-1, 3).sum(0) / max(float(w.sum()), 1e-6) * 0.92
    f = face.astype(np.float64) / 255.0
    a = f[..., 3:4].copy()
    a[~scalp_region(a[..., 0])] = 1.0                      # lips, eyes, nostrils, paint: low alpha islands inside the skin
    for x0, y0, x1, y1 in keep_boxes:
        a[y0:y1, x0:x1] = 1.0
    f[..., :3] = f[..., :3] * a + hc * (1 - a)
    f[..., 3] = 1.0
    return (f * 255 + 0.5).astype(np.uint8)


def lashes(meshes, parts):
    """NT's upper lash cards: they move onto the face-animation texture with the eyelids (a closed lid hides them):
    attrs lash (1 = left eye, 2 = right) and lash_uv (where the vertex is in the strip the cards draw, 0..1, v up);
    drawn from both sides (the game culls back faces). -> the strip picture (cut from the cards' own pictures, before
    the scalp bake flattens their alpha; cards on two pictures (Kuja's upper card, his lower lashes in the hair's
    picture) each give a band of it, stacked)"""
    from PIL import Image
    sel = [m for m in meshes if m.attrs['part'][0] in parts]
    groups = {}
    for m in sel:
        groups.setdefault(id(m.images[0]), []).append(m)
    cuts = []
    for ms in groups.values():
        pic = ms[0].images[0]
        uvs = np.concatenate([m.uv.reshape(-1, 2) for m in ms])
        u0, v0 = uvs.min(0); u1, v1 = uvs.max(0)
        h, w = pic.shape[:2]
        u0, v0, u1, v1 = (float(np.clip(x, 0.0, 1.0)) for x in (u0, v0, u1, v1))   # (UVs a hair past the edge: an empty strip)
        cuts.append((ms, (u0, v0, u1, v1), pic[h - int(np.ceil(v1 * h)):h - int(v0 * h), int(u0 * w):int(np.ceil(u1 * w))]))
    W = max(c.shape[1] for _, _, c in cuts)
    bands = [np.asarray(Image.fromarray(c).resize((W, max(1, round(c.shape[0] * W / c.shape[1]))), Image.LANCZOS))
             if c.shape[1] != W else c for _, _, c in cuts]
    strip = np.concatenate(bands, 0).copy()
    H, y = strip.shape[0], 0
    for (ms, (u0, v0, u1, v1), _), b in zip(cuts, bands):
        lo, span = (H - y - b.shape[0]) / H, b.shape[0] / H   # the band's place in the strip, v up
        y += b.shape[0]
        for m in ms:
            m.attr('lash')[:] = np.where(m.co[:, 0] > 0, 1, 2)
            luv = np.zeros((len(m), 2))
            flat = m.uv.reshape(-1, 2)
            luv[m.tri.reshape(-1)] = np.c_[(flat[:, 0] - u0) / (u1 - u0), lo + span * (flat[:, 1] - v0) / (v1 - v0)]
            m.attrs['lash_uv'] = luv
            m.double_sided(np.ones(len(m), bool))
    return strip


def tag(meshes, tags):
    """attrs tag = N where bone `name` weighs more than 0.5 ({N: bone name})"""
    for m in meshes:
        t = m.attr('tag')
        for k, bone in tags.items():
            for i, w in enumerate(m.weights):
                if w.get(bone, 0.0) > 0.5:
                    t[i] = k


def _small_pieces(meshes, size=5.0):
    """the front vertices of every connected piece no wider than an eyeball or the clear shell over it (cm; Zidane's shell
    is 4.4 high): [n x 3], one per piece"""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    out = []
    for m in meshes:
        _, at = np.unique(np.round(m.co, 4), axis=0, return_inverse=True)
        at = at.ravel(); t = at[m.tri]
        e = np.concatenate([t[:, :2], t[:, 1:]])
        n, c = connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(at.max() + 1,) * 2), directed=False)
        c = c[at]
        lo, hi = np.full((n, 3), np.inf), np.full((n, 3), -np.inf)
        np.minimum.at(lo, c, m.co); np.maximum.at(hi, c, m.co)
        front = m.vertex_normals()[:, 1] < -0.1
        out += [m.co[(c == k) & front] for k in np.flatnonzero((hi - lo).max(1) < size)]
    return [p for p in out if len(p) > 3]


def lids(meshes, caps, face_part, log=print):
    """NT's eye shells replaced by eyelid patches (ntmod.lids) the game's face animation paints: attrs lid (1 = left eye,
    2 = right) and lid_uv (the place in the patch's picture, 0..1, v up); on the face's picture. -> {side: patch}"""
    from . import lids as L
    from scipy.spatial import cKDTree
    by = {m.attrs['part'][0]: m for m in meshes}
    if not caps or face_part not in by:             # no eyelid caps / no face (helmet): no lid pictures (face.make_sheet draws flat lids)
        return {}
    face = by[face_part]
    fpx = face.images[0].astype(np.float32) / 255.0
    f = (face.co, face.vertex_normals(), face.vertex_uv(), face.boundary_vertices(), fpx, face.tri)
    balls = _small_pieces([m for m in meshes if m is not face and m.attrs['part'][0] not in caps and m.attrs.get('lash') is None])
    out = {}
    for part in caps:
        o = by[part]
        co, front = o.co, o.vertex_normals()[:, 1] < -0.1          # (Tifa's and Yuna's shells have a back wall)
        # one shell per eye (Lightning), or both eyes in one part (Cloud): each side on its own
        both = co[:, 0].min() < 0 < co[:, 0].max() and min((co[:, 0] > 0).mean(), (co[:, 0] < 0).mean()) > 0.2
        P, T, W_, lid, luv = [], [], [], [], []
        for sel in ((co[:, 0] > 0, co[:, 0] <= 0) if both else (np.ones(len(co), bool),)):
            try:
                p = L.make_patch(co[sel], front[sel], *f, balls=balls, log=log)
            except ValueError as e:                 # the cap does not lie over the face's eye opening (Emperor): no lid there
                log('lid (part %d): %s; none' % (part, e))
                continue
            out[p['side']] = p
            nz, nx = p['co'].shape[:2]
            q = np.arange(nz * nx).reshape(nz, nx)
            a, b, c, d = (x.ravel() for x in (q[:-1, :-1], q[:-1, 1:], q[1:, :-1], q[1:, 1:]))
            tri = np.concatenate([np.c_[a, c, b], np.c_[b, c, d]])      # (x to the right, seen from the front: towards -Y)
            v = p['co'].reshape(-1, 3)
            T.append(tri + sum(map(len, P))); P.append(v)
            near = cKDTree(co[sel]).query(v)[1]
            W_ += [dict(o.weights[k]) for k in np.flatnonzero(sel)[near]]
            lid.append(np.full(len(v), p['side']))
            s_, t_ = np.meshgrid(np.linspace(0, 1, nx), np.linspace(1, 0, nz)); luv.append(np.c_[s_.ravel(), t_.ravel()])
        if not P:
            continue
        attrs = {k: np.repeat(x[:1], sum(map(len, P)), 0) for k, x in o.attrs.items()}
        o.co, o.tri, o.weights = np.concatenate(P), np.concatenate(T), W_
        o.uv, o.mat = np.zeros((len(o.tri), 3, 2)), np.zeros(len(o.tri), np.int64)
        o.attrs = {**attrs, 'lid': np.concatenate(lid), 'lid_uv': np.concatenate(luv)}
        o.images, o.cutout = [face.images[0]], [False]
    return out


def close_lashes(meshes, patches, radius=1.25, droop=20.0, most=65.0, short=0.4, log=print):
    """copies of the lash cards for a half shut and a shut lid, attrs lash +2 and +4 (3 = left eye half shut ... 6 = right
    eye shut): the face animation swaps pictures and moves nothing, so each picture shows its own copy (face.lid_cells).
    The upper lashes sit on the lid's edge (lids.edge), turned down as a lid turns about the eyeball (`radius`, cm) and up to
    `droop` degrees more, `most` in all (a tall eye's went on into the cheek: Zidane); at the corners, where the lid does not
    travel, they stay. They are `short`er by that share: they
    point at the viewer while the eye is open, and full length on a lowered lid they were a black brush (Tidus). The shut eye has no lower lashes: they lay behind the upper ones as a second row. NT world: cm, front = -Y, up = +Z"""
    from . import lids as L
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    n = up = 0
    for m in meshes:
        side = m.attrs.get('lash')
        if side is None or not np.isin(side, list(patches)).any():
            continue
        side = side.copy()
        first = np.unique(m.tri[np.isin(side, list(patches))[m.tri].all(1)])
        _, at = np.unique(np.round(m.co, 4), axis=0, return_inverse=True)   # (a card's vertices are split at UV seams)
        t = at.ravel()[m.tri]
        e = np.concatenate([t[:, :2], t[:, 1:]])
        piece = connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(at.max() + 1,) * 2), directed=False)[1][at.ravel()]
        base, upper = m.co.copy(), np.zeros(len(m.co), bool)
        place = {}
        for cover in (L.HALF, 1.0):
            co = base.copy()
            for s_, p in patches.items():
                sel = np.flatnonzero(side == s_)
                if not len(sel):
                    continue
                v = base[sel]
                top, low, to = (np.interp(v[:, 0], p['x'], z) for z in (p['top'], p['low'], L.edge(p, cover)))
                a, b = p['ends']
                d = np.where(np.abs((v[:, 0] - a) / (b - a) - 0.5) < 0.25, v[:, 2] - (top + low) / 2, -np.inf)
                high = np.full(piece.max() + 1, -np.inf)          # a card is an upper one when it starts above the middle of the
                np.maximum.at(high, piece[sel], d)                # opening, mid-eye (Lightning's droop past it, the rims meet at the corners)
                u = high[piece[sel]] > 0
                drop = np.maximum(top - to, 0)
                ang = np.minimum(drop / radius + np.radians(droop) * drop / max(float((top - low).max()), 1e-6), np.radians(most))
                size = 1 - short * np.minimum(2 * drop / max(float((top - low).max()), 1e-6), 1)
                dy, dz = size * (v[:, 1] - p['surf'](v[:, 0], top)), size * (v[:, 2] - top)
                new = np.c_[v[:, 0], p['surf'](v[:, 0], to) + dy * np.cos(ang) - dz * np.sin(ang), to + dz * np.cos(ang) + dy * np.sin(ang)]
                new[:, 1] = np.minimum(new[:, 1], p['surf'](new[:, 0], new[:, 2]) - 0.03)      # (never in the lid or cheek)
                co[sel[u]] = new[u]; upper[sel[u]] = True
            place[cover] = co
        up += int(upper.sum())
        for k, (cover, co) in enumerate(place.items(), 1):
            on = np.zeros(len(m.co), bool); on[first] = True
            if cover >= 1:
                on[:len(upper)] &= upper
            src = np.unique(m.tri[on[m.tri].all(1)])
            if not len(src):
                continue
            tag = 'shut%d' % k
            m.double_sided(on, tag=tag)                           # (its own vertices, reversed; the cards have both faces already)
            c = m.attrs[tag] > 0
            m.co[c] = co[src]
            m.attrs['lash'][c] = side[src] + 2 * k
            n += int(c.sum())
    for p in patches.values():
        p['lashes'] = n > 0
    log('lashes: %d vertices copied onto the half shut and shut lids (%d upper lash vertices)' % (n, up))


def bake_maps(meshes, pics, decode, ao=0.6, metal=0.5, relief=0.0, log=print):
    """NT's shading maps baked into the colour pictures (012 draws one texture with vertex light): kind 5 red = ambient
    occlusion (creases, seams), mixed in by `ao`; kind 2 blue = metal mask, whose mid tones go darker by `metal` (NT's
    metal reads deeper than its albedo); kind 3 = tangent-space normals, whose fine relief (seams, folds, muscle
    lines) is shaded in by `relief`: darker where the surface tilts away, lit from above in texture space. Same UV
    layout as the colour picture; resized to it when the sizes differ"""
    from PIL import Image
    done = set()
    for m in meshes:
        t = m.images[0]
        if t in done or t not in pics or not getattr(m, 'maps', None):
            continue
        done.add(t)
        h, w = pics[t].shape[:2]

        def chan(kind, c):
            if kind not in m.maps:
                return None
            im = Image.fromarray(decode(m.maps[kind])[..., c])
            return np.asarray(im.resize((w, h), Image.BILINEAR) if im.size != (w, h) else im, np.float64)[..., None] / 255.0
        occ, mt = chan(5, 0), chan(2, 2)
        p = pics[t].astype(np.float64)
        rgb = p[..., :3] / 255.0
        if relief and 3 in m.maps:
            rgb = rgb * relief_shade(chan(3, 0), chan(3, 1), relief)
        if occ is not None:
            rgb = rgb * (1.0 - ao * (1.0 - occ))
        if mt is not None:
            rgb = rgb * (1.0 - metal * mt * (1.0 - rgb))
        p[..., :3] = rgb * 255.0
        pics[t] = (p + 0.5).astype(np.uint8)
        log('maps baked: texture %d (occlusion %s, metal %s, relief %s)' % (t, occ is not None, mt is not None,
                                                                          bool(relief and 3 in m.maps)))


def material_pic(maps, decode, shape):
    """NT's shading maps for the native build's live lighting, one RGBA picture in the colour picture's UV layout:
    R, G = the tangent-space normal's x, y (kind 3), B = metal (kind 2 blue), A = roughness: kind 2 red turned round (it is
    smoothness: 0.9 on every fighter's eye gloss, 0.2 to 0.6 on armour, 0.05 on capes; read as roughness, Kefka's cloth, all of it
    in the metal mask, shone like polished metal). None when the part has no normal map. Missing metal / roughness: none / rough"""
    from PIL import Image
    if not maps or 3 not in maps:
        return None
    h, w = shape

    def chan(kind, c, fill):
        if kind not in maps:
            return np.full((h, w), fill, np.uint8)
        im = Image.fromarray(np.ascontiguousarray(decode(maps[kind])[..., c]))
        return np.asarray(im.resize((w, h), Image.BILINEAR) if im.size != (w, h) else im, np.uint8)
    return np.dstack([chan(3, 0, 128), chan(3, 1, 128), chan(2, 2, 0), 255 - chan(2, 0, 0)])


def relief_shade(r, g, amount):
    """tangent-space normal map channels (0..1, z rebuilt from x, y) -> shade factor (h, w, 1): 1 on flat surface, darker
    as the normal tilts (creases, seams); amount 0 = no change. Darken only: a light direction in texture space lands at
    random on rotated UV islands (pale blotches on Kain's chest), and the live lighting gives the direction"""
    x, y = r * 2 - 1, g * 2 - 1
    z = np.sqrt(np.clip(1 - x * x - y * y, 0, 1))
    return np.clip(1 + amount * (z - 1), 0.0, 1.0)


assert abs(relief_shade(np.array([0.5]), np.array([0.5]), 1.0)[0] - 1.0) < 0.01   # flat normal: unchanged
assert relief_shade(np.array([0.5]), np.array([0.9]), 1.0)[0] < 1.0               # tilted: darker, never lighter


def turn_hue(pic, span, to, least=0.35):
    """the picture with its colours of hue span (from, to; degrees) and at least that saturation at hue `to`, as bright as before"""
    rgb = pic[..., :3].astype(np.float32)
    hi, lo = rgb.max(-1), rgb.min(-1)
    c = np.maximum(hi - lo, 1e-6)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    h = np.where(hi == r, (g - b) / c % 6, np.where(hi == g, (b - r) / c + 2, (r - g) / c + 4)) * 60
    on = (h >= span[0]) & (h <= span[1]) & (hi - lo >= least * hi) & (hi > 40)
    k = (np.array([5, 3, 1]) + to / 60) % 6
    new = hi[..., None] - (hi - lo)[..., None] * np.clip(np.minimum(k, 4 - k), 0, 1)
    out = pic.copy()
    out[..., :3][on] = new[on].round().astype(np.uint8)
    return out


def brighten(pic, g):
    """the picture brightened by g, per texel no more than its brightest channel takes (no clip, no hue shift)"""
    p = pic.astype(np.float64)
    rgb = p[..., :3]
    p[..., :3] = rgb * np.minimum(g, 255.0 / np.maximum(rgb.max(-1, keepdims=True), 1.0))
    return (p + 0.5).astype(np.uint8)


def skin_gain(meshes, pics, gain, log=print):
    """the texels the skin-shaded parts (NT 'Sss': face, arms, hands) map, brightened by gain: NT's subsurface shader
    draws skin about this much lighter than its texture, 012 draws the texture as it is (12 Dec: NT Bartz / Cloud skin
    ~1.4x darker than retail on the same stage). Only those texels: clothes on the same texture stay"""
    from PIL import Image, ImageDraw
    masks = {}
    for m in meshes:
        t = m.images[0]
        if not getattr(m, 'skin', False) or t not in pics:
            continue
        h, w = pics[t].shape[:2]
        if t not in masks:
            masks[t] = Image.new('L', (w, h), 0)
        d = ImageDraw.Draw(masks[t])
        for tri in m.uv:
            d.polygon([(float(u) * w, (1.0 - float(v)) * h) for u, v in tri], fill=255)
    from scipy import ndimage
    for t, mk in masks.items():
        sel = ndimage.binary_fill_holes(np.asarray(mk) > 0)   # the eye openings too: prep.lids paints the lids from them (were 1.35x darker)
        pics[t] = np.where(sel[..., None], brighten(pics[t], gain), pics[t])
        log('skin x%.2f: texture %d, %d texels' % (gain, t, int(sel.sum())))

"""The face animation for the NT eyelids and lashes (TexAnm): the rig's eye groups rewritten for a 512 x 256 target,
cell sheets of their own, and the sheets and the skin's eyelid texture on one palette (the animation copies raw palette
indices). Was nt_facesheet.py / nt_facepal.py.

Retail: each fighter's face texture gets small eye / mouth rectangles repainted from a cell sheet (target p_<code>_01,
source p_<code>_01a). The groups are named per model: left / right, EYE1 / EYE2, EYE / COPY, or a single EYE (or left)
for both eyes; lip / LIP is the mouth; others (Cloud's WEP, Vaan's tue) animate other textures and are left alone.
Here the target is the NT eyelid texture (512 x 256):
  left eye  target (0, 0, 256, 128)     right eye target (256, 0, 256, 128)     a single eye group: (0, 0, 512, 128)
  in a cell: rows 0..63 the eyelid (ntmod.lids' patch), then three bands of lashes (LASHES): NT's own of the open eye, and
  their copies on a half shut and a shut lid (prep.close_lashes): a cell shows one of the three
  lid states (share of the eye opening the upper lid covers): COVER
  each eye group has a sheet of its own (the first p_<code>_01a, the second a new texture p_<code>_01b), 512 x 512, its
  cells 256 x 128 at u 0 / 256, v 0 / 128 / 256 / 384; a single eye group's 512 x 128 cells (both eyes) are in 01a
  at u 0. Cell origins are 5-bit multiples of 16 (< 512), so a sheet holds at most 8 eye cells (4 for both eyes).
  The retail patterns are kept (names, timings); each retail cell gets a lid state from the names of the patterns that
  show it (DEFAULT / OPEN / ANGRY / SMILE, CLOSE / SHUT, PAIN, DOWN; a BLINK's first cell is the closed one), else
  from the named cell of the same group that looks most like it in the retail sheet (the EX patterns). Looking aside
  (LEFT, LEFTUP, ...) is the open lid. The lips get the unused corner (480, 224, 32, 32) of the target, and their cells
  are marker cells in the second sheet (MARKERS, one solid colour per mouth shape of ntmod.mouth: the retail cells mapped
  by the same rules, mouth.LIP_NAMES); the runtime reads the corner to pick the mouth copy (mouth.write_face).
"""
import copy
import re
import struct

import numpy as np
from PIL import Image

import charmod_gim as gim
import charmod_gmo as G

CW, CH, LID = 256, 128, 64
LASHES = ((64, 28), (92, 14), (106, 22))                   # rows (start, height) of the open, half shut and shut lashes in a cell
HD_LID = (2, 8)                                             # the texture-pack lids: this many times the game's 512 x 256, across and
                                                            # down (a band of lashes is 256 x 14 for 4 x 1 cm: at 4 x 4 the mip its
                                                            # width asks for blurred the lashes to grey bars)
SPARE = (480, 224, 32, 32)
COVER = {'open': 0.0, 'half': 0.5, 'pain': 0.6, 'closed': 1.0}
NAME_STATE = (('DEFAULT', 'open'), ('OPEN', 'open'), ('CLOSE', 'closed'), ('SHUT', 'closed'), ('PAIN', 'pain'),
              ('ANGRY', 'open'), ('DOWN', 'half'), ('SMILE', 'open'),   # retail moves only the brow for these two
              ('LEFT', 'open'), ('RIGHT', 'open'), ('UP', 'open'))
EYE_SLOTS = [(0, 0), (0, 128), (0, 256), (0, 384), (256, 0), (256, 128), (256, 256), (256, 384)]
BOTH_SLOTS = [(0, 0), (0, 128), (0, 256), (0, 384)]
SHEET = re.compile(r'_\d1a(?=\.|$)')                        # a face sheet: _01a, the EX Modes' own _11a, _21a
SHEET2 = re.compile(r'_\d1b(?=\.|$)')
MARKERS = [(256 + 32 * k, 384) for k in range(8)]        # in the second sheet: free in both layouts (an eye uses <= 7 cells)
# the brows' shape (mouth.BROWS), by the first eye's pattern: a see-through colour of its own in the bottom left texel of its cell
BROW_NAMES = (('ANGRY', 1), ('PAIN', 2))
BROW_RGBA = [(0, 0, 0, 0), (1, 0, 0, 0), (2, 0, 0, 0)]
BROW_MARKERS = [(256 + 32 * k, 416) for k in range(3)]   # (the same colours where mouth.write_face finds their palette index)
BROW_SPOT = (0, CH - 1)
CELL_ORDER = [('open', 0), ('closed', 0), ('pain', 2), ('open', 1), ('half', 0), ('pain', 0)]   # (lid, brow) of the cells; what does not fit falls off the end
LASH_RGB, LASH_STEP = (30, 20, 18), 51                    # one dark lash colour, its alpha in steps of this
MARK_RGB = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0), (255, 0, 255), (0, 255, 255), (255, 128, 0), (128, 0, 255)]


def leaf_str(p):
    s = p[:p.index(b'\0')].decode('latin-1')
    return s, (len(s) + 1 + 3) & ~3


def cell(u, v, lo, hi):
    return (hi << 22) | (lo << 12) | ((v // 16) << 7) | ((u // 16) << 2)


def _str_leaf(s, rest=b''):
    b = s.encode('latin-1') + b'\0'
    return b + b'\0' * (-len(b) % 4) + rest


def _groups(mm):
    """the TexAnm groups: [{'chunk', 'label', 'target', 'tex', 'rect', 'source', 'pats': [(leaf, name, words)]}]"""
    ta = next((c for c in mm.children if c.type == 0x0F and c.name == 'TexAnm'), None)
    out = []
    for g in [c for c in ta.children if c.type == 0x0F] if ta else []:
        e = {'chunk': g, 'label': g.name.split('_', 1)[1] if '_' in g.name else g.name, 'pats': []}
        for leaf in [c for c in g.children if c.type == 0x80F1]:
            st, at = leaf_str(leaf.payload)
            if st.startswith('target:'):
                e['target'], e['tex'], e['rect'] = leaf, st[7:], struct.unpack_from('<4I', leaf.payload, at)
                e['target_rest'] = leaf.payload[at + 16:]
            elif st.startswith('source:'):
                e['source'], e['source_name'], e['source_rest'] = leaf, st[7:], leaf.payload[at:]
            elif st[:1].isdigit():
                n = (len(leaf.payload) - at) // 4
                e['pats'].append((leaf, st.split('_', 1)[1] if '_' in st else st, list(struct.unpack_from('<%dI' % n, leaf.payload, at))))
        out.append(e)
    return out


def _base(name):
    return name.rsplit('.', 1)[0].lower()


def _eye_groups(gs):
    """-> (eye groups in order, the face texture they repaint, lip groups); [] when the model has none"""
    eyes = [g for g in gs if g['label'].upper().startswith('EYE') or g['label'].lower() in ('left', 'right', 'copy')]
    if not eyes:
        return [], None, []
    face = _base(eyes[0]['tex'])
    eyes = [g for g in eyes if _base(g['tex']) == face]
    lips = [g for g in gs if g not in eyes and g['label'].upper().startswith('LIP') and _base(g['tex']) == face]
    if len(eyes) == 2 and eyes[0]['label'].lower() == 'right':
        eyes = eyes[::-1]                                       # left first: the left eye's cells, x 0 of the target
    return eyes[:2], face, lips


def _cells_of(w):
    return None if w & 3 else (((w >> 2) & 31) * 16, ((w >> 7) & 31) * 16)


def _states(g, retail_sheet, names=NAME_STATE, fallback='open'):
    """retail cell (u, v) -> lid state, for one eye group (or mouth shape, for the LIP group with mouth.LIP_NAMES)"""
    st, blink = {}, {}
    for _, name, words in g['pats']:
        cs = [c for c in map(_cells_of, words) if c is not None]
        up = name.upper()
        if 'BLINK' in up and len(cs) >= 2:
            blink.setdefault(cs[0], 'closed')
            blink.setdefault(cs[1], 'open')
            continue
        hit = next((s for k, s in names if k in up), None)
        if hit and len(set(cs)) == 1:
            st[cs[0]] = hit
    for c, s in blink.items():                                  # a blink closes the eye: its first cell is closed, even where
        if s == 'closed' or c not in st:                        # DOWN shows the same picture (Warrior of Light, Cecil, Bartz)
            st[c] = s
    every = {c for _, _, words in g['pats'] for c in map(_cells_of, words) if c is not None}
    rest = every - set(st)
    if rest and st and retail_sheet is not None:            # the EX patterns' cells: the named one they look most like
        x, y, w, h = g['rect']
        def pic(c):
            a = retail_sheet[c[1]:c[1] + h, c[0]:c[0] + w, :3].astype(np.float32)
            return a if a.shape[:2] == (h, w) else None
        known = [(c, pic(c)) for c in st]
        known = [(c, p) for c, p in known if p is not None]
        for c in rest:
            p = pic(c)
            if p is None or not known:
                st[c] = fallback
                continue
            st[c] = st[min(known, key=lambda k: float(((k[1] - p) ** 2).mean()))[0]]
    for c in rest:
        st.setdefault(c, fallback)
    return st


def _both_eyes(eyes, sts):
    """the two eyes of a pattern get one lid state, the more open one (no retail pattern winks; a guess can differ: Kefka's EX form)"""
    other = {name: words for _, name, words in eyes[1]['pats']}
    for _, name, words in eyes[0]['pats']:
        for a, b in zip(*([c for c in map(_cells_of, w) if c is not None] for w in (words, other.get(name, [])))):
            sts[0][a] = sts[1][b] = min(sts[0][a], sts[1][b], key=COVER.get)


def lid_cells(patches, lash_rgba, q=(1, 1)):
    """patches {1: lids.make_patch, 2: ...} (prep.lids), lash_rgba the lash strip (uint8) ->
    {(eye 0 / 1, state): 256 x 128 RGBA uint8} for every state in COVER: the lid patch's picture, then the lashes of the lid's place.
    q: that many times the size (across, down), the lashes' alpha smooth (the texture-pack pictures, lid_pictures)"""
    from .lids import lid_picture
    q0, q = q
    W = CW * q0
    if lash_rgba is None:                   # no lash cards (lashes painted on the face): an empty, see-through strip
        lash_rgba = np.zeros((8, 8, 4), np.uint8)
    def strip(h):
        lash = np.asarray(Image.fromarray(lash_rgba).convert('RGBA').resize((W - 2 * q0, (h - 2) * q), Image.LANCZOS))
        lash = np.pad(lash, ((q, q), (q0, q0), (0, 0)))    # (the mesh samples a band one texel in from its edges, build._eyelid_material:
                                                           # drawn over all of it, the half shut eye's lower lashes ended mid-strand)
        lash[..., :3] = LASH_RGB            # one dark lash colour: the strip's see-through pixels are white, and filtering
                                            # blended that into the lash edges (pale lashes); alpha alone carries the shapes
        lash[lash[..., 3] < 24, 3] = 0      # (a nearly clear texel writes depth and hides the lashes behind it)
        if q == 1:                          # (each step has a palette entry of its own: sheet_palette; on / off, the lower
            lash[..., 3] = (lash[..., 3].astype(int) + LASH_STEP // 2) // LASH_STEP * LASH_STEP   # lashes were a row of black blocks)
        return lash
    out = {}
    for eye in (0, 1):
        p = patches.get(eye + 1)
        for state, cover in COVER.items():
            c = np.zeros((CH * q, W, 4), np.uint8)
            c[LID * q:, :, :3] = LASH_RGB        # hidden lashes: see-through, same colour
            if p is not None:
                c[:LID * q] = lid_picture(p, cover, W, LID * q)
            else:                            # no eyelid found: a flat skin-coloured lid
                c[:int(round(LID * q * cover))] = (219, 176, 148, 255)
            y, h = LASHES[(0 if cover == 0 else 1 if cover < 1 else 2) if p is not None and p.get('lashes') else 0]
            if y == LASHES[0][0] and cover >= 1:
                y = None                     # (no copies to show: none over a shut lid)
            if y is not None:
                c[y * q:(y + h) * q] = strip(h)
            out[(eye, state)] = c
    return out


def make_sheet(lid_pics, lash_rgba):
    """the lid cells (lid_cells); rewrite_rig lays them out on the sheets each rig's eye groups need"""
    return lid_cells(lid_pics, lash_rgba)


def save_cells(path, lid_pics, lash_rgba):
    """the lid cells at the game's size and HD_LID times it, for lid_pictures at packaging (hd/lids.npz)"""
    lo, hi = lid_cells(lid_pics, lash_rgba), lid_cells(lid_pics, lash_rgba, HD_LID)
    np.savez_compressed(path, **{'%s%d_%s' % (n, *k): c for n, d in (('lo', lo), ('hi', hi)) for k, c in d.items()})


def _tex_name(t):
    return t.children[0].payload.split(b'\0')[0].decode('latin-1')


def _sheet_textures(m):
    return [i for i, x in enumerate(m.texs) if SHEET.search(_tex_name(x)) or SHEET2.search(_tex_name(x))]


def sheet_texture(m):
    return next(i for i, x in enumerate(m.texs) if SHEET.search(_tex_name(x)))


def _add_sheet(m, first):
    """a second sheet texture (a copy of `first`, named ..._01b), appended after the last texture -> its index"""
    t = copy.deepcopy(m.texs[first])
    old = t.children[0].payload.split(b'\0')[0].decode('latin-1')
    t.children[0].payload = _str_leaf(SHEET.sub(lambda q: q[0][:-1] + 'b', old))
    t.name = (m.texs[first].name or 'texture') + 'b'
    kids = m.mm.children
    i = max(k for k, c in enumerate(kids) if c.type == m.texs[first].type)
    kids.insert(i + 1, t)
    m.texs = m.mm.find(G.C.TEXTURE)
    return next(k for k, x in enumerate(m.texs) if x is t), t.children[0].payload.split(b'\0')[0].decode('latin-1')


def rewrite_rig(rig_bytes, cells):
    """the rig's TexAnm eye groups rewritten (once) onto sheets of their own -> (bytes, note)"""
    m = G.Model(rig_bytes)
    gs = _groups(m.mm)
    eyes, face_tex, lips = _eye_groups(gs)
    if not eyes:
        return rig_bytes, 'no eye groups'
    if any(SHEET2.search(_base(g.get('source_name', ''))) for g in eyes) or eyes[0]['rect'][2:] in ((CW, CH), (2 * CW, CH)):
        return rig_bytes, 'TexAnm already rewritten'
    t1 = sheet_texture(m)
    try:
        retail = gim.decode(m.texture_image(t1))
    except Exception:
        retail = None
    both = len(eyes) == 1
    sheets = [np.zeros((512, 512, 4), np.uint8)]
    names = [m.texs[t1].children[0].payload.split(b'\0')[0].decode('latin-1')]
    texs = [t1]
    t2, n2 = _add_sheet(m, t1)                                    # the second eye's cells and the mouth markers
    sheets.append(np.zeros((512, 512, 4), np.uint8)); names.append(n2); texs.append(t2)
    report = []
    sts = [_states(g, retail) for g in eyes]
    if not both:
        _both_eyes(eyes, sts)
    for k, (g, st) in enumerate(zip(eyes, sts)):
        brow = lambda name: 0 if k else next((b for n, b in BROW_NAMES if n in name.upper()), 0)
        want = {(st.get(c, 'open'), brow(name)) for _, name, words in g['pats'] for c in map(_cells_of, words) if c is not None}
        order = sorted(want | {('open', 0)}, key=lambda s: (CELL_ORDER.index(s) if s in CELL_ORDER else 9, s))
        slots = BOTH_SLOTS if both else EYE_SLOTS
        order = order[:min(len(slots), 7)]
        pos = {s: slots[i] for i, s in enumerate(order)}
        sh = sheets[k]
        for (s, b), (u, v) in pos.items():
            if both:
                sh[v:v + CH, u:u + CW] = cells[(0, s)]
                sh[v:v + CH, u + CW:u + 2 * CW] = cells[(1, s)]
            else:
                sh[v:v + CH, u:u + CW] = cells[(k, s)]
            sh[v + BROW_SPOT[1], u + BROW_SPOT[0]] = BROW_RGBA[b]
        rect = (0, 0, 2 * CW, CH) if both else (CW * k, 0, CW, CH)
        g['target'].payload = _str_leaf('target:' + g['tex'], struct.pack('<4I', *rect) + g['target_rest'])
        g['source'].payload = _str_leaf('source:' + names[k].replace('.tga', '.tm2'), g['source_rest'])
        for leaf, name, words in g['pats']:
            out = []
            for w in words:
                c = _cells_of(w)
                if c is None:
                    out.append(w)                                   # a jump: unchanged
                    continue
                s = st.get(c, 'open')
                u, v = pos.get((s, brow(name)), pos.get((s, 0), pos[('open', 0)]))
                out.append(cell(u, v, (w >> 12) & 0x3FF, w >> 22))
            st_s, at = leaf_str(leaf.payload)
            leaf.payload = leaf.payload[:at] + struct.pack('<%dI' % len(out), *out)
        report.append('%s %s' % (g['chunk'].name, '/'.join(s + ['', ' angry', ' pain'][b] for s, b in order)))
    from .mouth import SHAPES, LIP_NAMES
    for k, (u, v) in enumerate(MARKERS[:len(SHAPES)]):
        sheets[1][v:v + 32, u:u + 32, :3] = MARK_RGB[k]
        sheets[1][v:v + 32, u:u + 32, 3] = 255
    for c, (u, v) in zip(BROW_RGBA, BROW_MARKERS):
        sheets[1][v:v + 32, u:u + 32] = c
    for g in lips:                                              # the mouth: marker cells into the target's unused corner
        st = _states(g, retail, LIP_NAMES, 'default')
        g['target'].payload = _str_leaf('target:' + g['tex'], struct.pack('<4I', *SPARE) + g['target_rest'])
        g['source'].payload = _str_leaf('source:' + names[1].replace('.tga', '.tm2'), g['source_rest'])
        for leaf, name, words in g['pats']:
            out = []
            for w in words:
                c = _cells_of(w)
                if c is None:
                    out.append(w)
                    continue
                u, v = MARKERS[SHAPES.index(st.get(c, 'default'))]
                out.append(cell(u, v, (w >> 12) & 0x3FF, w >> 22))
            st_s, at = leaf_str(leaf.payload)
            leaf.payload = leaf.payload[:at] + struct.pack('<%dI' % len(out), *out)
        used = [s_ for s_ in SHAPES if s_ in set(st.values())]
        report.append('%s -> mouth %s' % (g['chunk'].name, '/'.join(used)))
    for t, sh in zip(texs, sheets):
        m.set_texture_image(t, gim.wrap_for_gmo(gim.encode(sh, indexed=False)))   # (shared_palette puts them on 256 colours)
    left = [g['chunk'].name for g in gs if g not in eyes and g not in lips]
    return m.to_bytes(), 'TexAnm rewritten: ' + ', '.join(report) + ('; left as is: ' + ', '.join(left) if left else '')


def retarget(mm, name):
    """the eye and mouth groups' targets -> texture `name` (the eyelids', or without them the cell sheet, never drawn): the
    target named the body's atlas, and the eye cells overwrote its top 128 rows in game (Kain's suit flat lavender, 16 Dec).
    Groups on other textures (Cloud's WEP) keep theirs."""
    eyes, face_tex, lips = _eye_groups(_groups(mm))
    for g in eyes + lips:
        g['target'].payload = _str_leaf('target:' + name.decode('latin-1'), struct.pack('<4I', *g['rect']) + g['target_rest'])


def sheet_palette(img):
    """the cell sheets' picture on 256 colours -> (indices, palette): clear, the lashes' see-through steps and the mouth markers
    exact, the rest for the lids (a quantizer over all of it matched faint lash pixels to grey and cyan)"""
    fixed = [(0, 0, 0, 0)] + [(*LASH_RGB, a) for a in range(LASH_STEP, 255, LASH_STEP)] + [(*c, 255) for c in MARK_RGB] + BROW_RGBA[1:]
    a = img[..., 3].astype(int)
    idx = np.where(a < 255, np.minimum((a + LASH_STEP // 2) // LASH_STEP, 4), -1)   # (clear and the lash steps: entries 0-4)
    for k, c in enumerate(fixed[5:], 5):
        idx[(img == c).all(-1)] = k
    rest = idx < 0
    pal = np.zeros((256, 4), np.uint8); pal[:len(fixed)] = fixed
    if rest.any():
        q = Image.fromarray(img[rest][None, :, :3]).quantize(256 - len(fixed), method=Image.Quantize.MEDIANCUT, kmeans=4,
                                                               dither=Image.Dither.NONE)
        p = np.array(q.getpalette(), np.uint8).reshape(-1, 3)[:256 - len(fixed)]
        pal[len(fixed):len(fixed) + len(p)] = np.c_[p, np.full(len(p), 255)]
        idx[rest] = np.asarray(q)[0].astype(int) + len(fixed)
    return idx.astype(np.uint8), pal


def shared_palette(rig_bytes, skin, has_lids=True):
    """the rig's sheet re-encoded with a palette of its own colours and the skin's eyelid texture (the body's first material's) fully
    transparent on that palette. -> rig bytes (skin changed in place)"""
    m = G.Model(rig_bytes)
    ts = _sheet_textures(m)                                 # 01a, and 01b when the eyes have a sheet each: one palette
    t = ts[0]
    pics = [gim.decode(m.texture_image(k)) for k in ts]
    idx, pal = sheet_palette(np.concatenate(pics, 0))
    y = 0
    for k, p in zip(ts, pics):
        m.set_texture_image(k, gim.wrap_for_gmo(gim.encode_indexed(np.ascontiguousarray(idx[y:y + p.shape[0]]), pal)))
        y += p.shape[0]
    # the eyelid texture: the one the body's first material (the eyelid mesh) shows. Not always texture 1: Cloud's 2nd / 3rd costume
    # models number the body's textures 0, 1, and making texture 1 clear there hid the whole body (player invisible in a mirror, 11 Dec)
    if not has_lids:                                # no eyelid mesh (no caps): the first material is the body itself
        retarget(m.mm, m.texs[t].children[0].payload.split(b'\0')[0])
        return m.to_bytes()
    # the eye and mouth groups must paint that texture, by a name no other one has: with the retail name they painted the first
    # texture so called (Cloud's body atlas: a yellow shirt; Kuja's 64 x 64 cape texture, past its end: he was invisible)
    m = G.Model(G.own_body_slots(m.to_bytes())[0])          # (apply_skin does the same: its slot numbers are the skin's)
    ti = m.mat_textures(skin['slots']['body']['materials'][0])[0]
    old = leaf_str(m.texs[ti].children[0].payload)[0]
    name = (old.rsplit('.', 1)[0] + '_lid.tga').encode('latin-1')
    m.texs[ti].children[0].payload = _str_leaf(name.decode('latin-1'))
    retarget(m.mm, name)
    lid = 'body.tex%d' % ti
    if lid in skin['blobs']:
        w, h = gim.decode(skin['blobs'][lid]).shape[1::-1]
        assert w >= 2 * CW and h >= CH, 'the eye cells do not fit the eyelid texture (%dx%d)' % (w, h)   # (the game writes past its end)
        skin['blobs'][lid] = gim.wrap_for_gmo(gim.encode_indexed(np.zeros((h, w), np.uint8), pal))
    return m.to_bytes()


def _lid_looks(model_bytes):
    """every picture the animation makes of the eyelid texture -> [(texture-pack id, indices, palette, [the places it repaints])]"""
    import texpack_id as TP
    m = G.Model(model_bytes)
    eyes, _, lips = _eye_groups(_groups(m.mm))
    names = [_base(t.children[0].payload.split(b'\0')[0].decode('latin-1')) for t in m.texs]
    if not eyes or not _base(eyes[0]['tex']).endswith('_lid') or _base(eyes[0]['tex']) not in names:
        return []
    def planes(name):
        d = m.texture_image(names.index(_base(name)))[4:]
        info = TP.ge.parse(d)
        off, w, h, fmt, order = info['img']
        assert fmt == 5 and order == 0, 'an eyelid sheet is not an unswizzled 8-bit texture'
        return np.frombuffer(d[off:off + w * h], np.uint8).reshape(h, w), bytes(d[info['pal'][0]:info['pal'][0] + 4 * info['pal'][1]])
    lid, pal = planes(eyes[0]['tex'])
    sheet = {g['source_name']: planes(g['source_name'])[0] for g in eyes + lips}
    frames = lambda g: {n: [c for c in map(_cells_of, words) if c is not None] for _, n, words in g['pats']}
    f = [frames(g) for g in eyes]
    looks = {x for n in f[0] for x in zip(*[k.get(n, f[0][n]) for k in f])}      # (both eyes play the same pattern)
    mouths = [None] + sorted({(k, c) for k, g in enumerate(lips) for cs in frames(g).values() for c in cs})
    out = []
    for look in sorted(looks):
        for mouth in mouths:
            a, put = lid.copy(), []
            for g, (u, v) in [*zip(eyes, look)] + ([(lips[mouth[0]], mouth[1])] if mouth else []):
                x, y, w, h = g['rect']
                a[y:y + h, x:x + w] = sheet[g['source_name']][v:v + h, u:u + w]
                put.append((x, y, w, h))
            out.append((TP.make_id(a.tobytes(), TP.GE_TFMT_CLUT8, a.shape[1], a.shape[0], pal.ljust(1024, b'\0')), a, pal, put))
    return out


def lid_ids(model_bytes):
    """texture-pack ids of every picture the animation makes of the eyelid texture (its contents change with each blink and
    mouth shape, and the runtime matches a draw's shader by the picture's hash) -> [int]; [] for a model without one"""
    return list(dict.fromkeys(x[0] for x in _lid_looks(model_bytes)))


def lid_pictures(model_bytes, cells, have=()):
    """those pictures HD_LID times the size, put together from the cells save_cells wrote (the game's own size gives a lash
    14 rows: grey blocks close up) -> {id: RGBA uint8}, without the ids in `have`"""
    lo = {k[2:]: c.astype(int) for k, c in cells.items() if k.startswith('lo')}
    out = {}
    for i, a, pal, put in _lid_looks(model_bytes):
        if i in have or i in out:
            continue
        rgba = np.frombuffer(pal.ljust(1024, b'\0'), np.uint8).reshape(256, 4)[a]
        big = rgba.repeat(HD_LID[1], 0).repeat(HD_LID[0], 1)
        for x, y, w, h in put:
            if h != CH:                                     # (the mouth marker)
                continue
            for e in range(w // CW):                        # (one eye group: both eyes in one cell)
                c = rgba[y:y + CH, x + e * CW:x + (e + 1) * CW].astype(int)
                k = min((k for k in lo if k[0] == str((x + e * CW) // CW)), key=lambda k: np.abs(lo[k] - c).mean())   # its state: the palette moved the colours a little
                X, Y = (x + e * CW) * HD_LID[0], y * HD_LID[1]
                big[Y:Y + CH * HD_LID[1], X:X + CW * HD_LID[0]] = cells['hi' + k]
        out[i] = big
    return out

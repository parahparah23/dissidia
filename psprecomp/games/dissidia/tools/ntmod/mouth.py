"""NT mouth shapes on the 012 face animation: the mouth region of the face baked once per shape, and a .face file that tells
the runtime which copy to draw (runtime/src/psp_draw_variant.cpp).

012 changes the mouth with its TexAnm LIP group (cells of a mouth picture); the NT face is a mesh with a rig of its own
(jaw, lip and cheek bones) that the 012 skeleton does not have. NT's expressions are in character/p_<code>/
p_<code>_face.gapk (G2A, ntmod.g2a): default, attack, damage, guard, dead, summon. Each shape here is one of them:
  0 default  bind pose (the face as it is built without this)
  1 half     'dead'    (lips apart)
  2 open     'attack'  (open, teeth)
  3 angry    'guard'   (teeth set)
  4 pain     'damage'  (grimace)
Only the mouth's bones are posed (the jaw = the bone the open mouth turns most, everything under it, and the rig's bones no
higher than the lower lip + MARGIN: lips, corners, lower cheeks), so the eyes and brows stay as built. Every triangle with a corner that one of the shapes
moves is taken out of the face and added back once per shape on vertices of its own (attrs['mouth'] = shape + 1); the
corners at the edge of that region do not move in any shape, so each copy meets the face exactly.
build._eyelid_material puts copy k on material slot 2 + k (after the body, before the hair cards); each slot is a run of
draws of its own in the GMO, its meshes named ...-mouth<k> (dfx.encode.encode_part_arrays slot_names).

The game picks the shape: face.rewrite_rig points the LIP group's cells at marker cells (one solid colour per shape) in
the second sheet, and the group copies the current one into the eyelid texture's spare corner. The .face file (write_face,
from the finished GMO) lists the eyelid draws (where the runtime reads that corner), the marker colours as palette
indices, and the copy draws with their shape; the runtime draws only the copy of the shape it read.
"""
import os
import re
import struct

import numpy as np

from .mesh import from_world, to_world

SHAPES = ('default', 'half', 'open', 'angry', 'pain')
NT_EXPR = {'half': 'dead', 'open': 'attack', 'angry': 'guard', 'pain': 'damage'}
LIP_NAMES = (('DEFAULT', 'default'), ('HALF', 'half'), ('SHOUT', 'open'), ('OPEN', 'open'), ('WIN', 'open'),
             ('ANGRY', 'angry'), ('PAIN', 'pain'), ('SMILE', 'default'))
BROWS = ('default', 'angry', 'pain')                      # the brow copies, picked by the EYE group's pattern (face.BROW_NAMES)
NT_BROW = {'angry': 'guard', 'pain': 'damage'}
BROW_BONES = {*range(187, 191), *range(195, 202)}         # the same in every NT face pack: over the lids, the brows, between them
MARGIN = 2.0                  # NT units (cm) above the lower lip's highest bone that still count as the mouth
EPS = 0.005                   # a vertex moved less than this (cm) by every shape is not part of the mouth region


def face_pack(package):
    """the NT face expressions' path for a body package (character/p_two200_1p1c/... -> character/p_two200/p_two200_face.gapk)"""
    m = re.match(r'character/(p_[a-z]+\d+)_', package)
    return 'character/%s/%s_face.gapk' % (m.group(1), m.group(1)) if m else None


def _worlds(bones, local):
    """bind / posed model matrices; local: {bone index: (rot xyzw or None, pos or None)}"""
    from .g1m import qmat
    W = []
    for i, b in enumerate(bones):
        rot, pos = local.get(i, (None, None))
        M = np.eye(4)
        M[:3, :3] = qmat(b.rot if rot is None else rot)
        M[:3, 3] = b.pos if pos is None else pos
        W.append(M if b.parent < 0 else W[b.parent] @ M)
    return np.stack(W)


def mouth_bones(sk, animated, opened):
    """the jaw (of the animated bones with animated bones under them, the one the open mouth `opened` {bone: rot} turns
    most) and the mouth's bones -> (set of bone indices, jaw)"""
    kids = {}
    for i, b in enumerate(sk.bones):
        kids.setdefault(b.parent, []).append(i)

    def under(i):
        out, todo = [], list(kids.get(i, []))
        while todo:
            j = todo.pop()
            out.append(j)
            todo += kids.get(j, [])
        return out
    def turn(i):
        q = opened.get(i)
        return 0.0 if q is None else 2 * float(np.arccos(min(1.0, abs(float(np.dot(q / np.linalg.norm(q), sk.bones[i].rot / np.linalg.norm(sk.bones[i].rot)))))))
    jaw = max((i for i in animated if any(j in animated for j in under(i))), key=turn)
    sub = {jaw, *[j for j in under(jaw) if j in animated]}
    top = max(sk.bones[j].abs_pos[1] for j in sub) + MARGIN
    return sub | {i for i in animated if sk.bones[i].abs_pos[1] <= top}, jaw


def shape_skins(sk, anims, log=print, brow=False):
    """brow: the brow shapes (BROWS) instead of the mouth's -> ({shape: (n bones, 4, 4) skinning matrices posed - bind}, moved bone set) or (None, None)"""
    byname = dict(anims)
    if not all(v in byname for v in NT_EXPR.values()):
        log('mouth: the face pack has no %s: no mouth shapes' % ', '.join(v for v in NT_EXPR.values() if v not in byname))
        return None, None
    ids = {int(b.name[5:]): i for i, b in enumerate(sk.bones) if b.name.startswith('bone_')}
    animated = {ids[b] for a in byname.values() for b in a.bones if b in ids}
    if not animated:
        return None, None
    opened = {ids[b]: v['rot'] for b, v in byname[NT_EXPR['open']].sample(0).items() if b in ids and 'rot' in v}
    mb, jaw = mouth_bones(sk, animated, opened)
    shapes, expr = (BROWS, NT_BROW) if brow else (SHAPES, NT_EXPR)
    if brow:
        mb = {ids[b] for b in BROW_BONES if b in ids} & animated - mb
    bind = _worlds(sk.bones, {})
    inv = np.linalg.inv(bind)
    out = {}
    for shape in shapes:
        if shape not in expr:
            continue
        a = byname[expr[shape]]
        s = a.sample(0 if a.frames <= 1 else a.frames - 1)
        local = {ids[b]: (v.get('rot'), v.get('pos')) for b, v in s.items() if b in ids and ids[b] in mb}
        out[shape] = np.einsum('nij,njk->nik', _worlds(sk.bones, local), inv)
    log('brows: %d bones' % len(mb) if brow else 'mouth: jaw %s, %d mouth bones' % (sk.bones[jaw].name, len(mb)))
    return out, mb


def add_copies(meshes, sk, renames, skins, shapes=SHAPES, attr='mouth', log=print):
    """the mouth (or brow) region of `meshes` (in place) taken out and added back once per shape (attrs[attr] = shape + 1) ->
    number of region triangles (0: nothing moves). The brows' leaves the lids, the lashes and the mouth's copies alone"""
    names = {renames.get(b.name, b.name): i for i, b in enumerate(sk.bones)}
    moving = set()
    for M in skins.values():
        moving |= {i for i in range(len(M)) if not np.allclose(M[i], np.eye(4), atol=1e-6)}
    total = 0
    for m in meshes:
        cand = np.array([any(names.get(b, -1) in moving for b in w) for w in m.weights], bool)
        if not cand.any():
            continue
        P = from_world(m.co)
        posed = {}
        for shape, M in skins.items():
            Q = P.copy()
            for v in np.nonzero(cand)[0]:
                acc, tw = np.zeros(3), 0.0
                for b, x in m.weights[v].items():
                    j = names.get(b)
                    if j is None:
                        acc += x * P[v]
                    else:
                        acc += x * (M[j, :3, :3] @ P[v] + M[j, :3, 3])
                    tw += x
                Q[v] = acc / tw if tw > 0 else P[v]
            posed[shape] = Q
        own = np.zeros(len(P), bool)
        if attr == 'brow':
            for a in ('mouth', 'lid', 'lash'):
                own |= np.asarray(m.attrs[a]) > 0 if a in m.attrs else False
            if own.any():                                    # (its edge too: the vertices at the same places)
                at = {tuple(p) for p in np.round(P[own], 4)}
                own |= np.array([tuple(p) in at for p in np.round(P, 4)])
            for Q in posed.values():
                Q[own] = P[own]
        moved = np.zeros(len(P), bool)
        for Q in posed.values():
            moved |= np.linalg.norm(Q - P, axis=1) > EPS
        sel = moved[m.tri].any(1)
        if not sel.any():
            continue
        used = np.unique(m.tri[sel])
        keep = ~sel
        rtri, ruv, rmat = m.tri[sel], m.uv[sel], m.mat[sel]
        m.tri, m.uv, m.mat = m.tri[keep], m.uv[keep], m.mat[keep]
        m.attr(attr)
        n0 = len(m.co)
        for k, shape in enumerate(shapes):
            remap = np.full(n0, -1, np.int64)
            remap[used] = len(m.co) + np.arange(len(used))
            co = to_world(posed[shape][used]) if shape in posed else m.co[used]
            m.co = np.concatenate([m.co, co])
            m.weights = m.weights + [dict(m.weights[i]) for i in used]
            for key, v in list(m.attrs.items()):
                m.attrs[key] = np.concatenate([v, v[used]])
            m.attrs[attr][-len(used):] = k + 1
            m.tri = np.concatenate([m.tri, remap[rtri]])
            m.uv = np.concatenate([m.uv, ruv])
            m.mat = np.concatenate([m.mat, rmat])
        total += int(sel.sum())
        log('%s: part %d: %d triangles x %d shapes (%d vertices each)' % (attr, int(m.attrs['part'][0]), int(sel.sum()), len(shapes), len(used)))
    return total


# ---------------------------------------------------------------- the .face file

MAGIC = b'DFAC'
VERSION = 1
KEY_BYTES = 64
PROBE_BYTES = 16


def probe_offset(datas):
    """the first offset whose PROBE_BYTES (all the .face file keeps) tell every two different `datas` apart, or None"""
    datas = set(datas)                               # (a second body section repeats the first one's copies)
    for off in range(0, min(map(len, datas)) - PROBE_BYTES + 1, 4):
        if len({d[off:off + PROBE_BYTES] for d in datas}) == len(datas):
            return off
    return None


def part_twins(raw, log=print):
    """fighter GMO bytes with every mouth copy distinct. A piece that two shapes pose alike (Tifa's 2p: 125 triangles) comes out as the
    same bytes twice, and the runtime could not tell which shape a draw is: the lowest bit of a late vertex's x (0.03 mm) does"""
    import model_lod
    from dfx.gmo import Character
    import charmod_gmo as G
    out = bytearray(raw)
    for sec in range(G.mesh_sections(raw)):
        alike = {}                                   # draws the runtime sees alike at their start -> [(shape, name, vertex array, indices, draw bytes)]
        for part in Character.load(G.swap_section(raw, sec)).parts:
            for msh in part.meshes:
                name = re.search(r'(mouth|brow)\d+$', msh.name or '')
                if not name or not msh.draws:
                    continue
                arr = part.arrays[msh.draws[0].array_ref & 0xFFF]
                st, idx = arr.fmt.stride, model_lod.expanded_indices(msh, False)
                data = b''.join(arr.raw[i * st:(i + 1) * st] for i in idx)
                alike.setdefault((arr.fmt.word, len(idx), data[:2 * st][:KEY_BYTES]), []).append((name.group(0), msh.name, arr, idx, data))
        for (word, n, _), copies in alike.items():
            st, wide = copies[0][2].fmt.stride, 2 if word >> 7 & 3 == 2 else 4
            first = {}                               # draw bytes -> the first copy with them
            for shape, name, arr, idx, data in copies:
                twin = first.setdefault(data, (shape, arr))
                if twin[0] == shape:
                    continue
                at = raw.find(arr.raw, raw.find(arr.raw) + 1)          # the twins' arrays are equal too: the second in the file
                # a late vertex (the first two are the .lod file's key) where the other copies differ already
                spot = next((j for j in range(n - 1, 1, -1) if idx[j] not in idx[:2] and
                             len({d[j * st:j * st + st] for *_, d in copies}) == len({d for *_, d in copies})), None)
                if at < 0 or spot is None or word >> 7 & 3 < 2 or twin[1] is arr or sum(d == data for *_, d in copies) > 2:
                    log('face: mouth copy %s cannot be told from its twin' % name)
                    continue
                out[at + idx[spot] * st + st - 3 * wide] ^= 1
    return bytes(out)


def write_face(gmo_path, log=print):
    """the .face file for a finished fighter GMO with mouth copies (bytes), or None. Layout (little endian):
      'DFAC' u32 version, u16 marker x, u16 marker y, u8 marker index -> shape [256] (0xFF unknown),
      u32 rows; per row: u8 kind (0 eyelid, 1 copy), u8 shape, u16 key bytes, u32 vertex type, u32 count,
      u32 probe offset, u16 probe bytes, u16 flags, key [KEY_BYTES], probe [PROBE_BYTES]
    then, for game builds that know it (the others stop reading there and show the default brows), 'BROW' u16 marker x,
      u16 marker y, u8 marker index -> brow shape [256], u32 rows, rows that replace the ones above: kind 2 a draw with soft
      edges, 3 a brow copy; flags 1 soft edges (drawn twice: the solid part, then the see-through part without depth),
      2 a section without markers (always shape 0)"""
    import sys
    tools = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    if tools not in sys.path:
        sys.path.insert(0, tools)
    import model_lod
    from dfx.gmo import Character
    import charmod_gmo as G
    import charmod_gim as gim
    from . import face
    raw = open(gmo_path, 'rb').read()
    def tag_of(msh):                                 # (kind, shape, soft) by the mesh's name (build._eyelid_material slot_names)
        t = re.search(r'-(soft)?(?:(mouth|brow)(\d+)|lid)?$', msh.name or '')
        return ({'mouth': 1, 'brow': 3}.get(t.group(2), 2), int(t.group(3) or 0), bool(t.group(1))) if t and (t.group(1) or t.group(2)) else (None, 0, False)
    shape_of = lambda msh: tag_of(msh)[1] if tag_of(msh)[0] == 1 else None
    x, y = face.SPARE[:2]
    table, brows = bytearray(b'\xff' * 256), bytearray(b'\xff' * 256)
    rows = []
    groups = {}
    any_fixed = False
    for sec in range(G.mesh_sections(raw)):          # each body section (Cecil's second form, the EX Modes): its own draws
        data_s = G.swap_section(raw, sec)
        gm = G.Model(data_s)
        c = Character.load(data_s)
        if not any(tag_of(msh)[0] for p in c.parts for msh in p.meshes):
            continue
        gs = face._groups(gm.mm)
        eyes, face_tex, lips = face._eye_groups(gs)
        lip = lips[0] if lips and eyes else None
        target = face._base(lip['tex']) if lip else None
        # fixed: a rig face.rewrite_rig left as it was (a costume without a face sheet: Squall's 2p; a second section):
        # no markers to read, so the default copy all along (copy 0's own draw stands in for the eyelid: it reads an
        # unknown marker, shape 0)
        fixed = lip is None or not face.SHEET2.search(face._base(lip['source_name']))
        any_fixed |= fixed and any(shape_of(msh) is not None for p in c.parts for msh in p.meshes)
        if not fixed:                                # marker cell -> shape (face.MARKERS layout), its palette index in the sheet
            sheet_i = next(i for i, t in enumerate(gm.texs) if face._base(t.children[0].payload.split(b'\0')[0].decode('latin-1')) == face._base(lip['source_name']))
            g = gm.texture_image(sheet_i)
            g = g[4:] if g[4:8] == b'MIG.' and g[:4] != b'MIG.' else g
            img = gim._read_image_block(g, gim._find(g, 4)[0])
            if img['format'] != 5 or img['order'] != 0:
                log('face: %s: the marker sheet is not an unswizzled 8-bit texture' % os.path.basename(gmo_path))
                return None
            px = np.frombuffer(img['raw'], np.uint8).reshape(img['rows'], img['pitch'])
            for k, (u, v) in enumerate(face.MARKERS[:len(SHAPES)]):
                i = int(px[v + 8, u + 8])
                if table[i] not in (0xFF, k):
                    log('face: %s: marker colours %d and %d share palette index %d' % (os.path.basename(gmo_path), table[i], k, i))
                else:
                    table[i] = k
            for k, (u, v) in enumerate(face.BROW_MARKERS):
                brows[int(px[v + 8, u + 8])] = k
        # draws: the eyelid texture's meshes and the copies
        tex_names = [face._base(t.children[0].payload.split(b'\0')[0].decode('latin-1')) for t in gm.texs]
        sec_rows = []
        for pi, part in enumerate(c.parts):
            for mi, msh in enumerate(part.meshes):
                if not msh.draws:
                    continue
                arr = part.arrays[msh.draws[0].array_ref & 0xFFF]
                if any((d.array_ref & 0xFFF) != (msh.draws[0].array_ref & 0xFFF) for d in msh.draws):
                    continue
                mat = msh.material
                tex = [t for t in gm.mat_textures(mat)] if mat is not None and mat < len(gm.mats) else []
                kind, shape, soft = tag_of(msh)
                if kind in (None, 2) and not fixed and any(tex_names[t] == target for t in tex if t < len(tex_names)):
                    kind = 0
                if kind is None:
                    continue
                idx = model_lod.expanded_indices(msh, False)
                st = arr.fmt.stride
                data = b''.join(arr.raw[i * st:(i + 1) * st] for i in idx)
                vt = model_lod.vtype_of(arr.fmt.word)
                key = data[:2 * st][:KEY_BYTES]
                r = {'kind': kind, 'shape': shape, 'soft': soft, 'vt': vt, 'count': len(idx), 'key': key, 'data': data, 'stride': st, 'fixed': fixed}
                sec_rows.append(r)
                if kind in (1, 3):
                    groups.setdefault((vt, len(idx), key), []).append(r)
        if {r['shape'] for r in sec_rows if r['kind'] == 1} <= {0}:   # the default copy alone (a lidless body): nothing to pick
            for r in sec_rows:
                if r['kind'] in (1, 3):
                    groups[(r['vt'], r['count'], r['key'])].remove(r)
            rows += [{**r, 'kind': 2} for r in sec_rows if r['soft']]
            continue
        if fixed:                                    # copy 0 reads the shape (0) before the others draw: it comes first
            first = next((i for i, r in enumerate(sec_rows) if r['kind'] == 1 and r['shape'] == 0), None)
            if first is None or any(r['kind'] in (1, 3) for r in sec_rows[:first]):
                log('face: %s: section %d: no face sheet and the default copy is not drawn first: all shapes would show' % (os.path.basename(gmo_path), sec))
                return None
        rows += sec_rows
    if not rows:
        return None
    for same in filter(None, groups.values()):       # copies that look alike at their start: a place where they differ
        off = probe_offset([r['data'] for r in same]) if len(same) > 1 else 0
        for r in same:
            r['probe'] = (off, r['data'][off:off + PROBE_BYTES]) if len(same) > 1 and off is not None else (0, b'')
        if off is None:
            log('face: %s: %d copies with nothing to tell them apart' % (os.path.basename(gmo_path), len(same)))
    for r in rows:                                   # (after the probes: copy 0 keeps the one that tells it from the others)
        if r['fixed'] and r['kind'] == 1 and r['shape'] == 0:
            r['kind'] = 0
    def table_of(rows):
        out = struct.pack('<I', len(rows))
        for r in rows:
            po, pb = r.get('probe', (0, b''))
            out += struct.pack('<BBHIIIHH', r['kind'], r['shape'], len(r['key']), r['vt'], r['count'], po, len(pb), r['soft'] | 2 * r['fixed'])
            out += r['key'].ljust(KEY_BYTES, b'\0') + pb.ljust(PROBE_BYTES, b'\0')
        return out
    old = [r if r['kind'] < 2 else {**r, 'kind': 1, 'shape': 0xFE} for r in rows if r['kind'] < 2 or r['kind'] == 3 and r['shape']]   # (0xFE: never drawn)
    bx, by = face.BROW_SPOT
    out = MAGIC + struct.pack('<IHH', VERSION, x, y) + bytes(table) + table_of(old) + b'BROW' + struct.pack('<HH', bx, by) + bytes(brows) + table_of(rows)
    n = [sum(r['kind'] == k for r in rows) for k in range(4)]
    log('face: %s: %d eyelid draws, %d mouth and %d brow copy draws, %d with soft edges%s' % (os.path.basename(gmo_path), n[0], n[1], n[3], sum(r['soft'] for r in rows),
                                                            ' (a section without a face sheet: its default mouth only)' if any_fixed else ''))
    return bytes(out)

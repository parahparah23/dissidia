"""Part encoding for GMO export, from plain arrays (no Blender): used by the add-on's exporter and by tools that build
bodies outside Blender (games/dissidia/tools/ntmod).

encode_part_arrays(co, tris, tmat, lv, uv, col, vw, ...) writes a part's meshes and vertex arrays:
  co    (nv, 3) vertex positions, armature (GMO) space
  tris  (nt, 3) loop (corner) indices of each triangle
  tmat  (nt,)   material slot of each triangle
  lv    (nl,)   vertex of each loop
  uv    (nl, 2) per-loop UVs, GMO orientation (v down)
  col   (nl, 4) per-loop colours
  vw    [nv] {bone index: weight}
"""
import struct

import numpy as np

from .chunks import Chunk, MESH, ARRAYS, MATERIAL, BONE
from .gmo import VertexArray, DrawCall, make_ref, world_matrices
from .strips import list_to_strip

MAX_SUBSET = 8          # PSP GE skinning matrix limit per draw
# a draw's vertex count is 16 bits on the GE (PRIM count; the GMO DrawCall's verts_per_prim feeds it) and its indices are
# 16 bits: past 65,535 the count wraps and most of the draw is lost (a 41k-triangle body drew its head as a few scraps)
MAX_DRAW_TRIS = 65535 // 3


class EncodeError(Exception):
    pass


def bind_worlds(ch):
    """World (bind) matrix per bone: from BlendOffsets where available, else rest chain."""
    rest = world_matrices(ch.bones)
    bind = {}
    for b in ch.bones:
        for bi, off in zip(b.blend_bones, b.blend_offsets):
            bind.setdefault(bi, np.linalg.inv(off.T))
    out = []
    for i, b in enumerate(ch.bones):
        if i in bind:
            out.append(bind[i])
        elif b.parent >= 0:
            # keep the rest local transform relative to the (possibly bind-adjusted) parent
            out.append(out[b.parent] @ b.local_matrix())
        else:
            out.append(rest[i])
    return out


def normalised(m):
    """Bind matrix with unit-length axes. An axis with no length (a bone whose rest scale is 0, e.g. a prop hidden
    at rest whose mesh was deleted, so no skin bind fixes it) is rebuilt from the others, or the bone gets the
    identity orientation when all three are zero, so the matrix stays invertible."""
    m = np.array(m, dtype=np.float64)
    bad = []
    for k in range(3):
        n = np.linalg.norm(m[:3, k])
        if n > 1e-9:
            m[:3, k] /= n
        else:
            bad.append(k)
    if len(bad) == 3:
        m[:3, :3] = np.eye(3)
    elif len(bad) == 2:
        g = [k for k in range(3) if k not in bad][0]
        a = m[:3, g]
        t = np.eye(3)[int(np.argmin(np.abs(a)))]
        u = np.cross(a, t); u /= np.linalg.norm(u)
        v = np.cross(a, u)
        cols = {g: a}
        cols[(g + 1) % 3], cols[(g + 2) % 3] = u, v
        for k in range(3):
            m[:3, k] = cols[k]
    elif len(bad) == 1:
        k = bad[0]
        m[:3, k] = np.cross(m[:3, (k + 1) % 3], m[:3, (k + 2) % 3])
        m[:3, k] /= max(np.linalg.norm(m[:3, k]), 1e-12)
    return m


def set_cmd(bone_chunk, ctype, payload):
    for c in bone_chunk.children:
        if c.type == ctype:
            c.payload = payload
            return
    # insert after ParentBone if present
    idx = next((i + 1 for i, c in enumerate(bone_chunk.children) if c.type == 0x8041), 0)
    bone_chunk.children.insert(idx, Chunk(ctype, payload=payload))


def limit_weights(w, limit=4):
    items = sorted(w.items(), key=lambda kv: -kv[1])[:limit]
    s = sum(v for _, v in items) or 1.0
    return {k: v / s for k, v in items}


def batch_triangles(tri_bones, limit=MAX_SUBSET, max_tris=MAX_DRAW_TRIS):
    """Greedy grouping of triangles so each batch references <= limit bones and holds <= max_tris triangles."""
    batches = []
    for ti, bs in enumerate(tri_bones):
        for b in batches:
            u = b['bones'] | bs
            if len(u) <= limit and len(b['tris']) < max_tris:
                b['bones'] = u
                b['tris'].append(ti)
                break
        else:
            batches.append({'bones': set(bs), 'tris': [ti]})
    return batches


# ---------------------------------------------------------------- parts
def encode_part_arrays(name, co, tris, tmat, lv, uv, col, vw, part_chunk, owner_chunk, part_index, bone_names, worlds,
                       pos_off, pos_scl, uv_off, uv_scl, mat_index_of_slot, slot_names=None):
    """slot_names: {slot: tag} -> that slot's meshes are named ...-<tag> (the NT mouth copies: ntmod/mouth.py finds them by name)"""
    bone_index = {n: i for i, n in enumerate(bone_names)}
    vw = [limit_weights(w) if w else w for w in vw]
    # owner fallback for unweighted vertices
    owner_name = owner_chunk.name
    for i, w in enumerate(vw):
        if not w:
            vw[i] = {bone_index[owner_name]: 1.0} if owner_name in bone_index else {}

    # a triangle's three vertices may need more than a batch's 8 bones (4 each: swinging cloth between two chains):
    # its least weight bone goes from those vertices until MAX_SUBSET are left
    for t in tris:
        while True:
            tot = {}
            for l in t:
                for b, x in vw[lv[l]].items():
                    tot[b] = tot.get(b, 0.0) + x
            free = {b for l in t if len(vw[lv[l]]) > 1 for b in vw[lv[l]]}
            if len(tot) <= MAX_SUBSET or not free:
                break
            weak = min(free, key=tot.get)
            for l in t:
                w = vw[lv[l]]
                if weak in w and len(w) > 1:
                    del w[weak]
                    s_ = sum(w.values())
                    for b in w:
                        w[b] /= s_
    palette = sorted({b for w in vw for b in w})
    if not palette:
        raise EncodeError(f'{name}: no vertex weights')
    pal_pos = {b: i for i, b in enumerate(palette)}

    meshes, arrays = [], []
    # one group of draws per slot, in slot order (a part's draws run in order: slots sharing a material, e.g. the back
    # copies of double-sided cards before the rest, are drawn in that order); slots on their own materials: by material
    groups = [(mat_index_of_slot[s], [s]) for s in sorted(set(tmat.tolist()))]
    if len({gm for gm, _ in groups}) == len(groups):
        groups.sort(key=lambda g: g[0])
    for gm, slots in groups:
        tag = ''.join('-' + slot_names[s] for s in slots if slot_names and s in slot_names)
        sel = np.nonzero(np.isin(tmat, slots))[0]
        tri_bones = [set().union(*(vw[lv[l]].keys() for l in tris[t])) for t in sel]
        for batch in batch_triangles(tri_bones):
            subset = sorted(batch['bones'])
            sub_pos = {b: i for i, b in enumerate(subset)}
            vmap, P, T, C, W, idx = {}, [], [], [], [], []
            for k in batch['tris']:
                for l in tris[sel[k]]:
                    v = lv[l]
                    key = (v, round(uv[l, 0], 5), round(uv[l, 1], 5), tuple(np.round(col[l], 3)))
                    if key not in vmap:
                        vmap[key] = len(P)
                        P.append(co[v]); T.append(uv[l]); C.append(col[l])
                        w = np.zeros(len(subset))
                        for b, wt in vw[v].items():
                            w[sub_pos[b]] = wt
                        W.append(w)
                    idx.append(vmap[key])
            P = (np.array(P) - pos_off) / pos_scl
            T = (np.array(T) - uv_off) / uv_scl
            if np.abs(P).max() > 1.02 or T.min() < -0.02 or T.max() > 2.02:
                raise EncodeError(f'{name}: geometry/UVs outside encodable range')
            P = np.clip(P, -1.0, 32767 / 32768); T = np.clip(T, 0.0, 65535 / 32768)
            ai = len(arrays)
            # The game's model builder only copes with 1, 4 or 8 weights per vertex (what retail and every earlier build had): a
            # batch with 3 bones (the hair cards' back copies) made the whole fighter fail to build on the RP6, 25 Nov. Pad the
            # weights to the next of those with zeros (the subset keeps its real size).
            nw = len(subset) if len(subset) == 1 else (4 if len(subset) <= 4 else 8)
            W = np.array(W)
            if nw > W.shape[1]:
                W = np.concatenate([W, np.zeros((len(W), nw - W.shape[1]))], axis=1)
            arr = VertexArray.encode(f'arrays-{ai}-0000', P, T, np.array(C), W, nw)
            arrays.append(arr)
            mc = Chunk(MESH)
            mc.name = f'16mesh-{part_index}-{len(meshes):04d}{tag}'
            mc.children.append(Chunk(0x8061, payload=struct.pack('<I', make_ref(MATERIAL, gm, scope=2))))
            mc.children.append(Chunk(0x8062, payload=struct.pack(f'<I{len(subset)}I', len(subset), *[pal_pos[b] for b in subset])))
            strip = list_to_strip(idx)          # the runtime decodes every index: a strip is ~1 per triangle, a list 3
            dc = DrawCall(make_ref(ARRAYS, ai), 4, len(strip), 1, strip) if strip else DrawCall(make_ref(ARRAYS, ai), 3, len(idx), 1, idx)
            mc.children.append(Chunk(0x8066, payload=dc.to_payload()))
            meshes.append(mc)

    part_chunk.children = meshes + [a.to_chunk() for a in arrays]
    # owner bone palette + inverse bind matrices
    set_cmd(owner_chunk, 0x8044, struct.pack(f'<I{len(palette)}I', len(palette), *[make_ref(BONE, b) for b in palette]))
    offs = b''.join(np.linalg.inv(worlds[b]).T.astype('<f4').tobytes() for b in palette)
    set_cmd(owner_chunk, 0x8045, struct.pack('<I', len(palette)) + offs)
    return len(meshes), sum(a.count for a in arrays)

#!/usr/bin/env python3
"""Far-distance stand-in for a replaced fighter model (runtime: runtime/src/psp_model_lod.cpp).

    model_lod.py HD.gmo RETAIL.gmo OUT.lod

A high-detail replacement model (an NT port: ~125k strip vertices) costs a phone as much to draw, shadow and reflect when the
fighter is a few dozen pixels tall as when it fills the screen. The .lod file next to the replacement GMO lets the runtime draw
the retail model in its place while the fighter is small on screen. It holds:

  * how to recognise the replacement's draws: per (part, mesh) of the HD GMO, the vertex format, the vertex count the game draws
    (the game expands each mesh's indexed draws into one non-indexed draw) and the first two vertices as the GE reads them, plus
    the bones of its matrix palette;
  * per bone of the retail skeleton, how to get its skinning matrix from one the HD draws carry. The game uploads
    M = A * O * W (row vectors: A = the model's position scale+offset, O = the bone's blend offset = inverse rest pose, W = the
    animated world matrix), so a bone both palettes use is  M_ret = A_ret O_ret O_hd^-1 A_hd^-1 * M_hd, and a bone only the
    retail model weights (toes, skirt flaps) follows the nearest ancestor the HD model has, at its rest offset;
  * the retail meshes as the GE draws them (triangle lists, the GMO vertex bytes as they are), palettes and textures
    (CLUT8 + 8888 palette, or 8888).

Both models must share the skeleton (same bone names in the same order), which every port onto a 012 rig does.
"""
import os
import struct
import sys

import numpy as np

_HERE = os.path.dirname(os.path.abspath(__file__))
for _p in (_HERE, os.path.normpath(os.path.join(_HERE, '..', '..', '..', '..', 'blender', 'io_scene_dissidia'))):
    if os.path.isdir(os.path.join(_p, 'dfx')) and _p not in sys.path:
        sys.path.insert(0, _p)

from dfx.gmo import Character  # noqa: E402
from dfx import gim as G  # noqa: E402

MAGIC = b'DLOD'
VERSION = 1
KEY_BYTES = 64


def affine(c):
    """row-vector 4x4 for pos = n * scale + offset"""
    a = np.eye(4)
    a[0, 0], a[1, 1], a[2, 2] = c.pos_scale
    a[3, :3] = c.pos_offset
    return a


def offsets(c):
    d = {}
    for bo in c.bones:
        for bi, o in zip(bo.blend_bones, bo.blend_offsets):
            d.setdefault(bi, np.asarray(o, np.float64))
    return d


def part_owner(c, pi):
    return next((i for i, b in enumerate(c.bones) if b.draw_part == pi), -1)


def mesh_palette(c, pi, mesh, nweights):
    ow = part_owner(c, pi)
    if ow < 0:
        return []
    bb = c.bones[ow].blend_bones
    if mesh.blend_subset:
        return [bb[s] for s in mesh.blend_subset]
    return list(bb[:max(nweights, 1)])


def expanded_indices(mesh, as_triangles):
    """the vertex order the game draws: strips kept as one strip per draw call (HD keys), or triangle lists (retail output)"""
    out = []
    for dc in mesh.draws:
        if as_triangles:
            for a, b, cc in dc.triangles():
                out += [a, b, cc]
        else:
            out += list(dc.indices)
    return out


def vtype_of(fmt_word):
    return fmt_word & 0xFFFFFF & ~0x1800   # the game drops the index format (it expands the indices)


def texture_blob(gim):
    if gim[4:8] == b'MIG.' and gim[:4] != b'MIG.':
        gim = gim[4:]
    img = G._read_image_block(gim, G._find(gim, 4)[0])
    raw = img['raw']
    if img['order'] == 1:
        raw = G._unswizzle(raw, img['pitch'], img['rows'])
    w, h, fmt = img['width'], img['height'], img['format']
    px = np.frombuffer(raw, np.uint8).reshape(img['rows'], img['pitch'])[:h]
    if fmt in (4, 5):
        pal = G._read_image_block(gim, G._find(gim, 5)[0])
        praw = np.frombuffer(pal['raw'], np.uint8)
        cols = G._decode_direct(praw[:pal['width'] * G._BPP[pal['format']] // 8], pal['format'])
        if fmt == 5:
            idx = px[:, :w]
        else:
            idx = np.stack([px & 15, px >> 4], 2).reshape(h, -1)[:, :w]
        clut = np.zeros((256, 4), np.uint8)
        clut[:min(256, len(cols))] = cols[:256]
        return 5, w, h, idx.astype(np.uint8).tobytes(), clut.tobytes()
    return 3, w, h, G.decode(gim).astype(np.uint8).tobytes(), None


def build(hd_path, ret_path):
    hd, rt = Character.load(hd_path), Character.load(ret_path)
    if [b.name for b in hd.bones][:len(rt.bones)] != [b.name for b in rt.bones]:          # (more behind them: NT's finger joints and items)
        raise SystemExit('model_lod: the two models do not share a skeleton')
    blob = bytearray()

    def put(b):
        while len(blob) % 16:
            blob.append(0)
        o = len(blob)
        blob.extend(b)
        return o

    # the HD draws
    hd_rows, have = [], set()
    for pi, part in enumerate(hd.parts):
        for mi, m in enumerate(part.meshes):
            if not m.draws:
                continue
            arr = part.arrays[m.draws[0].array_ref & 0xFFF]
            if not arr.fmt.weight or any((d.array_ref & 0xFFF) != (m.draws[0].array_ref & 0xFFF) for d in m.draws):
                continue
            pal = mesh_palette(hd, pi, m, arr.fmt.nweights)
            if not pal or len(pal) > 8:
                continue
            idx = expanded_indices(m, False)
            st = arr.fmt.stride
            key = b''.join(arr.raw[i * st:(i + 1) * st] for i in idx[:2])
            hd_rows.append((pi, mi, vtype_of(arr.fmt.word), len(idx), st, key[:KEY_BYTES].ljust(KEY_BYTES, b'\0'), pal))
            have.update(pal)

    # per bone: source HD bone + X (M_ret = X * M_hd)
    A_hd, A_rt = affine(hd), affine(rt)
    O_hd, O_rt = offsets(hd), offsets(rt)
    A_hd_inv = np.linalg.inv(A_hd)
    bone_rows = []
    for b in range(len(rt.bones)):
        chain, a, own = [], b, None
        while a >= 0 and a not in have:
            own = next((i for i in range(len(rt.bones), len(hd.bones)) if i in have and hd.bones[i].parent == a), None)
            if own is not None:
                break                         # its skin went to bones of the HD model's own that rest on it (the finger joints)
            chain.append(a)
            a = rt.bones[a].parent
        src = a if own is None else own
        if src < 0 or src not in O_hd or b not in O_rt:
            bone_rows.append((-1, np.eye(4)))
            continue
        L = np.eye(4)
        for c in chain:                       # W_b = L_b L_parent ... W_a (row vectors)
            L = L @ rt.bones[c].local_matrix().T
        if own is not None:
            L = L @ np.linalg.inv(hd.bones[own].local_matrix().T)
        X = A_rt @ O_rt[b] @ L @ np.linalg.inv(O_hd[src]) @ A_hd_inv
        bone_rows.append((src, X))

    # retail draws + textures
    tex_rows, tex_of = [], {}
    draw_rows = []
    hd_parts = {r[0] for r in hd_rows}
    for pi, part in enumerate(rt.parts):
        if pi not in hd_parts:
            continue
        for m in part.meshes:
            if not m.draws:
                continue
            arr = part.arrays[m.draws[0].array_ref & 0xFFF]
            if not arr.fmt.weight:
                continue
            pal = mesh_palette(rt, pi, m, arr.fmt.nweights)
            if not pal or len(pal) > 8 or any(bone_rows[x][0] < 0 for x in pal):
                continue
            st = arr.fmt.stride
            data = bytearray()
            for dc in m.draws:
                a2 = part.arrays[dc.array_ref & 0xFFF]
                if a2.fmt.word != arr.fmt.word:
                    continue
                for t in dc.triangles():
                    for i in t:
                        data += a2.raw[i * st:(i + 1) * st]
            if not data:
                continue
            ti = 0xFFFF
            mat = rt.materials[m.material] if 0 <= m.material < len(rt.materials) else None
            if mat and mat.textures:
                t = mat.textures[0]
                if t not in tex_of and not G._find(rt.textures[t].gim[4:] if rt.textures[t].gim[4:8] == b'MIG.' and rt.textures[t].gim[:4] != b'MIG.' else rt.textures[t].gim, 4):
                    tex_of[t] = 0xFFFF                     # a texture with no picture of its own (shared): the stand-in draws untextured
                if t not in tex_of:
                    fmt, w, h, px, clut = texture_blob(rt.textures[t].gim)
                    tex_of[t] = len(tex_rows)
                    tex_rows.append((fmt, w, h, put(px), put(clut) if clut else 0xFFFFFFFF, len(px)))
                ti = tex_of[t]
            draw_rows.append((pi, ti, vtype_of(arr.fmt.word), len(data) // st, pal, put(bytes(data)), len(data)))

    out = bytearray(MAGIC + struct.pack('<6I', 0, VERSION, len(hd_rows), len(bone_rows), len(draw_rows), len(tex_rows)))   # [4] = tables size
    for pi, mi, vt, n, st, key, pal in hd_rows:
        out += struct.pack('<HHIII', pi, mi, vt, n, st) + key + struct.pack('<B8B3x', len(pal), *(pal + [0] * (8 - len(pal))))
    for src, X in bone_rows:
        out += struct.pack('<i12f', src, *X[:, :3].reshape(-1).tolist())
    for pi, ti, vt, n, pal, off, ln in draw_rows:
        out += struct.pack('<HHIIB8B3xII', pi, ti, vt, n, len(pal), *(pal + [0] * (8 - len(pal))), off, ln)
    for fmt, w, h, po, co, ln in tex_rows:
        out += struct.pack('<6I', fmt, w, h, po, co, ln)
    while len(out) % 16:
        out.append(0)
    hdr_len = len(out)
    struct.pack_into('<I', out, 4, hdr_len)   # blob offsets are relative to the blob start, which follows the tables
    return bytes(out) + bytes(blob), dict(
        hd_draws=len(hd_rows), bones=len(bone_rows), derived=sum(1 for s, _ in bone_rows if s >= 0) - len(have & set(range(len(rt.bones)))),
        draws=len(draw_rows), textures=len(tex_rows), verts=sum(r[3] for r in draw_rows), bytes=hdr_len + len(blob))


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__.split('\n\n')[1])
    data, info = build(sys.argv[1], sys.argv[2])
    with open(sys.argv[3], 'wb') as f:
        f.write(data)
    print('model_lod: %s  %s' % (sys.argv[3], ' '.join('%s=%s' % kv for kv in info.items())))


if __name__ == '__main__':
    main()

"""Finger joints for the NT scenes. 012 has one bone for a hand's four fingers and one for the thumb, so a hand could neither close round a weapon
nor point. The models get three bones per finger under those two, which the scenes' motions move (scenes.Retarget.joints) and curl.py in 012's own. 012's own models get the bones without skin: a motion's bytes are the same
for both, which online play needs. The recipe's `scene_strand` (Zidane's tail, NT's has 13 bones and 012's 3) gets them the same way."""
import copy
import re
import struct

import numpy as np

HEM = 0.1                                                        # m
SOFT = 0.3                                                       # a joint's bend is spread over this part of the shorter segment, each way


def fits(gmo):
    """012 has room for 100 bones in a fighter's list of the waist and all under it (actor +0xA00 to +0xB97); the field behind it is another one's"""
    from .body import Character
    bones, under = Character.load(gmo).bones, set()
    for i, b in enumerate(bones):
        if b.name == 'waist' or b.parent in under:
            under.add(i)
    if len(under) > 100:
        raise ValueError('%d bones from the waist up: more than 100' % len(under))
    return gmo


def ours(name):
    return re.fullmatch(r'([lr]_fing(3b|1a)|[lr]_tibia|tail\d)_\d\d', name) is not None


PANEL = {'l_tibia': 'lb_cloth1', 'r_tibia': 'rb_cloth1'}


def hems(bind, names):
    """a bone on each shin for the dress around it, to add(): the cloth (all of the shin's skin farther than HEM from its axis) lies on the floor with
    the side panel in a scene where she kneels (scenes.Retarget._dress: it rests where the panel's bone does); in a fight it goes with the shin as before"""
    at = lambda n: bind[names[n]][:3, 3]
    return {shin: [([shin + '_00'], np.array([at(panel), at(shin), at(shin[:2] + 'foot')]))] for shin, panel in PANEL.items()}


def share(P, chains):
    """points (n, 3) -> (n, chains, 3) weights on the segments of the nearest finger; chains: [(4, 3) joints and tip]"""
    P, out = np.asarray(P, float), np.zeros((len(P), len(chains), 3))
    far = []
    for C in chains:
        a, d = C[:-1], np.diff(C, axis=0)
        t = np.clip(np.einsum('nsi,si->ns', P[:, None] - a, d) / (d ** 2).sum(1), 0, 1)
        far.append(np.linalg.norm(a + t[..., None] * d - P[:, None], axis=2).min(1))
    near = np.argmin(far, 0)
    for c, C in enumerate(chains):
        on = near == c
        d = np.diff(C, axis=0)
        size = np.linalg.norm(d, axis=1)
        d = d / size[:, None]
        past = []
        for j in (1, 2):
            way = d[j - 1] + d[j]
            u = np.clip(((P[on] - C[j]) @ (way / np.linalg.norm(way))) / (2 * SOFT * min(size[j - 1], size[j])) + 0.5, 0, 1)
            past.append(u * u * (3 - 2 * u))
        out[on, c] = np.stack([1 - past[0], past[0] * (1 - past[1]), past[0] * past[1]], 1)
    return out


def add(body, joints, skin):
    """a GMO with the joints {012 finger bone: [per finger ([3 names], (4, 3) joints and tip in the model's space)]}, in every section; skin: the vertices
    on 012's finger bones go to them"""
    import charmod_gmo as Gm
    from dfx.chunks import BONE
    from .body import Character
    if not joints or any(ours(b.name) for b in Character.load(body).bones):
        return body
    for sec in range(Gm.mesh_sections(body)):
        ch = Character.load(Gm.swap_section(body, sec))
        _bones(ch, ch.mesh_model, joints)
        if skin:
            _skin(ch, joints)
        body = Gm.swap_section(ch.gmo.to_bytes(), sec)
    ch = Character.load(body)
    if ch.anim_model is not ch.mesh_model and not any(ours(c.name) for c in ch.anim_model.find(BONE)):   # the motions' model lists the bones too
        _bones(ch, ch.anim_model, joints)
        body = ch.gmo.to_bytes()
    return body


def _bones(ch, model, joints):
    from scipy.spatial.transform import Rotation
    from dfx.chunks import BONE, Chunk
    from dfx.gmo import make_ref
    from . import motion
    bind = np.linalg.inv(motion.bind_rest(ch))
    names, old = [b.name for b in ch.bones], model.find(BONE)
    new = []
    for g, fingers in joints.items():
        base = names.index(g)
        for own, C in fingers:
            local = (np.linalg.inv(bind[base]) @ np.c_[C[:len(own)], np.ones(len(own))].T).T[:, :3]
            for s, name in enumerate(own):
                bone = copy.deepcopy(old[base])
                bone.name = name
                parent = base if s == 0 else len(old) + len(new) - 1
                bone.children = [Chunk(0x8041, payload=struct.pack('<I', make_ref(BONE, parent))),
                                 Chunk(0x8048, payload=struct.pack('<3f', *(local[s] - (local[s - 1] if s else 0))))]
                if g in PANEL:
                    q = Rotation.from_matrix(bind[base][:3, :3].T @ bind[names.index(PANEL[g])][:3, :3]).as_quat()
                    bone.children.append(Chunk(0x804B, payload=struct.pack('<4f', *q)))
                new.append(bone)
    at = max(i for i, x in enumerate(model.children) if x.type == BONE) + 1
    model.children[at:at] = new


def _skin(ch, joints):
    """ch: read before its bones were added"""
    from dfx.chunks import ARRAYS, BONE, MESH, PART
    from dfx.encode import MAX_SUBSET, batch_triangles, set_cmd
    from dfx.gmo import DrawCall, VertexArray, VertexFormat, make_ref, ref_index
    from dfx.strips import list_to_strip
    from . import motion
    names, parts, bones = [b.name for b in ch.bones], ch.mesh_model.find(PART), ch.mesh_model.find(BONE)
    number = {b.name: i for i, b in enumerate(bones)}
    groups = {names.index(g): (g, f) for g, f in joints.items()}
    for pi, part in enumerate(ch.parts):
        owner = ch.part_owner(pi)
        if owner < 0 or not set(groups) & set(ch.bones[owner].blend_bones):
            continue
        palette = list(ch.bones[owner].blend_bones)
        inverse = [np.asarray(o, float) for o in ch.bones[owner].blend_offsets]
        slot = {b: i for i, b in enumerate(palette)}
        for g in [g for g in groups if g in slot]:                # inverse rest places, row vectors: theirs is 012's bone's, moved
            base = np.linalg.inv(inverse[slot[g]])
            for own, C in groups[g][1]:
                for name, at in zip(own, C):
                    W = base.copy()
                    if names[g] in PANEL:
                        W[:3, :3] = np.linalg.inv(motion.bind_rest(ch))[names.index(PANEL[names[g]])][:3, :3].T
                    W[3, :3] = at
                    slot[number[name]] = len(palette)
                    palette.append(number[name])
                    inverse.append(np.linalg.inv(W))
        chunk = parts[pi]
        meshes, arrays = chunk.find(MESH), chunk.find(ARRAYS)
        for mi, mesh in enumerate(part.meshes):
            draws = list(ch.mesh_geometry(pi, mi))
            if not any(set(groups) & set(d['bone_ids']) for d in draws):
                continue
            if len(draws) != 1:
                raise ValueError('a finger mesh with %d draws' % len(draws))
            d = draws[0]
            W = [{b: x for b, x in zip(d['bone_ids'], row) if x > 0} for row in d['weights']]
            for g, (_, fingers) in groups.items():
                on = [i for i, w in enumerate(W) if g in w]
                if names[g] in PANEL and on:
                    P, (a, b) = np.asarray(d['positions'], float)[on], fingers[0][1][1:]
                    t = np.clip((P - a) @ (b - a) / ((b - a) ** 2).sum(), 0, 1)[:, None]
                    on = [i for i, x in zip(on, np.linalg.norm(a + t * (b - a) - P, axis=1)) if x > HEM]
                if not on:
                    continue
                hem = names[g] in PANEL
                for i, s in zip(on, np.ones((len(on), 1, 1)) if hem else share(d['positions'][on], [C for _, C in fingers])):
                    x = W[i].pop(g)
                    for (own, _), row in zip(fingers, s):
                        for name, v in zip(own, row):
                            if v * x > 1 / 256:
                                W[i][number[name]] = v * x
            tris = [t for t in np.asarray(d['tris']).reshape(-1, 3).tolist()]
            for t in tris:                                        # (as encode_part_arrays: at most 8 bones in a triangle)
                while len(tot := _sum(W[v] for v in t)) > MAX_SUBSET:
                    weak = min((b for v in t if len(W[v]) > 1 for b in W[v]), key=tot.get)
                    for v in t:
                        if len(W[v]) > 1:
                            W[v].pop(weak, None)
            array, old = d['array'], arrays[ref_index(d['draw'].array_ref)]
            off, _ = array.fmt.layout()
            rest = np.frombuffer(array.raw, np.uint8).reshape(array.count, array.fmt.stride)[:, off['t']:]     # everything behind the weights as it is
            made = []
            for batch in batch_triangles([set().union(*(W[v] for v in t)) for t in tris]):
                subset = sorted(batch['bones'])
                order = {v: i for i, v in enumerate(dict.fromkeys(v for k in batch['tris'] for v in tris[k]))}
                index = [order[v] for k in batch['tris'] for v in tris[k]]
                nw = 1 if len(subset) == 1 else 4 if len(subset) <= 4 else 8
                w = np.array([[W[v].get(b, 0.0) for b in subset] + [0.0] * (nw - len(subset)) for v in order])
                w = np.round(w / w.sum(1, keepdims=True) * 128).astype(int)
                w[np.arange(len(w)), w.argmax(1)] += 128 - w.sum(1)
                f = array.fmt
                fmt = VertexFormat.build(nw, f.tc, f.color, f.normal, f.pos)
                place, stride = fmt.layout()
                raw = np.zeros((len(order), stride), np.uint8)
                raw[:, :nw] = w
                tail = rest[list(order)]
                raw[:, place['t']:place['t'] + tail.shape[1]] = tail[:, :stride - place['t']]
                ai = len(chunk.find(ARRAYS)) if made else ref_index(d['draw'].array_ref)        # (the first takes the old one's place: the others keep their numbers)
                arr = VertexArray('arrays-%d-0000' % ai, fmt, len(order), raw.tobytes(), array.flags).to_chunk()
                if made:
                    chunk.children.append(arr)
                else:
                    chunk.children[chunk.children.index(old)] = arr
                one = copy.deepcopy(meshes[mi])
                strip = list_to_strip(index)
                call = DrawCall(make_ref(ARRAYS, ai), 4, len(strip), 1, strip) if strip else DrawCall(make_ref(ARRAYS, ai), 3, len(index), 1, index)
                for c in one.children:
                    if c.type == 0x8062:
                        c.payload = struct.pack('<I%dI' % len(subset), len(subset), *[slot[b] for b in subset])
                    elif c.type == 0x8066:
                        c.payload = call.to_payload()
                made.append(one)
            at = chunk.children.index(meshes[mi])
            chunk.children[at:at + 1] = made
        set_cmd(bones[owner], 0x8044, struct.pack('<I%dI' % len(palette), len(palette), *[make_ref(BONE, b) for b in palette]))
        set_cmd(bones[owner], 0x8045, struct.pack('<I', len(palette)) + b''.join(o.astype('<f4').tobytes() for o in inverse))


def _sum(weights):
    out = {}
    for w in weights:
        for b, x in w.items():
            out[b] = out.get(b, 0.0) + x
    return out

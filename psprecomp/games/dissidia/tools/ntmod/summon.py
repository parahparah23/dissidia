"""The recipe's `summon`: a creature NT shows next to the fighter in a scene (Yuna strokes Valefor in her intro). It becomes a part of the fighter's model
on bones of its own, whose size at rest is 0: only the scene's motion shows it. 012 has room for 128 bones, NT's creature has 93: they are
merged to `bones`, those that move most alike first."""
import copy
import struct

import numpy as np

from . import g1m
from .scenes import ITEM, nt_worlds, pack


class Summon:
    soft = False

    def __init__(self, nt, recipe, code):
        from .build import _weapon_pics
        self.spec = recipe['summon']
        self.light = bool(self.spec.get('light'))            # small enough to go with 012's own models too
        self.model, self.pics, _, self.col = _weapon_pics(nt, self.spec['path'], recipe)
        for p in self.pics:
            p[..., 3] = np.where(p[..., 3] >= 128, 255, 0)
        self.sk = self.model.skeleton
        self.inv = np.linalg.inv(np.stack([b.matrix() for b in self.sk.bones]))
        ids = {int(b.name[5:]) for b in self.sk.bones}
        self.moves = {}
        for e in self.spec['events']:
            clips = [c for c in pack(nt.read('rtm/p_%s_%s/Event_p_%s_%s_Motion.motpack' % (code, e, code, e))) if 0.6 * len(ids) < len(c.bones) and set(c.bones) <= ids]
            self.moves[e] = np.concatenate([nt_worlds(self.sk, c, c.frames) for c in clips]) @ self.inv
        self.subs = [s for s in self.model.submeshes if s.lod == 0 and len(s.triangles)]
        self.kept, self.to, self.error = self._merge(self.spec['bones'])
        self.names = [ITEM] + ['%s_%02d' % (ITEM, i) for i in range(1, len(self.kept))]

    def _merge(self, room):
        """-> (the bones kept, {bone: its place in them}, how far a point moves by it at most, cm)"""
        P = np.concatenate([np.c_[s.positions, np.ones(len(s.positions))] for s in self.subs])
        B, W = (np.concatenate([np.pad(getattr(s, a), ((0, 0), (0, 8 - getattr(s, a).shape[1]))) for s in self.subs]) for a in ('joints', 'weights'))
        T = np.concatenate([m[::6] for m in self.moves.values()])
        pick = np.random.default_rng(0).permutation(len(P))[:6000]
        used = sorted({int(b) for b, w in zip(B[W > 0], W[W > 0])})
        cost, worst = np.zeros((len(used), len(used))), np.zeros((len(used), len(used)))
        for i, b in enumerate(used):
            w = np.where(B[pick] == b, W[pick], 0).sum(1)
            on = pick[w > 0.01]
            if not len(on):
                continue
            X = np.einsum('fbij,nj->fbni', T[:, used][:, :, :3], P[on])
            d = np.linalg.norm(X - X[:, i:i + 1], axis=-1) * w[w > 0.01]
            cost[i], worst[i] = (d ** 2).sum((0, 2)), d.max((0, 2))
        groups = {i: [i] for i in range(len(used))}
        while len(groups) > room:
            a, b = min(((a, b) for a in groups for b in groups if a != b), key=lambda q: sum(cost[m, q[1]] for m in groups[q[0]]))
            groups[b] += groups.pop(a)
        order = sorted(groups)
        return [used[g] for g in order], {used[m]: i for i, g in enumerate(order) for m in groups[g]}, max(worst[m, g] for g in groups for m in groups[g])

    def note(self):
        return '%s, %d of its %d bones kept (within %.1f cm)' % (self.spec['path'], len(self.kept), len(self.sk.bones), self.error)

    def track(self, script, events, k, sk=None):
        """events: [(event, its frames)] -> {bone name: its way through the scene (n, 4, 4)}, of size 0 in the events that aren't the recipe's; None where it isn't in it"""
        if script != self.spec['script']:
            return None
        if not any(e in self.moves for e, _ in events):
            raise ValueError('the scene is not the one with the summon: %s' % (events,))
        M = np.concatenate([self.moves[e] if e in self.moves else np.tile(np.diag([0., 0, 0, 1]), (n, len(self.sk.bones), 1, 1)) for e, n in events])[:, self.kept]
        M[..., :3, 3] *= k
        return {n: M[:, i] for i, n in enumerate(self.names)}

    def add(self, body, k, draw):
        """the bones in both lists of a model, in each of its forms, and with `draw` the part"""
        import charmod_gmo as Gm
        for sec in range(Gm.mesh_sections(body)):
            body = Gm.swap_section(self._add(Gm.swap_section(body, sec), k, draw), sec)
        return body

    def _add(self, body, k, draw):
        from dfx.chunks import BONE, PART, Chunk
        from dfx.gmo import make_ref
        from .body import Character, write_parts
        from .mesh import Mesh
        ch = Character.load(body)
        if any(b.name == ITEM for b in ch.bones):
            return body
        n, p = len(ch.bones), len(ch.parts)
        if n + len(self.names) > 128:
            raise ValueError('%d bones: more than 128' % (n + len(self.names)))
        like = next(i for i, b in enumerate(ch.bones) if b.name == 'wep0')
        zero = struct.pack('<3f', 0, 0, 0)

        def bones(model, part):
            new = []
            for i, name in enumerate(self.names):
                bone = copy.deepcopy(ch.mesh_model.find(BONE)[like])
                bone.name = name
                bone.children = [Chunk(0x8048, payload=zero), Chunk(0x804D, payload=zero)]
                if part and i == 0:
                    bone.children.append(Chunk(0x804E, payload=struct.pack('<I', make_ref(PART, p))))
                new.append(bone)
            at = max(i for i, x in enumerate(model.children) if x.type == BONE) + 1
            model.children[at:at] = new
        if ch.anim_model is not ch.mesh_model and all(b.name != ITEM for b in ch.anim_model.find(BONE)):
            bones(ch.anim_model, False)
        bones(ch.mesh_model, draw)
        if not draw:
            return ch.gmo.to_bytes()
        part = copy.deepcopy(ch.mesh_model.find(PART)[ch.bones[like].draw_part])
        part.name = ITEM
        kids = ch.mesh_model.children
        kids.insert(max(i for i, x in enumerate(kids) if x.type == PART) + 1, part)
        # positions are 16-bit in the model's own range, 1 to 2 m: it goes in smaller, its bones' rest places take that back
        P = np.concatenate([s.positions for s in self.subs])
        mid, half = (P.max(0) + P.min(0)) / 2, (P.max(0) - P.min(0)) / 2
        s = 0.98 * (ch.pos_scale / half).min()
        shift = ch.pos_offset - s * mid
        parts = []
        for sub in self.subs:
            uv = sub.uvs[sub.triangles].astype(np.float64).copy()
            uv[..., 1] = 1.0 - uv[..., 1]
            weights = []
            for js, ws in zip(sub.joints, sub.weights):
                w = {}
                for j, x in zip(js, ws):
                    if x > 0:
                        b = self.names[self.to[int(j)]]
                        w[b] = w.get(b, 0.0) + float(x)
                weights.append(w)
            parts.append(Mesh(sub.positions * s + shift, sub.triangles, uv, np.full(len(sub.triangles), self.col[id(sub)]), weights, None, list(self.pics), [True] * len(self.pics)))
        co = np.concatenate([m.co for m in parts])
        at = np.cumsum([0] + [len(m.co) for m in parts])
        one = Mesh(co, np.concatenate([m.tri + a for m, a in zip(parts, at)]), np.concatenate([m.uv for m in parts]), np.concatenate([m.mat for m in parts]),
                   sum((m.weights for m in parts), []), None, list(self.pics), [True] * len(self.pics))
        if self.soft:
            one.slot_names = {i: 'soft' for i in range(len(self.pics))}     # see-through edges (mouth.write_face)
        ch = Character.load(write_parts(ch.gmo.to_bytes(), {p: one}, ITEM))
        off = np.diag([k / s] * 3 + [1.0])
        off[3, :3] = -shift * k / s
        for c in ch.mesh_model.find(BONE)[n].children:
            if c.type == 0x8045:
                count, = struct.unpack_from('<I', c.payload)
                c.payload = struct.pack('<I', count) + off.astype('<f4').tobytes() * count
        return ch.gmo.to_bytes()

    def pictures(self, body, folder):
        """its pictures at full size, as replacements of those in the finished model"""
        import os
        import charmod_gmo as Gm
        import texpack_id as TP
        from .build import pngs_done, save_png
        m = Gm.Model(body)
        i = next(i for i, p in enumerate(m.parts) if p.name == ITEM)
        os.makedirs(folder, exist_ok=True)
        for mt in m.part_materials(i):
            for t in m.mat_textures(mt):
                raw = m.texture_image(t)
                small = _decode(raw)
                best = min(self.pics, key=lambda p: _far(p, small))
                save_png(best, os.path.join(folder, '%016x.png' % TP.gim_id(raw[4:])[0]))
        pngs_done()


def _decode(raw):
    import charmod_gim as gim
    return gim.decode(raw[4:])


def _far(p, small):
    from PIL import Image
    h, w = small.shape[:2]
    if abs(p.shape[1] / p.shape[0] - w / h) > 0.01:
        return 1e9
    return np.abs(np.array(Image.fromarray(p).resize((w, h), Image.BILINEAR))[..., :3].astype(float) - small[..., :3]).mean()

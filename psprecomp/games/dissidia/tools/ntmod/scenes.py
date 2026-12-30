"""NT's intro, victory and defeat scenes (body and camera) as 012 motions, read from the player's own NT install.

NT: rtm/p_<code>_<event>/Event_..._Motion.motpack = u32 count, (u32 offset, u32 size) per clip, G2A clips (ntmod.g2a), 30 fps:
one-bone clips are the camera, one per shot in order (pos = the point it looks at, rot = the eye, in cm; scale = roll and vertical
field of view, radians); then the body clips, one per shot for each line of speech. Events: 10000 / 10100 the intro's first part (75
frames), 20000 .. 30100 its closing one (110), 40000 victory, 50000 defeat. Bones 21 / 22 carry the weapons.
012: scripts 1100 / 1200 / 1210 pick the body motions (objx section 7); bone camera_include of obj/d_<code>.gmo is the camera (eye =
its place, looks along -Z, Z scale = vertical field of view in degrees; docs/battle-engine/intro-camera.md, finish.md).

The NT body motions go after 012's own in every costume's GMO, named NT_<012 motion>, so a runtime that does not know them plays 012's.
p_<code>.scenes next to the models is the camera rig with NT's victory and defeat shots; the runtime swaps both in (runtime/nt_scenes.cpp).
p_<code>.shots is the intro's camera, which the runtime only draws over 012's own (runtime/camera.cpp): fighters are steered by the game's
camera, so replays and online fights need 012's.
"""
import re
import struct
from dataclasses import replace

import numpy as np

from . import capes, drape, fit as F, g1m, g2a, joints, motion
from .mesh import to_world

PREFIX = 'NT_'
VICTORY, DEFEAT, INTRO, VERSUS = 1200, 1210, 1100, 1110
EVENTS = {INTRO: (('10100', '10000'), ('30100', '20100', '30000', '20000')), VICTORY: (('40000',),), DEFEAT: (('50000',),),
          VERSUS: (('decide',),)}   # each part's versions
CAMERAS = {VICTORY: '_010A', DEFEAT: '_020A'}
ITEM = 'nt_item'      # the bone and part of the recipe's `item`
WEAPONS = {'r_wep': ('bone_22', 'RightHand'), 'l_wep': ('bone_21', 'LeftHand')}


def pack(data):
    """a motpack -> its clips"""
    n, = struct.unpack_from('<I', data)
    at = struct.unpack_from('<%dI' % (2 * n), data, 4)
    return [g2a.Anim(data[at[2 * i]:]) for i in range(n)]


def shots(clips):
    """-> (camera clips, the first body clip of each: as long as its shot or a little longer)"""
    cams = [c for c in clips if len(c.bones) == 1]
    left, bodies = [c for c in clips if len(c.bones) > 30], []
    for c in cams:
        b = next((x for x in left if -1 <= x.frames - c.frames <= 12), None)
        if b is None:
            return [], []
        left = left[left.index(b) + 1:]
        bodies.append(b)
    return cams, bodies


def quats(R):
    """(n, 3, 3) rotations -> xyzw"""
    from scipy.spatial.transform import Rotation
    return Rotation.from_matrix(R).as_quat()


def _undo(M):
    """inverse of a bone's matrix; one that 012 hides by a scale of 0 counts as unscaled"""
    M = np.array(M, float)
    s = np.linalg.norm(M[..., :3, :3], axis=-2)
    flat = np.any(s < 1e-6, axis=-1)
    M[flat, :3, :3] = np.eye(3)
    return np.linalg.inv(M)


def _turn(M):
    u, _, v = np.linalg.svd(M)
    u[..., :, 2] *= np.sign(np.linalg.det(u @ v))[..., None]
    return u @ v


def _values(clip, bone, kind, frames):
    return np.array([clip._value(*clip.bones[bone][kind], float(f)) for f in frames])


def nt_worlds(sk, clip, n):
    """the skeleton's world matrices in frames 0 .. n-1: (n, bones, 4, 4)"""
    out = np.zeros((n, len(sk.bones), 4, 4))
    for i, b in enumerate(sk.bones):
        bid = int(b.name[5:])
        ch = clip.bones.get(bid, {})
        M = np.zeros((n, 4, 4))
        M[:, 3, 3] = 1
        M[:, :3, :3] = [g1m.qmat(g2a._axis_angle_quat(v)) for v in _values(clip, bid, 'rot', range(n))] if 'rot' in ch else g1m.qmat(b.rot)
        M[:, :3, 3] = _values(clip, bid, 'pos', range(n)) if 'pos' in ch else b.pos
        out[:, i] = M if b.parent < 0 else out[:, b.parent] @ M
    return out


def camera(clips, k):
    """-> eye (n, 3), rotation (n, 3, 3) looking along -Z, vertical field of view in degrees"""
    v = {q: np.concatenate([_values(c, next(iter(c.bones)), q, range(c.frames)) for c in clips]) for q in ('pos', 'rot', 'scale')}
    eye = v['rot'] * k
    z = eye - v['pos'] * k
    z /= np.linalg.norm(z, axis=1, keepdims=True)
    x = np.cross([0, 1.0, 0], z)
    x /= np.linalg.norm(x, axis=1, keepdims=True)
    y = np.cross(z, x)
    c, s = np.cos(v['scale'][:, :1]), np.sin(v['scale'][:, :1])
    return eye, np.stack([x * c + y * s, y * c - x * s, z], -1), np.degrees(v['scale'][:, 1])


def in_view(sk, head, cams, bodies):
    """how much of the time the head is in the picture, its end counting double"""
    eye, R, fov = camera(cams, 1.0)
    n = len(eye)
    h = np.concatenate([nt_worlds(sk, b, c.frames)[:, head, :3, 3] for b, c in zip(bodies, cams)]) + [0, 10, 0]
    v = np.einsum('nji,nj->ni', R[:n], h - eye[:n])
    reach = -v[:, 2] * np.tan(np.radians(fov[:n]) / 2)
    ok = (v[:, 2] < 0) & (abs(v[:, 1]) < 0.95 * reach) & (abs(v[:, 0]) < 0.95 * reach * 16 / 9)
    return (ok.mean() + 2 * ok[-n // 3:].mean()) / 3


def fine(m):
    """a motion with its keys as 32-bit floats: 012's 16-bit ones step by up to 1 mm and 0.06 degrees, which shakes in NT's close-ups"""
    for f in m.fcurves:
        f.raw_flags &= ~0x80
    return m


def cuts(lengths, n):
    """the frames to write for shots of these lengths, n frames in all -> (source frames, their times): a shot's last picture stays until
    just before the next one's first, so nothing is blended across a cut"""
    at = [int(c) for c in np.cumsum(lengths)[:-1] if 0 < c < n]
    src = sorted(list(range(n)) + [c - 1 for c in at])
    return np.array(src), np.array([k + 0.98 if i and src[i - 1] == k else float(k) for i, k in enumerate(src)])


def jumps(clip):
    """the frames a camera clip cuts in (some hold two shots): a step far over those around it"""
    eye, R, fov = camera([clip], 1.0)
    steps = (np.linalg.norm(np.diff(eye, axis=0), axis=1), np.degrees(np.arccos(np.clip((R[1:, :, 2] * R[:-1, :, 2]).sum(1), -1, 1))),
             100 * abs(np.diff(np.log(np.tan(np.radians(fov) / 2)))))
    out = []
    for i in range(len(eye) - 1):
        near = [k for k in range(max(0, i - 3), min(len(eye) - 1, i + 4)) if k != i]
        if near and any(v[i] > least and v[i] > 4 * v[near].max() for v, least in zip(steps, (8, 2, 4))):     # (cm, degrees, percent)
            out.append(i + 1)
    return out


def lengths_of(cams):
    """each shot's length, the cuts inside a clip counted"""
    at = np.cumsum([0] + [c.frames for c in cams])
    return np.diff(sorted({*at.tolist(), *(int(a) + j for a, c in zip(at, cams) for j in jumps(c))})).tolist()


def lag(want, stiff=60.0, damp=9.0, dt=1 / 30, steps=4):
    """unit directions (n, 3) followed by a damped spring, so a wing or a strand trails the body"""
    out, d, v = [], want[0].copy(), np.zeros(3)
    for w in want:
        for _ in range(steps):
            v += (stiff * (w - d) - damp * v) * dt / steps
            d = d + v * dt / steps
            d /= np.linalg.norm(d)
        out.append(d)
    return np.array(out)


class Retarget:
    """a recipe's NT skeleton on the 012 skeleton of a built body"""

    def __init__(self, sk, recipe, ch, hand_points, weapons=None, rest=None, flesh=None):
        self.sk, self.ch, self.recipe = sk, ch, recipe
        self.flesh = flesh or {}                             # {NT hand or finger bone: its skin} (flesh())
        self.reach = {}                                      # {NT hand: how far it has to go to its place on the weapon (n, 3)}
        self.lay, self.held = {}, {}                         # {NT hand: (A, t) that laid it on 012's}; the weapon in it (_grip)
        self.springs = ()                                    # the bones the game's springs move
        self.costume, self.cape, self.sheet = None, [], None  # its key in capes.py; its cape's bones; the cape as cloth (_cape)
        self.hung = {}                                       # {'r_wep': the NT bone its weapon hangs on in each frame; -1: NT has it not, it goes 10 m under the ground as NT's own do} (hung())
        self.track = None                                    # {bone: its way through the scene} of the item (item_track) or the summon
        self.weapons = weapons or {}                         # {'r_wep': (turn, shift, its two ends) of the weapon on it}
        ren, canon = recipe['renames'], recipe['canonical']
        idx = {ren.get(b.name, b.name): i for i, b in enumerate(sk.bones)}
        inv = {v: k for k, v in canon.items()}
        self.idx, self.names = idx, {b.name: i for i, b in enumerate(ch.bones)}
        self.bind = np.linalg.inv(motion.bind_rest(ch))
        src = {n: to_world(sk.bones[i].abs_pos) for n, i in idx.items()}
        G = lambda n: to_world(self.bind[self.names[n]][:3, 3])
        T = F.facing_and_size(lambda n: src[inv[n]], G)
        maps = F.build_maps(lambda n: T[:3, :3] @ src[inv[n]] + T[:3, 3], G, hand_points(sk, ren, canon, T))
        C = np.array([to_world(e) for e in np.eye(3)]).T
        # 012 bone -> (NT bone, the turn that laid NT's rest limb on 012's when the body was fitted)
        self.map = {self.names[g]: (idx[inv[n]], C.T @ _turn(maps[n][:3, :3] @ T[:3, :3]) @ C)
                    for n, g in F.WEIGHT_MAP.items() if g in self.names}
        for side, q in (('Left', 'l_'), ('Right', 'r_')):
            if q + 'toe' in self.names and side + 'ToeBase' in idx:
                self.map[self.names[q + 'toe']] = (idx[side + 'ToeBase'], np.eye(3))
        self.rest = np.stack([b.matrix() for b in sk.bones])
        self.hips = idx['Hips']
        self.k = self.bind[self.names['hip']][1, 3] / self.rest[self.hips][1, 3]
        self.C = C
        self.shots = None                                    # the shots' lengths where a camera clip holds more than one (lengths_of)
        self.fingers, self.palm = {}, {}
        self.tips = {}                                       # {finger joint: where the next one (or the tip) is from it, at rest}
        self.joints, self.jointed = {}, {}                   # joints.add's bones; {such a bone of the model: (NT bone, its turn onto this rest, its place if it is a finger's first)}
        for side, q in (('Left', 'l_'), ('Right', 'r_')):
            self._hand(side, q, C.T @ (maps[side + 'Hand'] @ T)[:3, :3] @ C, C.T @ (maps[side + 'Hand'] @ T)[:3, 3], rest)
        self._strand_joints()
        self.helpers = self._helpers()
        # points both bodies have: [(NT bone, its own point, 012 bone, where the fitted body has it)]: each limb's joint, the head's face
        self.points, back = [], lambda v: C.T @ v
        for n, g in F.WEIGHT_MAP.items():
            if g in self.names:
                j = idx[inv[n]]
                p = np.r_[self.rest[j][:3, 3] + ([0, 9.0, 8.0] if n == 'Head' else [0, 0, 0]), 1]
                q = np.r_[back((maps[n] @ T @ np.r_[to_world(p[:3]), 1])[:3]), 1]
                self.points.append((j, np.linalg.inv(self.rest[j]) @ p, self.names[g], np.linalg.inv(self.bind[self.names[g]]) @ q))
        self.face = next(i for i, x in enumerate(self.points) if x[0] == idx['Head'])

    def _hand(self, side, q, A, t, rest):
        """the palm on both bodies; 012's finger bones (one for the four fingers, one for the thumb): how the fingers on it
        rest (hands.py; a model without a fitted grip: as NT's) and NT's chains they stand for"""
        hand = self.idx[side + 'Hand']
        kids = [self.idx['bone_%d' % (b - (q == 'l_'))] for b in (26, 28, 34, 52)]    # (all 27 have these; Firion's hands carry thrown weapons too)
        p = self.rest[kids][:, :3, 3].mean(0)
        self.lay[hand] = A, t
        self.palm[hand] = kids, self.names[q + 'hand'], np.linalg.inv(self.bind[self.names[q + 'hand']]) @ np.r_[A @ p + t, 1]
        spec = (self.recipe.get('fingers') or {}).get('RightHand', {})
        for g in ('fing3b', 'fing1a'):
            on = {self.idx.get('bone_%d' % (b - (q == 'l_'))) for b in spec.get('r_' + g, ())}      # (the left hand's are numbered one less)
            chains, g = [[k] for k in sorted(on - {None}) if self.sk.bones[k].parent not in on], q + g
            for c in chains:
                while (nxt := next((i for i in sorted(on - {None}) if self.sk.bones[i].parent == c[-1]), None)) is not None:
                    c.append(nxt)
            chains = [c for c in chains if len(c) > 1]
            if g not in self.names or not chains:
                continue
            row = (rest or {}).get(q[0])
            each = [np.reshape(x, (-1, 3)) / 1000.0 for x in ([row[1]] if g.endswith('1a') else row[0])] if row else None
            own = np.mean(each, 0) if row else self._curve(self.rest[None], chains)[0] * self.k @ A.T / np.cbrt(np.linalg.det(A))
            self.fingers[self.names[g]] = own, chains
            self._joints(g, hand, each, chains, A, t)

    def _joints(self, g, hand, own, chains, A, t):
        """each finger of the built hand: where its three joints and its tip rest. The build bent NT's flat fingers as `own` shows, one turn for each segment"""
        turn = _turn(A)
        self.joints[g] = []
        for c, chain in enumerate(chains):
            if len(chain) != 3 or own is not None and len(own) != len(chains):
                raise ValueError('a finger with %d joints, %d fingers in hands.py' % (len(chain), len(own or chains)))
            flat = np.diff(np.vstack([np.zeros(3), self._curve(self.rest[None], [chain])[0]]), axis=0) @ A.T
            bend = [np.eye(3)] * 3 if own is None else [F._rot3(a, b) for a, b in zip(flat, np.diff(np.vstack([np.zeros(3), own[c]]), axis=0))]
            names = ['%s_%d%d' % (g, c, s) for s in range(3)]
            P = [A @ self.rest[chain[0]][:3, 3] + t]
            for s, d in enumerate(flat):
                P.append(P[-1] + bend[s] @ d)
            self.joints[g].append((names, np.array(P)))
            for s, (name, j) in enumerate(zip(names, chain)):
                if name in self.names:
                    self.jointed[self.names[name]] = j, bend[s] @ turn, hand if s == 0 else None
                    self.tips[self.names[name]] = bend[s] @ (A @ self.flesh['tip', j]) if ('tip', j) in self.flesh else P[s + 1] - P[s]

    def _curve(self, w, chains):
        """the mean of some finger chains in each frame: every joint and the tip, from the first joint (n, joints, 3)"""
        out = []
        for c in chains:
            P = w[:, c][..., :3, 3]
            a, b = self.rest[c[-2]], self.rest[c[-1]]
            tip = P[:, -1] + w[:, c[-1], :3, :3] @ b[:3, :3].T @ (0.8 * (b[:3, 3] - a[:3, 3]))    # (the end joint bends too)
            out.append(np.concatenate([P[:, 1:], tip[:, None]], 1) - P[:, :1])
        least = min(x.shape[1] for x in out)
        return np.mean([x[:, :least] for x in out], 0)

    def _finger(self, i, w, hand):
        """012's finger bone i as a turn since its rest (n, 3, 3): the one that lays the fingers' curve best on NT's. The mesh rests in 012's own grip, so NT's
        bend from its flat hand would come on top of that one"""
        own, chains = self.fingers[i]
        want = self._curve(w, chains) * self.k
        m = min(len(own), want.shape[1])
        H = np.einsum('nji,jk->nik', want[:, :m], own[:m])                   # the turn with the least squares, the hand's own where the curve is straight
        return _turn(H + 0.1 * (own[:m] ** 2).sum() * hand)

    HELPERS = {'arm_help': ('uparm', (('uparm', 'foarm'), ('foarm', 'hand'), ('clavicle', 'uparm'))),
               'uparm_c': ('clavicle', (('clavicle', 'uparm'), ('uparm', 'foarm'))), 'femur_c': ('hip', (('hip', 'femur'), ('femur', 'tibia')))}

    def _helpers(self):
        """012's helper bones round the elbows, shoulders and hips, which its motions turn with the limbs: {bone: (the bone it is seen from, limb pairs, the
        rule)}, the rule a straight-line fit on its own motions (off by 1 to 6 degrees; standing still they were off by 15 to 60)"""
        want = {}
        for q in ('l_', 'r_'):
            full = lambda n: n if n == 'hip' else q + n
            for h, (base, pairs) in self.HELPERS.items():
                if q + h in self.names and all(self.names.get(full(n)) in self.map for n in {base, *sum(pairs, ())}):
                    want[self.names[q + h]] = self.names[full(base)], [(self.names[full(a)], self.names[full(b)]) for a, b in pairs]
        own = [m for m in self.ch.motions if not m.name.startswith(PREFIX)]
        if not want or not own:
            return {}
        P = np.concatenate([motion.poses(self.ch, m, np.linspace(m.frame_start, m.frame_end, min(12, max(2, int(m.frame_end - m.frame_start) // 4)))) for m in own])
        P = P[(np.linalg.norm(P[:, :, :3, :3], axis=2) > 1e-4).all((1, 2))] if len(P) else P
        if len(P) < 50:
            return {}
        D = _turn(P[:, :, :3, :3]) @ np.swapaxes(_turn(self.bind[:, :3, :3]), 1, 2)
        out = {}
        for i, (base, pairs) in want.items():
            X = self._seen(D, pairs)
            Y = (np.swapaxes(D[:, base], 1, 2) @ D[:, i]).reshape(-1, 9)
            out[i] = base, pairs, np.round(np.linalg.solve(X.T @ X + 1e-3 * np.eye(X.shape[1]), X.T @ Y), 6)     # (rounded: the same on every computer)
        return out

    @staticmethod
    def _seen(D, pairs):
        return np.concatenate([(np.swapaxes(D[:, a], 1, 2) @ D[:, b]).reshape(-1, 9) for a, b in pairs] + [np.ones((len(D), 1))], 1)

    def camera(self, clips):
        """NT's camera for the body made last -> eye, rotation, field of view, look-at. 012's bodies have other proportions (a head sits 10 to 40 cm lower
        over the same hips), so it goes along with what it films: the points near the middle of the picture, the face before all others"""
        from scipy.ndimage import gaussian_filter1d
        eye, R, fov = camera(clips, self.k)
        look = np.concatenate([_values(c, next(iter(c.bones)), 'pos', range(c.frames)) for c in clips]) * self.k
        nt, own = self.seen
        v = np.einsum('nji,nbj->nbi', R, nt - eye[:, None])
        off = np.linalg.norm(v[..., :2], axis=-1) / (np.maximum(-v[..., 2], 0.05) * np.tan(np.radians(fov) / 2)[:, None])
        near = 1 / (0.1 + np.where(v[..., 2] < 0, off, 100.0) ** 4)
        near[:, self.face] *= 10
        d = np.einsum('nb,nbi->ni', near / near.sum(1, keepdims=True), own - nt)
        at = np.cumsum([0] + (self.shots or [c.frames for c in clips]))
        for a, b in zip(at[:-1], at[1:]):
            d[a:b] = gaussian_filter1d(d[a:b], 5.0, axis=0, mode='nearest')
        low = np.minimum(eye[:, 1], 0.1)                         # not through the floor
        eye, look = eye + d, look + d
        eye[:, 1] = np.maximum(eye[:, 1], low)
        return eye, R, fov, look

    def stay(self, shown, a, b, wide, at):
        """the camera in frames a to b, where NT's leaves for something 012 has not: it stands where it is in frame `at`, turns with the body, `wide` degrees high"""
        from scipy.ndimage import gaussian_filter1d
        eye, R, fov = (v.copy() for v in shown)
        eye[a:b], fov[a:b] = eye[at], wide
        z = eye[at] - gaussian_filter1d(self.seen[1].mean(1), 4.0, axis=0)[a:b]
        z /= np.linalg.norm(z, axis=1, keepdims=True)
        x = np.cross([0, 1.0, 0], z)
        x /= np.linalg.norm(x, axis=1, keepdims=True)
        R[a:b] = np.stack([x, np.cross(z, x), z], -1)
        return eye, R, fov

    def _chain(self, w, chain):
        """an animated NT bone chain as one stiff piece: its turn from rest in each frame (n, 3, 3), None if the clips leave it still"""
        a, m, b = (self.idx[x] for x in (chain[0], chain[len(chain) // 2], chain[-1]))
        if np.ptp((np.linalg.inv(w[:, self.sk.bones[a].parent]) @ w[:, b])[:, :3, 3], axis=0).max() < 0.5:
            return None
        D = w[:, m, :3, :3] @ self.rest[m][:3, :3].T
        way = self.rest[b][:3, 3] - self.rest[a][:3, 3]
        return np.stack([F._rot3(d @ way, q) @ d for d, q in zip(D, w[:, b, :3, 3] - w[:, a, :3, 3])])

    def _item(self, w):
        """frames in which NT has the recipe's `joined` weapon out: the two single ones are then put away 10 m under the ground"""
        if not self.recipe.get('joined') or 'joined' not in self.weapons:
            return np.zeros(len(w), bool)
        nt, hand = (self.idx[x] for x in WEAPONS['r_wep'])
        return np.linalg.norm(w[:, nt, :3, 3] - w[:, hand, :3, 3], axis=1) > 300

    def _place(self, w, out, name):
        """NT's bone for a weapon (n, 4, 4), the frames it is there, those he wears it on his body in, and how far this body is from NT's there (n, 3)"""
        f = np.arange(len(w))
        j = self.hung.get(name, np.full(len(w), self.idx[WEAPONS[name[:5]][0]]))
        worn, off, of = np.zeros(len(w), bool), np.zeros((len(w), 3)), {x[0]: x[1:] for x in self.points}
        for i in set(j[j >= 0].tolist()):
            on = i
            while on >= 0 and on not in of:
                on = self.sk.bones[on].parent
            if on >= 0 and on not in self.palm:
                p, g, q = of[on]
                here = j == i
                worn |= here
                off[here] = ((out[:, g] @ q)[:, :3] - (w[:, on] @ p)[:, :3] * self.k)[here]
        return w[f, np.where(j < 0, self.idx[WEAPONS[name[:5]][0]], j)], j >= 0, worn, off

    def _grip(self, w, out, name):
        """a held weapon in the hands of the body made -> (n, 3, 3) turn on top of NT's, (n, 3) its origin. It goes with the hand NT has on it: the
        bone's own, else the other one, wherever along it they hold (Kain's slide 70 cm along the spear); held by both, it is turned to
        pass through both. In no hand (Firion's hang in the air): the nearer
        to one, the more it goes along with it"""
        hand = self.idx[WEAPONS[name[:5]][1]]
        a, b = self.weapons[name][2]
        nt, there, worn, body = self._place(w, out, name)
        at, k = nt[:, :3, 3], self.k
        a, b = (at + nt[:, :3, :3] @ p for p in (a, b))
        holds, near, step, palms = [], [], [], []
        for q in (hand, self.idx['LeftHand' if name[0] == 'r' else 'RightHand']):
            palm = w[:, self.palm[q][0]][..., :3, 3].mean(1)
            t = np.clip(((palm - a) * (b - a)).sum(1) / ((b - a) ** 2).sum(1), 0, 1)[:, None]
            off = np.linalg.norm(a + (b - a) * t - palm, axis=1)
            on, by = 1 - np.clip((off - 8) / 8, 0, 1), 1 - np.clip((off - 8) / 50, 0, 1)
            if q == hand:
                own = 1 - np.clip((np.linalg.norm(at - w[:, q, :3, 3], axis=1) - 20) / 40, 0, 1)
                on, by = np.maximum(on, own), np.maximum(by, own)
            on, by = on * (there & ~worn), by * ~worn        # (no fingers opened round a weapon that isn't there)
            holds.append(on[:, None])
            near.append(by[:, None])
            j, point = self.palm[q][1:]
            step.append((out[:, j] @ point)[:, :3] - palm * k)
            palms.append(palm * k)
        own, other = holds
        way = palms[1] - palms[0]
        both = own * other * np.clip((np.linalg.norm(way, axis=1) / k - 20) / 20, 0, 1)[:, None]

        def place():
            pos = at * k + body + near[0] * step[0] + (1 - near[0]) * near[1] * step[1]
            turn = np.stack([F._rot3(p, q) for p, q in zip(way, way + both * (step[1] - step[0]))])
            pivot = palms[0] + step[0]
            return turn, np.where(both > 0, pivot + np.einsum('nij,nj->ni', turn, pos - pivot), pos)
        been = [s.copy() for s in step]                      # where the hands are before the shaft moves
        off = [np.zeros((len(w), 3)) for _ in step]

        def reach():
            """the other hand goes to NT's place on the weapon: this body's proportions leave it up to 5 cm beside it"""
            turn, pos = place()
            want = pos + k * np.einsum('nij,nj->ni', turn, palms[1] / k - at) - off[1]
            q = self.idx['LeftHand' if name[0] == 'r' else 'RightHand']
            self.reach[q] = self.reach.get(q, 0) + own * other * np.clip(want - palms[1] - been[1], -0.15, 0.15)
            return turn, pos
        thick = self.weapons[name][3] if len(self.weapons[name]) > 3 else None
        if thick is None or not self.flesh:
            return reach()
        for last in (False, True):                           # the shaft out of the palms, then where it lies for the fingers
            turn, pos = place()
            R = turn @ nt[:, :3, :3]
            for h, q in enumerate((hand, self.idx['LeftHand' if name[0] == 'r' else 'RightHand'])):
                line = self._shaft(thick, R, pos, palms[h] + step[h])
                if last:
                    self.held.setdefault(q, []).append((holds[h][:, 0], *line))
                else:
                    off[h] = holds[h] * self._clear(w, out, q, *line)
                    step[h] = step[h] + off[h]
        return reach()

    def _arms(self, turns, out):
        """the arm bones' turns with the hands moved by self.reach: shoulder and hand turn stay, the elbow bends in its plane"""
        turns = dict(turns)
        for hand, go in self.reach.items():
            q = self.ch.bones[self.palm[hand][1]].name[:2]
            up, fa, hd = (self.names.get(q + x) for x in ('uparm', 'foarm', 'hand'))
            if up not in turns or fa not in turns:
                continue
            S, E, H = (out[:, i, :3, 3] for i in (up, fa, hd))
            size = lambda v: np.linalg.norm(v, axis=1, keepdims=True)
            one, two, to = size(E - S), size(H - E), H + go - S
            far = np.clip(size(to), abs(one - two) + 1e-3, (one + two) * 0.999)
            to = to / size(to)
            old = (H - S) / size(H - S)
            pole = E - S - ((E - S) * old).sum(1, keepdims=True) * old
            pole = np.stack([F._rot3(a, b) @ p for a, b, p in zip(old, to, pole)])
            pole /= np.maximum(size(pole), 1e-6)
            along = (one ** 2 - two ** 2 + far ** 2) / (2 * far)
            elbow = S + along * to + np.sqrt(np.maximum(one ** 2 - along ** 2, 0)) * pole
            wrist = S + far * to
            for i, a, b in ((up, E - S, elbow - S), (fa, H - E, wrist - elbow)):
                turns[i] = np.stack([F._rot3(p, r) for p, r in zip(a, b)]) @ turns[i]
        return turns

    def _shaft(self, thick, R, pos, near):
        """the held weapon where it is nearest to a point -> (n, 3) a point of its middle line, its direction, its radius (0: a guard or blade, nothing to close a hand round)"""
        s, mid, r = thick
        P = pos[:, None] + self.k * np.einsum('nij,sj->nsi', R, mid)
        i = np.argmin(np.linalg.norm(P - near[:, None], axis=2), 1)
        n = np.arange(len(P))
        d = P[n, np.minimum(i + 1, len(s) - 1)] - P[n, np.maximum(i - 1, 0)]
        return P[n, i], d / np.linalg.norm(d, axis=1, keepdims=True), self.k * r[i]

    def _clear(self, w, out, hand, at, d, r):
        """how far a shaft has to go toward the closed fingers so that it lies on the palm's skin, not in it (n, 3)"""
        from scipy.ndimage import gaussian_filter1d
        if hand not in self.flesh or hand not in self.palm:
            return np.zeros((len(w), 3))
        A, t = self.lay[hand]
        h = self.palm[hand][1]
        X = np.einsum('nij,pj->npi', (out[:, h] @ np.linalg.inv(self.bind[h]))[:, :3], np.c_[self.flesh[hand] @ A.T + t, np.ones(len(self.flesh[hand]))])
        flat = lambda v: v - (v * d[:, None]).sum(2, keepdims=True) * d[:, None]
        chains = [c for g, (_, cs) in self.fingers.items() if self.names[self.ch.bones[g].name[:2] + 'hand'] == h and self.ch.bones[g].name.endswith('3b') for c in cs]
        if not chains:
            return np.zeros((len(w), 3))
        way = flat((np.mean([w[:, c[-1], :3, 3] for c in chains], 0) - w[:, self.palm[hand][0]][..., :3, 3].mean(1))[:, None])[:, 0]
        way /= np.maximum(np.linalg.norm(way, axis=1, keepdims=True), 1e-6)
        v = flat(X - at[:, None])
        on = np.abs(((X - at[:, None]) * d[:, None]).sum(2)) < 0.06
        depth = (v * way[:, None]).sum(2)
        side = np.linalg.norm(v - depth[..., None] * way[:, None], axis=2)
        need = np.where(on & (side < r[:, None]) & (depth < r[:, None]), depth + np.sqrt(np.maximum(r[:, None] ** 2 - side ** 2, 0)), 0)
        go = np.clip(np.percentile(need, 98, axis=1), 0, 0.03)
        return gaussian_filter1d(go, 2.0, mode='nearest')[:, None] * way

    def _round(self, w, out, i, D):
        """a finger segment's turn `D` with the segment turned out of the shaft in its hand, as far as its skin goes in"""
        j, Q, _ = self.jointed[i]
        hand = next((h for h, p in self.palm.items() if self.ch.bones[p[1]].name[0] == self.ch.bones[i].name[0]), None)
        if hand not in self.held or j not in self.flesh:
            return D
        tip = self.tips[i]
        start = out[:, i, :3, 3]
        for holds, at, d, r in self.held[hand]:
            need = r + self.flesh[j]
            on = (holds > 0.5) & (r > 0)
            if not on.any():
                continue
            flat = lambda v: v - (v * d).sum(1, keepdims=True) * d
            way = np.einsum('nij,j->ni', D, tip)
            best, open_ = np.zeros(len(w)), ~on
            axis = np.cross(way, flat(start - at))                                # turning about it opens the finger
            size = np.linalg.norm(axis, axis=1, keepdims=True)
            open_ |= size[:, 0] < 1e-9
            axis = axis / np.maximum(size, 1e-9)
            for a in np.radians(np.arange(0, 91, 3)):
                v = way * np.cos(a) + np.cross(axis, way) * np.sin(a)
                gap = np.min([np.linalg.norm(flat(start + f * v - at), axis=1) for f in (0.35, 0.6, 0.8, 1.0)], 0)
                done = ~open_ & (gap >= need)
                best[done], open_ = a, open_ | done
            best[~open_] = 0.0                                                   # (no turn helps: it stays as NT has it)
            best = _calm(best) * holds
            K = np.cross(np.eye(3), axis[:, None])                               # K v = axis x v
            c, s = np.cos(best)[:, None, None], np.sin(best)[:, None, None]
            D = (np.eye(3) + s * K + (1 - c) * (K @ K)) @ D
        return D

    def _gone(self, w):
        """the frame NT takes the fighter away under the ground in, leaving the recipe's `left` item (Shantotto's defeat); None: never"""
        f = np.nonzero(w[:, self.hips, 1, 3] < -500)[0]
        return int(f[0]) if self.recipe.get('left') and self.recipe['left'][0] in self.names and len(f) and f[0] else None

    def _strand(self, nt):
        """the NT bones hanging from a side strand's first one"""
        out, i = [nt], self.idx[nt]
        while (i := next((k for k, b in enumerate(self.sk.bones) if b.parent == i), None)) is not None:
            out.append(self.sk.bones[i].name)
        return out[:-1] if len(out) > 2 else out

    def _wings(self):
        """012 wing bone -> (the turn from 012's spread rest back to NT's folded one, its NT bones), from the recipe's `repose`"""
        out = {}
        for sp in self.recipe.get('repose') or []:
            if not all(b in self.idx for b in sp['nt']) or not all(g in self.names for g in sp['game']):
                continue
            nt = lambda b: self.rest[self.idx[b]][:3, 3]
            a, b = (self.names[g] for g in sp['game'])
            along = self.bind[b][:3, 3] - self.bind[a][:3, 3]
            up = F._rot3(along, nt(sp['mid']) - nt(sp['nt'][0]))
            cut = sp['nt'].index(sp['mid'])
            out[a] = up, sp['nt'][:cut + 1]
            out[b] = F._rot3(up @ along, nt(sp['nt'][-1]) - nt(sp['mid'])) @ up, sp['nt'][cut:]
        return out

    def _forearms(self, turns, lengths, most=45.0):
        """{forearm bone: its turn with half of the hand's twist against it, up to `most` degrees}. NT has three twist bones along the forearm, 012 none:
        the whole twist (100 degrees and more) at the wrist pressed the skin there flat. The hand keeps its place and turn: it lies on the axis"""
        out = {}
        for s in 'lr':
            fa, hd = (self.names.get(s + x) for x in ('_foarm', '_hand'))
            if fa not in turns or hd not in turns:
                continue
            axis = self.bind[hd][:3, 3] - self.bind[fa][:3, 3]
            axis = axis / np.linalg.norm(axis)
            half = np.concatenate([np.clip(0.5 * np.unwrap(a), *np.radians([-most, most])) for a in
                                   np.split(twist(np.swapaxes(turns[fa], 1, 2) @ turns[hd], axis), np.cumsum(lengths)[:-1])])
            K = np.cross(np.eye(3), axis)                        # K @ v = axis x v
            c, d = np.cos(half)[:, None, None], np.sin(half)[:, None, None]
            out[fa] = turns[fa] @ (np.eye(3) + d * K + (1 - c) * (K @ K))
        return out

    def _hang(self, idle, hips):
        """{cloth bone hung from the chest: 0 where it hangs at the height it is fixed to 1 at the hips'}: how far it goes with the hips. All on
        the chest, Bartz's cape stood out level behind him when he folded forward in his defeat"""
        bones, chest, out = self.ch.bones, self.names['chest'], {}
        y, low = idle[:, 1, 3], idle[hips][1, 3]
        for i, b in enumerate(bones):
            q, top = b.parent, i
            while q >= 0 and q not in self.map and bones[q].name not in WEAPONS:
                q, top = bones[q].parent, q
            if q == chest and i not in self.map:
                under = [y[c] for c, x in enumerate(bones) if x.parent == i]
                mid = (y[i] + min(under)) / 2 if under else y[i] + (y[i] - y[b.parent]) / 2 if top != i else y[i]   # its piece of cloth: down to the next bone
                out[i] = float(np.clip((y[top] - mid) / max(y[top] - low, 1e-3), 0, 1))
        return {i: x for i, x in out.items() if x > 0}

    def _strand_joints(self):
        """the recipe's `scene_strand` with three joints on each of its bones (joints.py)"""
        ours, root = self.recipe.get('scene_strand') or ((), None)
        self.strand = []                                         # [(bone, its place at rest, how far along the strand)]
        if root not in self.idx or not all(b in self.names for b in ours):
            return
        at = [self.bind[self.names[b]][:3, 3] for b in ours]
        at.append(at[-1] + (at[-1] - at[-2]))                    # (the last one about as long as the one before)
        far = np.r_[0, np.cumsum(np.linalg.norm(np.diff(at, axis=0), axis=1))]
        for b, p, q, x, y in zip(ours, at, at[1:], far, far[1:]):
            names, P = ['%s_0%d' % (b, s) for s in range(3)], [p + (q - p) * s / 3 for s in range(4)]
            self.joints[b] = [(names, np.array(P))]
            self.strand += [(self.names[b], p, x, y)] + [(self.names[n], c, x + (y - x) * s / 3, x + (y - x) * (s + 1) / 3)
                                                         for s, (n, c) in enumerate(zip(names, P)) if n in self.names]
        self.along = lambda x: np.array([np.interp(x, far, np.array(at)[:, a]) for a in range(3)])

    def _tail(self, w):
        """{bone of the strand: (its direction at rest, the way NT's chain goes over the same part of its length (n, 3), its place from the root (n, 3))}"""
        if not self.strand:
            return {}
        i, chain = self.idx[self.recipe['scene_strand'][1]], []
        while i is not None:
            chain.append(i)
            i = next((c for c, b in enumerate(self.sk.bones) if b.parent == i), None)
        P = w[:, chain][..., :3, 3]
        s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(self.rest[chain][:, :3, 3], axis=0), axis=1))]
        k = max(y for *_, y in self.strand) / s[-1]
        J = lambda x: np.stack([[np.interp(x / k, s, f[:, a]) for a in range(3)] for f in P]) * k
        out = {}
        for b, _, x, y in self.strand:
            way, own = J(y) - J(x), self.along(y) - self.along(x)
            out[b] = own / np.linalg.norm(own), way / np.linalg.norm(way, axis=1, keepdims=True), J(x) - P[:, 0] * k
        return out

    def _anchors(self):
        """the bones that only hold a chain of the springs' cloth on the chest (docs/spring-bones.md). The chain swings at most 30 degrees from its
        anchor toward the body: one that goes with the chest holds the cape of a fighter who folds forward out in the air"""
        out = set()
        for i in self.springs:
            a = q = self.ch.bones[i].parent
            while q >= 0 and q not in self.map:
                q = self.ch.bones[q].parent
            if a != q >= 0 and a not in self.springs and self.ch.bones[q].name in ('chest', 'l_clavicle', 'r_clavicle'):
                out.add(a)
        return out

    def _body(self, sheet):
        """NT's body on this skeleton at rest, each point with one bone, for the cape to lie on (drape.body_skin): 012's has no hip armour
        for Garland's cape to fall over. Without the cape itself, or it would lie on its own copy: what NT's own bones swing from the
        shoulders or the chest, below the cape's top (no part of its own: Kain's, Gabranth's)"""
        P, tri, own, part, cloth = self.flesh['body']
        to, k = {j: i for i, (j, _) in self.map.items()}, {}
        for j in np.unique(own):
            q = j
            while q >= 0 and q not in to:
                q = self.sk.bones[q].parent
            k[j] = to.get(q, to[self.hips])
        i = np.array([k[j] for j in own])
        nt, Q = np.array([self.map[x][0] for x in i]), np.stack([self.map[x][1] for x in i])
        co = self.bind[i][:, :3, 3] + np.einsum('nij,nj->ni', Q, P - self.rest[nt][:, :3, 3]) * self.k
        upper = [b for n, b in self.names.items() if re.search('chest|neck|clavicle|uparm|foarm|hand', n)]
        cape = (cloth | np.array([j not in to for j in own])) & np.isin(i, upper) & (co[:, 1] < sheet.rest[:, 0, 1].max() + 0.05)
        cape |= np.isin(i, [b for n, b in self.names.items() if re.search('chest|neck|clavicle', n)]) & (co[:, 1] < self.bind[self.names['hip']][1, 3])      # (Golbez's, in part tied to his chest)
        cape |= (cloth | np.array([j not in to for j in own])) & (i == self.names['head'])      # nor his hair: the Onion Knight's plumes held it up
        cape |= (np.bincount(part, cape) / np.bincount(part) > 0.5)[part]
        tri = tri[~cape[tri].any(1)]
        return drape.body_skin(co, tri, i[:, None], np.ones((len(co), 1)), np.isin(i, [b for n, b in self.names.items() if re.search('uparm|foarm|hand', n)]),
                               (cloth | np.array([j not in to for j in own])) & np.isin(i, [b for n, b in self.names.items() if re.search('hip|femur|thigh|tibia|calf', n)]))

    def _braid(self, out, loc, at):
        """the recipe's `scene_braid`, a hair tail at the back of the head: hangs down, or lies on his back while he bows. 012's own spring keeps
        Zidane's within 10 degrees of the head, so it stood straight up in his defeat. at: the frames after a cut"""
        i = self.names.get(self.recipe.get('scene_braid'))
        if i is None:
            return
        self.cape.append(i)
        p = self.ch.bones[i].parent
        chest, head = (out[:, b, :3, :3] @ self.bind[b][:3, :3].T for b in (self.names['chest'], p))
        want = np.tile([0, -1.0, 0], (len(out), 1)) - 0.35 * chest[:, :, 1]
        for _ in range(3):
            for D in (chest, head):
                near = -(want * D[:, :, 2]).sum(1) / np.linalg.norm(want, axis=1)
                want -= np.maximum(0, 0.15 - near)[:, None] * D[:, :, 2]
        want /= np.linalg.norm(want, axis=1, keepdims=True)
        cut = [0, *sorted(c for c in at if 0 < c < len(out)), len(out)]
        way = np.concatenate([lag(want[a:b]) for a, b in zip(cut, cut[1:])])
        M = out[:, p] @ np.linalg.inv(self.bind[p]) @ self.bind[i]
        M[:, :3, :3] = np.stack([F._rot3(t[:, 0], d) @ t for t, d in zip(M[:, :3, :3], way)])
        out[:, i], loc[:, i] = M, _undo(out[:, p]) @ M

    def _dress(self, out, loc, hips, at):
        """the recipe's `scene_dress`, a long dress in stiff pieces: {bone: (its axis out of the cloth, 1 or 2, minus: the other way; how deep the
        cloth curves in from it; how high its top end lies, over her heels)}; the bone's x axis runs down the piece. Once she sinks so far that a piece would go through the floor, it slides
        out on it from under her, and flattens as it comes to lie, instead of standing upright in it. at: the frames after a cut"""
        thin, bones, spec = 0.12, self.ch.bones, self.recipe.get('scene_dress') or {}
        pieces = {self.names[b]: x for b, x in spec.items() if b in self.names}
        if not pieces:
            return
        turn = _facing(out[:, hips, :3, :3] @ self.bind[hips][:3, :3].T)
        cut = [0, *sorted(c for c in at if 0 < c < len(out)), len(out)]
        smooth = lambda x: x * x * (3 - 2 * x)
        up = np.array([0, 1.0, 0])
        for i, (axis, depth, lift) in sorted(pieces.items()):    # (parents first)
            B, o = self.bind[i][:3, :3], self.bind[i][:3, 3]
            own, face = B[:, 0], B[:, abs(axis)] * np.sign(axis)
            size = o[1] / -own[1]                                # down to its hem
            a = np.einsum('nij,j->ni', turn, o - self.bind[hips][:3, 3]) + out[:, hips, :3, 3]
            was = np.einsum('nij,j->ni', turn, own)
            u = smooth(np.clip((0.01 - a[:, 1] + o[1]) / 0.15, 0, 1))
            p = q = bones[i].parent
            while q not in self.map:
                q = bones[q].parent
            if q == hips:                                        # (a bow swung the train up behind her)
                u[:] = 1
            low = (0.04 + thin * depth) * smooth(np.clip((o[1] - a[:, 1]) / 0.15, 0, 1))     # over the floor, for what its middle hangs through
            a[:, 1] = np.maximum(a[:, 1], low + lift)
            down = np.minimum((a[:, 1] - low) / size, -was[:, 1])
            flat = was * [1, 0, 1] / np.linalg.norm(was * [1, 0, 1], axis=1, keepdims=True)
            way = flat * np.sqrt(1 - down ** 2)[:, None] - down[:, None] * up
            lies = u * smooth(np.clip(1 + down / was[:, 1], 0, 1))
            M = out[:, p] @ np.linalg.inv(self.bind[p]) @ self.bind[i]
            D = _turn(M[:, :3, :3])
            for f in range(len(out)):
                R = F._rot3(was[f], way[f]) @ turn[f]
                n = up - way[f] * way[f][1]
                n /= np.linalg.norm(n)
                L = np.stack([way[f], n, np.cross(way[f], n)], 1) @ np.stack([own, face, np.cross(own, face)])
                R = _between(R[None], L[None], lies[f])[0] @ B
                D[f] = _between(D[f][None], R[None], u[f])[0]
            late = np.concatenate([lag(D[x:y, :, 0]) for x, y in zip(cut, cut[1:])])
            D = np.stack([F._rot3(x, y) @ d for x, y, d in zip(D[:, :, 0], late, D)])
            M = M.copy()
            M[:, :3, 3] = M[:, :3, 3] * (1 - u[:, None]) + a * u[:, None]
            M[:, :3, :3] = D
            M[:, :3, abs(axis)] *= (1 - (1 - thin) * lies)[:, None]
            out[:, i], loc[:, i] = M, _undo(out[:, p]) @ M
            self.cape.append(i)                                  # (a hem bone has no springs, but is keyed)

    def _cape(self, out, loc, idle, hips, at):
        """the cape's bones in `out` and `loc` as cloth hanging in the scene (drape.py); at: the frames after a cut"""
        cape = drape.chains(self.ch, self.springs)
        self.cape = [b for c in cape for b in c]
        if not cape:
            return
        N, parents, chest = self.names, [b.parent for b in self.ch.bones], self.names['chest']
        rest = {N[n]: x for n, x in capes.REST.get(self.costume, {}).items()}
        tops = {c[0]: np.array(rest[c[0]][0][0] if c[0] in rest else self.bind[c[0]][:3, 3]) for c in cape}
        hold, low = {}, set()
        for c in cape:                                           # the nearest bone NT moves: 012's own holders of a cape, and shoulder armour, stand as in its idle
            q = parents[c[0]]
            while q not in self.map:
                q = parents[q]
            if tops[c[0]][1] <= self.bind[hips][1, 3] and q in (N['l_clavicle'], N['r_clavicle']):
                q = chest                                        # so far below his shoulder, one raised arm swung Golbez's out before him
                low.add(c[0])
            hold[c[0]] = q
        if self.sheet is None:
            sheet = drape.Sheet(self.bind, cape, chest, hips, hold, rest)
            self.sheet = sheet, self._body(sheet)
        for c in cape:                                           # what is drawn between that shoulder and the cape reaches from the one to the other
            q = parents[c[0]]
            if c[0] in low and q not in self.map:
                T = out[:, chest] @ np.linalg.inv(self.bind[chest])
                way = T[:, :3, :3] @ tops[c[0]] + T[:, :3, 3] - out[:, q, :3, 3]
                was = T[:, :3, :3] @ (tops[c[0]] - self.bind[q][:3, 3])
                out[:, q, :3, :3] = np.stack([F._rot3(a / np.linalg.norm(a), b / np.linalg.norm(b)) @ t for a, b, t in zip(was, way, T[:, :3, :3])]) @ self.bind[q][:3, :3]
                loc[:, q] = _undo(out[:, parents[q]]) @ out[:, q]
        near = np.stack([_undo(idle[p]) @ idle[i] if p >= 0 else idle[i] for i, p in enumerate(parents)])

        def start(f):
            a = near.copy()
            for i, p in enumerate(parents):
                if p < 0:
                    a[i, [0, 2], 3] = loc[f, i, [0, 2], 3]
            a[hips, :3, :3] = _facing((loc[f, hips, :3, :3] @ near[hips, :3, :3].T)[None])[0] @ near[hips, :3, :3]
            return a
        for i in self.cape:
            out[:, i] = out[:, parents[i]] @ near[i]
        for i, M in drape.hang(*self.sheet, np.linalg.inv(self.bind), self.bind, out, loc, parents, start, at).items():
            out[:, i] = M
        for i in self.cape:
            loc[:, i] = _undo(out[:, parents[i]]) @ out[:, i]

    def body(self, name, clips, lengths, loop, like, end=None):
        """the clips one after the other, each for its shot's length, as one motion; bones NT has no match for stand as in 012's idle
        (in the scenes' own motions the cloth is blown or splayed to another pose: Kefka's cape went through him, Exdeath's skirt through his cape); the springs then swing the cloth. The step the game itself takes (`trans_include`) stays `like`'s, key by key: replays and
        online fights go on from there. `end`: the last frame, `like`'s own where it makes such a step (the game leaves out the step to a motion's end)"""
        from dfx.motion_encode import build_motion
        from dfx.gmo import Binding
        w = np.concatenate([nt_worlds(self.sk, c, k) for c, k in zip(clips, lengths)])
        n, bones, N = len(w), self.ch.bones, self.names
        idle = motion.poses(self.ch, self.ch.motions[0], np.array([float(self.ch.motions[0].frame_start)]))[0]   # (weapons in the hand)
        wings = self._wings()
        hips = next(i for i, (j, _) in self.map.items() if j == self.hips)
        cape = {b for c in drape.chains(self.ch, self.springs) for b in c}
        tops = {bones[b].parent for b in cape} - cape            # (they stay on the shoulders: what holds the cape)
        hang, anchors = {i: x for i, x in self._hang(idle, hips).items() if i not in cape | tops}, self._anchors() - tops
        items = {N[a]: self.idx[b] for a, b in (self.recipe.get('scene_items') or {}).items() if a in N and b in self.idx}
        turns = {i: w[:, j, :3, :3] @ self.rest[j][:3, :3].T @ Q.T for i, (j, Q) in self.map.items()}     # each mapped bone's turn since rest
        turn_of = turns.get
        shared = self._forearms(turns, lengths)
        strands = {N[s['game']]: s['nt'] for s in self.recipe.get('bone_map') or [] if s['game'].endswith('_hair') and s['game'] in N}
        out, loc = np.zeros((n, len(bones), 4, 4)), np.zeros((n, len(bones), 4, 4))
        order = [i for i in range(len(bones)) if i not in strands] + list(strands)
        late = set()                                             # a held weapon (and what hangs on it) after both hands
        for i, b in enumerate(bones):
            if b.name in self.weapons or b.parent in late:
                late.add(i)
        order = [i for i in order if i not in late and i not in self.jointed] + [i for i in order if i in late] + sorted(self.jointed)
        rides = {N[a]: b for a, b in (self.recipe.get('scene_rides') or {}).items() if a in N}
        order = [i for i in order if i not in rides] + list(rides)
        tail = self._tail(w)
        joined, gone = self._item(w), self._gone(w)
        for again in (False, True):                              # (the weapon goes with one hand; then the other arm to its place on it)
            if again:
                if not self.reach:
                    break
                turns = self._arms(turns, out)
                turn_of, shared = turns.get, self._forearms(turns, lengths)
            self.held, self.reach = {}, {}
            self.parts = []                                          # [(frame, 012 part, shown)]
            if joined.any():
                one, two = self.recipe['joined'][1:]
                for f in np.nonzero(np.diff(joined.astype(int), prepend=-1))[0]:
                    self.parts += [(int(f), one, bool(joined[f]))] + [(int(f), x, not joined[f]) for x in two]
            elif self.recipe.get('joined'):
                self.parts = [(0, self.recipe['joined'][1], False)] + [(0, x, True) for x in self.recipe['joined'][2]]
            elif not self.recipe.get('left') and self.weapons.get('slots'):      # what NT has in the hands and no other: 012 shows Vaan's sword only while he strikes, and Bartz's copied axe
                out_ = {x: self.hung[b] >= 0 if b in self.hung else np.ones(n, bool) for b, x in self.weapons['slots'].items()}
                self.parts = [(int(f), x, bool(on[f])) for x in sorted(self.names) if re.fullmatch(r'wep\d+', x)
                              for on in [out_.get(x, np.zeros(n, bool))] for f in np.nonzero(np.diff(on.astype(int), prepend=-1))[0]]
            for i in order:
                par = out[:, bones[i].parent] if bones[i].parent >= 0 else np.broadcast_to(np.eye(4), (n, 4, 4))
                pb = self.bind[bones[i].parent] if bones[i].parent >= 0 else np.eye(4)
                if i == N['root']:
                    M = np.tile(self.bind[i], (n, 1, 1))
                    M[:, :3, 3] = w[:, self.hips, :3, 3] * self.k
                elif i in self.map:
                    M = par @ np.linalg.inv(pb) @ self.bind[i]
                    M[:, :3, :3] = shared.get(i, turn_of(i)) @ self.bind[i][:3, :3]
                elif i in self.helpers:
                    base, pairs, rule = self.helpers[i]
                    D = {j: turn_of(j) for j in {base, *sum(pairs, ())}}
                    X = np.concatenate([(np.swapaxes(D[a], 1, 2) @ D[b]).reshape(-1, 9) for a, b in pairs] + [np.ones((n, 1))], 1)
                    M = par @ np.linalg.inv(pb) @ self.bind[i]
                    M[:, :3, :3] = D[base] @ _turn((X @ rule).reshape(-1, 3, 3)) @ self.bind[i][:3, :3]
                elif i in self.fingers:
                    M = par @ np.linalg.inv(pb) @ self.bind[i]
                    M[:, :3, :3] = self._finger(i, w, turn_of(N[bones[i].name[:2] + 'hand'])) @ self.bind[i][:3, :3]
                elif i in self.jointed:
                    j, Q, hand = self.jointed[i]
                    M = par @ np.linalg.inv(pb) @ self.bind[i]
                    if hand is not None:                         # the knuckle stays on the palm, whatever 012's one finger bone does
                        h = self.palm[hand][1]
                        M[:, :3, 3] = (out[:, h] @ np.linalg.inv(self.bind[h]) @ self.bind[i])[:, :3, 3]
                    out[:, i] = M
                    M[:, :3, :3] = self._round(w, out, i, w[:, j, :3, :3] @ self.rest[j][:3, :3].T @ Q.T) @ self.bind[i][:3, :3]
                elif i in items:                                 # what NT moves on a bone of its own (Kuja's orbs)
                    M = np.tile(self.bind[i], (n, 1, 1))
                    M[:, :3, 3] = w[:, items[i], :3, 3] * self.k
                    M[np.linalg.norm(w[:, items[i], :3, 3] - w[:, self.hips, :3, 3], axis=1) * self.k < 0.35, 1, 3] -= 10.0   # (NT hides them in his body)
                elif i in wings:
                    M = par @ np.linalg.inv(pb) @ self.bind[i]
                    chest = out[:, N['chest'], :3, :3] @ self.bind[N['chest']][:3, :3].T
                    rest, chain = wings[i]
                    D = self._chain(w, chain)
                    R = (chest if D is None else D) @ rest
                    tip = next((c for c, b in enumerate(bones) if b.parent == i), None)
                    d0 = self.bind[tip][:3, 3] - self.bind[i][:3, 3] if tip is not None else self.bind[i][:3, 0]
                    want = R @ (d0 / np.linalg.norm(d0))
                    M[:, :3, :3] = (R if D is not None else np.stack([F._rot3(a, b) @ r for a, b, r in zip(want, lag(want), R)])) @ self.bind[i][:3, :3]
                elif i in strands:                             # long side strands: from the head, hanging down
                    h = N['head']
                    D = self._chain(w, self._strand(strands[i]))
                    M = out[:, h] @ np.linalg.inv(self.bind[h]) @ self.bind[i]
                    chest = out[:, N['chest'], :3, :3] @ self.bind[N['chest']][:3, :3].T
                    hang = lag(np.tile([0, -1.0, 0], (n, 1)) + 0.25 * chest[:, :, 2])
                    turn = chest @ self.bind[i][:3, :3]
                    M[:, :3, :3] = np.stack([F._rot3(t[:, 0], d) @ t for t, d in zip(turn, hang)]) if D is None else D @ self.bind[i][:3, :3]
                elif i in rides:
                    a, b, nt = rides[i]                          # half with 012's bone a, half with b turned as NT's `nt` is
                    a, b, j = N[a], N[b], self.idx[nt]
                    A = out[:, a] @ np.linalg.inv(self.bind[a]) @ self.bind[i]
                    D = w[:, j, :3, :3] @ self.rest[j][:3, :3].T @ self.map[b][1].T
                    M = A.copy()
                    M[:, :3, 3] = (A[:, :3, 3] + out[:, b, :3, 3] + D @ (self.bind[i][:3, 3] - self.bind[b][:3, 3])) / 2
                    M[:, :3, :3] = _between(A[:, :3, :3] @ self.bind[i][:3, :3].T, D, 0.5) @ self.bind[i][:3, :3]
                elif i in tail:
                    M = par @ np.linalg.inv(pb) @ self.bind[i]
                    before = _turn(M[:, :3, :3] @ self.bind[i][:3, :3].T)
                    own, want, at = tail[i]
                    if i == self.strand[0][0]:
                        start = M[:, :3, 3].copy()
                    M[:, :3, 3] = start + at
                    M[:, :3, :3] = np.stack([F._rot3(a @ own, b) @ a for a, b in zip(before, want)]) @ self.bind[i][:3, :3]
                elif gone is not None and bones[i].name == self.recipe['left'][0]:
                    M = np.tile(self.bind[i], (n, 1, 1))
                    M[:, :3, 3] += w[gone - 1, self.hips, :3, 3] * self.k * [1, 0, 1]
                    self.parts += [(0, self.recipe['left'][1], False), (0, self.recipe['left'][2], True), (gone, self.recipe['left'][1], True)]
                elif bones[i].name in self.weapons:
                    hand = self.idx[WEAPONS[bones[i].name[:5]][1]]
                    turn, shift = self.weapons[bones[i].name][:2]
                    M = np.zeros((n, 4, 4))
                    M[:, 3, 3] = 1
                    more, at = self._grip(w, out, bones[i].name)
                    M[:, :3, :3] = more @ self._place(w, out, bones[i].name)[0][:, :3, :3] @ turn.T
                    M[:, :3, 3] = at - M[:, :3, :3] @ shift
                    if joined.any() and bones[i].name == 'r_wep':    # the joined one is an item of its own in NT, 012 has it on this bone
                        j = self.idx[self.recipe['joined'][0]]
                        turn, shift = self.weapons['joined'][:2]
                        J = w[:, j, :3, :3] @ turn.T
                        M[joined, :3, :3] = J[joined]
                        M[joined, :3, 3] = (par[:, :3, 3] + (w[:, j, :3, 3] - w[:, hand, :3, 3]) * self.k - J @ shift)[joined]
                    M[w[:, self.hips, 1, 3] < -300, 1, 3] -= 10.0    # NT took the fighter away under the ground: Exdeath's sword stayed in the air
                    if bones[i].name in self.hung:
                        M[self.hung[bones[i].name] < 0, 1, 3] -= 10.0
                elif self.track is not None and bones[i].name in self.track:
                    M = self.track[bones[i].name][:n]
                    if hand := (self.recipe.get('summon') or {}).get('hand'):      # what he holds goes with this body's hand (012's Bartz has it 17 cm lower), less the farther it flies
                        q = self.idx[WEAPONS[hand][1]]
                        j, point = self.palm[q][1:]
                        palm = w[:, self.palm[q][0]][..., :3, 3].mean(1) * self.k
                        M = M.copy()
                        by = 1 - np.clip((np.linalg.norm(M[:, :3, 3] - palm, axis=1) - 0.2) / 1.0, 0, 1)
                        M[:, :3, 3] += by[:, None] * ((out[:, j] @ point)[:, :3] - palm)
                elif bones[i].name in WEAPONS:
                    M = par @ _undo(idle[bones[i].parent]) @ idle[i]
                else:
                    M = par @ (_undo(idle[bones[i].parent]) @ idle[i] if bones[i].parent >= 0 else idle[i])
                    if i in tops:
                        M = par @ np.linalg.inv(pb) @ self.bind[i]
                    elif i in anchors:
                        D = out[:, N['chest'], :3, :3] @ idle[N['chest']][:3, :3].T
                        M[:, :3, :3] = _facing(D) @ idle[i][:3, :3]
                    elif i in hang:                            # (012 pins the capes of some in their scenes: those follow these keys)
                        M[:, :3, :3] = _between(*(out[:, b, :3, :3] @ idle[b][:3, :3].T for b in (N['chest'], hips)), hang[i]) @ idle[i][:3, :3]
                out[:, i] = M
                loc[:, i] = _undo(par) @ M
        after = {int(c) for c in np.cumsum(self.shots or lengths)[:-1]} | {int(c) for c in np.cumsum(lengths)[:-1]}
        self._cape(out, loc, idle, hips, after)
        self._braid(out, loc, after)
        self._dress(out, loc, hips, after)
        self.seen = [np.stack([m[:, b] @ p for b, p in x], 1)[..., :3] * k for m, x, k in (
            (w, [x[:2] for x in self.points], self.k), (out, [x[2:] for x in self.points], 1.0))]
        keep = ({b.bone for b in like.bindings} | set(self.map) | set(self.helpers) | set(self.fingers) | set(self.jointed) | set(items) | set(rides) | set(tail) | set(self.cape) | tops | {N['root']} | {N[x] for x in (*WEAPONS, *self.weapons, *(self.recipe.get('left') or [])[:1]) if x in N}) - {N.get('camera_include'), N.get('trans_include')}
        if self.track is not None:
            keep |= {N[x] for x in self.track}
        src, times = cuts(self.shots or lengths, n)
        if end is None:
            end = float(n - 1)
        src, times = np.append(src[times < end], min(n - 1, int(end))), np.append(times[times < end], end)
        loc = loc[src]
        step = N['trans_include'] if N.get('trans_include') in {b.bone for b in like.bindings} else None
        if step is not None:                                     # the game walks the fighter along it, the body stays where NT has it
            away = self.away(like, times)
            for i, b in enumerate(bones):
                if b.parent < 0:
                    loc[:, i] = away @ loc[:, i]
        size = np.linalg.norm(loc[:, :, :3, :3], axis=2)
        tracks = {}
        for i in sorted(b for b in keep if b < len(bones)):      # (Kuja binds a bone number no model has)
            R = loc[:, i, :3, :3] / np.maximum(size[:, i, None, :], 1e-6)
            R[np.any(size[:, i] < 1e-6, axis=1)] = np.eye(3)
            tracks[i] = loc[:, i, :3, 3], quats(R), size[:, i]
        header = _header(name)
        m = build_motion(name, times, tracks, 30.0, like.extra, header, float(loop), end, tol_t=5e-5, tol_r=1e-4, tol_s=1e-3)
        fine(m)
        for b in like.bindings:
            if b.bone == step:
                m.bindings.append(Binding(step, b.command, b.index, len(m.fcurves)))
                m.fcurves.append(replace(like.fcurves[b.fcurve], name='fcurve-%d' % len(m.fcurves)))
        m.bindings.sort(key=lambda b: b.bone)
        return m

    def away(self, like, times):
        """what takes the step the game has made in `like` back: (n, 4, 4) for the times, in frames"""
        walk = motion.poses(self.ch, like, np.minimum(times, like.frame_end))[:, self.names['trans_include']]
        return np.linalg.inv(walk) @ walk[:1]


def _facing(D):
    """only the way the turns (n, 3, 3) face, upright"""
    from scipy.spatial.transform import Rotation
    return Rotation.from_rotvec(twist(D, np.array([0, 1.0, 0]))[:, None] * [0, 1.0, 0]).as_matrix()


def _between(A, B, x):
    """turns (n, 3, 3) a part x of the way from A to B"""
    from scipy.spatial.transform import Rotation
    return A @ Rotation.from_rotvec(x * Rotation.from_matrix(np.swapaxes(A, 1, 2) @ B).as_rotvec()).as_matrix()


def _calm(v):
    from scipy.ndimage import gaussian_filter1d, maximum_filter1d
    return gaussian_filter1d(maximum_filter1d(v, 5, mode='nearest'), 1.5, mode='nearest')


def flesh(models, sk, recipe):
    """{NT hand: its own skin at rest (n, 3), cm; finger bone: how thick its skin is round it, in 012's metres; ('tip', a finger's
    last bone): from it to the fingertip, cm (the joints' spacing says nothing of it); 'body': all of it, cm: (points, triangles, the bone each point
    goes with most, its part, is it NT's cloth)}: what a held shaft and the cape have to keep clear of"""
    ren = recipe['renames']
    idx = {ren.get(b.name, b.name): i for i, b in enumerate(sk.bones)}
    fingers = {i for g in ((recipe.get('fingers') or {}).get('RightHand') or {}).values() for b in g for n in (b, b - 1) if (i := idx.get('bone_%d' % n)) is not None}
    skin = {i: [] for i in fingers | {idx['LeftHand'], idx['RightHand']}}
    for m in models:
        for s in m.submeshes:
            if s.lod == 0 and len(s.triangles):
                for i in skin:
                    on = ((s.joints == i) * s.weights).sum(1) > 0.6
                    skin[i].append(s.positions[on])
    out, body, n = {}, [], 0
    for k, m in enumerate(models):
        for s in m.submeshes:
            if s.lod == 0 and len(s.triangles) and 100 * k + s.index not in recipe['drop']:
                on = s.joints[np.arange(len(s.joints)), s.weights.argmax(1)]
                while (over := on >= len(sk.bones)).any():       # (a cloth's own bones: what they hang from)
                    on = np.where(over, np.array([m.skeleton.bones[j].parent for j in on]), on)
                body.append((s.positions, np.asarray(s.triangles) + n, np.maximum(on, 0), np.full(len(on), len(body)), np.full(len(on), s.cloth == 1)))
                n += len(s.positions)
    if body:
        out['body'] = tuple(np.concatenate(x) for x in zip(*body))
    for i, P in skin.items():
        P = np.concatenate(P) if P else np.zeros((0, 3))
        if len(P) < 12:
            continue
        if i not in fingers:
            out[i] = P[np.random.default_rng(0).permutation(len(P))[:600]]
            continue
        a = sk.bones[i].abs_pos
        kid = next((b.abs_pos for b in sk.bones if b.parent == i), None)
        v = P - a
        d = v.mean(0) if kid is None else kid - a
        d = d / np.linalg.norm(d)
        if kid is None:
            out['tip', i] = d * np.percentile(v @ d, 95)
        out[i] = float(np.median(np.linalg.norm(v - np.outer(v @ d, d), axis=1))) / 100.0
    return out


def thickness(P, a, b, step=2.0):
    """a weapon's shape along the line from a to b, from points all over its surface (cm, its bone's space): (places, middles, radii; 0 where it is no handle)"""
    d = (b - a) / np.linalg.norm(b - a)
    s = (P - a) @ d
    at, mid, r = np.arange(s.min(), s.max(), step), [], []
    for x in at:
        q = P[abs(s - x) < step]
        if len(q) < 8:
            mid.append(a + d * x)
            r.append(0.0)
            continue
        f = q - a - np.outer((q - a) @ d, d)
        c = (f.max(0) + f.min(0)) / 2
        size = np.percentile(np.linalg.norm(f - c, axis=1), 80)
        mid.append(a + d * x + c)
        r.append(size if size < 3.5 else 0.0)
    return at, np.array(mid), np.array(r)


def twist(R, axis):
    """how far rotations (n, 3, 3) turn about the unit vector `axis`, -pi to pi"""
    v = np.stack([R[:, 2, 1] - R[:, 1, 2], R[:, 0, 2] - R[:, 2, 0], R[:, 1, 0] - R[:, 0, 1]], 1) @ axis      # 2 sin(a) (axis . n)
    w = 1 + np.trace(R, axis1=1, axis2=2)                                                                  # 2 (1 + cos(a))
    return (2 * np.arctan2(v, w) + np.pi) % (2 * np.pi) - np.pi


def _header(name):
    raw = name.encode('latin1') + b'\0'
    raw += b'\0' * (-len(raw) % 4)
    return struct.pack('<II', 16 + len(raw), 16 + len(raw)) + raw


def feather_bones(objx, motion_index):
    """the bones 012's motion sheds feathers from (event 0x072C: Ultimecia, Sephiroth), the ones only for EX Mode left out"""
    import json
    import os
    import tempfile
    import charmod_objx
    with tempfile.TemporaryDirectory() as d:
        charmod_objx.unpack(objx, d)
        path = os.path.join(d, 'timelines', '%03d.json' % motion_index)
        if not os.path.exists(path):
            return []
        with open(path) as f:
            events = json.load(f)['ranged']
    return sorted({b for e in events if e['op'] == 'feathers' and not e['args'][4] for b in e['args'][:4] if b < 1000})


def feathers(ch, m, bones, at, every=1.0, still=0.5):
    """[(tick, bone)]: NT has no feathers here and 012's are timed to 012's motion, so each bone loses one for `every` metre it sweeps (its tip,
    0.3 m out; slower than `still` m/s does not count, nor the jump at a cut)"""
    t = np.arange(int(m.frame_end) + 1)
    w, out = motion.poses(ch, m, t.astype(float)), []
    for k, b in enumerate(bones):
        way = np.linalg.norm(np.diff(w[:, b, :3, 3] + 0.3 * w[:, b, :3, 0], axis=0), axis=1)
        way[way * 30 < still] = 0
        way[[c - 1 for c in at if c <= len(way)]] = 0
        steps = np.floor(np.cumsum(way) / every + k / len(bones))       # (the bones take turns)
        out += [(2.0 * (i + 1), b) for i in np.nonzero(np.diff(steps, prepend=np.floor(k / len(bones))) > 0)[0]]
    return sorted(out)


def shot_table(shots, shed=(), parts=(), cut=(), held=()):
    """{script: (eye, rotation, field of view, look-at, cuts)}, the intro's feathers, the parts drawn [(script, tick, bone, shown)],
    where the pose jumps [(script, tick)], the bones the springs leave to the motion
    -> p_<code>.shots (NtShots in runtime/nt_scenes.h)"""
    out = [b'NTSH', struct.pack('<I', len(shots))]
    for script, (eye, R, fov, look, at) in sorted(shots.items()):
        new = np.isin(np.arange(len(eye)), at)
        out += [struct.pack('<II', script, len(eye)), np.c_[eye, look, R[:, :, 1], fov, new].astype('<f4').tobytes()]
    if shed:
        out += [b'FEAT', struct.pack('<I', len(shed)), *(struct.pack('<fI', t, b) for t, b in shed)]
    if parts:
        out += [b'PART', struct.pack('<I', len(parts)), *(struct.pack('<IfII', *x) for x in parts)]
    if cut:
        out += [b'CUTS', struct.pack('<I', len(cut)), *(struct.pack('<If', *x) for x in cut)]
    if held:
        out += [b'HELD', struct.pack('<%dI' % (len(held) + 1), len(held), *held)]
    return b''.join(out)


def script_motions(objx):
    """objx section 7: {script: motion index}"""
    from dfx.objx import Arc
    d = Arc.from_bytes(objx).get(type=7).data
    n, = struct.unpack_from('<I', d, 4)
    return {s: m for s, m, _ in (struct.unpack_from('<HHI', d, 8 + 8 * i) for i in range(n))}


def hangs(data):
    """an Event_<scene>.bin -> {item it shows ('w_two100_01', a costume's too): the NT bone it hangs on, None for a clip of its own}. NT shows no other there.
    A record: its name and its model's file (32 bytes each), i32 number, i32, i32 bone (0xFFFF: its own clip), then when it is there"""
    out = {}
    for m in re.finditer(rb'(w_[a-z]{3}\d{3}_\d+)[a-z0-9_]*\0', data):
        x = m.start()
        if x % 16 == 0 and len(data) >= x + 80 and data[x + 32:x + 32 + len(m[0])] == m[0]:
            bone, = struct.unpack_from('<i', data, x + 72)
            out[m[1].decode()] = None if bone == 0xFFFF else bone
    return out


def hung(recipe, items, parts, bones):
    """items: {'r_wep': the item in its 012 part}, parts: [(hangs() of a part of a scene, its frames)], bones: {NT's number: index}
    -> {'r_wep': the index of the NT bone it hangs on in each frame, -1 where the scene has it not}"""
    stem = lambda path: re.match(r'item/(w_[a-z]{3}\d{3}_\d+)', path)[1]
    w = recipe.get('weapons') or {}
    own = {stem(p) for p in w.get('items', {}).values()} - {stem(recipe[k]['path']) for k in ('item', 'summon') if recipe.get(k)}
    out = {b: [] for b in items}
    for there, n in parts:
        there = {w.get('scene_as', {}).get(x, x): j for x, j in there.items()}
        other = own & set(there) and not set(items.values()) & set(there)     # the scene of another form of his (Cecil's defeat is the Dark Knight's): what he has here
        for b, x in items.items():
            j = there.get(x, -1) if not other else None if b in WEAPONS else -1
            hand = 22 if b[0] == 'r' else 21
            out[b] += [-1 if j == -1 else bones[hand if j is None or b in WEAPONS and j in (21, 22) else j]] * n
    return {b: np.array(x) for b, x in out.items()}


def item_track(nt, recipe, k, code, script, got, cams):
    """NT's way of the recipe's `item` (Tidus's ball) through a scene: {its bone: (n, 4, 4)}, its size 0 from frame `until` on; None where it isn't in the scene"""
    from .build import gmpk_split
    it = recipe['item']
    if script != it['script']:
        return None
    sk = g1m.Skeleton.from_g1m(next(b for t, b in gmpk_split(nt.read(it['path'])) if t == 'g1m'))
    ids, out = {int(b.name[5:]) for b in sk.bones} - {0}, []
    left = [c for g in got for c in pack(nt.read('rtm/p_%s_%s/Event_p_%s_%s_Motion.motpack' % (code, g[2], code, g[2]))) if set(c.bones) == ids]
    for c in cams:
        x = next(x for x in left if x.frames == c.frames)
        left = left[left.index(x) + 1:]
        out.append(nt_worlds(sk, x, c.frames)[:, -2] @ np.linalg.inv(sk.bones[-2].matrix()))      # (the last one is its tip, bone_100)
    M = np.concatenate(out)
    M[:, :3, 3] *= k
    M[it.get('until', len(M)):, :3, :3] = 0
    return {ITEM: M}


def add_item(body, mesh, k):
    """the recipe's `item` as a part of its own in every section of the model, on a new bone whose size at rest is 0: only a motion that has
    the bone shows it. (012 has the ball as an effect, which would have to be started in the game's own state)"""
    import copy
    import charmod_gmo as Gm
    from dfx.chunks import BONE, PART, Chunk
    from dfx.gmo import make_ref
    from .body import Character, write_parts
    from .mesh import to_world
    for sec in range(Gm.mesh_sections(body)):
        ch = Character.load(Gm.swap_section(body, sec))
        if any(b.name == ITEM for b in ch.bones):
            return body
        model, n, p = ch.mesh_model, len(ch.bones), len(ch.parts)
        like = next(i for i, b in enumerate(ch.bones) if b.name == 'wep0')
        at = np.linalg.inv(motion.bind_rest(ch))[next(i for i, b in enumerate(ch.bones) if b.name == 'hip')][:3, 3]     # (in the model's range)
        bone, part = copy.deepcopy(model.find(BONE)[like]), copy.deepcopy(model.find(PART)[ch.bones[like].draw_part])
        bone.name = part.name = ITEM
        off = np.eye(4)
        off[3, :3] = -at
        new = {0x8048: struct.pack('<3f', 0, 0, 0), 0x804D: struct.pack('<3f', 0, 0, 0), 0x804E: struct.pack('<I', make_ref(PART, p)),
               0x8044: struct.pack('<2I', 1, make_ref(BONE, n)), 0x8045: struct.pack('<I16f', 1, *off.ravel())}
        rest = [c for c in bone.children if c.type not in (*new, 0x804B)]
        bone.children = rest + [Chunk(t, payload=v) for t, v in new.items()]
        kids = model.children
        for kind, c in ((BONE, bone), (PART, part)):
            kids.insert(max(i for i, x in enumerate(kids) if x.type == kind) + 1, c)
        one = copy.copy(mesh)
        one.co, one.weights = mesh.co * k + to_world(at), [{ITEM: 1.0}] * len(mesh.co)
        body = Gm.swap_section(write_parts(ch.gmo.to_bytes(), {p: one}, ITEM, world=True), sec)
    ch = Character.load(body)
    if ch.anim_model is not ch.mesh_model:                   # the motions are in a model of their own, with bones of its own: it gets the bone too
        kids = ch.anim_model.children
        bone = copy.deepcopy(next(c for c in ch.mesh_model.find(BONE) if c.name == ITEM))
        bone.children = [c for c in bone.children if c.type not in (0x8044, 0x8045, 0x804E)]
        kids.insert(max(i for i, x in enumerate(kids) if x.type == BONE) + 1, bone)
        body = ch.gmo.to_bytes()
    return body


def convert(nt, code, recipe, sk, body, objx, rig, hand_points, weapons=None, log=print, rest=None, summon=None, skin=None, costume=None):
    """-> (NT motions for a body built from `recipe` on `code`'s 012 skeleton, the camera rig with NT's shots or None, the intro's camera,
    {script: [(NT event, its frames)]})"""
    from .body import Character
    from dfx import spring
    from dfx.motion_encode import build_motion
    from dfx.retarget import with_motions
    ch, cam = Character.load(body), Character.load(rig)
    r = Retarget(sk, recipe, ch, hand_points, weapons, rest, skin)
    r.costume = costume
    r.springs = [struct.unpack_from('<h', x)[0] for x in spring.parse(spring.arc_entry(objx))['records']]
    m = re.match(r'character/p_([a-z]+\d+)_', recipe['package']).group(1)
    alias = {'for101': ('for101', 'for100')}.get(m, (m,))    # (Cecil: the Paladin's events, the Dark Knight's where he has none)
    pick, done, shot, drawn, views, shed, parts, heard, jump = script_motions(objx), [], {}, {}, [], [], [], {}, []
    eye_bone = next(i for i, b in enumerate(cam.bones) if b.name == 'camera_include')

    def view(name, sizes, shown, loop, tol):
        like = next(x for x in cam.motions if x.name == name)
        src, times = cuts(sizes, sum(sizes))
        eye, R, fov = (v[src] for v in shown)
        S = np.ones((len(eye), 3))
        S[:, 2] = fov
        shot[name] = fine(build_motion(name, times, {eye_bone: (eye, quats(R), S)}, 30.0, like.extra, like.header,
                                       float(loop), float(times[-1]), tol_t=2 * tol, tol_r=tol, tol_s=1e-2))

    def part(events):
        """the version of a scene's part that shows the fighter best (the first of equals) -> its camera and body clips"""
        best = None
        for a in alias:
            for e in events:
                n = '%sp_%s_%s' % ('' if e.isdigit() else 'charaselect_', a, e)
                path = 'rtm/%s/Event_%s_Motion.motpack' % (n, n)
                c, b = shots(pack(nt.read(path))) if path in nt.by_path else ([], [])
                if c and (len(events) == 1 or 70 <= sum(x.frames for x in c) <= 115):
                    s = round(in_view(sk, r.idx['Head'], c, b), 1)
                    if best is None or s > best[0]:
                        best = (s, c, b, e, n)
            if best:
                return best[1:]
        return None
    for script, events in {**EVENTS, **recipe.get('scene_events', {})}.items():
        if script not in pick or pick[script] >= len(ch.motions):
            continue
        got = [part(p) for p in events]
        if None in got:
            log('scenes: no NT event %s' % (events,))
            continue
        cams, bodies = (sum((g[k] for g in got), []) for k in (0, 1))
        heard[script] = [(g[3], sum(c.frames for c in g[0])) for g in got]
        log('scenes: %d = %s, %d frames' % (script, '+'.join(g[2] for g in got), sum(c.frames for c in cams)))
        like = ch.motions[pick[script]]
        opening = script in (INTRO, VERSUS)
        r.shots = lengths_of(cams)
        loop = 0 if opening else sum(r.shots[:-1])
        r.track = summon.track(script, [(g[2], sum(c.frames for c in g[0])) for g in got], r.k, sk) if summon else item_track(nt, recipe, r.k, m, script, got, cams) if ITEM in r.names else None
        r.hung = hung(recipe, (weapons or {}).get('items', {}), [(hangs(nt.read('rtm/%s/Event_%s.bin' % (g[3], g[3]))), sum(c.frames for c in g[0])) for g in got],
                      {int(b.name[5:]): i for i, b in enumerate(sk.bones)})
        done.append(r.body(PREFIX + like.name, bodies, [c.frames for c in cams], loop, like,
                           like.frame_end if script == VERSUS else None))
        jump += [(script, 2.0 * int(f)) for f in np.cumsum(r.shots)[:-1]]
        parts += [(script, 2.0 * f, r.names[p], shown) for f, p, shown in r.parts if p in r.names]
        if opening:
            eye, R, fov, look = r.camera(cams)
            M = r.away(like, np.arange(len(eye))) if 'trans_include' in r.names else np.tile(np.eye(4), (len(eye), 1, 1))
            move = lambda v: np.einsum('nij,nj->ni', M[:, :3, :3], v) + M[:, :3, 3]
            drawn[script] = move(eye), M[:, :3, :3] @ R, fov, move(look), np.cumsum(r.shots)[:-1]
            if script == INTRO:
                shed = feathers(ch, done[-1], feather_bones(objx, pick[script]), drawn[script][-1])
        else:
            shown, sizes = r.camera(cams)[:3], r.shots
            if stay := recipe.get('camera_stays', {}).get(script):
                shown = r.stay(shown, *stay)
                sizes = np.diff(sorted({0, *np.cumsum(sizes), stay[0], stay[1]})).tolist()     # (cuts there)
            views.append((CAMERAS[script], sizes, shown, loop))
    new = None
    for tol in (1e-4, 2e-4, 4e-4, 8e-4, 1e-3):                 # as fine as fits: the runtime puts it in the place of 012's
        for v in views:
            view(*v, tol)
        new = with_motions(cam, [shot.get(x.name, x) for x in cam.motions]) if shot else None
        if new is None or len(new) <= len(rig):
            break
    if new is not None and len(new) > len(rig):
        log('scenes: the camera rig is too big (%d > %d bytes): 012 keeps its scenes' % (len(new), len(rig)))
        return [], None, b'', {}
    log('scenes: %d motions, camera rig %d of %d bytes (keys within %g)' % (len(done), len(new or b''), len(rig), tol))
    return done, new, shot_table(drawn, shed, parts, jump, [i for i in r.cape if not joints.ours(ch.bones[i].name)]), heard


def add_to(body, motions):
    """a GMO with the motions after its own (those of an earlier run taken out)"""
    from .body import Character
    from dfx.retarget import with_motions
    ch = Character.load(body)
    return with_motions(ch, [x for x in ch.motions if not x.name.startswith(PREFIX)] + motions)


def original(body, built, item=None, k=None, fingers=None, summon=None):
    """012's own model `body` with the NT motions of the `built` one (same bones in the same order), the recipe's item, the finger joints and
    the summon's bones (Valefor is drawn with NT's models only: it would triple what an online match sends)"""
    from .body import Character
    if item is not None:
        body = add_item(body, item, k)
    body = joints.add(body, fingers, False)
    if summon is not None:
        body = summon.add(body, k, summon.light)
    ours, nt = Character.load(body), Character.load(built)
    if [b.name for b in ours.bones] != [b.name for b in nt.bones]:
        raise ValueError('the original model has other bones than the converted one')
    return add_to(body, [x for x in nt.motions if x.name.startswith(PREFIX)])


def share(folder, code, disc, version):
    """<folder>/install/obj/p_<code>.share: what the game sends to the players of an online match who have no NT scenes for this fighter
    (runtime/scene_net.cpp scene_share_open; the names of the motions it takes: skin_model.cpp scene_motion). Only NT's part: each file is a delta (netpack.py) against the disc's own, which every player has,
    and a second costume also against the first. "NTS1", u16 version, u16 intro frames, u8 count, then count times
    u8 kind (a costume's digit, 'r' the camera rig, 's' the shots), u32 size, u32 delta size, the delta"""
    import os
    import charmod
    import netpack
    d, obj, own = charmod.Disc(disc), os.path.join(folder, 'install', 'obj'), os.path.join(folder, 'scenes', 'obj')
    read = lambda *p: open(os.path.join(*p), 'rb').read()
    shots = read(obj, 'p_%s.shots' % code)
    if struct.unpack_from('<II', shots, 4)[1] != INTRO:
        raise ValueError('the shots do not begin with the intro')
    parts, first = [], b''
    for name in sorted(os.listdir(own)):
        data = read(own, name)
        parts.append((re.fullmatch(r'p_%s_(\d)p\.gmo' % code, name).group(1), data, bytes(d.read('obj/' + name)) + first))
        first = first or data
    parts += [('r', read(obj, 'p_%s.scenes' % code), bytes(d.read('obj/d_%s.gmo' % code))), ('s', shots, b'')]
    out = b'NTS1' + struct.pack('<HHB', version, struct.unpack_from('<I', shots, 12)[0], len(parts))
    for kind, data, src in parts:
        delta = netpack.encode(src, data)
        out += struct.pack('<cII', kind.encode(), len(data), len(delta)) + delta
    with open(os.path.join(obj, 'p_%s.share' % code), 'wb') as f:
        f.write(out)

"""Capes in NT's scenes, hung as cloth while they are converted. 012 swings a cape on stiff rods with limits that count from the chest: in NT's poses, bowed,
twisted, on the knees, they held it out like a board. Here the cape is one sheet over its chains of bones, fixed at their tops, that falls on the body
and the floor; the bones get its shape as keys and the runtime leaves its springs off them (`HELD` in p_<code>.shots)."""
import re

import numpy as np

CAPE = re.compile(r'mant')
ACROSS, DOWN = 4, 3                                              # the sheet's columns from one chain to the next, its rows per bone
SHEAR, BEND, WIDE = 0.05, 0.01, 0.5                              # how much of a fold comes out in one round (more, and a cape stands up like a shell); how far it may gather sideways
PUSH = 0.0018                                                    # the most a point is moved out of the body in one round (m): more, and the cloth never comes to rest
BACK = 0.3                                                      # up to how far to the front a piece of the skin may face
DEEP, FAST = 0.20, 2.5                                         # how far inside the body still counts as inside; the top speed (m/s)
NEAR = 12                                                       # how many points of the skin make the plane it lies on
SUB, ROUNDS, GAP = 5, 6, 0.08                                   # steps per frame, rounds in each; how far the cape keeps from the skin (m)


def chains(ch, springs):
    """[[bones of one chain of the cape, top to hem]]"""
    N = len(ch.bones)
    own = [i for i in springs if i < N and CAPE.search(ch.bones[i].name)]
    out = []
    for i in own:
        if ch.bones[i].parent not in own:
            c = [i]
            while (k := next((x for x in own if ch.bones[x].parent == c[-1]), None)) is not None:
                c.append(k)
            out.append(c)
    return out


def shape(co, B, W, bind, chain, names, points=6):
    """a built cape's own rest shape, which is not where 012's bones hang (NT models Bartz's blown back by 45 degrees): {a chain's first bone:
    ([points down its middle, evenly], [how far along each of its bones takes over, 0..1], [how much of its own stretch goes with it or the ones below, 0..1])} (capes.py)"""
    out = {}
    for c in chain:
        w = np.stack([(W * (B == b)).sum(1) for b in c], 1)
        on = w.sum(1) > 0.35
        if on.sum() < 20:
            continue
        P, w = co[on], w[on]
        far = np.linalg.norm(P - bind[c[0]][:3, 3], axis=1)
        top, end = np.percentile(far, [2, 98])
        bins = np.linspace(top, end, 9)
        mid = [P[k].mean(0) for lo, hi in zip(bins, bins[1:]) if (k := (far >= lo) & (far <= hi)).sum() > 3]
        if len(mid) < 3:
            continue
        L = np.array([mid[0] - (mid[1] - mid[0]) / 2, *mid, mid[-1] + (mid[-1] - mid[-2]) / 2])
        s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(L, axis=0), axis=1))]
        at = np.interp(far, np.linalg.norm(L - bind[c[0]][:3, 3], axis=1), s) / s[-1]
        own = w.argmax(1)
        joint = [0.0]
        for k in range(1, len(c)):
            u, v = at[own < k], at[own >= k]
            joint.append(max(joint[-1] + 0.08, float((np.percentile(u, 90) + np.percentile(v, 10)) / 2)) if len(u) and len(v) else joint[-1] + (1 - joint[-1]) / (len(c) + 1 - k))
        if joint[-1] < 0.95:
            r = np.linspace(0, s[-1], points)
            out[names[c[0]]] = [[round(float(np.interp(x, s, L[:, k])), 3) for k in range(3)] for x in r], [round(x, 3) for x in joint], \
                [round(float((w[own == k, k:].sum(1) / w[own == k].sum(1)).mean()), 2) if (own == k).any() else 1.0 for k in range(len(c))]
    return out


class Sheet:
    def __init__(self, bind, chain, chest, hip, hold, rest=None):
        """bind: the bones' rest matrices; chain: chains(); hold: {a chain's first bone: the bone its top is fixed to}; rest: {a chain's first bone: shape()'s}"""
        self.over, self.watch = chest, [chest, hip]
        mid, rest = bind[chest][:3, 3], dict(rest or {})
        size = lambda P: np.linalg.norm(np.diff(P, axis=0), axis=1).sum()
        long = np.mean([size(np.array(P)) for P, *_ in rest.values()]) if rest else None
        for c in chain:                                          # one that carries nothing of this cape: straight down its bones
            if c[0] not in rest:
                P = np.array([bind[i][:3, 3] for i in c])
                x = bind[c[-1]][:3, 0] / np.linalg.norm(bind[c[-1]][:3, 0])
                P = np.r_[P, [P[-1] + x * max(0.15, (long or 1.3 * size(P) + 0.1) - size(P))]]
                s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(P, axis=0), axis=1))]
                rest[c[0]] = [[np.interp(r, s, P[:, k]) for k in range(3)] for r in np.linspace(0, s[-1], 6)], s[:-1] / s[-1], [1.0] * len(c)
        turn = lambda c: np.arctan2(bind[c[0]][0, 3], mid[2] - bind[c[0]][2, 3])
        self.chain = sorted(chain, key=turn, reverse=True)
        self.rows = DOWN * max(len(c) for c in self.chain) + 1
        self.at, lines = [], []                                  # each chain's bones, as rows of the sheet
        self.share = [rest[c[0]][2] for c in self.chain]
        for c in self.chain:
            P, joint = np.array(rest[c[0]][0], float), np.array(rest[c[0]][1], float)
            u = np.linspace(0, 1, len(P))
            lines.append(np.stack([np.interp(np.linspace(0, 1, self.rows), u, P[:, k]) for k in range(3)], 1))
            self.at.append(np.r_[joint, 1.0] * (self.rows - 1))
        self.single = len(lines) == 1
        if self.single:                                          # one chain: a strip
            lines = [lines[0] + [d, 0, 0] for d in (0.15, 0, -0.15)]
        L = np.array(lines)
        self.pins = [(hold[(self.chain[0] if self.single else c)[0]], p) for c, p in zip(self.chain * (3 if self.single else 1), L[:, 0])]
        self.pins = [(b, np.linalg.inv(bind[b]) @ np.r_[p, 1]) for b, p in self.pins]
        self.main = np.arange(len(L)) * ACROSS
        self.mix = x = np.arange(self.main[-1] + 1) / ACROSS
        self.rest = X = np.stack([np.stack([np.interp(x, np.arange(len(L)), L[:, r, k]) for k in range(3)], 1) for r in range(self.rows)], 1)      # (columns, rows, 3)
        C, R = X.shape[:2]
        self.pairs, flat = [], X.reshape(-1, 3)
        for dc, dr, soft in ((0, 1, 1.0), (1, 0, 1.0), (1, 1, SHEAR), (1, -1, SHEAR), (0, 2, BEND), (2, 0, BEND)):
            c, r = (v.ravel() for v in np.meshgrid(np.arange(C - dc), np.arange(max(0, -dr), R - max(0, dr)), indexing='ij'))
            k, step = c if dc else r, max(dc, abs(dr))
            for turn_ in range(2):                               # (no point twice in one go)
                a = (c * R + r)[k // step % 2 == turn_]
                if len(a):
                    b = a + dc * R + dr
                    self.pairs.append((a, b, np.linalg.norm(flat[a] - flat[b], axis=1), soft))
        self.far = np.concatenate([np.zeros((C, 1)), np.cumsum(np.linalg.norm(np.diff(X, axis=1), axis=2), axis=1)], 1)
        self.wide = WIDE * np.linalg.norm(X[-1] - X[0], axis=1)
        self.free = np.ones(C * R)
        self.free[::R] = 0
        self.frames0 = self._frames(X)
        self.size = [np.linalg.norm(np.diff([[np.interp(a, np.arange(self.rows), X[self.main[1 if self.single else k]][:, i]) for i in range(3)] for a in at], axis=0), axis=1)
                     for k, at in enumerate(self.at)]            # how long each bone's piece is

    def tops(self, P):
        """the top row with the bones' matrices P (n, bones, 4, 4): (n, columns, 3)"""
        T = np.stack([(P[:, b] @ p)[:, :3] for b, p in self.pins], 1)
        i = np.minimum(self.mix.astype(int), T.shape[1] - 2)
        f = (self.mix - i)[:, None]
        return T[:, i] * (1 - f) + T[:, i + 1] * f

    def _frames(self, X):
        """for each chain: [(its bones' joints, their turn)] on a sheet X (columns, rows, 3)"""
        out = []
        for k, c in enumerate(self.chain):
            m = self.main[1 if self.single else k]
            line, r = X[m], np.arange(self.rows)
            wide = X[min(m + 2, len(X) - 1)] - X[max(m - 2, 0)]
            J = np.stack([np.interp(self.at[k], r, line[:, a]) for a in range(3)], 1)
            W = np.stack([np.interp((self.at[k][1:] + self.at[k][:-1]) / 2, r, wide[:, a]) for a in range(3)], 1)
            x = np.diff(J, axis=0)
            x /= np.linalg.norm(x, axis=1, keepdims=True)
            z = np.cross(x, W)
            z /= np.maximum(np.linalg.norm(z, axis=1, keepdims=True), 1e-9)
            out.append((J[:-1], np.stack([x, np.cross(z, x), z], -1)))
        return out

    def step(self, X, V, top0, top1, skin, dt=1 / 30, calm=5.0):
        """one frame: X, V (points, 3); the top row goes from top0 to top1; skin: (points, normals, KD tree) of the body"""
        h, R = dt / SUB, self.rows
        w = self.free
        S, N, tree = skin
        ground = top1[:, 1].min() > 0                            # (Golbez rises out of the ground, Exdeath sinks into it)
        for u in range(SUB):
            V *= np.exp(-calm * h)
            V[:, 1] -= 9.8 * h
            old = X.copy()
            X = X + V * h * w[:, None]
            X[::R] = top0 + (top1 - top0) * (u + 1) / SUB
            if u % 2 == 0:
                d, near = tree.query(X, k=NEAR)                  # (one plane out of a few: from point to point their own jump about)
                f = 1 / (d + 0.01)
                f = (f / f.sum(1, keepdims=True))[..., None]
                s0, n = (S[near] * f).sum(1), (N[near] * f).sum(1)
                n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
            touch = np.zeros(len(X), bool)
            for _ in range(ROUNDS):
                for a, b, l, soft in self.pairs:
                    v = X[b] - X[a]
                    s = np.sqrt((v * v).sum(1)) + 1e-12
                    wa, wb = w[a], w[b]
                    g = (soft * (s - l) / s / np.maximum(wa + wb, 1e-9))[:, None] * v
                    X[a] += wa[:, None] * g
                    X[b] -= wb[:, None] * g
                G = X.reshape(-1, R, 3)                          # never farther from the top than the cloth is long
                v = G - G[:, :1]
                s = np.linalg.norm(v, axis=2)
                G = G[:, :1] + v * np.minimum(1, self.far / np.maximum(s, 1e-9))[..., None]
                e = G[-1] - G[0]                                 # its edges neither meet nor cross: a narrow one twisted into a rope
                l = G[-1, 0] - G[0, 0]
                l = l / np.linalg.norm(l)
                g = (np.maximum(self.wide - e @ l, 0) * 0.25)[1:, None] * l * np.linspace(-1, 1, len(G))[:, None, None]
                G[:, 1:] += g
                X = G.reshape(-1, 3)
                q = X - s0                                       # out of the body: over the plane of the skin nearest to each point
                deep = (q * n).sum(1)
                aside = np.sqrt(np.maximum((q * q).sum(1) - deep ** 2, 0))
                push = np.where((aside < 0.10) & (deep > -DEEP), np.maximum(self.gap - deep, 0), 0) * w
                push = np.minimum(push, PUSH + 0.3 * np.maximum(-deep, 0))[:, None] * n      # (a body that falls fast goes through it otherwise)
                X = X + push
                old += push                                      # (what brings it out of the body gives it no speed: it swung for ever)
                low = (X[:, 1] < 0.012) & (w > 0) & ground
                X[low, 1] = 0.012
                touch |= push.any(1) | low
            V = (X - old) / h
            V[touch] = 0.6 * (V[touch] - (V[touch] * n[touch]).sum(1)[:, None] * n[touch])
            v = np.linalg.norm(V, axis=1, keepdims=True)
            V *= np.minimum(1, FAST / np.maximum(v, 1e-9))
        return X, V


def body_skin(co, tri, B, W, arm, loose=None, size=0.05):
    """points all over the body for the cape to lie on, with their weights; arm: which of its vertices are an arm's (at rest the hands hide
    the hips); loose: which are a skirt's or the like: (points, normals, bones, weights, loose)"""
    P, N, D = [], [], []
    for t in tri:
        p = co[t]
        q = np.cross(p[1] - p[0], p[2] - p[0])
        a = np.linalg.norm(q)
        if a < 1e-8:
            continue
        m = int(np.clip(np.ceil(np.sqrt(a) / size), 1, 6))
        for i in range(m):
            for j in range(m - i):
                u, v = (i + 1 / 3) / m, (j + 1 / 3) / m
                P.append(p[0] * (1 - u - v) + p[1] * u + p[2] * v)
                N.append(q / a)
                D.append((t, (1 - u - v, u, v)))
    P, N = np.array(P), np.array(N)
    arms = arm[[d[0][0] for d in D]]
    on = outside(P, N, arms)
    on = on[arms[on] | (N[on, 2] < BACK)]                        # not his front: what sinks into him comes out behind, where a cape hangs
    P, N, D = P[on], N[on], [D[i] for i in on]
    idx = np.array([d[0] for d in D])
    bar = np.array([d[1] for d in D])
    return P, N, B[idx].reshape(len(P), -1), (W[idx] * bar[:, :, None]).reshape(len(P), -1), np.zeros(len(P), bool) if loose is None else loose[idx[:, 0]]


def outside(P, N, arm, reach=0.12, near=0.03, cell=0.025):
    """the points of the outermost skin, one per `cell`: not the inner sides of plates nor what lies under them, which would hold the cape in there"""
    from scipy.spatial import cKDTree
    key = np.unique(np.c_[np.floor(P / cell), np.round(N)].astype(int), axis=0, return_index=True)[1]
    clear = np.ones(len(key), bool)
    for part in (arm[key], ~arm[key]):
        Q, n = P[key[part]], N[key[part]]
        if len(Q):
            tree = cKDTree(Q)
            clear[part] = np.all([tree.query(Q + d * n)[0] > near for d in np.arange(2 * near, reach + 1e-9, near)], axis=0)
    return key[clear]


def posed(points, M):
    """body_skin's points and normals with the bones' matrices M (bones, 4, 4; from rest)"""
    P, N, b, w = points[:4]
    T = np.einsum('nk,nkij->nij', w, M[b][:, :, :3])
    n = np.einsum('nij,nj->ni', T[:, :, :3], N)
    return np.einsum('nij,nj->ni', T[:, :, :3], P) + T[:, :, 3], n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)


def leaps(P, bones, far=0.06, turn=8.0):
    """the frames where the pose is another one than just before (at a cut: another clip, or a later part of it)"""
    d = np.linalg.norm(np.diff(P[:, bones][..., :3, 3], axis=0), axis=2).max(1)
    R = np.einsum('nbji,nbjk->nbik', P[:-1][:, bones][..., :3, :3], P[1:][:, bones][..., :3, :3])
    a = np.degrees(np.arccos(np.clip((np.trace(R, axis1=2, axis2=3) - 1) / 2, -1, 1))).max(1)
    return [int(i) + 1 for i in np.flatnonzero((d > far) | (a > turn))]


def hang(sheet, skin, rest, bind, P, L, parents, start, at, still=120, calm=60):
    """P: the bones' matrices (n, bones, 4, 4) of a scene, L their local ones, start(f): the local ones of a standing pose there; at: frames that may be a cut
    -> {bone: (n, 4, 4)} for the cape's bones. After a cut the body comes to its new pose from the standing one first, and the cape to rest on it"""
    from scipy.spatial import cKDTree
    from scipy.spatial.transform import Rotation, Slerp

    def world(l):
        out = np.empty_like(l)
        for i, p in enumerate(parents):
            out[i] = out[p] @ l[i] if p >= 0 else l[i]
        return out

    hip = sheet.watch[1]
    bare = tuple(x[~skin[4]] for x in skin)

    def on(M):                                                   # a skirt goes with the hips: down on his knees it would stand out behind him like a shelf
        p, n = posed(bare if M[hip, 1, 3] < 0.75 * bind[hip][1, 3] else skin, M @ rest)
        return p, n, cKDTree(p)
    n = len(P)
    S, Nn = skin[:2]
    d, i = cKDTree(S).query(sheet.rest.reshape(-1, 3))
    sheet.gap = np.clip(((sheet.rest.reshape(-1, 3) - S[i]) * Nn[i]).sum(1), GAP / 2, GAP)
    sheet.gap = np.where(d > 0.15, GAP, sheet.gap)
    tops = sheet.tops(P)
    out = {b: np.tile(np.eye(4), (n, 1, 1)) for c in sheet.chain for b in c}
    fresh = {0, *(f for f in leaps(P, sheet.watch) if f in at)}
    for f in range(n):
        if f in fresh:
            a, X = start(f), None
            both = [Slerp([0, 1], Rotation.from_matrix(np.stack([_rot(a[b]), _rot(L[f][b])]))) for b in range(len(a))]
            for s in range(still + calm):
                x = min(1.0, s / still)
                x = x * x * (3 - 2 * x)
                l = L[f].copy()
                for b in range(len(a)):
                    l[b, :3, :3] = both[b](x).as_matrix() * np.linalg.norm(L[f][b, :3, :3], axis=0)
                    l[b, :3, 3] = a[b, :3, 3] * (1 - x) + L[f][b, :3, 3] * x
                M = world(l)
                t = sheet.tops(M[None])[0]
                if X is None:                                    # as at rest, behind him
                    c = sheet.over
                    T = M[c] @ np.linalg.inv(bind[c])
                    X = (np.einsum('ij,crj->cri', T[:3, :3], sheet.rest) + T[:3, 3]).reshape(-1, 3)
                    X[::sheet.rows] = t
                    V, t0 = np.zeros_like(X), t
                X, V = sheet.step(X, V, t0, t, on(M))
                t0 = t
        else:
            X, V = sheet.step(X, V, tops[f - 1], tops[f], on(P[f]))
        ground = tops[f][:, 1].min() > 0
        for c, own, size, (J, R), (J0, R0) in zip(sheet.chain, sheet.share, sheet.size, sheet._frames(X.reshape(-1, sheet.rows, 3)), sheet.frames0):
            for k, b in enumerate(c):
                D = R[k] @ R0[k].T
                if k:                                            # what goes with the bone above as well has to be turned that much farther
                    bend = Rotation.from_matrix(D @ up.T)
                    D = (bend ** float(min(1.7, 1 / own[k]))).as_matrix() @ up
                x = D @ R0[k][:, 0]
                y = (0.012 - J[k][1]) / size[k]
                if ground and x[1] < y < 1:                      # the cloth folds up on the floor, a bone would go through it: it lies down
                    flat = x * [1, 0, 1] / max(np.linalg.norm(x[[0, 2]]), 1e-9)
                    D = _arc(x, flat * np.sqrt(1 - min(y, 0) ** 2) + [0, min(y, 0), 0]) @ D
                up = D
                out[b][f, :3, :3] = D @ bind[b][:3, :3]
                out[b][f, :3, 3] = J[k] + D @ (bind[b][:3, 3] - J0[k])
    return out


def _arc(a, b):
    """the shortest turn from the unit vector a to b"""
    from scipy.spatial.transform import Rotation
    v = np.cross(a, b)
    s = np.linalg.norm(v)
    return np.eye(3) if s < 1e-9 else Rotation.from_rotvec(v / s * np.arctan2(s, a @ b)).as_matrix()


def _rot(m):
    r = np.array(m[:3, :3], float)
    s = np.linalg.norm(r, axis=0)
    return np.eye(3) if (s < 1e-6).any() else r / s


def main():
    """python3 -m ntmod.drape DISC MOD_FOLDER... : measures the built models' capes and writes capes.py anew (rows of models not among them stay)"""
    import glob
    import os
    import struct
    import sys
    import charmod
    from dfx import spring
    from . import capes, motion
    disc, rows = charmod.Disc(sys.argv[1]), dict(capes.REST)
    for folder in sys.argv[2:]:
        for path in sorted(glob.glob(os.path.join(folder, 'install', 'obj', 'p_*_[0-9]p.gmo'))):
            name = os.path.basename(path)[2:-4]
            records = spring.parse(spring.arc_entry(bytes(disc.read('obj/p_%s.objx' % name[:-3]))))['records']
            with open(path, 'rb') as f:
                ch, co, _, B, W, _ = motion.load(f.read())
            cape = chains(ch, [struct.unpack_from('<h', x)[0] for x in records])
            got = shape(co, B, W, np.linalg.inv(motion.bind_rest(ch)), cape, [b.name for b in ch.bones])
            print(name, {c[0]: len(c) for c in [[ch.bones[i].name for i in c] for c in cape]}, 'measured', sorted(got))
            rows.pop(name, None)
            if got:
                rows[name] = got
    path = capes.__file__
    with open(path) as f:
        text = f.read().split('REST = {')[0] + 'REST = {\n'
    for n in sorted(rows):
        text += '    %r: {\n%s    },\n' % (n, ''.join('        %r: (%s, %s, %s),\n' % (b, [tuple(p) for p in P], j, own) for b, (P, j, own) in sorted(rows[n].items())))
    with open(path, 'w') as f:
        f.write(text + '}\n')


if __name__ == '__main__':
    main()

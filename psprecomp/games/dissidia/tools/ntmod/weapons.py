import os
"""NT weapons onto a 012 character's weapon slots, saved into the skin (body kept): the Blender add-on's "use this
weapon" (tools_bl._fit_weapon: the model's long axis on the old weapon's, the hand on the model's origin, scaled to the
old weapon's span), without Blender, plus the NT-specific slots (a gun form folded from the sword, a double blade).

Positions here are the rig's armature (GMO) space, like the slots' meshes in Blender.
"""
import math
import re

import numpy as np

from .mesh import Mesh, from_world, to_world


# ---------------------------------------------------------------- the rig's slots

def rig_slots(rig_bytes):
    """{part name: (index, positions (n,3) GMO space, weights [{bone: w}])} for the wepN parts"""
    return rig_parts(rig_bytes, lambda name: re.match(r'^wep\d+$', name or ''))


def rig_parts(rig_bytes, keep):
    """rig_slots for the parts whose name `keep` takes -> ({name: (index, positions, weights)}, Character)"""
    from .body import Character
    ch = Character.load(rig_bytes)
    names = [b.name for b in ch.bones]
    out = {}
    for pi, part in enumerate(ch.parts):
        if not keep(part.name):
            continue
        P, W = [], []
        for mi in range(len(part.meshes)):
            for g in ch.mesh_geometry(pi, mi):
                P.append(g['positions'])
                ids = g['bone_ids']
                if not ids:                                     # no subset: the owner's blend bones (rigid parts)
                    owner = ch.bones[ch.part_owner(pi)]
                    ids = list(owner.blend_bones) or [ch.part_owner(pi)]
                for row in g['weights'] if g['weights'] is not None else np.ones((len(g['positions']), 1)):
                    d = {}
                    for k, x in enumerate(row):
                        if x > 1e-4 and k < len(ids):
                            d[names[ids[k]]] = d.get(names[ids[k]], 0.0) + float(x)
                    W.append(d)
        if P:
            out[part.name] = (pi, np.concatenate(P), W)
    return out, ch


def hand_bone(weights):
    tot = {}
    for w in weights:
        for b, x in w.items():
            tot[b] = tot.get(b, 0.0) + x
    return max(tot, key=tot.get)


def bone_world(ch, name):
    from .body import bind_worlds, normalised
    i = [b.name for b in ch.bones].index(name)
    return normalised(bind_worlds(ch)[i])


# ---------------------------------------------------------------- one weapon model

def nt_weapon(model, picture):
    """g1m.Model of an NT weapon (its whole skeleton) + its colour picture -> Mesh in the model's own space (to_world
    frame, origin = the grip), alpha made on / off, welded"""
    parts = []
    for s in model.submeshes:
        if s.lod != 0 or not len(s.triangles):
            continue
        uv = s.uvs[s.triangles].astype(np.float64).copy()
        uv[..., 1] = 1.0 - uv[..., 1]
        parts.append(Mesh(to_world(s.positions), s.triangles, uv, None, None, None, [None], [False]))
    m = Mesh.join(parts)
    # weld (scanned meshes are unwelded; the add-on's fit removes doubles at 1e-5)
    key = np.round(m.co / 1e-5).astype(np.int64)
    _, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    m.co = m.co[first]
    m.tri = inv.reshape(-1)[m.tri]
    m.weights = [dict() for _ in range(len(m.co))]
    pic = picture.copy()
    pic[..., 3] = np.where(pic[..., 3] >= 128, 255, 0)
    m.images, m.cutout, m.mat = [pic], [True], np.zeros(len(m.tri), np.int64)
    return m


def _pieces(m):
    """each vertex's connected piece of the mesh"""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    e = np.concatenate([m.tri[:, [0, 1]], m.tri[:, [1, 2]]])
    return connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(len(m.co),) * 2), directed=False)[1]


def _pca(P):
    c = P.mean(0)
    w, v = np.linalg.eigh(np.cov((P - c).T))
    order = np.argsort(w)[::-1]
    return c, v[:, order]


def fit_into(P, old_local, own_mask=None, flip=False, length=0.0):
    """tools_bl._fit_weapon (long weapons, grip at the model's origin): model points P -> the holding bone's space"""
    old = old_local
    if own_mask is not None and own_mask.sum() >= 0.5 * len(old):
        old = old[own_mask]
    c_new, ax_new = _pca(P)
    c_old, ax_old = _pca(old)
    a_new = ax_new[:, 0]
    t = (P - c_new) @ a_new; t0, t1 = t.min(), t.max(); L = t1 - t0
    radial = np.linalg.norm((P - c_new) - np.outer(t, a_new), axis=1)
    lo = radial[t < t0 + 0.35 * L].max(initial=0); hi = radial[t > t1 - 0.35 * L].max(initial=0)
    if hi > lo:
        a_new = -a_new
    if flip:
        a_new = -a_new
    far = old[np.argmax(np.linalg.norm(old, axis=1))]
    a_old = far / np.linalg.norm(far)
    side = lambda ax, s_: (lambda v: v / np.linalg.norm(v))(s_ - (s_ @ ax) * ax)
    Rn = np.stack([a_new, side(a_new, ax_new[:, 1]), np.cross(a_new, side(a_new, ax_new[:, 1]))], 1)
    Ro = np.stack([a_old, side(a_old, ax_old[:, 1]), np.cross(a_old, side(a_old, ax_old[:, 1]))], 1)
    # the model's origin (NT's attach point: the grip) on the hand bone's origin (012's: the retail handles run through
    # it). Not the centroids: a wide blade (Odin's, its wing) has its centroid far off the handle, and lining those up
    # left the grip 0.18 beside the hand (the fist closed on the guard, the handle hanging below it)
    L_new = P @ Rn
    n0, n1 = L_new[:, 0].min(), L_new[:, 0].max()
    o = old @ a_old; o0, o1 = o.min(), o.max()
    k = (length if length > 0 else (o1 - o0)) / max(n1 - n0, 1e-6)
    return (L_new * k) @ Ro.T, k


def _rot(axis, ang):
    axis = np.asarray(axis, float) / np.linalg.norm(axis)
    K = np.array([[0, -axis[2], axis[1]], [axis[2], 0, -axis[0]], [-axis[1], axis[0], 0]])
    return np.eye(3) + math.sin(ang) * K + (1 - math.cos(ang)) * K @ K


def chamfer(A, B, n=1500):
    from scipy.spatial import cKDTree
    rs = np.random.default_rng(0)
    A = A[rs.choice(len(A), min(len(A), n), replace=False)]
    B = B[rs.choice(len(B), min(len(B), n), replace=False)]
    return 0.5 * (cKDTree(B).query(A)[0].mean() + cKDTree(A).query(B)[0].mean())


def _rigid(A, B):
    """the turn and shift taking points A onto B: B = A @ R.T + t"""
    a, b = A.mean(0), B.mean(0)
    u, _, v = np.linalg.svd((A - a).T @ (B - b))
    R = v.T @ np.diag([1, 1, np.sign(np.linalg.det(v.T @ u.T))]) @ u.T
    return R, b - R @ a


def _copy_move(A, At, B, Bt):
    """B is a moved copy of (part of) the mesh A: -> R, t (B = A @ R.T + t) and how far B's vertices are from it. Found from
    triangles with the same sides"""
    from scipy.spatial import cKDTree
    sides = lambda P, T: np.stack([np.linalg.norm(P[T[:, i]] - P[T[:, (i + 1) % 3]], axis=1) for i in range(3)], 1)
    sa, sb = sides(A, At), sides(B, Bt)
    best = None
    for q in np.argsort(-sb.min(1))[:12]:                     # its fattest triangles
        for r in range(3):
            err = np.abs(np.roll(sa, -r, 1) - sb[q]).max(1)
            for k in np.argsort(err)[:4]:
                R, t = _rigid(A[np.roll(At[k], -r)], B[Bt[q]])
                for _ in range(3):
                    d, j = cKDTree(A @ R.T + t).query(B)
                    ok = d <= np.percentile(d, 80)
                    R, t = _rigid(A[j[ok]], B[ok])
                d = cKDTree(A @ R.T + t).query(B)[0].mean()
                if best is None or d < best[2]:
                    best = (R, t, float(d))
    return best


class Slots:
    """the rig's weapon slots and what is put in them (armature space meshes on their hand bone)"""

    def __init__(self, rig_bytes):
        self.slots, self.ch = rig_slots(rig_bytes)
        self.new, self.model = {}, {}                          # model: the NT model each was put from (same vertices)

    def old(self, s):
        return self.slots[s][1]

    def hand(self, s, prefer=None):
        w = self.slots[s][2]
        if prefer and any(prefer in d for d in w):
            return prefer
        return hand_bone(w)

    def M(self, bone):
        return bone_world(self.ch, bone)

    def local(self, s, hand):
        M = self.M(hand)
        P = self.old(s)
        return (np.c_[P, np.ones(len(P))] @ np.linalg.inv(M).T)[:, :3]

    def rigid(self, s):
        """the vertices of slot s that go with its bone: not the tassel, which hangs as retail's does and so lies turned against NT's"""
        hand = hand_bone(self.new[s].weights)
        return np.array([w.get(hand, 0) > 0.5 for w in self.new[s].weights])

    def placed(self, s):
        """how the NT model in slot s lies on its bone -> (turn, shift): a point p of the model (NT's axes) is at turn @ p * scale + shift"""
        M, on = np.linalg.inv(self.M(hand_bone(self.new[s].weights))), self.rigid(s)
        co = self.model[s].co[on]
        X = np.linalg.lstsq(np.c_[co, np.ones(len(co))], (np.c_[self.new[s].co[on], np.ones(len(co))] @ M.T)[:, :3], rcond=None)[0]
        u, _, v = np.linalg.svd(X[:3].T)
        return u @ np.diag([1, 1, np.sign(np.linalg.det(u @ v))]) @ v @ to_world(np.eye(3)).T, X[3]

    def long(self, s):
        """the two ends of the NT model in slot s, along its longest side (NT's axes)"""
        co = from_world(self.model[s].co[self.rigid(s)])
        mid = co.mean(0)
        u = np.linalg.svd(co - mid, full_matrices=False)[2][0]
        d = (co - mid) @ u
        return mid + d.min() * u, mid + d.max() * u

    def surface(self, s, n=40000):
        """points all over the NT model in slot s (NT's axes): a shaft has corners at its ends only"""
        tri = np.asarray(self.model[s].tri)
        q = from_world(self.model[s].co)[tri[self.rigid(s)[tri].all(1)]]
        size = np.linalg.norm(np.cross(q[:, 1] - q[:, 0], q[:, 2] - q[:, 0]), axis=1)
        rng = np.random.default_rng(0)
        k, u = rng.choice(len(q), n, p=size / size.sum()), rng.random((n, 2))
        u = np.where(u.sum(1, keepdims=True) > 1, 1 - u, u)
        return q[k, 0] + u[:, :1] * (q[k, 1] - q[k, 0]) + u[:, 1:] * (q[k, 2] - q[k, 0])

    def _held(self, s, bone):
        """the longest piece in s onto `bone` (the shaft in the hand; the plume stays on the bone 012 dangles it from)"""
        m = self.new[s]
        lab = _pieces(m)
        k = max(set(lab.tolist()), key=lambda q: np.ptp(m.co[lab == q], 0).max())
        m.weights = [{bone: 1.0} if q == k else w for q, w in zip(lab, m.weights)]

    def put(self, s, mesh_model, Q_local, hand):
        """mesh (model space) with its vertices replaced by Q_local (hand space) -> slot s, rigid on hand"""
        M = self.M(hand)
        m = mesh_model.copy()
        m.co = (np.c_[Q_local, np.ones(len(Q_local))] @ M.T)[:, :3]
        m.weights = [{hand: 1.0} for _ in range(len(m.co))]
        self.new[s], self.model[s] = m, mesh_model
        return m

    def empty(self, s):
        """one triangle of no size in the hand, as retail's own _w / assist models leave a slot"""
        self.put(s, Mesh(np.zeros((3, 3)), [[0, 1, 2]], np.zeros((1, 3, 2)), None, None, None, [None], [False]), np.zeros((3, 3)), self.hand(s))

    def fit(self, s, model_mesh, log=print, way=None):
        """model into slot s, both ways round and both rolls about the blade: the one nearest the old weapon, or way =
        (end for end, roll 0 / 180) where the shapes cannot tell"""
        hand = self.hand(s)
        own = np.array([w.get(hand, 0) > 0.5 for w in self.slots[s][2]])
        old_local = self.local(s, hand)
        g = self.M(hand)[:3, 3]
        best = None
        ways = [way] if way else [(f, r) for f in (False, True) for r in (0, 180)]
        for flip in sorted({f for f, _ in ways}):
            Q, k = fit_into(model_mesh.co, old_local, own, flip)
            M = self.M(hand)
            P = (np.c_[Q, np.ones(len(Q))] @ M.T)[:, :3]
            far = P[np.argmax(np.linalg.norm(P - g, axis=1))] - g
            for roll in [r for f, r in ways if f == flip]:
                R = _rot(far, math.radians(roll))
                P2 = (P - g) @ R.T + g
                c = chamfer(P2, self.old(s))
                if best is None or c < best[0]:
                    best = (c, flip, roll, P2, k)
        c, flip, roll, P2, k = best
        Q = (np.c_[P2, np.ones(len(P2))] @ np.linalg.inv(self.M(hand)).T)[:, :3]
        log('%s: %d vertices, scale %.4f, flip %d roll %d, match %.4f' % (s, len(Q), k, flip, roll, c))
        return self.put(s, model_mesh, Q, hand)

    def hold(self, s, item, bone, hilt=None, log=print):
        """an NT weapon put whole in the hand: its grip (its origin) on `bone`, its long side along the old weapon in s,
        its tip where the old one's is, the roll nearest the old weapon. `hilt`: a second slot that takes the pieces on
        the other side of the grip (Garland's shaft and plume: 012 has them on a bone of their own; the shaft has no
        vertices between its ends, so fitted by shape and cut at its gaps it was lost, and his hand sat on the guard).
        False: they go (another form of the blade on the same hilt)"""
        g, T = self.M(bone)[:3, 3], self.old(s) - self.M(bone)[:3, 3]
        def along(P):
            a = _pca(P)[1][:, 0]
            t = P @ a
            return a if t.max() > -t.min() else -a
        a, u = along(item.co), along(T)
        k = float((T @ u).max() / (item.co @ a).max())
        v = np.cross(a, u); n = np.linalg.norm(v)
        axis = v / n if n > 1e-6 else np.linalg.svd(a[None])[2][1]
        P = item.co @ _rot(axis, math.atan2(n, a @ u)).T * k
        far = P @ u < 0                                       # past the grip, away from the blade
        c, deg = min((chamfer((P @ _rot(u, math.radians(d)).T)[~far], T), d) for d in range(0, 360, 5))
        P = P @ _rot(u, math.radians(deg)).T + g
        log('%s: held at %s, scale %.4f, roll %d, match %.4f' % (s, bone, k, deg, c))
        def part(slot, tris):
            m = item.copy()
            m.tri, m.uv, m.mat = item.tri[tris], item.uv[tris], item.mat[tris]
            used, inv = np.unique(m.tri, return_inverse=True)
            m.tri = inv.reshape(-1, 3)
            m.co, m.weights = P[used], [{} for _ in used]
            h = self.hand(slot)
            Q = (np.c_[m.co, np.ones(len(m.co))] @ np.linalg.inv(self.M(h)).T)[:, :3]
            self.put(slot, m, Q, h)
            self.model[slot] = m.copy()
            self.model[slot].co = item.co[used]
        if hilt is None:
            return part(s, np.ones(len(item.tri), bool))
        lab = _pieces(item)
        n_ = np.bincount(lab)
        on = (np.bincount(lab, P @ u - g @ u) / n_ < 0)[lab[item.tri[:, 0]]]   # each piece whole, by its middle (the guard's horns reach past the hand)
        assert on.any() and not on.all(), 'hold: the hilt is not a piece of its own'
        log('%s: %d triangles past the grip, %d of the blade in %s' % (hilt or 'left out', on.sum(), (~on).sum(), s))
        part(s, ~on)
        if hilt:
            part(hilt, on)
            self._held(hilt, bone)

    def rod(self, s, hilt, log=print):
        """the hilt's shaft (its longest piece) stretched over the old rod in s, end to end (Garland's chain links)"""
        src, T = self.new[hilt], self.old(s)
        lab = _pieces(src)
        k = max(set(lab.tolist()), key=lambda q: np.ptp(src.co[lab == q], 0).max())
        m = src.copy()
        on = lab[m.tri[:, 0]] == k
        used, inv = np.unique(m.tri[on], return_inverse=True)
        P = src.co[used]
        m.tri, m.uv, m.mat = inv.reshape(-1, 3), m.uv[on], m.mat[on]
        m.co, m.weights = P, [{} for _ in used]
        size = np.maximum(np.ptp(P, 0), 1e-6)
        assert size.argmax() == np.ptp(T, 0).argmax(), 'rod: the shaft and the old rod lie along other axes'
        hand = self.hand(s)
        P = (P - P.min(0)) / size * np.ptp(T, 0) + T.min(0)
        log('%s: the shaft of %s (%d vertices), %.2f long' % (s, hilt, len(used), np.ptp(T, 0).max()))
        return self.put(s, m, (np.c_[P, np.ones(len(P))] @ np.linalg.inv(self.M(hand)).T)[:, :3], hand)

    def copy_slot(self, src, dst, hand):
        """the mesh put in src, as it is, into dst on `hand` (same place in the hand)"""
        m = self.new[src].copy()
        m.weights = [{hand: 1.0} for _ in range(len(m.co))]
        self.new[dst] = m
        return m

    def same(self, dst, src, item=None, log=print):
        """slot dst shows retail's src weapon again (Firion's holstered set): the NT one in src moved as retail's copy lies
        from retail's. `item`: another model on src's grip (his hilt without a blade, in the scabbard on his hip)"""
        R, t, c = _copy_move(self.old(src), self.tris(src), self.old(dst), self.tris(dst))
        if c > 0.02:
            raise ValueError('%s is not a copy of %s (%.3f apart)' % (dst, src, c))
        m, model = self.new[src], self.model[src]
        P = m.co
        if item is not None:                                  # where src's model was put, for the other one
            h = lambda Q: np.c_[Q, np.ones(len(Q))]
            P = h(item.co) @ np.linalg.lstsq(h(model.co), m.co, rcond=None)[0]
            m = item
        hd = self.hand(dst)
        log('%s: %s as retail wears it (%.4f apart)' % (dst, src, c))
        return self.put(dst, m, (np.c_[P @ R.T + t, np.ones(len(P))] @ np.linalg.inv(self.M(hd)).T)[:, :3], hd)

    def tris(self, s):
        """retail's triangles of slot s, in old(s)'s vertices"""
        T, n = [], 0
        for mi in range(len(self.ch.parts[self.slots[s][0]].meshes)):
            for g in self.ch.mesh_geometry(self.slots[s][0], mi):
                T.append(np.asarray(g['tris'], int).reshape(-1, 3) + n); n += len(g['positions'])
        return np.concatenate(T)

    def retail(self, s):
        """retail's own weapon again in slot s, its picture in the lower half of the NT weapon's sheet (build._beside)"""
        pi, P, w = self.slots[s]
        uv = np.concatenate([np.asarray(g['uvs'], float)[np.asarray(g['tris'], int).reshape(-1, 3)]
                             for mi in range(len(self.ch.parts[pi].meshes)) for g in self.ch.mesh_geometry(pi, mi)])
        uv[..., 0] -= np.floor(uv[..., 0].min() + 0.01)            # (Vaan's lie two whole pictures to the right)
        assert uv[..., 1].min() > -0.01 and uv[..., 1].max() < 1.01, '%s tiles its picture (V %.2f..%.2f)' % (s, uv[..., 1].min(), uv[..., 1].max())
        uv = np.stack([uv[..., 0], 0.5 - uv[..., 1] / 2], -1)      # (Mesh: v up)
        img = next(m.images[0] for m in self.new.values())
        self.new[s] = Mesh(P, self.tris(s), uv, None, w, None, [img], [True])

    def like(self, src, dst, log=print):
        """the mesh put in src into dst, moved as retail's dst piece lies from retail's src piece (the same weapon the same way
        round on another bone: Garland's blade in the hand on r_wep and at the end of its chain, on chn5)"""
        mid = lambda P: (P.min(0) + P.max(0)) / 2
        A, B = self.old(src), self.old(dst)
        by = mid(B) - mid(A)
        hd = self.hand(dst)
        m = self.new[src]
        log('%s: like %s, moved %s (sizes %s, %s)' % (dst, src, by.round(2), np.ptp(A, 0).round(2), np.ptp(B, 0).round(2)))
        return self.put(dst, m, (np.c_[m.co + by, np.ones(len(m.co))] @ np.linalg.inv(self.M(hd)).T)[:, :3], hd)

    def gun(self, sword_slot, gun_slot, log=print, search=True, params=(0.44, -190, 0.85, -25)):
        """the gun form: the sword in sword_slot with its blade folded back about a hinge along it, shortened and the
        whole tilted about the grip, the fold picked to match the old gun's shape"""
        from scipy.spatial import cKDTree
        sw = self.new[sword_slot]
        P = sw.co
        hand = self.hand(gun_slot)
        grip = self.M(hand_bone(sw.weights))[:3, 3]
        A = P - P.mean(0)
        ev, evec = np.linalg.eigh(A.T @ A)
        axis = evec[:, 0] * (1 if evec[np.argmax(np.abs(evec[:, 0])), 0] > 0 else -1)   # a fixed sign: reproducible
        along = evec[:, 2] * np.sign(((P - grip) @ evec[:, 2]).max() + ((P - grip) @ evec[:, 2]).min())
        L = ((P - grip) @ along).max()
        target = self.old(gun_slot)
        rs = np.random.default_rng(0)
        T = target[rs.choice(len(target), min(len(target), 1200), replace=False)]
        kt = cKDTree(T)
        sub = rs.choice(len(P), min(len(P), 1200), replace=False)

        def folded(h, deg, sc, tilt=0):
            hinge = grip + along * (h * L)
            Q = P.copy()
            b = (P - grip) @ along > h * L
            rel = P[b] - hinge
            rel = rel - np.outer(rel @ along, along) * (1 - sc)
            Q[b] = rel @ _rot(axis, math.radians(deg)).T + hinge
            if tilt:
                Q = (Q - grip) @ _rot(axis, math.radians(tilt)).T + grip
            return Q

        def score(Q):
            Qs = Q[sub]
            return 0.5 * (kt.query(Qs)[0].mean() + cKDTree(Qs).query(T)[0].mean())
        if search:
            cands = [(score(folded(h, d, sc)), h, d, sc, 0)
                     for h in np.linspace(0.3, 0.75, 10)
                     for d in list(range(-195, -140, 5)) + list(range(145, 200, 5))
                     for sc in (0.3, 0.4, 0.5, 0.6, 0.7, 0.8)]
            c0 = min(cands)
            cands = [c0]
            for h in (c0[1] - 0.05, c0[1], c0[1] + 0.05):
                for d in range(int(c0[2]) - 15, int(c0[2]) + 16, 5):
                    for tilt in range(-30, 31, 5):
                        cands.append((score(folded(h, d, c0[3], tilt)), h, d, c0[3], tilt))
            best = min(cands)
            h, d, sc, tilt = best[1:]
        else:
            h, d, sc, tilt = params
        Q = folded(h, d, sc, tilt)
        log('%s: the gun form: hinge at %.2f of the length, %d deg, blade x%.2f, tilt %d; match %.4f (sword as is %.4f)'
            % (gun_slot, h, d, sc, tilt, score(Q), score(P)))
        m = sw.copy()
        m.co = Q
        m.weights = [{hand: 1.0} for _ in range(len(Q))]
        self.new[gun_slot] = m
        return m

    def fit_best(self, s, items, log=print):
        """the item (of {name: mesh}) whose fit lies nearest the old weapon, fitted into s (after match_length: a fair size)"""
        best = None
        for name, mesh in items.items():
            self.fit(s, mesh, log=lambda *a: None)
            self.match_length(s, log=lambda *a: None)
            c = chamfer(self.new[s].co, self.old(s))
            if best is None or c < best[0]:
                best = (c, name)
        log('%s: best item %s (match %.4f of %d)' % (s, best[1], best[0], len(items)))
        return self.fit(s, items[best[1]], log=log)

    def dangling(self, s):
        """which of slot s's new vertices are on a bone of their own (a tassel, a chain), or None"""
        w = self.new[s].weights; hand = self.hand(s)
        on = np.array([max(x, key=x.get) != hand for x in w])
        return on if on.any() and not on.all() else None

    def match_length(self, s, log=print, skip=None):
        """scaled about its hand so its length (tip to tip) is the old weapon's: same reach as the retail one. skip: the
        vertices of what dangles from it (`dangling`): then without it on both sides"""
        def length(P):   # tip to tip: the farthest point from the middle, then the farthest from that one
            a = P[np.argmax(np.linalg.norm(P - P.mean(0), axis=1))]
            return float(np.linalg.norm(P - a, axis=1).max())
        O, N = self.old(s), self.new[s].co
        if skip is not None:
            hand = self.hand(s)
            O, N = O[[max(x, key=x.get) == hand for x in self.slots[s][2]]], N[~skip]
        k = length(O) / length(N)
        self.shrink(s, k)
        log('%s: length matched to the old weapon (x%.3f)' % (s, k))

    def tilt_align(self, s, log=print, span=20.0, poor=0.15):
        """turned about its hand bone's origin (the grip) by up to span degrees, to the turn that lies nearest the
        retail weapon: fit lines the NT weapon's main axis up with the direction to the retail tip, and a bent weapon
        (a gunblade's handle against its blade) ends up tilted by the bend (Squall's raised 10+ deg high). Coarse
        search on two axes across the weapon, then a finer one. Left where the bone is not a hand, the shapes differ (match
        > poor) or the turn gains under 10%. -> the turn in degrees"""
        m = self.new[s]
        hand = hand_bone(m.weights)
        if 'wep' not in hand:                                  # holsters, wings, capes: nothing holds them
            log('%s: tilt left (%s is not a hand)' % (s, hand))
            return 0.0
        g = self.M(hand)[:3, 3]
        N, O = m.co, self.old(s)
        c0 = chamfer(N, O)
        if c0 > poor:                                          # a different shape (Garland's): no angle matches it
            log('%s: tilt left (the shapes differ: match %.4f)' % (s, c0))
            return 0.0
        a = N[np.argmax(np.linalg.norm(N - g, axis=1))] - g
        a /= np.linalg.norm(a)
        u = np.cross(a, [0, 0, 1.0]) if abs(a[2]) < 0.9 else np.cross(a, [1.0, 0, 0])
        u /= np.linalg.norm(u)
        w = np.cross(a, u)

        def turned(p, q):
            R = _rot(w, math.radians(q)) @ _rot(u, math.radians(p))
            return (N - g) @ R.T + g
        best = (c0, 0.0, 0.0)
        for step, rng in ((5.0, span), (1.0, 4.0)):
            p0, q0 = best[1], best[2]
            for p in np.arange(p0 - rng, p0 + rng + 1e-6, step):
                for q in np.arange(q0 - rng, q0 + rng + 1e-6, step):
                    c = chamfer(turned(p, q), O)
                    if c < best[0]:
                        best = (c, p, q)
        c, p, q = best
        deg = float(np.degrees(np.arccos(np.clip((_rot(w, math.radians(q)) @ _rot(u, math.radians(p)) @ a) @ a, -1, 1))))
        if c > c0 * 0.9:                                     # no clear gain: leave it as fit put it
            log('%s: tilt left (best %.1f deg, match %.4f -> %.4f)' % (s, deg, c0, c))
            return 0.0
        m.co = turned(p, q)
        log('%s: tilted %.1f deg about the grip to the retail weapon (match %.4f -> %.4f)' % (s, deg, c0, c))
        return deg

    def grip_align(self, s, log=print, slab=0.04, reach=0.1, cap=0.15):
        """moved across its length (not along it) so its cross-section at the bone sits where the retail weapon's does:
        the NT weapon's axis runs through the bone's origin, the retail handle lies in the palm 0.03..0.07 off it, so
        the fingers closed round nothing. Cross-section: the points within slab x length of the bone along the axis.
        Left as it is where the retail weapon is not at the bone (> reach from it: a lance held mid-shaft, chained
        blades), where the NT one is not, on bones that are not hands, and where the cross-sections are > cap apart. -> the shift (0 when left)"""
        hand = hand_bone(self.new[s].weights)
        if 'wep' not in hand:                                  # holsters, wings, capes: nothing holds them
            log('%s: grip left (%s is not a hand)' % (s, hand))
            return 0.0
        g = self.M(hand)[:3, 3]
        O, N = self.old(s), self.new[s].co
        c = O.mean(0)
        w, v = np.linalg.eigh(np.cov((O - c).T))
        a = v[:, np.argmax(w)]
        L = float(np.ptp(O @ a))

        def section(P):
            t = (P - g) @ a
            q = P[np.abs(t) < slab * L]
            if not len(q):                                     # a low-poly shaft has vertices only at its ends: its axis
                if not (P @ a).min() <= g @ a <= (P @ a).max():
                    return None
                d = P.mean(0) - g                              # (its axis line, taken along the retail one's direction)
            else:
                d = q.mean(0) - g
            return d - (d @ a) * a                             # across the axis only
        off_axis = np.linalg.norm(section(O)) if section(O) is not None else np.inf
        if min(np.linalg.norm(O - g, axis=1).min(), off_axis) > reach:   # (Kain's lance: 0.75 to a vertex, 0.015 to its axis)
            log('%s: grip left (the retail weapon is not at %s)' % (s, hand))
            return 0.0
        if min(np.linalg.norm(N - g, axis=1).min(), np.linalg.norm(section(N)) if section(N) is not None else np.inf) > reach:
            log('%s: grip left (the NT weapon is not at %s)' % (s, hand))
            return 0.0
        so, sn = section(O), section(N)
        if so is None or sn is None:
            log('%s: grip left (no cross-section at %s)' % (s, hand))
            return 0.0
        dv = so - sn
        n = float(np.linalg.norm(dv))
        if n > cap:                                            # the two handles are different shapes: no match
            log('%s: grip left (the handles are %.3f apart)' % (s, n))
            return 0.0
        self.new[s].co = N + dv
        log('%s: grip moved %.3f across the weapon to the retail handle' % (s, n))
        return n

    def slide(self, s, log=print, span=0.5):
        """moved along its own length to where it lies nearest the retail weapon: the fit centres a two-ended weapon on the hand,
        and Gabranth's joined swords lay 40 cm along, a hand on the blade"""
        m = self.new[s]; O = self.old(s); a = _pca(m.co)[1][:, 0]
        for step, rng in ((0.05, span), (0.01, 0.05)):
            m.co = m.co + a * min((chamfer(m.co + a * t, O), t) for t in np.arange(-rng, rng + 1e-6, step))[1]
        log('%s: slid along to the retail weapon (match %.4f)' % (s, chamfer(m.co, O)))

    def seat_handle(self, s, log=print, ring=0.05):
        """the handle on retail's: end on end, and in line from there to the hand. Matched by the whole shape instead, the
        blades decide, and two swords retail joins at their ends (Gabranth) missed each other"""
        m = self.new[s]; O = self.old(s); g = self.M(self.hand(s))[:3, 3]
        a = _pca(O)[1][:, 0]; a = a if ((O - g) @ a).max() > -((O - g) @ a).min() else -a   # towards the blade
        i, j = [x.ravel() / 24 for x in np.meshgrid(np.arange(25), np.arange(25))]; k = i + j <= 1    # (retail's handle has rings at its ends only)
        O = np.einsum('sk,nkj->nsj', np.stack([i, j, 1 - i - j], 1)[k], O[self.tris(s)]).reshape(-1, 3)
        def mid(P, at):
            q = P[np.abs((P - g) @ a - at) < ring]
            assert len(q), '%s: no handle at %.2f' % (s, at)
            c = (q.min(0) + q.max(0)) / 2
            return c + a * (at - (c - g) @ a)
        def line(P, size=None):
            lo = ((P - g) @ a).min(); size = -lo if size is None else size
            return mid(P, lo), mid(P, lo + size) - mid(P, lo), size
        end, way, size = line(O)
        for _ in range(3):                                     # (the slabs move as it turns)
            e, w, _s = line(m.co, size)
            ax = np.cross(w, way); n = np.linalg.norm(ax); deg = math.degrees(math.atan2(n, w @ way))
            m.co = (m.co - e) @ (_rot(ax / n, math.radians(deg)).T if n > 1e-9 else np.eye(3)) + end
            log('%s: handle seated on retail\'s: moved %.3f, turned %.1f deg' % (s, np.linalg.norm(end - e), deg))

    def loose_bones(self, s, log=print, near=0.06):
        """the NT weapon's pieces that lie on a retail piece hung on its own bone (Squall's gunblade chain on `chain`,
        which the game swings) put on that bone; the fit put every vertex on the hand. A piece is a connected part of
        the mesh: it goes to a loose bone when most of its vertices are nearest a retail vertex on it and it lies within
        `near` of the retail weapon. -> vertices moved"""
        from scipy.sparse import coo_matrix
        from scipy.sparse.csgraph import connected_components
        from scipy.spatial import cKDTree
        W = self.slots[s][2]
        hand = hand_bone(W)
        top = [max(w, key=w.get) if w else hand for w in W]
        loose = sorted({b for b in top if b != hand})
        if not loose:
            return 0
        m = self.new[s]
        n = len(m.co)
        e = np.concatenate([m.tri[:, [0, 1]], m.tri[:, [1, 2]], m.tri[:, [2, 0]]])
        k, lab = connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(n, n)), directed=False)
        d, j = cKDTree(self.old(s)).query(m.co)
        on = np.array([top[x] for x in j])
        moved = {}
        for c in range(k):
            v = np.flatnonzero(lab == c)
            for b in loose:
                if (on[v] == b).mean() > 0.5 and d[v].mean() < near:
                    for i in v:
                        m.weights[i] = {b: 1.0}
                    moved[b] = moved.get(b, 0) + len(v)
            if os.environ.get('NTMOD_WEP_DEBUG') and len(v) < 0.2 * n:
                log('  piece %d: %d vertices, on %s, d %.3f, centre %s' % (c, len(v), {b: round(float((on[v] == b).mean()), 2) for b in set(on[v])}, d[v].mean(), np.round(m.co[v].mean(0), 3)))
        # the rest of a chain (links left on the hand: nearest the blade, Jecht's; past the end of retail's shorter chain,
        # Squall's, with its charm): a piece touching a moved link takes its bone, when it is the same size as a link or
        # lies mostly nearest that bone; grown link by link
        pieces = [np.flatnonzero(lab == c) for c in range(k)]
        bone = [next(iter(m.weights[v[0]])) if len(m.weights[v[0]]) == 1 and next(iter(m.weights[v[0]])) in loose else None for v in pieces]
        if sum(x is not None for x in bone) >= 2:
            C = np.array([m.co[v].mean(0) for v, x in zip(pieces, bone) if x is not None])
            gap = float(np.median(cKDTree(C).query(C, k=2)[0][:, 1]))
            grew = True
            while grew:
                grew = False
                sizes = {(len(v), x) for v, x in zip(pieces, bone) if x is not None}
                mv = np.concatenate([v for v, x in zip(pieces, bone) if x is not None])
                tree = cKDTree(m.co[mv])
                for c, v in enumerate(pieces):
                    if bone[c] is not None:
                        continue
                    dd, jj = tree.query(m.co[v])
                    if dd.min() >= 0.3 * gap:
                        continue
                    b = bone[int(lab[mv[jj[int(dd.argmin())]]])]
                    if (len(v), b) in sizes or (on[v] == b).mean() > 0.5:
                        for i in v:
                            m.weights[i] = {b: 1.0}
                        bone[c] = b
                        moved[b] = moved.get(b, 0) + len(v)
                        grew = True
        moved.update(self._dangle(s, hand, loose, top, pieces, bone, log))
        if moved:
            log('%s: %s (loose retail bones)' % (s, ', '.join('%d vertices on %s' % (x, b) for b, x in moved.items())))
        else:
            log('%s: no NT piece on the loose bones %s' % (s, ', '.join(loose)))
        return sum(moved.values())

    def _dangle(self, s, hand, loose, top, pieces, bone, log):
        """one strand hung on the held weapon (a tassel, a charm): NT's pieces past the bone retail's hangs from, or standing
        off the weapon's axis there, go on that bone, turned about it to hang the way retail's does at rest (the game swings
        it from there; Squall's chain stood out along the grip, Zidane's and Tidus's tassels were stiff). -> {bone: vertices}"""
        names = [b.name for b in self.ch.bones]
        parent = lambda b: names[self.ch.bones[names.index(b)].parent]
        m, O, out = self.new[s], self.old(s), {}
        for b in loose:
            if parent(b) != hand or any(parent(x) == b for x in loose):
                continue
            g = self.M(b)[:3, 3]
            R = O[[t == b for t in top]]
            tip = m.co[np.argmax(np.linalg.norm(m.co - g, axis=1))]
            u = (tip - g) / np.linalg.norm(tip - g)
            end = R[np.argmax(np.linalg.norm(R - g, axis=1))] - g
            size, big = float(np.linalg.norm(end)), max(pieces, key=lambda v: np.ptp(m.co[v], 0).max())
            take = []
            for v, on in zip(pieces, bone):
                P = m.co[v] - g; c = P.mean(0)
                side = np.linalg.norm(P - np.outer(P @ u, u), axis=1).max()
                far, close = np.linalg.norm(P, axis=1).max(), np.linalg.norm(P, axis=1).min()
                if on == b or (b not in bone and v is not big and far < max(1.6 * size, 0.3) and
                               (c @ u < -0.005 or (side > 0.5 * size and close < 0.1 and c @ u < 0.5 * size))):
                    take.append(v)
            if not take:
                continue
            v = np.concatenate(take); P = m.co[v] - g
            d = P[np.argsort(np.linalg.norm(P, axis=1))[-max(1, len(P) // 5):]].mean(0)
            d, e = d / np.linalg.norm(d), end / size
            ax, ang = np.cross(d, e), math.degrees(math.acos(np.clip(d @ e, -1, 1)))
            if ang > 5 and np.linalg.norm(ax) > 1e-6:
                m.co[v] = P @ _rot(ax, math.radians(ang)).T + g
            for i in v:
                m.weights[i] = {b: 1.0}
            out[b] = len(v)
            log('%s: %d vertices hang from %s, turned %.0f deg to retail\'s' % (s, len(v), b, ang))
        return out

    def shrink(self, s, k):
        """made smaller about its hand (the rig's range can't hold it)"""
        m = self.new[s]
        hand = hand_bone(m.weights)
        piv = self.M(hand)[:3, 3]
        m.co = piv + (m.co - piv) * k


def double_blade(model_mesh):
    """two of a blade joined at the pommels, the grip (origin) at the joint (model space, to_world frame)"""
    a = model_mesh.copy()
    back = -a.co[:, 0].min()
    a.co = a.co + np.array([back, 0, 0])
    b = a.copy()
    b.co = a.co * np.array([-1.0, -1.0, 1.0])                   # half turn about the vertical (Z) through the joint
    m = Mesh.join([a, b])
    m.images, m.cutout = [model_mesh.images[0]], [model_mesh.cutout[0]]
    m.mat = np.zeros(len(m.tri), np.int64)
    return m


# ---------------------------------------------------------------- into the skin

def _empty(extent):
    """a part with no size (part_extent's result): nothing of it shows"""
    e = extent.get('pos')
    return e is None or float(np.max(e[1] - e[0])) < 0.02


def weapon_spec(G, rig, slots, blank=()):
    """the skin's weapon spec for these slots only (charmod_gmo / own_model.weapon_spec): their parts, materials and
    the pictures only they use (others, e.g. a weapon not replaced, keep theirs). blank: slots emptied, without a picture"""
    m = G.Model(G.own_body_slots(rig)[0])
    P = {p.name: i for i, p in enumerate(m.parts)}
    names = [n for n in slots if n in P]
    names.sort(key=lambda n: n not in blank)   # their white stand-in goes in first: a filled slot on the same texture replaces it
    spec = {'parts': {n: n for n in names}, 'skin_materials': {n: list(m.part_materials(P[n])) for n in names}}
    r = G.model_ranges(m)
    empty = [n for n in P if n.startswith('wep') and _empty(G.part_extent(m.parts[P[n]].to_bytes(), r))]
    own = G.own_weapon_textures(m, {'parts': names + empty})   # (an empty slot shows no picture: the assists' point at the sword's)
    # a slot on a picture that a kept part also shows (Bartz's EX cape shares his swords' sheet) goes on one only weapons use
    mine = lambda mt: all(t in own for t in m.mat_textures(mt))
    free = next((mt for v in spec['skin_materials'].values() for mt in v if mine(mt)), None)
    if free is not None:
        spec['skin_materials'] = {n: [mt if mine(mt) else free for mt in v] for n, v in spec['skin_materials'].items()}
    # a slot the retail model leaves empty (a part shrunk to a point, often without a picture: Exdeath's 3rd costume has no
    # hip sword, the assists drop second weapons) stays empty; its textures still count as the weapons' own
    names = [n for n in names if n not in empty]
    spec = {k: {n: spec[k][n] for n in names} for k in spec}
    used = {t for v in spec['skin_materials'].values() for mt in v for t in m.mat_textures(mt)}
    spec['textures'] = [t for t in own if t in used]
    return spec


def save(G, rig, ex, spec, skin):
    """the exported weapons into the skin (its body and other blobs stay); raises charmod_gmo's range errors"""
    wsk = G.weapons_from_model(G.own_body_slots(rig)[0], ex, spec, 'Dissidia NT weapons')
    for k in [k for k in skin['blobs'] if k.startswith('wep.')]:
        del skin['blobs'][k]
    G.add_weapons(skin, wsk, rig_ranges=G.model_ranges(G.Model(G.own_body_slots(rig)[0])))   # a weapon past the range widens it (fitted size kept)
    data = G.skin_to_bytes(skin)
    G.apply_skin(rig, G.skin_from_bytes(data))
    return data

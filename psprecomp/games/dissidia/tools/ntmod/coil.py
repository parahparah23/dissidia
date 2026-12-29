"""An NT item with a long straight body wound round a fighter, fixed to him (Golbez's Shadow Dragon in his EX Mode: 012 has it
in that model section, NT as an animated item w_for200_00 with no pose on him).

recipe 'coil': {'item': path, 'drop': parts of the item, 'scale': its size, 'skip': parts that
are no surface (a cape), 'on': the bones it may hang on, 'wide': how far out the trunk reaches, 'path': points from the head back}
A path point is (height, degrees, clearance): on the body's surface at that height and angle (0 = front, 90 = his left), its
middle `clearance` x its radius out from it (negative: sunk in, as under a cape); or (x, y, z, up x, up y, up z), a place in NT's
rest pose and the way the item's back faces there. Lengths in NT units (cm)."""
import math

import numpy as np

from . import g1m, prep
from .mesh import from_world, to_world

RING = 40                                                     # body vertices a place on the path takes its weights from


def _spline(P, n):
    """n points along a Catmull-Rom curve through P, evenly spaced"""
    Q = np.concatenate([[2 * P[0] - P[1]], P, [2 * P[-1] - P[-2]]])
    t = np.linspace(0, len(P) - 1, n * 4)
    i = np.minimum(t.astype(int), len(P) - 2)
    u = (t - i)[:, None]
    a, b, c, d = Q[i], Q[i + 1], Q[i + 2], Q[i + 3]
    X = .5 * (2 * b + (c - a) * u + (2 * a - 5 * b + 4 * c - d) * u ** 2 + (3 * b - a - 3 * c + d) * u ** 3)
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(X[:, :3], axis=0), axis=1))]
    return np.stack([np.interp(np.linspace(0, s[-1], n), s, X[:, k]) for k in range(X.shape[1])], 1), s[-1]


def curve(path, body, radius, n=400):
    """-> (places (n, 3), the item's up there (n, 3), length). body: (vertices of the trunk)"""
    pts = []
    for p in path:
        if len(p) == 6:
            pts.append(p); continue
        y, deg, off = p
        d = np.array([math.sin(math.radians(deg)), 0, math.cos(math.radians(deg))])
        near = body[np.abs(body[:, 1] - y) < 6]
        c = np.array([0, y, (near[:, 2].min() + near[:, 2].max()) / 2])
        v = near - c
        a = np.degrees(np.arctan2(v[:, 0], v[:, 2]))
        out = np.hypot(v[:, 0], v[:, 2])[np.abs((a - deg + 180) % 360 - 180) < 14]
        pts.append([*(c + d * (np.percentile(out, 90) + off * radius)), *d])
    X, L = _spline(np.array(pts, float), n)
    return X[:, :3], X[:, 3:] / np.linalg.norm(X[:, 3:], axis=1, keepdims=True), L


def add(nt, spec, sk, meshes, split, base, log=print):
    """-> (the item's meshes wound round the fighter, on his bones; its texture set). meshes: his own, to wind round and hang on"""
    pkg = split(nt.read(spec['item']))
    model = g1m.Model(next(b for k, b in pkg if k == 'g1m'))
    parts = prep.part_meshes(model, None, base, spec.get('drop', ()))
    co = np.concatenate([from_world(m.co) for m in parts])     # its head at +z, its back at +y, its body down -z
    z0, length = co[:, 2].max(), np.ptp(co[:, 2])
    mid_y = np.median(co[:, 1])
    trunk = [m for m in meshes if m.attrs['part'][0] not in spec['skip']]
    body = np.concatenate([from_world(m.co) for m in trunk])
    W = [w for m in trunk for w in m.weights]
    slack = np.array([max(w, key=w.get) in spec['on'] for w in W])      # not the arms, nor what swings on bones of its own
    skin = body[np.abs(body[:, 0]) < spec['wide']]            # (his hands beside the hips are no surface to lie on)
    body, W = body[slack], [w for w, k in zip(W, slack) if k]
    r = spec['scale'] * np.percentile(np.abs(co[:, 0]), 60)
    X, up, L = curve(spec['path'], skin, r)
    n = len(X)
    T = -np.gradient(X, axis=0); T /= np.linalg.norm(T, axis=1, keepdims=True)      # towards the head
    side = np.cross(up, T); side /= np.linalg.norm(side, axis=1, keepdims=True)
    up = np.cross(T, side)
    names = sorted({b for w in W for b in w})
    at = {b: k for k, b in enumerate(names)}
    D = np.zeros((len(W), len(names)))
    for v, w in enumerate(W):
        for b, x in w.items():
            D[v, at[b]] = x
    near = np.argsort(np.linalg.norm(X[:, None] - body[None], axis=2), axis=1)[:, :RING] if len(body) * n < 2e7 else \
        np.stack([np.argpartition(np.linalg.norm(body - x, axis=1), RING)[:RING] for x in X])
    S = D[near].mean(1)
    k = np.exp(-.5 * (np.arange(-40, 41) / 14.0) ** 2); k /= k.sum()
    S = np.stack([np.convolve(np.pad(S[:, j], 40, 'edge'), k, 'valid') for j in range(S.shape[1])], 1)
    S[S < .02] = 0; S /= S.sum(1, keepdims=True)
    out = []
    for m in parts:
        P = from_world(m.co)
        f = np.clip((z0 - P[:, 2]) / length, 0, 1) * (n - 1)
        i = np.minimum(f.astype(int), n - 2); u = (f - i)[:, None]
        lerp = lambda A: A[i] * (1 - u) + A[i + 1] * u
        m.co = to_world(lerp(X) + lerp(side) * (P[:, :1] * spec['scale']) + lerp(up) * ((P[:, 1:2] - mid_y) * spec['scale']))
        j = np.round(f).astype(int)
        m.weights = [{names[b]: float(S[q, b]) for b in np.flatnonzero(S[q])} for q in j]
        m.images = [base + m.images[0]]
        m.maps = {a: base + t for a, t in m.maps.items()}
        out.append(m)
    log('coil: %s, %d vertices, %.0f long on a path of %.0f' % (spec['item'], sum(len(m) for m in out), length * spec['scale'], L))
    return out, next(b for k, b in pkg if k == 'g1t')

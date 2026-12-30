"""012's own motions (fights, menus) for the finger joints (joints.py). Its one bone turns all four fingers at the knuckles as a board: an empty hand
stood open like a glove on a stick, its fist was four straight fingers, and where NT's knuckles are not on that bone (Garland: 5 cm) their skin was pulled
long. While a hand is empty its knuckles stay on the palm and the other two joints bend with them, as a hand's do. A hand on a weapon keeps what
the build has fitted to the shaft."""
import re

import numpy as np

from . import motion

SHOWN = 0xFFFF                                                   # an event's end: as long as the motion


def bend(knuckle):
    """how far the middle and the end joint of an empty hand's finger are bent (degrees) while the knuckle is by so much"""
    middle = np.clip(15 + 0.85 * np.asarray(knuckle, float), 8, 95)
    return middle, 0.6 * middle


def shown(timelines, parts):
    """{weapon part (bone): f(tick) -> shown}; timelines: {motion: its ranged events}. A part that motions
    show is hidden in the others, unless one of them only hides it (Firion's worn sword, shown again within his intro)"""
    ops = [{op: {e['part'] for e in ev if e['op'] == op} for op in ('show_part', 'hide_part')} for ev in timelines.values()]
    asked = set().union(*(o['show_part'] for o in ops)) - set().union(*(o['hide_part'] - o['show_part'] for o in ops))

    def of(k, t):
        out = {}
        for p in parts:
            on = np.full(len(t), p not in asked)
            for e in timelines.get(k, []):
                if e['op'] in ('show_part', 'hide_part') and e['part'] == p:
                    on[(t >= e['start']) & ((t <= e['end']) | (e['end'] == SHOWN))] = e['op'] == 'show_part'
            out[p] = on
        return out
    return of


def _timelines(objx):
    import glob
    import json
    import os
    import tempfile
    import charmod_objx
    with tempfile.TemporaryDirectory() as d:
        charmod_objx.unpack(objx, d)
        out = {}
        for path in glob.glob(os.path.join(d, 'timelines', '[0-9]*.json')):
            with open(path) as f:
                j = json.load(f)
            out[j['motion']] = j.get('ranged', [])
        return out


def _edges(co, tri, step=0.03):
    """points along the edges of some triangles, one every `step` metres (a shaft is two or three long ones): (their first vertex, the point)"""
    e = np.unique(np.sort(np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]]), axis=1), axis=0)
    n = np.ceil(np.linalg.norm(co[e[:, 1]] - co[e[:, 0]], axis=1) / step).astype(int) + 1
    i = np.repeat(np.arange(len(e)), n)
    x = (np.arange(len(i)) - np.repeat(np.cumsum(n) - n, n)) / np.maximum(n[i] - 1, 1)
    return e[i, 0], co[e[i, 0]] + x[:, None] * (co[e[i, 1]] - co[e[i, 0]])


def fight(body, joints, objx, log=print, reach=0.6):
    """a built model (with its finger joints: {012 finger bone: [([3 names], (4, 3) joints and tip)]}) -> it with finger keys in 012's own motions.
    reach: a weapon this near the palm (x the palm's length) is in the hand"""
    from dataclasses import replace
    from scipy.ndimage import gaussian_filter1d
    from scipy.spatial import cKDTree
    from scipy.spatial.transform import Rotation
    from dfx.gmo import Binding
    from dfx.motion_encode import build_motion
    from dfx.retarget import with_motions
    from .scenes import PREFIX, _turn, _undo
    ch, co, tri, B, W, part = motion.load(body)
    N = {b.name: i for i, b in enumerate(ch.bones)}
    rest = motion.bind_rest(ch)
    bind = np.linalg.inv(rest)
    names, armed = np.array([p[0] for p in part]), {}
    for n in sorted(set(names)):
        if re.fullmatch(r'wep\d+', n) and n in N:
            v, X = _edges(co, tri[names == n])
            on = B[v, W[v].argmax(1)]
            armed[N[n]] = [(b, cKDTree(X[on == b])) for b in np.unique(on)]                 # (a weapon's piece is stiff: where it is at rest, by its bone)
    hands = []
    for q in 'lr':
        four, one, h = q + '_fing3b', q + '_fing1a', N.get(q + '_hand')
        if h is None or any(g not in joints or any(n not in N for own, _ in joints[g] for n in own) for g in (four, one)):
            continue
        local = lambda P: (np.c_[P, np.ones(len(P))] @ np.linalg.inv(bind[h]).T)[:, :3]
        C, thumb = [local(P) for _, P in joints[four]], local(joints[one][0][1])
        ahead = np.mean([c[0] for c in C], 0)
        size = np.linalg.norm(ahead)
        ahead = ahead / size
        row = C[-1][0] - C[0][0]
        row = row - ahead * (row @ ahead)
        palm = np.cross(ahead, row / np.linalg.norm(row))
        palm = palm * np.sign(palm @ thumb[3])                    # (the thumb's tip is on that side)
        hands.append((q, h, N[four], [*zip(joints[four], C)], [(joints[one][0], thumb)], ahead, palm, size))
    timelines = _timelines(objx)
    seen, out, keys, empty, frames = shown(timelines, armed), [], 0, {x[0]: 0 for x in hands}, 0
    for k, m in enumerate(x for x in ch.motions if not x.name.startswith(PREFIX)):
        t = np.arange(np.ceil(m.frame_start), np.floor(m.frame_end) + 1)
        if len(t) < 1:
            out.append(m)
            continue
        P, on, tracks = motion.poses(ch, m, t), seen(k, (t - m.frame_start) * 60 / m.frame_rate), {}      # (events count 1/60 s)
        frames += len(t)
        for q, h, f, four, one, ahead, palm, size in hands:
            hold = np.zeros(len(t), bool)
            at = (P[:, h] @ np.r_[(0.75 * ahead) * size + 0.3 * size * palm, 1])[:, :3]
            for p, pieces in armed.items():
                for b, tree in pieces:
                    i = on[p] & (np.linalg.norm(P[:, b, :3, 0], axis=1) > 1e-3)             # (012 hides some by a size of 0)
                    X = np.einsum('nij,nj->ni', bind[b] @ np.linalg.inv(P[i, b]), np.c_[at[i], np.ones(i.sum())])[:, :3]
                    hold[i] |= tree.query(X)[0] * np.linalg.norm(P[i, b, :3, 0], axis=1) < reach * size * np.linalg.norm(P[i, h, :3, 0], axis=1)
            free = gaussian_filter1d(1.0 - hold, 2.0, mode='nearest')
            free[hold & (free < 0.5)] = 0
            empty[q] += int((~hold).sum())
            if hold.all():
                continue
            back = np.linalg.inv(bind[h])
            to = _turn((back @ bind[f])[None, :3, :3])[0].T       # the hand's space -> the finger bone's, at rest
            turn = _turn((_undo(P[:, h]) @ P[:, f])[:, :3, :3]) @ to
            angle = lambda v: np.degrees(np.arctan2(v @ palm, v @ ahead))
            for g, fingers in ((f, four), (N[q + '_fing1a'], one)):
                there = _undo(P[:, g]) @ P[:, h]
                for (own, _), c in fingers:
                    still = (np.linalg.inv(back @ bind[g]) @ np.r_[c[0], 1])[:3]
                    tracks[N[own[0]]] = 0x48, still + free[:, None] * ((there @ np.r_[c[0], 1])[:, :3] - still)
                    if g != f:
                        continue
                    d = np.diff(c, axis=0)
                    has = np.degrees(np.diff(np.unwrap(np.radians([angle(x) for x in d]))))
                    for name, want, now in zip(own[1:], bend(angle(np.einsum('nij,j->ni', turn, d[0]))), has):
                        tracks[N[name]] = 0x4B, Rotation.from_rotvec(np.radians(free * np.maximum(0, want - now))[:, None] * (to @ np.cross(ahead, palm))).as_quat()
        if tracks:
            none = {0x48: np.zeros((len(t), 3)), 0x4B: np.tile([0, 0, 0, 1.0], (len(t), 1))}
            new = build_motion(m.name, t, {b: (*({**none, c: v}[x] for x in none), none[0x48]) for b, (c, v) in tracks.items()}, m.frame_rate, tol_t=1e-3, tol_r=1e-2)
            m = replace(m, bindings=list(m.bindings), fcurves=list(m.fcurves))
            for b in new.bindings:
                if b.command == tracks[b.bone][0]:
                    m.bindings.append(Binding(b.bone, b.command, b.index, len(m.fcurves)))
                    m.fcurves.append(replace(new.fcurves[b.fcurve], name='fcurve-%d' % len(m.fcurves)))
                    keys += len(new.fcurves[b.fcurve].keys)
            m.bindings.sort(key=lambda b: b.bone)
        out.append(m)
    data = with_motions(ch, out + [x for x in ch.motions if x.name.startswith(PREFIX)])
    log('fingers in %d motions: %s; %d keys, %+d KB' % (len(out), ', '.join('%s hand empty %d%%' % (q, 100 * n / max(frames, 1)) for q, n in empty.items()), keys, (len(data) - len(body)) // 1024))
    return data

"""The recipe's `effects`: what NT shows around a fighter in the scenes (Exdeath's rift, the flash that takes him away), as flat cards in his model
on bones of their own, whose size at rest is 0 (as a `summon`, summon.py). NT's particle programs aren't read, only where and when each one is
(records in Event_<scene>.bin) and its pictures (the scene's .gepk); how a kind looks and moves is written here."""
import re
import struct
from types import SimpleNamespace

import numpy as np

from . import g1t
from .scenes import ITEM, camera, nt_worlds, pack, shots
from .summon import Summon

DOTS = 8
SIZE = {'rift': (111.0, 150.0), 'flash': (170.0, 170.0), 'dot': (9.0, 9.0), 'puff': (75.0, 75.0)}      # cm, half a card (the rift measured in NT's intro)
LAYERS = {'flash': 4, 'dot': 3, 'puff': 1}      # the runtime draws alpha of 128 and more as solid, which gave these hard edges: each layer stays below
GROW = ((0, 3, 7, 13, 19, 25), (0.05, 0.15, 0.36, 0.80, 0.96, 1.0))                                      # the rift opens (frames, size)


def records(data):
    """an Event_<scene>.bin -> [(effect, place (4, 4) cm, the NT bone it is on or None, first frame, frames, frames it has run before)]"""
    out = []
    for m in re.finditer(rb'EV_([A-Za-z0-9_]+)\0', data):
        i = m.start()
        if i < 0x30 or i + 0x78 > len(data):
            continue
        lead, _, bone, _ = struct.unpack_from('<4i', data, i + 0x50)
        if lead < 0:                                         # a shorter record: when it ends, not where it is
            continue
        x, y, z, w = struct.unpack_from('<4f', data, i - 0x20)
        n = x * x + y * y + z * z + w * w
        M = np.eye(4)
        if n > 0.5:
            s = 2 / n
            M[:3, :3] = [[1 - s * (y * y + z * z), s * (x * y - z * w), s * (x * z + y * w)], [s * (x * y + z * w), 1 - s * (x * x + z * z), s * (y * z - x * w)],
                         [s * (x * z - y * w), s * (y * z + x * w), 1 - s * (x * x + y * y)]]
        M[:3, 3] = struct.unpack_from('<3f', data, i - 0x30)
        at, long = struct.unpack_from('<2f', data, i + 0x70)
        out.append((m[1].decode(), M, bone if bone > 0 else None, int(at), int(long), lead))
    return out


def _picture(kind, tex):
    """RGBA; tex: the scene's pictures by number"""
    from PIL import Image
    n = {'rift': 512, 'flash': 256, 'dot': 64, 'puff': 128}[kind]
    y, x = (np.mgrid[:n, :n] + 0.5) / n * 2 - 1
    r, a = np.hypot(x, y), np.arctan2(y, x)
    fit = lambda i: np.array(Image.fromarray(tex[i]).resize((n, n), Image.LANCZOS)).astype(float)
    if kind == 'rift':
        sky = np.clip(fit(50)[..., :3] * [1.5, 0.9, 1.9] * (0.5 + 1.2 * np.clip(y + 0.3, 0, 1))[..., None], 0, 255)
        d = r - 0.83 - 0.007 * np.sin(7 * a + 1) - 0.005 * np.sin(13 * a)              # (the rim is electric: uneven)
        core = np.exp(-(d / (0.032 + 0.022 * np.sin(5 * a) ** 2)) ** 2)
        glow = np.exp(-np.abs(d) / 0.075)
        rgb = np.where((d > 0)[..., None], [150., 110, 255], sky + ([150., 110, 255] - sky) * glow[..., None])
        rgb = rgb * (1 - core[..., None]) + np.array([248., 242, 255]) * core[..., None]
        alpha = np.where(d < 0, 1.0, np.maximum(glow, core)) * np.clip((1 - r) / 0.06, 0, 1)
    else:
        if kind == 'puff':
            alpha = np.clip(1.15 - r, 0, 1) ** 1.5 * np.clip(fit(30)[..., 3] / 110 + 0.35, 0, 1)
            rgb = np.tile([22., 14, 30], (n, n, 1))
        else:
            alpha = fit({'flash': 3, 'dot': 2}[kind])[..., 3] / 255 * np.clip((1 - r) / 0.1, 0, 1)
            rgb = np.array([120., 85, 255]) + (np.array([255., 250, 255]) - [120., 85, 255]) * np.clip(alpha * 1.6 - 0.5, 0, 1)[..., None]
        alpha = np.minimum(1 - (1 - np.minimum(alpha, 0.97)) ** (1 / LAYERS[kind]), 0.49)
    return np.clip(np.dstack([rgb, alpha * 255]), 0, 255).round().astype(np.uint8)


class Effects(Summon):
    soft = True

    def __init__(self, nt, recipe, code):
        self.nt, self.code, self.spec, self.light = nt, code, {}, True
        self.kinds = recipe['effects']                       # {NT's effect: 'rift', 'flash', 'dots' or 'smoke'}
        self.size = recipe.get('effect_size', {})            # {NT's event: how much larger all of it is there}
        self.cards = [c for kind, c in (('rift', ['rift']), ('flash', ['flash']), ('dots', ['dot'] * DOTS), ('smoke', ['puff'] * DOTS)) if kind in self.kinds.values() for c in c]
        self.names = [ITEM] + ['%s_%02d' % (ITEM, i) for i in range(1, len(self.cards))]
        self.to = {i: i for i in range(len(self.cards))}
        look = list(dict.fromkeys(self.cards))
        d = nt.read(recipe['effect_pictures'])
        d = d[d.index(b'GT1G'):]
        need = {'rift': [50], 'flash': [3], 'dot': [2], 'puff': [30]}
        tex = {i: g1t.decode(d, i) for k in look for i in need[k]}
        self.pics = [_picture(k, tex) for k in look]
        self.subs, self.col = [], {}
        for i, k in enumerate(self.cards):                    # (both sides: the game leaves out what faces away)
            w, h = SIZE[k]
            P = np.array([[-w, -h, 0], [w, -h, 0], [w, h, 0], [-w, h, 0]])
            s = SimpleNamespace(positions=np.concatenate([P, P]), triangles=np.tile([[0, 1, 2], [0, 2, 3], [4, 6, 5], [4, 7, 6]], (LAYERS.get(k, 1), 1)), uvs=np.tile([[0., 1], [1, 1], [1, 0], [0, 0]], (2, 1)),
                                joints=np.full((8, 1), i), weights=np.ones((8, 1)))
            self.subs.append(s)
            self.col[id(s)] = look.index(k)

    def note(self):
        return '%s, %d cards' % (', '.join(sorted(self.kinds)), len(self.cards))

    def track(self, script, events, k, sk=None):
        """-> {bone name: its way through the scene (n, 4, 4)}, None where the scene has none"""
        out, start, any_ = np.tile(np.diag([0., 0, 0, 1]), (len(self.cards), sum(n for _, n in events), 1, 1)), 0, False
        for e, n in events:
            path = 'rtm/p_%s_%s/Event_p_%s_%s' % (self.code, e, self.code, e)
            if path + '.bin' in self.nt.by_path:
                cams, bodies = shots(pack(self.nt.read(path + '_Motion.motpack')))
                R = camera(cams, 1.0)[1]
                w = np.concatenate([nt_worlds(sk, b, c.frames) for b, c in zip(bodies, cams)])
                bone = {int(b.name[5:]): i for i, b in enumerate(sk.bones)}
                for name, M, on, at, long, lead in records(self.nt.read(path + '.bin')):
                    if name not in self.kinds:
                        continue
                    f = np.arange(at, min(at + long, n))
                    P = np.tile(M, (len(f), 1, 1)) if on is None else w[f, bone[on]] @ M
                    any_ = True
                    self._lay(self.kinds[name], out[:, start:start + n], f, P, f - at + lead, at + long - f, R[f], at + long < n, self.size.get(e, 1.0))
            start += n
        if not any_:
            return None
        out[..., :3, 3] *= k
        return dict(zip(self.names, out))

    def _lay(self, kind, out, f, P, age, left, R, ends, by=1.0):
        """one effect: out[card, frame] for the frames f; P its places, age and left frames, the camera's turn"""
        def put(i, at, size, turn):
            M = np.tile(np.eye(4), (len(f), 1, 1))
            M[:, :3, :3] = turn * np.asarray(size)[:, None, None] * by
            M[:, :3, 3] = at
            out[i, f] = M
        ids = lambda k: [i for i, c in enumerate(self.cards) if c == k]
        if kind == 'rift':
            size = np.interp(age, *GROW) * (np.clip(left / 8, 0.02, 1) if ends else 1)
            U = P[:, :3, :3] / np.maximum(np.linalg.norm(P[:, :3, :3], axis=1, keepdims=True), 1e-6)
            put(ids('rift')[0], P[:, :3, 3], size * (1 + 0.012 * np.sin(age * 1.9)), U)
        elif kind == 'flash':
            put(ids('flash')[0], P[:, :3, 3], np.interp(age, (0, 2, 5, 14), (0.3, 1.0, 0.8, 0.0)), R)
        else:                                                # dots and smoke: each lives `life` frames over and over, from the middle outward
            rng = np.random.default_rng(5)
            card, life = ('dot', 34) if kind == 'dots' else ('puff', 48)
            for j, i in enumerate(ids(card)):
                way = rng.normal(size=3) * [1, 0.8, 1] + [0, 0.5, 0]
                way /= np.linalg.norm(way)
                t = ((age + j * life / DOTS) % life) / life
                born = age - t * life >= -life / 2           # (the first ones aren't there at once)
                far = (25 + 75 * t) if card == 'dot' else (10 + 60 * t)
                size = np.sin(np.pi * t) * (0.6 + 0.8 * rng.random()) * np.clip(left / 10, 0, 1) * born
                put(i, P[:, :3, 3] + way * far[:, None], size, R)

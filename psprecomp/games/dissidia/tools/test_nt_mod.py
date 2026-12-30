#!/usr/bin/env python3
"""nt_mod.py install / update / remove with a stand-in for the build: what is built, what is left alone, the shared lighting manifest."""
import collections
import contextlib
import io
import json
import os
import re
import struct
import sys
import tempfile
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import nt_mod as N  # noqa: E402
import pydeps  # noqa: E402

sys.modules['pydeps'] = types.SimpleNamespace(require=lambda: None, gpu=lambda download=False: True, venv_dir=pydeps.venv_dir, libs_dir=pydeps.libs_dir)
N.free_memory = lambda: 64 << 30
card_gain = N.card_gain
N.speed_test, N.card_gain = lambda: N.SPEED * 1000, lambda: 20.0       # a slow computer: the card pays for one fighter already
N.DISK_BYTES = N.SCRATCH_BYTES = 0
ALL = sorted(N.RECIPE_FOLDERS)
assert len(ALL) == 27
built, broken, cards, light = [], {}, [], []


def put(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        f.write(data if isinstance(data, str) else json.dumps(data))


def fake_build(a, nt, recipe, out, on_progress, gpu=True):
    on_progress(50)
    built.append(recipe)
    cards.append(gpu)
    if recipe in broken and (gpu or broken[recipe] != 'card'):
        return 1, [broken[recipe]]
    n = N.RECIPE_FOLDERS[recipe]
    if recipe in a.light:
        light.append(recipe)
        put(out + '/%s/mod.json' % n, {'installed_version': N.MOD_VERSION, 'source': N.SOURCE + ' (x)', 'animations_only': True})
        put(out + '/%s/scenes/obj/a.gmo' % n, 'new')
        return 0, []
    put(out + '/%s/mod.json' % n, {'installed_version': N.MOD_VERSION, 'source': N.SOURCE + ' (x)'})
    put(out + '/%s/install/obj/a.gmo' % n, 'new')
    put(out + '/%s/install/fx_shaders/manifest.json' % n, {'draws': [{'name': 'lit/%s/0' % n, 'frag': N.LIT_FRAG}]})
    put(out + '/%s/install/fx_shaders/%s' % (n, N.LIT_FRAG), 'shader')
    put(out + '/%s/install/fx_shaders/lit/%s/m.png' % (n, n), 'png')
    if recipe == 'lightning':
        put(out + '/%s-looks/mod.json' % n, {'kind': 'dlc'})
    return 0, []


N.build_one = fake_build
with tempfile.TemporaryDirectory(prefix='nt mod ') as t:
    nt, work = t + '/NT Free Edition', t + '/My Game'
    mods = work + '/mods'
    put(nt + '/COMMON/' + N.INDEX_PREFIX, '')
    has = lambda p: os.path.exists(os.path.join(mods, p))
    man = lambda: [d['name'] for d in json.load(open(mods + '/fx_shaders/manifest.json'))['draws']]
    marker = lambda: open(mods + '/.nt_models').read()

    def run(*args):
        built.clear(), light.clear()
        return N.main([args[0], '--work', work] + (['--nt', nt] if args[0] == 'install' else []) + list(args[1:]))

    # the player's own things, one of them named like ours
    put(mods + '/fx_shaders/manifest.json', {'version': 1, 'textures': {}, 'draws': [{'name': 'mine/0', 'frag': 'mine.frag'}]})
    put(mods + '/fan-nt/mod.json', {'name': 'fan'})
    # one fighter on its own, from an older version: an update rebuilds it, adds none, and the installer does not call it "all fighters"
    put(mods + '/cloud-nt/mod.json', {'installed_version': N.MOD_VERSION - 1, 'source': N.SOURCE, 'enabled': False})
    assert run('install', '--if-outdated') == 0 and built == ['cloud'] and not has('.nt_models')
    assert json.load(open(mods + '/cloud-nt/mod.json'))['enabled'] is False                    # still switched off
    assert run('install', '--if-outdated') == 0 and not built
    # all of them; one fails: the others are there, and the next run builds only that one
    broken['kefka'], broken['tifa'] = 'OSError: Dissidia NT file missing: x', 'card'         # Tifa: only with the graphics card
    assert run('install') == 1 and sorted(built + ['cloud']) == sorted(ALL + ['tifa']) and cards.count(False) == 1 and has('tifa-nt') and marker() == 'part' and not has('kefka-nt') and has('kuja-nt')
    broken.clear()
    assert run('install') == 0 and built == ['kefka'] and marker() == 'all' and not has('.ntsrc')
    assert sorted(man()) == sorted(['mine/0'] + ['lit/%s/0' % n for n in N.RECIPE_FOLDERS.values()])
    assert has('lightning-nt-looks') and has('fx_shaders/lit/kuja-nt/m.png') and not has('kuja-nt/install/fx_shaders')
    assert run('install') == 0 and not built and run('install', '--recipe', 'cloud') == 0 and built == ['cloud']
    # an update that fails for one: the old model stays, and the installer builds it the next time
    N.MOD_VERSION += 1
    broken['cloud'] = 'numpy: Unable to allocate 1 GiB'
    assert run('install', '--if-outdated') == 1 and has('cloud-nt/install/obj/a.gmo') and marker() == 'part'
    assert built.count('cloud') == 2                                                           # out of memory: once more, alone
    # no NT: nothing changes
    assert N.main(['install', '--work', work, '--nt', t]) == 2 and marker() == 'part'
    # a folder that cannot be put in place: the old model is back, also when the run was killed there
    N.MOD_VERSION += 1
    real = os.rename

    def busy(src, dst, bad=('/cloud-nt',)):
        if '.ntsrc' in src and src.endswith(bad) and dst.endswith('cloud-nt') and '.ntsrc' not in dst:
            raise PermissionError(13, 'in use')
        real(src, dst)
    broken.clear()
    put(mods + '/cloud-nt/grip.json', {'mine': 1})
    was = marker()
    N.os.rename = busy
    assert run('install', '--if-outdated') == 1
    N.os.rename = real
    assert has('cloud-nt/grip.json') and N.installed_version(mods + '/cloud-nt') < N.MOD_VERSION and not has('.ntsrc') and marker().startswith('part')
    real(mods + '/cloud-nt', mods + '/x'), os.makedirs(mods + '/.ntsrc/cloud-1'), real(mods + '/x', mods + '/.ntsrc/cloud-1/cloud-nt.old')
    N.clear_scratch(mods)
    assert has('cloud-nt/grip.json') and not has('.ntsrc')
    # files in use are found before the shared lighting changes
    N.os.rename = lambda s, d: (_ for _ in ()).throw(PermissionError(13, 'in use')) if s.endswith('mods/cloud-nt') else real(s, d)
    assert run('install', '--only', 'tifa') == 1 and has('cloud-nt/grip.json') and 'lit/cloud-nt/0' in man() and run('remove') == 1
    N.os.rename = real
    # a damaged shader list is named and left alone; a BOM is no damage
    good = open(mods + '/fx_shaders/manifest.json').read()
    put(mods + '/fx_shaders/manifest.json', good[:-9])
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        assert run('install', '--if-outdated') == 1
    assert N.BAD_MANIFEST in out.getvalue() and open(mods + '/fx_shaders/manifest.json').read() == good[:-9]
    put(mods + '/fx_shaders/manifest.json', '\ufeff' + good)
    assert run('install') == 0 and marker() == 'all'
    # stopped before it starts (no NT, no memory): offered again
    N.MOD_VERSION += 1
    assert N.main(['install', '--work', work, '--nt', t]) == 2 and marker() == 'part'
    # removed: every NT model with its looks and lighting, nothing else
    assert run('remove') == 0
    assert sorted(os.listdir(mods)) == ['fan-nt', 'fx_shaders'] and man() == ['mine/0'] and os.listdir(mods + '/fx_shaders') == ['manifest.json']
    assert run('remove') == 0
    broken.clear()
    # some of them: the others of ours go, a cancelled or outdated one is built again, and only theirs
    assert run('install', '--only', 'cloud,tifa,nobody') == 0 and sorted(built) == ['cloud', 'tifa'] and marker() == 'all\ncloud,tifa'
    assert run('install', '--only', 'tifa,kuja') == 0 and built == ['kuja'] and not has('cloud-nt') and has('tifa-nt') and has('fan-nt')
    assert sorted(man()) == ['lit/kuja-nt/0', 'lit/tifa-nt/0', 'mine/0'] and run('install', '--only', 'tifa,kuja') == 0 and not built
    N.MOD_VERSION += 1
    broken['kuja'] = 'OSError: Dissidia NT file missing: x'
    assert run('install', '--if-outdated') == 1 and marker().startswith('part\n')
    broken.clear()
    assert run('install', '--if-outdated') == 0 and built == ['kuja'] and sorted(marker()[4:].split(',')) == ['kuja', 'tifa']
    assert run('install', '--only', 'nobody') == 2 and has('kuja-nt') and run('install', '--only', 'tifa', '--no-gpu') == 0 and not built
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        assert run('estimate', '--no-gpu') == 0
    out = out.getvalue().splitlines()
    assert out[0].startswith('ESTIMATE jobs=') and out[0].endswith('gpu=0') and len(out) == 28
    assert 'FIGHTER tifa 0 Tifa' in out and any(re.fullmatch(r'FIGHTER cloud-of-darkness [1-9]\d* Cloud of Darkness', x) for x in out)
    assert run('remove') == 0
    # only the animations: no lighting, no looks. Another kind of install builds a fighter again, an update keeps each one's kind
    assert run('install', '--only', 'lightning,tifa') == 0 and not light and has('lightning-nt-looks') and 'lit/tifa-nt/0' in man()
    put(mods + '/tifa-nt/mod.json', {**json.load(open(mods + '/tifa-nt/mod.json')), 'enabled': False})
    broken['lightning'] = 'numpy: Unable to allocate 1 GiB'
    assert run('install', '--only', 'lightning,tifa', '--animations') == 1 and set(light) == {'tifa'} and marker().startswith('part') and has('lightning-nt-looks')
    broken.clear()
    assert run('install', '--only', 'lightning,tifa', '--animations') == 0 and light == built == ['lightning'] and marker().startswith('all') and not has('lightning-nt-looks')
    assert man() == ['mine/0'] and has('tifa-nt/scenes') and not has('tifa-nt/install') and 'enabled' not in json.load(open(mods + '/tifa-nt/mod.json'))
    assert run('install', '--only', 'lightning,tifa', '--animations') == 0 and not built
    assert run('install', '--recipe', 'tifa') == 0 and not light and marker().startswith('all')
    N.MOD_VERSION += 1
    assert run('install', '--if-outdated') == 0 and light == ['lightning'] and sorted(built) == ['lightning', 'tifa'] and marker().startswith('all')
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        assert run('estimate', '--animations') == 0
    assert 'FIGHTER lightning 0 Lightning' in out.getvalue() and 'FIGHTER tifa 0 Tifa' not in out.getvalue() and ' gpu=0' in out.getvalue()
    assert run('remove') == 0
    # a mod of the player's own in the place of a fighter is never replaced
    put(mods + '/cloud-nt/mod.json', {'name': 'mine'})
    assert run('install') == 0 and 'cloud' not in built and json.load(open(mods + '/cloud-nt/mod.json')) == {'name': 'mine'}
    assert run('remove') == 0
    os.remove(mods + '/fx_shaders/manifest.json')                                              # nothing of the player's in it: no empty folder stays
    assert run('install', '--recipe', 'kuja') == 0 and has('fx_shaders') and run('remove') == 0 and not has('fx_shaders')

# the card only where it saves a minute: not for the desktop's 27, a slower computer's yes, its two fighters no, a weak or no card never
assert not N.gpu_pays(ALL, 5, 1) and N.gpu_pays(ALL, 3, 2.6) and not N.gpu_pays(['tifa', 'cloud'], 2, 2.6) and not N.gpu_pays([], 1, 9)
assert not N.gpu_pays(ALL, 3, 2.6, 2) and not N.gpu_pays(ALL, 3, 2.6, 0)
assert N.pick_gpu(ALL, 3)
for N.card_gain in (lambda: 0.0, lambda: 1.5):
    assert not N.pick_gpu(ALL, 3)
run_was, N.subprocess.run = N.subprocess.run, lambda *a, **k: types.SimpleNamespace(stdout='a driver message\nGAIN 12.50\n')
assert card_gain() == 12.5
N.subprocess.run = lambda *a, **k: types.SimpleNamespace(stdout='')                        # it crashed
assert card_gain() == 0
N.subprocess.run = run_was
G = 1 << 30
assert [N.jobs_for(f * G, c, n) for f, c, n in ((32, 12, 27), (5, 12, 27), (1, 12, 27), (64, 2, 27), (64, 12, 1))] == [N.MAX_JOBS, 5 * G // N.BUILD_BYTES, 1, 1, 1]
assert N.jobs_for(None, 12, 27) == 1 and N.reason(-9, []) == 'not enough memory' and N.reason(1, ['OSError: [Errno 28] No space left on device']) == 'the drive is full'
# little disk space: fewer builds at a time, not none
with tempfile.TemporaryDirectory() as t:
    put(t + '/NT/COMMON/' + N.INDEX_PREFIX, '')
    got, was = [], (N.DISK_BYTES, N.SCRATCH_BYTES, N.cmd_install, N.shutil.disk_usage)
    N.DISK_BYTES, N.SCRATCH_BYTES, N.cmd_install = 120 << 20, 400 << 20, lambda a, todo, nt, jobs, gpu: got.append(jobs) or 0
    N.shutil.disk_usage = lambda p: types.SimpleNamespace(free=int(4.2 * G))
    assert N.main(['install', '--work', t, '--nt', t + '/NT', '--no-gpu']) == 0 and 1 <= got[0] <= 2, got
    N.shutil.disk_usage = lambda p: types.SimpleNamespace(free=1 * G)
    assert N.main(['install', '--work', t, '--nt', t + '/NT', '--no-gpu']) == 2 and len(got) == 1
    N.DISK_BYTES, N.SCRATCH_BYTES, N.cmd_install, N.shutil.disk_usage = was
# a lock whose owner was killed is taken over, a held one stays young
with tempfile.TemporaryDirectory() as t:
    os.mkdir(t + '/x.lock'), os.utime(t + '/x.lock', (1, 1))
    pydeps._unlock(pydeps._lock(t + '/x'))
    assert not os.path.exists(t + '/x.lock') and not pydeps._held
# an NT file of the right length with wrong content
from ntmod import archive as A  # noqa: E402
with tempfile.TemporaryDirectory() as t:
    nta = A.NTArchive.__new__(A.NTArchive)
    nta.common, nta.by_path = t, {'p': {'name': 'x/f', 'csize': 40, 'dsize': 900, 'flags': A.COMPRESSED}}
    open(t + '/f', 'wb').write(b'\x10\0\0\0\x78' + b'?' * 35)
    try:
        nta.read('p')
        raise AssertionError('passed')
    except OSError as e:
        assert 'Dissidia NT file damaged' in str(e)
cp = 'cp%d%d' % sys.version_info[:2]
assert not pydeps.wheel_fits('numpy-2.3.4-cp39-cp39-win_amd64.whl') and not pydeps.wheel_fits('numpy-2.3.4-%s-%s-musllinux_1_2_x86_64.whl' % (cp, cp))
assert pydeps.wheel_fits('pycparser-3.12-py3-none-any.whl') and not pydeps.wheel_fits('wgpu-1-py3-none-sunos_sparc.whl')
# a held weapon stays in the hands of a body with other arms, wherever NT holds it along the shaft (Kain's spear, 70 cm from its bone)
import numpy as np  # noqa: E402
from ntmod import scenes as SC  # noqa: E402

# a hand turned 0 to 230 degrees against a bent forearm: the forearm takes half, 45 at most, without a flip past 180, and its axis stays


def turn(axis, deg):
    from scipy.spatial.transform import Rotation
    return Rotation.from_rotvec(np.outer(np.radians(np.atleast_1d(deg)), axis)).as_matrix()


arm = types.SimpleNamespace(names={'l_foarm': 0, 'l_hand': 1}, bind=np.stack([np.eye(4)] * 2))
arm.bind[1][:3, 3] = 0.6, 0, 0.8
bent, deg = turn([0, 1, 0], 50), np.linspace(0, 230, 24)
got = SC.Retarget._forearms(arm, {0: np.tile(bent, (24, 1, 1)), 1: bent @ turn([0.6, 0, 0.8], deg)}, [24])[0]
assert np.allclose(got, bent @ turn([0.6, 0, 0.8], np.minimum(deg / 2, 45)))
# a weapon lies as its blade does, however its tassel hangs
from ntmod import weapons as WP  # noqa: E402
knife = WP.Slots.__new__(WP.Slots)
knife.M = lambda bone: np.eye(4)
pts = np.array([[0., 0, 0], [80, 0, 0], [80, 9, 0], [0, 9, 1], [0, -5, 0], [-9, -30, 0], [9, -30, 2]])
way = turn([0, 0, 1], 40)[0]
lies = WP.Mesh(pts @ way.T * .01, [[0, 1, 2], [0, 2, 3], [4, 5, 6]], np.zeros((3, 3, 2)), weights=[{'r_wep': 1.}] * 4 + [{'r_wep2': 1.}] * 3)
knife.model, knife.new = {'wep0': WP.Mesh(pts, lies.tri, lies.uv)}, {'wep0': lies}
straight = knife.placed('wep0')[0]
lies.co[4:] = lies.co[4:] @ turn([1, 0, 0], 80)[0].T                   # hung as retail's
assert np.allclose(knife.placed('wep0')[0], straight) and np.allclose(knife.placed('wep0')[1], 0) and np.linalg.norm(np.subtract(*knife.long('wep0'))) < 82
# a scene shows the weapons its file names and no other, each on NT's bone for it (a prop is not one)
rec = lambda name, bone: name.encode().ljust(32, b'\0') + name.encode().ljust(32, b'\0') + struct.pack('<4i', 0, 0, bone, 0)
assert SC.hangs(b'\0' * 16 + rec('p_two100_1p1c', 0xFFFF) + rec('w_two100_01', 64) + rec('w_two100_03_3p1c', 0xFFFF)) == {'w_two100_01': 64, 'w_two100_03': None}
his = {'weapons': {'items': {'sword': 'item/w_ten200_00.gmpk', 'other': 'item/w_ten200_02_3p1c.gmpk', 'ball': 'item/w_ten200_01.gmpk'}}, 'item': {'path': 'item/w_ten200_01.gmpk'}}
bones = {n: 100 + n for n in (21, 22, 64)}
hang = lambda parts, items: {b: v.tolist() for b, v in SC.hung(his, items, parts, bones).items()}
assert hang([({}, 1), ({'w_ten200_00': 22}, 2), ({'w_ten200_01': 22}, 1)], {'r_wep': 'w_ten200_00', 'l_wep': 'w_ten200_03'}) == {'r_wep': [-1, 122, 122, -1], 'l_wep': [-1] * 4}
assert hang([({'w_ten200_00': 64}, 1), ({'w_ten200_00': None}, 1)], {'r_wep': 'w_ten200_00'}) == {'r_wep': [164, 122]}     # worn; on a clip of its own, which is the hand's
assert hang([({'w_ten200_02': 22}, 1)], {'r_wep': 'w_ten200_00'}) == {'r_wep': [122]}                 # the scene of his other form (Cecil): what he has here
# cloth hung from the chest goes with the hips the lower it hangs; what hangs from the head or the hips does not
cape = SC.Retarget.__new__(SC.Retarget)
cape.names, cape.map = {'chest': 1}, {0: 0, 1: 0, 2: 0}
cape.ch = types.SimpleNamespace(bones=[types.SimpleNamespace(name=x, parent=q) for x, q in
                                       (('pelvis', -1), ('chest', 0), ('head', 1), ('mant1', 1), ('mant2', 3), ('hair', 2), ('skirt', 0))])
stand = np.tile(np.eye(4), (7, 1, 1))
stand[:, 1, 3] = 1, 1.2, 1.6, 1.4, 1.2, 1, .5
assert {k: round(v, 6) for k, v in cape._hang(stand, 0).items()} == {3: .25, 4: .75}
assert np.allclose(SC._between(turn([1, 0, 0], [90, 0]), turn([1, 0, 0], [0, 20]), .75), turn([1, 0, 0], [22.5, 15]))
cape.springs = [4, 5, 6]                                          # (the hair hangs from the head, the skirt from the hips)
assert cape._anchors() == {3}
assert np.allclose(SC._facing(turn([0, 1, 0], [30, 30, 30]) @ turn([1, 0, 0], [40, 85, 120])), turn([0, 1, 0], [30, 30, 30]))
rt = SC.Retarget.__new__(SC.Retarget)
rt.idx, rt.names, rt.k = {'LeftHand': 0, 'RightHand': 1, 'bone_21': 2, 'bone_22': 3}, {'l_hand': 0, 'r_hand': 1}, 0.01
rt.sk = types.SimpleNamespace(bones=[types.SimpleNamespace(parent=q) for q in (-1, -1, 0, 1)])
rt.palm = {h: ([h], h, np.array([0., 0, 0, 1])) for h in (0, 1)}
rt.reach, rt.held, rt.hung, rt.points = {}, {}, {}, []
rt.weapons = {'l_wep': (None, None, (np.array([-140., 0, 0]), np.array([190., 0, 0])))}
nt, ours = np.tile(np.eye(4), (4, 4, 1, 1)), np.tile(np.eye(4), (4, 2, 1, 1))
nt[:, 2, :3, 3] = 0, 100, 0
nt[:, 0, :3, 3], nt[:, 1, :3, 3] = [(0, 100, 0), (70, 100, 0), (70, 160, 0), (70, 160, 0)], [(0, 0, 0), (120, 100, 0), (120, 100, 0), (120, 0, 0)]
ours[:, :, :3, 3] = nt[:, :2, :3, 3] * 0.01 + [[0, -.1, 0], [0, -.2, .05]]
more, at = rt._grip(nt, ours, 'l_wep')
off = lambda f, h: np.linalg.norm(np.cross(ours[f, h, :3, 3] - at[f], more[f] @ [1., 0, 0]))
assert np.allclose(at[0], [0, .9, 0]) and max(off(1, 0), off(1, 1), off(2, 1)) < 1e-9 and np.allclose(at[3], [0, 1, 0]), (at, more)
# a cape of two chains fixed at his shoulders: it hangs behind him, then falls down his side as he lies down on the floor, and keeps its size
from ntmod import drape as DR  # noqa: E402
bn = lambda n, q: types.SimpleNamespace(name=n, parent=q)
man = types.SimpleNamespace(bones=[bn('hip', -1), bn('chest', 0), bn('l_mant1b', 1), bn('l_mant1a', 2), bn('r_mant1b', 1), bn('r_mant1a', 4), bn('hair', 1)])
assert DR.chains(man, [2, 3, 4, 5, 6]) == [[2, 3], [4, 5]]
bd = np.tile(np.eye(4), (7, 1, 1)); bd[:, :3, 3] = [(0, 1, 0), (0, 1.3, 0), (.2, 1.4, -.2), (.2, 1, -.2), (-.2, 1.4, -.2), (-.2, 1, -.2), (0, 1.5, 0)]
bd[2:6, :3, :3] = np.array([[0, 1, 0], [-1, 0, 0], [0, 0, 1.]])               # (x down)
corner = np.array([[x, y, z] for x in (-.15, .15) for y in (.1, 1.5) for z in (-.1, .1)])
from scipy.spatial import ConvexHull  # noqa: E402
hull = ConvexHull(corner); ft = np.array([t if np.cross(*(corner[t[1:]] - corner[t[0]])) @ e[:3] > 0 else t[::-1] for t, e in zip(hull.simplices, hull.equations)])
flesh = DR.body_skin(corner, ft, np.zeros((8, 1), int), np.ones((8, 1)), np.zeros(8, bool))
par = [b.parent for b in man.bones]; near = np.stack([np.linalg.inv(bd[q]) @ m if q >= 0 else m for q, m in zip(par, bd)])
loc = np.tile(near, (60, 1, 1, 1)); fell = np.eye(4); fell[:3, :3], fell[1, 3] = turn([0, 0, 1], [90])[0], .25
loc[30:, 0] = fell; W_ = loc.copy()
for i, q in enumerate(par):
    if q >= 0: W_[:, i] = W_[:, q] @ loc[:, i]
sheet = DR.Sheet(bd, [[2, 3], [4, 5]], 1, 0, {2: 1, 4: 1})
got = DR.hang(sheet, flesh, np.linalg.inv(bd), bd, W_, loc, par, lambda f: near.copy(), {30})
assert sorted(got) == [2, 3, 4, 5] and np.allclose(got[2][:, :3, 3], W_[:, 2, :3, 3])
assert np.abs(got[3][29, :3, 3] - bd[3, :3, 3]).max() < .05 and np.degrees(np.arccos(-got[3][29, 1, 0])) < 10, got[3][29]
tip = got[3][59, :3, 3] + .4 * got[3][59, :3, 0]
assert .3 < np.linalg.norm(got[3][59, :3, 3] - got[2][59, :3, 3]) < .42 and got[3][59, 1, 3] > 0 and tip[1] > -.02, (got[3][59], tip)
from ntmod import joints as JT  # noqa: E402
# Zidane's tail: 012's three bones and their joints lie on NT's curve, however fine its chain is
tail = SC.Retarget.__new__(SC.Retarget)
tail.recipe, tail.names, tail.idx, tail.joints = {'scene_strand': (('a', 'b', 'c'), 'n0')}, {'a': 0, 'b': 1, 'c': 2}, {'n0': 0}, {}
tail.bind = np.tile(np.eye(4), (3, 1, 1)); tail.bind[:, 2, 3] = 0, -.4, -.8
tail.sk = types.SimpleNamespace(bones=[types.SimpleNamespace(parent=i - 1) for i in range(13)])
tail.rest = np.tile(np.eye(4), (13, 1, 1)); tail.rest[:, 2, 3] = -10. * np.arange(13)
tail._strand_joints()
bow = np.radians(7.5) * np.arange(13)
w = tail.rest[None].copy(); w[0, :, 1, 3], w[0, :, 2, 3] = 5 + 76.4 * (1 - np.cos(bow)), -76.4 * np.sin(bow)      # a quarter of a circle, 120 cm long
got = tail._tail(w)
assert {k: v[0][0][0] for k, v in tail.joints.items()} == {'a': 'a_00', 'b': 'b_00', 'c': 'c_00'} and np.allclose(got[0][2], 0)
assert all(abs(np.hypot(p[0, 1] - .764, p[0, 2]) - .764) < .005 for _, _, p in got.values()) and np.allclose(got[2][1][0], [0, np.sin(np.radians(75)), -np.cos(np.radians(75))], atol=.02), got
assert JT.ours('tail3_02') and JT.ours('l_fing3b_31') and not JT.ours('tail3')

# 012's list of the waist and all under it has 100 places
def _waist(n):
    import types
    from unittest import mock
    bones = [types.SimpleNamespace(name='root', parent=-1), types.SimpleNamespace(name='waist', parent=0)] + [types.SimpleNamespace(name='b', parent=i) for i in range(1, n)]
    with mock.patch('ntmod.body.Character.load', return_value=types.SimpleNamespace(bones=bones)):
        return JT.fits(b'gmo')


assert _waist(100) == b'gmo'
try:
    _waist(101)
    raise SystemExit('101 bones from the waist up were taken')
except ValueError:
    pass
# every model's fingers: 4 and a thumb per hand, joints and tips at a length a finger has
from ntmod import hands as HD  # noqa: E402
for name, row in HD.REST.items():
    for h in 'lr':
        C = np.array([*row[h][0], row[h][1]], float).reshape(5, 3, 3)
        size = np.linalg.norm(np.diff(np.concatenate([np.zeros((5, 1, 3)), C], 1), axis=1), axis=2)
        assert size.min() > 5 and size.max() < 160, (name, h, size)
# an empty hand's fingers bend at all their joints; a weapon some motion shows is hidden in the others
from ntmod import curl as CU  # noqa: E402
assert CU.bend(0)[0] == 15 and 60 < CU.bend(68)[0] < 95 and CU.bend(-40)[0] == 8
ev = lambda op, part, a, b: {'op': op, 'part': part, 'start': a, 'end': b}
of = CU.shown({0: [], 1: [ev('show_part', 5, 10, 20), ev('hide_part', 6, 10, 65535)]}, [5, 6])
assert {p: x.tolist() for p, x in of(0, np.array([0, 15])).items()} == {5: [False, False], 6: [True, True]}
assert {p: x.tolist() for p, x in of(1, np.array([0, 15, 30])).items()} == {5: [False, True, False], 6: [True, False, False]}
assert CU.shown({0: [ev('show_part', 5, 0, 9)], 1: [ev('hide_part', 5, 0, 9)]}, [5])(2, np.array([0]))[5][0]
assert np.allclose(np.sort(CU._edges(np.array([[0., 0, 0], [.06, 0, 0], [.06, .001, 0]]), np.array([[0, 1, 2]]))[1][:3, 0]), [0, .03, .06])
# a finger's skin goes to the segment it lies on, all of it
chain = np.array([[0., 0, 0], [1, 0, 0], [2, 0, 0], [3, 0, 0]])
got = JT.share([[.2, .1, 0], [1.5, .1, 0], [2.9, .1, 0], [1.5, 4.9, 0]], [chain, chain + [0, 5, 0]])
assert np.allclose(got.sum((1, 2)), 1) and np.allclose([got[0, 0, 0], got[1, 0, 1], got[2, 0, 2], got[3, 1, 1]], 1), got


# a weapon held whole and cut in two slots: each half's model has its own triangles (Garland's build stopped); a slot kept as retail's on NT's sheet
class Held(WP.Slots):
    def __init__(self):
        box = np.array([[x, y, z] for x in (1., 9) for y in (-.5, .5) for z in (-.2, .2)])
        self.slots, self.new, self.model = {'wep0': (0, box, [{'r_wep': 1.}] * 8), 'wep1': (1, box, [{'r_wep': 1.}] * 8)}, {}, {}
        uv = np.linspace(2, 2.9, 16).reshape(8, 2) - [0, 2]
        self.ch = types.SimpleNamespace(parts=[types.SimpleNamespace(meshes=[0])] * 2, mesh_geometry=lambda p, m: [
            {'positions': box, 'tris': [[0, 1, 2], [5, 6, 7]], 'uvs': uv}])

    def M(self, bone):
        return np.eye(4)


blade = np.array([[x, y, z] for x in (.5, 9.) for y in (-.5, .5) for z in (-.2, .2)])
tris = [[0, 1, 2], [1, 2, 3], [4, 5, 6], [5, 6, 7], [0, 4, 5], [2, 6, 7]]
sheet = np.zeros((4, 2, 4), np.uint8)
sword = WP.Mesh(np.r_[blade * [-.2, 1, 1], blade], [*tris, *(np.array(tris) + 8)], np.zeros((12, 3, 2)), None, None, None, [sheet], [True])
S = Held()
S.hold('wep0', sword, 'r_wep', 'wep1', log=lambda *a: None)
assert [len(S.model[s].co) for s in ('wep0', 'wep1')] == [8, 8] and all(S.model[s].tri.max() == 7 and S.surface(s, 50).shape == (50, 3) for s in S.model)
S.retail('wep1')
uv = S.new['wep1'].uv
assert S.new['wep1'].images[0] is S.new['wep0'].images[0] and -.01 <= uv.min() and uv[..., 0].max() < 1 and uv[..., 1].max() <= .5, uv
from ntmod import build as BD  # noqa: E402
sets = BD.weapon_sets({'mod': {'code': 'x'}, 'rig': 'r', 'weapons': {'items': {'a': 1, 'b': 2}, 'slots': [1], 'costumes': {'2p': {'items': {'b': 3}}}}})
assert [(c, r['weapons']['items'], r['rig']) for c, r in sets] == [(None, {'a': 1, 'b': 2}, 'r'), ('2p', {'a': 1, 'b': 3}, 'models/p_x_2p.gmo')], sets
# a strand's weights: all of it, half and half at each joint, one bone alone past the bend
got = BD._bends([0, .25, .5, 1, 1.45, 2], np.array([0, .5, 1, 1.5]), .1)
assert np.allclose(got.sum(1), 1) and np.allclose(got[[0, 1, 5]], [[1, 0, 0], [1, 0, 0], [0, 0, 1]]) and np.allclose(got[2], [.5, .5, 0]) and np.allclose(got[3], [0, .5, .5]), got
# a ring at the wrist stays whole on one bone, the skin of the arm keeps its blend (Cloud's cuff)
from ntmod import fit as FT  # noqa: E402
ring = np.array([[.24, y, z] for y, z in ((.03, 0), (0, .03), (-.03, 0), (0, -.03))])
arm = np.array([[x, y, 0] for x in (0., .1, .24) for y in (.02, -.02)])
wt = [{'l_foarm': .6, 'l_hand': .4}] * 4 + [{'l_foarm': .7, 'l_hand': .3}] * 6
got = list(wt)
assert FT.hard_pieces(np.r_[ring, arm], [[0, 1, 2], [0, 2, 3], [4, 5, 6], [5, 6, 7], [6, 7, 8], [7, 8, 9]], got, [{'l_hand': 1.}] * 10, 'l') == 1
assert got == [{'l_hand': 1.}] * 4 + wt[4:], got
import charmod  # noqa: E402
with tempfile.TemporaryDirectory() as t:                  # Windows calls every file executable: a data file of an unknown type passes, a program does not
    for name in ('lids.npz', 'x.exe'):
        put(os.path.join(t, 'm', name), {})
    was, access = (os.name, charmod.MODS_SRC), os.access
    charmod.MODS_SRC, os.access = t, lambda *a, **k: True
    try:
        for system, bad in (('nt', 'x.exe'), ('posix', 'lids.npz')):
            os.name = system
            try:
                charmod.check_mod_files('m')
                raise AssertionError('x.exe passed')
            except SystemExit as e:
                assert bad in str(e) and ('lids.npz' in str(e)) == (system == 'posix')
    finally:
        (os.name, charmod.MODS_SRC), os.access = was, access
# the seams, holes and skin under clothes of the built bodies, on made-up meshes
from ntmod import build as BU, fit as FI, scenes as SC  # noqa: E402
from ntmod.mesh import Mesh, to_world  # noqa: E402
quiet = lambda *a: None
pic = np.zeros((64, 64, 4), np.uint8)
pic[16:48, 16:48] = (200, 100, 50, 255)
square = np.array([[(.25, .25), (.75, .25), (.75, .75)], [(.25, .25), (.75, .75), (.25, .75)]])
FI.pad(pic, square)
assert (pic[..., :3] == (200, 100, 50)).all() and not pic[0, 0, 3]                 # the island's colour goes on outside it, its outline stays

a = np.linspace(0, 2 * np.pi, 12, endpoint=False)
ring = lambda y: np.c_[0.3 * np.cos(a), np.full(12, y), 0.3 * np.sin(a)]
wall = [t for k in range(12) for t in ((k, 12 + k, (k + 1) % 12), ((k + 1) % 12, 12 + k, 12 + (k + 1) % 12))]
tube = Mesh(to_world(np.r_[ring(1.0), ring(2.0)]), wall, np.full((24, 3, 2), .5), weights=[{'chest': 1.0} for _ in range(24)],
            attrs={'part': np.full(24, 7)}, images=[pic])
BU._plug(tube, [(7, 2.0)], quiet)
edges = collections.Counter(tuple(t[[k, (k + 1) % 3]]) for t in tube.tri for k in range(3))
assert len(tube.tri) == 36 and max(edges.values()) == 1                            # one lid, the same way round as the wall
assert sorted({y for e in edges if e[::-1] not in edges for y in e}) == list(range(12))     # the other rim is still open
try:
    BU._plug(tube, [(7, 2.0)], quiet)
    raise SystemExit('a rim that is not there was closed')
except ValueError:
    pass
BU._covered(tube, {7: ('chest', 0.5)}, quiet)
assert not len(tube.tri)

grid = lambda z, n=9: np.array([(x, y, z) for x in np.linspace(-.05, .05, n) for y in np.linspace(-.1, .1, n)])
cell = np.array([t for i in range(8) for j in range(8) for t in ((9 * i + j, 9 * i + 9 + j, 9 * i + j + 1), (9 * i + j + 1, 9 * i + 9 + j, 9 * i + 10 + j))])
co = np.r_[grid(0.05), grid(0.07) * [1, .5, 1] - [0, .05, 0]]                                    # a scarf 2 cm before the lower half of a neck
W = [{'neck': 1.0} for _ in range(81)] + [{'chest': 1.0} for _ in range(81)]
BU._tuck(co, np.r_[cell, cell + 81], W, np.array([0, -.05, 0.]), np.array([0, .1, 0.]), quiet)
under, bare = (co[:81, 1] < -0.02) & (abs(co[:81, 0]) < .03), co[:81, 1] > 0.08
assert all(w.get('chest', 0) > 0.9 for w, u in zip(W, under) if u) and all(w.get('neck', 0) > 0.9 for w, u in zip(W, bare) if u)

E3 = np.eye(3)
bone = lambda name, parent: types.SimpleNamespace(name=name, parent=parent)
r = types.SimpleNamespace(recipe={'scene_dress': {'train': (1, 0.3, 0.1)}}, names={'hip': 0, 'train': 1}, ch=types.SimpleNamespace(bones=[bone('hip', -1), bone('train', 0)]),
                          map={0: 0}, cape=[], bind=np.stack([np.eye(4)] * 2))
r.bind[0, 1, 3], r.bind[1, :3, 3] = 1.0, (0, .6, -.2)
r.bind[1, :3, :3] = np.array([(0, -.6, -.8), (0, .8, -.6), (1, 0, 0)]).T             # its x axis: down and back
out = np.tile(r.bind, (120, 1, 1, 1))
drop = np.interp(np.arange(120), [20, 50], [0, .75])[:, None]
out[:, :, 1, 3] -= drop
SC.Retarget._dress(r, out, out.copy(), 0, [])
hem = lambda f: (out[f, 1] @ [1, 0, 0, 1])[:3]
assert abs(hem(0) - (0, 0, -1.0)).max() < 0.02 and r.cape == [1]                   # she stands: as it was made
assert -0.01 < hem(119)[1] < 0.12 and out[119, 1, 1, 3] > 0.1 and hem(119)[2] < -1.1        # she kneels: on the floor behind her
assert np.linalg.norm(out[119, 1, :3, 1]) < 0.25                       # and flat

# effects: NT's records, and the cards they move
import types
from ntmod import effects as FX
def rec(name, pos, q, lead, bone, at, long):
    d = bytearray(0x30 + 0x80)
    struct.pack_into('<3f', d, 0, *pos); struct.pack_into('<4f', d, 0x10, *q); d[0x30:0x30 + len(name) + 3] = b'EV_' + name
    struct.pack_into('<4i', d, 0x80, lead, 0, bone, 65535); struct.pack_into('<2f', d, 0xA0, at, long)
    return bytes(d)
got = FX.records(rec(b'a_space', (1, 2, 3), (0, -0.7071, 0, 0.7071), 30, 21, 4, 60) + rec(b'a_end', (0, 0, 0), (0, 0, 0, 0), -1, -1, 0, 0) + rec(b'a_flash', (5, 0, 0), (0, 0, 0, 0), 0, -1, 10, 20))
assert [(g[0], *g[2:]) for g in got] == [('a_space', 21, 4, 60, 30), ('a_flash', None, 10, 20, 0)]
assert abs(got[0][1][:3, 2] - (-1, 0, 0)).max() < 1e-3 and (got[0][1][:3, 3] == (1, 2, 3)).all() and (got[1][1][:3, :3] == np.eye(3)).all()
soft = FX._picture('dot', {2: np.full((8, 8, 4), 255, np.uint8)})[..., 3]
assert soft.max() < 128 and 1 - (1 - soft.max() / 255) ** FX.LAYERS['dot'] > 0.8       # see-through each, bright together
fx = types.SimpleNamespace(cards=['rift', 'flash', 'dot', 'dot'])
out, f, P = np.zeros((4, 60, 4, 4)), np.arange(10, 50), np.tile(got[0][1], (40, 1, 1))
for kind in ('rift', 'flash', 'dots'):
    FX.Effects._lay(fx, kind, out, f, P, f - 10, 50 - f, np.tile(np.eye(3), (40, 1, 1)), True)
size = np.linalg.norm(out[..., :3, 0], axis=-1)
assert (size[:, :10] == 0).all() and (size[:, 50:] == 0).all()            # nothing before or after
assert size[0, 10] < 0.1 and size[0, 38] > 0.95 and size[0, 49] < 0.2 and size[1, 12] == 1 and size[1, 30] == 0     # opens, closes; the flash is short
assert (size[2:, 10] < 0.5).all() and size[2:].max() > 0.5 and np.isfinite(out).all()

print('ok')

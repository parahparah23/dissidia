#!/usr/bin/env python3
# Measures GPU ms/frame of each Settings value in a real fight (Vulkan). usage: cost_sweep.py OUTDIR [name filter]
# Needs a game work folder (COST_WORK, default work_costs); a screenshot every 2 s is checked with hud_check.py
# (docs/settings-costs.md).
import os, sys, subprocess, re, json, glob, time, statistics
OUT = sys.argv[1]; FILT = sys.argv[2] if len(sys.argv) > 2 else ''
HOME = os.path.expanduser('~')
WORK = os.environ.get('COST_WORK', HOME + '/dissidia/work_costs')
TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'battle_test.py')
os.makedirs(OUT, exist_ok=True)
# (setting, value label, env)
M = [('base', 'default', {})] * 3
for n in (1, 2, 3, 4, 6, 8): M.append(('scale', f'{n}x', {"BT_RENDER_SCALE": str(n)}))
M.append(('widescreen', 'off', {"BT_WIDESCREEN": "0"}))
M.append(('fps_counter', 'on', {'PSPRECOMP_FPS_COUNTER': '1'}))
M.append(('perf_overlay', 'on', {'PSPRECOMP_PERF_HUD': '1'}))
for v in (1, 2): M.append(('post_aa', str(v), {'PSPRECOMP_POST_AA': str(v)}))
for v in (1, 2, 3, 4): M.append(('sharpen', str(v), {'PSPRECOMP_SHARPEN': str(v)}))
for v in ('sharp', 'bicubic', 'fsr'): M.append(('upscale', v, {'PSPRECOMP_UPSCALE': v}))
M.append(('brightness', '120', {'PSPRECOMP_BRIGHTNESS': '120'}))
M.append(('contrast', '120', {'PSPRECOMP_CONTRAST': '120'}))
M.append(('saturation', '120', {'PSPRECOMP_SATURATION': '120'}))
M.append(('hdr', 'on', {'PSPRECOMP_HDR': '1'}))
M.append(('hdr_scene', 'on', {'PSPRECOMP_HDR_SCENE': '1'}))
for v in (1, 2, 3):
    M.append(('ssao', str(v), {'PSPRECOMP_SSAO': str(v)}))
    M.append(('contact', str(v), {'PSPRECOMP_CONTACT_SHADOWS': str(v)}))
    M.append(('ssr', str(v), {'PSPRECOMP_SSR': str(v)}))
    M.append(('rt_shadow', str(v), {'PSPRECOMP_VK_RT': str(v)}))
    M.append(('rt_refl', str(v), {'PSPRECOMP_VK_RT_REFL': str(v)}))
    M.append(('rt_refl_nofx', str(v), {'PSPRECOMP_VK_RT_REFL': str(v), 'PSPRECOMP_RT_REFL_FX': '0'}))
for v in (2, 4, 8, 16): M.append(('aniso', str(v), {'PSPRECOMP_ANISO': str(v)}))
for v in (1, 2, 3, 4): M.append(('fsr_sharp', str(v), {'PSPRECOMP_UPSCALE': 'fsr', 'PSPRECOMP_SHARPEN': str(v)}))
res = []
open(OUT+"/empty.ini","w").close()
base_env = dict(os.environ, BT_WINDOW="1920x1080", BT_RENDER_SCALE="2", BT_WIDESCREEN="1", PSPRECOMP_SETTINGS=OUT+"/empty.ini", PSPRECOMP_MODS=WORK+"/mods", DISPLAY=':0', BT_DISPLAY=':0', PSPRECOMP_FPS='240', PSPRECOMP_VSYNC='0', PSPRECOMP_VK_PASSPROF='1')
xa = glob.glob('/run/user/1000/.mutter-Xwaylandauth.*')
if xa: base_env['XAUTHORITY'] = xa[0]
for i, (name, lab, env) in enumerate(M):
    if FILT and FILT not in name: continue
    d = f'{OUT}/{i:03d}_{name}_{lab.replace(" ", "_")}'
    subprocess.run(['rm', '-rf', d]); os.makedirs(d)
    script = d + "/script.txt"
    open(script, "w").write("1000 mark start\n" + "".join("%d shot %s/hud_%02d.tga\n" % (t * 1000, d, t) for t in range(2, 18, 2)) + "18000 quit\n")
    e = dict(base_env); e.update(env)
    t = time.time()
    p = subprocess.run(['python3', '-I', TOOL, 'run', '--work', WORK, '--script', script, '--out', d, '--fps', '240', '--timeout', '200', '--direct'],
                       env=e, capture_output=True, text=True, timeout=400)
    txt = ''
    for f in glob.glob(d + '/*.log'): txt += open(f, errors='replace').read()
    open(d + '/all.txt', 'w').write(p.stdout + p.stderr)
    gpu = [float(x) for x in re.findall(r'GPU ([0-9.]+) ms/frame', txt)]
    fps = [float(x) for x in re.findall(r'\[FPS\] ([0-9.]+) GE frames/s', txt)]
    r = dict(name=name, value=lab, gpu_ms=gpu, fps=fps, secs=round(time.time() - t))
    res.append(r); print(json.dumps(r), flush=True)
    json.dump(res, open(OUT + '/results.json', 'w'))

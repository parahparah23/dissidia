#!/usr/bin/env python3
"""qol-menus screenshots: settings pages (PSPRECOMP_TEST_OPEN_PAGE) or the start menu with a chosen save.
  menu_shots.py settings PAGE OUT.png            e.g. mods / modsinst / netadv / ctrl / ctrladv / gfx / gfxadv
  menu_shots.py start OUTDIR [--ms0 DIR]        title -> load save -> Battle Mode list, screenshots
      --nav down,up,...   a shot after each key (key@MS: held MS ms);  --tag N  N downs, Cross (Mode Select), back, Training;  --comm  Communications > Tag Team Battle screens
  Needs a work folder (MENU_WORK, default ~/dissidia/work_qol_menus) and BT_GPU=1 / BT_WINDOW=960x544 (window shots show the game layer rows and the settings screens).
  --ms0 with a save that has Labyrinth locked: see docs/tag-team.md "Always reachable". Tests never use cloud.ini (battle_test.Game drops it from the ms0 copy).
"""
import os, sys, time, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import battle_test as bt

WORK = os.environ.get('MENU_WORK', os.path.expanduser('~/dissidia/work_qol_menus'))

def boot(out, env, ms0=None):
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out, exist_ok=True)
    if ms0:
        os.environ['BT_MS0'] = ms0
    xv, disp = bt.start_xvfb()
    g = bt.Game(WORK, 30, out, disp, bt.free_port(), extra_env=env)
    g.start()
    return xv, g

def save_shot(g, path, window=False):
    from PIL import Image
    p = os.path.abspath(path); path = p
    g.cmd(('V ' if window else 'S ') + os.path.splitext(p)[0] + '.tga')
    Image.open(os.path.splitext(p)[0] + '.tga').convert('RGB').save(p)

def main():
    mode = sys.argv[1]
    if mode == 'settings':
        page, outp = sys.argv[2], sys.argv[3]
        out = os.path.dirname(os.path.abspath(outp)) + '/run_' + page
        env = {'PSPRECOMP_TEST_OPEN_PAGE': page + ':4', 'PSPRECOMP_NO_SAVE': '1'}
        keys = sys.argv[4] if len(sys.argv) > 4 else ''
        if keys: env['PSPRECOMP_TEST_SETTINGS_KEYS'] = keys
        xv, g = boot(out, env)
        try:
            g.wait_log(r'\[SETTINGS\] menu open', 120)
            time.sleep(2.5)
            g.settle(10)
            save_shot(g, outp, True)
            if keys:   # the runtime presses the keys (one per 0.6 s after 2 s), then another shot
                time.sleep(2.0 + 0.6 * len(keys.split(',')) + 1.5)
                save_shot(g, outp.replace('.png', '_2.png'), True)
        finally:
            g.stop(); xv.terminate()
    elif mode == 'start':
        outd = os.path.abspath(sys.argv[2]); ms0 = None
        if '--ms0' in sys.argv: ms0 = sys.argv[sys.argv.index('--ms0') + 1]
        env = {'PSPRECOMP_MENU_SUBLOG': '1', 'PSPRECOMP_NO_SAVE': '1'}
        xv, g = boot(outd, env, ms0)
        try:
            g.wait_log(r'Debug socket listening', 90)
            end = time.time() + 120
            while time.time() < end:
                g.press('cross'); time.sleep(0.5)
                if any('list dialog opened' in l or 'complete: mode=4' in l for l in g.lines()): break
            else:
                raise RuntimeError('save list never opened')
            time.sleep(0.4); g.press('cross')
            g.wait_log(r'sceUtilitySavedata complete: mode=4 result=0x0+\b', 60)
            time.sleep(2.0); g.settle(20)
            save_shot(g, outd + '/top.png')
            if '--comm' in sys.argv:   # Communications > Tag Team Battle (the 6th row) -> the Group Battle screens at once
                g.step('down', wait=0.6); g.step('down', wait=0.6); g.step('cross', wait=0.8); time.sleep(1.5); g.settle(10)
                for i in range(5): g.step('down', wait=0.5)
                save_shot(g, outd + '/comm_list.png', True)
                g.step('cross', wait=0.8); time.sleep(4.0); g.settle(10)
                save_shot(g, outd + '/comm_1.png', True)
                g.step('cross', wait=0.8); time.sleep(4.0); g.settle(10)   # Create Room ...
                save_shot(g, outd + '/comm_2.png', True)
                for i in range(4):
                    g.step('cross', wait=0.8); time.sleep(3.0); g.settle(10)
                    save_shot(g, outd + '/comm_%d.png' % (i + 3), True)
                return
            g.step('down', wait=0.6); g.step('cross', wait=0.8)   # Battle Mode list
            time.sleep(1.5); g.settle(10)
            save_shot(g, outd + '/battle_list.png', True)
            if '--nav' in sys.argv:   # walk the list with the given keys, a shot after each
                for i, k in enumerate(sys.argv[sys.argv.index('--nav') + 1].split(',')):
                    if '@' in k:   # key@MS: held that long (a slow press: the 13 Dec lobby-close swallow check)
                        kn, ms = k.split('@'); g.press(kn, ms=int(ms)); time.sleep(0.12); g.settle(quiet=0.5)
                    else:
                        g.step(k, wait=0.5)
                    save_shot(g, outd + '/nav_%02d_%s.png' % (i, k.replace('@', '_')), True)
            elif '--tag' in sys.argv:   # the Tag Team Battle row (index 3 on a list without Labyrinth, 4 with it): Mode Select, back, then Training
                idx = int(sys.argv[sys.argv.index('--tag') + 1])
                for i in range(idx): g.step('down', wait=0.5)
                g.step('cross', wait=0.8); time.sleep(2.0); g.settle(10)
                save_shot(g, outd + '/tag_modesel.png', True)
                g.step('circle', wait=0.8); time.sleep(1.5); g.settle(10)
                save_shot(g, outd + '/tag_back.png', True)
                g.step('down', wait=0.6)
                save_shot(g, outd + '/tag_training_row.png', True)
                g.step('cross', wait=0.8); time.sleep(6.0)
                save_shot(g, outd + '/training_start.png', True)
            else:
              for i in range(6):
                g.step('down', wait=0.5)
                save_shot(g, outd + '/battle_list_d%d.png' % (i + 1), True)
        finally:
            g.stop(); xv.terminate()
if __name__ == '__main__':
    main()

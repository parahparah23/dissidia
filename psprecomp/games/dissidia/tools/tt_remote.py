#!/usr/bin/env python3
"""Run tagteam_test.py checks on another machine over ssh (the desktop), headless, and copy each check's directory back.

Used by tagteam_test.py --remote HOST. Everything lives in ~/dissidia/reg_remote/ on the remote (never the user's own work folders, saves, settings or a
running game): tools + replay scripts + relay source (rsync of this tree), a work folder whose data files are symlinks to the remote's ~/dissidia/work (the
generated game data) with its own ms0 (a copy of the local test save) and the runtime copied from the local work folder's build (the SAME binary the local
checks run), the Deck save in saves/deck/ms0, and one out/<run id>/ per run. No cloud.ini / cloud/ anywhere. The games render with SDL's offscreen video
driver on the remote's Mesa GPU (no X server needed: the desktop has no Xvfb), audio is the dummy driver, the process is named regrt.

The remote is used only when idle (probe()): no psprecomp_runtime / play_* / run.sh of the user running, load low, ssh works. Otherwise the caller runs
everything locally."""
import os
import re
import shlex
import subprocess
import time


def port_slots(lo, hi):
    """The port slots this machine may use. With --remote each side gets its own half (TT_SLOT_HALF 0 = this host, 1 = the remote): the locks and free-port tests see one
    machine only, and the LAN beacons of the same slot on the other machine joined its copies to our rooms (27 Dec: mp_rb_age_resim, mp_oppinfo_pages)."""
    mid = (lo + hi) // 2
    return {'0': range(lo, mid), '1': range(mid, hi)}.get(os.environ.get('TT_SLOT_HALF'), range(lo, hi))


BASE = os.environ.get('TT_REMOTE_BASE', 'dissidia/reg_remote')   # relative to the remote's home
SSH = ['ssh', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8', '-o', 'ServerAliveInterval=15', '-o', 'ServerAliveCountMax=4']
PROBE = r'''
cores=$(nproc); load=$(cut -d' ' -f1 /proc/loadavg)
busy=""
for p in /proc/[0-9]*; do
  set -f
  pid=${p#/proc/}; exe=$(readlink $p/exe 2>/dev/null); args=$(tr '\0' ' ' < $p/cmdline 2>/dev/null)
  case "$args" in *reg_remote*) continue;; esac           # (our own earlier run)
  case "$exe" in */psprecomp_runtime) busy="$busy runtime:$pid";; esac
  set -- $args; case "$1 $2" in *play_*.sh*|*tools/run.sh*) busy="$busy $(echo $1_$2 | cut -c1-60)";; esac
done
echo "cores=$cores load=$load busy=[$busy]"
'''


# saves and mods some checks need besides the work folder (env variable of the check: its default place on this machine); copied to <BASE>/host/<variable>, the variable set there
HOST_FILES = {'TT_SHORT_SAVE': '~/dissidia/saves/laptop/ms0', 'TT_ENDER_SAVE': '~/dissidia/saves/ender/ms0', 'TT_DLC_MODS': '~/dissidia/dlclook_mods',
              'PSPRECOMP_TEST_PACK_MODS': '~/dissidia/tt/s2/packmods_bartz', 'PSPRECOMP_TEST_SAVE_DESK': '~/dissidia/tt/s2/saves/desk131/ms0',
              'PSPRECOMP_TEST_SAVE_RP6': '~/dissidia/tt/s2/saves/rp6_slot05/ms0', 'PSPRECOMP_TEST_SAVE_RP6B': '~/dissidia/tt/s2/saves/rp6_1218/ms0',
              'PSPRECOMP_TEST_XDELTA_DIR': '~/dissidia/xdelta'}


class Remote:
    def __init__(self, host, log=print):
        self.host, self.log, self.ok, self.run_id = host, log, False, time.strftime('%H%M%S') + '_%d' % os.getpid()
        self.cores = 0
        self.host_env = {}   # HOST_FILES present here

    def ssh(self, cmd, **kw):
        return subprocess.run(SSH + [self.host, cmd], capture_output=True, text=True, **kw)

    def probe(self, max_load_frac=0.5):
        """(ok, reason): the remote is reachable and idle."""
        try:
            r = self.ssh('bash -s', input=PROBE, timeout=40)
        except subprocess.TimeoutExpired:
            return False, 'ssh probe timed out'
        if r.returncode:
            return False, 'ssh failed (rc %d): %s' % (r.returncode, r.stderr.strip()[:100])
        m = re.search(r'cores=(\d+) load=([\d.]+) busy=\[(.*)\]', r.stdout)
        if not m:
            return False, 'probe gave no answer: ' + r.stdout[:100]
        self.cores = int(m[1])
        # user the desktop may be used while the user plays there (the test games are muted, take no pads and run at low
        # priority); TT_REMOTE_EXCLUSIVE=1: old rule.
        if m[3].strip() and os.environ.get('TT_REMOTE_EXCLUSIVE'):
            return False, 'the user\'s game or another runtime is running there (%s)' % m[3].strip()
        max_load_frac = float(os.environ.get('TT_REMOTE_MAXLOAD', max_load_frac))   # TT_REMOTE_MAXLOAD=2: share it with other low-priority work
        if float(m[2]) > self.cores * max_load_frac:
            return False, 'load %s on %d cores' % (m[2], self.cores)
        return True, 'idle (load %s on %d cores)' % (m[2], self.cores)

    def busy_now(self):
        """'' while the desktop stays free of the user's game (checked every few seconds while checks run there), else the reason (also when ssh fails: the checks then
        go local). Load is not looked at: our own checks make it."""
        try:
            r = self.ssh('bash -s', input=PROBE, timeout=25)
        except subprocess.TimeoutExpired:
            return 'ssh probe timed out'
        m = re.search(r'busy=\[(.*)\]', r.stdout)
        if r.returncode or not m:
            return 'ssh failed (rc %d)' % r.returncode
        return m[1].strip() if os.environ.get('TT_REMOTE_EXCLUSIVE') else ''

    def prepare(self, work, tools_dir, save_b):
        """Sync the tools / runtime / saves. work = the local built work folder (its build/psprecomp_runtime is the binary, its ms0 copy A's save)."""
        tools_dir = os.path.abspath(tools_dir)
        root = os.path.abspath(os.path.join(tools_dir, '..', '..', '..'))   # .../psprecomp
        rt = os.path.realpath(os.path.join(work, 'build', 'psprecomp_runtime'))
        with open(rt, 'rb') as f:   # a mkx.sh work folder: build/psprecomp_runtime is a wrapper script `exec -a NAME .../NAME`, the binary is next to it
            if f.read(2) == b'#!':
                mm = re.search(r'exec -a (\S+)', open(rt, errors='replace').read())
                rt = os.path.join(os.path.dirname(rt), mm[1]) if mm else rt
        ms0 = os.path.realpath(os.path.join(work, 'ms0'))
        h, B = self.host, BASE
        steps = [
            'mkdir -p %s/psprecomp/games/dissidia/tests %s/psprecomp/tools/adhoc_relay %s/work/build %s/saves/deck %s/out' % ((B,) * 5),
        ]
        r = self.ssh(' && '.join(steps))
        if r.returncode:
            return 'mkdir: ' + r.stderr[:200]
        rs = lambda *a: subprocess.run(['rsync', '-a', '-e', ' '.join(SSH)] + list(a), capture_output=True, text=True)
        for src, dst in ((tools_dir + '/', '%s/psprecomp/games/dissidia/tools/' % B), (os.path.join(root, 'games/dissidia/tests/replays') + '/', '%s/psprecomp/games/dissidia/tests/replays/' % B),
                         (os.path.join(root, 'games/dissidia/net_packs.json'), '%s/psprecomp/games/dissidia/' % B),
                         (os.path.join(root, 'tools/adhoc_relay/adhoc_relay.cpp'), '%s/psprecomp/tools/adhoc_relay/' % B), (rt, '%s/work/build/regrt' % B),
                         (ms0 + '/', '%s/work/ms0/' % B), (os.path.abspath(save_b) + '/', '%s/saves/deck/ms0/' % B)):
            ex = ['--exclude', '__pycache__', '--delete'] if src.endswith('/') else []
            r = rs(*ex, src, '%s:%s' % (h, dst))
            if r.returncode:
                return 'rsync %s: %s' % (src, r.stderr[:200])
        self.host_env['PSPRECOMP_TEST_SAVE_B'] = '$HOME/%s/saves/deck/ms0' % B
        for var, src in HOST_FILES.items():
            src = os.path.expanduser(os.environ.get(var, src))
            if not os.path.isdir(src): continue
            self.host_env[var] = '$HOME/%s/host/%s' % (B, var)
            r = rs('--mkpath', '--delete', *(['--include', '*.xdelta', '--exclude', '*'] if var.endswith('XDELTA_DIR') else []), src + '/', '%s:%s/host/%s/' % (h, B, var))
            if r.returncode:
                return 'rsync %s: %s' % (src, r.stderr[:200])
        setup = r'''cd ~/%s/work && for f in ~/dissidia/work/*; do n=$(basename $f); case $n in build|build_*|ms0|cloud*|mods|last_run.log|frame.tga|settings.ini|play.sh) continue;; esac; ln -sfn $f $n; done
printf '#!/bin/bash\nexec -a regrt "$(dirname "$0")/regrt" "$@"\n' > build/psprecomp_runtime; chmod +x build/psprecomp_runtime build/regrt
rm -rf cloud cloud.ini ms0/cloud.ini; test ! -e cloud.ini && test ! -e cloud && echo SETUP_OK''' % B
        r = self.ssh(setup)
        if 'SETUP_OK' not in r.stdout:
            return 'setup: ' + (r.stdout + r.stderr)[-200:]
        return ''

    def command(self, name, args):
        """The remote shell command running one check (a child of the parallel run: result in the exit status, report on stdout)."""
        # nice: the desktop is the user's; SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT: the test games must not open the user's real pad (its input would steer them)
        env = 'nice -n 10 env -u DISPLAY PSPRECOMP_NO_PADS=1 PSPRECOMP_SPECTATE_DEBUG=1 SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0x0001/0x0001 BT_GPU=1 BT_EGL_VENDOR=/usr/share/glvnd/egl_vendor.d/50_mesa.json SDL_AUDIODRIVER=dummy PSPRECOMP_CLOUD=0 TT_CHILD=1 TT_SLOT_HALF=1 ' + os.environ.get('TT_REMOTE_ENV', '')   # TT_REMOTE_ENV='K=V ..': extra variables for the remote checks (e.g. PSPRECOMP_NETSYNC_DUMP=D00)
        # the desktop's second EGL device is its RX 7900; SDL's offscreen driver takes the first, the processor's graphics (3 frames a second with three checks). TT_REMOTE_EGL=N: another one
        env = 'SDL_HINT_EGL_DEVICE=%s ' % os.environ.get('TT_REMOTE_EGL', '1') + env
        # no Vulkan without a window, and the game's OpenGL sends every small batch to the GPU on its own (issue #131's workaround): eight games wait for each other at 5-12 fps instead of 30/120
        env = 'PSPRECOMP_GE_SYNC=off ' + ''.join('%s=%s ' % kv for kv in self.host_env.items()) + env
        out = '$HOME/%s/out/%s' % (BASE, self.run_id)   # (absolute: every command line of the run carries it, kill() finds them by it)
        return 'cd ~/%s && mkdir -p %s && %s python3 psprecomp/games/dissidia/tools/tagteam_test.py --work work --out %s --only %s %s --save-b saves/deck/ms0' % (
            BASE, out, env, out, name, ' '.join(shlex.quote(x) for x in args))

    def start(self, name, args, logfile):
        # The check watches its stdin: it ends when this process is gone, killed or not, and the check's games are stopped (28 Dec: a stopped run left seven games on
        # the desktop for 50 minutes, every other check there drew 3-8 pictures a second). The watcher is in the pattern itself, so it ignores the first signal.
        cmd = 'exec 3<&0; (trap "" TERM; cat <&3; %s) >/dev/null 2>&1 & w=$!; %s; rc=$?; kill -9 $w; exit $rc' % (self.kill_cmd(), self.command(name, args))
        return subprocess.Popen(SSH + [self.host, cmd], stdin=subprocess.PIPE, stdout=logfile, stderr=subprocess.STDOUT, start_new_session=True)

    def fetch(self, out, name):
        """Copy one finished check's dirs (<name>, <name>_retry) into the local out dir (not the running checks': their files come and go under the copy)."""
        src = '%s:%s/out/%s/' % (self.host, BASE, self.run_id)
        r = subprocess.run(['rsync', '-a', '-e', ' '.join(SSH), '--include', '/%s/***' % name, '--include', '/%s_retry/***' % name, '--exclude', '*', src, out + '/'], capture_output=True, text=True)
        if r.returncode not in (0, 24):   # (24: a file vanished meanwhile)
            self.log('remote %s: rsync of %s: rc %d %s' % (self.host, name, r.returncode, r.stderr.strip()[-200:]))
        return r.returncode in (0, 24)

    def kill_cmd(self):
        """Stops everything of this run on the remote (games, python, relay): the run id is in every command line / log path."""
        pat = '%s/out/%s' % (BASE.split('/')[-1], self.run_id)
        return "pkill -f '[%s]%s'; sleep 2; pkill -9 -f '[%s]%s'; true" % (pat[0], pat[1:], pat[0], pat[1:])

    def kill(self):
        self.ssh(self.kill_cmd(), timeout=30)

    def cleanup(self):
        self.kill()
        self.ssh('rm -rf ~/%s/out/%s; rm -f /tmp/bt_x_* 2>/dev/null; true' % (BASE, self.run_id), timeout=60)

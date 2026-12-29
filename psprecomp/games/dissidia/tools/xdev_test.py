#!/usr/bin/env python3
"""Cross-device online test: the SAME scripted tag battle (mp_diverge.py's walk, KO list on the lock-step frame, CPU fill, deterministic input through
the debug socket) with copy A on this host and copy B on a REAL other machine, through a local relay (Internet mode, own port) on this host.
What two copies on one host cannot catch (Windows libm vs Linux, stale heap on a long-running Deck, Android arm64) shows up as a NETSYNC mismatch.

  xdev_test.py --work DIR [--targets desktop,deck,laptop,rp6] [--mode team2|team3|ffa] [--out DIR] [--secs N] [--neg] [--env-b 'K=V ...'] [--probe]
  --all     ONE match with every ready target at once (host + desktop + deck + laptop + rp6 = up to 5 humans, default mode team3 = 3v3, CPU fill, CPU tag-ins,
            KO list on the lock-step frame, played to the result screen); the host is copy A, the targets B.. in the --targets order; every copy must agree
            with copy A (NETSYNC 0 mismatched, line-up, banter, result), plus no stall (--secs budget) and no crash / hang
  --probe   only say which targets are reachable and idle (exit 0)
  --neg     fail-ability check: copy B gets PSPRECOMP_DMATH_OLD=1 when the binary knows it, else PSPRECOMP_NET_PERTURB=600 (a mismatch must be reported;
            the target then PASSes only if it DID mismatch)

Targets (the desktop is woken first with ~/dissidia/tt/s2/wake.sh, Wake-on-LAN through Home Assistant; never touches anything outside its own dir; test saves only, no cloud.ini; muted, nice, no pads):
  desktop  ssh schindler@192.168.2.131, ~/dissidia/xdev/ (runs even while the user plays: nice, dummy audio, PSPRECOMP_NO_PADS=1)
  deck     ssh deck, ~/dissidia/xdev/ (only when no psprecomp_runtime of the user runs there; the cross-built Deck binary, never built on the Deck)
  laptop   ssh schindler@192.168.2.34 ($XDEV_LAPTOP; MAC c4:0f:08:1b:39:29, was .55 until 1 Dec) (Windows, cmd), C:\\Users\\Schindler\\xdev\\ with its own disc0/ms0 copy; the exe is started through a scheduled task
           (a game started from an ssh session dies with it / has no desktop); skipped when a psprecomp_runtime.exe is running
  rp6      Retroid Pocket 6 over wireless adb (APK installed over, test env.txt moved aside afterwards)
Reaching the fight (9 Dec): every copy, the real devices too, gets the fast online start (tools/mp_fast.py: PSPRECOMP_TEST_FAST_BOOT + _FAST_COMM, the host's
lobby record in each settings.ini, presses timed by each copy's log) and --all walks with mp_fast.walk_fast_n (5-row parties as before: MP_FILL_PARTIES=1 unless
PSPRECOMP_XDEV_PARTY=0; CPU rows by fill_parties_fast, XDEV_FILL_OLD=1 = the old fixed-nap presses). MP_WALK=walk = the old title -> Communications walk with fixed naps on every copy (before 9 Dec the real devices always took that walk
while the host copy already booted fast). The device builds must contain the fast online start (main >= 2 Dec).
Binaries: --work/build/psprecomp_runtime (this host + desktop), $XDEV_DECK_BIN (default ~/dissidia/build_devtest_deck/psprecomp_runtime), $XDEV_WIN_EXE
(default ~/dissidia/build_winrt_tt/psprecomp_runtime.exe). All must be built from the same commit (the online build id).
Exit: 0 = every reachable target PASSed (none reachable = 0 with a SKIP line), 1 = a FAIL, 2 = could not run."""
import argparse
import fcntl
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mp_test as m  # noqa: E402
import mp_diverge as d  # noqa: E402
if __name__ == '__main__':   # (mp_fast imports xdev_test: the same module, so its isinstance(c, XCopy) checks see this run's copies)
    sys.modules.setdefault('xdev_test', sys.modules[__name__])

HOST_IP = os.environ.get('XDEV_HOST_IP', '192.168.2.130')
def relay_addr(port):   # XDEV_SERVER=<host:port>: another relay than this host's, for a device outside this network (the RP6 on mobile data)
    return os.environ.get('XDEV_SERVER') or '%s:%d' % (HOST_IP, port)


SSH = ['ssh', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=6', '-o', 'ServerAliveInterval=15', '-o', 'ServerAliveCountMax=6']
WINDIR = 'C:/Users/Schindler/xdev'
TARGETS = {'desktop': {'ssh': 'schindler@192.168.2.131', 'os': 'linux', 'cores': 12},
           'deck': {'ssh': 'deck', 'os': 'linux'},
           'laptop': {'ssh': os.environ.get('XDEV_LAPTOP', 'schindler@192.168.2.34'), 'os': 'win'},
           'rp6': {'os': 'android'},
           'local': {'os': 'local'}}   # a second copy on THIS host (harness development / lobby experiments; not part of the default target list)


def log(msg):
    print('[xdev] ' + msg, file=sys.stderr, flush=True)


def sh(host, cmd, timeout=60, **kw):
    return subprocess.run(SSH + [host, cmd], capture_output=True, text=True, timeout=timeout, **kw)


def binary_of(work):
    p = os.path.realpath(os.path.join(work, 'build', 'psprecomp_runtime'))
    with open(p, 'rb') as f:
        if f.read(2) == b'#!':   # mkx.sh wrapper: `exec -a NAME .../NAME`
            mm = re.search(r'exec -a (\S+)', open(p, errors='replace').read())
            if mm:
                p = os.path.join(os.path.dirname(p), mm[1])
    return p


ANDROID_PKG = 'org.psprecomp.game'
ANDROID_DEV = os.environ.get('XDEV_ANDROID_DIR', '/sdcard/Android/media/%s/game' % ANDROID_PKG)   # (a device whose game lies in the older Android/data/.../files/game: set it)


def find_rp6():
    """adb serial of the RP6 (mdns name adb-c2aba36c..., or 192.168.2.53 / .55 (since 10 Dec) :port, or $XDEV_RP6 = its address); NEVER the Shield (192.168.2.37)."""
    out = subprocess.run(['adb', 'devices'], capture_output=True, text=True, timeout=20).stdout
    want = os.environ.get('XDEV_ANDROID_SERIAL')   # another Android device by its exact serial (on another PC's USB: ssh -N -L 15037:127.0.0.1:5037 PC, ANDROID_ADB_SERVER_PORT=15037, XDEV_ANDROID_SSH=PC)
    if want:
        if any(l.split('\t') == [want, 'device'] for l in out.splitlines()):
            return want
        raise RuntimeError('no Android device %s' % want)
    ips = tuple(x + ':' for x in os.environ.get('XDEV_RP6', '192.168.2.53,192.168.2.55').split(','))
    found = [l.split('\t')[0] for l in out.splitlines() if ('c2aba36c' in l or l.startswith(ips)) and l.rstrip().endswith('device')]
    if found:
        return sorted(found, key=lambda x: (' ' in x, x))[0]
    mm = re.search(r'(\S*c2aba36c\S*)\s', subprocess.run(['adb', 'mdns', 'services'], capture_output=True, text=True, timeout=20).stdout)
    if mm:
        return mm[1]
    raise RuntimeError('RP6 not found over adb')


# ---------------------------------------------------------------- probes: (ok, reason)
LINUX_PROBE = r'''busy=""
for p in /proc/[0-9]*; do
  exe=$(readlink $p/exe 2>/dev/null); args=$(tr '\0' ' ' < $p/cmdline 2>/dev/null)
  case "$exe $args" in *psprecomp_runtime*|*/regrt\ *|*play_*.sh*|*tools/run.sh*) ;; *) continue;; esac
  case "$args" in *probe_marker*) continue;; esac
  case "$(readlink $p/cwd 2>/dev/null)" in */dissidia/xdev/*) continue;; esac   # (an xdev game of ours)
  busy="$busy ${p#/proc/}"
done
echo "$(cut -d' ' -f1 /proc/loadavg) $(nproc) [$busy]"'''


def user_game_running(name):
    """'' while the machine is free of the user's game, else a reason. Ours (cwd under dissidia/xdev/) never counts; an ssh failure counts as busy."""
    r = sh(TARGETS[name]['ssh'], 'bash -s', timeout=30, input=LINUX_PROBE)
    mm = re.search(r'([\d.]+) (\d+) \[(.*)\]', r.stdout)
    if r.returncode or not mm:
        return 'ssh probe failed'
    return mm[3].strip() and 'a game/runtime is running there (pid %s)' % mm[3].strip()


def wake_desktop():
    w = os.environ.get('XDEV_WAKE', os.path.expanduser('~/dissidia/tt/s2/wake.sh'))
    if os.path.exists(w):
        subprocess.run(['bash', w], capture_output=True, timeout=700)


def probe(name):
    t = TARGETS[name]
    try:
        if name == 'desktop':
            wake_desktop()
        if t['os'] == 'linux':
            r = sh(t['ssh'], 'bash -s', timeout=30, input=LINUX_PROBE)
            mm = re.search(r'([\d.]+) (\d+) \[(.*)\]', r.stdout)
            if r.returncode or not mm:
                return False, 'ssh failed'
            load, cores, busy = float(mm[1]), int(mm[2]), mm[3].strip()
            if busy and name == 'deck':
                return False, 'a game/runtime is running on the Deck (pid %s; the user plays)' % busy
            if load > cores * 0.5:
                return False, 'load %.1f on %d cores' % (load, cores)
            return True, 'idle (load %.1f on %d cores%s)' % (load, cores, ', the user\'s game runs there (pid %s)' % busy if busy else '')
        if t['os'] == 'local':
            return True, 'a copy on this host'
        if t['os'] == 'win':
            r = sh(t['ssh'], 'tasklist /fi "imagename eq psprecomp_runtime.exe" /nh', timeout=25)
            if r.returncode:
                return False, 'ssh failed'
            if 'psprecomp_runtime' in r.stdout:
                return False, 'a psprecomp_runtime.exe is running on the laptop'
            return True, 'idle'
        find_rp6()
        return True, 'found over adb'
    except (subprocess.TimeoutExpired, OSError, ValueError, RuntimeError) as e:
        return False, 'probe failed: %s' % e


# ---------------------------------------------------------------- a copy on another machine
class XCopy(m.Copy):
    """Copy B on a real machine. Settings + a test save are staged locally (like m.Copy), pushed to the target's own dir, the game runs there; its stderr log is
    mirrored to self.log (so text() works), the debug socket reached through an ssh -L port forward on this host (PORT[side])."""

    def __init__(self, side, work, out, env, name, run_id, rport):
        super().__init__(side, work, out, env)
        if name == 'rp6':
            rport = 9999
        self.name, self.t, self.run_id, self.rport = name, TARGETS[name], run_id, rport
        self.procs = []
        self.serial = None

    def stage(self):
        ms0 = os.path.join(self.out, 'ms0_' + self.side)
        shutil.rmtree(ms0, ignore_errors=True)
        shutil.copytree(self.env.get('MP_SAVE') or os.path.join(self.work, 'ms0'), ms0, ignore=shutil.ignore_patterns('cloud*', 'SAVEDATA_BACKUP'))
        ini = os.path.join(self.out, 'settings_%s.ini' % self.side)
        with open(ini, 'w') as f:
            f.write('display=window\nfps=%d\nrender_scale=%s\nwidescreen=0\nvoice=en\ncheck_updates=0\nquality=low\nhd_textures=0\nnet_mode=%s\n'
                    % (int(self.env.get('MP_FPS', '30')), self.env.get('MP_RS', '1'), self.env.get('MP_NETMODE', 'internet')))
        return ms0, ini

    def game_env(self, base, paths):
        e = {k: v for k, v in self.env.items() if k.startswith('PSPRECOMP_') or k.startswith('MP_NET')}
        e.update(PSPRECOMP_VK_RECORD='1', PSPRECOMP_SETTINGS=paths['ini'], PSPRECOMP_MS0=paths['ms0'], PSPRECOMP_DISC0=paths['disc0'], PSPRECOMP_ADHOC_MODE=self.env.get('MP_NETMODE', 'internet'),
                 PSPRECOMP_ADHOC_NICK=self.side, PSPRECOMP_DEBUG_PORT=str(self.rport), PSPRECOMP_CHARMOD='0', PSPRECOMP_AUDIO='0', PSPRECOMP_SAVEDATA_AUTO='0', PSPRECOMP_NO_SAVE='1', PSPRECOMP_SPECTATE_DEBUG='1',
                 PSPRECOMP_NET_TRACE='1', PSPRECOMP_CLOUD='0', PSPRECOMP_CROSS_MID='1', PSPRECOMP_NO_PADS='1', SDL_AUDIODRIVER='dummy',
                 PSPRECOMP_TAGTEAM_LOG='1')
        e.setdefault('PSPRECOMP_NETSYNC_EVERY', os.environ.get('PSPRECOMP_NETSYNC_EVERY', '1'))   # as mp_test.Copy: every frame is checked
        e.update(base)
        e.pop('PSPRECOMP_DEBUG_BIND', None)
        return e

    def start(self):
        ms0, ini = self.stage()
        self.env = {**self.env, 'PSPRECOMP_TAGTEAM_TEST_FILL_PLAYERS': '1'}   # (as mp_test.Copy: every copy, #218)
        if m.FAST:   # the same fast online start as the host copy (mp_test.Copy.start): the env + the lobby record lines in settings.ini
            import mp_fast
            fe, fini = mp_fast.fast_env(self.side, m.FAST_MODE[0], bool(self.env.get('MP_FILL')))
            self.env = {**self.env, **fe}
            with open(ini, 'a') as f:
                f.write(''.join(l + '\n' for l in fini))
        if os.path.exists(self.log):
            os.remove(self.log)
        open(self.log, 'w').close()
        fwd = ['-L', '127.0.0.1:%d:127.0.0.1:%d' % (m.PORT[self.side], self.rport)]
        host = self.t.get('ssh')
        if self.t['os'] == 'linux':
            R = 'dissidia/xdev'   # relative to the remote's home
            sh(host, 'mkdir -p %s/work/build %s/run_%s' % (R, R, self.run_id))
            binp = os.environ.get('XDEV_DECK_BIN', os.path.expanduser('~/dissidia/build_devtest_deck/psprecomp_runtime')) if self.name == 'deck' else binary_of(self.work)
            rs = lambda *a: subprocess.run(['rsync', '-a', '-e', ' '.join(SSH)] + list(a), capture_output=True, text=True)
            if self.name == 'deck':   # (a stripped copy: the Deck's /home is nearly full)
                st = os.path.join(self.out, 'deck_runtime')
                if not os.path.exists(st) or os.path.getmtime(st) < os.path.getmtime(binp):
                    subprocess.run(['strip', '-o', st, binp], check=False)
                binp = st if os.path.exists(st) else binp
            for r in (rs(binp, '%s:%s/work/build/psprecomp_runtime' % (host, R)), rs(ms0 + '/', '%s:%s/run_%s/ms0/' % (host, R, self.run_id)),
                      rs(ini, '%s:%s/run_%s/settings.ini' % (host, R, self.run_id))):
                if r.returncode:
                    raise RuntimeError('rsync to %s failed: %s' % (self.name, r.stderr[:200]))
            r = sh(host, 'cd ~/%s/work && for f in ~/dissidia/work/*; do n=$(basename $f); case $n in build|build_*|ms0|cloud*|mods|*.log|frame.tga|settings.ini|play.sh|savemgr_tmp|breakshots) continue;; esac; ln -sfn $f $n; done; chmod +x build/psprecomp_runtime; rm -rf cloud cloud.ini; echo OK' % R)
            if 'OK' not in r.stdout:
                raise RuntimeError('setup on %s failed: %s' % (self.name, r.stderr[:200]))
            home = sh(host, 'echo $HOME').stdout.strip()
            paths = {'ini': '%s/%s/run_%s/settings.ini' % (home, R, self.run_id), 'ms0': '%s/%s/run_%s/ms0' % (home, R, self.run_id), 'disc0': '%s/%s/work/disc0' % (home, R)}
            e = self.game_env({'SDL_VIDEODRIVER': 'offscreen', 'PSPRECOMP_XDEV_RUN': self.run_id}, paths)
            if 'MP_TASKSET' in e:
                e.pop('MP_TASKSET')
            # (exec -a would rename it: bash `exec -a` is a builtin option, not env's; keep the plain name, kill by the run dir in the environment)
            rlog = '%s/%s/run_%s/run.log' % (home, R, self.run_id)
            line = 'cd ~/%s/work && unset DISPLAY WAYLAND_DISPLAY; for j in /usr/share/glvnd/egl_vendor.d/50_mesa.json; do [ -f $j ] && export __EGL_VENDOR_LIBRARY_FILENAMES=$j; done; : > %s; exec nice -n 10 env %s ./build/psprecomp_runtime 2> %s' % (
                R, rlog, ' '.join('%s=%s' % (k, shlex.quote(v)) for k, v in e.items()), rlog)
            if os.environ.get('XDEV_LOG_PIPE') == '1':   # (the old way: the game's stderr IS the ssh channel)
                line = line.rsplit(' 2> ', 1)[0]
                self.procs.append(subprocess.Popen(SSH + fwd + [host, line], stdout=subprocess.DEVNULL, stderr=open(self.log, 'ab'), start_new_session=True))
            else:
                self.procs.append(subprocess.Popen(SSH + fwd + [host, line], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True))
                time.sleep(1.0)
                self.procs.append(subprocess.Popen(SSH + [host, 'tail -F -n +1 %s 2>/dev/null' % rlog], stdout=open(self.log, 'ab'), stderr=subprocess.DEVNULL, start_new_session=True))
        elif self.t['os'] == 'win':
            self.start_win(ms0, ini, fwd)
        else:
            self.start_android(ms0, ini, fwd)

    def adb(self, *a, **kw):
        for _ in range(3):   # wireless adb drops a push / pull now and then
            r = subprocess.run(['adb', '-s', self.serial] + list(a), capture_output=True, text=True, timeout=300, **kw)
            if r.returncode == 0:
                break
            time.sleep(1.5)
        return r

    def start_android(self, ms0, ini, fwd):
        self.serial = find_rp6()
        dev = ANDROID_DEV
        x = '%s/xdev/%s' % (dev, self.run_id)   # (a folder per run: in Android/data adb cannot delete what the game made there, and a push into a leftover ms0 lands one level too deep)
        if not getattr(XCopy, '_installed', False):   # the APK of the tag-slot build (same commit as the other legs); installed over, nothing cleared
            apk = os.environ.get('XDEV_APK', os.path.expanduser('~/dissidia/tt/dissidia_tt.apk'))
            r = self.adb('install', '-r', '--user', 'current', apk)   # (only the profile in use: a plain install adds the app to every profile of the device)
            if 'Success' not in r.stdout:
                raise RuntimeError('adb install failed: %s' % (r.stdout + r.stderr)[-200:])
            XCopy._installed = True
        self.env_old = os.path.join(self.out, 'env.txt.orig')
        if self.adb('pull', dev + '/env.txt', self.env_old).returncode != 0:
            open(self.env_old + '.none', 'w').close()
        else:
            # A test env.txt left behind by an interrupted run is not the user's: saved as "original" it was put back
            # after every later run. Such a file (it points at our xdev/ directories) counts as no original.
            try: txt = open(self.env_old, errors='replace').read()
            except OSError: txt = ''
            if '/xdev/' in txt or 'PSPRECOMP_ADHOC_ROOM=rt' in txt:
                log('rp6: the env.txt on the device is a leftover test file, not the user\'s: it will be removed after the run')
                os.replace(self.env_old, self.env_old + '.leftover'); open(self.env_old + '.none', 'w').close()
        self.adb('shell', 'am force-stop ' + ANDROID_PKG)
        self.adb('shell', 'rm -rf %s/xdev; mkdir -p %s; rm -f %s/last_run.log' % (dev, x, dev))
        for src, dst in ((ms0, x + '/ms0'), (ini, x + '/settings.ini')):
            if self.adb('push', src, dst).returncode:
                raise RuntimeError('adb push failed')
        self.adb('shell', 'chmod -R 777 %s/xdev' % dev)
        e = self.game_env({}, {'ini': x + '/settings.ini', 'ms0': x + '/ms0', 'disc0': ''})
        e.pop('PSPRECOMP_DISC0'); e.pop('PSPRECOMP_NO_PADS'); e.pop('SDL_AUDIODRIVER')
        envf = os.path.join(self.out, 'env.txt.xdev')
        open(envf, 'w').write(''.join('%s=%s\n' % kv for kv in e.items()))
        self.adb('push', envf, dev + '/env.txt')
        self.adb('shell', 'chmod 666 ' + dev + '/env.txt')
        self.adb('forward', 'tcp:%d' % m.PORT[self.side], 'tcp:%d' % self.rport)
        if os.environ.get('XDEV_ANDROID_SSH'):   # the device hangs on another PC's USB: adb's forward listens there, so bring it here (opened now, a port in use before would move the slot)
            self.procs.append(subprocess.Popen(SSH + ['-N'] + ['-L', '127.0.0.1:%d:127.0.0.1:%d' % (m.PORT[self.side], m.PORT[self.side]), os.environ['XDEV_ANDROID_SSH']], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True))
        self.adb('shell', 'input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard')
        self.adb('shell', 'monkey -p %s -c android.intent.category.LAUNCHER 1' % ANDROID_PKG)
        self.procs.append(subprocess.Popen(['adb', '-s', self.serial, 'exec-out', 'tail -F -n +1 %s/last_run.log' % dev], stdout=open(self.log, 'ab'), stderr=subprocess.DEVNULL, start_new_session=True))

    def stop_android(self):
        if not self.serial:
            return
        dev = ANDROID_DEV
        self.adb('shell', 'am force-stop ' + ANDROID_PKG)
        if not getattr(self, 'env_old', None):   # (start failed before the device's env.txt was looked at: nothing of ours is on it)
            return
        if os.path.exists(self.env_old):
            self.adb('push', self.env_old, dev + '/env.txt')
            self.adb('shell', 'chmod 666 ' + dev + '/env.txt')
        else:
            self.adb('shell', 'rm -f ' + dev + '/env.txt')
        self.adb('shell', 'rm -rf %s/xdev' % dev)
        self.adb('forward', '--remove', 'tcp:%d' % m.PORT[self.side])

    def start_win(self, ms0, ini, fwd):
        host = self.t['ssh']
        exe = os.environ.get('XDEV_WIN_EXE', os.path.expanduser('~/dissidia/build_winrt_tt/psprecomp_runtime.exe'))
        sh(host, 'mkdir C:\\Users\\Schindler\\xdev & rmdir /s /q C:\\Users\\Schindler\\xdev\\run_%s' % self.run_id)
        r = sh(host, 'if not exist C:\\Users\\Schindler\\xdev\\disc0 robocopy C:\\Users\\Schindler\\Games\\Dissidia012_tt\\disc0 C:\\Users\\Schindler\\xdev\\disc0 /E /NFL /NDL /NJH /NJS /NP', timeout=1500)
        scp = lambda *a: subprocess.run(['scp', '-q', '-o', 'BatchMode=yes'] + list(a), capture_output=True, text=True, timeout=900)
        sh(host, 'mkdir C:\\Users\\Schindler\\xdev\\run_%s' % self.run_id)
        for src, dst in ((exe, WINDIR + '/psprecomp_runtime.exe'), (ini, '%s/run_%s/settings.ini' % (WINDIR, self.run_id))):
            r = scp(src, '%s:%s' % (host, dst))
            if r.returncode:
                raise RuntimeError('scp to laptop failed: %s' % r.stderr[:200])
        r = scp('-r', ms0, '%s:%s/run_%s/' % (host, WINDIR, self.run_id))
        if r.returncode:
            raise RuntimeError('scp ms0 to laptop failed: %s' % r.stderr[:200])
        w = lambda p: p.replace('/', '\\')
        paths = {'ini': w('%s/run_%s/settings.ini' % (WINDIR, self.run_id)), 'ms0': w('%s/run_%s/ms0_%s' % (WINDIR, self.run_id, self.side)), 'disc0': w(WINDIR + '/disc0')}
        e = self.game_env({}, paths)
        bat = os.path.join(self.out, 'xdev_%s.bat' % self.side)
        with open(bat, 'w', newline='\r\n') as f:
            f.write('@echo off\ncd /d %s\n' % w(WINDIR))
            for k, v in e.items():
                f.write('set "%s=%s"\n' % (k, v))
            f.write('psprecomp_runtime.exe 2> %s\n' % w('%s/run_%s/run.log' % (WINDIR, self.run_id)))
        if scp(bat, '%s:%s/run_%s/run.bat' % (host, WINDIR, self.run_id)).returncode:
            raise RuntimeError('scp bat failed')
        tr = w('%s/run_%s/run.bat' % (WINDIR, self.run_id))
        r = sh(host, 'schtasks /create /tn xdev_%s /tr "%s" /sc once /st 23:59 /it /f & schtasks /run /tn xdev_%s' % (self.run_id, tr, self.run_id))
        if 'SUCCESS' not in r.stdout.upper():
            raise RuntimeError('schtasks failed: %s %s' % (r.stdout[-200:], r.stderr[-200:]))
        ps = ("[Console]::OutputEncoding=[Text.Encoding]::UTF8; $f='%s'; while(!(Test-Path $f)){Start-Sleep 1}; Get-Content -Wait -ReadCount 1 -Encoding UTF8 $f"
              % w('%s/run_%s/run.log' % (WINDIR, self.run_id)))
        self.procs.append(subprocess.Popen(SSH + fwd + [host, 'powershell -NoProfile -Command "%s"' % ps], stdout=open(self.log, 'ab'), stderr=subprocess.DEVNULL, start_new_session=True))

    def shot(self, out, name):
        """A screenshot of this remote copy (debug socket V writes on the target; fetched back). Never fails the run."""
        try:
            from PIL import Image
            tga = os.path.join(out, '%s_%s.tga' % (name, self.side))
            host, o = self.t.get('ssh'), self.t['os']
            if o == 'linux':
                rp = '/tmp/xdev_%s_%s.tga' % (self.side, self.run_id)
                self.cmd('V ' + rp)
                time.sleep(1)
                subprocess.run(['scp', '-q', '-o', 'BatchMode=yes', '%s:%s' % (host, rp), tga], capture_output=True, timeout=60)
            elif o == 'win':
                rp = '%s/run_%s/shot.tga' % (WINDIR, self.run_id)
                self.cmd('V ' + rp.replace('/', '\\'))
                time.sleep(1)
                subprocess.run(['scp', '-q', '-o', 'BatchMode=yes', '%s:%s' % (host, rp), tga], capture_output=True, timeout=60)
            else:
                rp = '%s/xdev/%s/shot.tga' % (ANDROID_DEV, self.run_id)
                self.cmd('V ' + rp)
                time.sleep(1)
                self.adb('pull', rp, tga)
            Image.open(tga).convert('RGB').save(tga[:-4] + '.png')
            os.remove(tga)
        except Exception as e:
            log('shot %s %s failed: %s' % (name, self.side, e))

    def stop(self):
        host = self.t.get('ssh')
        try:
            if self.t['os'] == 'android':
                self.stop_android()
            elif self.t['os'] == 'linux':   # the game was exec'd by the ssh session; its stderr goes to a file, so closing ssh does NOT end it: kill it by the run dir in
                # its environment
                sh(host, "for p in $(pgrep -u $USER -f 'build/psprecomp_runtime'); do tr '\\0' '\\n' < /proc/$p/environ 2>/dev/null | grep -q 'xdev/run_%s' && kill $p; done; true" % self.run_id, timeout=30)
            elif self.t['os'] == 'win':
                sh(host, 'powershell -NoProfile -Command "Get-Process psprecomp_runtime -ErrorAction SilentlyContinue | Where-Object {$_.Path -like \'C:\\Users\\Schindler\\xdev\\*\'} | Stop-Process -Force"; schtasks /end /tn xdev_%s & schtasks /delete /tn xdev_%s /f' % (self.run_id, self.run_id), timeout=40)
        except (subprocess.TimeoutExpired, OSError):
            pass
        for p in self.procs:
            if p.poll() is None:
                try:
                    os.killpg(p.pid, signal.SIGTERM)
                except OSError:
                    pass


def pick_neg_env(binary, kind='auto'):
    if kind == 'perturb':
        return 'PSPRECOMP_NET_PERTURB=600', 'perturb'
    try:
        if b'PSPRECOMP_DMATH_OLD' in open(binary, 'rb').read():
            return 'PSPRECOMP_DMATH_OLD=1', 'dmath'
    except OSError:
        pass
    return 'PSPRECOMP_NET_PERTURB=600', 'perturb'


# ---------------------------------------------------------------- one pair
def run_pair(a, name, out, work, slot, relay_port):
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    room = 'xdev%d_%d' % (slot, os.getpid())
    server = relay_addr(relay_port)
    neg_env, neg_kind = pick_neg_env(binary_of(work), a.neg_kind) if a.neg else ('', '')
    base = {'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_TAGTEAM_LOG': '1', 'PSPRECOMP_TAGTEAM_KOLIST': d.KOLIST[a.mode], 'PSPRECOMP_TAGTEAM_KOLIST_NAT': '1', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME': '1',
            'PSPRECOMP_ADHOC_SPAN': '4', 'MP_NETMODE': 'internet', 'PSPRECOMP_ADHOC_SERVER': server, 'PSPRECOMP_ADHOC_ROOM': room, **kv(a.env)}
    envA = {**base, 'MP_FILL': '1', 'MP_FPS': '30', 'MP_RS': '1', 'PSPRECOMP_ADHOC_PORT': str(48000 + 32 * slot), **kv(a.env_a)}
    envB = {**base, 'MP_SAVE': os.path.abspath(os.path.expanduser(a.save_b)), 'MP_FPS': '30', 'MP_RS': '1', 'PSPRECOMP_ADHOC_PORT': str(48008 + 32 * slot), **kv(neg_env), **kv(a.env_b)}
    m.PORT['A'], m.PORT['B'] = 9600 + 2 * slot, 9601 + 2 * slot
    m.configure_fast(a.mode)   # (the lobby mode the fast start sets up on every copy; mp_test.walk -> mp_fast.walk_fast)
    A = m.Copy('A', work, out, envA)
    B = XCopy('B', work, out, envB, name, '%d_%d' % (slot, os.getpid()), 9601 + 2 * slot)
    res = {'target': name, 'neg': neg_kind}
    bad, ea, eb = [], None, None
    try:
        A.start()
        B.start()
        t0 = time.time()
        m.walk(A, B, 4.0, a.mode, None)
        log('%s: in battle after %.0f s' % (name, time.time() - t0))
        sc = m.load_scale()
        end = time.time() + a.secs * sc
        hard = time.time() + a.secs * max(sc, 1.0) * 3
        last_frames, last_prog, last_chk = None, time.time(), time.time()
        if a.forfeit:
            # As mp_diverge --forfeit / --menu-shot: after a short fight this copy forfeits from the pause menu; then
            # each copy must be back at the menu, and both are screenshot there (the RP6 through adb screencap)
            m.BTN['start'] = 0x8
            m.exercise(A, B, a.forfeit_after)
            fc = {'A': A, 'B': B}[a.forfeit]
            ovl = '[OVL] resident overlay id=2 (menu)'
            n_pre = {c.side: c.text().count(ovl) for c in (A, B)}
            for k in ('start', 'down', 'cross', 'right', 'cross'):
                fc.cmd('B %X 400' % m.BTN[k]); time.sleep(1.5)
            if '[TTPAUSE] frame' not in fc.text() or 'FORFEIT confirmed' not in fc.text():
                fc.cmd('B %X 400' % m.BTN['cross']); time.sleep(1.5)
            fend = time.time() + max(a.menu_shot, 30) * sc
            for c in (A, B):
                while time.time() < fend and c.text().count(ovl) <= n_pre[c.side]:
                    time.sleep(1.0)
                back = c.text().count(ovl) > n_pre[c.side]
                log('%s: copy %s back at the menu %s' % (name, c.side, back))
                if not back: bad.append('FORFEIT: copy %s did not get back to the menu' % c.side)
            time.sleep(8 * sc)
            m.shot(A, out, 'menu')
            if isinstance(B, XCopy) and B.serial:
                with open(os.path.join(out, 'menu_B.png'), 'wb') as f:
                    subprocess.run(['adb', '-s', B.serial, 'exec-out', 'screencap', '-p'], stdout=f, timeout=60)
            else:
                m.shot(B, out, 'menu')
            res['forfeit'] = True
            raise StopIteration
        while True:
            m.exercise(A, B, 5)
            if name == 'deck' and time.time() - last_chk > 40:   # the user may start their game on the Deck meanwhile: leave at once
                last_chk = time.time()
                why = user_game_running(name)
                if why and 'ssh probe failed' not in why:
                    bad.append('SKIPPED-BUSY: %s' % why)
                    break
            texts = [c.text() for c in (A, B)]
            if all(any(d.RESULT_RE.match(l) for l in t.splitlines()) for t in texts) and all('[NETSYNC] so far' in t for t in texts):
                break
            ex = [d.extract(t, 'X') for t in texts]
            if any(e['mismatch_lines'] or (e['netsync'] or (0, 0))[1] for e in ex):
                log('%s: mismatch seen: ending the fight now' % name)
                break
            now = time.time()
            frames = tuple((e['netsync'] or (0, 0))[0] for e in ex)
            if frames != last_frames:
                last_frames, last_prog = frames, now
            if now >= hard or (now >= end and now - last_prog > 60):
                break
        time.sleep(6)
        ea, eb = d.extract(A.text(), 'A'), d.extract(B.text(), 'B')
        bad = d.compare(ea, eb, a.min_frames, False)
        if 'Google Drive sync on' in A.text() + B.text():
            bad.append('CLOUD: a copy synced to Google Drive')
    except StopIteration:
        pass
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
        bad.append('run failed: %s' % e)
        log('%s: run failed: %s' % (name, e))
    finally:
        A.stop()
        B.stop()
        if sys.platform != 'win32':
            subprocess.run(['pkill', '-f', 'run.sh %s' % work], capture_output=True) if False else None
    if any(x.startswith('SKIPPED-BUSY') for x in bad):
        return {'target': name, 'neg': neg_kind, 'verdict': 'SKIP', 'A': None, 'B': None, 'bad': bad, 'lineup': False, 'banter': False, 'result': False}
    mism = bool(bad) and any(x.startswith(('NETSYNC: copy', 'DESYNC')) and ('mismatched' in x or 'DESYNC' in x) for x in bad)
    if a.neg:
        verdict = 'PASS(neg: mismatch detected via %s)' % neg_kind if mism else 'FAIL(neg: no mismatch detected via %s)' % neg_kind
    else:
        verdict = 'FAIL' if bad else 'PASS'
    res.update(verdict=verdict, A=ea and ea['netsync'], B=eb and eb['netsync'], bad=bad,
               lineup=ea and eb and ea['lineup'] == eb['lineup'] and bool(ea['lineup']), banter=ea and eb and ea['banter'] == eb['banter'],
               result=ea and eb and ea['result'] == eb['result'] and bool(ea['result']))
    return res


# ---------------------------------------------------------------- one match with every machine (--all)
SIDES = 'ABCDEF'
PARTY_B = (1, 3)   # copy indexes that choose Party B (A, C, E: Party A); with 5 humans a 3v3 has 3 + 2 and one CPU


def enter_lit(c, out, tries=4):
    """True when the Battle Lobby's Enter Battle button is the highlighted one (a big saturated-blue area; the grey one is not). A slow copy's screenshot
    can catch a half-drawn frame: up to `tries` shots, any lit one counts."""
    from PIL import Image
    for k in range(tries):
        try:
            (c.shot(out, 'sel') if isinstance(c, XCopy) else m.shot(c, out, 'sel'))
            im = Image.open(os.path.join(out, 'sel_%s.png' % c.side)).convert('RGB')
            im.thumbnail((240, 136))
            n = sum(1 for r, g, b in list(im.get_flattened_data() if hasattr(im, 'get_flattened_data') else im.getdata()) if r < 110 and g < 100 and b > 170)
            if n > 120:
                return True
        except Exception:
            pass
        time.sleep(1.5)
    return False


def walk_all(cs, mode, shots):
    """mp_test.walk() for N copies: copy 0 creates the room, the others join one after the other, each takes a party, everybody picks a character."""
    m.SCALE = m.load_scale()
    a = cs[0]
    nap = m.nap
    for c in cs:
        m.wait(lambda: 'Debug socket listening' in c.text(), 150, 'debug socket ' + c.side)
    for c in cs:
        end = time.time() + 150 * m.SCALE
        while not ('list dialog opened' in c.text() or 'complete: mode=4' in c.text()):
            if time.time() > end:
                raise RuntimeError('the save list never opened (%s)' % c.side)
            c.press('cross', gap=1.0)
        time.sleep(0.6)
        c.press('cross')
    for c in cs:
        m.wait(lambda: 'complete: mode=4 result=0x00000000' in c.text(), 90, 'save load ' + c.side)
    nap(15)
    for c in cs:
        c.press('down', 'down', 'cross', gap=1.2)          # Communications Mode
    nap(2)
    for c in cs:
        c.press('up', 'cross', gap=1.2)                    # Tag Team Battle
    nap(2)
    for c in cs:
        c.press(*m.MENU_MODE_KEYS[mode], gap=0.5)
    for c in cs:
        c.press('cross', gap=1.2)
    nap(4)
    a.press('cross'); nap(4)                                # host: Create Room (Custom)
    for c in cs[1:]:
        c.press('down', 'down', 'cross'); nap(6)            # Search for a Room
        c.press('cross'); nap(6)                            # request entry
    m.shot(a, shots, 'room')
    a.press('up', 'cross'); nap(2)                          # Start Group Battle -> YES
    a.press('cross'); nap(10)
    a.press('cross')                                        # host: Party A
    for i, c in enumerate(cs[1:], 1):
        time.sleep(1.5)
        c.press(*(['right'] if i in PARTY_B else []) + ['cross'], gap=0.8)
    nap(12 + 2 * len(cs))
    m.shot(a, shots, 'partyselect')
    if '[TTFMT] battle format dialog answered' not in a.text():
        a.press('cross')
    nap(5)
    m.shot(a, shots, 'setup')
    own = lambda c: c.text().count("is this player's own")
    for i, c in enumerate(cs):   # one copy at a time, each step confirmed by the log (a slow copy loses presses made while its picker loads)
        n0 = own(c)
        for attempt in range(5):
            c.press('cross', gap=0.5)                       # the 1st slot -> Player Select
            nap(4 + 3 * attempt)
            if i:
                c.press(*(['right'] * i), gap=0.5)          # a different character each
            c.press('cross', gap=2.0)                       # the character
            nap(2)
            c.press('cross', gap=0.5)                       # YES
            try:
                m.wait(lambda: own(c) > n0, 12 + 8 * attempt, 'pick registered ' + c.side)
                break
            except RuntimeError:
                m.shot(c, shots, 'pickfail') if not isinstance(c, XCopy) else c.shot(shots, 'pickfail')
        else:
            raise RuntimeError('copy %s never registered its character pick' % c.side)
        nap(2)
    fill_parties(cs, shots)
    lobby_enter(cs, shots)


def fill_parties(cs, shots, team_size=5):
    """A real lobby's parties: 5 characters per team (the humans' picks + CPU rows, which become the reserves). The first human of each team adds CPU rows
    ("Add a character (L: Add CPU)" on the free row: L, then Player Select -> a character -> YES) until the team has team_size rows. PSPRECOMP_XDEV_PARTY=0: skip.
    Since 9 Dec this runs fill_parties_fast (presses timed by the log); XDEV_FILL_OLD=1 = the fixed-nap presses below."""
    if os.environ.get('PSPRECOMP_XDEV_PARTY') == '0':
        return
    if os.environ.get('XDEV_FILL_OLD') != '1':
        return fill_parties_fast(cs, shots, team_size)
    own = lambda c: c.text().count("is this player's own")
    for team in (0, 1):
        members = [c for i, c in enumerate(cs) if (i in PARTY_B) == bool(team)]
        if not members:
            continue
        c = members[0]
        for k in range(team_size - len(members)):
            n0 = c.text().count('as a CPU (Add CPU)')
            for attempt in range(4):
                if attempt == 0 and k == 0 and len(members) > 1:   # humans of the team are rows of its party already: the free row is below them
                    c.press(*(['down'] * (len(members) - 1)), gap=0.5)
                c.press('down', gap=0.6) if attempt else None
                c.press('l', gap=0.5)
                m.nap(4 + 2 * attempt)
                c.press(*(['right'] * (1 + k + 3 * team)), gap=0.4)
                c.press('cross', gap=1.5)                   # the character
                m.nap(2)
                c.press('cross', gap=0.5)                   # YES
                m.nap(2)
                try:
                    m.wait(lambda: c.text().count('as a CPU (Add CPU)') > n0, 10, 'cpu row ' + c.side)
                    break
                except RuntimeError:
                    (c.shot(shots, 'cpufail') if isinstance(c, XCopy) else m.shot(c, shots, 'cpufail'))
            else:
                raise RuntimeError('copy %s could not add CPU row %d' % (c.side, k))
            log('party: %s added CPU row %d (team %d)' % (c.side, k + 1, team))
        for _ in range(4):   # a picker / YES dialog still open (the last row's answer was lost): confirm it
            m.nap(2)
            st = gb_state(c)
            if not st or st[2] == 7:
                break
            c.press('cross', gap=1.5); m.nap(3)
        (c.shot(shots, 'party') if isinstance(c, XCopy) else m.shot(c, shots, 'party'))


def fill_parties_fast(cs, shots, team_size=5):
    """fill_parties driven by the copy's log (9 Dec): for each CPU row the first human of the team walks the cursor onto the free row (Down until the last
    `[TTGB] setup screen` line shows column 0, row = rows filled so far), presses L (Add CPU) until Player Select is up (state 5), then the same Right presses as
    fill_parties (a different character per row) and Cross until the copy logs `added as a CPU (Add CPU)`; a Player Select that opens again after the row was
    added (a Cross that crossed the log) is closed with Circle. No load-scaled naps: the presses wait for the copy's own state. XDEV_FILL_OLD=1: fill_parties."""
    if os.environ.get('PSPRECOMP_XDEV_PARTY') == '0':
        return
    added = lambda c: c.text().count('as a CPU (Add CPU)')
    for team in (0, 1):
        members = [c for i, c in enumerate(cs) if (i in PARTY_B) == bool(team)]
        if not members:
            continue
        c = members[0]
        for k in range(team_size - len(members)):
            row = len(members) + k
            n0 = added(c)
            end = time.time() + 60 * max(1.0, m.SCALE)
            last, rights, done_at, tries = 0.0, False, None, 0
            while time.time() < end:
                more = added(c) > n0   # before the state (mp_fast.pick_fighters: a Circle on the list asks to leave)
                st = gb_state(c)
                now = time.time()
                if more:
                    if done_at is None:
                        done_at = now
                    if st and st[2] == 5 and now - last > 1.5:   # reopened by a late Cross: back to the list
                        c.press('circle', gap=0.1); last = now
                    elif st and st[2] == 7 and now - done_at > 0.3:
                        break
                elif st and st[2] == 7 and now - last > 1.5:
                    if st[0] != 0 or st[1] != row:
                        c.press('down' if (st[0] == 0 and st[1] < row) else 'up', gap=0.25)
                    else:
                        c.press('l', gap=0.1); rights = False
                    last = time.time()
                elif st and st[2] == 5 and now - last > 1.2:
                    if not rights:
                        time.sleep(1.0)   # (the picker's first frames drop presses; it opens on the last character, which is in the party already)
                        c.press(*(['right'] * (1 + k + 3 * team)), gap=0.3)
                        rights, tries = True, 0
                    elif tries >= 2:   # two Crosses refused: the character is taken (or a Right was lost): the next one
                        c.press('right', gap=0.3)
                        tries = 0
                    c.press('cross', gap=0.1)
                    tries += 1
                    last = time.time()
                time.sleep(0.15)
            else:
                (c.shot(shots, 'cpufail') if isinstance(c, XCopy) else m.shot(c, shots, 'cpufail'))
                raise RuntimeError('copy %s could not add CPU row %d (state %s)' % (c.side, k, gb_state(c)))
            log('party: %s added CPU row %d (team %d)' % (c.side, k + 1, team))
        (c.shot(shots, 'party') if isinstance(c, XCopy) else m.shot(c, shots, 'party'))

TTGB_RE = re.compile(r'\[TTGB\] setup screen \w+: column (\d+) row (\d+) state (\d+)')


def gb_state(c):
    """(column, row, state) of the last `[TTGB] setup screen` line of the copy's log (state 7 = the list, 5 = a picker / YES dialog; row 5 = Enter Battle), or None."""
    last = None
    for mm in TTGB_RE.finditer(c.text()):
        last = mm
    return tuple(int(x) for x in last.groups()) if last else None


def ls_frames(c):
    f = [int(x) for x in re.findall(r'\[NETSYNC\] so far: frames compared (\d+)', c.text())]
    return max(f) if f else 0


def in_battle(c):
    return any(x in c.text() for x in m.IN_BATTLE)


def lobby_cursor(cs, shots, end):
    """Every copy's cursor onto Enter Battle (row 5, list state 7): one Down at a time, the next one when the copy's own [TTGB] line shows another row, or after 3 s (a press lost in a slow frame)."""
    log('lobby: walking every cursor onto Enter Battle')
    last_down = {}   # side -> (time of the last Down, the row it was pressed on)
    while time.time() < end:
        st = [gb_state(c) for c in cs]
        if all(s and s[1] == 5 and s[2] == 7 for s in st) or any(in_battle(c) for c in cs):
            return
        for c, s in zip(cs, st):
            t, row = last_down.get(c.side, (0, -1))
            if s and s[2] == 7 and s[1] != 5 and (s[1] != row or time.time() - t > 3.0):
                c.press('down', gap=0.3)
                last_down[c.side] = (time.time(), s[1])
        time.sleep(0.2)
    for c in cs:
        (c.shot(shots, 'lobby_stuck') if isinstance(c, XCopy) else m.shot(c, shots, 'lobby_stuck'))
    raise RuntimeError('lobby: cursor never reached Enter Battle: %s' % ', '.join('%s=%s' % (c.side, gb_state(c)) for c in cs))


def lobby_down(cs, shots, secs=60.0):
    """lobby_cursor for the older walks (mp_fast, mp_test, mp_party5): an older build logs no state line and gets five blind Downs (one lost in a slow frame opens another row's picker)."""
    if all(gb_state(c) for c in cs):
        return lobby_cursor(cs, shots, time.time() + secs)
    for c in cs:
        c.press('down', 'down', 'down', 'down', 'down', gap=0.5)


def lobby_enter(cs, shots):
    """The Battle Lobby -> battle step for N copies, driven by each copy's own log (never blind): 1. every copy walks its cursor onto Enter Battle (row 5, list state 7:
    a Down only when the last [TTGB] line says the cursor is on another row and the previous Down was seen); 2. the MEMBERS press Enter Battle first (Cross only while the
    log says row 5 / state 7), the host (cs[0]) only when every member is on Enter Battle and has pressed it; 3. a laggard that is still on the lobby list after 60 s gets
    another Cross (log-confirmed). A slow copy is waited for by its state, not a timer."""
    t0 = time.time()
    end = t0 + 240 * m.SCALE
    lobby_cursor(cs, shots, end)
    log('lobby: all cursors on Enter Battle after %.0f s (%s)' % (time.time() - t0, ', '.join('%s=%s' % (c.side, gb_state(c)) for c in cs)))
    for c in cs:
        (c.shot(shots, 'before_enter') if isinstance(c, XCopy) else m.shot(c, shots, 'before_enter'))
    pressed = {}
    for c in cs[1:] + cs[:1]:   # members first, the host last
        s = gb_state(c)
        if s and s[1] == 5 and s[2] == 7:
            c.press('cross', gap=0.2)
            pressed[c.side] = time.time()
            log('lobby: %s pressed Enter Battle' % c.side)
        m.nap(2 if c is not cs[0] else 0)
    while time.time() < end:
        busy = [c for c in cs if not in_battle(c)]
        if not busy:
            log('lobby: every copy is in the battle after %.0f s' % (time.time() - t0))
            return
        m.nap(3)
        for c in busy:
            s = gb_state(c)
            if s and s[1] == 5 and s[2] == 7 and time.time() - pressed.get(c.side, 0) > 60:
                c.press('cross', gap=0.2)
                pressed[c.side] = time.time()
                log('lobby: %s still on the list, Enter Battle pressed again (%s)' % (c.side, s))
    busy = [c for c in cs if not in_battle(c)]
    for c in busy:
        (c.shot(shots, 'stuck') if isinstance(c, XCopy) else m.shot(c, shots, 'stuck'))
    raise RuntimeError('the battle never started (%s)' % ', '.join('%s=%s' % (c.side, gb_state(c)) for c in busy))


def exercise_all(cs, secs):
    i = 0
    for _ in m.battle_nap(cs[0], secs):
        for k, c in enumerate(cs):
            kind, arg = m.MOVES[(i + 3 * k) % len(m.MOVES)]
            try:
                c.cmd(('A ' if kind == 'A' else 'A2 ' if kind == 'R' else 'B ') + arg)
                # the human target switch (L), as mp_diverge --lpress: every MP_LEVERY-th move of each copy (MP_LEVERY=0: none)
                lev = int(os.environ.get('MP_LEVERY', '3'))
                if lev > 0 and (i + k) % lev == lev - 1:
                    c.cmd('B %s 150' % os.environ.get('MP_LMASK', '100'))
            except OSError:
                pass
        i += 1
        m.fnap(0.7)


# --mode plain: the plain Group Battle (comm pad link, comm_battle.cpp): 2 humans fight, the others watch (role 1);
# Tournament format, so copies are fighters in some fights and watchers in others. Each fight ends by
# PSPRECOMP_NETLINK_TEST_KO=<frame> (--plain-ko) and a hit.
PLAIN_BAD = ((r'\[NETLINK\] battle ends at frame \d+: [^\n]*', 'QUIT (a copy left the fight / the Group Battle early)'),
             (r'\[OVL\] resolve [^\n]*MISSING[^\n]*', 'OVL MISSING'), (r'\[LOOKUP_MISS\] addr=0x(?!DEADBEEF)[^\n]*', 'LOOKUP_MISS (0xDEADBEEF = the boot self-test, not counted)'),
             (r'[^\n]*the battles differ[^\n]*', 'DESYNC'), (r'Segmentation fault|SIGSEGV|abort\(\)|terminate called', 'CRASH'),
             (r'\[TASKPOOL\] DOUBLE free[^\n]*', 'TEXT POOL DOUBLE FREE (with PSPRECOMP_TASKPOOL_LOG=1; the ring overflows: FUN_0887DA08 hang)'))


def plain_status(c):
    t = c.text()
    n = lambda rx: len(re.findall(rx, t))
    st = re.findall(r'\[NETLINK\] (?:watching )?frame (\d+): (\d+) checks agreed', t)
    return {'fights': n(r'\[NETLINK\] battle starts:'), 'watched': n(r'\[NETLINK\] battle starts: watching'), 'kos': n(r'\[NETLINK\] test KO'),
            'fight_over': n(r'\[NETLINK\] fight over'), 'alone': n(r"the other copy's fight is over; this copy plays its finish"),
            'differs': n(r'\[ROLLBACK\] check at frame \d+ differs') + n(r'\[NETLINK\] watching: state after frame \d+ differs'),
            'resyncs': n(r'\[ROLLBACK\] resync from frame') + n(r'\[ROLLBACK\] resync: serving'), 'lag_waits': n(r'\[NETLINK\] rollback: waiting at frame'),
            'checks': sum(int(b) for _, b in st[-1:]), 'rb': n(r'\[ROLLBACK\] the battle proper runs') > 0}


def plain_in_fight(t):
    """True while the copy is in a fight (as fighter or watcher): its last '[NETLINK] battle starts' comes after the last finish line (battle phase 4..8: the KO
    and the winner's pose, which waits for Cross, then the way out)."""
    st = t.rfind('[NETLINK] battle starts:')
    if st < 0:
        return False
    return st > max(t.rfind('battle phase %d:' % ph) for ph in range(4, 9))


def run_plain(a, cs, names, out, res, desc):
    bad, st = [], []
    t_b = time.time()
    hard = t_b + a.secs * 3
    last_sig, last_change = None, time.time()
    shoot = lambda c, nm: (c.shot(out, nm) if isinstance(c, XCopy) else m.shot(c, out, nm))
    want = a.fights or len(cs) - 1
    log('plain: %d fights wanted (%d copies)' % (want, len(cs)))
    sizes, grew, probed = {}, {c.side: time.time() for c in cs}, set()
    try:
        while True:
            fighting = [c for c in cs if plain_in_fight(c.text())]
            menus = [c for c in cs if c not in fighting]
            if fighting:   # the pad moves only where this copy fights (or watches); never in the menus (a held Circle there = "Cancel wireless")
                exercise_all(fighting, 3)
            else:
                time.sleep(3)
            for c in menus:   # result screens, Opponent Info (2 pages: Cross, Cross) and the next pairing wait for Cross
                try:
                    c.cmd('B %X 120' % m.BTN['cross'])
                except OSError:
                    pass
            now = time.time()
            for c in cs:   # a copy whose log stopped growing while the others go on: say so once, with its threads' kernel states (Linux targets)
                sz = os.path.getsize(c.log) if os.path.exists(c.log) else 0
                if sz != sizes.get(c.side):
                    sizes[c.side], grew[c.side] = sz, now
                elif now - grew[c.side] > 25 and c.side not in probed and any(now - grew[o.side] < 10 for o in cs if o is not c):
                    probed.add(c.side)
                    why = 'log silent for %.0f s (others go on)' % (now - grew[c.side])
                    if isinstance(c, XCopy) and c.t['os'] == 'linux':
                        r = sh(c.t['ssh'], "for p in $(pgrep -u $USER -f 'build/psprecomp_runtime'); do tr '\\0' '\\n' < /proc/$p/environ 2>/dev/null | grep -q 'xdev/run_%s' || continue; "
                               "echo pid $p; for t in /proc/$p/task/*; do echo \"$(cat $t/comm) $(cut -d' ' -f3 $t/stat) $(cat $t/wchan)\"; done; done" % c.run_id, timeout=30)
                        open(os.path.join(out, 'silent_%s_threads.txt' % c.side), 'w').write(r.stdout)
                        why += '; threads (name state wchan) in silent_%s_threads.txt: %s' % (c.side, ' | '.join(r.stdout.split('\n')[:6]))
                    log('%s %s: %s' % (c.side, getattr(c, 'name', 'host'), why))
                    shoot(c, 'silent_' + c.side)
                    res.setdefault('silent', []).append('%s %s: %s' % (c.side, getattr(c, 'name', 'host'), why))
            texts = [c.text() for c in cs]
            for c, t in zip(cs, texts):
                for rx, what in PLAIN_BAD:
                    hit = re.search(rx, t)
                    if hit:
                        bad.append('%s: %s %s: %s' % (what, c.side, getattr(c, 'name', 'host'), hit.group(0)[:200]))
            if bad:
                for c in cs:
                    shoot(c, 'bad_' + c.side)
                break
            st = [plain_status(c) for c in cs]
            sig = tuple(s['fights'] for s in st)
            now = time.time()
            if sig != last_sig:
                last_sig, last_change = sig, now
                log('plain: fights seen per copy %s (watched %s), %.0f s' % (sig, tuple(s['watched'] for s in st), now - t_b))
            if min(sig) >= want + 1 and max(sig) == min(sig):   # N fights done (the next one started on every copy)
                break
            if now - last_change > 60 and min(sig) >= want and max(sig) == min(sig) and not fighting:   # the Group Battle ended after the last fight (no next start; no copy still in it: a long --plain-ko fight plays on)
                break
            if now - last_change > (150 if not fighting else max(150, a.secs)):   # (in a fight: a long --plain-ko fight is no stall before --secs)
                bad.append('STALL: no new fight on any copy for 150 s (fights per copy %s)%s' % (sig, ''.join('; SILENT ' + x for x in res.get('silent', []))))
                for c in cs:
                    shoot(c, 'stall_' + c.side)
                break
            if now >= hard:
                bad.append('STALL: %d fights not done in %.0f s (fights per copy %s)' % (want, a.secs * 3, sig))
                break
        res['battle_secs'] = round(time.time() - t_b)
        time.sleep(8)
        st = [plain_status(c) for c in cs]
        if len(set(s['fights'] for s in st)) > 1 and not bad:
            bad.append('the copies saw different numbers of fights: %s' % ', '.join('%s=%d' % (c.side, s['fights']) for c, s in zip(cs, st)))
        if cs[0].proc and cs[0].proc.poll() is not None:
            bad.append('CRASH: the host game exited (%s)' % cs[0].proc.returncode)
        for c in cs:
            t = c.text()
            if 'Google Drive sync on' in t:
                bad.append('CLOUD: %s synced to Google Drive' % c.side)
            if not t.strip():
                bad.append('%s: empty log' % c.side)
    except (RuntimeError, OSError) as e:
        bad.append('run failed: %s' % e)
        st = [plain_status(c) for c in cs]
    finally:
        for c in cs:
            c.stop()
    res.update(verdict='FAIL' if bad else 'PASS', bad=bad, per=[{'side': c.side, 'target': getattr(c, 'name', 'host'), **s} for c, s in zip(cs, st)], frames=None)
    return res


def run_all(a, names, out, work, slot, relay_port):
    kv = lambda s: dict(x.split('=', 1) for x in s.split() if '=' in x)
    room = 'xall%d_%d' % (slot, os.getpid())
    m.configure_fast(a.mode)
    plain = a.mode == 'plain'
    if a.mode == 'ffa':   # the online free-for-all's own players screen (the real flow), not the old sides flow: that one stalled the host on
        os.environ.setdefault('MP_FFA_MENU', '1')   # "Preparing for online battle..." (Party Select never came up). MP_FFA_MENU=  (empty) keeps the old presses.
    ffa_menu = a.mode == 'ffa' and bool(os.environ.get('MP_FFA_MENU'))   # (the host's Mode Select must open too: the fast start skips it unless TTMENUS_TEST, and the room then goes
    #                                                                          out with no game type, so the members never get the players screen; mp_menus.py runs the same way)
    ko = {'PSPRECOMP_NETLINK_TEST_KO': str(a.plain_ko), 'PSPRECOMP_NETLINK_TEST_KO_SLOT': 'alt', 'PSPRECOMP_NET_LINK_LOG': '1'} if plain else \
         {'PSPRECOMP_TAGTEAM_KOLIST': d.KOLIST[a.mode], 'PSPRECOMP_TAGTEAM_KOLIST_NAT': '1', 'PSPRECOMP_TAGTEAM_KOLIST_LSFRAME': '1'}
    base = {'PSPRECOMP_CLOUD': '0', 'PSPRECOMP_TAGTEAM_LOG': '1', **ko,
            'PSPRECOMP_ADHOC_SPAN': '4', 'MP_NETMODE': 'internet', 'PSPRECOMP_ADHOC_SERVER': relay_addr(relay_port), 'PSPRECOMP_ADHOC_ROOM': room, 'MP_FPS': '30', 'MP_RS': '1', **({'PSPRECOMP_TTMENUS_TEST': '1'} if ffa_menu else {}), **kv(a.env)}
    cs = []
    for i, n in enumerate([None] + names):
        side = SIDES[i]
        m.PORT[side] = 9600 + 2 * slot + 20 * i
        e = {**base, 'PSPRECOMP_ADHOC_PORT': str(48000 + 32 * slot + 8 * i)}
        if a.fps:   # --fps: one rate per copy (host, then the targets in order); 1000 = Unlocked; a shorter list repeats its last entry
            fl = a.fps.split(',')
            e['MP_FPS'] = fl[min(i, len(fl) - 1)]
        sv = a.saves.split(',') if a.saves else None   # one ms0 per copy, host first; a shorter list repeats its last entry
        if sv:
            e['MP_SAVE'] = os.path.abspath(os.path.expanduser(sv[min(i, len(sv) - 1)]))
        if i == 0:
            cs.append(m.Copy(side, work, out, {**e, 'MP_FILL': '1', **kv(a.env_a)}))
        else:
            if not sv:
                e['MP_SAVE'] = os.path.abspath(os.path.expanduser(a.save_b))
            if n == 'local':
                cp = m.Copy(side, work, out, {**e, **kv(a.env_b)})
                cp.name = 'local'
                cs.append(cp)
                continue
            cs.append(XCopy(side, work, out, {**e, **kv(a.env_b)}, n, '%d_%d' % (slot, os.getpid()), m.PORT[side]))
    desc = ', '.join('%s=%s' % (c.side, getattr(c, 'name', 'host')) for c in cs)
    res = {'targets': names, 'desc': desc}
    bad, exs = [], []
    t0 = time.time()
    try:
        for c in cs:
            c.start()
            time.sleep(2)
        if m.FAST:   # the fast online start on every copy, presses timed by each copy's log (MP_WALK=walk: walk_all, the old title walk)
            import mp_fast
            if os.environ.get('PSPRECOMP_XDEV_PARTY') != '0' and not plain:   # (the plain Group Battle has no CPU rows)
                os.environ.setdefault('MP_FILL_PARTIES', '1')   # (the 5-row parties walk_all made)
            mp_fast.walk_fast_n(m, cs, a.mode, out)
        else:
            walk_all(cs, a.mode, out)
        log('all: in battle after %.0f s (%s)' % (time.time() - t0, desc))
        if plain:
            return run_plain(a, cs, names, out, res, desc)
        if a.lobby:   # the lobby -> battle step only: every copy must log lock-step frames (NETSYNC compared > 0)
            end_f = time.time() + 90 * m.SCALE
            while time.time() < end_f and not all(ls_frames(c) > 0 for c in cs):
                m.nap(2)
            res['frames'] = {c.side: ls_frames(c) for c in cs}
            log('lobby: lock-step frames %s' % res['frames'])
            if not all(ls_frames(c) > 0 for c in cs):
                bad.append('no lock-step frame > 0 on every copy: %s' % res['frames'])
            res.update(verdict='FAIL' if bad else 'PASS', bad=bad, per=[], desc=desc)
            return res
        sc = m.load_scale()
        end = time.time() + a.secs * sc
        hard = time.time() + a.secs * max(sc, 1.0) * 3
        last_frames, last_prog, last_chk = None, time.time(), time.time()
        t_battle = time.time()
        while True:
            exercise_all(cs, 5)
            if 'deck' in names and time.time() - last_chk > 40:
                last_chk = time.time()
                why = user_game_running('deck')
                if why and 'ssh probe failed' not in why:
                    bad.append('SKIPPED-BUSY: deck: %s' % why)
                    break
            texts = [c.text() for c in cs]
            if all(any(d.RESULT_RE.match(l) for l in t.splitlines()) for t in texts) and all('[NETSYNC] so far' in t for t in texts):
                break
            ex = [d.extract(t, 'X') for t in texts]
            if any(e['mismatch_lines'] or (e['netsync'] or (0, 0))[1] for e in ex):
                log('all: mismatch seen: ending the fight now')
                break
            if any(re.search(r'Segmentation fault|SIGSEGV|abort\(\)|terminate called', t) for t in texts):
                bad.append('CRASH: a copy logged a crash')
                break
            now = time.time()
            frames = tuple((e['netsync'] or (0, 0))[0] for e in ex)
            if frames != last_frames:
                last_frames, last_prog = frames, now
            if now >= hard or (now >= end and now - last_prog > 60):
                bad.append('STALL: the match did not reach the result screen in the budget (frames %s, %.0f s since the last progress)' % (frames, now - last_prog))
                break
            if now - last_prog > 90:
                bad.append('STALL: no frame progress for 90 s (frames %s)' % (frames,))
                break
        res['battle_secs'] = round(time.time() - t_battle)
        time.sleep(6)
        texts = [c.text() for c in cs]
        exs = [d.extract(t, c.side) for t, c in zip(texts, cs)]
        for c, e in zip(cs[1:], exs[1:]):
            bad += ['[A vs %s %s] %s' % (c.side, c.name, x) for x in d.compare(exs[0], e, a.min_frames, False)]
        if cs[0].proc and cs[0].proc.poll() is not None:
            bad.append('CRASH: the host game exited (%s)' % cs[0].proc.returncode)
        for c, t in zip(cs, texts):
            if 'Google Drive sync on' in t:
                bad.append('CLOUD: %s synced to Google Drive' % c.side)
            if not t.strip():
                bad.append('%s: empty log' % c.side)
    except (RuntimeError, OSError) as e:
        bad.append('run failed: %s' % e)
    finally:
        for c in cs:
            c.stop()
    if any(x.startswith('SKIPPED-BUSY') for x in bad):
        res.update(verdict='SKIP', bad=bad)
        return res
    res.update(verdict='FAIL' if bad else 'PASS', bad=bad, per=[{'side': c.side, 'target': getattr(c, 'name', 'host'), 'netsync': e['netsync'], 'banters': len(e['banter']), 'result': e['result'][-1:] if e['result'] else None}
                                                              for c, e in zip(cs, exs)])
    return res


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--work', required=True)
    ap.add_argument('--targets', default='desktop,deck,laptop,rp6')
    ap.add_argument('--mode', choices=sorted(d.KOLIST) + ['plain'], default=None, help='plain (with --all): the plain Group Battle (comm pad link, 2 fight, the others watch, Tournament)')
    ap.add_argument('--fights', type=int, default=None, help='--mode plain: fights to see (every copy must see each one start, as fighter or watcher); default the whole Group Battle: '
                    'party elimination with the alternating test KO (slot 0, 1, 0 ...: both parties lose fighters, every member fights) = copies - 1 fights')
    ap.add_argument('--plain-ko', type=int, default=600, help='--mode plain: PSPRECOMP_NETLINK_TEST_KO frame (each fight ends there)')
    ap.add_argument('--out', default=None)
    ap.add_argument('--secs', type=float, default=None, help='battle budget in seconds (default 110; 480 with --all: a full 10-character match plays several minutes at 60 Hz lock-step; the hard stop is 3x)')
    ap.add_argument('--min-frames', type=int, default=600)
    ap.add_argument('--save-b', default=d.DECK_SAVE)
    ap.add_argument('--saves', default=None, help='with --all: one ms0 folder per copy, host first (comma list; a shorter list repeats its last), e.g. everyone on a different save. Default: host = the work save, every target = --save-b')
    ap.add_argument('--env', default='')
    ap.add_argument('--fps', default='', help='with --all: the frame rate setting of each copy, comma separated: host,target1,target2.. (1000 = Unlocked); default 30 for all (or MP_FPS in --env for all)')
    ap.add_argument('--env-a', default='')
    ap.add_argument('--env-b', default='')
    ap.add_argument('--neg', action='store_true')
    ap.add_argument('--neg-kind', choices=('auto', 'perturb'), default='auto', help='auto = PSPRECOMP_DMATH_OLD=1 when the binary has it (the old C-library maths: differs only where the libms differ), perturb = PSPRECOMP_NET_PERTURB=600 (always differs)')
    ap.add_argument('--probe', action='store_true')
    ap.add_argument('--forfeit', choices=('A', 'B'), default=None, help='pair mode: after a short fight this copy forfeits from the pause menu; both copies must get back to the menu, where both are screenshot (menu_A.png / menu_B.png; 13 Dec F11)')
    ap.add_argument('--forfeit-after', type=float, default=12, help='with --forfeit: seconds of fighting before the forfeit')
    ap.add_argument('--menu-shot', type=float, default=90, help='with --forfeit: most seconds to wait for each copy to be back at the menu')
    ap.add_argument('--lobby', action='store_true', help='with --all: stop as soon as every copy is in the battle (lock-step frame > 0 on each): the lobby -> battle step only')
    ap.add_argument('--all', action='store_true', help='one match with all ready targets at once (default mode team3)')
    a = ap.parse_args(argv)
    a.mode = a.mode or ('team3' if a.all else 'team2')
    if a.fights is None:
        a.fights = 0 if a.mode == 'plain' else 3   # (plain: 0 = copies - 1, the whole Group Battle)
    if a.secs is None:
        a.secs = 480 if a.all else 110
    work = os.path.abspath(os.path.expanduser(a.work))
    out0 = os.path.abspath(os.path.expanduser(a.out or 'xdev_out'))
    names = [x for x in a.targets.split(',') if x in TARGETS]
    ready = []
    for n in names:
        ok, why = probe(n)
        print('xdev: %-8s %s: %s' % (n, 'READY' if ok else 'SKIP', why), flush=True)
        if ok:
            ready.append(n)
    if a.probe:
        return 0
    if not ready:
        print('xdev: SKIP: no other device reachable and idle')
        return 0
    for sp in ([a.save_b] + (a.saves.split(',') if a.saves else [])):
        if not os.path.isdir(os.path.join(os.path.expanduser(sp), 'PSP')):
            print('xdev: SKIP/ERROR: the test save %s is missing' % sp)
            return 2
    xl = open('/tmp/xdev_run.lock', 'w')   # one xdev run at a time on this host: two runs share the devices' dirs / exe / relay ports and corrupt each other
    try:
        fcntl.flock(xl, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        print('xdev: SKIP: another xdev run is in progress on this host')
        return 0
    slot, lock = d.claim_slots(1 + len(ready)) if a.all else d.claim_slot(None)   # (--all: every copy's debug port is another slot's: hold those slots too)
    relay_port = 47900 + slot
    os.makedirs(out0, exist_ok=True)
    relay = subprocess.Popen([d.build_relay(), '--port', str(relay_port), '--bind', '0.0.0.0'], stdout=open(os.path.join(out0, 'relay.log'), 'w'), stderr=subprocess.STDOUT, start_new_session=True, preexec_fn=d.end_with_parent)
    time.sleep(0.5)
    results = []
    try:
        if a.all:
            r = run_all(a, ready, out0, work, slot, relay_port)
            results.append(r)
            print('xdev: ALL %s  %s  battle %s s  frames %s' % (r['verdict'], r['desc'], r.get('battle_secs'), r.get('frames')), flush=True)
            for p in r.get('per', []):
                if a.mode == 'plain':
                    print('   %s %-8s fights %d (watched %d)  test KOs %d  fight-over flushes %d  finish alone %d  rollback %s  checks %d  differ %d  resyncs %d  rollback waits %d' % (
                        p['side'], p['target'], p['fights'], p['watched'], p['kos'], p['fight_over'], p['alone'], p['rb'], p['checks'], p['differs'], p['resyncs'], p['lag_waits']))
                else:
                    print('   %s %-8s NETSYNC (compared, mismatched) %s  banters %d  result %s' % (p['side'], p['target'], p['netsync'], p['banters'], p['result']))
            for b in r['bad'][:20]:
                print('   ' + b)
            open(os.path.join(out0, 'report.txt'), 'w').write('\n'.join([r['verdict'], r['desc']] + r['bad']) + '\n')
            ready = []
        for n in ready:
            out = os.path.join(out0, n + ('_neg' if a.neg else ''))
            os.makedirs(out, exist_ok=True)
            r = run_pair(a, n, out, work, slot, relay_port)
            results.append(r)
            line = 'xdev: host<->%-8s %s  NETSYNC A %s B %s (frames compared, mismatched)  line-up %s banter %s result %s' % (
                n, r['verdict'], r['A'], r['B'], 'equal' if r['lineup'] else 'DIFF/none', 'equal' if r['banter'] else 'DIFF', 'equal' if r['result'] else 'DIFF/none')
            print(line, flush=True)
            for b in r['bad'][:8]:
                print('   ' + b)
            open(os.path.join(out, 'report.txt'), 'w').write(line + '\n' + '\n'.join(r['bad']) + '\n')
    finally:
        try:
            os.killpg(relay.pid, signal.SIGTERM)
        except OSError:
            pass
        [f.close() for f in (lock if isinstance(lock, list) else [lock])]
    json.dump(results, open(os.path.join(out0, 'results.json'), 'w'), indent=1, default=list)
    return 1 if any(r['verdict'].startswith('FAIL') for r in results) else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

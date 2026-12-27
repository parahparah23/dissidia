#!/usr/bin/env python3
"""Does Watch load the stage a match was fought on, with its own music from the start? Every stage id, for a player who has no stage unlocked.

  test_watch_stages.py --work W REPLAY.bin [--stages 19,20] [--jobs 4]     (REPLAY.bin: GET /api/matches/ID/replay.bin of a 1 vs 1)

The match's INFO gets each stage id in turn; the game's own answer is the stage id the battle setup loaded. Hidden, muted; PSPRECOMP_WATCH_OLD=1 has to fail.
"""
import argparse, json, os, re, shutil, struct, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); TOOLS = os.path.join(HERE, '..', '..', '..', 'tools'); sys.path[:0] = [HERE, TOOLS, os.path.join(TOOLS, 'spectate_server')]
import replay_convert as RC

OLD = {'PSPRECOMP_WATCH_OLD': '1'} if os.environ.get('PSPRECOMP_WATCH_OLD') else {}
STAGES = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 15, 16, 17, 18, 19, 20, 21]


def with_stage(blob, stage):
    out, o = [], 0
    while o + 4 <= len(blob):
        n, = struct.unpack_from('<I', blob, o); r = blob[o + 4:o + 4 + n]; o += 4 + n
        if r[0] == 0: j = json.loads(r[1:]); j['stage'] = stage; r = b'\0' + json.dumps(j).encode()
        out.append(struct.pack('<I', len(r)) + r)
    return b''.join(out)


def run(work, blob, stage, secs):
    tmp = tempfile.mkdtemp(prefix='watch_stage_'); log = os.path.join(tmp, 'run.log'); rep = os.path.join(tmp, 'replay.bin'); ms0 = os.path.join(tmp, 'ms0'); shutil.copytree(os.path.join(work, 'ms0'), ms0, ignore=shutil.ignore_patterns('cloud', 'cloud.ini', 'cloud*.json'))
    with open(rep, 'wb') as f: f.write(with_stage(blob, stage))
    env = RC.game_env(tmp, work, ms0, '', '', 0)
    for k in ('REPLAY_PLAY', 'REPLAY_QUIT', 'REPLAY_FF', 'SPECTATE_RECORD'): env.pop('PSPRECOMP_' + k, None)
    env.update(PSPRECOMP_WATCH_FILE=rep, PSPRECOMP_NO_RASTER='2', PSPRECOMP_TEST_WATCH_LOCKED='1', **OLD)
    with open(log, 'wb') as lf: p = subprocess.Popen(['nice', '-n', '19', os.path.join(work, 'build', 'psprecomp_runtime')], cwd=work, stdout=lf, stderr=lf, env=env)
    try:
        end = time.time() + secs; text = ''
        while time.time() < end and p.poll() is None and '[WATCH] puppets' not in text:
            time.sleep(0.5)
            with open(log, errors='replace') as f: text = f.read()
    finally:
        p.terminate()
        try: p.wait(8)
        except subprocess.TimeoutExpired: p.kill(); p.wait()
    got = re.search(r'loaded stage id (-?\d+)', text); music = re.findall(r'\[WATCH\] first track: (\d+), the match has (-?\d+)', text); late = re.findall(r'\[WATCH\] tick \d+: music (\d+ -> \d+)', text)
    ok = bool(got) and int(got.group(1)) == stage and '[WATCH] puppets' in text and '[WATCH] FAILED' not in text and bool(music) and not late
    if ok: shutil.rmtree(tmp, ignore_errors=True)
    return ok, 'stage %2d: loaded %s, first track (stage, match) %s%s' % (stage, got.group(1) if got else 'nothing', music, '' if ok else '  FAILED, log ' + log)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('replay'); ap.add_argument('--work', required=True); ap.add_argument('--stages'); ap.add_argument('--jobs', type=int, default=4); ap.add_argument('--seconds', type=float, default=60)
    a = ap.parse_args(); ids = [int(s) for s in a.stages.split(',')] if a.stages else STAGES
    with open(a.replay, 'rb') as f: blob = f.read()
    with ThreadPoolExecutor(a.jobs) as ex: res = list(ex.map(lambda s: run(os.path.abspath(a.work), blob, s, a.seconds), ids))
    for _, t in res: print(t)
    bad = sum(not ok for ok, _ in res); print('FAILED: %d of %d' % (bad, len(res)) if bad else 'PASS: %d stages' % len(res)); return bool(bad)


if __name__ == '__main__':
    sys.exit(main())

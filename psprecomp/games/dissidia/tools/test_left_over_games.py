#!/usr/bin/env python3
"""A test driver killed by a timeout (SIGKILL) must take its game copies with it (28 Dec: eight copies of a timed-out online check filled the graphics card for 50 minutes)."""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DRIVER = """
import subprocess, sys, time
sys.path.insert(0, %r)
import battle_test as bt
p = subprocess.Popen(bt.watched() + ['bash', '-c', 'sleep 300; true'], start_new_session=True)
print(p.pid, flush=True)
time.sleep(300)
""" % HERE

d = subprocess.Popen([sys.executable, '-c', DRIVER], stdout=subprocess.PIPE, text=True)
group = d.stdout.readline().strip()
assert subprocess.run(['pgrep', '-g', group], capture_output=True).returncode == 0, 'the copy did not start'
d.kill(); d.wait()
gone = subprocess.run(['timeout', '10', 'bash', '-c', 'while pgrep -g %s >/dev/null; do sleep 0.2; done' % group]).returncode == 0
if not gone:
    subprocess.run(['pkill', '-KILL', '-g', group])
assert gone, 'the copy outlived its killed driver'
for f in ('battle_test.py', 'mp_test.py'):
    assert re.search(r'Popen\((bt\.)?watched\(\) \+', open(os.path.join(HERE, f)).read()), f + ' starts a copy without watched()'
print('PASS')

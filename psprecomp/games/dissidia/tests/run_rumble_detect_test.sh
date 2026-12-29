#!/bin/sh
# Host test for rumble_detect.h (what the controller vibrates for). No runtime build, no game run.
# Arguments MATCH / GAUGE / ASSIST / BURST / PAID turn that opt-out on (the test then fails).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/test_rumble_detect.$$
g++ -std=c++17 -O2 -Wall -Wextra -I "$here/../runtime" -o "$out" "$here/test_rumble_detect.cpp"
r=0; "$out" "$@" || r=$?
rm -f "$out"
exit $r

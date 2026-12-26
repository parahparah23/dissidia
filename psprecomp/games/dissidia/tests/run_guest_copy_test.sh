#!/bin/sh
# Host test for guest_copy.h: fake guest RAM, no runtime build, no game run, no game data. Also run with the plain loops.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/test_guest_copy
g++ -std=c++17 -O2 -Wall -Wextra -I"$here/../../../runtime/include" -o "$out" "$here/test_guest_copy.cpp"
"$out"
PSPRECOMP_TAGTEAM_SNAP_OLD=1 "$out"

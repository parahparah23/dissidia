#!/bin/sh
# Host test for native_fns.cpp: fake guest RAM, no runtime build, no game run, no game data. Needs the generated recomp.h
# (PSPRECOMP_OUTPUT_DIR, default work/output). Also run with each switch on.
set -e
here=$(cd "$(dirname "$0")" && pwd)
gen=${PSPRECOMP_OUTPUT_DIR:-$here/../../../work/output}
out=${TMPDIR:-/tmp}/test_native_fns
g++ -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -I"$here/../../../runtime/include" -I"$gen/include" -o "$out" "$here/test_native_fns.cpp"
"$out"
PSPRECOMP_NATIVE_FNS_OLD=1 "$out"
PSPRECOMP_NATIVE_FNS_CHECK=1 "$out" 2>&1 | tail -3

#!/bin/sh
# Host unit test for scene_net.cpp (NT's scenes sent to the players of a match) under AddressSanitizer. KEEP=<file>: the program is kept there.
set -e
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/scene_net_test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
rt="$here/../../../runtime"
g++ -std=c++17 -O1 -g -Wall -Wextra -DPSP_REPORT_STANDALONE -fsanitize=address,undefined -fno-sanitize-recover=all -I"$rt/include" -I"$rt/src" -I"$rt/src/hle" -o "$tmp/t" \
    "$here/test_scene_net.cpp" "$here/../runtime/scene_net.cpp" "$here/../runtime/nt_scenes.cpp" "$here/../runtime/skin_net.cpp" "$here/../runtime/skin_model.cpp" "$here/../runtime/gim_decode.cpp" -lz
if [ -n "$KEEP" ]; then cp "$tmp/t" "$KEEP"; fi
"$tmp/t"

#!/bin/sh
# Host unit test for runtime/nt_scenes.cpp (NT intro and victory scenes). Needs no game data.
set -e
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/nt_scenes.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
g++ -std=c++17 -g -fsanitize=address,undefined -Wall -Wextra -o "$tmp/t" "$here/test_nt_scenes.cpp" "$here/../runtime/nt_scenes.cpp"
cd "$tmp" && ./t

#!/bin/sh
# Host test of the menu layers' sprites and memory (needs FreeType). CXXFLAGS adds flags, e.g. -fsanitize=thread. With PSPRECOMP_MENUGPU_VERIFY=1
# every canvas is also looked through before it is used (takes minutes).
set -e
here=$(cd "$(dirname "$0")" && pwd)
rt="$here/../../../runtime"
out=$(mktemp -d)
cmake -DFONT_DIR="$rt/assets/fonts" -DOUT="$out/fonts.cpp" -P "$rt/assets/embed_fonts.cmake"
c++ -std=c++17 -O2 -g -Wall -Wextra -Wno-misleading-indentation -Wno-unused-but-set-variable -pthread ${CXXFLAGS:-} -I"$here/../runtime" -I"$rt/include" $(pkg-config --cflags freetype2) -o "$out/test_menu_layer" \
  "$here/test_menu_layer.cpp" "$here/../runtime/menu_layer.cpp" "$rt/src/psp_simd.cpp" "$rt/src/psp_mem_report.cpp" "$out/fonts.cpp" $(pkg-config --libs freetype2)
"$out/test_menu_layer"
rm -rf "$out"

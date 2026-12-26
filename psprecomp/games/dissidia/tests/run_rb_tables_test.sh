#!/bin/bash
# Host test of the rollback tracker's tables and start copy. Optional: "time" for the timings.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
rt=../../../runtime
c++ -std=c++17 -O2 -g -pthread -I"$rt/include" -o "$out/test_rb_tables" test_rb_tables.cpp "$rt/src/psp_memory.cpp" "$rt/src/psp_mem_report.cpp"
"$out/test_rb_tables" "${1:-$out}"

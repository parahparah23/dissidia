#!/bin/bash
# git bisect run helper for #233: build work_rel1211 from the worktree, run mp_rb_ground_guess twice in parallel; any FAIL = bad (1), both PASS = good (0)
cd ~/code/dissidia-rbmerge/psprecomp || exit 125
H=$(git rev-parse --short HEAD)
find runtime/src games/dissidia/runtime -type f \( -name "*.cpp" -o -name "*.h" -o -name "*.inc" \) -exec touch {} +
( cd ~/dissidia/work_rel1211 && nice cmake --build build -j8 --target psprecomp_runtime > ~/dissidia/rbqa1211/bisect/build_$H.log 2>&1 ) || { echo "$H build failed" >> ~/dissidia/rbqa1211/bisect/log.txt; exit 125; }
cd games/dissidia
for i in 1 2; do PSPRECOMP_CLOUD=0 timeout 900 python3 tools/tagteam_test.py --work ~/dissidia/work_rel1211 --out ~/dissidia/rbqa1211/bisect/${H}_$i --only mp_rb_ground_guess > ~/dissidia/rbqa1211/bisect/${H}_$i.txt 2>&1 & sleep 20; done; wait
f=0; for i in 1 2; do grep -qE "^PASS  mp_rb_ground_guess" ~/dissidia/rbqa1211/bisect/${H}_$i.txt || f=1; done
echo "$H $( [ $f = 0 ] && echo good || echo bad )" >> ~/dissidia/rbqa1211/bisect/log.txt
exit $f

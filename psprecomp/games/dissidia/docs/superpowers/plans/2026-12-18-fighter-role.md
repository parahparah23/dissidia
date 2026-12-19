# Every machine a fighter (#232 Tasks item) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** In an online tag battle every machine plays its fighter the way a slot fighter's machine does (walk, lock-on, camera, HUD), up to 6 humans on the stage, and no machine is retail's spectator.

**Architecture:** A human-driven extra's camera controller (`actor+0x5AC`, camera-manager slot 4 + index) becomes a working lock-on camera in the simulation (the same on every machine), so its camera-relative walk and its lock-on are retail's. The driving machine shows that camera and points its local-player views (`+0x125`, reticle, own marks) at its own fighter. Then the battle's local slot `bs+84` of a machine that drives no slot is its fighter's side, from the host's roster.

**Tech Stack:** C++17 game module `games/dissidia/runtime/` (tagteam.cpp, tagteam_net.cpp, camera.cpp), Python harness `games/dissidia/tools/` (mp_menus.py, tagteam_test.py).

**Spec:** `games/dissidia/docs/own-session.md`, section "Every machine a fighter (18 Dec)".

## Global Constraints

- Every fix: a `PSPRECOMP_..._OLD=1` opt-out and a `tools/tagteam_test.py` check that FAILS with it; a row in `docs/testing.md`.
- No game-specific code in `runtime/src`.
- Anything that changes simulation state runs identically on every machine (lock-step + rollback); per-machine changes are view only.
- Tests: `nice`, `PSPRECOMP_CLOUD=0`, in the background, at most 8 game copies on this host (more on the desktop .131 via `--remote`).
- Build dirs: `~/dissidia/work_f232a`, `~/dissidia/work_f232b` (`~/dissidia/f232/build.sh a|b`); never rebuild one a running test uses.
- Rollback full_regression FAILs are another session's: ignore.
- Commit and push to `fighter-role-232` after each task; update own-session.md's Work log.

## Review Focus

- The extra's driver after a KO rotation (a fighter machine whose slot fell, now on an extra): same walk / lock / camera as a 3rd player's. Task 3's check covers it with `mp_rotate_humans`-style rotation in a second run.
- Rollback on (the default) and plain lock-step: the controller changes are snapshot state. Task 3 runs the check both ways.
- EX Burst and chase camera while the driver's extra is in one: the view code at tagteam.cpp ~17594 picks the burst's slot; must still win over the new view. Task 2 keeps that order.
- Spectating after the driver's fighter is out (FFA): the chase camera stays for spectating only. Task 2.
- A machine that drives nothing (all its fighters out): `bs+84` stays its side, the view goes to spectating. Task 4.

---

### Task 1: Measure (diagnostic + repro harness)

**Files:**
- Modify: `games/dissidia/runtime/tagteam.cpp` (next to the view block in `dissidia_tagteam_frame`, ~17585)
- Modify: `games/dissidia/tools/mp_menus.py` (new `--drive-test`)

**Interfaces:**
- Produces: log line `[XVIEW] t=%.2fs drives %08X (slot|extra i) ctl %08X mode %u eye x,y,z at x,y,z f8 %08X 120 %08X 300 %08X 304 %08X 125 %u shown slot %d follow %08X stick %04X step dx,dz` (1/s while driving, and on each L press); mp_menus `--drive-test COPIES` (e.g. `A,C`): 12 s after each listed copy's `[TTLOCK] start`, hold Up 1.5 s (`B 10 1500`), wait 1 s, press L (`B 100 100`), wait 2 s, press L again.

- [ ] **Step 1:** Add `[XVIEW]` (env `PSPRECOMP_TAGTEAM_XVIEWLOG=1`, view only, reads only).
- [ ] **Step 2:** Add `--drive-test` to mp_menus.py.
- [ ] **Step 3:** Run `nice mp_menus.py --work ~/dissidia/work_f232a --mode ffa --n 3 --tag --battle --secs 40 --drive-test A,C --env "PSPRECOMP_CLOUD=0 PSPRECOMP_TAGTEAM_XVIEWLOG=1"`; compare A's and C's `[XVIEW]`, `[RETICLE]`, `[LOCKEV]` lines. Write the findings (which controller fields differ, which way C's walk goes vs its shown eye, what L does) into the Work log. Commit, push.
- Decision point: Task 2's simulation fix is the field(s) Step 3 shows missing on the extra's controller (expected: owner/foe aim nodes `+0x300`/`+0x304`, pad `+0x120`, mode 1 start). If the walk turns out to use another camera, stop and update the spec first.

### Task 2: The extra's controller is a real lock-on camera, and its driver sees it

**Files:**
- Modify: `games/dissidia/runtime/tagteam.cpp` (`start_extra` camslot block ~2562; view block ~17585; reticle / own-marks readers that key on `bs+84`'s slot)
- Test: `games/dissidia/tools/tagteam_test.py` (`check_mp_extra_driver`), `docs/testing.md` row

**Interfaces:**
- Consumes: Task 1's `[XVIEW]` line and `--drive-test`.
- Produces: `uint32_t dissidia_tagteam_local_fighter()` (exists, ~17555) used as THE local player for view code; `[XDRIVER] extra %d (%08X): camera controller set up (...)` once per extra start on every machine.

- [ ] **Step 1: Write the failing check** `check_mp_extra_driver(a, out)`: 3 copies, `--mode ffa --n 3 --tag --battle --drive-test A,C`, XVIEWLOG on. Asserts, for both A and C: the driven actor's step during the Up hold points away from the shown eye (dot(step, at - eye) > 0.7 normalised, xz plane); the first L press changes the driven actor's controller mode 1 -> 0 or 0 -> 1 and the `[RETICLE]` line on that copy names the driven actor; C's shown slot is its extra's camslot (not follow); NETSYNC 0 on all three. Run it on the unfixed build: FAIL on C.
- [ ] **Step 2: Simulation fix** in `start_extra` (every machine, before the extra's first step): set up the missing controller fields Task 1 found, with the retail calls (e.g. FUN_08B3B550 aim nodes, FUN_08B3B3EC(ctl, 1, 1) for the lock-on start). Snapshot: the controller lives in guest RAM, already in the rollback snapshot.
- [ ] **Step 3: View fix** (driving machine only): show the extra's camslot (`dissidia_camera_set_view_slot`) instead of the follow camera; `+0x125` = 1 on the driven controller and 0 on the clamped slot's, put back when it stops driving; reticle / own-fighter marks read `dissidia_tagteam_local_fighter()` when it is non-0. EX Burst view and spectating keep their precedence.
- [ ] **Step 4:** Opt-out `PSPRECOMP_TAGTEAM_XDRIVER_OLD=1` = today's code path (follow camera, no controller setup).
- [ ] **Step 5:** Run the check: PASS; with `--env PSPRECOMP_TAGTEAM_XDRIVER_OLD=1`: FAIL. Also with rollback off (`PSPRECOMP_ROLLBACK=0` as the other mp_ checks do it).
- [ ] **Step 6:** testing.md row, Work log, commit, push.

### Task 3: Regression of the driver paths

- [ ] **Step 1:** `tagteam_test.py --only mp_extra_driver,mp_extra_lock_ffa,mp_extra_lock_2v2,mp_rotate_humans,mp_tag_menu_players,mp_tag_cpu_extra,mp_ffa_onlook,mp_ffa_own_session --work ~/dissidia/work_f232b` (niced, background, Gotify at the end). Fix what fails because of Task 2 (each fix with its own opt-out line under XDRIVER_OLD).
- [ ] **Step 2:** Commit, push.

### Task 4: The local slot of a machine that drives no slot = its fighter's side

**Files:**
- Modify: `games/dissidia/runtime/tagteam_menu.cpp` or `tagteam.cpp` (hook where retail calls FUN_0888964C(bs, 5, idx, 0, 0) from FUN_08AB74FC); `tagteam_net.cpp` start log
- Test: `tagteam_test.py` (`check_mp_six_fighters`), testing.md row

**Interfaces:**
- Consumes: the host's roster (seat -> side) already on every copy at the start (`[TTLOCK] frame 0: the host's roster is here`).
- Produces: log `[FIGHTERROLE] battle %u: local slot %d (seat %d, side %d)%s` and the start line reads `fighter, local player <seat>` on every copy.

- [ ] **Step 1: Write the failing check** `check_mp_six_fighters`: Teams 3 v 3 preset, 6 copies (`mp_menus.py --mode teams ... --n 6`, preset 3 v 3), `--drive-test A,C,E` plus one copy per side driving an extra. Asserts: every copy's `[TTLOCK] battle 1` line says `fighter`; each copy's `[FIGHTERROLE]` local slot = the side of the fighter it drives; Task 2's walk / lock assertions on C and E; NETSYNC 0. Unfixed: FAIL (spectator lines, C local slot 0 while on side 1 in an odd layout).
- [ ] **Step 2:** Set `bs+0x54` to the roster side of the machine's first fighter when it owns no slot row (not the clamped 0), at the FUN_0888964C call. Check every reader of `bs+84` that is simulation (`[TTLOCK]` parking note 9 Dec, tagteam.cpp ~4443) keeps reading it only as "this machine", never for battle state (it already differs per machine).
- [ ] **Step 3:** The start log's role/index from our roster (fighter, seat), not retail's session mode.
- [ ] **Step 4:** Opt-out `PSPRECOMP_TAGTEAM_NOSPECTATOR_OLD=1`; check PASS, FAIL with it.
- [ ] **Step 5:** testing.md row, Work log, commit, push.

### Task 5: Devices and APK

- [ ] **Step 1:** Claims in `~/dissidia/tt/headless/claims.md`; desktop build (`~/dissidia/desktop_test.conf` -> this tree; `ssh 192.168.2.131 'bash ~/Desktop/dissidia-claude-test.sh --build-only --no-apk'`); Deck build script pointed at this tree.
- [ ] **Step 2:** APK: `~/dissidia/tt/build_apk.sh` from a temp worktree of the commit; install on the RP6 (adb 192.168.2.55) and the Deck; Gotify.
- [ ] **Step 3:** Ask the user for the three-player FFA device test (RP6 3rd player) with the saves `~/dissidia/tt/s2/saves/rp6_1218/ms0` and `saves/desk131/ms0`.

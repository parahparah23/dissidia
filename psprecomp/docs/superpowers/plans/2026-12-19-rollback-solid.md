# Rollback Rock Solid Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Online rollback is exact in every mode: 1v1, Group Battle, Teams 2v2 and FFA. Re-simulations with unchanged pads give the same state, no silent splits happen, and the FFA / 2v2 gate passes, so tag rollback can be offered for every mode.

**Architecture:** The rollback restores guest RAM exactly (write journal, `rb_journal.cpp`). Host-side C++ state of the game-module hooks is restored only through hand-kept lists (`ttser::all` in `tagteam.cpp`, `P_host_save` in `rollback.cpp`, `dissidia_pause_host_save`, `dissidia_lockhold_host_save`, the schedule journal in `tagteam_net.cpp`). Every "replay with unchanged pads is not exact" split so far (#224, #228, #233, the F-series) was one more name missing from those lists, added after the fact. The root fix has three parts:
- An audit of every mutable global and every function-local static in the battle-time files.
- Restoring every one classed SIM.
- A checked-in classification plus a CI test, so a new global cannot skip the decision.

`PSPRECOMP_ROLLBACK_STARTDIFF=1` with forced rollbacks (`PSPRECOMP_ROLLBACK_FORCE=7`) is the runtime detector: every re-simulated frame's host record must equal the first pass's.

**Tech Stack:** C++17 game module (`games/dissidia/runtime/`), Python 3 harnesses (`games/dissidia/tools/`: `tagteam_test.py`, `rollback_suite.py`, `mp_fast.py`).

**Spec:** the user's request (19 Dec):
- Get rollback rock solid. Base-test 1v1 and Group Battle first (they worked last release), then FFA and 2v2 (disabled by default last release).
- Fix root causes, not symptoms. Close the GH issues each fix resolves, with a link to its commit.
- Update regressions and harnesses for main's changes.
- Rules: `~/dissidia/rbqa1211/continue_rollback.md`.

## Global Constraints

- Every fix: root cause; an `_OLD` env opt-out that restores the old behaviour; a `tagteam_test.py` or `rollback_suite.py` check that passes with the fix and FAILS with the opt-out.
- No game code in `runtime/src` (`psp_ge.cpp` changes stay generic).
- Experiments build in `~/dissidia/work_rbdev` (own `build/`). The base work dir `~/dissidia/work_rbsolid` is for base and gate runs only.
- Two-copy runs:
  - **Desktop .131:** real display (`~/dissidia/rbsolid/dpar.sh`: `MP_VIDEODRIVER=wayland`); the rollback_suite walk works there.
  - **Host:** at most 2-4 pairs, since its headless render path drops to 3 fps under load. `mp_fast` / `tagteam_test` checks run here.
  - Every run: `PSPRECOMP_CLOUD=0 PSPRECOMP_SPECTATE_DEBUG=1 PSPRECOMP_RUMBLE=0 PSPRECOMP_NO_DEVICE_RUMBLE=1`.
- Rollback / tag-team input delay stays 0.
- After every step: update `games/dissidia/docs/rollback-qa.md`'s HANDOFF section, commit, push branch `rollback-solid`.
- Commit trailer `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`; no model ids in commits.
- Fixes are built and installed on both the RP6 and the Deck (claims.md first; never the Shield).

## Base results (19 Dec, main d0d57bd9; build `~/dissidia/work_rbsolid`)

| Area | Run | Result |
|---|---|---|
| 1v1 | rollback_suite smoke + net_0 / net_250 / det_force_30v240 / fault_stall5 / fault_peer_leaves (desktop display) | 7 PASS, 1 ERROR (det_force7_30: debug socket timeout at start) |
| 2v2 | tag2_rb_0 / tag2_rb_100 x2 (host) | 4/4 PASS |
| FFA | ffa_rb_0 / ffa_rb_100 (host) | PASS |
| tag rollback | mp_rb_ground_guess (#233) x5, mp_rb_floorq_miss, mp_rb_resync_over_load, mp_rb_late_start, mp_ffa_pending_tagin | all PASS |
| Group Battle | mp_watch_ko_rollback, mp_rb_cutin, mp_rb_hold_guess | desktop: harness walk stalls in the lobby (mp_fast); rerun on host |
| headless host, 12+ pairs | everything | 3 fps render, invalid (not a regression: the 18 Dec build is as slow) |

The default (unforced) runs pass. The splits in the open issues come from forced wrong guesses, where re-simulation exactness matters. The plan therefore targets exactness under `FORCE` / `MISPREDICT`.

## Review Focus

- A human-driven extra spawned in a frame that a rollback then undoes: the pad slot must not keep receiving words (Task 1 test).
- 1v1 hold-L lock-on held across a rollback: it fires on the same frame on both copies (Task 2 test: host records equal).
- FFA with CPU tag-ins plus rapid lock switching under forced rollbacks (#228 recipe): no split in 10 runs (Task 5 gate).
- A forfeit during a re-simulated range: the forfeit must survive the restore (Task 3: forfeit-applied state is never restored).
- A new global added to tagteam.cpp later without a classification: CI fails (Task 4 test).

- (20 Dec) A tag-in on a raised or lowered level with the fighter far from the stage origin: the camera stays above the fighter and does not swing (Task 9 test, spots 20-40 m from the origin).
- (20 Dec) Loading a fighter as a tag-in after several others came and went: the sound heap keeps the free memory it had before minus what the newcomer needs (Task 10 test).
- (20 Dec) A copy on a slow device (Deck) beside fast ones: its frame rate is set by its own cost, not by every remote input change (Task 11 measurement).
---
---

## Done (19-21 Dec; details in git log and `games/dissidia/docs/rollback-qa.md`)

Each has a root cause, an `_OLD` opt-out and a check that fails with it.

- Tasks 1-4: stream pad binding journalled (`TTRB_STREAMPAD_OLD`); 1v1 battle age is rollback state (`ROLLBACK_AGE_OLD`, `mp_rb_age_resim`); host state audit restored (`TTRB_AUDIT19_OLD`, `mp_rb_tt_hostexact`); classification table `docs/rb_hoststate.tsv` + `tools/rb_hoststate_check.py` (0 problems required; step in `full_regression.sh`).
- Task 5 step 1: `mp_fast --mode plain` lobby walk (f64cfda4).
- Task 7 new room fresh (69167279); Task 8 tag-in runs on a confirmed frame (0331a9dc); Task 9 tag-in camera holds still (985241a8); Task 12 match-start stall (783a27fd).
- Task 10: heap header words follow the journal (`ROLLBACK_HEAPHDR_OLD`, `mp_heaphdr`); `[SNDHEAP]` diagnostics.
- Task 14 (20 Dec device reports) and Task 15 (HUD of an extra, tag-in level, bench HP, banter after VS shot, analog heading hysteresis, extra analog slots, render live-walk, HUD sprite churn, getenv once, lobby settings, link-lost dialog, FFA 5 seats, owner-aware stage rows ...).
- Fixed 21 Dec: #230 (pause tag clock), #229 first causes (ge_walk / ge_stale), #225 debug threads + texture storage reuse (`TEX_REUSE_OLD`), MGRHEAP / SMALLMGR heaps, EX Burst field view, stage-change OOB, last words after leaving the stage, extra's first tag-in blocks, layout-split resync refused, Windows DLC pread, FFA VS hold, Kain sound banks registered twice (`SNDPRELINK_OLD`, `mp_snd_prelink`), branch code review (4 fixes, 2 nits in rollback-qa.md).
- Task 13 done items: extra lock start, soak STUCK detection, mid-battle finish, rebuild hold, VRAM texture undo, xas hold, relay LAN address, 1v1 netcode agree, `ffao_tick` group reset.
- 21 Dec evening (rollback-qa.md, last three sections): RP6 screen garbage after a late tag-in = no camera slot from the fifth extra on (`CAMSLOT_IDX_OLD`, `mp_extra_late_camslot`); no prediction after a slot fighter is out for good in an FFA = the Deck's slow frames (`TTRB_FINISH_FFAOUT_OLD`, `mp_rb_ffaout_predicts`); OBJDATA heap full at the last tag-in (`OBJDATA_OLD`, `sp_mgrheap_room`); damage module arrays had 8 places for 10 extras. Device confirmation pending.

## Open items (newest first; the live list)

0. Closed 27 Dec: the preset calibration, Benchmark (e6b514cd), render scale limit, learning Automatic and the one-time switch (c194b171), the coloured blocks on the RP6 (Turnip driver fault, docs/VULKAN_PORT.md).

- [x] (27 Dec: Turnip driver fault, docs/VULKAN_PORT.md) **RP6: flat red, green or yellow 32x32 blocks on a wall for one picture** (seen once, 26 Dec, build b048f3a2, Turnip v26.0.0 R8, RT Low, Old Chaos Shrine under the purple sky). 4 pictures within 0.5 s of one 20 s recording; none in about 9 minutes of other fights on that stage, with the same settings or with reflections, shadows or the frame replay off. The blocks lie on the wall itself (the floor reflects them) and are cut off by scenery in front; the log shows nothing. Suspected, not proven: the driver, or one shader core with wrong draw data. Next step when it shows again: record it, find the pictures with `tilecheck.py`, then try `TU_DEBUG` and the phone's own driver.
- [x] The Android app took long to start (user, 26 Dec): fixed in 3432cd3e (startup.md). On the RP6 with all mods 3.4 s to the first game picture, was about 6 s.
- [x] RT Low below 90 on the Deck (26 Dec, Kain NT vs Lightning NT, Old Chaos Shrine): 85-88 pictures/s. The graphics card needs 11 ms a picture at 3x (the RT pass 3.6 ms), and the render thread needs 10.5 ms too: at 1.9x (Dynamic Resolution) the card needs 7.7 ms and it still shows 86-88. Done 26 Dec: the slow-down was the graphics memory filling up after the frame replay stopped (7f920f8c, check `sp_replay_rt_free`). Now 87.6-90 of 90 there, 82-89 over a two-minute fight, memory level at 650-690 MB; the RP6 shows 95-118 of 120 (it never had the leak).
- **Take from the VR branch**: 52233f46 (false desync alarm for a fighter with a summon request that only one copy has in view). Both copies need the fix.
- **EX orbs / EX core for a tag-in** (user, 21 Dec 21:50, Terra on the Deck): orbs fixed (`ORBLIST_OLD`, `sp_extra_orbs`). The core without gauge: damaged gear in the save, next item.
- **45 fps at the end of the match on the Deck, even with all enemies dead** (user, 21 Dec, 292a652e): one cause fixed, fallen fighters were still drawn (`PARKDRAW_OLD`, `sp_parked_draw`: 622 -> 382 draws with two out). Wants a measurement on the Deck.
- **A forfeit hung the FFA when a CPU slot fighter was down at HP 0**: fixed (`FORFEITMID_OLD`, `sp_ffa_forfeit_hp0`).
- **Main bc721393 merged** (a comments/docs cleanup, with the steps in tools/clean_comments; the code of all 449 changed files compared equal to c3d6c990).
- **Another character's gear in the save** (user, 22 Dec: "this kind of bug can never happen again"): Terra's Set C became another player's Tifa's after a win on 20 Dec 04:07 ("Side By Side" = no EX at all). Fix: `TAGTEAM_SAVEREC_OLD` + `LOADOUTGUARD_OLD`, check `mp_save_loadout`; rollback-qa.md. The user's save is restored on the Deck (backup of 20 Dec 03:52). Learned abilities: none lost in 55 saves. Older damage since 30 Nov is still in that save; offer the 30 Nov sets, only with the user's OK. Builds up to c3d6c990 can still do the damage.
- **Equipment the player does not own** (user, 22 Dec: "dont allow equipment to be set that the player doesnt own"): `OWNGUARD_OLD`, `sp_own_gear`. The user's save is repaired with `savetool` (30 Nov backup + the original PPSSPP save); his abilities are kept (Bartz has a moves mod).
- **Emendatus in the full regression** (user, 22 Dec): moved to its own session (user). There is no such check yet; what was found: docs/xdelta-mods.md "Open issues", files in ~/dissidia/emendatus_handoff.
- **ffa_worst splits (summon cut-in; `extras` at frame 6813 = a CPU Kain's EX Burst)**: one cause, a frame delivered in a loading pass got no UI update. Fixed (`TTRB_LOADUI_OLD`, `mp_rb_loadui`); rerun ffa_worst x9.
- **Resync layout guard gap**: fixed (`RS_LAYOUTPEEK_OLD`, `mp_rb_layout_split` with TEST_ROWSKIP).
- [x] **New: double tap L = lock on to the closest enemy** (user, 22 Dec: "a double tap of L (lock on button) to change target to closest enemy, only when there is more than one enemy"). Closest standing enemy to the player; nothing changes with one enemy left (a plain 1v1 keeps the game's own L). Three or more quick taps must not trigger it (user, 22 Dec). Works for a slot fighter and an extra, follows a remapped L, and must not fire on L + Circle / L + Square (assists) or on an L hold. The choice is made from the synced pad words, so it is the same on every copy and survives a re-simulation. Check: FFA offline (closest is taken; one enemy: no change; the L chords do not trigger it) and one online run with 0 NETSYNC mismatches. Done: `LOCKHOLD_TAP2_OFF`, `sp_lock_tap2`, `mp_rb_lock_tap2`.
**User reports, 22 Dec, FFA on 552734e5 (Deck + laptop + RP6; logs `~/dissidia/rbsolid/dev1222a`). Each: root cause, `_OLD` opt-out, failing check.**

- [x] R1. Wrong victor: Vaan (laptop, out since 88 s) did the victory animation; Kain (Deck, an extra) had won. Fixed: `FINWINNER_OLD`, `sp_ffa_finwinner`.
- [x] R2. Kain's result showed a level-up from Lv 1; Kain is Lv 100. Check the save was not changed. Fixed: `RESLEVEL_OLD`, `sp_ffa_finwinner` (display only; the row took the dead slot fighter's record).
- [x] **New (user, 22 Dec): give CPU fighters a random assist, and they keep it all match.** Done: tag-team.md "CPU fighters (22 Dec, user)"; checks `sp_cpu_assist`, `mp_rb_cpu_assist`, opt-out `CPUASSIST_OLD`. Its file loads when the fight starts (one per frame), as a player's own pick does. The CPU in a main slot keeps the one the game gives him.
- [x] **Item 4, the main cause (22 Dec):** once a player is out for good, the game drew his camera 1.4 km towards the parked body and swept the stage for walls on the way, 1400 steps; caught on a wall (5 of 8 stages tried) it did so EVERY frame until the match ended (offline stage 12: 14 ms a frame on this host; the Deck online 5 -> 33 ms). `campull_hook`: a camera move over 100 m is a jump, no wall pull-in. Check `sp_cam_jump`, opt-out `PSPRECOMP_TAGTEAM_CAMJUMP_OLD`. Deck online with the fix, stage 12, whole match: 7.9 ms of game thread, 36 fps on average (render 25 ms a frame is the limit now); the comparison run without the fix never got its camera caught on a wall (8.1 ms), so the Deck only shows that the fixed build stays level, not the gain.
- [x] **Item 6 and probably item 1 (22 Dec):** the `emitters` split: an undo kept the effect list's next pointer when the sound thread had written its line too; that fighter's later effects were lost for the match. Fixed, check `mp_rb_fxlist` (fails with `PSPRECOMP_ROLLBACK_SNDSHARE_OLD=1`). Yuna: same symptoms, not reproduced, needs the user's word. **Second half, same day (emit7: 2 of 12 failed):** the sound TASK made such a line foreign for the rest of the match (r7, split at 9181). Fixed, check `mp_rb_fxlist_task` (`PSPRECOMP_ROLLBACK_SNDTASK_OLD=1` fails it).
- [x] **Command limit after a rollback in Terra's EX mode (emit6 r2, emit7 r9):** the CALL check took emptied memory for a list. Fixed, check `ge_garbage` (`PSPRECOMP_GE_ZEROS_OLD=1` fails it). Confirmed: emit8 11 of 12 PASS, the other run never reached the lobby (test setup).
- [x] **Crash (22 Dec, emit6 r8):** a wild vertex index from a stale display list; fixed, `ge_vertex_tests`.
- [x] **S1 (user, 22 Dec, 630bef8f): FFA desync in the second match.** User's guess: the fighters' levels changed on the laptop between the matches; that must not desync. Logs `~/dissidia/rbsolid/dev1222b`. **Done:** not the levels (they were the same on all three). The Deck freed Onion Knight's freshly loaded file with last match's leftovers and built Cloud in slot 1. `filemake_hook`, check `mp_ffa_leftnew`.
- [x] **S2 (user, 22 Dec): FFA: a desync is not repaired by a resync.** Find out what the resync did (or why there is none in a tag / FFA match) and make it repair. **Answer:** the resync ran, but it copies values between equal memory layouts; with another fighter in a slot every address differs, so it is refused. The cause (S1) is fixed; no full-memory copy.
- [x] **S3 (user, 22 Dec): FFA: the fighter picker after a match cannot be left: it goes back to the tally screen.** **Done:** `mp_ffa_tallyback`.
- [x] **S4 (user, 22 Dec): FFA: the tally screen stays a long time after everyone chose Next.** **Done:** a press while the hidden retail scene still counted was lost; it is repeated now. `mp_ffa_tallyback`.
- [x] **S5 (22 Dec, found while testing S1): one copy goes on to retail's "round 2" instead of the result screen** (the old intermittent failure of `mp_ffa_own_session`). Cause: the round was booked for the side of the last fighter standing, also when that side was booked as beaten. `grp_winner_rec`, tag-team.md. **Done:** `mp_ffa_leftnew`.
- [x] **A split of the projectile emitters is never repaired (22 Dec).** Fixed: the resync takes over the pool's order and the projectiles' random seed (`PSPRECOMP_ROLLBACK_RS_EMIT_OLD=1` = old; suite `fault_corrupt_emit`; rollback-qa.md).
- [x] **Repairs mixed effect objects and hit sparks (22 Dec, found with injected faults).** Since 292a652e a resync patched the effect system's memory; the sparks always were. Endless display lists, a frozen copy, projectiles that never end. Fixed (see rollback-qa.md; 16 of 18 desktop repeats passed). One of the two failures was a motion trail count that no repair could change: fixed too (`RS_TRAIL_OLD`, `LEARN_CHECKED_OLD`, `mp_rb_fx_block`). The other is the next item.
- [x] **Learning right after a repair (22 Dec, hardening).** By-design learning waits for 120 running frames after a split (`LEARN_SETTLE_OLD`, 1b4550da). First reported as the cause of the endless splits: NOT proven, the 4 opt-out runs all recovered. See the next open item.
- [x] **Rollback regression, set `all` (46 scenarios) on 372fc005, 22 Dec.** 43 PASS counting reruns alone. `fault_corrupt_learn` = the bug above, fixed; `fault_corrupt_pad_lag` = next item; `net_30v60_100` = lowest 5 s 55.8 fps against a 55.8 limit (mixed-rate dip, another session's games ran alongside). `det_force_30v60` showed one 83 MB memory step in a rerun, 4 of 4 repeats without it (same class as the 12 Dec memory steps). On 1b4550da: `ffa_rb_100`, `tag2_rb_100`, `det_orb_resync` PASS.
- [x] **A split that comes back after every repair (`fault_corrupt_pad_lag`, 22 Dec).** The repair left the fighter's state, move, motion and attack record pointers as they were (rollback-qa.md). Opt-out `PSPRECOMP_ROLLBACK_RS_MOVEPTR_OLD=1`, suite `fault_corrupt_move`. With the fix `fault_corrupt_move` PASS, with the opt-out FAIL; `tag2_rb_100`, `ffa_rb_100`, `det_orb_resync`, `net_100` 2 of 2 each; `fault_corrupt_pad_lag` 0 repeated splits in 16 runs before +0x3A4 was added (3 of 24 without the fix); with +0x3A4 no split right after a repair in 48 desktop runs (`ms_*`; 44 PASS, 2 memory growth only, 1 never connected, 1 = next item).
- [x] One value parts long after a repair that held (rollback-qa.md, OPEN): 2 of 20 `fault_corrupt_300` before +0x3A4, 1 of 12 `fault_corrupt_pad_lag` with it (`fighter1.camctl`, then the fighters). Injected fault only. Repeat with `PSPRECOMP_ROLLBACK_RS_DUMP=<dir>/d_%p`. **23 Dec: a cause found and fixed: the fighters' animated model (its current motion) was never repaired (`fighter_gmo`, rollback-qa.md). Seed 7 split again in 3 of 3 runs, 0 of 3 with the fix.** A second cause is left: 1 of 20 `fault_corrupt_300` on fb5910f7 parted 10 frames after three repairs (`fighter0.pos.y`), 40 recorded runs (c300d): 1 failed, 2 split again for a while. **Fixed: leftover data in the EX Force spheres (`sphere_word`): 40 of 40 pass (orbfix).** Known limit: a projectile in flight at the repair (settles in 2 to 4 s). The drift 60+ frames after a repair is fixed too (F1). **Closed 23 Dec on 7db59a30: `fault_corrupt_pad_lag` 24 of 24 repaired once at frame 400, no second split (desktop `padlag3`; 4 FAIL on `no_memory_growth` only, 31-41 MB/min on one copy, limit 25).**
- [x] Merged `rt-capture-cost` (22 Dec, #255, #231, #232, rooms over 10 players). On the merged build PASS: `mp_no_partyselect`, `mp_own_confirm`, `mp_team_preset`, `mp_room_host_leave`, `mp_ffa_group_picks`, `mp_ffa_own_session`, `mp_ffa_leftnew`, `mp_ffa_tallyback`, `tag2_rb_100`, `ffa_rb_100`, `fault_corrupt_move`; `sp_rt_memo` on the desktop (fails with its opt-out).
- [x] R9. (done fb5910f7; the user confirms online) Grey screen in the DEFEATED animation for a player who lost early (user, 23 Dec, laptop): the pose used the LAST loser's fighter while the camera shown was this player's parked body. Fix finpose_hook (his own last fighter, its camera marked as shown), check sp_ffa_finpose.
- [x] R10. (done fb5910f7, repaired in 1.8 s on the RP6 over mobile; the user confirms in a real match) Desync with the RP6 on mobile (user, 23 Dec; logs ~/dissidia/rbsolid/dev1223b): only the Deck (the one side-1 viewer) split at frame 15018. a) A CPU tag-in's random assist (mine, 22 Dec) was drawn from the rand() word, which had already parted by 66 draws (7 on the Deck, 9 on the others). Find who draws per viewer; the word also seeds the simulation's effect sequences and was not compared. b) All 14 repairs gave up after 10 s: ~19,000 line groups asked for, since the by-design differences are only learned at frames 601 / 781. **Done: the word is restarted from the match seed every frame, the assist comes from the seed; differences are learned again after each load (mp_rb_cpu_assist, mp_rb_relearn). Open: the test with the RP6 on mobile.**
- [x] F1. (user, 23 Dec) A slight position drift after some forced repairs. Causes: the EX Force spheres' random word, and pages only the guest had written (a broken wall). Fix written, tests running.
- [x] F2. (user, 23 Dec) No frame-rate lock online: a 30 fps player must not hold everyone at 30 in tag / group / free-for-all with rollback. Rule changed; the check no longer compares the latched chase rate.
- [x] R3. (dropped by the user, 24 Dec) One opponent left: the assist teleport put the player far up in the sky. User: Kuja's assist, X follow-up (script 800); works all the time, this happened once. Kain was a tag-in (an extra) that time. Not reproduced as a fault: the follow-up goes to the foe's own place (7 follow-ups in a solo FFA: 7.6-11.7 from the foe at any height, up to y 29 behind a foe thrown to 39), and Kuja's hit had just thrown the target up (y 2.4 -> 11.2, same on all three devices). `[BIGMOVE]` now logs the next one; close it if the landing is near the foe.
- [x] R4. One opponent left: the lock-on held a fighter that does not exist until the target was changed. Fixed: `LOCKCORE_OLD`, `sp_ffa_lockpark`.
- [x] R5. Final kill camera in darkness. Fixed with R1 (the camera framed the dead winner at the park spot).
- [x] R6. Cross on our FFA tally still opens the retail "Tournament" party screen (Player Party 2 - 3 Enemy Party, DEFEATED). Fixed: `RESCOVER_OLD`, `mp_teams_result` (our tally stays up until the retail result scene is gone).

1. **CPU Yuna (char 28)** (user, 21 Dec FFA): her moves show no effects and do no damage. Two separate faults. **Missing effects: same cause as item 2, fixed with it** (a CPU Yuna in a crowded solo FFA lost about 60 effect models). **Missing damage: confirmed in the user's log, cause not known.** `dev1221t/deck_prev.log`: from 158 s to 865 s she makes dozens of 100xx attacks and lands no hit (her foe's HP and her own BRV never change), NETSYNC 0 mismatches, so every copy computes the same. Not the model table: the solo CPU Yuna (`~/dissidia/rbsolid/torn/cy1`, tool `cpuyuna.sh`) spawned 16 objects and landed 13 hits with the table full. Not a failed file load (all 7 files and 6 packs placed). Not the fighter list cap: the fallen are left out of it, and extras 6 and 7 hit normally in `dev1221d` / `dev1221e`. Next: an online FFA with many tag-ins before her, `PSPRECOMP_TAGTEAM_WORLDLOG=1` + `HITREGLOG=1`: do her aeon objects (kind 3, `FUN_0884FA84`) spawn, and do their hits register? Also ruled out (21 Dec night): full effect tables (hits land with all four full), the 45 pack records (18 used at most in a crowded FFA of four), the pack release for room (`PSPRECOMP_EFFECT_POOL_EXTRA=0x380000 PSPRECOMP_FX_BRIDGE=0`), the 9th / 10th body (others hit from there). The build now always logs `[FXPOOL] effect pack NOT bound`: look for it in the next device log. Side find: with a small pool the release for room also takes the packs of a character that is loaded ahead of its call-in (solo; loaded again, only slower).
2. **Terra's Tornado invisible**: fixed with the user's go (21 Dec), the user sees it again (22 Dec: "seems fixed already"): the effect model table held 700, full after several tag-ins; all four effect tables are 4 times as big now (`TAGTEAM_FXTABLE_OLD`, `sp_fxtable_room`; rollback-qa.md "effect models missing in a crowded match"). Wants the user's confirmation on the Deck.
3. **RP6 screen "goes crazy"**: fixed (see Done), wants the user's confirmation on the RP6.
4. **Deck under 30 fps, RT off**: main cause fixed (see Done), wants a measurement on the Deck in a full FFA. **Measured 22 Dec (552734e5, dev1222a/deck.log):** 42-68 fps in 20-93 s and 116-125 s, 80-90 otherwise. The long frames: (a) waits for a peer in tag event windows, up to 1 s in every 5 (`[TTWAIT]` tag-event; frames of 225-604 ms with 12-17 ms of game CPU); (b) a tag-in's load: 504 ms in file reads once, `rebuild_begin` 127-187 ms. **Found 22 Dec, a big part of (a):** CPU fighters without an assist asked for one every 2 s (80 times that match), each time stopping prediction for 8 frames: fixed (`XASNONE_OLD`, `mp_rb_xas_nofile`); wants a new measurement in the user's next FFA. `[TTWAIT]` names the causes now. **(c) drawing (22 Dec, six fighters alive, RT off, contact shadows + SSAO high):** the render list is the limit (14-17 ms), game logic 2-4 ms. Fixed: byte-by-byte `memcmp` in the zig builds (`psp_memcmp.cpp`, 54 -> 60 fps). Fixed: every fighter draw woke all 6 shadow-capture workers for a job of a few microseconds; now one per 8 waiting jobs (`CAPTURE_WAKE_OLD`, `sp_capture_wake`): 61 -> 82 fps, two runs each. Fixed: the 0.2 s freeze as four fighters spawn (the start-spot search walk-tested all 192 candidates; `SPAWNSCAN_OLD`, `sp_spawn_scan`). Left: the online cost. **(b) file reads: fixed 22 Dec** (the archive is read ahead in the background; `READAHEAD_OFF`, `sp_readahead`; look for `[IO] read ahead` and `file reads` in the Deck's next log). Other Deck frame-rate work (Task 11 steps 1-4: re-simulated frame cost, game-thread cost online) stays under this item.
5. `mp_snd_prelink` with the final check code: done 21 Dec evening (fix PASS, `SNDPRELINK_OLD` FAIL; `~/dissidia/rbsolid/snd1221`).
6. `emitters` split (ffa_rb_100 1/10 frame 8151; seed 233 v233/new3 frame 3482; garbage calls from an extra's damage handler state, [BADHDL]): not reproduced in 22 desktop runs on d05ea01f. Keep open; rerun on new builds. Seen again 21 Dec evening: `b1221l/suite/ffa_rb_100_r2`, frame 11309, after a Laguna shot (script 10063) and a rollback; repaired by one resync. Seen again 22 Dec (gate8bd/team r1, 1 of 7). 20 traced repeats on the desktop (d399028a, `desk_emit4.sh`): 20 of 20 PASS, no split.
7. #225: measure several rematches in one RP6 session (`~/dissidia/rbsolid/rp6_mem225.sh`) before closing.
8. The user's full FFA test (laptop + Deck + RP6): no desync, nobody acts before the fight starts.
9. Older open items:
   - **#230**: closed; 0 of 12 forced desktop runs froze. Reopened once by ffa_worst r2 (stall after a CPU tag-in, entrance-io wait); the pause fix (21 Dec) covers it, rerun ffa_worst x3 before final close: 3 of 3 PASS (22 Dec, 72deb859).
   - **#229**: forced ffa_rb_0 x4 PASS; one desktop run (f230b r4) still ran a state-only re-simulated list into data ([GE_GARBAGE_END] 0x0989D000 CALLing the model pool block 0x20872E3C that the re-simulation rewrites). Lead: state-only lists must not CALL into blocks the running re-simulation writes; confirm with a write watch on 0x20872E5C.
   - **Seed 233** (10-copy teams soak `mp_soak3.py --n 10 --mode teams --lagged 4,9 --secs 180`): (a) jobs read before the host's roster, (b) freed graphics entries held: both fixed; three 10-copy desktop soaks on 0b358a73 CLEAN (22 Dec, `v233y`: 0 mismatched frames, 7-11 tag-ins each). Open lead: a split of the BREAK bit (fighter +0x384 0x800000, rollback-qa.md "The BREAK bit, decompiled") and one hash taken mid-rebuild file load (netplay.cpp hash vs ring_capture; copy I's resync gave up).
   - Spectate camera "two views": fixed (`ENTRCAM_WARPEASE_OLD`, `sp_entrcam_ease`), wants the user's confirmation.
   - Laptop (AMD, Windows) white textures: **fixed 22 Dec** (31 failed textures in the user's last FFA, 4047 blocks; small images share blocks now; `VK_OWNBLOCK_OLD`, `sp_tex_blocks`). Wants a look at the laptop log's `[VKMEM]` after the next match. **Also the cause of that match's two worst stalls on all three devices** (567-642 ms at 43.3 s and 47.4 s): the laptop's graphics thread hung over 500 ms (`DrawSync: the GE is still working`) 1 and 4 log lines after a failed image, and the Deck and RP6 waited for it. Next match: no `image ... failed` and no in-fight `DrawSync` line on the laptop.
   - Task 5 steps 2-4 gate (tag2_rb_100 10/10 and ffa_rb_100 10/10 PASS on 8bd818ff, 22 Dec; mp_rb_ground_guess x5 PASS; 1v1 gate done, open there: fault_corrupt_20_load (quick repair, 22 Dec) and fault_corrupt_pad_lag; forced #228 recipe: 12 of 12 PASS on 0b358a73, desktop `emit14`); Task 6 steps 1-3: full regression, device fights, close #182 with commit links (#233 and #228 are closed).
   - Task 6 step 4: tag / FFA rollback on by default ("All modes") only after the user's go.
   - Re-run `mp_pack3_corec` and the `mp_rb_agree` opt-out: done 22 Dec (PASS; the opt-out fails).
   - Device confirmations pending: analog hysteresis, MGRHEAP, floor moved, HUD sprites, bench max HP.
   - Task 10 step 5 / docs.

## Failing regression checks (user, 28 Dec: fix them, don't explain them away)

After the open fixes. Root cause for each, in the game or in the check; done when the whole list passes on the server and the desktop.

- [x] `sp_ffa_finpose`: "the pose is the human's own fighter" (char 29 seen)
- [x] `mp_rb_event_delay`: 4798 ms held for tag events (< 4000)
- [x] `mp_rb_tt_hostexact`: the pick opened again on the fighter just taken (greyed out, takes no Cross); mp_fast moves on now, passed in the full run
- [x] `mp_rb_loadstep90`: no run-now STEP line
- [x] `mp_rb_agree`: failed without a reason in the summary
- [x] `sp_chase_two_cam`: passes on 2aa646f8
- [x] `mp_soak_teams10`: ran out of effect slots at different times per copy (pools 256 now, `mp_fxpool_room`), and the check counted waits twice
- [x] `mp_rb_slow_link` (game) and `sp_vk_join` (check): fixed in 2e5f6cc0, passed in the full run

Full run on e0c3639e (28 Dec): 255 pass, 9 fail, 5 more only on a rerun. Each has a cause and a fix (details: testing.md "A check that fails once has a cause"):

- [x] Game: `mp_rb_finish_ph4` (finish in a guessed frame), `mp_soak_teams10` (effect slots), `mp_rb_gewalk` (drawing list), `mp_rb_summon_tt` (nobody could summon once a hit had put a fighter out for good; `sp_out_summon`)
- [x] Check: `mp_rb_loadstep90` and its neighbours, `mp_emendatus_ffa_rb`, `mp_emendatus_2v2`, `sp_lock_tap2`, `mp_teams_finorder`; overloaded host: `mp_fx_heap`, `mp_ffa_out_predicts`, `mp_rb_ts_lead`
- [x] Game, found by the repeats: one copy froze for good in a rollback free-for-all (open since 20 Dec): a sound wrote through its undone owner into a thrown object's list link (`mp_rb_sndowner`)
- [x] Test tool: machines testing at once joined each other's rooms (`PSPRECOMP_ADHOC_TEST_LOCAL`)
- [ ] The whole regression again on the commit with all of this: every check must pass on its first run

TV static on the Pixel (28 Dec), ruled out on the train stage, GTX 1660: missing waits (sync validation 0, control 40), two images in one memory (0 of 12,000), memory freed before the GPU was done (0 of 16,900, control 1,509). Left: the PowerVR driver, or something only its setup does.

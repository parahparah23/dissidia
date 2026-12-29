# Tag team battles: how they work, open items

Two or more fighters per side on the stage at once; the rest of the party comes in when a fighter is KO'd, and lock-on
cycling switches between the foes. Code: `runtime/tagteam*.cpp`. "Confirmed" = read in the recompiled code
(`psprecomp dump <analysis> 0xADDR`); "inferred" = a guess to check in a run.

This file keeps the open items and the sections that explain the design. The closed items and dated work logs were removed
in Dec 2026; the text may still name them ("Batch forty-two", "round 7"). To read one:
`git show d0d57bd9:psprecomp/games/dissidia/docs/tag-team.md`. Add only open items here, and delete an item when it is fixed
(the commit is the record).

## TODO (open items, newest first)

- **TODO (19 Dec, final review of PR #253): `PSPRECOMP_TAGTEAM_PARKY_OLD` has no check that fails reliably.** `mp_teams_lockcycle` fails with it only when a fighter happens to spawn on a floor below -20 (stage id 8 did once; pinned to stage 8 everyone stood at -4, and no stage has its main floor below -20), so a low-floor targeting regression can pass the suite. Needs a test aid that puts a foe on a low floor (or a stage / spawn that always does).
- **TODO (16 Dec, found while testing the mod-share drop, pre-existing): online team2 desync from frame 0-1 when a HUMAN Bartz fights and the two copies have played different rooms before.** Three local copies, no mod anywhere (`~/dissidia/tt/netdrop/e5_nomod_r2light`, `e1_nomod`): room 1 A+B (Lightning, Bartz CPU fill) in sync; room 2 B+C; room 3 A (human Bartz) + B: every frame mismatched (427 of 427), first `fighter0.body.y` / `fighter0.block*`. The same with B as human Bartz vs C in room 2. With the same room history (A+B, then A+B again) it stays in sync. Lightning / Vaan fights in the same flow stay in sync. The Bartz fighter's blocks come in two variants (block400 `44C840B5` vs `763E879C`), split by each copy's room history, not by mods. Tag rollback off (default). Separately, with `PSPRECOMP_TTROLLBACK=1` the first A+B room already desyncs (frame 752 `battle_clock`, also with no mod: `rb2_nomod`).
- **TODO (11 Dec, user: low priority, 2v2 / FFA first): online 3v3 split on the host only (x19_team3, desktop + laptop + RP6, rollback branch).** The host's team mate (the 5th extra) split between t=132.9 and 133.7 s; its `+0x380` flags already differed at a mid-battle KO's finish start, and NETSYNC fired only at frame 4271 when that mate took slot 0 (the extras compare covered the first 4 extras until b0ba2bf6). Only the host differed: it is the one gcc build, the laptop and the RP6 (clang) agreed. Not proven to be the compiler. Logs `~/dissidia/rbqa/x19_team3/`.
- **TODO (11 Dec, user: low priority): online 3v3 split at frame 999 after a brave break, with forced guesses (`PSPRECOMP_TTRB_MISPREDICT=1`, local mp_diverge team3, 1 run in 3).** Copy B broke an extra (char 8, BRV 139 -> 0, no hit on record) at t=33.20; copy A never did; at frame 999 the battle clock differed by one step (784.3 vs 782.3) and most fighter fields with it. The same class as the 2v2 open item "a break in a guessed frame skips a step" (testing.md). Next step: `PSPRECOMP_NETSYNC_WIDE=1` runs to date the first differing extra block. Logs `~/dissidia/rbqa/mpq3/team3_2/`.
- **TODO (user): eyes of all fighters stay closed, on any device, trigger unknown.** Not reproduced: 0 cases in `tools/eye_sweep.py` (30-1000 fps, idle, KO, EX Burst, 2v2, FFA, slow GE, 31 characters), nor with pauses (`sps_menus.py --pauses`). Always on: `[EYESTUCK]` (framerate.cpp) logs an eye that has not blinked for 8 s of the fight, with the layer that failed (`state` / `pattern` / `ticks` / `transfer` / `texture`) and the time since the last model form, fps change and face event. Next step: that line from a log where it happened (RP6 logs before the detector: `~/dissidia/rp6logs/eyes_1207/`).
  - *Update 9 Dec (branch vb-a, not fixed, no root cause yet):* `FUN_0886E5D0` is pure integer (no float ops in the generated code), so arm64 vs x86 maths is ruled out. Host (Vulkan/vkgl, 120 fps, LOGIC30 on, `PSPRECOMP_FACE_LOG=1`): `[FACESTAT]` 60 ticks/s per model and 4-15 cell changes per 5 s, so blinks and mouth shapes are stepped and copied (GE block transfers into the face textures, `PSPRECOMP_XFER_LOG=N` logs them) with the face step hook and 30 Hz logic. The RP6 log has the same transfer pattern; one model there copies the same cell (40,96) for all three groups (not seen on the host in 1v1; unexplained). Not tested: HD texture pack on (settings had `hd_textures=1`, `recomp-hd`; no full pack on this host) and Turnip/Adreno. Suspects left: texture-pack replacement of the face target texture after a cell copy (pending/provisional entry in `psp_ge_texture.cpp`), or the Adreno Vulkan upload of a re-decoded texture. Next: RP6 run with `hd_textures=0` and `PSPRECOMP_FACE_LOG=1 PSPRECOMP_XFER_LOG=2000` to split HD pack vs renderer.
- **UPDATE 9 Dec (branch vb-b, fb7ee634): NOT reproduced on the host, still TODO for a device check.** Single player ffa4 (CPU slot / human KO'd), 2v2 and 3v3 (extra KO'd): no CPU fighter's foe / target / lock word ever names a downed fighter (new `[TGTAUDIT]` log, measured before aim_fix; regression `sp_cpu_downed_target`). Existing guards: aim_fix + ai_score valid() use standing(). If it still shows on a device, send the log (TGTAUDIT lines). Original text: **TODO (7 Dec, user): CPUs must not lock on to downed players.** A CPU fighter should never pick a downed (KO'd, waiting to tag in) fighter as its target, and should switch away when its target goes down (2v2, 3v3, FFA; offline and online).
- **UPDATE 9 Dec (branch vb-b, fb7ee634): single player FFA not reproduced on the host** (cycling L over slot / extraE / extraP, also after a CPU KO + tag-in: [HUDLOCK] panel follows every switch). One gap fixed for online FFA (panel stayed on `other` when a driven extra locked his own former slot body); untested online. Original text: **TODO (5 Dec, user): in FFA, switching targets does not move the HUD to the newly locked-on target** (the lock-on panel keeps the old fighter).
- **TODO (5 Dec, user, online 2v2): two points left.** CPUs could spawn outside the map: probably fixed by the out-of-map teleport (`[OOB]`, tagteam.cpp), not re-run online. What happens when a spectating human comes back in was never checked.
- **TODO (5 Dec): tag rollback desyncs, all modes.** Online FFA with tag rollback failed 6 of 12 runs on this host and 3 of 12 on the desktop (real GPU; DESYNC at frame 743, 130 of 1510 frames mismatched, a battle cut short), 0 of 12 with `PSPRECOMP_TTROLLBACK=0`. First differences at hit / KO frames (a slot fighter's `+0x380` / `+0x384` flags, `+0x3E4` / `+0x3E8` hit record), in the rollback re-simulation. 5 Dec, user's RP6 + Deck online 2v2 on build 6: DESYNC at frame 592 (fighter1.motion_time, then body x/y/z), three resyncs of 0.6-0.75 s each on the RP6 (the lag), the RP6 then killed by Android low memory and the Deck left after 30 s and froze (black / green flashing). Then the online 1v1 (rollback) stalled on both sides at frame ~915 and the Deck froze after it (branch net-stall-fix). So v0.1.32 ships with rollback OFF everywhere (`comm_battle.cpp` g_rb_enabled, `rollback.cpp` engine; `PSPRECOMP_ROLLBACK=1` turns it on for 1v1 / Group Battle; rollback_suite sets it) and runs EVERY tag battle in plain lock-step: tag rollback is off by default (`tagteam_net.cpp` g_rbt_cfg; `PSPRECOMP_TTROLLBACK=1` turns it on; rollback_suite's tag scenarios set it). Team 2v2 / 3v3 also failed in QA now and then (`mp_same_lan` 20 mismatched frames, `mp_div_team2_internet` too short; desktop, 18 runs: 4 FAIL, all with two different copies (team2_internet 3 of 6, team2_lan 1 of 6, identical copies 0 of 6); ~/dissidia/t2_rb_desktop/). Find the cause in the rollback re-simulation and fix it for every mode, then turn rollback back on for FFA. Diagnostics: `PSPRECOMP_ROLLBACK_FWORDS=2`, `PSPRECOMP_TTTICKORDER=1`; logs ~/dissidia/work_ffadesync/runs/, ~/dissidia/ffa_rb_desktop/.
  - *Check 17 Dec (code on main):* still open. Tag rollback is on for 1v1 only by default; FFA and the team modes run it only with Settings > Rollback netcode > All modes (`tagteam_net.cpp` reset, `PSPRECOMP_TAGTEAM_FFA_ROLLBACK`). What is left is tracked in GitHub issues #224, #228, #229, #230 and #233.
- **PARTLY FIXED 10 Dec (branch rollback, fef39e57): tag rollback splits under forced mispredictions (FFA).** Desktop two-copy runs, `tagteam_test.py --only mp_div_ffa_lan --env PSPRECOMP_ROLLBACK=1 --env PSPRECOMP_TTROLLBACK=1 --env PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1 --env PSPRECOMP_TTRB_MISPREDICT=7 --env PSPRECOMP_TTRB_MISPREDICT_ONE=1 --env PSPRECOMP_TTRB_MISPREDICT_DEPTH=4`, plus `PSPRECOMP_NETSYNC_WIDE=1 PSPRECOMP_NETSYNC_WIDE_NOLB=1` to name the field (the wide lock-block fields differ on every frame of a tag battle: each viewer locks onto its own opponent). Fixed, each with a switch back to the old behaviour:
  - **The frame number in a re-simulated pass.** The live delivery leaves `g_F = f + 1` before the battle's tasks run; the re-simulation ran them with `f`. A KO replayed by a rollback logged "stream 3 driven by the AI from frame 1020" on that copy and 1021 on the other, and the next member spawned on different frames (extra2 split at frame 1065; the resyncs could not mend it). `dissidia_ttrb_resim_pre` now sets `f + 1` and the net object's frame word (`PSPRECOMP_TTRB_RESIM_F_OLD=1`).
  - **The driver schedules are journalled** (`sched_note` / `sched_revert` in tagteam_net.cpp, keyed by a sequence number saved with the host state): a KO in a guessed frame that the rollback undid left the AI driving that stream on one copy. Forfeit entries (made by the delivery, never re-simulated) are put back after a revert (`PSPRECOMP_TTRB_SCHEDJ_OLD=1`).
  - **`g_parked_down` and the extras' KO-path fields (`camslot`, `replaced`) are in the host state** (ttser mask bit 0x800): an undone park left the body in `g_parked_down`, and the REPARK guard moved it off the stage at once in the re-simulation, 4 frames before the other copy (extra0 position split at frame 582).
  - netplay.cpp `dissidia_netplay_ls_set` also sets the hash's frame (`g_hw_frame`), so a re-simulated frame's hash masks the rebuild word by that frame.
  - The "[WATCHDOG] no root pass for 3 s, phase 1" line in every run is the battle load before frame 1 (after the roster wait), not a stall.
  Results: the KO split is gone (0 mismatches over 1030 frames in the run that showed it; both copies "AI from 1021"). The first split of the stress runs moved from frames 582-778 to 1065-1155.
  **Still open (why tag rollback stays off by default):** a rollback can re-simulate ACROSS a spawn (call-in) that ran live after the guessed frame. The spawned actor's memory is rewound, but the extras' table (`g_extra`, `g_nextra`, `g_late_q`) is not, so the re-hashed frame shows the new member on one copy only (st7: extra2 at frame 1065 on A only; st4: A's game thread hung right after the spawn). The KO that queues the call-in can be in the guessed frame itself. `g_late_load` is not in the host state, and the frame hook moves it to `g_late_q` in the same pass, so restoring it alone would queue the call-in twice. Tried and reverted: delivering frames only on confirmed state while a tag event is in flight. It answered 'wait' while a rollback was pending, the game went through its loading loop, and the rollback taken there split the battle clock (st8 / st9: `battle_clock` from frame 484). A proper fix needs either the spawn's whole host state in the snapshot (re-run by the re-simulation) or a spawn frame that no rollback can reach back across, without 'wait' answers. Logs: desktop `~/dissidia/rbqa/st1` .. `st10`.
- **PARTLY FIXED 9-10 Dec (branch vb-b, cd7452b3), device test needed: Terra's summon after Kain fell mid-summon.** Reproduced headless (desktop, Deck save, `ffa4`, CPU side 1: forced summon at 14 s, `PSPRECOMP_TAGTEAM_KO_ON_SUMMON=1:3` KO's the caster mid-summon, `_TESTSTONE_KEEP=x` gives the tag-in a loaded stone, `FORCESUMMON_SLOT=1:...` presses for him): the summon entry (bs+0x754+40*side, +8 = 1) freezes while the caster is down; sum_track's stone rebuild (FUN_08890BB8) at the call-in then reset +8 1 -> 0 under the running summon (exactly the RP6 line at 288.7 s) and the newcomer's requests were let through but no summon ever started (old build: requests at 28 s and 45 s, no `+8 0 -> 1`). Fix: the rebuild waits until the entry is idle (`[SUMLIVE]`); `PSPRECOMP_TAGTEAM_SUMLIVE_OLD=1` = old. With the fix the entry stayed intact and the frozen summon finished by itself at 48 s (22 s after the call-in); a newcomer's summon AFTER that was not verified (the harness stones are random and a later run had no starting summon) and no regression check exists (random stones). Open: the frozen summon still plays out only after the tag-in comes in; a summon request during that time is let through but only served later. Original text: **TODO (4 Dec, not a priority; RP6, FFA single player): after Kain fell with his summon still active, his tag-in Terra could not summon.** User: both have manual summons, same buttons; Kain's summon was the Moogle (it did Tonberry), "because I died it never activated but it stayed on the screen. Maybe that's why I could not use it". Logs kept in `~/dissidia/rp6logs/summon_1204/` (`rp6_last_run.log`, the RP6 game log; `host_forcesummon_sum1.log`, a host attempt). RP6: t=239.77 Kain's request let through (`[SUMLOG] rules step: slot fighter 09D0C090 summon request let through (uses 1)`, uses 1 -> 0, `[SUMLOG] side 0 summon entry +8 0 -> 1`); Kain KO t=251.8 (booked 268.7, kill cam x3, fixed on branch ffa-ko-fixes); t=288.7 Terra into the slot: `[SUMSTONE] entry rebuilt ... stone 25 -> 18, summon 33 -> 18`, `[SUMLOG] summon entry +8 1 -> 0`, `uses 0 -> 1` (her own use, looks right), then NO summon request is logged at all: the press never reaches the rules step (FUN_08A23DA8). Likely: the side's summon from the fallen caster is still running in the summon manager (`g_sum_mgr`, 09AEE40C on the RP6) and its gates (PSPRECOMP_TAGTEAM_SUMGATE=1: FUN_08A235C0 / 08A23454 / 08A07504 / 08889B10 / 0889120C / 08891944) refuse a new one, or the HUD / command keeps the old one. Host repro so far: `fast_start.py ffa3 --party-save --env PSPRECOMP_TAGTEAM_FORCESUMMON_SLOT=0:14,0:60,0:75 --env PSPRECOMP_TAGTEAM_DEBUG_LOWHP=16 --env PSPRECOMP_TAGTEAM_SUMGATE=1 --env PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1` did not get to a summon (no [SUMLOG] request line; the forced request probably needs a stone / summon gauge the host save's member lacks). Next: a save with a manual Moogle stone, end of a running summon when its caster is KO'd / rebuilt.
- **TODO (4 Dec, parked): EX Burst finale explosion not drawn for an added character built on Shantotto (device).** An added character (roster.txt extra, charId 35) built on Shantotto (21): on the RP6 its EX Burst reaches the Magic Burst finale (the objx text record 2 is looked up at the end) but the final explosion is not drawn; retail Shantotto with the same input (✕ then DOWN on each spell-menu option) gets it. Ruled out on the device: the extra's moveset (its effect package rebased back to Shantotto's id 3183: no change) and model (Shantotto's retail 1p gmo in the slot: no change). Also seen: Shantotto's spell-menu cursor auto-advances after ✕, the extra's does not. The desktop harness cannot reproduce it: scripted presses (fast_start + `exburst player`, ✕/DOWN taps) never reach the finale text for either character. Next step: a tracing APK and a device run of both characters with identical input, diffing the burst module (Shantotto code 0x08ADC000-0x08AF1000, dispatcher FUN_08AE17FC) and the effect spawns. Not the summonstone path (FUN_08890BB8 keys on the equipped stone, not the charId).
- **TODO (4 Dec, branch rollback): investigate the L30 slow-tick frame spread before turning it back on.** It is now off by default (`PSPRECOMP_L30_SPREAD=1` or Settings > Debug > Frame Spread turns it on). Rollback re-simulation makes the live frame slow, so every rollback slipped that machine a frame, and 30 fps play got drawn-only frames. To do: exclude re-sim time from the slow-tick test, decide on the online lock-step rule, re-check the Deck spikes, and audit drawn-only frames at 30 fps. Notes: [l30-frame-spread.md](l30-frame-spread.md).
- **x86-64-v3 follow-ups (30 Nov, shipped in v0.1.29 for Linux x86-64 only):** (1) not yet verified with a real baseline-vs-v3 online session (mp_test with one baseline and one v3 copy, expect 0 desyncs); (2) the installer builds the game twice on capable CPUs (v3 build is ~as long as the first on a clean build; the object cache reuses it on updates); (3) Windows: DONE 2 Dec (branch cpu-level, untested end to end): the baseline exe starts `psprecomp_runtime.v3.exe` (CreateProcess, same command line/cwd, waits, relays the exit code, job object kills the child with the parent) when the cpuid check passes; release ships sdk_v3 for Windows too; Android: outline atomics only (done, branch cpu-level; a separate ARMv8.2 fp16/dot-product build was dropped by the user 2 Dec); (4) measure on the Deck (Zen 2).
- **PARTLY CHECKED 2 Dec (branch graphics-todos): FoV and tall mode.** Fast start on the host (GL, 900x1000 tall window, `PSPRECOMP_TOUCH=1`, FoV -20 / 0 / +40) and on the desktop (Vulkan, RT shadows + RT reflections + SSAO, tall window, FoV -15 / 0 / +40): the tall layout, HUD rows, touch pads, RT and SSAO draw correctly at every FoV; no new defect reproduced. +40 on a tall window is a 90 degree vertical FoV (the camera field 50 + 40) and stretches the floor and sky textures into radial streaks (expected for that projection, not a bug in the layers). The `[CAMFOV]` path (camera object field, so culling and the lock-on ring follow) works. Still unchecked: effects that read the game's projection (screen-space lock-on ring drift at large FoV, banter close-ups with `ge_set_fov_scale` at the same time as an offset), widescreen + tall + FoV together, the Android window shapes. Needs the user's concrete screenshots of what is still wrong. Original text: - **TODO (user 29 Nov): FoV and tall mode still cause major visual issues.** The field-of-view setting and the tall-screen (portrait / tall aspect) mode still produce big visual problems; investigate both again (see the FoV / borderless work on branch fov-borderless).
- **PARTLY DONE 2 Dec (branch cpu-level): installer work files out of the home folder.** Since PR #178 everything lives in the `Dissidia012` subfolder of the picked folder (default `~/Games/Dissidia012`), nothing in the home folder itself. Now the wizard's desktop build step sets `PSPRECOMP_TIDY=1`: `psp_build.py tidy_work` deletes the generated code (`output/`, `overlays/`), analysis json, EBOOT/OVL extracts and stamp after a successful build, and the objects and libraries in the build folder (a few hundred MB; regenerated on the next update/rebuild; `objcache` holds every object, so updates remain fast). Not done: a separate temp/XDG location for the build folder (the game binary lives in `build/`, scripts assume one work folder; moving it would need a work/install split in psp_build + setup_from_iso). install.sh (source checkout) still defaults to `~/dissidia/work`. Original text: **TODO (user 29 Nov): installer work files out of the home folder.** The desktop installer creates its work folder (e.g. `work/`) in the home directory. Put build/work files in the system temp folder and spill over into the chosen install folder only when temp lacks space (or keep them inside the install folder's hidden subfolder if that is simpler and avoids a 2nd copy); never leave clutter in the home folder, and clean up after a successful install.
- **Cecil's big-panel portrait blank when locked on (user, RP6 26 Nov, FFA 4-way, `desk_logs/rp6_cecil_portrait_1126_1807.log` + `.png`): cause on the device NOT proven; two real defects fixed, check on the RP6** (tree ttcecil, branch tt-cecilface, "Batch seventy-six"): the 20 Nov pixel-arena workaround could never move a portrait (the arena was asked for mid-battle, region 2 is gone by then) and its 0E000000 line missed this portrait (data at 0D155A20); portrait prepare skipped extras with charId 0 and HUD-made pictures. Now the arena is reserved at install, every region-3 portrait is moved, every stage character is prepared at spawn. Next: if it is still blank, the log now has `[TAGTEAM] WARNING portrait pixels of char N changed` and `portrait pixels A -> B`; try `PSPRECOMP_TAGTEAM_PORTHI=1` (data stays) and a run without the HD texture pack.
- Breaks: general rule + break log (user 26 Nov: repeated breaks in FFA, 2v2 break without being hit) DONE 26 Nov (tree ttffbrk, branch tt-ffabreak2, "Batch fifty-four"). OPEN: the 2v2 no-hit break was NOT reproduced; the new `[BRKEVT]` / `[BRKHUD]` log lines are there to catch it on the next device run. Device test not done (RP6 held by another job).
- **Pre-battle "Round N / VS" page (user, 25 Nov): shows the real tag line-up (tree ttvs, branch tt-vsscreen).** Done on the host and with two linked copies: see "Batch forty". Open: Opponent Info (the page after it) still shows the retail target; rules text is not on the page; devices not run.
- **User play-test 23 Nov (RP6, after PR #129 merge), not started:**
  - Android install never finishes (a player's report, 23 Nov): over 50 minutes, then the setup crashes; 500 GB free, 16 GB RAM, no other information (device / Android version / log unknown). Needs the live install log + crash detection / share to diagnose; check the compile step's memory / thread count on big devices (zig "1 at a time" on Android), the Android low-memory killer / background limits during a long compile (foreground service, wake lock), and a watchdog / per-step timing in setup.log.
    - 26 Nov (not tested on a phone): the build was limited to 3 compile jobs on any device; it now uses every core as far as the free memory allows and logs each file's time and peak memory, and an UPDATE compiles only the files whose code changed (the object cache). The first install is still a full compile. **Still open:** the live install log / crash detection.
  - From the PR #129 play-test comment (RP6, online through the relay, logs on the upstream branch `logs/tagteam-rp6-22nov`):
    - `DESYNC at frame 0`, whole blocks of the host's own fighter (`rp6_desync_1122_2242`): not explained. The other player's log is missing; most likely leftover memory in unused fighter fields of a machine that had played before (hp / pos / script / body agree). The diagnostics of "Batch twenty-eight" name the field in the next such log.
  - Online (2 machines, RP6 log `~/dissidia/tt/desk_logs/rp6_spectate_terra_1122_2207.log`): after the human died, spectating was not right; then he came back as TERRA (`GET READY: YOU'RE UP NEXT - TERRA` 196.8 s, `CALLIN queued` 199.8 s) as an EXTRA this machine drives (`chase camera on the extra this machine drives 09D5E970`) instead of in his slot - the camera did not follow / turn correctly and L could not change the lock-on (camera and lock-on are bound to the slot fighter). At 229.6 s the slot was rebuilt as Terra and the chase camera went off.
    - (23 Nov: changed, the player's own next member now takes the slot back; see "Batch five".)
  - 3v3: many partner fixes do not apply to the second partner (the code assumes one extra per side). 26 Nov re-audit + 10-character match ("Batch 3v3b"): nothing left found that still assumes one extra per side in the played paths (tag-ins, extras' KOs, results, HUD stacks, banter queue); the open points are listed there. 23 Nov: the Assist Off partner pick, the overhead
    panels and the HUD refresh fixed (see "Batch six"); the clone-only SELECT swap and the KO take-over always took the LAST partner: fixed 25 Nov ("Batch seventeen").
- **Proper PvE (humans vs a CPU party): DONE on the host (21 Nov, tree ttfa, section "Proper PvE: a CPU party the host sets up"; the old keeper is behind `PSPRECOMP_TAGTEAM_KEEPER=1`).** Open: 3 or more humans, a CPU party with more than the host's rows when a human also joined it, an Internet (relay) session, the CPU lead's own level (it keeps the owner's save level of that character; its AI strength / type do follow the row), a real device.
- **10-player tests of the online modes (21 Nov, rig `~/dissidia/tt/net10m`, `runcase.sh TAG 3v3|ffa4|ffa3|pve|pve3v3`):**
  - 3 v 3, 10 humans: 2 of 3 runs in sync to the same result on all 10. The third had a local GE fault on 3 machines (`[GE] Hit command limit` after a rebuild, ~2 battle fps). **Cause found 26 Nov ("Batch 3v3b"): the GE was slower than DrawSync's 500 ms valve (and the rebuild's 3 s wait), so the game freed / reused model memory under a running list; both waits now follow the GE's progress. The fault itself was not reproduced at the current head (the rebuild's GE wait of 22 Nov already closed the path of that log); verify with the 10-player rig on the devices.**
  - Free-for-all (4), 10 humans: 2 runs in sync, same result on all 10; the result screen takes ~3 min to appear.
  - PvE, 5 humans: retail drops the CPU party's 5th row when its owner has a row of his own, and `read_party()` then rejected the whole list (CPU party of one). Fixed 21 Nov: the list ends at a trailing 0, and the host can add at most 5 minus the owner's own rows (`bp_row_cap`, log `[TTBP] CPU party is full`); 3 runs in sync (2 PvE + 1 PvE with 3 v 3). Open: the picker hint still shows when the party is full; PvE with spectators in the room.
- **9 Dec: "the RP6 does not draw data at >= 0x0E000000" is NOT true for fighter models.** With `PSPRECOMP_HIRAM_START=0E000000` (debug knob, psp_hle_kernel_memory.cpp: high RAM starts there) the tag team model pool sat at 0x0E000000-0x0FF80000 and the NT Lightning (3.9 MB GMO, 66,427 vertices) drew on the RP6 like the default pool at 0x0C800000. The NT Lightning "invisible" reports of 25 Nov came from the mod itself (3-weight vertices, then a mirror match of two >65,536-vertex fighters, which builds and draws on main now); the Android pool cap of branch modded-models-tt is not needed. The portrait / overflow-heap cases above were not re-tested.
- **Sephiroth invisible on the RP6** (a call-in whose textures used the texture overflow heap): the overflow heap moved from high RAM (0x0E780000) to region 2 (21 Nov). On the Android emulator (desktop GPU, rig `~/dissidia/tt/emu`, `EMU_REMOTE=192.168.2.131`) the Sephiroth call-in and its portrait render (21 Nov, ea1cc5f); still confirm on the RP6.
- **Assist Off online, round 10 online**: an enemy hit on a running assist call (swap) was not seen online (no natural hit in 32 calls, no test aid to force one). Everything else of Assist Off online CHECKED 21 Nov (section "Assist Off online, 21 Nov").
- **Multiplayer issues 1 and 3** (desync at a human partner's attack; 10-player end split): not reproduced in 5 clean 10-player runs after the party-read fix; keep watching with the 10-player rig (`~/dissidia/tt/net10x/rig2/run10.py`).
- **Dark view during a second partner EX Burst** (reported by the PR #117 author, not seen on a device).
- **Accessories: forced negative test** that a call-in never gets the original fighter's conditional boosts (code read + logs say per fighter).
- **TODO (user 30 Nov, LOW PRIORITY): scene / HUD split, then FSR 2/3.** Foundation: render the 3D scene into its own image and draw the 2D HUD / menus afterwards at native resolution, so temporal upscaling and frame generation never touch (smear) the HUD or menus (the user's rule). Our runtime tells 2D (through-mode) from 3D draws; risk: retail effects that mix them (screen copies, 2D sprites over the scene). On top of it: FSR 2/3 temporal upscaling (MIT; needs depth, per-pixel motion vectors from the per-draw previous/current matrices we already record for the 30 Hz interpolation, camera jitter) and FSR 3 frame generation (has a HUD-less input; compare with the Frame Generation row, [frame-rate.md](frame-rate.md#frame-generation)). FSR 1 (spatial) was done separately (branch fsr1). DLSS: not planned (NVIDIA only).
  The scene / HUD split now exists for battles (`psp_ge_draw.h`, used by frame generation: [frame-rate.md](frame-rate.md#frame-generation)); it copies the scene before the UI draw task. Since 28 Dec the fight HUD has its own picture at the HUD Resolution setting (`hud_scale`), drawn over the scaled scene.

### Done, still cited from the code

- **DONE 10 Dec ([97f687a4](https://github.com/schindlershadow/dissidia/commit/97f687a4), branch [qol-menus](https://github.com/schindlershadow/dissidia/tree/qol-menus)): Tag Team and Training always reachable.** The two rows go under the Battle Mode list's last row whatever its length (3 rows before the story is cleared); the cursor skips the game's Labyrinth-row handling on a short list (PSPRECOMP_TAGTEAM_ROWS_OLD=1 = old). Host-tested with a locked save; not on the Deck. Original text: **TODO (6 Dec, user): single-player Tag Team and Training must always be reachable.** Their menu entries sit under the Labyrinth entry, so they only show once the save has unlocked Labyrinth. Test with the Deck save "Schindler" (SD install, ms0 SAVEDATA slot 01, Labyrinth not unlocked). Show Tag Team and Training in the menu whatever the save's progress. Reported again 8 Dec.
- Regression now runs divergent two-copy online checks in parallel (user 26 Nov, tree ttreg2, branch tt-regress2, "Batch eighty-one"): `tagteam_test.py --baseline` = 2 single-player checks + identical-copies control + 6 divergent runs (Team 2v2 / 3v3 / FFA x LAN / Internet via a local relay), `--jobs 4`. With the Deck's save it FAILED on the CPU fill (fixed, see below); see "Regression: reading a failure" in "Batch eighty-one". OPEN: the divergent runs use the Deck's save from `~/dissidia/tt/s2/saves/deck/ms0` (`--save-b`, `PSPRECOMP_TEST_SAVE_B`); a real phone as the slow copy is not covered.

## Batch: v0.1.36 online desyncs, per-battle state, build fingerprint (9 Dec, branch online-fixes)

**Desync 2 (frame 4, `fighter0.block1000`), cause proven.** Reports `673b65cd` / `2f65d1fc` / `a53ce403` (`~/dissidia/desync_v0136/match2_frame4/`). The RP6 had played the match before
in the same app run; the Deck and the Pixel had restarted. Frame 0/1 dumps (`[NETDUMP0]`) are identical; at frame 4 fighter0's `+0x10CE` (summon uses) differed.
`sum_track()` (tagteam.cpp) books each slot member's summon use and gives a NEW member 1 use when he has 0; its book (`g_sum_used`, `last_key[2]`, `g_sum_spent_real`) was cleared only when
`g_bs` changed, but the battle setup object sits at `08B87668` in every battle. So on the RP6 `last_key[0]` was still Squall (24) from match 1: in match 2 Squall in slot 0 was "the same
member", kept 0 uses, while the fresh machines logged `[SUMUSED] side 0: slot fighter char -1 -> 24, summon uses 0 -> 1`. The same bs key reset the summon-stone hold / owner (`g_st_hold*`,
`g_stone_owner`) and the extras' given-use map (`g_hs_sum_given`, keyed by actor address, and extras reuse addresses: the RP6 also lacked the partner's `summon uses 0 -> 1 (his own use)` line).
**Fix:** all three key on `g_battle_gen` (one step per battle setup); the test-aid / log-only resets keyed on bs (EXBLIFT, FORCEHIT specs, FORCESUMMON_SLOT, retail assist list) too.
`PSPRECOMP_TAGTEAM_SUMBS_OLD=1`: the old bs key. Check: `ffa_banter_test.py` (`sp_ffa_banter_order`, `--baseline`) now also asserts that the second FFA of one process gives every
slot fighter that got `summon uses 0 -> 1` in the first battle the same again (with `SUMBS_OLD=1`: FAIL).

**Desync 1 (frame 4314, `fighter0.pos`), cause found: the same character in two players' parties of one group.** Reports `844299e0` / `5a4813cf` / `f5fa2a76`. RP6 = host (Ender), Pixel =
Googolplexic, same group; Deck = Schindler. Ender's tag-in was Vaan (11) and Googolplexic's main was Vaan. `[TTVS] line-up` on the RP6 / Pixel: `team 0: S24/You R11/You R21/Googolplexic |
team 1: S31/Schindler P11/Googolplexic R30/Schindler`; on the Deck: `... | team 1: S24/Ender P11/Googolplexic R21/Googolplexic` (no R11). The human-driven extra `09D4E890` (Vaan,
Googolplexic) was spawned on side 1 on the RP6 and the Pixel (`[TTLOCK] extra 0 ... side 1`, foe `09D18110`) but on side 0 on the Deck (foe `09D26850`); `owner_record()` (keyed by side +
char id) found no record on the RP6 / Pixel (`NO owner record, falling back to this machine's save`); the Deck booked Squall's hits on him as friendly fire (`[FRIENDLY] ... hits its own team
mate extraE 09D4E890`). The fight was different from t=5.5 s; NETSYNC compared only the two slot fighters and so flagged it 140 s later, when the extra's state reached a slot fighter. The roster /
pick fix belongs with the FFA same-group TODOs (branch ffa-group-picks).
**Detection fix:** NETSYNC now always compares a new value `extras` (netplay.cpp): a hash of every extra's started / call-in flags, side (`+0x10CC`), position, script, motion time and HP. The
value count goes from 66 to 67 (a build without it reports "different builds?"). `PSPRECOMP_NETSYNC_EXTRAS_OLD=1` (both players): 0 as before. The full extra structs, brains, lock blocks and the
random sequences stay behind `PSPRECOMP_NETSYNC_WIDE=1` (they may hold per-viewer bits).

**Older 2v2 / FFA desync at frame 75 (test-1205, RP6 + Deck), explained.** `tag_fighters` = fighter count (3 on both) + a hash of their characters: the third fighter differed. The CPU fill of that
online FFA (2 humans + 1 CPU) was `FERAL CHAOS` on side 0 on the RP6 and `TIFA` on side 1 on the Deck (`[CPUFILL]` lines; VS line-ups `P32/CPU` vs `P26/CPU`). The two machines ran DIFFERENT
builds (`95fa75997b31` vs `8b8770ef733c`, the build-id stamp bug fixed 5 Dec on fix-build-id-stamp), both from before d24a8e86 (6 Dec: "CPU fill pick no longer timing dependent", the pick
seeded by the party records, not by the fighters existing at that moment); the side comes from `eff_mask()`, which online is the host's FFA (`ffa_now()`) on current main. The doubled Bartz
pack on the RP6 was not the cause (abilities do not change `tag_fighters`). Covered by `mp_ffa_cpu_damage` (2 copies + CPU fills, NETSYNC 0 mismatched).

**Generated-code fingerprint in the build id.** `runtime/CMakeLists.txt` hashes the generated code at configure time (SHA-256 over `generated/batch_*.cpp`, `dispatch.cpp`, `mid_entries.cpp`,
`init_array.cpp`, `funcs.h` of the output and of every overlay set, sorted by path; NOT `data_sections.cpp` (region strings: the US and EU EBOOTs share the code) nor
`include/recomp_fingerprint.h` (timestamp)); a regeneration rewrites `fingerprint.json`, which is a configure dependency. `psp_gen_fingerprint()` (runtime/src/main.cpp, see below) gives 6 hex digits;
`local_commit()` (net_packs.cpp) appends `+g<hex>` after the `+m` math fingerprint: `<commit>+m<6>+g<6>` (28 characters, the build-id field holds 32). A build from a stale generated tree
now shows "another player runs build ..." like another commit. Opt-outs: cmake `-DPSPRECOMP_GEN_FINGERPRINT=OFF`, env `PSPRECOMP_GENFP_OFF=1`; test aid `PSPRECOMP_TEST_GENFP=<hex>`.

**Fingerprint mismatch between the APK and the desktop / Deck (19 Dec, the third time).** Two causes, both fixed. (1) The overlay folders were hashed in list order, and
`android/build_game_and.sh` lists them supacc first (cb538f vs 03b77d from the same code): `runtime/cmake/psp_gen_fp.cmake` now sorts them (cmake `-DPSPRECOMP_GEN_FP_ORDER_OLD=ON`:
list order). (2) The real one: the hash was a compile flag of `psp_report.cpp`, which is in the prebuilt CORE; every SDK build (Android's `core_and` is configured with
`PSPRECOMP_OUTPUT_DIR` only, the release installers' core with no game at all) baked a hash of the main output only (442ebf vs 7c2c09) or nothing. `psp_gen_fingerprint()`
now lives in `runtime/src/main.cpp`, the game target, and both `runtime/CMakeLists.txt` and `runtime/sdk/CMakeLists.txt` compute it with `psp_gen_fp.cmake` (installed with
the SDK) from the game's own output + overlays (sdk `-DPSPRECOMP_GEN_FP_SDK_OLD=ON`: main output only). The value is a 6-char literal built inline (short-string), so
`strings` on the binary does not find it: read it from the build's `build.ninja` / `flags.make` (`PSPRECOMP_GEN_FP=`) or the configure line "generated code fingerprint".
Regression: `tagteam_test.py --only build_gen_fp` (in `--baseline`, 4 s).

**Summons after a fighter is out (28 Dec, `kogate_hook`).** `mp_rb_summon_tt` failed about one run in four: a summon was refused for 20 s. Retail's summon gate `FUN_08A235C0` starts no summon while any
fighter of the actor list carries the KO bits (`+0x388` / `+0x38C`, masks in the literal words at 08A24BB8 / 08A24BBC): in a 1v1 the fight is decided by then. A fighter who is out for good stands parked at
(5000, 5000) and keeps the bits a lethal hit left (`+388 00007062`), so after the first one nobody could summon for the rest of the match. Three more rules use the same test: the HUD's pop-up notices
(ovl `FUN_089E9B18`, `FUN_089E9C64`) and a short slow motion (`FUN_08ACF084`). For the length of these four calls the bits of a fighter who is knocked out, parked, and has nobody on the way in (`ko_gone`) are
taken off and put back. During the KO itself, and while a next member is coming in, a summon still waits, as before. The fighters come from the two slots and `g_extra`, not from `all_fighters()`: that one leaves
out the extras who are down. Opt-out `PSPRECOMP_TAGTEAM_KOGATE_OLD=1`. With `PSPRECOMP_TAGTEAM_LOG=1`, `[SUMGATE] ... the summon request of X waits (n steps): <reason>` names the gate that holds a slot
fighter's request. Regression `sp_out_summon` (baseline). Battle state only, so all online copies must have it: don't mix builds.

**Forfeit while a fallen slot fighter is parked (`[FFAFORFEIT]`).** Found by the 9 Dec baseline on a loaded host: the fight KO'd the CPU slot fighter before the scripted pause > Forfeit and
the first Free-for-all never ended (battle clock frozen, `[KOLOOP] ... skipped` every frame). Pause > Forfeit puts retail's forfeit bit on the human's slot fighter (`+0x388 & DAT_089CA0B0` /
`+0x38C & DAT_089CA0B4`, the pair `FUN_0888C048` reads for the result, battle-engine/menu-other.md; measured `+388 00007002`, mask 2) and the finish step (ra `0888C2C4`) asks for the finish;
`ffa_held_ko_only()` (the KOLOOP / KOSRC guard for a slot fighter parked for his tag-in) skipped it for ever. Now a pad-driven slot fighter with live HP and that bit makes the guard stand down:
the finish runs and the KO flow books the forfeit as before. Battle state only. Opt-out `PSPRECOMP_TAGTEAM_FFAFORFEIT_OLD=1` (hangs). The `[KOLOOP]` line now also prints the caller, the human's
HP / script / `+388` / `+38C` and the masks. Regression `sp_ffa_forfeit_held` (baseline): `ffa_banter_test.py` with `KOLIST=cpu:15` + `KOLIST_NAT=1` (the forfeit comes ~15 s after the KO, the
tag-in still pending); PASS new, "never ended" with the opt-out. The held-KO checks `sp_ffa_park_callin`, `sp_ffa_tagin`, `sp_ffa_ko` stay PASS with no `[FFAFORFEIT]` line.

## What the battle looks like today (confirmed)

**Two fighters, hard-wired.** The battle setup `FUN_0888BA0C(bs)` (EBOOT, called from `FUN_0888C4C8`) builds the whole
cast:

| bs field | meaning |
|---|---|
| `+0x4C` (76) | battle mode (5, 6, 0xD, 0 are handled here; 6 swaps the per-side data) |
| `+0x38` / `+0x3C` (56 / 60) | the two fighter actors (slot 0 / slot 1) |
| `+0x54` (84) | the slot the human plays |
| `+0x7D8` / `+0x7DC` (2008 / 2012) | the two fighters' setup data (char info) |

Each actor is made the same way: `FUN_08831320(0x12D0)` (allocate), `FUN_088729A0(side)`, `FUN_088470B8(setup)`, then the
fighter constructor `FUN_08B39E5C(mem, a, b, side, 0)`. The code after that is all `for (i = 0; i < 2; i++)`: the
foes are cross-linked with `FUN_08836DA4(a, b)` (`a+0x300 = b`, so `+0x300` is "my enemy"), per-fighter records
(stride 0x1060 in `bs`) are copied into each, the lock-on block is initialised (`FUN_08B3B1B8`), and the camera /
HUD take the two actors from `bs+0x38`, `bs+0x3C`.

**Actor kinds** (byte `actor+0x542`, set by the object constructor `FUN_0883975C`): 0 fighter, 1 assist (master at
`+0x1108`), 3 summoned / thrown object (master at `+0x5D4`), 5 bullet, 6 the dash's fixed-point target.
`FUN_0883739C` (is fighter) is true for kinds 0 and 1. Assists are real, fully loaded second characters that
already live in the battle next to the two fighters, so the engine can run more than two character actors.

**Actor fields used for targeting:**

| offset | meaning |
|---|---|
| `+0x300` | the enemy fighter (set at setup; `FUN_08AB32B8(actor)` returns it, kind 0/1 only) |
| `+0x1108` | the "partner": an assist's master; for a fighter it is also what lock-on falls back to |
| `+0x2FC` | the current target (what `turn_to_target`, homing dashes and projectiles read; getter `FUN_08836D8C`) |
| `+0x5AC` | the lock-on block (see below) |

**The lock-on block** (battle overlay, `FUN_08B3B0B4` .. `FUN_08B3B550`). This is the "cycle lock" system:

| block field | meaning |
|---|---|
| `+0xF8` (248) | owner actor |
| `+0xFC` (252) | the locked target actor |
| `+0x108` (264) | mode (0..3); `+0x10C` (268) previous mode; `+0x110` (272) / `+0x114` (276) index into the mode table |
| `+0x118` (280) | "changing" flag |
| `+0x12C` (300) | table of mode handler objects (each has virtual functions at vtable +8 / +16 / +112: enter, update, get-target) |

`FUN_08B3B280(block)` = current target (asks the active mode handler), `FUN_08B3B0B4(block, target)` = set the target
(also copies it into `owner+0x2FC` through `FUN_08B2F17C`, which clears it again in `FUN_08B2F22C`),
`FUN_08B3B3EC(block, mode, flag)` = change mode. The target the block hands out is "any kind", so it is not limited to
the one enemy: this is the part to reuse for cycling between two enemies. The mode handlers that enumerate the
candidates have not been read yet.

## Spike results (14 Nov, `runtime/tagteam.cpp`, `PSPRECOMP_TAGTEAM=1`)

A third kind-0 fighter (a copy of the CPU fighter's setup data, so no new assets) is made after the setup and the
engine accepts it: it is updated every frame, stands where it is placed, becomes "ready" and is started with the others,
and the fight, HUD and result screen carry on. It does nothing yet (idle action, no AI choices, not on the camera).

What it takes (all confirmed in a run):
1. The construction: `FUN_08831320(0x12D0)`, `FUN_088729A0(side)`, `FUN_088470B8(bs + 0x7DC)`, `FUN_08B39E5C(mem, siderec, info, side, 0)`.
2. The setup's per-fighter init for that side: `FUN_08B01090(buf, side)`, then the actor's init through
   `*(actor + 0x544)`-style vtable slot at `*(actor + 1348) + 256` with `(actor + off, G + 0x1060 * side, buf)` where
   `G = 0x09AFB8A0` (per-side records), the two flag bits (`actor + 1456` bytes 7 / 8), and the lock block init
   `FUN_08B3B1B8(actor +0x5AC block, 3 words)`. Without it the actor ticks but never gets a script.
3. Placement `FUN_088359A8(actor, vec4, 1)` and the brain `FUN_08A64078(brain, 2)` / `FUN_08A64100(brain, 15)`
   (`brain = actor + 0x5C4`).
4. **The battle flow step `FUN_088887A4(bs)`** drives the start: it is called every frame until both fighters in
   `bs+56` / `bs+60` are ready (`FUN_08B2F9E0(actor)` = bit 0x10 of byte `actor+1456`), then calls
   `FUN_0882FA10(actor + 304, 1, 0)` (start action 1) for each and sets `bs+72 = 1`. The spike wraps it: it holds the
   flow until the third is ready too, lets the original run, then starts the third.

Test notes: actor addresses differ between runs (do not watch fixed addresses; `PSPRECOMP_TAGTEAM_WATCH=<hex off>` arms
the write watch on the human actor + offset from inside the hook). `PSPRECOMP_TAGTEAM_LOG=1` logs the steps.
Menu fast-forward above 1x misnavigated the menu walk (landed in the story), so the walk runs at normal speed.

5. **AI.** The brain (`actor + 0x5C4`) is given the setup's CPU settings: `FUN_08B2F2E4(actor, 0)` and, for control types 1
   and 2, `FUN_08A640CC` / `FUN_08A64100` with record halfwords +3894 / +3896. Two more things were needed: the target
   (`FUN_08B2F17C(actor)` copies the lock block's result into `+0x2FC`; the lock block target is set with
   `FUN_08B3B0B4(block, foe)`), and clearing **bit 2 of `actor+0x380`**, which the CPU brain tick `FUN_08A64400`
   treats as "skip this actor" (set at construction; the retail two fighters lose it after the intro; what clears it
   there is not found yet, the spike clears it every tick).

With all five the third fighter fights: in a run Squall faced two Lightnings and the new one dashed and attacked
(script ids 400 / 460 / 1 / 2 repeating). The brain's per-fighter `partner +0x1108` of a retail fighter is its **assist
actor** (kind 1), which is why `+0x1108` is not a team mate pointer.

Still open: the camera does not frame the third fighter, the lock block's cycle is not wired to it, the human has no
partner yet.

## Group battle: the real 2nd party members from the start (tag-real, 14 Nov)
User spec: no clones in a group battle; the match starts with the two party members on each stage.
- **Where it is decided:** the party record (`bs + 0x13C21 - 6`, see "Party (group) battle roster") is **not filled yet when the setup runs**, so the
  extras are queued as before (clones, `g_late_q`) and converted once the battle runs (`bs+72 != 0`, frame hook `dissidia_tagteam_frame`, once per battle):
  `party_partner_char(team, hum, cpu)` returns the party member after the one on the stage (the slot fighter's charId, first match in the list order,
  a count of 1 = no party = 0); with an id and a file record the queue entry becomes `info_slot = 100 + charId`, goes through `g_late_load`
  (`load_character` from the frame hook, outside any fighter's update; without a linked session one character per frame, [loading.md](loading.md))
  and spawns after the intro like every late extra. Plain battles and
  `PSPRECOMP_TAGTEAM_NOREAL=1` keep the clone. `g_real_partner[team]` makes the reserve strip start after the partner (members 3+).
- **Verified (headless Party A: Jecht, Squall, CoD, Terra, Yuna vs Lightning, Vaan, Laguna):** `[TAGTEAM] team 0 extra: party member 15 (SQUALL)`, `team 1 extra:
  party member 30 (VAAN)`, both with their own models in the screenshots, HUD panels `SQUALL` / `VAAN`, strips `COD TERR YUNA | LAGU`, script changes 21-42 per
  fighter in 35 s (all four act), camera 1 bad frame in 800; `tagteam_test.py --baseline` PASS (clone battle and plain 1v1 unchanged).
- **Still copied from the slot fighter:** HP / bravery / attack of the real member (known limitation, see the load_character notes).
- **KO swap and pad swap do NOT work with real members** (`[TAGTEAM] swap: H owns 68 blocks, P 67: not clones`, the call-in keeps working but a slot
  fighter's KO with a real partner has nobody to swap with, so the retail rules end the match for that side). Why, from `PSPRECOMP_TAGTEAM_SWAPPROBE=1`
  (`[PROBE]` lines: the differing words of the slot actor Jecht against the extra Squall, 545 numeric words, ~60 pointer words):
  1. `content_swap` exchanges the contents of equally shaped owned blocks and leaves every pointer that goes outside the owned blocks with its address.
     For clones that is right (the model instance / file objects are interchangeable); for two characters the external pointers are the character
     itself: `+0178/017C/01C0/01C4/0390/03A0/049C/0BA0..0BA8/0CE0` (heap objects of the model instance, 0x0AFF.... vs 0x0B01....), the info record `+02F8`,
     `+05A4/05A8`, `+0844`, the form table `+0D5C`. Those would have to move with the content, while list links (`+04A0/04A4`), brain, lock block,
     assist (`+1108`), the overlay per-slot table words (`+0394`) and the player flag stay with the address, and the unrecorded heap objects keep
     back-pointers to their owner actor of unknown size that would have to be rewritten.
  2. The ownership records (`g_owned`) hold 68 vs 67 blocks of different sizes, so a block-by-block exchange is impossible; moving whole blocks
     (swapping the actor's own block pointers and fixing every back-pointer to the actor address H<->P) needs the list of every object that points back at
     the actor, which the allocation recording does not have for the model-heap objects.
  3. The other route, rebuild the member in the slot's memory (`FUN_08B2EDC4(this, flags)` is the fighter destructor, vtable slot 3 of `0x08B3A9A8`; then
     `FUN_08B39E5C` + the setup's per-fighter init as `spawn_fighter` does, keeping the old brain and lock block because ~50 camera mode words cache the lock
     block) was not tried: it needs the destructor's unregistrations from the world / collision / render lists verified and the HUD portrait re-bound.
  Result: with real members the two on the stage fight, the called-in members (after a KO of an EXTRA) work, but a KO of a slot fighter ends the round; use
  `PSPRECOMP_TAGTEAM_NOREAL=1` (clones) when the swap matters more than real characters.
- Debug: `PSPRECOMP_TAGTEAM_SWAPPROBE=1` (differences + fighter vtable), `PSPRECOMP_TAGTEAM_NOREAL=1`.
## Communications Mode: CPU picks (16 Nov, branch ttcpu; reworked: own rows + CPU rows)
**The game already has the widget.** On the Group Battle Tournament setup screen each player's left column has five rows: the first is the player's
own character, and every further row opens Player Select again (characters already taken are greyed). Retail sends those rows to the other
players (they show up in the order column) and puts them in the battle's party records (`bs + 0x13C21 - 6`, one record per side, in the order
column's order; record index = battle side = party: side 0 = Party A, checked with the parties swapped). In retail every row is a character the
player plays himself, one after the other. That stays the default; in the tag team mode **Square on a row from the second on makes it a CPU**
(the AI fights it) and back. Row 1 is always the player's own.
- **UI** (`runtime/tagteam_menu.cpp`, only while the tag team mode is on in the group: Communications Mode > Tag Team Battle, `PSPRECOMP_TAGTEAM=1`,
  or a member who has it on): hooked on the setup screen's update (ovl_menu `FUN_08AA8F9C(screen)`, it does not run under Player Select; the
  cursor is screen + 0x7CC4 = column, 0 = the left one, and screen + 0x5A4 = its row; retail Square does nothing there), drawn on the game layer:
  a small "CPU" plate after the job name of each CPU row, "Add a character" in the next free row, and in the button bar, left of the screen's
  own R / triangle hints, a Square key (a dark disc with a white square, like its triangle) with "CPU" or "Player" (what Square makes the row
  under the cursor) while the cursor is on a row that can be switched. Square plays the cursor sound. The plain Group Battle draws nothing.
  Screenshots (with the layer): `~/dissidia/mp_ttcpu/n4.png` (A: Lightning, Vaan, CPU Yuna; B: Laguna, CPU Yuna), `n5.png` (A's row 3 back to
  the player), `t2.png` (the host's fighters-per-side choice, older plate placement).
- **Fighters per side.** Two players: no choice; a party with a CPU row has 2 fighters on the stage, else 1. Three or more players: the room's
  host chooses (2 vs 2, 2 vs 1, 1 vs 2, 1 vs 1, Party A first; default 2 vs 2), shown in the button bar as "Tag Team 2 vs 2" with an L key
  (drawn like the bar's R) on the host's screen; L cycles (retail L does nothing on that screen). `PSPRECOMP_TAGTEAM_SELECTOR=1` shows / uses it
  with two players (testing).
- **Sync.** The party records are the game's own data, the same on every machine; whose a member is and whether it is a CPU come from each
  player's tag bytes in the beacons (version 3, 16 bytes; `mp_sync_mode` in tagteam.cpp):

  | byte | meaning |
  |---|---|
  | 0-2 | `'T' 'T' 3` (a member with another version or fewer bytes keeps the group's battle plain 1v1) |
  | 3 | tag team on (this player) |
  | 4 | party: 0 = A, 1 = B, 0xFF = none yet |
  | 5 | bit 0: the room's host |
  | 6 | fighters per side, the host's choice: bits 0-1 Party A, bits 2-3 Party B (1 or 2; 0 = not set); only the host's byte counts |
  | 7 | serial, +1 whenever this player's party, rows, CPU flags or choice change |
  | 8 | number of rows (0..5) |
  | 9-13 | the party's rows (the setup screen's column, the same for every member of the party) in row order |
  | 14 | CPU rows: bit i = row i is a CPU (only the player's own rows after his first) |
  | 15 | own rows: bit i = this player registered row i (version 4, see "N-player lock-step") |

  Local sources (found by diffing the two machines and a run with the parties swapped): `[0x089D7F3C] + 0x18` = the party joined (the block
  goes away when the battle loads, so the last value is kept until the group ends), `0x089D7F44` = 0 on the host, 1 on a member,
  `0x09B6F2B4` = the rows (5 words, zeroed when the setup screen opens, a row is written on its YES), read while the setup screen runs; the CPU
  flags are ours (a row that goes away loses its flag).
- **The party order list.** At the battle setup the group's bytes are copied once (`g_snap`, logged as `[TTCPU] battle setup: ...`, CPU rows
  marked `c`); every decision of the battle uses that copy. A party's list = its battle record in order, each member matched to the row of
  the party's player who registered it: `{charId, owner, is_cpu, local}` (`tagteam_party.h`). `owner` = the player's index in the group's
  players sorted by (party, own character): the same number on every machine (-1 = no player's bytes name it); `local` is per machine and is
  never used for a decision. Logged as `[TTCPU] side N order: *31/p0 30/p0 28/cpu0` (`*` = on the stage, `p<n>` = player n's own row,
  `cpu<n>` = a CPU row picked by player n). Outside a battle the list is built from the bytes alone (players in the same order).
  The owner and CPU flag come from bytes that are at least seconds old when the battle is set up (Enter Battle, the VS screen and Opponent
  Info come in between); a change in the last half second before the setup could still reach the machines differently.
- **Interface** (`tagteam_party.h`): `tagteam_party_order(party, TagEntry*, max)`, `tagteam_party_cpus(party, ids, max)` (the CPU rows without
  the one on the stage), `tagteam_party_humans(party)` (players, not rows), `tagteam_fighters_per_side(party)`.
- **The rule for the continuous match** (to be built by the KO / rotation work): after a KO the next fighter is the next entry of the list,
  whoever's it is (a player's row is driven by its owner, a CPU row by the AI).
- **Battle start, first use** (`comms_partner_char` in the frame hook's partner planning, instead of `party_partner_char` in a Communications
  battle): a side with 1 place gets no partner; otherwise the entry after the one on the stage: a CPU row is spawned through the late queue as
  a real member (`info_slot = 100 + charId`, `g_late_load`, `load_character`); a player's row (also the same player's second character) is the
  marked TODO (a human-driven extra, not built): no partner for now. Clones stay a test option (`PSPRECOMP_TAGTEAM_CLONES`).
- **Bug fixed on the way:** with both players on the same character the old `party_partner_char` guessed which record was the local
  player's from the character alone: B's copy gave Vaan to the other side, the battles split and the session dropped after 10 s.
- **Tests (two headless copies, LAN, host only; 30 fps on both; screens seen in the shots):**
  - Own rows + CPU rows: A (Party A) Lightning, Vaan, CPU Yuna; B (Party B) Laguna, CPU Yuna. Both machines logged the same lists:
    `side 0 order: *31/p0 30/p0 28/cpu0` (the next entry is A's own Vaan: TODO, no partner) and `side 1 order: *27/p1 28/cpu1` (partner: CPU Yuna,
    spawned on side 1 on both). `[SYNC]` hashes (every 30 ticks, 3 fighters) equal in all 130 samples over 65 s.
  - Earlier version (all extra rows CPUs): A's CPU Vaan vs B's CPU Yuna (2v2), the parties swapped with the host's 2 vs 1 (122 equal samples),
    a group without the tag mode (no plates, `r1.png`), and A entering through the real menu row (no env; B learned the mode, `m1.png`).
  - Square toggles a row to CPU and back (`[TTCPU] row 3 (char 28) is now a CPU` / `the player's own`).
  - `tagteam_test.py --baseline` PASS (`~/dissidia/tt/cpu_reg2`).
  - Rig helpers: `~/dissidia/mp_ttcpu/` `tosetup.sh` (SWAP=1 swaps the parties), `reg2.sh`, `reg3.sh` (the test above), `go.sh`, `vshot.py`
    (screens with the game layer), `ramdump.py`; `walk.py` takes `TAGROW=1` (A uses the menu row); `PSPRECOMP_TTCPU_CURDUMP=1` logs the setup
    screen's changing small words (how the cursor fields were found).
- **Open:** not tested with 3+ players (the rig has two copies), so the host choice only ran forced; the menu addresses (`0x089D7F3C`,
  `0x09B6F2B4`, `FUN_08AA8F9C`, the cursor words) are from the EU version only; the Tournament order column ("Random") was not changed in the tests
  (the record followed the row order), a player put on the stage with a later row works with the list as it is (the partner is the entry after
  the stage one); retail's later tournament rounds still follow the record (the one-continuous-match rules are other work).

## Multiplayer: players and slots (research, 16 Nov, branch ttnet)
How a Communications Mode Group Battle maps machines to fighters, and a prototype for a waiting human taking over a fighter mid-battle.
All host-tested with three headless copies on one PC (LAN mode, ~/dissidia/mp_ttnet: `full3.sh TAG` walks A + B into Party A
(Lightning, Vaan) and C into Party B (Laguna), Tournament, Enter Battle; `exB.py` drives the pads; `rd.py` dumps memory). Code:
`runtime/tagteam_net.cpp` (new), hooks in tagteam.cpp, a side channel in `runtime/src/hle/psp_hle_adhoc.cpp`.

### What the game does (proven by logs unless marked)
- **Only the two machines whose players are on the stage are in the lock-step.** Per round each of them has an active lock-step object
  (EBOOT `FUN_0890D664`, layout in docs/multiplayer.md "Battle protocol" / the mpdelay work) with ONE peer: A logged `local player 0, 1
  peer`, C `local player 1, 1 peer`. Its local player index is its slot: player 0 = slot 0 (side 0), player 1 = slot 1, and `bs+84` on those
  machines is the same number.
- **Spectators (members not in the round) run the battle too, but receive only.** B (Party A's 2nd member, not fighting) never activates
  `FUN_0890D664`; it runs `FUN_0890DF58` with `local player 2, 2 peers` (A and C), receives one 440-byte datagram per batch (`0x1B8` =
  220 x 2 players: the fighters' input history) and plays it back; it sends nothing in the battle (0 `PdpSend` on B). The fighters' update
  relays the inputs to the spectators from a per-player relay record (`obj + 244 + 76 x local index`, counter `+64`: a batch every 30 frames,
  `FUN_0890C930` sends it); details of that record are partly decoded only. So a spectator runs behind the fighters: ~10 frames (330 ms)
  with the relay forced every frame (`PSPRECOMP_TTNET_FASTRELAY=1`, measured with frame/clock stamps), up to ~30+ frames with the retail
  batching (from the code; not measured). A spectator's own `bs+84` is 0 (its setup treats slot 0 as "local").
- **The input path has exactly two pads.** The pad manager `[0x089D6008]` = `0x08C15B90` holds two 96-byte pad slots (player p at
  `0x08C15B90 + 96 p`, SceCtrlData copy at +64; slot 0 is also the local pad poll object), and right after them the two controller objects
  (`0x08C15C50`, stride 0x50: `+0x40` points at pad slot k). Slot fighter k's `+0x5A0` is controller k, so **slot k is played by lock-step
  player k** on every machine. A third pad slot would overlap controller 0: the retail input path cannot carry a third player.
- Per lock-step player and frame the packet carries ONE 16-bit input word (36-byte datagram on PDP port 0x67: frame, 8 words of history, the
  oldest frame, checksum and its frame). Brain `+0x54` (the tag code's `pad_driven`) is 1 on both slot fighters once the battle runs (0 for
  both before the intro ends).
- Actor `+0x1078` byte 1 (1 or 2): in the 2-copy run it was 1 on the local fighter on both machines, in the 3-copy runs 1 on slot 0
  everywhere; not understood, do not key anything on it. `+0x5B0` bit 4 and the `+0x380` bit
  0x200000 / `+0x490` 0.9 mark the local player (as the mpdelay notes say).
- **Next round (retail):** not reached in these runs (no round 2 was played to the end). From the Tournament rules and the matchup block
  (0x09AFDFB0, current member index at ids-7) the next round pairs each party's current member; the machines of those members become the new
  lock-step pair and the others spectate. **Not decoded:** where the group battle stores which player (MAC / room slot) owns each party row;
  the Tournament setup screen shows each row with its owner's cursor, so it exists somewhere in the menu overlay's group data.

### Design: a waiting human takes over a fighter
1. **Who is next** is the party order list (Tournament rows, battle record order: `bs + 0x13C21 - 6`), one entry per character, each owned
   by a player (or a CPU row). On a KO the tag code already rebuilds the slot as the next entry (`rebuild_begin`, slot call-in). That decision
   must be made from lock-step state only (it is: KO, the tag clock, the party list) so every machine makes it at the same frame.
2. **Who drives it** is the entry's owner. The lock-step is NOT changed: the side's lock-step machine (the machine of the player who was on
   that slot when the round started) keeps sending that slot's input word, but the word comes from the owner's pad: the owner's machine sends
   its pad samples on a side channel every frame, the lock-step machine feeds the newest one to the game's own pad read inside
   `FUN_0890D664` (`psp_ctrl_set_script` around the call). Every machine then plays the same input from the lock-step, so this part is
   deterministic by construction, whoever the owner is (another player, the same player with his next character = proxy off, or a CPU row =
   proxy off + the CPU brain set on every machine at the same frame). The lock-step machine must stay in the match while anyone of its side
   plays (its player cannot leave after his last character falls).
3. **The new player's view:** his machine is a spectator (receive-only, behind). Its camera / HUD follow `bs+84` and the `+0x5B0` bit 4 of
   the local fighter; the prototype sets them on the rebuild (`PSPRECOMP_TTNET_FOLLOW=<slot>`); viewer-only words, never read by the lock-step
   state. Latency for him: his pad -> lock-step machine (side channel, ~1 frame on LAN) -> lock-step -> relay back to his machine (~10 frames
   with the per-frame relay): about 11-12 frames (~370 ms) at 30 fps on a LAN, more over the Internet. Playable only with the per-frame relay;
   a lower-latency version would make the spectator a lock-step member (not possible without decoding the session setup).
4. **Two humans on one side at once** (the extra driven by a person): the retail packet carries one word per lock-step machine and the pad
   manager has two pad slots, so not with the retail path alone. Proposed: (a) the second human's machine forwards its pad to its side's
   lock-step machine (same side channel); (b) the runtime appends a second input word per frame as a trailer to that machine's port-0x67
   datagrams and to the 0x1B8 spectator relay (the runtime emulates `PdpSend`/`PdpRecv`, the game would never see the trailer), kept per
   (sender, frame) and consumed when the game delivers that frame, so it arrives with the same frame on every machine; (c) the extra gets a
   private pad slot (96-byte block with the pad-slot vtable `0x089C96B0` at +0x34, its SceCtrlData at +64 filled each delivered frame) and its
   private controller object's `+0x40` pointed at it, plus a pad brain instead of the CPU brain. Not prototyped; (c) needs the pad slot's
   per-frame processing (edges, stick vector) checked, which the pad manager does for its two slots only.

### Prototype (`tagteam_net.cpp`, env-driven, uncommitted)
- `PSPRECOMP_TAGTEAM_NETPROBE=1` logs the lock-step objects of both entry points, every player's input word and both slot fighters'
  position / HP / script every 60 delivered frames (`[TTNET] ... pads:`), and the clock stamps used for the spectator lag.
- `PSPRECOMP_TTNET_PADFROM=<nick>[@rebuild]` / `PSPRECOMP_TTNET_PADTO=<nick>`: the pad proxy (adhocctl nicknames for now; the real version
  would use the row owner's MAC). `@rebuild`: switch when this machine's slot is rebuilt (tagteam.cpp calls `dissidia_ttnet_slot_rebuilt`).
- `PSPRECOMP_TTNET_FASTRELAY=1`, `PSPRECOMP_TTNET_FOLLOW=<slot>`, `PSPRECOMP_TTNET_LOWHP=<slot>:<frame>` (test aid).
- Runtime: `psp_adhoc_side_send/_recv/_group_macs/_local_mac` (PDP datagrams on ports 0xFF00+, carried like game PDP traffic, LAN and relay).
- tagteam.cpp: `KOFALL=slot0:<s>` / `slot1:<s>` (by slot on the tag clock: the same fall on every machine; `human` / `cpu` are per machine),
  and in a lock-step battle the extras plan (2v1 / 1v2) is made for side 0 as "the human's" on every machine (`PSPRECOMP_TAGTEAM_MP_LOCALPLAN=1`
  = old rule). Before, 1v2 put the second fighter on side 1 on A and B but on side 0 on C (`bs+84` differs), an instant split.
- Test workaround in the ad-hoc layer: a pending room entry waits 60 s instead of 6 s (the known bug; another agent fixes it properly).

## Rollback in the N-player lock-step (1 Dec, branch rollback; EXPERIMENTAL, see "state" below)

`tagteam_net.cpp` is a provider of the rollback engine (`rollback.cpp`, docs/multiplayer.md "Rollback netcode"; **tag battles use it only with the Rollback netcode setting "All modes" or `PSPRECOMP_TTROLLBACK=1`, else the lock-step**; `PSPRECOMP_ROLLBACK=0` turns it off everywhere).

- **Prediction.** A frame no longer waits for a driver's word: the missing word is that player's newest real word, repeated (`pred_word`), up to
  `PSPRECOMP_ROLLBACK_MAX` (8) frames beyond the newest frame whose every driver word is real (`g_rb_floor`). Each guess is remembered (`g_pred[frame][player]`); when the
  real word arrives (`receive`) and differs, the frame is handed to the engine (`dissidia_ttrb_take`), which restores the undo log and runs the root passes
  again; `dissidia_ttrb_resim_pre` puts the frame's words into every stream's pad slot (`write_pad`), reseeds the effect LCG, and sets the frame counter and the
  battle clock as they were. The driver schedule is battle state redone by the re-simulated frames; since 10 Dec its changes are also journalled and taken back with an earlier frame's host state (a KO that the rollback undid is not redone). The input delay is 0 once the engine tracks
  (the lock-step's own lead logic is used before that and for the 150-frame warm-up; PSPRECOMP_ROLLBACK_DELAY=n = n frames).
- **When it runs.** Not during the intro / the start partners' planning and loads (`dissidia_tagteam_rb_gate`: planned, no hold, battle phase 3); then 150 frames of
  lock-step while the engine learns which memory other threads write; then prediction. A decision (a side has nobody left) stands only once every word before it is
  real (a rollback restores `g_decided`), then the engine lets go and retail's end-of-battle exchange follows as before.
- **Desync check.** [NETSYNC] values are submitted for CONFIRMED frames only (the engine's state after the frame, labelled frame + 1 like before). A non-host
  player whose check differs asks the host (roster host) for a line-hash resync (same protocol as the 1-on-1 link: both go back to the frame, hashes, differing lines,
  host's version wins, re-simulate forward); messages travel on side channel 4. The host serves several asking players in one go; a request for another frame is
  answered with a NAK. The old [TTSYNC] lines are unchanged.
- **State outside the guest RAM (the open problem).** `dissidia_tagteam_frame` and the machinery behind it keep host-side state (extras, KO flow, call-in queues, the
  tag clock `g_tt_age`, pause / hold flags in framerate.cpp ...). Measured in a two-copy 2-human battle (FORCE test: roll back 4 frames every 37 frames with the same
  inputs and compare the state hash): a re-simulation reproduces the state exactly when no machinery event lies in the range (about 7 of 8 tests), and differs
  across an event (the end of the intro hold: the original frames stood still, the re-simulated ones moved). Two measures: (1) `dissidia_tagteam_rb_sig` is a hash of
  the event-driven host state (extras and their flags, swap / late / banter queues, KO maps, decided / hold flags, pause state); when it changes in a pass the engine
  sets a barrier and predicts no further until every word before it is real; (2) `dissidia_tagteam_rb_host_save/load` restore the per-frame scalars (`g_tt_age`) for
  every re-simulated pass. An event INSIDE guessed frames that is then rolled back across is not undone (the signature only stops further guessing): `from < barrier`.
- **Loads.** File reads of the game thread also set a barrier; their memory is marked foreign (never restored). The retail net update is called outside a root pass
  while the game loads (between two passes); delivering a frame there meant the frame was never simulated on that machine (copies off by one frame): such a call is
  now answered "go on" without delivering anything.
  **11 Dec:** a load is not undoable (files, heap blocks, effect-pool slots outside the undo log), so the tag provider no longer crosses a LOADING barrier
  (`load_barrier` in rollback.cpp: file IO in a gameplay pass, a non-gameplay pass, a frame delivered outside a root pass); it still crosses its own event barriers
  (`P_sig`). A resync from before the newest load is dropped and asked again (xdev 2v2: a resync applied after a tag-in load crashed the RP6).
  `PSPRECOMP_ROLLBACK_LOADCROSS=1` = old. Check `mp_rb_resync_over_load`.
- **Start barrier (11 Dec).** Frame 0 waits until every group member has heard this copy (`start_barrier_ok`, 30 s at most): a slow loader that is only a
  spectator at the start (the third FFA human, driving stream 2 from frame 165) otherwise missed the first window words. `PSPRECOMP_TTLOCK_STARTBAR_OLD=1` = old.
  Check `mp_rb_late_start`.
- **Team3 host crash at the first rollback (xdev 11 Dec, `libc: _exit: something wrong` for ever).** Two causes, each about 1 run in 2-3 with forced rollbacks:
  (1) the extras' own damage-module / handler / combat-module copies (`afd424_hook`, mode 8) are guest heap blocks made host-side in a gameplay frame, and their
  bookkeeping was function statics: a rollback across the frame gave the blocks back to the heap while the statics kept them, no copy was made again. They are
  file-scope now (`g_afd_*`) and in the rollback host state with `g_extra_mod` / `g_extra_hdl` (ttser mask 0x8000; `PSPRECOMP_TTRB_AFD_OLD=1` = old).
  (2) a4b863af learned the sound windows line by line; in window 0 (0x09990000.., the sound system's own heap) a sound object built by gameplay code kept its
  sound-written lines but had its vtable line undone, and the sound task called through the base vtable (`__cxa_pure_virtual`). Only window 2 (the BGM page the
  text system shares) is learned now; the others stay whole (`PSPRECOMP_ROLLBACK_SKEEP_LEARN_ALL=1` = a4b863af). Found with the first-20 `[GAME]` messages' args
  and caller (`(args ... ra ...)`, sceKernelPrintf) and the watchdog's host backtrace (soundtask::hook -> FUN_088A2B6C -> FUN_089930F4 = pure virtual).
  Also: a ROLLBACK may cross a loading barrier again (refusing it split the copies whenever a load fell inside guessed frames); only resyncs stop at one
  (`PSPRECOMP_ROLLBACK_LOAD_NOCROSS_RB=1` refuses rollbacks too). Check `mp_rb_team3_force` (ONLINE list).
- **Host-side trackers are rollback state too (11 Dec).** Any host variable that a frame's simulation writes and a later guest write depends on must be in `ttser::all`. The ground tracker (`g_lastg` / `g_gsamp` / `g_side_start` ...) was not: a sample from a guessed frame stayed after the rollback and moved the call-in spot on that copy only. The serializer now holds it (about 12 KB per record after a minute of battle, growing with the stage cells visited; the rollback stats line logs `host-side state: N B in the newest record`).
- **Resync sessions (11 Dec).** A member asks the host only when its check differs with the host (the roster's sender), not with another member. A member that drops a session (over a load) or gives up sends LEAVE (kind 6); the host ends a session when its last player has left or is done. A request for a frame a load followed is dropped before anything is fetched.
- **No guess into the finish (11 Dec, 28 Dec).** Online the finish begins on the pass after a fighter's HP reaches 0 (retail's could begin in the same pass) and ends the rollback engine (the net object goes off). From then until the KO is through, the lock step delivers a frame only when every earlier word is real and no re-simulation is pending (`dissidia_tagteam_rb_finish_near`).
- **Input words never fall out of the packets before a member has them (11 Dec).** There is no resend: each packet carries a window of this copy's words. It used to be
  the newest 8, while the lead runs up to delay + 3 words past the frame (9-11 at Network Delay 6-8). A member that was not listening yet (a slow loader, or a copy
  still held by the start barrier while the other sampled ahead) never got the oldest word, and both copies waited for ever (`mp_div_team2_lag` failed in about every
  second run after the start barrier came in; the RP6 as a late third human). Now every packet's tail carries a want (the first of the receiver's words the sender
  lacks, from its rollback floor or its frame on; 4 bytes after the 'Y' tail, older builds ignore it). The window for that receiver starts there, at most 16 words
  (`WINDOW_MAX`; an unheard member gets the full 16). Sampling stops at the lowest member want + 16; a member not heard yet counts as want 0 for the first 30 s, one
  silent for 5 s or that forfeited does not count. `PSPRECOMP_TTLOCK_WANT_OLD=1` = old. Check `mp_div_team2_mute` (ONLINE list: 100 ms link, the member sends nothing for
  its first 1.5 s, `PSPRECOMP_TEST_TTLOCK_MUTE_MS=1500`).
- **State (1 Dec, measured).** 2 humans, two copies, PSPRECOMP_NET_SIMLAG=100,20,1 (gated to the battle): hashes agree and no stalls for ~800 frames, then a
  rollback across a barrier (a load / event between the guessed frames and the late word) splits the copies by a frame or a few; resyncs follow every 40 frames or so
  (each a ~1 s stall) and keep the copies together after that. Without added lag: 1343 frames, 0 mismatches (ROLLBACK=0 too). 3+ humans, FFA, 3v3, PvE with call-ins
  are NOT tested. What is missing for a clean result: the tag machinery's host state in the snapshot (extras / KO flow), and a real answer for loads inside guessed frames.
  `PSPRECOMP_ROLLBACK_CROSS=0` leaves a late word that lies behind a barrier alone (a resync repairs it, nearly every barrier then costs one).

## Multiplayer: N-player lock-step (16 Nov, branch ttlock; stage 1)
Every member of a Communications Mode tag battle is now a real lock-step member, and a player's row can be a human-driven partner on the
stage beside another player's fighter, with the same input delay as a slot fighter. Host-tested with three headless copies on one PC (LAN
mode, rig `~/dissidia/mp_ttlock`); not played on devices. Code: `runtime/tagteam_net.cpp` (rewritten: the pad-proxy prototype, its probes and
the FUN_0890D664 / FUN_0890DF58 hooks are gone), hooks in tagteam.cpp, two small exports in netplay.cpp.

### Design as built
- **One protocol for every machine.** Retail runs the fighters' lock-step (`FUN_0890D664`) on the two machines on the stage and the spectator
  path (`FUN_0890DF58`, 30-frame batches) on the others; both are called through one dispatcher, `FUN_0890C5BC(net object)` (object +64: 0 / 1).
  In a tag battle of the group (`comms_battle()`, the same on every machine) tagteam_net.cpp replaces that dispatcher on every machine:
  - each member samples its own pad once per call with the game's own read and packing (`sceCtrlReadBufferPositive`, `FUN_0890CE58`) and sends
    its newest 8 input words (frame-numbered, side channel 2) straight to every other member. Nobody forwards anyone's input;
  - **streams** are the fighters' input paths: 0 / 1 = the slot fighters (the game's pad slots), 2 + n = tag extra n (a pad slot of ours).
    Each stream has a driver schedule (from frame F: a player's MAC, or nobody = the AI), decided from battle state only;
  - frame F is delivered when the words for F of the players who drive a stream at F are here: **players who drive nothing are not waited
    for** (they still send, so a later takeover needs no catch-up). Then every stream's word is unpacked (`FUN_0890D090`) into its pad slot and
    the object's frame (+72) advances, as retail. Input delay (`psp_netplay_input_delay`) and the run-ahead rule are retail's (sample while the
    own input is less than delay + 4 frames ahead; hold delivery until it is `delay` ahead); the desync check (netplay.cpp) gets every delivered
    frame (`dissidia_netplay_frame_delivered`).
  - First drivers of the slots come from the game's own session object: on a fighter's machine player +68 is local and the peer the other one,
    on a spectator's peer i is player i (player k plays slot k).
  - Retail Group Battle (no tag mode) and older builds: the dispatcher passes through (`PSPRECOMP_TTLOCK=0` also keeps the game's own). The tag
    bytes went to version 4, so a version-3 build in the group keeps the battle the plain 1v1 for everyone.
- **Pad slots and controllers for extras.** The pad manager (`[0x089D6008]`) updates its two pad slots with `FUN_08871E24(slot)` (+80 == 1:
  take the SceCtrlData at +64, the lock-step mode) and then its two controller objects (`mgr + 192`, stride 0x50) with `FUN_08872D88` ->
  `FUN_088725A0(ctrl)` (held / pressed / released into the controller's own +0..+0x30 from its pad slot at +0x40; the fighter reads the
  controller, actor +0x5A0). Found with a memory watch on controller 0. Every extra now gets one 0xE0 block: its private controller (+0) and
  a pad slot (+0x80, a copy of pad slot 1 in lock-step mode); the same block for CPU and human extras, so the heap stays the same on every
  machine. A human-driven extra's controller is a copy of a pad slot fighter's (+0x48 = 0) with +0x40 -> its pad slot, brain +0x54 = 1, and
  the extra's pad slot / controller are updated right after the game's (hooks on `FUN_08871E24` and `FUN_08872D88`), so its input is seen at
  the same point of the frame as a slot fighter's. Checked in single player with `PSPRECOMP_TTLOCK_PADTEST=1` (the partner mirrors the local
  pad): partner and human changed script at the same game times (4233, 7867, 13833, 17433 ms); without the controller update it never moved.
- **Who owns a row.** On the setup screen the left column is the PARTY's rows (every member of a party reads the same `0x09B6F2B4` words: two
  players in Party A both reported `31 30`, so the old "row 1 is the player's own" put both rows on one player). A row is now this player's own
  when it appears while his cursor is on it (`gb_read_regs(cursor_row)`, byte 15 of the tag bytes); CPU rows only among own rows after his
  first; players are sorted by (party, first own character, MAC). Log: `[TTCPU] battle setup: ... [me party 0 #3: 31 30o]` (`o` = own).
- **Human partner** (`comms_partner_char`): the side's next row that is a CPU or another player's; a player's row is spawned like a CPU row and
  made human-driven when it starts (`[TTLOCK] extra 0 (..., char 30, side 0) is human-driven ... stream 2`), driver = the row owner's MAC from
  that frame on.

### Found: the camera feeds the simulation
`PSPRECOMP_TTLOCK_FOLLOW=1` makes the partner's driver's camera follow the partner (writes the camera manager's side slot `mgr + 0x6D0 + 4 x
bs+84` = the extra's lock block, view-only by intent). With it B's copy split from A and C at frame ~450 (r3: the partner's position differs
from the first stick input on, then the slots: NETSYNC first `fighter0.pos.x` at frame 517) while A and C stayed equal; without it (r4) all
three are equal. So the movement code reads that camera state: the same camera-dependent movement as multiplayer.md "Open: a real desync"
(the ttcam work). Hence FOLLOW is off by default and **the partner's driver sees the battle through the slot fighter's camera** for now.

## Multiplayer: handovers (stage 2, 16 Nov, branch ttlock)
Who comes in when a fighter falls, who drives it, and what the new driver sees. One continuous match, no rounds; fallen fighters are gone for
good; a side that runs out fights on with fewer; the match ends when a side has nobody left. Host-tested with three headless copies
(`~/dissidia/mp_ttlock`, rig below); not played on devices. Code: tagteam.cpp (the "Multiplayer: handovers" block before `comms_partner_char`,
`slot_handover` / `apply_drive`, the KO flow, `pad_driven`, the view block in `dissidia_tagteam_frame`), tagteam_net.cpp unchanged, camera.cpp's
`dissidia_camera_set_view_slot`.

### Rules as built (decided from battle state only, identically on every machine)
- **Who is next** (`comms_next_entry`): the side's order list (`party_order`: the game's party record, each row matched to its owner / CPU
  flag) and a per-battle "fielded" mask (`g_order_used[side]`, bit per row: the row on the stage at the start, the partner picked by
  `comms_partner_char`, every row taken since). The next entry is the first row not fielded that is a CPU row or belongs to a player who is
  not driving a fighter standing on the stage (`alive`: not down, no KO fall, HP > 0). So a player's own next character waits while he is on
  the stage and comes in when his fighter falls; nobody = the side goes on with fewer (`reserve_left` = rows not fielded; both override the
  single-player reserve list in a lock-step tag battle, `comms_handover()` = Communications Mode + our lock-step).
- **Slot fighter falls, a team mate stands** (`ko_oneround`, the existing swap: the slot is rebuilt as the mate's character, the mate's body is
  parked): the slot's stream is driven by the mate's driver from the current lock-step frame (`slot_handover`: a player's MAC, or nobody = the
  AI), the parked extra's stream by nobody, its camera slot is freed. After the call-in delay the next entry comes in as a new extra
  (`queue_member` takes the entry and puts its owner in `Late.driver`; `start_extra` makes it human-driven as in stage 1, or a CPU extra).
- **Slot fighter falls, nobody stands** (slot call-in, 2 s): the next entry is rebuilt straight into the slot and its owner drives the slot
  (or the AI). While the fallen fighter lies there the retail KO chain's revive word (`+0x10D0`) is cleared and the stock kept
  (`PSPRECOMP_TAGTEAM_KEEPREVIVE=1`: old), as the swap path has always done.
- **An extra falls**: its stream goes to nobody and its camera slot is freed; the next entry comes in after the call-in delay as above.
- **Control of a rebuilt slot** (`apply_drive`, when it stands): a pad = brain `+0x54` = 1, the game's controller k `+0x48` = 0 / `+0x30` = 0;
  the AI = `CPU_MODE` (FUN_08B2F2E4) + the default brain parameters as `spawn_fighter`'s "no CPU record" case, controller `+0x48` = 1.
- **Human-driven extras**: `pad_driven` now covers them (L lock cycle, cursor fix, core steer, the controller target fix loop), and each gets its
  own camera: its lock block goes into camera-manager slot 4 + index on every machine (retail uses 0-3: slot fighters, assists; the manager
  steps all 8), with the camera players (`+0x180..+0x2C0`) copied from its side's slot block as the chase camera does (the extra's own were
  never set up: its camera looked at the origin). `PSPRECOMP_TTLOCK_NOCAMSLOT=1` / `_NOCAMPLAYERS=1` turn these off.
- **The view** (view-only, `dissidia_tagteam_frame`): a machine that drives another slot than its retail one sees that slot's camera
  (`dissidia_camera_set_view_slot(k)`), the driver of an extra sees camera slot 4 + index, a machine that drives nothing the game's own (its
  old slot; a spectator slot 0). The HUD is NOT switched yet: the retail panels and the local marks (`bs+84`, actor `+0x5B0` bit 4) stay as the
  battle started (`team_of` and the reserve bookkeeping key on `bs+84`; switching it mid-battle needs that moved to sides first).

### Test rig (`~/dissidia/mp_ttlock`)
`full3x.sh TAG` / `r3x.sh TAG SECS [env]`: like full3.sh, but on the setup screen A adds a 3rd row (the 5th character tile: Kain) and C a 2nd
(Yuna); `ROWS=cpu` makes both CPU rows (Square), default `human`. Party A: Lightning (A), Vaan (B), Kain (A); Party B: Laguna (C), Yuna (C).
Side 0 order `31/p1 30/p0 24/p1`, side 1 `27/p2 28/p2`; 2 v 2 by the host's default, so side 1 starts with one fighter (its 2nd row is
C's own). Pads driven by `ex3.py` (B stick + buttons, A and C buttons); KOs by `PSPRECOMP_TAGTEAM_KOLIST=slot0:20,slot1:45,slot0:70,slot1:90`,
`PSPRECOMP_TAGTEAM_CALLIN_DELAY=8`. Logs: `[TTLOCK] handover`, `... is now pad-driven / AI-driven`, `side N: order entry i ... comes in`,
`[TTLOCK] view: camera slot`, `[TAGTEAM] KO of slot ... (down/script/hp/dmg/stock/rev)`, `PSPRECOMP_TAGTEAM_FALLLOG=1` (every KO fall script
started on a slot fighter, with the guest call ring and host stack).

## Memory for characters loaded mid-battle (18 Nov, branch ttlock): effects and effect sounds
User (RP6, 17 Nov): enemy party Cecil, Tifa, Bartz, Vaan, Ultimecia vs Jecht + Kain; every character loaded mid-battle (partners, call-ins, Kain
too) was visible with its textures but its move effects were invisible and had no effect sound; only Cecil (a starting fighter) had effects.
Reproduced headless (`~/dissidia/tt/sp5g`, 8 MB pool extra): per newcomer one `[FXPOOL] effect pool alloc(1.09-1.17 MB) FAILED: pool 4050944 B,
free 254336 B` and one `[MODELS] heap 0x04110000 alloc(84-137 KB) FAILED (heap end 0, used 0)`.

### What each mid-battle character costs (measured, `[MEMSUM]` lines after every `load_character`, run `mem2`)
| Memory | Retail size | Per newcomer | Where it comes from |
|---|---|---|---|
| Model pool (`FUN_0888204C(0x780000)`, heap 0x08C15F80; Gojo's "General Heap", GRAPHICS::GRAPHICS) | 7.5 MB | **~2.0 MB** (7.9 -> 9.8 -> 11.9 -> 13.9 -> 15.6 MB over five loads) | `MODEL_POOL_TAGTEAM`, region 1 |
| Effect pool (`EFFECT_ALLOCATOR`, `FUN_088A5054`: `sceKernelAllocMemoryBlock` 0x3DD000 + handle heap `FUN_08867310` at 0x09B4D420; Gojo's "Effects heap", two sites) | 3.86 MB, 0.25 MB free after the two starting fighters | **1.06-1.17 MB** (the objx `effe` chunk: `p_<char>.fep` effect pack, put there by `FUN_0883EB10(holder, ...)` from the chunk puller `FUN_088459E0`, handle at holder+32) | retail block + contiguous extension, region 1 |
| Character texture heap (VRAM, heap object 0x04110000, 960 KB) | 960 KB | 84-137 KB that do not fit (the effect texture sheet) | `TEXHEAP_TAGTEAM` overflow heap (RAM), region 2 |
| Staging heap for the load (`FILE` heap 0x275800; Gojo's FIELD::MEMORY, "battle file loading area") | reused by retail | one, 2.6 MB, kept | `TAGTEAM_LOAD_HEAP`, region 2 |
| OBJDATA (D_ data, `FUN_088820D8(0x41000)`) | 260 KB | ~72 KB | `OBJDATA_TAGTEAM`, region 2 |
| Sound heap (`FUN_088A0C10`, 0x237000; Gojo's "Sound heap") | 2.2 MB | voice bank, released when the character has left (`voice_banks_release_departed`) | `SOUND_HEAP`, region 1 |
| A 16 KB manager heap (object 0x09971160, `FUN_0885C40C(block, 0x4000)` at boot) | 16 KB | ~0.8 KB (498 + 37 + 12 + 54 + 36 B records) | full at the fifth load; see below |

Gojo's US patch offsets map to our (EU, same code addresses as the US EBOOT: VCKing101/Dissidia012-pc) vaddrs as `vaddr = file offset + 0x086EB028`:
sound heap site 0x1B5BE8 -> `FUN_088A0C10` (our `soundheap_hook`), effects site (2) 0x1BA080 -> 0x088A50A8 inside `FUN_088A5054` (our `fx_heap_init_hook`),
FIELD::MEMORY 0x1A57A8 -> 0x088907D0 (the FILE heap request next to `FUN_088908E0`, our `MODEL_FILE_HEAP` / `TAGTEAM_LOAD_HEAP`), general heap
0xA80000 = 0x780000 + 3 MB (our model pool). Nothing is patched; the four sizes are raised by the hooks that already existed, now sized to fit.

### Cause
1. **The effect pool was never extended in a tag battle.** `fx_heap_init_hook` bump-allocates the 3 MB extension right behind the retail block and
   needs it contiguous; with the 8-9 MB pool extra region 1 was full by then (`[FXPOOL] effect pool NOT extended: extension at 0x0B810000, pool
   ends 0x0B634000`), the pool stayed at 3.86 MB with 254 KB free, and EVERY newcomer's 1.1 MB pack failed - no effects, and no effect sounds
   (the pack's `.feb` / `.fxseb` sound-effect tables are inside it). Earlier, with 6 MB extra, the extension fit but the model pool ran out at the
   fourth load instead.
2. **The 3 MB extension was wasted in region 2** (bump-allocated, then unused), so the 3 MB texture overflow heap, allocated lazily on the first
   VRAM-heap failure, found 2.6 MB left and silently got nothing: the `heap 0x04110000 ... FAILED (heap end 0, used 0)` lines (the heap object is
   in VRAM, outside the diagnostic's RAM window, hence the zeros). Each newcomer lost its 84-137 KB effect texture sheet.
3. The "region 2 breaks the game heap code" note was wrong: run `sp5c` (17 Nov) had the OBJDATA heap at 0x0B810000 and the staging heap at
   0x0B8D1000 and every load worked (file objects at 0x0B8392B0..). Both the `FUN_0885C40C` heaps and the GE (`PSP_ADDR_MASK` 0x07FFFFFF) are
   fine with 0x0B81xxxx addresses; what failed back then were the lazily-made blocks that no longer fit.
4. Even with a fitting extension the effect pool holds four newcomers' packs and nothing is ever freed (the file manager unloads only at the
   battle's end), so a five-member party's last member still failed (`mem1`).

### Fix (hooks_models.cpp, tagteam.cpp, runtime/src/hle/psp_hle_kernel_memory.cpp)
- `psp_kmem_bump_alloc_named_r2()` (region 2 first) and `psp_kmem_free_region()` in the HLE core. The staging heap, OBJDATA, the texture overflow
  heap (now 2.5 MB, reserved when the pool is made, not lazily) and the 16 KB manager heap's replacement go to region 2 (5.9 MB: 2624 + 772 +
  2560 + 48 KiB); region 1 holds the pool, the sound heap and the effect pool.
- The tag team pool extra is 8 MB by default (`PSPRECOMP_TAGTEAM_POOL_EXTRA`), lowered 1 MiB at a time until region 1 keeps the sound heap, the
  retail effect block, 3 MB of extension and a margin (`[MODELS] tag team model pool extra lowered ...`).
- The effect pool extension takes everything region 1 has left behind the retail block minus the pending sound heap and a 256 KB margin
  (`PSPRECOMP_EFFECT_POOL_EXTRA` forces a size): `[FXPOOL] effect pool 0x0AFC7000: 8359936 B (retail 4050944 B + 4308992 B)`.
- **Departed characters' effect packs are released** (`fx_packs_release_departed`, with the voice banks when a newcomer comes in): `FUN_0883EC44(holder)`
  (unbind the pack instance from the effect manager, unlock the handle) + `FUN_0883EBB0(holder)` (free, clear the holder) - the same two calls
  the file object's release `FUN_08846628` makes at the battle's end, so nothing is freed twice. The holder is caught per character by a hook on
  `FUN_0883EB10` during `load_character`. A character that is still on the stage as a fighter or an assist is never released. `PSPRECOMP_TAGTEAM_NOFXRELEASE=1` keeps retail behaviour.
- The 16 KB manager heap at 0x09971160 is made over a 48 KB host block (`SMALLMGR_TAGTEAM`, matched by the heap object's boot address).
- `[MEMSUM]` after every mid-battle load (`PSPRECOMP_TAGTEAM_LOG=1`): model pool used, effect pool free / largest, texture overflow used.

### Limits and open items
- The model pool is the next ceiling: ~2 MB per newcomer, 15.6 of 15.9 MB used after five loads, so the SIXTH mid-battle load would fail
  (invisible model). Unloading a departed character's files (`FUN_08844520(mgr, id)` frees its model, textures, OBJDATA, pack and voice through
  `FUN_08846628`) would need its parked actor destroyed first (`FIGHTER_DTOR(actor, 0)` as the slot rebuild does) and every tag-code reference
  to it (extras list, HUD panel, lock lists, leak watch) retired: not done, judged too wide for this round. A 10-member party therefore gets at
  most five characters loaded after the loading screen (the two starting ones + five = seven on one side's roster).
- Holes in the effect pool only merge with free neighbours: the departed packs are released BEFORE the newcomer's load so its pack can take a
  merged hole; a live pack between two holes can still leave no hole big enough (mem3's fifth load) - then that character has no effects, as before.
- The pack release frees memory an effect of the departed character could still be reading if it outlives the character's fall by the next
  newcomer's load (> 4 s): not seen in three runs, possible in principle (garbage in a stale effect until it ends).
- The host heap is 35 MB in total (region 1 29.2 MB + region 2 5.9 MB, `game.toml`); the split above leaves ~0.25 MB in region 1 and ~0.07 MB in
  region 2 for the small blocks the roster / tag code allocate later. If a mod raises the model budget the pool-extra cap lowers the tag pool.
- No sound can be checked headless: the effect sounds are inferred to return with the packs (they are tables inside the pack).

## Tally, job powers and the pause (18 Nov, worktree ttcam)
Single player Battle Mode > Tag Team Battle is a Tournament group battle that the tag code ends in ONE booking (`group_decided`). Retail books
it round by round; three things only came out right for the round the booking sees.
- **Tally credited every win to the first member.** The booking `FUN_0891C7E8(base, winner record, winner actor, loser actor, ...)`
  (base = `*(0x089D8508)`) adds one win to the winner's row `R_w[1]` (13-byte record R = base + 10756 + 13 * record: +0 team wins,
  +1 member on the stage, +2 last booked, +3.. a result per member) and copies that row's level / status from the winner ACTOR; the tag code
  never moved `R_w[1]` off member 0 and put all `cnt - 1` other wins on that row too. Now a **KO ledger** (`ledger_step`, every battle frame
  before the KO handling; `ledger_hp_hit` from the HP damage step) books each fall as (team, character) with its scorer: the last HP
  attacker within 10 s, else the slot fighter facing the fallen side (KOLIST debug KOs). `tally_from_ledger` (from `group_decided`, before
  the booking) gives every row its own wins, its level / status words (+1, +8, +12, +18 as last seen), flag 4 cleared for members who
  fought and flag 2 for members who fell (winners too), sets `R_w[1]` to the winner's slot fighter (the actor the booking reads) with one win
  less, and every member's result byte. Falls the ledger could not credit go to the member on the stage, so the verdict
  (`FUN_0891A44C`: wins >= opposing members) still holds. `tally_post_step` (frame end) writes the rows again once the booking has added
  its win. `PSPRECOMP_TAGTEAM_OLDTALLY=1` = the old tally, `NOLEDGER=1` no ledger.
  Headless (party walk, `KOLIST_NAT=1 KOLIST=enemy2:20,human:28,human:40,cpu:52,cpu:64`, `~/dissidia/tt/ttcam_tal4/watch_07.png`):
  "3 - 2", Round 5, VICTORY; Jecht 1 win (Vaan), Squall 0, Cloud of Darkness 2 (Lightning, Laguna), Lightning 2 (Jecht, Squall), levels
  on every member who fought. `ttcam_tal3`: Jecht 1, Squall 2, Lightning 1, "3 - 1" (before: Lightning / Jecht with all wins, "0 - 5").
- **Job powers** (Quick Battle Party > Job Settings, a job per party position; "Party received powers of a ..."): per record a 19-byte
  block P = base + 10832 + 19 * record (+2i job of member i, +2i+1 power received, +10 member on the stage, +11.. gathered powers, +15..
  advanced ones). The booking calls `FUN_0891ED04(P, out, won, base[1])` once for the winner (won = 1: member P[10] hands the party his
  job's power; `FUN_0891EBA0` / `FUN_0891EC10` check the combination table `*(0x089D7718)` / `*(0x089D771C)` for advanced jobs) and once
  for the loser (P[10] moves on). In a tag battle that ran for the final round only, with P[10] = 0 (the first member got the power
  whoever won). Now every fall in the ledger before the last is replayed through `FUN_0891ED04` with P[10] set to the member who won /
  lost it (in KO order), and the booking's own round gets P[10] = its real scorer / victim. `PSPRECOMP_TAGTEAM_NOPOWERS=1` off. Logged as
  `job powers record N before the replay / before the booking / after the booking`. ttcam_tal4: record 0 `01 01 01 00 07 01 ...` =
  Jecht (Warrior) and Cloud of Darkness (job 07) received, Squall (no win) not; record 1 Lightning (job 08) received. The gathered /
  advanced bytes (+11..) stayed FF in every run here, retail's own forfeit round included (no qualifying combination in this job set-up);
  an advanced job is NOT shown on screen (the group battle ends with the tally, there is no next VS page). Only falls with both members
  known are replayed (a KO with no scorer gives no power).
- **Pause owned by the CPU (not reproduced).** The START check (`FUN_08B1E298`) walks the global actor list (`FUN_08841FA4`) and asks
  each actor's controller (+0x5A0) whether START was pressed; the first that says yes owns the pause (control +12) and `FUN_08B1DE34`
  opens the list (`FUN_08B1EBE8`) on THAT actor's controller, so if a CPU fighter (slot or tag extra) ever owned it, its AI would drive
  the menu. Headless (pause / resume cycles over 30-40 s, with a human slot rebuild, a CPU swap, a CPU slot rebuild, a member call-in
  loaded during the cycles: `ttcam_pause1..6`) the pause stayed open every time (game time frozen, 12 of 12 shots paused) and the owner was
  always the human's slot fighter (list order slotH, slotC, extras; CPU controllers +0x48 = 1 on pad slot 1). Guard: `pause_open_hook`
  (0x08B1DE34) gives the pause to the local human's slot fighter (bs+84) whenever a tag fighter owns it in a single-player battle
  (`[TAGTEAM] pause: owner ... ->` in the log; `NOPAUSEFIX=1` off); with `PSPRECOMP_TAGTEAM_LOG=1` every pause logs its owner, the actor
  list and the controllers. Whether this is the device's cause is unknown: needs a device log with the owner line.
- Regression `tagteam_test.py --baseline`: PASS (`~/dissidia/tt/ttcam_reg2`). Debug: `PSPRECOMP_TAGTEAM_GROUPDIFF=1` logs the changed
  bytes of the group battle block (base .. +0x3000) every 30 frames.

## Enemy members get their matchup's CPU settings (19 Nov, tree ttfb; host-only, nothing seen on a device)
User rule: every enemy member that comes into the tag match (partner at the start, every call-in, every slot rebuild) must get the CPU strength, level and
type of ITS matchup, the way a retail group battle round does; the player's own members keep their save records.
- **Where the settings live.** Quick Battle > Party > Tournament screen: a row per round (1st..5th); A on a row opens STAGE / STRENGTH (CPU, 1-9) / LEVEL
  (CPU, Auto, 1-100) / TYPE (CPU, Random + 8 types, 1/9) / RULES / JUDGEMENT. They are stored in the group struct `base = *(0x089D8508)` as per-fighter nodes
  `base + 104 + 744 * i` (i 0-4 = the player's party in order, 5.. = the CPU party in order) holding commands of 0x20 bytes (halfword type at +0,
  arguments at +0x10). Type 0 = a player's character (`FUN_088F9BB0`), type 5 = a CPU character. A type 5 command's arguments: B0 = character, B1, B2, B3,
  B4 = STRENGTH tier (screen value - 1), B5 = LEVEL (0 = Auto, else the level), B6 = TYPE (-1 = Random, else the type index: screen entry 3 gave 1), H+16/18/20 = item overrides
  (-1 = none), word +24 bit 0 = level is relative. Verified by driving the screen (`~/dissidia/tt/bin/setup_drive.py`, `sd5`/`sd6`): matchup 2 set to
  Strength 2 / Level 10 / Type 3 gave B4 = 1, B5 = 10, B6 = 1; matchup 3 Strength 9 / Level 100 gave B4 = 8, B5 = 100. (Stage, rules and judgement
  are the other words of the same nodes; not read by the tag code.)
- **What retail does per round.** `FUN_0891CFC4(base, ...)` (round set-up interpreter, jump table `0x089CE668`) runs the node's commands; for type 5 on the CPU side it calls
  `FUN_088FA2AC(side, B0, B4, level, B6, L0, B2, B3, [sp] = args + 8, [sp+4] = B1)` with `L0 = FUN_088CBAD0(the human's record of that round)` (his level) and
  `level = flag ? max(1, L0 + B5) : B5`. That wipes `REC_BASE + 0x1060 * side` (`FUN_088F8D34`) and builds the whole record: character, level (Auto = L0 plus the
  tier's offset, clamped 1-100), a random loadout / abilities from the tier's table (`FUN_088B3B98`, time-seeded), and the brain parameters +3892 type,
  +3894 / +3896 (what `BRAIN_MODE` / `BRAIN_LEVEL` take) from the tier and the TYPE. Retail runs it once per round, for the round's fighter; the tag code
  only ever saw round 1's, so later enemy members fought with the PLAYER's save record (his level of that character) and round 1's brain parameters.
- **Fix** (`make_matchup_record` in tagteam.cpp, from `record_for`): for a CPU-side member other than the one the record already holds, it finds his type-5 command
  by character, takes L0 from the save record of the player's member of the same matchup (node - 5; else the human's current record), calls retail's
  `FUN_088FA2AC` with the same arguments the interpreter builds, copies the made record into the scratch record the member is initialised with and restores the first
  enemy's retail record in `REC_BASE + 0x1060 * side` (it is the one retail made for matchup 1 and stays). The made record is cached per character for the battle
  (retail rolls it once per round: a member who is rebuilt into the slot keeps his equipment / brain). `spawn_fighter` (and the slot rebuild, on the kept brain)
  take the brain parameters from the member's own record. Single player only (not Communications Mode); a member with no type 5 command keeps the old save record.
  `PSPRECOMP_TAGTEAM_NOMATCHUP=1` = old behaviour, `NOMATCHCACHE=1` no cache, `CPUREC=1` logs every `FUN_088FA2AC` call (args and the record it made) and
  `[MATCHUP]` lines show the node, L0, tier, level and brain parameters.
- **Evidence (headless, `sd6`/`wc1`).** Default matchups (strength 5, Auto, Random): Lightning (retail) tier 4, record level 100; Vaan record level 100 brain
  params 1 7; Laguna 7 7 - each its own, random type rolls like retail. With matchup 2 = Strength 2 / Level 10 / Type 3 and matchup 3 = Strength 9 / Level 100
  (sd6): Vaan `tier 1 level arg 10 -> record level 10, brain params 1 9`, Laguna `tier 8 level arg 100 -> level 100, params 5 0`, Laguna again as a slot rebuild
  reuses the cached record (`level 100, params 5 0`, brain set on the kept brain). Before: Vaan = the player's Vaan (level 57 in that save), brain params of Lightning.
- **Open.** Not seen on a device / on screen (levels 10 vs 100 not compared visually); a retail round's extra commands (item overrides H+16..20, B7, assists) are
  not replayed (the default screen leaves them -1); stage / rules / judgement of matchups 2.. are not used (the tag match is one battle; hiding those rows on
  the screen for the tag mode was not done); the Random TYPE gives a new roll per run, as retail.
- (18 Nov 17:48, RP6 log ~/dissidia/rp6logs/1118_1748.log) BRV: real BRV and HP damage always match ([HPBRV]); the PLAYER's panel number drifts upward (e.g. real 1333 shown 7180): an HP attack on the enemy partner (391 s, 3330 spent) never lowered the shown number. Vaan's call-in: SAFESPOT used "last grounded" spots ~30-50 m from the anchor ((-35.8,0,-26.2), (-1.3,0,37.8)); Vaan stuck mid-air, went outside the map, jumped endlessly and attacked from outside.


### Camera on a tag-in (slot rebuild)

While a rebuild waits for the new fighter (8+ lock-step frames) the camera aims at where the constructor left him, and it moves by however far he jumps later. So `rebuild_begin`
places him right after `FIGHTER_CTOR` where he stood before (`pre_pos`; a parked body: the start spot), and every waiting frame writes the carried camera words (`RebuildJob::cam`,
+0x00..+0xCF) back on his current lock block (never the old one: the constructor freed it). Without it the camera ended below the floor.
Opt-out `PSPRECOMP_TAGTEAM_REBUILD_HOLDPOS_OLD=1`, log `[REBCAM]`, check `tagteam_test.py --only mp_tagin_camera`.

The camera manager shows the lock block whose +0x125 is set, and the constructor's new block has 0: `rebuild_begin` marks it at once. Marked only at the finish, a player
tagging in his own fighter had no camera for the whole wait (eye (0,0,0): a picture from inside the floor). An extra shares its side's camera slot with the slot fighter: the
constructor registers the newcomer's block there, and that slot word goes back at once, not with the other registrations at the finish (a partner's tag-in left the player
with eye (0,0,0) and NaN, `[CAMNAN]`). Opt-out for both `PSPRECOMP_TAGTEAM_REBUILD_VIEW_OLD=1`.

A tag-in's spot is where the outgoing fighter was, which can be high in the air. A member who makes an entrance is placed on the floor under it at the finish (the game's floor
query; over a pit, the "no floor" level of -50 or lower, the nearest spot a fighter stood on), so the close-up does not frame him hovering and then plunge with him. Opt-out `PSPRECOMP_TAGTEAM_ENTRFLOOR_OLD=1`,
test aid `PSPRECOMP_TAGTEAM_TEST_TAGAIR=<m>` (the one going out counts as that much higher), check `sp_tagin_camera`.
Until 29 Dec a floor more than 2 m under every spot stood on so far counted as a pit, so a tag-in over a lower part of the stage nobody had been on put the newcomer up to
59 m away (same on every copy). `PSPRECOMP_TAGTEAM_ENTRPIT_OLD=1`: that rule; test aid `PSPRECOMP_TAGTEAM_TEST_TAGAT=<x>,<y>,<z>`, check `sp_tagin_lowfloor`.

## Unloading characters that have left the battle; voice banks, portraits (18 Nov, worktree ttlock, later)
Goal (user): all ten party members (5 per side) and their assists loaded in one tag match with models, moves, effects, voices and effect sounds.
Device reports: Ultimecia as the 6th load had no moves / no voice; Bartz came in with badly broken audio; HUD portraits white squares; forfeit ->
"return to battle setup" -> white screen.

### What was built (tagteam.cpp)
- **Full unload of a departed character** (`unload_departed` / `unload_character`). `load_character` records the file objects its load made (diff of
  the file manager's list, head mgr+8, link +232, id = row+0; e.g. Bartz: ids 43 228 1155..1160 - model, D_ data, weapon objects) in `g_own_load`.
  `unload_departed` runs every tick and at the start of every load: a character of `g_own_load` with no actor referring to it (slots, every extra -
  standing, fallen or parked - their assists +0x1108, the fighter list, pending rebuilds, queued members) is released with the battle end's own call,
  `FUN_08844520(file manager, id)` (refcount +226 below 1 -> `FUN_08846628`: model, textures, D_ companion via +228 bit 0x20, effect pack +52, voice
  banks +96 / +212 unlinked and freed, object dropped from the list, so the battle end does not release it twice). Conditions: no fighter of it
  standing for 3 s (`kUnloadDelaySec`, KO line / fall effects over) and no reference at all for 1 s (the destroyed fighter's world objects - weapon,
  shadow - are flushed a frame or more after its destructor and are drawn until then; unloading in the same tick crashed the GE, run u10g).
  Characters of the battle's own loading screen are never unloaded (the slot objects keep their camera data, see the rebuild's SLOTOBJ restore).
  `[UNLOAD]` lines + `[MEMSUM] after the unload`. `PSPRECOMP_TAGTEAM_NOUNLOAD=1`: off.
- **The next member takes a fallen extra's body** (`reuse_parked`, single player; `PSPRECOMP_TAGTEAM_NOREUSE=1`: off). Instead of a new extra beside the
  parked one, the parked actor is rebuilt in place (`rebuild_begin`: destructor with brain / lock block kept, constructor, registrations taken back,
  entrance once it stands), placed at the call-in spot toward the foe, with his own HP / BRV. The fallen character is destroyed that way, so nothing
  refers to it and its files go. No new actor, every pointer to the actor stays valid. Log `CALLIN: X takes the body of the fallen char N`.
- `rebuild_begin` now loads the new character AFTER the old one is destroyed (memset of the actor), so a departed character can be unloaded before the
  newcomer's load (`PSPRECOMP_TAGTEAM_REBUILD_LOADFIRST=1`: old order).
- **Bug fixed with it**: rebuilding an extra freed its private controller copy (start_extra's 0xE0 block, kept at +0x5A0 by the rebuild) as an "old
  character leftover"; the heap handed it out again while the actor still wrote to it: world list corrupted, the next fighter constructor looped
  (run u10f, `[HANGDUMP]` backtrace rebuild_begin -> FUN_08B39E5C -> FUN_0883072C). The controller block is skipped and freed with the actor.
- **Voice bank release fixed** (the "Bartz with broken audio" candidate). `voice_banks_release_departed` called `FUN_08842450(record+96)`, which frees
  only entry 2 of the bank's three 12-byte entries and does NOT unregister it from the sound system; the next member's bank took that memory while the
  sound system still had the old bank's handle. Now as the file release does it: `FUN_08842650` (each entry: `FUN_088A0DFC(system, handle)`, handle -1)
  then `FUN_0884246C` (free all three). `PSPRECOMP_TAGTEAM_OLDBANKFREE=1`: old call. Not verifiable by ear headless.
- The departed bank / effect-pack release (`departed_long_enough`) now waits until the character has been gone 3 s and every fallen body of it is parked
  off the stage (it ran at once before: a load 3 s after Kefka's fall freed his bank and pack under his lying body). `PSPRECOMP_TAGTEAM_FASTRELEASE=1`: old rule.
- **White portraits fixed** (`portrait_reset`): the portrait cache (`g_port_obj`) and the side's own picture (`g_port_orig_pic`) survived into the next
  battle when its HUD object had the same address; at the second battle after a forfeit `portrait_show` wrote battle 1's picture into battle 2's
  sprite: both big portraits white (reproduced host, run `fz1`, menu walk -> forfeit -> next battle). Cleared at the teardown and at every setup.
- Debug: `PSPRECOMP_TAGTEAM_HANGDUMP=1` arms the hang watch at every rebuild; portrait log lines dump the picture object.
- `FUN_08844520` is hooked (`fileunload_hook`): a call for an id with no object (the function would go on with object 0 and run the release on
  address 0) is skipped and logged. Never seen in the runs (no such call), kept as a guard. `PSPRECOMP_TAGTEAM_NOUNLOADGUARD=1`: off.
- Tried and reverted: model pool extra 7 MB (to give the effect pool +1 MB): the stage drew as garbage late in the battle (u10s); back to 8 MB.

### Open (not solved)
- **Hang / heap corruption around the 7th-8th load (t=29-31 s in the sequence above), about every second run, timing dependent**: the battle heap
  (0x08C15F80) has a block header overwritten with data (u10t: block 08CCD640 prev 05E905F3 next 05EC04F4), or the model heap header 0x09B90000 reads
  zero (u10q); the next allocation loops (`[HANGDUMP] last heap allocation`, chain check in the hang dump, `PSPRECOMP_TAGTEAM_HANGDUMP=1`). It ALSO hung
  with `PSPRECOMP_TAGTEAM_NOREUSE=1 PSPRECOMP_TAGTEAM_NOUNLOAD=1` (u10o) and the build before this work stopped at its 6th load (u10base), so it is not
  (only) the unload; the writer is not found (a MEM_WATCH run on 0x09B90004 did not hang). Next: watch the corrupted header word of the battle heap.
- GE crash at a call-in's entrance in u10g/u10m (display list calls 0x05F42200, `[GE] Hit command limit`), same list path both times; not in u10r/u10s.
- Effect pool holes: with 8 MB of pool extra a late newcomer's pack can fail (u10r: Kefka, Firion) while two departed characters wait out
  their 3 s / 1 s delays.
- Forfeit -> "return to battle setup" -> white screen: NOT reproduced on the host (menu walk, battle with two mid-battle loads, forfeit, battle 2,
  forfeit, battle 3 started normally, run `fz1`). The white portraits it showed are fixed above.
- Audio: nothing heard (headless); the bank release fix is reasoned from the code.

### The hangs found (18 Nov, later): a freed lock block kept in use, a stale brain
- **Cause of the heap corruption (also before this work, also with NOREUSE/NOUNLOAD)**: the fighter constructor makes its lock block with
  `FUN_08B3BC34(camera manager, slot, ...)`, which first DESTROYS and frees the lock block already in the camera manager's slot table
  (`mgr + 0x6D0 + 4 * slot`: `FUN_08B3BCF4` -> `FUN_08B3AD98(old, 3)`, camera model released, `FUN_08B3B934` frees). For an extra (spawn_fighter) and
  for every rebuild that slot holds the slot fighter's own lock block, which the tag code then put back into the slot and the actor (the "lock block
  words put back" of the undo were the destructor's writes). Freed but in use: once the heap handed the memory out again, the camera and the next
  constructor wrote into a live block - block headers overwritten (u10t), the model release in the next constructor spinning (u10h, v1b), a heap
  allocation looping. `camslot_hide` takes the lock block out of the slot table for the constructor and puts it back (`[TAGTEAM] lock block X
  hidden from the constructor`); `PSPRECOMP_TAGTEAM_NOCAMHIDE=1` = old behaviour. After it: 3 of 3 runs clean (v2a-c) where about every second hung.
- **AI loop in a reused body** (v3c, 25 s after Firion came in): the body's kept brain had served Vaan, Yuffie and Kefka and still pointed into their
  (now unloaded) data. A reused extra now gets the constructor's fresh brain (the old one goes with the destructor) set up like spawn_fighter's
  (CPU_MODE, the CPU record's parameters). `PSPRECOMP_TAGTEAM_REUSE_OLDBRAIN=1` = keep it. (Slot fighters keep their brain: the human's is the pad.)
- **Effect pool**: when a newcomer is loaded, a character destroyed in that same rebuild (its files wait 1 s for the world flush) has its effect pack
  released at once if it fell 3 s ago or more (`PSPRECOMP_TAGTEAM_NOEARLYPACK=1`: off). Firion's 1.06 MB pack no longer fails (v3, v4: 0 FAILED).

## Battle lobby, free-for-all of players, fixes from the 10-player tests (22 Nov, branch tagteam-lobby; online with 2 and 3 players)
User + Schindler: one place for the mode and the battle's rules, showing every player's character; FFA = independent players.
- **Battle lobby** (tagteam_menu.cpp, setup screen): Select on one of the player's own rows opens BATTLE LOBBY: MODE (1 vs 1 Duel, Team 2 vs 2,
  Team 3 vs 3, Tag Duel, Free-for-all), STAGE, RULES, JUDGMENT, EX BURST (freeze / keep fighting; REMOVED from the lobby 26 Nov, see Batch seventy-three), ASSIST, CPU FILL (+ strength; not wired yet).
  The host edits (Left / Right), the others see the host's settings. The lobby travels in beacon bytes 40-47 (version 9, 48 bytes):
  'L', mode | size << 4, cpu_fill | strength << 4, stage, rules, judgement, exb | assist << 1. `lobby_apply` (host) sets the switches the
  battle reads (fighters per side, g_three, g_ffa, assists, EX Burst rule) and `mp_sync_mode`.
- The Tournament column is covered by a lobby panel (settings + players); the retail name bars / banner / Party A-B labels by bands in the
  screen's pale blue (retail still draws them underneath). The cursor is kept out of the round rows (`g_col_fix` in the pad filter: Left /
  Right taken in the party column, a round row pushes it back with Right). `PSPRECOMP_TAGTEAM_TOURNAMENT=1` shows the old column.
- Round 1's record (0x08C64F58, the round dialog's): word 0 = 0x04 << 24 | stage, word 1 = 0x6523 << 16 | rules << 8 | judgement (rd / wr
  words). `lobby_write_round` writes the lobby's stage / rules / judgement there on every machine while the setup screen runs.
- Enter Battle waits for 2 players in the room (free-for-all never waits).
- **Free-for-all = one fighter per player** (Schindler: "4 independent players"): the host sets the size from the room at the battle setup
  (3 players: 3, else up to 4); the two slot fighters are the parties' stage members, every other fighter is the next player of the agreed
  order who is not on the stage, with his own character (first own player row), driven by him (`ffa_player_char`). Parties do not matter.
  No player left = no fighter (2 players: a duel; copies only with PSPRECOMP_TAGTEAM_CLONES). Verified with 3 linked copies: the third
  fighter was the third player's VAAN on his stream, 0 mismatches on all three.
- **FFA (3) desync** (Schindler, 10 humans): the host sent only "FFA on" (rule flags bit 2), everybody else assumed 4, and members queued
  their extras before the host's rules came. Now bit 4 (0x10) = FFA of three, `eff_mask()` uses `ffa_now()` (the host's), and the
  planning step drops a member's queued extra that the FFA does not have.
- **Sync check**: netplay.cpp hashes one more value, `tag_fighters` = fighter count << 24 | a hash of their characters, so a different number
  of fighters is a mismatch (before, only the two slot fighters were compared).
- **3 v 3 GE fault** (Schindler run c1b, 10 copies on one host): DrawSync gives up after 500 ms, so on a loaded machine a list was still
  running when the slot rebuild's destructor freed the old character's model packets and the constructor reused them: Unknown cmd, then an
  endless list (2 frames/s). The rebuild now waits (`render_queue_wait_caught_up`, up to 3 s) until every queued list is finished or stalled
  at its stall address. Not exercised here (needs a reserve call-in).
- **FFA (4) slow result** (same rig): not the mod; both machines leave the battle normally (member 6 s, host 41 s after the decision), the
  rest is the game's own end exchange on a host running 10 copies at ~15 fps.
- **CPU fill** (lobby row CPU FILL + strength): an empty place is played by a CPU. The host sends it with the roster (byte 2 = version 1 |
  strength << 4; 0 = off), `cpu_fill_now()` reads it. Team modes: a side with no other player or CPU row for a partner gets a CPU
  (`comms_partner_char` -> `fill_pick`); free-for-all: the fighters after the players are CPUs, so a free-for-all with fill always has 4.
  `fill_pick` chooses a character that is not on the stage yet, the same on every machine (seeded by the host's roster). The CPU gets the
  record retail's CPU builder makes for the host's strength (level Auto, type Random) and the matching AI brain (`make_comms_cpu_record`,
  the brain setup; `fill_has`). Verified with 2 linked copies: Team 2 vs 2 (Kuja, Warrior of Light added) and free-for-all (Firion,
  Gilgamesh added: 4 fighters), the same CPUs on both machines, 0 mismatches.
- **1 vs 1 Duel vs Tag Duel**: with one fighter per side the tag logic has no extras and retail plays a party as a SERIES of battles (after a
  KO the next member fights a new battle; seen in the 2-copy test: KO, results, then battle 2 with the second member). Tag Duel keeps that.
  1 vs 1 Duel: the host's rule flag bit 5 (0x20, `duel_now()`), and the first KO of a slot fighter decides the whole group battle
  (`group_decided`, in `ko_oneround` before its no-extras return), so nobody else comes in. Cutting the party count during the battle instead
  desynced (hashed memory changed mid-series). Verified with 2 copies (the host with 2 members): one battle, results, back to the setup screen,
  0 mismatches. The low-HP test aid now also runs in battles without extras.
- **Tag Duel = 2XKO-style tag, one battle** (rule flag bit 6, 0x40, `tagduel_now()`): one fighter per side, the tag KO flow runs without
  extras (`tag_live()` opens the round guard and `ko_oneround`). SELECT on a side's pad slot (the lock-step's word, SceCtrlData buttons at
  pad slot + 68: the same frame on every machine) rebuilds the slot fighter as the side's next bench member (`tagduel_swap_tick`, 3 s
  between swaps, not while down / in an entrance, a rebuild, an EX Burst or a KO). The one going out keeps his HP / BRV on the bench
  (`g_bench`) and his order entry is free again; a later swap, or a KO call-in (`comms_next_char` -> slot call-in), brings him back with that
  HP. A KO brings the next living member in (same battle); a side with nobody left loses (`group_decided`).
- **Tag Duel: the tag is an assist call** (user 22 Nov: "it should still function as a normal assist", "the assist character shouldn't be attacking",
  "the position of the fighter who switches should be there, not on the character before's position"). `tdx_*` in tagteam.cpp, before `actl_hook`:
  - Every party member of a Tag Duel side gets an assist actor made from HIS OWN assist file (`xas_build`, the old `xas_spawn` core taking any master /
    side / character; forced = the member's character, the default costume record `info_for_char`, the same one the rebuild uses: the slot fighter's own
    model row differed between the two machines, costume 1 on one, 2 on the other). Made 4 s into the battle, one per frame, ready 1 s later (master = the slot fighter).
  - The slot fighter's assist word (+0x1108) points to the NEXT BENCH MEMBER's assist actor, so the normal assist buttons start the retail call: slow motion,
    the ASSIST banner and the summon (script 240 ...). When the summoned assist starts its attack (first script 10000+) the attack is cut (hidden idle script 1,
    "available" bit back), the slot fighter is placed on the assist's summon spot (cached from the summon frames: the attack's first frame already warps it onto
    its target) and rebuilt as that member there (`tagduel_swap(sd, how, spot)`: bench HP / BRV, the one going out to the bench). The player then picks the follow-up.
  - The word then moves to the new bench member's assist (the old main's). A call whose assist is hit before it appears does not tag. Nobody on the bench (or the
    assist not ready yet): the call request is dropped (`tdx_gate`, after the test aids so a forced call is gated too). A side with one fighter keeps its retail assist.
  - The rebuild no longer puts the member on the side's start spot (rebuild_begin's call-in rule): a tag (SELECT too) keeps the spot it was given / the one
    going out stood on.
  - SELECT (instant tag, above) is off while this runs; `PSPRECOMP_TAGTEAM_TDSELECT=1` keeps it, `PSPRECOMP_TAGTEAM_TDASSIST=0` = the SELECT tag only. Log `[TDASSIST]`,
    `PSPRECOMP_TAGTEAM_TDLOG=1` = the assist's script / position every frame of a call.
- **Tag Duel HUD + control** (user 23 Nov: "that should switch the player who played and also the HUD"): every tag hands the slot's lock-step stream to
  the incoming member's owner (`slot_handover` in `tagduel_swap`, as for a KO call-in), and `hudref_hook` now has a Tag Duel branch (no extras): the
  big panel's portrait follows the slot fighter's character (`portrait_show`; its own picture when the first character is back). Verified with 3 copies
  (host + Third on one side, one character each, vs Guest; `probe3_td.py`, forced calls 19 / 31 s): stream 0 -> Third's MAC at frame 605, back to the
  host at frame 965, the same on all three; portrait -> Vaan at 20.18 s, back to Lightning at 32.18 s on all three (screens: the host's and Third's corner
  and the Guest's enemy panel show Vaan, 6999 HP); 0 mismatches.
- **Mid-battle KO in Duel / Tag Duel** (`finstart_hook`): the "a team mate / reserve is left = mid-battle KO, camera only" decision was gated on `g_nextra`, so with
  no extras (Tag Duel) a KO with a member on the bench ran retail's FULL finish. That finish differs per machine (the local player's win / lose), so the guest
  saw its own winner's 1200 script as a KO, decided the match and went to the replay save while the host called the bench member in (lock-step stopped). Now
  gated on `tag_live()`: both machines treat it as a mid-battle KO and bring the member in on the same frame.
- Verified (22 Nov, 2 copies, host Lightning + Vaan vs Lightning, forced calls `PSPRECOMP_TTLOCK_FORCECALL=0:19:31:43`, `PSPRECOMP_TAGTEAM_ASSISTFILL=1`, KO by
  `PSPRECOMP_TAGTEAM_DEBUG_LOWHP`): three tags 1.13 - 1.20 s after the call at the summon spot (5 - 20 m from the main, where retail put the assist), no assist
  hit (the foe's BRV unchanged), the KO brought the bench member in on both, 0 mismatches over 3500 frames.
- **Sync check fix**: netplay.cpp hashed words that are pointers into the HIGH RAM (0x0B800000 and up: the files a rebuild loads) as data.
  Two players with the same character have two file sets, loaded in a different order on each machine, so a member swapped back to the
  slot's starting character pointed to the same file at a different address: a false DESYNC (5 fighter blocks, only pointer words, found by
  diffing a dump of the fighter on both machines). Every guest pointer (`psp_guest_user_ok`) is now skipped. Verified: Tag Duel with 2 copies,
  the host with 2 members, three swaps (Lightning -> Vaan fresh -> Lightning from the bench -> Vaan from the bench) and the KOs, 0 mismatches
  over 2400 frames, the same decisions on both. Known gap: the retail portrait in the corner keeps the first character after a swap.
- Test aid: `PSPRECOMP_TAGTEAM_DEBUG_LOWHP=<s>`: every fighter's live HP (status +0xC) capped at 300 at that battle second, the same frame on
  every machine, so a battle ends quickly.

## Single player: CPU rows (19 Nov, tree ttlock; host-only, headless, nothing seen on a device)
Battle Mode > Tag Team Battle (Quick Battle Party > Tournament): the player can now make members of his own party CPU partners, as Square does on the
Communications setup screen. Without CPU rows nothing changes (1 v 2, his members come into his slot one after the other).
- **Screen** (`tagteam_menu.cpp`, `sp_tick_hook` on ovl_menu `FUN_08AAB514(screen)`, the screen's per-frame update; only while the tag mode is on and no
  ad-hoc session runs). Found with `PSPRECOMP_TTSP_CURDUMP=1` / `PSPRECOMP_TTSP_PARTYSCAN=c0,c1,c4` (debug): `screen + 0x7CFC` = M (here the screen itself),
  `M + 4` = state (2 = the matchup list, 3 / 4 = the round dialog opening / open, 5 / 6 = Enter Battle), `M + 1444` = cursor row (0..4 = 1st..5th, 5 = Enter Battle),
  `screen + 0x788 + 8 * row` = the player's member of that row (character id; the group struct `*(0x089D8508)` nodes are EMPTY while the screen runs, they are
  only filled when the battle is entered). On a row from the 2nd on: **Square** toggles the member to a CPU partner and back (cursor sound), the bar at the top
  (left of the screen's "R Job Settings") shows the Square key with "CPU" / "Player" and, on a CPU row, "Select: CPU Settings"; CPU rows get the small "CPU" plate
  after the job name. **Select** opens the CPU settings dialog of the Communications screen (same code: STRENGTH 1-9 default 5, LEVEL Auto / 1-100, TYPE Random / 1-8;
  Up/Down, Left/Right, L/R x10, Select / Cross / Circle close; it takes the pad while open). Row 1 is always the player's own.
- **Persistence.** The flags and settings live in `g_sp` (tagteam.cpp) for the program's run, per row, as long as the row shows the same character (a changed or
  removed member loses its flag and settings: `[TTSP] row N changed`). So they stay for further battles of the same setup; not in the save file.
- **Battle** (tagteam.cpp, "Single player: the human's team with CPU rows"; `sp_cpu_battle()` = not Communications, the human's party record has a CPU-flagged member):
  - The human's order list = his party record (`read_party(g_human_rec)`), each member CPU or own by character (`[TTSP] human team order: *20/own 15/own 6/own 11/cpu 28/cpu`).
    Fielded members: `g_sp_used` (bit per list index, reset per battle).
  - **Partner at the start** = the first CPU member (instead of no partner): through the usual late queue (`info_slot = 100 + char`).
  - **Record**: `make_sp_cpu_record` (in `record_for`'s chain) calls retail's `FUN_088FA2AC` via `run_cpu_record` with tier = strength - 1, level arg = LEVEL
    (0 = Auto), type = TYPE - 1 or -1, items -1, base level L0 = `FUN_088CBAD0(the player's own save record of that character)` (Auto = L0 + the tier's offset,
    as retail does for an enemy with the human's member level). Retail time seed (single player: no need for a fixed one). Cached per character for the
    battle (`g_sp_cache`, cleared in `reset_battle_state`). `spawn_fighter` / the rebuild take the brain parameters from it; `apply_drive(.., 2)` too.
  - **A CPU partner falls**: the next CPU member comes in as the partner (the usual call-in: delay, `queue_member` / body reuse); `next_member_char(team, false)`
    for a fallen extra never returns an own member.
  - **The player's slot fighter falls**: while he has own members left, the next own member comes into his slot (the slot call-in / rebuild; the CPU partner
    is NOT swapped in, `te` and the KO-swap delay are skipped).
    **Wait for a living partner (21 Nov, tree ttfa; replaces the first ttcam version):** the first version kept the fallen slot fighter lying in the KO state
    and followed the partner with the chase camera; on the RP6 the battle looked frozen for the wait. Now, with a CPU partner alive, the normal KO swap
    runs: the partner takes the slot (AI-driven, `drive = 2`, the fall plays 1.6 s first), so world, camera and HUD are those of a normal fight and the pad
    drives nothing. The human's next own member waits like a fallen player in multiplayer (call-in delay, 20 s, `PSPRECOMP_TAGTEAM_CALLIN_DELAY`): then he is
    rebuilt into the fallen body as an extra (`queue_member`), and once he stands the pad swap (`swap_slot_with(H, T, false)`) puts him into the slot with the
    pad back (`drive = 1`, the AI -> pad undo of the multiplayer handover); the partner is an AI extra again (`SpWait`; logs `[TTSP] the human waits` / `the human's
    wait is over` / `takes the slot ... with the pad`). If the partner in the slot falls first, the slot call-in of his own member (3.2 s, with `drive = 1` when the
    slot was the partner's) takes over. No partner alive: the old 3.2 s call-in. `PSPRECOMP_TAGTEAM_SPNOWAIT=1`: old (no wait).
    Host runs (`sp_cpu_walk.txt`, `KOLIST_NAT=1 KOLIST=human:15 CALLIN_DELAY=10`, `~/dissidia/tt/fa1` default, `fa2` with `NOKOHOLD=1`): Jecht falls 16.6 s, Terra in
    the slot, Squall in at 26.6 s, in the slot with the pad at 30.3 s; shots every 2 s `fa1.shots`, `fa1_montage.png` (fighters move, BRV changes). With no own member left (user rule, 18 Nov): the CPU partner on the stage takes the slot
    (the KO swap, `drive = 2`: AI-driven via `apply_drive`), or, with no partner standing, the next CPU member comes into the slot AI-driven; the side fights
    on until nobody is left, then `group_decided` as before. `reserve_left(0)` = members not fielded (own + CPU).
  - **HUD reserve strip** (team 0): the members not fielded, own first, CPU ones named "CPU <name>" (the strip shows portraits).
  - `PSPRECOMP_TAGTEAM_NOSPCPU=1` turns the whole feature off (no screen hook, old battle rules). `[TTSP]` lines log every decision.
- **Evidence** (walk `tests/replays/sp_cpu_walk.txt` = `party_battle_walk.txt` with, on the setup screen, Square on 5th (Yuna) and 4th (Terra), Select on Terra:
  STRENGTH 7, LEVEL 3; party Jecht 20, Squall 15, Cloud of Darkness 6, Terra 11 (CPU), Yuna 28 (CPU)):
  - Screen (screenshots with our layer, seen): `~/dissidia/tt/spc_a7/step_12_right.png` (dialog: STRENGTH 8 / LEVEL 2 / TYPE 1 on Terra's row, plates on 4th and 5th),
    `spc_a7/step_14_shot.png` (closed: plates, bar "Square Player  Select: CPU Settings").
  - `spc_b1` (no forced KOs): partner Terra `strength 7 (tier 6) level 3 ... -> record level 3, control 1, brain params 1 4`; she fell at 42 s, Yuna (Auto -> record
    level 100) came in as the partner at 62 s (20 s call-in delay).
  - `spc_b3` (`KOLIST=human:15,partner:25,human:60,human:80,human:100`, `KOLIST_NAT=1`): 15 s Jecht falls -> Squall into the slot (Terra stays partner); 25 s Terra
    down -> 45 s Yuna partner; 60 s Squall falls -> Cloud of Darkness into the slot; 80 s CoD falls, no own member left -> Yuna takes the slot, `is now AI-driven`;
    100 s Yuna falls -> side decided, booking from the ledger (5 falls, every member named: Jecht, Terra, Squall, CoD, Yuna).
  - `spc_b2` (`KOLIST=human:15,partner:28,human:42,human:62,human:90`): the partner's call-in clock was restarted by CoD's slot entrance (45 s, existing rule:
    an entrance of the side restarts the wait), so at 62 s Yuna came into the empty slot as an AI-driven CPU member instead.
  - In battle (seen): `spc_b5/battle_gl_045.png` Squall (the player's 2nd own member, in the slot) with Terra's CPU-partner panel.
  - Persistence (`spc_c3`, driven pad: pause > Forfeit > YES, results, Return to Battle Setup): the screen came back with both plates (seen:
    `spc_c3/step_06_cross.png`), the second battle again had Terra as partner with strength 7 / level 3 (`record level 3`).
  - Regression `tagteam_test.py --baseline` (`~/dissidia/tt/spc_reg2`): RESULT: PASS.
- **Open / limits.** Not on a device. The CPU plate sits where the screen's hand cursor points on the selected row (as in Communications). TYPE shows a number here
  (tree ttfb adds the type names to the same dialog; its round-dialog hook is on the same `FUN_08AAB514`: the two hooks have to be merged into one at the merge).
  The 1v2 "no CPU rows" case is unchanged code. With non-NAT `KOLIST` (HP 0) the retail finish ended the round under the tag logic (`spc_b4`, a test artefact).
  Yuna's call-in spot in `spc_b3` was (0, 0, 10) (the safe-spot logic, not changed here).

## Effect pool and sound heap: placement, region 2 bridge, sound release, re-link after a reload (19 Nov, tree ttfa; host-only, nothing heard on a device)
Desktop 19 Nov (`rp6logs/desk_1119_vaan3.log`): "Bartz and Vaan still have no audio, Vaan still has invisible attacks". Vaan's pack `alloc(1145968) FAILED` with
1.76 MB free, largest hole 1102784 B, although packs had 0x120000-byte slots.
- **Bartz loaded twice is right**: the second `load_character(9)` (t=247 s, "already loaded", no new file) is the mate takeover (Cecil's slot rebuilt as
  the mate Bartz, his old extra body parked); the parked body then took Vaan.
- **Instrumentation** (`PSPRECOMP_HHEAP_LOG=1`, hooks_models.cpp): `[HHEAP] fx|snd alloc / free / compaction` for both handle heaps (the same allocator:
  `FUN_08867310` init, `FUN_088673CC` alloc = first fit from the lowest address, handle id = heap+16, `FUN_088674AC` free (merges with free list
  neighbours), `FUN_088676B4` lock (+8 = 1), `FUN_08867718` unlock, `FUN_08867590` compaction = an UNLOCKED block slides down into a free previous one;
  header 64 B {id (0 = free), size, locked, prev, next}), owner = the character being loaded (`loading cN`); block maps (`[HHEAP] fx|snd blocks <tag>`,
  `L` = locked) with every `[MEMSUM]` and at a failure; `[SNDHEAP] sound heap alloc(...) FAILED` is always logged now. The game itself compacts
  both heaps only at boot. Lock state = in use: a fighter's sound / pack blocks are locked while an actor of the character exists.
- **Causes (numbers from the desktop log and host `~/dissidia/tt/ffa1` / `ffa3`: reserve `24,11,15,22;26,9,30,16`, KOLIST below)**
  1. Fragmentation by small blocks: after Tifa's slot was freed, Bartz's 76864 B second pack (first fit) went INTO it (1179648 -> 1102784 B), and Bartz's
     1477712 B main pack (bigger than a slot) took the big hole: Vaan's pack had nowhere to go. Host: Yuna's 0.1-0.3 MB weapon packs went into Vaan's freed slot.
  2. Effect pool too small for four mid-battle characters at once: 4.37 MB free after the setup, a character costs a 1.15 MB slot + 0.1-0.75 MB of small packs.
  3. Sound heap: every load puts ~650 KB there (record +96 bank ~360 KB + 1.6 KB, record +212 sound object 250-300 KB) + the 52-60 KB assist bank;
     a departed character's blocks went only with the file unload, a second or more AFTER the newcomer's load. Host baseline ffa3:
     `sound heap alloc(288832) FAILED` (Yuna, 245 KB free) and `alloc(302368) FAILED` (Bartz, 476 KB free, largest 285 KB).
  4. **Stale sound link after an unload + reload** (found with `PSPRECOMP_SAS_TRACE=1` + `tools`-style attribution of every `SetVoice` address to the block
     holding it): `voice_banks_load` links a character's own banks (`FUN_08843FBC(record)`) once per battle (`g_vbank_chars`); a character unloaded and
     loaded again gets a new file record that was never linked, and the sound system kept the old record's freed bank: in ffa2 Vaan's second stint played
     65 voices from 0x0ACD8000 (his FIRST load's bank, by then Bartz's and then Ultimecia's data) and none from his new bank at 0x0AD78280. In the
     baseline it only worked by luck (the reload got the same address).
- **Fixes**
  - hooks_models.cpp `fx_alloc_hook` + `hh_alloc_top`: character packs (>= 0xE0000 B) first fit from the bottom (slots as before), everything smaller from
    the TOP (the highest free block that fits, carved from its end; same header / ids, so free, lock and compaction are unchanged). The sound heap the same
    way for blocks < 128 KB (the 1.6 KB block and the assist banks), so a departed character leaves one ~650 KB hole. `PSPRECOMP_FX_SMALL_TOP=0`,
    `PSPRECOMP_SND_SMALL_TOP=0`: old.
  - `hh_bridge` (hooks_models.cpp, in `fx_heap_init_hook`, which also sees the sound heap's init): both heaps continue in region 2. The block list may
    jump: a locked used "gap" block (an id nobody has; locked, so compaction never moves it) spans from the heap's end to a region 2 block that follows as a
    free block. The texture overflow heap is 768 KB instead of 2.5 MB (peak use seen 383 KB; `PSPRECOMP_TEXHEAP_OVERFLOW=<bytes>`); the sound heap gets
    512 KB (`PSPRECOMP_SND_BRIDGE`), the effect pool what region 2 has left minus OBJDATA and 64 KB (`PSPRECOMP_FX_BRIDGE`; 0 = off). Effect pool 8164 ->
    9455 KB, sound heap 4828 -> 5339 KB (`[HHEAP] fx heap bridged into region 2: ... free block 0x0BBEC000 1322944 B`).
  - tagteam.cpp `snd_banks_release_for_room`: at a load with the sound heap's largest hole below 760 KB, every departed character (not live, no body lying
    on the stage) gives its sound now: +96 as `voice_banks_release_departed`, +212 `FUN_088A3A10` + `FUN_088A3998` (handle 0, so the file release skips it),
    the +212 object only when its block is unlocked. `[SNDROOM]` lines, `[LOADCHK] ... sound heap before`. `PSPRECOMP_TAGTEAM_NOSNDROOM=1`: off.
  - `unload_character` forgets the bank link (`g_vbank_chars`), so a reloaded character's new record is linked again (`PSPRECOMP_TAGTEAM_NORELINK=1`: old).
    This does NOT fix cause 4: in ffa4 the new record is linked (`voice banks of char 30 linked (record 0BDA7940)`) and Vaan's second stint STILL plays
    from 0x0ACC0000-0x0ACDFFFF (his first load's bank address, now Bartz's / Ultimecia's) and never from his new bank at 0x0AD78280: the stale reference
    is in the game's sound side (candidate: the name-keyed bank list that `FUN_088424C4` links into - the release `FUN_08842650` / `FUN_0884246C` may not
    unlink the old entry, so a lookup by "p_gst120" finds the freed one first). Open; until it is fixed a character that is unloaded and loaded again in
    one battle plays wrong / garbage sounds.
    `reload_if_released`: a character whose pack / sound was released early and comes back while its files are still loaded (no actor of it left) is
    unloaded first and loaded fresh (`PSPRECOMP_TAGTEAM_NORELOAD=1`: off).
- **Results** (host, headless, `run.sh ttfa NAME sp_cpu_walk.txt`, env `PSPRECOMP_TAGTEAM_RESERVE=24,11,15,22;26,9,30,16
  PSPRECOMP_TAGTEAM_KOLIST=enemy2:15,partner:22,cpu:30,enemy2:40,partner:50,cpu:60,enemy2:70,human:80,cpu:90,enemy2:100 PSPRECOMP_TAGTEAM_KOLIST_NAT=1`,
  130 s; 10 mid-battle loads: Vaan, Terra, Tifa, Yuna, Bartz, Vaan again, Squall, Ultimecia, two mate takeovers; identical sequence in every run)
  | Run | Build / env | FAILED lines | Effect pool / sound heap after the setup | Lowest sound heap largest hole after a load |
  |---|---|---|---|---|
  | ffa1, ffa3 | old behaviour (ffa3: the new build with every switch off) | 2 x `[SNDHEAP] ... FAILED` (Yuna, Bartz) | 4367 / 2627 KB free | 224 KB |
  | ffa2 | placement + bridge + sound release | none | 5615 / 3141 KB free | 449 KB (Yuna, then the release gives 1235 KB before Bartz) |
  | ffa4 | + re-link / reload (final) | none | 5615 / 3141 KB free | 449 KB (Yuna); 8 loads, 0 pack / sound failures, no hang |
  Regression `tagteam_test.py --baseline`: RESULT: PASS on the ffa2 build (`~/dissidia/tt/ffa_reg2`) and on the final build (`~/dissidia/tt/ffa_reg2`).
- **Not verified / open**: nothing heard (headless). The desktop log's Bartz and Vaan DID get their sound blocks (sound heap 1332 -> 603 KB at Bartz's load,
  1198 -> 553 KB at Vaan's), so their silence there is not explained by a failed allocation; the stale link (cause 4) needs an unload + reload of the same
  character, which the desktop log does not show for them. Per-character play counts (SetVoice addresses inside a character's own blocks, ffa2) were zero for
  Tifa (slot rebuild, 30 s on stage), Yuna and Squall too, while Terra, Vaan (first stint) and Ultimecia played theirs: whether slot rebuilds / some reused
  bodies play their own sounds at all is the next thing to check (`~/dissidia/tt/tools_ffa/sas_attr.py`, `sas_time.py` on a run with
  `PSPRECOMP_HHEAP_LOG=1 PSPRECOMP_SAS_TRACE=1`). The bridge's region 2 parts are not checked on a device (Android / RP6 use the same layout code).

### Playback: the sound bank registry, double links, 20 bank slots (19 Nov, later; host-only, nothing heard on a device)
User's complaint still open after the memory round: "Bartz and Vaan have no audio, Vaan's attacks are invisible".
- **New instrumentation** (with `PSPRECOMP_HHEAP_LOG=1` or `PSPRECOMP_SNDREG_LOG=1`, hooks_models.cpp): `[SNDREG] register 'name' data size -> #index (refs, ...)
  N of 32 used` / `unregister #i (refs a -> b)` on the sound system's bank registry, `[FXBIND]` on every effect pack bind (`FUN_0883EBE4(holder)`:
  pack handle +32, its owner, the instance +40). Played sounds are attributed with `~/dissidia/tt/tools_ffa/sas_time.py <run log>` (needs
  `PSPRECOMP_SAS_TRACE=1`): every SAS `SetVoice` address is matched to the sound block holding it and so to the character whose load allocated it.
- **How the registry works.** `FUN_088A0DBC(system = *0x089D6C80, name, data, size, flag)` -> `FUN_088A0EEC`: 32 entries of 48 B; an entry whose NAME
  matches gets its reference count (+40) raised and its index returned - the new data is NOT used; else a free entry (+0 == -1) is filled with a bank id
  of the sound library, which has only **20** (flags at `*0x089D6C88 + 104`, `FUN_088A1638` / `FUN_089907F8`); -1 = no slot. `FUN_088A0DFC` lowers the
  count and frees the entry at 0. A file record's banks (+96, three 12-byte entries: handle, size, registry index) are registered by `FUN_088424C4`
  (names `p_<code>[se_0]`, `p_<code>[voice]`) and unregistered by `FUN_08842650`. Retail links a record through a use count: `FUN_08843F4C(record)`
  (+224: link at 0 -> 1 = `FUN_08843FBC`: pack bind +52, banks +96, sound object +212) and `FUN_08843F88` (unlink at 1 -> 0); fighters do this.
- **Cause.** `voice_banks_load` called `FUN_08843FBC` directly on a record the fighter's set-up had already linked: every bank was registered twice
  (`refs 2`); the release takes one, so no entry of a mid-battle member was ever freed. Results (host `ffa5`, same 10-load sequence as above):
  1. the 20 slots were full after the second member: Tifa, Yuna, Bartz, Squall and Ultimecia got `register 'p_sev110[se_0]' ... -> #-1` (18 failures in
     `ffa8`): their voices / SE were not registered = silent;
  2. Vaan, loaded again after his unload, re-registered `p_gst120[se_0]` -> the OLD entry #15 (refs 2 -> 3) with his first load's freed data: his second
     stint played from 0x0ACD8000 (by then Bartz's / Ultimecia's memory) - wrong or garbage sounds;
  3. each pack was bound a second time (`[FXBIND] ... BOUND AGAIN` (logged as "BOUND TWICE" in `ffa8`, 8 times); the manager returned the same instance, so no visible effect loss was
     proven from it).
  The desktop log fits: by Bartz's (t=146) and Vaan's (t=267) loads the four earlier members' double registrations held the slots.
- **Fix (tagteam.cpp `voice_banks_load`).** The record is linked only when nobody uses it, through the use count (`FUN_08843F4C`); a record already in use
  is left alone (`voice banks of char N already linked (record X, use count 1)`). The extra assist bank (`voice_p_<code>_a_00`, the call line, one slot)
  is skipped when fewer than 3 slots are free (`assist bank of char N skipped`; `PSPRECOMP_TAGTEAM_RAREALWAYS=1`: always). `sndreg_make_room`: at a
  load with fewer than 2 free slots, the banks of a loading-screen character or departed member with no actor left are unregistered (`FUN_08842650`
  only, the data stays for the battle end); `[SNDREG] char N (no actor left): banks ... unregistered for room`; `PSPRECOMP_TAGTEAM_NOSLOTROOM=1`: off.
  Not triggered in the runs below (unverified). `PSPRECOMP_TAGTEAM_OLDBANKLINK=1`: the old direct link.
- **Results** (plays from each member's own sound blocks, `sas_time.py`; t = battle seconds)
  | Member (on stage) | old link (`ffa8`) | fixed (`ffa7`) |
  |---|---|---|
  | Vaan 1st (7-15 extra) | 27 | yes (part of 171) |
  | Terra (7-22 extra) | 31 | 54 |
  | Tifa (30-61 slot rebuild) | 53 (se only, voice -1) | 59 |
  | Yuna (42-50 reused body) | 0 | 12 |
  | Bartz (53-91 reused body, then slot by mate takeover) | 9, only at 83-92 | 72, from t=53 |
  | Vaan 2nd (81.6-, reloaded; slot 1 from 91.6) | 0 from his new bank | 140+ from t=83 |
  | Squall (81- slot rebuild) | 23 | 37 |
  | Ultimecia (111.6-, reused body) | 55 | 142 |
  `ffa7`: 0 `-> #-1` registrations, 0 double binds, every pack bound once to its own handle (Vaan's second stint: handle 30, allocated by his reload).
- **Effects / invisible attacks**: the invisible attacks of the desktop log were the failed pack allocation (memory round above); with it fixed and the
  bind now once per pack, Vaan's reload binds his new pack (`[FXBIND] holder 0BDA7974 pack handle 30 (alloc c30)`). Not seen on screen in this round.
- Regression `tagteam_test.py --baseline` on this build: RESULT: PASS (`~/dissidia/tt/ffa_reg3`). Nothing heard: "plays" means the SAS mixer was given sample data from that character's own bank.
### Sound banks past the library's 20

Four fighters and their four assists need 23-24 sound banks (7-8 system / stage + 2 per character); the sound library has 20 (the registry has 32 entries).
`sndbanks_install` (`tagteam.cpp`) hooks `FUN_088A15B8` (add), `FUN_088A1638` (remove) and `FUN_089918C0` (play): once the 20 are taken, a bank gets id 20..31 in
a table of our own in guest memory (12 entries of 16 B, laid out as the library's at `*0x089DA420 + 0x34`; a rollback restores it with the registry). To play a
sound from it, the entry is lent to the library's first slot for that one call, and the voice keeps the real id (`+0x19C`). With 20 or fewer banks (1v1)
nothing changes. `sndreg_make_room` still decides when more than 32 are needed. `PSPRECOMP_TAGTEAM_SNDBANKS_OLD=1`: 20 only. `PSPRECOMP_SNDREG_LOG=1` logs each
such sound (`[SNDX]`). Check: `tagteam_test.py --only sp_ffa_assist_banks`.

A member who tags in gets one more bank, his assist lines (`p_<code>[voice](rare)`, `voice_banks_load`, a block of our own in `g_vbanks`). `voice_banks_release` takes it out of the
registry (`FUN_08842650`) before it frees the data (`FUN_08842450`), as retail's file release does. Left in, each battle filled 1-3 of the 32 entries for good, and a later battle's
bank of the same name got the old entry with its freed data. The block's unused entries hold index -1: with 0, `FUN_08842650` also took out entry 0, the game's common sounds
(`sndreg_make_room` calls it in the fight). `PSPRECOMP_TAGTEAM_VBANKFREE_OLD=1`: not taken out. Check: `sp_battle_reset`.

### Assist Change and the finish-mark scrubs

`+0x380` bit 0x20000000 (invincible) is held by six byte flags `+0x1268..+0x126D` (`FUN_08B34E98` sets, `FUN_08B34ED0` clears). `+0x126B` is the finish machine's;
the others are normal play: 0 EX Burst, 1 EX Mode, 2 the assist-call pose (an Assist Change keeps its caller invincible with it), 4 and 5 evades.
`own_invincible` tells them apart, so `[EXKOSCRUB]`, `[FINSCRUB]` and `[KOFIX]` leave the bit alone while the game holds it (`exko_scrub` still ends one
that lasts 5 s). `PSPRECOMP_TAGTEAM_INVSCRUB_OLD=1`: the bit is taken off after 0.75 s, in the middle of the Assist Change (human and CPU fighters alike, only in fights with extra fighters).

`finish_scrub_step` also takes world flag bit 2 (`+908`) and the decided byte (`+0x126B`) off. Those two writes had ended up behind a comment and did nothing for a while
(`PSPRECOMP_TAGTEAM_FINSCRUB_MARKS_OLD=1` = that).

### Model memory between battles, and the end of an online match

- The blocks the tag code allocates itself in the model pool (loaded characters, spawns, portraits) are noted (`g_pown`) and freed at the next battle's setup when their character is no
  longer loaded; before, each battle left some behind until loads failed. Log `[POOLGEN] setup: N KB of the earlier battles' blocks freed`, `PSPRECOMP_POOL_LEAKLOG=1` lists them.
  `PSPRECOMP_TAGTEAM_NOPOOLSWEEP=1` = off. Check `sp_battle_reset`.
- The KO that ends a match is booked 300 ticks into its finish (`ko_oneround`, `last_ko`), a point of the simulation, so every machine decides at the same frame.
  `PSPRECOMP_TAGTEAM_KODECIDE_OLD=1` = old, check `mp_match_end`.

### The copy of the game's memory at each new fighter
Making a fighter (`spawn_fighter`, `xas_build`, `apply_drive`, `rebuild_begin`) copies all 24 MB of the game's memory first, to find what the constructor
changed and put some of it back. `guest_copy.h` (`GuestCopy`) keeps the buffer for the next one and searches block by block (25 Dec): about 3 ms for a copy and a search in a
small benchmark on the server, against 11-12 ms the first times and 4 ms later before. Not measured in a fight. One buffer of 24 MB is kept, until the battle ends.
Test: `tests/run_guest_copy_test.sh`.

### Loading a partner in the middle of a fight
`load_character` runs the game's own loader (`LOAD_FILE_GROUP`) inside one frame. With HD models that is 50 MB for four partners, and the game copied it one byte per loop pass, one
call per vertex (2.6 million calls), and looked up each of 56000 vertex arrays by walking the list from its start. `hooks_models.cpp` does the same work natively (26 Dec):
`native_fns.cpp` (any copy, fill or chunk search), `guest_memcpy_hook` with `vertex_loop_rest` (the rest of the model builder's vertex loop in one go), `chunk_find_hook` (goes on from the arrays it already saw, for one builder call).
Desktop, 3v3 with four NT partners: `tt_frame` 176 -> 40 ms; the whole loading frame on the Deck 510 / 476 -> 181 / 202 ms, on the RP6 542 / 596 -> 105 to 224 ms; every vertex of 25 models the same as before. Loading screens use it too. `PSPRECOMP_GUEST_MEMCPY_OLD=1` = without the two last ones, `PSPRECOMP_NATIVE_FNS_OLD=1` = without the first.
The hooks go by the place they are called from: the index of the next vertex is at `r16 + 16` there, a wrong offset garbles models without an error. Test: `tests/run_guest_plain_test.sh`.

### Sound bank slots: fighters first, missing registrations repaired (20 Nov, tree ttcam; host-only, nothing heard)
User (RP6, `~/dissidia/rp6logs/rp6_1120_jecht_audio.log`): "My player Kain died and Jecht tagged in but has no audio." The log: `assist bank of char 15 / 11
skipped: 0 sound bank slots free` already at 7.8 s (the registry was full before the partners' own assists (XAS) loaded their assist files), Jecht's
`load_character(20)` at 223.1 s with no `room` line, then `voice banks of char 20 already linked (record 0BD782F0, use count 1)` and `0 sound bank slots free`.
The RP6 build had no `PSPRECOMP_SNDREG_LOG`, so whether Jecht's own two banks got `-> #-1` is NOT in that log; what it does show is that nothing checked it.
- **What "already linked (use count 1)" meant**: the use count (record +224) is raised by the fighter's own constructor (`FUN_08843F4C` in the slot rebuild /
  the extra's set-up) before `voice_banks_load` runs, so every fresh record showed "already linked" - it said nothing about the banks being registered.
  A link while the 20 slots are full leaves the record's bank entries (+96, 12 bytes each: handle, size, registry index) at index -1 = silent fighter.
- **Host reproduction** (`~/dissidia/tt/snd`, runner `r.sh NAME WALK MS "ENV" [WORK]`, mash script `mash.txt` (Circle x3 / Square, every 0.65 s, so the human's
  members attack), `PSPRECOMP_SNDREG_LOG=1 PSPRECOMP_HHEAP_LOG=1 PSPRECOMP_SAS_TRACE=1`; plays per bank: `~/dissidia/tt/snd/tools/sas_bank.py LOG p_`):
  the host's stage starts with 8 system / stage banks + 2 slot fighters + their 2 retail assists' `_a` banks = 16, the two partners make it 20 of 20, the
  partners' XAS assist files then fail (`register 'p_fiv200_a[se_0]' ... -> #-1`). The old code freed a departed loading-screen character's banks at each
  load (`sndreg_make_room`), which was enough on the host's stage (old build `o1`/`o2`: no fighter registration failed). A stage / mode with more system
  banks (as the RP6's apparently had: 0 free at 7.8 s) is simulated with the test aid `PSPRECOMP_TAGTEAM_SNDREG_HOG=3` (three extra registrations at
  the first load): old behaviour (`h0`, `PSPRECOMP_TAGTEAM_NOSNDFIX=1 PSPRECOMP_TAGTEAM_NOSNDTIER2=1`): `register 'p_six100[se_0]' -> #-1`,
  `p_six100[voice] -> #-1`, `room for load_character(11): only 0 of 2 slots could be freed` - Terra (the human's CPU partner) had **0 plays** from her own
  banks for the whole battle (on the stage 7.8 s - 100 s); fixed (`h1`): the retail assist's `p_nin200_a` gave its 2 slots, Terra **140 plays**
  (`p_six100[se_0]` 117 + `[voice]` 23, from t=10 s).
- **Fix** (`tagteam.cpp`, block "Sound bank slots: fighters first"):
  1. `sndreg_make_room(need, keep, why)` (before every `load_character`, and for a repair): frees registry slots, tier 1 = records no actor runs on any
     more (departed members, released assists, loading-screen characters that left; users = slot fighters, extras, their assists `+0x1108`, the fighter
     list, bodies still lying on the stage, rebuild / queued members), tier 2 = **assist banks (`p_<code>_a`, `p_<code>_a_zako`) even while the assist is out**
     ("an assist without sound rather than a silent fighter"). A fighter's banks are never taken for another fighter. `FUN_08842650` on the record's +96 only
     (index -1, handle unlocked, data kept).
  2. `sndreg_fix_record(rec)`: entries with data but index -1 are registered again with `FUN_088424C4(rec+96, objentry)` while the already-registered
     entries' handles are hidden (nothing is registered twice: refs stay 1), after making room. Run at every call-in (`voice_banks_load`: `[SNDREG] call-in
     of char N: its record X (p_code, use count n): 2 bank(s) registered (indices a -1 b), 0 without a slot`), and once a second for every fighter on the stage
     (`sndreg_watch`); an assist that lost its banks gets them back there when slots are free (no room is made for it: `watch (assist): ... registered again`).
  3. Registry dump `[SNDREG] t=.. before/after load_character(N) | call-in | before/after the fix: n of 32 used | #i p_code[entry] FIGHTER|in-use|unused[/assist]`
     (`system/stage` = not a character record) at every load. `voice_banks_load` logs `record X linked by its fighter (use count n), k bank(s) registered, m without a slot`
     instead of "already linked".
  Env: `PSPRECOMP_TAGTEAM_NOSLOTROOM=1` no room made; `PSPRECOMP_TAGTEAM_NOSNDFIX=1` no repair / watch; `PSPRECOMP_TAGTEAM_NOSNDTIER2=1` assists' banks never
  taken; test aids `PSPRECOMP_TAGTEAM_SNDREG_HOG=N`, `PSPRECOMP_TAGTEAM_NOPRELOADROOM=1` (no room before the load: exercises the repair).
- **Results** (host, headless, `sp_cpu_walk.txt` = Jecht + CPU Terra vs Lightning + Vaan, party Squall / Cloud of Darkness / Yuna, KOLIST `human:20,cpu:35,
  human:45,cpu:60,human:70,partner:85,human:100` + `_NAT`; "plays" = SAS voices started from that bank's data):
  | run | setting | newcomers (call-in, registry indices) | failed registrations | plays from the newcomers' banks |
  |---|---|---|---|---|
  | `h0` | HOG=3, old behaviour | Terra 10.3 s: -1 -1 | p_six100 (Terra) x2, p_ten200_a x2 | Terra 0 |
  | `h2` | HOG=3, no room before loads (repair only) | Terra 7.8 s `watch: ... registered again (11, 12)`; Squall 23.2 s and Laguna 56.6 s `call-in: ... registered again` | only at the link, repaired the same frame | Terra 74, Squall 34, Laguna 16 |
  | `f1` | HOG=3, Assists ON (final build) | Vaan 7.8, Terra 10.3, Squall 23.2 (slot), CoD 48.2 (slot), Laguna 56.6, Yuna 91.6: all 2 registered | p_for110_a (an assist) only | Squall 38, CoD 44, Laguna 106, Yuna 8, Terra 107, Vaan 83 |
  | `f2` | HOG=3, Assists OFF + forced calls (final) | same six, all 2 registered | the round 8 assists' `_a_zako` banks only | Squall 45, CoD 29, Laguna 135, Yuna 16 |
  | `f3` | mirror, HOG=3 (`party_battle_walk.txt`, RESERVE `24,11,15;20,26,30`, KOLIST `enemy2:12,cpu:40,human:60,enemy2:75,cpu:90`) | enemy Jecht 32.0 s while the human's Jecht fights: same record (use count 3, indices 8 9); Tifa 61.6, Kain 65.7 (slot), Vaan 93.2 (reloaded) | p_sev100_a (an assist) only | p_ten200 (both Jechts) 329, Kain 103, Tifa 42, Vaan (both stints) 70 |
  Also without the hog (`b1` Assists ON, `b2` Assists OFF, `m2` mirror): every call-in 2 registered, 0 failures of a fighter's bank.
  Regression `tagteam_test.py --baseline`: RESULT: PASS (`~/dissidia/tt/snd/reg2`).
- **Not verified**: nothing heard (headless; "plays" proves the mixer was given sample data from that bank, not that it is audible). The RP6's exact registry
  state at Jecht's call-in (no `SNDREG` log there): a device run with `PSPRECOMP_SNDREG_LOG=1` shows the table at every load and any `-> #-1`. The assist that
  loses its slots to a fighter is silent until the watch gives them back.
## Online: pad link and tag lock-step (merge with main's comm_battle.cpp, 19 Nov)

Main added its own online battle engine (`comm_battle.cpp`, multiplayer.md "Battles: our pad link"), which hooks the game's 1-on-1
exchange FUN_0890D664 (and the watcher's FUN_0890DF58). Our older input-delay module (`netplay.cpp`) hooked the same function and
overrode it. How the two coexist now:

- **Plain (non-tag) battles** run on main's pad link exactly as on main. `netplay.cpp` no longer hooks FUN_0890D664 /
  FUN_0890D214 / FUN_0890D524 (no input delay hack, no `[NETLS]`); it keeps only the state hash for the desync check and the state dumps.
- **Tag Communications battles** run on `tagteam_net.cpp`, which replaces the dispatcher FUN_0890C5BC (the caller of the exchange)
  on every machine of the group and never calls the game's exchange, so main's link (and the watcher hook) is not reached
  in a tag battle (`[NETLINK] linked` never appears there). Which engine runs is decided per battle by `dissidia_tagteam_comms_battle()`, the same on all machines.
- **One delay**: `psp_netplay_input_delay()` (1..8, default 2, `PSPRECOMP_NET_DELAY`, one Settings row "Network Delay"). The tag
  lock-step takes the own input `delay` frames ahead as before (`seq > F + delay`).
- **Sticks**: the tag slot pads are injected pads (`+0x50 == 1`), so `input.cpp` never turns them by the local camera (main's
  rule), and the tag battle's input word is the game's 8-way word (no analogue, no view turn): identical on every copy. `fixed`
  (default dead zone constants for injected sticks) now also applies while the tag lock-step runs.
- Tested 19 Nov (rig `~/dissidia/mp_ttlock`, `full.sh`, LAN, headless): plain 1v1: `[NETLINK] linked`, 360 checks agreed in 3600
  frames, 0 frames waited; tag 2 copies: `[TTLOCK] own lock-step`, call-ins, 2096 frames compared by NETSYNC, 0 mismatched, no NETLINK;
  tag 4 copies (`r4.sh`): ~2500 frames compared on each copy, 0 mismatched.
## Assist On / Off instead of Round-Robin (19 Nov, tree ttlock; host-only)
Wording (user, 22 Nov): the setup screen shows **Assist: Default** (On: retail assists) / **Assist: Partner** (Off: the tag partner comes in instead); the format bar reads "Assists: DEFAULT / PARTNER". The code and env names keep On / Off.
User wish: no Round-Robin; Square toggles assists; with assists off an assist call teleports the caller's tag partner to where the assist would stand.
- **Setup screen** (`tagteam_menu.cpp sp_draw`): on the single-player Tournament list Square no longer reaches the screen (`dissidia_tagteam_menu_pad` masks it for
  40 polls after the last screen tick, so it never leaks into a battle), so "Swap format" / Round-Robin cannot be set. Square toggles `g_sp_assist_on`
  (default On, per program run, not saved); the bar shows a Square key + "Assist: On/Off" left of the game's hints (x 334). `PSPRECOMP_TAGTEAM_ASSISTTOGGLE=0` = old (Square = Swap format).
  **Not seen on screen**: the setup-screen walks in tests/replays no longer stop on the screen on this tree (they run into a battle), so the hint placement is
  unverified, and the game's own "Swap format" hint text is still drawn (not covered yet: needs the bar colour from a screenshot).
- **Battle** (`actl_hook`, hooks the assist controller `FUN_08B031AC`, arg = controller `ctl`): per side k a block at `ctl + 8 + 24k`: word 0 is -1 when idle/running and
  **0 for the one frame a new call is pending** (byte +4 = kind, seen 1; phases/timers in words 3..5 while the assist is out). With Off the hook writes -1 there before the
  original runs, so the assist never starts (no script 240, no voice, no model). The master is `*(0x089D6A10)+56+4k`. Then (`assist_off_move`) the same side's started, living
  extra is moved with PLACE to master + 3.06 m toward the master's foe + 3.5 m sideways (fit to three retail calls, `[ACTLPOS]`), gets the master's foe as +0x300 / +0x2FC / lock
  target, turns to it (`face_foe`), and the master's gauge (status +0x18) is set to 0. Its own AI then fights. Only game state is read (no clock, no bs+84): lock-step safe.
  No standing partner (or no foe): the call is cancelled and nothing happens (assists are Off, no retail fallback). Applies to both sides' slot fighters (also the CPU's calls).
  Log `[ASSISTOFF]`, `[TELEPORT] assist off`. Only while `g_nextra > 0`, not in ad-hoc sessions, after 2 s of battle.
- **Env**: `PSPRECOMP_TAGTEAM_ASSIST=0/1` forces Off/On; test helpers `PSPRECOMP_TTLOCK_FORCECALL=<side>:<s>[:<s>..]` (starts a call by writing the request word), `_CTLLOG`, `_CTLPOS`.
- **Evidence** (`~/dissidia/tt/ao1`, `ao2`: ASSIST=0 + FORCECALL on side 1 / 0 at 14 s and 24 s, clone partners): each call logs `assist call cancelled, partner .. moved to (..)`, a
  `[TELEPORT]` line, no `[ACTLPOS]` line and no assist script 240 in either run (with On, `cl9` shows the assist at 240 with the same forced call). Regression
  `tagteam_test.py --baseline` PASS: `~/dissidia/tt/ttlock_assist_reg3`, `ttlock_assist_reg4` (final build).
- **Unverified**: a real pad call (R+Circle etc.; headless pads never started a human call, as before), the partner's visible attack after landing (it only gets the foe), a
  screenshot of the moved partner, the setup-screen hint, and who writes the request word (the requester function was not found; the controller's entry is the hook point).
## Extras' EX and assist gauges; gauge bars on the small panels (19 Nov, tree ttcam; host-only, headless screenshots, nothing seen on a device)
**Which word is which (corrects older notes here and in testing.md, which called status +0x18 the assist gauge):** status (`actor+0x52C`) **+0x18 = EX gauge**
(0..10000; the HUD's vertical tube at the screen edge, gold when full; EX Mode drains it) and **+0x1C = assist gauge** (0..10000; the two chevrons under the HP bar,
5000 each: the retail HUD `FUN_089EE014` reads +0x1C with thresholds 5000 / 10000). EX Mode flag: actor +0x5B2 bit 2. Proven by the writers (memory watch,
`PSPRECOMP_TAGTEAM_EXWATCH=<role>:<s>[:<hex off>]`) and screenshots.
- **Retail path.** The battle controller `FUN_08886C88(C)` (EBOOT, once per frame) runs, per side k, the modules C+4k and these handlers of the slot fighter:
  C+8 `FUN_08AECE14`, C+16 `FUN_08AEFBBC`, C+24 damage handler (`08AE090C/09C4/0AB0`), **C+32 the EX gauge handler** (vt 08AECBA8, 16 bytes: next, vt, owner,
  in-EX-Mode word) via `FUN_08AEBF10(handler, module)`: `FUN_08AEC338` = gain (EX core points +0x10C8 while the flag byte +0x12A4 is set, EX force orbs counted
  in +0x10CA, both through tables), `FUN_08AEC1EC` adds it (clamped), `FUN_08AEC000` in EX Mode drains (rate from the fighter's abilities); **C+40 the assist
  gauge machine** (vt 08AEED18, 0x30 bytes, +8 state / +C previous state) `FUN_08AED330(machine, module)`, gains in `FUN_08AEE124` per move used, gated by
  `FUN_08AEDA5C`, which returns 0 when the fighter has no assist actor (+0x1108). The orb / core manager's player list (72-byte entries, +56 = fighter, only the two
  slot fighters) delivers orbs (`FUN_08ABF104` -> `FUN_08B333A4`) and clears the core flag / orb counter every frame (`FUN_08AC04F8`).
- **Fix (`xgauge_step`, tagteam.cpp).** `bctl_hook` keeps C. Each extra gets copies of its slot fighter's EX handler (owner = the extra) and assist machine (state 0,
  previous -1 so state 0's enter runs), linked behind its damage-handler copy in its own module copy (so its hit events reach them), and both run once per battle
  frame from its slot's module step (battle state only; same on every machine). After the tick the core flag and orb counter are cleared as `FUN_08AC04F8` does.
  `PSPRECOMP_TAGTEAM_NOXGAUGE=1` = old (no gauges for extras). framerate.cpp's `gauge_sm_hook` key table grew to 12 machines.
- **EX force from the extras' hits: APPROXIMATION.** Extras have no entry in the orb manager's list, so retail's orbs never reach them. Each hit an extra books in its
  module step adds `PSPRECOMP_TAGTEAM_XORBS` orbs (default 5) to its +0x10CA; the retail tick converts them (30 EX per orb at the start). Not calibrated against
  retail per move. The real fix is an orb-list entry per extra (open).
- **Assist gauges of extras** run the retail machine, but extras have no assist actor (+0x1108 = 0), so retail never fills them; they keep their record's start value
  (e.g. 6000 / 3000 seen) and show dim.
- **HUD** (tagteam_hud.cpp `panel`, `ex_tube`, `assist_chevrons`; data from `hud_gauges` = the same words for the fighter shown on the small panel): the panel is 31
  high (rows 34 apart, from y 142 up), the EX tube (3.4 wide, retail purple) sits outside the panel's outer edge, gold with a glow when full plus a gold "EX"
  under the HP number, pulsing magenta with "EX MODE" in EX Mode; the assist gauge is two slanted segments under the HP bar (dark red to orange, a full level
  brightens; dim without an assist). `PSPRECOMP_TAGTEAM_HUDGAUGES=0` = old panel.
- **Test aids:** `PSPRECOMP_TAGTEAM_GAUGESET=<role>:<s>:<ex>:<assist>,...` (set gauges once; -1 = leave), `XGAUGELOG=1` (`[XGAUGE]` changes, tick dumps every 10 s),
  `EXLOG=1` (all fighters once a second), `EXTICKLOG=1` (callers of the EX tick), `BCTLDUMP=1` (controller words), `ORBWATCH=<s>:<entry>:<hex off>`.
- **Results (host, headless, GL, `sp_cpu_walk.txt`, ~/dissidia/tt/exg):** before (x1): extras' EX 0 all battle. After: extras' EX rises from hits and cores (x4,
  orbs 2/hit: extraP 0 -> 1560, extraE 0 -> 2112 incl. a core +1056 at 90 s; x2: `extraE EX core points applied: EX 0 -> 2607`); CPU extras enter EX Mode on
  their own when full and the retail tick drains it (x7 with GAUGESET: Terra (partner) EX Mode 20 -> 42 s, 10000 -> 0; Vaan (enemy) full 24 -> 53 s, EX Mode
  53 -> 76 s, 10000 -> 0; x6: Vaan EX Mode at 40.7 s). Screenshots `~/dissidia/tt/exg/xgauge_montage.png` (18 / 30 / 40 / 60 s), `x7_shots/`. Regression
  `tagteam_test.py --baseline` PASS (`~/dissidia/tt/exg/reg2`).
- **Not done / not verified:** a natural EX Burst by an extra (none happened in the runs); retail orbs for extras (approximation above); assist gauges that fill
  (needs an assist actor for members); x5 once showed the enemy extra's EX set to 10000 back at 0 a second later (not reproduced in x6 / x7, cause unknown);
  multiplayer lock-step not run; nothing on the desktop / a device.

## "Cecil and Terra stopped moving" (desktop 19 Nov, desk_1119_stopped.log): the first pair of a chained chase kept the chase's speed factor (tree ttcam; host-only)
- **What the log shows.** Terra (extraP, CPU partner) started a move every 1-2 s until 47.85 s, then none for 13 s; Cecil (slotC) none from 44.98 to 51.5 s. Both were
  the pair of the chase that started at 45.62 s (Cecil chases Terra, Terra in scripts 700 / 701 / 702); 0.26 s later Tifa (extraE) started a **chained chase** on the
  human (slotH) on the same controller (ctl +28 / +32 rewritten). Our recovery (`chase_interrupt_step`) then gave Cecil's and Terra's lock blocks back (+281 off,
  +900 0x6000 off), but nothing else. The extras' gauge code (xgauge_step) is NOT involved: Cecil is a slot fighter (no copies), and the stuck pair is exactly the chase pair.
- **Cause (read in the generated code).** The chase start `FUN_08AB6348` sets on BOTH fighters actor +1457 (0x5B1) bit 0x80 and +900 0x2000 / 0x4000; retail's end
  `FUN_08AB564C` (only for the pair in ctl +28 / +32, i.e. the NEW pair of a chained start) clears, per fighter: lock block (`FUN_08B3AF54`), +900 bit 0x8000 and
  0x2000 / 0x4000, **+1336 = 0**, **+1457 bit 0x80**, and calls **`FUN_08B34CB0(actor, 0, f12 = 1.0)`**, which writes speed factor 0 (actor +0x1250 + 4k, k = 0..5;
  the product of the six is applied through vtable +424). The first pair kept all of that: a fighter left with the in-chase bit stands still (its AI starts no move).
- **Fix (`chase_interrupt_step` recovery, `PSPRECOMP_TAGTEAM_NOCHASEFULLREC=1` = old).** A fighter that was in a chase and is no longer in the running one is recovered
  when its lock block still has +281 OR its +1457 bit 0x80 is still set, and gets the rest of retail's per-fighter end: +1457 &= 0x7F, +900 &= ~0x8000, +1336 = 0,
  `FUN_08B34CB0(actor, 0, 1.0)`. Log `[CHASE]   chase state of X cleared: +1457 .. +900 .. +1336 .. speed factor 0 (+0x1250) v -> 1`. Battle state only (lock-step safe).
- **Several chases at once (issue #227).** Every pair gets its own chase controller: retail's plus two of ours (block 0x0B810000), so all six fighters of a 3v3 or a Free-for-all can be in a chase
  (three at once) and no start is refused. Each chase has its own slow motion, prompts and camera; a viewer outside them keeps the normal camera and speed. A fighter pulled from one chase into another
  ends the first one the retail way (`FUN_08AB54E4`), and its partner is free at once. "Chase slow: Everyone (retail)" gives everyone the slowest of the speeds. The shared speed channel holds the slowest of all three chases (`PSPRECOMP_TAGTEAM_CHASE3RATE_OLD=1`: of the first two only, the third lost its slow motion). `PSPRECOMP_TAGTEAM_CHASE2_OLD=1` = one
  controller, a second chase is refused (`[CHASESTEAL]`); the recovery above stays for `PSPRECOMP_TAGTEAM_CHASESTEAL_OLD=1` and for leftovers. Details: battle-engine/camera-hud.md "Chase (wall rush) controller".
  - **Watching (knocked out for good):** while the watched fighter is in a chase, the viewer sees that fighter's own chase shot (his camera slot, view only; `[SPECCHASE]`), otherwise the follow view behind him. An extra driven by the CPU in single player has no camera slot: the follow view stays. `PSPRECOMP_TAGTEAM_SPECCHASE_OLD=1`: always the follow view. Check: `sp_chase_two_watch`.
- **Test aids.** `PSPRECOMP_TAGTEAM_FORCECHAIN=<s>`: at battle time s, while a chase runs, a second chase by two fighters outside it is started on the same controller
  (with `FORCECHASE=cpu FORCECHASE_AT=<s0>` for the first one). `PSPRECOMP_TAGTEAM_CHASECHK=1`: every 2 s each fighter's script, +1457 bit and speed factor 0.
- **Reproduced and fixed on the host** (headless GL, `sp_cpu_walk.txt`, Jecht + Terra (CPU partner) vs Lightning + Vaan, `FORCECHASE=cpu FORCECHASE_AT=20 FORCECHAIN=20.4
  CHASECHK=1`: Lightning chases Terra, 0.4 s later Jecht chases Vaan on the same controller; move starts (`[HOMING]`) between 20 and 45 s):
  | run | xgauge | recovery | Terra (extraP) | Lightning (slotC) |
  |---|---|---|---|---|
  | `~/dissidia/tt/exg/ch_old` | on | old | 20.1 21.8 23.0, then nothing until 39.8 (+1457 bit set, script 1) | none 20 -> 39.8 (script 800, bit set) |
  | `ch_old_noxg` | **off** (`NOXGAUGE=1`) | old | 20.9 22.4, then nothing until 45 | none 20 -> 45 |
  | `ch_fix` | on | new | 12 move starts (every 1-2 s) | 13 move starts |
  So the freeze needs no gauge code (it happens with `NOXGAUGE=1`); with the fix both keep fighting (`[CHASE]   chase state of ... cleared: +1457 80 ...` at 20.40 s,
  bits 0 afterwards in `[CHASECHK]`). The speed factor read 1.0 in these runs (the chase does not change factor 0 here; the bit is what stopped them).
  Regression `tagteam_test.py --baseline`: RESULT: PASS (`~/dissidia/tt/exg/reg_chase`). Not seen on the desktop / a device; a NATURAL chained chase was not reproduced on the host.
## Own assists for extras (19 Nov, tree ttfa; host-only, headless, nothing seen on a device)
User wish: "Partners should have assists." Every started extra (start-of-battle partners, the enemy's second fighter, call-ins) now has its own assist actor, its own assist
gauge that fills, and calls it (CPU extras on their own, human-driven extras through the same +0x5B6 bits). Switch: `PSPRECOMP_TAGTEAM_XASSIST=0` = the old behaviour (extras without
an assist); default ON. Code: `tagteam.cpp`, block "Own assists for extras" (`xas_*`, before `fix_assist`).
- **2nd / 3rd battle of one program run (21 Nov, user: "Jecht's cpu assist isn't working", Assists OFF):** `xas_frame`'s retry timer (`last_try[]`, a function-static, compared with
  the battle age) was never reset between battles. The age restarts at 0 each battle, so `age - last_try < 120` held until the new battle's age passed the stale value of the old one
  (the last try of battle 1: a few seconds after a plain spawn, minutes after a release / respawn cycle): no `xas_spawn` at all, no `[XAS]` line, and every call of the partner logged
  `has no assist actor ready (none): the round 7 attack` (the teleport + plain attack). Now `last_try` (and the new skip-log throttle) are reset per `g_battle_gen`. New log lines
  (`TAGTEAM_LOG`): `[XAS] extra X: xas_spawn skipped (no camera manager / no file manager / no retail assist manager seen yet)` and, every 5 s,
  `[XAS] t=..: extra X: xas_spawn skipped (dead / down / exb running / assist move off)`. Test aid: `PSPRECOMP_TTLOCK_FORCECALL` fires again in every battle (its done-set is per battle).
  Repro: the quick-battle walk + CROSS mash (rematches) with `TAGTEAM_ASSIST=0`, `FORCECALL=0:10`, `KOLIST=cpu:20,enemy2:21`: before, battle 2's assists came at 9.83 s instead of 7.83 s
  (stale timer 7.83 s from battle 1) and the call at 10.0 s found `(still loading)`; after, every battle: `got assist actor` at 7.83 s.
- **The actor** (`xas_spawn`, from `xas_frame` at the scene tick, extra standing, battle age > 4 s, retried every 2 s): mirrors `FUN_08888354` for one assist: alloc 0x12D0 (zeroed,
  ownership tracked like an extra's), `FUN_08A61C3C(mem, FUN_08872B48(0), row, side + 2)` with the camera slot `side + 2` hidden from the constructor (`camslot_hide`; the retail assist's lock
  block lives there), the 1912-byte init record (`FUN_088CB9E8 / 088CBA10 / 088CBA54`, level byte of the side record, `FUN_088BCA50 -> FUN_088BC17C`, costume), vtable +256 init, foe =
  the extra's foe, `LOCK_MODE(lb, 1, 0)`, target refresh, action 1, `CPU_MODE(mem, 3)`, brain level 0, vtable +352; `assist + 0x1108 = extra`, `extra + 0x1108 = assist` (set when ready).
  NOT written: `bs + 64 + 4k` (that is the slot fighter's retail assist). What the constructor registered is taken back one second later (camera slot word, camera manager
  words, the old lock block's words, as for an extra) and the retail pair table words (`REG_PAIR0/1`) are put back at once (`XASSIST_KEEPPAIR=1` keeps them). The assist gets a private
  controller object (copy of the side's shared entry) and a private copy of the assist manager.
  **Ready bit:** an assist never gets the slot fighters' `+0x5B0 & 0x10` (the retail assists do not have it either: `[XASCMP]`), so "ready" = one second after the constructor.
- **Which assist**: the member's own: the matchup record's +4186 / +4187 (single player, CPU members) else the character data `FUN_088BBD8C(char)` byte +35 (low 6 bits char, high 2 bits costume; no
  record cache in an ad-hoc / lock-step battle, so every machine picks alike); file id = `FUN_088FB934(char, costume, 1)`. Files already loaded are reused (FILE_FIND); otherwise, when the
  model pool has >= 3.2 MB and the effect pool a 1.5 MB hole, the assist files (`row +0` and `row +4`) are loaded (`LOAD_FILE_GROUP`, own staging heap, as `load_character`; an assist costs about
  0.7 MB model pool, 0.3 MB effect pool, 0.1 MB sound heap); a failed effect pack allocation releases them again. No room / no files: the slot's retail assist file (bs+2032+4k) is used
  (a second actor on those files, log `[retail assist file]`). `PSPRECOMP_TAGTEAM_XASSIST_LOAD=0` never loads (always reuse).
  **CPU fighters (22 Dec, user): a random assist.** Online the character data is this machine's save, and the records the CPU builder makes have no assist, so a CPU borrowed a slot's assist or had none.
  A CPU extra now draws one (`cpu_assist_pick`: a playable character who has an assist file and is not on the stage; the battle's rand() word as the seed, read only, so every copy draws the same) and
  keeps it all match (`g_cpu_assist`, in `ttser::all`). An offline CPU ally keeps the pick in the save; the CPU in a main slot keeps the one the game gives him; Assist Off still wins.
  `PSPRECOMP_TAGTEAM_CPUASSIST_OLD=1`: as before. The draw uses the match seed (0x09AFDE48); from the rand() word (`PSPRECOMP_TAGTEAM_CPUASSIST_RAND_OLD=1`) a late tag-in got different assists on two copies.
- **No assist to be had** (22 Dec): the spawn was tried again every 2 s all match, each try with 8 frames nobody predicts (`xas_due`), about one frame in 7. A fighter without a pick, with no slot assist file,
  is now asked once (again only when his character or the slots' files change; every 10 s when only the room was missing). `PSPRECOMP_TAGTEAM_XASNONE_OLD=1`: every 2 s. One assist is made per frame.
- **Assist manager**: per extra a 0x60-byte copy (`FUN_08B01558` init, byte +0 and the seed copied from retail's, seen by `actl_hook` = `FUN_08B031AC`'s argument). Every battle frame, from the
  extra's module step (right after `xgauge_step`, battle state only): `bs + 56 + 4k = extra`, the other slot word 0, `FUN_08B01924(copy)` (sets +0x12AC "may call"), `FUN_08B0165C(copy)` (request
  from the +0x5B6 bits -> `FUN_08B031AC` plays the call), the words restored. k = the slot index of the extra's slot fighter. The manager reads its master from `*(0x089D6A10) + 56 + 4k`
  and the assist from `master + 0x1108`, nothing else, so that is all the swap needs.
- **Gauge**: the extras' assist machine copies (`xgauge_step`) already existed; the gate `FUN_08AEDA5C` passes now (`+0x1108 != 0`): the gauge (status +0x1C) fills from the extra's moves and from
  its assist's hits, 5000 / 10000 for call kinds 1 / 2; the HUD chevrons on the small panels show it as before.
- **Hits**: pass 2 of the extra's module step (`afd424_hook`, mode 8): the module copy walks [extra, assist]; when the assist's `+0x380 & 0x200` is set (or `hitreg_hook` recorded a hit by it) the
  step runs for the assist alone (the extra's own flag hidden, `+0x1108` kept, assist foe = the fighter it hit, `g_xstep_att` = the assist), so damage / BRV / break / EX orbs / friendly fire go
  through the extra's damage handler copy. `assist_aim_follow` also covers the extras' assists (the master's lock target, else its foe).
- **Off**: `assist_off_now()` (Assist On/Off option, `PSPRECOMP_TAGTEAM_ASSIST=0/1`) releases and never makes the assists: extras have no assist then, their gauge gate stays shut.
- **Release** (`xas_release`): when the extra's body holds another member, when the extra is down for one second, or Off: `extra + 0x1108 = 0`, the constructor undo words (if not ready), `FIGHTER_DTOR(assist, 0)`
  (tag teardown logic skipped), the actor block (with the controller copy and manager copy, in `g_leak_watch`) is freed two seconds later, the assist files this code loaded are released five seconds
  after the last assist on them is gone. A battle teardown: retail destroys the actors (they are in the actor list), `g_leak_watch` frees our blocks, the files go to the leftover list. `char_census`
  skips assist actors (their master counts) and the fighter list walks allow 48 entries (was 16).
- **Debug**: `XASSISTLOG=1` (`[XASLOG]`: call block words, assist script, may-call, gauges, +5B6), `XASSIST_DIFF=1` (`[XASDIFF]` globals changed by the constructor), `XASSIST_CMP=1` (`[XASCMP]` words of
  the assist vs the retail assist), `XASSIST_WATCH=1`, `[XAS]` / `[XASDMG]` lines always with `TAGTEAM_LOG`. Test aid: `GAUGESET=extraP:14:-1:10000,extraE:14:-1:10000`.
- **Results** (host, headless GL, `sp_cpu_walk.txt`, 2 extras, `~/dissidia/tt/exg/fa`, runner `fa_run.sh`):
  - `a9` (final build, `GAUGESET=extraP:14:-1:10000,extraE:30..31:-1:10000`): both extras got an assist actor at 7.8 s (enemy extra Vaan: its own assist, loaded now, char 26; partner Terra: no own assist
    record, retail assist file 1280), ready at 8.8 s; the **CPU partner called its assist at 14.4 s** (script 240 -> 101 -> attack) and **the assist hit the enemy extra** (13 `[XASDMG]` lines "booked a hit on extraE"),
    the **enemy extra called at 32.6 s** and its assist hit the human's slot fighter; assist gauge 10000 -> 0 at the call, then filled again from the assist's hits (150, 300, ...). Screenshots
    `evidence/partner_assist_call_15s.png`, `evidence/partner_assist_banner_tornado.png` (the retail ASSIST bar + spell banner of an extra's call). `a5` / `a6` the same on earlier builds.
  - `a7` (no GAUGESET, 100 s): the gauge fills naturally (enemy extra 0 -> 4034 by 78 s; drops when hit, as retail); no natural call in 100 s (needs 5000).
  - `a8` (`ASSIST=0`): no assist actor made for any extra (0 `[XAS] got` lines). 
  - `c1` (`party_battle_walk.txt`, `seq10.env`, five call-ins in 226 s): assists made / released with each body (`its master is down` after 1 s, actor block + controller + manager copy freed, own assist files released
    5 s after the last assist on them), 17 `[MEMSUM]` lines, **no FAILED allocation**; model pool 8.4-12.1 of 15.9 MB, effect pool free 3.0-5.3 MB, sound heap free 1.1-2.5 MB through the run.
  - Regression `tagteam_test.py --baseline` PASS in a new out dir (`~/dissidia/tt/exg/fa/reg2`, final build).
- **Not verified**: a human-driven extra's own call (R+Circle / R+Square on its pad stream: same bits, same manager copy, but no headless pad drove an extra), a lock-step run with a peer (everything reads game
  state only; the choice of assist avoids the single-player record cache in a session; the memory-based load decision is the same on machines with the same heap state), voices of the assist call line
  (no voice banks loaded for the assist characters), an extra's assist during an EX Burst / chase, an assist standing idle off screen at (0, 0, 0) (it does not appear on screenshots), the second
  assist call on one gauge while the first is still out (the manager copy refuses it like retail's), and 3+ simultaneous call-in assists in memory-tight situations (the fallback is the retail assist file).

## Owner records: every member's character record in a lock-step battle comes from his owner's save (20 Nov, tree ttfa; host-only, two headless copies on one host)
**Problem.** `record_for` (call-in / rebuild of a party member) took the member's record from the LOCAL save (0x778-byte records at `0x08BAFC90`), so two real players, whose saves differ,
built different fighters at the first call-in (keep1: level 58 on A, 57 on B -> HP differs -> desync).
**Retail path followed (checked with `PSPRECOMP_NET_TRACE=1`, a temporary full dump of the PTP messages, and a RAM dump of both copies).** Retail Communications Mode already sends every
registered member's data before the battle: in the lobby each player sends the host one block of **5448 bytes per registered row** (PTP port 0x64, `recv sock=4 n=5448`; the first 0x778 bytes are
the character record taken from the player's OWN save: id, level, loadout sets, ability list; the rest is the 0x1060 side record's tail / friend card), and the host answers everybody with ONE table
of **56284 bytes** (20480 + 20480 + 15324). The game keeps it at `[0x089D7F38]` (same address on A and B in the runs, 0x09B18E50): header 0x70C bytes (the party commands, 5 x 348), then **10 blocks
of 5448 bytes, party A rows 0-4, then party B rows 5-9, in the order column's order**. Verified: block bytes `[0, 0x778)` equal the owner's save record (and the REC_BASE side record's first 0x778 bytes);
the tables on A and B are byte-identical. Nothing of our own is sent: no new message, no version, nothing for an older build to miss (an older build does not run the tag battle anyway).
**Change** (tagteam.cpp, "Owner records"): at the battle setup (`orec_begin_battle`) the table is validated (header word 1, block id / level / the id byte at +0x3FB) and the 0x778-byte record of
every filled block is copied per side (`[TTREC] the lobby's party data table at ...: N member record(s) (side/char:level#hash)`; the hash is the same on both machines). `record_for` takes the
member's record from there for his side (`owner_record`), then keeps filling the tail from the side record as before; log `character record for char N: the owner's save record (side S, level L, hash H)`.
No table / member not in it -> the old behaviour with `[TTREC] ... records come from this machine's save` / `NO owner record, falling back`. Single player (`comms_battle()` false) and
`PSPRECOMP_TTREC_OFF=1` are unchanged. Test aids: `PSPRECOMP_TTREC_TESTLEVEL=<nick>:<char>:<level>,...` sets a level in THIS machine's save record while in the group lobby (before the exchange,
`orec_test_level` in `mp_sync_mode`; nick = `PSPRECOMP_ADHOC_NICK`: a real different save, save.bin itself is encrypted); `PSPRECOMP_TTNET_LOWHP` now takes a list `slot:frame,slot:frame,...`.
**Other record readers.** Battle-start partners and call-ins both go through `record_for` -> covered. CPU rows (`make_comms_cpu_record`, retail's CPU builder FUN_088FA2AC with a fixed seed): the record does
NOT depend on any save (test: local level of Yuna 80 on A / 60 on B, the `[MATCHUP]` hashes are equal on both machines, level 100 = the group struct's lead level), so nothing to carry. The matchup path
(`make_matchup_record`) and `make_sp_cpu_record` are single player only (`comms_battle()` returns early). `save_level_of` (tally rows of members who never fought) still reads the local save: display
only, after the decision. **Assists** do not read the save: the own-assist code takes the character data table `FUN_088BBD8C(char)` byte +35 (assist character) and the level byte of the side record
(the record of the fighter standing in that slot, which now comes from the owner); retail's assists are built from the assist file the same way.
**Tests** (rig `~/dissidia/tt/ttfa_mp`, `runall.sh` / new `runall4.sh` = B's second row Yuna stays a player's row; saves made different with TESTLEVEL A:30:70 B:30:59 A:28:80 B:28:60):
- r1 (no KOs, 313 s, 314 `[TTSYNC]` lines to frame 9390): tables identical on A / B (Vaan L70 = A's, Yuna(B) L60 = B's), all `[TTSYNC]` hashes equal.
- r3 (`runall4`, LOWHP 0:800 1:900 ...): B's Laguna KO'd at 30.0 s, call-in of Yuna (B's row): **both machines** `character record for char 28: the owner's save record (side 1, level 60, hash C6ECF48F)`
  (A's own save had Yuna at 80: the old code would have used it); `[TTSYNC]` equal from frame 0 through 1050 (the call-in is at frame ~900).
- r5: A's Vaan call-in `owner's save record (side 0, level 70, hash D557730B)` (A's table value; B's local Vaan was 59).
- r7 (LOWHP 0:2000 0:3200, no KO resulted): 187 `[TTSYNC]` lines equal to frame 5490 with different local saves, then the normal decision at 170 s.
- Not clean: in r2 / r3 / r5 the first battle ENDS by the decision about 5 s after the first slot rebuild and the two machines end it with a mirrored KO (A: own Yuna "KO'd" with full HP, B: Laguna), hashes
  differ from there. The same happens with `PSPRECOMP_TTREC_OFF=1` and equal saves (r6), so it is the known finish step (see the KOLIST finding above), not the records; but it prevented a second call-in per side
  in these runs and B never logged A's Vaan call-in.
**Not verified:** two player-row call-ins per side in one battle (the roster has one player-row call-in per side), Vaan's call-in on BOTH machines of one battle, the second round of a tournament (the
round-2 table of A and B differed in r5: the retail per-round exchange is not decoded), real LAN / relay, anything on a device.
SP regression: `tagteam_test.py --baseline` RESULT: PASS (`/tmp/ttfa_reg/o1`).

## Lock-step end of battle: results screen and peer loss (20 Nov, tree ttfa; host-only, headless copies on one host)
**Bug.** In every multiplayer tag battle (4 humans 2v2, clean network too) the battle never reached the results screen: after the decision the
winners froze on the "VICTORY!" frame logging `[TTLOCK] frame N: still waiting for <MAC>'s input`, while the losers ran the finish and sat on
the retail "Hold: Cancel wireless" wait screen, which needs the winners' end-of-battle exchange. Circular wait: `dispatch_hook`
(`runtime/tagteam_net.cpp`) waited for the losers' lock-step words, but the losers had already left the lock-step (the finish differs per machine).
**Fix.**
- **Decision stand-down.** `dissidia_tagteam_decided()` (tagteam.cpp, `g_decided`, set by the tag logic from lock-step state at the same frame on every
  machine) is checked first in `dispatch_hook`. Once decided, the hook no longer samples, sends or waits: every stream's pad gets an empty word,
  the lock-step frame counter runs on, the hook returns 0 (`[TTLOCK] frame N: the battle is decided, the lock-step stands down`). Retail's own finish
  and end-of-battle exchange then run on every machine. Before the decision nothing changed (same words, same waits, same desync check).
- **Peer loss before the decision.** The wait records its wall-clock start. A needed driver that sends nothing for `PSPRECOMP_TTLOCK_TIMEOUT` seconds
  (default 10, 0 = wait forever) is treated like the pad link treats a lost fighter (`comm_battle.cpp` `quit()`): `psp_net_notice("link_end")`
  ("Online: nothing from another player for N s. The battle ends."), the net object's quit flag (+16 bit 4) and quit frame (+12) are set and the
  dispatcher returns 3, which is retail's own leave path (back to the room screen); the log line is
  `[TTLOCK] frame N: nothing from <MAC> for N s: the peer has left, this machine leaves the battle`. Our hook is skipped for an object whose quit
  flag is set. Short stalls are waited out. Note retail's adhoc layer declares a silent peer lost after ~4 s on its own (`[NET] Network: lost C
  (nothing received for 4 s)`, group left, room screen), so in practice that fires first; the timeout covers a peer that is alive on the adhoc layer
  but silent in the lock-step (e.g. a stuck game thread).
**Verified (host, headless, offscreen).**
- 4 players, clean network, KO list battle (decision at frame 1800): all four log the stand-down at the same frame, no `still waiting`; all four screens
  show the Tournament round result (winners VICTORY, losers DEFEATED, both with "Hold: Cancel wireless" as before); Cross x3 on all four -> all four back
  at Player Select; replaying the setup -> the next round ("Round 1", new tournament battle) started on all four.
- 4 players, 150 ms lag: same (decision at frame 1840), results -> Player Select on all four, 0 `still waiting`.
- 2 players (ttfa_mp rig, decision at frame 2107): both machines stand down; VICTORY / DEFEATED result screen, Cross -> Player Select on both.
- Killed peer (SIGKILL C mid-battle, default timeout): A, B, D all left the battle ~4 s later through retail's adhoc loss path (room screen, none
  frozen). SIGSTOP of C for 2 s: waited out, no leave. With `PSPRECOMP_TTLOCK_TIMEOUT=2` and C stopped 3.3 s: A, B, D log our timeout line at the same
  frame (514) and are on the room screen.
**Not verified:** the Internet relay; human-driven extras (tree ttx) being the silent peer; the next *tag* battle after the results (the replayed setup
started a battle but with the default Onion Knight rows, not the tag parties); a peer that is silent only on the lock-step channel with the adhoc layer
healthy beyond the 2 s timeout run above (simulated by the short timeout only).
### Partner HP-hit pulse and natural-break burst on the big panel: fixed (20 Nov, tree ttcam; host-only, window shots, nothing seen on a device)
- **The pulse is not a popup-pool object.** The "ghost" over the side's BRV number is the HP-damage pulse: the HP damage step `FUN_08AEFF40` calls
  `FUN_089DD8E4(hud mgr)` (= hud+24) and `FUN_089E358C(hud+24, side, damage, ...)` (its only caller, ra `08AEFFC8`), which starts the number pulse (`089E3B60` ->
  `089E3DB0..` per-side element). Found with `PSPRECOMP_FIRSTCALL` phases around the spawn frame (the earlier window started after it), then `CALLLOG` of the new
  HUD-range functions: `089DD8E4 a2 00000BB8 ra 08AEFFB0` / `089E358C a1 1 a2 0BB8 ra 08AEFFC8` at the hit. `a1` is the VICTIM's side (s3 = victim, s0 = the booked
  attacker = the victim's slot foe), so the attacker is not in the call: it is `g_xstep_att` (set while an extra's / its assist's damage step runs), else s0.
  The earlier lead (`FUN_08B15D70` -> `FUN_0888ACE4`, the slot fighter's record list +1520) is the ability-activation messages ("EXP to HP activated!", top left):
  dropping all of them left the pulse unchanged.
- **Fix `hpghost_hook` (089E358C)**: when the real attacker is an extra (or an extra's own assist, `g_xas`) that is not its side's panel fighter, the call is dropped
  (`[HUDBREAK] ... HP damage N pulse of extraP kept off the big panel (slotH)`). The slot fighter's own HP hits (and a retail assist's) are untouched; the lock-on case
  (the panel shows that extra) goes through. Not shown on the partner's own panel (nowhere).
- **Natural break of a partner still played the burst + "BREAK" on the player's number** (host repro `_HPMATRIX=10000 _HPM_VBRV=5 _HPM_PAIRS=7` = extraE breaks extraP
  with a BRV attack; shots: burst + shards at +0.7 s, then a steady red "BREAK" in place of 1291 for the whole break, although every existing drop fired; the forced
  `XHSTATE` break did not show it). Source: the break sub-object's state table (overlay data, `08ADF60C / 08ADF614 / 08ADFE7C / 08ADF81C`, a0 = state record,
  a1 = the sub at handler+680): `08ADFE7C` / `08ADF81C` play the sub's copied UI elements (+72..+84, the SLOT's "BREAK" elements) through `FUN_088D9F5C(element, anim, 1)`,
  call `FUN_08889F28(side, 0)` and spawn the 2D shards at the panel (`FUN_08AEAF84` params + `FUN_08AEB044`). Skipping the states themselves is wrong (they time the
  break: the copy stayed in state 3 for 5 s instead of 1.2 s), so `brkst_hook<0..3>` run them with a thread-local mute (`g_brkst_mute` = the extra, `brkword_foreign_extra`
  rule) and `elanim_hook` (088D9F5C), `sidef28_hook` (08889F28), `shards_hook` (08AEB044) drop their calls while muted. Break timing unchanged (3 -> 4 at +1.2 s, 4 -> 0
  at +5.5 s as before). Log `[HUDBREAK] ... break word animation (anim 1, ra 08ADFF18) of extraP's break kept off the big panel` (rate limited).
- **The word "BREAK" stayed on the panel after a broken slot fighter was KO'd** (27 Dec, user): the next member takes the slot with normal Bravery, so retail never plays the
  word's closing animation. `break_word_reconcile` closes it when the slot's fighter is not broken. `PSPRECOMP_TAGTEAM_PANELBREAK_STUCK_OLD=1` = old, check `sp_brkword_ko`.
- **Stage Bravery number:** the pool is `*0x08AE7CA0 + 8`, the number between the HP bars is the HUD's own copy (`g_hud + 204`, value at `+4`), which only breaks on the big panels reset. With extra fighters `stage_brv_sync`
  sets it to the pool after 30 updates of difference (log `[STAGEBRV]`, `PSPRECOMP_TAGTEAM_STAGEBRV_OLD=1`: not). Test: `sp_ffa_stagebrv`.
- **Six fighters, NEXT cards:** more than three cards on a side go into a second column, with two faces each (`reserve` in `tagteam_hud.cpp`).
  `PSPRECOMP_TAGTEAM_PANELBREAK_ANY=1`: old for all of these.
- **Verified (host, window shots, crops in /tmp/ttg/*_m{L,R}.png)**: partner HP attack on slotC (`_HPMATRIX=10089 _HPM_NODOWN=1 _HPM_SWEEP=2`): no pulse on the player's
  1291 (fA; before: "3000" pulsing three times, p1); the human's own HP attack (`_SWEEP=0`, fB): the retail pulse "3000" on his own number, unchanged. Enemy partner (Terra,
  `_ENEMY2_CHAR=11 _SWEEP=7`): with `PANELBREAK_ANY=1` the "3004" pulse is on Lightning's 1065 (fC0), with the fix nothing (fC). Partner natural break (b7a): the player's
  1291 stays, no burst, no shards, no word for the whole break; the human's natural break (`_PAIRS=5`, bB): retail burst + "BREAK" + refilling number unchanged; forced
  breaks `XHSTATE=partner:9:3` / `enemy2:9:3` (xP / xE): both big panels clean. Regression `tagteam_test.py --baseline`: PASS (/tmp/ttg/reg1).
- **Not verified / open**: the enemy partner's NATURAL break (pair 3: the attack missed in 4 tries; same code path by side); the enemy SLOT fighter's own HP pulse
  (no Lightning HP-attack id found for the harness; logic is side-agnostic); anything on a device. The "Bravery Break!" banner (top centre) still plays for a partner's
  break (not on a panel; left as is). In the `_HPMATRIX=10000` runs without `_HPM_NODOWN` the tag HUD small panels were not drawn at all (harness g_down state; not looked at).
- **Debug (new)**: `PSPRECOMP_TAGTEAM_VALSCAN=<t0>:<t1>:<value>[:<k>]`: guest words (u32 / f32 / u16) equal to value at battle age t1 that were not at t0, annotated with the
  fighter / status / hud / handler-copy offset, and arms MEM_WATCH on the k-th. `HUDCALLLOG` also logs `hpghost` and `side28`.

## Break screenshots (20 Nov, tree ttcam; test builds; host-verified)
`tagteam_breakshot.cpp`: default ON in tag battles (`PSPRECOMP_TAGTEAM_BREAKSHOT=0` off). `breakshot_poll` (tagteam.cpp, every game frame) watches the damage handler
state of every fighter: the slot fighters (`g_hstate_pairs` / `g_slot_hdl`, vtable `08AE7B50`, owner +16) and the extras' handler copies (`g_extra_hdl`). Entering a break
(state 3, or 4 when 3 was skipped) of anybody, and an extra entering state 1 (BRV 0 after its own HP attack), schedule three shots: at the event, +0.5 s, +1.5 s (battle
age). The game thread only queues; a worker thread calls `ge_draw_capture_window` (the debug socket 'V' service: the whole window incl. the HUD layers, read on the
render thread at its next present, written there as TGA), converts it to PNG (zlib, RGB) and deletes the TGA. Files `<game dir>/breakshots/<battle#>_<age s>_<role>_<char>_<kind>_<n>.png`
(game dir = the parent of ms0, i.e. `/sdcard/Android/media/org.psprecomp.game/game/` on Android), kind `break` / `brv0`, n 0..2. Log `[BREAKSHOT] t=9.43 extraP char 11 break: 3 shots scheduled (3 of 60 this run)`,
then `[BREAKSHOT] t=9.93 extraP 11 break #1 -> <path> (<bytes> bytes)`. At most 60 shots per run; a shot is skipped while the window is minimised / hidden
(`SDL_WINDOW_MINIMIZED | HIDDEN`), and when the capture service is busy (another capture pending) or no frame comes within 3 s. Cost: the render thread writes the
full-size TGA once per shot (on a phone a 2400x1080 window is ~10 MB written in the present: expect a frame hitch per shot).
- **Verified (host, 480x272 window)**: a partner break (b7a: `1_0009.43_extraP_11_break_{0,1,2}.png`, 185-204 KB), the human's break (bB: `slotH_15_break`, 199-232 KB),
  the partner's BRV 0 after its HP attack (fA: `extraP_11_brv0`, 192-208 KB), the forced enemy partner break (xE: `extraE_31_break`). Content: the full window with both big
  panels and the "Bravery Break!" banner. Not run on a device (file size there scales with the window: roughly 1-3 MB per PNG at phone resolutions, untested).
## Multiplayer: the host's roster (21 Nov; issue #2 of the multiplayer list, and #6)
**Problem** (run t6 above, item 4: 60 ms lag + 15 ms jitter). Every machine took its own player list (`g_snap`: each player's party, rows, own rows,
CPU rows and settings, the host's fighters-per-side byte) at its own battle setup from the beacons it had then. Beacons go out every 0.5 s over UDP and can
be lost, and the setup runs at a different moment on every machine, so the lists differed per machine: different player counts, a row owned by a
different player, and a partner human-driven on one machine only. That split the battle at frame 235.
**Change.** The host's list decides:
- The host (retail `GB_MEMBER` = 0) sends its `g_snap` on side channel 3 ('TR': version, rule flags, then 33 bytes per player). It sends it every 6th
  lock-step call to each member that has not answered.
- A member takes the first copy, replaces its own list with it (marking `local` by MAC), and answers every copy with 'TA'.
- A member delivers no lock-step frame before the roster is here (`[TTLOCK] frame 0: waiting for the host's roster`). The start-of-battle planning
  (partners, drivers) also waits for it, so every decision of the battle uses the same list on every machine.
- A member that gets no roster within `PSPRECOMP_TTLOCK_TIMEOUT` (10 s) leaves the battle, like a peer that stopped sending.
- Logged: `[TTCPU] roster from the host (...): the same as this machine's` or `DIFFERS ...`, plus both lists.
**Host's rules (#6).** The roster's flags byte carries the host's rules: bit 0 = assists on (the setup screen's Assist setting, or
`PSPRECOMP_TAGTEAM_ASSIST`), bit 1 = EX Burst rule `fight` (`PSPRECOMP_TAGTEAM_EXBURST`).
- Online `assist_off_now()` and `exb_rule_fight()` use the host's value. Before this, Assist Off was always off online, and the burst rule was each
  machine's own env value.
- `PSPRECOMP_TAGTEAM_MP_ASSISTOFF=0` keeps assists on online, as before.
- `PSPRECOMP_TAGTEAM_LOCALROSTER=1` restores the old per-machine list (no roster, no waiting).
**Test aid.** `PSPRECOMP_TAGTEAM_TEST_STALESNAP=1` on a member: its own list leaves out the other players, as if their beacons were lost.
**Test tool.** `mp_test.py --slack <s>` adds seconds at the lobby steps. Under lag, B's party press came before its party screen and both players
ended up in Party A.
**Evidence** (2 copies, LAN, `PSPRECOMP_TAGTEAM=1`, `LAG_MS=60 JITTER_MS=15`, `--slack 6`, B with `TEST_STALESNAP=1`, runs `~/dissidia/mpdbg3`):
- B logged `DIFFERS from this machine's, the host's is used` (its own list: 1 player; the host's: 2).
- Both machines built the same side orders, and the host saw B's answer at frame 3.
- `[NETSYNC]` compared 1786 frames with 0 mismatched; the `[TTSYNC]` hash at frame 1500 was equal on A and B.
- Control, the old per-machine list (same run with `PSPRECOMP_TAGTEAM_LOCALROSTER=1`, `~/dissidia/mpctl`): B built side 0 order `*31/p-1` and side 1 `*31/p0` against A's `*31/p0` / `*31/p1` (owners differ). In a 1 v 1 that changes no driver, so positions stayed equal; with partner rows it is the t6 split.
- Clean network, no test aid (`~/dissidia/mpdbg2`): B waited at frame 0 and logged `the same as this machine's`.
- A plain online battle without the tag team (`~/dissidia/mp3`): 2700 frames, all checks agreed (no change on that path).
**Not verified:**
- 3 or more players, or partner rows: the 2-copy walk registers one character per player, so no extra is made.
- Assist Off in a lock-step battle with partners (the rule is now shared, but no online run with partners was made).
- Internet / relay mode.
- A member that joins the lock-step more than ~17 s after the host: input ring of 512 frames.


## Accessories per fighter: audit, no defect found on the host (21 Nov, tree ttlock; host-only, headless)
RP6 report: "accessories are not working correctly, it's just applying the accessories from the first original players; it needs to be per player".
- **Where retail reads them.** Every battle-overlay reader of the equipment set / accessory slots goes through the fighter's OWN record copy, not the side
  record: `FUN_08835468` (called by the fighter's init `FUN_08B2EAC0(actor, record, buf)`, not by the constructor) allocates a 0x778-byte copy of the record it is
  given and stores it at **actor +0x30C** (780), then builds the ability block (0x634 bytes, **actor +0x310**; bit n of the words at +8 = ability / accessory effect n,
  tested by `FUN_088BD640` / `FUN_088BF4CC(FUN_08835778(actor), id)`) from it. The set code reads `*(actor + 780) + 16 + 0xC6 * *(+0x773)` (`FUN_08B33B08/6C/D4`,
  `FUN_08B0AD88`, `FUN_08AF1DFC`, `FUN_08AF23B4`, `FUN_08B08C14`); the 31 other battle functions with the side-record literal (`0x09B00000 - 18272`) never read
  the current set (`+0x773`) or the slot count (`+0x775`). The constructor itself leaves `+0x30C`, `+0x310` and the status block (`+0x52C`) at 0.
- **What the tag code gives each fighter.** `spawn_fighter` (partners) and `rebuild_begin` (KO rebuilds, call-ins) run the constructor with the side record and the init with
  `record_for(...)`: the member's own save record (single player), the matchup / CPU-builder record (CPU rows), the owner's table record (Communications Mode).
  So the fighter's `+0x30C` copy, ability block and HP / stats come from the member.
- **Log** (`PSPRECOMP_TAGTEAM_LOG=1 PSPRECOMP_TAGTEAM_ACCLOG=1`; `=2` adds the status block): `[ACC] <stage> actor A side S: own-save=SAME|DIFF|NOSAVE actor rec ... char C Lv set N nacc K acc[10 ids] ... | side-record ...`
  after the constructor and after the init of every extra / rebuild and for every fighter at hframe 200 / 900 / 2400; `[ACCABIL]` = the ability block pointer and its bitset.
  `PSPRECOMP_TAGTEAM_ACCTEST=ctor|init|both` clears the accessory slots of the record handed to that stage (test aid).
- **Evidence** (party walk, `SP_PARTNER=1`, `KOLIST=human:12,partner:25,human:40`, `~/dissidia/tt/acc3`, `acct1`): slot Jecht (char 20) acc `0 1 2 218 64 65 77 79 62 204`; call-in char 15 `204 218 0` (nacc 3), then
  char 6 `1 8 0 2 204 78 79 218 64 77`, then char 11 (set 2) `78 79 28 160 3 204 218 26 47 82`, partner char 11 the same from its own record; every one `own-save=SAME`, every
  ability block distinct (e.g. bits word 0: 00004002 for 15 and 20, 00000002 for 6 and 11). Effect on stats: max HP (status +0xC) of the rebuilt char 15 = 0x2674 with its accessories, 0x25AC
  with `ACCTEST=init` (accessories cleared in the init's record), unchanged (0x2674) with `ACCTEST=ctor` (the constructor's record plays no part); char 6: 0x2673 / 0x25AB / 0x2673.
  The CPU enemy partner (char 30) has the builder's set for its matchup node (`own-save=DIFF` by design: retail's CPU builder makes it), not the side CPU's.
- **Result: the reported symptom is not reproduced.** No code change to the character record / call-in / rebuild path was needed; the audit log and the test
  `tools/tagteam_acc_test.py --work $X --out DIR` (5 checks: partner + rebuilds own-save=SAME, per-member sets differ from the side record's) stay in.
- **Not verified / where the report could still come from.** Nothing seen on a device. (a) The pause-menu / HUD views of equipment, if they read the side record (the earlier
  note above says the HUD icons did not change; no HUD code reading the side record was found, but the pause-menu "Status" page was not traced). (b) `record_for`'s fall-back
  (`PSPRECOMP_TAGTEAM_NOSAVEREC`, a save whose first record is not character 1, a member with level 0 in the save) makes the record from the SIDE record: then the first member's accessories
  ARE used (`character record for char N made from the side record of char M` in the log); worth grepping the RP6 log for that line. (c) CPU party rows (player / CPU toggle) use
  retail's CPU builder, so their accessories are the builder's, not the save's. (d) Multiplayer owner records and the summonstone were not run for this audit.

## Parts over the fighters (marks)
Overhead bars and panels (styles 1 and 2), damage numbers, the eyes over the enemies who lock on to you, your chevron, the entrance effect and
Training's spheres and lamps belong to a point of the scene. They are painted once, at a fixed place of the canvas, between `begin_mark()` and `end_mark()` of
the layer (menu_layer.h). The mark (`GeLayerMark`, psp_ge_draw.h) says which point it is: in this game frame and in the one before (`tagteam_hud_mark`).
- The renderer puts the part where the point is in every picture it shows, with that picture's own camera and moment between the game frames. So it stays
  on the fighter at every frame rate, and a part that only moves is not painted again.
- A layer frame carries its game frame's number (`frame_gen`, `dissidia_frame_gen()`) and waits for that frame's first picture: bars and numbers change
  together with the scene, not up to two game frames before it.
- The place is worked out for the shape of the picture shown (`ge_draw_project`): widescreen, ultrawide and tall windows, `keep` and `show` count from the
  edges of the whole picture.
- A fighter who jumps (more than 3 m in a game frame that is no flight, `tagteam_hud_jumped`) is not blended, like the scene.
- Many small parts that change in every frame are one sprite between `begin_group()` and `end_group()` (the entrance effect).
- `PSPRECOMP_TAGTEAM_LOCKIND_DBG=1`: a green cross on every enemy who locks on to you. `PSPRECOMP_TAGTEAM_HUDSMOOTH_OLD=1` and `PSPRECOMP_MENUGPU_OLD=1`:
  painted in place, for the camera of the last picture. Style 3 is made of the game's own panels and follows the game's frames.

## Overhead HUD: three styles (21 Nov; Settings > Debug)
Three Debug rows, one style at a time (turning one on turns the others off); `PSPRECOMP_TAGTEAM_OVERHEAD=1|2|3` starts with one on. With any of them on,
the small side panels are not drawn (user: "if the overhead hud is toggled on, no need for this one").
- **The side panels** (every fighter who is not on a big retail panel; `panel`, tagteam_hud.cpp; look after Dissidia NT, 25 Dec, user with a picture; the retail panels stay as they are):
  a white blade line; the eyes fading into the dark; the fighter's own number (online: the player's friend card icon) at the outer end; slanted Bravery (purple = lethal, red = 0 / break);
  a thin HP line filled from the left (blue your side, red the others); at its inner end a round badge with the number / icon of the fighter he is LOCKED ON TO (blue = you or your side; an icon has a ring in that colour).
  Under the line: HP, EX (gold full, magenta EX Mode), assist. Kept: shake, red hit flash, damage numbers, HP trail, low HP glow, lethal glow, BREAK with shards, KO, summon orb, tag cooldown ring.
  Numbers (`stage_num`, tagteam.cpp): you 1, your side, then the foes, fixed for the battle; one who comes in for a fallen one gets his number (FFA / Teams: the P number).
  `PSPRECOMP_TAGTEAM_PANEL_OLD=1` = the boxes from before. Checks `sp_panel_numbers`, `mp_hud_sprites` (1.9 new sprites a frame in a 3 vs 3, 2.3 before).
- **Overhead HP Bars** (1): an HP bar over each enemy with its Bravery; the lock target's is larger, its badge with a white rim. Look after Dissidia NT, 25 Dec (user, with a
  picture): a thin red HP line that thins out where the HP is gone, a round badge with the player's friend card icon (a CPU, or a player without a card: a number, as on the side panels), slanted,
  staggered serif Bravery numerals above (red = 0), below it the player's nickname online, a CPU's character; the HP just lost stays pale for 0.5 s (`overhead_hp`,
  tagteam_hud.cpp; `overhead_who`, tagteam.cpp, reads the seats without filling them). The bar hung DOWN from a point 0.2 m over the head, so it covered a far fighter's head and cut into the lock ring. Now its bottom edge is 4 units
  over the head, and over the ring for the target (`overhead_place`); a close fighter whose head is above the picture keeps it at the top edge.
  `PSPRECOMP_TAGTEAM_OHBAR_LOW_OLD=1` = old place. Check `sp_overhead_choice`; the look must keep `mp_hud_sprites` (1.0 to 1.2 new sprites a frame).
  - 27 Dec: team mates have the bar too, in blue (`TagHudOverhead::ally`; `PSPRECOMP_TAGTEAM_OHALLY_OLD=1` = foes only). The top of a fighter is his highest bone, but a raised
    weapon counted (Laguna's gun: bar at 4.71 m); it now ends 0.35 m over the head bone (index at `[[actor + 0x394] + 0xBC]`, as FUN_08806A34 reads it): 2.23 m.
    `PSPRECOMP_TAGTEAM_TOPWEAPON_OLD=1` = old. Both are in `sp_overhead_choice`.
- **Target lines and mini map** (25 Dec, user: as in Dissidia NT; Settings > Display > HUD > Target Lines / Mini Map, both on by default; settings.ini `tagteam_minimap`).
  An arc runs to you from each enemy who is locked on to YOU: blue, red from the moment he starts an attack (`in_own_attack`: script 10000-19999 of his moveset running), blue again when it ends.
  Red means an attack is coming, not that it will hit. No line for your own lock or for the others (user, from NT footage), no arrow head. The mini map (top right, below the retail icons; the camera
  looks up; 26 m to the rim) has everybody's number / friend card icon, everybody's lock as a line (blue / red), your target's ring, the EX cores that are out (a pulsing blue diamond), and the stage's walls at your height
  (`ge_draw_stage_outline`: the camera collision's geometry cut at that height). Not on it: floor edges, heights. Hidden with Hide Tag Team UI and in the intro.
  Filled in `lockind_update` (tagteam.cpp), drawn in `lines_draw` / `minimap_draw` (tagteam_hud.cpp) as triangles of the menu layer (`MenuLayer::mesh`: no new GPU texture for a moving shape), over the
  scene with normal alpha. `PSPRECOMP_TAGTEAM_LOCKLINES_OLD=1` = the eye and arrow from before, `PSPRECOMP_TAGTEAM_MINIMAP_OFF=1` = no map. Check `sp_target_lines`.
  Cost on the Deck (26 Dec, 3v3): the walls are collected in one frame of 8 when only the map wants them (0.4 ms a frame before); the layer is
  drawn anew every frame while the map or a line moves (0.3 ms).
  With the frame replay (frame-rate.md) the lines are laid anew for every picture (`GeLayerLive`); the map, like the rest of the HUD, changes once a game frame (30 Hz).
- **Shakes, damage numbers and the hit feed** move by whole pixels with `MenuLayer::nudge`, so they make no new GPU sprites (a long 3 vs 3 made up to 46 a frame, now at most 6, in fights full of hits; the check allows 8); a panel shakes only for a real Bravery loss, not
  for the slow drift back to base. `PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD=1` = before.
- **Reserve rows** (25 Dec, user): in free-for-all a row starts with its player's badge (friend card icon, else number), in Teams with the team's letter ("A", not "TEAM A"), not a name.
  `PSPRECOMP_TAGTEAM_RESERVE_NAME_OLD=1` = the names. Check `mp_ffa3_cards`.
  More than three rows a side (free-for-all of six) go into a second column further in, with fewer faces a row, so none covers the fighter panels (`PSPRECOMP_TAGTEAM_RESERVE_COL_OLD=1` = one column).
- **Mini map place** (26 Dec, user: "Move mini map"): right, between the reserve rows and the fighter panels. If it does not fit there (free-for-all of four or more) it goes to the left side, below your own row, and
  stays there for that fight. Log `[MINIMAP] on the left|right, down to Y, the panels start at Y`; `PSPRECOMP_TAGTEAM_MINIMAP_SIDE_OLD=1` = always right. Checked in `sp_ffa_solo` / `sp_3v3_solo`. A headset keeps its own place for it.
- **Stage Bravery number** (26 Dec, user: "stuck at 9999", a break did not pay it): the HUD number is a running total of reports; a break kept off the big panel (`partner_break_report`) never took the pool out of it, so
  each refill came on top. What a break pays is the battle's own word (`*0x08AE7CA0 + 8`); `stage_brv_sync` sets the number back to it when they differ for 30 HUD updates. Check `sp_ffa_stagebrv`.
- **`[FXJUMP]`** (with `PSPRECOMP_TAGTEAM_LOG`): an effect went more than 5 m in one game frame and came down at another fighter. A wrong picture without this line is the drawing, not the game.
- **Overhead Mini Panels** (2): a 64 x 19 panel over each enemy (name, Bravery, HP bar and number); the target's at 150 / 256, the other enemy at 70 / 256.
- **Overhead PPSSPP HUD** (3): the PPSSPP plugin's HUD (v0.52-v0.61), ported as it was: extra copies of the GAME'S OWN status panel, made and updated
  with the retail panel functions (`npanel` in tagteam.cpp), at half size. One over each enemy (the lock target at 150 / 256, the other at 70 / 256 on
  the root sprite, as the plugin), with its Bravery number; two at the bottom whose HP bars sit where the assist gauges are (the ally; the enemy that
  is not the target), 235 / 256, no Bravery number. Assist Off: the native assist gauges are hidden and the bottom panels take their place (as the
  plugin, whose 2 v 2 had no assists). Assist on (user: the assist has priority): the bottom panels keep that row, and each big panel's own assist gauge
  is moved beside its Bravery number, over the HP bar, at 0.72 size (own side right of the number, the enemy's left of it; `move_gauges`, group moved
  after the game's layout each frame, put back when the style is turned off). The spot is fixed, just past a 4-digit number (user: "make the number
  to begin a fixed place, the same place when the bravery is 4 digit"): offsets +86 / -86 px, so 0, 3 digits and the word BREAK never move it.
  Checked: 3 and 4 digits on both sides, the enemy's BREAK and player 1's BREAK (`ohg_nb1`, `ohg_rc1`). Window shots `~/dissidia/ohs3g_on`, `ohs3g_off`.
- **Styles 1 and 2 share style 3's bottom of the screen** (user, 21 Nov: "save this position of the HUD for overhead HUD layout version 1
  and 2 also", "for version 1 and 2 where's the allies hp bar below the character?"): the two bottom panels (the ally; the enemy that is not
  the target) under the HP bars, the assist gauges (Assist on: the fixed spot; Assist off: hidden, the bottom panels take their row) and the
  summon orbs. Only the two panels over the enemies are style 3's own; styles 1 and 2 draw their own overhead bars / mini panels.
  - Test note: battle_test.py sees the fight start by the dark assist-gauge boxes at y 262, which this style moves or hides; `tools_dbg/overhead_shots.py`
    takes `BT_HUD_AFTER=<s>` (count the HUD as up after that long).
  - Panel: ctor 089E5218, init 089E538C (11 arguments: the last three at 0(sp) / 4(sp) / 8(sp), checked in the recompiled function), updates
    089E56EC / 089E57C4 / 089E5988, text 089E5660, release 089E5314; Bravery number 089DF6D8 / 089DF808 / 089DF628.
  - Hooks: the HUD root update 089DD7A8 (build / update ours after it), the panels' text 089E7F2C (our text after it), the panels' release 089E7AFC
    (ours first), the child layout 088DA0A8 (offsets scaled while one of ours updates), and the existing fighter getter hook 089E95B0 (answers our
    panel's fighter while it is built / updated / drawn). Memory: one `TAGTEAM_NPANEL` block (4 x 0x140 + a matrix).
  - A panel is bound to one fighter (its face and name are set at init): when the wanted fighter changes (KO, a new member, the bottom enemy after a
    target switch) the panel is released and made again.
  - Hidden during an EX Burst unless the keep-fighting rule runs and this player is outside it.
  - Summon orb (user: "the red orb is the summon orb ... for player 1 also ... same position"): with Assist on each side's orb sits above its own
    portrait badge, by the EX tube, at about (446, 191) on the right and (34, 191) on the left (4 px lower than first tried, user) (480 x 272 screen), clear of the moved assist gauge.
    The orb is not a HUD sprite: it is drawn from the HUD effect data, whose keyframe records ("... -1.0f ... s16 x, s16 y") carry its centre
    (322, 233) / (158, 233) and its top-left corner (311, 223) / (146, 223). `orb_move` finds those keys once per battle (RAM 0x09800000 and up,
    a record's -1.0f word within 20 bytes before the position, or the "pos, colour, pos" pair) and shifts each side by the same offset; turning the
    style off writes the original values back. Editing only the centre keys moved nothing; the orb's body uses the corner keys. Checked: the
    enemy's orb with Assist on and off (`ohs3g_on`, `ohs3g_off`); player 1's orb too, after Ifrit was equipped on Squall in Customization (the game autosaves on leaving the menu; test save
    `work/ms0` updated, the old one in `~/dissidia/save_backup_ULUS10566GameData00_20261121`): above his portrait with Assist on, by the HP bar
    with Assist off (`ohg_ifr_s3on1`, `ohg_ifr_s3off1`, `ohg_ifr_s1on1`). Copying the CPU's battle record did not give him a summon.
    Assist off (user: "reset the summon orb position to its normal or default place"): the original keys are written back, the orb is where the game
    puts it, in every style.
    How it was found: a whole-RAM scan for s16 pairs at the orb's spot (the sprite / layout / float scans found nothing, because none of them place it).
  - Log `[NPANEL]` (with PSPRECOMP_TAGTEAM_LOG): each panel made, and its spot every 120 frames.
- `MenuLayer::opacity` (new) fades a whole group of elements; the runtime's Debug page takes 10 game-module rows (was 6).

### Style 1 details
**What it shows.** An HP bar over each enemy of the fighter this machine controls, 2.05 m above its feet. That fighter is `hud_panel_fighter(bs+84)`:
the slot fighter in single player, the driven fighter online.
- The lock target (`+0x2FC`) gets a wider, full-strength bar with its Bravery above it. An Assist Off assist actor counts as its partner.
- The other enemies get fainter bars.
- No bar over the player's own fighter or the allies, a fallen / KO'd fighter, or a fighter parked away from the stage; no bars during an EX Burst.
- View only: nothing in the battle state changes, so online each player chooses for himself.

**How.**
- `tagteam.cpp` `overhead_update()` hands the list to `tagteam_hud_overhead()` on each HUD tick.
- `tagteam_hud.cpp` reads each actor's position (+0x80) every frame (`tagteam_hud_set_ram`) and projects it with `tagteam_fx_project()`: the last
  3D draw's matrices, as the entrance effect does.
- Off by default. The toggles last the session, like the other Tag Team rows.

**Evidence.** Offline 2 v 2 (clones, AI fighting), `BT_WINDOW_SHOT=1` window shots: style 1 `~/dissidia/ohb2`, `ohs1`; style 2 `ohs2`; style 3 `ohs3`
(earlier drawn version); native panels `ohs3n` (both enemies' panels over their heads, the target's brighter; the bottom HP bars on the gauge row):
- bars over both enemies, the target's brighter with its Bravery;
- the HP shown follows the hits.

The `S` capture (the 480 x 272 render target) does not contain the game layer; use `V` (or `BT_WINDOW_SHOT=1`).

**Not checked:**
- online (two machines with different targets);
- widescreen;
- a fighter very close to the camera (the bar is not scaled with distance).
## Proper PvE: a CPU party the host sets up (21 Nov, tree ttfa; host-only, two headless copies on one host, LAN)
Replaces the "keeper" workaround of the section above (still there behind `PSPRECOMP_TAGTEAM_KEEPER=1`; without it a player's first row is always his own and the "-> Party A" plates are gone).
**UX (Communications > Tag Team Battle, Group Battle).**
- Lobby: both humans take the SAME party (Party A in the test). Party Select stays "Cannot start match. Add members to both parties." for retail; with the tag team on and every human in one party the host can start (the other party is the CPU party).
- Tournament setup screen: every human registers his own character(s) as before (left column). The **host** moves to the order column (1st..5th, `[TTGB] column 1`) and presses **L** on a row: a picker ("ADD CPU OPPONENT": roster list, Up / Down, L / R = page, Cross adds, Circle closes) adds a CPU row to the OTHER party (up to 5, each character once, only characters the save has a record of). **Select** on a CPU row opens STRENGTH / LEVEL / TYPE (the same dialog as the CPU partners'), **Square** removes the row. Every machine draws the rows' plates at the right edge ("CPU S9 L-- Random") and a line at the bottom ("Party B is a CPU party (3 opponents)"). Enter Battle / Start do nothing until the CPU party has a row ("Add at least one CPU opponent ..." in red; "Waiting for the host to add the CPU opponents" on the others). `screens`: `~/dissidia/ttfa_cpu/q3/setup.png`, `q2/s0.png` (gate message).
- The existing "Add CPU" partner (L on the free row of the player's own column) is unchanged (needs a first row now).
**How the CPU party gets into retail's data (found by reading `FUN_088F6D80` / `FUN_088F6FFC` / `FUN_088F715C` / `FUN_08AB78E8`).**
- The setup screen's row table R at `0x09B6E056` (58 bytes per party, 5 rows of `{owner, character, 0, level, 0, 0}`; owner = room slot, 0 = host) is the roster every machine shows and publishes at Enter Battle. Retail's Enter Battle step `FUN_08AB78E8` builds the table blocks of the player's OWN party rows (`FUN_088F6D80(party, row, char)` = SetMember: record from the local save into block `table + 0x70C + 27240 * party + 5448 * row`) and then publishes the owner of every row (`FUN_088F6FFC(party, row, owner)` -> `FUN_088F715C`: the members send their blocks to the host, the host sends the 56284-byte table to all). Everything later (party records, group struct nodes and rows, matchup block, round list, booking, tally) is built from that table as for human rows.
- So the CPU party is just rows a human owns in the OTHER party: `bp_inject_rows` (tagteam.cpp) writes the host's CPU rows into R on EVERY machine every setup-screen frame (same bytes: from the host's beacon), with owner = the human who does not own the host party's lead row (`bp_owner_id`; that machine is retail's lock-step player of the CPU party's slot, exactly the keeper's role, but he stays in Party A in retail's eyes). Before `FUN_08AB78E8` that machine runs `FUN_088F6D80` for each CPU row (hook `enter_hook`, `dissidia_tagteam_bp_finalize`), so its blocks reach the host and everybody in the normal exchange.
- Party Select's test `FUN_08A7046C` is hooked (`ready_hook`): when exactly one party list is empty and the other holds 2+ members it is run again with a stand-in entry in the empty list (put back afterwards).
- Host roster: the host's CPU rows travel in his beacon (version 6, 40 bytes: 24 = count, 25-29 characters, 30-39 settings; the ad-hoc game-data cap rose from 24 to 40 bytes in `psp_hle_adhoc.cpp/.h`) and in the roster the host sends at the battle ('TR' record 54 bytes), so every machine's `party_order(cp)` is the same list: `[TTCPU] side 1 order: *30/cpu0 27/cpu0 21/cpu0` (owner = the CPU party's lock-step machine, AI-driven: the existing CPU-row path: `[TTCPUP]` hands the slot to the AI at t = 0.1 s, later rows come in as CPU members with `make_comms_cpu_record` = retail's `FUN_088FA2AC` with the row's STRENGTH / LEVEL / TYPE).
- The CPU lead (the retail slot fighter) keeps the record retail made from the table (the owner's save level of that character); its AI parameters now come from its row's settings (`apply_drive`, `[TTBP] ... AI brain parameters`).
**Evidence** (`~/dissidia/ttfa_cpu`, rig `runpve.py`, copies A = host, B, ports 9341/42, ad-hoc port 47310, `PSPRECOMP_CLOUD=0`, 30 fps; A Lightning, B Kain, both Party A; CPU party Vaan (strength 9), Laguna (strength 2), Shantotto (5)):
- `q3`: first battle: the group struct rows of side 1 hold the CPU rows on both machines, matchup block 2/3. A character that is not in the owner's save (Emperor) was dropped by retail and broke the party list: the picker now offers only characters with a save record.
- `q4` (KOLIST `slot1:25,50,75`, NAT): Party Select opened ("the CPU party may be empty"), battle on both, `[TTCPU] side 1 order: *30/cpu0 27/cpu0 21/cpu0`, slot 1 to the AI at 0.1 s, CPU members come in at 26.6 s / 46.6 s / 51.6 s, `side 1 has nobody left: the battle is decided` at 75 s, both machines on "Tournament, Player Party 3 - 0, Round 3, **VICTORY!**" (`q4/r1.png`), then back to the setup screen with the CPU party kept. `[TTSYNC]` 75 samples on each, hashes equal.
- `q5` (KOLIST `slot0:20,40,...`): both humans fall, **both machines "0 - 2 ... DEFEATED..."** (`q5/r1.png`), 40 / 40 `[TTSYNC]` samples equal, 0 mismatches.
- `q6` (after the lead fix; KOLIST `slot1:25,slot0:45,slot1:65,slot1:85,slot1:105`): `[TTBP] ... AI brain parameters` on both machines: lead Vaan strength 9 -> `6 0`, Laguna strength 2 -> `0 9`, Shantotto strength 5 -> `6 7` (record levels 62 / 54 / 57); a human falls at 45 s and the other human's row takes the slot; **both machines VICTORY, 3 - 1** (`q6/r1.png`); 87 `[TTSYNC]` samples equal. `tagteam_test.py --baseline` (single player, `ttfa_cpu/reg2`): PASS.
**Limits / not verified.** 2 humans only (the CPU party's owner is the first member that does not own the host party's lead; with 3+ the tag layer's choice of that player may differ from retail's); the host edits, the others only watch; a human joining the CPU party's side keeps the rows as extra members (not run); Internet relay and devices not run; the CPU lead's level / loadout are the owner's save record of that character (strength / type apply); the Tournament "Round N" tally shows the number of falls (as in the other tag battles).

## Kill camera: camera work only, for every KO (22 Nov, tree ttx; host-only)
User after play: the retail finish for a mid-battle KO changed the music (defeat jingle looping), played the loser's KO line with subtitles, hid the HUD, and only ran for the human's own deaths.
- **Retail's finish machine** (object `*0x08B0CF20` = 09AEA320, per-frame `FUN_08B05DEC` from the phase update `FUN_08888AC0`, started by `FUN_08B09D88(machine, 0, 0, 1)` from `FUN_0888C048` with bs+72 = 4):
  state 1 `08B060D0` waits, state 2 `08B0618C` = slow motion channel 0 = 0.02 + camera director program 0x898 on the loser (`08B082B4`, `0880FE58 / FEA0 / FD34`) + UI calls, state 3 `08B06648` = 0.20 + camera again,
  `08B06370` = the loser's KO line (`08B33F8C(loser, +0x7C line)`, ra `08B064D4`) with its subtitle; `08B0998C` (per frame, from `08B097C0`) fades the battle BGM (`0889F280`) and starts the defeat BGM (`0889F3E4(obj, 0x40/0x41)`).
  Logged with `PSPRECOMP_TAGTEAM_FNLOG=<hex>,...` (args / caller / bs+72; `FNSKIP=` also skips while bs+72 == 4), `FINGATE` + `PSPRECOMP_FIRSTCALL` (function sets of the finish phase), `SLOWCHLOG`.
- **Slot fighters (either side, called-in members):** `hpstep_hook` flags a lethal HP hit whose side goes on (`g_midfin_gen`, `[KOCAM] mid-battle KO of ...`); while that finish phase runs `finbgm_hook` (08B0998C) and `finvoice_hook`
  (08B33F8C with ra 08B064D4) do nothing: no BGM fade / defeat music, no finish KO line / subtitle; the camera, slow motion and the on-screen "THE FINAL BLOW!" text run as retail; the HUD stays up in the shots. The KO
  flow waits for the presentation (`finish_busy`) and the phase goes back to 3 afterwards. The match-ending KO is not flagged (full retail finish). `PSPRECOMP_TAGTEAM_FULLFINISH=1`: whole retail finish.
  Log check (NATKO human mid-battle KO): after the hit no `0889F234` / `0889F3E4` call (the BGM stays), `retail finish KO line ... skipped`. Shots: `~/dissidia/tt/ttx_killcam2_slot_montage.png`.
- **Extras (no retail finish phase):** `xkocam_start` (at a lethal HP hit on an extra) runs state 2's camera work by hand: slow motion channel 0 0.02, `0883820C` position, `08B082B4(machine, cam, extra, 0x898, 0)`, camera program 0x898
  (cam = `*0x08B3D6B8 + 1872`), then 0.20 after 140 ticks and release after 210 (`[KOCAM] extra ... kill camera started / over`). The camera returns to normal by itself (shots `~/dissidia/tt/ttx_killcam2_extra_montage.png`:
  the camera frames the KO'd enemy extra, then the normal view). `PSPRECOMP_TAGTEAM_NOXKOCAM=1` off. The "KO Kill Camera" row switches both (off: no wait / no camera).
- **Mid-battle KO, audio + banner (25 Nov, tree ttkc2):** the retail finish silences the match: `FUN_08895FE4(SE list)` (phase change `0888B21C`, ra `0888B2F8`; machine state 0, ra `08B06050`) stops every SE,
  `FUN_0889F264(sound manager, 30)` (ra `08B06060`) fades the BGM out and releases it, the loop `FUN_088A1E44(player, 0.0)` (ra `08B060A0`) stops all players, and state 2's `FUN_08896558` (ra `08B06280`) starts a 5.9 s
  stereo sting. All skipped for a mid-battle KO (`PSPRECOMP_TAGTEAM_NOSNDKEEP=1` = old). "THE FINAL BLOW!" (and the white speed lines) = `FUN_08B17014(machine + 96)`, started by state 2's update
  `FUN_08B06370` (ra `08B063E8`) when its timer reaches 20: skipped (`PSPRECOMP_TAGTEAM_NOBANNERSKIP=1` = old). Debug: `PSPRECOMP_AUDIOCHK=1` (per-second peak of the audio sink),
  `PSPRECOMP_TAGTEAM_KOSHOT=1` (screenshots at the finish start +0 / 0.5 / 1.5 s and +2 / 2.5 / 3.5 s), `FNLOG` / `FNSKIP` take up to 128 addresses.
- **Mid-battle KO, finish marks (26 Nov, tree ttkc4; RP6 report: after the first kill no BRV gain, no lock-on reticle, no chase prompt):** the finish update (`FUN_0888C048` -> `FUN_08886934`) zeroes the pair object's bytes `+88` / `+89`
  (`*0x089D69F8`; `FUN_08886C88` per frame = both slot fighters' damage handlers (BRV refill 2 -> 0, break), lock parts) and the pair's winner word `+180` stays set (`FUN_0888696C` = "decided"); `FUN_08B09D88` also sets fighter `+0x126B` = 1
  (`FUN_08B34E98(f, 3)`, with `+0x380` bit 29) and clears the byte `+0x126` of each fighter's lock block (`*(f+0x5AC)`; `FUN_08B3F7F4` / `FUN_08B40290` skip the lock work with 0). At "KO flow done" all are put back
  (`finsnap_restore`; `[KOCAM] ... pair update switch put back`, `finish marks put back`; `PSPRECOMP_TAGTEAM_NOFINRESTORE=1` = old, `KEEPWINNER=1` keeps +180). Test: `PSPRECOMP_TAGTEAM_KOLIST=cpu:40 KOBRV0=1` (human BRV 0 + handler state 1 like after an HP attack):
  before the fix the handler stayed in state 2 for good (BRV 0); now `2 -> 0` at 46.6 s with BRV back (same as the extra-KO control). Debug: `KODIFF=<dir>` (RAM images at finish start / done / +5 s), `LOCKWATCH`.
- **The match end's winner (`finwin_fix`, `[FINWIN]`).** Retail stores the winner in the pair object (`*0x089D69F8` + 180) as "the other slot fighter". With extras he may have fallen long ago and lie at the park spot (5000, 5000): the finish framed that spot (dark) and he did the victory pose. If he does not stand, `finstart_hook` puts in the standing enemy of the last victim (the killer first), makes the victim the finish machine's loser (`*0x08B0CF20` + 0x24) and sets the won flag (`FUN_08B09D88` a1) for this machine's player. `PSPRECOMP_TAGTEAM_FINWINNER_OLD=1` = old.
- **The loser's pose (`finpose_hook`, `[FINPOSE]`, 23 Dec).** `FUN_08B0A090` puts the winner, or on a machine whose player lost the LAST loser, on the pose spot and programs that fighter's camera. The screen shows the block with
  the shown mark (+0x125), which for a player who was out early is his own parked body's: a grey screen. He now sees his own last fighter fall, and the mark goes to that fighter's block. View only (the lock-step has stood down).
  `PSPRECOMP_TAGTEAM_FINPOSE_OLD=1` = old. Check `sp_ffa_finpose` (offline; not tested online).
- **Result rows (`resbook_hook`, `[RESLEVEL]`).** `FUN_08B0AD88(result, side, round, won)` runs once for the winner's and once for the loser's side; after `finwin_fix` both can be of one side, so this machine's side is booked by its player's outcome and the other side by the opposite. "Level before" is the level byte of the side's setup record (`0x09AFB8A0 + 0x1060 * side + 1`), "level after" the slot fighter's own record: with a made fighter in the slot these are two characters, so before = his own level. `PSPRECOMP_TAGTEAM_RESLEVEL_OLD=1` = old.
- **The round's booking (`grp_winner_rec`, 22 Dec).** The finish asks `FUN_0891BDFC(base, record)` ("does the other record have members left?") and books with `FUN_0891C7E8(base, winner record, ...)`; both get the side of the winner's actor (`+0x10CC`). In an FFA the last fighter standing can be an extra of the side `group_decided` booked as beaten (this machine's player is out, the winner stands on his side). The other record then still had a member and that copy went on to the Tournament's "round 2" while the others showed the result. Both calls now get the record that won (`g_win_team`). `PSPRECOMP_TAGTEAM_FINBOOK_OLD=1`: off.
- **A player who won or lost against his own slot fighter (27 Dec).** The guard above only worked when `finwin_fix` had replaced a dead winner. If retail's winner still stood, but this machine's player drives an extra of the other team (Teams: teams and game sides are not the same), `group_decided` settled the match for the other record and the finish booked the old one: that copy alone went on to "round 2" and the others waited at the ready barrier. `finstart_hook` now arms the guard whenever retail's "won" differs from the settled result. `group_decided` arms it too: a last KO through the retail chain starts the finish before the match is decided. `[FINWIN] another round after the decided match: no` on every copy. `PSPRECOMP_TAGTEAM_FINFLIP_OLD=1`: off.
- **A waiting player on his way into a slot (27 Dec).** Queued for the slot he is off the waiting line, not on the stage and has no down record, so "which teams are still in" missed him: with the other slot fighter already out, the match was decided against his team 3 s before he came in. `rot_waiting_teams` counts the seats of `g_slot_callin` too. `PSPRECOMP_TAGTEAM_ROTPEND_OLD=1`: off. Check `mp_rotate_pending`.
- **Whose result row (27 Dec).** `ffa_result_build` numbered a side's extras by the line-up's order, but `ffa_fid_of` numbers them as first seen. With two extras on one side the rows were swapped: seat, team, knock-outs, and so also "you won". The row now takes the fighter whose starting seat is the card's (`ffa_start_seat_of_fid`; player: his index, CPU: his line-up row). `PSPRECOMP_TAGTEAM_FFARES_FID_OLD=1`: by position.
- **A character of the last match that the next one loads again (`filemake_hook`, 22 Dec).** The files of a match's mid-battle characters are freed about 20 frames after the menu is gone, while the next match's files are loading. A machine that loads fast already had the new file of the same character by then, freed it, and the slot was built from table entry 0 (Cloud): a different fighter on that copy only, a desync from frame 1 that no resync can repair (every address differs). `FUN_0884417C` (the only maker of file objects) now takes a new file's id off the leftover list. `PSPRECOMP_TAGTEAM_LEFTNEW_OLD=1`: off.
- **Our result screen and the players screen (22 Dec).** The players screen takes the whole pad, so the result screen's state machine stood still in its leaving stage and drew itself again when that screen was left; it is closed for good when the players screen is back (`PSPRECOMP_TAGTEAM_RESBACK_OLD=1`: off). Retail's hidden result scene ignores a Cross while it still counts, and the others then waited for a player who had pressed long ago; his Cross is repeated until the scene starts its ready barrier, online only (`PSPRECOMP_TAGTEAM_RESPRESS_OLD=1`: handed on once).
- **Lock On.** L is retail's (a tap steps to the next enemy, then the EX core). On top of it (`lock_input.h`, `lockhold.cpp`):
  - **L2 / R2** (the triggers; keys G / H): a tap locks the enemy on the left / right of the locked one, seen from the fighter. **Both** within 120 ms: the nearest enemy, and neither switches. **Held** 0.3 s: the EX / summon core (the nearest, if several; with none out nothing changes). A tap acts on release. The touch buttons Lock left / nearest / right and a button bound to Lock nearest work the same way (no core button on the screen).
  - **L held** 0.4 s: the enemy list, a window like TAG-IN; the fight goes on. The D-pad or the right stick moves (the camera stands still meanwhile), letting go locks the lit enemy if it was moved to (else nothing changes). The first four cards carry a face button (Triangle, Circle, Cross, Square, as in the TAG-IN window): it locks that enemy at once, closes the list and does not reach the game. Enemies that have you as their target come first (sorted once, when it opens, so no card moves under the thumb) and burn orange with "TARGETING YOU" (live). `dissidia_lock_pad` turns stick and buttons into D-pad bits / PICK commands on the player's own machine; the order comes from battle state, so every copy moves the cursor alike (tag word version 12). `PSPRECOMP_LOCKLIST_OLD=1`: battle order, D-pad only. Check `sp_lock_list`. On touch screens a tap on a card locks it (touch buttons over the window are drawn faint meanwhile; its cards take the taps). L with another button (assist call, L + R) opens none, and closes an open one. An enemy that falls or tags out leaves the list; none left closes it. With one enemy it still opens. It is drawn with the tag HUD, and opens only in a tag, team or free-for-all battle (not a retail 1 vs 1).
  - **Online** the machine whose pad it is turns the buttons into a 4-bit command (pad bits 24..27) that travels in the input word; every copy acts on its change and picks the target from fighter positions (no camera). Protocol: `kNetProtocolReal` 3, tag word version 11. The 1 vs 1 link compatible with PPSSPP carries only the game's 16 bits: the lock commands do nothing there.
  - Every control (also the four direct ones: left, right, nearest, core, and the list) can be bound to any button, extra button or pair ([controllers.md](controllers.md)). `PSPRECOMP_LOCKON_OLD=1`: none of this; hold L = EX core, two quick L taps = the closest enemy, the triggers = Dodge / Dash (`PSPRECOMP_LOCKHOLD_TAP2_OFF=1` as before).
- **An EX Burst by a fighter outside the two slots (28 Dec).** The burst's camera is track 10000 of the burster's own `D_` file; the camera player in the lock block names the file (`+0x274`, info `+0x278`, file id `+0x2A0`). `exb_camera` copied `+0x180..+0x2C0` from the slot fighter's block, these words too, so a partner's burst was filmed with the slot fighter's track (Tifa's: the empty sky) and his chase shots stayed wrong afterwards. The three words are left out now. `PSPRECOMP_TAGTEAM_EXBCAMBANK_OLD=1` = old. Check `sp_exb_extra_camera`.
- **The banter shots follow the fighter (28 Dec).** Poses that leave their spot (Gilgamesh strides 1.9 m forward, past the camera) take the wide shot with them (middle of the bones, past 0.3 m); the close-up is aimed by the head bone (`*(mc+0xBC)`): it moves by what the head is away from Lightning's place in retail's shot (1.52 body heights up, 0.27 m in front), past 0.15 m, smoothed. `PSPRECOMP_BANTER_FOLLOW_OLD=1` = old. Check `sp_banter_frame`.
- **Summon cards (28 Dec, user's design A).** While a summon's cut-in plays, the fighter it is used on stands large opposite the summon ("TARGET", badge, name; "USED ON SELF" when it helps its own side) and a
  small card on the summon's side says whose it is ("SUMMONED BY"); blue = your team, red = the others. Mirrored when the summon stands on the left (the viewer's side summons; the other side's stands on the right). The team panels, bars, lines and the map are hidden meanwhile.
  `summon_cards_step` (tagteam.cpp) reads the summon player (manager of FUN_08A23DA8, +0xF4: state +4, side +0xC); drawn in `summon_cards` (tagteam_hud.cpp). Opt-out `PSPRECOMP_TAGTEAM_SUMCARD_OLD=1`, check `sp_summon_card`.
  Until 28 Dec every summon's picture stood on the right in a tag battle: the game picks its place at the start of the cut-in, inside the rules step, with "is this side's slot fighter the viewer's?"
  (FUN_08A22CF0), and the round guard (`slotactor_hook`) hides the slot fighters there, so both sides read "no". `hudwidget_hook` answers it from `hud_side()` now. Opt-out `PSPRECOMP_TAGTEAM_SUMSIDE_OLD=1`.
- **KO band (28 Dec, user's design B)** in place of the "NAME IS DOWN" text: a low band over the fight HUD (the kill camera's picture stays free), the fallen fighter grey, who did it on the other side
  (left = your side; alone when nobody did). 3.6 s, 1.7 s when another one waits. `ko_band` (tagteam_hud.cpp). Opt-out `PSPRECOMP_TAGTEAM_KOBAND_OLD=1`, check `sp_ko_band`.
  Both use the half-body pictures of the character select screen (`chara_art.cpp`; a texture pack's version when there is one; Aerith has none: her card has no picture). Every part is painted once unseen at its
  place of rest (`MenuLayer::prime`) before it slides in: a sprite first painted at the screen's edge stays cut off.
- **The teleport on Cross after an assist's hit** is actor state 0x1A (script 800, `FUN_08A55C4C`, step `FUN_08A55EE0`), not a Chase: the place is ahead of the foe along the foe's velocity (`+0xC0`) at the press, or behind the caller's facing when the foe does not move. `[BIGMOVE]` logs its start and every move of 6 or more in one frame.
- Not done / unverified: the fade to black seen near the end of the retail slot presentation (state 3) is still there; the camera of an extra KO online (view only, the slow motion is battle state); EX Burst KO; subtitles of our own KO line.

## Battle lobby in single player; the tag modes live under the Tag Team Battle entries (22 Nov, tree ttfa; host-verified, headless)
User decisions: the lobby (PR #125 / #126) replaces the Debug > Tag Team mode switches for normal play; single player gets it too; the Square assist toggle stays on the setup screen (no Assist row in the single
player lobby); all these modes are tag-team modes, so they exist only under Battle Mode > Tag Team Battle (single player) and Communications > Tag Team Battle (online): plain Quick Battle / Group Battle stay retail.
- **Gating (checked, unchanged in logic).** Tag mode = `g_menu_mode` (a confirm on a "Tag Team Battle" row; any other row of those lists clears it) or the Debug / env override `g_enabled` (Settings > Debug > Tag Team (2v2),
  `PSPRECOMP_TAGTEAM=1`, default off, forces tag on anywhere). `dissidia_tagteam_sp_mode()` / `group_on()` use exactly that, so the lobby and the CPU rows show only there. Verified: plain Quick Battle with the switch off = retail 1v1
  (no `[TAGTEAM]` line, one fighter each side). The Debug row help now says so.
- **Mode switches.** `g_three` / `g_ffa` stay the values the battle reads; the test overrides are `g_dbg_three` / `g_dbg_ffa` (env `PSPRECOMP_TAGTEAM_3V3` / `_FFA`, the Debug rows) plus 2v1 / 1v2 / `PSPRECOMP_TAGTEAM_EXTRAS`:
  while one is set it wins (`[LOBBY] single player switches: ... (Debug / env override)`), otherwise `sp_mode_refresh()` takes them from the lobby (3 v 3 -> `g_three`, Free-for-all -> `g_ffa = 4`, 1 vs 1 Duel / Tag Duel ->
  `g_lob_duel`: no simultaneous extras, `eff_mask_base() == 0`; the party members tag in on a KO as in Tag Duel online). It runs from the lobby's reads, from `lobby_apply`, from the Debug setters and at every battle setup
  (`setup_hook`), so a plain battle after a tag one is back to 0 / 0 / false. The online host path (`lobby_apply`) is unchanged.
- **Single player lobby** (`tagteam_menu.cpp`, `sp_draw`): Select on a row of the Tournament screen that is not a CPU row opens BATTLE LOBBY (the same panel as online): MODE (1 vs 1 Duel, Team 2 vs 2, Team 3 vs 3, Tag Duel,
  Free-for-all), STAGE, RULES, JUDGMENT, EX BURST, CPU FILL (+ CPU STRENGTH when on). No ASSIST row (Square keeps toggling Assist Default / Partner; in Free-for-all it is always Default as before). The player edits everything,
  nothing goes out (no beacon). The right half lists the party rows (You / CPU), "fighters on stage" and what the mode does. A one-line summary of the lobby is at the bottom of the setup screen, the bar has "Select: Lobby".
  `PSPRECOMP_TAGTEAM_SPLOBBY_OFF=1` removes it. The lobby is remembered across battles in the session (`g_lobby`, shared with the online host's) and saved in settings.ini as `tagteam_lobby=mode,size,fill,strength,stage,rules,judgement,exb,assist`
  (new generic runtime API `psp_settings_saved_value` / `psp_settings_save_value`; read at the first use, written when the lobby is changed; `PSPRECOMP_TAGTEAM_LOBBY_NOSAVE=1` ignores the saved value).
- **STAGE / RULES / JUDGMENT** are written into round 1's block of the Tournament screen object every frame while the list has the cursor (`dissidia_tagteam_sp_write_round`): block of 0x16DC bytes per round, round 1: `+0xA58` stage (the
  round dialog's list order), `+0xA5B` CPU strength tier, `+0xA5C` judgement, `+0xA5D` rules, `+0xA5F` = 0x65 (found with `PSPRECOMP_TTSP_CURDUMP=2`: rules 0>1 changed `+0xA5D`, judgement 0>1 changed `+0xA5C`). The tag match is one
  continuous battle, so only round 1 matters. The lobby wins over the round 1 dialog's own STAGE / RULES / JUDGEMENT (rounds 2.. are hidden as before). Seen on the VS card: Pandaemonium / Cosmos Judgment.
  (`lobby_write_round`, the online one: the record's check is now `w1 >> 24 == 0x65`; a run showed 0x6514 where the docs had 0x6523, so the host's stage was never written in that run.)
- **Partners.** The human side's partners are the CPU rows first (`sp_next`); then, with CPU FILL on, CPUs from `fill_pick` (the same picker as online: seeded from the roster, not on the stage, not one of the human's party rows) of the
  lobby's strength, level Auto, type Random (`make_sp_fill_record`, kept in `g_sp_cache`; `cpu_fill_now()` is the lobby's strength offline). The enemy side's extras are its Tournament party members first, then fill. Team 3 v 3 asks two per side.
  Free-for-all (single player) = both extras (4 fighters; fill makes sure all four exist, without it only the available ones). `PSPRECOMP_TAGTEAM_NOSPFILL=1` turns the fill off.
- **Evidence** (headless, `~/dissidia/tt/ttfa_sp.py` + `ttfa_scn.sh`, walk `tests/replays/tagteam_sp_lobby_walk.txt` = sp_setup_walk through the Tag Team Battle row; outputs `~/dissidia/tt/ttfa_*`): lobby shot `ttfa_o1/step_07_select.png`;
  Free-for-all + fill (`ttfa_b`): Jecht, Lightning, Vaan (enemy party), Shantotto (fill, side 0, strength 5 record) = 4 fighters; Team 2 v 2 + fill (`ttfa_c`): extras Vaan (enemy party) + Shantotto (fill); Team 3 v 3 + fill (`ttfa_d`): 4 extras
  (Shantotto + Bartz fill on our side); 3 v 3 with CPU rows Squall + Cloud of Darkness + fill (`ttfa_h`): the CPU rows come first, no fill needed; FFA with one CPU row (`ttfa_i`): Squall + Vaan; 1 vs 1 Duel (`ttfa_e`) and Tag Duel
  (`ttfa_f`): no extras; Team 2 v 2 without fill and without CPU rows (`ttfa_g`): only the enemy's second member (as before). Menu-mode walk `tagteam_menu_walk.txt` (no env) = tag battle; `sp_cpu_walk.txt` with `PSPRECOMP_TAGTEAM=1`: Terra partner; the same with
  `PSPRECOMP_TAGTEAM_FFA=4`: override honoured. Online: two-copy `mp_test.py` 150 s with the debug switch: lobby `[LOBBY] host`, `[NETSYNC]` 4800 frames compared, 0 mismatched.
- Not tested: a real device, Communications > Tag Team Battle through the menu rows (only the debug-switch route of mp_test), a saved lobby read at a fresh start with a different mode (only the write was seen), 1 vs 1 Duel vs Tag Duel are the same battle (as online).
### Summonstones, fifth round (22 Nov): a summon fires headless; correction: the stone byte is set `+0xBA`, not `+0xB8`
- **Reproduction (works).** The user's RP6 save (Cecil / Squall set up with stones), copied to a test dir's `ms0/PSP/SAVEDATA/ULUS10566GameData00` (never written back, no cloud). Quick Battle walk, frozen dummy (`FREEZE`), script
  `8000 set R / 8300 set R+CIRCLE / 8600 set R / 8900 set -` (R first, then Circle, neutral). Squall with that save: the orb under the HP bar shows **"R+O"** (manual stone; the old test save showed **"A"** = an AUTO stone, so the label is the
  stone's trigger), R + Circle at 8.3 s gives the Moogle cut-in "Gaia's Wrath", the foe's BRV drops, "BRV tripled when damaged!". Cecil: `PSPRECOMP_TEST_CHAR_SWAP=15=7` (charId 7 = Cecil; the quick walk's Squall is swapped for his
  model and his own record from the save) gives the "Delta Attack" cut-in and "Bravery halved!" (foe BRV 9999 -> 4999). Earlier headless failures were the old test save (an AUTO stone, no R + Circle summon) and CPU-only tests.
- **Stone byte:** `record + 0x10 + 0xC6 * set + 0xBA` (set = byte `+0x773`): Squall 3 (old save) / 0x19 (new; Gaia's Wrath), the Lightning CPU 0x0A / 0x13 (CPU builder, random per run), unused sets 0xFF. (`+0xB8` was the
  wrong guess of the earlier sections; it holds a different field.) Watching the actor copy `actor +0x30C` for reads during the fight again showed none: the id is consumed at init (copied into the fighter's own state) and
  I did not find where. Fighter-struct diffs old / new save: status block, ability block and actor `+0x10B8..0x10C7` (four words, `ff ff ff ff` in the new save for Squall) differ but are not the stone.
- **Entry points seen** (gdb `break` on recompiled functions, args via ctx): the cut-in and the BRV message run through `FUN_08AE3E34` (< `FUN_08891D84` < `FUN_08A00078` < `08A02628` < `08A03BD8` < `08A07DFC` < `08A23DA8` < `08A23358` <
  `08A220F4` < `08A22978`, the per-frame battle HUD / message system, id 5 / 6 = message ids), which also calls `FUN_08AEA080` / `FUN_08AE9E2C` / `FUN_08AE3710`; these are only called while a summon is on (first-call diff: 324 new
  functions in the 1.5 s of the cut-in, most in 0x0894xxxx - 0x0897xxxx = the cut-in's own HUD / effect code, `FUN_08A5B2B4` starts actions 0x1D6 / 0x1D7 = 470 / 471, `FUN_088A9DE8` effect start). `FUN_0882FA10` (start action) is NOT
  called with a summon-specific id for the human during the cut-in (only 470).
- **Not done:** the per-side summon state (used flag, orb label, timers) is still unlocated, so no per-fighter / slot-following summon code was written. Tools added: `battle_test.py` `BT_GRID=down,right` (Player Select cursor for a
  character not in `GRID`) and `BT_PS_SHOT=<file>`; the gdb recipe above. Next step with the working repro: diff the whole battle state (actors, controller `FUN_08886C88` handlers, the HUD object at `0x089D...`) at three moments
  (before, during the cut-in, after) with the debug socket (`R` reads of 64 KB) restricted to the regions that are NOT effect / texture memory, or a gdb write-watch on the orb's HUD effect when it is re-created
  after the use (the "R+O" icon disappears after the summon: the foe's / own orb loses its label in the screenshots).

### Summonstones, seventh round (22 Nov): the request flag and the manager's entries; tag battles still do not summon
- **Switches tried (tag on, `CLONES=1`, press at 24 s): `NOCHASE_BS`, `NOCHASEPAIR`, `NOHUDLOCK`, `NOACCUI`: none restores the summon** (screens `/tmp/ttcam_sm/nc_all.png`: orb still "R+O", no cut-in).
- **Summon request flag:** the fighter's step `FUN_08B3526C` sets **bit 0x10 of actor `+0x5B3`** (byte 3 of the flags word at `+0x5B0`) when R + Circle starts the summon action (this happens in both modes: write-watch on `actor + 0x5B0`
  shows the `FUN_08B3526C` write in plain and in tag). In plain the summon manager's updater `FUN_08A23DA8` (this = `0x09AEE40C`) reads and CLEARS that bit (`byte &= ~0x10`, seen as a write by `FUN_08A23DA8`), then runs
  `FUN_08B33914` (uses `+0x10CE` -1, `+0x10D0` = 1) and the cut-in chain. **In tag battles the bit is set but never cleared: the manager does not consume it** (no write from `FUN_08A23DA8`, entry flag never set).
- **Manager data:** `this + 240` = `0x08B87DBC` (inside the battle struct, bs + 0x754), two 40-byte per-side entries: `+0` active (1), `+4` side index, `+8` "use pending" flag (1 for a frame in plain when the summon is
  taken), `+20` the side's STONE ID (Squall 0x19; CPU 0x04 / 0x03 / 0x13 ...), `+24` a second id (0x3B plain / 0x1F tag: differs between modes, unexplained), `+36` vtable `0x089CA748`. `this + 244` = `0x09AEE508`. The
  slot fighters come from `FUN_08A22C78(side)` = `*(*(0x089D6A10) + 56 + 4 * side)`; in both modes these were the retail slot fighters (`09D18110`, `09D25790`) at the sampled moments.
- **Open:** the gate that makes `FUN_08A23DA8` skip the per-side step in tag mode (its first call `FUN_08A235C0(this, flag)` returns 0 in the early frames in both modes; the gates inside it (`FUN_08A23454`, `FUN_08A07504`,
  `*(0x089D6A00 + 27128)`, `FUN_08ADFE20`) were not decoded; my gdb return-value tracer was too slow / hung the run). Suggested: run `FUN_08A235C0` / `FUN_08A23454` / `FUN_08A07504` with a conditional breakpoint
  (only the 24 s press) and compare the return values plain vs tag, and check whether the tag code's HUD hooks (`tagteam_hud.cpp` hides or re-parents parts of this manager, e.g. via the portrait / panel objects) change `this + 12`.
- No implementation of per-fighter summons yet.

### Summonstones, eighth round (22 Nov): FIXED, the human (and CPU slot fighters) summon in tag battles; cause = the round guard
- **Cause.** `FUN_08A23DA8` is not only the round-end rules step (see "Round guard"): the same per-slot step reads the fighter's summon request (bit 0x10 of `actor +0x5B3`, set by the fighter step `FUN_08B3526C` on R + Circle /
  by the AI's `FUN_08B2FB6C`), spends the use (`FUN_08B33914`) and starts the cut-in (`FUN_08A07DFC` > `08A03BD8` > ... > `08AE3E34`). The round guard (`slotactor_hook` on `FUN_08A22C78`) answered "no fighter" for every living
  slot fighter while that step ran, so in tag battles WITH extras (the guard is only active then) the step skipped the slot and a summon was never processed (the request bit stayed set, the orb kept "R+O"). Tag on without extras
  summoned fine; `PSPRECOMP_TAGTEAM_NOROUNDGUARD=1` summoned too (found by `PSPRECOMP_TAGTEAM_SUMGATE=1/2`: per-gate return values and, with `=2`, per-120-frame call counts `[SUMCNT]`: the manager `FUN_08A23DA8` ran 4320 times in a plain
  run and (almost) never in the tag run). The earlier switches (`NOCHASE_BS`, `NOCHASEPAIR`, `NOHUDLOCK`, `NOACCUI`, `XASSIST=0`, `NOXGAUGE`) changed nothing.
- **Fix** (`slotactor_hook`, `PSPRECOMP_TAGTEAM_NOSUMFIX=1` = old): a living slot fighter whose `+0x5B3 & 0x10` is set is NOT hidden from the rules step, so the summon is processed. Battle state only (the bit is set by the fighter step on every
  machine). The loss predicates still see an alive fighter, so no round end.
- **Verified (host, user's RP6 save, frozen dummy):** tag + `CLONES=1`: R + Circle at 24 s summons for the human (cut-in "Octopus Ink" / "Self-Destruct" depending on the stone; the human's orb label disappears and the Moogle summon
  icon shows on his panel; `fx1`, `fx2` with the CPU's stone removed by `PSPRECOMP_TEST_STONE=1:255`). Party battle, `SP_PARTNER=1`, `KOLIST_NAT=1 KOLIST=human:12`: Jecht is KO'd at 12 s, Squall is rebuilt into the slot, his own orb shows "R+O" and
  R + Circle at 50 s gives "Fire Arcana" (`sw1`): after a swap the new slot fighter's own stone works (the rebuild runs retail's init with his own record). `tagteam_test.py --baseline` PASS (`/tmp/ttcam_sm/reg5`); two-copy `mp_test.py`
  120 s with `TAGTEAM=1 TAGTEAM_CLONES=1`: `frames compared 3896, mismatched 0` on both copies.
- **Not done / gaps:** extras (the 2nd fighter of a side, not in the slot table) have no entry in the summon manager (`this + 240` has two per-side entries read through `FUN_08A22C78(side)` = the slot fighters) so an extra can never summon; a
  fighter keeps his own use / stone only while he is in the slot (a swapped-out slot fighter's used flag is lost with his object; the rebuilt one starts with a fresh use). The per-fighter version would need the manager's entry rewritten from
  the panel fighter on each swap / call-in and the use counter (`+0x10CE`) kept per member. CPU AI summons of slot fighters go through the same step (the CPU's cut-ins appear in the runs); extras' AI does not.

## Menu conventions of the game-layer screens

The room list's Game Type column uses the Game Type menu's words ("2 vs 2", "Free-for-all"); the log keeps the short form ("2 v 2", "FFA") that the tests read.

These hold for every screen drawn on the game layer (Mode Select, Battle Lobby, the players screens, Training's options, Watch, the
results), so they read as one set with Settings.

- **Button hints** are written in code as `"Key: action   Key: action"` (three spaces between hints) and drawn by `dissidia::hints()`
  (`menu_hints.h`; `gs_hints` / `gs_footer` in `tagteam_menu.cpp` for the menu layer). A face button is a ring with its shape, or the
  letter of the pad in use (Controls > Button Prompts, `psp_input_prompts()`), or the key on a keyboard; directions are arrows; L / R
  are caps. No screen may spell a button name in a label, a row or a dialog button.
- **A footer has four hints at most, one meaning each** ("Cross: select", never "Cross: pick / add / job / team"): what Cross does on
  the field under the cursor is shown on the row. `lobby_footer()`, `pp_footer()`, `modal_footer()`.
- **Questions** (Leave the room?, Remove this CPU?) are one dialog: two buttons with the action as the label, the safe one first and
  pre-selected, Left / Right chooses, Cross confirms, Circle cancels.
- **Circle always goes back.** On the room host's Game Type screen it hands the press to the retail room screen below, whose own Circle closes the room
  (`g_inject_circle`; the Game Type screen comes back if the room is still open 4 s later). Check: `MP_MODESEL_CIRCLE=1 tools/mp_menus.py`.
- **Row values are right-aligned** with the right arrow fixed (`la_row`), so values line up down a list. A list that scrolls shows an
  arrow at the end that has more rows (`dissidia_menu_style_list(..., more)`).
- **No text under 6 units** on the menu and result layers (`MenuLayer::min_em`; `PSPRECOMP_MENU_SMALLTEXT_OLD=1` = the old sizes).
- The Battle Lobby's rows are two groups, the battle's rules and the tag rules, with a line between them.
- The CPU fighter grid's cursor is the menus' blue; a taken fighter says who has it ("taken by P2").
- The results heading is the mode as the Mode Select named it (Team 2 vs 2, Custom, Free-for-all).
- The rows added to the start menu (Tag Team Battle, Training, Watch) use the retail rows' grey-violet on a white edge; a second
  added row that would reach the help band sits 13 units under the first instead of 16.
- Network notices (`psp_net_notice`) show 34 pixels from the top, under a screen's heading.
- No mouse / touch on these screens, by decision: the retail menus have none, so controller and keyboard are the inputs (the on-screen pad on touch devices).

## Online menu flow (5 Dec, branch tt-online-menus)
User design (5 Dec): Communications > Tag Team leads straight to the game's own Group Battle screen; the HOST picks the game type after Create Room; a JOINER never selects a mode (he takes the host's from his beacon); the room search shows each room's game type; team modes never show FFA screens, FFA never shows the side-picking screens. `PSPRECOMP_TAGTEAM_ONLINEFLOW_OLD=1` restores the old flow (Mode Select first for everybody, sides in FFA, CPU-party logic).
- **Communications list**: the Tag Team Battle row (group 2) opens the Group Battle screen at once (`menu_settings.cpp tag_row_confirm`: the list's own confirm called directly, as after the old Mode Select; no Mode Select, no injected press). Single player Battle Mode keeps its Mode Select.
- **Group Battle screen** (retail: Create Room (Custom) / Create Room (Preset) / Search for a Room): unchanged.
- **Host, Create Room**: once the room exists (`psp_adhoc_matching_hosting()`: a started host matching) the host's pad goes to the GAME TYPE screen (`tagteam_menu.cpp online_flow_tick`, run from the pad filter: Team 2 vs 2, Team 3 vs 3, Tag Duel, Free-for-all, 1 vs 1 Duel as the Mode Select offers; Cross = open the room as this type, no back). `g_room_host` is set: the lobby (mode) goes out in his beacon (bytes 40..47, host flag byte 5) and `lobby_set` / `lobby_get` / `lobby_apply` accept it before any party exists. PvE is not a type of its own: it still arises when every human is in one party.
- **Joiner, Search for a Room**: retail's list gets a "Game Type" column at its right edge (x 380..468, rows y 74 + 18 n): "2 v 2", "3 v 3", "Tag Duel", "FFA", "1 v 1", "-" for a host whose beacon carries no lobby (an older build). The room order is the order the matching layer heard the hosts (`psp_adhoc_matching_rooms`), the type is read from the host's beacon by MAC (`psp_adhoc_peer_game_data`, `dissidia_tagteam_room_type`). The joiner never sees a mode menu; in the room his lobby view is the host's beacon (`lobby_current`).
- **Team modes (2v2, 3v3, Tag Duel)**: retail's Party Select (A / B) and the setup screen with the Battle Lobby panel, as before.
- **Free-for-all** (6 Dec, replaces the 5 Dec seat card, which the user rejected on the Deck: a card over a Party Select that kept counting down): the SINGLE PLAYER players screen, online, live over the room. Retail's Party Select needs two non-empty parties, so each member joins one by the screen's own join message (`ps_screen_hook` on FUN_08A7D500 posts `FUN_08A6FC24(owner, 1, rec, 4)`, rec = `(party << 16) | member order`, traced from real joins: A 0, B 0x00010001, C 2) with the party = the parity of his agreed seat (`dissidia_tagteam_ffa_seat`: host first, the others by MAC: the same on every machine, no race). No pad bit is touched; the players screen is drawn from the first Party Select frame on, so the countdown only leads to the setup screen under it. Screen (`tagteam_menu.cpp ffao_*`, over the room): one row per team, MAIN / TAG-IN / STRENGTH, P1..P4 in the single player colours; each human is one team of up to 2 characters (his own rows of the group: MAIN = first own row, TAG-IN = second); CPU teams follow (Random / Random, strength). Roles: the HOST edits the CPU teams (Left / Right = strength of all CPUs, Square = remove a CPU team, "+ ADD CPU TEAM" = Cross) and has DONE; a MEMBER can change only his own row (Left / Right = MAIN / TAG-IN, Cross), every other row is grey. Everything is live: the humans' characters come from the members' beacons (their group rows), the CPU team count (lobby size + CPU fill) and strength from the host's lobby beacon (bytes 41..43). Picks use the game's real Player Select: the setup screen's own Cross step on the member's row (`add_cpu_direct`, the same direct call as Add CPU, no press; row = his first / second own row or the next free row). DONE (needs 2+ humans, everybody with a MAIN) opens the host's Battle Lobby (lobby byte 6 bit 4 = busy: members see "The host is setting up the match..."); closing it sets the go flag (bit 3): everybody (members at once, the host 1.8 s later) enters battle with the list's own Enter Battle step (`sp_enter_battle`), a "Starting the battle..." card until retail leaves. Limits: at most 4 teams (the battle's free-for-all is 3 or 4 fighters; the host's team count 3 / 4 = `g_ffa` with CPU fill), CPU teams are Random mains. `PSPRECOMP_TAGTEAM_FFAMENU_OLD=1` (or ONLINEFLOW_OLD) = the old sides flow. Tests: `mp_menus.py --mode ffa --battle [--n 3] [--cpus 1] [--tag]`; `mp_fast.py --mode ffa` keeps the old sides (it sets FFAMENU_OLD unless `MP_FFA_MENU=1`). **Jobs (6 Dec)**: retail's Job Settings (R on the setup screen: a job per party position) stores the job as byte 2 of the setup screen's row table entry (`0x09B6E056 + 58 * party + 6 * row`: owner, character, JOB, level, ...; 0 = Freelancer, ids = `kJob` of tagteam_vs.cpp) and carries it into the battle's team record (ids at `0x09AFDFB0 + 0x25 + 0x38 * side`, the jobs 5 bytes after them: logged as `[JOBS]`, the same on every machine; the job powers / VS tags read it). The FFA JOB field writes that byte on both of the human's rows and sends the job in his beacon (byte 27) so every players screen shows it live. The retail Job Settings screen's entry point was not found (its jobs are locked on a fresh save: only Freelancer), so the field cycles all 16 ids with our own English name table (a game name table is not loaded); team modes keep retail's R Job Settings on the setup screen unchanged. Also in this round: a loading bar (members seated, then the screen's countdown, read only) replaces the preparing text; the FFA Battle Lobby has no TEAMS row; the FFA lobby's Assist defaults to On and the host's choice is honoured online (`PSPRECOMP_TAGTEAM_FFAASSIST_OLD=1` = old). **Round 4 (6 Dec)**: (1) the FFA Battle Lobby has no CPU FILL, STRENGTH or ALL CPUs rows (rows 6/7/9 hidden online); the per-team STRENGTH column of the players screen is the one strength control (the lobby's ALL CPUs was the same byte). (2) Jobs are per fighter: MAIN | JOB | TAG-IN | JOB | STRENGTH, each job field writes byte 2 of ITS row; a help line under the rows gives the job's effect from the game's own job-power texts (`kFfaoFx`, same as tagteam.cpp `kFxText`). The host draws one random job per CPU team when the players screen opens (beacon bytes 30..33, so every machine has the same) and `setup` copies them into the battle's team record slots that no human gave a job (record job byte 255). (3) Players are numbered by seat order (host P1, then by MAC) on the players screen, lobby, VS, HUD and the result screen (`ffa_seat_of_fid`, the result slot too). (4) The result screen runs about 2.5x quicker (tagteam_result.cpp kRow0/kRowStep/kSlide/kCount). (5) Text is "Every fighter for themselves".
- **Single player writers off in the room**: `dissidia_tagteam_sp_mode()` is false while a matching exists or the machine is a room host (it was true in the transient groups of the Group Battle, so the single player FFA record writers ran in the online room).
- **Tests**: `tools/mp_menus.py --work W --mode team2|team3|tagduel|ffa [--battle] [--same-party for FFA] [--menus]`: two copies, event-driven presses, screenshots of every screen (`--menus` also walks title > Communications > the Tag Team row, ~4 min). `tools/mp_fast.py` keeps working: the fast start sets the host's lobby through settings.ini and skips the in-room Mode Select (`PSPRECOMP_TEST_FAST_COMM_TAG` without `PSPRECOMP_TTMENUS_TEST`).

## Mode select, full-screen lobby, Free-for-all players (22 Nov, tree ttfa; host-verified, headless)
User feedback on the single player lobby: the lobby must be a step of the flow (after Party Select, before the final screen), full screen and opaque; the mode must be its own menu right after choosing Tag Team Battle; the
Free-for-all needs its own player setup (players, characters, teams clear).
- **Flow (single player, 22 Dec):** MODE SELECT, then the ONLINE players screen (`sps_open` / `ps_frame`, `[SPSHARED]`): the team modes set the Battle Lobby first and Done starts the battle; the Free-for-all picks first and Done opens the Battle Lobby. The battle is built from a plan of both teams (`g_sp_plan`; a CPU on Random gets a fighter nobody has). `PSPRECOMP_TAGTEAM_SPSHARED_OLD=1`: the flow below.
- **The offline Free-for-all and Custom run on the online seat rules (25 Dec, branch ffa-offline, `g_ffa_solo`):** you are seat 0, the CPUs the seats after it, up to six. At the battle's setup
  `ffa_solo_begin` makes the player list the seat code reads (`g_snap`) with only you in it and takes your lobby as the shared rules (`host_battle_rules`, the online host's own code). `comms_battle()` = the seat
  rules are on (also offline), `net_battle()` = other machines are in the battle (never offline): everything that sends, waits for or reads another machine asks `net_battle()`. No room, no lock-step, no retail
  communications menu; the only socket is the one the game opens itself after the save load, in every mode. `PSPRECOMP_TAGTEAM_FFASOLO_OLD=1`: the four-player Free-for-all of before, no Custom row.
  - Team 1 vs 1 / 2 vs 2 / 3 vs 3 run on the seat rules too (26 Dec, user: "all offline modes should have tag-in options like online"): 2, 4 or 6 seats in two teams, the first CPU always an enemy (it is the
    second slot fighter). The plan of both teams (`g_sp_plan`) and its rules are kept for split screen and for `PSPRECOMP_TAGTEAM_PRESETSOLO_OLD=1` (`dissidia_tagteam_sp_plan_rules`).
  - With two or more LOCAL PLAYERS (split screen) the seat rules are off (`dissidia_tagteam_ffasolo_on`): the views and pads of split screen do not run in a `comms_battle()`. The tag-in rows are hidden then, the
    Free-for-all has four fighters, and Custom has no LOCAL PLAYERS row. (25-26 Dec the seat rules had switched the split Free-for-all off.)
  - Lobby rows offline: TAG-IN, TAG COOLDOWN, TAG COST, TAG TIMING, BANTER INTRO; in Custom also ON STAGE and FIGHTERS. Custom has its lobby before the picks, as online.
  - Your team record is side 0; side 1's record is CPU row 0 (the second slot fighter), the other CPUs are extras. The tag-in menu reads SELECT from the local pad (`dissidia_tagteam_solo_buttons`).
  - CPUs tag in by choice (`solo_cpu_think`, offline only): under 40 % HP, able to act, the lobby's cooldown, cost and KO-only rule as for you, and only for a fighter with more HP. The one that goes out keeps its HP
    and is the CPU's next fighter. `PSPRECOMP_TAGTEAM_CPUTAGIN_OLD=1`: only when they fall, as online.
  - With seats waiting (ON STAGE below the number of seats) your own next fighter comes in before a waiting team mate, and your tag-in menu lists only your own fighters: online the other player would take over, offline
    you would only watch. The CPUs of your team take your slot when you have nobody left.
- **Old flow (single player):** Battle Mode > Tag Team Battle > **MODE SELECT** (1 vs 1 Duel, Team 2 vs 2, Team 3 vs 3, Tag Duel, Free-for-all; Up/Down, Cross, Circle = back) > Quick Battle Party Select > **FREE-FOR-ALL players** (only for
  Free-for-all) > **BATTLE LOBBY** (shown automatically once per entry, Cross / Circle = on to the Tournament screen) > the Tournament screen with Enter Battle. Select on a row of that screen reopens the lobby (its MODE row can still change the
  mode; with Free-for-all it has a PLAYERS row that opens the player setup). Communications > Tag Team Battle shows the same mode select first (the choice seeds the lobby the host starts with; the host's `lobby_apply` now also runs when the
  lobby existed before the room: `applied` flag in `gb_setup_frame`); Communications was not walked headless (only the debug-switch route of mp_test).
- **Mode select mechanics** (`menu_settings.cpp` `tag_row_confirm`, `tagteam_menu.cpp` `modesel_frame`): a confirm on the Tag Team Battle row no longer starts the game: the overlay takes the pad (the pad filter returns 0 while it is up), the start menu's
  update (`sub_tick_hook` / `main_tick_hook`) is skipped. Cross: the lobby gets the mode (`dissidia_tagteam_lobby_set`), the cursor index is set to the target row and a Cross press is injected after the dialog hold (`g_inject_late`) so the game's
  own confirm runs; `g_ms_go` keeps the Tag Team Battle mode on for that confirm. Circle: mode off, back in the list. `PSPRECOMP_TAGTEAM_NOMODESEL=1` = the old direct start (the lobby then opens on the Tournament screen as before).
- **Look** (`gs_*` helpers): opaque full-screen pale lavender background like the Tournament screen, navy title band, the menus' blue selection band with white text, idle rows with a thin line, navy button bar, white cards with a thin border.
  The lobby, the mode select, the Free-for-all setup and its character list all use it (fonts are the layer's bold UI font, not the game's own).
- **Free-for-all player setup** (single player; `tagteam_menu.cpp` `ffa_screen`, state in `tagteam.cpp` `g_ffa_cfg`): four players P1..P4 in blue / red / green / orange cards. P1 = you: his main and tag-in are the first two rows of the party chosen in Party Select
  (read-only here). P2..P4: TYPE (CPU / Off; P2 is always there: it is round 1's enemy), MAIN (a roster list, entry 0 = Random), TAG-IN, STRENGTH 1-9. Up/Down = player, Left/Right = field, Cross = change, Circle / Select = done.
  Applied at the battle: P2's main is forced into the CPU side's fighter record (charId, model id, 1-on-1 team struct) every poll before the loading screen by `dissidia_walk_filter` (`force_cpu_char`, the same fields as the test CHAR_SWAP) and
  its strength is written into round 1's tier byte (`sp_write_round`); P3 = the human side's extra, P4 = the enemy side's extra (`sp_ffa_slot_char` in the extras loop: explicit main, else a Random pick of CPU fill's picker with the slot's strength;
  an Off slot gets no fighter). Their CPU records come from `make_sp_fill_record` (strength per character in `g_sp_char_str`). A Debug / env free-for-all (`PSPRECOMP_TAGTEAM_FFA`) or `PSPRECOMP_TAGTEAM_FFA_NOSLOTS=1` keeps the old behaviour.
  **Not done:** the tag-in characters are stored and shown only (a fallen fighter in a free-for-all stays down as before); P1's characters cannot be picked on this screen; online Free-for-all keeps the room's players (+ CPU fill), no player setup screen yet.
- **Evidence** (`~/dissidia/tt/ttfa_f1` mode select shots, `ttfa_f2` flow with Team 3 vs 3 (lobby `step_01_shot.png`, then the battle with 2 enemy extras), `ttfa_f3` Free-for-all: P2 Firion (forced, log `enemy fighter of round 1: charId 31 -> 3`, the battle's
  portrait / fighter are Firion), P3 random Kefka strength 8, P4 Garland: 4 fighters (`step_30_shot.png` = the player setup, `watch_07.png` = the fight); `ttfa_f4` Team 2 vs 2 flow). Plain Quick Battle: retail 1v1 (`ttfa_q2`, no tag lines).
  `tagteam_test.py --baseline` PASS (`ttfa_reg2`); two-copy `mp_test.py` 150 s (debug switch): `[NETSYNC]` 4800 frames compared, 0 mismatched. Walks: `tests/replays/tagteam_flow_{modesel,team2,team3,ffa}_walk.txt` (generated from sp_setup_walk: mode select keys inserted after the Tag Team Battle confirm).
### Batch thirty-six (25 Nov): no forced cursor, faster tag menus, Party Select never shown (tree ttffares3, branch tt-ffares3)
- **Nudge removed.** The Down + Up injected after the lobby closed (`g_nudge`, Batch twenty-three) is gone for good (no env flag): the setup screen's stage preview is not refreshed any more (it follows the cursor row; not checked whether it now shows the old stage after a lobby stage change).
- **Delays found and cut** (host, 30 fps, `~/dissidia/tt/s2/ttffares3/flow.py` + `tm.py`, log timestamps): the FFA scripted pass (Party Select > CPU Select > setup, `g_script_t`) waited 220 polls (7 s at 30 fps) for Party Select, which is up after ~0.5 s, and spaced its presses 120 polls (4 s) apart:
  **lobby Cross > setup screen + Enter Battle: 24.4 s before, 6.7 s now** (first press after 40 polls, spacing x0.3; `PSPRECOMP_TAGTEAM_SCRIPT_WAIT`, `_SCRIPT_SCALE`; `PSPRECOMP_TAGTEAM_SLOWMENU=1` = all old values). Hop to CPU Select from the players screen: ~3.2 s (measured with screenshots every 0.25 s). Also cut: the re-arm check after backing out (500 > 120 ms), the Mode Select's frozen layer over the next screen
  (450 > 150 ms), the sub-list re-opening gap (0.25 > 0.12 s). Retail's own transitions measured with the same tool: main menu > Battle Mode list 0.03 s, list > Party Select 0.2 s, Party Select <> CPU Select 0.45 s.
- **Party Select never on screen**: while the script runs (from the Mode Select's confirm) the players screen's background with "Opening the character select..." / "Starting the battle..." is drawn over retail's screens each poll (`PSPRECOMP_TAGTEAM_FFA_NOCOVER=1`: off); seen in a 0.25 s screenshot series: players > Mode Select frame (frozen layer) > cover > CPU Select, no Party Select.
- **NOT done: the real Player Select (1-on-1, LOOK / SET, "Play as this character?") per pick.** Every field still opens the CPU Select grid (Batch twenty-nine). Reaching Player Select without pad presses needs retail's open step (the Battle Mode list's row 0 target = Quick Battle 1-on-1 opens it from the Mode Select by writing the row index, the same way the tag modes do) AND its confirm / pick storage to come back
  to the players screen without Circle presses: not located (a RAM diff across the YES confirm showed only noise; the pick lives in the 1-on-1 route's own state, the battle record is only filled at Enter Battle). CPU fighters' and tag-ins' looks: not done.

### Batch forty-three (26 Nov, tree ttbartz, branch tt-bartzfreeze): the Customization screen froze with the Bartz D1 moves installed

- **Report.** RP6, Bartz > "Check abilities and equipment?" > YES > the tab list, then Cross on Abilities: frozen picture, no more `[FPS]` lines, no pad lines. The log (`rp6_bartz_custom_1123_1056.log`, 9,266 lines) ends with `sceIoLseek(fd=4 ... offset 0x10846800)` and 368 `[atrac3plus] Invalid start bit / Invalid number of transmitted units / Channel unit extension ...` lines (the decoder fed garbage).
- **Cause.** Not the music, not tag team, not the D1 moves themselves. `0x10846800` is the middle of `voice/en/event/up07/up07_103_430ca.at3`, a story voice, not anything the Abilities screen asks for. The screen loads `text/en/mess_pk_customize_ability_0.bin`, which the D1 mod makes bigger (283,344 B, was 281,840), so it is relocated to virtual sectors past the end of PACKAGE.BIN. The user's mods folder also had the 4,282 PNGs of the HD texture pack (`mods/texpacks/recomp-hd/`): `package_mods.cpp` skipped only `textures/`, so each PNG became a NEW package entry and took virtual sectors (and the ones over the index buffer's room were dropped but had already taken theirs). The ability text landed at `0x90846800`, above 2 GiB; the game keeps only 20 bits of a sector, seeks to `0x10846800` (bit 31 lost) and loads a voice file as the text pack. Everything after that is garbage (the ATRAC decoder lines are most likely the music / voice stream chewing on the wrong data; not traced further). It needs both the grown text and a big mods folder: with only the Bartz files the text sits at `0x3E6E3000` and works, which is why it showed up only on the RP6 setup.
- **Reproduced on the host.** Sparse fake PNGs with the sizes from the device log (`mods/texpacks/recomp-hd/*`, 4,281 files, 1.3 GB apparent) next to the Bartz mod folder: same `WARNING: too many NEW entries ... keeping the first 2011 of 4282`, same 2020 overrides, Customization > Bartz > YES > Cross on Abilities gives the same `lseek ... 0x10846800`, a blank screen, `[atrac3plus]` errors after a few seconds, game thread alive but never drawing again (old binary, `~/dissidia/tt/s2/ttbartz/r2`).
- **Fix** (`package_mods.cpp`, `package_mods.h`). (1) `texpacks/` is skipped like `textures/` (never a game path; installed packs are served by name). (2) NEW entries get their virtual sectors after every real override and only when kept (dropped ones no longer take space). (3) `kMaxPackageBytes` = 2 GiB: an override that would not fit below it is skipped (the retail file stays) and a NEW entry is dropped, each with a `[MODS] skip ...` / `dropped NEW entry (no room below 2 GiB ...)` line; the online-pack `add_override` refuses likewise. (4) New log line `[MODS] served files end at package offset N B (the game addresses up to 2147483648 B)` (a `WARNING` instead when over), so the next freeze of this kind shows at the top of the log. `PSPRECOMP_MODS_OLD2GIB=1` = the old layout (texture packs indexed, no limit): reproduces the freeze.
- **Test.** Host unit test `tests/test_package_mods.cpp` (new section: 3 GB of sparse texpacks leave no override, 2.4 GB of NEW entries are cut below 2 GiB while the relocated real override keeps its place) ALL PASSED (build it by hand with `-I runtime/include`, `run_package_mods_test.sh` is stale for the hooks half). Headless game (`tt/s2/ttbartz/*.sh`, driver: start the game with the mods folder, press Cross, Cross, Triangle, Down, Right, Right, Cross, Cross, Cross): with the fix, `r3`: ability text read at `0x3E6E3000`, the Abilities screen, the Offensive Abilities / Bravery / HP lists, then all seven tabs (Abilities, Equipment, Accessories, Summons, Assist, Adjust Level, Shop) open and close, 0 `[atrac3plus]` lines. Bartz mod switched off (`#off#` in `retail_moves.txt`, `r4`): the Customization screen comes up and runs, 0 errors. Only the main menu's Triangle (Customization) entry was driven; the Customization key of the tag menus' Player Select was not tested separately (same screen).
- **Not verified:** on the RP6 itself (the phone's mods folder with the real pack).

### KO swap: a model block moves whole when the layouts differ

`content_swap_raw` exchanges the blocks of two same-character fighters word by word: numbers move, pointers into the blocks are translated, pointers to anything else stay with their address. The model (graphics
entry +12, in the 0x9860-byte block) starts at the next 64-byte boundary, so its offset in the two blocks can differ by 16, 32 or 48 bytes. The words of the pair then do not match: the motion slots (table
+28, 48 bytes each) kept their old address's tracks pointer (+4), so every motion of both fighters played another motion's tracks, and slot 0 could get a matrix number as pointer, on which the motion
player `FUN_089B1994` ran over its own stack and never returned (seen 0.0 s after a human's KO in 3v3). In a block whose model offsets differ, pointers to shared data now move with the rest (both
fighters use the same motion data). Log `[TAGTEAM] swap: model layouts N bytes apart, B of M motions with different tracks`. Opt-out `PSPRECOMP_TAGTEAM_SWAPSHIFT_OLD=1`. Check `sp_swap_tracks`.

### Batch forty-six (26 Nov, tree ttcfx, branch tt-chasefx): chase slow motion for the chasers only - the rest of the global-step readers
User: during chases the effects and timers (hit / particle effects of the others, summon / assist timers, the battle clock, EX / assist gauge fill, HUD animations, sounds) still slowed for everybody; only the two chasers' own things should be slow, 1-on-1 exactly retail.
- **Cause.** Batch thirty-seven only compensated the actor step (`FUN_08838300`). 131 other functions (146 sites; found by scanning the generated code for `lui 0x089D / +24236`) read the global step `0x089D5EAC` directly or take it as the `dt` they hand on: the battle main `FUN_0888C048` (it advances the battle clock, `bs + 96`, and runs the finish machine), the battle controller `FUN_08886C88` (side modules, hit handling, EX / assist gauge handlers), the fighters' state machines (`08B37604`, `08B37BCC`, `08851974`, `0880A9E8` ...), the gauge ticks, timers (`08AE0D70`, `08AE0E0C`), the scene / 2D / effect managers (`088A2324`, `088A6028` effect handle, `088A973C`, `08851D30..0885B010`) and so on. All of them ran at 0.05 / 0.133 of normal speed for the whole battle during a chase (measured: the battle clock advanced +0.05 / +0.133 per frame instead of +2.0).
- **Fix** (`tagteam.cpp`, "chasefx" block next to `chase_other_scale`). Those functions are hooked (`kGsAddr`, one template hook per address, installed at battle setup next to the lock hooks, overlay addresses delegate to the menu / extra overlay when the battle overlay is not resident). While a chase runs and the option is on, a call whose subject is not a chaser runs with the global step written to `other` (what the step would be without channel 1, `chase_other_scale`), then the retail value is written back. Subject = the first argument, or its words +0 / +4 / +8 (handlers keep their owner at +8, objects their actor at +0), followed up to three master links (`+0x1108`), compared with the two chasers and their assist actors by address range (`gs_inside_member`, an actor object is 0x1400 bytes); anything inside the chase controller's own memory is a chaser's. A chaser's call nested inside a swapped call gets the retail step back for its duration (`g_gs_depth`, `g_gs_slowG`); `dissidia_tt_chase_actor_scale` returns slow / normal against the live step so an actor's step is the same inside or outside a swap. Effect handles (`088A6028`, `088A62A8`, no owner word): normal step when within 3.5 m of a fighter that is not a chaser (a hit / aura / trail of that fighter), else retail (the chase's own effects: speed lines, camera-bound ones). Battle state only (chase controller, positions, channel values, the host's option): the same on every machine, lock-step safe; nothing runs when `chase_other_scale` is 1 (no chase, option "Everyone (retail)", not a tag battle), so 1-on-1 is untouched. Not hooked on purpose: the cameras, the chase controller, the EX Burst code (hooking them stalled the intro; they keep reading the live step).
- **Opt-out.** `PSPRECOMP_TAGTEAM_CHASEFX_OLD=1` = batch thirty-seven behaviour (only actors compensated). The lobby option "CHASE SLOW: Everyone (retail)" turns the whole thing off as before.
- **Tests / aids.** `PSPRECOMP_TAGTEAM_CHASEFX_RATE=1`: per frame in a slow state, `[CHASEFX] rate t= ch1 clock +<ticks>` (battle clock advance); `PSPRECOMP_TAGTEAM_CHASEFX_LOG=1`: at the end of each chase a table per hooked function (calls | kept retail as a chaser's / run at the normal step / kept retail inside a swapped call | retail step, normal step | calls that advanced the clock) and the first decision for every effect handle (`effect handle ... nearest fighter ... m -> ...`); `PSPRECOMP_TAGTEAM_CHASEFX_PROBE=1` the same table (older probe name). Test: `~/dissidia/tt/s2/chase_run.sh`-style forced chase (`/tmp/cfx_run.sh`: `FORCECHASE=enemy2 FORCECHASE_HUMAN=1 FORCECHASE_AT=10,18`, `CHASESTEPLOG`), headless 2v2.
- **Measured** (`~/dissidia/tt/cfx_ba_old` = `CHASEFX_OLD=1`, `cfx_ba_new`): battle clock per frame in the slow states: old 0.0500 x 22, 0.1333 x 150, new 2.0000 x 70 (all). Fighters (`[CHSTEP]`): chasers in the chase 0.05 / 0.133 (chased) and 2.0 (clock-raised chaser) in both; fighters outside 2.0 in both. Function table (`cfx_new5`): `0888C048` 31 / 31 run at the normal step, effect handle / fighters' machines swapped for the non-chasers and kept retail for the chasers (`08B37604`, `0880A9E8`, `08851974` 50 / 50), gauge handlers kept retail inside for the chasers. State timeline of the chase controller as before (2 -> 4 -> 5 -> 7 -> 8; durations 0.033 / 0.1-0.27 / 0.33-1.0 / 0.067-0.13 s in old and new runs alike; the fights differ from run to run, the AI is not deterministic). Screenshots: `~/dissidia/tt/cfx_before_after.png` (top before, bottom after, 8.4 s - 9.1 s into the second chase; different fights).
- **Not verified / open:** sounds (no function of the sound engine reads the step in the generated code, so they were not slowed by this; not listened to); effects spawned by a non-chaser at more than 3.5 m from every fighter, or by a chaser away from the pair, are classified by position only (an owner word was not found); a hit effect of the others was not produced in the headless runs (the AI of the other pair stood still during the forced chases), only the decision for the chase's own effect handle was logged; 60 / 120 fps logic (`other / G` is exact only with the 30 Hz logic step, as in batch thirty-seven); no device, no online two-copy run beyond the regression.

### Batch fifty-six (26 Nov, tree ttlockfix, branch tt-lockfix): lock after a KO, assists as lock target, same-side break misroute, extras' repeat break, lock indicator
- **1. Lock-on after an enemy dies (found, reproduced).** Headless FFA, `PSPRECOMP_TAGTEAM_KOLIST=cpu:25 KOLIST_NAT=1` (the human's locked foe, slotC, KO'd at 25 s): with the old build NOTHING touches the human's lock afterwards (`PSPRECOMP_TAGTEAM_LOCKGOV_OLD=1`: no `[LOCKCHG]` line after the KO; lock block target, `+0x2FC`, `+0x300` and the camera foe `+0x8B4` all stay on the dead fighter, so facing / attack target / camera are on the corpse until the player cycles). Retail has no answer in FFA. `aim_fix` only fills a ZERO target of a pad-driven fighter and the camera sync only follows a living other-side foe.
- **Fix** (`lock_govern`, `lock_word_bad`, frame hook after `ai_target`): for every pad-driven fighter the lock block's answer, `+0x2FC`, `+0x300` and the override `+252` are checked each frame; a target that is dead / down / off the stage (|x| or |z| >= 1000, y < -20) / an ally in a team battle / an assist actor / a parked Assist Off partner is replaced by the previous valid lock (`g_lockmem`; for a parked partner its assist actor X), else the NEAREST living enemy (retail's own choice is unknown). `+0x2FC`, `+0x300`, the cycle state, the mode handler selector and the local human's camera foe are written together; a bad override is cleared so L / R work (`[LOCKFIX]`). Not during an EX Burst, a chase, a rebuild. Host (`~/dissidia/tt/s2/ttlockfix/k_new` vs `k_old`): KO at 25.00 s -> `[LOCKFIX] ... is bad (dead) -> extraE` and `[LOCKCHG] ... agree 1 ... reason governor` in the same frame, camera moved with it. `PSPRECOMP_TAGTEAM_LOCKGOV_OLD=1` = old.
- **2. Assist actors as the lock target (NOT reproduced).** In 2v2 headless (human locks, calls assists with R+CIRCLE; Assist Normal `n1`, Partner = `PSPRECOMP_TAGTEAM_ASSIST=0` `o1`) the human's lock never moved onto an assist and `[LOCKCHG]` never showed one (the human's lock did not change at all in those runs, so this is weak evidence). Covered instead: the governor treats an assist actor (`+0x542 != 0`) as invalid; an Assist Off stand-in X is valid ONLY when the player's remembered lock is its parked partner (the user's rule: the lock goes to X only if he was locked on the partner and back with it; `ao8_retarget` moves it, the governor is the backstop); the L / R cycle (`other_enemy`, `ffa_others`) no longer offers a parked partner (`lock_parked_hidden`) unless the cycle is on it right now (before, the 2nd candidate was the parked partner's assist actor X). `PSPRECOMP_TAGTEAM_LOCK_PARKED_OLD=1` = old. Open: a retail path that writes an override on an assist (never seen): the next device log shows it in `[LOCKCHG]` (`ASSIST`, `reason`).
- **`[LOCKCHG]` log** (always on, `PSPRECOMP_TAGTEAM_LOCKCHG=0` off, 800 lines a battle): `t who (local human): lock a->b (kind) tgt2FC a->b (kind) foe a->b (kind) cam a->b override a->b mode cyc | agree 0|1 facing-err deg | reason`; kind = foe / ASSIST / standin-assist / DEAD / PARKED / ALLY / none; reason = what our code noted since the last poll (`L-press`, `target-refresh`, `ao8-follow`, `our-lock-mode`, `governor`) or `retail/unknown`.
- **3a. The extras' "REPEAT" breaks were a log artefact.** `brk_poll` read `g_xbroken` AFTER the hit hook had marked the extra in the frame of the break, so a first break printed `already_broken_or_refill 1 REPEAT` (rp6_lock_assist_1126_1354 t=26.11: BRV 210 -> 0 from state 0; t=53.08: 7 -> 0 after a full recovery to 1065 at 40.08 = two real, separate breaks). Now the previous frame's mark / handler state decide.
- **3b. Rule for extras.** `xbreak_guard` also treats an extra whose handler is in state 3 / 4 with BRV below base as broken (marks it, gives hits' BRV loss back) even if no mark exists. `PSPRECOMP_TAGTEAM_XBREAK_STATE_OLD=1` = marks only. Slot fighters: batch fifty-four's rule.
- **4. A same-side hit broke the OPPOSING slot fighter (rp6_chaos_break_1126_1359 t=164.98, "I attack Emperor and Chaos breaks on every hit").** The reaction of a hit on a same-side extra arrives in the handler of the attacker's opponent side (slotC) 1-2 frames BEFORE the hit registers (`[BRKEVT] ... attacker - (hit -1 frames ago) BRV 1030 -> 1030`), so `booked_extra_victim` found nothing and retail's handler broke Chaos. Reproduced headless: FFA, human locked on his same-side extra (`PSPRECOMP_TAGTEAM_TESTLOCKOTHER=12 PSPRECOMP_TAGTEAM_TESTLOCKSAME=1`, CIRCLE spam `q_hit.txt`) plus `PSPRECOMP_TAGTEAM_TEST_NOBOOK=1` (the booking misses the hit): old (`BREAK_SAMESIDE_OLD=1`, run `m_old`): Chaos broken at 59.17, 62.17, 64.93 with BRV unchanged, attacker `-`, extraP `BRV0 SAME-SIDE` in the same frame = the user's lines; new (`m_new`): `[BRKSKIP] reaction in slotC's handler routed to extraP (its attacker slotH hit it 1 frames ago, same side)`, only extraP breaks. Fix (`brk_samesideX`, `hitreact2_hook`): a reaction in a slot handler with no registered hit on its owner in 10 frames, while an attacker of the other side hit a fighter of its OWN side (an extra with a handler) within 16 frames and was not aiming at the owner, is booked on that extra (its own handler, the extras' break rules). `hit_attackers` now also lists the called assists (kind 1: the slot fighters' `+0x1108`, the extras' own) so their hits are attributed (`PSPRECOMP_TAGTEAM_ASSISTHIT_OLD=1` = old list). `PSPRECOMP_TAGTEAM_BREAK_SAMESIDE_OLD=1` = old. Without `TEST_NOBOOK` the natural headless hits were booked right (`s_new` / `s_old`), the user's timing (reaction before registration) is what the aid forces. The user's assist (called 3 s earlier) was not the cause by itself; an assist hitting the same-side extra was not run separately.
- **5. Lock indicator ("who is targeting you") in 2v2** (`lockind_update`): an enemy now counts when its target word `+0x2FC` OR foe word `+0x300` names the player's fighter (or his slot fighter while another is on the big panel). The cause of "only after my partner dies" was NOT found (headless natural 2v2 with the partner alive shows `[LOCKIND] 2 enemies have the player's fighter as target`); the broader read is the attempted fix. `PSPRECOMP_TAGTEAM_LOCKIND_OLD=1` = `+0x2FC` only. Verify on a device.
- **Test aids**: `TESTLOCKSAME=1` (with `TESTLOCKOTHER`), `TEST_NOBOOK=1`. Runs in `~/dissidia/tt/s2/ttlockfix/`. All new code reads battle state only (no clock / RNG): lock-step safe by design, no two-copy run. Not done: device.

### Batch forty-six (27 Nov, tree ttforfeit, branch tt-forfeitleave): forfeit leave watchdog
- **Symptom**: forfeit confirmed (pause menu), `[TTPAUSE] frame N: this player forfeits, the battle is left` + `[NET] You forfeited the match.`, yet the machine stayed in the battle (AI play went on, no `battle phase 3 -> 8`, no `[ADHOC] left group`), on both machines.
- **What the leave is**: the hook sets the net object's F_QUIT flag (+16 bit 4) and quit frame (+12) and returns 3; retail's own battle flow then goes to phase 8 (teardown, back to the setup / room). Retail's caller FUN_08907F14 only tests the result for 1 (wait); the actual leave check is elsewhere in retail and was not located.
- **Reproduction**: `tools/mp_forfeit.py` (two LAN copies, 2v2, Start > Forfeit > YES through the debug socket; `--who`, `--then`, `--reg` slot takes, `--env-a/--env-b`). Early forfeit, forfeit after a slot take (frame 1882), forfeit in a desynced match (`PSPRECOMP_NET_PERTURB=300`, frame 1508), and a 120 s match all left at once (`battle phase 3 -> 8`, teardown). The user's case (450 s, desynced from 335, direct/relay network) did NOT reproduce; the cause there is unknown.
- **Fix (safety net)**: after the leave the dispatcher keeps being called; if 90 calls later the battle is still in phase 3, `[TTPAUSE] ... the leave is forced (phase 8)` writes phase 8 (same state retail reaches itself). Local to the leaving machine, no lock-step state touched; the other machines still apply the forfeit at the same frame. Also armed for the lost-peer timeout leave.
- **Env**: `PSPRECOMP_TTPAUSE_LEAVE_OLD=1` no watchdog; `PSPRECOMP_TTPAUSE_LEAVE_TEST=1` test aid, the quit flag is not set (retail never leaves).
- **Test**: with LEAVE_TEST the watchdog fired at frame 630 (quit at 556) and the battle tore down (`phase 3 -> 8`, `[MEMSUM] at the teardown`, back to setup); logs `~/dissidia/tt/s2/ff_wd/`. Second player forfeiting: the first leaving ends the 2-machine group, so the other copy leaves with it. Not tested: devices, 3+ machines.
## Team model (ffa-nteams, 2 Dec)

`runtime/tagteam_teams.h`: `TeamModel { n, team[kMaxPlayers], nteams }`. Player index = Free-for-all player number (0 you, 1 P2, 2 P3, 3 P4, ...). `parse("0,0,1,1", n, m)` renumbers ids by first appearance, needs >= n numbers and >= 2 teams, else the default (`[TEAMS] ... unusable` in the log). Source of the assignment, single player custom FFA only: `dissidia_tagteam_ffa_teams_set(team, count)` (the set-up), else `PSPRECOMP_TAGTEAM_TEAMS`, else default; online battles (`comms_battle()`) always the default, so every machine agrees. `[TEAMS] 4 players, 2 teams: 0,0,1,1 (assigned)` is logged per battle.

Fighter -> player: single player custom set-up `ffa_player_of` (owner map by character), else `ffa_fid_of` (game side + position). Fighter -> team: `fighter_team(a)` (outside FFA: the game side). Unknown fighters are teams of their own.

Changed places in `runtime/tagteam.cpp` (all FFA-only unless said; `PSPRECOMP_TAGTEAM_TEAMS_OLD=1` restores the old for 1, 3, 4):
1. `team_model()`, `fighter_team()`, `ffa_team_player()`, `allies()`; `foes()` (and so `xfoes()`) use the team test: every CPU targeting, lock cycle, assist, EX Burst, break, friendly-fire and AI score site that already called `foes()` follows the model.
2. Side-compare sites replaced by `foes()`: assist anchor distance bias, `slot_enemy`, lock fallback list, rebuild foe, overhead-panel ally / enemy split, camera foe check (+ reticle fix), chase foe, test aid `enemy2` picker left alone.
3. `g_fsb[kMaxPlayers]` (reserve book per player), `g_ffa_main`, `g_ffa_tag*`, `ffa_owner_set` sized by `kMaxPlayers`; the tag-in config rows stay P1 + 3 CPU rows (`ffa_tag_peek` still p <= 3).
4. `ffa_keep(a)`: a fall is kept while fighters of >= 2 different teams remain without `a` (the human counts while in or while his tag-in is to come). `ffa_teams_in()` = teams with a fighter standing or a tag-in pending.
5. KO flow (`ffa_no_takeover()`): single player FFA never swaps a same-game-side extra into a fallen slot fighter's place (his own tag-in, else out for good): the retail-side "team mate" is not a team mate.
6. Decided by the model: new tick in `ko_oneround` (after the `g_ffa_down` loop) ends the match when only one team is left (e.g. teams 0,0,1,1 with both slot fighters on the winning team, where no slot fall ever decided); `group_decided` takes the winner from `ffa_teams_in` / the tick (`g_ffa_win_team`) and `g_ffa_human_lost = team(human) != winner`.
7. Result: `FfaResRow::team`, `FfaResult::win_team`; rows of a team stand together and share a place; `you_won` = your team won (online: first row as before).
8. Test aids: `PSPRECOMP_TAGTEAM_TEAMS_AUDIT=1` (`[TEAMSAUDIT]` per fighter every 3 s: player, team, target, `ALLY-TARGETED` flag), `PSPRECOMP_TAGTEAM_TEST_FFANOTAG=1` (no CPU player has a tag-in: a fall is final).
Known: in the first seconds (intro) the two retail slot fighters still hold each other as lock target (retail's 2-side pairing before the extras exist), even when teamed; from the first fight frame the audit shows no ally targets.

Online layout (3 Dec, branch lobby-rework, merged to main): the host's lobby carries `LobbyCfg::teams` (packed byte, `teams_pack` / `teams_unpack_one` / `teams_usable` in `tagteam_teams.h`: 2 bits per seat for 4 seats, 0 = no layout). It goes out in the beacon (`dissidia_tagteam_lobby_encode` byte 7, `lobby_decode`) for the lobby screens and, at battle setup, the host copies it into `g_shared_teams` and sends it in the roster message (`dissidia_tagteam_roster_pack`: version nibble 2 + tail `'M' byte` after the gear tail; a default layout sends version 1 exactly as before). `dissidia_tagteam_roster_adopt` reads it; `team_model()` online = `g_shared_valid && teams_usable()` ? that layout : default (a local env never reaches an online battle, as before). Seat = the room player (`ffa_seat_of`, not the side / position id); with fewer than four fighters only the first n seats count (`[TEAMS] 3 players, 2 teams: 0,1,1 (assigned)` in every copy's log). Decisions online with a custom layout: `ffa_keep` counts teams among the others standing, `ko_oneround`'s team tick runs online too (`tick_net`; the retail finish goes on a slot fighter of a losing team, picked without the local human so every machine takes the same one; a fallen slot fighter with reserve left counts as pending), the result rows' team and the winner come from the model. Not changed: the same-side extra still takes over a fallen slot fighter online (`ffa_no_takeover` is single player only; the body keeps its seat, so teams stay right), rollback / resync paths untouched.

## Online FFA job powers and job start bonuses (7 Dec, tt-online-menus)
- **Job powers per seat.** Every fall in the ledger books the scorer's job power for his SEAT (a human = main + tag-in, a CPU team = main + its tag-in), the retail way: `FUN_0891ED04` on a private 19-byte block per seat (member on the stage in P[10]: 0 main, 1 tag-in after his first fall; the job from the battle's own team records via `read_party`, the CPU main / tag-in from the host's beacon `cpu_job[k]`, main low nibble, tag-in high). The ledger now carries `by_seat` / `vseat`. Same books and notices ("Party / P2's party / CPU party received strong powers of the <Job>") on every machine, 0 NETSYNC (`~/dissidia/ttmenu/j5`: a CPU Thief tag-in scored two falls, identical `[JOBPOW]` lines on all three copies). Old behaviour: `PSPRECOMP_TAGTEAM_FFAPOWERS_OLD=1`. Single player FFA and 2v2 are unchanged.
- **What the powers do.** Nothing in the fight: the only callers of `FUN_0891ED04` are the group-battle booking (`FUN_0891C7E8`, `ovl FUN_08B0AD88`), its `out` buffer is a stack local, and no other code reads the block's bytes; retail applies gathered / advanced powers to the NEXT battle. An advanced job is never applied to the team's later fighters here (not modelled; none unlocked in any run).
- **Job's own start bonus.** The probe (`[JOBFX]`, debug log) showed the records' jobs do NOT change a spawned fighter online (a Thief had EX / assist 0). `jobfx_probe` now gives every fighter 1 s after its body is first seen (slot, extra, mid-battle tag-in, human or CPU) the gauge bonuses: Thief EX and assist +50% (status +0x18 / +0x1C, 0..10000), Ninja assist filled (no slow drain). The other jobs' bonuses (ATK / DEF, physical / magic power, initial BRV x2, EX gain x2, ...) are NOT applied. Opt-out `PSPRECOMP_TAGTEAM_JOBFX_OFF=1`. Test aids `PSPRECOMP_TAGTEAM_TEST_JOBS=main,tag` and `TEST_CPUJOBS=hex,hex,hex,hex`.

## Online FFA: stage / rules never written, result levels, CPU tag-in row, back to the players screen (7 Dec, tt-online-menus)
- **Stage and rules.** The online Free-for-all starts through `ffao_tick` -> `sp_enter_battle`; the lobby's stage / rules / judgement were only written by `dissidia_tagteam_sp_write_round` (gated on `lobby_sp()`, false online) and by `lobby_write_round` (the Communications record at 08C64F58, which is zero in this flow). So the host's stage was never used (`[STAGESEL] chosen 13 ... loaded stage id 0`, issue #159) and the rules table was the None table (`[RULES] ... 560 bytes set`, 0 bytes changed on every made record): nobody had skill off. Now `dissidia_tagteam_sp_write_round_online` writes the round blocks from the host's synced lobby just before the Enter Battle step, on every machine (`PSPRECOMP_TAGTEAM_ONLINEROUND_OLD=1` = old). Test (`~/dissidia/ttmenu/k2`, `PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=13,2`): `stage 13 (dialog position 12) rules 2`, loaded stage id 15, rule table 828 bytes, the made records (CPU main, tag-ins) changed by the rule on all three copies, 0 NETSYNC.
- **Result screen.** The level of a row is the one the stage's fighter had (`g_ffa_lvl`, Lv1 when adjusted); the table's raw level (100) was written over a real Lv1. A CPU's tag-in is now recorded for its result row (`g_ffa_stats[100 + fid].tag`). Old: `PSPRECOMP_TAGTEAM_RESLEVEL_OLD=1`.
- **After the tally.** The players screen stayed in its "Starting the battle..." state (`g_ffao_started` was only reset on a Party Select edge). When the setup screen comes back more than 15 s after the entry, the players screen is editable again, READY / go reset (`[ONLINEMS] free-for-all: back from the battle`). Old: `PSPRECOMP_TAGTEAM_FFAOBACK_OLD=1`.
- **VS page: CPU tag-ins (7 Dec).** The CPU teams' tag-ins were only picked when the CPU fell (`cputag_peek`), so the line-up page showed "no tag-in". The pick is now planned when the line-up is built (`g_cputag_plan`: the characters not used by any card / party, hashed with the CPU team's index, the same on every machine) and the battle follows the plan (`[CPUTAG] ... (the VS page's plan)`), so the card shows the TAG strip with the planned character (`VsCard::cpu_tag`). `~/dissidia/ttmenu/v3`: the client VS shot shows KEFKA + TAG TERRA, the CPU fell at 45 s and TERRA came in on all three copies, 0 NETSYNC. Opt-out `PSPRECOMP_TAGTEAM_CPUTAGPLAN_OLD=1`.
- **VS page: adjusted levels, NOT done.** In the user's room Kain / Terra (records Lv100, host's party table 100) fought at Lv1 (tally rows from the actors) while Lightning kept 1 and Vaan 4; nothing in our code adjusts a human's level, so it is the game's own handling at fighter init and its trigger / rule was not found (no level-adjust field in our lobby; the harness never adjusts: Lv100 and Lv57 humans stay as they are). The page therefore still shows the party table's level.

## Adjust Level table (found 7 Dec, not applied yet)

Customization > Adjust Level is not in the 0x778 character records (their +1 stays the real level, 100 for an adjusted Kain). It is a byte table indexed by character id at `0x08BCE343 + id` (guest RAM, after the 48 records that start at 0x08BAFC90): 0 = not adjusted, nonzero = adjusted (1 for the user's Kain id 24 and Terra id 11; a third entry, id 8, is also set in the same save). The table is loaded from the save file (a headless run on the pulled slot shows the same bytes as the live game over the debug socket). `PSPRECOMP_TAGTEAM_SAVEDUMP=1` logs it as `[ADJTBL]`; `PSPRECOMP_TAGTEAM_TEST_ADJLV=n` sets every entry to n. Setting it to 1 or 7 in the online Free-for-all path changes no fighter level (still 100), so the online FFA battle setup does not read it; the retail Player Select flow presumably copies it into the battle entry. Not yet shown on the VS page: remote players' tables are not synced (the party-table block is a copy of the 0x778 record only).

Update (7 Dec): the table is now used for display and the CPU level. Each machine sends the entries of its own registered characters (char, level; up to 3) in beacon bytes 34..39 (free while no CPU party, `bp_n == 0`); `adj_level_of(char)` is the lowest entry in the group. The VS page and `ffa_min_player_level` (the CPU base level) use min(table level, adjusted). Verified with two copies: A adjusted to 3, B not; both VS pages show A's characters at L3 and the CPU at L3 (`[TTVS] line-up`, `[MATCHUP] ... base level 3`). The fighters' own level in the battle is NOT lowered (the comms battle does not read the table or the block level); no save record or party block is ever written. `PSPRECOMP_TAGTEAM_ADJLV_OFF=1` turns it off.

### 9 Dec: room host stuck on "Creating room" (fix-room-stuck)

Seen 7 Dec (v0.1.36, Deck host, RP6 joiner): the host's start never completed, matching 1 stayed alive, and the next Create Room only showed "Creating room..." for ever.

* **Cause.** The Group Battle app's lobby state machine (`A2+0x238`+0x1D4, menu-multilobby.md 3.2) takes the "create room" event only in its idle state 0. A host that starts a room sits in state 4 until every accepted member is established and has acknowledged the `EXIT` marker. Our matching layer sent ACCEPT, ESTAB and DATA once (no retransmit; the PSP library retries `init_count` times, `msg_delay` apart), so one lost packet left the host in state 4 for good (matching 1 never deleted); a later Create Room event is dropped in state 4, hence the endless "Creating room".
* **Fix 1, matching layer** (`psp_hle_adhoc.cpp`): JOIN is retransmitted until the host's keep-alive shows it arrived; ACCEPT is retransmitted every 400 ms while the peer is not established (a duplicate ACCEPT re-sends ESTAB, a duplicate JOIN re-sends ACCEPT); DATA is retransmitted until acked (duplicates are acked again, delivered once, by data id); BYE / CANCEL go out twice, and a keep-alive from a peer we hold no link with is answered with BYE. An accept that never establishes within 8 s is abandoned (CANCEL to the peer, `M_CANCEL` event), unacknowledged data after 8 s gives `M_DATA_TIMEOUT` + `M_TIMEOUT` and drops the peer. Opt-out `PSPRECOMP_ADHOC_MATCHREL_OLD=1`.
* **Fix 2, room watchdog** (`tagteam_menu.cpp lobby_update_hook`, hook of the app's per-frame `FUN_08A6CFA8`): a create-room host in lobby state 4 for 15 s (or state 1 for 12 s) gets the app's own close state (sm state 2: matching stopped and deleted, group left, port freed, then idle) and the "Room has been deleted due to a connection error" screen (15), OK returns to the room menu. Log `[ROOMWATCH]`. Opt-out `PSPRECOMP_ROOM_WATCHDOG_OLD=1`.
* **Fix 3, always-on log** (`[ADHOC] matching N ...`): created, started, request from / sent, accept sent / accepted by, established, data sent / acknowledged / retransmit, cancel, bye, timeout, accept timeout, stopped, deleted.
* **Test** `tools/room_stuck_test.py` (two copies, real Group Battle app; `tagteam_test.py --only mp_room_stuck`, in `--baseline`, ~3 min). `accept_lost` (the joiner receives nothing after the request, the host starts): fixed = PASS (accept timeout at 8 s, ROOMWATCH at 15 s in state 4, second `matching 2 created`); `--old` = FAIL (one matching only, still stuck after 60 s). `loss25` (PSPRECOMP_NET_LOSS=25 on both): PASS, log shows `data 1 ... retransmit 1` then acked. `leave3` (joiner requests and cancels 3 times, host leaves and rehosts): PASS.
* **27 Dec, members that leave during the start.** The host sends `EXIT` to one member after the other; each stops its matching as soon as it has it, which sends a BYE. With one `EXIT` repeated (400 ms)
  the first BYEs came before the last member was told, the app took them for members who quit and deleted the room for everyone (10 copies on a busy machine; any lossy Wi-Fi can do it, more players make it
  likelier). The matching layer now tells the game of a leave only when no data message was sent or acknowledged for 1 s (log `leave, held: data messages under way`), and a member that left counts as having
  acknowledged its message (its ACK may be the packet that was lost). Opt-out `PSPRECOMP_ADHOC_LEAVEHOLD_OLD=1`; check `mp_room_start_loss` (test aids `PSPRECOMP_ADHOC_TEST_DATADROP=<n>`, `_TEST_ACKDROP=1`).
* **27 Dec, a black screen for everybody after Enter Battle.** Nine guests of a 10-player room placed 5 of 10 members; the other five had no party, so no row and no confirm, and `[OWNSTART]` never came.
  Two causes. *Late:* the host sends the member table (type 0x13, 322 B) for each member it takes in, result code 6 (type 0x15) comes with the first ones, and `ps_screen_hook` placed whoever was in it and left
  Party Select at once. *Lost:* retail's send queue to a guest is 16 KB (`FUN_08904C6C`, 0x4000); when many join at once four party records (type 0x14, 3,756 B each) fill it, and the member tables behind them
  are dropped and never sent again. Now each copy waits until everybody in the group (overflow members aside, 10 at most) is in the table, 8 s at most (`[OWNPARTY] the member table has N of M members:
  waiting for the rest`; opt-out `PSPRECOMP_TAGTEAM_OWNPARTY_PARTIAL_OLD=1`), and the host repeats its table on side channel 10, which a guest with fewer members takes (`own_session.cpp`, log `[OWNTABLE]`;
  opt-out `PSPRECOMP_TAGTEAM_OWNTABLE_OLD=1`). Checks `mp_member_table_late`, `mp_member_table_lost` (test aids `PSPRECOMP_TEST_OWNPARTY_PARTIAL=<id>`, `_LOST=<id>`).
* The Deck / RP6 logs of 7 Dec in `~/dissidia/desync_v0136` hold no matching trace of that room (the old build logged no accept / data lines), so the cause above is established by reproduction with the lost accept, not from the device log.

### Online link layer after a match: the net owner pointer (9 Dec, branch link-queue)
The TODO's theory (an early PTP / link message consumed before the app asks) was **not** the cause: the HLE PTP layer already buffers (`Ptp::rxq`, a reliable ordered stream, nothing is read until the game calls `sceNetAdhocPtpRecv`), and the traces show every 4 B request / 64 B reply delivered to the right socket. The three white screens (`[POSTBATTLE]`, `[LEAVEWATCH]`, `[REMATCHLINK]`) had one cause: the battle net object's **owner pointer** (`DAT_089D8364 + 0x1660`, the listener every net event goes to: ready barrier done = slot `+0x34`, link closed, connected) was **0** after the match.
- **Mechanism (retail).** Screens that need the net events push themselves as owner and pop on exit (saved owner in the object, restored on pop): the battle scene `FUN_08B132A0` / `FUN_08B13314` (saved at obj `+0x14`, pushed flag obj `+0x3DC`; the pop is a mid-entry of 0x08B13234), the end-of-fight barrier `FUN_08B0801C` / `08B09324..` (scene `+0x38B8`), the result screen `FUN_08B543D0` / `FUN_08B540D4` (`+0x158`, only when `+0x14E == 1`), the app's own ready barrier `FUN_08AB4930` (`FUN_08907300(net, 0x32)`, then pending flag `P+0x30 |= 0x20`; the owner event `FUN_08AB71C0` clears it). The static listener `0x09B69AFC` is installed once (`FUN_088F6798`).
- **Bug.** A mid-battle KO runs retail's finish machine (the tag-in flow), and every finish pops the battle scene's owner entry. A match with a tag-in therefore pops TWICE: the first pop restores 0x09B69AFC (correct), the second finds the saved slot already cleared (`obj+0x14 = 0` after a pop) and writes **owner = 0**. Evidence (`PSPRECOMP_MEM_WATCH=09B6B350` on the net object's owner word, 2 copies, `LOWHP=15`): `09AE9E74 -> 09B69AFC` at the first finish (22.5 s), `09B69AFC -> 00000000` at the second (38.9 s), both from the same call site (ra `0888C2E4`, ring `08B13234 089A3868...`). Every later push saved 0 and popped 0, so the result barrier, the app's ready barrier (pending flag `P+0x30 & 0x20` never cleared: POSTBATTLE), the connect event (flag 1 of `+44`: REMATCHLINK) and the close event (0x200 of `+44`: LEAVEWATCH) went to nobody. `[LINKDIAG]` (research, removed) showed `owner 00000000` in the app's first frame and the same exchange finishing with the owner set at the first start.
- **Fix.** `ownerpop_hook` (tagteam.cpp, on 0x08B13314): a pop of an object whose pushed flag (+0x3DC) is 0 does nothing (`[LINKQUEUE] net owner pop ... skipped`). The three rescues in `qb_frame_hook` now run only with `PSPRECOMP_LINKQUEUE_OLD=1` (which also removes the fix; their own `_OLD` flags still switch each off). New log signal `[LINKQUEUE] BAD: the net object has no owner` (app states 0..3) for tests.
- **Tests.** `tools/link_cycle_test.py` (2 copies, N cycles of battle end, return, then `--kind post|rematch|leave`; judged by the app trace, `[LINKQUEUE] BAD`, rescue lines, NETSYNC) and `tagteam_test.py --only mp_link_cycle` (extended). Before (`PSPRECOMP_LINKQUEUE_OLD=1` / the old build): `[POSTBATTLE]` fired after 2.5 s in state 1 on both copies in 2 of 3 runs with a mid-battle KO. After (9 Dec, 2 copies, 2v2 team, no rescue fired, `[LINKQUEUE] BAD` never seen): leave-room 10/10 cycles; rematch 4 cycles ok, then cycle 5 hit an unrelated mid-battle `fighter1.blockD00` desync at frame 3178 (25 frames, auto-resynced by RESYNC plan) - not a link-layer failure, not investigated; post-battle and rematch 2/2 earlier. Not verified: FFA cycles, lag/loss runs (the SIMLAG runs failed in the test driver's player pick, not in the link layer).
- Not changed: PTP / PDP buffering (`psp_hle_adhoc.cpp`: nothing needed), matching, the room menu. Not covered: FFA flow cycles (the players-screen return path is not driven by link_cycle_test.py; it shares the same owner mechanism).

### Regression: 5-7 Dec checks (tt-regress-tests)

All in `tagteam_test.py --baseline` (so `full_regression.sh`); each passes on the current build and fails with the fix's opt-out env (`--env K=V`). Test aids (env-gated, log only): `PSPRECOMP_TEST_LOBBYROWS=1` (`[TTLOBBYROWS]`: rows of the battle lobby, also logged at the FB rig's hand-overs), `PSPRECOMP_TEST_TALLYLOG=1` (`[TALLYROW]` char / level before and after `tally_write`), `[TTLOBBY] the press that closed the lobby is swallowed`, the `[LOBBY] host:` line now prints the effective assist, the FFAP1 test aid goes through the real setter, `MP_LOBBY_CLOSE_MS` (mp_fast: long Circle).

| Check | Fix / flag that makes it fail | What it reads |
|---|---|---|
| `build_fresh` | stale generated code (`PSPRECOMP_TEST_GENDIR_MENU=~/dissidia/work_tsgen4/overlays/menu` via `--env` = the stale case) | funcs.h of main / menu / battle output dirs (from build/CMakeCache.txt) hold FUN_08A18958, 08A6E740, 08A6E870, 08A79780, 08B01DA0, 08A3CA48, 08A43B30, 088F2978 |
| `mp_team_lobby` (mp_fast team2, 2 copies, stage 5 / rules 3) | `TEAMROUND_OFF`, `LOBBYSWALLOW_OFF`, `LOBBYCPUROWS_OLD` | `[LOBBY] single player rounds ...: stage 5` + `[STAGESEL] ... loaded stage id 5` on both copies, inline lobby opens, swallow line, no CPU FILL / STRENGTH rows |
| `mp_ffa_cpu_damage` (extra lines) | `FFAASSISTROW_OLD`, `FFAASSIST_OLD` | FFA lobby has no ASSIST row, `[LOBBY] host: mode 3 ... assist on` |
| `sp_ffa_dupteam` | `DUPTEAM_OFF` | `[FFA] player P1 (you): main 24, tag-in 0` for picks 24 / 24 |
| `sp_group_regress` (`tt_sp_regress.py`: FFA, forfeit, real 5-member 2v2, forfeit) | `TALLYFILL_OLD`, `FORFEITWIN_OLD`, `LOOKPLAN_OLD`, `SPCPUROWS_OLD` | `[TALLYROW] post` rows all have a char id (with `TEST_BLANKROWS`), spectator `[SPECSITE] ... end_kind 1 winner team >= 0` to a local sink, `[LOOKPLAN]` once per (side, char), SP lobby rows |

Not testable headless: `TALLYLV_OLD` (only online; mp_fast / mp_menus parties have one member, so retail's Group Battle tally is never built there), the swap-twin outfit flip of `LOOKPLAN_OLD` (only that the memo path runs), the retail screen reacting to a leaked Circle (`LOBBYSWALLOW_OFF`: only that the swallow engages), the menus' own same-character pickers.

### 9 Dec (tt-state-reset): per-battle state audit, `tt_battle_reset`

Rule: the N-th battle of an app run must behave exactly like the first one. Online, a machine that played before and one that just launched run in lock-step, so any host-side
leftover that decides a guest write is a desync. Known leaks before this batch: `g_hits` (ff1e1731), `g_spawn_busy_last` (66279cb6), `sum_track`'s `bs` key (ed7e17dd).

Fix: `tt_battle_reset()` (tagteam.cpp) is called by the battle setup hook right after `g_battle_gen++` (so for every battle, also with the tag team off). It restores the
per-battle half of the rollback inventory, `ttser::battle` (a subset of `ttser::all`: the same fields, so a save/load stays consistent), from a snapshot of the start values taken by static
initialisation (`g_tt_battle_defaults`), then clears the state outside the inventory listed below. The generation variables go back to their initial values, so their lazy
`if (gen != g_battle_gen)` clears fire as in a fresh process. Opt-out: `PSPRECOMP_TAGTEAM_BATTLERESET_OLD=1` (the old behaviour: only the per-variable gen resets).

Changed (outside `ttser::battle`, cleared by the reset or keyed on `g_battle_gen`):
- `g_slot_hdl` (slot actor -> damage handler): stale entry for a reused actor address was read before the first hit refreshed it.
- `g_parked_down`, `g_hpb_frame`, `g_chase_ctl_now`, `g_kd_held`: per-battle bookkeeping that was never cleared.
- `g_oob_gen`, `g_oob_last`, `g_oob_sweeps`, `g_oob_prefilt`: the OOB cell caches / queue restart with the generation.
- `g_ffa_forfeit`: never cleared, a forfeited FFA marked the next battle's slot as forfeited (now in `ttser::battle`).
- `g_chase_cam` restore list: the old battle's camera restore entries were replayed (now in `ttser::battle`).
- Function-local statics, now keyed on `g_battle_gen`: `update_party_reserve` `prev`, `xgauge_step` (its `for_mod`), `afd424_hook` mode 8 (`mod_of` / `mod_src`; both compared a freed block pointer against a new one with the same address), `ao8_tick` `seen`, `nan_repair_step`, `preload_member` `last_pre` (compared against a restarted battle age), `hudref_hook` (T, prev_sh, stab, waited, prev_e).
- roster.cpp, `dissidia_roster_battle_reset()`: magi pick state and `g_pick_rng`/`g_pick_clock` (which projectile a thrown flask is), charge, warp, vtrack, warp-above, chain, wd, pb, apoc trackers (all keyed by actor address, which the next battle reuses), the CPU brain table and its ring index.

Judged harmless, left alone:
- Lobby / menu state, roster and picks (they are meant to survive battles); memory pool and ownership bookkeeping (`g_owned`, `g_leak_watch`, model pool, `xas_reset` state); log-only and once-only statics.
- `g_hframe`: a lock-step frame counter only ever used as a difference to stamps, and all stamps are reset.
- `g_tt_age`: zeroed by the setup hook.
- Display-only roster trackers (trails, lingers, ring arms, ghost pins, EX flashes): they never decide a guest write.
- Not audited line by line: the runtime files other than tagteam*.cpp, direct_battle.cpp tag parts and roster.cpp.

Test: `tagteam_test.py --only sp_battle_reset` (in `--baseline`; `tools/ffa_battle_reset_test.py`, about 2 min): FFA with fixed picks, forfeit, FFA again in one process
(`PSPRECOMP_TEST_FB_THEN=ffa2ffa`). `PSPRECOMP_TAGTEAM_STATESIG=1` makes `tt_state_sig` log `[TTSIG] battle N age>=2 / age>=120: host H guest G` (FNV hash of `ttser::battle` and of the
non-pointer words of every fighter block); `=2` also logs `[TTSIGF]` per field and `[TTSIGG]` per fighter word (to find what differs). Masked in the hash: generation stamps (the Nth
battle's number), heap addresses (actor keys; the allocator moves them), and the CPU brain words (fighter block 0x3D0-0x3DF, 0x1070-0x10C7), which the game's time-seeded LCG randomises in single
player. The check compares battle 2 against battle 1 at age>=2 (age>=120 is only logged: CPU behaviour diverges from the random brains). With `BATTLERESET_OLD=1` it FAILs (host and guest differ).

## Job bonuses and advanced jobs (retail path)

Each fighter is now built by retail's own init (`REC_INIT` = FUN_08B01090, which writes effect ids into the init block, then the fighter init builds the effect block at actor+0x310). Before calling it, `job_rec_init` temporarily writes the fighter's member index, job, and held advanced jobs into the team record at 0x09AFDFCE+0x38*side, then restores the bytes. Berserker's initial bravery (effect 0xE8) is applied by `job_brv` wherever a fresh bravery word is written (extra start, call-in, rebuild). Ninja's filled assist gauge is keyed on effect 1109 in the init block (`g_job_fill`). Job power booking (FUN_0891ED04) runs per team and per falling victim (`job_book_loss`); the state is in `g_jobp_rec` (per team record) or `g_jobp_ffa` (online FFA, per seat) and is part of the rollback serializer. The old hand-made Thief/Ninja code only runs with `PSPRECOMP_TAGTEAM_JOBFX_OLD=1`. Debug/test envs: `PSPRECOMP_TAGTEAM_JOBLOG=1` (needs the log), `PSPRECOMP_TAGTEAM_JOBPROBE`, `PSPRECOMP_TAGTEAM_TEST_CHARJOB=char:job,...`, `PSPRECOMP_TAGTEAM_TEST_ADVJOB=side:job[,job]`.

## Lock cycle when no slot fighter is a foe (19 Dec, #232, Teams mode)

In a Teams match the two slot fighters can be team mates (the user's: desktop + Deck on team A, the RP6's extra and a CPU on team B). Two bugs made L do nothing, or put the lock and the dash target on different foes:

- **The override +252.** Retail's L handler FUN_08B3AFD4 returns at once while the lock block's override `+252` is set, and LOCK_SET (0x08B3B0B4) sets it. `aim_fix` took both slot fighters for CPUs at 5.5 s, because their brain's pad mode (+0x54) is not set yet at the battle start. Their foe was a team mate (bad), so it LOCK_SET them onto an extra, and the lock stayed until that fighter fell. Now `aim_player()` also counts an online slot fighter whose stage row a human owns (`slot_driver_mac`). Opt-out `PSPRECOMP_TAGTEAM_AIMSLOT_OLD`. A `[TAGTEAM] aim fix:` line that names a slot fighter of a player is that bug.
  - **Only while that player drives it (27 Dec).** A stage row's owner is not its driver: a waiting CPU can come into a player's slot, and the AI drives it from then on. `aim_fix` skipped that fighter as a player's and `lock_govern` repairs only pad-driven ones, so when his target fell he chased its parking place for the rest of the battle (a match of two such sides never ended). `aim_player()` now also asks the lock-step's driver schedule. Opt-out `PSPRECOMP_TAGTEAM_AIMHAND_OLD=1`; check `mp_ai_slot_target`.
  - A slot handed to the AI before battle phase 3 is pad-driven again when retail's intro ends (brain +0x54), with no pad behind it: the fighter stands still. `PSPRECOMP_TAGTEAM_TEST_HUMANAI` therefore hands over at phase 3. The CPU-lead hand-over (`[TTCPUP]`, first battle frame) has the same order, but today's menus always seat players in the slots, so it is not reached.
- **Two steps per press.** On an L press, retail's button step FUN_08B40168 moves the selector 0 -> 1 itself when FUN_08B40994 (our `lock_other_hook`) offers a candidate. The target refresh then writes the foe word +0x300, and only then does the tag cycle (`lock_mode_hook`) run. The cycle's foe was `slot_enemy()`, and with no slot fighter a foe that falls back to +0x300, which had just moved. So the cycle stepped again, back to the first foe. The controller hook then wrote the cycle's pick into +0x300, the selector-1 answer flipped the other way, and lock and target disagreed after every press. In 2v2 the slot foe never moves, so both steps land on the same fighter and nobody noticed. Now `slot_enemy()` keeps the cycle's foe in `CycState.base`: it is the lock's own answer while the selector is 0, and that kept value while the cycle runs or retail has just moved the selector. The wrap goes back to it, never to a team mate. Opt-out `PSPRECOMP_TAGTEAM_CYCBASE_OLD`.
- Retail's selector-0 answer (lock handler vtable +0x74 -> the owner's vtable +0x134) is not the foe word +0x300. `[LOCKCHG] ... agree 0` lines show where they differ.
- Check: `mp_teams_lockcycle`. Which copy gets seat 1 varies (copy C or B), so the check retries until the model is 0,1,0,1. It tells the slot-fighter copies by `[TTLOCK] ... own lock-step ... (game object ...: fighter, local player N)`; the extra driver's copy says `spectator`.

### Mid-battle desync on the first hit by the desktop's fighter on a human-driven extra (19 Dec): the desktop's build, not reproduced on one build

User's match: Teams, about 506 s in, frame 15201. The desktop's fighter hit Onion Knight, the RP6's human-driven extra (a tag-in standing idle). The hit landed on the Deck
and the RP6 but not on the desktop; the first differing field was `fighter0.block300` (the attacker's hit-confirm words +0x308 / +0x380 / +0xF78 / +0x106C), and the
two peers agreed with each other. The Deck's log of that match (copy in `~/dissidia/f232/deck_prev_506.log`) shows the Deck on c392c651 and the desktop as
`unknown+mAF5168+gcb538f`: the desktop's test script copied the source without git, so its build id carried no commit, the "another build" warning showed in every
match, and the "+g" covers only the generated code, so a desktop runtime from another commit looked the same. The desktop was later found running a stale build (an
interrupted build, then "no new code"); the next split (frame 165, also `fighter0.block300`, also only the desktop differing) was that. Not reproduced with one build on
every copy: `mp_teams_rstick_hit` (Teams, the victim a tagged-in extra, the attacker turning his view with the right stick the way the mouse camera does: both feed the
same right-stick word, `read_right_raw`) passes in 3 of 3 runs, and a 921 s xdev match of host + desktop + Deck + RP6 on one build id had 0 mismatches.
Since 19 Dec the desktop script writes `psprecomp/GIT_COMMIT` (the same recipe as runtime/CMakeLists.txt) and rebuilds until a build succeeds, so this cannot hide again.
If it comes back on one build id: run every machine with `PSPRECOMP_NETSYNC_RING=1` (multiplayer.md).

## Extras online: assist pick, assist call, summon, EX Mode (19 Dec, #232 fighter role, branch fighter-role-232)

Facts found while making players 3-6 feature-complete (details in own-session.md "extras feature-complete"; checks `mp_extra_assist`, `mp_extra_summon`, `mp_extra_exburst`).
- **Character record (0x778, the save record / the lobby's party data table block / actor +0x30C copy).** Per customize set (set = record +0x773, set base = +0x10 + 0xC6 * set):
  set +0xB6 = the character id, +0xB8 = **assist char**, +0xB9 = assist costume, +0xBA = **summonstone id**. The side records (REC_BASE + 4192 * side) carry the assist pair at +0xC8 and +4186 / +4187.
  The party data table blocks (kGrpDataPtr, 5448 bytes each from +0x70C) have +4186 = FF: use the set fields.
- **Assist call.** FUN_08B3526C (control) -> gate FUN_08B3418C (+0x12AC may-call, status +0x1C >= 5000) -> input FUN_08B321F4: busy FUN_08B34E38, then the controller (actor +0x5A0; vtable at +0x34, entry +0x10 = offset halfword + function) is asked for command mask (lo 0, hi 0x40000), the Brave assist = L + Circle. A call sets +0x5B6 bit 1 (kind 1) / bit 2 (kind 2).
- **Summon request.** FUN_08B3526C sets +0x5B3 bit 0x10 only when +0x12A9 ("may summon now") == 1, FUN_08B320A4 (R + Circle) == 1, not busy, FUN_08837310 != 0 and actor +424 below a limit (it also sets +900 |= 0x02000000).
  +0x12A9 is written by the summon manager's FUN_08A233AC (from FUN_08A223C0) for the two slot fighters only (FUN_08A22C78(side)), from FUN_08A23C84(mgr, side) (the side's entry: a stone, not AUTO, nothing running, the slot fighter's uses).
  `sumflag_hook` sets it for extras from their own stone (`member_stone`) and uses (+0x10CE). Opt-out `PSPRECOMP_TAGTEAM_XSUMFLAG_OLD`.
- **EX Mode** = actor +0x5B2 bit 2 (R + Square, EX gauge status +0x18 full = 10000). The burst's attacker / victim: `exb_p0` / `exb_p1` of the controller at 0x08A405E0. `[EXMODE]` logs both.
- **Assist pick online.** `xas_choice` takes the driver's pick from his party data record (`owner_record`). Before, it took this machine's character data, so every extra got the slot's retail assist. Opt-out `PSPRECOMP_TAGTEAM_XASPICK_OLD`.

## Adjust Level of a team mate's rows (19 Dec, #232, branch fighter-role-232-lv)

User, online FFA of three (desktop "Ender" host, RP6 "Googolplexic", Deck "Schindler"): "kain is not lv 60" (the party panel's KAIN Lv60 on the host) and "yuna was adjusted to lv 1 but it says 100" (the Deck's VS card YUNA / Googolplexic Lv 100).

- **Kain (fixed).** Ender and Googolplexic shared party 0. Each member lists the whole party's rows in its beacon (bytes 9..13) and reports its OWN save's Adjust Level for each row (bytes 34..38). The RP6 sent `chars 24 28 11 7 20 levels 60 0 0 0 1`: its save has Kain (24) +0xD5 = 60 and Jecht (20) +0xD5 = 1, but Kain and Jecht were Ender's fighters (own_mask 0A = rows 1 and 3 only). Ender's own save: Kain level 100, +0xD5 0 (read from a copy of his slot 00). The 11 Dec fix (`ADJLV_OWNER_OLD`) only covered the named VS cards of the team modes; the unnamed reads (`adj_level_of(ch)` without an owner: the players screen's `dissidia_tagteam_char_level`, the FFA VS levels `tl`, `ffa_min_player_level`; and `adj_min_all`) still took every listed row. So every copy showed Ender's Kain at 60 and his Jecht at 1 (`[TTVS] line-up ... S24/Ender/L60 ... R20/Ender/L1`, also in the morning's matches), and the CPU base was 1.
- **Fix.** `adj_level_of` and `adj_min_all` take only the rows the sending machine owns (`own_mask`). The party panel's level label (`tagteam_menu.cpp`) also passes `mine`, as the players screen does since 18 Dec (another player's row never reads this machine's save). `PSPRECOMP_TAGTEAM_ADJLV_OWNROW_OLD=1` = old. Check: `mp_adjlv_ownrow` (FIX: PASS; OLD: FAIL, copy A's own cards at C's L10).
- **Yuna (not a code fault found).** No machine ever reported a Yuna adjustment: the RP6 (Yuna's player) sent level 0 for char 28 in every beacon of this session and of every RP6 run kept in its `logs/` today; Yuna's record +0xD5 is 0 in every RP6 slot (00, 01, 05; 05 is the one it loaded), in the Deck's loaded slot 01 and in the host's slot 00, and the RP6 spent ~3 s in Player Select (no Customization). So 100 is what the saves hold. The only level-1 adjustment in the group was the RP6 save's Jecht, which showed on Ender's Jecht card. If the user adjusted Yuna on the Deck or the host, that machine's save does not count for another player's Yuna (by design since 11 Dec); if on the RP6, it was not saved (or the RP6's records are wrong for Yuna, not checked: the retail Adjust Level screen was not driven on the RP6 save).

## Cited from tests

- **Spectating after death online** (RP6 `rp6_spectate_terra_1122_2207`). What happened: the human's Kain (slot 0) fell at 179.8 s,
  so by the handover rules slot 0 was rebuilt as the team mate Jecht (another driver) and this player watched slot 0's camera (Jecht). At
  199.8 s the player's own next member Terra came in as an EXTRA this machine drives, with the extra chase camera (camera slot 4 + n), which did not
  follow / turn like a slot's and on which L did not change the lock. Only when Jecht fell (228 s) was the slot rebuilt as Terra. Choices: (a) when
  this player's next member comes in while a team mate holds the slot, swap them (the slot becomes the newcomer, the mate goes on as an extra);
  (b) keep the newcomer an extra and make the extra camera and the L lock cycle behave like a slot's.
  **Changed (a), "slot take"** (`slot_take` in `tagteam.cpp`, called from `queue_member`): in a Communications lock-step battle, when the
  newcomer's driver is the player the slot started with (the first entry of the slot stream's schedule, `dissidia_ttnet_driver_mac`) and
  somebody else drives the slot now, the slot is rebuilt as the newcomer (his own stats, his entrance) and handed to his driver, and the team mate
  goes on as a new extra, driven as before, with the HP and BRV he had and no entrance (`Late`/`Extra` `hp`, `brv`, `quiet`). Decided from the
  schedule and the battle state only, so every machine does the same. The KO ledger skips a mate who is on his way to an extra (no false
  "KO of ..." at the take). Log `[TTLOCK] t=..s slot take: ...` and `[TAGTEAM] extra ... goes on with hp .. brv ..`.
  `PSPRECOMP_TTLOCK_NOSLOTTAKE=1`: old (the newcomer is an extra). Test: `tools_dbg/mp_take.py` (A registers a 2nd character, CPU fill,
  slot 0 KO'd at 20 s by `PSPRECOMP_TAGTEAM_KOLIST`): at 29.6 s on both copies "LAGUNA (player 0, the slot's own) takes slot 0 from JECHT
  (player -1, hp 9214)", the extra goes on with hp 9214, NETSYNC 2070 frames compared, 0 mismatched. Not tried with two humans on one team
  (the mate a human), or on devices.

**Regression: extended / release-only checks (4-5 Dec, branch tt-regress).** `tagteam_test.py --extended` (on top of `--baseline` or alone; `--only NAME` also works) runs the names in the module list `EXTENDED`, and `tools/full_regression.sh --release` passes `--extended` to its tag-team step (the default full regression is unchanged). They are single-player, use `fast_start.py` (~7 s to the fight), run their fights in parallel and assert on log lines. `--env K=V` (repeatable) adds environment to their fights: pass a fix's `_OLD` opt-out to see the check fail. A check listed in `KNOWN_FAIL` (name -> reason) is a documented bug that is not fixed: the summary prints `KNOWN-FAIL` with the reason and the run does not fail (empty now). New names go into `EXTENDED` (one per line) and `run_check()`.

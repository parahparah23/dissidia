# Rollback netcode QA suite

`tools/rollback_suite.py` runs the rollback netcode (pad link 1-on-1 and tag team lock-step) through scripted two-copy fights and gives a PASS / FAIL
verdict per run with machine-readable output (`results.json`, `summary.txt`). It is an orchestrator over the existing test infrastructure
(`mp_test.py` copies and debug socket, `mp_diverge.py` for tag team, `tagteam_test.py --baseline`, `rt.py` for real devices) plus rollback-specific log
parsing. Everything runs in the foreground with timeouts; there are no sleep / poll waits (one event loop per run drives the pads, tails both logs,
samples RSS and fires the scenario's timeline).

## Running

Own build and work dir (never the shared ones): `~/dissidia/work_rollback_qa` (symlinks to the shared work files, own `ms0` copy, own `build/`;
`build.sh` there configures like `build_rollback`) and rigs under `~/dissidia/rollback_qa` (`runs/<stamp>/`). Override with `RBQA_WORK` / `RBQA_RIG`.
No `cloud.ini` may exist in the work dir (the suite refuses to start if it does).

    tools/rollback_suite.py list                                  # scenarios and sets
    tools/rollback_suite.py run --set smoke                       # < 10 min, after each change
    tools/rollback_suite.py run --set net --repeats 5 --jobs 3    # failure RATES need >= 5 repeats
    tools/rollback_suite.py run --only fault_stall5,net_250 --repeats 3
    tools/rollback_suite.py analyze run_A.log run_B.log           # same checks on two existing logs (no timing checks)
    tools/rollback_suite.py device --a host --b deck --simlag 100,20,2   # real devices through ~/dissidia/rollback_rt/rt.py (claims.md rule, DEVICE lines)

Exit status: 0 all PASS, 1 a FAIL, 2 only ERRORs. A run that never reaches the fight (menu walk failed, timeout) is ERROR and is left out of the
failure rates. Each run dir has `spec.json`, `run_A.log`, `run_B.log`, `result.json` (checks with value / limit, metrics: agree / differ counts,
divergence episodes with repair time, max gap between checks, fps, RSS slope, undo size, scan cost, rollback depth ...).

One run = two copies of the game on this host (LAN mode, own UDP span and debug ports per slot, `--jobs N` pairs in parallel) in an Online Lobby 1-on-1
(Lightning vs Lightning), then `--secs` of random pads. Both boot straight into the Online Lobby (`PSPRECOMP_TEST_FAST_COMM=0`) and are in the battle load after
20 to 40 s. `walk_1v1` has no fixed waits (23 Dec): each press waits for the event of the one before it (`[ADHOC] matching N ...` lines, the setup app's
`[APPST] ... state N`, the lobby's list cursor), and a lost press is repeated. The old timed walk stretched its waits up to 3x on a busy host and then missed the menus.
The test lag starts when the fight is
entered (`PSPRECOMP_NET_SIMLAG_FILE=<file>`, test hook added for this suite in `psp_hle_adhoc.cpp`: the file holds `one-way ms,jitter ms,loss %`, re-read
every 200 ms, no file = no lag; changing it mid-fight gives lag steps, loss 100 gives a blackout).
The fight HUD is not checked (no screenshots): "in the fight" means both copies logged `[NETLINK] linked with` and the check lines advance.

## Scenarios (`list`) and pass criteria

Rollback is on by default since 11 Dec (Settings > Network > Rollback netcode; docs/multiplayer.md). Every scenario still sets `PSPRECOMP_ROLLBACK` / `PSPRECOMP_TTROLLBACK` / `PSPRECOMP_TAGTEAM_FFA_ROLLBACK` itself (1, or 0 for the baselines), so a run does not depend on the copy's settings.ini.

Sets: `smoke` (3 runs in parallel, ~6 min), `determinism`, `net`, `fault`, `modes`, `soak` (10 min fight), `all` (everything but soak).

| Class | Scenario | What it does |
|---|---|---|
| determinism | `det_force7_30`, `det_force5_start`, `det_force_30v60`, `det_force_30v240`, `det_force_fullscan` | `PSPRECOMP_ROLLBACK_FORCE=n`: roll back 4 frames every n frames with unchanged pads; every re-simulated frame's hash must equal the original (`VERIFY` lines = 0) |
| determinism | `det_force_barrier` | `FORCE_BARRIER`: roll back across every loading barrier with unchanged pads |
| net | `net_0 / 50 / 100 / 150 / 250 / jit / reorder`, `net_30v60_100` | SIMLAG `{0,0,0} {50,10,0} {100,20,2} {150,40,5} {250,60,10} {100,80,0} {20,120,0}` (jitter above the delay reorders packets), 90 s |
| soak | `soak_10min` | 10 min of random pads, lag step every 40 s through the lag file |
| fault | `fault_corrupt_300`, `_20_load`, `_emit`, `fault_corrupt_pad_300`, `_lag` | forced desync (`ROLLBACK_CORRUPT[_PAD\|_EMIT]`, also during the fight-start loads): must be detected and repaired by a resync |
| fault | `fault_loss_burst`, `fault_stall5`, `fault_peer_leaves`, `fault_fps_mix_30v120`, `fault_rb_off_one` | 100 % loss bursts, copy B SIGSTOPped for 5 s, B killed mid-fight, 30 vs 120 fps, `ROLLBACK=0` on one side only |
| modes | `mode_rb0_0/100` | 1-on-1 `ROLLBACK=0` baselines |
| modes | `tag2_rb_*`, `tag2_rb0_*` | tag team 2 vs 2 with two humans through `mp_diverge.py` (line-up / banter / NETSYNC / result compare; KOs and call-ins come from its KO list), rollback on and off |
| modes | `ffa_rb_0`, `ffa_rb_100`, `ffa_rb0_100` | (11 Dec) the online free-for-all, two humans and CPU teams through `mp_diverge.py --mode ffa`, rollback on (SIMLAG 0 / 100,20,1) and the lock-step baseline; `ffa_rb_100` is in the exit gate (10 runs) |
| gate | `gate_det_30 / 30v120 / 30v1000 / chords`, `gate_net100`, `gate_net250` | the exit-gate runs: 180 s each, 10 / 10 / 10 / 10 / 20 / 10 repeats by default |

Checks per run (all must hold; the name is what `failing checks` lists):

- `copies_alive`, `no_crash` (SIGSEGV / abort / 0xCDCDCDCD ...), `no_cloud_sync`, `no_drawsync_timeout` (DrawSync timeout, GE command limit), `rollback_active`, `checks_ran`.
- `no_divergence` / `repaired_in_time` / `agree_at_end`: a differing state check (`check at frame N differs`) must be followed by an agreeing one on the same copy within 10 s; none may stay open; fault scenarios additionally need `fault_detected`.
- `resim_exact` (determinism): no `VERIFY` line; `forced_rollbacks_ran`: enough forced rollbacks happened.
- `rb_pace_kept`: no `[ROLLBACK] PACE:` line (a rollback moved the frame timer's last flip). `fps_not_fast` (`det_force7_30`): median <= 30.4 fps.
- `no_lasting_lead` (`net_ts_lead`, `net_ts_lead_drop30`, `det_rate_flip`): the lead (`PSPRECOMP_TEST_TS_LOG=60`) is never over 2.5 frames for 300 frames or longer.
- `no_stall`: at most 1.5 s between two agreeing checks (every 10 frames), outside injected fault windows; `fps`: lowest 5 s sample >= 93 % of the setting (copies <= 60 fps).
- `rb_pace_kept`: no `[ROLLBACK] PACE:` line (a rollback moved the frame timer's last flip). `fps_not_fast` (`det_force7_30`): median <= 30.4 fps.
- `no_lasting_lead` (`net_ts_lead`, `net_ts_lead_drop30`, `det_rate_flip`): the lead (`PSPRECOMP_TEST_TS_LOG=60`) is never over 2.5 frames for 300 frames or longer.
- `no_wait_storm` (<= 15 `waiting for the other player` / `rollback: waiting` lines in 10 s), `rollback_depth` (<= `PSPRECOMP_ROLLBACK_MAX` 8, +4 for forced rollbacks), `scan_cost` (<= 4 ms/frame), `undo_size` (<= 400 kB/frame),
  `no_memory_growth` (RSS slope <= 25 MB/min after the first 20 s; 8 MB/min in the soak), `battle_not_ended_early`.
- `fault_rb_off_one`: PASS when the copies agree and play on (both in lock step: the copy with rollback steps down), or the mix is reported (toast / fallback line); FAIL on a silent desync.
- `fault_peer_leaves`: the survivor must stay alive and answer its debug socket, and log `battle ends` within 30 s.
- Baselines (`rollback=False`) only check crash / agree / link; stall and fps are not judged (lock step at 100 ms is slow by design).

Not covered: PvE tag battles (no scripted walk), 3+ humans (`mp_diverge --mode team3|ffa`, `tagteam_test.py --baseline` cover those), real-display / HUD checks.

## Exit gate ("rock solid", `~/dissidia/rollback/opus_design_review.md` section 4)

    tools/rollback_suite.py run --set gate          # ~50 pair runs of 3-4 min (--jobs 3: about 1 h 15)
    tools/rollback_suite.py run --only soak_10min,fault_corrupt_300,fault_corrupt_20_load,fault_corrupt_pad_300,fault_loss_burst,fault_stall5,fault_peer_leaves,fault_rb_off_one,mode_rb0_0,mode_rb0_100,tag2_rb0_0,tag2_rb0_100
    tools/rollback_suite.py gate --dirs ~/dissidia/rollback_qa/runs    # PASS / FAIL / INCOMPLETE per criterion with the counts

`gate` reads every `result.json` under the directories (the newest data is not preferred: pass only the dirs you mean) and prints one line per criterion:
0 `VERIFY` mismatches in forced-rollback runs at 30, 30v120, 30v1000 fps and with EX Burst / summon chords (10 runs each); 0 divergences and 0 resyncs in
20 runs at SIMLAG 100,20,2; at most 1 resync per run, each < 500 ms, at SIMLAG 250,60,10 (10 runs); every fault scenario PASS; soak PASS with 0 divergences
and RSS slope <= 8 MB/min; tag 2v2 at SIMLAG 100 in 10 runs with 0 divergences; the `ROLLBACK=0` baselines PASS; 10 Deck-vs-RP6 fights (`device`,
results under `~/dissidia/rollback_qa/device/`). The gate is INCOMPLETE until the run counts are reached, FAIL as soon as one run breaks a criterion.
The exactness check is the `[ROLLBACK] VERIFY:` line (the 66 hashed values). `VERIFY-FULL` (the full-state hash, first 30 only) differs on nearly every frame
and is not a failure: it also covers what the re-simulation does not redo, such as drawing (multiplayer.md). Not judged by the gate: BGM continuity and flashing (need eyes / ears), re-sim p99 per rollback, the Deck's
logic fps p5. EX Burst / summon / assist coverage: `gate_det_chords` presses L+R, R+Circle, Triangle+Circle, Square+Cross chords in the random pads
(15 % of the presses), but nothing checks that an EX Burst or summon actually happened (the walk has no script player; `PSPRECOMP_TEST_SCRIPT` only
exists for the offline `battle_test.py` runs, and a tag-KO comes only from `mp_diverge.py`'s KO list in the `tag2_*` runs).

## Baseline on 3e1be8bf (2 Dec, host, this suite; `~/dissidia/rollback_qa/runs/base_*`)

70 runs (net 5 per lag, determinism / fault 2 per scenario, soak 1): 61 valid, 9 ERROR (the menu walk never linked: infrastructure, 13 %, left out of the rates).
**Every valid run fails at least one check: 0 of 61 PASS.** Rates are per valid run; the first failing checks are the real findings, the strict thresholds
(fps, scan cost, depth) fail a lot on this loaded host (3 pairs in parallel + other sessions) so read them as "bad", not as a precise number.

| Scenario | valid runs | PASS | any divergence | divergence open at the end | GE command-limit hit | notes |
|---|---|---|---|---|---|---|
| net_0 (no lag) | 5 | 0 | 3 | 3 | 3 | 65 resyncs |
| net_50 | 4 | 0 | 4 | 3 | 1 | all four split before frame 200 |
| net_100 (100,20,2) | 5 | 0 | 5 | 1 | 2 | all five split before frame 200; 1 libc loop |
| net_150 | 4 | 0 | 4 | 3 | 2 | |
| net_250 | 4 | 0 | 2 | 2 | 1 | fps min 0.7 |
| net_jit (100,80,0) | 4 | 0 | 3 | 2 | 2 | |
| net_reorder (20,120,0) | 3 | 0 | 3 | 2 | 3 | |
| net_30v60_100 | 5 | 0 | 5 | 3 | 3 | |
| det_force* (6 scenarios x 2) | 11 | 1 | 2 | 2 | 6 | **0 VERIFY mismatches in all 11 runs** (the exactness holds); failures are GE / fps / splits |
| fault_* (9 scenarios x 2) | 15 | 1 | 11 | 6 | 8 | rb_off_one PASS (ended the match at frame 12 then, see below) |
| soak_10min | 1 | 0 | 1 | 1 | 1 | the fight ran 6177 frames (3.4 min of the 10), then one copy froze |

Over all 61 valid runs: divergence seen in 45 (74 %), still open at the end in 29 (48 %); first differing check at frame 10 in 19 runs, <= 100 in 29 runs;
`[GE] Hit command limit` in 32 (52 %); 17 fights ended with `battle ends: nothing from the other player for 10 s` (a copy froze); 21 runs had a 5 s fps sample below 5;
rollback depth above 8 in 30; scan above 4 ms/frame in 9; 5 runs spun in the game's libc error loop; 2 resyncs gave up. 221 resyncs completed: median 0.9 s, p90 2.2 s, max 8.1 s.
No `VERIFY` mismatch, no cloud sync, no out-of-sync toast anywhere (the toast never appeared although 29 runs ended out of sync).

### Tag team (`tagteam_test.py --baseline --no-xdev`, rollback on vs `PSPRECOMP_ROLLBACK=0`)

13 checks, `--jobs 3`, own build of 3e1be8bf + the lag-file hook (`runs/tagbase_on`, `runs/tagbase_off`, summaries in `*.out`):

| Check | ROLLBACK default (on) | `PSPRECOMP_ROLLBACK=0` |
|---|---|---|
| sp_tag, sp_plain (single player, hooks must be inert offline) | PASS, PASS | PASS, PASS |
| mp_same_lan (identical copies) | FAIL: copy A 19 of 528 frames mismatched | PASS |
| mp_div_team2_lan / _internet | FAIL: only 466 frames compared (battle too short) / FAIL (no first line) | PASS / PASS |
| mp_div_stale_team2_lan | FAIL: 67 of 595 frames mismatched | PASS |
| mp_div_team3_lan / _internet | FAIL: 11 of 650 mismatched / only 588 frames compared | PASS / PASS |
| mp_div_ffa_lan / _internet | FAIL: only 298 frames compared / FAIL | PASS / PASS |
| mp_div_fps90_internet, mp_div_unlocked_lan, mp_pack_bartz_internet | FAIL, FAIL (5 of 610 mismatched), FAIL (293 frames) | PASS x3 |

**Every online tag check (11 of 11) that passes with `ROLLBACK=0` fails with rollback on: each is a rollback regression** (the tag-team provider is new and
"EXPERIMENTAL" in tag-team.md). The single-player checks pass both ways, so the hooks are inert offline. Failure mode: NETSYNC mismatches (copies split) and
battles that end early (< 600 frames compared). Reproduce: `tools/tagteam_test.py --work ~/dissidia/work_rollback_qa --baseline --no-xdev --jobs 3 --only mp_div_team2_lan`
and read `report.txt` in its subdir. Severity: highest of this file (tag team 2v2 with rollback loses sync in every divergent-copy run; the quick fix was the
`PSPRECOMP_TTROLLBACK=0` switch; rollback is on by default for tag battles again since 4 Dec, `PSPRECOMP_TTROLLBACK=0` opts out).


## Two-copy recipe (10 Dec, desktop .131: quieter than this host)

`mp_fast.py` directly (a plain Group Battle; the suite plays the Online Lobby 1-on-1):
`MP_FPS=120 python3 mp_fast.py --work <work> --mode plain --secs 90 --out <dir> --slot 41 --env "PSPRECOMP_ROLLBACK=1 ..."` (`--env-a MP_FPS=120`:
copy A only). On the desktop use `BT_GPU=1` (no Xvfb). Read per copy: `[ROLLBACK] running:` (predicted, rollbacks, depth, ms), `[NETLINK] frame N: k checks
agreed` (now always logged), `check at frame .. differs` (a non-asking one says why), `resync from the state after frame ..`.
- Exactness: `PSPRECOMP_ROLLBACK_FORCE=7` (VERIFY lines must not appear). Lag: `PSPRECOMP_NET_SIMLAG=100,20,2`.
- Repair: `PSPRECOMP_ROLLBACK_CORRUPT=600 PSPRECOMP_ROLLBACK_CORRUPT_N=1|40` (+ `PSPRECOMP_ROLLBACK_WATCHDOG=1` for stalls). Pass: the checks agree again
  after the resyncs and to the end.
- Results 10 Dec (journal engine): FORCE 0 VERIFY at 30 / 120 fps; lag 90 s 0 differing checks; 120 vs 30 fps 156/156; CORRUPT_N=1 repaired 4/4 (1-2
  resyncs); CORRUPT_N=40 repaired 3/3 (4-5 resyncs), one watchdog stall after the last resync in one run (open). Tag modes not run yet.
- Do not `pkill -f psprecomp_runtime` inside an ssh loop (it matches the loop's own command line); `pkill -x psprecomp_runti`.

## Debugging a rollback hang or corruption: what worked (11 Dec, Group Battle freeze)

- **Find the stuck loop, then the two structures it relates.** `PSPRECOMP_ROLLBACK_WATCHDOG=1` gives the main-thread backtrace and guest registers
  after 3 s without a root pass. Here it was `FUN_0887DA08` searching a full free ring: two structures (an object's node list and the pool's ring)
  disagreed after a rollback.
- **Ask which rollback class each involved line has, at the moment it goes wrong.** `chainchk::cls(addr)` gives `f` foreign (never undone; also
  written back by `LiveKeep` if it is in a keep window), `i`/`g` fdyn IO / GE (journal mode still undoes these: only the `foreign` bit stops an
  undo), `n` state, `a` asset; `g_lcls` / `g_lfr` (with the watchdog on) say how and when the line last changed (`p` pass, `R` re-simulation).
  Two structures that must agree but have different classes are the bug. `PSPRECOMP_TASKPOOL_LOG=1` is a worked example (it hooks the free and
  unref functions and prints both lines' classes).
- **Check ownership with the census, not the decompile.** `PSPRECOMP_RB_CENSUS=<file>` (rollback off, any fight) writes `<file>.bin` (line,
  writer mask) and `<file>.csv` (writer ids). Decode a range and list the writers per line: here the "sound" page 0x098F5000 held 2 sound-task
  lines and 7 lines that only game tasks write.
- **Suspect anything page- or range-granular.** Hard-coded windows (`S_RANGES`, the display / parity lines) and learned sets cover heap memory
  whose owner changes with every load. The heap's block headers are `{next, prev, size, flags}` 16 bytes before the data (walk from any block);
  the BGM streamer is one 0x170 block at 0x098F5400 (pointer at 0x08C10D08), and the battle allocates the text system's objects right after it.
- **The journal's first take of a fight** used to include everything other threads and file reads wrote since the last fight (the battle
  load). Fixed in `dissidia_rbj_journal(true)`; a new global writer map must be flushed there too.
- **Repro rate:** about 2 freezes / 4 double frees in 7 local 4-copy Group Battles (`xdev_test.py --all --mode plain --targets local,local,local`);
  forced rollbacks (`PSPRECOMP_ROLLBACK_FORCE=5 PSPRECOMP_ROLLBACK_FORCE_LIGHT=1`, 2 copies, `mp_fast.py --mode plain`) hit the window in every run.
  A check must prove its window was exercised (`mp_rb_textpool` counts unrefs in re-simulated frames) and must fail with the old behaviour
  (`--env PSPRECOMP_ROLLBACK_SKEEP_PAGES=1`).
- `[PATHGUARD]` (the AI path walk's cycle cutter) and the CHAINCHK cycle reports are symptom guards for the same class (a structure partly not
  undone); a cut there means a line class to find, not a fix.

## v0.1.37 release regression (11 Dec): findings and fixes (branch `rbqa-fixes-1211`)

Release run: `~/dissidia/fullreg_1211/rollback_ffa`, `.../rollback_1v1`. Every fix has an `_OLD` opt-out and a check that fails with it.

- **`ffa_rb_100` ran ~2.8x slower than lock step (copy A 1 core, 30 fps, SIMLAG 100,20,1).** Not the journal or resync cost: prediction was OFF for most of the
  match. A free-for-all fighter who is out for good keeps a KO mark (`g_ko_mark`), and `dissidia_tagteam_rb_unsettled` returned true for every marked fighter,
  so after the first fighter was out every frame waited in lock step for the real words (100 ms link: ~1 frame per round trip). The KO mark of a fighter in
  `g_ffa_down` (out, no tag-in to come) no longer counts. Copy A: 6.6 -> 26.6 fps (lock step 30.4). `PSPRECOMP_TTRB_KOMARK_OLD=1` = old. Check:
  `tagteam_test.py --only mp_ffa_out_predicts` (FFA lan, slot 1 KO'd for good at 20 s, SIMLAG 60,10,0: >= 150 predicted frames after the KO; 94 with the opt-out).
  The unsettled log line now names its reason (`... no prediction (N calls so far; ko-mark)`: finish-near, rebuild-settle, xas-due, late-q, pre-plan, entrance-io,
  intro-pending, ko-mark, ko-swap, slot-callin, rebuild, late-load).
- **FFA split at frame 1343 (`fighter0` +0x10D8), exposed by the fix above.** A call-in's intro line timer fired in a frame that was later re-simulated: the line
  played again in the re-simulation (`intro line length 0.00 s`, the line object already started) and the fighter's voice / banter state differed between the
  copies. Frames from 2 frames before an intro timer (pending, play, free) until it has fired are now delivered strictly (every earlier word real, no re-simulation
  pending), like the HP-0 finish (`[TTLOCK] frame N: an intro line is due: lock step with every earlier word real`). `PSPRECOMP_TTRB_INTRO_STRICT_OLD=1` = old;
  `PSPRECOMP_TTRB_INTRO_LEAD=<frames>` (2). Check: `mp_rb_intro_replay` (FFA lan, extras KO'd at 22 s, `TTRB_MISPREDICT=1` + new `TTRB_MISPREDICT_INTRO=1`
  (mispredict only in the intro window) + `MISPREDICT_DEPTH=4`: no `intro line playing (in a re-simulated pass)`; the opt-out logs exactly that).
  29 Dec: the timer's own frame could still be guessed when the other player's word was late (only the lead frames were kept from it), and the correction played the line
  again; the same held for the frame of a deferred tag-in. No strict frame is guessed now (`tagteam_net.cpp`; `PSPRECOMP_TTRB_STRICT_GUESS_OLD=1` = old). `MISPREDICT_INTRO` holds
  the other words back for 50 ms in that frame.
- **`mode_rb0_0` / `mode_rb0_100` `checks_ran` 0: the test was wrong.** Lock step logs no per-check line, only `[NETLINK] frame N: K checks agreed, W frames waited`
  every 900 frames; the suite now takes the largest K for `ROLLBACK=0` runs (`RBQA_LSCHECKS_OLD=1` = old count).
- **`det_force_barrier` `forced_rollbacks_ran` 0: the test was wrong.** A 1-on-1 fight has no loading barrier since the rollback engine starts at battle phase 3
  (`loading barriers 0`); only tag battles load during the fight (call-ins, rebuilds). The scenario is now a 2v2 tag fight through `mp_diverge.py`
  (`RBQA_BARRIER_1V1_OLD=1` = the old 1-on-1 form). `run_tag` also applies `RBQA_ENV` now.
- **FFA split at frame 4885 (`fighter0` +0x107C, `ffa_rb_100` r1): the match-ending KO's finish phase was guessed.** The lethal hit puts the battle in phase 4
  in the same pass, and the pass after it ends the rollback engine. The HP-0 lock step (`dissidia_tagteam_rb_finish_near`) only looked at phase 3, so a frame
  between could be played on a guess that could never be rolled back. It now counts phase 4 too (`PSPRECOMP_TTRB_FINISH_PH4_OLD=1` = phase 3 only). Check:
  `mp_rb_finish_ph4` (team2 lan, SIMLAG 60,10,0, KOLIST slot0:20,slot0:32 with the new `PSPRECOMP_TAGTEAM_KOLIST_HP1=1` test aid (the KO leaves HP 1, the next
  real hit ends the match through the retail chain), `TTRB_MISPREDICT=1` + `MISPREDICT_KO=1` + `DEPTH=4`: results agree, NETSYNC 0, no frame guessed between the
  KO and the end of the rollback engine). Caveat: whether a frame is delivered between phase 4 and the engine's end depends on timing (1 frame in r1, 0 in the
  test runs so far), so the opt-out does not fail this check reliably; it guards the path, not the race.
  29 Dec: `TEST_HEAL=2` in both finish checks: slot 1's CPU partner lands the last hit; felled early, nobody hit the fighter at HP 1 for 240 s.
- **`fault_corrupt_300` (and the game error loop / B freeze of the old Known failures 3): four resync defects.** Found with `RS_PATCHLOG` and a lock-step writer
  census (`PSPRECOMP_RB_CENSUS`, decoded per line from `<file>.bin`):
  1. *Learning while split.* The by-design differences are learned twice at planned frames (first + 40, first + 160, ~263 and ~383) assuming the copies agree;
     when the second ran while they were split (r1: resync at 370 left a small `pos.z` residual), the split fighter lines were learned as by-design and every
     later resync left them out (37 lines patched, split all fight). A learning pass now waits while the newest check differed or a resync is due / running
     (`[ROLLBACK] by-design learning at frame N postponed`; `PSPRECOMP_ROLLBACK_NOISE_SPLIT_OLD=1` = old). New scenario `fault_corrupt_learn` (CORRUPT=360: the
     drift spans the second learning).
  2. *Per-copy static records patched.* 85-150 lines per resync in 0x08B8C000-0x08B94000 / 0x08BEF000-0x08BF5000 (HUD / 2D records: colours, screen positions,
     sprite indices) differ by copy and are written by no task during a fight (census); their pages are hot for a line or two the fight writes, after the
     learning ran. A resync now patches a line only when one of the copies wrote it in the fight (`g_fwritten` + `inside_bits`; the host flags its lines in the
     hash's low bit, so the hash compared is 15 bits) (`[ROLLBACK]   N differing lines neither copy wrote in the fight left as they are`;
     `PSPRECOMP_ROLLBACK_RS_UNWRITTEN_OLD=1` = old).
  3. *A checked value never repaired.* `fighter1.assist_gauge` (actor+0x52C object +0x18, 2060 vs 2030) stayed split after every resync: its line is in the
     dynamic foreign set, so the host served hash 0. Lines of the checked structures (`struct_line`: fighters, gauges, battle state) are now always served and
     patched, foreign or not (`PSPRECOMP_ROLLBACK_RS_STRUCT_FOREIGN_OLD=1` = old).
  4. *Half-patched records -> `libc: something wrong` loop.* A resync patched 89 words of the record table at 0x09A94000-0x09A96FFF (task `FUN_088A5C34`'s;
     writers 088A5D18 / 088A983C) and kept its 17 differing pointer words: records with this copy's blocks and the host's sizes / flags; the next pass of that
     task ended in the game's error loop (`ra 08934300`, watchdog chain root_hook -> native_runner -> FUN_088A5C34 -> ... -> FUN_08970264). A non-structure line
     whose pointer words differ holds another object on this copy and is now left whole (`[ROLLBACK]   resync from frame F: N differing lines left whole`;
     `PSPRECOMP_ROLLBACK_RS_PTRLINE_OLD=1` = old). 0 error loops in 5 runs since (before: 1-2 per 3-4 runs).
  Regression: every fault scenario now has `resync_invariants` (no `[ROLLBACK] RSINV` line); each of the four opt-outs logs RSINV lines when its rule is broken
  (learning while split, unwritten lines patched, checked-structure lines not served, lines patched beside differing pointers), so it fails with any of them.
- **`det_force_barrier` as a tag fight: VERIFY differences across slot rebuilds: the forced test crossed barriers no real rollback can.** A rebuild / call-in is
  host-side work a re-simulation does not redo (the rebuilt fighter at (0,0,0) in the original pass, at its old place in the re-simulation), and those frames
  are delivered with every word real (unsettled / HP-0 / intro), so a real rollback only crosses a tag barrier from guessed frames before the event, in the pass
  right after it. FORCE_BARRIER now does exactly that in tag battles (first pass after the barrier, back 4 frames, only when all 4 were guessable:
  `dissidia_ttrb_guessable`); `PSPRECOMP_ROLLBACK_FORCE_BARRIER_ALL=1` = every barrier at barrier + 2, as before.
  Result (barrier3, 2 runs): 4 forced rollbacks each across tag barriers, `resim_exact` 0 (the 66 checked values re-simulate exactly), NETSYNC 0, match decided.
  The full-memory hash (`VERIFY-FULL`, not a suite check) still differs after those re-simulations; not chased.
- **`det_force_30v60` / `det_force_30v240` `no_memory_growth` (and 30v60 `fps`): the test window was wrong, no leak.** A 180 s 30v240 run (`RBQA_SECS=180`, the
  new `rss_series` in result.json): copy B 436 MB at 2 s, a ~65 MB step at 10-20 s, 532 MB at 90 s, 544 MB at 178 s; slope after 20 / 60 / 90 / 120 s = 13.7 / 9.9 /
  6.7 / 5.8 MB/min (copy A, 30 fps: 12.9). The rollback containers stay flat (undo ~85 KB/frame, 96 records, 4 KB host state, hot pages saturate); the fast copy's
  GE side takes ~1.5 min to settle and a 60 s fight only saw the steep part. The suite skips `rss_from` seconds (default 20); both scenarios now run 120 s with
  `rss_from=50` (30v240 `rss_mb_min` 30). fps: FORCE=7 re-simulates 4 frames every 7 with full hashing (~6 ms logic per frame, some over 16.7 ms), so a 60 fps copy
  dips to ~87 % in a single 5 s window: `min_fps_frac` 0.85 for these two (a cost of the forced test, not of play).
- **`net_mobile` `fps`: copy A's time sync slowed the whole fight.** 450-690 ms ping is above the 8-frame depth bound; a copy's frames are then paced by the other's
  pads, so 'theirs arrive N frames late' sits near bound + input delay whatever this copy's clock does, and slowing down moved nothing (A slipped 4.6 s in 1532
  frames, ~9 %, never 'even'; B 0). The controller no longer slows down while the lateness is at the bound (`ts_local >= max - 1`) and gives up an episode
  after 100 ms per frame of lead that does not come down (`time sync: gave up slowing down (...)`); `PSPRECOMP_ROLLBACK_TS_PIN_OLD=1` = old. New checks:
  `ts_slip_ms` <= 800 per copy (3762 with the opt-out, 0 without) and `fps_median` >= 88 % of the setting. `min_fps_frac` is 0.35 and `max_stall` 5 s for
  this scenario only: at 650 ms ping a cut-in's loading passes (lock step by design) stall ~3-5 s, which no netcode hides; `rss_from` 40 (a ~100 MB GE step at 20-40 s).
- **`fault_corrupt_20_load` `fault_detected` 0: the test was a no-op.** The CORRUPT hook runs only in tracked frames (battle phase 3, frame ~235), so CORRUPT=20
  for 40 frames never applied. The scenario uses CORRUPT=236 now; every scenario that sets `PSPRECOMP_ROLLBACK_CORRUPT` has `corrupt_applied >= 1`; the runtime
  logs `test: CORRUPT=N (+M frames) is before the tracked battle (frame F): it is never applied`.
- **`fault_corrupt_300` / `_learn` / `_20_load` `repaired_in_time` / `agree_at_end`: the copies split again 1-100 frames after every resync.** The
  four rules above stopped the error loops, but the copies never converged. From frame ~360 on, every resync ended with `the patched state hashes X, the
  host's check X (repaired)`, and the next differing check came 1-100 frames later, on `fighter0.pos.x` / `pos.z` first. Three causes, found with RS_DUMP
  snapshots of both copies (host served state vs the guest's patched memory, `tools/rs_dump_diff.py`):
  1. *Pointer words of the checked structures were never compared or patched.* Motion cursors into the loaded files (0x0F3xxxxx), links to the other
     fighter and record pointers in the actors stayed on this copy's values. A pointer word in a checked structure is now hashed and patched when both
     values point to shared memory: null, the module image 0x08804000-0x08B63170, another checked structure, or eligible memory outside the per-copy heaps.
     Viewer words (`viewer_mask`) stay out. Log: `N pointer words of the checked structures patched`; `PSPRECOMP_ROLLBACK_RS_SPTR_OLD=1` = old.
  2. *Lines of an object only one copy holds were patched.* The effect / scene arena (`FUN_088A5C34` / `088A5C54` / `088A5CB4` / `088A5D18`:
     0x0BCD0000-0x0BD2FFFF, the 0x09B6Fxxx tables, the records at 0x09A93000-0x09A96FFF) holds per-process handles: GE list ids, stall addresses, semaphore
     uids, async IO. Copying them by value hung the copy (`sceKernelSignalSema` uid 0, `sceGeListUpdateStallAddr` uid 0). An experiment that copied whole
     lines with their pointer words hung B or ended in `LOOKUP_MISS 0x3F10112C`, so it was dropped. A non-structure line that is all zeros on exactly one copy is now left whole
     (`N differing lines left whole (all zeros on one copy: an object only one copy holds)`; `PSPRECOMP_ROLLBACK_RS_ZEROLINE_OLD=1` = old).
  3. *The fighters' camera controllers were neither compared nor repaired (the root cause of the re-splits).* `*(actor+0x5AC)` is each fighter's camera
     controller (0x310 B; docs/battle-engine/camera-hud.md 1.1), not view state. A walk is camera-relative (walker input `FUN_08B38A0C` rotates the step by
     the fighter's camera), and both copies step both controllers. In a clean fight (learning snapshot, frame 263) the two copies' controllers differ only in
     +0x124 (byte +0x125, "this is the on-screen camera"). Two things kept a drift alive:
     - Outside the checked structures, that one byte made the by-design learning leave out the whole line +0x100..0x13F. The line +0x140..0x17F, with the
       mode 0 object's yaw (+0x144), went the same way.
     - The check did not hash the controllers (only WIDE did), so the second learning (frame 653) ran while fighter 0's eye / look-at springs
       (+0x00..+0x4C) still differed from the corruption. It learned those lines as by-design too.
     The fighter was repaired exactly, its camera was not, and the next walk drifted again. Both slot fighters' controllers are now checked state in a 1v1:
     - hashed in the check (`fighter0.camctl` / `fighter1.camctl`: pointers and +0x124 left out);
     - patched word by word as checked structures (sim_ranges), with the by-design byte learned as a word.
     Tag battles are left as before: there each viewer's lock cycle drives its controllers. `PSPRECOMP_NETSYNC_CAMCTL_OLD=1` (both copies) = old.
     Result: `fault_corrupt_300` and `fault_corrupt_learn` 2 of 2 each, `fault_corrupt_20_load` and `fault_corrupt_pad_300` repaired and agreeing at the end in 2 of 2
     (the one other failure was `no_stall`, below); `det_force7_30` and `mode_rb0_0` 2 of 2 (the new values agree in plain play).
  Diagnostics added:
  - `PSPRECOMP_ROLLBACK_RS_DUMP=<dir>` writes snapshots of both copies: the host's served snapshot, the guest's patched memory, and both sides of each
    by-design learning (`rsdump_{host,guest}[learn]_<frame>.bin`, at most 12). Each page records its line categories. `tools/rs_dump_diff.py <dir> [frame]`
    lists:
    - the lines still differing after the patch, by category on each copy, and per 64 KB block;
    - the checked-structure words, pointers included;
    - the other non-pointer words.
  - `PSPRECOMP_ROLLBACK_RS_DIAG=<mask>` patches what a category would leave out: 1 by-design lines, 2 foreign, 4 presentation, 8 unwritten.
  - After every resync, a line compares the patched state's hash with the host's check of that frame and names the values that still differ.
  - `PSPRECOMP_NETLINK_CHECK_EVERY=N` sends the rollback check every N frames instead of 10.
  Note: `RBQA_ENV` / `RBQA_ENV_B` are ';'-separated (`K=V;K2=V2`). With spaces, only the first variable reaches the copies.
- **`fault_stall5` / `fault_loss_burst`: a re-simulation after a loading-loop rollback stepped nothing.** (Agent 1, rbqa-agent1 d000f370.) The rollback was
  taken in a mask-2 pass of the game's loading loop, after the mask-1 wait answered "not delivered". It re-simulated frames with
  `run_resim_pass(mask=1)`, and those passes stepped no fighters, so copy A stayed about 7 steps behind its pad stream. The state hash never changed, and
  resyncs built from A's zero-step undo records could not converge. Two causes:
  - The loading loop leaves the scene task's filter (scene object 0x08B8766C, +0x28 / +0x2C) at its wait value 0x10 / 0x10, so the object manager
    (0x08841798) never runs.
  - The live network task, which is never undone or re-run, leaves its "frames flow" byte (network object `*(0x089D8364)` +5860) at 0. That made the pause
    task `FUN_08889138` re-pause in the very first re-simulated pass.
  Before every re-simulated pass of a rollback taken from a mask-2 pass, the "frames flow" byte is now set to 1 and the scene filter to 1 / 1
  (`[ROLLBACK] re-simulation from frame N: ...`; `PSPRECOMP_ROLLBACK_LOADRESIM_OLD=1` = old). Check: `rb_resim_stepped` counts
  `[ROLLBACK] RESIM STEPPED NOTHING` lines and requires 0 (logged when at least 3 passes were re-simulated and the state hash never changed). With the
  opt-out, `fault_stall5` and `fault_loss_burst` fail 2 of 2. `PSPRECOMP_ROLLBACK_RESIM_TRACE=1` prints `[RSTRACE]` dumps of the task list, scene filter
  and fighter fields per pass.
- **`no_stall` 1.62 s in seed-2 runs (`fault_corrupt_20_load` r1, `fault_corrupt_pad_300` r1; `det_force7_30` r1 1.21): the test was wrong.** The random pads of
  seed 2 make the game hold the fight at frame ~1998 for ~1.3 s, in every scenario. Both copies log `no fighter stepped for a while (a cut-in?)`, the
  check hash stays the same and both render at 30 fps (PERF: frame max 16.71 ms). The game sends no check while it holds the fight, and `no_stall`
  measured the time between check lines. The runtime now logs where each such stretch starts and ends (`the fighters step again after N passes without
  (cut-in over)`). A gap spanning a stretch is kept apart as `max_gap_cutin_s` when the rest of it is within the stall limit. `RBQA_CUTIN_GAP_OLD=1` = old.
- **`fault_corrupt_*` `no_memory_growth` (26-38 MB/min in 60 s fights): the test window was wrong, no leak.** Both copies grow alike, the uncorrupted
  one included. In `fault_corrupt_20_load` r0, A went 388 -> 422 MB over 56 s, and B grew the same. Growth falls off by ~50 s: 15 MB/min in the last 8 s, down from
  45. This is the GE warm-up `det_force` showed. The five corrupt scenarios (`_pad_lag` too: 42 / 38 MB/min over 75 s, flat after 56 s) now run 90 s with `rss_from=40`.
- **`tag2_rb_100` (5 of 10) / `ffa_rb_100` (4 of 6) split on `battle_clock` at the first intro window (frame ~490): the strict window was too wide.** The intro
  fix above made every frame from 2 before an intro timer strict. A late word for a frame guessed before the window made a re-simulation pending, and a strict
  frame with one pending answers 'wait' at once. The game then ran its loading loop and the frame was delivered from outside a root pass
  (`[TTLOCK] frame N delivered in lock step outside a root pass`), which lost (or gained) one battle-clock step on that copy only. Now only the frame a timer
  runs in is strict (`dissidia_tagteam_rb_intro_fire`); its lead frames are not guessed but wait for their own words in a normal root pass, so corrections of
  older guesses are taken at the start of the pass. `PSPRECOMP_TTRB_INTRO_FIRE_OLD=1` = old. New suite check `tt_no_outside_frame` (every rollback tag
  run: no frame delivered outside a root pass). Result: `tag2_rb_100` 6 of 6, `ffa_rb_100` 0 NETSYNC mismatches over 17162 frames in its one played run.
- **`net_jit` `rb_resim_stepped` (33 `RESIM STEPPED NOTHING`): false reports.** They came while the game itself held the fight (a cut-in): the hash had not
  changed in the original passes either, and both copies' checks agreed. Only a re-simulation of passes that changed the state when first played counts now
  (`PSPRECOMP_ROLLBACK_NOSTEP_ANY=1` = old).
- **`ffa_rb_100` `RESULT differs` on a clean fight: the compare was too early.** A 540 s free-for-all hit `mp_diverge`'s hard budget (3x `--secs`) the moment
  the last KO fell. B, a few frames ahead, had logged `[FFARES]`, A logged it 0.1 s later, after the logs were read. When one copy has the result,
  `mp_diverge` now waits up to 30 s for the other (`MPD_RESULT_WAIT_OLD=1` = compare at once). A free-for-all of 4 Lv100 fighters lasts 200-540 s.
- **`fault_corrupt_pad_lag` / `fault_corrupt_pad_300` `fault_detected` 0: the fault was one frame of another pad.** `CORRUPT_PAD` played another pad on B for a
  single frame. A fighter in hit-stun or a running move ignores that, so the copies never split and there was nothing to detect.
  `PSPRECOMP_ROLLBACK_CORRUPT_PAD_N=<frames>` (default 1) holds it longer and each frame logs `test: CORRUPT_PAD: this copy plays another pad`
  (counted as `corrupt_applied`). Both scenarios use 10 frames.
- **RSS that rises over an 8-minute online run (26 Dec, `net_100` and `net_replay_flip`, 500 s, two or three battles): no leak.** RSS rose ~10-60 MB a battle (406-501 MB at the end in one pair of runs, up to ~640 MB in
  the profiled frame replay run). Memory in use did not (glibc `mallinfo2`, four copies, minute 2 -> 8: 59 -> 59, 57 -> 67, 86 -> 86, 105 -> 93 MB); a sampling heap profiler found no call stack that keeps growing. What rises is the
  freed memory glibc keeps for reuse (28 -> 56, 28 -> 34, 75 -> 159, 129 -> 175 MB); it is level from minute ~5. The rollback store stays at 22-27 MB. Before suspecting a leak, look at `uordblks` (in use), not at RSS.
- **`no_memory_growth` on a single late allocation: the test was wrong.** The check fitted one slope over the whole window after `rss_from`, so one step
  (`net_jit`: +16 MB at 40-48 s, then 459 -> 463 MB) failed a 90 s run (30 MB/min). A leak keeps growing, so the check now takes the slope of the window's
  second half (8.3 MB/min there; a steady 30 MB/min leak still reads 30); the whole-window slope stays in result.json as `rss_mb_per_min_all`.
  `RBQA_RSS_FULL_OLD=1` = old.
- **`ffa_rb_100`: rollbacks that changed nothing.** Once a player is out of a free-for-all, the game reads that player's pad word as 0
  (`dissidia_tagteam_stream_out`), but a late word from that player that differed from the guess still started a rollback and a re-simulation
  (~25 ms each) with the same pads the frames had been played with; A's REDO totals showed 306,794 lines "redone different (with unchanged pads)" from them.
  Those lines are the same per-frame noise a forced rollback in an exact 1v1 shows (`det_force7_30`: 115,079 over 588 rollbacks, pages 0984xxxx-0985xxxx,
  08B63000, 08BAE000, 08C10000-08C11000, VERIFY clean), so the cost was CPU time and needless rollbacks, not a split by itself. A late word is now first
  compared, stream by stream, with the words the frame used (`g_used`); if no stream the game reads changes, the guess is updated and no rollback starts
  (`[TTRB] late word of ... changes no stream the game reads: no rollback`). `PSPRECOMP_TTRB_UNUSED_OLD=1` = old. New suite check `no_noop_rollbacks`
  (every non-forced rollback run: no rollback with unchanged pads; an old `ffa_rb_100` run counts 9 REDO lines with them, the fixed runs 0; the
  `PSPRECOMP_TTRB_MISPREDICT` test aid fails it by design: it also mispredicts streams the game ignores). The FFA splits after real rollbacks stay open (item 1b).
- New diagnostic: `PSPRECOMP_ROLLBACK_RS_PATCHLOG=1` logs every word a resync patches (`[RSPATCH] frame F: addr ours -> theirs`, 300 per resync) and every
  differing word it keeps (`... == ... kept (pointer | by-design word)`, 200 per resync).

### FFA splits after rollbacks and the GE-garbage lists (12 Dec, still open: item 1b)

Runs: `~/dissidia/rbqa1211/{ls,ls0,fv,fv2,fv3,gl,gd}`. Lock step = `RBQA_ENV='PSPRECOMP_ROLLBACK=0;PSPRECOMP_TTROLLBACK=0'`; forced rollbacks =
`PSPRECOMP_ROLLBACK_FORCE=7;PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1`; all with `PSPRECOMP_NETSYNC_RING=1` (3 frames of raw words at the first mismatch).

- **Lock step does not split, rollback does.** `ffa_rb_0` with rollback off: 4 runs, 18087 / 16563 / ~12000 / 12056 frames, 0 NETSYNC mismatches, 0 GE errors,
  with B spectating (L presses) and Cecil changing form 2-7 times per run; 2 runs at SIMLAG 100 ms: ~2480 frames each, 0 mismatches. With forced rollbacks
  6 of 8 runs split (first mismatch at frames 2841 - 9635). So neither the break / stage BRV handling nor the spectator view splits a fight by itself.
- **Splits are one word on one copy.** First differing raw word at the first mismatch: an extra's body root `+0x110..+0x118` set on A, 0 on B (fv r0
  frame 3058, then its target choice `+0x304` split at 3060; fv2 r1 frame 3019, Cecil); fv3 r0 frame 9634 (per-frame `TRACEW` of every extra): extra 2's
  body root went to exactly 0 on B while its model slot (`+0x394 -> +0x84`), pending model byte (`+0x8D`) and script matched; fv3 r1 frame 2841: slot
  fighter 0's `+0x384` bit `0x800000` (BRV 0 / BREAK) set on A only; fv2 r0 frame 7710: slot fighter 0's EX points `+0x10C8`.
- **The GE runs into data right before most splits.** In 4 of the 5 split runs one copy logs `[GE] Unknown cmd ...` / `a list ran into data` a few lines before
  its first `DESYNC` (besides the one GE error every log has during the boot). fv3 r0 B: nine unknown commands from a list at `0x0BBD1C08`, then a
  `SIGNAL` at `0x0669EFC0` that ran the game's GE callback `0x089A20F8`, in the frame the body root was zeroed. The GE's block transfer (`TRANSFERSTART`)
  writes any guest address, and `SIGNAL` runs guest code, so a garbage list can change game memory on one machine. Not yet proven to be the writer:
  diagnostic `[GE_GARBAGE_XFER]` / `[GE_GARBAGE_SIGNAL]` (a transfer into RAM or a SIGNAL after unknown commands in the same slice) and the test switch
  `PSPRECOMP_GE_GARBAGE_DROP=1` (drop them) in `runtime/src/psp_ge.cpp`.
- **The garbage follows a Cecil form change.** Cecil (char 7) changed form (`[TAGTEAM] face strip ... form byte 1`) just before the GE errors in fv2 r1 and fv3 r0,
  on both copies; on A the form byte went 1 -> 0 -> 1 (a rollback replayed the change). Lock step: 9 form changes, no GE error. Decomp (`~/dissidia/ghidra_out`):
  the form change is AI command 0x1D / L+R (`FUN_08B3315C`) -> `FUN_08B33DDC(actor, next)` -> `FUN_08ACF2A0`, which writes the form byte, sets the PENDING
  model part of the graphics object (`FUN_0886B18C`: `gfx(+0x394) + 0x8D` = part), looks up a resource into `+0x39C` and rebuilds the motion table at `+0x130`
  (`FUN_0882FE00` / `FUN_0882FDC4`, restart `FUN_0882FA10`). The model swap itself runs later in the actor's model update (`FUN_08B33858` -> `FUN_088316B8` ->
  `FUN_0886ACCC` -> `FUN_0886A54C`: copies the skeleton pose to the new part's model, `gfx+0x84` = the new part, `+0x8D` = -1). The body root `+0x110` comes from
  that skeleton (motion setup `0882F4E4 -> 0886B344 -> 089B0F44 / 089B1848`). The model / bone buffers of extras are in high RAM (`0D38xxxx`), which the
  journal covers (`R_LO/R_HI` include `0x0C800000..0x10000000`), so "high RAM not rolled back" is ruled out.
- **Proven once: a garbage list's block transfer corrupts a copy** (`gl/run/ffa_rb_0_r1`, A): after a Cecil form change A's main list `0x09844B80` ran into data at
  `0x0BBB1908` and transferred 779x338 x 4 bpp (and three more) into `0x0D53F200` (high RAM, the model pool), then a garbage `SIGNAL`; the next forced rollback
  (frames 5897..5900, pads unchanged) re-simulated to a different `extras` hash (`[ROLLBACK] VERIFY: frame 5900`, the only VERIFY miss in 794 forced rollbacks)
  and the copies split at 5901. The GE thread's write is not a game write: the rollback neither records nor undoes it, so the re-simulation reads the corrupted
  model data and only that copy changes. VERIFY otherwise matched in every forced rollback of these runs (794-1312 per run), so the re-simulation itself is exact
  on the hashed state. The garbage bytes are the same in every run (`0x4F 8DECEA`, `0xED 47FFFF`, `0x4E 9CEC13`, ...: one piece of data, reached through a CALL).
- **Dropping the garbage writes is not enough** (`gd`, `PSPRECOMP_GE_GARBAGE_DROP=1`): 1 of 2 runs still split (frame 9517: extra 5's brain counter `+0x244` one tick
  ahead on A, timer `+0x248` +2.0), while A's GE re-ran a garbage list in VRAM (`0x049C8E70`) every frame for many frames before. So the lists must not run into
  data in the first place; the brain-counter split is traced separately. Also seen (not the cause here): the rollback host save keeps only actor / camslot /
  replaced of each extra (`ttser::extra_save`) and not the rebuild jobs (`g_rebuild`, read by `is_rebuilding` / `slot_comes_back` / the brain-tick gate).
- Disproved this round: GE-list foreign marking (`PSPRECOMP_ROLLBACK_GELISTS=1`) and a GE wait after each re-simulated pass (`ge_resim_sync`) leave the GE errors;
  REDO "unchanged pads: not exact" lines are present in clean runs too (noise, not a split signal). The per-viewer roles in the logs (`extraP` / `extraE`,
  `slotH` / `slotC`) come from each machine's own human slot and are log names only.
- New diagnostics: the extras hash now includes the body root (`+0x110..+0x118`; lock step 2 runs with it, 0 false mismatches; `PSPRECOMP_NETSYNC_XBODY_OLD=1`:
  origin only); `PSPRECOMP_TTRB_TRACEW=<slot|xN>:<off>[><off2>],...` (words after every pass, logged once final as `[TRACEW] f=`); TTSNAP snapshots
  (`PSPRECOMP_TTRB_SNAP_DIR`, `tools/ttsnap_diff.py`); `PSPRECOMP_TTRB_WATCH` deref specs; test aid `PSPRECOMP_TAGTEAM_TESTFOLLOW=<extra>:<s>` (this
  machine's view follows an extra, as spectating does); `RBQA_ENV_B` for the tag runs (copy B only).

- **Ruled out 12 Dec: the rollback camera smoothing** (`camera.cpp` `rb_cam_smooth`, 10 Dec). It writes the smoothed eye / target into the camera manager
  in played passes only, so a replay redoes the manager's lines differently (no-op REDO lines). Tried: smoothing off (`cs`: 2 of 4 runs in sync), putting
  the game's eye / target back after the update (`cp`: 1 of 4), and a draw-time view correction that never touches guest memory (`vf`: 0 of 4). None of
  them changed the split rate (before: 6 of 8 split). The two copies' camera managers differ in every frame anyway (each follows its own player; RING
  dump block `C000`), and lock step never splits, so nothing in the simulation reads the camera. The changes were reverted.
- **The stale CALL is display-list bytes the undo put back** (`ts`, `PSPRECOMP_TEXHEAP_LOG=1;PSPRECOMP_ROLLBACK_TEXSWAP_DUMP=1`; diagnosis with the
  adviser, 12 Dec). Every GE run into data with a burst of transfers follows a Cecil form change inside a forced rollback's window. The swap itself
  replays exactly: free the old 86144 B block X, the VRAM heap refuses 90544 B, the overflow heap gives X again, the part is built. At X+0x3980 the
  OLD layout had a mesh list (`1200831A 100B0000 01B73254 040300D8 0B000000`: VTYPE, BASE, VADDR, PRIM, RET; `ts/run/ffa_rb_0_r0/run_A.log:12903`);
  the new layout has vertex data there (`7E880080 FFFF38C5 ...`). The live list after the replay CALLs X and X+0x3980, the old model's two meshes;
  the CALL word's line was written by the first pass, restored by the undo and not rewritten by the replay (`p/2471 UNDONE-LAST pres gelist`), and
  no live mesh holds that address. So the GE ran a list buffer whose bytes the undo had put back to an older frame's list, built when X still had the
  old layout. Such a restored list is harmless while its CALL targets still hold lists; it becomes garbage when a block was re-laid-out in the
  window. The REDO compare shows 1000-2800 list-buffer lines NOT REWRITTEN per rollback (pages `098AE000`, `098BA000`..`098BD000`). Swap path
  (decomp): the swap runs inside the draw call `FUN_0886ACCC` (hide `FUN_0886A948`, free `FUN_0886A908 -> FUN_089B04D8`, build `FUN_0886A6A4`);
  fighters are drawn directly (the compiled list at part +0x94 is used only with flag bit 1). The heap / pool code is deterministic and in tracked
  RAM; frees are immediate (deferred-free flag 0 for all three pools).
- **Test switch `PSPRECOMP_ROLLBACK_LISTBUF_KEEP=1`** (rollback.cpp `Redo::finish`): a GE-list line that a replay with unchanged pads did not rewrite
  gets the first pass's bytes back. `lk` (forced FFA, stopped after 5 runs): all 5 split. In r0-r2 copy A had no Cecil-swap garbage (only small runs
  into data along the main list's own JUMP chain), but r3 / r4 had big garbage again of another shape: CALL targets with a wrong high byte (`0066376C`,
  `06901560`, `0A489C04`, `0CCFB76C`: the GE's BASE did not match the CALL), some in re-simulated (state-only) lists, one at frame 456 with no form change.
  So the GE runs list bytes after a rollback that are inconsistent in more than one way; this switch removes one of them only. Valid only for unchanged pads (a mispredicted first pass's list can call
  a layout the corrected timeline never built), so it stays a test switch; the fix for real rollbacks is to never let the GE run list bytes that no
  pass of the current timeline wrote (set of undone, not rewritten GE-list lines, cleared when the game thread writes them; the GE ends a list whose
  pc enters one).
- New diagnostics: `PSPRECOMP_ROLLBACK_REDO_RANGE=<lo>-<hi>` (`[REDOR]`: words in the range a replay with unchanged pads left different / did not
  rewrite), `PSPRECOMP_ROLLBACK_TEXSWAP_DUMP=1` (`[TEXSWAP]`: every line a replay did not reproduce, in rollbacks whose re-simulation called the texture
  heap; cls 0x40 = presentation, 0x80 = GE list), `PSPRECOMP_TEXHEAP_LOG=1` (`[TEXHEAP]` allocs / frees of the VRAM texture heap and its overflow with
  backtraces, `[MBUILD]` part builds), `[GEPROBE]` (with the watchdog: the journal history of the lines around a garbage CALL target and the words
  holding it), `PSPRECOMP_ROLLBACK_GEQ_DUMP=<n>`. Test switches: `PSPRECOMP_ROLLBACK_VRAM=1` (undo the VRAM texture heap 0x04110000..0x04200000: the
  replays then reuse the first pass's blocks instead of leaking one per re-simulated allocation; opt-in because the garbage stayed and one run's VRAM
  heap returned FFC7C580), `PSPRECOMP_ROLLBACK_RESIM_GESYNC=1` (wait for the GE after each re-simulated pass; no effect, the queue is already empty).
- **Other split causes, not traced yet:** slot fighter 0's `+0x384` bit `0x800000` set on one copy only (fv3 r1, vf r0, lk r2; nothing in our code writes
  it), an extra's target `+0x308` / action `+0x380` (lk r1), an extra's facing and state (lk r0), the assist gauge one frame apart (ts r1, r2; both copies
  apply the same change at the same battle time), an extra's body root `+0x110` zeroed on one copy (vf r2, right after a garbage list in a replay).

- **12 Dec, workaround A (GE garbage containment, default now):** a display list slice that met unknown commands no longer block-transfers into RAM
  or fires a SIGNAL callback, and ends at its 3rd unknown command (`runtime/src/psp_ge.cpp`, `[GE_GARBAGE_END]`; `PSPRECOMP_GE_GARBAGE_DROP_OLD=1` = old;
  regression `ge_garbage`: a synthetic garbage slice on a private copy of memory, `PSPRECOMP_GE_GARBAGE_SELFTEST=1`). Batch `ga` (8 forced FFA runs,
  `rbqa1211/ga`): 1 in sync (r3, 5 contained garbage lists on B), 7 split, NONE of them the garbage kind (in the earlier batches every run with garbage
  split). What is left: (1) an EX Force sphere absorbed on one copy only (r1, r4, r5: the fighter's `+0x10CA` orb credit counter is 1 on one copy, the next
  frame the EX gauge (`G+0x18`, hashed as `assist_gauge`) is exactly 30 apart = one 3-EX sphere, the gauge is stored x10); (2) a BREAK ending one frame
  apart (r2); (3) float drift of a fighter's matrix / position (r0, r6, r7: 1-4 ulps in block 000, the body block one ulp apart two frames before).
  (`no_drawsync_timeout` still fails in runs with garbage: it counts the guard's "a list ran into data" line, not a stall.)
- **The BREAK bit, decompiled (12 Dec):** break handler H (0x08AE code; H+0x10 owner, H+8 state). State tables: update 0x08AE7CB4 (0D68, 0D70, 0E0C,
  1040, 10B0, 1238), enter 0x08AE7CE4 (1300, 137C, 1428, 1624, 163C, 16A4). State 3 enter (0x08AE1624, a label inside the 1428 body, so the write
  watch named 1428) only sets `owner+0x384 |= 0x800000`; it is reached through a virtual call at 0x08AE5B5C, which is why the Ghidra export never
  showed it. State 3 (the BREAK pause) waits for the three HUD slots at H+0x2a8 (busy word +8) and the owner's motion id outside 500..798; the slots
  are float countdowns (4.0, 30.0, 30.0) decremented by the frame timer's dt (`timer+0x18`), the pause is world time-scale slot 3 (0x08A62280 ->
  slow-motion object 0x08C13A84 -> global step 0). State 4 (FUN_08ae10b0) refills BRV (`H+0x258 += H+0x254 * step`) and clears the bit when the base
  (FUN_08ae0adc) <= BRV. All of it runs in FIELD::MainTask (filter 9: gameplay frames only) and reads no HUD progress, UI step or real time: with
  30 Hz logic every gameplay frame has dt 2.0 (framerate.cpp, and the re-simulation pins it), so the timing is exact by itself. In r2 both copies set
  and cleared the bit on the same frames up to frame 3777; at 4472 / 4473 B's refill reached the base one frame before A's (B's clear came without a
  BRV step that frame), so BRV or the base differed upstream: not traced yet. Watch recipe: `PSPRECOMP_TTRB_WATCH=0:384` +
  `PSPRECOMP_MEM_WATCH_MASK=00800000` (sets: entering 0x08AFE1A4 from 0x08AE5B60; clears: entering 0x08ADFCC4 from 0x08AE11F8).
- **EX Force spheres (12 Dec, decompiled + dissidia.wiki):** spheres spawn when BRV / HP attacks connect, 3 EX each, and are drawn in when a
  fighter is near; the CRYSTAL_MANAGER task (FUN_08abaf14, filter 1: gameplay frames only) moves them and credits the fighter (`+0x10C8` / `+0x10CA` /
  `+0x12A4`, via 08AC2168 -> 08AC27DC overlap -> 08AC1610), and the EX gain (08AEC338 -> 08AEC1EC) reads those counters. FUN_08abbc48 unprojects
  the screen point (0.5, -0.5) through the camera matrix (DAT_089D5EC0+0x720) every frame and passes it into the sphere update: whether sphere
  motion or the credit uses it (each copy's camera differs by design, and a replay keeps the live camera) is the open question; the `ow0` / `ow1`
  watch suites (`PSPRECOMP_TTRB_WATCH=<slot>:10C8`) record the writer, frame and pass type of every credit on both copies.
- **The float drift is a replay that is not exact (12 Dec, `rs`, new diagnostic `PSPRECOMP_ROLLBACK_REDO_STRUCT=1`: every word of the checked
  structures plus both slot fighters' camera controllers that a same-pads re-simulation did not give back, `[REDOS]`):** rs r0 rollback 198 (frames
  1634..1637) wrote slot fighter 0's camera controller (actor+0x2790 here, the dumps' "block A000") +0x74, the look-at spring's velocity, 2 ulps apart
  (3D373C96 / 3D373C94). The walk is camera-relative (FUN_08B38A0C), so that is the position / matrix drift of r0, r6, r7. These rigs run at 30 fps (no
  drawn-only passes: `ARG_WATCH=08B3B4FC` shows every camera step in a gameplay pass), the step is pinned to 2.0 in replays and LiveKeep puts no camera
  memory back, so the input the controller read differently is not found yet. The other `[REDOS]` words are the known by-design ones (fighter
  +0xCF4..+0xCFC effect handle, extras' +0xD00 timers). More split kinds in the watch suites (`ow0`, `ow1`): extras' +0xB240..+0xB248 / +0x834, +0x53C.
  Tally since workaround A: 3 of 12 forced runs in sync.
- **12 Dec, "true full revert" groundwork: what a replay reads that its first pass did not.** A whole-memory host -> guest copy is not possible
  (per-copy kernel uids, GE list uids, per-view effect objects with kernel handles in the gameplay arena; ~2,700 lines differ between in-sync copies),
  so the revert has to be exact locally: every replayed pass must see what its first pass saw. Two diagnostics measure that:
  - `PSPRECOMP_ROLLBACK_STARTDIFF=1` (`[STARTDIFF]`): every live gameplay pass copies RAM + model pool + the host-side bytes into a 10-slot ring; a
    rollback compares memory after the undo and before every later replayed pass with that copy. After the undo the simulation memory is exact (only
    foreign / live-task / sound lines differ). Replays then differ in the camera matrices, the HUD lists and the sound nodes; host bytes in 8 of 100.
    (19 Dec) A host-byte difference names its field: `[STARTDIFF]   field: tagteam.cpp:L call N on the line` (the ttser call; W records each top-level
    call's source line), `past ttser::all (pause / sched seq) +B` or `past the tag bytes (age / lockhold) +B`; an age difference prints both ages.
  - `PSPRECOMP_ROLLBACK_STARTDIFF=2` with a read-marking build (`[RDLEAK]`; `recomp.h` `psp_rmark` / `psp_rwmark` into a per-word map,
    `psp_rmap_set`, `runtime/src/psp_memory.cpp`; diagnostic tree `~/dissidia/work_rmap` with a patched `output/include/recomp.h`, the emitter does
    not emit the marks): the words a replayed pass READ before writing them whose bytes differed from its first pass's start. `PSPRECOMP_RWATCH=lo-hi,...`
    records a short backtrace for every read of a watched range (`[RWATCH]`, resolve with `addr2line -f -e psprecomp_runtime`; source lines need a build with `-DPSPRECOMP_DEBUG_INFO=ON`).
    Results (rd0 / rw0 / rw1, forced FFA): (1) the sound pool's free list (`0999D954`, `0999DF68`, `09B4CF9C`, class FS/T: the live sound task frees
    nodes, never undone) and the fighter's sound handle `+0xCF4` (DC/T); (2) the camera matrices `08C10EB0..`, `08C11500..`, `0BD17Bxx` (P/R, from the
    second replayed pass on: the replayed pass's camera update ran with our hooks' real-time state), read mostly by `FUN_08940ccc` (callers
    0x088A60B8..0x088A61E0, drawing set-up), `FUN_0885e860` via `FUN_08866ba8`, `FUN_0886aed0` <- `FUN_088317cc` <- `FUN_088419ec`,
    `FUN_08821dcc`; (3) the pad slots (an artefact: the first pass's copy is taken before the pump writes the frame's pad, a replay writes it before).
    Every kind also differs between in-sync lock-step copies, so none is shown to split by itself.
  - **Camera hooks ruled out causally:** `nc0`, 4 forced FFA runs with `PSPRECOMP_CAM_FREE=0` + `PSPRECOMP_ROLLBACK_CAM_SMOOTH_MS=0`: 4 of 4 split
    (extras, fighter0 / fighter1 `block1000`), as without. The analog walk is not involved either: the game's walk (FUN_08B38A0C) turns the 8-way step
    by the same camera; the analog heading only replaces the stick-space direction and is identical on every copy.
  - **Pad scratch:** NET_UNPACK writes bytes 0..9 of the SceCtrlData only; write_pad copied the reserved bytes 10..15 (stack garbage) into the pad slot.
    Cleared now (`PSPRECOMP_TTRB_PADBUF_OLD=1`: old). `[RDLEAK]` shows the game never reads them: noise removal, not a split fix.
  - **sd0 split = a lock-target switch one frame apart (open).** `rbqa1211/sd0/run/ffa_rb_0_r0` (forced, host only): at frame 6687 fighter 0
    (`09D0BE10`, A's local human, pad-driven) has `+0x2FC` / `+0x300` = fighter 4 (`09DA3BB0`) on A and still fighter 5 (`09DBEF70`) on B, and its
    `+0x850 / +0x854` (facing) follow; 6685 / 6686 are identical; B's resync from 6686 repaired it. Both copies make the same switch (log
    `[LOCKCHG] ... lock 09DBEF70->09DA3BB0 ... reason retail/unknown`, then target / foe one tick later, cyc 0 -> 1, "retail moved the selector to 1"):
    A's lock block at tag t=216.70 in every pass; B's first pass at 216.73, its natural rollback replayed it at 216.70 (the `assist ... now aims` line
    twice). Not ours: `ai_score_target` / `ai_target` skip pad-driven fighters (their `[AISCORE]` lines agree on both copies), and the governor's state
    (`g_lockmem`, `g_lg_*`, `g_lock_press_t`, `g_cycs`) is in the host save. Next: `lw0` (4 runs, `PSPRECOMP_MEM_WATCH=0;PSPRECOMP_TTRB_WATCH=0:2FC`,
    script `rbqa1211/scripts/lw0.sh`): `[MEM_WATCH] f<frame>` lines (bit 31 = re-simulated pass) on both copies name the writer and the pass where the
    copies part; compare them at the split frame. Diff tool: `rbqa1211/scripts/dumpdiff.py` (pointer words skipped; diff the blocks with pointers by hand).
    lw0 result: the target word was not it; all 4 runs split on `fighter0.block1000` and one frame later its EX gauge (status +0x18; the hash field is
    named `assist_gauge`, it is the EX gauge). That is the sphere credit `+0x10CA`.
  - **EX Force: a sphere absorbed one frame early on one copy (ow1 r3, `PSPRECOMP_TTRB_WATCH=1:10C8`).** Slot 1's credit counter: A 1 at 6786 and 21 at
    6787, B 2 at 6786 and 20 at 6787 (writers `08ABC71C` from 0x08ABF188, `08ABF23C` from 0x08ABE2B8; cleared by `08837124` from 0x08AC0534). Same
    22 spheres, one taken a frame earlier on B; fighter positions identical, so the sphere positions already differed. They are not in the sync hash,
    so they can part any time before. B's "replay" lines at 6787 are the resync from 6786 (resync leaves the sphere objects alone: their lines hold
    pointers). Both RNG words (`09AF84D0`, `09AFB89C`) are equal on both copies at the splits; the sim tasks' effect draws are seeded per frame in
    rollback mode (`simrng`). Open: whether sphere spawn / motion reads a per-copy input (camera point from FUN_08abbc48, RNG through another path,
    a live task), or the undo misses sphere memory. Next: a per-frame sphere-list digest on both copies (first frame and pass where they part).
    Decompiled (sphere pool = manager +0xDC, 0x74-byte particles, state s16 +4; credit FUN_08abf104 -> FUN_08b333a4 `+0x10CA += 1`): the spheres
    draw from a THIRD LCG, `0x09B6B824` (particle library, wrappers FUN_08ac3c54..08ac3de0; seeded once at battle setup by FUN_08ac3c18 from one rand()
    draw), at spawn (FUN_08abfa4c: azimuth / elevation / speed) and in flight (homing start time `rand * 2.0`, FUN_08abcc04 / 08abcc8c / 08abcdd0). The
    camera point (FUN_08abbc48) only builds the billboard vertices. `PSPRECOMP_ORBDIG=1` (tagteam_net.cpp, `[ORBDIG]` per pass; compare with
    `rbqa1211/scripts/orbcmp.py run_A.log run_B.log`): od0, 4 forced runs: the sphere positions, count and the third LCG stayed equal on both copies up to
    every split (r0 parted 94 frames after it); the splits were extras (r0, r3) and fighter 0's state flags (r1 `+0x384` 0x01000000 on B only; r2 A's
    `+0x380` 0x200000 / `+0x490` 0.5 two frames before B's BREAK bit). So the sphere one is a symptom, as are the target switch and the BREAK timing.
  - **The source: a same-pads replay on A that is not exact.** With HOSTONLY, B follows A's first-pass timeline, so any word A's replay does not give
    back is a source. `REDO_STRUCT` (rs runs): besides the by-design fighter `+0xCF4..+0xD00` sound-handle words, a CPU extra's handler pointer at
    `+0x7A4` / `+0x7A8` (r1 f4+7A4 08B8E9E4 -> 08B935DC at frames 4756..4759; r3 f5+7A8 08B908B4 -> 08B90BE4 at 3783..3786, before its extras split at
    4248) and f4's `+0x6F74` (03BD0389 -> 03BD0325, 4161..4164). The CPU's choice in the replay differed from its first pass. Watch batches `xw0`
    (`PSPRECOMP_TTRB_WATCH=x2:7A4`, new extras form `x<extra index>:<hex offset>`) / `xw1` (`x3:7A8`) with REDO_STRUCT name its writer and what it read.
- **Latent (not these runs):** `gauge_sm_hook` (framerate.cpp) keeps its per-machine accumulator in host statics a rollback never puts back; it
  only acts when 30 Hz logic is off (`g_ticks < 2`).

### 13 Dec: a lead the time sync never took off, input delay for it, the phantom-step stamp, host load

- **RP6 vs host: input delay for most of the fight (user report).** The intro plays with 8 frames of input delay, so the faster copy (the RP6 at 60 fps)
  can enter the fight up to 8 frames ahead. The time sync (`comm_battle.cpp`; adv = (ts_local - ts_remote) / 2, slow 3 ms per frame while adv > 0.75
  until < 0.25) treated the lead as "pinned" (lateness >= `g_rb_max - 1`, the rule for a mobile link whose one-way trip is long) and never slowed, and
  `rb_auto_delay` turned the peer's lateness into 3-6 frames of input delay. Three fixes:
  - pinned only when the trip really is long (one-way trip + jitter >= 3 frames, `ts_trip_long`); on a LAN the lead is taken off
    (`PSPRECOMP_ROLLBACK_TS_PINTRIP_OLD=1` = old);
  - the delay pick subtracts the part of the peer's lateness that is our lead the time sync will take off (`behind = (ts_remote - ts_local) / 2`,
    when > 0.5 and the trip is short; `PSPRECOMP_ROLLBACK_DELAY_LEAD_OLD=1` = old);
  - the give-up budget (100 ms x lead, then 600 frames muted) followed the lead at the start of an episode, so a lead that grew while slowing gave up
    early and stayed: it follows the episode's peak now, and a given-up episode does not restart at once (`PSPRECOMP_ROLLBACK_TS_PEAK_OLD=1` = old).
  On the RP6 after the fix: delay 0 for the whole fight, even by frame 411, 246 checks with 0 differing. Scenarios `net_ts_lead`
  (`PSPRECOMP_TEST_TS_HITCH=300:240`: B hitches 240 ms at frame 300) and `net_ts_start` (`150:330`: the intro case), checks `mp_rb_ts_lead` /
  `mp_rb_ts_start`; each opt-out fails one of them (a 260 ms hitch left a 6.7-frame lead, under the pin bound, so `net_ts_start` uses 330 ms).
- **FFA, a friendly hit's HP step on one copy only (phantom-step guard): the guard's frame stamp was not rolled back.** `hpstep_core` (tagteam.cpp) skips
  a second HP step for the same victim / attacker within 20 frames of `g_hpb_frame`; `g_hpb_vic` / `g_hpb_att` were in the host save, `g_hpb_frame`
  was not, so after a rollback the stamp could be newer than the replayed frame and the guard dropped (or let through) a step the first pass took.
  `ttser::all` saves it now (`PSPRECOMP_TTRB_HPBFRAME_OLD=1` = old). Check `mp_rb_hpb_frame` (forced FFA, test aid `PSPRECOMP_TTRB_TEST_STAMPS=1`:
  logs the stamp against the frame counter at restores; >= 100 restores, none with the stamp newer).
- **Still open in FFA:** a redone friendly hit with 0 damage on A and 542 on B (ffa1 r0 frame 1666: the HP step ran but spent no BRV; the slot
  fighter had BRV 0 on A, 1265 on B); an extras split after rapid lock switching (ffa1 r3 frame 8793: A logged a `[LOCKCHG]` at 292.27 that B never did);
  fighter 0 `block300/500/1000` (ffa3 r0 frame 12809, no `[REDOS]` word in the 60 frames before: not a same-pads replay error). Batch `ffa4`
  (`PSPRECOMP_ROLLBACK_RS_PATCHLOG=1`) logs the words each resync patches.
- **FFA: the break rules' end-of-frame step never ran in a replay (fixed, da367470).** `ffa4` r0 split at frame 7559 on the battle clock (B in a world pause A
  was not in: a BREAK one frame apart). Back from there: Cloud's BRV (status +0x14, an extra's BRV is not in the sync hash) differed from t=228.6 s, 25 s
  earlier, and A's forced rollback 922 (frames 6828..6831, same pads) gave `[REDOS] 09D4C704 first pass 03BD0057, re-sim 03BD0027` (base 957 / current 87
  against 39). The extras' and slot fighters' break guards (`xbreak_guard` / `sbreak_guard`: a hit's BRV loss in a break given back, the last-frame BRV
  `g_xbrv_last` / `g_sbrv_last`) ran in `dissidia_tagteam_frame_end`, the game's FRAME_END hook; a re-simulated pass runs the root task pump only
  (`run_resim_pass`), so the replayed hit kept its 24 BRV loss and the next live frame gave back a phantom 12 against the stale last value. Now
  `tt_break_end_step` also runs after every re-simulated pass (`dissidia_ttrb_resim_post`); `PSPRECOMP_TTRB_RESIM_BREAK_OLD=1` = old. Check:
  `mp_rb_hpb_frame` also sets `PSPRECOMP_TTRB_TEST_BRVLAST=1` (at each rollback's end, every extra's last-frame BRV against its BRV now): the fix 0
  stale, the opt-out 449. Forced FFA (`ffa5`, `ffa6`): 7 of 8 runs in sync (before: `ffa4` 1 of 3, earlier batches 3 of 12); the one split (`ffa5` r3,
  fighter0.block000 at 2224) had no `[REDOS]` miss but the by-design sound words before it. Probably also the redone friendly hit with 0 damage (ffa1 r0).
  `PSPRECOMP_ROLLBACK_RS_PATCHLOG=<n>` raises the patch log's cap (300 per resync by default, which the pool lines fill before the fighters').
- **Memory steps, continued.** The 10-minute soak (B at 60 fps, 3 fights): ~3.75 MB/min between steps, one ~32 MB step per fight at a random time,
  mostly freed at the KO, ~15 MB kept per fight (post-KO lows 416 -> 433 MB). A live-bytes tracer (`rbqa1211/scripts/livealloc.so`: live bytes per
  call site of every malloc block >= `LIVE_MIN`, dumped every `LIVE_DUMP` s) shows the heap blocks of 4 KB or more flat (~270 MB in a fight, 126 MB
  after the KO) while the process grew 421 -> 584 MB: not malloc. `soak_rematch` (30 min of fights in one process) reads the post-KO lows over ~9 fights.
- **Memory steps: the driver's orphaned vertex ring, held by glibc (fixed).** `bigalloc.so` with `BIGALLOC_MB=8` (soak3): an 8.5 MB malloc ~10 times a
  second on the render thread, from the NVIDIA driver under `flush_batch()`'s `glBufferData` (the GE vertex ring orphaned at each wrap). glibc's dynamic
  mmap threshold rises to 8.5 MB at the first free, so later blocks come from a heap arena and freed ones are held there (the 26 / 33 MB steps are 3-4 of
  them; livealloc missed them because they are freed). soak4 with `GLIBC_TUNABLES=glibc.malloc.mmap_threshold=4194304`: 14.5 -> 4.6 MB/min on B,
  13.8 -> 3.1 on A, `no_memory_growth` passes, render list +0.3 ms. The runtime now fixes the threshold at 4 MB at start-up on glibc
  (`runtime/src/main.cpp`; `PSPRECOMP_MALLOC_THRESHOLD_OLD` = dynamic); check `tagteam_test.py malloc_threshold` (`PSPRECOMP_MALLOC_SELFTEST=1`: two freed
  8.5 MB blocks under a pinned heap top must not be held; the opt-out holds 17 MB). Smaller steps at fight starts remain (+17-36 MB, freed at the KO).
- **What `no_memory_growth` counts (29 Dec).** Memory in RAM plus swapped out: on a PC that swaps, pages that came back looked like growth. Each run's
  `memory.txt` has the parts (anonymous, files, shared, swapped) every 4 s. Its judgement: the median slope between all pairs of samples of the window's
  second half, the largest step taken out, and a rise below 12 MB in that window is noise (a fit read 36 MB/min out of 8 MB up and down in 32 s). A short
  check therefore sees leaks from ~20 MB/min on, the soaks the slow ones. `tools/test_rss_growth.py`.
- **A resync into another model (29 Dec, a freeze).** With the fighters' models at other addresses on the host, a resync wrote texture bytes over this
  copy's model: 257 motions, and the next draw walked motions that do not exist for ever. The model memory (allocator 0x089DAEE8) has a record behind
  each block. Two gaps let the words in: nobody writes the record of a model loaded before the fight, so its line was never fetched and never compared; and
  the playing-motion words count as checked words, which skipped every block rule. Now `rs_model_records` asks for the record of each block with lines to
  patch (its page's hashes, then the line, looked at only), and a block that is not the same on both copies is left whole, checked words included; the
  motion comes from the fighter. Check `mp_rb_resync_models` (B's model blocks 64 KB bigger: froze at the first resync, 5 of 5);
  `PSPRECOMP_ROLLBACK_RS_MODELBLK_OLD=1` = as before.
- **Bone lists (29 Dec)**: an actor's upper body bone list (+0xA00 first bone, +0xA04 count, +0xA08 up to 100 numbers: "waist" and everything under it) is read
  from this copy's own model file. With NT models on one side only it differed from frame 0 on, and a resync wrote the longer list over a model without
  those bones. Not compared (`netplay.cpp` viewer_mask) and never patched (`rollback.cpp` bone_word). Check `mp_rb_resync_bones`.
- **F5: stale display-list lines after an undo (fix).** The containment of 12 Dec stops garbage from writing memory, but the GE still ran into data after
  rollbacks: every forced FFA run, and 3 of 10 unforced `ffa_rb_100` runs (alltag, 20-27 lists each). Cause as traced on 12 Dec: the undo puts the
  list buffers back to the window's start (an older frame's list) and the replay does not rewrite every list line (draw-only tasks are not re-run), so
  a list called a block a model swap had re-laid out. Fix: each GE-list line an undo changes is marked stale (`rollback.cpp g_gstale`); any write the
  journal sees (game, draw, live tasks, other threads; also through the live line maps before the next take, `dissidia_rbj_line_marked`) clears it;
  marks expire 6 gameplay passes after the rollback. The GE runs stale lines, but walks what it would run first (`psp_ge.cpp ge_walk_is_list`:
  follows JUMPs, CALLs and BASE / OFFSETADDR / ORIGIN; a list reaches RET / END / FINISH, the stall address or 1024 words before any command the
  interpreter does not know): when the pc enters a stale line (straight path only: each CALL is walked when it runs; no list = the list ends,
  `[GE_STALE_END]`) and at a CALL / JUMP in one (its whole target; no list = the CALL is skipped / the JUMP ends the list, `[GE_STALE_SKIP]`).
  A first walk (5c26cc27) took a JUMP as the end of a list and only checked CALL / JUMP targets: deskffa2 (4 forced runs) still had 1-24 lists in data
  per run, from a stale CALL into the texture heap whose target JUMPed into vertex data, and a JUMP onto stale data in the main list buffer. Journal mode only. `PSPRECOMP_ROLLBACK_GESTALE_OLD=1` = off; check
  `tagteam_test.py ge_stale` (`PSPRECOMP_GE_STALE_SELFTEST=1`). Stats in the rollback summary (`[ROLLBACK] stale GE-list lines: ...`).
  The first version (111f1ebb) ended a list at the first stale line it entered: wrong. `PSPRECOMP_ROLLBACK_GESTALE_DIAG=1` (logs `[GESTALE]` with the
  first-pass / restored / current bytes of frame-list lines still stale at expiry) showed those lines are valid older-frame commands (camera matrices 1 ulp
  off, bone matrices) at the heads of both main lists (0x09844B80 / 0x0989D000 +0x140): ending there dropped most of every frame for ~5 frames after each
  rollback (444-690 ends per unforced run, 7000-9500 per forced run). Only a CALL into a re-laid-out block is the hazard.
- **F3 / F4 (ffa8 r1, split at frame 2118 on fighter0.pos + extras): the origin is a CPU extra's hit flag, 37 frames earlier.** At frame 2081 extra
  `09D7BDD0` (spawn index 2) hits fighter 0: `[DMG] lf 2081 ... module step (flags 00000B48 -> 00000948)` on A, `00001B48 -> 00001948` on B (bit 0x1000,
  set in the hit registration FUN_08838734 when the hit info's script +0x2E equals the attacker's +0x180 and the hit object at param_4+0x24 is not kind 1).
  B's extra then chains script 10020 -> 10021 (brain `+0x540` 0x400 pressed on B only); at the split its body pushes fighter 0 (break stagger, script 700),
  so fighter0.pos is a symptom. Not caught earlier: the extras hash has no `+0x380` (netplay.cpp `k_extra_fields`), `[REDOS]` compares only the window's
  end (the bit is transient; 2081 falls between A's forced windows 2075..2078 and 2082..2085), and the brains are outside `sim_ranges`. Ruled out: `+0xD00`
  is the voice slot's time-since-start (FUN_0884E9B0 adds dt, read only by the voice cooldown FUN_0884EA08): by design; the camera controllers are undone
  and no word of them parted; the hit table (`g_hits`, `g_hframe`, `g_exb_lasthit`, `g_chase_int`) is in the ttser save. Open: the writer and pass type of
  bit 0x1000 on each copy (`ffa9`: `TTRB_TRACEW` of every extra's +0x380 and AiPad words, `MEM_WATCH_MASK=00001000`, `HITREGLOG` / `HITFLAGS`).
  Candidates: the brain tick gate (`phase == 3 || kofskip_phase4()`, `slot_comes_back`; `g_rebuild`, `g_banter_q` not in ttser) and live-only frame-end steps.
  **Not the only path (deskffa4, ffa10).** deskffa4 r0 (split at frame 9969) and r2 (130 mismatched frames), ffa10 r2 (10538): the first words to part
  are again fighter0.pos / body / blocks 000, 100, 300, but every extra's +0x380 (`TTRB_TRACEW`, last value per final frame) matched up to the split;
  in ffa10 r2 an extra's +0x380 parted 4 frames after it (a consequence). No `[REDOS]` for the forced window just before (the structures came back
  exactly), so the source is state outside `struct_line`. In deskffa4 r0 a `[LOCKFIX]` ran on B only at the split and rewrote fighter0's lock
  (+0x2FC / +0x300), but block200 (+0x2FC) parts a frame after the position: a consequence too (the lock governor's state is in ttser:
  `g_lockmem`, `g_lg_*`, `g_lock_press_t`). Next: `PSPRECOMP_TTRB_SNAP=1` (the whole guest RAM of each of the last 16 frames, written at the first
  mismatch; ring 8 -> 16 in 2879b602) with `PSPRECOMP_TTRB_SNAP_DIR` in the run dir (not /tmp: a tmpfs with a per-user quota), diffed with
  `tools/ttsnap_diff.py` (ffa11).
  **ffa12 r4 named a source: an EX Force sphere's spin.** With the snapshots kept up to the first mismatch (4f0a4a40; ffa11's two copies wrote
  rings that did not overlap), the only game word that parted at frame 15342 was a sphere's anchor +0x104 (y 13.4, 41566665 / 41566666); 12 frames
  later fighter0's sub-block (+0x27B0) and then its body. The sphere (the fighter's sphere block: heap block {owner, manager *(0x08ABBDF8) + 0x60,
  + 0xDC}, six 0x610-byte spheres from +0x20) spins: FUN_08AB69CC -> FUN_08AB6E64 turns its direction +0x90 a fixed step a frame (6 degrees, the
  rate from the actor's time step FUN_08838300), FUN_0883D074 builds its matrix from +0x80 / +0x90 / +0xA0, and FUN_08831994 sets the anchors
  +0x100 / +0x110 through that matrix (y = 12.5 + 0.9 * up.y, up.y 1 - ulps by the angle). The two copies' spin was 66 degrees (11 frames) out of
  phase in every snapshot and the forced windows did not change it, so the phase parted earlier. Diagnostics (d259aebe):
  `PSPRECOMP_TAGTEAM_EXSPHERE_WATCH=<off>` (watch on the first sphere's word) and `TTRB_TRACEW` items `s<k>:<off>` (ffa13).
  **Root cause (ffa13 r3, fixed b58af1e9): the pause-all actor clocks were not in the rollback save.** The sphere's step is the actor time step
  FUN_08838300, 0 while the actor's +904 / +908 match the global pause masks 0x089C7FD8 / DC. framerate.cpp `actor_dt_hook` ([PAUSEALL]) keeps a
  per-actor map (first / last update by the tag clock) to hold non-fighter actors born before a call-in's match pause, and resets an actor's entry
  when `now < last`. That map lived outside the pause host state, so after a rollback the copy that rolled back saw every clock newer than the
  restored tag clock, reset them and let the spheres spin through the pause (ffa13 r3: spin restart at frame 1634 on A, 1645 on B, 11 frames =
  the 66 degrees). Fix: the map is saved / restored with `dissidia_pause_host_save` / `_load` (opt-out `PSPRECOMP_ROLLBACK_PAUSEALL_SAVE_OLD=1`).
  Check: `mp_rb_hpb_frame` (`PSPRECOMP_TTRB_TEST_PAUSEALL=1`: every restore counts actor clocks newer than the tag clock): 0 with the fix, 1516 /
  891 restores with one under the opt-out. ffa14 (6 forced runs): 5 in sync (ffa13 before the fix: 1 of 4), the spheres equal in every run.
  r5 split at frame 8675 on fighter 0's position 3 frames after a forced redo and right after the host's human lock-mode switch (2 -> 1), with the
  sphere trace equal: a lock-switch path (F4's first case). The client saw the mismatch 15+ frames late, so its 16-frame ring kept one frame up to
  it: ring 32 (847b593b). ffa15 traces fighter 0's lock words (+0x2FC / +0x300).
  ffa15 (8 forced runs): 6 in sync (with ffa14: 11 of 14; before the fix 1 of 4). r4 split at 2371: fighter 0's lock target (+0x2FC / +0x300)
  moved one frame apart (B 2370, A 2371), a retail retarget (no L press), with a HUD / lock-reticle flag 0x08C15BD4 (0x8000) set on A only 23
  frames before. r6 split at 2346: an object (matrix) and a callback queue at 0x09C3B6xx filled on one copy only, from before frame 2327. The
  +0x380 bit 21 that the trace shows apart in many runs (passing ones too) is the viewer-side bit netplay.cpp `viewer_mask` leaves out, not a cause.
  ffa16: TRACEW items `a<hex>` (absolute) and two dereferences (cd269e5a) on fighter 0's lock block (+0xFC target, +0x108 mode, handler +0x1C
  selector / +0x28 cursor) and the HUD flag.
  ffa16 (8 runs): 5 in sync, 2 in sync but past the harness budget (the snapshots + traces run the game at ~1/3 speed), r3 split at 6320
  (fighter0.block800). The "HUD flag" 0x08C15BD4 is a pad button word (single PSP button bits, written by FUN_0890D090; hudwatch2 write watch):
  its edges sit one frame apart between the copies in passing runs too (a sampling artifact of TRACEW), not a cause. The retail lock-cycle
  selector (fighter 0's lock block +0x130 -> +0x1C) parts first in r3 (frame 6157, A 1 / B 2, for 163 frames) and never in passing runs; then
  +0x2FC / +0x300 (6246). Around it the human pressed L with an EX core out (retail moves the selector to the core itself; tick_hook steers it).
  **Root cause (Fable advisor, verified): lockhold.cpp wrote guest memory with a raw memcpy.** Its `wr()` (the hold-L-for-the-EX-core lock writes the
  selector, handler +28 = 2) bypassed the write journal (gw.h). In r3 only B logged `[LOCKHOLD] ... L held 24 ... lock on the EX core`, for A's human: B
  had guessed "L still down" past a 4-frame tap. The rollback put the hold state (`dissidia_lockhold_host_save`) and `g_cycs` back but the selector 2
  stayed in guest memory, and the re-simulated `tick_hook` adopted it (`retail moved the selector to 2`, `sel != g_cyc`). Fix: `wr()` through
  `gw_memcpy` (opt-out `PSPRECOMP_LOCKHOLD_GW_OLD=1`). Check `mp_rb_lockhold_journal` (`PSPRECOMP_LOCKHOLD_TEST_WMARK=1`: lockhold rewrites the
  selector through `wr()` on an unmarked line and counts lines left unmarked): 2000 / 0 with the fix, 2000 / 2000 under the opt-out.
- **F7: the battle freezes after a CPU tag-in (open).** deskffa1 r2 (t=53.5 s) and deskffa3 r0 (t=41.4 s), 2 of 12 forced desktop runs, none of ~24 host
  runs: right after a CPU fighter falls and its tag-in comes in (`[CPUTAG] ... fell: its tag-in CLOUD comes in`; in deskffa3 r0 both CPU extras were
  down at once), the battle clock (`*0x089D6A10 + 96`) stops for good. The game keeps running (brain ticks, lock cycles, streamed reads, the tag-in's
  scripts 240 -> 102 -> 1), both copies stay in sync (0 mismatched frames), no damage lands and the fight never ends; the rollback holds every
  prediction from then on (`entrance-io`: 24 battle-seconds after the entrance's last file read, which never pass). Diagnostic: `[CLOCKSTALL]`
  (tagteam.cpp `clock_stall_check`, log only; `PSPRECOMP_TAGTEAM_CLOCKSTALL=0` = off): once per battle, when the fight's clock (phase 3) has not moved for
  300 frame ends, the battle object's words, the slow-motion channels (`*0x08A62280`), the tag-in / finish state and a `[STATE]` line.
- **Battle clock one step apart under heavy diagnostics (ffa9 r2 / r3).** With `PSPRECOMP_MEM_WATCH` (a compare on every dispatch) the forced runs split
  at frames 486 and 891 on `battle_clock` 2.0 apart (one copy one clock step ahead), with every fighter field after it. Not seen without the write
  watch; a timing-sensitive split under load. Kept in mind, not counted as an issue yet.
- **1v1 item 14: the slower copy quit at the other's KO (fixed).** desksoak2 (soak_rematch on the desktop) FAILED `battle_not_ended_early`: copy B
  reached the match-ending KO, played its finish and sent its LEAVE while A (slower: ~29 ms a frame with GL_STATS) was at frame 6405, the frame the
  finish starts at; comm_battle.cpp's rollback path quit at once ("the other player left the battle"), since A's own finish had not started, and the
  rematch never came (desksoak1 had 4 fights). The leaver's real pads cover every frame up to its KO, so the slower copy now plays them (confirmed frames)
  until its own finish starts, and quits only when they run out. Opt-out `PSPRECOMP_ROLLBACK_PEERLEFT_PLAY_OLD=1`. Check `mp_rb_peer_left_ko` (mp_fast
  plain 1v1, rollback, `NETLINK_TEST_KO=300`, new test aid `PSPRECOMP_NETLINK_TEST_FIGHTER_LAG=0:40` slows A): passes; with the opt-out A quits at 293.
- **Lock step (rollback Off): the slower copy quit at the other's KO (fixed 28 Dec).** `mp_group5v5` 2v2: the leader, still on the KO frame with the
  other's pads already here, took its LEAVE and quit; its watchers after it. The lock-step path had none of the handling above. Both paths now use
  `peer_left_frame` (comm_battle.cpp): play on the other's real pads, then the finish alone; a leave in mid-fight still ends the battle within the input
  delay. Opt-out `PSPRECOMP_NETLINK_LSLEFT_OLD=1`. Check `mp_ls_peer_left_ko`; `PSPRECOMP_NETLINK_TEST_LEAVE=<player>:<frame>` is the mid-fight leave,
  and `FIGHTER_LAG` now slows lock-step copies too.
- **Memory, item 12 (continued).** With the malloc fix the in-fight growth is the rollback shadow's first touch (128 MB calloc, freed at the KO; soak5),
  but the 30-minute soaks still rise ~3 MB/min outside malloc (rematch3: anon 332 -> 375 MB in 12 min with malloc in use / held free flat).
  rematch4 (`smaps_sampler.py`): ~30 MB in 10.7 min per copy, most of it in anonymous mappings that grow by gigabytes of address space (2.5 -> 8.2 GB in
  4 min, then new ones) with ~2 MB resident per GB; malloc's mmapped total is flat, so they are mapped directly, most likely by the NVIDIA driver.
  rematch5 samples the driver's per-process GPU memory (`rbqa1211/scripts/gpumem_sampler.sh`) to see whether it is a GL object leak.
  rematch5 (30 min, build 808b922c, host GTX 1660): per process GPU memory 522 -> 652 MiB (~5 MiB/min), address space 6 -> 55 GB, resident
  424 -> 577 MB; threads stay at 10-11. So GL / the driver keeps allocating. Not the GPU vertex cache: it is keyed by the decode cache's entries,
  which were capped at 64 MB then, and the soak's decode cache reached only 18 MB. `PSPRECOMP_GL_STATS=1`
  now prints `[GLOBJ]` every 10 s (running totals of every GL create / delete / storage call, 657c3f50) to find the object kind that grows;
  desksoak1 runs the same soak on the desktop's AMD GPU (`rbqa1211/scripts/desksoak.sh`, smaps + DRM fdinfo) to see whether it is NVIDIA-only.
  Result: desksoak1 (AMD, desktop) grew 3.6 / 3.5 MB/min resident, like the NVIDIA soaks (rematch3-5: 3.0-4.2), so not NVIDIA-only; desksoak2
  (`GL_STATS=1`) shows no GL object leak: textures are made and deleted at the same rate (~3 a second, each with mipmaps), 267 alive the whole run,
  buffers / framebuffers / VAOs flat. The GPU memory growth on NVIDIA is the driver keeping memory from the texture churn. (The desktop's smaps
  sampler never matched a game process: it now logs what it sees.)
- **FFA "RESULT: no entry on either copy" was the harness budget.** ffa7 r3 (ffa_rb_100) and deskffa1 r2 / r3 (forced ffa_rb_0) had 0 mismatched frames
  and no result: the humans were out and the CPUs fought on (battles of 380-610 s; deskffa1 r2 ran 18205 frames = 607 s), past mp_diverge's hard budget of
  3 x `secs` (600 s). FFA now gets 5 x `secs` (1000 s, inside the 1500 s scenario timeout); `MPD_FFA_HARD_OLD=1` = 3 x.
- **no_noop_rollbacks in forced FFA runs was a suite bug.** The check skips forced-rollback scenarios by their env, but the forced FFA batches set
  `ROLLBACK_FORCE` through `RBQA_ENV`, which it did not read: it failed every ffa5 / ffa6 run on the forced rollbacks' by-design differences. It reads
  `RBQA_ENV` / `RBQA_ENV_B` now.
- **det_force7_30 memory measured the warm-up** (memfix1, with the malloc fix): 384 -> 408 MB in its 64 s fight. Now 90 s measured from 40 s, like det_force5_start.
- **Desktop 60 fps fails are OpenGL.** Suite runs on the desktop are offscreen, SDL's offscreen driver has no Vulkan window, so the game falls back to GL on
  the 7900 GRE; there the render thread takes 10-15 ms a frame with rollback on or off (lock-step `mode_rb0_0` 12.5 ms; host GTX 1660 ~3 ms), and a 60 fps
  copy runs ~50 fps (`det_force_30v60`, `net_30v60_100` fail `fps` alone too, `desk_fps1`). Run the 60 fps scenarios on this host. The `[PERF]` GPU clock
  read the idle iGPU (fixed 1ac789fd: the card with the most VRAM).
- **Host load invalidates results.** 6 game pairs at once on this host gave copies a median of 4 fps (GPU contention on the GTX 1660) and failures that are
  not real; keep it to about 4 pairs. Long lists run on the desktop (`rbqa1211/scripts/desk1v1.sh`: `tt_remote` prepares `~/dissidia/reg_remote` there,
  results rsync back to `rbqa1211/<run>`).
- **Memory steps (`no_memory_growth` on `net_30v60_100`, `det_force7_30`).** The guest's 128 MB is flat. The growth is one host anonymous mapping
  (26 MB on A, 33 MB on B) that appears at once, at a different time on each copy, and is freed at the KO; `[heap]` grows 4 MB. Sampler:
  `rbqa1211/scripts/smaps_sampler.py <run dir> <out.jsonl>` (per mapping, anon split by size). Allocation tracer: `rbqa1211/scripts/bigalloc.so`
  (`RBQA_ENV="LD_PRELOAD=<path>;BIGALLOC_MB=16"`, `[BIGALLOC]` lines with a backtrace for every allocation >= 16 MB).

## Known failures (open, ranked by severity)

Reproduce a 1-on-1 failure with `tools/rollback_suite.py run --only <scenario> --repeats 5` (logs in the run dir: `run_A.log`, `run_B.log`, `result.json`).

00. **1v1 at mixed frame rates: a cut-in ends one frame apart (12 Dec, desktop `rbqa1211/v1d_igpu/run/det_force_30v240_r0`; FIXED, see the end of this entry).** A at 30 fps,
   B at 240 (92 median on the iGPU). A hold (summon-like cut-in, ~1.3 s) in a forced-rollback 1v1: B's fighters step again at frame 3205, A's at 3206;
   at the check of 3210 battle clock (`45AE8B29` / `45AE7B29`, one 2.0 step) and both fighters' `motion_time` are one step apart; 8 divergences in the
   run, each repaired by a resync (agree at the end; same-pads replays exact). Earlier passes of this scenario (host, all1v1) had no hold in them. The
   copies see the hold differently: A (30 fps: 30 Hz logic off, every pass a gameplay frame) counts barriers from frame 3168, B (30 Hz logic on, no
   pass is a gameplay frame while `battle_running()` is false) from 3126, and B delivers lock-step frames in passes that are not gameplay frames while
   its clock-paced 30 Hz passes run the cut-in. Not this branch's code (framerate.cpp is main's). Diagnostic `PSPRECOMP_ROLLBACK_PASSLOG=2`: every pass
   from a hold until 20 frames after it (`[PASS] mask m frame f -> f' l30 <bits: 1 running, 2 30 Hz logic on, 4 gameplay pass> step <global step>
   slowmo <step>/<time left>/<flags>`). Repro batches: desktop `rbqa1211/c240` (30v240 + 30v60, 4 runs each, `DRI_PRIME=1`: the desktop's headless
   runs use the iGPU without it, which fails `fps` everywhere).
   **Cause (12 Dec):** not the 30 Hz pacing. A pass of a held fight is a marker record and a barrier (never re-simulated), but its frame was delivered like a gameplay
   frame: `rb_frame` may guess in it (the floor and `steady` allowed it in the first pass of a hold), and a late word pending at its start was only taken at the next
   gameplay pass, behind the barrier. Both runs that split show it on A in the first pass where its `battle_running()` went false: `late word for frame 3168 not
   re-simulated: a barrier at frame 3206 lies between` (v1d_igpu), `... 3434 ... barrier at 3471` (host `rbqa1211/pl0` r1; r0 had no hold on A and passed); the
   fighters then step again one frame apart and the checks differ from the next one on. (The game ignores pads in a summon cut-in, user note, but the delivered word still
   lands in its pad state, and an EX Burst cut-in reads pads.) **Fix:** in such a pass (`rollback.cpp`, 1v1 provider; with 30 Hz logic only its gameplay passes, which run
   the net task) every played frame is confirmed first (`dissidia_comm_rb_confirm`), a wrong guess among them is re-simulated there, before the barrier, and
   `comm_battle.cpp` delivers the frame strictly, on the real pad (`[NETLINK] frame N: a pass of a held fight (cut-in) plays this frame on the real pad`). No cost: such
   passes were lock step already (issue #223). `PSPRECOMP_ROLLBACK_HOLD_GUESS_OLD=1`: as before. Check `tagteam_test.py mp_rb_hold_guess` (mp_fast plain at 90 fps,
   `TEST_STALL=12:4`, test aid `PSPRECOMP_ROLLBACK_MISPREDICT_HOLD=10`: every 10th frame of a hold pass on a wrong guess where the pass may guess; fails with the opt-out).
   **Second cause, FIXED (12 Dec, see the end of this paragraph): with the fix, 30v240 runs with a hold still split: B (240 fps, 30 Hz logic on) ends the hold one delivered frame early.** Host
   `rbqa1211/sm0/pl1`, `ex3hd`: at the first check after the hold the battle clock (bs+96) and both fighters' `motion_time` are exactly one 2.0 step apart.
   `PSPRECOMP_ROLLBACK_HOLDDIFF=1` (snapshot of 0x08800000-0x0A000000 in each pass of a hold, logs the words the pass that ends it changed): B's fighters step again
   **in a drawn-only pass** (r3: pass bits 2 -> 3, frame 1190 -> 1190; r0: the pass after gameplay pass 1840), A's (30 fps, every pass a gameplay frame) at the frame
   boundary one frame later. Words both copies changed at the end: `0x089D6CA0` 0x101 -> 0, bs+0x2C / +0x30 / +0x58 2 -> 1, bs+0x75C 1 -> 0, the task flags' pause
   bit (..03 -> ..01). Four pool nodes (`08B93F6C` / `FB0` / `FF4` / `08B94038`, +0 float) held 5.0 on B and 10.0 on A when freed: whatever counts the hold ran one
   step further on B. Drawn-only passes run the battle scene list with the pause filter (4, 4) (`framerate.cpp task_run_hook`) and other lists unfiltered, so a
   pause-safe task that times the hold can advance on them. The holds in these runs are NOT summons: the 1v1 communication battle loads no stone (summon entries
   bs+0x754 stone 0, uses never spent; scripted R + Circle with the work save's Vaan (Asura, manual) or Lightning does nothing; `rollback_suite.py` `[SUMSTATE]`
   notes), and the random pads never press R. (Correction, same day: the work save's stones are AUTO ones, the "A" orb label; the holds in the random fights are those AUTO
   summons. The user's current save (cloud sync, Vaan Set A = Asura, manual, stone 28) summons on cue: `RBQA_SAVE=<ms0> rollback_suite.py run --only det_summon_30v240`.)
   **Cause:** `PSPRECOMP_L30_HOLDRUNLOG=1` showed that while the game holds the fight it runs the scene list with its own pause filter **2/2**, and `task_run_hook` only
   rewrote 1/1 for drawn-only frames: on the 240 fps copy every pause-time task (the cut-in root `FUN_08A22978`, flags 3, and the skip list's gameplay tasks, flags
   FFFFFFFF) ran on every displayed frame instead of once per 30 Hz frame, so the cut-in's counters ran ahead and it ended a frame sooner than on the 30 fps copy.
   **Fix:** a drawn-only frame of a paused battle runs 6/6 (paused AND drawn-safe) minus the skip list (`framerate.cpp`, `[L30] drawn-only frame of a paused battle`);
   `PSPRECOMP_L30_PAUSEDRAW_OLD=1` = old. Results: `det_summon_30v240` (scripted Vaan summons) old code split in 4 of 5 fights (`sm0/ex7`, `sm9old`, B's fighters step
   again one frame sooner each time), fixed 0 of 4 (`sm8fix`, both copies end the cut-in on the same frame, a second summon in one run too); the 240 fps copy's cut-in
   still draws smoothly (`PSPRECOMP_ROLLBACK_HOLDREC` frames). Check `tagteam_test.py mp_rb_summon_mixed` (mp_fast plain, A 30 / B 240 fps, `FORCE=7`, test aid
   `PSPRECOMP_NETLINK_TEST_SUMMON=0:600:28`: slot 0 asks for a summon at frame 600 with Asura put in its entry, no save setup): PASS twice with the fix, FAIL with the
   opt-out (B ends the cut-in at 700, A at 701). Still open, separate: 30v240 EX Mode fights split with no hold (`det_exmode_30v240`, 3 of 4 in `ex6hr`; first value
   apart `fighter0.camctl` or a fighter's position; `PSPRECOMP_ROLLBACK_CAMDIFF=1` showed no drawn-only change of the camera controllers). Every suite run now records
   3 frames per copy at each split (`desync_A_f<frame>/`, `desync_B_f<frame>/`, `PSPRECOMP_ROLLBACK_DESYNCSHOT`).
   **EX Mode split = EX Force spheres taken a frame apart (12 Dec, `rbqa1211/sm0/ex13orb` .. `ex18x`, FIXED).** The first hashed difference is a fighter's
   `block1000` / EX gauge (`G+0x18`, hashed as `assist_gauge`): one 3-EX sphere credited a frame earlier on one copy. Ruled out: the EX Mode drain
   (FUN_08AEC000, 16.67 / frame, identical on both copies, `PSPRECOMP_NETLINK_TEST_EXLOG=<from>-<to>`), drawn-only passes changing the spheres or the
   sphere RNG (0 of all drawn-only passes in every run), the camera, the sphere manager's stop switch (+0xDA, `MEM_WATCH=09AE9D34`, `MASK=00FF0000`: it
   flips twice a fight, same frame and gameplay pass on both copies). Decompiled: the CRYSTAL_MANAGER task (UpdateFirst 08ABAEF4 every pass clears +0xDB;
   Update 08ABAF14, gameplay passes only: FUN_08ABBC48 -> FUN_08ABE214 moves the spheres, FUN_08ABFE70 = the intake; UpdateLast 08ABAF34 builds the
   billboards when Update did not run). Intake (FUN_08ABFE70): the free spheres sit in 3 distance buckets (pool +0x4C / +0x58 / +0x64) scanned in slices
   by cursors (pool +0x70.., periods 10 / 20 / 30 frames); a sphere within a fighter's intake range starts homing (one draw of the particle RNG
   0x09B6B824, FUN_08ABCC04), at most 3 per fighter per frame. The range (fighter entry +0x10, FUN_08AC0894 / 08AC0A40) = base + ability 0x81 (EX Intake
   Range), a fixed value while attacking / in a damage state unless abilities 0xEE / 0xEA, none under 0xEC: the wiki's gain / no-gain rules. The entry's
   point is the fighter's +0x100 position. Every caller of 0x09B6B824 is in this code (spawn, homing start, EX Cores). Found with `[ORBSTOOD]` (sphere
   hash per confirmed frame) and the pool header in `[ORBDIG]`: the copies' sphere pool header parts 4 frames after a slow motion of the
   "1 frame, gap, long" kind ends (5 of 5 split runs checked: e.g. slow motion 1780..1790 -> header apart from 1794); one copy's header stays put for
   ~4 frames while the other's moves (a scan or a pass of the update one copy runs and the other does not), later the cursors run 1-2 frames apart,
   the RNG draws shift and a sphere is taken a frame apart; the hash split follows 480-1830 frames later.
   **Cause:** the sphere manager word `mgr+0xD8` (0x09AE9D34) was in LiveKeep's `P_WORDS` (kept as the live frame had it, for the update-ran byte
   +0xDB), but the same word holds the stop switch +0xDA (set by FUN_08ABB5BC at an EX Burst / KO slow motion, cleared by FUN_08ABB570). When a live
   pass set +0xDA and a rollback then replayed the frames before it, the replays ran with the sphere update stopped (`[ORBX]` `mD8:1000101>10101` on the
   replays of 1856-1858 after live 1860 in `ex18x` r5): the scan cursors and EX Cores skipped those frames on one copy only. **Fix** (`rollback.cpp`
   `P_WMASK`): keep only byte +0xDB of that word live; +0xD8..+0xDA come from the snapshot. Opt-out `PSPRECOMP_ROLLBACK_PARITY_D8_OLD=1`. Check
   `mp_rb_crystal_stop` (30 v 30, `PSPRECOMP_ROLLBACK_FORCE=7`, the new test aid `PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP=<from>-<to>[,...]` sets +0xDA over
   those frames on both copies; every confirmed frame's sphere hash `[ORBSTOOD]` must equal its first pass `[ORBFIRST]`): PASS with the fix, FAIL with
   the opt-out (copy A differs at 503, 524, 552, 573, 706, 727). `det_exmode_30v240` after the fix: 8 of 8 PASS, no differing check (`rbqa1211/sm0/ex19fix`; before: 6 of 8 split in `ex17da`). Diagnostics: `PSPRECOMP_ORBDIG=1` (`[ORBDIG]` per pass, `[ORBFIRST]`, `[ORBSTOOD]`),
   `=2` adds `[ORBX]` (every word the sphere / EX Core update reads or keeps, per pass start / end, as changes), `PSPRECOMP_ORBDIG_DUMP=<from>-<to>`
   (`[ORBW]` per sphere, `[ORBF]` per fighter entry). Tools: `rbqa1211/scripts/orbcmp2.py`, `orbw.py`,
   `hdrshift.py` (the first `r` digest after an undo carries the frame the rollback started in: the tools skip it).
   Side findings: `no_memory_growth` failed 7 of 8 70 s runs at 30 v 240 (a warm-up of host-side caches that flattens after ~80 s, both copies; the
   mixed-rate scenarios now run 120 s with `rss_from=50`, `rss_mb_min=30` as `det_force_30v240`); after a split in `ex15s` r3 the copies resynced
   every ~70 frames (1950, 2030, 2100, ...; the first fighter's `no request now: second fighter 0, ... wait -573062540 ms` only says that copy does not
   ask, the second fighter asked and was served): each resync repaired the hash, but ~2300 lines were left whole (their pointer words differ: the
   spheres sit in other pool objects on each copy), so the split came back. With the sphere fix that split no longer starts, but any other split (an injected
   fault, a real one) still left the spheres apart after its resync: see the next paragraph.
   **Resync leaves the EX Force spheres apart / mixed (12 Dec, `fault_corrupt_learn` in `all1v1h` and `cl1`, FIXED).** After the injected drift every resync
   "repaired" the checked hash but left 600-930 lines whole ("their pointer words differ"); the copies split again 60-300 frames later on `fighterN.assist_gauge`
   (the EX gauge, 30 apart = one 3-EX sphere), and twice the patched copy hung: once in the re-simulation of the resync (`all1v1h` r0, no "done"), once right
   after it (`cl1` r3: the GE ran display-list garbage, then the UI task looped in FUN_088DBE64, the HUD keyframe walker: `PSPRECOMP_ROLLBACK_WATCHDOG=1`). The
   sphere pool links its spheres by pointer (free list `pool+0x1C/+0x20`, three bucket lists `+0x44..+0x6C`, all pointing into the sphere array), so the resync
   patched a sphere's state lines and kept its list lines, and the by-design learning (the first resyncs, frames 263 / 383) had learned the free slots' leftover
   words (+0x1C..+0x70 of most slots differ per copy until a sphere is spawned there; ~150 such words kept per resync). **Fix:** the CRYSTAL_MANAGER (minus the
   billboard buffer index +0xC0), the sphere array, the fighter entries and the EX Cores are checked structures (`sim_ranges`): patched word by word, their
   pointers into each other too, and never learned as by-design (`orb_line`). Opt-out `PSPRECOMP_ROLLBACK_RS_ORBS_OLD=1`. Check `tagteam_test.py
   mp_rb_orb_resync` (runs the new scenario `det_orb_resync`: random pads, B alone stops its spheres over frames 900-1000 with
   `PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP=B:900-1000`, the new `B:` / `A:` prefix; a resync asked for at 1100 with `PSPRECOMP_ROLLBACK_RESYNC_AT`; from 60 frames
   after the last resync both copies' pool header, counts, EX Core manager, sphere RNG and sphere positions must agree, `[ORBX]` at `PSPRECOMP_ORBDIG=2`): PASS with
   the fix (0 of ~970 frames differ), FAIL with the opt-out (bucket lists differ, or the copies keep splitting and resyncing; one opt-out run's patched copy hung
   after the resync). The fighter entries hold per-copy leftover words (+0x00 high bytes, +0x14, +0x44, +0x30 a heap pointer) the game does not compare.
   **Follow-up: the sphere billboard buffer (12 Dec, `rbqa1211/cl2`, `cl3_*`, `cl4_*`; FIXED).** With the fix above `fault_corrupt_300` hung or drew GE garbage
   right after a resync in 4 of 8 runs (`cl2`: the re-simulation stuck in the model layer walk FUN_0894A7AC -> FUN_0894BA60 -> FUN_08957344; `cl3_holdold` r2 / r3:
   `[GE] Hit command limit` / `a list ran into data` in the list at 0x0989D000 right after the resync, the "commands" vertex colours 0xEFFF0040 / 0x4FFF8040);
   with `RS_ORBS_OLD` 0 of 4. The manager's billboard vertex buffer at +0xB4 (+0 on, +0x0C index = +0xC0, +0x10 / +0x14 the vertex count of each buffer,
   +0x18 / +0x1C the two buffers; FUN_08ABABDC hands out buffer[index == 0], FUN_08ABAA94 stores the count and flips the index, from FUN_08ABBC48) shares lines with
   the checked words, and `rs_apply` patches every differing non-pointer word of a checked line, inside a range or not: leaving +0xC0 out of the range did
   nothing. The index and counts came from the other copy, the vertices stayed this copy's, and the next draw submitted a count that did not match its
   buffer. **Fix:** +0xB4..+0xD3 are kept per copy (`orb_bb_word`; logged `N EX sphere billboard buffer words kept`). Opt-out
   `PSPRECOMP_ROLLBACK_RS_ORBBB_OLD=1` (patched, logs RSINV: `resync_invariants` fails). `cl4`: `fault_corrupt_300` 6 of 6 PASS, 0 GE errors (opt-out: 3 of 4
   FAIL `resync_invariants`). Check `tagteam_test.py mp_rb_orb_billboard`: `det_orb_resync` with the test aid `PSPRECOMP_ROLLBACK_TEST_BBSERVE=1` (the serving
   copy's snapshot, not its memory, has the index's bit 1 set or cleared, so the player always gets a differing billboard word): PASS 2 of 2 (kept at both
   resyncs), FAIL with the opt-out. `det_orb_resync` runs 90 s with `rss_from=40` now (in 60 s the 10-18 MB step at the resync alone read as 45-130 MB/min).
   **The model layer hang: the effect arenas (12 Dec, `rbqa1211/cl6_*`, `cl7_*`, `cl8_*`; FIXED).** `mp_rb_orb_resync` (no aid) hung once after the forced
   resync at 1094 with both fixes, and `det_orb_resync` with `RS_ORBS_OLD` hung the same way (1 of 4): not the sphere ranges. The hung resync (`cl6_orbsold` r1,
   frame 1910, `RS_PATCHLOG`) had patched a particle emitter's pool (FUN_08957344: pool r10 = 0BCFB180, first 0xA0-byte particle r11 = 0BCFB1B0) with the host's
   object at that address, 0x20-byte float records: +0x1C capacity / count `00040004 -> 3F216CAA`, so the pool-full test never fired (analysis with a Fable advisor
   agent). Most words a resync patches are in the effect pool's region 2 bridge (`cl6_orb` r0: 34,849 of 42,395): the effect pool and the sound heap are handle
   heaps (hooks_models.cpp: 64-byte headers {id, size, used / locked, prev, next}, 0x40 aligned) and the game sub-allocates its effect objects inside one block
   allocated at boot (id 2, 0BCCEFC0..0BD2F000, ~390 KB) in each copy's order, so lines without pointer words were patched word by word: two effects mixed.
   **Fix (`rs_apply` fx_block):** blocks allocated before the fight (id below the heap's next id when the tracking started, `g_hh_id0`) stay each copy's; a block
   allocated in the fight is patched only when its header (id, size, flags) is the same on both copies and none of its fetched lines is one the ptr-line /
   zero-line rules leave whole; header lines are never patched; the bridges' gap blocks are not blocks (logged `N differing lines of M handle-heap blocks left
   whole` and the blocks). Opt-out `PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD=1` (logs RSINV). Check `tagteam_test.py mp_rb_fx_block`: `det_orb_resync` with the test aid
   `PSPRECOMP_ROLLBACK_TEST_FXSERVE=1` (the serving copy's snapshot, not its memory, has one non-pointer word of a setup block's line changed): PASS (the player
   kept 786-787 arena lines at each resync), FAIL with the opt-out (`resync_invariants`, 13 lines patched). `cl8`: `det_orb_resync` 6 runs and
   `fault_corrupt_300` 4 runs, no hang and no GE error, every split repaired (only kept block: id 2). `no_noop_rollbacks` skips scenarios with
   `NETLINK_TEST_CRYSTAL_STOP` / `ROLLBACK_RESYNC_AT` now (their resync re-simulates from the patched state: 30 lines in 3 of 16 `det_orb_resync` runs, with and
   without the sphere ranges). Tag team: a character loaded mid-battle puts its package here after `g_hh_id0` (tag battles do not resync this way).
   **Open: the text system's glyph batch.** `cl7_orb` r1: right after the resync at 2060 the GE ran into data (`a list ran into data`, recovered). The resync
   had patched the text system's object at 0x098F5B48 (`0x098F5940..0x098F5D40`, next to the BGM streamer: a count `0x62 -> 0x89` and glyph quads, colour
   FF008080), presentation like the sphere billboards; its writer is the 2D system's frame update FUN_0885A398 (*(0x089D4DC8)). Not seen in `cl8`.
   **Known limitation: after a resync the GE runs into data (12 Dec, `all1v1h2` / `cl9_fc` `fault_corrupt_300`, 1 run in ~6).** Right after a resync
   (r2: the one from frame 420) the live lists of the next ~1-2 s run into data (16-20 contained slices: the guard ends them, restores the GE state, no
   transfer / SIGNAL). `[GEPROBE]` now also probes the lines around a list's first unknown command (`psp_ge.cpp` guard `pc0`, with the watchdog): 098B0140..
   are GE-list / presentation lines written by the passes after the resync (p/435, undone 434), not undone-and-left bytes, so a list builder wrote data
   where the list expected commands (likely a block sized from a per-copy count and filled from a patched one); the resync patched no list address. Not
   traced further (usage limit). Suite: contained garbage fails `no_drawsync_timeout` outside the `fault` scenarios only (`ge_garbage_lists` metric;
   `RBQA_GE_GARBAGE_STRICT=1`: everywhere); drawsync timeouts / command limit fail everywhere. Also `no_stall` keeps gaps that end after the first
   match-ending finish apart (`max_gap_after_ko_s`: the random pads won, the finish and rematch send no checks; `all1v1h2` det_force_30v240 42.6 s,
   net_jit 6.7 s; `RBQA_KO_GAP_OLD=1`: counted). `all1v1h2` (30 scenarios after all fixes): 24 PASS; the `no_memory_growth` fails there (25-36 MB/min) did
   not recur in `cl9` (4-11 MB/min, same build).
   Other suite findings from `all1v1h` (12 Dec, 22 of 28): `fault_corrupt_300` / `fault_corrupt_pad_300` `no_noop_rollbacks` = the injected fault's own lines
   (93 on B only, inside the fault window): the check skips scenarios with `PSPRECOMP_ROLLBACK_CORRUPT*` now; `net_30v60_100` `no_memory_growth` 27.2 MB/min = the
   host-cache warm-up of the mixed-rate fights: 120 s, `rss_from=50` now; `net_reorder` / `fault_corrupt_pad_lag` `fps` = the cut-in lock step above (#223).

0. **A cut-in that holds the fight runs in lock step (issue #223; `net_jit` `fps` min 7.3, 11 Dec).** While the game holds the fight (a summon cut-in, ~1.3 s),
   no fighter steps, so `dissidia_fight_logic_frame()` is false. Every frame delivered in such a pass becomes a barrier
   (`barrier after frame N (delivered in a pass that is not a gameplay frame)`) and nothing is predicted past it, so the copies advance one frame per
   one-way trip: 150-280 ms of logic per frame and 7.3 fps at SIMLAG 100,80,0. The other net runs passed only because no hold happened in them.
   Options (issue): a summon's cut-in always plays out the same (user note), so its frames can be predicted, or fed the same fixed pad words on both copies,
   given a hold test from battle state rather than pass counts; for other holds, record the passes like gameplay passes with a barrier only on file IO.
   **FIXED 12 Dec (option 1, `rollback.cpp` `hold_as_logic`).** Fixed pad words through the hold (option 4) need both copies to agree which frames are held, and
   they cannot: the hold is seen through `battle_running()`, which counts display ticks (60), so a 30 fps and a 240 fps copy enter it at different frames. Instead a
   pass of a held fight that would otherwise be a gameplay pass (no 30 Hz logic, or its logic-now pass) is recorded, predicted and re-simulated like one; file IO
   in it still makes a loading barrier (the gameplay rule). The class only decides how a copy records and delivers the frame, never what the frame does, so the
   copies need not agree on it. The re-simulated hold passes are exact: `mp_rb_summon_mixed` (30 v 240 fps, FORCE=7 over a summon) 0 VERIFY differences, full-state
   VERIFY noise as in any forced run. New scenario `net_summon_100` (SIMLAG 100,20,0, a summon by each side via `PSPRECOMP_NETLINK_TEST_SUMMON` at frames 840 / 1590,
   new suite check `holds_happened`): fps min 8.1-8.3 before (FAIL), 29.9-30.0 after. Opt-out `PSPRECOMP_ROLLBACK_HOLD_LOGIC_OLD=1`; check `tagteam_test.py
   mp_rb_hold_lag` (runs `net_summon_100`; fails with the opt-out).
   Side finding: `det_summon_30v240` / `det_summon_lt_30v240` never summoned. They pressed R + Circle on a timer while the random pads ran, and a fighter caught in a
   stage trap (a Banish Trap at the 20 s cue, user) or busy in an attack does not summon; 0 holds in `all1v1h`. They use the test aid at frames 840 / 1590 now
   and require 2 holds per copy (`min_holds`). With real summons their 240 fps copy steps 25-70 MB as the summon assets load and free (37-65 MB/min in the
   50-120 s window, the old hold path alike; a 180 s run plateaued at ~4 MB/min, but its random pads KO'd a fighter and a rematch started): `rss_mb_min` 90 there.
   Validation (12 Dec, `rbqa1211/hv1`, `hv2`): `mp_rb_hold_lag` PASS (FAIL with the opt-out), `mp_rb_summon_mixed`, `mp_rb_cutin`, `mp_rb_crystal_stop` PASS,
   `mp_rb_hold_guess` PASS (it checks the barrier path, so it runs with `PSPRECOMP_ROLLBACK_HOLD_LOGIC_OLD=1` now), `det_summon_30v240` 2 holds per copy,
   `resim_exact` 0, `det_exmode_30v240`, `det_force7_30`, `net_jit` PASS. On a loaded host `no_stall` read 2-6 s gaps in `det_summon_30v240` while both copies
   logged a check every 10 frames throughout (the suite times lines when it reads them).

1. **Copies split and stay split; no out-of-sync report** (`net_*`, 74 % of runs diverge, 48 % end diverged). Command: `rollback_suite.py run --only net_100 --repeats 5`.
   Evidence: `runs/base_net/net_100_r*/result.json` (`divergence_frames`, `unrepaired_at_end`), `runs/base_net/net_0_r2` (no lag: first differing check at frame 780, 217 differing checks, 27 resyncs done
   and still diverged at the end). 19 runs differ already at the check of frame 10. The player gets no toast (`oos_toast` 0 in all runs). Suspected: the fight-start loading passes (known, see
   multiplayer.md "Loading passes") plus resyncs that do not converge (the by-design noise lines); a divergence that survives 27 resyncs means the resync patches the wrong thing or the divergence is re-created every frame.
1b. **FFA with rollbacks splits on one word of one fighter (12 Dec, open; issue #224).** `ffa_rb_0` with `PSPRECOMP_ROLLBACK_FORCE=7`: about 3 of 4 runs split
   (12 Dec batches cs / cp / vf / ts / lk: 20 of 25), lock step 0 of 6. Two kinds (see "FFA splits after rollbacks and the GE-garbage lists" above):
   (a) after a rollback the GE runs display-list bytes that no pass of the current timeline wrote (restored by the undo, not rewritten by the replay),
   their CALL / BASE words point into reused model blocks or wrong segments, and the garbage's block transfers write over the model pool (proven once,
   gl r1); (b) single words of game state that a replay does not reproduce and nothing we know writes: slot fighter 0's `+0x384` bit `0x800000`, an extra's
   target / action, the assist gauge one frame apart. Next for (a): make the GE never run list bytes that no pass of the current timeline wrote (track the
   undone, not rewritten GE-list lines until the game thread writes them; end a list whose pc enters one), or find which list chunks the game keeps across
   frames and why the replay does not rebuild them. Next for (b): a per-pass word trace of the BREAK bit's writer (TRACEW on slot fighter 0 +0x384).
2. **A copy freezes; the other gives up after 10 s** (17 of 61 runs `battle ends ... nothing from the other player for 10 s`, fps samples of 0.7; `det_force7_30_r0` in `runs/t2`, `net_100_r*`). Together with
   `[GE] Hit command limit (4194304) without END` (32 of 61 runs, up to 708 lines in `fault_corrupt_pad_lag_r0`) and `DrawSync timeout` in the older runs this is the GE-list problem the 2 Dec notes say is fixed:
   it still happens at HEAD in plain two-copy runs (even `net_0` and FORCE without lag) at the first list after a restore / resync. Suspected: a rollback or resync patch under a display list the GE has not finished (the
   `ge_quiesce` path), or a list in memory that was restored.
3. **Game error loop** (`[GAME] libc:%s: something wrong 0x%08X` printed forever, 13-22 GB of log in 1 min; 5 of 61 runs: `net_100_r4`, `net_50_r3`, `det_force_30v60_r1`, `det_force_30v240_r1`, `fault_corrupt_20_load_r1`).
   In three of them it starts in the lobby right after `[ADHOC] adhocctl event 2` and before the fight (a peer-lost event while the menu walk runs?), in `net_jit_r3` / `fault_corrupt_20_load_r1` after a divergence at frame 1600. The logs of the three
   largest were cut to 30 MB. Suspected: a guest assertion in the memory allocator hit with state a rollback / resync wrote (or a network callback arriving in a menu state); needs a backtrace of the first occurrence. Medium-high: it hangs the game and fills the disk.
3b. **Call through 0xCDCDCDCD** (the uninitialised-buffer crash the 1 Dec notes say was fixed): `[LOOKUP_MISS] addr=0xCDCDCDCD` in `runs/base_net/net_30v60_100_r2/run_*.log` (1 of 61 runs, 30 vs 60 fps, SIMLAG 100,20,2): a rollback / resync across a load put an uninitialised heap line back.
4. **Resync freezes**: median 0.9 s, p90 2.2 s, max 8.1 s (221 resyncs); `net_150` median 7 s. Every divergence costs a stall far above the 1.5 s budget; the by-design noise learning also resyncs in every fight.
5. **Peer leaves**: `fault_peer_leaves`: A, whose peer was killed 25 s into the fight, did not log `battle ends` within 30 s (it neither quits nor reports). Runs where a peer froze ended after exactly 10 s, so this may be a frame-driven timer that does not run when the game is waiting.
6. **Faults not always detected**: `fault_corrupt_pad_300_r1` (B plays another pad than it sent) shows no differing check at all (`fault_detected`), `fault_corrupt_20_load_r0` likewise: a divergence injected during the loads is not noticed in 1 of 2 runs. This is a silent desync.
7. **Rollback depth above the limit**: 30 of 61 runs have rollbacks of 9 or more frames (`PSPRECOMP_ROLLBACK_MAX` = 8; histogram 9+ bucket up to 63 per run). Probably a resync's re-simulation counted as a rollback, otherwise the limit is not enforced.
8. **Scan cost** above 4 ms/frame in 9 runs (3 ms during learning is expected; the doc says ~1 ms); **RSS growth** above 25 MB/min in 5 runs (no growth in the 3-minute `det` runs of the same kind, so related to resyncs / the GE problem); soak slope 0.8 MB/min while the fight lasted.
9. **ROLLBACK=0 on one side only**: both copies now play that fight in lock step (multiplayer.md "Different settings in one fight"). Before, the lock-step copy ended the match at frame 12 with `the battles differ`.
10. Infrastructure: the menu walk fails to link in 13 % of runs (`ERROR`); it is not a rollback finding but halves the throughput.

Fixed 11 Dec (tag 2v2 / FFA rollback QA, `mp_diverge.py` lan + internet runs; details in testing.md "Known issues"):
- **A split of the projectile emitters was never repaired (22 Dec, fault_corrupt_20_load r2 twice).** The check's `emitters` value hashes the ORDER of the emitter pool
  `*(0x089D4918)` (free stack +0x2600, count +0x2680, list head / tail 0x09AFB890), but those words are pointers: the line hash blanked them, so the lines counted as equal
  and were never asked for, and a patch would have left them whole. The projectiles' random seed 0x09AFB898 shares the list head's line, which by-design learning had taken
  out. Seen in the dumps: every slot free on both copies, free order `..2,3,1` against `..1,2,3`, seed 0C880383 against 21307089, "still differs" for the rest of the fight.
  Now both are checked structures: with the same emitters in use on both copies the host's order is taken over, else this copy's order (and its count) stays until a later
  resync; the seed is always the host's. Log `projectile emitters: .. order taken over from the host`. Opt-out `PSPRECOMP_ROLLBACK_RS_EMIT_OLD=1`; suite scenario
  `fault_corrupt_emit` (test aid `PSPRECOMP_ROLLBACK_CORRUPT_EMIT=<frame>`) fails with it. `PSPRECOMP_ROLLBACK_RS_DUMP` now takes `%p` (one folder per copy).
- **A repair mixed the effect objects again (22 Dec; regression of 292a652e, 21 Dec).** That commit gave the effect system heap its own 0x80000 B host block, out of the effect
  pool whose setup blocks a resync keeps per copy (fx_block, 12 Dec). From then on every resync patched 200-3500 words of other effects' objects there, and of the effect handles
  (`*(0x09B4D434)`: 64 x 0x280). An effect mixed that way never ended, and a projectile that lives while its effect plays never did: 7 emitters stayed in use for 600+ frames on
  the repaired copy (fault_corrupt_20_load, `emitters` differs until the end). Both are setup blocks of the rule now (`dissidia_model_fxsys_block`). Opt-out
  `PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD=1`, check `mp_rb_fx_block`; its test aid had found nothing to change since that commit and now serves a changed word of this block.
- **A display list that never ends, or runs into vertex data, some frames after a repair (22 Dec).** The hit sparks (`*(0x089D4D80)` = 0x08BA4FA0: ring of 150 x 0x40, live counts per
  type at +0x2598 + 0x14 * type + 4 * layer) were patched line by line: entries with another settings pointer stayed, the others and the counts became the host's. The draw
  (FUN_0884D9B4) reserves list room by the count and writes what the ring holds. Dump: counts 6 / 10, ring 9 / 7, one sprite written over the commands behind. Only drawn, so
  each copy keeps its pool. After every resync the counts are checked against the ring (`RSINV .. spark pool mixed`, fails `resync_invariants`). Opt-out
  `PSPRECOMP_ROLLBACK_RS_SPARK_OLD=1`, check `mp_rb_fx_block`. `PSPRECOMP_ROLLBACK_GEPROBE_RAM=<prefix>` (with `ROLLBACK_WATCHDOG=1`) writes the guest RAM at the first bad list.
- **A fighter's motion trail count stayed apart after every repair (22 Dec, `fault_corrupt_20_load` r2 of emit13).** From frame 2500 on every resync ended with
  `fighter1.block700` different and nothing else. The logged block hashes, inverted, give one word: fighter +0x780, 1 here and 9 on the host: how many entries of
  the fighter's motion trail ring are in use (header +0x76C, FUN_0884BB48; only drawn, FUN_0884B908). Two causes. (1) The trails are per copy like the hit sparks,
  but their counts were compared and patched: the counts and the entries stay per copy now and are not compared (`trail_word`, netplay.cpp `viewer_mask`;
  `PSPRECOMP_ROLLBACK_RS_TRAIL_OLD=1`). (2) By-design learning recorded any word that differed in its frame, also one the check compares, and no resync patches a
  learned word: such a fighter word is not learned any more (`PSPRECOMP_ROLLBACK_LEARN_CHECKED_OLD=1`). That (2) hid this very word is likely, not proven: the
  log names the line's page, not the word. Check `mp_rb_fx_block` fails with either opt-out.
- **Learning right after a repair (22 Dec, hardening; it does NOT explain the endless splits below).** The second by-design learning waited only until the newest check agreed. In a
  frozen fight (the battle clock stands, the check hash stays the same) the checks agree without testing anything, so a repair's leftovers could be learned and then be skipped by
  later repairs. Learning now waits for 120 frames in which the battle clock moved since the copies were last split (`g_settled`, log `by-design learning at frame N
  postponed: only X of 120 running frames`). `PSPRECOMP_ROLLBACK_LEARN_SETTLE_OLD=1` = old, logged as `RSINV`, which is what makes `fault_corrupt_learn` fail with it: all
  4 opt-out runs did recover. The lines first blamed (09D2C000 / 09D2D000 in `N differing lines hold learned by-design words`) are EX Force sphere lines: that message
  counts them, but a repair does patch them.
- **A split that came back after every repair (22 Dec, `fault_corrupt_pad_lag` 3 of 24 runs, `fault_corrupt_300` r16 of `c300`).** Every repair ended with all compared values equal and the
  copies parted again at once. A dump of both copies after each repair (`PSPRECOMP_ROLLBACK_RS_DUMP`) shows why: the host's move number and motion time were patched, but not the pointers that go
  with them: the state object (+0x3A4, a row of the fixed table 0x09AEECE0: idle, run, attack ..), the move row (+0x17C), the motion track (+0x1C4) and the attack records (+0x101C / +0x1020 /
  +0x1024). `shared_ptr()` took them for private heap pointers (the table and the character files lie in tracked memory), so the hash blanked them and the patch skipped them. +0x3A4 differed after
  each of the three examined repairs that split again and was equal after each of the three that held. Now they are hashed, and taken from the host when the character file is at the same address
  on both copies (`MOVE_PTR`, `MOVE_BASE`). Log `N state / move pointers of the fighters taken over`. Opt-out `PSPRECOMP_ROLLBACK_RS_MOVEPTR_OLD=1` (logs `RSINV`); suite scenario
  `fault_corrupt_move` (test aid `PSPRECOMP_ROLLBACK_CORRUPT_MOVE=<frame>` with `RESYNC_AT`) fails with it.
- **The fighters' flag word was neither compared nor repaired (22 Dec).** Actor +0x5B0 holds 32 flags (locked on, jump, controls locked, EX Mode ..). NETSYNC left the whole word out because of one
  per-viewer bit, so it was learned as a by-design difference and a repair skipped it: in all 18 recorded `fault_corrupt_pad_lag` runs a fighter's flags were still wrong after the first repair (host 10030,
  guest 10674), and most early repeats of the split followed from that. +0x380 / +0x388 could be learned away the same way. Per viewer are only bit 2 (this copy's player) and bit 31 (outside this
  copy's camera view, a frustum test in 0x08B00000's round intro); `viewer_mask` now compares the other 30, and `rs_apply` takes the shared bits of the three words from the host and keeps our own
  (`FLAG_WORD`). Log `N flag words of the fighters taken over`. **The check's hash changed: every device needs the same build.** Opt-out `PSPRECOMP_ROLLBACK_RS_FLAGS_OLD=1` (logs `RSINV`);
  `fault_corrupt_move` flips bit 30 too and fails with it. Two test-only faults were found on the way: the button memory of the two logical pads (0x08C15C50,
  2 x 0x50) was not repaired in 1v1 (`LOGICAL_PADS`, opt-out `PSPRECOMP_ROLLBACK_RS_PAD_OLD=1`), and `CORRUPT_PAD` went on corrupting the replay of a repair. Neither was the cause of the next entry.
- **The rare split after a repair: the fighter's animated model (23 Dec, `fault_corrupt_pad_lag`, seed 7 split again in 3 of 3 runs).** Right after the repair every compared value and all fighter data
  were equal, and in the first replayed frame the fighter moved with a dash the host did not have. The root bone moves a fighter (`FUN_0882F784`), and it comes from the model
  `*(*(*(actor+0x394)+0x84)+8)`: its current motion (+0x2A, s16) and blend time (+0x2C) are set only when a motion starts (`FUN_0886AB1C`). The motion rows were patched, but the header's line is
  also written by draw-only tasks, counts as presentation and was never sent: host motion 5 (idle), guest still 63 (dash). The two words are checked structure now (`fighter_gmo` in `sim_ranges`);
  when the host's model lies at another address, the motion is set from the repaired motion player (actor +0x164, time +0x1A8), without the rest of a blend. Seed 7: 3 of 3 PASS with one repair;
  opt-out `PSPRECOMP_ROLLBACK_RS_MOTION_OLD=1` (logs `RSINV`) 3 of 3 FAIL. Then 24 of 24 other seeds held after one repair
  (before: about 1 in 10 split again). One of them failed `rb_resim_stepped` only: the check judged a held fight by the hash, which holds the flag words now; it goes by the battle clock in 1v1 too.
  Probably also the cause of the older open entry "one value parts some time after a repair that held" (`assist_gauge` or `emitters` first, 22 Dec): not proven. See the next entry.
  Diagnostics: `PSPRECOMP_ROLLBACK_RS_PATH=<first>-<last>` with `RS_DUMP` (both copies' memory in the replayed frames), `PSPRECOMP_ROLLBACK_RS_WATCH=<hex offset>` (who writes that word of the
  second fighter from the repair on).
- **Repairs that never ended: leftover data in the EX Force spheres (23 Dec, `fault_corrupt_300`, 40 runs with `RS_DUMP`: 1 failed, 2 split again for a while).** A new sphere slot holds what the heap had
  there before, on each copy something else. When such a word looked like a pointer, the rule "a pointer on either side stays" kept it: 5 spheres of the guest had a wrong speed and direction
  (+0x34..+0x44, +0x50) at every repair from frame 600 to 1640, were collected at other times, and the copies parted after nearly every repair (`assist_gauge` first, then the fighters). In the sphere
  array the host's word is now taken unless it is a heap pointer that no sphere of this copy holds (`sphere_word`). Log `N words of the EX Force spheres taken over`. The repair hashes of those lines changed:
  same build on every device. Opt-out `PSPRECOMP_ROLLBACK_RS_ORBWORD_OLD=1` (logs `RSINV`); suite scenario `fault_corrupt_orb` (test aid `PSPRECOMP_ROLLBACK_CORRUPT_ORB=<frame>` with `RESYNC_AT`) fails with it
  (3 of 3). With the fix `fault_corrupt_300` passed 40 of 40 and no run split again within 10 frames of a repair.
  In 4 of those 40 runs a fighter's `pos.x` / `pos.z` drifted slightly 60 to 1100 frames after a repair that held and was repaired again (1 to 4 times). Injected fault only (fixed, next entry).
  **Known limit:** when a projectile is in flight on the host at the repaired frame and not on the guest (`projectile emitters: .. order left`), its hit is missing in the replay and the copies part again within
  10 frames. The repair after the projectile's end holds, 2 to 4 s later (r17, r35). A live projectile points to each copy's own effect and collision objects, so it is not copied.
- **Small position and gauge drifts some seconds after a repair (fixed 23 Dec).** Two causes, found with full memory recordings of both copies
  (`RS_DUMP` + `RS_PATH=365-940`, `fault_corrupt_300`):
  1. *The EX Force spheres' random word 0x09B6B824 was never repaired* (pointers in its line; and one random value in ten looks like a pointer). Later spheres flew
     differently and were picked up on another frame. The three random words of the simulation are now checked words, copied as plain numbers.
     Opt-out `PSPRECOMP_ROLLBACK_RS_RNGWORD_OLD=1` (`RSINV`, suite `fault_corrupt_orb`).
  2. *A page only the guest had written was never compared*: the host sends hashes for its own written pages. A wall the guest broke in its wrong timeline stayed broken
     there, and seconds later one fighter hit it on the host and ran through it on the guest. The guest now asks for the hashes of those pages (messages 10 / 11,
     `PSPRECOMP_ROLLBACK_RS_OWNPAGES_OLD=1` = old). With them
     compared, the ordinary line repair makes such an object solid again (checked: collision; not checked: how it is drawn).
     Suite scenario `fault_corrupt_stage` (test aid `PSPRECOMP_ROLLBACK_CORRUPT_STAGE=<frame>`; the opt-out failed 1 of 2: it passes when the host wrote those pages itself). New messages: every player needs the same build.
     Until 27 Dec this worked in 1-on-1 only: the tag provider's receive filter (`rb_receive`, tagteam_net.cpp) dropped message 10 on the host, so in tag, team and FFA battles every repair
     and learning pass waited 3 s, left those pages wrong (`pages only this copy has written: no answer`) and sometimes gave up. `PSPRECOMP_TTRB_OWNPAGES_DROP_OLD=1` = old, check `mp_rb_resync_ffa`.
  3. *The frame after a repair ran with a timer step of 0* (27 Dec, all modes, copies above 30 fps). `rs_apply` read the frame timer's step (`*(0x089D69E0)+0x18`) after the undo and put
     that back: often the 0 of a drawn-only frame. Every timer that reads it stood still for one frame, so the copies parted again two frames later: first a CPU brain's +0x10 and a fighter's
     +0xD00 (only `PSPRECOMP_NETSYNC_WIDE=1` compares those), 10 to 25 s later the CPU's decisions. `PSPRECOMP_ROLLBACK_RS_LIVEDT_OLD=1` = old (`RSINV`), check `mp_rb_resync_ffa`.
  Repairs after frame 440 of `fault_corrupt_300`: 2 of 20 runs before cause 2 was fixed, 0 of 39 after. (Count only `resync from the state`; `by-design differences learned` lines are routine.)
  On 7db59a30 `fault_corrupt_pad_lag` held after its one repair in 24 of 24 runs (desktop; 4 failed `no_memory_growth` only, 31-41 MB/min on one copy): the older "parts long after a repair" item is closed.
- **A mobile match that could not be repaired (23 Dec, Deck + laptop + RP6 on mobile data).** Split: a CPU fighter that tagged in at 487 s drew assist 7 on the Deck and 9 on the others. The assist was
  drawn from the gameplay random word 0x09AF84D0, which had parted (66 draws) between 247 s and 487 s; the Deck's player was out and watching by then. Who drew is not known: a two-copy test
  of 64 s showed the same draws. Every delivered frame of a tag battle now starts the word from the match seed (0x09AFDE48) and the frame number, so a drift lasts one frame at most
  (`PSPRECOMP_TTLOCK_SIMRNG_OLD=1`), and the assist comes from the match seed itself (`PSPRECOMP_TAGTEAM_CPUASSIST_RAND_OLD=1`). Check `mp_rb_cpu_assist`.
  Repair: 14 attempts gave up after 10 s with 14,000 to 23,000 line groups asked for. By-design differences were learned only at the start of the fight; a fighter that tags in loads its model
  later, at an address that may differ per copy. They are learned again 150 frames after each load now, with 30 s for a slow link; a pass is dropped when a check differs, and tried again up to 3
  times. Opt-out `PSPRECOMP_ROLLBACK_RELEARN_OLD=1`. Measured on two copies: 3,700 differing lines before a tag-in,
  46,900 after it in one run of six. Check `mp_rb_relearn`. On the RP6 over mobile data (round trip 115 ms, jitter 77 ms, 23 Dec): a repair
  after the tag-ins took 1.2 s with 54 line groups, and a 10,900 frame free-for-all ended with 0 mismatches. A real split made on the RP6 (`PSPRECOMP_ROLLBACK_CORRUPT=1650`, 40 frames)
  was repaired in 1.8 s with 82 line groups, and the rest of the fault in 1.2 s. The opt-out was not measured on the device (that run stopped in the lobby). `xdev_test.py` with `XDEV_SERVER=<relay host:port>` runs such a test
  with a device outside this network. A phone on another PC's USB: `ssh -N -L 15037:127.0.0.1:5037 PC`, `ANDROID_ADB_SERVER_PORT=15037 XDEV_ANDROID_SERIAL=<serial> XDEV_ANDROID_SSH=PC`,
  and `XDEV_ANDROID_DIR` when its game lies in the older `Android/data/org.psprecomp.game/files/game`.
- A checked structure's first and last line hold other words too (the next heap block's header with its size). They were patched word by word like the structure; now they follow
  the ordinary line rule (kept when a pointer among them differs or the line is not patchable by itself). Found by reading, no failure was traced to it.
  `PSPRECOMP_ROLLBACK_RS_SIDE_OLD=1` = old.
- `[GE] Hit command limit` now logs the last 32 CALLs / JUMPs (`[GE_NAV] command limit`): a list that loops shows the jumps it goes round.
- **2v2 `fighter0.block300` split at frames 751-755** (2 of 5 internet runs, while slot 0 was rebuilt for the next member): the ground step `FUN_0883B470` copies the floor query's attributes into
  actor +0x3C4..+0x3C7, and the query (`FUN_088976E4`) leaves its stack struct untouched on a miss (the rebuilding fighter stands at (0,0,0) with no floor), so every machine stored its own stack
  leftovers. The struct is now cleared first (`framerate.cpp` `floorq_hook`, `PSPRECOMP_FLOORQ_CLEAR_OLD=1` = old). Check: `mp_rb_floorq_miss`. Found with the new `PSPRECOMP_NETSYNC_RING=1`
  (raw-word dump of the first bad frame without WIDE's extra values) and `PSPRECOMP_NETSYNC_ACTWATCH` (lock-step only).
- **FFA decided while a fallen CPU's tag-in was still to come / loading** (`ffa_keep` online, `ffa_pending_actors`). Check: `mp_ffa_pending_tagin`.
- **WIDE `rng` one-frame split during the match-ending finish**: not a bug (per-viewer finish presentation after the outcome is fixed); WIDE now compares rand only while the fight runs.
- **Extras beyond the 4th not compared / resynced** (3v3: up to 8 extras): now all 16.

Not yet run: real devices (Deck / RP6 were claimed by other sessions; `rollback_suite.py device` is ready), `det_force` at 30v1000 and the EX Burst / summon chord runs, `gate_*` repeat counts, tag 2v2 through the suite's own `tag2_*` scenarios.

### 13 Dec: 1v1 working; memory and fps left as issues #225 / #226

- desk1v1_1213b (the 8 scenarios that failed in desk1v1_1213, one pair at a time on the desktop): 6/8 PASS. Every `no_memory_growth` check passes alone (0-18 MB/min), so the earlier memory fails were two pairs sharing the machine. The 2 fails are fps only: the 60 fps copy against a 30 fps peer (det_force_30v60 median 40 fps, net_30v60_100 median 55). `[PERF]` puts the time in rendering (GE list 16.7 ms per frame on the headless EGL-device path; logic 2.8 ms), not the rollback. Issue #226.
- RP6 (Adreno) vs host, plain 1v1, rollback on: 156 checks, 0 differ. dumpsys meminfo every 20 s: menus 306 MB, battle loaded 507 MB, +40 s 518 MB, after the finish 485 MB. Graphics stays at 180 MB; the in-fight growth is in the native heap (183 -> 192 MB, freed at the end), so on Android it is our allocations, not the driver. Issue #225 (with the desktop soak numbers: after-fight low rises ~30 MB per rematch).
- That fight ended at frame ~2265 ('match end', full HP) before the test KO at 14000: not yet explained.
- xdev_test.py plain mode ended a long `--plain-ko` fight 60 s in (and would call a stall at 150 s) because it looked only at the fight count; it now waits while a copy still fights (365e147f).
- ffa17 (ffa_rb_0 x8 forced, lockhold fix): 5/8, no lock-switch split. Fails: r3 battle-clock split at frame 11167 (one copy's clock stopped, 20 fields); r7 a new 1-field 'extras' split at frame 9793; r2/r3 a GE list 'ran into data'.

### 13 Dec: FFA F3 (battle clock behind after a guessed KO) root cause and fix

- ffa17 r3: B guessed a match-ending KO. Its correction came in a mask-2 pass, i.e. a rollback taken in the game's loading loop after a "not delivered" answer.
  The re-simulation of 11166..11170 ran with the loop's pause filter still on. Tag/FFA runs were excluded from `load_resim_fix` (the fix that sets the network object `+5860` and the scene filter `+0x28/+0x2C` to the playing values for the re-sim), so it stepped nothing. B ended 5 battle-clock steps behind A.
- The "finish starts in a pass with guessed words" warning in that run was a false alarm: it fired after the stand-down, when empty words flow. `dissidia_ttrb_pass_confirmed()` now returns true once `g_standdown` is set (c32b8bc2).
- Fix (65266307): `load_resim_fix` and the RESIM STEPPED NOTHING detector cover tag runs too. Opt-out: `PSPRECOMP_ROLLBACK_LOADRESIM_TT_OLD=1`.
- Test aid: `PSPRECOMP_TTRB_TEST_STALL=<frame>:<ms>` stalls a copy once per battle in a root pass, which makes the peer take a mask-2 rollback.
- Test aid: `PSPRECOMP_TTRB_TEST_GUESS=<frame>:<count>` makes the first `<count>` frames guessed from `<frame>` on wrong, so their late words cause rollbacks. `<frame>` may be `summon+<n>` here, in `TEST_STALL` and in `MISPREDICT`: n frames after the game took `PSPRECOMP_NETLINK_TEST_SUMMON`'s request. Use it with a stall and count 2 (the real word of the stall frame itself may still arrive before the stall and use up the first wrong guess): the frame at which the peer enters its loading loop differs from run to run (602 to 614 for a stall at 600), so a fixed `MISPREDICT` frame misses it, and many wrong guesses can keep the loop from delivering a frame.
- Check: `mp_rb_loadresim_tt` (mp_diverge FFA LAN, B stalls 4 s at frame 600). It passes with the fix and fails with the opt-out ("a loading-loop re-simulation ran with the playing filter (none)").
- ffa18 (NETSYNC_WIDE) was invalid: WIDE compares each machine's own `fighter0.lockblk`, so every FFA run reports a split at frame 0. Use `PSPRECOMP_NETSYNC_RING` for FFA.
- deskffa5 failed in the lobby: UDP 48960 was taken on the desktop at the time.
- `PSPRECOMP_NETLINK_TEST_HPFLOOR=1` (c32b8bc2) heals a slot fighter below half HP, so long memory runs are not ended by a real KO. The game has no time limit; RP6 run2 ended on a real KO from the harness's hits.

### 13 Dec: FFA F8 (camera frozen in the sky, dark sky) root cause and fix
RP6 (Kain) vs Pixel (mobile) FFA, tag rollback on. Kain's attack broke the CPU extra Kuja (BRV 3 -> 0 at 49.30 s) and its HP hit KO'd him one tick later.
On both copies the camera manager's on byte `*0x08B3D6B8 +0x8BC` went 1 -> 0 at that kill and stayed 0 for the rest of the battle (RETDUMP at 46.37 / 49.33 / 120.5 s,
memory dump of the broken game in `~/dissidia/rbqa1211/ffacam`). With it at 0, `FUN_08B3CA24` (the manager's per-frame update) returns at once: no camera controller
is stepped, so every camera stays where it was (Kain's in the sky at y 45).

Who writes it: a fighter's damage handler runs a break hit stop (three 24-byte records at handler +680, stepped by `FUN_08ADFD84` from `FUN_08AE09C4`, busy test
`FUN_08ADFDDC`, early end `FUN_08ADFD3C`). Its state 1 (`FUN_08ADF614`) switches the manager off, clears `*(0x089D69F8)+89`, darkens the stage (`FUN_088A28E8(1,1)`)
and sets slow-motion channel 3 to 0; state 3 (`FUN_08ADF81C`) undoes all of it. The runtime steps an extra's handler copy from the extras loop in the
`FUN_08AFD424` hook, behind an `alive()` gate: once the extra was KO'd the handler was no longer stepped and state 3 never ran (the dark sky is the
`FUN_088A28E8(1,1)` part; SLOWWATCH released channel 3 at 54.4 s but not the rest). The Pixel's later report (camera broken on both devices after an extra's
EX Burst) is the same thing: at 120.5 s another extra was broken and KO'd by one attack. The kill camera, cam_snap / cam_restore and the re-aim at the killer
were not involved (an offline repro of those alone never froze).

Fix: a KO'd extra whose break records are busy has its hit stop ended at once through retail's own path (`FUN_08ADFD3C`, then `FUN_08ADFD84` until idle; no BRV
refill). Battle state only. Opt-out `PSPRECOMP_TAGTEAM_BRKSTOP_DEAD_OLD=1`. Check `sp_brkstop_dead` (test aid `PSPRECOMP_TAGTEAM_TEST_BRKKO=1`: from 8 s the extras'
BRV is held at 1, the first extra caught in its hit stop is KO'd there; the check wants `+0x8BC == 1` 2 s later).

Side findings: `exb_busy()` treats the burst-chance bit (`+0x5B2 & 0x10`) on any fighter as a burst about to start, so the log said "KO inside an EX Burst" with no
burst running (harmless here: the kill camera started in the same tick). ffa21 (8 forced FFA runs with an allocation log): 0 NETSYNC mismatches in all 8 and no
F4 address split, so F4 has had no data since the F3 fix.

### 13 Dec: FFA F9 / F10 / F11 (RP6 vs Pixel on mobile data, build ac79032a: heavy lag, desync, Pixel camera detached, RP6 menu text gone)
**F9, heavy lag + desync.** The Pixel (30 Hz logic at 240 fps; the RP6 is not) ran out of guesses at the depth bound (frame 513, floor 505) on the relay and took
its rollback from 505 in a loading (mask-2) pass. The F3 fix ran, but all 8 re-simulated passes stepped nothing ("RESIM STEPPED NOTHING ... battle clock 43427332"):
`g_l30_logic_now` holds for the whole displayed frame, and the scene-list hook in `framerate.cpp` (`task_run_hook`) turned the playing filter (1, 1) set by
`scene_filter_play` into drawn-only (4, 4), so no fighter and no clock stepped. The global step / slow-motion / UI gates already let a re-simulated pass through
as a gameplay frame; this gate did not. The copy stayed 8 clock steps behind and 40+ resyncs followed (each left ~434 pointer lines whole: F4) = the lag; the
HUD flashing was most likely the held frames. 7 of 9 loading-loop rollbacks on the Pixel stepped fine (taken on a gameplay frame), 505 and 528 did not.
Fix: a re-simulated pass is never drawn-only (both the drawn-only gate and the hold-flow gate). Opt-out `PSPRECOMP_L30_RESIM_DRAWN_OLD=1`. Check
`mp_rb_loadresim_l30` (A stalls at 600; B at 240 fps takes its loading-loop rollbacks only on drawn-only frames, test aid `PSPRECOMP_ROLLBACK_TEST_M2_DRAWN=1`).
`mp_rb_loadresim_tt` could not see it: the copy that waited ran at 30 fps.

**F10, the Pixel's camera detached from its fighter.** Every camera controller (actor +0x5AC, pointers at camera manager +0x6D0[8]) has a per-viewer byte
+0x125 "this is the on-screen camera": 1 only on the copy whose player owns it. The resync at frame 816 patched the Pixel's own controller line with the host's
(+0x124 word 00000100 -> 00010000), so its camera stopped following. Fix: the resync keeps each controller's +0x125 as this copy had it (the shadow too). Opt-out
`PSPRECOMP_ROLLBACK_RS_CAMSHOWN_OLD=1`. Check `mp_rb_resync_camshown` (forced resync `PSPRECOMP_ROLLBACK_RESYNC_AT=700` plus test aid `PSPRECOMP_ROLLBACK_TEST_NOLEARN=1` on B (on the Pixel every by-design learning was postponed while split, so the line was never learned and the resync patched it); `ROLLBACK_CORRUPT` moves
nothing in a tag battle, its fighter pointer `0x089D6A10` is empty there).

Checks on the host (a869b6d9 + the fps fix): `mp_rb_loadresim_l30` PASS, with `PSPRECOMP_L30_RESIM_DRAWN_OLD=1` FAIL ("RESIM STEPPED NOTHING: frames 600..607",
57 mismatched frames, the Pixel's symptom). It needs both copies above 30 fps: in a tag battle one 30 fps player ran everyone at 30 until 23 Dec (the mixed-rate rule was 1-on-1
only), so with A at 30 the first version never had 30 Hz logic on. `mp_rb_resync_camshown` PASS, with `PSPRECOMP_ROLLBACK_RS_CAMSHOWN_OLD=1` FAIL (B's own byte
patched 1 -> 0).

**28 Dec, bad calls and a freeze seconds after a resync (`mp_rb_resync_camshown`, once in the regression).** The effect engine heap (every playing effect's instance and particles)
has had a 1 MB host block of its own since be457167, outside the setup blocks a resync leaves alone, so a resync wrote the host's words into this copy's other effects (64 to 80 % of
all the words it patched). A particle then drew step 49698 of an animation with 16 (`FUN_08958DB4` -> `FUN_089425DC`), the part count read there was garbage, and the draw's list ran
over 474 MB of memory, the program's own constants included. Fix: `rs_apply` leaves that block whole, like the effect system heap's (`dissidia_model_fxengine_block`). Opt-out
`PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD=1`. Check `mp_rb_resync_fxheap`: a resync every 100 frames (test aid `PSPRECOMP_ROLLBACK_TEST_RS_EVERY=<n>`) and `PSPRECOMP_TEST_ANMTRAP=1`, which
stops the game at such a draw with its registers and data in the log. `PSPRECOMP_STRICT=2` stops at any bad call but the harmless one at start-up.
A heap that gets a host block of its own needs a line in `rs_apply`'s list.

**F4 in ffa22 (12 forced runs with the allocation log):** one 'extras' split (r8, frames 13337-13339, repaired by B's resync, 0 mismatched at the end). Not an
address split: the allocation sequences of both copies are identical through the fight. The [KOFIX] safety net booked a KO'd extra (HP 0, still acting) 14 ticks
earlier on B (426.73 s) than on A (426.97 s). Its timer starts when `exb_busy()` turns false; an extra's burst chance (414.80 s) kept `exb_busy()` true until its
660-tick cap, and the copies' cap timers started at 414.73 s (B) and 414.97 s (A). That timer was a function static outside the rollback state; it is now
advanced once per simulated frame and saved with the tag state (opt-out `PSPRECOMP_TAGTEAM_EXBSINCE_OLD=1`). Not proven as the cause: `exb_busy()` runs every
simulated frame, so a forced-rollback run with a fake chance window (EXBFAKE 20:40) gave the same timer on both copies with the old code too; one of the chance
inputs (+0x5B2 bit 0x10, the EX state at +0x784, an extra's started flag, bs+72) most likely differed for a few frames. Diagnostic
`PSPRECOMP_TAGTEAM_EXBB_LOG=1` logs every timer change with each fighter's inputs, for the next forced batch. The other 11 runs: KOFIX at the same tick on both
copies; 4 failed only on the F5 GE-garbage count, 1 on a lobby walk timeout.

**F11, RP6 menu text missing after the Pixel forfeited** (phase 3 -> 8 without a result screen): open. Menu strings are sceFont text objects from
`FUN_0887D868` and the node ring at 0x08BFCC0C; leads: the forfeit teardown leaves battle text objects referenced, or rollbacks leak text-object lines.
Not reproduced: host forfeit runs (rollback on and off, `mp_diverge.py --forfeit B --menu-shot 90`), RP6 vs host (`xdev_test.py --forfeit A`, d7a7e9ed), and RP6
vs host with an F9-style desync first (`PSPRECOMP_L30_RESIM_DRAWN_OLD=1`, `--forfeit-after 60`): every menu drew all its text, the text-object ring was back to
its boot state, the teardown's model pool header ok. What only the user's match had: a split that 40+ resyncs never repaired (3,000 frames; the RP6 served them)
and "header BAD" at the RP6's teardown (2 of 14 teardowns in the logs). With F9 fixed that split should not come back; a retest on the new APK decides.

**16 Dec lead:** the Opponent Info page's fighter switch (Square) rebuilt the page's texts before the text system's rings got the freed ones back (cache objects /
line nodes / glyph nodes: 94 / 254 / 119 free after page 1, 0 after page 2), so pages 2+ drew no text; fixed in `oppinfo::show` (maintenance FUN_0887E4F4 run after the
release; `PSPRECOMP_OPPINFO_REBUILD_OLD=1`, check `mp_oppinfo_pages`). Pixel's menus without text after an Opponent Info + forfeit match fit that exhaustion; retest on device.

**On the RP6 (d7a7e9ed, xdev vs host, FFA rollback, host 120 / RP6 240 fps):** the host stalls at 600, the RP6 takes its loading-loop rollback on a drawn-only
frame with 30 Hz logic on (F9's case): no re-simulation stepped nothing; a forced resync at 900 with no by-design learning (F10's case) left the RP6's
on-screen byte as it was ("patched [1 1 0] final [0 1 0]"); NETSYNC 2855 frames, 0 mismatched.

### 13 Dec: FFA F12, lag once the RP6 went on mobile data (desktop vs RP6, build 989bed23)

**Symptom.** The desktop (FFA, rollback on, 30 Hz logic) dropped to 22-24 fps once the RP6 went from Wi-Fi to mobile data. Its CPU and GPU were mostly idle; the HITCH frames took 50-94 ms with ~4 ms of game-thread CPU. The game thread slept in the lock-step's short-wait loop for the RP6's words.

**Measured on the host** (two copies, `mp_diverge.py --mode ffa --net lan`, `PSPRECOMP_NET_SIMLAG=100,80,1`): about 14 fps in long stretches of the battle, with frames held 200-300 ms. The new `[TTWAIT]` line (every 5 s: held/short/ms per reason, `tagteam_net.cpp` `tt_wait_report`) showed what held them. Almost all of it was **tag-event** frames (`rb_unsettled_impl`: call-in loads, entrance I/O, xas-due, late-q, pre-plan, KO swap), 7.6-8.5 s of 60 s. The depth bound (8 frames) added the rest, a few 270 ms waits on the bigger jitter peaks. Tag-event frames are never guessed, because re-simulating across that host-side work split the copies before; that stays. At input delay 0 the word for such a frame is sent in the same frame, so each of these frames cost one one-way trip.

**Fix** (`rbt_event_delay_step`). While a tag-event window is open (unsettled, HP-0 finish near, intro line window), the input delay rises at once to exactly how late this copy's words arrive at the latest player (its own lateness report; nothing when the words are not late). Only the window's first frame waits. After the window the delay falls by one every 2 frames, with no stall either way. Outside the windows the delay stays as `rbt_delay_step` sets it (0 unless the words arrive more than `g_rb_max - 2` frames late). Results at SIMLAG 100,80,1:
- Tag-event wait: 7.6/8.5 s down to 1.5/1.6 s.
- All held time: 10.0/11.2 s down to 4.5/4.3 s.
- Battle fps: about 27-28 (was 14 in the long stretches).
- NETSYNC: 0 mismatches.

Opt-out: `PSPRECOMP_TTRB_EVDELAY_OLD=1`. Check: `tagteam_test.py` `mp_rb_event_delay` (fix PASS; opt-out FAIL with 12.4 s held for tag events).

**A stop every 2 s in 2v2 (30 Dec).** With rollback on at 120 ms ping the picture stopped for 100-130 ms every 2 s, all match long, on every copy (`[HITCH]` at lock-step frames 458, 518, 578 ...; `[TTWAIT]` all xas-due). Two causes:
- With Assist Off an extra gets the assist file of his own character. One without such a file (char 32) was asked for again every 2 s, each time with 8 frames nobody predicts. The answer is kept now, as the other case is since 22 Dec (`xas_no_file`; `PSPRECOMP_TAGTEAM_XASNONE_FORCED_OLD=1`: old).
- The input delay rose only when the window was open, so its first frame waited a one-way trip. An assist change is known beforehand: the delay now rises one frame every 2 frames before it (`dissidia_tagteam_rb_xas_soon`, `PSPRECOMP_TTRB_EVDELAY_AHEAD=0`: old).

The frame replay shows its pictures as late as the slowest game frame of the last 2 s, so a stop every 2 s also kept them up to 80 ms behind.
Check: `tagteam_test.py --only mp_rb_xas_ahead`. Still there: one wait of about 50 ms at a KO, an assist's release and its free (the barrier of `dissidia_tagteam_rb_sig`).

**A slow link and this copy's own words** (28 Dec, a phone and the RP6 on one mobile connection, ping 400-800 ms in bursts: "the game freezes every few seconds and the HUD disappears"). A copy samples no new
word once its words run `WINDOW_MAX` (16) ahead of what a member has. `dispatch_hook` answered 'wait' at once for such a frame, 18-60 times per 5 s in the bursts. That answer drops the game into its loading loop:
the picture stands still, the HUD is not drawn, and the next frames are delivered one by one outside a root pass. It now waits in the pass until the member catches up, up to 2 s, as for a late word. The wait covers every word
the frame needs, not only the next one. The hold itself stays: it is the link's. Opt-out `PSPRECOMP_TTLOCK_OWNWAIT_OLD=1`. Check `mp_rb_slow_link` (`PSPRECOMP_NET_SIMLAG=250,150,5`): 0 frames held and 0 delivered in the
loading loop; the opt-out holds 271 and delivers 20 there.

**The window itself was the speed limit at a high ping (28 Dec, Pixel: "slow" almost all the time).** 16 unconfirmed frames in flight = 16 frames per ping: 21 a second at 700 ms, on both players' machines and with a phone that had time to spare (`[TTWAIT]` own-input over 1 s of every 5). `WINDOW_MAX` is 32 now (a second); the receive buffer grew with it, so builds from before cannot read the longer packets. Opt-out `PSPRECOMP_TTLOCK_WINDOW16_OLD=1`, check `mp_net_farping`.
The wider window alone was slower (17 a second), because two more limits showed. (1) At the guess limit a copy waited for the word of the frame it was *at*, a whole trip away, while the other copy waited for
ours just as long; it now goes on as soon as one more frame may be guessed (`PSPRECOMP_TTRB_DEPTHWAIT_OLD=1` = as before, 19 a second). (2) The input delay follows how late the other player says our words come,
but a copy that stops at the guess limit never sees them later than that limit, so the delay stayed at 0 to 2 where 5 or 6 were needed; it now counts at least the one-way trip by the ping, half the ping in
frames (`PSPRECOMP_TTRB_DELAY_PING_OLD=1` = the reports only, 20 a second). Under a ping of about 400 ms the delay stays 0. On the Pixel at 700 ms: 26-28 a second, the SLOW icon up for 853 of 2963 frames (2489 of 2678 before).

**The texture overflow heap wiped by an undo** (28 Dec, `mp_rb_gewalk`: "a list ran into data" on some runs only). The tag team texture overflow heap (0x20800000) was made with the first request that did not fit in
VRAM. In an online battle that request can come in a guessed frame. The undo then took the heap's header back while the host's "heap exists" word stayed set. All later requests failed (36-45 per copy) for the rest of the
session: missing textures and drawing lists into empty memory. The header is now written with the game's first request for the texture heap, while the battle loads. Opt-out `PSPRECOMP_TEXHEAP_LAZY_OLD=1`; check
`mp_rb_gewalk` (heap made before the battle, no failed request).

**A waiting drawing list ran into data after a rollback, at 30 fps** (28 Dec, `mp_soak_ffa3` and `mp_soak_teams10`: one garbage picture right after a tag-in). The game builds a frame's list and sends it at the start of
its next frame. A rollback between the two that rebuilt a body also rebuilt its model block, and the waiting list then called into the new model's vertex data. Above 30 fps the waiting list is known by its number and runs for
its state only; with the frame replay it is already sent at the frame end. At 30 fps the number is always 0, so neither applied. Now a fight with rollback at 30 fps also sends the list at the frame end
(`hand_over_list`), so it is drawn before the rollback and no picture is lost; only the last re-simulated frame's own list, sent after it, runs for its state. Opt-out `PSPRECOMP_ROLLBACK_LISTLATE_OLD=1` (2 bad lists on two of
three copies, 0 with the fix). Check: every soak (`no drawn list ran into data`). This is the "stale CALL" of 12 Dec.

**Every rollback at 30 fps waited for a whole drawing list** (28 Dec, Pixel 10 Pro Fold: 6.5 ms of an 8-10 ms restore). Since the fix above the list went out at the frame end, but after the game's wait for the vblank,
right before the check for late pads. `ge_quiesce` then waited for all of it. Now the frame end's wait ends early (`psp_display_lead`) by what the page flip and the list took lately, the list goes out, and the rest of
the wait follows (`psp_display_deferred_wait`). The order (flip, list, late pads) and the time pads are read stay the same; pictures come a constant bit earlier. The lead follows slowly, at most 14 ms, and never
into the time the frame's own work takes. `ge_quiesce` still waits when the list is not done: mostly a rollback right after a frame that was itself late, which has no wait to use. That wait now
ends when the GE does, not at the next look a millisecond later. The `[ROLLBACK] GE waits` line says how many restores found the GE still drawing. Opt-out `PSPRECOMP_ROLLBACK_LISTLEAD_OLD=1`; check
`mp_rb_list_lead`.

**The last hit could split the copies** (28 Dec, `mp_rb_finish_ph4`; seen on 15 Dec too and put down to a busy host). The match-ending finish ends the rollback engine, so nothing before it can be corrected afterwards.
The guard (`dissidia_tagteam_rb_finish_near`) waits for real words from the frame after a slot fighter's HP reached 0. But a KO by a fighter whose turn comes before the game's battle-over test (FUN_0888696C) started
the finish in the KO's own frame: 86 of 165 real last hits in one regression. If that frame was guessed, a wrong guess stayed, and the last hit itself could differ. Now that test answers "not over" in the KO's frame, on
every copy and when re-simulated (`dissidia_ttrb_ko_this_frame`), so the finish starts one frame later, with real words. Opt-out `PSPRECOMP_TTRB_KOFRAME_OLD=1`; check `mp_rb_finish_frame`.
"The KO's frame" means "no slot fighter was at HP 0 when this frame was delivered". The stood-down lock-step of a decided match delivers frames too and has to refresh that value: when the match was decided in the
KO's own tick, it stayed at the KO frame's and the finish never started (`mp_rotate_teams`, `mp_rotate_humans`). Opt-out `PSPRECOMP_TAGTEAM_DECIDEDHP0_OLD=1`; check `mp_decided_finish`.

**64 effect handles are not enough for six fighters** (28 Dec, `mp_soak_teams10`: NETSYNC `emitters`, at another frame in each run). Retail has 64 effect handles (0x280 bytes, FUN_088A7DBC) and 64 play records (0x50 bytes,
FUN_088A4F48). An effect that gets none is dropped without a word. A crowded fight used all of them (three ten-player fights: 1 free, 15 free, empty 20+ times on every copy), and how many are in use depends on the viewer. A
projectile that lost its effect on one copy only lived on there. Team battles now make both pools with room for 256 in one host block (netplay.cpp `fxpool`). It is reserved at start-up, so it has the same address on
every copy. Opt-out `PSPRECOMP_FXPOOL_64_OLD=1`; `PSPRECOMP_FXPOOL_LOG=1` logs the fewest free; test aid `PSPRECOMP_FXPOOL_TEST_TAKE=<n>`; check `mp_fxpool_room`.

**Worst case** (the user's bar: 600 ms ping spikes and 50 % loss). The new test aid `PSPRECOMP_NET_SIMSPIKE=<extra one-way ms>,<length ms>,<every ms>` holds every received game packet that much longer, in order, during each spike; on both copies, 300 ms each gives a 600 ms ping. The lag is applied from the battle start through `PSPRECOMP_NET_SIMLAG_FILE`, written by `~/dissidia/rbqa1211/scripts/lag_at_battle.sh`. Results:

| run | profile | NETSYNC | battle fps |
|---|---|---|---|
| worst3 | SIMLAG 40,20,50 + SIMSPIKE 300,1500,8000 | 0 mismatches | 25-30 |
| lossonly | 50 % loss only | 0 mismatches | 30 |
| spikeonly | spikes only | 0 mismatches | 24-28 |

A first combined run (worst2) sat at 14 fps with 54 ms of game CPU per frame while another pair ran. Run alone (worst3), it did not repeat, so that was host load.

Still open:
- With 50 % loss from the start (worst1), the **lobby walk** did not reach Party Select in time. The menus and lobby still need a loss test of their own.
- A 600 ms spike is longer than the 8-frame window (267 ms at 30 Hz), so each spike still costs one stall of the difference. Raising `PSPRECOMP_ROLLBACK_MAX` would trade that for longer re-simulations, which is worse on the phones.

### 13 Dec: FFA F13, the second battle of a session runs in lock step for ~40 s (desktop vs RP6, build 661791cd)

**Symptom.** Still under 30 fps on both devices after the F12 fix. It got better about 40 s into the battle. The desktop's `[TTWAIT]` lines blamed "barrier" for 3.6-4.3 s of every 5 s, from frame 441 to about 1240. Over the same stretch the predicted-frame count stood still and NETSYNC had 0 mismatches.

**Cause.** `rollback.cpp` `barrier` (nothing is predicted until the confirmed frames reach it) was never reset between battles; `stop()` reset `load_barrier` only. Each battle numbers its frames from 0 again, so in the session's second battle `dissidia_rb_predict_ok` was false until its frames passed the last barrier of battle 1 (frame ~1213 there). Until then, every frame whose word was late waited a full one-way trip. This hits every rematch, 1v1 included. The host tests ran one battle per process, so they never saw it.

**Fix.** Both barriers are reset when tracking starts. If one was left over, a line logs "barrier N / loading barrier M left from the battle before: reset". Opt-out: `PSPRECOMP_ROLLBACK_BARRIER_KEEP_OLD=1`. Test aid: `PSPRECOMP_ROLLBACK_TEST_STALE_BARRIER=<frame>` plants the barrier that a battle before would leave.

**Check.** `tagteam_test.py` `mp_rb_stale_barrier` (FFA, SIMLAG 60,20,1, stale barrier 1500):

| | barrier waits per 5 s | NETSYNC | result |
|---|---|---|---|
| fix | 30-130 ms | 0 mismatches | PASS |
| opt-out | 1.8-4.1 s, the desktop's pattern | | FAIL |

### 13 Dec: FFA F14, level-100 fighters shown as Lv 1 in the FFA lobby, CPUs at level 1 (desktop vs RP6, build 95bffd7e)

**Symptom.** The FFA menu showed the user's Kain (24) and Terra (11) as Lv 1, and every CPU was built from base level 1. The fight itself used level 100: `[JOBPROBE] lv 100`, 6999 max HP on both copies.

**Cause.** `adj_local()` (tagteam.cpp) also read a byte table at `0x08BCE343 + id` as Customization > Adjust Level whenever the character record's own byte (+0xD5, the real Adjust Level since 7 Dec "Update 5") was 0. The live RAM of the user's desktop save shows the table is not Adjust Level:
- the table holds `8:1 11:1 24:1`;
- the records say Kain level 100 (+1 = 0x64) and Terra level 100, both with +0xD5 0.

So the desktop sent "levels 1" for both rows. `adj_level_of` took that as the adjusted level for the line-up, and `ffa_min_player_level` used it as the CPU base.

**Fix.** Only the record byte counts. The test aid `PSPRECOMP_TAGTEAM_TEST_ADJLV` now also writes +0xD5; `PSPRECOMP_TAGTEAM_TEST_ADJTBL=<n>` plants only the old table. Opt-out: `PSPRECOMP_TAGTEAM_ADJTBL_OLD=1`.

**Check.** `tagteam_test.py` `mp_adjtbl_ignored` (FFA, same save on both copies, table planted at 1):
- with the fix: PASS (no level sent, no adjusted-level line);
- with the opt-out: FAIL (copy A sends level 1);
- `mp_adjlv_owner` (real Adjust Level 10 through +0xD5) still passes.

**Same match: "Firion one-shot at full HP".** Not a bug. Kain went 228 -> 2428 -> 7337 BRV in half a second, right after slot 1's tag-in; the opponent's BRV had refilled to its base 667 by the next 1 s sample, which fits a break plus stage BRV. Kain then hit the full-HP (6999) fighter with 7621 BRV. Both copies logged identical numbers.

### 13 Dec: FFA F15 (fixed), the HP bar stays up at a KO while the number shows 0, and target switches show a red bar (desktop vs RP6, build 95bffd7e)

**Symptom.** At each slot KO in the match, the victim's HP number showed 0 at once, but the HP bar did not go all the way down. The killer's BRV panel also kept his old BRV for 2.5 s. Display only: both copies had identical HP and BRV. Also (user, same day): switching targets showed a red part on the bar the size of the HP difference to the new target.

**How the HP bar works** (FUN_089E6450, bar object = native panel + 0x10):
- Status +0xC is the max HP and +0x8 the damage taken; neither drains. The HP shown is +0xC - +0x8 (FUN_089E96DC).
- The bar keeps the HP it showed last (panel +0x20). When the HP it reads is lower, it starts a red "damage ghost": +0x1C = 1, +0x24 = the old HP (float), +0x28 a timer.
- Each frame the timer and the ghost move by the frame step times the slow-motion factor. After the timer's delay the ghost drains by step x max HP / const, and stops at the real HP.

**Cause 1, the red bar at a KO.** A lethal hit starts the kill camera's slow motion (channel 0 at 0.02, factor 0.01). The ghost then moves 100x slower and stood at the old HP for the whole kill camera (~5 s), while the number already read 0.

**Cause 2, the killer's BRV.** Retail never reports a lethal HP hit's BRV spend to the panel (in 1v1 the round ends there). Only the `[PANELFIX]` settle reconcile put it right, 150 age units later.

**Cause 3, target switches.** The big panel changes fighter (lock target, spectating) but keeps the last HP of the old one. A new fighter with less HP reads as damage, so the ghost plays for the difference.

**Fix (tagteam.cpp).**
- `root_hook`, after the HUD update: within 20 s of a lethal hit, while channel 0 is slowed, whatever retail moved the ghost by this frame (timer up, HP down) is scaled by 2 / slow. The ghost HP never goes below the panel's HP. `[KOHUD]` logs it.
- Settle reconcile in `hudref_hook`: within 2 s of a lethal hit, the killer's panel is set to his real BRV once the error has held for 6 age units, once per hit (`[KOPANEL]`).
- `root_hook`, before the HUD update: when a big panel's fighter changes, the bar's last HP is set to the new fighter's and a running ghost is stopped (`[PANELGHOST]`).
- All three are HUD memory only (view only), the fight itself is untouched.
- Opt-outs: `PSPRECOMP_TAGTEAM_KOHUD_OLD=1` (KO ghost + KO panel), `PSPRECOMP_TAGTEAM_PANELSWITCH_GHOST_OLD=1` (switches).

**Test aid change.** `TEST_KILLHUMAN` now leaves 50 HP through the damage word +0x8 and keeps the max HP. Writing 50 into +0xC made the bar's max 50, so its ghost drained 100x slower than in a real battle. `PSPRECOMP_TAGTEAM_TEST_KILLHUMAN_MAX=1` restores the old write. `sp_ffa_ko` still passes.

**Check.** `sp_ffa_ko_hud` (baseline single-player list) reads the `PSPRECOMP_TAGTEAM_KOHUDDBG=1` trace (`[KOHUDBAR]` / `[KOHUDDBG]`) and `[GHOSTSTART]`:
- the victim's ghost is gone within 90 age units of the lethal hit (fix: +20; opt-out: +380);
- no `[PANELFIX]` for the killer within 4 s;
- no ghost starts right after a panel switch unless an `[HPDMG]` matches it.
- It passes with the fix. It fails with each opt-out: KOHUD_OLD at "first off at +380"; PANELSWITCH_GHOST_OLD at "side 1 from HP 9972 to 9316 after a switch".

### 13 Dec: F16 (fixed), the opponent's HP bar stays full on an ultrawide screen with Spread HUD (desktop, offline FFA, build 02563146)

**Symptom.** User: "I did an offline match on desktop and hit terra 2 times with an hp move but her hp bar still shows full. strangely when I pause the game I can see the hp bar correctly missing hp". The HP number went down; the bar stayed full. Also seen at 8252 / 10263.

**Not rollback, not tag team.** The desktop runs `widescreen=1` (650 px wide picture) with Spread HUD on (`PSPRECOMP_WIDE_HUD`, default 1). Repro in 2v2 and FFA, slot fighter or extra alike: the right panel's bar stayed full at any HP. With the same picture, Spread HUD off (0) or "HP Bars Centred" (2) drew it right, and so did 480 px.

**Cause.** The slanted HP bar is drawn full length (1 px lines of the HUD atlas). Its lost part is then cut off by huge solid quads of the atlas (uv 110-111 / 32-33, rotated squares reaching far past the screen, e.g. x -240..468 y 49..756), drawn right after the bar's own pieces. They are not inside the HUD strips, so Spread HUD left them centred while it moved the bar to the screen edge: the cut landed off the bar and the bar showed full. The pause menu puts the HUD sides back in the middle (`dissidia_hud_pause_opened`), so there it was right.

**Fix (runtime/src/psp_ge_vertex.cpp, Spread HUD shift).**
- A solid quad of the same texture as the HUD-strip draw just before it, larger than the screen and reaching into the bottom strip, takes that draw's shift (log: `-> right cover`).
- The same for a solid quad 200+ px wide across the middle that starts from the previous piece's edge (the gauge row under the HP bar: x 121..377 after 377..413).
- Opt-out: `PSPRECOMP_WIDE_HUD_COVER_OLD=1`.

**Test aids (tagteam.cpp).** `PSPRECOMP_TAGTEAM_TEST_DMGLOCK=<s>`: from that second, every 4 s the fighter on the human's opposing big panel loses 1500 HP through +0x8 (not below 1000). `PSPRECOMP_TAGTEAM_TEST_DMGLOCK_EXTRA=1`: the human's lock is first put on a living extra. `PSPRECOMP_TAGTEAM_BARDBG=1`: a `[BARDBG]` line per 0.5 s with each big panel's fighter, HP and the bar's last HP.

**Check.** `sp_wide_hp_bar` (baseline single-player list): 2v2 at 650x272 (`BT_WIDESCREEN=1`), DMGLOCK from 14 s, a screenshot at 31 s (about 20 % HP). It counts the bright bar pixels on the right HP bar's rows (a full bar has about 530). Fix: 174 (GL), 168 (renderer=vulkan); `PSPRECOMP_WIDE_HUD_COVER_OLD=1`: 560, fails.

**Assist gauge, same match (not a bug).** The human's assist gauge went 5326 -> 0 at 143.07 s right after the partner Vaan's script; the user confirmed: an EX Burst by them takes the assist gauge.

### 13 Dec: F17 (fixed), a fighter KO'd earlier comes back and falls again when the match ends (desktop, offline FFA)

**Symptom.** User: "when I killed the last enemy, cloud spawnin in doing his death animation".

**Log (desktop, `f16b_end.log`).** Cloud (slot 1, 09D26850) was out for good at 261.5 s and parked at (5000, 5000). Terra KO'd Vaan (an extra, the last foe) at 389.92 s. The FFA end code then handed the match-ending KO to retail on Cloud: `[SPECTATE] ... comes back next to` the winner, `[EVT] slotC ... parked 1->0`, then `[KOFINFALL]` started his fall script 1210 with the KO line.

**Cause.** Retail can only finish a match on a slot fighter's KO, so the FFA code picks the fallen slot fighter as the loser. `ffa_out_unpark` brought its parked body back beside the winner so the finish camera would not frame empty space. `ko_finish_fall` then saw a slot fighter at 0 HP outside a fall script and played the fall.

**Fix (tagteam.cpp).**
- `ffa_out_unpark`: a fighter already parked stays parked (log `[FINPARK]`). The finish camera frames the last KO'd fighter, so nothing is missing from the shot.
- `ko_finish_fall` skips that fighter, so no second fall and no KO line.
- Opt-out: `PSPRECOMP_TAGTEAM_FINPARK_OLD=1`.

**Test aid.** `PSPRECOMP_TAGTEAM_TEST_FINQUIT=<s>`: exit that many wall seconds after the match-ending finish starts. The test script's clock stops with the battle, so a run that ends the match needs it to stop.

**Check.** `sp_ffa_finpark` (baseline single-player list): ffa4, no tag-ins (`TEST_FFANOTAG`), `KOLIST=cpu:5,extra0:11,extra1:15`. The slot CPU that fell at 5 s must have no "comes back" line, no `[KOFINFALL]`, no `parked 1->0`, and x ~5000 in the finish. It passes with the fix; with the opt-out all three fail (x 4.0 in the finish). Screenshots 15-22 s: the old build shows the fallen CPU standing next to the winner, the fixed build only the winner.

### 13 Dec: F19 (fixed), "Chase slow: Chasers only" slowed everyone (since 4 Dec)

**Symptom.** User: "the "Chase slow": Chasers only option does not work. everyone is still slowed. this used to work awhile ago".

**Cause.** spectate.cpp (4 Dec, f7513b01) registered its own wrapper of the chase start FUN_08AB6348 from `dissidia_spectate_install`, which runs after `dissidia_tagteam_install`. It replaced tagteam.cpp's `chase_hook`, so tag team never saw a real chase start: `g_chase_ctl_now` stayed 0 and no step compensation, chase camera fix or chase state cleanup ran. The desktop log had 20 chases and 0 `[CHASE] start` lines. The forced-chase check `sp_chase_noslow` did not see it: FORCECHASE sets the controller itself.

**Fix.** spectate.cpp does not register when tag team's wrapper is in place (`dissidia_tagteam_chase_hooked()`); that wrapper already passes every start on (`dissidia_spectate_chase_note`). Opt-out: `PSPRECOMP_SPECTATE_CHASEHOOK_OLD=1`.

**Check.** `sp_chase_real` (baseline single-player list): ffa4 at 120 fps, the CPUs' own chases (since 28 Dec: three chases at 8, 18 and 28 s, started through whichever hook is registered, `PSPRECOMP_TAGTEAM_FORCECHASE_HOOKED=1`, because the CPUs sometimes never chase). Fix: 4 chases, 8 `[CHASE] start` lines, 178 of 7444 out-of-chase rows slowed (all at the chase's hit states 4/5/7, where another slow channel, the blow's hit stop, is down). Opt-out: 0 `[CHASE] start` lines for 3 chases, no compensation. The check allows up to 5 % slowed rows.

### 13 Dec: FFA menu requests (user)

- "remove cpu fill option from FFA in both online and offline": the single player Free-for-all lobby no longer has CPU FILL / CPU STRENGTH, and a saved "on" counts as off there (`sp_fill_strength`). Online the rows were already hidden; the "CPU fill on" texts are now also hidden in a Free-for-all (online, CPU teams added on the players screen set the lobby's fill byte). Opt-out `PSPRECOMP_TAGTEAM_FFAFILL_OLD=1`. Check: `sp_group_regress` (tt_sp_regress.py) checks the Free-for-all lobby rows; fails with the opt-out.
- "in offline FFA menu, the cursor starts at P2": the players screen opens on P1 (`ffa_first_slot`, log `[FFACUR]`). Opt-out `PSPRECOMP_TAGTEAM_FFACUR_OLD=1`. Seen with menu_shots.py (title, Battle Mode, Tag Team Battle, Free-for-all): cursor on P1 MAIN. No automated check (the regression rigs skip the players screen).
- "a lot of features from online FFA menu that isnt in the offline one": compared (read-only survey). Offline already has jobs, per-slot strength, teams, Random and Off. Added: P1's level after the main / tag-in names like the online screen (opt-out `PSPRECOMP_TAGTEAM_FFASPLV_OLD=1`). Online-only by nature: READY / host, player names, loading screens.
- "why do the enemies have so many tag-ins? FFA should only have 2 fighters total per player": the desktop logs (two matches) show each CPU player with its main and one tag-in (P2 Laguna, P3 Tidus, P4 Garland; earlier Cloud, Vaan, Tidus), 2 fighters per player. Not reproduced; asked the user which fighters they saw.

### 13 Dec: F20 (open, detector in), a team mate moves in fast forward after a chain of chases (desktop, offline 2v2)

**Symptom.** User: "look at battle state right now, for some reason cloud of darkness on my team is going insane. teleporting and moving in fast forward". Live read over the
debug socket: the partner extra's actor clock (+0x3C8) at 16.67, everyone else 1.0, no chase running. Before it: six chases slotC <-> extraP at 339-348 s, several started while
one was running (reversals), the last one ended from state 4.

**Clock model (traced 13 Dec).** Actor step = actor clock x global step (0x089D5EAC). The clock is the product of 6 channels at +0x1250 + 4 * ch; FUN_08B34CB0(actor, ch, value)
sets one and recomputes the clock (through FUN_08B34D24, which also sets the actor's parts at +0xD64). FUN_08AB677C, FUN_089F3FF8 and FUN_089F40F4 also write +0x3C8. All of
them are reached only through dispatch (function pointers), so a `psp_dispatch_register` wrapper sees every write. Channels seen in CPU battles:

| channel | caller (ra) | value | when |
|---|---|---|---|
| ch0 chase | 08AB5CF0 | 40 | chase state 2 (start) |
| ch0 | 08AB5F08 / 08AB5F50 | 1, then 15 | state 4 (slow motion) |
| ch0 | 08AB604C / 08AB61FC | 1 | end from state 5 / 7 |
| ch0 | 08AB5868 | 1 | the chase ends from state 4 |
| ch1 slows | 08A3FEEC / 08A3FF08 | 0..0.6, then 1 | hit stops, slows |
| ch3 | 08B042C8, 08B03104/14 / 08B023F8, 08B024C4/D4 | 5, then 1 | ~1.1 s in some moves (fighter and assist) |

**What was ruled out.** `tools/clock_trace.py 2v2 --runs 3 --seconds 600 --fps 120` (the same pair as the desktop: slotC c31 vs extraP c15): 37 chases, 13 reversals (a start
while one runs, also slotC <-> extraP), 3 ends from state 4: every chaser's ch0 went back to 1.0. Our chase start wrapper (`chase_hook`) does not touch the controller (+28 / +32
are retail's). 16.67 is no value the chase writes (40 / 15), so the writer of the desktop case is not the chase controller's normal path. Still unknown.

**First patch withdrawn.** A reset of any clock above 1.5 with no chase running (`chase_clock_fix`, uncommitted) was a symptom patch (user: "that feels like a symptom patch.
maybe our implementation is the problem") and also wrong: it cut retail's own ch3 5.0 short. Removed.

**In now: CLKWATCH (always on, log only).** The 4 clock writers and the channel setter are wrapped (`clkw_hook`, `clkch_hook`) and remember the last caller / time / value of each
channel per actor. A clock above 1.5 for 3 s with no chase running logs once per actor and battle: `[CLKWATCH] t=... actor clock X for N s with no chase running, channels [...];
last writers: chN=V by RA at T`. The next time it happens on a device, its log names the caller. Opt-out `PSPRECOMP_TAGTEAM_CLKWATCH_OFF=1` (no hooks, no detector).
`PSPRECOMP_TAGTEAM_CLKLOG=1` also prints every change (`[CLKCH]`, `[CLKSET]`); `clock_trace.py --report LOG` summarises a log. Test aid `PSPRECOMP_TAGTEAM_TEST_CLKSTICK=<s>`:
retail's setter (through dispatch) leaves slot 1's ch5 at 16.67. Check `sp_clkwatch` (baseline).

**Harness gotcha.** A `fast_start.py` rerun into an out dir that a killed run left behind can fail with "Connection refused" (the game never comes up and the old log stays);
use a fresh out dir (`clock_trace.py` always does).

### 13 Dec: F21 (fixed), offline FFA then 2v2: the CPU team setup screen was skipped (desktop)

**Symptom.** User: "offline: I did a FFA then went to 2v2 but it skipped the screenshotted screen where I can set cpu team mates. I had to forefit then go back to it" (the Quick
Battle Party setup screen with the CPU STR rows and Enter Battle).

**Cause.** Not the FFA. The single player Battle Lobby is drawn over retail's setup screen, whose cursor opens on Enter Battle (row 5). After any of our dialogs closes, the pad
filter hid the pad for 12 polls only (~0.2 s). A Cross held longer than that reached the screen as a new press: in the desktop log the lobby closed ("lobby closed by a press 4000")
and the setup screen went straight from state 2 to 5 (Enter Battle) with the cursor on row 5. On the second try (a quick tap) the screen stayed in state 2. The online lobby already
had a release-based swallow (`g_swallow_close`, 7 Dec), single player did not.

**Fix.** The buttons (Cross / Circle) down at the poll a dialog closes stay hidden from retail until released (3 s cap), after the 12-poll hold; log `[DLGSWALLOW]`. Opt-out
`PSPRECOMP_TAGTEAM_DLGSWALLOW_OLD=1`. Check `sp_dlg_swallow` (baseline): runtime self-test `PSPRECOMP_TAGTEAM_TEST_DLGSWALLOW=1` through the real filter. Fix: the held
Cross reaches the screen on 0 of 20 polls, a new press passes; old: 8 of 20.

### 14 Dec: F22 (fixed), a chase is cut off when two other fighters start one (desktop, offline 2v2)

**Symptom.** User: "look at the game state / looks like chases are broken". Desktop log: at 160.57 s the human (slotH) started a chase on slotC; at 160.88 s extraE started one
on extraP. Retail has ONE chase controller (09AEEFB0: states, the pair at +28 / +32, the slow motion, the chase camera), and a second `FUN_08AB6348` re-points it at the new
pair. Our 19 Nov recovery (`chase_interrupt_step`, tag-team.md "Cecil and Terra stopped moving") then pulled the human and slotC out of their chase so they would not freeze:
the human's chase ended after 0.3 s. Not new: the same in the CPU traces (clkrev3, 155.68 s). It shows in normal play since 758b9dc6 (F19), because before that tag team never
saw a real chase start (spectate.cpp's hook had replaced ours).

**Fix.** While a chase runs, a chase start by a different pair is refused in `chase_hook` (`chase_steal_refused`): the running chase keeps the controller and ends as retail
ends it. A reversal (the same two fighters) still goes through. The refused attacker's follow-up in `FUN_08B3526C` (`FUN_08B35018` / `FUN_08B333F0`) still runs: its hit plays out
without a chase. Log `[CHASESTEAL] ... refused`. Battle state only. Opt-out `PSPRECOMP_TAGTEAM_CHASESTEAL_OLD=1`. Since issue #227 every pair gets its own controller instead (tag-team.md "Several chases at once"); this refusal is what `PSPRECOMP_TAGTEAM_CHASE2_OLD=1` brings back.

**Check.** `sp_chase_steal` (baseline): 2v2, CPUs fighting, `FORCECHASE=slot1 FORCECHASE_FOE=slot0 FORCECHASE_AT=10` + `FORCECHAIN=10.4` (FORCECHAIN now goes through the same
refusal). Fix: the start is refused, no recovery, the first chase ends on its own, both extras keep starting moves (3 and 4 in the next 19 s); old: the extras' chase takes
over and the first pair is recovered out of theirs. `sp_chase_real`, `sp_chase_noslow`, `sp_clkwatch` still pass.

### 14 Dec: F23 (open, cause found), online FFA: the host froze on a white screen, the two others fought without it (desktop host, RP6, Pixel)

**Symptom.** User: "I started FFA a game between desktop, rp6 and pixel and it just froze on a white screen on desktop and the other 2 left the game". The RP6 and the Pixel
reached the battle and waited at the start barrier (`[TTLOCK] frame 0: waiting for Ender to enter the battle`). After 30 s they started without the desktop, fought, and left.
The desktop (the host) stopped after the Opponent Info page: no `[SNDPOOL] banter start`, no `[TTLOCK] battle`. It faded to white, then its GE frame counter stopped. One host
thread ran at 100 % CPU.

**Cause (from a gdb dump of the frozen game and its memory over the debug socket).** The game thread spun in `FUN_0887DBD4` (frame pump `FUN_088EC010`, loading screen
`FUN_0888C4C8`). That function frees the text system's items (`[0x089D6998]` = 0x08BEE94C) into a ring of 470 slots (head word text+0x10000-7496 = 0x08BFCC04, cursor -7492).
A free walks the ring to the first empty slot and has no exit when none is empty. The ring was full: 469 distinct items and the junk word `003FE000` in slot 208. So the last
real free found no room. It is the same kind of fault as the 11 Dec Group Battle freeze (multiplayer.md "Sound windows: lines, not pages", rings A / B of the same text
system), but a different ring, outside a fight and without rollback. That session's desktop had played an offline tag battle (5 v 5 against CPUs, 2 extras) before the online
match; the RP6 and the Pixel were on their first match. Who wrote `003FE000` into the ring is not found yet. The value looks like a heap size (retail's 4 MB volatile heap at
0x08400000, which the runtime moves to a 6 MB host block).

**Not the cause: the host as a spectator.** The Pixel (in the host's party) picked first, so its fighter took party A's first row, and the host was the party's second human:
a spectator at the start. A local 3-copy FFA with the same layout (`mp_menus.py --pick-order 2,0,1`: C picks first) reaches the battle on every copy.

**Diagnostic.** `[POOLGEN] match N setup / teardown: text item ring 08BFCC04: E of 470 slots empty, J junk (first V at slot i)` at every battle setup and teardown (off with
`PSPRECOMP_TAGTEAM_NOPOOLGEN=1`). It shows from which match on the ring holds junk.

### 14 Dec: F24 (fixed), online FFA: party mates with the same characters swapped owners (found while working on F23)

**Plan step 1 (user: drivers from our roster).** The lock-step took the slot fighters' first drivers from retail's session (the first human of each retail party). Now
`reset()` in `tagteam_net.cpp` takes them from the host's roster: the owner of each side's stage row (`dissidia_tagteam_slot_driver_mac`). `[TTDRV] battle N: roster's
stage-row owners ...`, `[TTDRV] battle N: slot drivers ...`, and `[TTDRV] ... slot k is driven by X (the owner of its stage row in the roster), not Y (retail's session order)`
when the two differ. Opt-out `PSPRECOMP_TTLOCK_ROSTERDRV_OLD=1`. Test aid `PSPRECOMP_TTLOCK_TEST_SWAPDRV=1` (the session's drivers swapped on every copy). Steps 2 and 3 of
the plan are issues #231 (own players screen, no retail parties) and #232 (no Group Battle session).

**The bug it showed.** The 3-copy FFA where C picks first, with A and C on the same two characters (column 30 31 31 30 of C, A, C, A), logged a disagreement: the roster named A
the owner of slot 0, retail's session named C, and C was right (its row 1 is on the stage). `stage_index` took the first row with the stage character. `party_order` sorts the
rows by owner (seat order, host first), so that was A's row 4. The same lookup also put C's slot fighter on A's FFA seat (`[TEAMS] fighter ... char 30 sits on seat 0`)
and chose whose rows the slot's tag-ins come from (`slot_owner_filter`). Older than step 1: only the driver change made it visible.

**Fix.** Every row keeps its record row (`TagEntry::row`). With several rows of the stage character, `stage_index` takes the one already fielded (the order marks), else
the lowest record row (retail fields the column's first row at the start). Opt-out `PSPRECOMP_TAGTEAM_STAGEROW_OLD=1`.

**Checks.** `mp_ttdrv_roster` (2 copies, team2, SWAPDRV: both copies' slot drivers are the roster's owners; fails with ROSTERDRV_OLD). `mp_ffa_stage_row` (3 copies, FFA,
C picks first, the same characters: no disagreement, slot 0 is driven by C on every copy; fails with STAGEROW_OLD). Tools: `mp_menus.py --pick-order` /
`MP_FFA_PICK_ORDER` (the order the copies pick in).

### 14 Dec: F25 (fixed), online FFA: one player could pick the same fighter as main and tag-in

User (desktop, RP6, Pixel): "FFA let me pick 4 of the same fighters". Each player had taken Lightning as both main and tag-in. The 9 Dec group-picks change (`[FFAGRP]`,
`tagteam_menu.cpp`) cleared all five words of `0x09B6F2B4` when the Player Select was created, so nothing was greyed out, and the host's slot handler had no uniqueness
test. That was meant for group mates, who share one retail party column.

**Fix.** The picker now keeps the player's OWN other rows greyed out (the local lobby row's `own_mask`, without the row being picked). The group mates' rows stay free, so
group mates can still share a fighter. The host also refuses a slot when the same member already holds that character on another row of the side (`[FFADUP] host: ...
refused`). `[FFADUP] Player Select on row N: the player's own rows (mask M) stay greyed out`. Opt-out `PSPRECOMP_TAGTEAM_FFADUP_OLD=1`.

**Check.** `mp_ffa_dup_pick` (3 copies, mp_menus ffa --tag, A's tag-in cursor on its own main; passes when A's two own rows hold different characters; fails with
FFADUP_OLD: `{1: 31, 3: 31}`).

### 14 Dec: F26 (fixed), online FFA / 2v2: the human who drives an extra could not lock on

User (desktop as the third human of an FFA, and the same in 2v2): "desktop cannot lock on"; "I was being treated as a spectator". The third human sits on a retail
spectator seat and drives an extra (stream 2+). The extra's lock block kept the override look target of its CPU set-up (+252). Retail's character handler
(FUN_08ADAD54 at 08ADB070) calls the L toggle FUN_08B3AFD4 only while +252 is 0, and the toggle returns at once while it is set. A seat fighter has it cleared at the
pad handover; the extra never had. LOCKTRACE showed no L-handler call at all for the extra's block (`[LOCKTRACE] ... extra N's L handler` now logs every call).

**Fix.** On the press of the extra's L (its controller word, the synced stream: the same step on every copy) lockhold.cpp clears +252
(`dissidia_tagteam_extra_lpress`, `[EXTRAL] ... override target X cleared`). Retail's release handling and lock_mode_hook's cycle then run as for a seat fighter.
A second bug showed up after that: the cycle's wrap wrote every slot fighter that is not the owner into the foe word, so for an extra the last one won and the
cycle stuck on one opponent. An extra now gets `slot_enemy` (the first slot foe). Opt-out for both `PSPRECOMP_TAGTEAM_EXTRAL_OLD=1`.

**Checks.** `mp_extra_lock_ffa` (mp_menus ffa n3, C picks first so the host drives an extra) and `mp_extra_lock_2v2` (mp_fast team2 n3). L is pressed 5 times on the
copy that drives the extra. They pass when every copy sees that extra's lock change on at least 4 presses and no copy logs a mismatch. Only the FFA check fails
with EXTRAL_OLD (copy A: 0 changes). The 2v2 one passes with it too: in that run the 2v2 partner's override was cleared by other code before the presses
(`[LOCKCHG] ... override X->00000000` at 19.5 s), so it is a guard only. The user's 2v2 report is not reproduced by it.

Still open (documented limit): the HUD and the local-player marks (bs+84, +0x5B0 bit 4) follow the retail seat, not the extra (fix with #231/#232).

### 14 Dec: F27 (fixed), online FFA / 2v2: fighters other than the two slot fighters wore the default outfit

User (desktop = Kain, online): "kain's skin is not the one I picked". Retail syncs the outfit of its two seat fighters only. Every other fighter (an extra,
a tag-in) spawned with `dissidia_tagteam_ffa_char_look` = 0 online, because a copy has no other player's save.

**Fix (ONLOOK).** Each player sends the outfits of their own rows: beacon byte 39 (`look2`: the first two own rows, one nibble each; not when the
host has 5 CPU-party rows, which use that byte) and roster record byte 54. The outfit is read from the save: base [0x089D712C] + 0xF58 + 0x778*i + 0x774,
where i is the char's index in the 0x089CBC98 table. An extra wears its driver's outfit (`g_look_driver` = Late::driver around the spawn). Any other
fighter wears the outfit of the char's one owner (`[ONLOOK] char C: outfit L (its owner's pick)`). Opt-out `PSPRECOMP_TAGTEAM_ONLOOK_OLD=1`.

**Check.** `mp_ffa_onlook` (mp_menus ffa n3 --tag, test aid `PSPRECOMP_TAGTEAM_TEST_SAVELOOK=3`): every `[LOOKPLAN]` says "asked 3" on every copy and no copy
logs a mismatch. It fails with ONLOOK_OLD.

### 14 Dec: F28 (fixed), vibration late or missing, online and offline (desktop)

User: "controller vibration seems to be like 7 secs late"; "its NOT online only"; "I didnt call any asisst"; "my assist gauge draining should not cause a
vibration"; "im not sure if brv attacks are making vibration but I cant feel anything"; "add sliders in settings for vibration str of each event in a submenu".

**Cause 1, the assist gauge.** rumble.cpp read any fall of 5+ in the assist bar (status +0x1C) as an assist call. The bar also drains by itself (5-7 a frame), so the
"assist call" double tap restarted every frame (313 of 327 events in the desktop log). At priority 0.30 it blocked the hit feedback (0.15-0.25), which played
late or not at all. A real call spends 300+ in one frame ([AGAUGE]: -500 at once), so only that counts now. Opt-out `PSPRECOMP_RUMBLE_ASSIST_OLD=1`.

**Cause 2, Bravery hits too weak.** They did fire (42 "Bravery hit landed" events in the desktop log). They played only the high motor, at 0.12-0.32 for
40-70 ms (×0.75 at Medium), too weak and too short for a pad motor to spin up. Both Bravery patterns (landed and taken) now use both motors at 0.3-0.75 for
75-150 ms. Opt-out `PSPRECOMP_RUMBLE_BRV_OLD=1`.

**Sliders.** Settings > Controls > Vibration Strength has one slider per event (0-200 % in 10 % steps, saved as `vibration.<key>` in settings.ini; 0 % = that event
never vibrates). It comes on top of the Vibration level. The runtime core stays generic (`psp_rumble_event` / `psp_rumble_event_pattern`): the game module
registers its 11 events (ko, hp_taken, broken, brv_taken, hp_landed, brv_landed, break_bonus, ex_mode, burst_own, burst_other, assist) with labels and help.
Test aids: `PSPRECOMP_RUMBLE_EVENTS=key=pct,...` and `PSPRECOMP_TEST_OPEN_PAGE=vib`.

**Check.** `sp_rumble`: a 1v1 where the player taps Circle next to the CPU. It passes when every landed Bravery hit plays 0.3+ on a motor, no "assist call" fires,
and a second run with brv_landed=0 logs strength 0 % and plays nothing. It fails with BRV_OLD (12 of 12 weak, 0.16) and with ASSIST_OLD (62 assist calls).

### 28 Dec: vibration going off when it should not (desktop)

**Causes, from [RTRACE] logs of 1v1, 3v3 and four-way FFA fights and from the code.** The Bravery refill after an HP attack or break read as "hit landed" (or
"break bonus"); the game empties several assist gauges at once, read as "assist call"; a fighter rebuilt into the same actor read as a gain; every EX Burst
vibrated ("own" while in EX Mode); replays, CPU fights and watchers felt the camera's fighter; rollback played unconfirmed frames; pause, settings and lost
focus did not stop a pattern; the pad vibrated while the keyboard was used. **Fix and switches:** [vibration.md](vibration.md).

## 19 Dec: rollback-solid (HANDOFF: read this first)

Branch `rollback-solid` from main d0d57bd9, worktree `~/code/dissidia-rbsolid/psprecomp`, plan `docs/superpowers/plans/2026-12-19-rollback-solid.md`.
Host dev build: `cd ~/dissidia/work_rbdev/build && nice cmake --build . --target psprecomp_runtime -j8`. Desktop: `JOBS=10 bash ~/dissidia/build_rbsolid.sh`,
runs on the real display through `~/dissidia/rbsolid/dpar.sh NAME CMD...` (the host's offscreen path is ~40 fps alone, 3 fps with 12 pairs).

Root cause of the "replay with unchanged pads is not exact" family (#224, #228, #233): host-side C++ state the hooks keep is restored only through hand-kept
lists (ttser::all, tt_ffa_tag_io, pause / lockhold records, the schedule journal), and they grew one variable at a time. 19 Dec audit of every global and
function static (`~/dissidia/rbsolid/audit/*.tsv`, classes SIM / VIEW / SESSION / DIAG / CONST / TRANSIENT) and the fixes:
- 980663e0: stream pad slot journalled with the driver schedule (defence: the tag signature barrier keeps rollbacks off spawn frames, 0 "taken back" lines in
  forced FFA runs); the 1v1 battle age is rollback state (`mp_rb_age_resim`, `PSPRECOMP_ROLLBACK_AGE_OLD=1` fails it) and, since 28 Dec, goes on through a cut-in (it restarted at 0 there, on another frame on each copy; `PSPRECOMP_ROLLBACK_AGEHOLD_OLD=1` fails it); the first AUDIT19 block.
- 639f8b97: the saves c531d38d commented out by mistake; the remaining SIM globals and 12 function statics (`PSPRECOMP_TTRB_AUDIT19_OLD=1`); brk_poll after
  every re-simulated pass (`_RESIM_BRKPOLL_OLD`); the tag age in the record; pause table in key order; HUD-only state (g_word_sub, g_sidebrk_by,
  g_brkshow_x) not restored. STARTDIFF names the field (`[STARTDIFF]   field: tagteam.cpp:L call N on the line`).
- Result (forced rollbacks, unchanged pads): Teams 2v2 0 of ~550 rollbacks with a host difference (was 40+ capped); FFA 3 copies 0-1 of ~2200.

- 782c5fbb: audit pass 3 (finish / KO / NaN statics), the break end only on logic frames, `tools/rb_hoststate_check.py` (full_regression step
  `rb_hoststate`: every g_* global and function static has a class in `docs/rb_hoststate.tsv`; a new one fails it). mp_rb_tt_hostexact: team2 430 and FFA
  rollbacks all host-exact; with AUDIT19_OLD it fails (host diffs + a check split).
- fd87a9d9: the first pass after tracking (re)started (the end of a mid-battle KO finish) waited for a late word and delivered nothing; with no record yet it
  became the record of that frame with the state from before it ran, and the check sent it as confirmed: xdev team2 host + Deck + RP6 "DESYNC at frame 2497,
  battle_clock 2 ticks apart" (the fight itself the same on all three). Such a pass makes no record now (`PSPRECOMP_ROLLBACK_FIRSTWAIT_OLD=1` = old). Test aid
  `PSPRECOMP_ROLLBACK_TEST_RESTART=<frame>`, check `mp_rb_firstwait` (fails with the opt-out: DESYNC at frame 601).
  Harness fixes in the same commit: mp_fast waits for a standing entry request (a repeat Cross cancelled B's request: "battle group" timeout);
  the FFA walk takes `mp_menus.parser()` defaults; mp_diverge leaves `[TAGTEAM] group battle: winners` out of the FFA result compare (it books this machine's own
  records: only a seat whose record has 2+ members logs it); xdev `--all` holds the slots its extra copies' debug ports belong to (`claim_slots`: copy C took
  9640, a suite game's port, the adb forward failed and the RP6 got no presses: "the room is listed (C)" timeout).

- 20 Dec: mp_rb_tt_hostexact team2 failed once: `[STARTDIFF] rollback from 864 ... frame 866`, field tagteam.cpp:19183 call 4 (`g_brkdrop_slot`); the new byte dump showed
  the replay starting with slot fighter 09D0E1C0 in the set, the first pass with it empty. The set mirrors the big panel (which slot fighter's BREAK word was kept off it);
  break_word_reconcile, the HUD update, erases from it in live passes only, so restoring it rewound it against the panel. Its siblings g_brkshow_x / g_sidebrk_by were
  already view state; now it is too (`PSPRECOMP_TTRB_BRKDROP_OLD=1` restores it). Check `mp_rb_brkdrop_view` (test aid `PSPRECOMP_TAGTEAM_TEST_BRKDROP=1`): PASS,
  opt-out FAIL (40 frames differ). The FFA failure before it (frame 1361, g_bshot_last then g_xbreak_t0) is not explained yet; the dump will name it next time.
- 20 Dec #225: a 1024-entry texture cache does not change the growth (soak_rematch post-KO lows 469/490/518/555 MB vs 460/489/518/525/567 with 256); reverted.
  The 1024 cache still filled at every battle's loading screen (~2 new entries per frame for ~10 s). Next: `PSPRECOMP_MEMLOG=1` breakdown (uncommitted in main.cpp).

Results so far (19 Dec): forced FFA on the desktop (782c5fbb, FORCE=7 HOSTONLY) 4 of 6 pass, the 2 fails are harness (walk timeout, battle not over in
time; 29330 frames, 0 mismatched); forced 2v2 on the desktop 6 of 6; host gate2 tag2_rb_0 4/4, tag2_rb_100 4/4, ffa_rb_100 2 of 3 so far; xdev FFA
host + Deck + RP6 (60 fps each, rollback on): 0 mismatched, results the same.
Open: ffa_rb_100 r1 (gate2) `fighter0.block300` split from frame 13914 to the end, right at a mid-battle KO of copy A's human (rollback stopped for the
finish, so lock step): same field as the 11 Dec floor-query miss; rerunning with `PSPRECOMP_NETSYNC_RING=1` (`~/dissidia/rbsolid/ring1`) for the words.
Next: that split; xdev team2 / team3 on fd87a9d9 (host work_rbsolid, Deck, APK); 1v1 gate; full regression; close issues.

- xdev on fd87a9d9: team2 host + Deck + RP6 ALL PASS (719 s battle, 0 mismatched, the fix engaged at 7802-7804); team3 with three different saves
  (md5-checked) at 30 / 60 / 60 fps ALL PASS, 0 mismatched; FFA 3 devices 0 mismatched. team3 with one SHARED save at 60 / 30 / 60 (Deck at 30): FAIL,
  DESYNC at frame 3853 (battle_clock; the Deck frozen at 5852.05 while host and RP6 ran on).
- f09da8d6: that team3 split. All three summoned at t=124.1; the host took a rollback in its loading loop during the cut-in and logged "re-simulation from
  frame 3763: the scene's task filter was 2 / 2 (the game's wait state), run with 1 / 1". The loading-loop fix (scene_filter_play) replaced ANY filter other
  than 1 / 1; only the loop's 0x10 / 0x10 is the live network task's. A held fight (summon / EX cut-in) runs the scene with the game's own pause filter 2 / 2,
  which is simulation state: the re-simulated passes stepped the fighters and that copy left the cut-in early. Only 0x10 / 0x10 is replaced now
  (`PSPRECOMP_ROLLBACK_LOADRESIM_HOLD_OLD=1` = old). Check `mp_rb_summon_tt` (ffa lan; side 1 gets stone 18 by TESTSTONE, `PSPRECOMP_NETLINK_TEST_SUMMON=1:560`
  now works in tag battles too, keyed on the lock-step frame; B stalls 4 s 40 frames after the summon was taken): PASS; with the opt-out DESYNC at frame 601, battle_clock, and A logs
  exactly the device line. Rebuilt: host work_rbdev, Deck, APK `~/dissidia/rbsolid/dissidia_rbsolid.apk` (installed on the RP6). xdev team3 shared save
  rerun: `~/dissidia/rbsolid/xdev6`.
- xdev team3 shared save on f09da8d6 (`~/dissidia/rbsolid/xdev6`): FAIL again, DESYNC at frame 3479 (battle_clock one step apart, host behind). The host took a
  loading-loop rollback from 3385 inside a summon cut-in and this time found the loop's wait value 0x10 / 0x10 in the filter ("was 10 / 10 ... run with 1 / 1").
  No fixed replacement is right: the wait value is live (the loading loop's; a frame delivered right after the loop can run the scene with it), so the original
  pass may have run 0x10, 1 / 1 or the hold's 2 / 2. Fix (next commit after f09da8d6): every record keeps the filter its pass ran the battle scene list with
  (framerate.cpp task_run_hook notes it, live passes only), and a re-simulated pass runs the list with that filter whenever the one it gets or the recorded one is
  0x10 / 0x10 and they differ (`[ROLLBACK] re-simulated pass: the scene list's filter A -> B`); the pre-pass 1 / 1 write is gone. `PSPRECOMP_ROLLBACK_SCENEREC_OLD=1`
  = old. Check `mp_rb_scenewait` (test aid `PSPRECOMP_ROLLBACK_TEST_SCENEWAIT=600` on both copies, A `PSPRECOMP_ROLLBACK_FORCE=601`): PASS; opt-out DESYNC at 601.
  mp_rb_summon_tt and mp_rb_loadresim_tt still pass on it; mp_rb_loadresim_l30 needs a rerun (battle too short on the loaded host).
- xdev team3 shared save on 6b69184c (`~/dissidia/rbsolid/xdev7`): FAIL, DESYNC at frame 3889, battle_clock ~2.0 apart, the host AHEAD (Deck and RP6 agree). No
  summon near it; right after the host's own fighter was BREAKed (hit stop) and an extra's KO (a driver change, "1 driver schedule change(s) taken back"); the
  host's log caps were spent, so no rollback lines near it. Same shape as the relay splits (one copy steps 2.0 where the others are in a slow-motion step).
  Host repro attempt: `~/dissidia/rbsolid/t3rep` (mp_diverge team3 60 v 30 fps, SIMLAG 40,20,5, RING + TRACEW of the slow-motion object / step / clock).
- New suite set `worst` (rollback_suite.py; tag 2v2 and FFA at 30 v 60 fps, lag only from the battle start, gate file `PSPRECOMP_NET_SIMLAG_GATE`): tag2_worst
  / ffa_worst (60 ms +-40, 60 % loss, 300 ms one-way spikes = 600 ms ping, every 8 s for 2 s), tag2_relay_bad / ffa_relay_bad (relay only, 150 ms +-80, 20 %
  loss), tag2_relay_worst / ffa_relay_worst (relay + the worst link); Deck save on one copy for some (different saves), shared for the rest. xdev `--saves`
  gives each copy its own ms0. Results on fd87a9d9: tag2_worst 2/2, tag2_relay_worst 2/2, ffa_relay_bad 2/2, ffa_worst 2/2, tag2_relay_bad 1/2,
  ffa_relay_worst 1/2 (worst1 shared-save runs died at once: an orphan relay held the slot; rerun in worst2). On f09da8d6 tag2_relay_bad 12/12 (ring3, ring5).
- Open A (relay, both fails): battle_clock 1.85 apart (= 2.0 - 0.15: one copy took a full step where the other was in a 0.15 hit stop), A ahead. Both right
  after A took a rollback in its loading loop ('frames flow' byte fix) on a late word (1DB6A000 / 1FE08000 guessed 0000), then "frame N delivered in lock
  step outside a root pass". Trace batch `~/dissidia/rbsolid/ring5` (TRACEW of the slow-motion object, the global step, f0 / f1 +0x380 / +0x3CC).
- Open A root cause (19 Dec evening): a rollback taken in the loading loop, then a frame delivered in that loop, leaves the delivered frame without its call of
  the global step / slow-motion task FUN_08864DD8. Without the rollback the loading pass runs that task itself (measured with the new diagnostic
  `PSPRECOMP_STEP_LOG=<from>:<to>`, framerate.cpp global_step_hook: one `[STEP]` line per call, live or re-simulated). So in a hit stop the copy's slow-motion
  time lags one advance and the clock ends 2.0 - 0.15 = 1.85 apart. Check `mp_rb_loadstep` (both copies: slow motion at lock-step frame 590, test aid
  `PSPRECOMP_TTRB_TEST_SLOWMO=<frame>:<time>[:<step>]`; A: `PSPRECOMP_TTRB_MISPREDICT=601` so B's late word makes a loading-loop rollback; B stalls 4 s at
  600). The first try (always run the task after a delivering loading pass) overshot by one step in the runs without the rollback. Fix: the loading pass runs
  the task only when no live call happened in it (framerate.cpp `dissidia_step_live_calls`). `PSPRECOMP_TTRB_LOADSTEP_OLD=1` = old. t3rep (team3 60 v 30 fps,
  6b69184c) 4/4 PASS. ring6 (FFA, traces) 2/2 so far.
- On 8e94e4fc: mp_rb_loadstep 2/2 (opt-out 2/2 DESYNC); regressions summon_tt, scenewait, loadresim_tt, firstwait, loadresim_l30, cutin, hold_guess PASS;
  ring6 FFA 6/6. Deck + RP6 (APK `~/dissidia/rbsolid/dissidia_rbsolid.apk`) on it. Running: xdev8 (3v3 shared save) then xdev9 (each copy its own save:
  work ms0, tt/s2 deck save, saves/ender) via `~/dissidia/rbsolid/xdev8.sh`; desktop worst8e9 (worst + relay set x2) and fpl8e9 (fault_corrupt_pad_lag x3:
  it failed repaired_in_time 15 s > 10 s once in the desktop 1v1 gate, 30 PASS / 4 FAIL, the other 3 are #225 memory growth); host ring7 (FFA x8 with
  `PSPRECOMP_TTRB_SNAP=4`, snapshots to `~/dissidia/rbsolid/snaps7`, for Open B).
- User decision (19 Dec): tag / FFA rollback goes on by default only after everything passes and the user has tested it.
- Open B (FFA, gate2 r1 and ring2 r2): `fighter0.block300` = bit 0x04000000 of +0x388 on copy A only, from the KO of A's own human by its teammate extra.
  FUN_08AFD424 (the combat module's per-frame flags, module +0xC8 = fighter +0x388) sets bit 0x2 for a KO'd entry of kind (+0x542) 0 and 0x04000000 for kind
  != 0; the list is [owner, owner +0x1108]. So on A the owner's +0x1108 actor (kind != 0) had the KO bits. Trace batch `~/dissidia/rbsolid/ring4`
  (TRACEW 0/1: +0x388, +0x1108, +0x1108>+0x380, +0x1108>+0x540).
- 20 Dec (user matches, desktop + Deck + RP6 on mobile data): (1) the group battle stuck at "preparing for online battle": a stale own exchange from the last room
  (own_session.cpp group key, `PSPRECOMP_TAGTEAM_OWNSESSION_GROUP_OLD`, check `mp_newroom_fresh_host`, 69167279). (2) desync on tag-in ("rp6 still thinks kain is in"):
  the tag-in deferred to a strict frame (`PSPRECOMP_TAGTEAM_TAGIN_DEFER_OLD`), the gate without extras (`PSPRECOMP_TTRB_NOEXTRA_GATE_OLD`), the NSW learning sliced
  (`PSPRECOMP_ROLLBACK_NSW_SLICE_OLD`), check `mp_rb_tagin_guessed` (0331a9dc). (3) camera into the floor on a tag-in: held while the fighter loads
  (`PSPRECOMP_TAGTEAM_REBUILD_HOLDPOS_OLD`, check `mp_tagin_camera`, ecf9bdbe; tag-team.md 20 Dec).
- Open C (20 Dec, logs `~/dissidia/rbsolid/t3`, `t5`): loading Onion Knight (char 5) as a tag-in empties the sound heap on EVERY copy (9.39 MB free -> 0 inside
  load_character(5), `[SNDHEAP] alloc(290368) FAILED`); later the fight desyncs (t5 frame 7009, fighter0.block300) and the RP6's graphics break / the game crashed
  (t3: GE RET with an empty stack, jump to 0x1D000000). 20 Dec: the same symptom (sound heap 0 KB after a tag-in load, allocs FAILED) comes from rollback
  keeping the heap header words live (class 2b above, fixed by `hhw`; `mp_heaphdr` fails with `PSPRECOMP_ROLLBACK_HEAPHDR_OLD=1`). t5 ran with rollback on but
  without its log, so that t5 had this cause is likely, not proven: confirm with `PSPRECOMP_HHEAP_LOG=1` in the next device match.
- Deck frame rate (20 Dec): steady 30-45 fps online with or without rollback (logs folder on the Deck, 14 runs). Not GPU / CPU bound: the game thread waits
  ~14 ms a frame for the render thread (drawsync), which is only ~37 % busy itself (perf: GE list work + the in-between-frame interpolation IpFlat / ip_apply
  ~22 %). Logic and rendering run one after the other; the Deck's slower cores make the chain ~30 ms. Overlapping them is renderer work (open).
- 20 Dec (user: "im just playing the game normally and finding all these issues you should be able to automatically find"; "rollback suite should have a 10 player
  custom team test"): the suite was 2-copy only and its humans barely moved. New `tools/mp_soak3.py`: N copies (`--n`, `--mode ffa|teams`), each a seeded random
  script (turning-stick walks: the heading changes every frame as a person's does, attacks, guards, L, a tag-in every 30-50 s), the "phone" copies
  (`--lagged`, default the last) get `PSPRECOMP_NET_SIMLAG` on everything, the rest only on the phones' packets (new generic test aid
  `PSPRECOMP_NET_SIMLAG_FROM=<ports>`, psp_hle_adhoc.cpp). mp_menus `--env-k K:ENV` = env for one copy. Checks `mp_soak_ffa3` and `mp_soak_teams10` (10 copies,
  5 v 5 Custom Teams, E and J lagged) in `--baseline`. First batch (3-copy FFA, 4 seeds + 1 rerun, build with XLOCKSTART): 5 of 5 split.
  - Class 1 (3 of 5: s0, s1, s2): a deferred tag-in came due inside a re-simulated pass that still ran on guesses (a late word re-simulates every recorded frame
    after it), its rebuild ran there, the next late word rolled back across it: memory back to the old fighter, the tag-in refused "busy (his own rebuild)",
    that copy split. The strict delivery (tagin_due) only covered live frames. Fix: a due tag-in runs only in a confirmed pass (dissidia_ttrb_pass_confirmed);
    else `[TAGIN_HOLD]` holds it and that frame is re-simulated once every word up to it is real (tagteam_net.cpp hold_promote, the strict wait covers the
    hold). `PSPRECOMP_TAGTEAM_TAGIN_HOLD_OLD=1` = old. Catch-all: `[ROLLBACK] WARNING: rebuild of X in a pass with guessed words` (the soak checks fail on it).
  - Class 2 (2 of 5: r0 frame 1858 fighter1.block300, s3 frame 2427 fighter1.motion_time): combat state, the host (not the phone) split, while it rolled back
    every 3-4 frames on the phone's words. Open: rerunning with `PSPRECOMP_NETSYNC_RING=1`.
  - Class 2 narrowed (soak6 s9, soak7 s10 / s11 with `PSPRECOMP_TTRB_SNAP=2`, soak8 s14 / s16): the first word to part is fighter0 +0x380 0x1900 (the hit
    registration bits) and +0x308 (the victim): one copy's hit landed, the other's did not, with the final words identical (USEDLOG) and every fighter word equal
    up to it. The RAM snapshots (`ttsnap_diff.py --copies A,C`) show why: the projectile emitters' pool (MAGIC_2, `*(0x089D4918)`: 32 x 0x130, free stack +0x2600,
    count +0x2680; battle:0x08AD0780 alloc) held the same 32 objects in another order (the last 6 frees reversed), so a new projectile took another slot, its hit
    object another place in the hit manager's list (contact list 0x089D2808), and a two-contact frame resolved differently. `PSPRECOMP_TTRB_POOLLOG=<file>` (new,
    per confirmed frame, mp_soak3 writes pool_X.txt) showed the pools part 50-1000 frames before a split, often with no split at all (s14 clean). A write watch
    on the count (`TTRB_WATCH=0:FFFFD540`, s16) named the first difference: a projectile born at frame 1481 on every copy (an on-hit spawn, fighter vtable
    +0x118) died at 1484 by contact on A and B (bullet death FUN_08AD3234 -> free) and lived to 1547 on C, the copy that re-simulated 1481..1484. Next: NETSYNC
    now hashes the pool (`emitters`, netplay.cpp; `PSPRECOMP_NETSYNC_EMIT_OLD=1` = off), so SNAP fires at the bullet's frame (soak8 s17 / s18); diff the
    bullet, its hit object (+16 bit 2) and the hit manager there.
  - **Class 2 root cause (20 Dec, soak8 s18, seed 118, SNAP=1): the effect-handle pool is LIFO and a projectile polls a handle it no longer owns.** Emitters split at
    3684, the host (A) the odd one. Emitter slot 2's stationary bullet 09CDAEF0 (owner slot 0, 09CDD850) holds an effect object (+112, vtable 08AD2988) whose slots
    keep effect handles; its flight (FUN_08AD30CC) keeps it alive while FUN_08AD23E0 says the handle plays (FUN_088A751C: h+204 != 0 and instance +24 bit 0). The
    effect ended at 3681 on every copy (end callback 088A8030: h+204 = 0, h+212 = 2) and the handle went back on the pool's free stack (FUN_088A7E48; pool
    `*(0x09B4D434)`, 64 x 0x280, stack +0xA000, count +0xA100; alloc FUN_088A7DBC pops the top). At 3682 slot 0 was rebuilt by a tag-in; on A it is the local
    human, whose Target Indicator (actor +0x760, FUN_08ACF6B4, played on the local human's copy only) popped that same handle and started its crystal in it. A's
    bullet saw "playing" and lived on; B and C killed it and freed the emitter at 3683, so every later projectile took another emitter slot (hit order, then the
    fighters, split). The same ABA hits any view-only effect (and the re-simulated passes, whose live tasks allocate in another order), which is why the pools
    parted long before a split and often with none. Fix (netplay.cpp `fxpool`, online battles only): a freed handle goes to the BOTTOM of the free stack, so it
    is handed out only after every other free handle, long after its old owner's next poll. `PSPRECOMP_FXPOOL_FIFO_OLD=1`: LIFO (retail);
    `PSPRECOMP_FXPOOL_LOG=1`: `[FXPOOL]` per free. Check `mp_fxpool_fifo` (3-copy FFA soak, seed 118, 90 s).
  - **Class 2b root cause (20 Dec, soak8 seed 117, the emitters still split after the FIFO fix): the heap header words are in a live sound line.** The handle
    heaps' headers (sound heap 0x09B4CF80, effect pool 0x09B4D420: +0 base, +4 size, +8 align, +12 list head, +16 next id; allocator FUN_088A0CF8) lie in sound
    window 1, which rollback keeps live (never undone, put back by LiveKeep after a re-simulation). Copy C ran the tag-in rebuild of char 12 inside the TAGIN_HOLD
    re-simulation: the blocks it allocated were redone, but LiveKeep put the next id back (MEM_WATCH 09B4CF90: 0x17 -> 0x14, written at 08865E98). C's later char 14
    load got effect package id 13 again and overwrote char 12's package (0x0B22229C), so FUN_08AD3690 found no effect for the bullet, no bullet was made, the
    emitter freed itself and the pools split. The same revert empties the sound heap: `[SNDHEAP] DUP id`, `sound heap free 0 KB` after the next load and allocs
    FAILED, which is **Open C** (plan Task 10). The rest of 0x09B4CF80's line is a live sound object (+28 / +36 written by the sound task every frame), so the line
    stays live; the ten header words follow the journal instead (rollback.cpp `hhw`: each record keeps them as its pass began, the undo puts them back, the
    re-simulated values stay after LiveKeep). `PSPRECOMP_ROLLBACK_HEAPHDR_OLD=1`: live, as before. `[FXHEAP] DUP` (hooks_models.cpp) logs a duplicated effect
    pool id. Check `mp_heaphdr` (3-copy FFA soak, seed 117, 75 s): fix CLEAN (seeds 117 and 118, no DUP); opt-out DESYNC on emitters at 1260, 3-5 DUPs a copy,
    the sound heap 0 KB after load_character(14), 6 allocs FAILED.
    Debug aid used to find it: `PSPRECOMP_MAGI_SPAWNLOG=1` (netplay.cpp `magilog`) logs each projectile spawn `[MAGISPAWN]` (FUN_08AD0978 record id, owner,
    emitter), the emitter frees, the bullet allocs, the return values of the bullet's init chain, and the playing-effect list FUN_088AA350 searched (res, id, key).
- **A slow member turned rollback off for everyone (20 Dec, 10-copy Custom Teams soak t202).** `[TTLOCK] host: lock step for this battle (..., a member sent no
  rollback flag in 6 s)`: the host gave its members 6 s of wall time to send their build id with the rollback flag, and one of ten copies loading on one machine
  was later, so all ten ran lock step (a phone on mobile data loads as slowly). The frames wait for the choice anyway, so the host now waits for every member: a
  build id without the flag (an older build) means lock step at once, only nothing for 60 s counts as not able (tagteam_net.cpp `g_peer_old`).
  `PSPRECOMP_TTRB_AGREE_WAIT_OLD=1`: 6 s as before. Test aid `PSPRECOMP_TTNET_TEST_TV_DELAY=<s>`; check `mp_rb_agree_slow` (B 10 s late: both run rollback; the
  opt-out fails it with lock step).
- **1-on-1 with rollback on one copy and off on the other (20 Dec, plan Task 13).** The copies ran two netcodes and only warned. Rollback now runs only when both
  fighters want it: while the link is still being set up (before frame 0), the copy with rollback on reads the other's flag in its PADS and runs lock step with its
  own Network Delay (`[NETLINK] the other copy runs lock step (its rollback is off): this battle runs lock step too`, a toast for the player). The rule is the same
  on both copies, so they cannot disagree; a copy started with rollback off may not have the engine installed, so the rule cannot be "follow player 0".
  `PSPRECOMP_NETLINK_AGREE_OLD=1`: warning only. Suite `fault_rb_off_one` checks it (`mixed_runs_lock_step`; lock step's "N checks agreed" totals now count):
  PASS, FAIL with the opt-out.
- **A sound outlives its undone owner and hangs the game (28 Dec): FIXED.** One copy froze for good in a free-for-all, the others waited for it (about 1 run in 40 of `mp_fxpool_room`, always
  around frame 2144 with seed 118). FUN_08850D30, the destructor of a thrown object, walks the objects' list (world `*(0x089D4958)` +0x24 head, +0x28 tail, link +0x5F0) for ever when the object is
  not on it. The writer was the sound task: a playing sound (list `*(0x09B4CF98)`, link +0x58) points to its owner's volume record (+0x54 -> actor +0x510: volume, target, step, 0x089C8838, the
  actor) and the task steps the volume through it. Sounds are never undone. One started by a frame a rollback undid kept the record of an object that was then made at another address
  (09D62F70, re-simulated at 09D62E90), so the record was the new object's link: the task wrote FFFFFFFF there whenever the word 8 bytes on was a number. Each copy meets such dead owners
  1 to 3 times in a 90 s fight; mostly nothing changes. Now, after a rollback, a sound whose owner is gone (no record there, or no live block of the battle heap) lets go of it, as in the owner's
  destructor (FUN_088A26F8). rollback.cpp `drop_dead_owners`, log `[SNDOWNER]`, opt-out `PSPRECOMP_ROLLBACK_SNDOWNER_OLD=1`, check `mp_rb_sndowner` (test aid
  `PSPRECOMP_ROLLBACK_TEST_SNDOWNER=1`).
- **Not seen again since: a copy's game thread spins after rollbacks in big fights (20 Dec, the same destructor, but the loop was in the model free below; the stray sound writes above can break that list too, not proven; 10-copy Custom Teams soaks t10 seed 202 copy E, t207 host A).** The others run on
  until they need its word and then wait for ever (`[TTWAIT] ... outside 4/0/6001ms`; mp_soak3 now says STUCK). t207 A watchdog: guest stack FUN_088417F8 (a
  task, rb_journal native_runner) -> 08850D30 -> 088310BC -> 0886EB84 -> 0886A8B4 -> 089B09F0 -> 089AC3DC <-> 089AC384 -> 089ABF70 / 089ABEAC (free into the pools
  at 0x089DAEE8). 089AC384(node) walks node+4's child list with 089AC3DC and frees node +8 / +20 / +16; the loop is a child list that has become a cycle (a
  node freed or linked twice). No tag-in or load near it, ordinary 2-9 frame rollbacks just before (frame ~3604). Pool 2's head 0x041A9E70 is in the VRAM
  texture heap range on every copy (normal). Next: hook 089AC3DC with a visited set (log the node, its list and the frame it was linked) and find which
  re-simulated write makes the cycle.
- **Analog stick rollbacks (20 Dec, user: the Deck under 30 fps when players move with the stick, the laptop keyboard's 8 ways did not lag it): FIXED.** The stream
  word's analog heading (tagteam_net.cpp sample_local) moved in ~2 degree steps after the view turn, so a held stick changed the word nearly every frame and each
  change on a remote player was a misprediction: a rollback and re-simulation (6.5 ms per re-simulated frame on the Deck). The sender keeps the heading until the
  stick has turned 8 degrees (`PSPRECOMP_TTLOCK_HEADING_HYST`; on at 20 %, off below 15 %). `PSPRECOMP_TTLOCK_HEADING_HYST_OLD=1`: old. Check `mp_rb_analog_wobble`
  (test aid `PSPRECOMP_TTLOCK_TEST_WOBBLE`, 40 ms lag): 9 % rollbacks per predicted frame, 41 % with the opt-out.
- **Extras walk 8-way (20 Dec, user: the RP6 had no analog movement, the laptop and Deck did): FIXED.** The RP6 drove an extra fighter. The synced heading had
  slots only for raw[0]/raw[1] (PAD_MGR, PAD_MGR+0x60), so walk_eligible rejected an extra's stream pad and its driver walked the 8 ways. input.cpp now maps each
  extra stream pad to its own heading slot (2+, 16 slots, saved/restored with the rest for rollback). `PSPRECOMP_TTLOCK_HEADING_EXTRA_OLD=1`: old. Check
  `mp_extra_analog` (copies A and C hold angled sticks; host A must see two walkers at non-8-way angles, no desync).
- **Link-lost dialog never closes (20 Dec, user: RP6 stuck after a member dropped on the setup screen): FIXED.** The net layer closes cleanly; retail's dialog
  (FUN_08AB3C10, state 0x131) waits for a confirm and draws no button. tagteam_menu.cpp presses OK for the player after 2.5 s of a closed link (+0x2C bit 0x200)
  with the error dialog up (P+0x81B4 bit 0x1000). `PSPRECOMP_TAGTEAM_LINKDLG_OLD=1`: old. Check `mp_link_lost_dialog`.
- **Same fighter, same outfit (20 Dec, user: 3 players on Kain, two in one outfit): FIXED.** The outfit memo was keyed by (side & 1, character): the 3rd copy in an FFA
  shared a key. It is keyed by seat now (`PSPRECOMP_TAGTEAM_LOOKSEAT_OLD`). And in a mirror start retail gives the 2nd fighter the alt model (P_xxx_2P) but keeps the record's
  look byte, so the byte said 4 while it wore outfit 2's model: a fighter's outfit is read from the model its side record names (`PSPRECOMP_TAGTEAM_LOOKMODEL_OLD`); a look
  with no model entry counts as outfit 1 (the 1P model). Check `mp_ffa_mirror` (3 outfits, the same on every copy).
- **Player levels on the players screen (20 Dec, user: the host saw no levels, clients showed Lv1 for all): FIXED.** Another player's row read the party table (only
  there after Enter Battle) lowered to the lowest Adjust Level of ANY player's row of that character. Each player now sends his save level of every own row in the beacon
  (bytes 48..52; the adhoc game data is 64 bytes, an older build keeps 48) and a row shows its owner's level lowered by his own Adjust Level only
  (`PSPRECOMP_TAGTEAM_LVBEACON_OLD`). Check `mp_ffa_mirror`.
- **Short battle intro (20 Dec, the host's save: Movie at Battle Start Short): FIXED.** A short intro is only retail's vs shot (camera 0x7EE from 0.1 s, phase 3 at
- **BANTER INTRO (20 Dec, host lobby row, default On): DONE.** Retail plays every machine's intro from the HOST's Movie at Battle Start (save byte `0x08BCCB46`: 0 Short, 1 Long, 2 Random; found with the user's toggles on the Deck), read before the battle setup (a write at the setup changed nothing). The host holds the byte at its BANTER INTRO from `dissidia_tagteam_frame_end` (menus too; the scene tick runs only in battle) while it is in a session, and puts its own value back out of the session and before any save write (`saveguard.cpp` hook). A short intro also drops the partners' banters (retail's short intro has none). Checks `mp_banter_host`, `mp_short_intro`; opt-outs `PSPRECOMP_TAGTEAM_BANTERHOST_OLD`, `PSPRECOMP_TAGTEAM_SHORTBANTER_OLD`; `PSPRECOMP_INTROOPT_DEBUG=1` logs the hold conditions.
- **Two HOSTs (20 Dec): FIXED.** A room closed after its Mode Select was done kept `g_room_host`, so the machine said "host" in its beacon as a member of the next room (`tagteam_menu.cpp` online_flow_tick). Check `mp_room_host_leave` (`mp_menus.py --leave-room`); opt-out `PSPRECOMP_TAGTEAM_ROOMHOSTLEAVE_OLD`.
- **FFA showed retail's Party Select (21 Dec, user, laptop hosting 3 players): FIXED.** The two-HOSTs fix above dropped `g_room_host` when the room's matching
  stopped, but a room that STARTS stops and deletes its matching too. Until `g_me.host` was set, the host's lobby lookup (`lobby_current`) failed, the online FFA flow
  (`ffao_active`) was off, and retail's Party Select had to be done by hand ([FASTPS] never ran). The flag now goes only when this machine runs a client-mode
  matching (searches for or joins a room) while not hosting. `PSPRECOMP_TAGTEAM_ROOMHOSTSTART_OLD=1`: dropped at the matching stop (13420809). Check `mp_room_host_leave`
  (leave case: closes, then searches; start case: 3 copies, the host keeps the flag and [FASTPS] places the members).
- **Extra built from each machine's own save (20/21 Dec, user: an extra's panel showed HP 1000 at a full bar): FIXED.** The own-records path did send the extra driver's
  block and the host's party table had it, but `orec_begin_battle` (and three level lookups) accepted a block only when byte +0x3FB equalled its character; +0x3FB is
  the character of the first entry of the ability list, so a block whose list starts with another entry was dropped and `record_for_raw` fell back to each
  machine's own save (its level, loadout, items: HP 1000 on a Lv 1 save). The record's id is +0x3DE (also +0xC6, +0x18C, +0x252, +0x318). `PSPRECOMP_TAGTEAM_BLKID_OLD=1`:
  +0x3FB. Check `mp_extra_level` (copy C's extra at Lv 57: max HP and the record hash equal on every copy).
- **getenv in per-frame code (21 Dec, Deck profile for the user's dips to 32 fps): FIXED.** Debug and test flags read with std::getenv on every call made ~100k getenv calls a
  second on the game thread (getenv walks the whole environment; PSPRECOMP_XMOD_INTERP_ALL alone 11.6 M in a 2 minute FFA). Every literal `getenv("PSPRECOMP_...")` in the
  game module and runtime/src (3390 sites) reads once per call site now (`runtime/include/psp_env_hot.h` ENV_HOT); names something sets at runtime keep std::getenv
  (VSYNC, FULLSCREEN, SPECTATE_BG/HTTP, SETTINGS, TAGTEAM_KOHOLD, GPU_DRIVER(_DIR), VK_CACHE_DIR, SHOT_FULL, NET_LINK, SAVEDATA_AUTO, SCALE, WINDOW, ROLLBACK). Android's env.txt
  is loaded by a constructor(101) before any of them is read. `PSPRECOMP_ENVONCE_OLD=1`: every call reads again. Check `getenv_hot` (tools/getenv_count.c preloaded on
  copy A: no site over 20000 calls in 45 s). Desktop forced FFA: logic avg 2.96 -> 2.47 ms, p95 13.6 -> 11.2 ms.
- **BANTER INTRO row missing in the FFA lobby (21 Dec, user): FIXED.** The FFA rule for the tag rows (13-16) hid every row from 13 up, the BANTER INTRO row (18) too.
  `PSPRECOMP_TAGTEAM_BANTERROWFFA_OLD=1`: hidden. Check `mp_ffa_tagmenu` ([TTLOBBYROWS] has BANTER INTRO).
- **Tag-in portrait without extras (20 Dec): FIXED.** A 2-player Free-for-all with tag rebuilds the slot fighter (no extras); the big panel's portrait followed him only in a Tag Duel. Check `mp_ffa_tagmenu`; opt-out `PSPRECOMP_TAGTEAM_PORTRAITALL_OLD`.
- **Deck fps with 3+ players (20 Dec): FIXED (to confirm on the Deck).** The battle HUD (menu layer, `tagteam_hud.cpp`) keys each primitive's GPU sprite by its parameters, so anything that pulsed or moved was a new texture every frame: the netcode badge's halo, the overhead bars over fighters (only with extras: 3+ players), the lock-on eye and chevron. Pulses are now 12 steps, the chevron's bob 0.25-unit steps, and moving parts are drawn relative to `MenuLayer::anchor()` (placed at whole pixels, the shift out of the key). 3-player movement run: 8-10 new sprites a frame -> 1.0. `[MENUSPR]` (every 600 frames per layer, with the boxes made most) and `[TEXCACHE]` (the GE cache's misses) show it on a device. Check `mp_hud_sprites`; opt-outs `PSPRECOMP_MENU_ANCHOR_OLD`, `PSPRECOMP_NETBADGE_PULSE_OLD`, `PSPRECOMP_LOCKIND_STEPS_OLD`.
  2.5 s), on every machine (the host's setting). (1) The banter hold waited for the human's script 1100 -> 1110, which never came: the partners' banters ran after
  "VS <player>". The vs shot holds the flow now (`PSPRECOMP_TAGTEAM_BANTER_VSSHOT_OLD`). (2) The HUD places both panels' widgets at the battle setup, before a member
  has the host's roster, and a short intro places only the own panel's again: the extra driver's other panel kept retail's side. The plan is made at the HUD build
  (the roster pumped, at most 300 ms; `PSPRECOMP_TAGTEAM_HUDPLAN_EARLY_OLD`). Check `mp_short_intro`.
- **Tag-in level and the tag menu's HP bar (20 Dec, user: laptop at Lv 1 with Kain + Terra, everybody else the same two at Lv 100): FIXED.** The tag menu, Tag Duel,
  mate rebuild and KO call-in rebuilt the fighter with no driver named (g_look_driver -1), so owner_record() took the side's last block of that character: another
  player's Lv 100 Terra. `RebuildAs` names the driver on each path (`PSPRECOMP_TAGTEAM_TAGINBLK_OLD`). The bench bar's max HP was read after the rebuild had written the
  incoming fighter's (`PSPRECOMP_TAGTEAM_BENCHMAX_OLD`). Checks `mp_ffa_tagin_level`, `mp_ffa_tagin_level_ko`.
- **Deck online frame rate, render side (20 Dec, user: under 30 fps online and jerky when another player moves, a solid 90 offline): FIXED.** Since #236 part 2
  (14 Dec) the GE walked every CALL / JUMP target of every live list once a battle had rolled back (psp_ge.cpp ge_walk_targets). Host 3-copy rollback FFA with
  --fight: render list 4.2-6.5 ms, 2.6-3.7 ms with the walk off, lock-step 3.2 ms; the Deck online 14 ms against 9.5 ms offline (its 90 Hz frame is 11.1 ms).
  Now only a list enqueued before the newest restore, or a target whose line holds put-back bytes (g_ge_stale_line), is walked: 3909 of 524288 targets in a
  70 s fight. `PSPRECOMP_GE_LIVE_WALK_EVERY_OLD=1`: old. Check `mp_rb_gewalk`; `ge_stale` self-test passes. Left: the game thread (logic 1.8 -> 2.8 ms on the
  host with rollback, 2.5 -> 7 ms on the Deck): the journal, the scan and the state hash.
- **Extra's HUD (20 Dec, Deck, then RP6: the own panel had no portrait star frame, assist gauge or EX gauge frame, "almost like everything is shifted"): FIXED.**
  Only on a machine whose fighter is an extra (the Deck drove one in the first report, the RP6 in the second). The 089F / 08A0-08A2 widgets take their place every
  frame from FUN_08A22CA8(side) = FUN_08A22CF0(side) ? left : right; FUN_08A22CF0 is retail's copy of the panel-layout test (FUN_089E968C, hooked 18 Dec:
  `hudlocal_hook`). Once the extra is the local player (5.5 s) retail answers "not local" for both sides, so both sides' widgets went to the right-hand place.
  `hudwidget_hook` gives the layout test's answer (`PSPRECOMP_TAGTEAM_HUDWIDGET_OLD=1`: retail). Host repro: mp_menus ffa --n 3 --tag, copy C's shot at 22 s
  (`~/dissidia/rbsolid/hudx4/cmp2.png`). Check `mp_extra_hud` ([HUDAGREE] 15 s in); FAIL with the opt-out ("widget test 0/0").
- **Still open after the 20 Dec fixes (build 2e906c40 / c8e47da8):**
  - Forced rollbacks (`ffa_rb_0`, `RBQA_ENV='PSPRECOMP_ROLLBACK_FORCE=7;PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1;PSPRECOMP_NETSYNC_RING=1'`, host,
    `~/dissidia/rbsolid/fffa1`): 4 of 4 fail. r1 emitters split at 1602, r2 emitters at 2923, r3 fighter0.block300 at 5702, r0 a DrawSync timeout. These fights
    have CPU fighters (mp_soak3 FFA has none, and its seeds 117-121 are clean): the emitters class is not closed for CPU projectiles under forced rollbacks.
  - 10-copy Custom Teams seed 208 (desktop `~/dissidia/rbsolid/soak13/t208`): fighter0.block600 split on the lagged copies E (2460) and J (2909).
  - 10-copy seed 207: the game-thread spin above (STUCK).
  - **Tag FFA: the mid-battle KO's finish ended the rollback engine (fixed 20 Dec, `PSPRECOMP_TTRB_MIDFIN_OLD`, check `mp_rb_midfin`).** A mid-battle
    KO runs retail's finish (phase 4) for the camera / slow motion and the tag KO flow puts it back to 3. The finish also clears the net object's running
    bit (FUN_089072AC(net, 0) from ra 08B0A034 -> FUN_0890C7B0, kof3 FNLOG), but the tag lock-step does not look at that bit: the engine ended because
    `dissidia_tagteam_rb_gate()` (and the engine's own `rb_fight_on` / the journal's fight test) wanted phase 3. P_tt() went false, P_frame() fell back to the
    1v1 link's 0xFFFFFFFF: "battle over". A guessed word of the KO frame was then never re-simulated (fffa2 B: `cannot re-simulate from frame 6359: no undo
    record`) and the copies split at 6361 (fffa1 r3 at 5702 the same way). Now one test, rollback.cpp `fight_phase()`: phase 3, or 4 while tagteam.cpp
    `mid_finish()` (a mid-battle KO's finish, not decided). Test aid `PSPRECOMP_TAGTEAM_KOLIST_HP1=2`: KOLIST leaves HP 1 even with a reserve (the next real
    hit is a natural mid-battle KO).
  - **10-copy rebuild timing (fixed 20 Dec, `PSPRECOMP_TTLOCK_REBUILD_HOLD_OLD`, check `mp_rb_rebuild_slow`).** A rebuild (a member called in) finished at
    max(REBUILD_MIN = 8 frames, the frame this copy's files came in). With ten copies loading at once the files took longer than 8 frames on some: w212 copy J
    "ready after 9 frames", A / E 11; every later allocation on J landed 0x76B0 lower (the next rebuilt fighter's lock block 09E16CD0 vs 09E1E380), J's assist
    came up with garbage flags, and the copies split on `extras` at 3770. (t212's fighter1.block600 split at +0x6F0 is not the rebuild: it is still
    there on 7d6e919e, see the next entry.) Now the frame a rebuild is due waits on a copy whose
    fighter's files are not in (`[TTLOCK] frame N: a rebuilt fighter's files are not in on this copy: the frame waits for them`): every copy finishes it in
    that frame. `PSPRECOMP_TAGTEAM_TEST_READY_LAG=N` is wall-clock (N x 33 ms) under the hold.
  - 10-copy seeds 208 / 209 (NETSYNC_RING off then): fighter0/1 block300 / block600 splits on one copy each. Loop seeds 211-216 run with NETSYNC_RING=1.
  - **10-copy block600 (actor+0x6F0): an extra's assist spawned in a guessed pass (fixed 20 Dec, `PSPRECOMP_TAGTEAM_XAS_HOLD_OLD`, check `mp_rb_xas_hold`).**
    Loops on 7d6e919e (desktop `soak13/d221-224`, `v221-224`): 3 of 8 split, a single word each, actor+0x6F0. That word is +16 of the component at actor+0x6E0
    (FUN_08B37604, the fighter step, calls FUN_08ACC874(actor+0x6E0, actor) every frame; +16 = FUN_08A52ED8(actor)). `[AICOMP]` (`PSPRECOMP_TAGTEAM_AICOMPLOG=1`)
    showed the copies taking different paths through it right after a rebuild: the rebuilt fighter's +0x3A8 block (the constructor's per-actor state block) at
    09D70CD0 on two copies, 09D77DC0 on the rest, and the constructor's first block, the lock block, 0x70F0 apart: the heaps differed before the constructor.
    `[HEAPLOG]` (`PSPRECOMP_TAGTEAM_HEAPLOG=1`, the battle heap chain at each rebuild's begin; e223_41): at the 2257 rebuild copies A / D / H had 946 blocks,
    the others 974, the same three that split at 2530. The missing blocks are an extra's assist actor 09DC1060 (0x12E0 actor block, 0x1440 brain): on A it
    read garbage right after the spawn (`+1456 bytes 93 4B 17 FF`, script -21816). A held tag-in re-simulated 2107..2109 with 2108 / 2109 still guessed (the
    xas-due lead only stops new guesses), the assist spawn came due in that pass, and the late word for 2109 rolled back across it ("re-simulating from frame
    2109 across a loading barrier at frame 2110"): the RAM lost the assist's blocks and construction while g_xas kept it. Now xas_frame runs an assist change
    (xas_due: spawn, ready, release, free, unload) only in a pass whose words are all real; else `[XAS_HOLD]` holds that frame and it is re-simulated once
    they are (hold_promote, as TAGIN_HOLD). The spawn line says "(in a pass with guessed words)" when it is not.
  - **A pass counted as confirmed while earlier frames were still held (fixed 20 Dec, `PSPRECOMP_TTRB_CONFIRM_PENDING_OLD`, check `mp_soak_ffa3`).**
    chk23's mp_soak_ffa3 split at 1391 (block600): live frame 1264 ran with all its own words real while 1260..1263 were held for a re-sim, so
    dissidia_ttrb_pass_confirmed() said yes, the assist release ran, and the re-sim from 1260 then crossed it. pass_confirmed() is now false while a held
    frame or a pending rollback lies before the current frame.
  - **An extra's rebuild finished in a guessed pass (fixed 20 Dec, `PSPRECOMP_TTLOCK_REBUILD_CONFIRM_OLD`).** z228_41 split at 1338, copy B one motion step
    ahead: rebuild 09D1B3E0 was "ready after 7 frames" at 1336 in a guessed pass, then a rollback to 1334 crossed it. rebuild_frame now holds a finish due in a
    pass with guessed words (`[TTLOCK] ... held until they are real`) and re-simulates it once they are. A finish that still lands in a guessed pass logs
    `[ROLLBACK] WARNING: rebuild of ... finishes in a pass with guessed words`, which the soak checks fail on.
    Check `mp_rb_rebuild_guessed` (2 copies; `PSPRECOMP_TTRB_MISPREDICT_REBUILD=1` guesses a remote word wrong in the frames the finish is due; a rebuild is a tag
    event, so no new guess is made in it and the wrong word stands for one guessed before the window opened): PASS new, FAIL with the opt-out. The seed-228 opt-out
    soak alone came out clean (the race needs the timing). pass_confirmed() also counts a test-aid guess whose rollback is not due yet (g_mp_pend) as a late word.
  - **The break-screenshot poll's handler states were outside the rollback record (fixed 20 Dec, `PSPRECOMP_TAGTEAM_BSHOT_REC_OLD`, check `mp_rb_bshot_rec`).**
    mp_rb_tt_hostexact ffa: `[STARTDIFF] ... host-side bytes at the start of re-simulated frame 2469 differ` in g_xbreak_show. breakshot_poll (tagteam.cpp) keeps the
    last-seen damage-handler state per fighter to find the break edges, and its slot-flash branch writes g_xbreak_show (recorded). The last-seen map was a static
    outside the record and the poll ran at every frame end, the drawn-only passes too, never in a re-simulated pass: a rollback over a break restored the flash time
    and the re-simulation, seeing the first pass's state already, did not set it again. The map (g_bshot_last) is in ttser::all now, the poll runs after the gameplay
    passes only and after every re-simulated pass (dissidia_tagteam_resim_frame_end, quiet: no logs, no screenshots). Test aid `PSPRECOMP_TAGTEAM_TEST_SLOTFLASH=1`
    sends every slot fighter's handler-state change through that branch; `mp_rb_bshot_rec` (Teams 2v2, forced host rollbacks, STARTDIFF): PASS, FAIL with the opt-out.
  - **Not rollback (checked 20 Dec):** mp_rb_hold_lag / mp_rb_ts_lead `no_memory_growth` (the A/B: ts_lead passed on the VRAM default and failed with
    VRAM_OLD; the second-half slope over 4-5 samples of a flat 440-470 MB plateau, under host load); mp_rb_orb_billboard (passes on both, alone); mp_rb_xas_hold /
    mp_rb_tagin_guessed / mp_rb_loadresim_l30 (their aids need this host's timing, NETSYNC clean when they did not fire); rollback_suite checks do not run on the
    desktop (its menu walk: "no accept on B"). w240_31 STUCK: copy J's log stops at `[TEST] battle started` while the other nine fought 11-14k frames clean with J's
    words arriving (none stalled on it): a log pipe that stopped, not a hang; open as a harness item (mp_soak3 does not keep each copy's exit code).
  - **Team2 forced-rollback emitters split: the effect cull test used the local camera (fixed 20 Dec, `PSPRECOMP_FXCULL_OLD`).** About half
    of the 120 s team2 fights with forced host rollbacks split on `emitters` (emit5/emit6 loops, 4 lanes). Traced with `PSPRECOMP_FXREC_LOG=1` (netplay.cpp
    `fxrec`: every play-record start / stop / end / free, the record's engine instance header at creation, the engine's per-instance time step FUN_0894B48C,
    a stack-scan backtrace) and small scripts over TTRB_SNAP snapshots (bullet -> effect object -> handle -> record -> instance): a projectile's emitter died
    1-30 frames later on one copy because its bullet lives while its effect plays (FUN_08AD23E0 -> FUN_088A751C: h+204 != 0), and that copy's engine
    instance had stopped advancing (time +0x15C frozen at 2.0 for 30+ frames) while the other copy's ran and ended. The cull test FUN_088A6DA0(handle, view)
    tests every playing effect each frame against the LOCAL camera's frustum (FUN_08882CBC). Out of view it clears the visible flag (FUN_088A4894: instance
    +14), and for a kind with "stop when culled" (h+192 -> +232 +16 == 2) it hides the effect (FUN_088A47E4: +10 bit 0, so the per-instance step
    FUN_0894B48C returns early and the "ended" flag +2 |= 0x10 waits) and pauses it (FUN_088A483C -> FUN_0894DA50: +12, the engine walk FUN_08949C94 steps
    it with dt 0); resumed when seen (~29 000 culls per copy per fight). The cameras differ per copy, so effect lifetimes did too. Not rollback state at all
    (the instance lines are undone normally); the forced rollbacks only made it frequent. A first fix dropped only the pause: 2 of 12 loop runs and the
    check still split for 2-3 frames (hidden effects ended late). Fix (online battles, netplay.cpp `fxcull`): the frustum test inside the cull test reports
    "in view", so every copy steps every effect alike (`[FXCULL]` once per run; off-screen effects are still clipped when drawn, so the cost is their draw
    setup). Check `mp_rb_fxcull` (team2, FORCE=7 + FORCE_HOSTONLY, 120 s: `[FXCULL]` on both copies, no DESYNC; the opt-out fails it). Loops: before, 2 of 4
    lanes split per round (about half the runs); after the full fix 18 of 18 clean (host + desktop, 4 lanes), the check passes, the opt-out fails it. Ruled out on the way: records owned by the wrong handle (a released handle keeps its
    +204 link, FUN_088A754C detaches the record, harmless), effect-file register / unregister (only at load), the Target Indicator (one per copy, same frame),
    foreign lines (all instance lines are undone). Not checked: the battle overlay's two other frustum callers (08B0FD08 writes an object byte +3 from it,
    08B41BDC); NETSYNC has not shown a split there.
  - **Forced-rollback test aid re-ran strict frames (fixed 20 Dec, `PSPRECOMP_ROLLBACK_FORCE_STRICT_OLD`).** ffa_rb_0 r1 on 71224494 (host, forced
    FFA with CPU fighters, `~/dissidia/rbsolid/fffa2`): the host's forced rollback re-ran frames 3741..3744, the start of a mid-battle KO finish the tag
    lock-step delivers with every word real (`fin_near`: no late word can reach it). VERIFY differed, "a pass moved the frame counter from 3745 to 3738", the
    host's lock-step waited at 3738 and B left after 30 s (the fight never ended: `mp_diverge_pass` failed). The plain FORCE test checked only the load barrier;
    FORCE_BARRIER already asked `dissidia_ttrb_guessable`. Now in a tag battle FORCE rolls back only over 4 guessable frames (rollback.cpp `force_strict_ok`;
    `[ROLLBACK] forced rollbacks: N not taken` in the summary). Check `mp_rb_force_strict` (team2 FORCE=7, 120 s): 98 not taken, 0 strict frames re-run; the
    opt-out fails it (20 `[ROLLBACK] test: forced over frames` lines). A test-aid fault only: real rollbacks never reached those frames.
    On 464fc936 the forced FFA set (`~/dissidia/rbsolid/fffa3`, 4 runs) passes 4 of 4: no DESYNC, no `[CLOCKSTALL]` (#230), no hang; the host skipped 1288-1504
    forced rollbacks per fight over strict frames (CPU tag events hold many), so these runs exercise fewer rollbacks than before, but only reachable ones.
  - **Forced FFA with CPU fighters after the cull fix (71224494, `~/dissidia/rbsolid/fffa2`): 0 splits in 4 runs** (before: emitters split in r1, r2 and
    fighter0.block300 in r3; 61 000 frames compared, 0 mismatched). r1: the test-aid fault above. r0: one `[GE] Hit command limit` on B (the copy with real
    rollbacks only) right after two `[GE_STALE_SKIP]` CALLs in list 0x09844B80; B's guard checked 6 million CALL / JUMPs from stale lines that fight, so one
    list still ran into data (F5 / #236 class, open: a frame of garbage at most).
  - **10-copy Custom Teams after the cull fix (desktop `soak13/f207..f212`):** 207, 209, 210, 211 CLEAN; 208 split on `emitters` for 3 frames at 2733 on copy G
    (not a lagged copy; G was re-simulating 8 frames then: rollback, not the camera). Traced reruns `soak13/g208`, `h208` (FXREC + MAGI + FXPOOL logs).
    Traced reruns g208 / h208 CLEAN; traced seeds 213-217 CLEAN; **seed 218 split** (`soak13/k218`, host copy `~/dissidia/rbsolid/k218`): emitters for 3
    frames at 4323, copies B and G against the other 8. `scripts/magifinal.py` (the [MAGISPAWN] lines of each frame's last run, `[FXREC] resim` = a new run)
    shows every projectile spawn / free the same up to 4321; then slotC 09D4C8C0 (char 8, a human's pad since the 36 s handover) spawned projectile id 4B7
    at 4322 on B (kept through B's re-simulation of 4321..4322) and at 4337 on A, its 312 / 313 between them; the emitter slots differ from then on. The
    fighter blocks agreed at the check (1 of 70 fields), so this is not a wrong pad word on the fighter. Open. Next: TTRB_SNAP on all 10 copies (SNAP_HI
    0BE00000) around such a split and diff slotC's motion / timeline state at 4321-4322 (ttsnap_diff.py --copies A,B).
    Seen again 27 Dec (`mp_soak_teams10`, frames 4607-4609, copies E and F against the other 8, 8 of ~40,000 frames; equal again without a resync). Still open.
  - **A guest's FFA players screen kept the room before's state (fixed 20 Dec, `PSPRECOMP_TAGTEAM_FFAO_GROUP_OLD`, plan Task 13).** `ffao_tick` runs only
    inside the online flow, so a guest that left a room for the menus and joined a new one never passed its "screen gone" resets: in round 2 of
    `mp_menus --newroom` its cursor sat on READY (its own READY flag from the room before was still set: a ready row locks the cursor there), and the tool
    had to press Down to get out. A new battle group (`psp_adhoc_group_key`, as own_session.cpp does) now clears that state: the players screen flags,
    the pick flags, READY, the cursor. Check `mp_newroom_fresh_host` (round 2: each guest logs the clear and its first cursor line is a player row; the tool
    presses Down only when the clear is missing): PASS; the opt-out fails it.
  - **The game-thread spin in big fights: pool 2's records in VRAM (fixed 20 Dec, `PSPRECOMP_ROLLBACK_VRAM_OLD`).** t216, b223_21, b223_41, c223_21,
    x223_21, x223_41 (symbolized with a copy of the binary): the spin is in a tag-in's destructor, rebuild_begin -> FUN_08B2EDC4 -> 088310BC -> 0886EB84 ->
    0886A8B4 -> 089B09F0 -> 089AC3DC -> 089AC384 -> 089ABEAC -> the record walk FUN_089AB62C. Pool 2 of the allocator at 0x089DAEE8 keeps its records inside
    the VRAM texture heap (head 041FABF0) while its head / hint words are in RAM; a rollback put the head back and left the records as the undone passes had
    linked them. With `PSPRECOMP_ROLLBACK_VRAM=1` 0 of 7 runs spun, without 3 of 10 (6 of 13 with seed 223 counted). VRAM texture heap undo is the default
    now; `PSPRECOMP_ROLLBACK_CHAINCHK=1` walks chains into VRAM too.

  - **Deck tag-in DESYNC at 30 Hz logic (fixed 20 Dec, `PSPRECOMP_TTRB_LOADSTEP30_OLD`).** Deck at 90 Hz, the laptop tagged in: "frame 5788 delivered in a
    loading pass without its step task call: run now", then DESYNC with the Deck's battle_clock one step (2.0) behind. The run-now call went through
    global_step_hook and took the 30 Hz pacing decision of the displayed frame (drawn: step 0, no slow-motion advance), but the next root pass is in the
    same displayed frame and is a gameplay pass, so it ran with step 0. Now the run-now call gets that frame's kind (`dissidia_step_run_between`). Every
    harness copy ran at 30 fps, where 30 Hz logic is off, so no check covered it: `mp_rb_loadstep90` runs copy A at 90 fps (the opt-out fails it 2 of 3).
  - **Deck under 10 fps / Vulkan unavailable since 11 Dec (fixed 20 Dec, `PSPRECOMP_SPLASH_VKHINT_OLD`).** The splash's SDL_GetWindowSurface backed the
    window with an accelerated renderer, SDL recreated it without SDL_WINDOW_VULKAN, and every Deck run since the splash fell back to OpenGL
    ("SDL_Vulkan_GetInstanceExtensions failed: The specified window isn't a Vulkan window"). The splash now takes the software surface on a Vulkan window
    (hint at override priority: an env var beats a normal hint). Reproduced and verified on x11 (Xvfb): the opt-out falls back to GL, the fix logs
    `[VKGL] self-test passed`.
  - **SLOW icon for a slow machine (added 20 Dec, `PSPRECOMP_NETSPEED_ICON_OLD`).** A host capped at 20 fps (`PSPRECOMP_TEST_FRAME_FPS=20`): the other copy's
    time sync holds it to the host (logic 20 Hz, NETSYNC clean), as the PSP's ad-hoc play slows down. Each copy now shows a SLOW badge while the
    lock-step game speed is under 26 frames a second over 2 s (framerate.cpp, `[NETSPEED]` log). Not the Deck's 20 Dec "under 10 fps": its log had the
    game at 29 GE frames/s (logic at full speed, so nobody had to wait); its picture was slow (OpenGL fallback) and the presenter held frames after
    rollbacks (`[PRESENT] 512 frames not shown`). `mp_net_slowhost`.
  - **Start disconnect at Cross on Opponent Info (fixed 20 Dec, `PSPRECOMP_ADHOC_SIDEQ_OLD`).** The Deck's side queue (one 4096-message deque for every
    channel, runtime psp_hle_adhoc.cpp / psp_adhoc_pro.cpp) held 4096 unread channel 3 (roster) messages that arrived after its own roster exchange; every
    other channel's message was dropped, the ready barrier's 'RY' / 'RA' too, so the Deck saw both peers "silent" until the group dropped. Each channel now
    keeps its newest 512 unread messages. The sender (the RP6's logcat: the same flood, ~150 a second): the host's netcode choice ('TM', 20 Dec agreement)
    went to every member on every roster step call; now once and then every 100 ms (`PSPRECOMP_TTRB_AGREE_SPAM_OLD`; the harness's fast VS page hid it:
    40 a second for ~1 s). `mp_net_sidefill` checks both.
  - **FFA VS card levels by owner (fixed 20 Dec, `PSPRECOMP_TAGTEAM_VSLVOWNER_OLD`).** Everyone Kain + Terra, the laptop's at Lv 1: its card said Lv 100 (the
    level by character took the last block of that character). A card takes its owner's block (`grp_block_owner`). `mp_ffa3_samechar` part (4).
  - **FFA VS card: a player without his tag-in (fixed 20 Dec, `PSPRECOMP_TAGTEAM_VSSLOTDRV_OLD` / `_VSOWNER_OLD`).** Device test (laptop host, Deck, RP6; all
    Kain + Terra; Deck and RP6 both "Schindler" until the nick): the slot fighter took the driver of an on-field partner with its character, so its card was
    named after that player; the reserves were matched by name. Now only a partner row has a driver and the cards match by `VsCard.owner` (players_sorted
    index). `mp_ffa3_samechar` reproduces it (31+1 31+2 31+0 with the opt-outs). Open: the host roster still carries a stale 3rd pick (24+11+16 with
    FIGHTERS 2), and the start disconnect at Cross on Opponent Info (guests got no RY / RA from anyone on CH_OWNBAR, then left the group).

### 21 Dec: state at handoff (build 338167a5)

- Full regression (`tools/full_regression.sh --skip pipeline,tagteam --rollback-set all`): build_all, ctest, rb_hoststate, battle and ppsspp pass (after
  4f24c264). Rollback 33/44 on the first run; reruns x3: the `no_memory_growth` failures are the old ~25-35 MB per 90 s fight (#225 class, 14 Dec builds
  grew more), `net_30v60_100` fps is the known mixed-rate dip, `ffa_rb_100` 1/10 `mp_diverge_pass` is not looked at yet.
- **#230 reopened:** `ffa_worst` (60 % loss) 1 of 3: a slot fighter KO'd with its tag-in pending, then a CPU extra's tag-in; battle age stops (53.47 s)
  while the lock step runs on, KOSRC "a held-out slot fighter's tag-in is pending" forever, `[CLOCKSTALL]` silent. Repro: `rollback_suite.py run --only
  ffa_worst --repeats 3`.
- **#229 reopened:** 1 of 12 desktop `ffa_rb_0` runs had a state-only re-simulated list CALL a model block (0x2087xxxx) whose RET the walk saw but the GE
  ran past, while a re-simulation was running. Lead: the resim rewrites the model block between the walk and the GE run. Contained, no stall.
- Seed 233 (10-copy teams soak, `mp_soak3.py --seed 233`): two kinds of split remain: the host sets fighter +0x384 BREAK bit 0x800000 one frame after
  the clients, and a tag-in rebuild frame where the hashes differ but every NETDUMPX word is equal.
- Device play builds: desktop `~/dissidia/play_rbsolid/play.sh` (saves `~/Games/Dissidia012/ms0`, mods and texture packs linked from
  `~/Games/Dissidia012/mods`), laptop `Games\Dissidia012_rb\run_rb.bat` (disc, saves and mods from `Dissidia012_tt`; its `mods\texpacks\d012hd` is a junction
  to `Dissidia012\mods\textures`), Deck the SD card `Games/Dissidia012` (binary swapped, old one kept as `psprecomp_runtime.pre_rbsolid.bak`), RP6 the APK.

### 21 Dec, second session: root causes (the leads in the handoff above were wrong)

- **#230 (fight stands still, clock stopped):** the tag clock is stepped by slot 0's brain tick only, and the match pause of a tag-in's entrance ends by that clock. Slot 0 was
  held (+0x380 = 0x00080000, no brain tick) by an extra's attack when the entrance paused the match; the pause gave him dt 0, so his hold never ended and the clock never moved.
  During a pause a frame without slot 0's tick is now counted by the other fighters. `PSPRECOMP_TAGTEAM_PAUSECLOCK_OLD=1` = old, check `sp_pause_hitstop`.
- **#229 (list into data):** not a re-simulation race. The safety walk (`ge_walk`) stopped at a GE_CMD_FINISH and called the block good, but the GE executes past a FINISH.
  The walk goes on to END / RET. `PSPRECOMP_GE_WALK_FINISH_OLD=1` = old, check `ge_stale`.
- **Seed 233 (a), different damage per copy:** members have no host roster yet at battle setup, so with a rejected team record they gave every fighter the host's first CPU job
  while the host used job 0: other ATK / DEF, noticed 120 s later (the check did not compare them). The jobs are read at the first lookup now
  (`PSPRECOMP_TAGTEAM_RECJOBS_OLD=1` = old), the desync check compares damage taken, BRV, ATK and DEF (`vitals`, `PSPRECOMP_NETSYNC_VITALS_OLD=1`), and `mp_soak3.py` fails a run whose
  copies set up a character with different jobs (it flags the saved seed 233 run and none of the clean ones).
- **Seed 233 (b), tagged-in fighter without a model on one copy:** graphics entries claimed for a fighter stayed "held back" after the game freed them, more with every tag-in
  and not the same number on each copy, until the 192-entry pool was empty. A freed entry (name cleared) is free again. `PSPRECOMP_TAGTEAM_GFXFREED_OLD=1` = old, check `sp_gfx_freed`.
  A likely cause of the "invisible fighter" reports too.
- **ffa_worst split at frame 1502 (new):** a fallen player's last pad words arrived on the other copy just after his body left the stage. The rule "changes no stream the game
  reads: no rollback" asked whether he is out now, not in the word's frame, so the attack he started on his own copy never happened on the other. The out state is kept per frame
  now. `PSPRECOMP_TTRB_OUTNOW_OLD=1` = old, check `mp_rb_out_lastwords` (PASS with 2 words rolled back; the opt-out drops 3). ffa_worst 4/4 PASS after it (2 of the 4 hit the case).
- **Seed 233 (c), open:** soak `v233/new3` (desktop, 1 of 3 with all fixes) split at frame 3482 on `emitters` only (copies C and D against the rest; final words equal). Four copies
  (B, D, G, I) also called garbage pointers in FUN_08AE09C4 (extra 09DC75C0's damage handler copy with a state outside 0-5; after its tag-in rebuild). `[BADHDL]` logs the handler,
  `PSPRECOMP_TTRB_POOLLOG` now prints the emitter slots of every confirmed frame.
- **Extras' damage blocks freed by their first tag-in (found on seed 233 (c)):** an extra's own damage module and handler and its EX / assist gauge machines are guest blocks on
  his leak list. The rebuild of a tag-in frees that list as "blocks of the old character" (v233/new3: "4 blocks ... freed" for 09DC75C0, 20 s before the garbage calls), while
  `afd424_hook` and `xgauge_step` go on using them: later allocations landed in them, both sides overwrote each other. He keeps them now, freed with his actor.
  `PSPRECOMP_TAGTEAM_XCOPYFREE_OLD=1` = old, check `sp_tagin_xcopies` (PASS; the opt-out has 0 of 2 blocks left). Whether it is also the cause of the `emitters` split is not
  proven: seed 233 and ffa_rb_100 repeats decide.
- **#225 memory growth in the suite was the debug socket:** every finished client kept its thread for a join at exit, so its 8 MB stack (~20 KB touched). The harness connects
  about twice a second: address space 3.8 -> 25.6 GB in 11 min, 641 threads never joined in 5 min (recorder: LD_PRELOAD on pthread_create). Client threads are detached now.
  15 min rematch soak: 0.1-0.3 MB/min, address space flat at 2.4 GB. `PSPRECOMP_DEBUG_THREADS_OLD=1` = old, check `debug_threads`. Players never connect to that port, so the
  RP6's own slow growth (2.3 MB/min, dumpsys, 13 Dec) is not explained by it and is still to be measured over several rematches. Two dead ends: texture storage reuse made no
  clear difference (not merged), and a sudden drop of ~180 MB in all copies at once is the host swapping (read RssAnon + VmSwap, not RSS).
- **Code review of 4af67ab7..3e172e36, nine findings (fixed unless noted):**
  - Netcode choice 'TM' (regression of the first review's fix): a member that took the last battle's choice after 3 s kept it when the slow host's real one came. The real one replaces it
    as long as no frame was played. Not staged by a check (needs a host still in its loads for 3 s with a changed setting); `mp_rb_agree`, `mp_rb_agree_slow` PASS. `PSPRECOMP_TTLOCK_TMGEN_OLD`.
  - LAN path (regression of the LAN preference): punches from another address kept a dead LAN path alive, so a player who changed network was unreachable for ~11 s. After 1.2 s without
    the LAN address the new one takes over. Not staged by a check. When a path moves to the LAN address the other side is told at once and both addresses count for 1.5 s.
    `mp_direct_lanpref` PASS. `PSPRECOMP_ADHOC_LANPREF_OLD`.
  - An extra's damage handler with an impossible state ([BADHDL]) is no longer called, only logged. The debug socket's stop waits longer than its longest command (12 s).
  - Icon names: an old name is cleared when nobody is known; a name without drawable letters shows PLAYER; the SLOW count starts empty in each battle. `ffa_rec_jobs` writes through gw_b.
  - Not confirmed: "SLOW names the fast player in lock step, its waits end inside the pass". Host 20 fps and host 24 / other 30 fps: the old build names the right one too
    (35-95 held passes in 2 s). No change; `mp_net_slowhost_ls` covers it from now on.
- **ffa_rb_100 1/10** (`fullreg_03e0`, r2): a different one, only `emitters` differs, frame 8151, no diagnostics in that run. To rerun with the ring on.

- **Desync in a full Free-for-all from the first seconds (user, laptop against Deck and RP6):** on Windows `pread_` moved the file position (ReadFile with an OVERLAPPED offset
  does that on a normal handle). sceIoOpen peeks at 8 bytes for the EDAT magic, so every DLC file was then read from byte 8: `sceIoReadAsync(236)` gave 228 and the add-on
  rows of the object table (0x09AFEE58) were garbage. The laptop found no assist for one slot, its four extras got none, the other machines gave them one, and the CPUs chose other
  attacks from frame 503; a resync could not cure it. DLC outfits were broken on Windows for the same reason. The position is now put back. `PSPRECOMP_WINPREAD_OLD=1` = old,
  check `win_pread` (wine). Any Windows build before this one keeps desyncing against the others when DLC is installed.
- **CPUs fight before the intro is over (user, full Free-for-all):** the partners stand held until `pre_intro_over()`, whose 12 s cap counted from the battle's first frames. Four
  partners' banters take 16 s (two take 11), so the hold ended with, or just after, the last banter while the "vs" display ran 2.4 s more. The hold (CPU brain and a player's pad) now ends when
  retail lets its own two fighters go: battle phase 3. `PSPRECOMP_TAGTEAM_VSHOLD_OLD=1` = old, check `sp_ffa_vshold`.

- **After that desynced match: the "Rollback Netcode" badge stays over the menus, then a white screen (Deck) or a crash (RP6).** The resync at frame 1054 patched the host's memory
  into a copy whose extra fighters sat at other addresses (the laptop's extras had no assists): fighters at (0,0,0) with HP -131, the tag clock stopped at 35.17 s, the fighter list
  cut. When the host was gone the extras were never destroyed, so the fight's state was never dropped (badge), and unloading the models recursed on broken file objects
  (FUN_08844520 / FUN_08846628). Now the requester looks at each of its fighters' info pointer (+0x2F8, a row of the object table) in the host's lines: no such pointer there = the
  host's fighters live elsewhere, the resync is refused and no other is asked for in that battle. `PSPRECOMP_ROLLBACK_RS_LAYOUT_OLD=1` = old, check `mp_rb_layout_split`. A fight whose teardown never
  ran is also dropped on every menu frame, not only on the setup screens (`PSPRECOMP_TAGTEAM_STALEBS_SETUP_OLD=1` = old).

## 14 Dec: v0.1.37 full regression failures, work state (HANDOFF: read this first)

Any session can pick this up. Keep this section up to date after every step (what was tried, the result, the next step), commit and push at once.
Usage is limited: small fixes only; anything major gets written up here and on its issue, not started.

- Branch `rbqa-fixes-1211`, based on `release-0.1.37-rb2` 6f3a46ab (main dea63845 + a3500088: with tag rollback on, tag battles keep the slowest player's
  rate). Worktree `~/code/dissidia-rbmerge/psprecomp`, host build `cd ~/dissidia/work_rel1211 && nice cmake --build build -j8 --target psprecomp_runtime`.
- Run one check: `cd games/dissidia && PSPRECOMP_CLOUD=0 RBQA_WORK=1 nice python3 tools/tagteam_test.py --work ~/dissidia/work_rel1211 --out ~/dissidia/rbqa1211/fr1214/<name> --only <name>`.
  One game pair at a time while the Merge PRs session runs anything (host limit ~4 pairs).
- Regression logs (Merge PRs session): `~/dissidia/fullreg_1214` (first run), `~/dissidia/fullreg_1214c` (on a3500088), `~/dissidia/fullreg_1214b/rollback/<scenario>_r0`.
- Tag / FFA rollback is OFF by default in v0.1.37 (Rollback netcode = 1-on-1), so none of these affects the default release.

| Issue | Check | State | Next step |
|---|---|---|---|
| #235 | mp_rb_intro_replay | **fixed** (see below); issue closed 14 Dec | - |
| #234 | mp_rb_crystal_stop | **fixed (check)** (see below); issue closed 14 Dec | - |
| #233 | mp_rb_ground_guess | open: reproduces only on the Merge PRs build | diff TTRB_SNAP snapshots from a failing run on ~/dissidia/work_rel0137 (asked for) |
| #236 | rollback_suite ffa_rb_100 | **fixed** (parts 1-2, 98a20d3b): 0 ge_garbage in 20 of 20 runs on b6fed6bb; issue closed 14 Dec | - |
| #225 | no_memory_growth (mp_rb_ts_lead, det_force7_30, net_0, net_mobile, net_ts_start, fault_corrupt_*) | open (known) | memory work, major: not started |

### #235 (fixed): the intro timers' strict frame never happened

The lock-step decides a frame BEFORE its update, and the update that crosses an intro timer (g_intro_pend_at / g_intro_play_at / g_intro_free_at) runs it and
clears it in the same frame. So `dissidia_tagteam_rb_intro_fire()` (age >= timer) was never true when tagteam_net.cpp asked, and d815ad43's strict frame
(every earlier word real, nothing pending) was never delivered: a re-simulation could still cross a call-in's intro line (the 11 Dec frame-1343 split).
The test aid MISPREDICT_INTRO also never fired in the call-in window (that window is unsettled since 661791cd), so only the missing log line showed it.
Note: the battle age counts 1/60 s ticks, not seconds. **Fix:** a timer within the next frame step (age + 2.5 ticks) fires now; PSPRECOMP_TTRB_INTRO_NEXT_OLD=1 = old.
New diagnostic `[TTINTRO] frame F: intro timer fires: rbt .. settled .. intro_due .. strict ..` (first 40). mp_rb_intro_replay passes (fullreg_1214c failed with the old rule).

### #234 (fixed, the check was wrong): mp_rb_crystal_stop compared frames re-simulated with changed pads

It is a 1v1 check (mp_fast plain, both 30 fps), not tag, and it had no desync (no ROLLBACK check differed on either copy). The three frames (1035, 1158, 1245 in
fullreg_1214c) were each re-simulated with CHANGED pads (`[ROLLBACK] REDO frames N..N (pads changed)`: a real late word from the peer besides the forced rollbacks):
a different input gives a different sphere state, so stood != first pass there is correct. The check now leaves out frames redone with changed pads. Both
regression logs pass with it (A/B, fullreg_1214 and fullreg_1214c: 0 bad of ~1300), and PSPRECOMP_ROLLBACK_PARITY_D8_OLD=1 still fails it (frames 503..727).

### #233 (open, major, not started): mp_rb_ground_guess splits after forced wrong guesses

fullreg_1214c run_B: `[ROLLBACK] check at frame N differs ... asking the host for a resync` three times (frames 433, 553, 922), and the host (A) served a resync
each time. The re-simulation after a forced wrong guess (MISPREDICT_ONE, 2v2 LAN, one copy slowed) is not exact. After the frame-921 resync,
`fighter1.block300` still differed for frames 922-924 (20 NETSYNC frames in all). In fullreg_1214 the first field was `extras` from frame 907. It is
intermittent: one run passed with MIXED30_TAG=0. Same family as #224 (replays with unchanged pads are not exact). Next steps: run with the per-frame
TTRB_SNAP / FWDUMP diagnostics on the first split (frame ~433) to name the guest range that is not restored, then find who writes it (TRACEW).
Logs: ~/dissidia/fullreg_1214c/mp_rb_ground_guess/mp_rb_ground_guess/run_{A,B}.log.

### #233 update (14 Dec, later)

On 8ba3a972 (with the #235 intro-timer fix) mp_rb_ground_guess passed 5 of 5 runs here (1 solo with TTRB_SNAP, 2 + 2 in parallel), with 0 rollback
"check differs" and no resync. The regression's two failing runs were on dea63845 / a3500088, before 24d7a01d. 2v2 call-ins have intro lines, so the
missing strict intro frame is a likely cause. Asked the Merge PRs session to rerun it twice on its own build (~/dissidia/work_rel0137). If that passes
too, close #233 as fixed by 24d7a01d; if not, run it with `--env PSPRECOMP_TTRB_SNAP=1 --env PSPRECOMP_TTRB_SNAP_DIR=<run dir>/snap` and diff with
tools/ttsnap_diff.py.

### #236 (open): it is the #229 / F5 GE family, not a draw-sync timeout

fullreg_1214c/rs_ffa_rb_100/ffa_rb_100_r2/run_B.log line 28142: `[GE] a list ran into data (3 unknown commands): GE state restored to the start of the
slice (... state-only re-simulated list, a re-simulation is running)`. List 0x0989D000 CALLs from 0x098AD55C to 0x0BBE2B94, and that block holds data
(cmd 0xB6). The CALL line was not marked stale, so the stale-line guard (psp_ge.cpp ge_walk_is_list) did not check it. The event is contained (GE state
restored, nothing drawn wrong for long), but rollback_suite counts any ge_garbage outside the fault class in no_drawsync_timeout. Not a fix: refusing CALL
targets outside RAM, because 0x08000000-0x0BFFFFFF is all valid guest RAM here (the PSP slim's 64 MB). Options: (a) walk every CALL target in a
re-simulated list before running it (ge_walk_is_list, costs some CPU in re-simulated lists only), (b) mark the lines a CALL points into as stale too.
Both are #229 work.

**#236 fix (option a).** psp_ge.cpp: in a state-only re-simulated list (g_ge_cur_list_info[3] & 1) every CALL / JUMP target is walked first
(ge_walk_is_list): a CALL into no list is skipped, a JUMP ends the list (`[GE_RESIM_SKIP]`). Live lists are unchanged. PSPRECOMP_GE_RESIM_WALK_OLD=1 = old.
The ge_stale self-test has a new case (a re-simulated list CALLs data from an unmarked line): the check passes, and fails with the opt-out. Still to do:
rollback_suite ffa_rb_100 x10 to confirm no ge_garbage is left.

**#236 result on 846980b5 + part 2 (14 Dec).** The Merge PRs session's ffa_rb_100 x10 on 846980b5: 8 PASS, 2 FAIL (r6, r7: no_drawsync_timeout,
ge_garbage 1 each; logs ~/dissidia/rbcheck_ffa100_846/ffa_rb_100_r6/run_B.log:31982, r7 run_B.log:23362). Both were LIVE lists (0 GE_RESIM_SKIP):
list 0x09844B80 CALL from 0x0984E298 -> 0x0BBD3C60 (unknown 0xF0 6 words in), list 0x0989D000 CALL from 0x098A7E04 -> 0x0BBC6540, i.e. the same
0x0BBxxxxx sub-list blocks as r2, called from a line that was not marked stale. Part 2 (psp_ge.cpp ge_walk_targets): once a rollback restored state
(restore epoch g_ge_cur_list_info[2] > 0) live lists walk their CALL / JUMP targets too; a battle that never rolled back is untouched. Log
`[GE_RESIM_SKIP] ... in a live list`. PSPRECOMP_GE_LIVE_WALK_OLD=1 = old (RESIM_WALK_OLD turns off both). ge_stale self-test: new case (the L3
CALL from a live list at epoch 1); check passes, fails with the opt-out (~/dissidia/rbqa1211/gelive_new / gelive_old).
ffa_rb_100 x6 on 98a20d3b (~/dissidia/rbqa1211/ffa100_live): 6 PASS, 0 ge_garbage, but also 0 GE_RESIM_SKIP: the garbage case (2 in 10
before) did not come up, so these runs show the walk costs nothing visible, not that it catches the r6/r7 case. Next: the Merge session's x10 on it.

**#236 x10 on 2f4ea8ba (Merge PRs session, ~/dissidia/rbcheck_ffa100_2f4): 9 PASS, 1 FAIL.** r8 run_B.log:15514: live list 0x0989D000, CALL
0x098AB058 -> 0x0BB92A54 (SIGNALs, then unknown 0xB6 at 0x0BB92C28, 117 words in), restore epoch 325, and 0 GE_RESIM_SKIP in all 20 logs: the walk
was on (epoch > 0) and still let this target through. Not explained yet. Ruled out: the stall early-out (the interpreter stalls at any pc >= stall too,
so the slice's stall cannot lie below a target it ran), 0xB6 being "known" to the walk (it is not), plain SIGNAL / END pairs (the list ran on past
them). Next step = diagnostic [GE_WALK_WHY] (psp_ge.cpp, on every "ran into data"): re-walks the last CALL target with the slice's stall and with none,
prints the verdicts and where / why each walk stopped (S stall, R RET/END/FINISH, U unknown, D depth, B budget) and whether the walk is on. Hand the
next ffa_rb_100 failure's [GE_WALK_WHY] line back here. (Note: base / offset printed are the state at the garbage, not at the CALL.)

**x10 on b6fed6bb (Merge PRs session, ~/dissidia/rbcheck_ffa100_b6f): 9 PASS, 0 ge_garbage in all 10** (so no [GE_WALK_WHY] line yet). The 1 FAIL (r7,
"no entry on either copy") is not the pending tag-in it looks like: the "[KOSRC] ... tag-in is pending" lines are the normal FFA state after seat 1's
fighter is out for good at 46 s (the others fight on; r0 runs the same way to its finish at 307 s). Copy A goes silent at battle t=116.6 s: no more log
lines from ANY thread (game, [FPS], [ATRAC]), run_A.log last written 76 s before run_B.log; no crash report, no OOM in the kernel log. B then gets no
packets, logs "[LINKQUEUE] ... second finish of one match", closes the link (PtpClose) and leaves (bs+72 = 7). So: a whole-process freeze of A (new,
1 in 10, cause unknown; every thread stopping at once hints at a lock all of them take, e.g. the stderr lock). Next: rerun with
RBQA_ENV='PSPRECOMP_TAGTEAM_HANGDUMP=1' (the game-thread backtrace watchdog), or attach gdb to the silent copy (`gdb -p PID -batch -ex "thread apply all bt"`)
before the run ends.

**Hang hunt x10 on b6fed6bb with HANGDUMP (Merge PRs session, ~/dissidia/rbcheck_ffa100_hang): 9 PASS, no freeze caught, 0 ge_garbage (20 of 20 clean
on b6fed6bb).** The FAIL (r8) is a pre-battle harness walk timeout ("the battle group (A start + YES)"), both copies alive. The freeze rate so far is ~1 in
20. gdb cannot attach without root here (ptrace_scope 1): ~/dissidia/gdb_frozen.sh (run by the user with sudo) backtraces any copy silent >= 20 s.

### #233 update 2 (14 Dec): not fixed by 24d7a01d; reproduces on one build only

On the Merge PRs session's build of the same tree (~/dissidia/work_rel0137, fresh pipeline.sh --skip-analyze from 8ba3a972) it FAILs 2 of 2
(~/dissidia/rbcheck_gg_1: first split frame 1002, extras hash, then fighter0.body.x from 1003, 225 NETSYNC frames, B asked for 5 resyncs;
~/dissidia/rbcheck_gg_2: extras at 1577-1579). On work_rel1211 (incremental build of the same sources) it PASSES 7 of 7 (niced, un-niced, solo,
2 in parallel). Same sim maths A2AF5168, same forced guesses (frames 405-424). Both splits come just after an extra's break ends ([XBRKST]
extraP handler state 2 -> 0 at 33.30 s, then the extras hash at 1002). The break-rule state (g_xbroken, g_xbrv_last, g_xbreak_t0, g_xbreak_show,
g_xbrk_mark_t, g_sbrv_last) is all in the rollback host save, so that is not it. Still to find out: what differs between the two builds/work dirs
(generated code from a fresh pipeline vs the old output/, or the save in ms0). Next: snapshots from a failing run on work_rel0137
(`--env PSPRECOMP_TTRB_SNAP=1 --env PSPRECOMP_TTRB_SNAP_DIR=<out>/snap`, asked of the Merge PRs session), then tools/ttsnap_diff.py <run dir>.

### #233 update 3 (14 Dec): it reproduces here too; my passes came from a stale object

Their binary in a scratch work dir with my files (~/dissidia/rbqa1211/w0137) FAILs; and after touching every runtime / game-module source and rebuilding
work_rel1211 (1 m 46 s) mine FAILs too (gg_rebuilt: extras from frame 1256). The two source trees and the generated code (output/, overlays/) are
identical, so the earlier 7 PASSes ran on a stale incremental object: an older version of some file is "good". Lesson: after a fast-forward over other
sessions' commits, touch the runtime sources before trusting an incremental build for an intermittent check.
Next: `git bisect` 32011877 (the check was added, 11 Dec) .. HEAD with tools/bisect_gg.sh (build, then the check twice in parallel; a FAIL = bad).

### #233 update 4 (14 Dec): bisect + first findings (next session: start here)

- **Bisect** (tools/bisect_gg.sh, log ~/dissidia/rbqa1211/bisect/): first bad = c2f2ab42 (12 Dec), but that commit only made the NETSYNC extras hash
  include the body root (+0x110..+0x118). It is when the split became VISIBLE, not its cause. With PSPRECOMP_NETSYNC_XBODY_OLD=1 on HEAD it still fails
  (ggxb1: battle_clock from frame 670, 1 of 2 runs). So the bug is older than the check, or the check never ran clean.
- **Resyncs at 433 / 553 are normal** in this test (they happen in passing runs too).
- **The real split (rbcheck_ggsnap_1, snapshots in ~/dissidia/rbcheck_ggsnap_1/snap, diff in ~/dissidia/rbqa1211/fr1214/ggsnap_diff.txt):**
  frame 760 battle_clock A 708.0 (stopped) vs B 710.0: A paused. At about frame 757 A (the copy that gets the forced wrong guesses, MISPREDICT_ONE) breaks
  extra char 20 (`[TAGTEAM] t=25.23s extraP broken (BRV 0)`, `[BRKEVT] ... BRV 162 -> 0 handler state 99 -> 3`, re-run in many passes), while B has the same
  fighter at BRV 0 only at 25.97 s without a break (`BRV0 ... handler state 0 -> 0`). The break's pause stops A's clock.
- **Earliest divergence in RAM:** frame 735 `09D6C300 +00 09E05BA0/09E05C00` and frame 756 `089D2980.. +0C/+2C 09E05F20/09E05F80`, both 0x60 apart:
  **one copy made one more (or one less) 0x60-byte heap allocation around frames 733-735**, so later objects sit at other addresses. Also flags at
  09C90D40..09C92680 (+04/+24/+34, 0/1) part from frame 733. Suspects: an allocation made in a played pass that the re-simulation does not undo or repeat
  (effect / sound / hit-reaction objects), i.e. a heap write outside the rollback's restore. Next: find the allocator that owns 0x09E05xxx (TRACEW or a
  write watch on 09D6C300 from frame 725 on copy A, `PSPRECOMP_TTRB_WATCH`), and see what allocated the 0x60 block on one copy only.
- Checked and NOT the cause: the break-rule globals (g_xbroken, g_xbrv_last, g_xbreak_t0, g_xbreak_show, g_xbrk_mark_t, g_sbrv_last), the hit table
  (g_hits, g_nhits, g_hframe): all in the rollback host save. g_xstep_att / g_xstep_vic / g_react_att are not saved but only live inside one step.

### 14 Dec: #231 step 2a tried (planned pick rows) and reverted: retail's party column must fill from row 0

- The race: online FFA, two party mates (seats 0 / 2 share Party A's column) picking at the same moment both ask for the next free row by the roster's count
  (row 0); the host refuses one, it asks again (mp_menus.py --ffa --n 3 --tag --concurrent, ~/dissidia/rbqa1211/conc_old_1: copy C asked rows 0, 2, 3).
  The 9 Dec table search in the pick code (tagteam_menu.cpp, "the first row nobody holds in the retail table itself") never runs: the line before it already
  replaced row -1 with nrows (6 Dec 2e486cda vs 9 Dec 2e673f9b).
- Tried: member k of a party (seat order) takes row k for his MAIN. Concurrent picks then no longer collide (conc_new: A row 0, C row 1 at once; a check
  mp_ffa_concurrent_picks passed, failed with the opt-out). But mp_ffa_stage_row (C picks first) broke: C's row 1 above an empty row 0 is taken by the host
  ([FFAGRP] ... takes char ... slot 1, five times) but never shows up as C's own row, C asks again until mp_menus gives up (~/dissidia/rbqa1211/ffarow_reg).
  So retail's column (GB_REGS mirror / own rows) only knows rows filled from 0 up: no plan can leave a gap while picks go through retail's rows. Reverted.
- For #231: this is the reason to take picks off retail's rows altogether (roster-only picks, rows written by the host at Enter Battle in order 0..n-1).
  The concurrent-pick race itself only costs a second press today. Test recipe kept: mp_menus.py --concurrent (3 copies) + the stage_row order.

### 21 Dec: a mirror pick on the same side blocked the fallen slot's own tag-in (fixed)

**Report.** 3 humans + 3 CPUs, FFA with tag-ins; the laptop and the RP6 both played Kain + Terra. The laptop's Kain fell at 19 s and Terra never came in; the battle-over test
answered "not over" for 10 minutes (`[KOSRC] ... a held-out slot fighter's tag-in is pending`), so nobody could win.

**Cause.** With the CPUs, the RP6's Kain extra stood on the laptop's game side. At the KO, `next_member_char` -> `comms_next_entry` skips the rows of a player whose fighter is
on the stage. It found the owner of each live fighter by its character: the first fielded row with that character. That was the laptop's own Kain row, so the laptop counted as "on
the stage", its Terra row was skipped, the slot found no tag-in and went "out for good" (`[FFA] slot 0 ... is out`) with `reserve 1` still left (`comms_unused` does not skip).

**Fix.** A live extra counts for its own driver (`Extra::driver`), the slot fighter for its stage row (`stage_index`). Only a fighter with neither (a CPU) falls back to the
character match. Opt-out `PSPRECOMP_TAGTEAM_ONSTAGEOWNER_OLD=1`. Check `mp_ffa_tagin_mateside` (3 mirror copies + 3 CPUs, KO of A's slot at 9 s: a same-character fighter
alive on that side, and the slot's own tag-in is booked on every copy; fails with the opt-out). `mp_ffa_tagin_level_ko` did not catch it: without CPUs C's extra stands on the other side.

### 21 Dec: five seats in the Free-for-all

User: "the lobby would not allow me to add 2 cpus, it was only 1 or 3" / "5 seats should be fine in FFA". ADD CPU TEAM skipped a five-fighter Free-for-all (it added two
CPUs to reach six); a member's ADD CPU was refused (`CE_FIVE`). Now only the Teams mode skips five (`five_skipped()` in tagteam_menu.cpp). Opt-out `PSPRECOMP_TAGTEAM_FFA5_OLD=1`.
Check `mp_ffa_five` (3 copies, two ADD CPU TEAM presses: 2 CPU rows, five fighters in the battle, NETSYNC 0; fails with the opt-out).


### 21 Dec: the 6-fighter lag on the Deck (measured)

User: "a massive ffa with 3 humans and 3 cpus and the game had lots of lag". Rollback was on (the host's choice). The Deck was the slowest copy, so the others waited on it.
A Deck profile of a single-player 6-fighter FFA with the user's settings (Vulkan in a gamescope window; headless offscreen falls back to GL, which is not representative):
game logic ~4 ms/frame; render list 17.5 ms with RT reflections + shadows (~45 fps) vs 9.7 ms with RT off (~88 fps). `PSPRECOMP_RT_CPU_LOG=1`: the RT scene capture
is 3.7 ms/scene on the render thread for 924 skinned (fighter) draws (a 1v1: ~330 draws, 1.3 ms), plus the six capture workers. So the cost is the per-frame
capture of the fighters for RT, linear in fighters (~150 draws each). The out-of-bounds guard is a small part (stale-job drop, `sp_oob_stale`, opt-out
`PSPRECOMP_TAGTEAM_OOB_STALE_OLD=1`: 0.44 -> 0.39 sweeps/tick).

### 21 Dec: a member back from the bench was handed to the AI (fixed)

User (Deck): "my kain tagged in and a cpu AI took it over then there was a desync". Kain had been tagged out with the tag menu, so he waited on the
bench. When the slot fell, he came back as its own tag-in. The slot call-in asks the order list who drives the incoming member
(`comms_next_char(side, &drv, true)`), but only after `rebuild_begin`. By then the slot stood alive as Kain and `comms_next_entry` counted it as his
player "on the stage", so his own row was skipped (a peek before the rebuild had found it). Nothing was fielded, and the slot went to the AI on every
machine while the pad stream stayed the player's, so the copies split.

The fix: the slot being rebuilt does not count as on the stage for its own row (`g_onstage_skip`, opt-out `PSPRECOMP_TAGTEAM_SELFONSTAGE_OLD`). The
slot's own FFA tag-in is also driven by its seat (`PSPRECOMP_TAGTEAM_FFAHANDOVER_OLD`). Check `mp_ffa_bench_return` (tag out at 9 s, slot KO at
18 s): PASS, and FAIL with the opt-out. These regressions all pass: `mp_ffa_tagmenu`, `mp_ffa_own_tagin`, `mp_ffa_tagin_mateside`,
`mp_ffa_pending_tagin`, `mp_ffa_five`, `mp_tag_back`.

### 21 Dec: fighters outside the map after a stage form change (fixed)

User: "this stage we are playing on changes randomly (omega) and players can be left outside or tag-in outside the map". World of Darkness Ω and
Planet's Core change form mid-fight, and their floors move. The Deck log (`logs1221c/deck.log`, 71-130 s) shows the chain:
- A call-in went to the side's start spot (-6, 0, -20), which had no floor in the new form, and fell to the bottom plane (y -120).
- The out-of-map guard's rescue used another remembered spot from the old form, so he fell again.
- Standing on the bottom plane (scripts 1/2) made those spots ground samples. That lowered the guard's "lowest ground" to -120, so its
  "below the stage" test never fired again.

Retail's own warp machine pulls a fighter off the bottom plane in the base form, so a forced drop there proves nothing. The form change is the cause.

The fix:
- Every remembered spot is checked with the game's floor query (`stage_floor_y`) before use: `floor_live` / `sample_live`.
- `ground_near` and `nearest_sample` drop dead samples (logged as `[GROUND] ... dropped`).
- The side start spot, the stage spawn points (including the "farthest" fallback) and the guard's rescue spots need live floor.
- y <= -50 (the bottom plane, already "no floor" to `oob_floor`) is never sampled.
- Opt-out: `PSPRECOMP_TAGTEAM_GROUNDLIVE_OLD`.

A natural form change takes ~70-135 s, and KOs in that time ended the test matches, so the test aid `PSPRECOMP_TAGTEAM_TEST_FLOORMOVE=<s>` moves every
remembered spot 30 m up instead. Check `sp_floor_moved`: the CPU's call-in lands at y 0 (16 dead samples dropped). Without the fix it went to the
start spot at y 30.

### 21 Dec: equipment shown with the no-equipment rules (fixed: the Opponent Info page)

User: skill rules off, "but some fighters still have equipment". The battle was right: every made record goes through `rules_filter_record`, and the
logs show 12 / 29 bytes stripped per record. The Opponent Info page (10 Dec) copied the owner's block, the cache record or a fresh CPU record without
the filter, so CPUs showed full gear.

The fix: `opp_record` runs `rules_filter_record` on the page's copy (opt-out `PSPRECOMP_OPPINFO_RULES_OLD`). `rules_filter_record` also saves and
restores retail's per-side removed-items lists at 0x09B69B10 (`FUN_088FB5D0` resets them), because each machine opens the page on its own.
Check `mp_oppinfo_rules`: PASS, and FAIL with the opt-out. `mp_oppinfo_pages` passes.

### 21 Dec: branch code review (rollback-solid vs main)

Eight findings. Four are fixed, two were checked and are not bugs, and two are nits left open.
- **Mod packs:** two co-receivers kept a pack loaded for each other after its owner left (each saw the other "ready"), so a third player without it was
  refused until a match was played. A co-receiver now keeps it only for 30 s after a group player last USED it (the link blinks it covers are seconds).
  Opt-out `PSPRECOMP_NETPACK_COREC_GRACE_OLD`.
- **Host's netcode choice 'TM':** it carried no battle number, so a leftover from the last battle could set the next one, or a later one flip rollback /
  lock step mid-fight. TM now carries the host's battle number. A member takes none with the number its last battle used (cap 3 s, for a host that
  restarted and counts again) and keeps a battle's first choice. A 3-byte TM from an older host works as before. Opt-out `PSPRECOMP_TTLOCK_TMGEN_OLD`.
- **Extras' heading slots (input.cpp):** never freed between battles; a full table cleared every slot mid-frame, at a moment that depends on each
  machine's history. Now cleared at each new battle; a full table gives no slot (8-way) instead. Opt-out `PSPRECOMP_TTLOCK_HEADING_GEN_OLD`.
- **Spot lookups (this branch's Ω fix):** `ground_near` / `nearest_sample` gave up after 25 / 64 dead samples with live ones left, and the
  `g_gsamp.begin()` fallback was unchecked. Every dead sample on the way is now dropped, with no limit, and the fallback takes a live one. Covered by
  `sp_floor_moved` (GROUNDLIVE opt-out).
- **Not bugs (checked):**
  - GE stale walk: only a target's first line is tested up front, but the interpreter re-checks every new 64-byte line (psp_ge.cpp ~561).
  - Opponent Info filter: FUN_088FB5D0(0,1,0,1,0) writes only side 0's record and the 0x09B69B10 lists, both restored. The page is a battle-overlay
    page after setup, so the rule table is current.
- **Open nits:** about 40 `ENV_HOT` names are ones the settings loader exports, so a use before the settings load caches the old value; `TEST_FRAME_FPS`
  busy-waits.

Checks run, all PASS: `sp_floor_moved`, `mp_extra_analog`, `mp_rb_analog_wobble`, `mp_rb_agree`, `mp_rb_agree_slow`, `mp_pack3_corec`. The first three
fixes have no check that fails without them: they need two copies with different battle histories, a leftover TM timed into a new battle, or an
owner who leaves while two receivers stay. The harness can't stage any of these yet.

### 21 Dec: the RP6 was the slow copy (its settings)

Log pulled over the debug port (`pull_log.py`, RP6 at 192.168.2.41). It ran with ray tracing and RT reflections on, render scale 4 and SSAO: render list 28-30 ms a frame,
~29 fps, logic ~7 ms. The Deck and the laptop waited on it.

### 21 Dec: two harness checks broken by 20 Dec changes (fixed)

- `mp_ffa_stage_row`: since mp_menus picks by event (d2019b19), the picks no longer land on retail's Player Select rows, which this check's old layout
  (`FFAROW_OLD` / `OWNPICK_OLD`) reads; the host refused DONE ("row 1 no main row 2 no main", the new `[ONLINEMS] DONE refused:` line). It now passes `--pick-walk`.
- `mp_rotate_callin`: the BANTER INTRO row (20 Dec) is now the last lobby row, so `set_on_stage` stopped one row short (on TAG-IN) and waited for
  "ON STAGE 4 fighters". It presses Up once more (none with `BANTERROW_OLD`). mp_menus' output is kept in `run0/mp_menus.out`.

### 21 Dec: invisible moves late in a 6-fighter match (fixed: the MODEL_MANAGER heap)

**Symptom.** Deck, a long 6-fighter FFA: after ~14 mid-battle loads, `[MODELS] heap 0x09944510 alloc(272/256) FAILED` at 464 s, and from then on Terra's moves were invisible.

**Root cause.** 0x09944510 is retail's "MODEL_MANAGER" heap. FUN_0886CEF0 makes it at boot over a 0x39400 B main-heap block (FUN_0885C40C, name 0x089C9564), and gives 0x30C00 of it at once to the nested MODEL_PACKET and MODEL_NAME_TABLE heaps. That leaves ~34 KB for the per-model blocks (FUN_0886A090 / 08869D44 / 0886B980 / 0886C8C4), which is enough for a 1-on-1. A tag battle's setup left ~20 KB (214376 of 234496 B used, 3 fighters, the mp_soak_ffa3 run). Each load takes 0.4-5.5 KB, an unload gives most of it back, and ~0.7 KB stays per rotation. Six fighters and many call-ins ran it full.

**Fix.** In a tag team, heap_init_hook makes the heap over a region-2 host block 0x18000 B bigger (g_modelmgr_block, "MODELMGR_TAGTEAM"). This is the same treatment the 16 KB manager heap and the small object heap get. Region 2 is user RAM, so rollback saves it, and the size is fixed, so every copy matches. [MEMSUM] now reads the moved heaps (it used to read the stale retail addresses). `PSPRECOMP_TAGTEAM_MGRHEAP_OLD=1` keeps the retail size. Check: `sp_mgrheap_room`.

### 21 Dec evening: Kain tagged out and back in played the wrong sounds (fixed: banks registered twice)

User, Deck, online FFA: after tagging Kain out and back in his sound effects were wrong and the game lagged. The sound registry (`*0x089D6C80`, 32 entries of
0x30) is reference counted: `FUN_088A0EEC` returns the slot of a name that is already there and adds a reference (+0x28); `FUN_088A0DFC` frees the slot only at 0.
Our once-a-second bank watch (`sndreg_watch`) counted queued call-ins as fighters and registered their banks at 1 s (use count 0), and their link at the call-in
registered them again: 2 references. The tag-out's file release took one, so the slots stayed with Kain's freed data, and his return got the same slots back
by name: stale sounds from freed memory. A live read on the Deck showed 2 references on Kain's, Feral Chaos' and one more record's slots. Fix (`sndreg_fix_record`):
a record that nobody has linked yet (use count 0, nothing registered) is left to its link. Opt-out `PSPRECOMP_TAGTEAM_SNDPRELINK_OLD=1`; check `mp_snd_prelink`.
The [SNDREG] dumps now show `refs N` on a slot with more than one reference.

Open from the same match: CPU Yuna's moves show no effects and do no damage (her attacks run; her banks were short of a slot until 181 s); the camera foe of the
Deck (an extra) is set every frame from the slot human's foe, which was the Deck's own Kain; the Deck's logic time grows through the match (12.8 -> 37 ms).

### 21 Dec evening: #225 texture storage reuse

Every texture-cache eviction deleted a GL texture and made another; process memory rose while our allocations and the live texture count stayed flat. An
evicted texture is now kept (up to 64) and its storage reused for the next one of the same size and mip layout (`glTexSubImage2D`). 15 min soak, one pair:
11 MB/min with the reuse against 24-30 MB/min without, about 80 MB lower at the end; about 70 % of new textures reused storage. Opt-out
`PSPRECOMP_TEX_REUSE_OLD=1`; check `sp_tex_reuse` (test aid `PSPRECOMP_TEXCACHE_TEST_SLOTS`).

### 21 Dec evening: Feral Chaos' Regnum Dei turned the others' screens white (fixed)

User, full FFA: a CPU Feral Chaos burst a CPU Garland, and every other screen showed a white world with only the HUD and the red Regnum Dei countdown. Regnum Dei
has three parts: the opening animation (burst controller +0x278 running), a timed battlefield (+0x278 back to 0, sub-stage word 2, timer object `*0x08A50568`
counting +0x30 down), and Nexus Ultimus (a second burst start). The freeze rule parked the outsiders under the stage for the whole thing, so for the 20 s
battlefield their camera looked at their parked spot (eye 0,0,0, `[CAMNAN]`).

Fix (`tagteam.cpp`, freeze branch, `exb_field_back()`): during the battlefield the outsiders go back to their pre-burst spots and are held there (`g_exb_fieldpin`,
in ttser), and the stage-draw hook draws the normal stage on an outsider's screen. Their own camera works again. The opening and Nexus Ultimus still park them
and show the burst camera, as the user asked. Opt-out `PSPRECOMP_TAGTEAM_EXBFIELDCAM_OLD=1`.

Second cause found by the check: Nexus Ultimus often never came (2 of 3 runs). The tag rule "an EX Burst plays only on a fighter the burster hit in the last 11 s"
(`exbstart_hook`) also judged Nexus Ultimus' start, which needs no fresh hit, so `[EXBHIT] ... refused` cleared the chance whenever Feral had not hit lately. Now
the battlefield's start is aimed at the victim the first burst chose (controller +0x1CC). Opt-out `PSPRECOMP_TAGTEAM_EXBFIELDNEXUS_OLD=1`.
Check `sp_exb_field_view`: fix 5 of 6 then 3 of 3 PASS after the camera assertion allows a tenth of the samples off (the normal camera pulls up for a moment
when a fighter passes close by); each opt-out FAILs.

### 21 Dec evening: tag-ins without their effects (fixed: the 16 KB manager heap after the MODEL_MANAGER move)

**Symptom (user, full FFA on 4b001f24).** After the Deck player's tag-in to Terra, some of her moves (Holy) showed no effects; later tag-ins of the CPUs the same.
Both copies logged `[MODELS] heap 0x0B8A2C50 alloc(260/444/296/...) FAILED (heap end 0x0B8A6C50, used 0x3FA4)` at every load from the fourth one on (41 in all).

**Root cause.** The 16 KB manager heap (retail object 0x09971160) is made inside the MODEL_MANAGER heap (0x09944510 + 0x2CC50). The earlier fix today moved
MODEL_MANAGER to a bigger host block, so the 16 KB heap came out at that block + 0x2CC50 (0x0B8A2C50), and the code that enlarges it (18 Nov) matched only the
retail address: it stayed 16 KB and ran full. A regression of the MODEL_MANAGER fix.

**Fix.** heap_init_hook also enlarges the heap at the moved block's offset. `PSPRECOMP_TAGTEAM_SMALLMGR_MOVED_OLD=1` = old. Check: `sp_mgrheap_room` now also needs the
"16 KB manager heap ... made over" line (PASS; the opt-out fails it).

### 21 Dec: who causes LAG / DELAY / SLOW (the icons name them)

The user asked for the network status icons to say whose machine causes them. Each icon now has a short name under it, up to 8 letters or digits in white, in the same pixel font:
- **LAG:** the player the frame was held for.
- **DELAY:** the player this copy's words reach latest.
- **SLOW:** the player this copy held the most passes for (or slowed itself down for, by time sync) in the 2 s window. A copy in a game slowed to the slowest machine holds nearly every frame for that machine, and the slow machine holds for nobody, so under 6 held passes reads "YOU".

The name comes only from local wait figures, so there is no protocol change and nothing that affects the battle. `PSPRECOMP_NETICON_BLAME_OLD=1` hides the names. Check: `mp_net_slowhost` (the 20 fps host logs `SLOW blame: YOU`, the other copy names it).

### 21 Dec: the spectate camera "jumps between two views" (fixed: the entrance camera's cuts)

**Symptom (user video, 20 Dec).** While watching after a KO, the camera jumped back and forth between two views.

**Found** with `PSPRECOMP_CAM_EYELOG=1` and `PSPRECOMP_ENTRCAM_LOG=1` in an FFA of four with the human KO'd at 15 s (~/dissidia/rbsolid/specjit2). When a CPU's tag-in warped in, the look-at moved 27 m to the entrant in one camera update and held there for 0.2 s. At the entrant's pose it snapped back to the game's view and then eased into the close-up. So the view went from the game camera to the entrant, back to the game camera, and then to the shot.

**Cause.** In camera.cpp `entr_frame`, the warp-in turn had weight 0.85 from its first update, a hard cut. The pose shot's 0.2 s cut-in started at weight 0, which is the game's camera. Every viewer saw this, not only spectators, but a spectator sees the most tag-ins.

**Fix.** The warp-in turn eases in over 0.2 s (12 ticks). The pose shot eases in from the warp-in view: its eye and look-at slide from that view, and its weight rises from 0.85 to 1. `PSPRECOMP_ENTRCAM_WARPEASE_OLD=1` keeps the old cuts. Check: `sp_entrcam_ease` (no look-at step over 12 m between two camera updates during an entrance).

### 21 Dec: no prediction for the rest of an FFA after a slot fighter is out (the Deck under 30 fps)

**Symptom (user, full FFA on 03e1dc46).** With RT off the Deck fell under 30 fps, and the PERF logic time rose from 12.8 to 37 ms through the match.

**Root cause.** A slot fighter who is out for good in an FFA (no tag-in left) stays in `bs+56/60` with HP 0 for the rest of the match. `dissidia_tagteam_rb_finish_near()` read that as "the match-ending finish is near", so every later frame ran in lock step with strict words: no prediction, one frame per round trip. This is the KO mark fault of 11 Dec again in another reason (`finish-near` instead of `ko-mark`).

**Fix.** A dead slot fighter that is in `g_ffa_down` does not count, as long as the finish cannot come from it (`ffa_only_out_bodies()`). `PSPRECOMP_TTRB_FINISH_FFAOUT_OLD=1` = old. Check: `mp_rb_ffaout_predicts`. It needs `PSPRECOMP_TAGTEAM_KOLIST_HP1=2` (HP 0): a KOLIST knock-out leaves 1 HP, which does not show the fault. `mp_ffa_out_predicts` has the same gap, so it covers the KO mark only.

The same log had 2074 `camera foe X -> X` lines: the camera foe code used the slot human, not the fighter this machine drives. That is a separate fault, not the cause of the frame rate. `PSPRECOMP_TAGTEAM_CAMFOE_LOCAL_OLD=1` = old; check `mp_extra_lock_ffa`.

### 21 Dec: the screen "goes crazy" after a late tag-in becomes the local player

**Symptom (user, RP6, 310 s).** White, black or crystal view with only the HUD left, from the moment Firion (a tag-in) became the RP6's fighter. Log: `[LOCALPL]`, then `[CAMNAN]`: SetEye got NaN.

**Root cause.** An extra's camera slot was 4 + its index, and there are 8. Firion was extra number 7, so he asked for slot 11 and got none: his camera had no lock block, and the look-at became NaN.

**Fix.** An extra whose own slot does not exist or is taken gets the first free one of 4-7. `PSPRECOMP_TAGTEAM_CAMSLOT_IDX_OLD=1` = old. Check: `mp_extra_late_camslot` (test aid `PSPRECOMP_TAGTEAM_TEST_CAMSLOT_SKIP`).

The damage module arrays (`g_afd_*`) had 8 entries for up to 10 extras, so the 9th and 10th wrote past the end. They have 10 now.

### 21 Dec: the OBJDATA heap ran full at the last tag-in

**Found** in the same logs: at 305 s, in the load of Firion's files, five allocations in the OBJDATA heap FAILED on the Deck and the RP6 (772 KB, every tag-in's files stay in it). The texture overflow heap was at 722 to 762 of 768 KB.

**Fix.** Both heaps are 2 MB bigger in the tag team's memory layout: about 65 KB and 80 KB per character, for 6 players with 5 fighters each. `PSPRECOMP_TAGTEAM_OBJDATA_OLD=1` = old sizes. Check: `sp_mgrheap_room`. All players need the same build, because the memory layout differs.

### 21 Dec: effect models missing in a crowded match (Terra's Tornado, Yuna's effects)

**Symptom (user, Deck).** Terra's Tornado hits but the wind is not drawn. Reproduced on the PC in a solo FFA when several tag-ins came in before her.

**Root cause.** Effect meshes live in one table of 700 entries (`FUN_08971bec`, engine +0xA0), sized for the retail game's two fighters. `FUN_08943124` binds an effect pack and `FUN_08971d5c` puts its models in the table; when it is full the model's handle is -1, and the draw (`FUN_08955E94`) skips a -1 silently. Sprites, sounds and hits do not use the table, so they go on. Measured: full at 700/700 when Terra's pack was bound, 78 of its 128 models lost; 618/700 and none lost in the run that draws the wind.

**Fix.** In the tag team all four effect tables (textures 200, animations 300, models 700, the fourth 100) are made 4 times as big: `fxtab_objs_hook` / `fxtab_arrays_hook` change the count the four creators pass, and every later loop reads the count stored in the table. The tables come out of the EFFECT SYSTEM MEMORY heap, so that one is made over a 0x20000 B bigger region-2 host block (`FXSYS_TAGTEAM`), which rollback saves. `PSPRECOMP_TAGTEAM_FXTABLE_OLD=1` = retail sizes. Check: `sp_fxtable_room`. All players need the same build.

**How to see it.** `PSPRECOMP_FXREC_LOG=1`: `[FXREC] bank load <file>: tex .. anm .. mdl used/size (file n, lost n) 4th ..`. The same log names failed effect heap allocations (`heap ... ALLOC FAILED`), each element made (`elem`) and an instance's hidden / paused flags (`iflags`).

### 21 Dec: a tag-in could not pick up EX orbs

**Symptom (user, Deck).** Terra (a tag-in) could not pick up EX orbs, and an EX core gave her no gauge. The first fighter and an enemy did gain.

**Orbs: root cause.** The CRYSTAL_MANAGER `*(0x08ABBDF8)` has one 72-byte entry per fighter in its list at +0x1B8 (made before the battle by `FUN_08AC0BAC`): the two slot fighters. No sphere ever flew to an extra. The extras only got a stand-in: 5 orbs per hit they landed (`xgauge_hit_orbs`) and a core pass of their own.

**Fix.** The list has room for the 10 extras behind the two. `orblist_upd_hook` gives a fighter on the field his entry and takes a fallen one's away (the spheres on their way to him are freed). Every loop runs on the list's count except the intake `FUN_08ABFE70`, which works for exactly two entries, so `orbintake_hook` runs it once per pair on the same scan slices. The stand-ins are off while the list is wide. `PSPRECOMP_TAGTEAM_ORBLIST_OLD=1` = old. Check: `sp_extra_orbs`. The gauge handler arrays (`g_xg_*`) had 8 entries for 10 extras, so the 9th and 10th had no gauges.

**Terra herself: gear that was not hers.** The Deck's Terra (char 11) was tagged into the SLOT body, so the extras' missing entries never touched her. Her save record held "Side By Side" (accessory 212: effects 0xEC EX Force Absorption Disabled and 0x53 EX Gauge Freeze) next to "Together As One" (211: 0x82, EX Force absorption -40 %). 0xEC makes her intake range 0 and 0x53 drops every gain. The player never equipped it: our bug put another character's set in the save, see the next section. `[EXFX]` (TAGTEAM_LOG) lists a fighter's range, EX effects and gear ids whenever they change.

### 26 Dec: a cut-in one frame longer, second cause: the loading loop's UI update came after the scene

**Symptom.** An online 3v3 split at a summon cut-in: the fighters stepped again at frame 909 on A and 908 on B, `battle_clock` one step apart. B had stalled for seconds just after the summon.

**Root cause.** The fix of 22 Dec (below) ran the missing UI update after the whole loading pass. In a normal pass the UI task comes before the battle scene (docs/battle-engine/tasks.md). For most frames the order does not matter. When the cut-in looks at its banner in exactly the frame that the loading loop delivers, it saw the banner one step behind and ended a frame late. With a summon at frame 560 that is frame 571 alone: 10 of 10 fights that delivered 571 there split, none of 14 that delivered another frame first.

**Fix.** `dissidia_rb_load_ui` runs the update right before the scene list (`task_run_hook`). `PSPRECOMP_TTRB_LOADUI_LATE_OLD=1` = old (3 of 3 split, with the fix 0 of 6). Check: `mp_rb_loadui_order`.

### 22 Dec: cut-ins and EX Bursts one frame longer on one copy (ffa_worst)

**Symptom.** `ffa_worst` split about 1 run in 4. Once a summon cut-in ended at frame 716 on A and 717 on B; once a CPU Kain's EX Burst reached stage 8103 a frame later on B (first field: `extras`).

**Root cause.** The UI task `FUN_088D1598` runs in normal passes only (task mask 1). A copy that waits for a late packet sits in the game's loading loop, and a frame delivered there got no UI update: every HUD animation of that copy was one step behind from then on. Some of them decide gameplay. Kain's burst (`FUN_08A47CA8`, `FUN_08A47ADC`) does not end a stage and takes no CPU press while its button icon plays the change animation. Measured with `PSPRECOMP_ROLLBACK_UILOG=1`: 14 such frames on B, 0 to 5 on A, and no other kind of odd pass.

**Fix.** The loading pass runs the UI update for the frame it delivered, as it already did for the step task. `PSPRECOMP_TTRB_LOADUI_OLD=1` = old. Check: `mp_rb_loadui`.

### 22 Dec: a tag-in's win gave a character another character's gear in the save

**Symptom (user).** "have not changed anything on Terra for weeks": her Set C held gear she never had, and the cloud save spread it to every device.

**Root cause.** Battle rules that forbid items (lobby rules 2) make retail strip them from a fighter's record (`FUN_088FB5D0`) and keep them in ONE row per side (0x09B69B10, 0x20 bytes). The row describes the side's first fighter. After the fight `FUN_08B08C14` copies the human fighter's match record over his save record and puts the side's row back into it. With a tag-in the winner is another character than the row's. In the online FFA of 20 Dec 04:07 our own filter for a later tag-in (another player's Tifa) had also overwritten the row, and Terra won: all 14 item ids in her save were that Tifa's.

**Fix, two locks.**
1. `savebook_hook` (`FUN_08B08C14`): when this battle used a record we made, the booking runs on the save's own record, with nothing to put back from the side's row. EXP and AP are still booked. `[SAVEREC]` shows the gear before and after. `PSPRECOMP_TAGTEAM_SAVEREC_OLD=1` = old.
2. `saveguard.cpp`: a copy of every character's sets and learned abilities is taken at a lobby battle's setup. Before a save in that battle, and when it is left, any changed set or lost / foreign / lowered ability is put back, whatever wrote it (`[SAVEGUARD] !!!`). AP gains and new abilities stay; an accessory the result says wore out stays gone (or replaced). `PSPRECOMP_LOADOUTGUARD_OLD=1` = off.

Check: `mp_save_loadout`. An offline fast start cannot show the bug: it does not load the lobby's rule table, so nothing is stripped.

### 21 Dec: the resync's layout guard missed a split

**Symptom.** `mp_rb_layout_split` failed about 1 run in 5: a copy whose fighters sit at other addresses took the host's memory and hung after the fight.

**Root cause.** `rs_layout_split()` looks at each fighter's +0x2F8 word in the fetched lines. That word is written once, when the fighter is made, so the resync's rule "neither copy wrote this line in the fight" mostly left it out and there was nothing to look at.

**Fix.** Those lines are always fetched, to look at only (never patched), and a fighter's page the host does not send counts as a split. `PSPRECOMP_ROLLBACK_RS_LAYOUTPEEK_OLD=1` = old. The check now sets `PSPRECOMP_ROLLBACK_TEST_ROWSKIP=1` on copy B, which makes the miss happen every time.

### 21 Dec: fallen fighters were still drawn (Deck at 45 fps with every enemy dead)

User: "performance still isnt great, was getting 45 fps towards the end on deck even after all enemies were dead". A Deck log of an earlier match shows the render list at ~12 ms a
frame from 50 s to 860 s, whoever was standing; a 90 Hz frame has 11.1 ms, so every second refresh was missed.

Cause: a fallen fighter is parked at (5000, y, 5000) for the rest of the battle, but the game's draw list (FUN_088412E4, one test per actor: FUN_08837F6C) has no distance test. He
was posed, skinned and submitted every frame, ~120 draws each.

Fix: `drawable_hook` answers "not drawn" for a fighter who is out and parked. Opt-out `PSPRECOMP_TAGTEAM_PARKDRAW_OLD=1`. Measured on the host with two parked: 622 -> 382 draws a frame,
the same as a 1v1. Check `sp_parked_draw`. Not measured on the Deck yet.

### 21 Dec: a forfeit never ended the Free-for-all (fallen CPU at HP 0)

`sp_battle_reset` hung once: the CPU slot fighter had died to a real hit at 17 s and waited for his tag-in when the player forfeited at 45 s. `mid_ko_now` takes any slot fighter at
HP <= 0 for the victim of a mid-battle KO, so the forfeit's finish was played as one more KO of him and undone. The older check `sp_ffa_forfeit_held` could not see it: its KO aid
leaves him at 1 HP. Fix: a pad-driven slot fighter with live HP and retail's forfeit bit (`slot_forfeits`) means no mid-battle KO. Opt-out `PSPRECOMP_TAGTEAM_FORFEITMID_OLD=1`,
check `sp_ffa_forfeit_hp0`.

### 21 Dec: ffa_rb_100 split on `emitters` again (open)

`b1221l/suite/ffa_rb_100_r2`, frame 11309, right after CPU Laguna's shot (script 10063) and a rollback on copy B: only `emitters` differs, one resync repaired it. Same signature as
`fullreg_03e0` r2 (frame 8151). 1 of 3 runs. No projectile trace in that run.

22 Dec, 1 of 7 (`gate8bd/team/ffa_rb_100_r1`, copy `~/dissidia/rbsolid/emit3`): frame 16036, copy A's pool changes at 16037 and copy B's does not; again at 16187 after the resync. No projectile
trace in that run either; `desk_emit4.sh` repeats the test with `TTRB_SNAP=1` and `MAGI_SPAWNLOG=1`. Not the cause, checked: the parked body of the player who is out restarts its landing (551) every
1.2 s and the copies drift apart in it from 128 s on. That needs a body KO'd with HP 1 left (the test's KOLIST); 0 cases in four device logs.
- 22 Dec, the `emitters` split of the forced free-for-all (emit6 r10, 1 fight in 12), fixed: a voice that ends has the sound thread clear the sound slot in its owner
  (the sound library's table at 0997DC00: callback 088A3264 + slot address). An effect handle (0x280 bytes, pool `*(0x09B4D434)`) has its last slots in the same 64-byte
  line as the effect list's next pointer (+0x27C). The journal never undid a line another thread had also written in the window, so after an undo the pointer kept
  the guessed frame's value: the list ended early, the effects behind the gap were never stepped or freed, the holder's head went to 0 with the tail still set (every later
  effect of that fighter was linked behind it, unseen), and the pool of 64 ran out ~700 frames later. Now such a line is undone like one the sound TASK shares; file data
  and the sound system's memory stay live. `PSPRECOMP_ROLLBACK_SNDSHARE_OLD=1` = old, check `mp_rb_fxlist`. Diagnostics: `PSPRECOMP_FXLIST_CHECK=1` (`[FXLIST]`: the
  first break of each effect list and the step it happened in), `PSPRECOMP_ROLLBACK_BOTHLOG=1` (`[BOTH]`: lines two threads wrote, by page). Fits the CPU Yuna report of
  21 Dec (attacks run, no effects, no damage), which was never reproduced.
- 22 Dec, the second half of that split (emit7 r7, again 1 fight in 12 with the fix above): the sound TASK (FUN_088A1AE4, never re-simulated) clears such a slot too, and
  `soundtask::mark` (rollback.cpp) made every line the task ever changed outside a fighter foreign: never undone for the rest of the match, only on the copy where it happened.
  The next pointer of handle 09A96000 was lost that way at frame 8488, the pools differed at 9181. With the journal the task now only makes the sound system's own windows
  foreign; any other line is sorted per frame (`journal_scan`: undone when the game wrote it in the same window). `PSPRECOMP_ROLLBACK_SNDTASK_OLD=1` = old, check
  `mp_rb_fxlist_task` (test aid `PSPRECOMP_ROLLBACK_TEST_SNDTASK=1`). In an `[FXLIST]` chain `F` behind a handle is a foreign line.
- 22 Dec, `[GE] Hit command limit` right after a rollback while Terra changes into or attacks in EX mode (emit6 r2, emit7 r9): zero words are NOPs, so `ge_walk`, which checks a
  CALL target after a restore, ran out its budget in emptied memory and answered "a list"; the GE then read 16 MB of zeros, three frames in a row. 64 zeros in a row are
  no list now (that CALL is skipped), and a list that still gets into empty memory is dropped after 16 KB (`[GE] a list ran into empty memory` + the last CALLs / JUMPs;
  still fails `no_drawsync_timeout`). `PSPRECOMP_GE_ZEROS_OLD=1` = old, check `ge_garbage`. The caller itself was not logged in those two runs.
- 27 Dec, 3v3 across four devices (host, Deck, RP6, laptop): one `emitters` split at frame 5205 (host and RP6 against Deck and laptop), repaired by a resync; three traced repeats were
  clean. On 1bf4f5c8 (with the repair fixes of the same day) four more 3v3, one FFA and one 2v2 across the same devices: ~56 000 + 18 000 frames each, 0 mismatched. Not the effect timer fixed the same day (`mp_fx_timer`).
  **Cause:** the effect engine's heap (FUN_08941388, 256 KB, every playing effect's instance and elements) was full within a minute of a 3v3. FUN_08971134 then answers 0 and
  the effect is dropped without a word; each copy has its own local effects, so it happened on other frames there, and a projectile that lives on its effect ended on that copy
  only. With 160 KB less on one copy a lock-step 3v3 splits in `emitters` alone. Not seen in the log of that match itself (it had no `[FXHEAP]` line yet). Offline the same
  effects were simply missing. **Fix:** 1 MB in GE window B, tracked by the rollback; a refusal is always logged (`[FXHEAP] full`). `PSPRECOMP_FXHEAP_OLD=1` = old, check `mp_fx_heap`.
- The host here shares one graphics card: with more than ~3 online pairs some copies starve (render list 400-1800 ms a frame) and a fight never leaves lock step. A check
  that needs rollbacks must count them.

## A garbage page number in a resync (22 Dec, branch review)

A resync lists the memory pages of the other copy by number, and `guest_compare_page` used that number as a table index
without a check (the serving side did check), so a damaged packet read and wrote outside the tables. A number past the
end of the RAM is now named in the log and ignored. `PSPRECOMP_ROLLBACK_RS_PAGECHECK_OLD=1` = old, check `mp_rb_badpage`
(the host sends one garbage number: `PSPRECOMP_ROLLBACK_TEST_BADPAGE=1`).

## Room, rotation and tag-in bugs found by failing checks

- **The next room after the host dropped mid-fight.** The player list of the old battle (`g_snap`) stayed valid in the new group, so
  Free-for-all counted as off there and a guest stayed on the retail Party Select. The list is dropped when the group changes
  (`dissidia_tagteam_snap_drop`). `PSPRECOMP_TAGTEAM_SNAPDROP_OLD=1` = old, check `mp_newroom_fresh_host`.
- **Time sync gave up just before even.** An episode's slow-down budget ran out while the lead was still coming down. It gets a new
  budget once the lead is at most half of the episode's peak. `PSPRECOMP_ROLLBACK_TS_RENEW_OLD=1` = old, check `mp_rb_ts_lead` (by the run).
- **The view flew 700 m out and back at a call-in.** A KO'd player's own camera waits at the park (5000, 5000) with his fighter while
  the screen spectates somebody else, and the next member took that camera over. Its words are moved to the place he comes in at.
  `PSPRECOMP_TAGTEAM_PARKCAM_OLD=1` = old, check `sp_entrcam_ease`.

The harness waits by the battle's own clock now (debug socket `G tt.clock`): on a loaded PC a press at "9 s" of wall time landed at
another moment of the battle, or after the run.

### 25 Dec: open
- **Out of step at frame 0 of the second online match of a session (seen once): fixed 25 Dec.** One word of fighter 1 (+0x480) was 28 on the host and 30 on the other copy. It was
  the auto-repeat timer of a pad slot from the match before: a player who had come back from the bench as an extra had his own controller and pad slot, their memory went back to the
  heap with the battle, and the pad hooks went on updating both addresses until the next lock-step start, for another number of frames on every copy. In match 2 that memory was
  fighter 1. `dissidia_ttnet_drop_extra_pads` (tagteam_net.cpp) lets the extras' pads go when the battle ends and when the next one is set up. `PSPRECOMP_TTLOCK_STALEPAD_OLD=1`:
  old, with a `[TTLOCK] STALE PAD` line. Check `sp_battle_reset`. The online mismatch itself was not staged again.
- **Not covered by a check:** an online rollback across a `[FINSCRUB]`.

### 27 Dec: regression, five checks that failed by the test

- `mp_rb_firstwait` split now and then (NETSYNC from frame 602, "cannot re-simulate from frame 598: no undo record"): the test aid `PSPRECOMP_ROLLBACK_TEST_RESTART` stopped
  tracking while a guess was still open. A real KO cannot (no guesses near HP 0, `dissidia_tagteam_rb_finish_near`); the aid now stops guessing 20 frames before.
- `mp_rb_loadresim_tt` had nothing to correct when A guessed B's pad right: `PSPRECOMP_TTRB_MISPREDICT=601` on A, as `mp_rb_loadresim_l30`.
- `no_memory_growth`: the one ~30 MB step of a fight near the end of a short run read as 57-93 MB/min. The largest rise is replaced by the median one (`without_step`); a made-up
  40 MB/min leak still reads 40, with a step on top too.
- `mp_rb_ts_lead` ran eight copies at once, too many for a 6 GB card next to other checks: two matches at a time.
- `tagteam_test.py --remote` called a desync on the desktop "without a real difference (timing)" and its rerun wrote over the logs: desyncs count now, the first run is kept in `<check>.desktop`.
- Single-player checks of the same run: `sp_parked_draw` counts vertex uploads (the draw total moves with the stage), `sp_brkstop_dead` plays three fights at once, `sp_vk_join` runs without
  the dust that moves on in the pause, `sp_ring_wrap` / `sp_ffa_finpose` / `sp_mgrheap_room` / `sp_chase_noslow` read today's log lines. `getenv_hot` found a real one:
  the frame generation quality was read from the environment every frame; it is kept now, as the engine choice next to it.

### 29 Dec: free-for-all split, two values the recompiled game left undefined
- **Division by zero** (`status+0x28` bit 2, from the frame a fighter fell with max HP 0): `FUN_08842F48` computes hp * 100 / max HP. The PSP gives a fixed result for a zero divisor;
  the emitted code skipped the division, so LO / HI kept the last product, which differs after a rollback. `psp-emitter` (`MipsOp::Div` / `Divu`) now gives PPSSPP's results
  (Div: LO = 1 or -1 by the dividend's sign, Divu: LO = 0xFFFF or 0xFFFFFFFF; HI = the dividend). Test: `division_by_zero_matches_ppsspp`. Needs regenerated code, and there is no
  opt-out: a build with old generated code splits from a new one.
- **Floor query over a gap** (`extraN.brain`, brain +0x73D): `FUN_08A95CC4` takes that flag from the query's result struct also when nothing was hit, so it stored stack leftovers. It
  happened in ordinary rollback, with no resync before it (frames 623, 823, 895 of three runs). `floorq_hook` clears the struct for every caller now. Check: `mp_rb_floorq_brain`.
- With both fixes: two pairs with one late resync (about 2,400 frames each) and `mp_rb_floorq_brain` had 0 mismatches. With the division fix alone, one of the four late-resync
  pairs of the second batch still showed the brain split.
- **A repair rewound over state it does not put back.** `ttser::all` left lists of the tag code out because "no rollback crosses their barrier". That holds for a guess
  (`dissidia_tagteam_rb_unsettled`), not for a sync repair: it rewinds 50 to 100 frames and was refused only over a file load. An assist's release reads no file. A repair from
  frame 999 that was applied after the release at 1050 brought the assist back in memory but not in `g_xas`; a second one was made and the first stayed for good. The copies then
  parted at 1050 to 1273 on fields that look unrelated (`extra1.brain`, `fighter0.pos.x`, `extra2.part1`): 5 of 8 pairs with a repair every 100 frames. Two changes:
  - `xas_save` saves the whole assist list, with its files, manager copies and claimed graphics entries (`PSPRECOMP_ROLLBACK_XAS_SET_OLD=1`: as before; check `mp_rb_resync_xas`);
  - `dissidia_tagteam_rb_unsaved_sig` covers every list that is still not saved, and a repair is dropped (and asked for again) when that value changed after its frame
    (`PSPRECOMP_ROLLBACK_RS_UNSAVED_OLD=1`). **New host state that `ttser::all` does not save belongs in that function.**
  Rules that kept the character file heap and the graphics table whole in a repair looked like fixes first. With the cause gone they never acted (0 of 93 repairs) and were not kept.
- How it was found: not from the word that differed, but from the two logs side by side. The repaired copy had two more sound banks in use and one more held actor.
- **`emitters` and `battle_clock` splits after a repair (30 Dec): the effect system has two pools and a repair kept only one.** The handles (`*0x09B4D434`) were left as this copy's
  own, the play records (`*0x089D6D58`: 0x50 bytes each, then the free stack, then its count) were not. The stack's words are pointers, which a repair never patches; the count
  is a plain word and was taken from the host. A record was then handed out twice or never again, an effect ended at another time, and with it the projectile that lives while it
  plays: first `emitters`, then another attack choice, other hits, at last the slow motion and the battle clock. `rs_apply` leaves that pool whole now
  (`dissidia_fxpool_records`; `PSPRECOMP_ROLLBACK_RS_FXREC_OLD=1`: as before; check `mp_rb_resync_fxheap`). **A pool whose free list is made of pointers must be left whole, count included.**
- How it was found: a repair of two copies that agree must replay exactly what was played. `PSPRECOMP_ROLLBACK_RS_PARTLOG=1` logs the first replayed frames that differ from the live ones
  (frames that were played with a wrong guess of the other player's input are skipped), and `PSPRECOMP_ROLLBACK_RS_BISECT=1` replays with halves of the patched words until the
  guilty ones are left (here one word, `0B83DA00` FB -> FD). Use them with `PSPRECOMP_ROLLBACK_TEST_RS_EVERY=70`. With the fix: 20 pairs, 5 to 15 repairs each, no difference.
- **A knocked-out player's copy fell behind for good, and no repair could reach it (30 Dec).** Nobody waits for the input of a player who is out of the match, so every hitch of that copy
  added to its lag: 60 to 160 frames in four tag battles at real speed. The host keeps 96 undo records, so up to 12 of 20 repairs were refused ("no record that far back"), and
  `rbt_time_sync` slowed the fight for everyone meanwhile. `catch_up` (tagteam_net.cpp) plays 11 to 17 ms sooner per frame from 12 frames behind until within 2. Four tag battles with it: 47
  repairs, none refused, 0 mismatched. `PSPRECOMP_TTLOCK_CATCHUP_OLD=1`: off. Check `mp_rb_out_catchup`. **Test repairs in tag battles with `MP_BATTLE_FF=1`:** fast-forward drives only
  the copy at 30 fps, which then runs 231 frames ahead and refuses everything, so such a run proves nothing about repairs.
- `[NETDUMPX]` also dumps the damage handler and, at 0x340, the status block (`block=D000`).

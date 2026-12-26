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

One run = two copies of the game on this host (LAN mode, own UDP span and debug ports per slot, `--jobs N` pairs in parallel), walked through the real
menus into an Online Lobby 1-on-1 (Lightning vs Lightning, about 3 minutes), then `--secs` of random pads. The test lag starts when the fight is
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
| fault | `fault_corrupt_300`, `_20_load`, `fault_corrupt_pad_300`, `_lag` | forced desync (`ROLLBACK_CORRUPT[_PAD]`, also during the fight-start loads): must be detected and repaired by a resync |
| fault | `fault_loss_burst`, `fault_stall5`, `fault_peer_leaves`, `fault_fps_mix_30v120`, `fault_rb_off_one` | 100 % loss bursts, copy B SIGSTOPped for 5 s, B killed mid-fight, 30 vs 120 fps, `ROLLBACK=0` on one side only |
| modes | `mode_rb0_0/100` | 1-on-1 `ROLLBACK=0` baselines |
| modes | `tag2_rb_*`, `tag2_rb0_*` | tag team 2 vs 2 with two humans through `mp_diverge.py` (line-up / banter / NETSYNC / result compare; KOs and call-ins come from its KO list), rollback on and off |
| modes | `ffa_rb_0`, `ffa_rb_100`, `ffa_rb0_100` | (11 Dec) the online free-for-all, two humans and CPU teams through `mp_diverge.py --mode ffa`, rollback on (SIMLAG 0 / 100,20,1) and the lock-step baseline; `ffa_rb_100` is in the exit gate (10 runs) |
| gate | `gate_det_30 / 30v120 / 30v1000 / chords`, `gate_net100`, `gate_net250` | the exit-gate runs: 180 s each, 10 / 10 / 10 / 10 / 20 / 10 repeats by default |

Checks per run (all must hold; the name is what `failing checks` lists):

- `copies_alive`, `no_crash` (SIGSEGV / abort / 0xCDCDCDCD ...), `no_cloud_sync`, `no_drawsync_timeout` (DrawSync timeout, GE command limit), `rollback_active`, `checks_ran`.
- `no_divergence` / `repaired_in_time` / `agree_at_end`: a differing state check (`check at frame N differs`) must be followed by an agreeing one on the same copy within 10 s; none may stay open; fault scenarios additionally need `fault_detected`.
- `resim_exact` (determinism): no `VERIFY` line; `forced_rollbacks_ran`: enough forced rollbacks happened.
- `no_stall`: at most 1.5 s between two agreeing checks (every 10 frames), outside injected fault windows; `fps`: lowest 5 s sample >= 93 % of the setting (copies <= 60 fps).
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
The exactness check is the existing `VERIFY` line (the 66 hashed values); when the full-state hash lands in `rollback.cpp` and prints through the same
`[ROLLBACK] VERIFY:` line, nothing changes here. Not judged by the gate: BGM continuity and flashing (need eyes / ears), re-sim p99 per rollback, the Deck's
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

`rollback_suite.py`'s walk does not reach the battle at the moment ("no [NETLINK] linked with"); use `mp_fast.py` directly:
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
  - `PSPRECOMP_ROLLBACK_STARTDIFF=2` with a read-marking build (`[RDLEAK]`; `recomp.h` `psp_rmark` / `psp_rwmark` into a per-word map,
    `psp_rmap_set`, `runtime/src/psp_memory.cpp`; diagnostic tree `~/dissidia/work_rmap` with a patched `output/include/recomp.h`, the emitter does
    not emit the marks): the words a replayed pass READ before writing them whose bytes differed from its first pass's start. `PSPRECOMP_RWATCH=lo-hi,...`
    records a short backtrace for every read of a watched range (`[RWATCH]`, resolve with `addr2line -f -e psprecomp_runtime`; source lines need a build with `-DPSPRECOMP_DEBUG_INFO=ON`).
    Results (rd0 / rw0 / rw1, forced FFA): (1) the sound pool's free list (`0999D954`, `0999DF68`, `09B4CF9C`, class FS/T: the live sound task frees
    nodes, never undone) and the fighter's sound handle `+0xCF4` (DC/T); (2) the camera matrices `08C10EB0..`, `08C11500..`, `0BD17Bxx` (P/R, from the
    second replayed pass on: the replayed pass's camera update ran with our hooks' real-time state), read mostly by `FUN_08940ccc` (callers
    0x088A60B8..0x088A61E0, the 3D sound next to the sound task), `FUN_0885e860` via `FUN_08866ba8`, `FUN_0886aed0` <- `FUN_088317cc` <- `FUN_088419ec`,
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
- **Memory, item 12 (continued).** With the malloc fix the in-fight growth is the rollback shadow's first touch (128 MB calloc, freed at the KO; soak5),
  but the 30-minute soaks still rise ~3 MB/min outside malloc (rematch3: anon 332 -> 375 MB in 12 min with malloc in use / held free flat).
  rematch4 (`smaps_sampler.py`): ~30 MB in 10.7 min per copy, most of it in anonymous mappings that grow by gigabytes of address space (2.5 -> 8.2 GB in
  4 min, then new ones) with ~2 MB resident per GB; malloc's mmapped total is flat, so they are mapped directly, most likely by the NVIDIA driver.
  rematch5 samples the driver's per-process GPU memory (`rbqa1211/scripts/gpumem_sampler.sh`) to see whether it is a GL object leak.
  rematch5 (30 min, build 808b922c, host GTX 1660): per process GPU memory 522 -> 652 MiB (~5 MiB/min), address space 6 -> 55 GB, resident
  424 -> 577 MB; threads stay at 10-11. So GL / the driver keeps allocating. Not the GPU vertex cache: it is keyed by the decode cache's entries,
  which are capped at 64 MB (cleared together, `ge_decode_cache_generation`), and the soak's decode cache reached only 18 MB. `PSPRECOMP_GL_STATS=1`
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
57 mismatched frames, the Pixel's symptom). It needs both copies above 30 fps: in a tag battle one 30 fps player runs everyone at 30 (the mixed-rate rule is 1-on-1
only), so with A at 30 the first version never had 30 Hz logic on. `mp_rb_resync_camshown` PASS, with `PSPRECOMP_ROLLBACK_RS_CAMSHOWN_OLD=1` FAIL (B's own byte
patched 1 -> 0).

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

**Check.** `sp_chase_real` (baseline single-player list): ffa4 at 120 fps, the CPUs' own chases. Fix: 4 chases, 8 `[CHASE] start` lines, 178 of 7444 out-of-chase rows slowed (all at the chase's hit states 4/5/7, where another slow channel, the blow's hit stop, is down). Opt-out: 0 `[CHASE] start` lines for 3 chases, no compensation. The check allows up to 5 % slowed rows.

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
without a chase. Log `[CHASESTEAL] ... refused`. Battle state only. Opt-out `PSPRECOMP_TAGTEAM_CHASESTEAL_OLD=1`. Two chases at once (a second controller) is a GitHub issue.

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

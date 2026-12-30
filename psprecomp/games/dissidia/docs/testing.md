# Automated battle tests (no menus, no display)

`tools/battle_test.py` boots the game headless (its own Xvfb display, real GPU if the box has one), gets to a
Quick Battle (Squall vs a CPU fighter), plays a scripted pad input or starts moves directly, and quits.

## First check of every run: does the game show itself?

`sp_boot_menu` (`tagteam_test.py --only sp_boot_menu`, ~40 s) runs before all others in every `tagteam_test.py` run; when it fails nothing else starts. It walks title, save load, main menu, Battle Mode, Mode Select
and Battle Lobby, plays a short fight, and looks at the pictures: none black or flat, each menu screen different, no drawing list out of empty memory. `--env PSPRECOMP_TEST_NODRAW_LISTS=1` fails it. Reason: on 27 Dec
a build that drew nothing passed every check that reads only the log and went to the devices. Any other check also fails when its run logs `[GE] a list ran into empty memory` ten times. `TT_NO_GATE=1` skips the first check.

## Pick the fastest harness first (rule for every session and agent)

Always use the fastest harness that can test the thing at hand; never walk menus unless the menus themselves are under test.

| Need | Fastest harness | Time to the fight |
|---|---|---|
| Any offline fight (1v1, 2v2, 3v3, FFA 4, any fighters / stage / rules / CPU strength) | `tools/fast_start.py MODE ...` ("Fast start" below); in Python `battle_test.Game` (fast start by default) | ~7 s |
| Watch mode (Communications > Watch) | `tools/watch_test.py --work W RECORDING.dspcrec` (local spectator server; the start menu opens on the list and picks the match by itself, `PSPRECOMP_TEST_FAST_WATCH`; [watch-mode.md](watch-mode.md)); `--compare` = the whole match against its source, tick by tick; `--live` = joined while it runs | ~40 s; the match's length |
| A Battle Replay save played to its end | `tools/replay_convert.py --work W SAVE_FOLDER --out DIR` ([battle-replay.md](battle-replay.md)) | ~7 s, a 3-minute fight in ~40 s |
| Tag-team regression | `tools/tagteam_test.py --baseline --no-xdev` (fast start for the single-player cases); `--extended` adds the release-only single-player checks (`EXTENDED`, table below) | - |
| Full regression (before every release / big merge) | `tools/full_regression.sh --work W [--shaders] [--release]` (`--release` = the tag-team step also runs the extended checks): pipeline build, every cmake target + ctest, the tag-team regression, `rollback_suite.py --set all`, a GPU battle smoke, the PPSSPP compat check; one summary (`--skip`, `--rollback-set smoke` for a shorter run) | ~1-1.5 h |
| Menu glows cost no new sprites and stay under windows (offline Free-for-all players screen, 1920x1080) | `tagteam_test.py --only sp_menu_glow` (fails with `PSPRECOMP_MENUGLOW_OLD=1`); pictures at one pulse phase: `sps_menus.py OUT --work W --mode ffa --shots --env PSPRECOMP_TEST_GLOW_PHASE=0.25` | ~2 min |
| An ISO patch mod (Emendatus): import, an offline 1v1, an online 1v1 with rollback, an online 2v2, an online free-for-all with rollback at 100 ms of lag | `tagteam_test.py --only sp_emendatus,mp_emendatus_1v1,mp_emendatus_2v2,mp_emendatus_ffa_rb` (in `--baseline`; newest `Emendatus*.xdelta` in `~/dissidia/xdelta` or `PSPRECOMP_TEST_XDELTA_DIR`, SKIPPED without one; see xdelta-mods.md) | ~8 min |
| Same fight on the Steam Deck / an Android device | `tools/deck_battle.py`, `tools/android_battle.py` (fast-start env sent to the device) | ~7 s + device boot |
| Several matches in one process, each forfeited, with other fighters each time: no failed effect allocation, no refused distance stand-in, frame cost per match | `tools/match_cycle_test.py --work W --out O --mods M --pairs 24:28,22:1,26:15` (`PSPRECOMP_TEST_FB_PAIRS`; NT mods show it best) | ~25 s per match |
| Two or more copies online (lock-step, netsync, desync checks) | `tools/mp_fast.py` ("Fast online start" below): `mp_fast.py --work W --mode team2\|team3\|ffa\|plain [--n 3\|4]`; `mp_diverge.py` / `mp_test.py` / `tagteam_test.py` online cases use it by default (`--walk old` / `MP_WALK=walk` = the old recorded walk from the title). The 1v1 Online Lobby pad link: the rollback session's event-driven lobby step (`lobby_step.py`, not in tools/ yet) | ~50 s for 2 copies (the old walk: ~140 s), 3-4 copies ~110-140 s; `--net pro` = through a pro adhoc server (PPSSPP-compatible transport, multiplayer.md "PPSSPP compatible mode") |
| The online tag team menus themselves (host Game Type screen, room list column, free-for-all seat card) | `tools/mp_menus.py --work W --mode team2\|team3\|tagduel\|ffa [--battle] [--same-party] [--menus]` (event-driven presses, screenshots of every screen; tag-team.md "Online menu flow") | ~80 s with `--battle`, `--menus` +~4 min |
| PPSSPP compatible mode still stays in sync with a real PPSSPP (in `full_regression.sh`, step `ppsspp`) | `tools/ppsspp_compat_test.py --work W` (starts mutter + PPSSPP itself; `--pp-trace` = first differing frame; `--env PSPRECOMP_PRO_NATIVE_OLD=1` makes it fail) | ~6 min, a second try after a sync failure |
| This game vs a REAL PPSSPP (Group Battle 1v1, pro mode, Extras off) | `tools/ppsspp_vs.py nav\|run\|look` + `ppsspp_trace.py trace\|cmp` + `ppsspp_run.sh` (headless mutter + scratch PPSSPP, multiplayer.md "Real PPSSPP vs this game") | ~3 min after PPSSPP is on the Group Battle screen (PPSSPP boot + nav ~3 min) |
| Retail-mode VFPU arithmetic x86-64 vs aarch64 (RP6) | `tests/vfpu_retail/run.sh [iters]` (host + SSE model check); `ARM=1 ADB_SERIAL=<rp6> tests/vfpu_retail/run.sh 100000` also builds with the NDK, runs on the RP6 in /data/local/tmp (claims file first) and diffs the per-op hashes | ~3 min |
| Spectator publisher (what an online match sends to the spectator site) | `tools/spectate_sink.py` (validating local server) + `mp_fast.py ... --env 'PSPRECOMP_SPECTATE_SERVER=127.0.0.1:PORT'`, see spectator.md | one fast online start |
| Controllers: identities (Ally, Xbox, Steam virtual + real), remapping, Steam Input duplicates | `tools/controller_test.py ident\|flow\|steam\|remap\|remapkeys` with uinput fake pads (`tools/fake_pad.py`); see controllers.md | ~15-60 s per scenario |
| Frame generation: input delay from a key press to the first present that shows it (first changed, first real frame; median / p95 per mode) | `tools/fg_delay.py --work W --mako M [--settings off@60 fill@120/7:1 ...] [--presses 100] [--proof 50]`. Decide from the differences at the fixed shares 0.01 and 0.03 it prints last: its own "first changed" threshold follows each boot's idle noise and moved one setting by 50 ms (XTEST key to fg_check's X server, the screen read every ~1 ms, `[PRESENT_T]` times; `--proof` sends every second press late and the medians must differ by that much) | ~5 s a press, ~1.4 h for the default nine settings |
| Ray-traced stage lights: before / after pictures from the same camera and frame rates | `tools/stage_lights_ab.py --work W --out O --stages 9,16 --lights NEW.txt [--before OLD.txt] [--fps] [--views FILE]` (needs a GPU with ray query; the fighters stand still, only `stage_lights.txt` changes; `home <m> <x> <z> <y>` in a test script puts them at a height, for stages with floors at several levels) | ~1 min per stage |
| Button prompts: which button or key is named for a layout, dialog hints, symbols stored as halves | ctest `prompts` (`runtime/tests/test_prompts.cpp`); in the game `PSPRECOMP_BUTTON_PROMPTS=<style>` with `PSPRECOMP_PROMPTS_LOG=1` | < 1 s |
| Close-up renders of a fighter's face / hair / body parts in game (model ports, NT models, mods; before / after pictures) | `tools/part_shots.py --work W --out D --char <id> [--mods M] [--views face,face_3q,...] --full --png` (plain 1v1, CPU AI off, `home`, then the debug camera aimed in world space: `DCAM LOOK` + zoom, same views every run; `calib` view to set `--height` / `--root` for another fighter; view heights and distances scale with `--height`, so pass each fighter's own (Garland ~2.3, Onion Knight ~1.1: 1.09 x the retail rig's head-to-feet span) or the upper view lands inside a big one) | ~25 s |
| Menus / lobby / setup screens themselves | the replay walks in `tests/replays/*_walk.txt`, `battle_test.py --menu-walk` | ~100 s |
| A fighter runs in fast forward / slow motion outside a chase (who set its actor clock), or what a move / summon does to the clocks | `tools/clock_trace.py MODE --work W --out O [--runs N<=4] [--seconds S] [--fps F] [--env K=V]` (13 Dec): CPU battles in parallel with every retail clock writer traced (`PSPRECOMP_TAGTEAM_CLKLOG=1`), then a report per run: chases / reversals / ends, channel writes by (channel, caller, value), channels left off 1.0, `[CLKWATCH]` reports; `--report LOG...` reads existing logs (also a user's: `[CLKWATCH]` is always on). Clock model in rollback-qa.md "F20" | ~7 s + S |
| A menu press that must be held (a slow Cross, a long hold) | `tools/menu_shots.py start OUT --nav down,cross@700,...` (`key@MS` = held MS ms, a screenshot after each key; 13 Dec) | menu walk |
| A dialog of ours closed by a slow Cross must not press the retail screen below (offline FFA then 2v2 skipped the CPU team setup screen) | `tagteam_test.py --only sp_dlg_swallow` (in `--baseline`; runtime self-test `PSPRECOMP_TAGTEAM_TEST_DLGSWALLOW=1` through the real pad filter; `--env PSPRECOMP_TAGTEAM_DLGSWALLOW_OLD=1` fails it) | ~12 s |
| A second pair's chase start must not take the one chase controller from a running chase (desktop 2v2: the human's chase cut off by the CPUs' chase) (with `PSPRECOMP_TAGTEAM_CHASE2_OLD=1`, the behaviour before issue #227; the check sets it) | `tagteam_test.py --only sp_chase_steal` (in `--baseline`; `FORCECHASE` + `FORCECHAIN`, CPUs fighting; `--env PSPRECOMP_TAGTEAM_CHASESTEAL_OLD=1` fails it) | ~42 s |
| A KO swap between two fighters of the same character keeps both motion tables (else wrong animations or a hang) | `tagteam_test.py --only sp_swap_tracks` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_SWAPSHIFT_OLD=1` fails it) | ~40 s |
| Two pairs play a full chase at the same time, each on its own controller (issue #227) | `tagteam_test.py --only sp_chase_two` (in `--baseline`; three CPU fights with `FORCECHASE_AT` + `FORCECHAIN` lists; `--env PSPRECOMP_TAGTEAM_CHASE2_OLD=1` fails it) | 1-2 min (more on a busy machine) |
| Two chases at once: each chaser at its own chase's slow motion, nobody else slowed (30, 120 and 1000 fps) | `tagteam_test.py --only sp_chase_two_slow --jobs 2` (`--env PSPRECOMP_TAGTEAM_CHASE2_OLD=1` fails it) | 1-3 min |
| Two chases at once: each viewer sees its own chase's camera, a viewer outside both keeps the normal one | `tagteam_test.py --only sp_chase_two_cam --jobs 2` (`[CHASE2CAM]`; the same opt-out fails it) | 1-3 min |
| A knocked-out viewer sees the watched fighter's own chase shot | `tagteam_test.py --only sp_chase_two_watch` (`[SPECCHASE]`; `--env PSPRECOMP_TAGTEAM_SPECCHASE_OLD=1` fails it) | 1 min |
| Something happens during one of two chases (both stay independent) | `tagteam_test.py --only sp_chase_two_ko,sp_chase_two_hit,sp_chase_two_exburst,sp_chase_two_assist,sp_chase_two_break,sp_chase_two_pull,sp_chase_two_tagin --jobs 2` (`PSPRECOMP_TAGTEAM_CHASE2_EVENT=<ko\|hit\|exburst\|assist\|pull\|break\|perturb>:<chase 0/1>:<frames after its start>`, log `[CHASE2EV]`) | 1-3 min each |
| Three chases at once (all six fighters) in 3v3 and six-player Free-for-all, two in four-player Free-for-all; no start refused; three slow motions at once | `tagteam_test.py --only sp_chase_two_3v3,sp_chase_two_ffa6,sp_chase_two_ffa,sp_chase_three_slow --jobs 2` | 1-3 min each |
| Several chases online (lock-step): copies agree; the desync check has the field `chase`; each person sees only their own chase's prompt, also on an extra; a 1v1 chase is as before (`PSPRECOMP_FORCECHASE_1V1=<s>` starts one every <s> seconds in an online 1v1 with rollback; random pads never open one) | `tagteam_test.py --only mp_chase_two_lan,mp_chase_two_ffa,mp_chase_two_sig,mp_chase_two_prompt,mp_1v1_chase_same --jobs 1` | 2-4 min each |
| Several chases with rollback: forced re-simulation; a changed controller word is repaired | `tagteam_test.py --only mp_rb_chase_two,mp_rb_chase_two_ffa,mp_rb_chase_three,mp_rb_chase_two_repair --jobs 1` | 2-3 min each |
| A forced battle that must not end by a knockout | `PSPRECOMP_TAGTEAM_TEST_HEAL=1`: every living fighter's damage goes back to 0 each frame; `=2`: the starting fighters also have 30000 HP (one hit can take a whole bar) until 18 s, `=3`: all fight long; with `DEBUG_LOWHP=<s>` until that second. A check that waits for a certain fall or a real hit needs this, or `KOLIST`: left to chance it fails now and then | - |
| The always-on stuck-clock detector reports a clock left off 1.0 with its channels and writer | `tagteam_test.py --only sp_clkwatch` (in `--baseline`; `TEST_CLKSTICK=8`; `--env PSPRECOMP_TAGTEAM_CLKWATCH_OFF=1` fails it) | ~14 s |
| Every host test script at once (38; no game run) | `PSPRECOMP_OUTPUT_DIR=W/output PSPRECOMP_DISC0=W/disc0` in the environment, then each `tests/run_*_test.sh`. Three need arguments (`fps_parity`, `winutf8`, `ability_merge`: see their first lines). When `roster.cpp` calls something new in the module, add it to `tests/roster_stubs.cpp` | ~1 min |
| File callbacks, read ahead, depth of the sound queue, the native copy / fill / chunk search, the copy of guest memory | ctest `callback_tests`, `readahead_tests`, `audio_depth_tests`; `tests/run_native_fns_test.sh` (needs the generated `recomp.h`), `tests/run_guest_copy_test.sh`. In the game: the switches in loading.md | seconds |
| Costume skins without the game: import and rows; the disc's travel and hit bones in a model; sending and the host's decision (losses, a player who leaves, damaged data) | `tests/run_skins_test.sh`, `tests/run_skin_model_test.sh`, `tests/run_skin_net_test.sh` | - |
| NT scenes of an online match without the game: the share file, who provides, the host's decision | `tests/run_scene_net_test.sh` | - |
| A picture-only change (raised surfaces, gear teeth, grass, camera fade) stays out of the fight | `MP_LOBBY_STAGE=<stage> RBQA_ENV_B='<it switched off>' tools/rollback_suite.py run --only tag2_rb_100`: `[NETSYNC] ... mismatched 0` on both copies. `[HOMING]` distances may differ a little: they are logged on the guessed pass. `PSPRECOMP_NETSYNC_WIDE=1` differs in `extra0/1.lockblk` from frame 164 also with equal settings (open), so run it against that control | ~2 min |
| The teeth of the castle's gears: count, height, which way they face | `tests/run_gear_teeth_test.sh` | - |
| Finer stage models: a closed model stays closed, the game's points and borders are kept, limits on growth and triangles, heights on stairs, matrices, planks follow the rail, a ring on a disc stays round, relief stays closed, built poles and crescents (round, as high, closed, the picture's own part) | `tests/run_stage_models_test.sh` (in game: `MX 0` / `MX 1` as below) | - |
| Round corners: nothing outside the model's walls, no gaps between draws, inner corners, things that stick into each other, light, matrices; which draw has which mesh and when | `tests/run_stone_corners_test.sh`, `tests/run_stage_meshes_test.sh` (in game: debug socket `MX 0`, `MX 1`, `MX 2` = the model's own shapes, the new ones, moved points painted green; with `DCAM 1` + `DCAM LOOK` the same view in all three) | - |
| Grass: only on level ground that is green in the picture, none through walls or paving, the same every time, never over the limit | `tests/run_stage_grass_test.sh` (in game: debug socket `GRASS 0` to `GRASS 3`) | - |
| Living stages: a piece of a broken floor is kept once, stays and fades; a hit the rollback takes back leaves no piece, dust or ring; limits | `ctest -R livefx` (in game: debug socket `MARKS`, `WATER`, `AIR` with `0` to `3`; `PSPRECOMP_LIVE_LOG=1`) | - |
| NT's intro, victory and defeat scenes: motions change places, damaged files, the drawn camera's cuts, the hold's length | `tests/run_nt_scenes_test.sh` (in game: a Battle Replay with an NT fighter ends at its last frame, nt-models.md) | - |
| The Skins page's turning model: pose, damaged models | `tests/run_skin_view_test.sh` | - |
| A skin's hits stay on the disc's bones in a fight | any offline fight with `PSPRECOMP_SKIN_HITS_LOG=1` (largest difference between a hidden bone and the costume's own; formats.md "Hit bones") | - |
| Skins online, a joiner without the pack | `RBQA_ENV='PSPRECOMP_MODS=<mods with skins>;PSPRECOMP_TAGTEAM_TEST_SAVELOOK=5' RBQA_ENV_B='PSPRECOMP_MODS=<empty folder>;PSPRECOMP_TAGTEAM_TEST_SAVELOOK=1' tools/rollback_suite.py run --only net_100` (also `tag2_rb_100`, `ffa_rb_100`); the `[SKINS] this match` lines of both logs must be the same. Two copies need two mods folders | - |
| A fight's music plays on, over its loop point, while the settings menu is open | `tagteam_test.py --only sp_pause_music` (in `--baseline`; `--env PSPRECOMP_PAUSE_MUSIC_OLD=1` fails it) | ~55 s |
| Logs from a running game (also a phone user adb cannot read) | `tools/pull_log.py HOST` (the game's debug socket, TCP 9999) | - |
| A fallen CPU slot fighter's pending park (4 s, held back by the human's lock) must not fire on the tag-in rebuilt into the body (issue #206: invisible enemy, FFA never ends) | `tagteam_test.py --only sp_ffa_park_callin` (in `--baseline`; `fast_start ffa4`, `KOLIST=cpu:6` + `KOLIST_NAT=1` + `CALLIN_DELAY=6` + `TEST_PARKHOLD=12`, 1000 and 30 fps; `--env PSPRECOMP_TAGTEAM_PARKCANCEL_OLD=1` makes it fail) | ~1-4 min (2 runs in parallel) |
| The game must not hang on the way into a fight when an add-on (DLC) file loads slowly: the music start took the loader while the file's callback was still running, then `sceIoClose(-1)` for ever (seen on the RP6, 25 Dec). Online: a busy word put back by a rollback does not hold a start up (`PSPRECOMP_LOADER_STALE_OLD=1` fails it: 5 s freeze of both players, 26 Dec) | `tests/run_loader_guard_test.sh`; in the game: `fast_start.py 1v1 --env PSPRECOMP_MODS=<folder with the DLC mod> --env PSPRECOMP_TEST_NPDRM_DELAY_MS=80` reaches the fight; `--env PSPRECOMP_LOADER_GUARD_OLD=1` makes it hang | 1 s; ~20 s |
| The last fighter standing is an extra: he is the winner of the finish (camera, victory pose, VICTORY / DEFEATED, result rows per side), and no "level 1 -> 100" between two characters is shown | `tagteam_test.py --only sp_ffa_finwinner` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_FINWINNER_OLD=1` or `PSPRECOMP_TAGTEAM_RESLEVEL_OLD=1` = FAIL) |
| A player who lost early still sees a fighter in the DEFEATED pose at the end of a free-for-all (was a grey screen) | `tagteam_test.py --only sp_ffa_finpose`; `--env PSPRECOMP_TAGTEAM_FINPOSE_OLD=1` must fail |
| The word BREAK does not stay on the panel after a broken enemy is KO'd and the next one comes in | `tagteam_test.py --only sp_brkword_ko`; `--env PSPRECOMP_TAGTEAM_PANELBREAK_STUCK_OLD=1` must fail | 1 min |
| Bars over team mates (blue), and a raised weapon does not lift a bar | `tagteam_test.py --only sp_overhead_choice`; `--env PSPRECOMP_TAGTEAM_OHALLY_OLD=1` and `PSPRECOMP_TAGTEAM_TOPWEAPON_OLD=1` must fail | 1 min |
| Team 2 vs 2 with 3 players against 2: two of each team start, the fifth waits and comes in, another mode's FIGHTERS value is not used | `tagteam_test.py --only mp_team2_bench` (5 copies, run it alone); `PSPRECOMP_TAGTEAM_PRESETBENCH_OLD=1`, `_STAGESHARE_OLD=1` and `_FPPMODE_OLD=1` must each fail; then the match is ended with only one slot fighter's team standing: no copy goes on to another round (`PSPRECOMP_TAGTEAM_FINFLIP_OLD=1` must fail) and "You" is the own seat's row (`_FFARES_FID_OLD=1` fails it in `mp_teams12` / `mp_cpu_lineup` when a side's two extras come in another order) | ~3 min |
| Third picks come in with the job of their own player, also when two players bring the same character | `tagteam_test.py --only mp_fighters_pp`; `--env PSPRECOMP_TAGTEAM_DUPJOB_OLD=1` must fail | ~5 min |
| Two free-for-alls in a row on three copies: the same fighters in the slots of match 2 on every copy (copy B frees last match's files late), and every copy leaves match 1 through the result screen, none goes on to a "round 2" | `tagteam_test.py --only mp_ffa_leftnew` (~8 min; `--env PSPRECOMP_TAGTEAM_LEFTNEW_OLD=1` or `PSPRECOMP_TAGTEAM_FINBOOK_OLD=1` = FAIL) |
| Quick presses on our FFA result screen, while retail's hidden scene still counts, are enough to leave it, and the screen does not come back when the players screen is left | `tagteam_test.py --only mp_ffa_tallyback` (~3 min; `--env PSPRECOMP_TAGTEAM_RESBACK_OLD=1` or `PSPRECOMP_TAGTEAM_RESPRESS_OLD=1` = FAIL) |
| Locked on a body at the park spot while no enemy stands: the lock is released, never moves to the EX core by itself, and takes the next tag-in | `tagteam_test.py --only sp_ffa_lockpark` (in `--baseline`; `TESTLOCKBODY=<s>` puts the lock there; `--env PSPRECOMP_TAGTEAM_LOCKCORE_OLD=1` = FAIL) |
| Cross on our result tally: the retail Tournament screen under it stays covered ("Waiting for the other players") until it is gone | `tagteam_test.py --only mp_teams_result` (`--env PSPRECOMP_TAGTEAM_RESCOVER_OLD=1` = FAIL) |
| Pause > Forfeit while a fallen CPU slot fighter waits for his tag-in must end the Free-for-all (`[FFAFORFEIT]`; was a hang) | `tagteam_test.py --only sp_ffa_forfeit_held` (in `--baseline`; `ffa_banter_test.py` + `KOLIST=cpu:15` + `KOLIST_NAT=1`; `--env PSPRECOMP_TAGTEAM_FFAFORFEIT_OLD=1` makes it fail) | ~1-2 min |
| The same forfeit with the CPU fallen to a real hit (HP 0, 21 Dec: `sp_battle_reset` hung when a natural KO came before the forfeit) | `tagteam_test.py --only sp_ffa_forfeit_hp0` (~60 s; `--env PSPRECOMP_TAGTEAM_FORFEITMID_OLD=1` fails it) |
| A Free-for-all of six (2 v 2 v 2 on our own team model: six fighters, fids 0..5, hits only between teams; #232 phase 2) | `tagteam_test.py --only sp_ffa6_teams` (in `--baseline`; `PSPRECOMP_TAGTEAM_FFA=6` + `PSPRECOMP_TAGTEAM_TEAMS=0,0,1,1,2,2`; `--env PSPRECOMP_TAGTEAM_OWNTEAMS_OLD=1` fails it). Online: `mp_menus.py --mode ffa --battle --n 2 --cpus 3 --ffa-teams 6 --env PSPRECOMP_TAGTEAM_LOBBY_TEAMS=0,1,0,1,2,2` | ~2 min |
| The Teams result screen (teammates share a place, the heading names the team, six rows clear of the banner; #232) | `tagteam_test.py --only mp_teams_result` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TEAMRES_OLD=1` fails it) |
| Rotation: more seats than fighters on the stage (3 humans + 3 CPU rows on a stage of 4; the team's waiting seat comes in when one of its fighters falls; #232 phase 3) | `tagteam_test.py --only mp_rotate_teams` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ROTATE_OLD=1` fails it) |
| Rotation with more humans than the stage (4 humans with a tag-in each, A B A B, stage of 3, AI-driven by `TEST_HUMANAI`; the waiting player comes in, a fallen player with a fighter left goes to the end of the line and comes back, result rows per player) | `tagteam_test.py --only mp_rotate_humans` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ROTBACK_OLD=1`, `ROTSELF_OLD=1` or `ROTPLAYERBIT_OLD=1` fails it) |
| A waiting player on his way into a slot keeps his team in the match (4 players A B A B, stage of 3, no tag-ins; a slot fighter of the pair is out, then the other team's only fighter on the stage falls) | `tagteam_test.py --only mp_rotate_pending` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ROTPEND_OLD=1` or `ROTKEEP_OLD=1` fails it) |
| A resync with the fighters' models at other addresses on the host (loads that finish in another order) leaves those model blocks alone | `tagteam_test.py --only mp_rb_resync_models` (`--env PSPRECOMP_ROLLBACK_RS_MODELBLK_OLD=1` fails it: a freeze at the first resync) |
| Copies whose fighter models have other bones (NT models on one side only) stay equal, and a resync keeps each copy's own bone lists | `tagteam_test.py --only mp_rb_resync_bones` (`--env PSPRECOMP_ROLLBACK_RS_BONES_OLD=1` fails it: different from frame 0) |
| A resync that goes back over the release of a knocked-out fighter's assist puts the assist list back too | `tagteam_test.py --only mp_rb_resync_xas` (`--env PSPRECOMP_ROLLBACK_XAS_SET_OLD=1` fails it: split at 1273) |
| The copy of a knocked-out player that fell behind catches up (B stalls 6 s after its KO, real speed) | `tagteam_test.py --only mp_rb_out_catchup` (`--env PSPRECOMP_TTLOCK_CATCHUP_OLD=1` fails it: still 30 frames behind 7 s later) |
| No round 2 when the last KO is a real hit on a slot fighter (1 vs 3: the finish starts before the match is decided) | `tagteam_test.py --only mp_teams_finorder` (in `--baseline`; `PSPRECOMP_TAGTEAM_TEST_HUMANAI=2` = only slot 0 is AI-driven, so an extra lands the last hit; `--env PSPRECOMP_TAGTEAM_FINFLIP_OLD=1` fails it) |
| A slot fighter handed to the AI turns to a standing enemy when his target falls (`KOLIST=foe0:20` = whoever slot 0's fighter is after) | `tagteam_test.py --only mp_ai_slot_target` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_AIMHAND_OLD=1` fails it) |
| Tag-in menu (Teams, slot fighters: SELECT tap = nothing, SELECT + Triangle tags a waiting seat in, an empty place refused, the fighter going out comes back from the line, the strip drawn on the copy that holds SELECT, the entrance (banter) of the one who tags in, the result toasts, the IF KO'D list; #232 phase 4) | `tagteam_test.py --only mp_tag_menu` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TAGMENU_OLD=1`, `TAGMENU_LVL_OLD=1`, `TAGMENU_STRIP_OLD=1`, `TAGMENU_BANTER_OLD=1`, `KOORDER_OLD=1`, `CDRING_OFF=1` or `BENCHGAUGE_OLD=1` fails it; also the cooldown ring on every copy, and the benched fighter's EX / assist gauges when he comes back) |
| Host's tag-in rules (Teams: the KO-only rule reaches every copy through the host's roster, a menu tag is refused for it, the four rule rows in the host's lobby, no desync) | `tagteam_test.py --only mp_tag_rules` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TAGRULEROWS_OLD=1` fails the rows line; `--env PSPRECOMP_TAGTEAM_TAGRULESYNC_OLD=1` fails B / C and NETSYNC) |
| Tag-in TAG TIMING "Neutral only" (a tag-in asked while the fighter is busy waits, then after 4 s is refused with a toast; nobody tags in; no desync; test aid `PSPRECOMP_TAGTEAM_TEST_NOTNEUTRAL=N`) | `tagteam_test.py --only mp_tag_neutral` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TAGMENU_NEUTRAL_OLD=1` fails it) |
| Tag-in menu: a CPU seat takes a player's extra (the extra's stream stops, the AI drives the rebuilt body, it fights the other team; same lines on every copy, NETSYNC 0) | `tagteam_test.py --only mp_tag_cpu_extra` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TAGMENU_CPUXTRA_OLD=1` fails it) |
| The CPU line-up, the job drawer, roster B (16 Dec): 3 humans (A B A) + 3 CPU rows (B A B), jobs through the drawer (the host's Knight refused), low HP, one rematch. The host draws the line-up with the game's rand() each round; every copy's players screen shows the same CPU fighters / tag-ins; CPU seats 3-5 bring them in battle; round 2 has another line-up; rows slide on a team change; NETSYNC 0 | `tagteam_test.py --only mp_cpu_lineup` (in `--baseline`; ~10 min; `--env PSPRECOMP_TAGTEAM_CPUPLAN_OLD=1`, `PSPRECOMP_TAGTEAM_JOBMENU_OLD=1` or `PSPRECOMP_TAGTEAM_ROSTERB_OLD=1` fails it) |
| Team presets (16 Dec): online Team 3 vs 3 runs on the Teams mode with a preset. 4 humans (A B A B); the host fills two CPU rows, one per team; DONE is accepted; every copy builds the same two teams of three (0,1,0,1,0,1); NETSYNC 0 | `tagteam_test.py --only mp_team_preset` (in `--baseline`; ~3 min; `--env PSPRECOMP_TAGTEAM_TEAMSPRESET_OLD=1` fails it, and so does `PSPRECOMP_TAGTEAM_FASTPS_OLD=1`: the host places every member at once and locks the room with no 10 s countdown) |
| Start of a room on a lossy link (27 Dec): 3 copies, the host's second start message is lost three times and no acknowledgement arrives; all three reach the fight | `tagteam_test.py --only mp_room_start_loss` (in `--baseline`; ~2 min; `--env PSPRECOMP_ADHOC_LEAVEHOLD_OLD=1` fails it) |
| Own room (16 Dec): 4 copies in a room the game holds 3 of (`PSPRECOMP_ADHOC_MAXPEERS_TEST=3`), Team 3 vs 3. The host keeps D as an overflow member; at the start D takes the mirrored member's card and its links are shadows. All 4 copies reach the battle with the same six seats, each its own fighter, NETSYNC 0. No copy falls back to its own save for a player's fighter (`--env PSPRECOMP_TAGTEAM_OVFREC_OLD=1` fails it) | `tagteam_test.py --only mp_room_overflow` (also the room screen's page 2 on the host and a member: `--env PSPRECOMP_TAGTEAM_ROOMPAGE_OLD=1` fails those checks) (in `--baseline`; ~3 min; `--env PSPRECOMP_TAGTEAM_OWNROOM_OLD=1` fails it) |
| PTP reopen (16 Dec, 11 copies stuck on "Preparing for online battle..."): a non-blocking connect that would-blocks makes the game open a new socket to the same port; the new one must take over the old connection (one link per port at the host). Teams 1 v 1 with `PSPRECOMP_ADHOC_PTPCONNECT_WOULDBLOCK_TEST=1` reaches the battle, B logs "takes over", the host accepts exactly 3 links | `tagteam_test.py --only mp_ptp_reopen` (in `--baseline`; ~2 min; `--env PSPRECOMP_ADHOC_PTP_ADOPT_OLD=1` fails it) |
| Early "connected" event (25 Dec, the host stuck on "Preparing for online battle..."): the adhocctl event was queued inside the Create call and another guest thread could run its handler before `FUN_08906E08` stored state 10 (`net+0x1658`), which overwrote state 1 and has no way out. Now only the thread whose call queued the event delivers it. The check makes the host 200 ms late there (`PSPRECOMP_ADHOC_TEST_CREATE_STALL_MS`) | `tagteam_test.py --only mp_ctl_early` (~30 s; `--env PSPRECOMP_ADHOC_CTLOWNER_OLD=1` fails it). `psp_adhoc_pro.cpp` (PPSSPP compatible mode) has the same rule: `mp_ctl_early_pro`. Any thread delivers the event once the caller has ended or 15 s after its call (no check for that part) |
| 12 humans by rotation (16 Dec, #232): 8 copies here + 4 on the desktop (.131 awake), 2 overflow members, Teams 6 v 6 with low HP. Six fighters on the stage (STAGE6_OLD = four). All 12 pick (the overflow members' picks in their beacons), READY, DONE, the same 12 seats on every copy, NETSYNC 0, and team B's KO-order queue gets shorter (a waiting fighter came in) | `tagteam_test.py --only mp_room_12` (not in `--baseline`: needs the desktop; ~7 min; `--env PSPRECOMP_TAGTEAM_SEATSBEACON_OLD=1` fails it: K never registers its pick) |
| 16 humans (16 Dec, #232 seats past 12): 8 copies here + 8 on the desktop (.131 awake), 6 overflow members, Teams 8 v 8 with low HP. Every copy picks and reaches the battle, the same 16 seats on every copy, six on the stage, NETSYNC 0 | `tagteam_test.py --only mp_room_16` (not in `--baseline`; needs the desktop; `--env PSPRECOMP_TAGTEAM_SEATS16_OLD=1` fails it: 12 seats) |
| FIGHTERS per player (16 Dec, #232): Team 2 vs 2 with the host's limit 3 (`PSPRECOMP_TAGTEAM_TEST_FPP=3`), low HP. Every copy picks main, tag-in and a 3RD; the members get the limit and the picks in the roster; a 3rd pick comes in on a KO with its owner's job; the same order entries on every copy; NETSYNC 0 | `tagteam_test.py --only mp_fighters_pp` (not in `--baseline`; ~8 min; `--env PSPRECOMP_TAGTEAM_FIGHTERS_OLD=1` fails it: no 3RD field) |
| Party panel + team budget (16 Dec, #232): Teams, FIGHTERS 4 as a TEAM total (`PSPRECOMP_TAGTEAM_TEST_FPP=4`), 2 humans + 2 CPU rows. A picks a main only, B main + tag-in + 3RD through the party panel (unequal 1 / 3); B's 4th is refused (`team full`); the CPU rows take what their teams leave (CPU 0 with B: 1, CPU 1 with A: 3), the same on every copy; the host's FIGHTERS stops at 3 with a CPU row moved to a 3-member team; panel screenshots (`party_*_panel_*.png`); CPU edits (`--cpu-edit-test`): B changes the CPU of its team (fighter + Black Mage), is refused the other team's CPU and a CPU past the budget (TEAM B is full), removes its CPU after the confirm, adds one to its team and sets its job; the host removes the other CPU's 3rd; the battle uses the edited line-up and job (`cpuedit_*.png`); a real Circle closes the panel and the players screen keeps the screen (`PSPRECOMP_TAGTEAM_PANELCIRCLE_OLD=1` fails that part); NETSYNC 0 | `tagteam_test.py --only mp_party_panel` (in `--baseline`; ~8 min; `--env PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1` fails it). The older FIGHTERS checks (`mp_fighters_pp`, `mp_xpick_race`, `mp_order32`) run with that opt-out: they test the per-player limits |
| Proper menu (16 Dec, user: "I can see the retail group battle screen flash sometimes"): online Teams with the host's Battle Lobby first, the players screen, the party panel, picks, the battle start; no frame may show the retail setup list under the flow (`[PROPERMENU] the retail setup screen was on screen`), the Battle Lobby is drawn over our background | `tagteam_test.py --only mp_proper_menu` (in `--baseline`; ~3 min; `--env PSPRECOMP_TAGTEAM_PROPERMENU_OLD=1` fails it) |
| Teams pick race on the retail setup screen (19 Dec, xdev2: D's Yuna row lost, every lobby showed D as Vaan): `mp_fast.py --mode team3 --n 4` (A C party A, B D party B, every copy picks at once) with `PSPRECOMP_TAGTEAM_TEST_ROWSYNC_NOW=1` (retail's row sync runs while a member's pick is half answered by the host, as on xdev2), 2 tries. Every copy's last `[TTCPU] group:` line: every player owns a row, each party's members list the same rows, one per member; the battle starts | `tagteam_test.py --only mp_teams_pick_race` (in `--baseline`; ~4 min; `--env PSPRECOMP_TAGTEAM_ROWHOLD_OLD=1` fails it: every member takes its own row back) |
| FIGHTERS pick race (16 Dec, #232): Team 2 vs 2 with the host's limit 3. All four copies pick the SAME 3RD fighter at once (`mp_menus --extra 1 --same-extra`). The host keeps it, a member gives it up (`[PICKRACE] ... my 3RD pick goes back`), and no two team mates end with the same 3RD (the other team may have it too) | `tagteam_test.py --only mp_xpick_race` (not in `--baseline`; ~3 min; `--env PSPRECOMP_TAGTEAM_XRACE_OLD=1` fails it) |
| Order entries past 9 (16 Dec, #232): Team 3 vs 3, 6 copies, the host's FIGHTERS 5 (15 entries a side), low HP, 420 s. An entry past 9 is marked fielded (`[ORDER32]`), no entry comes in twice, the same entries on every copy, NETSYNC 0. More than ten extras: every tag-in still comes in (takes a fallen body), nobody knocked out counts as a forfeit, and a team mate's late pick clears nobody's READY | `tagteam_test.py --only mp_order32` (not in `--baseline`; ~15 min; `--env PSPRECOMP_TAGTEAM_ORDER32_OLD=1` fails it) |
| Free-for-all rematch where a player alone in his retail party loses last: every copy comes back to the players screen and plays again | `tagteam_test.py --only mp_ffa_rematch_lone` (`--env PSPRECOMP_TAGTEAM_FINBOOK_OLD=1` fails it; with `mp_ffa_leftnew`, `mp_ffa_own_session`'s intermittent round-2 failure: tag-team.md "The round's booking") |
| Online Free-for-all without retail's Party Select (22 Dec, #231): three copies; every copy places the same members from the member table, posts no join message, battle in sync | `tagteam_test.py --only mp_no_partyselect` (~75 s; `--env PSPRECOMP_TAGTEAM_OWNPARTY_OLD=1` fails it) |
| The room's member table reaches the guests in parts (27 Dec, 10-player soak: everybody on a black screen after Enter Battle): three copies, B and C get the third member 2.5 s late; both wait for him, the fight runs in sync | `tagteam_test.py --only mp_member_table_late` (in `--baseline`; ~80 s; `--env PSPRECOMP_TAGTEAM_OWNPARTY_PARTIAL_OLD=1` fails it) |
| Member tables dropped by retail's full send queue (27 Dec, same black screen): copies B and C never get the third member from retail and take the host's table from our channel | `tagteam_test.py --only mp_member_table_lost` (in `--baseline`; ~80 s; `--env PSPRECOMP_TAGTEAM_OWNTABLE_OLD=1` fails it) |
| The start's confirm steps on our channel (22 Dec, #232): copy B's status leaves 4 s late, the others wait for it, all start; nothing of type 18 on retail's session | `tagteam_test.py --only mp_own_confirm` (~85 s; `--env PSPRECOMP_TAGTEAM_OWNSTART_OLD=1` fails it) |
| Intermittent (18 Dec, reg1218 with `--jobs 2`, 6 copies): `mp_tag_menu` "a fighter back from the bench got his gauges back (none)" on every copy, and `mp_ffa_own_session` "round 1: not every copy came back to the players screen"; both passed alone, new code and with `PSPRECOMP_TAGTEAM_FFATAG_OLD=1` (tm_new / tm_base, os_new / os_base) | rerun alone | 18 Dec (fighter-role-232): 4 of 7 runs failed the same way with and without `PSPRECOMP_TAGTEAM_LOCALPL_OLD=1` (copy B never gets the result screen; the failing matches had 2+ mid-battle slot KOs).
| Intermittent (16 Dec): `mp_tag_menu` copy B's SELECT + Circle sometimes reaches the game with no face bit (`SELECT released with nothing chosen`), so "bench place 2 is refused" and B's refusal toast fail (reg232g); tm3 alone passed. Cause (17 Dec): mp_menus' post-cross Cross presses replaced the --tagmenu SELECT + face injection mid-hold; fixed in the harness (TAG_HOLD), the post-cross presses skip a copy while its hold runs. Also busy hosts: `mp_tag_*`, `mp_extra_lock_ffa`, `mp_room_overflow` (a copy compared under 300 frames) failed in reg232f and passed alone (reg232g). Another session's copies on the same port slot join our rooms: `mp_slot()` skips a slot whose ports are bound | rerun alone before blaming a change |
| Intermittent (17 Dec): `sp_brkstop_dead` "no break seen" on a busy host (rest_sp, sp2: 4-7 copies running; the AI never broke a held-at-1 extra in the 45 s); 3 of 3 alone and 2 of 2 on the older build passed. `sp_chase_real` waited for the CPUs to chase by themselves and could see none in 300 s; since 28 Dec it starts its chases itself through the registered hook (`PSPRECOMP_TAGTEAM_FORCECHASE_HOOKED=1` with `FORCECHASE`) | rerun alone before blaming a change |
| Intermittent (16 Dec): `mp_teams_mode` "hits only between teams" fails now and then with 0 hits in total (no hit on a team-mate: the CPUs landed none in the window; passes have 1-6). Rerun it alone before blaming a change | `tagteam_test.py --only mp_teams_mode` |
| Teams of up to 12 seats (3 humans + 9 CPU rows, two teams of six): the 12-seat layout the same on every copy, the lobby panel line, waiting seats 7+ come in by rotation, more than 6 result rows in pages of six (page 1 of 2), the host's players screen scrolls to rows 7-12, NETSYNC 0 | `tagteam_test.py --only mp_teams12` (in `--baseline`; ~16 min; `--env PSPRECOMP_TAGTEAM_TEAMS12_OLD=1` fails it). Intermittent, OPEN (17 Dec): the check now counts every `[NETSYNC] DESYNC` line of every battle (a first-battle split the resync patched passed before). Runs on 17 Dec: builds 4b937416 / 9c5b0087 / cfee394f / ee533dba clean in 9 of 9 runs; 921fc1c9 and later split in 9 of 12 runs, with and without the 921fc1c9 opt-outs (CPUJOB / CPUJOB12 / CPURAND _OLD) and with the job probe's old key; the splits come after a CPU rotated into a player's slot (fighter0/1 +0xD00 block, assist gauge, block300, extras; 28..3932 frames). Cause not found. Earlier: t12b (16 Dec) split one copy in the rematch at frame 2492 (fighter0.block300 + extras, the copy on the other team of a CPU that rotated into a player's slot); the rerun passed. Rerun alone before blaming a change |
| Teams players screen: Left on the TEAM pill (the right end of his row) moves to the field on its left (TAG-IN; the empty tag-in's JOB skipped) | `tagteam_test.py --only mp_teams_nav` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TEAMLEFT_OLD=1` fails it); also the hand points at the field under the cursor (`[HAND]`, `PSPRECOMP_TAGTEAM_FIELDHAND_OLD=1` fails that) |
| Teams players screen, member (17 Dec): Right from ADD CPU goes to READY and Left back; every cursor move plays the cursor sound (`[MENUSE] sound 1`) | `tagteam_test.py --only mp_teams_nav_member` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_BTNLR2_OLD=1` / `PSPRECOMP_TAGTEAM_MENUSE_OLD=1` fail it) |
| Teams (17 Dec): team B may pick a fighter team A has (a mirror match between teams; same-team duplicates stay blocked) | `tagteam_test.py --only mp_teams_mirror` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_XTEAMDUP_OLD=1` fails it) |
| Teams job drawer (17 Dec): the rows' breathing halo is not drawn over the drawer; ADVANCED JOBS has its own gap (shot `j_A_jobdrawer_mime`) | `tagteam_test.py --only mp_job_drawer` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_JOBGLOW_OLD=1` fails it) |
| Tag-in menu (17 Dec): every unplayed own fighter is on the bench (FIGHTERS 3: SELECT + Circle brings in the 3RD pick) | `tagteam_test.py --only mp_tag_menu_all` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TAGALL_OLD=1` fails it) |
| Tag-in menu (17 Dec): the one coming in keeps the lock-on target the one going out had (L switch, then a tag-in) | `tagteam_test.py --only mp_tag_keeplock` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_KEEPLOCK_OLD=1` fails it) |
| Tag-in menu (17 Dec): tag out and back to the main: the main is drawn (his graphics object has a model; the destroyed body's claimed entries are forgotten) | `tagteam_test.py --only mp_tag_back` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_GFXFORGET_OLD=1` fails it) |
| Team 1 vs 1 (17 Dec): the online Mode Select opens on it (first row); a battle of the two slot fighters has its tag-ins (SELECT + Triangle tags in), no CPU partner, no desync | `tagteam_test.py --only mp_team1v1` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_LONETAG_OLD=1` fails the tag-in, `PSPRECOMP_TAGTEAM_ONEVONE_OLD=1` the row) |
| Team 1 vs 1 offline (17 Dec): Quick Battle > Tag Team against a CPU: one fighter a side, a KO brings the next party member in the same battle | `tagteam_test.py --only sp_team1v1` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ONEVONE_OLD=1` fails it) |
| Mode Select cursor (17 Dec): Team 1 vs 1 the first time, then the mode last chosen | `tagteam_test.py --only sp_modesel_last` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_MSLAST_OLD=1` fails it) |
| Offline Tag Team on the online players screen, through the real menus: 1v1 (KO brings the tag-in), 2v2, 3v3, Free-for-all (picks kept after a forfeit), Player Select fills the right field, Circle goes back to the Mode Select | `tagteam_test.py --only sp_shared_1v1,sp_shared_2v2,sp_shared_3v3,sp_shared_ffa,sp_shared_split,sp_shared_join,sp_shared_pick,sp_shared_circle` (2v2, 3v3 and split with two local players; join: three virtual controllers go through the split screen join screen) (~4 min with `--jobs 6`; `--env PSPRECOMP_TAGTEAM_SPSHARED_OLD=1` fails them). By hand: `tools/sps_menus.py` |
| The offline Free-for-all, Custom and Team 1v1 / 2v2 / 3v3 on the online seat rules: every seat filled, the tag-in rows in the lobby, SELECT tag-in, no socket opened, CPUs that tag in by choice, seats waiting with ON STAGE 4 | `tagteam_test.py --only sp_ffa_solo,sp_custom_solo,sp_1v1_solo,sp_2v2_solo,sp_3v3_solo,sp_ffa_cputag,sp_custom_line` (`--env PSPRECOMP_TAGTEAM_PRESETSOLO_OLD=1` fails the three team ones, `--env PSPRECOMP_TAGTEAM_FFASOLO_OLD=1` fails them, `PSPRECOMP_TAGTEAM_CPUTAGIN_OLD=1` fails sp_ffa_cputag) |
| Nobody tags in or out before the fight starts, a CPU at 300 HP neither | `tagteam_test.py --only sp_ffa_earlytag` (`--env PSPRECOMP_TAGTEAM_EARLYTAG_OLD=1` fails it) |
| An EX Burst of two others is shown to a player who waits for a tag-in | `tagteam_test.py --only sp_ffa_burst_wait` (`--env PSPRECOMP_TAGTEAM_BURSTWAIT_OLD=1` fails it) | 1 min |
| Free-for-all of six: the stage Bravery number goes back to what a break pays (it stood at 9999) | `tagteam_test.py --only sp_ffa_stagebrv` (`--env PSPRECOMP_TAGTEAM_STAGEBRV_OLD=1` fails it) | 1 min |
| Stuck eyes detector: each broken layer is named, a healthy fight logs nothing | `tagteam_test.py --only sp_eyestuck_detect`; trigger search: `tools/eye_sweep.py` (`--chars 1-31`: one fight per character) |
| A menu sound whose sample the battle load overwrites plays on (#18) | `tagteam_test.py --only sp_sas_keyon` (`--env PSPRECOMP_SAS_LIVE_OLD=1` fails it); samples over 64 KB: unit test `sas_keyon` (`PSPRECOMP_SAS_KEEP64_OLD=1` fails it) |
| An out-of-range SAS voice volume (a NaN direction at a tag-in: static noise) is refused | `tagteam_test.py --only sas_volume` (builds and runs unit test `sas_keyon`; `--env PSPRECOMP_SAS_VOL_OLD=1` fails it) | ~3 s |
| Room search game type (17 Dec): the client's list names Custom / 1 v 1 / 2 v 2 / 3 v 3, not FFA | `mp_teams_mode` / `mp_team1v1` (`--env PSPRECOMP_TAGTEAM_ROOMTYPE_OLD=1` fails them) |
| No CPU fill for empty places online in mode 3 (17 Dec): Free-for-all / Custom / the Team presets fill only their CPU rows | `mp_team1v1` (no spawn, no desync; `--env PSPRECOMP_TAGTEAM_FILL3_OLD=1` fails it) |
| Picks 3-5 get owner records (17 Dec): a FIGHTERS 3rd-5th pick has a row in the party columns, so every machine builds it from its owner's save (no desync at its first call-in, no "NO owner record") | `tagteam_test.py --only mp_team1v1_xrec` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_XREC_OLD=1` fails it) |
| Slot object put-back (17 Dec): the rebuild's put-back of the side object covers its 0x13C bytes only, not the next block (a new graphics node there lost its model: invisible fighter) | `mp_team1v1_xrec` (no `[INVIS] ... model 00000000`; `--env PSPRECOMP_TAGTEAM_SLOTOBJ200_OLD=1` restores the old span; needs the node right after the side object, which the device run had) |
| VS page / opponent info show every fighter (17 Dec): the pre-battle VS cards show all of a player's reserves (picks 3-5 side by side under TAG) and the opponent info page lists every opponent fighter, not only the main + tag-in | `mp_team1v1_xrec` (`[TTVS] ffa cards` main+FIGHTERS-1 each, `[OPPINFO] page ...: N opponent(s)` >= FIGHTERS; `--env PSPRECOMP_TAGTEAM_VSALLRES_OLD=1` / `PSPRECOMP_OPPINFO_ALLRES_OLD=1` fail it) |
| Call-ins with two different saves (17 Dec, coverage): Team 1 vs 1, FIGHTERS 4, copy B on the desktop's save (`PSPRECOMP_TEST_SAVE_DESK`, default `~/dissidia/tt/s2/saves/desk131/ms0`), KOs on both sides: no DESYNC, same stats on both copies. The saves were not the cause: desktop slot 00 vs RP6 slot 05 (`mp_team1v1_xrec_rp6`) and 6 manual tag-ins (`mp_team1v1_xrec_tagmenu`) both pass. `[OWNTAIL]` logs each owner-record build's tail difference | `tagteam_test.py --only mp_team1v1_xrec_saves` (in `--baseline`), `mp_team1v1_xrec_rp6`, `mp_team1v1_xrec_tagmenu` |
| Three-player FFA cards, reserve rows and players screen (18 Dec, device test): (1) a player whose main is a party member row had that main again under TAG on the VS card ("P3 has 2 tag-ins"); (2) the other players' reserves were one right row ("there should be a reserve for every enemy"): one row per player, his name on it; (3) the host's players screen: the top row (P1, the host) stood in the list's scroll fade (2/3 opacity), the seat chips started on the plate's pointed end, the face strips were squeezed (now cropped); the host chimes when everybody is ready and Done breathes | `tagteam_test.py --only mp_ffa3_cards` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_VSMAINRES_OLD=1` fails (1), `FFARES_OLD=1` + `FFATAG_OLD=1` fail (2), `ROWFADE_OLD` / `SEATCHIP_OLD` / `FACECROP_OLD` / `READYCUE_OLD` each fail their line) |
| Made items online (18 Dec, user: three-player FFA desync from frame 164): an equipment id with bit 0x8000 (kind 2) points into the save's list of made items, and every machine looked it up in its OWN save (the RP6's Cecil: max HP 9971 / 6671 / 6756). The reference now points at a side-record item slot holding the owner's copy from the lobby block (`[OWNITEM]`) | `tagteam_test.py --only mp_ffa_ownitem` (in `--baseline`; copy C on `~/dissidia/tt/s2/saves/rp6_1218/ms0` with `PSPRECOMP_TAGTEAM_TEST_OWNITEM=C:3`; `--env PSPRECOMP_TAGTEAM_OWNITEM_OLD=1` fails: 10499 on C, 7284 on A / B, DESYNC) |
| FFA shared fighters (18 Dec, user: "why cant players pick the same fighters as other players? they should only not be able to pick the same fighter twice"): in the free-for-all another player's picks are no longer greyed out or raced for (one player still cannot take the same fighter twice: `mp_ffa_dup_pick`) | `tagteam_test.py --only mp_ffa_mirror` (in `--baseline`; 3 copies `--same-main`, copy C on the RP6 save: all keep the fighter, three seats, same stats, no DESYNC; `--env PSPRECOMP_TAGTEAM_FFASHARE_OLD=1` fails; a mirror fighter fights with his driver's own party block, `[OWNBLK]`: `OWNBLK_OLD=1` fails; another player's row shows no level from this machine's save, `[FFALV]`: `LVOWN_OLD=1` fails); the race rule stays for team mates: `mp_xpick_race` |
| Players screen faces + ready chime (18 Dec, user: "your croping isnt good", "that is not cecil", "the menu back sound"): the crop is centred on each strip's face (`[FACECROP]`), Cecil's strip is for100 (for110 is Kain's), the ready chime is sound 8 (`PSPRECOMP_TAGTEAM_READY_SE=<id>` to try others) | `tagteam_test.py --only mp_ffa3_cards` (`FACEX_OLD` / `CECILFACE_OLD` / `READYSE_OLD` each fail their line) |
| Three-player FFA, everyone the same two fighters, two players with one name (20 Dec, device test: "why is it showing one person missing terra?"): the slot fighter took the driver of an on-field partner of the same character, and the VS card matched reserves to players by the name; now by the owner index (players_sorted: seat order, MAC last) | `tagteam_test.py --only mp_ffa3_samechar` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_VSSLOTDRV_OLD=1 --env PSPRECOMP_TAGTEAM_VSOWNER_OLD=1` fails: 31+1 31+2 31+0) |
| Tag-ins in the plain online FFA (18 Dec, user: "why are tag-ins not allowed? put an option in battle lobby that has it on by default"): the tag-in menu ran only with a team assignment; the plain Free-for-all (every player his own team) has it by the lobby's TAG-IN rule (default Menu + KO; KO only = off), its rows shown and shared like the Teams mode's; the KO-order rows carry the players' names | `tagteam_test.py --only mp_ffa_tagmenu` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_FFATAG_OLD=1` fails it) |
| A tag-in's camera holds still while the new fighter loads (20 Dec, user: "when I switch tag-ins the camera goes into the floor for a sec"): the fighter waited at the stage origin and the camera followed it, then dove under the floor at the finish | `tagteam_test.py --only mp_tagin_camera` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_REBUILD_HOLDPOS_OLD=1` makes it fail: eye 8.6 m under the fighter) | ~2 min |
| Tag-ins from the offline tag menu (yours and your CPU partner's, 2 v 2) leave you a camera while the newcomer loads (no eye at (0,0,0), inside the floor, no [CAMNAN]) and you arrive on the floor even when the one going out was in the air (28 Dec, user: "tag-ins still put the camera in the floor") | `tagteam_test.py --only sp_tagin_camera` (in `--baseline`; `TEST_TAGAIR=12`, `TEST_CPUASK=15`; `--env PSPRECOMP_TAGTEAM_REBUILD_VIEW_OLD=1` or `--env PSPRECOMP_TAGTEAM_ENTRFLOOR_OLD=1` makes it fail) | ~3 min |
| A tag-in over a lower part of the stage nobody has stood on yet puts the newcomer on that floor, not at a known spot far away (29 Dec) | `tagteam_test.py --only sp_tagin_lowfloor` (in `--baseline`; `TEST_TAGAT=-60.8,0,-16.7` on lobby stage 5; `--env PSPRECOMP_TAGTEAM_ENTRPIT_OLD=1` fails it) |
| Opponent Info built before the battle's lineup (18 Dec, device test 2v2: "only the host could not see all opponent info"): the host opened the page before the early plan ran and kept only retail's target; it is built again once the lineup is there | `tagteam_test.py --only mp_oppinfo_late` (in `--baseline`; test aid `PSPRECOMP_OPPINFO_TEST_NOLINEUP=1`; `--env PSPRECOMP_OPPINFO_RETRY_OLD=1` fails it) |
| The frame rate number and the LAG / DELAY / SLOW icons stand left of the other teams' reserve rows (28 Dec, user, Pixel) | `tagteam_test.py --only sp_corner_free` (fails with `PSPRECOMP_TAGTEAM_CORNER_OLD=1`; the picture is run/battle.png) |
| Tag team HUD with Spread HUD on ultrawide (18 Dec): with Spread HUD on, the tag team side panels and reserve rows move to the screen edges by the Spread Amount share (yours left, the other side right; the tag-in menu still grows out of the moved reserve strip) | `tagteam_test.py --only sp_spread_hud` (in `--baseline`; `[TTSPREAD]` -/+ the canvas's extra half width; `--env PSPRECOMP_TAGTEAM_SPREAD_OLD=1` fails it) |
| Reserve HUD flashing at high fps (18 Dec): the HUD is refreshed on battle ticks (30 Hz) but was taken off after 4 frame ends without a refresh, shorter than one tick at 180 fps, so it went off and on all battle (desktop: 3302 flips in 50 s; also in a tag-in's slow motion, ~230 ms between ticks). Now it goes only after 150 ms more (1 s while the battle is up) | `tagteam_test.py --only sp_hud_hold --remote 192.168.2.131` (needs 180 fps, so the desktop; this host's GL flips with the fix too; `--env PSPRECOMP_TAGTEAM_HUDHOLD_OLD=1` fails it) |
| EX core light flickering at 150+ fps (19 Dec, user: "some lights flicker quickly ... a good example is the excore"): the core's pickup light (ray-traced lighting, `dissidia_ex_cores`) counted a core as gone 4 frame ends after its last update; with 30 Hz logic a core updates every rate / 30 frames (5 at 150 fps), so the light went off on one frame in 5 (desktop: the blue glow on the crystal missing in ~1 of 10 screenshots; 120 fps = 4 frames just fit). Now counted in gameplay frames (`core_clock`, framerate.cpp) | `tagteam_test.py --only sp_excore_light` (in `--extended`; needs a real GPU to reach the core in ~60 s, BT_GPU=auto; `[EXCORE] light: N frames on, 0 gaps`; `--env PSPRECOMP_EXCORE_LIGHT_OLD=1` fails it with ~1 gap per 4 frames on: 476 gaps / 1912 frames on, fixed 0 / 4632; ~2.5 min, up to 10 min when the fight ends early and the script waits on the results screen until fast_start's 600 s timeout) |
| Stage pieces do not flicker while the camera turns at 120 fps (23 Dec, user): copies of one mesh paired by place | `tools/interp_pairs_test.py --work W --out O` | ~30 s |
| EX core "stars" (the ring's flipbook) sped up above 30 fps (19 Dec, user): the frame blending slid texture offsets that step to another flipbook cell every 30 Hz frame (EX core ring: -0.11 / -0.44 then +0.23 / +0.94, a 3-cell cycle), so the ring seemed to spin several times faster. An offset change over 1/16 of the texture is now blended only when it repeats the two before (a scroll); a step jumps as on the PSP (psp_ge_draw.cpp `ip_apply`) | `tagteam_test.py --only sp_excore_ring` (in `--extended`; real GPU, BT_GPU=auto, ~2.5 min; `[IPUV] ... N scrolls blended, 0 steps blended, M steps held` after the core appeared; `--env PSPRECOMP_INTERP_UVSTEP_OLD=1` fails it: steps blended, none held) |
| Lock-step rebuild finish frame (18 Dec): in the own lock-step a tag-in's rebuild finished on the frame FIGHTER_READY came true locally, so a slower copy finished a frame later (device: desktop frame 2855, RP6 2856, Cecil 997/6756 vs 1036/9971) and desynced. The rollback-only minimum wait (`PSPRECOMP_TTRB_REBUILD_MIN`, 8 frames) now applies in comms lock-step too | `tagteam_test.py --only mp_team1v1_readylag` (in `--baseline`; copy B lags FIGHTER_READY by 3 frames via `PSPRECOMP_TAGTEAM_TEST_READY_LAG`; `--env PSPRECOMP_TTLOCK_REBUILD_MIN_OLD=1` fails it with DESYNC) |
| Team 1 vs 1 teams fixed (17 Dec): no TEAM field / pill, the team verb refused | `tagteam_test.py --only mp_team1v1_teamlock` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TEAMLOCK1_OLD=1` fails it) |
| Tag team HUD with no extra (17 Dec): Team 1 vs 1 online runs the HUD from the slot fighter's tick | `mp_team1v1` (`[TAGHUD]`; `--env PSPRECOMP_TAGTEAM_HUDLONE_OLD=1` fails it) |
| Target Indicator of a rebuilt body (17 Dec): the old body's cyan crystal (+0x760) is stopped at the rebuild | `sp_team1v1` (`[PTRFX]`; `--env PSPRECOMP_TAGTEAM_PTRFX_OLD=1` fails it) |
| The host's first Battle Lobby (Teams) draws its rows and title (dark pixels in the rows area of e2_A_lobby_first: two titles a frame restarted the entry fade every frame) | `tagteam_test.py --only mp_lobby_first` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_LOBBYTITLE_OLD=1` fails it) |
| Tag-in menu with players only (4 humans with tag-ins, stage of 3: a player's extra tags his own fighter in, a waiting player tags in for a team mate) | `tagteam_test.py --only mp_tag_menu_players` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_TAGMENU_EXTRA_OLD=1` or `TAGMENU_WAIT_OLD=1` fails it: menu tags play the entrance, so a second tag on the same frame must wait) |
| One human player swapped for another: who really drives the fighter before and after (every copy pushes its own stick direction, the walk log of every copy says which body took it) | `tagteam_test.py --only mp_human_tag` (tag menu, there and back, 4 copies) and `--only mp_human_ko_in` (the waiting player comes in after a KO, 5 copies). Run one at a time: 4-5 copies fill the graphics card | ~2 min each |
| Story 000 overworld camera: no battle free hold on the field (the camera came off the walker) and the right stick turns the camera there | `tagteam_test.py --only sp_field_camera` (in `--baseline`; `tools/field_cam_test.py`: menus to the 000 overworld from the work save, stick walks with `PSPRECOMP_CAMF_LOG`; `--env PSPRECOMP_CAM_HOLD_FIELD_OLD=1` or `PSPRECOMP_CAM_STICK_FIELD_OLD=1` makes it fail) | ~2 min |
| Story 000 overworld speed above 30 fps: the world map is held at 30 fps, a fight is not | `tagteam_test.py --only sp_field_fps` (`--env PSPRECOMP_FIELD_FPS_OLD=1` makes it fail) | ~2.5 min |
| Overhead HP bars switched off in Settings stay off in a 3 vs 3 (they came back at every battle) | `tagteam_test.py --only sp_overhead_choice` (`--env PSPRECOMP_TAGTEAM_OHCHOICE_OLD=1` makes it fail) | ~30 s |
| Target lines (red only in an attack), mini map with the EX core, few new HUD sprites in a long 3 vs 3 | `tagteam_test.py --only sp_target_lines` (`--env PSPRECOMP_TAGTEAM_LOCKLINES_OLD=1`, `PSPRECOMP_TAGTEAM_MINIMAP_OFF=1` or `PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD=1` makes it fail) | ~2 min |
| The overhead HP bars stand over the heads and the target's lock ring, not on them | `tagteam_test.py --only sp_overhead_choice` (`--env PSPRECOMP_TAGTEAM_OHBAR_LOW_OLD=1` makes it fail) | ~30 s |
| Job bonuses and advanced jobs reach every tag-team fighter through the retail path (Berserker initial bravery +100 points, Thief EX/assist gauge, Warrior ATK, tag-in fighter job, advanced job carried to the next fighter) | `tagteam_test.py --only sp_job_bonus` (`--env PSPRECOMP_TAGTEAM_JOBFX_OLD=1` makes it fail) | ~3 min |
| Stage Banish Trap still takes the SURVIVING slot fighter after a mid-battle KO (retail's finish machine ended both slots' trap machines, state 5) | `tagteam_test.py --only sp_trap_after_finish` (in `--baseline`; `fast_start ffa4`, `KOLIST=cpu:24` + `TRAPPLACEX=100:34:25.5,12,-25.5` + `TRAPMOD=4`, stage 16; `--env PSPRECOMP_TAGTEAM_SLOTTEARDOWN_OLD=1` makes it fail) | ~35 s |
| FFA start banters (P3 / P4) before the "vs" display in a SECOND battle of one app run (spawn gate state carried over) | `tagteam_test.py --only sp_ffa_banter_order` (in `--baseline`; `tools/ffa_banter_test.py`: FFA, forfeit, FFA again via `PSPRECOMP_TEST_FB_THEN=ffa2ffa`; `--env PSPRECOMP_TAGTEAM_SPAWNGEN_OLD=1` shows it fail) | ~1.5 min |
| Online FFA with THREE copies, two group mates (same retail party column) swap fighters (main of one = tag-in of the other): same [TTVS] line-up / extra sides on every copy, owner byte attribution, NETSYNC 0 | `tagteam_test.py --only mp_ffa_group_picks` (`mp_menus.py --mode ffa --n 3 --tag --main-rights 0,3,1 --tag-rights 1,2,0 --battle`; `--same-main`, `--same-tag`, `--concurrent` for other picks) | ~180 s |
| Online FFA with THREE copies, an extra is knocked out (`KOLIST=extra1:12`): its own player's next row comes in as tag-in (`[FFAOWN] ... his own tag-in ... comes in`), same human-driven extras (char, side) on every copy, NETSYNC 0 (`PSPRECOMP_TAGTEAM_FFAOWN_OLD=1` fails it; the FFAYOU result-row verdict is not covered, the fight does not reach the result) | `tagteam_test.py --only mp_ffa_own_tagin` (`mp_menus.py --mode ffa --n 3 --tag --main-rights 0,3,1 --tag-rights 1,2,0 --battle` + KOLIST env) | ~180 s |
| Per-battle tag state: the 2nd battle of one app run starts in the state of a fresh launch's first (`tt_battle_reset`) | `tagteam_test.py --only sp_battle_reset` (in `--baseline`; `tools/ffa_battle_reset_test.py`: `[TTSIG]` signatures of battle 2 vs battle 1; `--env PSPRECOMP_TAGTEAM_BATTLERESET_OLD=1` shows it fail) | ~2 min |
| Online FFA, 2 copies + 2 CPU fills: do the CPU extras hurt each other (`[HPDMG]` extra > extra, no extra `[HPWHIFF]`, hit table) | `tagteam_test.py --only mp_ffa_cpu_damage` (in `--baseline`; `mp_menus.py --mode ffa --battle --cpus 2` underneath, NOT `mp_fast --mode ffa`, which is the old sides flow) | ~220 s |
| Online room host stuck on "Creating room" (lost accept / EXIT data, joiner leaves, 25% loss) | `tools/room_stuck_test.py --work W --out D --scenario accept_lost\|leave3\|loss25 [--old]`; `tagteam_test.py --only mp_room_stuck` (in `--baseline`) | ~1 min per scenario |
| Teams online (3 copies + a CPU, `--tag`): a slot fighter attacks a tagged-in extra while turning his view with the right stick, every copy stays in sync (19 Dec: the host's CPU line-up differed, split at frame 164) | `tagteam_test.py --only mp_teams_rstick_hit` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ROSTERPICKS_OLD=1` fails it) | ~3 min |
| Same generated-code fingerprint ("+g" of the online build id) for every build kind of one work folder (19 Dec: overlay order, then the APK's prebuilt core hashing the main output only): `build_gen_fp` (cmake -P in three overlay orders + a scratch SDK configure vs the work build's flags; in `--baseline`) | `tagteam_test.py --only build_gen_fp` (`--env PSPRECOMP_GEN_FP_ORDER_OLD=1` or `PSPRECOMP_GEN_FP_SDK_OLD=1` fails it) | 4 s |
| Regressions of 5-7 Dec (all in `tagteam_test.py --baseline`): generated code complete (`build_fresh`: static, 2 s), single player Group Battle (`sp_group_regress`: tally rows have char ids, forfeit = win for the other team in the spectator RESULT via a LOCAL `spectate_sink.py`, outfit memo, one-CPU-row lobby), same character twice on a team (`sp_ffa_dupteam`), online 2v2 lobby (`mp_team_lobby`: stage reaches both copies, inline lobby, Circle swallowed, no CPU rows), online FFA lobby (extra lines of `mp_ffa_cpu_damage`: no Assist row, assist on) | `tagteam_test.py --only NAME` (an `_OLD` / `_OFF` flag via `--env` shows each fail; table in tag-team.md "Regression: 5-7 Dec checks") | 2 s / 20 s / ~4 min / ~70 s / ~220 s |
| Online tag-team walking follows the stick's real angle (quantised analog heading in the lock-step word; same direction on both copies, NETSYNC 0) | `tagteam_test.py --only mp_analog_walk` (in `--baseline`; `--env PSPRECOMP_TTLOCK_HEADING_OLD=1` makes it fail; `PSPRECOMP_TTLOCK_HEADING_WALK_OFF=1` = heading travels, walk 8-way) | ~100 s |
| Per-player settings must not split a match (host with Free camera and Full-angle analog movement off: Team 2v2 with CPU partners + plain 1v1) | `tagteam_test.py --only mp_view_settings` (in `--baseline`; `--env PSPRECOMP_CAM_FREE_HOOK_OLD=1` or `PSPRECOMP_ONLINE_INPUT_OLD=1` makes it fail) | ~2.5 min |
| A knockout decides an online tag battle with nobody to come in (1 vs 1 Duel with Free camera off; Team 2v2 with no partners) | `tagteam_test.py --only mp_ko_decided` (opt-outs `PSPRECOMP_CAM_FREE_HOOK_OLD=1`, `PSPRECOMP_TAGTEAM_LONEKO_OLD=1`) |
| Rollback soak played like people (20 Dec): N copies, every copy a seeded random script (turning-stick walks, attacks, guards, L, a tag-in every 30-50 s), the "phone" copies on a lagged link (120 ms +-60, 8 % loss), the rest lag only the phones' packets (`PSPRECOMP_NET_SIMLAG_FROM`). NETSYNC 0 on every copy, no rebuild in a guessed pass, every character has the same job on every copy (`[JOBFX] init`; 21 Dec seed 233, `PSPRECOMP_TAGTEAM_RECJOBS_OLD=1` fails it when a team record is rejected) | `tagteam_test.py --only mp_soak_ffa3` (3-copy FFA, ~10 min) and `--only mp_soak_teams10` (10 copies, 5 v 5 Custom Teams, the stress test), both in `--baseline`; by hand: `tools/mp_soak3.py --work W --out DIR --n 10 --mode teams --lagged 4,9 --seed S` (exit 0 clean / 1 desync / 2 no fight). `PSPRECOMP_TAGTEAM_TAGIN_HOLD_OLD=1` fails the FFA one (4 of 5 seeds split at a tag-in). `PSPRECOMP_TTRB_CONFIRM_PENDING_OLD=1` fails it too (a split at frame 1391, 20 Dec). Run several seeds: one run is one random match. The 10-copy one needs the desktop (`MP_VIDEODRIVER=wayland`, ~750 MB VRAM a copy); a copy that never logs `rollback ready` makes it NOFIGHT, not CLEAN |
| A whole RETAIL Group Battle, 5 v 5 with ten human copies: every fight ends by a KO (lock-step frame 240, losing slot 0, 1, 0, 1 = 9 fights, everybody fights), winner stays, same loser and pair on every copy, the retail tally screen with the right rows, left with Cross, no desync. Each step has its own limit and names the fight, phase and copies | `tagteam_test.py --only mp_group5v5` (lock-step) / `mp_group5v5_rb` (rollback), both in `--baseline`; needs the desktop's GPU memory. Development: `TT_GROUP_N=4` (2 v 2, same path). `--env PSPRECOMP_NETLINK_TEST_KO_SKIP=3` (fight 3's KO not applied) fails it. By hand: `tools/mp_group5v5.py --work W --out DIR --n 10` |
| Effect-handle pool FIFO in online battles (20 Dec, soak class 2): a freed handle is not handed out next, so a view-only effect (the local human's Target Indicator) cannot take a handle a projectile still polls | `tagteam_test.py --only mp_fxpool_fifo` (3-copy FFA soak, 90 s, `[FXPOOL]` lines; ~2.5 min, in `--baseline`). `PSPRECOMP_FXPOOL_FIFO_OLD=1` fails it |
| The effect pools have room for six fighters (28 Dec, ten-player soak: retail's 64 handles ran out on one copy and a projectile lived on there) | `tagteam_test.py --only mp_fxpool_room` (3-copy FFA soak, 90 s, copy B's viewer holds 60 of each kind; ~2.5 min). `PSPRECOMP_FXPOOL_64_OLD=1` fails it |
| A sound lets go of an owner a rollback undid (28 Dec: a copy froze for good in a free-for-all) | `tagteam_test.py --only mp_rb_sndowner` (three copies, rollback FFA, `PSPRECOMP_ROLLBACK_TEST_SNDOWNER=1`; ~2 min, in `--baseline`). `PSPRECOMP_ROLLBACK_SNDOWNER_OLD=1` fails it: the sound task writes FFFFFFFF over a thrown object's list link |
| The match-ending finish never starts in a guessed frame (28 Dec) | `tagteam_test.py --only mp_rb_finish_frame` (2 copies, team2, `SIMLAG 60,10,0`, every guess wrong; ~1.5 min). `PSPRECOMP_TTRB_KOFRAME_OLD=1` fails it |
| An online match decided in the deciding KO's own tick still ends: the stood-down lock-step refreshes the "KO in this frame" value (28 Dec) | `tagteam_test.py --only mp_decided_finish` (in `--baseline`; `mp_menus.py`, Teams, 2 humans + 2 CPUs, team B is one extra, `KOLIST=extra0:20`; ~2-4 min). `PSPRECOMP_TAGTEAM_DECIDEDHP0_OLD=1` fails it |
| Heap header words follow the journal (20 Dec, soak class 2b / Open C): the sound heap's and effect pool's list head / next id are undone and redone with the state, not kept live, so a re-simulated tag-in load cannot hand an id out twice or empty the sound heap | `tagteam_test.py --only mp_heaphdr` (3-copy FFA soak, seed 117, 75 s; ~2.5 min, in `--baseline`). `PSPRECOMP_ROLLBACK_HEAPHDR_OLD=1` fails it |
| A slow link does not drop the game into its loading loop (28 Dec, phone on mobile data: picture frozen, HUD gone) | `tagteam_test.py --only mp_rb_slow_link` (2 copies FFA, `PSPRECOMP_NET_SIMLAG=250,150,5`; up to ~5 min) |
| A corrected guess glides on the screen instead of jumping back and forth (28 Dec, phone) | `tagteam_test.py --only mp_rb_glide` (2 copies FFA, `PSPRECOMP_NET_SIMLAG=40,15,0`; ~4 min) |
| The host waits for every member's rollback flag (20 Dec, 10-copy soak: one slow copy made all ten run lock step) | `tagteam_test.py --only mp_rb_agree_slow` (2 copies FFA, B's build id 10 s late; ~1.5 min, in `--baseline`). `PSPRECOMP_TTRB_AGREE_WAIT_OLD=1` fails it |
| A rebuild finishes in the same frame on every copy (20 Dec, 10-copy w212: a slow loader finished it 2 frames early, heap drift, `extras` split) | `tagteam_test.py --only mp_rb_rebuild_slow` (2 copies team2, B's files 20 frames late; ~2 min, in `--baseline`). `PSPRECOMP_TTLOCK_REBUILD_HOLD_OLD=1` fails it |
| The rollback engine runs on through a mid-battle KO's finish (20 Dec, forced FFA splits at the KO) | `tagteam_test.py --only mp_rb_midfin` (2 copies FFA, slots at HP 1 from 15 s, a natural KO; up to ~8 min, in `--baseline`). `PSPRECOMP_TTRB_MIDFIN_OLD=1` fails it |
| The break-screenshot poll's state is rollback state (20 Dec, STARTDIFF g_xbreak_show) | `tagteam_test.py --only mp_rb_bshot_rec` (Teams 2v2, forced host rollbacks, `PSPRECOMP_TAGTEAM_TEST_SLOTFLASH=1`; ~3 min, in `--baseline`). `PSPRECOMP_TAGTEAM_BSHOT_REC_OLD=1` fails it |
| The panel's kept-off BREAK word set is view state, not rollback state (20 Dec, STARTDIFF g_brkdrop_slot) | `tagteam_test.py --only mp_rb_brkdrop_view` (Teams 2v2, forced host rollbacks, `PSPRECOMP_TAGTEAM_TEST_BRKDROP=1`; ~2.5 min, in `--baseline`). `PSPRECOMP_TTRB_BRKDROP_OLD=1` fails it (40 differ) |
| Online, the effect cull test counts every effect as in view (20 Dec, team2 forced-rollback `emitters` split) | `tagteam_test.py --only mp_rb_fxcull` (Teams 2v2, forced host rollbacks, 120 s; ~3 min, in `--baseline`). `PSPRECOMP_FXCULL_OLD=1` fails it. Debug log: `PSPRECOMP_FXREC_LOG=1` (effect records, instances, time steps) |
| A line the sound thread wrote too is undone (22 Dec, forced ffa_rb_0 `emitters` split, 1 fight in 12: the effect list lost its tail, the 64 effect handles ran out, later attacks had no effects) | `tagteam_test.py --only mp_rb_fxlist` (Teams 2v2, forced rollbacks, `PSPRECOMP_ROLLBACK_TEST_SNDSHARE=1` + `PSPRECOMP_FXLIST_CHECK=1`; ~2.5 min, in `--baseline`; needs 40 rollbacks a copy). `PSPRECOMP_ROLLBACK_SNDSHARE_OLD=1` fails it |
| The sound task does not take an effect list's next pointer out of the rollback for the rest of the match (22 Dec, forced ffa_rb_0 `emitters` split) | `tagteam_test.py --only mp_rb_fxlist_task` (as `mp_rb_fxlist`, `PSPRECOMP_ROLLBACK_TEST_SNDTASK=1`; ~2.5 min, in `--baseline`). `PSPRECOMP_ROLLBACK_SNDTASK_OLD=1` fails it |
| The forced-rollback test aid stays on guessable frames in tag battles (20 Dec, ffa_rb_0 r1 hang at a KO finish) | `tagteam_test.py --only mp_rb_force_strict` (Teams 2v2, FORCE=7 + FORCE_HOSTONLY, 120 s, in `--baseline`). `PSPRECOMP_ROLLBACK_FORCE_STRICT_OLD=1` fails it |
| A rebuild finish runs only in a pass with real words (20 Dec, 10-copy z228_41 one copy a step ahead) | `tagteam_test.py --only mp_rb_rebuild_guessed` (2-copy FFA, a tag-in at 20 s, `PSPRECOMP_TTRB_MISPREDICT_REBUILD=1`; ~2.5 min, in `--baseline`). `PSPRECOMP_TTLOCK_REBUILD_CONFIRM_OLD=1` fails it |
| An extra's assist change (spawn, release, free) runs only in a pass with real words (20 Dec, 10-copy heaps apart, block600 splits) | `tagteam_test.py --only mp_rb_xas_hold` (3-copy FFA soak, copy C lagged, the xas-due lead off; ~6 min, in `--baseline`). `PSPRECOMP_TAGTEAM_XAS_HOLD_OLD=1` fails it. Run it (and `mp_rb_tagin_guessed`) on this host: on the desktop the frames come too fast for the guessed pass they set up, so the aid never fires and the check fails without a split |
| Group Battle watcher stays to the KO with rollback on (3 copies, leader streams the last frames before its LEAVE) | `tagteam_test.py --only mp_watch_ko_rollback` (in `--baseline`; `--env PSPRECOMP_ROLLBACK_FLUSH_OLD=1` makes it fail) | ~2.5 min |
| Group Battle watcher stays to the KO without rollback (same repro, lockstep) | `tagteam_test.py --only mp_watch_ko_lockstep` (in `--baseline`; `--env PSPRECOMP_ROLLBACK_FLUSH_OLD=1` makes it fail) | ~2.5 min |
| Lock step: the copy still on the KO frame plays its finish after the other left (slow leader, 100 ms a frame); a mid-fight leave still ends the battle at once | `tagteam_test.py --only mp_ls_peer_left_ko` (in `--baseline`; `--env PSPRECOMP_NETLINK_LSLEFT_OLD=1` makes it fail) | ~2 min |
| A summon-like cut-in (no fighter stepped for seconds) must not end the rollback fight (2 copies, `PSPRECOMP_TEST_STALL=12:4`) | `tagteam_test.py --only mp_rb_cutin` (in `--baseline`; `--env PSPRECOMP_ROLLBACK_FIGHTON_OLD=1` makes it fail) | ~1.5 min |
| A copy that enters the tag lock-step late (slow loader, the third FFA human) must not stall the fight (3 copies, start barrier) | `tagteam_test.py --only mp_rb_late_start` (in `--baseline`; `--env PSPRECOMP_TTLOCK_STARTBAR_OLD=1` makes it fail) | ~2 min |
| A tag-battle resync from before a file load is dropped, not applied (3 copies, FFA rollback) | `tagteam_test.py --only mp_rb_resync_over_load` (in `--baseline`; `--env PSPRECOMP_ROLLBACK_LOADCROSS=1` makes it fail) | ~2 min |
| A guessed frame's ground sample is taken back by the rollback: both copies keep the same side start spots (2 copies team2, host guesses every frame) | `tagteam_test.py --only mp_rb_ground_guess` (in `--baseline`; `--env PSPRECOMP_TTRB_GROUND_OLD=1` makes it fail) | ~2 min |
| A fighter's effect timer (+0xD3C) runs the same on copies with other cameras (2 copies team2, CPU Tidus, copy B makes extra effect draws) | `tagteam_test.py --only mp_fx_timer` (in `--baseline`; `--env PSPRECOMP_FXTIMER_RNG_OLD=1` makes it fail) | ~2 min |
| The effect engine's heap does not run full in a 3v3, so a projectile lives as long on every copy (2 copies team3, copy B's heap starts with 160 KB taken) | `tagteam_test.py --only mp_fx_heap` (in `--baseline`; `--env PSPRECOMP_FXHEAP_OLD=1` makes it fail) | ~2 min |
| A repair in an FFA battle completes, compares the pages only that copy has written, and the frame after it runs with a full step (2 copies ffa, B at 120 fps asks for a resync at frame 700) | `tagteam_test.py --only mp_rb_resync_ffa` (in `--baseline`; `--env PSPRECOMP_TTRB_OWNPAGES_DROP_OLD=1` makes it fail, `PSPRECOMP_ROLLBACK_RS_LIVEDT_OLD=1` in 5 of 6 runs) | ~2 min |
| A resync leaves each copy's playing effects alone, so no effect draws garbage over the memory (2 copies ffa, B asks for a resync every 100 frames) | `tagteam_test.py --only mp_rb_resync_fxheap` (in `--baseline`; `--env PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD=1` or `RS_FXREC_OLD=1` (the effect play records) makes it fail; the frames differ after a repair and you want the word: `RS_PARTLOG` / `RS_BISECT`, `rollback-qa.md`) | ~2 min |
| A ground-step floor query that misses stores the same floor attributes on every copy (2 copies team2, rollback, forced misses at frames 600-603, copy A with other stack leftovers) | `tagteam_test.py --only mp_rb_floorq_miss` (in `--baseline`; `--env PSPRECOMP_FLOORQ_CLEAR_OLD=1` makes it fail) | ~1.5 min |
| The same for the CPU brain's floor query over a gap (free-for-all, brains compared) | `tagteam_test.py --only mp_rb_floorq_brain` (in `--baseline`; `--env PSPRECOMP_FLOORQ_CLEAR_OLD=1` makes it fail) | ~1.5 min |
| Online FFA is not decided while a fallen CPU's tag-in is still to come or still loading (2 copies ffa lan, rollback, KOLIST extra0:22,extra1:34,slot1:40,extra0:46) | `tagteam_test.py --only mp_ffa_pending_tagin` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_FFA_LATEPEND_OLD=1` or `PSPRECOMP_TAGTEAM_FFAKEEP_PEND_OLD=1` makes it fail) | ~2.5 min |
| Every human VS card shows one level on every copy (3 copies Team 2v2, copy A's save with Adjust Level 10) | `tagteam_test.py --only mp_adjlv_owner` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ADJLV_OWNER_OLD=1` makes it fail) | ~1.5 min |
| A team mate's Adjust Level does not lend itself to the other player's fighters (3 copies FFA `--tag`, C shares A's party, copy C's save with Adjust Level 10: A's and B's cards not L10, C's L10 on every copy) | `tagteam_test.py --only mp_adjlv_ownrow` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ADJLV_OWNROW_OLD=1` makes it fail: A's cards L10) | ~2.2 min |
| The lock-step's slot drivers are the roster's stage-row owners, not retail's session order (2 copies Team 2v2, `PSPRECOMP_TTLOCK_TEST_SWAPDRV=1`) | `tagteam_test.py --only mp_ttdrv_roster` (in `--baseline`; `--env PSPRECOMP_TTLOCK_ROSTERDRV_OLD=1` makes it fail) | ~1 min |
| Online FFA, every copy picks main and tag-in at the same moment: our own picks (FFAROSTER, #231), nobody asked to pick again, the same party columns on every copy (mains first), NETSYNC 0 (3 copies) | `tagteam_test.py --only mp_ffa_concurrent_picks` (`mp_menus.py --mode ffa --battle --n 3 --tag --concurrent`; `--env PSPRECOMP_TAGTEAM_FFAROSTER_OLD=1` makes it fail) | ~2 min |
| Online FFA, mirror picks + CPUs: a fallen slot fighter's own tag-in comes in while a party mate of the same character is alive on his side (3 copies + 3 CPUs) | `tagteam_test.py --only mp_ffa_tagin_mateside` (fails with `PSPRECOMP_TAGTEAM_ONSTAGEOWNER_OLD=1`) |
| Online FFA with five seats: two ADD CPU TEAM presses give two CPUs, the battle has five fighters (3 copies) | `tagteam_test.py --only mp_ffa_five` (fails with `PSPRECOMP_TAGTEAM_FFA5_OLD=1`) |
| Out-of-bounds guard: a queued compass sweep whose fighter walked off (no fighter within 2 m) is dropped, not run (6-fighter FFA, `PSPRECOMP_TAGTEAM_OOB_STATS=1` [OOBSTAT] "stale jobs dropped") | `tagteam_test.py --only sp_oob_stale` (fails with `PSPRECOMP_TAGTEAM_OOB_STALE_OLD=1`) |
| Online FFA with the tag menu: a member tagged out comes back from the bench as the slot's own tag-in and is driven by his player, not the AI; no desync (2 copies) | `tagteam_test.py --only mp_ffa_bench_return` (fails with `PSPRECOMP_TAGTEAM_SELFONSTAGE_OLD=1`) |
| Teams with the tag menu: a member tagged out comes back as an EXTRA with the HP, BRV and gauges he left with (3 copies) | `tagteam_test.py --only mp_tag_extra_back` (in `--baseline`; ~2 min; fails with `PSPRECOMP_TAGTEAM_BENCHEXTRA_OLD=1`) |
| A stage form change (World of Darkness Ω) leaves the learned floor spots in the air (`PSPRECOMP_TAGTEAM_TEST_FLOORMOVE=25` moves them 30 m up): a call-in after it lands on the floor (FFA of four) | `tagteam_test.py --only sp_floor_moved` (fails with `PSPRECOMP_TAGTEAM_GROUNDLIVE_OLD=1`) |
| A match pause that starts while slot 0 is held (no brain tick) ends (21 Dec, #230: the tag clock stood still for good): FFA of four, `PSPRECOMP_TAGTEAM_TEST_PAUSEHITSTOP=1` sets slot 0's hold bit (+0x380 0x80000) in the fight after 15 s and pauses the match for 1.5 s; the `[STATE]` clock must go on | `tagteam_test.py --only sp_pause_hitstop` (fails with `PSPRECOMP_TAGTEAM_PAUSECLOCK_OLD=1`) |
| A fallen player's last pad words that arrive after he left the stage still roll back (21 Dec, ffa_worst split): online FFA, rollback, 180 ms one way, B's fighter falls at 20 s; no desync | `tagteam_test.py --only mp_rb_out_lastwords` (fails with `PSPRECOMP_TTRB_OUTNOW_OLD=1`) | ~3 min |
| Graphics entries the game freed are not held back as claimed (21 Dec, seed 233: the pool ran dry, a tagged-in fighter had no model on one copy): FFA of four with forced K.O. tag-ins, at most 4 held entries and none without a name | `tagteam_test.py --only sp_gfx_freed` (fails with `PSPRECOMP_TAGTEAM_GFXFREED_OLD=1`) | ~1 min |
| An extra keeps his own damage module / handler through a tag-in (21 Dec, seed 233: they were freed while in use): FFA of four with two forced K.O. tag-ins, both blocks still allocated after each, no handler with an impossible state | `tagteam_test.py --only sp_tagin_xcopies` (fails with `--env PSPRECOMP_TAGTEAM_XCOPYFREE_OLD=1`) | ~1 min |
| Positioned reads on Windows leave the file position alone (21 Dec: DLC files were read from byte 8, FFA desync laptop against the rest): built with the cross compiler, run under wine | `tagteam_test.py --only win_pread` (fails with `--env PSPRECOMP_WINPREAD_OLD=1`) | 18 s |
| Partners (six-fighter FFA) wait for the end of the "vs" display (battle phase 3) before they act (21 Dec) | `tagteam_test.py --only sp_ffa_vshold` (fails with `--env PSPRECOMP_TAGTEAM_VSHOLD_OLD=1`) | 24 s |
| A resync between copies whose extra fighters sit at other addresses is refused; after the host is lost the fight is torn down and the menus work (21 Dec: badge left on screen, white screen, crash) | `tagteam_test.py --only mp_rb_layout_split` (fails with `--env PSPRECOMP_ROLLBACK_RS_LAYOUT_OLD=1`) | ~3 min |
| A garbage page number in a resync packet is ignored (22 Dec, branch review: it indexed tables unchecked) | `tagteam_test.py --only mp_rb_badpage` (fails with `--env PSPRECOMP_ROLLBACK_RS_PAGECHECK_OLD=1`: the copy crashes) |
| A finished debug-socket client gives its thread back (21 Dec, #225: each kept an 8 MB stack, the harness connects per command): 300 connections to a running fight, the address space grows by less than 500 MB | `tagteam_test.py --only debug_threads` (fails with `--env PSPRECOMP_DEBUG_THREADS_OLD=1`) | ~20 s |
| A called-in fighter's warp-in and pose move the camera smoothly (21 Dec, the spectate "two views" video): four FFAs of four at once, the human KO'd during the intro, two CPU tag-ins warp in; at least one next fighter's camera is brought back from the park; no look-at step over 12 m between two camera updates during an entrance (`PSPRECOMP_CAM_EYELOG`) | `tagteam_test.py --only sp_entrcam_ease` (fails with `PSPRECOMP_ENTRCAM_WARPEASE_OLD=1` or `PSPRECOMP_TAGTEAM_PARKCAM_OLD=1`) |
| The victory camera shows the winner when lock-on was released before the last hit (24 Dec, found by the VR session): two 2 v 2 fights at once, one with the lock reported lost | `tagteam_test.py --only sp_victory_unlocked` (~1 min; fails with `--env PSPRECOMP_CAM_HOLD_VICTORY_OLD=1`: the camera stays at its place, facing away) |
| A fallen fighter parked off the stage is not drawn (21 Dec, user: Deck at 45 fps with every enemy dead): FFA of four without tag-ins, both extras KO'd | `tagteam_test.py --only sp_parked_draw` (~25 s; median draws per frame with two parked < 500; `--env PSPRECOMP_TAGTEAM_PARKDRAW_OLD=1` fails it: ~620) |
| Extras and their tag-ins pick up EX orbs (21 Dec, user): FFA of four, both extras KO'd, the old stand-ins off; orbs must fly to an extra and to a tag-in in an extra's body | `tagteam_test.py --only sp_extra_orbs` (fails with `--env PSPRECOMP_TAGTEAM_ORBLIST_OLD=1`) | ~1 min |
| A long drawing list does not run into the memory behind its buffer (27 Dec: a 10-player match froze 23 s at a tag-in): FFA of four, every list 320 KB longer; no `[GELIST] OVERRUN`, no `[GE_GARBAGE_END]` | `tagteam_test.py --only sp_gelist_room` (fails with `--env PSPRECOMP_GELIST_OLD=1`) | ~15 s |
| The effect tables hold every pack in a crowded fight (21 Dec, user: Terra's Tornado and Yuna's effects invisible): FFA of four with four call-ins and pinned line-ups, more than the retail 700 effect models in use and no pack loses one | `tagteam_test.py --only sp_fxtable_room` (fails with `--env PSPRECOMP_TAGTEAM_FXTABLE_OLD=1`) | ~1 min |
| Four fighters and four assists all have their sound banks (the library's 20 plus our 12): no bank refused, no assist gives its banks up, sounds play from banks past the 20th | `tagteam_test.py --only sp_ffa_assist_banks` (in `--baseline`; `PSPRECOMP_TAGTEAM_SNDBANKS_OLD=1` fails it) |
| The game's own invincibility (Assist Change pose, EX Mode, evade) is not taken off, from the human's fighter or a CPU's, as a leftover finish mark after 0.75 s; one that never ends goes after 5 s | `tagteam_test.py --only sp_ffa_own_invincible` (in `--baseline`; `PSPRECOMP_TAGTEAM_INVSCRUB_OLD=1` fails it) |
| A full vertex ring does not make the render thread wait for the GPU (Vulkan and desktop OpenGL; the phone's OpenGL ES still waits) | `tagteam_test.py --only sp_ring_wrap` (in `--baseline`; `PSPRECOMP_GE_RINGWAIT_OLD=1` fails it) |
| Vulkan: the strips of one draw joined into one draw give the same picture (a paused fight, joining switched on and off within the run) | `tagteam_test.py --only sp_vk_join` (in `--baseline`; `PSPRECOMP_VK_JOIN=0` fails it) |
| Frame replay with screen effects: every 6th list drawn the usual way and replayed, the pictures compared | `tagteam_test.py --only sp_replay_fx` (`--env PSPRECOMP_TAKE_FX_OLD=1` or `PSPRECOMP_TAKE_FLATTEN_OLD=1` fails it; ray tracing: `--env PSPRECOMP_VK_RT=3 --env PSPRECOMP_VK_RT_REFL=3` on a GPU with ray query) |
| Frame replay does not switch on and off in a fight whose scenes go over and under its triangle limit | `tagteam_test.py --only sp_replay_heavy` (`--env PSPRECOMP_TAKE_HEAVY_OLD=1` fails it) |
| Relief with reflections: the mask draws the stage meshes from the buffers they lie in, not corner by corner from the CPU | `tagteam_test.py --only sp_refl_mask` (`--env PSPRECOMP_RML_MESH_OLD=1` fails it); the same picture: a fight with `PSPRECOMP_RML_MESH_OLD=2 PSPRECOMP_REFL_MASK_DEBUG=1` does not flicker |
| Ray tracing at Low draws the effects at a third of the picture | `tagteam_test.py --only sp_rt_low_size` (a driver with ray query; this host: `--env VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`; `--env PSPRECOMP_RT_LOW_SIZE_OLD=1` fails it) |
| Graphics memory is given back after the frame replay stops with ray tracing on (Deck: full after a minute) | `tagteam_test.py --only sp_replay_rt_free` (any Vulkan driver, one free in every frame by test aid; `--env PSPRECOMP_TAKE_HOLD_OLD=1` fails it); on a device: the `[VKMEM]` line's MB must stay level |
| Frame replay with an `fx_shaders` pack: stage 12 and Lightning drawn by an override that uses the camera and the clock, every 6th list drawn both ways | `tagteam_test.py --only sp_replay_fxshader` (`--env PSPRECOMP_TAKE_FXSHADER_OLD=1` fails it) |
| Frame replay with HDR highlights: picture and highlight layer drawn both ways, and a fight played with the replay whose shown layer has light above white | `tagteam_test.py --only sp_replay_hdr` (`--env PSPRECOMP_TAKE_HDR_OLD=1` fails it) |
| Frame replay in a tag battle with tag rollback: two copies at 120 fps, 60 ms link | `tagteam_test.py --only mp_rb_tag_replay` (`--env PSPRECOMP_NET_MIXED30_TAG=0` fails it; needs `xvfb-run` and Vulkan) |
| The target ring is round and on the target in a tall window (a phone upright) | `tagteam_test.py --only sp_lock_ring` (in `--baseline`; `PSPRECOMP_LOCK_RING_TALL_OLD=1` fails it) |
| The target ring, not the game's own marker, also with more textures than the name table holds | the same check (`PSPRECOMP_TEXIDS_OLD=1` fails it). A `[LOCKRING] the game's own marker is shown` line in a player's log says why it came back |
| The fight HUD stays sharp at a low resolution scale | `tagteam_test.py --only sp_sharp_hud` (`PSPRECOMP_HUD_SCALE=0` fails it) |
| Marks over the heads, lines and ring follow the fighters on generated pictures | `fg_check.py run --cases layer` (`PSPRECOMP_FG_LAYER_POSE_OLD=1` fails it) |
| The blue pointer to a target off the screen is not in what the generator gets | `fg_check.py run --cases pointer` (`PSPRECOMP_FG_POINTER_OLD=1` fails it) |
| Online team battle: both copies decide the match at the same frame, 300 ticks into the last finish | `tagteam_test.py --only mp_match_end` (in `--baseline`; `PSPRECOMP_TAGTEAM_KODECIDE_OLD=1` fails it) |
| The display server goes away in a fight (the desktop session ends): the game ends at once, no crash, no stuck process | `tools/x11_gone_test.py --work W` (`--env PSPRECOMP_X11EXIT_OLD=1` fails it) |
| Online with 30 Hz logic turned off on both copies / on one: the fight still runs at 30 Hz logic and stays in step | `rollback_suite.py run --only det_logic30_off,det_logic30_off_one` (`RBQA_ENV=PSPRECOMP_NET_LOGIC30_OLD=1` fails both; the speed checks need a quiet computer) |
| Online with one copy's real rate moving 60 <-> 30 in the fight (Frame Rate change, frame generation's cap): in step | `rollback_suite.py run --only det_rate_flip` (`RBQA_ENV=PSPRECOMP_NET_L30RATE_OLD=1` fails it); runs 180 s with memory measured from 70 s: it steps up 0-18 MB once at 48-56 s, which a 60 s run read as 30-80 MB/min |
| Online with a copy at 30 fps while the group cap reads 0 (peer expired / reconnecting): in step | `rollback_suite.py run --only det_cap_zero` (`RBQA_ENV=PSPRECOMP_NET_L30RATE_OLD=1` fails it, and `det_rate_flip` too: the switch does not test the cap case apart) |
| A rollback does not cost or gain real time at 30 fps | `rollback_suite.py run --only det_force7_30` (checks `rb_pace_kept`, `fps_not_fast`: median <= 30.4 fps; `RBQA_ENV=PSPRECOMP_ROLLBACK_LASTFLIP_OLD=1` fails it) |
| A copy that runs ahead is slowed: never more than 2.5 frames ahead for 300 frames or longer | checks `no_lasting_lead` of `net_ts_lead`, `net_ts_lead_drop30` and `det_rate_flip` |
| The same with frame generation 2x on (30 real frames under a 60 cap) | `PSPRECOMP_MAKO_FG_DIR=<MAKO FG files> rollback_suite.py run --only net_ts_lead_fg2` (Vulkan GPU; set `fg`, not in `all`: run it by hand when time sync, the vertical sync wait or frame generation pacing changes) |
| A copy that runs ahead in a fight that dropped from 60 to 30 is slowed | `rollback_suite.py run --only net_ts_lead_drop30` |
| HD text: two labels with the same text both stay sharp when one of them is redrawn (the "2 / 20" on Quick Battle) | `runtime/tests/run_hle_font_hd.sh` (no game needed) |
| Raising the render scale while a text is on the screen does not read past it (crashed on a phone and a laptop, 27 Dec) | the same test; fails with `PSPRECOMP_TEXT_SCALE_OLD=1` |
| Graphics > Benchmark | `runtime/tests/test_quality.cpp` (the advice). On a device: `benchmark_start=1` in a test settings.ini and `PSPRECOMP_TEST_BENCH=01` (keeps the settings, sends nothing; `PSPRECOMP_REPORT_URL` or `PSPRECOMP_REPORT_DRYRUN` for a test that sends); read the `[BENCH]` lines |
| A Windows laptop's Radeon | Start it on the real screen (`schtasks /create /it`, then `/run`), not over ssh: without a screen its driver loses the device at the first presented picture (`present failed (-4)`), whatever the game does. NVIDIA's does not mind |
| Quality presets, what Automatic picks, the default frame caps by screen | `runtime/tests/test_quality.cpp`, `test_rt_level.cpp` (no game needed). On a device: a 3v3 with `PSPRECOMP_TEST_QUALITY_CYCLE=8:auto;low;medium;high;ultra`, `PSPRECOMP_TAGTEAM_NOBANTER=1`, every fighter acting; read the `[QCYCLE]` lines |
| Automatic quality: the limit by screen, learning from fights, the one-time switch after the update | `runtime/tests/test_quality.cpp` (limit and rules). On a device: a settings.ini with `quality=ultra`, `ssao=1` and `auto_level=1,5,0,1,<graphics chip> <limit>x`, `PSPRECOMP_TEST_AUTO_ONCE=1 PSPRECOMP_TEST_AUTO_LEARN=1`, and a script that ends a fight after 30 s (`poke cpu 10B0 1`): the log says "Quality is Automatic from here on", then `[AUTO] fight: ... Low -> Medium`, and the message is on the screen |
| The game's text stays whole under FXAA, and "Restart now" starts the game with the player's own launch options (26 Dec, Deck: fuzzy text after a restart for Frame Generation) | `tools/text_restart_check.py --work W --out DIR` (GPU; `PSPRECOMP_FXAA_OLD=1` / `PSPRECOMP_RESTART_ENV_OLD=1` in the environment each fail it) |
| Teams with rotation: a CPU seat back from the line shows both its fighters on its result row | `tagteam_test.py --only mp_rotate_teams` (`--env PSPRECOMP_TAGTEAM_ROTTAGROW_OLD=1` fails it) |
| Install on a Windows with another code page (Japanese, #261): UTF-8 output of the recompiler does not end the build script | `tests/run_winutf8_test.sh DIR` (wine; DIR = the Windows release's Python, unpacked). 25 Dec, a real Windows 11 with that Python on code page 932 (an `activeCodePage` ja-JP manifest): the old way ends with #261's error, the new one gets through |
| Android: a crash from an earlier run is not reported for a power loss | ctest `exit_record` |
| The model memory a battle left behind is freed at the next setup, and its sound banks leave the registry | `tagteam_test.py --only sp_battle_reset` (`PSPRECOMP_TAGTEAM_NOPOOLSWEEP=1` or `PSPRECOMP_TAGTEAM_VBANKFREE_OLD=1` fails it) |
| A tag extra's pad slot is let go when its battle ends (its memory belongs to the next battle) | `tagteam_test.py --only sp_battle_reset` (`PSPRECOMP_TTLOCK_STALEPAD_OLD=1` fails it) |
| The MODEL_MANAGER heap (retail 0x39400 B at 0x09944510, ~20 KB free after a tag setup) has room for many mid-battle loads: FFA of four with two call-ins, every [MEMSUM] line leaves 64 KB free, no alloc FAILED, and the 16 KB manager heap made inside it is enlarged too (21 Dec evening: tag-ins without effects) | `tagteam_test.py --only sp_mgrheap_room` (fails with `PSPRECOMP_TAGTEAM_SMALLMGR_MOVED_OLD=1` or `PSPRECOMP_TAGTEAM_MGRHEAP_OLD=1`; the OBJDATA and texture overflow heaps have room for 26 more characters, fails with `PSPRECOMP_TAGTEAM_OBJDATA_OLD=1`) |
| Online FFA: a slot fighter who is out for good (HP 0) does not stop the prediction for the rest of the match (21 Dec) | `tagteam_test.py --only mp_rb_ffaout_predicts` (fails with `PSPRECOMP_TTRB_FINISH_FFAOUT_OLD=1`) |
| Online FFA: a tag-in with an extra index past 3 gets a free camera slot, so its player's camera works (21 Dec) | `tagteam_test.py --only mp_extra_late_camslot` (fails with `PSPRECOMP_TAGTEAM_CAMSLOT_IDX_OLD=1`) |
| Feral Chaos' Regnum Dei in a 2v2: the fighters outside the burst stand on the stage with their normal camera and the stage drawn during the timed battlefield, Nexus Ultimus follows, and they are parked again for it (21 Dec evening: white world on the others' screens) | `tagteam_test.py --only sp_exb_field_view` (fails with `PSPRECOMP_TAGTEAM_EXBFIELDCAM_OLD=1` or `PSPRECOMP_TAGTEAM_EXBFIELDNEXUS_OLD=1`) |
| Online FFA of three: no character's sound bank is registered twice, and the bank watch leaves a queued call-in's banks to its link (21 Dec: Kain tagged out and back in played stale sounds) | `tagteam_test.py --only mp_snd_prelink` (fails with `PSPRECOMP_TAGTEAM_SNDPRELINK_OLD=1`) |
| Texture cache: an evicted texture's storage is reused for the next one of the same size (#225 memory growth); FFA of four with a 160-slot test cache | `tagteam_test.py --only sp_tex_reuse` (fails with `PSPRECOMP_TEX_REUSE_OLD=1`) |
| Online FFA, rules with no equipment (lobby rules 2): the Opponent Info page shows every fighter without equipment (2 copies + 2 CPUs) | `tagteam_test.py --only mp_oppinfo_rules` (fails with `PSPRECOMP_OPPINFO_RULES_OLD=1`) |
| Online FFA with tag-ins, rules with no equipment: the result booking leaves every character's gear and learned abilities in the save alone; a second run damages every record and the guard puts them back (2 copies) | `tagteam_test.py --only mp_save_loadout` (run 1 fails with `PSPRECOMP_TAGTEAM_SAVEREC_OLD=1`, run 2 with `PSPRECOMP_LOADOUTGUARD_OLD=1`) |
| No character wears an item the save does not own: a test item nobody owns, put on all 31, is taken off and nothing else | `tagteam_test.py --only sp_own_gear` (in `--baseline`; fails with `PSPRECOMP_OWNGUARD_OLD=1`) |
| Online FFA: one player cannot take the same fighter as main and tag-in (3 copies) | `tagteam_test.py --only mp_ffa_dup_pick` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_FFADUP_OLD=1` makes it fail) | ~2 min |
| Online FFA / 2v2: the human who drives an extra can cycle the lock with L, the same on every copy (3 copies) | `tagteam_test.py --only mp_extra_lock_ffa,mp_extra_lock_2v2` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_EXTRAL_OLD=1` makes the FFA one fail; the 2v2 one is a guard only) | ~2.5 min each |
| Online FFA (18 Dec, #232 step 1): the machine that drives an extra is retail's local player on that extra: its own camera behind it (not the spectators' chase camera), its lock-on ring, the walk going into the screen. Cause: retail marks one local player (+0x5B0 bit 2 + camera controller +0x125, FUN_08B2EF44 on bs+0x54's slot fighter) and that was the clamped slot fighter on the 3rd machine; `local_player_mark` moves it | `tagteam_test.py --only mp_extra_driver` (in `--baseline`; 3 copies on Order's Sanctuary, A and C hold the stick up then press L twice; `[LOCALPL]`, `[XVIEW]` walk vs shown view cos > 0.9, shown camera slot = the extra's; `--env PSPRECOMP_TAGTEAM_LOCALPL_OLD=1` fails; copy A logs no `[LOCALPL]` (the camera mark moves once, retail's intro shots stay); `[HUDLOCAL]` on C: the HUD's left panel is its extra, `PSPRECOMP_TAGTEAM_HUDLOCAL_OLD=1` draws both panels on the right; `[HUDSIDE]`: the HUD's own side is the extra's side 1, so Lightning's paradigm "COM" stays on her own panel, `PSPRECOMP_TAGTEAM_HUDSIDE_OLD=1` fails; the panel frames / assist gauges are checked by eye on drive_C_walk_C.png) | ~2.5 min |
| Online FFA of six humans (18 Dec, #232): all six fight (the second extra of each side was dropped: `fighters_per_side` 2 from the mode byte), copies C..F each drive an extra with their own camera, mark, HUD panel | `tagteam_test.py --only mp_six_fighters` (in `--baseline`; 6 copies, `--drive-delay 40` past the six banters; `--env PSPRECOMP_TAGTEAM_SIXFFA_OLD=1`: E and F only watch; `PSPRECOMP_TAGTEAM_LOCALPL_OLD=1` fails it). Run it alone: 15 copies at once starved the GE (500 ms DrawSync waits) | ~8 min |
| Online FFA (19 Dec, #232 review): the machine whose extra is KO'd for good hands retail's local-player mark back to its bs+0x54 slot fighter, so it spectates as before (the mark stayed on the parked body and the game showed that body's camera) | `tagteam_test.py --only mp_extra_ko` (in `--baseline`; 3 copies, `PSPRECOMP_TAGTEAM_KOLIST=extra1:16`; `[LOCALPL]` "(slot fighter ...) now" after `[KOLIST]` on C; `--env PSPRECOMP_TAGTEAM_LOCALPL_KO_OLD=1` fails it). Not covered by a check (view only, no scenario found): `PSPRECOMP_TAGTEAM_HUDSIDE_XSLOT_OLD=1` (HUD side of a slot fighter on the other side than bs+84: FFA has no KO swap, team mode gives the side-1 extra's machine bs+84 = 1), `PSPRECOMP_TAGTEAM_CAMHUMAN_OLD=1` (the camera manager's foe follows bs+84's slot fighter, not this machine's extra). camera.cpp's view-slot stride (0x30 -> 0xB0) has no opt-out: it is used by the `PSPRECOMP_TAGTEAM_VIEW_SLOTCAM` test aid only | ~3 min |
| HUD (19 Dec, #232, user: "Only lightning should have this"): Lightning's paradigm label (COM / RAV / MED) is shown only while her panel shows her; a panel showing a lock target (another fighter) hid it. Retail's panel step FUN_089E4EE0 sets the label only for Lightning and never hides it; `parapanel_hook` hides the sprite (FUN_088D9CFC) while the panel's fighter is not her, shows it (FUN_088D9CD8) when she is back | `tagteam_test.py --only sp_paradigm_label` (in `--baseline`; offline 2v2, Lightning the CPU, char 30 her partner, `PSPRECOMP_TAGTEAM_TESTLOCKOTHER=6`; `[PARADIGM] ... hidden`; `--env PSPRECOMP_TAGTEAM_PARADIGM_OLD=1` fails it) | ~1 min |
| Online FFA rollback (19 Dec, #232 review): a re-simulated frame of the extra's KO moves the local-player mark again (it follows battle state), so the undo of that frame leaves nothing behind | `tagteam_test.py --only mp_extra_ko_rb` (in `--baseline`; mp_extra_ko with rollback on, `MISPREDICT=3 DEPTH=4` so the KO frame is re-simulated; the mark is moved to the slot fighter again after the re-simulation; no fix, so no opt-out) | ~3 min |
| Tag rollback: the first pass after tracking (re)starts delivers no frame and makes no record (19 Dec, xdev team2 DESYNC at a KO finish's end) | `tagteam_test.py --only mp_rb_firstwait` (in `--baseline`; A restarts tracking at frame 600 with `PSPRECOMP_ROLLBACK_TEST_RESTART=600`, B stalls 3.5 s there; `--env PSPRECOMP_ROLLBACK_FIRSTWAIT_OLD=1` makes it fail: DESYNC at frame 601) |
| Tag rollback in a summon cut-in keeps the hold's own scene filter 2 / 2 (19 Dec, xdev team3 shared save: battle_clock split after a summon) | `tagteam_test.py --only mp_rb_summon_tt` (in `--baseline`; side 1 gets stone 18 by `PSPRECOMP_TAGTEAM_TESTSTONE=18,18`, slot 1 asks from lock-step frame 560 on until the game takes it, by `PSPRECOMP_NETLINK_TEST_SUMMON=1:560` (in tag battles too), B stalls 4 s 40 frames later, `PSPRECOMP_TTRB_TEST_STALL=summon+40:4000`; `--env PSPRECOMP_ROLLBACK_LOADRESIM_HOLD_OLD=1` makes it fail: DESYNC at frame 601, battle_clock) |
| Rollback: a re-simulated pass runs the battle scene list with the filter its original pass ran it with when either is the loading loop's wait value 0x10 / 0x10 (19 Dec, xdev team3 shared save on f09da8d6) | `tagteam_test.py --only mp_rb_scenewait` (in `--baseline`; both copies run frame 600's live pass with the wait value by `PSPRECOMP_ROLLBACK_TEST_SCENEWAIT=600`, A forces rollbacks every 601 frames; `--env PSPRECOMP_ROLLBACK_SCENEREC_OLD=1` makes it fail: DESYNC at frame 601) |
| Rollback: a frame delivered in the loading loop right after a loading-loop rollback gets its call of the global step / slow-motion task (19 Dec, relay tag2_relay_bad / ffa_relay_worst and xdev7 3v3: battle_clock 1.85 apart after a hit stop) | `tagteam_test.py --only mp_rb_loadstep` (opt-out `--env PSPRECOMP_TTRB_LOADSTEP_OLD=1` fails) |
| Online tag / FFA: a frame delivered in the loading loop gets its UI update too (HUD animations that decide gameplay: Kain's EX Burst icon, the summon cut-in) | `tagteam_test.py --only mp_rb_loadui` (fails with `PSPRECOMP_TTRB_LOADUI_OLD=1`) |
| ... and gets it before the battle scene, as in a normal pass (a summon cut-in ended one frame later on that copy) | `tagteam_test.py --only mp_rb_loadui_order` (fails with `PSPRECOMP_TTRB_LOADUI_LATE_OLD=1`) |
| Rollback at 30 Hz logic (copy A at 90 fps, as the Deck): that run-now step call gives the gameplay step, not a new pacing decision (20 Dec Deck tag-in: DESYNC, the clock one step of 2.0 behind). The only harness check with 30 Hz logic on | `tagteam_test.py --only mp_rb_loadstep90` (opt-out `--env PSPRECOMP_TTRB_LOADSTEP30_OLD=1` fails when the pacing decision is drawn, 2 of 3 runs) |
| A slow host (20 Dec, user: under 30 fps): the lock-step holds every copy to it (the game slows down as on the PSP, NETSYNC clean) and every copy shows the SLOW icon (top-right, next to LAG / DELAY: the lock-step frames of the last 2 s under 26 a second). Test aid `PSPRECOMP_TEST_FRAME_FPS=<fps>` caps a copy's frames in a battle | `tagteam_test.py --only mp_net_slowhost` (~3.5 min; `--env PSPRECOMP_NETSPEED_ICON_OLD=1` fails it) |
| Two players behind one router (21 Dec): the direct path moves to the LAN address and stays there (two copies through a local relay, both reporting this machine's LAN IP with `PSPRECOMP_ADHOC_TEST_LANIP`) | `tagteam_test.py --only mp_direct_lanpref` (`--env PSPRECOMP_ADHOC_LANPREF_OLD=1` fails it) |
| The same when the path comes up before a copy has sent its LAN address (28 Dec) | `tagteam_test.py --only mp_direct_lantell` (in `--baseline`; `--env PSPRECOMP_ADHOC_LANTELL_OLD=1` makes it fail) | ~1.5 min |
| A fight at a ping of 700 ms runs at full speed (28 Dec): a copy may have a second of its frames unconfirmed, not half a second | `tagteam_test.py --only mp_net_farping` (fails with `--env` `PSPRECOMP_TTLOCK_WINDOW16_OLD=1`, `PSPRECOMP_TTRB_DEPTHWAIT_OLD=1` or `PSPRECOMP_TTRB_DELAY_PING_OLD=1`: 18 to 23 frames a second, on any machine) |
| The icons name who causes them (21 Dec, user): a short name under LAG / DELAY / SLOW, SLOW = the player this copy held most passes for, or YOU when it held under 6 in 2 s (the slow one holds for nobody) | `tagteam_test.py --only mp_net_slowhost` (the slow host A logs `SLOW blame: YOU`, B names another; `--env PSPRECOMP_NETICON_BLAME_OLD=1` fails that part) |
| The SLOW icon and its name in lock step (21 Dec, review): host 24 fps, the other copy 30 fps, rollback off | `tagteam_test.py --only mp_net_slowhost_ls` (fails with `--env PSPRECOMP_NETICON_BLAME_OLD=1`) | ~4 min |
| One unread side channel cannot starve the others (20 Dec, user: disconnect at Cross on Opponent Info: the Deck's queue held 4096 unread roster messages, the ready barrier's were dropped). Test aid `PSPRECOMP_ADHOC_TEST_SIDEFILL=<chan>` | `tagteam_test.py --only mp_net_sidefill` (~75 s; `--env PSPRECOMP_ADHOC_SIDEQ_OLD=1` fails it) |
| A machine that drives an extra: its own big panel has its portrait star frame, assist gauge and EX gauge frame (20 Dec, Deck / RP6: "everything is shifted"); no `[ACOSLOG]` by default | `tagteam_test.py --only mp_extra_hud` (~85 s; `--env PSPRECOMP_TAGTEAM_HUDWIDGET_OLD=1` or `PSPRECOMP_TT_ACOSLOG_OLD=1` fails it) |
| A rollback at 30 fps finds the last list drawn and does not wait for the GE (28 Dec, a phone: 6.5 ms per rollback) | `tagteam_test.py --only mp_rb_list_lead` (in `--baseline`; `net_100` with lists 4 ms longer; ~130 s; `--env PSPRECOMP_ROLLBACK_LISTLEAD_OLD=1` fails it) |
| Rollback render cost: after a restore only an old list or a target in a put-back line is walked (20 Dec, the Deck online: every live list's targets were walked for the rest of the battle, +40-80 % render time) | `tagteam_test.py --only mp_rb_gewalk` (~105 s; `--env PSPRECOMP_GE_LIVE_WALK_EVERY_OLD=1` fails it) |
| Tag-in record and bench bar (20 Dec, user: Terra tagged in at Lv 1 had L100 HP, the tag menu's bar looked low at full HP): every rebuild names its driver, the bench max is read before the rebuild | `tagteam_test.py --only mp_ffa_tagin_level,mp_ffa_tagin_level_ko` (~85 s each, 3 copies; `--env PSPRECOMP_TAGTEAM_TAGINBLK_OLD=1` fails both, `PSPRECOMP_TAGTEAM_BENCHMAX_OLD=1` fails the first) |
| Analog stick and rollback (20 Dec, user: the Deck under 30 fps when players move with the stick, not with the keyboard): the sent heading has hysteresis | `tagteam_test.py --only mp_rb_analog_wobble` (~150 s; `--env PSPRECOMP_TTLOCK_HEADING_HYST_OLD=1` fails it) |
| Extra fighters walk with the stick's real angle online (20 Dec, user: the RP6 driving an extra walked 8-way) | `tagteam_test.py --only mp_extra_analog` (~85 s; `--env PSPRECOMP_TTLOCK_HEADING_EXTRA_OLD=1` fails it) |
| Same fighter on 3 seats: 3 different outfits, the same on every copy; another player's row shows his own level (20 Dec) | `tagteam_test.py --only mp_ffa_mirror` (~80 s; `PSPRECOMP_TAGTEAM_LOOKMODEL_OLD=1` / `LVBEACON_OLD=1` fail it) |
| Short battle intro (20 Dec, the host's Movie at Battle Start: Short): banters before the vs display, the extra driver's HUD agrees | `tagteam_test.py --only mp_short_intro` (~85 s, needs the user's laptop save in `~/dissidia/saves/laptop/ms0` or `TT_SHORT_SAVE`; `PSPRECOMP_TAGTEAM_BANTER_VSSHOT_OLD=1` / `PSPRECOMP_TAGTEAM_HUDPLAN_EARLY_OLD=1` fail it) |
| BANTER INTRO host setting (20 Dec): the host's lobby value is every machine's intro length (On: long with banters, Off: short, no banters at all) | `tagteam_test.py --only mp_banter_host` (~90 s, host on the laptop Short save, default On: all long) and `mp_short_intro` (Off; `TT_SHORT_SAVE=<work>/ms0` runs it from a Long save); `PSPRECOMP_TAGTEAM_BANTERHOST_OLD=1` / `PSPRECOMP_TAGTEAM_SHORTBANTER_OLD=1` fail them |
| A room host that closes its room drops the host flag once it searches; a host whose room starts keeps it (20/21 Dec, two HOSTs; the FFA showing Party Select) | `tagteam_test.py --only mp_room_host_leave` (~100 s; `PSPRECOMP_TAGTEAM_ROOMHOSTLEAVE_OLD=1` fails the leave case, `PSPRECOMP_TAGTEAM_ROOMHOSTSTART_OLD=1` the start case) |
| Five players online, everybody with a tag-in: the fifth's has no row in retail's table and still shows, comes in and has its owner's record (5 copies) | `tagteam_test.py --only mp_ffa_rowless` (fails with `PSPRECOMP_TAGTEAM_ROWLESS_OLD=1`, and with `PSPRECOMP_TAGTEAM_STAGE5_OLD=1`: four of the five on the stage) |
| Eight players in a Free-for-all: all pick, six fight, the two waiting come in, the same on every copy (8 copies) | `tagteam_test.py --only mp_ffa_queue` (fails with `PSPRECOMP_TAGTEAM_FFAQUEUE_OLD=1`) |
| A player and then the room's host forfeit a Free-for-all of four: the other two stay linked and in sync | `tagteam_test.py --only mp_ffa_forfeit` (fails with `PSPRECOMP_TTPAUSE_LINKCHECK_OLD=1`) |
| An extra fighter is built from its driver's own record on every machine (21 Dec, extra's HP 1000) | `tagteam_test.py --only mp_extra_level` (~80 s; `PSPRECOMP_TAGTEAM_BLKID_OLD=1` fails it) |
| No getenv call site is hot (21 Dec, Deck profile): debug flags read once per call site (ENV_HOT) | `tagteam_test.py --only getenv_hot` (~90 s, Linux + gcc; `PSPRECOMP_ENVONCE_OLD=1` fails it) |
| A member dropping on the setup screen: retail's "A member has disconnected" dialog is confirmed for the player (20 Dec, RP6 stuck) | `tagteam_test.py --only mp_link_lost_dialog` (~170 s; `PSPRECOMP_TAGTEAM_LINKDLG_OLD=1` fails it) |
| Circle on the online players screen opens our "Leave the room?" (stay / leave, host and member; another player drops while it is open) | `tagteam_test.py --only mp_leave_dialog` (`PSPRECOMP_TAGTEAM_LEAVEDLG_OLD=1` fails it) |
| The room screens' title says "Tag Team Battle" / the picked mode over retail's title picture; the plain Group Battle keeps its own | `tagteam_test.py --only mp_room_title` (~115 s; `PSPRECOMP_TAGTEAM_ROOMTITLE_OLD=1` fails it) |
| The host gives the CPUs their fighters and jobs (Triangle on a CPU row = its panel) in the online Free-for-all, in Custom with 2 fighters a player and in Team 2 vs 2 | `tagteam_test.py --only mp_ffa_cpu_pick` (`PSPRECOMP_TAGTEAM_CPUPANEL_OLD=1` or `PSPRECOMP_TAGTEAM_FFACPUPICK_OLD=1` fails it) |
| After a match the host's DONE waits for a new READY of everybody (the last match's does not count) | `tagteam_test.py --only mp_ready_used` (`PSPRECOMP_TAGTEAM_READYUSED_OLD=1` fails it; test aid `PSPRECOMP_TAGTEAM_TEST_READYKEEP=1` = this copy keeps its READY after the match) |
| Battle HUD GPU sprites with 3 players moving (20 Dec, Deck fps) | `tagteam_test.py --only mp_hud_sprites` (~85 s; at most 2.5 new sprites a frame on A and B; `PSPRECOMP_MENU_ANCHOR_OLD=1 PSPRECOMP_NETBADGE_PULSE_OLD=1 PSPRECOMP_LOCKIND_STEPS_OLD=1` fail it) |
| 1v1 rollback: the battle age is rollback state (19 Dec, #224): a re-simulated frame starts with the clock its first pass had, and the clock goes on through a cut-in (28 Dec; `PSPRECOMP_ROLLBACK_AGEHOLD_OLD=1` fails that) | `tagteam_test.py --only mp_rb_age_resim` (in `--baseline`; mp_fast plain, `ROLLBACK_FORCE=7` + `STARTDIFF=1`: >= 20 rollbacks, no `host-side bytes ... differ` line; `--env PSPRECOMP_ROLLBACK_AGE_OLD=1` makes it fail) |
| Tag / FFA rollback: every re-simulated frame starts with its first pass's host state (19 Dec, #224 / #228 / #233: the host-state audit) | `tagteam_test.py --only mp_rb_tt_hostexact` (in `--baseline`; Teams 2v2 and a 3-copy FFA, 120 s each, `ROLLBACK_FORCE=7 FORCE_HOSTONLY=1 STARTDIFF=1`: >= 20 rollbacks, no host difference, no differing check; a failure names the field as `[STARTDIFF]   field: tagteam.cpp:LINE call N on the line`; `--env PSPRECOMP_TTRB_AUDIT19_OLD=1` makes it fail) |
| A new global / function static in the battle hooks has a rollback class (19 Dec) | `python3 tools/rb_hoststate_check.py` (no game; rows in `docs/rb_hoststate.tsv`: SIM must go into `ttser::all`; `--list` prints the scanned names) |
| Online Teams (19 Dec, #232 review): a waiting player called in mid-battle as an EXTRA gets the local-player mark and side 1's HUD panel on his machine, though his HUD was built at time 0 with no extra planned | `tagteam_test.py --only mp_rotate_callin` (in `--baseline`; 6 copies, teams A C E / B D F, 4 on the stage, `KOLIST=extra1:14`: F's player comes in ~34 s; `[ROTATE]` comes in, `[LOCALPL]` (extra) now, `[HUDLOCAL]` side 1 on F; NETSYNC 0; `--env PSPRECOMP_TAGTEAM_LOCALPL_OLD=1` fails it) | ~4 min |
| Online FFA (19 Dec, #232, "extras need to be fully feature complete"): a human-driven extra's assist is its DRIVER's own pick (his record in the lobby's party data table, set + 0xB8 / 0xB9), not this machine's character data (which gave every extra the slot's retail assist file), and his L + Circle calls it in | `tagteam_test.py --only mp_extra_assist` (in `--baseline`; 3 copies, `--press C:14:100,2100:250` = L then L + Circle, gauge 10000 by `GAUGESET=extra1:8:-1:10000`; `[XAS]` "its driver's own assist pick", the `[own]` assist actor, `[XASDMG]` hits on C after the press, the same on every copy, NETSYNC 0; `--env PSPRECOMP_TAGTEAM_XASPICK_OLD=1` fails it). The Brave assist is L + Circle (HP assist L + Square): the earlier notes that headless pads never call an assist pressed R + Circle (the summon) | ~2.5 min |
| CPU fighters get a random assist, the same on every copy, and keep it all match (22 Dec, user) | `tagteam_test.py --only sp_cpu_assist,mp_rb_cpu_assist` (2 or more own assists, both copies the same fighters / assists / times, NETSYNC 0; `--env PSPRECOMP_TAGTEAM_CPUASSIST_OLD=1` fails both) | 20 s / 4 min |
| A repair stays small after a tag-in: by-design differences are learned again (23 Dec, user: the match with the RP6 on mobile data could not be repaired) | `tagteam_test.py --only mp_rb_relearn` (B learns after the tag-ins, a repair at frame 2100, after the tag-ins' file loads, is done, NETSYNC 0; `PSPRECOMP_ROLLBACK_RELEARN_OLD=1` fails it) |
| A CPU without any assist does not stop the prediction every 2 s (22 Dec, Deck slow in a full FFA) | `tagteam_test.py --only mp_rb_xas_nofile` (`TEST_NOSLOTFILE=1`: as if no slot fighter had an assist; each copy asks 1..6 times, NETSYNC 0; `--env PSPRECOMP_TAGTEAM_XASNONE_OLD=1` fails it) | 4 min |
| Assist Off: an extra whose character has no assist file does not stop a 2v2 with rollback every 2 s (30 Dec) | `tagteam_test.py --only mp_rb_xas_ahead` (`TEST_NOOWNFILE=1`: as if every extra were such a character; each copy asks 1..6 times, holds < 500 ms for assist changes, NETSYNC 0; `--env PSPRECOMP_TAGTEAM_XASNONE_FORCED_OLD=1` fails it) | 4 min |
| Textures share memory blocks (22 Dec, laptop: AMD on Windows wants one block per texture, limit 4096; 31 textures failed in one FFA and drew white) | `tagteam_test.py --only sp_tex_blocks` (`PSPRECOMP_VK_TEST_OWNBLOCK=1`: this driver acts like it; fewer than 60 `[VKMEM]` blocks, no failed image; `--env PSPRECOMP_VK_OWNBLOCK_OLD=1` fails it: 980) | 20 s |
| The data archive is read once in the background (22 Dec, Deck on an SD card: a tag-in's character load froze up to 504 ms in file reads) | `tagteam_test.py --only sp_readahead` (drops PACKAGE.BIN from the page cache; 95 % of it must be in memory after a fight; `--env PSPRECOMP_READAHEAD_OFF=1` fails it: 4 %). Log: `[IO] read ahead`. Not on Windows or with less than 6 GB of RAM. Installed mods' models (`.gmo`) are read the same way when they are at most an eighth of the RAM (26 Dec: a partner's NT model from the SD card took 198 ms) | 30 s |
| Fast `memcmp` / `bcmp` in the zig builds (22 Dec: zig's support library compares one byte at a time, 10 % of the Deck's render thread with six fighters) | ctest `memcmp` (`runtime/tests/test_memcmp.cpp`: every size and offset right, at least 6 GB/s). It must fail in a zig build with `-DPSPRECOMP_FASTCMP=OFF` (2-4 GB/s) and pass with it ON (Linux 36, Windows 31). Deck, six fighters: 54 -> 60 fps |
| Wild vertex index (22 Dec: a display list left over from an undone frame pointed the indices at other data; an index of 0xFFFFFFFF wrapped the vertex count to 0, passed the RAM check and crashed the game, desktop fight emit6 r8) | ctest `ge_vertex_tests` (`runtime/tests/test_ge_vertex.cpp`, `test_wild_index_is_refused`). With `PSPRECOMP_GE_IDXWRAP_OLD=1` it must segfault. The rollback suite counts a game that ends with code 134-136 or 139 as a crash |
| Shadow-capture workers are woken once per 8 waiting jobs (22 Dec, Deck: every fighter draw woke all of them) | `tagteam_test.py --only sp_capture_wake` (fewer than 1 wake-up in 8 jobs; worker captures equal the inline ones). `--env PSPRECOMP_CAPTURE_WAKE_OLD=1` must fail. |
| Ray tracing: the stage's fixed draws are remembered from frame to frame (22 Dec, #255) | `tagteam_test.py --only sp_rt_memo` (needs a GPU with ray query: the desktop or the Deck, not this host's GTX 1660; every remembered effect / mask result equals a fresh one). On the desktop it runs in a hidden gamescope display, as every check that sets `PSPRECOMP_RENDERER=vulkan` (`battle_test.py`). `--env PSPRECOMP_RT_MEMO_OLD=1` must fail |
| The camera of a fighter parked off the stage does not sweep the stage (22 Dec, Deck online: 5 -> 33 ms of game thread for the rest of the match once a player was out) | `tagteam_test.py --only sp_cam_jump` (no camera sweep over 100 m; 1.4 km before). `--env PSPRECOMP_TAGTEAM_CAMJUMP_OLD=1` fails it. Who sweeps, how far, how long: `PSPRECOMP_TAGTEAM_SWEEPLOG=1` |
| A wall between your own turned camera and your fighter fades to see-through (25 Dec) | `tagteam_test.py --only sp_wall_fade` (`[VBFADE]` lines). `--env PSPRECOMP_CAM_BLOCKER_FADE_OLD=1` fails it |
| The side panels' numbers stay a fighter's for the whole battle (25 Dec) | `tagteam_test.py --only sp_panel_numbers` (a 3 vs 3 with KOs: your side 2 and 3, the foes 4 to 6) |
| The start-spot search tests the best-scored spots first (22 Dec, Deck: 0.2 s freeze as a six-fighter FFA's extras spawn) | `tagteam_test.py --only sp_spawn_scan` (no search needs 40 or more walk tests; ~180 before, the same spots). `--env PSPRECOMP_TAGTEAM_SPAWNSCAN_OLD=1` must fail |
| Online FFA (19 Dec, #232, extras feature-complete): a human-driven extra summons. Retail's summon step FUN_08A233AC sets the "may summon" byte +0x12A9 for the two slot fighters only; `sumflag_hook` sets it for every started extra from his own stone and uses, so his R + Circle asks for the summon and the per-member path (sum_track) plays his stone | `tagteam_test.py --only mp_extra_summon` (in `--baseline`; 3 copies, `TESTSTONE=15,18`, `--press C:14:200,2200,200:300` = R, R + Circle, R; `[XSUMFLAG]` may summon, `[SUMSTONE]` entry rebuilt for the extra (stone 18), his use spent and his summon started, the same on every copy, NETSYNC 0; `--env PSPRECOMP_TAGTEAM_XSUMFLAG_OLD=1` fails it) | ~2.5 min |
| Online FFA (19 Dec, #232, extras feature-complete): a human-driven extra's EX Mode (R + Square) and EX Burst (an HP attack in EX Mode). No fix was needed; this pins it | `tagteam_test.py --only mp_extra_exburst` (in `--baseline`; 3 copies, EX gauge 10000 by `GAUGESET=extra1:8:10000:-1`, R + Square at 14 s, then Square every 1.5 s; `[EXMODE]` EX Mode on for C's extra and an EX Burst with it as the attacker at the same battle time on every copy, NETSYNC 0; no opt-out) | ~2.5 min |
| Online Teams (19 Dec, #232, user: "desktop and deck cannot change targets", "when onion knight tagged in, it got stuck again"): the two slot fighters are team mates, so no slot fighter is a foe. (1) The aim fix took the slot fighters for CPUs at 5.5 s (pad mode not set yet) and LOCK_SET them: the override +252 held the lock and retail's L handler does nothing while it is set. (2) On one L press retail's own button step and the tag cycle's step both ran, against the foe word that the first had just moved, so lock and target ended on different foes | `tagteam_test.py --only mp_teams_lockcycle` (in `--baseline`; 3 copies, Teams 0,1,0,1 + a CPU, retried until seat 1 is the extra's driver; L every 2 s on every copy; both slot-fighter copies: the lock moves between both foes, lock / target / foe agree after every press, +252 0; the overhead bars over the foes on both slot-fighter copies (`[OVERHEAD]`); NETSYNC 0). `PSPRECOMP_TAGTEAM_AIMSLOT_OLD=1`, `PSPRECOMP_TAGTEAM_CYCBASE_OLD=1` or `PSPRECOMP_TAGTEAM_OHMEMBER_OLD=1` (`--env`) fails it; `PSPRECOMP_TAGTEAM_PARKY_OLD=1` fails it only when a fighter spawns on a floor below -20 (not every run: no stage pins it, e.g. stage id 8 spawned at -22 once and at -4 in a pinned run, 19 Dec), so a low-floor regression can pass; during a running freeze-rule EX Burst `off_stage()` keeps the old y < -20 (the burst sinks the outsiders with x / z kept) | ~2.5 min (up to 3 runs) |
| Online FFA: every fighter (extras, tag-ins) wears the outfit its owner picked (3 copies) | `tagteam_test.py --only mp_ffa_onlook` (in `--baseline`; `--env PSPRECOMP_TAGTEAM_ONLOOK_OLD=1` makes it fail) | ~2.5 min |
| Vibration: landed Bravery hits can be felt (0.3+), the assist gauge's own drain does not vibrate, and a 0 % event slider silences that event (offline 1v1) | `tagteam_test.py --only sp_rumble` (in `--baseline`; `--env PSPRECOMP_RUMBLE_BRV_OLD=1` or `PSPRECOMP_RUMBLE_ASSIST_OLD=1` makes it fail) | ~2 min |
| Vibration: every event of a real fight has its cause, every hit on or by the player is felt ([vibration.md](vibration.md)) | `tagteam_test.py --only sp_rumble_detect,sp_rumble_match` (in `--baseline`; `sp_rumble_detect` must fail with `--env PSPRECOMP_RUMBLE_MATCH_OLD=1` (also `GAUGE`, `ASSIST`, `BURST`), `sp_rumble_match` with `GAUGE`; with `MATCH` it fails only when the fight has a Bravery refill) |
| GE after a rollback: a stale line, a state-only re-simulated list or a live list (once a rollback restored state) never CALLs / JUMPs into data (#229 / #236; synthetic self-test) | `tagteam_test.py --only ge_stale` (`--env PSPRECOMP_ROLLBACK_GESTALE_OLD=1`, `PSPRECOMP_GE_RESIM_WALK_OLD=1` `PSPRECOMP_GE_LIVE_WALK_OLD=1` or `PSPRECOMP_GE_WALK_FINISH_OLD=1` makes it fail) | ~30 s |
| FFA walk with a chosen pick order (who takes a party's first row) | `mp_menus.py --mode ffa --battle --n 3 --pick-order 2,0,1` (or `MP_FFA_PICK_ORDER=2,0,1` under `mp_fast.py`) | ~2 min |
| Online link layer after a match (app comes back, rematch, leave room; net owner never 0; no white-screen rescue) | `tools/link_cycle_test.py --work W --kind post\|rematch\|leave --cycles N [--env PSPRECOMP_NET_SIMLAG=100,20,1]`; `tagteam_test.py --only mp_link_cycle` (extended; `--env PSPRECOMP_LINKQUEUE_OLD=1` makes it fail) | ~100 s per cycle (rematch), ~190 s (leave) |
| Crash handling and the crash file (thread, state, faulting `pc`, call stack as `module+offset (symbol)`) | `crash_report_test.py --build <build dir>` (`PSPRECOMP_CRASHBT_OLD=1`: the old crash file, its trace checks fail) |
| Android: swipe the game out of the recent apps and reopen at once (needs a device with the game) | `android_reopen_test.py --serial <adb serial>` (fails without `watch_own_task`, `psp_android.cpp`; opt-out `PSPRECOMP_REENTRY_OLD=1` in the env file) |

- **Online Mode Select walk (11 Dec):** since 9 Dec the Mode Select has 3 rows (Team 2 vs 2, Team 3 vs 3, Free-for-all; Duel and Tag Duel
  removed). `mp_menus.py` matched the logged row against the old kLobbyModes index (ffa = 4), never found it and opened a 3v3 room: every
  mp_menus-walked free-for-all check (`mp_ffa_cpu_damage`, `mp_ffa_group_picks`) timed out on Party Select (`timeout: the players screen on
  every copy`). It now matches the row name in `[ONLINEMS] sel N (<name>)`. `mp_pack_bartz_internet` needs the #208 mod-folder runtime
  (main): `~/dissidia/tt/s2/packmods_bartz` is in that layout since 10 Dec, so the check fails on branches without #208.
- **xdev `--mode ffa` on real devices (11 Dec):**
  - **How it walks:** xdev walks the free-for-all's own online players screen through `mp_menus.ffa_flow`, the flow players see.
    - It sets `MP_FFA_MENU=1` and `PSPRECOMP_TTMENUS_TEST=1`; with that flag the quick start still opens the host's Mode Select.
    - It does not use the old sides flow (`FFAMENU_OLD`), which left the host on "Preparing for online battle...".
    - `MP_FFA_MENU=` (empty) brings the old presses back.
  - **What the walk copes with:**
    - The host's saved lobby can have CPU FILL on, so its fill row already takes the 4th seat; the walk then adds no CPU team.
    - Each member's READY is confirmed by its log line (`free-for-all: READY on`) and retried. After the picks the players screen lets go for about 6 s in every run, local ones too (`[FFAFLASH] overlay gap`), and a press made then is lost.
  - **FIXED 11 Dec: device order mattered.** With `--targets laptop,rp6` (the RP6 is the third human) the fight hung at frame 0, rollback on or off.
    - Copy C starts as a spectator (`own lock-step ... spectator, local player 2`) and drives stream 2 from frame 165, so nobody waited for it at the start.
    - The RP6 loads slowly: when it entered the lock-step the others had passed frame 8, and the 8-word window no longer held the host's frame-0 word (`frame 0: still waiting for <host>'s input`); the others then waited for it at frame 165.
    - Fix: a start barrier in `tagteam_net.cpp` (`start_barrier_ok`). Every copy waits at frame 0 until every group member has heard it (`[TTLOCK] frame 0: waiting for X to enter the battle (start barrier)`, then `start: every member runs the battle after N s`), 30 s at most. `PSPRECOMP_TTLOCK_STARTBAR_OLD=1` = old.
    - Check: `mp_rb_late_start` (the third copy enters 8 s late through `PSPRECOMP_TEST_TTLOCK_LATE_MS=8000`). Locally the old code does not hang; it stalls in the fight at frame 165 (`still waiting for ... (300 waits so far)`), which the check catches.
    - The barrier alone made `mp_div_team2_lag` hang in about every second run: the held copy sampled 9 words ahead and only the newest 8 went out. The real root cause is that a word could leave every packet before a member had it; packets now start at the receiver's want (tag-team.md "Input words never fall out of the packets"). Check: `mp_div_team2_mute`.
  - **FIXED 11 Dec: line-up level labels.** The TTVS line-up level label (`L100` vs `L1`) of a human's main could differ between copies (`TTVS line-up differs`); the fight itself was the same.
    - Cause: `adj_level_of(ch, who)` took every other machine's rows when the owner is not "You", and a team mate's save (the team's rows are shared) lent its adjusted level.
    - Fix: a named card uses only the owner machine's owned rows (`own_mask`). `PSPRECOMP_TAGTEAM_ADJLV_OWNER_OLD=1` = old. Check: `mp_adjlv_owner`.
  - **FIXED 11 Dec: 2v2 internet runs split on `fighter0.block300` at frames 751-755 (2 of 5 runs, while slot 0 was rebuilt for the next member).**
    - The differing word: actor +0x3C4 (`CF1F00CC` vs `AA000009`), found with `PSPRECOMP_NETSYNC_RING=1`. Its writer (`PSPRECOMP_NETSYNC_ACTWATCH=0:3C4:700`, lock-step): the ground step `FUN_0883B470`, which asks the floor query `FUN_088976E4(world, out, pos, 0x22, ..)` with `out` a fresh 0x30-byte struct on its stack and copies out+0x2C (byte and bits 16..20) and out+8 (byte) to +0x3C4 / +0x3C6 / +0x3C7.
    - Cause: on a miss (no floor; the rebuilding fighter stands at (0,0,0)) the query leaves `out` untouched, so each machine stored its own guest stack leftovers. This is also the source of the "uninitialised FPU" upper half of +0x3C4 seen since 26 Nov (the netcode check still masks that half and the rebuild frames; with the source fixed those masks can go after a soak).
    - Fix: `framerate.cpp` `floorq_hook` clears `out` before the query (first only when called from `FUN_0883B470`, since 29 Dec for every caller; as the query's own collision-off path does); a hit overwrites it as before. `PSPRECOMP_FLOORQ_CLEAR_OLD=1` = old. `PSPRECOMP_FLOORQ_LOG=1` logs the ground-step queries and misses.
    - Check: `mp_rb_floorq_miss` (test hooks `PSPRECOMP_TEST_FLOORQ_MISS=<frame>`: every ground-step query of 4 frames misses on every copy; `PSPRECOMP_TEST_FLOORQ_JUNK=<hex>`: these stack leftovers on one copy).
  - **FIXED 11 Dec: online FFA ended while a fallen CPU's tag-in was still to come (rollback QA, `mp_diverge.py --mode ffa`).**
    - Cause 1: `ffa_keep`'s online branch counted only the fighters on the stage. A fallen extra waiting for its CPU / own tag-in did not keep the match going ("decided: 3 team(s) still in"). Now it counts `ffa_pending_actors` like the single player branch (`PSPRECOMP_TAGTEAM_FFAKEEP_PEND_OLD=1` = old).
    - Cause 2: once `queue_member` queued the tag-in (`CALLIN queued`), it was out of the down records and not an extra yet while its files loaded (`g_late_load` / `g_late_q`), so 0.1 s later "one fighter is left standing" ended the match. `ffa_pending_actors` now counts a queued tag-in through the fighter it replaces (`Late::from`; `PSPRECOMP_TAGTEAM_FFA_LATEPEND_OLD=1` = old).
    - Check: `mp_ffa_pending_tagin`.
  - **FIXED 11 Dec: 2v2 crash after a resync (RP6, `libc: something wrong`).** A resync asked at frame 4388 was answered after the RP6 had loaded a tag-in (frame 4423); applying it rewound across the load, and the new fighter came back as an empty slot.
    - Fix: `rollback.cpp` keeps `load_barrier` (the newest file load, non-gameplay pass or outside-a-pass frame). In tag battles too, neither a rollback nor a resync goes back across it; the resync is `dropped (a file load ran after its frame ...)` and asked again later.
    - `PSPRECOMP_ROLLBACK_LOADCROSS=1` = old. Check: `mp_rb_resync_over_load` (`PSPRECOMP_TEST_RB_RESYNC_OVER_LOAD=800`).
    - The divergence at frame 4388 that started it was seen once and its cause is not known.
  - **FIXED 11 Dec (xdev 2v2 on the rebased build, laptop + RP6): the extras split at frame 1380 and never came back.**
    - Cause of the split: the side's start spot (where a called-in member appears) is the slot fighter's first steady grounded spot, kept by the ground tracker (`ground_track`, host variables). On the RP6 that frame was a guessed one a rollback undid; the tracker kept the guessed spot (0.3 m off), so the third member appeared elsewhere on that copy.
    - Fix: the ground tracker's state is in `ttser::all` (`PSPRECOMP_TTRB_GROUND_OLD=1` = old). Check: `mp_rb_ground_guess` (the host plays every frame with a wrong guess; test hook `PSPRECOMP_TEST_TTRB_GROUND_GUESSED=450` moves samples taken in such frames 0.5 m).
    - Why it never came back:
      - The laptop agreed with the host but differed with the RP6, and asked for a resync too. A member now asks only when it differs with the HOST (`PSPRECOMP_TTRB_RS_ANY=1` = old).
      - Both members dropped the frame-1379 resync over a load, but the host kept serving it (14 s idle limit) and answered every newer request "no record that far back". A dropped / failed resync now sends LEAVE (kind 6), and a player asking for another frame leaves the old session (`PSPRECOMP_ROLLBACK_RS_LEAVE_OLD=1` = old).
      - A resync that would rewind over a load is dropped before anything is fetched (`... (before asking)`; `PSPRECOMP_ROLLBACK_RS_LATEDROP=1` = at the rewind, after a 1 s transfer).
  - **FIXED 11 Dec (xdev FFA, laptop + RP6): the host split at frame 1382, at the match end.**
    - Retail starts its finish on the pass after a fighter's HP reaches 0 (no battle has a time limit). The finish turns the lock-step net object off, which ends the rollback engine: nothing before it can be corrected.
    - The host played the KO frame 1380 on a guess, re-simulated it, then played 1381 on a guess too. The finish started in 1381, and the laptop's real word for it (an attack) never went in.
    - Fix: while a slot fighter is at HP 0 in the battle phase, no frame is guessed, and a frame is delivered only with every earlier word real and no re-simulation pending (`dissidia_tagteam_rb_finish_near`; `PSPRECOMP_TTRB_FINISH_OLD=1` = old). `finstart_hook` logs `WARNING: the match-ending finish starts in a pass with guessed words` if any other path gets there.
    - Test aid: `PSPRECOMP_TTRB_MISPREDICT_KO=1` restricts `PSPRECOMP_TTRB_MISPREDICT` to the HP-0 window. It needs a remote human on a slot fighter (mp_diverge team2 has none: B drives a partner); use `xdev_test.py --all --mode ffa --targets desktop,local`.
  - **FIXED 11 Dec (x19_team3, desktop + laptop + RP6): the extras compare saw only the first 4 extras.** A 3v3 starts with 4 and gets a 5th and more from the call-ins.
    - The host's team mate (the 5th extra) split between t=132.9 and 133.7 s (its `+0x380` flags already differed at the mid-battle KO's finish start); NETSYNC first fired at frame 4271, when that mate took slot 0, about 20 s later.
    - `dissidia_tagteam_extra_actors` now takes the caller's room (`max`); the NETSYNC extras hash and the rollback's resync lines (`struct_line` / `sim_ranges`) ask for every extra. `PSPRECOMP_NETSYNC_EXTRAS4_OLD=1` (all players) = the first 4 only.
    - No regression check: a short test fight has at most 4 extras (a 5th needs a long 4-player FFA or 3v3 with several tag-ins). Manual test hook: `PSPRECOMP_NET_PERTURB=<frame> PSPRECOMP_NET_PERTURB_EXTRA=<n>` moves extra n on one copy; the next frame must report `extras`.
    - The cause of that mate's split is not known yet: only the host (the one gcc build) differed; the laptop and the RP6 (clang) agreed.
  - **OPEN 11 Dec (forced guesses on every frame, `PSPRECOMP_TTRB_MISPREDICT=1`):**
    - team2: once in 4 runs, a brave break of an extra on the copy without guesses read files at that frame and skipped a simulation step there. The host, which met the break only in re-simulations, did not skip it, and the battle clock split by one step. The resync (now working) repaired it.
    - FFA: extras / assist gauge splits around frames 870-920.
    - Same class as the entrance reads (`PSPRECOMP_TTRB_ENTRIO_OLD`): a file read right after an event in a guessed frame.

**Automated runs never publish as real matches to the spectator site.** Every harness that starts a game copy (`battle_test.Game`, `fast_start.py`, `mp_test.Copy` and so mp_fast / mp_diverge / mp_party5 / tagteam_test, `xdev_test.py`, `deck_battle.py`, `android_battle.py`, `tt_remote.py`, `controller_test.py`, `crash_report_test.py`, `ffa_then_2v2.py`, `rollback_suite.py`, `full_regression.sh`) sets `PSPRECOMP_SPECTATE_DEBUG=1`, and the game itself also treats any run with `PSPRECOMP_NO_SAVE` as debug when the flag is unset (`=0` opts out). The server keeps such matches out of the normal history, live list and rankings; watch them at `/watch/?debug=1` (or a local server's `?debug=1`). A NEW tool that launches the game must set `PSPRECOMP_SPECTATE_DEBUG=1` (or `PSPRECOMP_NO_SAVE=1`); details in spectator.md "Debug publishers".

**Single-copy test runs stay off the live party server.** The game's own default is Internet, so `battle_test.py`, `android_battle.py`, `deck_battle.py`, `crash_report_test.py` and `replay_convert.py` write `net_mode=lan` into the settings they start the game with (`battle_test.Game` takes `PSPRECOMP_ADHOC_MODE` when it is set). A NEW tool that writes its own settings must do the same; the log then says `[ADHOC] network: LAN`.

**Extended (release-only) tag-team checks** (`tagteam_test.py --extended`, `full_regression.sh --release`, or by name with `--only`; not in `--baseline`: niche single-player regressions found by hand, each a few `fast_start.py` fights run in parallel; `--env K=V` adds an `_OLD` opt-out to see a check fail; details in tag-team.md "Regression: extended checks"):

| Check | Asserts | ~Time |
|---|---|---|
| `sp_ffa_ko` | (29 Dec: a Random CPU never takes your tag-in, `PSPRECOMP_TAGTEAM_FILLRES_OLD=1` fails it) FFA 4, the human is KO'd by a real lethal hit: KO booked within 9 s (no 12 s stall at 0 HP), one kill cam, no acting at HP < 0, he falls, spectating starts while he waits for his tag-in | 50 s |
| `sp_ffa_tagin` | FFA 4, the human's own tag-in: fast (3.2 s) when the others are out for good, the normal 20 s while others fight; spectating in both | 50 s |
| `sp_lockhold_combo` | FFA, scripted pad: a plain L hold opens the enemy list, L + Square (assist call) does not. `--env PSPRECOMP_LOCKHOLD_COMBO_OLD=1` = FAIL | 30 s |
| `sp_touch_dpad` | scripted fingers: the on-screen D-pad is gone in the fight (the touch starts the stick) and back in the pause menu; with D-Pad in Battle on it stays. `--env PSPRECOMP_TOUCH_DPAD_BATTLE=1` = FAIL | 1 min |
| `sp_lock_touch` | scripted fingers tap the cards: the enemy list (FFA, L held) locks the tapped enemy, TAG-IN (online, two copies, SELECT held) chooses the bench place. `--env PSPRECOMP_TOUCH_ROWS_OLD=1` = FAIL | 3 min |
| `sp_lock_aim` | L takes the lock off, a lock command (L2 + R2) puts it on: stick up / down + Circle start the same moves as before it was off, and the neutral one while off; 1 v 1 with and without the tag team. `PSPRECOMP_LOCKHOLD_AIM_OLD=1` fails it | 15 s |
| `sp_lock_list` | The enemy list (L held) in a free-for-all of 4: who has you as target comes first, the right stick moves, Triangle / Cross lock card 1 / 3 at once. `PSPRECOMP_LOCKLIST_OLD=1` fails it | 35 s |
| `sp_exb_extra_camera` | The partner's EX Burst runs on his own camera file. `PSPRECOMP_TAGTEAM_EXBCAMBANK_OLD=1` fails it | 25 s |
| `sp_banter_frame` | The banter shots of Gilgamesh, Garland and Feral Chaos have body and head in the picture. `PSPRECOMP_BANTER_FOLLOW_OLD=1` fails it | 40 s |
| `sp_summon_card` | 2 v 2, a summon from each side: the cards name the right target and summoner, both pictures loaded, the summon stands on its user's side. `PSPRECOMP_TAGTEAM_SUMCARD_OLD=1` or `PSPRECOMP_TAGTEAM_SUMSIDE_OLD=1` fails it | 35 s |
| `sp_hide_hud` | 2v2, game stopped by the free camera: whole-window pictures with the HUD, with Debug > Hide HUD, and with it back; gauges and mini map must go and return | 25 s |
| `sp_ko_band` | Free-for-all of 4, one knock-out: the band has both names, numbers and pictures. `PSPRECOMP_TAGTEAM_KOBAND_OLD=1` fails it | 40 s |
| `sp_touch_onelock` | 1 v 1 with fingers on the touch screen's lock button: it presses L (lock off, on, off ...). `PSPRECOMP_TOUCH_ONELOCK_OLD=1` fails it | 30 s |
| `sp_lockon` | FFA, scripted pad: R2 / L2 taps go round the enemies, L2+R2 takes the nearest, held R2 asks for the EX core, held L opens the list (pick, no pick, one enemy left; none with L + Square); plus a 3 vs 3 where held R2 locks a core that is out. `PSPRECOMP_LOCKON_GAMETIME=1` times the triggers in game time (a scripted pad runs faster than real time). `--env PSPRECOMP_LOCKON_OLD=1` = FAIL | 40 s |
| `sp_out_summon` | FFA: extra 0 falls for good at 6 s with the state bits a real lethal hit leaves (`KOLIST_MARK=1`; `KOLIST` alone only sets HP 0), side 1's slot fighter asks for a summon at 22 s: his use must be spent. `--env PSPRECOMP_TAGTEAM_KOGATE_OLD=1` = FAIL, `[SUMGATE]` names the parked fighter | 20 s |
| `mp_rb_lockon` | the lock commands online: two copies, FFA, rollback, 100 ms lag, both send right / left / nearest by themselves (`PSPRECOMP_TTLOCK_TEST_LOCKCMD=1`): same switches, 0 NETSYNC mismatches | 7 min |
| `sp_chase_noslow` | 2v2, forced CPU-vs-CPU chase at 1000 and 30 fps: nobody outside the chase (the human) is slowed while the chase slow motion runs | 3-4 min (1000 fps is slow) |
| `sp_dlc_look` | the human's DLC outfit (look 4) is LOADED as in a real 1v1 (the `_4P` model entry + the DLC .edat files opened) in 2v2, 3v3, FFA 4 and 3; needs the DLC files (`~/dissidia/ULES01505.zip`) | 50 s |

**Getting to the fight: the menu-free fast start is the default** (~7 s, "Fast start" below; `BT_BOOT=replay` = the recorded walk, ~30 s, see
"Skipping the menu walk" below; every harness that only needs a fight has both). `run`, `compare`, `actions` and `scan` use it. The picture-by-picture menu walk takes ~100 s and
is disabled: `walk_menus` raises unless `BT_MENU_WALK=1` is set (`battle_test.py ... --menu-walk` sets it). Use it only when
really needed: recording a walk for another character or stage, a runtime without `direct_battle.cpp`, or tests of the menus themselves. A private copy of the
work folder's memory stick and a private settings file are used, so the user's saves and settings are never touched.
Needs: Xvfb, python3 + Pillow, a save in `<work>/ms0` (Quick Battle unlocked) and a runtime built with the test driver.
The Xvfb display dies with the process (thread) that called `start_xvfb`, also when that is killed (`tests/run_xvfb_orphan_test.sh`).
A display that must outlive its starter has to be started by hand.

`tests/run_guest_plain_test.sh` checks when a loop of the game's copies may run as one host loop (`runtime/guest_plain.h`): overlaps, mirrors, NULL page. No game needed.

Forced rollbacks in a tag team or free-for-all run of `mp_diverge.py` need all of `PSPRECOMP_ROLLBACK=1 PSPRECOMP_TTROLLBACK=1 PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1 PSPRECOMP_ROLLBACK_FORCE=7` in `--env` (the suite sets the first three itself). Without them the fight is plain lock-step; the run now fails with a `ROLLBACK:` line then.

    battle_test.py run     --work W --script S --fps 120 --out DIR     # one run
    battle_test.py compare --work W --script S --rates 30,120          # same script at each rate, paths lined up by game time
    battle_test.py actions --work W --actions 2423,2424 --rates 30,120 [--hold SQUARE --stick 128,255 --hold-ms 1500]
    battle_test.py actions --work W --all                               # every action the fighter has

## Multiplayer picks are events (20 Dec)

`tools/mp_menus.py` picks MAIN, TAG-IN and picks 3-5 by char id over the debug event socket (`tt.char main|tag N`, `tt.xpick K N`), not by walking the Player Select: the walk (Right / Down presses) failed under host load (a TAG-IN pick landing as the MAIN, `mp_six_fighters` dying in `pick_main`). A refused pick (`taken`) moves on to the next lower free char. The old options keep their meaning, mapped to the char the walk landed on: `--same-main` = 31; `--main-rights R` = 31 - R (each `d` = a row of 6: `d2` = 31 - 6 - 2); copy k without options = 31 - k; `--same-tag` = 6; `--tag-rights R` (and copy k) = 6 + 2R; `--same-extra` = char 16 + pick index for every copy (the race), else per-copy chars. `--pick-walk` restores the walk, only for tests of the Player Select screen itself (`mp_ffa_dup_pick` greying uses it). `--party-test` keeps the party panel's own TAG-IN walk. The Teams mode uses the same event.

## A check that fails once has a cause

A FAIL is not cleared by a rerun that passes. Find out why it failed, in the game or in the check, and fix that; a check that passes on a rerun was usually hitting a real, rare case. So `tagteam_test.py` counts a check that failed on the desktop and passed on its rerun as FAIL ("passed on a rerun"; the first run's logs are in `<check>.desktop`). All of these were in a
list of "intermittent" checks here (15 to 27 Dec):

| Check | Cause, fixed 28 Dec |
| --- | --- |
| `mp_rb_finish_ph4` | A game bug: the match-ending finish could start in the KO's own, still guessed frame (rollback-qa.md; forced by `mp_rb_finish_frame`) |
| `mp_rb_loadresim_tt`, `mp_rb_loadstep`, `mp_rb_loadstep90`, `mp_rb_loadui` | The check: one fixed frame was guessed wrong, but the peer enters its loading loop at another frame in each run (now `PSPRECOMP_TTRB_TEST_GUESS=600:2`, 600:1 for `mp_rb_loadstep90`: the first guesses of the stall; each takes one pass of the loading loop, whose length varies, and one more pass must be left to deliver in, so up to 3 runs; the word of the stall frame itself sometimes still arrives before the stall). |
| `mp_rb_summon_tt` | A game bug, and the check. The bug: once a hit had put a fighter out for good, nobody could summon any more (tag-team.md "Summons after a fighter is out"; forced by `sp_out_summon`). The check asked for its summon in one fixed frame, and the game refuses one during a hit, a KO camera or an EX Burst. It now asks until the summon is taken, and `summon+<n>` in `TEST_STALL`, `TEST_GUESS` and `MISPREDICT` counts from that frame (`mp_rb_loadui_order` too) |
| `mp_rb_ts_lead`, `mp_fx_heap`, `mp_ffa_out_predicts` | An overloaded host: three runs side by side drew at 2 to 12 fps. `--jobs` limits one run; now every check of every run on a host waits for its share of `TT_HOST_PAIRS` (4) game pairs |
| any two-copy check in LAN mode (a third copy in the room, a lobby that never fills) | The checks: two hosts testing at once found each other's rooms, because LAN mode broadcasts on the real network and both used the same ports. `mp_test.py` now sets `PSPRECOMP_ADHOC_TEST_LOCAL=1` when every peer is 127.x: nothing is broadcast, and packets from other machines are dropped |
| `mp_fxpool_room` (one copy hangs) | A game bug: a sound wrote through its undone owner (rollback-qa.md; forced by `mp_rb_sndowner`) |
| `mp_soak_teams10` ("none stalled for a whole 5 s window") | The check: `[TTWAIT]` lists the waits per reason and again by cause, and `mp_soak3.py` added both, so 2.4 s counted as 4.8 s |

Cause not found, no log kept: `mp_div_team2_internet` (NETSYNC, first field `fighter1.block300` at frame 442, 15 Dec, 1 of 2) and `sp_ffa_solo` (the harness stopped early, 25 Dec, 1 of 5; the run's `steps.txt`
names the reason now). Keep the logs if either fails again.

## Rendering on the GPU without an X server (`BT_GPU=1`)

Xvfb has no GPU driver: every run on its virtual display renders with Mesa's llvmpipe (software GL, `[RT] GL renderer: llvmpipe` in
the log), whatever GPU the machine has. The NVIDIA driver can render without any display through EGL, and SDL2's `offscreen` video
driver makes its GL context through EGL:

    SDL_VIDEODRIVER=offscreen __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/10_nvidia.json  <run.sh ...>

No Xvfb and no `DISPLAY` are needed; the log shows `[RT] GL renderer: NVIDIA GeForce GTX 1660 SUPER/PCIe/SSE2` (the GPU of the
test host) and one harmless `xcb_connection_has_error() returned true` line. The debug socket's screenshots (`S`) still read the
picture, so the HUD checks of the menu walks work as before.

Frame rates on the offscreen path are not the game's (19 Dec, #226): in `det_force_30v60` / `net_30v60_100` the 60 fps copy dipped to 43-47 fps headless in
3 of 4 desktop runs, but held 59.6-60 on the desktop's real display (4 of 4, `MP_VIDEODRIVER=wayland`) and on the RP6. A failed `fps` check in a headless
30 v 60 run is not a game bug: rerun it on a display before chasing it.

On an AMD card add `PSPRECOMP_GE_SYNC=off` (24 Dec). Without a window there is no Vulkan, and the game's desktop OpenGL sends every small batch to the GPU on its own
(`glFlush` per batch, the workaround of #131). Each of those submissions waits behind the other games' ones: four pairs on the desktop's RX 7900 ran at 5-12 fps with the
processor and the GPU mostly idle, and at their full 30 / 120 fps with it off. `tagteam_test.py --remote` sets it. The dips of #226 above may have the same cause (not checked).

With `--remote`, this machine and the remote take their port slots from separate halves (`TT_SLOT_HALF`, `port_slots()` in `tools/tt_remote.py`). Before 27 Dec both could take the same slot, and the LAN beacons then put copies of two different tests in one room: "timeout: the setup screen (A)", "the lobby closed", "entry request (B)". A log line `[ADHOC] peer ... at 192.168.2.x` in a test on one machine shows it.

- `battle_test.py` (and every tool built on its `Game` / `start_xvfb`: `combo_timing.py`, `fps_parity.py`, ...): `BT_GPU=1` skips Xvfb
  and sets those two variables; `BT_GPU=auto` does so when the NVIDIA EGL vendor file exists; `BT_EGL_VENDOR=<json>` picks another
  vendor. `fps_parity.py --gpu auto|on|off` (default auto).
- Check that it took: `grep "GL renderer" run_*.log`. `eglinfo -B` lists what EGL offers (the GBM, surfaceless and device platforms
  all reach the NVIDIA GPU on the test host); `vulkaninfo --summary` shows the GPU for Vulkan too (not tried with the game headless).
- Speed: with the GPU, drawing is no longer what limits a fast-forwarded run (a 120 fps parity run took 78 s drawing and 79 s with
  drawing off; with llvmpipe, turning drawing off made 120 fps runs 2.6x faster). Several games share the GPU fine.
- Older notes in this file that say a run used the GPU on Xvfb were wrong: those runs were llvmpipe.
- Software GL shows small dark dashes on the floor of Order's Sanctuary, near the posts, with every effect off. A real card (GTX 1660, OpenGL and Vulkan) does not: not a fault of the game. Real NVIDIA GL:
  `SDL_VIDEODRIVER=offscreen __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/10_nvidia.json`.
- At a frame rate limit a graphics card lowers its clock until the work just fits, so the GPU ms of two settings look the same. Read the clock at the same time (`freq1_input` on AMD) and compare ms x MHz.

## No window on the user's desktop (`tools/hidden_run.sh`)

**On a machine someone is using, never open a game window on their desktop**: it takes the focus, and a Wayland program cannot put itself behind other windows. `BT_GPU=1` above
has no window but is OpenGL only. For Vulkan and ray tracing, run the test on an invisible gamescope screen:

    cd W && HIDDEN_GPU=1002:744c tools/hidden_run.sh python3 tools/stage_lights_ab.py --work . --out O --stages 16 --lights NEW.txt

It works for every tool built on `battle_test.py` (`BT_DISPLAY` is set for it) and also sets no rumble, no sound and `nice`. `HIDDEN_GPU` (from `lspci -nn`) is needed when the machine has
two GPUs. Check that it took: the log says `[VK] device: ... [ray query]`. Tried on the desktop (RX 7900 GRE, gamescope 3.16.20), 23 Dec.

- Two traps, both handled in the script. A program without `WAYLAND_DISPLAY` still finds the user's session as `wayland-0` in `XDG_RUNTIME_DIR`, so the run gets a runtime folder of its
  own. And gamescope's Vulkan layer must be off (`DISABLE_GAMESCOPE_WSI=1`): otherwise it reports "Creating swapchain for non-Gamescope swapchain" in an error box that opens more
  of itself, on the user's screen.
- Not for frame pacing, vertical sync / VRR or HDR: those need the real display. Tell the user before opening a window for them.
- Ray tracing is on by default where the GPU has it (23 Dec). `battle_test.py` sets `PSPRECOMP_VK_RT` and `PSPRECOMP_VK_RT_REFL` to 0 unless the test sets them; a run without that
  harness needs both at 0 to compare with older numbers. Builds before that crash in the graphics driver with both at 0 (it took ray query out of the device).
- Stopping a run from ssh: `pkill -f PATTERN` also matches the ssh shell that holds the pattern; write it as `[p]attern`.

## Real devices: `tools/xdev_test.py` (9 Dec)

Host copy A + real machines (desktop .131, Deck, Windows laptop, RP6) in one online match through a local relay; see the tool's docstring for targets and options.
- **Every copy takes the fast online start** (`mp_fast`): the device copies get the same `PSPRECOMP_TEST_FAST_BOOT` / `_FAST_COMM` env and the host's lobby record
  in their settings.ini (`XCopy.start`). Before 9 Dec only the host copy did (mp_test.Copy adds it since 2 Dec): the devices sat on the title while the host
  waited for their Group Battle screen, so pair runs could not reach a fight. Pair runs (`--targets laptop,rp6`): laptop 54 s, RP6 48 s to the lock-step fight,
  0 mismatches, line-up / banters / result equal.
- **`--all`** walks with `mp_fast.walk_fast_n` and fills the 5-row parties with **`fill_parties_fast`**: Down / Up to the free row by the `[TTGB]` row, L until
  Player Select is up (state 5), the Right presses, Cross until `added as a CPU (Add CPU)`; Player Select opens on the last character (already in the party, so
  Cross is refused there): after two refused Crosses it moves one more to the right. host + laptop + RP6 to the fight: **147 s (was 559 s**: the old fill took
  ~55 s per row with load-scaled naps, the devices are not slowed by the host's load). The CPU reserve characters are not all the old fill's.
- Opt-outs: `MP_WALK=walk` (the old title -> Communications walk with fixed naps on every copy; on the 9 Dec builds it stops in the room on every copy: no Party
  Select, "the battle never started", for host<->laptop and host<->rp6), `XDEV_FILL_OLD=1` (the old CPU-row presses), `PSPRECOMP_XDEV_PARTY=0` (no CPU rows).
- Laptop: `schindler@192.168.2.34` since 1 Dec (MAC c4:0f:08:1b:39:29; `XDEV_LAPTOP=user@host` overrides). The tool had the old .55 (connection refused).
- Builds: all from one HEAD (build id, "Host load, build ids and private builds" above): `XDEV_APK=<apk>` and `XDEV_WIN_EXE=<exe>` point at them; the RP6 gets
  the APK installed over its current one (put the user's APK back afterwards) and claims.md lines first.
- Seen on 9 Dec (main a1c65cb0, `--all` host + laptop + RP6, 3v3; game behaviour, not the harness): in 2 of 2 full matches the VS line-up differs: one human's
  fighter is `S31/A/L100` on the host and `S31/A/L1` on the laptop and the RP6 (every other entry equal; the 2-copy pair runs had equal line-ups). Match 1 also
  stalled (`STALL: no frame progress for 90 s` after ~2000 lock-step frames, 0 mismatches); match 2 played to the result (same result on all three, 0 mismatches).

- **`--all --mode plain` (10 Dec): the plain Group Battle on real devices** (the comm pad link, `comm_battle.cpp`: 2 humans fight, the others watch; the host
  answers the format dialog with Tournament, so the fighters rotate and each copy is a fighter in some fights and a watcher in others). Each fight ends at
  `PSPRECOMP_NETLINK_TEST_KO=<--plain-ko, 600>` plus a hit, the KO alternating sides (`PSPRECOMP_NETLINK_TEST_KO_SLOT=alt`: slot 0, 1, 0 ...). A Group Battle is
  party elimination: with the KO always on slot 1 (the first runs) the host won every fight, party B was out after its members' fights and the Group Battle
  went back to Party Select with the host's party members never fighting; alternating, both parties lose fighters and every member fights (copies - 1 fights); Cross is pressed on every copy every few seconds (result screens, the next pairing). `--fights N`
  (default 3): PASS when every copy saw N+1 fight starts (or N, then no new one for 150 s: the tournament is over) and none of: `[NETLINK] battle ends at frame`
  (a copy left early, issue #194 / the watcher-at-KO bug), `[OVL] ... MISSING`, `[LOOKUP_MISS]` (not 0xDEADBEEF: the boot self-test), `the battles differ`,
  a crash; every copy must have seen the same number of fights. The per-copy line gives fights / watched, test KOs, fight-over flushes, finish-alone, rollback
  checks, differ / resync counts. Rollback on: `--env 'PSPRECOMP_ROLLBACK=1'`. Builds: `XDEV_DECK_BIN`, `XDEV_APK`, `XDEV_WIN_EXE` (the Windows cross build of
  the rollback tree: `~/dissidia/tt/s2/win_build_rb.sh`). The RP6 is found at 192.168.2.53 or .55 (`XDEV_RP6=<ip>[,<ip>]` overrides).
  With rollback on, the test KO is re-applied when a rollback re-simulates its frame (11 Dec: a rollback across frame 600 undid the HP write on one
  copy, whose fighter then fought on alone). `PSPRECOMP_TASKPOOL_LOG=1`: the text system's node pool (free ring use per root pass, every node
  FUN_0887DA08 frees, `DOUBLE` frees, every unref; with line classes): a fighter's copy spun in FUN_0887DA08 with the ring full at the end of a fight
  (the sound windows kept the text objects' lines; docs/multiplayer.md "Sound windows: lines, not pages"). A run passes only with no `DOUBLE` free.

Static on a phone's HUD (PowerVR): film an online fight and run `tools/android_static_scan.py` on it ([VULKAN_PORT.md](../../../docs/VULKAN_PORT.md), "TV static"). No PC shows this fault.

## Host load, build ids and private builds (notes, 9 Dec)

- **Load.** Check `uptime` before reading a failure. At a load of 30-60 on this 20-core host (a CI runner's Windows build + other sessions' rigs) the online
  `tagteam_test` checks `mp_div_*` failed with `RESULT: no entry on either copy (the battle never got that far)`: the fight is reached, but runs too slowly
  to end in its budget (877 lock-step frames compared where a pass has ~1500). The same checks passed run side by side right after. `sp_ffa_banter_order`
  (`ffa_banter_test.py`, fixed-time pause > Forfeit presses) lost a press at load ~44 ("the first Free-for-all never ended") and passed at load 5. `tagteam_test`
  throttles its own starts (THROTTLE lines) but not other sessions'.
- **The online build id is the last commit that changed anything under psprecomp except `*.md` / `docs/`** (runtime/CMakeLists.txt): a commit that only touches a
  Python tool changes it too. For a cross-device run (`xdev_test.py`), build the host binary, the APK and the Windows exe from ONE HEAD and keep harness edits
  uncommitted until the run is over (or rebuild everything after the commit); a docs-only commit keeps the id.
- **A private host build from the shared generated code** (what `full_regression.sh` / the agent trees do; never share another tree's build dir):

      G=~/dissidia/work_tsgen6
      cmake -B ~/dissidia/work/build_NAME -S <tree>/psprecomp/runtime -DCMAKE_BUILD_TYPE=Release -DPSPRECOMP_ALLOW_STALE=ON -DPSPRECOMP_GAME=dissidia \
        -DPSPRECOMP_OUTPUT_DIR=$G/output "-DPSPRECOMP_OVERLAY_DIRS=$G/overlays/battle;$G/overlays/menu;$G/overlays/extra;$G/overlays/supacc;$G/overlays/xmods" \
        -DPSPRECOMP_VULKAN=ON -DPSPRECOMP_SHADER_SYNC=ON
      nice cmake --build ~/dissidia/work/build_NAME --target psprecomp_runtime -j8      # ~8 min fresh (load 5-15), a relink after a commit ~3 min

  and a work folder of symlinks (`~/dissidia/work_<name>/`: the `~/dissidia/work/*` files, `build -> work/build_NAME`, an `ms0` with a save that has Quick Battle and
  Group Battle, a `settings.ini`; no `cloud.ini`). `~/dissidia/tt/build_apk.sh` builds in the SHARED `~/dissidia/android_local/tt` and writes the shared
  `~/dissidia/tt/dissidia_tt.apk`: for a private APK use a copy with its own `A=` dir and `-o` file (the Windows cross-build: a copy of `~/dissidia/winv3log/build.sh`
  with its own `SRC`, `B`, `WS` and `G=~/dissidia/work_tsgen6`).

## Pieces

- **Script player** (`runtime/framerate.cpp`, `PSPRECOMP_TEST_SCRIPT=<file>`): lines `<game ms> set|tap|analog|mark|action|quit`.
  Game time starts when the fight's HUD is up (`PSPRECOMP_TEST_GO=<file>`, created by the harness) and advances by dt, so the
  same script means the same at every frame rate. The scripted pad replaces keyboard / pad / debug-socket input.
- **`action <id> [who]`**: starts any action of a fighter without a press (same path as the roster touchdown / chain-window
  starts: the actor's own plya record + `FUN_08B382B8`). `action -1 <slot>` lists the fighter's actions (`[TEST] plya action <id> script <script>`).
  `who`: `player` / `cpu` or a slot number (0 = the first fighter seen = the player, 1 = the CPU).
  Moves that end when a button is released (Revolver Drive: Square held, stick back) need the button held in the script too.
- **`poke <player|cpu|0..3> <hex offset> <int>`**: writes one word of a fighter (`0..3` = the n-th live fighter, so FFA / tag team extras too).
  `poke N 10B0 99999999` for every fighter every 500 ms keeps all of them alive (HP `+0x10B0`): a fight of fixed length and content for
  performance runs (`~/dissidia/vfpunative/keepalive_300.txt` is such a script).
- **`PSPRECOMP_INPUT_RECORD=<file>`**: writes the pad state the game was handed as a script (play a move by hand once, replay at any rate).
- **`train <row> <value>`** sets a Training option as the options panel would (row 0 CPU ACTION: 0 normal, 1 stand, 2 guard); **`poke <player|cpu|slot|0xADDR> <hex off> <int>`** (a slot number or a 0x actor address also works). Training without menus: `fast_start.py plain --env PSPRECOMP_TRAINING=1 --env PSPRECOMP_TRAINING_OPTS=1` (opts = option ids as in the panel, comma separated).
- **`PSPRECOMP_TEST_NO_AI=1`** (set by the harnesses): CPU brains (brain +0x54 mode 0) never run their tick (roster.cpp), so the CPU fighter does not act once the test clock runs (earlier the intro needs the brains).
- **`PSPRECOMP_TEST_FREEZE_CPU=1`** (set by the harness): every fighter but the first gets time step 0 while a test runs (a dummy).
- **Logs**: `[FIGHTER] gt=<game ms> ... cur=<script now> pos=<x,z of the body root, +0x110/+0x118>` for every fighter every update in test runs;
  `[MOTION]` lines for spawned objects carry `gt=` and position.

## Setup the harness fixes

Stage 12 (`--stage N`, 1 = Random, default 12: the STAGE row of the battle setup page), Squall vs Lightning. The CPU is a dummy
(time step 0, HP kept at its starting value, actor +0x10B0, so a hit never ends the fight and resets the clock).
Revolver Drive is a ground HP attack (hold the HP attack button, Triangle by default): actions 2289 (script 10004, the start) and
2290 (script 10005, the drive); `--hold TRIANGLE --stick x,y`.

## Known limits (2026-11-10)

- The stage is random and the CPU is a frozen dummy; fighters still get hit reactions (script 800) in some runs, which cuts a move short.
- Body position (+0x110/+0x118) is what a rush changes; the actor origin (+0x80/+0x88) does not move during moves.
- Results are taken from the move's first script only (what follows is recovery / walking).
- First results (Revolver Drive 2290, stage 12, Triangle held, stick forward / left / right / back): 1.2 s, 2.5-3.4 m, peak ~10 m/s at both
  30 and 120 fps; the animation clock (+0x1A8) advances 60 units per game second at both. So the drive's logic position / timing and animation
  speed are NOT faster at 120; suspects left: the camera, effects, and turning (heading change per update).

## Assist gauge tools (2026-11-11, branch assist-gauge)

- `battle_test.py scan --work W --script S --rates 30,120 --at 3000,13000 [--range 08800000-0A000000]`: RAM snapshots at game times
  at each rate (debug socket `RAW`), lists float words whose change per game second differs between the rates. Noisy (heap
  addresses move between runs); good for narrowing a value down, then use a watch.
- Script commands `gauge <side> <0..10000>` (EX gauge, status `+0x18`) and `assist <side> <0..10000>` (assist gauge, `+0x1C`): side 0 / 1 = HUD controller order, not fighter order.
- `PSPRECOMP_ASSIST_GAUGE=1`: `[ASSIST]` (gauge float changes), `[GAUGE_HUD]` (what the HUD reads, percent), `[GAUGE_ADD]`
  (every call of the add routine with the amount), `[GAUGE_DRAIN]` (changes made by the event handler FUN_08AEC7D8).
  `=2` arms the memory-write watch on the first gauge change after 0.5 s.
- `PSPRECOMP_FIGHTER_DUMP_RANGE=<lo>-<hi>` (hex actor offsets, below 0x1400) limits the field dump to one range.
- Layout: gauge float at `[ctrl+0x52C]+0x18`, ctrl = `[[0x089D6A10]+56+4*side]` (ovl FUN_089E95B0); 0..10000; the HUD shows
  value x 100 / 10000 (FUN_089E97FC). Writers: FUN_08AEC1EC (add, clamped), FUN_08AEC628 / 08AEC6FC (int add), FUN_08AEC000 (per
  update tick: passive gain via FUN_08AEC338 and a drain that multiplies by the global step 0x089D5EAC), FUN_08AEC7D8 / 08AECA90
  (event handlers that subtract).

### Findings so far (assist gauge, 2026-11-11)

- Side order in the gauge tables is NOT fighter order: Squall (the harness player) was side 1 and gained gauge from hits (+30 per
  hit step, +46 per update in some bursts); side 0 (Lightning, the CPU) starts at 2000 (20 %), side 1 at 0.
- Idle runs (gauge set to 8000, no input, or one tap then idle; CPU frozen or active; 30 / 60 / 120 fps): **no decay at all** for
  25-30 s. The per-update add FUN_08AEC1EC is called every update with amount 0 while idle. So a drain that is dt-wrong is not
  visible in these setups; the HUD's other moving bars (static word 0x08B937FC, red pixels in a screenshot) are NOT the assist
  gauge: judge only by `[GAUGE_HUD]` / `[ASSIST]`, never by pixels.
- Gauge changes come from event handlers (dispatcher FUN_08AEC558, jump table at 0x08AEC558-relative 0x08AF0000-13384, events 2..22);
  gains are per hit / action from tables, not per update.

## Making automated runs faster (notes for other sessions)

- Build only `cmake --build <dir> --target psprecomp_runtime` (the `test_debug_socket` target fails to link and aborts `all`).
  A fresh build dir recompiles ~100 generated files (~8 min at -j8); keep one per worktree and rebuild incrementally
  (a framerate.cpp edit relinks in well under a minute). Use `nice` so other sessions' runs are not disturbed.
- The menu walk dominates a run (3 min when other tests share the GPU/CPU; the fight itself is 10-40 s). Run the 30 and 120 fps
  runs in parallel (each `battle_test.py run` takes its own Xvfb display and debug port) instead of one after the other.
- Do not take a screenshot loop (`S` command) while measuring timing: it slows the game; and screenshots do not identify the
  gauge. Use the runtime logs.
- Set state directly instead of playing for it: script command `gauge <side> <value>`; `scan` + `RAW` for finding words.
- The CPU dummy (time step 0) is the default; `BT_NO_FREEZE=1` lets the CPU fight. Rounds can end early ("[TEST] battle ended") and
  restart: the game clock and the script restart with the next battle.
- A run sometimes fails with "the battle never started" or "Connection refused" when the machine is busy: just rerun it.
- Never `pkill -f` patterns; use exact pids; check `ps` for another session's psprecomp_runtime before touching anything.

## Assist gauge idle drain (fixed 11 Nov, branch assist-gauge)

- (Correction, 19 Nov, tag-team.md "Extras' EX and assist gauges": `+0x18` is the EX gauge, `+0x1C` the assist gauge; the notes below mix them up.)
- Gauge struct (`[ctrl+0x52C]`): `+0x18` the gauge, `+0x1C` the bar that starts at the battle's initial gauge (2000 for side 0) and
  runs down after a few seconds with nothing done, with an accelerating curve; `[GSTRUCT]` logs the struct (PSPRECOMP_ASSIST_GAUGE=1).
- Bug: the state machine FUN_08AED330 (-> 08AED83C -> 08AEE124) has drain terms per update instead of per step, so at 120 fps the bar
  emptied 3.7x faster (1500 -> 0 in 758 ms against 2767 ms at 30 fps; 60 fps 2x). Fix in `runtime/framerate.cpp` (`gauge_sm_hook`): above 30 fps
  the machine runs every rate/30-th update with the accumulated step (PSP 30 Hz behaviour); `PSPRECOMP_GAUGE30=0` turns it off.
- Test: `battle_test.py gauge-drain --work W` runs 30 / 60 / 120 in parallel with no input and checks the 1500 -> 0 time is equal
  (PASS: 2767 / 2767 / 2766 ms; with PSPRECOMP_GAUGE30=0 at 120: 758 ms). The time before the drain starts differs between runs because
  game time 0 is when the harness sees the HUD (a few hundred ms of jitter); compare durations, not start times.
- Gains from attacks still work at 120 with the fix (checked: gauge 2000 -> 2930 over the attack script).

## On an Android device (`tools/android_battle.py`)

Player outfit and screen-size checks (9 Dec): `--char` only picks the fighter under test; for the player's own character use the fast start, `--env PSPRECOMP_TEST_FAST_BOOT=1 --env PSPRECOMP_TEST_FB_CPU=<foe charId>` (player = `--char`), and `--env PSPRECOMP_TEST_FB_LOOK=<charId>:<look>` (else the device save's outfit is used: a DLC look shows the retail DLC model, not a mod's). The shots are the 480x272 game picture; for model detail grab the phone's real screen (`adb exec-out screencap -p`) once the tool prints "in battle". `PSPRECOMP_HIRAM_START=<hex guest address>` starts high RAM (region 3) there, to test data placed high up.

Same fast start (menu-free; `--direct` = the recorded walk, `--menu-walk` = the old menu walk, `--cpu` the foe), run on a phone over adb (the runtime's debug socket through `adb forward`, the game's `last_run.log`, screenshots pulled back):

    android_battle.py --serial <ip:port> --renderer vulkan [--driver ID] [--rt 1] [--fps 30] [--shots 4,8] [--env PSPRECOMP_SSAO=0] --out DIR

The game's `env.txt` is replaced for the run and put back afterwards; a private settings file is used. Saves are the device's own (Quick Battle must be
unlocked; autosave is off). The runtime's test driver only runs with a script, so an idle one is pushed when `--script` is not given.

## Debug menu: Enemy AI

Settings > Debug > **Enemy AI** (On / Off, this session only). Off skips the CPU brain tick (`FUN_08A64400`, brains in CPU mode), so the CPU fighter never chooses an
action: it stands and takes hits. It starts to apply about 7 s into a fight (skipping the tick during the intro leaves the fight stuck waiting for the brains).
`PSPRECOMP_DBG_NOAI=1` starts with it off; `PSPRECOMP_TEST_NO_AI=1` is the test harnesses' version (applies once the test clock runs).
The row comes from a generic hook, `psp_settings_add_debug_toggle` (runtime/include/psp_settings.h): a game module adds up to 6 on/off rows to the Debug page.

## Testing on the phone (Retroid Pocket 6) over adb - how it was set up (2026-11-12, branch ssr-effects-pass)

`tools/android_battle.py` is the Android twin of `battle_test.py`: same fast start, same script player, but the game runs on the phone and
everything goes through adb (debug socket forwarded, log read from the game folder, screenshots pulled back).

    python3 games/dissidia/tools/android_battle.py --serial <ip:port> --renderer vulkan --driver Turnip_v26.0.0_R8 --char lightning \
        --fps 30 --render-scale 1 --shots 6.5,7.5 --env PSPRECOMP_VK_RT_REFL=1 --script S.txt --out DIR

- **Serial**: wireless debugging changes its port every time. `nmap -p 30000-45000 --open <phone ip>` finds it, then `adb connect ip:port`.
- **Build + install** (the Android toolchain lives on the desktop, 192.168.2.131, not on this host): `rsync` the `psprecomp` folder to
  `~/dissidia/ssrfx_src/` there, run `~/dissidia/ssrfx_game.sh` (a copy of `gpu_game.sh` pointed at that source and `~/dissidia/android_ssrfx/`;
  ~2 min incremental, writes `dissidia_ssrfx.apk`), `scp` the APK back, `adb install -r`. Same debug key, so saves and settings survive.
- **What the harness does to the device**: pushes `bt_settings.ini`, `bt_script.txt` and a replacement `env.txt` into
  `/sdcard/Android/data/org.psprecomp.game/files/game/`, force-stops and starts the app, waits for `[TEST] battle started` in `last_run.log`,
  then takes shots (`S` on the debug socket). The old `env.txt` is saved as `DIR/env.txt.orig` and put back at the end. **If a run dies
  (Python traceback) `env.txt` is NOT restored** and the next run saves the leftover as its "orig": check `env.txt` on the device by hand.
  The device's `env.txt` was already stale before these tests (RENDERER=gl, TEST_* lines); it is overridden per run, restore it afterwards.
- **Settings the harness writes** (`bt_settings.ini`): `rt_shadows=0` unless `--rt 1`. That saved `PSPRECOMP_VK_RT=0` used to leave ray query
  out of the device, which made Ray-Traced Reflections "unavailable" in the real menu too (fixed in vkgl_core.cpp `want_ray_query`).
  `--driver Turnip_v26.0.0_R8` is the faster driver for ray tracing (the phone's own has ray query too since its Vulkan 1.3.128: Dream's End at the default level 74 fps against 95, 23 Dec); `--env KEY=VAL` passes any `PSPRECOMP_*` flag.
- **Player / actions**: `--char lightning` makes Lightning the controlled fighter (charId 31); the CPU is frozen unless `--ai`.
  `action -1 0` in a script lists the fighter's actions (`[TEST] plya action <id> script <n>`); `<ms> action <id> player` starts one.
  Spells are the actions whose script is a low shared number: 2293 / 2294 (scripts 54 / 55) look like Thundaga (lightning bolts), **2303
  (script 64) is the Watera water orb**; 2288, 2297, 2299, 2302, 2298, 2305 are other spells. Found by playing candidates and looking at
  contact sheets, not from names. Script times are game time (30 fps = real time); `--shots` are wall seconds after the fight starts.
- **Screenshots are 480x272** whatever the render scale; sheets of 9-12 frames at 480x270 each read well in one image.
- **Where to write output**: the harness copies a few MB per run. `/tmp` on this host is quota-limited by Claude Code's own temp dir
  (`/tmp/claude-1000`, 11 GB): write to `~/dissidia/ssrfx_out` instead (a full /tmp makes `adb pull` die at 8%).
- Never `pkill -f android_battle` from a shell whose own command line contains the pattern (it kills that shell); use `pgrep` and `kill <pid>`.

### Faster phone runs and profiling (2026-11-15)
- Frame replay is on, as for a player: `android_battle.py` sets `PSPRECOMP_L30_PACE=clock` (with only a test script the game paces by frames and replay stays off). `--env PSPRECOMP_L30_PACE=frames` for frame pacing; it then says that replay is off. `deck_battle.py` and `battle_test.py` do not set it: pass it for any speed measurement. Android numbers taken with this tool before 26 Dec on builds with frame replay were plain drawing.
- `android_battle.py` uses the fast start by default (`PSPRECOMP_TEST_FAST_BOOT` etc. written to env.txt, saves blocked); `--direct` = the recorded walk instead (pushed as `bt_walk.txt`; needs a build with
  `direct_battle.cpp`): in battle after ~34 s on the RP6. `--use-settings --drop rt_refl_level --env PSPRECOMP_VK_RT_REFL=2` tests the player's own
  settings with one row changed. The fight HUD check counts the two gauge probes double (`hud_dark`): with the player's settings the portraits
  next to the outer probes are bright and the old check never fired.
- The game folder moved to `/sdcard/Android/media/org.psprecomp.game/game` in newer builds; the harness picks whichever has `last_run.log`.
- Achieved frame rate: `[FPS] <n> GE frames/s` lines in `run.log` every 5 s. GPU per pass: `--env PSPRECOMP_VK_PASSPROF=1` (`[VKPASS]` lines).
- CPU hot spots (rooted device): `simpleperf record -p <pid> -f 2000 --duration 10 -o /data/local/tmp/perf.data` as root during the fight, push the
  unstripped `game_and/libmain.so` to `/data/local/tmp/symfs/<the app's lib path>`, then
  `simpleperf report -i ... --symfs /data/local/tmp/symfs --tids <render thread> --sort symbol` (the render thread is the one with samples in `vulkan.ad07xx.so`).
- Local APK build on this host: `~/dissidia/rtrefl_apk/build_perf.sh <psprecomp dir> <work dir>` (a copy of the tag-team script), ~1.5 min.

### Shader gotchas found on the phone
- The Vulkan layer allows **4 samplers per program** (`kMaxSamplerBindings`, "too many samplers" at link) and only `DEPTH24_STENCIL8`
  depth textures (`[VKGL] unsupported texture format 0x81a6` = DEPTH_COMPONENT24). A failing screen-space shader switches shadows, AO and
  reflections all off. Check `grep -a "SCREENFX\|unsupported texture\|link failed" last_run.log` after every shader change.
- `common` (and other GLSL reserved words) compile on desktop GL and fail on the phone.

### Reflection effects layer (issue #7) in short
- Screen-space reflections: blended draws are re-issued into a per-target layer (`fxl_*` in psp_ge_draw.cpp); the layer is cleared after the pass
  used it, so effects drawn after the 3D run are used one frame late. `PSPRECOMP_SSR_FX_DEBUG=1|2|3`, `PSPRECOMP_SSR_FX_GAIN`, `PSPRECOMP_SSR_FX_THICK`,
  `PSPRECOMP_SSR_FX_OFF`, `PSPRECOMP_SSR_FX_LOG`. Works on GL and the Vulkan layer; not used while ray-traced reflections are on.
- **Effects in the ray-traced reflections (2026-11-15, Medium / High).** Why the first try looked bad and what fixed it (psp_ge_draw.cpp `rt_capture`
  fx path, psp_screenfx.cpp `k_rt_refl`): (1) the effects lists were cleared at the frame's clear, but the game draws its spell / beam effects
  after the 3D run, so Watera / Thundaga were never traced (`PSPRECOMP_RT_REFL_DEBUG=1` showed no magenta): the lists are now kept and traced by
  the next frame. (2) Big blended triangles are background sheets (cloud / sky domes, flash planes) that covered half the floor: dropped by area
  (`PSPRECOMP_RT_FX_MAX_AREA`, 30). (3) Flat sheets on or just above the floor (splash rings, ground ripples) were hit by every floor ray: hits lower
  than `PSPRECOMP_RT_FX_MINH` (0.6) above the surface are skipped. (4) The hit colour came from the scene copy, which does not hold effects drawn
  after the 3D run (it showed the floor behind them as a haze): the effect triangle's own colour is used, and lit effects use their vertex colour
  (the material is plain white: the green rails came out white). (5) Effects drawn with their own (sometimes identity) view matrix were placed
  wrong (straight white bars over the floor): re-expressed with the main view like the opaque debris (`rt_fix_view`; the last completed scene's view
  for effects after the 3D run). (6) Effects are additive layers (a rail = white core + green ribbon): up to 4 effect triangles along the ray are
  summed in one non-opaque traversal (candidates, never committed). Contribution is additive over the floor with the screen-space layer's base
  (`PSPRECOMP_SSR_FX_GAIN`). `PSPRECOMP_RT_FX_LOG=1` prints the colour state of each kind of effect draw (`[RTFX]`).
  Test: `rtt_run.sh` / `android_battle.py --direct --char lightning` with `place 3`, `action 2303 player` (Watera) and `action 2293 player` (Thundaga).
  RP6 (Medium, the player's settings): normal fight ~84.6 fps (same as reflections Off); casting every 3 s ~67-72 fps (Off ~83, effect tracing off ~76).
  Not done: camera-facing sprite effects (RECTANGLES: the orb's bubbles, glow cards) are still not captured.

### Testing with the player's own settings (android_battle.py --use-settings)
- `--use-settings` copies the device's `settings.ini` (render scale, SSAO, RT rows, driver ...) into the private test settings; `--fps-override --fps 30`
  keeps the saved settings but plays at 30 fps (script times are game time); `--drop KEY` leaves one saved key out (bisecting).
- **`hd_textures=1` makes the scripted spell cancel itself** (`action 2303` plays script 10047 for one update, then idle, no orb): `--drop hd_textures`.
- The screenshot is taken when the debug socket answers: with the player's settings the fight clock starts ~1 s later, so catch the Watera orb with
  shots at 6.5 - 9 s (action 2303 at game time 3000).
- `--wait-script` ends when the script says `quit`: without that line the run lasts until `--timeout`. Never kill it from outside, it puts the player's `env.txt` back at the end.
- Speed comparisons in 3v3: `home` / `place` often do nothing there (the test driver follows only four fighters, no `[TEST] ... home:` line then). Use the fight start
  itself (not a copied `tagteam_lobby=` setting: a saved Free-for-all lobby swaps the player's fighter; check `slotH:<charId>` in the log), `PSPRECOMP_TEST_AI_OFF=1`, a fixed `PSPRECOMP_TAGTEAM_TESTPART` and `PSPRECOMP_TAGTEAM_TEST_RANDSEED=1`; frame times then repeat within about 3 %.

## Making automated runs fast (notes for other sessions)

Measured 2026-11-11 while building the Jecht combo timing tests (`tools/combo_timing.py`). The menu trip dominates a naive run
(about 3 minutes with the box busy); the fight itself can go many times faster than real time.

- **Boot once, feed many trials.** The test driver's `batch <file>` command holds the script until the file exists, then plays
  (and deletes) its lines. A driver (`combo_timing.py` `Session.submit`) writes the next batch into the *running* battle, so the
  menus are walked once per frame rate, not once per experiment. Never start a new game per trial.
- **Fast-forward**: debug socket `FF <ms> [x]` makes the vblank wait skip its sleep, so the game runs as fast as frames render
  (x caps it at x times real time). Re-issue before the 120 s cap (`battle_test.run --ff` / `Session` do it every 50 s). Test scripts
  run in game time, so results are identical with or without it. Menus: `FF 120000 4` works (`ff_menus=4`); unthrottled `FF`
  breaks the title (it never opens the save list) and 6x made cursor presses get lost. Turn it off (`FF 0`) before the clock starts is
  not needed: the harness leaves it on for the script.
- **Run the rates in parallel**, each in its own process with its own Xvfb display, debug port, memory-stick copy and `--out`
  directory (the `Game` class already does this): 30 / 60 / 120 fps boots and sweeps overlap. Use absolute `--out` paths (a relative
  one breaks `PSPRECOMP_MS0`) and a fresh `--out` each run (the log is appended to, an old "Debug socket listening" line makes
  `wait_log` return at once).
- **Own work folder and build dir** (`~/dissidia/work_<name>/` with symlinks to `work/` plus its own `build/`, `cmake -S <worktree>/psprecomp/runtime -B
  work_<name>/build ...` with the same `PSPRECOMP_*` cache values as another work folder): other sessions run tests too; never share
  a build dir, work folder, display or port with them. An incremental runtime rebuild is a few seconds to a minute.
- **Time things relative to the move, not the clock.** `sync [timeout] [script id]` waits for the player's action to change (or
  become a given script id) and `+<ms>` lines count from that update; absolute times drift with press latency (a Rush tap is script 10000
  while the button is down and 10001 after release). Put a `waitidle` / `sync` before the first `+` line: `+` times count from
  the last sync, 0 at the start, so a press and its release can fall into the same update and be lost.
- **No dead time between trials**: `waitidle` (player out of any action) then `place <m>` (teleport next to the dummy) beats
  walking back. Taps shorter than two updates at 30 fps (67 ms is used) are sometimes missed.
- **Detect results from the log, not screenshots**: `[TEST] gt=<ms> scr <old> -> <new>` lines (the player's action script id) carry
  everything needed; screenshots (`S`) cost a settle wait each.
- Other findings: the harness CPU dummy (time step 0) still takes hits (HUD BRV changes); Jecht's Rush from the start position
  (20 m) never reaches the dummy, so `place 3` first; HP attack is Square, bravery Circle (not Triangle).
- Background long runs with `nohup` and send a Gotify message at the end (see ~/CLAUDE.md).

## VFPU native code (issue #159): tests and A/B timing

The recompiler emits inline C++ for the common VFPU ops (`vn::*`, ARCHITECTURE.md "VFPU"); every result must equal PPSSPP's interpreter
bit for bit (online lock-step). Checks:
- `tests/vfpu_native/run.sh [iters] [seed] [--const] [--exhaustive] [--bench]`: the emitted statements vs the interpreter (random registers,
  NaN / inf / denormal / -0, random prefixes; `--exhaustive` every register combination; `--const` literal operands as in the generated
  code). Needs an `output/` from this tree's recompiler (`PSPRECOMP_OUTPUT_DIR`). `X86_FLAGS="-march=x86-64-v3 -mtune=znver2 -mno-sse4a"`
  for the v3 build; for arm64 build it with the NDK clang (`aarch64-linux-android30-clang++ -O2 -ffp-contract=off -static-libstdc++`, same
  sources as run.sh) and run it from `/data/local/tmp` on the RP6 (claim the device in `~/dissidia/tt/headless/claims.md` first).
- `PSPRECOMP_VFPU_NATIVE=0` (interpreter for every op) on one copy of `mp_diverge.py` / `mp_test.py` and the default on the other: NETSYNC
  must report 0 mismatches.
- Timing: `PSPRECOMP_VFPU_AB=A,B[,ms]` alternates the mode between A and B (0 / 1 / 2) every ms of wall time inside one fight and prints the
  game thread's logic time per frame for each (`[VFPU_AB]`, cumulative); use with the keep-alive `poke` script above.
  `PSPRECOMP_VFPU_STATS=1` prints a per op / size / prefix-state histogram of the runtime entry points (`[VSTAT]`, with time per entry;
  run it with `PSPRECOMP_VFPU_NATIVE=1` to see every op, since native ops never reach the entry points).

## Fast start (`tools/fast_start.py`, saving disabled)

One command boots the game headless straight into a fight of a chosen mode: no copyright pages, no title, no menus, no screenshots or HUD detection
before the fight; ~7 s from the start of the process to `[TEST] battle started` (the old recorded walk: ~30 s).

    fast_start.py MODE [--work DIR] [--out DIR] [--player CHAR] [--cpu CHAR] [--partner CHAR] [--enemy2 CHAR]
                  [--stage ID] [--rules N] [--judge N] [--strength 1-9]
                  [--seconds N | --script FILE] [--fps N] [--save-dir MS0] [--shots 2,6] [--env K=V ...] [--boot direct|replay]
    MODE   1v1 | plain (1v1, tag team off) | 2v2 | 3v3 | ffa3 | ffa4 | pve (= 2v2: the human + CPU partner vs the CPU party)
    CHAR   squall lightning bartz kain terra jecht, or a charId number

    fast_start.py plain --player jecht --cpu bartz --stage 3 --strength 9  # Jecht vs Bartz on stage id 3, CPU strength 9
    fast_start.py 2v2 --partner kain --enemy2 terra --out /tmp/t2        # tag team 2v2: Squall + Kain vs Lightning + Terra
    fast_start.py 3v3 --env PSPRECOMP_TAGTEAM_TESTPART="24,22;15,22"     # 3v3 with chosen partners
    fast_start.py ffa4 --script my_script.txt --fps 120                  # free-for-all, 4 fighters, own test script (see Pieces)
    fast_start.py 1v1 --save-dir ~/dissidia/work_X/ms0 --seconds 5       # another save (copied; never written)
    fast_start.py 1v1 --boot replay                                      # the old recorded pad walk (fallback; also BT_BOOT=replay)

**Comparing speed or frame pacing between runs:** fix the scene and the render size, or the runs do not compare. Random
partners make fights diverge: `--env PSPRECOMP_TAGTEAM_TESTPART="28,11;9,22" --env PSPRECOMP_TAGTEAM_TEST_RANDSEED=1`
(3v3). Turn dynamic resolution off in the run's own settings copy (`dynamic_res=0`, with `render_scale` set): it is on by
default and drops the render size under load, which hides exactly the load under test. Even so, the same setting varies
by about 10-20 % between runs on a full GPU: compare several runs, or switch settings inside one run.

`--stage` is the stage id the battle loads (`[STAGESEL] ... loaded stage id`; default 12 = the recorded walk's, -1 = random), turned into the round
dialog's list index by `battle_test.STAGE_INDEX` (measured: index -> loaded id is deterministic but not in id order; ids 2, 11, 13, 14 and the Omega
entries have no verified index: `--stage-index N` sets the list index directly, 0 Random, 1 Old Chaos Shrine ... in `kStages` order); `--rules` / `--judge`
are the round dialog's indexes (judgement 0 None, 1 Cosmos, 2 Chaos, 3 Double, 4 Random), `--strength` the CPU strength 1-9; left out they are what the
setup screen builds (rules 0, judgement 0, strength 5). CPU level: no option (the strength tier decides it, as on the retail setup screen). Other
rules / tag team settings: the runtime env aids with `--env` (`PSPRECOMP_TAGTEAM_*`, see tag-team.md).
Without `--save-dir` the work folder's `ms0` is copied (default work `~/dissidia/work_faststart`; a built tree, see "Pieces"); the fighters' records
(level, abilities, looks) come from that save.

**Two numbers for a stage.** The battle lobby (`MP_LOBBY_STAGE`, `kStages`) uses the stage's own number: 12 is Edge of Madness, 13 Empyreal Paradox, 14 Sky Fortress, 16 Pandaemonium - Top Floor, 17 Crystal
Tower. `STAGE_INDEX` / `PSPRECOMP_TEST_FB_STAGE` are positions in the round dialog's list, which leaves out what the save has not unlocked: without Edge of Madness everything after 11 is one lower (Crystal Tower 16).
The lobby offers only unlocked stages; a locked one forced on it by a test loads a random stage. Checked 25 Dec, two copies on LAN: lobby 11, 13, 14, 16-19 loaded the stage of their name.

**How the direct start works** (`PSPRECOMP_TEST_FAST_BOOT=1`, set by `fast_start.py` and by every `battle_test.Game` that is given the default walk;
`BT_BOOT=replay` keeps the walk; `[FASTBOOT]` lines in the log):
- copyright pages: phases 0xC / 0xE of the title app's loop (ovl_menu FUN_089DD5DC, PMF table 0x089E09E8 by the title state's +8; title app `*0x089E09C0`,
  state = app + 476) end at once (`direct_battle.cpp` `fast_boot_title`, see below).
- title: at its first tick in phase 0x10 the intro (state +12 = 0) is not waited for: cursor +76 = 1 (LOAD GAME) and state 2, so the title's own state 2
  asks for the save load (`FUN_088AC294(*0x089D712C, 4)`, `PSPRECOMP_SAVEDATA_AUTO`: no list dialog); in state 4 its two way-out sounds (handles title + 332 /
  + 368, waited for with `FUN_0889F980`) are stopped (`FUN_0889F704`) so it leaves at once (`menu_settings.cpp` `title_tick_hook`).
- start menu: the title's way out (FUN_089DE548) pushes the start menu app with `FUN_089E0BDC(*0x089E75C4, 0)`; that first push becomes the push the start
  menu's own launcher makes for Battle Mode > Quick Battle (Party) (`FUN_089E0CEC` case 0x089E0E20: `FUN_08A97E34(*0x08AA3F44, 0, 1, 0, 0)`), so no start
  menu / Battle Mode list object is ever made (`tagteam_menu.cpp` `sm_push_hook`).
- Quick Battle app (`P = app + 0x154`, state `P + 0x910`): at state 16 the party records are written (Party A = the player's fighter, the CPU party = the
  foe, the line-up) and the state set to 28 (no Party Select / CPU Select); at the first state-29 frame with the setup screen's list up the round blocks
  (`screen + 0xA58 + 0x16DC * i`: +0 stage list index, +3 strength tier, +4 judgement, +5 rules) are written and the screen's own Enter Battle step is called (`fb_app_frame`, the
  same hand-over as the Free-for-all `[DIRECTSTART]`); the app's finaliser hands the battle to the scene manager (scene 4).
- stage: the round block's stage byte (+0) is the list index; the battle resolves it into its stage word 0x08B98854 (writing that word from the menu
  side does not work: the battle sets it again from the round data; writing it in the setup changes the word but not the loaded stage).
- the pad stays 0 except CROSS (3 polls of 12) while the battle's VS page is up (scene manager `*0x089D6A10` + 72 below 2); `[DIRECT] replay finished` is
  logged when the battle scene's fight phase `bs+0x48` reaches 3. Per the decompile (battle-engine/scene.md "Fight phases": 2 = intro / entrance, 3 = the fight,
  entered when the intro ends, unfreezes the fighters and starts the fight timer) the HUD is up then, so since 9 Dec the harness (`walk_direct`) touches the GO
  file at once instead of probing the HUD with screenshots (two dark shots 0.5 s apart: ~120 game ticks / ~1 s later); `BT_HUD_PROBE=1` = the old probes.
  The intro itself (~2 s at 4x) is retail's and is not skipped (START pauses).
- copyright pages: phases 0xC / 0xE wait for a real-time span from the stamp at state + 16 (sceKernelGetSystemTimeLow); the stamp is moved 60 s back so
  each phase ends its page itself (skipping the phase index instead left the copyright / SQUARE ENIX pictures drawn over the battle).
Timing (host, 4x fast-forward, from the first pad poll): save loaded ~1.1 s, battle scene ~1.6 s, fighters ~3 s, VS page passed ~3.4 s, intro over ~5.7 s;
`in battle after 7-8 s` (1v1), 8-11 s (2v2 / 3v3 / FFA) from the process start; the replay walk: 30 s.
The fighters are not the walk's in every detail: the CPU fighter is built by the Party route's setup screen (strength tier 5 by default: Lightning 9321 HP
on the work save where the walk's CPU Select gives 9960), the player's from its own save record as before.
Test aids: `PSPRECOMP_TEST_SCENELOG=1` (`[SCENE]`: scene manager words, overlay, title phase / state per poll), `PSPRECOMP_TEST_APPTRACE=1` (`[APPST]`: the
Quick Battle app's states), `PSPRECOMP_TEST_FNLOG=<hex>[,..]` (`[FNLOG]`: calls of up to 8 functions; hooking the scene change FUN_0888964C this way stalls
the battle load).
Python API: `battle_test.run(argparse.Namespace(...))` as `tagteam_test.py` does; `battle_test.fast_boot_env(cpu, stage, rules, judge, strength)` gives the
env. The log is `<out>/run_<fps>.log`.

**Saving is blocked** (`PSPRECOMP_NO_SAVE=1`, set by every `battle_test.Game`, `mp_test`, `xdev_test` and `fast_start.py`; `BT_ALLOW_SAVE=1` turns it off in `battle_test.Game`):
`sceUtilitySavedata` writes (save / autosave / makedata / writedata), deletes and erases return success without touching the disk (`[NOSAVE] blocked ...` in the log),
the save manager (Triangle on the list) is off, and the cloud glue is not started (no daily backup, no sync, `[CLOUD] off`). Loads still work. Every run uses a private copy of the
memory stick (`<out>/ms0_<fps>`), without `cloud.ini` / `cloud/` (copied with those excluded; `fast_start.py` refuses a work folder that has them and fails if the log shows `[CLOUD] Google Drive sync on`).
`BT_MS0=<dir>` picks the memory stick for any `battle_test.Game` tool.

Tools using it: `battle_test.py` (default `--direct`), `tagteam_test.py`, `fps_parity.py`, `combo_timing.py` (all through `battle_test.Game` + the default walk, which
`Game` turns into the direct start unless `BT_BOOT=replay`; a `--direct FILE` of another recording is still replayed), `tagteam_acc_test.py` (fast start with
`--party-save` / `PSPRECOMP_TEST_FB_PARTY_SAVE=1`: Party A = the save's own five-member Party A, as the recorded party walk's; `BT_BOOT=replay` = that walk),
`release/test_install.py` (through `battle_test.py run`), `deck_battle.py` and `android_battle.py` (`battle_test.remote_boot_env`: the fast-start env goes into
the remote game's env; fallback `--menu-walk` on both, `--direct` / `BT_BOOT=replay` on android_battle; the remote runtime must contain the fast start, i.e. be built from main >= 0ae0a879).
`fast_start.py --party-save` gives the same party from the command line.

**Fast online start (`tools/mp_fast.py`, 2 Dec).** Two or more copies reach a genuine online fight without walking the title / start menu / Communications menus.
- Boot: `PSPRECOMP_TEST_FAST_BOOT=1` + `PSPRECOMP_TEST_FAST_COMM=7` (set by `mp_test.Copy` when the fast start is on): the title loads the save itself and its way out
  launches the Communications > Group Battle app directly, the way the start menu's launcher does for that row (`tagteam_menu.cpp` `sm_push_hook`: `FUN_088ECF90`,
  `FUN_0890E61C` = network init, the launcher's request record at 0x09B6D830, `FUN_08A6CF2C(*0x08A6D710)`; arg 0 / 2 / 4 / 5 launch the other `FUN_08A1B278`
  rows instead: Online Lobby / Friend Cards / Artifacts / Send card, `PSPRECOMP_TEST_FAST_COMM=0` lands on the Online Lobby's 16 lobbies). The Group Battle screen is up ~5.5 s after the start.
  Tag modes: `PSPRECOMP_TEST_FAST_COMM_TAG=1` (= the Mode Select's choice: tag mode on) and the host's lobby record in the copy's settings (`tagteam_lobby=<mode>,<size>,<fill>,...`,
  what the Mode Select writes). Saving stays blocked (`PSPRECOMP_NO_SAVE=1`).
- The lobby itself is the real thing: A creates the room, B searches and requests entry, A starts, party / setup / line-up records travel in the game's lobby packets, the
  battle runs on the game's network object (NETLINK / NETSYNC / TTLOCK as always; mp_diverge compares line-up, banters, roster and result as before). Only the pad presses
  are driven, event by event: each step waits for the log line the previous one made (`[ADHOC] matching N started`, `match N event 1/2` (needs `PSPRECOMP_ADHOC_LOG=1`, set), `joined group "<n>"`,
  `[PARTYSEL] up: / now party A n, party B m` (test log of Party Select's ready test), `[LOBBY] host: mode` (setup screen), `[TTCPU] row N ... is this player's own`)
  and a lost press (screen still loading) repeats after a timeout instead of the walk's fixed naps; with `--ff N` (default 4) the menus run at N x real time until the
  lock-step starts (debug socket `FF`, switched off before the fight). The plain (non-tag) Group Battle logs no setup-screen / player-row line: it keeps the old walk's gaps there.
- Team layouts online (3 Dec, lobby-rework): the host's default layout `PSPRECOMP_TAGTEAM_LOBBY_TEAMS="0,1,1"` (env of the host copy, `--env`), or through the Battle Lobby's own TEAMS row: `MP_LOBBY_TEAMS_UI="down,down,left"` in the harness environment (3-4 copies: after the picks the host presses Select, Up (the TEAMS row), Cross, then the listed presses, Circle twice; shots `lobby`, `lobby_edit`, `lobby_teams`, `member_panel`, `setup_teams` with `--shots`). `PSPRECOMP_TTNET_LOWHP=1:900,0:2700` kills slot fighters at lock-step frames to decide the match; compare `[TEAMS]` lines of every copy.
- Not done: driving the matching events inside the runtime (host auto-create, joiner auto-join) so that no press is needed: the Create Room / Search / request / Start / YES /
  party / player-select presses are the game's own UI, and replacing them means re-implementing its lobby state machine; the presses cost ~10 s of the ~50 s, the rest is the game's loading.
- Options: `mp_fast.py --work W [--work-b W2] --mode plain|team2|team3|tagduel|ffa [--n 3|4] [--ff N] [--slot N] [--secs N] [--shots] [--env 'K=V ..']` (standalone, prints the
  lock-step statistics); `mp_diverge.py ... [--walk fast|old] [--ff N]` (same options and output as before); `mp_test.py ... [--walk fast|old]`; `tagteam_test.py --baseline ... [--walk fast|old]`.
  3-4 copies (`--n`, tag modes only; reuses `xdev_test.lobby_enter`; the 5-row party fill is off, `MP_FILL_PARTIES=1` turns it on).
- Measured on this host (2 Dec, load 3-13): time to the lock-step fight, mp_diverge team2 lan: old walk 148 s, fast 52 s; plain Group Battle (mp_test): 133 s -> 53 s;
  team3 52 s; ffa 52 s; 3 copies FFA 108 s, 4 copies FFA 139 s (the sequential player picks take ~40 s of it). NETSYNC 0 mismatches in all.
- 9 Dec: **the fighter picks are driven by each copy's setup screen state** (`mp_fast.pick_fighters`: the
  `[TTGB] setup screen ... state N` lines, 7 = the list, 5 = Player Select / its YES dialog; what the widget states are: menu-quickbattle.md 12.4, values seen at runtime: tag-team.md): every copy picks at the same time, Cross on the list opens Player
  Select, Cross in it (after copy i's i Right presses) until the copy logs its own row; a picker reopened by a late Cross is closed with Circle. Measured
  (load 9-16): team2 picks 3 s (old gaps 10-19 s), 3 copies 4 s (old 31 s). `MP_PICK_OLD=1` = the old fixed gaps, one copy after the other. The plain Group
  Battle logs no setup-screen states and keeps the old gaps.
- 9 Dec: **no wait for an inline lobby that never opens**: the host's Battle Lobby opens by itself only in the team modes (`tagteam_menu.cpp`: lobby mode != 3),
  so the plain Group Battle and the free-for-all no longer wait 25 s (x the load scale) for it (`mp_fast.no_inline_lobby`; `MP_INLINE_WAIT_OLD=1` = wait).
  2-copy FFA to the fight: 36 s (was ~52-77 s); plain: 17 s less.
- Kept on the old walk: `MP_B_RIGHT` (B picks another fighter) is only honoured by `--walk old`; `mp_forfeit.py` / `mp_take.py` use `mp_test.walk` and so the fast start too
  (their `before_enter` hook still runs); the real-device `xdev_test.py` uses the fast online start on every copy since 9 Dec ("Real devices" below).

**Kept on the menus / walk (and why).**
- With `--walk old` / `MP_WALK=walk` (the fallback), `mp_test.py`, `mp_diverge.py`, `mp_party5.py` (on its branch), `mp_forfeit.py`, `mp_take.py`, `xdev_test.py` (all call `mp_test.walk`) and the shell rigs `~/dissidia/walktest/mp_drive.sh`,
  `gb_drive.sh` / `gb_fight.sh`: a two-copy online fight cannot be started by writing state in each copy (the fast online start above skips only the part before the lobby and times the presses by log events; the matching handshake stays real). The fight is made by the Communications lobby's real
  ad-hoc matching session between the two processes: A creates the room, B searches and requests entry, A accepts, then the party / settings / line-up records
  travel in the game's own lobby packets and the lobby app builds the network object the battle's lock-step (`FUN_0890D664`, the network task) runs on. A fast
  start on each side would leave two unconnected battles with no net session (and the same fighters/stage on both would still not link the pads). Skipping
  it needs a re-implemented lobby handshake (fake matching events on both sides), which is not a fast start any more. The part that could be skipped (copyright,
  title, start menu: ~25 s of the ~2 min walk) is not worth a second hook set (the start-menu push goes to Quick Battle in fast mode), so the rigs stay as they are and keep `PSPRECOMP_NO_SAVE=1`.
- Menu / flow tests: `tests/replays/tagteam_flow_*_walk.txt`, `tagteam_menu_walk.txt`, `tagteam_sp_lobby_walk.txt`, `sp_setup_walk.txt`, `sp_cpu_walk.txt` (the party / setup
  screens' own presses, Square / Select on the setup screen), `run.sh --quick-battle` / `quick_battle.py` (a user feature that lands in
  Player Select, not a test start).
- `squall_revolver_drive.txt` is a stick recording played in a fight, not a way to reach one.

## Pressing two-button moves in online runs (`mp_menus.py --press`, 19 Dec)

- `--press "<copy>:<s>:<hex mask>[,<mask>..]:<ms>[:<shot>];..."`: <s> seconds after that copy's battle started it holds the mask for <ms>. A comma list is a sequence, each mask held <ms> (`200,2200` = R, then R + Circle). Masks are battle_test BTN bits: L 0x100, R 0x200, Triangle 0x1000, Circle 0x2000, Cross 0x4000, Square 0x8000.
- The chords (docs/controllers.md): Brave assist = **L + Circle** (`100,2100`), HP assist = L + Square, summon = R + Circle (`200,2200,200`), EX Mode = R + Square (`200,8200,200`); in EX Mode an HP attack (Square) that lands starts the EX Burst.
  - Older notes say "headless pads never call an assist": those runs pressed R + Circle (the summon chord). With L + Circle a headless assist call works for slot fighters and extras.
- `--battle` second 14 is about battle age 19 s: the battle clock starts ~5 s after the copy's battle start.
- Gauges: `PSPRECOMP_TAGTEAM_GAUGESET=<role>:<s>:<ex>:<assist>` (-1 = leave). Online roles: `slot0` / `slot1` / `extra0` / `extra1` (the first started extra of that side, the same fighter on every machine). Full = 10000 for both.
- Picks: `--main-rights a,b,c` = Right presses on each copy's Player Select (0 Lightning char 31, 1 Vaan char 30, 2 char 27; the default is i Rights for copy i).
- Another save for every copy: `--env MP_SAVE=<ms0 dir>` (mp_test copies it per copy, the source is not touched). The user's own saves are on the RP6 at `/sdcard/Android/media/org.psprecomp.game/game/ms0/PSP/SAVEDATA` (GameData00 = "Ender": Vaan has a manual summonstone); `adb pull` that folder into `<dir>/ms0/PSP/`.
- Summonstones: ids 0..0x0B are AUTO (never asked for by a press); `PSPRECOMP_TAGTEAM_TESTSTONE=<slot stone>,<extra 0 stone>` writes side 1's stones when the save has no manual one.

## Players screen actions by event (`G tt.<action>`, 16 Dec)

The online players screen (Free-for-all / Teams) takes its actions over the debug socket, so a harness does not walk the menus with button presses
(user, 16 Dec: "Add event based actions so harnesses don't have to menu walk with button inputs"). The runtime's `G <text>` command hands the text to the
game's handler (`psp_debug_socket_set_game_handler`, game code in `tagteam_menu.cpp`); the players screen runs the action on its next tick, as the press
it stands for, so the same code runs as for a player, and the socket replies `OK <len>` + text or `ERR <reason>`:

| Action | What it does |
|---|---|
| `tt.state` | JSON: screen up, host, rows (kind, local, main, tag, job, job_tag, team, ready), cursor, field, job drawer open (`{"screen":false}` when the screen is not up) |
| `tt.clock` | the battle's age in seconds, on any screen (`0.00`: no battle runs). `mp_menus.py` times `--tagmenu`, `--press`, `--lstick`, `--rstick`, `--drive-delay` and the length of the fight by it, so a slow PC gets the same fight |
| `tt.pick main` / `tt.pick tag` | opens the game's Player Select for the own MAIN / TAG-IN (the character grid itself is still pressed) |
| `tt.job main <0-15>` / `tt.job tag <0-15>` | sets the job through the job drawer; an advanced job (10-15) is refused: `ERR advanced_job:_combine_...` |
| `tt.team <0-5>` | the own team (Teams mode) |
| `tt.cpu_team <k> <0-3>` | CPU row k's team (host) |
| `tt.strength <1-9>` | the CPU strength (host) |
| `tt.add_cpu` / `tt.remove_cpu` | a CPU row more / less (host) |
| `tt.ready` | READY on / off (member) |
| `tt.done` | DONE (host; the Battle Lobby opens when everybody is ready) |

`mp_menus.py` uses them for jobs, teams, CPU rows, READY and DONE (helper `ev(c, cmd)`, retried while the screen is not up); `MP_EVENTS_OLD=1` goes back to
the press walk. From a shell: `printf 'G tt.state\n' | nc -q1 127.0.0.1 <debug port>`. `PSPRECOMP_TAGTEAM_EVENTS_OFF=1`: the game registers no handler.
Every action logs `[EVENT] tt.<action> -> OK|ERR <reply>`.

## Skipping the menu walk (`--direct`, the default)

The picture-by-picture menu walk takes about 100 s to reach the fight. `--direct` replays a recorded pad sequence inside the game
(`runtime/direct_battle.cpp`) and gets to `[TEST] battle started` in about 30 s (Squall vs Lightning, stage 12, no screenshots until the HUD is up):

    battle_test.py run --work W --script S --out /abs/dir                     # tests/replays/quick_battle_walk.txt (the default)
    battle_test.py run ... --direct my_walk.txt --ff-menus 4                  # another recording; --ff-menus defaults to 4 with --direct

- **How**: the game polls the pad once per frame, and the poll number is the one clock that does not change with fast-forward. The first part is rule
  driven (CROSS 3 polls of every 15 until the save has loaded; the runtime turns `PSPRECOMP_SAVEDATA_AUTO` on for the replay because the save list dialog
  reads the host pad, not the filtered one), the rest is the recorded rows, each as polls since the save loaded and a pad mask. The runtime logs
  `[DIRECT] replay finished`; the harness then waits for the HUD, starts the clock as the normal walk does, and fast-forward goes off.
- **Speed limit**: 4x. The replay finishes at the same poll at 8x and unthrottled too (the poll count is deterministic), but loads run in host time, so the
  recorded gaps get too short and the game falls back to the menu or never enters the fight. 6x failed in a try as well.
- **Flags** (test only, off by default): `PSPRECOMP_TEST_DIRECT_BATTLE=<file>` replays a recording; `PSPRECOMP_TEST_PAD_RECORD=1` makes a normal harness walk
  log its pad (`[PADREC] <poll> <mask>`, and `[PADREC] loaded <poll>`). Another character or stage: record a walk (`battle_test.py run --menu-walk --char X --stage N ...` with
  `PSPRECOMP_TEST_PAD_RECORD=1`), then `tools/walk_extract.py run_30.log walk.txt` and pass `--direct walk.txt`.
- The pad filter is the one in `framerate.cpp` (`jecht_grid_filter` calls `dissidia_walk_filter` first), and the save events are two counters in
  `psp_hle_utility.cpp` (`g_savedata_list_opened`, `g_savedata_completed`).

## Finding a stat the HUD shows (BRV, HP...) in guest RAM, and what keeps a test fight alive

**Which functions one run calls and another does not** (Aerith inert, 19 Nov): run both with
`PSPRECOMP_FIRSTCALL=08800100:/tmp/fc_<run>.txt` and mark phases in the test script with `gate 08800100 <1..15>` (`gate 08800100 0`
ends the last one; the byte is unused kernel space). The file gets `F <phase> <fn> prev=<last fn entered>` for each first call and
`C <phase> <fn> <count>` per function when the phase ends; diff the `C` sets of an idle phase and an input phase across the two runs.
`prev` is the last function entered, not the caller: for the caller use `PSPRECOMP_TRACE_CALLS=<fn>` (EBOOT functions only, first
400 calls each) or `PSPRECOMP_MEM_WATCH=<addr>` on the field the function should have written. Test-script button names are upper
case (`tap CIRCLE 100`); a lower-case name is ignored with `[TEST] unknown button`.

Notes from the Jecht combo work (2026-11-11), for whoever needs a live value again.

- The fighter struct (`actor`, the block `g_fighters` points at) holds only *base* stats at `+0x10A8..+0x10B8` (`450 <BRV base> <HP> 100 23`);
  `+0x10B0` is the HP the harness keeps for the dummy. The **current bravery is not in the actor (0x0000-0x3000), nor in the info
  block at `+0x2F8..+0x304`**: dumps over 3 hits showed no int or float that follows the HUD there.
- `PSPRECOMP_TEST_DUMP=1` logs `[TESTDUMP]` word dumps of the player and the dummy at every action change
  (`PSPRECOMP_TEST_DUMP_RANGE=lo,hi` in hex offsets, default 1000,1400; also the 0x600 bytes behind the info pointers).
- **The `scan` script command** is the general tool: `scan <min drop> <max drop> <max value>` snapshots user RAM
  (0x08800000..0x0A000000) and keeps only words that fell by that much since the last scan (three encodings at once: int,
  int x 100, float). Put one scan before the first hit and one after every hit (`+0 scan 0 0 99999` first, then `+2300 scan 30 700 3000`
  after each Rush); after two or three hits few words are left, and the log lists them with the words around them and every word in RAM
  that points just before them (the owner). Guest addresses must be masked with `0x07FFFFFF` before indexing `g_ram`
  (forgetting it reads the wrong memory and finds nothing).
- Result so far: after 3 Rush hits the only survivor was a **float at 0x09AE9DCC** (2291 -> 2103 -> 1915 -> 1725, about -188 per
  hit, same address in every run) inside a small object (vtable-like `08AC03B8` before it). It does not match the HUD's own numbers
  (the HUD dropped about 234 a hit) and is probably a gauge animation object, not the stat; the real BRV is still unlocated.
- **Why fights ended mid-sweep**: every Rush takes ~190-230 bravery; after ~5 hits the dummy is BROKEN, from then on the attacker's
  hits do HP damage (the player's bravery, 4000+), and the game's KO check runs inside the update, before the harness rewrites the
  dummy's HP each update. Fix used: in AI-off mode the dummy's HP is rewritten to 100,000,000 every update, so a hit cannot reach 0.
  Taking Jecht's equipment off (the user's tip) lowers his damage and would delay the break; not needed with the big HP pool.
- A *frozen* dummy (`PSPRECOMP_TEST_FREEZE_CPU`, time step 0) is no good for combos: its hit reaction never finishes and the attacker
  hangs in hit-stop (Jecht stuck in script 10031 with a constant motion time). `PSPRECOMP_TEST_AI_OFF=1` instead blocks the CPU pad's
  bit setters (`FUN_08AB387C` / `FUN_08AB38C4`; pad object `+4` state, `+8` pending, `+12` previous) so the CPU never presses a
  button, and lets it run and react normally.

## Combo input windows across frame rates (`tools/combo_timing.py`)

**Optional part of the parity tests (15 Nov):** `fps_parity.py run --jecht-combos` (or `combo_timing.py combos --work W`) runs this after
the parity games, at every rate the settings offer (30, 60, 90 ... 240; `--rates` / `--combo-rates` to pick fewer, `--jobs` games at once,
default 4), and judges it: every script a probe starts at 30 fps (chain move, too-early / too-late repeat, HP
finisher) must start at every rate, first and last probe delay within `--tol` 34 ms (one 30 fps update), and no rate may start a script
30 fps never does; exit code 1 otherwise, results in `<out>/jecht_combos/combos.txt`. It now boots like the parity tests: the recorded
walk with the fighter swapped in (`PSPRECOMP_TEST_CHAR_SWAP=15=20`, ~35 s to the fight instead of ~3 min; `--menus` for the old picture
walk), on the GPU when there is one (`--gpu`), analogue camera off, 3 s settle before the first trial. The verdict was checked against
the saved 11 Nov results: PASS for the windows after the action start step fix (120 fps within 25 ms of 30 fps), FAIL naming Rush >
Neutral 2 / Up 2 (317..408 vs 267..358 ms) for the ones before it. Checked in the game (15 Nov, 30 and 120 fps, box shared with 6 parity games): PASS in
30 min (`--rates 30,120`). The 30 fps windows are the ones measured on 11 Nov (Rush > Neutral 2 267..358 ms, Neutral 2 > Neutral 3
542..633 ms); 120 fps: Rush > Neutral 2 / Up 2 identical, Neutral 2 > Neutral 3 / Up 3 8-17 ms earlier, the HP finisher at 600 vs 633 ms
(a single probe delay: the narrowest window). One fight ended during the run (time limit) and its batch was replayed in the next one.
The sweep is adaptive: a 1/30 s grid, then 1/120 s only between neighbouring probes whose outcome differs (same windows as the full
1/120 s grid on all four saved 11 Nov runs, with 40-50% of the trials).
**All eight rates (15 Nov, `--jobs 3`, 1 h 53 min next to the roster run): FAIL, one real finding.** Rush > Neutral 2 and Rush > Up 2 are
accepted 308..400 ms after the Rush at 90 and 150 fps against 267..358 ms at 30, 60, 120, 180, 210 and 240 fps (41 ms late: a press timed
for 30 fps can miss the chain). Neutral 2 > Neutral 3 / Up 3 are within 34 ms everywhere; Neutral 3 > HP 575..733 ms at every rate
(30 fps: 600..733). 90 and 150 fps are also the rates where Exdeath's multi-hit lands late (see the parity findings); not fixed.
Harness lesson from the first all-rate run: the HP finisher sweep KO'd the dummy (only parity runs cleared its live HP damage), after
which every trial timed out and the HP step silently shrank. Now the dummy's HP damage is cleared in every AI-off run, trials start with
`home`, and the verdict reports a step where over a quarter of the trials could not be played as a harness problem.

Built 2026-11-11 for Jecht (his chain inputs have 3 to 5 frame windows at 30 fps; the wiki list is
https://dissidia.wiki/Jecht_(Dissidia_012)/Combos). One battle per frame rate runs in parallel (own display / port / memory stick); the CPU
fighter has no AI input (`PSPRECOMP_TEST_AI_OFF=1`) but is hit normally; trials are fed as script batches (`batch`), so menus are walked once
per rate.

    combo_timing.py sweep  --work ~/dissidia/work_x --rates 30,120 --prefix 'CIRCLE@800=10001' --probe CIRCLE:n --from 150 --to 700
    combo_timing.py combos --work ~/dissidia/work_x --rates 30,120      # Rush > N2/Up2 > N3/Up3 > HP, the window of each step

A trial: wait until the player and the dummy are idle (`waitidle`), `place` both at a fixed spot, press the prefix inputs (each pressed a fixed
delay after the previous move's script id appeared, `sync <script id>`), press the probe D ms after the last move started, and log which
script id follows. The accepted window of a transition is the set of D that start the chain move; the same D grid (every 1/120 s) is used at
every rate, so windows compare directly. Jecht's moves: Rush = Circle (script 10000 while the button is down, 10001 the rush itself);
Neutral 2 = Circle again (10004); a Circle outside the window starts 10030/10031 (the "repeat"); HP = Square.

Things that broke the first runs, now handled (see also "Making automated runs fast"):
- Every hit pushes the dummy on (42 m after 18 trials, out of the arena, where the game runs into unrecompiled code and logs a line per
  call: a 42 GB log). `place` puts both fighters back at fixed spots; `Session` aborts a game whose log passes 1.5 GB.
- A dummy still in a hit reaction does not take the next hit, and no hit means no chain: `waitidle` waits for the dummy's motion to be 1 / 2.
- The per-update fighter log (`PSPRECOMP_FIGHTER_LOG`) is tens of GB at 120 fps: off in these runs, only `[TEST]` lines are kept in memory
  (the first version kept every line: 23 GB of python memory).
- A fight has a time limit; when it ends the game starts a new fight and replays the initial script. `Session.submit` notices and plays the
  batch again in the new fight.
- The dummy gets 100,000,000 HP (a broken dummy takes HP damage and the KO check runs inside the update).

## Debug menu options for playtesting (Settings > Debug page)

Added with `psp_settings_add_debug_toggle` (runtime/include/psp_settings.h: a game module adds on/off rows, this session only; Dissidia's are registered in `runtime/framerate.cpp`).

- **Enemy AI** (On / Off): Off skips the CPU brain tick (`FUN_08A64400`, brains in CPU mode), so the CPU fighter never chooses an action; it stands and takes hits. It starts to apply about 7 s into a fight (the intro waits for the brains). `PSPRECOMP_DBG_NOAI=1` starts with it off.
- **Jecht Combo Timing** (On / Off): for the player's Jecht, any combo step (ground and air). The screen edge flashes green when the window for the next press opens, and each attack press (Circle, Square, Triangle) shows GOOD / TOO EARLY (n ms) / TOO LATE (n ms) as a toast and a red or green edge flash. It reads the game's own rules, nothing is tabled (framerate.cpp, "Debug menu: Jecht combo timing helper"):
  - **Brave chain steps** (Rush > Neutral 2 / Up 2 > Neutral 3 / Up 3, and the air chain): the move picker asks the chain check `FUN_08AB81E0` for each candidate; its table is a list of 8-byte elements `{action id, start, end}` where element j follows element j-1's action while `start <= actor+0x1A8 (motion time, ticks) < end`. The hook reads that table live. Jecht's table lists a "repeat" move (the id with more than one window: 1629 for Rush at [8,20) and [26,38)) around the chain moves (1664 / 1665 at [18,28)), and the repeat wins where they overlap, so the real window is the chain move's minus the repeat's: Rush > N2 / Up 2 ticks 20..26, N2 > N3 / Up 3 38..44, Stream > next (air) 40..46. Measured at 30 and 120 fps: every press the helper called GOOD started the chain move, every TOO EARLY / TOO LATE started the repeat move.
  - **HP finishers** (Square after Neutral 3 / Up 3 / Down 3): not in the table; timeline flags. Op 0x004C holds `+0x196` bit 4 (lockout range) and a press in it latches `+0x5B4` bit 2; the window is `+0x195` bits 0 / 1 or `+0x194` bit 7 (ops 0x36 / 0x37 / 0x3A). The helper hooks the three gate functions (`FUN_08B334D0`, `FUN_08B33508`, `FUN_08B33544`, a0 = actor, they return the bit unless the latch is set): open = GOOD, lockout = TOO EARLY, closed after having been open = TOO LATE. Checked at 30 fps: HP started only for presses the helper called GOOD.
  - Presses are the host pad's (`psp_ctrl_last_sample`: keyboard, pad, scripts): Circle (Brave) and Square (HP) only, never with L or R held (dodge, dash and dodge cancel are R + Cross / Triangle), and only while the fighter is in a move: after a move ends the game keeps its "current action" fields (`+0x101C` pointer, `+0x1A8` motion time), so a press from neutral was being judged against the last move and read TOO LATE. A press so early that the game ignores it (before the move accepts any input) is judged against the table with the motion time at the start of that update; (the chain table is read from the global, so this works from the first press.)
  - Only Jecht's own attack moves (script ids 10000-10199) count: the dodge, dash and guard have timeline windows of their own. The chain table is read from its global, the pointer at `0x08AB8388` (the move picker `FUN_08848160` loads it as `*(0x08AC0000 - 31864)`; it is the same table the chain check gets inside a move), every update, so the flashes work from the first hit without any press. (Caching the table from the chain check's calls was wrong: a move started from neutral calls it with the fresh-start table, which made the windows vanish after every fresh Rush; before that, nothing showed until a chain press had been made.) The edge flashes green when a window opens and orange when it closes with the move still running (not when a press started the next move). When the move is over the game keeps its last "current action" and frozen motion time, which looked like a window that never closes.
  - Env: `PSPRECOMP_DBG_COMBO=1` starts with it on; `PSPRECOMP_PRESS_LOG=1` logs `[COMBO]` lines, `[CHAIN]` (the elements reachable from the current action) and `[FLAGS]`.
- Not done: infinite enemy HP / bravery or zero player damage. HP is held by `+0x10B0` in test runs only; the live bravery value was not found in RAM (see "Finding a stat the HUD shows"); a hit takes exactly 115 BRV off in the test setup whatever attacker stat words (`+0x10A8`, `+0x10AC`, `+0x10B4`, `+0x10B8`) are zeroed.
- The game's own pressed test (`FUN_08AB399C`, the press latch's hook) returned no edges for the scripted Jecht chain presses at 30 or 120 Hz in test runs (`press latch: ... 0 edges` in the `[FPS]` line), so the press latch may not be doing anything for these inputs; not investigated.

- Jecht's Circle / Square are handed to the game on a 30 Hz grid above 30 fps (`jecht_grid_filter`, `PSPRECOMP_JECHT_GRID=0` to turn it off): the Jecht Combo Timing helper above therefore sees each press on a grid update, and a press can reach the game up to one 30 Hz frame after you pressed it. Details and measurements: docs/frame-rate.md "Jecht timed windows on the 30 Hz grid".

## HDR output

`tools/hdr_check.py --work <work folder>` (about 1 min, no HDR display needed): boot screens stay at or below paper white, Terra's Meltdown rises above it, in colour too, and the bare floor does not. The
test-script command `rec <n> <dir>` writes the next n presented frames at an exact game time (the debug socket's `REC` does the same at once); with `PSPRECOMP_VK_TEST_HDR=1|2|3` each frame
also gets a `.f32` with the unclamped output (RGBA float, bottom row first). `PSPRECOMP_GE_AB=1` with HDR on shows whether the scene still equals SDR. On a phone:
`android_battle.py --hdr <highlights level>`. With no `PSPRECOMP_HDR` and nothing saved, a game window on an HDR desktop runs in HDR: set `PSPRECOMP_HDR=0` for SDR timings and captures there.

## Frame pacing and vertical sync (issue #67)

`PSPRECOMP_PRESENT_STATS=1` logs `[PRESENT_STATS]` every 5 s: present-to-present mean, standard deviation, median, p99, max and
"uneven" (frames shown for more than 1.5x the median). The test-script command `vsync <0|1>` switches vertical sync in the middle of a
run (A/B of the same fight); `BT_DISPLAY_MODE=fullscreen` makes `battle_test.py` run fullscreen, the way players do. Measure on a real,
lit display: with the screen locked or powered off the compositor throttles a waiting (FIFO) swap to 60 Hz, which looks like a pacing
bug and is not. Measured on a 3440x1440 175 Hz VRR monitor (GNOME 50 Wayland, VRR mode on, AMD, Vulkan), 150 fps fight
(`~/dissidia/vrr_run.sh` on the desktop), per 5 s window: vertical sync off (MAILBOX) 6.67 ms, standard deviation 0.14-0.75; on
(FIFO) 6.67 ms, standard deviation 0.14-0.63, at most 2 uneven frames. On a fixed 175 Hz refresh FIFO would put 150 fps frames on a
5.71 ms grid (5.7 / 11.4 ms); even 6.67 ms frames mean the refresh followed the game. Both modes show a single 20-26 ms frame every
few seconds: that comes from the game side, not from presenting.
A test script turns the clock pacing off, and with it Unlocked and the VRR cap: set `PSPRECOMP_L30_PACE=clock` to measure them. Frame replay needs it too, and `BT_FF=0` with `fast_start.py`, which otherwise fast-forwards through the fight.
If FIFO hitches to 20-26 ms many times a second, check the desktop first: `vkcube --c 1750 --present_mode 2 --wsi wayland` takes 10 s
at 175 Hz on a healthy one (it took 40 s on a desktop whose graphics driver and window manager had been updated without a restart).
Below the display's rate the game never waits for the screen, so `[PRESENT_STATS]` looks even with and without VRR. Proof of VRR is the
display's own refresh: on Windows time `D3DKMTWaitForVerticalBlankEvent` next to the game (165 Hz laptop, 90 fps cap: 91 refreshes a second
with VRR, 165 without).

## Building the Android APK on this host
No desktop needed. One-time setup (done 14 Nov, ~2.7 GB under `~/dissidia/android_vk` and `~/dissidia/android_local`):
- Full NDK r27c: `unzip ~/andtc/dl/android-ndk-r27c-linux.zip` into `~/dissidia/android_local/ndk_unz`, linked as `~/dissidia/android_vk/sdk/ndk/27.2.12479018` (the copy in `~/andtc/android-ndk-r27c` is stripped, no `build/cmake`); `build-tools`, `platforms`, `platform-tools` link to `~/android-build/sdk`.
- Pinned sources (toolchain/versions.json: freetype, sdl2, mbedtls, ffmpeg, glslang, libadrenotools, liblinkernsbypass) downloaded to `~/dissidia/android_local/cache`, then
  `python3 psprecomp/android/build_deps.py --sdk ~/dissidia/android_vk/sdk --cache ~/dissidia/android_local/cache --cmake /usr/bin/cmake --ninja /usr/bin/ninja --out ~/dissidia/android_vk/and_deps29 --api 29` (4 min).
- Skeleton: `PATH=~/android-build/jdk/bin:$PATH python3 psprecomp/android/make_skeleton.py --sdk ~/android-build/sdk --sdl-src ~/dissidia/android_vk/and_deps29/src-sdl2 -o ~/dissidia/android_vk/skeleton.apk`.
Build: `games/dissidia/tools/build_apk_local.sh [psprecomp dir] [work folder with output/ + overlays/]` (copy at `~/dissidia/tt/build_apk.sh`) -> `~/dissidia/tt/dissidia_tt.apk`. It builds the core + game in `~/dissidia/android_local/tt` (`-DPSPRECOMP_ALLOW_STALE=ON`, the work folder's generated code is older than the emitter), packs shaders and signs with `android/debug_key.json` (same certificate as the desktop builds, so `adb install -r` upgrades in place). Full build 1 m 51 s (20 cores), unchanged rebuild 6 s; the APK has the same entries and a libmain.so within 2 KB of the desktop build.

## Frame-rate parity tests (`tools/fps_parity.py`)

Every move of every playable character has to play at every frame rate the settings offer (30, 60, 90, 120, 150, 180, 210, 240) as it
does at 30 fps, the PSP's rate (issue #55: Exdeath's teleport and Squall's ground moves at 60 fps). `fps_parity.py` checks that,
character by character, with no menu walking per character:

    fps_parity.py run --work W [--chars all | exdeath,squall,10] [--rates 30,60,...,240] [--jobs 5] [--repeat-base] [--out DIR]
    fps_parity.py compare DIR [--frame-tol 1 --pos-tol 0.25 --pos-rel 0.05]   # judge finished runs again
    fps_parity.py show DIR squall 1454 mash                                    # one trial at every rate, side by side, 30 Hz frames
    fps_parity.py chars                                                        # the 31 playable characters and their charIds
    tests/run_fps_parity_test.sh W [out] [run options]                          # the same as a test (exit code 1 on a difference)
    fps_parity.py run --work W ... --jecht-combos [--combo-rates 30,120]         # optional: Jecht's chain windows too (combo_timing.py), every rate by default
    fps_parity.py run --work W --chars none --jecht-combos                       # only the Jecht combo test, every rate (30..240)

Output: `DIR/summary.txt` (characters x rates), `DIR/<char>/report.txt` (every failing trial and why), `DIR/results.json`.

### How a run works

- **One game per character and rate**, in parallel (`--jobs`), each with its own display / port / memory stick copy. On the GPU by
  default (`--gpu auto`, see "Rendering on the GPU without an X server").
- **Any character from the one recorded walk.** `--direct` replays `tests/replays/quick_battle_walk.txt` (Squall vs Lightning) and
  `PSPRECOMP_TEST_CHAR_SWAP=15=<charId>` (runtime/direct_battle.cpp) swaps the fighter. What the menu hands the battle is the block
  at 0x09AFB8A0 (FUN_088FB1A4 copies it): per side a 0x1060-byte fighter record (stride 0x1060) that starts with a copy of the
  character's 0x778-byte save record (byte 0 charId, byte 1 level, abilities...; the CPU side's is generated), and at +0xF3A the object
  table id of the model the loading screen (FUN_0888C4C8, `bs+2008`) loads (`P_<code>_1P`: object table `*(0x089D4968)`, byte 6
  charId, byte 7 costume 1, byte 8 type 0; +0xF3E is the assist's `_A` entry). Team structs (count byte, charIds, stride 0x38)
  follow at +0x272F. On every pad poll a side whose record holds `<from>` gets `<to>`'s own save record (save records at
  `*(0x089D712C) + 0xF58 + 0x778 * index in the 31-entry id list at 0x089CBC98`), its charId and its model id. Lightning under test
  uses `15=31,31=15` (the dummy becomes Squall). Things that did NOT change the fighter: the menu's selectable list, the grid cells
  (their +4 is not a charId), the battle setters FUN_08A48DB0 / 08A491E0 and FUN_089132A4 / 089121F4 (not on the Quick Battle path),
  FUN_08846E18 (charId -> object entry; not called there), the team structs alone.
- **The dummy**: the CPU fighter never presses a button and its brain does not tick (`PSPRECOMP_TEST_NO_AI`, `_AI_OFF`) but it runs at
  the normal time step and reacts to hits; 100,000,000 HP so no hit ends the fight.
- **Trials**: the game lists the player's plya actions (`action -1 player`: id, script, `later` +3, `side` +5 2 ground / 1 air,
  `button` +0x0F 1 brave / 2 HP); the tool writes the trials into the running battle (`batch`). Each trial: `waitidle`, `home 3.5 0 0`
  (dummy at stage point 0,0, player 3.5 m away, both turned to face each other with FUN_08835BA4, velocities zeroed), then
  - every action, **plain**: `action <id> player` (air actions 0.4 s after a jump);
  - first presses of an attack, **mash**: the same, plus the move's button (Circle / Square) tapped every 200 ms for 2.4 s, so the
    follow-up presses and chains run too;
  - movement every fighter has (pad input, not plya): jump, double jump, dodge, air dodge, dash (R+Triangle held), air dash, block
    (R held), run (stick forward 1.5 s), run + jump. They start after 1 s of settling. Running is camera-relative, so `run` also checks
    that the camera ends up in the same place.
- **Samples every update** (`PSPRECOMP_TEST_PARITY=1`, framerate.cpp): `[PAR] <ms> | player: script motion motion-time x y z fwd.x fwd.z |
  dummy: same | hits`; updates between two 30 Hz frames carry a `~` after the time. Every rate is a multiple of 30, so each has an update
  at game time k x 33.3 ms (the lattice) as well.
  `sync` / `waitidle` end on the lattice and event times are compared with a 0.01 ms tolerance (the sum of 8.33 ms steps is
  99.99999 at 100 ms), so a trial starts at the same game moment at every rate. `[PARHIT] <ms> dummy atkp=<id> react=<n> flags dmg by=`
  comes from FUN_0883A150 (take hit: a0 defender, a1 the 64-byte hit record).
- **Judging**, each rate against 30 fps, per trial: the player's script sequence and the dummy's motion sequence on the lattice (same
  ids in order, each change within `--frame-tol` 30 Hz frames); the dummy's hits (count, attack ids and reactions in order, time within
  `--frame-tol` frames, HP damage within `--dmg-tol` 3%: HP damage is the attacker's bravery, which varies by ~2% between two 30 fps
  runs); both paths (largest gap <= `--pos-tol` m or `--pos-rel` of the distance covered) at the best alignment within `--shift` 1 frame,
  in whole updates of the faster rate; peak heights within `--height-tol` 0.1 m; when the player is idle again.
- **Phase is not judged.** A move starts at the end of the first update after it was asked for: 33 ms after the press at 30 fps, 17 ms
  at 60, 8 ms at 120, so a faster rate can lead by up to a frame (the same 25 ms the Jecht chain windows showed). Comparing paths at a fixed
  game time would fail every move for that; the report counts the trials where the player ran ahead instead. `--repeat-base` makes a second 30 fps run: trials that differ between two 30 fps runs are reported as
  NONDETERMINISTIC, not as failures. With the GPU, two 30 fps runs agreed on every trial in the checks made (Squall, Exdeath).
- **Speed**: boot to fight ~35 s (`--direct`, 4x menus); then fast-forward. On the GPU about 10x real time at 30 fps, 3.5x at 120.
  `PSPRECOMP_TEST_NO_DRAW=2` (set by `--no-draw`) stops the draw calls once the clock runs (`ge_draw_request_no_raster`): 2.6x faster
  with llvmpipe, no gain on the GPU.

### Findings so far (15 Nov, Squall and Exdeath, 30 vs 60 / 120 fps)

- **Moves lead by up to a frame at high rates** (block, jump, dodge and most attacks were 0.3-0.8 m "off" in the first 100 ms when
  compared at the same game time): the phase described above, not a speed difference. Delaying the scripted presses by a whole frame
  (`PSPRECOMP_TEST_INPUT_DELAY=33.3`, `--input-delay`) makes the fast rates a frame late instead; the right delay would be 33.3 ms minus
  one update. Dodge and block still differ after the alignment (0.8 m / 0.3 m around the first frame).
- **Jumps get lower as the rate rises**: Squall's jump peaks at 4.10 m (30 fps), 3.94 (60), 3.85 (120), 3.80 (240); double jump 6.71,
  6.39, 6.21, 6.12; an Exdeath air action started 0.4 s after a jump starts 0.2 m lower at 120 fps and lands 67 ms earlier.
- **Multi-hit moves land a different number of hits, and at 90 / 150 / 180 / 210 fps every hit is one update late.** Exdeath's action
  1960 (script 10000, attack 1271 every 10 ticks): a hit every 166.7 ms at 30, 60, 120 and 240 fps, but 177.8 ms at 90, 173.3 at 150,
  172.2 at 180, 171.4 at 210: exactly the rates whose step (2/3, 0.4, 1/3, 2/7 ticks) is not exact in floating point. The summed motion
  time lands at 69.99999 instead of 70, so the event keyed at tick 70 fires an update later; 17 hits instead of 19 at 90 fps. Squall's
  action 1454 (script 10015): 2 hits at 30, 1 at 60; follow-ups chosen by a mash differ.
  Experiments (framerate.cpp): `PSPRECOMP_MT_SNAP=1` trims the step so the motion time lands on the step lattice; about half the hits come
  back on time (intervals 166.7 and 177.8 alternate), so another summed clock is involved. The rehit timer (FUN_0880ACBC, record `+68 <= 0`,
  reloaded from 0x089C6CA0 by FUN_0880AD28) is not it: counting 0 < t < 0.001 as run out changed nothing. Not fixed.
- **Repeatability (two 30 fps runs of the same character)**: what made runs differ and what was done about it.
  The analogue camera (`camera.cpp`) times itself with the wall clock, which varies under fast-forward, and turns the left stick: off in
  parity runs (`PSPRECOMP_CAM_FREE=0`; the game's own camera, on game time, stays). Trial state carried over (bravery, break, HP damage):
  `home` puts both fighters' status blocks (actor+0x52C, 0x80 bytes) back as they were at the first `home`. Right after the `home`
  teleport a jump was sometimes not taken and the dummy sometimes not hittable: trials start 0.6 s after it. Left (Squall, 80 trials):
  7 trials whose dummy reactions or one air jump differ, and the HP damage of an HP attack (the attacker's bravery) differing by a steady
  ~190 between runs in 11 trials; where that comes from was not found. `--repeat-base` reports such trials as NONDETERMINISTIC.
- **The dummy's brain is stopped (`PSPRECOMP_TEST_NO_AI`) and its virtual pad cleared every update** (brain `actor+0x5C4`, pad brain+0x53C:
  +4 state, +8 pending, +12 previous). A CPU caught mid-dash when the clock started kept its dash buttons held and dashed through a whole
  run (Gabranth's second 30 fps run: 71 idle waits timed out). A brain left running with only its presses blocked still starts moves.
  A run where over a quarter of the idle waits time out is retried; one where the character under test is not in the fight fails at once.
- **Character swap and unusual model entries**: the player model entry is found by name (`P_<code>_1P`, costume 1, not an assist / manikin
  type); Prishe's is type 16, not 0, and with the old type-0 test she was never swapped in (Squall's model loaded).
- **The first seconds after the intro are not repeatable**: a first trial right after the fight starts gave 0 hits in one 30 fps run and
  19 in the next. Every run now starts with a 3 s settle (`mark SETTLE`); with it two 30 fps runs agree.
- **Camera**: after `home` the 120 fps camera ends up on the other side (running forward goes +z instead of -z).
- **Whole roster, all eight rates (full4, 15-16 Nov, `~/dissidia/fpsparity/full4` on the test host, ~11 h with 6 games at once):** every
  character fails at every rate above 30: 75 % of the trials at 60 fps, 80-81 % at 90-240 (1665 of 2054 at 120). At 120 fps the failing
  trials show: player path off 1232, dummy path off 1072, player peak height 638, end of the move 636, dummy reaction order 612, dummy
  peak height 570, hit count / timing ~600. All 31 characters fail jump, double jump and dodge, 30 air dodge; where the jump height
  differs it is LOWER at 120 fps for every character (30 of 30, e.g. Warrior of Light 3.55 vs 3.77 m). Two 30 fps runs differ on 1-15 %
  of a character's trials (Kefka 27 of 67, Squall 18 of 80, Onion Knight 15 of 48 are the noisiest; Prishe 1 of 136, Kain 1 of 52).

### 30 Hz logic (default since 16 Nov; `PSPRECOMP_LOGIC30=0` for the native behaviour)

The native findings above come from one cause: at 30 fps a keyed event (a hit frame, a jump impulse, a pad edge) acts on the game for a
whole 33 ms frame, and smaller steps cannot reproduce that exactly. With 30 Hz logic the fight itself runs at the PSP's rate whatever the
frame rate, and the frames between are only drawn (docs/frame-rate.md "30 Hz logic"). The parity tests run it with `PSPRECOMP_LOGIC30=1`
in the environment (the tool passes the environment on).

- Squall and Exdeath at 30 / 60 / 120 / 240 (v30): 0-3 failing trials of 80-90 per rate, against 75-81 % natively. What was left:
  Squall's air moves 2247 / 3026 (mash) took extra hits from a lingering hitbox at 60 and 120 fps: the FX60 effect-component
  compensation still ran (it steps the components one update in rate / 30, with no regard for which frames are gameplay frames). It is
  off under 30 Hz logic now. After that those trials differ between two 30 fps runs as well (juggles: chaotic, reported NONDETERMINISTIC).
- **Comparator fix**: the action start is logged in whole ms (`gt=410867` for 410866.67), and samples were taken from `>= start`, so a start
  that rounded up lost its first sample. That showed as a one-frame lead ("the player ran ahead") and, for air actions, a lower peak
  (Exdeath 1685 / 1687: 3.38 vs 3.88 m, with logs identical to the digit). Samples and hits within 1 ms of the start now count; the
  "ran ahead" counts went to 0 at every rate under 30 Hz logic. Natively judged runs are affected the same way (part of the phase lead
  reported there is this).
- `waitidle` timeouts on long stances (Squall 1259, script 8000) happen at 30 fps too; they are not a rate problem.
- **Whole roster, all eight rates (l30full, 16 Nov, ~8 h with 5 games at once):** 3.1-4.1 % of trials fail per rate (84 of 2054 at
  60 fps, 75 of 1976 at 120), against 75-81 % natively; two 30 fps runs differ on 15 % (318 of 2054, reported apart). Jecht's combo
  test with 30 Hz logic passes at every rate (natively Rush > Neutral 2 / Up 2 failed at 90 / 150). Of the 503 failures left:
  - 221 were HP damage only (the hits right, the damage not): **harness bug**, fixed. `home` restores the status blocks from a snapshot
    taken at the first `home`, and status `+0x14` is `<initial bravery u16 hi><current u16 lo>`: one run's snapshot caught the current
    bravery at 0 (Sephiroth 60 fps: `0x005F0000`, the others `0x005F005F`), so every trial of that run hit for ~82 less. `home` now sets
    the current bravery to the initial one. Sephiroth (91 of them) logged identical damage at 30 / 30b / 60 / 120 after the fix.
  - 94 were `run` / `run_jump`: the player ran the opposite way (+z at 30 fps, -z at 60-240, the same numbers at every rate; running is
    camera-relative). NOT the camera running on drawn-only frames: the camera manager update (FUN_08B3CA24) only runs on gameplay
    frames under 30 Hz logic (counted: 2400 vs 0). A Kefka run with the bravery fix passed them (90 fps: 7 -> 3 failures), so the
    trial before probably left the fighters / camera differently through the bravery state; the l30full2 rerun confirms or not.
    Only shows after the full action list: `--moves-only` passes either way.
  - The rest (path, peak, hit count) is spread thinly, 0-8 per character and rate; many are juggles that also differ between two 30 fps
    runs. A character whose failures are the same at every rate (Sephiroth's air dash 1.03 m) points at an odd 30 fps reference run.
- **Things ruled out**: the game's random sequences (rand() LCG word 0x09AF84D0, effect LCG 0x09AFB89C) are never drawn from on
  drawn-only frames (0 of 3600); framerate.cpp puts them back after each drawn-only frame anyway (`PSPRECOMP_L30_RNG=0` turns that off).
- **Harness tips**: `[fps_parity] ... FAILED: the game exited` with a log that just stops is a crash: `journalctl -k | grep segfault`
  (a fault address like `9dd4c0` = an emulated address read through a null base, e.g. a module's own `g_ram` never set). Other sessions
  run games on the same host, so match the time. A character's games that "never started (direct)" (Vaan 90/120/180/210 once) passed on a
  rerun. Categorise a report by failure kind before reading it trial by trial (a few lines of Python over `*/report.txt`).

Test copies started by `mp_test.py` run with `PSPRECOMP_AUTO_DESYNC=0`: their desync logs are not sent to the report service. `mp_menus.py --kill C:<regex>` kills copy C once copy A's log matches the regex (a member dropping out).

## The full run

`tagteam_test.py --all --work W --out OUT --jobs 2 --remote HOST --remote-jobs 3` runs every check in one pool: the longest first (`tools/check_times.json`), each to the first free place on
this host or the remote, `sp_boot_menu` once at the start. A stopped run goes on with the same command and `--resume` (same build and `--env` only). A finished run writes `OUT/check_times.json`:
copy it over the one in `tools/` now and then. Do not build on a machine while it runs checks. New checks need no list: `--all` takes everything in `CHECKS`; `PARKED` names the checks of hidden features.
Checks that need ray queries (`RAY_QUERY`) go to the remote. A check that sets `PSPRECOMP_RENDERER=vulkan` fails when the game fell back to OpenGL.

How it saves time, and what a new check has to know:
- Online fights run at up to 10x (`MP_BATTLE_FF`); at 1x with simulated lag and in checks that press buttons themselves. A check that needs real seconds (a `[PERF]` line comes every 5 s) sets `MP_BATTLE_FF=1`.
- Online copies draw nothing (`PSPRECOMP_NO_RASTER=2`). A check that looks at pictures, at what drawing costs, or at frame replay (off without drawing) belongs in `PICTURES`.
- `LOCAL_ONLY`: checks that need something only this computer has (compiler, whole build folder, unit test sources, Xvfb, DLC files, newest Emendatus patch, the devices' saves): never sent to the remote. A new check with such a need goes there. A check that says SKIPPED on the remote runs here. `RAY_QUERY` is the other way round: ray queries, or memory for ten copies. `TWO_HOSTS` (`mp_room_12`, `mp_room_16`) put copies on both computers: they run first, one at a time.
- A check that ends on the remote without a verdict runs again here; the remote stays in use while it answers, up to five times. On an AMD card a check waits while the card is over 85 % busy.
- A pass on the rerun after a failure on the remote is still listed as failed there: find out why.
- Tools: `mp_diverge.py --hands-off SECS` (nobody presses anything before that battle second), `sps_menus.py --tag-after REGEX`, `PSPRECOMP_ROLLBACK_TEST_CAMPATCH=1` (a resync that changes the camera byte),
  `PSPRECOMP_TEST_STALL=<at>:<length>` (a cut-in), `mp_fast.partysel_ready` (Party Select shows before it takes the pad: wait for it before Right).

Removed 28 Dec, each covered by another check: `mp_cpu_jobs_mixed` (builds that old have another netcode version and are refused), `mp_own_start` and `mp_own_records` (trials of what is now the
default: `mp_ffa_own_session`), `mp_ffa_pick_race` (a rule the Free-for-all no longer has; team mates: `mp_xpick_race`), `mp_same_lan` (`mp_tag_forfeit_host` is the same fight and a forfeit),
`mp_div_team2_lag` (`mp_div_team2_mute` is the same and a late member), `mp_div_team3_lan` (`mp_div_team3_internet`, `mp_team_preset`), `mp_team1v1_xrec_rp6` (`mp_team1v1_xrec_saves`, `_tagmenu`), `mp_ffa_stage_row` (it failed since 24 Dec: no player can get
that layout any more).

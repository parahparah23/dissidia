# Watch mode: matches from the spectator site, shown by the game

Communications > **Watch** lists the live and stored matches of the spectator server and plays one with the game's own stage, fighters, effects, HUD, camera and
sounds: 1 vs 1, 2 vs 2, 3 vs 3 and Free-for-all. Code: `runtime/watch.cpp`, `runtime/watch_stream.h` (the stream decoder), `runtime/watch_json.h`; `runtime/watch_tag.h` (what
it asks of `tagteam.cpp` when there are more than two fighters); the menu row is in `menu_settings.cpp`.
Related: [battle-replay.md](battle-replay.md) (the replay battle it runs on), [spectator.md](spectator.md) (where the stream comes from).

## For the viewer

| Button | |
|---|---|
| Cross | pause / go on |
| Left / Right | 5 s back / forward |
| Up / Down | speed: 0.25x, 0.5x, 1x, 2x, 4x |
| Triangle | the camera and the big HUD panel go to the next fighter on the stage |
| Circle or Start | leave, back to the Watch list with the same match under the cursor |

A live match starts about a second behind the newest tick, follows the stream, and can be rewound; it stays on its last picture when the match is over. A match that
ends in a KO shows the game's VICTORY, then returns to the menu by itself. With more than two fighters the last picture stays for 6 s with the winner's name instead, for a live match too. The list needs a spectator server (Settings > Network); it uses the same address as sharing.

The match list follows the menu conventions in [tag-team.md](tag-team.md) (button glyphs in the footer, an arrow at the end of the list that has more matches).

**Limits.** Party matches and matches with more than 12 fighters are listed but refused with a note that points to the website. So is a match with a fighter from a character mod the
viewer does not have. A 1 vs 1 match with characters waiting on the bench shows only the last character of each side. The stream names one assist per fighter: a character that comes in by a tag-in brings the assist of the one
it replaces. EX Cores, magic and other objects are the viewer's own game's: they appear where the moves make them, not where the stream says, so
an "EX Core in play" message or a projectile's exact path can differ. At other speeds than 1x the effects keep their own speed.
Breakable stage parts are also the viewer's own game's: Watch skips the stream's STAGE_STATE events, so after a seek or a late join a part can stand that was already broken in the match.

## How it works

The battle is a real one in the game's replay mode (mode 9, [battle-replay.md](battle-replay.md)) with an empty pad recording, so no pad, CPU or network drives it. It never touches
lock-step or rollback, is not published (`dissidia_watch_active()` in `spectate.cpp`), and every hook is replaced by what was registered before it when the match is left.

1. **Download.** `GET /api/live` and `/api/matches`; then `replay.bin` of the match. A live match is asked for new records every 500 ms
   (`GET /api/live/KEY/replay.bin?from=N`, header `X-Next`). HTTP runs on its own thread.
2. **Battle record.** `make_record` builds the 48568-byte record of a replay save from the match's INFO: both sides with `FUN_088FA2AC` (the game's own maker of a CPU
   fighter's setup), character, costume, assist, level, and the stage as the menu's map number.
   The stream has the loaded stage id; `battle_stage()` (`watch.cpp`) turns it into the map number with a table of all 20 stages. The numbers are not in stage order and
   Edge of Madness has a row of its own, so a list that leaves it out loads the wrong stage for ids 15-21: the fighters then stand outside the map. A stage the player has not
   unlocked loads like any other. The log says `[WATCH] FAILED: the match was fought on stage A, stage B is loaded` if they ever differ.
3. **Puppets.** The two fighters and their assists get their state from the stream on every frame:
   - *Scripts.* Every script start goes through **`FUN_0882F0D4`** (`FUN_0882FA10`, the state logic and follow-up moves all end there). The hook lets only the stream's script
     start, so the move runs its own events: effects, weapon trails, sounds, camera. Hooking `FUN_0882FA10` alone is not enough: the state logic restarts scripts such as the fall (101).
   - *Pose.* The base update `0x0883C2E8` poses the model at the motion time it finds, and the time moves on outside it. So the time is written right before that update.
     Position and yaw are written there too, interpolated between two ticks. Every other facing (`FUN_08835C54`) is refused: a homing move turns its fighter once more after the update.
   - *Numbers.* HP, Bravery, EX and assist gauges are written to the status block, the stage Bravery to its own object; the retail HUD shows them.
   - *EX Mode* is entered and left with the game's own functions (`0x08ACAFAC` / `0x08ACA77C` on the fighter's EX controller, actor + 0x784).
4. **Events.** The match's sound events are compared with the sounds the puppets' scripts asked for; what is still missing after 3 ticks is played from the stream. Music
   follows the stream's track, from the first note: while the battle loads, the stage's own track is replaced by the match's (`dissidia_watch_note_bgm`). Names of HP attacks are shown at the side of the fighter that uses them.
5. **More than two fighters.** `make_record` takes two fighters of different teams who stand on the stage at the first tick; `Match::slot` says which. The rest are extras of the tag code
   (`dissidia_tagteam_watch_*`, `watch_tag.h`), made the way a call-in is:
   - *Who.* A fighter is added 5 s before the stream first shows it (the first ones while the two stand and wait) and is a puppet from then on. Its costume is the INFO's
     (`used`, matched with byte +7 of the model table). While the stream says it is out, it stands where the tag code parks fighters.
   - *Tag-ins.* INFO names the last character a fighter was; `Stream::bodies()` gets the earlier ones and their ticks from the TAG_IN events. When the character at the shown tick is another
     one, also after a jump back, the body is rebuilt in place (`rebuild_begin`), and is not posed until it stands.
   - *Rules.* `g_watch.on` keeps the tag code's own play out: no partners, CPU brains, KO flow or call-ins. The game's finish is never started (`ffa_held_ko_only()`): whoever falls, the match goes on until the stream ends.
   - *HUD and camera.* The watched fighter is `g_spec_view`, as for a knocked-out player who spectates: big panel left, whom it is locked on right (the stream's `target`), the others on the small panels.
   The player's own tag settings are put back when the battle is left (`dissidia_tagteam_watch_end`).
6. **Leaving.** `FUN_0888A8EC` (the replay editor's "Return to Creation") ends the battle; its callback `FUN_0888A8C8` would open the replay editor, so a hook opens the start
   menu there instead, with the Communications list open (`0x09B6D830` = 2, `0x09B6D83C` = 1). The Watch list then opens again by itself (`dissidia_watch_reopen`).
7. **The save is not touched.** A replay battle with a KO pays out AP, gil and PP like a normal one. The match is left before the reward pages, and the save image in memory
   (`0x08BAED38 + 0xF08`, `0x3ECC8` bytes) is copied at the start and put back before the menu and its autosave come up.

The replay editor's own pause menu (camera data, "Save data") is not reachable: Watch takes the whole pad.

## Accuracy

Measured with a watched match recorded again (`PSPRECOMP_SPECTATE_RECORD`) and compared with its source over 5530 ticks: position within 0.25 unit, yaw, script, motion, HP and
Bravery equal on every tick, motion time equal. At 60 and 120 fps the frames between two ticks show positions between them; in the first 616 ticks of a match every sample after the first tick lies between two neighbouring source ticks. `PSPRECOMP_WATCH_LOG=1` prints how far the game's own movement was off before each correction (0.000-0.018 m).

With more than two fighters (`watch_test.py --compare`; recordings of CPU fights with forced KOs): a 2 vs 2 (1777 ticks, a slot fighter replaced by a tag-in), a 3 vs 3 (1896 ticks, three
copies of one character a side) and two Free-for-alls of four (2722 and 2711 ticks, three tag-ins each): position within 0.25 unit, yaw, script, motion time, HP and Bravery equal for every
fighter on the stage, except up to 2 ticks at a tag-in, while the new body stands up. An extra's assist gauge is off until its assist is loaded (1 to 7 s).

The stream's motion time is cut down to quarters, so the game's own value is kept only from there up to 0.25 above it. The tag code's break rules (a broken fighter's Bravery loss is given back)
do not run in a watched match: they took the stream's Bravery for a hit.

## Testing

    tools/watch_test.py --work W RECORDING.dspcrec        # local server, menu row, match, leaving, a normal fight after it; no menu walk, ~40 s
    tools/watch_test.py --work W RECORDING.dspcrec --compare    # watched to its end, recorded again and compared with its source, tick by tick
    tools/watch_test.py --work W RECORDING.dspcrec --compare --no-draw    # the same without drawing or pictures: does not wait for a busy graphics card
    tools/watch_test.py --work W RECORDING.dspcrec --live --seconds 45    # published to the local server while it is watched
    tools/test_watch_stages.py --work W replay.bin         # the match moved to each of the 20 stages, all of them locked: the right stage loads, with the match's track; ~1 min
    tests/run_watch_stream_test.sh [replay.bin]           # the decoders, with sanitizers and damaged data
    psprecomp/tools/test_spectate.py TResume.test_live_replay_bin

The test's game opens no controller (`PSPRECOMP_NO_PADS=1`, as `replay_convert.py`'s): Watch obeys any pad, so a press on one that is plugged in would pause or leave the match.

A recording with more than two fighters: `fast_start.py 2v2|3v3|ffa4 ... --env PSPRECOMP_SPECTATE_RECORD=<file>` (`PSPRECOMP_TAGTEAM_KOLIST` brings KOs and tag-ins). The test gives it the
replay mark the server asks for, and an end if the game was stopped before the fight was over. With more than two fighters it also takes a window picture (`V`) of each one's view. Run at
most two at a time: the hidden game draws in software.

| Variable | |
|---|---|
| `PSPRECOMP_WATCH_FILE=<replay.bin>` | with `PSPRECOMP_TEST_FAST_BOOT=1`: straight into this match, no server |
| `PSPRECOMP_WATCH_FROM=<tick>` | a stored match starts there |
| `PSPRECOMP_TEST_FAST_WATCH=<live \| stored \| id \| fight>[,...]` | with the fast boot: the start menu opens on its Communications list, Watch opens and picks a match by itself; after leaving, the next one. `fight` = a normal Quick Battle fight |
| `PSPRECOMP_WATCH_LOG=1` | accuracy, sounds made from the stream |
| `PSPRECOMP_WATCH_OFF=1` | no Watch row |
| `PSPRECOMP_WATCH_FREECAM=1` | the free camera (Square, F5, Select + R3). Without it Watch turns that camera off at once: it does not work in a watched match yet (#265) |
| `PSPRECOMP_WATCH_OLD=1` | the stage list, first track and way out as before 27 Dec 2026: `watch_test.py` and `test_watch_stages.py` must fail |
| `PSPRECOMP_TEST_WATCH_LOCKED=1` | tests: the match starts with every stage locked in the profile (in memory only) |

The debug socket's `S` picture has no menu layer: use `V` (the window) for the Watch list. The server hides fights against CPUs; a test server needs
`store_cpu_matches` for them. Automated runs stay off the live site: set `PSPRECOMP_SPECTATE_HTTP` to a local server.

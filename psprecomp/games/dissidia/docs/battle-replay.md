# Battle Replay saves

The game's own replays (`<disc ID>Replay00` save folders): what is in them, how the runtime plays one without menus, and how one gets onto the spectator site.
Code: `runtime/replay_play.cpp`, `tools/replay_convert.py`.

## Putting a replay on the spectator site

Players use **My matches > Upload a replay** on the site: the server converts the save (`tools/spectate_server/README.md`, "Uploaded replays"). By hand, with the same converter:

    tools/replay_convert.py --work W SAVE_FOLDER... --out OUT                             # -> OUT/<folder>-<id>.dspcrec
    tools/replay_convert.py --work W SAVE_FOLDER... --out OUT --upload https://SITE/watch --key W/spectate.key

It runs the game hidden, muted, at low priority and as fast as it goes (a 3-minute fight takes about 35-40 s), records what the spectator publisher would have sent, and quits.
`--ff N` limits the speed to N times real time, `--jobs N` runs several at once. The save is only read.

- A replay holds pad presses, not positions, so it is right only if the game plays it exactly as it was recorded. If the fight ends before the recorded pads are used up, or
  goes on after them, the tool warns and does **not** upload it. A replay recorded on a PSP plays exactly.
- The lock-on buttons (L2 / R2, nearest, core; [tag-team.md](tag-team.md)) are not in the game's 16 recorded pad bits. A fight in which they moved the lock plays back differently from there on.
- A replay saved before its fight was over is refused as well: the game plays on without pads until the CPU or the clock ends the fight, so the converter stops 3 s past the last recorded frame.
- `--sandbox` shuts the game in (Linux, bwrap). The site always does.
- A replay recorded by this build plays exactly when its `WALK.BIN` (the angles the fighters walked at, [replay-fidelity.md](replay-fidelity.md)) is in the folder: pass the
  whole save folder. Without it a fight walked with the analogue stick drifts, which the check above does not always notice. Tag battles cannot be converted.
- Mods are off during the run, since a replay is of the retail game.
- The save's player names are not sent: the fighters are "Player 1" and "Player 2".
- The site marks the match as a saved replay with its recording date, keeps one match per replay (a second upload answers with the first), and never rates it.
- Server: `POST /api/replays` (`psprecomp/tools/spectate_server/README.md`), details entry type 3 (`PROTOCOL_V2.md`).

## REPLAY.BIN

Encrypted with the savedata cipher and a key of its own at `0x089CB708` (save descriptor + 11156, `FUN_088B0AF8`), not GameData's. PSP saves have PARAM.SFO params flag 0x41
(mode 5), PPSSPP's and ours 0x21 (mode 3). The file is 48816 or 48800 bytes (both exist). The payload is 48800 bytes: a 232-byte header and the 48568-byte record.

| Record offset | |
|---|---|
| +0 | u32 `0x20081106` |
| +4 | setup block, 8928 bytes (below) |
| +8936 | pads of side 0, then side 1: 16200 bytes each, runs of `{u16 buttons, u8 frames}` |
| +41336 | run counts (at most 5400 per side; the recorder stops there) |
| +0xA180 | the camera editor's entries, 200 x 36 bytes |
| +48548 | camera entries in use |
| +48556 | length in 30 Hz frames |

In a running replay the record sits at the start of the stage object `*(bs + 1992)` (`bs = *0x089D6A10`), followed by the player's state: +48568 state, +48596 frames left of the
current run, +48604 next run, +48612 position.

Setup block: two side records of 0x1060 bytes (+0 the 0x778-byte character record, +0x778 friend card, +0xF34 controller type, +0xF36 level key, +0xF38 strength, +0xF3A fighter model
id, +0xF3E assist model id, +0x1058 character, costume, assist character, assist costume), then at +8384 a tail with the random seed, the stage value, the rule header, the 21
rule scalers (tail + 46) and the team lists (tail + 399).

The stage value is the menu's map number, not the loaded stage id: the s16 table `0x08AB23A0` indexed by the round dialog's row.
Stage ids 0-12 are maps 21 22 23 24 26 27 28 29 30 31 32 36 37, ids 15-21 are maps 33 34 35 137 138 139 140 (13 and 14 have none; checked by loading all 20, `tools/test_watch_stages.py`).

`FUN_088FA2AC(side, character, tier, level, type, base level, assist, assist costume, [sp] items, [sp+4] costume)` builds one side's complete record for a CPU fighter; Watch mode
makes its records with it.

## Playing one without menus

`PSPRECOMP_REPLAY_PLAY=<save folder>` with `PSPRECOMP_TEST_FAST_BOOT=1`: where the title would open the start menu, `dissidia_replay_launch` decrypts the save
(`psp_savedata_read_secure`) and does what the replay menu does (`FUN_08A40C98`): a buffer from `FUN_0885C6CC`, `FUN_0888964C(bs, 9, 0, 0, 0)`,
`FUN_08889BAC(bs, record, 0)`, free, `FUN_08889808(bs)`. `PSPRECOMP_REPLAY_QUIT=1` ends the process when the fight is over, `PSPRECOMP_REPLAY_FF=<N>` runs N times real time (0: no limit).

- At the end the game shows the replay menu (Play from beginning, Save data, Return to Creation) in fight phase 4 and its clock stops. "Return to Creation" is `FUN_0888A8EC`.
- The battle age restarts in long cut-ins. The recorder counts the replay's own frames instead.

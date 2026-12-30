# Split screen (2 to 4 players on one PC)

**Not offered to players at the moment** (27 Dec 2026): the lobby hides its LOCAL PLAYERS row until the feature is polished ([#264](https://github.com/schindlershadow/dissidia/issues/264)). `PSPRECOMP_SPLIT_LOBBY=1` shows it
for development; `PSPRECOMP_TAGTEAM_SPLIT` works as before.

One game, one battle, one window cut into views: two side by side (or one above the other: SPLIT VIEW in the Battle Lobby), three or four in a
2 x 2 grid. A view fills its part of the window, without black bars (up to twice as wide or 3.5 times as tall as the PSP's picture). Every view has that player's camera,
HUD, lock-on ring and messages. PC only (Windows and Linux); phones and online battles have no split screen.

## Playing

1. Start a single-player tag battle. The Battle Lobby's first row is **LOCAL PLAYERS**: Cross (or Right) on it opens the join screen.
2. Everybody presses Cross on their own controller, or on the keyboard, to join. The first one in is player 1, and each card shows the part of
   the window that player gets. A card lights up when its controller is used.
3. In a team mode Left / Right on the own controller changes the team. Player 1's team is always team A; the others go anywhere, all four on
   one side in 3 vs 3 excepted (as many players fit on a side as fighters start there). A Free-for-all has no teams.
4. START when everybody is in. Circle leaves again; Circle with nobody in goes back to one player.

| Mode | Local players |
|---|---|
| Team 1 vs 1 | 2 |
| Team 2 vs 2, Team 3 vs 3 | 2 to 4, any teams that fit |
| Free-for-all | 2 to 4, no more than there are fighters |

The lobby then shows who plays with whom (`P1 + P3 vs P2 + P4`), and the lobby's card, the players screen and the VS page name the players. In the fight each
player's fighter carries that player's number, on the badges and the mini map; the CPU fighters' numbers follow. Nobody has to join for a
battle against CPUs alone: with one player the lobby works as before.

**Fighter and equipment.** On the players screen everybody chooses on their own row with their own controller, at the same time: Left / Right the fighter,
Up / Down MAIN / TAG-IN, Triangle / Square the job. Player 1 also has the CPU rows and Done. Cross opens the game's own Player Select, driven by the player who pressed it: fighter, set (Select) and, with
Triangle, Customization (equipment, abilities, accessories, assist). The fighter then fights with that set of the save, not with a CPU's automatic equipment. The save
has one set of sets per character, so two players with the same character share it.

**TAG-IN** in the lobby: *On a KO* (a second fighter comes in when one falls) or *Off* (one fighter each; the same as FIGHTERS 1). With two or more local players
there is no tag-in by choice (SELECT). **ASSIST** in the lobby: *Off* = nobody can call an assist, players and CPUs alike (every offline battle, not only split screen).

Custom has no LOCAL PLAYERS row.

The players stay in from battle to battle, for this run of the program only: the next start is one player again.

- A place that no local player takes is a CPU, on both sides. L on the setup screen makes such a row on player 1's side a member of the
  player's own party again.
- A fighter whose player has no controller when it comes in is played by the AI.
- The intro, an EX Burst, the finish and the results are one picture in the whole window, for everybody. So is the pause menu.
- Everybody can open and close the pause menu with START and use it with their own controller.
- In an EX Burst the commands and the guard meter are bright for the players who attack and guard, and only their own controllers count.
- **A lost controller** is said where it matters: a red card on the join screen, `!` on the lobby's LOCAL PLAYERS row, and in the fight
  `PLAYER 3: NO CONTROLLER` in that player's part of the window. The same controller, connected again, goes on at once. When it can't be told
  apart (two alike dropped out), or another controller is to take over, the message asks for a button press; the lowest player number goes first.
- Button names on the screen are those of player 1's controller.
- A player whose fighters have all fallen watches the others: their own side in a team battle, anybody in a Free-for-all. Lock On (L) goes
  on to the next fighter. Only that player's part of the window changes.

## How it works

The simulation runs once, at the PSP's 30 steps a second, whatever the number of views.

**Seats** (`tagteam.cpp`, "Split screen"). The game has two *slot* fighters, the ones its own HUD, camera and knockout flow know, and our
tag team adds *extras*. Seat 0 is the human slot fighter, `split_slot1_player()` the other slot fighter, the rest are extras of their side in
order. When a slot fighter falls, a team mate is put into the slot (the game needs a living fighter there). If that mate belongs to another
person, the two people trade seats (`split_takeover`): each keeps their own fighter, and the fallen player's next member comes in as the extra.

**Controllers.** `psp_input_set_local_players(n)` gives each further player a controller of their own (`psp_event_loop.cpp`,
`pad_player`). `tagteam_net.cpp` feeds the pad slot of the second slot fighter and the private pad slots of the extras. A vJoy device
(a virtual joystick, 1234:BEAD) always reports as connected, so it gets no place until a button of it is pressed.

Which controller has which place is decided in `psp_local_seats.h` (unit test `local_seats_tests`). The join screen (`join_screen`, `tagteam_menu.cpp`) reads every
device by itself (`psp_input_join_poll`) and hands over its list (`psp_input_local_assign`); the keyboard may be anybody's. Without a list (`PSPRECOMP_TAGTEAM_SPLIT`) the first controller is player 1's, or,
with one controller fewer than players, the keyboard is. Outside a split battle every device works the menus, as always. While the pause menu is open, player 1's
pad slot carries everybody's buttons, before that only everybody's START (`pad_update_hook`). The game looks for START every second controller
update: a press between two looks is kept for the next one, and after the menu START counts again once everybody has let go (`startchk_hook`).

**EX Bursts.** The game draws the commands bright for its one local player (bit 4 of actor `+0x5B0`) and very faint for the other one. While
the burst's own code runs, every fighter of the burst with a player here carries the mark besides player 1's (`dissidia_split_burst_code`).
Two of its functions need another answer: the scene set-up `FUN_08A3F448` gives the marked fighter's lock-on block to the main camera (player
1's only, or the bursts after an extra's have the wrong camera), and the guard meter `FUN_08A3DFD0` is faint when the *attacker* is local.

**Cameras.** Each view shows the camera slot of its own fighter, an extra's too. The walk is turned by that camera and the player's lock-on
and camera buttons move it. The battle start (`FUN_08B0E200`) sets only the two slot fighters' cameras going; `split_extra_cameras` does the same for the
extras with a player: manual input on (`+0x126`), the player's own controller (`+0x120`), and a place behind the fighter. Right after a fighter has come in, until that slot's camera is behind them, the view has a chase camera.
`camera.cpp` keeps the eye of every view on this side of the stage's walls (the game does that only for the one camera it shows itself).

**Shape of the views.** The displayed buffers get the shape of one view while views are up (`g_split_part`, `part_size`, `psp_ge_draw.cpp`): taller than 480 x 272 for
halves side by side, wider for halves one above the other, by the ways wide windows and tall phones already have. Pictures for the whole window (intro, EX Burst, finish,
pause) have the window's shape again.

**Equipment.** `split_owner` says whose fighter a record is for (from the plan's places, `dissidia_split_owner_set`), `split_gear` copies the character's save record over
the made one and keeps the rest of it (the AI's parameters, for when the player's controller is gone).

**HUD.** What the game makes once per hit or per side is made per view: damage numbers and hit words keep their place in the world and are
projected with each view's camera, a number is red on the view's own fighter, and messages and "HIT!" amounts appear only in the view they
belong to. The tag HUD layer is painted for each view at that view's size in the window, at least 2x.

**Targets.** Each view has its own ring, lines and crystal:
- The ring (`lock_ring.cpp`) is told a place per view: point 15 of the body of whoever that view's fighter has locked (`dissidia_split_ring_place`). The game
  works out player 1's only.
- The target lines and the mini map keep their values per view (`tagteam_hud.cpp`).
- The crystal beside a fighter (the game's Target Indicator, handle at actor `+0x760`) exists for the local fighter only. Every player's fighter gets one, and
  each view shows only its own (`split_tind_view`). The pieces of an effect are queued once per gameplay frame, hidden effects left out (`FUN_08951330`,
  `FUN_089517DC`): the crystals of players 2 to 4 are queued as visible (`fx_queue_hook`) and the flag decides when each view is drawn.
- Effects outside player 1's camera are kept, another view may see them (`netplay.cpp`, `fxcull`).

**Pictures.** With the frame rate set above 30, a gameplay frame is followed by one drawn-only pass per further view. Every view is recorded
once with its camera of the frame before and of this one, and the graphics card draws all views, blended for the same moment, for every
picture on the screen ([frame-rate.md](frame-rate.md) "Frame replay"). The window is cleared, each view goes into its cell, and the window is
shown once per picture. The HUD layer of a view is kept with the game frame it belongs to. With frame replay off (`PSPRECOMP_REPLAY=0`), or at
30 fps, the views take turns: the game draws 30 x n frames a second, one view each, and the others keep their last picture.
A view above 30 fps is one game frame older than in that mode, because it is blended between the last two.

Some things of the game change while they are drawn, once per picture on the PSP. The further views of a gameplay frame must not change
them again: the zoom blur of a hard hit, the screen grid and one strip effect draw one of two mesh copies in turn, and only the coming one
is updated (`framerate.cpp`, `fx_pair_hook`); a screen fader steps after its draw, so views 2 to 4 use the colour view 1 drew
(`tagteam.cpp`, `split_fader_draw`). The blur's centre is the one of player 1's camera in every view.

The camera that follows the right stick or the mouse at the display's rate is for one picture in the window: views of a split screen turn
at the display's rate too, but blended, not ahead.

## Switches

| Variable | Effect |
|---|---|
| `PSPRECOMP_SPLIT_LOBBY=1` | the lobby shows LOCAL PLAYERS (the join screen) |
| `PSPRECOMP_TAGTEAM_SPLIT=<2..4>` | so many local players in every offline tag battle, without the lobby |
| `PSPRECOMP_TAGTEAM_SPLIT_TEAMS=<letters>` | one letter per player, `A` = player 1's side (default `ABAB`; `AABB` = 1 + 2 against 3 + 4; `AA` = two players against CPUs) |
| `PSPRECOMP_SPLIT_FILL_OLD=1` | 480 x 272 views with black around them |
| `PSPRECOMP_SPLIT_GEAR_OLD=1` | players 2 to 4 fight with a CPU's automatic equipment |
| `PSPRECOMP_SPLIT_OWNPICK_OLD=1` | every controller moves the one cursor of the players screen |
| `PSPRECOMP_SPLIT_VJOY=1` | a vJoy device counts like any controller |
| `PSPRECOMP_SPLIT_CHASECAM=1` | always the chase camera for players 2 to 4 |
| `PSPRECOMP_SPLIT_NOWALL=1` | the eye may go through walls |
| `PSPRECOMP_SPLIT_POPUPS_OLD=1` | damage numbers, hit words and messages placed for player 1's camera only |
| `PSPRECOMP_SPLIT_RING_OLD=1`, `PSPRECOMP_SPLIT_LINES_OLD=1`, `PSPRECOMP_SPLIT_TIND_OLD=1` | the lock-on ring, the target lines, the crystal of player 1 in every view |
| `PSPRECOMP_SPLIT_XCAM_OLD=1` | players 3 and 4: camera beside the fighter, not turned by their controller |
| `PSPRECOMP_SPLIT_FXCULL_OLD=1` | effects outside player 1's camera are missing in the other views |
| `PSPRECOMP_SPLIT_PARTNERS_OLD=1` | free places on player 1's side stay in reserve instead of becoming CPU partners |
| `PSPRECOMP_SPLIT_PAUSE_OLD=1` | the pause menu in the last view's cell |
| `PSPRECOMP_SPLIT_BURST_OLD=1` | an EX Burst's commands bright for player 1 only |
| `PSPRECOMP_SPLIT_CATCHUP_OFF=1` | a late view is not caught up |
| `PSPRECOMP_SPLIT_SHARED_WORK=1` | one bloom / blur chain for all views (they smear into each other) |
| `PSPRECOMP_SPLIT_FADE_OLD=1`, `PSPRECOMP_FX_PAIR_OLD=1` | fades one step ahead in views 2 to 4; every second view draws the old copy of a blur mesh |
| `PSPRECOMP_SPLIT_CAMLOG=<n>`, `_EVLOG=<n>`, `_RINGLOG=1`, `_WALLLOG=1` | logs: cameras of the next n frames, order of the steps in a frame, lock-on ring, wall tests |

The log says what every view shows (`[SPLIT1] view 2: fighter ... camera slot 1`), who has no controller, who watches whom and when seats
are traded. `PSPRECOMP_REPLAY_LOG=1` adds pictures and game frames a second.

Testing without controllers: the debug socket's `P <player 2..4> <buttons hex> <x> <y> <ms>` holds a local player's buttons and left stick.
`PSPRECOMP_TEST_VPADS=<1..4>` connects that many virtual controllers, driven by `J <1..4> <buttons hex> <x> <y> <ms>`, so that the real
controller path is used too. `J <1..4> off` and `on` unplug and connect one. `K <down|up> <key>` is a key of the keyboard (SDL's key names).

## The split choosing screen

With two or more local players (offline only) the fighters are chosen in a split window: two halves (as SPLIT VIEW says) or four quarters. Every player has their own grid and cursor: Cross takes the fighter (MAIN, then TAG-IN), Triangle the next job, Square the game's own Player Select (set and equipment, one player at a time), Circle back.
A fighter another player has chosen is refused; a CPU, or a player who has not chosen yet, moves to a free one. When everybody is READY the players screen follows (CPU rows, Done), or the battle when no CPU has to be set. In the Free-for-all it opens when players join in the lobby.
`PSPRECOMP_SPLIT_PANES_OLD=1`: straight to the players screen. Code: `spl_*` in `tagteam_menu.cpp`; log tag `[SPLITPICK]`.

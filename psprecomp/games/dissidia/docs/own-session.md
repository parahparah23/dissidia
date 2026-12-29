# Online tag modes on our own session (issue #232): design and work log

Branch `rbqa-fixes-1211`, worktree `~/code/dissidia-rbmerge/psprecomp`. Live copy for comments (Claude Doc):
https://claude.ai/artifact/XvttYMB9SEK2VZmDy4pZwR. Read this file first when continuing; update the Work log after every step, commit and push.
Follows docs/ffa-roster-picks.md (#231, FFAROSTER picks).

## Goal (user, 15 Dec 2026)

- Online FFA and the team modes are not limited by retail's Group Battle: our own teams (host sets N teams of M; FFA = teams of 1) that never
  share a retail side or party.
- In battle every ally / enemy decision (lock-on, damage, assist, HUD marks, results) comes from our team table. Last team standing wins.
- 10+ players by rotation: the host sets the fighters on stage (cap 6 for now, memory; to be lifted later), the rest wait; a waiting fighter
  comes in on a KO or by tag-in; host switch "no tag-in without a KO"; tag-in balance rules: options below, the user picks.
- Room: retail's ad-hoc room only while it holds enough members (it holds 10); past that our own.
- Picks: retail's Player Select called properly (no spare rows, no muted senders).
- Plain retail 1v1 Group Battle stays compatible with unmodded PSP / PPSSPP.
- Order: this design, then FFA, then N-of-M teams, then rotation / 10+. Every step: an `_OLD` opt-out and a tagteam_test.py check that fails with it.

## Where retail limits us today

| Retail piece | Limit | Effect |
| --- | --- | --- |
| Matching room (`max=10` in every log) | 10 members | no 11th player |
| Party member lists `0x09B6E020 + 12*p` (5 s16 ids + count at +10) | 2 parties of 5 | FFA opponents of one seat parity share a party ("same team" bugs) |
| Join posts (`ps_screen_hook`, FUN_08A6FC24) | seat parity decides the party | gap2 |
| Row table `0x09B6E056 + 58*p + 6*row` | 5 rows a party, from row 0 | pick races, gaps refused, [FFAFLASH], F23 / F24 |
| Ready test FUN_08A7046C | both parties non-empty | forced dummy joins |
| Per-row table blocks at Enter Battle (FUN_08AB78E8 -> FUN_088F6D80 on the owner) | every fighter needs a human-owned row | `bp_inject_rows` |
| Player Select in the comms app (flag 0x200) | reserve / claim / row posts | FFAROSTER mutes and spare row 4 - k |
| Battle sides (2) | retail record / reserve / result tables | fed only; ally / enemy already from `TeamModel` |

Already ours: the lock-step (tagteam_net.cpp replaces the net dispatcher), `comms_battle()` (= our roster snapshot + ad-hoc session), the result
screen, the FFA team model (tagteam_teams.h; online always the default).

## Research findings (15 Dec, `~/dissidia/ghidra_out`, `ghidra_out_menu`)

**Player Select is a local widget.** It is a state of the Quick Battle app (ovl_menu, app `*0x08AA3F44`, P = app + 0x154); the online setup
screen is the same app with comms flags in `P + 0x81B4`. The picker is a 0x2C-byte panel: FUN_08A80D24 (construct), FUN_08A80D8C (init: heap,
layout block P + 0x930, initial char, look), FUN_08A80E34 (run, result 2 YES / 3 taken back / 4 unchanged / 5 Customization), FUN_08A81188 (char),
FUN_08A81204 (cursor state), FUN_08A810A4(panel, 1, char) (grey out), FUN_08A80D40 (close); built by FUN_08AA0D48, freed by FUN_08A9A4CC.
Network posts come only from the app flags: 0x20 (1-on-1 comms) and 0x200 (Group Battle) add FUN_08AB4A70 / 4B4C / 5170 / 51F4 / 5008 / 508C
(FUN_08A9E0E8, FUN_08AA06A4); 0x80 greys out GB_REGS. With no comms bit, YES only writes P + 0x804C. Offline FFA already uses this route.

**Battle start: a mode-5 start launched by us (corrected 15 Dec, decompiled).** The net dispatcher FUN_0890C5BC runs only in a Communications
battle: offline the session root `DAT_089D8364` (and the net manager `DAT_089D8360`) are 0, FUN_0890E794 never reaches FUN_08907F14. A Quick
Battle (bs+0x4C = 4) ignores the frame hold and drives slot 1 with the CPU brain (actor+0x5C4, FUN_08A64400). A Communications battle is
bs+0x4C == 5: FUN_0888C4C8 (08880000.c:7835) calls FUN_08907000(root, ...) -> FUN_0890C43C (+0x40 player / spectator, +0x44 local index,
+0x354 / +0x358 counts) -> FUN_0890C640 (+0x48 frame 0, flags 1 then 3, FUN_088720B4(1) / FUN_088720E4: both pad slots in lock-step mode,
slot +0x50 = 1); FUN_08889138 (08880000.c:5630) holds the frame on a dispatcher return of 1 (phase 0x10, bs+0x5C saved; 900 held frames ->
the UI object root+0x1660 vtbl+0x1C(5)); fighters 0 / 1 bound to pad objects 0 / 1 (FUN_088729A0); teardown FUN_08906F6C (PDP close) and
FUN_089072AC(root, 1) -> FUN_0890C7B0 (net off). Comms pause menu DAT_08B212E8 / FUN_08B20BC8 (QB: DAT_08B1FE60); comms result screens
(08b00000.c 3474, 3849 menu 0x13, 4417, 5098). Retail's start: the setup app's exit FUN_08A9D72C (P+0x8058 = Enter confirmed, P+0x81B4 bit 0 =
online) copies the app's setup into the table `DAT_089D8508` (FUN_0891B8C0, FUN_0891B96C) and calls FUN_08AB74FC(local index =
FUN_08AB47BC(app + 0x894)): FUN_088F6FB0, FUN_08889ED4(2, FUN_08AB74E0 -> FUN_08AB70BC comms post-battle, 1), FUN_0888964C(bs, 5, idx, 0, 0)
(bs+0x4C, bs+0x54 local slot, bs+0x740), FUN_08889808(bs) (FUN_0891BA84 validates the table, FUN_088650A4 starts the battle task). Party
table at Enter Battle: FUN_08AB78E8, online flag = DAT_089D8140 + 0x1C bit 0 (set at comms entry, menu 089e0000.c:3392): FUN_088F6D80 (online)
/ FUN_088F6A58 per row, FUN_088F6FFC, then FUN_088F6A24(0) -> FUN_089072DC(root) (root+0x1658 = 8; 6 = tables done). RNG: gameplay LCG
0x09AF84D0 seeded in FUN_0888C4C8 from DAT_09AFDE48 = table + 0x20C8 (FUN_088FB028), so the seed comes with the host's table.
So our start = a mode-5 start from the Communications lobby (root kept as transport only), with our own table on every machine; not a QB start.
Replaced so far (opt-outs in ENV_FLAGS.md): Party Select (members placed from the member table), the setup exchange, the confirm steps, the ready barrier.

**What retail still does in an online tag match** (22 Dec, call trace of a three-copy Free-for-all):
- PTP channel 0 (setup blocks): connected, carries nothing.
- PTP channel 1 (room view): the member table and what fills it. Types 0 (name), 14 (profile), 0x13 / 0x14 (the host's tables), 4 (their answer). Our menus
  read names and member ids from this table.
- PTP channel 2: retail's ready barrier once when the room connects and once when the setup screen opens. The battle's own barrier is ours.
- The setup app stays loaded: Player Select and the row builder FUN_08AB78E8 live in it.
- The link check FUN_08907C0C does not use PTP. It asks sceNetAdhocctlGetPeerInfo, which our runtime answers from its own peer table (`last_seen`), so a
  second link check of our own would test the same thing.

**Allies are ours in the FFA.** `TeamModel` (`kMaxPlayers = 8`) answers foes / allies / decided / winner. Online it is the default; 2v2 / 3v3 use
retail sides. Still 2-sided: HUD panels and VS card by game side, FFA result at most 4 rows, local-player marks (bs+84, +0x5B0 bit 4).

**Limits.** Room `max=10`; relay rooms 32. 3v3 fields 6 at once (`g_extra[10]`); 10-human 3v3 with 5 call-ins a side was in sync (battle heap
peak 2871 of 6614 KB); model pool 5.8 of 32 MB in a 3v3. Rotation pieces exist: KO call-in (`g_late_q`, rebuilds), SELECT tag, Tag Duel's
assist-call tag (`xas_build`, `tagduel_swap`).

## Architecture

Our room -> host's match plan -> picks (local Player Select panel, result in the beacon) -> record exchange (each human's fighter records on
the side channel) -> battle start on every machine (Quick Battle direct start, start barrier) -> lock-step + TeamModel (allies, rotation) ->
our result -> back to our room. Retail Group Battle stays only for plain 1v1 / retail Group Battle (PPSSPP-compatible).

- Session state (new, `tagteam_session.cpp`): members (MAC, nickname, room id, seat), host, plan, picks, jobs; beacons + host plan packets.
- Match plan: teams (`kMaxPlayers` 8 -> 32), on-stage count, tag-in rule set, stage, rules, judgement, CPU teams.
- Line-up: per team, fighters in order; on stage = the first fighter of each team up to the cap; rotation fills a free place from the queue.
- Records: each human builds his fighters' records (FUN_088F6D80) once and sends them; CPU records from the host's builder.
- In battle: rollback by default, plain lock-step as the fallback (same streams); drivers from the line-up, every decision from `TeamModel`; retail's 2 sides get one slot fighter each.

## Phases

0. Spikes (2-3 days): (1) local Player Select, `PSPRECOMP_TAGTEAM_OWNPICK_OLD`, check `mp_ffa_own_pick` (no type 5 / 6 / 8 / 0x16 posts);
   (2) own mode-5 start (no Party Select / setup screen / row exchange), `PSPRECOMP_TAGTEAM_OWNSTART_OLD`, check `mp_own_start` (NETSYNC 0 over 1800 frames, rollback on / off);
   (3) own record exchange, `PSPRECOMP_TAGTEAM_OWNREC_OLD`, check `mp_own_records` (bytes equal retail's per-row block).
1. FFA on our own session (4-6 days, `PSPRECOMP_TAGTEAM_OWNSESSION_OLD`): retail room screen as the way in; no Party Select / setup screen;
   check `mp_ffa_own_session` (3 copies, two matches, no [PARTYSEL] / join lines). The mp_ffa_* pick set moves over or retires with its path.
2. N teams of M (3-5 days, `PSPRECOMP_TAGTEAM_OWNTEAMS_OLD`): host team editor, TeamModel online, 2v2 / 3v3 moved, HUD / VS / result by our
   teams; check `mp_teams_2v2v2`.
3. Rotation and 10+ (1-2 weeks, `PSPRECOMP_TAGTEAM_ROTATE_OLD`, `PSPRECOMP_TAGTEAM_OWNROOM_OLD`): own room (32), on-stage cap (<= 6), queues,
   rotation on KO / tag-in, the tag-in menu + chosen-player notice + cooldowns shown to all, KO-only switch, `kMaxPlayers` 32; check `mp_rotate_12` on the 10-player rig split with the desktop.
4. Cleanup: FFAROW / FFAROSTER / FFAGRP and the join posts stay behind their opt-outs until the user retires them.

## Phase 3 plan (15 Dec, after phase 2)

Rotation first inside retail's room (10 members), the own room (32) after; every step with `PSPRECOMP_TAGTEAM_ROTATE_OLD` unless named.

1. Seats beyond the stage: `kMaxPlayers` 8 -> 16, the roster's wide layout ('W') for every seat (not only six), the Teams players screen as a
   scrolling list (up to 10 rows today: the room's limit). Seat = player (humans in agreed order, CPU teams after); on stage = the first
   fighters of each team up to the host's cap (2..6), round-robin over the teams.
2. The waiting line: one queue per TEAM (seat order). A KO of a team's fighter calls the team's next waiting seat in (the existing call-in path:
   `queue_member` / `g_late_q` / rebuild), driven by that seat's player; the fallen player goes to the end of his team's line (no retail party
   order). Check `mp_rotate_teams` (3 humans + CPUs, cap 4, KOs by `PSPRECOMP_TTNET_LOWHP`: every waiting seat enters, its driver drives it, NETSYNC 0).
3. The team is out when its line is empty and nobody of it stands; the last team standing wins (today's decided rule, by team).
4. Tag-in menu (SELECT combos, non-pausing), the chosen player's notice, team cooldowns shown to all, "no tag-in without a KO" switch
   (rules in the section below).
5. Own room (32 members, `PSPRECOMP_TAGTEAM_OWNROOM_OLD`): our beacons + relay, Party Select / setup screen no longer hosted; then 10+ players.

## Own room design (16 Dec, phase 3 step 5, `PSPRECOMP_TAGTEAM_OWNROOM_OLD`)

Measured / read:
- Retail creates its room with `sceNetAdhocMatchingCreate` max=10 (host mode=1 and members mode=2 in every run's log).
- The runtime refuses the 10th join ("room full").
- The relay allows 32 players per room.
- Beacons (48 bytes, our game data) reach everyone connected to the same ad-hoc group, whether or not they are in the matching room.
  - `group_players()` reads at most 16 of them.
- Retail's room screen, Party Select (2 x 5) and the watcher list (8) are sized for 10, so the game must never see more than 9 matching members.

Plan: members 1-9 join retail's room as today (the way in and the 1v1 path stay retail). Members 10+ are **overflow members**:
- They are in the ad-hoc group (beacons, our lock-step streams) but not in the game's matching room.
- Their own game shows our players screen as a guest of the host.

Steps:
1. Runtime (generic, no game code):
   - A game-module hook may let the matching host accept a join past `maxpeers`. Such a join is answered and kept in the group, but no M_REQUEST / M_ESTABLISHED reaches the game.
   - On the joining side, the hook tells the game module that it is an overflow member.
   - `group_game_data` goes to 32.
2. tagteam: overflow members get a beacon role byte. The host lists them on the players screen (rows past 10, scrolling), and their picks / jobs / ready travel by beacon as today.
3. Start: overflow members take the own start from the host's tables (spike 0.2a path, `mp_own_start`) instead of retail's exchange. Seats past 10 and `kMaxPlayers` 16 -> 32.
4. Rotation: on-stage cap and waiting lines (steps 1-3 of the Phase 3 plan) take over; the rest wait off stage.
4b. Seats past 12 (16 Dec plan, `PSPRECOMP_TAGTEAM_SEATS16_OLD`): up to 16 seats, of which at most 12 are CPU rows (with 10+ humans few CPUs are
   needed, so the beacon's CPU-row teams, bytes 25-26 for rows 5-12, stay as they are). Changes:
   - lobby size: 4 bits today (0-15). Lobby byte 5 bit 6 = "+16" (byte 2 bits 1-3 went to FIGHTERS), so size 16 = size bits 0 + that bit.
   - `ffa_seats_max()` 12 -> 16, the roster's seat count cap (`R.n`, 12) -> 16, the CPU seat loops (`k < 12` in `ffa_seat_of`) by humans + CPU rows.
   - `group_players()` reads up to 32 beacons (arrays of 16 today).
   - Arrays sized for fighters on the stage (`all_fighters` f[12], assist-gauge snapshots) stay: the stage holds at most 6.
   - Players screen: 16 rows (`FfaoRow rows[16]` already), the scrolling list from mp_teams12.
5. Check `mp_room_12`: 12 copies (split with the desktop .131 for > 8), a Teams match of 6 v 6 with cap 3, NETSYNC 0. OWNROOM_OLD fails it (the 10th member is refused).

## Fighters per player (user, 16 Dec: "in preset game modes other than FFA, each player can have more then 2 fighters. the host should be able to set the limit")

Plan (after the 12-human battle start; `PSPRECOMP_TAGTEAM_FIGHTERS_OLD` = main + tag-in only):
- Modes: Team 2 vs 2, Team 3 vs 3 and Teams (not Free-for-all: main + tag-in there).
- Host's lobby setting "Fighters per player", 1-5, default 2. It goes out in the lobby beacon bytes, so every copy uses the same limit.
- Players screen: a player's row gets one slot per allowed fighter (MAIN, TAG-IN, 3RD, ...), each picked with the game's Player Select and the job drawer.
  The picks travel in the beacon (bytes for fighters 3-5 to be found: the 48-byte beacon is nearly full, so maybe the side channel).
- Battle: a player's fighters queue in pick order behind his tag-in. They enter by the same tag-in / rotation paths (KO, tag-in menu), driven by that player.
  The result screen lists every fighter of a player.
- Check: a Team 2 vs 2 with limit 3, every human picks 3. All three of one player enter in order on KOs (`PSPRECOMP_TTNET_LOWHP`), NETSYNC 0. FIGHTERS_OLD fails it.

## Tag-in rules, menu and notices (user, 15 Dec)

Default: a manual tag-in needs neutral, an expired team cooldown and one full assist bar, which it consumes. The host can change or turn off each
of the three, and can turn manual tag-ins off (KO only). All decided from battle state only.

| # | Rule | Default | Host can | How | Existing code |
| --- | --- | --- | --- | --- | --- |
| 1 | Neutral only | on | off | not in hitstun, broken, attacking, EX Burst | hitstun / break reads |
| 2 | Team cooldown | on, 8 s | 5 / 8 / 12 s or off | after any tag / KO rotation; shown to every team | EX Burst wait |
| 3 | Assist bar cost | on, 1 bar | off | a tag consumes one full bar; less = refused | `agauge_of`, [AGAUGE] |
| 4 | KO only | off | on | no manual tag-in | KO call-in |
| 5 | Assist-call tag | off | on | bench fighter enters via his assist; Assist Lock cancels | `xas_build`, `tagduel_swap` |
| 6 | Bravery cost | off | on | outgoing BRV to stage BRV, incoming at base | stage BRV `*0x08AE7CA0` +8 |
| 7 | Tags per KO | off | 1 / 2 / unlimited | at most N tags between two KOs | none |

Outgoing fighters keep HP, BRV, assist bar and EX bar on the bench and come back with them (rule 6, if the host turns it on, takes the BRV); another team's waiting fighter enters only on a KO.

**Tag-in menu (button combos, the fight keeps running; proposal, confirm on a device).** Hold SELECT: a strip over the HUD shows the bench in
queue order (face, name, HP, BRV, assist bar, EX bar; greyed with the reason when a tag is not allowed: cooldown s, no assist bar, not neutral, KO only). While held:
d-pad up / down moves, or Triangle / Circle / Cross / Square pick bench places 1-4; the stick still moves the fighter. Release SELECT = confirm
(the tag starts on the first frame the rules allow; refused = refusal sound + reason). A tap, or a hold released with nothing chosen, does
nothing (that is how a player views the bench and its stats); today's instant SELECT tag goes away in these modes. No accept by the chosen player. Nobody tags in or out, player or CPU, before the fight starts (battle phase 3, `before_fight`): not during the lines (`PSPRECOMP_TAGTEAM_EARLYTAG_OLD=1`: allowed; check `sp_ffa_earlytag`). The strip is driven only by the synced pad words of the fighter's stream: same choice, same frame on every machine; only drawing is local.

**The strip as built (16 Dec, user: "very high quality with animations and transparent", "the controller icons from the automatic controller
settings", "obvious if the player cannot tag in", "the assist icon as well as player name", "the reserve list should show the order of tag-ins if a
player was KO'd; maybe the animation can expand from it").** `tagteam_hud.cpp` `tagmenu_draw`: translucent glass at the bottom centre; the header
shows SELECT and the place buttons as the pad in use shows them (Controls > Button Prompts, Automatic = the device player 1 used last,
`psp_input_prompts()`: Xbox A/B/X/Y, Nintendo, PlayStation shapes, keyboard keys); one card per bench place with the face button, the character's
face strip, his name, whose he is (YOU / nickname / CPU) and bench HP. The cards grow out of their face strips in the top-left reserve list, which
in Teams mode reads "IF KO'D" (the order who comes in when this machine's fighter falls: the team's waiting line, then his own next fighter) and
shrink back into it on release; the chosen card lifts and glows and its frame slides between cards. Blocked: the glass and frame turn red, a pulsing
"CAN'T TAG IN: <reason>" chip, the cards greyed with a red X over the button; a single blocked card (a CPU cannot take a player's extra) is greyed
with its own reason. After the release a toast says what happened: TAG-IN WAITS (another entrance runs), TAG-IN (who comes in), CAN'T TAG IN with
the reason (red flash and a shake), YOU'RE IN! on the chosen waiting player's machine. Sounds: the game's menu SE (cursor on open / pick, confirm on
a tag, buzzer on a refusal; `PSPRECOMP_TAGTEAM_TAGMENU_SE_OFF=1` none). A menu tag plays the call-in's entrance (call line, pose, intro line, JOINS
banner) as the older tag modes do (`PSPRECOMP_TAGTEAM_TAGMENU_BANTER_OLD=1`: a quick tag without it). Opt-outs: `TAGMENU_LOOK_OLD` (the first
opaque strip), `TAGMENU_STRIP_OLD` (no strip), `KOORDER_OLD` (the old reserve list).

**Notice for the chosen player.** A human bench member who is chosen gets, until he is on stage: a full-width "YOU'RE UP" banner with his face,
a sound no other event uses, a screen-edge flash in his colour, rumble where available. Other machines: a small marker on his bench entry.

**Team cooldown for everyone.** A ring timer on every team's HUD panel and tag-strip entry, the same value on every machine, a ready cue at 0.

## Every machine a fighter (18 Dec, the #232 "Tasks" item; branch `fighter-role-232`)

Goal (user): every machine in an online battle plays in the FIGHTER role, up to at least 6 players. Today the 3rd+ machine joins
retail's battle as its spectator (`[TTLOCK] battle 1: ... spectator, local player 2`) and drives an extra (stream 2); for that player
lock-on, movement and camera are badly broken (18 Dec device test, three-player FFA, RP6 = 3rd player; logs
`~/dissidia/tt/desk_logs/1218c/{desktop,deck,rp6}.log`). That run's `extras` DESYNC at frame 164 is the made-item HP bug fixed in
#249 (e77f1b7f), not this.

**What the logs and code say (18 Dec, read only).**
- Retail's battle has two pad slots. The "local player" of every machine is `bs+84` (`human slot`): desktop 0, Deck 1, RP6 **0**
  (the spectator's -1 clamped). So on the RP6 everything retail keys on the local player belongs to the desktop's fighter: the
  `[RETICLE]` / `human lock` lines (lock block 09D1E250 = slot 0's), the HUD's own-fighter marks (`bs+84`, actor `+0x5B0` bit 4),
  the on-screen camera byte `+0x125` of slot 0's camera controller.
- The extra's camera controller (`actor+0x5AC`, camera-hud.md 1.1) goes into camera-manager slot 4 + index on every machine
  (tagteam.cpp `start_extra`, ~2562) and is stepped, but its look-at stays at the origin (tag-team.md 17 Nov "The extra's camera").
  The driver therefore sees a view-only chase camera (`dissidia_camera_set_view_follow`, `[TTLOCK] view: chase camera on the extra`).
- Walking is camera-relative in the simulation: `FUN_08B38A0C` rotates the step by the fighter's OWN controller. The extra's
  controller looks at the origin, so its walk is turned by a camera nobody sees, and the chase view does not match the stick
  (tag-team.md 17 Nov left this open: "not measured").
- Lock-on (`FUN_08B3AFD4` toggle, mode 1 object `+0x148`) also lives in that controller; its target / framing and the reticle drawn
  for it follow the same broken controller and the reticle shown on the RP6 is slot 0's.
- The same holds for any machine that drives an extra (a fighter machine after a KO rotation, the 3rd / 4th player of 2 v 2), so
  step 1 is about human-driven extras, not about the spectator flag.

**Step 1: an extra's driver plays like a slot fighter** (opt-out `PSPRECOMP_TAGTEAM_XDRIVER_OLD=1`, check `mp_extra_driver`).
1. Measure first (`[XVIEW]` diagnostic, 1 line a second per copy while it drives a fighter: driven actor, its controller's eye /
   look-at / mode / `+0xF8` / `+0x120` / `+0x300` / `+0x304` / `+0x125`, the camera slot shown, the stick and the world step it gave).
   Run `mp_menus.py --mode ffa --n 3 --tag --battle` with copy A and copy C each walking forward, then pressing L, and compare.
2. Fix the cause in the simulation, the same on every machine: make the extra's controller a real lock-on camera (owner / foe /
   aim nodes, mode 1 at the start as the slot fighters get it, whatever step 1 shows is missing), so its walk and lock-on are
   retail's. View only on the driving machine: show that controller's camera slot (the chase camera goes; it stays for spectating),
   set `+0x125` on it and clear it on the clamped slot's controller, and point the reticle / own-fighter marks at the driven actor.
3. The check (3 copies, FFA, C drives an extra): C's forward walk moves its fighter away from C's shown eye (same test as A's slot
   fighter), C's L toggles its own controller's mode 0 <-> 1 and the reticle line on C names C's fighter, NETSYNC 0 (the controller
   is simulation state). XDRIVER_OLD fails it.

**Step 2: no retail spectator** (opt-out `PSPRECOMP_TAGTEAM_NOSPECTATOR_OLD=1`, check `mp_six_fighters`): retail's session never
sees a spectator; every machine starts with a fighter's state and its own local player for HUD / camera / input, 6 humans on the
stage (FFA 6 / Teams 3 v 3). The 2 retail pad slots stay (bs+84 is 0 / 1): machines 3-6 still drive extras, now as step 1 made them.
Research (18 Dec, ghidra_out, read only): the session is net manager `*0x089D8364` + 0x10D8 (mode = manager +0x1118, index +0x111C).
- Its mode / index are read only inside retail's lock-step core (FUN_0890C5BC picks FUN_0890D664 player / FUN_0890DF58
  spectator; FUN_0890C640, FUN_0890C810). Our lock-step replaces that core. tagteam_net.cpp reads the mode once, for the
  first slot drivers, and the host's roster overrides those (TTDRV, ROSTERDRV).
- No battle code outside the core was found reading them (camera, HUD, lock-on, result, pause not read in detail).
- The battle's local slot `bs+0x54` (= bs+84) does not come from the session. The setup app's exit computes it: FUN_08AB47BC ->
  FUN_08A6FE48, the member's side in the party lists `0x09B6E020`, -1 when in neither, clamped to 0 (08a90000.c ~7270).
So in a battle the "spectator role" is that clamped local slot plus the label. Plan (a): every machine that drives no slot gets
the local slot of the side its fighter fights on (C on side 1 -> `bs+84` = 1), from the host's roster, set where retail calls
FUN_0888964C. Team-relative HUD, `team_of` and the reserve rows then key on its own side. Our start log then names every machine
a fighter with its seat as the local player. Retail's session object stays as transport, so plan (b), our own battle start
(#232 step 3), is not needed for this goal. Check `mp_six_fighters`: Teams 3 v 3 with 6 copies, every copy "fighter", each
copy's local slot = its fighter's side, each drives its own fighter (step 1's walk / lock test on copies C-F), NETSYNC 0.

## Open questions and risks

- Biggest risk: spike 0.2 (starting mode 5 outside the setup app's exit; the session root's peer slots hold 16, the game's matching 10). Fallback: retail Group Battle as a start shell with a fixed two-row layout (keeps the 10 cap).
- Battle mode (`bs+0x4C`) differences: pause, CPU, result flow, net pause; spike 0.2 lists every mode check hit.
- What the 20 KB PTP blocks carry beyond the records (spike 0.3 compares bytes).
- The panel outside its app (heap app + 0x138, layout block); fallback: the app's state 4 / 5 with the comms bits clear.
- Looks / DLC and the Customization trip (result 5) from a locally opened panel (`QB_DETOUR` offline).
- More than 6 on stage: not measured; later.
- 10+ checks need the 10-player rig split with the desktop (this host: ~4 game pairs).
- Rollback is the default (user, 15 Dec) with lock-step as the fallback; its open issues (e.g. re-simulating across a call-in, rollback-qa "Still open") are being fixed by the rollback session; every check runs with rollback on and with the fallback.
- Mixed builds: a new beacon version; older builds refused clearly.

## Work log

- 15 Dec: goal set with the user (ffa-roster-picks.md Work log); research (Player Select panel and app flags, net dispatcher called offline,
  TeamModel, room max 10, 3v3 at 6 on stage); this design. Next: spikes 0.1-0.3, waiting for the user's go.
- 15 Dec, user: rollback by default with lock-step fallback; tag-in default = neutral + cooldown + one assist bar (host can change / disable each);
  a non-pausing tag-in menu by button combos (hold SELECT; a tap / empty hold does nothing; no accept); benched fighters keep HP / BRV / assist / EX; an unmissable notice for the chosen player; every team's cooldown visible to all.
- 15 Dec, spike 0.2 step 1 (probe `PSPRECOMP_OWNSTART_PROBE=1`, tagteam_menu.cpp, `[OWNSTART]` at retail's FUN_08AB74FC; run ~/dissidia/rbqa1211/own1,
  mp_menus ffa n3 --tag --battle): the setup table `*0x089D8508` (0x2A80 bytes, hash 50416CDF) and the party table `*0x089D7F38` (56284 bytes,
  52BB0675) are byte-identical on all three copies, per KB too. Per machine only: the local index (A 0, B 1, C 0 = the spectator, clamped from -1)
  and the root's local peer (+0x1644: 0 / 1 / 2); root +0x804 = 2 players, +0x1658 = 6 (tables done) on all. So an own start needs only the two
  tables from the host (~67 KB on the side channel) plus each machine's own index; the per-row exchange can go.
- 15 Dec, spike 0.2a (own start from the host's tables; `PSPRECOMP_TEST_OWNSTART_TABLES=<dir>` with files from `PSPRECOMP_OWNSTART_DUMP=<dir>`):
  the host writes both tables itself and calls Enter Battle; while armed, the members' sync waits (FUN_08AB5F38 / 5F70 / 5F14) answer ready and the
  session sends (FUN_08AB5790) are skipped, so retail's own state-37 handler fades out and leaves (37 > 38 > 48 > 49 > FUN_08AB74FC, mode 5).
  Forcing state 38 by hand stalled (own4: no fade). own5-own11: both copies loaded the battle, but the host stayed on the VS card. That card is the
  battle overlay's page FUN_08AF324C; it goes on when page +0x71 and +0x73 are both 1. Sub-page 3 (+0x30, the party-battle loading card, state table
  0x08AFBD84) waits in state 2 (FUN_08AF71E0) for Cross on pad slot 0 (mgr `*0x089D6008` + 0xC0, mask 4). The harness's Cross reached the host's raw
  pad, but our menu pad filter returned 0: the Free-for-all players screen still owned the pad (`g_ffao_own`). It only let go after 0.4 s without a
  setup screen tick while the menu overlay was loaded, and this start has no such gap. Fix: `online_flow_tick` lets go once the menu overlay is gone
  (`PSPRECOMP_TAGTEAM_FFAOPAD_OLD=1`: old). own12: the own start reaches `[TTLOCK] start` on both copies, NETSYNC 1023 frames, 0 mismatched.
  Check `mp_own_start` (two runs: a normal start writes the tables, then an own start from them): PASS; with FFAOPAD_OLD: FAIL (run 2 never starts).
  The party table at the start is not byte-equal to the file (the host still sends it over PTP, and the member's rows land in it). Not needed yet.
  Next: spike 0.1 (Player Select panel opened locally, no posts), then 0.3 (our own record exchange in place of the PTP table send).
- 15 Dec: the FFA pick set with the FFAOPAD fix (mp_ffa_concurrent_picks, stage_row, group_picks, dup_pick, mp_ttdrv_roster, mp_ffa_own_tagin, mp_ffa_onlook): 7 / 7 PASS.
- 15 Dec, spike 0.1 (`PSPRECOMP_TEST_OWNPICK=1`, tagteam_menu.cpp qb_frame_hook): my Free-for-all Player Select as retail's local one. From the pick request
  (app state 38 / 40) until the app is back on the setup screen (36), bits 0x2A1 of P + 0x81B4 are clear (seen set: 0x81; 0x80 = group rows, whose
  FUN_08AA21F4 path claims rows). Retail's row arbiter FUN_08A9C984 runs every state-41 tick and sets 0x200 again from the session, so it is skipped
  during the trip. The result: P + 0x804C is set to -1 once the panel is open (state 40 reads its start cursor there); when the app leaves 41 it holds
  the YES char, 0 (taken back) or still -1 (cancelled: the old value goes back). A hook on FUN_08A9A460 for the result code never fired (that call does
  not go through the dispatch table). pick7 (mp_menus ffa --n 3 --tag): main + tag-in picks from the local panel on all three copies, 0 posts and 0
  FUN_08AB4A70 calls inside any trip (163 posts elsewhere in the run), [TTLOCK] start, NETSYNC 0 mismatched. Not yet tried: Customization (result 5),
  a disconnect during the pick (FUN_08AA1C1C's online branch is off while the bits are clear), the grey-out of taken fighters (bit 0x80 off: none).
  Next: spike 0.3 (our own record exchange in place of the host's 56 KB PTP table send), then phase 1 (FFA on these pieces, the #231 post mutes go).
- 15 Dec, user: fighters someone else already took are greyed out on Player Select only in FFA; other modes may allow duplicates as long as nothing breaks.
  Spike 0.1 grey-out: the list is ours (tagteam.cpp `dissidia_tagteam_ffa_taken`: every other player's main and tag-in from the beacons, plus my own
  other pick), set with retail's FUN_08A810A4(panel, 1, char) after the panel is built (FUN_08AA0D48 hook). The panel only enforces a greyed fighter in
  its group mode (FUN_08A80D8C's 9th argument = P + 0x81B4 bit 0x80), so the trip now clears only 0x201 and keeps 0x80; retail's group rows
  (0x09B6F2B4) are blanked while the panel is built, so only our list greys. mp_ffa_dup_pick with PSPRECOMP_TEST_OWNPICK=1: PASS (A's tag-in skipped
  its own main), 0 posts inside the trips. Open: two players who pick the same fighter in the same moment (the beacons cross); phase 1 lets the host decide.
- 15 Dec, spike 0.3 (`PSPRECOMP_TEST_OWNREC=1`, new runtime/own_session.cpp): the party table *0x089D7F38 (56284 bytes) is a 0x70C header and
  2 parties x 5 rows of 0x1548 bytes; the row block (p, r) sits at 0x70C + p * 0x6A68 + r * 0x1548 (5448 bytes = retail's PTP record message). Each
  machine builds its own rows in retail's row step FUN_08AB78E8 with FUN_088F6D80 or FUN_088F6A58 alone (by a session flag; both hooked). Every block
  this machine builds also goes on side channel 6 to every member (960-byte chunks, CRC, resent until acknowledged). At retail's mode-5 start
  (FUN_08AB74FC) each machine compares what it received with the bytes retail's transfer left in its table. rec2 (mp_menus ffa --n 3 --tag): every
  copy received 4 blocks, all SAME bytes. Check `mp_own_records`: PASS. So the record exchange can move to our channel; the 0x70C header (built by
  the host, FUN_088F6E20) and the setup table still come from the host. Next: phase 1 (FFA on our own session): the host builds the header + setup
  table, everybody writes the blocks it got, the own start from 0.2a, no Party Select / setup screen / row exchange.
- 15 Dec, phase 1 step 1 (FFA online; `PSPRECOMP_TAGTEAM_OWNSESSION_OLD=1`: retail's exchange): retail's setup exchange (net state 8, FUN_089080C0,
  started by FUN_088F6A24 -> FUN_089072DC) runs on our side channel. Probe first (p1probe2): at Enter Battle all three copies already hold the same
  setup table *0x089D8508 and the same party header, and the rows are still empty; the rows are built by FUN_08AB78E8 just before the exchange.
  own_session.cpp now hooks the state 8 tick. On its first frame each guest sends the rows the slot owner table *0x089D7F40 gives to its member id
  (DAT_089D7F44) as record blocks. The host waits until every row owned by a guest (entry > 0) is in, writes those rows into its table, and sends the
  whole 0xDBDC-byte table back in 59 chunks ('OB', CRC, resent every 10 frames until each peer acknowledges with 'OC'). A guest writes the host's
  table once it is complete. Each machine then does retail's end of state 8: owner vtable +0x2C ("setup received"), then net state 6. The ready
  barrier (state 9) and the start stay retail's for now.
  ownsess1 (mp_menus ffa --n 3 --tag): host has every guest row on frame 12, done on frame 23; guests done on frame 12; party table crc 202C27AA on
  all three; [TTLOCK] start, NETSYNC 0. Check `mp_ffa_own_session`: PASS.
  Opt-out run (ownsess1_old, OWNSESSION_OLD=1): FAIL as it should. The FFA set (cpu_damage, group_picks, concurrent_picks, own_tagin, dup_pick,
  stage_row, onlook, mp_own_start) with the own exchange: 8 / 8 PASS (ffaset_own1).
- 15 Dec, phase 1 step 2: the ready barrier (net state 9) on our channel, for a session whose setup exchange was ours (same opt-out). Retail:
  FUN_08907300(root, seconds) starts it (magic 0x12345, timer +0x168C, PTP channel 2: guests send the magic, the host answers with a 64-byte table);
  FUN_08908628 ticks it; all ready -> owner +0x34, else event 4, timer out -> event 3, state 6. Ours (side channel 7): the start hook sets retail's
  fields and state 9 without the PTP ops; the tick keeps retail's link check (FUN_08907C0C, lost link -> event 5), sends 'RY' to every peer every
  5 frames, answers 'RY' with 'RA', and finishes once every peer has sent either (owner +0x34, state 6); retail's timer and event 3 stay. For 2 s
  after its barrier a machine still answers 'RY' from the net tick (FUN_08907F14), so a peer that lost its packets is not left waiting.
  (EBOOT-internal calls like FUN_0890E794 -> FUN_08907F14 go through RECOMP_LOOKUP, so these hooks see them.)
  ownsess2: every copy done in 1-2 frames, [TTLOCK] start, NETSYNC 0; `mp_ffa_own_session` (now also asserts the barrier): PASS.
  Left on retail's PTP in an FFA online battle: the connect handshake. Next: a second match in the harness (the post-battle
  barrier re-run, FUN_08AB4930) and the check's "two matches" from the plan.
  (User, 15 Dec: the "COM" under Lightning on the HUD is her Commander paradigm, not a CPU label. Not a bug; dropped from the open items.)
- 15 Dec, two matches in one room. mp_menus.py `--rematch N`: after a fight it presses Cross until each copy logs "back from the battle"
  (the players screen with the picks kept, READY reset), then READY / DONE / the lobby / Enter Battle again; every wait counts only new log lines.
  A fight that ends by itself: 3 humans + 1 CPU team, PSPRECOMP_TAGTEAM_DEBUG_LOWHP=10 and PSPRECOMP_TTNET_LOWHP=0:900,1:900,2:900 with
  LOWHP_HP=1 (with --tag the tag-ins kept a 3-human fight going for over 7 minutes). After the fight, retail runs the ready barrier three more
  times (barriers 2-4); all ran on our channel.
  Bug found (rematch5): white screen at the second Enter Battle on every copy. Our exchange was keyed on the net object, which a room keeps, so
  match 2 found match 1's exchange "done", did nothing, and state 8 never ended. Fix: a hook on FUN_089072DC (retail's start of state 8) starts
  ours over (`PSPRECOMP_TAGTEAM_OWNSESSION_RESET_OLD=1`: old). `mp_ffa_own_session` now plays two matches (3 humans + CPU, the flow above) and
  asserts both exchanges, the same party table per match on every copy (2DC87329 / FD23B719), two [TTLOCK] starts, NETSYNC 0: PASS (ownsess3);
  with RESET_OLD: FAIL (match 2 never starts).
  Also found: the OWNSTART probe's `dissidia_tagteam_raw_pad` declaration was inside a desktop-only #if, so the Android (and Windows) build broke;
  fixed in 8539002b.
- 15 Dec, phase 1: the local Player Select (spike 0.1) is the default for the online Free-for-all's pick dialog (`PSPRECOMP_TAGTEAM_OWNPICK_OLD=1`:
  retail's online Player Select). Check `mp_ffa_own_pick` (3 copies, main + tag-in, [POST] logging on): every pick a local trip, no post and no
  retail claim inside any trip, battle, NETSYNC 0: PASS; OWNPICK_OLD: FAIL.
  FFA set with it (ffaset_pick1): 4 FAILs, all from test picks that the 15 Dec rule (nobody shares a fighter in FFA) now greys out: group_picks,
  own_tagin and onlook had fixed tag-in cursors on another player's main (the old 14 Dec rule let group mates share), so the pick could never be made
  and the harness stalled. They now use the default tag-ins (third row, one per copy). stage_row tests two players sharing a fighter on the old row
  layout (FFAROW_OLD), which only exists on retail's online Player Select: it runs with OWNPICK_OLD. ffaset_pick2: all PASS.
- 15 Dec, pick race (user 15 Dec: nobody shares a fighter in FFA; open item from spike 0.1): two players who pick the same fighter in the same moment
  both kept it (each panel greys a fighter only once the other's beacon is in). tagteam.cpp `dissidia_tagteam_ffa_pick_conflicts` (from ffao_tick, while
  no Player Select of mine is open): every copy sees both beacons, so no message is needed: the lower room member id keeps the fighter (the host is 0),
  the other copy takes its pick back ([PICKRACE]) with a toast "<name> was taken by another player at the same moment. Pick again."
  (`PSPRECOMP_TAGTEAM_PICKRACE_OLD=1`: old). Check `mp_ffa_pick_race` (3 copies pick the same main at once: A keeps it, B and C give it up): PASS; PICKRACE_OLD: FAIL.
- Next (phase 1): retail's Party Select still runs hidden in FFA ([PARTYSEL]: every seat joins Party A or B by the screen's own join message). It fills
  the party record DAT_09B6E050 (0xEA0: header, 2 sides x 5 slots {member, char, seat, b3-b5}, team names; menu-multilobby.md 5.1-5.3) through join /
  claim messages and the host's 0x14 broadcast. Plan: the host builds that record from our plan (the FFAROW layout) and every copy writes it, no join
  or claim message; then the setup screen goes too (Enter Battle straight from our players screen into retail's row step FUN_08AB78E8).
- 15 Dec, what retail still sends in an FFA online run (own_pick logs, [POST] by code): the host 157 x code 0x12 (FUN_08AB5D58: the setup screen's
  Battle Lobby rule fields, member status record), 3 x code 3 (room lock), one profile blob (0xE) and two code 0 per copy, plus the Party Select joins
  (type 1, posted by us). Picks, row claims, the setup exchange and the ready barrier are ours.
  Decision for phase 1: Party Select and the setup screen stay as hidden hosts for now. The Player Select panel (app states 38-41) lives inside the
  setup screen's app, and Party Select's member lists (0x09B6E020) feed the planned rows; replacing them only pays off with our own room (no 5-per-party /
  8-watcher limit), so they move to phase 3 (own room). Phase 2 next: N teams of M on the team table (online FFA teams exist since 3 Dec: the host's
  Battle Lobby TEAMS row -> roster 'M' byte -> TeamModel; 4 seats, 2 bits per seat).
- 15 Dec, phase 2 step 1 (a Free-for-all of six on the team model, `PSPRECOMP_TAGTEAM_OWNTEAMS_OLD`):
  - Measured first: online FFA teams on 4 seats already work (host `LOBBY_TEAMS=0,0,1,1`, 2 humans + 2 CPUs: both copies "4 players, 2 teams
    (assigned)", only cross-team hits, NETSYNC 0).
  - `ffa_now()` can be 6: offline `PSPRECOMP_TAGTEAM_FFA=6` (sets the 3 v 3 spawn too); online the host's roster flags FFA + bit 3 (3 v 3 spawn)
    = six. The second extra of a side gets fid 4 + side, so the seats 0..5 are fixed by game side and order.
  - Online: the FFA players screen holds up to 6 teams (ADD CPU TEAM goes 4 -> 6; a FFA of 5 is not offered), lobby size > 4 = FFA 6, three
    fighters per game side. The host's wide layout (more than 4 seats) goes in a new roster tail `'W' n ids` after `'M'`; `team_model()` uses it.
    Test aid `PSPRECOMP_TAGTEAM_TEST_FFA6=1`; `LOBBY_TEAMS` with more than 4 numbers fills the wide layout.
  - `[HPDMG]` lines carry `[teams a>b]` in a Free-for-all; offline FFA 6 logs `[TEAMS] fighter ... is fid N`.
  - Players screen: up to six rows (P5 purple, P6 teal), smaller rows once the ADD row would not fit; VS screen: six cards, teams E / F.
  - Bug found on the way: online both extras of a side were first seen in the same frame (before either is in the stage list), so both got fid 2;
    the second one now takes 4 + side whenever 2 + side is taken.
  - First online run (2 humans + 4 CPU teams, `0,1,0,1,2,2`): both copies "6 players, 3 teams (assigned)", the member got the wide layout,
    lock-step NETSYNC 0 over 1900 frames.
  - Checks (in `--baseline`): `sp_ffa6_teams` (FFA 6 + `TEAMS=0,0,1,1,2,2`: model of 6 / 3 teams, fids 0..5, hits only between teams; offline run:
    16 hits, none inside a team) and `mp_ffa6_teams` (the online run above). Assist bodies take fid 6.. (as fid 4.. in a FFA of four).
  - Open: CPU teams P5 / P6 reuse the JOB of P3 / P4 (the beacon carries four CPU jobs); the host has no team editor for six seats yet (test aid only).
- 15 Dec, phase 2 step 2: the Teams mode (user's choice, asked here: "New 'Teams' mode"). The Battle Lobby TEAMS row stays hidden in the
  Free-for-all (user, 6 Dec: no team controls there).
  - Mode Select: a fourth row "Teams" (online only, with own teams on). Inside it is a Free-for-all with the lobby flag `teamplay`
    (lobby byte 6 bit 5).
  - Players screen: every row shows a TEAM pill. On his own row a player moves Left from MAIN to the TEAM field; Cross / Square = next /
    previous team (A-D). The host changes a CPU row's team with Cross. DONE is refused while everybody is on one team.
  - Wire: a human's team is in his beacon (byte 18 bits 4-6 = team + 1, next to the room id); the CPU rows' teams are in the host's lobby
    byte 7 (2 bits each). Not picked = seat % 2.
  - Battle: the host turns the seats' teams into the layout ('M', and 'W' for six seats) at the roster, so the battle is the same as a
    Free-for-all with a layout (`[TEAMS] Teams mode: the seats' teams ...`).
  - Harness: `mp_menus.py --mode teams --my-team A:0,B:1 --cpu-teams 0,1,2,2` makes the picks on the players screen like a player.
  - Found on the way: a list comprehension's `x` in my first `--team-edit` code (now gone) shadowed the harness's `x` module inside
    `to_battle` (comprehensions are inlined since Python 3.12), so every mp_menus battle broke; three FFA checks failed for that reason only.
  - Checks: `mp_teams_mode` PASS, FAIL with `PSPRECOMP_TAGTEAM_OWNTEAMS_OLD=1` (no Teams row). The 4-seat FFA checks re-run clean after the
    harness fix: `mp_ffa_cpu_damage`, `mp_ffa_group_picks`, `mp_ffa_own_session`, `mp_ffa6_teams` all PASS.
  - Result screen: up to six rows (37 px apart when more than four), P5 / P6 colours, heading "Teams" in the Teams mode (was four rows).
- 15 Dec, Teams result screen (bugs seen in a full Teams match: "LAGUNA (P5) wins", team C's two rows at places 1 and 2, "DEFEATED..." over rows 5-6):
  - The result rows of seats 5-6 (keys 104/105) were left out of the team lookup (only keys 100-103 were), so each was a team of its own.
    Now every seat counts in its team: teammates share one place.
  - The heading names the winning team when it has more than one row ("Team C wins", "Team A  (your team)  wins").
  - With more than four rows the rows sit 35 px apart from y 42 (end above the Continue prompt), and the VICTORY / DEFEATED banner goes
    small to the right of the heading band, not over the rows.
  - `PSPRECOMP_TAGTEAM_RESULT_DEMO` takes up to six rows and `main:tag:team` (a team battle's layout without a match).
  - Opt-out `PSPRECOMP_TAGTEAM_TEAMRES_OLD=1`. Check `mp_teams_result` (2 humans + 4 CPU rows, A B | A B C C, played to the end): PASS; FAIL with
    the opt-out (1 row at place 1, heading "FIRION (P6) wins").
  - New test aid `PSPRECOMP_TAGTEAM_DEBUG_LOWHP_ALL=1` (with `DEBUG_LOWHP`): from then on no fighter has more than 300 HP, tag-ins too
    (stateless, every tick), so battles of six end inside the harness window.
- 15 Dec, phase 3 step 1: rotation (more seats than fighters on the stage).
  - `TeamModel::kMaxPlayers` is 16. In the Teams mode the seats' teams cover every seat (players + CPU rows), not only the stage's.
  - The host's stage size is a test aid for now (`PSPRECOMP_TAGTEAM_TEST_STAGECAP=3|4|6`, Teams mode only); the host UI comes next.
    With rotation on and a stage of 3-4, each side starts with one extra (the second queued partner is dropped).
  - Seats without a body wait. When a fighter falls and its team has a waiting seat, that seat comes in first (before the fallen
    fighter's own tag-in):
    - an extra's place: a player's seat as his own fighter (he drives it), a CPU seat as a CPU of the host's strength;
    - a slot fighter's place: after the call-in delay, into the slot; `slot_handover` gives the slot to that player's pad (or the AI).
      The slot's fid moves to the new seat, and the seat that fell there never comes back.
  - The battle ends when one team is left with no waiting seats.
  - State `g_rot_called`, `g_rot_char` and `g_rot_slot` is in the rollback snapshot.
  - Opt-out `PSPRECOMP_TAGTEAM_ROTATE_OLD=1`. Check `mp_rotate_teams` (3 humans + 3 CPU rows, A B A | B A B, stage 4).
  - Run rot5: four fighters started, seat 4 came into a fallen slot and seat 5 into a fallen extra's place. Team B won, all three copies
    went back to the players screen, and the second match started. NETSYNC 0.
  - Open: the result rows hold only the stage's four fighters, not the rotated seats (rows are keyed by fid); the fallen player goes to
    the end of the line (user rule) is not done; the host's stage-size UI; human waiting seats (more humans than the stage).
- 15 Dec, Teams mode: the host lost the players' teams at the battle start.
  - A player's team rides in his beacon next to his pick row (byte 18). He drops the row once the picks are done, so the battle's group
    snapshot had no team, and the seats fell back to the default (`seat & 1`). In a 3-player run, C (team A) sat on seat 1 and played
    for team B.
  - Fix: the host remembers each player's last team seen in his beacon, by MAC, and uses it when the beacon has none. A log line per seat
    says where the team came from. Opt-out `PSPRECOMP_TAGTEAM_TEAMSEEN_OLD=1`.
  - Check `mp_rotate_teams` now also asserts that no player seat got the default team. It now requires seat 4 to rotate in (seat 5 only
    while its team still fights). PASS; FAIL with `TEAMSEEN_OLD` (4 seats on the default).
  - mp_menus `--round-secs`: the rotation check gives a round 900 s.
- 15 Dec, the host's ON STAGE row (Battle Lobby, Teams mode only): Everyone (up to 6) / 4 fighters / 3 fighters.
  - Lobby beacon byte 6 bits 6-7 (`LobbyCfg::stagecap`). The battle setup caps the stage to it; the other seats wait and rotate in.
  - The row is hidden with `PSPRECOMP_TAGTEAM_ROTATE_OLD=1`. `PSPRECOMP_TAGTEAM_TEST_STAGECAP` stays as a test aid.
  - mp_menus `--on-stage 4|3` sets it (the lobby's last row, Right). `mp_rotate_teams` now uses the row and asserts the host's
    "4 fighters on the stage (the lobby's ON STAGE)". PASS; FAIL with `ROTATE_OLD` (no row).
- 15 Dec, Battle Lobby panel in the Teams mode: it grouped the seats by the old Free-for-all layout (the host under team B, CPU rows as
  A / E / F). It now uses the same seats' teams the roster sends (players in seat order, then the CPU rows), and "On stage" reads
  "4 of 6" under a cap. Opt-out `PSPRECOMP_TAGTEAM_TEAMSPANEL_OLD=1`. `mp_rotate_teams` asserts the panel's
  "[TTLOBBY] Teams panel: the seats' teams" matches the host's layout on every copy. PASS; FAIL with the opt-out.
- 15 Dec, result rows for rotated seats, and the CPU level of a slot rotation:
  - Every seat that rotated in gets its own result row (key 120 + seat, its P number, its team). A slot body that rotated is keyed
    by (body, character) so its stats do not merge with the fallen fighter's. That fighter's row keeps the seat he had (it showed the
    new seat's P number). Opt-out `PSPRECOMP_TAGTEAM_ROTRES_OLD=1`.
  - A CPU seat rotating into a SLOT had no CPU record (Gilgamesh came in at Lv1 / 1000 HP). It is now a CPU fill of its side, so it gets
    the host's strength and the CPUs' level, as an extra's rotation does. Opt-out `PSPRECOMP_TAGTEAM_ROTLVL_OLD=1`.
  - `mp_rotate_teams` asserts a result row for every rotated seat and no CPU row at Lv1. PASS; FAIL with `ROTRES_OLD` (rows
    missing) and with `ROTLVL_OLD` (GILGAMESH CPU Lv1).
- 15 Dec (later): more humans than the stage, and "back of the line".
  - Bug: in a 4-human A B A B battle on a stage of 3, team B's slot fighter fell while B's seat 3 still waited, and the battle was decided
    for A at once ("only team 0 is left in"). `ffa_teams_in` counted the stage and the pending tag-ins but not the seats still waiting to
    rotate in. Now a team with a waiting seat is in. Opt-out `PSPRECOMP_TAGTEAM_ROTKEEP_OLD=1`.
  - User's rule: "if the player selected more than one fighter they should still be able to use them". A fallen seat that still has a
    fighter (a player's next own row; a CPU extra's tag-in) goes to the END of its team's line when another seat comes in for it
    (`g_rot_back`, in the rollback snapshot); seats that never played come first, then the line in order. A seat with nothing left has
    played. Opt-out `PSPRECOMP_TAGTEAM_ROTBACK_OLD=1` (a fallen seat has played, as before).
  - A player rotating into a SLOT now fields his party row, so his own tag-in later is his NEXT row, not the same fighter again.
    (Since `ONSTAGEOWNER` the slot, which already held him, counted him as on the stage and the row was never marked: he came back with
    the same fighter after every KO and the match never ended. The slot is left out of that count now, as for a normal call-in. Opt-out
    `PSPRECOMP_TAGTEAM_ROTSELF_OLD=1`, check `mp_rotate_humans`.)
  - Result rows: a seat coming back keeps ONE row (the row it started on, else 120 + seat); its second fighter is that row's tag. Before,
    Golbez landed on Yuna's row (the fid's seat had changed) and the first rotated fighter's row was overwritten.
  - Test aid `PSPRECOMP_TAGTEAM_TEST_HUMANAI=1`: every human fighter is AI-driven (the copies have no pads), so human-only battles end. `=2`: only slot 0's player; slot 1's stands still.
    `mp_menus.py --tag` now works in the Teams mode (the TEAM field is left of MAIN); `--fight` presses forward + Square (no hits: kept
    for debugging only).
  - New check `mp_rotate_humans` (baseline).
  - Open: `mp_rotate_humans` run 2 split the copies A+C / B+D (NETSYNC "extras" from frame 860, 6 s after seat 3 rotated into slot 0;
    runs hum4, hum5, rhum1 had 0 mismatches). The slot's +0x5B0 bit 2 ("this actor is the player") came from the old body, set on the
    old owner's side's machines. A rotation now sets it only on the machine whose own player drives the slot (opt-out
    `PSPRECOMP_TAGTEAM_ROTPLAYERBIT_OLD=1`). Repeat runs rhum3 + rhum4: PASS, 0 mismatches. `mp_rotate_humans` asserts the bit is off on
    every copy after a rotation (the AI drives it there); the opt-out fails that line.
- 15 Dec (night): regression `mp_rotate_teams` + `mp_teams_result` PASS on the rotation build (rotreg2); `mp_rotate_humans` PASS twice (rhum3/rhum4).
  Next: the tag-in menu (phase 4). Input: every fighter's synced 16-bit game word reaches its own pad slot (slots 0 / 1; an extra's pad slot of
  ours, stream 2 + n, tagteam_net.cpp), SceCtrlData buttons at +68 as Tag Duel's `tagduel_swap_tick` reads them for the slots: the menu runs on
  those words, the same frame on every machine; only the strip is drawn locally. Base for the swap itself: `tagduel_swap` (bench HP / BRV kept).
  Bench in the Teams mode = the player's own unplayed fighters + his team's waiting seats (a waiting player is chosen: his notice).
- 16 Dec (night): tag-in menu, first part (slot fighters, Teams mode). Opt-out `PSPRECOMP_TAGTEAM_TAGMENU_OLD=1`.
  - Input: tagteam_net.cpp `write_pad` hands every stream's unpacked buttons to `dissidia_tagteam_tagmenu_buttons` (live and replayed frames alike).
    SELECT held opens the menu; Triangle / Circle / Cross / Square pick bench place 1-4; releasing SELECT asks for the tag. A tap, or a release with
    nothing chosen, does nothing. While SELECT is held the game sees neither SELECT nor the face buttons; a face button pressed in the menu stays
    off for the game until it is let go. State in the rollback snapshot.
  - Bench (`teamtag_bench`): the player's own next unplayed fighter, then the team's waiting seats in line order.
  - Rules (`teamtag_tick`): not while down / busy; team cooldown 10 s (`PSPRECOMP_TAGTEAM_TAGMENU_CD=<s>`); one assist bar (5000), taken
    (test aid `PSPRECOMP_TAGTEAM_TAGMENU_FREE=1`). The fighter going out keeps HP / BRV (`g_bench`, also read by the rotation's slot call-in). A
    waiting seat that tags in sends the player going out to the end of the line; his own row is free again, so he comes back with that fighter.
  - A CPU seat tagging in gets its CPU fill record before the rebuild (else Lv1). Opt-out `PSPRECOMP_TAGTEAM_TAGMENU_LVL_OLD=1`.
  - tm1 run: the tap did nothing; Lightning tagged out, Gilgamesh (seat 4, CPU) in, same frame on every copy; place 2 refused; Gilgamesh fell
    and Lightning came back from the line with hp 9844; NETSYNC 0. `mp_menus.py --tagmenu SECS:COPY:FACE;...`; check `mp_tag_menu` (baseline).
  - Still to do: extras (refused for now), the strip drawn over the HUD, the chosen player's notice + sound, cooldowns shown to all, the
    host's rule rows (neutral only, cooldown, assist bar, "no tag-in without a KO").
- 16 Dec: tag-in menu for a player's EXTRA too (opt-out `PSPRECOMP_TAGTEAM_TAGMENU_EXTRA_OLD=1`): the body is rebuilt in place; his own next fighter
  keeps his pad; a waiting player gets the stream (`dissidia_ttnet_set_driver`, the pad controller stays). A CPU waiting seat cannot take a player's
  extra yet (refused, logged: the pad controller would have to become an AI one); a CPU extra has no pad, so no menu.
  - tm2 (4 humans, tag-ins, ON STAGE 3): the slot's own tag-in and a waiting player's tag-in worked on every copy (NETSYNC 0), but the extra's
    tag asked on the same frame was refused "busy" (the slot's rebuild). A tag blocked only by ANOTHER fighter's entrance / rebuild / EX Burst now
    waits up to 3 s. Opt-out `PSPRECOMP_TAGTEAM_TAGMENU_WAIT_OLD=1`. New check `mp_tag_menu_players` (baseline).
  - tmp1/tmp2: each menu tag played the full entrance (~4 s), so a third tag asked on the same frame waited past the cap, and the party row
    of a player whose fighter still stood was not marked (`comms_next_char` skips him): his bench came up empty after a tag-out. Now a menu tag
    has no entrance (as Tag Duel's swap; opt-out `PSPRECOMP_TAGTEAM_TAGMENU_ENTR_OLD=1`), the wait is up to 6 s, the rows are marked / freed
    by owner and character, and a refusal logs the bench. The check runs with `TAGMENU_CD=0` (which copy is on which team follows the MACs;
    the team cooldown refused a team mate's tag in tmp2, as it should).
  - `mp_tag_menu_players` PASS (tmp3); EXTRA_OLD fails it; ENTR_OLD + WAIT_OLD together fail it (tmp4_both); either alone passes.
- 16 Dec (strip, user's look requests): the strip as described under "The strip as built" (controller prompt icons, glass, cards growing out of the
  IF KO'D list, red blocked state, toasts, menu SE, entrance/banter back on menu tags). `mp_tag_menu` gained the strip, entrance, toast and KO-order
  lines (tmc2: the first strip PASS, STRIP_OLD FAIL). `mp_tag_menu_players` PASS with the entrances on (tmp5).
  - tm5 (screenshots) found a DESYNC at the tag-in: waiting CPU seat 4 was GILGAMESH on A / C, PRISHE on B. Cause: the view (strip, and the new
    IF KO'D list) worked the bench out itself; `rot_seat_char` picks a CPU seat's fighter lazily and caches it, so the moment each machine's
    player opened the menu decided the pick. Fix: the synced tick works every stream's bench out each tick (`g_tmenu_bv`), the view reads only
    that (`PSPRECOMP_TAGTEAM_TAGMENU_VIEWCACHE_OLD=1` = old). Also: the wait counter is a uint8_t, so the old 360-tick cap never fired (now 240).
  - Results: tm6 / tm7 NETSYNC 0 on every copy; tmc3 `mp_tag_menu` PASS (strip, entrance, toasts, KO order); tmc3_vc (VIEWCACHE_OLD) FAIL:
    GILGAMESH vs PRISHE again, 1499 mismatched frames. Cards gained the compact stats (user: "show hp, brv, etc in a compact way"): the retail
    HP bar, HP and BRV numbers, FRESH for a fighter who never played. User asked that every older tag-team feature be in Teams (kill cam
    etc.): checked in the Teams runs' logs (kill cam for slot and extra KOs, entrances / banters, assist calls, lock-on indicator, jobs and job
    powers, Opponent Info, spectating, overhead bars, HP feed) - all run; nothing to port. Commit da69338a.
  - Next: cooldowns shown to everyone (ring on the team panels), the host rule rows (neutral only, cooldown, assist bar, no tag-in without a
    KO), the neutral-only rule, then the own room / 10+ players.
- 16 Dec (user: "show enemy reserve(s) on the other side of the screen; the tag-in wait timer next to all reserves; the reserve list needs to
  look high quality"): the reserve rows are glass rows in the team's colour - a label chip, the NEXT fighter's face larger and framed, the rest
  after it, the team's cooldown ring at the outer end. Yours on the left (IF KO'D, else TEAM X), every other team's on the right, stacked
  (`PSPRECOMP_TAGTEAM_TAGMENU_KOORDER_OLD=1` = no per-team rows, `PSPRECOMP_TAGTEAM_RESERVE_LOOK_OLD=1` = the old strip). The faces are cropped
  to the frame's aspect from the portrait's end (the whole 128x32 strip squashed the face and showed the strip art). Cooldown rings also sit
  beside each team panel (`PSPRECOMP_TAGTEAM_TAGMENU_CDRING_OFF=1`), and turn into a green READY pulse.
  - Host rule rows in the Teams lobby: TAG-IN (Menu + KO / KO only), TAG COOLDOWN (10/5/8/12/15/20 s / Off), TAG COST (1 assist bar / Free),
    TAG TIMING (Neutral only / Any time); remembered in settings.ini (`tagteam_tagrule`), sent in the lobby beacon
    (`PSPRECOMP_TAGTEAM_TAGRULEROWS_OLD=1` hides them). The neutral rule waits for the fighter, then refuses "not while attacking or being hit".
  - New check `mp_tag_rules` found a desync: members read the host's beacon at the battle's start and got 0 ("menu + KO") while the host
    had KO only. Fix: the rule travels in the host's roster (tail 'G'), like the team layout (`PSPRECOMP_TAGTEAM_TAGRULESYNC_OLD=1` = old:
    tr2 FAIL, ~292 mismatched frames). tr1 PASS. mp_menus.py `--on-stage` now steps up past the four tag rows.
  - The reserve frames now match the portrait (NEXT 36x15, the rest 28x12). tm11: NETSYNC 0; tmc6 `mp_tag_menu` PASS (its copy compare skips the
    members-only "host's tag-in rules" line).
  - Known: retail's accessory messages ("Counterattack initialized!") stack down the top-left and cross the left row for a few seconds (the old
    strip did the same).
- 16 Dec: check `mp_tag_neutral` for the TAG TIMING rule: a test aid (`PSPRECOMP_TAGTEAM_TEST_NOTNEUTRAL=N`, the fighter counts as busy for the first
  N ticks of the wait) makes copy A's tag-in wait, then be refused "not while attacking or being hit" after 240 ticks, with both toasts, nobody
  tagged in, NETSYNC 0. tn1 PASS; tn2 (`PSPRECOMP_TAGTEAM_TAGMENU_NEUTRAL_OLD=1`) FAIL. The real busy test was seen working in a run (a tag-in
  waited 0.7 s, then went through).
- 16 Dec: benched fighters keep their EX and assist gauges too (user: "players tagged out should keep their stats"; only HP / BRV were kept).
  BenchRec holds status +0x18 / +0x1C when he goes out (a menu tag-in's assist bar comes off his gauge); the rebuild writes them back when he
  stands, for menu tag-ins, Tag Duel swaps and KO call-ins (`PSPRECOMP_TAGTEAM_BENCHGAUGE_OLD=1` = HP / BRV only). `mp_tag_menu` asserts it
  (Lightning back at 71 s with EX 2000, assist 2000, the same on every copy): tmc7 PASS, tmc7o (opt-out) FAIL.
- 25 Dec: the same for a fighter who comes back as an EXTRA (his team's extra fell before its slot fighter): online he came back healed, with empty gauges, and offline only
  his HP was kept. `extra_from_bench` (tagteam.cpp, at the end of `start_extra`); `PSPRECOMP_TAGTEAM_BENCHEXTRA_OLD=1` = old. Check `mp_tag_extra_back`. This was the
  "gauges back (none)" of `mp_tag_menu`: which of the two fell first differed by run.
  - APK of 73fc5ddc built: ~/dissidia/tt/dissidia_teams_73fc5ddc.apk. Not installed: the RP6 had no adb service on the network, the Deck was offline.
- 16 Dec: a CPU seat can take a player's extra through the tag-in menu (it was refused "a CPU can't take your place yet"): the extra's stream
  stops (no driver), the player's camera lets go of it (as at its KO), and the rebuild hands the body to the AI (`apply_drive` 2, CPU_MODE, the
  same path as a slot going to the AI). `PSPRECOMP_TAGTEAM_TAGMENU_CPUXTRA_OLD=1` = refused. New check `mp_tag_cpu_extra` (3 humans A B A + 2 CPU
  rows on team A, ON STAGE 3, copy C's extra calls team A's next CPU seat): tx1 PASS (KEFKA comes in, "is now AI-driven", then attacks team B's
  fighter), tx2 (opt-out) FAIL.
- 16 Dec: Teams of up to 12 seats (`PSPRECOMP_TAGTEAM_TEAMS12_OLD=1` = six). The host adds CPU rows past six. CPU rows 5-12 carry their
  team in beacon bytes 25-26 when the host has no CPU party (the lobby key grows to 70 bytes). The players screen shows six rows at a time and
  scrolls with the cursor ("N MORE ABOVE / BELOW"). The lobby panel lists all 12 seats. The result shows pages of six rows that change every
  4 s. The players screen title in Teams is now "TEAMS / Pick your fighter and your team"; the FFA title was being reused. New check
  `mp_teams12` (3 humans + 9 CPUs, two teams of six, rematch): t12c PASS. t12o (opt-out) FAIL. t12b failed only on NETSYNC: one copy split in
  the rematch at frame 2492, on a CPU that rotated into a player's slot, seen from the copy on the other team. Logged as intermittent in
  docs/testing.md.
- 16 Dec, menu redesign (user's pick: mock-up B + J2), the CPU line-up, the harness events. Retail look: the menus now use a shared retail Group Battle
  look (tagteam_menu.cpp la_* helpers): the wing / crest art from menu_pk_network, chamfered plates with a light sweep, a serif title that slides in,
  a gliding hand. Opt-out `PSPRECOMP_TAGTEAM_MENULOOK_OLD`. The parts:
  - Job drawer (J2, `PSPRECOMP_TAGTEAM_JOBMENU_OLD`): Cross on a JOB field slides in a drawer listing the 16 jobs; a single-player CPU also gets
    Random. The advanced jobs are greyed with their combination; Cross on one shakes the drawer and refuses it. A tooltip shows the job's power.
    Applied to the online players screen and the single-player FFA screen. CPU jobs are drawn from the basic jobs only.
  - CPU line-up (`PSPRECOMP_TAGTEAM_CPUPLAN_OLD`; user: "The random CPUs should use the games rng, it was not random before"): the host draws a
    seed with the game's rand() each round. Beacon bytes: 30-33 (the CPU jobs) + byte 21 (free under FFAROSTER). Every copy shuffles the free
    characters with it. The players screen shows each CPU row's fighter and tag-in. In battle, fill_pick (k-th fill), rot_seat_char (seat -
    humans), the CPU tag-ins and the VS page's tag-in plan take the line-up. Offline, fill_pick draws from rand().
  - Roster B (`PSPRECOMP_TAGTEAM_ROSTERB_OLD`): rows grouped by team under a team ribbon, with a divider between teams; a row slides to its new
    place when its team changes. Friend card icons (beacon bytes 22-23; since 25 Dec in every room, unless the player has five own rows, and kept when the host's roster arrives) and fighter face strips; a breathing glow on the rows this copy may edit
    (the host's also on the CPU rows). No description box. The TEAM pill is at the right of the row (Right from the tag-in JOB).
  - Harness events (user: "event based actions so harnesses don't have to menu walk"): runtime `G <text>` debug socket command plus the game
    handler `tt.<action>`; see docs/testing.md "Players screen actions by event". mp_menus uses them (`MP_EVENTS_OLD=1`: presses). First run
    cp1 (presses) failed: in the Teams mode "Left x4, Right" lands on MAIN, so the job presses opened Player Select. The events avoid that.
    New check `mp_cpu_lineup`.
  Runs. cl1-cl4 failed and were fixed on the way:
  - cl1: the harness counted rows from the cursor log line; it now asks `tt.state`.
  - cl2: the fill order is not the seat order. A CPU now sits on the seat of its line-up row (ffa_seat_of).
  - cl3/cl4/cp2: members built another seed. Three causes, each fixed:
    - party leaders also carry the host bit; `cpu_plan_host` prefers the room host, i.e. the copy that sends a seed;
    - the host's roster record replaced the snapshot without the seed; roster_adopt now keeps the seed;
    - the battle beacon has no byte 21; every copy now keeps the seed it saw on the players screen (`g_plan_seen`).
  - cl5: no new draw for the rematch; the redraw now also runs back on the setup screen.

  cl6: PASS (22/22). Same line-up on every copy; the battle line-up and seats 3-5 match the screen; round 2 drew another line-up;
  NETSYNC 0. test_debug_socket passes (73 tests, incl. G).
  Opt-outs, each FAILs mp_cpu_lineup as it should:
  - CPUPLAN_OLD (clo_CPUPLAN): no rand() draw, no CPU rows shown.
  - JOBMENU_OLD (clo_JOBMENU): Knight is taken, no drawer.
  - ROSTERB_OLD (clo_ROSTERB): no slide.
  Next: own room (32 members) and 10+ human players.
- 16 Dec: Team 2v2 / 3v3 now run on the Teams mode with a preset (lobby byte 5 bits 4-5; opt-out PSPRECOMP_TAGTEAM_TEAMSPRESET_OLD).
  - Mode Select online: Team 2v2/3v3 opens the Teams players screen with two teams of P.
  - The host fills the free places with CPU rows, balanced between the teams.
  - Teams are A/B only; there is no ADD row and no ON STAGE row.
  - DONE needed P and P. Since 27 Dec a team may have more players than places: the rest wait on the bench and come in on KOs like any waiting player
    (`PSPRECOMP_TAGTEAM_PRESETBENCH_OLD=1` = refused). Each team gets its own share of the stage, also with uneven teams (`PSPRECOMP_TAGTEAM_STAGESHARE_OLD=1`). 1 vs 1 still
    takes exactly two players. Every refusal of DONE shows its reason on the host's screen, not only in the log. Check `mp_team2_bench` (5 copies, 3 against 2).
  New check mp_team_preset (4 humans, team 3), in the baseline:
  - It PASSes: layout 0,1,0,1,0,1 on all 4 copies, NETSYNC 0.
  - TEAMSPRESET_OLD fails it.
- 16 Dec: own room design written (section "Own room design").
  - Measured: retail's room is max=10 (sceNetAdhocMatchingCreate); the relay allows 32.
  - Plan: members past 9 become overflow members (ad-hoc group + beacons, not in the game's matching room) and start from the host's tables.
  - Next: step 1 (runtime join hook).
- 16 Dec, own room step 1 (runtime join hook; opt-out PSPRECOMP_TAGTEAM_OWNROOM_OLD):
  - `psp_adhoc_set_overflow_hooks` (generic). When a join reaches a full room, the matching host may keep it as an overflow member:
    - it is answered with our MO_OVERFLOW (op 10) and pinged as pending;
    - no event reaches the host's game;
    - the joiner's game keeps waiting for an answer, and its game module is told.
  - "Full" counts pending requests too: retail's host takes every request in at once when the battle starts, so counting only established members never filled the room (run or1).
  - Test aid `PSPRECOMP_ADHOC_MAXPEERS_TEST=n` makes the room smaller.
  - Check mp_room_overflow (room of 3, 4 copies): PASS. OWNROOM_OLD fails it.
  - Next: step 2 (the overflow member's players screen as the host's guest, beacon reads up to 32).
- 16 Dec, own room step 2 experiment (run or3; room of 3, 4 copies; `PSPRECOMP_ADHOC_OVERFLOW_PROMOTE=1`, off by default):
  - When the host starts, the runtime sends each overflow member an accept with the room data, the game's last data message ("EXIT") and a bye.
  - The overflow member's game then follows the room into the battle group like a member (its 3 PTP links to the host's ports 100-102 connect).
  - The host's game then deletes the room ("Room has been deleted due to a connection error"): the PTP links of a MAC that is not in its room break it.
  - So overflow members cannot go through retail's battle group. Way forward:
    - the host's runtime keeps their PTP links away from its game;
    - they start from the host's tables (the own start, spike 0.2a), sent to them by side message, without retail's Party Select / setup screen.
    - To find out first: can a copy whose game sits on the "waiting for the host" screen run the own start, or does it need the setup screen's state?
  - The harness counts a copy that logs `[OWNROOM] this copy is an overflow member` as joined.
- 16 Dec, own room step 2b (shadow links; still opt-in with `PSPRECOMP_ADHOC_OVERFLOW_PROMOTE=1`; run or4):
  - The host's runtime keeps a promoted overflow member's PTP links away from its game (shadow connections).
  - Each shadow gets a copy of the stream the game sends to that port's first member (history included); what it sends is acknowledged and dropped.
  - Result: the host's game no longer deletes the room; A, B and C reach the players screen.
  - The host's screen waits at "Loading 30%" with seat 0 of 4 retrying its Party A join, because it counts D's beacon.
  - D's game connects its 3 links and gets the 64-byte handshake reply, but never opens Party Select (B opens it right after that reply).
  - D then deletes the room ("connection error").
  - Likely cause: D is not in the room's member list. Its game got the room data in the accept, which lists only the room's real members.
  - Next:
    - find the member list in the room data / the game's room record, so the game module can add the overflow member locally (its own entry only);
    - make the host's players screen count only members it can seat.
- 16 Dec, own room step 2c (the overflow member takes the mirrored member's card; opt-in `PSPRECOMP_ADHOC_OVERFLOW_PROMOTE=1`; run or5):
  - Room record layout (menu-multilobby.md 3.4): ten 0xF0-byte member cards; each game finds its member id by its own MAC.
  - At the start, the host's runtime picks one established member as the mirror and sends its MAC in MO_OVERFLOW before the accept.
  - The joiner's runtime hands the room data to the game module (`psp_adhoc_set_overflow_room_rewrite`, generic).
  - tagteam puts this copy's MAC on that member's card: "[OWNROOM] room data: card 2 ... now carries this copy's MAC".
  - The host's shadow links mirror exactly that member's stream.
  - Result: D's game opens Party Select, and all 4 copies reach the players screen; no room deleted.
  - Now stuck at "picks enabled": the hidden Party Select waits for 4 seats' join messages, and the host's game has 3 members.
  - Next: the party record written from our plan on every copy, with no join messages (the phase 1 plan below, "Next (phase 1)"). Retail's 2 x 5 Party Select cannot hold 10+ anyway.
- 16 Dec, own room step 2 done (runs or6-or9; promotion now on whenever the game module sets the overflow hooks; runtime opt-out `PSPRECOMP_ADHOC_OVERFLOW_PROMOTE=0`, game opt-out OWNROOM_OLD):
  - or7: the host's game answered result code 1 ("not all placed") after its 3 members joined.
  - or8 (room table logged on each code change) showed why: Party B held ids 1 and **3**, member 2 never placed.
    - Our hidden Party Select join carried our seat number as the member id. That only matched while every seat was a room member.
    - Fix: the join carries the game's member id, the net session root's local peer (`*0x089D8364 + 0x1644`).
  - Also: no more join messages once the game's room table has every member placed. Each join restarts its 10 s countdown, so repeated joins kept it from ending.
  - or9: result code 0, countdown, setup screen, players screen, battle on all 4 copies. TEAMS layout the same everywhere, each copy its own fighter, NETSYNC 0.
  - mp_room_overflow now checks all of that: PASS (ro4). OWNROOM_OLD fails it (roo4).
  - Next: 10+ humans for real (11+ copies on this host and the desktop .131); seats past 10 and `kMaxPlayers`; the rotation / on-stage cap.
- 16 Dec, regression (reg1: mp_team_preset, mp_cpu_lineup, mp_teams_mode, mp_ffa_group_picks PASS; mp_ffa_own_session FAIL).
  - Two fixes from it, so the own-room code only acts when there are overflow members:
    - the member id in the join is used only then: the other paths expect seat numbers in the party lists;
    - "fewer room members than humans" now compares with `psp_adhoc_group_size()`. `total` counts CPU seats.
  - mp_ffa_own_session's round-2 failure: the round was booked for the wrong side (tag-team.md "The round's booking"; fixed, `PSPRECOMP_TAGTEAM_FINBOOK_OLD`, checks `mp_ffa_leftnew`, `mp_ffa_rematch_lone`).
  - mp_room_overflow PASS again (ro6).
- **16 Dec, hidden Party Select quick win (FASTPS, `PSPRECOMP_TAGTEAM_FASTPS_OLD`).** Before, each copy posted its own type-1 join to the host one at a time. Once all were placed, retail waited out a 10 s countdown before the room locked, which is why the "loading" screen sat there ~5 s.
  - Now the game host (member id 0) posts the type-1 joins for every unplaced room member at once ({id, id&1}). As soon as the result code says all are placed (0), it posts the type-3 lock (no 10 s countdown). The other copies post no join of their own.
  - Players screen -> picks enabled: ~5 s -> ~0 s.
  - Checks: mp_team_preset gained "posts no join of its own" + the two host `[FASTPS]` lines (FASTPS_OLD fails it). mp_room_overflow, mp_cpu_lineup, mp_ffa_group_picks and mp_ffa_own_session pass.
  - mp_teams_mode failed once with 0 hits at all (not a same-team hit: the CPUs didn't land a hit in the window; reg1 passed with only 1 hit). Reruns: two with FASTPS passed (2 and 6 hits), and one with FASTPS_OLD passed (4). So it is intermittent: the hits check needs at least one hit in the window.
  - The full removal of the step (write the party record on every copy, skip the screen) is not needed for now: the step costs no visible time any more.
- **16 Dec, harness for 10+ humans.** `mp_menus.py --n` now takes up to 12 copies (A-L; copies past the 8th get ports outside the slot's range). With `--remote N`, the last N copies run on the desktop (`xdev_test.XCopy`), and every copy goes through a local relay room (internet mode).
  - Smoke rm1: 4 copies (C, D on the desktop), Teams 2 v 2 to the lock-step battle; NETSYNC 0 mismatches on all four (776-2897 frames compared).
  - The remote copies' screenshots stay on the desktop (shot errors in the log are harmless).
- **16 Dec, 11 / 12 humans (h11, h12) and two fixes.**
  - h11 (7 copies here + 4 on the desktop): everyone, the overflow member K included, joined the room and the battle group. Every copy then stuck on retail's "Preparing for online battle...".
    - Cause (runtime, generic): D's first non-blocking PTP connect was still in its handshake after the runtime's 1.5 s wait, so it got "would block". The game took that as a failure and opened a new socket to the same port without closing the old one. Both handshakes completed, so the host's game accepted 28 links instead of 27 (D's port 100 twice) and never went on.
    - Fix (`PSPRECOMP_ADHOC_PTP_ADOPT_OLD`): the new socket takes over the abandoned one (its connection id; its state when the handshake already finished), so the peer sees one connection. Check `mp_ptp_reopen` (test aid `PSPRECOMP_ADHOC_PTPCONNECT_WOULDBLOCK_TEST=1`: the first non-blocking connect to each port would-blocks).
  - h12 (8 + 4, two overflow members K, L): the room, battle group, players screen and picks all opened on all 12. Picks stopped at copy D: the players screen had only 4 human rows (A, B, L, C).
    - Cause: human rows come from retail's setup rows. The host's lobby size (Teams, 4) gave 2 rows per party, and retail's row table holds at most 5 rows per party (10 in all), so an overflow member never owns a retail row.
    - Next step (plan step 3): with more humans than retail's rows, seats come from the beacons (rid / picks) and the start from our own tables, not retail's setup rows.
  - Room screen page 2 (user: "retail screens sized for 10 never see more than 10: can we modify them so the host can see all players including overflow"; `PSPRECOMP_TAGTEAM_ROOMPAGE_OLD`).
    - Retail's ten slots can't grow: the room record is ten 0xF0 cards and goes to every member as it is.
    - So members past the ten get a page 2 of our own in the retail slot look, numbered 11-20, with nickname and card icon. R shows it; L or any other button goes back. A pill at the right of the "Customize" header shows "R 11-n" / "L 1-10".
    - Overflow members flag themselves in the beacon (byte 3 bit 1, plus the icon in bytes 22-23), so the host and every member draw it.
    - mp_room_overflow checks it on the host and a member (rp1 PASS).
- **16 Dec, player count on the room screen** (user: "can you also put a count of total connected players on that screen somewhere" / "yes also show the number of players on clients"; behind `PSPRECOMP_TAGTEAM_ROOMPAGE_OLD` too).
  - Host: an "N players" pill at the title bar's right end, counting itself + held / accepted joins + overflow members (runtime `psp_adhoc_matching_room_count`; joins still pending count too, because the game accepts its room only at the start).
  - Members (overflow members too): retail never shows them the slots, only "Entered <host>'s room. Please wait while the members are finalized.". They get "Players in the room: N" inside that dialog, from the host's beacon (byte 3 bits 2-7).
  - Page 2 is the host's only (the slots are his screen).
  - Members waiting for the start count as in the room (`psp_adhoc_matching_joined`: REQ_OF too).
  - mp_room_overflow checks 4 players on the host and on member B (rp5 PASS). The ROOMPAGE_OLD run (rpo) fails the page and count checks.
  - Also (seats from beacons, in progress, `PSPRECOMP_TAGTEAM_SEATSBEACON_OLD`): in the Free-for-all / Teams lobby, every placed human and every overflow member is a seat (`players_sorted`), and the players screen takes up to `ffa_seats_max()` human rows (was 4).
- **16 Dec, 12 humans in battle (h12g).** 8 copies here + 4 on the desktop, 2 of them overflow members.
  - Room, page 2, battle group, players screen with 12 human rows, every pick, READY, DONE, then the lock-step battle.
  - Every copy builds "12 players, 2 teams: 0,1,0,1,0,1,0,0,1,1,1,0". NETSYNC 0 on A, B, G, K, L (1348-11947 frames).
  - Fixes on the way (`PSPRECOMP_TAGTEAM_SEATSBEACON_OLD`):
    - the players screen's human rows were capped at 4;
    - a member past a party's free setup rows (G: 4th of 5) got row -1 and could never pick. Now the Player Select opens on the member's own scratch row: retail refuses a row another member owns, so this machine clears it first, and the layout waits while the pick is open.
  - Harness: `--main-rights` takes "dN" (Down, then N Rights). The picker's top row does not wrap.
  - Open:
    - K and L (overflow) both took member 1's card at the start (they mirror B), so they claim member 1's rows: the stage showed A, L, B, K. Overflow members need their own ids (10, 11, ...) for seats and picks.
    - Then a long battle with low HP (as mp_teams12) to see every seat rotate in, and the check `mp_room_12`.
- **16 Dec, overflow members' own ids and picks (h12h-h12n, commit 03110974; `PSPRECOMP_TAGTEAM_SEATSBEACON_OLD`).**
  - An overflow member is room member 10 + its index among the overflow members (MAC order, never decreases). The index resets when the matching serial changes, so it no longer drops during the room-to-battle transition. The serial is read lazily: reading it inside the join hook (under the ad-hoc lock) deadlocked K in h12i.
  - Its game is the mirrored member's game, so its Player Select opens on the row whose owner byte is that game's own id. Retail opens no other row: K was refused in h12j/h12k. Its game column comes from the party lists.
  - Its pick lives only in its beacon (a party column holds five rows), so the players screen falls back to the beacon pick. Before, READY was refused with "pick a fighter first" (h12m).
  - Harness: an overflow copy's pick counts from "my MAIN pick". `--fight` now keeps attacking during the battle; its thread used to stop at the battle start, so h12h/h12n had no hits.
  - h12n: all 12 picked, READY, DONE, lock-step battle; "12 players, 2 teams" identical on all; NETSYNC 0 over 7764 frames.
  - h12o (with `--fight`): team B's 4 waiting fighters came in one by one on KOs (the KO order emptied), NETSYNC 0 over 47,845 frames.
  - New check `mp_room_12` (ext only, needs the desktop): r12a PASS (408 s); r12o with `SEATSBEACON_OLD` FAIL ("copy K: its pick is in its beacon").
- **16 Dec, FIGHTERS per player (ffa90778; `PSPRECOMP_TAGTEAM_FIGHTERS_OLD`).** User: "in preset game modes other than FFA, each player can have more then 2 fighters. the host should be able to set the limit".
  - Lobby row FIGHTERS in the Teams mode (and its 2 vs 2 / 3 vs 3 presets): 1-5 per player, default 2. Lobby byte 2 bits 1-3 (0 = the default, so an older host reads as 2). Saved as `tagteam_fpp`: four numbers since 27 Dec (custom Teams, 1 vs 1, 2 vs 2, 3 vs 3), so one mode's value never reaches another (`PSPRECOMP_TAGTEAM_FPPMODE_OLD=1` = one shared number). Test aid `PSPRECOMP_TAGTEAM_TEST_FPP=<n>`.
  - Picks 3-5 (6-bit character + 4-bit job each) go in beacon bits a Teams human never uses: bytes 16-17 (a second own CPU row's settings), bits 1-7 of bytes 5 and 29. They are read only while the limit is above 2.
  - Players screen: with the limit above 2, MAIN and TAG-IN get narrower and the picks show as face chips 3RD / 4TH / 5TH before the team pill. Fields 7-9: Right from the TAG-IN's job, Cross opens the game's Player Select (greying every pick taken), Square takes it back. Event action `pick 3` / `4` / `5`.
  - Battle: the order lists (`party_order`) take each player's tag-in (when no retail row holds it) and his picks 3.. after the record's rows, so the KO order, the bench, the tag-in menu and rotation bring them in like any row (`kOrderMax` 24, was 10).
  - The host's roster gets an 'X' tail: the limit and every player's main, tag-in, picks 3-5 and jobs. The roster record has no picks, and a player's beacon drops them before the host's snapshot, so the host keeps the last picks seen per MAC. In a battle every copy uses the roster's limit: fp6 desynced when a member's live lobby fell back to 2.
  - Harness `mp_menus.py --extra N` (event pick, then the picker walk; Right past a greyed-out fighter).
  - fp7 (Team 2 vs 2, limit 3, low HP): every copy picked 3; the 3rd picks of A, B and C came in on KOs (entries 4 and 5, chars 14, 16, 24), the same entries on all four copies, NETSYNC 0 (11455-22075 frames).
  - New check `mp_fighters_pp`: fpa PASS (482 s); fpo with `FIGHTERS_OLD` FAIL ("copy A: picked a 3RD fighter (none)").
  - Jobs for picks 3-5 (16 Dec): Cross on a filled 3RD/4TH/5TH chip opens the job drawer (event `job 3 <j>`); the job travels in the beacon and the roster's 'X' tail, and job_of_char uses it in battle (`[FIGHTERS] char C (pick 3) fights with job J`). fp8: char 24 came in with job 7 on all 4 copies, the same entries, NETSYNC 0. Opt-out `PSPRECOMP_TAGTEAM_XJOB_OLD=1` (default job); mp_fighters_pp now checks it.
    27 Dec: when two players bring the same character, each fights with his own player's job (`job_for_char` asks for the player the body is made for; `PSPRECOMP_TAGTEAM_DUPJOB_OLD=1` = the first player's with that character).
  - Pick race for picks 3-5 (16 Dec): `dissidia_tagteam_ffa_pick_conflicts` checks the 3RD/4TH/5TH picks too (the others' main, tag-in and extras); the lower member id keeps the fighter, the other copy takes its pick back. Opt-out `PSPRECOMP_TAGTEAM_XRACE_OLD=1`. Harness `--same-extra` (all copies pick the same 3RD at once); new check `mp_xpick_race`: xr1 PASS (the host keeps char 14, B and D give it up); xro with XRACE_OLD FAIL (three copies keep char 14).
  - Open: with many players and a high limit the free fighters can run out (the picker greys them all).
- 16 Dec, six on the stage with 6+ humans (`PSPRECOMP_TAGTEAM_STAGE6_OLD`):
  - 12-human Teams runs had 4 fighters on the stage although ON STAGE says "every seat (up to 6)". Two causes: the host set g_ffa 4 without CPU fill, and under rotation the second extra per side was dropped whenever retail's per-side count (mode byte, 2) was below 3.
  - Fix: with 6+ humans and no CPU fill the host sets six seats (g_ffa 6, 3 a side); under rotation the stage size alone decides the extras per side.
  - r12b (first half only, g_ffa 6 with the drop still there): 4 fighters spawned while every copy ran the 6-seat flags, and the copies split into two hash groups at frame 1594 (by the slot's 'is the player' bit). r12s with STAGE6_OLD: NETSYNC 0, fails only the new six-fighters check. r12c with both halves: PASS (380 s), 2 slots + 4 extras on the stage, NETSYNC 0 on all 12 copies.
  - `mp_room_12` checks the host's "free-for-all of up to 6" line.
- 16 Dec, order entries past 9 (`PSPRECOMP_TAGTEAM_ORDER32_OLD`):
  - `order_mark` marked entries 0-9 only (a party's rows). With 12 players a side lists 12+ entries, and FIGHTERS adds up to 3 a player, so entry 10+ never counted as fielded and could come in again. It now marks up to 31 (the bits of `g_order_used`), and `kOrderMax` is 32 (6 players a side x 5 = 30).
  - The late-spawn loop now stops at the extras table's size (`g_extra[10]`, no bound before).
    Since 29 Dec a tag-in that finds the table full takes the body of a fallen extra (`full_reuse` in `tagteam.cpp`: same actor block, stream pad and camera
    slot, the new fighter's own driver; log `[TTLOCK] ... the extras table is full: ... takes the body ...`). Before, that fighter never came in ("no loadable
    reserve member") and the match end waited for it. Opt-out `PSPRECOMP_TAGTEAM_FULLREUSE_OLD=1`.
  - A slot fighter that is already knocked out no longer counts as a forfeit (`slot_forfeits`): retail sets the forfeit bit on some knock-outs, and the
    false forfeit made later KOs run the match-ending finish. Opt-out `PSPRECOMP_TAGTEAM_FORFEITKO_OLD=1`.
  - Players screen: a player without a tag-in had its 3RD pick shown as the tag-in while its party had a free row, so a team mate's later pick changed "its" row
    and cleared its READY. Only a picked tag-in counts now. Opt-out `PSPRECOMP_TAGTEAM_XASTAG_OLD=1`.
  - New check `mp_order32` (Team 3 vs 3, FIGHTERS 5, 6 copies).
  - o32 (first run) never reached the battle: with 6 players x 5 fighters nearly every fighter is taken and the picker walk stopped on greyed-out ones. New test-aid event `xpick 3|4|5 <char>` (claims a free fighter by id, refused when taken) and harness `--extra-ev` (tries the next free char). The order check uses it.
  - o32c with ORDER32_OLD FAIL, the bug itself: entries 10 and 11 came in twice.
  - o32b PASS (650 s): entries 11 and 12 of side 1 and entry 11 of side 0 came in once each, the same 12 entries on all 6 copies, NETSYNC 0.
- 16 Dec, seats past 12 (`PSPRECOMP_TAGTEAM_SEATS16_OLD`, plan 4b):
  - The Teams mode holds up to 16 seats: `ffa_seats_max()` 16, the roster's seat cap `R.n` 16, `lobby_fighters` up to the seat max, and the lobby size's +16 bit in byte 5 bit 6.
  - CPU rows stay at 12 or fewer: their teams (beacon bytes 25-26) and the CPU plans hold 12. The ADD row hides at 12 CPU rows.
  - Order lists hold 32 entries, so with 8 players a side and a high FIGHTERS limit the last picks are left out (8 x 4 = 32 fits; 8 x 5 = 40 does not).
  - Harness: `mp_menus.py` names up to P (16 copies), remote UDP ports stride 64 per slot. New check `mp_room_16` (8 copies here + 8 on the desktop).
  - r16a: copies G-P never picked (the picker's top row has six free fighters); the harness's `--main-rights` now takes `dd<n>` (two rows down). r16b PASS (522 s; 4 copies here + 12 on the desktop, `TT_ROOM16_REMOTE=12`): all 16 picked, the same 16 seats, six on the stage, NETSYNC 0. r16o with SEATS16_OLD FAIL: copies M-P (no seat past 12) never got a row to pick on, so the battle never started.
- 16 Dec, final regression (in progress, handed over):
  - reg232b (baseline + #232 checks, stopped part-way): 48 checks passed. Most #232 failures were the harness: the FIGHTERS row is the lobby's last row, so `mp_menus --on-stage` (5 Ups from the bottom) missed ON STAGE. The walk now presses 6 (5 with FIGHTERS_OLD). Other failures, to rerun alone before blaming a change (host load 25 at the time): mp_teams12 (host screen not scrolled to rows 7-12), mp_room_overflow (one copy without a fighter), mp_team_stale_ffa, mp_ffa_own_session (also failed in reg1), mp_tag_menu (A alone in its room), mp_own_records, mp_rb_hold_lag, mp_rb_fx_block, mp_rb_ts_start.
  - The rerun is ready: `~/dissidia/rbqa1211/reg232c.sh` (the 64 checks not yet passed, list in `reg232c.list`; desktop 5 parallel, local 3; Gotify and `reg232c.done` at the end).

  - reg232c started 14:49. Findings so far (rerun alone pending):
    - mp_team_stale_ffa: the check was stale. Since the Teams preset, Team 2 vs 2 is lobby mode 3 + preset on the FFA engine, so the old asserts (mode 1, g_ffa 0, no [FFA] lines) cannot hold. It now asserts the host's `chosen: mode 3 size 4 (Team 2 vs 2)` + `Teams preset` line and two teams of two on both copies (same layout). TEAMSPRESET_OLD / OWNTEAMS_OLD runs keep the old asserts.
    - mp_teams12: roster B (the default players screen) scrolls by pixels and never printed `players screen: rows a-b of n shown`. It prints it now when the scroll settles (display order). The check takes rows 7-12 to 11-12 (roster B fits five or six rows, by the team ribbons). Not SEATS16.
    - mp_tag_rules, mp_ffa_own_session (and probably the other mp_tag_*): `mp_menus` crashed with KeyError 'rows'. `tt.state` answered `{"screen":false}` because the host's players screen was not up yet after the lobby rows. The harness now waits for the screen first.
    - mp_own_records: the own setup exchange (phase 1, the default) skips retail's PTP transfer and drops the received blocks when it ends, so the spike-0.3 compare saw 0 blocks. The measure now runs with OWNSESSION_OLD.
    - mp_room_overflow (real bug, 2f4af89f, `PSPRECOMP_TAGTEAM_OVFROW_OLD`): the overflow copy D picked char 24, but `ffa_inject_layout` builds the rows from retail's member list only, so D had no row. The own setup exchange used the game's id byte (the mirrored member 2), so D's row collided with C's. Now an overflow member (room member 10+k) gets a row in his beacon's party after its retail members, and `own_id()` is 10+k. ov1 PASS (D fights as char 24), ov1o with OVFROW_OLD FAIL, mp_room_12 PASS (full parties: overflow rows still go to the extras).
  - reg232c done (rc 1, 19 checks failed), reg232d reran them (9 passed). Further findings:
    - Port collisions (harness, d37ae76a): another session's copies on slot 21's ports joined our rooms (peers at 192.168.2.130:50968/50976 in mp_rotate_humans, mp_ffa_own_session, mp_ffa_dup_pick). The slot flock only covers runs that share this /tmp; `mp_slot()` now also test-binds the slot's UDP and debug ports.
    - mp_tag_neutral (real bug, 21a5acc3, `PSPRECOMP_TAGTEAM_TAGWAIT2_OLD`): the entrance wait and the neutral wait shared `g_tmenu_wait`, so after an entrance wait the neutral wait printed no line, showed no toast and got less time. The request now carries "waited for an entrance" (+16) and "neutral wait started over" (+32) in `g_tmenu_req` (already in the snapshot); the count starts over once. Test aid `PSPRECOMP_TAGTEAM_TEST_TAGENTR=<frames>` forces the entrance wait; the check sets 60. tn2 PASS, tn2o with TAGWAIT2_OLD FAIL.
    - mp_extra_lock_ffa: the FFA greys every taken fighter (15 Dec rule) and the tag-in cursor starts on the copy's own main, so C's tag-in (0 Rights) could never be picked. Tag offsets now 4,2,1. PASS.
    - mp_ffa_dup_pick: the own Player Select opens on A's own main, greyed, so the tag-in stays unpicked. The check now asserts the grey-out itself (A's main in the TAG-IN panel's taken list) and that A's rows differ. The taken list now honours FFADUP_OLD for his own main (it ignored it). dp1 PASS, dp1o FAIL.
    - mp_ffa_own_session, mp_rotate_humans: PASS once no foreign copies were on their slot.
    - mp_rb_hold_lag, mp_rb_fx_block, mp_rb_ts_start: fail on the suite's fps step only (rollback checks; standing rule: rollback-step fails are the other session's).
  - reg232f (16 checks, desktop + here): 10 PASS; the 6 failures each passed alone (reg232g, tm3): mp_tag_neutral, mp_tag_cpu_extra, mp_extra_lock_ffa, mp_room_overflow, mp_ffa_own_session, mp_tag_menu (its toast regex now takes two-word names, FERAL CHAOS). Left: the rollback suite's fps step in mp_rb_hold_lag / mp_rb_fx_block / mp_rb_ts_start (the other session's).
- 16 Dec, user test on the RP6 (host) + Pixel, APK dissidia_232.apk (8ed5dbbe), Teams mode. Logs: ~/dissidia/tt/desk_logs/232_{rp6,pixel}_{last,prev}.log (debug socket). NETSYNC 0 on both. Open items:
  - [x] Teams: the host is never asked for FIGHTERS before the players screen (it assumed 2); the lobby rows only come after everybody picked. User idea: the host's battle lobby first, while the members pick. Done (design confirmed by the user): in the Teams mode the host's Battle Lobby opens once when his players screen is first ready; the members pick meanwhile; closing it returns to the players screen; DONE opens it again before the go (`PSPRECOMP_TAGTEAM_LOBBYFIRST_OLD`, check mp_lobby_first).
  - [x] Teams players screen: a blank selection between fighters (roster B). Fixed: roster B draws no JOB pill for an empty MAIN / TAG-IN; Left / Right skip that field (`PSPRECOMP_TAGTEAM_JOBSKIP_OLD`, check mp_ffa_nav).
  - [x] Menus at ~10 fps, laggy input; must follow the menu fps setting (MENU_FPS=120 on the Pixel). Logs: players screen 12 fps (RP6) / 18 fps (Pixel), Mode Select 86; game thread logic avg 45 ms p95 93 ms, `[FFAFLASH]` overlay gaps of 100 ms. The desktop build does 85-115 fps (logic 0.9 ms), so it is device-side work on the game thread.
    Cause: the players screen (menu_layer, frame cache) at the devices' 4x scale was rasterised every frame (25 ms at 4x on this host, ~80 ms on the RP6): the hand bob (8 poses / 125 ms) and the row glow (16 poses / 100 ms) made ~40 distinct pictures, the cache holds 64 MB (7 at 4x), and a slow device saw a pose once (cached only when seen twice in a row). Fixed: the glow has 8 poses on the hand's 125 ms tick (8 pictures a second), a state seen before is cached, the cap is max(64 MB, 10 pictures) (`PSPRECOMP_MENUCACHE_OLD`, check mp_menu_cache at RENDER_SCALE 4: raster per second 16 old -> 0-2 new, plus a MENUFPS_VERIFY pass).
    Still ~10 fps on the devices (RP6 232c log: Battle Lobby 8 full rasters a second at 88 ms, drawn area 100%; Pixel players screen overlay every ~134 ms). Two causes: the hand's bob, the row light sweep and the breathing glow were drawn mid-frame, so the incremental frame redrew everything after them (and their 8-step animation looked like 8 fps), and MenuLayer's drop counter only grew, so after a few screen changes each dropped incremental frame paused the incremental path for 1920 frames. Fixed (MENULATE): `MenuLayer::late()` queues those parts with the layer state of the call and `publish()` draws them last, they animate every frame, and a new screen or 30 good incremental frames reset the drop count (`PSPRECOMP_MENULATE_OLD`, check mp_menu_late at 4x: 8 pictures a second old -> 80-119 new, each 0.5-0.9 ms, drawn area 0-12%). The first frame after a cursor move is still a full raster (88 ms on the RP6).
    Still slow on the RP6 after that (232d: players screen 100 ms frames; simpleperf on the device: 95% of the game thread in the CPU painter — float->RGBA convert 23%, picture scaling 21%, per-pixel band colours 19%, blending 12%, snapshot copies 9%). User: "all our menus should be on gpu". MENUGPU (`PSPRECOMP_MENUGPU_OLD`, check mp_menu_gpu): every MenuLayer published with publish() is a list of sprites, one per primitive keyed by its own parameter hash, painted once and composited by the render thread (`ge_draw_set_game_layer_sprites`); begin_raw / bake (rank_fx, spectate) stay CPU, Mode Select no longer bakes whole images. Host at 4x: idle lobby 0.25 ms / players screen 0.4 ms a frame, cursor moves in the lobby max 0.9 ms (old: 32-43 ms); battle HUD 0.26 ms avg (old 0.63).
    In sprite mode anything whose parameters change every frame is a new sprite every frame: what breathes is drawn with `MenuLayer::mesh()` instead (the players screen's row and Done glows, the pressed READY bar's; `glow_ring` / `glow_plate`, tagteam_menu.cpp). They were bands, about 24 new sprites a frame (RP6 at 120 Hz: 94-112 fps), and `late()` laid them over the CPU FIGHTER window. Emit them in place, not in `late()`, so that windows cover them (`PSPRECOMP_MENUGLOW_OLD`, check sp_menu_glow).
  - [x] Players screen: from ADD CPU TEAM, Right should reach DONE (now Down). Fixed: Left / Right go between ADD CPU TEAM and DONE (`PSPRECOMP_TAGTEAM_BTNLR_OLD`, check mp_ffa_nav).
  - [x] A tag-in should spawn where the tagged-out fighter stood. Fixed: the tag-menu swap rebuilds at the outgoing fighter's position (`PSPRECOMP_TAGTEAM_TAGPOS_OLD`, mp_tag_menu position line).
  - [ ] (part fixed: CPU fighters' tag-ins are in their team's line and a TEAM row shows the mates, `PSPRECOMP_TAGTEAM_RESALL_OLD`, mp_team_stale_ffa; the flashing is open) Reserve HUD: only shows tag-ins for 2 players; the team-mate's and the enemy team-mate's reserves are missing. It also flashes sometimes.
  - [ ] Tag-ins / levels: the humans fought at lv 100 with max HP 6999 (Kain, Onion Knight; the same 6999 for Vaan / Lightning / Kain in the earlier b5bbacae log), the CPUs at lv 105 with ~10300. Two different fighters with the same HP looks like no save equipment online. RULES was None at the start (it touched Official for a moment in the lobby and went back). Tag-out lines show a garbage BRV (brv 43713179).
  - [ ] TODO (user): the end of Feral Chaos's EX Burst still does not work; Jecht got stuck in the floor from it.
- 16 Dec, jobs (user: "jobs other than thief dont actually work, thief not right either"): the offline Free-for-all wrote the chosen jobs into the team records after the battle setup, so the two slot fighters (P1 / P2 mains) had no job effect (only extras / tag-ins did), and a Ninja slot fighter never got its filled assist gauge (retail's init does not apply it). Jobs now go into the records before the setup; the Ninja fill runs for slot fighters. Opt-out `PSPRECOMP_TAGTEAM_JOBSLOT_OLD=1`, check `sp_job_slot` (Monk effect 135, Ninja assist 10000, Thief 50% gauges on P1: PASS; all three FAIL with the opt-out). Debug aid `[JOBHIT]` (JOBLOG + JOBPROBE). Effects of all 16 jobs verified in the ability block for extras / rebuilds (JOBBUF).
- 16 Dec, party panel (FIGHTERS 3 and up; `PSPRECOMP_TAGTEAM_PARTYPANEL_OLD=1` = the face chips, per-player limits, no CPU picks 3..; check `mp_party_panel`). User: "fighter 3 is way too small and shows the wrong icon ... I cannot add 3rd fighter for cpu".
  - Players screen: MAIN / JOB stay full size, the TAG-IN column is a PARTY cell (mini faces cut from the middle of the strip, "+" for an empty slot, `PARTY n / cap`, ">"). Cross on the cell (or Triangle on any row the cursor reaches) opens the party panel: one full-width slot per fighter (number + label in the team colour, face strip, name, job pill). Up/Down slot, Cross pick / change (the game's Player Select), Triangle job drawer, Square take the pick back (3rd and up, the tag-in), Circle back. A CPU row opens read-only. Event verbs: `party open | cpu <k> | slot <n> | close`, `pick tag|3|4|5` (opens the panel first), `fpp <-1|1>`.
  - (27 Dec: 1 and 2 can always be chosen, they are per player; a team total smaller than the biggest team is skipped.) FIGHTERS from 3 up is a TEAM total (1 and 2 keep main + tag-in per player). Every member reserves his main; the rest is shared: A 1 + B 3 under a limit of 4. `team_budget` (tagteam.cpp) runs in the menus and in the battle: humans first, then the team's CPU rows take what is left (round robin, at most 5 each), so a CPU never crowds a human out. A pick past the team's budget is refused on the picker's own copy (toast, `[PARTYPANEL] refused`, event `ERR team full`); two members taking the last place at once, or a lowered limit, are trimmed by every copy the same way (the highest seat's last pick goes back). A team change that does not fit is refused with a toast (own team field, CPU team step). The host's FIGHTERS row never goes below the biggest team's member count and says why.
  - CPU rows' fighters 3..: planned from the host's seed like the tag-in (`cpu_plan_from`: picks come after every main / tag-in, from the end of the shuffled list so the old line-up is unchanged, humans' picks excluded); the battle's chain (`cputag_peek`) brings `count - 1` tag-ins in, keyed fid + 1000 * n. Nothing new travels: the seed, the humans' picks and the team model are on every copy already.
  - Players screen: a strip at the top right for everybody: FIGHTERS PER TEAM n, each team's used / limit, ON STAGE, tag-in rules. The team ribbons read `used / limit fighters`.
  - Faces (review): the portrait sits at the LEFT of the 128 x 32 strip (art rows 0-25, eyes near x 26); `pp_face` keeps x 0-80 and narrows around x 26 (the middle crop showed Golbez / Exdeath as dark costume). Text on this screen is 5.0 and up (PARTY 5.0, n / cap 6.6, panel header 6.4, its second line 5.6, hints 5.2, strip 6.2 / 6.0 with 5.4 at the least; slot labels 4.2). The ribbon counts were never drawn (the call sat inside a comment).
  - CPU edits (16 Dec, user: "allow people to edit the cpus on their team including removing fighters or the cpu entirely" / "adding cpus to your team is fine, allow it"): the host owns a table (`CpuEdits`, tagteam_lobby.h, 132 bytes: per CPU row a fighter cap, a character and a job per slot). A member asks the host over side channel 8 (`'C' 'R'` nonce op row slot char job, unicast, resent every 250 ms, 3 s at most, answer `'C' 'A'`); the host checks it against its own rows (the CPU must be on the asker's team, the character free, a basic job, the team budget, five seats are not offered) and applies it; the table goes to every copy as `'C' 'T'` on change and once a second, and to the battle as roster tail `'C'`. Only copies whose beacon sets byte 22 bit 2 get channel 8 (an older copy never reads it and its side queue would fill); with an older copy in the group, or `PARTYPANEL_OLD`, the table is off. In the line-up (`cpuedit_over`) an edited fighter takes its slot unless a human has the character; a line-up fighter it collides with moves to the next free character. The battle's job of an edited fighter comes from the table (`cpuedit_job_battle`).
  - 28 Dec: the host's panel opens on a CPU row in every mode (`cpupanel_old`): below 3 FIGHTERS it has main and tag-in, no "+"; Team 1 / 2 / 3 vs 3 fix only the number of CPUs and their teams (`CE_PRESET` for ADD and for removing the row), Cross opens the panel there. A member's pressed READY is `ready_bar` (retail's Enter Battle bar, a tick, a glow; `PSPRECOMP_TAGTEAM_READYLOOK_OLD=1` = green text on the plain plate).
  - UI: a member's cursor reaches the CPU rows of his own team and an ADD CPU button beside READY. On a CPU row the panel is editable for the host (any CPU) and the team's members: Cross change (own fighter grid, taken characters greyed) / add (the "+" slot while the team has a place, Random = the line-up's), Triangle job drawer (field 20 + slot), Square removes a fighter (the later ones move up), Square on the main (or on the row) asks "Remove this CPU?" first; the later CPU rows move up keeping their fighters, jobs and teams. Event verbs: `cpu set <k> <slot> <char|0> <job|-1>`, `cpu del <k> <slot>` (slot 0 opens the confirm), `cpu confirm|cancel`, `cpu add`, `cpu pick <k> <slot>`.
  - "More players than the limit cannot happen": a member whose team was never picked and is over FIGHTERS moves himself to the team with the most room; if every team stays full the host raises FIGHTERS to the biggest team (5 at most), with a toast. The host's ADD CPU TEAM puts the new row on the team in play with the most room (a new team when all are full).
  - Circle (user, RP6: "pressing O brings up the retail "disconnect" dialog box"): the players screen reads the pad one poll late and hands Circle to the game, so the Circle that closed the panel reached retail first. A Circle down while one of our panels / the job drawer is up is hidden from retail until released (`menu_pad_inner`; `PSPRECOMP_TAGTEAM_PANELCIRCLE_OLD=1`: old).
  - Proper menu (user: "I can see the retail group battle screen flash sometimes, dont let it do that. our menus should not "hide" retail menus behind it, this needs to be a proper menu"): while the online flow is up, the setup screen hook draws our background and title whenever none of our screens has a picture (between the players screen and the Battle Lobby, and under the Lobby); `ffao_off(.., keep)` keeps the players screen picture until the Lobby publishes. `prop_check` (setup tick) logs `[PROPERMENU] the retail setup screen was on screen under the online flow` when the retail list was up and nothing of ours covered it; only the game's own Player Select and the loading screens show. `PSPRECOMP_TAGTEAM_PROPERMENU_OLD=1`: old (tagteam_test mp_proper_menu fails).
  - Fixed 17 Dec (were "not done"): CPU jobs, the battle follows the players screen (`cpu_job_battle`: row k, slot q; main = low nibble, tag-in and picks 3.. = high nibble, a player's edit wins; the battle used the seat clamped to 0..3, the main job for a tag-in and a per-fighter counter in the records; `CPUJOB_OLD`). Rows 5-12 get their own jobs from the host's line-up seed (the beacon has jobs for four rows only; `cpu_row_job_from`, only when every copy knows the CPU edits bit; `CPUJOB12_OLD`). Empty CPU picks 3..: the line-up's back of the list ran out, the free list places (mains / tag-ins of rows that are not there) fill them; a Random add makes the host draw a free fighter, none left = refused with the reason (`CPURAND_OLD`). Checks `mp_cpu_jobs12`, `mp_cpu_pool` (test aid `TEST_CPUPOOL`), `mp_party_panel` (Random add).
  - Fixed 17 Dec (final review): in a group with an older build (no CPU-edits bit) the new copies used the new CPU-job rule and the battle split; the rule now needs every copy's bit, read once when the battle's plan is made (`g_cpuplan.all`; `PSPRECOMP_TAGTEAM_CPUJOBMIX_OLD=1`: old). Check `mp_cpu_jobs_mixed`.
  - Left as is (17 Dec ruling): a refused CPU edit shows its reason only to the person who asked (`ce_toast`). Nothing changed for the others, so they get no toast.
- 18 Dec, fighter role step 1 (branch `fighter-role-232`, work dirs ~/dissidia/work_f232a/b, runs ~/dissidia/f232/x1-x6):
  - Measured (`[XVIEW]`, `mp_menus.py --drive-test A,C`, `PSPRECOMP_TAGTEAM_TEST_STAGE_RULES=11,0` = Order's Sanctuary, few walls): the 3rd
    player's extra walks by its own camera controller (walk vs controller cos 0.95-1.00), which is a working lock-on camera on every machine
    (eye behind the extra, look-at on its target). The 17 Nov "looks at the origin" no longer holds. What the player SAW was the spectators'
    chase camera (`view_follow_frame`: 6.5 m back, 2.6 m up, eased; walk vs view cos 0.76-0.92). Lock-on worked (L changed the extra's
    target), but C's `[RETICLE]` lines and ring were the slot fighter's.
  - Cause (ghidra_out): retail has ONE local player per machine, actor +0x5B0 bit 2 plus its camera controller's +0x125. The battle setup
    sets both once with FUN_08B2EF44 on bs+0x54's slot fighter (08880000.c ~7535). Actor vtable +0x144 is FUN_08B2EF74 = bit 2 (read from
    the overlay bytes; Ghidra has no body). The camera manager FUN_08B3CA24 shows the controller with +0x125 (FUN_08B3B308, its only
    reader besides FUN_08B3CC50). The reticle FUN_08B41BDC and the camera scripts (intro / finish, 08b10000.c ~1306) ask +0x144.
    netplay.cpp already keeps bit 2 and the controllers' +0x124 word out of the hashes (viewer-side). On the 3rd machine bs+0x54 is the
    spectator's clamped 0, so retail made slot 0's fighter its local player. After a handover a fighter machine had the same problem.
  - Fix (`PSPRECOMP_TAGTEAM_LOCALPL_OLD=1`: old): `local_player_mark` moves both marks to the fighter this machine drives
    (`dissidia_tagteam_local_fighter`), off every other fighter; the view-only slot and chase cameras for a driven fighter go (spectating keeps
    the chase camera). Check `mp_extra_driver`.
  - Found on the way: camera.cpp `view_slot_frame` read the manager's per-slot records 0x30 apart; FUN_08B3CA24 steps them 0xB0 apart, so the
    old handover view (`dissidia_camera_set_view_slot`, now only under LOCALPL_OLD and `PSPRECOMP_TTLOCK_VIEW_SLOTCAM`) showed the wrong
    memory for every slot past 0. Fixed to 0xB0.

18 Dec, fighter role step 1 (follow-up): (a) the camera mark (+0x125) moved every frame undid retail's own intro shots on the slot
machines (+0x125 on the other slot at 2.8 s / 4.7 s): it now moves once, when the driven fighter changes; bit 2 is kept every frame.
(b) C's HUD drew both big panels on the right: the HUD places a panel left when FUN_089E968C(side) = "bs+56[side] is FUN_08842164()",
the first actor with vt+0x144 (bit 2), and an extra is neither slot. hudlocal_hook answers "side bs+84" while this machine's fighter is
an extra (PSPRECOMP_TAGTEAM_HUDLOCAL_OLD=1: retail). Both do nothing while the machine drives no one, so spectating stays as it was
(user: "we still need be able to spectate"). mp_extra_lock_ffa / _2v2 found the driver by the chase-camera line: they now also read [LOCALPL].

18-19 Dec, fighter role (HUD and six): (c) "COM" (Lightning's paradigm) showed under C's extra: the 089F character widgets are built once at battle
time 0 for their slot fighter and placed by its side; C's extra was on panel side 0 (bs+84 = the clamped 0), Lightning's side. hud_side(): the HUD's own
side is the extra's own game side (from the battle plan before the extra starts); hud_panel_fighter / hudlocal_hook / the lock indicator use it
(PSPRECOMP_TAGTEAM_HUDSIDE_OLD=1). Tried and dropped: writing bs+84 (mid-battle or at the plan) and answering the widgets' own test FUN_08A22CF0: the HUD
builds its frames and assist gauges at time 0 (FUN_08A22CA8 from 08A06ED8 / 08A1F9D4 / 08A082A4), before the plan exists, and the per-frame caller
08A06834 must agree, else both panels lost frames and gauges ("Assist bar was broken for both sides"). Left: the gauge under the extra's panel is the one
built for its side's slot fighter, the extra shows no assist orb; and (on every machine, before this branch too) a slot fighter's widget stays at its
panel position, so COM shows under a lock target on Lightning's panel (B locked on Tifa: COM). (d) Six humans: the second extra of each side was dropped
(rotate_on needs custom teams; fighters_per_side read 2 from the mode byte): PSPRECOMP_TAGTEAM_SIXFFA_OLD=1. mp_six_fighters.

### 19 Dec, fighter role (review fixes)

- A whole-branch review found that once an extra's machine loses its extra for good, retail's local-player mark stays on the parked body, so the game showed that body's camera. `local_player_mark` now hands the mark back to bs+0x54's slot fighter: the machine spectates as it did before the fighter role. Check: `mp_extra_ko`; opt-out: `PSPRECOMP_TAGTEAM_LOCALPL_KO_OLD`.
- These now follow the fighter this machine drives, not bs+84's slot fighter:
  - the HUD side of a slot fighter on the other side than bs+84 (`HUDSIDE_XSLOT_OLD`). No scenario was found that reaches it: FFA has no KO swap into a slot, and team mode gives the side-1 extra's machine bs+84 = 1.
  - the team-mate panel grouping while spectating;
  - the lock indicator;
  - the camera manager's foe (`cam_local_human`, `CAMHUMAN_OLD`).
- `lock_local_human` itself is unchanged: its tgt pick and lev_is_human feed battle state.
- Paradigm label (user: "Only lightning should have this"). Retail's per-frame panel step FUN_089E4EE0(panel) sets Lightning's label at panel +0x10 (COM / RAV / MED: frames 0x27-0x29 from her +0xD60) only while the panel's fighter is Lightning, and it never hides the label. Since our panel shows the lock target, the label stayed under any fighter shown after her, on every machine.
  - `parapanel_hook` hides the sprite (FUN_088D9CFC) while `hud_panel_fighter(side)` is not Lightning, and shows it again (FUN_088D9CD8) when she is back.
  - Retail's getter, reached through `call()`, answers the slot fighter there, so the hook checks `hud_panel_fighter`.
  - Check: `sp_paradigm_label`. Opt-out: `PARADIGM_OLD`.
  - Dead ends: the 08A0 widget holders (FUN_08A02300, kind 0 / 4), class 08A11A68 (never created in battle), and every FUN_08A22C78 caller.
- "You are targeted" marker on an extra's machine: `mp_extra_driver` now checks the [LOCKIND] audit. With `HUDSIDE_OLD`, C's marker counted the slot fighter as its own and lit 11 times without anyone targeting the extra; with the fix it lit none.
- Rollback and the camera mark: a re-simulated KO frame moves the mark again. The undo puts it back, and the re-run frame works out the same change from the battle state. Check: `mp_extra_ko_rb`, the KO frame 480 re-simulated. No code change was needed.

### 19 Dec, fighter role (extras feature-complete)

The user asked that extras (players 3-6) can do everything a slot fighter does. All runs: online FFA of 3 humans with tag on, C drives side 1's extra.
- Assist pick. An extra's assist was always the slot's retail assist file ("assist char -1 not available").
  - Cause: `xas_choice` read THIS machine's character data online, and char 27 has none there.
  - Each player's own pick is in his record in the lobby's party data table: set (+0x773) + 0xB8 = assist char, + 0xB9 = costume. The side records hold the same pair at +0xC8 / +4186.
  - `xas_choice` now takes it from there. Check: `mp_extra_assist`. Opt-out: `XASPICK_OLD`.
- Assist call. The Brave assist is L + Circle (HP assist L + Square), not R + Circle. The earlier notes that headless pads never call an assist pressed the summon chord.
  - FUN_08B321F4 asks the controller (actor +0x5A0, vtable +0x34, entry +0x10) for command mask (0, 0x40000).
  - With L + Circle the extra's call goes through (+0x5B6 = 05), and its own assist (char 9) lands hits on every copy. No fix needed there.
- Summon. A human-driven extra's R + Circle asked for nothing.
  - FUN_08B3526C sets the request bit (+0x5B3 bit 0x10) only when +0x12A9 is 1. Retail's step FUN_08A233AC sets that byte for the two slot fighters only.
  - `sumflag_hook` sets it for every started extra from his own stone and uses. Check: `mp_extra_summon`. Opt-out: `XSUMFLAG_OLD`.
- EX Mode (R + Square, actor +0x5B2 bit 2) and EX Burst already worked for the extra; `mp_extra_exburst` pins both.
- `mp_menus.py --press "<copy>:<s>:<mask>[,<mask>..]:<ms>[:<shot>]"` holds buttons; a comma list is a sequence (200,2200 = R, then R + Circle).

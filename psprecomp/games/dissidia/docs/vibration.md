# Controller vibration

Only what happens to, or is done by, the fighter this machine's player drives. `runtime/rumble.cpp` looks at the fighters at every gameplay frame end,
`runtime/rumble_detect.h` turns two looks into events (no game memory, unit-tested), `runtime/src/psp_rumble.cpp` plays the pattern. View only: the game state is
never written.

## Events

Strength is low / high motor before Settings > Controls > Vibration (the level) and the event's own slider. Lengths are in ms; priority decides which pattern
wins when two overlap.

| Event (settings key) | Trigger | Strength (low/high) | Length | Priority |
|---|---|---|---|---|
| Knocked out (`ko`) | your HP reaches 0 (also the fighter you just tagged out of) | fading roll, 1.0/1.0 to 0.3/0.2 | 620 | 1.0 |
| HP attack taken (`hp_taken`) | your HP falls and you are in a hit reaction, or a foe spent its Bravery | two thumps, 0.6-1.0/0.45-0.85, then 0.35-0.85/0.2-0.5 (by share of your HP) | 240-330 | 0.6-0.95 |
| Bravery broken (`broken`) | your Bravery falls to 0 in a reaction (or through armour) | three falling knocks, 0.8/0.5 to 0.3/0.15 | 405 | 0.8 |
| Bravery attack taken (`brv_taken`) | you lose Bravery to a hit; a hit while you are already broken | 0.35-0.6/0.45-0.75 | 70-110, at most one per 130 ms | 0.2-0.35 |
| HP attack landed (`hp_landed`) | you spend your Bravery and another fighter reacts or loses HP | punch and echo, 0.55/0.75 then 0.3/0.4 | 230 | 0.55 |
| Bravery attack landed (`brv_landed`) | the game moves Bravery to you for a hit, you gain Bravery that a foe lost | 0.3-0.5/0.4-0.65 | 55-80, at most one per 130 ms | 0.15 |
| Break bonus (`break_bonus`) | you gain 900 or more above your base while you are not being hit, and the other fighters show no matching hit | knock, 0.45/0.6 then 0.25/0.35 | 250 | 0.5 |
| EX Mode (`ex_mode`) | you enter EX Mode | rising swell, 0.15/0.1 to 0.8/0.7 | 440 | 0.7 |
| Your EX Burst (`burst_own`) | an EX Burst starts and you are the attacker | heartbeat, 0.6/0.35 and 0.75/0.45 | 820 | 0.85 |
| EX Burst on you (`burst_other`) | an EX Burst starts and you are the victim | two knocks, 0.5/0.2 | 380 | 0.5 |
| Assist call (`assist`) | your assist comes out | double tap, 0/0.4 | 165 | 0.3 |

## When nothing vibrates

- Outside a fight: menus, loading, intro, results. Pause, the Settings screen and a window without focus also stop a pattern that is running.
- Battle Replays, watched matches, CPU against CPU. Online without a fighter (watching, a fallen tag player).
- Other fighters' events: CPU partners, enemies, assists, extras, other people's EX Bursts.
- The keyboard is in use: nothing (a phone being touched vibrates itself). Another controller takes over: the old one stops.
- Online with rollback an event waits until its frame is settled, so a mispredicted hit is never felt and none is felt twice.
- Split screen: only player 1's controller vibrates (players 2 to 4 have none).

A Bravery hit is also told by the game's own transfer (`FUN_08AE6D2C`, 28 Dec): a foe whose Bravery refills in the same frame shows no loss, and the hit was not felt.
It also tells a hit on a broken foe from the rest of the break bonus.

## Switches

`PSPRECOMP_RUMBLE=0..3` level, `PSPRECOMP_RUMBLE_LOG=1` logs every rumble, `PSPRECOMP_RUMBLE_TRACE=1` logs what happens to every fighter.
Old behaviour, one each (`PSPRECOMP_RUMBLE_..._OLD=1`):

| Name | Old behaviour |
|---|---|
| `MATCH` | no check against the other fighters: Bravery refills, resets and rebuilt fighters vibrate |
| `GAUGE` | an assist call is read from the gauge's fall (the game also empties gauges by itself) |
| `ASSIST` | ... from a fall as small as 5 (the gauge's own drain) |
| `BURST` | every EX Burst vibrates |
| `WHO` | whoever the camera takes for the player, also in replays and CPU fights |
| `CONFIRM` | online events play at once and again when rollback re-runs the frame |
| `STOP` | pause, settings and lost focus do not stop a running pattern |
| `DEVICE` | the pad vibrates also while the keyboard or touch screen is used |
| `BRV` | the weak Bravery pulses |
| `PAID` | hits are told only by what the foe loses, not by the game's own transfers |

## Tests

`tests/run_rumble_detect_test.sh` (made-up fights), `tools/tagteam_test.py --only sp_rumble,sp_rumble_detect,sp_rumble_match` (the last one holds every
`[RUMBLE]` of a real fight against what happened, and every hit against an event).

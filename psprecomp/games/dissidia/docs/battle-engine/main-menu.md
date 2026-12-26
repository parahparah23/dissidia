# Main / Start Menu (the hub after the title screen)

Written 9 Dec 2026. Tags: **[C]** confirmed from code (Ghidra export of the menu overlay `~/dissidia/ghidra_out_menu`, EBOOT export `~/dissidia/ghidra_out`, overlay image `~/dissidia/work_tsgen6/OVL_MENU_APP.bin`, loaded at `0x089DD4C0`), **[G]** guess. Nothing was run.
**Address warning:** the menu overlay shares `0x089DD4C0+` with the battle overlay. Every `089Exxxx..08B5xxxx` address here is a **menu overlay** function; `0887xxxx-0891xxxx` are EBOOT. Labels are the real English strings from `~/dissidia/text_dump/mess_pk_start_menu_0.txt`, cited as `start_menu <section>/<index>`.
Companion docs: [menu-other.md](menu-other.md) (apps launched from here, return callbacks), [menu-comm.md](menu-comm.md) (Communications), [menu-quickbattle.md](menu-quickbattle.md), [scene.md](scene.md), [modes.md](modes.md).

## 1. The app object and its life cycle

* **Object**: static singleton `DAT_09AE6F00` (EBOOT .bss; the pointer lives in `DAT_089E75C4`, the "startMenu" argument everywhere). Built once by the EBOOT's singleton constructor `FUN_0887801C` (`FUN_089E0B0C(&DAT_09AE6F00)` + atexit `FUN_08992F6C`), the same way as the title app `DAT_09AE7070` (`DAT_089E09C0`) and the other app singletons. Ctor `FUN_089E0B0C`: `FUN_08864FF0(app+0x100, 1, 0x11177, 0x53)` (task block at `+0x100`) then `FUN_089E1BB0` (clears the persistent cursor, below). [C]
* The task block (`app+0x100`) is the engine's "scene task" pair: `FUN_0886503C(task, initFn, finishFn, 0)`, `FUN_088650A4(task)` = start, `FUN_08865088(task,0,0,updateFn,"Update")` = register the per-frame task, `FUN_08865158(task)` = end the task (runs the finish fn), `FUN_08865184` / `FUN_08865190` = pause / resume the Update task. [C]
* **Enter**: `FUN_089E0BDC(startMenu, 0)`: if `DAT_089D5F1F == 0` register `init = FUN_089E0B7C -> FUN_089E3DB8`, `finish = FUN_089E0BBC -> FUN_089E0CEC`, `FUN_088650A4` (start), `FUN_0886504C(task, app, 0x100)`. If `DAT_089D5F1F != 0` (the trial/demo build flag, set from `language.bin` or `FUN_089C6078 & 1`, `FUN_08867BD4`) it does not open the menu at all: it re-enters the **title app** (`FUN_089DE910(DAT_089E09C0, 0)` + `FUN_089DE94C`). [C]
* **Init `FUN_089E3DB8`** (1392 bytes): see section 3. Registers the per-frame task `FUN_089E0B9C -> FUN_089E0C68(app)` (name `"Update"`), which dispatches through the **state table** (section 2): table `0x089E75CC`, 21 entries of 8 bytes `{this-adjust (0), fn}`, index = `*(app+0x140)` (the state word is the first word of the 0xF8C-byte state block). [C]
* **Finish `FUN_089E0CEC`** (runs once when the task ends): frees everything (sub-heap, layout, message system, background object, sprite heap), then does the **launch switch** on `DAT_09B6D838` (section 5). `FUN_089E0D94` is a duplicate of the same switch (reads the target from `param_1 - 0x27C8`, i.e. the same global). [C]
* **Persistent menu memory** (survives leaving and re-entering, because they are globals): `DAT_09B6D830` = top-level cursor (category), `DAT_09B6D834` = sub-menu cursor, `DAT_09B6D838` = the launch target chosen (-1 = none), `DAT_09B6D83C` = "re-enter with the sub-menu open" flag. `FUN_089E1BB0` resets them to 0, 0, -1, 0 (called from the ctor); `FUN_089E1014(startMenu, n)` sets cursor = n, sub-cursor flag = open (`D830 = 2, D834 = n, D83C = 1`, used by the Communications screens so they return to the Communications column, menu-comm.md). [C]
* Net layer: `FUN_089E3DB8` begins with `FUN_0890E704` (net teardown: `sceNetTerm`, unload modules `0x100/0x101`) and `DAT_089D8140+0x1C &= ~1`. Returning to the hub always shuts the net layer down; every Communications launch calls `FUN_088ECF90()` (unload `0x303`) + `FUN_0890E61C()` (net init) first. [C]

## 2. State machine (`*(app+0x140)`, table `0x089E75CC`)

All "common" work per frame is `FUN_089E1CA4` (header, clock, notification, network banner) and `FUN_089E1DD8` (animate the menu parts). The state block `S = *(app+0x140)` is 0xF8C bytes: `S+4` = flag word, `S+8` = layout-part set A (`FUN_088D38F0`), `S+0x408` = part set B (0x120 parts), `S+0x8B8` = 0x59 text/sprite handles, `S+0x8B4` = message system, `S+0xA28 / +0xA58` = cursor lists (top-level / sub-menu), `S+0xA2C` = top cursor, `S+0xA5C` = sub cursor, `S+0xA54 / +0xA84` = previous cursors, `S+0xA88` = open category (-1 none), `S+0xB1C` = launch-table index, `S+0xB20/0xB24` = dialog id / result, `S+0xB54..0xB60` = notification queue, `S+0xF64..0xF7C` = notification runtime. Flag bits `S+4`: 1/2 = fade-in done phases, 4 = intro animation finished, 8 = notification pending, 0x10 = profile flag `*DAT_089D726C & 0x400000` (Battle list variant B), 0x20 = `DAT_089D726C[2] & 4`, 0x40 = set at init, 0x80 = `*DAT_089D726C & 0x200000` (Collection list variant B). [C]

| id | fn | role |
|---|---|---|
| 0 | `FUN_089E4328` | **Setup** (normal build): cursor lists restored from `D830/D834`, layout parts, text, clock/play time, notification list; then state 1 (fresh) or **11** if `DAT_09B6D83C == 1` (return with sub-menu open, calls `FUN_089E5A04`). Prologus build (`DAT_089D5F20 != 0`) -> state **19** |
| 1 | `FUN_089E113C` | fade-in wait; runs 1CA4/1DD8; when `S+4 & 4` -> state 2 |
| 2 | `FUN_089E45E8` | **Top-level input** (7 categories). Prologus -> state 20 |
| 3 | `FUN_089E1464` | wait for the **save** to finish (`FUN_088AC9A8(DAT_089D712C)`), then state 4 |
| 4 | `FUN_089E12BC` | start fade-out (`FUN_08873D34 / 73DB0`), `FUN_088D54DC(app+0x144)`, -> 5 |
| 5 | `FUN_089E133C` | when `S+4 & 2`: free layout parts and the 0x59 text handles, free the message system (`FUN_0887B1F4`), `FUN_08885220(DAT_089D69E8)`, `FUN_088F0A78(1)`, -> 6 |
| 6 | `FUN_089E1428` | when the sprite loader is idle (`FUN_0887E718(DAT_089D6998) == 0`): `FUN_08865158(task)` = **end task -> finish fn launches the target** |
| 7 | `FUN_089E4A60` | **Sub-menu input** (Battle Mode / Communications / Collection lists) |
| 8 | `FUN_089E118C` | sub-menu closed: re-grey/enable the lower categories, -> 2 |
| 9 | `FUN_089E15F8` | **"Save and return to the title screen?"** dialog (`start_menu 0/58`): yes (`1`) -> `FUN_088AC8C8(DAT_089D712C, 1)` = start the save, `DAT_09B6D838 = 0` (title), -> 3; no -> `FUN_089E3710`, -> 10 |
| 10 | `FUN_089E16BC` | dialog close animation (`FUN_089E3768`) -> 2 |
| 11 | `FUN_089E14B8` | fade-in for "return with sub-menu open", -> 12 when the sub-menu parts are done |
| 12 | `FUN_089E1598` | wait for `S+4 & 4` -> 7 |
| 13 | `FUN_089E1704` | **launch an embedded sub-app** via the launch table (section 5.2): picks `S+0xB1C`, swaps the background object if the table's value differs, calls the table's enter function; -> 14 |
| 14 | `FUN_089E17F8` | while the sub-app runs (it overlays the hub, hub parts hidden): when the sub-app finished (`FUN_089E30F8`, `FUN_08885608(DAT_089D69E8, 0)`) restore parts -> 15 |
| 15 | `FUN_089E1930` | sub-app torn down (`FUN_0887E718` idle): restore cursors from `D830/D834`, re-enter the layout, `S+0xB1C = 0`, `S+4 &= ~3`, resume the Update task (`FUN_08865184`) -> back to 2 / 7 (via `FUN_089E2E84`, called through the sub-app's exit callback `FUN_089E0AC0`) |
| 16 | `FUN_089E1A64` | re-entry after a sub-app (`FUN_089E3BFC` re-queues notifications, `FUN_08A2B07C` recomputes PP-catalog unlock bits), -> 0 or 17 |
| 17 | `FUN_089E1B3C` | **Mognet mail**: `FUN_088705F0(DAT_089D5FB4)` start the mail viewer -> 18 |
| 18 | `FUN_089E1B74` | wait `FUN_0887066C == 0` -> 0 |
| 19 / 20 | `FUN_089E4E58` / `FUN_089E5140` | **Prologus build** menu (setup / input). Prologus copies the 7-row template `0x089E7118` over the live category table, 4 entries only (see 4.3) |

State 0 also starts with: if `FUN_0887059C(DAT_089D5FB4)` (moogle mail waiting: `FUN_088F47E0(0x14) > 0` and `FUN_0886F424`) the init `FUN_089E3DB8` sets the state to **17** instead of 0, so unread Mognet mail pops before the menu. [C]

### 2.1 Top-level input (state 2, `FUN_089E45E8`)

Per frame: `FUN_089E1CA4` (common), then input is ignored while the notification bar is up (`S+0x460/0x484/0x4B0` widget states != -1). Logical-pad tests use `FUN_088729A0(0)` -> pad object, vtable `+0x14`, masks in `0x089E7288..72A4` [C for the addresses; the pad is the logical pad, bit meaning G]:

| mask (`0x089E7xxx`) | value | action |
|---|---|---|
| `7298` | `0x4` | **confirm** (G: logical bit, circle/cross per region) |
| `72A0` | `0x8` | **cancel**: `D830 = 0`, SE 2, open dialog 0 ("Save and return to the title screen?"), -> state 9 |
| `7288` | `0x1000` | **shortcut "Customization"** (`start_menu 0/37`): `D838 = 0x11`, SE 1, state 4; launch = `FUN_08A86A2C(charaSelectApp, 0)` (character select with purpose 0 = the character list / customize) [C; button name G: 0x1000 is PSP Triangle if raw] |
| `7290` | `0x8000` | **shortcut "Calendar"** (`start_menu 0/36`): SE 1, `S+0xB1C = 1`, state 13 -> calendar sub-app (table row 1). Both shortcuts are `FUN_089E2B40` |
| none | | cursor move `FUN_088D688C(S+0xA28)` -> `FUN_089E5338` (move highlight, swap description via `FUN_089E2AEC`) |

Confirm on category `S+0xA2C`: if the category's entry is locked (`entries[catEntry].unlocked == 0`) -> SE 4 (buzzer). Otherwise (section 4 for the data):

| cat | label | action |
|---|---|---|
| 0 | Story Mode | `D838 = 1`, SE 0x11, state 4 (leave) |
| 1 | Battle Mode | open sub-menu list (`FUN_088D46E4(S+0xA58,0,0, 2 or 3)`, 3 when `S+4 & 0x10`), SE 1, `D83C = 1`, `FUN_089E23C8` (open animation), -> state 7 |
| 2 | Communications | open sub-menu list type 4 -> 7 |
| 3 | PP Catalog | `D838 = 0xF`, "launch-table" kind: `S+0xB1C = entry.launchIdx (3)`, -> state 13 (sub-app `UPLIST_MENU`) |
| 4 | Collection | open sub-menu list type 0 or 1 (1 when `S+4 & 0x80`) -> 7 |
| 5 | Data Config | `D838 = 0xD`, SE 0x11, state 4 (launch `FUN_08ABC158` = `LBTOP_MENU` app) |
| 6 | Options | `D838 = 0xE`, launch-table row 2 (`OPT_MENU`) -> state 13 |

### 2.2 Sub-menu input (state 7, `FUN_089E4A60`)

Cancel (`72A0`): `D83C = 0`, close animation `FUN_089E25BC`, SE 2, -> 8. Confirm: `D834 = sub cursor`; if `entries[ sublist[cur].+6 ].unlocked == 0` buzzer SE 4; else SE 1 and set `D838`, state 4:

| category | sub item | `D838` | launch (`FUN_089E0CEC`) |
|---|---|---|---|
| 1 Battle Mode | 0 | 2 | `FUN_08A97E34(qb, 0, 0, 0, 0)` **Quick Battle (1-on-1)** |
| | 1 | 3 | `FUN_08A97E34(qb, 0, 1, 0, 0)` **Quick Battle (Party)** (`start_menu 0/72`) |
| | 2 | 4 | `FUN_089E7DF0(arcade, 0, 0)` **Arcade Mode** |
| | 3 | 5 | `FUN_08A86A2C(cs, 1)` -> `FUN_089EF05C` = **Labyrinth** (see 4.4) |
| 2 Communications | 0 | 6 | `FUN_08A1B278(lby, 0, 0)` (LBY mode 0, class A) |
| | 1 | 7 | `FUN_08A6CF2C(DAT_08A6D710)` `MULTI_LOBBY` = **Group Battle** (`mess_pk_start_menu_0 0/70`; see menu-multilobby.md; the Online Lobby with 16 city lobbies is the LBY app, item 0) |
| | 2 | 8 | LBY mode 2 |
| | 3 | 9 | LBY mode 4 |
| | 4 | 10 | LBY mode 5 |
| 4 Collection | 0 | 0xC | `FUN_08A4AC64` (`FUN_08927458(DAT_089D8530)` + quest / replay list app `FUN_08A49BDC`, `mess_pk_creation_room`) = **Creation** |
| | 1 | 0xB | `FUN_08A42C84` -> `FUN_08A40FE0(DAT_08A457EC, -1)` (`mess_pk_collection_0`: Character Files, Summon Compendium, Chaos / Cosmos Reports) = **Museum** |

(Item 0 -> 0xC and item 1 -> 0xB is the code order; the on-screen order of Creation / Museum is [G].) For `D838`, 0 = title app (`FUN_089DE910` + `FUN_089DE94C`), 1 = Story `FUN_08A88EDC(storyApp, 0, -1)`, 0xD = `FUN_08ABC158(DAT_08AC4560, 1, 1, 0)` + `FUN_08ABC1D0(.., 0, 0)`, 0x11 = `FUN_08A86A2C(cs, 0)`, 0xE / 0xF / 0x10 / 0x12 = nothing in the switch (those were launched in-place via state 13, section 5.2). [C]

## 3. Init, heaps, scene (`FUN_089E3DB8` and `FUN_089E1034`)

Order of events (all [C]):
1. `FUN_0890E704` net teardown; `FUN_08844588(DAT_089D4960)` (free the previous battle-scene heap chain); `*(DAT_089D73B0+0x15) = 0`.
2. **Profile side effects of entering the hub**: if `*(DAT_089D712C+0x1DE00) > 99` then `DAT_089D726C[2] |= 4` (unlocks PP Catalog; the counter is written by Labyrinth `08A00xxx/08A10xxx` and lobby results, probably PP [G]); `*DAT_089D726C |= 0x800000` (flag "has seen the hub", also makes Party Battle / tutorial series `FUN_08B53D24` exit straight back here); `*(DAT_089D712C+0x3B948) |= 1`.
3. **Heap**: `FUN_089E1034`: `blk = FUN_0888204C(0x270800)`; `app+0x134 = blk`; `app+0x138 = FUN_0885C40C(blk, 0x270800, "START_MENU::BUF", 0x40)` = the app's sub-heap (the "app heap allocator": `FUN_0885C6CC(heap, size, 0, 0, 1, 0)` allocate, `FUN_0885C538(heap, ptr, 0)` free, `FUN_0885C488(heap)` destroy sub-heap, `FUN_0888208C(blk)` release block; see `menu-other.md` for the same pattern in other apps). Freed by `FUN_089E108C` in the finish fn.
4. **Background**: `app+0x154 = 0x7F`; `FUN_088D52AC / 5318 / 53BC (app+0x144, heap, 0xE1000)` set up the background scene object (background id `0x7F` for the hub; the launch table swaps it to `0x80` for the options app) [G on what the object is: a full-screen background / ambient scene object with a 0xE1000 working buffer]. Reset by `FUN_088D54DC` and re-created in `FUN_089E2E84`.
5. **Layout**: `FUN_088D1604(DAT_089D7830, 0)` then `FUN_088D00FC(DAT_089D7830, heap, 0x180000, 6, resTable, 0)` loads the UI layout set. `resTable` = `0x089E73E4` normal / `0x089E740C` Prologus: `menu/menu_pk_upper_start_menu_gim_0.bin` (+ `menu/JP/menu_lpk_upper_start_menu_gim_0.bin`), `..._seq_0.bin` (animations), Prologus: `..._prologus_gim_0.bin / _seq_0.bin`. A 0x40000-byte sprite heap `S+0xA1C` + `FUN_0887E630(DAT_089D6998, ..)` and a second 0x20000 one (`S+0xA20 / 0xA24`, `FUN_0887E74C`).
6. **State block** (0xF8C bytes) `app+0x140`; state initial 0 (or 17 if moogle mail waits).
7. **Text / message system ("mess_pk")**: `msg = FUN_0887B5A8(8)` (object alloc, `FUN_0887B1E4`) stored at `S+0x8B4`; `FUN_0887B260(msg, "text/JP/mess_pk_start_menu_0.bin" (Prologus: `..._start_menu_prologus_0.bin`), heap, 0)` loads the pak into the heap. Lookups: `FUN_0887B3EC(msg, style, group, index, args, nargs)` makes a string handle (a text object), `FUN_0887B500(msg, 2, id)` fetches a plain string. The pak has section 0 = labels (index list below) and section 1 = the first-boot help pages (`start_menu 1/0..15`, "Start Menu", "Welcome to DISSIDIA 012", "PP Catalog Unlocked!", "Modes Unlocked!", "You Got an Artifact!" ...). The 0x59 handles at `S+0x8B8` are bound to layout text parts by `FUN_088D3F7C / 428C`.
8. Layout parts: `FUN_088D38F0(S+8)`, `FUN_088D3B5C(S+0x408, 0x120)`; sound/BGM `FUN_088850EC(DAT_089D69E8, 6, 0x089E73D0)` + `FUN_08885340(DAT_089D69E8, 0)` (the byte list at `0x089E73D0` = `16 18 .. 14 0A ..` are sound group ids [G]).
9. **Variant flags** (section 4.2): from `DAT_089D726C[6] & 0x100` -> sets `*DAT_089D726C |= 0x200000` and `|= 0x400000`; patches `PTR_DAT_089E753C / 089E7584` to the A or B sub-menu list; `DAT_089E74A0 = (flags[2] & 4) != 0` (PP Catalog unlocked), `DAT_089E74A8 = DAT_089E7508 = DAT_089E7510 = 1`.
10. `FUN_089E2D58` (notification queue reset), `FUN_089E3118` (dialog id -1), `FUN_088F0A78(1)` (profile / date refresh, below), `FUN_08A2B07C(DAT_089E75C8)` (PP-catalog unlock bits: counts items via `FUN_08A2AD24`, sets `DAT_089D726C+0x9C` bits 4 / 8 / 0x10 when more than 0x1D / 0x31 / 0x45 owned, then walks the table at `0x08A2E8AC` {count?, id, flag bit}), `FUN_089E3BFC` (queue notifications, normal build only), finally `FUN_08865088(task, 0, 0, FUN_089E0B9C, "Update")`, `FUN_08883F78()`, `FUN_08883F64()`.
11. **Prologus only** (`DAT_089D5F20 != 0`): `FUN_089E3864` (reward table buffer `S+0xF7C`, size `DAT_089D76B0+8` words), `FUN_089E3928` (loads `not_resident_lot_reward_arcade_prologus.bin`; normal uses `..._customize_top.bin` in the same path but only on the Prologus branch of init), `S+0xF88 = 1`.

### Clock, header, network banner (`FUN_089E1CA4`, every state)
* `FUN_088F0A78(1)` (EBOOT): reads the PSP RTC via `FUN_088EFDAC(&DAT_09B698C8)` and compares to the stored date at `profile+0x1DE84..87`; if the day changed it runs the daily-bonus update (`FUN_088F08A8(0)`; `FUN_088F1E28(0)` when no bonus day is set). `FUN_088F1474()` = `profile+0x1DEE5` (Play Plan / bonus kind 0..2: shows the calendar bonus icon `0x18/0x19`), `FUN_088F1094()` = `profile+0x1DE89`, `FUN_088F0CE4()` = today equals the Bonus Day (`profile+0x1DE88` vs `sceRtcGetDayOfWeek`). `FUN_089E5C18` draws the bonus icons (up to 4 character slots from `FUN_088F10AC`, icons via calendar app `FUN_08AC496C(DAT_08AC7500, id)`).
* `FUN_089E2698`: play time `FUN_088ABA9C(DAT_089D712C)` clamped 0..35999999 s, drawn `HH:MM:SS` (`%02d`).
* `FUN_089E2C38 / 2CB0 / 2CD0` = `FUN_088FD928 / DC98 / CA30(DAT_089D7F90)`: the profile card (player name, level) object.
* Notifications: see section 6.

## 4. Entries, cursor and unlock data

### 4.1 Categories (table `0x089E7518`, 7 x 0x18 bytes, working copy; Prologus template `0x089E7118`)
Row layout (6 words): `{u16 partA, u16 partB, u16 partC, u16 partD, u16 entryId, u16 subHeaderPart | ptr0 (0x089E7524 col.), ptr1 (7528), subList (752C)}`; `partX` index the layout part table `S+0x408`; `entryId` indexes the unlock table (4.2); `subList` = sub-menu row list (4.3) or 0.

| cat | entry id | label (`start_menu`) | description line | has sub-menu |
|---|---|---|---|---|
| 0 | 0 | Story Mode (0/0) | 0/17 "Unlock gateways around the world map..." | no |
| 1 | 1 | Battle Mode (0/64) | 0/67 | yes (list `089E682A` / `089E6862`) |
| 2 | 2 | Communications (0/9) | 0/26 | yes (`089E68AA`) |
| 3 | 3 | PP Catalog (0/10) | 0/27 | no (launches `UPLIST_MENU`) |
| 4 | 4 | Collection (0/11) | 0/28 | yes (`089E6902` / `089E691A`) |
| 5 | 5 | Data Config (0/12) | 0/29 (player name, Play Plan, Bonus Day) | no (opens `LBTOP_MENU`, `mess_pk_label_0`) |
| 6 | 6 | Options (0/13) | 0/30 | no (launches `OPT_MENU`, `menu/JP/Option..`, `text/JP/menu_option.bin`) |

Labels for 0/14 Save Data, 0/15 Load Data, 0/16 Delete Saved Data exist in the same pak but the hub itself has **no Save/Load entry**: saving is automatic (4.5); the three strings are used by the Data Config / Options apps [G]. Names are by order and description text matching [G]; the category -> app mapping is [C].

### 4.2 Unlock entries (table `0x089E7488`, 0x12 x 8 bytes: `{u16 unlocked, u16 launchIdx, u16 partUnlocked, u16 partLocked}`)
Used by the highlight code (`FUN_089E21C8 / 1F0C / 5338`): locked entries get the grey part (`partLocked`, `0x48..0x4C`) and the buzzer on confirm.

| id | initial | set by init | meaning |
|---|---|---|---|
| 0 Story, 1 Battle, 2 Comm, 5, 6.. | 1 | | always selectable |
| 3 (PP Catalog) | 0 | `DAT_089E74A0 = (DAT_089D726C[2] & 4) != 0`; bit set when `profile+0x1DE00 > 99` | PP Catalog unlocked (`start_menu 1/3` "PP Catalog Unlocked!") |
| 4, 16, 17 | 0 | forced 1 (`DAT_089E74A8 / 7508 / 7510`) | lockable parts exist (`0x49 / 0x4B / 0x4C`) but this build always unlocks them |
| 10 | 1 | | has a locked part `0x4A`, never locked here |

`launchIdx` (word 2): 3 for entry 3 and 2 for entry 6 = launch-table row (5.2). Result: in this (non-Prologus) build the **only data-driven lock is the PP Catalog** (counter > 99). Mode unlocks such as Labyrinth / Museum ("Modes Unlocked!", `start_menu 1/12`) are expressed by the two **list variants** instead: `*DAT_089D726C & 0x400000` (Battle list B) and `& 0x200000` (Collection list B), both set from `DAT_089D726C[6] & 0x100` in init [C for the code, G that bit 0x100 of word 6 is the "story final battle cleared" bit]. Which rows differ is in 4.3.

### 4.3 Sub-menu row lists (8 bytes per row: `{u16 part, u16 partType (0x12 / 0x11), u16 header, u16 entryId}`, terminator `-1`)
* **Battle Mode A** `089E682A` / **B** `089E6862`: rows' entry ids `4, 3, 2, 4, 3, 2` (A) and `4, 3, 2, 1, 4, 3` (B). Cursor rows 0..3 are Quick Battle (1-on-1), Quick Battle (Party), Arcade, Labyrinth, so Quick Battle (Party) tests **entry 3** (PP unlock bit) in both lists and Labyrinth tests entry 4 (A, always 1 in this build) or entry 1 (B) [C data, G on what the semantic is; rows 4/5 are decorative parts].
* **Communications** `089E68AA`: ids `4, 3, 2, 1, 0, 4`; the five items test entries 4, 3, 2, 1, 0 (item 1 (Group Battle, MULTI_LOBBY) tests entry 3, i.e. **needs the PP bit** `DAT_089D726C[2] & 4`, item 0 tests 4) [C data].
* **Collection A** `089E6902` (2 rows) / **B** `089E691A` (4 rows) differ only in decoration parts.
Cursor types passed to `FUN_088D46E4(list, cur, 0, kind, ..)`: Battle 2 (A) / 3 (B), Communications 4, Collection 0 (A) / 1 (B). [C]

### 4.4 Labyrinth naming correction
`start_menu 0/2` "Labyrinth" is the app internally called colosseum: `FUN_089EF05C` (heap `CLSUM__BUF`, `mess_pk_colosseum_0`, whose first line is "Select a start point.", plus `mess_pk_dungeon_0` "KP Chance: ..."). The "Duel Colosseum" label used in [menu-other.md](menu-other.md) section 3.4 is therefore **the Labyrinth** (mode 7 / sub 2), confirmed by the real text. Entry path: sub-menu item 3 -> `FUN_08A86A2C(cs, 1)` (character select, purpose 1; `start_menu` D838 = 5) -> `FUN_08A874FC` -> `FUN_089EF05C(app, 0, chosenChar)`.

### 4.5 Save / load triggers
* **Autosave on leaving to the title**: state 9 "yes" -> `FUN_088AC8C8(profile, 1)` (no-op when the demo flag `DAT_089D5F1F != 0`, which also makes `FUN_088AC9A8` report done): clears `profile+0xEF8 & 0x2000`, `FUN_088AD460`, sets `+0xEF8 |= 3`, `FUN_088AC1AC(profile, 1, +0xEFC)` (write). State 3 waits for `+0xEF8 & 0x1101 == 0` and `+0xF00 == 0` (`FUN_088AC9A8`). The "Saving... do not remove the storage media" text is `start_menu 0/59`. [C]
* Battle results autosave elsewhere (`FUN_088AC8C8(profile, 0)` only saves when `+0xEF8 & 0x2000` is set = dirty).
* There is **no load path in the hub**; loading is in Data Config / title (the title's save-data screens). [G]

## 5. How each entry launches its app

### 5.1 Finish-switch launch (state 4 -> 5 -> 6 -> `FUN_089E0CEC`)
Table of `D838` in section 2.2 plus: 0 title app, 1 Story (`FUN_08A88EDC(DAT_08A8B7A8, 0, -1)`, heap names `mess_pk_story_mode_0`, `story/main_scenario_param.bin`, see menu-other.md section 3.1), 2 / 3 Quick Battle app singleton `DAT_08AA3F44` via the launcher `FUN_08A97E34(app, kind, a2, a3, flag)` (task init `FUN_08A98128 -> FUN_08A9D0E8`, finish `FUN_08A98148 -> FUN_08A9D72C`; kind -> battle mode table `0x08AA3F30` = {4, 4, 8, 5, 5}), 4 Arcade `FUN_089E7DF0(DAT_089E9D38, 0, 0)` (entry state 0 = from the hub), 5 Labyrinth via character select, 6..10 Communications (menu-comm.md sections 1-6), 0xB / 0xC Museum / Creation, 0xD Data Config, 0x11 character list. Scene-kind (battle mode) switching is *not* done here: every app calls `bs_set_mode` itself (menu-other.md section 1, modes.md).
After the hub's own finish fn there is no further hub work: each app is a task started with `FUN_0886503C / 4C / A4` as in section 1, and the hub object stays allocated (static) but idle (its state block and heap are freed in 0CEC).

### 5.2 Embedded sub-apps (state 13..15): launch table `0x089E71C0`
16-byte rows `{enterFn (task start), startFn(args), heapSize, bgId}`; state 13 calls `row.enterFn` and `row.startFn(app+0x13C-ish, FUN_089E0AC0 as exit callback)` and swaps the background object to `bgId` (`FUN_088D54DC`, `FUN_088D55AC`):

| idx | `enter` / `start` | heap | bg | app (heap name / text) |
|---|---|---|---|---|
| 1 | `089E3CC4 -> FUN_08AC47C4(DAT_08AC7500)` / `089E3CE4 -> FUN_08AC481C` | 0xBA800 | 0x7F | **Calendar** (`CAL_MENU`, `mess_pk_calendar_0`), reached by the 0x8000 shortcut |
| 2 | `089E3D60 -> FUN_08AB8080(DAT_08ABB9E4)` / `089E3D80 -> FUN_08AB80E4` | 0xBA800 | 0x80 | **Options** (`OPT_MENU`, `menu_option.bin`), category 6 |
| 3 | `089E3D18 -> FUN_08A29D0C(DAT_089E75C8)` / `089E3D38 -> FUN_08A29D64` | 0xBA800 | 0x7F | **PP Catalog** (`UPLIST_MENU`, `mess_pk_update_list_0`), category 3 |
| 4 | `089E3C90 / 089E3C98 -> FUN_08AF32D8(DAT_08B01CF8)` | 0xC8000 | 0x7F | Prologus-only customize app (`DAT_09B6CDA0` block) |

Each is a task pair registered on `app+0x100` of that app's own singleton; while it runs the hub's Update task is paused (`FUN_08865190`) and the hub only waits (states 14, 15). Return: the sub-app's exit callback `FUN_089E0AC0 -> FUN_089E2E84` sets state 0x10, frees the temporary heap `+0x13C`, rebuilds the layout and restores the old background.

### 5.3 Return-to-hub paths (who calls `FUN_089E0BDC(startMenu, 0)`) [C]
Title finaliser `FUN_089DE548` / `FUN_089DE668` (after the title / prologue app); app exits: `FUN_08A20F90` (LBY exit), `FUN_08A6D3A8` (MULTI_LOBBY exit, case 0), `FUN_08A874FC` (character select cancel), `FUN_08A89AD8` (Story finaliser scene kinds 0 / 1), `FUN_08A40C98` (Museum), `FUN_08A4AC94` (Creation list), `FUN_089E7BD0` / `FUN_089E8DCC` (Arcade), `FUN_08A9D72C` (Quick Battle prep finaliser, "not started"), `FUN_08AFA39C`, `FUN_08B53D24` (tutorial series), `FUN_08AB70BC` (online leave: net teardown + hub), `FUN_08ABBE74` (Data Config finaliser), plus EBOOT: `FUN_08889CDC` (default battle phase callback: `bs+0x50 >= 5` -> `FUN_08933C00` + hub), `FUN_0888A664` (leave handler 3), `FUN_088E9B44`, `FUN_08913364`, `FUN_089179B8` (map / event battle leave).
**`FUN_08A97FA4(app, mode, slot, sub, flag)`** is a different return: it re-enters the *Quick Battle prep app* (not the hub) after a fight: mode 5 -> `FUN_08A97E34(qb, 3, DAT_09B6F17C, slot, 0)` + `DAT_09B6F2A4 |= 1`, mode 8 -> kind 2, else kind 0. The hub is re-entered only when the prep app / a finisher decides so. Re-entering the hub restores the exact cursor from `D830 / D834 / D83C` (state 0 -> state 11 when a sub-menu was open), so the player returns to the item they launched. [C]
`FUN_089E1014` (Comm screens) writes `D830 = 2, D834 = n, D83C = 1` to force the Communications column. Entry from battle apps that cleared the globals starts at category 0.

## 6. Notifications / popups

Queue at `S+0xB64` (up to 0x100 `{type, arg}` pairs, count `S+0xB54`, read index `S+0xB58`), pushed by `FUN_089E2DA4(app, type, arg)` (sets `S+4 |= 8`). Producers: `FUN_089E3BFC` (normal build): `FUN_088C0B10(0)` -> type 0, `FUN_088C0B10(1)` -> type 1; `FUN_088C0B10(class)` is the EBOOT **unlock-chain processor** (table `DAT_089D7404`, 8-byte rows `{class, srcBit, dstBit}` over the profile bit array `DAT_089D726C`: if `srcBit` set and `dstBit` clear, sets `dstBit` and returns 1). Prologus `FUN_089E3A94`: types 2 (reward), 3 / 4 (per-item, `FUN_08AF880C / 8A04`).
Display `FUN_089E5E7C` (run from `FUN_089E1CA4` when `S+4 & 8` and no menu animation busy): a banner (parts `S+0x51C / 0x520`, states 2 / 4 / 6 / 7 / 8) with a message built by `FUN_0887B3EC(msg, style, 0, index, ..)` using the type table `0x089E7210` (16 bytes: `{u16 style, u16 textIndex, u32 duration?, .., u8 playSE}`):

| type | text (`start_menu 0/x`) | notes |
|---|---|---|
| 0 | 41 "New items added to the PP Catalog!" | SE flag 0 |
| 1 | 42 "Received mail from moogles!" | |
| 2 / 3 / 4 | Prologus pak (3/0x13, 3/0x14, 3/-1) | reward (arcade prologus lot) |
(Other strings `0/39..0/48` "A new tale has been added to Story Mode!", "Gained access to the Labyrinth!" are shown by the Story / unlock code, not by this queue [G].)
Dismissal: after a button press + 0.5 s (`500000` microseconds, `FUN_089C5FB8` = system clock) or automatically after 5 s (`5000000`); `FUN_088A18B0(DAT_089D6C88, 0/100, ..)` plays the SE. While a banner is open the top-level / sub-menu input (2.1) is blocked. The **first-boot help windows** (`start_menu 1/x`, "Welcome...", "Converting Save Data", "Modes Unlocked!") are shown by the title / profile code, not by the hub [G].

## 7. Dependencies (system pieces)

| piece | address | note |
|---|---|---|
| Scene task manager | `FUN_08864FF0`, `FUN_0886503C/4C/A4`, `FUN_08865088/158/184/190` | per-object task block at `+0x100`; init / finish / "Update" names are the engine's own |
| Sub-heap allocator | `FUN_0888204C/208C` (block), `FUN_0885C40C` (sub-heap named), `FUN_0885C6CC` alloc / `FUN_0885C538` free / `FUN_0885C488` destroy | heap name `START_MENU::BUF`, 0x270800 bytes |
| Layout / UI parts | `DAT_089D7830` manager: `FUN_088D00FC/0FD4` load, `FUN_088D38F0 / 3B5C / 3F00 / 3CF0 / 3EA0 / 44EC / 4664` parts, `FUN_088D9F5C` part state | |
| Sprite heap | `DAT_089D6998`: `FUN_0887E630 / E74C / E684 / E77C`, `FUN_0887E718` idle test | |
| Message system | `FUN_0887B5A8 / B1E4 / B260 / B3EC / B500 / B1F4 / BA5C` | pak `text/JP/mess_pk_start_menu_0.bin` |
| Pad | `FUN_088729A0(0)` logical pad, vtable `+0x14` pressed(maskLo, maskHi), `+0x24` secondary (repeat) | masks at `0x089E7288..72A4` |
| Cursor list helper | `FUN_088D46E4` (init), `FUN_088D688C` (read d-pad) | |
| SE / sound | `FUN_088D4BF4(id)` (1 move/ok, 2 back, 4 buzzer, 0x11 big ok), `FUN_088A18B0(DAT_089D6C88, id, ..)`, BGM `FUN_088850EC / 5340 (DAT_089D69E8)` | |
| Profile (`DAT_089D712C`) / progress bits (`DAT_089D726C`) | `+0x3B948` flags, `+0x1DE00` counter, `+0x1DE84..89, +0x1DEE5` date / calendar bonus, `+0xEF8..F00` save state | |
| Build flags | `DAT_089D5F1F` demo (hub bypassed, save disabled), `DAT_089D5F20` Prologus (separate states 19/20) | `FUN_08867BD4` |

## 8. Unknowns / open items
* Which exact logical-pad bits `0x4 / 0x8 / 0x1000 / 0x8000` are (confirm / cancel / triangle / square) [G].
* The meaning of `profile+0x1DE00` (> 99 sets the PP bit); the exact condition behind `DAT_089D726C[6] & 0x100` (probably "Story final battle cleared") and which sub rows A vs B hide; the Labyrinth lock is only seen as a list variant [G].
* Whether Quick Battle (Party) really needs the PP bit (entry 3 in both Battle lists) [C data, G semantics].
* On-screen order of Creation vs Museum; the roles of `start_menu 0/14..16` (Save / Load / Delete strings) and of `0/38` "Mognet" (state 17 / 18 opens the mail viewer `FUN_088705F0`, button not found).
* `FUN_08AF32D8` (launch row 4) and the Prologus states 19 / 20 were read only for structure.
* The Update-task name `"Update"` for the hub is stored at `0x089E7350`; the background object type (`app+0x144`) and the sound group list `0x089E73D0` meaning are guesses.
* Notification type table second word (`+4`: 8, 8, 8, 7, 5) is probably a display duration / SE selector, not verified.

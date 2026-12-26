# Communications menu apps (menu overlay): lobby app `LBY`, `MULTI_LOBBY`, hand-off to the battle

Written 9 Dec 2026 from the fresh Ghidra export of the **menu overlay** (`~/dissidia/ghidra_out_menu`, read with
`DISSIDIA_GHIDRA_OUT=~/dissidia/ghidra_out_menu python3 tools/gh.py ADDR`; note that export names are lower case hex, so `-g` regexes must be lower case) and the
overlay image (`~/dissidia/work_tsgen6/OVL_MENU_APP.bin`, loaded at `0x089DD4C0`, for vtables and tables).
Tags: **[C]** confirmed from the code read (address given), **[G]** guess. The menu overlay shares `0x089DD4C0+` with the battle overlay: every address
`0x089Exxxx..0x08B5xxxx` here is a *menu* function. EBOOT / shared functions (`0x0888xxxx-0x089Cxxxx`) are as in [lobby.md](lobby.md) and
[multiplayer.md](multiplayer.md). No text pak (`mess_pk_network_0`, `mess_pk_multi_lobby_0`) is available here, so **screen names are inferred from behaviour** [G];
the on-screen names the user knows from play ("Group Battle", "Online Lobby", "Create Room", "Search for a Room") are matched below only where the code allows it.

## 1. Entry: which start-menu entry runs which app [C]
Start menu (`FUN_089E4A60` region, items written to `DAT_09B6D838` at `0x089E0000.c:2401-2452`): the **Communications column** (category `+0xA88 == 2`, items 0..4) selects

| item | `DAT_09B6D838` | enter (`FUN_089E0CEC`, `FUN_089E0D94` is the same switch) | app / screen class |
|---|---|---|---|
| 0 | 6 | `FUN_088ECF90(); FUN_0890E61C(); DAT_09B6D848 = 0; FUN_08A1B278(lobbyApp, 0, 0)` | `LBY` app, mode 0, screen class A |
| 1 | 7 | `FUN_088ECF90(); FUN_0890E61C(); FUN_08A6CF2C(DAT_08A6D710)` | **`MULTI_LOBBY`** app (section 6) |
| 2 | 8 | same prologue, `FUN_08A1B278(lobbyApp, 2, 0)` | `LBY`, mode 2, class A |
| 3 | 9 | same, `FUN_08A1B278(lobbyApp, 4, 0)` | `LBY`, mode 4, class C |
| 4 | 10 | same, `FUN_08A1B278(lobbyApp, 5, 0)` | `LBY`, mode 5, class D |

(`FUN_0890E61C` is the net init of lobby.md section 1: `sceUtilityLoadModule`, `sceNetInit`, task `NETWORK_MANAGER__Update`. Every Communications entry calls it, every other start-menu
entry never does. `FUN_089E3DB8` (the start menu's own "enter") calls `FUN_0890E704` = net teardown first, so **returning to the start menu always shuts the net layer down**.)
Which item carries which printed name is unknown (texts not available) [G]. By behaviour (sections 3-4): item 0 / 2 open the room-based **Group Battle / Duel** lobby, item 1 is the
10-member **MULTI_LOBBY** ("Online Lobby"), item 3 and 4 are profile / record screens (class C, class D with "DISCOVER").
The `DAT_09B6D848` that these entries zero is the **lobby (group) number**, see 3.3.

## 2. The `LBY` app: object, tasks, glue states [C]
Singleton `DAT_08A23FF0` (app object `A`), started by `FUN_08A1B278(A, mode, x)`: sets `DAT_09B6D840 = DAT_09B6D844 = mode` (call with 7 means "return from a battle": mode 1, or 2 if the
previous mode was 2; call with 8 = mode 0 and `DAT_09B6D860 = 1`), `DAT_09B6D85C = x`, then registers the task pair `FUN_08A1B3CC` (init -> `FUN_08A20AE8`) and `FUN_08A1B3EC` (exit -> `FUN_08A20F90`)
and the per-frame task `FUN_08A1B40C -> FUN_08A1B1F0` (task name "Update").

* **Init** `FUN_08A20AE8`: heap `LBY__BUF` (0x270800, `FUN_08A1B33C`), big state struct **`S = A+0x154`** (0x25CD0 bytes), text pak `mess_pk_network_0.bin`, then `FUN_08A1CBC4` creates the net objects (below).
  `S+0xD84` = mode (`DAT_09B6D840`), `S+0xD88` = next screen, `S+0xD8C` = argument for it.
* **Per frame** `FUN_08A1B1F0`: jumps through the 10-entry member-pointer table `0x08A23FF4` indexed by `S+0xD7C` (the **app state**), then `FUN_08A1D0C4` (net poll, section 3.1).

| app state `S+0xD7C` | function | what it does |
|---|---|---|
| 0 | `08A1B42C` | start: build own profile row (`FUN_08A1C07C`) -> state 1 |
| 1 | `08A1B464` | create screen object `table[S+0xD84]` (table `0x08A23A84`, section 2.1) -> state 2 |
| 2 | `08A1B4BC` | step the screen (vtable `+0x14` returns a result code, 0 = still running); on a result: destroy it and switch on the code (2.2) |
| 3 / 4 | `08A1B6DC` / `08A1B734` | same as 1 / 2 but for a *sub-screen* `table[S+0xD88](S+0xD8C)` (result code ignored, back to 1 when done) |
| 5 | `08A1B7C4` | leave: wait until no dialog is open (`FUN_08A1D90C` not 1 / 3) and `FUN_08A1DA90` (room object not active), free the 27 text objects, -> 6 |
| 6 | `08A1B8C8` | wait for the save-data busy flag, then end the task (-> exit task `FUN_08A20F90`) |
| 8 / 9 | `08A1B938`, `08A1B9C0` | variant leave (text frees) and the system-error screen (`FUN_08AF3130`) |

### 2.1 Screen classes (factory table `0x08A23A84`, indexed by mode) [C]
| mode (`S+0xD84`) | class | size | vtable / step | states (table) | role [G] |
|---|---|---|---|---|---|
| 0, 1, 2, 7 | **A** `FUN_08A0E368` -> ctor `08A0E220` | 0x1330 | `08A11510`, step `08A0E2E0` (state `+0xFD0`, result `+0xFDC`, arg `+0xFCC`), 16 states `0x08A11E58` | `0E3C0 0C354 0C38C 0C3C4 0E674 0E98C 0C5B4 0D67C 0F1BC 108A4 10BA0 0D9B4 10F04 0DB90 0DD48 0DD88` | the **Online Lobby / Friend Cards** screen: lobby (city) picker, list of players found in the lobby (friend cards), per-player context menu, 1-on-1 / Party challenge, ghost battle. **Not** the Group Battle room (that is `MULTI_LOBBY`); see section 11 [C by text paks] |
| 3 | B `08A19774` -> `08A19638` | 0x17C0 | `08A1AB08`, step `08A196EC` (state `+0x10E8`), 4 states `0x08A1B1A8` | `18F7C 1A4A8 19258 19308` | **Friend Card Settings** editor (message, icon, ghost sets A..E, password): no net (`FUN_08A1CBC4` skips the net setup when `DAT_09B6D840 == 3`). Reached from the **Data Config / Options finaliser `FUN_08ABBE74`** (`FUN_08A1B278(A, 3, 1)`, the arg 1 makes the LBY exit return to `FUN_08ABC158(app,1,1,6)`), not from the Communications column (correction of the earlier "no static caller") [C] |
| 4 | C `08A25A38` -> `08A258F4` | 0x2900 | `08A28560`, step `08A259B0` (`+0x1E6C`), 4 states `0x08A28B24` | `26EC4 271B0 248DC 2498C` | **Artifacts** screen (item 3; toast types 0/1 = artifact messages, section 12.3) [G by toasts] |
| 5 | D `08A13F0C` -> `08A13DB0` | 0xF70 | `08A15A88`, step `08A13E7C` (`+0xC8C`), 16 states `0x08A15F90` | `1400C 12140 142AC 12184 14724 12214 122B4 14A0C 1230C 14D18 14F38 131B0 12374 1269C 12914 129B4` | **Communications** screen: send Friend Card / send Original Quest / import (sleep-mode exchange, texts `network 1/65-72, 1/157-162`) + **DISCOVER** (`FUN_08A12D1C` builds the `DISCOVER` object, section 5), checks the WLAN switch (`FUN_08A1D29C`) |
| 6 | E `08A17688` -> `08A17540` | 0xD90 | `08A181E0`, step `08A17600` (`+0xC80`), 4 states `0x08A18938` | `163E4 176E0 1663C 166B0` | **Friend Card viewer** for one entry (reached with result code 2; `network 1/171` "Currently viewing X's Friend Card") |

### 2.2 Screen result codes (`FUN_08A1B4BC`) [C]
`2` -> sub-screen `S+0xD88 = 6` (class E, state 3); `3` -> leave with flag `S+0xD80 |= 1` (= return into the character-select family `FUN_08A86A2C(app,3)`, see exit); `4` -> leave to the
start menu; `5` -> leave + `FUN_08A1DA4C` (stop the room object: `FUN_088F7988`, `FUN_08900BE4(DAT_089D8140)`); `6` -> `FUN_089E1014(startMenu, 0)`, mode 0, back to state 1; `7` -> `FUN_089E1014(…,2)`, mode 2
(also copies `DAT_09B6D840/44 = 2`); `8` -> `FUN_089E1014(…,3)`, mode 4; anything else (1) -> leave, and if `*DAT_089D7280 == 0` (WLAN switch off) `S+0xD80 |= 0x10`.
(`FUN_089E1014` only sets the start menu's cursor, so the Communications screens go back to the menu column they came from.)

### 2.3 Flags [C]
* `S+0x8E60` (**net flags**): bit0 room object alive / joined (`FUN_08A1D8E4` tests it), bit1 "I sent a join request", bit2 "incoming request popup shown" (`FUN_08A1DD64`), bit3 "connected, link up",
  bit4 "net session (`FUN_088F68E8`) started", bit5 **battle start requested (Group Battle)**, bit6 room list changed, bit7/0x400/0x100/0x800 dialog open / done, bit9 (0x200) "start in progress",
  bit12 (0x1000) "request snapshot valid", 0x2000 busy, 0x10000 "request denied".
* `S+0xD80` (**screen flags**): bit0 -> return into `FUN_08A86A2C(…,3)` on exit, bit1 -> **duel start requested**, bit2 popup done, bit4 WLAN off, 0x8000 dialog.
* `S+0x6968` net UI state (written by the listener callbacks): 0 idle, 1 waiting for a dialog, 3 in room / idle, 5 incoming request, 6 request sent (`FUN_08A1DAB0`), 7 connected, 8, 9 (start pressed, flag 0x20), 0xD error dialog.
* `DAT_09B6D858` = "battle start in progress" byte (set by `FUN_08A1C88C`).

## 3. Net layer glue in the `LBY` app [C]
### 3.1 Objects created by `FUN_08A1CBC4` (init, unless mode 3)
1. `S+0x6960` = heap block 0x31970 bytes, `S+0x6964` = **room object**: ctor `FUN_088F7834(room, listener = A+0x15C)` (lobby.md section 3: room class + facade; `+0x14C70` = the UI listener).
2. The adhocctl session `DAT_089D8360` gets a listener node (`A+0x16C`, vtable slot `+8` -> `FUN_08A20ACC -> FUN_08A1CA60(A, errorCode)`: stores the PSP error code in `S+0x25B80` and shows the system error dialog,
   `S+0x6968 = 0xD`; e.g. the PSP adhoc error `0x80410B03` is raised by `FUN_08A20414`).
3. `FUN_088F78B0(room, heap)`: creates the matching instance (`FUN_08909758` with the port from `FUN_0890E9BC`).
4. `FUN_088F6798()` (allocates the 0xDBDC setup block and the slot table, **and creates the battle net object `DAT_089D8364` via `FUN_0890E888`, owner `+0x1660 = &DAT_09B69AFC`**) and `FUN_088F707C(A+0x164)`
   (the UI's listener for the setup module: events 1..5 of the net object are forwarded by `FUN_088F70A8 / FUN_088F7108` to its vtable slots `+0x1C / +0x24`).
Per frame `FUN_08A1D0C4`: `FUN_088F795C(room)` (room update + `FUN_088F8984`), and if the room list changed `FUN_08A1CF60 -> FUN_08A1CD14` refreshes the UI rows.
Teardown `FUN_08A1D134` (exit task): `FUN_088F7920(room)`, `FUN_088F6860(flag)` with `flag = (S+0x8E60 & 0x20)` (battle start: keep the net object, setup block and slot table; otherwise
`FUN_0890E948`, free the block and table), unlink the listener node, free `S+0x6960`.

### 3.2 UI listener vtable `0x08A23410` (the room facade calls it; slot numbers = the facade slots of lobby.md section 1) [C]
| slot | thunk -> function | facade source | effect |
|---|---|---|---|
| `+0x0C` | `08A20998 -> 08A1C3FC` | `088F80A8` | `S+0x8E60 |= 1` (in a room); lobby number < 8: `FUN_08900BE4(DAT_089D8140)` (clear the rule record), >= 8: `FUN_08900B7C(DAT_089D8140)` (pick a random special rule from `FUN_0890115C(.,4)`, set record flag bit0, stamp the time) + `FUN_08A207B0(A,0)`; `S+0x6968 = 3` |
| `+0x14` | `08A209B4 -> 08A1C480` | `088F80E0` (search ended) | clear bit0 / 0x200; state 4 -> 1, 7 -> 8 |
| `+0x1C` | `08A209D0 -> 08A1C504(roomIdx)` | `088F8118` = matching event 2 (join request) | copy the requester's room entry (0x1270) to `S+0x7BE0`, name (0x18) to `S+0x25B64`, flag 0x1000 -> the room screen shows the accept / deny popup (`FUN_08A1CF60`: state 5) |
| `+0x24` | `08A209EC -> 08A1C5C4` | `088F8254` (event 3 leave) | clear bit1, state 3 |
| `+0x2C` | `08A20A08 -> 08A1C5F0` | `088F828C` (event 4 denied) | if bit1: `|= 0x10000` (shows "denied"), state 3 |
| `+0x34` | `08A20A24 -> 08A1C628` | `088F82C4` (event 5 cancelled) | clear bits 2 / 12 / 13, state 3 |
| `+0x3C` | `08A20A40 -> 08A1C654(idx, mac16, info)` | `088F82FC` (event 6 accepted / peer message: MAC, 8-char name, flag) | copy the host's room entry to `S+0x6970`, the 16-byte key (6-byte MAC + name tail + **byte 15 = "I am the lower MAC / host" flag**) to `S+0x8E50..0x8E5F`; if that byte is 0 copy two halfwords (the joined room's max / mode) to `S+0x25B5C`; clear bits 1,2,9,16; connected: `|= 8`, state 7 (or 3 if bit 9) |
| `+0x44` | `08A20A5C -> 08A1C7E8` | `088F8454` (event 7 established) | clear 0x200, open the "connection established" dialog (`FUN_088B1354(DAT_089D727C, 2, FUN_08A20688,…)`), state 1 |
| `+0x54 / +0x5C / +0x64` (**correction: these are not slots of this vtable; `0x08A23410` has only slots `+0x0C..+0x44`. `+0x54..` is address `0x08A23464..`, i.e. slots `+0x0C / +0x14 / +0x1C` of the second vtable `0x08A23458` = the setup-module listener `A+0x164`, see section 13)** | `08A20A94 -> 08A1C88C`, `08A20AB0 -> 08A1C8DC`, `08A20A78 -> 08A1C910` | owner events of the battle net object `DAT_089D8364` (section 13) | `1C88C`: clear bits 3,4 and set bit5 (**start**), `DAT_09B6D858 = 1`, state 9; `1C8DC`: clear 3,4, state 0; `1C910(code)`: dialog by code 0 / 1..3 (leave / lost), state 1 |
`S+0x8E5F == 1` therefore means **"this PSP is the host"** (lower MAC) and is used for `FUN_088F68E8`'s `ownId` and for the host flag handed to the battle (4.2).

### 3.3 Lobby number, room creation [C]
`FUN_08A1D964(A, n)` (class A state 0 / 4 / 5 ...): if no room object is active: `FUN_08A1CB58(A)`, `DAT_09B6D848 = n`, clear the room flags, **`FUN_088F8578(room, n)`** = the host creates the room, and `n` is the
**group-number argument of `FUN_089098DC`** = the number in the adhocctl group name `LOBBY%d` (lobby.md section 2): [C] it is `DAT_09B6D848`. The player chooses it in class A state 3/4: two selectors (`FUN_088D46E4`), index
0..15 (two columns of 8) and a page value `n >> 4`; the entries (see 2.1) zero it. `n < 8` plain lobbies, `n >= 8` lobbies with a **random special rule** (3.2 `+0x0C`) [C code, G naming].
Search / join (guest): class A shows the room list (`S+0x2BC0`, 25 rows of 0x24C, built by `FUN_08A21530` from the room entries), a join is `FUN_08A1DAB0(idx, flagBit0, character)`: `FUN_088F7A70(room, idx, &S+0x25B5C)` =
select-target with the guest's own block; `S+0x25B5C` bit0 = "group join", bit1 + `S+0x25B5E` = chosen rule / entry; state 6. The host accepts / denies from the popup (state 5).
Leaving / cancelling: `FUN_088F7B4C / 7B68 / 7B84` (cancel, start, stop matching), `FUN_08A1DA4C` stop the room (`FUN_088F7988`, `FUN_08900BE4`).
Start of the net session: `FUN_08A1DF84` -> **`FUN_088F68E8(&S+0x8E56, &S+0x8E50, 1, S[0x8E5F] != 1, 0, isNonFat && S[0x7BBC])`**: the peer key, the MAC, 1, `ownId = 0` for the host / 1 for the guest, flag 0,
non-fat flag (`FUN_089C5808`), then `S+0x8E60 |= 0x10`. State `FUN_08A1DE54`: stop the session `FUN_088F69F8` (`FUN_08906F6C`) when bit5 was set, wait until bit9 clears.

### 3.4 Rules / judgment chosen by the host [C code, G meaning]
The host's room screen (class A states 8, 12; `FUN_08A1D350 = DAT_089D8140+0x1C & 1`) toggles a **"judgment" variant** (text ids 7 / 8 / 9 / 10 depending on `FUN_08A1D350` and `DAT_09B6D859`).
The record is `DAT_089D8140` (the event / rule record, modes.md mode 10): `FUN_08900C04(rec, 7, ruleA, ruleB)` selects a type-7 rule from the table `FUN_088B37C0(7)` with the up-to-3 variants listed by
`FUN_0890119C / 089012BC`; `FUN_08A207B0(A, i)` does it for choice `i`. Bit0 of `rec+0x1C` = the variant flag that the battle reads (`bs_set_mode` mode 5 uses rule kind 6 when it is set, modes.md). It is also copied into the
setup block (`FUN_088F6D80` instead of `FUN_088F6A58`, 4.3). The same bytes are held in `DAT_09B6E052..055` of the party record (4.3).

## 4. Hand-off to the battle [C]
### 4.1 Leaving the lobby app (`FUN_08A20F90`, exit task)
* `S+0x8E60 & 0x20` (**online battle request, 1-on-1 or Party; named "Group Battle" here before the texts were read, it is not the Group Battle of `MULTI_LOBBY`**): `FUN_08A9CC78` (or `FUN_08A9CD44` when `S+0x25B5C & 1`) with the 0x1A-byte room name (`S+0x25B64`), the 0x1258 room block (copied `S+0x6970`, 0x24B x 8 bytes), the 6-byte MAC list
  `S+0x8E50..55` and `bVar10 = (S[0x8E5F] != 1)` = **"guest"**. They call `FUN_08A97E34(app 0x08AA3F44, kind 3, sub 0 / 1, guest, 0)` and store the room name in `DAT_09B6EFB8` and the MAC in `DAT_09B6F184..89`.
* `S+0xD80 & 2` (**duel**): `FUN_08A97EFC(app, word, name, 0xD4-byte entry)`: `DAT_09B6EFB4 = word`, name -> `DAT_09B6EFB8`, 0x1A8 bytes -> `DAT_09B6EFD4`, then `FUN_08A97E34(app, kind 2, DAT_09B6EFD4 != 0, 0, 0)`.
* otherwise: `DAT_09B6D85C == 1` -> `FUN_08ABC158(app, 1, 1, 6)`; else `FUN_089E0BDC(startMenu, 0)` (bit0 of `S+0xD80`: `FUN_08A86A2C(app, 3)`).
The room, setup block and slot table survive for the battle only in the first case (3.1 teardown).

### 4.2 The shared battle-prep app (`DAT_08AA3F44`, scene kinds) and the mode table
`FUN_08A97E34(app, kind, a2, a3, flag)`: `DAT_09B6EFB0 = kind`, `DAT_09B6F17C = a2` (if >= 0; "+460"), `DAT_09B6F180 = a3`, `DAT_09B6F450 = flag`. Table **`0x08AA3F30` = {4, 4, 8, 5, 5}** (kind -> battle mode), as in modes.md.
Kinds from the Communications apps: **kind 2** (`FUN_08A97EFC`, duel from the lobby) -> mode 8, **kind 3** (`FUN_08A9CC78 / CD44` sub 0 / 1 from `LBY`, `FUN_08A9CE10` sub 2 from `MULTI_LOBBY`) -> mode 5.
In the prep app (`S' = app+0x154`) `S'+0x81B4` flags: bit0 **online**, 0x20 1-vs-1 duel party, 0x40 group (5 slots per side), 0x80 "continue" (re-entered after a fight), 0x10 "setup sent",
0x1000 / 0x2000 transfer states. The party-setup object `P` (`app+0x894`, ctor `FUN_08AB7644`, called from `FUN_08A9C068` with kind 0 local / 1 duel / 2 group, `DAT_09B6EFB0` pointers and the six host MAC bytes) owns the net work:
 * ctor: `P+0x2C` flags (0x10 / 0x20 / 0x40 = kind), `FUN_088F707C(P+0xC)` (becomes the setup module's listener), `FUN_088F70A8 / 7108` (flush pending events), listener node `P+0x18` on `DAT_089D8360`; for online it
   creates an embedded **MULTI_LOBBY room view** (`FUN_08A6F940 / 08A6F998(P+0x14, name, DAT_089D8364+0xAE8, heap, macList, n)`, flag 4) so the room stays visible while the parties are chosen.
 * `FUN_08AB4930(P)`: after a fight (flag 0x80) `FUN_08907300(DAT_089D8364, 0x32)` = **ready barrier with a 50 s timeout** (lobby.md section 5), `P+0x30 |= 0x20`.
 * **`FUN_08AB78E8(P)`** (called by the prep screens `FUN_08A9E5E0`, `08A9F190`, `08A9F904` when `FUN_08AB5F14(P)` (flag 0x100 = the host / all parties confirmed) is 1): the **only writer of the setup-block header**, see 4.3.
 * `FUN_08AB5FA8` = `FUN_088F69F8` (stop session `FUN_08906F6C`), used on cancel (`FUN_08AA1C1C`).
Finaliser **`FUN_08A9D72C`** (prep app exit): `FUN_08A9C490`, builds the sequencer lists from the confirmed parties (`FUN_0891B8C0 / 0891B96C`), then
* not started (`cVar1 == 0`): kind 3 with `+460 == 2` -> `FUN_08A6CF2C` (back into `MULTI_LOBBY`); kind 2 / 3 -> `FUN_08A1B278(A, 7, 0)` (back into `LBY`); else start menu.
* started and online (`S'+0x81B4 & 1`): **`FUN_08AB74FC(iVar4)`** = `FUN_088F6FB0()` (sequencer init `FUN_0891B8C0(DAT_089D8508, &DAT_089CCDB8)` + `0891B96C`), `FUN_08889ED4(2, FUN_08AB74E0, 1)` (phase-2 / "leave" callback: **`FUN_08AB70BC` = `FUN_0890E704` net teardown + `FUN_089E0BDC` start menu**),
  `FUN_0888964C(bs, 5, slot, 0, 0)` and `FUN_08889808(bs)`: **mode 5** is hard-coded here, not taken from the table; `iVar4 = FUN_08AB47BC(P)` = the player's own slot.
* started and offline: `bs_set_mode(table[kind])`.
After the fight the EBOOT's default phase callbacks re-enter via `FUN_08A97FA4` (modes.md) with kind 3 (mode 5) / 2 (mode 8): the prep app then comes back with flag 0x80 and `FUN_08AB4930` re-runs the ready barrier.
The Party Battle result screen (`FUN_08B57A50`, `PARTY_BATTLE_RESULT`) has an online path (flag `+0x48 & 4`): `FUN_08907300(net, 0)` then waits; if the link is down for twice `DAT_089C9F54` it calls `FUN_08906F6C` and leaves.

### 4.3 Who fills the setup block [C]  (answers an item of lobby.md "Unknowns")
`FUN_08AB78E8(P)` runs on **every** member (host and guests):
1. For each of the 5 slot entries of the shared party record `DAT_09B6E056 + member*0x3A + slot*6` of the *own* side-table (`DAT_09B6E056`: 2 sides x (5 x 6-byte entries + 0x1A-byte **team name** + 2 pad) = 0x3A stride) whose first byte == own member id
   (`FUN_08AB6D58(P)+0x210`) and whose second byte (character id) is > 0: write the 0x1548-byte slot record with `FUN_088F6D80(side, slot, charId, seatCode, 0)` if `DAT_089D8140+0x1C & 1` (judgment variant: also copies the rule record `FUN_08900CBC`, byte `+0x774` = rule byte, `+0xA76 = 1`),
   else `FUN_088F6A58` (same without the rule data). `seatCode` (third byte of the entry) becomes slot byte `+0x1544`.
2. **Host only** (`own id == 0`), all through the EBOOT setters:
   * `FUN_088F6E20(&hdr)`: block `+0x000` u16 = **`(P+0x2C & 0x20) == 0`** (0 = duel, 1 = group; the "battle kind" `FUN_088F75FC` reads), `+0x002` u16 = **`DAT_09B6E050`** (party format byte of the party record: 0 / 1 / 2), `+0x004` u16 = `FUN_088F47E0(10) & 0xFF` (a per-id byte of the save, `DAT_089D712C+0x1DE04[10]`, or the id's table default; [G] a rank / level class) [C values];
   * `FUN_088F6E44(i, &entry)` for every member `i` (< 5, or 1 in a duel): **member entry** at block `+0x08 + i*0x15C` = `{u16 charIcon = FUN_08AB15EC(member,2), u16 P+0x80, u32 time (FUN_089C5FB8), 0x154-byte profile comment entry (FUN_0892A13C default, or the member's copy at P+0xAC + i*0x154)}`;
   * `FUN_088F6EB0(side, &name)` for sides 0 / 1: the 0x1C-byte **team name** record at `+0x6D4 + side*0x1C` (0x1A bytes from `DAT_09B6E056 + side*0x3A + 0x1E` + 2 zero).
3. Both: `FUN_088F6FFC(side, slot, member or -1)` for every (side, slot) (slot table), then **`FUN_088F6A24(0)`** = `FUN_089072DC(net, 0)`: start the setup exchange (state 8, lobby.md section 5) with timeout argument 0.
So the guests only upload their own slot records; the host additionally supplies header, member entries and team names [C]. Then the sequencer reads the block through source type 6.

## 5. DISCOVER (class C / D support) [C]
Class D allocates a `DISCOVER` heap (0x200000) and an object of 0x6B408 bytes: `FUN_08A28B74` -> EBOOT `FUN_08908960` (a **sceNetAdhocDiscover** session class, `FUN_08908A30 / 08908B58 / 08908C38 / 08908CD0 / 08908D30`, name string `DISCOVER`).
`FUN_08A2907C(obj, kind, ?, buf)` sends one of: kind 1 = own profile card (`FUN_088F58C4` profile record + the history list entries with `flags & 0xC == 0`: the same 0x1258-byte layout as the hello of lobby.md section 2, key u32 + 6-byte MAC + two `s16` per entry) , kind 2 = a caller-supplied 0xD61 x 8 = 0x6B08-byte buffer.
This is independent of the room code (own session, no `DAT_089D8364`).

## 6. `MULTI_LOBBY` app (start-menu item 1, the 10-member lobby) [C unless marked]
`FUN_08A6CF2C(A2)` (`A2 = DAT_08A6D710`) registers the tasks `FUN_08A6D284` (init `FUN_08A6CCA4`, heap `MULTI_LOBBY`, 0x270800), `FUN_08A6D2A4` (exit `FUN_08A6D3A8`) and the per-frame `FUN_08A6D2C4 -> FUN_08A6CFA8`.
Init: lobby object `FUN_08A6EB58 / 08A6EBDC` (0xA29C bytes: 16 lobbies x 0x970 info records, each = u16 count, s16 id, byte, 8 ASCII digits at `+0xB8C`, 10 member entries x 0xF0 (8-byte `FUN_08905848` handle + 0xE8 profile header `FUN_088F4B68` + flag)), screens
`FUN_08A745C4` (+0x148), `FUN_08A72428` (+0x184), `FUN_08A79C58` (+0x1B0, the screen manager `FUN_08A79D18 / 08A79E7C`), `FUN_08A6D718(DAT_08A6D7E0)` (shared list at `0x08A6D7E0`: it is the `FUN_08AB6D58` "current room" used by `P`),
`FUN_088F6798()` + `FUN_088F707C(A2+0x244)` (setup module and listener, same as `LBY`), listener node on `DAT_089D8360`.
Net: `FUN_08A6ED20(obj, host, id)`: **`FUN_0890E9BC()` port**, **`FUN_0890A4E0(room, DAT_089D8360, isGuest, max 10, port, 0x970, heap)`** (EBOOT class at `0x0890A4xx-0x0890AC..`: matching with room info record 0x970 bytes, max **10** members) and
the adhocctl group name **`MLOBBY`**: `FUN_0890A8C4(room, "MLOBBY", info, 0x970)` (host with the 0x970 record: members list + a random 8-digit tag from the LCG) / guest with a 0xF0 record (own player card; `FUN_08A6F76C` fills it via `FUN_088F58C4`).
Helpers `FUN_0890AA80 / 0890AB4C / 0890ABC4 / 0890ABE0 / 0890AC34 / 0890A470 / 0890A69C / 0890A984 / 0890ACD0 / 0890A7A8` = member list access, create / leave / event poll (`FUN_08A6F03C` copies the member entries, the lobby list of up to 16).
Exit (`FUN_08A6D3A8`, result in `A2+0x274`): `0` = back to the start menu (`FUN_08900C04` untouched, `DAT_089D8140+0x1C &= ~1`, `FUN_088F6860(0)` net objects freed, `FUN_089E0BDC`); `1` = start a battle: if `DAT_09B6E052 == 1`
`FUN_08900C04(DAT_089D8140, e053, e054, e055)` and `+0x1C |= 1` (judgment rule from the lobby), else clear; then **`FUN_08A9CE10(heap, ptr, 0,0,0,0)`** = prep app, **kind 3, sub 2** (`+460 == 2`): the net objects stay alive.
Returning from the fight / prep app without a battle comes back through `FUN_08A9D72C` (4.2). `FUN_08A6F998(obj, role, DAT_089D8364+0xAE8, heap, macList, n, continue)` is the **"MULTI_LOBBY_CONTINUE" room view** also embedded in `P` (4.2).

## 7. Disconnects, leave and watchers [C]
* Link lost during setup / ready: net-object owner events (lobby.md section 5: event 2 timeout, 3 ready timeout, 4 not ready, 5 connection lost) arrive at the listener installed by `FUN_088F707C` (`LBY`: `A+0x164`; `P`: `P+0xC`; `MULTI_LOBBY`: `A2+0x244`); `FUN_088F70A8 / 7108`
  flush the stored codes (`DAT_09B69B04`, `DAT_09B69B08`) once a screen is ready to show a dialog.
* In the lobby the PSP error / leave dialogs come from the adhocctl listener (3.1 item 2) and `FUN_08A1C910` (codes 0 -> "member left", 1..3 -> "connection lost" dialog, state 1).
* `FUN_08A1DDE8` (set `0x200`, and when the session is up and `0x8 / 0x10` hold sets `net+0x16E5 = 1` = **restart handshake**) is the "start" step while the link is being re-established; `FUN_08A1DEE8 / DF04` test the connected bits.
* **Watchers (members not fighting)**: the menu never distinguishes them: it puts *every* member into the slot table (`FUN_088F6FFC`); `FUN_08907000` (EBOOT, lobby.md section 5) derives fighters / watchers from the two fighter indices at fight start [C].
* Leaving a running match (pause menu "quit" / link loss in mode 5): battle-side hooks (multiplayer.md); the menu only sees the phase-2 callback `FUN_08AB74E0` -> `FUN_08AB70BC` (net teardown + start menu).

## 8. Unknowns of lobby.md settled here
| Unknown | Answer |
|---|---|
| Menu overlay lobby screens | this file (`LBY` app `0x08A1xxxx-0x08A2xxxx`, `MULTI_LOBBY` `0x08A6xxxx-0x08A7xxxx`, party setup `0x08AB4xxx-0x08AB7xxx`) |
| Who fills the setup-block header (`+0..+4`), member entries (`+8`) and side records (`+0x6D4`) | `FUN_08AB78E8` on the host via `FUN_088F6E20 / 6E44 / 6EB0` (4.3). `+0` = group flag, `+2` = party format byte, `+4` = `FUN_088F47E0(10)` |
| Group-number argument of `FUN_089098DC` | the lobby number `DAT_09B6D848` (0..15), name `LOBBY%d` (3.3). `MULTI_LOBBY` uses the fixed name `MLOBBY` |
| Channel 1 (port 0x65, `net+0xAE8`) | the **message channel of the room view `FUN_08A6F998`** (EBOOT `FUN_08904C08..089050F8`: 0x4000-byte buffers, 12-byte header + payload, per-member 0x1C-byte state, chained at `net+0x2D4`): lobby / room sync messages in `MULTI_LOBBY` and the prep screens while parties are chosen. Used between fights (sections 4.2, 6); not used by the setup exchange (channel 0) or the ready barrier (channel 2) |
| `FUN_0890A4E0` | the `MULTI_LOBBY` room class: matching with 10 members and a 0x970-byte info record (section 6) |
| Profile record fields | section 9 |
| Whether 0x1249 overlaps the second mask | not settled by the menu (it only copies the block) |
| `0x555` token | not touched by the menu |
| `0x08A11ED8` white screen in `multiplayer.md` | see section 14: one of four identical fade-done callbacks (`S+0xD80 |= 4`); this one belongs to class D. The recompiler missed it, and also `0x08A16010` (class E) and `0x08A24110` (class C) [C] |

## 9. Profile record (0x10A8 bytes, block `+0x08`), as read by the UI (`FUN_08A21530`, `FUN_08A1BF00`) [C copies, G meaning]
| Offset | Use |
|---|---|
| `+0x0C` u32, `+0x10` 6 bytes (+2) | key: id + MAC (UI row `+0x2BC4..CC`); compared by `FUN_088F5EA0` |
| `+0x1C` u32 | last-met time (sort key `FUN_08A1C208`), `+0x20` u32 second value |
| `+0x24` s16 | portrait / character icon id (clamped to `FUN_088CC22C()-1`), `+0x26` s8 background / title (clamped 0..7) |
| `+0x27` byte | flags: bit0 marked (favourite), bit1 / 2 / 3 -> row flags 0x10 / 0x20 / 0x40 (relationship kind), bit4 / 5 -> 0x200 / 0x400 |
| `+0x2C` u32 | 20 achievement / feature bits (UI array `+0x2DD4`) |
| `+0x30` 0x1A bytes | **player name** (13 UTF-16 chars) |
| `+0x4A` 0x98 bytes | **greeting / profile text** (up to 76 chars) |
| `+0xE4,+0xE6,+0xE8,+0xEA,+0xEC,+0xEE,+0xF0,+0xF2` s16 | **counters**: shown as `E4+E6` (cap 20000), `E4` (cap 9999), `E8+EC`, `EA+EE`, `E8+EA`, `F0+F2`, `F0` (each part capped 9999) [G: played / won totals, the second member of each pair = the counts since last upload] |
| `+0xFC` .. `+0xF54` (0xE58) | **party card**: 5 x 0x2D8 character cards (`FUN_088F51DC`: id, level, 4 equipment ids, ...), `+0xE28..` extra, `+0xE38` s32 count, `+0xE3C` 0x1A-byte **party name**; the single-character variant `FUN_088F51AC` |
| `+0xF54` 0x154 | comment entry (`FUN_0892A1E0` != 0 -> "has message", row halfword `+0x2C9A = 0`) |
Room entry (0x1270): `+0x1258` four words = rank-style counters from `FUN_088F6554` (copied to the row at `+0x2DE8..F4`; if the first two are non-zero the row flag 0x80 is set) [C], `+0x1268` state 1 = free, `+0x126C` valid.

## Open
* Superseded by sections 10-16 for the `LBY` classes; `MULTI_LOBBY`'s screens (`FUN_08A79xxx`) are in menu-multilobby.md (other agent).
* The member-entry halfword `FUN_08AB15EC(member, 2)` and `P+0x80`, the exact meaning of `FUN_088F47E0(10)`.
* The listener slots `+0x54..`: identified in section 13 (callers `FUN_08907608`, `FUN_08907AE4`, ... in the battle net object).

---
# Part II: the `LBY` screens (classes A..E), state by state

Added 9 Dec 2026 after the English text paks were extracted (`~/dissidia/text_dump/mess_pk_*.txt`, cited as `mess_pk_<name> entry/index`; the LBY text object is
`mess_pk_network_0` **entry 1**: `FUN_0887B500(S+0x88C, 1, id)`; entry 0 = trade / customize labels, 2 = job names, 3 = character names, 5 = quest names, 6 = help pages, 10 = config help). Sections 1-9 above stay valid except the
corrections marked inline (class roles, listener slots, mode 3 caller, item names). Tags **[C]** = read in the decompile, **[G]** = guess / naming from texts.
All addresses are menu-overlay functions. UI widget code is the engine's generic layout toolkit (`FUN_088D3CF0 / 3F00 / 428C / 44EC / 40BC`, `FUN_088D9F5C` = set animation of a part, `FUN_088D9CFC / 9CD8` = hide / show a part, selector object `FUN_088D46E4 / 688C / 484C`); I describe widgets only by their effect.

## 10. Which start-menu entry is which screen (with the real names) [C code, G on the label match]
`mess_pk_start_menu_0` 0/4 "Communications Mode"; labels 0/5 Online Lobby, 0/6 Friend Cards, 0/7 Friend Card Settings, 0/8 Artifacts, 0/9 Communications, 0/70 Group Battle; descriptions 0/22..0/26.
| item / app / mode | class | label by behaviour | description text |
|---|---|---|---|
| item 0, `LBY` mode 0 | A | **Online Lobby**: pick one of 16 lobbies (city names `network 1/15..1/30`), see the players in the lobby, exchange Friend Cards, challenge | 0/22 "Enter a room and engage in battles against friends." (the texts call a lobby a "room": `1/36` "You'll receive the Friend Cards of players in the same room") |
| item 1, `MULTI_LOBBY` | -- | **Group Battle** (10 members, Create / Search for a Room, Party A / B, Tournament / Round-Robin; texts `network 1/128..1/198`, `mess_pk_multi_lobby_0`) | 0/71 "Team up with friends to take part in party battles." [G label, see unknowns] |
| item 2, `LBY` mode 2 | A | **Friend Cards**: no net, same list from the saved history, only Info / Lock / Delete / **Ghost Battle** | 0/23 "View your Friend Cards and battle against ghost opponents." |
| item 3, `LBY` mode 4 | C | **Artifacts** (rename, history, sell, "can now be equipped") [G: its toast types are the artifact messages `network 1/122..1/126`, `6/24..6/32`] | 0/25 |
| item 4, `LBY` mode 5 | D | **Communications**: send Friend Card / send Original Quest / import (sleep-mode player exchange) | 0/26 "Enter Communications Mode or import Friend Cards." |
| (not in the column) mode 3 | B | **Friend Card Settings** (0/7, 0/24 "Change your Friend Card info. Your message and icon can be changed."), entered from Data Config (`FUN_08ABBE74`, section 2.1) | |
| mode 1 / 7 | A | return from a battle into the same lobby (section 12.1) | |
| mode 8 | A (mode 0) | same as mode 0 plus `DAT_09B6D860 = 1`: first state shows a system notice dialog (states 1-2) | |
The class factory `FUN_08A1B464` calls `table[S+0xD84](S+0xD84)`: **the constructor argument, and `ctx+0xFCC` in class A, is the mode (0, 1 or 2)**, not a free argument (generated code: `a0 = mode` is the callee argument).

## 11. Machinery shared by the five classes [C]
### 11.1 Screen object and context
Class object `this` (class A size 0x1330): `ctx = this+0x10` (`this[0x4C8]`), vtable `+0x14` = step function `FUN_08A0E2E0` (A) returning `ctx+0xFDC` (**result code**, 0 = keep running). Context of class A (B / C / D / E use their own offsets, same structure):
| ctx offset (A) | meaning |
|---|---|
| `+0x000` UI work heap / `+0x400` array of layout parts (anim objects) / `+0x880` array of 0x62 text objects | the widgets; parts are addressed by index (e.g. `+0x400[0x19]` row sets) |
| `+0xFCC` mode, `+0xFD0` **state**, `+0xFD4` "state to return to after a pane", `+0xFD8` **UI flags**, `+0xFDC` result, `+0xFE0` **pending result** (non-zero -> start the leave fade), `+0xFE4` pane kind to open next, `+0xFE8` pane param (1 = show the challenger's format) |
| `+0x1000` float (fade-in time from `DAT_09B47FD0`; non-zero -> fade-in with `FUN_08873D34`) |
| `+0x1010` popup flags (bit0 = row context menu layout loaded, bit1 = "party" level chooser, bit2 = "1-on-1" level chooser) |
| `+0x1014` / `+0x1018` lobby cursor (0..15), `+0x1040` / `+0x1044` column (0 = custom lobbies 0..7, 1 = preset 8..15) |
| `+0x106C` **player-row selector** (`+0x1070` cursor, `+0x1078` last index, `+0x107C` first visible); `+0x1098` / `+0x109C` context-menu selector (0..5); `+0x10C8` chosen level; `+0x113C` info tab 0..2; `+0x1140` entry index of the highlighted row (0x19 = none); `+0x1144` byte **menu-disabled mask** |
`S` fields used by the screens: `S+0x677C` visible row table (`s16` -> entry index), `S+0x6778` row count, `S+0x2BB8` flags (bit0 own row first, bit1 **hide offline cards**), `S+0x2BBC` entry count, `S+0x2BC0 + i*0x24C` row entries (`+8` u16 flags, `+0xA` icon, `+0xC` key, `+0x18` name, `+0x20` / `+0x22` ..., `+0x2DE8..F4` counters), `S+0x6930` caption-bar descriptor, `S+0x25B58` selected entry, `S+0x25B5C / 5E` challenge options (bit0 = Party, bit1 = level rule + index), `S+0x25B60 / 62` format shown in the accept pane, `S+0x25B64` opponent name (0x18), `S+0x25B80` last PSP error, `S+0x25B84` pending system dialog (-1 none, 0 / 2 kind, else error code), `S+0x25B88..94` pane kind / result / cursor, `S+0x25C50..5C` confirm dialog kind / result / cursor, `S+0x25C88..9C` toast queue, `DAT_09B6D859` byte = "offline cards hidden" toggle (initial 1).
Row-entry flags (`entry+8`, u16) as used by the UI [C use, G meaning]: bit0 valid, bit1 **own row / not actionable** (menu mask: only Card Info enabled), bit2 **card locked** (menu shows Unlock), bit3 **player present in the lobby** (challenge items enabled, Delete disabled), neither bit1 nor bit3 = saved card of an absent player (challenges disabled, Ghost / Lock / Info / Delete enabled), bit5 special icon set, bit7 **pending friend reward** (`FUN_08A1F8EC` converts it into toasts), `entry+0xDC & 1` -> mask bit 0x80.

### 11.2 Per-frame helpers
* `FUN_08A1E168` (`FUN_088D4EC4(S+0x6930)`) caption bar update, set with `FUN_08A1E144(id)` (`FUN_088D4E00`): ids 7 / 8 / 9 / 10 = the "display / hide offline cards" caption without / with rules, 0x12, 0x13 (class B), 0 (clear) [G text].
* BGM cues `FUN_08A1D4DC(code)`: class A `0x2004` (`0x200B` in mode 2), B `0x2008`, C `0x2009`, D `0x200A`, E none (`0xFFFF`) [C]. Fade: `FUN_088D54DC` + `FUN_08873D34(time, 3, cb, 0, 1, 2)` + `FUN_08873DB0(white)`; the callback sets `S+0xD80 |= 4` (section 14). `FUN_08A0C294` (A) = "fade finished and all UI tasks idle": `FUN_08A1E1A8`, `FUN_08A20378` (button-guide widget idle), `FUN_08885938 / 5988 / 5608` (BGM manager idle).
* `FUN_08A2028C(A, kind, ctx)` creates the **button-guide / help overlay widget** `DAT_089D7F90` (EBOOT `FUN_088FD928`, 0x1118 bytes, kinds 3 / 4 / 0x16 select the layout `%w`-style resources `0x2078 / 0x207F`); `FUN_08A20338` (= `FUN_088FDC98`) is its per-frame update and returns non-zero while it blocks input; `FUN_08A20358 / 20378 / 20398 / 203B8` = hide / idle query / show-hide guide parts [G].
* Pad (`FUN_088729A0(0)` and `FUN_08872088(0)`, vslot `+0x14(mask lo, hi)` = "pressed this frame"): logical bits **4 = confirm**, **8 = cancel**, 0x1000, 0x8000, 1, 0x10000, 0x20000 (physical mapping not traced) [C].
* Sound effects `FUN_088D4BF4(n)`: 1 = decide, 2 = cancel, 4 = error / disabled, 0x19 / 0x1A = list page down / up.

### 11.3 Toast queue (`FUN_08A1FBE0(A, type, p1, p2)`, consumer `FUN_08A22BFC(…, 0x2A, 0x19)`, table `0x08A23F38`: `{u16 msg, u16 nparams, u32 duration}`) [C]
Up to 4 queued, drawn one at a time as a message window; `FUN_08A1FCBC` re-positions it. Types and texts (`network 1/..`):
| type | msg | text |
|---|---|---|
| 0 / 1 | 123 / 124 | "<name>'s use has changed!" / "This artifact can now be equipped!" (class C) |
| 2 | 55 | "You've been challenged to an online match!" (dur 18; shown while a request popup is pending) |
| 3 | 56 | "The match was canceled." |
| 4 | 59 | "Received ghost battle results and <n> friend reward!" |
| 5 | 60 | "Your ghost record: <w> Wins <l> Losses!" |
| 6 / 7 | 57 / 58 | "Received <n> gil!" / "Received <n> PP!" |
| 8..14 | 115..121 | password accepted; card is now / no longer special; received player icon; obtained <item> (x2); Received Friend Card! (class B / D) |

### 11.4 Status panes (`FUN_08A22514(A, kind, ctx, widgets, texts, hideRow, number, param8)`; poll `FUN_08A22948`; close `FUN_08A1EC00` (play close anim) then `FUN_08A1ED38` (done?) -> `FUN_08A1EC38` (free)) [C]
Table `0x08A23DB4` (6 words per kind: row-preview, button mode, caption, text id, layout ptrs). Button mode: 0 = Cancel only (poll result 3), 1 = Yes / No (result 1 yes, 2 no, cursor `S+0x25B94`), 2 = OK (result 4), 3 = none (waits for a program event). Kinds:
| kind | text (`network 1/..`) | mode | used for |
|---|---|---|---|
| 0 | 37 "Connecting to lobby..." (caption 3 = "Cancel wireless") | cancel | A state 5 |
| 1 | 42 "Closing connection..." | none | A state 6 |
| 2 | 163 / 164 "Battle Format [Custom: <1-on-1 / Party>] / [Preset: <Lv>] Accept challenge and begin online match?" (variant picked by `S+0x25B60`: 0xD4 "1-on-1" / 0xD5 "Party", level text from `0x08A23928` = ids 210 "Lv 20", 211 "Lv 50", 214 "Lv 100") | yes / no | A state 10 (incoming challenge) |
| 3 | 38 "Challenging <name> to an online match!" | cancel | A state 9 |
| 4 | 40 "The challenge was canceled." | OK | A 9 / 10 end |
| 5 | 41 "Preparing for online battle..." | cancel | A 9 / 10 -> 12 |
| 6 | 43 "Wireless battle was canceled." | none | A 12 / 13 |
| 7, 8 | 65, 66 sleep-mode explanation (2 pages) | OK | D |
| 9 | 67 "Begin player exchange?" | yes / no | D |
| 10 / 11 | 68 / 69 "Searching for players to exchange with..." (sleep / awake variant) | none / cancel | D |
| 12 | 70 "Player found! Exchanging data..." | none | D |
| 13 / 14 | 71 / 72 "No data has been received / Data received: <n> Continue data transfer?" | yes / no | D |
| 15 | 42 "Closing connection..." | none | D |
Confirm dialogs (`FUN_08A1FD54(A, kind, ctx, widgets, texts, number)`, poll `FUN_08A23148`: 1 yes, 2 no, 3 OK; table `0x08A23FB0`): kind 0 `61` "Disconnect wireless and return to the Start Menu?", kind 1 `62` "Delete this Friend Card?", kind 2 `63` "You can't save any more Friend Cards!" (OK only; used when locking beyond the 8-card limit, `FUN_088F7D0C`).
System (OS-style) dialogs `FUN_088B1354(DAT_089D727C, kind, cb, 0, 0xA0)` / `FUN_088B1194(…, pspErrorCode, cb, …)`: text from the system pak (ids `0x21, 0x22, 0x23` for kinds 0, 1, 2, table `0x089D7270`; not in the dumped paks) [G: kind 0 = peer left / network notice, kind 2 = link lost / connection notice]. Callbacks set net flags: kind 0 -> `FUN_08A2044C -> FUN_08A1D264` (`S+0x8E60 |= 0x100` "done"), kind 2 -> `FUN_08A20688 -> FUN_08A1D280` (`|= 0x800`). Open flags: `0x80` kind 0 / error dialog, `0x400` kind 2. `FUN_08A20474` (re-)opens the pending one (`S+0x25B84`); `FUN_08A1D90C` condenses the four bits into a **dialog state** (0 none, 1 open, 2 open+done, 3 kind-2 open, 4 kind-2 done) that every state tests.

## 12. Class A (`LBY` modes 0 / 1 / 2): 16 states [C unless marked]
State table `0x08A11E58` (member-function pointers, step `FUN_08A0E2E0`). Transitions below are written `-> n`; "R=n" = result code n for `FUN_08A1B4BC` (section 2.2).
### 12.1 Overview of the flow
```
mode 0:  0 -> 3 (lobby picker) -> 4 -> 5 (Connecting to lobby...) -> 7 -> 8 (player list)
mode 1:  (post-battle) 0 -> 7 -> 8                       mode 8: 0 -> 1 -> 2 -> 3 ...
mode 2:  0 -> 7 -> 8 (offline list, no net)
8 --challenge--> 9 (Challenging...) --accepted--> 12 (Preparing...) -> 14 -> 15 => R=4 -> LBY exit -> battle prep (kind 3)
8 <--incoming request-- 10 (Accept?) --yes--> 12  (no / cancel -> 11 -> 7)
8 --Ghost Battle--> R=5 (S+0xD80 bit1) -> LBY exit -> prep app kind 2
```
### 12.2 States
| st | fn | what it does |
|---|---|---|
| 0 | `08A0E3C0` | **Init.** BGM 0x2004 (0x200B in mode 2); creates the UI (`FUN_08A1D540`, layout list `0x08A11528`), clears 98 text slots, hides nothing yet. Branches: mode 0 and **not in a room** (`FUN_08A1D8E4` false): `DAT_09B6D860 == 0` -> **3** (picker); the "notice" case (`DAT_09B6D860 = 1`, entered with arg 8) -> **1**. Mode 1 and not in a room: `FUN_08A1D964(DAT_09B6D848)` (re-join the lobby you left: **`FUN_088F8578(room, n)`** creates the matching room) + pane kind 0 "Connecting to lobby..." + fade-in -> **5**. Already in a room (returning from a battle) -> **7**. Mode 2: `FUN_08A1D8C0` clears the net flags (offline) and goes to 7. (If mode 1 and fade time set: fade-in.) |
| 1 | `08A0C354` | `FUN_08A205E4`: clear `0x100`, open **system dialog kind 0** (notice / network precaution, cb `FUN_08A2044C`) -> **2** [G: text unknown] |
| 2 | `08A0C38C` | wait until `FUN_08A20634` (flag 0x100 set by the dialog callback) -> **3** |
| 3 | `08A0C3C4` | **Lobby picker build**: layouts `0x08A11708 / 11838 / 11916`; two selectors (`+0x1014` 0..15 starting at `DAT_09B6D848`, `+0x1040` 0..1); `FUN_08A0BEF8` marks the current lobby (16 city buttons, anim 0x28 for lobbies 0..7 = "Lobbies for characters you've worked hard to make your own" (`1/34`), 0x27 for 8..15 = "Lobbies for preset characters" (`1/35`); names `1/15..1/30` Cornelia, Fynn, Palamecia, Sasune, Baron, Tycoon, Bal, Figaro / Midgar, Balamb, Galbadia, Esthar, Alexandria, Lindblum, Besaid, Zanarkand); fade-in -> **4** |
| 4 | `08A0E674` | **Lobby picker loop.** Pad A mask 4 (confirm): `FUN_08A1D964(A, lobby)` -> **creates / joins the lobby** (`FUN_088F8578`), anim 0x25, fade-out (`FUN_08A0C240`), flag 2; when the fade is done `FUN_08A22514(0)` = pane kind 0 "Connecting to lobby..." -> **5**. Mask 8 (cancel): beep 2, `ctx+0xFE0 = 1` -> leave fade, **R=1** (back to the start menu). Direction input (`FUN_088D688C`) moves in the column; moving between the two selectors switches column (custom <-> preset): index +-8, `+0x1044 = idx>>3`, `FUN_08A0BEF8` refreshes. Also `FUN_08A1E168` caption tick. |
| 5 | `08A0E98C` | **Waiting for the connection** (pane kind 0, Cancel only). `FUN_08A1D9E4`: 1 = in room (host object alive, `S+0x8E60 & 1`) -> close pane, flag 2 (-> after closed **7**); -1 = dialog state 2 / 4 (PSP error or peer-left dialog) -> flag 4 (after closed back to **3**, BGM reset `FUN_08A0C330`); pane poll result 3 (Cancel pressed): close pane, flag 0x2000, then pane kind 1 -> **6**. |
| 6 | `08A0C5B4` | **Closing connection** (pane kind 1, no buttons): as 5 but when the room is up (`FUN_08A1D9E4 == 1`) it calls `FUN_08A1DA4C` (**stop the room**: `FUN_088F7988`, `FUN_08900BE4`), flag 2; after the pane is gone and `FUN_08A1DA90` (room not active) -> **3**; dialog state -1 -> flag 4 -> 3. |
| 7 | `08A0D67C` | **Player-list build.** Parts layout `0x08A119BE`; caption id 8 / 10 or 7 / 9 by `DAT_09B6D859` (offline filter) and `FUN_08A1D350` (rules: bit0 of `DAT_089D8140+0x1C`; ids 9 / 10 with rules); mode 2 uses caption 0xB and the "offline cards shown" setting; `FUN_08A1D70C / 1D6E4` clear / set `S+0x2BB8 bit1` (hide offline) and rebuild the row table (`FUN_08A1C2F8`); row selector `+0x106C` over `S+0x6778` rows (wrap type 3); builds the three info tabs `FUN_08A0C72C / 0D224 / 0D284 / 0CA30 / 0C954`; fade-in -> **8**. If rules are on (`FUN_08A1D350 == 1`) it also loads the level-chooser layout (`+0x1010 |= 1`, `0x08A11BFE`). |
| 8 | `08A0F1BC` | **Player list / main loop**, see 12.3. |
| 9 | `08A108A4` | **Challenge sent** ("Challenging <name> to an online match!", pane kind 3, Cancel). Per frame: no dialog: `FUN_08A1DD80` = request resolved (not pending, or denied: it clears the denied bit and calls `FUN_08A1DC4C`); resolved -> close pane, then **if connected (`FUN_08A1DF04`, net bit3)** next pane = kind 5 "Preparing for online battle...", return state **12**, `FUN_08A1DF20` (clear start bits); **else** pane kind 4 "The challenge was canceled." (OK), return state **11**. Pane poll 3 (Cancel): `FUN_08A1DC4C` (`FUN_088F7B4C` cancel target). Dialog state 2 / 4 -> `FUN_08A1DC4C`, close pane, flag 4 (after: in room -> 7, else re-create the lobby `FUN_08A1D964` + pane 0 -> 5). |
| 10 | `08A10BA0` | **Incoming challenge** (pane kind 2 "... Accept challenge and begin online match?"). The pane stays while `FUN_08A1DD64` (net bit2 "request popup shown") holds; if the challenger leaves first: close, next pane kind 4 -> state **11**. Yes (poll 1): **`FUN_08A1DCA8` = `FUN_088F7B68`** (accept / start matching); failure -> beep 4, `FUN_08A1DD08` (`FUN_088F7B84` stop), close, flag 4; success -> close pane, next pane kind 5, return state **12**, `ctx+0xFD8 |= 0x20`. No (poll 2): `FUN_08A1DD08` (decline / stop), close, flag 4. Dialog state 2 / 4: `FUN_08A1DD08`, close, flag 4. |
| 11 | `08A0D9B4` | **Message wait** (kind 4 pane "challenge canceled"): when the pane has been dismissed: in room -> `FUN_08A22948`, re-set up the list **7**; not in room -> `FUN_08A1D964` + pane 0 -> **5**. Dialog state 2 / 4 -> flag 4. |
| 12 | `08A10F04` | **Preparing for online battle.** First frames: `FUN_08A1DF84` -> **`FUN_088F68E8(&S+0x8E56, &S+0x8E50, 1, S[0x8E5F] != 1, 0, nonFat)`** (start of the net session, net flag 0x10) and waits for the owner event "start" (net bit5, section 13). When bit5 is set: fade-out (`FUN_088D54DC`, white), sets ctx flag 1; when the fade callback fires (`S+0xD80 & 4`) -> `ctx+0xFE0 = 4` -> **14**. With ctx flag 0x20 (restart): waits `FUN_08A1DEE8` (not busy 0x2000), then connected -> `FUN_08A1DF20`, else close pane + flag 4. Pane poll 3 (Cancel): close pane, **`FUN_08A1DDE8`** (net `|= 0x200`; if link up and bits 3 / 4: `net+0x16E5 = 1` = restart handshake), flag 2 -> after the pane closes: pane kind 6 "Wireless battle was canceled." -> **13**. Dialog state 2: `FUN_08A1DA4C` stop room, then flag 4. |
| 13 | `08A0DB90` | **Abort cleanup** (pane kind 6): `FUN_08A1DE54` (if bit5: `FUN_088F69F8` = stop session; clear bits 4,5,9, `DAT_09B6D858 = 0`; returns when bit9 is clear) -> close pane, `FUN_08A1DDE8`, flag 4; after the pane closed: in room -> **7** (`FUN_08A1D964` not repeated), else pane 0 -> **5**. Dialog state 2 -> room stop first. |
| 14 | `08A0DD48` | wait `FUN_08A0C294` (fade + UI idle) -> **15** |
| 15 | `08A0DD88` | free the widgets (`FUN_088D3A04`, 98 text slots) and publish **`ctx+0xFDC = ctx+0xFE0`** = the result code to the app (`FUN_08A1B4BC`) |
### 12.3 State 8: the player list (the main screen) [C code, G labels]
Layout: a vertical list of the players in the lobby (up to 25 rows built by `FUN_08A21C88`: icon, name, rank letter, "Offline"/online marks, lock mark, reward mark), a three-tab info panel for the highlighted row (`FUN_08A0CA3C`; tab 0 = "Date Gained / Last Changed / Online Record" `1/46-48`, rank `1/73-83`, play style `1/84-89`; the L / R masks 0x10000 / 0x20000 cycle the tab, `FUN_08A0CC2C / CCD8`), a caption bar, and a 6-entry **context menu** (`FUN_08A0CF5C`, selector `+0x1098`, disabled mask `+0x1144`).
Per-frame prelude: `FUN_08A0D948`, then if the room list changed (`S+0x8E60 & 0x40`, set by `FUN_08A1CD14`): clear it, play list-change sounds 0x19 / 0x1A when the row count shrank / grew, rebuild the selector (`FUN_088D484C`), `FUN_08A0D224`, `FUN_08A1FB50` (key of the highlighted row), `FUN_08A0C770` (rebuild menu mask), and if the menu is open: close it (key gone) or `FUN_08A0EF84` (re-open for the new row); then the confirm / dialog poll `FUN_08A23148` and `FUN_08A1D90C`.
Branches on the UI flags (`ctx+0xFD8`): `1` fading out (wait `S+0xD80 & 4` -> state 14 with `ctx+0xFE0` result), `2` fading for a pane (when faded: `FUN_08A22514(ctx+0xFE4 pane)`, state = `ctx+0xFD4` = 10 for a request seen during the toast), `4` dialog closing, `0x40` / `0x4000` the "challenged" toast (see below), `0x80` confirm kind 0 open, `0x100` confirm kind 1 open, `0x400` confirm kind 2 open, `0x200` confirm closing, `0x800` reward toasts running, `0x8000` Card Info viewer open, `0x10000` "denied" toast (`FUN_08A1FBE0(3)` = "The match was canceled."). Input (no pane, no dialog, `FUN_08A20338 == 0`):
| input | effect |
|---|---|
| **confirm (4)** on a row (entry 0x19 = empty -> beep 4) | if the row has a pending reward (`flag 0x80`, `FUN_08A1F8EC`): queue toasts 4 (results + reward), 5 (wins / losses), 6 (gil), 7 (PP), flag 0x800, `FUN_08A1F804` adds the counters (caps 9999). Otherwise beep 1, set popup flag 8 and **open the context menu** (`FUN_08A0EF84(…,1)`). |
| context menu open: up / down | moves `+0x109C` (`FUN_088D688C(+0x1098)`), `FUN_08A0CF5C` redraws (disabled items use anim 0x49, beep 4 when chosen) |
| context menu: **confirm** on an enabled item | 0 **Battle Request [1-on-1]** (`1/49`): `FUN_08A1DAB0(A, row, group=0, rule=-1)`; 1 **Battle Request [Party]** (`1/165`): group = 1. If rules are on (`FUN_08A1D350`) the first press opens the level chooser instead (`+0x1010 |= 2 / 4`, `FUN_08A0DE0C`, "Please select a level setting." `1/135`, entries Lv 100 / Lv 50 / Lv 20 `1/136-138`, Customize `1/139`; chosen index `+0x10C8` -> `S+0x25B5E`) and the second confirm sends it (`FUN_08A112E8` = chooser result). Success: **state 9** is entered through the pane flow (`ctx+0xFD4 = 9`, `ctx+0xFE4 = 3` = pane kind 3). 2 **Ghost Battle** (`1/50` / `1/215`): `FUN_08A1F0A8` (`S+0xD94 = entry`, **`S+0xD80 |= 2` = duel start**), `ctx+0xFE0 = 5` -> **R=5**. 3 **Lock / Unlock Card Data** (`1/51-52`): locked -> `FUN_08A1EEDC` (`FUN_088F54DC` / `FUN_088F7CD4` unmark); not locked: `FUN_08A1EDC4` (room not full of locks?) -> `FUN_08A1EE1C` (`FUN_088F5484` / `FUN_088F7C70` mark, `FUN_088ACA10` saves) else confirm kind 2 "You can't save any more Friend Cards!". 4 **Card Info** (`1/5`): `FUN_08A1F2CC` loads the card into the info object (`+0x13C`, 0x3D38 bytes, `FUN_08B58080`) with `FUN_088F5584` / `FUN_088F7D8C`, flag 0x8000. 5 **Delete** (`1/53`): confirm kind 1 -> yes: `FUN_08A1EFA0` (`FUN_088F53F4` remove from the saved list, or `FUN_088F7BA0` remove the room entry), selector fix, `FUN_088ACA10`. |
| context menu: cancel (8) | `FUN_08A0CE68` closes it (flag 8 cleared) |
| cancel (8), menu closed | beep 2; not in a room (modes 2): `ctx+0xFE0 = 1` = **R=1**; in a room: confirm kind 0 "Disconnect wireless and return to the Start Menu?" (flag 0x80); yes -> `ctx+0xFE0 = 1` |
| mask 0x1000 (pad B) | mode 2: beep 1, `ctx+0xFE0 = 3` = **R=3** (exit with `S+0xD80 |= 1` -> `FUN_08A86A2C(app, 3)`: the character-select family, i.e. the ghost party setup; text `1/112` "Configure a solitary or party ghost character") [G]. Mode 0 / 1: toggles **offline cards shown / hidden** (`DAT_09B6D859`, caption 7 / 8 or 9 / 10, `FUN_08A1D6E4 / 1D70C`, row table rebuilt) |
| mask 0x8000 | beep 1, `S+0xD8C = ctx+0x1140`, `ctx+0xFE0 = 2` -> **R=2** = open class E (Friend Card viewer) for the highlighted entry |
| mask 1 (pad B), rules off | beep 1, `ctx+0xFE0 = 8` -> **R=8** = `FUN_089E1014(menu, 3)`, mode 4 = class C (Artifacts); [G] |
| 0x10000 / 0x20000 | previous / next info tab |
| up / down in the list | `FUN_088D688C(+0x106C)` moves the cursor; `FUN_08A0D284 / 0C954` refresh the panel |
| WLAN switch off while the toast / dialog runs | `FUN_08A1F39C` -> `FUN_08A20474` shows the pending system dialog |
Incoming challenge while idle in 8: net bit2 (`FUN_08A1DD64`) true -> toast type 2 ("You've been challenged to an online match!", `S+0xD80 |= 8`), ctx flag 0x40 (or 0x4000 with the OS dialog up); when the toast has been shown / the guide idle: `ctx+0xFD4 = 10`, `ctx+0xFE4 = 2`, `ctx+0xFE8 = 1` (pane kind 2 with the format), fade, `FUN_08A203D8` saves the cursor in `DAT_09B6D850 / 54`, **state 10**. If the challenger cancels during the toast: toast type 3 and the flag clears.
Leaving: `FUN_08A0C240` + fade, `ctx+0xFD0 = 14`; the result code is returned by state 15.
### 12.4 Class A results and what the app does with them
R=1 start menu (item 0 / 2 cursor kept by `FUN_089E1014`); R=2 sub-screen class E (`S+0xD88 = 6`, arg `S+0xD8C` = entry); R=3 leave to `FUN_08A86A2C(app,3)`; R=4 leave (the exit task `FUN_08A20F90` sees net bit5 and starts the prep app, kind 3 sub 0 / 1 = 1-on-1 / Party by `S+0x25B5C & 1`, section 4.1); R=5 leave + stop the room, exit task sees `S+0xD80 & 2` -> `FUN_08A97EFC` ghost duel (kind 2, `FUN_08A20828` supplies the 0xD4 / 0x1A8-byte friend entry from `FUN_088F5584` / `FUN_088F7D8C`); R=8 class C.

## 13. Net-layer calls made by the LBY screens and the owner / listener slots
### 13.1 Calls and effects [C]
| call | where | effect |
|---|---|---|
| `FUN_0890E61C` / `0890E704` | start menu entry / return | net init / teardown |
| `FUN_088F7834`, `088F78B0`, `088F6798`, `088F707C(A+0x164)` | init `FUN_08A1CBC4` | room object, matching instance, setup block + slot table, listener install |
| `FUN_088F8578(room, n)` | `FUN_08A1D964` (states 0, 4, 9-13) | create the lobby room `LOBBY%d` (hello block, adhocctl group); sets `DAT_09B6D848` |
| `FUN_088F795C(room)` | per frame `FUN_08A1D0C4` | room update + `FUN_088F8984` (merges peers into the 25-entry list, ranks via `FUN_088F6554`) |
| `FUN_088F7A70(room, idx, &S+0x25B5C)` | `FUN_08A1DAB0` (state 8 menu) | **select target = challenge**; on success copy the name `S+0x25B64`, net bit1, `S+0x6968 = 6` |
| `FUN_088F7B4C` | `FUN_08A1DC4C` (states 9, 10) | cancel target, clear bit1, ui 3 |
| `FUN_088F7B68` | `FUN_08A1DCA8` (state 10, yes) | accept: clears bit2, bit 0x2000 on success |
| `FUN_088F7B84` | `FUN_08A1DD08` (decline / abort) | stop matching, ui 3 |
| `FUN_088F7988(room)` + `FUN_08900BE4` | `FUN_08A1DA4C` (states 5, 6, 12, 13, R=5) | stop the room, clear the rule record |
| `FUN_088F5484 / 54DC / 53F4 / 5508 / 5584`, `088F7C70 / 7CD4 / 7BA0 / 7D0C / 7D8C / 7E78` | menu items 3..5, reward check | mark / unmark / delete / count marked / copy card / refresh entry, in the saved list (`DAT_089D712C+0x1FECC`, offline) or the room list (online) |
| `FUN_088F68E8(...)` | `FUN_08A1DF84` (state 12) | start the net session (`FUN_08906E08` handshake) |
| `FUN_088F69F8` | `FUN_08A1DE54` (state 13) | stop the session (`FUN_08906F6C`) |
| `net+0x16E5 = 1` | `FUN_08A1DDE8` | restart handshake while the link is up |
| `FUN_088F6860(flag)` | exit task `FUN_08A1D134` | keep (battle start) / free the setup block |
| `FUN_088B1354 / 1194` | listener `FUN_08A1C910`, `FUN_08A1CA60`, states 1 / 8 | OS-style dialogs |
### 13.2 Owner events of the battle net object (answers the open item) [C]
The setup-module listener installed by `FUN_088F707C(A+0x164)` has the **second vtable `0x08A23458`** (slots at `base+0x0C, 0x14, 0x1C, 0x24, 0x2C, 0x34, 0x3C, 0x44`; `+0x24..+0x44` are 8-byte empty stubs `0x08A1B1C8..1E8`). The net object's owner `+0x1660 = &DAT_09B69AFC` has the forwarding vtable `0x089CCD30` (wrappers `FUN_088F7508 / 7524 / 7540 / 755C / 7578 / 7594 / 75B0` -> `FUN_088F73DC / 7418 / 7354 / 7398 / 7454 / 7490 / 74CC`, which call the installed listener `DAT_089D7F3C` at slots `+0x0C / 0x14 / 0x1C / 0x24 / 0x2C / 0x3C / 0x44`; `FUN_088F70A8 / 7108` re-deliver the stored codes `DAT_09B69B04 / 08`). The callers are the session state functions of the net object (`0x08907xxx`):
| listener slot (vtable `0x08A23458`) = address in the old `0x08A23410` numbering | LBY function | called by | meaning |
|---|---|---|---|
| `+0x0C` (`0x08A23464`, "+0x54") | `08A20A94 -> 08A1C88C`: clear bits 3,4, **set bit5 (start)**, `DAT_09B6D858 = 1`, ui 9 | `FUN_08907608` (session state 4 enter, channels created, slots set) | **link ready, start the battle prep** (lets state 12 proceed) |
| `+0x14` (`0x08A2346C`, "+0x5C") | `08A20AB0 -> 08A1C8DC`: clear bits 3,4, ui 0 | `FUN_08907AE4` (twice: handshake abort paths) | **session reset / connection failed, no battle** |
| `+0x1C` (`0x08A23474`, "+0x64") | `08A20A78 -> 08A1C910(code)` | `FUN_08907AE4` code 1, `FUN_08907C0C` code 0, `FUN_08907F14` code 5, `FUN_089080C0` code 2, `FUN_08908628` code 3, `FUN_088F7354` | code **0** (not in bit5 mode): clear bit9, ui 1, **system dialog kind 0**, `S+0x25B84 = 0` if it failed to open; codes **1, 2, 3**: if not "start in progress" (bit9) **system dialog kind 2**; ui 1. Code 5 (link lost 15 s) is ignored by the LBY (the battle code handles it). If bit5 is set (battle already starting) none of them does anything. `DAT_09B6D858 = 0` |
| `+0x24 / +0x2C / +0x3C / +0x44` | empty stubs | `FUN_08907D8C(code)`, `FUN_089080C0`, ... | LBY does not use them |
Because the codes arrive from the session state machine, the dialogs of states 9 / 12 / 13 (`FUN_08A1D90C` 2 / 4) are what the player sees when the opponent leaves, the handshake times out (state 1 wait: lobby.md 5) or the link drops.

## 14. The four identical fade callbacks and `0x08A11ED8`
`S+0xD80 |= 4` is stored by four 6-instruction leaves: `0x08A0BED0` (class A), `0x08A18958` (B), `0x08A24110` (C), `0x08A11ED8` (D) and `0x08A16010` (E): all are `lui a0,0x08A2; lw a0,0x3FF0(a0); lw a0,0x154(a0); lw a1,0xD80(a0); ori a1,a1,4; jr ra; sw a1,0xD80(a0)` (bytes `3C0408A2 8C843FF0 8C840154 8C850D80 34A50004 03E00008`+delay store, verified in the overlay image). Each is the completion callback of `FUN_08873D34(time, 3, cb, ...)` in its class. **Missing recompiled entries: `0x08A11ED8`, `0x08A16010`, `0x08A24110`** (`funcs.h` has only `0x08A0BED0` and `0x08A18958`; `fn_view` says "not found" for the other three). `0x08A11ED8` follows the state table of class A in memory but belongs to class D (states 2 and 13). Adding all three as function entries (or one alias) fixes the menu overlay's missing-callback case; they are the only functions referenced through `LAB_` in these classes.

## 15. Classes B..E
### 15.1 Class B (mode 3, Friend Card Settings, no net) [C structure, G labels]
ctx = `this+0x17B0`, state `+0x10E8`, result `+0x10F0`, 4 states (`0x08A1B1A8`): 0 `08A18F7C` init (BGM 0x2008, button guide kind 0x16, 6-row selector `+0x16B0` 0..5 = Edit message + Set A..E? `network 1/106-109, 1/155-156`, caption 0x13); 1 `08A19258` fade-in wait; 2 `08A1A4A8` main loop; 3 `08A19308` free widgets, `result = +0x10F4`. Loop: flags `+0x10EC`: 1 fading out, 4 toast, 2 editor object running (`FUN_08B58F8C(DAT_08B59230)` = the profile / ghost-set editor, results 1..5 -> toasts 10 / 11 / 12 / 13 / 14 and `FUN_08A199E0` page refresh; no result -> toast 9), 0x40 card info viewer, 0x10 refresh. Pad: confirm on a row (`FUN_08B58C4C(editor, 0, -1, 1)` starts the editor for that row: message editor (`network 1/114`), icon chooser (`1/110`), ghost set A..E (`1/112`, `1/204-207`), export / password); cancel sets `+0x10F4 = 1` and fades out (R=1 returns to the Data Config app because `DAT_09B6D85C == 1`); up / down move rows, left / right change the page (`FUN_088D688C(+0x16DC)`). Toast 8 "Password accepted" arrives with item / icon rewards (11..13). Own profile row `FUN_08A1C07C`, saved to `DAT_089D712C+0x1FDFC..` by `FUN_08A1D59C`.
### 15.2 Class C (mode 4, Artifacts) [G on the name]
ctx = `this+0x28F0`, state `+0x1E6C`, 4 states `0x08A28B24`: 0 `08A26EC4` (`FUN_08A280D0` build, BGM 0x2009, guide kind 4, caption by `FUN_08A1D8E4`) -> 1 `08A271B0` (3872 bytes: list of the artifacts with a rename dialog (`network 1/122` "Name the artifact."), sell (`1/125 / 1/126` "Selling price: <n> gil Will you sell this item?", also while equipped), toasts 0 "'s use has changed!" and 1 "can now be equipped"; confirm / cancel masks 4 / 8 (`FUN_088D4BF4` 1 / 4 / 2); `FUN_08A20398 / 20358` guide show / hide; `FUN_08A20474` pending system dialog; cancel -> `+0x1E6C = 2`) -> 2 `08A248DC` wait fade / UI idle -> 3 `08A2498C` cleanup, result 1. All net calls absent (`FUN_08A1D8E4` only picks the caption).
### 15.3 Class D (mode 5, Communications / DISCOVER) [C states, G text]
ctx = `this+0xF60`, state `+0xC8C`, 16 states `0x08A15F90`, BGM 0x200A, WLAN switch tested (`FUN_08A1D29C`; off -> `FUN_08A1D2EC(…, 0xD8)` message and state 14).
| st | fn | role |
|---|---|---|
| 0 | `1400C` | init UI, caption, -> 1 |
| 1 | `12140` | build the three-item menu (`FUN_08A12FAC / 11F10 / 12034`) -> 2 |
| 2 | `142AC` | **menu**: Send Friend Card (`1/157`, "Receive Friend Cards or Quests while sending your Friend Card data." `1/160`), Send Original Quest (`1/158`, `1/161`), Import a Friend Card (`1/159`, `1/162`); confirm picks one (`FUN_08A1F59C` original-quest picker, `FUN_08A1F44C` friend-card export, `FUN_08A1F468` import result) and goes to 3 (or 14 on cancel) |
| 3 | `12184` | pane kind 7 (sleep-mode intro) -> 4 |
| 4 | `14724` | OK on kind 7 -> pane 8 -> pane 9 "Begin player exchange?" -> yes 5, no 1 |
| 5, 6 | `12214`, `122B4` | one-frame transitions -> 6, 7 |
| 7 | `14A0C` | **exchange in progress**: `FUN_08A22514(0xF / 0xC)`; cancel -> closing pane kind 15; found player -> pane 12 "Player found! Exchanging data..."; error: `FUN_08A20590` / `FUN_08A20414` (PSP error `0x80410B03`) |
| 8 | `1230C` | open the result pane (kind 13 / 14, number of received items) -> 9 |
| 9 | `14D18` | yes: continue (-> 10 / 5 / 1), no: end (-> 14) |
| 10 | `14F38` | caption 0x12, texts, -> 11 |
| 11, 12 | `131B0`, `12374` | transitions (caption 0) -> 12, 13 |
| 13 | `1269C` | received-card toast (type 7 / 14), closing |
| 14 | `12914` | wait fade -> 15; 15 `129B4` cleanup (`FUN_08A1E0EC`), result code. |
Net: this class does not use the room object; `FUN_08A12D1C` builds the **DISCOVER** object (section 5) with `FUN_08A2907C(kind 1 / 2)`; fade callback `0x08A11ED8` (section 14).
### 15.4 Class E (mode 6, Friend Card viewer) [C]
ctx = `this+0xD80`, state `+0xC80`, 4 states `0x08A18938`: 0 `163E4` (BGM none; builds the card: icon, name, greeting, counters, party card of section 9; arg = entry `S+0xD8C`) -> 1 `176E0` loop: confirm toggles the help window (`FUN_08A1FBE0(2)` shows, `(3)` hides, flag `+0xC84 & 2`, `S+0xD80 & 8`), cancel / confirm-cancel masks end with `+0xC8C = 1`, fade-out (`+0xC84 |= 1`), -> 2 `1663C` wait -> 3 `166B0` cleanup. No net calls; returns to the class A state the player came from (state 3 of the app, `FUN_08A1B734` back to 1).

## 16. Where each timeout / error / kick / deny / cancel dialog comes from
| situation | source | result in class A |
|---|---|---|
| challenge denied by the host (`088F828C`, listener `+0x2C` `FUN_08A1C5F0`) | net bit `0x10000` | state 9: `FUN_08A1DD80` cancels the target, then pane kind 4 "The challenge was canceled." |
| host cancelled the request (`+0x34`, `FUN_08A1C628`) | clears bits 2 / 12 / 13 | state 10: pane vanishes -> kind 4 / toast type 3 "The match was canceled." |
| peer left (`+0x24`, `FUN_08A1C5C4`) | bit1 cleared | state 9 resolves to cancel |
| connection established (`+0x44`) | system dialog kind 2 ("connection established", [G]) | state 1 of the UI net state |
| request accepted (`+0x3C`) | host entry + key stored, `S+0x8E5F` set (host flag), net bit3, ui 7 | state 9 -> pane kind 5 -> 12 |
| session start (owner `+0x0C`) | bit5 + `DAT_09B6D858` | state 12 -> fade -> R=4 |
| session timeout / failed handshake / link lost (owner `+0x1C` codes 0..3) | system dialog kind 0 / 2 | dialog state 2 / 4 handled in every state (flag 4 then back to list, or lobby re-create) |
| PSP error (`FUN_08A1CA60`, adhocctl error, e.g. `0x80410B03`) | `FUN_088B1194` OS error dialog, ui `0xD` | same |
| WLAN switch off | `FUN_08A1D29C` (class D), exit flag `0x10` in `FUN_08A1B4BC` | leaves to the start menu |
| "Room has been deleted due to a connection error." (`network 1/218`) and the Group Battle kick / member-left texts (`1/196`, `1/188`, `1/175`) | belong to the Group Battle room (`MULTI_LOBBY`, prep app `P`), not to `LBY` | see menu-multilobby.md |
There is **no host kick** in the `LBY` screens: the only per-player actions are challenge, ghost, lock, info and delete (own saved card). Host-only options (level setting, rules) are chosen by the challenger in the level chooser; the "rules" record is the random one picked at room creation for lobbies 8..15 (`FUN_08900B7C`, listener `+0x0C`). The party-format choice (Tournament / Round-Robin, `network 1/148-154`) and the ready / start timer (`1/187`) are Group Battle features and are outside `LBY`.

## 17. Unknowns left
* Mapping of start-menu labels to items: the column has five code entries (modes 0, MULTI_LOBBY, 2, 4, 5) but labels 0/5..0/9 name five different things (Online Lobby, Friend Cards, Friend Card Settings, Artifacts, Communications) plus 0/70 "Group Battle"; section 10 is a best fit (`main-menu.md` calls item 1 "Online Lobby"; conflicting).
* Class C / D internals were read at the call level only (3872-byte class C loop, 16 class D states); the exact widget content of class C (artifact list) is inferred from toast ids.
* Meaning of ctx flag bits per state beyond the listed uses, of the pad bit masks 0x1000 / 0x8000 / 1 (physical buttons), of caption ids 7..0x13, and of system dialog texts (`0x21..0x23` in the system pak, not dumped).
* Row-entry flag bits 1, 5, 7 (own card / special icon / reward) are guesses from their use.
* Whether mode 1 is reachable other than via `FUN_08A1B278(A, 7, 0)` (it is the only path found), and who passes `7` besides `FUN_08A9D72C`.
* `FUN_08A22C78` / `FUN_08A22744` / `FUN_08A22970` / `FUN_08A22B74` are decompiler fragments of `FUN_08A22514 / 22948`; their bodies are inside those functions.

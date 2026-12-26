# MULTI_LOBBY: the "Group Battle" room app (menu overlay)

Written 9 Dec 2026 from the menu-overlay Ghidra export (`DISSIDIA_GHIDRA_OUT=~/dissidia/ghidra_out_menu python3 tools/gh.py ADDR`) and the recompiled C++
(`tools/fn_view.py --gen ~/dissidia/work_tsgen6/overlays/menu/generated 0xADDR`; the Ghidra export misses many functions, e.g. `0x08A78100`, `0x08A779F8`, all
`0x08A6Dxxx` state bodies: those were read with fn_view). Overlay data (vtables, tables) from `<work>/OVL_MENU_APP.bin` (loaded at `0x089DD4C0`).
Tags: **[C]** confirmed from the code read (address given), **[G]** guess. Texts are cited as `mess_pk_multi_lobby_0 0/N` (`~/dissidia/text_dump/mess_pk_multi_lobby_0.txt`;
the pak name string is at `0x08A74AD4`, used by the text object `FUN_08A745C4`). Background: [menu-comm.md](menu-comm.md) (entry, `LBY` app, prep app), [lobby.md](lobby.md) (net layer),
[multiplayer.md](multiplayer.md) (battle net object).

## 0. What MULTI_LOBBY is [C by text and code]
* It is the **Group Battle** entry of the start menu (`mess_pk_start_menu_0 0/70` "Group Battle", `0/71` "Team up with friends to take part in party battles"), **not** the "Online Lobby"
  (`start_menu 0/5`, the 16 named lobbies Cornelia..Zanarkand, 1-on-1 challenges, friend cards): that is the `LBY` app. menu-comm.md calls item 1 "the 10-member Online Lobby"; the screens
  below show it is a **private room**: one host creates a room, up to 9 guests search and join, then everybody sorts themselves into Party A / Party B / watchers, the host picks the battle
  format, and the prep app starts a Group Battle (mode 5).
* There is **no chat, no emote, no free message, no challenge / duel selection and no separate "ready" button** in MULTI_LOBBY [C: no such screen or message type exists; the only
  messages are the 19 + 6 room-view types of section 6]. 1-on-1 duels and Friend Cards live in `LBY` (`mess_pk_network_0`).
* "Spectate": a member who is neither in Party A nor B is a **watcher** (section 6.3, `mess_pk_multi_lobby_0 0/184` "Watching:", `0/127` "Watch match").
* Start-menu entry: `FUN_089E0CEC` item 1: `FUN_088ECF90(); FUN_0890E61C()` (net init) `; FUN_08A6CF2C(DAT_08A6D710)` ([menu-comm.md](menu-comm.md) section 1).

## 1. The app object `A2` [C]
Global pointer `DAT_08A6D710` (object ctor `FUN_08A6CBFC`, size >= 0x27C). Registered by `FUN_08A6CF2C`: task pair init `FUN_08A6D284 -> FUN_08A6CCA4`, exit `FUN_08A6D2A4 -> FUN_08A6D3A8`, per-frame
`FUN_08A6D2C4 -> FUN_08A6CFA8` (task name "Update", `A2+0x100`).

| Offset | Meaning |
|---|---|
| `+0x134` / `+0x138` | heap `MULTI_LOBBY` (`FUN_0885C40C(block, 0x270800, "MULTI_LOBBY", 0x40)`) / its 0x270800-byte block (`FUN_0888204C`). The block pointers are **handed to the prep app** on a battle start, which then frees them |
| `+0x13C/0x140`, `+0x144` | 0x20000 / 0x40000 sub-allocations (resource loads, freed in exit) |
| `+0x148` | text manager (`FUN_08A745C4`, pak `mess_pk_multi_lobby_0`) |
| `+0x17C`, `+0x184` | message-bar object (`FUN_08A72428`; text ids shown at the bottom: `FUN_08A7262C(bar, ., 0, id, args, n)`) |
| `+0x1B0` | **screen manager** (`FUN_08A79C58`; 8-slot stack, 16 bytes per slot `{screen*, curId, nextId, closeFlag}`, depth at `+0x84`; MULTI_LOBBY only ever uses depth 0) |
| `+0x238` | **lobby object** `L` (0xA29C bytes, section 3) |
| `+0x23C` / `+0x244` / `+0x250` | three listener sub-objects with vtables `0x08A6D650` (matching events), `0x08A6D660` (setup-module listener, installed with `FUN_088F707C(A2+0x244)`), `0x08A6D6A8` (adhocctl error listener, node `A2+0x24C` linked into `DAT_089D8360+0x194/0x198`) |
| `+0x258` | **mode**: 0 = create room (custom characters), 1 = create room (preset level), 2 = search a room |
| `+0x25C` | chosen level / rule id: `-1` custom, 0 = Lv 20, 1 = Lv 50, 2 = Lv 100 (`FUN_08A77658`: 0 -> text 138, 1 -> 137, 2 -> 136, other -> 139 "Customize") |
| `+0x260` | last PSP adhoc error code (set by `FUN_08A6D1B0`) |
| `+0x264` | background-music / jingle object (`FUN_088D52AC..53BC`, stopped by `FUN_08A6CBE0` at the fade-out) |
| `+0x274` | **exit result**: `-1` running, `0` = back to the start menu, `1` = start a Group Battle |
| `+0x278` | byte: fade-out finished (set by a fade callback, `LAB_08A79A2C`) |

Init `FUN_08A6CCA4`: heap, `FUN_08A7476C(heap)`, the lobby object (`FUN_08A6EB58` ctor + `FUN_08A6EBDC` init), text manager, message bar, screen manager with first screen 0
(`FUN_08A79E68(mgr, 0)`), **the persistent room view** `FUN_08A6D718(DAT_08A6D7E0, heap)` (a 0x220-byte object created with `FUN_08A6F940`, pointer cell `DAT_08A6D7E0 = {view, heap}`),
**`FUN_088F6798()`** (setup block 0xDBDC + slot table, **creates the battle net object `DAT_089D8364`**), `FUN_088F707C(A2+0x244)`, the adhocctl listener, a 0x40000 load, `+0x274 = -1`, fade-in.
Per frame `FUN_08A6CFA8`: message bar update, `FUN_08A79D18` (screen manager step), `FUN_08A6EF38(L)` (matching update + lobby state machine, section 3.2). When `+0x278 == 1` (fade-out done) and the loads are
idle: `FUN_08A79E7C` (close all screens) and `FUN_08A6CF8C` ends the task, which runs the exit function (section 7.1).

### 1.1 Screen manager [C]
`FUN_08A79D18(mgr, app)` each frame: if `nextId != curId` the old screen's exit (vtable `+0x1C`) runs and it is destroyed, the new one is built by `FUN_08A79FA0(mgr, id)` (factory switch, 16 ids), its init
(vtable `+0x14`, args `(screen, app)`) runs; then the screen's per-frame function (vtable `+0x24`) runs. `FUN_08A79E68(mgr, id)` sets the top slot's `nextId`. `FUN_08A79EF0(mgr, app, msgId, a, b)` calls the top screen's message
handler (vtable `+0x2C`, args `(screen, app, msgId, a, b)`). Most screens are a small state machine: member pointer table indexed by a state int in the object (`+0x80` for menus, `+0xAEC` room, `+0x30` connect, `+0x228` party, `+0xB8` format).
Common helpers: `FUN_08A77614(screen, n)` plays a menu sound (0 cursor, 1 confirm, 2 cancel, 3 error), `FUN_08A771EC` menu cursor/draw, `FUN_08A74414/72FB4` dialog boxes, `FUN_08A772AC` "fade finished".

## 2. Screens (ids = `FUN_08A79FA0`) [C unless marked]
Vtables: id 0 `0x08A7E370`, 1 `0x08A784E8`, 2 `0x08A7B9A0`, 3 `0x08A796E0`, 4 `0x08A779C8`, 5 `0x08A7C9D8`, 6 `0x08A78098`, 7 `0x08A7DCA0`, 8 `0x08A7B2F8`, 9 `0x08A7E9C0`, 10 `0x08A79960`, 11 `0x08A778C8`,
12 `0x08A79A98`, 13 `0x08A79C00`, 14 `0x08A7EB18`, 15 `0x08A7AA20`. Entries: init `+0x14`, update `+0x24`, message `+0x2C`.

| id | role (screen texts, all `multi_lobby_0 0/N`) | init / update / message | notes |
|---|---|---|---|
| 0 | **Main menu**: header 128 "Either create a room and wait for other players to join, or search for an existing room.", items 129 "Create Room (Custom)", 130 "Create Room (Preset)", 131 "Search for a Room" (help 132-134) | `7DDDC / 7DEE4 / (leaf)`; states `7DFA0` (open) `7DFD0` (input) `7E18C` (leave) | confirm: `A2+0x258 = {0,1,2}[item]`, `+0x25C = -1`, next = {1, 2, 1}[item]; items 0 and 2 first test the WLAN switch (`FUN_089C5920`), off -> screen 14. **Back** -> screen 11 (leave to the start menu) |
| 1 | **Connecting dialog**: text 141 "Creating room..." (modes 0, 1) / 142 "Searching for a room..." (mode 2) | init `78100` (fn_view): mode < 2 `FUN_08A6F170(L, 0, &A2+0x25C)` = **net command 10 (create)**, mode 2 `FUN_08A6F170(L, 2, 0)` = **command 12 (search)**; update `78264`: when the dialog is shown and `FUN_08A7304C` done next = {3, 3, 5}[mode] (host room / host room / room list); message `78228`: msg 0 (group ready) opens the exit | |
| 2 | **Level select** (preset rooms): header 135 "Please select a level setting.", items from `FUN_0890119C(buf, 3, 7, 1)` named by `FUN_08A77658` (136 "Lv 100", 137 "Lv 50", 138 "Lv 20", 139 "Customize") | `7B404 / 7B530 / 7B378`; states `7B5EC`, `7B61C` (input), `7B7D4` (leave) | confirm: `A2+0x25C = chosen rule id`, next screen 1 (WLAN check first); back -> screen 0 |
| 3 | **Host room** ("Create Room", 192): member list of up to 10 (own card first), per-member name and card, info bar: 171 "Currently viewing 's Friend Card.", 172 "Beginning Group Battle with following members.", 144 "Searching for members..." | `7859C / 78758 / 78808`; state table `0x08A79758` = {0 `78E70` list, 1 `791B8` start dialog, 2 `7944C` cancel dialog, 3 `788E0` waiting, 4 `78904` leave}; state in `+0xAEC` | `FUN_088FD928(DAT_089D7F90, ...)` opens the EBOOT **friend-card viewer** (`FUN_088FDC98` = viewer open, input is blocked while it is). Cursor `-1` = the "start" button. Confirm on start: fewer than 2 members -> error sound; otherwise state 1 = dialog 173 "Confirm members and begin Group Battle?" -> yes = **command 11 (start)** `FUN_08A6F170(L, 1, 0)` and state 3 (wait). Back: < 2 members -> **command 15 (leave)** + screen 0; else state 2 = dialog 175 "Cancel searching for members and disconnect from wireless?" -> yes command 15 + screen 0. A 4th state-0 branch toggles card info pages. Messages: msg 7 -> state 4 (leave, command 15, screen 15); msg 1 (disconnected) while state 3 -> screen 6 |
| 4 | invisible waiting screen (4-byte object) | `778F8..77908` | msg 1 -> screen 6; msg 7 -> screen 0. [G] used after a guest was accepted; no static selector found |
| 5 | **Room list** (guest, "Room Search" 193): up to 16 rooms from `L+0xB98` (`0x970` each), cursor `+0x428` | `7BAC4 / 7BC68 / 7BD30`; state in `+0x9B60` | confirm on room `i < L+0xA298`: **command 13 (join, arg i)** `FUN_08A6F170(L,3,i)`, dialog "Entered 's room. Please wait while the members are finalized." (182) = state 1; **back** (state 0) = command 15 + screen 0; cancel while joining (`7C17C`) = **command 14** (cancel join) back to state 0. Messages: msg 2 (host record received) -> state 2 (joined; a 30 s timer `DAT_089C9F54*30` in `7C224`, on expiry command 15 + screen 15); msg 3 (denied) -> text 181 "Capacity has been met. Cannot enter this room."; msg 5 / 6 (member bye / timeout carrying a MAC) while joining and the MAC is the selected host's -> command 14 + text 218 "Room has been deleted due to a connection error."; msg 1 (disconnected) in state 2 -> screen 6 |
| 6 | **"Preparing for online battle..."** (41): net session start | init `779F8` (fn_view), update `77C64`, message `77D1C`; states `0x08A780D0` = {0 `77DD0`, 1 `77E4C`, 2 wait, 3 `77E98` fade -> `+0x34`, 4 wait, 5 `77EFC` -> screen 15} | section 4. State 0: button press with `net+0x16E5 = 1` (restart handshake) -> state 4; state 1: `FUN_08907300(net, 0)` = ready barrier (0 s) -> state 2. msg 12 -> state 1; msg 11 -> fade to screen 7; msg 10 (net owner error): state 4 -> `FUN_088F69F8` + screen 0, else state 5 -> screen 15 |
| 7 | **Party select** ("Party Select" 194): Party A / Party B boxes (5 each), watcher list, member list, 10 s countdown; bar texts 185 "Select a party to join.", 186 "Please wait while a member completes their selections.", 187 "All settings have been completed. Match will begin when the timer reaches 0.", 147 "Cannot start match. Add members to both parties." | init `7CBE4` (builds the room view, section 5), update `7CED8`; states `0x08A7DD18` = {1 `7D9A4` main, 2 `7D078`, 3 `7D080`, 4 `7D0A0` next, 5 `7D0D8` disconnect dialog, 6 `7D14C` error}; flags/timer in `+0x214/0x220/0x224`, state `+0x228` | main state buttons: confirm = type-1 message `{myId, team}` (team = cursor side 0/1), a second button = `{myId, -1}` (become a watcher), a third = type-2 `{myId}` (leave my party) or, when I am in none, dialog 188 "Disconnect from wireless and return to room creation/search screen? Disconnecting will cause all other players to disconnect as well!" (state 5; yes -> screen 10). Next (state 4): **host -> screen 8, guests -> screen 9** |
| 8 | **Battle format** (host only): 148 "Please select a battle format.", 149 "Tournament", 150 "Round-Robin (3 Rounds)", 151 "Round-Robin (5 Rounds)" (help 152-154; RR3 is greyed out when a party has more than 3 members) | `7AB64 / 7ACF4 / 7ADBC`; states `0x08A7B348` = {1 `7AE08`, 3 `7B05C`, 4 `7B0A0`, 5 `7B114`} | confirm sends the type-10 message (section 6.4) and goes to state 2 (wait for the broadcast), then state 3: `A2+0x274 = 1`, screen 12 (**battle start**). Back = dialog 188 (state 4, yes -> screen 10) |
| 9 | **Guest wait**: 183 " is selecting a battle format. Please wait a while." (host name from `L+0x260`) | `7E44C / 7E57C / 7E64C`; states `0x08A7E9F8` (`7E6F0` -> `A2+0x274 = 1`, screen 12; `7E758` disconnect dialog; `7E7CC` -> screen 15) | the guest leaves for the battle when the host's party record (type 0x14) arrives with the format |
| 10 | **Tear-down, back to the start screen** | init `79780`, update `79790`: state 0 (`79858`): destroy the room view `FUN_08A6FB68`, **stop the net session `FUN_088F69F8`**; state 1 (`798A4`): if the net object is not in state 6 -> screen 0 | msg 9 -> screen 0 |
| 11 | **Leave to the start menu** (no UI) | update `77848`: `A2+0x274 = 0`, screen 12 | |
| 12 | **Fade-out and end** | init `79998`: fade (`FUN_08873D34`, callback sets `A2+0x278`), stop music `FUN_08A6CBE0` | the app task ends when `+0x278` is set |
| 13 | **Adhoc error dialog**: PSP system error dialog `FUN_088B1194(DAT_089D727C, A2+0x260, cb, self, 0xA0)`; on close: `FUN_08A6FB68`, `FUN_088F69F8`, screen 0 | `79AD0 / 79B1C` | |
| 14 | **WLAN switch off dialog**: system dialog with code `0x80410B03`; close -> screen 0 | `7EA20 / 7EA60` | |
| 15 | **Connection lost**: text 218 "Room has been deleted due to a connection error." (also 0/196-style group text exists in `LBY`), OK -> screen 10 | `7A7D0 / 7A860` | |

Flow: `0 -> (2) -> 1 -> 3 (host) | 5 (guest) -> 6 -> 7 -> 8 (host) | 9 (guest) -> 12 -> exit (result 1)`. Errors go through 15 / 10 / 13 / 14 back to 0.

## 3. Lobby object `L` and the discovery / room state machine
### 3.1 Layout (`FUN_08A6EB58` ctor, `FUN_08A6EBDC` init) [C]
| Offset | Meaning |
|---|---|
| `+0x000` | heap; `+0x004` owner = `A2+0x23C` (listener 1, vtable `0x08A6D650`) |
| `+0x008` | **matching object** `M` (`FUN_0890A470` ctor, class of `FUN_0890A4E0`, size ~0x1C0): `+0x190` state, `+0x1B4` owner (this object `+0x1C8`), `+0x1BC` host / guest helper |
| `+0x1C8` | event listener (vtable `0x08A6F8B0`, 16 slots, section 3.3); `+0x1D0` = the port from `FUN_0890E9BC` (released with `FUN_0890EA18`) |
| `+0x1D4` | **net state machine** (`FUN_08A6E168/E190`: `{state*, heap, curId, nextId, args[0x40], len}`; stepper `FUN_08A6E1F4`, `FUN_08A6E2CC(sm, id, buf, len)` requests state `id`, `FUN_08A6E32C(sm, L, ev, arg)` delivers an event to the current state) |
| `+0x228` | **room record R** (0x970 bytes, section 3.4): own room as host, or the received host record as guest (`+0x228 .. +0xB98`) |
| `+0xB98 + i*0x970` | **room list** for guests: up to 16 received room records; count at `+0xA298` |

### 3.2 Net command ids (`FUN_08A6F170(L, k, arg)` -> sm event `{10,11,12,13,14,15}[k]`) [C]
| k | sm event | meaning | sender |
|---|---|---|---|
| 0 | 10 | create room, arg = `&level` (s16: -1 custom, 0..2) | screen 1 |
| 1 | 11 | host: **start** (lock the room) | screen 3 |
| 2 | 12 | start searching | screen 1 |
| 3 | 13 | join room `arg` (index in the room list) | screen 5 |
| 4 | 14 | cancel a pending join | screen 5 |
| 5 | 15 | leave / close the lobby | screens 3, 5, 7?, 15 |
Each also calls the app listener `**(L+4)+0xC` with the same id, which is `FUN_08A6D050` (table `0x08A6D6CC` = event -> screen message): see 3.3.

States of the sm (class vtables `0x08A6EAC8, 6DC00, 6DCF0, 6E840, 6DAD0, 6E988, 6E018, 6E138`; slots `+0x14` enter, `+0x1C` exit, `+0x24` update, `+0x2C` event):
| sm state | role | enter / update / event |
|---|---|---|
| 0 | idle | ev 10 -> state 1 with `{role 1 (host), level}`; ev 12 -> state 1 with `{role 0 (guest), -1}` (`6E9D0`) |
| 1 | **start the group**: `FUN_08A6ED20(L, role, level)`: port `FUN_0890E9BC`, `FUN_0890A4E0(M, DAT_089D8360, isGuest, max 10, port, 0x970, heap)`, then `FUN_0890A8C4(M, "MLOBBY", record, size)` | enter `6DB08`; event 0 (group ready): host -> state 3, guest -> state 5 (`6DB50`) |
| 2 | **close**: `FUN_08A6EEEC`: `FUN_0890A984` (stop matching, `FUN_08903C58`, adhocctl disconnect via `FUN_0890314C` = `sceNetAdhocctlDisconnect`), `FUN_0890A69C` (delete, unlink listener), release port | enter `6DC30`, update `6DC54` -> state 0 |
| 3 | **host, lobby open**: update `FUN_08A6EF6C(L)` every frame (rebuild record R from the matching member list and re-broadcast it, 3.4) | event 11 (start) -> state 4; event 15 -> close (`FUN_08A6EEEC`) + state 0 (`6E76C`) |
| 4 | **host, start**: enter `FUN_08A6EF6C` + `FUN_0890AAE4(M, R, 0x970)` (helper slot `+0x24`, matching state 6 = accept every pending member with the final record); sub-state 0 `6D9D4`..; sub-state 1 (`6DA08`): when the matching state is 7 (all established) `FUN_0890AB4C(M, "EXIT\0\0\0\0", 8)` **sends the 8-byte marker `EXIT`** (string at `0x08A6DB00`) to every member and sets matching state 5; sub-state 2 waits | event 7 (data acked) -> state 7; event 9 -> state 3 (`6D968`) |
| 5 | **guest, searching**: update `FUN_08A6F03C(L)` copies the hello records of all discovered rooms (`FUN_0890AC34` count, `FUN_0890ABE0(i)` record) into `L+0xB98..` (16 x 0x970) | event 13 -> state 6 (arg = room index); event 15 -> close |
| 6 | **guest, joining**: enter `6DD20`: `FUN_0890AA1C(M, idx)` = select target (join request carrying the guest's own 0xF0 card as option data); `+8 = idx` | events (`6DE00`, jump table `0x08A6E050`): 2 (denied) -> state 5; 5 (member bye) with the host MAC -> state 7 if joined else 5; 6 (data): if the 8 bytes equal `"EXIT"` (`FUN_08935970` at `0x08A6E028`-ish constant) sub-state 1 and a **5 s** timer (`DAT_089C9F54*5`, `6DF50`) -> state 7; event 14 (cancel) -> `FUN_0890AA80` (cancel target) + state 5 |
| 7 | **close and hand over**: same as state 2 (`FUN_08A6EEEC`) | update `6E0AC` -> state 0 |
So the adhocctl group is **left** when the room is full-and-locked; the battle then uses the net object `DAT_089D8364` with its own connect handshake (section 4).

### 3.3 Matching events -> app listener -> screen messages [C]
EBOOT dispatch `FUN_0890AE50(M, ev, mac, optLen, opt)` (matching events as in lobby.md section 1) forwards to the helper (`M+0x1BC`) and to the owner (`M+0x1B4` = listener vtable `0x08A6F8B0`):
| Matching ev | helper work | listener slot -> app event (`FUN_08A6E32C(sm, L, appEv, arg)` + `**(L+4)+0xC`) | screen message (table `0x08A6D6CC`: appEv -> msg `{0:0,1:1,2:3,3:2,4:4,5:5,8:6,9:7}`) |
|---|---|---|---|
| (adhocctl group created) | state 3 | `+0x0C` -> appEv 0 | 0 |
| (adhocctl disconnected) | state 0 | `+0x14` -> appEv 1 | 1 |
| 2 join request | host: add member (MAC, 0xF0 card, `FUN_0890B9B4`; max `9`), only while matching state 1 | `+0x1C` no-op | - |
| 3 leave | host: remove member (`FUN_0890BB3C`) | `+0x24` no-op | - |
| 4 denied | | `+0x2C` -> appEv 2 | 3 |
| 5 cancelled | | `+0x34` -> appEv 4 | 4 |
| 6 accepted | guest: copy the host record | `+0x3C` -> appEv 3 (`FUN_08A6F350`: copies the **0x970 bytes** of option data into `L+0x228`) | 2 |
| 7 established | state 7 | `+0x44` no-op | - |
| 10 bye | | `+0x54` -> appEv 5 (arg = MAC) | 5 |
| 11 data | | `+0x5C` -> appEv 6 (arg = data ptr, 4th arg = len) | - (sm only) |
| 12 data ack | | `+0x64` -> appEv 7 | - (sm only) |
| 13 data timeout | state 7 | `+0x6C` no-op | - |
| (member timeout, `FUN_0890B53C`) | | `+0x74` -> appEv 8 (arg = MAC) | 6 |
| `+0x7C` (arg 4 bytes) -> appEv 9 | | | 7 [G: caller not found] |
| `+0x84` -> sm state 2 (`FUN_08A6F5E8`, close) | | | [G: caller not found] |
Other listener objects (vtable slots of `0x08A6D660`): `+0x0C -> msg 8`, `+0x14 -> msg 9`, `+0x1C(code) -> msg 10 (arg)`, `+0x24 -> msg 11`, `+0x2C -> msg 12`: the **setup-module / net-object owner events** (lobby.md section 5, codes 1..5: timeout, ready timeout, not ready, connection lost) forwarded by `FUN_088F70A8 / 7108`. The adhocctl error listener (`0x08A6D6A8 +0xC -> FUN_08A6D1B0`) maps PSP error `0x80410B0F` -> msg 15, `0x80410B09` -> msg 14, `0x80410B03` -> msg 13, stores the code in `A2+0x260` and sets the top screen's next id to 13.

### 3.4 Records [C]
* **Member card** (0xF0 bytes, `FUN_08A6F76C`): `+0x00` 6-byte own MAC (`sceWlanGetEtherAddr`, import `0x089C5918`), `+0x08` 0xE8 bytes = the start of the **profile record** built by `FUN_088F58C4` from the save (name at card `+0x38` = profile `+0x30`, see menu-comm.md section 9),
  `+0xEC` byte = 1 when `scePower_IsPSPNonFat` (`0x089C5808`) is 1.
* **Room record R** (0x970 bytes = what the host sets as the matching hello option and what guests list): `+0x000..0x95F` ten member cards (host = card 0, guests in helper order, empty = zeroed `FUN_08905848/FUN_088F4B68` init),
  `+0x960` u16 **member count**, `+0x962` s16 **level id** (host's `FUN_08A6ED20` third argument; -1 custom, 0..2 Lv 20/50/100), `+0x964` **8 ASCII digits** from the LCG `x*0x343FD + 0x269EC3` seeded by `FUN_089C5FB8` (random room key; later the key of the net session), `+0x96C` NUL.
* **Discovery**: the host publishes R with `FUN_0890A8C4` (`sceNetAdhocctlCreate("MLOBBY")`, matching host mode with `max 10`, hello option = R) and refreshes it every frame in sm state 3 via `FUN_0890ABC4 = FUN_08903FDC` (SetHelloOpt) after `FUN_08A6EF6C` copied each pending guest's card (helper entries, option data = the guest's 0xF0 card) to card `i+1`. Guests join the adhocctl group `MLOBBY` with their own card (0xF0) as option data and read hellos.
* **Host / guest roles** are fixed by who pressed which command (host = create, id 0; guests = search/join). **Member id** = index in R (0 = host); every peer finds its own id by comparing its MAC to the card MACs (screen 7 init `7CBE4`, screen 6 init `779F8`).
  The EBOOT matching class `FUN_0890A4E0`: mode `1` host (helper `FUN_0890B824`, 0x138 bytes: up to `max-1 = 9` members each with a 0x970 buffer) / `2` client (helper `FUN_0890BF94`, 0x110 bytes: 16 room records), `FUN_08903684` params as in lobby.md section 1.

## 4. Session start (screen 6) [C]
`779F8`: collects the card MACs except its own (member count `n`, own index `idx`), then
`FUN_088F68E8(&R+0x964 /*8-digit key*/, macs, n, idx /*own member id*/, 1 /*group-lobby flag; LBY passes 0*/, allNonFat)`, `allNonFat` = AND of the cards' byte `+0xEC` over all members.
It creates the 3 PTP channels towards every member (lobby.md section 5: `+0xAE8` = channel 1 = the **room-view channel**, `+0x808` channel 0 = setup blocks, channel 2 = ready barrier), `FUN_08907300(net, 0)` is the ready barrier. Session events (net owner codes, `FUN_088F70A8/7108`) reach the screen as msgs 10-12.
The net session lives on until the battle ends (`FUN_088F6860(0)` frees it only on the abort paths).

## 5. The room view (channel 1) [C]
`FUN_08A6F998(view, role, chan = net+0xAE8, heap, macList(others), n, continue)`:
* `role` = own member id; `0` -> **host delegate** (12-byte object, vtable `0x08A72358`), else **guest delegate** (vtable `0x08A702A0`). `FUN_08904C6C(view, chan, heap, 0x4000, macs, n)` (EBOOT base, `FUN_08904C08` ctor): a 0x4000-byte send ring and a 0x4000-byte receive buffer per peer (state `0x1C` bytes per peer).
* `continue == 1` -> `FUN_08A70904` (keep the tables), else `FUN_08A708C8` (clear all tables `FUN_08A702D0`: members, parties, watchers, `+0x1FC` owner flags). Tables live in **globals**: room table `DAT_09B6DF08`, party record `DAT_09B6E050`, watcher list `DAT_09B6E038`, member state `DAT_09B6EEF8`, result word `DAT_09B6EEF0/EF4`.
* The view `+0x1FC` points to the current owner's **flag word** (`screen+0x214` in screen 7; `+0xB0` screen 8; `+0x60` screen 9; `P+4` in the prep app). Receiving sets bits: 1 = room table, 2 = party record / slot, 4 = result code, 8 = member status.
* Per frame `FUN_08A6FBC4(view)`: `FUN_08904F24` (pump), then flush pending owner notify.
* **Wire format** (`FUN_089050F8`): a message is pushed into the send ring as `{u32 magic 0x47534D41 ("AMSG"), u32 type, u32 length}` followed by `length` payload bytes. `FUN_08904F24` sends the 12-byte header, then the payload (per-peer state 0 -> 1 -> 2 -> 3 -> 4, `FUN_089051E0` validates the magic, `FUN_089051A8` delivers `(type, buf, len)` to the delegate's handler `+0x24`). Host `send` (vtable `+0x1C`, `FUN_08A70954`) broadcasts **types 0x13..0x18** to all peers; any other type is looped back into the host's own handler (so the host processes its own requests with the same code). Guests send types 0..0x12 to the host (`FUN_08A6FC24(view, type, buf, len)`, `FUN_08A6FE00` = send ring has room).

### 5.1 Guest -> host requests (host handler `FUN_08A709EC`, switch on type) [C]
| type | handler | payload | effect |
|---|---|---|---|
| 0 | `70C5C` | 0x1C bytes: `u16[13]` = 0x1A-byte **player name** + s16 member id at `+0x1A` | store in room table entry `id`; when every entry (ids `0..n`) is filled: result code 6, broadcast table (0x13) |
| 1 | `70DB4` | `{s16 id, s16 team}` | team 0 / 1: join Party A / B (max 5, removes the member from the other party and from the watchers); team -1: **become a watcher** (max 8). Broadcast table, then code 0/1 (`720C4`); on failure code 3 arg 0 |
| 2 | `71140` | `{s16 id}` | leave both parties and the watcher list; failure code 3 arg 1 |
| 3 | `71330` | - | **host locks the room**: result code 2, host flag bit 0 (ignores further 1/2) |
| 4 | `7137C` | `{s16 id}` | member done: sets bit `id` in the host's mask; when all other members are done host flag bit 1 |
| 5 | `7140C` | `{id, side, slot}` | claim slot (`side*0x3A+slot*6` in the party record); checks free / within the format's slot count / ordering; else code 3 arg 2 |
| 6 | `7161C` | `{id, side, slot, char}` | set the slot's character id (must be unique on the side), else code 3 arg 3 |
| 7 | `71724` | `{id, side, slot, v}` | slot byte `+2` (seat / set code), else code 3 arg 4 |
| 8, 9 | `717F4`, `7185C` | `{id, side, slot, v}` | slot bytes `+3` / `+4` |
| 10 | `718C4` | 6 bytes `{format, count, judgment flag, rule kind, ruleArg0, ruleArg1}` | party-record header `DAT_09B6E050..055`, rebroadcast 0x14 |
| 11 | `71918` | `{u16 a, u16 b, s16 idx}` | `DAT_09B6E0CA + idx*4` pair, rebroadcast 0x18 |
| 12 / 13 | `71960` / `719A4` | `{s16 id}` | set / clear **ready bit** (bit 0 of byte `DAT_09B6EEFD + id*0x12`); 12 also runs `72120` (all ready? code 4 / 5) |
| 14 (0xE) | `719D8` | 0x170 bytes: u64 feature mask, comment entry, s16 id at `+0x168` | member profile blob -> `DAT_09B6E0E0 + id*0x168`, rebroadcast 0x14 |
| 15 (0xF) | `71A64` | 0x1C bytes: team name (0x1A) + s16 side | `DAT_09B6E074 + side*0x3A`, rebroadcast 0x14 |
| 16 (0x10) | `71AD4` | 0x17 bytes: up to 5 x {char, seat, b2, b3} + side@0x14, count@0x15, member@0x16 | bulk-fill one side's slots for that member |
| 17 (0x11) | `71BC0` | `{s16 side}` | clear a side |
| 18 (0x12) | `71C28` | 0x14 bytes: 9 halfwords + member id | member status record `DAT_09B6EEF8 + id*0x12`, broadcast 0x16, then `72120` |
`72120` (all members ready): every member is placed (in a party or the watcher list) or has its ready bit set; then the format check: format 0 (**tournament**): each side's filled slots are contiguous from the top; format 1 (**round-robin**): the first `count` slots of both sides are all filled. Pass -> **code 4**, fail -> **code 5**.

### 5.2 Host -> everyone broadcasts [C]
| type | sender | payload | receiver (`FUN_08A70000`) |
|---|---|---|---|
| 0x13 | `71CE0` | 0x142 bytes: room table: 10 x 0x1C entries (+0x1A = member id, -1 empty), `+0x118` 2 x {5 ids, count} (party lists), `+0x130` 8 watcher ids, `+0x140` watcher count | copies to `DAT_09B6DF08`; flag 1; **replies type 4 (2 bytes: own id)** [the ack the host counts] |
| 0x14 | `71D98` | 0xEA0 bytes = `DAT_09B6E050..EEF0`: header (format, count, judgment flag, rule kind, args), 2 x 0x3A side records (5 x 6-byte slots `{member, char, seat, b3, b4, b5}` + 0x1A team name + pad), per-member pairs, per-member 0x168 blobs | copies; flag 2; ack |
| 0x15 | `71E44` | `{u32 code, u32 arg}` (`DAT_09B6EEF0/EF4`) | stored, flag 4 |
| 0x16 | `71EB4` | 0x14 bytes: member status | `DAT_09B6EEF8 + idx*0x12`, flag 8 |
| 0x17 | `71F78` | 8 bytes `{side, slot, 6-byte slot entry}` | party record slot, flag 2 |
| 0x18 | `72044` | 6 bytes `{u16, u16, s8 idx}` | `DAT_09B6E0CA + idx*4`, flag 2 |
**Result codes** (type 0x15, consumed in screen 7 `7D40C`): 0 = all placed, **start the 10 s countdown** (`DAT_089C9F54 * 10` with 60.0 = 600 frames; the host on expiry sends type 3); 1 = not all placed, stop countdown; 2 = room locked -> screen 7 state 4 (host -> screen 8, guests -> screen 9); 3 = request rejected (arg 0..4 = which request) -> state 1; 4 = all ready and valid; 5 = ready but a slot is open (texts 189 "A character has not been set...", 191, 198); 6 = member table complete -> party select begins. [C for the code values, G for the exact text mapping.]

### 5.3 Party record layout [C]
`DAT_09B6E050` (0xEA0): `+0` format (0 tournament, 1 round-robin), `+1` rounds (3 / 5), `+2` judgment flag (1 = preset-level rule), `+3` rule kind (host sends 7), `+4`, `+5` rule argument (level id), `+6 + side*0x3A + slot*6`: slot entry `{memberId (s8, <0 empty), charId, seat code, b3, b4, b5}`, `+0x1E + side*0x3A` 0x1A-byte team name. This is exactly the `DAT_09B6E050 / E056` data that `FUN_08AB78E8` reads when it writes the setup block ([menu-comm.md](menu-comm.md) 4.3).

## 6. Host decisions in the room [C]
1. **Level / custom**: screen 2 -> `A2+0x25C` -> matching `id` in R (`+0x962`) and, later, the type-10 message (`{format, count, level>=0, 7, 0, level}`).
2. **Start** (screen 3) -> sm event 11 -> section 3.2 state 4 -> `EXIT` marker -> all peers close the lobby (`MLOBBY` group left) -> screens 6 -> 7.
3. **Lock**: the 10 s countdown on screen 7 ends on the host -> type 3.
4. **Format**: screen 8 -> type 10; the broadcast 0x14 makes every peer leave for the prep app.

## 7. Starting the fight and coming back
### 7.1 Exit (`FUN_08A6D3A8`, result `A2+0x274`) [C]
* Common: free `+0x144`, music `FUN_088D5528`, screen manager `FUN_08A79C8C`, text `FUN_08A746BC`, lobby `FUN_08A6ECF4(L)` (sm close, **matching deleted**: `FUN_08903650(M, 2)`), `FUN_08A7487C(heap)`, `FUN_088F707C(0)`, unlink the adhocctl listener.
* **0** (start menu): `DAT_089D8140+0x1C &= ~1`, `FUN_08A6D790(DAT_08A6D7E0)` (free the room view), `FUN_088F6860(0)` (free the net object / setup block / slot table), `FUN_089E0BDC(startMenu, 0)`.
* **1** (battle): if `DAT_09B6E052 == 1` (preset-level rule) `FUN_08900C04(DAT_089D8140, DAT_09B6E053, DAT_09B6E054, DAT_09B6E055)` and `DAT_089D8140+0x1C |= 1`, else clear that bit; then **`FUN_08A9CE10(heap A2+0x134, block A2+0x138, ...)`** = `FUN_08A97E34(DAT_08AA3F44, kind 3, sub 2, 0, 0)`, `prep+0x138/0x134 = heap block / heap`, `DAT_09B6F2A4 &= ~1`. The heap, net object, and the **room view (`*DAT_08A6D7E0`) survive**; the lobby's own matching is gone. The prep app (shared `DAT_08AA3F44`, `FUN_08A98128/8148`, [menu-comm.md](menu-comm.md) 4.2) runs with kind 3, `+460 == 2` (the "MULTI_LOBBY" sub kind).
### 7.2 Prep app steps relevant here [C]
* `FUN_08A9C068` -> `FUN_08AB7644(P, heap, 2 /*group*/, ownId, ...)`: `P` **reuses the existing room view** (`FUN_08AB6DAC(P) == 0` means a view exists: `FUN_08AB6D58` returns it) and replaces its owner flag pointer by `P+4`; party team-edit screens (character picks, `mess_pk_party_setting_0`) send types 5 / 6 / 7 / 8 / 10 / 11 / 15 / 16 / 17 / 18 (`FUN_08AB4A70`, `5008`, `5170`, `52D8`, `4C30`, `541C`, `5614`, `5670`, `5D58`) and type 0 (`4990`) / 14 (`FUN_08A6FC94`).
* Ready barrier: `FUN_08AB4930`: `FUN_08907300(DAT_089D8364, 0x32)` (50 s timeout) when entered after a fight.
* `FUN_08AB78E8` (host writes header / members / team names, every member writes its slots, then `FUN_088F6A24(0)`): [menu-comm.md](menu-comm.md) 4.3. Finaliser `FUN_08A9D72C`: started -> `FUN_08AB74FC` = battle **mode 5** ([menu-comm.md](menu-comm.md) 4.2). The member's fight index and watchers: `FUN_08907000`.
### 7.3 Return after a fight [C code / G flow]
After the match the EBOOT's default phase callbacks re-enter the prep app through `FUN_08A97FA4` with kind 3 and the `0x80` "continue" flag; `FUN_08AB4930` re-runs the ready barrier. The room view is kept **with its tables** (the `continue` argument of `FUN_08A6F998`, `FUN_08A70904`), so party assignments and member entries persist: the group goes straight back to the party / character screens ("MULTI_LOBBY_CONTINUE", `FUN_0892A958` rebuilds the MAC list from the net object and calls `FUN_08A6F998(..., continue = 1)`), without a new lobby. Cancelling in the prep app (`FUN_08AB5FA8` = `FUN_088F69F8` stop session) and not-started exit (`FUN_08A9D72C`, kind 3 with `+460 == 2`) restart the whole app: `FUN_08A6CF2C` (screen 0). The party battle result screen has the online path of menu-comm.md 4.2.

## 8. Errors, disconnects, leaving [C]
* Lobby phase: adhoc errors (screens 13 / 14), matching timeouts / bye (screen 5 messages 5, 6 -> text 218), host closing: host leaves (command 15) -> sm state 2 -> every guest's matching sees bye / timeout.
* Room-wait timeout: guest in state 2 of screen 5 waits 30 s; party select countdown is 10 s; the guest `EXIT` wait is 5 s.
* Session phase (screen 6, 7, 8, 9): net owner events (msgs 10-12) -> screen 15 ("Room has been deleted due to a connection error", 0/218) or, if the net object exists and the error is the restart request, `FUN_088F69F8` and screen 0. The disconnect dialogs on screens 7 / 8 / 9 (0/188) say that **leaving disconnects everybody**.
* Every path that returns to screen 0 / the start menu stops the net session (`FUN_088F69F8`) and the start menu itself tears down the net layer (`FUN_0890E704`).
* No resync in the lobby: the lobby layer is lock-free matching data; consistency comes from the single host writer of the party tables.

## Unknowns
* Callers of listener slots `+0x7C` (appEv 9, 4-byte arg) and `+0x84` (sm state 2), the matching state numbers 2 / 5 / 6 of `FUN_0890A4E0`, and exact helper methods `0x0890BC54`, `0x0890B78C..B7F4` (not in the export; EBOOT matching wrapper not read in full).
* Whether the guest "accept" really happens only at host **start** (read from the helper calls: no explicit accept button exists), and who raises matching event 4 "denied / full".
* Screen 4's selector (no static `FUN_08A79E68(.., 4)` found), the sender of types 12 / 13 (ready) in the prep app, meaning of the 9 halfwords of type 0x12 / 0x16 beyond the ready bit and of the type-11 pair; the `DAT_089D5EAC` frame step of the countdown (zero in the static image).
* Rule ids behind level 0..2 and what `FUN_0890119C(buf, 3, 7, 1)` filters (rule kind 7 variants available in the save).
* Exact text of the "Not enough players" / "Cannot start match" bar messages inside screen 3 (text 174 / 147 appear in other apps' tables as well).
* Whether the in-lobby friend card viewer (`FUN_088FD928`) also hands cards to the save (card exchange): not followed.

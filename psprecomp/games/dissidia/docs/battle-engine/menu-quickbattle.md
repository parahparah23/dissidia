# Quick Battle menu app (menu overlay): screens, option storage, hand-off to the battle

Written 9 Dec 2026. Source: the fresh Ghidra decompile of the **menu overlay** (`~/dissidia/ghidra_out_menu`, read with
`DISSIDIA_GHIDRA_OUT=~/dissidia/ghidra_out_menu tools/gh.py ADDR`), the overlay data segment
(`work_tsgen6/OVL_MENU_APP.bin`, one segment from `0x089DD4C0`), and the EBOOT decompile for the sequencer / referee.
**The menu overlay shares the address window `0x089DD4C0+` with the battle overlay: every address below `>= 0x089DD4C0` is a menu function
unless it says "battle ovl".** Tags: **[C]** confirmed from code / data read, **[G]** guess (names of screens, text meaning; no text pak was read).

Companion docs: modes.md section 1 (scene kinds, `bs_set_mode`), sequence.md (the match sequencer `*0x089D8508`), referee.md (judge, rule header),
ai.md section 6.1 (level / strength / type -> brain). menu-comm.md / menu-other.md (other agents) cover the Communications and the other apps.

## 1. The app object and how it is started

* Singleton app object `DAT_08AA3F44` (pointer in menu data; runtime-filled). Launcher **`FUN_08A97E34(app, kind, a2, a3, flag)`** stores
  `kind -> DAT_09B6EFB0`, `a2 -> DAT_09B6F17C` (only if >= 0), `a3 -> DAT_09B6F180`, clears `DAT_09B6F2A4 bit 0`, `flag -> DAT_09B6F450`, and registers
  the scene callbacks `FUN_08A98128` (init -> `FUN_08A9D0E8(app)`) and `FUN_08A98148` (exit -> **`FUN_08A9D72C(app)` = the finaliser**). [C]
* Callers (modes.md section 1): start menu entry 2 = `E34(app, 0, 0, 0, 0)` = Quick Battle **1v1**, entry 3 = `E34(app, 0, 1, 0, 0)` = Quick Battle **Party**;
  kinds 2 / 3 come from the Communications lobby. `DAT_09B6F17C` (called "+460" in modes.md) = **page variant**: 0 = 1v1, 1 = Party, 2 = Tournament (only with kind 3). [C]
* Scene kind -> battle mode table `0x08AA3F30` = **{4, 4, 8, 5, 5}** [C] (I re-read the five words from the overlay data).
* The per-frame update is `FUN_08A97DA8(app)`: it indexes the **state table `0x08AA3F48`** (53 entries of 8 bytes: `s16 this-adjust, s16 vtable-slot, u32 fn`;
  all adjusts are 0, so each entry is a plain `void fn(app)`) with the state word in the screen block (`screen+0x910`), calls it, then `FUN_08A9C140(app, 0)`
  (per-frame online / network extras for the flag bits `0x20 / 0x40 / 0x80`). [C]
* Init `FUN_08A9D0E8`: allocates a `0x93BC`-byte **screen block** (`app+0x154`, called `screen` below), sets `screen+0x8048 = 1`, `+0x804C = 0x1F` (player character
  default), clears `+0x970` (party flag), zeroes the round blocks (`FUN_08A9BDE0`), `+0x914 = 2` (next state), `+0x8050 = (kind == 2) ? DAT_09B6EFD8 : 0`,
  loads the text pak `text/JP/mess_pk_chara_select_0.bin`, and for `kind == 3` sets the online flag word `+0x81B4` (bit0, plus `0x20` = comm 1v1 variant, `0x40` = comm party,
  `0x80` = comm tournament, chosen from `DAT_09B6F17C = 0 / 1 / 2`). For the offline Quick Battle `+0x81B4 == 0`. [C]

### Screen block fields used here [C unless tagged]
| Offset | Meaning |
|---|---|
| `+0x000` | work heap (0x40000) |
| `+0x004` | UI work (`FUN_088D38F0`), `+0x404` second UI work |
| `+0x884` | text pak handle |
| `+0x910` | **current state** (index into the 53-entry table); `+0x914` = **next state** (set by a leave state, consumed by the "resume" state); `+0x918` / `+0x91C` / `+0x920` transition bookkeeping: `+0x91C` bit 0 = fading, bit 2 = fade done, bit 3 (8) = "preview with rule copy A", bit 5 (0x20) = "preview B" (see 5.4) |
| `+0x924` | byte, "returning from preview" (state 0 re-uses it to skip the first fade) |
| `+0x928 / +0x92C` | the character-select object (`FUN_08A80D24` / `FUN_08A80D8C`), used for **both** the player and the CPU character screens |
| `+0x970` | byte: 1 = Party page is active (set in state 2 when `DAT_09B6F17C == 1/2`) |
| `+0x974 / +0x978` | the **setup page widget** (0x1EEC bytes, ctor `FUN_08AA4FF0`; `+0x978` is the typed pointer) |
| `+0x804C` | **player character** chosen on the first character screen (default 0x1F) |
| `+0x8050` | **CPU character** chosen on the CPU-select screen (0 for kind 0 until picked) |
| `+0x8048` | copy of `+0x804C` for the preview launcher |
| `+0x8058` | byte **go flag**: 1 = "Enter Battle" was confirmed, 0 = the app was left / cancelled. Read by `FUN_08A9D72C` and state 48 |
| `+0x805C` | 0xC8000 buffer for the preview launcher |
| `+0x8060` | 0x154-byte **copy of the selected rule slot** (see 4.3) used by the preview launcher |
| `+0x81B4` | online / variant flag word: bit0 = online lobby route, 0x10 = leave-pending, 0x20 / 0x40 / 0x80 = comm 1v1 / party / tournament, 0x100 / 0x1000 / 0x1000000 / 0x8000000 = setup-page button handshake bits |
| `+0x82E8` | **party request block** (0x7C8 bytes; copied into the party list builder, see 6) |
| `+0x9C4 + i*0x16DC` | **round block i** (i = 0..4; 0 = the only one used by 1v1): 0x16DC bytes, the setup page's whole option state (section 4) |
| `+0x1F44` | word, **index of the "active rule cursor"** returned by `FUN_08AA55CC` (widget `+0x1DF4` = focused row) |
| `+0x1F48 / 49 / 4A` | = round block `+0x1584 / 85 / 86`: resolved stage cursor / resolved judgement index / rule cursor |
| `+0x1F4C` | = round block `+0x1588`: the 0x154-byte rule slot copy |

## 2. State machine (table `0x08AA3F48`)

Screens are built from **groups of four states**: *enter* (N), *loop* (N+1), *leave / fade out* (N+2), *resume* (N+3). A resume state is either a real function or the
16-byte stub `{a0 = app->screen; a1 = screen+0x914; screen+0x910 = a1}` = **"state = next"** (the entries that Ghidra shows as "not found": `0x08A988A8`, `08A98998`, `08A98D10`). [C]
Common helpers: `FUN_08AA1C1C` = **online watchdog** (returns -1 offline; online it returns 1 when the net layer asks to leave, which makes every loop state start its exit fade; corrected in section 15), `FUN_08A9A460` = "character-select object returned a result", `FUN_08A9BEA0` = per-frame UI tick,
`FUN_08A9C538`, `FUN_08A9C55C/5A0` (background / music cue), fade = `FUN_088D54DC` + `FUN_08873D34/DB0`.

| State | Fn | Role |
|---|---|---|
| 0 | `08A9DA38` | **init**: opens the transition layer, clears `+0x91C / 0x92C / 0x978 / 0x9B0 / 0x9B8 / 0x802C / 0x8044 / 0x9C0`; goes to `+0x914` (= 2), or to 1 when `+0x81B4 & 0x80` |
| 1 | `08A98188` | online only: wait for the net layer, then `state = +0x914` |
| 2 | `08A9DD14` | **route** by `DAT_09B6F17C`: 0 (1v1 and comm 1v1) -> state **4** (or 12 when `+0x81B4 & 0x20` and the CPU is already known, `FUN_08AA276C` fills it); 1 (Party) -> **16**; 2 (Tournament) -> **36**. Offline 1v1 also resets the cursor memory with `FUN_08A9C62C` when `DAT_09B6F450 == 0` (zeroes `DAT_09B6F2B4..` stage / level / type / judgement defaults except the "1" defaults). Online (`+0x81B4 & 1`): saves the target in `+0x920` and enters state 3 first |
| 3 | `08A98208` | online: wait for the peer, then `state = +0x920` |
| **4** | `08A9832C` | **Character select (player)** enter: `FUN_08AA0D48(app, 0)` creates the select object (`FUN_08A80D8C`, mode table `0x08AA3C84[kind]` = {2,2,2,4,4}); `state = 5` |
| **5** | `08A9E0E8` | loop. `FUN_08A9A460` result: 2 = **confirmed** -> `+0x804C = FUN_08A81188()` (selected id), `+0x914 = 8` (CPU screen; 0xC for kind 2), `state = 6`; 4 = back (online only); 5 = random-select variant (copies rule slot to `+0x8060`). Fade-out sets `+0x91C` |
| 6 / 7 | `08A983D4` / `08A98420` | leave (free select object, `FUN_08A9A4CC`) / resume (`state = +0x914`) |
| **8** | `08A98458` | **Character select (CPU opponent)** enter: `FUN_08AA0D48(app, 1)` (mode table `0x08AA3C98[kind]` = {6,6,6,4,4}), `state = 9` |
| 9 | `08A984BC` | loop. result 2 = confirmed -> `+0x8050 = FUN_08A81188()`, `+0x914 = 0xC`, `state = 10`; result 4 = back -> `+0x914 = 4`, `state = 10` |
| 10 / 11 | `08A98650` / `08A9869C` | leave / resume |
| **12** | `08A986D4` | **Setup page** enter: `state = 13`, `FUN_08AA0FBC` (create the widget, below), `FUN_08A9CF8C`, `FUN_08A9C55C(app, 4)`, first call of the loop `FUN_08A9E5E0`; sets `DAT_09B6F3E0 \|= 1` online |
| **13** | `08A9E5E0` | **Setup page loop** (section 4.4). Results of the widget (`FUN_08A9A6E0` -> `FUN_08AA53D8`): 1 = **Enter Battle**, 2 = back, 3 = preview A, 4 = preview B |
| 14 | `08A987BC` | leave: destroys the widget (`FUN_08A9A750`), `state = 15` |
| 15 | stub | `state = +0x914`: **0x30** (exit) when 1 / 3 / 4 was pressed, **4** (or 8) when back |
| 16-47 | | Corrected and expanded in section 11-14: 16-19 **Party A-E select**, 20-23 **CPU party select**, 24-27 **battle-method page (unreachable offline)**, 28-31 **party setup page** (5 round blocks), 32-35 **Edit Party**, 36-39 **comm group setup page**, 40-43 **comm slot character pick**, 44-47 **comm Edit Party**. Names [G], transitions [C] (the earlier guess "16-19 party member pick, 20-23 member detail, 24-27 confirm" was wrong) |
| **48 (0x30)** | `08A99EB8` | **exit teardown**: frees the UI objects, the text handles, calls `FUN_088FE9CC` + `FUN_088AC8C8(DAT_089D712C, 0)` **only when the go flag `+0x8058` is 0** (cancel), `state = 49` |
| 49 | `08A9A0D0` | wait for the fade and for the loader (`FUN_0887E718(DAT_089D6998)` idle, `FUN_088AC9A8`), `FUN_08A9A4CC`, then **`FUN_08865158(app + 0x100)` = end the scene** -> exit callback `FUN_08A98148` -> **finaliser `FUN_08A9D72C`** |
| 50 / 51 | `08A9A1D4`, `08A9A210` | prepare the preview (see 5.4) |
| 52 | `08A9A2DC` | **preview launcher**: frees the screen heap, allocates `+0x805C` (0xC8000) and calls `FUN_08AF3130(DAT_08B01CF8, +0x8048, 0, FUN_08A9CEE0, buf, 1, 1, +0x8060, FUN_08A9CF04, 0, 0)` when `+0x91C & 0x20 == 0` (preview A) or `FUN_08AF2F88(DAT_08B01CF8, +0x8060, FUN_08A9CEE0, buf, 0, FUN_08A9CF04, 0)` (preview B); then `FUN_08865184(app + 0x100)` (suspend the scene). `FUN_08AF2F88` initialises `DAT_09B6CDA0..` and `FUN_08B0C074/13C(DAT_08B1CB00 ...)`, i.e. it runs a **battle-engine style sub-scene with the rule slot** [G: the Rules preview / practice]. |

### 2.1 Quick Battle 1v1 screens in order [C transitions, G names]
1. **Character Select (you)** = states 4 -> 5 -> 6 -> 7. Writes `screen+0x804C`.
2. **CPU Select (the opponent)** = states 8 -> 9 -> 10 -> 11. Same select object class (`FUN_08A80D8C`) in mode 6 (the first screen uses mode 2). Writes `screen+0x8050`. **This is what the user-visible "CPU Select" is: there is no separate builder for it**; the opponent is a plain type-5 member record (section 5.3). Back from here goes to state 4.
3. **Setup page** = states 12 -> 13 -> 14 -> 15 (STAGE, STRENGTH (CPU), LEVEL (CPU), TYPE (CPU), RULES, JUDGMENT; section 4). Back goes to state 8.
4. **Exit** = state 48 -> 49 -> scene end -> `FUN_08A9D72C` (section 5). Battle start; after the fight the EBOOT's phase callbacks re-enter via `FUN_08A97FA4(app, mode, slot, sub, flag)` (modes.md).

Party (variant 1) after state 2 goes to 16 (party member screens, section 6). Tag-team (2v2) has **no screens of its own in the retail overlay**: tagteam.cpp / `tagteam_menu.cpp` reuse the Party request (`kPartyHead`, sequence.md) [L, not re-checked here].

## 3. The option lists (what the user sees)

The setup page keeps all choices in the **round block** (0x16DC bytes; `rb` below) inside the widget (`widget->inner + 0x710`, `inner = *(widget + 0x1EE4)`), and the screen holds a copy at `screen + 0x9C4`
(`FUN_08AA5544` copies it out on confirm, `FUN_08AA2628` saves it to the cursor memory `DAT_09B6F2B4...`). [C]

### 3.1 Round block layout [C]
| `rb +` | Size | Meaning |
|---|---|---|
| `+0` | s8 | **STAGE cursor** = position in the stage list (0 = Random) |
| `+1` | s8 | **LEVEL cursor**: 0 = Auto, `n` (1..max) = level `n`. No list table: the value is the cursor itself |
| `+2` | s8 | **TYPE cursor** = position in the type list (0 = Random) |
| `+3` | s8 | **STRENGTH cursor** = strength tier 0..8 (screen "1..9", default **4** = "5 Average": `FUN_08A9BDE0` writes `+3 = 4`, all others 0) |
| `+4` | s8 | **JUDGMENT cursor** = position in the judgement list (0 = None) |
| `+5` | s8 | **RULES cursor** = position in the rules list (0 = None) |
| `+6..+0xA` | s8 x5 | element **count** of the five lists (stage, level, type, strength, judgement) |
| `+0xB` | s8 | count of the rules list |
| `+0x11 + 0x40*k` | s8[] | **list k** (k = 0 stage, 1 level, 2 type, 3 strength, 4 judgement): each byte = an **entry index** into the static table of that kind (`PTR_DAT_08AB2344[2k]`, 12-byte entries `{value, text id, flag}`); `FUN_08AB0F80(rb, k, i)` returns the entry of list position `i` |
| `+0x151` | s8[] | **rules list**: 0 = None, `n` = slot `n - 1` (built-in slots 0..4 first, then the active user slots) |
| `+0x194 + 0x154*s` | 0x154 | rule **slot** `s` (copy of the slot struct, `FUN_08ab11a8`/`12e8`, built from the `orru` data, modes.md section 5) |
| `+0x1584` | s8 | resolved stage cursor, `-1` when Random was rolled (written by `FUN_08AB1510`) |
| `+0x1585` | s8 | resolved judgement cursor, `-1` when Random (written by `FUN_08AB1610`) |
| `+0x1586` | s8 | resolved rules cursor (written by `FUN_08AB16A8`) |
| `+0x1588` | 0x154 | **selected rule slot copy** (zeroed by `FUN_0892A13C` when the cursor is None); the byte at `+0x1584..86` plus this block are what the screen block `+0x1F48..` / `+0x1F4C` see |

The init `FUN_08AB0CC8(rb, rulePreset, ruleSlotOrNull, a, b)` (offline) / `FUN_08AB0E30(.., net peer)` (online): fills each list with `0..count-1`, then
rebuilds **stage list** with `FUN_08AB1030(rb, mask)`, **judgement list** with `FUN_08AB1100(rb, mask)`, **rules list** with `FUN_08AB11A8`. [C]

### 3.2 Per-option data
* **STAGE** (kind 0, table `0x08AB21A0`, 35 entries `{value, text, flag}`): entry 0 = Random (value 0, text 0x1E); entries 1..34 have value = own index and text ids
  `0xC..0x21` shuffled for display. **The list shows entry 0 plus every entry whose unlock bit is set**: `FUN_088AD574()` returns a 64-bit mask built from the EBOOT table at `0x089D6F58`
  (12-byte rows `{bit, profile flag or -1, stage id}`; `-1` = always open, otherwise the profile flag word `*DAT_089D726C` bit). The "1/20" in the screenshot is Random + 19 open stages.
  Real battle stage ids come from the **map tables** `PTR_DAT_08AB24A8[type][list value]` (35 s16 each, `0x08AB23A0 / 23E8 / 2430`; `-1` for Random):
  type 0 = `[-1,21,22,24,26,27,28,29,30,31,32,37,36,33,34,35,140,139,137,138,4,5,7,9,10,11,12,13,14,15,20,19,16,17,18]`;
  type 1 (CPU char `0x17`) replaces list value 12 (36) by **74** and 31 (19) by **71**; type 2 (online group page) replaces 2 / 4 / 21 / 23 / 5 ... by 23 / 25 / 6 / 8 (the other-time / other-version ids).
  Type = `2` for page mode 2, `0` for page mode 1, else `(opponent char == 0x17)` (`FUN_08AA54B8`). [C]
* **STRENGTH (CPU)** (kind 3, table `0x08AB205C`, 9 entries value 0..8, text 0xD..0x15): list value = **tier row 0..8** = screen value - 1. [C]
* **LEVEL (CPU)** (no table): cursor 0 = **Auto**, 1..`max` = level. `max = FUN_08AB1470(rb, X) -> rb+7 - 1` where the count is `X + 1 + 10 * (number of profile flags 0x3A2..0x3A9 set)` capped at 101 (so max 100). `X` is `inner+0x1E54` = `byte[char record + 1]` offline (the player's character value, `FUN_08AA4230`), or a table value online [G: the character's own level / level cap]. The cursor is clamped to `count - 1`.
  **Auto level** (`FUN_08AB13A0(rb, playerLevel)`): `playerLevel + s16[tierRow*0x14 + 10]` of the strength table (`FUN_088B6688` = `DAT_089D7304 + tier*0x14`, +10), at least 1; when `playerLevel == -1` it returns `0xFF`. The Auto value is **shown** in the page; the in-game builder repeats the same rule from the member record (5.3). [C]
* **TYPE (CPU)** (kind 2, table `0x08AB20D4`, 9 entries): entry 0 value `-1` = **Random**, entries 1..8 value 0..7 (text 4..0xC). [C]
* **RULES** (cursor `+5`, list `+0x151`): None + 5 built-ins + active custom slots (modes.md section 5). [C]
* **JUDGMENT** (kind 4, table `0x08AB2158`): value 0 = None (text 0x1A), 1 (0x1B), 2 (0x1C), 3 (0x1D), `-1` = Random (0x1E). The list is `None`, then entry `k+1` for every set bit `k` of the mask from `FUN_088AD7BC()` (EBOOT table `0x089D70FC`: **bit 0 <- profile flag 0x399, bit 1 <- 0x398, bit 2 <- 0x39A**), then **Random only if at least one real judgement is unlocked**. The "1/5" in the screenshot = all three unlocked. Display order matches the user's "None, Cosmos, Chaos, Double, Random", so value **1 = Cosmos, 2 = Chaos, 3 = Double** [C order, G names: the text pak was not read]. [C]

### 3.3 Rows of the page
The page's row-to-cursor map is a word table chosen in `FUN_08AA6F0C` (page build) and `inner+0x71C`, row count `inner+0x720` (row 0 = the **Start / Enter Battle** row, rows 1.. map to cursors):

| Page | Table | Rows after row 0 (cursor offsets in `rb`) |
|---|---|---|
| mode 0, CPU not char 0x17 (**Quick Battle 1v1**) | `0x08AA8790` | Stage `+0`, Strength `+3`, Level `+1`, Type `+2`, Rules `+5`, Judgment `+4`. Row count 7, **6 if the judgement list has < 2 entries** (Judgment row hidden) |
| mode 0, CPU char 0x17 | `0x08AA87C4` | Stage `+0`, Level `+1`, Rules `+5` (no Strength / Type / Judgment; Judgement is forced to 0 in 5.2) |
| mode 1 (comm 1v1) | `0x08AA87A8` | Stage, Rules, Judgment |
| mode 2 (comm group) | `0x08AA87B4` | Stage, Type?, Rules, Judgment (`{0, 2, 5, 4}`) |

Page mode = `inner+0x58C` = `0x08AA3CAC[kind]` = {0, 0, 1, 2, 2}. [C]

## 4. Setup page widget

* Created in state 12 by `FUN_08AA0FBC`: `FUN_0885C6CC(..., 0x1EEC)` + ctor `FUN_08AA4FF0`; `FUN_08AA5124` (offline) copies a 0x30-word config `{page mode, player char, CPU char, DAT_09B6EFE0, DAT_09B6EFDC, + the saved rule slot}` to `inner+0x58C`
  and the saved round block `screen + 0x9C4` to `inner+0x710`. The widget runs its own state machine (`inner+4`, 6-entry table `0x08AA8A6C`: 0 / 1 = init, **2 = `FUN_08AA58D4` main loop (offline)**, 3 / 4 = leave transitions, 5 = `FUN_08AA5B6C` main loop (online)). `FUN_08AA53D8` dispatches it. [C]
* The main loop polls button masks `DAT_08AA8808..882C` through the pad object (`FUN_088729A0(0)` vslot `+0x14`): mask **4** (confirm) -> result **1** (if no row popup is open; with a popup open it closes it), **8** (cancel) -> result 2, **0x1000** -> result 3, **0x10000** -> result **4 only if `FUN_08AA5524 >= 0`** (a rule other than None is selected) [masks are the engine's logical bits, the physical mapping was not traced: G]. Row changes: `FUN_088D688C(inner+0x1DF0)` -> **`FUN_08AA637C`** opens the choice popup for the focused row (list `inner+0x1E1C`, cursor = `rb[rowTable[row-1]]`, count = `rb[6+k]`), the popup item choice writes back the cursor in **`FUN_08AA6994`**. [C]
* Before the result is returned `FUN_08AA58D4` writes `0x558 = result` and the widget state (3 for cancel, 4 otherwise). In the online loop the resolve calls `FUN_08AB1748(rb)`, `FUN_08AB16A8(rb)`, `FUN_08AB1610(rb)` run and the cursors are copied to the net block (`+0xF0 / +0x104 / +0x118`).
* **State 13 reaction** [C]: first `FUN_08A9A890`: `FUN_08AA5544(widget, screen+0x9C4)` = **resolve + copy**: runs `FUN_08AA54B8` (stage), `FUN_08AA5504` (judgement), `FUN_08AA5524` (rule slot into `rb+0x1588`) and then copies the 0x16DC bytes of `rb` to `screen+0x9C4`; also `screen+0x1F44 = FUN_08AA55CC`.
  * result **1** (offline): `FUN_08A9A8DC(app)` **builds the 1v1 request** (5.2), sets `+0x8058 = 1`, and starts the fade (`+0x91C |= 1`). When the fade is done (`+0x91C & 4`): `+0x914 = 0x30`, state 14.
  * result **2**: `+0x1F44 = 0`, state 14 with `+0x914 = 4` (player select) for kind 2, else **8 (CPU select)**.
  * result **3** / **4**: copy `screen+0x1F4C -> +0x8060` (0x154 bytes), `+0x91C |= 8` / `0x20`, fade, then `+0x914 = 0x32` (**preview**, states 50-52).
* A rule other than None also makes `FUN_08A9A8DC` call `FUN_0891ABE0(request, screen+0x1F4C)` (5.2).

Resolution detail (what Random does) [C]:
* **Stage Random** (`FUN_08AB1510`): list value 0 maps to `-1`; then `rand % (count - 1) + 1` -> a uniformly chosen **non-Random** list position; `rb+0x1584 = -1`. LCG is the menu's `DAT_09B6F454` (`x = x*0x343FD + 0x269EC3`, `>>16 & 0x7FFF`).
* **Judgement Random** (`FUN_08AB1610`): value `-1` -> `list[rand % (count - 1)]` over the positions **0..count-2, which includes None**; `rb+0x1585 = -1`. (So in 1v1 Random can pick None, Cosmos, Chaos or Double.)
* Each of these runs **twice** on confirm (once in `FUN_08AA5544`, once in `FUN_08A9A8DC`): **the second roll is the one used** (the builder call). [C]

## 5. Enter Battle path

### 5.1 `FUN_08A9D72C(app)` (the finaliser, scene exit callback) [C]
1. `FUN_08A9C490(app)` zeroes `screen+0x9390..` (UI state), frees the text pak (`+0x884`).
2. Reads `go = screen+0x8058`, `party = screen+0x970`, `online = screen+0x81B4 & 1`; if online `idx = FUN_08AB47BC(app+0x894)`.
3. `FUN_08A9C328` clears the per-slot result globals (`DAT_09B6EFB0 + 0x77..0xA0` words).
4. **If go != 0** and `kind != 3`:
   * `party == 0` (1v1): **`FUN_0891B8C0(*DAT_089D8508, app + 0x158)`** = the 1v1 request (builder, 5.2) is applied to the match sequencer.
   * `party != 0`: `FUN_08A9BD8C(app)` (registers three event callbacks `FUN_08889ED4(0..2, FUN_08A9CF48, 1)`), builds a **party list builder** `FUN_08AB24B8(buf, screen+0x82E8)` (vtable `0x08AB2820`, apply = `FUN_08AB2500`, 6) and hands it to `FUN_0891B8C0`.
   * `FUN_0891B96C(seq, 0, 0)` resets the sequencer progress.
   * offline: `FUN_08AA2628(app, DAT_09B6F17C != 0)` saves the choices to the cursor memory (`DAT_09B6F2B4..`, restored next time by the page init); online: `FUN_08AA1FA8` mirrors them into the net globals.
5. `FUN_08A9C1FC`, `FUN_0887E684(DAT_089D6998)`, frees `screen`, `FUN_08A980C8`.
6. **go == 0** (cancel): kind 3 with variant 2 -> `FUN_08A6CF2C`; kind 2 / 3 -> `FUN_08A1B278(commApp, 7, 0)`; else `FUN_089E0BDC(startMenu, 0)`.
7. **go != 0**: online -> `FUN_08AB74FC(idx)` (`bs_set_mode(5, slot, 0)` + `FUN_08889808`); offline -> **`FUN_0888964C(bs, *(0x08AA3F30 + kind*4), 0, 0, 0)` then `FUN_08889808(bs)`** = mode 4 for kinds 0 / 1, 8 for kind 2, 5 for kinds 3 / 4 (modes.md). 1v1 and Party both end in **mode 4**.

### 5.2 The 1v1 request (builder at `app + 0x158`) [C]
Built by `FUN_08A9A8DC` (state 13, result 1). The object is class `FUN_0891A810` (vtable `0x089CE620`, apply = **`FUN_0891AC28`**), ctor `FUN_0891A848`: two **member records of 0x2E8 bytes at `+4 + side*0x2E8`** plus a **round record of 0x168 bytes at `+0x5D4`**.
* Side 0 (you): `FUN_0891A970(builder, 0, char = screen+0x804C, form = char record +0x774)` = a **type-4 member record** (`+0 = 4`, `+0x10 = char`, `+0x11 = form`, `+0x12 / +0x13 = -1 / 1`). It is built through `FUN_088FAA4C` in the sequencer (the player's saved character, with assist). 
* Side 1 (CPU): `FUN_08A9A828` first (`FUN_0891A970(builder, 1, ...)` for the visual pre-roll), then **`FUN_0891A9B4(builder, 1, char = screen+0x8050, strength tier = list value of kind 3, level cursor = rb+1, type = list value of kind 2, -1, -1, 0xFFFF, 0xFF)`** = a **type-5 member record**: `+0 = 5`, `+0x10 = char`, `+0x14 = strength tier`, `+0x15 = level cursor (0 = Auto)`, `+0x16 = type (-1 random, else 0..7)`, `+0x11 / 0x12 / 0x13 / 0x17 = ...`. The CPU char `0x17` branch skips Strength / Type (the page hides them) and passes `FUN_08AA5504(..) = 0` for Judgement.
* Round record (all three are written by tiny EBOOT setters):
  * `FUN_0891ABD0(builder, stage)` -> `builder+0x5D4` (s16) = **battle stage id** from `FUN_08AA54B8` -> `FUN_08AB1510` (the map tables of 3.2) = **round record `+0`**;
  * `FUN_0891ABD8(builder, judgement)` -> `builder+0x5D6` (s16) = **judgement value 0..3** (`FUN_08AA5504` -> `FUN_08AB1610`, forced 0 when the CPU is char 0x17) = **round record `+2`**;
  * `FUN_0891ABE0(builder, screen+0x1F4C)` -> `builder+0x5E8` = the selected **rule slot** (0x154 bytes) = round record `+0x14` (only when the rules cursor >= 0).
  * Defaults from `FUN_0891A15C`: stage `0xFFFF`, judgement 0, seed word `-1` (= random), `+8 / +0xA / +0xC` `0xFFFF`, `+0xE = 0`, **judge halfwords `+0xC .. +0x13` = `(-1, 0), (-1, 0)`**, i.e. no quest judges.
* **Apply `FUN_0891AC28(builder, seq)`**: `seq[0] = 1` (active), `seq[1] = 1`, per side list count `seq+0x48 + side*0xEA8 = 1`, copies the two member records (0x2E8 bytes) to `seq+0x68 + side*0xEA8`, and the round record (0x168 bytes) to **`seq + 0x1D98`** (round block 0 of the sequencer, stride 0x168). [C]

### 5.3 What the sequencer does with it (`FUN_0891CFC4`, sequence.md) [C]
For side 1 type 5 (only when side index != 0 and the normal path, `local_60 == 0`) it calls
`FUN_088FA2AC(side, char = member+0x10, tier = +0x14, level = (word+0x90 & 1) ? playerLevel + level : level, type = +0x16, playerLevel = FUN_088CBAD0(side0 record), ...)` (ai.md 6.1; Auto resolves inside `FUN_088B3B98`).
Side 0 (type 4) goes through `FUN_088FAA4C`. There is **no other builder** for the 1v1 CPU: the "CPU 9960 HP vs 9321" difference mentioned in ai.md is a **different character / level**, not a different code path (ai.md open item, see 8).
The **per-fight rule block** is then assembled from the round block `rb_seq = seq + 0x1D98 + side_index*0x168` (index of the larger "played" counter):
| Round block | -> per-fight block (`local`, 0x168 bytes, stored at `seq + 0x25A8` and later the live block `0x09AFDE48`) |
|---|---|
| `+0` stage (u16); `0xFFFF` -> `FUN_088AD6D8()` (uniform random **open** stage from the unlock mask); a type-1 member with an object-table stage (`FUN_088BBD8C(id)+4`) or a type-5 member whose record `+0x26` is >= 0 **override** it | `+4` (u16), live `0x09AFDE4C` |
| `+2` **judgement** (u16): `(char)value == -1` -> `FUN_088AD8A8()` (uniform random **real** judgement among the unlocked ones, never None; only used by the Party route); else the value | **`+0xA` (byte) = live `0x09AFDE52` = byte 2 of the rule header word `DAT_09AFDE50`** |
| `+4` seed (u32): `< 0` -> `sceKernelGetSystemTimeLow & 0x7FFFFFFF` | `+0` (live `0x09AFDE48`) |
| `+8` (s16): `< 0` -> `FUN_088F47E0(10)` (option id 10 of the Options screen, `optp` / save byte `DAT_089D712C+0x1DE04+10`) | `+9` (byte 1 of the header; read by `FUN_08B0D5B4`, camera / HUD) |
| `+0xA` (u16), `+0xC..+0x12` judge halfwords | `+6`, and the four **judge halfwords `0x09AFDFA8..AE`** (they stay `-1, 0, -1, 0` for Quick Battle) |
| `+0x14` rule slot (0x2A x 8 bytes) | `+0xC .. +0x160` (live `0x09AFDE54`; scalers at slot `+0x1A` = `0x09AFDE6E`) [C: `0x09AFDE54 + 0x1A = 0x09AFDE6E`] |
The header bytes 0 (rule kind) and 3 (module flags) are written afterwards by the mode load step (modes.md section 4). The block is copied between `bs+0x20C8` and the live block by `FUN_088FB1A4` / `FUN_088FB028` (both read in this session). [C for the layout, G for the exact moment of the copy into the live block]

## 6. Party / Tournament route (summary) [G on names]
* Page variant 1: states 16-35, page variant 2 (online only): 36-47. The screen keeps **five round blocks** (`screen + 0x9C4 + 0x16DC*i`) and a **party request block** at `screen+0x82E8` (0x7C8 bytes) that `FUN_08AB24B8` copies into the list builder (vtable `0x08AB2820`).
* `FUN_08AB2500(builder, seq)` (apply) [C]: `seq[0] = 1`, `seq[1] = builder+0xC`, `seq[3] |= 1` if `builder+0x10 != 0`, always `|= 2`; side 0 = up to 5 members from `builder+0x14` (8-byte `{char, form}` pairs) as **type 0** records; side 1 = up to 5 members from `builder+0x3C` (24-byte stride) as **type 5** CPU records with `+0x31/0x35/0x36` bytes (tier, level, type of that member: `FUN_08A0BB34` is the older sibling, ai.md); offline `(param_1+4) == 0`, online uses a stored room record (type 8). The **five round blocks** are copied from `builder + 0xB4 + i*0x160`: `u16 stage` (as stored), `u16 judgement` (**the cursor 0..4 stored raw; 4 = Random; resolved to a real value through `FUN_08929148` in the comm adapter `FUN_0891AD08`**), and the 0x154 rule slot from `builder + 0xC0 + i*0x160`.
* The Party flavour of `FUN_0891AD08` (the comm adapter, vtable `0x089CE640`, wraps a builder pointer in `param_1+4`) shows the same record shape: stage `-1 -> FUN_088AD6D8`, judgement `== 4 -> FUN_08929148()` (random among the real values), then copies the round halfwords `+6..+9` from the member and the slot. [C]
* The 5-round structure is what the majority rule of the sequencer (`+3 & 8`) uses for Party; in Party the **per-round** Stage / Judgment / Rules are set on each round page (`FUN_08AA0D48`, `FUN_08AA06A4`, round index `screen+0x5A4`, `FUN_08AB13A0(.. + index*0x16DC + 0xA58 ..)` seen in `FUN_08AA99EC` / `FUN_08AABFF4`).

## 7. Judgement: where the value goes and what it does (resolves referee.md "round byte +4 / DAT_09AFDFA8..AE") [C unless tagged]

1. Menu: judgement cursor `rb+4` -> value `v` in 0..3 (1v1; resolved in `FUN_08A9A8DC`) -> request `+0x5D6` -> sequencer round block `+2`.
2. `FUN_0891CFC4` stores it as **byte 2 of the per-fight header `DAT_09AFDE50`** (live `0x09AFDE52`). `FUN_088F9xxx` mode steps keep it (only mode 10 writes `byte2 = 0`).
3. The referee constructor `FUN_0888700C` (via `0x08880000.c:4264`) calls **`FUN_088900B0(referee + 0x74, DAT_09AFDE50 byte2, a, b)`**. So the **object at `referee+0x74`, which referee.md called the "time-keeper", is the Judgement manager**. It is run every frame by `FUN_0888FA30(referee+0x74)`.
4. `FUN_088900B0(mgr, v, ...)`: `v == 4` -> `v = (DAT_09AFDE48 * 0x343FD + 0x269EC3 >> 16) & 3` (seed word of the live block: random 0..3 from the match seed; unused by the 1v1 menu). Stores `mgr+0x3C = v`, `mgr+0x24 = 0` (count), then **creates the trigger objects** (each 0x14 or 0x34 bytes, pointers at `mgr+0x10 + 4*n`, per-object flags at `mgr+0x28 + n`):
   | `v` | Triggers installed (vtable) |
   |---|---|
   | 0 None | none |
   | **1** (Cosmos [G]) | `089CA670`, `089CA6A8`, `089CA6E0` (3 objects) |
   | **2** (Chaos [G]) | `FUN_0888EAA8` -> `089CA600`, `FUN_0888ED88` -> `089CA638` (2 objects) |
   | **3** (Double) | all five: `089CA670`, `089CA6A8`, `0888EAA8`, `0888ED88`, `089CA6E0` |
   then calls virtual `+0xC` (init) of each with `(a, b)`; sets `mgr+0xC = 0` (state), `+0x30 = 0`, `+0x38 = 0`, `+0x34 = -1.0f`.
5. `FUN_0888FA30` dispatches on `mgr+0xC` through a 3-entry table: **0** = `0888FAC8` (idle placeholder), **1** = `FUN_08890480` (poll), **2** = `FUN_0888FAD0` (event running). In state 1 `FUN_08890480` first checks that neither fighter's module is in a special state (`FUN_08ADFDDC(module+0x2A8)`, `FUN_08ACAA74 / 9C(+0x784)`); then it calls virtual `+0x14` (**check**) of every trigger; the first trigger that returned 1 is "activated": its virtuals `+0x24 / +0x2C / +0x34` (event, camera and effect objects) are queued into the scene (`FUN_088A...` lists at `+0x30 / +0x34 / +0x38` of the event owner), the HUD flag `*(DAT_08B3D6B8 + 0x8BC) = 0`, BGM / ambience cue `FUN_08A62184/62020(DAT_08A62280, 4)`, state := 2. State 2 (`FUN_0888FAD0`) advances `mgr+0x30` by the frame delta (`*(DAT_089D69E0+0x18)`) until it reaches **120.0** (or the fighters are busy), then `FUN_0888FC34` (clean up) and state := 1. [C mechanism]
6. The trigger checks (all use the per-fighter status block `actor+0x52C` and the foe `vfn +0x134`) [C on conditions, G on meaning]:
   * `089CA670` check `FUN_0888F050`: per side, once (byte `[side*8+5]`/`+4`): the fighter's status flag `+0x28 & 4` is set (and a character-class test `FUN_088BF4CC(.., 0x53/0x56)` passes), and the **foe's remaining-HP percentage reaches a threshold** chosen from the level difference of the two units (`bytes +0 / +1` of the two status blocks) against the parameter table `DAT_08AF2BD4` (`+0x10..+0x18`, battle overlay data).
   * `089CA6A8` check `FUN_0888F3E0`: per side, once: actor flag `+0x384 & 0x800000` and `FUN_08842F1C(...)` plus the battle-overlay helper `FUN_08A22744 / 08A222C8(DAT_08A22AB0, side)`.
   * `089CA6E0`: check `FUN_0888F6D4` (not in the decompile, tiny).
   * `089CA600` (`FUN_0888EAD8` is its own 2-entry state machine; init `FUN_0888EB5C` reads `DAT_08AF2BD4 +4 / +8` into `DAT_08AE7CAC / B0` and posts **result-screen items `0x4B`** to both sides via `FUN_0888ACE4`).
   * `089CA638` check `FUN_0888FE28`: a **timer** per side (`param[3]` = `(table +0xE + table +0xC) * 60` frames, accumulated each frame while the side is not in a protected state: no finishing animation, no foe in the air, etc.); when the timer is reached and the foe is idle the trigger fires, `FUN_0888EE00` plays effect `0x70A` on the fighter and posts **result item `0x4C`**.
7. **Which is Cosmos / which is Chaos** is not decidable from code alone: value 1 = the 3-trigger group (HP-threshold based), value 2 = the 2-trigger group (one passive display group and one timer group), 3 = both. The menu order (None, Cosmos, Chaos, Double) gives 1 = Cosmos, 2 = Chaos [G]. The visible behaviour (cut-in / aid events during the fight) is the **Judgement manager running events**, not a change to the KO judge. The referee's **judge A / B objects (`DAT_09AFDFA8..AE`) are not touched** by this option; they stay `(-1, 0)` in Quick Battle, so the round winner is still the plain KO judge (referee.md "Judge classes").
8. Result-screen interplay: triggers post `FUN_0888ACE4` items (ids `0x4B` / `0x4C`), the Judgement text on the result page. [G on the screen]

## 8. Open
* Names of the five trigger classes and the exact content of the cut-in events (`DAT_08AF2BD4` table, battle-overlay data not in the menu segment).
* Text pak entries (`mess_pk_chara_select_0`) to confirm "Cosmos / Chaos / Double" per table text id 0x1B / 0x1C / 0x1D.
* Physical button mapping of the setup-page masks `4, 8, 0x1000, 0x10000, 0x8000` and what exactly preview A / B show (`FUN_08AF3130 / 08AF2F88`; the second takes the rule slot only).
* (done in sections 9-16) The Party / Tournament pages were read state by state; remaining unknowns are listed in section 17.
* How the per-fight block is moved from `seq+0x25A8` into the live `0x09AFDE48` (one more hop, `FUN_0891C...` / `FUN_088FB028`).
* The meaning of `inner+0x1E54` (the LEVEL cap source) and of the `0x17` character branch (ids `74 / 71` stages, no Judgement row).

---
# Part 2: state-by-state reference (added 9 Dec 2026)

Sources: the menu decompile (`~/dissidia/ghidra_out_menu`), the recompiled menu overlay, the English text dumps (`~/dissidia/text_dump/mess_pk_*.txt`, cited as
`mess_pk_<name> entry/index`; `chara_select_0` entries 0..12 are the same as `party_setting_0` plus the Battle Setup help). Tags: **[C]** read from code / data, **[G]** guess.
`screen` = `*(app+0x154)`, `S+off` = `screen+off`. Every state function has the signature `void f(app)`. The table is `0x08AA3F48` (53 x {s16 adjust = 0, s16 vslot = 0, u32 fn}); I re-read all 53 function words from the overlay data (section 2 is right about them). [C]

## 9. Frame skeleton shared by every loop state [C]

All loop states (5, 9, 13, 17, 21, 25?, 29, 33, 37, 41, 45) have the same shape; only the widget poll and the result handler differ:
```
w = FUN_08AA1C1C(app)          // online watchdog: -1 offline; 1 = net layer wants out (see 15)
FUN_08A9BEA0(app)              // per-frame tick: UI work S+0x8AF8 update (FUN_088D3F00 with list 0x08AA3C74), FUN_08A9C538 = sound/bgm object tick (S+0x9390),
                               // title widget S+0x8AF4 update (FUN_08AB7D8C). The title widget is skipped in states 0x32..0x34 (preview), the whole tick in state 0x31.
if !(S+0x91C & 1):             // not fading out
    if w != 1:  r = poll(widget); handle r  (writes S+0x914 next, S+0x910 leave state, S+0x91C flags); then bgm cue update
elif S+0x91C & 4:              // fade finished
    FUN_08A9BF4C(app)  FUN_08A9C5E4(app)   // comm only (flag 0x2000 + 0x40/0x80): tell the lobby widgets to close; FUN_08A9C5E4 = FUN_088D4F9C(S+0x9390) = stop the sound object
    S+0x914 = (S+0x91C & 8|0x20 ? 0x32 : 0x30)            // preview (50) or exit (48), unless the handler already chose another target
    S+0x910 = this group's "leave" state
if r-handler asked for an exit (bVar):   // go flag / preview request / watchdog
    S+0x91C |= 1                          // fading
    if !(S+0x91C & 8/0x28) FUN_088D54DC(app+0x144)         // [G] fade the music out (not for previews: the preview keeps playing)
    FUN_08873D34(FUN_088D4C5C(), 3, &LAB_08A9CEC4, 0,1,2)  // start a type-3 screen fade (callback LAB_08A9CEC4)
    FUN_08873DB0({255.0f x4}, 2)                          // fade colour white, 2 = fade out
```
Fade-in at state 0 uses `FUN_08873D34(t, 2, &LAB_08A9CEA8, ...)` with colour 0 (black). Flag bits of `S+0x91C`: 1 fading out, 4 fade done (set by the callback, not by these loops), 8 = preview A pending, 0x10 = "came through the CPU party page" (set in state 21 confirm, read by state 29 back), 0x20 = preview B pending. `S+0x918` = the state to resume after a preview (`FUN_08A9A52C` copies it to `S+0x914` and sets state 0, section 10.7). [C]

Leave and resume states of each group are tiny and uniform:
* **leave** (N+2): wait for the net layer if comm (`S+0x81B4 & 0x2000` + widget busy poll `FUN_08B2BC9C`), destroy the widget (free via its virtual dtor slot with arg 2 then `FUN_0885C538(heap, handle, 0)`), set state N+3. Online groups also call `FUN_08A9D080` (`FUN_088FCA30(DAT_089D7F90)` = show the backdrop layer again).
* **resume** (N+3): `FUN_088D3A04(S+4)` + `FUN_088D3910(0x1D, S+4, &page list, 0, 1)` (switch the UI work to the next screen's sprite list, see 9.1), tell the comm status object `S+0x8AE0` which page (`FUN_08AB3908(obj, 0/1/2)`), `S+0x910 = S+0x914`. [C]

### 9.1 Sprite list per page (`FUN_088D3910(0x1D, S+4, list, 0, 1)`) [C addresses, G meaning]
`0x08AA3964` = Quick Battle 1v1 character / CPU screens (page id 0, `FUN_08AB3908(..,0)`), `0x08AA3A60` = party roster screens (id 1), `0x08AA3BE0` = setup pages 12 / 28 / 36 (id 2), `0x08AA3BD8` = the battle-method page (24). The lists are u16 pairs `{0x7208/0x7242.., ids}` of UI sprite ids; I did not decode the sprite pak.

### 9.2 Common creators
* `FUN_08A9CF8C(app)`: `FUN_088FD928(DAT_089D7F90, heap, 5, 0x1D, "Vr\tpXr" (0x08AA3CD4), 0x70F3, textPak, 4, ...)` + `FUN_088FCBBC` = builds / shows the shared **backdrop layer** (sprite 0x70F3) for the setup-style pages; called by states 12, 20?, 28, 32, 36, 44. The chara select states (4, 8, 40) do not call it. [C that it is called; G on "backdrop"].
* `FUN_08A9A68C(app)` (state 0): `S+0x81CC = FUN_088D5AC8(S+0x81D0, 0x23, 1, 0)`: builds the **unlocked character id list** (<= 0x23 entries) that the select object receives (`S+0x81D0` = array, `S+0x81CC` = count). [C]
* Sound: `FUN_088D4BF4(n)` (menu SE): 0 cursor move, 1 confirm, 2 cancel, 4 refused (buzzer), 0x11 "Enter Battle" fanfare. [C ids, G names]
* BGM / voice cue: `FUN_08A9C55C(app, n)` = `FUN_088D4E00(n, S+0x9390)` + `FUN_08A9C5A0(app, 1)`; `FUN_08A9C5A0(app, 0)` = `FUN_088D50DC(S+0x9390)` (stop). `S+0x81C4` caches the last cue so a cue is only restarted on change (`-1` = stopped). Cues seen: char select / CPU select: `0` while a real character is under the cursor, stop otherwise; setup page (12): `4`; party pages: `0`, `5` (`FUN_08A9C55C(5)` when a party list result of kind 3), `9..13` (party setup page, see 12.4).

## 10. Character select (states 4-11) and its select object

### 10.1 State functions [C]
| State | Function | Does |
|---|---|---|
| 4 | `08A9832C` | online: `FUN_08AB58E0(net, 6, 0)` + `FUN_08AB5790(net, 2)` (publish "I am on page 0"); cue 0; `FUN_08AA0D48(app, 0)` creates the select object; state := 5; calls the loop once |
| 5 | `08A9E0E8` | loop (below) |
| 6 | `08A983D4` | leave: `FUN_08A9A4CC` (dtor `FUN_08A80D40(obj, 2)` + free `S+0x928`), state 7 |
| 7 | `08A98420` | resume: `FUN_088D3A04/3910` with list `0x08AA3964`, comm status page 0, `state = +0x914` |
| 8 | `08A98458` | same as 4 but `FUN_08AA0D48(app, 1)` (CPU) |
| 9 | `08A984BC` | loop: result 2 -> `S+0x8050 = FUN_08A81188(obj)`, `+0x914 = 0xC`, state 10; result 4 (cancel) -> `+0x914 = 4`, state 10; cue 0 / stop as in state 5; fade done -> `+0x914 = 0x32` (!), state 10 |
| 10 / 11 | `08A98650` / `08A9869C` | leave / resume as 6 / 7 |

State 5 results of `FUN_08A9A460` (= `FUN_08A80E34(obj)`, section 10.3): **2** confirmed: `S+0x804C = FUN_08A81188(obj)` (character id); next = `0xC` for kind 2 (the CPU is preset by the lobby), else `8`; in comm 1v1 (`+0x81B4 & 0x20`) it also writes the pick into the net block (`FUN_08AB4A70/4B4C/5170/51F4`, `DAT_09B6F2B4 = id`, `DAT_09B6F3E0 |= 0x30`) and jumps straight to `0xC`. **4**: comm: sets `0x1000` + `FUN_08AB3A38(statusObj, 4)` (the "leave lobby?" prompt, text `chara_select_0 0/41`), offline: **cancel = leave the app** (`bVar = true`, fade, next = 0x30 with go = 0). **5**: "Look" (check abilities and equipment, `0/2`): `S+0x804C = S+0x8048 = id`, `FUN_0892A13C(S+0x8060)` zeroes the rule slot copy, `S+0x91C |= 8`, `S+0x918 = 4` (come back to state 4), fade, next = 0x32 -> **preview A** (10.7). In comm mode 0x20 with result 0 the loop also publishes the cursor character to the lobby (`+0x81BC`, `+0x20000` latch) so the opponent can see it. [C]

### 10.2 The select object (class at `0x08A80D24`..`0x08A8xxxx`, inner block 0x7DC bytes) [C]
* **Create** `FUN_08AA0D48(app, cpu)`: UI desc block at `S+0x930` (`{UI work S+4, 0x1D, 0, textPak S+0x884, mode words...}`), `FUN_0885C6CC(heap, 0x2C)` object, ctor `FUN_08A80D24` (clears +0x14..+0x24), init **`FUN_08A80D8C(obj, heap, desc, mode, charList S+0x81D0, count S+0x81CC, preselect, 0, commFlag, 0)`**; `mode = table[kind]`: player screen `0x08AA3C84` = {2,2,2,4,4}, CPU screen `0x08AA3C98` = {6,6,6,4,4} [C]. `preselect` = `S+0x804C` (player) / `S+0x8050` (CPU), or `S+0x81BC` in comm tournament (`+0x81B4 & 0x80`). Then `FUN_08A80F14(obj, 1)` (activate), `FUN_08A80E34` primes the first frame. In comm tournament (`0x80`) already-picked characters are re-marked via `FUN_08A810A4(obj, 1, id)` for the 5 slots `DAT_09B6F2B4[0..4]` and `FUN_08A9C984` recomputes the duplicate / lock flag `S+0x81B4 & 0x200/0x400`.
* `FUN_08A80D8C` allocates the 0x7DC inner (`obj+0x28`), copies `desc+8 -> inner+0x590`, `desc+6 -> inner+0x5F4`, `desc+0 -> inner+0x404`, then `FUN_08A81BB8` = layout init: **layout record** `s16[10]` at `0x08A8665C + mode*0x14` (table below), inner state `+0x5E4 = 0`, cursor column `+0x608 = 2`, row `+0x60C = 0`, `+0x5FC` current char id, `+0x600` current cell sprite id, dialog cursor `+0x604`, result `+0x5F8`, exit code `+0x624` (default 2). Mode 1 / 4 / 10 with `DAT_089D8140+0x1C & 1` set bit `0x200` in the flag word `+0x5E8`. Then `FUN_08A85A4C(obj, k, mode)` tests which **hint buttons** exist (k = 0..3 -> flag bits `0x20 / 0x40 / 0x80 / 0x100`); for the Quick Battle modes: mode 2 and 4 have all four, **mode 6 (CPU) has none** (so the CPU screen has no "Look" and no card info). `FUN_08A81FB8` builds the cell grid.
* **Layout record** `0x08A8665C + mode*0x14` (s16 x 10) [C values; G column meaning]: mode 2 and 4 = `{0, -1, 12, 3, 31, 50, 51, 52, 0, 0}`; mode 6 = `{1, -1, 10, 0, 32, -1, -1, 51, 1, 0}`; mode 0 = `{4, -1, 11, 3, -1, -1, 50, 51, 2, 0}`; mode 7 = layout 2, mode 8 = layout 3, modes 9-12 = layout 5. Field 0 = **layout kind** (`inner[0]`; 0 = player grid, 1 = CPU grid, 4 = story-style), fields 5..7 = footer hint label ids = entries of `chara_select_0 0/`: **50 "Set", 51 "Look", 52 "Customization"**, field 4 = 31 `Default` (player) / 32 `Even` (CPU) [the "Even" / "Default" labels are the button label of the L-trigger option, see 10.4].
* **Grid**: 40 cells (`0x28`) of 8 bytes at `inner+0x678`; **10 columns x 4 rows** (`col = idx % 10`, `row = idx / 10`, `FUN_08A81240`); cell = `{u16 flags (bit0 present, bit2 locked), s16 sprite slot (+0x67A), s16 value (+0x67C), s16 +0x67E}` (accessor `FUN_08A7F104(obj, 0/1/2/7, cell)`). `value` = character id from the unlocked list; specials: **-2 = Random** (`0/5`), **-3 = All Random** (`0/4`, only for mode flag `obj+0xC == 1`), `0x20` = the "Customization" tile (layout 2 / 3 only). `FUN_08A7F2B4(obj, id)` finds the cell of a character id (loops the 40 cells; id `0xFF` matches the 0x20 tile in layouts 2 / 3). `FUN_08A81188` = `FUN_08A7F104(obj, 2, FUN_08A7F280(obj, cur))` = the character id under the cursor (`+0x5FC`).
* Character id `0x17` is special everywhere [C]: confirming it in layout kind 3 opens the **Chaos form popup** (`inner+0x5E4 = 0x82`, `FUN_08A887D8` on the popup object at `inner+0x7D4`, created by `FUN_08A88590` when `inner+0x61C != -1`, i.e. modes 8 and 11; text `chara_select_0 0/111..114` "Select which form of Chaos to face: 1st / 2nd / Final Form"); `Look` on it plays the refusal SE (4); and the setup page treats a CPU `0x17` as the **form-boss stage set** (section 3.3, stages 74 / 71 = `chara_select_1 1/74` Land of Discord and `1/71` Melmond Fens [G ids]). [G that 0x17 is the Chaos tile; C that it is the only id with these three special cases]

### 10.3 Select object state machine (`FUN_08A80E34` per frame) [C]
`FUN_08A80E34`: clears result `+0x5F8`, `FUN_08A80BD4`, dispatches `inner+0x5E4` through the 6-entry table `0x08A85E38` (5 x `FUN_08A7EC7C`, 1 x `FUN_08A7EDF0`), then `FUN_08A84458`, `FUN_08A7FA7C`; returns `inner+0x5F8` and forces **1** when `+0x5E4 == 10000`. `+0x5E4` values in `FUN_08A7EC7C`: `0` -> 100; **100** = browse (`FUN_08A8255C`); `0x6E` idle (deactivated by `FUN_08A80F14(obj, 0)`); `0x82` Chaos form popup; **200..299** = confirm dialog (`FUN_08A83AC8`); **400** = start close (`FUN_08A80BC8`, then 0x19A), `0x19A` wait for the close animation (`FUN_08A80C00 == 0`), `0x1A4` = **done: result = `inner+0x624`**; `1000..1000` -> `FUN_08A7EB80` (forced close, `FUN_08A80EF4` sets it) then 10000 = finished (result 1). Result codes `+0x624` (what states 5 / 9 / 17.. see): **2 = confirmed, 4 = cancelled, 5 = "Look"/preview, 6 = Customization tile (layouts 2/3)**. [C]

### 10.4 Browse state `FUN_08A8255C` (inputs are the engine's logical bits; the pad object is `FUN_088729A0(0)`, vslot `+0x14` = pressed, `+0x24` = pressed with auto-repeat) [C masks]
| Mask | Action |
|---|---|
| `0x10 / 0x20` (repeat) | cursor row -1 / +1 |
| `0x40 / 0x80` (repeat) | cursor column -1 / +1 (`0xF0` first test sets `uVar11` = "direction held", used to flash the cursor) |
| (after a move) | `FUN_08A853BC` finds the target cell, `FUN_08A856A8` validates it (skips empty cells), cursor `+0x608/+0x60C` updated, `+0x600` = cell sprite id; SE 0 on change |
| `4` confirm | layout kind 4: result 2 directly; kind 2: `0x20` tile -> exit code 6 else 2; kind 3: id 0x17 -> Chaos popup (`0x82`) else exit 2; mode flag `+0xC == 1` (comm tournament): cell flag `&4` (locked) -> SE 4, `-3` -> exit 3; **all other modes (= the Quick Battle ones): `FUN_08A82F94(obj, 1)` = open the confirm dialog** (state 200) |
| `0x1000` | needs hint flag `0x100` (modes 2 / 4): refuses (SE 4) on Random / All Random / 0x20 / id `0x17`, otherwise SE 1, exit code **5** ("Look", preview A) |
| `8` | SE 2, exit code **4** (cancel) |
Cursor change also drives the 3D preview: `FUN_08A81560(obj, 3/0/1)` for the special tiles, `FUN_08A7F96C(obj, n, show, flag)` toggles the 18 UI parts (portrait `0`, name `8`, role text `6/7`, card `4/5`, hint buttons `9 / 0xB / 0xD / 0xE / 0x11`), and `FUN_08A7F398(obj, 0x12/0, cell+0xE)` plays the cell's animation. The portrait text uses `chara_select_0 0/7..0/28` (the 22 original characters), `0/57..0/65` (Kain .. Chaos) and `chara_select_2` (role cards, e.g. `2/1 [Paragon]`). [C structure, G text mapping]

### 10.5 Confirm dialog (`FUN_08A82F94` opens, `FUN_08A83AC8` runs) [C]
`FUN_08A82F94(obj, kind)`: hides hint buttons, shows the dialog parts, selects the prompt from `0x08A85B8C[layout field 4]` (31 -> "Play as this character?" `0/0`, 32 -> "Fight against this character?" `0/1` [G on the mapping; the three strings `0/0..0/2` are the only candidates]); with `kind == 2` (Look opened by the layout-4 triangle) it sets `+0x5E8 |= 2` and forces the third prompt `0/2` "Check abilities and equipment?". `+0x5E4 = 200`. `FUN_08A83AC8`: dialog cursor `+0x604` (mask `0x40` -> 0 = yes, `0x80` -> 1 = no; SE 0 on change; the highlighted button sprites `+0x410..0x41C`), confirm `4` with cursor 0 -> `+0x5E4 = 400`, exit code 2 (or 5 when the `|= 2` flag is set), SE 1; confirm with cursor 1 or `8` / `0x1000`... -> SE 2, dialog hidden, browse parts restored, `+0x5E4 = 100`. [C]

### 10.6 Costume / alt, assist, ability, equipment pages
The Quick Battle select object has **no costume, assist or equipment page**: the only outputs are the character id (`+0x804C` / `+0x8050`) and the exit codes above. The player's costume (`form`), abilities and equipment are the **saved character record** (type-4 member: `form = char record +0x774`, section 5.2); the `chara_select_6` labels `Normal / Alt 1 / Alt 2 / DLC 1..9` and `chara_select_9/10` job names belong to other apps / modes of the same select class (modes 7-12) and to the party roster widget (13.1). "Check abilities and equipment" is the preview scene (10.7), not a page. [C that no page exists in the QB states; G on the other users]

### 10.7 Preview launch and return [C]
Request: exit code 5 (state 5) or result 3/6 on the party pages -> `S+0x91C |= 8` (A) / `0x20` (B), `S+0x918` = return state, fade, **state 0x32** `FUN_08A9A1D4` (`FUN_088853CC(DAT_089D69E8, 0)` hide the header banner, state 0x33) -> **0x33** `FUN_08A9A210` (bgm tick, wait the fade `FUN_08A9C608`, hide status obj `FUN_08AB3BA0`, wait banner `FUN_08885608`, `FUN_08885220`, free UI work `S+0x404`, state 0x34) -> **0x34** `FUN_08A9A2DC` (wait the loader idle `FUN_0887E718`, free `S+0` heap (0x40000), `FUN_088D0B2C(DAT_089D7830, 0x1D)`, allocate `S+0x805C` (0xC8000) from `DAT_089D5EC0+0x710`, then **A**: `FUN_08AF2CB0`, `FUN_08AF3130(DAT_08B01CF8, charId S+0x8048, 0, FUN_08A9CEE0, buf, 1, 1, ruleSlot S+0x8060, FUN_08A9CF04, 0, 0)` / **B**: `FUN_08AF2F80`, `FUN_08AF2F88(DAT_08B01CF8, ruleSlot, FUN_08A9CEE0, buf, 0, FUN_08A9CF04, 0)`), then `FUN_08865184(app+0x100)` = suspend this scene while the sub-scene runs. `FUN_08A9CF04` (per-frame callback) = `FUN_08A9C140(app, 1)`. `FUN_08A9CEE0` = end callback `FUN_08A9A52C`: `S+0x910 = 0`, `S+0x914 = S+0x918`, clears flags `0x28`, `S+0x924 = 1`, `FUN_08865190(app+0x100)` (resume scene), frees `S+0x805C`, `FUN_088D0FD4`, re-allocates the 0x40000 screen heap, fade in. State 0 then jumps to `S+0x914` (the screen you left), without re-fading from black because `S+0x924 == 1`. [C] The preview itself is a battle-engine sub-scene (the **Look** at a character: `FUN_08AF3130` with the character id and the zeroed rule slot; **View Ruleset**: `FUN_08AF2F88` with only the rule slot) [G on names; the English labels are `0/116 Edit Party`, `0/117 View Ruleset`, `0/115 Job Settings`, `0/118 Swap format`].

## 11. Setup page, state 12-15 (1v1) in detail
Section 4 has the widget internals; additions [C]:
* **State 12** `FUN_08A986D4`: `state = 13`, `FUN_088D3A04(S+4)` + sprite list `0x08AA3BE0`, comm status page 2 (`FUN_08AB3908(S+0x8AE0, 2)`), `FUN_08AA0FBC` (create widget), `FUN_08A9CF8C` (backdrop), cue 4, `S+0x81C4 = 4`, `FUN_08A9E5E0` once; online `DAT_09B6F3E0 |= 1`. [C]
* **Rows** (kind 0, 1v1, `chara_select_0`): header `4/0 Battle Setup` (help pages `4/1..4/17`), row prompts `0/34 Enter battle.`, `0/35 Select a stage.`, `0/36 Set your opponent's strength.`, `0/37 Set your opponent's level.`, `0/38 Select your opponent's behavior.`, `0/39 Set match rules.`, `0/40 This is your opponent's behavior.` (shown for the **Type** row preview, `FUN_08AA4660`), `0/29 Enter Battle`. Value strings: strength = `3/13..3/21` (**Minimal, Very Low, Low (Actions), Low (Equipment), Average, High (Equipment), High (Actions), Very High, Maximum**; the list value 0..8 = this order, default 4 = Average), type = `3/4..3/12` (**Random, Tactician, Valiant, Survivor, Cautious, Calm, Extreme, Conservative, Vicious** = type values -1, 0..7), judgment = `3/26..3/30` (**None, Cosmos Judgment, Chaos Judgment, Double Judgment, Random**; this settles section 3.2: value 1 = Cosmos, 2 = Chaos, 3 = Double), level `3/0 Auto`. Rules list strings = the original-rule slot names, ruleset parameter names `chara_select_12` (`12/0 Initial Stage Bravery` ... `12/24 Official`, `12/25 Off. (Skill)`, `12/26 EX-Centric`, `12/27 AST-Centric`, `12/28 BRV-Centric` = the five built-in presets). Stage names are in `chara_select_1` (Omega variants `1/0..1/11` for the unlocked alt-time versions, plain names `1/12..1/23`, extras `1/24..1/33`, `1/68..1/74`), indexed by the stage list's text id (table 3.2). [C for the entries, G for which row maps to which string id except where the list table of 3.2 states it]
* **Value cycling** [C]: the focused row opens a **popup list** (`FUN_08AA637C`: `FUN_088D46E4(inner+0x1E1C, cursor = rb[k], 0, count-1, 0, -1)` + page-specific sprite list `0x08AA7EF8` (mode 0), `0x08AA7FD0` (mode 0 with CPU id 0x17), `0x08AA8048` (mode 1), `0x08AA80C8` (mode 2)); left / right in the popup calls `FUN_08AA6994(widget, dir)`: writes the new cursor `rb[k] = popup cursor`, refreshes dependent lists `FUN_08AB1D64(rb, ...)`, for **Strength / Level** it recomputes the Auto level `FUN_08AB13A0` and redraws the CPU preview `FUN_08AA6148`, `FUN_08AA7574`; row 1 (Strength) also refreshes the Type help `FUN_08AA43EC`, rows 2 / 3 / 5 refresh the behaviour preview `FUN_08AA4660`; a Judgment change to Random re-rolls through `FUN_08AB1610`. The arrow sprite pulses (`0xC` for -1, `0x12` for +1). Lists wrap (`FUN_088D46E4` is called with the wrap flag `-1`). Unlock masks are applied **when the lists are built** (3.2, `FUN_08AB1030` stage mask, `FUN_08AB1100` judgement mask, `FUN_08AB11A8` rules), never at cycling time.
* **Previews**: result 3 = pad bit `0x1000` -> preview A with the **player's** character `S+0x8048 = S+0x804C` and the **selected rule slot** (copied `S+0x1F4C -> S+0x8060`), result 4 = pad bit `0x10000` -> preview B (rule only), only available when the rules cursor is not None (`FUN_08AA5524 >= 0`). [C]

## 12. Party route, states 16-35 (offline Quick Battle "Party", page variant 1)
Entry from state 2: variant 1 offline -> `S+0x970 = 1`, state **16** (or **28** directly when `DAT_09B6F450 != 0` = returning from a battle: `FUN_08AA276C(app, 1)` restores the previous party / rounds from the cursor memory `DAT_09B6F2B4.. / DAT_09B6F40C / DAT_09B6F410` into `S+0x7C20.., S+0x7D04.., S+0x82F8.., S+0x8320..` and the five round blocks). Online comm party (`+0x81B4 & 0x40`) starts at 28 too. [C]

### 12.1 Party A-E select (16-19) [C flow, G names]
Text: `chara_select_8` = `party_setting_0 0/*`: `Party A..E`, `Undecided`, `Edit Party`, `Change Name`, `Delete Party`, `Load party edit menu`, help `0/105 Please choose a member...`, `0/106 Create a party to fight. *Set CPU strength and levels on the next screen.`.
* **16** `08A988B8`: `FUN_08AA1248`: UI desc at `S+0x7FF4`, creates the **party roster widget** (0xA20 bytes, handle `S+0x9AC`, object `S+0x9B0`, ctor `FUN_08B2B740`, init **`FUN_08B2B984`** = common init `FUN_08B2B824(obj, heap, desc, partyStruct, mode = 1, preset = S+0x8054, 0)`; `partyStruct = S+0x7C20` if its first byte is set, else null). Then `FUN_08A9ECB8`, cue 0, `S+0x81C4 = -1`, state 17.
* **17** `08A9ECB8` loop: poll `FUN_08A9AAA0` = `FUN_08B2BA5C(widget)` (runs the widget). Results: **2** (cancel): offline `FUN_08A9AA84` clears the stored party (`S+0x7C20 = 0`, `S+0x8054 = 0`) and starts the exit fade (the app is left, go flag stays 0); comm party sets `0x1000` + status prompt 4. **1** (party chosen): `FUN_08A9B6B4`: `FUN_08B2BB2C(widget, S+0x7C20)` copies the 0x128-byte party struct out of the widget (`byte[0] = 1`, `+4 = preset index`), clears and rebuilds the compacted pair list **`S+0x82F8`** (5 x `{char id, form}` taken from `S+0x7D24`, empty slots skipped), `S+0x8054 = S+0x7C24` (preset index), copies the party name `0x18` bytes from save `DAT_089D712C + idx*0x48 + 0x3E760` to `S+0x8A78`; next = **0x14** (CPU party) or **0x1C** for kind 2 and for comm party; state 18. **3** (preview): `FUN_08A9B7E8`, `FUN_0892A13C(S+0x8060)`, flag 8, `S+0x918 = 0x10`, next 0x32.
* **18** `08A98918`: leave (`FUN_08A9AAEC` dtor + free), state 19. **19**: stub = "state = next".
**Roster widget (class vtable `0x08B2CB80`, inner `+0xA18`, state table 11 entries at `0x08B2D268`)** [C addresses, G on names]: 0 `08B29D40` stub, 1 `08B29D48` build page (5 preset slots, sprite list via `FUN_088D3B88`, 16 `0x12`-byte job / character cards from `DAT_089D7718/771C`), 2 `08B2BCF8` **slot browse** (pad `4`: choose, `8`: cancel (`FUN_08A9D0A0`), `0x1000`: choose in mode 1, `0x10` / `0x20` (repeat): preset slot -1 / +1 with wrap over **5 presets** `inner+0x740` = 0..4, SE 0), 3 `08B2C128` **sub menu** (Edit Party / Change Name / Delete Party list at `inner+0x744`), 4 `08B29F3C` wait for the editor sub-scene (`FUN_08B58F8C(DAT_08B59230)`; `==3` refreshes), 5 `08B29FC0` **delete confirm** (clears `DAT_089D712C + idx*0x48 + 0x3E75C` via `FUN_0892A5EC` and the "last used" flag `0x1FDFF & 0x40` / `0x1FEC8`), 6 `08B2A118`, 7 `08B2A18C` teardown (frees the 0x51 UI objects and the cursor memory), 8 `08B2A248` wait, returns 1 / 2 / 3 from `inner+8` (2 = cancel, 3 = chosen, 1 = third), 9 `08B2A308`, 10 `08B2A368` finish / online result. Party presets are stored in the save at `DAT_089D712C + 0x3E75C + idx*0x48`: **5 slots x 0x48 bytes** (`+4` pairs of 8-byte `{char, form}` x up to 5, `+0x14` name 0x18 bytes). The init wrappers differ only in the mode word: `FUN_08B2B984` mode 1, `FUN_08B2B9A8` mode 3 (opponent party view), `FUN_08B2B9F0` mode 5 (edit with callback `FUN_08A9CF28`), `FUN_08B2BA14` mode 6.

### 12.2 CPU party select (20-23) [C flow, G name]
* **20** `08A989A8`: `FUN_08A9ACAC` (same desc, widget at `S+0x9B4 / S+0x9B8`, init `FUN_08B2B9A8(obj, heap, desc, S+0x7D4C)` = mode 3 with the **opponent party struct `S+0x7D4C`**), cue 0, `S+0x81C4 = 4`, state 21.
* **21** `08A98A08` loop: poll `FUN_08A9AE4C` = `FUN_08B2BA5C(S+0x9B8)`. **2** back: `+0x914 = 0x10`, state 22. **1** chosen: `FUN_08A9B834` copies the struct back (`S+0x7D4C`) and writes the compacted CPU list **`S+0x8320 + i*0x18`** = `{char, 1 (level source flag), ..., +0x14 = 0}` for each non-empty member, then `+0x914 = 0x1C`, `S+0x91C |= 0x10`, state 22. **3** preview: `FUN_08A9B904` (`S+0x8048 = S+0x7D5C`), flag 8, `S+0x918 = 0x14`.
* **22** `08A98C90` leave (`FUN_08A9AE6C`), **23** stub. [C]
This screen only exists for page variant 1 through state 16's confirm (next 0x14) and is skipped when the party is already stored (`DAT_09B6F450` path) or for kind 2. The CPU party can also be left empty: the compaction loops skip empty slots and `FUN_08A9BBF0` (called by `FUN_08AA199C`) fills them (below).

### 12.3 Battle-method page (24-27) is unreachable [C]
`08A98D20` (24: widget `S+0x802C` = `FUN_08AB2D7C` object, 0x58C bytes, init `FUN_08AB2E3C(obj, heap, desc S+0x8030, S+0x82F0)`, list `0x08AA3BD8`), `08A98D88` (25 loop: poll `FUN_08A9B0DC` = `FUN_08AB2EA4`; result 1: `FUN_08A9B950` stores the selection in `S+0x7C14` and `S+0x82F0` (the **format**), next 0x1C; result 2: next 0x14 / 0x10), `08A98E50` (26), `08A98E88` (27). **No code anywhere in the overlay assigns state 24 / 0x18 as a target** (I searched all stores to `+0x910 / +0x914 / +0x918`), so in the shipped game this page (the strings `chara_select_0 0/96 1-on-1`, `0/97 Party`, `0/98 Select a battle method.`, `0/99 Tournament`, `0/100 Round-Robin`, `0/101..102` explanations) is dead for the offline route, or entered by the Communications lobby through the shared flag words [G]; the **format flag is instead toggled on the setup page** (12.4). [C that it is unreachable from the QB states; G on the rest]

### 12.4 Party setup page (28-31) [C]
* **28** `08A98F00`: online: publish pages (`FUN_08AB58E0(net, 6, 1)`, `9, 5`), page 2; `S+0x8AC0` (party label struct 0x1C) cleared and for kind 2 filled from the save (`DAT_089D712C + 0x1FECC + DAT_09B6EFB4*0x10A8 + 0xE3C`, 0x18 bytes); state 29, sprite list `0x08AA3BE0`, status page 2; **`FUN_08AA1420`** creates the **party setup widget** (0x7D04 bytes, handle `S+0x8040`, object `S+0x8044`, ctor `FUN_08AAB25C`, init `FUN_08AAB31C(obj, heap, desc S+0x97C, S+0x7C10, round blocks S+0x9C4, format S+0x8AB0)` offline; the comm variant `FUN_08AAFC68(.., 1, net)` copies the party name from `DAT_09B6EFB8`); `FUN_08A9CF8C` backdrop; cue 9; `S+0x81C4 = 9`; loop once.
* **29** `08A9F190` loop: `FUN_08A9B1B8` = `FUN_08AAB514(widget)` (runs the widget state `inner[+0x7CFC]+4`; table `0x08AB09A0`: 0 stub `08AA8AA0`, 1 stub (virtual slot 1), **2 = main page `08AABC64`**, **3 = round popup `08AA8C78`**, 4 `08AA8E38` close popup, 5 `08AA8EC4` teardown (frees 0x2D UI objects), 6 done, 7 online wait `08AA8F9C`). After each poll `FUN_08A9B9C0` copies the **5 round blocks** out of the widget (`FUN_08AAB5B4`: 5 x 0x16DC from `inner+0xA58` to `S+0x9C4`), `S+0x82F4 = FUN_08AAB624`, `S+0x7C1C = FUN_08AAB630` (selected round, `inner+0x5A4`).
  Results: **1** Enter Battle (offline): `FUN_08AA199C` **builds the party request** (below), go = 1, fade, next 0x30 (0x32 if a preview flag is set) -> exit; **2** back: `S+0x7C1C = -1`, state 30, next **0x10** (or **0x14** if `S+0x91C & 0x10`, i.e. the CPU party page was visited); **3** preview A: `S+0x8048 = S+0x82F8[round*8]` (the **round's own party member**), `FUN_08AB1A78(S+0x8060, S+0x9C4, 5)` picks that round's rule slot, flag 8, `S+0x918 = 0x1C`; **6** preview B: the round's `S+0x1F4C`-style slot (`S+0x9C4 + round*0x16DC + 0x1F4C - 0x9C4` = `rb+0x1588`) -> `S+0x8060`, flag 0x20, `S+0x918 = 0x1C`; **5** (Edit Party): same slot copy, state 30, next **0x20** (state 32).
  Widget input in state 2 `FUN_08AABC64` (masks `DAT_08AB0948..0974`): `4` confirm: cursor row `inner+0x5A4 == 5` = the **Enter Battle row** (SE 0x11, flag `inner+0x624`, state 5) else open the round popup (SE 1, state 3, `FUN_08AA9634`); `8` cancel (SE 2, state 5); `0x8000` = **Swap format** (flips `*inner[0x7CA4]` = `S+0x8AB0` between 0 and 1 when `FUN_08AAB69C` allows it, SE 1, `FUN_08AAA118` redraws; text `0/118 Swap format`, `0/99 Tournament` / `0/100 Round-Robin`); `0x1000` = flag `inner+0x625` and `0x20000` = flag `inner+0x627` (only on a filled round row), `0x10000` = flag `inner+0x626` (only if that round's rule cursor `FUN_08AB16A8 >= 0`, SE 4 otherwise) [flags -> results 3 / 5 / 6: G which is which; the labels in order of the hints are `0/115 Job Settings`, `0/116 Edit Party`, `0/117 View Ruleset`]. The five rows are the **five rounds**; each round block is the same 0x16DC option block as the 1v1 page (stage / level / type / strength / judgment / rules), popped up per row exactly as in section 11; in 1v1 the page shows one such block, here five.
* Format and what it does [C]: `S+0x8AB0` -> `S+0x82F0` (`FUN_08A9B9AC`) = **request word +8**; the list builder copies the request to `builder+4`, so it is `builder+0xC`, which `FUN_08AB2500` stores in **`seq[1]`** (sequence kind: 0 sum / 1 versus-lists, sequence.md). [G on the names: 0 = Tournament "same character fights until defeated, defeat the captain" and 1 = Round-Robin "every character fights, more wins takes it" (texts `0/101`, `0/102`); this fits `seq[1]`.] The majority-rule flag of sequence.md `+3 & 8` is **not** set here [C: `FUN_08AB2500` ORs only 1 and 2 into `seq[3]`], so the "more victories" rule comes from the format / the sequencer's own `FUN_0891BDFC`.
* **30** `08A9914C`: online prompt handling (flag `0x10`), else `FUN_08A9B1B8 != 0` -> `FUN_08A9B238` (dtor + free widget `S+0x8040/0x8044`), `FUN_08A9D080`, state 31. **31** `08A99248`: resume (sprite list `0x08AA3A60`, status page 1, state = `S+0x914`).
* **Party request build `FUN_08AA199C`** (state 29, result 1, offline) [C]: for i = 0..4: if CPU record `S+0x8320 + i*0x18` has a character, `+8 / +0xC / +0x10 = FUN_08AB1420 / 1428 / 144C(rb_i)` (strength tier, level cursor, type of round i); always `S+0x8398 + i*0x160 = FUN_08AB1510(rb_i, 0)` (resolved stage), `+0x839C = FUN_08AB1610(rb_i)` (judgement, 4 stays Random), `+0x83A0 = FUN_08AB16A8(rb_i)` (rule cursor), and if >= 0 the 0x154-byte rule slot `rb_i + 0x194 + slot*0x154` is copied to `S+0x83A4 + i*0x160`. Then (kind != 2) `FUN_08A9BBF0`: **for every round whose CPU slot is empty or whose player slot is empty it fills `+0x8334 + i*0x18` with `FUN_08A9BAEC`** = a random character from the unlocked list `DAT_089D771C` (`0x12`-byte records, count `DAT_089D7718+8`) excluding those rejected by `FUN_08A9BAA0 / BA40` (already in the party / banned), picked with `FUN_08AB1C8C` (menu LCG). Kind 2 copies the per-member extras `S+0x7E54` into `+0x8334`. Finally `FUN_08A9B9AC(app, S+0x8AB0)` writes the format word. This block (`S+0x82E8`..) is what the finaliser hands to `FUN_08AB24B8` (section 6): **side 0 = the member pairs `S+0x82F8`, side 1 = the CPU records `S+0x8320 + i*0x18`, rounds `S+0x8398 + i*0x160`**. **Member order = roster slot order** (compaction keeps order); a round index is a member index, so the sequencer plays member i vs CPU i in round i. [C]

* **Runtime (9 Dec, Group Battle online, tag team on):** `tagteam_menu.cpp` logs this widget state as `[TTGB] setup screen <screen>: column C row R state S`
  (`S` = `[screen + 0x7CFC] + 4`). Online the page idles in **7** (the online-wait entry of the table is the live list that takes input), goes to **5** while
  Player Select and its YES dialog are up (the teardown entry: the page's UI objects are freed while the picker runs [G on why]) and back to 7 once the pick
  is registered (`[TTCPU] row N ... is this player's own` on the same frame). Rows 0-4 are the party rows, column 1 row 5 = Enter Battle. The harnesses time their
  presses by it (`mp_fast.pick_fighters`, `xdev_test.lobby_enter`); the same values are listed in tag-team.md (`[TTGB]`). States 2 / 3 were not seen online.

### 12.5 Edit Party (32-35) [C flow, G name]
* **32** `08A992C0`: `S+0x910 = 0x21`, list `0x08AA3A60`, status page 1, **`FUN_08AA161C`**: new roster widget (handle `S+0x9BC / 0x9C0`) with `FUN_08B2B9F0` = **mode 5** (`partyStruct = S+0x7C20`, callback `FUN_08A9CF28`); in comm tournament (`0x80`) the party struct is first rebuilt from the net (`FUN_08AB45CC` fields 1, 2, 4 of each member), mode 6 `FUN_08B2BA14`. Then backdrop, `FUN_08A99364` once, cue 0.
* **33** `08A99364` loop: poll `FUN_08A9B314` = `FUN_08B2BA5C(S+0x9C0)` (skipped while comm busy `FUN_08A9B2D4`). Results **1 / 2**: `FUN_08A9BCD8` copies the edited party back to `S+0x7C20`, compacts the extras into `S+0x82FC` (the edited forms), next **0x1C** (back to the setup page), state 34, `FUN_08A9D060(DAT_08AA3F44)` (hide backdrop). **3**: preview (flag 8, `S+0x918 = 0x10`). Fade done: next `0x30`, or **0x20** when flag 8 (come back here after a preview).
* **34** `08A995A8` leave (`FUN_08A9B354`), **35** `08A99624` resume (list `0x08AA3BE0`, page 2). [C]

## 13. Communications variants of the same screens (summary, details in menu-comm.md)
`S+0x81B4 & 0x40` = comm party (kind 3 variant 1), `0x80` = comm group/tournament (variant 2), `0x20` = comm 1v1 (kind 3 variant 0), `1` = online. Their extra code (the `0x1000/0x2000` prompt handshake, `FUN_08AB5790/58E0` page publishing, the 0x100/0x1000000/0x8000000 ready bits, `FUN_08AB78E8` start) is shared with the offline states, which is why the offline loops contain `& 0x40/0x80` branches. Offline Quick Battle never takes those branches. [C]

### 13.1 Comm group route, states 36-47 (page variant 2) [C flow, G names]
* **36** `08A9969C`: list `0x08AA3BE0`, status page 2, `S+0x8ABC = DAT_09B6F408` (when `0x80000`), **`FUN_08AA02F8`** creates the party-setup widget in its **comm tournament** form (`FUN_08AAFC68(.., 0, net)`: the same 0x7D04 class, with 5 player slots `S+0x7D24.. / S+0x7E50..` cleared, `S+0x8AB4 = 5` slots or the lobby's count (`FUN_08AB456C(net, 0/1)`)), backdrop, cue off (`S+0x81C4 = -1`), `DAT_09B6F3E0 |= 1` online, state 37. If the net has no valid host row (`FUN_08AB47BC == -1`) it raises status prompt 6.
* **37** `08A9F904` loop: same widget poll; results: **1** = ready toggle / start (online handshake: `FUN_08AB6094`, `FUN_08AB6440 / 6348 / 689C` validate the roster, prompts 7 / 3 / 0 via `FUN_08AB3A38`; sets `0x100` and publishes page 3), **2** = unready / leave, **3 / 6** preview A / B (`S+0x918 = 0x24`), **5** -> next **0x2C** (Edit Party for the comm group, state 44), **4** -> next **0x28** (character pick for one slot, state 40; saves the slot index `S+0x81B8 = FUN_08AAB63C(widget, 1)` and the party size `S+0x81BC`); `FUN_08A9C83C` / `FUN_08AAB88C / 8F0` choose the cue: 7 / 10 / 0xD / 6 / 9 / -1 by (rule set, filled slots, lobby ready).
* **38** `08A99810` / **39** `08A9990C` leave / resume (page 0 sprite list `0x08AA3964`).
* **40** `08A99984`: `FUN_08AA0D48(app, 0)` + `FUN_08AA06A4` loop, cue 0, `S+0x81C4 = 0`, publishes `FUN_08AB58E0(net, 6, 0)`, `8, slot`. **41** `08AA06A4` loop (slot character pick for a room slot `S+0x81B8`): result 2 = confirm (`S+0x804C = id`, writes the pick into the lobby tables: `FUN_08A9C268`, `FUN_08AB4A70/4B4C/5170/51F4`, `DAT_09B6F2B4[slot]`, `DAT_09B6F2C8`, `DAT_09B6F318`, `S+0x82F8[slot]`, clears the slot's level / strength when the character changed), **4** = back / keep, **3** = clear the slot (id -1 / 0), **5** = Look (preview A, `S+0x918 = 0x28`); next 0x24 in all cases. **42** `08A99A44` / **43** `08A99A90` leave / resume.
* **44** `08A99AC8` / **45** `08A99B80` / **46** `08A99DC4` / **47** `08A99E40` = a copy of 32-35 for this route (mode-5 roster widget, results 1 / 2 -> next **0x24**, 3 -> preview with `S+0x918 = 0x10`, fade-done target `0x2C` when flag 8 else 0x30).

## 14. Tag 2v2 route
There are **no tag screens in the retail menu overlay**: none of the 53 states creates a second player-side member beyond the five party slots, and the only requests are the type-4 (1v1) and the party list builders (`FUN_0891A810` / `FUN_08AB24B8`). `kPartyHead` / `tagteam_menu.cpp` are the project's own addition. [C for the 53 states; L for the runtime side, not re-checked]

## 15. Corrections to earlier sections
1. `FUN_08AA1C1C` (called first in every loop state) is **not** a fade check: offline it returns -1 immediately (`S+0x81B4 & 1 == 0`); online it polls the net layer (`FUN_08AB6D84`, `FUN_08AB377C(S+0x8AE0)`) and returns 1 when the lobby asks to close (peer left, prompt "Disconnect and return to lobby?" accepted, flag `0x2000` set), which every loop turns into the exit fade. [C]
2. Section 2 row 15, 19, 23 (`stub`) are correct, but the **resume of group 16-19 is "state = next" only for 19 and 23**; 27, 31, 35, 39, 43, 47 are real functions (listed above) that also reset the UI sprite list. [C]
3. Section 2 said the setup page "STAGE, STRENGTH, LEVEL, TYPE, RULES, JUDGMENT" in that order for the **screen**; the table `0x08AA8790` gives the cursor offsets in the order Stage, Strength, Level, Type, Rules, Judgment, which is the on-screen order (text `0/35..0/39`, `0/40`). [C]
4. "5 = random-select variant" in state 5 is wrong: exit code 5 is **Look** (the abilities / equipment preview); the select object has no random-select variant (Random is the -2 tile). [C]
5. Page variant 2 is not "Tournament" in the Quick Battle sense. The English words Tournament / Round-Robin are the two **formats of the Party battle** (page `0/99, 0/100`, format word `S+0x82F0`); variant 2 is the Communications group page. [C on the flow, G on the naming]
6. Section 2.1 point 3 "Back goes to state 8" for the setup page is right for kind 0; kind 2 goes back to **4** (code in state 13 result 2). [C]

## 16. Blocks written by each state (summary) [C]
| State(s) | Writes |
|---|---|
| 0 | `S+0x91C = 0`, widget pointers `S+0x92C / 0x978 / 0x9B0 / 0x9B8 / 0x802C / 0x8044 / 0x9C0 = 0`, `S+0x81CC/81D0` char list, header caption (`FUN_088854C4(DAT_089D69E8, 0x1D, 0x08AA3C5C[0x70F4, 0x70F7, 0x70F9, 0x70F8])` = offline / comm 1v1 / comm group / kind 2), `S+0x8AF4` title widget (`FUN_08AB7E40/7E80`) for page 0 / 1, state := `S+0x914` (or 1 online tournament) |
| 5 | `S+0x804C`, `S+0x914`, comm `DAT_09B6F2B4/2C8/3E0`, `S+0x8048`, `S+0x8060` (zeroed, Look), `S+0x91C/918` |
| 9 | `S+0x8050`, `S+0x914` |
| 12-15 | widget -> `S+0x9C4` round block 0, `S+0x1F44/48/49/4A/4C`, `S+0x8060` (preview), `S+0x8058` go, `+0x910/914/918/91C`; builds the request at `app+0x158` (5.2) |
| 16-19 | `S+0x7C20` (0x128 party struct), `S+0x8054` preset, `S+0x82F8` pairs, `S+0x8A78` name |
| 20-23 | `S+0x7D4C` (opponent party struct), `S+0x8320 + i*0x18` CPU records, `S+0x91C |= 0x10` |
| 24-27 | `S+0x7C14`, `S+0x82F0` format (unreachable) |
| 28-31 | `S+0x9C4 + i*0x16DC` round blocks, `S+0x82F4`, `S+0x7C1C`, `S+0x82F0` format (`S+0x8AB0`), request block `S+0x82E8..` (`+0x8320.. +0x8398.. +0x83A4..`), `S+0x8058` go |
| 32-35 | `S+0x7C20`, `S+0x82FC` (edited forms) |
| 36-47 | comm only: net tables `DAT_09B6F2B4.. / 2C8 / 2DC / 318 / 3E0`, `S+0x81B8/81BC/81C0/81C8`, `S+0x8ABC`, `S+0x7D24.. / 7E50..` |
| 48-52 | frees UI, `S+0x8058` read, previews `S+0x805C`, no data written to the sequencer (that is the finaliser, section 5.1) |

## 17. Open / unknown after this pass
* The 40 cell records of the select grid (`FUN_08A81FB8`): the exact grid order of the 22 + 8 + 2 characters and which cells are the Random / All Random tiles in layouts 0 / 1 [G]; also what `chara_select_6` (`Normal / Alt 1 / DLC n`) is selected with (not in the QB states).
* The mapping physical button <-> logical bit (`4`, `8`, `0x1000`, `0x8000`, `0x10000`, `0x20000`, `0x10..0x80`): the roles are [C], the physical names are [G] (4 = confirm, 8 = cancel, `0x10/0x20/0x40/0x80` = up / down / left / right as used by the grid).
* Which of `inner+0x624..0x627` of the party-setup widget turns into results 3 / 5 / 6 of state 29 (`FUN_08AAB514` result plumbing through `FUN_08AA8F48` / `FUN_08AA8F9C` was not traced), hence which hint button is Job Settings / Edit Party / View Ruleset. The vtable entries `0x08AA8AA8 / 08AABC64 / 08AAB2E8` (slots 1-3) were read only by address.
* Who enters state 24 (battle-method page) in the Communications flow, if anyone.
* Exact semantics of `S+0x82F4` / `S+0x7C1C` after a poll and of `S+0x82F0` format values 0 / 1 as sequencer kinds (the Tournament / Round-Robin names are inferred from sequence.md and the texts).
* Roster widget inner states 3-6, 9-10 (sub menu, rename keyboard, online result) and `FUN_08B2A9B8` (slot occupied?) were only skimmed; `FUN_08B2B824` store layout (`inner+0x70C..0x73C` copy of the 13-word desc) is [C], their meaning is [G].
* The sprite ids behind the lists `0x08AA3964 / 3A60 / 3BE0 / 3BD8` and the background object `0x70F3`.
* Sound / cue ids: only the numbers were read; their names need the sound bank.

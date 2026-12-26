# Title screen app (menu overlay) end to end

Scope: the title / "prologue" app `FUN_089DE910 + FUN_089DE94C` of the **menu overlay** (`ovl_menu_app.elf`, `0x089DD4C0+`), what runs before it
(EBOOT boot), what it starts afterwards, and its idle / attract behaviour. Source: Ghidra decompile of the menu overlay
(`~/dissidia/ghidra_out_menu/089d0000.c`, functions `089DD4D0..089DFD6C`), EBOOT decompile (`~/dissidia/ghidra_out`), and the overlay data read from
`<work>/OVL_MENU_APP.bin` (loaded at `0x089DD4C0`; state table, voice tables, resource names). Tags: [C] = read directly in code / data, [G] = guess. Text labels cite
`mess_pk_<name> entry/index` from `~/dissidia/text_dump`.

## 0. Summary

* The EBOOT main thread (`FUN_08933398`, called from `FUN_0880424C`) runs one boot routine `FUN_0893354C`: init of all engine singletons, loads
  `general_archive/main/main.bin` + `main/JP/main_lang.bin` (`main_prologus*.bin` when the Prologus flag is set), loads the **menu overlay**
  (`FUN_08933C00`) and starts the title app with `FUN_089DE910(app, 1)` (arg 1 = **boot**) then `FUN_089DE94C`. After that the main thread only loops
  `FUN_08882250(DAT_089D69A8)` (the per-frame scheduler tick, `FUN_08933458`). [C]
* The title app is a one-object scene: task `TITLE::MainTask` runs a **20-entry state machine** (table `0x089E09E8`, state in `S+8`, dispatcher
  `FUN_089DD5DC`). States 0..5 are the save-data scan, 6 loads assets, 7..14 are the boot-only logo / notice sequence, 15/16 the title menu
  (New Game / Continue / Options), 17/18 an alternative press-start-only title, 19 = finished. [C]
* There is no separate "logo" or "language" app: logos are flash scenes inside the title app (states 9..14); the language / region comes from
  `language.bin` read by `FUN_08867BD4` (flags `DAT_089D5F1F`, `DAT_089D5F20`, savedata game name `DAT_089D6010`). [C]
* Choice results are decided in the finaliser `FUN_089DE548`: New Game -> Options app (create-data / transfer screen), Continue -> (resume Labyrinth,
  or Party Battle "TUTORIAL" gate `FUN_08B53D24(app, 0)`, or the start menu), Options -> Options app. 59 s of idle -> demo movie
  `talkevent/movie/DEMO.evex`, which relaunches the title when it ends. [C]

## 1. Boot flow before the title

| Step | Function | What |
|---|---|---|
| 1 | `FUN_0880424C` -> `FUN_08933398` | EBOOT main thread: `FUN_08993244`, creates the thread-ish object `FUN_089C5F80(&DAT_089CF494, FUN_08933378)`, `FUN_088769CC`, then `FUN_0893354C(DAT_089D85BC)`, loop `FUN_08933458` (never leaves), cleanup `FUN_0893347C` (dead code). [C] |
| 2 | `FUN_0893354C` | `FUN_08860DF8`, system init of ~40 singletons (file IO `DAT_089D69A8`, `FUN_08862720`, memory, pad, display `FUN_08867BD4` language.bin, `FUN_08867800` language flags, `FUN_0885BFFC(DAT_089D4E14)`, ...). [C] |
| 3 | language / region | `FUN_08867BD4` reads `language.bin` (0x54 bytes at `DAT_09B26AB8`): byte `+0x0E` -> `DAT_089D5F1F` (else `FUN_08860D88()`, always 0 here because `FUN_089C6078` is a stub), byte `+0x12` -> `DAT_089D5F20` (the **Prologus** flag), string `+0x14` -> `DAT_089D6010` = savedata **game name** (so the save scan below is region agnostic). `FUN_08867800`: language code `DAT_089D5ECC = 1` if `language.bin +0x0C & 2`. [C for the code, G for the meaning of 5F1F, see section 9] |
| 4 | main data | `FUN_088820C0` heap, loads `main.bin` (<= 0x180000) and `main_lang.bin` (<= 0x80000) (`FUN_08862854`), parses them (`FUN_08869954`), then registers every table (`FUN_088A0AB4`, `FUN_088A4258` voice records, `FUN_088B3930`, `FUN_088C6C7C`, `FUN_088D1604(DAT_089D7830, ...)` flash UI, `FUN_088AEC54(DAT_089D712C, ...)` = the save manager, ...). `snd_common.scd` goes to the sound system. [C] |
| 5 | overlay loader | `FUN_08933BF0(DAT_089D85E8)` (index = 0xFF) + `FUN_08933C00` -> `FUN_08933ACC(loader, 0)`: builds `"%s%s"` of `PTR_DAT_089D85C0` + `ovl_menu_app.elf` and loads it (`FUN_089331FC`). The three overlay names `{ovl_menu_app.elf, ovl_battle_app.elf, ovl_extra_app.elf}` are at `0x089D85C4`; `FUN_08933C00 / C28 / C54` load index 0 / 1 / 2. [C] |
| 6 | start title | `FUN_089DE910(DAT_089E09C0, 1)` -> `DAT_09B6C2C0 = 1` (**boot flag**), registers task callbacks init `FUN_089DEA14` / finish `FUN_089DEA34`; `FUN_089DE94C` queues it (`FUN_088650A4` start, `FUN_0886504C`). [C] |

Language / region selection UI: none. There is no choose-language screen; the text pak language is fixed by `main_lang.bin` / the system language (`DAT_089D5ECC`). [C]
Save-data check and load happen inside the title app (states 0..5). [C]

Other ways into the title (flag 0 = no logos, no boot-check): `FUN_089DEA74` (demo movie finish), `FUN_0888A6D8` (battle leave state 5, `0888A70C`), the start-menu dispatcher case 0 (`FUN_089E0CEC`, "back to title"), `FUN_089E0BDC` when `DAT_089D5F1F != 0` (the start menu is replaced by the title), the Options finaliser `FUN_08ABBE74`, and the EBOOT overlay-mode manager (`FUN_08933CBC`, mode 2). [C]

## 2. The app object

`app = DAT_089E09C0` (menu overlay, size >= 0x250). Scene data `S = *(app+0x1DC)`, a **0x3FAB0-byte** object (`FUN_0885C6CC(heap, 0x3FAB0, ...)`) holding the whole save-scan scratch space.

| App offset | Meaning |
|---|---|
| `+0x100` | the task object (`FUN_08864FF0(task, 1, 50000, 0x54)`: priority 50000, id 0x54 in the ctor `FUN_089DD4D0`); `FUN_08865088(task, 0,0, FUN_089DEA54, "TITLE::MainTask")` registers the update |
| `+0x134 / +0x138` | heap block (`FUN_0888204C(0x270800)`) and its allocator `FUN_0885C40C(.., "TITLE::BUF", 0x40)` (`FUN_089DE870`; freed by `FUN_089DE8C8`) |
| `+0x13C` | BGM object (`FUN_088D52AC / 5318 (id 0x39) / 53BC play / 54DC stop / 5528 free / 55AC keep`) |
| `+0x14C / +0x170 / +0x194 / +0x1B8` | four sound players (`FUN_0889F63C` ctor, `0889F6A0` set, `0889F750` play, `0889F704` stop, `0889F980` done?): +0x14C appear SE, +0x170 start SE, +0x194 logo voice, +0x1B8 character call voice |
| `+0x1DC` | `S` |
| `+0x1E0` | helper object (only when Prologus flag clear): `FUN_088623A8` init in ctor, `FUN_08862444` start (state 7), `FUN_08862450` poll every frame (`FUN_089DD5DC`), `FUN_0886243C` stop on exit. [G] disc / install streaming helper |
| `+0x24C` | its state; the menu accepts input only when `S+0x78 == 0` or `app+0x24C == 2` (`bVar1` in `FUN_089DF14C`) |

| `S` offset | Meaning |
|---|---|
| `+0x00` | 1 = **New Game chosen** (BGM kept through the hand-over) |
| `+0x01` | 1 = free `S` in the finaliser even when `S+0` is set |
| `+0x02` | 1 = left by **idle timeout** (attract), 0 = real choice |
| `+0x04` | **exit kind**: 0 normal, 1 press-start build (-> Arcade app), 2 -> start menu (never written by the title code seen; reachable only via a stale value) |
| `+0x08` | scene state (0..19) |
| `+0x0C` | menu sub-state (0..5), see 5.3 |
| `+0x10` | microsecond timestamp (`FUN_089C5FB8`) of the last user activity / logo start |
| `+0x14` | flash set (`FUN_088D0700(DAT_089D7830, 0x13, ...)`); `+0x18/+0x1C` logo-1 set / anim, `+0x20/+0x24` logo-3 |
| `+0x28 / +0x2C / +0x30 / +0x34` | flash anims: intro, menu, select (confirm), cursor |
| `+0x38 + 4*i` | per-item anims (count `S+0x3FAA8` = 3, or 2 with Prologus) |
| `+0x44` | end counter (frames after the fade) |
| `+0x48` | fade finished flag |
| `+0x49` | boot-check flag (see state 0), `+0x4A` its completion flag |
| `+0x4C` | **selected item** (0 New Game, 1 Continue, 2 Options) |
| `+0x50` | save-manager result after Continue (`FUN_088ABDC4`: 2 if save flag 0x200, 3 if 0x20, else 1 if 0x400, else 0) |
| `+0x54` | index of today's **title voice** (0..0x21, or -1) |
| `+0x58/+0x5C`, `+0x60/+0x64`, `+0x68/+0x6C`, `+0x70/+0x74` | buffer + size of `snd_se_title_appear.at3`, `snd_se_title_start.at3`, character voice `_SQE`, voice `_DDD` |
| `+0x78` | input gate flag (1 while the helper `app+0x1E0` is busy) |
| `+0x7C` | sceUtilitySavedata parameter block (0x600), mode in `+0xAC`, game name `+0xB8`, save name `+0xC8`, name list ptr `+0xDC` -> `+0xC28` (20 x `GameData%02d`, stride 0x14), file name `+0xE0` = `DISSIDIA.BIN`, data buffer `+0xDD0` (size 0x3ECC8), list result `+0x6AC` (20 x 0x48), loaded flag `+0xDCC`, newest-save date `+0x3FA98` |

## 3. Scene state table (`S+8`, jump table `0x089E09E8`, 20 entries, handler = `FUN_089DD5DC`)

| S | Handler | What | Next |
|---|---|---|---|
| 0 | `089DD674` | `S+0x49 = 0`; `= 1` when boot flag `DAT_09B6C2C0`; `= 0` again when `DAT_089D5F1F`. `FUN_088AC82C(saveMgr DAT_089D712C, S+0x49)`: sets save-manager flags `+0xEF8 |= 6` (and `0x40` when boot) and starts a scan (`FUN_088AC034(.,8)`, `FUN_088AC07C(.,1)`) | 1 |
| 1 | `089DD70C` | poll `FUN_088AC890(saveMgr)`; when non-zero: `S+0x4C = (result == 1)`, i.e. the **default cursor is Continue (1) when a valid save exists, else New Game (0)** | 2 |
| 2 | `089DD760` | build the savedata-utility request: 20 names `GameData%02d`, game name = `DAT_089D6010`, save name pattern `GameData*`, file `DISSIDIA.BIN`, data size 0x3ECC8, **mode 0xB (LIST)** (`+0xAC`), ptr/size of the list buffer (0x14 entries). `FUN_089C5858(params)` starts the utility: 0 = ok | 3 (6 on failure) |
| 3 | `089DD930` | poll `FUN_089C5868`: 0 = done -> 4; 2 -> `FUN_089C5898(2)` (update); 3 -> `FUN_089C5878` (shutdown); >= 5 -> shutdown, state 6 | 4 / 6 |
| 4 | `089DD9DC` | scan the 20 list entries (date at `+0x6AC`, name `+0x6BC`), keep the **newest** valid one (date window check with a constant lower bound), copy its name to `+0xC8` and date to `+0x3FA98`; if found: mode `+0xAC = 0` (**AUTOLOAD** of that slot), `+0x66C = 0`, start the utility. None -> state 6 | 5 / 6 |
| 5 | `089DDB68` | poll the autoload: status 0 -> `S+0xDCC = 1` (data loaded) -> 6; 2 / 3 as in state 3; >= 5 -> shutdown, 6 | 6 |
| 6 | `089DEAA8` | **asset load**: `FUN_088F4638(0)`, `FUN_08A874EC(0)`; flash resources via `FUN_088D00FC(DAT_089D7830, heap, 0x100000, group 0x13, table)`: `menu/menu_pk_title_gim_0.bin`, `menu/JP/menu_lpk_title_gim_0.bin`, `menu_pk_title_seq_0.bin`, `JP/menu_lpk_title_seq_0.bin` (the `_prologus_` variants at `0x089E0880` when Prologus); BGM id 0x39 (`FUN_088D5318(app+0x13C, 0x39, 0xE1000)`); loads `sound/snd_se_title_appear.at3`, `sound/snd_se_title_start.at3`; picks the **title voice** with `FUN_089DFD6C` (sec. 7) and loads `voice/JP/event/title_call/<code>.at3` for the `_SQE` and `_DDD` variants. Next state: **7 if boot flag**; else **15** when `DAT_089D5F1F == 0` / **17** when it is set. `S+0x48` = 1 (fade-in pending) unless `DAT_09B47FD0 >= 255` (then fade from black: `FUN_08873D34 / 08873DB0`) | 7 / 15 / 17 |
| 7 | `089DDC20` | boot only. `S+0x49 == 0` -> `S+0x4A = 1`; else `S+0x4A = 0` and `FUN_088AD524(saveMgr, FUN_089DE9EC)` queues async request 0xA3 (callback `FUN_089DE900` sets `S+0x4A = 1`). Starts helper `app+0x1E0` (`FUN_08862444`) when Prologus is off; `S+0x78 = 1/0` | 8 |
| 8 | `089DDCC4` | wait `S+0x4A`; then 9 if `FUN_08867888() == 6` (language code `DAT_089D5ECC`, only ever set to 1 in the code seen, so in practice **skipped**) else 11 | 9 / 11 |
| 9 | `089DDD18` | logo A: flash scene `0x4A08` anim `0x4804`, timestamp | 10 |
| 10 | `089DDDA0` | wait anim state 2 + flag `0x20`, or force-finish after 2.0 s (`FUN_088D9F5C(anim, 2, 1)`); free | 11 |
| 11 | `089DDE58` | logo B: scene `0x4A04` anim `0x4802`; plays the logo voice player `app+0x194` if a voice (`S+0x68`) is loaded | 12 |
| 12 | `089DDF24` | wait anim + voice finished, 2.0 s timeout; free | 13 |
| 13 | `089DE008` | logo C: scene `0x4A06`, anim `0x4806` (`DAT_089D5F1F != 0`) or `0x4807` (== 0); 4.0 s timeout | 14 |
| 14 | `089DE0A4` | when the anim ends: free it, `S+0x48 = 0`, start a white-fade (`FUN_08873D34`, colour 255.0 x4) and fall through next frame to 15 or 17 (`DAT_089D5F1F`) | 15 / 17 |
| 15 | `089DEE70` | **build the title menu** (flash scene `0x4A00` anim `0x4800`): select anim `+0x30`, item anims `+0x38..` (3, or 2 with Prologus), cursor `+0x34`, menu `+0x2C`, intro `+0x28` (anim id 9, tag 10); `S+0 = 0`, `S+1 = 1`; plays appear SE on `app+0x14C` and the call voices (`+0x1B8`); `S+2 = 0`, `S+0xC = 0`, timestamp | 16 |
| 16 | `089DF14C` | title menu update (sec. 5) | 19 via `FUN_089DE990` |
| 17 | `089DE1D0` | press-start title (scene `0x4A02`, anim `0x4801`; no item list); `S+0 = S+1 = 0` | 18 |
| 18 | `089DF9F0` | press-start update (sec. 6) | 19 |
| 19 | stub `089DE3A4` | finished; the finaliser runs from the task end (`FUN_08865158`) | - |

`FUN_089DE990` (end): `S+8 = 19`, `FUN_08865158(app+0x100)` (end task -> finaliser), `FUN_0886243C(app+0x1E0)`.
Per-frame prologue of states 16 and 18: `DAT_09AFB89C = DAT_09AFB89C * 0x343FD + 0x269EC3` (the global LCG is advanced every title frame, which makes the RNG state time dependent). [C]

## 4. Create / destroy

* Create (`FUN_089DE3AC`, task init): `FUN_0888A2B4(-1, 0)`, `FUN_089DE870` (TITLE::BUF 0x270800), registers the update task, `FUN_088D52AC(bgm, heap, 0xE1000)`, allocates `S` (0x3FAB0, zeroed fields, `S+0x54 = -1`, clears `0xC28 (0x1A4)`, `0x67C`, `0x688 (0x5A0)`), `FUN_088D1604(DAT_089D7830, 0)` (reset flash manager), `FUN_08883F78`, `FUN_08883F64`, helper ctor when Prologus off. [C]
* Flash objects are created in states 6/9/11/13/15/17 and freed one by one (`FUN_088DA060` anim, `FUN_088DAB44` set); the sound buffers `S+0x58/60/68/70` are freed by the finaliser. [C]
* Destroy (`FUN_089DE548`, task finish): frees the four sound buffers; **if `S+0 == 0`**: stops BGM (`FUN_088D5528`), frees `S`, zeros `app+0x1DC`, `FUN_089DE8C8` (frees TITLE::BUF); **else** (New Game) keeps BGM / heap alive for the next app (`FUN_088D55AC(bgm, heap, app+0x134)` hand-over) and frees `S` only when `S+1 != 0`. Then `FUN_088D0370(DAT_089D7830, 0x13, 1)` (release flash group 0x13) and `FUN_08883F8C`. Then the dispatch of section 8. [C]

## 5. Title menu (states 15/16, `FUN_089DF14C`)

### 5.1 Entries

| `S+0x4C` | Entry | Select-anim id (`0x089E09D0`) | Item anim table (`0x089E09DC`) |
|---|---|---|---|
| 0 | **New Game** | 7 | 4 |
| 1 | **Continue** | 1 | 0 |
| 2 | **Options** | 3 | 2 |

Only 0 and 1 exist when Prologus is set (`S+0x3FAA8 = 2`, otherwise 3). Item positions come from tag table `0x089E09C4 = {2, 1, 0}` (`FUN_088DA0A8`). The entry names are baked into the title flash (`menu_pk_title_gim_0.bin`), not in a text pak; label ids behind the later screens: New Game's first screen uses `mess_pk_label 0/25 "Create New Data"`, `0/26 "Transfer save data"`, `0/44 "New Game +"` (section 8). [C for the order, G for the English names, from the later code paths]
Default cursor = Continue when the save scan found a valid save (state 1). Up / Down wraps (`FUN_088D4BF4(0)` = cursor SE). [C]

### 5.2 Inputs [C structure, G for the button names]
Two input objects (`FUN_08872088(0)` and `FUN_088729A0(0)`, calling vtable `+0x14` = "pressed" and `+0x24` = "pressed with repeat"): **decide** = mask `0x8` on the first or `0x4` on the second (`DAT_089E07B8/C0`); **move** = `0x10` (previous, wraps to the last item) / `0x20` (next, wraps to 0) via `DAT_089E07C8/D0`. Every accepted input updates the idle timestamp `S+0x10`. Input is ignored until the intro anim (`+0x28`, tag 10) and the menu anim (`+0x2C`, tag 6) finished and while `S+0x78 != 0 && app+0x24C != 2`.

### 5.3 Sub-state `S+0xC`

| Sub | What |
|---|---|
| 0 | **idle / input**. First frames: wait intro anim (tag 10), start menu anim (5 -> tag 6) and BGM (`FUN_088D53BC`); start item anims. Decide: select anim `+0x30` starts with the per-item id, the appear voice is stopped, the start SE plays on `app+0x170`. Idle: if Prologus is off and `FUN_089C5FB8() - S+0x10 >= 59,000,000 us` (**59 s**) -> `S+2 = 1`, sub 2. Select anim finished (flag 0x20) -> sub 2 |
| 1 | no-op |
| 2 | **execute choice**. If `S+2 == 0`: item 0 -> `S+0 = S+1 = 1`, `FUN_088AB800(saveMgr, 1)` (**initialise a brand-new save block**: clears the 0x3ECC8 buffer, writes the header, calls all the sub-table initialisers `088B0788 / 088CB210 / 088F0734 / ... 08920884`, sets bit `0x2000000` of the profile word by `FUN_0885C304` language class); item 1 -> `FUN_088AC294(saveMgr, 4)` (**load the selected save**, op 4); item 2 -> nothing. Idle exit does nothing. -> 3 |
| 3 | wait save manager idle (`*DAT_089D7280 == 0`). For Continue: `S+0x50 = FUN_088ABDC4(saveMgr)`; result 2 or 3 = **load failed**: reset select anim (`FUN_088D9F5C(+0x30, -1, 1)`), back to sub 0 with a fresh timestamp. Otherwise: white fade-out (`FUN_08873DB0` 255.0, `FUN_08873D34`, 3 frames), BGM stop (`FUN_088D54DC`) unless `S+0 != 0` -> 4. Special case: `S+0x54 == 0x20` and save flag `+0x1DFB8 & 0x10000` sets `+0x1DF90 |= 0x800` [G] unlock tied to the special voice 0x20 |
| 4 | wait both SE players and the fade; free anims, stop sounds -> 5 |
| 5 | `S+0x44++`; after 6 frames: `S+4 = 0`, `FUN_089DE990` (end) |

## 6. Press-start build (states 17/18, `FUN_089DF9F0`)

Used when `DAT_089D5F1F != 0` (build / platform flag, see section 9). No save scan result is needed (`FUN_088AC8C8` returns 1 at once when 5F1F is set). Sub 0: intro anim done (id 0x12, menu anim `0xB/0xC`), decide input (the same two masks) -> select anim `0xD`, `FUN_088AB800(saveMgr, 1)`, fade white, BGM stop, sub 4 -> 5 -> **`S+4 = 1`** and `FUN_089DE990`. The finaliser then starts `FUN_089E7DF0(DAT_089E9D38, 0, 0)`, the **Arcade app** (start menu entry 4). There is no idle timeout here. [C]

## 7. Daily title voice (`FUN_089DFD6C`, called in state 6) [C code, G meaning]

`S+0x54` = voice index 0..0x21 or -1, only computed when a save was loaded (`S+0xDCC`). Uses the clock (`FUN_089C5D98`: year, month, day, hour, minute) and checks that "now" lies after the loaded save's date (`+0x3FA98`), the 2011-04-01 lower bound and flag `S_save+0x1DE68 & 0x100`.

* Base: **by day of month** from the table at `0x089E07D8` (31 ints): day 1..31 -> `{0,2,4,6,9,12,14,18,20,22,26,27,29,8,10,13,16,17,21,23,1,3,5,7,10,13,15,19,21,24,1}`.
* Overrides in order: day 15 with save flag `+0x1DEA8 & 0x80000` -> 0xB; day 11 with flag `+0x1DEA8 & 0x800000` and (hour % 12 == 11 or minute == 11) -> 0x19; day 12 with (hour % 12 == 0 or minute == 12) -> 0x1C; language class `FUN_0885C304 == 1` and day % 10 == 7 with (hour % 12 == 7 or minute == 7) -> 0x21; flag `+0x1DE80 & 0x10000` and day 1 with (hour % 12 == 1 or minute == 1) -> 0x20; save byte `+0x1DD50 ==` weekday (`FUN_089C5D70`) -> 0x1E; 5 % random when `+0x1DEA8 & 0x4000000` -> 0x1F; flag `+0x1DE80 & 0x10000` and not `+0x1DE58 & 0x800` -> 0x20. (So "day matches hour / minute" easter eggs, a weekday voice, a rare random voice, and a one-time special.)
* Voice files `voice/JP/event/title_call/<code>.at3`, codes in table `0x089E08B0` (`_SQE`) and `0x089E0938` (`_DDD`; 1, 3, 30 absent): 0 wo, 1 ga, 2 fn, 3 em, 4 on, 5 cd, 6 ce, 7 gb, 8 ca, 9 bu, 10 ed, 11 gi, 12 ti, 13 cf, 14 cl, 15 sf, 16 tf, 17 la, 18 sq, 19 am, 20 zi, 21 kj, 22 td, 23 yu, 24 je, 25 pr, 26 sh, 27 va, 28 gs, 29 li, 30 co, 31 ch, 32 na, 33 ae (`title_<code>_SQE`). [C]

## 8. After the title: the finaliser dispatch (`FUN_089DE548`)

Read after the common cleanup. `kind = S+4`, `idle = S+2`, `sel = S+0x4C`, `res = S+0x50`.

| Condition | Action | Next app |
|---|---|---|
| `kind == 1` | `FUN_089E7DF0(DAT_089E9D38, 0, 0)` | Arcade app (press-start build) |
| `kind == 2` | `FUN_088F07A0`, `FUN_088F2294`, `FUN_089E0BDC(app, 0)` | start menu |
| otherwise | first `FUN_088F07A0()` (clears the per-session flags `DAT_089D7F14/16/18/1A/1B` and the 16-byte block `DAT_09B698C8`) and `FUN_088F2294()` | see below |
| `idle != 0` | `FUN_088E980C("talkevent/movie/DEMO.evex", 3)` + `FUN_088E991C(0, FUN_089DEA74)` | **attract demo movie**; its completion callback `FUN_089DEA74` = `FUN_089DE910(app, 0)` + `FUN_089DE94C` (title again, boot flag 0, so no logos) |
| `sel == 0` (New Game) | `FUN_08ABC158(DAT_08AC4560, 1, 0, 0)` + `FUN_08ABC1D0(.., 0, 0)` | **Options app, purpose 0** = the "Create New Data / Transfer save data" screens (`mess_pk_label 0/25..0/58`, New Game +, Simple Transfer, Elixir Pack, Prologus transfer). Its finaliser `FUN_08ABBE74` then goes to the **Party Battle TUTORIAL** gate `FUN_08B53D24(app, 0)` (Prologus off) or the start menu |
| `sel == 1` (Continue) | `FUN_088F1BFC()` (computes `DAT_089D7F14/16/18` from the last-play date in the save, i.e. consecutive-day / elapsed-days bookkeeping [G]) then: `res == 1` -> `FUN_088F0A78(1)`, `FUN_08B3CDDC` (= `FUN_08B3C900(10, -1, -1, -1)`), `FUN_08A8A328` = **resume the Labyrinth** (the save carries an in-progress dungeon flag 0x400 [G]); else Prologus off -> `FUN_08B53D24(DAT_08B54058, 0)`; Prologus on -> `FUN_089E0BDC(app, 0)` | Labyrinth resume / Party Battle tutorial gate / start menu |
| `sel == 2` (Options) | `FUN_08ABC158(DAT_08AC4560, 1, 2, 0)` + `FUN_08ABC1D0` | Options app, purpose 2 (the normal options list) |

### 8.1 Tutorial (Party Battle mode 11) hand-off
`FUN_08B53D24(app, groupId = 0)`: if profile word `*DAT_089D726C & 0x800000` is **clear**: `DAT_089D8590 = 0` (group), `DAT_089D8592 = 0` (battle index), registers task `FUN_08B53FA4 / FUN_08B53FC4` and starts it -> `FUN_08B53DD8` builds battle `FUN_088C5C94(group)->+2+idx*2` and calls `bs_set_mode(11, 0, 0, 0)` (details in menu-other.md 3.6). If the bit is **set**: `FUN_089E0BDC(startMenu, 0)` immediately. The bit `0x800000` is set by the start-menu init `FUN_089E3DB8` (together with `profile+0x3B948 |= 1`), i.e. **the tutorial battles are only offered until the start menu has been shown once** (New Game, or Continue on a save that never reached the start menu). After the series ends (`FUN_08B53F60` increments the index and re-enters `FUN_08B53D24(app, -1)`) the start menu bit gets set when the start menu opens. [C]

### 8.2 Start menu
`FUN_089E0BDC(app, 0)` (`DAT_089E75C4`): if `DAT_089D5F1F == 0` registers the start-menu task (`FUN_089E0B7C / 0BBC`) and starts it; else it goes back to the **title** (`FUN_089DE910(app, 0)`). Start-menu entry index 0 also returns to the title (dispatcher `FUN_089E0CEC`, menu-other.md 4). Labels: `mess_pk_start_menu 0/0..0/16` (Story Mode, Arcade Mode, Labyrinth, Quick Battle, Communications, ..., Options, Save Data, Load Data). [C]

### 8.3 Other users of the overlay-mode manager (EBOOT)
`FUN_08933DB0(DAT_089D85EC, mode)` (called by the Options finaliser with 0 / 1): stores mode at `+0x134`, task `OVERLAY_MODE::MainTask` (`FUN_08933F50 -> FUN_08933E14`): modes 2..5 load the menu overlay (`FUN_08933C00`), modes 0 / 1 load the **extra overlay** (`FUN_08933C54`; `ovl_extra_app.elf` = the data-install app, strings `INSTALL_MENU`, `menu_pk_media_install_*`, `data install fat`). Its finisher `FUN_08933CBC`: mode 0 -> `FUN_089DEBDC` of the extra overlay (starts the install menu), 2 -> title (flag 0), 4 -> Options (1, 2, 1), 5 -> Options (1, 2, 0), 1 / 3 nothing. [C]
NB `FUN_089DEBDC` in the **menu** overlay is only the mid-function tail of the asset-load state 6 (the Ghidra output splits it); it is not the same function as the extra-overlay entry.

## 9. Flags used
| Flag | Source | Effect on the title |
|---|---|---|
| `DAT_09B6C2C0` | arg 2 of `FUN_089DE910` | 1 = boot: logos (states 7..14), boot save check (`S+0x49`) |
| `DAT_089D5F20` | `language.bin +0x12` | Prologus: 2 items (no Options), `*_prologus_*` flash, no idle demo, no helper object, `main_prologus.bin` |
| `DAT_089D5F1F` | `language.bin +0x0E` (or platform bit 0) | **no memory-stick save system** (`FUN_088AC8C8` / `088AC9A8` shortcut): press-start title -> Arcade app, logo C anim `0x4806`, start menu replaced by the title [C for the effects, G that this is the arcade-cabinet / kiosk build] |
| `DAT_089D5ECC` | `language.bin +0x0C & 2` | language code; `== 6` would add logo A (never set seen) |
| `DAT_089D726C` bit `0x800000` | set by start menu init | tutorial gate |

## 10. Unknowns
* What the 0xA3 async request (`FUN_088AD524`, state 7) does (boot-time data check / install check [G]); contents of logo scenes `0x4A08 / 0x4A04 / 0x4A06` (flash content not read).
* Exact PSP button behind the masks `0x8 / 0x4 / 0x10 / 0x20` (the input objects are an abstraction; not traced).
* Meaning of `DAT_089D5F1F` (arcade / kiosk vs. "no save" build); `language.bin` is not on disk here, so the byte values were not checked. The labels of the three entries are inferred from behaviour, not from a text pak.
* `FUN_088AC890`, `FUN_088F2294` have no Ghidra function (mid-entries); the exact meaning of save-manager result codes 1 / 2 / 3 and of `S+0x4A` timing.
* Whether the demo movie `DEMO.evex` can be interrupted by a button (talkevent system, `FUN_088E980C / 991C`, not read); what `kind == 2` is for.
* The date window logic in states 4 and the voice easter eggs (flag meanings in the save at `+0x1DE58..+0x1DEA8`).
* Which extra-overlay entry corresponds to Options purposes 0 / 1 (mode 0 vs 1).

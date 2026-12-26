# Settings menu

Open it with **Esc** / **F1** (keyboard), the **Guide** button or **L3 + R3** (pad), or the menu button at the top of the touch controls.
The game pauses while it is open.

Controls

| Input | What it does |
|-------|--------------|
| Pad: d-pad / left stick | Up / down choose a row, left / right change its value |
| Pad: Cross / Circle | Select / Back (up one level, then close) |
| Pad: L / R | Previous / next category |
| Keyboard | Arrows, Enter (select), Esc or Backspace (back), Q / E or Tab (category) |
| Mouse | Hover highlights, click selects, the arrows and slider bars are clickable and draggable, wheel scrolls, right click = Back |
| Touch | Tap a row, drag the list to scroll (it coasts), slide on a bar to adjust, tap a category on the left; the on-screen game controls are hidden |

Layout: a category sidebar (Display, Graphics, Image, Effects, Controls (touch screens only), Network, Saves (the save manager:
[savedata.md](savedata.md)), Cloud, Mods, System, Drivers (Android), Debug), the rows of the category (some open a sub-menu: Image > HDR, Effects > Ray Tracing), and a description of the selected row below.
A long description scrolls by itself. The chip next to a description's title says how the choice is kept: **Saved**, **Next start**
(restart the game to apply) or **This session**.

**Controls > Button Prompts** (Automatic, PSP, Xbox, PlayStation, Nintendo, Keyboard; saved as `button_prompts`,
`PSPRECOMP_BUTTON_PROMPTS=auto|psp|xbox|playstation|nintendo|keyboard`): the game's button symbols drawn as the buttons you press.
Automatic follows the device player 1 used last: a PlayStation pad's shapes, a Nintendo pad's letters, Xbox letters for any other pad (a
Steam Deck's A B X Y with L1 / R1), the keyboard's keys (on the game's silver key caps) after a key press, the PSP's own after the
on-screen touch controls. Before anything is used it is the connected pad; without a pad the keyboard, on a touch screen the PSP's own.
A symbol names what sends the PSP's button in the layout in use (Controller Layout, Keyboard Controls, L / R Buttons,
`PSPRECOMP_SWAP_AB`, a Nintendo pad's label layout): a face button by its place, a D-pad direction or arrow key as an arrow, any other
button or key by its name (RB, L3, SPACE; a PlayStation pad's Share and Options as that pad calls them, on the Controller Layout page too:
Select and Start on a PS3 pad, Create on a PS5 pad). Where several do, a face button is named before a shoulder, a trigger, a stick click; a button
that sends two at once (Dodge) is not one of them. What nothing sends keeps the PSP's symbol, greyed. The log says what is shown:
`[RT] button prompts: Xbox (Cross = A, Circle = B, ...)`.

The game draws its prompts from 29 textures (`kTextures` in `games/dissidia/runtime/button_prompts.cpp`: menus, battle, the button games of
the EX Bursts, Customization, Collection, Labyrinth, RPG battles, summons) and on 32 of its English tutorial slides (`kSlides`). As one loads,
the runtime's texture editor (`psp_texpack_set_editor`) hands its pixels, or the texture pack's picture of it, to that file, which draws the
symbols again: a sheet at four times its size (a pack's picture of any other size is brought to it), a slide at twice its size or as large as
the pack's (the drawing builds on VCKing101's, MIT). The sheets are known by PPSSPP's xxh64 dump keys,
the slides by our texture ids ([texture-packs.md](texture-packs.md)); no other texture is decoded for it.
Finished sheets are kept in memory, and a change of style loads only these textures again. The large symbol of the EX Burst and some of the
Emperor's and Kain's are stored as one half that the game draws twice, once mirrored: a letter needs both halves, so the runtime gives each of the
two pieces its own (`runtime/include/psp_tex_halves.h`) once it has seen both (`[TEX] mirrored halves met`); until then they keep the PSP's
symbol. `PSPRECOMP_NO_TEXTURE_EDITS=1` keeps the PSP's symbols in the game's textures, `PSPRECOMP_PROMPTS_LOG=1` logs each redraw with its time,
and the keys of other textures of the same sizes.

The save dialogs, the on-screen keyboard, this menu and the screens the mod adds name the same buttons (`runtime/src/hle/psp_sd_buttons.h`,
`games/dissidia/runtime/prompt_glyphs.h`); the documents here quote their hints with the PSP's names. This menu reads the pad and the keyboard itself,
not through the layout: its hints name the pad's own A, B, LB and RB, or Enter and Esc. Test Controls always shows the PSP's names. The Controls page
is on every device; its Touch screen rows only with a touch screen.

**Controls > Controller Layout / Keyboard Controls** (remapping, per controller GUID and a keyboard map, `pad.<guid>` / `keymap` in settings.ini; capture dialog with 8 s timeout, swap on conflict, Reset to Default): see [controllers.md](controllers.md), which also covers the `[PAD]` log lines, the controller database, unmapped joysticks and Steam Input. Test rigs: `PSPRECOMP_TEST_OPEN_PAGE=padmap|keys[:<s>]`.

**Controls > Button Chord Window** (Off, Short, Medium; `chord_ms`, `PSPRECOMP_CHORD_MS=<ms>`, default Short = 70 ms, Medium = 110 ms, 0 = off):
in battle a face button pressed with no L / R held is held back for the window; if L or R comes down in it both reach the game in one
pad read (R + Cross dodge, R + Triangle dash, R + Square EX, R + Circle summon, L + Circle / L + Square assists), otherwise the button
arrives that much late (a tap shorter than the window is still delivered, for 34 ms). See frame-rate.md "Button chord window".

**Controls > L / R Buttons** (Shoulders, Triggers; `lr_buttons`, `PSPRECOMP_LR_TRIGGERS=1`): Shoulders (the default) is as before,
the shoulder buttons press L and R and so do the triggers. Triggers: only the triggers press L and R, the shoulders nothing, and the
prompts name the triggers (LT / RT, L2 / R2, ZL / ZR). **Player 1 Controller** (`p1_controller`, `PSPRECOMP_P1_CONTROLLER=any|keyboard|<GUID>`):
Any Controller (the default), one connected controller by name (the others are ignored: a Steam Deck with a pad plugged in, a pad
someone else holds), or Keyboard Only. A saved controller that is not connected stays a choice, marked "(not connected)".
**Controls > Test Controls** (generic runtime, `psp_settings.cpp` / `psp_settings_render.inc`; no setting is saved): a full-screen PSP
drawn with shapes (no image assets): D-pad, Cross / Circle / Square / Triangle, L, R, Start, Select and the analog stick, each lit
while the PSP input reads it pressed, the stick nub following the live position, and the raw stick values (0..255, 128 = centre) with the
list of pressed buttons on its screen. It shows the input after the game's mapping: keyboard (move keys press two buttons), controllers
(Player 1 Controller, L / R Buttons, A / B swap), the on-screen touch controls (they stay live over the screen; Start + Select touches
leave) and, for player 1, debug-socket injections. A tab per player: Player 1 is what the game reads for player 1; Player 2 is a
placeholder for split screen that reads the second connected controller (the first one Player 1 does not use; "No controller" if none).
The **Controller** panel shows the same player's physical controller (SDL game controller) raw, before the game's mapping: left and right
stick (live nub, raw -32768..32767 values, L3 / R3 click lights the ring), L2 / R2 as analogue bars (0..100 %, "DOWN" past the press
threshold) and the other buttons by SDL name (A B X Y, LB RB, Back / Guide / Start, D-pad), lit while down. Each control states what the game
does with it, read from the runtime's own mapping: L2 / R2 follow `PSPRECOMP_PAD_L2` / `_R2` (the game's run.sh sets L2 = R + Cross) or become
the PSP L / R when Controls > L / R Buttons = Triggers (LB / RB then do nothing); the A / B swap shows in A / B; R3 is the camera re-center; the
right stick is the PSP right analog the game reads. A line lists what is down as "button > game action". Keyboard-only / touch players show
"No controller for this player". On a tall canvas (design height >= 380) the PSP and the panel are stacked; on 16:9 two tabs (PSP /
Controller, click, touch or F3) switch between them. Test rigs: `PSPRECOMP_TEST_VPAD="rx,ry,lt,rt,buttonmask,lx,ly"` attaches an SDL virtual
controller holding those raw values (buttonmask bit i = SDL_GameControllerButton i), `PSPRECOMP_TEST_OPEN_TESTCONTROLS=<s>` opens the screen
by itself after that many seconds and `PSPRECOMP_TEST_TESTCONTROLS_VIEW=1` starts on the Controller tab.
Switch with a click or touch on a tab, PageUp / PageDown / F2, or by holding L + R for 1 s on a pad; on 16:9 the PSP / Controller views switch with a tab click or touch, F3, or Select + R held 1 s (pad). Leave with Esc, F1, Android Back,
the Exit button (click / touch), right click, or by holding Start + Select for 2 s (from any player's input; a bar shows the hold); all
other keys and buttons are the buttons under test and do nothing to the menu. `psp_input_sample(player, &sample)` (`psp_event_loop.h`)
is the API a split-screen mode can reuse; the pre-menu-gate state is kept by `publish_input` even while the menu hides it.
**Keyboard > Keyboard Controls** (a row that opens a list page: Cross opens, Back returns; two-button moves first, then the other keys): one key for each move that takes two buttons, both going down in the same pad read as the game needs
(R held first makes a block instead): D dodge (R + Cross), F dash (R + Triangle), E EX Mode (R + Square), V summon (R + Circle),
1 Brave assist (L + Circle), 2 HP assist (L + Square). Holding R or L and pressing the face button still works. (VCKing101's idea,
`docs/port/keyboard-controls.md`; our keys, as our keyboard layout is fixed.) `PSPRECOMP_KEY_LOG=1` logs every change of the buttons
the game reads.

Text fields (server, room, sync folder, WebDAV) open an on-screen keyboard: pad, mouse or touch, or just type on a keyboard. Its **Paste** key (or Ctrl+V) types the clipboard's text in: printable characters only, line breaks dropped, up to the field's length. The game's own name entry (Data Config > Player Name) has a Paste key and Ctrl+V too.

## Advanced sub-menus (9 Dec)

Rarely used options sit in an **Advanced** row at the bottom of their category (every setting keeps its saved key and its behaviour; only the page it is on changed):
- **Network > Advanced**: Send Sync Problem Logs, the PPSSPP compatible options (Port Offset, Minimum Timeout, Forced First Connect, UPnP, UPnP Use Original Port, Nickname, MAC Address, WLAN Channel, Extras, Packet Relay; PRO Adhoc Server mode only) and the spectator site's Spectator Server, Show Recovery Code, Reconnect With Recovery Code and Delete My Shared Matches. The category keeps the connection (mode, server, room, delay, rollback, status, UPnP in direct mode, ping), the PPSSPP compatible server rows, Share My Online Matches / Name / Rank / background notifications, Manage My Matches On The Web, Link My Discord and Discord status.
- **Controls > Advanced**: Player 1 Controller, L / R Buttons, Button Chord Window, Test Controls.
- **Graphics > Advanced**: Graphics API (Android / Vulkan builds that offer it) and Install / Delete a Texture Pack.

## Categories, restart and mods

The menu opens on the category list (left): Up / Down choose, Confirm or Right go in, Back returns (Back on the list closes). L / R and Q / E
still switch category from anywhere. The list scrolls when there are more categories than fit.

Changes marked **Next start** ask "Restart now / Later" when the menu is closed. Restart runs the launch command `run.sh` exports in
`PSPRECOMP_RESTART_CMD` (so mods are built again); without it the same program and arguments start again. Not on Android / Windows (OK only).

The **Mods** category lists mod folders with a `mod.json` (the repo's `mods/`, `PSPRECOMP_MODS_SRC`, and the game's mods folder) and extra
characters from the mods folder's `roster.txt`. A switch writes `"enabled"` into `mod.json`, or puts `#off# ` in front of the roster line.
(9 Dec) The page itself holds the *Game data fingerprint* and the installed mods' switches, plus one row, **Install / Remove Mods**, that opens a sub-menu with the installers and *Uninstall a Mod*. Installers that do the same job share one row (`PspModInstaller::group` / `variant`; left / right picks the source, Confirm runs it): **Install a Mod** (From a .zip file, From a folder, ISO patch (.xdelta)) and **Install DLC** (From a .zip file, From a folder); *Uninstall a Mod* and the install result line sit under them. The installers are the same as before: an `.xdelta` ISO patch, the DLC from a folder or from a .zip (below), and a mod from a .zip or from a folder (*Install Mod*: a mod folder, loose game files or CRC-named PACKAGE.BIN entries; loose-file-mods.md). The first row of the page, *Game data fingerprint*, shows which ISO patch this copy's game data comes from (`Emendatus 11.18.26 (d1da72)`, or `retail (no ISO patch)`) and how the other players of an online PPSSPP-compatible group compare (xdelta-mods.md "Playing online with an ISO patch"): read the six characters out to the other player to check you run the same patch.

**DLC** (issue 134). Dissidia 012's downloadable content (costumes, music, Aerith's unlock key) is a folder of NPDRM EDAT files named by the
8 hex digits of the asset's name hash (`PSP/GAME/ULUS10566/eac7bf53.edat` in PPSSPP or on a memory stick). The game opens each as
`ms0:/PSP/GAME/<game id>/<hash>.edat` with the NPDRM flag, calls `sceNpDrmEdataSetupKey` on it and reads the plain data. The runtime
decrypts an EDAT (`"\0PSPEDAT"` + PGD, `psp_npdrm.cpp`, ported from PPSSPP's amctrl) when the game sets the key; a file without the magic is
plain data and is read as it is. Install DLC from a Folder / from a Zip (Settings > Mods, or the installer's Import DLC row, which finds
PPSSPP and memory sticks itself) copies the files into the mod folder `mods/dissidia-dlc/dlc/` (`mod.json` with `"kind": "dlc"`), which shows
in the list below with its switch (applies at the next start; with every DLC folder off the game finds no DLC). Files copied by hand into
`ms0/PSP/GAME/<id>/` are found too, by name without regard to case, in any folder under `PSP/GAME` (a ULES01505 DLC folder works with a US game: the id is not matched), when there is no DLC mod folder. `PSPRECOMP_DLC_IMPORT=<folder or .zip>`
installs one at start and exits (tests). The async open of an EDAT leaves its completion callback queued instead of running it inside
`sceIoSetAsyncCallback`: the game stores the fd that `sceIoOpenAsync` returned only after that call returns, and the callback reads it back
(running it in place made it see fd -1; the EDAT was then never keyed and its encrypted bytes were parsed as data).

The **Network** category also has a **Discord** section (not on Android): **Discord Status** On / Off (applies at once, saved) and a
connection line; see [discord.md](discord.md).

The Network category also has a **Spectator Site** section: Share My Online Matches (default On), Name On The Site (Discord Name | Save Name), Spectator Server and Delete My
Shared Matches; see [spectator.md](spectator.md).

Only what changed is drawn. The drawing code runs through the whole screen and notes its steps (`DrawList`, `src/hle/psp_savedata_dialog.cpp`); each
square of 8 x 8 units sums up the steps that touch it, only squares whose sum differs from the last picture are painted, and only those go to the
graphics card (`changed_parts`). Large repaints (opening, a new page) use up to 4 threads. What moves on its own (background motes, pulses, a long help
text) moves 40 times a second and comes to rest four seconds after the last input; from then on nothing is drawn until something changes.
A new drawing step must be added through `Painter::paint` with everything it depends on in its closure (by value; pointers only to data that stays
as it is): what the sum does not cover is not repainted. `PSPRECOMP_SETTINGS_CHECK=1` compares every picture with one painted whole and logs
differences, `PSPRECOMP_SETTINGS_PROFILE=1` logs the drawing time per part and the share that was painted. `runtime/tests/run_settings_ui.sh` checks both.

The artwork at the canvas' size and the frosted panels are painted once, for one canvas size at a time, and copied from then on (the text entry's
panel once a text is entered). They are freed with the canvas 20 seconds after the screen was closed (`settings_free_images`, some 30 MB on a large
window); the picture's texture goes 240 presents after the last overlay.

## For game modules

- `psp_settings_request_open()` (any thread) opens the menu from a game's own menu entry.
- `psp_settings_add_debug_toggle`, `set_frame_rate_hook`, `set_voice_hook`, `set_texpack_hook` as before (`include/psp_settings.h`).
- `psp_settings_add_credit({name, by, help})` (15 Dec): a row on **System > Credits** (shown once a game adds one; up to 24). Dissidia's
  list is `games/dissidia/runtime/credits.cpp`, the same as the Credits section of the top-level README (keep them in step); it carries
  VCKing101's MIT notice, as their button prompt code ships in the game. Rows whose feature builds on someone else's work also end their
  help with a `Credit:` line (Button Prompts, L / R Buttons, Player 1 Controller, Keyboard Controls, Network, Rollback netcode, Voice
  Language, Texture Pack, Download a GPU driver, the PP / KP / summons cheats; the setup's Japanese voices and HD textures extras and its
  disc reading step). The Libraries row points to `THIRD-PARTY-NOTICES.txt` (`release/third_party_notices.py`: every bundled and
  compiled-in component with its full licence text; PC release `licenses/`, Android setup app assets).

## Status

Verified in a real run (Xvfb, NVIDIA GL, 2026-11-13): opens with Esc, category switch (Q/E and mouse), toggles and sliders write
`settings.ini`, the Network on-screen keyboard (typing, Esc cancels), mouse click / wheel in a letterboxed 1200x500 window, close
returns to the game. Not verified: pad, touch / Android, HDR and Ray Tracing sub-menus (the host GPU reports both Unavailable),
the ~60 fps animation / scale auto-drop (no frame timing taken), held-button leak after close.

## In-game entries (games/dissidia/runtime/menu_settings.cpp)

"Settings" is a row of the title screen, the start menu and the battle pause menu; choosing it opens this screen
(`psp_settings_request_open()`). `PSPRECOMP_MENU_SETTINGS=0` removes the rows.

- **Battle pause menu**: a fourth (or later) item of the game's own list widget, added just before the list opens (battle overlay
  FUN_08B1EBE8 builds the list, EBOOT FUN_088D72E8 adds, FUN_088D743C opens; up to 7 items). Its label and help text are served
  for marker ids by a hook of the text accessor FUN_0887AD78, so bars, font, cursor, help line and sounds are the game's. A
  confirm on it is taken back in the selection core's update (FUN_088D80AC). Not added during a wireless match.
- **Start menu**: the seven retail rows are pulled 21 px apart (an in-flight edit of entry 0 of
  `menu/menu_pk_upper_start_menu_seq_0.bin`, both keyframes of each row node), the cursor range of the top level is raised to 7, and
  the eighth row is drawn on the game layer (`ge_draw_set_game_layer`, `menu_layer.cpp`): the game's bold text face, the
  measured line / band / help-line colours and the pointing hand of the common UI sheet, following the Options row's live
  position. A confirm on index 7 is handled before ovl_menu FUN_089E45E8 reads its 7-entry mode table.
- **Title screen**: NEW GAME / LOAD GAME / EXTRAS and the bar nodes move up 16 (entry 0 of `menu/en/menu_lpk_title_seq_0.bin`)
  and Settings takes EXTRAS' place. The game keeps three rows; "Settings selected" keeps its cursor on EXTRAS and moves the game's
  own bar and hand (the selection instance, whose origin is the selected row's node) onto the fourth row, and Up / Down in and
  out of it are handed to the game's own moves so its sounds and animations play. The label is drawn in Crimson Text SemiBold
  small capitals; its underline is a copy of another row's underline from the game's own picture (`ge_draw_set_game_layer_copies`).

**Texture Pack** (Graphics): Off or one of the installed packs, applied at the next start; **Download Dissidia Recomp HD** (while it is not
installed); **Install a Texture Pack** (a .zip, on a PC also .7z / .rar,
with the file picker) and **Delete a Texture Pack** (not the one in use);
see [texture-packs.md](texture-packs.md) "Several packs, one applied".

**HD texture packs.** The added rows take their look from what the game really draws, so they follow both packs (our id-named
upscales and PPSSPP-style packs a player installs): the runtime keeps the image a watched texture was replaced with
(`psp_texpack_watch`) until the module has taken what it needs from it, and the rows use the HD pointing hand of the common UI sheet (id `c6f05e9985eebe31`) and, on the title, the
lettering colour and size of the labels on the HD title sheet (id `585ca08f8a5250d3`; e.g. white and about 0.6x on a pack with a
black title). The title bar, hand and underline are the game's own pixels. The pause menu row is the game's own and needs nothing. Ids
of retail textures: `tools/texpack_extract.py`.

A loose-file mod that replaces one of the two layout files keeps its own layout (the built-in edit is skipped), and the start
menu / title rows then overlap the retail rows; the pause menu row does not depend on files.

**What the game layer keeps in memory** (`menu_layer.cpp`, every added screen and the tag team HUD). A frame is a list of sprites, one per
primitive. A new one is painted in a float canvas (1920x1088x16 bytes at 4x), cut out and handed to the renderer, which keeps it as a texture; the
canvas is then empty again. All screens share the canvases, one per primitive being painted at the same moment: one, or two while the HUD's worker
thread and the game thread both paint. A sprite used in one frame only (a moving part) goes after 12 frames, any other after 90 frames without use.
`MenuLayer::trim()`, called every frame, takes the sprites of a screen that was not shown for 10 seconds, a few per frame, and gives back a canvas
nothing was painted in for 10 seconds; opening the screen again paints them again, as the first time. `begin()` without `publish()` needs `skip()`,
or the layer counts as being painted and keeps its sprites. A screen that bakes its picture itself (`begin_raw`, `bake`) has buffers of its own until
it calls `release()`. `PSPRECOMP_MENUGPU_VERIFY=1` (test, slow) reports a canvas that is not empty when it is taken. Host test:
`tests/run_menu_layer_test.sh`.

## Debug page notes (21 Nov)
- `psp_settings_add_debug_toggle` has no small cap any more (it was 10: the Jecht Combo Timing row, registered third, was dropped once the tag team added rows). The rows are a range of 256 row ids (`ROW_DBG0..ROW_DBG_END`, ids are per-row animation slots, `SET_MAX_IDS` = 1024) and the page scrolls.
  lists a row right below the FX Shaders row; the Jecht Combo Timing helper uses it.
- Controls > L / R Buttons (Shoulders / Triggers) is a value selector (< value >), not an On / Off switch.
- Controls > Keyboard Controls opens the Keyboard Controls sub-page (read-only lines: key, move, PSP buttons).
- Debug > **Button Chord Window (ms)** (Off, 10 to 200 ms in steps of 10): the fine version of Controls > Button Chord Window, the same saved `chord_ms` (default 70), applied at once. The Controls row shows "Custom (N ms)" when the value is none of its presets (Off / Short 70 / Medium 110).
- `PspDebugToggle` has `def` (the value Reset All sets) and `group`: rows with the same group name are listed on a submenu row of the Debug page (Cross opens, Back returns; the row shows "N of M on"). The Dissidia tag team rows use group "Tag Team". Generic code only: `g_dbg_groups`, `PAGE_DBGGRP`, `ROW_GRP0..`.
- Debug > **Reset All** (last row, asks Yes / No, No pre-selected): Performance Overlay off, FX Shaders on, GPU Sync off, Vertex Upload Sub, Glow Softening / Passes on, Effect Light sliders 2.5 / 1.5, chord window 70 ms, every game toggle to its `def`, and every developer option back to its default (those apply at the next start). Saved.

## Game-module saved values, Tag Team debug rows are test overrides (22 Nov)
- `psp_settings_saved_value(key)` / `psp_settings_save_value(key, value)` (psp_settings.h): a game module reads / writes a settings.ini key of its own (what the file held at the last read or save; writing rewrites the file). Dissidia uses
  `tagteam_lobby=mode,size,fill,strength,stage,rules,judgement,exb,assist` for the battle lobby's last choice.
- Debug > Tag Team: the mode rows (Tag Team (2v2), 3v3, 2v1, 1v2, Free-for-all) are test overrides now: the Battle Lobby (Select on a row of the Tag Team Battle setup screens, Battle Mode and Communications) decides the mode;
  a Debug row / env variable that is on wins over the lobby, and "Tag Team (2v2)" on makes every battle a tag battle (default off: plain Quick Battle / Group Battle are retail). See tag-team.md "Battle lobby in single player".

- System > **Reset to Default Settings** (asks Yes / No, No pre-selected): empties settings.ini (Debug > Reset All too) except the texture pack choice and `mod*` keys; frame rate Unlocked and VSync on at once, the rest at the next start (the restart question follows). Saves, mods and texture packs are other files and stay. A fresh settings.ini: frame rate Unlocked, VSync on.

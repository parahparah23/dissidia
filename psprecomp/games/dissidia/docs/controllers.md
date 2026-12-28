# Controllers, remapping and Steam Input

How the game finds controllers, what it logs about them, how a player remaps buttons and keys, and what to set in Steam.
Code: `runtime/src/psp_padmap.cpp` (layouts, identification, database, Steam handling), `runtime/src/psp_event_loop.cpp` (events),
`runtime/src/psp_settings.cpp` (the two settings pages). Tests: `tools/controller_test.py`, `tools/fake_pad.py`, ctest `prompts`
(`runtime/tests/test_prompts.cpp`: the names of buttons and keys, keyboards of other languages).

## Remapping (Settings > Controls)

**Controller Layout** (Controls > Controller Layout) and **Keyboard Controls** (Controls > Keyboard Controls). One row per action: the 12 PSP
buttons (Cross, Circle, Square, Triangle, L, R, Start, Select, D-pad), R2 (below), the camera re-center and the six two-button moves (Dodge = R + Cross, Dash =
R + Triangle, EX Mode = R + Square, Summon = R + Circle, Brave assist = L + Circle, HP assist = L + Square) and the lock-on actions (Lock left, Lock
right, both with hold = EX core; Lock nearest; Lock EX / summon core; Enemy list, held; [tag-team.md](tag-team.md)). The value is the button / key that does
it now. Press Cross (confirm, or click / touch the row): a dialog asks for the button, trigger or key. A controller binding is made when the button is let go; a second button pressed while the first is held makes a **pair** (both must be down).

- **Conflicts swap.** A button that already did something else takes the old button of the action being edited (Cross <- X: X was Square, so A, which
  was Cross, becomes Square). When the action had no button of its own (Dodge on a pad without a trigger binding) the other action is left unbound
  and the info row says so ("Square is now unbound"). An action with several buttons (L = LB and LT by default) gives all of them up; the first takes
  over the other action.
- **Triggers** are inputs like any other (LT, RT; L2 / R2 / ZL / ZR by pad type): by default they are Lock left / Lock right (both: nearest; held: EX core),
  LB / RB = L / R, R3 = camera re-center. Dodge and Dash have no button of their own by default: R + Cross / R + Triangle (keys D / F), or bind them. The
  chord actions can sit on any button. Controls > L / R Buttons and `PSPRECOMP_SWAP_AB` / `PSPRECOMP_PAD_L2` / `_R2` only change the defaults the layout
  starts from (a trigger set to anything but Dodge / Dash there keeps it); Reset to Default goes back to them. With L / R Buttons = Triggers the shoulders
  take the lock. Keys: G / H = lock left / right, T = nearest, Y = core; a saved keyboard map gets them where the key is free.
- **Extra buttons** (back buttons, paddles): SDL's paddles and Misc button, and raw joystick buttons the controller mapping does not name (`extra1`...),
  can be bound like any other, alone or as a pair. An Android key code SDL has no button for does not reach the game at all.
  `PSPRECOMP_PAD_L2=R+CROSS` / `_R2=R+TRIANGLE`), LB / RB = L / R, R3 = camera re-center. The chord actions can sit on any button, so "L2 / R2 / R3
  extras" and the chord moves are all rows of the same list. Controls > L / R Buttons and `PSPRECOMP_SWAP_AB` / `PSPRECOMP_PAD_L2` / `_R2` only change the
  defaults the layout starts from; Reset to Default goes back to them.
- **R2** is the development kit's second right shoulder button (PSP pad bit 0x0800). Only mods read it (Emendatus, [xdelta-mods.md](xdelta-mods.md)),
  so it is unbound by default; while such a mod is on its default is the left stick click (L3) and the R key. A keyboard map the player already changed is
  saved whole and gets no R: bind it on the Keyboard Controls page. It can be bound like any action, `R2` is a name `PSPRECOMP_PAD_L2` / `_R2` take, and
  the touch controls offer it as a button of a combination (Edit Touch Controls > Add Combo). It counts like L / R for the chord window.
- **Reset to Default** (last row of each page) clears the saved layout of that controller / of the keyboard.
- **Saved per controller.** `settings.ini`: `pad.<SDL GUID>=<input>:<hex mask>,...` (only the inputs that differ from the default; input names are SDL's:
  `a`, `leftshoulder`, `lefttrigger`, `misc1`, `paddle1` ..., `extraN`; a pair is `a+b:<mask>`) and, for the keyboard, `keymap=<hex keycode>:<hex mask>,...` (the whole map once it was
  changed). The GUID identifies the model (bus, VID / PID, version, name), so two identical pads share a layout and an unknown pad gets its own the first
  time it is edited. The page edits the controller Player 1 uses (the one used last, else the first allowed; Player 1 Controller picks one).
- **Keyboards of other languages.** A key is known by the character it types, so the default keys are where these letters are. A key that types nothing
  bound counts as the digit of its place in the number row (a French keyboard types signs there) or, where it types no Latin letter, as the letter a US
  keyboard has there (Russian, Greek ...), so the default keys and the settings menu's letters work on those too. A character that is bound itself
  wins; the button prompts show a letter of another alphabet as the sign a US keyboard has on its key.
- **Applied before the PSP button word exists.** The remap is the first step of the event handler (SDL button / trigger / key -> PSP mask), so the game,
  the chord window, the lock-step input and the online format only ever see PSP buttons: online play stays in sync whatever the layouts are. The
  on-screen touch controls keep the default layout (they are the game's own picture of the PSP) and work whatever Player 1 Controller says.
- **Cannot lock anybody out.** The settings menu never uses the layouts: it reads the raw SDL buttons (A / B / Start / L / R / D-pad) and the standard keys
  (arrows, X / Enter, Z / Backspace, Q / E, Esc / F1), and the Guide button or L3 + R3 always open and close it. The capture dialog ends by itself after 8 s
  with nothing changed, Esc / F1 / Android Back / the Guide button / a click or touch on Cancel end it at once, a pad's Back button also ends a key
  capture, Esc / F1 / F2 / F11 / F6-F9 / Alt / Ctrl / Win cannot be bound. Mouse and touch drive the whole page like every settings page.
- Test Controls (Controls > Test Controls) shows each button's action from the controller's own layout.

## What the game logs

One line per controller at connect (`[PAD] connected: ...`): name, GUID, VID:PID as SDL reports it and as the OS exposes it (they differ behind a Steam
virtual pad), version, SDL controller type, whether it is a Steam Input virtual pad, number of buttons / axes / hats and the SDL mapping string (or
`no mapping`, or `generic-fallback ...` when the game made a mapping itself, see below). Plus at start: the controller database load, SDL's version, whether
Steam started the game and the controller hints (`SDL_GAMECONTROLLER_IGNORE_DEVICES`, `_EXCEPT`, `_ALLOW_STEAM_VIRTUAL_GAMEPAD`, `SteamVirtualGamepadInfo`).
`[PAD] ignoring ...` = a duplicate of a Steam virtual pad was left out. `[PAD] layout ...` / `[KEYS] ...` = a remap. `PSPRECOMP_PAD_LOG=1` also logs
every button press and the PSP mask it became; `PSPRECOMP_KEY_LOG=1` logs every change of the PSP buttons the game reads. A bug report (Debug > Report
an issue) includes the log, so a "my controls are not detected" report arrives with the controller's identity.

## Controller database and unmapped joysticks

- The runtime carries SDL_GameControllerDB (zlib licence, https://github.com/mdqinc/SDL_GameControllerDB, `src/psp_controllerdb_data.inc`, refreshed with
  `runtime/tools/gen_controllerdb.py`) and loads it at start. Lines for GUIDs the player's own `SDL_GAMECONTROLLERCONFIG` / `_FILE` define are left out so the
  user's mapping wins; `PSPRECOMP_GAMECONTROLLERDB=<file>` is loaded after it and wins over the built-in one.
- A joystick SDL has no mapping for (not in the database, no automatic mapping) used to be ignored. Now the game adds a best-guess Xbox-like mapping from
  the joystick's own buttons / axes / hats (a b x y = buttons 0-3, shoulders 4-5, back / start 6-7, guide / stick clicks next, the D-pad on the first hat,
  sticks on axes 0-1 and 2-3, with six axes the triggers on 2 and 5) and logs it (`had no controller mapping: using a generic Xbox-like layout`), so the
  pad works at once and the layout screen can fix what the guess got wrong (leftover buttons are offered as Misc / Paddle inputs). Keyboards, mice, touch
  pads, motion sensors and anything with fewer than 4 buttons or 2 axes are left alone; `PSPRECOMP_NO_GENERIC_PAD=1` turns the fallback off.
- **ROG Ally.** Windows, Armoury Crate "Gamepad" mode (the default): XInput (VID 045e PID 028e), mapped by SDL. The pad's own HID interface (VID 0b05 PID
  1abe, ROG Ally X 1b4c) shows up as a plain joystick in some modes: no database entry, so the generic fallback above makes it a gamepad. Armoury Crate's
  "Desktop" / "Mouse" mode makes the pad act as a mouse and keyboard and no game sees a gamepad: switch it back (Command Centre button > Gamepad mode) or
  let Steam Input forward it. Linux / Bazzite: the `hid-asus-ally` driver exposes an evdev gamepad (SDL builds an automatic mapping) and, in other
  firmware modes, the raw HID device (generic fallback). Checked with fake pads of these identities (`tools/controller_test.py ident|flow`); not
  checked on the real handheld.

## Steam Input

Steam hands a game its controllers as **virtual gamepads** (VID 28de PID 11ff, an Xbox 360 pad's layout) and may also leave the real device (the Deck's
own pad 28de:1205, a Steam Controller, any pad Steam Input is off for) visible. What the game does:

- **Virtual pads are used when Steam started the game.** SDL hides virtual pads from a program Steam did not start (so a real pad is not seen twice). The
  game sets `SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD=1` (as Steam does in its games' environment) when Steam's variables (`SteamGameId`, `SteamAppId`,
  `SteamDeck=1`, `STEAM_COMPAT_APP_ID`, `SteamVirtualGamepadInfo`) are in the environment, also in the Deck's distrobox where only some of them arrive.
  An environment variable of the same name always wins (set it to 0 to see only real pads). `PSPRECOMP_STEAM_NO_VIRTUAL=1` skips our default.
- **No double input.** With a virtual pad open, a real pad that is the source of it is ignored (`[PAD] ignoring "..."`): Valve devices (the Deck's pad,
  Steam Controllers) always, a real pad with the identity a virtual one reports (SteamVirtualGamepadInfo makes SDL report the real pad's name / VID / PID for
  its virtual pad), else one real pad per virtual pad. `PSPRECOMP_STEAM_REAL_PADS=keep` uses the real pads too, `=hide` ignores every real pad while a
  virtual one exists. SDL's own `SDL_GAMECONTROLLER_IGNORE_DEVICES` / `_EXCEPT` (Steam sets the first in its games' environment) work as usual and are logged.
- **Button prompts follow the real pad behind Steam.** With `SteamVirtualGamepadInfo` SDL reports the real pad's type (PlayStation, Switch, Xbox) for the
  virtual pad and the prompts follow it; a virtual pad's buttons always sit like an Xbox pad's (A south), so a Switch pad behind Steam is not label-swapped
  (SDL's `SDL_GAMECONTROLLER_USE_BUTTON_LABELS` only applies to real Nintendo pads). On a Deck without that file (`SteamDeck=1`) the prompts are the Deck's
  (A B X Y, L1 / R1). Buttons shown follow the controller's layout (Controller Layout), see settings-menu.md, Button Prompts.
- The **Steam Deck** works as before: Game Mode (Steam Input virtual pad, or the real pad when Steam Input is off for the shortcut) and Desktop Mode
  (the Deck's own pad directly).

### What to set in Steam (user / installer)

1. Add the game to Steam as a shortcut ("Add to Steam" in the setup app, `tools/steam_shortcut.py`, or Steam > Add a Non-Steam Game); start it from Steam
   (Big Picture / Game Mode) so Steam Input is active for it.
2. Game > Properties > **Controller** > keep **Steam Input: Use default settings** (on) and pick the **Gamepad** template (the plain Xbox-style one,
   "Gamepad" under Templates; the Deck's default "Gamepad with Mouse Trackpad" also works, the trackpads are just not used). Do not use a keyboard / mouse
   template: the game wants a gamepad; the on-screen keyboard and mouse are handled by the game itself.
3. Back buttons (Deck L4 / R4 / L5 / R5, Ally macro buttons): the virtual pad is an Xbox pad without paddles, so map them in Steam Input to an Xbox
   button (for example L4 -> LT, R4 -> RT or R3) and then assign it to what you want in Controls > Controller Layout (the layout screen sees the virtual
   pad as one controller). Gyro and touch menus can stay off.
4. To bypass Steam Input (a pad Steam does not know, a wrong template, a quick test): Properties > Controller > **Disable Steam Input**. The game then
   sees the real pad (logged with its real name, GUID and mapping) and the layout screen works on it. Running the game outside Steam (Desktop Mode, a
   terminal) always uses the real pads.
5. The settings menu opens with the **Guide / Steam-button chord** only when the pad has one: use L3 + R3, or Esc / F1 on a keyboard, or the touch screen's
   menu button. On a Deck the Steam button belongs to Steam; use L3 + R3 (or the keyboard shortcut Steam + X for Steam's on-screen keyboard when the game asks
   for a name).

Not done: a shipped Steam Input template file (Steam stores them in its own cloud / config format and a hand-written one is not testable without a
Steam account on the Deck); the steps above give the same result.

## Test tools

- `tools/fake_pad.py PROFILE`: a uinput fake pad (xbox 045e:028e, ally 0b05:1abe, ally-x 0b05:1b4c, steam-virtual 28de:11ff, deck 28de:1205, ps5, generic
  = an unknown joystick). Needs /dev/uinput access (group `input`).
- `tools/controller_test.py ident|flow|steam|remap|remapkeys|all`: boots the game headless (fast start, `BT_GPU=1` when there is no display) with the fake
  pads and checks the log (identity lines, button -> PSP mask, Steam duplicates, remap capture / swap / timeout / save / in-game effect); screenshots of the
  remap pages go to the `--out` folder. The game only opens the fake pads (`SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT` = their VID:PID).
- `PSPRECOMP_TEST_OPEN_PAGE=padmap|keys|net|netspec|netpro[:<s>]` opens that page by itself (net* = Settings > Network), `PSPRECOMP_TEST_SDL_EVENTS=<file>` pushes keyboard / mouse events
  (`<ms> key <SDL key name, spaces as _> down|up [<the key's place: its name on a US keyboard>]`, `<ms> mouse <x> <y> down|up|move`) for headless runs (the
  offscreen video driver has none of its own); `1000 key & down 1` is the first key of a French number row.

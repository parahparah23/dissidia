# Frame rates above 30 (60, 90, 120 ... 240 fps)

## Using it

- **Settings menu** (all pages and rows: [settings-menu.md](settings-menu.md)): Esc or F1 on a keyboard, Guide or L3 + R3
  (both stick buttons) on a pad, or the Settings row in the title screen, start menu and battle pause menu. The game
  pauses while it is open. **Frame Rate** is any multiple of 30 up to 240; until the player sets one it follows the
  display's refresh rate (docs/GRAPHICS.md "Quality presets"), with Vertical Sync on. Menus have their own cap, battles run at the
  chosen rate. A rate the device cannot reach does not slow a fight while it draws at least 30 (30 Hz logic paces
  gameplay by the clock); with `PSPRECOMP_LOGIC30=0` the fight slows down. **FPS Counter** shows a small frames-per-second number in the top-right corner (saved as `fps_counter`,
  `PSPRECOMP_FPS_COUNTER=1` turns it on without the menu). With Frame Generation picked (Fill, 2x, 3x, 4x) it shows two numbers,
  as `113 (56)`: pictures shown on the screen a second, and in brackets the game's own among them. Pictures of frame replay count
  as the game's own, so the two are equal while nothing is generated (replay is enough, or the generator has stepped back).
  Where frame generation cannot run (split screen, not installed, failed for the session) the counter is the plain one.
- **Debug page**: L / R (shoulder buttons), or Q / E / Tab on a keyboard, switches between System and Debug:
  - Performance Overlay: for debugging. Frames per second, average and worst frame time over the last half second,
    presents per second (a gap to the fps means the presenter runs without new game frames), render scale and process
    release version and graphics API (OpenGL, or Vulkan with its API version, device and driver), system info (CPU model, system and game CPU load, GPU model, GPU load and VRAM where the driver exposes them
    (amdgpu sysfs, NVIDIA / ATI GL extensions), GL driver version, game and system RAM; "n/a" where unavailable),
    top-left, with a frame-time graph under it (last 120 frames, green up to 16.7 ms, yellow up to
    33.3 ms, red above).
    Saved (`perf_overlay`); `PSPRECOMP_PERF_HUD=1` turns it on without the menu.
  - FX Shaders: bypasses the `mods/fx_shaders` overrides live ("Not loaded" when none were loaded at start).
    This session only.
  - GPU Sync: the `--ge-sync` modes live (Off, Every batch = 1, Every list = 2, Every frame = 3, Flush only = flush).
    This session only.
  - Vertex Upload: Map / Sub (`PSPRECOMP_GE_RING`). Saved (`ge_ring`) and applied at the next start.
  The last three exist for the Steam Deck flicker hunt: flip them mid-battle instead of relaunching per test.
- **On-screen keyboard** (naming the player at the first start): a key grid in the save dialog's style. Pad: d-pad
  moves, Cross types the key, Circle deletes, Triangle = space, Square = upper / lower case, Start = done. A real
  keyboard types directly (Enter = done, Backspace deletes). On a Steam Deck, Steam's own keyboard opens with it
  (its Enter key finishes the name); `PSPRECOMP_STEAM_KEYBOARD=0` keeps it closed, `=1` forces it elsewhere. Look
  for `[OSK]` lines in the log if it doesn't appear. `PSPRECOMP_OSK_TEXT=<name>` or `PSPRECOMP_OSK_AUTO=1`
  skips it (headless runs), as before.
- **Load trace**: the last 32 PACKAGE.BIN reads (time, offset, size, index crc, and the mod file when one was
  served) are printed as `[LOAD]` lines when the game quits, so a load that never finishes can be traced by quitting
  from the menu. A mod file shorter than what the game asked for is logged as it happens. `PSPRECOMP_LOAD_TRACE=0`
  turns it off.
- Changes apply at once and are saved to `<workdir>/settings.ini`. On the next start the saved values win over
  `run.sh` / `play.sh` flags. Delete a line (or the file) to go back to the flags.
- Without the menu: `run.sh <workdir> --fps 60` (`PSPRECOMP_FPS=60`).
- `PSPRECOMP_FPS_LOG=1` logs the logic rate, dt, the global step and how often
  body poses change from one frame to the next (about 100% = animation runs at 60, about 50% = it steps at 30)
  every 5 s, and each 30/60 switch.
  `PSPRECOMP_FPS_SCOPE=all` also runs menus at 60 (they then run fast; for testing only).
  `PSPRECOMP_SETTINGS_MENU=0` disables the menu, `PSPRECOMP_SETTINGS=<file>` moves the settings file.

## Unlocked frame rate

**Frame Rate -> Unlocked** (last choice after 240; saved as `fps=1000`, `PSPRECOMP_FPS=1000`) draws the battle as often as the
device manages. What it does, in `runtime/framerate.cpp` (`kUnlocked`) and `psp_display_set_unlocked` (`runtime/src/hle/psp_hle_display.cpp`):

- With Vulkan the pictures come from the [frame replay](#frame-replay-vulkan-on-by-default-psprecomp_replay0-turns-it-off): one per
  refresh with vertical sync on, up to `PSPRECOMP_UNLOCK_MAX` a second with it off. The rest of this list is the way without it (OpenGL,
  online, screen effects on).
- Only in the fight itself (30 Hz logic running, paced by the real-time clock). The vblank wait then does not sleep to the next
  boundary; the only floor is `PSPRECOMP_UNLOCK_MAX` frames per second (default 1000) so a trivial frame does not spin a core.
  Gameplay stays at 30 Hz by the clock and the frames between are interpolated by the clock's phase (the 30 Hz pacing uses the
  measured frame time instead of `1000 / rate`), so battle speed is the same as at 60 fps.
- **Vertical sync is the user's own setting**: on = the swap waits for the display, so "unlocked" gives the refresh rate with no
  frame cap of ours (VRR displays: as fast as they go); off = as fast as possible (tearing). On a phone, turn Vertical Sync on to
  save battery. **VRR** (third choice, `vsync=2`) is On with a cap a little under the display's rate
  (`psp_vrr_cap_for`, `runtime/include/psp_present_sync.h`): at the display's own maximum VRR stops working and frames queue up,
  which adds delay. The cap follows the display the window is on and acts on Unlocked and on frame caps above it (a 180 to 240 cap on a 175 Hz display). On Windows it needs the window at the screen's real size: `main.cpp` declares display scaling support (`SDL_WINDOWS_DPI_AWARENESS`). It only works in fullscreen: in a window the screen keeps its own rate.
  Until the player chooses, the setting is automatic: VRR while the window is fullscreen on a display whose EDID reports it (`psp_edid.h`: a FreeSync
  or HDMI Forum VRR block, or a range of 100 Hz and up at least 2:1 wide), else On. The EDID says what the screen can do, not whether VRR is switched on
  in the system; when it is off, VRR acts like On with the cap. Android is asked for the highest display refresh rate (as with 240).
- Menus, movies, loading, the pre-fight screens and everything outside the fight keep the normal pacing (menus 30), as does a
  fight with 30 Hz logic off or a test pacing by frame count: there Unlocked is plain 240 fps.
- Online: an Unlocked player advertises 240 (like a 240 fps player): everyone above 30 keeps their own rate with 30 Hz logic, the
  lock-step battle runs at 30 Hz for all; if anybody is at 30 (or `PSPRECOMP_NET_SAME_FPS=1`) the group rate wins and Unlocked
  just runs at that rate.
- `PSPRECOMP_UNLOCK=0`: Unlocked acts as 240 fps.

## Late frames in a fight

In a running fight whose 30 Hz logic is paced by the clock (play; not at the 30 fps cap) a frame that missed its vblank goes
out at once instead of waiting for the next one (`PSPRECOMP_VBLANK_LATE`, `../../../docs/ENV_FLAGS.md`; `0` = off), when:

| Vblank rate (Battle Frame Cap) | Frame generation | A late frame goes at once |
|---|---|---|
| 60 Hz or less | not generating | never |
| any | generating | any late frame |
| above 60 Hz | not generating, the game reaches its target | if under half a period late |
| above 60 Hz | not generating, 4 or more of the last 64 frames over half a period late | any late frame |

Menus, the pause menu, the intro, the victory screen and fights that are not clock-paced keep waiting unless the frame was under
half a period late (above 60 Hz or with frames generated): there the wait paces the game, and online time sync with it.

Why the conditions: every frame let through at once puts one more picture into a vertical sync (FIFO) queue, and the queue does
not drain while the game holds its target, which costs a refresh of delay and, on a 60 Hz Windows laptop, turned the pacing
uneven (3 of 5 runs, about 400 short and long intervals in 30 s; none with the rule off). Other programs cap the queue instead
(DXVK and DXGI a maximum frame latency, by present wait); the game has no such cap. Above 60 Hz the half period rule, which is
older, adds little to the queue, and a game that holds its target keeps that rule: only frames more than half a period late,
which the rule would sleep through, count towards "not reaching the target". Counting every late frame latched: after one
hitch a game at 95 to 98 % load ran off the grid, each following frame was late, and letting them through kept it so
(simulated in `test_fg_logic`, 120 Hz, a hitch every 600 frames: 0.91 to 0.94 pictures waiting on average at 95 to 98 % load with any late
frame let through, 0.00 with the rule; from a load of 1.1 frame periods up the rule gives the same frame rate).

On a Steam Deck the wait let the CPU clock fall (about 2.0 instead of 3.1 GHz or more): a heavy fight at 90 fps drew 62 real
frames instead of 88. The price, in such a fight: the chip draws about 16 W instead of 8 W and runs at 76 C instead of 62 C, so
the battery lasts clearly less (estimate from the chip power, not measured: about 2.5 h instead of 3.5 h on an OLED). A lower
Battle Frame Cap or `PSPRECOMP_VBLANK_LATE=0` gives the old behaviour back. Fights that already reach the cap are not affected.

With the "does not reach its target" condition (Steam Deck OLED, 3 runs each, the same fight at render scale 1, dynamic
resolution off, target 90, frame generation Off): 87.0 real fps with the condition, 87.7 with every late frame let through
in a fight, 77.4 with the half period rule alone (`PSPRECOMP_VBLANK_LATE=0.5`; 74 to 82) and 46.2 with
`PSPRECOMP_VBLANK_LATE=0`. The condition switched off and on again 16 to 33 times in 40 s and cost under 1 %.

On a Retroid Pocket 6 (4 runs of 10 minutes, 2v2, on the charger) the rule took the two pairs from 67.0 and 62.0 fps to 69.7 and
68.6 fps, and the 95th percentile frame time from 24.6-25.0 ms to 21.8-22.5 ms, so it stays on there too. Battery draw was not
measured.

## Frame generation

Battles can show extra frames made between the real ones. **Settings > Display > Frame Generation** (row details:
[settings-menu.md](settings-menu.md)); default Off.

### What it does

| Mode | Real frames | Shown |
|---|---|---|
| Fill to N fps (N = the Battle Frame Cap) | as many as the game manages | filled up to N. Starts after 0.5 s below 95 % of it, stops after 3 s back at 95 % of it or more |
| 2x / 3x / 4x | the cap divided by N, rounded up to a multiple of 30, at least 30 | at most the cap |

- The limit is the Battle Frame Cap (Unlocked: the display's refresh rate) and the refresh rate, except where the screen really tears
  (vertical sync off with the IMMEDIATE present mode). A multiple
  that does not fit under it becomes a smaller whole multiple when the limit is within 0.1 real frames of one; otherwise generated
  frames fill up to the limit (3x, cap 120, vsync on a 100 Hz screen: 60 real, 100 shown). A change has to hold for 30 real frames.
  With room for no generated frames at all (2x at a cap of 30), frames go out as with Off: no added delay, nothing sent to
  the generator.
- A fixed multiple lowers the game's frame rate for the whole fight, pause menu and EX Bursts included.
- Only the 3D scene is generated. The HUD, damage numbers and floating texts are drawn over every frame from the newest real one.
- The team HUD the game module draws itself (overhead HP bars, side panels, lock-on eye, target lines, mini map; `menu_layer.cpp`) is laid over each
  picture as it is presented, so the generator never gets it. What hangs on a fighter (bars, target lines, target ring) is moved to the moment
  that picture shows, between the two real frames (`GeLayerPose`, `ge_draw_set_layer_pose`; `fg_check.py run --cases layer`, opt-out
  `PSPRECOMP_FG_LAYER_POSE_OLD=1`). In about 2 % of Fill's pictures a bar's content (not its place) is one real frame old.
  The game's blue pointer to a target off the screen is a 3D effect among the scene's (mesh of 84 vertices + its trail). Its draws are held back and
  drawn right after the HUD split, with the scene's depth (`ge_draw_pointer_hold` / `_release`), so the generator never gets it and it is as sharp as the
  HUD. Opt-out `PSPRECOMP_FG_POINTER_OLD=1`, check `fg_check.py run --cases pointer`.
- Generated frames appear only in a running fight: not in the pause menu, the settings menu, an EX Burst, a summon cut-in, the intro,
  the victory and result screens, movies, the world map or any menu.
- A camera cut, a rollback re-simulation or a frame whose HUD cannot be laid over another scene (subtract or multiply blending, a draw
  that reads the screen) shows real frames only.
- **Frame replay comes first.** Replay and generation never run at once (the gate, `psp_fg.cpp`). While the [frame replay](#frame-replay-vulkan-on-by-default-psprecomp_replay0-turns-it-off)
  reaches the number, it shows the pictures and nothing is generated, with 2x to 4x as with Fill: the table above holds only once the
  generator has taken over.
  - To the generator: replay shows less than 95 % of the number for 0.5 s (also: its scene is too heavy to record, `[TAKE] no frame
    replay`). Every frame is then drawn from its display list, which the scene and HUD split needs.
  - Back to replay only if the graphics card was the limit then (replay kept it over 80 % busy) and a drawn frame's GPU time now says
    that replay would take 80 % of it or less, for 3 s in a row. If the generator is needed again within 10 s of such a return, it
    stays (something besides the card limits replay). A processor too slow for replay shows as an idle card: the generator then stays until a new fight or mode pick,
    but for one more try with replay after 30 s (a short stretch of hitches looks the same); needed again within 10 s of that, it stays
    for good. It also stays without GPU timestamps. While it has decided to stay, the two-minute measuring pause is skipped. Also back when generation is stepped back, a rate without it is measured ("without
    generation" now means with replay) or the generator cannot run (its program or Lossless Scaling missing, a size it refused); with
    such a generator replay is never left, and Dynamic Resolution aims for the full number. Otherwise it aims for the real frames'
    share from a fight's first moment to its end (bursts and the pause menu included), and for the full number outside fights.
  - The host is started and opened while replay still shows, so a change needs no wait for it. The one real frame replay has recorded
    and not yet shown when the generator takes over is dropped.
    Going back, nothing is generated while replay starts (up to 1 s): the generator's own GPU submits would end its recordings.
  - While the generator can take over or runs, replay's own comparison against drawing (GRAPHICS.md "Frame replay") is off: the choice
    is replay or the generator, and the back-off's "Off" rate is replay's. Where it cannot (split screen, stepped back, off for the
    session, its program or Lossless Scaling missing, a size it refused) the comparison works as with Off, and it starts afresh each time.
    A back-off retry waits for a running comparison, and the generator then has to beat the better of replay and plain drawing
    (the rate the last comparison measured; the step-back line names which).
  - A new fight starts where the last one ended, if the generator was running and the mode, window size, Internal Resolution and
    target are the same: it starts with the generator, without the 5.5 s of replay first. Back by GPU time, or by one more try with
    replay 30 s after the settle time (in each such fight, also where the card was the limit); nothing is judged in the first 5 s.
    The rate without generation from the last fight is kept, but is measured again before it can step back. The first fight, one after
    a change of those values, and one after the generator stayed without GPU timestamps start with replay.
  - Each change is a `[FG] gate:` line with its reason and number. Where there is no replay (OpenGL, `PSPRECOMP_REPLAY=0`, the debug
    camera) the modes work as before.
  - `PSPRECOMP_FG_TEST_GATE`: `=1` the generator takes over at once and stays, without the back-off (picture-counting tests); `=2` the same with the back-off (rate tests); `=<ms>` it changes that often, without the back-off.
- Split screen: real frames only, whatever the mode (one window holds several views; replay stays on there).
- Guest memory is never written, so rollback and netplay state do not change.
- **Delay:** interpolation needs the next real frame, so real frames are held while it generates: for the host's time + 1 ms and
  the even steps after it (about 12 ms at 60 real fps with 2x and a 3 ms host; never more than about one real frame unless the host
  is slower than that). The host's time is the longest of the last 256 real frames but three, seen when the render thread looks.
  On a full GPU the game's own picture is done well after it was handed over, with Off too; the lead may be longer by that
  (measured each batch, smoothed, at most 40 ms, forgotten with another mode, engine or target). The `[FG]` line's "added
  delay" is counted against Off: from when the GPU finishes the real frame, not from when the game handed it over.
  It is approximate: measured while the generator loads the GPU too, with the measured extra capped at 40 ms.
  **The true cost against Off at the same target is much larger than the logged figure:** about +35 to +50 ms from button to
  screen for 2x at 120, because 60 real frames replace 120 (the log says about 10). The log counts only how long a real frame
  is held; it leaves out that the game runs fewer real frames, so a press waits longer to be read and each step to the screen
  takes longer. Button-to-screen delay: table below. The render thread does not wait for a generated frame.
  Where the first generated frame's time is more than 4 ms short of the host's, the schedule moves out 1 ms a real frame
  instead of 0.1, and generation is not judged meanwhile (at most 3 s of it until the next judgement).
  A generated frame the host has not finished half a gap past its due time is left out (counted as dropped in the `[FG]` log line).
- **Memory:** besides the host's own, two HUD layers per drawn target, two more (copies held for the generated frames,
  at the host's size) while generating, and up to 14 window-sized images waiting for their time
  (made only as deep as the queue gets, and freed 5 s after it was last that deep: 3 or 4 at 2x, 10 to 13 at 4x on a 240 Hz
  screen). One image is about 14 MiB at 2560 x 1440 and 32 MiB at 4K, with HDR 28 and 63: all 14 slots are 443 MiB at 4K, 886 with HDR.

### Frame Gen Mode

**Settings > Display > Frame Gen Mode**: Quality, Balanced (default, what the game did before the setting) or Performance. It
applies at once: the generator's context is closed and opened again, real frames go on meanwhile. The values (`fg_tune`,
`psp_fg_logic.h`), as flow scale (size of the motion analysis, 1.0 = the picture's) and MAKO's motion search interval (one real-frame
pair in N):

| Engine | Quality | Balanced | Performance |
|---|---|---|---|
| MAKO FG, Linux (V1.34) | 0.8, every pair | 0.8, 1 in 2 | 0.6, 1 in 3 |
| MAKO FG, Windows (V1.24) | as Balanced | 0.8 | 0.6, narrower motion search |
| LSFG | 0.8 | 0.5 | 270 / picture height, within 0.25 to 0.5 |

LSFG has no modes of its own, so only the flow scale moves. Below about 270 analysis lines its picture falls apart (and it refuses
under about 128), so Performance gives a small picture a larger share: at 960 x 544 it is all but Balanced. A value an engine
refuses at a picture size, or whose host dies before the first generated frame, is replaced by Balanced's there, with a `[FG]` line
in the log. Our helpers speak protocol 4, so one left from an older install is refused with a message rather than ignoring the mode.

Measured on 25 Dec, RX 7900 GRE, Linux: GPU ms per generated frame (from handing over a real frame to the generated one,
back to back; median of 3 runs) and PSNR in dB, over the moving pixels, of 53 generated frames against the true middle frame (a
60 fps fight, scene only, three bursts). Blending the two real frames gives 18.8 (1080p) and 19.9 (1440p). The V1.24 rows are our
Windows helper's code and model built for Linux.

| Engine, value | 1905 x 1080: ms / dB | 2541 x 1439: ms / dB |
|---|---|---|
| LSFG 1.0 | 3.76 / 23.05 | 5.04 / 22.52 |
| LSFG 0.8 (Quality) | 3.07 / 22.98 | 4.04 / 22.35 |
| LSFG 0.6 | 2.62 / 22.59 | 3.13 / 22.17 |
| LSFG 0.5 (Balanced) | 2.43 / 22.30 | 2.82 / 22.04 |
| LSFG 0.35 | 2.13 / 21.84 | 2.32 / 21.71 |
| LSFG 0.25 (Performance) | 2.11 / 21.33 | 2.23 / 21.44 |
| MAKO V1.34 0.8, every pair (Quality) | 0.70 / 23.14 | 0.92 / 22.69 |
| MAKO V1.34 0.8, 1 in 2 (Balanced) | 0.56 / 22.85 | 0.73 / 22.29 |
| MAKO V1.34 0.6, 1 in 3 (Performance) | 0.56 / 22.82 | 0.75 / 22.37 |
| MAKO V1.34 0.8, 1 in 4 | 0.46 / 21.31 | 0.60 / 21.03 |
| MAKO V1.34 0.25 or 1.0, 1 in 2 | 0.51 to 0.54 / 22.65 to 22.79 | 0.78 to 0.87 / 22.29 to 22.31 |
| V1.24 0.8 (Balanced) | 0.61 / 22.54 | 0.86 / 22.32 |
| V1.24 0.6, narrower search (Performance) | 0.50 / 22.58 | 0.65 / 22.30 |
| V1.24 1.0 | 0.85 / 22.44 | 1.62 / 22.19 |

- Differences under about 20 % between MAKO's values are noise: its flow rows vary that much without a trend.
- **MAKO FG on Linux: no gain from Performance on this card.** It is within the noise of Balanced; the flow scale does not change the
  time either. The one value that is cheaper (1 in 4, MAKO's Extra Performance, about 18 %) tears characters apart, so it is not
  offered. Quality costs about a quarter more for +0.3 to +0.4 dB.
- LSFG Performance costs 13 to 21 % less than Balanced and leaves more ghost images around legs and swords; Quality costs 26 to
  43 % more.
- No Ultra Performance: no value is a quarter cheaper than Performance with an acceptable picture.
- Not used from MAKO: its own lowering of the flow scale above 1440p (it would change Balanced) and its LSFG 3.1 Performance model
  (our LSFG engine runs LSFG 4).
- Fast attacks smear the sword in every mode and engine.

Steam Deck OLED, 25 Dec, commit 7ed86c56: 2x with target 90, the mode switched while the game ran, 2 runs of 2 rounds of 20 s
per cell. Real / shown fps and lead (ms) are medians over the 5 s log lines in which pictures were generated, so they leave out
the time generation was stepped back; step backs are counted over all the time.

| Engine, Internal Resolution | Mode | Flow scale | Real / shown | Lead ms | Step backs |
|---|---|---|---|---|---|
| MAKO 2x | Performance | 0.6 | 59 / 90 | 18 | 0 |
| MAKO 2x | Balanced | 0.8 | 60 / 90 | 18 | 0 |
| MAKO 2x | Quality | 0.8 | 59 / 90 | 18 | 0 |
| MAKO 3x | Performance | 0.6 | 54 / 74 | 24 | 0 |
| MAKO 3x | Balanced | 0.8 | 54 / 70 | 29 | 2 |
| MAKO 3x | Quality | 0.8 | 53 / 69 | 30 | 2 |
| LSFG 2x | Performance | 0.5 | 60 / 89 | 20 | 0 |
| LSFG 2x | Balanced | 0.5 | 60 / 89 | 20 | 1 |
| LSFG 2x | Quality | 0.8 | 65 / 83 | 22 | 3 |
| LSFG 3x | Performance | 0.37 | 51 / 62 | 28 | 2 |
| LSFG 3x | Balanced | 0.5 | 50 / 60 | 30 | 3 |
| LSFG 3x | Quality | 0.8 | 42 / 51 | 29 | 4 |

On the Deck, Performance keeps generation on in heavy scenes, while LSFG with Quality does not hold.

### Button-to-screen delay

`tools/fg_delay.py`: from a key press (jump) to the present of the first frame that shows it, MAKO FG, Linux, Radeon RX 7900 GRE,
headless gamescope at 240 Hz, vertical sync off, 960x544 window; display scan-out not included. 96 presses per setting (95
answered for 3x at 120) over 8 game starts (9 for Off at 60). The figures were recomputed from the saved press curves at the
0.15 % margin; the run itself used 0.10 %, so its own log (`delay2.out`) differs. The interval is a 95 % bootstrap over starts and presses.

| Setting | Real / shown fps | Median ms [interval] | p95 ms | Against Off at the same target |
|---|---|---|---|---|
| Off at 60 | 60 / 60 | 147 [142, 151] | 167 | |
| Off at 120 | 120 / 120 | 110 [106, 114] | 126 | |
| Off at 240 | 240 / 240 | 108 [98, 157] | 174 | |
| Off at 120, game slowed | 77 / 77 | 127 [119, 130] | 146 | |
| 2x at 60 | 30 / 60 | 200 [191, 249] | 262 | +53 [+44, +103] |
| 2x at 120 | 60 / 120 | 161 [153, 194] | 216 | +51 [+41, +83] |
| 3x at 120 | 60 / 120 | 153 [145, 166] | 215 | +43 [+32, +57] |
| 4x at 240 | 60 / 240 | 145 [138, 155] | 213 | +37 [-13, +55] |
| Fill at 120, game slowed | 76 / 120 | 139 [129, 185] | 213 | +12 [+2, +58] |

Most of what 2x, 3x and 4x add is the lower real frame rate they ask of the game. Against Off at 60, which has the same real
rate: 2x at 120 is +14 ms [+4, +46], 3x at 120 +6 ms [-4, +19], 4x at 240 -2 ms [-10, +10].

In some game starts the camera leaves the jumping fighter mostly outside the part of the window the tool reads, and the jump is
seen about 60 ms late (with Off as with a mode: 3 of 8 starts at Off 240 and at 2x at 60). This is the measurement, not the game:
the picture starts to change at the same time in those starts. It widens the intervals upward. The detection threshold was
chosen on this run; with 0.001 to 0.003 of the picture instead of 0.0015 the differences at the same target stay within +37 to
+56 ms for 2x, 3x and 4x and +12 to +15 ms for Fill.

A second run of 25 Dec (same card, 160 presses per setting over 8 game starts, commit 7ed86c56, threshold 1 % / 3 % of the
picture) gave +34 [+1, +41] / +37 [+17, +57] ms for 2x at 120 against Off at 120, and +51 [+35, +96] / +41 [+24, +69] ms for 2x
at 60. The build before the pacing rework, run in turn with it, gave the same within the intervals.

### Platforms and engines

| Engine | Linux x86_64 | Windows x86_64 (10 or newer) | Android (ARM64, see below) |
|---|---|---|---|
| MAKO FG (default) | the author's `mako-fg-host`, V1.34, downloaded (24 MB) | our `psprecomp-fg-mako` helper (Bloodframe's runtime) with the V1.24 model, downloaded (about 100 KB) | as on Windows |
| LSFG (only with your own Lossless Scaling 3.3 or newer) | our `psprecomp-fg-lsfg` helper (LSFG4-VK) | the same | the same, with a picked `Lossless.dll` |

- On Windows MAKO FG is an older model with another motion search, so the picture differs from Linux: see the next section.
- Vulkan only, with a driver that shares memory and timeline semaphores between programs (on Android sync fds do where it cannot
  export a timeline semaphore); our two helpers need a Vulkan 1.2 device.
  Picking a mode on OpenGL switches the renderer (restart).
- MAKO FG on Linux also needs what the author's host needs: glibc 2.35 or newer and Vulkan 1.1 with `VK_KHR_push_descriptor`. The game
  does not check either beforehand. If a host does not start, it is tried three times, 2 s apart, then a toast and the Result row say
  "MAKO FG could not start: ... so it is off." with the reason and what to do (system too old, the program did not run, another version,
  the graphics card, or a program that comes with the game is missing: install again); a host that ran and was lost three times within
  60 s gives "... stopped". Picking a mode again makes three new attempts; the next run tries again by itself. A damaged model file, or
  the downloaded Linux host gone (security software may remove it), turns it off at once, and picking a mode downloads the
  files again (not over a `PSPRECOMP_MAKO_FG_DIR` folder, which is yours). The reason is in the log (`[FG] start failed:`,
  `[FG] off for this session:`). Not tried on a real old system. A host that starts and then refuses the card for the missing
  extension may show "Size WxH not supported: ..." instead.
- **Minimised window:** nothing is presented and nothing generated; no swapchain is rebuilt (Windows reports the full size over a
  surface of none, and every present rebuilt it, with or without frame generation). Restoring carries on with no step back.
  With Unlocked the game then runs at no more than 250 fps. Android keeps its own path for a lost surface.
- **Not supported:** OpenGL, macOS, Linux on ARM (the row is not listed on the last two).
- **HDR output:** highlights (brighter than paper white) are a separate layer that is not interpolated. A generated frame carries the
  highlights of the real frame after it, so they step at the real rate, half a generated frame early at 2x. Checked at 2x with MAKO
  and LSFG on the HDR path (`PSPRECOMP_VK_TEST_HDR=1`, scRGB on an SDR swapchain, Linux, Radeon RX 7900 GRE), about 100 generated
  frames each: no highlight flickered or doubled, the HUD stayed as in the real frame but for at most 53 of about 40000 unchanging
  pixels, and switching HDR off and on with 2x picked kept generating.
- **Not tested:** frame generation on a real HDR screen; HDR highlights with Fill, 3x or 4x; the reaction to a really
  loaded lsfg-vk layer; MAKO FG on a real old glibc; a real 59.94 Hz screen; on Windows, finding `Lossless.dll` through Steam
  (the DLL was copied by hand).
- **Tested on Windows** (a laptop with an RTX 3070, check package of commit `83d1d0b0`, one run each): the Settings row, MAKO FG's
  download inside the game and again after its files were deleted, MAKO FG 2x in a battle (60 real, 120 shown, none dropped or
  late), a missing MAKO helper (three tries, then off with the reason; the battle ran on). LSFG: 2x (60 real, 120 shown, about
  17 ms added delay), Fill with the game slowed (real 60.3, shown 119.7, delay 18.5 ms), a killed helper (generating again), and
  `Lossless.dll` removed at start or in a battle (the reason shown; the battle ran on). On the panel at 165 and 60 Hz, MAKO FG 2x
  showed 60 presents a second from 30 real ones; no visible-window run of LSFG or of Fill.
- **On a Steam Deck** (OLED, 90 Hz): generated frames keep the HUD of their real frame, a killed host is restarted within about a
  second, and a 10 minute fight stays level. Measured on 25 Dec (commit 7ed86c56, target 90, dynamic resolution off, 3 runs
  each, a 3v3 retail fight):
  - Internal Resolution 3x (the GPU alone makes about 40-55 real frames): generation runs, below the target. The first
    generated frames that arrive in time take 1.6 to 3.8 s after generation starts (one run 8 s), and a generated frame is
    due about 26 to 33 ms after the GPU has finished its real frame. It is stepped back where it does not pay: LSFG in 5 of 6
    runs, MAKO in 2 of 6. Use Frame Gen Mode Performance there (table above).
  - Load rising inside a fight (1x to 3x): the first generated frame is shown after 0.75 s to 2.8 s, no step back in 6 runs.
  - A few short stalls of the generator inside one 3 s judging window can switch generation off for 30 to 60 s (seen with
    LSFG, its host stopped for 0.4 s three times).
- **MAKO Renderer (Decky plugin, 3.1.0)** can run on top of the game through its launcher (builds from before the Vulkan loader fix
  crash at start). It gets only the finished picture, so it blends the HUD along with the scene.

The download (`runtime/src/psp_fg_install.cpp`) is pinned by revision and SHA-256 and goes from the author's Hugging Face repository to
`~/.local/share/psprecomp/mako-fg/1.34` (`$XDG_DATA_HOME`), Windows `%LOCALAPPDATA%\psprecomp\mako-fg\1.24`; `PSPRECOMP_MAKO_FG_DIR`
names another folder. MAKO FG by Eugenio Segala is CC BY-NC 4.0 and none of it is part of a release. LSFG reads the `Lossless.dll` of
your Steam installation where it is; on Linux and Windows nothing from it is copied or written to disk. On Android the file picker makes a copy,
which the app keeps in its own storage; the player's file stays where it is. Only the shader set of the versions LSFG4-VK knows
is accepted, so an update of Lossless Scaling can make LSFG unavailable.

### The Windows MAKO picture

In the fastest motion V1.24 with our motion search tears: cracked sky, frayed limbs, now and then a character mostly lost.
Measured on 25 Dec (2x, 75 frame pairs from 544p, 1080p and 1440p captures, against the true middle frame, over the moving
pixels; mean / worst 10 %). These are other frames and another main measure than the Frame Gen Mode table's.

| 2x, 75 pairs | MS-SSIM | PSNR dB |
|---|---|---|
| Windows MAKO as shipped (V1.24, 0.8) | 0.833 / 0.443 | 22.20 / 15.49 |
| Plain blend of the two real frames | 0.683 / 0.265 | 19.02 / 14.56 |
| LSFG, flow 1.0 | 0.883 / 0.564 | 22.82 / 16.61 |
| MAKO V1.34 (Linux, Balanced) | 0.869 / 0.505 | 23.14 / 16.41 |

Tried and not kept, so it is not tried again:

- Blending only the cells whose neighbouring motion vectors disagree: damaged good pictures, and no variant beat doing nothing.
- Blending the whole frame when the vectors disagree over more than 70 % of it: fires on only 2 of the 75 pairs, no clear gain
  in the worst 10 %. Repeating a real frame instead of blending is worse on every measure.
- A higher off-screen penalty in the motion search: real frames got worse (38 worse, 15 better).

Ways out that are within reach: LSFG (needs the player's Lossless Scaling), or porting the Windows helper to V1.34, which does
better on these frames but tears some of the same ones.

### Android

Both engines, as separate programs in the APK (`lib/arm64-v8a/libpsprecomp-fg-{mako,lsfg}.so`, started from the native library
folder; a custom GPU driver is opened in them too). MAKO is the V1.24 model, downloaded into the app's storage; LSFG needs
`Lossless.dll` chosen with the "Lossless.dll" row; a copy of the picked file is kept in the app's storage (the player's file stays). Where the driver cannot export a timeline semaphore
(Turnip, Qualcomm) the game and the generator exchange sync fds. Not offered in a headset.

SELinux: shared pictures are dma-bufs, which Turnip takes from `/dev/dma_heap/system`. The game tries one small image first; where
that is refused the row says Frame Generation is not available and the game runs as with Off (`PSPRECOMP_TEST_FG_NO_SHARE=1` forces
it). Tested on a Retroid Pocket 6, whose SELinux is permissive: **no enforcing device has been tried**.

**Retroid Pocket 6, 28 Dec**, 3 vs 3, MAKO, Fill at cap 120. Without generation: 68-74 real frames.

| | Real | Shown | Added delay |
|---|---|---|---|
| Before | 29-33 | 64-119, uneven | |
| Now | 49-58 | 79-92 | 41-46 ms |

Three causes: the game asked the driver for the generator's answer about 300 times a list (25 ms instead of 9; now at most once a millisecond);
with more pictures missing than it can make, Fill kept a schedule it could not hold and dropped nearly all of them (now spaced evenly, `FgPace::push`);
the generator's work queued behind the game's (now a high-priority queue). A generated picture costs the chip about 2.9 ms at 1440x816, so a
smaller picture gains nothing. What limits it now: one batch at a time, about 25 ms from request to answer, so every other real frame gets one.
Android waits up to 28 ms for a picture (Linux and Windows: 12 ms) before it is dropped.

### How it is built

The generator is a separate program; the game talks to it over a local socket (Windows: a named pipe) and shares two source images,
up to three output images and a timeline semaphore (sync fds where the driver cannot export one) with it (`runtime/src/psp_fg_host.cpp`, `psp_fg_protocol.h`,
[VULKAN_PORT.md](../../../docs/VULKAN_PORT.md#frame-generation)). Per real frame the render thread (`psp_fg.cpp`) copies the picture as
it was before the game's UI draw task (`FUN_088D15BC`), sends it, asks `psp_fg_pace.cpp` which frames to show and when, lays the newest
HUD over each and queues them on the presenter thread. The HUD is kept as two layers (over black with coverage, and over white:
`ge_draw_composite` takes the darker), so that a composed picture equals the game's own also where additive draws saturated.
While generating, it first waits for the GPU to finish its own previous frame, so that the game is at most one frame ahead:
a full GPU otherwise has two queued and the generator's work waits behind both (measured on a Steam Deck: no generated frame
made it in time without this). This is a CPU wait for the game's own frame, never for a signal of the generator. Where the
generator's GPU work shares the game's queue engine (LSFG), the frame may sit behind that work, and the wait includes it.
It does not wait for the generated frames: it keeps the batch
(`FgPending`) and queues each one as soon as a look at the timeline finds it finished, looking every few draws, when idle
and at the next real frame (`psp_fg_poll`). One batch at a time, because the host shares one timeline. It still waits for
the host's short answer to each request (at most 100 ms per real frame). Generated presents do not use up one of the two
frames in flight. It works at the render target's size, never above the picture in the window and
never above 2560 x 1440 pixels in total. While it generates, the real frame and the HUD are drawn at that size too, so a 4K
window looks softer (accepted limit). Decisions that need no GPU are in `psp_fg_logic.h`.

### How it fails

Every failure leaves real frames on screen; the render thread never waits for a generated frame, and no more than 100 ms per real
frame for the generator's answers. The GPU never waits for the generator. A generator that stalls the GPU itself can make the
wait for the game's own previous frame take up to 200 ms a frame until the generator is given up.

| Event | What happens |
|---|---|
| Download fails | The mode goes back to Off; "Not installed: <reason>. Choose a mode to try again." on a Result row (and a toast). Details: `[FG] download:` in the log. Unverified files are never installed |
| Game quit during the download | Downloaded again at the next start; the old `.part-<pid>` folder is removed by a later start once nothing was written in it for an hour |
| Installed files changed or damaged | Fetched again at the next start with a mode on. One found during the game turns frame generation off, and picking a mode downloads it again. With `PSPRECOMP_MAKO_FG_DIR`, nothing there is replaced |
| No frame that can be generated from for 3 s of a fight (the HUD layer fails, an unknown blend, no HUD mark) | Real frames at the full rate (the 2x to 4x cap is lifted), tried again after 30 s, then 60 s, up to 5 min; `[FG] stepping back:` in the log |
| Generation does not pay (fewer pictures, or a much slower game, than without it) | Stepped back for 30 s, then longer. Sooner again when the scene is seen to be much heavier than before: the rate without generation must stay low for 3 s, so a cut, a hitch or shaders compiling do not count |
| Reply late | Real frames until it comes |
| Generator dies, or nothing for 2 s | Restarted after 2 s. The third loss within 60 s turns it off for the session, with a toast |
| Lossless Scaling missing, too old or unknown (LSFG) | Real frames; the reason on the Result row |
| lsfg-vk or MAKO Vulkan layer active (Linux) | Both are disabled at a start with a mode on. One loaded because the mode was Off at the start: picking a mode asks for a restart. One that loads anyway: nothing is generated and the Result row says to turn it off |
| Picture size the generator refuses | Real frames; said once on screen and on the Result row |
| Driver cannot share images | The row is greyed with the reason |

It can cost frames on a GPU that is already full. Measured with LSFG, offscreen, on a desktop RX 7900 GRE that the test's own GPU load
kept 88 to 99 % busy, with a test sleep (`PSPRECOMP_GE_SLOW=55:1`) bringing the game to about 16 fps, so not a purely GPU-limited
case: 2x gave 11 real fps and 11 to 15 shown against 14.6 to 16.1 with Off; Fill 13.7 to 14.7 real and 13 to 18 shown.

### Measured

`[FG]` lines: real / shown / generated per second. The 3440 x 1440 rows are from an early build on X11 with vertical sync on and no
other game on the card.

| Machine | Case | Result |
|---|---|---|
| Desktop, RX 7900 GRE, Linux, 3440 x 1440 at 175 Hz | 2x, cap 120 | 60 / 120 / 60, present interval sd 0.10 ms, 16.7 ms added |
| same | 4x, real 30 | 30 / 120 / 90, sd 0.09 ms, 33.3 ms added |
| Laptop, RTX 3070, Windows, 960 x 544, no window on a screen (ssh) | 2x | 60 / 120 / 60, 16.7 ms added; generator GPU time 1.56 ms median |
| same laptop, 1280 x 720 window on its screen | 2x, vsync on | 60 / 120 / 60, 16.7 ms added |

GPU time of the generator alone per real frame (ms), for 1 / 3 / 7 generated frames (the game asks for at most 3):

| GPU, engine | 1280 x 720 | 2560 x 1440 |
|---|---|---|
| GTX 1660 SUPER, MAKO FG V1.34 | 0.59 / 1.27 / 1.79 | 1.45 / 3.68 / 5.31 |
| RTX 3070 laptop, V1.24 helper | 1.22 / 1.74 / 3.17 | 2.24 / 4.82 / 7.37 |
| Radeon graphics of the same laptop, V1.24 helper | 3.21 / 4.44 / 7.14 | 7.15 / 11.91 / 23.04 |
| RX 7900 GRE, LSFG (flow 0.5) | 2.95 / 3.07 / 3.28 | 4.00 / 4.43 / 5.34 |

Memory over 10 minutes on the GTX 1660 SUPER stayed flat; the MAKO FG host used 221 MB of RAM and 43 MB of GPU memory.

### Testing

- Build with `-DPSPRECOMP_SHADER_SYNC=OFF` unless the shader list is what you are updating (on, the build reads shader caches from
  other devices).
- `ctest -R 'fg_|lossless_find|present_queue|settings_fg'`: no download and no engine needed. `fg_host` runs against a fake host; with
  `PSPRECOMP_MAKO_FG_DIR` set it also runs the real one. `PSPRECOMP_FG_HELPER=<helper> PSPRECOMP_FG_ARG=<model folder or
  Lossless.dll> test_fg_host real_host_midpoint` checks a helper.
- `tools/fg_check.py hud` checks that scene plus HUD equals the presented picture at every pixel; its `run` case `hudsame` that a
  generated frame carries its real frame's HUD byte for byte, and `2x` that no HUD is in the engine's output; `tools/fg_check.py run --work <dir> --mako <dir>
  --cases ...` plays fights and checks each rule above (its header lists the cases). Rate cases need a GPU that holds the rate: on a
  GTX 1660 SUPER with a virtual X display 2x at 960 x 544 does not reach 60 real fps. (28 Dec: 42-51, the same in builds before and after the sharp HUD.) On a machine without Xvfb run it in a hidden gamescope:
  `gamescope --backend headless -W 1280 -H 720 -r 240 --immediate-flips -- sh -c 'BT_DISPLAY=$DISPLAY SDL_VIDEODRIVER=x11 python3 fg_check.py run --cases 2x ...'` (RX 7900 GRE, 28 Dec: 60 / 120 / 60, PASS).

## In multiplayer

In an ad-hoc session ([multiplayer.md](multiplayer.md)) the game runs at the lowest rate any player asked for, so a
60 fps player and a 30 fps player both run at 30; the setting returns to normal when the session ends. Every player
shares the wanted rate in their beacons; `frame_end_hook` in `runtime/framerate.cpp` applies the cap. A toast (`ge_draw_toast`, top centre, 5 s) shows the agreed rate when it changes. With 30 Hz logic online (the usual case) each copy
keeps its own rate instead; what that means at 30 fps is under "30 Hz logic" below.

## Above 60 (90, 120 ... 240)

Any multiple of 30 up to 240 can be chosen (Frame Rate row, or `PSPRECOMP_FPS=120`). Above 60 the simulated vblank
clock itself runs at the chosen rate (`psp_display_set_vblank_hz`, the vblank count carries on without a jump), the
frame timer keeps interval 1 so each frame waits for one short vblank, and `frame_end_hook` writes
`dt = 60 / rate` ticks (0.667 at 90, 0.5 at 120) into the timer after the original frame end. Everything that was
scaled for 60 Hz uses the same factor (`interval / 2` became `ticks / 2`), and the effect components that step once per
update run one update in `rate / 30` with dt 2. **Not yet tested in play**: expect the unknown, such as integer
fades that truncate at a small dt. There is no vsync, so a rate above the monitor's refresh tears or drops frames.
In multiplayer the lowest rate any player asked for wins, whatever the values.

## 30 Hz logic (on by default; `PSPRECOMP_LOGIC30=0` or Debug > Developer options > Timing turns it off)

Above 30 fps the battle can run its gameplay at the PSP's 30 updates a second instead of `rate` updates with a smaller step: every
`rate / 30`-th frame is a gameplay frame (timer step 2); the frames between are drawn-only (step 0). Native high-rate play can never
match 30 fps exactly, because a keyed event at 30 fps acts for a whole 33 ms frame; with 30 Hz logic every move plays as at 30 fps
(docs/testing.md "30 Hz logic" for the parity results). With Vulkan, in a fight on one machine, the
[frame replay](#frame-replay-vulkan-on-by-default-psprecomp_replay0-turns-it-off) takes the place of the drawn-only frames.

- **Online the setting does not turn it off** (`logic30()`): a lock-step frame is a 30 Hz frame for the other player and the rollback. With it off on one copy or
  on both, a 1-on-1 at 60 fps went out of step (25 Dec). `PSPRECOMP_NET_LOGIC30_OLD=1` = the setting counts; check
  `rollback_suite.py run --only det_logic30_off,det_logic30_off_one`.
- **The frame rate decides whether a fight starts with it, not whether it keeps it.** A fight that starts at 30 runs without it (the frames are the same
  gameplay steps). Online, a fight that has it keeps it when the copy drops to 30 (a Frame Rate change, frame generation 2x / 3x / 4x capping the game): every frame is
  then a gameplay frame, shown unblended. Switching it off there ran one lock-step frame with a zero step on that copy only: a split. This also holds while the
  group cap reads 0 (a peer expired or reconnecting). Offline it is off at 30, as in a fight that starts there. `PSPRECOMP_NET_L30RATE_OLD=1` = off at 30. Checks `det_rate_flip` (the drop) and `det_cap_zero` (the
  cap at 0); the switch fails both, so it does not test the two apart.
- **At 30 with it on**, the clock-paced schedule is not read and the vertical syncs pace the fight, so the time sync moves their grid 3 ms later per
  gameplay frame (`psp_display_slip_ms`; checks `net_ts_lead_drop30`, `net_ts_lead_fg2`). It slept a whole 33 ms frame once that much was due before:
  with frame generation on, a late frame goes at once (up to half a sync late), and the loop was back on the grid a frame later, so 2x at a cap of 60
  stayed 3.5 to 4.6 frames ahead after 590 ms of slowing down. The grid moves the same way in a fight that starts at 30 without 30 Hz logic. A rollback leaves the frame timer's last-flip vcount (`*(0x089D69E0)+0x0C`) as it is (`LiveKeep`, rollback.cpp): it paces the real
  frame, and the undo restores every line changed since the target pass, the frame end's included. Put back, the next frame waited one vblank less, so at 30
  the copy gained 16.7 ms per rollback (no effect above 30 fps, where the interval is one vblank). `PSPRECOMP_ROLLBACK_LASTFLIP_OLD=1` = put back. Checks `rb_pace_kept` (every scenario) and `fps_not_fast`
  (`det_force7_30`).
- **A harmful lead** is more than 2.5 frames for 300 frames or longer (GGPO's time sync leaves leads under 3 frames alone and corrects at most every 240
  frames). Check `no_lasting_lead` in `net_ts_lead` (30 against 30 from the start), `net_ts_lead_drop30` and `det_rate_flip` (60 <-> 30, no hitch): the lead,
  logged every 60 frames (`PSPRECOMP_TEST_TS_LOG`); a lead that starts in a run's last 300 frames is not judged.
- **Pacing** (`l30_decide_next`): in play a gameplay frame is due every 33.3 ms of real time (the frame shown nearest to it runs the
  gameplay), and each frame is blended by the time actually passed since the last gameplay frame. Counting frames instead (every
  rate / 30-th frame, phases k/n) looked jittery on the RP6 at 120 fps while moving: it drops ~7 % of frames, and a late frame then
  showed the picture a quarter step on although more time had passed. Tests stay on frame counting (repeatable): parity runs, a test
  script, `PSPRECOMP_VCLOCK`, or `PSPRECOMP_L30_PACE=frames`; `=clock` forces real time. `PSPRECOMP_L30_PACE_LOG=<n>` logs decisions,
  `PSPRECOMP_L30_TIMING=1` frame times by position after the gameplay frame.
- **Task tree** (framerate.cpp `task_run_hook` on the runner FUN_0888245C): on drawn-only frames the battle scene list runs with the
  pause filter (flags mask/value 4/4 instead of 1/1), so the scene is still built and drawn, minus 11 tasks that change gameplay when
  run that way (the skip list in framerate.cpp; `PSPRECOMP_L30_KEEP` keeps them, for checks). While the game itself holds the fight (a
  summon cut-in) it runs that list with its own pause filter 2/2; a drawn-only frame then uses 6/6 (tasks that run while paused AND are
  drawn-safe) minus the same skip list, so the cut-in's own tasks (root FUN_08A22978) step once per 30 Hz frame as on the PSP. Before
  (12 Dec) they ran on every displayed frame and a summon cut-in ended a frame early above 30 fps (1v1 rollback split at 30 v 240,
  rollback-qa.md known failure 00). `PSPRECOMP_L30_PAUSEDRAW_OLD=1` = old; check `tagteam_test.py mp_rb_summon_mixed`.
- **Clocks**: the timer's dt (`*(0x089D69E0)+0x18`, read directly by ~85 battle sites) is the current frame's step; the global step
  (0x089D5EAC, copied a frame late by FUN_08864DD8) is made to show the step of the frame it will be used in (`global_step_hook`), and
  the slow-motion clock only advances before gameplay frames.
- **Input**: the pad changes only on gameplay frames; a press that comes and goes between two of them is latched and shown once.
- **Camera**: the camera manager update (FUN_08B3CA24) is in the gameplay part of the battle list: it runs on gameplay frames only
  (counted), and the renderer blends the view between them.
- **Copies of one mesh** (floating crystals, pillars, lamps) share their draw key and were told apart by their order in the list only. One entering or leaving the view
  shifted the rest, each met a neighbour more than 3 m away and was drawn without a blend: it stood still for a gameplay frame while the stage moved on, a fast flicker
  while the camera turns (23 Dec, user, RP6 at 120). `ip_pair` (psp_ge_draw.cpp) now pairs by place, and a piece with nothing to continue is drawn through the blended camera.
  Check `tools/interp_pairs_test.py`.
- **Random sequences** (0x09AF84D0, 0x09AFB89C) are put back after drawn-only frames (measured: not drawn from there; a guard).
- **"Not updated for N frames" = gone is wrong above 120 fps.** With 30 Hz logic an object updates every rate / 30 frames (5 at 150, 8 at 240), so
  a check like `g_tick - seen > 4` drops it on the last frame(s) before each update: it flickers at 150+ fps and is fine at 120 (4 frames). Two such bugs so
  far: the tag team reserve HUD (18 Dec, tagteam.cpp, `PSPRECOMP_TAGTEAM_HUDHOLD_OLD`) and the EX core's pickup light (19 Dec, framerate.cpp
  `dissidia_ex_cores` / `core_clock`, `PSPRECOMP_EXCORE_LIGHT_OLD`). Count staleness in gameplay frames (`g_logic_tick`: frame ends with a gameplay step)
  or in time. (`g_fighter_seen` / `stale_ticks()` are 60+ frames, fine.)
- **EX core "stars" sped up above 30 fps (19 Dec, user; fixed, runtime/src/psp_ge_draw.cpp `ip_apply`).** Not the game: with
  `PSPRECOMP_INTERP=0` every draw of the core changes exactly as at 30 fps per 30 Hz frame (all draws logged at 30 and at 150 fps with the
  core framed: the same uv scroll 0.0168 a frame, the same world / vertex changes). The renderer blended the texture offsets of each 3D
  draw between gameplay frames, holding only jumps over half the texture. The core's ring (texture 001370C0-ish, 118 vertices) picks a
  flipbook cell every 30 Hz frame: offsets u/v step -0.11/-0.44, -0.11/-0.44, +0.23/+0.94 (a 3-cell cycle, slow drift). Blending
  those steps slid the texture across the frames between, so above 30 fps it seemed to spin several times faster. Now an offset change
  over 1/16 of the texture is blended only when it repeats the change of the two gameplay frames before (mod 1: a scroll, e.g. the stage
  particles' -0.2 a frame); otherwise it is shown as it jumps, as on the PSP. Opt-out `PSPRECOMP_INTERP_UVSTEP_OLD=1`; check
  `tagteam_test.py --only sp_excore_ring` (`PSPRECOMP_INTERP_UVLOG=1`: `[IPUV]` scrolls blended / steps blended / steps held every 5 s;
  ~20 % of the 1/16 .. 1/2 offset changes of a fight are such steps, before the core too).
  - Ruled out on the way: drawn-only frames stepping anything (the effect components, the UI, the crystal manager tasks; with
    `PSPRECOMP_L30_NONE=1`, no battle task at all on drawn-only frames, the core looked the same), the vblank count and system time
    (`PSPRECOMP_VCOUNT_LOG=1` / `PSPRECOMP_SYSTIME_LOG=1`: callers of sceDisplayGetVcount / sceKernelGetSystemTime*, none new with a core).
  - Frame strips by eye mislead here (random cell, random spawn, small core); compare logged numbers per 30 Hz frame instead.
  - How the core was framed: `tagteam_test`-style 2v2 with idle CPUs (`PSPRECOMP_TEST_NO_AI=1 PSPRECOMP_TEST_AI_OFF=1`),
    `PSPRECOMP_TAGTEAM_TESTLOCKCORE=1` (=1 now means "whichever core is out", tagteam.cpp; needs the tag team, not plain), a test script
    `batch` file written when `[EXCORE] actor ... appeared at x y z` shows up, holding `+100 home 3 <x+10> <z>` (the dummy 10 m from the core,
    the player 3 m from it, the camera locked on the core), then `REC`.
  - The core's draws are NOT at the actor position (+0x80) in world space (`PSPRECOMP_GE_TEXLOG_NEAR` finds none); find them on screen:
    `PSPRECOMP_GE_TEXLOG_MATS=1` adds the world / view / projection matrices to each line, project the first vertex.
  Diagnostics (psp_ge_draw.cpp `ip_apply`, `[TEXLOG]` lines, `pc` = presented frame, works at 30 fps): `PSPRECOMP_GE_TEXHIST=1`,
  `PSPRECOMP_GE_TEXLOG=<hex tex>[,<max lines>]` (`0,<max>` = no texture, just the budget), `PSPRECOMP_GE_TEXLOG_NEW=<lists>`,
  `PSPRECOMP_GE_TEXLOG_GO=<file>` (only once the file exists) with `_NEWGO=1` (textures first drawn after it), `_ALL=1` (every 3D draw) or
  `_2D=1` (also 2D draws), `PSPRECOMP_GE_TEXLOG_VA=<lo>-<hi>`, `PSPRECOMP_GE_TEXLOG_NEAR=<file "x y z">`, `PSPRECOMP_GE_TEXLOG_MATS=1`. A test
  script `shot <file>` at a game time makes a GO file. Every draw of a fight is ~3,500 lines a frame.
- **Compensations for native high rates** (press latch, Jecht grid, EX Burst gating, gauges, UI step, steered moves, action start step,
  exact steps, FX60) all stand down: they test for a step below 2 or for 30 Hz logic. A new one must too (FX60 did not at first:
  it lengthened hitboxes, extra hits at 60 / 120 fps).
- **Drawing the frames between** (runtime/src/psp_ge_draw.cpp, `PSPRECOMP_INTERP`): the game module tags each display list with
  (gameplay generation, phase) via `ge_interp_set_frame`; the render queue hands the tag to the renderer per list. On gameplay frames the
  world / view / projection / bone matrices, texture-gen matrix and texture scale / offset of every 3D draw are recorded. The frames
  between draw with those values blended between the last two gameplay frames by phase (1, default: smooth, up to one 30 Hz
  frame behind) or extrapolated from them (2); 0 draws the last gameplay frame as is.
  A texture offset that changes by over 1/16 of the texture in one gameplay frame is blended only if the change repeats the two before (a
  scroll); otherwise it is a flipbook step and is shown as it jumps (19 Dec, EX core ring, `PSPRECOMP_INTERP_UVSTEP_OLD=1` = blend steps up to 1/2).
  - **Which draw was which** (`IpTab`, `ip_guess`): the game draws its things in a fixed order; one that ends drops out, a new one joins, the
    others keep their turn. So the draws of one kind (texture, vertex format, count) form a chain, and a draw is looked for from the last one
    found on, by where it should be by now. A particle also keeps its size for as long as it lives. Against real frames in between (the logic
    at 120 Hz) 99.5 % of the draws find the right partner; the draw with the same address, the old rule, is the right one for 94 to 96 %.
    `PSPRECOMP_INTERP_GUESS=0`: the old rule.
  - **Turns**: an object's world matrix is turned about its axis and moved, not blended number by number, which made things that spin fast
    shrink half way (`PSPRECOMP_INTERP_TURN=0`: number by number). A draw whose partner cannot be the same thing (a cut, a teleport) stays as
    it is; how far it may move follows how far it moved before.
  - **Pieces that stand still**: a stage is up to 5,000 draws a frame, most with the transforms of the draw before. Such a draw takes that one's blend
    and its state number as they are (`IpBlend`; 3 of 4 blended draws), so it also shares its batch key. Bones are copied for skinned draws only.
    Check after a change here: `PSPRECOMP_KEYCACHE_VERIFY=1` logs `[KEYCACHE]` lines that must say 0 mismatches.
  - **Effect meshes** whose vertices the CPU writes each update (trails, bolts, debris) are blended vertex by vertex, or piece by piece where
    pieces come and go (`PSPRECOMP_INTERP_MESH=0`, `PSPRECOMP_INTERP_SPLINE=0`: they move at 30 Hz).
  - **2D draws** of the same kind and count that moved a little (HUD bars sliding in, gauges, captions, fades) are blended too in a frame replay
    (`PSPRECOMP_INTERP_2D=0`: they move at 30 Hz). Two of them can lie in just the same place: a Bravery number that would KO is a solid digit with a
    pulsing glow on it. The partner is then the one of the nearest colour; the first one found made a digit see-through for two pictures at 90 fps
    whenever the sparks around it changed (`PSPRECOMP_INTERP_2DPICK_OLD=1`; `test_blend.cpp`, `tools/test_lethal_digits.py`).
  - `PSPRECOMP_INTERP_LOG=<n>`: statistics every n gameplay frames, with a check of the partners by their vertices. `PSPRECOMP_INTERP_TRACE=1..4`:
    `[SETFB]` / `[PRESENTED]`, tags, `[IPFLAT]` (each 2D draw). `PSPRECOMP_INTERP_DUMP=<file>[,<first gen>,<frames>]` writes the draws of a
    fight for offline comparison.

## Frame replay (Vulkan; on by default, `PSPRECOMP_REPLAY=0` turns it off)

With drawn-only frames the game's whole drawing code and a display list of about 3,000 draws run for every picture: at 144 Hz that is most of the
CPU time of a fight. The frame replay leaves the game at the PSP's 30 frames a second. Each frame's display list is recorded once on the graphics
card together with the matrices of the frame before, and the card draws the recording again for every picture, each time blended for the moment
that picture is on the screen. A picture between costs one small submit: no game pass, no list, the same picture (docs/GRAPHICS.md "Frame replay").

- **When** (`replay_wanted`, framerate.cpp): 30 Hz logic would run (a rate above 30, in the fight), the renderer can (`ge_draw_take_ok`: Vulkan,
  no debug camera; screen effects, ray tracing and HDR highlights are replayed too). It stays on in the pause menu. Else the drawn-only frames above are used. The log says
  `[REPLAY] on` / `off`.
- **The game then runs exactly as at 30 fps**: `g_rate` is 30, no drawn-only frame exists, everything in "30 Hz logic" that is about them does not apply.
- **Online**: to the others this machine plays at 30 fps, so the replay is on where such a player may have their own rate (multiplayer.md "Frame rate"):
  1-on-1 and tag battles, with or without rollback (check: `mp_rb_tag_replay`). Drawing is behind the exchange of the pads and changes
  nothing in it. `PSPRECOMP_NET_REPLAY=0`: drawn-only frames in linked sessions.
  Online the 30 Hz logic stays on beside the replay, so the replay has to say itself that every pass is a gameplay frame (`g_l30_logic_now`). It did not:
  switched on right after a drawn-only pass, no fighter stepped for 12 s and the other player saw "Connection lost" (26 Dec; `PSPRECOMP_REPLAY_STEP_OLD=1`,
  check `rollback_suite.py run --only net_replay_flip`).
- **What it repairs on the way**: a full-screen effect the game shows for a number of drawn frames had that number of *pictures* above 30 fps. The
  white flash that ends an EX Burst lasts 0.46 s on the PSP (30 and 60 fps: 0.45 to 0.47 s), two flashes of 0.04 s with drawn-only frames, and
  0.46 to 0.49 s with the replay.
- **Delay**: a game frame is shown from a fixed delay after its start on, and reaches its own state 1/30 s later. The delay is what the machine needs to
  have a recording ready in time (12 to 15 ms on a laptop, `psp_replay.cpp`); it moves by at most 8 % of the time that passes, which cannot be seen.
- **Input** (`psp_display_defer`, `hand_over_list`): the game builds a frame's display list and sends it in its next frame, after the wait between the
  two, so on a PSP a finished list lies ready for most of a frame. With the replay the list is sent at the end of the frame that built it (the game's
  own two functions for that, `SEND_LIST` and `BEGIN_LIST`, run there; the next frame's calls then find it done), and the wait comes after it. Key press
  to the first moving picture, 60 presses each: 72 ms with drawn-only frames, 63 ms with the replay. A rollback at the start of the next frame finds the
  list already drawn, so it costs no picture. (A rollback fight at 30 fps without the replay sends the list at the frame end too, and ends the wait early for it: `psp_display_lead`, rollback-qa.md.)
- **Camera at the display's rate** (`late_view`, camera.cpp; `PSPRECOMP_LATE_CAMERA=0` turns it off): the right stick and the mouse turn the view of
  every picture, not only of every game frame. The turn is worked out when the picture is drawn, for the moment it is on the screen, so the camera
  follows the hand after about one picture instead of about 50 ms.
  - The game's own frames look ahead by the measured time until they are shown (`g_late_lead`), and the picture gets the difference between the turn
    now and the turn its two frames have. What the game leaves out because it is outside the view is worked out for a picture 12 % wider
    (`PSPRECOMP_LATE_CAMERA_ROOM`), so no hole shows at the sides during a quick turn; the picture itself stays as wide as it is.
  - At most 20 degrees (11 up or down) are added to a frame. It fades in and out over 0.15 s where the game frames the scene (EX Burst, cut-ins), and
    rests while the game stands still. With the replay only: with OpenGL and at 30 fps the camera turns once a game frame.
  - Only the pictures change. The game sees the camera of its own frames, as before.
  - When the game is late (no camera update for 0.12 s) the turn waits for it; after 0.3 s, as in the pause menu, the picture settles on the last
    game frame's camera. `PSPRECOMP_GAME_SLOW=140:20` makes the game late on purpose.
  - `PSPRECOMP_LATE_CAMERA_LOG=<n>`: a `[LATE]` line for each picture (the turn, the frame's, what was added, the direction before and after).
    `_TEST=<yaw>[,<pitch>]` (radians) turns every picture by that much more: with `PSPRECOMP_CAM_FORCE_YAW` and `_PITCH` at the same angles and
    `PSPRECOMP_LATE_CAMERA=0` in a second run, the two pictures have to be alike (`PSPRECOMP_CAM_DIST_TC=0` in both).
- **What the HUD's own layer shows over a fighter** (overhead bars, damage numbers, the eyes and the chevron of a lock-on, the entrance effect, Training's
  spheres) is placed by the renderer in every picture: tag-team.md "Parts over the fighters".
- `PSPRECOMP_REPLAY_LOG=1`: pictures and game frames a second, the delay, how even the motion is and what came late, every 5 s. "drawn unseen": recordings
  drawn only because a later one needed them, a few at the start and under load.
- With a test script the pacing is by frame count, so the replay is off unless `PSPRECOMP_L30_PACE=clock`.

## Notes for tools that read the fight (from Training, 9 Dec)

- `framerate.cpp` keeps the fighters it saw in `g_fighters[]` with `g_fighter_seen[]` (`g_tick` frames, the render rate): one not seen for 3600 frames is
  dropped, so a pause longer than 30 s at 120 fps (60 s at 60) loses them. A tool that needs the fighters while paused keeps its own copy.
- `g_battle_age` (1/60 s ticks) restarts after a pause and after a summon / assist cut-in, so it cannot time anything across one; Training keeps its own
  forward-only clock. A new fight is better told from the battle scene: `bs+0x64` (retry count) changing or `bs+0x60` (battle time) going back.

## Menus at 60

Since 10 Dec the menu overlay (2) has its own cap: Display > **Menu Frame Cap** (same choices as **Battle Frame Cap**, default: the display's refresh rate, 60 until 27 Dec, saved as `menu_fps`, exported as `PSPRECOMP_MENU_FPS`; 30 = as on the PSP; online menus stay at 30). Checked at 60 and 120. `PSPRECOMP_FPS_SCOPE=all` still applies the chosen rate in every overlay. What counts updates instead of time in them is the UI animation stepper:

| Code | Problem at dt 1 | Fix |
|---|---|---|
| UI animation objects, `FUN_088DA520` (EBOOT): `time += speed * *0x089D7834`; the step is a fixed 1.0 per update in every menu screen (manager `*0x089D7830` `+33` is 0) | Every sprite and layout animation in the menus ran twice as fast at 60: Square Enix page 1.35 s instead of 2.1 s, DISSIDIA logo intro 2.4 s instead of 4.6 s, main-menu idle shimmer every 1.5 s instead of every 3.0 s | `ui_param_hook` scales the fixed step by `ticks / 2` for the call. It already did this for the battle HUD (overlay 1); it now also does it in the menu overlay (overlay 2) |

These were checked and are fine as they are:
- the copyright page (4 s of `sceKernelGetSystemTimeLow`);
- pad auto-repeat (`pad_set_hook`, every overlay);
- the places that read the frame dt (ovl_menu `0x089EA908`, `0x08A6DF50`, `0x08A7C224`, `0x08A7CED8`, `0x08B34C84`, `0x08B3C944`, `0x08B55CA8`, `0x08B57A50`).

`0x09AF6804` is the graphics library's display-list id (the argument of `sceGeListSync`), not a counter that anything reads.

How it was measured: fast-forward runs recorded with REC, in virtual time (frame index × interval / 60). The fast-forward clock is not valid for clock-based pages. UI-driven durations at 30 and with the fix at 60 agree to within 0.05 s.

Screens driven so far: boot, logos, title, main menu, Battle Mode, Quick Battle, Player Select and CPU Select. Not checked yet: Story, Communications, Collection, Customization, Config, Extras (a different overlay that may need its id added), Arcade, Labyrinth, Tag Team, results and loading screens.

## What 60 fps means here

It is **native**: the battle simulation runs 60 updates a second. Nothing is interpolated, and there's no extra
display latency. It costs twice the CPU and GPU time of 30 Hz.

## How the game paces itself

The EBOOT is byte-identical between the US and EU discs, so these addresses hold for both.

| What | Where | Notes |
|---|---|---|
| Frame timer object | pointer at `0x089D69E0`, built by `FUN_08883E74` | `+0x04` mode (0), `+0x0C` vcount at the last flip, `+0x10` **interval in vblanks (2)**, `+0x14` vblanks this frame, `+0x18` **dt** (float), `+0x24`/`+0x25` dt enables |
| Frame end | `FUN_08883F9C(timer, useNonCB, flag)` | Every loop ends here (11 call sites: battle, menus, loading, movies). Waits until `interval` vblanks have passed since the last flip, swaps, stores `dt = vblanks x 1.0` (`0x089C9F50`). In mode 0 the count is clamped to the interval: **dt is a fixed 2.0 at 30 Hz**, in 1/60 s ticks |
| Interval readers / writers | constructor only; `FUN_08883F54` (inside the frame end) reads it | So the interval can change at any frame |
| Global step | `0x089D5EAC`, written by `FUN_08864DD8` | `= timer dt`, or a slow-motion value derived from it |
| Actor step | `FUN_08838300(actor)` | `actor clock (+0x3C8) x global step`, or the actor's own clock (`+0x3CC`) when it is flagged to ignore slow motion. 217 call sites |

The battle code is written against that step: 85 reads of `timer+0x18` and 146 of `0x089D5EAC` in the battle overlay
(31 and 48 in the EBOOT). Motion time, timeline events (keyed events fire in `(prev, now]`), movement (speed x dt),
decays (`pow(a, dt/2)`), effect lifetimes and the camera all advance by it. Comparisons against dt are countdowns
(`timer <= 0`) and float accumulators truncated to ints, which work at any step. So **interval 1 gives dt 1.0 and
the same game at 60 updates a second**. Menus use dt in 4 places only and count frames otherwise, so they stay at 30.

## What does not follow the step (fixed in `runtime/framerate.cpp`, only at 60 Hz)

| Code | Problem at dt 1 | Fix |
|---|---|---|
| Pad auto-repeat `FUN_08871BD0` | Repeat timer counts down by `max(step, 2.0)`: menu cursors would repeat twice as fast | Reload values (pad manager `*0x089D6008` `+0x25C` delay 30, `+0x260` interval 4) scaled by `2 / step` for the call |
| Actor own clock `actor+0x3CC` | Set to a constant 2.0 by the battle overlay (`0x08A374B0`, `0x08A37868`, `0x08A37960`, `0x08B46BE0`): those actors would run at double speed | `FUN_08838300`'s result scaled by `interval / 2` for such actors |
| Slow motion (`FUN_08864DD8`, object at `*0x089D5EA8`) | While it is on, the global step is the object's own value (`+0`: 0.4, 0.15 ...; a normal 30 Hz frame is 2.0), and the time left (`+4`) drops by the same value every frame. At dt 1 the world ran twice as fast as meant and the slow motion ended in half the time. An assist runs on a clock of 5.0 (5 x 0.4 = 2.0, the PSP's normal speed), so it ran at twice normal speed while the rest crawled | `+0` scaled by `ticks / 2` for the update, then put back |
| Root motion of looping motions (`FUN_0882F784`, motion player `+16..31`) | A looping motion (Kain's Sky Spear dive, Sky Rave) moves the fighter by the change of the root bone's pose each tick. On the last tick before the loop wraps (player time `+120` + dt reaches the end `+112`: time 31 of a loop ending at 32) the change is minus the whole loop's travel (5.3 against 0.48 on other ticks), so every 12 ticks the fighter was thrown back by what he had covered and the move hardly moved. At 30 Hz time steps by 2 and never lands on that tick | On that tick a change over 3x the previous tick's (and over 0.5) is dropped; one tick in 12 of travel is lost. `PSPRECOMP_FIGHTER_LOG=1` logs each drop as `[ROOTMOTION]` |
| Steered ground move controller `ovl_battle FUN_08A2C960` (Squall's Revolver Drive rush; timeline op 0x0225 *Steer on ground*, actor controller `+0x3A4`) | Writes the distance the actor moves **this update** (0.595 m at full speed) and never reads the frame time: 30 updates a second on the PSP, so 120 fps ran the rush 4x as fast (48 m instead of 21 m over a drive) | Its output vector scaled by `dt / 2` (`PSPRECOMP_STEER_MOVE=0` turns it off for A/B). Found with the test harness (docs/testing.md: replay of a recorded input at 30 and 120 fps, then a gdb write trace on the position: `PSPRECOMP_ALLOW_PTRACE=1` + an unstripped build). Checked: 6.0 m vs 6.1 m after 0.75 s, 20.4 m vs 20.8 m in total, same peak speed (14 m/s) at 30 and 120. Other moves that use this controller are covered; turning and acceleration inside it are still per update (not checked) |
| Assist gauge state machine `ovl FUN_08AED330` (-> `08AED83C` -> `08AEE124`, one call per update per side) | The idle drain of the gauge's second word (`[ctrl+0x52C]+0x1C`, the bar that starts at the battle's initial gauge and runs down while nothing is done) has terms per update, not per step: at 120 fps the bar emptied 3.7x faster (1500 -> 0 in 758 ms against 2767 ms at 30), at 60 2x | Run every rate/30-th update with the accumulated step (`gauge_sm_hook`, `PSPRECOMP_GAUGE30=0` for A/B). Checked with `battle_test.py gauge-drain`: 2767 ms at 30, 60 and 120 |
| UI animations with a fixed step (`FUN_088CF550` stores the UI step at `0x089D7834`: 0 paused, the frame dt when UI manager `*0x089D7830` `+33` is set, else a fixed 1.0; reader `FUN_088DA520`) | The fixed 1.0 per update ran twice as fast at 60: the "VS <name>" banner that opens a fight lasted 0.3 s instead of 0.6 s | Fixed step scaled by `ticks / 2` for the call (`PSPRECOMP_UI_STEP=0` turns it off). Measured with screenshots at 30 and 60: banner 0.62 s both |
| Camera mode 2 (`FUN_08B3B4FC`, camera `+0x100 == 2`) | Uses camera `+0x104`, a constant 2.0 from the constructor | Result scaled by `interval / 2` |
| Mod code (`roster.cpp`) | The warp-dash link window counted bone passes; `pinspin=` turned per pass | Counted in ticks (`dissidia_frame_ticks()`); spin and the own-clock copy scaled (`dissidia_own_clock_scale()`) |
| Effect components that step per update (see below) | Envelopes strobed, sparks / lines lived half as long and flew twice as fast, trails were half as long | Stepped at 30 Hz: every other update with dt x 2 |

Scope: the frame end hook writes interval 1 only while the battle overlay is resident (overlay id 1), 2 elsewhere.

### Effect components (fixed 1 Nov)

The effect system advances its components by `dt` = effect instance `+352` (the global step x the handle's scale,
written by `FUN_0894B48C`): 2.0 per update on the PSP, 1.0 here at 60 Hz. Most components scale by it, but these step
once per **update** (archive/open-questions/fx.md item 7, archive/fx-components/F.md, E.md):

| Channel | Update | Per update, not x dt | At 60 Hz before the fix |
|---|---|---|---|
| 61 envelope (on colour, via 62) | m2 `0x08953A50` | `mult += rate` (the timer does `+= 0.5 dt`) | each ramp twice as many steps of the same rate: 2x overshoot, clamped by 62 into a strobe |
| 95 points, 100 streaks, 102 line burst, 103 line rays | m2 `0x0897F3E4`, `0x0897DE38` (→ `FUN_08984508`), `0x08974DCC`, `0x089760E8` | life −1, motion, history (only emission is x dt) | half the life, twice the speed, same particle count |
| 68 trail path (for the ch80 ribbons) | m2 `0x08966018` (→ `FUN_0896B710`) | one ring-buffer sample | ribbons half as long |
| 70 smoke path (for ch82) | m2 `0x08967438` (→ `FUN_0896C9B0`) | shift + drift | twice as fast |
| 105 locus renderer | m2 `0x08964B40` | UV scroll `u -= P+48, v -= P+52` | texture scrolls twice as fast |
| 106 locus history (weapon / body trails) | `FUN_0896808C` (from m2 `0x089672C4`) | one shift whenever `t += dt` reaches `last + 1`: every update at dt 2 **and** at dt 1 | trails half as long |

Three effects (ch110 zoom blur `FUN_0895BDD4`, `FUN_08960478`, `FUN_0897C4C8`) have two copies of their mesh and flip between them when they
*draw*, while the update writes the coming copy only. A drawn-only frame therefore draws the copy of its gameplay frame and leaves the number
alone (`fx_pair_hook`, `PSPRECOMP_FX_PAIR_OLD=1`: as before, every second drawing an old copy).

Fix (`runtime/framerate.cpp`, only at 60 Hz, `PSPRECOMP_FX60=0` turns it off for A/B checks): each of these runs on
every other update of its own state block, with `instance+352` doubled for that call, so it does exactly what the
PSP does on a 30 Hz frame and holds in between (as the PSP's picture does). The emitters read dt through the current
runner `*0x09B6F478 +136`, the same instance. ch106 keeps a live trail head: the updates between run with dt 0 (no
shift, but `pos[0]` still follows the bone), and before each shift update `pos[0]` of both point buffers is put back
to the point of the previous shift update, so the shift copies the sample the PSP would. It is wrapped at
`FUN_0896808C`, inside `roster.cpp`'s lingering-trail hook on the m2. Checked with fakes of these functions driven at
30 Hz and 60 Hz: identical states on every 60 Hz update (held ones included) and the trail head on the bone every
update. Not yet checked in a game run. Checked and fine as they are (time- or dt-based, or event-driven): the
transform / colour curves (1–9, 15–17), 10, 18, 20, 21, 26, 80, 101, 107, 109–111, 150, 151; 66 (a rope with a
fixed link length) depends on distance, not on the update count; 79 is inert. Not read: 58 and 82 (one node each).

## First run (28 Oct, Mac M2 Pro, render scale 1)

Menus held 30 Hz (interval 2, overlay 2). The battle switched to 60 Hz as it loaded and ran at 59.4-59.8 logic updates
and presented frames a second for the whole fight (the first 5 s window, 50.7, includes the switch). Body poses changed
on 97-100% of frame-to-frame checks (one window 79%, likely hit-stop or a pause): the engine samples motions at
fractional frames, so **body animation runs at 60 with no extra work**. Clean exit, no new lookup misses.

## Still to check in play

Found statically and not yet confirmed in a run: anything in the battle code that counts frames as integers without
dt (none found among the dt readers; code that never reads dt can't be found this way), integer fades whose
`rate x dt` truncates to 0 at dt 1 (`FUN_08911AA8`-style `byte += trunc(rate x dt)`), the 30 fps GMO motions sampled
at half frames (confirmed fine in the first run), and the CPU cost on the Deck.

## Settings menu internals

Generic runtime code (`runtime/src/psp_settings.cpp`, see ARCHITECTURE.md). The page layout lives next to the save
dialog (`psp_sddialog::render_menu`) and uses the same `SdTheme`. The Dissidia theme adds the d-pad left/right glyphs
(button sheet, entry 8) and the blue/white selector triangles (common UI sheet, entry 0) for the value arrows.

### EX Burst quicktime and release gauge (fixed 10 Nov)

The EX Burst code steps with fixed amounts per call and counts in integers, not by dt. Above 30 Hz the quicktime after the HP
attack, the countdown and the release pointer ran 2x (60 Hz) to 4x (120 Hz) too fast. Two pieces:

| Code | What it does per call | Hook |
|---|---|---|
| EX Burst controller `0x08A3FE10` (battle overlay; one call per update from `FUN_088413D0`) | Phase state machine (`+632`: 1 start, 2, 3 slow motion and prompt, 4 release gauge). Phase 4 calls `0x08A3E4A8`: pointer position `+596` += velocity `+604`, velocity += constants, decay, no dt. `+636` is an int timer advanced by `trunc(timer + global step)` | `exb_ctrl_hook` |
| Quicktime UI `0x08A40E60` (calls the `0x08A41558` / `0x08A41774` states, which set game speed 0 with `FUN_08A62020` and wait on a timer) | Fixed steps; the countdown reads the frame timer's dt (`+0x18`), not the global step | `exb_ui_hook` |

Fix: each runs once per 30 Hz frame's worth of time (accumulator of `ticks / 2` per update, the other updates skip it) and for that
call the global step (`0x089D5EAC`) and the frame timer's dt are scaled by `2 / ticks`, so it sees what a 30 Hz frame has. Three things
had to be right, each found by the way it failed:

- **Sticky presses.** The code reads "pressed this update" with `FUN_08B326C4(actor)`, true for one update. On a skipped update the
  press was lost: the burst waited for a button press it never saw (a freeze before the minigame) and the timing felt off. On skipped
  updates the actors the burst asked about are polled and the edge is kept until the next run.
- **Timer dt as well as the global step.** Scaling only the global step left the countdown at a quarter of its speed (2:00 held for
  12 s). The PSP counts 2:00 to the end in about 4 s.
- **No double gating.** The UI is called from inside the controller; gating both throttled the inner one to every 16th update and the
  pointer jumped back and forth. Inside a gated call the other hook passes through.

The cost: the prompt and the pointer move 30 times a second while the picture draws at the full rate (looks slightly steppy).
`PSPRECOMP_EXB30=0` / `PSPRECOMP_EXB_UI=0` turn each hook off for A/B checks; `PSPRECOMP_EXB_LOG=1` logs `[EXB]` (phase, timers,
pointer position / velocity, step) and `[EXBP]` (button prompt `0x08A3D1C4`, which turned out not to be the quicktime). Checked by
play on Jecht at 120 Hz (video against a 30 Hz run). Cloud of Darkness uses the same code. Not checked at 60 / 240 Hz.

#### Kain / Terra mash prompt (fixed 12 Nov)

The EX Burst command prompt (bottom-middle bar with a button icon; the bar on the right is the foe's EX defence, driven by the CPU's pad)
reads the displayed button through a per-button test (`FUN_08B328CC` = Square, ... 37 tests `08B30B54..08B3315C`, virtual id in the
second operand) from the gated burst code. Only two of those tests had sticky edges, so at 120 fps about five presses in six were lost.
Every test the gated code calls now gets a per-(test, actor) sticky edge, polled on skipped updates (`vt_probe` / `vt_poll_held` in
`runtime/framerate.cpp`); the press latch is bypassed for these tests so a press counts once.

Debugging aids: `PSPRECOMP_INPUT_DEBUG=1` shows the pressed buttons on screen and logs `[INPUT]` lines; `PSPRECOMP_EXB_LOG=1` logs one
`[EXBG]` row per burst update (bar, speed, presses handed to the burst), every true button test with the burst time, and a per-phase
call / true summary of all 37 tests (`=2` adds the verbose `[EXB]` lines). Headless: `exstate 6` (test driver) starts a real burst;
`battle_test.py --char kain|terra`.

### Timed button inputs above 30 Hz (press latch)

The fighter code asks the virtual pad whether a button was *pressed this update* (`FUN_08AB399C`: state and not previous state), so
a press is seen for one update: 33 ms on the PSP, 8 ms at 120 Hz. Timed chain inputs (Jecht's 3 to 5 frame windows) were four times
harder to hit at 120 Hz. The hook in `runtime/framerate.cpp` reports a press as pressed for 33 ms in total (4 updates at 120 Hz),
ending early when the fighter starts another action (script id changes), so the press that starts a move cannot also trip that move's
early-press lockout (event 0x004C). `PSPRECOMP_PRESS_LATCH=<ms>` changes the time (0 turns it off); the `[FPS]` log line shows the counts.

### Button chord window (R + Cross vs Cross)

Reported: with the Chase prompt up (the attacker's Cross press right after a blow-away hit, `chase_window` 0x0120; retail
`FUN_08B3526C` starts the Chase on the press, `FUN_08AB6348`) pressing R + Cross to dodge started the Chase: Cross reached the game one
pad read before R. The game reads the pad once per update (33 ms, a read each logic tick at any display rate), so a chord whose buttons
land in two reads is two inputs; a person pressing two buttons "together" is easily 1 to 3 frames apart. Our 30 Hz logic reads the pad as
often as the PSP did (it is not worse than retail), but the split is just as likely, and Cross alone is a jump / Chase start, R held
first only blocks.

`psp_hle_ctrl.cpp` `chord_apply` (before the game's filter, in `current_pad`, so every reader sees it: the sceCtrl HLE, the online
battle's `psp_ctrl_sample_now` pad exchange, Android and desktop, the test script; the delayed state is what is sent and applied, so
lock-step is unchanged): a face button newly pressed with no L / R held is held back for `PSPRECOMP_CHORD_MS` (default 70; Settings >
Controls > Button Chord Window Off / Short 70 / Medium 110); L or R coming down in the window releases it together with the modifier,
else it goes through when the window ends. Only while the battle overlay runs (`psp_ctrl_set_chord_gate`, framerate.cpp), so menus keep
immediate buttons. Chords where L / R is down first or in the same read (the Keyboard Controls keys D / F / E / V / 1 / 2 send both bits in one
read) are untouched. A lone Cross, Square etc. is that much later (the window is only checked at pad reads, 33 ms apart, so the real hold is the window up to one read longer). The window is wall-clock, so
test scripts must run at 1x (no `--ff`). `PSPRECOMP_CHORD_LOG=1` prints `[CHORD]` for every change raw vs handed over.

Follow-up (21 Nov, user: "R+Square for EX mode still sometimes gives Square / HP move" at 40 ms): the desktop log has no [CHORD] lines, his pad is an Xbox
controller with digital shoulders (no trigger lag), so the likeliest cause is Square landing more than 40 ms (+ one read) before R. Default raised to 70 ms
(Medium 110). `[CHORD]` lines (raw and handed-over face / L / R bits with ms times, 20 a second, 3000 in all, plus a "window off" tag when not in battle) now
also print with `PSPRECOMP_TAGTEAM_LOG=1`. Headless Square then R+Square at 33 / 67 / 100 ms: 40 ms window merges only the first; 70 ms merges all three (reads fall on a 33 ms grid).

EX Burst / non-combat (21 Nov): the window is now off unless the battle overlay runs a fight (`in_fight`), the UI manager is not paused (pause menu, `+34`)
and no EX Burst phase runs (`*(0x08A405E0)+632 == 0`); a mash must not be held back, merged or lost. Headless Circle mash during a burst (`exburst cpu`, 40 / 61 / 80 injected
presses at 10 / 15 / 20 per second, 30 fps): Circle edges the game was handed with the old gate 20 / 31 / 21, with the new gate 40 / 61 / 41 (the 41 at 20/s is the
test script's own 33 ms tick quantisation: the raw pad has 41 too). `PSPRECOMP_CHORD_ALWAYS=1` restores the old gate (test aid); an explicit `PSPRECOMP_CHORD_LOG=1` logs every line (400 / s).

Measured (headless, Squall, `action 72` NEAR_COMBO4 then Cross in its chase window, 30 fps, 1x): Cross, then R + Cross one tick (33 ms)
later: off = Chase starts; 40 ms = no Chase. Two ticks (67 ms): off and 40 = Chase, 80 = no Chase. Cross alone: Chase in all three.
R first: no Chase. Idle fighter, same one-tick chord: off = script 100 (jump) then 400 (dodge); 40 ms = 400 straight away.

### Jecht chain windows at 30 vs 120 Hz (measured 11 Nov, not fixed yet)

`tools/combo_timing.py combos` (docs/testing.md) presses the next chain input D ms after the previous move's script id first appears and records
which move follows. Every ground step of Jecht's wiki combos, 30 Hz against 120 Hz (D in ms, grid 8.33 ms; "start..end" = first and last D that start the chain move):

| Step | 30 Hz | 120 Hz before the fix | 120 Hz with the step (default now) |
|---|---|---|---|
| Rush > Neutral 2 (Circle) | 267..358 | 317..408 | 292..383 |
| Rush > Up 2 (Circle + Up) | 275..358 | 317..408 | 292..383 |
| Neutral 2 > Neutral 3 | 542..633 | 567..658 | 542..633 |
| Neutral 2 > Up 3 | 542..617 | 567..658 | 550..633 |
| Neutral 3 > HP (Square) | 600 (one sample) | 625 (one sample) | 600 (one sample) |

The windows are the same width (12 grid steps, 3 updates at 30 Hz, the wiki's "3f") but sit **25 ms (1.5 ticks) later at 120 Hz**, at both edges, for every step.
(Rush steps differ by 50 in D because a 30 Hz press is only seen on a 33 ms update boundary; in update time the shift is 25 ms.)
25 ms = 2.0 - 0.5 ticks: the first update of a move advances its clock by a whole 30 Hz frame (2 ticks) on the PSP and by only 0.5 at 120 Hz, so the move's
first visible frame is 33 ms into the move at 30 Hz and 8 ms at 120 Hz, while the windows are set in ticks of the move's own clock.
Fix (`actor_dt_hook`, on by default, `PSPRECOMP_ACTION_START_STEP=0` turns it off): above 30 Hz the update after a fighter's script id changes runs with a 30 Hz sized step (x `2 / ticks`),
so the move's clock is where the PSP's is at its first visible frame. Checked on Rush > Neutral 2 (D = press delay after the move's script id appeared): 30 Hz 267..358, 120 Hz 292..383
(before: 317..408). In terms of when a press reaches the game the 120 Hz window now opens about 17 ms earlier and closes about 17 ms later than the 30 Hz one (a 30 Hz press is only seen on
a 33 ms update boundary, a 120 Hz one on an 8 ms boundary, and the press latch holds it 33 ms), centred on the same moment instead of 25 ms late. All five were re-measured with the step (`combo_timing.py combos --rates 30,120`, 11-12 Nov): the Rush steps now straddle the 30 Hz window by about 17 ms each side, the Neutral 3 / Up 3 steps match to within one grid step (8 ms). The HP step still has one sample each (the sweep for it starts 300 ms after the previous move and the window is narrow); it needs its own finer run.
Not checked: 60 Hz, other characters (every fighter's first update after an action change is longer now; the dash / rush distance of the first update is 4x at 120 Hz, as it is one whole 30 Hz update at 30 Hz).
Exactly equal edges would need the in-action pressed test (`FUN_08AB399C`) to answer only on the move's 30 Hz lattice (every 4th update at 120 Hz); not implemented because it adds up to 25 ms input latency for every character's in-action presses.
Wiki windows for reference (30 fps frames, the page's Eddienput waits): Rush > N2/Up2 W10-12, N2 > N3/Up3 W18-20, N3 > HP W20-23 (4f), Up3 > UJS W27-31 (5f).
The HP step above has one sample because the sweep started its probe 300 ms after the previous move; the HP window needs its own finer run.

### Jecht timed windows on the 30 Hz grid (12 Nov)

The game compares a press with a window using the move's motion time (`actor +0x1A8`, ticks; the chain check `FUN_08AB81E0`, table element `{id, start, end}`, `start <= time < end`; the HP
finishers use the flag gates, see testing.md "Jecht Combo Timing"). On the PSP the pad is read once per 33 ms update and the clock is 2, 4, 6 ... at each read, so a press is
checked at only a few moments (3 for a 6-tick window). The first-update step above fixed the clock; what was left (windows up to 17 ms either side of the 30 Hz ones) was the 8 / 17 ms
read times. For the human Jecht the game is now handed Circle / Square on a 30 Hz grid above 30 Hz (`jecht_grid_filter`, via the new `psp_ctrl_set_filter` hook in psp_hle_ctrl.cpp):

- the buttons change only on every P-th update (P = 2 / ticks: 4 at 120 Hz, 2 at 60 Hz), counted from the first update after his last move change (`g_grid_anchor`), so the first read after a move
  starts comes right after its first visible frame and then every 33 ms; a tap that came and went between two reads is latched and seen once;
- together with the first-update step (the clock at read n is 2 + 2n at every rate) the windows are read at the same real times at 30, 60 and 120 Hz.
- Cost: Circle / Square reach the game up to one 30 Hz frame late (about 17 ms at 60 Hz, 25 ms at 120 Hz), only while the player is Jecht. The stick and the other buttons are live.
- `PSPRECOMP_JECHT_GRID=0` turns the input grid off (the first-update step stays); `PSPRECOMP_ACTION_START_STEP=0` turns that off.

Measured with `tools/combo_timing.py combos --rates 30,60,120` (accepted press delays after the move started, ms, grid 8.3 ms; 3517 s run):

| Step | 30 Hz | 60 Hz | 120 Hz |
|---|---|---|---|
| Rush > Neutral 2 | 267..358 | 267..358 | 267..358 |
| Rush > Up 2 | 267..358 | 267..358 | 267..358 |
| Neutral 2 > Neutral 3 | 542..633 | 542..633 | 533..625 |
| Neutral 2 > Up 3 | 542..633 | 542..633 | 533..617 |
| Neutral 3 > HP (Square) | 600 (one sample) | 592 | 592 |

Rush > Neutral 2 at 120 Hz was repeated 5 times at 358 ms (Neutral 2 each time) and 367 ms (the repeat move each time). Everything is identical at 60 Hz and within one 8 ms update at 120 Hz.
Not measured: the air chain at 60 / 120 Hz, other fighters (their first update still gets the step, no grid).

### Face animation (blinks, mouth shapes) above 60 Hz (16 Nov)

The face texture animation (`FUN_0886E5D0`: the GMO TexAnm groups, eyes and mouth, and the `face_texture` event 0x0214) is stepped by its only caller, the actor update `FUN_0883C2E8`, with `trunc(actor step)` whole ticks: 2 per update at 30 Hz, 1 at 60 Hz, **0 at 90 / 120 Hz** (step 0.67 / 0.5).
Above 60 Hz faces then only moved on the rare update with a whole-tick step (a move's first update): a blink that had closed the eyes stayed closed (cutscenes have no move starts, so for good), pattern switches waited, and a model could keep showing a wrong cell.
Fix (`face_step_hook`, on by default, `PSPRECOMP_FACE_STEP=0` turns it off): above 30 Hz the fraction is carried per model and the face steps whole ticks as they add up (every 2nd update at 120 Hz), 2 ticks per 33 ms at every rate. 30 Hz is unchanged. `PSPRECOMP_FACE_LOG=1` logs, per model and 5 s of play time, the ticks stepped (60 per second at every rate) and how often an eye / mouth cell changed (`[FACESTAT]`).

## Dynamic resolution
Goal: a steady frame rate at the player's Battle Frame Cap; the sharpest picture that allows it comes second. At a 60 fps cap a frame that takes a
little over 16.7 ms waits for the next slot, so a slightly overloaded GPU can mean 30 fps, not 58.
- Range: 1x (480 x 272) up to Render Scale (In Game).
- Rate to hold (`psp_dynres_goal`): the player's own cap, also online, at most the screen's refresh rate with vertical sync. Unlocked: the screen's rate (VRR: just under it);
  Unlocked without vertical sync has nothing to hold and stays at the chosen scale.
- With Frame Generation 2x, 3x or 4x picked, the goal in a fight is the real frames' share of the target (60 for 2x at 120), also while frame replay
  shows the pictures: the resolution drops only when even that is missed (`psp_fg_goal`). Fill keeps the full target, as does a stepped back generator.
- Every half second (`psp_dynres_update`): lower when frames are late and the GPU needs over 80 % of a frame, at once if the rate is far off, else on
  the second look. Raise after 3 s with room; the pause doubles (up to 60 s) each time a rise had to be taken back. A slow CPU changes nothing.
- The switch happens right after a shown frame (`dynamic_scale_tick`). New targets are placed in memory kept from the old ones
  (`core_keep_images`), because new GPU memory cost up to 30 ms. One round trip a second into the battle (its
  intro), and after a change of Render Scale, prepares it. The kept memory is limited to 1 GB, so 8x and up with HDR Scene may still hitch.
- GPU time leaves out the copy to the window (`core_swap`): with vertical sync that copy waits for the screen and read as load.
- Text keeps the chosen scale (`ge_draw_chosen_scale`), so a switch does not redraw it.
- Measured on a GTX 1660 SUPER, 60 fps cap, no presenting: 8x with SSR, SSAO and FXAA ran at 50 fps with it off and at a steady 60 (5.8x to 6.4x) with it on.
  Switches between 1.2x and 4x: the worst frame after one was at most 1.5 ms over a normal one.

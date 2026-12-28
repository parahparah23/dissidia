# VR support (issue #132): design notes and prototype

Status: **experimental**, and labelled so in the settings. Plays on the Quest 3 (its own app) and on a PC with an OpenXR headset (seen with a simulated headset only so far). Three views, chosen in the settings. Plan: [superpowers/plans/2026-12-22-vr.md](superpowers/plans/2026-12-22-vr.md).

## Try it

```
PSPRECOMP_VR_SBS=1 games/dissidia/tools/run.sh <workdir> --window 1920x544    # view 1: the game's camera, in stereo
PSPRECOMP_VR_SBS=2 games/dissidia/tools/run.sh <workdir> --window 1920x544    # view 2: the arena in front of you
```
Left half = left eye. Other flags: [ENV_FLAGS.md](ENV_FLAGS.md) "Stereo prototype". Without the flag nothing changes: with a virtual clock and every picture dumped from boot into the fight
(`PSPRECOMP_VCLOCK=1 PSPRECOMP_L30_PACE=frames PSPRECOMP_FRAME_DUMP=<dir>,1500,1`), 402 of 412 distinct pictures were bit for bit those of a base build. The other 10 are in the
intro shots, where two runs of the base build differ from each other too. Compare against several base runs: the game does not repeat itself exactly.

## PC

Linux and Windows builds with Vulkan have the headset output (`runtime/third_party/openxr` holds the headers; `-DPSPRECOMP_OPENXR_INCLUDE=` leaves it out). Settings > Display > VR > VR Headset (`vr_headset` in settings.ini, off by default, counts from the next start) or `PSPRECOMP_XR=1` switches it on. The headset has to be connected before the game starts: SteamVR, Quest Link, WiVRn, Monado, any OpenXR runtime.

- **Finding it** (`vk/psp_xr_runtime.h`): the OpenXR loader library if the system has one, else the game opens the active runtime itself, from its manifest (Linux `XR_RUNTIME_JSON`, `~/.config/openxr/1/active_runtime.json`, `/etc/xdg`, `/etc`; Windows `HKLM\SOFTWARE\Khronos\OpenXR\1`, ActiveRuntime). Without the loader OpenXR API layers are not used.
- **The settings row** shows only while a headset is connected, or while it is on (so that it can be switched off): the Display page asks on opening and every 5 seconds (`psp_vr::headset_present`: instance, `xrGetSystem`, instance away, on its own thread). SteamVR starts when a program opens it, so it is asked only while `vrserver` runs: start SteamVR first.
- **No headset**: the game runs in its window as without VR and says why, on the screen and in the settings row (`psp_vr::no_headset`). The same when the Vulkan device cannot be made for the headset.
- With it on, Vulkan is used whatever Graphics API is saved, pads work while the window is not in front, and the whole arena is drawn (`PSPRECOMP_VR_NOCULL`).
- **The window** shows what the left eye sees, cut to its shape (`psp_vr_mirror.cpp`), 60 times a second at most. It is shown after the headset has its picture, and left out when the window has no image free. When handing it over takes more than 3 ms ten times in a row (a virtual or remote screen, where the driver copies it with the processor), there is no more of it and the log says so: the monitor must never hold the headset up. `PSPRECOMP_XR_MIRROR=0`: nothing there, `1`: always.
- **Controllers** (`kPads` in `psp_xr.cpp`): Touch, Pico 4, HP Reverb G2, Vive Cosmos and Focus 3 as in the table below. Valve Index: A and B of the left hand are Square and Triangle, a press on the left trackpad is Start. Vive wands and Windows Mixed Reality have no face buttons: a press on the right trackpad is the one a pad has on that side (up Triangle, right Circle, down Cross, left Square); on the wands the left trackpad is the left stick.
- **Vibration**, here and in the Quest app: the headset's controllers are a virtual SDL gamepad with a rumble callback, so `psp_rumble.cpp` and Settings > Controls > Vibration work as for any pad. Both hands get the stronger of the two motors (`vibrate` in `psp_xr.cpp`).
- **Resolution**: the quality presets' own render scale; an eye's picture is 480 x 544 at 1x, so High (4x, 1920 x 2176) is about what a Quest 3 asks for.
- **Ambient occlusion, contact shadows, reflections** (`vr_screenfx` in `psp_ge_draw.cpp`): the presets' own levels on a PC, off on a standalone headset. `psp_screenfx_run` runs once per eye, on its half of the target (`ScreenFxScene::x0`). `psp_vr::eye_camera` takes the eye's world -> clip matrix apart into a camera that stands where the eye is, so the effects need not know which view is on. The reflective triangles are captured in the game's clip space and moved to the eye's by its matrix (`refl_to`). Grass is drawn again through both eyes with the viewport shifted, because its mask compares depths exactly. The effects fade out between 40 and 50 degrees from the lens' middle (`lens_fade`) and are not worked out beyond. Not there: spell and beam effects in the screen-space reflections (they need a layer drawn per eye); the ray-traced ones have them.
- **Ray-traced shadows and reflections**: as in the window, with one pass of rays per eye through the one scene. The device OpenXR makes gets the ray query extensions; when the headset's software refuses such a device, the game asks again without them (`g_xr_no_rays` in `vk/vkgl_core.cpp`). Off until chosen in the settings (`rt_default_level` is 0 in a headset). The bounce light trial (`PSPRECOMP_RT_GI`) stays off: it averages one camera's pictures over time. RTX 3070 Laptop, both at Medium, 1440 x 1632 per eye, one fight on stage 10: 72 of 72 pictures a second, the graphics card's time about the same as without (3.5 to 3.7 against 3.3 to 3.4 ms). A 3v3 there: 42 to 50 of 72 with ray tracing, a steady 72 with the other effects only.
- **Trying it without a headset**: on Windows Meta's XR Simulator works without being installed (`XR_RUNTIME_JSON` = its `meta_openxr_simulator.json`); its own `xrEndFrame` takes about 5 ms of a picture, and making the Vulkan device about 30 s. SteamVR's null headset picks the graphics card of the main screen and fails on a laptop whose screen hangs on the other one.

## The app on a Quest 3 (standalone)

Its own app (`org.psprecomp.vr`, "Dissidia 012 VR"), beside the normal Android game. Made for Quest 3 and 3S.

**For players: the Android setup app.** `DissidiaRecomp-Setup-android.apk` installed on the headset builds this app there, from the player's own disc image, as it builds the phone's app on a phone (docs/android.md). It knows a Meta headset by its maker (`Engine.HEADSET`) and asks nothing.

- **One core for both apps** (`libpsprecomp_core.a`, OpenXR compiled in). The headset's defaults are set only when the package is `org.psprecomp.vr` (`early_env` in `psp_android.cpp`); in the phone's app no headset code runs.
- **What only this app carries**: `apk/skeleton_vr.apk` (manifest `android/vr/AndroidManifest.xml`), `vr/libopenxr_loader.so` (Khronos' loader, pinned in `android/versions.json`) and `vr/gpu_driver.zip` (the Turnip driver, `android/vr/gpu_driver.zip` in the repository; how it is built: "Custom graphics driver on the Quest"). `release/build_android_sdk.py` puts them into the game part.
- **Which app is packed**: `PSPRECOMP_ANDROID_PACKAGE` (`org.psprecomp.game` or `org.psprecomp.vr`), read by `tools/android_build.py` and `setup/install.cpp`. On a PC with the release's Android part: `PSPRECOMP_ANDROID_PACKAGE=org.psprecomp.vr psp_build.py <work folder> --android ...`.
- The game's files are in `Android/media/org.psprecomp.vr/game`. A copy in `Android/data/org.psprecomp.vr/files/game` (the cable way below) wins over it.

**By cable**, with the headset in developer mode (`<work folder>` holds `disc0/` and `ms0/`):

```
python3 games/dissidia/tools/android_install.py <work folder> --apk dissidia-vr-quest3.apk --package org.psprecomp.vr --only disc0,ms0
```

It starts from the headset's app list, under Unknown Sources.

| Controller | Does |
|---|---|
| Left stick | Moves in a fight; D-pad in menus, the pause menu and our settings |
| Right stick | The camera. View 1: the game's own. View 2: left / right turns around the fight in 30 degree steps, up / down goes nearer / further, one step per push |
| Click the right stick | Camera re-center; in view 2 back behind your fighter at the normal distance |
| A, B, X, Y | Cross, Circle, Square, Triangle |
| Left / right trigger | L / R |
| Right grip, left grip | Dodge (R + Cross), dash (R + Triangle), in a fight only: in menus a hand that just holds the controller would confirm |
| Menu button, click the left stick | Start, Select |
| Click both sticks | Our settings menu, as on every pad |

The view is chosen in Settings > Display > VR > View (`vr_view` in settings.ini), not on a controller. Every input above can be changed in Settings > Controls > Controller Layout (`padmap::set_vr_pad` holds the defaults). The thumb rests are not used: a resting thumb would press them all the time. A Bluetooth pad works the same way with its normal layout; view 2's camera steps are made where all pads come together (`psp_vr::arena_stick`, called by `psp_event_loop.cpp`).

Holding the Meta button recentres. The game also does it by itself when it comes to the front, or when the headset corrects its place in the room (the head jumps), and the head is then more than 30 degrees or half a metre from forward (`[XR] head at ...` in the log). Flags go in `Android/data/org.psprecomp.vr/files/game/env.txt`; the log is `last_run.log` there, with one `[XR]` line every 5 seconds (frames per second and time per frame).

**Three pictures.** *Scene*: the fight, both eyes side by side, at the In Game render scale. *HUD*: the game's 2D over a fight (1440 wide, one cell per HUD part, coverage in alpha; only the parts drawn in that picture are copied and shown). *Panel*: a flat 1440x816 picture that stands in the room 4 m ahead; menus and videos fill it, and in a fight it holds only our own menus and messages. While our settings or a save dialog is open the game stands still, so the scene is not shown at all: a frozen world comes apart when the player looks around. For the rest of the runtime the panel is "the window", so overlays need no VR code. The game's 2D is told apart per draw (`vr_kind`) and drawn into the HUD picture by `vr_hud_issue` (`psp_ge_draw.cpp`).

**The fight HUD** is taken apart where the game draws it (`games/dissidia/runtime/vr_hud.cpp`; the game's side: `docs/battle-engine/camera-hud.md` there). The game's UI manager draws every sprite of a sheet with a pointer to its node, and the HUD object holds the nodes of its panels, numbers, icons and so on, so the owner of each sprite is known. Before a part's draws the module puts a NOP with the part's number into the display list; the renderer reads it (`GeState::mark`) and draws the part into its own cell of the HUD picture (`psp_vr::HudPart`, `vr_hud_issue`).

| Part | Where |
|---|---|
| Status panel, left and right (portrait, HP, EX and assist gauges; rows 156-272 of the game's picture, Feral Chaos's horns reach up to row 164) | Low, 20 degrees to the side, turned towards the player |
| Bravery, left and right (digits, popups, orb, BREAK) | 6 cm in front of its panel |
| Stage Bravery | Low, in the middle |
| Booster, accessory row and messages, left and right | To the sides at eye height |
| Timer | Up in the middle |
| Damage taken (HP hit numbers, "HIT!") | In the scene, at that side's fighter (`set_hud_spot`) |
| Lock-on ring; Bravery damage digits | Not the game's: our own solid shapes in the scene (`psp_vr_marks.cpp`), the ring (the same mesh as the flat game's Dissidia NT ring, `ge_draw_set_lock_ring_look`) at the game's lock point, each number where the hit landed, a little over half as large to the eye as in the flat game. The same in all three views; only a burst or a filmed scene keeps the game's own in the window. A number comes from the game's own request (`number_hook`: the right fighter, and only where the game shows one, in its colours), stands 0.8 m nearer to the viewer than the hit and is covered by what is nearer still. The ring is blended between two gameplay frames like the scene, and a picture gets the marks of its own display list (`GeInterpTag::seq`). The game's own are told by their textures (`ge_draw_add_vr_hud`) and left out |
| Tag team: overhead HP bar with number badge, name and Bravery, target lines, the light of an entrance | In the scene, over their fighter, in all three views: shapes made by `tagteam_hud.cpp` / `tagteam_fx.cpp` (`WorldMark::mesh`, letters and digits as outlines of the font), about as large as the flat game's. A target line is the flat game's arc (`LineArc`) as a band that always faces the viewer (`WorldMark::line`). With `lines_old()` the eye and the arrow stand there instead. The badge always has the number, not a friend's icon |
| Tag team: mini map | A part of its own (`MAP`), up on the right, over the messages; View 3: above the middle of the window. Turned to the way the player looks |
| Tag team: partner panels | Above that side's status panel, parts of their own (`TEAM_L`, `TEAM_R`) |
| Tag team: reserves, tag cooldown and hits, tag menu, notices | Drawn into the parts of the game's own HUD at the same rows (`tagteam_vr_pieces`: the notes, the Bravery numbers, everything else) |
| A summon: creature, name, fire and light | As the game's own camera sees them, about 4 m in front of the player (`Kind::Shot`, `ShotFlat`, `shot_matrix`). The creature is flat sheets, the fire real 3D placed right before the game's camera; drawn in the arena they came apart. `vr_hud.cpp` marks both |
| Everything else (attack names, banners, a burst's prompts) | The game's whole picture without the parts above, straight ahead. Nothing is left out. Subtitles are in it, so it stands a little before the nearest fighter ahead (0.9 of the distance, 1.5 to 7 m; 2.5 m with nobody there; `text_distance`), always equally large to the eye: text far before or behind the speaker hurts the eyes |

**HUD Size** (70 to 120 %) and **HUD Distance** (75 to 175 %) in Settings > Display > VR (`vr_hud_size`, `vr_hud_distance`) act on all these parts at once (`hud_sized`); the distance of "everything else" follows the fighters instead. A larger HUD also spreads outwards, so its parts keep clear of each other and of the middle; at 130 % the EX gauges left the eye's view. Distance alone changes how far away it floats, not how large it looks.

They float around the player and follow slowly when they turn. In the pause menu the split is off (`set_hud_split`) and the HUD picture stands whole on the panel's place.

The tag-team layer (`ge_draw_set_game_layer`) is 960 wide then: the left half holds what stands in the middle, the right half the sides. `vr_layer_pieces` copies its rectangles (`LayerPiece`) into the HUD picture's cells before it is shown. With the HUD in one piece (pause, banter) the layer is the ordinary 480 wide one on the panel, but the markers over the fighters stay in the scene. The red pulse at the screen's edges is left out in a headset.
`PSPRECOMP_VR_HUDLOG=1` lists what the HUD draws, its owner and its part; `PSPRECOMP_VR_LOG=3` every 2D draw of one picture in 30. With a headset `PSPRECOMP_FRAME_DUMP` also writes both eyes' and the HUD's picture, and `tools/vr_view.py` puts together what an eye sees.

The game clears depth between HUD parts (each part is masked by its own depth), so `vr_hud_clear` repeats those clears in the HUD's picture; without it one part cuts the next (missing Bravery digits, a cut pause menu).

**Menus in 3D** (Settings > Display > VR, `vr_menus_3d`, default on). Character Select and Quick Battle's Player Select stand in four depth steps:

| Layer | Distance | Holds |
|---|---|---|
| 0 | 4.0 m, the flat panel's place | Backdrop; with a question open also all that the question darkens |
| 1 | 3.7 m | Title, prompts, the character's picture |
| 2 | 3.4 m | Portraits, frame, name plate |
| 3 | 3.1 m | Name, level, logo, hand, the question's window |

- Each layer is an OpenXR quad, scaled to cover the same angle as the flat panel from the middle of the room. The difference between the eyes is about two headset pixels a step. A few centimetres at 4 m would be a quarter of a pixel.
- `vr_hud.cpp` marks the draws by sheet layout ([menu-sheets.md](../games/dissidia/docs/battle-engine/menu-sheets.md)); they go into the HUD picture, one cell a layer. A draw never goes behind a layer already used in the same picture, so nothing covers what the game draws later.
- On these two screens, as soon as any other sheet draws something, the picture follows the general rule below.
- **Every other menu** (all of the start menu's pages, Quick Battle's settings, Arcade, Labyrinth, Story, the page before a fight): its rows, text and hand share sheets, so they stay together, at the flat panel's 4 m, where our own rows (Tag Team Battle, Settings) are drawn too. The backdrop and the curve stand two steps behind, the title band and the silhouettes one step. The rule is general (`vr_hud.cpp` `behind()`): a menu whose first sheet fills the screen gets layers; which sheet stands behind follows from its box, with a short table for the exceptions.
- In the battle overlay the rule holds only while the fight has not begun (fight phase 0, `hud_up`): then the page before a fight is up, later the lists are the HUD's. The banners and choices after a fight stand in the arena, on the panel's place.
- **Title menu** (New Game, Load Game, Extras): taken apart (`vr_hud.cpp` `title_part`), and its white backdrop is left out (`kLeaveOut`). The player stands in a bright place with shallow water, turning crystals and drifting lights (`vr_title.cpp`); Chaos, Cosmos, their mirror images, the logo, the rows and the copyright line are pieces with a position and a turn of their own (`psp_vr::Piece`). The figures and the text are ink on white paper: the shader turns the paper see-through (`HudPart::ink`). The logo is thick: darker copies of it stand behind it (`Piece::depth`). Our own "Settings" row is drawn on the flat panel, so the panel lies in the plane of the game's rows here (`Room::panel`).
- **The place around the menus** (`psp_vr::Room`, `set_room`; drawn by `psp_vr_room.cpp` when a picture is shown): sky and water are one shader, crystals and lights a small mesh, all of it a function of time. The title fills it with its pieces; every other menu in layers stands in it with its own backdrop (`dissidia_vr_place`). It goes on from one menu to the next and goes dark within a second when no menu is drawn. The game's fade of the title gets a layer of its own in every picture whose backdrop was left out (`vr_kind`).
- The load dialog and our settings are full pictures of our own on the panel: while one covers it, no layers are shown behind (`overlay_opaque`), and the place around it is darker.
- A menu with a 3D model in its picture is flat (`no_menu_layers`), and so are videos and the pause menu.
- Why quads and not real depth in the eye pictures: a layer has 1158 pixels per unit of tangent, an eye picture at render scale 3 about 650, the headset 760 to 940. Text in an eye picture would be softer, and it would need the full scene pass.
- Cost, **calculated, not measured on the Quest**: four layers of 1.17 Mpx to copy instead of one, about 1.7 ms more, plus three more quads for the compositor. Only in menus; fights are unchanged.
- Limits: during a fade the outermost edge of the farther layers can show undimmed, a few pixels wide, when the head is off centre. A screenshot of the game's own picture is black in a menu with layers. Our own overlays (FPS, notices, settings) stay on the panel, on top.

**Pause menu.** While it is up (`set_flat`) the game's whole picture is flat on the panel, like the menus.

**EX Bursts** (`set_burst(on, window)`) play in view 3's window in every view; afterwards the chosen view comes back. The bursts are cut for a flat screen, with a camera that jumps, rolls and films from the floor. A seat in the burst's own scene was tried first and stayed uncomfortable or badly framed.

**Tag-ins and final hits** play in the same window, whoever did them: the game's own finish (battle phase 4) and the tag team's kill camera for an extra fighter, which runs inside the fight (`dissidia_tagteam_killcam`).

**The other scenes the game films** (the lines before a fight, the result) seat the player in the scene (`burst_seat`), in views 1 and 2: on the line from the fighter of the game's shot to the game's camera, 3 to 5.5 m from him, at the height of his chest, with a level horizon. Within a shot the place stays with that fighter; a new one is taken with the game's cuts. In the lines before a fight the game module says who speaks (`set_speaker`): the player sits in front of them, 20 to 90 degrees aside where no other fighter and no part of the stage is in the way (`seat_before`, `speaker_seat`), and stays there whatever the game's camera does. So view 1's comfort seat and view 2's arena are for the fight itself. The game films them from as low as 0.3 m. The game module hands over where the fighters stand and the floor under them (`set_men`), and the player's eyes are never less than `kEyes` (1.2 m) above it.
In a headset the near plane of the scene is a fifth of the game's 1 m: from a low camera the floor would end in a straight edge in front of the player's feet.
A weapon that is not in the hand stands sunk in the floor in these scenes; the game keeps it out of its own picture. A skinned piece that is nearly all under its fighter's floor is left out (`vr_sunk`). Seen with Lightning's gunblade; small specks of it can remain after a win.

**Flat effects.** Glows, flashes and sparks are flat sheets that the game turns to its own camera. Seen from elsewhere they would stand aslant or edge-on, beside the model they belong to. `vr_sheet` finds them (flat, blended, lying across the game's view) and `sheet_turn` turns each round its own middle to face the player's head, upright. Many effects also have a slightly changed projection, to win over what they lie on; `headset_matrix` keeps that step in its own depth range.

**3D sprites** (`GE_PRIM_RECTANGLES` with a projection: water drops, rings, EX spheres). They were divided by w on the way in and so all stood 1 m before the game's camera. Now each keeps its own w (`rect_w`) and `stand_sprite` puts it at its own depth, facing the player, in every view. A recording for the frame replay does this for both ends of a sprite's way (`rect_w_was`): with one end left at 1 m, the pictures between bring every sprite in from there 30 times a second.

**Depth on the Quest's chip.** The fragment shader writes `gl_FragDepth = gl_FragCoord.z` (`own_depth`, default on Android, `PSPRECOMP_VR_DEPTH`). Without it parts of a fighter, or all of him, were missing for seconds in Kain's burst: the chip skips blocks by a coarse depth of its own, and it was wrong there. Found by filming on the headset with it off and on; a desktop GPU does not show the fault.

**Things made for a flat picture.** A flat card in front of the game's lens that covers its picture (a tint, a flash) fills each eye's whole view (`vr_lens_card`). The last picture laid over the new one, a ghost trail in bursts, is left out: it cannot follow the head. (Its copy is also cut off at column 256 in the flat game: the game reads it past its width and counts on the texture repeating.) The game's full white flashes (start of a fight, start of a burst: a plain rectangle over the whole picture) are dimmed to 80 of 255 unless Comfort is off (`dim_flash`). Black fades stay as they are.

**View 3, the 3D Window** (`Mode::Window`). The game's own picture, camera and HUD as on a flat screen, also in bursts and summons, but with depth, in a window at the menus' place: each eye gets its own half of the scene picture (two quad layers in `psp_xr.cpp`). `window_focus` puts the window's plane a little before the nearest fighter, so nearly nothing comes out of it; `window_matrix` moves nearer and farther things against each other by the eye's place, and the head's (up to 0.4 m), so one can look a little around things. The ring and the Bravery numbers are our own shapes, as in the other views; HP numbers are the game's, as deep as the fighter they are at. **The HUD** is the 3D one, but placed around the window: panels under it, boosters and messages above it (`hud_part_place`); "3D Window HUD" puts it back on the screen (`vr_hud_around`). **Size:** "3D Window Width" and "3D Window Height", 50 to 200 % (`vr_window_width`, `vr_window_height`). The picture is never stretched: the shorter side decides the size of things and the longer one shows more of the arena. No dark edges, no steps: nothing moves but the picture in the window.

**Comfort** (Settings > Display > VR, `vr_comfort`): Full (1, default) = the resting view 1 below and dark edges; Dark Edges Only (2) = view 1 is exactly the game's camera, with dark edges; Off (0) = neither, and white flashes stay white. View 2 always rests and steps.

**Dark edges.** While the player's place in the world moves or turns, the edge of each eye's view goes dark. `note_motion` measures speed and turning (from 1.5 m/s or 10 degrees/s, full at 13.5 m/s or 120 degrees/s; in within 0.12 s, out in 0.35 s). Cuts, steps in the dark and the player's own head do not count, and there is none in bursts, menus or on the HUD. `edge_mesh` is a black ring around straight ahead, so it sits alike in both eyes although their fields of view are lopsided; at full strength it begins 33 degrees from the middle. It is drawn once per picture, after the 3D and before the first 2D draw (`vr_draw_edges`), in a render pass that is there anyway. At rest nothing is drawn. Cost on a desktop GPU at 3840x2176: about 0.1 ms at full strength, about 0.2 ms as a full-screen rectangle; not measured on the Quest.

**Refresh rate.** Settings > Display > VR lists every rate the headset offers (`XR_FB_display_refresh_rate`, saved as `vr_rate`); without a choice the headset keeps its own. No row when the headset does not say. The headset may hold another rate for every app (heat, or its Battery Saver, which Meta documents as "Lowered to 72 Hz": https://developers.meta.com/vr/essentials/battery-saver-mode): the request then still succeeds, and the row says "90 Hz (now 72)".

**Dynamic resolution.** Settings > Display > VR (`dynamic_res`, `PSPRECOMP_DYNAMIC_RES`), on by default: when the graphics chip makes a fight miss the headset's real rate, the scene's render scale drops in 0.1x steps and rises again when there is room (`psp_dynres.h`, `dynamic_scale_tick`). The headset's scene image keeps its largest size and only the used part is shown, so a step needs no new images. The HUD is not touched. In a headset it counts the graphics chip as the reason only above 92 % of a frame: at 80 %, the desktop's value, a Quest 3 fell from 2x to 1.2x without a frame gained. The engine part comes from branch `features-plan`, where the flat game has it too.

**View 1** (`rest_seat`). With Comfort at Full the player sits at the game camera's distance and height behind the fighter, and beside him as in the game (at most 15 degrees), but the heading rests: it follows the game's camera in dark steps when that is more than 25 degrees off, at most every 0.7 s. Distance and height are smoothed (0.6 s), which takes out the shake. Without a known fighter or at the other two Comfort levels it is exactly the game camera's place and heading, with a level horizon.

**The stick in an attack or a dodge.** The game takes the stick through its own camera into the world (`+0x550`) and measures the angle to the opponent: for an attack in `FUN_08849B50` (under 90 degrees is towards), for a dodge in `FUN_08B2D84C` (under 45 the hop at him, over 135 the step back, else along the stick). Views 1 and 3 stand about where that camera stands and need nothing. View 2 may have the opponent between the player and their fighter. With Settings > Display > VR > View 2 Attacks and Dodges (`vr_own_directions`, on by default) `own_direction` (`input.cpp`) sets the direction right before each of the two functions decides: in an attack up is towards the opponent, down (and straight to the side) away from him; a dodge goes where the player pushes as they see it. For an attack the angle alone does not always decide (an opponent very close or far above), so `pick_attack_hook` also writes the direction bits the function leaves at its context `+0x78`: `0xA2` towards, `0x144` away. An attack chosen in a chase (`0x08AB42C4`) asks the pad for up and down instead; there the held stick answers. Online these words must be the same on every machine, so there the stick itself is turned before it is sent (`attack_turn`, `attack_stick`, for 0.7 s after Circle or Square and during a move; a dodge gets the plain view turn). Off: the stick only follows the view (`stick_turn`), as for walking. The log has a `[VRDIR]` line for each of the first 400 attacks and dodges. A battle recording holds the stick, not the corrected direction: one made in view 2 can play back differently.

**View 2.** The arena from outside, always from behind the player's fighter: the heading runs from the fighter to the lock-on target (`face_target`; both come from `camera.cpp`, `set_duel`), 10 degrees aside so that he does not hide the target. The view turns about the middle of the two, but never more than 4 m from the player's fighter (or he would swing out of sight with a far target); it follows that point slowly. The heading never turns by itself: a new target, or one more than 25 degrees off (at most every 0.7 s), is a step in the dark; a new target within 25 degrees of the view is taken without one, and several new targets within 0.7 s make one step. A recording for replay leaves out what the viewer's place does not see (`rebase_camera`), so after a change of place the scene stays dark until a recording made for the new place is shown, and a new speaker's seat is taken with the first such recording (`made`, `show_made`). The left stick of every pad is turned to match in `dissidia_camera_turn`, the same place the free camera uses, so online play sends the turned stick. **Tag-ins:** views 1 and 2 show the newcomer's close-up and lines in the 3D window, then return to the fight (`set_burst`'s `window`). **Victory:** from the final hit on, a camera held after a lost lock-on is let go (`filmed` in `camera.cpp`), or the winner's scene would be filmed from the old place. While the fight is held (a summon's cut-in, the pause menu) the game does not run its camera and `set_duel` falls silent for seconds: the last fighter and target count until the game module says `end_duel`. (Judged by silence, view 2 would go to the middle of everyone on stage during a summon and jump back after it.) The view never turns by itself while the fighter is in a move of its own (`set_duel` busy: `camera.cpp` `in_own_move`) nor 0.25 s after. Without a lock-on target it stays within 4 m of the player's fighter too, on the side of the others.

**When a view steps** (views 1 and 2). A new target: at once, but not while the enemy list is open (`dissidia_lock_choosing` in `lockhold.cpp`; with `PSPRECOMP_LOCKON_OLD=1` also up to 0.25 s after an L tap, because two taps pass over other targets before they end on the closest enemy). The same target, or the game's camera in view 1, more than 25 degrees off: when it has come to rest (`time_to_turn`: under 10 degrees in 0.2 s) or after a second, so that an enemy running past is one step. `PSPRECOMP_VR_LOG=1` prints a `[VRSTEP]` line with the reason for each; `PSPRECOMP_VR_LOCKTAP_OLD=1` and `PSPRECOMP_VR_TURN_OLD=1` switch the two waits off.

**Culling.** Each world draw is tested against what both eyes see (`vr_culled`); a mesh's box is measured once. In the test fight about 2,100-2,600 of 3,560 draws are left out. The game's own stage culling stays off (`PSPRECOMP_VR_NOCULL`), since it knows only the game's camera.

**Sharpness.** An eye's picture has twice the rows of the game's shape (`kTallness`): 960x1088 per eye at 2x.

**How it works.** `runtime/src/vk/psp_xr.cpp` makes the Vulkan device through OpenXR, waits in `xrWaitFrame` where the window would wait for vertical sync, and gives `psp_vr` each eye's pose and field of view. Every render target remembers the pose it was drawn with, and the picture is submitted with that one, so the headset can correct a late frame. Touch controllers act as a virtual SDL gamepad. Both views keep the horizon level: the game camera gives place and heading, the head gives the rest.

**Build.** `-DPSPRECOMP_OPENXR_INCLUDE=<folder with openxr/openxr.h>` (default: the headers in `runtime/third_party/openxr`); empty leaves all of it out. The app also needs `android/vr/AndroidManifest.xml` (`make_skeleton.py --manifest`) and `lib/arm64-v8a/libopenxr_loader.so`; both header and loader are in Khronos' `openxr_loader_for_android` package (used: 1.1.65). The loader is opened at run time.

**Measured on a Quest 3** (72 Hz, so 13.9 ms per frame; one repeatable CPU fight, about 3,900 draws; GPU times include the headset's own compositor):

| Build | Frames/s | GPU ms |
|---|---|---|
| First version, each eye drawn on its own | 41-46 | 21.7 |
| Both eyes in one instanced draw | 51-53 | 17.8 |
| ... and two layers instead of one 3360x1760 picture | 60-68 | 13.8-15.2 |
| the same at render scale 1.5 | 65-67 | 14.0 |
| the same at render scale 3 | 50-55 | 17.5 |
| ... with twice the rows, no culling | 55 | 17.1 |
| ... and culling (now) | 60-68 | 13.8-15.2 |
| the same at render scale 1.5 | 69 | 12.9 |

The rows below "two layers" and above "twice the rows" are from before the taller pictures.

A draw is culled before it is prepared, the draw key is hashed in four chains, and in-between blending only copies bones for skinned draws. Against doing none of that: about a quarter less render-thread time in the simulated headset on the PC (12.4 to 9.3 ms per picture); on the Quest (view 1, 90 Hz, 1v1, one run each) the display list went from 7.8 to 6.8 ms and all work per picture from about 9.5 to 8.9 ms, frames/s unchanged at 87-88. **Every number above comes from scripted fights at about a quarter of the game's speed:** `PSPRECOMP_TEST_SCRIPT` paces the game's steps by pictures (one in 8 at an unlocked frame rate, 8 a second at 67 pictures/s instead of 30). Pictures with a game step are the slow ones (18-22 ms against 11 in a 3v3), so real play is slower than these rows. Measure speed with `PSPRECOMP_L30_PACE=clock`. At real speed a 3v3 in view 3 at 72 Hz ran at about 55 pictures/s at scale 3 (chip 16-16.7 ms) and about 60 at scale 2 (13.2-13.9 ms), one run each on 24 Dec. After the evening's work: 56 and 61 at scale 3, 63 at 2.5, 63-64 at 2 (four runs).

**Late pictures in a 3v3 (fixed).** The vertex buffer ran full every 10-11 pictures and the renderer then waited for the chip (`glFinish`), 22-30 ms instead of at most about 13. With Vulkan it now takes a fresh buffer (`ring_orphans`, `take_spare`). 95 % of the pictures are done within 14 ms (25 before); 14-53 come too late in a run of about 300 (97 before). Since then the chip is the limit at 2.5x. 3v3 at real speed, 72 Hz, fight part, one or two runs each:

| View, render scale | Before | After |
|---|---|---|
| 2, 2.5x | 57-64 | 60-69 |
| 3, 2.5x | 59-61 | 62-69 |
| 2, 2x | about 63 | 69-72 |
| 1, 2x | not measured | 70-72 |
| 2, 2x at 90 Hz | not measured | 68-85 |
| 2, 2.5x with dynamic resolution | not measured | 66-72 |
| 1, 2.5x with dynamic resolution | not measured | 63-67 |
| 3, 2.5x with dynamic resolution | not measured | 66-72 |

**Resolution per refresh rate, with the stage effects** (3v3, view 2, moving CPU fighters, 45 s runs, last 30 s counted; "work" = processor time per picture; Meta's driver, dynamic resolution off unless named; one run a line, more where a span is given):

| Rate, scale, stage, effects | Frames/s | Chip ms | Work ms |
|---|---|---|---|
| 72 Hz, 3x, Order's Sanctuary, off / Low | 71.7 / 70.9 | 6.2-11.5 / 7.0-11.5 | 10.9 / 11.9 |
| 72 Hz, 3x, stage 4, off / Low | 71.4 / 71.2 | 7.3-11.4 / 5.4-11.7 | 11.8 / 11.8 |
| 72 Hz, 3x, stage 19, off / Low (two runs each) | 66-70 / 62-66 | 2.7-13.4 / 2.7-15.4 | 13.7-15.0 / 14.7-15.6 |
| 72 Hz, Automatic with dynamic resolution, Order's Sanctuary | 71.5 | 6.9-12.0 | 11.9 |
| 80 Hz, 3x, Order's Sanctuary, Low | 74 | 7.3-12.2 | 13.3 |
| 90 Hz, 2.5x, Order's Sanctuary, Low | 78 | 7.8-11.0 | 12.8 |
| 120 Hz, 1.5x, Order's Sanctuary, off / Low | 87-101 / 77-95 | 4.7-9.2 / 4.8-9.9 | 9.9-11.5 / 10.6-12.6 |

The processor is the limit, not the resolution: above 72 Hz a heavy 3v3 misses pictures at any scale. Runs of one setup differ by up to a fifth (every fight differs, and the battery stood at 42-45 C); the effects at Low, the mini map and the target lines are within that (the last two switched off by turns at 120 Hz: 96-104 frames/s in all three setups).

In the headset dynamic resolution goes down by a fifth at most (2.5x to 2x). Without that floor it fell to 1x, because the chip lowers its clock when it has less to do and its time per picture hardly changes. Left over: single pictures of about 40 ms in some runs with the headset at 44-45 °C (cause not proven, heat management suspected). About 5 s into a 3v3, when the other fighters are created, one picture takes about 44 ms and the two that load their assists' models about 30 ms.

**Fighters entering (fixed: 98 to 44 ms).** For every fighter or assist it creates, the tag team compares all 24 MB of game memory before and after. Each time it took a fresh buffer (a page fault per 4 KB) and searched word by word: 20 ms a fighter on the Quest. `games/dissidia/runtime/ram_copy.h` keeps the buffer, compares block by block, and the battle setup touches it while the game still loads: 7 ms a fighter.

**Kept matrices.** The matrix for one eye is worked out again only if the projection, depth range, eye or place changed (`scene_matrix_kept`); the inverse for the sheets is kept the same way (`sheet_turn`). About 1.5 % of the render thread.

**Tried without gain, not in the code:** joining draws that differ only in their matrix by applying it on the processor (a quarter fewer draws, the same time), and remembering which draws belong together for the pictures between two game steps. Both stayed within the measuring error of 0.1 ms.

**Strips drawn one by one (fixed).** On Android `glMultiDrawArrays` (`include/psp_gl.h`) was a loop over `glDrawArrays`, also with Vulkan: the stage pass of a 3v3 was 1300-1600 draws of one 4-vertex strip each, where a PC makes about 60 calls. The Quest's chip pays for every draw, whatever its size. Now the Vulkan layer gets the whole batch (`g_psp_multi_draw`) and makes one indexed draw of it (`join_segments`, `PSPRECOMP_VK_JOIN=0` = off). 3v3, 72 Hz, fixed 2.5x, old and new way by turns within one run (`PSPRECOMP_VK_AB=150,multi`), one run a view:

| View | Chip, ms per picture | Work, ms per picture |
|---|---|---|
| 1 | 10.46 -> 8.06 | 9.76 -> 9.11 |
| 2 | 10.31 -> 8.01 | 9.96 -> 9.30 |
| 3 | 12.26 -> 8.19 | 11.23 -> 10.43 |

`VK_EXT_multi_draw` alone gives little; the joining does it (10.83 -> 8.24 with only that switched).

**The HUD between two game steps** is not drawn again: the headset shows the last picture of it once more (`vr_hud_keep`, `keep_hud`; `PSPRECOMP_VR_HUD_KEEP=0` = off). Its pixels only change when the game steps (24 pictures in a row compared). Chip 0.6-0.8 ms, work about 0.25 ms less per picture (three runs, one a view).

With both, 3v3 at a fixed 2.5x, one run each, fight part: 90 Hz 85-89 (view 1: 87-89, view 3: 84-90) frames/s; 3x at 72 Hz: view 2 69-72, view 3 71-72.

Where the chip's time went before the strips were joined (view 2, parts left out by turns, about 10.3 ms): the first scene pass 4.0 ms, half of it pixels and half the draws themselves; the later scene passes 3.5 ms, 1.4 of it pixels. Writing the depth in the pixel shader (`PSPRECOMP_VR_DEPTH`) costs nothing measurable.

**Foveation (tried: slower, not in the code).** The Quest 3 does not track the eyes, so only a fixed sharp middle is possible. A density map of our own (`VK_EXT_fragment_density_map` on ordinary images; full up to 35 degrees from the lens' middle, half to 46, a quarter beyond) on every pass of the scene, 3v3, view 2, 72 Hz: chip in the fight 16-20 ms against 13-16, frames/s 47-58 against 58-70 at 2.5x and 45-54 against 62-72 at 3x (three pairs of runs, every fight differs). A map that asks for full sharpness everywhere costs the same extra (15-19 ms), so the price is the map itself, on a picture that is loaded and stored several times, and fewer worked-out pixels do not win it back. Meta's own map only fits a renderer that draws straight into the headset's image. Worth another look only if the scene is ever drawn in one pass.

A binding left over from the glow pass made the Vulkan layer copy the whole picture 4-6 times a picture in heavy fights (`ge_texture_release`).

A second thread records the Vulkan draws (`vk/vkgl_record.h`, `PSPRECOMP_VK_HELPER`): 0.7 ms less work per picture in a 3v3. The `[XR]` line shows the spread (p50, p95, longest, how many missed their slot). The highest performance level (`PSPRECOMP_XR_BOOST`), the game's own stage culling, Soft Focus off and less texture filtering made no difference beyond the run-to-run noise (about 4 frames/s). Defaults: [Quality presets](GRAPHICS.md#quality-presets), "In a headset".

### Frame replay in a headset

A fight runs the game's own 30 frames a second; the graphics chip makes the pictures between them from a recording (`docs/GRAPHICS.md`, "Frame replay"), each with the head where it is when that picture is seen. What the headset adds:

- **When.** `xrWaitFrame` runs on a thread of its own (`psp_xr.cpp`, `Waiter`), so the render thread can process a display list meanwhile. When it returns, one picture is made (`psp_replay_run`). `shown_at` turns the headset's time into ours by the waits that ended in time; one after a hitch says nothing about the distance between the clocks.
- **Where.** A recording keeps how every draw is placed (`VrPlace`: scene, sheet, mark, own camera) instead of its matrices. For each picture `vr_take_eyes` works out the matrices of both eyes for all places (up to 800; a 3v3 needs 300 to 525, nearly all of them sheets) and writes them into a table on the chip, from which the blend program copies them (job kind 5). A picture with more places is drawn once and not replayed.
- **HUD.** The recording also keeps which target and HUD parts it drew (`VrTake::frame`, `parts`): one or two newer recordings may already be in the same ones when it is shown (`take_show`). The game module's layer is not in the recording, so `vr_layer_pieces` adds it each time the recording was drawn, never before.
- **Marks** (ring, bars, numbers) go from their place on the game frame before to the present one.
- **Culling** while recording leaves room at the edges, since the head may turn before the recording is used up.

The strength of outlines, the side of target lines that faces the viewer and see-through walls are those of the recording (30 a second). The screen effects are replayed too: each eye's camera, its inverse, projection and the matrix for the reflective triangles are five more places (`VrPlace::fx`), and the effects' directions and lights are kept in the world and turned by them on the chip (`take_eye_uniform`, job kinds 10 to 12). `PSPRECOMP_TAKE_CHECK` finds no more difference with effects than without. `PSPRECOMP_VR_REPLAY=0` turns it off in a headset only.

Simulated headset on the PC (GTX 1660 Super shared with other work, 72 Hz, fights at real speed):

| | Without | With replay |
|---|---|---|
| 1v1 | 19 pictures/s | 72 |
| 3v3 | 13-17 | 72 |
| Processor work per picture, 3v3 | 48-50 ms | 0.9 ms, and 7 ms for each of the 30 lists |

The 1v1 runs were of different views (without: view 2, with: view 1).

Quest 3 (3v3 with fighting CPUs, view 2, Order's Sanctuary, stage effects Low, one run of 45 s each):

| | 72 Hz, 2.5x | 120 Hz, 1.5x |
|---|---|---|
| Without: pictures/s, pictures that took too long | 70.6, 10 % | 101, 76 % |
| With replay | 70.6, 1 % | 107 (91-119), 10 % |

A display list costs the render thread 9-10 ms either way, but is processed 30 times a second instead of 70-105. From the game's step to its picture on the display: 40-57 ms with replay (`delay` in the `[REPLAY]` line); not measured without. A 3v3 needed up to 525 places.

### Foveation with a shading rate image

Settings > Display > VR > Foveated Rendering (`vr_foveation`: Off, Low, High; default Off): outside a sharp middle the chip works out one colour for 2x2 pixels, farther out for 4x4 (`VK_KHR_fragment_shading_rate`, `rate_image` in `vkgl_core.cpp`). Low is sharp to 40 degrees from the lens' middle and 2x2 to 50, High 35 and 46. `PSPRECOMP_XR_FOVEATION=<t1>,<t2>` sets the two angles as tangents (High is `0.7,1.04`). It works on Meta's driver and on Turnip, also when drawing straight to memory, and on desktop chips (blocks of 8x8 or 16x16 pixels, as the driver says). Only the scene's picture for both eyes has it; HUD panels, menus and view 3 do not.

**What stays at full rate** (`Batch::vr_fine`, `vkgl::set_full_rate`): marks that stand in the scene, fighters, and textures with holes. In a coarse block the texture coordinate may lie outside the shape, which gave black specks on thin scenery, a dotted fur collar and rough numbers. The game has the alpha test on for walls and floors too, so the texture's own alpha decides whether it has holes.

**Depth.** On the Quest the pixel shader writes its own depth ("Depth on the Quest's chip"). In a coarse block that is one depth for all its pixels, and a full-rate draw over the same floor then won on some rows and lost on others: dark stripes. Coarse draws therefore use a second pixel shader without that line (`Program::fs_shared`); full-rate ones, fighters among them, keep it. A desktop shows the fault with `PSPRECOMP_VR_DEPTH=1`.

3v3, Meta's driver, 90 Hz, 2.5x, fixed size, High, off and on by turns within one run (`PSPRECOMP_VK_AB=150,rate`), chip time per picture:

| Run | Off | On |
|---|---|---|
| View 2 | 7.89 ms | 7.68 ms |
| View 2 | 8.36 ms | 7.90 ms |
| View 1 | 8.40 ms | 8.08 ms |
| View 1 | 8.78 ms | 8.73 ms |

About 0.26 ms, 3 %. The whole work per picture does not change measurably (-0.16 to +0.12 ms, each +-0.16 to 0.28), so no more pictures per second are to be expected at these settings. With everything coarse, faults included, it was 0.6-0.85 ms on either driver. Not measured with Turnip since the full-rate rules.

### Space Warp

Settings > Display > VR > Space Warp (`vr_space_warp`; without a choice of the player's it is On from 90 Hz on the headset itself, Off below and on a PC, `space_warp_default`; the row is there only when the headset's software has `XR_FB_space_warp`): the game draws half of the headset's pictures and the headset makes the others. For that it gets, beside the picture, one that says how far each point moved since the picture before (clip space with y upwards, also in Vulkan; now minus before, 16-bit floats) and one with the depth, both in the size the headset asks for. `xr_motion` in `vkgl_core.cpp` draws them after the scene; `psp_xr.cpp` hangs them on the projection layer. The HUD's layers are not touched.

- **The world**: from the scene's depth and the two views, one triangle over the picture. The game's depth runs backwards within its own range (0.763 to 0.153), noted per recording.
- **What moves** (fighters, weapons, moving stage parts): drawn again with this and the previous game step's matrices (`note_mover`). Frame replay already keeps both. When the picture before came from an older recording, its place is extrapolated, so a skipped game step makes limbs wrong for one picture.
- **Not covered**: see-through things (beams, sparks, the lock-on ring) write no depth and take the motion of what is behind them.
- **No motion is sent** after a cut (over 1.5 m or 20 degrees in one picture), in a fade, in view 3, in menus and without frame replay. The headset then shows the pictures as they are.
- The game clears the depth after the fight, for its 2D. In a headset the HUD has its own buffer, so that clear waits for the next pass that uses the depth (`vkgl::clear_late`); this also saves a pass. `PSPRECOMP_VR_CLEAR_OLD=1` clears at once.
- Dynamic Resolution aims for half of the refresh rate while it runs. The headset halves the game's rate by itself as soon as it gets motion (`xrWaitFrame`, `predictedDisplayPeriod`).

3v3 on a Quest 3 at 72 Hz, 2.5x: 36 game pictures a second, 16 ms of chip time each, 4 of them for the motion (58% of the time there is), against 11.4 ms and 72 pictures (82%) without. The game's step reaches the display 10-20 ms later.

Presets (Automatic) by refresh rate, 3v3 in view 2, Dynamic Resolution on, battery at 43 C:

| Rate | Space Warp | Render scale, at most | It went down to | Game pictures/s | Chip time per picture |
|---|---|---|---|---|---|
| 72 Hz | off | 3x | 2.6x | 70.5 of 72 | 11 of 13.9 ms |
| 80 Hz | off | 2.5x | 2.2x | 78.4 of 80 | 10 of 12.5 ms |
| 90 Hz | on | 3x | 2.9x | 45 of 45 | 16 of 22.2 ms |
| 120 Hz | on | 2x | 1.6x | 60 of 60 | 12 of 16.7 ms |

At a fixed scale: 90 Hz with it 3x holds; 120 Hz with it 2x holds, 2.5x gives 55-60 of 60. Without it 72 Hz at 3x 65-72, 80 Hz at 2.5x 75-80, 90 Hz at 2x 86-90, 120 Hz at 1.5x 107-120.

The motion's direction shows in a film of the headset (`screenrecord` holds the pictures it made itself too): run in view 1 and look at the ground near the feet. Even steps are right; back and forth is the wrong sign, stop and go is no motion. `PSPRECOMP_XR_WARP_SCALE` gives all three.

Check: `PSPRECOMP_XR_WARP_TEST=<folder>,<first>,<number>` keeps pictures and their motion, also without a headset that can do it, and `tools/warp_check.py <folder>` moves each picture along the motion and compares it with the next. Set the game to 72 fps for it: at a higher setting the test fight runs faster than real time and skips game steps.

### Custom graphics driver on the Quest

The app can load a Mesa Turnip driver instead of Meta's (Settings > Drivers, `psp_gpu_driver.cpp`; no root). The APK must carry libadrenotools' four hook libraries next to `libmain.so` (`libmain_hook`, `libhook_impl`, `libfile_redirect_hook`, `libgsl_alloc_hook`). The ready-made community builds do not run on the Quest. `android/vr/turnip-quest3.patch` (against Mesa 26.3.3) changes three things:

- **Memory calls** (`tu_knl_kgsl.cc`): Horizon OS denies `GPUMEM_ALLOC_ID` to apps; the `GPUOBJ_*` calls are allowed. From github.com/Jbbrack03/Quest-3-Turnip-Driver (MIT).
- **Unknown window buffers** count as linear (`u_gralloc_fallback.c`). Same source.
- **Pictures shared with the compositor** (`tu_image.cc`). Meta's compositor makes the headset's images with Qualcomm's driver and hands them over as an opaque fd, so both drivers must place everything alike. The pixels and the compression table are the same byte for byte, but Qualcomm puts the pixels of all layers first, then the table, then 5,300 bytes of its own; Turnip puts the table first. Unpatched, the headset shows a scrambled picture with black holes, while the game's own self-test passes. Images made with `MUTABLE_FORMAT` still differ (Qualcomm: linear, rows aligned to 64 bytes); the game shares none.

Build: Mesa's tarball with the patch, NDK r27, `meson setup b --cross-file <aarch64-linux-android29> -Dplatforms=android -Dplatform-sdk-version=34 -Dandroid-stub=true -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl -Degl=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=false -Dglx=disabled -Dllvm=disabled -Dvulkan-layers= -Dbuildtype=release -Dstrip=true -Dcpp_rtti=false`, then `ninja -C b src/freedreno/vulkan/libvulkan_freedreno.so`. The driver goes with a `meta.json` (`name`, `driverVersion`, `minApi`, `libraryName`) into `files/gpu_drivers/<id>/` of the app; `PSPRECOMP_GPU_DRIVER=<id>` picks it.

**In the app.** The headset's APK carries the driver as `assets/gpu_driver.zip` (`meta.json`, `vulkan.turnip.so`, Mesa's licence; 3 MB). At start `psp_gpu::install_bundled` unpacks it into `files/gpu_drivers/<name>/`, again only when its `meta.json` changed, so count `packageVersion` up with every new build and leave `name` as it is (the saved choice goes by it). Settings > Drivers > GPU Driver then offers it beside the headset's own, and leaves out the download list. Not chosen by itself. The game sets `TU_DEBUG=sysmem` on this chip (`direct_drawing`).

Check after a new Mesa or a headset update: `android/vr/turnip-share-test.c`, run in `adb shell` with the driver's path. Each driver draws into a picture the other one reads; the lines with `flags 0` must say 100 %. It needs neither the game nor the display.

`TU_DEBUG=sysmem` makes Turnip draw straight to memory, `gmem` in tiles. 3v3, 2.5x, 90 Hz, fight part, chip time per picture (every fight differs):

| Driver | View 2 | View 1 |
|---|---|---|
| Meta's | 9.1-9.6 ms (4 runs) | 7.5-9.5 ms (1 run) |
| Turnip, own choice | 8.4-9.0 ms (2 runs) | - |
| Turnip, straight to memory | 7.4-8.0 ms (3 runs) | 7.3-7.6 ms (1 run) |
| Turnip, tiles | 9.7-10.3 ms (2 runs) | - |

Other switches, in a fight that stands still (2,140-2,170 draws, view 2, 2.5x, 90 Hz; runs of one setup differ by up to 0.65 ms): Meta's driver 9.3 ms; straight to memory 7.5-8.0; the driver measuring each pass itself (`TU_AUTOTUNE_ALGO=profiled`) 7.2-7.8, no real difference; narrower barriers (`PSPRECOMP_VK_SYNC=narrow`, 7.5; Meta's driver 9.3) and a less careful coarse depth (`disable_conservative_lrz=true`, 7.6), none either; tiles with concurrent binning (`gmem,forcecb`) 9.9, slower. Without the depth write in the pixel shader (`PSPRECOMP_VR_DEPTH=0`) 6.6-7.8 against 6.8-7.3 with it (three runs each, taken in turn): no gain, so it stays on for both drivers. (It is there because parts of fighters went missing with Meta's driver; one EX burst filmed with Turnip and without it was complete.)

A density map needs tiles, so it does not go together with drawing straight to memory; the shading rate image above does.

Checked on the headset with Turnip: six minutes of 3v3 at 90 Hz (about 7.4 ms per picture, Meta's driver about 9.0; no crash, no heat warning, battery 41 °C at the end), an EX burst, menus, entrance, settings, and the headset put to sleep and woken twice in a fight. Not checked: play of an hour or more, a real driver crash on the headset (the fall back to the headset's own driver is covered by `tests/test_gpu_driver.cpp` only).

**Checked** in Monado's simulated headset: boot, menus, settings, fights in both views. On the Quest: start, title screen, both views in a CPU fight.

**Walls in the way.** Views 1 (at rest) and 2 stand where the game's camera does not, so in a stage with rooms (Pandaemonium, Old Chaos Shrine) a wall can stand between the player and the fight. Such walls become see-through: `psp_vr::sight` gives the player's eyes and the chests of the fighter and his target in the world, `vr_fade` (`psp_ge_draw.cpp`) sends the few draws that lie near those lines to the flat game's own wall fade (`vb_fade_factor`), which also looks 2.5 m above the fighter's chest. All others stay on the fast path; on the Quest it costs nothing that can be measured (3v3 in Pandaemonium, 2.5x, 90 frames/s). `PSPRECOMP_CAM_BLOCKER_FADE=0` turns it off.

**Online.** Tested with two copies of the game on one PC, one in a simulated headset: 1v1 (views 1 and 2, a rollback forced every 7 frames), 2v2, 3v3 and a free-for-all with rollback; every check of the two copies agreed. Monado's null compositor runs at 20 pictures/s, which slows the lobby's menus until the test walk misses its presses: a copy of `monado-service` with that constant (50,000,000 ns) set to a 72nd of a second is used, and `--ff 0` where the walk still outruns the headset.

**Known limits.** The HUD and the panel are always in front, also when a fighter comes nearer than they are.

## The two views

| | 1. Game camera in stereo | 2. Arena in front of you |
|---|---|---|
| Fighting | As the game frames it: fighter near, foe ahead | Both fighters always in sight, smaller; keeps its direction |
| EX Burst, summons, intros | Work as made, dramatic close-ups | Framing is lost: small fighters in a tunnel |
| Comfort (expected, not tested) | The view moves without you: chases, shake, cuts, lock-on turns | Only slow drift after the fight |
| Lock-on ring, damage numbers | About right | Wrong place: placed with the game's camera |
| Hidden stage objects | Only when you turn your head | All the time, needs the culling hook |
| Work | Less | More |

A likely end state is a mix: view 2 for fighting, and cinematics on a large flat screen or in view 1. A headset has to decide it.

## Answers

**1. Stereo.** Yes. The list is walked once and every *batch* is drawn twice, into the left and right half of a double-width target. Walking the list twice is unsafe: its FINISH / SIGNAL callbacks run game code.
One matrix per eye corrects the clip position, so GPU- and CPU-transformed draws need no special case. `vr_kind()` in `psp_ge_draw.cpp` sorts the draws:

| Draw | Placement |
|---|---|
| Not into a displayed buffer (glow / blur chain), or 2D that samples a render target or covers the whole picture (fades, dims) | Unchanged in each eye |
| Full-viewport perspective 3D while the game reports a fight (`ge_draw_note_scene_view`) | World, per eye |
| Everything else: HUD, menus, videos, model previews | Flat panel, 4 m away |

In a fight frame at depth (960 px per eye) the measured offset is sky 6 px, altar 4, fighter 0, HUD -3: the right order.

**2. Head tracking.** Yes, at draw time only. The pose enters `psp_vr::eye_matrix`, which reads the game's matrices and writes only shader uniforms; nothing goes back into game memory. Not checked by a two-copy online fight yet (plan, task 3).
The game camera pitches down, so a head turn must be applied about the world's up axis: the prototype turns about the camera's, and the horizon tilts.

**3. Frame rate.** Measured in a still 1v1 fight, Vulkan, Radeon RX 7900 GRE (the monitor held it at 60 fps, so these are costs per frame, not a run at 90 Hz):

| Per eye | GPU, one view | GPU, both eyes | CPU for the list, one view / both |
|---|---|---|---|
| 1920x1088 | 0.63 ms | 1.29 ms | 1.84 / 2.05 ms |
| 2880x1632 | 0.86 ms | 1.76 ms | 1.95 / 1.82 ms |

3,609 draws become 7,039. The budget is 13.9 ms at 72 Hz and 11.1 ms at 90 Hz, so PC VR has plenty of room.
Standalone is an **estimate**: the RP6 needs about 6.4-7 ms of GPU time per frame today (VULKAN_PORT.md), so two eyes would take about 13-14 ms. That is the whole 72 Hz budget and over it at 90, before the headset's own work. It needs a lower resolution, multiview or foveation.

Gameplay stays at 30 Hz: drawn-only frames in between are already interpolated (`games/dissidia/docs/frame-rate.md`), and the pose is read at the start of every list, so it can be new in each of them. The frame-rate setting steps by 30, so 72 Hz needs the unlocked mode paced by `xrWaitFrame`.

**4. Culling.** Yes, the game hides what its own camera does not see: 25-45 of the test stage's 77 objects were shown in a fight. Turn the head, or use view 2, and whole pillars are missing. `PSPRECOMP_VR_NOCULL=1` hooks the stage's test and brings them back (seen in one run with a still camera).
Effects are riskier: out of view some are *paused*, which changes how long they live. Offline VR should report "in view" like online battles already do. Functions: `games/dissidia/docs/battle-engine/camera-hud.md` 2.1.

**5. Screen effects** (from the code, not run in stereo).

| Effect | In stereo |
|---|---|
| SSAO, contact shadows, screen-space reflections | Wrong: `psp_screenfx_run` takes one projection for the whole target. Must run per eye |
| Ray-traced shadows / reflections | Same, and one ray pass per eye. Off by default in VR |
| The game's own glow / blur | Works: each half samples its own half |
| Raised surfaces, grass, trees, crystals, hit marks, water, air | Work, one draw for both eyes. The VR variants of their shaders are patched at run time (`psp_ge_shader.cpp`) |
| Motion blur | Off in VR: uncomfortable |

**6. Comfort.** Cameras that move by themselves: lock-on turns, chase, hit shake, hit close-ups, EX Burst, summons, intro and victory scenes, kill cam. `camera.cpp` already knows most of them: battle phase (`*0x089D6A10 + 72`: 0 intro, 3 fight, 4 finish), `dissidia_tagteam_exb_running()`, the shake added in the second SetEye.
Proposal: no shake in VR, a short fade at cuts, and cinematics on a big flat screen by default with "immersive" as an option.

**7. OpenXR.** Through `XR_KHR_vulkan_enable2` on the Vulkan renderer only: the runtime creates our instance and device (`vk/psp_vk_context.cpp`), gives us swapchain images, and paces frames (`xrWaitFrame`, `xrBeginFrame`, `xrEndFrame`).
Quest standalone, Windows and Linux; not the OpenGL path. Dependency: the OpenXR loader (Apache-2.0), behind the CMake option `PSPRECOMP_OPENXR_INCLUDE`, default empty: no loader, no code, no manifest change. The queue must not be used by another thread during begin / end frame and swapchain acquire / release.

## Hard, uncertain, or needs the headset

- **Hard:** Quest standalone speed. It must be measured on Adreno 740 hardware early (the RP6 has the same GPU family), not last. Real use needs multiview (one draw for both eyes); the Vulkan layer has no layered images yet.
- **Hard:** HUD parts that follow a fighter (lock-on ring, damage numbers) need a real 3D position.
- **May not work:** view 1 may make people sick however it is tuned. Effects drawn as flat cards facing the game's camera may look thin from view 2.
- **Known faults of the prototype:** distant ground shadows still speckle a little when the view is turned; menu parts parked off-screen show beside the panel; the panel is not clipped.
- **Only your headset can tell:** comfort, which view is better, text size, panel distance, world scale (the game's units are metres, so 1:1 is the start), latency, controller feel.

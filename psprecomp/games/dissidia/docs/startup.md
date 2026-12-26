# Start-up: timing, splash, one compile, cloud prompts

Branch `qol-startup` (9 Dec). Notes for the four start-up items of the TODO list.

## 1. Why the Android game takes long to start

**Measuring.** The log had no clock, so a phone's `last_run.log` could not say where the seconds go. Every run now prints
`[STARTUP] <ms since the process started> ms (+<since the last line>) <step>` lines (`runtime/src/psp_startup.cpp`,
`psp_startup_mark()`; `PSPRECOMP_STARTUP_LOG=0` turns them off). The first line (`main() entered`) carries the time the process lived
before `main()` (read from `/proc/self/stat`: zygote fork, Java side, library load). Steps: main entered, settings loaded, memory,
dispatch table, HLE, game hooks, data sections, SDL initialised, window created, (splash drawn), Vulkan device and swapchain up, GL / Vulkan
ready (self-test done), shader warm-up done, pipeline warm-up done, SDL/GL initialised, `module_start` returned, first game frame presented.
Read the next phone log with `grep STARTUP last_run.log`.

**What the measured RP6 cold start shows** (coordinator's log, retail boot to the title screen about 11 s; the user sees a BLACK screen, never a shader or pipeline screen):
the shader pack is fine since PR #202 (`177 shaders, 0 to compile`, background warm-up 7 ms), so the earlier shader / pipeline-cache theory was wrong and has been removed (the
pipeline warm-up change was reverted). The real costs were file-system work on Android shared storage, where one `stat` costs about 1 ms:

| Step | Before | Cause | Fix (old behaviour switch) |
|---|---|---|---|
| Gap inside `psp_cloud_glue_boot` | 3.0 s | `psp_savebackup::daily()` listed and read all 53 backup folders (614 files) to see whether today's daily backup existed | Looks at folder names only (a `YYYYMMDD..._daily` folder for today ends it), reads only the newest folders until one covers every save (`PSPRECOMP_DAILY_OLD=1`) |
| Gap before `[MERGE] mod folder` (after the voice pack line) | 3.0 s | `list_files()` in `hooks_io.cpp` did a `stat` per entry and walked `texpacks` (4282 files) | Uses `d_type`, skips top-level `textures` and `texpacks` (`PSPRECOMP_MODS_SCAN_OLD=1`) |
| Mod index build (`ensure_built`) | 2.4 s | `walk()` + `stat_sizes` stat'ed thousands of texpack PNGs and voice_jp files that the override index then skipped | `walk()` skips top-level `textures` / `texpacks` (same switch) |

**26 Dec, RP6 with 27 NT models, the HD pack and the Japanese voices** (user: long at our loading screen): 6.0-6.3 s to the title logo, 4.1 s of it with the loading screen up; now 3.3 s and
1.75 s (two starts each, the same build, same mods fingerprint). Old behaviour: `PSPRECOMP_MODS_START_OLD=1`.

| Step | Before | Cause | Fix |
|---|---|---|---|
| Mod index | 1.6 s | the sizes of the 5,704 files of `voice_jp`, asked one by one | listed on another thread from the hook registration on (`package_mods_prescan`), beside the graphics start. 3 threads: with 8 the shader warm-up took 0.3 s longer, with 2 the list was not ready in time |
| Ability merge | 0.6 s | 3 names x 13 files x 30 mod folders opened, nearly all missing | a folder without that top-level name is not asked (`has_top`) |
| Mod folders, NT check | 0.1-0.25 s each time | every caller of `mod_roots()` read all `mod.json` files again (10+ callers) | remembered until the index is built (`start_memo`): switches apply at the next start anyway |
| Far stand-ins | 0.4 s | 3 lookups per model | one listing per folder, used for the mouth files too |

Left: mouth files 0.4 s (each `.face` file is read), shader warm-up 0.6 s, the game's own first picture 0.5 s. Cloud sync does not hold the start up; the once-a-day save backup takes 0.2-0.3 s.

New `[STARTUP] mods:` and `cloud boot:` marks show each stage in `last_run.log` (`grep STARTUP`). The Wayland / host test machine has fast storage, so the savings only show on the phone;
after-numbers on the RP6 are in the hand-back report. Not changed: the time before `main()` (Java activity, library load, custom GPU driver `dlopen`).

## 2. Splash screen

* **Android:** the activity's launch theme (`android/game_res/`, `@style/GameSplash`, referenced by `android/hello/AndroidManifest.xml`).
  Its window background (dark blue with the game icon in the middle) is on screen from the tap on the launcher icon until SDL's surface
  covers it; Android 12+ also gets the system splash with the same colour and icon (`values-v31`). Resources are compiled into the APK
  skeleton (`make_skeleton.py` adds `game_res` by default); the skeleton is made at release time (`release/build_android_sdk.py`), so the
  splash arrives with the next release's SDK, or with a skeleton made by hand (`make_skeleton.py --sdk ... --sdl-src ... --extra-java android/game_java`).
  Checked with `aapt2 dump` (theme, drawable, v31 style); not seen on a device.
* **Desktop (Linux, Windows, Steam Deck):** `splash_show()` in `runtime/src/psp_event_loop.cpp`. As soon as the window exists (before the
  Vulkan / GL context, the shader warm-up and everything else heavy) the window's own software surface is filled with a dark gradient, the
  game icon and "LOADING..." (a built-in 5x7 font); the surface is then given up (`SDL_DestroyWindowSurface`) and the picture stays until the
  renderer's first present continues it (the init's black clear-and-swap is skipped meanwhile). No window surface (SDL's offscreen /
  dummy drivers) = no splash. `PSPRECOMP_SPLASH_OLD=1` = no splash. On Wayland the splash is off unless `PSPRECOMP_SPLASH=1` (drawing a window surface and then making a Vulkan swapchain on the same Wayland surface could not be tested on the dev host: no usable compositor there; X11, XWayland and the Deck game mode (gamescope X11) use it).

* **Animation (every platform):** from the renderer's first present, `present_startup_splash()` (`runtime/src/psp_ge_draw.cpp`) draws the same
  picture with a shader (`runtime/src/psp_splash.cpp`, timeline in `include/psp_splash.h`): drifting motes, a breathing glow, a light sweep over
  the icon every 3 s and a line with no fake progress. Its first frame equals the still picture. `ge_draw_splash_tick()` in the main loop keeps it at
  about 60 Hz while the game loads. If the shader does not work on a device, the still picture is shown (`[SPLASH]` in the log).
* **The end:** the SQUARE ENIX logo fades in over 20 frames (0.33 s) from its first non-black pixel. The splash leaves at that pixel and is gone
  0.09 s later, while the logo is at about a quarter of its brightness. There is no minimum time.
* **Vulkan windows** take SDL's software framebuffer for the still picture; an accelerated one makes SDL recreate the window without its Vulkan
  flag, and the game then falls back to OpenGL.
* `PSPRECOMP_SPLASH_HOLD_MS=<ms>` keeps the splash up at least that long (test rigs). Test: `ctest -R splash`.

## 3. One compile on the PC

`psp_build.py` makes one binary, not the standard one and then the v3 one. On a CPU with x86-64-v3 (and a release that ships `sdk_v3`,
no `PSPRECOMP_NO_V3`) it configures `build/` from `sdk_v3` with `-DPSPRECOMP_X86_LEVEL=v3` and compiles once; the binary is `build/psprecomp_runtime`
itself (it identifies as a v3 binary, no `.v3` sibling, no hand-over). If that build fails the standard build from `sdk` runs as the fallback
(`The x86-64-v3 build failed (...); building the standard version instead.`). `build/x86_level.txt` holds `v3` or `baseline`; an old `.v3`
sibling is deleted when the new binary takes its place. A standard binary still hands over to a `.v3` next to it (main.cpp / `psp_x86_level.h`), so older installs keep working.

**An install folder copied to an older PC** is detected three ways: `run.sh` (reads `x86_level.txt`, checks `/proc/cpuinfo` for avx2, fma, bmi1/2, f16c,
movbe, and says to rebuild), the setup program's launcher (`launch_game`: "built for newer processors ... use Rebuild"), and the v3 binary itself
(`psp_v3_cpu_too_old()`: log line, message box, exit code 3) for starts that bypass both. The rebuild is the normal Update / Rebuild (the stamp makes
`psp_build.py` configure for the CPU it finds).

## 4. Cloud prompts

Both are in `runtime/src/psp_settings.cpp` (dialog kinds 5 and 6, standing alone like the crash question) and are opened by the game's save list
(`sceUtilitySavedata`, `psp_hle_utility.cpp`: once when the list opens and again every second while it is open) through
`psp_settings_cloud_prompt_window(load)`; the menu pauses the game, so nothing is asked in the middle of a fight.

* **Offer.** On the first *Load* list of a run, when cloud sync is running in this session but no provider is chosen and `cloud_offer` is not `0` in
  settings.ini: "Sync your saves with the cloud?" with *Google Drive* (sets the provider, opens Settings > Cloud and starts the device sign-in),
  *Not now* (also Back) and *Never* (`cloud_offer=0`). One line of text; WebDAV and a synced folder are chosen in Settings > Cloud (13 Dec: five
  buttons ran off the screen). Asked once per run. Not shown in `PSPRECOMP_NO_SAVE` runs (cloud is off there).
* **Conflict popup.** A save changed on two devices (`status().items` with `Action::Conflict`, found by a sync) opens "Save conflict: <slot>" the next
  time a save list is open: the two copies side by side (`runtime/src/hle/psp_conflict_view.cpp`): when saved (newer marked), player, play time (from the
  save's description) and, from the game module's summary, characters, highest level (and whose), all levels added, experience, abilities learned;
  differing rows end with `*`. Buttons: Keep this device's save, Use the cloud save, Keep the newer save of each (several conflicts), Decide later.
  Each answer goes through the same `resolve()` as Settings > Saves; the next conflict follows. A conflict that was deferred is not asked again until the next start.
* **Save summary.** `psp_savemgr::set_summary_hook`; Dissidia's is `games/dissidia/runtime/save_summary.cpp`: it decrypts the GameData save with the key the game
  handed to `sceUtilitySavedata` (remembered in memory only, `psp_sdcrypto::remember_key`, never written or logged by this code) and reads the 31 character
  records (`chars`, `maxlv`, `maxname`, `sumlv`, `exp`, `abil`). It is stored as `summary=` in the cloud `.meta` at upload, so the other device can compare without
  downloading the save. An upload made before the game used its key this run (the start-up sync) or by an older version has no summary; the popup says so and still
  shows dates, player and play time. Story progress is not parsed (the field is not located in the save yet).
* Tests: `test_savemgr` (`test_conflict_view`), `test_cloudsync` (meta round trip with the summary).

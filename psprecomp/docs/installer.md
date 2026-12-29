# Installer, releases and updates (design)

Status: **milestones 1 and 2 done and verified on a machine with no Rust installed** (runtime split into a prebuilt core + a link project; `psp_build.py` runs the whole build from the SDK). **Milestone 3 (toolchain bundle): Linux built and verified with the system compiler hidden (user-confirmed in game); the Windows bundle builds from a Linux host, but the runtime core is not ported to Windows yet (see below).** The rest is planned below.

## The constraint

The game's code is translated to C++ from the player's **own disc** and compiled on their machine; that output is derived from the
game's code and cannot be shipped. So a release cannot contain a finished game. It contains everything that is *not* game-derived,
prebuilt, and a wizard that does the game-specific part on the player's machine:

| Shipped (prebuilt, per platform) | Done on the player's machine |
|---|---|
| the runtime core `libpsprecomp_core.a` + headers + `sdk/CMakeLists.txt` | read the ISO/CSO, extract files, decrypt the EBOOT |
| the recompiler binary `psprecomp` (Rust, prebuilt: no Rust needed) | analysis (rebuilt from the shipped metadata and the player's files, hash-checked) |
| the shipped analysis metadata `analysis/*.json.gz`, `game.toml`, overlay tomls | translate to C++ (`psprecomp recompile`) |
| a portable C++ toolchain (clang + linker + cmake/ninja) and the SDL2 / FreeType / libavcodec libraries | compile the generated C++ (the slow part: tens of minutes) and link it with the core |
| Python (embedded on Windows) and the tools (`setup_from_iso.py`, `pipeline` steps) | |
| the wizard / launcher (below) | |

Decisions (user, 2026-11-10): bundle a portable toolchain (no system installs); the wizard uses the runtime's own SDL screens (the same
game-styled menu as the settings, controller-friendly); Android later, built on a PC and copied over; updates come from GitHub Releases
of the fork.

## Milestones

1. **Core + link project** (done). `runtime/CMakeLists.txt` builds `psprecomp_core` (static library of everything except `main.cpp`) and
   the dev executable from it; `cmake --install <build> --component sdk` writes the SDK (`lib/`, `include/`, `src/main.cpp`,
   `CMakeLists.txt` from `runtime/sdk/`). `runtime/sdk/CMakeLists.txt` builds a game from a recompiled output directory and the
   SDK. Verified by building a game from the installed SDK (see "Verification").
2. **Build step as one command** (done): `games/dissidia/tools/psp_build.py <workdir> --sdk <sdk> --psprecomp <bin> [--toolchain <dir>] --progress`. Verified 2026-11-10 on the desktop (no Rust, no repo build): hydrates the shipped analysis against the player's files, recompiles, builds the overlays, configures from the SDK and compiles; the result is the same size as the dev build and boots. Original plan: a script/tool `psp-build` that runs extract -> analysis -> recompile -> compile -> link using the SDK,
   resumable (the existing `pipeline.sh` stamps), progress as machine-readable lines (`STEP n/m`, `PROGRESS percent`) for the wizard.
   Replace the bash with Python (or C++) so Windows needs no bash.
3. **Toolchain bundle** (Linux done 2026-11-10). `toolchain/build_bundle.py <platform> --out DIR` builds the bundle from pinned,
   sha256-checked inputs (`toolchain/versions.json`): zig 0.15.2 (clang 20 + lld + libc++ + libc stubs for any glibc), cmake, ninja,
   and static zlib, FreeType, SDL2 and libavcodec (ATRAC3, ATRAC3+, H.264 decoders only) built with that zig. Layout: `zig/`,
   `cmake/`, `bin/` (ninja plus the launchers `zig-cc`, `zig-c++`, `zig-ar`, `zig-ranlib` from `toolchain/zigwrap.c`, which bake the
   target in), `deps/`, `toolchain.cmake`, `deps.cmake`, `toolchain.json`. Why zig: one archive per platform that cross-targets
   (the Windows bundle is built from a Linux CI host) and brings its own libc++, so no system compiler is needed.
   - ABI rule: the prebuilt core and the player's generated code must come from the same compiler and C++ library. `toolchain.json`
     (`bundle_version`, `platform`, `zig_target`, versions) is installed into the SDK next to the core, and `psp_build.py` refuses an
     SDK/bundle pair that differs (and an SDK with a `toolchain.json` built with the system compiler unless `--allow-system-compiler`).
     Bump `bundle_version` in `versions.json` whenever anything in it changes.
   - Linux target is glibc 2.28 (`x86_64-linux-gnu.2.28`): the binary needs only libc, libm, libpthread, libdl. SDL2 is linked
     statically and dlopens X11/Wayland/ALSA/Pulse at run time; building it needs those libraries' development headers on the
     build host (CI), not on the player's machine. No GL library is linked (glad loads GL through SDL).
   - Runtime CMake: `PSPRECOMP_DEPS_CMAKE` (set by `toolchain.cmake`) makes `runtime/CMakeLists.txt` and `runtime/sdk/CMakeLists.txt`
     take SDL2/FreeType/AVCODEC/zlib from `deps.cmake` instead of pkg-config; without it nothing changed for developers.
   - `psp_build.py --toolchain <bundle>` uses `toolchain.cmake` with Ninja, puts the bundle's tools on PATH, keeps zig's cache in
     `<work>/.zig-cache`, links with `-s`, and starts over in a build dir configured with another compiler (the finished game in it stays
     until the new one takes its place).
   - Known limits: ffmpeg is built with `--disable-x86asm` (no nasm in the bundle; fine for 480x272 H.264, revisit if movie
     playback is slow); `sysctl` is patched out of ffmpeg's config.h (zig's glibc 2.28 stubs export it but the headers do not);
     the bundle is ~630 MB unpacked (a release leaves part of it out, see "Release contents"); macOS is not covered.
   - Open for milestone 5: the core configure needs the four small generated headers of an output dir (`recomp_module.h`,
     `recomp_game_config.h`, `recomp_fingerprint.h`, `recomp.h`; binary facts and addresses, no game code) and CI has no game; the
     release workflow has to supply them (a committed header-only stub, or hydrate the shipped analysis).
4. **Wizard** (`setup/`, program `DissidiaRecomp`; first version built and driven on Linux 2026-11-10). Requirement (user): it
   runs on **Windows as well as Linux**. It is a C++/SDL2 program built with the bundle for each platform, using portable code
   only (`std::filesystem`, a small process helper `setup/proc.cpp` with POSIX fork/pipes or Win32 CreateProcess + a job object so
   Cancel kills ninja/zig too). Mouse, keyboard or controller, each alone is enough. Pages: home (install, or Play / Change extras /
   maintenance once installed), choose the game file, where to install, options, progress, log, done / failed, updates, report,
   uninstall. How they are drawn and how to add one: "The wizard's look" below.
   - **System file dialogs**: the game file, the install folder and the undub file are picked with the platform's own dialog
     (`setup/third_party/portable-file-dialogs.h`, WTFPL, pinned commit: Win32 on Windows, `zenity` or `kdialog` on Linux). Where
     there is none (no zenity/kdialog) or on request ("Use the simple browser instead") the wizard's built-in browser, which
     also has a type-a-path keyboard, is used.
   - **Install folder**: a suggested default (`~/Games/Dissidia012`, `%USERPROFILE%\Games\Dissidia012`) with a free-space check
     (about 6 GB needed), "Choose another folder...", "Use the suggested folder".
   - **Progress page**: stage name and step count, a bar, a detail line (ninja's "Compiled 183 of 474: file"), elapsed time, an ETA
     ("About 6 minutes left", from ninja's file counter during the compile, from the overall fraction elsewhere) and an explanation
     of what the current stage does in the information panel. The step weights live in `setup/install.cpp`.
   - **Done page**: Play now, and after a full install the disc image it was made from with its size: the game does not need it any
     more (everything it uses is in `disc0`). The wizard only says so, it never deletes the image.
   - **Build the game again** (a dialog, `ask_build` / `show_build_again`): shown before the start page and before a start of the game when the game that is
     there was not built from this release (`game_version`: `build/built_for.json`, written by `psp_build.py`, against the two fingerprints
     of `release.json`). That is the case after an update that was cancelled or failed (the old game stays playable until the new one is
     finished), and when a newer Setup was started and closed. Choices: build now, play the game as it is, report an issue. An install
     without that record (built by 0.1.39 or older) is not asked.
   - **Old release folders**: the last step of an install, rebuild or update that compiled or linked the game deletes the release folders of
     earlier versions ("Single-file release" below).
   - **Add to Steam** (desktop only; an Options toggle, and a row on the start page of an installed game): `plan_steam` runs `games/dissidia/tools/steam_shortcut.py` (Linux, Windows; the script also serves the Steam Deck setup) to add a non-Steam shortcut to every Steam account on the machine, pointing at `DissidiaRecomp --launch` (check for an update, then play), with the game's icon and the disc's PIC1.PNG as banner. With the disc's PIC1.PNG the script also draws the full set of library pictures (`steam_art.py`: portrait capsule 600x900, wide capsule 920x430, hero 1920x620, logo 1280x400, icon 256) into a temporary folder before Steam is closed, and writes them to every account's `userdata/<id>/config/grid/` as `<appid>p.png`, `<appid>.png`, `<appid>_hero.png`, `<appid>_logo.png` (+ `<appid>.json`), `<appid>_icon.png`; if drawing fails (no Pillow / no network for its private environment) it falls back to the plain icon and PIC1 as wide capsule and hero. Steam is closed for a moment (`-shutdown`) and started again, because it rewrites its shortcut list on exit. The step is optional: no Steam installed only adds a note to the last page.
   - **Change extras** (start page of an installed game): the Extras page again, applied without a rebuild (`plan_extras`): downloads / swaps / removes the HD texture pack, adds the Japanese voices, builds the Android version once.
   - **The extras are one list for every installer**: `setup/extras.cpp` (`extras()`). Each entry has its key (install.ini), the `features.ini` line
     that enables it, title / help, on / off or choices, a parent switch (the texture pack shows under HD textures), an optional second disc
     (key, the texts of its "pick the file" page and `check`, which refuses a wrong disc at pick time), how it is applied (`steps`, given an `ExtraCtx` that knows the platform: `tool()` runs a
     script of `game/tools` with the right Python and environment, `download()` fetches files with the app on Android and with `tools/download.py`
     on the desktop) and, for extras that are redone when changed (Redo), `present` / `remove` (or `off_steps`, when only its own tool can take it out). The desktop Options and Change extras rows, the
     disc pages, `install.ini`, `plan_install` / `plan_extras` and the Android app's Options page (from `Engine.extrasJson`) and plans are all made
     from it, so **a new extra is one entry there** (plus its tool and its `features.ini` line) and appears in both the PC wizard and the Android
     setup app. `desktop = false` / `android = false` keep it off a platform where it cannot work. `setup/tests/test_install.cpp` checks the list.
   - **Disc checks at pick time** (`install.cpp` `read_disc_id`, `d1_disc_problem`, `undub_disc_problem`; ISO or CSO, also an Android `fd:N`):
     the picked file's `PSP_GAME/PARAM.SFO` says which game it is. The Dissidia 1 pick must be `ULUS10437` (a Dissidia 012 image, another
     D1 release or another game is refused with what it is). The undub pick must be Dissidia 012 and must not carry the English voices:
     Bartz's battle bank (`voice/en/battle/voice_p_fiv100_00.scd`, package CRC `4300D781`) is 302368 bytes with CRC-32 `6EE2B876` on the
     EU and US discs, and differs on an undub. A refused pick shows a Wrong disc dialog that goes back to choosing that file; the checks are the extras' `disc.check`, so both installers run them.
     `tools/d1_moves.py install` refuses a disc whose DISC_ID is not `ULUS10437` too. `tests/test_install.cpp` builds small ISO / CSO
     images; `SETUP_TEST_DISCS="<D1 iso>|<English 012 iso>|<undub iso>"` adds the real ones.
   - **Options** (one page: the extras, the player's own files, Steam, update check, install folder, Start building. The Android version's options are hidden on the PC for now: `kShowAndroid` in `setup_main.cpp`; an install that had it turned on keeps that choice in `install.ini`, but updates and rebuilds do not rebuild its APK while they are hidden): check for updates; HD textures (on / off) (Dissidia Recomp HD into `mods/texpacks/recomp-hd`); Add your own texture pack (an action: asks for a .zip (.7z / .rar with 7-Zip) and adds it next to the installed packs; off again after the run); Japanese voices (undub; asks for the undub disc image first); **Bartz: Dissidia 1 moves** (`d1_moves=1`; asks for a Dissidia Final Fantasy (2008) disc image, then `tools/d1_moves.py install --d1 <iso> --work <game>` rebuilds the mod's six files from the shipped patches in `game/d1_moves/` and the player's two discs, checks each against its SHA-256, adds the abilities to main.bin and writes `mods/retail_moves.txt`; also offered by Change extras); Android
     version; **Import saves** (cycles Off / each PPSSPP or memory-stick SAVEDATA folder found with Dissidia 012 saves, found by
     `psp_savemgr::detect_sources`; it adds the last install step, `DissidiaRecomp --import-saves FROM --dir WORK`, which copies the
     saves under the installed game's disc ID, re-signed, and never replaces a save that already exists in the install; verified
     2026-11-10 with a headless install from the US ISO, `--headless ... --saves DIR`); **Import DLC** (cycles Off / each PPSSPP or
     memory-stick `PSP/GAME/<Dissidia id>` folder that holds `.edat` files, found by `dissidia_dlc::detect` and on by default when one is
     found; it adds the install step `DissidiaRecomp --import-dlc FROM --dir WORK`, which copies the files into `mods/dissidia-dlc` as a mod
     the game's Settings > Mods can turn off; `--headless ... --dlc DIR`; not in the Android installer, which cannot see PPSSPP's files:
     there the game's Settings > Mods > Install DLC from a Folder / Zip does it). A release declares which of the optional features it implements in `game/features.ini` (`hd_textures=1`,
     `jp_audio=1`, `android=1`); until a feature exists its row shows "Not yet" and cannot be switched on. The commands the
     wizard runs for them are fixed in `install.cpp` (`tools/fetch_textures.py <work> --pack ai|file`, `tools/jp_audio.py --iso <undub>
     --work <work>`, `psp_build.py ... --android`), so those tasks only have to provide the scripts and flip the line.
   - Release layout the wizard expects (see `setup/install.h`): `DissidiaRecomp`, `bin/psprecomp`, `toolchain/`, `sdk/`,
     `game/` (= `games/dissidia`), `python/` on Windows. It remembers the install in the user's pref dir (`install.ini`).
   - Command line: `--play [DIR]` starts the installed game; `--headless --iso F --dir D` runs the install steps without a window
     (used for tests); `--root DIR`; `--screenshots DIR` draws every page without a display (look checks, "The wizard's look");
     `--remove-old-releases --dir D` is the clean-up step (it does nothing when the game in D was not built from this release).
   - Not yet: the update check (a welcome-page row is reserved), Windows run, per-step failure hints, an installer exe / desktop
     shortcut.
5. **Release workflow** (written 2026-11-10; the local run below works, the GitHub Actions run itself has not been run yet because nothing is pushed).
   - **Before tagging**: `games/dissidia/tools/full_regression.sh --work W --release` (the full regression plus the extended, release-only tag-team checks, games/dissidia/docs/tag-team.md "Regression: extended / release-only checks"; without `--release` the extended ones are left out).
   - `release/build_release.py --platform P --version V --work DIR` is the whole build for one platform on a Linux host: bundle
     (`toolchain/build_bundle.py`) -> header stub -> core + SDK -> wizard -> `release/assemble.py` -> `DissidiaRecomp-V-P.tar.xz`
     (Linux) / `.zip` (Windows) + `.sha256` -> build test -> single file. Windows is cross-built; `build_bundle.py` keeps
     `<bundle>.host/` (host-runnable zig, cmake, ninja + `toolchain-cross.cmake`) for that, and the Windows recompiler comes from a
     Windows runner.
     The build host needs `glslangValidator` (package `glslang-tools`): it compiles the MAKO shaders of `psprecomp-fg-mako`, which only the Windows release carries.
     Without it that helper is left out and the build fails. CI installs it; a self-hosted runner, which skips that step, needs it.
   - **Header stub** (the open question of milestone 3, solved): `psprecomp recompile <shipped analysis> --config game.toml
     --headers-only` writes the four small generated headers (`recomp.h`, `recomp_module.h`, `recomp_game_config.h`,
     `recomp_fingerprint.h`) plus a CMakeLists defining `psp::recomp` as an empty interface target, from the shipped analysis
     metadata alone (no game bytes; `data_b64` is now optional in the JSON and a normal `recompile` refuses an unhydrated file).
     The three non-fingerprint headers are byte-identical to the ones of a real output (checked). The core is then built with
     `PSPRECOMP_OUTPUT_DIR=<stub>`, so CI needs no game.
   - `.github/workflows/psprecomp-release.yml`: on a `v*` tag (a game release) or an `installer-v*` tag (an installer release), or by
     hand (input `kind`; builds and uploads workflow artifacts only, never publishes). A `previous` job fetches the published signed
     manifest and decides what to reuse (`release/check_parts.py plan`); a Windows job builds the recompiler (game releases), the
     build jobs run `build_release.py` per platform, the install test runs, `manifest.json` is written (`release/make_manifest.py
     --previous`) and signed, and a `publish` job runs `gh release create`. The two kinds: "Separate installer and game releases" below.
   - **Release notes** (`release/make_notes.py`, run by the `publish` job): the install table, then what changed since the last
     *published* release (a tag whose build failed has no release, so its changes roll into the next). If `release/notes/<tag>.md`
     exists it is used as written; otherwise each merged PR gives the bullets of its `## Release notes` section (the PR template asks
     for one, in players' words; "none" leaves the PR out) or its title, CI / tooling / docs / test PRs and the `no-release-notes`
     label are skipped, and "Fix..." items go under Fixes. Preview: `python3 release/make_notes.py --tag vX.Y.Z --to origin/main`.
     The update pages show these bodies (`games/dissidia/tools/release_notes.py`, the part above the table): a game update the releases
     `vX.Y.Z` between the installed and the offered version, an Android setup app update (`--part installer`) the releases that uploaded
     `DissidiaRecomp-Setup-<version>-android.apk` (an `installer-v` release, or a game release that built the app). Nothing to do by hand.
   - **Build test** (`release/test_build.py`, step 6): a few made-up PSP instructions are recompiled and compiled with the assembled
     folder, the way a player's PC builds the game: the generated code, the SDK's `main.cpp`, and a small program that uses every
     library of the bundle, against `sdk/` and `sdk_v3/`, starting with an empty zig cache. A file that the bundle's copy or
     `cmake --install --component sdk` left out fails there. It needs no game. A Windows release is tested on the Linux host with
     `<bundle>.host`'s programs and the release's own `zig/lib`, `deps/` and SDK. By hand: `release/test_build.py <release folder> --work DIR`.
   - **Release contents** (`assemble.py`): the wizard, `bin/psprecomp`, the bundle without what a player's build never opens
     (`toolchain_skip`: manuals, CMake's other programs, the C libraries of other systems in `zig/lib/libc`, the Vulkan headers; 136 MB
     and half of the files of the Windows bundle), the SDK, `game/` (whitelist: analysis
     metadata, game.toml, overlay tomls, features.ini, fx_shaders, `tools/*.py|json|txt` without tests), embedded Python on Windows
     (pinned in `toolchain/versions.json`; its `._pth` gets `..\game\tools` added), `licenses/`, `release.json` (version,
     platform, bundle identity, sha256 of every file, `rebuild_fingerprint`, `relink_fingerprint`). `assemble.py` refuses an SDK
     built with a different bundle than the one it ships. The runtime core needs the Vulkan headers: build it with the whole bundle, not
     with a release's `toolchain/`.
   - **manifest.json** (what the updater downloads first): per platform asset name, url, sha256, size, `bundle_version` and the two
     fingerprints from the archive's `release.json`; plus `min_wizard_version`.
   - Licenses: pspdecrypt is GPL-3.0 and ships as a separate executable (source and license pinned in the bundle), OpenSSL 3.0
     (Apache-2.0), SDL2 and zlib (zlib license), FreeType (FTL), FFmpeg (LGPL 2.1+; built without GPL parts, linked statically into the
     game the player builds: `licenses/THIRD-PARTY-NOTICES.txt` (from `release/third_party_notices.py`) gives the pinned source URL + sha256, the configure flags, the two build-time edits and a written offer; the license texts are copied into `toolchain/licenses/` by `build_bundle.py` and into the release's `licenses/` by `assemble.py`; the player links the game from the shipped static libraries, so the library can be replaced), portable-file-dialogs (WTFPL).
6. **Updater** (task 8; built 2026-11-10, update.py verified against a local file:// manifest, the wizard screens are not clicked through yet).
   - `game/tools/update.py check|apply --root <release folder>` does the work (Python stdlib, so Windows uses the embedded one).
     `check` fetches `manifest.json` (URL written into `release.json` at assemble time: the fork's latest release,
     `PSPRECOMP_MANIFEST_URL` overrides) and prints one line (`UPDATE version=.. current=.. size=.. rebuild=0|1 relink=0|1`,
     `NOUPDATE ..` or `ERROR ..`) and always exits 0, with an 8 s network timeout, so a failed check never stops the game.
     `apply` downloads the archive for the platform with progress lines, verifies its sha256, unpacks the files whose hash differs
     from the installed ones to `<root>/.update`, replaces them once all are there and right (a running exe is renamed to `.old` first on
     Windows), deletes files the new release dropped, with the folders that leaves empty, and writes `release.json` last (an interrupted
     update is just run again). The archive's list of its files (`component.json`; `release.json` in the combined archive) stands at its
     start, because a `.tar.xz` is unpacked whole up to the list. Tests: `games/dissidia/tools/test_update_apply.py`.
   - What follows an update: `rebuild=1` when the recompiler, analysis, overlay tomls, game tools or the toolchain bundle changed (the
     generated code must be regenerated and compiled: `psp_build.py`, whose stamps skip whatever is still valid), `relink=1` when only
     the prebuilt core (`sdk/`) changed (the same command relinks in seconds), neither: files only. The work folder (disc0, saves,
     settings.ini, mods) is outside the release folder and untouched. A different toolchain bundle is guarded by the SDK
     `toolchain.json` check.
   - In the wizard: with an install present it checks at start (background, 15 s cap) and shows an "Update available" page (Update
     now / Not now) and, from the start page, "Check for updates" on demand. `DissidiaRecomp --launch` is the shortcut mode for
     starting the game: check, then play at once when there is nothing to do.
   - **Opt-out**: `check_updates=0` in the work folder's `settings.ini` (the wizard writes the player's choice from the Options
     page at install time), or `PSPRECOMP_UPDATE_CHECK=0`. In-game: Settings > System > Check for Updates writes the same `check_updates=` line (built 2026-11-10). Signed manifests: see below. Not yet: wizard self-restart after
     an update.
   - **Downloads** (`games/dissidia/tools/fetch_changed.py`, HTTP Range requests). Of a Windows part (`.zip`) the updater fetches only the
     file list (`component.json`) and the files that differ from the installed ones, straight out of the published archive: no other
     release files are needed. The manifest entry's `files_sha256` is the sha256 of that list, so the signature covers every file; all of
     them are checked before anything is replaced. A `.tar.xz`, a manifest without `files_sha256`, a server that does not know ranges or
     anything unexpected: the whole archive. A connection that breaks is continued where it stopped, up to five times in a row without a new
     byte; what an update that failed or was stopped left (`<root>/.update-<part>-<sha256>.part`) is continued by the next one. Tests:
     `games/dissidia/tools/test_fetch_changed.py`.
   - **Signed manifests** (built 2026-11-10; `games/dissidia/tools/ed25519.py` is pure-Python RFC 8032, checked against the RFC vector and
     against OpenSSL both ways). If a release ships `game/update_key.pub` (the committed `games/dissidia/update_key.pub`), `update.py`
     fetches `<manifest url>.sig` and refuses a manifest with a missing or wrong signature, so a hijacked download host cannot push
     an update (the archive's sha256 is inside the signed manifest). Without the key file only the sha256 protects an update.
     One-time setup, which needs the owner: `python3 release/sign_manifest.py keygen`, commit the public value as
     `games/dissidia/update_key.pub`, store the seed as the GitHub secret `RELEASE_SIGNING_KEY`; the workflow then signs
     (`release/sign_manifest.py sign`) and fails if the key is committed but the secret is not. Rotating the key needs one release
     signed with the old key that ships the new `update_key.pub`. Tests: `games/dissidia/tools/test_update_signature.py`.
7. **HD textures** (task 5) hooks in as an options page and a download step (our upscales into `mods/texpacks/recomp-hd`).
8. **Android**: runtime-only app; the PC wizard exports a game bundle (compiled `libpsprecomp_game.so` + data) to copy over. Separate task.
   Findings: zig can target `aarch64-linux-android`, so the same bundle idea cross-compiles the generated code and the core on the PC
   (the player's PC, not the phone; no on-device compiler). The large items are not the toolchain: the renderer uses desktop
   OpenGL 3.3 core (glad) and would need a GLES 3 path, SDL2 needs its Java activity and an APK (Gradle + Android SDK for packaging, or
   a prebuilt APK shell that loads `libpsprecomp_game.so` from app storage so no SDK is needed on the player's PC), touch/gamepad
   input, and a bionic port of the core's POSIX use (overlaps with task 19). Order: after Windows.

### Android progress (task 20)

Milestone 1, hello APK (2026-11-10): `android/build_hello.py` builds SDL2 (shared, from the pinned 2.32.10 source) and a tiny `libmain.so`
(`android/hello/hello.c`: GLES 3.0 context, background colour follows touch, flash on pad buttons, GL strings / drawable size / pad
and touch events in logcat) for arm64-v8a with the Android NDK 27 (the NDK is needed: zig has no bionic headers), packs SDL's Java
activity (javac + d8), aapt2, zipalign and a debug-signed apk. Tools live outside the repo (desktop `~/dissidia/android/{sdk,jdk,sdl2src}`:
cmdline-tools sdkmanager `build-tools;34.0.0`, `platforms;android-34`, `ndk;27.2.12479018`; Corretto JDK 17). Built: `hello.apk`, 2.4 MB;
run on the Retroid Pocket 6 (Adreno 740, OpenGL ES 3.2, 1920x1080, built-in "Xbox Wireless Controller" pad, Android 13) over wireless adb: window, GLES3 context and pad detection OK (2026-11-10); touch + button events awaiting the user. 
Milestone 2, the game on the device (2026-11-10): the renderer goes through `runtime/include/psp_gl.h` (glad on desktop, `<GLES3/gl32.h>` on Android:
`glDepthRange`/`glClearDepth` to the `f` forms, `glMultiDrawArrays` as a loop, `glGetBufferSubData` through a mapping, point size through a
`u_psize` uniform written to `gl_PointSize`, GLSL `#version 300 es` + precisions via `PSP_GLSL_VERSION`, no per-texture LOD bias, no timer queries / GL call
statistics). The core and the player's generated game compile with the NDK unchanged otherwise (the Windows-port shims covered the POSIX use).
`android/build_deps.py` builds SDL2 (shared), FreeType and FFmpeg (no asm: the NEON code is not PIC) for arm64 with the NDK; the SDK link project
builds `libmain.so` (SHARED, `SDL_main` in `src/main.cpp`) when `ANDROID` is set; `build_hello.py --main-so ... --package org.psprecomp.game` packs the APK.
`psp_android.cpp`: work folder = `<external storage>/Android/data/org.psprecomp.game/files/game` (the desktop work folder: disc0/, ms0/, mods/, voice_jp/ ...),
stderr to logcat tag `psprecomp` and `last_run.log` there. Android 13 `adb push` into Android/data fails on nested folders: copy with
`tar cf - disc0 | adb shell "tar xf - -C <dir>"`. Performance on the RP6 (Snapdragon 8 Gen 2, Adreno 740), measured with `simpleperf` (the APK is debuggable: `simpleperf record --app org.psprecomp.game -g`, report on the build machine with the NDK's host simpleperf and `--symfs` pointing at the unstripped libmain.so): build at API 29 (below it thread_local is emulated, ~15%); texture-cache hash on four lanes (was 20% of a battle); no shared-ring atomic per function entry on Android; the CPU governor `walt` idles the cores low, so `performance` (root: `echo performance > /sys/devices/system/cpu/cpuN/cpufreq/scaling_governor`) matters. Result: 114 fps in the 120 fps mode at 4x render scale in battle (user, 2026-11-10). `-ftls-model=initial-exec` does NOT work (bionic: "dlopen failed: TLS symbol (null)" for a dlopen()ed library); remaining cost: the dynamic TLS resolver (~8%) and the per-bind hash. Wireless adb port changes on every enable: find it by probing ports 30000-46000 on the phone's IP.
Touch controls (`runtime/src/psp_touch.cpp`, 2026-11-10): fingers become synthetic SDL controller events (`which = PSP_TOUCH_PAD_ID`), so the game, the settings menu and the dialogs need no touch code; a GL pass at the end of `present_blit` draws translucent controls over the whole window (own program/VAO, GL state saved and restored, the GE's cached state invalidated after). Layout: left stick bottom-left with a d-pad above it, face buttons bottom-right, L / R top corners, Select / Start bottom centre, a menu button (Guide: opens Settings) top centre. Settings > Controls > Touch Controls (Android builds only; Auto / On / Off, `touch=` in settings.ini, `PSPRECOMP_TOUCH`): Auto shows them after the first touch (that touch presses nothing) and hides them when a real pad button is pressed; desktop default Off. Sliding between face buttons / d-pad directions works; multi-touch. Layout editor (same file): controls are a list (`Ctl`: position / size / opacity / on-off, a button set for combinations, toggle-hold), saved in `touch_layout.txt`; the editor is drawn and hit-tested in the same overlay with a built-in 5x7 bitmap font (no font files), opened from Settings > Controls > Edit Touch Controls (or `PSPRECOMP_TOUCH_EDIT=1` at start, for tests); in the editor the fingers produce no pad events.
Wizard part (2026-11-10): the release carries `android/` (built by `release/build_android_sdk.py`, wired into `build_release.py --android-sdk` and
`assemble.py --android-part`, which also sets `android=1` in game/features.ini): prebuilt Android core + link project, SDL2 / FreeType / FFmpeg for arm64, the APK
skeleton and `apk_pack.py` (pure-Python zip append + APK Signature Scheme v2 with RSA from the standard library, verified with Google's apksigner; key =
public debug key `android/debug_key.json`), `libc++_shared.so`, `versions.json` (pinned NDK r27c, API 29) and `android.json` (what the prebuilt parts were built with,
checked against the pin). On the player's machine `psp_build.py --android` (games/dissidia/tools/android_build.py) downloads the NDK once (sha1 checked, only the
clang toolchain + build files unpacked, symlinks restored), configures the SDK link project with the NDK toolchain, compiles the generated game, strips and
packs `<work>/android/dissidia.apk`; `android_install.py` installs it with adb and streams the game folders as tar (`adb exec-in`). The wizard: Options help
explains the download and the NDK license, the Done page offers "Install on an Android device". Verified on the desktop with a PATH that has only cmake + ninja
(no JDK, no Android SDK): 13 MB APK; installed on the RP6. See android.md for the user view.
Files copied by adb belong to the shell user, which the app cannot write (settings.ini and saves silently fail): run `adb shell chmod -R a+rwX <work folder>` after copying. Result on the Retroid Pocket 6: boots, loads the save, 30 GE frames/s, ATRAC audio decodes, the uber-shader
compiles first time; picture/audio/input quality awaiting the user.
Fixes after the first look (2026-11-10): (1) no TrueType font on Android -> every sceFont string blank: `psp_font_host_files` now uses `/system/fonts/DroidSans.ttf` (+ Bold);
(2) Adreno does not honour buffer orphaning: wrapping the vertex ring with `glBufferData(NULL)` while earlier draws were still pending made them read the NEW
storage (streaks, sprites from other screens, text swapped). On ES the ring now waits (`glFinish`) at a wrap and reuses the buffer, 512 K vertices per ring
(found by bisecting: legacy renderer fine, `PSPRECOMP_GE_SYNC=1` fine, a ring that never wraps fine). (3) speed: `glBufferSubData` into the ring cost ~0.5 ms per call on Adreno (battle: upload 62 of 77 ms per frame, 11 fps); ES now defaults to the unsynchronised mapping (`PSPRECOMP_GE_RING=map`): the RP6 holds 30 fps at 4x render scale, 60 fps in the 120 fps mode at 4x (user, 2026-11-10). `<work folder>/env.txt` (KEY=VALUE lines) sets `PSPRECOMP_*` flags on Android.
`android/redeploy.sh <adb serial>` rebuilds the library + APK on the build machine and reinstalls.

## The wizard's look (installer 1.1.0, 2026-12)

The PC wizard and the Android setup app share one design language: night sky, turning crystal, chamfered cards with a gold frame, Cinzel titles, Noto Sans
text, teal while working, gold when done, red when failed. The Android side is `android/setup/java/org/psprecomp/setup/` (`Theme`, `BackdropView`,
`Card`, `ProgressEmblem`, `Icons`); a change of palette or wording there belongs in the wizard too. The PC version is laid out for a wide
window: header and details left, cards right, build log beside the progress.

| File | What it does |
|---|---|
| `setup/ui_gfx.{h,cpp}` | Drawing: palette, shapes as triangles with a soft edge (`SDL_RenderGeometry`), text (FreeType) and line icons in a texture atlas. All in window pixels. |
| `setup/ui_view.{h,cpp}` | `ui::Page` and `ui::Card` (plain data) and `ui::View`, which lays a page out, animates it, says what is under the pointer and where the focus goes next. |
| `setup/setup_main.cpp` | The flow: the `Screen` list, input, and one `*_page(ui::Page&)` function per screen that fills in the page. |

- **Sizes** are in units: 1 unit is 1/720 of the window height (1/1280 of the width when that is less), kept near the display scaling on large
  windows, so text is drawn at its real size at every resolution. No image is scaled up.
- **Without a GPU driver** the same code draws with SDL's software renderer; the sky is then drawn once and kept, and nothing moves by itself. Software
  OpenGL (llvmpipe and the like) is treated the same way. `render.try` in the pref dir exists while the renderer starts: if it is still there at the next start,
  the driver crashed and the software renderer is used for a week. `SDL_RENDER_DRIVER=software` forces it.
- **Frame rate**: 60 a second while something changes, 30 for the background, 10 while another window has the focus, none when minimised. Reduced
  motion (M on the home page, kept in `ui.ini`; the system's setting is the default) draws only when something changed.
- **The in-game menus** (`runtime/src/hle/psp_savedata_dialog.*`) are no longer part of the wizard; changing them does not touch it.

**Adding a page:** add a value to `Screen`, write `void my_page(ui::Page& p)` (title, body, mood, `p.cards.push_back(card(icon, title, summary, action))`),
call it from the switch in `page_for()`, and say in `cancel()` where Esc / B leads. Mouse, keyboard, controller, scrolling, focus and
hints come from the view. Then add the state to `run_screenshots()`. An extra needs none of this: it is one entry in `setup/extras.cpp`.

**Checking pages:** `DissidiaRecomp --screenshots DIR [--shot-size WxH]... [--shot-only TEXT]` writes a PNG of every page and state (long texts, errors, every
option focused), one folder per size when several are given, and exits with 1 when a text did not fit. Look at 1280x720, 1280x800, 1920x1080 and
3840x2160. `setup/tests/test_ui.cpp` checks focus moves, hit tests and text wrapping.

## Included mods (how they update)

An included mod is one the installer builds from patches shipped in the release plus the player's own files (today: Bartz's
Dissidia 1 moves, `tools/d1_moves.py`, extra `d1_moves`). The release cannot ship its result, so every app update that changes the
mod has to rebuild it on the player's machine. Every included mod follows the same contract (`games/dissidia/tools/included_mod.py`):

- **Version.** The tool has a version, bumped with every change to the mod's files. Its install writes `installed_version` and,
  when the source is a real path, `source_disc` into `<mods>/<folder>/mod.json` (`included_mod.mod_json_fields`).
- **`<tool> install --work W --if-outdated [--near FILE] [--check]`** is the extra's `Extra::update_steps` (`setup/extras.cpp`).
  `included_mod.update_gate` does the deciding part. Not installed, or up to date: nothing happens. Otherwise the source disc is the
  recorded one, or one found next to or two folders under `--near` (the player's Dissidia 012 image). With none it prints
  `NEED_DISC <extra key> have=N latest=M` and exits 1. `--check` only prints `NEED_DISC` / `UPDATE_READY` and changes nothing.
- **Where it runs.** Desktop: after every app update (an optional step of `plan_update`) and before every launch through the app
  (`migrate_included_mods`). Android: a picked disc is only a descriptor (`fd:N`), so nothing can find it again. The start page runs
  every update step with `--check` (`extras_needing_update_disc`, JNI `Engine.extrasNeedingUpdateDisc`).
- **Too slow for that:** the Dissidia NT models (`tools/nt_mod.py`, extra `nt_models`; `games/dissidia/docs/character-mods.md`) set
  `Extra::update_at_start = false`: updated only as a step of an app update, never before a launch. They need no disc, so no `NEED_DISC`.
- **Fighters page** (`Screen::Fighters`): `nt_fighters` is an extra with `picks`: its value is `all` or a comma list, ticked on a page of
  its own. Names and times come from `nt_mod.py estimate`, run in the background when the NT row is on; no list is kept in the setup.
  Under the row: "Animations only" (`nt_animations_only`: `--animations`, small and quick, hides the graphics card row) and the fighters.
- **Asking for the disc.** A `NEED_DISC` line opens the desktop's **Mod update** page (`Screen::DiscNeeded`: Choose the disc / Not now),
  or shows an **Update <extra>** card on the Android start page. Both run that extra's own install with the picked disc (Change
  extras, no rebuild). The page and card texts come from the extra's entry, so a new included mod needs no UI code.
- **A new included mod** sets `update_steps` on its `Extra` and calls `included_mod.update_gate` from its `install --if-outdated`.
  `setup/tests/test_install.cpp` fails for any extra whose tool has an `install` step but no gated (`--if-outdated`, optional) update step.

Not included mods: the HD texture pack updates itself in the game (`hashes.txt`, one texture at a time); the Japanese voices are
extracted data with no version.

## Verification of milestone 1

The dev build (`pipeline.sh`) still produces the same `build/psprecomp_runtime` (it now links `psprecomp_core` + the generated
libraries in one link group). A second build from the installed SDK (`cmake -S <sdk> -B <dir> -DPSPRECOMP_OUTPUT_DIR=<workdir>/output
-DPSPRECOMP_OVERLAY_DIRS=...`) builds the game from scratch against the prebuilt core.

## Verification of milestone 3 (Linux)

On the desktop (no Rust, no ninja, no pkg-config): `build_bundle.py linux-x86_64` built the bundle and its smoke test (C++17 libc++
+ SDL2 + FreeType + zlib + ATRAC3/ATRAC3+/H.264 decoder lookup) passed. With a PATH that held no gcc/cc/c++/clang/ld/ar/make/cmake/
ninja/pkg-config, only the bundle: the core built (`psprecomp_core`), `cmake --install --component sdk` wrote the SDK, and
`psp_build.py work --sdk sdk --toolchain bundle --psprecomp bin` ran all five steps in a fresh work folder (82 s on 12 cores
including libc++, 50 MB stripped binary needing only libc/libm/libpthread/libdl). The earlier game build with zig and the system
libraries was played by the user (boots, loads the save).

## Windows status (2026-11-10)

`build_bundle.py windows-x86_64` (run on a Linux host) produces a bundle of Windows executables (zig, cmake, ninja, the `zig-*.exe`
launchers) and static mingw `libSDL2.a`, `libfreetype.a`, `libz.a`, `libavcodec.a`/`libavutil.a`; Windows-only workarounds in the script:
zlib static target only, ffmpeg configure's `--pic-executable` link flag, the system libraries SDL2 needs listed in `deps.cmake`.

**Task 19, Windows port of the core: builds.** The POSIX calls the runtime used now go through `runtime/include/psp_platform.h`
(`psp_plat::`: guest memory via `VirtualAlloc` instead of `mmap`, `mkdir`, `pread` via overlapped `ReadFile`, `setenv`, `localtime`,
free disk space, file mtime, Winsock for the debug socket and ad-hoc UDP incl. `WSAPoll` and a non-blocking socket instead of
`MSG_DONTWAIT`; `sigaction` becomes `signal`; the `/proc` thread profiler is Linux only; `main()` uses `SDL_MAIN_HANDLED`; the VFPU
`BitScan.h` takes the compiler builtins on mingw). On Linux and macOS each shim is a thin inline over the original call.
Result: the core, the generated code, the overlays and `psprecomp_runtime.exe` (50 MB) compile and link for `x86_64-windows-gnu` with
the bundle's compiler (run through the host launchers on Linux), and the Linux build is unchanged (rebuilt and linked again).

Not verified: **no Windows binary has been run.** Open questions only a run shows: path handling (`/` vs `\\`, drive letters, case
rules in `psp_path_to_host`), GL context creation through static SDL2 on Windows, the audio sink, threads/fibers in the scheduler, `getenv`
based settings (settings.ini applies them with `_putenv_s`), Winsock UDP error codes (e.g. `WSAECONNRESET` on ICMP port unreachable).
Wine is installed on the desktop for a first look; a Windows machine is the real test.

**Timer resolution (2026-12-26).** Windows 11 ignores a process's 1 ms timer request (SDL makes it at start) while all its windows are
minimised or covered, so the frame waits sleep in 15.6 ms steps. `main()` opts out with
`SetProcessInformation(ProcessPowerThrottling, IGNORE_TIMER_RESOLUTION)`, looked up at run time so a Windows without the call still starts.
Measured on one Windows 11 laptop, online against a Linux host, 2x frame generation, window minimised: without the call 28.9-29.8 Hz
logic, p95 32 ms, the host slowing 9-10 times; with it 29.99-30.01 Hz, p95 18 ms (2 runs undisturbed by other load on the host).

## pspdecrypt in the bundle (bundle_version 2)

The installer needs `pspdecrypt` to decrypt the game's `EBOOT.BIN`; `setup_from_iso.py` used to build it from source with a system
compiler plus OpenSSL headers. `build_bundle.py` now builds it for both platforms with the bundle's own zig and installs it as
`<bundle>/bin/pspdecrypt[.exe]` (plus `bin/pspdecrypt-LICENSE.txt`). Inputs pinned in `toolchain/versions.json`:

- `pspdecrypt` John-K/pspdecrypt at commit `c156627db7634d395c380c0a9589130f603307fc` (archive tarball, sha256 pinned). License:
  **GPL-3.0** (`LICENSE.TXT` in the source, copied next to the binary). It is a separate executable the installer runs, not linked
  into the runtime; shipping the binary means offering the source, which is the pinned URL above.
- `openssl` 3.0.18 (Apache-2.0). Only SHA-256 and DES-CBC are used by pspdecrypt, but the real libcrypto is built (static, `no-shared
  no-asm no-threads no-tls ...`, `Configure linux-x86_64` / `mingw64` with `CC=zig-cc`) in the scratch dir and linked in; it is not
  installed into the bundle. Needs `perl` and `make` on the build host, like ffmpeg needs `make`.

The executables are self-contained: Linux needs only libc (zig target glibc 2.28), Windows imports only KERNEL32 and the `api-ms-win-crt-*`
UCRT forwarders (no mingw DLLs). `setup_from_iso.py` finds it through `PSPRECOMP_TOOLCHAIN=<bundle>` (order: `--pspdecrypt`,
`$PSPDECRYPT`, `$PSPRECOMP_TOOLCHAIN/bin/pspdecrypt[.exe]`, `<workdir>/tools/pspdecrypt`, `PATH`, then build from source).

Verification (2026-11-10, desktop): Linux with a PATH holding no compiler, `bin/pspdecrypt -o out.elf EBOOT.enc.bin` output is
byte-identical (`cmp`) to the earlier decrypted ELF made by the source-built binary. The Windows `pspdecrypt.exe` (PE32+) run under
Wine (`WINEDEBUG=-all`, command line only) produced the identical ELF as well.

## Fixes after the first desktop test (2026-11-10)

- **Menu entry**: after an install the wizard writes `~/.local/share/applications/dissidia-012.desktop` (Linux; icon = the disc's
  ICON0.PNG copied to `<workdir>/icon.png`) or a Start Menu `.lnk` (Windows, created through PowerShell's WScript.Shell). It runs
  `DissidiaRecomp --launch`, so an update check comes first. An existing install gets the entry the next time the wizard starts.
- **Window title**: a game module names its window with `psp_set_window_title()` (Dissidia: "Dissidia 012 Duodecim Final Fantasy").
- **Undub disc images made with xorriso/mkisofs**: file names longer than 8.3 live only in the Rock Ridge `NM` records
  (`PACKAGE_INFO.BIN` is `PACKAGE_.BIN` in the plain ISO 9660 tree). `setup_from_iso.Iso9660` now reads them.
- **Settings menu**: the Voice Language row appears when `voice_jp/` exists next to `ms0`, Texture Pack (and Delete a Texture Pack) when a pack is installed in `mods/texpacks/` (or an older release's `mods/textures/`).
- **Saves are shared between regions** (`psp_savedata_set_shared_ids`); see games/dissidia/docs/savedata.md.


## Single-file release

Besides the archives, each release carries `DissidiaRecomp-Setup-<version>-windows-x86_64.exe` and `DissidiaRecomp-Setup-<version>-linux-x86_64`:
the wizard program with the assembled release folder appended as a zip (`release/make_single.py`, `setup/payload.{h,cpp}`, miniz).
On its first start the wizard unpacks the zip into `%LOCALAPPDATA%\DissidiaRecomp\v<version>` (Linux: `~/.local/share/psprecomp/v<version>`,
or `$XDG_DATA_HOME/DissidiaRecomp/v<version>` when that is set; a small progress window, first start only) and runs from there; the unpacked folder contains
the plain wizard, so it never unpacks twice. `--unpack DIR` unpacks into DIR and exits (CI uses it to check the Linux file). The updater
keeps working on the unpacked folder.

**Release folders of earlier versions.** A newer single file unpacks next to the old one. Once the game is built from the new release, the last
step of that build deletes the old folders (`setup::old_releases`, `remove_old_releases`; test: `setup/tests/test_releases.cpp`):
- Only folders named `v<number>...` in `<install>/setup` and in the per-user folder above, with a `release.json` of a lower or the same version. Nothing is
  deleted when a newer release is there too, or when the wizard runs from another place (an unpacked archive). Links are never followed.
- A folder with a file that did not come with its release (a disc image or an install folder somebody put there) is kept as it is. What
  the tools make in it (`__pycache__`, `game/tools/.venv`, the NDK of the Android build, an unfinished download of the updater) does not count.
- In its place stays a small folder with the wizard program and `moved_to.txt`, because Steam entries and shortcuts hold the old path: started from
  there, the program goes on with the release named in that file (Linux: also `game/icon/icon.png`, the picture of the installer's menu entry).
  It is a real folder and not a link: the Setups up to 0.1.39 delete through a junction when they are started again, and would empty the
  release it leads to.
- A folder in use (Windows) is kept until the next build; an interrupted clean-up is finished by the next one.

**Release folder in the install folder (10 Dec).** Once a game is installed, the release folder lives in the install folder,
`<install>/setup/v<version>`, not in the home folder: a single-file start with an installed game unpacks there directly, and
an older install whose release folder is still in the per-user folder above is moved on its next start (rename, else copy;
`setup::move_release`). The wizard then restarts from the new folder (`--migrated-from OLD`), which removes what is left of the
old folder and puts a link in its place (symlink on Linux, directory junction on Windows), so menu entries, desktop shortcuts
and Steam entries made for the old path keep working; the menu entry is rewritten to the new path at that start. The updater
runs on the moved folder as before (`update.py apply --root <install>/setup/v<version>`). Only `install.ini` (the pointer to
the install) stays in the per-user folder. `PSPRECOMP_SETUP_NO_RELOCATE=1` keeps the old behaviour.

Naming: players see **Dissidia Recomp** (window titles, release files `DissidiaRecomp-*`, program `DissidiaRecomp[.exe]`, unpack folder
`DissidiaRecomp`). Internal names (crates, `psprecomp` recompiler binary, `PSPRECOMP_*` variables, CMake targets) are unchanged.

## Separate installer and game releases (16 Dec; PC and Android built)

Goal (user): the installer and the game can each be released on their own, and players download only the part that changed.

Status: the PC side (assembly, manifest, updater, wizard, release workflow) is built and checked by `release/test_components.py`
(fake toolchain; releases with both parts, game only, installer only; a refused layout; installs from before the split, also with
main's old updater). **Not yet run on the real release runners, and not tested in game.** Android: below.

**Two parts.**
- *installer*: the wizard program `DissidiaRecomp[.exe]` only (it reads its release version from `release.json`, so the binary itself
  carries none), and on Android the setup app's APK (below). Version in `release/components.json` `installer.version`; tags `installer-vA.B.C`.
- *game*: everything else: `bin/psprecomp`, `toolchain/`, `sdk/`, `sdk_v3/`, `game/` (with `game/tools/update.py`, so the updater
  itself ships with the game part), `python/` (Windows), `android/`, `licenses/`. Tags `vX.Y.Z`, as before.
- The contract between them is an integer: `installer.layout_api` (what the wizard understands of a release folder: `setup/install.h`
  Layout, `update.py`'s output) and `game.min_layout_api` (the lowest the game part works with). A game part that needs a newer
  wizard than the installed one is refused by `update.py check`/`apply` (and by `make_manifest.py`, against the published installer).

**Files.** `release/assemble.py --component-archives installer,game` writes `DissidiaRecomp-installer-<v>-<plat>.*` and
`DissidiaRecomp-game-<v>-<plat>.*`, each with a `component.json`, next to the combined archive (kept for old installs). The installed
`release.json` gets `components` (version per part).

**Manifest.** `components.installer` / `components.game`, per platform asset, url, sha256, size (the game's also `bundle_version`,
`rebuild_fingerprint`, `relink_fingerprint`; a Windows part's also `files_sha256`, see "Downloads" above). `make_manifest.py --previous` takes the part a release did not build from the published
manifest, its urls still pointing at the release that built it (nothing is re-uploaded). The keys old installs read (`version`,
`platforms.<plat>` = the combined archive, `platforms.android-aarch64` = the APK) are this release's when it built them, else carried
over.

**Updater and wizard.** `update.py check|apply --components` (the wizard passes it): `UPDATE version=<game> ... parts=installer,game
installer=<v>`; apply downloads every part first, then installs the installer first, replacing and removing only that part's files.
A manifest without `components` falls back to the combined archive.

**Automated checks.**
- Pull requests (`psprecomp-pr-check.yml`, job `release-parts`): `release/check_parts.py pr` fails a change that touches the
  installer's sources (`installer.sources` in `release/components.json`: `setup/` without its tests and the Android engine, and the
  runtime files the wizard compiles) without raising `installer.version`, a version that goes down, an invalid `components.json`, and
  a `game.min_layout_api` above the published installer's `layout_api` without a new installer. `release/test_components.py` runs too.
- Releases (`previous` job, `release/check_parts.py plan`): each part records its source commit (`component.json`, the manifest);
  a game release refuses to reuse a published installer whose sources changed since that commit unless the version was raised (then
  it builds both); an installer tag must match `installer.version`, must be newer than the published one and needs a published game
  part.
- When the wizard starts compiling a new file, add it to `installer.sources`.

**Making a release.**
- *Game release* (most releases): tag `vX.Y.Z` as before. It reuses the published installer part (fetched with
  `release/fetch_part.py`, signature checked) unless `release/components.json` names an installer version that is not published yet:
  then it builds both (one release, both parts updated).
- *Installer release*: bump `installer.version` in `release/components.json` (and `layout_api` if a game part could need the new
  wizard), commit, tag `installer-v<that version>`. It builds only the wizard, takes the published game part as it is (no recompiler,
  core or Android app), re-packs the Setup files with it, runs the install test, and publishes. The workflow refuses a tag that does
  not match `components.json` or an installer version that is already published.
- Changing `setup/` without bumping `installer.version`: the next game release reuses the old published wizard and the change does
  not ship. Bump it in the same change.
- A game part needing a newer wizard: raise `game.min_layout_api` in the same change and make sure the installer with that
  `layout_api` is published first (or bump both, so one game release builds both).
- Both kinds always run the install test (ISO install + Quick Battle). Release notes: `make_notes.py` lists `setup/` changes since
  the last installer release for an `installer-v` tag.
- Every release still carries the four Setup files under their stable names, so `releases/latest/download/DissidiaRecomp-Setup-*`
  works: an installer release builds no APK and uploads the published one again under its stable name only.

**Migration of existing installs.** Installs from before the split have no `components` and an updater without `--components`:
1. Their updater (`game/tools/update.py`, the old one) reads `version` + `platforms.<plat>`, i.e. the combined archive, which every
   game release still writes. So they update as before on the first game release after the split.
2. That update brings the new `update.py` (it is part of the game part) and a `release.json` with `components`. From then on the
   wizard checks by parts.
3. The new updater also handles an install without `components` directly (it counts it as installer "0" and the installed game
   version), offering both parts.
An installer-only release does not reach a pre-split install until it has taken step 1 (its game version did not change).
Phase 3 drops the combined archive once old installs have moved over.

**Android (phase 2, built 16 Dec; see "Device check" below for what ran on a phone).** The setup app is split the same way
(docs/android.md "How it works"):
- *installer, `android-aarch64`*: the APK `DissidiaRecomp-Setup-<installer version>-android.apk` (+ `.component.json` for
  `make_manifest.py`). Same version stream as the wizard (one `installer.version`, one `layout_api`): the engine is `setup/`'s code, so
  a change there rebuilds both anyway, and the game part's `min_layout_api` guards both. `installer.sources` lists the app's sources
  (`android/setup/`, the engine, the APK build scripts, `android/versions.json` and `toolchain/versions.json` = the pinned zig, Python,
  pspdecrypt). The APK holds what Android must execute from the app's lib folder (zig, Python, pspdecrypt, the musl loader, the
  engine), Python's library and the update checker (it must run before any game part is installed). `versionCode` comes from the
  installer version (`make_skeleton.py`: 1.0.0 = 1000000, above every APK from before the split: 0.1.39 = 1039).
- *game, `android-aarch64`*: `DissidiaRecomp-game-<version>-android-aarch64.zip`, built by every game release: the recompiler (run
  through the loader, so it can live outside the APK), the core, zig's headers, the NDK sysroot, `game/`, `build_fingerprint.txt`,
  `component.json` (`component, version, platform, min_layout_api, build_fingerprint, commit`). Its manifest entry carries
  `build_fingerprint`. No Python library here: it is the APK's.
- A seed copy of the game part in the APK was considered and left out: the first start needs a network once (the APK itself is a
  download too), and a seed would put the game part back into every APK.
- CI (`android-app` job): a game release builds the game part, and the APK only when it builds the installer; an installer release
  builds only the APK. `make_manifest.py --previous` carries the part (and platform) a release did not build. A release that builds
  no APK uploads the published one again under its stable name.
- Tests: `release/test_components.py` part 5 (manifest merge across the first split release, a game-only and an app-only release, the
  old key, and the app's checker: first start, part-only update, app-only update, signatures, layout).

**Android migration (phase 3 condition).** Apps from before the split (0.1.39 and older) run their own `update.py android-check`: it
reads only `version` (vs. their versionName) and `platforms.android-aarch64`, and installs that APK. `make_manifest.py` keeps that key
pointing at the newest setup app (this release's or carried over) with the newest game part's `build_fingerprint` (the built game's
`UpdateNotice` compares it). So an old app updates once to the new app (the old APK's payload is not kept: the new app has none to
reuse); its first start downloads the game part, and the fingerprint (it now hashes the dynamically linked recompiler) differs, so
**Update the game** rebuilds once from the files on the phone (no disc). The new app removes the old `files/release-*` unpack once a
game part is in place; it keeps its own game part across APK updates (`files/game_part.txt`). Phase 3 may drop
`platforms.android-aarch64` (with the desktop combined archives) when no app older than the split is expected: at the earliest when
the last pre-split APK (0.1.39) is three months old *and* the reports (`dissidia-reports`) show no setup app below 1.0.0 for a month.
Until then the key costs nothing: it names the same file as the installer's entry.

**Device check (16 Dec, NVIDIA SHIELD TV, Android 11, coming from setup app 0.1.25).** Throwaway key, `file://` test manifests made
by `make_manifest.py --previous` and signed, staged in `files/testrel` with `run-as`, `files/manifest_url.txt` pointing at them.
- Build: `build_android_app.py --parts shell,game` makes the APK (1.0.0, 68 MB, was 155 MB) and the game part (90 MB zip, 468 MB
  unpacked), the engine included.
- Migration: the 0.1.25 app's own updater offered the 1.0.0 APK under the old key, downloaded and verified it; installed. The new
  app's first start downloaded, verified and unpacked game part A by itself (`files/game_part.txt` = `game-A`, `files/release-*`
  gone, "Build tools updated."); the next check said up to date.
- The recompiler runs in the app process (`untrusted_app`) through the loader: `libmusl.so files/game-A/android/bin/psprecomp
  --version` prints its version.
- R2, game part only: Check for updates offered "Build tools B ... No app install"; after Update, `game_part.txt` = `game-B`,
  `files/game-A` and the zip gone, the changed `game/tools` file in place, `lastUpdateTime` unchanged (no APK install).
- R3, APK 1.0.1 only: offered "Setup app 1.0.1" only; Android's install confirmation, Install; versionCode 1000001, `game-B` and
  `game_part.txt` unchanged, no game part download in `update/update.log`, the new APK's `libshell.so` unpacked to a new
  `files/shell-*` (old one removed); the next check said up to date. Found here: the downloaded APK (65 MB) stayed in `files/update`
  (also so before the split); the app now deletes it at start (compiled, **not run on device**).
- RP6 (Retroid Pocket 6, Android 13, setup app 0.1.39 with a built game): installed the 1.0.0 test APK over it; its first start
  downloaded the game part and removed `files/release-*`, then offered **Update the game**. The rebuild ran the recompiler through
  the loader in the app (8812 functions; the unchanged output reused the cached objects, about a minute in all), Android's update
  confirmation installed the game, and `android_battle.py` reached a Quick Battle (Vulkan, in battle after 12 s). A game-part-only
  update (0.3.1) then offered **Update the game** again. The RP6 was put back to 0.1.39 with its data afterwards.
- RP6, release notes on the update page (test app and game part from this tree, a test `releases.json` via `files/releases_url.txt`):
  an app update showed "Setup app 1.0.1" with its release's notes, a game part update "v0.3.1" with its own.
- Not tested on device: the APK cleanup at start (above), and a full rebuild with no cached objects.

## macOS releases (ALPHA; 16 Dec, issue #151)

Status: **alpha, untested.** The Mac parts are built in CI on GitHub's macOS runners; nobody has run them on a Mac in game. The
wizard says so on its welcome page, the manifest entries carry `"alpha": true`, the download is named `...-ALPHA.tar.xz`, and the
release notes get a "macOS (alpha)" section (`release/notes/macos-alpha.md`).

**Platforms.** `darwin-arm64` (Apple silicon, macOS 11+) and `darwin-x86_64` (Intel, macOS 10.15+), each built natively on a Mac of
that architecture (`macos-15`, `macos-15-intel`).

**Toolchain.** `toolchain/build_bundle_macos.py`, not zig: SDL2 and the runtime need Apple's frameworks, which only the macOS SDK
has, so the compiler is the Xcode Command Line Tools' clang, on the build Mac and on the player's Mac. The player installs them once
(`xcode-select --install`; `psp_build.py` stops with that instruction when they are missing). The bundle pins cmake, ninja, the
architecture and the deployment target (`-mmacosx-version-min`), and brings static zlib, FreeType, SDL2, mbedTLS, libavcodec and
pspdecrypt. The C++ library is the system libc++, whose ABI is stable across Xcode versions, so the core built in CI links with the
player's code. `toolchain.json`: `zig_target` `<arch>-macos`, `zig` `apple-clang` (the ABI identity `psp_build.py` compares). No
Vulkan (it would need MoltenVK): OpenGL only. Python is the system `python3` (also from the Command Line Tools).

**Release layout.** As Linux, minus `sdk_v3/` and `python/`. There is no single-file Setup: data appended to a signed Mach-O breaks
its code signature (arm64 runs only signed code), so the "setup" is the combined archive. The player unpacks it, clears the
quarantine flag (`xattr -dr com.apple.quarantine <folder>`; the files are not notarized) and runs `DissidiaRecomp`. Updates use the
same parts and `update.py --components` as Linux.

**Never holds up a release** (user's decision). The Mac parts are **not** built by `psprecomp-release.yml`. A release publishes
without them, and `.github/workflows/psprecomp-macos-release.yml` adds them afterwards:
- It runs when the release workflow finishes (`workflow_run`: a release published with the workflow's `GITHUB_TOKEN` sends no
  `release` event), on a release published by hand, by hand for a tag, and every 4 hours.
- `release/mac_parts.py plan` lists, for the newest release (or the given tag), the Mac platforms whose installer or game entry is
  missing from its manifest. Nothing missing: the run ends at once. So it keeps retrying until the newest release has its Mac parts;
  a build that fails or never gets a runner (GitHub's arm64 Macs are often busy) is tried again by the next run, and the job is
  `continue-on-error`.
- `mac_parts.py build` builds each missing part from the commit that built it for Linux / Windows (the part's `commit` in the
  manifest, checked out as a git worktree): both parts from one commit in one build; from two commits, the game part first and then
  the installer with it; one part, with the other's published Mac part (`fetch_part.py`).
- `mac_parts.py merge` adds the entries (only for a part whose version is still the release's) to that release's manifest, which
  is signed again; the archives, stable-named copies (`DissidiaRecomp-Setup-macos-<arch>-ALPHA.tar.xz`) and the manifest are
  uploaded with `gh release upload --clobber`.
- A newer release drops the old Mac game entry when it builds a new game part (`make_manifest.py --previous` replaces that part
  whole), so Mac installs see no update until the Mac workflow has added the new one; a reused part keeps its Mac entries.
- Checks without a release: `psprecomp-macos.yml` with `release_build` builds a whole Mac release and keeps it as a workflow
  artifact; `release/test_mac_parts.py` (plan, merge, the build steps chosen) runs in the pull request check.

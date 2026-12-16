# Handover: Android setup app downloads only the part that changed

Repo: schindlershadow/dissidia, project in `psprecomp/`. Branch: start from `claude/adoring-darwin-s8cfbt` (or main once it is merged).
Read `psprecomp/CLAUDE.md` first. You need a real arm64 Android device (or the maintainer to run it) for the final checks.

## Background: what the PC side already does

Releases now have two parts (read `docs/installer.md` "Separate installer and game releases"):

- **installer**: the wizard program only. Version in `release/components.json`; tags `installer-vA.B.C`.
- **game**: everything else (recompiler, toolchain, SDK/core, `game/` with `game/tools/update.py`, Python). Tags `vX.Y.Z`.

The signed `manifest.json` (releases/latest) has `components.installer` and `components.game`, each with per-platform entries
(`asset, url, sha256, size`; the game's also `bundle_version, rebuild_fingerprint, relink_fingerprint`). A release builds one part and
copies the other part's entries from the previous manifest (urls point at the release that built it). The PC wizard runs
`update.py check|apply --components` and downloads only the parts that are newer. The code is in `release/assemble.py`,
`release/make_manifest.py`, `games/dissidia/tools/update.py`, `setup/install.cpp`, and the tests are in `release/test_components.py`.

Android has not been split yet. The setup APK (`release/build_android_app.py`, `android/pack_setup_app.py`) still carries everything:
the Java shell plus the C++ install engine (`setup/android_engine.cpp`), and a payload holding the prebuilt Android core, recompiler,
zig, Python and `game/`, with `android/build_fingerprint.txt`. Updates work by installing a whole new APK:
- `UpdateCheckService.java` downloads the manifest and its `.sig`.
- `update.py android-check` compares `manifest.version` with the app's version and verifies the signature.
- The app then downloads `platforms.android-aarch64` (the APK) and verifies it with `android-verify`.
- The app installs it. `build_fingerprint` (from `.fp`) decides whether the game must be built again after an update.
- The release workflow builds the APK only on game releases (`android-app` job). Installer releases leave the published APK in place
  and re-upload it under its stable name.

## Goal

A game-only change must not need a new APK, and an APK (shell) change must not make the player download the game part again.

1. **APK = shell.** Java, resources, the install engine (`libsetup` and so on), and its own version. It carries no game part (or,
   optionally, a seed copy for first install offline; decide and document which).
2. **Android game part**: a new component archive `DissidiaRecomp-game-<v>-android-aarch64.<tar.xz|zip>`, holding what the payload holds
   today except the shell. It has a `component.json` like the PC parts (`component, version, platform, min_layout_api`, plus
   `build_fingerprint`). It is listed as `components.game.platforms.android-aarch64` in the manifest.
3. The **shell's** entry is `components.installer.platforms.android-aarch64` (the APK) with its own version, or a separate
   `components.android_shell` if the version streams must differ. Pick one and keep `make_manifest.py --previous` merging it.
4. **On the phone:**
   - The app checks both entries.
   - The game part is downloaded with the existing Java downloader (Python on Android has no DNS or CA store), verified (sha256 and
     size from the signed manifest), and unpacked into the app's work folder (where `files/release-<hash>/` is today), replacing the
     old one atomically. Unpack next to it, then switch over.
   - Then the existing fingerprint check offers "Update the game" (rebuild/relink) without installing an APK.
   - A shell update stays an APK install, and keeps the unpacked game part.
5. **Migration for existing installs:**
   - Old APKs only read `version` and `platforms.android-aarch64` (`android-check`). Keep publishing a full APK under that key until
     old installs have moved over, or make the first new APK carry a payload once.
   - A new shell must find and keep an existing unpacked payload.
   - Write down the plan and the condition for dropping the legacy key, in the docs section ("Phase 3").
6. **CI** (`.github/workflows/psprecomp-release.yml`):
   - A game release builds the Android game part and, only when the shell changed, the APK.
   - The shell may need its own version and tag (or reuse `installer-v`, building the APK in installer releases instead of game
     releases). `release/fetch_part.py` already fetches parts from the signed latest manifest.
   - `versionCode` must stay increasing across shell releases, so derive it from the shell version, not the game version.

## Constraints

- Signature check stays mandatory: `games/dissidia/update_key.pub`, `update.py`'s ed25519 verify.
- No game data and no game-derived code in any release.
- Keep the PC paths and `release/test_components.py` passing. Add Android cases to it (manifest merge, a part-only update plan).
- CLAUDE.md rule 10: verify on a device. Install an old APK, publish a test release with only a game change, and check that the app
  downloads only the game part, rebuilds when the fingerprint says so, and a Quick Battle runs. Then a shell-only change: one APK
  install, and no game download. If you cannot test on a device, say "not tested on device" and hand back the exact steps.

## Deliverables

- The code, the docs updated (`docs/installer.md` Android paragraph, `docs/android.md`), the tests, and a commit on the branch.
- A short report: what was verified on a device and what was not.

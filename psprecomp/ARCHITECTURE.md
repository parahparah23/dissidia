# Architecture

Structural reference for psprecomp. For project status, build instructions, and limitations,
see [README.md](README.md).

## Contents

- [System Overview](#system-overview)
- [Rust Crates](#rust-crates)
- [Generated Output Layout](#generated-output-layout)
- [Per-Game Layer (games/)](#per-game-layer-games)
- [Runtime Subsystems](#runtime-subsystems)
- [Key Data Flow](#key-data-flow)
- [Invariants and Conventions](#invariants-and-conventions)

## System Overview

Two halves: a Rust recompilation pipeline (offline) and a C++17 runtime (online).

1. **Analyze** — Ghidra headless (`analysis/ExtractAnalysis.java`) exports functions, xrefs, and
   mid-function entry points; the Rust ELF parser adds imports (NIDs), relocations, and section
   data. Merged into `analysis.json` (all addresses as hex strings). Relocatable PRX modules
   (`e_type 0xFFA0`) are first rebased to `PSP_USER_MODULE_BASE` (0x08804000; `--load-base`
   to override) with their Type-A relocation tables applied; ET_EXEC binaries load where
   linked and skip every PRX-only step. For **both** formats, analyze emits a `module{}`
   facts block (SceModuleInfo name + gp, entry = load_base + e_entry, text extent per
   PPSSPP `ElfReader` semantics) — the runtime's boot constants flow from it (issue #47
   Phase 2). PRX inputs additionally record `prx{load_base}` provenance.
2. **Recompile** — each guest function is decoded into a typed IR and emitted as a C++ function;
   batches are emitted in parallel (rayon). Output also includes the dispatch table, data
   sections, and mid-entry wrappers.
3. **Run** — the generated code is compiled into the runtime, which supplies guest memory, a
   cooperative scheduler, HLE stubs for the firmware imports, and the GE→OpenGL renderer (optionally run on Vulkan: below).

## Rust Crates

All under `crates/`:

| Crate | Responsibility |
|-------|----------------|
| `psp-parser` | ELF/PRX parsing (goblin 0.9.3); PRX loading: segment rebase to `PSP_USER_MODULE_BASE`, section-first Type-A relocation discovery + PPSSPP-faithful application (`reloc.rs`), `LoadedImage` virtual-address view (`image.rs`), SceModuleInfo lookup (`prx.rs`), libstub import walking + NID resolution (`imports.rs`, `nid.rs`) |
| `psp-ir` | `MipsOp` enum, `DecodedFunction` — typed IR for all Allegrex + FPU instructions |
| `psp-decoder` | MIPS32 + Allegrex + FPU instruction decoding, two-pass delay-slot reordering; a branched-into delay slot (BIDS, #56) is fused at the branch (`BranchHazardDelay`) and duplicated at the slot's own position (`DelaySlotRejoin`) so back-edges into the slot keep hardware semantics |
| `psp-optimizer` | Peephole passes; all disabled by default (`OptimizerConfig::default()` all false) |
| `psp-emitter` | C++ code generation, batch emission (rayon), dispatch table, generated CMakeLists; a function body whose end is reachable (last op is not an unconditional control transfer — the function-granularity sibling of BIDS) gets an explicit fall-through tail `RECOMP_LOOKUP(end_vaddr); return;` so execution continues into the next function instead of silently returning; mutually exclusive with the reconstructed terminal-`jal` epilogue, which synthesizes the downstream teardown instead |
| `psp-cli` | `psprecomp` binary with `analyze`, `recompile`, `dump` subcommands |

## Generated Output Layout

`psprecomp recompile` writes to `output/` (gitignored; always regenerated, never hand-edited):

| Path | Contents |
|------|----------|
| `generated/batch_*.cpp` | Per-batch function translations |
| `dispatch.cpp` | Address-to-function dispatch table |
| `data_sections.cpp` | `.data`/`.rodata` as string literals up to each segment's last non-zero byte, copied to guest memory at start; the zero rest (`.bss`) is only cleared (addresses masked with `0x07FFFFFFU`) |
| `init_array.cpp` | Static-constructor pointer table (not walked by default — the game's CRT handles it) |
| `mid_entries.cpp` | Mid-function entry point wrappers |
| `syscall_table.cpp` | Generated NID import binding table (issue #40): one `RecompNidStub` row per analysis.json `imports[]` entry (stub address, NID, resolved name, library), sorted by stub address, header stamped with the analysis.json sha256. The runtime's `psp_hle_init()` binds HLE handlers by name at these stub addresses (decls: `runtime/include/hle/psp_hle_imports.h`; emitter: `crates/psp-emitter/src/syscall_table.rs`; recompile **hard-errors** on an empty `imports[]`) |
| `funcs.h` | Forward declarations for all generated functions |
| `include/recomp.h` | `recomp_context` struct, register aliases, memory macros, `RECOMP_LOOKUP` declaration |
| `CMakeLists.txt` | Generated build fragment — globs `batch_*.cpp` only; defines `{module_name}_recomp` plus the stable alias `psp::recomp` |
| `recompile_report.json` | Silent-path audit: counts, decode errors, unresolved NIDs, unhandled relocations, dispatch-target audit, dedup renames (schema in `crates/psp-cli/src/report.rs`; usage in DEBUGGING.md "#37") |
| `fingerprint.json` | Build fingerprint: content hash of the codegen-determining Rust sources + analysis.json hash + `cross_mid` flag + counts. Verified at runtime CMake configure by `runtime/cmake/check_fingerprint.py` — stale output/ fails configure (recipe in `crates/psp-cli/src/fingerprint.rs`; usage in DEBUGGING.md "#36") |
| `include/recomp_fingerprint.h` | Generated header with the fingerprint hash/flag/timestamp; `runtime/src/main.cpp` prints it as the first boot line |
| `include/recomp_module.h` | Generated module facts (issue #47 Phase 2): `RECOMP_MODULE_NAME/ENTRY/GP/TEXT_START/TEXT_SIZE`, `RECOMP_SEG0_VADDR/MEMSZ`, `RECOMP_HEAP_BASE`, `RECOMP_CTOR_COUNT/FIRST_CTOR` — sourced from analysis.json `module{}`; the runtime boot path hard-includes it (emitter: `crates/psp-emitter/src/module_header.rs`; recompile **hard-errors** when analysis.json lacks `module{}` — see DEBUGGING.md "#47 P2") |
| `include/recomp_game_config.h` | Generated per-game choices (issues #46/#47 Phase 4): `RECOMP_GAME_ID`, `RECOMP_BOOT_PATH`, `RECOMP_HEAP_OVERRIDE`, `RECOMP_ASSET_LAYER_BND` — sourced from the `--config` manifest (`games/<id>/game.toml`); generic no-op defaults when recompile ran without `--config`. The runtime guards the include (pre-Phase-4 outputs still build) and never parses TOML (emitter: `crates/psp-emitter/src/game_config_header.rs`) |

Every recompiled function has the signature
`void(uint8_t* rdram, recomp_context* ctx)` (`FuncPtr` in `recomp.h`). The FPU register file in
`recomp_context` exposes `float f[32]` and `uint32_t fi[32]` as aliasing views of the same
storage via an anonymous union.

FPU semantics follow PPSSPP's interpreter: `c.cond.s` implements all 16 conditions exactly (`un`, `ueq`,
`ult`, `ule` and their signalling aliases include the NaN case); `cvt.w.s` follows the rounding mode in
`ctx->fcr31` (modelled by `ctc1`/`cfc1`; condition bit 23 lives in `fpu_cc`); `round/trunc/ceil/floor/cvt.w.s`
saturate (NaN and overflow give `0x7FFFFFFF`, negative overflow `0x80000000`) via `psp_sat_f2i` in `recomp.h`.
`crates/psp-emitter/tests/fpu_semantics.rs` compiles the emitted C++ and checks these on the host.

### Runtime ↔ output contract (issue #47 Phase 1)

The runtime selects its output directory through the CMake cache variable
`PSPRECOMP_OUTPUT_DIR` (default `../output`, validated at configure time alongside the
issue #36 fingerprint check) and links the stable target `psp::recomp` — an ALIAS the
generated `CMakeLists.txt` defines for `{module_name}_recomp`. The runtime therefore
never hardcodes a game's module name or output path; building against another game is
`cmake -B build-<game> -S runtime -DPSPRECOMP_OUTPUT_DIR=/abs/path/<game>_output`.
Runtime hooks that wrap specific guest functions resolve them through the dispatch table
at boot (`RECOMP_LOOKUP` against the pristine table) instead of `extern FUN_*`
declarations, so no game-specific symbols are required at link time.

Per-game boot constants travel the same channel (issue #47 Phase 2): the runtime
hard-includes the generated `recomp_module.h` for the module name/entry/GP, text range,
first load segment, heap base (16 MB-aligned bump-heap start, policy P11; a manifest
`[module] heap_base` pin overrides via `RECOMP_HEAP_OVERRIDE`) and the boot probes —
runtime sources carry no game-specific addresses for these.

## Per-Game Layer (games/)

Issue #46 / #47 Phase 4: a game is described by **facts** (analysis.json → generated
headers, automatic) plus **choices and workarounds** (curated), and the curated layer
lives entirely under `games/<id>/`:

| Artifact | Consumed by | Carries |
|----------|-------------|---------|
| `games/<id>/game.toml` | `psprecomp recompile --config` | `[recompile]` force entries / force mid-entries (replaces the former hardcoded consts), top-level stubs/skips/patches, and `[game]`/`[boot]`/`[module]`/`[runtime]` choices emitted into `recomp_game_config.h` (the runtime never parses TOML) |
| `games/<id>/runtime/*.cpp` | runtime build via `-DPSPRECOMP_GAME=<id>` | Address-keyed dispatch hooks, allocator/CRT override bodies, boot/thread context tweaks, asset layer, IO policy, LOOKUP_MISS handler, GE vertex fallback — everything title-specific that is code, not data (Dissidia: `hooks_main.cpp` overlay resolver and module binding, `hooks_io.cpp` + `package_mods.cpp` loose-file mods (plus installed mod folders: `<mods>/<folder>/mod.json` + `install/`, served as one more mods root while enabled, so Settings > Mods can turn a finished mod on and off on any platform), `xdelta_mods.cpp` + `xmod_interp.cpp` ISO-patch mods (code the patch loads at run time is interpreted on the first run and recorded, compiled by the next build; rewritten game instructions are guarded in the compiled functions; the functions an `.xdelta` patch changes are recompiled by `tools/xdelta_code.py` into one more prefixed set, `<work>/overlays/xmods`, always built and linked; while the mod is on they replace the retail ones in the dispatch table / the `dissidia_ovl_*_lookup` overlay lookups; a mod not in the build runs interpreted; `xdelta_import.cpp` installs a patch from Settings > Mods (a `PspModInstaller`; the generic VCDIFF decoder is `runtime/src/psp_vcdiff.cpp` with `third_party/xz-embedded`, the system file picker `runtime/src/psp_file_dialog.cpp` + `android/game_java`); docs/xdelta-mods.md), `roster.cpp`, `savedata_theme.cpp`, `camera.cpp`, `input.cpp`, `framerate.cpp` native 60 Hz battle logic, …) |
| `games/<id>/tests/`, `games/<id>/scripts/` | manual / CI | Game-coupled tests and scripts (optional; `games/dissidia/tests/`) |

The seam is `PspGameModule` (`runtime/include/psp_game_module.h`): one struct of
registration hooks (`register_hooks` after `psp_hle_init()`, `on_boot_context` just
before `entry()`, `on_thread_start` after each thread's k0 block is built). Exactly one
translation unit provides the strong `psp_game_module()` definition: the selected game
module, or `runtime/src/psp_game_default.cpp` (no-op module, id `""`) when
`-DPSPRECOMP_GAME=none`. Selection is compile-time (CMake glob of
`games/<id>/runtime/*.cpp` with `CONFIGURE_DEPENDS`) — no plugin machinery, and a
generic build verifiably contains zero game symbols (`nm | grep`). The default is
`dissidia` so the documented build commands keep working unchanged; at boot the runtime
warns loudly when the compiled-in module id differs from the output dir's
`RECOMP_GAME_ID`. Reasoning: bring-up of a second game must not inherit another game's patch
stack, and a fix that only works for one title belongs in its module, never in core.

Beyond the `PspGameModule` boot hooks, the core exposes narrow installer seams a game
module may use from `register_hooks` (issue #47 Phase 5 — each replaced formerly inline
game-specific code; all default to no-op when uninstalled):

| Seam | Header | Generic default |
|------|--------|-----------------|
| `psp_kmem_set_partition_alloc_observer` / `psp_kmem_bump_alloc` / `psp_kmem_reserve_remaining` | `hle/psp_hle.h` | Bump heap untouched by games except through these |
| `psp_dispatch_set_miss_handler` | `hle/psp_hle.h` | Miss = log + `v0 = 0` noop stub |
| `psp_kernel_set_callback_dispatch_observer` | `hle/psp_hle_kernel.h` | No per-callback diagnostics |
| `psp_io_set_policy` (`PspIoPolicy`) | `hle/psp_hle_io.h` | No archive reroute / slot staging / artifact filter; slice-fd mechanics stay in core. `classify_open` + `overlay_read` let a game supply the bytes of a read on a tagged fd (Dissidia loose-file mods); untagged fds are untouched |
| `ge_vertex_set_degenerate_fallback` | `psp_ge_vertex.h` | World-space passthrough + one-time warn |

The quarantine is enforced mechanically by `runtime/tools/purity_gate.sh` (see
DEBUGGING.md §2): no non-allowlisted `0x08xxxxxx`/`0x09xxxxxx` literal in
`runtime/src` + `runtime/include`, and no game symbol (defined or undefined) in any
core object file of a build.

Zero-manifest defaults: no `--config` ⇒ no force entries, generic boot path, heap from
the `RECOMP_HEAP_BASE` align policy, no asset layer; `-DPSPRECOMP_GAME=none` ⇒ no hooks.
A well-behaved game boots this way — the manifest exists for curation, not table stakes.

## Runtime Subsystems

All under `runtime/` (headers in `runtime/include/`, sources in `runtime/src/`):

| Subsystem | Files | Responsibility |
|-----------|-------|----------------|
| Core library + SDK | `runtime/CMakeLists.txt`, `runtime/sdk/CMakeLists.txt` | Everything under `runtime/src` (plus the selected game module) builds as the static library `psprecomp_core`; `psprecomp_runtime` is `main.cpp` (the only file that includes the generated `funcs.h`) linked with it, the generated libraries and the overlay libraries in one link group. `cmake --install --component sdk` writes an SDK (`lib/libpsprecomp_core.a`, headers, `src/main.cpp`, `sdk/CMakeLists.txt`) that builds a game from a recompiled output directory without the runtime sources: a release ships the prebuilt core and the player's machine compiles only the generated C++ (design: [docs/installer.md](docs/installer.md)) |
| Toolchain bundle | `toolchain/` (`build_bundle.py`, `versions.json`, `zigwrap.c`) | The portable compiler a release ships and CI builds the core with: pinned zig (clang + lld + libc++) with cmake, ninja and static zlib/FreeType/SDL2/libavcodec built by it, driven through a generated `toolchain.cmake` + `deps.cmake` (`PSPRECOMP_DEPS_CMAKE` makes the runtime CMake use them instead of pkg-config). Reason: the prebuilt core and the code the player compiles are linked into one program, so both must come from the same compiler and C++ library; `toolchain.json` is installed in the SDK and `psp_build.py` refuses a mismatched bundle (details: [docs/installer.md](docs/installer.md)) |
| Setup wizard | `setup/` (`setup_main.cpp`, `ui_view.cpp`, `ui_gfx.cpp`, `install.cpp`, `proc.cpp`) | `psprecomp_setup`: the installer / launcher, an SDL2 program for Linux and Windows with its own pages in the Android setup app's look ("The wizard's look" in docs/installer.md), picks files with the system dialog (portable-file-dialogs) and imports saves (`psp_savemgr`) as an optional last step, drives `games/dissidia/tools/setup_from_iso.py` + `psp_build.py` (+ optional `fetch_textures.py`, `jp_audio.py`) through a small cross-platform process helper; shows progress/ETA, runs the update check, starts the game. Independent of the game's generated code (design: [docs/installer.md](docs/installer.md)) |
| Android setup app | `android/setup/` (Java pages), `setup/android_engine.cpp` (JNI), `android/build_setup_app.py`, `android/pack_setup_app.py`, `release/build_android_app.py` | Builds the game on the phone. Native Android views (no SDL) for the pages, controller and touch input, the live build log, log sharing and crash reports; the install logic is not duplicated: `setup/install.cpp` (plans, progress, `install.ini`), `proc.cpp` and `payload.cpp` are compiled into `libsetupcore.so` and reached through JNI, so the desktop wizard and the app run the same steps. The extras are one list (`setup/extras.cpp`) that both installers build their pages, install.ini and steps from, so an extra is added once for both. The SDL wizard's Android build was replaced by it (rotation, controller focus and Android-native pickers / share sheets are simpler with views than with the canvas renderer) ([docs/android.md](docs/android.md)) |
| Release pipeline | `release/` (`build_release.py`, `assemble.py`, `make_manifest.py`, `sign_manifest.py`, `third_party_notices.py`), `.github/workflows/release.yml` | Builds a platform's archive from source: bundle -> header-only stub (`psprecomp recompile --headers-only`, so CI needs no game) -> runtime core + SDK -> wizard -> archive with `release.json` (file hashes + rebuild/relink fingerprints) and a `manifest.json` (+ Ed25519 `.sig` when a signing key is configured) per release, plus `licenses/THIRD-PARTY-NOTICES.txt` (incl. the FFmpeg LGPL source offer). The player's machine only compiles the generated code (`psp_build.py --sdk --toolchain`). A release has two parts with their own versions (`release/components.json`): the installer (the wizard program) and the game (everything else), each also as its own archive with a `component.json`; a tag `vX.Y.Z` builds the game part and `installer-vX.Y.Z` only the installer, the other part is reused from the published signed manifest (`release/fetch_part.py`, `make_manifest.py --previous`) and `update.py --components` downloads only the newer parts. Reason: players should not download, and the maintainer should not build and release, a part that did not change; the contract between the parts is an integer layout API ([docs/installer.md](docs/installer.md) "Separate installer and game releases"; Android still one APK). macOS (alpha, untested in game): `toolchain/build_bundle_macos.py` (Apple clang from the Xcode Command Line Tools, OpenGL only, no single-file Setup) and a separate workflow, `psprecomp-macos-release.yml`, that adds the Mac parts to a published release afterwards and retries until they are there (`release/mac_parts.py`), so a busy or failing Mac runner never holds up a release |
| Vulkan backend | `runtime/src/vk/` (`psp_vk_context`, `psp_vk_glsl`, `vkgl_core`, `vkgl_api`), `runtime/include/psp_gl_table.h`, `runtime/include/psp_gl_window.h`, `runtime/third_party/vk_mem_alloc.h` | `PSPRECOMP_RENDERER=vulkan` replaces glad's GL function pointers (on Android a pointer table behind the `gl*` names) with an implementation on Vulkan, so the GE renderer is one code base for both APIs. Images are stored in GL orientation (row 0 = bottom) and only the window present flips; GL-style GLSL (loose uniforms, location-less varyings) is converted to Vulkan GLSL (one std140 block, locations by name, clip-depth fix) and compiled to SPIR-V with glslang, cached on disk by hash; Android carries glslang too: a shader pack (`android/shaders/` -> `assets/shaders.pack`, kept current from the shader sources phones record) is compiled at start behind a "Preparing graphics" screen (`vk/psp_vk_warmup.cpp`), and anything else is compiled when first needed. State becomes pipelines (cached by key), render passes are begun lazily, uniforms/vertices go through per-frame rings, and GL's sequential buffer semantics are kept by copy-on-conflict. [docs/VULKAN_PORT.md](docs/VULKAN_PORT.md) |
| Frame generation state | `runtime/src/psp_fg.cpp`, `runtime/include/psp_fg.h`, `runtime/src/psp_fg_install.cpp` | Mode, engine, target and availability behind Settings > Display (settings-menu.md), the download of MAKO FG's files, and per real frame: the scene to the host, generated frames with the newest HUD presented through the timed queue |
| Presenter thread | `runtime/src/vk/vkgl_present.cpp`, `vk/vkgl_present_queue.h` | Timed presentation: frames queued with a due time and shown by their own thread (frame generation; `PSPRECOMP_PRESENT_TIMED`). docs/VULKAN_PORT.md "Frame generation". |
| Frame generation hosts | `runtime/src/psp_fg_host.cpp` (client; `psp_fg_host_win.cpp` on Windows: named pipe, handles duplicated into the helper, job object), `runtime/src/vk/vkgl_share.cpp` (shared images and timeline), `runtime/fg_helper/` | The generator is a separate program speaking `psp_fg_protocol.h`: MAKO FG's `mako-fg-host`, or our `psprecomp-fg-lsfg <Lossless.dll>` / `psprecomp-fg-mako <model folder>` (one `main.cpp`, an `engine_*.cpp` each, `channel_posix.cpp` / `channel_win.cpp`). Separate programs because LSFG4-VK is GPL-3.0-only and a crash or lost device must not take the game down. `fg_helper/lossless_find.cpp` finds the player's `Lossless.dll` and checks it without any LSFG4-VK code. Linux and Windows x86_64 with the Vulkan renderer. A release has the helpers in `sdk/bin` (Linux: only the LSFG one, MAKO there is the author's host); `runtime/sdk/CMakeLists.txt` copies them beside the game, a developer build puts them there itself, and the game starts them by full path |
| Custom GPU drivers (Android) | `runtime/src/psp_gpu_driver.{h,cpp}`, `runtime/src/vk/psp_vk_loader.cpp`, `android/build_deps.py` (libadrenotools) | On a phone the Vulkan loader is opened through libadrenotools (`adrenotools_open_libvulkan`) with a community driver (Mesa Turnip on Adreno, FreePVR on the PowerVR of the Pixel 10 and 11) chosen in Settings instead of the phone's own; the surface is then created with `vkCreateAndroidSurfaceKHR` because SDL's helper talks to the system loader. Drivers are adrenotools packages (zip: `meta.json` + `vulkan.*.so`) unpacked under the app's internal storage (dlopen refuses the sd card); the Settings > Drivers tab (only listed where `psp_gpu::supported()`) lists them from the GitHub releases for the phone's chip (`feeds_for`; `PSPRECOMP_GPU_DRIVER_FEEDS`), downloads over `psp_http`, takes a package from the phone's files too, and unpacks without trusting zip paths. Compare Drivers runs the benchmark fight on each (docs/GRAPHICS.md). A crash marker skips a driver that killed the process while Vulkan was brought up. The four libadrenotools hook libraries ship in the APK next to `libmain.so`. List/zip/meta code is host-testable (`tests/test_gpu_driver.cpp`). |
| Android | `android/` (`build_deps.py`, `make_skeleton.py`, `apk_pack.py`, `versions.json`), `runtime/include/psp_gl.h`, `runtime/src/psp_android.cpp`, `runtime/src/psp_touch.cpp`, `games/dissidia/tools/android_build.py` / `android_install.py`, `release/build_android_sdk.py` | OpenGL ES 3 build of the runtime (one renderer, `psp_gl.h` maps the API differences), the game compiled with Google's NDK against a prebuilt Android core, an APK made by a pure-Python zip + v2 signer, on-screen touch controls that become synthetic pad events; the wizard's Android option and device install ([docs/android.md](docs/android.md), [docs/installer.md](docs/installer.md)) |
| Updater | `games/dissidia/tools/update.py`, wizard update screens | Checks the release manifest (verifying its Ed25519 signature against `game/update_key.pub` when the release ships one; `ed25519.py` is pure Python), downloads and verifies the new archive, replaces changed release files and says whether the game must be rebuilt (translation inputs changed) or only relinked (core changed); opt-out `check_updates=0` in settings.ini |
| Boot / main loop | `main.cpp` | Generic boot sequence (module start, thread creation), SDL2 main loop — contains zero address-keyed hooks (they live in `games/<id>/runtime/`, Phase 4) |
| Game modules | `psp_game_module.h`, `psp_game_default.cpp`, `games/<id>/runtime/` | Per-game hook seam — see [Per-Game Layer](#per-game-layer-games) |
| Memory | `psp_memory.cpp` | 128 MB `rdram` allocation; all guest addresses masked with `0x07FFFFFFU` |
| Dispatch | `psp_dispatch.cpp` | `RECOMP_LOOKUP` address→function resolution; miss handler; `PSPRECOMP_STRICT` abort mode |
| Scheduler | `psp_scheduler.cpp` | Cooperative threading (`PspThread`, yield points); `thread_local PspThread* g_current` |
| HLE | `src/hle/psp_hle_*.cpp` | Firmware NID implementations: io, kernel (thread/sema/mutex/lwmutex/eventflag/memory), display, ge, ctrl, power, utility, adhoc (own row below); `sceUtilitySavedata` is PPSSPP-compatible: `psp_savedata_crypto.{h,cpp}` (sceChnnlsv/KIRK CMD4/7 AES scheme, per-file MAC in `SAVEDATA_FILE_LIST`, `SAVEDATA_PARAMS` signing) and `psp_savedata_dialog.{h,cpp}` (LISTLOAD/LISTSAVE list state machine + software-rendered overlay laid out in 480x272 design units but rasterised at an integer scale (1..4, `set_output_scale` set by `present_blit` from the output size) with FreeType text from OFL fonts embedded at build time (`assets/fonts`, `assets/embed_fonts.cmake`; Cinzel + Crimson Text) as the generic look, or, when a game module installs an `SdTheme` (`set_theme` / `set_theme_provider`: background image, 9-slice/mirrored-cap sprites for tab, selection bar, normal bar, corner ornaments, cursor, button glyphs, colours, optional TTF for body text; sprite pixels map 1:1 to design units and are bilinear-scaled by the canvas scale), the same layout drawn from that game's own UI textures — the Dissidia module builds one lazily from `menu/en/menu_lpk_label_gim_0.bin` + `menu/menu_pk_label_gim_0.bin` (`games/dissidia/runtime/savedata_theme.cpp`, `gim_decode.{h,cpp}`, read through `read_asset` so loose-file mods restyle it; `PSPRECOMP_SDTHEME=0` disables), ICON0.PNG/PARAM.SFO/size shown per row, blitted by `present_dialog_overlay` in `psp_ge_draw.cpp`; `PSPRECOMP_SAVEDATA_AUTO=1` keeps the headless auto-select); the list has a Triangle key opening Settings > Saves (the save manager, own row below; `PSPRECOMP_SAVEMGR=0` disables), and rebuilds itself when the settings menu was opened meanwhile (`psp_settings_open_serial`); host tests `runtime/tests/run_savedata_*.sh`, `test_savedata_hle`, `test_savemgr`; name-based registration wired to the generated `syscall_table.cpp` stub addresses via dispatch overrides (issue #40 — no per-game stub addresses in the runtime; unbound stubs get a loud per-NID unimplemented no-op that returns a deterministic `v0 = 0`; NID→stub lookup for runtime code via `psp_hle_stub_addr_for_nid`) |
| File callbacks, read ahead | `hle/psp_callbacks.h`, `hle/psp_hle_kernel_thread.cpp`, `hle/psp_hle_io.cpp`, `psp_readahead.{h,cpp}` | An asynchronous file operation is carried out when the game starts it; its end reaches the game as a callback (`sceKernelCreateCallback`). As on the PSP a callback runs on the thread that created it, while that thread is in a callback wait, the vblank wait included; a game module can leave them to the other threads for a time (`psp_kernel_callbacks_elsewhere`). While an ad-hoc group is joined one callback runs per check on whichever thread checks, so linked players keep the same loading steps. `psp_readahead` reads files a game needs soon in the background, for the system's file cache only |
| GE list processor | `psp_ge.cpp` | Display-list interpretation, including SIGNAL flow-control behaviors 0x10–0x12 (JUMP/CALL/RET) |
| Renderer | `psp_ge_draw.cpp`, `psp_ge_vertex.cpp`, `psp_ge_texture.cpp`, `psp_ge_shader.cpp` | Vertex decode/transform (column-major PSP matrices), CLUT/texture decode, shaders, GL draw — deep-dive in [docs/GRAPHICS.md](docs/GRAPHICS.md). Default draw path is the batched GPU-skinning one (state-keyed batches, ring VBO synchronised by orphaning, GL 3.3 core only); draws of 512+ vertices go through a decode cache (keyed by addresses, vertex type, material colour and a hash of the source bytes: characters are skinned on the GPU, so their vertex data is the same every frame) and are drawn from a resident VBO made once per cache entry instead of being re-decoded and re-uploaded into the ring each frame (`PSPRECOMP_DECODE_CACHE=0`, `PSPRECOMP_GPU_VCACHE=0` turn them off); `PSPRECOMP_GE_FAST=0` selects the per-PRIM CPU-skinning path. `psp_gl_stats.cpp` wraps glad's function pointers for `PSPRECOMP_GL_STATS` (call counters / per-call `glGetError`); `PSPRECOMP_GE_AB` renders every PRIM on both paths into twin targets and diffs them per present (see DEBUGGING.md). The game layer (a game module's own screens over the picture) is either one RGBA image (`ge_draw_set_game_layer*`) or a list of small sprites the module paints once each (`ge_draw_set_game_layer_sprites`): the render thread keeps the sprites as textures and composites the list into one premultiplied texture when it changes, so a menu frame where little moved costs the game thread almost nothing |
| Present sync | `psp_present_sync.cpp` | Vertical sync (setting / `PSPRECOMP_VSYNC`: swap interval or Vulkan present mode, switched live at the next swap), the Android display refresh request (`ANativeWindow_setFrameRate` with the game's frame rate) and `[PRESENT_STATS]` present timing; called around every swap by `psp_gl_swap` (issue #67) |
| Render queue | `psp_render_queue.cpp` | Condvar request queue — the only path by which GL work reaches the main thread |
| Frame replay | `psp_replay.cpp` | Between two game frames: which recording of a display list is shown at which refresh of the display, and how far it is blended — [docs/GRAPHICS.md](docs/GRAPHICS.md) "Frame replay" |
| Event loop | `psp_event_loop.cpp` | SDL2 event pump, quit handling, render-queue drain; routes events to the settings menu first and gates the game's input through it. Controllers are read in the background (`SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS`) but `publish_input()` mutes their buttons and sticks while no window of this process has the keyboard focus, so several instances on one machine do not share a pad (`PSPRECOMP_PAD_BACKGROUND=1` restores the old behaviour); pad state is still tracked, so held buttons are right on refocus |
| Settings menu | `psp_settings.{h,cpp}`, `src/hle/psp_settings_render.inc` (via `psp_savedata_dialog.cpp`), `include/psp_touch.h` | In-game menu (Esc / F1, Guide, L3+R3, the touch menu button, or `psp_settings_request_open()` from a game module's own menu entry). A category sidebar (Display, Graphics, Image, Effects, Controls (only with a touch screen), Network, Cloud, System, Drivers (only where `psp_gpu::supported`), Debug), a scrolling list of captioned rows (toggles, choices, sliders, actions, text fields, sub-menus: Image > HDR, Effects > Ray Tracing) and a description panel whose text scrolls by itself when long. `psp_settings.cpp` owns the state, applies and persists choices (`settings.ini`, exported as `PSPRECOMP_*` at the top of `main()`), and turns the page's `Row`s into a `psp_sddialog::SetScene`; `SettingsView` (`psp_settings_render.inc`, same painter, fonts and `SdTheme` as the save dialog) draws it at ~60 fps with animation (iris open / close, staggered panel slide, gliding selection and sliders, value pulses, drifting crystal motes) into the second overlay slot that `overlay_fetch` prefers, and remembers the geometry it drew (`SetGeom`) so pad, keyboard, mouse (hover, click, wheel, scroll-bar and slider drags, right click = Back) and touch (tap, drag-scroll with fling, sliders) hit-test the exact same rectangles; pointer positions are mapped through the picture rectangle (`ge_draw_overlay_rect`). While the menu is open the on-screen touch controls are hidden and let go (`psp_touch.cpp`), so fingers drive the menu directly. The frosted panels are drawn once per canvas scale into cached premultiplied layers and composited per frame, and the canvas scale drops automatically when a frame takes over 20 ms. Text entry (server, room, peers, sync folder, WebDAV) is an on-screen keyboard modal (pad, mouse, touch, or the host keyboard typing directly). While open the game is paused (guest threads wait in the vblank HLE, `psp_settings_guest_wait`), sees no input (and none until released after closing; the close animation keeps the game paused until it ends), and the main thread presents the last frame plus the menu (`ge_draw_present_overlay_now`). Render-scale changes resize every pool target in place, keeping its picture (`ge_draw_set_render_scale`), once a guest thread has parked, so no display list is mid-way. Frame rate is a game capability: a module registers `PspFrameRateHook` (Dissidia: `games/dissidia/runtime/framerate.cpp`); without one the row is hidden. Host test: `runtime/tests/run_settings_ui.sh` (`DUMP_SETTINGS=<dir>` writes PPM frames). Game modules open it from the game's own menus (Dissidia: `games/dissidia/runtime/menu_settings.cpp`, which adds rows to the title, start and pause menus); elements they add to the game's screens are drawn on the game layer (`ge_draw_set_game_layer`, `psp_ge_draw.h`), a translucent image over the PSP picture under dialogs and touch controls that expires 0.15 s after the module stops sending it (a canvas wider than 480:272 covers the whole width of a widescreen picture instead of its centred 480 band, so a module can place elements at the screen edges), with optional copies of parts of the game's own picture under it (`ge_draw_set_game_layer_copies`); `psp_texpack_watch` hands a module the HD image (either pack kind) the game got for a texture so added elements match the active texture pack |
| Texture packs | `psp_tex_pack.{h,cpp}`, `psp_texpacks.{h,cpp}`, `psp_download.{h,cpp}` | HD texture replacement: `psp_tex_pack` loads one pack folder (id-named `<id>.png` / `<id>.astc` files and/or a PPSSPP `textures.ini` pack; an `.astc` goes to the GPU as blocks with its pre-built mip levels where the renderer samples ASTC, `psp_astc_gl.{h,cpp}`, else it is decoded on the loader threads) plus the `textures/` of enabled mod folders, and dumps originals for making packs. Several packs can be installed side by side under `<mods>/texpacks/<id>/` (the installers' `tools/fetch_textures.py`); `psp_texpacks` lists them (`.source.json` name / install time; an older release's single `<mods>/textures/` is listed in place) and picks the one applied: the Settings choice (`texture_pack`, `texture_pack_at`) unless a pack was installed after it, else the newest. The game module's dir provider hands that folder to `psp_tex_pack`; Settings > Graphics switches packs (next start), downloads a pack the game module offers (`PspTexPackHook::download`; Dissidia: its own pack via `psp_download_to_file`, which streams through `psp_http`'s body sink) and installs a pack archive with the file picker (`psp_texpacks_install`: a .zip read entry by entry with zlib, so packs of several GB need little memory; .7z / .rar through 7-Zip / bsdtar on a PC) and deletes those not in use. Reason for the split: the loader stays one-folder and game-agnostic, the choice among installed packs is plain filesystem + settings logic with a host test (`tests/test_texpacks.cpp`). A game module can draw a texture again as it loads, over the pack's picture or the game's own (`psp_texpack_set_editor`; Dissidia: the button prompts, `games/dissidia/runtime/button_prompts.cpp`), also a symbol the game stores as one half of a mirror image (`include/psp_tex_halves.h`, read by `psp_ge_draw.cpp`). |
| VFPU | `psp_vfpu_ops.cpp`, `psp_vfpu_core.cpp`, `vfpu_ppsspp/` | VFPU entry points called by recompiled code. `psp_vfpu_ops.cpp` builds the PSP opcode word from the emitter's decoded fields and runs PPSSPP's `InterpreterVFPU` (vendored in `vfpu_ppsspp/`, see its README) on a pointer view of `recomp_context`, so prefix lifetime, last-lane quirks, hardware min/max/sin/rcp/dot and conversions match the PSP. Replaced hand-written per-op files whose untested paths had diverged. `tests/run_vfpu_semantics.sh` diffs every entry point bit for bit against an unmodified PPSSPP checkout. Two faster layers sit on top, both for the state with no prefix pending (S = T = 0xE4, D = 0; vadd/vsub/vmul/vscl also with a D prefix): `psp_vfpu_fast.h` fast paths inside the entry points, and native code the emitter writes inline for the common ops (`vn::*` in `crates/psp-emitter/src/vfpu_native.h`, pasted into `recomp.h`; `{ if (vn::ok(ctx->vfpu_ctrl)) vn::vadd(ctx->vfpu, 1, 2, 3, 4); else vfpu_vadd(...); }`, register numbers are literals so the index arithmetic folds). Any other prefix state takes the entry point as before. Both are bit-identical to the interpreter (`tests/vfpu_native`, `tests/vfpu_fast`); dot products always go through PPSSPP's `vfpu_dot`. `PSPRECOMP_VFPU_NATIVE` = 2 (default) / 1 (fast paths only) / 0 (interpreter for every op), `PSPRECOMP_VFPU_STATS=1` = per-op histogram (`[VSTAT]`) |
| Save manager | `src/hle/psp_savemgr.{h,cpp}`, `psp_savebackup.{h,cpp}`, `psp_savearchive.{h,cpp}`, `psp_saves_page.{h,cpp}`, `src/psp_file_dialog.cpp`, `include/psp_file_dialog.h`, `android/game_java/` | Settings > Saves, also opened by Triangle on the game's save list (`psp_settings_request_open_saves`). `psp_saves::Page` is pure logic that builds `SetRow`s, dialogs and text questions for the settings screen (`psp_settings.cpp` maps them to rows `ROW_EXT0+i` and routes confirm / change / back, the pointer and the keyboard to it), so the manager has the menu's look and every input method; the file dialog, the cloud service and the source detection are injected (`Env`) so `test_savemgr` drives it without SDL. `psp_savemgr`: save folders across regions (disc IDs + English / Japanese title), found anywhere below a folder, copied with `PARAM.SFO` retargeted and re-signed. `psp_savebackup`: every replacement (cloud download / conflict, import, restore) moves the old folder into a dated backup in `SAVEDATA_BACKUP`, plus a daily copy at boot, pruned by count; restore = copy back (itself backed up), then a sync uploads it. `psp_savearchive`: zip / tar / tar.gz in (zlib), zip out, 7z / rar through an installed tool, unsafe paths refused. `psp_file_dialog`: the system's dialog without blocking the menu (desktop: the installer's portable-file-dialogs; Android: the Storage Access Framework through a Java helper in the APK skeleton, whose picks are copied in / staged exports copied out), with an in-game browser where there is none (Steam Deck game mode). Decisions: the manager lives in the settings menu rather than a second dialog stack, so one renderer and one input path serve both; backups are moved, not copied, at replacement time (nothing is ever deleted by a sync or an import) and grouped per occasion so a rollback is one choice. Per save: duplicate / move to another slot (`copy_save` with a new suffix, the game lists slots 00-19), rename (`psp_savemgr::set_title`, `SAVEDATA_TITLE` re-signed), delete (into the backups; with cloud sync a deletion marker, `psp_cloud::delete_remote`). Usage: [games/dissidia/docs/savedata.md](games/dissidia/docs/savedata.md) |
| Cloud sync | `src/hle/psp_cloudsync.{h,cpp}`, `psp_cloud_providers.{h,cpp}`, `psp_http.{h,cpp}`, `psp_cloud_service.{h,cpp}`, `psp_cloud_glue.{h,cpp}`, `assets/ca/`, `cmake/psp_mbedtls.cmake` | Keeps save folders in step between installs through a pluggable `Provider` (flat store of small named objects: a folder, WebDAV, Google Drive (a folder created in My Drive, `drive.file` scope)). Per slot, keyed by the region-neutral suffix, the cloud holds `<slot>.save` (container of the files that travel) and `<slot>.meta` (content hash of the data files, container checksum, mtime, device, disc ID; written last). `sync_all` is three-way against the hash recorded at the last sync: one side changed -> copy it, both changed or no history -> a conflict that is never resolved silently (`resolve_conflict`), nothing is ever deleted; pulls retarget and re-sign `PARAM.SFO` through `psp_savemgr::copy_save` and move the replaced save into a dated backup (`psp_savebackup`); the meta also carries the uploading device's name and the save's description, for the conflict screen. `psp_http` is a blocking HTTP/1.1 client (HTTPS via mbedTLS 3.6 with the embedded Mozilla CA bundle, full certificate and host name verification; mbedTLS is optional at build time, without it https reports an error); `psp_cloud_service` owns `cloud.ini` (mode 0600, secrets), a worker thread and the status, and runs a full sync at start-up, one a few seconds after each save (debounced), and one on request. The savedata HLE waits for the start-up sync before the first save dialog (`psp_cloud_glue`) and Settings > Saves / Settings > Cloud are thin clients of the service. Decisions: secrets stay out of `settings.ini`; the CA bundle is embedded so Windows, Linux and Android verify identically; a conflict needs the user because a silent newest-wins loses progress. Usage and setup: [games/dissidia/docs/cloud-sync.md](games/dissidia/docs/cloud-sync.md) |
| Dynamic resolution | `include/psp_dynres.h` | The controller (pure, `ctest -R dynres`); run by `dynamic_scale_tick` in `psp_ge_draw.cpp`, target memory reuse in `vk/vkgl_core.cpp`. |
| Start-up splash | `include/psp_splash.h`, `src/psp_splash.cpp` | Timeline and shader of the animated start-up picture; drawn by `present_startup_splash` in `psp_ge_draw.cpp`. |
| RetroAchievements | `include/psp_achievements.h`, `src/psp_achievements.cpp`, `third_party/rcheevos/` | The rcheevos client in casual mode, one per login, with its web requests on a worker thread (`psp_http`). `psp_ach::frame(ticks, paused)` takes game time and a pause reason from the game module; no request before the player logs in. |
| Dynamic resolution | `include/psp_dynres.h` | The controller (pure, `ctest -R dynres`); run by `dynamic_scale_tick` in `psp_ge_draw.cpp`, target memory reuse in `vk/vkgl_core.cpp`. |
| Discord Rich Presence | `include/psp_discord.h`, `src/psp_discord.cpp` | Speaks the Discord desktop app's local IPC directly (Unix socket `discord-ipc-N` / Windows named pipe; length-prefixed JSON frames: handshake, `SET_ACTIVITY`, ping / pong), no SDK. One background thread owns the connection, polls the game module's `psp_discord::Provider` once a second and sends only changes, at most one per 4 s (Discord's rate limit), reconnecting with back-off when Discord is absent or restarts; the activity is cleared on quit (`main()`) and when switched off (Settings > Network, `discord=`). The provider runs on that thread, so it may only read guest RAM words and atomics. The game decides the content and the Discord application id (Dissidia: `games/dissidia/runtime/discord_presence.cpp`). No-op on Android (no Discord IPC there). Decision: a raw IPC client instead of the Discord SDK keeps the build free of a closed binary and works the same on Linux, Windows and macOS. Details: [games/dissidia/docs/discord.md](games/dissidia/docs/discord.md) |
| Ad-hoc networking | `include/hle/psp_hle_adhoc.h`, `src/hle/psp_hle_adhoc.cpp` | Emulates the PSP ad-hoc stack over UDP: `sceNetAdhocctl*` (groups, peers, handlers), `sceNetAdhocMatching*` (the lobby state machine), `sceNetAdhoc` PDP datagrams and PTP streams, plus the Wlan/net MAC helpers. Registered after the utility module so it overrides that module's no-op `sceNet*` stubs (`PSPRECOMP_ADHOC=0` leaves the stubs). One UDP socket and one network thread; state shared with guest threads is behind a single mutex. Two modes: **LAN** (beacons to local ports, the broadcast address, `PSPRECOMP_ADHOC_PEERS` and gossiped addresses) and **Internet** (the default: every packet goes to a relay server, `tools/adhoc_relay`, which registers the client into a room with a cookie handshake and forwards beacons to the room and other packets by destination MAC; only the server's address is accepted as a source). A peer expires after 4 s. `psp_adhoc_configure()` / `psp_adhoc_status()` let the settings menu switch mode, server and room at run time. The virtual MAC is random per launch. PTP is a small TCP-like stream: every packet carries a connection id, SYN with no listener is refused, sends are partial like `send()`. Recompiled-code callbacks (adhocctl handlers, the matching callback) must run on a guest thread, so the network thread only queues them and `psp_adhoc_pump()` runs them from `sceKernelCheckCallback` and the vblank wait, saving and restoring the caller's argument registers. Exposes `psp_adhoc_group_fps_cap()` / `psp_adhoc_set_local_fps()` so a game module can run a session at the lowest frame rate any player wants (used by `games/dissidia/runtime/framerate.cpp`). The module is generic; the title only decides frame rate. Usage, options and protocol: [games/dissidia/docs/multiplayer.md](games/dissidia/docs/multiplayer.md) |
| Netplay helpers | `include/psp_netplay.h`, `src/hle/psp_netplay.cpp` | Game-agnostic support for a game's own lock-step battle (issue #66): the input-delay setting (`psp_netplay_input_delay`, Settings > Network) and the desync check: the game module submits named 32-bit state values per lock-step frame (`psp_netplay_submit_state`), this module sends them to the group over a reserved PDP port of the ad-hoc layer (`psp_adhoc_send_aux`, port 0xFFF0, so the relay forwards it unchanged), compares frame by frame and logs / toasts the first mismatch. The game module applies the delay to the protocol itself (Dissidia: `games/dissidia/runtime/netplay.cpp` wraps the EBOOT's lock-step update) because only it knows where that lives. Also `PSPRECOMP_NET_TRACE` (every PTP / PDP message with the frame number) and test-only receive delay / jitter / loss in the ad-hoc layer (`PSPRECOMP_NET_LAG_MS` ...) |
| Debug socket | `psp_debug_socket.cpp` | TCP server on port 9999 (dev builds; in a tagged release only with `PSPRECOMP_DEBUG_PORT`), multiple concurrent clients, OK/ERR-framed line protocol: memory read/write, runtime-info JSON, button injection, screenshots (serviced by the render thread), fast-forward. Protocol reference: DEBUGGING.md §6 |
| Game clock | `hle/psp_hle_display.cpp` | The 60 Hz vblank timeline the game is paced by (`sceDisplayWaitVblankStart` sleeps to the next boundary) and the vcount / system time it reads (`psp_hle_kernel_thread.cpp`). Both are the host clock plus a skew that only grows: fast-forward (`FF`) advances the skew to the next boundary instead of sleeping, so the game runs as fast as frames render and time never goes back when it stops (`FF <ms> x` gives each frame at least 1/x of the game time it covers on the host clock: at most x times real time, for screens with idle timers). A movie keeps its own pace: its picture follows its sound, which plays in real time. `PSPRECOMP_VCLOCK=1` replaces the clock with one that advances a vblank per wait |

## Key Data Flow

```mermaid
flowchart LR
    subgraph Game threads
        R[Recompiled C++<br/>batch_*.cpp] -->|imports hit stub addrs| H[HLE stubs]
        R -->|RECOMP_LOOKUP| R
        H --> S[Scheduler<br/>yield points]
        H -->|sceGeListEnQueue| Q[Render queue]
    end
    subgraph Main thread
        Q --> G[GE list processor] --> D[Renderer] --> GL[OpenGL 3.3 / SDL2]
    end
    M[(rdram 128 MB)] --- R
    M --- G
```

- Guest code calls firmware imports through stub addresses in the binary; the dispatch table
  overrides those addresses with HLE functions.
- GE display lists are submitted by HLE (`sceGeListEnQueue`) and executed on the main thread via
  the render queue — game threads never call GL directly (macOS requirement).
- Mid-function entries (jump targets inside a function, e.g. from vtables or cross-function
  branches) are handled by wrappers that set `ctx->entry_point`; the parent function's entry
  switch dispatches to the matching label and clears the field before the goto. A mid-entry at a
  delay slot's address is decoded like a branch into a delay slot (BIDS, issue #56): the slot's
  instruction runs at its label as a normal instruction.
- Calls keep `$ra` as the CPU does: `jal`, `jalr` (its rd) and link branches write the return
  address before the callee runs, although compiled code returns by C++ `return`. Code that looks
  at its caller needs it (hooks an ISO patch installs compare `$ra`; runtime hooks log it), and a
  `jr <reg>` to the address the function was called from (`move s4, ra` ... `jr s4`) is a return.
  The prologue scan never starts a function in a delay slot (the branch before it would lose it).
- A link branch (`bal`) into another function, or into a mid-entry of its own function (a subroutine
  the sibling coalescer merged), is a call; the caller resumes after it only when `$ra` still holds the
  link address (`bal` over an inline table never comes back: its target leaves with the caller's
  return address), else it returns as well. Only the RA-modeled coalesced owners lower internal links
  as gotos.

## Invariants and Conventions

These are load-bearing; violating them causes real bugs.

1. `rdram` is **not** a `recomp_context` field — it is a separate function parameter
   (thread-safety: each game thread has its own context but shares memory).
2. All guest memory accesses mask addresses with `0x07FFFFFFU` (128 MB space).
3. GL calls only ever happen on the main thread via the render queue.
4. Cross-function branches use `RECOMP_LOOKUP`, never `goto` (C++ goto cannot cross function
   boundaries). Branch/jump IR stores absolute u32 target addresses, not raw offsets.
5. The generated CMakeLists globs `batch_*.cpp` only — never `generated/*.cpp` (stale duplicates
   cause linker errors).
6. Never edit `output/generated/*.cpp` by hand — fix the emitter and regenerate.
7. Duplicate function names are deduplicated with `_ADDR` hex suffixes (ODR safety); the module
   start function is named `entry`.
8. Float registers are written as `ctx->f[N]` (array notation); the `f[]`/`fi[]` union keeps
   integer and float views coherent.
9. Decode errors emit empty stubs with error comments rather than aborting the pipeline.
10. Optimizer passes stay disabled until the project's correctness bar is met.
11. `PSPRECOMP_CROSS_MID=1` enables cross-function mid-jump injection in the recompiler
    (`crates/psp-cli/src/recompile.rs`); the project's standard workflow sets it for both the
    recompile step and runtime runs.
12. The canonical binary image is psp-parser's rebased + relocated `analysis.json segments[]`
    (`data_b64`) — everything downstream (recompile byte slicing, binary scans, data sections,
    the runtime) consumes only it. Ghidra is an *analysis oracle* (functions/xrefs/constructors),
    never a byte source: for relocatable modules its feed is pinned
    (`-loader PspElfLoader -loader-imagebase <hex>`), and a mandatory byte-equality gate
    (per-block SHA-256 from `ExtractAnalysis.java`, recomputed in analyze over the relocated
    segments) hard-fails the run if the two relocation engines (`reloc.rs` vs ghidra-allegrex)
    ever diverge. Reasoning: two independent relocation engines exist by design — the gate makes
    drift loud at analyze time instead of surfacing as translation bugs. The
    `<output>.ghidra_raw.meta.json` sidecar (binary hash, loader, imagebase) prevents a stale
    base-0 Ghidra cache from being silently reused. Details: DEBUGGING.md "#52".

# Environment Variables and Build Options

Complete reference for every `PSPRECOMP_*` environment variable and CMake
option in the project. Each entry lists where it is read, its type, default,
effect, and when you would set it.

Three kinds of knob appear here:

- **env** — an environment variable read at runtime or during the Rust
  pipeline (`std::env::var` in Rust, `std::getenv` in C++).
- **cmake** — a CMake cache variable/`option()` passed at configure time with
  `-D<NAME>=<VALUE>`.
- **both** — a name used as a CMake variable *and* exported into the
  environment of a sub-process (e.g. `PSPRECOMP_CROSS_MID`, which CMake only
  prints in its regenerate hint while the Rust pipeline reads it from the env).

Unless stated otherwise, a boolean env flag is "on" when set to `1` and
otherwise off; several flags activate on mere *presence* (any value) — that is
called out per entry.

## Most users only need these

| Flag | Type | What it does |
|------|------|--------------|
| `PSPRECOMP_CROSS_MID` | env | Recompile with cross-function mid-jump recovery. The documented build line sets `PSPRECOMP_CROSS_MID=1` before `cargo run -- recompile`. |
| `PSPRECOMP_GAME` | cmake | Selects which `games/<id>` module compiles into the runtime (`dissidia` default, `none` for a generic build). |
| `PSPRECOMP_OUTPUT_DIR` | cmake | Points the runtime build at a recompiler output directory other than `../output`. |
| `PSPRECOMP_DISC0` | env | Path to the extracted disc image the runtime reads game data from (default `./disc0`). |
| `PSPRECOMP_STRICT` | env | Abort the runtime on the first dispatch lookup miss instead of returning a noop stub. |
| `PSPRECOMP_MENUGLOW_OLD` | env | Dissidia: the players screen's breathing glows are CPU bands again (new sprites every frame, over the screen's windows). |
| `PSPRECOMP_TEST_GLOW_PHASE` | env | Test aid: holds those glows at this phase (0..1) for pictures. |

Everything below "Debug and trace flags (advanced)" is for investigation only;
none of it is needed for a normal recompile-build-run cycle.

---

## Pipeline / recompile (Rust)

These are read by the `psprecomp` Rust binary during `analyze`/`recompile`/`dump`.

### `PSPRECOMP_CROSS_MID`
- **Read in:** `crates/psp-cli/src/recompile.rs`, `crates/psp-cli/src/config.rs`,
  `crates/psp-cli/src/dump.rs`, `crates/psp-cli/src/main.rs`,
  `crates/psp-cli/src/fingerprint.rs`
- **Type:** env (`=1` to enable) — also referenced in `runtime/CMakeLists.txt`
  as part of the documented regenerate command.
- **Default:** off.
- **Effect:** When `=1`, the recompile pipeline coalesces Ghidra-over-split
  shared-frame siblings and runs systematic cross-function mid-jump recovery
  (D2+D3a), and activates the manifest's `force_entries_cross_mid` list. Gated
  off by default because landing it makes the broken decompressor at
  `0x089D7xxx` run and stall (D1 baseline note in `recompile.rs`).
- **Set it when:** generating output (the project's documented build line uses
  it). Pass the same value to `dump` so a single function's dumped C++ matches
  its batch file.

### `PSPRECOMP_NO_COALESCE`
- **Read in:** `crates/psp-cli/src/recompile.rs`
- **Type:** env (`=1` to enable). Only has effect when `PSPRECOMP_CROSS_MID=1`.
- **Default:** off.
- **Effect:** Disables only the shared-frame sibling merge while leaving
  cross-function mid-jump injection on (an A/B diagnostic isolating the merge).
- **Set it when:** bisecting a regression introduced by `PSPRECOMP_CROSS_MID`.

### `PSPRECOMP_NO_RA_MODEL`
- **Read in:** `crates/psp-cli/src/recompile.rs`
- **Type:** env (`=1` to enable).
- **Default:** off.
- **Effect:** Keeps the structural sibling merge but disables the Option-A
  LINK/RA lowering applied to coalesced owners (a diagnostic splitting the
  merge from the RA model).
- **Set it when:** isolating which half of the coalesce change moved behavior.

### `PSPRECOMP_COALESCE_DEBUG`
- **Read in:** `crates/psp-cli/src/recompile.rs`
- **Type:** env (`=1` to enable). *Advanced / diagnostic.*
- **Default:** off.
- **Effect:** Logs each coalesce owner that absorbed >= 4 siblings (owner
  address, sibling count, member list) via `tracing::info!`.
- **Set it when:** inspecting which functions the coalescer merged.

### `PSPRECOMP_ALLOW_STALE`
- **Read in:** `crates/psp-cli/src/fingerprint.rs` and
  `runtime/CMakeLists.txt` (as a CMake `option()`).
- **Type:** both (env for the pipeline-side check; CMake option for the
  configure-time check — `-DPSPRECOMP_ALLOW_STALE=ON`).
- **Default:** off / `OFF`.
- **Effect:** Downgrades the output-staleness fingerprint mismatch from a fatal
  error to a warning. The fingerprint compares the emitter source hash against
  `output/fingerprint.json`; a mismatch means `output/` does not reflect the
  current emitter sources.
- **Set it when:** you knowingly want to build/recompile against an out-of-date
  `output/` (accepting that runtime behavior will not match current sources).

---

## Recompile manifest selection

### `PSPRECOMP_GAME` (pipeline side)
- **Read in:** `crates/psp-cli/src/config.rs`
- **Type:** env. (Distinct from the CMake `PSPRECOMP_GAME` below; same name,
  different layer.)
- **Default:** unset.
- **Effect:** On the pipeline side, used while resolving the per-game config so
  the recompile uses the matching `games/<id>` manifest context.
- **Set it when:** scripting a recompile for a non-default game id. For a normal
  build the `--config games/<id>/game.toml` argument already pins the game.

---

## Runtime — run-time configuration (C++)

Read by the runtime binary at start-up or during execution.

### `PSPRECOMP_RENDERER`
`gl` (default) or `vulkan`. Vulkan runs the same renderer through a GL-on-Vulkan layer (`runtime/src/vk/`, [docs/VULKAN_PORT.md](VULKAN_PORT.md)); if the Vulkan
backend is not built in or no device is usable the runtime stops at start-up (set it to `gl`). Also chosen in Settings > Graphics > Graphics API (saved as
`renderer=gl|vulkan`, applied at the next start, and wins over this variable). Related, all Vulkan-only: `PSPRECOMP_VK_VALIDATION=1` (validation layer),
`PSPRECOMP_VK_DEVICE=<index|name>` (GPU), `PSPRECOMP_VK_CACHE_DIR` (SPIR-V cache; default `~/.cache/dissidia-vk`, `<workdir>/vk_cache` on Android),
`PSPRECOMP_VK_SUBMIT_EVERY=<draws>` (early GPU submits; 0 = only at sync points), `PSPRECOMP_VK_NO_PRESENT=1` (benchmark: never present),
`PSPRECOMP_VK_NO_MULTIDRAW=1`, `PSPRECOMP_VK_TRACE=1` (log every draw), `PSPRECOMP_VK_NOSPARE=1` (phones and integrated graphics: no thread that keeps free GPU memory ready; without it a frame waits while the driver clears new memory). `[VKGL]` lines in the log give draws, pipelines, GPU time and CPU cost per frame,
`[VKMEM]` lines the graphics memory (GRAPHICS.md, "Graphics memory (Vulkan)").

### `PSPRECOMP_VSYNC`
`0` (default on desktops) or `1` (default on Android). Vertical sync: with `1` each frame waits for the display (Vulkan FIFO present mode, GL
swap interval -1 where the driver offers adaptive sync, else 1), so the picture never tears, and on a variable refresh rate display
(FreeSync, G-Sync, HDMI VRR) the refresh follows the game's frame rate. With `0` frames are shown at once (Vulkan IMMEDIATE / MAILBOX, GL
swap interval 0). `2` = VRR: like `1`, but a late frame is shown at once (Vulkan FIFO_RELAXED where the driver has it) and an Unlocked
battle is capped just under the display's refresh rate (59 at 60 Hz, 116 at 120, 138 at 144, 224 at 240). Also Settings > Display > Vertical Sync (saved as `vsync=0|1|2`; unset there = `auto`: VRR in fullscreen on a display whose EDID reports it, else `1`; changes at the next frame, wins over this variable).
`runtime/src/psp_present_sync.cpp`, issue #67. `PSPRECOMP_PRESENT_STATS=2` adds a line per present (`[PRESENT_T] <steady clock ms> <1 = real frame, 0 = generated>`, for `tools/fg_delay.py`). `PSPRECOMP_PRESENT_STATS=1` logs present-to-present timing every 5 s (`[PRESENT_STATS]`:
mean, standard deviation, median, p99, max and the frames shown for more than 1.5x the median). Android also asks the display for a
refresh rate that matches the game's frame rate (`ANativeWindow_setFrameRate`, Android 11+; `[PRESENT] asked the display for ...`).

### `PSPRECOMP_PRESENT_TIMED`
`1` = timed presentation (a test switch, Vulkan only; off by default). Each swap copies the picture into one of 14 queue images and a
presenter thread shows it at its due time: the next step of the current frame rate's grid. A frame more than one period late is skipped, and so is one whose
successor is already due. With vertical sync on, the swapchain uses MAILBOX while this is on (FIFO where the driver has none);
Frame generation keeps the MAILBOX swapchain for as long as a mode is picked, also while it generates nothing. Frames it shows directly then are held to the screen's refresh rate, as FIFO would (not when the refresh rate is unknown: FIFO then). With the queue full the render thread waits at most 100 ms. `[VKGL] presenter:` lines count shown, late and replaced frames (every 600 swaps).
`runtime/src/vk/vkgl_present.cpp`.

### Frame generation
Linux and Windows x86_64, Vulkan ([frame-rate.md](../games/dissidia/docs/frame-rate.md#frame-generation)). A saved setting wins over
the first two.

| Variable | Value | Effect |
|---|---|---|
| `PSPRECOMP_FRAME_GEN` | `off` (default), `fill`, `2`, `3`, `4` | The mode |
| `PSPRECOMP_FRAME_GEN_ENGINE` | `mako` (default), `lsfg` | The engine |
| `PSPRECOMP_FRAME_GEN_QUALITY` | `quality`, `balanced` (default), `performance` | Frame Gen Mode |
| `PSPRECOMP_MAKO_FG_DIR` | folder | MAKO FG's files there instead of the data folder; nothing already in it is replaced |
| `PSPRECOMP_LSFG_DLL` | path | This `Lossless.dll` instead of the search through Steam's libraries |
| `PSPRECOMP_FG_LAYER_POSE_OLD` | `=1` | Opt-out: overhead marks, target lines and the target ring stay where the real frame had them on a generated picture (fg_check `layer` fails) |
| `PSPRECOMP_FG_POINTER_OLD` | `=1` | Opt-out: the blue pointer to a target off the screen is drawn with the scene and goes through the frame generator (fg_check `pointer` fails). `PSPRECOMP_FG_POINTER_LOG=1` prints the fingerprints of meshes like it |
| `PSPRECOMP_FG_FILL_SHORT_OLD` | `=1` | Opt-out: Fill that misses more pictures than it can generate keeps the full-rate schedule (nearly every generated picture comes too late) |
| `PSPRECOMP_FG_POLL_OLD` | `=1` | Opt-out: the generator's answer is looked for at every 8th draw instead of once a millisecond (slow on Android) |
| `PSPRECOMP_FG_PRIORITY` | `0` | Android: the generator's Vulkan queue at normal instead of high priority |
| `PSPRECOMP_FG_SIZE` / `PSPRECOMP_FG_MAX` | 10..100 / 1..3 | Test: the generator's picture size in percent / the most pictures made per real frame |
| `PSPRECOMP_FG_TEST_CYCLE` | `<secs>:<size>/<most>;…` | Test: steps through such settings in one fight (`[FGCYCLE]` lines; most 0 = real frames only). With `PSPRECOMP_FG_TEST_GATE=1` |
| `PSPRECOMP_HUD_SCALE` | percent, `0` | Overrides HUD Resolution (`hud_scale`): the fight HUD's own picture; `0` = drawn into the scene's as before (`sp_sharp_hud` fails) |
| `PSPRECOMP_TEXIDS_OLD` | `=1` | Opt-out: only the 512-place table of texture names; two textures in one place lose a name, and the game's lock marker returns in place of the target ring |
| `PSPRECOMP_TEST_TEXIDS_ONE` | `=1` | Test (`sp_lock_ring`): all textures share one place of that table |
| `PSPRECOMP_FG_TIMING` | any | Our helpers (`psprecomp-fg-*`) log their GPU time, 128 batches at a time (the last ones only if the context is closed) |
| `PSPRECOMP_FG_SPLIT` | `1` | Test: split scene and HUD from the start, without frame generation |
| `PSPRECOMP_TEST_QUEUE_IMAGE_FAIL` | `N` | Test: the first `N` present queue images fail to be made (frame generation must go off and say so) |
| `PSPRECOMP_FG_SYNC_FD` | `1` / `0` | Test: sync fds instead of a shared timeline semaphore (needs our `psprecomp-fg-*` helper), or never. Android picks by itself; elsewhere off |
| `PSPRECOMP_TEST_FG_NO_SHARE` | `1` | Test: the device refuses shared pictures (the Android probe fails): the row says Frame Generation is not available, the game runs as with Off |
| `PSPRECOMP_FG_DUMP` | any | Test: a screenshot also writes the scene and HUD layers |
| `PSPRECOMP_FG_DUMP_GEN` | folder | Test: once `<folder>/go` exists, writes 24 generated frames with what they were made of |
| `PSPRECOMP_FG_TEST_GATE` | `1`, `2` or ms | Test: the frame generator takes over from frame replay at once and stays (`1`, and the back-off never switches it off; `2`, back-off as ever), or changes every that many ms |
| `PSPRECOMP_FG_MAX_HOST_MS` | 12..40 ms (default 12; Android 28) | Test: how long the frame generator may take before its picture is dropped; the schedule may be delayed by 4 ms more than this. Wider shows more generated pictures on a slow GPU and adds input delay |
| `PSPRECOMP_TEST_TAKE_SLOW` | ms | Test: each replayed picture is shown that much later, so that drawing is the faster way (`fg_check.py` case `gates`) |
| `PSPRECOMP_FG_ENGINE_FILE` | file | Test: `mako` / `lsfg`, optionally followed by a Frame Gen Mode, written there changes them in a running game. Also `off` / `2x` (the mode), `menu` (as with a menu open), `newfight`, `stepback` (as if generation did not pay) |
| `PSPRECOMP_FG_TEST_COPY` | `=1` | Test: a copy of the real frame goes out instead of the generator's picture (fg_check must fail on it) |
| `PSPRECOMP_FG_TEST_GLIBC` | version | Test (Linux): the glibc version taken as the system's, for the old-glibc message |
| `PSPRECOMP_FG_TEST_HUDFEED` | `=1` or `x0,y0,x1,y1` | Test: the HUD goes through the engine too (only that rectangle, in PSP pixels) |
| `PSPRECOMP_FG_TEST_HUDHASH` | `=1` | Test (fg_check `hudsame`): a hash of the HUD layers, read back from what goes out |
| `PSPRECOMP_FG_TEST_LAYER` | `=1` | Test (fg_check `layer`): logs the game module's layer each picture went out with |
| `PSPRECOMP_FG_TEST_PROGRAM` | file | Test: run this as the host instead (a missing or broken one) |

With a mode on at the start the game also sets `DISABLE_LSFGVK=1` and `DISABLE_MAKO=1`, which programs it starts inherit.

### `PSPRECOMP_DYNAMIC_RES`
On unless `0`. Vulkan only. A battle holds the player's frame cap by lowering the live render scale in 0.1x steps, between 1x and the
chosen scale (`runtime/include/psp_dynres.h`). Also Settings > Graphics > Dynamic Resolution (saved as `dynamic_res=0|1`, wins over this variable).
Each change is logged as `[DYNRES] 8x -> 5.4x: gpu .. ms, frame .. ms (slowest ..), goal 60 fps`. `PSPRECOMP_TEST_RS_FILE=<file>` (with it on) draws at the chosen scale while the file is there, else 1x. `PSPRECOMP_TEST_RS_CYCLE=<seconds>` (with it on)
changes the scale every so many seconds whatever the load: `slowest` on the next line is the worst frame after the switch.
On a virtual display (Xvfb) with the NVIDIA driver the present call waits for the GPU; measure there with `PSPRECOMP_VK_NO_PRESENT=1`.

### `PSPRECOMP_DISC0`
- **Read in:** `runtime/src/main.cpp`
- **Type:** env (path string).
- **Default:** `./disc0`.
- **Effect:** Overrides the disc0 directory the I/O layer maps
  (`disc0:/...` guest paths). If the path does not exist the runtime warns and
  continues with no game data.
- **Set it when:** running against an extracted ISO that is not in `./disc0`.

### `PSPRECOMP_STRICT`
- **Read in:** `runtime/src/psp_dispatch.cpp`, `runtime/src/main.cpp`,
  `runtime/src/hle/psp_hle_dispatch.cpp`
- **Type:** env (`=1` to enable).
- **Default:** off.
- **Effect:** On any `RECOMP_LOOKUP` miss, prints the address and calls
  `std::abort()` instead of returning the noop stub. Boot also probes a known
  invalid address to exercise the path. The HLE dispatch path honors it too.
- **Set it when:** you want a missing function to crash loudly (debugging) rather
  than silently no-op.

### `PSPRECOMP_GE_TEST`
- **Read in:** `runtime/src/main.cpp`
- **Type:** env (`=1` / first char `'1'`).
- **Default:** off.
- **Effect:** Runs the GE renderer self-test after GL init and reports PASS/FAIL,
  then continues booting.
- **Set it when:** verifying the renderer brings up independently of game assets.

### `PSPRECOMP_GE_TEST_ONLY`
- **Read in:** `runtime/src/main.cpp`.
- **Type:** env (`=1` / first char `'1'`). Implies `PSPRECOMP_GE_TEST`.
- **Default:** off.
- **Effect:** Runs the GE self-test, captures a frame (`frame.tga`), and exits
  `0` before the game thread starts.
- **Set it when:** capturing a renderer-only reference frame in CI/headless runs.

### `PSPRECOMP_SCREENSHOT`
- **Read in:** `runtime/src/psp_ge_draw.cpp`
- **Type:** env (path string; any non-empty value).
- **Default:** unset.
- **Effect:** Sets the file path the draw layer writes its captured screenshot
  to.
- **Set it when:** you want the captured frame written somewhere specific.

### `PSPRECOMP_PRESENT_STALE_MS`
- **Read in:** `runtime/src/psp_ge_draw.cpp` (declared in
  `runtime/include/psp_ge_draw.h`)
- **Type:** env (integer milliseconds).
- **Default:** `100`.
- **Effect:** Liveness-present budget. If content is dirty and no real
  page-flip happened within this many milliseconds, the front buffer is
  presented once (a no-flip safety net).
- **Set it when:** tuning the no-flip present heartbeat for a title that flips
  rarely.

### `PSPRECOMP_CB_OLD`
- **Read in:** `runtime/src/hle/psp_hle_kernel_thread.cpp` (the table: `runtime/include/hle/psp_callbacks.h`)
- **Type:** env (`=1`).
- **Default:** off.
- **Effect:** By default all pending callbacks (`sceKernelCreateCallback`) of a thread run on that thread while it is in a callback wait,
  the vblank wait `sceDisplayWaitVblankStartCB` included. With `=1` one callback runs per check, on whichever thread checks, and none in the
  vblank wait. An ad-hoc group always uses the second way, so that linked players keep the same loading steps. A game module can leave the
  callbacks to the other threads for a time (`psp_kernel_callbacks_elsewhere`; Dissidia: in a fight, `games/dissidia/docs/loading.md`).
- **Set it when:** comparing loading times, or looking for the cause of a callback in the wrong place.

### `PSPRECOMP_DELAY_OLD`
- **Read in:** `runtime/src/hle/psp_hle_kernel_thread.cpp`
- **Type:** env (`=1`).
- **Default:** off.
- **Effect:** `sceKernelDelayThread` sleeps with the standard library (up to 2 ms late on Windows) instead of the exact wait of `psp_wait.h`.
- **Set it when:** comparing the pacing of a guest thread.

### `PSPRECOMP_READAHEAD`
- **Read in:** `runtime/src/psp_readahead.cpp`
- **Type:** env (`=0` turns it off).
- **Default:** on.
- **Effect:** Disc files of 256 KB to 16 MB that the game opens, and files a game module announces, are read once in the background so that the
  game's own reads find them in the system's file cache. One thread of the lowest priority, only while the game itself has read nothing for
  100 ms. `PSPRECOMP_IO_LOG=1` prints what it read.
- **Set it when:** comparing hitches at loads with a cold file cache.

### `PSPRECOMP_AUDIO_ADAPT`
- **Read in:** `runtime/src/hle/psp_audio_sink.cpp` (the rules: `runtime/include/hle/psp_audio_depth.h`)
- **Type:** env (`=1`).
- **Default:** off.
- **Effect:** The sound is heard after a queue of 64 ms (`PSPRECOMP_AUDIO_LAT_MS`) and the device's own buffer (`PSPRECOMP_AUDIO_DEV_SAMPLES`,
  1024 frames = 23 ms). With `=1` the queue of each source follows the machine: down in steps of 4 ms, to 28 ms at the least, as long as 12 ms
  were left after every device callback of the last 10 s; an underrun raises it by 16 ms at once and the depth where it happened is not tried
  again. The device buffer is 512 frames (not on Android). While files are loaded and while an ad-hoc group is joined the queue is 64 ms.
  Ignored when `PSPRECOMP_AUDIO_LAT_MS` is given.
- **Set it when:** measuring how short the sound's delay can be on a machine; `PSPRECOMP_AUDIO_STATS=1` prints underruns and depth every 5 s.

### `PSPRECOMP_GEOM_SELFTEST`
- **Read in:** `runtime/src/psp_ge_draw.cpp`
- **Type:** env (any non-empty value).
- **Default:** off.
- **Effect:** Synthesizes exactly one real type-4 (TRIANGLE_STRIP, non-clear,
  non-sprite) draw through the real counter + sentinel path, for the geometry
  verification harness (`scripts/verify_geometry.sh`).
- **Set it when:** running the geometry verification harness.

---

## Scheduler (#66)

### `PSPRECOMP_PREEMPT`
- **Read in:** `runtime/src/psp_scheduler.cpp` (declared in
  `runtime/include/psp_scheduler.h`); the emitter
  (`crates/psp-emitter/src/cpp_generator.rs`,
  `crates/psp-emitter/src/function.rs`) emits the back-edge preemption point
  unconditionally and documents the flag.
- **Type:** env (exactly `1`).
- **Default:** off.
- **Effect:** Default-off, the emitted loop back-edge `sched_preempt(ctx)` call
  only reloads `ctx->preempt_budget` and returns — guest behavior is identical
  to the pre-#66 scheduler. With `=1` it additionally takes a fair cooperative
  yield so a syscall-free busy-poll reaches a reschedule point. Read once and
  cached.
- **Set it when:** evaluating the preemptive-yield path (e.g. a many-boot
  freeze-rate harness, `docs/SCHEDULER-DESIGN.md` §6). Leave unset for the default baseline.

---

## Build options (CMake)

Passed at configure time: `cmake -B <dir> -S runtime -D<NAME>=<VALUE>`.

### `PSPRECOMP_OUTPUT_DIR`
- **Defined in:** `runtime/CMakeLists.txt`
- **Type:** cmake (`PATH`, cache variable).
- **Default:** `${CMAKE_CURRENT_SOURCE_DIR}/../output` (the in-repo `output/`).
- **Effect:** The recompiler output directory the runtime builds against. Must
  contain a generated `CMakeLists.txt` and define the `psp::recomp` alias target,
  or configure fails with the regenerate hint.
- **Set it when:** building the runtime against an output directory outside the repo, e.g.
  `-DPSPRECOMP_OUTPUT_DIR=$WORK/output` (what `games/dissidia/tools/pipeline.sh` passes).

### `PSPRECOMP_GAME`
- **Defined in:** `runtime/CMakeLists.txt` (also referenced by
  `runtime/tools/purity_gate.sh`, `runtime/src/psp_game_default.cpp`,
  `runtime/include/psp_game_module.h`, and every `games/<id>/runtime/*.cpp`
  via the build).
- **Type:** cmake (`STRING`, cache variable).
- **Default:** `dissidia`.
- **Effect:** Selects the `games/<id>/runtime/*.cpp` module compiled into the
  runtime (exactly one strong `psp_game_module()` definition per build).
  `none` (or empty) compiles `src/psp_game_default.cpp` — a pure generic build
  with zero game hooks. An unknown id with no sources is a fatal error.
- **Set it when:** building the generic runtime
  (`-DPSPRECOMP_GAME=none`) or a non-default game module.

### `PSPRECOMP_ALLOW_STALE`
- **Defined in:** `runtime/CMakeLists.txt` (`option()`).
- **Type:** cmake (`option`, `ON`/`OFF`) — see also the pipeline-side env use
  above.
- **Default:** `OFF`.
- **Effect:** Turns the configure-time output-staleness fingerprint mismatch
  into a warning instead of a fatal error.
- **Set it when:** intentionally configuring against a stale `output/`.

> Internal CMake locals (`PSPRECOMP_REGEN_CMD`, `PSPRECOMP_FP_RESULT`,
> `PSPRECOMP_FP_OUTPUT`, `PSPRECOMP_FP_ERROR`) are not user-settable; they hold
> the regenerate-command string and the fingerprint-check sub-process results.

---

## Debug and trace flags (advanced)

Everything below is for investigation only. None is needed for a normal
recompile-build-run cycle. Trace flags exist to gate logging that can produce
gigabytes per minute; probe flags add read-only diagnostics; the remaining
flags toggle individual experimental fixes/band-aids in a game module.

### Generic runtime trace / diagnostics

| Flag | Read in | Activation | Effect |
|------|---------|------------|--------|
| `PSPRECOMP_PC_TRACE` | `runtime/src/psp_dispatch.cpp` (declared `crates/psp-emitter/src/cpp_generator.rs`) | `=1` | Logs every generated-function entry with per-address frequency counting; dumps a summary at exit. No-op otherwise. |
| `PSPRECOMP_FUNC_TRACE` | `runtime/src/psp_dispatch.cpp` | `=1` | Turns the per-function-entry bookkeeping of `psp_trace_checkpoint` on (last/previous function address, the 32-entry ring used by `[LOOKUP_MISS_CTX]`/`NANTRAP`/`FN_WATCH_RING`/`PKG_TRACE` dumps, the cross-thread ring behind the debug socket `I` command). **Off by default**: the checkpoint is then one load and a return (it ran on every generated function entry, ~6% of the game thread). Also switched on by `MEM_WATCH`, `ARG_WATCH`, `FIRSTCALL`, `LKP_LOG`, `PC_TRACE`, `VFPU_NANTRAP`, `FN_WATCH_RING`, `PKG_TRACE` and the debug socket `M` command. |
| `PSPRECOMP_SHOT_KEY` | `runtime/src/psp_ge_draw.cpp` | hex number | The debug socket's `S <file>` writes the render target with this key (e.g. `044000`) instead of the current one. `FT <n>` logs every draw of the next n frames (`[FTRACE]`), with colour, vertex address and, for screen effects, the texture transform and vertices |
| `PSPRECOMP_MEM_LOG`, `PSPRECOMP_MEM_MAP` | `runtime/src/psp_mem_report.cpp` | seconds / `=1` | The log has one `[MEM] <when>: resident N MB, own N MB, peak N MB \| <owner> N MB, ...` line where a scene starts or ends (start, menu, battle start, battle end, 600 frames into a menu or a battle, the rollback tracker's start and stop). `resident` is what is in RAM, `own` the process's own memory without files and libraries (Windows: everything it has committed, Linux: what it has touched), the names after the bar are the big owners' own counts (`psp_mem::owner`). MEM_LOG adds such a line every so many seconds. MEM_MAP adds to every line the sums per kind of memory and the 20 largest regions of the address space (some milliseconds each time). |
| `PSPRECOMP_ASYNC_PRESENT` | `runtime/src/psp_render_queue.cpp`, `hle/psp_hle_display.cpp` | `=1` | Frame pipelining prototype: `sceDisplaySetFrameBuf` returns once the present is queued instead of when the render thread has finished it, so the next frame's game logic overlaps the present. Default off. |
| `PSPRECOMP_REPLAY`, `PSPRECOMP_REPLAY_LOG` | `games/dissidia/runtime/framerate.cpp`, `runtime/src/psp_replay.cpp` | `=0` / `=1` | Frame replay (docs/GRAPHICS.md): `0` turns it off, a fight above 30 fps then runs the game's drawing code for every picture. `_LOG=1`: a `[REPLAY]` line every 5 s. |
| `PSPRECOMP_NET_REPLAY` | `games/dissidia/runtime/framerate.cpp` | `=0` | Linked sessions use drawn-only frames instead of the frame replay (games/dissidia/docs/frame-rate.md). |
| `PSPRECOMP_TAKES`, `PSPRECOMP_TAKE_LOG`, `PSPRECOMP_TAKE_CHECK` (`_PLAYS`, `_T`, `_ALL`, `_SELF`, `_DIR`) | `runtime/src/psp_ge_draw.cpp`, `psp_render_queue.cpp` | `=0` / number | The recordings behind the frame replay: off, what they hold, and the comparison with drawing the usual way (docs/GRAPHICS.md "Frame replay"). |
| `PSPRECOMP_REPLAY_LIST_WAITS_OLD` | `runtime/src/psp_replay.cpp` | `=1` | Frame replay draws up to 3 pictures in a row even when each has to wait for the graphics card, as before: with an unlimited frame rate a game frame then waits behind them and the delay stays high after a hitch. |
| `PSPRECOMP_REPLAY_STEP_OLD` | `games/dissidia/runtime/framerate.cpp` | `=1` | Online, frame replay switched on after a drawn-only pass leaves the fight standing still for up to 12 s, as before 26 Dec (games/dissidia/docs/frame-rate.md; check `net_replay_flip`) |
| `PSPRECOMP_SAVE_DIRECT_OLD` | `runtime/src/hle/psp_hle_utility.cpp` | `=1` | Saves are written straight over the old files and a failed write is reported as saved, as before 26 Dec (games/dissidia/docs/savedata.md; test `savedata_hle`) |
| `PSPRECOMP_TEST_REPLAY_FLIP` | `games/dissidia/runtime/framerate.cpp` | ms | Test aid: frame replay is off every other so many ms of a fight, to compare speed on the same picture (two runs of a fight do not show the same view, and the ray-traced pass took 9 or 16 ms depending on it). |
| `PSPRECOMP_VK_RT_PLAINMEM_OLD` | `runtime/src/vk/psp_vk_rt.cpp` | `=1` | The ray-tracing triangles stay in the first memory the CPU reaches, as before, also where the CPU reaches all of the card's memory. |
| `PSPRECOMP_CAPTURE_RING_OLD` | `runtime/src/psp_ge_draw.cpp` | `=1` | Every fighter-capture job slot keeps its decoded vertices, and a scene does not start at the first slot again but goes round all 1024 slots, as before (several GB with big character models). |
| `PSPRECOMP_TAGTEAM_READYUSED_OLD` | `games/dissidia/runtime/tagteam.cpp` | `=1` | After a match the members' old READY still counts until they are back on the players screen, as until 28 Dec (check `mp_ready_used`) |
| `PSPRECOMP_TAGTEAM_TEST_READYKEEP` | `games/dissidia/runtime/tagteam_menu.cpp` | `=1` | Test aid: this copy keeps its READY after a match (check `mp_ready_used`) |
| `PSPRECOMP_TAGTEAM_CPUPANEL_OLD` | `games/dissidia/runtime/tagteam_menu.cpp` | `=1` | The host cannot edit the CPUs of Team 1 / 2 / 3 vs 3, nor any CPU's job below 3 FIGHTERS, as until 28 Dec (check `mp_ffa_cpu_pick`) |
| `PSPRECOMP_TAGTEAM_READYLOOK_OLD` | `games/dissidia/runtime/tagteam_menu.cpp` | `=1` | A pressed READY is green text on the plain button, as until 28 Dec |
| `PSPRECOMP_PRO_PUMPHOOK_OLD` | `runtime/src/hle/psp_adhoc_pro.cpp` | `=1` | PPSSPP-compatible play with Extras on: the game module's own exchanges (packs, skins) get no pump, so a fight waits for the skins for good, as until 28 Dec |
| `PSPRECOMP_TAGTEAM_EARLYTAG_OLD` | `games/dissidia/runtime/tagteam.cpp` | `=1` | Players and CPUs can tag in and out while the opening lines still run, as until 26 Dec (a CPU whose gear starts it at a tenth of its HP did). |
| `PSPRECOMP_TAGTEAM_PORTSWEEP_OLD` | `games/dissidia/runtime/tagteam.cpp` | `=1` | From the 2nd battle of a session on, the big panel stays on the first opponent, as before 26 Dec (check `sp_battle_reset`) |
| `PSPRECOMP_TAGTEAM_BURSTWAIT_OLD` | `games/dissidia/runtime/tagteam.cpp` | `=1` | A player who waits for a tag-in sees the spectating camera during an EX Burst of two others, as before 26 Dec (check `sp_ffa_burst_wait`) |
| `PSPRECOMP_TAGTEAM_STAGEBRV_OLD` | `games/dissidia/runtime/tagteam.cpp` | `=1` | The stage Bravery number keeps a kept-off break's old total and climbs to 9999, as before 26 Dec (check `sp_ffa_stagebrv`) |
| `PSPRECOMP_TAGTEAM_RESERVE_COL_OLD` | `games/dissidia/runtime/tagteam_hud.cpp` | `=1` | More than three reserve rows a side stay in one column, over the fighter panels, as before 26 Dec |
| `PSPRECOMP_TAGTEAM_MINIMAP_SIDE_OLD` | `games/dissidia/runtime/tagteam_hud.cpp` | `=1` | The mini map stays on the right, over two fighter panels in a free-for-all of six, as before 26 Dec (check `sp_ffa_solo`) |
| `PSPRECOMP_TTRB_OWNPAGES_DROP_OLD` | `games/dissidia/runtime/tagteam_net.cpp` | `=1` | Tag, team and FFA battles: the host drops a repairing player's request for pages only that player has written, as before 27 Dec (each repair waits 3 s and leaves them wrong) |
| `PSPRECOMP_ROLLBACK_RS_LIVEDT_OLD` | `games/dissidia/runtime/rollback.cpp` | `=1` | A repair puts the frame timer's step back as read after the undo, as before 27 Dec (above 30 fps the next frame's timers can stand still) |
| `PSPRECOMP_NETSYNC_WIDE_NOLOCK` | `games/dissidia/runtime/netplay.cpp` | `=1` | `PSPRECOMP_NETSYNC_WIDE` without the lock blocks (a new fighter's holds leftover words: a false alarm at its first frames) |
| `PSPRECOMP_FXTIMER_RNG_OLD` | `games/dissidia/runtime/framerate.cpp` | `=1` | Lock-step battles: the fighter update's effect functions (0885436C, 08851974, 08859844) draw from the running effect sequence as before, so a fighter's effect timer (+0xD3C) can differ between copies with other cameras |
| `PSPRECOMP_FXHEAP_OLD` | `games/dissidia/runtime/hooks_models.cpp` | `=1` | The effect engine's heap (all playing effects) keeps the retail 256 KB instead of 1 MB: full within a minute of a 3v3, an effect is then dropped (`[FXHEAP] full`) and its projectile can end on one copy only |
| `PSPRECOMP_TEST_FXHEAP_FILL` | `games/dissidia/runtime/hooks_models.cpp` | bytes | Test: this much of the effect engine's heap stays in use from the start (`mp_fx_heap`) |
| `PSPRECOMP_FXTIMER_LOG` | `games/dissidia/runtime/framerate.cpp` | `=1` | `[FXTIMER] frame F ACTOR reload N`: each reload of that timer |
| `PSPRECOMP_TEST_FXLCG_DRAW` | `games/dissidia/runtime/framerate.cpp` | `=1` | Test: this copy makes one extra effect draw before each of those calls (what another camera does) |
| `PSPRECOMP_FXPOOL_LOG` | `games/dissidia/runtime/tagteam.cpp` | `=1` | With `PSPRECOMP_TAGTEAM_LOG`: how many effects the `[FXJUMP]` watch sees, every 10 s |
| `PSPRECOMP_MODS_START_OLD` | `games/dissidia/runtime/hooks_io.cpp` | `=1` | At start every question about the installed mods goes to the disk again (which are on, NT or not, files a folder cannot have), and the Japanese voice pack is only listed when the package index is built, as until 26 Dec. |
| `PSPRECOMP_QUALITY_SPLIT` | `runtime/src/psp_settings.cpp` | `=0` | Split screen: Automatic quality stays what it is for one picture (now a step lower and at most Medium for two views, Low for three or four, and no ray tracing). |
| `PSPRECOMP_REPLAY_GATE_ONCE_OLD` | `runtime/src/psp_ge_draw.cpp` | `=1` | One look of 1.5 s decides whether frame replay is worth it, for 30 s and longer, as until 28 Dec (now: two in a row, a first hold of 5 s, and sooner again where the drawing slows down). |
| `PSPRECOMP_REPLAY_GATE_OLD` | `runtime/src/psp_ge_draw.cpp` | `=1` | Frame replay stays on unless the machine shows 15 % more pictures without it, and is only compared below three quarters of the goal, as until 26 Dec (now: it must show about 15 % more than drawing does, and is compared below nine tenths). |
| `PSPRECOMP_TAKE_HOLD_OLD` | `runtime/src/vk/vkgl_core.cpp` | `=1` | A recording that was played and dropped still holds what is freed after it, as until 26 Dec: with ray tracing the graphics memory fills up once the frame replay stops (check `sp_replay_rt_free`) |
| `PSPRECOMP_TEST_FREE_EACH_FRAME` | `runtime/src/vk/vkgl_core.cpp` | `=1` | Test aid: one empty free in every frame, as ray tracing causes on a slow graphics chip (check `sp_replay_rt_free`) |
| `PSPRECOMP_REPLAY_GATE` | `runtime/src/psp_ge_draw.cpp` | `=0` | Frame replay also where the machine was measured to show more pictures without it (docs/GRAPHICS.md "Frame replay"). |
| `PSPRECOMP_TAKE_FLATTEN_OLD` | `runtime/src/psp_ge_draw.cpp` | `=1` | A list recorded for the replay gets the fighters as separate triangles, twice, as before (a recorded list with NT models then takes about twice as long). |
| `PSPRECOMP_FXAA_OLD` | `runtime/src/psp_post.cpp` | `=1` | FXAA blends up to 8 texels along an edge, as before (holes in the strokes of the game's text, worst at a 2x render scale). |
| `PSPRECOMP_TEXT_SCALE_OLD` | `runtime/src/hle/psp_hle_font.cpp` | `=1` | HD text is read at the present render scale, not the one it was drawn at, as before 27 Dec: raising the render scale while a caption is on the screen crashes (test `run_hle_font_hd.sh`) |
| `PSPRECOMP_TEST_BENCH` | `runtime/src/psp_settings.cpp` | `<a><b>`, e.g. `00` | Test: answers the two questions after Graphics > Benchmark by itself, three seconds each (0 = the first button), then "Close the game". The benchmark itself starts with `benchmark_start=1` in settings.ini. |
| `PSPRECOMP_TEST_AUTO_LEARN`, `PSPRECOMP_TEST_AUTO_ONCE` | `runtime/src/psp_settings.cpp` | presence | Test: with a settings file of its own (`PSPRECOMP_SETTINGS`), let the Automatic quality learn from fights / switch to Automatic once, as in a normal start. [GRAPHICS.md](GRAPHICS.md#quality-presets). |
| `PSPRECOMP_TEST_QUALITY_CYCLE` | `runtime/src/psp_settings.cpp` | `<seconds>:<step>;<step>...` | Test: the quality presets in turn inside one fight, a step = `<preset>[,<row>=<value>][,replay=0\|1]` (rows as in settings.ini). `[QCYCLE]` lines: pictures a second, the slowest second, GPU ms a picture. Saves nothing and ignores the player's own rows. |
| `PSPRECOMP_RESTART_ENV_OLD` | `runtime/src/psp_settings.cpp` | `=1` | "Restart now" hands the exported settings to the new game as launch options, as before (Automatic quality then stays at a 2x render scale). |
| `PSPRECOMP_TAKE_VSRC_COPY_OLD` | `runtime/src/vk/vkgl_core.cpp` | `=1` | A recording whose vertices outgrow their buffer copies them to the bigger one, as before: the CPU then reads the card's memory (250 ms for each of the first recordings of a fight with big models). |
| `PSPRECOMP_TAKE_HDR_OLD` | `runtime/src/psp_ge_draw.cpp` | `=1` | No frame replay while HDR highlights are on, as before the highlight layer could be replayed. |
| `PSPRECOMP_TAKE_FXSHADER_OLD` | `runtime/src/psp_fx_shader.cpp` | `=1` | No frame replay while an `fx_shaders` pack is on, as before its overrides could be replayed. |
| `PSPRECOMP_TAKE_FX_OLD`, `PSPRECOMP_TAKE_SSR_OLD`, `PSPRECOMP_TAKE_RT_OLD` | `runtime/src/psp_screenfx.cpp` | `=1` | No frame replay while any screen effect / screen-space reflections / ray tracing is on, as before they could be replayed (docs/GRAPHICS.md "Frame replay"). |
| `PSPRECOMP_TAKE_HEAVY_OLD` | `runtime/src/psp_ge_draw.cpp` | presence | After a scene over `PSPRECOMP_TAKE_HEAVY_TRIS` frame replay may come back 2 s later instead of a minute after the last such scene: with NT models it went on and off in the middle of a fight |
| `PSPRECOMP_TAKE_HEAVY_TRIS` | `runtime/src/psp_ge_draw.cpp` | number | No frame replay while the fighters are more triangles than this for the rays, or half of it for the fighter mask (default 400000; NT models, several fighters near): recorded, the vertices of each go to the graphics card twice. |
| `PSPRECOMP_INTERP` (`_GUESS`, `_TURN`, `_MESH`, `_SPLINE`, `_2D`, `_LOG`, `_TRACE`, `_DUMP`) | `runtime/src/psp_ge_draw.cpp`, `vk/vkgl_core.cpp` | `0` / `1` / `2`, `=0` | Drawing the frames between two gameplay frames, its parts one by one, and its logs (games/dissidia/docs/frame-rate.md "Drawing the frames between"). |
| `PSPRECOMP_IO_LOG` | `runtime/src/hle/psp_hle_io.cpp`, `psp_hle_kernel_thread.cpp` | `=1` | A line for every file read and callback; otherwise only the first ones are printed. |
| `PSPRECOMP_VK_NO_PRELOAD` | `runtime/src/vk/vkgl_api.cpp` | presence | Do not open the Vulkan driver on a thread of its own at the start. |
| `PSPRECOMP_LAYER_CLOCK_OLD` | `runtime/src/psp_ge_draw.cpp` | presence | The team HUD goes after its time by the wall clock again: one frame longer than 0.2 s and the next picture has none (`ctest -R layer_clock`). |
| `PSPRECOMP_WALLCACHE_OLD` | `runtime/src/psp_ge_draw.cpp` | presence | The walls kept for the camera and the mini map: pieces that move stay 30 s too, and the map is cut anew whenever their number changes (check `sp_target_lines`). |
| `PSPRECOMP_VK_PRELOAD_OLD` | `runtime/src/vk/vkgl_api.cpp` | presence | The window does not wait for that thread's Vulkan instance: a crash at the start (check `tools/start_test.py`). |
| `PSPRECOMP_SETTINGS_CHECK` | `runtime/src/hle/psp_settings_render.inc` | presence | Paint every picture of the settings menu a second time from nothing and compare (`[SETTINGS]` lines). |
| `PSPRECOMP_CAM_EVEN_OLD` | `games/dissidia/runtime/camera.cpp` | presence | The camera's uneven steps above 30 fps, from before the fix (A/B test). |
| `PSPRECOMP_GAME_SLOW`, `PSPRECOMP_GE_SLOW` | `games/dissidia/runtime/framerate.cpp`, `runtime/src/psp_render_queue.cpp` | `<ms>:<every>` | Test aids: the game thread in a fight, or the render thread, stands still for `<ms>` after every `<every>`-th frame or display list (`PSPRECOMP_GE_SLOW=<ms>:<every>:busy`: keeps its core busy instead). With `PSPRECOMP_GE_SLOW_FILE=<path>` the second only while that file exists. |
| `PSPRECOMP_LATE_CAMERA`, `_ROOM`, `_LEAD`, `_TEST`, `_LOG` | `games/dissidia/runtime/camera.cpp` | `=0` / number | Camera at the display's rate (games/dissidia/docs/frame-rate.md "Frame replay"): `0` turns it off. `_ROOM=<percent>`: how much wider the game draws (default 12). `_LEAD=<ms>`: fixed look-ahead of the game's frames instead of the measured one. `_TEST=<yaw>[,<pitch>]`: every picture turned by that much more (radians). `_LOG=<n>`: a line for each of the first n pictures. |
| `PSPRECOMP_TEX_HASH_MEMO` | `runtime/src/psp_ge_texture.cpp` | `=0` disables | Texture content-hash memo (see VULKAN_PORT.md). Default on. |
| `PSPRECOMP_MODEL_LOD` | `runtime/src/psp_model_lod.cpp` | `0` / `2` | `0`: no stand-ins at all (rays too); `2`: draw every high-detail replacement fighter as its stand-in. Not set: far fighters only, when the Mods page's "Simple When Far" (`model_lod`) is on. |
| `PSPRECOMP_MODEL_LOD_SIZE` | `runtime/src/psp_model_lod.cpp` | size (0.12) | The size on screen (share of the picture height that one unit takes, about half a fighter) below which a fighter counts as far. `0`: never far, rays keep the stand-ins (measures "Simple When Far" alone); `99`: always far. Only acts with "Simple When Far" on. |
| `PSPRECOMP_MODEL_LOD_LOG` | `runtime/src/psp_model_lod.cpp` | `=1` | Logs every change between far (stand-in) and near (full model), with the size. |
| `PSPRECOMP_MODEL_LOD_RAYS` | `runtime/src/psp_model_lod.cpp` | `=0` / `=1` | Ray-traced shadows and reflections see a high-detail replacement fighter as its stand-in (`.lod`, `psp_model_lod.h`), the picture keeps the full model. Not set: the Mods page's "HD Models: Original Model Shadows" (saved as `model_lod_rays`, default on). |
| `PSPRECOMP_TEX_CACHE_MB` | `runtime/src/psp_ge_texture.cpp` | MB | What the game's textures may take on the graphics card before the longest unused ones are deleted. Default: a sixteenth of the RAM and at most a quarter of the card's memory, 256 to 1024. Textures drawn in the last 600 display lists always stay. |
| `PSPRECOMP_TEXPACK_CACHE_MB` | `runtime/src/psp_tex_pack.cpp` | MB | Decoded texture-pack pictures kept in RAM, so a texture that comes back is not read from disk again. Default: a thirty-second of the RAM, 128 to 384 (384 when the RAM's size is unknown). |
| `PSPRECOMP_VK_RT` | `runtime/src/psp_screenfx.cpp`, `vk/vkgl_core.cpp` | `=0` .. `=3` | Initial level of Ray-Traced Shadows (off, Low, Medium, High; settings row, saved as `rt_shadow_level`). Not set and nothing saved: the GPU's level (`psp_rt_level_for` in `psp_rt.h`): 3 on a graphics card with 10 GB or more, 2 on a smaller one, 0 on integrated graphics (Steam Deck, phones: too slow), a GeForce GTX or a CPU renderer (no ray tracing hardware). (The row shows on Vulkan with a ray-query GPU). The Vulkan layer always creates the ray-query device when the GPU has it (Android: the phone's own Adreno 740 driver has it; a Turnip custom driver may too) (`PSPRECOMP_VK_NO_RT=1` at start prevents that); the switch decides whether scenes are captured and the contact shadows are traced. Needs `PSPRECOMP_CONTACT_SHADOWS` > 0. |
| `PSPRECOMP_RT_LOW_SIZE_OLD` | `runtime/src/psp_screenfx.cpp` | `1` .. `3` | 1: the screen effects and rays are drawn at half the picture size also with ray tracing at Low, as until 26 Dec, instead of a third. 2: turn and turn about every two seconds (to compare speed in one run), 3: every picture (to compare the look; with `PSPRECOMP_TAKES=0`) |
| `PSPRECOMP_RML_MESH_OLD` | `runtime/src/psp_ge_draw.cpp` | `1`, `2` | 1: the stage meshes (Relief) of the reflection mask are worked out corner by corner on the CPU and sent every picture, as until 26 Dec, instead of drawn from the buffers they lie in. 2: every other second (to compare one view) |
| `PSPRECOMP_RT_MEMO_OLD`, `PSPRECOMP_RT_MEMO_VERIFY` | `runtime/src/psp_ge_draw.cpp` | `=1` | Ray tracing's CPU side (issue #255). OLD: the stage's fixed draws, its small glow quads and the reflectivity mask's stage triangles are looked up / worked out again every frame. VERIFY (test): each remembered result is compared with a fresh one, `[RTMEMO]` lines count them. |
| `PSPRECOMP_TAGTEAM_OWNPARTY_OLD` | `games/dissidia/runtime/tagteam_menu.cpp` | `=1` | Online tag modes: retail's Party Select join messages place the members again (off: every copy places them itself from the member table). |
| `PSPRECOMP_TAGTEAM_OWNSTART_OLD`, `PSPRECOMP_TEST_OWNSTART_LAG` | `games/dissidia/runtime/own_session.cpp`, `games/dissidia/runtime/tagteam_menu.cpp` | `=1`, `=<ms>` | OLD: the start's confirm records go over retail's session again. LAG (test): this copy's records leave that much later. |
| `PSPRECOMP_LOADER_GUARD_OLD`, `PSPRECOMP_TEST_NPDRM_DELAY_MS` | `games/dissidia/runtime/loader_guard.cpp`, `runtime/src/hle/psp_hle_io.cpp` | `=1`, `=<ms>` | OLD: file requests may start inside another one again. DELAY (test): slow storage while an add-on file is opened; 80 with OLD hangs the game before the first fight. |
| `PSPRECOMP_LOADER_STALE_OLD` | `games/dissidia/runtime/loader_guard.cpp` | `=1` | A file request waits (up to 5 s) for the loader's busy word alone, also when a rollback put that word back and no request is running, as until 26 Dec: both online players froze for 5 s. |
| `PSPRECOMP_TAGTEAM_OVFREC_OLD` | `games/dissidia/runtime/tagteam.cpp` | `=1` | An online player past the 10th no longer builds its own fighter record rows (every copy then uses its own save for them: desync). |
| `PSPRECOMP_RT_LEN`, `PSPRECOMP_RT_DEBUG`, `PSPRECOMP_CONTACT_AMT` | `psp_screenfx.cpp`, `psp_ge_draw.cpp`, `vk/*` | float / presence / float | Ray length (default 40 world units); log the ray-query scene build; override the contact-shadow strength (1.0 with `PSPRECOMP_SSAO=0` makes the shadow mask visible). |
| `PSPRECOMP_SELF_SHADOW`, `PSPRECOMP_RT_SELF_LEN` | `psp_ge_draw.cpp`, `psp_screenfx.cpp` | `1` / float | `1`: fighters shadow their own bodies again (off by default: the low-poly models and their hair / fur cards blotched faces and bodies; the stage and objects still shadow fighters). On a fighter pixel, fighter triangles closer than `PSPRECOMP_RT_SELF_LEN` world units (default 3) along a ray-traced shadow ray are treated as its own body. |
| `PSPRECOMP_FX_DEPTH_SNAP`, `PSPRECOMP_FX_SHOW` | `runtime/src/psp_screenfx.cpp` | `=0` / seconds | DEPTH_SNAP=0: the screen-space passes read the depth unsnapped as before (at render scale 2 a half-resolution pixel centre is on a depth texel border; Adreno rounded it inconsistently and AO / ray-traced shadows drew lines on walls). FX_SHOW=<s>: from <s> seconds after the first 3D frame the picture is the AO x shadow factor alone (debug). |
| `PSPRECOMP_REFLECTIVITY`, `PSPRECOMP_REFL_MASK_DEBUG`, `PSPRECOMP_REFL_LOG` | `runtime/src/psp_refl_table.cpp`, `psp_screenfx.cpp`, `psp_ge_draw.cpp` | path / presence | Which surfaces reflect (issue #2, docs/GRAPHICS.md "Screen-space effects"). REFLECTIVITY: the per-texture reflectivity file (default `reflectivity.txt` in the working directory; `<texture-pack id> <reflectivity> [roughness] [metal] [water]` per line, overrides the game's built-in list, re-read when it changes). REFL_MASK_DEBUG: tint reflective surfaces green by reflectivity. REFL_LOG: print each surface texture id once with its material and the stage id. `PSPRECOMP_REFL_BLUR` (half-res texels at roughness 1, default 10), `PSPRECOMP_REFL_BLUR_OFF`, `PSPRECOMP_REFL_ROUGH_JITTER` (ray-traced lobe at roughness 1, default 0.12): glossy reflections. `PSPRECOMP_REFL_WAVE` (0.8), `PSPRECOMP_REFL_WAVE_MAX` (0.08): how far a water material's ripples bend its reflection. |
| `PSPRECOMP_QUALITY` | `runtime/src/psp_settings.cpp` | `auto` / `battery` / `low` / `medium` / `high` / `ultra` | Quality preset (settings row, saved as `quality`). [GRAPHICS.md](GRAPHICS.md#quality-presets). |
| `PSPRECOMP_RELIEF` | `runtime/src/psp_relief.cpp` | `0`-`3` | Raised Surfaces: Off / Low / Medium / High (settings row, saved as `relief`). Unset: by the GPU. [GRAPHICS.md](GRAPHICS.md#surface-relief). |
| `PSPRECOMP_GRASS` | `runtime/src/psp_grass.cpp` | `0`-`3` | Grass: Off / Low / Medium / High (settings row, saved as `grass`). Unset: by the GPU. [GRAPHICS.md](GRAPHICS.md#grass). |
| `PSPRECOMP_TREES` | `runtime/src/psp_grass.cpp` | `0`-`3` | Leafy trees: Off / Low / Medium / High. Unset: the Quality preset. [GRAPHICS.md](GRAPHICS.md#trees). |
| `PSPRECOMP_CRYSTALS` | `runtime/src/psp_relief.cpp` | `0`-`3` | Crystals one sees into: Off / Low / Medium / High. Unset: the Quality preset. [GRAPHICS.md](GRAPHICS.md#crystals). |
| `PSPRECOMP_WIND_STEP` | `runtime/src/psp_grass.cpp` | ms | Moves the wind by this much every picture instead of by the clock, for films. [GRAPHICS.md](GRAPHICS.md#grass). |
| `PSPRECOMP_MARKS` | `runtime/src/psp_livefx.cpp` | `0`-`3` | The broken floor of a slam stays, with dust: Off / Low / Medium / High. Unset: the Quality preset. [GRAPHICS.md](GRAPHICS.md#living-stages). |
| `PSPRECOMP_WATER` | `runtime/src/psp_livefx.cpp` | `0`-`3` | Rings and splashes on water: Off / Low / Medium / High. Unset: the Quality preset. [GRAPHICS.md](GRAPHICS.md#living-stages). |
| `PSPRECOMP_AIR` | `runtime/src/psp_livefx.cpp` | `0`-`3` | What floats in a stage's air: Off / Low / Medium / High. Unset: the Quality preset. [GRAPHICS.md](GRAPHICS.md#living-stages). |
| `PSPRECOMP_LIVE_FLIP`, `PSPRECOMP_LIVE_LOG` | `runtime/src/psp_livefx.cpp` | seconds / presence | Switch the three above off and on every s seconds and log the GPU time of each; log each piece of a broken floor that is kept. |
| `PSPRECOMP_RELIEF_MAP`, `PSPRECOMP_RELIEF_LOG`, `PSPRECOMP_RELIEF_FLIP` | `runtime/src/psp_ge_texture.cpp`, `psp_relief.cpp` | path / presence / seconds | A rule file instead of the built-in rules; log stage textures without a rule; switch off and on every s seconds and log the GPU time. |
| `PSPRECOMP_VK_RT_REFL` | `runtime/src/psp_screenfx.cpp`, `psp_ge_draw.cpp`, `vk/*` | `=0` .. `=3` | Initial level of Ray-Traced Reflections (settings row, saved as `rt_refl_level`; same default level and availability as Ray-Traced Shadows). On, the floor reflection is a ray query along the reflected view ray (closest hit) instead of the screen-space march, and the Reflections row is hidden. Independent of `PSPRECOMP_VK_RT` (either one makes the draw path capture the frame's triangles + per-triangle colours). |
| `PSPRECOMP_RT_REFL_LEN`, `PSPRECOMP_RT_SKY_AMT`, `PSPRECOMP_RT_SKY_R/G/B` | `psp_screenfx.cpp` | float | Reflection ray length (default 300 world units, long enough to reach the sky dome); strength of a reflection of the sky relative to geometry (0.4: the floor texture already carries a baked sky); colour shown when the ray hits nothing and the sky is off screen (0.45 0.55 0.75). `PSPRECOMP_FX_SKY_DIST` (view units, default 150) decides what counts as the dome. |
| `PSPRECOMP_RT_REFL_SPLIT`, `PSPRECOMP_RT_REFL_DEBUG`, `PSPRECOMP_REFL_ONLY` | `psp_screenfx.cpp` | presence | Debug views for the ray-traced reflection. SPLIT: the left half of the picture keeps the screen-space reflection, the right half is ray-traced (same frame, so a screenshot is a before/after). DEBUG: tints the floor by what the ray found (red hit shaded by the triangle colour, green hit visible on screen, yellow sky from the picture, blue miss). REFL_ONLY: write the reflection layer instead of blending it (the game's glow pass saturates it; DEBUG is more useful). |
| `PSPRECOMP_RT_FX_SPLIT`, `PSPRECOMP_RT_FX_OFF`, `PSPRECOMP_RT_HIDDEN` | `psp_screenfx.cpp` | presence / float | Effects layer of the ray-traced reflection (blended, depth-tested, non-depth-writing draws: orbs, beams, auras, glass; traced as a second instance and blended over the opaque reflection). SPLIT: the left half of the picture has no effects layer, the right half does (same frame). OFF: never trace it. `PSPRECOMP_RT_HIDDEN` (default 0.45) scales colour and strength of a hit on a surface that is not visible on screen (its per-triangle colour is unlit). `PSPRECOMP_RT_REFL_DEBUG=2` tints only the right half (magenta = effect hit) so the left half stays normal. |
| `PSPRECOMP_GE_TRACE` | `runtime/src/psp_ge.cpp` | first char `'1'` | Enables GE command tracing. |
| `PSPRECOMP_HLE_TRACE` | `runtime/src/hle/psp_hle_dispatch.cpp` (declared `runtime/include/hle/psp_hle.h`); used by `scripts/diff_traces.sh` | `=1` | Every HLE call logs thread name + function name to stderr. Used to produce the runtime trace for the PPSSPP differential. |
| `PSPRECOMP_SEMA_TRACE` | `runtime/src/hle/psp_hle_kernel_sema.cpp` | `=1` | Gates the per-call WaitSema/Signal logs (≈1 GB/min during stalls) behind a flag. |

> `PSPRECOMP_SPLEAK` no longer exists — the shadow-stack sp-leak detector it
> gated was a game-tuned probe deleted in issue #47 Phase 5
> (`runtime/src/psp_dispatch.cpp` retains only the explanatory comment). It is
> listed here only so older notes referencing it are not mistaken for a live
> flag.

### Game-module flags

Flags read only by a game module live with that module in `games/<id>/runtime/` and are
compiled only under its `-DPSPRECOMP_GAME=<id>`. For Dissidia 012 see
`games/dissidia/README.md` and `games/dissidia/docs/steamdeck.md`; the `PSPRECOMP_WATCH_*` flags are in
`games/dissidia/docs/watch-mode.md`, the `PSPRECOMP_REPLAY_*` flags in `games/dissidia/docs/battle-replay.md`, and
`PSPRECOMP_SPECTATE_*` in `games/dissidia/docs/spectator.md`;
loading: `games/dissidia/docs/loading.md`; split screen: `games/dissidia/docs/split-screen.md`.

### Stereo prototype (issue #132, [VR.md](VR.md))

All read in `runtime/src/psp_vr.cpp` unless noted. Nothing here has an effect without `PSPRECOMP_VR_SBS` or `PSPRECOMP_XR`.

| Flag | Value | Effect |
|------|-------|--------|
| `PSPRECOMP_VR_SBS` | `1` / `2` | Both eyes side by side: `1` the game's camera, `2` the arena in front of the viewer. Unset: off. |
| `PSPRECOMP_VR_IPD` | metres, default 0.064 | Eye distance. |
| `PSPRECOMP_VR_SCREEN_DIST` | metres, default 6 | Distance at which both eyes see the same place on a monitor; `0` = parallel, as a headset wants. |
| `PSPRECOMP_VR_PANEL_DIST` | metres, default 4 | Distance of the HUD / menu panel. |
| `PSPRECOMP_VR_WORLD_SCALE` | default 1 | Arena view: size of the arena. |
| `PSPRECOMP_VR_HEAD` | `yaw,pitch,x,y,z` | A fixed head pose (degrees, metres). |
| `PSPRECOMP_VR_HEAD_SWAY` | degrees | The head turns left and right by this much, by wall clock. |
| `PSPRECOMP_VR_NOCULL` | `1` | Draw every stage object, also those outside the game's camera (`games/dissidia/runtime/camera.cpp`). |
| `PSPRECOMP_XR` | `1` | Use a headset through OpenXR (`vk/psp_xr.cpp`; Vulkan renderer). No headset: a message, then the window. On by default in the VR app; on a PC the setting Display > VR > VR Headset (`vr_headset`) (shown while a headset is connected) sets it, the variable wins. |
| `PSPRECOMP_XR_MIRROR` | `0` / `1` | PC: the window on the monitor does not show the left eye's picture (`psp_vr_mirror.cpp`) / shows it even when that holds the headset up (tests on a virtual screen). |
| `PSPRECOMP_AUDIO_LEAD_OLD` | `1` | Headset only: no longer fill the sound queue up (160 ms) in the seconds before a tag-in loads its fighter; on a Quest 3 the sound then cuts out. Without a headset it is never filled up. |
| `PSPRECOMP_VR_LOCKTAP_OLD` | `1` | View 2: every tap that moves the lock on is a dark step of its own, as before 26 Dec. |
| `PSPRECOMP_XR_VIEW` | `1` / `2` / `3` (3D window), default 1 | The view a headset starts with; wins over the saved choice (Settings > Display > VR > View). |
| `PSPRECOMP_VR_ASIDE` | degrees | Test aid: view 2 looks at the fight from this much further round, to check effects from the side. |
| `PSPRECOMP_VR_CULL` | `0` | Headset: also draws what neither eye can see (`psp_ge_draw.cpp`). |
| `PSPRECOMP_VR_CULL_VERIFY` | `1` | Self-check: draws left out before blending go the long way instead; logs how many of them would have been seen (must be 0). |
| `PSPRECOMP_XR_THREADS` | `0` | Android headset: only the render thread is named to the headset, not the game's thread (`psp_xr.cpp`). |
| `PSPRECOMP_XR_RATE` | Hz, e.g. `90` | The headset's display rate; wins over the saved choice (Settings > Display > VR > Refresh Rate). Left out when the headset does not offer it. |
| `PSPRECOMP_XR_BOOST` | `0`, `1` | `1` asks the headset for its highest performance level (made no difference on a Quest 3), `0` asks for none. |
| `PSPRECOMP_VR_DEPTH` | `0` / `1`, default `1` on Android, else `0` | The VR fragment shader writes its own depth, against missing pieces on the Quest's chip (`psp_ge_shader.cpp`). |
| `PSPRECOMP_VR_HUD_KEEP` | `0` | Draw the fight's HUD again on every picture. By default the pictures between two game steps show the last one again (`vr_hud_keep`). |
| `PSPRECOMP_VR_REPLAY` | `0` | No frame replay in a headset: the game's drawing code runs for every picture (docs/VR.md, "Frame replay in a headset"). |
| `PSPRECOMP_VR_TWO_PASS` | presence | Draws each eye on its own instead of both in one instanced draw (`psp_ge_shader.cpp`). |
| `PSPRECOMP_MENU_RENDER_SCALE` | scale | Default for Render Scale (Menus) when none is saved (`psp_settings.cpp`). In the Quest app Quality sets 3. |
| `PSPRECOMP_XR_LOADER` | path | The OpenXR loader library to open. |
| `PSPRECOMP_XR_TEST_TURN` | degrees, or `a,b` | Test aid: the head is turned this far to the left (the simulated headset lies still); with `b` it also sways by that many degrees, once in two seconds. |
| `PSPRECOMP_XR_TEST_FASTBOOT` | `1` | Test aid for Monado's simulated headset (20 Hz): only every tenth picture waits for it, every third in a fight. |
| `PSPRECOMP_XR_TEST_SWITCH` | seconds | Test aid: switches the view on its own. |
| `PSPRECOMP_VR_HUDLOG` | presence | VR: once a second everything the fight HUD and the menus draw: draw order, layer, sheet layout, owner in the HUD object, VR part, box (`games/dissidia/runtime/vr_hud.cpp`). |
| `PSPRECOMP_VR_HUD_SCALE` | `2` | VR: the fight HUD at two pixels per PSP pixel instead of three (softer, to measure what it costs). |
| `PSPRECOMP_VR_LOG` | presence; `2`; `3`; `4` | Every 120th picture: how each batch was placed, and each 2D draw of a fight (`psp_ge_draw.cpp`). `2` adds every 2D draw and clear, with depth and stencil state, of three pictures each of the fight, the pause menu and an EX Burst (`[VRF]`). `3` lists every 2D draw of one picture in 30 of a fight with its texture id, `4` of the menus too. |
| `PSPRECOMP_FRAME_DUMP` | `<dir>,<first>,<step>` | With a headset it also writes both eyes' and the HUD's picture; `tools/vr_view.py` puts together what an eye sees. |

## Where each flag is referenced

Consolidated `PSPRECOMP_*` flags discovered in-tree so contributors do not have to grep the codebase.

| Flag | Where referenced |
|------|------------------|
| `PSPRECOMP_ALLOW_STALE` | `docs/ENV_FLAGS.md`, `runtime/CMakeLists.txt` |
| `PSPRECOMP_AUDIO_ADAPT` | `docs/ENV_FLAGS.md`, `runtime/include/hle/psp_audio_sink.h`, `runtime/src/hle/psp_audio_sink.cpp` |
| `PSPRECOMP_CB_OLD` | `docs/ENV_FLAGS.md`, `games/dissidia/docs/loading.md`, `runtime/src/hle/psp_hle_kernel_thread.cpp` |
| `PSPRECOMP_COALESCE_DEBUG` | `crates/psp-cli/src/recompile.rs`, `docs/ENV_FLAGS.md` |
| `PSPRECOMP_CROSS_MID` | `ARCHITECTURE.md`, `CLAUDE.md`, `DEBUGGING.md`, `README.md`, `crates/psp-cli/src/config.rs` |
| `PSPRECOMP_DELAY_OLD` | `docs/ENV_FLAGS.md`, `games/dissidia/docs/loading.md`, `runtime/src/hle/psp_hle_kernel_thread.cpp` |
| `PSPRECOMP_DISC0` | `README.md`, `docs/ADDING_A_GAME.md`, `docs/ENV_FLAGS.md`, `runtime/src/main.cpp` |
| `PSPRECOMP_FP_ERROR` | `docs/ENV_FLAGS.md`, `runtime/CMakeLists.txt` |
| `PSPRECOMP_FP_OUTPUT` | `docs/ENV_FLAGS.md`, `runtime/CMakeLists.txt` |
| `PSPRECOMP_FP_RESULT` | `docs/ENV_FLAGS.md`, `runtime/CMakeLists.txt` |
| `PSPRECOMP_GAME` | `CLAUDE.md`, `DEBUGGING.md`, `README.md`, `runtime/CMakeLists.txt`, `runtime/include/psp_game_module.h`, `runtime/src/main.cpp` |
| `PSPRECOMP_GEOM_SELFTEST` | `docs/ENV_FLAGS.md`, `docs/GRAPHICS.md`, `runtime/src/psp_ge_draw.cpp` |
| `PSPRECOMP_GE_TEST` | `docs/ENV_FLAGS.md`, `docs/GRAPHICS.md`, `runtime/src/main.cpp` |
| `PSPRECOMP_GE_TEST_ONLY` | `docs/ENV_FLAGS.md`, `docs/GRAPHICS.md`, `runtime/src/main.cpp` |
| `PSPRECOMP_GE_TRACE` | `DEBUGGING.md`, `docs/ENV_FLAGS.md`, `docs/GRAPHICS.md`, `runtime/src/psp_ge.cpp` |
| `PSPRECOMP_HLE_TRACE` | `DEBUGGING.md`, `docs/ENV_FLAGS.md`, `runtime/include/hle/psp_hle.h`, `runtime/src/hle/psp_hle_dispatch.cpp`, `runtime/src/hle/psp_hle_kernel_sema.cpp` |
| `PSPRECOMP_NO_COALESCE` | `DEBUGGING.md`, `crates/psp-cli/src/recompile.rs`, `docs/ENV_FLAGS.md` |
| `PSPRECOMP_NO_RA_MODEL` | `DEBUGGING.md`, `crates/psp-cli/src/recompile.rs`, `docs/ENV_FLAGS.md` |
| `PSPRECOMP_OUTPUT_DIR` | `ARCHITECTURE.md`, `docs/ENV_FLAGS.md`, `runtime/CMakeLists.txt` |
| `PSPRECOMP_PC_TRACE` | `DEBUGGING.md`, `crates/psp-emitter/src/cpp_generator.rs`, `docs/ENV_FLAGS.md`, `runtime/src/psp_dispatch.cpp` |
| `PSPRECOMP_PREEMPT` | `crates/psp-emitter/src/cpp_generator.rs`, `crates/psp-emitter/src/function.rs`, `docs/ENV_FLAGS.md`, `docs/SCHEDULER-DESIGN.md`, `runtime/include/psp_scheduler.h` |
| `PSPRECOMP_PRESENT_STALE_MS` | `docs/ENV_FLAGS.md`, `runtime/include/psp_ge_draw.h`, `runtime/src/psp_ge_draw.cpp` |
| `PSPRECOMP_READAHEAD` | `docs/ENV_FLAGS.md`, `games/dissidia/docs/loading.md`, `runtime/include/psp_readahead.h`, `runtime/src/psp_readahead.cpp` |
| `PSPRECOMP_REGEN_CMD` | `docs/ENV_FLAGS.md`, `runtime/CMakeLists.txt` |
| `PSPRECOMP_SCREENSHOT` | `DEBUGGING.md`, `docs/ENV_FLAGS.md`, `docs/GRAPHICS.md`, `runtime/src/psp_ge_draw.cpp` |
| `PSPRECOMP_SEMA_TRACE` | `DEBUGGING.md`, `docs/ENV_FLAGS.md`, `runtime/src/hle/psp_hle_kernel_sema.cpp` |
| `PSPRECOMP_SPLEAK` | `docs/ENV_FLAGS.md`, `runtime/src/psp_dispatch.cpp` |
| `PSPRECOMP_STRICT` | `ARCHITECTURE.md`, `CLAUDE.md`, `DEBUGGING.md`, `README.md`, `docs/ADDING_A_GAME.md`, `runtime/src/hle/psp_hle_dispatch.cpp`, `runtime/src/main.cpp`, `runtime/src/psp_dispatch.cpp` |

Default values and semantics live next to the definitions; prefer those sources of truth when changing behavior.

## Custom GPU drivers (Android)

| Variable | Where | Values | What |
|---|---|---|---|
| `PSPRECOMP_GPU_DRIVER` | `psp_gpu_driver.cpp`, `vk/psp_vk_loader.cpp` | package id (folder under the driver directory), empty = the phone's own | Vulkan driver to load through libadrenotools. Normally set from the saved `gpu_driver` setting (Settings > Drivers > GPU Driver); needs `PSPRECOMP_RENDERER=vulkan`. A driver that crashed during start-up is skipped until it is picked again. |
| `PSPRECOMP_GPU_DRIVER_DIR` | `psp_gpu_driver.cpp`, `psp_android.cpp` | path | Where drivers are installed (default `<app internal storage>/gpu_drivers`; it must not be on the sd card). |
| `PSPRECOMP_GPU_DRIVER_FEEDS` | `psp_gpu_driver.cpp` | `owner/repo[,owner/repo...]` | GitHub repositories whose releases hold adrenotools driver zips (default by chip: the table in [android.md](android.md), "GPU drivers"). |
| `TU_DEBUG` | the Turnip driver itself | `sysmem`, `gmem`, empty | Draw straight to memory / in tiles / the driver's own guess. Unset on an Adreno 730-799: the game sets `sysmem` (`direct_drawing`). [VULKAN_PORT.md](VULKAN_PORT.md) has the numbers. |
| `PSPRECOMP_VK_RECORD` | `vk/psp_vk_glsl.cpp` | `1` / `0` | Write every shader source handed to the SPIR-V cache to `<cache>/src/<hash>.<stage>.glsl` (default on for Android, off elsewhere): how `android/shaders/` is kept complete. |
| `PSPRECOMP_VK_HELPER` | `0`, `1` | A second thread records the Vulkan draws (`vk/vkgl_record.h`; default on for Android, off elsewhere). |
| `PSPRECOMP_VK_JOIN` | `0` | Draw every strip of a GE draw by itself. By default the strips of one draw go as one indexed draw (`join_segments` in `vk/vkgl_core.cpp`). |
| `PSPRECOMP_XR_WARP_TEST` | `<folder>,<first>,<number>` | Headset: work out Space Warp's motion pictures even if the headset cannot use them, and write that many scenes with their motion to the folder, from picture `<first>` on (`tools/warp_check.py`). |
| `PSPRECOMP_XR_WARP_SCALE` | `<x>,<y>` | Headset, test: multiply the motion Space Warp gives to the headset (`1,-1` = upside down, `0,0` = none). |
| `PSPRECOMP_VR_CLEAR_OLD` | `1` | Headset: clear the depth for the game's 2D at once, in a pass of its own, instead of with the next pass. Space Warp then has no depth. |
| `PSPRECOMP_XR_FOVEATION` | `<t1>,<t2>` | Headset: full sharpness up to the first angle from the lens' middle (as a tangent), one colour per 2x2 pixels up to the second, then per 4x4. `0.7,1.04` = 35 and 46 degrees. Goes before the setting `vr_foveation`; see VR.md. |
| `PSPRECOMP_VK_AB` | `<pictures>,<what>` | VR, measuring: switch one thing (`hud` = the HUD kept between game steps, `join` = strips joined, `multi` = a batch's strips handed over together, `rate` = `PSPRECOMP_XR_FOVEATION`) off and on by turns, every so many pictures of a fight (6 is a good number; the turns go 0-1-1-0 and the first 360 pictures do not count). The `[AB]` lines give the chip's and the processor's time per picture for off (0) and on (1), and `work 1 - 0` the difference with its error; about 0.1 ms is the least one run can tell. |
| `PSPRECOMP_SHADER_PACK` | `vk/psp_vk_warmup.cpp` | file | Shader pack to compile at start ("Preparing graphics"); default `shaders.pack` (cwd, then next to the executable) (Android: the APK's `assets/shaders.pack`). |
| `PSPRECOMP_PIPE_CACHE` | `vk/vkgl_core.cpp` | 0 | 0 = no pipeline cache file / pipeline record list / start-up pipeline warm-up (`pipecache_<uuid>.bin`, `pipelines_<uuid>.rec` in the Vulkan cache folder; `<uuid>_nort` when the environment turns all ray tracing off). |
| `PSPRECOMP_VK_SELFTEST` | `vk/psp_vk_selftest.cpp` | 0 / fail | 0 = skip the known-picture test of the Vulkan driver at start; `fail` forces it to fail (tests the OpenGL fallback). |
| `PSPRECOMP_WARMUP_DELAY_MS` | `vk/psp_vk_warmup.cpp` | ms | Testing: wait this long after each shader of the start-up compile so the "Preparing graphics" screen can be looked at. |
| `PSPRECOMP_VBLANK_LATE` | `hle/psp_hle_display.cpp`, `psp_vblank_late.h` | fraction of a vblank period a frame may be late and still go at once; unset = `1` in a clock-paced fight that generates frames or does not reach its target (4 of the last 64 frames over half a period late), else `0.5`; `0` = off | A late frame is let through instead of sleeping a whole extra period: on a Steam Deck the sleep kept the CPU clock low (heavy fight at 90: 62 real frames, 88 with the rule), at about twice the chip power. Nothing at 60 Hz or less unless frames are generated (with vertical sync the queue filled and pacing turned uneven). Table: `games/dissidia/docs/frame-rate.md`, "Late frames in a fight". |
| `PSPRECOMP_VK_PRESENT` | `vk/psp_vk_context.cpp` | `fifo` / `mailbox` / `immediate` | Swapchain present mode (when the device offers it); the chosen mode is logged. |
| `PSPRECOMP_VK_BLOCK_MB` | `vk/psp_vk_context.cpp` | MB, 4 to 1024, default 64 | Size of the blocks in which graphics memory is taken from the driver (heaps above 1 GB). Larger: fewer calls, more memory reserved and unused. |
| `PSPRECOMP_VK_BLOCK_AHEAD` | `vk/psp_vk_context.cpp` | `0` = off | A thread takes the next block of graphics memory before it is needed and gives unused ones back. Off (also with blocks above 64 MB): the render thread does both, and takes a block when it is needed. |
| `PSPRECOMP_VK_SWAP_LOG` | `vk/vkgl_core.cpp` | `1` | Every 600 frames: acquire / present call times and the last 64 swap intervals (frame pacing). |
| `PSPRECOMP_VK_SMALLBAR_OLD` | `vk/vkgl_core.cpp` | `1` | A graphics card without resizable BAR lets the CPU reach only 256 MB of its memory, shared by all programs; when that is full, writing vertices there is ~10 times slower for the whole run. Vertices and uploads are in plain memory on such cards. `1`: in the card's window, as before. The start log says which (`[VK] the CPU reaches`). |
| `PSPRECOMP_X11EXIT_OLD` | `psp_event_loop.cpp` | `1` | Linux: when the X server goes away the game ends at once. `1`: Xlib's `exit()`, which crashed or hung. |
| `PSPRECOMP_CRASHEXIT_OLD` | `psp_crashreport.cpp` | `1` | Android: an exit record from before the last run started is ignored (a power loss leaves no record, so the newest one is an earlier run's crash). `1`: it counts. |
| `PSPRECOMP_VK_JOIN` | `vk/vkgl_core.cpp` | `0` / `alt` | `0`: draw every strip of a GE draw by itself; `alt`: test, on and off in turn. By default the strips of one draw go as one indexed draw (`join_segments`). |
| `PSPRECOMP_ADPF` | `psp_android.cpp` | `0` = off | Android performance hint session (API 33) reporting the frame time (`psp_frame_hint.h`), also while a busy fight takes up to four times the target; not in menus and loads. A fight stuck at half the rate also keeps the presenting thread busy for some frames (`PspFrameKick`). |
| `PSPRECOMP_GAME_CORE_OLD` | `psp_android.cpp` | `1` = off | Android: once a game frame's work takes most of its 33 ms (online rollback simulates frames again), the game's thread runs on the fastest core with a performance hint of its own until ten seconds after the last such frame; the render thread takes the next fastest cores meanwhile (`psp_frame_hint.h` `PspGameBehind`). Not in Battery Saver; `PSPRECOMP_ADPF=0` turns it off too. Log: `[ANDROID] game thread on ...`. |
| `PSPRECOMP_VK_SCREEN_COMP` | `vk/psp_vk_context.cpp` | `1` = compressed as before; `0` = never compressed, on any GPU | The screen's own picture is made without the GPU's lossless compression (`VK_EXT_image_compression_control`) on PowerVR. The Pixel 10's driver now and then copied it to the window with compression data that did not fit: TV static on the mini map and notices (docs/VULKAN_PORT.md). Log: `[VKGL] the screen's picture is kept without ...`. |
| `PSPRECOMP_STAY_AWAKE` | `psp_present_sync.cpp` | `0` / `1` | Linux, Windows and Mac with a graphics chip that shares the processor's power: the render thread stays awake during a slow fight (`docs/GRAPHICS.md` "Quality presets"). `0` = never, `1` = always, also with a graphics card. |
| `PSPRECOMP_STAY_AWAKE_OLD` | `psp_present_sync.cpp` | `1` | The render thread stays awake also while the frame replay shows the pictures, as before 26 Dec (test aid: 8.4 instead of 5.3 W on the Deck). |
| `PSPRECOMP_SKIP_OFFSCREEN` | `psp_ge_draw.cpp` | `0` / `2` | `0` = also draw the stage pieces the camera does not show; `2` = skip them only every other second of the clock (two pictures of one frozen scene). |


## Controllers (dissidia / generic runtime, `psp_padmap.cpp`)

| Flag | What it does |
|------|--------------|
| `PSPRECOMP_NO_GENERIC_PAD=1` | do not add a generic Xbox-like mapping for a joystick SDL has no controller mapping for |
| `PSPRECOMP_STEAM_REAL_PADS=keep\|hide` | with a Steam Input virtual pad open: keep real pads too / ignore every real pad (default: ignore the real pad a virtual one forwards) |
| `PSPRECOMP_STEAM_NO_VIRTUAL=1` | do not set `SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD=1` when Steam started the game |
| `PSPRECOMP_GAMECONTROLLERDB=<file>` | extra SDL controller mappings, loaded after the built-in SDL_GameControllerDB |
| `PSPRECOMP_PAD_LOG=1` / `PSPRECOMP_KEY_LOG=1` | log every pad press with its PSP mask / every key and every change of the PSP buttons the game reads |
| `PSPRECOMP_BUTTON_PROMPTS=auto\|psp\|xbox\|playstation\|nintendo\|keyboard` | what the button symbols look like (Controls > Button Prompts; default `auto`, the device player 1 used last) |
| `PSPRECOMP_NO_TEXTURE_EDITS=1` | the game's textures keep the PSP's button symbols, whatever the style |
| `PSPRECOMP_PROMPTS_LOG=1` | log every redrawn texture with its time, and the keys of other textures of the same sizes |
| `PSPRECOMP_TAGTEAM_CHASE3RATE_OLD=1` | As before 28 Dec: with three chases at once the third pair's slow motion was not counted and ended with the others' (check `sp_chase_three_slow`) |
| `PSPRECOMP_TOUCH_DPAD_BATTLE=0\|1` | Settings > Controls > D-Pad in Battle: 1 = the on-screen D-pad stays while a fight runs, as before 28 Dec (default 0; check `sp_touch_dpad`) |
| `PSPRECOMP_TOUCH_ONELOCK_OLD=1` | As before 28 Dec: three lock buttons on the touch screen with one opponent too, instead of one that is L (check `sp_touch_onelock`) |
| `PSPRECOMP_TAGTEAM_FFAOBACK15_OLD=1` | Online Free-for-all / Teams: a match over within 15 s of its start does not make the players screen editable again (checks `mp_decided_finish`, `mp_ffa_leftnew` at the fast menu speed) |
| `PSPRECOMP_LOCKLIST_OLD=1` | The lock-on list as before 28 Dec: battle order, D-pad only, a face button closes it (set it on every copy online; check `sp_lock_list`) |
| `PSPRECOMP_TAGTEAM_EXBCAMBANK_OLD=1` | An extra fighter's EX Burst runs on the slot fighter's camera file (check `sp_exb_extra_camera`) |
| `PSPRECOMP_BANTER_FOLLOW_OLD=1` | The banter shots stand still in front of the fighter's spot (check `sp_banter_frame`) |
| `PSPRECOMP_TAGTEAM_SUMSIDE_OLD=1` | Every summon's picture stands on the right in a tag battle, whoever summons (check `sp_summon_card`) |
| `PSPRECOMP_TAGTEAM_SUMCARD_OLD=1` | No cards that say whom a summon is used on and whose it is (check `sp_summon_card`) |
| `PSPRECOMP_TAGTEAM_KOBAND_OLD=1` | The text "NAME IS DOWN" instead of the KO band (check `sp_ko_band`) |
| `PSPRECOMP_TEST_LOCKLIST_AIMS=<bits>` | Test aid: which of the standing enemies (bit 0 = the first) count as having you as target in the lock-on list |
| `PSPRECOMP_LOCKHOLD_AIM_OLD=1` | As before 28 Dec: a lock command (L2 / R2, touch, list) moves the lock but leaves the fighter without his aim target if the lock was off, so towards / away attacks come out neutral (check `sp_lock_aim`) |
| `PSPRECOMP_TEST_PRESS_OLD=1` | Test: the debug socket's `B` presses count from the command as before 28 Dec, not from the game's first read; a machine that draws 3 frames a second then misses a 120 ms press (`test_debug_socket`) |
| `PSPRECOMP_TEST_PRESS_QUEUE_OLD=1` | Test: a debug socket `B` press replaces one the game has not read yet, as before 29 Dec (a menu walk's Down, Down, Cross during a 160 ms stall arrived as the Cross alone); now they arrive in turn |
| `PSPRECOMP_TOUCH_MOVES=<mask>`, `PSPRECOMP_TOUCH_MOVES_LOG=1` | touch move buttons: show these (1 Dodge, 2 Dash, 4 BRV, 8 HP, 16 EX) whatever the game says; log each change of what the fighter can do and of its script |
| `PSPRECOMP_TEST_OPEN_PAGE=padmap\|keys\|gfx\|gfxvr\|gpu[:<s>]`, `PSPRECOMP_TEST_SDL_EVENTS=<file>` | test rigs: open a remap page by itself; push scripted keyboard / mouse events |
| `PSPRECOMP_TTRB_LOADUI_LATE_OLD` | `games/dissidia/runtime/rollback.cpp` | presence | A frame delivered in the loading loop gets its UI update after the battle scene, as before 26 Dec, instead of before it: a summon cut-in can end a frame later on that copy (check `mp_rb_loadui_order`). |

See games/dissidia/docs/controllers.md.

## RetroAchievements

| Variable | Where | Values | What |
|---|---|---|---|
| `PSPRECOMP_ACHIEVEMENTS` | `src/main.cpp` | `0` = off | RetroAchievements client (the saved setting `achievements` wins) |
| `PSPRECOMP_ACH_LOG` | `games/dissidia/runtime/achievements.cpp` | `1` | Log achievement frames per second every 5 s (60 at full game speed); also the events that show no message |

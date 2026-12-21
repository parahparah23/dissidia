# PSPrecomp V2: project instructions

PSP static recompiler: a Rust pipeline turns a PSP binary into C++17; a C++17 runtime (SDL2, OpenGL 3.3 / Vulkan) runs it.
Target game: Dissidia 012 [duodecim] Final Fantasy (EU PSN, ULES-01505), decrypted EBOOT.BIN plus overlays, in `games/dissidia/`.

Structure (crates, generated files, runtime): [ARCHITECTURE.md](ARCHITECTURE.md). Game docs index: `games/dissidia/docs/README.md`.
Debugging anything: read [DEBUGGING.md](DEBUGGING.md) first (triage, lldb, PPSSPP as oracle, debug socket on TCP 9999, verification
gates), and add new debugging knowledge there, not here.

## Build and run

```bash
# Dissidia 012 end to end
python3 games/dissidia/tools/setup_from_iso.py <game.iso> <workdir>
games/dissidia/tools/pipeline.sh <workdir>
games/dissidia/tools/run.sh <workdir>

# Rust pipeline by hand
cargo build --release && cargo test
cargo run --release -- analyze --ghidra-dir <ghidra-install>/libexec BOOT.BIN
cargo run --release -- recompile analysis.json --config games/<id>/game.toml -o output
cargo run --release -- dump analysis.json 0xADDRESS   # one function's C++ (PSPRECOMP_CROSS_MID=1 to match, DEBUGGING.md #38)

# Runtime (add -DCMAKE_BUILD_TYPE=Debug and another build dir for lldb; -DPSPRECOMP_GAME=none for no game hooks)
cmake -B runtime/build -S runtime && cmake --build runtime/build -j
PSPRECOMP_STRICT=1 ./runtime/build/psprecomp_runtime   # abort on LOOKUP_MISS
```

## Rules

1. Never edit `output/generated/*.cpp`: fix the Rust emitter and regenerate.
2. Generated CMakeLists.txt globs `batch_*.cpp` only, never `generated/*.cpp` (stale duplicates break the link). Check it when files are added to or removed from `output/`.
3. No game-specific code or data in `runtime/src`: it goes in `games/<id>/runtime/` (chosen by `-DPSPRECOMP_GAME`), choices in `games/<id>/game.toml`.
4. GL calls go through the render request queue, never from game threads (macOS requirement).
5. PSP addresses mask with `0x07FFFFFFU` (`psp_mem_read` / `psp_mem_write`). `rdram` is a separate function parameter, not a `recomp_context` field.
6. Optimizer passes stay disabled (`OptimizerConfig::default()`).
7. Run the game (`pipeline.sh` + `run.sh`, or a harness from `games/dissidia/docs/testing.md`) and check its log before calling a change done. Static analysis alone is not enough.
8. The module start function is named `entry` in emitter output, not `FUN_<addr>`.
9. Cross-function branches use `RECOMP_LOOKUP` dispatch: C++ goto can't leave a function. (Code comments cite this as "CLAUDE.md #9".)

## Conventions

- Addresses in analysis.json are hex strings, never numbers. Function size = maxAddress - entry + 1.
- PRX modules rebase to 0x08804000 (`--load-base` overrides); ET_EXEC loads where linked. The image is psp-parser's relocated `segments[]`; Ghidra is never a byte source (DEBUGGING.md #52).
- Branch / jump IR stores absolute u32 targets.
- Mid-entry dispatch: the wrapper sets `ctx->entry_point`, the parent's switch jumps to the label and clears it first.
- Decode errors become empty stubs with an error comment. Duplicate names get an `_ADDR` suffix, unnamed functions `FUN_`.
- Float registers are `ctx->f[N]`. `g_current` is `thread_local`.
- The PSP OS does not run `.init_array`; the game's CRT does.
- SDL2 comes from pkg-config, not find_package, on macOS.

## Releases

- Two parts with their own versions (`release/components.json`): tag `vX.Y.Z` for the game, `installer-vX.Y.Z` for the installer (docs/installer.md "Separate installer and game releases").
- A change to the installer's sources (`installer.sources`) must raise `installer.version` in the same change, or `release/check_parts.py pr` fails. A game part that needs a newer wizard raises `game.min_layout_api` (and the installer's `layout_api`).

## Docs

- Update ARCHITECTURE.md (structure) and README.md (status, build steps, limits) in the change that makes them false. README links to ARCHITECTURE.md and does not repeat it. Factual tone.
- Docs describe how things work now. No dated work logs: the commit message is the record. Open items go in the topic doc and are deleted when fixed.

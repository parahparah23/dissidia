# Function entries in a delay slot (recompiler)

Status 17 Dec 2026: one live case, worked around with a hook. No generic recompiler fix yet.

## The problem

On MIPS the word after a branch or jump (its delay slot) runs before the branch takes effect. If a function
starts on that word, the previous function ends one word early. The emitter then emits the branch without its
delay slot. The prologue scan in `crates/psp-cli/src/recompile.rs` already refuses to start a function there
(commit 26896563). The other sources of function starts do not check:

- `force_entries` in `game.toml` / `overlay_*.toml` (Pass 0 of `enhance_function_discovery`);
- `force_mid_entries`.

A forced entry that the coalescer keeps as a mid-entry label is fine. The emitter copies the delay slot into the
branch (the "delay-slot hazard" block) and puts the label on a second copy for callers that enter there. Only a
forced entry that becomes its own function cuts code off.

## The live case: Regnum Dei (Feral Chaos' EX Burst)

`FUN_08A50154` (battle overlay) is `lui a0; lw a0,0x568(a0); jr ra; lw v0,4(a0)`. `overlay_battle.toml` forces
an entry at `0x08A50160`, the `jr ra`'s delay slot. The emitted function returns without loading v0:

```
ovl_battle_FUN_08a50154: r4 = 0x08A50000; r4 = MEM_W(r4 + 1384); return;      // lw v0 missing
ovl_battle_FUN_08A50160: r2 = MEM_W(r4 + 4); ...
```

The per-frame control `FUN_08B3526C` never matched the burster, so the 20 s battlefield part ended after
about 3 s and Nexus Ultimus never started. Fixed by the hook `dissidia_feral_field_burster` in
`runtime/hooks_main.cpp` (commit ba7c7921), which replaces `0x08A50154`.

## How many more there are

`tools/delay_slot_entries.py --work <work dir> [--eboot-image <eboot_image.bin>]` lists every forced entry that sits
in a real branch / jump delay slot. It also checks every other emitted function start. It exits 1 when code is lost
that no hook covers. Run on work_rel1211 (17 Dec):

| Image  | Forced entries in a delay slot | Own functions | Delay slot lost |
|--------|-------------------------------:|--------------:|-----------------|
| EBOOT  | 1  | 0 | none |
| battle | 11 | 1 | `08A50160`, covered by the hook |
| menu   | 33 | 3 | none: `08A51570`, `08AD0A94`, `08B535C4` lose a `nop` |
| extra  | 1  | 0 | none |

No function that is not forced starts in a non-nop delay slot. The earlier suspect, menu `0x08A61C3C` (after a
`jr ra`), is a mid-entry label, so its parent keeps the delay slot.

## Generic fix (not done)

The smallest fix is in `decode_and_emit_function_with_name` (`crates/psp-cli/src/recompile.rs`). When a function's
last word is a branch / jump (`has_delay_slot`, not `looks_like_data`), decode one more word, so the delay slot is
emitted with it. The next function still starts at its own address. Cost: a full recompile of every image and a full
regression, and the Regnum Dei hook becomes redundant (keep it behind its `_OLD` switch until the regression passes).
Until then, run `tools/delay_slot_entries.py` after adding forced entries.

# Assists, summons, EX Mode / Burst / Revenge, command mapping, wall rush

Written 9 Dec 2026 from the Ghidra export (`tools/gh.py`), the overlay data (`ov.py`), and the comment blocks in `runtime/tagteam.cpp`
(they record what retail does, seen in logs). Companion to [actor.md](actor.md), [fighter-update.md](fighter-update.md),
[damage-model.md](damage-model.md), [tasks.md](tasks.md), [referee.md](referee.md). New names: [symbols-exassist.tsv](symbols-exassist.tsv).

Tags: **[C]** confirmed from the decompile (address given), **[L]** from an older doc / runtime log of this repo, **[G]** guess.
"Tick" = one unit of the frame step `*(0x089D5EAC)` (the engine counts time in 1/60 s ticks at 60 fps, `60.0` = 1 s).
Button names are the PSP buttons of the **default** control mapping (table B of `research/vcking101/pad-module.md`); the code only sees logical bits.

Objects used below:
- `bs` = `*(0x089D6A10)` battle scene; `bs+0x38 / +0x3C` the two slot fighters (kind 0), `bs+0x40 / +0x44` the two assist actors [C] (`FUN_08888354` writes `param+0x40` on side 0, `+0x3C` stride: see 1.2).
- `ref` = `*(0x089D69F8)` the battle controller / judge ([referee.md](referee.md)); `ref+0x28+4k` = side k's **assist-gauge machine**, `ref+0x18+4k` = side k module ptr [C].
- `burst` = `*(0x08A405E0)` the **EX Burst controller** object (big, ctor region `0x08A3Dxxx`).
- `amgr` = the 0x60-byte **assist manager** (`FUN_08B01558` ctor), `exrev` = `*(0x08ACA350)` the EX Revenge manager, chase manager `*(0x08AB6738)`.

---------------------------------------------------------------------------------------------------------------

## 1. Assists (actor kind 1)

### 1.1 Data: `assist.bin` [C]
Real file: 3620 bytes, MPK member `assist.bin` of `general_archive/main/main.bin` (name at `0x089D72F8`). Loader `FUN_088B39E0` (singleton `DAT_089D72FC` = `0x08B98FDC`; data pointer = singleton word 0, seen as `0x09A8D828`). Earlier raw dumps were capped at 0xE00 bytes and lost the global block; the file is 0xE24 bytes of parsed data plus padding.

| Part | File offset | Layout | Accessor |
|---|---|---|---|
| header | 0 | `u32 version = 0x15`, `u32 N = 31` | `FUN_088B397C` = row count |
| rows | 8 | `N` x 0x68 B, sorted by the first u32 (character id), binary search | `FUN_088B3958(charId)` -> row or none |
| u16 table | 0xCA0 | `u32 M = 126`, `M` x u16 (singleton `+0x10`) | `FUN_088B399C(i)` -> `table[i]`, `-1` when out of range |
| global block | 0xDA0 | 33 floats = 0x84 B (singleton `+0x14`, read as `p[i]`, byte offset `4*i`) | `FUN_088B39C0()` |

Row keys: character ids 1..22, 24..31, 33. There is **no row** for Chaos (23), Feral Chaos (32) or id 34 [C]; those have no assist.

**Row (0x68 B)**

| Off | Type | Meaning | Tag |
|---|---|---|---|
| +0 | u32 | character id (search key) | C |
| +4 | u16 | ability / skill-set id: `FUN_088BCA50` looks it up in singleton `DAT_089D73B0` (0x5E-byte records), `FUN_088BC17C` fills the assist's ability block | C (record meaning G) |
| +6 | s8 | bit 0 = kind-1 assist, bit 1 = kind-2 assist. **1: air/ground state is taken from the enemy, 0: from the caller** (also decides what the placement is relative to) | C |
| +7 | s8 | assist form index, passed to `FUN_08B02504`; `0xFF` = none (rows 21 and 11 use forms 1 and 2) | C |
| +8 | 4 x 0x18 | four **sub-records** (below) | C |

**Sub-record selection** (`FUN_08B031AC` placement, `FUN_08B02BF8`, `FUN_08B39A90` and `FUN_08A77934` the usability check for player and AI, `FUN_08AA39B4` AI helper, `FUN_08888354`): kind 1 uses index `(state != 0) ? 1 : 0`; kind 2 uses `(state == 0) ? 2 : 3`. `state` is `FUN_088374B0` (non-zero = airborne) of the caller or of the foe, chosen by the row `+6` bit. So the four sub-records are: **0 kind 1 ground, 1 kind 1 air, 2 kind 2 ground, 3 kind 2 air** [C for selection].

**Sub-record (0x18 B)**

| Off | Type | Meaning | Tag |
|---|---|---|---|
| +0 | u16 | index into the u16 table = move / ability-group id of the assist's attack | C |
| +2 | u16 | number of consecutive table entries (usually 1; row 25 sub 1 has 3); **0 = this variant is unusable** | C |
| +4 | u8 | flags: bit 0 = skip the range check; bits 1/2 = allowed caller-state argument (`param_4`) values; bit 2 additionally forbids `param_4` 0..1 or 2..3 | C (exact states G) |
| +5 | u8 | always `0xFF` or `0x01`; no reader found | G |
| +6 | u16 | no reader found (script-id-like values such as `0x032F`, or `0xFFFF`) | open |
| +8 | f32 x 3 | placement offset (dx, dy, dz) of the assist relative to the caller / foe axis; two candidates mirrored in x | C |
| +0x14 | f32 | ground-height tolerance for the placement raycast (`FUN_088976E4`); 3.0 or 0 | C |

**Placement** (`FUN_08B031AC`) [C]: the request state (`s3[0]`) counts 0..7 as retry attempts; a failed candidate increments it, at 8 it becomes -1 (call fails). State 1/3/6 scale the offset by 0.5; 2/3 rotate to 45 degrees (hyp * cos 45); 4 puts everything on z; 5/6 on x; 7 forces air. When both mirrored candidates are valid, an LCG (`a*0x343FD+0x269EC3` on `bs+4`) picks one.

**Move record** (`FUN_08B2E638`) fields used by the usability check [C]: `+0xE` class byte (0 or 0xB for argument 1, 1 for argument 2, 3/4/5 for argument 3), `+0x18` flags (0x20, 0x4000000), `+0x24 / +0x28` min / max distance, `+0x2C / +0x30` min / max height. The AI adds a margin from `FUN_08A97604`.

**u16 table (126 entries = 31 rows x 4)**: grouped in fours per row, in row order: `30, 39, 36, 43, 45, 55, 53, 60, 63, 70, 69, 75, 80, 84, 83, 88, 278, ... 936`. Each entry is the first of a run of `count` ids [C]; what the ids index (ability group of the assist's own move set) is [G].

**Global block (33 floats)** [C unless tagged]:

| Off | Value | Use |
|---|---|---|
| +0x00 | 66.0 | timed-call length limit (`FUN_08B0433C` state 0 of tracker `+0x38`) |
| +0x04 / +0x08 / +0x0C | 40.0 / 20.0 / 4.0 | assist AI entrance timeline (`FUN_08A7217C`) |
| +0x10 | 0.2 | slow-motion factor: global slow = 2*p (`FUN_08A62020` ch 6), per-actor speed = 1/p (`FUN_08B34CB0` ch 3); also the call-FX divisor |
| +0x14 | 10.0 | argument of `FUN_08834D60` (animation rate 1/10) |
| +0x18 | 0.6 | stored at state `+0x20` in `FUN_08A54F08` |
| +0x1C 0.01, +0x20 24.0, +0x40 34.0, +0x50 0, +0x54..+0x60 10/10/10/10, +0x64 14.0 | | no reader found [open]; 14 callers of the block accessor `FUN_088B39C0` (08A54F08 reads +0x18, 08B02BF8 reads +0x10, others only null-check or use documented fields) were scanned again 9 Dec without finding indices +0x1C/+0x20/+0x40/+0x50..+0x64 [C: not read there] |
| +0x24 | 26.0 | running-call length (`FUN_08A72840`: releases flag 0x10 and sets speed after this) |
| +0x28..+0x30 | 0.1, 0.1, 0.4 | camera aim vector A for `FUN_08AB40FC` |
| +0x34..+0x3C | 0.4, 0.1, 0.1 | camera aim vector B (A or B depends on whether the camera owner `FUN_08889E44` is the caller) |
| +0x44 | 20.0 | call-FX lifetime: `FUN_08B01EE4` decrements side `+0x54` by dt, then releases the FX handle and spawns effect 0x12 |
| +0x48 / +0x4C | 10.0 / 30.0 | motion-time window for `FUN_08B02A88(..FUN_0882FE7C..)` in `FUN_08B0203C`: decides the `+0x5B7` bit 0x80 "call allowed" window. **Not a gain scale** [G on exact meaning] |
| +0x68 | 20.0 | stored in side `+8` at state-0x1A entry |
| +0x6C / +0x70 / +0x74 | 4.0 / 4.0 / -1.0 | assist follow offset: max distance, scale, y (`FUN_08A55EE0`) |
| +0x78 | 0.05 | slow motion (x2 = 0.1) on channel 8 in state 0x1A |
| +0x7C | 30.0 | **cooldown** loaded into side `+0xC` on leave (`FUN_08B01CEC`) |
| +0x80 | 10.0 | **Assist Lock length**: tracker `FUN_08B04870` state 3 timer (`+0x14`) counts up to `p[0x80/4]` then returns to 0. The older `+0x28` claim was wrong (that is a camera vector) |

**Cooldown** [C]: `FUN_08B02164` subtracts dt (`FUN_08838300`) from side `+0xC` and clamps at 0; `> 0` blocks a new call. At 60 ticks/s the initial value 30.0 means 30 ticks = 0.5 s [G on unit].
**Gauge gain scale**: `assist.bin` has **no gain field** [C]; the gauge machine functions (`08AE/08AF` range) never call `FUN_088B3958 / FUN_088B39C0`. The `global(+0x4C)` in the fill formula of 1.4 belongs to a different global parameter table, not to `assist.bin`.

### 1.2 How the assist actor is built [C]
`FUN_08888354(setupSide)` (called once from the battle setup `FUN_0888BA0C` flow), for side k in 0..1, setup record `+0x7F0` (= assist objentry id, `-1` = none):
1. `objentry = FUN_088470B8(id)`; `row = FUN_088B3958(objentry byte +6)`: no row -> no assist (Chaos 23, Feral Chaos 32, ids 34+ have none [L]).
2. `FUN_08831320(0x12D0)` allocates a **full fighter-size actor**; `FUN_08A61C3C(actor, NullPad = FUN_08872B48(0), objentry, side = k + 2)` builds it: the fighter ctor `FUN_08B39E5C` (kind 0 init) then **vtable replaced by `0x08A61CF8`** and status word `+0x38C |= 0x20` (status mask bit, "assist" marker). The assist vtable reuses the fighter functions (+0x10 pre-update `FUN_08B372D8`, +0x18 step `FUN_08B37604`, EX step `FUN_08B2D5F8`, ...) so an assist runs the whole fighter step including the command controller; its pad is a **NullPad** (`FUN_08872B48(0)`: never presses), the brain does everything (strength 0: `FUN_08A64100(brain, 0)`).
3. Defaults: `FUN_088CB9E8/CBA10/CBA54(buf, charId)` fill a 0x7B0-B setup struct (default abilities), `local_3c = objentry+7`; vtable +0x100 (`FUN_08B2EAC0`) inits it from that struct; `FUN_08836DA4(actor, enemy)` aim; `+0x380 &= ~2`; camera lock block `FUN_08B3B3EC(+0x5AC,1,0)`; `FUN_08B2F17C`; script 1 (`FUN_0882FA10`); `FUN_08B2F2E4(actor, 3)` (AI program 3, no-op check); vtable +0x160 (hide).
4. **Links**: `assist+0x1108 = master`, `master+0x1108 = assist`, `bs+0x40(+4k) = assist` (side 0 `param+0x40`, side 1 `+0x3C` because the loop walks `param += 4` while `iVar7 -= 4`) [C for the two +0x1108 stores, G for the bs index order].
5. Objentry for assists: `_A` rows (flag byte `+8` = 0x08), smaller model / objx / `p_xxxNNN_a.objx`, assist voice bank (`research/vcking101/battle-moveset.md` section 6) [L].
Kind byte `+0x542` of the actor is **1** (set through the actor ctor `kind` argument by `FUN_08B39E5C`; assist = kind 1, see actor.md).

Assist-specific rules found in other code [C]: damage handler flags `0x20` on a kind-1 attacker; crit chance of kind 1 uses only effect `0x5F`; BRV for an HP hit uses the master's BRV (`FUN_08813510` kind 1 -> `+0x1108`); the damage module is run for `[slot actor, its assist]` (`FUN_08AFD424`); the camera picks the foe's assist as aim point (`FUN_08B3B748`).

### 1.3 The assist manager (`amgr`, 0x60 bytes) [C layout from reads, G names]

Tasks (see [tasks.md](tasks.md)): `ASSIST_MANAGER__SetFlagToPlayer` prio 29999 = `FUN_08B01BC4` -> `FUN_08B01924`; `ASSIST_MANAGER__Update` prio 31600 = `FUN_08B01B74` -> `FUN_08B0165C`.
Both do nothing unless `amgr+4 != 0` (active, set at battle start) and `*amgr == 1` (`FUN_08B019E4`).

| Offset | Meaning |
|---|---|
| +0x00 | u8 enabled |
| +0x04 | u32 active |
| +0x08 + 0x18 k | side k record (k = 0,1): |
| &nbsp;&nbsp;+0x00 | u32 **request state**: `0xFFFFFFFF` idle, `0..7` = a requested call is being placed (`FUN_08B02BF8` sets 0; `FUN_08B031AC` steps it; set to -1 when the gate fails) |
| &nbsp;&nbsp;+0x04 | u8 request kind (1 = kind-1 call, 0 = kind-2) |
| &nbsp;&nbsp;+0x05 | u8 "master in state 0x1A" latch (`FUN_08B0452C`) |
| &nbsp;&nbsp;+0x08 | float (stored at state-0x1A entry from global `+0x68`) |
| &nbsp;&nbsp;+0x0C | float **call cooldown** (loaded from `assist.bin` global `+0x7C` when the assist leaves; counted down by `FUN_08B02164` [C]); `> 0` blocks a new call in `FUN_08B019EC` |
| &nbsp;&nbsp;+0x10 | u32 **hit/lock tracker** 0..3 (`FUN_08B04870`): 0 normal, 1 and 2 as the assist / caller is hit by the same attacker, **2 and 3 = Assist Lock** for `FUN_08B01AE4` [G on transitions] |
| &nbsp;&nbsp;+0x14 | float timer for that tracker |
| +0x38 | s32 **running call state**: `-1` none, `1` = one assist out (set by `FUN_08B02BF8`), `0` = timed variant (ends when `+0x3C >= global p[0]`) [G] |
| +0x3C | float call timer (+= frame dt while `*(0x089D5EAC) > 0`) |
| +0x40 | assist actor of the running call |
| +0x44 / +0x48 / +0x4C | second state (`-1` idle, `2` = running second phase: ends at `+0x48 >= 60.0` via `FUN_08B026C0`; +0x4C = locked camera owner) [G on what starts it] |
| +0x50 + 8 k | per side: effect handle (call FX `0x10`), u32 [pair] |

Update `FUN_08B0165C` runs eleven steps in this order [C]: `01EE4` (cooldown timers [G]), `0433C` (running-call: camera aim `FUN_08AB40FC` toward the assist or the caller, ends the call), `02BF8` (**request -> start**), `031AC` (pending placement), `01C14` (assist in reaction script 500..798 gets `+0x380 |= 0x80000000`), `01CEC` (**leave**), `0203C` (`+0x5B7` bit 0x80 from `FUN_08B02A88` + revenge check `FUN_08AC94BC`), `0452C` (state-0x1A slow motion), `02164`, `04870` (lock tracker), `02228` (remove call FX when a burst / EX Mode is running).

### 1.4 Gauge (status +0x1C) and the gauge machine [C unless noted]
- Status block (`actor+0x52C`) `+0x1C` float 0..10000 (actor.md). Start value: effect `0x01` in `FUN_08842A5C`.
- Per-side **assist-gauge machine** at `ref+0x28+4k` (state word `+8`, previous `+0xC`, owner list `+0..`), run by `FUN_08AED330` with two 5-entry tables at `0x08AEED30` (enter fns `0x08AED470, 08AED4F8, 08AED508, -, 08AED518`) and `0x08AEED58` (update fns `0x08AEE124, 08AED570, 08AED664, 08AED70C, 08AED760`). States [C for update fns, G for names]:

| State | Update | Meaning |
|---|---|---|
| 0 | `FUN_08AEE124` | normal: gauge passive fill / drain (effects `0x160`, `0x15B`, `0x15C`, `0x29` blocks fill), kind-2 pay handled at call end |
| 1 | `FUN_08AED570` | **call running**: timer `+0x10` += step; ends -> 0 when `FUN_08AED9AC` (assist done) or timer `>= global(+0x24) * (100 + effect 0x0A %) / 100`; calls `FUN_08AED83C` (pay) every frame it exits |
| 2 | `FUN_08AED664` | **Assist Lock** (the assist was hit): leaves to 0 when timer `>= global(+0x28) * s16(0x09AFDE90) / 100`; retail logged ~20.8 s [L] |
| 3 | `FUN_08AED70C` | waits until the assist is "available" again (`FUN_08837990`), then -> 0 |
| 4 | `FUN_08AED760` | (not read) |

- **Fill** `FUN_08AEDC80` (per BRV hit the master lands, not in state 2, effect `0x29` absent): `gauge += atkp.P * effect(0x5B).param * 10000/100 * global(+0x4C) [a global parameter table, not assist.bin] * (1 + effect 0x09 %)`; HP hits (atkp +8 bit 2) do not fill. After a hit the *defender-side* effect `0x0D` rolls `rand%100 < param` to **zero the attacker's gauge** (and consumes the effect) [C]. `FUN_08AEDB98`: effect `0x2A` adds `param*10000/100`.
- **Pay** `FUN_08AED83C` at the end of a call: master `+0x5B6` bit 4 (kind-1 call was out) -> `gauge -= 5000` (clamped 0..10000); bit 8 (kind-2) -> `gauge = 0`; effect `0x0B` with `rand%100 < param` skips the payment (free call). Sets state 3 [C]. `FUN_08AED9AC` also zeroes the gauge when the partner's EX controller bit is on [C: `+0x5B2` bit 2].
- A **call needs**: kind 1 = `FUN_08B3418C` (`+0x12AC` and gauge `>= 5000`), kind 2 = `FUN_08B341E8` (`+0x12AC` and gauge `>= 10000`).
- `FUN_08AEDA5C` (gauge machine active?): 0 if no assist, EX Burst running, master/foe `+0x5B6` bit 0x10 set (unless arg3), or effect `0x54` present without `0x57`; otherwise `1 - FUN_08B019EC(...)` [C]. **Assist-off rule** [G, structure C]: effects `0x54` (disable) / `0x57` (override) on the fighter's effect set (rules reach fighters via the record filter `FUN_088FB5D0`, tag-team.md); `FUN_08889B10(bs) == 1` also kills calls in the gate below.

### 1.5 Call-in conditions (what makes a call start) [C]
1. **Input**, in the fighter controller `FUN_08B3526C` (section 4): `+0x5B6` bit 0 (kind 1) = `FUN_08B3418C && FUN_08B321F4` (**L + Circle**, AI cmd `0x1B`); bit 1 (kind 2) = `FUN_08B341E8 && FUN_08B322B8` (**L + Square**, AI cmd `0x1C`). Cleared every frame when not true. Skipped while `+0x5B6` bit 0x20 (frozen) or `+0x5B1` bit 0x80.
2. **`+0x12AC` "may call now"** is refreshed every frame by `FUN_08B01924` = `FUN_08B02784(amgr, side)`:
   - `amgr+0x38 >= 3` and `amgr+0x44 >= 3` as unsigned (no call running: `-1` = idle);
   - `FUN_08889B10(bs) != 1` and `FUN_08889B08(bs) == 1` (battle-level switches, [G] rules / mode enables assists);
   - EX Burst controller idle (`burst+0x278 == 0`); `ref+0x80 != 2`; `bs+0x48 == 3` (fight phase);
   - for **both** slot fighters: `FUN_08ADFE20(ref side obj +0x2A8) != 1`, EX controller not in chance / pressed (`FUN_08ACAA74`: state 5/6), `+0x5B5` bit 0 clear, chase window false (`FUN_08B33580`), busy status bits clear (`+0x388 & 2` via `0x08B04B80/84`), script `!= 0x2198` (burst finisher 8600);
   - chase manager idle (`FUN_08AB5558(0x08AB6738) != 1`);
   - caller has an assist (`+0x1108`), assist **available** (`FUN_08837990`: `assist+0x388 & 0x10000`; cleared at call start, set again when the assist's attack ends or it is parked), `ref+0x28+4k` machine not in state 2 (`+8 != 2`), `FUN_08B019EC == 0` (cooldown float `<= 0` and tracker not 2/3).
3. **Request step** `FUN_08B02BF8` per side: `request state > 7` (idle), `assist` and the caller's enemy (vtable +0x130) exist, `assist.bin` row exists, `(caller+0x5B6 & 3) != 0`, `FUN_08B02784 == 1`.
   - **Normal call** (caller not in a reaction script, `FUN_088392B8 == 0`): `state = 0`, kind stored; `FUN_08B031AC` then places the assist (see 1.6).
   - **Call while the caller is being hit** (`FUN_088392B8`: script 500..798 or `FUN_08838160`): immediate entrance — the assist is moved to the caller (`FUN_088359A8` at caller `+0x80`), turned (`FUN_08835F60`), `+0x388 &= ~0x1000`, `+0x38C` unchanged, `+0x188 &= ~0x10`, `FUN_08B34ED0(assist,2)`, `+0x5B7 |= 0x20`, `+0x5B8 = (&~1)|0x40`, form `FUN_08B02504(row+7)`, **state 0x12** (air action) + script `0x65` + `+0x384 |= 0x1000`, brain call `FUN_08A643C4(brain, kind1)`, effect `0x10` at the assist (handle in `amgr+0x50+8k`), caller `+0x5B6 |= 4` (kind 1) or `8` (kind 2), **caller enters script 800, state 0x14** (`FUN_08A5541C`: the "assist call pose"), `amgr+0x38 = 1`, `+0x3C = 0`, `+0x40 = assist`, both camera lock blocks locked on the assist (`FUN_08B3B0B4`), slow motion channel 6 = `2*p[4]`, per-actor speed channel 3 of both = `1/p[4]` (so the two move at normal speed while the world is slow), HUD banner `FUN_0888A154(side, 1)` ("ASSIST"), and `FUN_08AC9034(exrev)` (ends an EX Revenge).
4. Time units: `fVar13 = global p[4]`, kept `>= 0.001`.

### 1.6 Entrance / appear action, running, leave [C unless marked]
- **Entrance**: the caller plays script **800** in state **0x14** (`State_enterAssistEntrance`, states.md); the assist appears with effect `0x10`, state `0x12` + script `0x65` (it falls in), then its own brain (strength 0, program set by `FUN_08A643C4(brain, kind)`) picks the assist attack. `FUN_08B031AC` (pending states 0..7) builds the placement: assist position `+0x80` vs the caller (`FUN_089A38FC` difference, `FUN_089A3BC8` normalize, matrix `FUN_089A3EBC`/`3B30`), air or ground from `FUN_088374B0` of caller or foe (row +6 bit, see 1.1) [tail truncated in the decompile: exact offsets open question 2].
- **Camera / time**: both fighters' lock blocks aim at the assist (`FUN_08B3B0B4`); while a call runs the world is slowed by channel 6 and the two actors run on speed channel 3; `FUN_08B0433C` re-aims the camera each frame (`FUN_08AB40FC(vec)`, vector chosen by whether `FUN_08889E44() == caller+0x1108`).
- **Leave rule** (`FUN_08B01CEC`): per side, if the assist exists, is not in a reaction script (`FUN_08838074 != 1`, ids 500..798), script `!= 300`, has a brain and `FUN_08A643E4(brain)` (the brain says its attack is done) -> vtable `+0x160` (hide), `FUN_08B34ED0(assist, 2)`, `+0x388 |= 0x1000` (parked), effect `0x11` (disappear), caller `+0x5B6 &= ~(4|8)`, side cooldown word `= global(+0x7C)`. The running-call end `FUN_08B0433C -> FUN_08B02308`: when `amgr+0x38 == 1` and the assist became available again (`FUN_08837990 == 1`), or (state 0) timer `>= p[0]`: unlock both cameras, release slow-motion 6, speed channel 3 back to 1.0, `amgr+0x38 = -1`.
- **Assist hit -> Assist Lock** (tagteam [ALOCK], [L]): retail sets machine state 2 when the assist is hit, beaten in melee priority, or after a LV1 Assist Change; lock lasts ~20.8 s; a hit on the assist while out ends the call.
- **Master flags during a call**: `+0x5B6` bit 4 / 8 (kind-1 / kind-2 out), `+0x5B7` bit 0x80 ("assist may act" mirror), `+0x188` bit 0x10 on the *assist* = assist-active/pending (actor.md) [C].

### 1.7 Types / kinds / attack kinds [C]
- Two **call kinds**: kind 1 (5000, L+Circle, `+0x5B6` bit 0, "out" bit 4) and kind 2 (needs and spends the full 10000, L+Square, bit 1 / bit 8). What differs in play is data: the assist's brain program (`FUN_08A643C4(brain, kind)`), and `assist.bin` row `+6` bits.
- The assist's own moves come from its small `_a` objx: Brave `BR_*` / HP `HP_*` plya entries + 4 chase stubs ([L] Aerith example).
- **Assist Off** (tag-team rule used by `runtime/tagteam.cpp`) is not a retail mode; retail's "assist off" is effect `0x54/0x57` and `FUN_08889B10`.

---------------------------------------------------------------------------------------------------------------

## 2. Summons, thrown, bullet and other non-fighter actors (kinds 3, 5, 6)

Build on [../spawned-objects.md](../spawned-objects.md) (the `wpnp` table, `hold_prop` 0x075A / `summon_object` 0x0C65 events). What was added here:

| Kind | Size | Ctor (caller) | Role |
|---|---|---|---|
| 0 | 0x12D0 | `FUN_08B39E5C` | fighter |
| 1 | 0x12D0 | `FUN_08A61C3C` (via `FUN_08888354`) | assist (above) |
| 2 | ? | `FUN_08805C6C` (caller `FUN_088E5BE4`, menu side) | menu / preview actor [G] |
| 3 | (smaller) | `FUN_08850BE0` (from `FUN_0884FA84` <- `FUN_08850574`, events 0x075A / 0x0C65) | prop / summon: master `+0x5D4`, bone id `+0x60A`, let-go `+0x610/+0x611`, local matrix `+0x550`; owner's child list `actor+0xD64` (16 x 0x20) |
| 4 | | `FUN_08827854` (own `+0x550` owner ptr; skeleton checks via `FUN_0886CD40`) | linked sub-model [G] |
| 5 | 0x550 / 0x610 | `FUN_08B45CE0`, `FUN_08B4677C` (0x550 B, objentry from per-character module, script 1); `FUN_08814BB0` (0x610 B, created by the stage object loader `FUN_08818880` with a map point id) | bullets / stage objects: base update skips skeleton and matrix steps |
| 6 | | `FUN_08AB67DC` (vtable `0x08AB71A0`) | **chase / dash-point object** of the chase manager (`0x08AB6738`) [G, actor.md said EX core: the EX core pickup is a kind-5 object, not traced] |
| 9 | | `FUN_08814994` | not traced |

**Ownership [C]**: kind 3 stores the master at `+0x5D4` (`FUN_08851058`); every rule that needs "who owns this" resolves `kind 3 -> +0x5D4` and `kind 1 -> +0x1108`:
`FUN_08ADB3F0 / EX Revenge` loop (`FUN_08AC997C`: objects `+0x10C` owner, kind 3 -> `+0x5D4`, kind 1 -> `+0x1108`, equals the revenged foe -> object `+0x116 = 1` = **cancelled / frozen**), `FUN_08813510` (BRV of the attacker), clash table (summons -> master class, [archive/guard-dodge-walls](../archive/guard-dodge-walls/README.md) 1.2), `FUN_08FUN_0884A53C` (owner = obj+0x18, kind 3 -> master), `FUN_08B04870` (last attacker `+0x12B0`, kind 3 -> `+0x5D4`).

**Summon request** [C]: the controller sets `+0x5B3 |= 0x10` while `+0x12A9 == 1` and **R + Circle** (`FUN_08B320A4`, AI cmd `0x16`) is pressed and `+0x5B6` bit 0x80 is clear (then returns: no other command this frame); otherwise it clears the bit. Consumers of the bit are the character's scripts (Yuna's aeons, `summon_object`), uses counted in `+0x10CE` [L]. `+0x12A9` ("summon armed") is written by an action-script opcode, not traced [G]. The R+Circle press also answers the EX-chance prompt (state 5) [C, section 3.3].

**Lifetime** [C/L]: a kind-3 object lives as long as its own script / fade (`fade_self_in`, `summon_effect`), no separate timer; `hold_prop` objects live until the owner's action ends or let-go. They are held (not updated) during a match pause: `framerate.cpp actor_dt_hook` (all `kind != 0`) [L].
**Hit rules** [C]: object hits go through the normal contact pass with `atkp` of the object's own table; for damage the **attacker is the master** (`+0x5D4`); BRV for HP hits uses the master's BRV; summons/bullets use clash class rules like fighters (class 7/8 magic and shots vs guard: [archive](../archive/guard-dodge-walls/README.md) section 1.2 table). EX Revenge nulls all bullets / summons whose owner is the revenged foe (`+0x116 = 1`).

---------------------------------------------------------------------------------------------------------------

## 3. EX gauge, EX Mode, EX Burst, EX Revenge

### 3.1 EX gauge (status `+0x18`, float 0..10000) [C]
- Add: `FUN_08AEC1EC(handler, bus, amount)`: effects `0x53/0x56` redirect via `0xFA`; else clamp `0..10000`.
- Amount `FUN_08AEC338(handler, k)`: `core part` (when `FUN_08B3337C(actor) == 1`) = `table(*0x08B4AFA8 + 0x18 + k*0xC + FUN_08B33394()*4) * s16(0x09AFDE7C)/100` then `* (100 + effect 0x83)/100`; `orb part` = `table(*0x08B4AFA8 + 0x10 + k*4) * FUN_08B333B4(actor) * s16(0x09AFDE7E)/100` then `* (100 + effect 0x82)/100`. `*(0x08B4AFA8)` is the EX spec block from `battle.bin/spec` (runtime data, open question 3). `FUN_08B3337C / 33394 / 333B4` read the actor's EX core points (`+0x10C8`) and orb count (`+0x10CA`) [G].
- Drain while in EX Mode `FUN_08AEC000`: `gauge -= (10000 / T) * step`, `T = spec(+0x30)` (or `s16(0x09AFDE80) * const` if positive) `* (100 + effect 0x84)/100`; no drain while either fighter has `+0x5B5` bit 0 (cinematic) or a burst runs / the burst is the scripted demo burst. Resets `handler+0xC` when not in EX Mode.
- Start gauge: effect `0xE9` (`FUN_08842A5C`).
- EX Mode / Revenge both need `FUN_08B337A0`: gauge `>= 10000`, `+0x5B2` bit 2 clear, `burst+0x278 == 0`, objentry `+8` bit 1 clear, `+0x5B1` bit 0x80 clear.

### 3.2 EX controller `actor+0x784` (`FUN_08ACB208`, per frame via `FUN_08B2D5F8`) [C]
Layout (ctor `FUN_08ACA490`, all i32 unless noted): `+0` fighter, `+4` **state**, `+8` float timer A (entering), `+0xC` float timer B (time in EX Mode / in the chance), `+0x10` float timer C (state 6), `+0x18` float (revenge / entrance recovery; set to `0x08ACBB8C = 50.0` by `FUN_08ACA66C`, while `> 0` the update returns early), `+0x1C` u8 **burst accepted**, `+0x20` / `+0x24` UI item handles (chance prompt / banner), `+0x28` entry-effect handle, `+0x2C..` effect handles (count `+0x6C`).

| State | Meaning | Enter | Leave |
|---|---|---|---|
| 0 | idle | | `FUN_08ACAFAC` -> 1 (EX Mode); `FUN_08ACA66C` leaves it 0 (revenge uses script 3000, not the state machine) |
| 1 | **entering EX Mode** | `FUN_08ACAFAC`: effect 5 at the actor, banner UI item 0 / 1 (`*DAT_08ACBBC8`, human vs other via vtable +0x140), if actor in reaction script -> script 3000 + queue 0x65/0x66, `FUN_08B33F8C(actor, chrp+0x80, 0, 0)` (stat bonuses of EX Mode), **`+0x5B2 |= 2 | 4`** (EX Mode on), chrp mask `0x2` -> form change `FUN_08B33DDC(actor,-1)`, `0x10` -> `+0x380 |= 0x80000000`, `0x800` -> `+0x380 |= 0x40000000`, `FUN_08AC5BF8(+0xBA0)` (aura) | after `+8 >= 6.0` ticks: swap ability sets `FUN_08ACA4D8(1)`, aura on, -> 3 |
| 3 | **EX Mode** | | exit when `FUN_08ACA390` (EX gauge < 1 and not mid-action; `+0x193` bit 0 / `+0x5B9` bit 4 considered) -> effect 5, `FUN_08ACA4D8(0)` (restore abilities), `FUN_08ACA77C` (clear `+0x5B2` bit 2, form 0, clear 0x380 flags, aura off), state 0. Goes to **5** when `+0x5B2 & 0x10` (chance flag) and `burst+0x278 == 0`, no dead flags, objentry `+8` bit 0 clear (burst allowed), via `FUN_08ACAAC8` (or **4** when `ref+0x80 == 2`, waits) |
| 4 | burst chance deferred (round ending) | | -> `FUN_08ACAAC8` when `ref+0x80 != 2` |
| 5 | **EX Burst chance** (the prompt) | `FUN_08ACAAC8`: removes the lock-time aura `FUN_08AC485C(+0x800)`, prompt UI item 8 (this fighter human, vtable +0x140 != 0) or 9, sound `0x186C7` / `0x1870B`, **`+0x5B2 |= 8`**, `+0xC = 0`, `FUN_08ACEF94`, `FUN_08AE3C14`; slow motion ch 2 = 0.1 (`0x3DCCCCCD`) | see 3.3 |
| 6 | chance accepted, waiting for a free moment | set from 5 when the accept came but a KO / dead flag (`+0x388 & 4`, `0x38C & 0x40`) blocked it; `FUN_08B34E98(actor,1)` holds the actor; `+0x10 >= 2.0` ticks starts the burst anyway | -> 7 |
| 7 | **EX Burst running** | `FUN_08A3EB70(burst, actor, foe)` called | when `burst+0x278 == 0` and the burster's script is not `0x2198` or has reached its end-2 ticks: effect 5, `FUN_08ACA4D8(0)`, `FUN_08ACA77C`, -> **0 (EX Mode is over after a burst)** |

Chance rules (state 5, `LAB_08ACB618`) [C]:
- window: elapsed `+0xC < 92.0` ticks (`0x08ACBB88`); at `+0xC >= 60.0` the burst fires **by itself** if the actor has effect `0x133` (names: auto burst [G]) else still needs the press; at `>= 92` the chance is cancelled.
- **accept** = `+0x1C == 1`, set by `FUN_08ACA64C` (only in state 5). The controller calls it when `FUN_08B31FFC` (**Square**, AI `0x13`, pad `{0,0x200}`) is pressed while `+0x5B2 & 8` (also sets `+0x5B4 |= 4`, `FUN_08B35018`), or by the scripted burst demo (`FUN_08A50140/50154`, `FUN_08B35054`).
- **decline** = `FUN_08B3214C` (AI `0x14`, pad `{0,0x400}` = Circle row of table B) pressed while neither `FUN_08B320A4` (R+Circle) nor `FUN_08B321F4` (L+Circle) is pressed -> clears bit 8, slow motion 2 released, back to 3. A CPU answers through its own brain (AI node `FUN_08A9EBBC` rolls against its EX gauge, presses `0x13` when the target's status has bit 4, else `0x14`) [L].
- on accept: `FUN_08AE3C14`, `FUN_08B0DDC8(0x08B11E28, 0)`, `+0x1C = 0`, slow motion 2 released, `+0x5B2 &= ~8`, **`FUN_08B333F0`** (resets `+0x1074..76`, `+0x5B3 &= ~4`, `+0x12AB`), then `FUN_08A3EB70(burst, actor, vtable+0x120 result)`.
- the chance flag `+0x5B2` bit **0x10** is set by the damage handler when an HP hit lands in EX Mode (tagteam [L]); retail clears it every frame for the **two slot fighters** (`FUN_08AE398C`), never for extras.

### 3.3 EX Mode bonuses [C where code read]
`+0x5B2` bit 2 is the global "in EX Mode" test used by: crit chance (`S[0x22]`), `FUN_08B34244` EX damage scalers by chrp feature mask (Cloud/Tidus, Tifa, Cecil...; battle-moveset.md section 3.1 lists all eleven helpers `0x08B343D0..0x08B3476C`), the ability swap `FUN_08ACAC60` (swaps the chrp ability lists at `chrp+0x3C` (18 x s16) and `chrp+0x18` between the two modes, via `FUN_08837290`/`FUN_08847488` on the equipment block `+0x3E4`; chrp mask bit `0x100000` uses `FUN_088372B0/D0` instead), form change `chrp+0x08` table, the stat bonus block of `chrp+0x80` (`FUN_08B33F8C`), the EX special input (`FUN_08B31108`: `+0x5B2 & 4` or chrp mask `0x8000`), timed drain 3.1. Cancel: EX Mode ends only through gauge empty (3.2), burst end (state 7), KO, or revenge entry. There is no manual cancel command [C: no reader].

### 3.4 EX Burst (controller `burst`, `FUN_08A3FE10` per frame) [C structure, G names]
Called from the world update `FUN_088413D0` when the global battle-active byte `*0x089D85E8 == 1`, followed by `FUN_08A50060` (aux burst-demo object `0x08A50568`), and `FUN_08A3D858` (draw hook, phases 4/5). Layout (offsets from `burst`):

| Offset | Meaning |
|---|---|
| +0x1E2 / +0x1E4 | u8 / u16: follow-up part flag and script id (Feral Chaos 2nd part: script `0x2134 (8500)`..`0x21FC`) |
| +0x1F0 | vec (camera / start position from the demo object) |
| +0x214 | **mini-game object** pointer = `FUN_08A3D720(burst, chrp+6)` (one of 20 embedded objects, +0x18 stride; vtable at obj+0x10) |
| +0x220 / +0x224 | UI resource lists (counters, mash meter) |
| +0x228..+0x24C | UI item handles (`FUN_08A3DBD0` creates item 10 and `+0x24C` effect) |
| +0x250..+0x26B | victim mash state: `+0x250` active byte, `+0x251` pressed-last byte, `+0x254` mash meter (0..100), `+0x25C` press power, `+0x260` timer, `+0x264/+0x268` random countdowns for the CPU victim |
| +0x26C / +0x270 | **burster** and **victim** actors |
| +0x274 | u16 burst script id (mini-game vtable `+0x48` slot) |
| +0x278 | **phase** (0 idle) |
| +0x27C | frames in this phase |
| +0x280, +0x284 | flags (`+0x284` = "12-tick intro done once") |
| +0x288.. | super-skill banner (`FUN_08A3EAC0` loads `super_skill.bin`, 0x288) |
| +0x298 | float (victim lift) |
| +0x2A0.. | 0x340 B mini-game scratch (cleared by `FUN_08A3EB70`) |
| +0x1C8 / +0x1CC | the burst pair kept for Feral Chaos' second part (tagteam [L]) |

**Phases** (`+0x278`) [C]:
- **0 -> 1** `FUN_08A3EB70(burst, burster, foe)`: only when `+0x278 == 0`: clears state, `+0x26C/0x270`, `FUN_08874AF8`, chase-manager hook `FUN_08AB54E4`, sets `+0x5B1 |= 0x80` on both (locked), `FUN_08B34E98(burster,0)`, `ref+0x59 = 0`, picks the mini-game by `chrp+6` and binds it with `chrp+7` (`FUN_08A40684`: obj +0 burster, +4 victim, +8 variant, +0xC = `objdata+0xD0` spec chunk; vtable +0x0C init), reads its script id into `+0x274`, ends an EX Revenge (`FUN_08AC9034`), `FUN_088931C4`, strips the effect `0x8000` markers off every actor, phase = **1**.
- **1** (`FUN_08A3FE10` else-branch): `FUN_08837A5C/7A80` both actors (hide hit states), stops the burster's script, **starts the burst script** (`FUN_0882FA10(0,0,+0x130, +0x274, 1)`), `FUN_08AC6080`, fade `FUN_08873CE0/3B64` white 2 -> phase **2**.
- **2**: `FUN_08A3EE44` (scene prep: `FUN_08892F08` stage hide unless `FUN_08A50140`, `FUN_08896240`, `FUN_0881CCDC`, HUD off `FUN_08A3D700`, `FUN_08ACF9C0`, `FUN_08AD0A94`, `FUN_0885A4FC`, burster `+0x188 |= 2`, camera) -> phase **3**.
- **3** (burst cinematic, no mini-game yet): at `+0x27C >= 12.0` once: chrp mask effect `FUN_08856D48` (EX-burst banner), UI counter `FUN_08A3DBD0`; each frame mini-game vtable `+0x20`; when the burster's script `== +0x274` and its motion ended (`+0x188 & 1`): victim UI `FUN_08A3DCA8`, mash UI `FUN_08A3E418` (not chrp 0x13 = Feral), victim placement `FUN_08A3D904`, effect banner; -> phase **4**.
- **4 / 5** (the hit sequence): per frame victim mash `FUN_08A3E4A8`, mini-game vtable `+0x28` update, `+0x68` "finished?" (nonzero -> `FUN_08A3D904`), mini-game draw. End test: burster script `< 8000` or `> 0x21FC (8700)`, or follow-up flagged `+0x1E2` with motion over -> fade white `FUN_08873CE0`, **`FUN_08A3F448`** (teardown: camera `FUN_08B3B310`, lock block `+0x124`, `+0x5B2 |= 1`, `+0x5B1 &= 0x7F`, `+0x188 &= ~2`, `FUN_08ACF964/08ACBEC4` component resets, stage restore `FUN_088931BC`, `FUN_08A4FD94` (Feral second part)), `+0x278 = 0`. A script in `0x2134..0x21FC` instead stores `+0x1E4/+0x1E2` (Feral Chaos' second part keeps the pink sub-stage word `*(0x089D6AC8)+1232 == 2`) [L].
- Frame counter `+0x27C` resets when the phase changes.

**Mini-game type selection and objects** [C]: type = `chrp` record byte `+6` of the burster (via `burster+0x5A4`), variant = `chrp+7`. `FUN_08A3EB70` calls `FUN_08A3D720(burst, type)` = `burst + type*0x18` (types outside 0..19 become 0) and `FUN_08A40684(obj, scratch = burst+0x2A0, burster, victim, variant)` binds it. The object ctor `FUN_08878C28` (init `FUN_08878DE0`) installs the vtable.

`chrp` (system.bin, header version 0x21, count 0x22, 34 records x 0x90) gives type/variant per character id: 1 WoL 3/3, 2 Garland 0/1, 3 Firion 3/0, 4 Emperor 6/0, 5 Onion Knight 8/0, 6 Cloud of Darkness 7/0, 7 Cecil 4/0, 8 Golbez 4/1, 9 Bartz 3/2, 10 Exdeath 7/1, 11 Terra 2/0, 12 Kefka 5/0, 13 Cloud 0/0, 14 Sephiroth 0/2, 15 Squall 9/0, 16 Ultimecia 9/1, 17 Zidane 1/0, 18 Kuja 1/1, 19 Tidus 10/0, 20 Jecht 10/1, 21 Shantotto 11/0, 22 Gabranth 12/0, 23 Chaos 0/0, 24 Kain 18/0, 25 Gilgamesh 14/0, 26 Tifa 15/0, 27 Laguna 13/0, 28 Yuna 16/0, 29 Prishe 17/0, 30 Vaan 12/1, 31 Lightning 3/4, 32 Feral Chaos 19/0, 33 and 34 0/0.

Vtables by type: 0 `08A3B160`, 1 `08A3C890`, 2 `08A3D5E0`, 3 `08A33510`, 4 `08A34D18`, 5 `08A35DB0`, 6 `08A37230`, 7 `08A309C0`, 8 `08A43A40`, 9 `08A38410`, 10 `08A41F78`, 11 `08A39888`, 12 `08A45548`, 13 `08A47230`, 14 `08A4EFD8`, 15 `08A4C1F0`, 16 `08A4D918`, 17 `08A4A888`, 18 `08A48530`, 19 `08A4FC90`. Convention: the function pointer is at offset X, a short `this` adjust at X-4.

Slot map (function-pointer offsets) [C]: `+0C` bind (stores scratch at obj+0x14); `+14` start (once at the phase 3->4 transition; with no object the engine plays script `0x1FA5`); `+1C` teardown (`FUN_08A3F448`); `+24` tick (every frame in phase 3); `+2C` update (phases 4/5); `+34` draw (`FUN_08A3D858`, phases 4/5); `+3C` post (every frame; type 3 overrides); `+44` shared helper (default `08A407F0`, type 8 overrides `08A42500`); `+4C` script id (default 8000 = `0x1F40`; types 7, 8, 12, 18, 19 override); `+54` float (default 0); `+5C / +64` effect ids A / B (default 0); `+6C` done? (default returns 1; types 13 and 19 override, type 17 returns 0). The default base thunk is `08A407B8`.

**CPU burster**: `FUN_08A406C8` returns 1 when the burster is CPU-controlled (`FUN_08B2F3B0`) or has effect `0x134`; each type then runs an auto-play routine (e.g. `FUN_08A39B48` for type 0) that presses through `FUN_08A6427C(brain, cmd)`. `FUN_08A40730` returns the CPU skill tier (seco record `+0x118`, 0..5, see ai.md section 6) that indexes the press-rate tables [C].

**Input predicates used by the mini-games** (pad edge presses use pad vtable slot `+0x14`; AI command read with `FUN_08A64244`) [C]:

| Function | Pad input | AI cmd |
|---|---|---|
| `08B3237C` / `08B32424` / `08B324CC` / `08B32574` | D-pad UP / DOWN / LEFT / RIGHT | 7 / 4 / 5 / 6 |
| `08B3261C` | TRIANGLE | 2 |
| `08B326C4` / `08B32774` | CIRCLE pressed / held | 1 |
| `08B32824` | CROSS | 0 |
| `08B328CC` | SQUARE | 3 |
| `08B32974` / `08B32A1C` | R pressed / held | 9 |
| `08B32AC4` / `08B32B6C` / `08B32C14` / `08B32CBC` | stick UP / DOWN / RIGHT / LEFT | 0x17 / 0x18 / 0x19 / 0x1A |
| `08B32D64` / `08B32E14` | confirm / cancel | 1 / 0 |
| `08B32EBC` / `08B32F64` / `08B3300C` / `08B330B4` | analog up / down / left / right (table A bits 0x100..0x800) | 0x17 / 0x18 / 0x1A / 0x19 |

**Per type** (script ids are motion ids of the burster's objx: `8101..8111` = `0x1FA5..0x1FB5` area, `8500..8503` and `0x2134..0x21FC` finishers):

| Type | Who | Input and rule | Tag |
|---|---|---|---|
| 0 | Garland (v1), Cloud (v0), Sephiroth (v2), Chaos | CIRCLE mash; three sub-handlers by variant (`08A3A0B8`, `08A3A638`, `08A3ABC4`). Variant 0: counter up to 19, stage thresholds {5,10,15,19} -> effect ids 50..54, time cap 180.0 (`DAT_08A3B1D0`). CPU presses at 240/N, N rolled from the tier tables. Scripts 8101..8110, 8500..8503, `0x1FA6/0x1FA7/0x1FAC..0x1FAE`, `0x2134/0x2135` | C mechanic |
| 1 | Zidane, Kuja | CIRCLE mash with per-stage press-count tables at `08A3C900..9F8`; stages carry scripts 8501/8502; variants use different sounds | C/G |
| 2 | Terra | two alternating counters: **CIRCLE and D-pad LEFT** (`FUN_08A3D1C4`), stages {8,8} / {0x10,0x10} / {0x15,0x15}, cap 21, timeout `DAT_08A3D650` = 240.0; scripts 8101..8103, 8500, 8501. (The older text attributing this to type 0 was wrong.) | C |
| 3 | WoL (v3), Firion (v0), Bartz (v2), Lightning (v4) | Prompt QTE; scratch 0x148 B; start `08A3137C`, update `08A33298`, post `08A3167C`, tick `08A3121C`, input `FUN_08A32EBC`, CPU `FUN_08A32C10`, prompt roll `FUN_08A3101C`. Prompt code 0..3 = CROSS/CIRCLE/TRIANGLE/SQUARE, 4..7 = D-down/left/right/up, expected mask `1<<code`; a press counts only if the pressed mask equals exactly that one button; a wrong press marks the slot missed and advances. **v0 Firion**: 5 prompts (first 3 D-pad, last 2 face buttons, each differs from the previous: prev + rand%3 + 1 mod 4), 120-tick window; hits h>0 play `0x1FA6..0x1FAA` by hit count then `0x2134`, 0 hits plays `0x2134`. **v2 Bartz**: 2 prompts per round, up to 4 rounds; a completed round plays `0x1FA6 + round` and re-rolls; a failed round or round 4 ends (`0x2134`, after 4 rounds `0x1FAA` then `0x2134`). **v3 WoL**: 1 prompt per round, up to 6 rounds, direction table [5,6,6,5,5,4,4,7,7,6] picked through a random permutation; round judged when the burster motion ends (`+0x188 & 1`); miss or round 6 ends with `0x2134` (round 6 also plays an extra `0x1FA6+6` and sound `0xF4273`). **v4 Lightning**: 1 prompt per round, up to 4 rounds; codes 0 = confirm + stick up, 1 = confirm + stick down, 2 = confirm + stick left or right, 3 = CROSS (cancel / face / D-pad bits also in the mask); fewer than 4 rounds ends with sound `0x14B1DE0` and `FUN_08A30A70`. CPU: press tables, AI cmd 0x17/0x18/0x1A/0 for v4 | C |
| 4 | Cecil (v0), Golbez (v1) | 3 chord prompts (start `08A34ABC`, update `08A33FB4`, input `FUN_08A3419C`, setup `FUN_08A33660`, CPU `FUN_08A33C70`): each is a D-pad direction (code 4..7) plus a face button of the same axis (down/up with CROSS or TRIANGLE, left/right with CIRCLE or SQUARE; pair table 0,2,1,3,1,3,0,2); accumulated presses within a 10-tick chord window must equal the exact mask, expiry = miss + 10-tick lockout (`+0x1C`); whole-game cap 210.0 ticks (`DAT_08A34D88`). Hits (`+0x10`) pick the script. Cecil: 0 -> `0x2135`; 1 -> `0x1FA6, 0x2135`; 2 -> `0x1FA6, 0x1FA7, 0x2135`; 3 -> `0x1FA6, 0x1FA7, 0x2134`. Golbez: 3 -> `0x2134` (10% roll to `0x21FC` when byte at `(actor+0x30C)+1 >= 100`), 2 -> `0x2135`, 1 -> `0x2136`, 0 -> `0x2137` | C |
| 5 | Kefka | 3 prompts of 8 buttons (random code, consecutive differ); start `08A35368`, update `08A354D8`, state machine `FUN_08A356C8`, input `FUN_08A35B20`, roll `FUN_08A34E00`, CPU `FUN_08A3518C`. State 1 reveals each prompt after 30.0 ticks (`DAT_08A35E20`), state 2 holds 60, state 3 takes input (cap 210.0, `DAT_08A35E24`), state 4 waits 10, state 5 on motion end plays by hits: 3 -> `0x2134`, 2 -> `0x2135`, 1 -> `0x2136`, 0 -> `0x2137`; state 6 after 100 ticks re-rolls and loops to 1. A press is valid only if exactly one button is down; correct = hit, either way the prompt advances | C |
| 6 | Emperor | 5 on-screen 8-button prompts; start `08A362D0`, update `08A3652C`, state machine `08A36638`, input `08A36830`, 2nd stage `08A36EE4`, CPU `08A36114`. Each prompt's window = 44 minus elapsed ticks since the previous press (initial `+0x34` = 20.0), total cap 240.0; a correct single press counts, a wrong press resets to the first state. Hits 0..2 -> `0x2137`, 3 -> `0x2136`, 4 -> `0x2135`; 5 hits start the cinematic stage `0x1FA6, 0x1FA7, 0x1FA8..0x1FA9` (with `FUN_08ACAC60` EX-ability swap toggles and camera) then `0x2134` | C |
| 7 | Cloud of Darkness, Exdeath | **hold CIRCLE** to charge a gauge toward 100/120; release windows: over 120 overcharge, 90..100 gives `0x2137`, below 120 gives `0x2135`; timing 80, 120, 240, 8, 2, 0.07, -4, 10, 120 (`DAT_08A30A30..48`); own script id | C/G |
| 8 | Onion Knight | FF3-style menu; start `08A431C0`, update `08A436F4`, input `FUN_08A429F4`, grid `FUN_08A42790`, check `FUN_08A42100`, close `FUN_08A42088`. Page 0 = 4-row list (D-pad UP/DOWN, confirm enters page cursor+1, cancel closes); page 1 invalid (error sound); pages 2/3 = grids (D-pad cursor wrap, confirm). Correct page is 2, or 3 when burster `+0xD60 == 1` (form 1); only the cell whose value is 0 (random placement) succeeds. Time cap 210.0 (`DAT_08A43AB0`) = failure. Success sets `+0x1B8`, plays `0x1FA8` (`0x1FA7` form 1), waits 128 ticks (180 form 1), then `0x2135` (`0x2134` form 1); failure plays `0x2135` (`0x2134`) at once. Intro `0x1FA6` (`0x1FA5` form 1) | C |
| 9 | Squall, Ultimecia | gunblade trigger: a ring contracts over 80.0 ticks (`DAT_08A38480`); press CIRCLE or R: **perfect = fraction 0.65..0.80**, too early < 0.3, late > 0.8; scripts 8101, 8102, 8500, `0x2134` | C/G |
| 10 | Tidus, Jecht | cursor oscillates 0..100 at speed 6.0 (`DAT_08A41FE8`); press CIRCLE to stop it: **45..55 perfect (result 2), 40..60 good (1), else miss (0)**. Countdown from 20000 at (dt/60)*10000 per tick (about 2 s). Result 2: `0x1FA6` then `0x1FA7` and `0x2134`; 1: `0x1FA6` and `0x2135`; 0: `0x2136` | C |
| 11 | Shantotto | 6-slot ring with random offset (`+0x4E`); start `08A3878C`, update `08A39540`, input `FUN_08A38F50`, wheel `FUN_08A38CB8`, CPU `FUN_08A3929C`. D-pad UP/DOWN move the cursor, first confirm per slot spins, second confirm stops: success iff the resulting ring position equals the previous + 1 (first must be 0, wrap 5 -> 0). Actor vtable `+0x118` plays a motion per (position, success) from the table at `0x08A39970`. Cap 360.0 (`DAT_08A398F8`) or 6 tries; `FUN_08A3DDF4` shows the hits; always ends with `0x2134` (hits only change cast animations / `0x2DC70x` sounds) | C |
| 12 | Gabranth (v0), Vaan (v1) | Slot marker (`+0x2C`) spins 16 ticks (`DAT_08A455B8`) then holds; start `08A44DB0`, update `08A4514C`, state `08A44458`, CPU `08A44140`. In the hold state CONFIRM when the marker equals round+1 succeeds; R pressed (`08B32974`) locks and after 30 ticks (`DAT_08A455BC`) re-spins and `+0x20++`. Shared gauge starts at 30000, drains 10000/60 per tick in states 1/2, 0 = fail (state 4); each success refills half the missing gauge. Rounds advance on motion end, playing script `0x1FA5 + round`; final: round 3 -> `0x2134`, 2 -> `0x2135`, else `0x2136`. Vaan adds effect offsets 3 and 7 and a `0x262` script. CPU: confirm when marker == round+1 else R | C |
| 13 | Laguna | Hold R (`08B32A1C`) to fire (cooldown byte `+2` = 10), aim with the analog stick (CPU cmds 0x17..0x1A); bullets live in a 15-slot pool of 0x30 B; each bullet reaching the victim injects hit `0x933` via `FUN_08808468` and increments the hit byte (`+1`, cap 40). Ends when hits >= 40 or the burster motion ends. Hits >= 40 -> `0x2135` then `0x2134` (10% `0x21FC` if byte at `(actor+0x30C)+1 >= 100`); else `0x2136`. A `0x262` script plays on the victim; intro `0x1FA5, 0x1FA6`, then `0x1FA7, 0x1FA8` (decompile truncated, read from the MIPS view) | C |
| 14 | Gilgamesh | 8 swords on an orbiting ring; start `08A4DC40`, update `08A4DEEC` (calls `08A4E1D8`), setup `08A4DF38`, CPU `08A4E178`; table `08A4F08C` of (id, real flag), only slot 7 (id 0x25) has flag 1. Ring advances one slot per 8.0 ticks (`DAT_08A4F050`). A CONFIRM press picks the front slot `floor(t/8) % 8`; success iff its flag is 1. Success: `0x2135`, `0x2134`; failure: `0x2137`, `0x2136`. CPU picks a slot by tier tables, sometimes the neighbour of the real blade | C |
| 15 | Tifa | 7 reel slots of 0x1C B (start `08A4AC9C`, update `08A4AE78`, main `08A4B234`, CPU `08A4B130`, slot table `08A4C274`); each CONFIRM locks the next reel; symbol (0 best, 1, 2) from a 16-entry row table (rows 0..6). State 1 plays per reel a script from a group chosen by symbol: A [`0x1FA7..0x1FAA`], B [`0x1FAB..0x1FAE`], C [`0x1FAF`], each shuffled and cycled. All 7 symbols 0 -> `FUN_08A3DDF4(1,1)` perfect banner. Final (state 2 on motion end): if byte at `(actor+0x30C)+1 < 100` or the 10% roll fails: `0x2136, 0x2135, 0x2134`; else `0x2137, 0x2135, 0x21FC`. Player UI only for variant 0; intro `0x1FA6`; `0x227` script on the victim | C |
| 16 | Yuna | five timed face-button prompts at motion times 80, 176, 272, 368, ...; random button (CIRCLE / CROSS / TRIANGLE / SQUARE); correct press within 48 ticks (`DAT_08A4D988`) before the cue counts; hit count at obj `+0x28`; end: `0x2134`, or `0x21FC` with a 10% roll when a byte >= 100; scripts 8101, 8500, 8501, 8700 | C |
| 17 | Prishe | 5 timed face-button prompts (same family as 16); start `08A48934`, update `08A48BAC`, main `08A48E88`, tick `08A48708`, effect `FUN_08A4A2A0`. Buttons CIRCLE/CROSS/TRIANGLE/SQUARE; first random, others prev + rand%3 + 1 mod 4. Prompt k window starts at 88.0 - W + 48.0*k (`DAT_08A4A8FC/900`), W = 60.0 for k = 0 else 40.0 (`DAT_08A4A904/908`); only the first press in a window counts (latch `+0x10`); correct sets success byte `+0x74+8k`. At the end of each `0x1FA6` segment: success plays `0x1FA7+k`, failure `0x1FAC`. After 5 prompts `FUN_08A3DDF4(hits,5)` then `0x1FAD, 0x1FAE, 0x1FAF, 0x2134` regardless of hits. Hit event `0xB6D` is injected at cue time + 6.0 (`DAT_08A4A920`) for successful prompts | C |
| 18 | Kain | 3-stage mash; start `08A4754C`, update `08A47888`, main `08A47CA8`, CPU `08A47ADC`. Per-stage button CIRCLE/CROSS/TRIANGLE/SQUARE (next differs), press targets 6/8/10 with times 120.0/180.0/180.0 (table `08A485AC`, compared with burster motion time `+0x1B0`); a stage succeeds when presses >= target in time. Success count `+0x1C`; 3 successes -> `0x2135` then `0x2134`, else `0x2136`. Stage scripts `0x1FA7/0x1FA6/0x1FA8`; success spawns effects 100 and 0x71, failure 0x70. The `0x2136` stage sets `*(DAT_089D6AC8+0x6B2) = 1` and injects up to 3 hits from a local table at motion time 18.0 | C |
| 19 | Feral Chaos | No pad input. Script id (`08A4F23C`) is 8000, or `0x1FA6` when demo helper `FUN_08A50140` is active (demo: `0x1FA7, 0x1FA8, 0x2134`); start `08A4F26C`, update `08A4F40C`, main `08A4F454`. State 0 at motion times 36.0/36.2 sets up the pink sub-stage; on motion end plays `0x2135` if the victim is human-controlled (vtable `+0x144 != 0`) else `0x2136`, then states 1/2 (camera, `0x2134` sub-stage effects at 108.0). The finisher depends only on whether the victim is human | C |

Type 2 state block (for the Terra pattern) [C]: counts presses of the two buttons into `+8` and `+0xC` (capped at 0x15 per UI tick), stage `+4` advances when both counters reach the stage pair, then plays script `0x1FA6` (8102), `0x1FA7` (8103), or final; when both floats `+0x10 / +0x14 >= 100.0` and `+0x18 == 0` the counters hide and `FUN_08A3DDF4` shows the result; at timer `+0x1C >= DAT_08A3D650` it jumps to state 2 (finish: waits for the motion to end, plays script `0x2134 + stage`, state 3). So the attacker mashes to raise the stage (more finishers / longer burst) [C].
**Victim defence** (`FUN_08A3E4A8`, phases 4/5, not Feral): each press of `FUN_08B326C4` on the victim adds power `+0x25C`, meter `+0x254` (0..100) is pushed down every frame (`DAT_08A40594`) and up by the press; **status `+0x24` (flat defence addend of the victim)** is set from the meter: `< 30` -> 0, `< 75` -> +5, `< 90` -> +10, `>= 90` -> **-5**; a CPU victim presses through `FUN_08A6427C` on random timers (`FUN_08A3E688`, per-level tables at `0x08A405E4 / 0x08A4061C`, 7-entry level index from `FUN_08A3E390`), only if `FUN_08A3E328` (victim is AI-controlled by `FUN_08B2F3B0` or has effect `0x135`).
**Damage resolution** [C/G]: the burst's hits are normal attack records (`LIMIT_ATK*`, [L]) of the burster's script, resolved by the standard HP-hit path (`FUN_08AE5BC8`): the burster is the attacker, BRV snapshot = damage, victim defence = `+0x10A0 + status+0x24` (the mash addend above); the burster's crit chance gets `S[0x23]` extra while `burst+0x278 != 0 && burst+0x26C == attacker` (damage-model.md) [C]. There is **no separate burst damage formula** found; the final KO is the HP step `FUN_08AEFF40` [G, not traced through the finisher events]. During a burst: `FUN_08B2F...` tag-in refusals, the chase manager, assist gate (`FUN_08B02784`) and `FUN_08AEDA5C` all refuse (see 1.5), crit and camera preset 5 [L camera-hud.md].

**Burst scene and camera** (read in the code and the files, not run) [C unless marked]:
- The burster stands at the origin; the victim at `(0, y, z)` with y and z from the burst's record plus the two body radii. Both are drawn at actor `+0x80`. The burster's streamed height (about 0.9 to 1.2 m in the prompt scripts) counts: the camera bone moves up with it, the victim does not.
- Backdrop = `general_archive/field/field.bin`: `org98.gmo` for the villains (`chrp` +3 = side 1: ids 2, 4, 6 ... 22, 25), `org97.gmo` (Feral Chaos), `org99.gmo` (everyone else). Seen in the running game for Ultimecia, Jecht, Lightning, Cloud. The upper shells add onto the base; the inner one of `org98` and `B_sky` of `org97` subtract (material blend 0x8094 mode 2). `org98`/`org99` are three nested sky shells (radii about 344, 311, 280) with no floor; `org97` has a floor disc of radius 26.
- The backdrops move by scrolling texture coordinates only (`UVSCROLL` in the GMO's BlindData, applied by `FUN_089B4DCC` every 60 Hz tick). (u, v) per tick, outer / middle / inner shell: `org99` (.00064, .006) / (-.004, .015) / (.0007, .025); `org98` (.00064, .006) / (-.004, .01) / (.0007, .02). `org97`: `A_sky` (-.001, .006), `B_sky` (0, .01), `C_sky` (.001, .002), the rest (.001, .005).
- Camera: script event `0x030C {preset, bone, _}` picks the burster's bone `camera_include` or `camera2_include`. The bone's position is the eye, it looks along -Z with +Y up, and its Z scale is the vertical field of view. Presets 4, 5 and 8 cut hard.
- The lead-in (script 8000 / 8001) is black until the glass breaks: see **The breaking glass** below. The glass sound `0x0303 (100078)` only roughly coincides. Script 8600 is back on the stage.
- A camera bone with Z scale 1 is not used as a camera at that time [read from the data].
- What flies in a burst comes from three places [read from the data]: keyed `0x0204` projectiles in the burst scripts (Kuja, Jecht, Tidus and others; their condition byte is the script's phase, so step 8101 fires only the phase 1 shots), hit windows `0x0743` that fire on contact (Cloud), or one long effect with the hits as plain keyed `0x0108` (Ultimecia's arrows: effect `EX_ATTACK`, bound to motion `_802A`, fx-components/E.md 1d).
- The backdrops' vertices carry alpha (RGBA4444) and it matters for `org97`: floor 0.27, the three light cylinders 0.06 to 0.13 on average; the skies are nearly solid.
- **Feral Chaos** (from a stream recording and pictures of the running game, 22 Dec) has three parts. (1) *Regnum Dei*: scripts 8000, 8101, then 8501 (human victim) or 8502. (2) About 20 s of normal fighting with normal scripts and the normal camera on `org97`'s floor (radius 26 m around the origin); the burst flags are clear and the others stay out of it. (3) *Nexus Ultimus*, a second burst start: 8102, 8103, 8104, 8500, and 8600 back on the stage.
  - 8104: effect `EX_JIMEN` (dark ground and mist) for the whole script, seven `EX_WEP` swords that fly in at ticks 36 to 134 and stay stuck until the motion ends. Both fighters turn into black shapes at about ticks 22 to 32 [seen, the code is not traced].
  - 8500: effect `EX_NOIZE` stuck to the camera (target 4, 4 cm in front of it): TV noise and scan lines for ticks 0 to 110, then the picture collapses like an old CRT: white, a line, a dot, black, until tick 162.
- `0x0220 {N, floor %}` fades the victim out over N ticks, `0x011F {N}` fades them in (Sephiroth 8500: in at 144, out at 188).
- Scripts without `0x030C` (the button prompts): `FUN_08B3AE14(cam, 10000, 0, 5)` plays camera animation 10000 of the fighter's own camera object, `obj/d_<code>` (id at objentry `+4`, loaded by `FUN_08B3C4C8`); 8600 goes back to the normal camera. Its bone is the eye, as with `camera_include`. Only Emperor (4), Cloud of Darkness (6), Zidane (17), Shantotto (21), Chaos (23), Tifa (26) and Prishe (29) have scripts that need it [read from the data]; all others put `0x030C` in every script.
- Where they stand [read from real-match streams of 31 characters, 22 Dec]: from 8101 on the burster is at (0, 1.2, 0) and the victim at the origin, turned by pi; in 8000 both are near the origin at height 0.

**The breaking glass** (read in the code and the files, 22 Dec 2026; our copy of it matches pictures of the running game for Bartz, Ultimecia and Kefka) [C unless marked]:
- No script event starts it. `FUN_08A3EB70` sets burst state 1: lead-in script, a full-screen fade, capture flag `*(0x08ACEE20)+8 = 1`. One tick later (state 2) `FUN_08A3EE44` switches to the backdrop (`FUN_08892F08`) and starts the crack, `FUN_08ACDA90(*0x08ACEE24, data, variant)`. **Crack clock = lead-in tick - 1.** The black is the captured frame (480x272, `FUN_08ACD138`) drawn on the pieces; the backdrop is already behind it. Fighters are in front.
- Data: `obj/p_<code>.objx`, ARC section type 9 (`p_fi`), magic `hibg`, one per character. u8 variant count at +4, 36-byte records from +8: u32 groups / verts / pieces offset; +12 u16 not 0 = not for the start; +14 s8 link (>= 0: verts and pieces of that record); +15 u8 half thickness x 100; f32 halfW, halfH, distance, fov; +32 u8 own perspective.
- Each block starts with a u32 count. Verts: 2 f32. Pieces: 20 bytes and one more at the end (f32 cx, cy, u32 group mask, u32 outline offset, u32 triangle offset, from the block start); the outline is u16 vertex numbers up to the next piece's, the n-2 triangles are u16 numbers inside the outline. The pieces cover the screen exactly.
- Group, 144 bytes: u32 t0, t1; +8 centre; +20 u8 delay mode (0 none, 1 distance to A, 2 distance to the line AB, 3 random x 10; all x k), +21 u8 delay not taken from the life; +24 A, +36 B, +48 k, +52 life jitter; +56 u8 ignores slow motion, +57 u8 fade, +60 fade ticks; +64 direction, +76 its spread, +88 radial part, +92 speed, +96 its spread, +100 gravity, +104 acceleration; +108 axis, +120 its spread, +132 part across the radius; +136 degrees per tick, +140 their spread. A group with t0 = t1 and no fade ticks just makes a hole (Bartz's arrow shapes at 30, 36, 42, 48, 54, then the break at 84).
- Variant: random among those with +12 = 0 (`FUN_08A407F0`; Onion Knight, Tidus and Jecht have two). Sephiroth's prompt code (`FUN_08A3ABC4`) and Feral Chaos' (`FUN_08A4F454`) start a second one in the middle of the burst with a new capture; the times are not traced and the viewer does not show it.
- Not checked: the blend of the state 1 fade, the order of the rotation product.

**Effects the code starts** (by record id, no event names them; first record of the id only) [C, the times of prompts depend on the player]:
- After the burst, once, when the burster goes to 8600 (`FUN_08A3F448`): 9000 and 9001 at the burster, and where the victim stood before the burst 9002 + 9003 (finisher 8500 / 8700) or 9004 + 9005 (any other). Feral Chaos has his own branch.
- Sephiroth (`08A3ABC4`): 5 / 10 / 15 presses 36 / 37 / 38; all 19: 41 with 8102, else 60. Cloud (`08A3A0B8`): 50 / 51 / 52, each replaces the last. Garland (`08A3A638`): 51 per press, 52 per stage, sets 53, 54-56, 57-61, 62-69. Cloud of Darkness (`08A2F93C`, `08A2FB70`): 46 at the start, 45 on the first hold, 47 at the top.
- Warrior of Light (`08A31FB4`): 49 + round on the victim. Bartz (`08A30BE0`, `08A30A70`, `08A32588`): 61 + 85 at the start and after each round, at the end 78 and 81 + i. Lightning (`08A3167C`): 86 at tick 76. Cecil, Golbez (`08A3419C`): 90 + k per good chord. Jecht (`08A41774`): 46 miss, 38 good, 39 perfect; second stop 48 / 47.
- Squall, Ultimecia (`08A37A00`): 78 on the victim per good press, with a hit. Kain (`08A4754C`, `08A47CA8`): 107 (a flat dark sky stuck to the camera, drawn behind all else) + 101 (purple light and streaks) from 8101 through his three stages; with 8104 101 ends and 100 (clouds) + 113 come when all three went well, else 112; 107 is removed when the finisher begins (`FUN_088A6C70` = remove an effect at once). Laguna (`08A46208`): 112 start, 114 bullet, 110 muzzle, 111 / 112 aim. Prishe: 102..105, 108, 110 + i, 124, 125 (places and times below). Gilgamesh (`08A4DD5C`, `08A4E1D8`): 103 / 98 on the victim, 80 on entering 8105 / 7 / 9 / 11, 55 on 8104 / 6 / 8 / 10, 81 + 96 with 8502; the swords are held weapons (**Gilgamesh's swords** below). Feral Chaos (`08A4F454`): 81 on the victim.
- Prishe's places and times. Static values are written by the constructor `08A4A6BC`: ring points `08A4A980` (6 x vec4): (0,0,-5.19), (3.75,0,-5.19), (6.09,0,1.99), (0,0,6.4), (-6.09,0,1.99), (-3.75,0,-5.19); rise table `08A4A9E0` (5 x 48 bytes: start tick, offset, speed 0.01, acceleration 0.01). In 8000, orb k (102) appears at motion time 70 + 2k and rises. Stage clock C (`obj(+20)+4`) runs from 8101: until C = 58 orb k comes down to point k + 1, with g = (1 - C/58)^2: radius to 2 m, turn 120 deg, height 10 m, each x g (`08A4A8D8..90C`); at C = 58 the line 124 joins them. A good press k at C = 88 + 48k: 105 on the point, the orb ends, and at 114 + 48k spear 104 + trail 125 fly to the origin in 6 ticks (`08A4A910/914`) and stay. She stands on point k and moves to k + 1 during 8102; the victim's middle is at the origin (`08A4A2A0`). When all five are done: 8109, 8110, 8111, 8500, clock back to 0, one 110 + k per success at the origin; 108 (the blast) at 230, spears gone at 270.
- Gilgamesh's ring (`08A4DC40`): the table's "ids" are bones: 23, 49, 61, 53, 51, 25, 27 hold spawn-table row 16 (`w_fiv212`), bone 37 row 15 (`w_fiv211`, the real one). Spawned with 8101 (`08850574`), removed when 8103 begins; the turning is the motion of 8102.
- **Gilgamesh's swords** after the ring [read from pictures of the running game, both endings]: the picked sword is on bone 61 (`r_wep`). Success: 8103, 8105, 8107, 8109, 8111, 8501, 8500, 8600 with row 15 (`w_fiv211`, gold). Failure: 8103, 8104, 8106, 8108, 8110, 8503, 8502, 8600 with row 16 (`w_fiv212`, blue). In 8502 he has thrown it up: it falls blade first and hits the victim at ticks 146 to 152 (the HP hit).
- None: Emperor, Kefka, Terra, Zidane, Kuja, Onion Knight, Shantotto, Gabranth, Vaan, Tifa, Yuna, Exdeath, Tidus, Firion.
- Records with trigger 2 (Emperor 90..93) belong to a hit rule of normal play (`FUN_088AADAC`), not to the burst.

**Forms in a burst:** Onion Knight's lead-in is 8000 -> 8101 -> 8103 -> 8500 as the Ninja and 8001 -> 8102 -> 8104 -> 8501 as the Sage (model slots 1 and 2); the kind of HP attack that started it decides: byte burster `+0xD60` = 1 is the Ninja (`08A431C0`: lead-in 8000, intro `0x1FA5`), anything else the Sage (8001, `0x1FA6`). Cecil changes with `0x011E {form}` (1 = Paladin): 8000 at 0 -> 0, 8101 at 20 -> 1, 8103 at 40 -> 0, 8501 at 12 -> 0, 8500 at 158 -> 1. Scripts can wait after their motion ended (Onion 8103: 180 ticks).

### 3.5 EX Revenge [C unless marked]
- **Trigger** (controller, section 4): EX press (R + Square, `FUN_08B31F54`) with `FUN_08B337A0` true (full gauge), no `+0x5B6` bit 0x80, foe not busy, **and `FUN_0883923C(actor) == 1`**: actor is in a reaction script (500..798, `FUN_08838074`) and `+0x304` (last attacker) is a live actor (`FUN_0883739C == 1`) or a kind-3 object. Then `FUN_08AC997C(exrev, actor)` + `FUN_08ACA66C(actor+0x784)`.
- `FUN_08ACA66C` (EX controller side): effect `0x0D` at the actor, **script 3000** (+ queue 0x65/0x66, `FUN_08834934`), `+0x384 &= ~0x800`, `FUN_08B33F8C(actor, chrp+0x84, 0, 0)`, `+0x5B5 |= 0x80`, **EX gauge `+0x18 = 0` (spent)**, controller `+0x18 = 50.0`.
- Manager object `exrev = *(0x08ACA350)`: `+0` enable byte, `+4` id passed to the HUD (`FUN_08856D70`), `+8` **state** (`-1` idle, `0` running), `+0xC` timer, `+0x10` owner, `+0x14 / +0x18` per-hit pair (flag `-1` none / 0 / 1, stamp), `+0x1C` effect handle (effect `0x0E`), `+0x20` second enable byte, `+0x24` float, `+0x30` float step (clamped `>= 0.001`), `+0x34 / +0x38` stamps. `FUN_08AC9284`: `*exrev == 1 && exrev[0x20] == 1`.
- **Start** `FUN_08AC997C`: ends a running one (`FUN_08AC9034`), **slow motion channel 5 = `+0x30 * 2`** (0.002 in retail logs [L]), blur `FUN_088759FC`, `+0x5B6 |= 0x10` on the owner (= "revenger"), `|= 0x20` on the foe (frozen: skipped by the controller), if the foe is not in state 0x1F it is pushed back (vtable +0xE4 with `-forward`), its action cleared (`FUN_08834934`, `FUN_088341A4`, `FUN_08B308B8`); cancels projectiles (`FUN_08ADB3F0` list + `+0x116 = 1` on every object owned by the foe); effect `0xE`; screen flash `FUN_08873D34`; `exrev+8 = 0`.
- **Update** (`ASSIST`-like task `obj__EX_REVENGE_MANAGER__Update` prio 31700 = `FUN_08AC949C` -> `FUN_08AC9230` -> `FUN_08AC9D7C` when state 0): each frame sets owner and partner `+0x5B7` bits (1 = revenge-input open, 4 = in a cancelable motion) with `FUN_08AC96A0` (`FUN_08AC97A0`: actor not blocked, `FUN_0882FE7C` motion-allowed), watches the owner's hit queue (`+0x534`, entries 0x40 B from +0x180: `+0x28` target, `+0x34` byte == 1, `+0x36` attack id) to decide when the revenge window ends [tail truncated in the decompile, end rule open question 4]; the window ends through `FUN_08AC9034` (releases channel 5, restores speeds, clears `+0x5B6` bits, `+8 = -1`). **Retail bug found in tagteam**: both functions bail without ending when the owner pointer is 0 or `FUN_0883739C(owner)` fails, leaving channel 5 at 0.002 forever [L].
- `FUN_08AC94BC(actor)`: true when the actor's current attack record (`FUN_08B30898`) is not flag `0x400` and has a follow-up in the chain tables (`FUN_08AB7F40` / `FUN_08AB8100`): "revenge may cancel here" [G].

---------------------------------------------------------------------------------------------------------------

## 4. Command mapping `FUN_08B3526C` (fighter controller, 6812 B)

Called from the fighter step (fighter-update.md step 7) for every actor kind that runs the fighter step (assists too, with a NullPad and the AI brain).

### 4.1 Input sources [C]
Every command test (`FUN_08B30E10`, ...) has the same shape: **AI** (`brain = +0x5C4`: `FUN_08A64260(brain, cmd)` = *pressed this frame*, `FUN_08A64244(brain, cmd)` = *held*) **OR** the logical pad of the side (`+0x5A0 -> +0x34` pad object; vtable `+0x08` isHeld = word `+0xC` with adjust `+0x8`, `+0x10` isPressed = `+0x14`/`+0x10`, `+0x18` isReleased = `+0x1C`/`+0x18`; 64-bit mask `{lo, hi}` = `DAT` pairs at `0x08B3AC10..0x08B3ACD8`), skipped when `FUN_08B340B0(actor) == 1`: the AI controls this actor (`FUN_08B3416C`, or `FUN_08A640AC(brain) == 2` and no burst) or `+0x5B4 & 0x40` input lockout.
Logical mask values and the default buttons (table B, `research/vcking101/pad-module.md` 3.2):

| Mask {lo,hi} | Button(s) | Predicate (AI cmd) |
|---|---|---|
| `{0x00100000,0}` | CROSS | `FUN_08B31B48` pressed (0x0D or 0x10), `FUN_08B31CFC` held (0x0D), `FUN_08B31C2C` pressed (0x1E, gated `+0x5B7 & 8`) |
| `{0x00200000,0}` | CIRCLE | `FUN_08B30E10(actor, 0)` pressed (0x0A), `FUN_08B30F9C` held (0x0A, latch `+0x5B4 & 8`) = **Brave attack** |
| `{0x00400000,0}` | SQUARE | `FUN_08B309C8` pressed (0x0B), `FUN_08B30B54` held (0x0B, latch `+0x5B4 & 0x10`) = **HP attack** |
| `{0x00800000,0}` | TRIANGLE | `FUN_08B318BC` held (0x0E) |
| `{0,0x02}` | L | `FUN_08B31DA4` released + AI 0x0F held (lock-on switch / target toggle, `+0x12AD`) |
| `{0,0x20}` | R | `FUN_08B316E8` held (AI 0x11; air needs effect `0x113`, ground `0x112`) -> **guard** `FUN_08A5B2B4` |
| `{0,0x40}` | R + CIRCLE | `FUN_08B320A4` pressed (0x16): **summon request**, EX-chance answer |
| `{0,0x100}` | R + SQUARE | `FUN_08B31F54` pressed (0x12) and `FUN_08B31108` pressed (0x0C, in EX Mode or chrp mask `0x8000`), `FUN_08B31244` held/pressed (0x0C): **EX button** |
| `{0,0x200}` | SQUARE (burst row) | `FUN_08B31FFC` pressed (0x13): **accept EX Burst** |
| `{0,0x400}` | CIRCLE (burst row) | `FUN_08B3214C` pressed (0x14): **decline EX Burst** |
| `{0,0x08}` | CROSS (row) | `FUN_08B31640` pressed (0x0D) = special (class 6) |
| `{0,0x10}/{0,0x80}` | R+CROSS / R+TRIANGLE | `FUN_08B313BC` (dash / air dash, effects `0x10F`, `0x111`; AI 0x10 held) |
| `{0,0x40000}` | L + CIRCLE | `FUN_08B321F4` (0x1B): **call assist kind 1** (also gate `FUN_08B34E38` clear) |
| `{0,0x80000}` | L + SQUARE | `FUN_08B322B8` (0x1C): **call assist kind 2** |
| `{0x10000,0}` held + `{0x20000,0}` pressed | L (held) + R (press) | `FUN_08B3315C` (AI 0x1D): **form change** (needs `actor+0xD5C` form record type 1, not in burst phase > 1) |
| `{0x40,0}`, `{0x2000,0}` | LEFT bit, CIRCLE (table A) | burst mini-game mash buttons (`FUN_08B324CC` AI 5, `FUN_08B326C4` AI 1) |

**Call-assist buttons, verified [C]**: `FUN_08B321F4` (kind 1) tests mask `DAT_08B3AC78/7C = {0, 0x40000}` = L+CIRCLE, `FUN_08B322B8` (kind 2) tests `DAT_08B3AC80/84 = {0, 0x80000}` = L+SQUARE, `FUN_08B320A4` (summon) tests `{0, 0x40}` = R+CIRCLE; AI commands 0x1B / 0x1C / 0x16. The comments in `runtime/tagteam.cpp` (near lines 14265 and 14736) that say R+Circle / R+Square for assist calls are **wrong**; the doc is right (L).

(Which physical key a **row** belongs to can differ when the player remaps; the labels follow the default table. All lo-word table-A bits `0x1000..0x8000` are TRIANGLE / CIRCLE / CROSS / SQUARE raw; bits `0x10..0x40` D-pad UP/DOWN/LEFT.)

### 4.2 Order inside the controller [C]
1. `+0x188` bit 0x20 (invulnerable mirror) = `+0x197 & 0x80` of self or partner; `+0x380 &= ~0x20`. Return if step `*(0x089D5EAC) == 0` or `+0x380 & 2`.
2. **Scripted EX Burst demo**: burst idle, `FUN_08A50140 == 1`, `FUN_08A50154 == actor`, its delay `FUN_08A50164 <= 0`, `FUN_08B35054` -> force the chance accept (`FUN_08ACAAC8` + `FUN_08ACA64C`) and return.
3. **Queued command repeat** (unless `+0x5B6 & 0x20`): four entries at `*(+0x4AC) + 0x14*i` {cmd, arg, interval, timer, active byte}: when `+0x193 & 0x20` and the entry's timer is 0 and the matching press (Circle / Square) is true, vtable `+0x118(cmd, arg)` re-issues the action (hold-to-repeat moves), timer = interval [G].
4. **Input mirror bits** in the 64-bit status `+0x388/+0x38C` (low word, set when true, cleared otherwise) [C]: `0x80000` cross pressed, `0x100000` cross held, `0x200000` circle pressed, `0x400000` circle held, `0x800000` square pressed, `0x1000000` square held, `0x2000000` EX press, `0x4000000` triangle held. If circle or cross is pressed during `+0x196 & 4`, `+0x5B4 |= 2`.
5. **Form change** (not in `+0x5B6 & 0x20`, `FUN_08B34E38 == 0`, `FUN_08B3315C`): `+0x384 |= 0x2000000` in short windows, `FUN_08B33DDC(actor, next)` (direction reversed by effect `0x5D`); character id `0x1F` (Lightning) logs HUD events `0xD..0xF` (paradigm).
6. **Summon request** (section 2) then **assist call bits** `+0x5B6` bit 0 / 1 (1.5) and `+0x5B3 &= ~0x10`.
7. Return if `+0x5B1 & 0x80` (cinematic lock).
8. **EX press** (`FUN_08B337A0` && foe not busy && `FUN_08B34E38 == 0` && `FUN_08B31F54` && alive masks clear): in a hit reaction -> **EX Revenge** (3.5), else -> **EX Mode** (`+0x5B6 |= 0x40` first if mid-action, `FUN_08ACAFAC`).
9. If `+0x5B6 & 0x20` skip to the end; else **action commands** (sub-order, first match wins; `iVar3` = dash result):
   a. dash / air-dash input `FUN_08B313BC` -> `FUN_08B2D84C` (dodge / dash start, `FUN_08B3A5BC` direction);
   b. cross-press with `FUN_08B31C2C && FUN_08B3362C` (chase-from-air gate) -> **dodge / chase actions**: `FUN_08B33580` true -> `FUN_08AB6348(chase mgr, actor, foe, 0)` = **chase start** (`FUN_08B35018`, `FUN_08B333F0`, HUD `FUN_08ABB458`); `FUN_08B3362C` true on the partner (assist chase) similarly; otherwise `FUN_08834C10(actor, 0x1A, 0)` (state 0x1A, "chase / wall-rush finisher") [G];
   c. ground / air jump: scripts `0x64` (jump start) / `0x67` (air hop), `+0x1074` jump counter `++`, `FUN_08834894`;
   d. effects `0x130 / 0x132 / 0x12F`: one-shot passives (`FUN_08A573CC`, chase `FUN_08AB6348`);
   e. **EX special action** (R+Square in EX Mode): `FUN_08B31108` + gates -> `FUN_08B33544` ("EX input allowed" bit `+0x195 & 2`) -> `FUN_08B2D664(actor, 4)` or form change (chrp mask `8`: Cecil / Chaos);
   f. `FUN_08B31244` (EX held) + `iVar2` (vtable +0x150 "can start attack") + `FUN_08B2D80C` = `FUN_08B382B8(actor, 1)`;
   g. **HP attack**: `FUN_08B309C8` pressed, not L+Square, no revenge flag -> `FUN_08B334D0` ("HP attack allowed" `+0x195 & 1`) ? `FUN_08B308B8` + `FUN_08B2D664(actor, 2)` : needs "can start attack"; held variant `FUN_08B30B54` -> `FUN_08B2D82C` (`FUN_08B382B8(actor, 3)`);
   h. **Brave attack**: `FUN_08B30E10` pressed, not L+Circle -> `FUN_08B33508` ("Brave allowed" `+0x194 & 0x80`) ? `FUN_08B308B8` + `FUN_08B2D664(actor, 0)`; held `FUN_08B30F9C` -> `FUN_08B2D80C` (kind 1);
   i. **special** `FUN_08B31640` -> `FUN_08B2D664(actor, 6)`; effects `0x12F`, `0x79` (random 0/2/dash) fire-and-forget extras;
   `FUN_08B2D664(actor, class)` -> `FUN_08B382B8(actor, class, 0)` (attack start, fighter-update.md: kind 0/1 BRV, 2/3 HP, 4 special) and, when the current action is still cancelable (`+0x193 & 1`), retries with the previous record; success sets `FUN_08AB8568(+0xF70)` (chain manager) and `+0x5B9 |= 4`. If any of these fired and `+0x5B0 & 2` was set, `FUN_08B306D8(actor, 0)` drops the lock target.
10. **Cancel / lock edge cases**: `FUN_08B326C4` press -> `+0x107F++` (counter); `FUN_08B2FBCC` + `FUN_08B30D68`/`FUN_08B30CC0` + `FUN_08B34E38 == 0` -> `FUN_08A53290(actor, n)` / `FUN_08A52FE4` (dodge/guard cancels: states 0x16.. / dodge `FUN_08A50C08(actor, 1)`); R held -> **guard** `FUN_08A5B2B4`; `FUN_08B305E8` -> component calls `FUN_08ACBD58/08ACBCC8(+0x6E0)`; `+0x380 |= 0x20` when `+0xD44` object exists.
11. **Tail**: if `+0x5B6 & 0x20 == 0`: air-hold states: `+0x384 & 4` handling -> states `0x10 / 0x11` (landing animations, chosen by `+0xBC` y velocity), and from them `FUN_08834C10(actor, 0x12, 0)` when chrp mask `0x40` and not EX Mode (glide, Terra / Kefka / Sephiroth [L]); then pad-held test for `+0x12AD` (lock-held latch); `FUN_08B31DA4` (L release) -> `FUN_08B3AFD4(camera)` and `FUN_08B306D8(actor, 0)` (switch target); `+0x5B0 & 2` cleared with the same call.

(The sub-steps 9b..9i are listed in source order; the distinction between ground / air variants lives inside `FUN_08B382B8`, `FUN_08B2D84C`, not here.)

---------------------------------------------------------------------------------------------------------------

## 5. Wall rush, wall hit and chase

Wall rush is already fully read in [../archive/guard-dodge-walls/README.md](../archive/guard-dodge-walls/README.md) (summary 8) and [../archive/open-questions/dummy-and-sound.md](../archive/open-questions/dummy-and-sound.md); this section ties it to the engine objects:
- `FUN_0883C7BC(actor, sweep)` [C]: runs when actor `+0x380` bit `0x2000` or `0x4000` is set (the chase markers below) -> records the sweep via `FUN_0881C608(world, +0x53C, actor, vtable+0x1F8 result, vtable+0x200 result)`; if `+0x384 & 0x10000` is clear it runs the sweep (`FUN_089A3868` copy). Wall rush itself (`+0x384` bit `0x10000` once per flight, script 704 / 754, state 0x12, then 101) is the `FUN_08838300`-named wall check of the straight-flight states (states.md state 3 `FUN_08A61710`, state 0x17 drag `FUN_08A51930`) [archive: confirmed]. No extra atkp or damage is applied on the wall [archive].
- **Chase** (the player-visible "wall rush / chase" sequence) [C]: after a blow-away the attacker's `+0x190` bit `0x10` ("chase window", set by a script opcode on finishing moves, see archive event-ops D.md) and `FUN_08B33580` (not kind 1, no EX Revenge running, foe `+0x300` valid and blown away `FUN_08837584`) make the controller call **`FUN_08AB6348(chase mgr 0x08AB6738, attacker, foe, flag)`**: ends an EX Revenge, stores both actors (`+0x1C / +0x20`), `FUN_08A57558`, sets both `+0x5B1 |= 0x80` (locked), `+0x384 |= 0x2000` (attacker) / `0x4000` (foe), camera shots `FUN_08B3AEB4(...,0x834 / 0x83E)`, slow factor `*(0x089D6D80)+0x128 = 2.0`, manager state `*mgr = 1` (flag 0: new chase) or `2` (continued chase, counter `+4++`). `FUN_08AB5558(mgr) == 1` while it runs; the assist gate, EX press and the call buttons all refuse during it (1.5). An **assist chase** is the same chase started by the assist partner's bit (`FUN_08B3362C`, partner `+0x190 & 0x10`) [L, tagteam].
- Wall-hit camera / HUD: the `0x2000 / 0x4000` markers are what `FUN_08B3B748`-style aim and the camera manager read; wall contact itself triggers shake 10 ticks [archive].

---------------------------------------------------------------------------------------------------------------

## Open questions (need runtime data or a lot more reading)

1. `assist.bin`: sub-record `+6` (u16) and `+5` have no reader found; the exact meaning of the u16-table ids and of the globals with no reader (`+0x1C, +0x20, +0x40, +0x50..+0x64`); the `+0x38 == 0` timed-call starter. Everything else is decoded in 1.1.
2. Call placement `FUN_08B031AC`, `FUN_08B01EE4`, `FUN_08B02164` and the lock tracker `FUN_08B04870` are truncated by the decompiler ("does not return" on `FUN_08838300`, a float getter): read the MIPS of the overlay to name the offsets of the entering assist and the transitions 0->1->2->3.
3. EX spec block `*(0x08B4AFA8)` (gain per core / orb / hit kind, drain time `+0x30`, drain per mode) and the globals `s16(0x09AFDE7C / 7E / 80)`: runtime values from `battle.bin/spec`.
4. EX Revenge end rule in `FUN_08AC9D7C` (truncated), and what sets `+0x5B5` bit 7 / `FUN_08B34E38` (`+0x5B6` bit 0x80) [seems "assist call disabled"].
5. EX Burst: all 20 types are now traced [C] (section 3.4). Finisher damage path: see damage-model.md "EX Burst finisher damage path". Still open: `FUN_08A50060` / `0x08A50568` (burst demo object) and `FUN_08A4AC08`.
6. Who sets `+0x12A9` (summon armed), the full `+0x5B6` bit table (bit 0x40 and 0x80 meaning), `+0x5B4`/`+0x5B7` latch bits.
7. Kind 2 (`FUN_08805C6C`), kind 4 (`FUN_08827854`), kind 9 (`FUN_08814994`) actors and the EX core / orb object (kind 5?); how `FUN_08B3337C/33394/333B4` count points.
8. assist-gauge machine state 4 and the 0x14-byte entries of the per-state tables at `0x08AEED30 / 0x08AEED58`.

## Runtime findings (from tag-team.md)

Retail facts collected from runtime notes. Tags: [L] = from the repo doc named; [C] = checked in the Ghidra decompile.

- Summon gates (summon request refused when any is false): `FUN_08A235C0`, `08A23454`, `08A07504`, `08889B10`, `0889120C`, `08891944`; request reaches the rules step `FUN_08A23DA8`. Summon manager `g_sum_mgr` = `0x09AEE40C` (RP6 run). Summonstone built once per side at battle start by `FUN_08890BB8` (keys on the equipped stone, not charId). [L: TODO list, 'Party']
- Score cores (EX cores that appear on stage): list at `*(0x08ABBDF8)+456`, entries 224 bytes at `*(mgr+48)`; core object `+1364` state 0 idle / 1 appearing (0.4 s) / 2 out (taken), `+1360` byte flag; spawn at fixed points every ~30-40 s. `FUN_08B40A50` = nearest core via `FUN_08AB7B7C`. Pickup = fighter collision object (`+1128`, `FUN_0883EA64`, after `FUN_08AC30D0` allows the fighter): runs `FUN_08AC1610` (core -> 5; `FUN_08AB6A80` stops core object, `+1364`->0) and `FUN_08B33384(fighter, points)`. Only the two slot fighters are in the list. Orbs: `FUN_08ABF104 -> FUN_08B333A4`; `FUN_08AC04F8` clears core flag and orb counter every frame. [L]
- Break bonus: `FUN_08AE4310(handler, kind)` books the stage BRV bonus of a break as pending BRV on the reacting handler's `+20` (its opponent handler); `FUN_08AE3008` applies it a moment later. [L]
- EX gauge handler = damage-module chain slot `C+32` (vt `0x08AECBA8`, 16 bytes: next, vt, owner, in-EX word), run via `FUN_08AEBF10(handler, module)`; `FUN_08AEC338` = gain (core points while `+0x12A4` set, orbs). Chain: `C+8 FUN_08AECE14`, `C+16 FUN_08AEFBBC`, `C+24` damage handler (`08AE090C/09C4/0AB0`). HUD reads `+0x1C` with thresholds 5000 / 10000 (`FUN_089EE014`). [L]
- Assist manager (object `0x09AEDC50` on host, 0x60 bytes, init `FUN_08B01558`): `+0` byte, `+4` LCG seed, per side k a 24-byte record. [L]
- Summon manager updater `FUN_08A23DA8` (`this` = `0x09AEE40C`), called per frame via `FUN_08A22978 > 08A220F4 > 08A23358 > 08A23DA8` (battle HUD / message system; also reached from `08A07DFC`). Per side, after `FUN_088912D0(this + 240 + 40*side)` says yes it runs `FUN_08B33914` (uses `+0x10CE` -1, `+0x10D0` = 1) and the cut-in chain. The summon request bit (written by `FUN_08B3526C`, byte `|= 0x10`) is read and CLEARED by `FUN_08A23DA8` (`byte &= ~0x10`). Cut-in / BRV message chain: `FUN_08AE3E34 < FUN_08891D84 < FUN_08A00078 < 08A02628 < 08A03BD8 < 08A07DFC < 08A23DA8`; summon-only callees `FUN_08AEA080`, `FUN_08AE9E2C`, `FUN_08AE3710`, effect start `088A9DE8`. (Elsewhere tag-team.md calls the same function "the rules step" that picks the loser: the same object decides KO/finish and summon.) [L: 'Summon' TODO] [C: gh.py 0x08A23DA8 shows `FUN_08A23DA8(this, flag)`: `FUN_08A235C0` gate, then per side `FUN_08A22C78(side)`, `FUN_08891510(this+0xF0+side*0x28)`, `FUN_08891944`, `FUN_0889120C`, `FUN_08A23488`; entries at `this+0xF0` stride 0x28, sub-object at `this+0xF4`.]
- Summon manager `this` = `0x09AEE40C`. One summon per SIDE: entry `bs + 0x754 + 40*side` (stride 40; `this+244` = `0x09AEE508`) made once at battle start by `FUN_08890BB8(entry, side, stone id)` (called from `FUN_0888C4C8`; slot setup `FUN_08890BB8(bs+1876+40*i, i, char)`): `+20` = the record's stone id (Squall 0x19; CPU 0x04 / 0x03 / 0x13 ...), `+24` = resolved summon (id 0x19 = the Moogle's RANDOM stone, so `+24` differs per run; 0x3B plain / 0x1F tag unexplained), `+36` vtable `0x089CA748`; then `FUN_08891B8C` / `FUN_08891C18` set the entry up and load its resources once. Used flag `this + 0x3C8 + 4*side`. Stone table `FUN_088C6CA4(id)`: 0x32 records; 0..0x0B = AUTO stones (`+8` low byte 3): `PAST_AUTO`, `COPY_AUTO`, `WALL_AUTO`, `RAND_POCT` (0x19), `CHEAT`... [L: 'Summons' round]
- Summon request: bit `0x10` of actor `+0x5B3`, set by fighter step `FUN_08B3526C` on R + Circle (CPU: `FUN_08B2FB6C`). Step `FUN_08A23DA8` takes it per slot, gate `FUN_0889120C -> FUN_08A22C78(entry side) + FUN_08B3390C(actor)`; `FUN_08B3390C` reads summon uses `+0x10CE` (a partner spawned with 0 is refused; with `+0x10CE` = 0 the request is dropped). After `FUN_088912D0(entry) == 0` at `0x08A24018` it runs `FUN_08B33914(actor)` (its ONLY call from this step): `+0x10CE - 1`, `+0x10D0 = 1`, then the cut-in `FUN_08A07DFC`. `FUN_08A22C78` = slot-actor getter (side -> fighter). Per-side step gate `FUN_08A235C0(this, flag)`; also reads `*(0x089D6A00 + 27128)`, `FUN_08ADFE20` (not decoded). In tag mode the request bit is set but never cleared (manager does not consume it); in plain mode the manager clears it. [L]
- Summon orb: manager `FUN_08A220F4` owns a HUD object at `manager + 256`; per-frame step `FUN_08A06370` (`FUN_08A06524 / 08A06684 / 08A0676C`) creates the orb effect when `FUN_08A06A18` says the side can summon (gate `FUN_0889120C`, reads `+0x10CE`), deletes it otherwise. Item `0xEF` in `FUN_08A220F4` calls `FUN_08A07320(manager+256, side)` -> `FUN_08A0641C` re-creates the effect and sets uses to 1. Summon scene set-up `FUN_08A02300`, factory `FUN_08A02E88` (per-side summon objects). [L]
- Revenge/EX special timer: per-frame `FUN_08AC9D7C` counts the timer with the owner's step and ends via `FUN_08AC9034` (releases channel 5, restores `0x089D4920`/camera words, clears flags, mgr `+8 = -1`); a legit revenge runs 3.1-5.2 s of battle ticks. [L]
- Burst scene: human flag = actor `+0x5B0` bit 4, set by `FUN_08B2EF44` once at battle start for the human's slot fighter (it also sets the lock block shown byte `FUN_08B3B310`: `+0x125`). Class step `FUN_08A3624C` tests predicate `FUN_08B2EF74` before creating scene objects `ctl+0x228` / `+0x24C` via `FUN_08A3DBD0`. Effect scripts `FUN_0887D868`. EX burst backgrounds are sub-stages: loading screen `FUN_08B177FC` (field.bin open only there) loads only the sub-stages the TWO slot fighters' records ask for (flags at sp+32..34, names sp+36..44, `FUN_088934E0(data, size, k)` per flag; k 2 with `FUN_0889991C(0)` / `FUN_0889350C` / `FUN_0889991C(-1)`). `FUN_08892F08(S, k)` selects the sub-stage; while `S+1232 != -1` the stage draw `FUN_08892584` draws ONLY that sub-stage (`FUN_08895388 -> FUN_0886ACCC`). An extra whose burst type no slot fighter has bursts into an empty sub-stage (black). Empty virtual methods `0x08A35E60`, `0x08A3CA48`, `0x08A4F148` (`jr ra; nop`). [L]
- Damage handler (vtable `0x08AE7B50`, `+16` = owner) is also the fighter's BRV state machine and the HUD report object. `FUN_08886C88` runs `FUN_08AE090C(handler, module)` and `FUN_08AE09C4(handler, module)` per slot (break handling); state `+8`: 0 normal, 1 broken, 2 recovering; refill to base after break from `FUN_08AE10B0`; base BRV at `+28`. [L: 'Extras' BRV state machine']
- Assist appear: controller `FUN_08B031AC` ends an appear with `FUN_08837A5C`, `FUN_08836580(actor, vec)`, `FUN_08837A80`, `FUN_08B308B8`, a vtable call and `FUN_08B34ED0(actor, 2)`. `FUN_08834DF4(actor)` puts the actor into a hidden "materialize" state. [L: 'Findings for later']

## Runtime findings (from runtime/tagteam.cpp comments) [L]
* **Summon uses**: retail gives every fighter ONE summon use, actor halfword `+0x10CE` (1 at the start). The rules step `FUN_08A23DA8` takes the fighter's request (bit 0x10 of `+0x5B3`) and spends the use through `FUN_08B33914` at `0x08A24018` (`+0x10CE - 1`, `+0x10D0 = 1`), then starts the cut-in; with `+0x10CE = 0` there is no summon. `FUN_08B33914` is also the KO stock step. Gate chain: `FUN_088912D0` / `FUN_0889120C` ask `FUN_08B3390C(actor)` = the use count (`+0x10CE`). Others in the gate set: `FUN_08A235C0`, `FUN_08A23454`, `FUN_08A07504`, `FUN_08889B10`, `FUN_08ADFE20`, `FUN_08A23DA8`.
* **Summon stone set-up** at battle start: `FUN_0888C4C8` -> `FUN_08890BB8(bs + 0x754 + 40*side, side, the slot record's stone)`: entry `+20` the stone id, `+24` the resolved summon, `+8` running flag (0 = not running); parts set up by `FUN_08891B8C` / `08891C18` / `08891CA4`. Stone parameter records: `FUN_088C6CA4(id)` returns an 88-byte record; ids `0..0x0B` are AUTO stones, the rest manual (R + Circle); member's own stone at record `+0x10 + 0xC6*set + 0xBA`. Ability block: actor `+0x310`, built by `FUN_08835468` from its record copy; `FUN_088BD640` tests bit n of the words at `+8`.
* **EX cores**: `FUN_08AC27DC(mgr)` = core manager update. Player list container `*(mgr+36)`: `+4` count, `+8` array, 72-byte entries, entry `+56` = the fighter (only the two slot fighters are registered). Cores: 224-byte entries at `*(mgr+48)`, state `+16 == 2` = out. Touch test `FUN_0883EA64` against the fighter's collision object (`+1128`); a touch runs `FUN_08AC1610` (core -> state 5, effect) and `FUN_08B33384(fighter, points)` (EX points `+0x10C8`, flag `+0x12A4`; the flag lasts one frame, `FUN_08B33374` clears it). `FUN_08AC04F8` clears flag and orb counter for the registered fighters each frame.
* **EX force orbs**: `FUN_08ABF104` counts each arriving orb into the fighter's `+0x10CA` with `FUN_08B333A4`; `FUN_08B3339C` clears the counter. The EX tick converts the count with retail's table (30 EX per orb at the start). The orb manager's player list has two 72-byte entries, `+56` = the slot fighter.
* **Gauge handlers** (see damage-model.md for the tick): EX gauge handler vtable `0x08AECBA8`, 16 bytes (next, vt, owner actor, "in EX Mode" word); tick `FUN_08AEBF10(handler, module)`: gain `FUN_08AEC338` (passive gain, core points `+0x10C8` while `+0x12A4` set, orbs `+0x10CA`), add `FUN_08AEC1EC` to status `+0x18` (0..10000), EX Mode (actor `+0x5B2` bit 2) drain `FUN_08AEC000`. Assist gauge machine vtable `0x08AEED18`, 0x30 bytes, `FUN_08AED330(machine, module)`, gauge at status `+0x1C` (0..10000, two 5000 levels). Controller extras: `C+8 FUN_08AECE14`, `C+16 FUN_08AEFBBC` (BRV regen), `C+48 FUN_08ADC5C0`, `C+56 FUN_08AEBA2C`, `C+72 FUN_08AEF4B0`.
* **CPU assist call**: the AI node `FUN_08A6DD08` (HP / BRV rolls) makes the CPU's virtual pad press R+Circle / R+Square; the control function `FUN_08B3526C` sets caller `+0x5B6` bit 0x1 (kind 1) / 0x2 (kind 2) when `FUN_08B3418C` / `FUN_08B341E8` allow it (`+0x12AC` and gauge `+0x1C >= 5000 / 10000`). The AI's call condition `FUN_08A77934` (via `FUN_08A6DD08`) reads the caller's ASSIST actor (`+0x1108` -> its character's move table: is there an assist attack for the foe's air / ground state) and is false without one. (Note: ex-assist.md section on buttons says L+Circle / L+Square for the player call; the tagteam.cpp comment says R+Circle / R+Square for the CPU pad. Both are tagged [L]; not reconciled here.)
* **Assist appear**: assist controller appear `FUN_08B031AC`: `FUN_08834DF4(actor)`, display state 0x12 with actor `+900` bit 0x1000 (hides the member for the whole entrance); other appear calls `FUN_08B308B8`, `FUN_08B34ED0(a, 2)`, `FUN_08837A5C` / `FUN_08837A80`. Assist character data: voices use ids `+50000` (`FUN_08842828`). Assist costume: `FUN_088FB934(char, costume, 1)` -> `FUN_088470DC(char, costume, 1)`: costume 0 = manikin entry `P_<code>_ZAKO_A`, 1..3 = `P_<code>_<n>P_A` (missing costume falls back to 1). Object table entry: byte 6 char, byte 7 costume (`FUN_08846E18(table, charId, costume)`).
* **EX Burst presentation**:
  * Burst park: `FUN_08934054` calls every frame for fighters outside the burst `FUN_0882FAC4` (script word `+0x180`) and `FUN_08834900(actor, f12 = 0)` (virtual call on the actor's `+0x3A4` object, vtable `+48`; clears `+0x380` bit 0x02000000, taking the fighter off the ground). The park's call has return address `0x089340C4`.
  * Floor during a burst: ground query `FUN_0883B470(actor, ..)` -> `FUN_088976E4(world 0x09AEF8D8, out, pos, 0x22, 1, 0, 0)` first asks `FUN_0889740C(world)`: returns 1 ("collision off") when world byte `+260 != 1` and stage object `*(0x089D6AC8)` field `+0x4D0 != -1`. The burst sets that field, so every query answers ground -100. `FUN_08899300()` returns the world; `FUN_0880496C` puts an object on the ground (pos y = its y + 3).
  * Burst sub-stages: `FUN_08892F08(stage, idx)`: idx 1 for a burster whose burst record (`FUN_088B70C8(char)`, actor `+1444`) has byte 3 set (the villains: `org98.gmo`), 0 for the others (`org99.gmo`), 2 for the 0x20 record (Feral Chaos, `org97.gmo`). While it runs the stage draw `FUN_08892584` draws ONLY the sub-stage (stage `+320 + 304*idx`, scene at `+116`) while `S+1232 != -1` (`S = *0x089D6AC8`). The loading screen `FUN_08B177FC` loads only the sub-stages of the two slot fighters' records (from `general_archive/field/field.bin`; `FUN_088934E0(data, size, k)`); the loading-screen's return range is `0x08B177FC..0x08B18300`.
  * Burst scene: class step `FUN_08A3624C(entry)` creates the scene object (`FUN_08A3DBD0`) only while the burster's motion is younger than 120 frames (motion frame `FUN_0882FC20(actor+304, -1)` minus actor `+424`) and a virtual of the burster's class (actor `+1348`, slot `+320`) says yes. Per-character scene set-up `FUN_08A02300(mgr, desc)`, factory `FUN_08A02E88(mgr, scene index, ptr)`. Burst controller global `*0x08A405E0` (read by `FUN_08ACB208` at `0x08A40000 + 1504`); `+0x278` != 0 during a burst; draw task `FUN_08A3E268`. Particle / effect script creator `FUN_0887D868(manager, a1, script, ..)` (0 = not created).
* **Chase / wall rush**: see camera-hud.md "Chase controller".
* **Input tests used by EX / chase**: `FUN_08ACB624` reads the fighter's input tests `FUN_08B320A4` (brain pad bit 0x16) / `FUN_08B321F4` (0x1B) / `FUN_08B3214C` (0x14); each is "pressed on the fighter's OWN brain pad".
* Fighter "busy" bits: `+904 & *0x08B04B80 | +908 & *0x08B04B84` (a KO'd fighter had `+904 = 00007062`) [L].
* **Constructors / lists**: global object list head `0x089D4770`, tail `0x089D4774`, link word `+120`, unlinked by `FUN_0880ABF4` (loops forever when the object is not on the list). World actor list: head `world+12`, tail `world+16`, link `actor+0x4A0`; the retail deletion path `FUN_088417F8` unlinks a dead actor itself, the destructor does not. Fighter destructor `0x08B2EDC4` (this, flags bit 0 = free). Constructor registers the fighter in the retail pair table at `0x08BAE9FC` / `0x08BAEA08` (world object `0x08BAE9F0`). Fighter record init `0x08B01090` (a0 = buf, a1 = side; 40-byte init block).
* Fighter constructor releases the side's slot object's resource handles first: `FUN_0886CAA0` (two handles at `+288`), `FUN_0886A140` (one at `+268`): the intro / outro camera data.

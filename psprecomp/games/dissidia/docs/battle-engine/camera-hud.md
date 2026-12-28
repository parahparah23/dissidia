# Lock-on, battle camera and HUD (battle overlay)

Static reading of the Ghidra export + the names the runtime hooks carry (`runtime/camera.cpp`, `tagteam.cpp`, `tagteam_hud.cpp`).
Tags: **[C]** confirmed from code read, **[G]** guess. Addresses are the battle overlay (`0x089DD4C0+`) unless EBOOT is said.
Earlier third-party notes on the pad side of the camera (MIT, kept as written):
[../research/vcking101/battle-camera.md](../research/vcking101/battle-camera.md); `camr` tables: [../archive/event-ops/N.md](../archive/event-ops/N.md) Q2.

**Correction to actor.md [C]:** `actor+0x5AC` is a **pointer** to the fighter's **camera controller** (0x310 B object, ctor `FUN_08B3C4C8`), not a
0x600-byte "lock-on block". "Lock-on" in Dissidia is a camera *mode* (mode 1) of that controller; the actor's own `+0x2FC` "lock target" is
derived from it. One controller per fighter (assists included), slot = `actor+0x10CC`, all held by one camera manager.

## 1. Lock-on (camera controller `actor+0x5AC`)

### 1.1 Controller layout (0x310 B) [C unless noted]
| Off | Field |
|---|---|
| +0x00..0xB0 | 12 vec4: eye / look-at / up, each as current(+0), previous(+0x10), desired(+0x20), velocity(+0x30) (eye +0x00, look-at +0x40, up +0x80) |
| +0xD0 | f32 fov-ish scalar (from camr row +0x64 / bone); +0xD4 f32 from `*(0x089D4794)+0/4` (const); +0xD8..0xEC six spring coefficients (from camr row/preset) |
| +0xF0 | s32 camera speed index 0..2 (player option, set by `FUN_08B3B1B8`); +0xF4 u8 auto-follow; +0xF5 u8 (lock look-at height tweak) |
| +0xF8 | actor (owner); cleared by `FUN_08B3C760` when owner has status mask `(+0x388 & 1)` |
| +0xFC | **override look target** (actor or 0): set by `FUN_08B3B0B4`; while non-0 the L toggle does nothing and mode is forced to 1 |
| +0x100 | dt source: 0 = `*(0x089D69E0)+0x18` (frame dt), 1 = `*(0x089D5EAC)`, 2 = +0x104 (2.0). `FUN_08B3B4FC` |
| +0x108 | **current mode** 0..3; +0x10C previous; +0x110 mode to return to after 2/3; +0x114 saved mode (override logic) |
| +0x118 | u8 "forced mode-2 active" (owner flag `+0x191 & 1`); +0x119 u8 scripted camera (mode 3) running |
| +0x11C | camr row / preset index; +0x120 pad object (= `actor+0x5A0`); +0x124 u8 ?; +0x125 u8 "this is the on-screen player camera" (`FUN_08B3B310`, set at battle start from actor vtable +0x144); +0x126 u8 manual input enabled |
| +0x128 | manager slot index (side, ctor arg) ; +0x12C..0x138 four mode-object pointers |
| +0x13C | mode 0 object (free orbit), vt `0x08B3FCD8`; +0x04 distance P, +0x08 yaw |
| +0x148 | mode 1 object (**lock-on**), vt `0x08B41560`; +0x04 distance D, +0x08 auto offset, +0x0C yaw cur, +0x10 yaw target, +0x14 manual yaw delta, +0x1C **target kind** (0 foe, 1 foe's partner/assist, 2 EX core) |
| +0x168 | mode 2 object (preset camera, auto), vt `0x08B3F118`; +4 preset id |
| +0x180 | mode 3 object (scripted `motion_camera`), vt `0x08B3F1A8`; its camera-motion player at +0x1E0 (`FUN_0880FC58/FBA0`) |
| +0x300 / +0x304 | **not** targets: cached chest/aim *node* handles of owner / foe (`FUN_08B3B550`, `FUN_08835378`); refreshed when `actor+0x196 & 0x40` flips (form change) from `FUN_08B37604` |

Mode vtable (entries `{s16 adj, fn}`, fn at +4 of each 8): +0x0C enter, +0x14 exit, +0x1C update, +0x5C reset, +0x64 "wanted mode or -1",
+0x74 **get target actor**, +0x7C post-update (spring, `FUN_08B3D72C`).

**Netplay [L, 11 Dec, rollback resync dumps of two copies]:** the controller is simulation state, not view state. The walker input `FUN_08B38A0C`
rotates the step by the fighter's camera, so a controller that differs between two copies turns that fighter's walk. Both slot fighters' controllers are
stepped on every machine (one per fighter, whichever is on screen). In a plain 1v1 the two copies' controllers agree word for word except +0x124
(`00010100` on the local fighter's controller, `00010000` on the other: byte +0x125, the on-screen camera) and pointer words. After a desync
(`ROLLBACK_CORRUPT`: fighter 0 moved on one copy for 40 frames) the eye / look-at springs (+0x00..+0x4C) and the mode 0 object's yaw (+0x144) stay
different after the fighter itself has been repaired, and the walk drifts again a few frames later. The netplay check hashes the controllers in a 1v1 for
that reason (`fighterN.camctl`, netplay.cpp; 0x310 B). The WIDE hash's "lock block" (`LB_LEN` 0x600) runs past the controller into the next object.

### 1.2 Modes [C]
| Mode | Class | Enter / update | Meaning |
|---|---|---|---|
| 0 | free orbit | `FUN_08B3F2A8` / `FUN_08B3F40C` | follow owner; eye = look-at + RotY(yaw)*(0,0,P), height = row+0x28 + (P-min)^2*row+0x0C; no target (+0x74 returns 0) |
| 1 | lock-on | `FUN_08B3FE3C` / `FUN_08B40014` | frames owner and target; yaw slews toward owner->target direction, re-centres when target leaves the frustum; manual yaw offset +0x14 |
| 2 | preset camera | `FUN_08B3E404` / `FUN_08B3E6D0` | auto while `actor+0x191 & 1` (`FUN_088378D8`); camr 0x38-B preset (+4 index) |
| 3 | scripted | `FUN_08B3EB6C` / `FUN_08B3ECA8` | `motion_camera` 0x030C: model `camera_include` (`FUN_08B3AE14`) / `camera2_include` (`FUN_08B3AEB4`); EX Burst/finisher shots; ends -> `FUN_08B3AF54` returns to saved mode |
Per-frame controller step `FUN_08B3C760` (called from the manager): detach if owner invalid; drop mode 1 -> 0 if foe is null or has status `(+0x388 & 1)`; enter mode 2 while `+0x191&1`, back to saved mode after; mode `vt+0x64`; mode `vt+0x1C`; mode `vt+0x7C`. Mode transitions only through `FUN_08B3B3EC(ctl, mode, force)` (calls old exit, new enter; refuses 1->other while `+0x118` unless forced). Retail starts a fight in mode 1 if the player's camera option bit 8 is set (`FUN_08B0E200`, `0x09AFD960+4*i`).

### 1.3 Target selection and switching (retail is 1v1 + assists) [C]
* **Toggle:** the fighter controller `FUN_08B3526C` calls `FUN_08B3AFD4(ctl)` when `FUN_08B31DA4(actor)` is true. `FUN_08B31DA4`: not in states with state-obj flag 8, `+0x384 & 0x6000` clear, no effect-0x15A block (`FUN_08B34E38`), neither lock target nor foe has `+0x195 & 0x10` (untargetable), foe exists; then human = pad **released** of logical mask hi-word `2` (L, `0x08B3AC58`) and `+0x12AD == 0`; CPU = brain query `FUN_08A64244(brain,0xF)==1`.
* `FUN_08B3AFD4` (no override target `+0xFC`): in forced-mode-2 case mode 2->1, else cycle; otherwise mode 1: cycle target, when the cycle wraps to "none" go to mode 0 (release); mode 0/other -> mode 1 (lock).
* **Cycle `FUN_08B40168(mode1obj)`:** kind 0 (foe) -> kind 1 (foe's partner/assist, needs effect 0x2F on owner and `FUN_08B40994` valid: foe kind 0, partner `+0x1108` not in status mask `FUN_08837990`) -> kind 2 (EX core, needs effect 0x12E and an existing core `FUN_08B40A50` = `FUN_08AB7B7C(FUN_08ABB4B4(mgr), actor+0x80)`) -> 0 = off.
* **Target getter** mode 1 `vt+0x74 = FUN_08B40B70`: kind 0 -> actor vtable `+0x134` (get enemy = `+0x300`), 1 -> `FUN_08B40994`, 2 -> `FUN_08B40A50`. `FUN_08B3B280(ctl)` runs the current mode's getter; `FUN_08B3B1D4` returns it only for kind 6 (EX core) actors. Aim point of the camera: `FUN_08B3B748` (foe's assist if kind-0 foe has one, else `FUN_08B3B668` foe chest), `FUN_08B3B60C` owner chest, `FUN_08B3B81C` position helper (node 0 -> actor `+0x100` body centre).
* **Aim target `actor+0x2FC`:** `FUN_08B2F17C(actor)` (lock acquire; sets `+0x5B0 |= 1`): `+0x2FC = foe (+0x300)`, or the foe's partner `+0x1108` when the controller's target is an assist (kind 1) and `FUN_0883739c` (kind 0/1) holds. `FUN_08B2F22C` (release): clears `+0x5B0 bit0`, `+0x2FC = 0` unless `+0x5B2 & 0x80`. `FUN_08B306D8(actor, force)` (from `FUN_08B37604`): picks acquire/release from the camera mode (0 release, 1 acquire, 2/3 by saved `+0x110`); if `+0x380 & 8` (and `+0x5B5&2`, `+0x5B9&4` clear) it only sets `+0x5B0 |= 2` (deferred). "Lock target" = where `turn_to_target` / homing / projectile aim go (moves-and-events.md).
* **Override:** `FUN_08B3B0B4(ctl, actor)` stores `+0xFC`; non-0 -> mode 1 forced (saves mode in +0x114/+0x110), and if `actor+0x1108 != target`, effect 0x44 present -> kind 1 + `FUN_08B2F17C`. 0 -> restores saved mode. Used by retail scripts / the runtime tag-team (`LOCK_SET`).
* **Ranges/angles [C/G]:** no distance gate on locking. Camera tests only: target-out-of-frustum recentring (`FUN_08B40CDC`, nudge by `±pi/180*speed*dt`), distance clamp row +0x44..0x48, pull-in against stage geometry `FUN_08B3DE68` (ray via `FUN_0889CF04`, tested from `FUN_08B3D8C0`), look-at height `FUN_08B40644` (needs `+0xF5`, target not in `800>=+0x180>=500` attack range `FUN_08838074`).
* **Release:** L toggle past last kind; foe/owner KO (status mask bit0) -> `FUN_08B3C760` forces mode 0; `FUN_08B3B3EC` guards; battle end `FUN_08B09D88`/`FUN_08B0DF38` clears `+0x126`; 2 s hold of L -> EX core is runtime only.
* **Reticle (ring):** manager `+0x878` sub-object (init `FUN_08B41A54`, sprite 0x222 loaded by `FUN_08B41B70`, show/hide `FUN_08B41B40/41AD0`; update/projection `FUN_08B41BDC`: project foe/lock target with aspect `1.7647`, SEs `0x1870C` lock, `0x18731`). 8 pieces; vtable-driven sprite state helper `FUN_08B41790/417EC/41830/41904/41970`. Caller of `FUN_08B41BDC` is a task pointer (not found statically) [G].

### 1.4 camr tuning rows (`*(0x089D4798)`, 6 x 0x94) [C from VCKing notes]
Free: +0x00/+0x04 P min/max, +0x08 P speed, +0x0C height gain, +0x14..0x1C yaw speed (deg per dt unit, 2.0/3.0/4.5), +0x20 auto-follow step, +0x28 base height. Lock: +0x44/+0x48 D min/max (2/5 row 0), +0x4C D speed, +0x58..0x60 height/clamp terms, +0x68 frame angle, +0x6C..0x74 yaw speeds. Presets (0x38 B) at `*(0x089D479C)` (flags: 1 spring, 2 look at foe, 4 look at self, 0x20/0x40 freeze).

## 2. Battle camera (camera manager)

* **Manager** (`*(0x08B3D6B8)` = `0x09AE8C70` in runs; ctor `FUN_08B3B9C4`, init `FUN_08B3BA40` at load after `FUN_08B3C45C` registers tasks "OBJ_CAMERA_MANAGER" update `FUN_08B3C41C` -> `FUN_08B3CA24` and DrawTask `FUN_08B3C43C` -> `FUN_08B3C0D8`; priorities 32000 / 59000 / 100000 in `FUN_0888C4C8`) [C].
* **Layout** [C]: +0x00 final camera (view matrix; eye +0x40, target +0x50, up +0x60, proj/fov +0xC0 — what runtime FOV writes); +0x110 + i*0xB0 per-slot blend record (eye +0, target +0x10, up +0x20, fov +0x30, "from" values +0x40..0x70, fov-from +0x70, weights t at +0x80/+0x88/+0x90/+0x98 with rates +4 each, +0xA0 flag byte), 8 slots; +0x690 stack tmp; +0x6D0[8] controller pointers (by side); +0x6F0 8x3 floats per-fighter alpha (view-blocker fade, preset flag 0x100); +0x750 clock (`FUN_0880FB6C`, selected source `+0x870` as +0x100); +0x804 mode word (2 -> uses +0x7A0 fixed camera); +0x870 dt source, +0x874 2.0; +0x878 reticle; +0x8B8 index of the screen camera (-1 none), +0x8BC enabled (1); +0x8D0 alt camera (`+0x9E0 == 1` -> used instead); +0x990 matrix; +0x9E0 byte.
* **Per frame (`FUN_08B3CA24`)** [C]: (1) each controller `FUN_08B3C760` (modes), (2) clock, (3) for each slot advance blend weights toward 1.0 (`FUN_089A39EC` lerp eye/target, `FUN_08869520` up, fov lerp) by `rate*dt`, collect flag bytes, (4) pick the slot whose `FUN_08B3B308` (+0x125) is 1 (the on-screen camera; else alt camera / +0x7A0), (5) apply shake, `SetEye/SetTarget/SetUp/BuildLookAt` (`FUN_0885EAA8/EAC4/EAE0/E860` EBOOT), (6) store the view at +0x690; `FUN_08B3C0D8` (DrawTask) copies it into the render camera `*(0x089D5EC0)+0x720` (matrix) and `+0x760` (view).
* **Blend setters** (preset enter/exit, `FUN_08B3BD28/9C/10`, `FUN_08B3BE84` fov), `FUN_08B3BFA0` sets all four. Presets 0x38 B: blend-in/out rates for eye/target/up/fov at +0x10..+0x2C.
* **Cinematics:** hit/break/EX/finisher shots are modes 2 and 3 (camr presets via event `motion_camera`; EX Burst uses preset 5, flag 0x40 freezes the foe, flag 0x20 clear keeps the owner updating in a freeze). Other scripted cut-ins use the same tasks. No separate "break camera" object was found [G].
* **Fight over:** `bs+0x48` (`bs = *0x089D6A10`) is 3 only in the fight proper; 0..2 loading / intro, 4+ the finish, victory / defeat scene and result screens (the battle overlay stays up and the fighters keep animating, so "fighters are updating" does not tell them apart). A tag battle's mid-battle KO also reads 4 (`dissidia_tagteam_mid_finish`). Frame generation and its game frame-rate cap are on only in the fight (`fg_fight_phase`, framerate.cpp).
* **Fight held (pause, summon cut-in):** the game runs the battle scene list (`FUN_0888245C`) with filter `(2, 2)` for as long as the
  fight stands still; normal fighting uses `(1, 1)`, and an EX Burst does too (test it by its controller: `*(0x08A405E0)+632 != 0`,
  phases 1, 3, 4, then 0). A summon cut-in of 3.3 s was 200 such frames at 60 fps, with no fighter stepped [run: 2 v 2,
  `PSPRECOMP_TAGTEAM_FORCESUMMON_SLOT`]. Frame generation is off in both.
* **Distance/height/FOV [C]:** free P 3..6 m (rows 4/7, 5/8, 6/6), lock D 2..5 m (row 4: 6..10); base height 0.7 m; fov 50 deg default (runtime narrows to 21..26 for banter shots). Frame aspect constant `0x3FE1E1E2` = 1.7647 (480/272) in reticle projection.
* **Near fade:** `FUN_08B3C1E0(mgr, eye)` fades a fighter to 0.5 while the eye is within the body sphere's radius + 0.5 (table +0x6F0: alpha, target, step). In a corner the game's own camera is pushed that close; `camera.cpp` hands it the eye that is shown, so a turned or held camera metres away does not make the fighter see-through (`PSPRECOMP_CAM_NEARFADE_OLD=1` = the game's eye, `PSPRECOMP_CAM_NEARFADE_LOG=<n>` logs n calls).
* **Runtime touch points:** `camera.cpp` wraps `FUN_08B3CA24` (once per frame; mgr pointer capture) and EBOOT `FUN_0885EAA8` (rotate eye about target by stick offset), reads `FUN_08B3B280(actor+0x5AC)` for "locked", writes fov at camera object +0xC0 (`apply_fov`); frame-rate code knows the camera update runs on gameplay frames only; input path reads logical mask bits `0x02000000..0x10000000` in `FUN_08B3F7F4` (free) / `FUN_08B40290` (lock). Tag team: `LOCK_SET`, `LOCK_MODE`, `LOCK_OTHER`, `TARGET_REFRESH`.

### 2.1 What the camera hides (culling) [C, read from the recompiled code for issue #132]

Three separate tests decide what is drawn; none of them is the camera manager itself.

* **Stage objects:** task `MAP::CullingTask` = `FUN_088935CC` (registered at `0x08893C3C`, name string `0x089CA7F0`). Map object `*(0x089D6AC8)`: `+0x74` stage model, `+0x6B8` array of 80-byte box records, `+0x6BC` their count.
  It builds the planes from the render camera (`*(0x089D5EC0)+0x7E0` / `+0x720`, `FUN_0889E7A0`), then `FUN_08894B64(planes, boxes, 1, count)` tests every oriented box (centre `+0x00`, three half axes `+0x10/+0x20/+0x30`) against five planes. Record `+0x40` = 0: never seen, else tested; `+0x44` = result (1 = seen), `+0x4C` = the model's node index.
  The result goes into the node's hide bit: node table `model+0x108`, 12 bytes per node, flag word `+8`, bit `0x20000` = switched off by something else (left alone), `FUN_0886BB44(model, node, hide, children, latch)` writes the rest. Drawing only.
* **Effects:** `FUN_088A6DA0(handle, view)`, a sphere per playing effect. Out of view hides it and, for some kinds, **pauses** it, so this one changes how long an effect lives (rollback-qa.md, `fxcull`; online battles always report "in view").
* **Fighters:** `FUN_08B0FD08` puts "outside the camera" of the two slot fighters in bit 0x80 of actor `+0x5B3`. At least one event op reads it (the particle spawner, ../archive/event-ops/I.md: it does nothing while the bit is set), so it is not only drawing.

The sphere test both of the last two use is `FUN_08882CBC(planes, centre, mask, f12 = radius)`: six 16-byte planes, `mask` bit i = test plane i, 1 = in view. Its third caller is the lock-on ring (`FUN_08B41BDC`).

## 3. HUD

### 3.1 Manager object (`bs+0x7A4`, 0x1D28 B) [C]
Allocated by the loader `FUN_0888C4C8` (`FUN_089DD67C(0x1D28)`, ctor `FUN_089DD4D0`, stored `bs+0x7A4`), initialised `FUN_089DD6B4(hud, sceneList, res=*(0x08B23058))` (res = battle HUD resource set, filled by `FUN_08B21AB8`), destroyed `FUN_089DD534` from `FUN_08888CEC` (battle end).
| Off | Sub-module | ctor / update / init |
|---|---|---|
| +0x00 | u8 ready; +4 update task ("Update", prio 0xD297 -> `FUN_089DDE7C` -> `FUN_089DD7A8`); +8 second task; +0x0C..0x0E visibility flags for 3 layers (`FUN_089DD954` show / `FUN_089DD8EC` hide -> `FUN_089DDECC`); +0x0F combined | |
| +0x10 | HUD display-mode (option 0xB: 0,1,2; `FUN_089DDA98` -> `FUN_089E8EE8`) | `089E8E70` |
| +0x18 | 2 x 0xD8 per-side "ability / form / command" widgets (visible for modes 4,5 of `*(0x08A405E0)+0x278`; +0x1BC/0x1B9 flags) [G] | ctor `089E3208`, update `089E3414`, init `089E3358` |
| +0x1DC | **status panel block**: +4 popup/number pool `FUN_089DDFC8` (3 x 0x54 BRV numbers at +0x24, 14 x 0x54 notice/popup slots at +0x190, list head +0x630, ctor `089DDFC8`, update `089DE360`); +0x650 + side*0xDC **status panel** (ctor `089E5218`, init `089E538C`, free `089E5314`, update `089E5598` -> `089E56EC/57C4/5988`); +0x808 + side*0x28 portrait/face (`089E91D0`); +0x858 `089E6FBC` | ctor `089E79A8`, update `089E7D60`, init `089E7B9C`, draw `089E7F2C` |
| +0xA44 | 2 x 0x20 per-side 3-state widgets (`089E752C` -> `089E75BC/7628/77B8` + `089E77DC`) | ctor `089E7130`, init `089E7258` |
| +0xA8C | 3-part group: +8 (2 x 0x1C + 2 x 0x68 `089E1FD0`, `089E2BB4`, `089E2418`), +0x124 `089EA064` (`089EA448/A450`) [G: assist/command tray] | ctor `089E68E0`, update `089E6A74`, init `089E69F8`, draw `089E6B4C` |
| +0x1C6C | 4 x 0x1C slots showing an effect per fighter by AI state (`089E132C`, uses brain `FUN_08A642BC/08A7EC58`; looks like the CPU tactic icon [G]) + `+0x88` stub | ctor `089E06A8`, update `089E0904`, init `089E082C` (layout 0x15) |
| +0x1D04 | **battle timer**: +8 mode (0 stop, 1 count), +0xC value, +0x10 phase 0..3, +0x14 acc, +0x1A/+0x1B freeze, +0x1C stamp (system clock `*(0x089D69F8)+0x5C`) | ctor `089ECF40`, update `089ED0B8`, init `089ED064` (layout 0x1F), draw `089ED3A0`; EBOOT API `0888A1D4/A224/A274` |
The manager update (`FUN_089DD7A8`) just runs the six sub-update functions (`089E3414`, `089E7D60`, `089E7318`, `089E6A74`, `089E0904`, `089ED0B8`). Draw callback `FUN_089DD80C` (registered by `FUN_08B21AB8` via `FUN_088D107C` on the 2D layer) runs `089DD854` -> `089E7F2C`, `089E6B4C`, `089ED3A0`. Only runs while `bs+0x7A4 != 0` [C].

### 3.2 Data source: the HUD is a passive reader [C]
`FUN_089E95B0(side)` = `*(bs+0x38+4*side)` (the slot fighter), `FUN_089E95E0/968C/98F0` (is player via `FUN_08842164`, is form-less / chr id 0x17 = Cecil [G]). Per frame the panels read the actor's status block (`actor+0x52C`): HP left `+0xC - +8` (`089E96DC`), HP max `+0xC` (`089E973C`), BRV `s16 +0x14` (`089E978C`), EX `+0x18 float * 100 / 10000` (`089E97FC`), digit extractor `089E9858` (blank / leading zero logic), BRV-vs-foe-HP comparison for the number colour/"can break" state (`089E9964/99C0/9A4C/9AA8` via `FUN_08842F1C/F28`, actor vtable +0x19C); `FUN_089E9B18` "show enemy panel" predicate. Assist gauge `+0x1C` (>= 5000 call), see damage-model.md; the EX / assist / BRV *producers* are in the battle controller `FUN_08886C88` modules, not in the HUD.
* **BRV number** (0x54 B, init `FUN_089DF6D8(num, side, res, P+0x10, value)`, update `089DF808` = `089E0110` roll toward target, `089E02DC`, `089E033C`; show/hide state per digit `089DFD68`); 3 of them in the pool (sides 0,1 and the extra side 2). Layout positions via `FUN_088DA0A8` (anchor) / `FUN_088D9B84` (matrix).
* **Change events:** `FUN_08AE3B54(dt, channel, a, b, c)` / `FUN_08AE3710` add to a per-channel accumulator `0x09B6C160 + ch*16` (3 ints + dt, mask `0x08AE7CA4`), channel = `0x08AE7B90[side*8 + type]` (7 - x in runtime): the HUD trail/flash for BRV/HP changes [G].
* **ASSIST banner / notices:** `FUN_0888A154(side, arg)` -> `089DDB8C` -> `089E7E74` -> panel `089E5644`; the 14-slot pool `089DE910/94C` (+`089E839C` binds a sprite) shows banners and popups. Floating damage numbers in the retail game are the pool entries; runtime HP damage popups are its own overlay (`tagteam_hud.cpp`) [G].
* **Portraits:** `FUN_08B21588(hud, rec, kind, variant)` loads `menu/JP/battle/chara_image/*.gim`, kept at `hud+420+4*side`.

### 3.3 Who calls what [C]
Game code -> EBOOT wrappers `0x08889F28..0x0888A274` (all test `bs+0x7A4` then forward): show/hide `0888A004/A064`, reset `0888A0C4/A0FC`, panel pulse `0888A19C`, banner `0888A154`, timer start/stop/freeze `0888A1D4/A224/A274`, number ops `08889F28/F70/FB8` -> pool `089DDC54/DC10/DC98`. HP/BRV/EX/assist values never pass through the HUD.

## Open
Names of sub-modules +0x18 / +0xA44 / +0xA8C (resource ids not decoded); `FUN_08B41BDC` caller; camr row fields 0x58..0x68; meaning of effects 0x2F / 0x12E / 0x44 and statuses `0x08B3D6B0` / `0x089C7FC0`; the retail break/finisher camera is not separated from preset cameras; `bs+0x7A4` second (static) HUD instance at `0x09AE7070`.

## Runtime findings (from tag-team.md)

Retail facts collected from runtime notes. Tags: [L] = from the repo doc named; [C] = checked in the Ghidra decompile.

- HUD form selector: one UI node per side at `ui + 1704 + 220*side` (made by `FUN_089E7B9C` from hud+420/+428), vtable `0x089E51E0` at node+40. Each frame `FUN_089E4EE0` asks `FUN_089E4E34` for the form index (side actor byte `+0xD60` == 1 -> 1 else 0; -1 no actor); on change it frees draw handle (node+8) and rebuilds with `FUN_088DAA40` from the sprite at node+24 (form 0) / node+28 (form 1). Set-up loop `FUN_08B22490` builds the second sprite (`<name>_2.gim`) only when the side's STARTING character is char id 7. [L: TODO list]
- HUD getters `0x089E95B0..0x089E9EF4(side)`; `FUN_089E9A4C` flips a flag to 1. `status+0x1C` is not bravery. [L: 'Spike results']
- HUD panel update: per-hit amounts go to a table at `0x09B6C160 + 16*ch` with a dirty bit; `FUN_089DEDB0(hud)` applies it to the panel groups (hud+36 / +120 / +204) through `FUN_089DE6EC(hud, ch, a2, a3, sign)`. `FUN_089DFCA4(group)` = panel hit animation (shake/break). The break presentation waits on `FUN_089DEDB0`. Slot-attacker-only functions: `FUN_08AE3710/3B54` (HUD channels), `089DE6EC...`. [L]
- Camera managers: `mgr+0x6360` holds `[CPU, human]`; global `0x08B63310` struct; four camera resource objects `0x08C0072C / 0x08C00868 / 0x08C009A4 / 0x08C00AE0`. The fighter constructor resets the side's slot object (`0x08C0072C` side 0, `0x08C009A4` side 1): resource handles `+0x00/+0x0C`=0, ids `+0xE8/+0xEC`=-1, name at `+0x110`. Chase camera animations load through `FUN_08B3AEB4 -> FUN_08B3F034(lb+384) -> FUN_0880FD34(lb+480, id)` (ids 2100/2110 anchor). Lock block `+0x278` = camera resource object the block plays from. [L]
- HUD number groups: `FUN_089DEDB0(hud)` applies dirty channels (bit set by `FUN_08AE3B54`, dirty word `0x08AE7CA4`, cleared by `FUN_08AE3BC8` at its end) to three 84-byte number groups at hud+36, +120, +204 (stage pool). Side -> group map is fixed by the steal-channel word (`0x08AE7B90 + 32*side + 8`). Group `+4` target value, `+8` the number LAST DRAWN (`FUN_089E0110`: when `+4 != +8` or lethal state `+0x18` changed it stores `+4` into `+8` and redraws digits with `FUN_089DFF50`). Animation list `FUN_089DE6EC -> FUN_089DE7FC -> FUN_089E839C`; "add" node `FUN_089E8CA8 -> FUN_089DF854(group, amount)` adds to `+4`. Kind-6 report: `FUN_08AE090C(handler, module)` reports `status BRV - handler+28` every frame as channel 12 = `FUN_089DE6EC(hud, 12, 0, hud+36, +1)`; writer ring `08AE3B54 <- 08AE3710 <- 08AE090C <- 08B3337C`. [L]
- Sprite manager `*(0x089D7830)` heap "MENU MANAGER" `0x099BA640` (0x63C00 bytes, made by `FUN_088CE9F8`). Battle heap name 'FIELD::MEMORY' = `0x08C15F80`. [L]
- Break display (retail, HUD): the steady break state is driven from the fighter's damage handler (vtable `0x08AE7B50`, state word `+8`, state entry table `0x08AE7CE4`: 0 `08AE1300`, 3 `08AE1624`, 4 `08AE163C`; state 3 update `08AE1040`, state 4 update = BRV refill `08AE10B0`) straight to the HUD by the owner's side, not via report channels. `FUN_08889FB8(side, kind, on)` -> `FUN_089DDC98` -> `FUN_089DE660(hud, side, kind, on)` -> `FUN_089DFD68(group hud+36+84*side, kind, on)`: kind 0 = steady break mode (group byte `+35`, element `+48`: number fades, "BREAK" over it; set by `08AE1040`, cleared by `08AE10B0 / 08AE1300 / 08AE16AC / 08AE3E34`); kind 1 = per-frame "BRV >= HP" from `089F249C / 089F602C / 089F83AC`. `FUN_08889F70(side, 0)` -> `089DDC10` -> `089DE568` -> `089DFB68(group, 0)` clears group flag byte `+28`; `FUN_08889F28(side, 0)` similar. The "BREAK" word: handler break sub-object (`handler+680`) holds the UI element at `+72`; `FUN_08ADFC84(sub)` plays its show animation on entering state 4, `FUN_08ADFCC4(sub)` hides it (and stops the effect at `sub+88`). Break shards: `FUN_08AEAF84` params + `FUN_08AEB044`; `088D9F5C` element anim. [L: 'Panel break']
- Panel animation `FUN_089DE6EC(hud, type, hud+204, group, 1)` is started by `FUN_089DEDB0` for the report mask (`*0x08AE7CA4`, set by `FUN_08AE3B54`); types 2 / 3 play the break burst ("BREAK" shards) with the "Bravery Break!" banner. [L]
- Damage number pulse: `FUN_089DD8E4(hud mgr = hud+24)` and `FUN_089E358C(hud+24, side, damage, ...)` (only caller ra `08AEFFC8`, `089DD8E4` ra `08AEFFB0`, `a2 = 0x0BB8` = 3000) start the number pulse (`089E3B60`); `a1` = the VICTIM's side. [L]
- Accessory icon strip (init `FUN_089E1EC0`): per side a block at `obj + 68 + 104*side` (`+0` active, `+4 + 8*i` = {icon type, fade float} for 10 slots, `+92` side, `+96` flag), filled by `FUN_089E2304(block, side, flag)`; source: `FUN_089E95B0(side)` returns the fighter: record copy `actor+0x30C`, the 10 accessory ids. [L]
- Entrant intro line: `FUN_08B0D7F4` loads into sound pool `FUN_088A3E9C` (two slots at `0x09B4D418`); `FUN_08B0D9B0` stops; `FUN_08B0D8D8` frees. [L]

## Runtime findings (from runtime/tagteam.cpp, camera.cpp, framerate.cpp comments) [L]
### HUD panels
* HUD root panel block `P = root + 0x1DC`; native panels at `P + 0x650 + side*0xDC` (0xDC bytes); resources `P+0x648`, HP bar resource `P+0x64C`. Panel: ctor `FUN_089E5218`, init `FUN_089E538C` (11 args, last three on the stack), release `089E5314`, per-frame updates `089E56EC` / `089E57C4` / `089E5988`, text `089E5660`. Panel `+0xD0` root sprite, `+0x84` assist gauge (sprites `+0x10..+0x38`).
* BRV number (0x54 bytes): init `FUN_089DF6D8(num, side, res, P+0x10, value)`, update `089DF808`, release `089DF628`; value `+4`, sprites `+0x2C..+0x40`. Sprite: `+0x10/+0x14` position, `+0x18/+0x1C` scale, `+0x2B` alpha; `FUN_088D9B84(sprite, matrix)` places it; `FUN_088DA0A8` lays a child out from its parent's anchor.
* The panel asks `FUN_089E95B0(side)` for its fighter (accessors `0x089E95E0..0x089E9EF4`, a0 = side). Displayed opponent BRV in a Party A battle sits at `0x08F1135C` [L: tagteam.cpp PANELLOG].
* **Accessory icon rows**: module init `FUN_089E1EC0` -> per side `FUN_089E2304(block, side, flag)` reads the accessory ids of the fighter `FUN_089E95B0(side)` returns (record copy `actor+0x30C`; set at `+16 + 0xC6*set + 162`, 10 halfwords), maps each via `FUN_088B29D8`, stores the icon type at `block + 4 + 8*i` (`+92` side, `+96` flag; blocks at `obj + 68 + 104*side`). Per-frame `FUN_089E2418` (from module update `FUN_089E1FD0(obj)`) fades slot i by bit i of the word at `FUN_08835778(fighter) + 1512`.
* **Second-form portrait** (Cecil, char id 7; `FUN_088B70C8(char)` byte 0 == 7 is the test): HUD set-up `FUN_08B22490` makes the `<name>_2.gim` sprite only for the character the side STARTS with; both sprites at `hud+420 / +428`. Per-side selector node = `ui + 1704 + 220*side`, vtable `0x089E51E0` at `+40`, made by `FUN_089E7B9C`. Each frame `FUN_089E4EE0` asks `FUN_089E4E34` for the form index (actor byte `+0xD60 == 1` -> 1); on change it frees the node's draw handle (`+8`) and remakes it from the sprite at `node+24` (form 0) or `node+28` (form 1).
* HUD wrappers `FUN_08889F70` / `FUN_08889FB8` (break flags, see damage-model.md "Runtime findings").

### Target ring (runtime/lock_ring.cpp)
- `FUN_08B41BDC(crosshair, fighter)` works out where the crosshair goes: `+0x2C` a place in the world, shown when bytes `+0` and `+1` and word `+0x3C` are set. `FUN_088D16F4(manager, sheets)` draws the HUD.
- Settings > Display > Target Ring (`lock_ring`, `PSPRECOMP_LOCK_RING`, on by default, works live): a ring of our own at that place, blended with the scene (with frame generation drawn before the HUD split, so it is in the scene layer and moves with the fighters), and the crosshair's two textures (content ids in `lock_ring.cpp`) are not drawn. Target off the screen, or Off: the game's own crosshair and pointer. In a tall window (a phone upright) it goes through the same map as the 3D (`draw_tall_y`; `PSPRECOMP_LOCK_RING_TALL_OLD=1` = stretched and too high, as before; check `sp_lock_ring`, log `PSPRECOMP_LOCK_RING_LOG=1`).
- Look (25 Dec, after Dissidia NT): six thin pale blue-white arcs with a cyan glow and a dark edge (`ring_look`).
- It needs the content ids of textures (`ge_texture_want_ids`); framerate.cpp turned them off with Spread HUD off, and then the crosshair would stay next to the ring.
- It reads guest memory only, skips re-simulation, and is no rollback state.

### Camera
* Lock block (per fighter, made by `FUN_08B3BC34(camera manager, slot, ..)` -> `FUN_08B3C4C8` takes a byte of the character's data; camera set-up `FUN_08B3FDE0`). A block already in the manager's slot table (`mgr + 0x6D0 + 4*slot`) is DESTROYED and freed first: `FUN_08B3BCF4` -> `FUN_08B3AD98(old, 3)` (camera model released), `FUN_08B3B934` frees it.
* Lock block camera players: `+0x180` `FUN_08B3F034`, `+0x1E0` `FUN_0880FD34`, up to `+0x2C0`; set up only at battle setup for the slot blocks. Lock block `+281` = chase-camera flag.
* Camera manager `mgr + 0x6360` = fighter list `[CPU, human]`; the same pair is at `0x089D4890` and `0x08B63310`.
* Camera render path [L: camera.cpp]: the main update `FUN_08B3CA24` builds eye / target / up on its own stack (`sp+0xA0` eye, `sp+0xB0` target, `sp+0x30` up) and calls SetEye / SetTarget / SetUp / BuildLookAt (`FUN_0885EAA8` / `EAC4` / `EAE0` / `E860`), adds a shake offset, repeats, then copies to the render camera `FUN_088A5F1C` and (by `FUN_08B3C0D8`) to the global camera `[0x089D5EC0] + 0x720`. The manager's matrix / eye / target are read only inside `FUN_08B3CA24` and its copy-outs. The global copy is read by render-matrix builders (`FUN_08866BA8` ..) and two battle readers (`FUN_08B53C20` eye, `FUN_08ABBC48` matrix; not identified).
* Camera mode 2 (`FUN_08B3B4FC`, camera `+0x100 == 2`) uses `camera+0x104`, a constant 2.0 from its constructor [L: framerate.cpp].
* World-map free camera `FUN_08B3F7F4` (a0 = yaw block, yaw at `+8`; a1 = camera, owner at `+248`): turns its yaw toward the walker's facing (owner `+0x90`, through atan2 `FUN_089A457C`) by up to the row's cap (0.05 rad) per frame, no dead zone [L: input.cpp].
* Kill camera (finish state 2): see referee.md "Finish machine".

### Chase (wall rush) controller
* State machine `FUN_08AB58A4`; it checks the chaser's script (`FUN_08AB518C`: script 800..816) in some states and the opponent hardly at all (retail has two fighters only). Start `FUN_08AB6348` sets actor `+1457` bit 0x80 on both fighters.
* End: `FUN_08AB54E4(ctl)` stops the camera resource `ctl+16` and calls `FUN_08AB564C` = give both fighters' lock blocks back with `FUN_08B3AF54` (block `+281` chase-camera flag off, camera player stopped, lock mode back to the saved `+272`, flags `+900` 0x2000 / 0x4000 off); `ctl+0 = 0`. `FUN_08AB564C` also clears, for `ctl+28 / +32`: actor `+1457` bit 0x80, `+900` bit 0x8000, `+1336`, and speed factor (actor `+0x1250`, put back to 1.0 by `FUN_08B34CB0(actor, 0, 1.0f)`).

#### Every user of the controller (issue #227; decompile and generated code agree)
Static object `09AEEFB0`, 0x24 bytes (another object starts at `09AEEFD4`). Every method takes it in a0; only the callers below read the pointer `0x08AB6738`.

| Offset | Meaning |
|---|---|
| +0 | state: 0 idle, 1 start, 2 dash (slow motion 0.05 once the attacker's script is 800..816), 4 / 5 attack and dodge prompt (0.133), 6 hit plays out, 7 / 8 ending. A chase started before the fight runs (battle phase below 3) stays in state 1 until it does |
| +4 / +8 | reversal count (over 4 ends the chase) / byte: the opponent was blown away |
| +0xC / +0x10 | prompt effect handle / prompt UI handle: made for the LOCAL player only, so they differ per copy online |
| +0x14 / +0x18 | timers: by the global step `089D5EAC` / by the frame timer `*(089D69E0)+0x18` |
| +0x1C / +0x20 | attacker / opponent |

| Reader of the pointer | Use |
|---|---|
| `FUN_08AB55E8`, `FUN_0888C4C8` / `FUN_0888DFA4` | clear at task creation and set-up (`08AB54C0`) / clear the pair at teardown (`08AB54D8`); the shutdown code writes 0 to the pointer |
| `FUN_08AB5534` | the per-frame task -> update `FUN_08AB58A4` |
| `FUN_08B3526C` (two sites) | starts a chase -> `FUN_08AB6348(ctl, attacker, opponent, reversal)`; the update itself calls it for a reversal |
| `FUN_0888B21C` (two sites), `FUN_08A3EB70` | phase change / EX Burst start -> end `FUN_08AB54E4` |
| `FUN_08A7F154`, `FUN_08AA141C` (CPU AI), `FUN_08B02784` (assist call), `FUN_08B3362C` (assist-chase window), `FUN_08B5CFA8` (stage effect) | "does a chase run?" (`08AB5558`) |
| `FUN_08B3A5BC` | calls `08AB5564`, a pure script test (800..816) that ignores the controller |

Global state every chase uses, with what our build does so that several can run (tagteam.cpp "Several chases at once"):
* **Slow-motion channel 1** of the manager `*(0x08A62280)`: set by `FUN_08A62020`, cleared by `FUN_08A620B0`. The last writer wins and either chase's end clears it for both. The product of the channels reaches `089D5EAC` a frame late. Ours: each chase's own rate is kept in our block, the channel holds the slowest, and each chaser's step is scaled from that to its own chase's.
* **Effect step** `*(0x089D6D80)+0x128`: 2.0 at the start, -1 at the end. Ours: stays 2.0 until the last chase ends.
* **Prompt tests** `FUN_08AB5264` / `FUN_08AB5330`: they look at the local player (`FUN_08842164`) and run even while the controller is idle, so every controller would show the prompt and play its sound (0x186EF). Ours: only the controller of the local person's chase asks them.
* **Break records**: the update waits while `FUN_08ADFDDC` reports a break on either fighter's SIDE, so one break can hold several chases (as retail holds its one).
* **Camera foe word** `camera manager + 0x8B4` (last start wins). The chase shot itself lives in each fighter's own lock block.

Per fighter, so safe with several chases: actor `+0x5B1` bit 0x80 (not only a chase: `FUN_08A3EB70`, the EX Burst start, ends the chase and then sets the same bit on the burst's two fighters), `+900`, `+0x538`, clock factor `+0x1250`, lock block mode and `+281`.

Our controllers: guest block `0x0B810000` (`TAGTEAM_CHASE2`), controllers 1 and 2 at +0 / +0x40 (retail's layout), the three rates at +0x80, the rates the current global step was made from at +0x90. Cleared and ended by the same calls that clear and end retail's.

### Pad / stick (EBOOT) [L: input.cpp]
| Address | Fact |
|---|---|
| `FUN_08872138(a0 = stick vector, a1 = {lx, ly} floats 0..255)` | Stick processor, called by the pad poll `FUN_08871E24` each frame. Per axis `v = a1[i] - 127.5 - deadzone (pad+0x258, default 100.0)`, clamp at 0 (sets the virtual D-pad bit), `/ (127.5 - dz)`; then normalises the 2-vector: result `(dir.x, dir.y, 0, min(|v|, 1))`. The 78% per-axis dead zone leaves 8 directions on a square gate, 4 on a circular one. Pad object at `0x08C15B90` (stick vector `+0x20` = `0x08C15BB0`) in recomp runs; pad manager `*0x089D6008`, 96-byte slots (`SceCtrlData` at `+64`). |
| `FUN_08B38A0C(out, walker, pad, camera)` | Walker input (world map via `FUN_08B36D2C`, and the player's fighter in battle): four logical walk bits -> camera-space step at `sp+0x40` (x or z = +-1, or y with walker `+0x5B1` bit 0x20), rotated by the inverted camera matrix (`FUN_0885EA88` .. `FUN_089A3F40`) or copied (`FUN_089A3BC8`, walker `+0x5B1` bit 0x40), then normalised. So walks are 8-way whatever the stick says. |
| `FUN_08871BD0` | Pad auto-repeat; counts down by max(step, 2.0). Reload: pad manager `+0x25C` delay 30, `+0x260` interval 4. |
| `FUN_0890CE58` (NET_PACK) | Packs the local pad into the 16-bit input word (stick survives only as 4 virtual D-pad bits). `FUN_0890D090` unpack every player's word into the pad slots (stick = 0x00 / 0x80 / 0xFF per axis) and run the stick processor on each slot. `FUN_0890D664` = net object reads the local pad. `FUN_0890CD90` = the check value sent every tenth frame. |

## UI manager: who draws which sprite (VR, 23 Dec 2026) [C]
The menus' sheets: [menu-sheets.md](menu-sheets.md).
* `FUN_088D16F4(mgr = *0x089D7830, list)` draws every sheet: +0x00 first node (next +0x3C), +0x0C definition, +0x10 texture, +0x14 flags, +0x1C / +0x20 callback and argument when it has no texture (`FUN_088DB318`), +0x24 next sheet. `FUN_088D0700(mgr, group, layout, texture set)` makes one.
* Per sheet it calls `FUN_088DBE64(time, sheet, ..)` for each node (fills the array at mgr+0x10, count +0x14, 0x50 bytes each: +0 pointer to the sprite index byte, +8 node), then draws the quads in that order with `FUN_089A05F0(4, 0x80011E, 4, quads, 0, vertices)`; quads of an entry = `*(def[1] + 8 * index)`. One call can hold several nodes.
* A node: +0x10 / +0x14 position, +0x18 / +0x1C scale, +0x2B alpha. The HUD object (`bs+0x7A4`) points to its nodes, so a node's owner is the struct with the pointer: +0x18 + 0xD8 * side HP damage taken by that side ("HIT!", digits; fixed places, row 79, column 102 / 378), +0x200 + 0x54 * k Bravery left / right / stage, +0x36C 14 popups, +0x82C + 0xDC * side status panel, +0x9E4 + 0x28 * side portrait, +0xA8C.. booster, accessories, message lines.
* Not reachable that way, by layout id: 0x200 BREAK label, 0x204 Bravery orbs, 0x220 message text, 0x222 target ring and off-screen pointer, 0x21A attack name box, 0x246 / 0x248 a burst's prompt line and gauge.
* Drawn by the HUD's own code (`FUN_089DD80C`): HP digits `FUN_089E5CAC` (side +0xC), accessory row `FUN_089E2630` (side +0x5C), booster number `FUN_089E2CC4` (side +0x10), timer `FUN_089ED3A0`. `FUN_089E95E0(side)`: 0 = shown left, 1 = right.

## HUD textures by content id (VR, 23 Dec 2026) [C]
The runtime's texture content ids tell the fight's 2D draws apart (named in `runtime/framerate.cpp`, used by the VR HUD):
target ring `53F4A5375C72ED7D` and `B92A42C70CD0F644`; HP damage digits `9D3B9E83403A7369`; Bravery damage digits `00D0D604541AB9EF`;
status panel atlas `C3761F427B671E53`.

## Lock-on crosshair and attack direction (VR, 23 Dec 2026) [C]
* `FUN_08B41BDC(crosshair, actor)` (battle overlay, every tick) works out where the crosshair goes: `+0` and `+1` bytes both set = shown, `+0x2C..+0x34` the lock point in the world (a bone of the target, EX core or assist), `+0x3C` the target (0: none). The VR ring stands there (`vr_hud.cpp` `lock_hook`). Sheet layout 0x222 is the game's own picture of it.
* `FUN_08849B50(ctx, actor, target, class)` works out the direction bits of a move request (`ctx+0x78`). It compares the actor's stick direction in the world (`+0x550`, the stick turned by the game's camera; length 0: bit 0x1 and nothing else) with the direction to the target: 0x2 under 80 degrees, 0x4 over 100, 0x8 / 0x10 between (the two sides), 0x80 under 90, 0x100 over. Then the pair the attacks use, 0x20 (towards) / 0x40 (away): for a human (`FUN_08B2F3B0` or `FUN_08B2F408`: controller kind 0, 2, 3, 4, 5) a copy of 0x80 / 0x100, for a CPU its virtual UP / DOWN (`FUN_08B32AC4` / `FUN_08B32B6C`). So right after the fighters pass each other, before the camera has swung round, up is "away". Whoever turns the view must keep that in mind (`input.cpp` `turn_own_stick`, `psp_vr::attack_stick`).

* No target (`actor+0x2FC` = 0, lock off) = the neutral move whatever the stick says. Setting the camera's lock mode (`FUN_08B3B3EC`) does not give the target back: the fighter step calls `FUN_08B306D8(actor, 0)` after the L toggle, and whoever locks on his own must too (`lockhold.cpp` `lock_to`, 28 Dec; during a move it is put off to the move's end by `+0x5B0` bit 1).

## Floating Bravery numbers (VR, 24 Dec 2026) [C]
* `FUN_08858CB8(list = *0x089D4DC8 + 400, victim, amount, kind)` asks for one number; kind bit 0 = critical, bit 1 = HP regained. It names the fighter, so it is right with any number of fighters. Callers: `FUN_08AE6D2C` (a Bravery hit), `FUN_08AE19CC` (Bravery lost to the stage pool), `FUN_08AEFDE0`, `FUN_08B33938` and the heal `FUN_08842D18` (HP regained).
* The list: 10 entries of 0x50 from `+0x10`, first `+0x330`, count `+0x334`. Update `FUN_08858758` / `FUN_08858AE0`, draw `FUN_0885883C`. Place: the victim's `+0x100` (the middle of the body).
* Colours: white on a foe, red (255, 50, 50) on a human player, green (63, 223, 127) for HP regained. None is shown when the victim is off the game's screen.
* `vr_hud.cpp` `number_hook` takes the request, also in a rollback's re-simulation, where a number asked for before is kept and one not asked for again is dropped.

## Summon picture and effects [C, seen in the simulator]

* The creature, its wash and its name are UI sheets with layout ids `0x7200..0x72FF` (`FUN_088D0700` argument 3); no HUD struct owns their nodes.
* Its flash (layout `0x23E`), the band behind its name (`0x20E`) and the darkening (`0x208`) are ordinary sheets that an EX Burst uses too.
* The fire and light: `FUN_08AFC870` starts an effect of the group `s_menu_%s_effe`. Per side a struct at `0x09B6C288 + 0x10 * side`: `+0x0` group, `+0xC` the effect instance (0 = none; `+0xDC` bit `0x100` set). The game places it about 4 m before its own camera.
* The pointer `+0xC` is left behind when the effect ends, and the game gives the same instance to the next attack. It is the summon's only while the instance's `+0xC8` (its group) equals the slot's `+0x0` (`vr_hud.cpp` `summon_fx`).
* Effect instance -> drawn parts: the instance's `+0xCC` is a handle of 0x50 bytes (`FUN_088A4D7C`); each FEP part has the same handle at `+0x1A0` (with the callback `FUN_088A4EE8` at `+0x19C`). All pieces are drawn by `FUN_0894A960` / `FUN_08949E2C` (writer, part, piece, pass); `FUN_0894A93C` / `FUN_08949E08` only call them. The instance's `+0x1FC` list holds sounds and other timeline objects, not parts.

## Scenes the game films (VR, 23 Dec 2026) [C]
* `*0x089D6A10 + 72` (battle phase) is 3 only in the fight itself; the lines before it, the final hit and the result have other values, and the game's own camera cuts between shots.
* A weapon that is not in the hand stays attached to the fighter but is put into the floor (fighter `+0x3C0` = the floor's height): before a fight Lightning's gunblade stands upright in it, only its tip above; after a win it is folded and half in it. The same with VR off, where no shot shows it.
* In an EX Burst the fighters' own positions (`+0x80`) are about 100 m above the place where they are drawn.
* The black at the start of an EX Burst is a pane right before the game's camera that breaks and shows the room behind it (task `GLASS_CRACK__Draw`, `FUN_0888815C` -> `FUN_08ACE908(*0x08ACEE24)`; `+8` = active, and its first draw stores the camera in it, so it must run). The flat game looks the same. Views 1 and 2 leave its draws out (`kBurstVeil`).
* HP hits and the final hit lay a copy of the last picture (texture `0x04178000`, 256 texels wide) over all 480 columns with a repeating texture (u 0 to 1.875). Our copy is 480 wide and does not repeat, so in the flat game the part right of column 256 is darker, with a straight edge. Not fixed; a headset leaves that draw out.
* Test script: `<ms> mark summon <stone>` starts the player's summon, `<ms> mark summon <stone> cpu` the opponent's (`runtime/framerate.cpp`). The game refuses most stone ids.

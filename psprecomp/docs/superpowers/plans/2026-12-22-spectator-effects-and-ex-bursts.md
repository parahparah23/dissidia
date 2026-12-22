# Spectator Attack Effects and EX Bursts Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** On https://dissidia.schindlershadow.com/watch, attacks and projectiles look like the game's own, and EX Bursts use the game's camera shots, backdrop and effects, so a viewer can tell what is going on.

**Architecture:** The stream already says which projectile (`type` = magi record id) flies where, and which script and motion time every fighter is at. The viewer's own disc holds the matching effects, timelines, burst camera and burst backdrops. We port Move Studio's effect renderer (`studio/fx.js`) into the web app and drive it from the stream. Viewers without a disc get readable shapes from a small generated style table and a better stand-in burst camera. Web app only: no change to the game, the server or the protocol, so **stored matches improve too**.

**Tech Stack:** JavaScript modules, three.js 0.170, Vite, playwright-core tests (all already in `spectator/web`).

**Spec:** the user's request of 22 Dec 2026: "I want attack effect to show correctly as they do ingame on the spectator site. they dont have to be 100% accurate but the player needs to know whats going on. stuff like projectiles are just lights currently" and, after that, "ex bursts to be more closer to how they are in game, right now we have the animations but the camera angle and effects are not right." Decompiling is allowed, by a Sonnet 5.6 subagent (`sonnet-latest`).

## What was measured (22 Dec, real disc + 22 saved replays)

| Fact | Result |
|---|---|
| Projectiles in the replays | 3,665: **75 % resolve to a real effect** on the disc, 21 % are records with no visual, 4 % have no record found |
| Records with no visual | Hit-only volumes. The site draws a light for each today: false clutter |
| Ownerless `type 65535` bullets | Last ticks of a bullet already identified under the same id (8,608 of 8,634 samples). Handle in the viewer; no game fix needed |
| Burst camera | All 31 characters on the disc have authored tracks (`camera_include` / `camera2_include`, Z scale = FOV). Aerith (33), the 32nd on the site, is not on the retail disc |
| Camera check | Lightning's burst in `rec_s20.json` (tick 3494): the camera points 4-12° off her in all but one sampled frame, FOV 6-50° |
| Which bone, when | Timeline event `0x030C {preset, bone, _}`. Presets 4, 5 and 8 = hard cut. Scripts without the event use the normal camera: Zidane, Tifa and Prishe prompt stages, Shantotto 8101, Cloud of Darkness 8101, Emperor 8103, and 8600 for all |
| Burst place | Own space at the origin; the game draws ONLY a backdrop: `general_archive/field/field.bin` -> `org98.gmo` (Emperor 4, Jecht 20), `org97.gmo` (Feral Chaos 32), `org99.gmo` (everyone else). All three parse with our GMO code |
| Projectiles during bursts | None in the two saved bursts that have object data: burst shots must come from the timelines (`0x0204`) |

## Global Constraints

- Web app only (`spectator/web`). No change to `spectate.cpp`, `tools/spectate_server` or the wire format.
- **Nothing from the game is shipped or uploaded.** Effects, camera and backdrops are decoded in the browser from the viewer's disc. The style table holds only derived numbers (hidden flag, shape, colour, radius), the same rule as the stage blockouts.
- All effects are a pure function of session time: pause, seek, slow motion, 0.25x-4x and live must agree.
- `fxLevel()` `off` draws nothing; `calm` (reduced motion) has no full-screen flash, no camera cuts and no shake.
- Quality Low (`knobs().level === 2`) draws projectile bodies and hit effects only.
- A disc effect that fails to load or draw falls back to today's look for that object and logs once. It never stops the frame.
- three.js 0.170: no `encoding` / `outputEncoding`.
- Work in a new worktree `~/code/dissidia-specfx`, branch `spectator-effects`, from `origin/main`. `npm ci` there.
- Commit messages end with `Co-Authored-By: Claude Code <noreply@anthropic.com>`. Push, PR and deploy only when the user says so.
- Any device use follows `~/dissidia/tt/headless/claims.md`.

Test inputs: `ISO=~/dissidia/iso_local/d012_us.iso`, `RP=~/dissidia/spec8/replays`. Tests needing either print `skip` and exit 0 when it is missing. All commands run in `spectator/web`.

## Review Focus

1. **Seek into the middle of an attack or burst**: the same picture as playing up to it (Tasks 3, 5, 8).
2. **A disc loaded during a match, or no disc at all**: effects switch over with no doubles, and everything stays readable without a disc (Tasks 5, 7).
3. **An assist's or tag partner's projectile**: found in the assist's or that character's own data, not the wrong fighter's (Task 3).
4. **Joining a live match during a burst**, or a burst that is cancelled: no stuck camera, backdrop or hidden fighters (Task 8).
5. **Phones and long 4-fighter matches**: no frame-rate collapse and no growing memory (Task 10).

## File Structure

| File | Responsibility |
|---|---|
| `src/iso/objx.js` (new) | ARC / MPK entries, timelines, hit records from an `.objx` (port of `arcRead`, `mpkNamed`, `evDecode`, `hitDecode` in `studio/retail.js`) |
| `src/iso/fxbank.js` (new) | One character's effect bank, cached |
| `src/fx/disc/fxcore.js` (new) | Port of `studio/fx.js`: parse and draw |
| `src/fx/shots.js`, `src/fx/runs.js` (new) | Pure history: projectile lives; each fighter's script runs |
| `src/view3d/discfx.js` (new) | Turns session time into effect instances and draws them |
| `src/view3d/burstcam.js`, `burststage.js` (new) | The game's burst camera; the burst backdrop |
| `src/fx/fxstyle_data.js` + `tools/gen_fxstyle.mjs` (new) | No-disc projectile styles and their generator |
| `src/session.js`, `src/view3d/index.js`, `src/view3d/entities.js`, `src/fx/entstyle.js`, `src/fx/movefx.js`, `src/fx/cine.js`, `src/fx/exburst.js`, `src/iso/rigs.js`, `src/iso/extract_manifest.js`, `src/view2d/index.js`, `src/debug/sec_fx.js` | Hooks |

---

## Part A: attack effects

### Task 1: Worktree, baseline pictures, and the open game questions

**Files:**
- Create: `tests/s23_fxshots.mjs` (contact-sheet tool, based on `tests/s6_effects.mjs`)
- Modify: `psprecomp/games/dissidia/docs/effects.md`, `psprecomp/games/dissidia/docs/battle-engine/ex-assist.md` (the answers)

**Interfaces:**
- Produces: `REPLAY=.. ISO=.. AT=<tick,tick,..> OUT=<dir> node tests/s23_fxshots.mjs` -> one PNG per tick plus `sheet.png`.

- [ ] **Step 1:** Create the worktree, run `npm ci`, then `npm test`. Record any test that already fails.
- [ ] **Step 2:** Write `s23_fxshots.mjs`. Take "before" sheets, with and without `ISO`, of `rec_s20.json` (burst, ticks 3490-3890 every 25), `rp_4.json` (Ultimecia burst from 4574), and 12 projectile moments across `rp_3`, `rp_6`, `rp_7` and `rp_8`.
- [ ] **Step 3:** Take in-game references of the same things with the battle harness (`docs/testing.md`: EX Mode `200,8200,200`, then an HP attack that lands): one burst each for Lightning, Ultimecia, Cloud and Jecht, plus Terra, Kefka and Kuja projectiles. Keep them in `~/dissidia/specfx/ref/`, never in the repo.
- [ ] **Step 4:** Dispatch one `sonnet-latest` subagent to answer these from the decompiled code, each with function addresses and a confidence level:
  1. Does a projectile's size (`bullet +0xB8`) scale its effect? (`FUN_08AD4284`, `FUN_088AB140`)
  2. In a burst the burster's `y` is 1.19 while standing. Is the drawn model at `+0x80` or lowered to the backdrop floor? (`FUN_08A3624C` and the burst step)
  3. Which camera runs in burst scripts without `0x030C`? (`FUN_08B3C760`, modes 0 and 3)
  4. Which backdrop parts scroll or move, and how fast? (`FUN_08895388`, `FUN_0886ACCC`)
- [ ] **Step 5:** Check answers 2 and 3 against the reference pictures, write all four into the docs, commit.

Until answered, the defaults are: 1 = no scaling (as Move Studio), 2 = use the streamed `y`, 3 = the improved `cineShot` of Task 9, 4 = static.

### Task 2: Effect banks from the disc

**Files:**
- Create: `src/iso/objx.js`, `src/iso/fxbank.js`, `src/fx/disc/fxcore.js`
- Modify: `src/iso/extract_manifest.js`
- Test: `tests/s23_fxbank.mjs`

**Interfaces:**
- Produces:
  - `objx.js`: `arcRead(u8) -> [{type, tag, data}]`, `mpkNamed(u8) -> {name: u8}`, `timelinesOf(entries) -> Map<motion, {ranged, keyed}>` (first timeline of a motion wins), `hitsOf(entries) -> Map<id, hit>`
  - `fxbank.js`: `loadFxBank(charId, assist = false) -> Promise<{fx, magi, timelines, hits, map, phases} | null>`; `visualOf(bank, type) -> 'visible' | 'hidden' | 'unknown'`
  - `fxcore.js`: `loadEffects`, `parseMagi`, `loadResident`, `setResident`, `projVisuals`, `fepBodyOfName`, `fxInstances`, `fxUpdate(view, instances, tick, opts)`, `fxDispose()`

- [ ] **Step 1: Write the failing test** (the numbers are from the retail US disc)

```js
const lightning = await loadFxBank(31), wol = await loadFxBank(1), yuna = await loadFxBank(28);
assert.equal(lightning.magi.size, 55); assert.equal(lightning.fx.fepa.length, 120);
assert.equal(wol.magi.size, 54); assert.equal([...wol.magi.keys()].filter((t) => visualOf(wol, t) === 'visible').length, 51);
assert.equal(yuna.magi.size, 0);
assert.equal(visualOf(lightning, 1462), 'hidden');
assert.equal(visualOf(lightning, 60000), 'unknown');
assert.equal(await loadFxBank(33), null);                       // Aerith: not on the disc
const tl = lightning.timelines.get(lightning.map.get(8000));
assert.deepEqual(tl.ranged.find((e) => e.op === 0x030C).args, [5, 0, 0]);
```

- [ ] **Step 2:** Run `ISO=$ISO node tests/s23_fxbank.mjs`. Expected: FAIL, module not found.
- [ ] **Step 3:** Port the four `retail.js` functions into `objx.js`. Keep `op` as a number, not a hex string.
- [ ] **Step 4:** Port `studio/fx.js` into `fxcore.js` as a module. Cut the studio couplings: `S`, `FS`, the HD texture map, `hkPickMagi`, `spOwnsProp`, `compShaderPass`, `FXV.labels`, `fxInfo`, `fxTexCanvas`. Drop `fxRender` and the screen-copy channels 101, 110 and 111 (blur, shockwave lens): log these as skipped. Keep channel 107 (flash). `fxUpdate` takes ready instances, each with its own `ctx` (`fx`, `poseAt`, `boneIndex`, `boneOk`), as `studio/spawn.js` does.
- [ ] **Step 5:** Write `fxbank.js` on `isoGet`, one promise per character. Add `general_archive/field/field.bin` to the extract manifest (the `.objx` files and `main.bin` are already extracted) and bump `EXTRACT_VERSION`. A saved archive without the new file must keep working and use the fallbacks.
- [ ] **Step 6:** Run the test. Expected: PASS. Then `node tests/s6_extract.mjs` with `ISO`. Expected: PASS.
- [ ] **Step 7:** Commit `Spectator: read the game's effect banks from the viewer's disc`.

### Task 3: Projectile and attack history

**Files:**
- Create: `src/fx/shots.js`, `src/fx/runs.js`
- Modify: `src/session.js` (feed both in `push`, reset both in `load`)
- Test: `tests/s23_history.mjs`

**Interfaces:**
- Produces:
  - `class ShotTracker { push(frame, match); at(t, tail = 1); reset() }`, `at` -> `[{key, id, owner, char, assists, kind, type, t0, t1, path}]`: `t1` is null while alive; `char` = the owner's character at birth; `assists` = ids of assists out at birth
  - `shotPose(shot, t) -> {x, y, z, yaw, pitch, scale}`, clamped to its life
  - `class RunTracker { push(frame, match); at(i, t, keep = 3); reset() }`, `at` -> `[{i, char, script, motion, t0, t1, samples}]`
  - `runTick(run, t) -> number` in 60 Hz timeline ticks (stream `mt` in animation frames x 2), counting on at 60 per second after the run ended
  - `session.shots`, `session.runs`, `session.rootAt(i, t) -> {x, y, z, yaw}`

- [ ] **Step 1: Write the failing tests** with small synthetic frames

```js
// one bullet: 3 ticks as type 2211, then 2 dying ticks as 65535 without an owner = ONE shot
assert.equal(shots.length, 1); assert.equal(shots[0].type, 2211); assert.equal(shots[0].owner, 0);
// 65535 with no earlier type: no shot at all
assert.equal(orphan.length, 0);
// the same id again after more than 0.1 s: a second shot
assert.equal(reused.length, 2);
// the owner tags out while the shot flies: char stays the one who fired it
assert.equal(tagged[0].char, 31);
// mt dropping by more than 2 frames under the same script: a new run
assert.equal(runs.length, 2);
assert.equal(runTick(runs[0], runs[0].t1 + 0.5), endTick + 30);
// loading all frames and seeking equals pushing them one at a time
assert.deepEqual(loaded.shots.at(5), pushed.shots.at(5));
```

- [ ] **Step 2:** Run `node tests/s23_history.mjs`. Expected: FAIL.
- [ ] **Step 3:** Implement both trackers and `rootAt` (the interpolation `_cur` uses, without touching the shared sample buffer).
- [ ] **Step 4:** Add a real-data check over all of `$RP`: at least 70 % of shots `visible`, at most 5 % `unknown`. Look a type up in the owner's bank, then each assist's `_a` bank, then that assist's main bank.
- [ ] **Step 5:** Run both. Expected: PASS. Commit.

### Task 4: Real projectiles

**Files:**
- Create: `src/view3d/discfx.js`
- Modify: `src/view3d/index.js`, `src/view3d/entities.js`
- Test: `tests/s23_projectiles.mjs`

**Interfaces:**
- Consumes: Tasks 2 and 3.
- Produces: `class DiscFxLayer { constructor(scene, session, match); ensure(charId); ready(charId); update(sample, view, {level, quality}); handled -> Set<entId>; dispose() }`; `EntityLayer.update(ents, dt, ownerChar, skip)`.

- [ ] **Step 1: Write the failing browser test.** Replay `rp_4.json` with the disc, paused. Assert: at a tick with a `visible` shot, `discfx.handled` has its id, the effect group has more than 0 visible meshes, and `entLayer.items` lacks the id; at a tick with a `hidden` shot, neither layer draws it; an `unknown` shot stays in `entLayer`; seeking away and back gives the same visible mesh count; no page errors.
- [ ] **Step 2:** Run it. Expected: FAIL.
- [ ] **Step 3:** Implement. For each `session.shots.at(t)`: the birth effect (role 1) is placed once at the birth pose; the body (role 2) follows `shotPose`; after `t1` it stops by the effect's own fade rule. The scene's `baseY` applies as it does for `entLayer`.
- [ ] **Step 4:** Run the test. Expected: PASS. Take the 12 projectile pictures with `s23_fxshots.mjs`, compare them with the Task 1 references, and fix what does not read as the same attack.
- [ ] **Step 5:** Commit.

### Task 5: Weapon trails, casts and hit effects

**Files:**
- Modify: `src/view3d/discfx.js`, `src/iso/rigs.js`, `src/fx/movefx.js`, `src/view3d/index.js`
- Test: `tests/s23_moves.mjs`

**Interfaces:**
- Produces: `IsoRig.active() -> IsoRig` (the body being shown, EX form included), `IsoRig.boneIndex(name)`, `IsoRig.poseAt(motion, frame) -> Matrix4[]` (bones relative to the rig root, cached per motion and frame, current pose restored); `MoveFxPlayer.frame(..., skip)` with `skip(i) -> bool`.

- [ ] **Step 1: Write the failing test** (`rec_s20.json` with the disc): during a sword attack at least one trail mesh is visible; on an `hp_hit` a contact effect stands within 2.5 m of the victim; `mfx.frame` returns nothing for a fighter whose bank is ready, but still does when that bank failed to load; loading the disc mid-match leaves no fighter with both; seek away and back gives the same picture.
- [ ] **Step 2:** Run it. Expected: FAIL.
- [ ] **Step 3:** Implement. For each `session.runs.at(i, t)`: `fxInstances` of the run's timeline at `runTick`, with `ctx.motionName`, `phase` and `ex`. Ranged effects end with the run; one-shot effects play out. **Skip `0x0204` here** (projectiles come from the stream) except in a burst (Task 9). `poseAt(T)` = rig pose at `T` x `session.rootAt`.
- [ ] **Step 4:** Hit effects: on a `hit` event take the attacker's live shot within 2.5 m of the victim (its magi `atkp`), else his open `0x0200` hit window; play that hit's `hit_effect_bit` records at the victim's chest. If neither is found, keep today's generic spark.
- [ ] **Step 5:** Run the test. Expected: PASS. Compare pictures. Commit.

### Task 6: Aeons and thrown weapons

Yuna has no projectiles at all: her attacks *are* spawned aeons, shown today as a light pillar. Gilgamesh's and some of Bartz's weapons work the same way.

**Files:**
- Create: `src/view3d/spawned.js`
- Modify: `src/view3d/discfx.js`, `src/iso/extract_manifest.js` (lazy group for the object models)
- Test: `tests/s23_spawned.mjs`

**Interfaces:**
- Produces: `loadSpawnTables() -> Promise<{row(i) -> {stem, script, effect, owner}}>`; `class SpawnedLayer { update(runs, t, rigOf); dispose() }`.

- [ ] **Step 1: Write the failing test:** the table gives rows 32-76 to Yuna (28), 15-22 to Gilgamesh (25) and 77-82 to Bartz (9); in `rp_8.json` (Yuna) an aeon model is visible during one of her attacks, and no pillar is drawn for that object.
- [ ] **Step 2:** Run it. Expected: FAIL.
- [ ] **Step 3:** Port from `studio/spawn.js`: `spParseTables`, and the `0x075A` / `0x0C65` rules in `docs/spawned-objects.md` (bone, let-go, fades, offset). Show the row the event names; Gilgamesh's random roll is not in the stream.
- [ ] **Step 4:** Run it. Expected: PASS. Commit.

### Task 7: Readable projectiles without a disc

**Files:**
- Create: `tools/gen_fxstyle.mjs`, `src/fx/fxstyle_data.js` (generated)
- Modify: `src/fx/entstyle.js`, `src/view3d/entities.js`, `src/view2d/index.js`
- Test: `tests/s23_fxstyle.mjs`, `tests/ents_parse.mjs`

**Interfaces:**
- Produces: `FXSTYLE = { [charId]: { [type]: 0 | [shape, '#rrggbb', radius] } }`, `0` = invisible in the game. Shapes: `orb crystal bolt slash beam blade ring pillar burst`. `entStyle` returns `null` for a `0` entry.

- [ ] **Step 1: Write the failing test:** `FXSTYLE[31][1462] === 0`; `entStyle` for it returns null and neither the 3D nor the 2D view draws it; every generated value matches the schema; the file is under 40 KB; a type missing from the table still gets today's style.
- [ ] **Step 2:** Run it. Expected: FAIL.
- [ ] **Step 3:** Write the generator (development time, needs `ISO`). Colour = alpha-weighted mean of the effect's textures x node colour. Shape from the drawn bounds (long along travel = `beam` or `blade`, flat = `ring` or `slash`, tall = `pillar`, no speed and short life = `burst`, else `orb`). Radius = half the median bound, clamped to 0.15-3 m.
- [ ] **Step 4:** Give each shape a solid, lit core with an outline and a direction-aligned trail, so it reads as an object and not a glow. Shapes with no speed get no trail.
- [ ] **Step 5:** Run the tests. Expected: PASS. Take the no-disc sheet. Commit. **Part A is complete and can ship alone.**

---

## Part B: EX Bursts

### Task 8: The game's burst camera and backdrop

**Files:**
- Create: `src/view3d/burstcam.js`, `src/view3d/burststage.js`
- Modify: `src/session.js`, `src/view3d/index.js`
- Test: `tests/s23_burst.mjs`

**Interfaces:**
- Consumes: `IsoRig.active()`, `IsoRig.boneIndex` (Task 5), `loadFxBank`, `mpkNamed` (Task 2).
- Produces:
  - `burstShot(rig, bank, motion, tick) -> {pos, quat, fov, preset} | null`
  - `loadBurstStage(charId) -> Promise<{group, dispose}>`; `BURST_STAGE = {4: 'org98.gmo', 20: 'org98.gmo', 32: 'org97.gmo'}`, default `org99.gmo`
  - `session.burstSpace = 'stage' | 'own'` (default `'stage'`; `'own'` = streamed coordinates, no move back to the fight and no face-to-face push)

- [ ] **Step 1: Write the failing tests**

```js
// every disc character, scripts 8000-8503 that carry 0x030C, sampled at 0, 1/4, 1/2, 3/4 of the motion
for (const shot of authored) assert.ok(shot && shot.fov > 1 && shot.fov < 170);
assert.equal(burstShot(zidaneRig, zidane, zidane.map.get(8101), 10), null);   // no event: normal camera
// Lightning, rec_s20.json, ticks 3526..3782: she is in frame
assert.ok(angleToBurster < shot.fov);
```

  In the browser, on `rec_s20.json`: inside the burst the backdrop is visible, the arena, real stage and other fighters are not, and `view.cam.fov` equals the shot's FOV. The state is the same after a seek to the middle, after opening a live stream mid-burst, and after `exb_end`, a seek out and a cancelled burst (everything restored, FOV back to 42).
- [ ] **Step 2:** Run it. Expected: FAIL.
- [ ] **Step 3:** `burstShot`: from the motion's timeline take the `0x030C` ranges containing `tick`; the last one wins; arg 1 picks the bone. World matrix of the bone: position = eye, looks down -Z, +Y up, Z scale = vertical FOV. If that bone's Z scale is outside 1-170, try the other bone, else return null.
- [ ] **Step 4:** `burststage.js`: build with `buildStageData` and `decodeTextures` from `stagemodel.js`.
- [ ] **Step 5:** In the view: `'own'` space only when the burster has a disc rig and the backdrop is loaded, otherwise today's behaviour. Hard cuts: no camera easing inside the burst. Keep the vertical FOV on wide screens; on portrait screens widen it so the 480:272 frame still fits. Free camera stays the viewer's. `calm`: one steady wide shot, no cuts.
- [ ] **Step 6:** Preload the bank and backdrop when a fighter enters EX Mode, so the burst does not start with a hitch.
- [ ] **Step 7:** Run the tests. Expected: PASS. Compare the four bursts with the in-game references. Commit.

### Task 9: Burst effects and overlay

**Files:**
- Modify: `src/view3d/discfx.js`, `src/fx/exburst.js`, `src/style/cine.css`, `src/fx/cine.js`, `src/session.js`
- Test: `tests/s23_burstfx.mjs`, `tests/s6_effects.mjs` (overlay expectations)

**Interfaces:**
- Produces: `sample.cine.hits` (hits so far) and `sample.cine.brv` (BRV damage so far), beside the existing `dmg`.

- [ ] **Step 1: Write the failing test:** Kuja's burst (built with `mock/sim.js`) draws its `0x0204` shots from the timeline; a streamed shot of the same owner and type is not drawn twice; `cine.hits` and `cine.brv` at a time equal the sum of the `hit` events since `t0`, also after a seek; no percentage gauge in the DOM.
- [ ] **Step 2:** Run it. Expected: FAIL.
- [ ] **Step 3:** In a burst, play `0x0204` with `fxShot` (timeline flight), and honour `0x0220` / `0x011F` (victim fades out / in) on the victim's rig.
- [ ] **Step 4:** Overlay: remove the 12-segment gauge and its percentage. They are invented from elapsed time, not the player's real inputs. Show the burst name, hits and running damage instead, and keep the end splash. Remove the exposure drop and vignette when the real backdrop is up. Themed `impact` rings only when the bank is missing.
- [ ] **Step 5:** `cineShot` (no disc, and scripts without `0x030C`): cut on every new burster script; 8000 = low front close-up of the burster, 81xx = alternating three-quarter shots with both in frame, 85xx = wide low shot, 8600 = back to the normal camera. Without a disc, put a dark gradient backdrop behind the pair. Unit-test that both fighters project inside the frame in every 81xx and 85xx shot.
- [ ] **Step 6:** Run the tests. Expected: PASS. Compare pictures, with and without a disc. Commit.

---

## Part C: finish

### Task 10: Performance, debug page, docs

**Files:**
- Modify: `tests/perf_budget.mjs`, `src/debug/sec_fx.js`, `package.json`, `psprecomp/games/dissidia/docs/spectator.md`, `spectator/web/README.md`
- Test: `tests/s23_perf.mjs`

- [ ] **Step 1:** Write `s23_perf.mjs` (`GL=gpu`, 4-fighter `rp_4.json` with the disc): median frame time with effects within 1.3x of effects off at High; at Low, no trails or particles; after playing the whole match and disposing the view, `renderer.info.memory` geometries and textures return to within 5 % of the start.
- [ ] **Step 2:** Run it, fix what fails (pose cache size, particle cap from `knobs().particles`, pool trimming), and rerun until it passes.
- [ ] **Step 3:** Debug page: a picker "character -> effect / projectile / burst" that plays any of them, with a "camera: game / free" switch.
- [ ] **Step 4:** Add the new tests to `npm test`. Run all of it. Expected: only the failures recorded in Task 1.
- [ ] **Step 5:** Update `spectator.md` (replace the "Move effects" and "EX Burst cinematic" paragraphs) and the web README. Commit.
- [ ] **Step 6:** Before/after sheets to the user. Deploy only on their go: `NO_RESTART=1 psprecomp/tools/spectate_server/deploy/install.sh user` (files only, the server keeps running). Copy the current `~/.local/lib/dissidia_spectate/web` first, for rollback. Then check one stored match on the live site.

## Not in this plan

- Zoom blur, shockwave lens and screen shift (channels 110, 101, 111): they need extra full-frame passes. Add them if the pictures miss them.
- The real button prompts of the burst mini-game: the stream does not carry inputs. It would need a client and protocol change.
- Real effects in the 2D view: it gets the style-table shapes and the hidden-bullet fix only.
- Aerith: her mod files are not on the disc, so she keeps the no-disc look.

## Round 3: issues reported by the user (22 Dec, after the second deploy)

- [x] R1 /history: filters for events such as EX Burst; remove the Finish filter (the game has no time up)
- [x] R2 the burst's black bars cover the HUD: move the HUD out from behind them
- [x] R3 Cloud of Darkness: wrong position over the victim (SS1)
- [x] R4 Bartz: not all weapons at the start (SS2), the red sword only at the end (SS3)
- [x] R5 Jecht: fireballs do not follow the enemy
- [x] R6 Shantotto: almost everything missing
- [x] R7 Gabranth: the swords all stab in the same place
- [x] R8 Gilgamesh: the sword in his hand is missing
- [x] R9 Laguna: invisible; holds both weapons, must be one
- [x] R10 Yuna: aeons and their effects missing (debug page)
- [x] R11 Vaan: holds weapons during the burst, must have none
- [x] R12 Feral Chaos: broken picture after the burst is over (SS4: the CRT / cut-in mask stays on the stage)
- [x] R13 parts of a burst play several times (Lightning)

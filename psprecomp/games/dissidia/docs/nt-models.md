# Dissidia NT models in 012: per-fighter notes

Builder: `tools/ntmod` (recipes in `ntmod/build.py` and `ntmod/cast.py`), installer `tools/nt_mod.py`. NT assets come from the
user's own NT install and are never committed.

## Memory: any mix of NT fighters fits

NT bodies average 8.4 MB (16.5 MB at most). Since 17 Dec every copy uses one fixed memory layout with a ~290 MB model pool,
enough for a 3v3 where every fighter and every assist is an NT model, also online against a copy without the mods. See
roster.md "Fixed layout and the extended memory".

## Frame rate with NT fighters (18 Dec)

Two NT fighters draw ~400-500k vertices a frame (retail: ~35k). The GPU skins them for the screen, but contact shadows, RT shadows and
RT reflections also need each skinned draw on the CPU: `rt_capture` (world triangles for the RT scene) and `fighter_capture` (clip
triangles for the fighter mask), both from one CPU skinning of the draw (`decode_pos_color`, capture LOD). Desktop (RX 7900 GRE, the
user's settings: render scale 5, RT 3, SSR / SSAO / contact 3), Emperor vs Golbez, render thread CPU per frame (`[PROF] prim`):

| Build | prim ms | frame ms |
|---|---|---|
| before | 19.4 | 23.6 (~42 fps) |
| capture LOD decodes in place (no copy of the whole decode every frame) | 14.0 | 15.1 |
| + captures of skinned draws on worker threads | 7.4-7.8 (`list`) | 10.2-12.3 (~90 fps; now GPU-bound, GPU 9-11 ms) |
| retail models, same build | 3.2 (`list`) | 3.8 |

RP6 (its own settings: RT reflections Low, contact shadows off, 120 fps cap): 25.7 ms a frame inline, 22.4 ms with the workers (retail
models 8.8). Its render thread is still ~20 ms: the fighters' jobs come at the end of the scene, so the render thread runs part of them
at the join, the jobs' triangles are copied into the scene lists (~5 MB a frame), and the main draw path decodes / uploads 400k
vertices. Its GPU spends ~10 ms a frame refitting the RT tree of the fighters (174k triangles); refitting it every other frame took
that to ~6.6 ms but did not change the frame time (the render thread is the limit). simpleperf works on the test APK:
`adb shell run-as org.psprecomp.game simpleperf record -p <pid> -e cpu-clock --call-graph dwarf --duration 4 -o /data/data/org.psprecomp.game/perf.data`,
report on the host with the NDK simpleperf and `--symfs` pointing at the unstripped `game_and/libmain.so`. `PSPRECOMP_PROF=1` costs
~13 % of the RP6 render thread itself (clock_gettime per draw): compare frame times without it.

Worker captures: a skinned draw becomes a job (its GE state) that a pool (cores - 2, at most 6) starts at once while the render
thread goes on with the list; at the scene end, before the lists are cleared and before the capture LOD cache is cleaned at a frame
change, the render thread runs what is left and the jobs' triangles are appended to the scene lists in draw order (the same every
frame, so the RT tree is still refitted rather than rebuilt). Draws whose triangles are needed at once stay inline (stage glow lights, the glow pick, `RTDUMP`).
Switches: `PSPRECOMP_CAPTURE_MT_OLD=1` inline as before; `PSPRECOMP_CAPTURE_THREADS=N` (0 = inline); test aids
`PSPRECOMP_CAPTURE_MT_VERIFY=1` (each job also captured inline at the draw and compared, `[CAPMT] verify: ... 0 differ`; 15k scenes
equal) and `PSPRECOMP_CAPTURE_UNIQ_VERIFY=1` (the once-per-vertex transform vs the per-index one, `[CAPUNIQ]`).
Lag test switches (off: they put the fighters' RT reflections / shadows a frame behind):
- `PSPRECOMP_CAPTURE_LAG=1`: a scene gets the fighter triangles of the scene before (their jobs had a whole frame), so the render
  thread never waits for them. The game draws frames into two targets in turn, so the triangles go to the target of the scene being
  finished, not the one they were drawn for. RP6 render thread 18.5 -> 14.9 ms, frame 21.0 -> 19.3 (the RP6 is GPU-bound then).
RP6 again (24 Dec, NT Terra vs NT Kain standing still, 82k RT triangles, the user's settings with a 120 fps cap): 84 -> 96 fps.

| change | effect |
|---|---|
| the RT scene is built every second frame on Android, the frame between reads the last one (`rt_set_scene`; `PSPRECOMP_RT_DYN_EVERY=1` = every frame) | GPU 11.1 -> 9.2 ms. Turnip takes as long for a refit as for a full build (4.0 ms) |
| a draw blended for an in-between frame keeps the draw key of the one before when both have the same state (`ip_blended_gen`; `PSPRECOMP_KEYCACHE_VERIFY=1` checks) | render thread cycles a frame -16 %; 92 % of the keys used again |
| `.face` rows looked up by vertex type and count (`psp_draw_variant.cpp`) | -6 % (it went through every model's rows for each fighter draw) |
| while frames are late the render thread stays awake between lists and runs on the fastest core (`psp_frame_hint.h` `PspFrameBehind`; `PSPRECOMP_ADPF=0` = off) | lists 8.8 -> 6.5 ms |

Without the last one the others do not show: the clock follows how busy the thread is, so less work only meant a lower clock. Compare
`simpleperf stat -t <render thread> -e cpu-cycles` per frame, not frame times alone. Android parks the fastest core while it is idle, and
the kernel then gives a thread that chose it all cores back, so the choice is checked twice a second.

Desktop GPU (render scale 5, Emperor vs Golbez, the user's settings): the cost is the RT rays, traced in the half-resolution effects
pass (`psp_screenfx.cpp` pass 1, the 1210x680 two-output pass that shows as fbo20/fbo21 in `[VKPASS]`; it also does AO and contact
shadow). The scene itself is drawn at full resolution and takes ~0.2 ms, and FSR 1 only upscales the result to the window.
Check `rt_shadow_level` / `rt_refl_level` to turn RT off; `rt_shadows=0` alone leaves it on (the `[PERF] config` line shows VK_RT=).

| settings | GPU ms | frame ms |
|---|---|---|
| user's (RT shadows 3 + RT reflections) | 7.5-12.4 | 8-12 |
| RT shadows off | 6.1-7.2 | 7.3-8.6 |
| both RT off | 3.6 | ~4.9 |
| all effects off | ~2.0 | 2.8 |

So RT shadows (level 3 = 6 soft rays a pixel) are ~6-8 ms and RT reflections ~3-4 ms; the RT tree builds are ~0.7 ms.
Debug-only switches tried, no gain: `PSPRECOMP_RT_DYN_TRACE=1` (fighters' tree built PREFER_FAST_TRACE; paired runs GPU median
11.8 / 12.6 vs 10.5 / 11.1 ms) and `PSPRECOMP_RT_REBUILD_EVERY=N` (full rebuild period, default 30). GPU skinning for the RT / mask
captures was not done: both machines are GPU-bound, so it would not raise the frame rate.

### Six NT fighters (24 Dec)

Heaviest 3v3 (Gabranth, Emperor, Kuja, Ultimecia, Jecht, Kefka + two assists), Vulkan, render scale 2, RT shadows / reflections 3: 48 ms a
frame. The decode cache (`psp_ge_vertex.cpp`, 64 MB, emptied when full) was smaller than what six NT fighters draw in one frame (up to
~250 MB decoded), so every model was decoded and uploaded again on every frame: 0 hits (`[DECODE_CACHE]` lines). It now drops only entries
not drawn for 30 frames and keeps what is in use (limit 512 MB). Then a third of the render thread was hashing the vertices of every draw to
see whether they changed: a source that was the same for 30 draws is now checked one eighth at a time (`PSPRECOMP_DECODE_STEADY=0` = in full;
`PSPRECOMP_DECODE_STEADY_VERIFY=1` counts outdated draws: 2 of 800,000).

| ms a frame | before | cache | + steady check |
|---|---|---|---|
| heaviest 3v3 | 47-48 | 9.7 | 8.0 |
| typical 3v3 (Kain, Terra, Exdeath, Squall, Bartz, Tifa) | 27 | | 7-9 |
| same 3v3, retail models | 4 | | |

Captures for the RT scene and the fighter mask (same day): the game expands every model into draws without indices, so a worker skinned each
vertex ~4 times. `ge_decode_vertices_unique` skins each different vertex once (map per source, compared with the bytes on every use;
`PSPRECOMP_CAPTURE_GATHER_VERIFY=1`: 436k captures equal) and gives a triangle list without strip joins and back faces (rays hit both sides, the
mask is drawn without culling). 
A capture's result stays indexed (`CapTris`) and goes to the graphics buffers as parts (`PspTriPart`): each vertex once, and the triangle lists only
when a draw came or went. Which vertex carries which material byte in the mask is worked out once per model (`cap_split`; checked with
`PSPRECOMP_CAPTURE_MT_VERIFY=1`, `[CAPSPLIT]` / `[CAPMT]` lines). Copies are shared by a few threads (`psp_par_copy`, `PSPRECOMP_COPY_THREADS=0` = one).

The scenes have a triangle limit; draws over it get no RT shadow / reflection and no fighter mask (`[CAPLIMIT]` lines). It was 400,000 (RT) and
200,000 (mask), which left out draws even in a 1v1. Graphics cards now take 3 million (`cap_max_tris`); integrated graphics (Deck) and Android keep the small
limits (below). `PSPRECOMP_RT_MAX_TRIS` / `PSPRECOMP_RML_MAX_TRIS` override. RX 7900 GRE, user settings, 180 fps cap, ms a frame:

| | before, small limits | before, all drawn | now, all drawn |
|---|---|---|---|
| heaviest 3v3 with assists (up to 1.5 million triangles) | 8.4-11 (150 RT / 209 mask draws left out) | 21-29 | 8.8-10.5 |
| typical 3v3 (0.9 million) | 7-9 | | 6.4-7.1 |
| Gabranth vs Kuja 1v1 | | | 5.7 (3.5 with the small limits) |
| heaviest 3v3, OpenGL (no ray tracing) | | | 8.7-10.2 |

All drawn takes ~0.9 GB more graphics memory in the heaviest 3v3.

The same fights on the small devices (24 Dec, the player's own settings, ms a frame; Deck: Vulkan, RT level 3, render scale 3 of 1280x720; RP6: RT level 1):

| | original models | NT, small limits | NT, all drawn |
|---|---|---|---|
| Deck, heaviest 3v3 | 9-11 | 13-23 | 25-62 |
| Deck, typical 3v3 | | 13-36 | 26-38 |
| Deck, Gabranth vs Kuja 1v1 | 9-10 | 16-20, 48-52 with Kuja close up; RT level 1: 12-13 | 18-55 |
| Deck, heaviest 3v3, OpenGL | 27-34 | 16-29 | 24-37 |
| RP6, heaviest 3v3 | 16-17 | 19-22 (RT off 17.5-19, OpenGL 16-17) | runs out of memory |
| RP6, typical 3v3 | | 19-23 | |
| RP6, Gabranth vs Kuja 1v1 | 11.6 | 18-19 | |

On the Deck, ray-traced shadows on High are what costs near a fighter: Low (its default) is the setting to use with NT models. (Before Original Model Shadows, below: High now runs too.)

Ray-traced shadows and reflections see a near fighter as its stand-in, the original model of ~2k triangles in the NT model's pose
(`lod_rays_on` in `psp_ge_draw.cpp`, `psp_model_lod_draw`'s `rays`); the picture itself always shows the full model. Settings > Mods > "HD Models: Original
Model Shadows" (`model_lod_rays`, default on everywhere) switches it, for both: they share one ray-traced scene, so shadows alone would keep nearly all of the
cost. It needs the `.lod` files, which now also exist for the assists (`_a`) and the EX Mode / second form bodies (`.ex1.lod`, `.ex2.lod`: body sections of the
same GMO). `PSPRECOMP_MODEL_LOD_RAYS=0|1` forces it. Desktop's built-in GPU (Raphael, 2 CU), 3v3: 35-41 -> 19-20 ms
a frame, 406,285 -> 10,754 triangles in the ray-traced scene. Checked in close-up films of ten fighters (stand, run, attack, EX) against the
full models' shadows, and by drawing the stand-ins themselves (`PSPRECOMP_MODEL_LOD_SIZE=99`) for the 19 fighters with an EX body and Bartz.

What single options cost (25 Dec, start of a 3v3 of NT fighters, everybody idle, ms a frame; two runs each on the RP6 and Raphael, one on the Deck; Deck and
Raphael: ray tracing High; RP6: the player's own settings, ray tracing Low; the Deck runs have rollback-solid's joined strips, the others not):

| | Deck | RP6 | Raphael (2 CU) |
|---|---|---|---|
| "Simple When Far" on (default) / off | 10.4 / 10.7 | 12.5 / 13.4 | 19.7 / 21.6 |
| the same, every fighter far (`PSPRECOMP_MODEL_LOD_SIZE=99`) | | 8.8 | 17.9 |
| "Original Model Shadows" on (default) / off | 10.4 / 13.6 | | 19.7 / 35-41 |
| "Metal Reflections" on / off (RP6, Raphael: five metal fighters) | 10.4 / 10.3 | 12.8 / 12.6 | 20.6 / 19.2 |
| the same, Ray-Traced Reflections High | | 14.5 / 14.1 | |
| both ray-traced settings Low / off | 8.8 / 7.9 | | |
| Ray-Traced Shadows Low, Reflections High | 9.5 | | |
| the original models | 9.4 | | |

Joined strips (one run): RP6 12.6 -> 10.7, Raphael 20.5 -> 19.6.

Ray-traced shadows on the fighters themselves (Character Shadows: Soft) were the GPU limit after that: the ray stopped at every triangle of
the HD body on its way (`k_rt_code`), 12-14 ms a frame for Kuja close up, 7-11 for Bartz (7900 XT, level 3). It now ends once less than 2 % of the
light is left: 4-5 ms for both, same picture. The per-triangle colours those rays read are in the card's memory where the CPU can write it
(`RtAccel::make_buffer` on_card), ~0.7 ms. `PSPRECOMP_VK_PASSPROF=1` shows it as the `mrt` pass. A tighter ray structure (`PSPRECOMP_RT_DYN_TRACE`,
`PSPRECOMP_RT_NO_REFIT`) made no difference. The ray starts 0.12 off the body, past the layers right at the
skin, which never counted: 6.2 -> 4.4 ms in the heaviest 3v3.

Mod version 12: triangles that were stored and drawn twice are left out (`mesh.drop_repeats`, last step of `fit_body`: opaque, same corners, UVs,
weights and slot). Where they came from: NT's own body has them twice (Garland, 22 % of all triangles), or two outfit sets of a recipe's
`extra` share them (Emperor, Gabranth, Kuja, Vaan). The back-face step also no longer copies lash cards that have their own backs (`has_back`).

Model files that do not fit in video memory log `[MODELS] heap 0x04110000 alloc(...) FAILED`: the game asks that 2 MB heap first and then takes
the model pool, so the line is normal for an NT model.

## Mouth shapes (18 Dec)

012 changes a fighter's mouth with its TexAnm LIP group (cells of a mouth picture); an NT face is a mesh with its own jaw,
lip and cheek bones, which the 012 skeleton lacks. NT's expressions are in `character/p_<code>/p_<code>_face.gapk` (G2A,
`ntmod/g2a.py`): default, attack, damage, guard, dead, summon. `ntmod/mouth.py` bakes the mouth region of the face once
per shape: default (bind pose), half (`dead`), open (`attack`), angry (`guard`), pain (`damage`). Only the mouth's bones
are posed: the jaw (the bone `attack` turns most: `bone_104` in every NT fighter), its subtree, and the face bones up to
2 cm above the lower lip, so the eyes and brows stay as built. Triangles that a shape moves leave the face and come back
once per shape; the region's edge does not move, so each copy meets the face exactly.

- Build: `build._eyelid_material` numbers the material slots (= the draw order): 1 the body, 2 one lid triangle (the draw the
  markers are read at), then the mouth copies (`...-mouth<k>`), the brow copies (`-brow<k>`), the lids and lashes (`-softlid`),
  see-through cards of a copy (`-softmouth<k>`), hair and card backs (`-soft`).
  `face.rewrite_rig` points the LIP group's cells at marker cells in the second sheet (`_01b`, also made for fighters
  with one eye group): one solid colour per shape, copied by the game into the eyelid texture's spare corner
  (480, 224). The retail LIP cells get shapes by pattern name (DEFAULT, HALF, OPEN / SHOUT / WIN, ANGRY, PAIN; SMILE =
  default), others by the nearest named picture.
- `build.write_faces` writes `<model>.face` (format in `mouth.write_face`) next to each model: the eyelid draw, the
  marker colours as palette indices, the copy draws. A DLC look's `.face` stays in `obj/` under the look's name.
- Runtime (`runtime/src/psp_draw_variant.cpp`, every `.face` in a mod's `obj/` folder): at the eyelid draw it reads the
  marker texel, then draws only the copy of that shape. `PSPRECOMP_DRAW_VARIANT=0` draws all copies (off),
  `PSPRECOMP_DRAW_VARIANT_SHAPE=k` always copy k (pictures: `tools/part_shots.py --env ...`),
  `PSPRECOMP_DRAW_VARIANT_LOG=1` logs each shape change.
- Brows (28 Dec, version 20): the same way, three copies of the brow region (`mouth.BROWS`: default, angry = NT `guard`, pain = NT
  `damage`; bones 187-190 and 195-201 in every NT face pack), picked by the EYE group's pattern (ANGRY, PAIN) through a
  see-through marker texel at `face.BROW_SPOT` of the first eye's cell. NT has no smile: SMILE keeps the default brows. They switch at
  once, as the lids do. `PSPRECOMP_DRAW_VARIANT_BROW=k` always copy k. None for Cecil, Garland, Exdeath and Golbez (no brow bones).
- Soft edges (28 Dec, version 20): hair cards and lashes have half clear texels. Drawn once, they blended with the sky and wrote depth,
  so hair and skin drawn later behind them stayed hidden: sky-coloured lashes, holes in the hair. The runtime draws rows with the
  soft flag twice (`ge_draw_prim_one`, `g_soft_pass`): alpha >= 128 solid with depth, then the rest blended without depth.
  A fighter that is fading (material alpha below 255) blends in both. `PSPRECOMP_SOFT_EDGES=0` turns it off. It needs game build and model
  of 28 Dec or later: `.face` holds the old rows for older builds and, after `BROW`, the rows with brows and soft edges.
- No mouth shapes: Cecil and Garland (no face pack), Exdeath and Golbez (helmets: no face bones), or recipe
  `'mouth': False` / `NTMOD_NO_MOUTH=1`. The lidless body (one body material) keeps the default copy only.
- The inside of the mouth (teeth, tongue: a closed part the recipes' `'drop'` lists, from before the mouth opened) comes
  back with the shapes on (`build._mouth_inside`): a dropped body part with a tenth or more of its vertices mostly on the
  bones the shapes move. The eye shells (on the eye bones) stay out. Its jaw half joins the copies, the upper teeth stay.
- Lashes (18 Dec): a recipe with no `'lashes'` gets its upper lash cards found (`build._find_lashes`): see-through,
  non-skin parts around the eye caps, less tall than the eye (taller ones are more shells over the eyeball). They then go
  onto the face-animation texture with the lids (`prep.lashes`), so a closed eye hides them (a second copy lies on the
  shut lid since version 10); before, every fighter but
  Lightning and the Onion Knight kept open lashes over closed lids. The interior pass keeps a part only below the eye
  caps and when it is not a copy of a kept part.
- Lower lashes inside a hair mesh (the Warrior of Light's part 9, Cloud of Darkness, Kefka, Kuja): whole pieces of a
  bigger see-through mesh that lie inside the eye caps' box (all corners, every triangle of the piece) and use a small
  patch of its texture are split off as a lash part 9x. A strand of hair that crosses the eyes reaches out of the box
  and stays (Shantotto's, Yuna's). Lash cards on two pictures each give a band of the strip (`prep.lashes`).
- Lid colour (18 Dec, MOD_VERSION 7): the lids were much darker than the face. They are painted from the eye opening of
  the face texture, which `prep.skin_gain` (x1.35) skipped (a hole in the face mesh: now filled), and they kept 40% of
  NT's dark socket painting plus a wide shade band. `lift` is 0.9 now and the shade band near the lash line is narrower.
- `.face` covers every body section (`charmod_gmo.swap_section`: the EX Mode bodies, Cecil's second form). A section
  whose face animation `rewrite_rig` left alone (no face sheet: Squall's 2p, Jecht's 2p) has no
  marker to read: its copy 0 stands in for the eyelid draw and reads shape 0, so it keeps the default mouth all along. A
  section with copy 0 alone (Sephiroth's lidless 2p) gets no rows. Without these, the game drew all 5 shapes at once.
- Move Studio: draws the copy the move's face events pick (`facetex.js` `ftMouth`, from the LIP marker cell), as in
  game. View options > **Mouth** shows one shape all along instead.
- Cost: the Emperor's face: 2932 triangles x 5 (one drawn).

## NT's intro, victory and defeat scenes (28 Dec)

Settings > Mods > "NT Intro and Victory Scenes" (`nt_scenes`, on by default, needs a restart). Converter: `tools/ntmod/scenes.py`; runtime: `runtime/nt_scenes.cpp` (files),
`runtime/hooks_io.cpp` (what is served), `runtime/camera.cpp` "NT's intro". Test: `tests/run_nt_scenes_test.sh`.

| File next to the model | What |
|---|---|
| `p_<code>_<n>p.gmo` | NT's motions after 012's own, named `NT_<012 motion>`; the runtime swaps each pair while the game reads the file |
| `p_<code>.scenes` | 012's camera rig with NT's victory and defeat shots (2220, 2230), swapped in the same way |
| `p_<code>.shots` | the intro's camera (1100, 1110): eye, look-at, up vector, field of view, 30 a second |
| `p_<code>.sounds` | NT's voices, effects and subtitles for the four scenes (`sound.table`), 1 to 4 MB each |
| `p_<code>.share` | what the other players of an online match get (`scenes.share`, multiplayer.md "NT scenes") |

- **The intro must not change the fight.** The first version put NT's shots in the camera rig and lengthened the stage's intro script. Both broke Battle Replays: a replay's pads
  count from the start of the battle, and the fighters are steered relative to the game's camera, whose state after the intro was another one. An online match with the scenes
  on in only one copy would have split the same way. Now 012's script, times and camera run untouched.
- **NT's camera is only drawn** (`nt_frame`, in the SetEye hook): from the shown fighter's motion time, with NT's lean (`nt_lookat` changes the up vector for one BuildLookAt; not in
  a headset). The shown fighter is the one whose own camera controller has the picture's eye.
- **The rest of NT's longer scene is a hold** (`nt_hold_step`): 012 leaves pose 1100 after 158 ticks, NT's lasts 368. At tick 140 everything but the shown fighter stands still, as for
  the tag partners' banters, until the scene has as much left as 012's pose. Online every player must have the scene (multiplayer.md "NT scenes"), else 012's
  plays on every copy. `PSPRECOMP_NT_INTRO_LENGTH=0`: offline too.
- **The step a motion makes the game take** (`trans_include`) is copied from 012's motion key by key, and that motion keeps 012's last frame: the game leaves out the step to a motion's
  end, so one frame more moved Ultimecia 2 mm. Of 22 fighters only her 1110 has such a step.
- The player's line, which 012 loads but plays only in the quick intro, is started with his name plate in the long one (`nt_names`, offline).
- The quick intro and the "vs" picture are NT's character select clip `decide`.
- **NT's camera goes along with the body it films** (`Retarget.camera`). It is scaled by hip height, but 012's bodies have other proportions: over the same hips a face is
  9 to 44 cm lower than NT's, so every fighter hung at the bottom of the picture (Vaan's "vs" pose: face in the picture 37 % of the time). Eye and look-at now move by how far the
  points in the picture are from NT's (nearest to the middle counts most, the face ten times), smoothed within each shot. Mean miss of the face: 0.45 -> 0.05 half pictures.
- **Keys are 32-bit floats** (`scenes.fine`), 012's own are 16-bit: their rounding (1 mm, 0.06 degrees) shook Ultimecia's head by 0.5 mm a frame, up to 2.2, which NT's
  17 degree lens shows. Now 0.035 mm, measured in the running game (`[NTSCENES] mt .. head ..` lines). The camera rig takes the place of 012's, so its keys are as fine as fit there.
- **Feathers** (event 0x072C, only Ultimecia and Sephiroth in the intro): NT's event files list none. 012's are timed to 012's motion and stood still during the hold. `.shots`
  ends with a list `FEAT` (tick, bone), one for each metre a wing sweeps; `nt_feathers*` in camera.cpp plays it as a set of its own that takes the place of the game's
  in memory only for the length of a call, random numbers included. The game's own go on unseen: replays and online stay in step.
- **NT's motions also play on 012's own models** (all 27 have the same bones in the same order). `<mod>/scenes/obj/p_<code>_<n>p.gmo` is the disc's model with NT's motions after its own and the
  recipe's `item` (`scenes.original`, 2 MB each); the camera files stay in `install/obj/`. The runtime uses it in three cases: the mod has only the animations
  (mod.json `animations_only`, `nt_mod.py --animations`), the NT model's mod is switched off (`scene_roots_off`: the folder is
  scanned after every other mod, so another mod's model of the fighter wins and then has 012's scenes), and "HD Models: Player Only" for the other side's fighter (served from room left right
  behind the real package, `PackageMods::add_region`, and its address given out as the "retail entry"). A mod that was removed, or one built before version 23, has none: 012's scenes.
  Nothing of it is on in PPSSPP-compatible mode.
- **Near plane** (`nt_near_plane`): 012's camera cuts off everything nearer than 1 m (camera object +0xC4; +0xC0 = {fov, near, far, aspect}). NT films faces from 0.64 m, so Bartz's and Kuja's
  heads were open when they bowed. 0.25 m while an NT scene is shown (intro shots; scripts 1200 / 1210 from phase 4 on), then the game's own value again.
- **Parts shown** (`.shots` chunk `PART`: script, tick, bone, shown): NT parks weapons it doesn't use 10 m under the ground. Two recipe keys turn that into 012's parts: `joined`
  (Gabranth's joined swords, victory frames 0-38) and `left` (Shantotto's defeat: she is taken away, a small figure of her stays). The model reads the table of shown parts (model entry +0x10C, 3 bytes
  each: bone, shown, alpha; +0x8E of them) in `FUN_0886A180`; `nt_parts` changes it only for that call, so the game's own state stays.
- **Weapons shown** (`named`, `bare_frames`): NT's `rtm/<scene>/*.bin` and `.gepk` name the items of a scene (`w_xxx_NN`) and it shows no other. In a part of a scene that names none of the fighter's own, 012's weapons are hidden (`PART`) and put 10 m under the ground (012's table of shown parts doesn't have Jecht's sword).
  Bartz has none in any scene; Vaan none in the vs pose and defeat; Exdeath, Jecht, Zidane none in the intro's first part. Where NT has one, 012's others are hidden (Bartz's copied axe). `joined` and `left` go before that.
  While all are hidden, the timeline's `effect` events start nothing (`nt_effect`, camera.cpp; offline only, effects draw from a shared random sequence): Bartz's fire of a copied weapon.
  A timeline's `summon_object` event brings nothing out in any NT scene (`nt_summon`, offline only): only Yuna's 1200 has one, 012's aeon behind her.
- **`summon`** also carries props with several bones: Bartz's eight chocobo feathers in the intro's second part (`light`: drawn with 012's models too).
  `PSPRECOMP_NT_SCENES_LOG=1` prints which parts 012 itself shows.
  A weapon is placed by the part that sits on the hand alone (`Slots.rigid`): its tassel hangs as retail's does, and counting it turned Zidane's blades 20 degrees.
- **`scene_rides`** (recipe: 012 bone, (012 bone a, 012 bone b, NT bone)): goes half with a, half with b turned as the NT bone is. NT skins Cloud's pauldron half to the chest and half to the
  upper arm (`bone_329`, `bone_300`); all on 012's `l_clavicle` it covered his face, all on the chest it slid off the raised shoulder.
- **`scene_strand`** (recipe: 012's bones, NT's first bone): Zidane's tail. NT's has 13 bones, 012's 3, so in the scenes each gets three joints (`joints.py`, as the fingers) that lie on
  NT's curve. In a fight they rest on 012's bones, whose bends are spread `soft` metres to both sides (`_strand`). The tail has to lie with its middle on the bones: 5 cm under them every bend was a dent.
- **`camera_stays`** (recipe, script: first frame, end, field of view, place): in these frames the camera stands where it is in frame `place` and turns with the body (`Retarget.stay`). In Golbez's victory NT's follows his dragon, which 012 has not: the picture was empty.
- **`item`** (recipe: NT package, script, frame it is gone from): something NT's scene has beside the fighter, Tidus's and Jecht's blitzball. `add_item` puts it in the model as a part of its own (`nt_item`) on a new bone with rest size 0, so only the scene's motion shows it; `item_track` reads its way from NT's scene (clips with the item's bones). 012 has the ball as an effect (`P_TEN100_BLITZBALL_BODY`): starting that would change the game's state.
- **Effects during the hold**: the game's effect tasks run on for the shown fighter (`kEffectTasks`, framerate.cpp), else Kuja's glows stood still beside his moving orbs. Recipe `paint` colours
  weapon pictures (his orbs are ice blue, their colour in NT comes from the effect).
- **Joints NT doesn't drive** (version 25). 012's helper bones round elbows, shoulders and hips stand still unless a motion turns them, so bent arms pinched. `Retarget._helpers` fits, from
  012's own motions, how each one follows its limb (1 to 6 degrees off) and writes them into NT's.
- **Hands**: 012 has one bone for the four fingers and one for the thumb, so fingers always close as one piece. `_finger` turns them so that their mean curve lies on NT's. The mesh
  rests in 012's grip, so the rest curves are needed: `hands.REST`, from each built model's `grip_rig.json`; make it anew when the grip fit changes. The turn of a wrist is shared with the
  forearm, but a small ring or bolt at the cuff goes whole with one of them (`fit.hard_pieces`).
- **Held weapons** (`_grip`): placed by the palms, by the hand NT has on them; two-handed ones are laid through both palms. Before, they kept NT's place over 012's shorter arms, so Kain's
  spear missed his hand. Jecht has no sword in his victory and "vs" pose on purpose.
- **Cuts inside a clip** (`jumps`): some NT camera clips hold two shots. Unmarked, the picture between them was blended.
- **The trembling was the zoom.** The render thread is up to a frame behind, and the zoom of NT's changing lens was read when a list was drawn, not when it was made. Each list now carries
  its own (`GePendingList::fov_k`, `ge_fov_list_scale`). `PSPRECOMP_VP_LOG=1` prints every camera drawn.
  The zoom is worked out after the camera update (`g_nt_fov`), not in SetEye: 012's own script changes its field of view between the two (first 24 ticks and last one of the quick intro),
  which drew NT's up to 30 % too long and then let it snap back.
- **Cloth NT doesn't drive** (version 26) stands as in 012's idle in every scene, then the springs swing it. Taken from the first frame of 012's own victory or defeat it was splayed for another
  pose: Exdeath's back skirt stuck through his cape.
- **Capes in the scenes** (version 28, `drape.py`): cloth, worked out while the mod is converted. The springs' limits count from the chest, so in NT's bowed and kneeling poses 012's chains held a cape
  out like a board whatever their settings. Now each cape is a sheet over its chains (`mant` bones), fixed along its top, that falls on NT's own body and on the floor; the bones get its shape as keys and
  the runtime leaves its springs off them (`.shots` chunk `HELD`: count, bones; `nt_springs`). It is the same with 012's models and on both sides online, and costs the game nothing.
  - **Rest shape**: a built cape doesn't lie on 012's bones (NT models Bartz's blown back). `capes.py` has each one's measured middle lines; make it anew after a change to a body's fit:
    `python3 -m ntmod.drape <disc> <mod folder>...`. Without a row there the cape hangs along 012's bones.
  - **Its top** goes with the nearest bone NT moves, or with the chest where it is below the hips' height and would hang from a collar bone: Golbez's raised arm swung it a metre out before him.
  - **The body it lies on** (`Retarget._body`) must not hold NT's own cape, what hangs from the chest below the hips, or hair (the Onion Knight's plumes held his up). Down on the knees skirts are left out too.
  - **After a cut** to another pose (`leaps`) the body comes from standing to it first and the cloth comes to rest on it; none of that is shown.
  - **Stiffness** (`SHEAR`, `BEND`): 0.3 / 0.12 let a cape stand up by itself like a shell. `WIDE` keeps a soft one from twisting into a rope.
  - A bone keeps its length where cloth folds up on the floor, so there it is laid flat.
  - `PSPRECOMP_NT_CAPES=0` gives the springs back. Skirts are still theirs, and can show through a cape.
- **Cuts between poses** (chunk `CUTS`): there the springs that still run get 60 rounds to settle before the picture is shown.
- In NT's scenes the cape's pull is straight down (`nt_springs`, camera.cpp): the saved direction only turns with the actor, and NT turns the body itself.
- Bartz's cape needs `loose_from: wep16, wep17` in his recipe: retail draws his only in EX, as weapon parts, so NT's had been stiff on his chest. `loose_from` is per NT package: his red
  outfit needs its own. `swing` (parts): NT's cape flares out past the reach of 012's chain, so its hem had stayed on the chest and stood out like a board when he bowed.
- **Finger joints** (`joints.py`, version 27): 012 has one bone for four fingers and one for the thumb. The models get three per finger under those: the scenes' motions
  move them, and `curl.py` in 012's own motions (recipe `hand_reach`: how far an empty hand may open, Garland 1.0). 012's own models get the bones without skin, so a motion's bytes are the same for both (online). Up to 113 bones (Bartz), the game's limit is 128.
  `hands.py` holds where each model's finger joints and tips lie at rest; after a change to the grip fit make it anew from fresh builds:
  `python3 -m ntmod.hands <mod folder>...` (reads `grip_rig.json`; Lightning has none, her rows stay). Straight tips in that table closed every hand about 40 degrees too far.
- **Summons** (`summon.py`): Yuna's Valefor is part of her model and shown in her scenes only, with the NT models only.
- **Effects** (`effects.py`, recipe `effects`, version 29): Exdeath's rift with its sparks and flash, Cloud of Darkness's smoke and flash in the defeat. They are flat cards in the
  fighter's model on bones of size 0, shown by the scene's motion only. Place, turn and time come from NT's records in `Event_<scene>.bin` (`EV_<name>`; the rift is on bone 21), the
  pictures from the scene's `.gepk`. NT's particle programs are not read: growth, sparks and smoke are written by hand after the reference clips. The see-through rims need the `.face`
  row "soft", which 012's own models don't have. `scene_events` pins a scene's NT event where the best-view pick is wrong (Exdeath: 30100, which goes on with the rift).
- **Zidane's braid** (`scene_braid`) hangs down or lies on his back. **Yuna's dress** (`scene_dress`: bone, axis out of the cloth, depth, lift) spreads on the floor when she kneels;
  `scene_hems` gives a costume two more bones for the hem on her shins, which a fight leaves at rest.
- **Forearms** (`_forearms`, version 26): NT spreads a hand's twist over three bones along the forearm, 012 has none, so the skin blended up to 150 degrees at the wrist and went flat.
  In the scenes the forearm takes half of it, 45 degrees at most; the hand's place and turn stay. 012's own motions (fights) keep the whole twist at the wrist.
- **A fighter NT takes away** goes under the ground there, the weapon's bone does not (Exdeath's defeat): it is put away with him. Shantotto's held staff is `wep1`; `wep0` is her EX scythe.
- **Sounds and words** (`ntmod/sound.py`, format in its head; runtime `nt_sounds_step` in camera.cpp, `psp_audio_play`): played on the drawn scene's clock, beside the game's own mix, so nothing
  in the game's memory changes. While they are on, 012's line starts silent (`nt_line`), its caption shows NT's words, and its pose sounds are left out (`dissidia_nt_quiet`). Both NT languages are
  in the file; System > Voice Language picks one, the words are always English. Steps always sound like stone. **Offline only**: online 012's line stays for everybody.
  - The quick intro's motion has no line in NT: it borrows the long intro's last one. In the "vs" shot after a long intro it is left out, else he says it twice.
  - The enemy's pose already runs unseen during the player's shot and starts anew for his own: his sounds count from there.
  - NT's sounds are mastered to full scale: played at 0.8, and the mix is rounded off above 22000 while one plays (`mix`), else the victory music clipped.
  - `PSPRECOMP_NT_SOUNDS=0` = off, `PSPRECOMP_NT_SCENES_LOG=1` prints each one, `PSPRECOMP_AUDIO_DUMP=<file>` records the mix (it appends: delete the file first). A test's voice language comes
    from its settings file (`BT_VOICE=jp`), not from `PSPRECOMP_VOICE`.
- Check after a change: a Battle Replay with an NT fighter must end with `[REPLAY] over at frame N of N` with the scenes on (`PSPRECOMP_REPLAY_PLAY`, [battle-replay.md](battle-replay.md)).
  `PSPRECOMP_NT_SCENES_LOG=1` prints the drawn camera, `PSPRECOMP_NT_SCENES=0/1` overrides the setting.

## Outfit sets: G1M 2 or 3, not both

Most NT packages hold two variants of the outer pieces (G1M 2 and G1M 3: helmet, torso, hips, arms with nearly the
same vertex counts). Loading both draws two outfits in one (Garland's body looked wrong; Warrior of Light's z-fought).
`recipe['g1m']['extra']` names the extra G1Ms; parts are numbered by their place in that list (first extra = 100s,
second = 200s), and `drop` applies to G1M 1's parts only (a `drop` of 2xx never did anything). To compare the sets:
`NTMOD_G1M_EXTRA=2` (or `3`, `2,3`) overrides the list for one build.

## Hair tint: the right texture

`recipe['hair']['texture']` is the picture the hair tint scales. The survey's draft picks the texture of the biggest
hair-card part, which is not always the hair: on Onion Knight it was texture 0, his helmet plume and fur (white in NT
and 012), and the tint turned them brown; his hair is texture 25. Check the hair-card parts' textures in the survey
table (several textures = the biggest may be a plume, fur or a cape).

## Hands and weapons (every recipe)

- **Hand turn** (`fit.hand_roll`): the body fit maps each NT hand by its knuckles (the finger chain roots) and its thumb
  root onto 012's `fing3b` / `fing1a`, not only by the forearm's direction. NT's rest hands are turned against 012's
  about the forearm, and the shortest-arc match kept that turn: Squall's fist closed over the top of his gunblade's
  handle instead of round it. The build logs `<side> hand turned N deg`.
- **Retail hand pose** (`_grip_to_retail`, every recipe with `grip`, both hands, 17 Dec): 012 has one bone for the
  four fingers (`fing3b`) and one for the thumb (`fing1a`), and its motions only turn those. So the NT finger joints are
  bent until, at rest, the NT fingers and thumb lie where retail's mesh is; every motion then closes both hands the
  same way, round the weapon or relaxed as retail's are. Fingers: one bend per joint (knuckle, middle, end) shared by
  the four; thumb: a free turn at its root plus a bend. Each is the pose with the least mean distance between the NT
  and the retail vertices on that bone, both ways (a search, 16 -> 1 deg steps), in GMO space after the body fit.
  Log: `grip LeftHand: retail pose copied: fingers [k, m, e] deg (before -> after), thumb turn [x, y, z] bend b (...)`.
  Kain: the held thumb went from 38 deg off retail (pointing back at the wrist) to 2. `grip['adjust'] = {hand:
  {'fingers': [k, m, e], 'thumb': [x, y, z, bend]}}` is added on top (degrees); `grip['fit'] = False` or
  `NTMOD_NO_GRIP_FIT=1` brings back the fixed bends below.
  The fitted joints (GMO space, after the adjust) go to `<mod>/grip_rig.json` (`{model file: {set: hd | hd_<costume>,
  hands: {palm, adjust, fingers: [[joints]], thumb: [joints]}}}`); the Studio's grip editor (`studio/grip.js`) bends the
  shown model about them with the same maths and saves `<mod>/grip.json` (`{set: {hand: adjust}}`), which `nt_mod.py
  install` reads before the build (`recipe['grip_adjust']`) and keeps.
- **fx_shaders**: `nt_mod.py install` merges the mod's lit draws into `<mods>/fx_shaders` and then deletes the mod's own
  `install/fx_shaders`: the runtime reads only the shared folder, and the copy counted as a second version of every
  shared file ("conflict" on every NT mod in Settings > Mods).
- **Finger curl, the older guess** (`_curl_fingers`, with `grip['fit'] = False`): `grip['fingers']` / `['thumb']`
  degrees, only on the hands that hold a weapon in the rig (a `wepN` part on an `r_wep*` / `l_wep*` bone,
  `_held_hands`; `grip['hands']` overrides). The palm side comes from the bones (thumb x fingers on a right hand, the
  reverse on a left), not from the hand mesh's thinnest direction, which a glove's cuff turns sideways.
- **Thumbs** (`_thumbs_to_retail`, the hands the pose copy left out): each NT thumb is turned about 012's `fing1a`
  joint to point where retail's thumb does. A turn over 75 deg is left out (no thumb-to-thumb match: Onion Knight's
  gauntlet).
- `'retail_hands': False` (Lightning's recipe: her hands were fixed by hand first) leaves out the hand turn, the thumb
  turn and the bone palm side, so her hands build as before.
- **Checks in the build log**: `hand check r_hand: NT vs retail fing3b N deg, fing1a N deg, past the wrist ...` (the
  finger / thumb vertex centroids from the hand bone, and forearm weight past the wrist). `NTMOD_HAND_DUMP=file.npz`
  saves both hands' vertices for a plot.
- **Weapon placement**, after `fit` / `best` and `match_length`, for weapons on a hand bone (`*wep*`; holsters, wings,
  capes and Garland's chain bones are left as fit put them):
  - `Slots.tilt_align`: turned about the grip up to 20 deg to the turn nearest the retail weapon (bent weapons such as
    the gunblade sat 10-13 deg high); kept only for a 10% better match, and not where the shapes differ (match > 0.15).
  - `Slots.grip_align`: moved across its length so its cross-section at the bone sits where retail's handle does
    (the NT axis runs through the bone, retail's handle lies in the palm 0.03-0.07 off it); not where either weapon is
    > 0.1 from the bone or the two sections are > 0.15 apart. A low-poly shaft has vertices only at its ends (Kain's
    lance: 0.75 from the bone to a vertex, 0.015 to its axis), so the distance and the section there are its axis line's.
  - Turn either off per recipe with `weapons['tilt_align'] = False` / `weapons['grip_align'] = False`.

## Loose bones: what the game swings (every recipe)

The fit gives an NT vertex only the core bones and fingers; NT's own cloth / hair / cape bones were folded into their
parents, so those pieces moved rigidly. Retail rigs swing or bend many more bones (capes `mant*`, `cloth*`, skirts,
hair, tails, ribbons, fur, wings, belts, shoulder pads, toes; survey: every fighter has some).

- Body (`_loose_weights`, after the fit): only vertices that NT weights to its own extra bones take part (faces and
  skin keep theirs). A connected piece of the mesh (a hair card, a coat flap) goes over whole or not at all: when a
  third of those vertices are within 3.5% of the rig's height of retail vertices on extra bones, each vertex takes the
  blend of its 4 nearest such retail vertices' weights, in proportion to its NT share on extra bones (top 4 bones
  kept). Retail's twist helpers (`*arm_help`) are left out: the fit's forearm share does that. NT's ToeBase share goes
  to `l_toe` / `r_toe`. Off per recipe with `'loose': False`. The log: `loose bones: N vertices in P of Q pieces onto
  B retail bones (...)`.
- Body, the rest (`_chain_weights`): hanging vertices of pieces that failed that vote (NT's cape / coat / sleeve is
  longer or wider than retail's: Firion's and Golbez's capes, Kefka's cape) go onto the nearest segment (bone head ->
  child head) of a retail extra bone retail skins vertices to, within 12% of the height, blended with the bone's parent
  near its head and its child near its tail, by their NT share on extra bones; not when a body bone's segment is
  nearer (Tifa's bangs stay on her head, not on her back hair's chain). Off per recipe with `'chain': False`
  (`NTMOD_NO_CHAIN=1` for a test). Log: `loose bones by chain: N more
  vertices (...)`. `NTMOD_LOOSE_DEBUG=1` logs the NT extra bones and the retail bones nothing landed on.
- Material maps (`prep.material_pic`): kind 2 is metal (blue) / smoothness (red: 0.9 on eye gloss, 0.2-0.6 on
  armour, 0.05 on capes; written turned round, as roughness), except on the skin shader
  (submesh name has `Sss`: faces, hands, eyeballs), where kind 2 is subsurface data. Read as metal / roughness it
  made the eyeballs mirrors of the sky (blank pale eyes on most fighters), so skin parts take only kinds 3 and 5.
  NT marks all of Kefka's cloth as metal, so its smoothness decides that it is cloth.
- Knees and elbows (v15): `motion.mend` leaves a limb's own bend alone. Taken for torn cloth, its weights were spread
  over about 25 cm on every fighter: soft knees, and Tidus's came out of his shorts.
- Weapons (v15): `'slide': (slot, ...)` moves a weapon along its own length to retail's (the fit centres a two-ended one
  on the hand); `'seat_handle': (slot, ...)` puts the handle end on end and in line with retail's, for two weapons the
  game joins (Gabranth's). A slot left empty on a shared picture is written first, so its blank stand-in cannot
  overwrite the picture (Bartz's swords were white).
- `_whole_capes` (v15, every fighter): a cape's hem next to the coat took the coat's bones (up to .97) and stayed behind when
  the cape flew. In a part that is mostly cape, such vertices take the weights of the nearest clean cape vertex.
- `motion.places` (v15, every fighter): `mend` and `settle` treat vertices at one place as a texture seam, but not where a
  left and a right limb only touch at rest: Zidane's boot tops averaged there, and a spike hung between them.
  One place = within 0.3 mm. A 0.01 mm grid parted vertices that lie together, they got different weights, and the
  Emperor's cape tore from his mantle when he was hit.
- `'skirt': [{'parts', 'bones': 'cuffs'}]` puts a dress on the bones of retail's dress (closest point on its surface).
  Ultimecia's rode on her thighs and shins, so a leg kicking back came through it and the train folded up.
  `'legs': 0.7` (her closed black gown, 3rd costume) gives the cloth that share of the legs' movement, left to right round the middle: a heel no
  longer shows through its back in attacks (part of the leg outside, mean of 320 poses: 5.5 % -> 3.3 %, torn edges 142 -> 27; 0.85 and more, or a wider
  gown on top, is worse). 012's strides are made for a dress open in front, so in a run a shin still pushes through: `'dye': True` gives the
  part of the legs hidden at rest the picture of the gown's outside over them, and it reads as cloth over a leg.
  The Emperor's pink hip cloth too (a thigh stood out of it at rest), `'out'` 2 cm further from him: his hip still showed in a run.
  `'tuck'` moves the body under it 2 cm in: the rest of his hip showed as a speck in a jump (102 of 426 checked poses, now 11, all but a few with
  his thigh lifted past the cloth, as retail's). Not the Onion Knight's: NT's cape hangs closer, it came through it.
  `'dye': 0.05` (a number = metres) paints what is left: the hips too, but only skin straight under the cloth within that distance (295 triangles).
  Filmed in idle, run and five moments of a jump from three sides: no hip shows. The purple flecks on the cloth are in its picture.
- `'straight': [{'part', 'x', 'z', 'y': (from, whole at)}]` hangs down a cape NT models with its points blown out and back
  (the Emperor's two other outfits); retail's motion spreads it, and spread twice the points curled up.
- Golbez's cape: `wrap` has `'neck': ((x from, to), (y from, to))`, its edge at the nape on the chest. On the shoulder
  pads it slid down his back when they tilted.
- Faces stretched in motion (Cloud of Darkness, the Emperor's default outfit): NT's face has bones of its own (eyes,
  mouth), so the loose-bone pass (`_loose_weights`) took the face for a hanging piece and put it on retail's hair bones.
  The face part, the lid caps and every skin-shader part (`Sss`) are now kept off it, and so are small pieces lying on
  the face (eyelash cards inside the hair mesh: CoD's swung out of her eyes). The build log says how many.
- Chains NT folds where retail spreads (`_repose`, recipe `'repose'`, Ultimecia's wings): NT keeps the wings folded
  down at rest and retail's wing bones swing them from that start, so in motion the lower wing stayed on the body and
  stretched into curtains ("only half moves"). Each spec turns the NT chain root -> `mid` onto retail's `g0 -> g1`
  and the rest onto the way retail's mesh on `g1` runs, and puts the vertices' NT chain weight onto `g0` (root half)
  and `g1` (the rest), over the loose-bone pass. Log: `repose bone_400 -> l_wing1b / l_wing1a: ...`.
- Eyes see-through with live lighting on: the eyelids (body material 0, clear where the eye is open) are drawn
  first, and the FX shader path skipped the game's alpha test, so the clear texels wrote depth and hid the eyeball.
  The FX epilogue (`psp_fx_manifest.cpp`) now runs the GE alpha test.
- Eyes that never blinked (Firion, the Emperor, Onion Knight, Cloud, Sephiroth, Zidane, Kuja, Tidus; Jecht's right
  eye): `face.rewrite_rig` matched only TexAnm groups named `left` / `right`, but retail also names them `EYE1` /
  `EYE2`, `EYE` / `COPY` or a single `EYE`. It now takes any eye group on the face texture (left first, at most two),
  maps every retail pattern cell by its name (DEFAULT/OPEN/ANGRY/SMILE and gaze names = open, CLOSE/SHUT, PAIN, DOWN;
  a BLINK's first cell is closed; others by the nearest named retail cell) onto four lid steps (open, half 50 %,
  pain 60 %, closed), and leaves other groups (Cloud's `WEP`, Vaan's `tue`) as they are. Two eye groups get a
  sheet each (`_01a`, and a copy `_01b` the build adds: the game finds `source:` by texture file name, extension
  ignored); one group gets both eyes in 512-wide cells. LIP points at a clear 32x32 spare cell. Log:
  `TexAnm rewritten: 0_EYE1 open/pain/closed, ...`.
- One eye half shut (Zidane's opening line, Firion): ANGRY was a lid step of its own (42 %), but retail's ANGRY and
  SMILE pictures move only the brow, and Zidane's second eye uses its open cell for ANGRY. Both are the open lid.
- NT cloth-bone parts (G1M mesh group cloth kind 2, e.g. Yuna's sleeve cords): a palette joint without the high bit
  is one of the part's own layer bones (`clothbone_N`, appended after the base skeleton), not a base bone. Read as a
  base bone it landed on a finger (bone_26 / bone_32), so the cords followed the hand and stretched across the body.
- Weapons (`Slots.loose_bones`): an NT weapon piece lying on a retail piece hung on its own bone (Squall's gunblade
  chain on `chain`) goes onto that bone.
- NT cloth-sim parts (G1M mesh group cloth kind 1, NUNO: Kain's traveller head-wrap tail, arm and hip cloth, CoD's
  and Terra's cloth): NT's own cloth sim moves them, so their skin weights (control-point data read as bones) sit on
  the head or body, and the loose-bone pass, which only took vertices NT weights to its extra bones, left them rigid.
  Now they take part whole (`prep.part_meshes` sets `m.cloth`; `_loose_weights(cloth=...)` gives them share 1), and
  in the chain pass they go onto the nearest retail swing segment even when a body bone is nearer (the tail lies on
  Kain's back). Log: `loose bones: N vertices of NT cloth-sim parts take part`.
  Tried and dropped (17 Dec): keeping vertices that lie on retail's body surface off the swing bones (for Terra's
  skirt, which takes part of her cape's chain behind her hips) pinned Firion's and Bartz's capes to the body; joining
  coincident (UV-seam) vertices into one piece merged lash cards out of the small-pieces-on-the-face test (stretched
  faces again); a piece going onto a chain only as a whole halved Gabranth's and Firion's cape chains.
- Regions (17 Dec, `_anchors` / `_retail_regions` / `_may_take`): a vertex takes only the loose bones of the body
  region it hangs from. Its region is that of the first canonical ancestor of the NT bone that swings it (head, an
  arm, a leg or the torso; clavicles and neck are torso); a retail bone's is that of its first core ancestor. A
  limb's piece takes only its own limb's bones (Jecht's pants hang on NT thigh twist bones and his feathers on a
  thigh chain: they had gone onto retail's hip cloth, so the leg moved out of them; Squall's pants tore at the thigh
  the same way). A head piece takes the head's bones and torso bones named `hair` / `turban` ('torso hair': Kain's
  turban tail and back hair hang from his chest), not the cape's (Terra's ponytail strands lay over her cape and
  took its bones). A torso piece takes any but the head's (Terra's cape on her ponytail's). A hip piece takes the
  hip's and the legs' (Tidus's chain hangs on `r_femur`), not the chest's: the Emperor's front tabard took his cape's
  edge bones `l/r_mant1a`, which his moves fling out wide, and flew apart in flat shards. A limb vertex inside a
  piece taken whole goes only when its own limb's retail vertices are within 4 x the vote distance. A piece left
  with both head and torso bones keeps its main region's (`_one_region`; log `... kept to one`).
- Capes (`_chain_weights`, `_smooth_cloth`): an NT cloth-sim vertex hung from the torso has no reach limit on the
  chain pass while a chain segment is nearer than the body (NT capes flare out behind at rest: Kain's traveller
  cape's lower half lay past the reach, stayed on the chest and tore off its top). A childless chain bone retail
  skins no vertex mostly to (weight > 0.3) gets no segment. A cloth piece goes on one family, the cape's bones or
  the turban's / hair's, chosen before its vertices are (v17; log `a cloth piece of N vertices kept to ...`): the
  middle of Kain's traveller cape lay nearest his turban tail's bone, `_one_region` gave it back to the chest, and
  `lean` turned only the rest, so it stood out as a box at his waist. Touches Kain's 3P, Firion, Cecil's 3P and the
  Emperor's 1P only; the other models come out byte for byte the same. Afterwards the weights of cloth-sim vertices on loose
  bones are averaged with their cloth neighbours' (4 passes, UV-seam copies as one; the body's weights stay out,
  or Kain's hip ran down his tail). Log `cloth weights smoothed: N vertices`. `NTMOD_NO_SMOOTH=1` skips it.
- Recipe `'hang'` (`_hang`): a part turned rigidly about its top (its vertex nearest the bone's head) to lie along
  retail's piece on that bone, then skinned to it, its top quarter (by height) fading from the weights of the mesh
  each vertex lies against (Kain's traveller turban tail, from his turban's knot: turned about `b_turban`'s head at
  his neck it slid off the knot). `'turn': False` keeps it as it lies (the Emperor's back hair on `b_hair2`; his
  front locks hang on `f_hair`, where retail's are).
- An NT cloth part hangs from the region most of its vertices do (Golbez's cape top lay on NT shoulder twist bones,
  counted as his arms', stayed on them and stuck out with them). On the chain pass an NT cloth piece half on loose
  bones goes whole, nearer body bones or not (Terra's alt sash tip stayed on her hip). Log `... taken whole`.
- Recipe `'retail_skin'` (parts): weighted as retail skins the place they lie, the 4 nearest retail vertices' blend
  (Tidus's right-thigh flap, NT cloth on his hips, took retail's 22-vertex chain off that thigh and swung off the leg).
- Recipe `'rigid'` (parts, or `{'part': N, 'bone': B}` for only its pieces mostly on B): each connected piece on its
  vertices' mean weights, so it moves solid (Jecht's pauldron bent with his arm in his idle; Tidus's thigh flap and the
  Emperor's tabard stretched). Log `rigid: ... N pieces`.
- Recipe `'anchor'` (part -> region): the region a part hangs from, for _may_take. An NT cloth part otherwise takes
  its majority region only when that is the torso, hip or head (Terra's alt sash, mostly on NT thigh bones, lost her
  hip sash bones r_cloth*).
- Recipe `'ride'` ({part: cloth part}): an ornament takes the weights at the closest point of the cloth it lies on;
  small pieces move rigidly (red Warrior of Light's beads sank into his apron, Ultimecia's hem fur floated).
- A weapon slot the retail model leaves empty (Exdeath 3P's hip sword, second weapons in the `_a` / `_w` files) stays
  empty.
- A cape that has its own lining must not be in `'double_sided'`: the two backs flicker in blocks (the Emperor's EX).
- Recipe `'attach'` (parts): a part's top 15% fades from the weights of the mesh it touches (his cape, from his
  shoulder mantle). A vertex that lies on that mesh (under 1 mm) takes its weights unchanged.
- Recipe `'carry'` (NT bone -> canonical): moved by that bone's map in the fit (Golbez's pads, on NT's chest bone,
  rode the spine). Recipe `'chest_fit'`: torso vertices near each shoulder move by the gap between the spine-carried
  NT shoulder joint and retail's, fading over the neck-to-shoulder span (Golbez's shoulders sit ~9 cm higher on
  retail's chest; his own sank under his arms). An affine of the whole chest onto those points threw the long cape
  panels far out.
  Neither is used now: on Golbez they opened a gap between his shoulders and pads.
- Recipe `'girth'` (`{'Arm': 1.25, 'Shoulder': 1.25}`): the fit stretches each limb segment to the game skeleton's
  length and leaves its thickness; a segment stretched much (Vaan's upper arm 14%, the most of the cast) looks drawn out
  without it. Per package: his sleeved costumes do without (thicker sleeves pulled the cuffs open at the elbow).
- Recipe `'shoulders'`: skin and clothes within 10-18 cm of the shoulder joint weighted as retail skins that place
  (collarbone, `*_arm_help`). NT's shoulder bones all count as the upper arm, so a raised arm took the whole
  shoulder with it and looked long and thin at its root (Vaan's opening line, hands behind his head).
- Vaan's gauntlets (main costume) are half tubes, open along the inner arm, in NT and in 012 alike: nothing is missing.
- Recipe `'cutout'` (textures): drawn cut out by their alpha (CoD's body markings: opaque, their grey ground lay in
  blocks on her skin). `NTMOD_PARTS_DEBUG=1` logs each part's shader, texture and see-through share.
- `NTMOD_FIT_DUMP=X.npz` writes one file per fit (X.npz, X.1.npz ...), each with its package path (`pkg`).
- Position range (`charmod_gmo.widen_ranges`): a skin wider than the rig's range (a wing, a cape) widens it by the same scale
  on all three axes. The game reads the x scale for every axis: per-axis scales stretched the body off its bones (feet under
  the floor, hands off the weapon), while tools that decode each axis by its own scale showed nothing wrong.
- Recipe `'bone_map'` (`_bone_map`): an NT chain (the bone and all under it) onto one retail loose bone, faded in
  below that bone's head; for a strand inside a piece too big to go whole (Ultimecia's side strands, in her hair's
  one piece, nearer her chest than retail's `l_hair` / `r_hair`). Log `bone map: bone_420 -> l_hair, N vertices`.
  `'fade': 0` maps the whole share, with no pivot fade (Golbez's cape comes round his shoulders to the front on NT's
  upper-arm twist bones bone_300/301; on retail's pad bone his arms slid out from under it).
  `'front': 0.01` (`_over_front`): the strand is laid that far (m) in front of the chest and hangs from there. NT rests Ultimecia's strands 2 cm in front of her spine line, inside the body, whose
  surface is at 9 to 18 cm, and its cloth simulation over ten bones brings them out; 012 has one stiff bone each and its own strands lie at 14 to 19 cm. They went through collar and dress in every pose.
- Recipe `'cards'` (texture -> tint): other hair-shaded textures drawn as hair cards, cut out by their alpha.
  Jecht's beard (texture 0: fine strands) was drawn opaque, a black block. `cards`, `bone_map`, `tex_gain` and `pin`
  are per package: an outfit (`cast.OUTFIT`) gives its own (Jecht's 2p beard) or none.
- Weapon chains (`Slots.loose_bones`): after the vertex match, a piece touching a moved link takes its bone when it
  is the same size as a link or lies mostly nearest that bone, link by link. Jecht's had one link left on the hand
  (nearest the blade); Squall's lower links and charm lay past the end of retail's shorter chain.
  `NTMOD_WEP_DEBUG=1` logs each piece.

- Garland (23 Dec, replaces the 17 Dec note): NT's sword item is one weapon, 4.37 m to retail's 4.43 m: blade, a long
  shaft with vertices only at its two ends, and a red plume past the pommel. An earlier pass took the shaft's gap for a
  second blade and cut shaft and plume off, so his hand sat on the guard. Now slot step `('hold', slot, item, bone, hilt
  slot)` (`Slots.hold`) places the whole weapon by its grip point on the hand bone, blade in `slot`, the rest in the hilt
  slot; the shaft stays on the hand (`_held`), the plume on the chain bone. `('rod', slot, hilt slot)` stretches the
  shaft over retail's chain rods. `('like', a, b)` puts a where retail's a lies against b.
  When he splits it in two (wep6 right, wep7 left), NT's `w_one200_01` is the sword without the piece `w_one200_02` (version 20;
  before, the right hand kept the whole sword). Hilt slot False = the item's own hilt is left out (wep0 is drawn already).
  `metal` 0.8: NT's albedo is a pale silver that NT's metal shading darkens to gunmetal.
- Golbez's EX Mode: `coil` winds an NT item along a path round the body (`tools/ntmod/coil.py`): NT's Shadow Dragon `w_for200_00`, head on his left
  shoulder, as in 012; NT itself has no wound pose. `hue` turns one colour range of the outfit into another (his gold lines purple). Both are recipe
  fields for an `ex` section (`hue`: span, new hue, picture numbers or None for all). `colours: '1p2c'` puts another NT colour set's pictures on an
  outfit; NT often numbers the pictures of a colour set anew, so they are matched part by part (`build._colours`). To film a burst: EX Mode for the player, then `exburst cpu` (`exburst player` shows the foe's burst).
- EX Mode forms that NT has as an ordinary outfit or item (012's sections rendered beside NT's outfits, 28 Dec): Warrior of Light `3p1c` (012's
  second costume: `3p2c`), Garland `2p1c` (white cape), Exdeath `2p1c` (second costume `2p2c`), Firion `1p2c` / `2p2c`, Shantotto `1p3c`, Gabranth's
  helmet `w_dlc120_03` (`_04` is it broken). NT has nothing for Ultimecia's (mask, red horns, white wings) and Jecht's (Final Aeon).

- 23 Dec, version 9 (all recipe keys):
  - Weapon pictures: 012 has fewer weapon textures than NT, and slots that share one all show the last picture written.
    `weapons['one_sheet']` packs the items' pictures on one shared sheet; an item with several pictures gets one by
    itself. The build log warns: `weapon slots ... share texture ...`.
  - `wear`: a G1M of another package worn on the body, or `(path, bone)` for an item made at that bone's origin.
  - `hard_wrist`: the glove cuff turns with the forearm, not the hand (Gabranth). `retail_skin` parts may be
    `(part, y0, y1)`: only the top, fading in from y0 to y1 (Garland's cape).
  - `hang` with `nt` and `chain` for a strap inside a bigger part (Cloud's Advent Children belt end).
  - Costumes without their own `tint` take the main costume's hair colour: give one when the hair differs (Edea: black).
  - Lashes keep 4 steps of soft alpha on the face sheet (`face.sheet_palette`); the mouth markers stay exact.
  - `cloth_smooth`: passes that smooth the weights of a recipe's cloth (default 4). Kuja's Trance skirt (`cloth` [13], 30)
    stretched into flat sheets between hip and cloth bones; Yuna's sleeve lining came through at the elbow (24).
  - An outfit gets `{}` for every key in `_PACKAGE_KEYS` it does not set: read such a key with `or default`.
  - EX forms in game: `train 5 1` (EX gauge full, needs PSPRECOMP_TRAINING=1), `tap R+SQUARE 250`, then part shots.
- 23 Dec, version 10:
  - The shut eye (`ntmod/lids.py`). The face animation swaps pictures and moves nothing, so NT's eye shells are replaced
    by a patch over each eye and half a centimetre round it, clear while the eye is open. Its picture is the face texture
    as it lies there, with the eye's paint (NT's dark rim) filled in from the skin around, so the lid has the skin's
    colour. The eye opening is where the eyeball shows from the front: the face mesh's own rim can lie tucked in behind
    the lids (Tifa: 1.65 cm against 2.4). The patch lies 1 mm over the eyeball and over the clear shell some eyes have on
    top (Zidane's is 4.4 cm high; it showed as white corners past the shut lid while pieces over 4 cm did not count).
  - The lash cards are in the model three times (`prep.close_lashes`): as NT has them, on the edge of a half shut lid and
    on a shut one's (no lower lashes there), turned 65 degrees at most and never into the skin. A cell is 64 rows of lid and three lash bands (`face.LASHES`), one of them
    shown. Upper lashes inside the hair mesh are found by their mirror image on the other eye (`build._lash_pairs`:
    Kefka, Cloud, Kuja, Cloud of Darkness, the Sage); left there they stayed up over the shut eye.
  - The eyelid texture's contents change with every blink, and shaders match a texture by its contents' id:
    `face.lid_ids` works out the id of every picture the animation can make, and the lids get one `lit/<mod>/lid<k>` draw
    with all of them. The shader leaves clear pixels alone.
  - The lids are drawn from texture-pack pictures of their own (`face.lid_pictures`, one per id, `install/textures/`): the
    game's size gives a half shut eye's lashes 14 rows, grey blocks close up. They are 2 times as wide and 8 times as high
    (`face.HD_LID`): at 4 x 4 the mip their width asks for blurred the lashes to bars. A band's picture lies one texel in from
    its edges, where the mesh samples it; drawn over the whole band, the lower lashes ended mid-strand. The lowered copies
    are 40 % shorter: NT's lashes point at the viewer, and full length on a lowered lid they were a black brush.
  - EX forms blink and move their mouths: their face sheets are named `_11a` / `_21a`, and only `_01a` was looked for.
  - The survey takes parts with equal vertex counts for copies and drops them, which also threw out things that are not:
    the red Ninja's face and mask, the Emperor's hair beads, a green lock of Cloud of Darkness' EX form, one of Kefka's
    and Squall's earrings. Check a new recipe's `drop` list: most of a real copy's vertices lie on a kept part.
  - `bind`: whole NT chains (wings, coat skirts) onto named retail bones, with folds (`build._bind`): Sephiroth's and
    Kefka's EX wings and coat were bound by nearness, half to the chest.
  - The palm (`build._palm`) is square to the knuckle row. From the thumb alone it was up to 51 degrees off, and every
    fighter's fingers curled slantwise.
  - EX Mode / second form sections are lit live like the main body, with their material map (`hd_ex<k>/1_mat.png`). Before,
    they had no normals and drew flat (every EX form, Cecil's Paladin).
  - `glow` in a form or outfit: light settings of its own (`hd_ex<k>/light.json`, docs/character-lighting.md). The Trances
    of Terra, Zidane and Kuja glow, each outfit in its own colour. NT's sparkles and light trails are not there.
  - Kain's spear hand: `grip['wrap']` = {hand: {axis (a point on the shaft and its direction at rest, GMO space), radius,
    motions {name: weight}, firm}} closes each finger round the shaft in the game's own grip poses, none of it inside, then
    the thumb (`build._wrap_hand`). `firm` False is a looser curl for his clawed glove. His cuff still gapes at the bent
    wrist; `hard_wrist` tore it wider.
  - Cloud's hands are closed round his hilt the same way, for the idle alone (with the guard and EX grips in the fit the
    fingers went through it in the idle); `wep` names the bone that carries the weapon when that is the
    other hand's. The rest pose there is the mesh's bind pose (`bind_worlds`): his bones by themselves stand otherwise.
    Squall's 2P hand stays open: his finger bone turns 10 degrees with the gunblade on his shoulder and 67 in a fight, so
    a hand closed for one goes through the grip in the other.
  - Black patches in hair with SSAO on were the runtime's (psp_screenfx.cpp): a fighter's hair cards occluded each other.
    A fighter now gets no occlusion from fighters, except with Character Shadows on Sharp.

## Cloth in motion: `ntmod/motion.py` (every recipe, 24 Dec)

A body can look right in the rest pose and tear as soon as it runs: Yuna's hem stuck to her legs, capes left half on the
body (Onion Knight, Cecil, Garland, Exdeath, Gabranth). The rig file holds the character's own motions, so the builder checks
them itself.

- `mend` (last step of `fit_body`): plays the rig's motions, finds the triangles whose edges stretch over 4 cm, and spreads
  the weights around them. Only cloth, hair and other loose bones are spread, never leg, arm, hand, head or foot bones
  (a first version spread the thighs and melted both legs together). Strips of one bone family within 3 cm move together.
  `NTMOD_NO_MEND=1` leaves it out; the log line is `mended: A torn triangles -> B`.
- `weld` (after `mend` and `settle`): border points at one place get one set of weights, so a border that two parts share stays shut in
  motion. Faces and hands keep theirs. Rigid and pinned parts (`rigid`, `pin`) are left out: they lie on the cloth. `mend` and `settle` do
  not bend them either.
- Check a built model: `python3 -m ntmod.motion --help` (from `tools/`). Compare with the retail file: retail's own cloth
  stretches too (Emperor, Sephiroth), so the count alone says little; look at the pictures of both.
- Needs `scipy.sparse.linalg` and up to 8 bones per vertex (`body.py` `limit=8`; 4 before).
- `lean` (just before `mend`): NT models capes blown back (Onion Knight's by about 40 degrees, Warrior of Light's 25), retail's
  hang straight at rest, and the game swings them from there, so NT's flew too high. A cape 8 to 75 degrees off is bent at its top
  to retail's line, seen from the side. Default: the `mant` bones; recipe `lean` names others (the Emperor's hair).
- Long hair modelled streaming out (Kuja) is first turned to hang as retail's with `repose`.

## Skin through clothes: `ntmod/layers.py` (every recipe, 24 Dec)

Vaan's vest and Lightning's armband and shirt back looked missing in game: skin stood out through them. NT moves helper
bones 012 lacks; the skin and the cloth on it were each folded onto 012's bones by themselves and parted in motion.

- `cover` finds, in NT's own shape, which layer lies on which (another part, same facing, within 3 cm). `settle` (after `mend`)
  gives both sides the same weights and spreads the change about 6 cm. Log: `layers: N contacts; through another in
  motion (over 2 mm): A -> B`. `NTMOD_NO_LAYERS=1` leaves it out. Test: `test_nt_layers.py`.
  Its search and its depth check run on the graphics card when there is one (`gpu.py`, `NTMOD_GPU=0` = never; test `test_nt_gpu.py`).
- Left alone: face, hair, lids, helmets, hands, pinned parts, left against right leg, and swinging cloth except a cape on its lining.
- The Emperor's `_805A`, `_806A` and `_809A` moves tear his whole body with or without it.
- A piece that floats off or streaks is usually on the wrong bone. An outfit model of its own with no bone lands on the hip (`pin` it:
  Ultimecia's headdress). Part numbers belong to one NT package: a form must not inherit them (`_PACKAGE_KEYS`; the Sage's robe rode on his hat).

## Weapon slots: who wears what (24 Dec)

- Slots with an equal retail mesh are copies: Firion's `wep10`-`16` are his hand weapons as he wears them. `('same', slot,
  original)` places the copy by retail's own move between the two. Fitting each by itself put a staff through his shoulder.
- A chain or tassel hangs on its own retail bone; NT's goes on it, turned to retail's rest direction, and is left out when
  the weapon's length is matched.
- An EX form whose retail weapons differ in size gets NT's fitted for itself (log: `form 1: its own weapons`); one with other weapons lists
  them: `weapons['forms'] = {section: slot steps}` (Onion Knight's Ninja and Sage, Cecil's Paladin). NT keeps a form's or a set's weapons
  under other names: `w_for101_01`, `w_thr102_04`, `w_for100_00_2p1c` (alternate designs). Compare shapes before saying NT has none.
- NT has no EX gloves for Tifa, no separate wings for Kefka: Tifa and Kefka have no `weapons` entry, so retail's stay.
- NT has no Lion Heart or Caladbolg either (Squall and Tidus `wep1`, their EX weapons): no slot for it, so retail's stays, and `weapon_hd` leaves
  pictures that are still retail's alone. Cloud's Ultima Weapon is NT's `w_sev100_00_3p1c`.
- **Each outfit's own weapon** (version 27): where retail's outfits carry different weapons, `weapons['costumes'] = {'3p': {items, slots, forms}}` (`weapon_sets`) gives
  the nearest NT design (Kain, Cecil, Garland, the Emperor, Warrior of Light's shields, Terra, Bartz, Cloud, Shantotto). Outfits whose retail weapon has the same shape keep the default.
- **Slots that stay retail's on a texture an NT weapon needs** (`('retail', slot)`, `_beside`): NT's picture in the upper half of the sheet, retail's in the lower, one sheet per outfit.
  Vaan: NT has only the first of his 18 weapons, and `wep14`-`16` share its texture.
- The fit tries both ends and two rolls and takes the nearest shape. On a weapon with a blade at each end, or a guard of two sides,
  the scores nearly tie and the wrong one can win (Kain's spear was upside down, Gabranth's joined swords end for end, Cecil's lance had
  its tassel on top): `('fit', slot, item, (end for end, 0 or 180))` gives the way. Compare each new weapon with retail's in one view.
- Exdeath's `wep1` is the ornament on his hip, not a sword: `empty`, NT's body wears its own.
- Bartz fights with his friends' weapons: the recipe reads theirs. `wep16` / `wep17` are his EX cape: hidden (`empty`) where
  NT's body wears one, retail's in the 2nd costume (`weapons['keep']`). A slot
  whose picture a kept part also shows moves to a material only weapons use (`weapons.weapon_spec`).

## Unfinished: eht110 (Laguna slot)

NT has no Laguna: he is one of the three veterans NT left out. NT's `character/p_eht110_*` packages are Rinoa, three outfits (all rendered 24 Dec):

- `1p`: her blue duster (texture 0) over a black top and blue skirt (texture 4). An older note here called texture 4 a Galbadian soldier
  uniform: it is not. `2p`: the white dress. `3p`: a tan coat with a star badge, blonde hair. All with the wings.
- The index also names weapons and effects for outfits 4 and 5 (`w_eht110_00_4p1c`, `e_eht1104p1c`), but no body: her Galbadian look is not
  in these files, so it cannot be put on Laguna.

The recipe (`cast.py` CAST['eht110'], survey draft) is kept but removed from the cast (`del CAST['eht110']`), so 012's Laguna stays retail.

## On a phone: the pictures as ASTC (26 Dec)
The NT pictures are 1024x2048 up to 4096x8192 PNGs. A phone unpacked each to 8-134 MB and uploaded it whole, which stalled the first second of a fight
(RP6: 100-350 ms at t = 0.2 to 0.45 s). As `.astc` with mip levels they go to the GPU as they are, about an eighth of the memory. Per mod:
`python3 tools/texpack_astc.py --astcenc .../astcenc-avx2 MOD/install/textures OUT` (all 27 models: 1082 pictures, 4 minutes on 12 cores, every one 6x6 at 40 dB or more),
then replace the phone's `mods/<mod>/install/textures` by OUT. Take the PNGs away: a `.png` beside an `.astc` of the same id wins.
Not for PCs or the Deck: their GPUs have no ASTC and would unpack it on the CPU. *Settings > Mods > Share Mods* does all of this by itself: a phone that
receives a mod makes the ASTC files as they arrive (`psp_astc_encode`, the same 40 dB rule; `loose-file-mods.md`).
Same app, same fight on the RP6: with PNGs stalls of 194, 373 and 174 ms at t = 0.24 / 0.38 / 0.51 s, with ASTC none after t = 0.24 s.
The first frames of a 3v3 fight are the first draw of the new fighters (26 Dec, 28 and 11 against 9 and 22):
- RP6: t = 0.01 s about 290 -> 140-180 ms, t = 0.11 s about 280 -> 205-250 ms. Deck: t = 0.01 s 203-225 -> 158-166 ms.
- What is prepared at start instead (`runtime/src/vk/vkgl_core.cpp`): the ray tracing driver is warmed (`RtAccel::warm_driver`), the scene buffers get
  the largest size seen so far (`rt_sizes_<id>.txt` in the shader cache, phones and the Deck), and a thread keeps 96 MB of GPU memory spare
  (`PSPRECOMP_VK_NOSPARE=1` turns that off). A big model's vertices are unpacked by several threads (`psp_par_for`; 65 -> 35 ms on the RP6,
  but the frame there is not shorter for it: 217 ms before, 230 ms after, 6 fights each).
- The partner's model file is read ahead of the fight (`psp_io_readahead`): from the Deck's SD card its 28 MB took 198 ms in the frame.
- No draw waits for the stand-in files any more (`psp_model_lod.cpp`): the first fighter drawn waited for the thread that reads the tables of all 228 `.lod`
  files; until they are read the full model is drawn. The commit (18fd9da7) and the code comment call this the cause of an 11 s stall seen on the Deck.
  That is not proven: the stall came in a few runs on 26 Dec, with builds from before and after PR #262. In the 11 s run the disk was very slow (170 ms for a 60 KB picture)
  and the render thread was asleep on a lock just before the first stand-in is placed. A cold disk cache, a disk held to 60 reads per
  second and 24 readers beside the game did not bring it back in 14 runs. If it returns, look at who holds a lock then.
- With `rollback-solid` merged (7a3ea986, branch `rp6-ntm3`): RP6 9.8 ms per frame in the 3v3 (10.7 before), t = 0.01 s 128-155 ms, the second one (now t = 0.17 s)
  208-265 ms. Deck 11.6 ms per frame, t = 0.01 s 235-255 ms, t = 0.04 s 93-113 ms. The Deck's first frame is longer than before the merge: the pictures of raised
  surfaces are made smaller on the draw thread (`psp_relief_shrink`, 20 ms before it was sped up).
- One new fighter per frame (44caa75d, `psp_model_lod_draw`): the vs shot of a 3v3 brings four partners in at once. Now one new model per frame is drawn
  in full; the others are left out of their very first frame and are stand-ins until their turn (at most three frames in all). RP6, longest frame there:
  218-248 -> 54-66 ms (59 ms in the final app; the longest of the frames right after it 64-93 ms, before 60-71). Leaving a fighter out of its first frame is
  needed: a stand-in cannot be posed before all bones have come by with its draws, so without that the full model was drawn after all and nothing was won.
  On screen: a distant partner is the simple model for one or two pictures. `PSPRECOMP_MODEL_LOD_ONE_NEW=0` = all at once. Off with "Simple When Far" off.
  Deck, three fights each: t = 0.01 s 249 -> 226 ms, but t = 0.04 s 106 -> 126 ms: the same work in two frames, no gain worth naming.
- Left on the RP6: t = 0.01 s, 120-145 ms (one new NT fighter there, so nothing to spread).

## Body fixes of version 29

- `_tuck` (all): neck skin under a collar or scarf goes with the cloth over it (Vaan, Squall: the neck came through).
- `fit.pad` (all): colours are spread outside the UV islands; NT's dark fill there was filtered in and drew a seam on arms (Cloud).
- `covered` {part: (bone, height)}: skin always under clothes isn't drawn (Tidus's thigh). `plug` [(part, height)]: a lid on an open armour rim (Exdeath's shoulder and chest).

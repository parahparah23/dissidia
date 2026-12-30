# Character mods: reference

Everything in a character folder, field by field: `mod.json`, the moveset files, avatars, bodies and skins, weapons, recipes, the move system and every timeline event, adding and sharing characters. The short guide is [../mods/README.md](../../../../mods/README.md). Paths are relative to `psprecomp/games/dissidia/`; `charmod.py` is `tools/charmod.py`.

Downloaded costume packs (DLC mods) need no character folder: they are installed as extra costumes, look only. See
[loose-file-mods.md](loose-file-mods.md#skins-costume-packs-beside-each-other), and [multiplayer.md](multiplayer.md#skins)
for online matches.

## Changing a retail character (`"kind": "retail"`)

A folder can also change one of the game's own characters instead of adding one. The Move Studio makes them: open
the game ISO there, change a retail character, press *Save as mod*, and you get `mods/<name>/` (`mods/cloud`):

```
mods/cloud/mod.json              "kind": "retail", character {name, code}, files: game path -> folder path
mods/cloud/moveset/p_sev100/     the fighter's moveset, unpacked like any other (moves, hits, timelines ...)
mods/cloud/moveset/p_sev100_a/   the assist's
mods/cloud/models/               the 1P rigs (open them in Blender; animation changes are saved into them)
```

`charmod.py build` packs each file and installs it over the retail path (`obj/p_sev100.objx`) only when it differs
from the retail file, so an untouched assist or rig is not installed. No slot, roster line, avatars or move names are
involved, and the retail character is changed everywhere it appears. `"enabled": false` (or deleting the folder) takes
the files out of the mods dir again at the next build of all mods (`run.sh` does that at launch), which brings the
retail character back; `readme_charmod_retail.json` in the mods dir records which folder installed which file. Two
folders can't change the same file. Animation changes in `models/` reach the game for the 1P costume only (each
costume file carries its own animations).

**Body.** A retail folder can swap the character's body like an added character's (see Body below), with `body.skin`
defaulting to `"retail"`: the game's own body, nothing installed for it. A skin name puts `skins/<skin>/<rig>.skin`
on each model in `body.models` (the 1P rigs in `models/`, or a retail model read from your disc), so switching back is
setting `"retail"` again. Make one with the Move Studio (Character tab > Body > *Replace with my model…*, Blender open
with the add-on 0.32+), Blender (Character mods > Model), or `charmod.py body cloud --from-gmo my_cloud.gmo --as
duellum`. It goes on the first costume and its assist; the other costumes keep their own bodies. Weapons are not
covered for retail characters yet.

### New moves for a retail character

A retail folder may also add abilities: `move_names` entries with `"copy"` (as an added character's, see *move_names
fields*) become new 'ablt' records of the retail charId (`roster_mainbin.retail_named`); the retail entries in the same
map are left alone. The build lists each such folder in `<mods>/retail_moves.txt`:

```
bartz-dff 9 0910,0911,0912,0913,0914,0915,0916,0917 nm=Bartz:_Dissidia_(2008)_moves files=obj/p_fiv100.objx;obj/p_fiv100_1p.gmo;...
```

and the runtime (`roster.cpp`, retail moves) reads it at start:
- **on**: the abilities are taught to the character's save record whenever the game fetches it (FUN_088CB164), so a save of
  any level has them at once (AP still has to be earned to master them);
- **off** (`#off# ` in front of the line; **Settings > Mods** switches it, at the next start): the game runs as without
  the mod. Its files (`files=`; lines written before that field: the shipped list for `bartz-dff`) are left out of the
  mods folder's overrides (`hooks_io.cpp`), and so are the files `roster_mainbin.py` built for it (main.bin, main_lang.bin,
  the ability help pack) when nothing else needs them (no character in `roster.txt`, no `bgm.txt`, no other moves line
  on). The save keeps what it learnt and equipped: each of the mod's ability ids the loaded table lacks gets an inert
  placeholder record (owner 0xFE, command -2, sorted in; `retail_moves_placeholders`), as the game reads the record of
  every learnt and equipped id without a null check. An equipped slot shows empty; switched on again, the mod's
  records, and with them the moves, are back.

The same placeholders cover a moves line that is on while another mod's main.bin is used (an ISO patch mod's files win
over loose files, see docs/xdelta-mods.md). Two mods that change the same file are a conflict: the game logs it at start
and **Settings > Mods** marks both rows "(conflict)", with the files and which version is used in the help text
(`<mods>/.conflicts.txt`, written at every start). Models made from the
player's own Dissidia NT come before every other mod, loose files and ISO patches included. Where the other mod's model has other animations on
the same skeleton (Bartz's Dissidia (2008) moves), the game puts those animations into the NT model (`runtime/model_anims.cpp`, written to
`<mods>/.merged_models/`, made again when a file changes): both can be on. NT's intro, victory and defeat scenes win there too (`model_with_scenes`),
also with the NT model off, when the other mod's model gets them, and for the other side's fighter under HD Models: Player Only. Test: `tests/run_model_anims_test.sh`.

Mod folders built with `charmod.py package` (and the Bartz Dissidia 1 moves since 5 Dec) do not use `retail_moves.txt`: their
`install/abilities.add` lists the abilities, the folder's own **Settings > Mods** row is the switch, and roster.cpp treats the
ids of a retail character (charId below 34) in it as a moves line: taught when the folder is on, inert placeholders when it is
off. `retail_moves.txt` stays supported for installs made before.

A rebuild keeps a line's `#off#`. A folder deleted or set `"enabled": false` keeps its new abilities as disabled records
(from the previous `extra_abilities.json`), for the same reason. Settings > Mods shows one row per line instead of the
folder's own row.

**Bartz's Dissidia (2008) moves** (`mods/bartz-dff`, made by `tools/d1_moves.py` from your own two discs): Ascendant
Lance, Climbarrel, Storm Shot, Slidehazzard, Soul Eater, Flood, Wind Shear and Paladin Force, the eight moves 012 took
away, as abilities 0910..0917 next to his 012 kit.

```
tools/d1_moves.py --d1 "Dissidia Final Fantasy (USA).iso" --iso012 "Dissidia 012 (USA).iso"   # writes mods/bartz-dff
```

Since 5 Dec the result is the mod folder `mods/bartz-dff/{mod.json, install/obj/..., install/voice/..., install/abilities.add}`
(`mod.json` keeps `"kind": "retail"` and the display name), a normal Settings > Mods row, no loose files in the mods folder and
no `retail_moves.txt` line. `d1_moves.py install` converts an older install on the way (see below).

Releases: the wizard's Options page has **Bartz: Dissidia 1 moves**, which asks for the Dissidia 1 disc image and runs
`d1_moves.py install`. Nothing from either disc ships: `games/dissidia/d1_moves/` holds patches (176 KB, the same
NPD1 format as the online deltas) whose sources are the player's 012 files, their Dissidia 1 files and D1's moveset
run through `d1_objx.py` there; every result is checked against `manifest.json` (SHA-256), D1's help texts are read
from their disc at install. After a change to the mod, regenerate them from a built mods dir:
`d1_moves.py patches --d1 D1.iso --mods work/mods --disc work/disc0` (and `netpack.py record` for online play). Tested 16
Nov 2026: an install into an empty game folder rebuilt all files byte for byte as the dev build (3.5 s).

It converts D1's moveset to the 012 layout (`tools/d1_objx.py`: action records 112 -> 116 bytes, the command table,
hits 60 -> 68 bytes with 012's hit-stop bytes filled in, projectile parameters from floats to the float pool, effect
placements 248 -> 260 bytes, and the six event ops whose value count grew, learnt from the moves both games share), then
runs the Move Studio's copy-a-move headless (`tools/d1_moves_studio.js`: Node.js + playwright-core + Chrome) and adds the
names, help texts, CP / AP, learn levels and D1's voice lines for the slots 012's bank left empty (same slot numbers in
both banks). Tested 16 Nov 2026 on the USA discs: every move plays with its animation, hits, effects, banner and damage
(test driver `action 3024..3039`), the Abilities screen lists them, a pressed Soul Eater plays in Quick Battle, and the
switch hides and restores them.

Upgrading an older install: loose files in the mods folder (`obj/p_fiv100*`, the voice bank), the `retail_moves.txt` line
and the root `main.bin` / ability names / help pack keep working unchanged (the root whole files are the base the other
folders' additions are merged into), and nothing is converted at game start. Re-running the wizard step (or
`d1_moves.py install`) converts: the loose files the line lists are removed, the line goes, and the root `by_crc/93307c1c.bin`,
`main_lang.bin`, help pack, `roster.txt` and `extra_abilities.json` go too when nothing else needs them (no other moves line,
no added character in `roster.txt`, no `bgm.txt`, no other `extra_abilities.json` entry); otherwise a note says to rebuild the
root files with `charmod.py build`. A mod switched off in Settings stays off (`"enabled": false`). The online deltas
(`netpack.py deltas MODS --files MODS/bartz-dff/install`) are made from the folder.

Migration is automatic: the setup app (every launch of the game through it, and every app update) runs `d1_moves.py install --work <game> --if-outdated --near <the 012 image>` before the game starts (`migrate_included_mods`, `setup/extras.cpp`), whether or not the extra is turned on in its options. An install from an older release (loose files + `retail_moves.txt`, or the folder form without a version) is rebuilt and its old files are converted away; a current install or none costs a fraction of a second. An old install does not know its disc: the tool looks for the Dissidia 1 (USA) image next to the player's Dissidia 012 image, or up to two folders under it (`--near`). When it finds none, the setup asks for the disc (desktop: the Mod update page before the game starts; Android: an Update card on the setup app's start page). The contract all included mods share is in `docs/installer.md` "Included mods".

Updates: `manifest.json` has a `version` (`MOD_VERSION` in `d1_moves.py`, bumped with every change to the mod) and the install records
`installed_version` and `source_disc` (the Dissidia 1 image it was read from) in `mods/bartz-dff/mod.json`. After an app update the wizard
runs `d1_moves.py install --work <game> --if-outdated` as an optional last step: an older install (also the loose-files install from before
the folder form, version 0) is rebuilt from the same disc and the old files are converted away, a current one or none is left alone, and if
the disc image has moved the end note says to pick it again in Change extras. The mod's on / off switch is kept. Version 3 (9 Dec): CP 30 / 15 Version 7 (9 Dec): Goblin Punch (ground and air) is a plain HP attack. The ground and air copies of its animation both came out named `_705A_d1b`, and the game plays an effect by the animation's name, so only the ground one got the ring of diamonds: the air copy is renamed `_705A_d1c` (in every costume model and the DLC outfit) and the effect placements (FEPA records) of `_705A_d1b` are cloned for it.
like 012's Bartz moves, the D1 versions of the four same-name moves (Solid Ascension, Reel Impulse, Holy, Flare, named "... (D1)") and
Goblin Punch (D1) / Goblin Punch Air (D1) as ordinary HP attacks.

Online: players who don't have the mod receive it from the player who uses it, verified against a compiled-in list (see
[multiplayer.md](multiplayer.md), *Mods that change a character*).

Move Studio changes made for it (help every copy): the source's voices and face textures come along when it is the same
character (a mod folder whose `character.based_on` is the target's code); an effect placement bound to the animation it
belongs to (FEPA +0xC8, which the game plays and ends with that animation) is bound to the copied animation instead of
cleared (cleared, a looping hand effect outlived its move), and every placement of the effect id bound to a copied
animation comes along; copied animations get their whole name (`cpSetChunkName`).

## A character folder (`mods/<name>/`)

| Path | What | Edit it to |
|---|---|---|
| `mod.json` | the character's settings, in sections (below) | rename moves, switch body, change runtime settings |
| `avatars/` | every menu / HUD picture as a PNG, plus `source/` (the artwork they were cut from) and `_preview.png` | swap pictures |
| `moveset/p_<code>/` | the moveset (`obj/p_<code>.objx`), unpacked | change moves, timing, damage, projectiles |
| `moveset/p_<code>_a/` | the assist moveset | same, for the assist |
| `models/` | the model rig: skeleton, all animations, weapon and effect parts, with the default body and weapons in it | (binary; made in Blender) |
| `skins/<skin>/` | bodies (and weapons) that can replace the default ones | add your own model |
| `files/` | everything else the character owns, at its game path (shaders) | |

Files the character just borrows from the retail character it is built on (voice, `d_<code>`) are listed in `mod.json`
as `{"like": "<retail path>"}` and read from your disc at build time, so the folder never holds game files it didn't change.

### mod.json sections
The help text for every section lives in `mods/_template/mod.json` only (`_read_me`, `_info`, `_example`). A character's
own `mod.json` holds just its data: `charmod.py` and the Move Studio write it without the help keys.

| Section | What it holds |
|---|---|
| `character` | `name` (what menus call it), `full_name`, `series`, `code` (names its game files: one folder per code), `based_on` / `based_on_id` (the retail character it is built on) |
| `avatars` | one entry per menu / HUD picture: `picture` (PNG in avatars/, or null = the based-on character's), `size`, `shows` (where it appears); `generated_from` = the artwork and crop boxes they were made from |
| `body` | `skin`: `"manikin"` or a folder in skins/; `models`: the model files the body goes on |
| `move_names` | in-game name and help text per move (`cmd` = the command in moveset/p_<code>/moves.json) |
| `runtime_hooks` | settings read by the game runtime (roster.cpp: `warp=`, `landact=`, `apocarms=` ...) |
| `files` | every other game file: folder path, or `{"like": ...}` |
| `fx_shaders` | the character's shader overrides (merged into fx_shaders/manifest.json) |

### `move_names` fields
`build` merges every mod's `move_names` into `<mods dir>/extra_abilities.json` (`work/mods/`, next to `roster.txt`; rebuilt
from the mod folders, and each mods dir has its own, so a second work dir or a scratch build never changes another's), and `roster_mainbin.py` / `new_character.py` apply that file when they rebuild main.bin. The copied `ablt`
records of the character get new records in the name table (`general_archive/main/<lang>/main_lang.bin` -> ability.bin)
and in the help pack (`text/<lang>/mess_pk_customize_ability_0.bin`, entry 0), and their +2 / +4 text ids point at them.
Table and reasons: [roster.md](roster.md).

- **Key:** the low byte n of the ability id (`(charId << 8) | n`, hex). Keys starting with `_` are ignored.
- `cmd`: must equal the record's command id (+12), otherwise the entry is skipped with a log line (the map was written
  for another moveset).
- `name` / `help`: optional (left out: the based-on character's text stays). Each is a string (every language) or
  `{"en": ..., "fr": ...}`.
  - Name tokens: `{ground}` `{midair}` (the small '(ground)' / '(midair)' suffix of retail names). At most 31 characters
    are shown.
  - Help: at most 3 lines of 35 characters are shown. A line `{bonus}` = the equip-bonus lines of the help text the
    record had (they describe the record's values, which stay the based-on character's), `{effects}` = its orange effect
    lines ('Additional Effect: chase'), `{like}` = all of it; `{effect:X}` / `{effects:X}` = an orange
    'Additional Effect: X' / 'Effects: X' line.
- Record kind, optional (left out, the based-on character's values stay): `type` brave / hp (+0x16), `phase` ground /
  midair / follow-up (+0x17), `after` the ability it follows up (+6, `null` = none): always one of the character's own keys (`"01"`), never a full id, because a mod's charId depends on which other mods are installed. An old full id (`"2201"`) is read by its last two digits. A follow-up is also unlocked by mastering its `after` (system.bin `amas`, as every retail
  HP follow-up is), which puts the yellow diamond on that attack in the Command Chart; an inherited `amas` entry for an
  ability that no longer follows anything up is dropped (`roster_mainbin.sync_followup_unlocks`).
- `copy`: `"0F"` ADDS an ability the based-on character does not have under this key: a copy of the character's record
  0F with `cmd` (required) as its command id; `learn`: N lists it in the character's `chrl` row at level N
  (`roster_mainbin.add_new_abilities`). Its move is the objx comb command `cmd` (battle looks the record's +12 up in the
  character's own comb). Cost fields (`cp`, `ap`, `bonus`, `learn`): see *Common changes* below.
- `disabled`: the record is kept (saves stay valid) but not listed and does nothing in battle; `deleted` marks one the
  Move Studio deleted.
- Notes for the docs only: `was`, `motions`, `status`, `_note`. status: remade = the move was re-made; recast = the
  based-on character's spell re-animated / shown without the aeon and named as the new character's spell; renamed = the
  based-on character's move under the name of what it now plays; kept = still the based-on character's move: name and
  help stay its own.

### Moveset files (`moveset/p_<code>/`)
- `moves.json`: commands. Each ability points at one by its `cmd` id (`_info` names the move). `steps` = the presses,
  each an action id.
- `actions.json`: action id -> script id (rest kept as hex).
- `motion_map.json`: script id -> motion number. The motion number is both the animation (in the model) and the timeline.
- `timelines/NNN.json`: the events of motion NNN, one per line. Times are in ticks (60 per second, 2 per animation frame).
  `ranged` events run from `start` to `end`, `keyed` ones fire at `frame`. Known events have names (`hit_window`,
  `chain_window`, `fire_projectile`, `show_part` ...; see "Making moves"); `args` are numbers, or `{"f": 1.5}` for floats.
- `bones.json`: the model's bone names, so timelines can name parts (`"part": "wep0"`). Comes from the model.
- `hits.json`: every hit profile, one per line. **`power`** = brave damage per hit (retail single hits 3-8, finishers
  10-16, keep it >= 1), **`rehit`** = 0 for one hit per window or N to hit again every N ticks, `reaction` and the
  `kb_*` / `stun` / `follow` fields = where the foe is sent and for how long. `_info` at the top explains each field.
- `projectiles.json`: projectile records (speed, homing, shots ... in `params`, as indices into `pool`; `values` shows
  what they resolve to).
- `sections/*.bin`: parts not decoded yet, kept as they are (effects `effe`, sound bank `snd_`, `brat`, `spec` ...).
- `arc.json`: the order the parts go back together in. Leave it alone.

Packing is exact: an unedited folder builds the same bytes the game had (checked on every retail moveset).
Keys starting with `_` and `what` are notes; edit them freely, they are not packed.

## Avatars

Each avatar is a PNG in `avatars/`. `charmod.py avatars noctis` lists them and draws `avatars/_preview.png` (all of them
at 2x on a checkerboard). Noctis has:

| Avatar | Size | Where it shows |
|---|---|---|
| `grid_tile` | 32x64 | Quick Battle character grid |
| `slidein` | 256x256 | Player Select slide-in and the battle setup panel |
| `name_plate` | 128x32 | name plate on Player Select |
| `logo` | 128x64 | series logo plate on Player Select |
| `hud` | 128x128 | in-battle portrait at the bottom of the screen (P1 and CPU use the same picture, never mirrored) |
| `vs_face` | 64x64 | square face (VS screen / story mode) |
| `face_strip`, `face_strip_mirrored` | 128x32 | face strips in name panels |
| `name_text` | 128x32 | name text in menus |
| `encounter_text` | 256x64 | name banner when a battle starts |
| `select_portrait`, `arcade_last`, `talk_top`, `talk_bottom` | | still Bartz's pictures (`picture: null`) |
| `map_face` (optional) | 64x32 | Story map party-bar face; without it the build cuts one from `vs_face` (or the grid tile) |

Three ways to change them:
1. **One picture**: replace the PNG (keep the size; another size is scaled and centre-cropped to fit, with a note), then
   `charmod.py build noctis`. Transparent pixels stay transparent. To give one of the null ones a picture, set its
   `picture` to a PNG path.
2. **All of them from one big picture** (a full-body render, ideally on a transparent background):
   ```
   charmod.py avatars noctis --from-picture my_art.png --crop grid_tile=2050,15,2550,748 --crop hud=2110,0,2760,700 \
       --tile-cutout --hud-flip
   ```
   Crop boxes are `x0,y0,x1,y1` in the picture's pixels, for `grid_tile`, `slidein`, `hud`, `face_strip` and `vs_face`
   (any you leave out are found automatically). `--portrait head.png` adds a head-and-shoulders picture for the tile, HUD
   and faces. The picture and boxes are saved under `avatars.generated_from`; tweak a box there and run
   `charmod.py avatars noctis --redo`. Check `avatars/_preview.png`, then build.
3. **Names and logo**: `charmod.py avatars noctis --names` redraws the name plate, name text and encounter banner from
   `character.name` / `full_name` (and the logo plate from `series`); `--logo art.png` puts your logo artwork on the plate.
   The current Noctis name pictures were made with an earlier version of the drawing code, so `--names` changes their look
   slightly.

An unchanged PNG builds exactly the bytes the game has now (each picture is encoded with the retail file as its template).

Renaming: change `character.name` (and `full_name`), run `charmod.py avatars <name> --names`, then build. The Opponent Info
text record still comes from new_character.py.

## Body

`mod.json` → `body.skin`:
- `"manikin"` (the default): the like's manikin body (for Noctis, Bartz's crystal manikin from `obj/p_fiv100_zako.gmo`
  on your disc) goes on the models listed in `body.models`. The warp-dash ghosts are rebuilt from it.
- a skin name: the body in `skins/<name>/` (for Noctis, `noctis-ffxv` is the FFXV body he had when the folder was made).

```
charmod.py body noctis noctis-ffxv                               # use that skin
charmod.py body noctis manikin                                   # back to the manikin
charmod.py body noctis --from-gmo my_noctis.gmo --as my-noctis   # make a skin from any model on the same skeleton
charmod.py build noctis
```
`--from-gmo` takes part 0 (the body) of a model exported from the Blender add-on on the like's skeleton, with its weights
and textures; the character's animations, weapons and effects stay as they are. The body may use at most as many
materials as the rig's body slots (Noctis: 2).

**Live lighting** (native build): `"lighting": true` in `body` lights the body with a key and a rim light that follow the camera, for ripped models that look flat next to the painted retail cast. Settings and how it works: [character-lighting.md](character-lighting.md).

### Weapons

Weapons taken from other games live in a skin too, never in the rig. `mod.json` → `body.weapons` lists them:
- `parts`: `{rig part: donor part}`; the donor is `default_from` (for Noctis, Bartz's `obj/p_fiv100_1p.gmo`, read from
  your disc). Without a skin that carries weapons, each listed part shows the donor's own weapon on its own materials
  and bones. A rig part on another bone (the warp dash's thrown sword) gets the donor mesh held on that bone.
- `ghosts`: the blade ghost stages, rebuilt from the donor blade (`of`) and tinted like the warp ghosts.
- `textures`: the weapon-only textures (no other part uses them). Blank (grey) in the rig, filled by the skin.

For Noctis the listed parts are the War of the Visions Engine Blade (`wep0`, `wep15`, `warp_sword_mesh`, the four
`blade_ghost`s), spear (`wep12`), greatsword (`wep13`) and daggers (`wep14`, `wep5`, `wep6`). They are in the
`noctis-ffxv` skin (`charmod.py body noctis noctis-ffxv`). The shield and shuriken (`wep10`, `wep18`) are original
placeholders and stay in the rig. `pull` keeps the split: the rig gets the default weapons back, and the installed
weapons go into the skin with the installed body. Effect parts (Royal Cleave, EX Burst) are not covered.

Not covered yet: the assist (`_a`) and `_w` models still carry Bartz's regular body, because there the body texture is
shared with two weapon parts (`charmod.py unpack` reports it). They are kept as they are.

### The model and weapons a character wants

Bodies and weapons taken from other games are not kept in the repo's rig; a skin made from them is your own copy.
`mod.json` → `body.model_hint` and `body.weapon_groups` say what the character should look like, and any model file
can fill each: the Move Studio's Body page (or Blender's Character mods > *Model and weapons*) has *Replace with my
model…* for the body and *Use my model…* for each weapon; Blender fits it and saves it into the skin (see
blender-addon.md).

```json
"model_hint": "Noctis Lucis Caelum: any humanoid model (the original used War of the Visions FF15ncts_00)",
"weapon_groups": [
  {"name": "Engine Blade", "parts": ["wep0", "wep15"], "hint": "held, and thrown in the warp strike",
   "length": 1.3018, "max_tex": 128}, ...]
```
- `parts`: the weapon parts that take the same model (a held blade and its thrown copy); with `body.weapons` the
  skin puts them on its `skin_materials`, gives `warp_sword_mesh` the thrown one's and rebuilds the blade ghosts.
- `length` (pommel to tip, game units), `flip`, `grip_at_origin`, `max_tex`: the defaults Blender's dialog starts
  with. Without `weapon_groups` every `wepN` part is listed alone (weapons drawn with one picture change together).

## Working with the other forge tools

The mod folders are the only source: `build` always writes `work/mods` from them, and `run.sh` builds at every start.
Many older scripts (`forge/ffxv_tools/...`) write straight into `work/mods`; what they write there is replaced by the
next build (it lists each one as `replaced <file> (changed outside the build)`). Point such a script at the mod folder
instead, or bring its result in before building:

```
charmod.py pull noctis     # copy the installed files back into mods/noctis (keeps the body choice and skins)
charmod.py build noctis
```

`work/mods` is not in git: each machine builds its own (the Steam Deck too, see steamdeck.md).
`build` also writes the character's roster line (`work/mods/roster.txt`) and ability names (`extra_abilities.json`), merges
its shader entries into `fx_shaders/manifest.json`, and reruns `roster_mainbin.py` when the roster or names changed.

## Making moves

The easiest way: the **Move Studio** (`studio/index.html` at the repo root, see [studio/README.md](../../../../studio/README.md)) shows the animation, the events on a timeline and each hit's damage in one place, and saves into these files. What follows is the same by hand.


### How a move fits together
```
mod.json move_names "0C"   the ability the player equips: name, help text, cmd
        │ cmd 0xA2
moves.json command 0xA2    steps = the presses of the combo, each an action id   (1934, 1935, 1936)
        │ action
actions.json               action -> script id                                   (1934 -> 10003)
        │ script
motion_map.json            script -> motion number                               (10003 -> 45)
        │ motion
timelines/045.json         what happens during that animation, tick by tick
models/*.gmo               the animation itself (motion 45), made in Blender
```
Inside a timeline (ticks: 60 a second, 2 per animation frame), events have names:

| Event | Fields | Links to |
|---|---|---|
| `hit_window` (start..end) | `hit`, `group` | `hit` = a name in `hits.json`: damage `power`, `rehit`, `reaction`, knock-back, `hit_effect_bit` (the spark played on contact). `group` = the set of hitboxes (reuse a number an existing move uses) |
| `chain_window` (start..end) | | when the next press of the combo is accepted |
| `fire_projectile` | `projectile` | a record in `projectiles.json`: its `atkp` = the hit it carries (shown in `_note`), `effect` = its visual |
| `effect` | `effect` | an effect from the character's effect bank |
| `sound` / `screen_shake` | `sound` / args | sound bank / shake strength |
| `show_part`, `hide_part` (start..end), `show_part_once`, `hide_part_once` | `part` | a weapon or effect part, by its bone name in the model (`bones.json`) |
| `chase_window` (start..end) | `hit` | after this hit blew the foe away, a press starts the Chase |
| `chain_followup` (start..end) | `flag`, `action`, `even_on_miss`, `mid_action` | chain window that also offers `action` as the next move (on matching input) |
| `forced_hit` | `hit` | hits the foe with that hit at once, no hitbox or range check (EX Bursts) |
| `can_act` (start..end) | | neutral: may attack, block, dodge (stand/idle/fall motions carry it whole) |
| `can_act_now` | | end of recovery: may act at once |
| `dodge_cancel` / `dodge_cancel_if_foe_free` | | may dodge out of the move (the second only if the foe isn't reeling); also when the CPU picks its next move |
| `attack_over_cpu`, `cpu_hint` | | read only by the CPU AI (when to punish; how to reposition) |
| `invincible` (start..end) | | incoming hits pass through (dodges: first 20 ticks) |
| `no_assist_cancel` | | the move can't be cut short by Assist / EX Revenge |
| `cant_be_pushed` | | other fighters are pushed off this one |
| `face_target` / `turn_to_opponent` | args | turn toward the target (arg0 = max degrees per tick) |
| `air_motion`, `ground_follow`, `follow_floor_slope`, `landing_allowed`, `keep_motion_when_falling` | | air / ground handling (see the move-system notes) |
| `face_texture` (start..end) | `face_part`, `pattern` | switches a face texture (eyes 0/1, mouth 2) for the range |
| `pin_physics_bone` | `part`, `max_deg_per_tick` | hair / cloth bone follows the animation instead of the physics (180 = snap) |
| `motion_camera` | `preset`, `camera_bone` | cinematic camera from the model's camera bone (EX Bursts) |
| `bone_effect` (start..end) | `slot`, `record`, `record_bit`, `scale` | effect on a bone while it runs: `record` 9999 = weapon trail, 8888 = other weapon/hand effects |
| `voice` | `voice` | a voice line (ids like 1810xxx) |
| `footstep_sound` | `kind` | footstep / landing / impact sound chosen by the floor surface, plus dust at a foot |
| `ground_dust` | `part`, `offset`, `size`, `variant` | dust / splash where that bone touches the floor |
| `homing_dash` | `speed`, `track_ticks`, `height`, `angle`, `distance`, `arrive_radius`, `max_ticks`, `vspeed` ... | dash toward the foe (air moves), ends before the first hit |
| `summon_effect` | `effect`, `lifetime`, `part` | summons only (Y'shtola's aeons) |
| `weapon_volume`, `summon_object`, `hold_prop`, `end_of_move` | args | |
| `0xNNNN` | args | events not identified yet: keep them as they are. What every event does: `../docs/moves-and-events.md` |

Names and numbers both work: `"hit": "NEAR_COMBO"` or `"hit": "0x04A1"`, `"part": "wep0"` or `"part": 64`,
`"op": "hit_window"` or `"op": "0x0200"`. If a name isn't found, the build says which one.

`charmod.py hits <folder> [move]` prints every hit of every move with its press and ticks.

### Common changes
- **Damage, knock-back, hit-stun:** edit the hit's line in `hits.json`. A hit used by several moves changes all of them;
  to change one move only, copy the line with a new unused `id` and a new `name`, point that move's `hit_window` at the
  new name, and edit the copy.
- **Timing:** change `start` / `end` of the events in the timeline (hit windows, chain window, effects).
- **Reorder or extend a combo:** edit the command's `steps` in `moves.json`. Each step is one press; `flags` 0x100 = needs
  a press, 0 = plays by itself once the previous hit connected (a follow-up). Steps can reuse actions of other moves.
- **A brand-new move:** add a command with a new id to `moves.json`, and an entry in `move_names` with `"copy"` (the ability
  to clone, e.g. `"0F"`), `"cmd"` (your command id), `"learn"` (level), `"name"` and `"help"`. The build adds the ability
  to the character's list (main.bin is rebuilt). The Move Studio does all of this (*+ New move*), and can copy a move,
  with its animations, hits, hitboxes, projectiles, effects and sounds, from another character (*Copy a move from…*).
- **An ability's cost:** any `move_names` entry may set `"cp"` (CP to equip; `"cp_mastered"`, default half), `"ap"` (AP
  to master), `"bonus"` (the equip bonus: a system.bin `fncs` effect set, `null` = none) and `"learn"` (the level it is
  learnt at, also for abilities the based-on character has). See docs/archive/ablt-fields.
- **New animation:** animations live in the model. Make it with the Blender add-on ([blender/README.md](../../../../blender/README.md): create a `_NNNA`
  action, *Copy events from…* to give it a timeline, *Export model + moveset*), copy the exported files into work/mods, and
  `charmod.py pull <folder>`; its timeline appears as `timelines/NNN.json`.

### Limits
- Effects themselves (the `effe` bank, `sections/*_effe_*.bin`) and hitbox shapes (`sections/*_p_fi_5.bin`) are binary
  files: edit them in the Move Studio (Effects tab; a hit window's hitboxes), not by hand.
- Unknown fields (`unk_*`, step `b` / `c`, event `x` / `pad`) are kept as they are; leave them unless you know what they do.

## Adding a character

**Drop the folder in.** A character folder put in `mods/` (at the repo root) is added to the game automatically:
`tools/run.sh` runs `charmod.py build` before the game starts (skip with `PSPRECOMP_CHARMOD=0`), and the build gives a
character the game doesn't know yet its place: the first free roster slot (35-63), menu ids for its avatars, its name in
the menu text, its records in main.bin. The slot and menu ids are kept by the game's mods folder (`readme_newchars.json`,
`roster.txt`), found again by the character's `code`, and never written to `mod.json`: they depend on which other
characters that mods folder has, so characters made by different people never have to agree on them, and a character
keeps its slot (and with it its save record) from one build to the next. The `code` is the one thing that must differ:
it names the character's game files, and a build with two folders on one code stops and says which. A folder made on
another machine works the same way: everything it borrows is read from your own disc. (A `slot` or `menu_ids` left in an
older `mod.json` is ignored.)

**Starting one from scratch:** `mods/_template/` is the template (never built itself). Make a character from it with:
```
games/dissidia/tools/charmod.py new terra --like six100 --display Terra --full-name "Terra Branford" --series "FINAL FANTASY VI"
```
- `--like`: the retail character it starts from (code, e.g. `fiv100` Bartz, `eht100` Squall, `sev100` Cloud, `six100`
  Terra, `gst130` Lightning; or a charId). Its skeleton, animations, models, voice and moves are the starting point.
- `--code` (default: the name's first three letters + the first free number, e.g. `ter100`). The roster slot is the
  build's to pick.

It makes `mods/terra/` with `mod.json` filled in, every avatar listed (still the based-on character's pictures), a grey
placeholder picture for the menu art, and the based-on character's moveset unpacked in `moveset/p_<code>/` so its moves
can be edited straight away. Every file not in the folder is the based-on character's (`"files": {"_auto": true}`).
Then:
1. Pictures: set the picture and its crop boxes in the Move Studio (Character tab), or `charmod.py avatars terra
   --from-picture my_art.png`. The build cuts the menu pictures from `avatars.generated_from` the first time and whenever
   the picture, a box or an option changes; a picture set by hand (`"_own": true`) is never replaced.
2. Moves, move names, body: as above.
3. Start the game: it is added to the roster the first time.

The Move Studio does all of this too: character picker > *+ New character…*.

A folder whose name starts with `_`, or whose `mod.json` has `"enabled": false`, is never built.

Deleting a folder, or `"enabled": false` in its `mod.json`, takes the character out of the game at the next build (roster slot, menu-pack entries, name text, main.bin records), as `tools/new_character.py --slot N --remove` does.

**How many fit.** The charId and every menu id are the game's to give at start (a packaged folder carries none, see roster.md "Added characters: runtime
slots"), so the only limits are the engine's. With `ROSTER_MAX` 64 the game takes **29 added characters at once** (charIds 35..63); further folders are
not loaded (log line `[EXTRAS] ... no free charId`, and a note on their row in Settings > Mods), the first 29 in folder-name order that fit. The Quick Battle
pack had no limit near the old 161 entries (29 characters x 5 entries work); the Customization and Story pictures packs are read through a 1 MB buffer
(Customization: 14 KB a character, ~35 at most; the Story pictures live in a small pack of their own). The grids hold 40 tiles: page 1 keeps the retail
look plus as many extras as fit and `L` / `R` page through the rest. A character built with `charmod.py build` into the mods folder (a number in
`roster.txt`) keeps its slot and its whole packs.

`unpack` options: `--skin-name` (name for the body found installed; default `installed`), `--keep-body` (make that body
the default instead of the manikin), `--fx-prefix alterna/` (shader entries that belong to the character).

## Notes from building an added character out of community assets (Dec 2026)

What a new session would otherwise relearn when it makes a character from a costume pack, voice pack and art pack shared
by other modders (`charmod.py new --like <code>` + the Move Studio run headless):

- **Community costume packs as "DLC" files.** Packs made for PPSSPP often come as `<8 hex>.edat` files: they are plain
  (not encrypted) PACKAGE.BIN entries named by the entry CRC (`package_paths.txt` / the CRC in loose-file-mods.md finds
  the path: e.g. `obj/p_<code>_1p.gmo`, its `.cosx` / `.exex`, the HUD gim `menu/jp/battle/chara_image/p_<code>_1p.gim`);
  a file whose CRC is no index entry (a 76-byte costume record) is not needed. Settings > Mods > *Install Mod (.zip)*
  installs such a zip as a mod folder (`install/by_crc/`).
- **A body made on the based-on character's rig** usually keeps its bones and appends its own part bones at the end, and
  carries the 1P motions. Every other rig of the character (`_2p`, `_3p`, `_zako`, the assist `_1p_a` ... and `_1p_w`)
  has its own motions: build each as the new body's GMO with that rig's Motion chunks swapped in (charmod_chunks: the
  Model block's `MOTION` children), when the first bones match. Then list them in `files` as `models/p_<code>_<rig>.gmo`.
- **Desktop-visible is not phone-visible:** check on the RP6 too (see the 3-weight note in roster.md / NT port). And a
  phone in PPSSPP-compatible mode (Extras off) loads no `roster.txt` at all: a test that forces the added charId then
  shows an invisible fighter. Turn Extras on before testing added characters there.
- **Move Studio copy, follow-ups:** copy the base move before its follow-up (Onion Knight Thunder 0x11F, then Thundaga
  0x120), in one session: the follow-up then links to the copied base (comb prereq[1]) and presses its action (flag
  0x100). Fixed 4 Dec 2026; copies made before kept `prereq [65535, 65535]` and an own copy of the base action, and the
  game never offered the follow-up: fix `moves.json` by hand (prereq `[65535, <base cmd>]`, step 0 = the base's action).
- **Move Studio copy, new character:** after `charmod.py new`, `move_names` is empty; before 4 Dec 2026 the first copied
  move got no `copy` and the next ones cloned it. Set `copy` to an own key of the same kind (brave / hp, ground /
  midair) and `after` (key of the base) for follow-ups.
- **"no free effect group left"**: some characters' effect packages are full (Shantotto: Onion Knight's Comet lost its
  projectile look). Pick another move or rename one of the character's own.
- **Help texts:** at most 35 characters a line, or `roster_mainbin.py` stops the build (`charmod.py build` then says
  "roster_mainbin.py failed (1)"; run it by hand to see why).
- **Files from archives keep the execute bit:** the build refuses such a folder as "scripts or programs"; `chmod a-x`.
- **Voices:** see audio.md, *A character's own voice set*: own bank id, own VOLD names, event lines.
- **HD menu pictures:** community art made for a texture pack is often 4x of the retail slots (common pack names: `icon` = grid tile,
  `menuport` = slide-in, `battleport` = HUD, `prebattle` = VS face, `assist` / `assistr` = face strips, `name` = name plate / text,
  `namebattle` = encounter banner). Make the avatars by downscaling them (keeps their framing; mark them `"_own": true`), then put the
  full-size files as `<mods>/textures/<id>.png` with the built GIMs' ids (`tools/texpack_id.py <gim>`, `--pack <menu pack> <entry>`; the
  extra's entries in `by_crc/8f593261.bin` are the last ones): they join the applied pack (texture-packs.md). Note: `charmod.py avatars
  --from-picture` re-cuts every picture, also those marked `_own`: restore yours afterwards.
- **Harness:** `fast_start.py --player <charId>`; when displays :90-:119 are all claimed by other sessions, start an own
  Xvfb and pass `BT_DISPLAY=:N`. A work dir whose `ms0` has no save loops at the title: `--save-dir <work>/ms0`.

## Sharing a mod
A mod folder is **data only**: `mod.json`, the moveset's JSON and binary sections, models (`.gmo`), skins (`.skin`),
pictures, sounds and fx shaders. The build only ever reads those, and it refuses a folder with a script or program in it
(`.py`, `.sh`, `.exe`, `.app`, `.blend` …, or any file marked executable), so a shared mod can't carry code. Other unknown
files are left out with a note. So:
- Share the folder (zip `mods/<name>/`). Whoever gets it drops it into their own `mods/` and starts the game; everything
  it borrows from the retail game (`{"like": …}` and `_auto` files) is read from their own disc.
- Don't share `.blend` files to install: Blender can run scripts saved in them. Keep Blender's *Auto Run Python Scripts*
  off for files from other people.
- Never run a script that came with a mod. Nothing here needs one.

### Sharing a built character (one mod folder, Settings > Mods > Install Mod)

For players without the build tools (Android, a release install): one command makes the ready folder,

    CHARMOD_SRC=<folder with _template/ and the character> charmod.py --disc <disc0> package <name> <out dir>

which builds the character into a scratch mods dir (as `build` does, the scratch dir is deleted again) and writes
`<out dir>/<name>/mod.json` + `<out dir>/<name>/install/` (`menu/`, `obj/`, `voice/`, `textures/` for HD pictures, a slot-less
`roster.txt` line, `abilities.add` with `built-charid`, and `menu_add/<code>/` with the menu pictures and names as separate files). The charId and
the menu ids are not in it: the game assigns them at start (roster.md, "Added characters: runtime slots"). Zip the folder; *Install Mod (.zip)* installs it, and its row in
Settings > Mods turns the character on and off (next start). Any number of such folders can be on together; two with the same `code` are the one conflict (the later is skipped).

`abilities.add` replaces the three whole files `main.bin`, `general_archive/main/<lang>/main_lang.bin` (ability names) and
`text/<lang>/mess_pk_customize_ability_0.bin` (ability help texts), which a build used to ship and which two mods could not
both have (one copy won). It holds only the character's additions, found by diffing the built tables against the retail ones
at record level (`tools/ability_add.py`): its `chrp` row, its `objentry` rows (and `wpnp` rows for `objs=`), its `ablt`
records, its `chrl` / `amas` rows or learn entries, and its name / help texts with local ids. At every start the game
(`runtime/ability_merge.cpp`) applies the additions of every folder that is on to the base (the loose whole file of an older
install if there is one, else the disc's file), giving the texts free ids above the base's highest and fixing the records'
text ids, and serves the result from `<mods>/.merged/` ahead of all other files. The log shows `[MERGE]` lines: the base
used, each folder (on / off), the counts, and conflicts (two folders adding the same ability id, charId or `wpnp` row: the
later one's is skipped). Folders that are off contribute nothing; for a retail character's abilities (Bartz's) roster.cpp
keeps inert placeholder records so a save that learnt or equipped them stays valid. `charmod.py package` checks that its own
reference merge (`ability_add.py apply`) gives back the built tables byte for byte; `tests/run_ability_merge_test.sh`
checks that the C++ merge gives the same bytes as the reference.

Limits: `fx_shaders/manifest.json` (a character with shader effects) is still a whole file that two folders conflict on (Settings > Mods
marks them "(conflict)"); the menu packs and names are merged at start from `menu_add/`. A `wpnp` row (summoned / thrown objects, `objs=`) is numbered
globally and the body objx points at it, so a folder that adds rows works only when the base has exactly the rows it was
built on; the first folder wins.

## Dissidia NT models (installer extra, `tools/nt_mod.py`)

The desktop installer's extra **Dissidia NT models and animations** (`setup/extras.cpp` `nt_models`, `features.ini` `nt_models`; desktop only) builds
all 27 fighters, or those the player ticks (**Fighters**), on the player's machine from their own Dissidia NT install. Nothing of NT ships.
With **Animations only** (`nt_animations_only`, `--animations`) the fighters get only NT's intro, victory and defeat scenes on 012's own models: about 20 s and 10 MB each, no graphics card.
A fighter built the other way is built again; updates (`--if-outdated`) keep each fighter's kind.

    nt_mod.py find                                   # the NT install folder (exit 1: none)
    nt_mod.py install --work WORK [--nt DIR] [--only cloud,tifa | --recipe cloud | --if-outdated] [--animations] [--no-gpu]
    nt_mod.py estimate --work WORK [--animations] [--no-gpu]        # how long it takes on this computer (the installer shows it)
    nt_mod.py remove --work WORK

1. What is built: every fighter that is not there at `MOD_VERSION`, so a cancelled run goes on where it was. `--only`: the
   fighters to have; the others this tool made are removed. `--recipe`: only that one, also
   when it is current. `--if-outdated` (app updates): only installed, older fighters; it never adds one. A folder with the name of a
   fighter that this tool did not make (`mod.json` `source`) is left alone. Nothing to build: no NT, download or space is needed.
2. NT (`--nt`, `$DISSIDIA_NT`, then `steamapps/common/DISSIDIA FINAL FANTASY NT[ Free Edition]` in every Steam library of
   `libraryfolders.vdf`: Linux incl. Flatpak, Windows registry, macOS), free memory and free disk are checked before anything is
   downloaded. Each problem ends with one `error: ...` line in plain words, the line both installers show.
3. numpy / Pillow / scipy (all three are needed): `pydeps.require()` (`tools/.venv/`, ~60 MB the first time, pinned and hash-checked). The
   Windows release's embeddable Python has no `venv` / `ensurepip`, nor has a Debian / Ubuntu without python3-venv: those get the
   same wheels unpacked by `pydeps.unpack_wheels`. The graphics card's library (`requirements-gpu.txt`: wgpu, 6 MB) is optional:
   `pydeps.gpu()` unpacks it into a folder of its own, and a failed download only means that the processor does the work.
   The card does about a tenth of a build's work, so `pick_gpu` takes it only where it saves a minute (`GPU_PAYS`) on the fighters to
   build: from the speed test first (no download for less), then from `gpu.gain()`, measured in a process of its own.
4. Each fighter is built by a process of its own (`nt_mod.py build`), as many at a time as free memory (`BUILD_BYTES` each) and cores allow,
   at most `MAX_JOBS`; one that ran out of memory is tried once more alone, one that crashed
   with the graphics card on once more without it. It works in `<work>/mods/.ntsrc/<fighter>-<pid>/`: pristine
   models from the install's disc, `ntmod.build`, the packaged mod. The first process alone writes to `mods/`: the new looks, the shared
   `fx_shaders/` manifest, then the mod folder by a rename, last, because its `installed_version` says that the fighter is complete.
   A mod that is switched off stays off. A failed fighter does not stop the others (exit 1, the last line names it).
5. `mods/.nt_models` (`all` / `part`, then the chosen fighters when not all) says that the player chose the extra. `part` = something is missing or outdated: Change extras with the
   extra on builds the rest. Without the file (single fighters built with `--recipe`) the installer neither adds nor removes any.
6. `remove` deletes the folders this tool made with their `-looks` folders, their draws in `fx_shaders/` and the marker; nothing else.

- `PROGRESS n` lines feed the installer's bar. Measured with v14 on a Ryzen 5 9600X with 16 GB free (5 at a time): all 27 in 7
  minutes (410 s) with a Radeon RX 7900 GRE, 8 (466 s) without; at most 2.7 GB of memory for one build (Bartz); up to 320 MB of scratch files each, 3.0 GB for the finished 27 and 250 MB for the
  Python libraries.
- **Graphics card** (`ntmod/gpu.py`, extra `nt_gpu`): compute shaders do the three heaviest sums (Vulkan, DirectX 12 or Metal); fitting,
  packing and everything else stay on the processor, so the gain is about a seventh. The models differ from the processor's by rounding.
- **Estimate**: `COST` (seconds of each build, measured) times this computer's `speed_test()` against `SPEED`, over the builds that run at a
  time. After a change to the builder's speed copy the `<fighter>: ready (N s)` lines of a full install into `COST`.
- Bump `MOD_VERSION` when ntmod builds a different model. An app update then rebuilds the installed fighters as a step of its own with
  a progress page (it can take as long as the first build; cancelled, the old models keep working). Never at the start of the game.
- A release carries `game/tools/ntmod/*.py` and `game/tools/dfx/` (the add-on's GMO code, `release/assemble.py` `copy_dfx`).
- Another NT character = a recipe with its `mod` block in `ntmod/cast.py`; the installer builds it with the others.
- Test: `tools/test_nt_mod.py` (what is built, updated and removed, with a stand-in for the build).
- Android: not built there. *Settings > Mods > Share Mods* copies them from a PC over the network (docs/loose-file-mods.md "Share Mods").

### The other fighters (survey of 10 Dec)

The NT Free Edition holds every character package (`character/p_<code>_1p1c/p_<code>_1p1c.gmpk`, 65 of them, none missing).
Identities below are from each package's textures (a contact sheet of the first six large G1T pictures); "?" = not certain yet.

| 012 fighter | 012 code | NT package |
|---|---|---|
| Warrior of Light / Garland | one100 / one200 | one100 / one200 (one000: same textures as one100, an alternate) |
| Firion / The Emperor | two100 / two200 | two100 / two200 |
| Onion Knight / Cloud of Darkness | thr100 / thr200 | thr100 / thr200 |
| Cecil / Kain / Golbez | for100 / for110 / for200 | for100 (Paladin) + for101 (Dark Knight) / for110 / for200 |
| Bartz / Exdeath | fiv100 / fiv200 | fiv100 / fiv200 |
| Terra / Kefka | six100 / six200 | six100 (six101: Esper form?) / six200 |
| Cloud / Sephiroth | sev100 / sev200 | sev100 / sev200 |
| Squall / Ultimecia | eht100 / eht200 | eht100 / eht200 |
| Zidane / Kuja | nin100 / nin200 | nin100 / nin200 (nin101 / nin201: Trance?) |
| Tidus / Yuna / Jecht | ten100 / ten110 / ten200 | ten100 / ten110 / ten200 |
| Shantotto / Vaan / Lightning | gst100 / gst120 / gst130 | ele100 / twe100 / tht100 (done) |
| not in NT | sev110 Tifa, sev120 Aerith, eht110 Laguna, gst110 Prishe, gst200 Gabranth, fiv210 Gilgamesh, org200 Chaos | - |

NT only (new added characters, a later step): six110 Locke, eht110 Rinoa? (NT's eht110 is not Laguna), ele200 Kam'lanaut,
twe200 Vayne, fot100 Y'shtola, fit100 Noctis, zer100 Ace, tac100 Ramza, god100 / god101 Spiritus / Materia, mog100, dlc100..130 ?

**What carries over unchanged** (checked on all 34 skeletons above, `ntmod.build.NT_RIG`): the 21 core bones (`bone_2..24` ->
Hips .. ToeBase) and the finger chains (`bone_27..57`) have the same ids and parents in every NT skeleton; every 012 rig has
`l/r_fing1a` + `l/r_fing3b`. So the skeleton fit and the finger mapping need no per-character work; Lightning's recipe is now
`{**NT_RIG, ...}` (her build is byte-identical to before).

**What each character still needs** (the rest of a recipe): which G1Ms of the package are body / extra parts (they differ: one100
has 16 / 13 / 53 parts, for200 4 / 11 / 11), the face (texture, part, kept rectangles, eyelid caps, lash part), parts to drop
(mouth insides, eye overlay shells, duplicates), double-sided cards (hair, capes), tags / rebinds / cape chains, the hand grip and
the weapons (NT item packages -> 012 weapon slots), and the `mod` block (folder, code, the retail models: 1p..3p, assist, _w).

## Tools
- `tools/charmod.py`: the command above.
- `tools/charmod_objx.py`: moveset <-> folder. `tools/charmod_gmo.py`: body skins. `tools/charmod_avatars.py`: avatars. `tools/charmod_magi.py`,
  `charmod_chunks.py`, `charmod_gim.py`: copies of the forge add-on's projectile, GMO-chunk and texture codecs.
- Needs Python 3.11 or newer, nothing else to install: the first run puts numpy, Pillow and scipy, at the versions in
  `tools/requirements.txt`, in `tools/.venv/` (`tools/pydeps.py`; one download, about 60 MB). Same versions everywhere,
  so a build writes the same bytes on every machine.

## Checking an effect on a copied move
Timed screenshots without a screenshot loop: a script line `<ms> shot <absolute device path>.tga` saves the picture at that game time (`android_battle.py --script`); pull the files afterwards with one `adb pull` each (never the whole game folder). `--shots` names files by whole seconds, so fractions overwrite each other. Compare the copy with the ground/retail move frame by frame: a missing effect on one of two copies points at the animation name, not the effect.

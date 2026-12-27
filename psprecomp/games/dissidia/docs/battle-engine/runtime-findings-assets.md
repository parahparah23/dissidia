# Retail facts from the runtime docs: roster, moves, assets, effects, audio, formats

Retail-game facts moved here from `docs/roster.md`, `runtime/roster.cpp` and the other runtime docs. Everything is tagged
[L] (from a repo doc or log) unless noted. Our own hooks are named only as "(runtime: file function)" to help find code.
Sections are per source doc.

## 1. charId-indexed tables and the character roster (from roster.md, roster.cpp)

Retail has 32 playable charIds (1..32), id 33 is a half-used spare (object-table entries carry charId 34 [L: roster.md]).
Code strings are 8-byte NUL-padded ids (`fiv100` = Bartz) spliced into asset paths `obj/p_%s_1p.gmo`,
`menu/JP/.../p_%s_1p.gim`, `voice/.../voice_p_%s_00.scd` [L: roster.md]. Overlays load at 0x089DD4C0; file offset =
vaddr - 0x089DD4C0 + 0x54 (a `work/OVL_*_APP.bin` without the header: vaddr = 0x089DD4C0 + file offset) [L].

### 1.1 Per-charId tables (35 slots unless noted)

| Address | Module | Indexed by charId | Elem | Notes |
|---|---|---|---|---|
| 0x089D6CA8 | EBOOT | voice bank code strings, read by `FUN_088A3A94` | 4 (ptr) | the loader fills 35 x 12-byte voice slot records in a caller buffer; loop bounds `slti 0x23` at 0x088A3BBC / 0x088A3C08 / 0x088A3C78 |
| 0x08AFBC68 | battle | story / encounter face-in names, used by `FUN_08AF6B70` (refs `lui`/`addiu` 0x08AF6D00 / 0x08AF6D18, patched pair in the runtime 0x08AF6CAC / 0x08AF6CC4) | 4 (ptr) | |
| 0x089EA3C0 | menu | arcade last-chara gim names, `FUN_089E9EB4` (`lui` 0x089E9EC4, `addiu` 0x089E9ECC) | 4 (ptr) | |
| 0x089EC568 | menu | arcade select `p_%s_1p.gim`, `FUN_089EA4D0` (refs 0x089EA4D4 / 0x089EA4DC); charId comes from the caller, unbounded | 4 (ptr) | |
| 0x08A544E0 | menu | charId -> name text record (refs 0x08A541A0 / 0x08A541A8, guard `slti 0x23` at 0x08A54194) | 4 | |
| 0x08AFB6E8 | battle | Opponent Info name text ids: two u32 per charId (id, alt id), -1 = none; read by `FUN_08AF8F58` and `FUN_08AF9C6C` (refs 0x08AF90F0 / 0x08AF90F4 and 0x08AF9DB0 / 0x08AF9DB8) | 8 | 35 rows, no bound check; the alt column is chosen by a flag of the record |
| `FUN_08A85ECC` -> 0x08A864D0 | menu | Quick Battle grid record; halfword at +8 is the tile id | 12 | 33 rows. Callers bound charId with `slti 0x21` at 0x08A7F30C and 0x08A8019C |
| `FUN_08A85ED8` -> 0x08A8665C | menu | second grid table, directly after the first | ? | callers 0x8A81BB8, 0x8A81FB8, 0x8A8255C, 0x8A82F94 |
| 0x08A87C82 | menu | 34 tile sequence ids of the grid | 2 | fixed 34-tile layout |
| 0x08A54638 | menu | 36-word table copied to the stack by the info panel `FUN_08A54028` (portrait) | 4 | id >= 35 shows no portrait |
| ~0x08A6CAD0 | menu | party panel portrait table, 6 bytes per charId (users 0x08A6BF3C / 0x08A6C098 / 0x08A6C450) | 6 | |
| 0x08AA8864 | menu | 10-byte record per charId (index charId - 1): sprite frames of the two portrait layers (+0/+4 node S+168, +2/+6 node S+172) and a value kept at S+7780. Read by both player-side setup-panel binders 0x08AA44AC and 0x08AA6148 | 10 | records for charIds 1..32 only (24..31 repeat Warrior of Light); the opponent-side binders do not read it |
| 0x089CBC98 | EBOOT | per-character save record id list, 31 entries; record = 0x778 bytes at `*(0x089D712C)+0xF58` | 0x778 | `FUN_088CB3B4` = id -> index, `FUN_088CB164` = record (unknown id returns a dummy record); unlock flags live here |
| 0x089D7BE0 | EBOOT | table of 20-byte entries, -1 terminated, no free room | 20 | |
| 0x08B009FC / 0x08B04510 / 0x08AE4568 | menu | Customization pictures: binders pick `base + charId - 1` with base 0x0C2A (strip), 0x0C09 (plate), 0x0C4B (tile) | | binders `FUN_08AE3B14` (charId a3: strip, plate), `FUN_08AE10B8` (charId t0: tile), `FUN_08B03FF8` (charId a2: strip, plate), EBOOT `FUN_088D5638` (charId a0 and t3, table t0; skips ids >= 35). Entity ids = 0x0C00 + entry in `menu/menu_pk_customize_gim_0.bin` (146 entries): strips 42..74, plates lpk 9..41, tiles 75..107 (33 pictures each, charIds 1..33) |

The overlays contain 36 `slti reg,reg,0x23` charId-validity sites (0x089F4E88 0x089FAC14 0x089FC410 0x089FC458 0x089FE908
0x08A05094 0x08A1BE20 0x08A4CABC 0x08A53FD4 0x08A54194 0x08A6A074 0x08A6A8DC 0x08A6AA14 0x08A6AD88 0x08A6BEE8 0x08A6C044
0x08A6C3FC 0x08A802D8 0x08A803E4 0x08A80474 0x08A8169C 0x08A8170C 0x08AB1C94 0x08AE4474 0x08AF35AC 0x08B16B64 0x08B17360
0x08B3294C 0x08B35E48 0x08B36214 0x08B386CC 0x08B38868 0x08B3A704 0x08B3AAB4 0x08B40954 0x08B40FD0). Classified [L: roster.md]:
* loops over fixed 35-element arrays or 35-bit sets (id >= 35 is simply not visited): 089F4EDC 089FAC68 089FC464 089FC4AC
  089FE95C 08A050E8 08AE44C8 08AF3600 08B16BB8 08B173B4 08B329A0;
* validity checks in front of code that only calls `FUN_088CB164` / `FUN_088CB3B4` or stores / compares the id: 08A1BE74 (settings
  validation, resets id to 1) 08A4CB10 08A6A0C8 08A6A930 08A6AA68 08A6ADDC (party panel) 08A8032C 08A80438 08A804C8 08A816F0
  08A81760 08AB1CE8 08B36268 08B38720 08B388BC 08B3A758 08B3AB08 08B409A8 08B41024;
* guards of code that indexes a per-charId table (see the table above): 08A54028, 08A6BF3C, 08A6C098, 08A6C450;
* unclassified: 08B35E9C compares a value returned by `FUN_08912AE8`, probably not a charId.

Other fixed-capacity retail structures [L: roster.md]:
* `FUN_088D5AC8(buf, 0x23, ...)`: builds the unlocked character id list, capacity 35; Quick Battle's buffer is a field of the
  select screen struct (`this->0x14C + 0x974`, capacity `ori a1,0x23` at 0x08A87AA0, other live fields follow at +0xA8C).
* Package file index: `FUN_08871938` reads it into a fixed BSS buffer `0x09B26BC0`, size 0x20F8C (next global 0x09B47B50). Only four
  functions reference it: the loader, `FUN_08871674` (count = `*(u32*)(base+8)`), `FUN_08871684(idx)` (`&entry[idx]` or 0),
  `FUN_088713E4(obj, path)` (by-name lookup: CRC through `FUN_08871288`, binary search with `hi` starting at `count`, then a
  one-entry cache in `obj+8` / `obj+88`). The lookup may read `entry[count]`. The entry count is a u32 in the file header.
  PACKAGE object table: sector 4 (crc 0x93307C1C), entries at 0xA0A8, 1172 entries of 0x44 bytes, charId at byte 6.
* Objentry record (0x44 B): name at +0x24 (16 bytes, finds the body GMO), file stem at +0x34 (16 bytes, `p_fiv100`,
  `p_fiv100_w`, `p_fiv100_a`). The engine builds `obj/<stem>.objx` (the body's move / motion script) from the stem and the body
  object constructor `FUN_0883975C` copies it to `this+0x4CC`. Without a stem the actor has no script and never acts.

### 1.2 Quick Battle select grid (menu overlay) [L: roster.md]
* A fixed 10 x 4 matrix, cell = row * 10 + col. Cell records at `*(obj+0x28)+0x678+8*cell` (40 max):
  `{u16 flags (bit0 = active), u16 slot, u16 charId, u16 pad}`. The d-pad helper 0x08A7FC68 tests the active bit of
  `row*10+col`. `FUN_08A7F2B4` finds the cell index whose table tile matches an id.
* Slot -> cell (`FUN_08A7FB00`..): `cell = slot + 2`, `+2` more when `slot >= 6`, `+2` more when `slot >= 26`. Slots 0..5 = row 1 cols 3..8,
  6..15 row 2, 16..25 row 3, 26..31 row 4 cols 3..8 (cells 32..37). Slots 32 / 33 fall on cells 38 / 39 where the random "?" tile goes
  when 32 characters are listed. The list is compacted: only unlocked characters take a slot, in list order.
* Free cells 0, 1, 8, 9, 30, 31 have no sprite; cells 0/1 sit under the hand cursor, 8/9 under the big art.
* Screen struct S = `*(obj+0x28)`, 0x7DC bytes from `FUN_0885C6CC` in the init function `FUN_08A80D8C` (`ori a1,zero,0x7DC`).
  Fields: +0x404 pointer A to the layout's sheet array, +0x408..+0x58F handles H[98], +0x590 text base, +0x594 name text handles (20),
  +0x5F4 sheet base index, +0x5FC / +0x600 first-visit record and slot, +0x678 cells, +0x974 list buffer, +0xA8C live fields.
  (See also menu-quickbattle.md 10.2.)
* The tile image of slot s is NOT in H: it is bound on sheet object `A[S[0x5F4] + 2 + s]` by `FUN_08A7FB54` -> `FUN_088D0984(heap, sheet, byte, frame)`
  (frame = `lhu 0x36(*(obj+0x1c)) + record.f0`). `H[20+s]` is only a node (`FUN_088DAA40(sheet, quad 0)`), positioned from layout quads through
  the table at 0x08A86218 (`FUN_08A85E74`) and `FUN_08A7F398`.
* The 98-entry sprite creation table is at 0x08A85EE8 (`FUN_08A85E68`): entries {quad/frame, sheet idx, quad idx, flag}; entries 20..53 = slot tiles,
  59..90 = backdrops on one shared sheet. Count test `slti 0x62` at 0x08A82060, 0x08A8212C, 0x08A81C24.
* Layout data: SEQ pack `menu_pk_upper_chara_select_seq_0.bin` = 0x24-byte header then 0x20-byte quad records
  `{u16 x0,y0,x1,y1; 8 zero bytes; 4 x RGBA}`.
* Sites using H with a variable index: 0x08A7EC34/EC50, 0x08A7F410/F438/F454, 0x08A7F628, 0x08A80ADC/B10/B30, 0x08A80B94, 0x08A81C18,
  0x08A82058/20CC/20F0/2104/2120, 0x08A84E94/EA8/ED4/EE8 (H[0], H[1]). Fixed-index uses 0x410..0x4F4 are about 60 sites in 0x08A7E000-0x08A86000.
* Other functions: `FUN_08A84FD4` layout, `FUN_08A80A4C` check per tile, `FUN_08A810A4` selected animation, `FUN_08A7EB80` teardown, `FUN_08A81BB8`
  (slot 0 under the hand, S+0x600), `FUN_08A812FC` (a side's first visit), `FUN_08A8019C` / `FUN_08A7F30C` (grid callers of 08A85ECC).
  Runtime hooks: roster.cpp `grid_table_hook`, `grid40_install`, `layout40`.
* Sprite node `FUN_088DAA40` (88DA8E8 = tile definition of a sheet as `FUN_088D0700` does for layout sheets, `FUN_088D107C(heap,0,0)` = pool sheet,
  `FUN_088DA060` node destroy, `FUN_088DAB44` sheet destroy, `FUN_088D9B84(node, m)`); node fields: +0x20 flags (8 = shown),
  +0x24 owner sheet, +0x28 colour, +0x3C / +0x40 links.

### 1.3 VS screen (battle overlay `FUN_08AF6B70`) [L: roster.md]
For each of the two sides it issues these loads through `FUN_088D0810(.., path, ..)` (always, no skip on charId); the code string comes from the 0x08AFBC68 table:

| Request (code `<c>`) | Handle slot | Content |
|---|---|---|
| `menu/JP/common/chara_name/p_<c>_name.gim` | obj+4+4*side (a2 0x1A04) | 128x32 name text |
| `menu/JP/story_mode/chara2/p_<c>_1p.gim` | obj+0xC+4*side (a2 0x1A08) | 64x64 opaque face tile |
| `menu/JP/common/chara_face_in_name_r/p_<c>_face_in_name_r.gim` | obj+0x18+4*side (a2 0x1A02), only for the assist character (record halfword +8 >= 0) | 128x32 assist strip |
| `menu/JP/battle/encount/encount_text_tim2/encount_<c>.gim` | later (a2 0x226), opposing side | encounter text |

`p_<c>_face_in_name.gim` (via `FUN_08B558F0`) is the battle-prep / story strip, not used here. The string says `JP` while the package keeps the name text only
under `menu/en/...` on the EU disc. A missing mods file falls through to PACKAGE.BIN. The per-side team struct byte 0 (charId; 0xFF = empty) is
what the record builder at 0x08AF8870 and the VS builder test; party setters 0x08A48DB0 / 0x08A491E0 only fill it for a charId that has a save record.
Team structs are visible at 0x09AFB8A0 (per-side battle setup `0x09AFB8A0 + side*0x1060`). A per-side record is `34 1 0 1 -1 0 3 0`-shaped (charId, ..., halfword +8 = assist).

### 1.4 Opponent Info "Target" name [L: roster.md]
Made by the battle overlay (`FUN_08AF8F58`, `FUN_08AF9C6C` for the second layout) after building "Lv%d" with sprintf (`FUN_089347E8`): it reads
`*(0x08AFB6E8 + charId*8 + alt*4)` and, unless -1, creates the text with `FUN_0887B3EC(obj, 1, 0, id, 0, 0)`. Kind 1 = a record of the battle text bank
(ids 0..0x3E = names and alternative names), kind 0 = a UTF-16 buffer drawn through `FUN_0887D868`. Size, colour and position come from the layout.

### 1.5 Abilities screen, ability ids [L: roster.md]
* Ability id = `(owner charId << 8) | n` (0x40nn = shared supports, owner byte 0xFF). `ablt` record (system.bin): owner byte +0x1B, +2 = record of
  `ability.bin` (name), +4 = record of entry 0 of `text/<lang>/mess_pk_customize_ability_0.bin` (help). 808 records in retail.
* The menu overlay list builder `FUN_08AD6698` takes `ablt` records whose owner byte equals the edited charId (`*(P+0)`,
  `P = *(*(0x08B01CF8)+0x140)`) or 0xFF and that the learned list (`P+0xC80+0x3DE`, accessor `FUN_088B8414`) holds. Equipped slots compose
  `(set+0xB6 << 8) | n` (`FUN_088B7A88` / `FUN_088B7AB8`). HP-attack check: `FUN_08AD11BC` (only listed entries). The screen commits through
  `FUN_08AF3ECC` into the record `FUN_088CB164` returns.
* Character record (0x778 B) fields: byte 0 = charId; ability block at record+0x10: +0x762 and the +0xB6 of each of the 5 sets (0xC6 bytes each);
  learned ids at +0x3DE (150 x {s16 id, s16 AP, u16 flags}).
* Loaders: `FUN_088BA88C` -> `FUN_088B1CC0` (`ablt` loader) finds member `"ability.bin"` (string at 0x089CB778). It allocates
  `size + (808 - count) * 40` bytes, so more than 808 records overflow. `chrl` / `amas` are copied into heap blocks of their own size
  (`FUN_088B6E60`, `FUN_088B1B20`). `FUN_0887AC70` copies a pack member into a heap block (text object 0x09B49108).
* Callers that read the record of every learned / equipped id without a null check: `FUN_088B5254`, `FUN_0884921C` (battle use of an equipped
  slot; an id matching no comb record does nothing), CPU pick `FUN_08AB7F40`.
* Boot: `FUN_0893354C` reads main.bin (max 0x180000 bytes) and main_lang.bin (max 0x80000 bytes) into one 2 MiB block; larger fails the size check.
* Text packs: plain layout = u16 count, u16 record starts in words (records start below 64 Ki words); OFF4 layout = "OFF4", u32 count, u32 offsets
  in 4-byte units, records {u32 byte length, units}. Readers: `FUN_0887A8F0` tests the magic, `FUN_0887A800` returns a record's offset; accessors
  `FUN_0887B3EC / B500 / AD78 / AEAC / AFBC` all use it. XOR key `KEY[(record + position) % 16]`. `FUN_0887B260` allocates the file size and decodes every
  entry with `FUN_0887A6A0`. The help pack is loaded by path at 0x08B0145C in `ovl_menu_FUN_08AF7AEC`. Retail help entry 0 = 128,302 B (plain),
  entry 1 (153 KB) = OFF4 move-detail texts that `ablt` does not reference.

### 1.6 Save data [L: roster.md]
Memory card save `ms0/PSP/SAVEDATA/ULES01505GameData00/DISSIDIA.BIN`: save object `*(0x089D712C)`, from +0xF08 a 0x3ECC8-byte block; the 31
character records start at +0xF58 (0x778 each); game name at `*(0x089D6010)`. `FUN_088CB210` creates the 31 records (called by `FUN_088AB800` for
New Game and for a save reset). Profile header copy at `+0x1FDD8` (0xE8 B, see lobby.md).

### 1.7 Model memory [L: roster.md]
* Character model staging: a 0x275800 block (staging + 0x11800) taken from the main BSS heap by `FUN_0888204C`, made a heap by `FUN_0885C40C`.
  `DAT_089D4960` is the model manager; `FUN_0884417C(mgr, id, heap, size, 0)` registers a slot, `FUN_08843014` allocates `size` bytes top-down, reads the
  file there and frees it. Slot size is the constant 0x264000 (2,506,752 B; `lui 0x26 / addiu 0x4000` in battle overlay `FUN_08B45310`, ids 0x54E, 0x134, 0x408, 0x548).
  It is per file (gmo, objx, `_a`, `_w`, ... are staged one after the other). The largest retail GMO is `p_thr200_1p.gmo`, 2,280,840 B.
* `FUN_0888204C(0x780000)` at game start returns the battle model pool (heap object 0x08C15F80, used bytes at heap+8). Retail models fill ~0x77Fxxx of
  0x780000. Heap allocator `FUN_0885C6CC`. Heap block calls: `FUN_0888204C/208C` block, `FUN_0885C40C` sub-heap.
* Game-start heap layout used by the host: `0x09B80000-0x0B800000` (28.5 MiB) holds UserSbrk (64 KB), the model pool, model file heap and the effect
  allocator (first fit); image end is 0x09B80000.

### 1.8 EX Mode parts and traits [L: roster.md; see also ex-assist.md]
* EX flag = actor +0x5B2 bit 2, set by `FUN_08ACAFAC` (applies chrp +0xC trait flags 2 / 0x10 / 0x800; plays script 3000 = `_170A` phase 3 only when activated
  while being hit = EX Revenge), cleared by `FUN_08ACA77C`. `FUN_08ACB208` (per-frame EX manager) calls `FUN_08ACA4D8(on)` after the activation flash
  and at the end; that swaps the EX parts (`FUN_08ACAC60`) from the system.bin chrp row (actor +0x5A4): +0x18 = 18 x s16 draw bones shown outside EX
  (hidden in EX); +0x3C = 18 x s16 draw bones shown only in EX (+0xC bit 0x100000 = pairwise swap, Vaan).
  Retail rows (hidden / shown): Squall [48 Revolver]/[49 Lionheart], Cloud [51]/[52], Gabranth [54]/[52,53], Tidus [40]/[41], Lightning [46]/[53], Tifa []/[55],
  Prishe []/[40], Bartz [72 short cape]/[73 long cape, 74 star over his head on bone `star`, animated in all 84 motions].
* Also plays a common effect (id at actor +0x390 -> +0xC -> +0x38) and instantiates the character's FEPA records with +0x34 == 2 and +0x64 == 0 for the EX
  duration (no retail character has such a record). EX trait getters `FUN_08B343D0`..`FUN_08B3476C` test chrp +0xC bits while in EX; no retail EX trait
  gives projectile immunity.
* `FUN_08807D4C(hit object, defender)` = "may this hit object hit this defender"; called by the contact pass `FUN_08809CEC` and the melee hitbox callback.
  Hit object kind = u16 +0x2C (kind 2 = magi projectile hitboxes, `FUN_0880B05C`; 1 = melee; 3 = stage hazards); attacker (+0x18 / +0x20) kind = u8 +0x542
  (3 = wpnp summoned / thrown objects). EX Burst direct damage is `FUN_08808AE8`.
* `FUN_0880EA20(spring data, gmo model, actor)`: the last pass that writes model-space bone matrices (cape physics) before drawing. Per-actor time step
  `FUN_08838300`. Visibility table at `*(actor+0x394)+0x10C`: entries {bone, shown, alpha}; alpha 0xFF = opaque pass, 1..0xFE = translucent pass
  (`FUN_0886ADBC`), 0 = not drawn. actor +0x330 = facing.

## 2. Retail facts from runtime/roster.cpp comments
All [L: roster.cpp comments] unless marked. Runtime hook names in parentheses.

### 2.1 Data table loaders (fixed BSS buffers, no bound check)
Each loader copies its table into a fixed buffer once, then registers the pointer with a manager; lookups use the manager pointer and the table's own count
(binary search on the first byte / halfword of a row). Nothing else reads the buffers.

| Table | Loader | Buffer | Row | Size |
|---|---|---|---|---|
| main.bin `objentry.bin` (object list, rows sorted by the u16 id at +0) | `FUN_08847158(mpk)`: with an MPK finds the entry with `FUN_08869AB4(mpk, name)` and copies entry+8 bytes from entry+4; with 0 reads the loose file, max 0x13D30 bytes | 0x09AFEE58 | 0x44 | 0x13D30 B (1,194 records; retail 1,170). Next table (battle.bin `spec`) at 0x09B12B88 |
| battle.bin `wpnp` (summoned / thrown weapon objects) | `FUN_08850AB8` | 0x09B16930 | 0x3C | 84 rows |
| system.bin `chrp` (character parameters, keyed by the charId byte at +0) | `FUN_088B70EC` | 0x09B4D4A0 | 0x90 | 34 rows; the globals at 0x09B4E7C8..0x09B4E857 follow |
| system.bin `ablt` | `FUN_088B1CC0(table, size, mpk)`: 16-byte header {'ABI ', version, count, 0}, 40-byte records sorted by id; copies into a heap block of `size + (808 - count)*40`, stores the block at 0x089D7290 and the records at 0x089D7294; then loads ability.bin from the archive (size 0 = only that) | heap | 40 | 808 records |
| system.bin `chrl` (abilities learned per level) | `FUN_088B6E60`: heap block {16-byte header (count at +8), count index rows {charId, entries, absolute address of the entries, word}, the entries (8 bytes each)}; globals 0x089D7360 (block) / 0x089D7364 (index) | heap | 8 | |

The PSP volatile memory 0x08400000-0x087FFFFF is locked and loaded into by the game (`sceKernelVolatileMemLock`), so it is not scratch space.

### 2.2 Save record and character setup
* `FUN_088CB3B4(charId)` -> index in the 31-entry id list at 0x089CBC98 (-1 when absent). `FUN_088CB164(party, charId)` -> 0x778-byte record or a shared dummy.
  `FUN_088CB1EC` tests "has a record". The battle setter in the menu overlay (0x08A48DB0 / 0x08A491E0) skips a party slot without a record.
  The VS screen and battle setup copy the record's own charId byte.
* Record layout: ability block = record+0x10; 5 sets of 0xC6 bytes (set +0xB6 = owner byte); learned list at +0x3DE (150 x {s16 id, s16 AP, u16 flags}, id -1 = free);
  owner at +0x762, current set at +0x763. Writers of the owner bytes: `FUN_088CBA54`, `FUN_088B83F0`. `FUN_088B7E30` clears a learned row to {-1, 0, flags|1};
  `FUN_088B7ED4` learns an id by writing it into the first free row. `FUN_088AC760` = save object accessor (save object `*(0x089D712C)`, records at +0xF58).
* Per-side controller type = halfword +0xF34 of the setup block `0x09AFB8A0 + side*0x1060` (0 human, 1 CPU, 2 CPU with a recorded play style), set at battle
  start by EBOOT 0x0888BE30 (battle setup 0x0888BC34 stores each fighter's foe in the other's actor +0x300 via `FUN_08836DA4`). `FUN_088F8D34` clears it to 0.
  Battle request type 0 ("own save record") = `FUN_088F9BB0(side, charId, ?, cpu flag)`: sets +0xF34 = 2 only when `FUN_088C04B4(save+0x124A4, charId)` finds the
  play-style record; `FUN_088C04F8` looks the charId up in the fixed list at 0x089CBA68 = {1..22, 24..32}. Strength +0xF38 = `FUN_088C0640(FUN_088CBB3C(block))`;
  `FUN_088C0274(record, block+0xF40)` copies the play style. A charId outside the list stays at 0 (human, no pad); its brain (actor +0x5C4) keeps mode -1 and
  the AI tick `FUN_08A64400` returns at once. `FUN_088C04B4` callers: `FUN_088F5AE8`, `FUN_088F5FEC`, battle overlay `FUN_08AEF78C` (play-style recording).
  Commands the style does not list weigh 0.1 (battle overlay default at 0x08A9806C). (runtime: roster.cpp CPU control fix)

### 2.3 Menu panels bound per charId
* Battle setup panel ("Enter Battle", menu overlay 0x08AA43EC / 0x08AA44AC / 0x08AA46DC / 0x08AA6148): each side binds the big portrait to entity `0x700B + charId`
  and the name plate to `0x704E + charId` (arithmetic over the three free-battle packs). Charid 33 / 34 land on placeholder tiles 0x702C / 0x702D and the first FF
  logos 0x706F / 0x7070. `0x08AA44AC` = player portrait (sprite slot +0, left), `0x08AA6148` = same portrait and plate to slots +1 / +4 (top layer); `0x08AA43EC` /
  `0x08AA46DC` = opponent (slot +8, charId from the opponent settings at panel +1808). Both sides use the same texture, not mirrored. `FUN_088D0984` binds an entity to a sprite.
* Story map party bar (battle overlay `FUN_08B4A1AC`, once per bar update): faces are 64x32 images of `menu_pk_world_map_gim_0.bin` (entity base 0x8800). It copies a
  35-halfword table (0x08B4A7A0: charId -> entity, 0x8805 for charId 1; copy by `FUN_08935524(stack, table, 0x46)`) to its stack and looks up the lead's charId (byte at
  `[[FUN_08916FA0()+1444]]`) and the other four (halfwords behind `FUN_0891705C(FUN_0891702C())+2`). charId >= 35 ends the loop (`slti 35`); index 35 of the copy is stack
  padding. The lead's charId also reaches `FUN_08931A1C`.

### 2.4 Timeline / action engine facts
* Root motion: each tick `FUN_0882F784` adds the delta of the `trans_include` bone into actor +0x140; `FUN_08832EB8(out, actor)` (one caller, actor integrator `FUN_0883AF80`)
  turns it into the tick's world displacement (rotated by the actor's yaw, or by the whole orientation under timeline op 0x0062); the integrator adds it to the move
  vector before floor / wall / body collision. Nothing scales the travel to the target distance: no timeline op or plya field of the 30 retail characters does
  (0x0402 / 0x0811 only turn, 0x0548 adds a fixed-direction velocity), nothing moves an attacker to the target's height either (plya +0x40..+0x5C with flag +0x18 bit 0 are
  camera parameters, written by `FUN_08A60BC8` to the camera at actor +788). Op 0x0402's arg 1 only makes the turn conditional on `FUN_08838074(target)` / `FUN_088360BC`.
  Target position as read by `FUN_08836DAC`; target = `*(actor+0x2FC)`, position at +0x80, height of the feet +0x84.
* Motion index = u16 at +2 of the p_se script row at actor +0x17C (`FUN_0882F0D4` sets it together with the script id at +0x180). Motion time = actor +0x1A8 (timeline
  ticks, 60/s; the ranged dispatcher `FUN_08829930` compares event start / end ticks with it; a restart is a drop of the value). `FUN_08828EEC` = ranged event dispatcher,
  `FUN_08829104` = keyed one (a log of the events that run). Jump table 0x089C7910 (index 0x67 = op 0x0467).
* Touchdown handler of the air states (0x12 / 1; actor vtable +0xC0): `FUN_08833C98(actor, f12)`, reached from `FUN_08833818` once op 0x002D allows landing and the height
  reaches 0. It plays the landing script from `*(actor+0x314)+0xF2` (always 102 `_022A`; every caller of `FUN_08834934` passes 0x66), queues stand (script 1) and sets
  state 0. No move can pick another landing.
* `FUN_08B382B8(actor, input kind, current record or 0)` (battle overlay, called by the command input path `FUN_08B2D664`): start action. a1 is the input kind 0..4
  (0/1 = brave attack, 2/3 = HP attack; the AI helpers `FUN_08B2D80C` / `FUN_08B2D82C` pass 1 / 3), a2 = the record now running (actor +0x101C). It uses the command
  selector `FUN_0884A294(holder, actor, target, kind)` to pick the plya record, handles the landed actor (0x384 & 0x200 -> state 0), stores the record at actor +0x101C,
  plays its script (record +0x1C, `FUN_0882FA10`), queues its exit script (+0x1E) and returns 1. Returns 0 if the record has no script in the actor's script map or the
  actor's gate byte +0x198 has bit 0x80 (and not 0x40). It does not check the comb.
* Actor plya table: actor +0x390 -> +0x88 = {?, count, records of 0x74 bytes}, u16 action id at record +0. Search `FUN_0884808C`; the plya holder global is `*0x089D4974`
  (set to the actor's table by `FUN_08849B50`, which also builds the selector context; context +0x78 = direction bits, used when actor +0x5B0 bit 0 is set).
  Other plya-related globals: 0x089D4968 / 0x089D496C / 0x089D4DA8. Slot choice of `FUN_0884921C`: ground brave 0 / 1 (dir bit 0x80) / 2 (0x100), air brave 3 / 4 (0x20) /
  5 (0x40), HP 6-8 / 9-11; the ability is `FUN_08B33B08(actor, slot)`, its `ablt` record gives the command (+0xC), the actor's comb (moveset +0x8C) the command's steps.
* Chain windows: timeline op 0x0467 {0, ACTION, A, B} (ranged dispatcher, jump index 0x67) points the plya holder at the actor's table (`FUN_08B34DD4`, when actor +0x542 is
  0 / 1), looks ACTION up (`FUN_0884808C`) and adds {record, A != 0, B != 0} with `FUN_08B308D8(actor, record, a, b)` to the actor's chain list (8-byte entries from +0x1028,
  count s16 +0x1068; `FUN_08B30904` clears it; `FUN_08B30898` = current record (+0x1020, else +0x101C); `FUN_08B309C8` = cancel test, reads the list). The list only OPENS a
  chain: `FUN_08A77410` matches a press's command record against the entries with A set, `FUN_08B30930` ("an entry has A") lets a brave press through mid-action,
  `FUN_08848984` lights the input bits. Nothing starts an entry by itself.
* Magi emitters are created by `FUN_08AD0978(record id, owner actor, ...)`: from timeline op 0x0204 (through `FUN_08836CA8`) and from every link child (a1 = the parent
  emitter's owner, emitter +0x108). Chain: `FUN_08AD37A8` -> `FUN_08AD2B84` -> `FUN_08AD0978`. A magi's link_hit only spawns another magi. Projectile hitboxes:
  `FUN_0880B05C` from `FUN_08AD9CE4` / `FUN_08AD7DC4`.
* Hit objects (base `FUN_08807860`): u16 +0x2C kind = 1 melee hitbox (timeline 0x0200, `FUN_0880B8E4`), 2 projectile (`FUN_0880B05C`), 3 stage hazard (`FUN_0880B768`);
  +0x18 / +0x20 = attacking object, whose u8 +0x542 is 3 for summoned / thrown objects (wpnp: Yuna's aeons, Bartz's thrown weapons; owner at +0x5D4).
  `FUN_08807D4C(hit, defender)` returns 0 for invulnerable / already hit / same side. Callers: contact pass `FUN_08809CEC`, melee callback `FUN_088080C4`.
  `FUN_0880AD28(*(defender+0x3AC)+0x28, hit)` registers a landed hit (called by `FUN_088080C4` after the side test): sets the hit's bit in the defender's hit record and
  keeps {hit id, power, owner = hit +0x18}. EX Burst damage `FUN_08808AE8` is applied without that check. A blocked projectile: no damage, no stagger, no reflect.
* Enemy: the fighter's foe is stored in the other's +0x300; `FUN_08AB32B8(actor)` returns it (the lock-on command at 0x08A96F04 "target = enemy" compares with it).
* Dash: the control function `FUN_08B3526C` asks `FUN_08A52FE4(actor)` for the dash type from the equipped dash ability (ground 0x38 -> 2, 0x39 -> 4, 0x3A -> 6; airborne
  0x11B / 0x11C; -1 = none or air-dash count +0x1075 used up). Type 6 -> `FUN_08A50C08(actor, 1)` (state 0x19, vtable 0x08A51490); any other type -> `FUN_08A53290(actor, type)`
  (0x08B368A8: plays script 240 (242 for 0x38/0x39/0x3A, 244 for type 3), counts +0x1075 when airborne, state 0x13 (vtable 0x08A54888) with the type as argument).
  Type 3 comes from a second input `FUN_08B2FBCC(actor, 1)` (0x08B3682C, actor byte +0x197 bit 0x40). `FUN_08A50C08(actor, 0)` (0x08B35F60, R+Triangle, needs ability 0x11D
  via `FUN_08A50AF4`, flies at a kind-6 point; counts an air dash at +0x1076); kind 1 = dodge-derived dash (0x08B36894); the player's control 0x08B368B0 / 0x08B36834.
  The CPU dash is state 0x0D (`FUN_08A59CE0`, scripts 209-212) and calls `FUN_08A53290` (0x08ACBD30 / 0x08ACBD38). EBOOT state switch `FUN_08834C10(actor, state, arg)`.
  Floor height test: +0x3C0; airborne test `FUN_088374B0`.
* Trail slots: timeline op 0x042A {slot, id, bit, scale} (`FUN_08B2E1A8`) sets bit `1<<slot` in the actor's trail mask (+0x6D8; cleared every tick by the timeline
  walker) and stores {id, bit, scale, 0} at actor+0x5D8+16*slot. `FUN_0884E660` (once per frame, after every timeline) starts a trail for a slot that appears (first FEPA
  record with that id whose +0x44 mask has the bit and whose bone is drawn; filter at 0x0884E888) and stops it when the slot goes away or the actor's script changes.
  Per-actor trail state at 0x09B166F0 + 0x48*i: active mask, script id at spawn, 16 effect handles (handle +244 = bone index, -1 not found; +204 = effect object, 0 no
  instance; +208 = actor +0x4C8; +192 = record). Instance alpha applied by `FUN_0894A824`; the ch106 point history is `FUN_089672C4` -> `FUN_0896808C`.
  Show / hide of bones logged around `FUN_088372B0` (show) / `FUN_088372D0` (hide); `FUN_0886CB64` = visibility-table add (first free entry, bone 0xFF, becomes
  {bone, shown 1, alpha 0xFF}) / hide. Bone matrices: libgmo model = `*(*(actor+0x394)+0x0C)`, bones at +0x0C (0x100 B each, count u16 at +0x20), matrix at bone +0x80
  (16 floats, translation [12..14]); visibility count u8 at `+0x8E`; actor +0x330 = model -> world matrix (copy of actor +0x00, `FUN_088344C8`); spring-bone pass `FUN_089B11CC`.
* Other actor fields: actor +0x2F8 -> objentry record, byte +6 = charId; chrp record byte 0 is the charId; EX state actor +0x5B2 bit 2; `FUN_08B34378` = EX trait getter helper
  (also needs the chrp record at +0x5A4).
* Misc: EBOOT `FUN_088A9DE8` = play a FEPA record on a bone (effect); `FUN_088AA5B8`, `FUN_08850888` (not described in the source); heap used by overlay hooks: overlay id 1 = battle
  overlay resident (first word of its window).

## 3. Spring bones (cape / hair / cloth physics) [L: spring-bones.md; confirmed there against the generated code]
Data: ARC entry type 6 (tag `p_xx`) of `obj/p_<code>.objx` (`_a` / `_w` files carry their own copy).
* `FUN_088459E0` (character resource load) looks up ARC entries by type with `FUN_0885CA3C(arc, type)` and stores copies in the resource: type 5 -> +0x18, type 7 -> +0x1C,
  type 8 -> +0x20, type 6 -> +0x24.
* Body constructor `FUN_0883975C` (0x08839B64..0x08839C3C): `actor+0x390` = that resource; allocates the 0x40-byte spring object, `FUN_08810414(obj+0x18, *(res+0x24))`,
  stores it at actor +0x398, then `FUN_0880D82C(obj, actor)` builds the per-bone runtime entries (entry flag +0x152 = limits active when any of the four limit values is inside (-pi, pi);
  retail uses +-180 / +-360 deg for "no limit").
* Bone length: GMO bone BlindData chunk 0x80F1 `DISTANCE` (payload `"DISTANCE\0\0\0\0"` + f32); `FUN_0886DFC0` reads it per bone into the float table at `*(actor+0x394)+0`
  (index = bone number); `FUN_0880D82C` copies it to entry +0x160. The simulated point is the bone's tip (length, 0, 0) in the bone frame (game bones point along local +X).
* Per-frame: `FUN_0880EA20` (called from `FUN_08B30814` for battle actors). For each entry in file order: pinned by an event (entry +0x150 = 0, ops 0x0227 / 0x0216) follows the
  animation, else gravity + velocity (v += 9.8 dt, p += 4.9 dt^2; constants 0x411CCCCD / 0x409CCCCD), group force, stiffness pull (`FUN_0880C430`), links (`FUN_0880C5A4`),
  sphere collision (`FUN_0880D370`), angle limits (`FUN_0880C838`), floor, write the bone's model-space matrix. Tip renormalised to the bone length every step.
  Drag read at 0x0880FA34. `FUN_089B0E78` reads the bone index at record +0. Alternative gravity frame `FUN_08868128`. Retail lists the centre chain first, parents before children.
* Event ops that address spring bones: 0x0227 `pin_physics_bone {bone, deg/tick}`, 0x0216 (pin a whole param-set group), 0x0117 ranged (rest on the animated pose).

Section header (0x24 bytes, LE): u32 version = 2; sphere count / offset (+4 / +8, 20-byte records); parameter-set count / offset (+0xC / +0x10, 0x1C-byte records); link-param count /
offset (+0x14 / +0x18, 8-byte records); spring-bone count / offset (+0x1C / +0x20, 0x40-byte records). Counts of parameter sets and link params are not stored at runtime
(indices are not range-checked).

Runtime object at actor +0x398: +0x18 sphere count, +0x1C spheres, +0x20 bone count, +0x24 bone records, +0x28 parameter sets, +0x2C link params, +0x30 sphere work (16 B each),
+0x34 entries (0x170 B each), +0x38 per-group state (24 B each, +0x14 = 1.0), +0x3E group count = highest param-set index + 1 (s8). Entry: +0x150 pinned flag, +0x158 -> bone record,
+0x15C -> parameter set, +0x160 bone length, +0xD0 frame matrix.

Spring-bone record (0x40 B):

| off | type | meaning |
|---|---|---|
| 0x00 | s16 | GMO bone index that swings |
| 0x02 / 0x04 | s16 | collision groups A / B (spheres whose group equals; 0 = none) |
| 0x06 | s16 | parameter-set index (= "physics group" of ops 0x0216 / 0x0117) |
| 0x08 / 0x0C | f32 | angle limit 1 min / max (rad) [axis G] |
| 0x10 / 0x14 | f32 | angle limit 2 min / max (rad) [sideways G] |
| 0x18 | u8 | floor clamp on (tip above actor+0x84 + [0x1C]; only in some modes, a global flag gates it) [meaning G] |
| 0x19 | u8 | gravity through the entry's frame matrix (entry+0xD0); set on almost all cloth / hair, 0 on weapon chains [meaning G] |
| 0x1A | u8 | alternative gravity frame (`FUN_08868128`); never set in retail |
| 0x1B | u8 | ignore the group force / wind; set twice in retail ["wind" G] |
| 0x1C | f32 | floor offset for 0x18 [G] |
| 0x20 | 4 x {s16 bone, u8 at_tip, u8 link_param} | distance links (bone -1 = empty; at_tip 1 = the linked bone's tip, 0 = its joint) |
| 0x30 | 4 x {-1, 0} | never read |

Parameter set (0x1C B): +0 stiffness (pull of the tip toward its animated rest position, x dist x 0.5 x time scale), +4 pull clamp (retail 0, twice 0.03), +8 / +0xC / +0x10 per-axis drag in the
bone frame (quadratic, clamped 0..1, retail mostly 0.1) [G], +0x14 push-out / friction on sphere hit (retail 0 except twice) [G], +0x18 never read.
Collision sphere (20 B): s16 group, s16 bone, f32 x y z (offset in the bone's frame), f32 radius (compared to the tip distance at +0x10). Link parameter (8 B): f32 a, f32 b = spring rate of a distance link
(`FUN_0880C5A4`: b or a depending on stretched / compressed [G], x 0.5 x time scale, capped; retail 0.03..0.5).
Retail extent: up to 20 spheres (Kain: 20 spheres, 5 groups) and 16 bones. Cloth chains: Cecil for100 3 chains x 3 bones (anchor `*_c` not in the list; set 0 = stiffness 0, drag 0.1; top limits [-30..120] [-180..180];
spheres chest bone 17 [0.09, 0.12, 0] r 0.27, hip bone 3 [0.214, 0, 0] r 0.2; link param 0 = [0.1, 0.0]); Exdeath fiv200 stiffness 0.1 / 0.05 / 0 top to hem; Cloud sev100 skirt stiffness 0.3 drag 0.4.
No / almost no physics: Vaan gst120, Feral Chaos org210 (empty set, 36 byte header only), Shantotto gst100, Squall eht100, Tidus ten100, Ultimecia eht200.

## 4. Spawned objects: wpnp table, hold_prop, summon_object [L: spawned-objects.md]
`wpnp` is a section of battle.bin (ARC, in main.bin) loaded by the battle parameter pack loader `FUN_088135D4` (sections atkp, spec, nekp, scrb, camr, chrg, scra, wpnp). Header `{u32 version = 11, u32 count = 84}`,
84 rows of 0x3C bytes, copied to 0x09B16930 by `FUN_08850AB8`; row lookup by index `FUN_08850A40`.

| Offset | Type | Meaning |
|---|---|---|
| +0x00 | u32 | own index |
| +0x04 | u16 | owner charId (25 Gilgamesh, 28 Yuna, 9 Bartz) |
| +0x06 | u16 | flags (0x0100 sets object +0x614, tested when a held prop changes row; 0x0020 / 0x0080 tested at spawn; meanings not traced) |
| +0x08 | u16 | objentry id of the object (file stem at objentry +0x34 -> `obj/<stem>.objx` + `.gmo`) |
| +0x0C | s16 x 8 | the prop's own atkp table (`prop_hit` 0x045B modifier; Gilgamesh only) |
| +0x1C | s16 | script played at spawn (own motion_map; `FUN_0882FA10`); 0 = none |
| +0x22 | s16 | effect record started on the object at spawn from the object's own bank (`FUN_088A9DE8`; Gilgamesh 104 `FIV211_WEP`) |
| +0x2A / +0x2C / +0x2E | u16 | objentry id used instead of +0x08 for a manikin owner (`_ZAKO`), an assist (`_A`), both (`_ZAKO_A`) |
| +0x30 | s8 x 8 | hit-volume groups (`prop_hit_volume` 0x025E slot -> group) |
| +0x38 | u8 x 4 | probably weights of the random pick `FUN_08850574` rolls (`rand % 101` against the running sum) [G] |

Retail rows: 0-14 and 32-76, 83 Yuna (w_ten111..115, scripts 8101-8103 EX Burst, 100xx summons); 15-22 Gilgamesh (w_fiv211..218, no script, effect 104); 23-31 no object; 77-82 Bartz (w_fiv101..106).
Events (fighters only, spawn only in the range's first 2 ticks: `now - start < 2`): `hold_prop` 0x075A = handler 0x0882C570, `summon_object` 0x0C65 = handler 0x0882C668. An object with that id already out is kept by
`FUN_0884F1C8` (same object stays; another row of the same objentry takes the new row; whether the motion restarts, `FUN_0884EDE4`, is untested).
Args: 0 = id of the owner's bone it hangs on (0x4000 = the owner itself; Gilgamesh 37 `l_wep`, 61 `r_wep`; Yuna 55 `summon1`, 56 `summon2`); 1 = wpnp row; 2 != 0 = use the row the game picked (list
+519, `FUN_0884F90C` / `FUN_08850A64`); 3 != 0 = let go (`FUN_08851078` sets +0x611 and clears the id); 4 / 5 = fade-in / fade-out ticks; hold_prop 6 = start time of the object's script;
summon_object 6 / 7 / 8 = x / y / z offset in the bone frame (local matrix object +0x550), 9 != 0 = on the owner's root (+0x612), 10 / 11 != 0 = on the other object with id arg 11 (+0x613, +0x60C; `FUN_088513BC`).
Spawn path: `FUN_08850574` -> `FUN_0884FA84` builds the object (`FUN_08850BE0`, kind 3), owner / id / let-go at +0x5D4 / +0x60A / +0x610 (`FUN_08851058`), starts the row's script, plays the row's
effect, then fade-in. Every tick `FUN_08851078` sets its matrix from `FUN_08851480`: bone `id` of the owner (`FUN_08836648` -> `FUN_0886B4CC` x the owner's world matrix) x the local offset.
Child list at actor +0xD64 (16 x 0x20). Gilgamesh's EX Mode weapons (ids 23/49, 25/51, 27/53) are spawned by overlay code (`FUN_08A4C4C8` ...). Aeons: timeline in their own objx; `fade_self_in` 0x0109,
`summon_effect` 0x0335 (effect from the owner's bank on the object's bone). `prop_effect` 0x055F plays a trail record from the prop's bank, `prop_fade` 0x0360. Open: the Gilgamesh roll (list +516..+519), `pad`
0x400 / 0x500 mode byte on some Yuna events.

## 5. Effects (from effects.md) [L]
* FEPA record (260 B): offset (m), rotation (deg), scale, FEP name index, lifetime +0x30 (frames; event 0x0219 arg 2 replaces it), start delay +0x74, follow time +0x78, attach bits +0x7C (0x1 place once,
  0x2 rotation from root, 0x4 position from root, 0x8 keep bone scale, 0x80 = not motion-bound), target +0x70 (0 = named bone; 1 = the character's own world matrix, bone name ignored: `FUN_088A82D8` -> owner
  vmethod +16 = `FUN_0881476C` -> char +1208 object; 4 = global object 0x09B4D440, not traced), motion name +0xC8, mask +0x44, id +0x34.
* A fighter's motion start (`FUN_0883C2E8` stores it at char +1316, then `FUN_088A98B4` -> `FUN_088A9E90` -> `FUN_088AA844`) plays every FEPA record of its model whose motion name is that motion and whose
  attach bits lack 0x80, from the motion's first tick. A record an event also names plays twice.
* 1 effect frame = 1 tick (60/s). Effect space has Y, Z flipped. GE blend words: 0x000A0600 additive, 0x00070600 alpha blend, 0x000A0602 subtract. Body stop (`d`): 0 fade 30 frames, 1 fade 15, 2 vanish, 3 loops
  stop and pieces play out. Components (channel): 1-9 position / rotation / scale, 10 flipbook, 11 mesh, 14 matrix + facing (byte 1: 0 world, 1 camera, 2 upright to camera), 15-17 colour, 18 / 151 start
  other nodes, 20 scrolling mesh, 21 particle emitter, 61+62 flicker, 105+106 weapon trail, 107 screen flash, 109-111 zoom / rotation blur, 101 shockwave ring, 100 / 102 / 103 / 95 sparks, rays, points. Unused by
  retail: 30, 53-57, 63, 78, 108, 119.
* Event 0x042A record 9999 picks the first FEPA record with id 9999, +0x34 = 0, bit `arg2` set in +0x44 and a bone the model has; `arg3` scales it. Event 0x022E sets the blade's hit reach, not the visual trail.

## 6. Timeline event ops (copied from moves-and-events.md, traced 2026-10-23 in the EBOOT and battle overlay) [L: moves-and-events.md]
Per-op write-ups with addresses: docs/archive/event-ops/A.md .. N.md. Confidence words below are that doc's (confirmed = code shows it end to end; strong = one link inferred).

### 6. How events are dispatched
- **Op encoding:** op = (number of u32 args << 8) | code. The handler is picked by the low byte (code).
- **Ranged events:** dispatcher `FUN_08829930` (table 0x089C7910, codes < 0x7D).
  - Owner = the motion player at actor+0x130, so its +0x60 is actor+0x190, the per-tick flag block.
  - Per tick: keyed events run first, then the flag block is cleared, then ranged events run. So a ranged flag is on for exactly the ticks of its range.
- **Keyed events:** `FUN_0882CEC0` (table 0x089C7B08, codes < 0x38), called from the walker `FUN_08829104`. The event's `x` byte 0 must match `*(*(owner+0x4C)+4)`, which looks like a phase/owner filter.
- **Confidence levels:** **confirmed** = the code shows the behaviour end to end. **strong** = the mechanism is clear, but one link is inferred. Neither has been tested in the game yet.

### 6. Moves, combos, cancels
| Name | Op | What it does | Confidence |
|---|---|---|---|
| `hit_window` | 0x0200 | Attack is active `{hit, group}` | confirmed |
| `weapon_volume` | 0x0112 | Second hit volume over the window | confirmed |
| `chain_window` | 0x0101 | Next press of the combo accepted | confirmed |
| `chain_followup` | 0x0467 | Chain window that also offers action `arg1` as a follow-up when the input matches; arg2 = 1: even on a miss; arg3 = 1: input accepted mid-action. Not automatic. | confirmed |
| `chase_window` | 0x0120 | If this hit (`arg0` atkp) blew the foe away (blow-away scripts 700/701/750/751), a press starts the Chase | confirmed |
| `forced_hit` | 0x0108 | Hits the foe with atkp `arg0` at once, with no hitbox or range check (EX Bursts) | confirmed |
| `can_act` | 0x0005 | Neutral: may attack, block, dodge (+0x190 bit 1; attack gate vtable +0x150, block gate +0x158, dodge, R+△ dash). Stand, idle and fall motions carry it for their whole length. | confirmed |
| `can_act_now` | 0x041E | End of recovery: may act at once, skipping the idle-state checks. Non-zero args set more bits (unknown; retail uses all 0). | strong |
| `dodge_cancel` | 0x0028 | May dodge out of the move; the CPU picks its next move from here | strong |
| `dodge_cancel_if_foe_free` | 0x0059 | Same as `dodge_cancel`, but only while the foe isn't in a hit reaction | strong |
| `attack_over_cpu` | 0x0022 | The dangerous part is over; read only by the CPU AI (punish timing) | strong |
| `cpu_hint` | 0x0029 | Read only by the CPU AI (repositioning / threat check) | strong (CPU-only), weak (exact use) |
| `invincible` | 0x0006 | Incoming hits pass through; own hits still land (dodges: ticks 0–20) | confirmed |
| `no_assist_cancel` | 0x006A | Can't be cut short by Assist / EX Revenge (0x0069 forces the cut) | strong |
| `cant_be_pushed` | 0x0049 | Other fighters are pushed off this one | strong |

### 6. Movement
| Name | Op | What it does | Confidence |
|---|---|---|---|
| `face_target` | 0x0402 | Turn toward the current target, arg0 = max degrees per tick | strong |
| `turn_to_opponent` | 0x040B | Turn toward the opponent (+0x300), arg0 = max degrees per tick; arg2 / arg3 skip turning while the foe evades or reels | confirmed |
| `homing_dash` | 0x0D10 | Dash toward the foe (state 0xF): speed, tracking ticks, height, angle, stand-off distance, arrive radius, max ticks, vertical speed, stop flags | confirmed |
| `air_motion` | 0x000A | No ground snapping; counts as airborne | high (earlier notes) |
| `ground_follow` | 0x0015 | Keep the feet on the floor | medium-high |
| `follow_floor_slope` | 0x0032 | Movement is projected onto the floor's slope | medium |
| `landing_allowed` | 0x002D | Lands when the height reaches 0 | high |
| `keep_motion_when_falling` | 0x0023 | Keep this motion when converted to a fall | high |

### 6. Look and sound
| Name | Op | What it does | Confidence |
|---|---|---|---|
| `show_part` / `hide_part` | 0x011B / 0x011C | Draw / hide a part for the range (it flips back when the range ends) | confirmed |
| `show_part_once` / `hide_part_once` | 0x010B / 0x010C | Draw / hide a part from this frame on | confirmed |
| `bone_effect` | 0x042A | Effect on a bone while the range runs. `{slot 0–15, record (9999 = weapon trail, 8888 = other weapon/hand effects), record bit, scale}`. Spawns only if the bone's part is visible. | confirmed |
| `effect` | 0x0219 | Plays an effect (FEPA record id) | confirmed |
| `effect` (ranged) | 0x0219 | Not an effect: each tick moves him toward the target (its position + arg1 in height) by up to arg0 m (`FUN_08834E08`); the JSON field `effect` holds arg0, a float | strong |
| `face_texture` | 0x0214 | Face texture pattern `{group, pattern}` for the range (groups 0/1 probably the eyes, 2 the mouth); goes back to default 1–2 ticks after | confirmed (group meaning strong) |
| `pin_physics_bone` | 0x0227 | Hair/cloth spring bone follows the animation, at most arg1 degrees per tick (180 = snap) | strong |
| `motion_camera` | 0x030C | Cinematic camera from the model's `camera_include` (arg1 = 0) / `camera2_include` (1) bone; arg0 = preset | confirmed |
| `sound` | 0x0303 | Sound effect | confirmed |
| `voice` | 0x0315 | Voice line `{voice id, only if alt off, only if alt on}`; ids like 1810xxx | confirmed |
| `footstep_sound` | 0x060F | Footstep / landing / impact sound chosen by floor surface and footwear, plus a ground effect at a foot | confirmed (kind names weak) |
| `ground_dust` | 0x0422 | Dust / splash where that bone meets the floor `{bone, offset, size, variant}` | confirmed |
| `screen_shake` | 0x0306 | Camera shake | |
| `summon_effect` | 0x0335 | Summons only: the owner's effect attached to the summon `{effect, lifetime, bone}` | strong |

### 6. Round 2: everything else the retail fighters use

#### Combat and cancels
| Name | Op | What it does | Confidence |
|---|---|---|---|
| `hit_window_fire` | 0x0743 | Hit window `{hit, group}` that fires projectile arg2 on contact; arg4 = 1 shows caption arg5 | confirmed |
| `guard_counter_hit` | 0x027B | Hit window that is live only after your guard blocked something (Exdeath) | confirmed |
| `chain_window_if_hit` | 0x0278 | Chain window that opens only if hit `arg1` landed (Firion: always); arg0 = CPU flag | strong |
| `chain_followup_if_hit` | 0x0579 | `chain_followup` gated on a hit you landed (args shifted by one) | confirmed |
| `can_act_now_if` | 0x047A | `can_act_now`, only if the move hit (arg2 = 0) or only on a whiff (arg2 = 1) | strong |
| `dodge_attack_cancel` | 0x003A | End of dodges: Brave, HP and EX inputs may start a move | confirmed (buttons strong) |
| `brave_attack_allowed` / 0x0037 (ranged) | 0x0036 / 0x0037 | Only the Brave / only the HP input may start a move now | strong |
| `act_after_guard` | 0x0158 | After a successful guard, may act at once (Jecht Block) | strong |
| `can_guard` | 0x0072 | May block or start a guard-type move as if neutral (Exdeath) | strong |
| `dash_cancel` | 0x016C | Dash-cancel window (arg = only after a hit) (Kain) | strong |
| `no_jump` | 0x004A | Jumping blocked (Kain's dash) | confirmed |
| `timed_input_latch` | 0x004C | A press during the range voids later timed-input windows (Jecht's timed combos) | strong |
| `force_assist_cancel` | 0x0069 | Assist / EX Revenge cancel always allowed (opposite of `no_assist_cancel`) | confirmed |
| `invincible_with_ability` | 0x0047 | Invincible, only with ability 0x136 (dodges 0–40: doubles dodge invincibility) | confirmed |
| `wakeup_invincible` | 0x017C | After a blow-away down, invincible for arg0 ticks when you get up (ends if you attack) | confirmed |
| `perfect_dodge_window` / `perfect_guard_window` | 0x0074 / 0x0145 | First 4 ticks of dodge / block: with ability 0x41 / 0x40 a well-timed dodge/guard gets a bonus (glow + HUD icon) | strong |
| `counts_as_evading` | 0x002F | Treated as evading by the foe and the AI (not invincible) | confirmed |
| `shot_by_presses` (keyed) | 0x0633 | Fires a projectile depending on how many presses the move got (Laguna) | strong |
| `button_shot` | 0x0524 | ○ / □ during the range fires extra projectiles `{projectile, arg, cooldown, slot, button}` | confirmed |
| `projectile_variant` / `effect_variant` / `rare_variant_roll` (keyed) | 0x042D / 0x042F / 0x032E | A 1-in-N roll picks alternate projectile / effect (Tidus) | strong / confirmed |
| `timed_buff` (keyed) | 0x0B36 | Timed buff with a pulsing glow (Onion Knight, 600 ticks); which stats is open | strong (stats weak) |
| `switch_form` (keyed) | 0x011E | Switch form: model, moves, parameters (Cecil Dark Knight ↔ Paladin) | strong |

#### Movement and physics
| Name | Op | What it does | Confidence |
|---|---|---|---|
| `ground_homing_dash` (keyed) | 0x0925 | Ground homing lunge `{speed, track ticks, angle, distance, arrive radius, max ticks, …}` (was mislabelled `weapon_trail`; the old name still packs) | confirmed |
| `lunge` | 0x0548 | Straight lunge: speed arg2 along the facing pitched arg0°; arg3 = only without a target, arg4 = after the homing dash | confirmed |
| `ground_slide` | 0x044F | Short slide on the ground `{angle, speed, skip if target, after homing}` | strong |
| `chase_dash` | 0x001D | Chase dash toward the foe (state 0xA) | confirmed |
| `take_off` (keyed) | 0x0123 | Switch to air action where ground-follow hands over to air motion | confirmed |
| `enter_state` (keyed) | 0x0000 | Enter the movement state the move armed (jump fall, dodge, knock-back, homing …) | confirmed |
| `steer_during_move` | 0x0518 | The stick steers during the move `{turn ×, speed ×}` (Kuja, Ultimecia) | strong |
| `turn_or_swivel` | 0x0811 | arg2 = 0: turn to the target; arg2 = 1: twist the drawn body toward it within limits | confirmed |
| `turn_to_target` / `turn_to_target_or_aim` | 0x046D / 0x086E | Turn to the lock-on target (fallback the foe), with reeling / guarding conditions | confirmed |
| `face_flight_direction` | 0x0210 | Face along your own velocity (blow-away reactions) | strong |
| `stop_turning` (keyed) | 0x0024 | End any turn in progress | strong |
| `aim_bones_at_target` / `aim_bones_at_foe` | 0x0D64 / 0x0D63 | Up to two bones aim at the target / foe within limits (guns, bows) | confirmed |
| `no_body_collision` | 0x0013 | Pass through fighters (dashes, EX Bursts) | confirmed |
| `heavy_body` | 0x004B | Push mass ×10 | confirmed |
| `stop_momentum` | 0x0038 | Zero velocity each tick (floating fighters) | confirmed |
| `floating_physics` | 0x0030 | Air-drag momentum; landing keeps velocity | strong |
| `gravity` | 0x013B | Gravity multiplier (Emperor 0.01, Kuja 0.25) | confirmed |
| `root_motion_3d` | 0x0062 | Root motion rotated by the full body orientation | strong |
| `pull_foe` | 0x0539 | Pull the foe (and their assist) toward you | confirmed |
| `ground_contact_switch` | 0x0070 | On ground contact, switch to the action's alternate script (Kain) | strong |
| `pin_physics_group` | 0x0216 | Whole hair/cloth physics group follows the animation (642 uses) | confirmed |
| 0x0117 (ranged) | 0x0117 | A physics group's rest pose follows the animated pose | strong |

#### Look, sound, EX Bursts
| Name | Op | What it does | Confidence |
|---|---|---|---|
| `fade_self` / `fade_self_in` (keyed) | 0x0340 / 0x0109 | Fade yourself out and back (Golbez teleports) / in | confirmed |
| `fade_foe_out` / `fade_foe_in` / `set_foe_speed` (keyed) | 0x0220 / 0x011F / 0x0121 | EX Bursts: fade the foe out / in; freeze or restore the foe | confirmed / strong |
| `slow_foe_exburst` | 0x0126 | EX Burst: the foe runs at arg0 × speed (0 = frozen) | confirmed |
| `slow_motion_exburst` | 0x0134 | EX Burst: the whole game at arg0 × speed | confirmed |
| `exburst_free_victim` / `exburst_release` | 0x003E / 0x0031 | EX Burst: stop holding the victim | strong |
| `screen_flash` (keyed) / `white_flash` | 0x051B / 0x012B | Full-screen flash (white / black / red) | confirmed |
| `dim_stage` | 0x0133 | Darken the stage (arg0 × colour) | confirmed |
| `screen_shake_range` | 0x0353 | Screen shake that lasts the range | confirmed |
| `caption` (keyed) | 0x021D | 2D caption from the character's pack (EX Burst names, move branches) | strong |
| `pulse_tint` / `pulse_tint_partner` | 0x0475 / 0x0476 | Pulsing colour tint on you / your partner | confirmed |
| `no_shadow` | 0x003D | No drop shadow | strong |
| `feathers` | 0x072C | Falling feathers from random bones | confirmed |
| `timed_effect` | 0x0466 | Effect once at a total motion time | confirmed |
| `trail_length` | 0x022E | How far the weapon trail reaches along a bone | confirmed (trail strong) |
| `sound_if_part_visible` / `sound_if_form` (keyed) | 0x0311 / 0x0312 | Sound only if a draw part is visible / in a form | confirmed / strong |
| 0x0117 (keyed) | 0x0117 | Eject a gun cartridge from a bone (Laguna, Squall) | confirmed |
| `prop_hit_volume` / `prop_hit` / `prop_effect` / `prop_fade` | 0x025E / 0x045B / 0x055F / 0x0360 | Separate weapon props (Gilgamesh): their hit volumes, hits, trails, fades | confirmed |

#### Event filters (keyed `x`, ranged `pad`)
- Low byte = **phase**: 0 = always; otherwise the event runs only when the motion_map phase of the script playing the shared animation matches. That is how one animation serves several moves.
- Next byte = **mode**: 1 = normal, 2 = EX Mode only (4/5/6/3: EX variants and actor kinds).
- Keyed bytes 2/3: actor+0xD60 (form) + 1 and setup byte 7 + 1.

#### Timeline layout (corrected)
- The header is 8 bytes: u16 motion, u8 ranged count, u8 keyed count, u16 keyed offset, u16 size.
- Ranged events start at +8 (what the tools call the "header slot" is just ranged event 0).
- A timeline may have no ranged events: `charmod_objx` handles that since round 2, and all 2,748 retail timelines decode and re-encode byte-exact.
- The game finds a timeline by motion id, first match.

### 6. Settled in round 2 ([N.md](../archive/event-ops/N.md))
- **`can_act_now` args:** any of arg0/2/3 blocks jump, dash and steering (attack, block, dodge still work); arg2 = next move must differ, arg3 = must be the same move, arg1 = no hit-confirm cancel. 22 retail uses are non-zero.
- **`motion_camera` presets:** 0x38-byte records from the runtime-loaded `camr` section (spring constants, blend rates, look distance, flags: smooth follow, look at foe / self, keep up vector, freeze foe …). The preset values themselves are in `camr`, not yet dumped.
- **`face_texture` groups:** numbered per model (TexAnm block names); 0/1 = eyes, 2 = mouth for the fighters; Shantotto's group 3 needs her model.
- **Push-apart masks:** at 0x089C8130/38/40 (not 0x089D8130). They are the battle-start "anchored" bit and world-map piece bits; in battle, `cant_be_pushed` is the only push setting a move has.

### 6. Settled 31 Oct 2026 ([open-questions/](../archive/open-questions/))
- **Abilities:** 0x136 / 0x41 / 0x40 are 'fnct' effect ids, not ablt ids: Evasion Boost, Precision Evasion, Precision Block.
- **`timed_buff` 0x0B36:** args 1–6 add to physical / magic attack, defence and crit; 0 ticks, 7–10 glow colour and period.
- **0x0051 = armor:** Brave hits don't interrupt the action (`FUN_0883A150` at 0x0883A380); HP hits still do. (Round-2 "no reader" was wrong.)
- **0x0077:** read only by the CPU AI (`FUN_08A75D38` → `FUN_08A6D664`).
- **0x0071:** hits cause no reaction and no Brave loss for self and partner; the attacker's on-hit extras are skipped.
- **0x0225:** its +0x192 bit 0x20 is read by the stick-movement check `FUN_08B30544`: ground steering with turn / speed multipliers.
- **Keyed 0x0037:** ends the foe's hang from hit reaction 19. **Keyed 0x0131:** adds to Brave (formula partly open).
- **`camr`:** 10 presets of 0x38 bytes at +0x390 of battle.bin's `camr` (after a 6 × 0x94 tuning table); dumped in open-questions/projectiles-camera-props.md.
- **atkp:** +0x14 is hit-stop (game at 15 % speed for N ticks), +0x0D is orbs on hit (probably EX Force), +0x06 a second contact-effect bit, +0x07 crit bonus; see open-questions/atkp.md.
- Every unnamed event argument now has a meaning (open-questions/events.md); the Studio shows them as labels (tools/studio_ops.py ARG_NOTES) without changing the file format.

### 6. Still open
- What sets attacker +0x384 bit 0x2000 (full freeze instead of 15 % hit-stop); whether the +0x10CA orb counter is EX Force.
- The exact Brave formula of 0x0131 (actor+0x1094); what 0x0077 tells the CPU AI.
- The meaning of the 6 × 0x94 `camr` tuning fields.

### 6. Engine facts found on the way
- **Actor fields:**
  - +0x180 = current script id.
  - +0x2FC = current target; +0x300 = the 1v1 opponent.
  - +0x380 bit 8 = in an action; bits 0x800/0x1000 are set by the on-hit handler `FUN_08838734`.
  - +0x542 = actor kind (0/1 = fighters).
  - +0x534 = two 6-entry hit histories.
  - +0x5D4 = a summon's owner.
  - +0x1028/+0x1068 = the per-tick follow-up list (not a hit list).
- **Script id ranges:** 400–469 = evade/guard (400/410/440/460 dodges, 470/471 block, state 0x15); 500–798 = hit reactions; 700/701/750/751 = blow-away.
- **Shared scripts on a press:** some actions name a low script that is not in the character's `motion_map.json` (Sephiroth's Hell's Gate: action 62 `AIR_ABI_FINISH`, script 48; Lightning's spells, Gabranth's `AIR_NEAR_ABI` and others are the same). The actor never plays that id: the game's code picks the character's own script. Traced in the native build (`tools/script_trace.py`, 28 Oct 2026): Hell's Gate always starts **10060** (motion 059, the dive), then **10062** (061) when the dive hits, or **10061** (060, the action's second script at +0x10) when it reaches the ground. How the code gets from 48 to 10060 is not known yet. The Move Studio shows traced presses from `studio/traced.js`.
- **vtable:** base 0x089C7C78; slot +0x150 = "can start attack", +0x158 = "can block".
- **Manager modules:** 0x08AC9xxx = EX_REVENGE_MANAGER; `FUN_08B01B74` = ASSIST_MANAGER::Update.
- **Effects:** an effect's lifetime is at fx+0xE4. Ground-effect queue at actor+0xD08 (2 per tick), processed by `FUN_0885436C`.


### 6.x Move data chain (objx) [L: moves-and-events.md, early notes 15-16 Oct; later notes win where they differ]
* `command_list_param.bin` (`ACMD`, 23,268 B): menu layout; 40-byte records = u16 group header + up to 18 u16 command ids.
* `comb` (moveset +0x8C): header `u16 6, u16 count`, u32 offset table; command record `u16 commandId, u16 stepCount, u16 prereqA, u16 prereqB`, then steps `{u16 actionId, u16 0, u16 0xFFFF, u16 flags}`; prereqs chain combo branches.
* `plya` (moveset +0x88): header `u32 0x16, u32 count`, 116-byte (0x74) records; +0 actionId, +0x1C scriptId (10000+ = character moves).
* `p_se` type 7 = script -> motion map, rows `{u16 scriptId, u16 motionIndex, u32 phase}`; type 8 = per-motion timelines (header: u16 motion, u8 ranged count, u8 keyed count, u16 keyed offset, u16 size; ranged events from +8, `{u16 start, u16 end, u16 op, u16, u32, u32 x (op>>8)}` after a 4-20 byte preamble; keyed `{u16 frame, u16 op, u32, u32 x (op>>8)}`). The game finds a timeline by motion id, first match.
* `atkp`: 68-byte hit profiles, name at +52; +0x14 hit-stop (game at 15 % speed for N ticks), +0x0D orbs on hit (probably EX Force) [G], +0x06 second contact-effect bit, +0x07 crit bonus. `magi` projectiles, `brat` brave-attack data, `effe`, `snd_` (SSCF sound bank), `text` / `spec` (mlng text and name banners).
* Player models have ~83-86 motions, assist models 14-18. About 60 script ids are shared by every character; attacks use 6xx-8xx (the A/B/C suffix marks phases of one move).
* Script id ranges: 400-469 evade / guard (400 / 410 / 440 / 460 dodges, 470 / 471 block, state 0x15); 500-798 hit reactions; 700 / 701 / 750 / 751 blow-away. Some actions name a low script that is not in the character's
  motion_map (Sephiroth's Hell's Gate: action 62 `AIR_ABI_FINISH`, script 48): the game's code picks the character's own script (Hell's Gate starts 10060, the dive, then 10062 when the dive hits).
* vtable base 0x089C7C78; slot +0x150 "can start attack", +0x158 "can block". Manager modules at 0x08AC9xxx = EX_REVENGE_MANAGER; `FUN_08B01B74` = ASSIST_MANAGER::Update.
* Event helper addresses: keyed events `FUN_0882CEC0` (table 0x089C7B08, codes < 0x38) called from the walker `FUN_08829104`; ranged dispatcher `FUN_08829930` (table 0x089C7910, codes < 0x7D),
  owner = motion player at actor +0x130 (its +0x60 = actor +0x190 flag block). Per tick: keyed events, then flag block cleared, then ranged events. Op 0x0219 ranged: homing move `FUN_08834E08`.
  Op 0x0051 armor: `FUN_0883A150` at 0x0883A380; 0x0077 read by CPU AI `FUN_08A75D38` -> `FUN_08A6D664`; 0x0225 flag +0x192 bit 0x20 read by the stick-movement check `FUN_08B30544`; push-apart masks at
  0x089C8130 / 38 / 40. On-hit handler `FUN_08838734` sets actor +0x380 bits 0x800 / 0x1000 (+0x380 bit 8 = in an action). Effect lifetime at fx +0xE4; ground-effect queue at actor +0xD08 (2 per tick),
  processed by `FUN_0885436C`. Actor +0x534 = two 6-entry hit histories. `camr`: 10 presets of 0x38 B at +0x390 of battle.bin's `camr` (after a 6 x 0x94 tuning table).

## 7. Frame step and timing facts (from frame-rate.md) [L]
* Frame timer object: pointer at 0x089D69E0, built by `FUN_08883E74`: +0x04 mode (0), +0x0C vcount at last flip, +0x10 interval in vblanks (2), +0x14 vblanks this frame, +0x18 dt (float), +0x24 / +0x25 dt enables.
  `FUN_08883F9C(timer, useNonCB, flag)` ends every loop (11 call sites: battle, menus, loading, movies): waits until `interval` vblanks passed since the last flip, swaps, stores `dt = vblanks x 1.0` (0x089C9F50).
  In mode 0 the count is clamped to the interval, so dt is a fixed 2.0 at 30 Hz, in 1/60 s ticks. Interval reader inside the frame end: `FUN_08883F54`.
* Global step 0x089D5EAC, written by `FUN_08864DD8` = timer dt or a slow-motion value. Actor step `FUN_08838300(actor)` = actor clock (+0x3C8) x global step, or the actor's own clock (+0x3CC) when flagged to
  ignore slow motion (217 call sites). Reads: 85 of `timer+0x18` and 146 of 0x089D5EAC in the battle overlay (31 and 48 in the EBOOT). Actor own clock +0x3CC is set to a constant 2.0 at 0x08A374B0 / 0x08A37868 / 0x08A37960 / 0x08B46BE0.
* Slow motion: object at `*0x089D5EA8`; +0 = the step while on (0.4, 0.15 ...; a normal 30 Hz frame is 2.0), +4 = time left, dropping by the same value each frame. An assist runs on a clock of 5.0 (5 x 0.4 = 2.0).
* Pad auto-repeat `FUN_08871BD0`: repeat timer counts down by `max(step, 2.0)`; pad manager `*0x089D6008`: +0x25C delay 30, +0x260 interval 4 (pad slots at +96 x player, +64).
* Looping motions move the fighter by the change of the root bone's pose: `FUN_0882F784` (motion player +16..31, time +120, end +112). On the last tick before a loop wraps the change is minus the whole loop's travel
  (5.3 against 0.48 normal); at 30 Hz the time steps by 2 and never lands on it.
* Steered ground move controller (battle overlay `FUN_08A2C960`; timeline op 0x0225, actor controller +0x3A4): writes the distance moved this update (0.595 m at full speed), never reads the frame time.
* Assist gauge state machine (battle overlay `FUN_08AED330` -> `08AED83C` -> `08AEE124`, one call per update per side): the idle drain of the second gauge word (`[ctrl+0x52C]+0x1C`, starts at the battle's initial gauge and runs
  down while nothing is done) has terms per update; 1500 -> 0 in 2767 ms at 30 Hz.
* UI animation step: `FUN_088CF550` stores it at 0x089D7834 (0 paused, the frame dt when UI manager `*0x089D7830`+33 is set, else a fixed 1.0); reader `FUN_088DA520`. The "VS <name>" banner lasts 0.62 s at 30 Hz.
* Camera: manager update `FUN_08B3CA24` (in the gameplay part of the battle list); camera mode 2 `FUN_08B3B4FC` (camera +0x100 == 2) uses camera +0x104 = constant 2.0 from the constructor. Camera manager `[0x08B3D6B8]` (matrix / eye / target at +0x00..+0x5F);
  global camera `[0x089D5EC0]+0x720` copied by `FUN_08B3C0D8`; render camera `FUN_088A5F1C`. Battle flow phase `*0x089D6A10 + 72`: 0-2 loading / intro with VS card and banters, 3 the fight, 4+ finish / kill cam, victory / defeat, result.
* Random sequences at 0x09AF84D0 and 0x09AFB89C. Task runner `FUN_0888245C`.
* Effect components stepped per update, not x dt (effect timer at 0x09B6F478 +136; per-update effect step written by `FUN_0894B48C`: 2.0 per update): ch61 envelope (m2 0x08953A50, `mult += rate`), ch95 / 100 / 102 / 103 (m2 0x0897F3E4,
  0x0897DE38 -> `FUN_08984508`, 0x08974DCC, 0x089760E8: life -1, motion, history), ch68 trail path (m2 0x08966018 -> `FUN_0896B710`), ch70 smoke (m2 0x08967438 -> `FUN_0896C9B0`), ch105 locus renderer (m2 0x08964B40, UV scroll
  `u -= P+48, v -= P+52`), ch106 locus history (`FUN_0896808C` from m2 0x089672C4, one shift whenever `t += dt` reaches `last + 1`).
* EX Burst controller 0x08A3FE10 (battle overlay; one call per update from `FUN_088413D0`): phase `+632` (1 start, 2, 3 slow motion and prompt, 4 release gauge), global pointer `*0x08A405E0`. Phase 4 calls 0x08A3E4A8: pointer position +596 += velocity +604,
  velocity += constants, decay, no dt. +636 int timer advanced by `trunc(timer + global step)`. Quicktime UI 0x08A40E60 calls states 0x08A41558 / 0x08A41774 (game speed 0 via `FUN_08A62020`, wait on a timer); countdown reads the frame timer's dt (+0x18).
  Button prompt 0x08A3D1C4 is NOT the quicktime. Displayed button read through per-button tests (`FUN_08B328CC` = Square, ... 37 tests 0x08B30B54..0x08B3315C, virtual id in the second operand). "Pressed this update" tests: `FUN_08B326C4(actor)`, `FUN_08AB399C`
  (state and not previous state). `FUN_08B3526C` (control function) starts the Chase on the press via `FUN_08AB6348`.
* Chain check `FUN_08AB81E0`: table element `{id, start, end}`, `start <= motion time < end` (motion time = actor +0x1A8, ticks).
* Face texture animation `FUN_0886E5D0` (GMO TexAnm groups, eyes and mouth; event 0x0214) is stepped only by the actor update `FUN_0883C2E8` with `trunc(actor step)` whole ticks (2 per update at 30 Hz).
* Integer fade helper style: `FUN_08911AA8` (`byte += trunc(rate x dt)`).

## 8. Sound, music, voice (from audio.md, spectator.md, move-studio.md) [L]
* Track table `bgm_entry.bin` (MPK member of main.bin, CRC 93307c1c): "BENT", count u32 at +8, then 44-byte entries: +0 s16 id (stored in settings / saves), +2 s16 name index, +4 4 x s16 unlock flags (-1 = none), +0xC u8 flags
  (bit 0/1 = BGM picker, bit 2 = DLC / edat), +0xD s8 volume %, +0xE s8 battle category (non-zero = offered in battle), +0x10 u64 stage / series random-pool mask (0 = never random), +0x1C char[16] file in DATA/BGM. 131 retail entries;
  `FUN_0889EE60` copies it into room for 256. Names `bgm_name.bin` (member of main_lang.bin): plain text table, 132 records; records 61 and 62 have start word 0.
* `FUN_0889F234(.., id)` looks the id up and opens `DISC0:/PSP_GAME/USRDIR/DATA/BGM/<FILE>` (upper-cased); ATRAC3plus 96 kbps (560-byte frames) streamed through a 98000-byte ring (`sceAtracSetDataAndGetID`); `FUN_0889F264` = fade out.
  Lists: BGM picker MENU `FUN_08A55D54` (flags & 3, not DLC, unlocks met, max 128, retail ~67), battle list `FUN_08ADE4E0` (category != 0), random pools `FUN_08ADEBB4` (mask bit). The Museum player reads collection_param.bin table #7.
  A saved id with no entry plays silence. RIFF fmt 0xFFFE + fact {samples, first-sample offset} + `smpl` loop {start, end} in stream samples.
* Sound request `FUN_088A24D4(1, cue, category, 0)`: the game's one sound request function; category 1 = effect, 2 = voice; cue = 100 x bank id + slot (variant offset already added). Callers: `FUN_0883834C` (timeline `sound` op 0x0303), `FUN_0884EA08` (fighter voice slot,
  arg0 = actor + 0xCF0). Assist sounds / voices: `FUN_08842828` adds +50000 to the ids (assist banks 18500, voices 18600, timelines use the main bank's numbers 18000xx / 18100xx).
* Fighter loader `FUN_08845230` (one call per battle object: gmo, cosx, exex, objx, voice) builds voice paths from the 8-byte code at chrp +0x74 (`P_NOC100`): `voice/<L>/battle/voice_<code>_00.scd` (`voice_<code>_a_00.scd` for an assist object, objentry flag 8) and for a non-assist
  `voice/<L>/voice_load_<code>.bin` (VOLD). Only when the object's costume has a `.cosx` (`FUN_08843460` keeps the cosx data at obj+8, 0x08845778 skips the voice step when 0; the cosx is 68 bytes and holds the `_00` suffix). Retail files `obj/p_<code>_{1p,2p,3p,zako}.cosx`.
  `FUN_088A3914` / `FUN_088A39D4` copy the VOLD file and point at its records. Voice bank loader `FUN_088A3A94` fills the 35-slot table from `voice_load_parameter.mpk`; `FUN_088A3C98` = slot accessor (menu overlay only).
* Intro lines: a streamed `voice/<lang>/battle/<abbr>_battle_NN.at3` per fighter is loaded with `FUN_08B0D7F4(obj, actor, kind 2, matchup data 0x09AFDFB0, 0, -1)`; the picker `FUN_08B009A0` fills obj+12 = the line's name record (file stem as C string, halfword caption text id at +16); a script event starts it with
  `FUN_08B0D938(obj)` and shows the caption `FUN_08B1209C(sub, textId)`; caption text bank = object at 0x09B6C2B0. Not sound requests. Measured Cloud vs Sephiroth stage 8: both lines loaded, only the enemy's played (`sf_battle_65` at tick 99).
* Move-name banner start: `FUN_08856D70` (manager, fighter, text bank, string index, variant). Text layouts: plain, OFF4 (`FUN_0887AD78` / `FUN_0887A800`), UTF8 (`FUN_0887A940`). Move name lookup: `ablt` record via `*0x089D7294` (+0xC command, +0x1B owner, +0x16 type, +2 name text id) -> ability.bin
  (text object 0x09B49108).

## 9. Spectator-related retail state [L: spectator.md]
* Fighter damage handler (vtable 0x08AE7B50, owner +16, state +8): 3 = break reaction (BRV zeroed), 4 = the refill, back to 0 when done. Handler = `*(*0x089D69F8 + 24 + 4*side)` for the two slot fighters; pair object `*0x089D69F8` (C+0x68 = clock seconds).
* Status +0x18 / +0x1C = EX / assist gauges; EX Burst controller `*0x08A405E0`; bullet update `FUN_08AD2AF4(bullet)` (magi bullets are not actors).
* Stage BRV (the centre-bottom number between the HP bars, the bonus a break pays, e.g. 1896 -> 2175 during a fight; stage-3 / 12 breaks pay a constant 1984): a 3-word record behind battle overlay slot `*0x08AE7CA0`; word +8 = current pool, +0 / +4 keep the opening value. [L: found by RAM dump + poking]
* Chase start `FUN_08AB6348(chase controller, attacker, opponent, flag)` (battle overlay).

## 10. Network / input retail functions (from multiplayer.md, native-build.md) [L]
* Battle net object `FUN_0890D664` (once per frame) reads the pad (`sceCtrlReadBufferPositive`), packs a 16-bit input word (`FUN_0890CE58`, runs stick processor `FUN_08872138` on the local stick; only its 4 virtual D-pad bits 0x1000-0x8000 are sent), sends the newest 8 words,
  the oldest frame of that window and the checksum (every 10 frames, `FUN_0890CD90`). `FUN_0890D090` unpacks each player's word into the pad slots (each axis -> 0x00 / 0x80 / 0xFF) and runs `FUN_08872138` again on each slot.
  `FUN_0890D214` = pad read allowed only while `seq - (last frame played) < 4`; `FUN_0890D524` = "is this frame's input here". Dispatcher `FUN_0890C5BC`. Return: 0 = play frame, 1 = wait, 2 = no battle, 3 = checksums disagree.
* Stick processor `FUN_08872138`: pad object +0x258 = 100.0; per-axis dead zone 100/127.5 then normalise (8 directions on a nub). Virtual D-pad bits need a square gate and 78 % on both axes.
* Walker input `ovl_battle FUN_08B38A0C` (world map and the player's fighter in battle) builds its step from the four walk bits only. World map free camera `FUN_08B3F7F4` turns toward the walker's facing by up to 0.05 rad per frame with no dead zone; atan2 in `FUN_089A457C`.
* Camera readers of the global camera: `FUN_08B53C20` (eye), `FUN_08ABBC48` (matrix), unidentified. Actor block +0xD00..+0xDFF: +0xD00 counter, +0xD08..+0xD37 ground-effect queue (count at +0x38), +0xD3C float with get / set pair 0x08A61BB0 / 0x08B30890, +0xD40 owner pointer (the ctor sets it to 0).
  Actor +0x3C4 holds an uninitialised FPU word [L: multiplayer.md].
* Settings menu: pause / options item list built by `FUN_08B1EBE8`, EBOOT `FUN_088D72E8` adds an item, `FUN_088D743C` opens, up to 7 items; confirm handled in the selection core update `FUN_088D80AC`; text accessor `FUN_0887AD78`.

## 11. Disc, package and file formats (from formats.md, savedata.md) [L]
* Disc IDs: `ULUS10566` (US), `ULES01505` (EU), `ULJM05814` (JP UMD), `NPJH50377` (JP PSN). Save folders `<id>GameData00..19`, `FCard00`, `Quest00`, `Replay00`; files `DISSIDIA.BIN`, `FCARD.BIN`; same key / format in every region.
* Files: `PSP_GAME/SYSDIR/EBOOT.BIN` (encrypted), `USRDIR/DATA/OVL_{BATTLE,MENU,EXTRA}_APP.ELF` (plain MIPS ELF, load vaddr 0x089DD4C0, file offset 0x54), `PACKAGE.BIN` (all game data), `PACKAGE_INFO.BIN` (index).
  EBOOT = static ELF at 0x08804000, module `FFSTJP`, gp 0x08B6B260, 16.8 MB BSS, `module_start` (NID 0xD632ACDB) at 0x08804040. Overlay blobs load at 0x089DD4C0 (window to 0x08B63170); header `{id, flags, ptr, ptr}` (id battle 1,
  menu 2, extra 3; ptrs = ctor table), entry at +0x10; the game reads the ELF header (0x54) then the body to 0x089DD46C.
* PACKAGE_INFO.BIN: 16-byte header, 'pack' at +4, u32 count (11043) at +8; entries count x 12 bytes sorted by hash `{u32 hash, u32 sector (2048-byte units into PACKAGE.BIN), u32 (size & 0x0FFFFFFF) | (flag << 28)}`.
  Hash = BZip2 CRC-32 (poly 0x04C11DB7, non-reflected, init / xorout 0xFFFFFFFF) of the lowercase path. EU strings use `/EN/` where the code says `/JP/`. Files are raw. Sector 4 (hash 0x93307C1C, 1,218,448 B) = main.bin MPK.
* Containers: GMO `OMG.00.1PSP`, GIM `MIG.00.1`, `ARC\x01` (16-byte entries `{u32 type, char[4] tag, u32 offset, u32 size}`), `MPK `, `SSCF` (sound), `mlng` (text), `MAGI`.
* `obj/p_<code>.objx` = ARC: anim / skeleton (p_xx types 5-9; type 6 = spring bones, 7 = script->motion map, 8 = timelines), `effe` (type 4) MPK, `snd_` SSCF, `plya` / `comb` / `atkp` / `magi` / `brat`, `text`, `wind` GIM, `spec` mlng, `d_xx`.
  `_a.objx` assist, `_w.objx` weapons. Models `obj/p_<code>_{1p,2p,3p,zako}.gmo` (+ `_a`), each with `.cosx` (68 B) and `.exex` (EX aura).
* Object table (PACKAGE sector 4, offset 0xA0A8, 1172 entries x 0x44, DissDlcToolkit ObjectEntry): u16 id, u16, u16, u8 charId (roster index + 1; Chaos 23), u8 costume, u8 type (0 player / 8 assist / 5 manikin / 13 manikin assist), u8 slot, 18 B ...,
  name at +0x24, stem at +0x34. charId 33 = Aerith (`P_SEV120_*` entries exist, objx and player GMOs missing, cosx present: a cut, partly wired slot); charId 34 = `P_ORG800_1P` (GMO + cosx, no objx).
* Hardcoded roster tables: 33-entry pointer array of code strings (one100 ... org210, sev120) at OVL_BATTLE file offset 0x11E800 and OVL_MENU offsets 0xCF58, 0xF100, 0x17AB50 (the last has 32 entries); each is followed directly by other data.
* `effe` MPK (`MPK ` + `06 06 07 20`, u32 count 3, 16-byte entries `{id, offset, size, 0}`): id 0x40 FEP (effect package), 0x4D FEPA (attachment points; contains the model name and bone names), 0x5A FXSE (per-effect sound links, 90 entries).
  FEP header: `FEP\xCD`, u16 1, u16 3, u32 0x48, u16 counts[6] at 0x1C = (90, 90, 30, 119, 38, 1); six u32 offset tables from 0x50; tables 0 / 1 = the 90 effects (index used by event 0x0219), 2-4 = 20-byte resource refs
  `{f32 1.0, u32 tag, u32, u32 offset, -1}`. Resource blocks: ANM (curves), TEX (48-byte header `TEX\0, u32 id (0x9800ccNN), 1, 0, u32 fmt (4), 1, u32 blockSize, u32 w, u32 h, u32 0x30`, then w x h 8-bit swizzled indices (16 x 8 tiles),
  then `u32 palCount (256), 0, 8 pad`, palCount x RGBA8888), MDL. Event 0x0315 `{globalId, 0, 0}` = game-wide effect id.
* Story intro (talk-event script VM `FUN_088E150C`, ticked by `FUN_088E0F14`, scene object 0x08B851A0): waits keyed to the movie clock at `scene+0x13A4` (movie object 0x08B864FC, +0x48 seconds); SQEXTEC movie player object at 0x09ADCD90 (`DAT_089D7F00`).
  `0x08993300` = array-constructor helper (calls a ctor pointer per element). The bone-matrix builder is `0x089BA2C4` (`vhtfm3` writes the w lane). Destroy-child-list walker 0x08AD0170 (battle overlay: loops obj+60 -> child+244, calls the vtable fn at
  `(*(child+248))+8+4` with a1 = 3). `FUN_088A9E60` returns the child count at obj+108 (loop at 0x08ACA5CC in `FUN_08ACA4D8`). Jump table 0x08ADBBC8 (9 entries, in 0x08ADB330). Vtable getters 0x08A384F8..0x08A38528 (caller 0x08A3D858).
  Start-DLC-scan function 0x08862444 (the title state machine waits on it). Ctor 0x0885C6CC is the heap allocator (a0 = heap).
* Dissidia 1 save transfer (New Game > "Transfer save data"): `sceUtilitySavedata` LISTLOAD of game `ULUS10437` (always), `GameData00..19`, file `DISSIDIA.BIN`, buffer 0x57800, US save 286344 bytes encrypted / 286328 plain (header words 7 and 0x45E78),
  paramSize 1536, secureVersion 0, D1's own key in the request. D1 region IDs: ULUS10437, ULES01270, ULJM05262. It reads accessory slots, player icons, part of the PP catalog inventory and an import bonus; the D1 save is not written.

## Effect handles and the effect engine's objects

* Handle pool `*(0x09B4D434)`: 64 x 0x280, free stack +0xA000, count +0xA100; `FUN_088A7DBC` takes one, `FUN_088A7E48` gives it back. A handle: +0 position, +0xC0 record, +0xCC instance, +0xD0 followed node
  (actor +0x4C8), +0xD4 state (0 waiting, 1 playing, 2 ended, 3 paused), +0xDC flags (1 attached, 2 finished, 4 / 8 / 0x20 placed), +0xF0 attach type, +0xF4 bone, +0x27C next. `FUN_088A6A38` attaches,
  `FUN_088A7284` sets the position, `FUN_088A7770` follows, `FUN_088A9C18` steps a list.
* Instance pool `*(0x089D6D58)`: 64 x 0x50, list `*(0x089D6D80)`; instance +0x10 = the engine's object: `e` (one emitter: +0x90 position, +0x17C the matrix it follows, +0x184 bone, +0x1B8 particles, +0x1C8 emitter, +0x15C its time (float), +0x154 next)
  or `l` (several: count +4, children +0x30). All `e` objects: list head at `*(*(*(0x089D6D80) + 8) + 0x1C) + 0x68`.
* Terra's Ultima (action 1085, script 10094): six handles at the start, all following Terra; the two spheres are held at the target by their position only. The blast comes at about 94 ticks.
* Tag team log: `[FXJUMP]` when an effect goes more than 5 m in one game frame and comes down at another fighter.

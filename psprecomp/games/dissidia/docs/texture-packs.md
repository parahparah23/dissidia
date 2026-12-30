# Texture packs

PPSSPP-style HD texture replacement: where the pack goes, how to dump and upscale, and the built-in upscaler.

## How it works

PPSSPP-style texture replacement, implemented in the generic runtime (`runtime/src/psp_tex_pack.cpp`,
hooked into `ge_texture_bind`); this game module only supplies the directory. Pack directory:
`PSPRECOMP_TEXPACK` (`run.sh --texpack DIR`), else `<mods>/textures` (`<mods>` as in "Modding: loose files").
Keep the pack outside `<mods>` when it is large: the pack is served by texture hash and is never a package
entry, and the loader ignores `<mods>/textures/` for the package index, but a separate folder keeps the mods
tree small. Dumps go to `PSPRECOMP_TEX_DUMP_DIR` (`run.sh --tex-dump DIR`, which also turns dumping on),
else `<pack>/dump`.

```
<mods>/textures/dump/<id>.png   dumped originals (PSPRECOMP_TEX_DUMP=1)
<mods>/textures/<id>.png        replacements, any size (2x/4x/8x ...), RGBA/RGB/gray/palette PNG, not interlaced
<mods>/textures/textures.txt    index: id WxH format clut-format first-seen-address times-seen
```

**Texture id.** 64-bit xxHash of the decoded source texels (unswizzled, packed to width x height, so it does
not depend on guest address, swizzle or row stride), the RGBA values of the palette entries the texels
actually reference (CLUT4/CLUT8 only: each palette variant of an image is its own id, unused palette
entries do not matter), the GE format and the size. It is computed only on a texture-cache miss and only
when dump, a non-empty pack or the upscaler is on, so the default cost is zero. Formats decoded by the
runtime (5650/5551/4444/8888/CLUT4/CLUT8) take part; DXT is not used by this game.

**Workflow.**
1. `PSPRECOMP_TEX_DUMP=1 ./run.sh ...`, play through the menus and a battle. Each distinct texture is written once
   (`PSPRECOMP_TEX_DUMP_MAX`, default 50000, caps the count; existing PNGs are never overwritten). Title + menus + one
   Quick Battle is about 300 distinct textures / 2.8 MB. About two thirds of them are 512x32 CLUT4 strips: those are
   the runtime-rendered text lines, they change with the text; skip them with `--min-size 64`.
2. Upscale: `python3 games/dissidia/tools/texpack.py <mods>/textures/dump --min-size 64 --cmd "realesrgan-ncnn-vulkan -i {in} -o {out} -s 4"`
   (`--list` prints the index with done/todo status, `--filter ">=32x32"`, `--format CLUT8`, `--limit`, `--dry-run`,
   `--scale-check 4`; finished ids are skipped, so it resumes). Any CLI works: Real-ESRGAN ncnn-vulkan
   (`-n realesrgan-x4plus-anime` for the UI art), `waifu2x-ncnn-vulkan -n 1 -s 2`, or ImageMagick
   `convert {in} -filter Lanczos -resize 400% {out}`. The tool installs and downloads nothing. If an upscaler
   drops the alpha channel it is restored from the original when Pillow is available.
3. Run normally: replacement is on whenever the directory has `<id>.png` files (`PSPRECOMP_TEX_REPLACE=0` turns it off; the in-game settings menu has a **Texture Pack** row (Off or one of the installed packs, see "Several packs, one applied") whenever `<workdir>/mods/textures` exists, saved as `hd_textures=` in `settings.ini`, applied at the next start). The pack is looked up next to the Memory Stick folder: `<parent of ms0>/mods/textures`, so `PSPRECOMP_MS0` pointing somewhere else moves the pack, the Japanese voice folders and `mods/` with it.
   The file list is read once at start (no per-bind stat); a replacement is decoded on the cache miss and uploaded
   at its own size. UVs are normalised, so TEXSCALE/TEXOFFSET, REPEAT/CLAMP and both draw paths
   (batched GPU-skinning path, the default on every platform, and `PSPRECOMP_GE_FAST=0` for the legacy renderer) work unchanged; render scale is independent.
   A replacement more than 2x the original is uploaded with generated mip levels, used when the game's
   TEXFILTER asks for mipmapped minification. The game's filter is kept; `PSPRECOMP_TEX_REPLACE_FILTER=linear|nearest`
   forces it on replaced textures. Render-target textures and movie frames never take part.

**Built-in upscaler (off by default).** `PSPRECOMP_TEX_UPSCALE=xbrz2|xbrz3|xbrz4` upscales textures that have no
replacement at decode time (results cached per id in memory, 192 MB budget; 4x = 2x applied twice). It is a
clean-room edge-directed pixel scaler (Scale2x/Scale3x rules with a colour-distance equality test, alpha
aware), not the GPL xBRZ code; the names only select the factor. It helps hard-edged UI art, not photographic
textures.

**Memory.** Decoded pictures of a pack stay in RAM up to a thirty-second of the PC's memory (128 to 384 MB,
`PSPRECOMP_TEXPACK_CACHE_MB`), the uploaded ones on the graphics card up to the texture cache's limit (docs/GRAPHICS.md
"Texture cache", `PSPRECOMP_TEX_CACHE_MB`). On the loading screens before and after a fight the textures of the last scene
are deleted from the card, the longest unused first, until 128 MB are left (`mem_scenes` in framerate.cpp). Without a pack
there are about 80 MB of them in a fight (a third more with anisotropic filtering), so as a rule nothing goes. A scene that
comes back uploads what went again from the decoded pictures.
The title and UI sheets that the menu code reads (`psp_texpack_watch`) are freed when it has read them.

Notes: ids of textures with partly uninitialised guest memory can differ between runs; textures drawn at
runtime (text strips) produce a new id per distinct content. Stats are logged as `[TEXPACK]` lines.


## PPSSPP-style packs

A pack folder that has a PPSSPP `textures.ini` is used as it is, no conversion: `[options] hash = xxh64 | xxh32` and `ignoreAddress`, and
`[hashes]` lines `<24 hex> = relative/file.png`. (`hash = quick` is not supported and turns this off.) The runtime computes PPSSPP's key at
texture-bind time from the same guest memory PPSSPP hashes (`runtime/src/psp_tex_pack.cpp`, `psp_texpack_ppsspp_lookup`):

- cache key = `(addr & 0x3FFFFFFF) << 32 | (TEXSIZE0 & 0xF0F)`; for palette formats XOR `XXH32(palette bytes, seed 0xC0108888) ^ CLUTFORMAT`
  (palette bytes = the last LOADCLUT's block count x 32 plus the CLUT base offset, at least 1 KiB window: `GeState::clut_load_blocks`);
- content hash over the raw, still swizzled bytes in guest memory: contiguous textures (`bufw <= width`) hash `bpp * (bufw*h + (w - bufw)) / 8` bytes
  with `XXH64(seed 0xBACD7814)` truncated to 32 bits; textures with gaps (`bufw > width`) hash each row and combine `(r*11) ^ rowhash`;
- file name key = `%016llx%08x` (cache key, content hash); with `ignoreAddress` the lookup uses the key with the address bits cleared.

From PPSSPP's `TextureCacheCommon` / `TextureReplacer` as of v1.17+ (read from GitHub, 2026-11-10). **Not implemented**: PPSSPP's `maxSeenV`
height trimming for 512-high textures, `[hashranges]`, `[reducehashranges]`, mip levels (`_1.png`), `.dds/.ktx2`. `PSPRECOMP_TEX_PPSSPP=0`
disables it; `PSPRECOMP_TEXPACK_LOG=1` logs the first 400 lookups as `[TEXPACK] ppsspp <key> ... HIT file | miss` and a hit counter, which is how to
check a pack against the game (a miss on a texture the pack is known to replace points at one of the unimplemented parts).
The hash functions are unit-tested (`test_tex_pack_ppsspp`); **no hit has been seen in the real game yet**.

No PPSSPP-style pack is downloaded by the installers or the game: the player adds one (below, "installing your own pack").

## Pack entries without a file

A textures.ini may list textures the pack does not ship: one pack we tested has about 220 of its ~1050 `[hashes]` lines pointing to a PNG that is
not in the download (names without `.png`, DLC/test art...). The loader checks every entry once at start,
drops those and logs `[TEXPACK] N pack entries point to a file the pack does not contain (ignored)`; before, such a texture logged `HIT` and then
`bad replacement ...: unreadable (using original)`. Those textures stay original either way.

## Precedence and pixel-repeated pack entries

The runtime looks a texture up in the id-named files (`<id>.png`, see above) first and in a PPSSPP `textures.ini` pack second. In one pack we
tested about 45% of the files (360 of 808) were only the original with every pixel repeated 2x or 4x, so they look as blocky as the PSP art. `tools/texpack_extract.py` + `tools/texpack_upscale.py` produce real upscales of the same
textures under our ids; because id files win, they replace those entries without editing the foreign pack. `PSPRECOMP_TEXPACK_LOG_MAX=N`
raises the number of PPSSPP lookups logged (default 400 with `PSPRECOMP_TEXPACK_LOG=1`).

## The extra textures repository

`tools/fetch_textures.py` (run by the wizard when "HD texture pack" is on) installs our own upscales from
https://github.com/schindlershadow/dissidia-hd-textures into `<workdir>/mods/texpacks/recomp-hd` (3,366 `<id>.png` files, about 1.1 GB, built with
`texpack_extract.py` and `texpack_upscale.py`; its README and `manifest.json` say what each file is). It is the only pack the installers and the game
download. `--ids-zip FILE` uses a local archive.

### ASTC on phones (issue #145)

Android downloads our upscales from the repository's `astc` branch instead of `main`: the same ids as `textures/<id>.astc` (ARM's
`.astc` container), 920 MB with their mip levels (687 MB before 16 Dec) instead of 1,265 MB of PNGs. `tools/texpack_astc.py SRC OUT` converts a folder (ARM astc-encoder,
`~/tools/astc`): each texture gets the largest block (6x6, 5x5, 4x4) that keeps the alpha-weighted PSNR at 40 dB or more; it is
incremental and writes `hashes.txt` for the updater. After changing PNGs on `main`, convert again and commit the result on `astc`.

The loader reads `<id>.astc` wherever it reads `<id>.png` (a `.png` of the same id in the same folder wins) and decodes it to RGBA on the
loader threads with the vendored decoder (`runtime/third_party/astcenc`, decompress-only). The updater picks the branch from the
installed files. `PSPRECOMP_TEXPACK_FORMAT=png|astc` overrides the platform choice for the download. Packs installed as PNG before
this are switched once, in the background, by the game itself on Android only (`migrate_to_astc` in texpack_download.cpp:
each .astc is unpacked, then its .png deleted; `PSPRECOMP_NO_ASTC_MIGRATE=1` turns it off). The phone setup app downloads the astc
branch directly. PCs: the installer's Options page shows "Smaller HD textures (ASTC)" under HD textures only when this PC passes
`psp_astc_selftest` (CPUID SSE4.1 + POPCNT, a known picture decoded right, <= 30 ms per megapixel; `psprecomp_setup --astc-check
[FILE]` runs it alone). With it on, `fetch_textures.py --format astc` downloads the astc branch and no PNGs of ours. The x86 decoder
is built with SSE4.1 (`psp_astc_cpu_ok` keeps other CPUs away from it).

**ASTC blocks straight to the GPU (16 Dec).** Where the renderer samples ASTC LDR (Vulkan `textureCompressionASTC_LDR` and the
4x4 / 5x5 / 6x6 formats, OpenGL ES 3.2, or `GL_KHR_texture_compression_astc_ldr`: phones, Intel GPUs, Mesa llvmpipe; most AMD / NVIDIA
desktop GPUs do not), an `.astc` replacement is not decoded: the loader keeps the file (the decoded-image cache then holds ~8x more) and
the binder uploads its levels with `glCompressedTexImage2D` (`src/psp_astc_gl.cpp`; the Vulkan layer takes it as
`VK_FORMAT_ASTC_*_UNORM_BLOCK` images without colour-attachment usage). The log says which at the first replacement:
`[TEX] ASTC texture pack files: uploaded as GPU blocks (...)` or `decoded on the CPU (...)`. `PSPRECOMP_TEXPACK_ASTC_GPU=0` keeps
the CPU decode; the player's switch is **Settings > Graphics > Advanced > Compressed Textures on the GPU** (on by default, `astc_gpu=` in
settings.ini, applied at the next start; an explicit `PSPRECOMP_TEXPACK_ASTC_GPU` in the environment wins over the saved value). Compressed textures cannot `glGenerateMipmap`, so the files carry their mip levels: `texpack_astc.py` (default; `--no-mips`
for the old files) appends, after level 0's blocks, a 16-byte tail header (`PRMP`, version 1, the count of extra levels, 10 zero bytes)
and levels 1..n down to 1x1 (each `max(1, w >> i)` x `max(1, h >> i)`, level 0's block size, a box filter of the level above with straight
alpha, like `glGenerateMipmap`), about +33% file size. The `.astc` name, `hashes.txt`, the updater and the downloads stay as they were, and
a reader of the plain container (older builds, `astcenc -dl`) decodes level 0 and ignores the tail. A file is taken as blocks when it has
the levels the texture needs, or needs none (at most 2x the original and anisotropic filtering off: the binder's own mip rule), so the
first phone pack (level 0 only) keeps the CPU decode for the larger upscales until the `astc` branch is converted again with mips.
Watched textures (`psp_texpack_watch`: the title and UI sheets) always get pixels, and so do the
full-screen pictures (below). A texture the game module redraws (button symbols, settings-menu.md) is decoded when it is drawn: once per
style, and only when its key says it is one of them. Every other texture stays blocks, also at a change of style. If the driver reports an
error on one of the first 8 compressed uploads, ASTC files are decoded on the CPU for the rest of the run. Tests:
`tests/test_astc_levels.cpp` (tail parsing, damaged tails, the loader's blocks / pixels choice; each level's decode against astcenc's),
`tests/test_astc_gl.cpp` (the real upload on a GL driver with ASTC: every level drawn = our CPU decode, a minified draw reads the
pre-built level, a level-0-only texture stays complete; `xvfb-run` with llvmpipe, skips without ASTC). Not tested in this change: the
Vulkan layer's compressed upload (llvmpipe's Vulkan has no ASTC) and the game on a phone.

**Phone and desktop test (16 Dec).** The whole pack converted with mips: 687 MB -> 920 MB (+34%, 19 min at `-j 8`). RP6 (Adreno 740,
the player's settings: Turnip, aniso 16x, 120 fps), the same fast-start fight with blocks / with `PSPRECOMP_TEXPACK_ASTC_GPU=0`:
- Vulkan: `uploaded as GPU blocks (Vulkan textureCompressionASTC_LDR)`, every `<id>.astc` hit as blocks (42 of 57 hits; the others are
  the community pack's PNGs and the watched title sheet), no `[VKGL]` or driver errors. Process PSS ~510-530 MB against ~820 MB (575-617
  after the system trimmed it), GL mtrack 23 MB against 286 MB, `slow load` lines 25 against 55, decoded-image cache 34 against 85 MB,
  the same frame rate (106-118 fps). A 2.5 min busy fight grew 23 MB (CPU decode: 42 MB), no OOM in 11 launches.
- GLES (`PSPRECOMP_RENDERER=gl`): `uploaded as GPU blocks (OpenGL ES 3.2)`, 41 of 56 as blocks, PSS 415 against 459 MB, same fps.
- Pictures (fights, menus, the Nintendo button symbols) the same in both modes; one all-white 80 s frame in one GLES run was not seen
  again in nine shots 60-100 s of a rerun (a move's flash).
- The first pack's level-0-only files on the RP6: no file is taken as blocks (aniso 16x needs mips): the CPU decode as before.
Desktops: NVIDIA GL `decoded on the CPU (the GL driver has no ASTC)`; RADV Vulkan reports `textureCompressionASTC_LDR = false`
(vulkaninfo, RX 7900 and the Ryzen iGPU; a Deck is RADV too). **Mesa's GL drivers without ASTC hardware (radeonsi, llvmpipe) still list
`GL_KHR_texture_compression_astc_ldr`**: Mesa decodes the blocks itself at upload, so an AMD PC or a Deck on the GL renderer takes the
blocks path. It draws right (radeonsi, the desktop's iGPU) and no hitch was measured, but the GPU memory saving does not apply there.
Not tested: the Pixel, the Deck itself, a Vulkan window on the desktop.

## Hand-redrawn pieces

Tiny text inside an atlas (6 to 10 px) is beyond the model: it either blurs or invents letters. `tools/texpack_patches.py` redraws the two
that matter most after `texpack_upscale.py`: the title screen's copyright strip (`texpack_crisp.py`) and the YES / NO labels of every
confirm prompt (a 26x9 and a 20x9 px grey sprite cell in the UI atlas `c6f05e9985eebe31`, drawn again in Cinzel Bold; the game tints it).
`PSPRECOMP_TEXPACK_LOG_IDS=1` logs each id-named file the first time it is bound, and `FT 1` on the debug socket lists a frame's draws with
texture address and UV window: that is how to find which cell of which atlas draws something on screen.
`texpack_patches.py` also cleans the edges of the title's two pictures (`title_edges`, 30 Dec): the model had left a grey first column (230 instead
of 255), seen as a line through "012", and dark corner pixels, seen as dots under it. Check: `tools/test_texpack_patches.py`.

Label atlases of the customization screens (`ea8da23a5f4cfe83`, `01a8235b4aef00cb`, `40c5a7313b7c99d5`: TOTAL / BASE, ACCESSORY INFO, CATEGORY, CURRENT,
RANK, ITEM INFO, EQUIPMENT, SET A B C ...) are handled the same way: `LABELS` in `texpack_patches.py` lists each line's ink box, the model's blur inside
the box is cleared and the string is drawn in Cinzel Bold in the line's original colour. To add one: find the atlas id with
`PSPRECOMP_TEXPACK_LOG_IDS=1`, read the cells off the atlas picture, add the boxes.

White stat names with a shadow (MAX HP BRV CP ATK DEF LUK in `ea8da23a5f4cfe83`) use `SHADOWED` in `texpack_patches.py`: the letters are drawn in
Cinzel Bold over a softened navy shadow offset by one source pixel, as in the original.

### Finding more baked-in text (`texpack_text.py`)

`tools/texpack_text.py <extract dir> <pack dir> --scan scan.json` runs an OCR (RapidOCR, `pip install rapidocr-onnxruntime`) over the originals and
writes proposals: string, ink box, colour, shadow. Spaces are worked out from the ink gaps. The OCR drops spaces and misreads letters, so the
JSON is meant to be read and corrected by hand (fix `text`, set `"skip": true`), then `--apply scan.json` draws it: Cinzel Bold for capitals,
Crimson Text SemiBold for mixed case, in the line's colour, skipping any line the font would have to stretch by more than 25%. Lines of
10 px or less only; the 480x272 tutorial slides (whole sentences) are left to the model. `tools/texpack_text_reviewed.json` is the reviewed set that
produced the current pack. Known limits: outlined or glowing lettering becomes plain coloured lettering, and condensed fonts are skipped.

The 480x272 images (tutorial slides, story and event art, 77 textures) are run with `texpack_upscale.py --max4x 480`, i.e. 1920x1088, so they fill a
1080p screen without being stretched; every other texture above 256 px stays at 2x to keep the pack small.

**Full-screen pictures.** The game declares such a picture as a 512x512 CLUT8 texture with rows of 480 texels, and what lies behind its 272 rows
in memory is something else each time. The runtime takes the picture alone (`screen_pic` in `psp_ge_texture.cpp`): its id is made from 480x272, which is
the id `texpack_extract.py` writes, only its bytes are hashed for the texture cache, and dumps, `TS` and the button prompts get 480x272. The pack's
picture is put into the top left corner of a texture 512 / 480 as wide (2048x2048 for 4x: 16 MB, 22 under Vulkan; on phones a picture wider than 960 is
halved first), without mip levels and never repeated (the rest of that texture is unset), and freed when 60 display lists in a row did not draw it
(about a second). A pack that has an entry for the whole 512x512 texture (PPSSPP packs) is used as before. The one other picture on the disc whose size
is no power of two is `map/twe00.gmo` (255x64); `texpack_extract.py` lists such textures at the end, as the runtime makes another id for them.


## PPSSPP packs with `hash=quick`, and installing your own pack

Community packs made for PPSSPP often use `hash=quick` and mostly wildcard keys (`0000000000000000<hash>`: "any texture with this content
hash"), so the runtime implements PPSSPP's `StableQuickTexHash` (`psp_texpack_quick_hash`: the SSE2 lane mixer for 16-byte aligned data with
a size multiple of 64, add/xor over 32-bit words otherwise; alignment comes from the guest address) and PPSSPP's `LookupWildcard` chain
(palette-only, no address, address-only, content-only keys). `ignoreAddress` is ignored with `hash=quick`, as in PPSSPP.

No third-party pack is offered for download. A player installs a pack they downloaded themselves from
the installers: **Add your own texture pack** (PC wizard and Android setup app, both from `setup/extras.cpp`), then pick the archive. It is an
action, not a state: the switch is off again after the run, and turning it on again adds another pack.
`fetch_textures.py <work> --pack file --zip <archive> [--name <file name>]` (Android: `fd:N` from the picker, `--name` its display name):
- a `.zip` everywhere; on a PC also `.7z` / `.rar` when 7-Zip (`7z`, `7za`, `7zz`) or `bsdtar` (Windows' own `tar.exe`) is on the PATH;
- the folder holding the pack's `textures.ini` is installed as it is, at any depth in the archive (the one named after the disc id first,
  then the shallowest; `__MACOSX` is skipped); an archive of only id-named PNGs (`<16 hex digits>.png`) is installed flat;
- the installer checks the file when it is picked (`texture_pack_problem`: a zip with a `textures.ini` or id PNGs); a broken or wrong
  archive never replaces a pack already installed; the player's archive is never deleted, and none of our upscales are added on top
  (they would win over the pack).

## Several packs, one applied

Each pack has its own folder, `<mods>/texpacks/<id>/`: `recomp-hd` for ours (the **HD textures** switch; turning it off removes only that
one), a name made from the archive's file name for an own pack ("My Pack v2 (US).zip" -> `my-pack-v2-us`; the same archive again replaces
it). `.source.json` there has the pack's `name` (what the menu shows) and `installed` (Unix seconds); `PACK_CREDITS.txt` credits it.
Unfinished installs are dot folders (`.new-<id>`, `.unpack-*`) and are skipped. On Android the packs are moved, not copied, from the setup
app's work folder to the game's folder (`android_local_install.py`), so they are stored once and a deleted pack does not come back.

The game applies one (`runtime/include/psp_texpacks.h`, chosen by the game module's dir provider in `hooks_io.cpp`):
- the pack picked in **Settings > Graphics > Texture Pack** (`texture_pack=<id>`, `texture_pack_at=<when>` in settings.ini, exported as
  `PSPRECOMP_TEXPACK_ID` / `PSPRECOMP_TEXPACK_AT` at start), unless a pack was installed after that moment: a fresh install is applied;
- without a choice (or when the chosen pack was deleted), the newest pack;
- loose `<mods>/textures/` (an older release installed its pack there) is applied only when it is the only pack or chosen by name;
  next to installed packs it never counts as "the newest install" (since 4 Dec 2026: making the folder, e.g. for an added
  character's HD pictures, switched the applied pack) and joins the applied pack instead (below);
- **Off** in the same row is `hd_textures=0` (`PSPRECOMP_TEX_REPLACE=0`). A change applies at the next start ("(next start)" in the row).

**Textures that join the applied pack.** Besides the applied pack, these folders are read for `<id>.png` files (native texture ids,
`tools/texpack_id.py` computes one from a GIM), in this order: loose `<mods>/textures/` (since 4 Dec 2026), then the `install/textures/` of
every installed mod folder that is on (name order). They only add ids: an id the applied pack has keeps the pack's picture, and among them
the first folder that has an id wins. Only their top level is read, so dumps in `textures/dump/` never take part. Without an applied pack
`<mods>/textures/` is the pack itself (see "How it works"). Loose textures are off in PPSSPP-compatible mode, like every loose mod file. This
is where HD versions of an added character's own menu and HUD pictures go (their ids exist in no pack): next to its other built files in the
mods folder, or in its shipped mod folder's `install/textures/`. The log lists each folder as `[TEXPACK] mod folder pack <dir>`
(`hooks_io.cpp`, the extra-dirs provider; `psp_tex_pack.cpp` scans them).

**Download Dissidia Recomp HD** (same page, only while that pack is not installed: neither `texpacks/recomp-hd` nor a pack named so)
downloads and installs our pack from the game itself (`games/dissidia/runtime/texpack_download.cpp`, the game module's `PspTexPackHook::download`):
the dissidia-hd-textures zip from codeload.github.com is streamed to `<mods>/texpacks/.dl-hdtextures.zip` (`psp_download_to_file`, the HTTP
client's body sink: about 1.1 GB, never in memory), built into `texpacks/recomp-hd` by `psp_texpacks_install_parts` (the `textures/<id>.png`
files flat: the same layout as `fetch_textures.py --pack ai`) and deleted. Progress
(downloads 0-80 %, unpacking 80-100 %) and the result share the install status row. Needs a build with mbedTLS (HTTPS); about 2.5 GB free while it
unpacks. Each zip's size, for the progress bar and the size cap, is measured before it downloads: the sum of the blob sizes in GitHub's
tree API for that ref (`measured_bytes`, log `[TEXUPDATE] <url>: N MB`); if that fails (offline, rate limit, truncated tree) the `expect`
in `kDownloads` is used. `migrate_to_astc` checks free space the same way (zip + 128 MB).
`tools/test_fetch_textures.py` (run by the pull request check) fails when fetch_textures.py, setup/extras.cpp or this file downloads from any
GitHub repository but schindlershadow/dissidia-hd-textures.

**Updates of the installed pack.** 10 s after the start, at most every 6 hours, an installed `recomp-hd` is brought up to date in the background
(`dissidia_texpack_autoupdate_start`): the repository's `hashes.txt` (`<id> <fnv1a64 of the file>`) is compared with `.hdtex_hashes` in the pack's
folder and, where they differ, with the file itself. Only textures that differ are downloaded, one at a time, not during a fight, and shown as they
arrive. An update that was stopped goes on where it was. `PSPRECOMP_NO_TEXUPDATE=1` turns it off, `PSPRECOMP_TEXUPDATE_DELAY=<s>` changes the 10 s,
`PSPRECOMP_TEST_TEXUPDATE_RAW=<url>` reads another copy of the repository (tests). Log: `[TEXUPDATE]`.

**Mobile data (Android).** On a connection Android calls metered (mobile data, a hotspot) neither the update nor the switch to ASTC starts, a running
update stops, and the Download row answers the first press with the size of the pack; the second press downloads it. `PSPRECOMP_METERED=0|1`
overrides what Android says (also on a PC, where it is 0 otherwise).

**Install a Texture Pack** (same page, always there) opens the system file picker (Android: the document picker, whose pick is copied to
`<mods>/.picked-texpack` first; without a picker, e.g. Steam Deck game mode, the newest .zip / .7z / .rar in the mods folder) and installs the
archive on a worker thread with `psp_texpacks_install`, the same rules as `fetch_textures.py --pack file`: a .zip is read in place, one entry at
a time (stored / deflate, Zip64; no size limit, little memory), a .7z / .rar needs 7-Zip or bsdtar on a PC and is refused on Android. The
progress and the result show in a row below; the new pack is the newest, so it is used from the next start.

**Delete a Texture Pack** (same page, shown while a pack other than the one in use is installed) picks a pack with left / right and deletes
its folder after Confirm, then Confirm again; the pack in use this run cannot be deleted (its files are being read).

A pack an older release installed to `<mods>/textures` is listed as one more pack ("Installed pack") and moved into `texpacks/` the next
time `fetch_textures.py` runs (`recomp-hd` when it was ours, else `earlier-pack`). `PSPRECOMP_TEXPACK=<dir>` still forces one folder (tests).

// psp_tex_pack.h -- PPSSPP-style texture packs (dump / replace / upscale).
//
// Stable texture id: 64-bit xxhash of the decoded SOURCE texels (unswizzled,
// repacked to width x height, so independent of guest address, swizzling and
// row stride), the palette entries the texels actually reference (CLUT4/CLUT8
// only, as RGBA, so every palette variant of an image gets its own id and
// unused palette garbage does not), the GE format and the texture size.
//
//   <pack>/dump/<id>.png   written by PSPRECOMP_TEX_DUMP=1 (first sight)
//   <pack>/<id>.png        replacement (any size, RGBA/RGB/gray/palette PNG)
//   <pack>/textures.txt    index: id WxH format clut-format first-addr seen
//
// <pack> comes from PSPRECOMP_TEXPACK, else the game module's provider
// (psp_texpack_set_dir_provider), else <ms0 parent>/mods/textures.
// Everything here runs on the render thread (ge_texture_bind).
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "psp_tex_halves.h"

using PspTexPackDirFn = std::string (*)();
/// Game-module seam: return the texture pack directory (called lazily, once,
/// after psp_io_init). Without a provider the default is <ms0 parent>/mods/textures.
void psp_texpack_set_dir_provider(PspTexPackDirFn fn);

/// More replacement folders (installed mod folders' textures/): their <id>.png join the pack; the main pack wins on the same id.
/// Called once with the pack. Replacements only (dumps and textures.ini stay in the main pack).
using PspTexPackDirsFn = std::vector<std::string> (*)();
void psp_texpack_set_extra_dirs_provider(PspTexPackDirsFn fn);

/// True when any of dump / replacement (non-empty pack) / upscale is on.
/// Cheap after the first call; when false ge_texture_bind computes no ids.
bool psp_texpack_active();

/// clut_bits: 0 (not palettised), 4 or 8. clut_rgba: 256 RGBA entries (used
/// only when clut_bits != 0). raw: width*height texels at `bpp` bits,
/// unswizzled and packed (stride == width).
uint64_t psp_texpack_make_id(const uint8_t* raw, size_t raw_len, int fmt, int w, int h,
                             int clut_bits, const uint8_t* clut_rgba);

/// Load <pack>/<id>.png as RGBA8 if it exists (file list cached at start, no
/// stat per call). False when there is no replacement or the file is bad
/// (a bad file is reported once and treated as a miss).
bool psp_texpack_load_replacement(uint64_t id, std::vector<uint8_t>& rgba, int& w, int& h);
/// The same image, read and decoded now on the calling thread (no cache, never 'not ready yet'): for one-off users such as the save dialog.
bool psp_texpack_read_replacement_now(uint64_t id, std::vector<uint8_t>& rgba, int& w, int& h);

/// GPU ASTC: with psp_texpack_set_gpu_astc(true), psp_texpack_load_replacement_ex hands over an <id>.astc file
/// undecoded (out.astc, out.rgba empty) when the caller allows blocks and the file has the mip levels needed (none
/// needed: at most 2x the original and mips_always off). Otherwise out.rgba holds decoded pixels.
/// max_w: a wider picture is halved (by the thread that decodes it) until it is no wider; 0 = as it is.
struct PspTexWant { bool blocks_ok = false; int orig_w = 0, orig_h = 0; bool mips_always = false; int max_w = 0; };
struct PspTexReplacement { std::vector<uint8_t> rgba; std::vector<uint8_t> astc; int w = 0, h = 0; };
void psp_texpack_set_gpu_astc(bool on);
bool psp_texpack_gpu_astc();
bool psp_texpack_load_replacement_ex(uint64_t id, const PspTexWant& want, PspTexReplacement& out);
/// Whether the pack has a file for `id` (nothing is read).
bool psp_texpack_has(uint64_t id);

/// Render thread only. With async on, a replacement not decoded yet answers false (queued on workers) and the caller
/// binds the game's texture; psp_texpack_take_pending() then returns the id to wait for (0 = none; reading clears it)
/// and psp_texpack_pending_ready(id) says when to repeat the lookup (decoded or failed).
void psp_texpack_set_async(bool on);
uint64_t psp_texpack_take_pending();
bool psp_texpack_pending_ready(uint64_t id);

struct PspTexMeta {
    int w, h, fmt;
    int clut_fmt;       // CLUTFORMAT & 3 for palettised textures, else -1
    uint32_t addr;      // guest address at first sight
};
/// Record one decode of `id` (index counts); dump the PNG on first sight if
/// PSPRECOMP_TEX_DUMP=1. rgba is w*h*4 (the original, un-upscaled decode).
void psp_texpack_note(uint64_t id, const PspTexMeta& m, const uint8_t* rgba);

/// PSPRECOMP_TEX_UPSCALE=xbrz2|xbrz3|xbrz4 fallback for textures without a
/// replacement. Returns false when off/not applicable. Results are cached in
/// memory per id (bounded budget).
bool psp_texpack_upscale(uint64_t id, const uint8_t* rgba, int w, int h,
                         std::vector<uint8_t>& out, int& ow, int& oh);

/// PSPRECOMP_TEX_REPLACE_FILTER: 0 = keep the game's filter, 1 = linear, 2 = nearest.
int psp_texpack_replace_filter();

/// ---- PPSSPP-compatible packs ----
/// A pack folder with a PPSSPP `textures.ini` is used directly: at bind time the runtime computes PPSSPP's key from the
/// same guest memory (address, size register, palette hash + hash of the raw, still swizzled bytes) and looks it up.
/// PSPRECOMP_TEX_PPSSPP=0 turns it off; PSPRECOMP_TEXPACK_LOG=1 logs the first lookups.
struct PspPpssppTex {
    uint32_t addr;          // guest address of level 0
    uint32_t size_reg;      // TEXSIZE0 register (log2 width/height nibbles)
    int fmt, width, height, bufw;
    const uint8_t* mem;     // raw guest bytes starting at addr (as stored: swizzled stays swizzled)
    size_t mem_len;
    bool has_clut;
    uint32_t clut_format;   // CLUTFORMAT register
    const uint8_t* clut;    // raw palette bytes as PPSSPP's clut buffer holds them (clut_len = its "extended" size)
    size_t clut_len;
};
bool psp_texpack_ppsspp_active();
bool psp_texpack_ppsspp_lookup(const PspPpssppTex& t, std::vector<uint8_t>& rgba, int& w, int& h);
/// The texture's PPSSPP replacement key without its address (24 hex digits, "00000000" + palette/size + xxh64 content
/// hash), as PPSSPP's Dump textures names files (default hash, ignoreAddress): the same on every run and disc region.
std::string psp_texpack_ppsspp_key(const PspPpssppTex& t);
/// A game module may redraw chosen textures as they load (the game's button symbols in the player's controller style): `keyed`
/// says whether a texture of that size might be one (cheap, before the key is hashed); `match` gets the key alone, before
/// anything is decoded, and says what the texture is (PspTexEditMatch); `edit` is only asked after PSP_TEXEDIT_DRAW: it gets the
/// decoded RGBA pixels and the key, and returns true with a replacement (any size, drawn with the original's texture coordinates).
/// A full-screen picture is offered as 480 x 272, its key is its id (psp_texpack_make_id of these texels, 16 hex digits).
enum PspTexEditMatch { PSP_TEXEDIT_NO = 0, /* not one of the module's */ PSP_TEXEDIT_KEEP = 1, /* one of them, nothing to draw now */ PSP_TEXEDIT_DRAW = 2 };
using PspTexEditKeyedFn = bool (*)(int w, int h);
using PspTexEditMatchFn = int (*)(const std::string& key);
using PspTexEditFn = bool (*)(const std::string& key, const uint8_t* rgba, int w, int h, std::vector<uint8_t>& out, int& ow, int& oh);
void psp_texpack_set_editor(PspTexEditKeyedFn keyed, PspTexEditMatchFn match, PspTexEditFn edit);
PspTexEditKeyedFn psp_texpack_editor_keyed();
PspTexEditMatchFn psp_texpack_editor_match();
PspTexEditFn psp_texpack_editor();
/// While the editor runs on a texture the pack supplies: the pack's own picture (RGBA), so the editor paints over it
/// instead of the game's pixels scaled up. Null outside such a call. An .astc picture is decoded at the first
/// psp_texpack_edit_base call; the stamp (a hash of the file's pixels or blocks, for a full-screen picture only its id; 0 = no
/// pack picture) tells two pictures apart without that. Set by the texture binder, read by the editor (same thread).
using PspTexEditBaseFn = std::function<const uint8_t*(int& w, int& h)>;
void psp_texpack_set_edit_base(uint32_t stamp, PspTexEditBaseFn get);   // (0, nullptr) after the call
uint32_t psp_texpack_edit_base_stamp();
const uint8_t* psp_texpack_edit_base(int& w, int& h);
/// Every texture is decoded again at its next use (another editor; the test switch PSPRECOMP_TEXPACK_CHANGED_ALL).
void psp_texpack_editor_changed();
unsigned psp_texpack_editor_epoch();
/// What the editor draws changed (e.g. another controller style): only the textures its `match` knows are decoded again.
void psp_texpack_editor_restyled();
unsigned psp_texpack_restyle_epoch();
/// The two hashes, exposed for tests: XXH32 and the PPSSPP content hash of a texture's raw bytes (kind 3 = quick, 2 = xxh64, 1 = xxh32).
uint32_t psp_texpack_xxh32(const uint8_t* p, size_t len, uint32_t seed);
uint32_t psp_texpack_ppsspp_content_hash(const uint8_t* mem, size_t mem_len, int fmt, int w, int h, int bufw, int kind, uint32_t guest_addr = 0);
/// PPSSPP's StableQuickTexHash (kind 3 = hash=quick); `aligned` = guest address is 16-byte aligned.
uint32_t psp_texpack_quick_hash(const uint8_t* p, size_t size, bool aligned);

/// Art a game module draws itself should use the same HD image the game gets. Register the texture's id
/// (psp_texpack_make_id of the original texels) with psp_texpack_watch (turns id computation on); once the game binds
/// it, psp_texpack_watched returns the replacement (false until bound or if nothing replaces it). The picture is kept for that (16 MB for a
/// 512x512 texture of a 4x pack) until psp_texpack_unwatch. Any thread.
void psp_texpack_watch(uint64_t id);
void psp_texpack_unwatch(uint64_t id);
bool psp_texpack_watching();
bool psp_texpack_is_watched(uint64_t id);   // a watch is registered for this id
bool psp_texpack_watched(uint64_t id, std::vector<uint8_t>& rgba, int& w, int& h);
void psp_texpack_watch_store(uint64_t id, const uint8_t* rgba, int w, int h);   // the texture binder

/// Replacement files <dir>/<id>.png were written while the game runs (an update): they are used from the next time each texture is bound. Any thread.
void psp_texpack_files_changed(const std::string& dir, const std::vector<uint64_t>& ids);
/// Render thread: the ids whose files changed since the last call (only those textures are reloaded, not every texture).
bool psp_texpack_take_changed_ids(std::vector<uint64_t>& out);

/// Write textures.txt now (also called periodically and at shutdown).
void psp_texpack_flush();

// Exposed for tests / tooling.
bool psp_png_encode_rgba(const char* path, const uint8_t* rgba, int w, int h);
// ASTC files (ARM's .astc container, the phone pack, issue #145): psp_astc_is checks the magic; decode gives RGBA8 (src/psp_astc.cpp).
bool psp_astc_is(const uint8_t* d, size_t len);
bool psp_astc_cpu_ok();   // x86: SSE4.1 + POPCNT, which the decoder is built for
// The PC installer's check before it offers the ASTC pack: CPU, a known picture decoded right, and fast enough (<= 30 ms per Mpx).
bool psp_astc_selftest(std::string* why, double* ms_per_mpx);
bool psp_astc_decode_rgba(const uint8_t* d, size_t len, std::vector<uint8_t>& rgba, int& w, int& h, std::string* err);
// The pack's .astc files may carry pre-built mip levels after level 0 (tools/texpack_astc.py --mips): a 16-byte "PRMP" tail header,
// then levels 1..n in the same block size, each max(1, w >> i) x max(1, h >> i). Readers that know only the .astc container
// (older builds, astcenc) decode level 0 and ignore the rest. psp_astc_levels lists the levels (levels = 1 without a valid tail).
constexpr int kPspAstcMaxLevels = 16;
struct PspAstcLevels {
    int bx = 0, by = 0, w = 0, h = 0, levels = 0;
    const uint8_t* data[kPspAstcMaxLevels] = {};   // block data of each level (points into the file)
    size_t size[kPspAstcMaxLevels] = {};
    bool tail_bad = false;                        // a tail was there but did not check out (levels = 1 then)
};
bool psp_astc_levels(const uint8_t* d, size_t len, PspAstcLevels& out, std::string* err);
size_t psp_astc_level_bytes(int bx, int by, int w, int h);   // block data of one level
/// GL_COMPRESSED_RGBA_ASTC_<bx>x<by>_KHR for a 2D block size the formats have, else 0.
unsigned psp_astc_gl_format(int bx, int by);
bool psp_png_decode_rgba(const uint8_t* file, size_t len, std::vector<uint8_t>& rgba, int& w, int& h,
                         std::string* err);
void psp_texpack_scale_rgba(const uint8_t* src, int w, int h, int factor, std::vector<uint8_t>& out);

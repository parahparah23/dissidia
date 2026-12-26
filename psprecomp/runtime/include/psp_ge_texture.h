#pragma once
#include "psp_ge.h"
#include "psp_gl.h"
#include "psp_tex_halves.h"
#include <cstdint>
#include <array>

/// Single entry in the texture cache.
struct TexCacheEntry {
    GLuint gl_tex = 0;
    uint32_t psp_addr = 0;
    uint32_t content_hash = 0;
    uint32_t clut_hash = 0;     // palette hash for CLUT4/CLUT8, else 0
    uint32_t clut_format = 0;   // CLUTFORMAT word for CLUT4/CLUT8, else 0
    uint32_t size_reg = 0;      // TEXSIZE0 (log2 w | log2 h << 8)
    uint32_t bufw = 0;          // TEXBUFWIDTH0 row stride (texels)
    uint32_t swizzle = 0;       // TEXMODE bit 0
    uint32_t wrap = 0xFFFFFFFFu;    // currently applied GL wrap (S|T<<1), ~0 = none
    uint32_t filter = 0xFFFFFFFFu;  // currently applied GL filter key, ~0 = none
    int width = 0;
    int height = 0;
    int format = 0;
    uint32_t last_frame = 0;
    uint32_t digest = 0;        // key_digest of the key fields (fast pre-compare)
    uint32_t movie_serial = 0;  // sceMpeg frame serial last uploaded (movie fast path)
    size_t bytes = 0;           // what its picture takes on the graphics card (about)
    bool valid = false;
    bool mips = false;      // texture-pack replacement uploaded with generated mip levels
    bool replaced = false;  // texture-pack replacement / upscaled image (not the game's own texels)
    uint32_t avg_rgba = 0xFFFFFFFFu;   // average colour of the game's texels (RGBA8, R low byte); ray-traced reflections shade hits with it
    uint64_t pending_id = 0;   // a texture-pack decode (worker thread) this entry waits for: it shows the game's own texels until then
    uint64_t pack_id = 0;   // texture-pack id (psp_tex_pack.h); 0 = not computed / not a game texture
    bool editable = false;  // one of the textures the game module redraws (psp_texpack_set_editor): loaded again when its style changes
    bool screen_pic = false;    // a larger version of a full-screen picture, in the corner of a very large texture: freed soon after its last use
    uint8_t halves = 0;     // a redrawn picture with halves of its own (GeTexHalves): their number + 1 in the list, 0 = none
    bool halves_read = false;   // what their pieces are to read is in the picture; false: it is loaded again once they are met
    float refl = 0.f;       // the material's mask value (psp_refl_table.h psp_refl_encode / 255; 0 = does not reflect), looked up by pack_id
    uint32_t refl_gen = 0;  // psp_refl_generation() the lookup was made under
};

/// Symbols stored as halves in a texture the game module draws again (psp_tex_halves.h).
struct GeTexHalves {
    PspTexHalf part[PSP_TEX_HALVES_MAX];
    int n = 0;
    uint8_t seen[PSP_TEX_HALVES_MAX] = {};   // of each: 1 = the piece drawn as stored, 2 = the mirrored one
    bool met = false;                        // both of one: the game's draws are recognised
};
/// How many texture addresses have halves; 0 but in a fight with a redrawn symbol (a 2D draw then only pays this test).
extern int g_ge_tex_halves;
/// The halves of the texture last bound at the address `state` reads (null: none); *read: its picture has what their pieces are to read.
GeTexHalves* ge_texture_halves(const GeState& state, bool* read);

/// Fixed-capacity LRU texture cache. Stores GL texture objects
/// keyed by (psp_addr, content hash, size, bufw, format, swizzle, CLUT hash). When full, evicts the
/// least-recently-used entry. Its size in bytes is limited too: see ge_texture_trim and PSPRECOMP_TEX_CACHE_MB.
static constexpr int TEX_CACHE_SIZE = 256;

/// Initialize the texture cache (call after GL context is ready).
void ge_texture_init();

/// Shutdown the texture cache and release all GL textures.
void ge_texture_shutdown();

/// Look up or create a GL texture from current GE texture state.
/// Binds the result to GL_TEXTURE_2D. Returns the GL texture ID
/// (0 if texture is disabled or decode fails).
GLuint ge_texture_bind(
    uint8_t* rdram,
    uint32_t frame_num
);

/// Bind an externally owned GL texture (a render-target colour texture) as
/// the current texture: clamp-to-edge wrap, filter from GE TEXFILTER. Does not
/// touch the texture cache.
GLuint ge_texture_bind_external(GLuint gl_tex, const GeState& state);

/// Invalidate the entire texture cache (debug/reset).
void ge_texture_invalidate_all();

/// For loading screens (any thread): deletes the textures that the last `unused` display lists did not draw, the longest unused first,
/// until the cache holds at most `keep_bytes`. It starts with the next textured draw and takes a few textures per list. One that comes back
/// is decoded again.
void ge_texture_trim(uint32_t unused, size_t keep_bytes);

/// Anisotropic filtering level (1 = off, 2, 4, 8, 16): PSPRECOMP_ANISO / settings 'aniso'. Changing it reloads the texture cache
/// on the render thread at the next texture bind.
int ge_texture_aniso();
void ge_texture_set_aniso(int level);

/// Forget the cached "currently bound texture" (call after any other code
/// bound a GL_TEXTURE_2D behind this module's back, e.g. render-target setup).
void ge_texture_invalidate_bind_cache();

/// The texture content hash of a bind is remembered per (address, size) until the guest may have changed that memory: a
/// new list-processing session, SIGNAL / FINISH (guest callbacks run), or a TRXKICK copy. PSPRECOMP_TEX_HASH_MEMO=0
/// turns the memo off.
void ge_texture_invalidate_hash_memo();

/// Texture-pack id (psp_tex_pack.h) of the texture the last ge_texture_bind /
/// ge_texture_bind_external bound; 0 when none, a render target, a movie, or
/// when neither the texture pack nor the FX shaders (psp_fx_shader.h) are on.
uint64_t ge_texture_bound_pack_id();
// Content ids (psp_texpack_make_id) for formats up to CLUT8 even with no texture pack, and the id last bound at the address of the
// state's texture (0 = none yet, or texturing off): lets a draw be recognised by its texture's content before the texture is bound.
void ge_texture_want_ids(bool on);
uint64_t ge_texture_id_of(const GeState& st);

/// Average colour (RGBA8, R in the low byte, alpha = mean texel alpha) of the texture the last ge_texture_bind /
/// ge_texture_bind_external bound; 0xFFFFFFFF (white) when texturing is off, and 0xFF808080 (grey) for a render target
/// / movie.
uint32_t ge_texture_bound_avg_color();
/// Content hash of the bound texture (with its palette and size), the same in every run; 0 for none or a render target.
uint32_t ge_texture_bound_hash();

/// Mask value of the texture the last bind bound: its material's psp_refl_encode byte / 255 (psp_refl_table.h); 0 = does not
/// reflect (also for none, render targets and movies).
float ge_texture_bound_refl();

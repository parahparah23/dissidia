#pragma once
#include "psp_ge.h"
#include "psp_gl.h"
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
    bool valid = false;
    bool mips = false;      // texture-pack replacement uploaded with generated mip levels
    bool replaced = false;  // texture-pack replacement / upscaled image (not the game's own texels)
    bool astc = false;      // uploaded as ASTC blocks with MAX_LEVEL set to its last level (issue #145): reset before other uploads
    uint32_t avg_rgba = 0xFFFFFFFFu;   // average colour of the game's texels (RGBA8, R low byte); ray-traced reflections shade hits with it
    uint64_t pending_id = 0;   // a texture-pack decode (worker thread) this entry waits for: it shows the game's own texels until then
    uint64_t pack_id = 0;   // texture-pack id (psp_tex_pack.h); 0 = not computed / not a game texture
    float refl = 0.f;       // the material's mask value (psp_refl_table.h psp_refl_encode / 255; 0 = does not reflect), looked up by pack_id
    uint32_t refl_gen = 0;  // psp_refl_generation() the lookup was made under
};

/// Fixed-capacity LRU texture cache. Stores GL texture objects
/// keyed by (psp_addr, content hash, size, bufw, format, swizzle, CLUT hash). When full, evicts the
/// least-recently-used entry.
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

/// Anisotropic filtering level (1 = off, 2, 4, 8, 16): PSPRECOMP_ANISO / settings 'aniso'. Changing it reloads the texture cache
/// on the render thread at the next texture bind.
int ge_texture_aniso();
void ge_texture_set_aniso(int level);

/// Forget the cached "currently bound texture" (call after any other code
/// bound a GL_TEXTURE_2D behind this module's back, e.g. render-target setup).
void ge_texture_invalidate_bind_cache();

/// The texture content hash of a bind is remembered per (address, size) until the GE can no longer assume the guest left that
/// memory alone: a new list-processing session, SIGNAL / FINISH (guest callbacks run), a TRXKICK copy. Hashing every bind was
/// ~9 MB per battle frame (24% of the render thread on desktop; 246 of 272 binds hashed an area hashed just before).
/// PSPRECOMP_TEX_HASH_MEMO=0 turns the memo off.
void ge_texture_invalidate_hash_memo();

/// Texture-pack id (psp_tex_pack.h) of the texture the last ge_texture_bind /
/// ge_texture_bind_external bound; 0 when none, a render target, a movie, or
/// when neither the texture pack nor the FX shaders (psp_fx_shader.h) are on.
uint64_t ge_texture_bound_pack_id();
// Content ids (psp_texpack_make_id) for formats up to CLUT8 even with no texture pack, and the id last bound at a texture address
// (tex_addr & 0xFFFFFF; 0 = none yet): lets a draw be recognised by its texture's content before the texture is bound.
void ge_texture_want_ids(bool on);
uint64_t ge_texture_id_at(uint32_t addr);

/// Average colour (RGBA8, R in the low byte, alpha = mean texel alpha) of the texture the last ge_texture_bind / ge_texture_bind_external bound;
/// 0xFFFFFFFF (white) when texturing is off, and 0xFF808080 (grey) for a render target / movie. Used by the ray-traced reflections.
uint32_t ge_texture_bound_avg_color();
/// Content hash of the bound texture (with its palette and size), the same in every run; 0 for none or a render target.
uint32_t ge_texture_bound_hash();

/// Mask value of the texture the last bind bound: its material's psp_refl_encode byte / 255 (psp_refl_table.h); 0 = does not
/// reflect (also for none, render targets and movies).
float ge_texture_bound_refl();

#include "psp_relief.h"
#include "psp_relief_height.h"
#include <sstream>
#include "psp_ge_shader.h"
#include <fstream>
#include "psp_spike.h"
#include "psp_env_hot.h"
#include <unordered_set>
#include <cstdlib>
#include <cstring>
#include "psp_ge_texture.h"
#include "psp_ge_draw.h"
#include "psp_perf.h"
#include "hle/psp_hle_mpeg.h"
#include "hle/psp_hle_font.h"
#include "psp_ge.h"
#include "psp_prof.h"
#include "psp_ge_constants.h"
#include "psp_tex_pack.h"
#include "psp_astc_gl.h"
#include "psp_fx_shader.h"
#include "psp_refl_table.h"
#include "psp_memory.h"
#include "psp_mem_report.h"
#include "recomp.h"

#include "psp_gl.h"
#ifdef PSPRECOMP_HAVE_VKGL
#include "vk/vkgl.h"
#endif
#include <array>
#include <vector>
void psp_ge_note_tex_range(uint32_t addr, uint32_t len);   // psp_render_queue.cpp (rollback: texture source memory)
#include <string>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <thread>

// ---- Module state ----
static std::array<TexCacheEntry, TEX_CACHE_SIZE> g_tex_cache;
static bool g_tex_initialized = false;

// Anisotropic filtering (PSPRECOMP_ANISO=1|2|4|8|16, settings 'aniso'). Above 1 the game's textures get a mip chain,
// GL_LINEAR_MIPMAP_LINEAR wherever the game asked for linear minification (nearest stays nearest) and the max
// anisotropy. A runtime change flushes the texture cache on the render thread.
static std::atomic<int> g_aniso{-1};
static std::atomic<int> g_aniso_epoch{0};
static int g_aniso_seen_epoch = 0;
static float g_aniso_hw_max = -1.f;        // driver limit, queried once on the render thread (0 = unsupported)
static constexpr GLenum K_TEX_MAX_ANISO = 0x84FE, K_MAX_TEX_MAX_ANISO = 0x84FF;   // GL_EXT_texture_filter_anisotropic
int ge_texture_aniso() {
    int v = g_aniso.load();
    if (v < 0) {
        const char* e = ENV_HOT("PSPRECOMP_ANISO");
        v = e ? std::atoi(e) : 1;
        if (v != 2 && v != 4 && v != 8 && v != 16) v = 1;
        g_aniso.store(v);
    }
    return v;
}
void ge_texture_set_aniso(int level) {
    if (level != 2 && level != 4 && level != 8 && level != 16) level = 1;
    if (level == ge_texture_aniso()) return;
    g_aniso.store(level);
    g_aniso_epoch.fetch_add(1);
}
static float aniso_applied() {   // the max anisotropy to set, 1 when off or unsupported
    const int want = ge_texture_aniso();
    if (want <= 1) return 1.f;
    if (g_aniso_hw_max < 0.f) {
        GLfloat mx = 0.f;
        while (glGetError() != GL_NO_ERROR) {}
        glGetFloatv(K_MAX_TEX_MAX_ANISO, &mx);
        if (glGetError() != GL_NO_ERROR) mx = 0.f;
        g_aniso_hw_max = mx;
        std::fprintf(stderr, "[TEX] anisotropic filtering %dx requested, driver max %.0f\n", want, mx);
    }
    return g_aniso_hw_max >= 2.f ? std::min(float(want), g_aniso_hw_max) : 1.f;
}

// ASTC replacements as GPU blocks: decided once on the render thread, at the first replacement. The <id>.astc files are
// then uploaded as they are, with their mip levels, instead of being decoded to RGBA on the CPU (much less texture
// memory). PSPRECOMP_TEXPACK_ASTC_GPU=0 keeps the CPU decode.
static int g_astc_gpu = -1;
static bool astc_gpu() {
    if (g_astc_gpu >= 0) return g_astc_gpu == 1;
    const char* e = ENV_HOT("PSPRECOMP_TEXPACK_ASTC_GPU");
    std::string why = "off (PSPRECOMP_TEXPACK_ASTC_GPU=0)";
    const bool on = !(e && e[0] == '0') && psp_astc_gpu_detect(&why);
    g_astc_gpu = on ? 1 : 0;
    psp_texpack_set_gpu_astc(on);
    std::fprintf(stderr, "[TEX] ASTC texture pack files: %s (%s)\n", on ? "uploaded as GPU blocks" : "decoded on the CPU", why.c_str());
    return on;
}

// Upload an .astc replacement to the bound texture; false when the driver refused it (then every later one is decoded on the CPU).
static bool upload_astc(const std::vector<uint8_t>& file, int* levels) {
    static int checks = 0;   // the first uploads are checked with glGetError (a driver that lists ASTC but refuses it)
    const bool check = checks < 8;
    if (check) checks++;
    unsigned ge = 0;
    if (psp_astc_gl_upload(file.data(), file.size(), check, levels, &ge)) return true;
    if (ge) {
        std::fprintf(stderr, "[TEX] the driver refused an ASTC upload (GL error 0x%x): ASTC files are decoded on the CPU from now on\n", ge);
        g_astc_gpu = 0; psp_texpack_set_gpu_astc(false);
    }
    return false;
}

// ---- FNV-1a hash ----

static uint32_t fnv1a_hash(
    const uint8_t* data, size_t len
) {
    // Name kept for history; this is a word-at-a-time multiply/xor mix over FOUR independent lanes: the single-chain
    // version was latency bound (a dependent multiply per 8 bytes), and whole textures up to 256 KiB are hashed at every
    // bind, 20% of a battle frame on an Adreno phone. The value is only used inside the cache key.
    constexpr uint64_t K = 0xFF51AFD7ED558CCDull;
    uint64_t h0 = 0x9E3779B97F4A7C15ull ^ (uint64_t)len, h1 = h0 + 0x1234567ull, h2 = h0 + 0x2345678ull, h3 = h0 + 0x3456789ull;
    size_t i = 0;
    for (; i + 32 <= len; i += 32) {
        uint64_t w[4];
        std::memcpy(w, data + i, 32);
        h0 = (h0 ^ w[0]) * K; h1 = (h1 ^ w[1]) * K; h2 = (h2 ^ w[2]) * K; h3 = (h3 ^ w[3]) * K;
        h0 ^= h0 >> 32; h1 ^= h1 >> 32; h2 ^= h2 >> 32; h3 ^= h3 >> 32;
    }
    uint64_t h = h0 ^ (h1 * 0x9E3779B1ull) ^ (h2 * 0xC2B2AE3Dull) ^ (h3 * 0x27D4EB2Full);
    for (; i + 8 <= len; i += 8) {
        uint64_t w;
        std::memcpy(&w, data + i, 8);
        h = (h ^ w) * K;
        h ^= h >> 32;
    }
    if (i < len) {
        uint64_t w = 0;
        std::memcpy(&w, data + i, len - i);
        h = (h ^ w) * K;
        h ^= h >> 32;
    }
    h *= 0xC4CEB9FE1A85EC53ull;
    return static_cast<uint32_t>(h ^ (h >> 32));
}

// Texture binding state cache (unit 0 only). Everything that binds a
// GL_TEXTURE_2D in this module goes through bind_tex2d.
static GLuint g_bound_tex = 0;
static inline void bind_tex2d(GLuint t) {
    if (g_bound_tex != t) {
        glBindTexture(GL_TEXTURE_2D, t);
        g_bound_tex = t;
    }
}
static struct { GLuint tex; uint32_t key; } applied[8] = {};
// ---- content-hash memo (see ge_texture_invalidate_hash_memo) ----
namespace {
struct HashMemoEntry { uint64_t key; uint32_t hash; uint32_t gen; };
constexpr size_t kMemoSize = 1024;   // direct mapped; a collision just rehashes
HashMemoEntry g_hash_memo[kMemoSize];
uint32_t g_hash_memo_gen = 1;
}
void ge_texture_invalidate_hash_memo() { g_hash_memo_gen++; }
static bool hash_memo_enabled() {
    static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_TEX_HASH_MEMO"); return !(e && e[0] == '0'); }();
    return on;
}

void ge_texture_invalidate_bind_cache() {
    g_bound_tex = ~0u;
    for (auto& a : applied) a = {0, 0};
}

// ---- Unswizzle ----

/// Unswizzle PSP tiled texture to linear layout.
/// PSP tiles are 16 bytes wide by 8 rows tall.
static void unswizzle_texture(
    const uint8_t* src,
    uint8_t* dst,
    int width_bytes,
    int height
) {
    int bxc = width_bytes / 16;
    int byc = height / 8;

    if (bxc <= 0) bxc = 1;
    if (byc <= 0) byc = 1;

    uint32_t src_off = 0;
    for (int by = 0; by < byc; by++) {
        for (int bx = 0; bx < bxc; bx++) {
            for (int n = 0; n < 8; n++) {
                int dst_off = (by * 8 + n) * width_bytes
                              + bx * 16;
                if (dst_off + 16 <= width_bytes * height
                    && src_off + 16
                       <= static_cast<uint32_t>(
                              width_bytes * height)) {
                    std::memcpy(
                        dst + dst_off, src + src_off, 16);
                }
                src_off += 16;
            }
        }
    }
}

// ---- Format conversion helpers ----

static void convert_5650_to_rgba(
    const uint8_t* src, uint8_t* dst,
    int width, int height
) {
    int pixel_count = width * height;
    const uint16_t* src16 =
        reinterpret_cast<const uint16_t*>(src);
    for (int i = 0; i < pixel_count; i++) {
        uint16_t val = src16[i];
        dst[i * 4 + 0] = static_cast<uint8_t>(
            ((val & 0x1F) * 255) / 31);
        dst[i * 4 + 1] = static_cast<uint8_t>(
            (((val >> 5) & 0x3F) * 255) / 63);
        dst[i * 4 + 2] = static_cast<uint8_t>(
            (((val >> 11) & 0x1F) * 255) / 31);
        dst[i * 4 + 3] = 255;
    }
}

static void convert_5551_to_rgba(
    const uint8_t* src, uint8_t* dst,
    int width, int height
) {
    int pixel_count = width * height;
    const uint16_t* src16 =
        reinterpret_cast<const uint16_t*>(src);
    for (int i = 0; i < pixel_count; i++) {
        uint16_t val = src16[i];
        dst[i * 4 + 0] = static_cast<uint8_t>(
            ((val & 0x1F) * 255) / 31);
        dst[i * 4 + 1] = static_cast<uint8_t>(
            (((val >> 5) & 0x1F) * 255) / 31);
        dst[i * 4 + 2] = static_cast<uint8_t>(
            (((val >> 10) & 0x1F) * 255) / 31);
        dst[i * 4 + 3] = (val & 0x8000) ? 255 : 0;
    }
}

static void convert_4444_to_rgba(
    const uint8_t* src, uint8_t* dst,
    int width, int height
) {
    int pixel_count = width * height;
    const uint16_t* src16 =
        reinterpret_cast<const uint16_t*>(src);
    for (int i = 0; i < pixel_count; i++) {
        uint16_t val = src16[i];
        dst[i * 4 + 0] = static_cast<uint8_t>(
            ((val & 0xF) * 255) / 15);
        dst[i * 4 + 1] = static_cast<uint8_t>(
            (((val >> 4) & 0xF) * 255) / 15);
        dst[i * 4 + 2] = static_cast<uint8_t>(
            (((val >> 8) & 0xF) * 255) / 15);
        dst[i * 4 + 3] = static_cast<uint8_t>(
            (((val >> 12) & 0xF) * 255) / 15);
    }
}

// ---- CLUT decode ----

/// Guest address of the CLUT. PPSSPP semantics: CLUTADDR holds the low 24
/// bits; CLUTADDRUPPER's data word is shifted left 8 to form bits 24-27.
static uint32_t clut_address(const GeState& state) {
    uint32_t a = (state.clut_addr & 0xFFFFFF)
        | ((state.clut_addr_upper << 8) & 0x3F000000);
    return psp_off(psp_ge_addr(a));
}

/// Hash the palette bytes a CLUT4 (16 entries) / CLUT8 (256 entries) texture
/// can reference, entry size taken from the CLUT format. Bounded: <= 1 KiB.
static inline int clut_start_index(const GeState& state) {
    return ((state.clut_format >> 16) & 0x1F) * 16;   // CLUTFORMAT bits 16-20: entry offset / 16
}

static uint32_t hash_clut(const uint8_t* rdram, const GeState& state, int fmt) {
    // CLUT4 indexes 16 entries, everything else up to 256, from entry `start`
    // (CLUTFORMAT bits 16-20 * 16); CLUT16/CLUT32 index values are masked to
    // the same 0..255 window by CLUTFORMAT's mask in practice.
    int entries = (fmt == GE_TFMT_CLUT4 ? 16 : 256) + clut_start_index(state);
    int entry_bytes = ((state.clut_format & 0x3) == GE_CMODE_32BIT_ABGR8888) ? 4 : 2;
    uint32_t addr = clut_address(state);
    size_t bytes = (size_t)entries * entry_bytes;
    if (addr + bytes > PSP_MEM_SIZE) return 0;
    return fnv1a_hash(rdram + addr, bytes);
}

// clut_address() is a host offset already: psp_mem_read would map it a second time (wrong for the extra region, 0x10000000 up).
template <typename T> static inline T clut_rd(const uint8_t* rdram, uint32_t off) { T v; std::memcpy(&v, rdram + off, sizeof v); return v; }

/// Read CLUT palette into RGBA8888 buffer (up to 256 entries).
static void read_clut_palette(
    uint8_t* rdram,
    const GeState& state,
    uint8_t clut_rgba[512 * 4]
) {
    // PPSSPP semantics: CLUTADDR holds the low 24 bits;
    // CLUTADDRUPPER's data word is shifted left 8 to form
    // bits 24-27 (it arrives as e.g. 0x040000 -> 0x04000000).
    uint32_t clut_addr = clut_address(state);

    int clut_fmt = state.clut_format & 0x3;
    int clut_shift = (state.clut_format >> 2) & 0x1F;
    int clut_mask = (state.clut_format >> 8) & 0xFF;
    int clut_start = ((state.clut_format >> 16) & 0x1F)
                     * 16;
    (void)clut_shift; (void)clut_mask; (void)clut_start;   // applied per texel in the decoders

    for (int i = 0; i < 512; i++) {
        if (clut_addr + (uint32_t)(i + 1) * (clut_fmt == GE_CMODE_32BIT_ABGR8888 ? 4 : 2) > PSP_MEM_SIZE) {
            clut_rgba[i * 4] = clut_rgba[i * 4 + 1] = clut_rgba[i * 4 + 2] = clut_rgba[i * 4 + 3] = 0;
            continue;
        }
        if (clut_fmt == GE_CMODE_32BIT_ABGR8888) {
            uint32_t val = clut_rd<uint32_t>(rdram, clut_addr + i * 4);
            clut_rgba[i * 4 + 0] = val & 0xFF;
            clut_rgba[i * 4 + 1] = (val >> 8) & 0xFF;
            clut_rgba[i * 4 + 2] = (val >> 16) & 0xFF;
            clut_rgba[i * 4 + 3] = (val >> 24) & 0xFF;
        } else if (clut_fmt == GE_CMODE_16BIT_BGR5650) {
            uint16_t val = clut_rd<uint16_t>(rdram, clut_addr + i * 2);
            clut_rgba[i * 4 + 0] = static_cast<uint8_t>(
                ((val & 0x1F) * 255) / 31);
            clut_rgba[i * 4 + 1] = static_cast<uint8_t>(
                (((val >> 5) & 0x3F) * 255) / 63);
            clut_rgba[i * 4 + 2] = static_cast<uint8_t>(
                (((val >> 11) & 0x1F) * 255) / 31);
            clut_rgba[i * 4 + 3] = 255;
        } else if (clut_fmt == GE_CMODE_16BIT_ABGR5551) {
            uint16_t val = clut_rd<uint16_t>(rdram, clut_addr + i * 2);
            clut_rgba[i * 4 + 0] = static_cast<uint8_t>(
                ((val & 0x1F) * 255) / 31);
            clut_rgba[i * 4 + 1] = static_cast<uint8_t>(
                (((val >> 5) & 0x1F) * 255) / 31);
            clut_rgba[i * 4 + 2] = static_cast<uint8_t>(
                (((val >> 10) & 0x1F) * 255) / 31);
            clut_rgba[i * 4 + 3] = (val & 0x8000)
                                    ? 255 : 0;
        } else if (clut_fmt == GE_CMODE_16BIT_ABGR4444) {
            uint16_t val = clut_rd<uint16_t>(rdram, clut_addr + i * 2);
            clut_rgba[i * 4 + 0] = static_cast<uint8_t>(
                ((val & 0xF) * 255) / 15);
            clut_rgba[i * 4 + 1] = static_cast<uint8_t>(
                (((val >> 4) & 0xF) * 255) / 15);
            clut_rgba[i * 4 + 2] = static_cast<uint8_t>(
                (((val >> 8) & 0xF) * 255) / 15);
            clut_rgba[i * 4 + 3] = static_cast<uint8_t>(
                (((val >> 12) & 0xF) * 255) / 15);
        }
    }
}

/// CLUT index of a raw texel (PPSSPP GetClutIndex): ((raw >> CLUTFORMAT.shift)
/// & CLUTFORMAT.mask) | (CLUTFORMAT.start * 16). shift = bits 2-6, mask = bits
/// 8-15, start = bits 16-20 of GE_CMD_CLUTFORMAT.
struct ClutIdx {
    uint32_t shift, mask, start;
    explicit ClutIdx(const GeState& st)
        : shift((st.clut_format >> 2) & 0x1F), mask((st.clut_format >> 8) & 0xFF),
          start((uint32_t)clut_start_index(st)) {}
    inline uint32_t operator()(uint32_t raw) const { return (((raw >> shift) & mask) | start) & 0x1FF; }
};

/// Decode T8/T4/T16/T32 (palettised) texture through the CLUT index function.
static void decode_clut(
    const uint8_t* src, uint8_t* dst, int width, int height, int bits,
    const uint8_t clut_rgba[512 * 4], const ClutIdx& ci
) {
    const int pixel_count = width * height;
    for (int i = 0; i < pixel_count; i++) {
        uint32_t raw;
        if (bits == 4) { uint8_t b = src[i / 2]; raw = (i & 1) ? (b >> 4) : (b & 0xF); }
        else if (bits == 8) raw = src[i];
        else if (bits == 16) raw = (uint32_t)src[i * 2] | ((uint32_t)src[i * 2 + 1] << 8);
        else raw = (uint32_t)src[i * 4] | ((uint32_t)src[i * 4 + 1] << 8) | ((uint32_t)src[i * 4 + 2] << 16) | ((uint32_t)src[i * 4 + 3] << 24);
        const uint32_t idx = ci(raw);
        dst[i * 4 + 0] = clut_rgba[idx * 4 + 0];
        dst[i * 4 + 1] = clut_rgba[idx * 4 + 1];
        dst[i * 4 + 2] = clut_rgba[idx * 4 + 2];
        dst[i * 4 + 3] = clut_rgba[idx * 4 + 3];
    }
}

// ---- Bytes per pixel for a texture format ----

static int tex_format_bpp(int fmt) {
    switch (fmt) {
    case GE_TFMT_5650:
    case GE_TFMT_5551:
    case GE_TFMT_4444:  return 16;
    case GE_TFMT_8888:  return 32;
    case GE_TFMT_CLUT4: return 4;
    case GE_TFMT_CLUT8: return 8;
    case GE_TFMT_CLUT16: return 16;
    case GE_TFMT_CLUT32: return 32;
    case GE_TFMT_DXT1:  return 4;
    case GE_TFMT_DXT3:
    case GE_TFMT_DXT5:  return 8;
    default:            return 32;
    }
}

// ---- Cache operations ----

/// Everything that selects a distinct decoded texture besides the guest
/// address and the (bounded) content hash.
struct TexKey {
    uint32_t psp_addr, content_hash, clut_hash, clut_format;
    uint32_t size_reg, bufw, format, swizzle;
};

static inline uint32_t key_digest(const TexKey& k) {
    uint32_t h = k.psp_addr * 0x9E3779B1u;
    h = (h ^ k.content_hash) * 0x85EBCA6Bu;
    h = (h ^ k.clut_hash) * 0xC2B2AE35u;
    h = (h ^ k.clut_format) * 0x9E3779B1u;
    h = (h ^ k.size_reg) * 0x85EBCA6Bu;
    h = (h ^ k.bufw) * 0xC2B2AE35u;
    h = (h ^ k.format ^ (k.swizzle << 8)) * 0x9E3779B1u;
    return h ^ (h >> 15);
}

static bool key_matches(const TexCacheEntry& e, const TexKey& k) {
    return e.valid && e.psp_addr == k.psp_addr
        && e.content_hash == k.content_hash
        && e.clut_hash == k.clut_hash && e.clut_format == k.clut_format
        && e.size_reg == k.size_reg && e.bufw == k.bufw
        && (uint32_t)e.format == k.format && e.swizzle == k.swizzle;
}

// A fight misses the cache ~3 times a second, and every miss deleted a texture and allocated another: process memory
// rose 3-5 MB/min on NVIDIA and AMD alike while our own allocations and the number of live textures stayed flat.
struct SpareTex { GLuint id; int w, h; uint8_t reuse; };
static std::vector<SpareTex> g_spare_tex; static uint64_t g_spare_hit = 0, g_spare_miss = 0;
static void spare_put(TexCacheEntry& e) {
    static const bool old = ENV_HOT("PSPRECOMP_TEX_REUSE_OLD") != nullptr;
    if (old || !e.reuse || e.bytes > size_t(1) << 20) { glDeleteTextures(1, &e.gl_tex); return; }
    g_spare_tex.push_back({e.gl_tex, e.width, e.height, e.reuse});
    if (g_spare_tex.size() > 64) { glDeleteTextures(1, &g_spare_tex.front().id); g_spare_tex.erase(g_spare_tex.begin()); }
}
static GLuint spare_take(int w, int h, uint8_t reuse) {   // the oldest one that fits (the GPU is done with it), 0 = none
    for (size_t i = 0; i < g_spare_tex.size(); i++) if (g_spare_tex[i].w == w && g_spare_tex[i].h == h && g_spare_tex[i].reuse == reuse) {
        const GLuint id = g_spare_tex[i].id; g_spare_tex.erase(g_spare_tex.begin() + static_cast<long>(i)); g_spare_hit++; return id; }
    g_spare_miss++; return 0;
}
static void spare_clear() { for (auto& t : g_spare_tex) glDeleteTextures(1, &t.id); g_spare_tex.clear(); }


// the cache's misses and evictions, logged every 600 frames. An eviction of an entry used in the last 2 frames means
// the frame's working set is larger than the cache (every such bind decodes and uploads again).
static uint64_t g_tc_binds = 0, g_tc_miss = 0, g_tc_evict = 0, g_tc_evict_hot = 0; static uint32_t g_tc_frame = 0;
// ---- What the pictures take ----
// 256 slots are no limit with an HD pack: a picture can take 5 MB and more. Above cache_limit() the longest unused ones go, never one that was drawn a moment ago.
static size_t g_tex_bytes = 0;   // all entries
static constexpr uint32_t kFreshLists = 600;   // display lists (one or a few per frame) in which a drawn texture is safe from the limit
static void set_bytes(TexCacheEntry& e, size_t n) {
    static std::atomic<int64_t>& own = psp_mem::owner("game textures");
    g_tex_bytes += n - e.bytes;
    e.bytes = n;
    own.store((int64_t)g_tex_bytes, std::memory_order_relaxed);
}
/// The entry's texture goes, its slot is free.
static void drop_entry(TexCacheEntry& e) {
    if (e.gl_tex != 0) {
        if (g_bound_tex == e.gl_tex) g_bound_tex = ~0u;
        glDeleteTextures(1, &e.gl_tex);
        e.gl_tex = 0;
    }
    set_bytes(e, 0);
    e.valid = false;
    e.digest = 0;
}
/// PSPRECOMP_TEX_CACHE_MB, else a sixteenth of the RAM and at most a quarter of the graphics card's memory, 256 MB to 1 GB.
static size_t cache_limit() {
    static const size_t limit = [] {
        if (const char* v = ENV_HOT("PSPRECOMP_TEX_CACHE_MB"); v && std::atoi(v) > 0) return (size_t)std::atoi(v) << 20;
        const int64_t ram = psp_mem::system_ram();
        int64_t n = ram > 0 ? ram / 16 : int64_t(512) << 20;
#ifdef PSPRECOMP_HAVE_VKGL
        vkgl::DeviceInfo di;
        if (vkgl::active() && vkgl::device_info(&di) && di.vram_total_gb > 0) n = std::min(n, int64_t(di.vram_total_gb * 0.25 * 1073741824.0));
#endif
        return (size_t)std::clamp(n, int64_t(256) << 20, int64_t(1024) << 20);
    }();
    return limit;
}
/// Deletes up to max_n textures last drawn before list `before`, the longest unused first, until `keep` bytes are left. Returns how many went.
static int shrink_cache(size_t keep, uint32_t before, int max_n) {
    int n = 0;
    for (; n < max_n && g_tex_bytes > keep; n++) {
        TexCacheEntry* old = nullptr;
        for (auto& e : g_tex_cache)
            if (e.gl_tex != 0 && e.last_frame < before && (!old || e.last_frame < old->last_frame)) old = &e;
        if (!old) break;
        drop_entry(*old);
    }
    return n;
}
static std::atomic<uint64_t> g_trim_ask{0};   // ge_texture_trim: lists << 32 | MB to keep + 1
static bool g_trimming = false;
void ge_texture_trim(uint32_t unused, size_t keep_bytes) {
    g_trim_ask.store((uint64_t)unused << 32 | (uint64_t)(std::min<size_t>(keep_bytes >> 20, 1u << 30) + 1), std::memory_order_relaxed);
}
/// The first textured draws of the lists after a ge_texture_trim.
static void trim_step(uint32_t frame_num) {
    static uint32_t before = 0, done_in = 0;
    static size_t keep = 0;
    if (const uint64_t ask = g_trim_ask.exchange(0, std::memory_order_relaxed)) {
        const uint32_t unused = (uint32_t)(ask >> 32);
        before = frame_num > unused ? frame_num - unused : 0;
        keep = (size_t)((uint32_t)ask - 1) << 20;
        g_trimming = true;
    } else if (done_in == frame_num) return;
    done_in = frame_num;
    if (shrink_cache(keep, before, 16) < 16) g_trimming = false;
}

/// Find the entry matching the key, else a free slot, else evict LRU.
static int find_or_evict(const TexKey& key) {
    g_tc_binds++;
    int best_slot = 0;
    int free_slot = -1;
    uint32_t oldest_frame = UINT32_MAX;

    // Fast pass: compare the 32-bit digest first (one load per entry).
    const uint32_t dg = key_digest(key);
    // test aid PSPRECOMP_TEXCACHE_TEST_SLOTS=N: only the first N slots are used (a short fight then evicts, check sp_tex_reuse)
    static const int slots = [] { const char* e = ENV_HOT("PSPRECOMP_TEXCACHE_TEST_SLOTS"); const int n = e ? std::atoi(e) : 0; return n > 0 && n < TEX_CACHE_SIZE ? n : TEX_CACHE_SIZE; }();
    for (int i = 0; i < slots; i++) {
        const auto& e = g_tex_cache[i];
        if (e.digest == dg && key_matches(e, key)) return i;  // Exact match
    }
    for (int i = 0; i < slots; i++) {
        auto& e = g_tex_cache[i];
        if (!e.valid) {
            if (free_slot < 0) free_slot = i;
            continue;
        }
        if (e.last_frame < oldest_frame) {
            oldest_frame = e.last_frame;
            best_slot = i;
        }
    }
    g_tc_miss++;
    if (free_slot >= 0) return free_slot;

    auto& evict = g_tex_cache[best_slot];   // the longest unused
    g_tc_evict++; if (g_tc_frame - evict.last_frame <= 2u) g_tc_evict_hot++;
    if (evict.gl_tex != 0) {
        if (g_bound_tex == evict.gl_tex) g_bound_tex = ~0u;
        spare_put(evict);
        evict.gl_tex = 0;
    }
    drop_entry(evict);
    return best_slot;
}

/// Apply TEXWRAP / TEXFILTER to the currently bound texture (level 0 only is
/// uploaded, so mipmap min modes map to their base-level filter). Cached per
/// entry so repeat draws cost nothing.
///   TEXWRAP:   bit0 = U clamp(1)/repeat(0), bit8 = V clamp/repeat
///   TEXFILTER: bits0-2 min (0 NEAREST, 1 LINEAR, 4/6 NEAREST_MIPMAP_*,
///              5/7 LINEAR_MIPMAP_*), bit8 mag (0 NEAREST, 1 LINEAR)
static void apply_tex_params(TexCacheEntry& e, const GeState& state) {
    uint32_t clamp_u = (state.tex_wrap & 1) | uint32_t(e.screen_pic);   // (a repeat would mix the far, unset side into the first column and row)
    uint32_t clamp_v = ((state.tex_wrap >> 8) & 1) | uint32_t(e.screen_pic);
    uint32_t wrap_key = clamp_u | (clamp_v << 1);
    if (e.wrap != wrap_key) {
        e.wrap = wrap_key;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                        clamp_u ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,
                        clamp_v ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    }
    uint32_t min_lin = state.tex_filter & 1;          // 1,5,7 -> linear base
    uint32_t mag_lin = (state.tex_filter >> 8) & 1;
    GLenum min_gl = min_lin ? GL_LINEAR : GL_NEAREST;
    GLenum mag_gl = mag_lin ? GL_LINEAR : GL_NEAREST;
    const bool aniso_on = aniso_applied() > 1.f;
    if (e.mips && min_lin && aniso_on) {
        min_gl = GL_LINEAR_MIPMAP_LINEAR;   // anisotropic filtering needs the mip chain whatever the game asked for
    } else if (e.mips && (state.tex_filter & 4)) {
        // Texture-pack replacement with generated mip levels, and the game
        // asked for mipmapped minification: 4 NN, 5 LN, 6 NL, 7 LL.
        static const GLenum mm[4] = {GL_NEAREST_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_NEAREST,
                                     GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR_MIPMAP_LINEAR};
        min_gl = mm[state.tex_filter & 3];
    }
    // PSPRECOMP_TEX_FILTER=nearest|linear: force the sampling filter of every game texture (not of
    // render-target reads, see ge_texture_bind_external). nearest = the PSP's blocky "retro" look
    // (run.sh --retro); unset or "game" keeps whatever the game asks for.
    static const int force_filter = [] {
        const char* v = ENV_HOT("PSPRECOMP_TEX_FILTER");
        if (v && !std::strcmp(v, "nearest")) return 2;
        if (v && !std::strcmp(v, "linear")) return 1;
        return 0;
    }();
    if (force_filter == 2) {
        min_gl = GL_NEAREST; mag_gl = GL_NEAREST;
    } else if (force_filter == 1) {
        min_gl = (e.mips && ((state.tex_filter & 4) || aniso_on)) ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
        mag_gl = GL_LINEAR;
    }
    if (e.replaced) {
        const int rf = psp_texpack_replace_filter();   // 1 = force linear, 2 = force nearest
        if (rf == 1) {
            min_gl = e.mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
            mag_gl = GL_LINEAR;
        } else if (rf == 2) {
            min_gl = GL_NEAREST; mag_gl = GL_NEAREST;
        }
    }
    uint32_t filter_key = ((uint32_t)min_gl << 16) | (uint32_t)mag_gl;
    if (e.filter != filter_key) {
        e.filter = filter_key;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_gl);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_gl);
        if (aniso_on) glTexParameterf(GL_TEXTURE_2D, K_TEX_MAX_ANISO, aniso_applied());
    }
}

// ---- Public API ----

void ge_texture_init() {
    for (auto& e : g_tex_cache) {
        e = TexCacheEntry{};
    }
    g_tex_initialized = true;
    { const char* a = ENV_HOT("PSPRECOMP_TEXPACK_ASYNC"); psp_texpack_set_async(!(a && a[0] == '0')); }   // HD PNGs decode on worker threads (the game's own texture shows until then)
    std::fprintf(stderr, "[TEX] Texture cache initialized "
                         "(%d entries)\n", TEX_CACHE_SIZE);
}

void ge_texture_shutdown() {
    psp_texpack_flush();
    g_bound_tex = ~0u;
    spare_clear();
    for (auto& e : g_tex_cache) drop_entry(e);
    g_tex_initialized = false;
    std::fprintf(stderr, "[TEX] Texture cache shutdown\n");
}

void ge_texture_invalidate_all() {
    g_bound_tex = ~0u;
    spare_clear();
    for (auto& e : g_tex_cache) drop_entry(e);
}

/// Forget the cached textures `which` picks; the others stay loaded.
template <typename Which> static void drop_entries(Which which) {
    for (auto& e : g_tex_cache) {
        if (!e.valid || !which(e)) continue;
        drop_entry(e);
    }
    g_bound_tex = ~0u;
}

// A picture of the PSP's whole screen: 480 x 272 texels in rows of 480, declared as 512 x 512 as sizes are powers of two. What lies behind it in memory is not
// part of it, so the picture alone is hashed and named (psp_texpack_make_id with 480 x 272, the id tools/texpack_extract.py gives it) and shown to the
// editor. The game's coordinates reach the same corner of the texture whatever its size: a larger version is put there. 16 MB for one at four times the size,
// so it does not wait for the cache to be full to be freed.
static constexpr int kScreenW = 480, kScreenH = 272;
static constexpr uint32_t kScreenPicFrames = 60;   // unused for that many display lists: freed
static bool g_screen_pics = false;                 // there may be some
static void drop_old_screen_pics(uint32_t frame) {
    static uint32_t seen = 0;
    if (seen == frame) return;
    seen = frame;
    g_screen_pics = false;
    drop_entries([&](const TexCacheEntry& e) {
        if (!e.screen_pic) return false;
        if (frame - e.last_frame > kScreenPicFrames) return true;
        g_screen_pics = true;
        return false;
    });
}
/// The texture bound becomes tex_w x tex_h with `px` (w x h) in its corner; the rest stays unset. No mip levels: they would mix in what is beyond it. Its last
/// column and row are repeated once for the linear filter; at the first ones apply_tex_params clamps.
static void upload_screen_pic(const std::vector<uint8_t>& px, int w, int h, int& tex_w, int& tex_h) {
    tex_w = std::max((w * 512 + kScreenW / 2) / kScreenW, w + 1);   // (a pack's picture may be a few pixels wide)
    tex_h = std::max((h * 512 + kScreenH / 2) / kScreenH, h + 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tex_w, tex_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    std::vector<uint32_t> edge((size_t)std::max(w + 1, h));
    for (int y = 0; y < h; y++) std::memcpy(&edge[y], px.data() + ((size_t)y * w + w - 1) * 4, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, w, 0, 1, h, GL_RGBA, GL_UNSIGNED_BYTE, edge.data());
    std::memcpy(edge.data(), px.data() + (size_t)(h - 1) * w * 4, (size_t)w * 4);
    edge[w] = edge[w - 1];
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, h, w + 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, edge.data());
}

// Debug socket `TS <frames> <dir>`: the texture-pack id of every texture bound in the next frames, logged as
// [TEXSNAP] <id> <w>x<h> hd|orig, and the original of each one we do not replace written to <dir>/<id>.png (a cached one is decoded
// again for it). How to list what is on screen that the pack does not cover yet (docs/texture-packs.md).
static std::atomic<int> g_snap_frames{0};
static std::atomic<bool> g_snap_reset{false};
static std::string g_snap_dir;
static uint32_t g_snap_frame = 0;
static std::unordered_set<uint64_t> g_snap_ids;
static std::unordered_set<int> g_snap_slots;
static int g_snap_hd = 0, g_snap_orig = 0;
void ge_texture_snapshot(int frames, const char* dir) {
    if (g_snap_frames.load() > 0) return;
    g_snap_dir = dir;
    std::error_code ec;
    std::filesystem::create_directories(g_snap_dir, ec);
    g_snap_reset.store(true);
    g_snap_frames.store(std::max(2, frames));
}
static bool snap_on(uint32_t frame_num) {
    if (g_snap_frames.load(std::memory_order_relaxed) <= 0) return false;
    if (g_snap_reset.exchange(false)) { g_snap_frame = frame_num; g_snap_ids.clear(); g_snap_slots.clear(); g_snap_hd = g_snap_orig = 0; }
    if (frame_num != g_snap_frame) {
        g_snap_frame = frame_num;
        if (g_snap_frames.fetch_sub(1) <= 1) {
            std::fprintf(stderr, "[TEXSNAP] end: %d hd, %d orig -> %s\n", g_snap_hd, g_snap_orig, g_snap_dir.c_str());
            return false;
        }
    }
    return true;
}
static void snap_note(uint64_t id, int w, int h, bool hd, const uint8_t* rgba) {
    if (!id || !g_snap_ids.insert(id).second) return;
    std::fprintf(stderr, "[TEXSNAP] %016llx %dx%d %s\n", (unsigned long long)id, w, h, hd ? "hd" : "orig");
    (hd ? g_snap_hd : g_snap_orig)++;
    if (!hd && rgba) {
        char name[32];
        std::snprintf(name, sizeof name, "/%016llx.png", (unsigned long long)id);
        psp_png_encode_rgba((g_snap_dir + name).c_str(), rgba, w, h);
    }
}

static uint64_t g_bound_pack_id = 0;
// Surface relief (psp_relief.h): a height map per texture id, by the game's rules or those in PSPRECOMP_RELIEF_MAP=<file>.
struct ReliefRules { std::unordered_map<uint64_t, ReliefRule> shape; std::unordered_map<uint64_t, float> crystal; };
static const ReliefRules& relief_table() {
    static const ReliefRules m = [] {
        ReliefRules t; auto& r = t.shape; std::unordered_map<uint64_t, ReliefRule> ends; std::string line; uint64_t id; ReliefRule rule;
        std::ifstream f; std::istringstream b(psp_relief_builtin()); const char* p = ENV_HOT("PSPRECOMP_RELIEF_MAP");
        if (p) f.open(p);
        std::istream& in = p ? static_cast<std::istream&>(f) : b;
        while (std::getline(in, line)) if (psp_relief_parse(line, &id, &rule)) { if (rule.kind == ReliefRule::Crystal) t.crystal[id] = rule.crystal(); else (rule.kind == ReliefRule::Ends ? ends : r)[id] = rule; }
        for (const auto& [i, e] : ends) if (const auto it = r.find(i); it != r.end()) it->second.ends = e.ends;
        std::fprintf(stderr, "[RELIEF] %zu texture rules, %zu crystals\n", r.size(), t.crystal.size());
        return t;
    }();
    return m;
}
static const std::unordered_map<uint64_t, ReliefRule>& relief_rules() { static const std::unordered_map<uint64_t, ReliefRule> none; return psp_relief_level() ? relief_table().shape : none; }
static bool crystals_on() { return psp_crystals_level() > 0 && !relief_table().crystal.empty(); }
struct ReliefTex { GLuint tex = 0; int asked_w = 0, src_w = 0, repeats = 3; float scale = 1.0f, layers = 0.0f; uint32_t used = 0; };   // used: g_relief_stage at the last draw
static uint32_t g_relief_stage = 0;
static std::unordered_map<uint64_t, ReliefTex> g_relief_tex;
struct ReliefMap { uint64_t tid; int src_w, w, h, repeats; std::vector<uint8_t> rgba; };
static std::atomic<int> g_relief_ready{0};
struct ReliefDone { std::mutex one, lock; std::vector<ReliefMap> maps; };
static ReliefDone& relief_done() { static auto* d = new ReliefDone; return *d; }   // never freed: a thread may outlive the statics
// A map takes 0.05 to 0.2 s, a stage has thirty: made on threads of their own, one at a time; until it is there the surface is drawn flat.
static void relief_make(uint64_t tid, const uint8_t* rgba, int w, int h) {
    const auto it = relief_rules().find(tid);
    if (it == relief_rules().end() || !rgba || w <= 0 || h <= 0) return;
    ReliefTex& t = g_relief_tex[tid];
    if (t.asked_w >= w) return;   // again only from a sharper picture (the pack's, which loads later)
    t.asked_w = w;
    ReliefRule rule = it->second; if (rule.ends.repeats < 0) rule.ends.repeats = psp_relief_repeats(rgba, w, h);
    const int f = std::max(1, std::min(w, h) / 512), sw = w / f, sh = h / f; std::vector<uint8_t> px = psp_relief_shrink(rgba, w, h, f);   // the maps are at most 512
    std::thread([tid, w, sw, sh, rule = std::move(rule), px = std::move(px)] {
        ReliefDone& d = relief_done(); std::lock_guard<std::mutex> turn(d.one);
        ReliefMap m{tid, w, 0, 0, rule.ends.repeats, {}};
        if (rule.kind == ReliefRule::Bars) m.rgba = psp_relief_layers(px.data(), sw, sh, rule, &m.w, &m.h);
        else {   // r = the height, a = the room to the picture's ends
            const std::vector<uint8_t> z = psp_relief_height(px.data(), sw, sh, rule, &m.w, &m.h), room = psp_relief_ends(m.w, m.h, m.repeats, rule);
            m.rgba.resize(z.size() * 4); for (size_t i = 0; i < z.size(); i++) { std::memset(&m.rgba[i * 4], z[i], 3); m.rgba[i * 4 + 3] = room[i]; }
        }
        std::lock_guard<std::mutex> l(d.lock); d.maps.push_back(std::move(m)); g_relief_ready.fetch_add(1, std::memory_order_release);
    }).detach();
}
static void relief_upload() {
    std::vector<ReliefMap> maps; { ReliefDone& d = relief_done(); std::lock_guard<std::mutex> l(d.lock); maps.swap(d.maps); }
    g_relief_ready.fetch_sub(int(maps.size()));
    glActiveTexture(GL_TEXTURE1);   // the relief program's own unit
    for (const ReliefMap& m : maps) {
        const auto it = relief_rules().find(m.tid); ReliefTex& t = g_relief_tex[m.tid];
        if (it == relief_rules().end() || m.rgba.empty() || t.src_w > m.src_w) { if (it == relief_rules().end()) t.asked_w = t.src_w; continue; }
        const bool layers = it->second.kind == ReliefRule::Bars;
        if (!t.tex) glGenTextures(1, &t.tex);
        t.src_w = m.src_w; t.repeats = m.repeats; t.scale = layers ? it->second.depth : it->second.scale(); t.layers = layers ? k_relief_edge / 512 : 0.0f;
        glBindTexture(GL_TEXTURE_2D, t.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m.w, m.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, m.rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glActiveTexture(GL_TEXTURE0);
}
float ge_texture_bound_crystal() { const auto& m = relief_table().crystal; const auto it = m.find(g_bound_pack_id); return it == m.end() ? 0.0f : it->second; }
unsigned ge_texture_bound_height(int* repeats, float* scale, float* layers) {
    if (relief_rules().empty()) return 0;
    if (g_relief_ready.load(std::memory_order_acquire) > 0) relief_upload();
    const auto it = g_relief_tex.find(g_bound_pack_id);
    if (it != g_relief_tex.end()) { it->second.used = g_relief_stage; *repeats = it->second.repeats; *scale = it->second.scale; *layers = it->second.layers; return it->second.tex; }
    static const bool log = ENV_HOT("PSPRECOMP_RELIEF_LOG") != nullptr;   // the stage textures that still need a rule
    if (log && g_bound_pack_id) { static std::unordered_map<uint64_t, int> seen; if (++seen[g_bound_pack_id] == 300) std::fprintf(stderr, "[RELIEF] no rule: %016llx\n", (unsigned long long)g_bound_pack_id); }
    return 0;
}
void ge_texture_relief_new_stage() {
    std::vector<std::pair<uint64_t, uint32_t>> maps; for (const auto& [id, t] : g_relief_tex) if (t.tex) maps.emplace_back(id, t.used);
    const std::vector<uint64_t> drop = psp_relief_drop(std::move(maps), 64, g_relief_stage++);   // 64: two or three stages, at most 90 MB
    if (drop.empty()) return;
    for (const uint64_t id : drop) { glDeleteTextures(1, &g_relief_tex[id].tex); g_relief_tex.erase(id); }
    for (auto& e : g_tex_cache) if (e.valid && std::find(drop.begin(), drop.end(), e.pack_id) != drop.end()) e.valid = false;   // loaded again when it is drawn: that makes its map again
    std::fprintf(stderr, "[RELIEF] %zu height maps of earlier stages dropped, %zu left\n", drop.size(), g_relief_tex.size());
}
uint64_t ge_texture_bound_pack_id() { return g_bound_pack_id; }
unsigned ge_texture_bound_name() { return g_bound_tex; }
// Content ids for other users (ge_texture_want_ids): the id last bound at each texture address, so a draw can be
// matched by what its texture holds before it is bound (a game texture's address can change between scenes).
// By the whole address (its high part comes with TEXBUFWIDTH). Render thread. The array answers nearly always; the map has the addresses that share a slot of
// it: without it a fighter who came in later could push out the crosshair's for good, and the game's own was drawn over the ring (user, 28 Dec).
static std::atomic<bool> g_want_ids{false};
void ge_texture_want_ids(bool on) { g_want_ids.store(on); }
struct AddrId { uint32_t addr; uint64_t id; };
static AddrId g_addr_ids[512];
static std::unordered_map<uint32_t, uint64_t> g_addr_all;
static uint32_t addr_slot(uint32_t addr) {   // test aid PSPRECOMP_TEST_TEXIDS_ONE=1: all in one slot
    static const bool one = ENV_HOT("PSPRECOMP_TEST_TEXIDS_ONE") != nullptr;
    return one ? 0u : ((addr >> 4) ^ (addr >> 13)) & 511u;
}
static inline void note_addr_id(uint32_t addr, uint64_t id) {
    if (!g_want_ids.load(std::memory_order_relaxed)) return;
    AddrId& e = g_addr_ids[addr_slot(addr)];
    if (e.addr == addr && e.id == id) return;
    e.addr = addr; e.id = id;
    if (g_addr_all.size() > 16384) g_addr_all.clear();   // (a fight has a few thousand)
    g_addr_all[addr] = id;
}
uint64_t ge_texture_id_of(const GeState& st) {
    if (!st.texture_enable) return 0;
    const uint32_t addr = psp_off(psp_ge_addr((st.tex_addr[0] & 0xFFFFFFu) | (((st.tex_bufw[0] >> 16) & 0xFFu) << 24)));
    const AddrId& e = g_addr_ids[addr_slot(addr)];
    if (e.addr == addr) return e.id;
    static const bool old = ENV_HOT("PSPRECOMP_TEXIDS_OLD") != nullptr;
    const auto it = old ? g_addr_all.end() : g_addr_all.find(addr);
    return it != g_addr_all.end() ? it->second : 0;
}
// Halves of redrawn pictures (GeTexHalves), by the editor's key: that the game's pieces were met holds for the session. A draw finds them by the
// texture's address, as the vertices are made before the texture is bound: the first draw after a load still shows the picture the game's way.
static std::vector<std::pair<std::string, GeTexHalves>> g_halves;
static struct { uint32_t addr; uint8_t halves; bool read; } g_halves_at[4];
int g_ge_tex_halves = 0;   // entries in use
static uint32_t tex_address(const GeState& state) { return state.tex_addr[0] | ((state.tex_bufw[0] >> 16) & 0xFFu) << 24; }
GeTexHalves* ge_texture_halves(const GeState& state, bool* read) {
    const uint32_t addr = tex_address(state);
    for (int i = 0; i < g_ge_tex_halves; i++)
        if (g_halves_at[i].addr == addr) { *read = g_halves_at[i].read; return &g_halves[size_t(g_halves_at[i].halves) - 1].second; }
    return nullptr;
}
static void restyle_halves() {   // what is not drawn in the new style is read the game's way again from its first draw on
    const PspTexEditMatchFn match = psp_texpack_editor_match();
    for (int i = g_ge_tex_halves; i-- > 0;)
        if (!match || match(g_halves[size_t(g_halves_at[i].halves) - 1].first) != PSP_TEXEDIT_DRAW) g_halves_at[i] = g_halves_at[--g_ge_tex_halves];
}
static void note_halves(const TexCacheEntry& e) {   // at every bind while there are some
    int i = 0;
    while (i < g_ge_tex_halves && g_halves_at[i].addr != e.psp_addr) i++;
    if (!e.halves) { if (i < g_ge_tex_halves) g_halves_at[i] = g_halves_at[--g_ge_tex_halves]; return; }
    if (i == int(std::size(g_halves_at))) i = 0;
    else if (i == g_ge_tex_halves) g_ge_tex_halves++;
    g_halves_at[i] = {e.psp_addr, e.halves, e.halves_read};
}
static uint32_t g_bound_avg = 0xFFFFFFFFu;
uint32_t ge_texture_bound_avg_color() { return g_bound_avg; }
static uint32_t g_bound_hash = 0;   // content (and palette) hash of the bound texture; 0 = none / a render target
uint32_t ge_texture_bound_hash() { return g_bound_hash; }
static float g_bound_refl = 0.f;
float ge_texture_bound_refl() { return g_bound_refl; }
// The entry's reflectivity, looked up again when the table changed (reflectivity.txt edited while the game runs).
static float entry_refl(TexCacheEntry& e) {
    const uint32_t gen = psp_refl_generation();
    if (e.refl_gen != gen) { e.refl_gen = gen; e.refl = e.pack_id ? float(psp_refl_encode(psp_refl_lookup(e.pack_id))) / 255.f : 0.f; }
    return e.refl;
}
// Average colour over up to ~1024 evenly spaced texels (alpha-weighted so cut-out edges do not darken it).
static uint32_t average_rgba(const uint8_t* px, long n) {
    if (n <= 0) return 0xFF808080u;
    const long step = n > 1024 ? n / 1024 : 1;
    uint64_t r = 0, g = 0, b = 0, w = 0, a = 0, cnt = 0;
    for (long i = 0; i < n; i += step) {
        const uint32_t al = px[i * 4 + 3];
        r += px[i * 4] * al; g += px[i * 4 + 1] * al; b += px[i * 4 + 2] * al; w += al; a += al; cnt++;
    }
    if (!w) return 0x00808080u;   // fully transparent
    const uint32_t ma = (uint32_t)(a / cnt);   // mean alpha in the top byte: cut-out / glow cards are told apart from solid surfaces by it
    return (uint32_t)(r / w) | (uint32_t)(g / w) << 8 | (uint32_t)(b / w) << 16 | ma << 24;
}

extern bool ge_draw_prefilter(GLuint tex, float* bias);   // psp_ge_draw.cpp

// An untextured draw into `target` after a pass that read it: still bound, it counts as read again, and the Vulkan layer copies the whole
// picture first (4-6 times a picture in a 3v3).
void ge_texture_release(GLuint target) {
    if (g_bound_tex != target && g_bound_tex != ~0u) return;
    bind_tex2d(0);
}

GLuint ge_texture_bind_external(GLuint gl_tex, const GeState& state) {
    g_bound_pack_id = 0;
    g_bound_avg = 0xFF808080u;
    g_bound_hash = 0;
    g_bound_refl = 0.f;
    bind_tex2d(gl_tex);
    // Render targets are always clamped (REPEAT would bleed the 480x272
    // image edge into the unused part of the declared 512x512 texture).
    // Parameters are remembered per texture so repeat binds cost nothing.
    uint32_t min_lin = state.tex_filter & 1;
    uint32_t mag_lin = (state.tex_filter >> 8) & 1;
    float bias = 0.f;
    const bool mip = min_lin && ge_draw_prefilter(gl_tex, &bias);   // sample the mip chain, see psp_ge_draw.cpp
    const uint32_t fkey = 0x100u | min_lin | (mag_lin << 1) | (mip ? 0x200u | (uint32_t(bias * 4.f) << 10) : 0u);
    int slot = -1;
    for (int i = 0; i < 8; i++) {
        if (applied[i].tex == gl_tex) { slot = i; break; }
    }
    if (slot < 0) {
        static int next = 0;
        slot = next++ & 7;
        applied[slot] = {gl_tex, 0};
    }
    if (applied[slot].key != fkey) {
        applied[slot].key = fkey;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                        mip ? GL_LINEAR_MIPMAP_LINEAR : min_lin ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER,
                        mag_lin ? GL_LINEAR : GL_NEAREST);
#ifndef PSP_GLES   // ES has no per-texture LOD bias
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, bias);
#endif
    }
    return gl_tex;
}

/// Upload the first `rows` rows of a bufw-wide RGBA8888 guest buffer into the
/// entry's texture (already bound), allocating the width x height storage the
/// first time. See the movie fast path in ge_texture_bind.
static void upload_movie_rows(TexCacheEntry& e, const uint8_t* rdram, uint32_t masked_addr,
                              int width, int height, int bufw, int rows, uint32_t serial) {
    const uint64_t t0 = psp_prof::enabled ? psp_prof::now() : 0;
    if (e.width != width || e.height != height) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        e.width = width;
        e.height = height;
    }
    rows = std::max(0, std::min(rows, height));
    if (rows > 0 && (uint64_t)masked_addr + (uint64_t)rows * bufw * 4 <= PSP_MEM_SIZE) {
        GLint prev_row = 0, prev_align = 4;
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prev_row);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_align);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, bufw);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, rows, GL_RGBA, GL_UNSIGNED_BYTE,
                        rdram + masked_addr);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, prev_row);
        glPixelStorei(GL_UNPACK_ALIGNMENT, prev_align);
    }
    e.movie_serial = serial;
    psp_prof::tex_bytes += (uint64_t)width * rows * 4;
    if (psp_prof::enabled) { psp_prof::movie_uploads++; psp_prof::movie_ns += psp_prof::now() - t0; }
}

GLuint ge_texture_bind(
    uint8_t* rdram,
    uint32_t frame_num
) {
    psp_spike::Scope pf_spk_(psp_spike::P_TEX);
    psp_perf::Scope perf_scope_(psp_perf::TEXTURE);
    const GeState& state = ge_get_state();

    g_bound_pack_id = 0;
    g_bound_avg = 0xFFFFFFFFu;
    g_bound_hash = 0;
    g_bound_refl = 0.f;
    if (g_trimming || g_trim_ask.load(std::memory_order_relaxed)) trim_step(frame_num);
    if (g_aniso_seen_epoch != g_aniso_epoch.load()) {   // anisotropic setting changed: reload every texture
        g_aniso_seen_epoch = g_aniso_epoch.load();
        ge_texture_invalidate_all();
    }
    {   // surface relief or crystals switched on: the height maps are made, and the ids known, when a texture loads
        const int on = (psp_relief_level() > 0) | (psp_crystals_level() > 0) << 1; static int had = on;
        if (on != had) { if (on & ~had) ge_texture_invalidate_all(); had = on; }
    }
    {   // somebody wants the ids from now on: textures that came in without one are loaded again
        static bool had = false; const bool on = g_want_ids.load(std::memory_order_relaxed);
        if (on != had) { had = on; if (on) for (auto& e : g_tex_cache) if (e.valid && !e.pack_id) e.valid = false; }
    }
    {   // another texture editor: reload every texture; it draws something else now (another controller style): only the ones it knows
        static unsigned seen = 0, seen_style = 0;
        const unsigned ep = psp_texpack_editor_epoch(), style = psp_texpack_restyle_epoch();
        if (seen != ep) { seen = ep; seen_style = style; ge_texture_invalidate_all(); }
        if (seen_style != style) { seen_style = style; drop_entries([](const TexCacheEntry& e) { return e.editable; }); restyle_halves(); }
    }
    {   // files of the pack changed on disk (a pack update while playing): reload only those textures
        static std::vector<uint64_t> ids;
        if (psp_texpack_take_changed_ids(ids)) {
            std::unordered_set<uint64_t> set(ids.begin(), ids.end()); ids.clear();
            drop_entries([&](const TexCacheEntry& e) { return e.pack_id && set.count(e.pack_id); });
        }
    }
    if (g_screen_pics) drop_old_screen_pics(frame_num);
    if (!state.texture_enable) {
        bind_tex2d(0);
        return 0;
    }

    // Extract texture parameters
    int log2_w = state.tex_size[0] & 0xFF;
    int log2_h = (state.tex_size[0] >> 8) & 0xFF;
    if (log2_w > 10 || log2_h > 10) {   // garbage state (a list that ran into data): no texture rather than a 2^n-wide upload (the Deck's driver aborted on one; see the 1x1 guard below)
        static int warned = 0;
        if (warned++ < 8) std::fprintf(stderr, "[TEX] texture size exponents %d x %d (implausible): drawn untextured\n", log2_w, log2_h);
        bind_tex2d(0);
        return 0;
    }
    int width  = 1 << log2_w;
    int height = 1 << log2_h;
    int fmt    = state.tex_format;

    // Compute PSP address
    uint32_t psp_addr = tex_address(state);   // (with TEXBUFWIDTH's upper bits)
    uint32_t masked_addr = psp_off(psp_ge_addr(psp_addr));

    // Compute data size and hash. TEXBUFWIDTH is the row stride in texels and may differ from the power-of-two texture
    // width (fonts and render targets use e.g. 384-wide rows in a 512-wide texture); the source data is bufw texels per
    // row, height rows.
    int bpp = tex_format_bpp(fmt);
    int bufw = state.tex_bufw[0] & 0x7FF;
    if (bufw == 0) bufw = width;
    int stride_bytes = (bufw * bpp + 7) / 8;
    int data_bytes = stride_bytes * height;
    // Content hash window. A cache key that sees only the first 4 KiB misses a game rewriting the rest of a texture in
    // place (dynamic text / glow sprites) and keeps serving the stale decode. PSPRECOMP_TEX_HASH=head hashes only the
    // head, =full hashes everything.
    static const int hash_mode = [] {
        const char* e = ENV_HOT("PSPRECOMP_TEX_HASH");
        return !e ? 1 : (e[0] == 'h' ? 0 : (e[0] == 'f' ? 2 : 1));
    }();
    // Default: textures up to 256 KiB are hashed whole. A sampled hash (head + a few strided windows) can miss a change
    // that touches only a small area: Dissidia swaps the eye / mouth cells of a face texture in place (Ultimecia's alt
    // looks), and a stale decode then shows the wrong face parts.
    int hash_bytes = hash_mode == 2 ? data_bytes : (hash_mode == 0 ? std::min(data_bytes, 4096)
                    : (data_bytes <= 262144 ? data_bytes : std::min(data_bytes, 16384)));

    if (masked_addr + hash_bytes
        > static_cast<int>(PSP_MEM_SIZE)) {
        bind_tex2d(0);
        return 0;
    }
    const bool screen_pic = fmt == GE_TFMT_CLUT8 && width == 512 && height == 512 && bufw == kScreenW;
    if (screen_pic && hash_mode == 1) hash_bytes = kScreenW * kScreenH;

    // Movie frame fast path. sceMpeg writes each decoded frame to a known
    // guest buffer and bumps a serial per write, so the texture never needs
    // hashing (the 4 KiB window covers only the top two rows of a 512-px RGBA
    // frame, which can stay identical across frames), and an update uploads
    // only the decoded rows straight from guest memory into the existing GL
    // texture (no raw/unswizzle/pack/RGBA staging copies, no reallocation).
    uint32_t mv_serial = 0;
    int mv_rows = 0;
    // PSPRECOMP_MOVIE_TEXFAST=0 disables the fast path (diagnostic).
    static const bool movie_fast = !(ENV_HOT("PSPRECOMP_MOVIE_TEXFAST") &&
                                     ENV_HOT("PSPRECOMP_MOVIE_TEXFAST")[0] == '0');
    const bool movie = movie_fast && fmt == GE_TFMT_8888 && !(state.tex_mode & 1) && bufw == width &&
                       psp_mpeg_frame_info(masked_addr, 3, &mv_serial, &mv_rows);
    if (movie) mv_rows = std::min(mv_rows, height);
    {
        static const bool dbg = ENV_HOT("PSPRECOMP_MOVIE_TEXDBG") != nullptr;
        uint32_t s2 = 0; int r2 = 0;
        if (dbg && fmt == GE_TFMT_8888 && width == 512 && height == 512) {
            bool reg = psp_mpeg_frame_info(masked_addr, 3, &s2, &r2);
            uint32_t hh = 2166136261u;
            for (int y = 0; y < 272; y += 3) for (int x = 0; x < 2048; x += 61) hh = (hh ^ rdram[masked_addr + y * 2048 + x]) * 16777619u;
            std::fprintf(stderr, "[MVBIND] addr=%08X reg=%d serial=%u rows=%d fast=%d hash=%08X\n", masked_addr, (int)reg, s2, r2, (int)movie, hh);
        }
    }
    uint32_t content_hash;
    if (movie) {
        content_hash = 0x4D56'4946u;
    } else {
        psp_prof::Scope hs(psp_prof::S_TEXHASH);
        if (psp_prof::enabled) {
            static uint64_t ring[254]; static unsigned pos = 0;
            const uint64_t k = ((uint64_t)masked_addr << 20) ^ (uint64_t)data_bytes;
            for (uint64_t r : ring) if (r == k) { psp_prof::tex_hash_dup++; break; }
            ring[pos++ % 254] = k;
            psp_prof::tex_hash_bytes += hash_bytes;
        }
        const uint64_t mkey = ((uint64_t)masked_addr << 32) ^ ((uint64_t)(uint32_t)data_bytes << 3) ^ (uint64_t)(hash_bytes + 1) * 0x9E3779B97F4A7C15ull;
        HashMemoEntry& me = g_hash_memo[(mkey ^ (mkey >> 21)) % kMemoSize];
        if (hash_memo_enabled() && me.gen == g_hash_memo_gen && me.key == mkey) {
            content_hash = me.hash;
            psp_prof::tex_hash_memo++;
        } else {
        content_hash = fnv1a_hash(rdram + masked_addr, hash_bytes);
        if (hash_mode == 1 && !screen_pic && data_bytes > hash_bytes && (uint64_t)masked_addr + data_bytes <= PSP_MEM_SIZE) {
            // 48 strided 64-byte windows over the remainder of the texture.
            const int rest = data_bytes - hash_bytes;
            const int step = std::max(64, rest / 48);
            for (int off = hash_bytes; off + 64 <= data_bytes; off += step)
                content_hash = content_hash * 0x9E3779B1u ^ fnv1a_hash(rdram + masked_addr + off, 64);
        }
        me = {mkey, content_hash, g_hash_memo_gen};
        }
    }

    // Cache lookup. The key also covers texture size/format/stride/swizzle and,
    // for palettised formats, the palette the texture was decoded with.
    TexKey key{};
    key.psp_addr = psp_addr;
    key.content_hash = content_hash;
    key.size_reg = state.tex_size[0] & 0xFFFF;
    key.bufw = state.tex_bufw[0] & 0x7FF;
    key.format = (uint32_t)fmt;
    key.swizzle = state.tex_mode & 1;
    if (fmt == GE_TFMT_CLUT4 || fmt == GE_TFMT_CLUT8 || fmt == GE_TFMT_CLUT16 || fmt == GE_TFMT_CLUT32) {
        key.clut_hash = hash_clut(rdram, state, fmt);
        key.clut_format = state.clut_format;
    }
    psp_prof::tex_binds++;
    {   static const bool tc_off = [] { const char* e = ENV_HOT("PSPRECOMP_TEXCACHE_LOG"); return e && e[0] == '0'; }();
        static uint32_t tc_last = 0; g_tc_frame = frame_num;
        if (!tc_off && frame_num - tc_last >= 600u) { if (tc_last) std::fprintf(stderr, "[TEXCACHE] %u frames: binds %llu, misses %llu, evictions %llu (%llu of an entry used in the last 2 frames), cache %d entries, storage reused %llu of %llu\n",
                frame_num - tc_last, (unsigned long long)g_tc_binds, (unsigned long long)g_tc_miss, (unsigned long long)g_tc_evict, (unsigned long long)g_tc_evict_hot, TEX_CACHE_SIZE, (unsigned long long)g_spare_hit, (unsigned long long)(g_spare_hit + g_spare_miss));
            tc_last = frame_num; g_tc_binds = g_tc_miss = g_tc_evict = g_tc_evict_hot = 0; } }
    int slot = find_or_evict(key);
    auto& entry = g_tex_cache[slot];
    g_bound_hash = (content_hash * 0x9E3779B1u) ^ key.clut_hash ^ (uint32_t)key.size_reg;   // stable across runs (unlike the address)

    if (movie && psp_prof::enabled) psp_prof::movie_binds++;
    // A provisional entry (the game's own texels shown while the HD replacement decodes on a worker) is decoded again once it is ready.
    if (key_matches(entry, key) && entry.pending_id && psp_texpack_pending_ready(entry.pending_id)) entry.valid = false;
    if (entry.halves && !entry.halves_read && g_halves[size_t(entry.halves) - 1].second.met) entry.valid = false;   // (found: drawn again with both halves)
    const bool snap = !movie && fmt <= GE_TFMT_CLUT8 && snap_on(frame_num);
    if (snap && key_matches(entry, key)) {
        if (entry.pack_id && (entry.replaced || entry.pending_id)) snap_note(entry.pack_id, width, height, true, nullptr);
        else if (!(entry.pack_id && g_snap_ids.count(entry.pack_id)) && g_snap_slots.insert(slot).second) entry.valid = false;   // decoded again below
    }
    if (key_matches(entry, key)) {
        // Cache hit
        entry.last_frame = frame_num;
        g_bound_pack_id = entry.pack_id;
        note_addr_id(static_cast<uint32_t>(masked_addr), entry.pack_id);
        g_bound_avg = entry.avg_rgba;
        g_bound_refl = entry_refl(entry);
        if (g_ge_tex_halves || entry.halves) note_halves(entry);
        bind_tex2d(entry.gl_tex);
        if (movie && entry.movie_serial != mv_serial) {
            upload_movie_rows(entry, rdram, masked_addr, width, height, bufw, mv_rows, mv_serial);
        }
        apply_tex_params(entry, state);
        return entry.gl_tex;
    }

    if (movie) {
        // First sight of this movie buffer (or its slot was evicted).
        if (entry.gl_tex == 0) glGenTextures(1, &entry.gl_tex);
        bind_tex2d(entry.gl_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);   // no mip levels
        entry.width = 0; entry.height = 0; entry.reuse = 0;   // force storage allocation
        set_bytes(entry, (size_t)width * height * 4);
        upload_movie_rows(entry, rdram, masked_addr, width, height, bufw, mv_rows, mv_serial);
        entry.psp_addr = psp_addr;
        entry.content_hash = content_hash;
        entry.clut_hash = key.clut_hash;
        entry.clut_format = key.clut_format;
        entry.size_reg = key.size_reg;
        entry.bufw = key.bufw;
        entry.swizzle = key.swizzle;
        entry.wrap = 0xFFFFFFFFu;
        entry.filter = 0xFFFFFFFFu;
        entry.mips = false;
        entry.replaced = false;
        entry.pack_id = 0; entry.pending_id = 0;
        entry.editable = false;
        entry.screen_pic = false;
        entry.halves = 0; entry.halves_read = false;
        entry.avg_rgba = 0xFF808080u;
        g_bound_avg = entry.avg_rgba;
        entry.refl = 0.f; entry.refl_gen = psp_refl_generation();
        g_bound_refl = 0.f;
        entry.format = fmt;
        entry.last_frame = frame_num;
        entry.valid = true;
        entry.digest = key_digest(key);
        apply_tex_params(entry, state);
        return entry.gl_tex;
    }

    // Cache miss -- decode texture
    psp_prof::tex_miss++;
    { psp_ge_note_tex_range(static_cast<uint32_t>(masked_addr), static_cast<uint32_t>(data_bytes)); }   // (rollback: never exchanged by a resync)
    psp_prof::tex_bytes += (uint64_t)width * height * 4;
    bool swizzle = (state.tex_mode & 1) != 0;
    int width_bytes = (width * bpp + 7) / 8;

    // Read raw texture data from rdram
    std::vector<uint8_t> raw_data(data_bytes);
    if (masked_addr + data_bytes
        <= static_cast<int>(PSP_MEM_SIZE)) {
        std::memcpy(
            raw_data.data(),
            rdram + masked_addr,
            data_bytes);
    }

    // Unswizzle if needed
    std::vector<uint8_t> linear_data;
    const uint8_t* src_data = raw_data.data();
    if (swizzle && stride_bytes >= 16 && height >= 8) {
        linear_data.resize(data_bytes);
        unswizzle_texture(
            raw_data.data(), linear_data.data(),
            stride_bytes, height);
        src_data = linear_data.data();
    }

    // Repack rows from the bufw stride to the texture width the converters
    // expect; texels past the stride (bufw < width) are undefined on the PSP,
    // left zero here.
    std::vector<uint8_t> packed_data;
    const uint8_t* const rows = src_data;   // as stored: bufw texels each
    if (stride_bytes != width_bytes) {
        packed_data.assign((size_t)width_bytes * height, 0);
        int copy = std::min(stride_bytes, width_bytes);
        for (int y = 0; y < height; y++)
            std::memcpy(packed_data.data() + (size_t)y * width_bytes,
                        src_data + (size_t)y * stride_bytes, copy);
        src_data = packed_data.data();
    }

    // Texture pack: stable id over the decoded source (only when dump /
    // replacement / upscale is on; fmt <= CLUT8 are the formats decoded here).
    const bool is_pal = (fmt == GE_TFMT_CLUT4 || fmt == GE_TFMT_CLUT8 || fmt == GE_TFMT_CLUT16 || fmt == GE_TFMT_CLUT32);
    uint8_t clut_rgba[512 * 4];
    if (is_pal) read_clut_palette(rdram, state, clut_rgba);
    const bool pack_on = fmt <= GE_TFMT_CLUT8 && psp_texpack_active();
    // The FX shader overrides match draws by the same id (psp_fx_shader.h).
    // The reflectivity table (psp_refl_table.h) is keyed by the same id.
    const bool id_on = pack_on || (fmt <= GE_TFMT_CLUT8 && (snap || !relief_rules().empty() || crystals_on() || psp_fx_want_ids() || psp_refl_table_active() || psp_texpack_watching() || g_want_ids.load(std::memory_order_relaxed)));
    uint64_t tid = 0;
    std::vector<uint8_t> pack_px;      // replacement / upscaled pixels
    int pack_w = 0, pack_h = 0;
    bool replaced = false;
    // Our own id-named files first: they are curated for this project and replace the PPSSPP pack's entries where
    // that pack only holds a pixel-repeated copy of the original (docs/texture-packs.md).
    if (id_on)
        tid = psp_texpack_make_id(src_data, (size_t)width_bytes * height, fmt, width, height,
                                  fmt == GE_TFMT_CLUT4 ? 4 : fmt == GE_TFMT_CLUT8 ? 8 : 0, clut_rgba);
    const PspTexEditFn edit = fmt <= GE_TFMT_CLUT8 && masked_addr < PSP_MEM_SIZE ? psp_texpack_editor() : nullptr;
    uint64_t screen_id = screen_pic && (id_on || edit) ? psp_texpack_make_id(rows, (size_t)kScreenW * kScreenH, fmt, kScreenW, kScreenH, 8, clut_rgba) : 0;
    if (screen_id && id_on) { if (psp_texpack_has(tid)) screen_id = 0; else tid = screen_id; }   // (0 from here on: a pack has a picture of the whole texture)
    psp_texpack_take_pending();
    std::vector<uint8_t> pack_astc;    // an .astc replacement kept as GPU blocks: its file
    if (pack_on && !replaced) {
        // An .astc replacement is kept as GPU blocks unless the binder needs the pixels (watched textures).
        PspTexWant want;
        want.blocks_ok = astc_gpu() && !psp_texpack_is_watched(tid);
        want.orig_w = width; want.orig_h = height; want.mips_always = aniso_applied() > 1.f;
        if (screen_id) {   // pixels: blocks cannot be put into a corner that is no multiple of their size
            want.blocks_ok = false;
#ifdef __ANDROID__
            want.max_w = 2 * kScreenW;         // (a quarter of the memory)
#endif
        }
        PspTexReplacement rep;
        replaced = psp_texpack_load_replacement_ex(tid, want, rep);
        if (replaced) { pack_w = rep.w; pack_h = rep.h; if (rep.astc.empty()) pack_px.swap(rep.rgba); else pack_astc.swap(rep.astc); }
    }

    // PPSSPP-style pack (textures.ini + hash-named files): its key comes from the raw guest memory, not from the
    // decoded texels. The same description of the texture gives the texture editor its key (psp_texpack_set_editor),
    // pack or no pack.
    auto ppsspp_tex = [&]() {
        PspPpssppTex pt{};
        pt.addr = psp_addr;
        pt.size_reg = key.size_reg;
        pt.fmt = fmt; pt.width = width; pt.height = height; pt.bufw = bufw ? bufw : width;
        pt.mem = rdram + masked_addr;
        pt.mem_len = PSP_MEM_SIZE - masked_addr;
        if (is_pal) {
            const uint32_t ca = clut_address(state);
            const size_t bpe = (state.clut_format & 3) == GE_CMODE_32BIT_ABGR8888 ? 4 : 2;
            const size_t base_bytes = (size_t)((state.clut_format >> 16) & 0x1F) * 16 * bpe;
            size_t loaded = (size_t)state.clut_load_blocks * 32;
            if (!loaded) loaded = (size_t)(fmt == GE_TFMT_CLUT4 ? 16 : 256) * bpe;   // no LOADCLUT seen: the palette size
            const size_t cap = std::max<size_t>(1024, loaded);
            size_t ext = std::min(loaded + base_bytes, cap);
            if (ca < PSP_MEM_SIZE) ext = std::min<size_t>(ext, PSP_MEM_SIZE - ca);
            pt.has_clut = true;
            pt.clut_format = state.clut_format;
            pt.clut = rdram + ca;
            pt.clut_len = ext;
        }
        return pt;
    };
    if (!replaced && fmt <= GE_TFMT_CLUT8 && psp_texpack_ppsspp_active() && masked_addr < PSP_MEM_SIZE) {
        const PspPpssppTex pt = ppsspp_tex();
        replaced = psp_texpack_ppsspp_lookup(pt, pack_px, pack_w, pack_h);
        if (replaced) screen_id = 0;
    }
    // HD text: a CLUT4 buffer the game filled with sceFontGetCharGlyphImage (psp_hle_font.h) is replaced by the glyphs
    // drawn again at a higher resolution; the coverage is mapped through the strip's own palette.
    if (!replaced && fmt == GE_TFMT_CLUT4 && !swizzle && masked_addr < PSP_MEM_SIZE && psp_font_hd_scale() > 1) {
        std::vector<uint8_t> cov;
        int hw = 0, hh = 0;
        if (psp_font_hd_strip(rdram + masked_addr, (size_t)PSP_MEM_SIZE - masked_addr, width, height, bufw ? bufw : width, cov, hw, hh)) {
            const ClutIdx ci(state);
            uint8_t ramp[16][4];
            for (int i = 0; i < 16; i++) std::memcpy(ramp[i], clut_rgba + ci((uint32_t)i) * 4, 4);
            pack_px.resize((size_t)hw * hh * 4);
            for (size_t i = 0; i < (size_t)hw * hh; i++) {
                const float t = cov[i] * (15.0f / 255.0f);
                const int i0 = (int)t, i1 = std::min(15, i0 + 1);
                const float f = t - (float)i0;
                for (int k = 0; k < 4; k++) pack_px[i * 4 + k] = (uint8_t)(ramp[i0][k] * (1 - f) + ramp[i1][k] * f + 0.5f);
            }
            pack_w = hw; pack_h = hh;
            replaced = true;
        }
    }

    const uint64_t pending_id = replaced ? (psp_texpack_take_pending(), 0) : psp_texpack_take_pending();
    if (replaced && tid && psp_texpack_watching()) psp_texpack_watch_store(tid, pack_px.data(), pack_w, pack_h);

    // Convert to RGBA8888
    std::vector<uint8_t> rgba;
    auto decode_original = [&]() {
    rgba.resize((size_t)width * height * 4);

    switch (fmt) {
    case GE_TFMT_8888:
        std::memcpy(rgba.data(), src_data,
                    width * height * 4);
        break;
    case GE_TFMT_5650:
        convert_5650_to_rgba(
            src_data, rgba.data(), width, height);
        break;
    case GE_TFMT_5551:
        convert_5551_to_rgba(
            src_data, rgba.data(), width, height);
        break;
    case GE_TFMT_4444:
        convert_4444_to_rgba(
            src_data, rgba.data(), width, height);
        break;
    case GE_TFMT_CLUT4: case GE_TFMT_CLUT8: case GE_TFMT_CLUT16: case GE_TFMT_CLUT32:
        decode_clut(src_data, rgba.data(), width, height,
                    fmt == GE_TFMT_CLUT4 ? 4 : fmt == GE_TFMT_CLUT8 ? 8 : fmt == GE_TFMT_CLUT16 ? 16 : 32,
                    clut_rgba, ClutIdx(state));
        break;
    default:
        // Unsupported format: magenta fill
        for (int i = 0; i < width * height; i++) {
            rgba[i * 4 + 0] = 0xFF;
            rgba[i * 4 + 1] = 0x00;
            rgba[i * 4 + 2] = 0xFF;
            rgba[i * 4 + 3] = 0xFF;
        }
        break;
    }
    };
    // The game module's redraw of its textures (button symbols in the controller's style): the key alone says whether this is one of
    // them, so no other texture is ever decoded for it.
    int edit_match = PSP_TEXEDIT_NO;
    std::string edit_key;
    const int pic_w = screen_id ? kScreenW : width, pic_h = screen_id ? kScreenH : height;   // what the editor and the pack's tools get
    if (edit) {
        const PspTexEditKeyedFn keyed = psp_texpack_editor_keyed();
        const PspTexEditMatchFn match = psp_texpack_editor_match();
        if (keyed && match && keyed(pic_w, pic_h)) {
            if (screen_id) { char id[20]; std::snprintf(id, sizeof id, "%016llx", (unsigned long long)screen_id); edit_key = id; }
            else edit_key = psp_texpack_ppsspp_key(ppsspp_tex());
            edit_match = match(edit_key);
        }
    }
    std::vector<uint8_t> screen_px;   // the full-screen picture out of rgba
    const auto original = [&]() -> const uint8_t* {   // pic_w x pic_h, once it is decoded
        if (!screen_id) return rgba.data();
        if (screen_px.empty()) {
            screen_px.resize((size_t)kScreenW * kScreenH * 4);
            for (int y = 0; y < kScreenH; y++) std::memcpy(screen_px.data() + (size_t)y * kScreenW * 4, rgba.data() + (size_t)y * width * 4, (size_t)kScreenW * 4);
        }
        return screen_px.data();
    };
    const auto known_halves = [&] { return std::find_if(g_halves.begin(), g_halves.end(), [&](const auto& h) { return h.first == edit_key; }); };
    if (edit_match == PSP_TEXEDIT_DRAW) { const auto h = known_halves(); psp_texpack_halves_begin(h != g_halves.end() && h->second.met); }
    // The button symbols follow the controller even where a texture pack (the HD upscales) supplies the sheet: the module paints them
    // over the pack's picture, and its result wins; with nothing to draw (the PSP style) the pack's image stays.
    if (replaced && edit_match == PSP_TEXEDIT_DRAW) {
        decode_original();
        std::vector<uint8_t> base_px, ed;
        const std::vector<uint8_t>& stored = pack_px.empty() ? pack_astc : pack_px;
        psp_texpack_set_edit_base(screen_id ? (uint32_t)screen_id : psp_texpack_xxh32(stored.data(), stored.size(), 0), [&](int& bw, int& bh) -> const uint8_t* {
            if (!pack_px.empty()) { bw = pack_w; bh = pack_h; return pack_px.data(); }
            std::string err;
            if (base_px.empty() && !psp_astc_decode_rgba(pack_astc.data(), pack_astc.size(), base_px, pack_w, pack_h, &err)) return nullptr;
            bw = pack_w; bh = pack_h;
            return base_px.data();
        });
        int ew = 0, eh = 0;
        const bool ok = edit(edit_key, original(), pic_w, pic_h, ed, ew, eh);
        psp_texpack_set_edit_base(0, nullptr);
        if (ok) { pack_px.swap(ed); pack_w = ew; pack_h = eh; pack_astc.clear(); }
        else rgba.clear();
    }
    if (!replaced) {
    decode_original();
    if (edit_match == PSP_TEXEDIT_DRAW) {
        std::vector<uint8_t> ed;
        int ew = 0, eh = 0;
        if (edit(edit_key, original(), pic_w, pic_h, ed, ew, eh)) { pack_px.swap(ed); pack_w = ew; pack_h = eh; }
    }
    if (pack_on) {
        PspTexMeta meta{pic_w, pic_h, fmt, is_pal ? (int)(state.clut_format & 3) : -1, psp_addr};
        psp_texpack_note(tid, meta, original());   // dumps keep the game's own picture
        std::vector<uint8_t> up;
        int uw = 0, uh = 0;
        if (pack_px.empty() && psp_texpack_upscale(tid, original(), pic_w, pic_h, up, uw, uh)) {
            pack_px.swap(up); pack_w = uw; pack_h = uh;
        }
    }
    if (tid && psp_texpack_watching()) {   // what the game gets for a watched texture: the upscale, or nothing (the original)
        if (!pack_px.empty()) psp_texpack_watch_store(tid, pack_px.data(), pack_w, pack_h);
        else psp_texpack_watch_store(tid, nullptr, 0, 0);
    }
    }   // !replaced

    // PSPRECOMP_TEX_WHITE=1: log every decoded texture that is (almost) uniformly
    // opaque white - the signature of a mis-decoded CLUT / format.
    {
        static const bool tex_white = ENV_HOT("PSPRECOMP_TEX_WHITE") != nullptr;
        if (tex_white && !rgba.empty()) {
            long w = 0, n = (long)width * height;
            for (long i = 0; i < n; i++)
                if (rgba[i * 4] > 250 && rgba[i * 4 + 1] > 250 && rgba[i * 4 + 2] > 250 && rgba[i * 4 + 3] > 250) w++;
            if (w * 100 >= n * 85)
                std::fprintf(stderr, "[TEX_WHITE] fmt=%d %dx%d bufw=%d addr=0x%08X swz=%d clut=0x%08X clf=0x%X white=%ld/%ld func=%u\n",
                    fmt, width, height, bufw, psp_addr, (state.tex_mode & 1) ? 1 : 0, clut_address(state),
                    (unsigned)state.clut_format, w, n, (unsigned)state.tex_func);
        }
    }

    // PSPRECOMP_TEX_DUMP=<hex addr>[,<hex addr>...]: write each decode of those guest
    // addresses to $PSPRECOMP_TEX_DUMP_DIR (default /tmp)/tex_<addr>_<n>.tga.
    {
        static const char* dump_env = ENV_HOT("PSPRECOMP_TEX_DUMP");
        if (dump_env && !rgba.empty()) {
            char tok[16]; snprintf(tok, sizeof tok, "%X", psp_addr);
            std::string list = std::string(",") + dump_env + ",";
            const bool by_hash = !std::strcmp(dump_env, "hash");   // every texture, named by ge_texture_bound_hash (stage_shine.py)
            if (by_hash || list.find(std::string(",") + tok + ",") != std::string::npos) {
                static int dn = 0;
                const char* dir = ENV_HOT("PSPRECOMP_TEX_DUMP_DIR");
                char path[512]; snprintf(path, sizeof path, "%s/tex_%X_%d.tga", dir ? dir : "/tmp", psp_addr, dn++);
                if (by_hash) snprintf(path, sizeof path, "%s/%08x.tga", dir ? dir : "/tmp", g_bound_hash);
                if (FILE* f = fopen(path, "wb")) {
                    uint8_t h[18] = {0, 0, 2, 0,0,0,0,0, 0,0,0,0, (uint8_t)(width & 255), (uint8_t)(width >> 8),
                                     (uint8_t)(height & 255), (uint8_t)(height >> 8), 32, 8 | 0x20};
                    fwrite(h, 1, 18, f);
                    for (long i = 0; i < (long)width * height; i++) {
                        uint8_t px[4] = {rgba[i * 4 + 2], rgba[i * 4 + 1], rgba[i * 4], rgba[i * 4 + 3]};
                        fwrite(px, 1, 4, f);
                    }
                    fclose(f);
                    std::fprintf(stderr, "[TEX_DUMP] %s fmt=%d %dx%d clut=0x%08X clf=0x%X\n", path, fmt, width, height,
                                 clut_address(state), (unsigned)state.clut_format);
                }
            }
        }
    }

    // PSPRECOMP_DRAW_TRACE: summarise the first decoded textures.
    static int tex_trace_n = 0;
    static const bool tex_trace = ENV_HOT("PSPRECOMP_DRAW_TRACE") != nullptr;
    if (tex_trace && tex_trace_n < 24 && !rgba.empty()) {
        tex_trace_n++;
        long nonblack = 0, opaque = 0, n = (long)width * height;
        for (long i = 0; i < n; i++) {
            if (rgba[i * 4] | rgba[i * 4 + 1] | rgba[i * 4 + 2]) nonblack++;
            if (rgba[i * 4 + 3] > 8) opaque++;
        }
        std::fprintf(stderr, "[TEX_TRACE] fmt=%d %dx%d addr=0x%08X swz=%d nonblack=%ld/%ld opaque=%ld px0=%02X%02X%02X%02X\n",
            (int)state.tex_format, width, height, psp_addr, (state.tex_mode & 1) ? 1 : 0,
            nonblack, n, opaque, rgba[0], rgba[1], rgba[2], rgba[3]);
    }

    // A broken display list (garbage state) can ask for a texture of up to 32768 x 32768 (the size fields are 4-bit
    // exponents; the PSP's real maximum is 512), which can abort the driver inside vmaCreateImage. Such a texture is
    // uploaded as one transparent pixel instead.
    if (pack_px.empty() && pack_astc.empty() && (width <= 0 || height <= 0 || width > 1024 || height > 1024)) {
        static int warned = 0;
        if (warned++ < 8) std::fprintf(stderr, "[TEX] implausible texture %dx%d at 0x%08X (a list that ran into data?): uploaded as 1x1\n", width, height, psp_addr);
        width = height = 1; rgba.assign(4, 0);
    }
    // Upload to GL
    const bool pk = !pack_px.empty(); const int up_w = pk ? pack_w : width, up_h = pk ? pack_h : height;
    const bool up_mips = pk ? pack_w > 2 * width || pack_h > 2 * height || aniso_applied() > 1.f : aniso_applied() > 1.f && width >= 4 && height >= 4;
    const uint8_t up_reuse = up_mips ? 2 : 1; bool reused = false;
    if (entry.gl_tex == 0 && pack_astc.empty() && !(pk && screen_id)) reused = (entry.gl_tex = spare_take(up_w, up_h, up_reuse)) != 0;
    if (entry.gl_tex == 0) {
        glGenTextures(1, &entry.gl_tex);
    }
    bind_tex2d(entry.gl_tex);
    int astc_levels = 0;
    if (!pack_astc.empty() && !upload_astc(pack_astc, &astc_levels)) {   // (refused: decode it after all)
        std::string err;
        if (!psp_astc_decode_rgba(pack_astc.data(), pack_astc.size(), pack_px, pack_w, pack_h, &err)) { pack_px.clear(); replaced = false; decode_original(); }   // (then the game's own texture)
        pack_astc.clear();
    }
    const bool pack_px_used = !pack_px.empty() || astc_levels > 0;
    if (snap) snap_note(tid, screen_id ? kScreenW : width, screen_id ? kScreenH : height, pack_px_used || pending_id, rgba.empty() ? nullptr : original());
    entry.screen_pic = pack_px_used && screen_id && astc_levels == 0;
    if (astc_levels > 0) {
        entry.mips = astc_levels > 1;   // its own levels (the loader took it only when it needs none or has them)
        set_bytes(entry, pack_astc.size());
    } else if (entry.screen_pic) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        upload_screen_pic(pack_px, pack_w, pack_h, pack_w, pack_h);
        entry.mips = false;
        g_screen_pics = true;
        set_bytes(entry, (size_t)pack_w * pack_h * 4);
    } else {
        // Minified replacements alias without mips; generate them when the
        // image is more than 2x the original (the game picks whether they are
        // sampled, see apply_tex_params).
        entry.mips = pack_px_used ? pack_w > 2 * width || pack_h > 2 * height || aniso_applied() > 1.f
                                  : aniso_applied() > 1.f && width >= 4 && height >= 4;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, entry.mips ? 1000 : 0);   // before the upload: the Vulkan layer makes room for as many levels as this allows
        const uint8_t* const src = pack_px_used ? pack_px.data() : rgba.data();
        if (reused) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, up_w, up_h, GL_RGBA, GL_UNSIGNED_BYTE, src);
        else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pack_px_used ? pack_w : width, pack_px_used ? pack_h : height, 0, GL_RGBA, GL_UNSIGNED_BYTE, src);
        if (entry.mips) glGenerateMipmap(GL_TEXTURE_2D);
        const size_t px = pack_px_used ? (size_t)pack_w * pack_h : (size_t)width * height;
        set_bytes(entry, entry.mips ? px * 16 / 3 : px * 4);
    }
    entry.reuse = astc_levels > 0 || entry.screen_pic ? 0 : entry.mips ? 2 : 1;
    if (tid && ge_draw_stage_picture(tid, nullptr, 0, 0)) {   // a stage model that takes shape from its picture
        if (!pack_px.empty()) ge_draw_stage_picture(tid, pack_px.data(), pack_w, pack_h); else if (!rgba.empty()) ge_draw_stage_picture(tid, rgba.data(), width, height);
    }
    if (tid && !relief_rules().empty()) { if (!pack_px.empty()) relief_make(tid, pack_px.data(), pack_w, pack_h); else if (!rgba.empty()) relief_make(tid, rgba.data(), width, height); bind_tex2d(0); bind_tex2d(entry.gl_tex); }
    entry.replaced = pack_px_used;
    entry.pack_id = tid;
    // A pack image still loading stays pending even when the editor drew this provisional copy from the game's pixels
    // (it used to count as replaced, so the HD sheet of a button-prompt texture was never looked up again).
    entry.pending_id = replaced ? 0 : pending_id;
    entry.editable = edit_match != PSP_TEXEDIT_NO;   // (from the key, also when nothing was drawn: a change of style must find it)
    entry.halves = 0; entry.halves_read = false;
    if (PspTexHalf parts[PSP_TEX_HALVES_MAX]; edit_match == PSP_TEXEDIT_DRAW)
        if (const int n = psp_texpack_halves_take(parts, entry.halves_read); n > 0) {   // (also when nothing was drawn: the picture waits for them)
            auto h = known_halves();
            if (h == g_halves.end()) h = g_halves.insert(h, {edit_key, {}});
            std::copy(parts, parts + n, h->second.part);
            h->second.n = n;
            entry.halves = uint8_t(h - g_halves.begin() + 1);
        }
    g_bound_pack_id = tid;
    note_addr_id(static_cast<uint32_t>(masked_addr), tid);
    entry.avg_rgba = rgba.empty() ? 0xFF808080u : average_rgba(rgba.data(), (long)width * height);
    g_bound_avg = entry.avg_rgba;
    entry.refl_gen = 0;
    g_bound_refl = entry_refl(entry);

    // Store entry
    entry.psp_addr = psp_addr;
    entry.content_hash = content_hash;
    entry.clut_hash = key.clut_hash;
    entry.clut_format = key.clut_format;
    entry.size_reg = key.size_reg;
    entry.bufw = key.bufw;
    entry.swizzle = key.swizzle;
    entry.wrap = 0xFFFFFFFFu;
    entry.filter = 0xFFFFFFFFu;
    entry.width = pack_px_used ? pack_w : width;
    entry.height = pack_px_used ? pack_h : height;
    entry.format = fmt;
    entry.last_frame = frame_num;
    entry.valid = true;
    entry.digest = key_digest(key);
    if (g_ge_tex_halves || entry.halves) note_halves(entry);
    if (g_tex_bytes > cache_limit() && frame_num > kFreshLists) shrink_cache(cache_limit(), frame_num - kFreshLists, 4);

    apply_tex_params(entry, state);
    return entry.gl_tex;
}

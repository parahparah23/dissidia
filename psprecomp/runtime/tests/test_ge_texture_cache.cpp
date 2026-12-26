// The game's texture cache (src/psp_ge_texture.cpp) over a stand-in for OpenGL. Random scenes of textures are drawn, rewritten in guest memory,
// replaced by a pack, filtered anisotropically, evicted and trimmed; every draw must sample the picture that belongs to it, with mip levels exactly
// where they were made. Also checked: the byte count, the byte limit, ge_texture_trim, and that a texture in use is not uploaded again.
// `test_ge_texture_cache log` prints what every draw samples, to compare two versions of the cache.
#include "psp_ge_texture.h"
#include "psp_mem_report.h"
#include "psp_memory.h"
#include "psp_tex_halves.h"
#include "psp_tex_pack.h"
#include "psp_refl_table.h"
#include "hle/psp_hle_font.h"
#include "hle/psp_hle_mpeg.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { if (g_fail++ < 20) { std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } } while (0)

static uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0xFF51AFD7ED558CCDull; return h ^ (h >> 32); }
static uint64_t hash_bytes(const void* d, size_t n) {
    uint64_t h = n, v; const uint8_t* p = (const uint8_t*)d;
    for (; n >= 8; p += 8, n -= 8) { std::memcpy(&v, p, 8); h = mix(h, v); }
    for (; n; p++, n--) h = mix(h, *p);
    return h;
}

// ---- OpenGL, as far as the cache uses it ----
#ifndef APIENTRY
#define APIENTRY GLAD_API_PTR
#endif
struct FTex {
    int w = 0, h = 0, levels = 0, valid = 0;   // levels: how many there is room for; valid: how many have a picture
    uint64_t content = 0;
    bool astc = false;
    GLint min = GL_NEAREST_MIPMAP_LINEAR, mag = GL_LINEAR, ws = GL_REPEAT, wt = GL_REPEAT, max_level = 1000;
    float aniso = 1.f;
    size_t bytes = 0;
};
static std::map<GLuint, FTex> g_tex;
static GLuint g_next = 1, g_bound = 0;
static int g_uploads = 0, g_deletes = 0;
static uint64_t g_made_bytes = 0;
static int mips(int w, int h) { int n = 1; while ((w | h) > 1) { w = std::max(1, w >> 1); h = std::max(1, h >> 1); n++; } return n; }
static size_t chain_bytes(int w, int h, int levels) { size_t n = 0; for (int i = 0; i < levels; i++) { n += (size_t)w * h * 4; w = std::max(1, w >> 1); h = std::max(1, h >> 1); } return n; }
static void APIENTRY f_gen(GLsizei n, GLuint* t) { for (GLsizei i = 0; i < n; i++) { t[i] = g_next++; g_tex[t[i]] = FTex{}; } }
static void APIENTRY f_del(GLsizei n, const GLuint* t) { for (GLsizei i = 0; i < n; i++) { if (g_bound == t[i]) g_bound = 0; g_deletes += (int)g_tex.erase(t[i]); } }
static void APIENTRY f_bind(GLenum, GLuint t) { g_bound = t; CHECK(!t || g_tex.count(t), "a deleted texture is bound"); }
static void APIENTRY f_parami(GLenum, GLenum p, GLint v) {
    auto it = g_tex.find(g_bound); if (it == g_tex.end()) return;
    FTex& t = it->second;
    if (p == GL_TEXTURE_MIN_FILTER) t.min = v; else if (p == GL_TEXTURE_MAG_FILTER) t.mag = v; else if (p == GL_TEXTURE_WRAP_S) t.ws = v;
    else if (p == GL_TEXTURE_WRAP_T) t.wt = v; else if (p == GL_TEXTURE_MAX_LEVEL) t.max_level = v;
}
static void APIENTRY f_paramf(GLenum e, GLenum p, GLfloat v) { if (p == 0x84FE) { auto it = g_tex.find(g_bound); if (it != g_tex.end()) it->second.aniso = v; } else f_parami(e, p, (GLint)v); }
static void image(int level, int w, int h, uint64_t content, bool astc) {
    auto it = g_tex.find(g_bound);
    CHECK(it != g_tex.end(), "an upload without a texture"); if (it == g_tex.end()) return;
    FTex& t = it->second;
    if (level == 0) {
#ifdef OLD_LAYER   // room for the whole chain, always (a build with the cache as it was, for `log`)
        t.levels = mips(w, h);
#else              // the Vulkan layer (vkgl_core.cpp level_count)
        t.levels = 1 + std::max(0, std::min(mips(w, h) - 1, t.max_level));
#endif
        t.w = w; t.h = h; t.content = content; t.astc = astc; t.valid = 1; t.bytes = chain_bytes(w, h, t.levels) / (astc ? 4 : 1);
        g_uploads++; g_made_bytes += t.bytes;
    } else { CHECK(level < t.levels && level == t.valid, "level %d of a texture with room for %d", level, t.levels); t.valid = level + 1; t.content = mix(t.content, content); }
}
static void APIENTRY f_image(GLenum, GLint level, GLint, GLsizei w, GLsizei h, GLint, GLenum, GLenum, const void* d) { image(level, w, h, d ? hash_bytes(d, (size_t)w * h * 4) : 0, false); }
static void APIENTRY f_cimage(GLenum, GLint level, GLenum, GLsizei w, GLsizei h, GLint, GLsizei n, const void* d) { image(level, w, h, hash_bytes(d, (size_t)n), true); }
static void APIENTRY f_sub(GLenum, GLint, GLint, GLint, GLsizei w, GLsizei h, GLenum, GLenum, const void* d) { auto it = g_tex.find(g_bound); if (it != g_tex.end()) it->second.content = hash_bytes(d, (size_t)w * h * 4); }
static void APIENTRY f_mips(GLenum) { auto it = g_tex.find(g_bound); if (it != g_tex.end()) { CHECK(it->second.levels > 1 || (it->second.w == 1 && it->second.h == 1), "mip levels wanted, no room for them"); it->second.valid = it->second.levels; } }
static void APIENTRY f_geti(GLenum, GLint* v) { *v = 4; }
static void APIENTRY f_getf(GLenum, GLfloat* v) { *v = 16.f; }
static void APIENTRY f_store(GLenum, GLint) {}
static GLenum APIENTRY f_err() { return GL_NO_ERROR; }
static const GLubyte* APIENTRY f_str(GLenum) { return (const GLubyte*)"OpenGL ES 3.2 stand-in"; }   // (ASTC blocks are taken)

// ---- the other modules ----
static GeState g_state;
const GeState& ge_get_state() { return g_state; }
bool ge_draw_prefilter(GLuint, float*) { return false; }
void psp_ge_note_tex_range(uint32_t, uint32_t) {}
int psp_font_hd_scale() { return 1; }
bool psp_font_hd_strip(const uint8_t*, size_t, int, int, int, std::vector<uint8_t>&, int&, int&) { return false; }
bool psp_fx_want_ids() { return false; }
static uint32_t g_movie_addr = 0, g_movie_serial = 0;
bool psp_mpeg_frame_info(uint32_t addr, int, uint32_t* serial, int* rows) { if (!g_movie_addr || addr != g_movie_addr) return false; *serial = g_movie_serial; *rows = 272; return true; }
uint8_t psp_refl_encode(const PspReflMaterial&) { return 0; }
uint32_t psp_refl_generation() { return 1; }
PspReflMaterial psp_refl_lookup(uint64_t) { return PspReflMaterial{}; }
bool psp_refl_table_active() { return false; }
static bool g_pack = false;
static std::map<uint64_t, bool> g_ready;                 // replacements still "decoding": id -> done
static uint64_t g_pending = 0;
static unsigned g_epoch = 0;
static std::vector<uint64_t> g_changed;
static uint32_t g_pack_version = 0;                      // files on disk were changed that often
bool psp_texpack_active() { return g_pack; }
PspTexEditFn psp_texpack_editor() { return nullptr; }
PspTexEditKeyedFn psp_texpack_editor_keyed() { return nullptr; }
PspTexEditMatchFn psp_texpack_editor_match() { return nullptr; }
unsigned psp_texpack_editor_epoch() { return g_epoch; }
unsigned psp_texpack_restyle_epoch() { return 0; }
void psp_texpack_flush() {}
bool psp_texpack_is_watched(uint64_t) { return false; }
bool psp_texpack_watching() { return false; }
void psp_texpack_watch_store(uint64_t, const uint8_t*, int, int) {}
void psp_texpack_note(uint64_t, const PspTexMeta&, const uint8_t*) {}
bool psp_texpack_ppsspp_active() { return false; }
std::string psp_texpack_ppsspp_key(const PspPpssppTex&) { return std::string(); }
bool psp_texpack_ppsspp_lookup(const PspPpssppTex&, std::vector<uint8_t>&, int&, int&) { return false; }
int psp_texpack_replace_filter() { return 0; }
void psp_texpack_set_async(bool) {}
void psp_texpack_set_edit_base(uint32_t, PspTexEditBaseFn) {}
uint32_t psp_texpack_xxh32(const uint8_t* p, size_t n, uint32_t seed) { return (uint32_t)mix(hash_bytes(p, n), seed); }
void psp_texpack_halves_begin(bool) {}
int psp_texpack_halves_take(PspTexHalf*, bool& drawn) { drawn = false; return 0; }
void psp_texpack_set_gpu_astc(bool) {}
bool psp_texpack_upscale(uint64_t, const uint8_t*, int, int, std::vector<uint8_t>&, int&, int&) { return false; }
bool psp_png_encode_rgba(const char*, const uint8_t*, int, int) { return false; }
bool psp_texpack_take_changed_ids(std::vector<uint64_t>& out) { if (g_changed.empty()) return false; out.swap(g_changed); g_changed.clear(); return true; }
uint64_t psp_texpack_take_pending() { const uint64_t p = g_pending; g_pending = 0; return p; }
bool psp_texpack_pending_ready(uint64_t id) { auto it = g_ready.find(id); return it == g_ready.end() || it->second; }
uint64_t psp_texpack_make_id(const uint8_t* raw, size_t n, int fmt, int w, int h, int bits, const uint8_t* clut) {
    uint64_t id = mix(mix(mix(hash_bytes(raw, n), (uint64_t)fmt), (uint64_t)w), (uint64_t)h);
    return bits ? mix(id, hash_bytes(clut, bits == 4 ? 64 : 1024)) : id;
}
// The pack has a picture for two of three textures: 2x, 4x (both as pixels) or 3x as ASTC blocks with or without mip levels.
static int pack_kind(uint64_t id) { return (int)(id % 3 == 0 ? 0 : 1 + (id >> 8) % 4); }
bool psp_texpack_has(uint64_t id) { return g_pack && pack_kind(id) != 0; }
static std::vector<uint8_t> pack_picture(uint64_t id, int w, int h) {
    std::vector<uint8_t> v((size_t)w * h * 4);
    uint64_t x = mix(id, g_pack_version);
    for (size_t i = 0; i + 8 <= v.size(); i += 8) { x = x * 6364136223846793005ull + 1442695040888963407ull; std::memcpy(&v[i], &x, 8); }
    return v;
}
static size_t block_bytes(int w, int h) { return (size_t)((w + 5) / 6) * ((h + 5) / 6) * 16; }
bool psp_texpack_load_replacement_ex(uint64_t id, const PspTexWant& want, PspTexReplacement& out) {
    out.rgba.clear(); out.astc.clear();
    const int k = pack_kind(id);
    if (!k) return false;
    auto it = g_ready.find(id);
    if (it == g_ready.end()) { g_ready[id] = false; g_pending = id; return false; }   // first time: a worker decodes it
    if (!it->second) { g_pending = id; return false; }
    const int f = k == 1 ? 2 : k == 2 ? 4 : 3;
    out.w = want.orig_w * f; out.h = want.orig_h * f;
    const bool levels = k == 4;
    if (k >= 3 && want.blocks_ok && (levels || (!want.mips_always && f <= 2))) {
        out.astc = pack_picture(id, 8, 8); out.astc.resize(64);
        const int head[3] = {out.w, out.h, levels ? 4 : 1};
        std::memcpy(out.astc.data(), head, sizeof head);
        out.astc.resize(64 + block_bytes(out.w, out.h) * 2);
        return true;
    }
    out.rgba = pack_picture(id, out.w, out.h);
    return true;
}
bool psp_astc_is(const uint8_t*, size_t) { return true; }
unsigned psp_astc_gl_format(int bx, int by) { return bx == 6 && by == 6 ? 0x93B4u : 0x93B0u; }
bool psp_astc_levels(const uint8_t* d, size_t n, PspAstcLevels& o, std::string*) {
    o = PspAstcLevels{};
    int head[3]; std::memcpy(head, d, sizeof head);
    o.bx = o.by = 6; o.w = head[0]; o.h = head[1]; o.levels = head[2];
    size_t p = 64; int w = o.w, h = o.h;
    for (int i = 0; i < o.levels; i++) { o.data[i] = d + p; o.size[i] = block_bytes(w, h); p += o.size[i]; w = std::max(1, w >> 1); h = std::max(1, h >> 1); }
    CHECK(p <= n, "stand-in ASTC file too short");
    return true;
}
bool psp_astc_decode_rgba(const uint8_t*, size_t, std::vector<uint8_t>&, int&, int&, std::string*) { return false; }

// ---- the scene ----
struct Guest { uint32_t addr = 0; int lw = 0, lh = 0, fmt = 0; bool swizzle = false; uint32_t clut = 0; uint32_t last_list = 0; bool drawn = false; int bytes = 0; uint32_t rewritten = 0; };
static std::vector<uint8_t> g_mem;
static std::mt19937_64 g_rng(12345);
static uint32_t rnd(uint32_t n) { return (uint32_t)(g_rng() % n); }
static void fill(uint32_t addr, size_t n) { uint8_t* p = g_mem.data() + psp_off(addr); for (size_t i = 0; i + 8 <= n; i += 8) { const uint64_t v = g_rng(); std::memcpy(p + i, &v, 8); } }

int main(int argc, char** argv) {
    const bool log = argc > 1 && !std::strcmp(argv[1], "log");
#ifdef _WIN32
    _putenv_s("PSPRECOMP_TEX_CACHE_MB", "8");
#else
    setenv("PSPRECOMP_TEX_CACHE_MB", "8", 1);
#endif
    constexpr size_t kLimit = size_t(8) << 20;
    (void)kLimit;
    glad_glGenTextures = f_gen; glad_glDeleteTextures = f_del; glad_glBindTexture = f_bind; glad_glTexParameteri = f_parami; glad_glTexParameterf = f_paramf;
    glad_glTexImage2D = f_image; glad_glTexSubImage2D = f_sub; glad_glCompressedTexImage2D = f_cimage; glad_glGenerateMipmap = f_mips; glad_glGetIntegerv = f_geti; glad_glGetFloatv = f_getf;
    glad_glPixelStorei = f_store; glad_glGetError = f_err; glad_glGetString = f_str;
    g_mem.assign(64u << 20, 0);
    g_state.reset();
    ge_texture_init();
    std::atomic<int64_t>& counted = psp_mem::owner("game textures");

    std::vector<Guest> tex;
    uint32_t at = 0x08100000u;
    for (int i = 0; i < 420; i++) {
        Guest t;
        static const int fm[6] = {GE_TFMT_5650, GE_TFMT_5551, GE_TFMT_4444, GE_TFMT_8888, GE_TFMT_CLUT4, GE_TFMT_CLUT8};
        t.fmt = fm[rnd(6)]; t.lw = 3 + (int)rnd(6); t.lh = 3 + (int)rnd(6); t.swizzle = rnd(2) != 0;
        const int bpp = t.fmt == GE_TFMT_8888 ? 32 : t.fmt == GE_TFMT_CLUT4 ? 4 : t.fmt == GE_TFMT_CLUT8 ? 8 : 16;
        t.bytes = std::max(64, (1 << t.lw) * (1 << t.lh) * bpp / 8);
        t.addr = at; at += (uint32_t)t.bytes + 64;
        t.clut = at; at += 1024 + 64;
        fill(t.addr, (size_t)t.bytes); fill(t.clut, 1024);
        tex.push_back(t);
    }
    const uint32_t movie = (at + 4095) & ~4095u;
    CHECK(psp_off(movie) + 512 * 512 * 4 < g_mem.size(), "the textures do not fit");

    int scene0 = 0, scene_n = 60, aniso = 1;
    uint32_t draws = 0, again = 0, list = 1, epoch_list = 0;
    size_t most = 0;
    for (int step = 0; step < 6000; step++, list++) {
        ge_texture_invalidate_hash_memo();
        for (auto& r : g_ready) if (!r.second && rnd(4) == 0) r.second = true;   // the workers finish
        const uint32_t ev = rnd(400);
        if (ev == 0) { aniso = aniso == 1 ? 8 : 1; ge_texture_set_aniso(aniso); epoch_list = list; }
        if (ev == 1 || ev == 8) { g_pack = !g_pack; g_epoch++; epoch_list = list; }
        if (ev == 2) { g_epoch++; epoch_list = list; }
        if (ev == 3 && g_pack) { g_pack_version++; for (auto& r : g_ready) if (r.second) g_changed.push_back(r.first); epoch_list = list; }
        if (ev >= 4 && ev < 8) {   // another scene; as the game module does it, what the last one left goes on every second change
            scene0 = (int)rnd((uint32_t)tex.size() - 100); scene_n = 20 + (int)rnd(80);
#ifndef OLD_LAYER
            if (ev & 1) { ge_texture_trim(10, size_t(2) << 20); epoch_list = list; }
#endif
        }
        if (rnd(3) == 0) { Guest& t = tex[(size_t)(scene0 + (int)rnd((uint32_t)scene_n))]; fill(t.addr, (size_t)std::min(t.bytes, 64)); t.rewritten = list; }   // the game rewrites a part
        for (int d = 0, n = 5 + (int)rnd(30); d < n; d++) {
            const size_t ti = (size_t)(scene0 + (int)rnd((uint32_t)scene_n));
            Guest& t = tex[ti];
            const bool mv = rnd(200) == 0;
            g_movie_addr = 0;
            g_state.texture_enable = rnd(50) != 0;
            g_state.tex_size[0] = (uint32_t)(t.lw | t.lh << 8); g_state.tex_bufw[0] = (uint32_t)(1 << t.lw) | (t.addr >> 24) << 16; g_state.tex_addr[0] = t.addr & 0xFFFFFFu;
            g_state.tex_format = (uint32_t)t.fmt; g_state.tex_mode = t.swizzle ? 1u : 0u;
            g_state.clut_addr = t.clut & 0xFFFFFFu; g_state.clut_addr_upper = (t.clut >> 24) << 16; g_state.clut_format = 3u | 0xFFu << 8; g_state.clut_load_blocks = 32;
            g_state.tex_filter = rnd(8) | rnd(2) << 8; g_state.tex_wrap = rnd(2) | rnd(2) << 8;
            if (mv) {
                g_state.tex_size[0] = 9 | 9 << 8; g_state.tex_bufw[0] = 512u | (movie >> 24) << 16; g_state.tex_addr[0] = movie & 0xFFFFFFu; g_state.tex_format = GE_TFMT_8888; g_state.tex_mode = 0;
                g_movie_addr = psp_off(movie);
                if (rnd(2)) { fill(movie, 4096); g_movie_serial++; }
            }
            const int up0 = g_uploads;
            const GLuint got = ge_texture_bind(g_mem.data(), list);
            draws++;
            CHECK(got == g_bound, "the texture returned is not the one bound");
            if (!g_state.texture_enable) { CHECK(got == 0, "untextured draw got a texture"); if (log) std::printf("0\n"); continue; }
            auto it = g_tex.find(got);
            CHECK(it != g_tex.end(), "the draw's texture does not exist"); if (it == g_tex.end()) continue;
            const FTex& f = it->second;
            const bool mip_filter = f.min != GL_NEAREST && f.min != GL_LINEAR;
            const int lod = mip_filter ? std::max(0, std::min(f.max_level, f.valid - 1)) : 0;   // as the Vulkan layer's sampler (vk_sampler)
            if (log) {
                std::printf("%016llx %dx%d a%d %x %x %x %x %.0f lod%d | %08x %08x %016llx\n", (unsigned long long)f.content, f.w, f.h, (int)f.astc, f.min, f.mag, f.ws, f.wt, f.aniso, lod,
                            ge_texture_bound_avg_color(), ge_texture_bound_hash(), (unsigned long long)ge_texture_bound_pack_id());
                continue;
            }
            // the picture that belongs to this draw
            if (mv) CHECK(f.w == 512 && f.h == 512 && f.levels == 1 && f.content == hash_bytes(g_mem.data() + psp_off(movie), 512 * 272 * 4), "movie picture");
            else if (f.w == 1 << t.lw && f.h == 1 << t.lh) {
                if (t.fmt == GE_TFMT_8888 && !t.swizzle) CHECK(f.content == hash_bytes(g_mem.data() + psp_off(t.addr), (size_t)t.bytes), "not the picture in guest memory");
            } else {
                const uint64_t id = ge_texture_bound_pack_id();
                CHECK(g_pack && pack_kind(id) != 0, "replaced without a pack");
                if (!f.astc) CHECK(f.content == [&] { const auto v = pack_picture(id, f.w, f.h); return hash_bytes(v.data(), v.size()); }(), "not the pack's picture");
            }
            if (mip_filter) CHECK(f.valid > 1 || f.max_level == 0, "a mip filter on a texture without levels");
            CHECK(f.levels == 1 || f.valid == f.levels, "room for %d levels, %d filled", f.levels, f.valid);
            if (aniso > 1 && !mv && (g_state.tex_filter & 1) && f.w > 4 && f.h > 4) CHECK(lod > 0 && f.aniso == 8.f, "anisotropic filtering without mip levels");
            // drawn a moment ago, the same picture, nothing reloaded: it must still be there
            if (!mv && !g_pack && t.drawn && t.last_list + 120 > list && t.last_list > epoch_list && t.rewritten <= t.last_list && scene_n < 120) { again++; if (g_uploads != up0) CHECK(false, "a texture in use was uploaded again (list %u, last drawn in %u)", list, t.last_list); }
            if (!mv) { t.drawn = true; t.last_list = list; }
            if (g_uploads != up0 || d == 0) {
                size_t real = 0, listed = 0;
                for (auto& kv : g_tex) { real += kv.second.bytes; listed += kv.second.astc ? 0 : kv.second.levels > 1 ? (size_t)kv.second.w * kv.second.h * 16 / 3 : (size_t)kv.second.w * kv.second.h * 4; }
                (void)real;
                size_t blocks = 0; for (auto& kv : g_tex) if (kv.second.astc) blocks += 64 + block_bytes(kv.second.w, kv.second.h) * 2;
                CHECK((size_t)counted.load() == listed + blocks, "counted %lld bytes, there are %zu", (long long)counted.load(), listed + blocks);
                most = std::max(most, listed + blocks);
            }
        }
    }
    std::printf("%u draws, %d uploads (%.1f MB), %d deletes, most at a time %.1f MB, %zu left\n", draws, g_uploads, g_made_bytes / 1048576.0, g_deletes, most / 1048576.0, g_tex.size());
    if (log) return 0;
    CHECK(again > 1000, "too few repeated draws were looked at (%u)", again);
    CHECK(most > kLimit, "the limit was never reached");

#ifndef OLD_LAYER
    // The limit: pictures of 1 MB, one per list. Those drawn in the last 600 lists stay however much that is, the others go down to the limit.
    ge_texture_set_aniso(1); g_pack = false; g_epoch++;
    auto draw = [&](uint32_t addr, int lw, int lh) {
        g_state.texture_enable = true; g_state.tex_size[0] = (uint32_t)(lw | lh << 8); g_state.tex_bufw[0] = (uint32_t)(1 << lw) | (addr >> 24) << 16; g_state.tex_addr[0] = addr & 0xFFFFFFu;
        g_state.tex_format = GE_TFMT_8888; g_state.tex_mode = 0; g_movie_addr = 0;
        const int up0 = g_uploads;
        ge_texture_bind(g_mem.data(), list);
        return g_uploads != up0;
    };
    const uint32_t base = 0x08100000u;
    for (int i = 0; i < 20; i++, list++) draw(base + (uint32_t)i * 4096, 9, 9);   // 20 MB, all fresh
    CHECK(counted.load() >= int64_t(20) << 20, "fresh pictures were dropped by the limit: %lld bytes", (long long)counted.load());
    for (int i = 0; i < 20; i++) CHECK(!draw(base + (uint32_t)i * 4096, 9, 9), "a fresh picture was uploaded again");
    list += 700;
    for (int i = 0; i < 6; i++, list++) draw(base + (uint32_t)(100 + i) * 4096, 9, 9);
    CHECK(counted.load() <= (int64_t)kLimit, "above the limit: %lld bytes", (long long)counted.load());
    CHECK(!draw(base + 105 * 4096, 9, 9) && !draw(base + 100 * 4096, 9, 9), "a new picture was dropped");
    // A trim: the last scene goes down to 4 MB, 16 per list at most; what the loading screen draws stays.
    list += 20;
    const int64_t before = counted.load();
    ge_texture_trim(10, size_t(4) << 20);
    CHECK(counted.load() == before, "the trim ran outside the render thread's draw");
    for (int i = 0; i < 4; i++, list++) draw(base + 105 * 4096, 9, 9);
    CHECK(counted.load() <= (int64_t(4) << 20) && counted.load() >= (int64_t(1) << 20), "after the trim: %lld bytes", (long long)counted.load());
    CHECK(!draw(base + 105 * 4096, 9, 9), "the trim dropped a picture on the screen");
    // Nothing to do: the trim ends, and later textures are safe from it.
    ge_texture_trim(10, size_t(0));
    for (int i = 0; i < 30; i++, list++) { draw(base + 105 * 4096, 9, 9); draw(base + (uint32_t)(200 + i) * 4096, 8, 8); }
    CHECK(!draw(base + 200 * 4096, 8, 8), "a trim that had ended dropped a picture");
    ge_texture_shutdown();
    CHECK(counted.load() == 0 && g_tex.empty(), "left after the end: %lld bytes, %zu textures", (long long)counted.load(), g_tex.size());
#endif
    if (g_fail) { std::printf("%d check(s) failed\n", g_fail); return 1; }
    std::printf("all texture cache checks passed (%u repeated draws without an upload)\n", again);
    return 0;
}

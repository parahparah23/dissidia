// games/dissidia/runtime/hooks_models.cpp — raise the battle model staging budget (PSPRECOMP_MODEL_BUDGET).
//
// The game loads every model file (p_*.gmo/.objx, the _a/_w animation files, ...) into a temporary
// "staging" block, builds the real model data from it and frees it. Findings (docs/roster.md, "Model size budget"):
//   * overlay_battle FUN_08B45310 registers the model slots (ids 0x54E, 0x134, 0x408, 0x548) with
//     FUN_0884417C(mgr, id, heap, size, 0), size = 0x264000 (lui 0x26 / addiu 0x4000);
//     FUN_08843014 allocates `size` bytes from that heap (top-down, align 0x40), reads the file there
//     (sceIoRead with the index size) and frees it again.
//   * the heap is the "FILE" heap: a 0x275800 block (staging + 0x11800) taken from the main BSS heap
//     (12.9 MB, nearly full) by FUN_0888204C and turned into a heap by FUN_0885C40C.
// A file larger than the 0x264000 staging block (2,506,752 B; the largest retail character GMO is
// 2,280,840 B) makes the allocation fail (null buffer) or, for a slightly smaller file, overrun the heap.
//
// Fix without touching the recompiled code, when the budget is raised: the 0x275800 allocation (FUN_0888204C) is served
// from the host heap with size 0x275800 + (budget - 0x264000) + slack, FUN_0885C40C gets the real size, FUN_0884417C
// swaps the 0x264000 slot size for the budget, and the block free (FUN_0888208C) keeps the host block for the next
// battle.
//
// The same budget raise also needs a bigger MODEL POOL:
//   * FUN_0888204C(0x780000) = 7,864,320 B is the heap that holds the built data of every fighter in the
//     battle (heap object 0x08C15F80, `used` at heap+8). It is sized for retail models; a replacement model
//     whose GMO is much bigger than retail (Noctis: 3.7 MB vs 2.1 MB) fills it as soon as the opponent has a
//     large model too (Vaan; Lightning fits), FUN_0885C6CC then returns null for the remaining allocations
//     (`[MODELS] heap ... FAILED`), the fighters' model objects are never built and nothing is drawn (no
//     skinned PRIMs, no GE_XFER into RAM); the Hellfire summon then shows Ifrit's model in place of both.
//   * It is NOT an overlap with the effect allocator (sceKernelAllocMemoryBlock "EFFECT_ALLOCATOR",
//     0x0A010000-0x0A3ED000): a canary-filled 4 MB gap between the effect block and the model heap stayed
//     untouched and the bug was unchanged; retail never writes behind the block either.
// With a raised budget the pool request is served from the host heap with kPoolExtra more bytes.
//
// Host heap layout (game.toml [runtime]): region 1 0x0A000000-0x0B800000 (24 MiB), region 2
// 0x0B810000-<host_heap2_end>. The pool and model file heap are reserved together at game start; a budget that does not
// fit is lowered 1 MiB at a time (never below retail).
//
// All blocks come from one bump allocator, so none overlap; psp_kmem_log_layout() prints them ([MEM] lines).
#include "psp_memory.h"
#include "guest_plain.h"
#include "psp_env_hot.h"
#include "psp_game_module.h"
#include "hle/psp_hle.h"
#include "recomp.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#if !defined(__ANDROID__)
#if !defined(__ANDROID__) && !defined(_WIN32)
#include <execinfo.h>
#endif
#endif
#include <cstring>
#include <cstdlib>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <array>
#include <map>
#include <string>
#include <vector>
int psp_dispatch_get_recent_funcs(uint32_t* out, int max);   // psp_dispatch.cpp: the newest functions entered
int dissidia_tagteam_loading_char();   // tagteam.cpp: the character load_character is loading now (0 = none)

std::string dissidia_mods_dir();
void psp_dump_func_ring(const char*);
FuncPtr dissidia_xmod_changed_code(uint32_t vaddr);   // xdelta_mods.cpp: runs code a mod added
extern bool dissidia_roster_enabled();   // roster.cpp
extern uint32_t dissidia_menu_heap_block(int which);   // roster.cpp: 0 Customization, 1 Story Player Select
extern uint32_t dissidia_menu_heap_size();
const std::string& dissidia_nt_merged_dir();   // hooks_io.cpp: NT models with another mod's animations, "" = none
std::vector<std::string> dissidia_mod_roots();   // hooks_io.cpp: installed mod folders that are on
uint32_t dissidia_model_budget_request(uint32_t bytes);
uint32_t dissidia_net_packs_biggest_obj();   // net_packs.cpp

void dissidia_tagteam_presweep(uint8_t* rdram, recomp_context* ctx);   // tagteam.cpp
void dissidia_tagteam_after_free(uint8_t* rdram, recomp_context* ctx, uint32_t heap, uint32_t ptr);   // tagteam.cpp
uint32_t dissidia_tagteam_soundheap_pending();   // tagteam.cpp: bytes the sound heap will still take from the host heap (0 once taken / retail)
void dissidia_rb_heap_block(uint32_t addr, uint32_t size);   // rollback.cpp: a fresh heap block's pages are scanned every pass
bool dissidia_rb_resim_active();   // rollback.cpp
extern bool g_rb_tex_event;         // rollback.cpp
void dissidia_rb_line_desc(uint32_t addr, char* buf, size_t n);   // rollback.cpp (diagnostic)
namespace {

constexpr uint32_t kRetailStaging = 0x264000u;
constexpr uint32_t kRetailFile = 0x275800u;  // the "FILE" heap holding the staging block: 0x264000 + 0x11800
// Story mode's battle load asks FUN_0888204C for a FILE heap of 0x270800: the same heap object 0x08C15F80, 0x5000
// smaller. It is served and sized like the Quick Battle one, or a raised budget never reached that load (the file's
// staging read got a null buffer and the loading screen hung).
constexpr uint32_t kStoryFile = 0x270800u;
// Emendatus (an ISO patch) asks for a bigger battle heap and effect pool, and for a bigger model pool through a function of its own
// (EBOOT 0x089CB080). Told by its exact instructions, so no other mod is taken for it.
constexpr uint32_t kEmdFile = 0x3F5800u, kEmdPool = 0xA80000u, kEmdPoolFn = 0x089CB080u, kEmdFx = 0x75D000u;
bool emendatus_code(uint8_t* rdram) {
    return static_cast<uint32_t>(MEM_W(rdram, 0x088667F4u)) == 0x0E272C20u && static_cast<uint32_t>(MEM_W(rdram, 0x0886671Cu)) == 0x3C0500A8u
        && static_cast<uint32_t>(MEM_W(rdram, 0x088907D0u)) == 0x3C04003Fu;
}
bool g_emd = false;        // its pool request came
bool g_emd_req = false;    // alloc_hook runs for that request
bool is_file_req(uint32_t n) { return n == kRetailFile || n == kStoryFile || (g_emd && n == kEmdFile); }
constexpr uint32_t kMaxStaging = 0x1300000u;   // ceiling: 19 MiB (Gabranth's NT body is 18.6 MiB). hooks_io.cpp leaves bigger files out; every MiB more comes off the effect pool behind the file heap
constexpr uint32_t kRetailMaxGmo = 2280840u;   // largest retail character GMO (p_thr200_1p.gmo)
constexpr uint32_t kLaterReserve = 4050944u + 0x100000u;   // still to come from the host heap after the pool request: the EFFECT_ALLOCATOR block (4,050,944 B, seen in the boot log) + 1 MiB margin
constexpr uint32_t kPoolValidatedStaging = 0x440000u;   // the pool extra below is sized for models up to ~4.25 MB; larger files add their growth 1:1
constexpr uint32_t kWmSlack = 0x20000u;       // headroom for the heap bookkeeping and the objects that share the heap
constexpr uint32_t kRetailPool = 0x780000u;   // battle model pool (FUN_0888204C request), see the header comment
constexpr uint32_t kFxRetail = 0x3DD000u;     // EFFECT_ALLOCATOR block (see "Effect pool" below)
constexpr uint32_t kFxMinExtension = 0x300000u, kFxMargin = 0x40000u;
constexpr uint32_t kObjdataTagSize = 0x41000u + 0x80000u;   // the tag team OBJDATA heap (region 2, allocated after the effect pool: hh_bridge leaves room for it)   // the effect pool extension the tag team pool leaves room for at least, and the margin for the small blocks that follow
void reserve_tex_overflow();
void reserve_field_heap();
// extra bytes for the pool when the budget is raised (PSPRECOMP_MODEL_POOL_EXTRA).
uint32_t g_pool_extra = 0x280000u;
bool g_pool_extra_forced = false;             // PSPRECOMP_MODEL_POOL_EXTRA set: no scaling
bool g_reserved = false;                      // pool + file heap reserved together (budget locked)
// One memory layout for every player, with or without model mods (netplay needs both machines to have the same block
// sizes and places, and a mod must work when only one player has it): the staging budget is always kMaxStaging; the
// model file heap (the game's FILE heap: it also holds menu / app objects, which the hooks look for in main RAM) in
// region 1; the tag team load heap at the start of high RAM (tagteam.cpp); the model pool over the rest of high RAM and
// the extra region's GE window A (psp_memory.h, ~101 MB); the menu heap, sound heap, OBJDATA and texture overflow heaps
// in GE window B.
bool layout_fixed() { static const bool on = !ENV_HOT("PSPRECOMP_MODEL_LAYOUT_OLD"); return on; }
// the tag team heaps that fill with every tag-in (OBJDATA, texture overflow) are sized for 6 players x 5 fighters: GE
// window B has the room. The other layouts keep the old sizes.
bool tt_heaps_big() { static const bool on = layout_fixed() && !ENV_HOT("PSPRECOMP_TAGTEAM_NOHIRAM") && !ENV_HOT("PSPRECOMP_TAGTEAM_OBJDATA_OLD"); return on; }
uint32_t g_staging = layout_fixed() ? kMaxStaging : kRetailStaging;
// Blocks outside user RAM that hold game state (pool, file heap, OBJDATA, texture overflow): the rollback netcode tracks them (rollback.cpp).
std::vector<std::pair<uint32_t, uint32_t>> g_rb_track;
uint32_t track(uint32_t a, uint32_t n) { if (a && n && !(a >= 0x08800000u && a + n <= 0x0BE00000u)) g_rb_track.push_back({a, n}); return a; }
// GE window B first (after the fixed layout's pool), then the regions the old layout used
uint32_t alloc_ge_or(uint32_t size, const char* name, uint32_t (*fallback)(uint32_t, const char*)) {
    const uint32_t a = layout_fixed() ? psp_kmem_bump_alloc_xhi(size, name, true) : 0u; return a ? a : fallback(size, name); }
uint32_t g_pool_block = 0, g_pool_size = 0;
// The pieces of the pool in which a block was ever handed out, over all battles (a freed block's words stay). The rest was never written: it is zero,
// and reading it would only make the host commit its pages. With the fixed layout the pool has about 300 MB, a battle uses a few tens.
constexpr uint32_t kPoolPiece = 0x10000u;
std::vector<uint8_t> g_pool_touched;
void pool_touch(uint32_t a, uint32_t n) {
    if (g_pool_touched.empty()) { g_pool_touched.assign(g_pool_size / kPoolPiece + 1u, 0); g_pool_touched[0] = 1; }   // (the heap object is at the start)
    const uint32_t o = a - g_pool_block, from = o > 0x100u ? o - 0x100u : 0u;   // the block's own header is in front of it
    for (uint32_t p = from / kPoolPiece; p <= (o + n + 0x100u) / kPoolPiece && p < g_pool_touched.size(); p++) g_pool_touched[p] = 1;
}
uint32_t g_tt_pool_extra = 0;   // tag team: extra pool bytes (dissidia_model_pool_request_extra)
// High RAM (psp_kmem_bump_alloc_hi, guest 0x0C800000+): the tag team's model pool, OBJDATA heap and texture overflow
// heap live there instead of regions 1/2.
bool hiram_on() { static const bool on = ENV_HOT("PSPRECOMP_TAGTEAM_NOHIRAM") == nullptr; return on; }
uint32_t alloc_hi_or_r2(uint32_t size, const char* name) {
    uint32_t a = hiram_on() ? psp_kmem_bump_alloc_hi(size, name) : 0u;
    if (!a && hiram_on()) a = psp_kmem_bump_alloc_xhi(size, name, true);   // (the fixed layout's pool took high RAM: GE window B)
    return track(a ? a : psp_kmem_bump_alloc_named_r2(size, name), size); }
// The extra region's GE window (psp_kmem_bump_alloc_xhi, guest 0x10100000+, psp_memory.h): a model pool that does not fit the PSP's own address
// range next to everything else goes there (NT bodies of 13-19 MB: Kuja, Gabranth, the Emperor). Only then: the rollback netcode tracks the pool in
// its old place, so retail-sized budgets keep the old layout. PSPRECOMP_XHI_POOL=0: never.
bool xhi_pool_on() { static const bool on = !(ENV_HOT("PSPRECOMP_XHI_POOL") && ENV_HOT("PSPRECOMP_XHI_POOL")[0] == '0'); return on; }
uint32_t g_od_block = 0, g_od_size = 0; bool g_od_done = false;   // tag team: the OBJDATA heap (0x41000, the characters' D_ data) served from the host heap with more room
FuncPtr g_orig_small_alloc = nullptr;
bool g_tt_pool = false;         // g_pool_block is the tag team pool (not tied to the budget reservation)
bool g_pool_in_use = false;
uint32_t g_wm_block = 0, g_wm_size = 0;      // host-heap block, allocated once and reused by every scene
bool g_wm_in_use = false;
// Tag team: the retail 0x275800 "FILE" heap (FUN_0888204C(0x275800); object 0x08C15F80, FIELD::MEMORY) also holds
// fighters' constructor blocks, file records and battle HUD objects, and fills up with 4+ fighters.
//
// It is served from region 1 (below 0x0E000000) with PSPRECOMP_TAGTEAM_FIELDMEM_EXTRA more bytes (default 4 MB; 0 =
// retail).
bool g_tt_field = false;
FuncPtr g_orig_alloc = nullptr, g_orig_register = nullptr, g_orig_free = nullptr, g_orig_heap_init = nullptr;

// FUN_0888204C(size): block from the main BSS heap. The model file heap (always exactly 0x270800) comes
// from the host heap instead when the budget is raised.
const bool g_trace = ENV_HOT("PSPRECOMP_MODELS_TRACE") != nullptr;

// The model pool (FUN_0888204C(0x780000)) is allocated at game start, long before the package index is opened
// (hooks_io.cpp ensure_built raises the staging budget from the override sizes). Scan <mods>/obj/ for the biggest
// replacement file here so the pool can be sized for it.
uint32_t pool_extra_for(uint32_t staging) {
    if (g_pool_extra_forced) return g_pool_extra;
    uint32_t e = g_pool_extra;
    if (staging > kPoolValidatedStaging) e += ((staging - kPoolValidatedStaging) + 0xFFFu) & ~0xFFFu;   // all of the file growth (the 1/4 estimate under-sized it)
    // Both fighters can be the biggest modded character (a mirror match), so size for two.
    return e * 2u;
}
uint32_t wm_total_for(uint32_t staging) { return kRetailFile + (staging - kRetailStaging) + kWmSlack; }
uint32_t rd256(uint32_t v) { return (v + 0xFFu) & ~0xFFu; }

// Reserve the pool and the model file heap together for the current budget, lowering the budget until both fit.
void reserve_blocks() {
    uint32_t s = g_staging;
    bool xpool = false;
    for (;; s -= 0x100000u) {
        const uint32_t sizes[3] = { rd256(kRetailPool + pool_extra_for(s)), rd256(wm_total_for(s)), kLaterReserve };
        if (psp_kmem_plan_fits(sizes, 3)) break;
        if (xhi_pool_on() && psp_kmem_free_region(4) >= sizes[0] && psp_kmem_plan_fits(sizes + 1, 2)) { xpool = true; break; }
        if (s <= kRetailStaging + 0x100000u) { s = kRetailStaging; break; }
    }
    if (s != g_staging)
        std::fprintf(stderr, "[MODELS] host heap too small for a %u B staging budget (%u B free): lowered to %u B\n",
                     g_staging, psp_kmem_free_total(), s);
    g_staging = s;
    if (g_staging == kRetailStaging) { std::fprintf(stderr, "[MODELS] staying at the retail budget\n"); return; }
    g_pool_size = kRetailPool + pool_extra_for(g_staging);
    g_pool_block = track(xpool ? psp_kmem_bump_alloc_xhi(rd256(g_pool_size), "MODEL_POOL", true) : psp_kmem_bump_alloc_named(rd256(g_pool_size), "MODEL_POOL"), rd256(g_pool_size));
    g_wm_size = wm_total_for(g_staging);
    g_wm_block = psp_kmem_bump_alloc_named(rd256(g_wm_size), "MODEL_FILE_HEAP");
    if (g_pool_block == 0 || g_wm_block == 0) {   // cannot happen after a successful plan; stay safe anyway
        std::fprintf(stderr, "[MODELS] reservation failed after a successful fit check: staying at the retail budget\n");
        g_pool_block = g_wm_block = g_pool_size = g_wm_size = 0;
        g_staging = kRetailStaging;
        return;
    }
    g_reserved = true;
    std::fprintf(stderr, "[MODELS] model pool %u B at 0x%08X (retail %u B); model file heap %u B at 0x%08X (retail 0x%X), staging budget %u B\n",
                 g_pool_size, g_pool_block, kRetailPool, g_wm_size, g_wm_block, kRetailFile, g_staging);
    psp_kmem_log_layout("model budget");
}

void prescan_mods_for_budget() {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<std::string> dirs{dissidia_mods_dir()};
    for (const std::string& r : dissidia_mod_roots()) dirs.push_back(r);
    dirs.push_back(dissidia_nt_merged_dir());
    uint64_t biggest = 0;
    for (const std::string& dir : dirs) {   // <mods> and the installed mod folders that are on
        if (dir.empty() || !fs::is_directory(dir, ec)) { ec.clear(); continue; }
        // Only the obj/ folder holds model overrides, so only it is walked.
        for (fs::directory_iterator top(dir, fs::directory_options::skip_permission_denied, ec), tend; !ec && top != tend; top.increment(ec)) {
            std::string name = top->path().filename().generic_string();
            for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (name != "obj" || !top->is_directory(ec)) continue;
            std::error_code ec2;
            for (fs::recursive_directory_iterator it(top->path(), fs::directory_options::skip_permission_denied, ec2), end; !ec2 && it != end; it.increment(ec2)) {
                if (!it->is_regular_file(ec2)) continue;
                biggest = std::max<uint64_t>(biggest, it->file_size(ec2));
            }
        }
        ec.clear();
    }
    // The online packs a peer may send (net_packs.inc) count as well, installed or not: every player of a session needs
    // the same budget (it changes how a mid-battle load is staged).
    if (!ENV_HOT("PSPRECOMP_NETPACK_BUDGET_OLD")) { const uint32_t np = dissidia_net_packs_biggest_obj(); if (np > biggest) { biggest = np; std::fprintf(stderr, "[MODELS] online packs: largest obj/ file %u B (budget the same with or without the pack installed)\n", np); } }
    if (biggest > g_staging) {
        const uint32_t b = dissidia_model_budget_request(static_cast<uint32_t>(std::min<uint64_t>(biggest, 0xFFFFFFFFull)));
        std::fprintf(stderr, "[MODELS] mods prescan: largest obj/ override %llu B, staging budget %u B\n", (unsigned long long)biggest, b);
    }
}

static std::string vheap_bt(const uint8_t* rdram, uint32_t sp);
// The game's volatile-memory heap (FUN_088839F8, block 0x08400000, 4 MB) holds the menu / world map / encounter packs.
// The Customization set in a Story gateway peaks at 4.49 MB; a failed allocation loads into address 0 and gives a white
// screen.
//
// So the heap is made over a 6 MB host block. PSPRECOMP_VHEAP_SIZE=<bytes> sets the size.
uint32_t g_vheap_blk = 0, g_vheap_size = 0;   // the made-over volatile-memory heap's block (0: retail 0x08400000)
void reserve_vheap() {
    static bool done = false;
    if (done) return;
    done = true;
    if (ENV_HOT("PSPRECOMP_VHEAP_OLD")) return;
    const char* e = ENV_HOT("PSPRECOMP_VHEAP_SIZE");
    // a big prescanned model: its menu model (_w) is as big (NT bodies), loaded into this heap for the Quick Battle
    // party screen
    const uint32_t want = g_staging != kRetailStaging ? std::max<uint32_t>(0x600000u, g_staging + 0x380000u) : 0x600000u;
    const uint32_t size = rd256(e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) : want);
    if (size <= 0x400000u) return;
    g_vheap_blk = alloc_ge_or(size, "VOLATILE_HEAP", psp_kmem_bump_alloc_named);
    if (g_vheap_blk) g_vheap_size = size;
    else std::fprintf(stderr, "[MODELS] no room for the %u B volatile-memory heap: retail size\n", size);
}

void alloc_hook(uint8_t* rdram, recomp_context* ctx) {
    if (g_trace && static_cast<uint32_t>(ctx->r[4]) >= 0x100000u) std::fprintf(stderr, "[MODELS] alloc(%u) in_use=%d\n", (uint32_t)ctx->r[4], (int)g_wm_in_use);
    // The fixed layout is made at the game's pool request. A patched game (Emendatus) that allocates its pool itself never
    // makes that request, and its model slots keep their own small heap: the raised budget would not fit there.
    if (layout_fixed() && !g_reserved && g_wm_block == 0 && g_staging != kRetailStaging && is_file_req(static_cast<uint32_t>(ctx->r[4]))) {
        std::fprintf(stderr, "[MODELS] the game's own pool request never came (patched game): retail budget\n");
        g_staging = kRetailStaging;
    }
    if (is_file_req(static_cast<uint32_t>(ctx->r[4])) && (g_staging != kRetailStaging || g_tt_field) && !g_wm_in_use) {
        uint32_t total = wm_total_for(g_staging);
        if (g_wm_block == 0) {   // budget raised after the pool was requested (no prescan hit): reserve the file heap now
            g_wm_block = track(alloc_ge_or(rd256(total), "MODEL_FILE_HEAP", psp_kmem_bump_alloc_named), rd256(total));
            if (g_wm_block == 0 && hiram_on()) g_wm_block = psp_kmem_bump_alloc_hi(rd256(total), "MODEL_FILE_HEAP");   // (room left there when the pool went to the GE window)
            g_wm_size = total;
            if (g_wm_block == 0) {
                std::fprintf(stderr, "[MODELS] cannot reserve %u B for the model file heap: staying at the retail budget\n", total);
                psp_kmem_log_layout("model file heap failed");
                g_staging = kRetailStaging;
            } else {
                std::fprintf(stderr, "[MODELS] model file heap %u B at 0x%08X (retail 0x%X), staging budget %u B\n",
                             total, g_wm_block, kRetailFile, g_staging);
            }
        }
        if (g_wm_block != 0) { g_wm_in_use = true; if (g_trace) std::fprintf(stderr, "[MODELS]   -> host block\n"); ctx->r[2] = static_cast<int32_t>(g_wm_block); return; }
    }
    if (layout_fixed() && static_cast<uint32_t>(ctx->r[4]) == kRetailPool && g_pool_block == 0 && !g_reserved) {
        const uint32_t fixed_pool = (psp_kmem_free_region(3) + psp_kmem_free_region(4)) & ~0xFFFu;
        if ((g_pool_block = track(psp_kmem_bump_alloc_hi_span(fixed_pool, "MODEL_POOL"), fixed_pool))) {
            g_pool_size = fixed_pool;
            g_reserved = true;
            g_tt_pool = g_tt_pool_extra != 0;
            // Emendatus' own code and data fill main RAM: the file heap takes no more there than the pool the mod would have made
            if (g_emd_req) g_staging = std::min(g_staging, kEmdPool - (wm_total_for(kRetailStaging) - kRetailStaging));
            g_wm_size = wm_total_for(g_staging);
            g_wm_block = psp_kmem_bump_alloc_named(rd256(g_wm_size), "MODEL_FILE_HEAP");
            if (!g_wm_block) g_wm_block = track(psp_kmem_bump_alloc_xhi(rd256(g_wm_size), "MODEL_FILE_HEAP", true), rd256(g_wm_size));
            if (!g_wm_block) { std::fprintf(stderr, "[MODELS] no room for the %u B model file heap: retail budget\n", g_wm_size); g_wm_size = 0; g_staging = kRetailStaging; }
            std::fprintf(stderr, "[MODELS] fixed layout: model pool %u B at 0x%08X (retail %u B); model file heap %u B at 0x%08X, staging budget %u B\n",
                         g_pool_size, g_pool_block, kRetailPool, g_wm_size, g_wm_block, g_staging);
            if (g_tt_pool_extra) { reserve_tex_overflow(); reserve_field_heap(); }
            psp_kmem_log_layout("fixed model layout");
        } else {
            std::fprintf(stderr, "[MODELS] high RAM already in use: no fixed model layout\n");
        }
    }
    if (static_cast<uint32_t>(ctx->r[4]) == kRetailPool && !g_pool_in_use && g_tt_pool_extra && g_pool_block == 0 && !g_reserved && hiram_on()) {
        // High RAM (guest 0x0C800000+, psp_memory.h): the tag team pool goes there at full size, leaving region 1 to
        // the effect allocator's extension. PSPRECOMP_TAGTEAM_HIPOOL = pool bytes on top of retail (default 24 MiB).
        const char* hp = ENV_HOT("PSPRECOMP_TAGTEAM_HIPOOL");
        // A big prescanned model (NT bodies: 7-11 MB per file, the assist and menu models as big) needs ~4x its size
        // per fighter pair built; as big as high RAM allows, down to the default
        const uint32_t big = g_staging != kRetailStaging ? 4u * g_staging : 0u;
        uint32_t extra = std::max<uint32_t>({g_tt_pool_extra, hp ? static_cast<uint32_t>(std::strtoul(hp, nullptr, 0)) : 0x1800000u, hp ? 0u : big});
        const uint32_t floor_extra = std::max<uint32_t>(g_tt_pool_extra, hp ? static_cast<uint32_t>(std::strtoul(hp, nullptr, 0)) : 0x1800000u);
        const uint32_t hi_keep = 0xE00000u;   // the high-RAM sound heap (12.2 MB) and OBJDATA heap that follow
        // a big model's pool that high RAM cannot hold next to those and its file heap: the GE window, as big as it has room for
        const uint32_t wm_need = (g_staging != kRetailStaging && g_wm_block == 0) ? rd256(wm_total_for(g_staging)) : 0u;
        const bool xpool = big && xhi_pool_on() && psp_kmem_free_region(3) < rd256(kRetailPool + extra) + hi_keep + wm_need;
        const uint32_t room = xpool ? psp_kmem_free_region(4) : psp_kmem_free_region(3) - std::min(psp_kmem_free_region(3), hi_keep);
        while (extra > floor_extra && room < rd256(kRetailPool + extra)) extra -= 0x100000u;
        const uint32_t size = rd256(kRetailPool + extra);
        if ((g_pool_block = track(xpool ? psp_kmem_bump_alloc_xhi(size, "MODEL_POOL_TAGTEAM", true) : psp_kmem_bump_alloc_hi(size, "MODEL_POOL_TAGTEAM"), size))) {
            g_pool_size = kRetailPool + extra;
            g_tt_pool = true;
            std::fprintf(stderr, "[MODELS] tag team model pool %u B at 0x%08X in %s (retail %u B)\n", g_pool_size, g_pool_block, xpool ? "the extra region's GE window" : "high RAM", kRetailPool);
            reserve_tex_overflow();
            reserve_field_heap();
        } else {
            std::fprintf(stderr, "[MODELS] high RAM has no room for a %u B tag team model pool: region 1/2 as before\n", size);
        }
    }
    if (static_cast<uint32_t>(ctx->r[4]) == kRetailPool && !g_pool_in_use && g_tt_pool_extra && g_pool_block == 0 && !g_reserved) {
        // Region 1 must keep, behind the pool: the sound heap (if still to come), the effect allocator with at least
        // kFxMinExtension (contiguous with the retail block) and a margin for later small blocks. The extra is lowered
        // 1 MiB at a time until that holds.
        const uint32_t later = dissidia_tagteam_soundheap_pending() + kFxRetail + kFxMinExtension + kFxMargin;
        uint32_t extra = g_tt_pool_extra;
        const uint32_t free1 = psp_kmem_free_region(1);
        while (extra > 0x100000u && rd256(kRetailPool + extra) + later > free1) extra -= 0x100000u;
        if (extra != g_tt_pool_extra) std::fprintf(stderr, "[MODELS] tag team model pool extra lowered from %u B to %u B (region 1 free %u B, %u B to keep)\n", g_tt_pool_extra, extra, free1, later);
        const uint32_t size = rd256(kRetailPool + extra), sizes[1] = {size};
        if (psp_kmem_plan_fits(sizes, 1)) {
            g_pool_size = kRetailPool + extra;
            g_pool_block = psp_kmem_bump_alloc_named(size, "MODEL_POOL_TAGTEAM");
            g_tt_pool = g_pool_block != 0;
            if (g_pool_block) std::fprintf(stderr, "[MODELS] tag team model pool %u B at 0x%08X (retail %u B)\n", g_pool_size, g_pool_block, kRetailPool);
            reserve_tex_overflow();   // region 2, now: lazily it found region 2 eaten (by the stray effect extension) and never came
        } else {
            std::fprintf(stderr, "[MODELS] no room for a %u B tag team model pool: retail size\n", size);
        }
    }
    if (static_cast<uint32_t>(ctx->r[4]) == kRetailPool && !g_pool_in_use) {
        if (g_pool_block == 0 && !g_reserved) {
            prescan_mods_for_budget();
            if (g_staging != kRetailStaging) reserve_blocks();
        }
        if (g_pool_block != 0) { g_pool_in_use = true; ctx->r[2] = static_cast<int32_t>(g_pool_block); return; }
    }
    const uint32_t req = static_cast<uint32_t>(ctx->r[4]);
    if (g_emd_req) { ctx->r[2] = 0; return; }   // no block of ours: emd_pool_hook lets the mod allocate
    if (req == kRetailPool && !g_tt_pool_extra) reserve_vheap();   // (no tag team: no battle heap to go behind)
    g_orig_alloc(rdram, ctx);
    if (g_trace && req >= 0x100000u) std::fprintf(stderr, "[MODELS]   -> 0x%08X\n", (uint32_t)ctx->r[2]);
}

// FUN_088820D8(size): block from the main heap. The OBJDATA heap (the file manager's, exactly 0x41000, allocated once at start) holds the
// D_ data (scripts / parameters) of every character in the battle; the extra characters of a tag team battle do not fit.
void small_alloc_hook(uint8_t* rdram, recomp_context* ctx) {
    if (g_tt_pool_extra && !g_od_done && static_cast<uint32_t>(ctx->r[4]) == 0x41000u) {
        g_od_done = true;
        // every tag-in's files stay here, ~65 KB a character, and most are never released: room for 6 players x 5
        // fighters in GE window B, which has 80 MB free. The old size stays for the other layouts.
        const uint32_t size = kObjdataTagSize + (tt_heaps_big() ? 0x200000u : 0u);
        g_od_block = alloc_hi_or_r2(rd256(size), "OBJDATA_TAGTEAM");   // region 2, region 1 is for the pool and the effect pool
        if (g_od_block) { g_od_size = size; std::fprintf(stderr, "[MODELS] tag team OBJDATA heap %u B at 0x%08X (retail %u B)\n", size, g_od_block, 0x41000u); ctx->r[2] = static_cast<int32_t>(g_od_block); return; }
    }
    g_orig_small_alloc(rdram, ctx);
}

// FUN_0885C40C(block, size, name, align): heap init over a block; give the host block its real size.
// Tag team: the 16 KB manager heap whose object is at 0x09971160 (made at boot by FUN_0885C40C; see docs/tag-team.md)
// fills up after a few mid-battle loads, so it is swapped for a host-heap block with room for more characters. Matched
// by the heap object's address (deterministic boot).
constexpr uint32_t kSmallMgrHeap = 0x09971160u, kSmallMgrSize = 0x4000u, kSmallMgrExtra = 0x8000u;
uint32_t g_smallmgr_block = 0;
// Made over a host block 0x18000 B bigger (region 2: user RAM, so rollback keeps it; the same size on every copy).
constexpr uint32_t kModelMgrHeap = 0x09944510u, kModelMgrSize = 0x39400u, kModelMgrName = 0x089C9564u, kModelMgrExtra = 0x18000u;
uint32_t g_modelmgr_block = 0;
// The 10 KB object heap at 0x099B7E30 (FUN_0885C40C(block, 0x26E0, name 0x089CBA28), remade every loading screen) holds
// ~0x300 B per living fighter and runs full with 6+ fighters. It gets a host block 4x the size, reused on every
// re-initialisation. PSPRECOMP_TAGTEAM_SMALLOBJ_EXTRA=<bytes> (0 = retail).
constexpr uint32_t kSmallObjHeap = 0x099B7E30u, kSmallObjSize = 0x26E0u;
uint32_t g_smallobj_block = 0, g_smallobj_size = 0;
// The battle overlay copies that heap into two temporary "FUNCTION_TMP" heaps (ra 08AF5E60 / 08AF4F5C) taken from
// "FIELD::MEMORY_TMP" (0x6B800 block of the FIELD heap, name 0x089CA730). The bigger copies (0x86B0) would not fit and
// fail to a null heap, so the TMP block grows by two copies' extra.
constexpr uint32_t kFieldTmpSize = 0x6B800u, kFieldTmpName = 0x089CA730u;
uint32_t field_tmp_extra() { return g_smallobj_block ? ((2u * (g_smallobj_size - kSmallObjSize) + 0xFFFu) & ~0xFFFu) : 0u; }
// every effect pack in the fight puts its textures, animations and models in four tables of 200 / 300 / 700 / 100
// entries, sized for two fighters. With the model table full a pack's further models get handle -1 and are never drawn.
// All four are made 4 times as big (24-32 B an entry, 106 KB more), out of the EFFECT SYSTEM MEMORY heap (FUN_088A5054,
// 0x60000 B), which is made over a bigger host block.
constexpr uint32_t kFxSysSize = 0x60000u, kFxSysExtra = 0x20000u, kFxSysName = 0x089CAF0Cu, kFxTableMul = 4u;
uint32_t g_fxsys_block = 0; bool g_fxsys_big = false;
FuncPtr g_orig_fxtab_objs = nullptr, g_orig_fxtab_arrays = nullptr;
bool fx_table_count(uint32_t n) { return n == 200u || n == 300u || n == 700u || n == 100u; }
uint32_t fx_table_size(uint32_t n) {   // PSPRECOMP_TAGTEAM_TEST_FXTABLE=tex,anm,mdl,4th: test aid, smaller tables (a full one without many tag-ins)
    static const char* e = ENV_HOT("PSPRECOMP_TAGTEAM_TEST_FXTABLE"); int c[4];
    if (e && std::sscanf(e, "%d,%d,%d,%d", &c[0], &c[1], &c[2], &c[3]) == 4) { const int v = c[n == 200u ? 0 : n == 300u ? 1 : n == 700u ? 2 : 3]; if (v > 0 && static_cast<uint32_t>(v) <= n * kFxTableMul) return static_cast<uint32_t>(v); }
    return n * kFxTableMul;
}
void fxtab_objs_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_0899350C(count, size, ctor, 0, dtor, ..) = new T[count]; the four creators are told by their constructor
    const uint32_t ctor = static_cast<uint32_t>(ctx->r[6]);
    if (g_fxsys_big && (ctor == 0x08971510u || ctor == 0x089C26C0u || ctor == 0x089C2D48u || ctor == 0x089C2DACu) && fx_table_count(static_cast<uint32_t>(ctx->r[4]))) ctx->r[4] = static_cast<int32_t>(fx_table_size(static_cast<uint32_t>(ctx->r[4])));
    g_orig_fxtab_objs(rdram, ctx);
}
void fxtab_arrays_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_089424A4(table, count): only the four creators call it; the count it stores (+0x14) bounds every later loop
    const uint32_t n = static_cast<uint32_t>(ctx->r[5]), tab = static_cast<uint32_t>(ctx->r[4]);
    if (g_fxsys_big && fx_table_count(n)) ctx->r[5] = static_cast<int32_t>(fx_table_size(n));
    g_orig_fxtab_arrays(rdram, ctx);
    if (g_fxsys_big) std::fprintf(stderr, "[MODELS] tag team: effect table 0x%08X has %u entries (retail %u)%s\n", tab, static_cast<uint32_t>(MEM_W(rdram, tab + 20u)), n,
                                  MEM_W(rdram, tab + 0u) && MEM_W(rdram, tab + 4u) && MEM_W(rdram, tab + 8u) && MEM_W(rdram, tab + 12u) && MEM_W(rdram, tab + 16u) ? "" : ": ALLOC FAILED");
}
void hc_heap_made(const uint8_t* rdram, const recomp_context* ctx);   // below
void heap_init_hook(uint8_t* rdram, recomp_context* ctx) {
    if (ENV_HOT("PSPRECOMP_HEAPINIT_LOG")) std::fprintf(stderr, "[HEAPINIT] block %08X size %X name %08X align %X ra %08X\n", static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[6]), static_cast<uint32_t>(ctx->r[7]), static_cast<uint32_t>(ctx->r[31]));
    if (g_tt_pool_extra && !g_smallmgr_block && static_cast<uint32_t>(ctx->r[5]) == kSmallMgrSize) {
        const uint32_t a = static_cast<uint32_t>(ctx->r[7]) ? static_cast<uint32_t>(ctx->r[7]) : 1u, obj = (static_cast<uint32_t>(ctx->r[4]) + a - 1u) & ~(a - 1u);
        static const bool moved_old = ENV_HOT("PSPRECOMP_TAGTEAM_SMALLMGR_MOVED_OLD") != nullptr;
        const bool at_moved = !moved_old && g_modelmgr_block && obj == g_modelmgr_block + (kSmallMgrHeap - kModelMgrHeap);
        if ((obj == kSmallMgrHeap || at_moved) && (g_smallmgr_block = psp_kmem_bump_alloc_named_r2(rd256(kSmallMgrSize + kSmallMgrExtra), "SMALLMGR_TAGTEAM"))) {
            std::fprintf(stderr, "[MODELS] tag team: the 16 KB manager heap at 0x%08X is made over a %u B host block at 0x%08X\n", obj, kSmallMgrSize + kSmallMgrExtra, g_smallmgr_block);
            ctx->r[4] = static_cast<int32_t>(g_smallmgr_block); ctx->r[5] = static_cast<int32_t>(kSmallMgrSize + kSmallMgrExtra);
        }
    }
    if (g_tt_pool_extra && static_cast<uint32_t>(ctx->r[5]) == kModelMgrSize && static_cast<uint32_t>(ctx->r[6]) == kModelMgrName && !ENV_HOT("PSPRECOMP_TAGTEAM_MGRHEAP_OLD")) {
        const uint32_t a = static_cast<uint32_t>(ctx->r[7]) ? static_cast<uint32_t>(ctx->r[7]) : 1u, obj = (static_cast<uint32_t>(ctx->r[4]) + a - 1u) & ~(a - 1u);
        if (obj == kModelMgrHeap && !g_modelmgr_block && (g_modelmgr_block = psp_kmem_bump_alloc_named_r2(rd256(kModelMgrSize + kModelMgrExtra), "MODELMGR_TAGTEAM")))
            std::fprintf(stderr, "[MODELS] tag team: the MODEL_MANAGER heap at 0x%08X is made over a %u B host block at 0x%08X\n", obj, kModelMgrSize + kModelMgrExtra, g_modelmgr_block);
        if (obj == kModelMgrHeap && g_modelmgr_block) { ctx->r[4] = static_cast<int32_t>(g_modelmgr_block); ctx->r[5] = static_cast<int32_t>(kModelMgrSize + kModelMgrExtra); }
    }
    if (static_cast<uint32_t>(ctx->r[5]) == kFxSysSize && static_cast<uint32_t>(ctx->r[6]) == kFxSysName) {   // (see kFxSysSize; the tables are made in this heap right after)
        static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_FXTABLE_OLD") != nullptr;
        if (g_tt_pool_extra && !old && !g_fxsys_block && (g_fxsys_block = psp_kmem_bump_alloc_named_r2(rd256(kFxSysSize + kFxSysExtra), "FXSYS_TAGTEAM")))
            std::fprintf(stderr, "[MODELS] tag team: the effect system heap at 0x%08X is made over a %u B host block at 0x%08X\n", static_cast<uint32_t>(ctx->r[4]), kFxSysSize + kFxSysExtra, g_fxsys_block);
        g_fxsys_big = g_tt_pool_extra && g_fxsys_block;
        if (g_fxsys_big) { ctx->r[4] = static_cast<int32_t>(g_fxsys_block); ctx->r[5] = static_cast<int32_t>(kFxSysSize + kFxSysExtra); }
    }
    if (g_smallobj_block && static_cast<uint32_t>(ctx->r[5]) == kFieldTmpSize && static_cast<uint32_t>(ctx->r[6]) == kFieldTmpName) ctx->r[5] = static_cast<int32_t>(kFieldTmpSize + field_tmp_extra());
    if (g_tt_pool_extra && static_cast<uint32_t>(ctx->r[5]) == kSmallObjSize) {
        static const uint32_t extra = ENV_HOT("PSPRECOMP_TAGTEAM_SMALLOBJ_EXTRA") ? static_cast<uint32_t>(std::strtoul(ENV_HOT("PSPRECOMP_TAGTEAM_SMALLOBJ_EXTRA"), nullptr, 0)) : 0x6000u;
        const uint32_t a = static_cast<uint32_t>(ctx->r[7]) ? static_cast<uint32_t>(ctx->r[7]) : 1u, obj = (static_cast<uint32_t>(ctx->r[4]) + a - 1u) & ~(a - 1u);
        if (obj == kSmallObjHeap && extra) {
            if (!g_smallobj_block && (g_smallobj_block = psp_kmem_bump_alloc_named_r2(rd256(kSmallObjSize + extra), "SMALLOBJ_TAGTEAM"))) {
                g_smallobj_size = kSmallObjSize + extra;
                std::fprintf(stderr, "[MODELS] tag team: the 10 KB object heap at 0x%08X is made over a %u B host block at 0x%08X\n", obj, g_smallobj_size, g_smallobj_block);
            }
            if (g_smallobj_block) { ctx->r[4] = static_cast<int32_t>(g_smallobj_block); ctx->r[5] = static_cast<int32_t>(g_smallobj_size); }
        }
    }
    // The Customization screen's heap (FUN_0885C40C(block, 0xC8000, name 0x08B01300)) holds the customize pictures
    // pack, which grows 14 KB per added character. With extras on it is made over a host block reserved at boot
    // (roster.cpp). The Story screens' limit is instead the 1 MB file staging buffer (extras_merge.cpp).
    if (static_cast<uint32_t>(ctx->r[5]) == 0xC8000u && dissidia_roster_enabled()) {
        const uint32_t name = static_cast<uint32_t>(ctx->r[6]);
        const int which = name == 0x08B01300u ? 0 : -1;
        const uint32_t blk = which >= 0 ? dissidia_menu_heap_block(which) : 0u;
        if (blk) {
            ctx->r[4] = static_cast<int32_t>(blk); ctx->r[5] = static_cast<int32_t>(dissidia_menu_heap_size());
            std::fprintf(stderr, "[MODELS] %s heap: %u B host block at 0x%08X (retail 0xC8000)\n", "Customization", dissidia_menu_heap_size(), blk);
        }
    }
    if (g_vheap_blk && static_cast<uint32_t>(ctx->r[4]) == 0x08400000u && static_cast<uint32_t>(ctx->r[5]) == 0x400000u && static_cast<uint32_t>(ctx->r[6]) == 0x089C9F38u) {   // (see reserve_vheap)
        ctx->r[4] = static_cast<int32_t>(g_vheap_blk); ctx->r[5] = static_cast<int32_t>(g_vheap_size);
        std::fprintf(stderr, "[MODELS] volatile-memory heap (menu / world map / encounter packs) made over the %u B host block at 0x%08X (retail 0x400000 at 0x08400000)\n", g_vheap_size, g_vheap_blk);
    }
    hc_heap_made(rdram, ctx);   // PSPRECOMP_HEAPCHECK: the heap's name for the check's reports
    if (g_od_block != 0 && static_cast<uint32_t>(ctx->r[4]) == g_od_block && static_cast<uint32_t>(ctx->r[5]) == 0x41000u) ctx->r[5] = static_cast<int32_t>(g_od_size);
    if (g_wm_block != 0 && static_cast<uint32_t>(ctx->r[4]) == g_wm_block && is_file_req(static_cast<uint32_t>(ctx->r[5])))
        ctx->r[5] = static_cast<int32_t>(g_wm_size);
    else if (g_pool_block != 0 && static_cast<uint32_t>(ctx->r[4]) == g_pool_block && (static_cast<uint32_t>(ctx->r[5]) == kRetailPool || (g_emd && static_cast<uint32_t>(ctx->r[5]) == kEmdPool)))
        ctx->r[5] = static_cast<int32_t>(g_pool_size);
    g_orig_heap_init(rdram, ctx);
}

// FUN_0884417C(mgr, id, heap, size, 0): model slot registration; 0x264000 is the staging size. A patched game (e.g.
// Emendatus) can make the heap bigger while the slot still registers 0x264000, so the file is read past the heap end.
// The slot therefore follows the heap: heap size - 0x11800.
void register_hook(uint8_t* rdram, recomp_context* ctx) {
    if (static_cast<uint32_t>(ctx->r[7]) == kRetailStaging && g_staging != kRetailStaging)
        ctx->r[7] = static_cast<int32_t>(g_staging);
    const uint32_t heap = static_cast<uint32_t>(ctx->r[6]);
    if (psp_guest_user_ok(heap)) {
        const uint32_t end = *reinterpret_cast<const uint32_t*>(rdram + psp_off((heap + 4u)));
        const uint32_t slot = static_cast<uint32_t>(ctx->r[7]);
        if (g_trace) std::fprintf(stderr, "[MODELS] register slot id 0x%X heap 0x%08X end 0x%08X size %u\n", (uint32_t)ctx->r[5], heap, end, slot);
        if (!(g_tt_field && heap == g_wm_block) && slot >= kRetailStaging && end > heap && end - heap <= 0x02000000u && end - heap > slot + (kRetailFile - kRetailStaging)) {
            const uint32_t fit = end - heap - (kRetailFile - kRetailStaging);
            std::fprintf(stderr, "[MODELS] slot 0x%X: heap 0x%08X holds %u B, staging slot raised from %u B\n", (uint32_t)ctx->r[5], heap, fit, slot);
            ctx->r[7] = static_cast<int32_t>(fit);
        }
    }
    g_orig_register(rdram, ctx);
}

// Emendatus' own pool allocation: answered like the game's pool request, so the mod gets the same memory layout (tag team pool, model budget).
void emd_pool_hook(uint8_t* rdram, recomp_context* ctx) {
    if (static_cast<uint32_t>(ctx->r[4]) == kEmdPool && emendatus_code(rdram)) {
        g_emd = g_emd_req = true;
        ctx->r[4] = static_cast<int32_t>(kRetailPool);
        alloc_hook(rdram, ctx);
        g_emd_req = false;
        if (ctx->r[2] != 0) { std::fprintf(stderr, "[MODELS] Emendatus' model pool (%u B) made over our %u B block at 0x%08X\n", kEmdPool, g_pool_size, g_pool_block); return; }
        ctx->r[4] = static_cast<int32_t>(kEmdPool);
    }
    if (FuncPtr f = dissidia_xmod_changed_code(kEmdPoolFn)) f(rdram, ctx);
}

// FUN_0888208C(block): free to the main heap.
void free_hook(uint8_t* rdram, recomp_context* ctx) {
    if (g_trace && static_cast<uint32_t>(ctx->r[4]) >= 0x08C00000u) std::fprintf(stderr, "[MODELS] free(0x%08X)\n", (uint32_t)ctx->r[4]);
    if (g_od_block != 0 && static_cast<uint32_t>(ctx->r[4]) == g_od_block) { ctx->r[2] = 0; return; }   // (kept for the next battle)
    if (g_wm_block != 0 && static_cast<uint32_t>(ctx->r[4]) == g_wm_block) { g_wm_in_use = false; ctx->r[2] = 0; return; }
    if (g_pool_block != 0 && static_cast<uint32_t>(ctx->r[4]) == g_pool_block) { g_pool_in_use = false; ctx->r[2] = 0; return; }
    g_orig_free(rdram, ctx);
}

// FUN_0885C6CC(heap, size, align, ...): the game's generic heap allocator. Diagnostic: log every request that
// comes back null (the caller then reads / builds into guest address 0: an invisible model, not a crash), with
// the heap's end and used bytes (heap+4 / heap+8) so an exhausted pool is obvious.
FuncPtr g_orig_heap_alloc = nullptr;
// Tag team: the character texture heap is in VRAM (object 0x04110000, 0xF0000 bytes), sized for two fighters. Failed
// allocations there are served from a second heap in the host heap (region 2), and their frees routed back to it.
// PSPRECOMP_TEXHEAP_OVERFLOW=<bytes> sets its size (default 768 KB).
constexpr uint32_t kVramHeap = 0x04110000u, kVramHeapName = 0x089C93F4u;
const uint32_t kOverflowSize = [] { const char* e = ENV_HOT("PSPRECOMP_TEXHEAP_OVERFLOW"); return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) & ~0xFFu : tt_heaps_big() ? 0x280000u : 0xC0000u; }();
uint32_t g_ov_block = 0, g_ov_heap = 0;
FuncPtr g_orig_heap_free = nullptr;
bool in_overflow(uint32_t p) { return g_ov_heap && p >= g_ov_heap && p < g_ov_heap + kOverflowSize; }
uint32_t battle_heap() { return g_tt_field ? g_wm_block : 0x08C15F80u; }
void reserve_field_heap_inner() {
    if (g_wm_block || !g_tt_pool_extra || g_staging != kRetailStaging) return;
    const char* e = ENV_HOT("PSPRECOMP_TAGTEAM_FIELDMEM_EXTRA");
    const uint32_t extra = e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) : 0x400000u;
    if (!extra) return;
    const uint32_t size = rd256(kRetailFile + extra);
    if ((g_wm_block = psp_kmem_bump_alloc_named(size, "FIELD_MEMORY_TAGTEAM"))) { g_wm_size = size; g_tt_field = true; std::fprintf(stderr, "[MODELS] tag team battle heap (FIELD::MEMORY) %u B at 0x%08X (retail %u B)\n", size, g_wm_block, kRetailFile); }
    else std::fprintf(stderr, "[MODELS] no room for the %u B tag team battle heap: retail size\n", size);
}
void reserve_field_heap() { reserve_field_heap_inner(); reserve_vheap(); }   // (the volatile-memory heap goes right behind the battle heap: see reserve_vheap)
void reserve_tex_overflow() {
    if (g_ov_block || !g_tt_pool_extra) return;
    // region 2 first (not the pool's high RAM): the RP6 did not draw a texture that sat at >= 0x0E000000; hi RAM only
    // as a fallback
    g_ov_block = layout_fixed() ? alloc_hi_or_r2(rd256(kOverflowSize), "TEXHEAP_TAGTEAM") : psp_kmem_bump_alloc_named_r2(rd256(kOverflowSize), "TEXHEAP_TAGTEAM");
    if (!g_ov_block) g_ov_block = alloc_hi_or_r2(rd256(kOverflowSize), "TEXHEAP_TAGTEAM");
    if (!g_ov_block) std::fprintf(stderr, "[MODELS] no room for the %u B tag team texture overflow heap\n", kOverflowSize);
}

uint32_t fileheap_watch();
}
uint32_t g_alloc_in_heap = 0, g_alloc_in_size = 0;   // debug (tagteam.cpp's hang dump): the heap allocation in progress
// ---- the game's generic heap (FUN_0885C40C init / FUN_0885C6CC alloc / FUN_0885C538 free) ----
// Heap object: +0 base, +4 end (also the chain's terminator), +8 used bytes, +12 default alignment, +16 hint (next
// bottom-up allocation goes after it), +20 sentinel block (first in chain), +36 vtable 089C8E28. Blocks: +0 next, +4
// prev, +8 size (header included), +12 alignment; the chain holds the ALLOCATED blocks in address order.
//
// Retail bug in FUN_0885C6CC: a top-down request (t1 & 0xFF != 0) whose top and hint gap are both too small falls into
// the first-fit scan (0885C844) and writes the new header over a live block (0885C8C4), and the heap walk later spins
// forever.
//
// Fix: such a request is made bottom-up. PSPRECOMP_HEAP_TOPDOWN_RETAIL=1 = retail.
const char* g_tt_step = "";   // tagteam.cpp: the tag team operation in progress (the heap check's op ring)
uint64_t g_hc_frame = 0;      // frames seen by dissidia_heapcheck_frame
namespace {
inline uint32_t hw(const uint8_t* r, uint32_t a) { return *reinterpret_cast<const uint32_t*>(r + (a & 0x07FFFFFCu)); }
inline bool hc_ram(uint32_t a) { return psp_guest_user_ok(a); }   // high RAM too (tag team pools)
// would FUN_0885C6CC(heap, size, align, .., topdown) corrupt the chain? (an exact replay of its top / hint placement decisions)
bool topdown_would_break(const uint8_t* r, uint32_t h, uint32_t size, int32_t align_arg) {
    if (!hc_ram(h)) return false;
    const uint32_t al = align_arg > 0 ? static_cast<uint32_t>(align_arg) : hw(r, h + 12u), t3 = al - 1u;
    const uint32_t a1 = ((t3 + size) & ~t3) + ((t3 + 16u) & ~t3);
    const uint32_t end = hw(r, h + 4u), base = hw(r, h + 0u), cand = end - a1;
    uint32_t hint = hw(r, h + 16u);
    bool top = true;
    uint32_t p = h + 20u;
    for (int n = 0; p != end && n < 200000; n++) {
        const uint32_t be = p + hw(r, p + 8u);
        if (!(p < cand || end < p) || !(be < cand || end < be)) { top = false; break; }
        const uint32_t nx = hw(r, p); if (nx <= p) { top = false; break; }   // (a broken chain: let the checker report it)
        p = nx;
    }
    if (top && (cand < base || !(cand < end))) top = false;
    if (top) return false;
    if (hint) {
        const uint32_t na = (hint + hw(r, hint + 8u) + t3) & ~t3; const int32_t gap = static_cast<int32_t>(hw(r, hint) - na);
        if (gap > 0 && !(static_cast<uint32_t>(gap) < a1) && na < end) return false;
    }
    return true;   // the first-fit scan: broken for top-down requests
}
// ---- PSPRECOMP_HEAPCHECK=1: integrity check of every game heap, each frame and around every alloc / free ----
const bool kHeapCheck = ENV_HOT("PSPRECOMP_HEAPCHECK") != nullptr;
// PSPRECOMP_HEAPCHECK_ONE=<hex heap object>: the same checks for that heap only (cheap: the timing stays close to a
// plain run), also after a rollback's undo and after each re-simulated pass (rollback.cpp chainchk::check ->
// dissidia_heapcheck_one). FFA rollback stress hangs in FUN_0885C6CC on the menu heap 099BA640.
uint32_t heapcheck_one() { static const uint32_t h = ENV_HOT("PSPRECOMP_HEAPCHECK_ONE") ? static_cast<uint32_t>(std::strtoul(ENV_HOT("PSPRECOMP_HEAPCHECK_ONE"), nullptr, 16)) : 0u; return h; }
inline bool hc_on(uint32_t heap) { return kHeapCheck || (heapcheck_one() && heap == heapcheck_one()); }
struct HcOp { uint64_t frame; uint32_t heap, ptr, size, ra, ret; const char* step; char kind; };
constexpr int kHcRing = 1024;
HcOp g_hc_ring[kHcRing]; uint32_t g_hc_n = 0;
struct HcHeap { uint32_t name = 0; int32_t drift = 0; bool drift_set = false, broken = false; uint64_t ops = 0, ops_at_ok = 0; };
std::map<uint32_t, HcHeap> g_hc;
void hc_name(const uint8_t* r, uint32_t a, char* b, size_t n) { size_t i = 0; if (hc_ram(a)) for (; i + 1 < n; i++) { const char c = static_cast<char>(r[psp_off((a + i))]); if (c < 32 || c > 126) break; b[i] = c; } b[i] = 0; }
// walks the chain: nullptr = consistent, else what is wrong (and where)
const char* hc_check(const uint8_t* r, uint32_t h, char* why, size_t wn, int* blocks, int32_t* drift) {
    const uint32_t end = hw(r, h + 4u), hint = hw(r, h + 16u), used = hw(r, h + 8u);
    if (!hc_ram(end) || end <= h) { std::snprintf(why, wn, "bad end %08X", end); return why; }
    uint32_t p = h + 20u, prev = 0; bool hint_seen = hint == 0; uint64_t sum = 0; int n = 0;
    for (; n < 200000; n++) {
        const uint32_t nx = hw(r, p), pv = hw(r, p + 4u), sz = hw(r, p + 8u);
        if (n > 0 && pv != prev) { std::snprintf(why, wn, "block #%d %08X+%X prev %08X (want %08X) next %08X", n, p, sz, pv, prev, nx); return why; }
        if (p == hint) hint_seen = true;
        if (n > 0) sum += sz;
        if (nx == end) break;
        if (nx <= p) { std::snprintf(why, wn, "block #%d %08X+%X next %08X goes back (loop) prev %08X", n, p, sz, nx, pv); return why; }
        if (nx > end) { std::snprintf(why, wn, "block #%d %08X+%X next %08X past the end %08X", n, p, sz, nx, end); return why; }
        if (n > 0 && nx < p + sz) { std::snprintf(why, wn, "block #%d %08X+%X overlaps the next %08X", n, p, sz, nx); return why; }
        prev = p; p = nx;
    }
    if (n >= 200000) { std::snprintf(why, wn, "more than 200000 blocks"); return why; }
    if (!hint_seen) { std::snprintf(why, wn, "hint %08X is not a block of the chain (%d blocks)", hint, n + 1); return why; }
    *blocks = n + 1; *drift = static_cast<int32_t>(used - static_cast<uint32_t>(sum));
    return nullptr;
}
void hc_dump_ring(uint32_t h) {
    int shown = 0;
    for (uint32_t i = 0; i < static_cast<uint32_t>(kHcRing) && shown < 64; i++) {
        const uint32_t k = (g_hc_n - 1u - i); if (k >= g_hc_n) break;   // (fewer than kHcRing ops so far)
        const HcOp& o = g_hc_ring[k % kHcRing]; if (o.heap != h) continue;
        std::fprintf(stderr, "[HEAPCHECK]   -%u f%llu %s %08X size %X -> %08X ra %08X step '%s'\n", i, static_cast<unsigned long long>(o.frame), o.kind == 'A' ? "alloc" : o.kind == 'T' ? "alloc(top)" : o.kind == 'F' ? "fixed top-down alloc" : "free", o.ptr, o.size, o.ret, o.ra, o.step);
        shown++;
    }
}
// returns false (and reports, once per breakage) when the heap's chain is broken
bool hc_verify(const uint8_t* r, uint32_t h, const char* when) {
    if (!hc_ram(h) || hw(r, h + 36u) != 0x089C8E28u) return true;   // not (or no longer) a heap of this kind
    HcHeap& s = g_hc[h];
    char why[200]; int nb = 0; int32_t drift = 0;
    if (!hc_check(r, h, why, sizeof why, &nb, &drift)) {
        if (s.broken) std::fprintf(stderr, "[HEAPCHECK] f%llu heap %08X consistent again (%s)\n", static_cast<unsigned long long>(g_hc_frame), h, when);
        s.broken = false; s.ops_at_ok = s.ops;
        if (!s.drift_set) { s.drift = drift; s.drift_set = true; }
        else if (drift != s.drift) { std::fprintf(stderr, "[HEAPCHECK] f%llu heap %08X: used - sum(block sizes) %d -> %d (%s) step '%s'\n", static_cast<unsigned long long>(g_hc_frame), h, s.drift, drift, when, g_tt_step); s.drift = drift; }
        return true;
    }
    if (!s.broken) {
        char nm[32]; hc_name(r, s.name, nm, sizeof nm);
        std::fprintf(stderr, "[HEAPCHECK] f%llu FIRST BREAK of heap %08X '%s' (end %08X used %X hint %08X) %s: %s; step '%s'; %llu ops since the last good check; its last operations:\n",
                     static_cast<unsigned long long>(g_hc_frame), h, nm, hw(r, h + 4u), hw(r, h + 8u), hw(r, h + 16u), when, why, g_tt_step, static_cast<unsigned long long>(s.ops - s.ops_at_ok));
        hc_dump_ring(h);
    }
    s.broken = true;
    return false;
}
void hc_record(uint32_t h, char kind, uint32_t ptr, uint32_t size, uint32_t ra, uint32_t ret) {
    g_hc_ring[g_hc_n % kHcRing] = HcOp{g_hc_frame, h, ptr, size, ra, ret, g_tt_step, kind}; g_hc_n++;
    g_hc[h].ops++;
}
bool hc_in_chain(const uint8_t* r, uint32_t h, uint32_t blk) {
    const uint32_t end = hw(r, h + 4u); uint32_t p = h + 20u;
    for (int n = 0; p != end && n < 200000; n++) { if (p == blk) return true; const uint32_t nx = hw(r, p); if (nx <= p) return false; p = nx; }
    return false;
}
void hc_heap_made(const uint8_t* rdram, const recomp_context* ctx) {   // FUN_0885C40C(block, size, name, align): the heap object it makes
    if (!kHeapCheck) return;
    const uint32_t a = static_cast<uint32_t>(ctx->r[7]) ? static_cast<uint32_t>(ctx->r[7]) : 1u, obj = (static_cast<uint32_t>(ctx->r[4]) + a - 1u) & ~(a - 1u);
    HcHeap fresh; fresh.name = static_cast<uint32_t>(ctx->r[6]); g_hc[obj] = fresh;
    char nm[32]; hc_name(rdram, fresh.name, nm, sizeof nm);
    std::fprintf(stderr, "[HEAPCHECK] f%llu heap %08X '%s' made: %X bytes, ra %08X\n", static_cast<unsigned long long>(g_hc_frame), obj, nm, static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[31]));
}

// PSPRECOMP_HEAPCHECK_SELFTEST=1: the top-down bug on a private 8 KB heap with the game's own allocator (once, at the
// first allocation): a hole in the middle, a block at the top and a hint gap too small, so a top-down request goes
// through the scan. Run as retail and with the fix.
void hc_selftest(uint8_t* rdram, const recomp_context* ctx) {
    static bool done = false; if (done || !ENV_HOT("PSPRECOMP_HEAPCHECK_SELFTEST")) return; done = true;
    const uint32_t blk = psp_kmem_bump_alloc_named_r2(0x2000u, "HEAPCHECK_SELFTEST"); if (!blk) { std::fprintf(stderr, "[HEAPTEST] no memory\n"); return; }
    for (int mode = 0; mode < 2; mode++) {
        recomp_context c = *ctx;
        c.r[4] = static_cast<int32_t>(blk); c.r[5] = 0x2000; c.r[6] = 0; c.r[7] = 0x10; g_orig_heap_init(rdram, &c);
        const uint32_t h = blk;   // (aligned already)
        auto alloc = [&](uint32_t size, bool top) { recomp_context a = *ctx; a.r[4] = static_cast<int32_t>(h); a.r[5] = static_cast<int32_t>(size); a.r[6] = 0x10; a.r[7] = 0; a.r[8] = 1; a.r[9] = top ? 1 : 0;
            if (top && mode == 1 && topdown_would_break(rdram, h, size, 0x10)) a.r[9] = 0;
            g_orig_heap_alloc(rdram, &a); return static_cast<uint32_t>(a.r[2]); };
        auto release = [&](uint32_t p) { recomp_context f = *ctx; f.r[4] = static_cast<int32_t>(h); f.r[5] = static_cast<int32_t>(p); f.r[6] = 0x10; g_orig_heap_free(rdram, &f); };
        const uint32_t a1 = alloc(0x100, false), a2 = alloc(0x100, false), a3 = alloc(0x100, false);
        release(a2);                                     // a 0x110-byte hole between a1 and a3
        const uint32_t t = alloc(0x100, true);           // the top block
        const uint32_t end = hw(rdram, h + 4u), room = t - 0x10u - (a3 - 0x10u + 0x110u);   // free bytes between a3 and the top block
        const uint32_t b = alloc(room - 0x10u - 0x10u - 0x40u, false);   // fills all but 0x40 bytes (the hint gap is too small for the next request)
        const bool would = topdown_would_break(rdram, h, 0x100, 0x10);
        const uint32_t x = alloc(0x100, true);           // top-down again: top taken, hint gap too small -> the scan finds the hole
        char why[200]; int nb = 0; int32_t dr = 0; const char* bad = hc_check(rdram, h, why, sizeof why, &nb, &dr);
        std::fprintf(stderr, "[HEAPTEST] %s: heap %08X end %08X blocks a1 %08X a3 %08X top %08X fill %08X; guard predicts %s; top-down request -> %08X (the hole is at %08X, a1's data at %08X): chain %s%s\n",
                     mode ? "with the fix" : "retail", h, end, a1, a3, t, b, would ? "the scan (broken)" : "a safe placement", x, a2, a1, bad ? "BROKEN: " : "consistent", bad ? why : "");
    }
}
}  // namespace
void dissidia_heapcheck_one(const uint8_t* rdram, const char* when) { if (heapcheck_one()) hc_verify(rdram, heapcheck_one(), when); }
void dissidia_heapcheck_frame(const uint8_t* rdram) {
    g_hc_frame++;
    if (!kHeapCheck) { if (heapcheck_one()) hc_verify(rdram, heapcheck_one(), "frame check"); return; }
    for (auto& e : g_hc) hc_verify(rdram, e.first, "frame check");
}
namespace {
// PSPRECOMP_BH_TRACE=1: every live block of the battle heap (FIELD::MEMORY) with its allocation's caller / tag team step, summed in [MEMSUM] lines
struct BhInfo { uint32_t size, ra; const char* step; uint64_t frame; };
std::map<uint32_t, BhInfo> g_bh;
uint32_t battle_heap();
extern uint32_t g_tex_last_alloc;
bool texheap_log() { static const bool on = ENV_HOT("PSPRECOMP_TEXHEAP_LOG") != nullptr; return on; }   // debug: every alloc / free of the VRAM texture heap and its overflow
uint32_t smallheap_log() { static const uint32_t h = ENV_HOT("PSPRECOMP_SMALLHEAP_LOG") ? static_cast<uint32_t>(std::strtoul(ENV_HOT("PSPRECOMP_SMALLHEAP_LOG"), nullptr, 16)) : 0u; return h; }   // debug: every alloc / free of that heap object
bool bh_trace() { static const bool on = ENV_HOT("PSPRECOMP_BH_TRACE") != nullptr; return on; }
// PSPRECOMP_POOL_LEAKLOG=1 (debug): every model pool block with its caller, the tag step and the battle it was
// made in; each teardown ("after the leftover unload") lists what is still live, grouped by caller, and starts the next battle's count.
bool pool_leaklog() { static const bool v = ENV_HOT("PSPRECOMP_POOL_LEAKLOG") != nullptr; return v; }
struct PlInfo { uint32_t size, ra; int battle; std::string step; };
std::map<uint32_t, PlInfo> g_pl; int g_pl_battle = 0;
void pool_leak_report(const uint8_t* rdram, const char* tag) {
    std::map<std::tuple<uint32_t, int, std::string>, std::pair<int, uint32_t>> by;   // (ra, battle, step) -> count, bytes
    for (const auto& e : g_pl) { auto& v = by[std::make_tuple(e.second.ra, e.second.battle, e.second.step)]; v.first++; v.second += e.second.size; }
    uint32_t total = 0; for (const auto& e : g_pl) total += e.second.size;
    std::fprintf(stderr, "[POOLLEAK] %s (battle %d): %zu live blocks, %u B\n", tag, g_pl_battle, g_pl.size(), total);
    for (const auto& b : by) std::fprintf(stderr, "[POOLLEAK]   ra %08X battle %d step '%s': %d blocks %u B\n", std::get<0>(b.first), std::get<1>(b.first), std::get<2>(b.first).c_str(), b.second.first, b.second.second);
    // blocks from an earlier battle (not the leftover characters kept for the next one): address, size, first words, and every RAM word still pointing into them
    int shown = 0;
    for (const auto& e : g_pl) {
        if (e.second.battle >= g_pl_battle || e.second.step.rfind("ao_busy_step", 0) == 0 || shown >= 24) continue;
        shown++;
        const uint32_t a = e.first, n = e.second.size; auto w = [&](uint32_t x) { return *reinterpret_cast<const uint32_t*>(rdram + (psp_off(x) & ~3u)); };
        std::fprintf(stderr, "[POOLLEAK]     block %08X size %u battle %d step '%s':", a, n, e.second.battle, e.second.step.c_str());
        for (uint32_t o = 0; o < 32 && o < n; o += 4) std::fprintf(stderr, " %08X", w(a + o));
        std::fprintf(stderr, " | refs:"); int nr = 0;
        for (uint32_t x = 0x08000000u; x < 0x0FFFFFFCu && nr < 8; x += 4) { const uint32_t v = w(x); if (v >= a && v < a + n && !(x >= a && x < a + n)) { std::fprintf(stderr, " %08X(+%X)[%08X %08X %08X %08X]", x, v - a, w(x - 8), w(x - 4), w(x + 4), w(x + 8)); nr++; } }
        std::fprintf(stderr, "\n");
    }
}
// Model pool blocks the tag code's own steps make (the pool grew ~84 KB a battle in 2v2, ~19 KB per extra loaded and ~17 KB per extra's portrait):
// the side structures of a character load_character loads mid battle (LOAD_FILE_GROUP: three blocks of ~21 KB, 860 B, 228 B per character, and one
// of ~1.6 KB made in spawn_fighter's load) stay allocated after its files are released, and every portrait_for sprite (144 B + 16 KB + 1 KB) stays
// after its battle's HUD is gone (its cache is per HUD). Nothing points at them from outside but each other. Each is recorded here with its header,
// header size, alignment, the character being loaded and the battle generation; tagteam.cpp (pool_own_sweep) frees, at the next battle's setup,
// those of an earlier battle whose character is no longer loaded (portraits: always) and whose header is still in the chain with the same size.
struct PoolOwn { uint32_t hdr, hsize, align; int kind, chr, gen; };
std::map<uint32_t, PoolOwn> g_pown; int g_pown_gen = 0;
int pown_kind(const char* st) { if (!st || !*st) return 0; if (!std::strcmp(st, "LOAD_FILE_GROUP")) return 1; if (!std::strcmp(st, "spawn_fighter")) return 2; if (!std::strcmp(st, "portrait_for")) return 3; return 0; }
// Its header is written with the game's first request for the texture heap, not with the first one that does not fit: in an online battle that one can come in a guessed
// frame (a tag-in, a form change), whose undo wiped the header while g_ov_heap stayed set. Every later request then failed (missing textures, display lists into empty
// memory) for the rest of the session. PSPRECOMP_TEXHEAP_LAZY_OLD=1 = with the first request that does not fit.
void make_tex_overflow(uint8_t* rdram, const recomp_context& at, uint32_t size) {
    if (g_ov_heap) return;
    reserve_tex_overflow();
    if (!g_ov_block) return;
    recomp_context c2 = at;
    c2.r[4] = static_cast<int32_t>(g_ov_block); c2.r[5] = static_cast<int32_t>(kOverflowSize); c2.r[6] = static_cast<int32_t>(kVramHeapName); c2.r[7] = 0x40;
    g_orig_heap_init(rdram, &c2);
    g_ov_heap = g_ov_block;
    std::fprintf(stderr, "[MODELS] tag team texture overflow heap %u B at 0x%08X (first request: %u B)\n", kOverflowSize, g_ov_heap, size);
}
void heap_alloc_hook(uint8_t* rdram, recomp_context* ctx) {
    if (g_smallobj_block && static_cast<uint32_t>(ctx->r[4]) == battle_heap() && static_cast<uint32_t>(ctx->r[5]) == kFieldTmpSize) ctx->r[5] = static_cast<int32_t>(kFieldTmpSize + field_tmp_extra());   // (see kFieldTmpSize)
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]), size = static_cast<uint32_t>(ctx->r[5]);
    g_alloc_in_heap = heap; g_alloc_in_size = size;
    if (size >= 0x40000u) dissidia_tagteam_presweep(rdram, ctx);   // tagteam.cpp: the tag battle's leftovers leave the battle heap before the next loading screen's first big block
    hc_selftest(rdram, ctx);   // (PSPRECOMP_HEAPCHECK_SELFTEST=1, once)
    const uint32_t hc_ra = static_cast<uint32_t>(ctx->r[31]);
    char hc_kind = (ctx->r[9] & 0xFF) ? 'T' : 'A';
    if (hc_kind == 'T' && hc_ram(heap) && topdown_would_break(rdram, heap, size, ctx->r[6])) {   // the retail top-down bug (see topdown_would_break)
        static const bool retail = ENV_HOT("PSPRECOMP_HEAP_TOPDOWN_RETAIL") != nullptr;
        static int n = 0;
        if (n++ < 50) std::fprintf(stderr, "[HEAPFIX] top-down allocation of %X B in heap %08X (ra %08X, step '%s'): its top and hint gap are taken, the game's scan would write the new block over a live one%s\n", size, heap, hc_ra, g_tt_step, retail ? " (PSPRECOMP_HEAP_TOPDOWN_RETAIL: left as retail)" : ": made bottom-up");
        if (!retail) { ctx->r[9] = static_cast<int32_t>(static_cast<uint32_t>(ctx->r[9]) & ~0xFFu); hc_kind = 'F'; }
    }
    if (hc_on(heap)) hc_verify(rdram, heap, "before an allocation");
    const recomp_context saved = *ctx;
    static const bool ov_lazy = ENV_HOT("PSPRECOMP_TEXHEAP_LAZY_OLD") != nullptr;
    if (heap == kVramHeap && g_tt_pool_extra && !ov_lazy) make_tex_overflow(rdram, saved, size);
    if (fileheap_watch() && heap == fileheap_watch() && size >= 0x70000u) {   // debug: the block chain before the loading step's 544 KB file read
        const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(heap)); const uint32_t end = h[1];
        std::fprintf(stderr, "[HEAPDUMP] heap %08X end %08X hint %08X chain:", heap, end, h[4]);
        uint32_t p = heap + 20u; for (int n = 0; p != end && n < 3000; n++) { const uint32_t* b = reinterpret_cast<const uint32_t*>(rdram + psp_off(p)); std::fprintf(stderr, " %08X+%X", p, b[2]); if (b[0] <= p) { std::fprintf(stderr, " BAD-NEXT %08X", b[0]); break; } p = b[0]; }
        std::fprintf(stderr, "\n");
    }
    g_orig_heap_alloc(rdram, ctx);
    if (g_pool_block && heap == g_pool_block && ctx->r[2] != 0) pool_touch(static_cast<uint32_t>(ctx->r[2]), size);
    { if (ctx->r[2] != 0) dissidia_rb_heap_block(static_cast<uint32_t>(ctx->r[2]), size); }   // rollback.cpp: its pages are scanned every pass
    if (smallheap_log() && heap == smallheap_log()) std::fprintf(stderr, "[SMALLHEAP] alloc %u -> %08X ra %08X step '%s' frame %llu used 0x%X\n", size, static_cast<uint32_t>(ctx->r[2]), hc_ra, g_tt_step, static_cast<unsigned long long>(g_hc_frame), hw(rdram, heap + 8u));
    if (heap == battle_heap() && ctx->r[2] != 0 && bh_trace()) g_bh[static_cast<uint32_t>(ctx->r[2])] = BhInfo{size, hc_ra, g_tt_step, g_hc_frame};
    if (g_pool_block && heap == g_pool_block && ctx->r[2] != 0) if (const int k = pown_kind(g_tt_step)) {
        const uint32_t p = static_cast<uint32_t>(ctx->r[2]), al = static_cast<int32_t>(saved.r[6]) > 0 ? static_cast<uint32_t>(saved.r[6]) : hw(rdram, heap + 12u);
        const uint32_t hdr = (al && !(al & (al - 1u))) ? p - ((al - 1u + 16u) & ~(al - 1u)) : 0u;
        if (hdr) g_pown[p] = PoolOwn{hdr, hw(rdram, hdr + 8u), al, k, dissidia_tagteam_loading_char(), g_pown_gen};
    } else g_pown.erase(static_cast<uint32_t>(ctx->r[2]));   // (a rollback undid the noted allocation and the address went to somebody else)
    if (pool_leaklog() && g_pool_block && heap == g_pool_block && ctx->r[2] != 0) { uint32_t f[8] = {}; const int nf = psp_dispatch_get_recent_funcs(f, 8); char k[96]; std::snprintf(k, sizeof k, "%s |%08X %08X %08X", g_tt_step ? g_tt_step : "", nf > 0 ? f[nf - 1] : 0u, nf > 1 ? f[nf - 2] : 0u, nf > 2 ? f[nf - 3] : 0u); g_pl[static_cast<uint32_t>(ctx->r[2])] = PlInfo{size, hc_ra, g_pl_battle, k}; }
    if (hc_on(heap) && hc_ram(heap)) { hc_record(heap, hc_kind, 0, size, hc_ra, static_cast<uint32_t>(ctx->r[2])); hc_verify(rdram, heap, "after an allocation"); }
    if (fileheap_watch() && heap == fileheap_watch() && size >= 0x20000u) {
        std::fprintf(stderr, "[FILEHEAP] alloc heap %08X size 0x%X -> %08X stack:", heap, size, static_cast<uint32_t>(ctx->r[2]));
#if !defined(__ANDROID__) && !defined(_WIN32)
        void* bt[32]; const int nb = backtrace(bt, 32); char** sy = backtrace_symbols(bt, nb); for (int i = 1; i < nb && sy; i++) { const char* f = std::strstr(sy[i], "(+"); if (f) std::fprintf(stderr, " %.11s", f + 1); } std::free(sy);
#endif
        std::fprintf(stderr, "\n");
    }
    if (heap == 0x08400000u || (g_vheap_blk && heap == g_vheap_blk)) { static const bool vl = ENV_HOT("PSPRECOMP_VHEAP_LOG") != nullptr; if (vl) std::fprintf(stderr, "[VHEAP] alloc %u -> %08X ra %08X used 0x%X\n", size, static_cast<uint32_t>(ctx->r[2]), hc_ra, hw(rdram, heap + 8u)); if (vl) std::fprintf(stderr, "[VHEAP]   bt%s\n", vheap_bt(rdram, static_cast<uint32_t>(ctx->r[29])).c_str()); }
    if (heap == kVramHeap && dissidia_rb_resim_active()) g_rb_tex_event = true;   // (rollback.cpp diagnostic PSPRECOMP_ROLLBACK_TEXSWAP_DUMP)
    if (heap == kVramHeap && texheap_log()) std::fprintf(stderr, "[TEXHEAP] alloc %u -> vram %08X ra %08X frame %llu%s bt%s\n", size, static_cast<uint32_t>(ctx->r[2]), hc_ra, static_cast<unsigned long long>(g_hc_frame), dissidia_rb_resim_active() ? " RESIM" : "", vheap_bt(rdram, static_cast<uint32_t>(saved.r[29])).c_str());
    if (ctx->r[2] == 0 && size != 0 && g_tt_pool_extra && heap == kVramHeap) {   // the texture heap is full: overflow into RAM
        make_tex_overflow(rdram, saved, size);
        if (g_ov_heap) {
            recomp_context c3 = saved;
            c3.r[4] = static_cast<int32_t>(g_ov_heap);
            g_orig_heap_alloc(rdram, &c3);
            if (texheap_log()) std::fprintf(stderr, "[TEXHEAP] alloc %u -> overflow %08X ra %08X frame %llu%s\n", size, static_cast<uint32_t>(c3.r[2]), hc_ra, static_cast<unsigned long long>(g_hc_frame), dissidia_rb_resim_active() ? " RESIM" : "");
            if (c3.r[2] != 0) { g_tex_last_alloc = static_cast<uint32_t>(c3.r[2]); *ctx = c3; return; }
        }
    }
    if (ctx->r[2] == 0 && size != 0) {
        static int n = 0;
        if (n++ < 100) {
            uint32_t used = 0, end = 0;
            if (psp_guest_ok(heap)) {
                const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(heap));
                end = h[1]; used = h[2];
            }
            std::fprintf(stderr, "[MODELS] heap 0x%08X alloc(%u) FAILED (heap end 0x%08X, used 0x%X)\n", heap, size, end, used);
            if (ENV_HOT("PSPRECOMP_ALLOC_FAIL_RING")) psp_dump_func_ring("alloc failed");
        }
    }
}

// Plausible callers found on the guest stack (return addresses whose previous instruction pair is a jal / jalr): the volatile heap's trace, see PSPRECOMP_VHEAP_LOG.
static std::string vheap_bt(const uint8_t* rdram, uint32_t sp) {
    std::string o; int n = 0;
    for (uint32_t a = sp; a < sp + 0x400u && n < 7; a += 4u) {
        const uint32_t v = hw(rdram, a);
        if (v < 0x08804048u || v >= 0x0A000000u || (v & 3u)) continue;
        const uint32_t w = hw(rdram, v - 8u);
        if ((w >> 26) == 3u || ((w >> 26) == 0u && (w & 0x3Fu) == 9u)) { char b[16]; std::snprintf(b, sizeof b, " %08X", v); o += b; n++; }
    }
    return o;
}
// PSPRECOMP_VHEAP_LOG=1: trace the callers of the volatile heap's loaders / unloaders (who loads, who releases).
constexpr uint32_t kVTrace[] = {0x088FE944u, 0x088FE9ACu, 0x088FE9CCu, 0x088FE9E8u};   // the pack load / release wrappers
FuncPtr g_vtrace_orig[4] = {};
template <int N> void vtrace_hook(uint8_t* rdram, recomp_context* ctx) {
    std::fprintf(stderr, "[VHEAP] call %08X a0 %08X a1 %08X a2 %08X bt%s\n", kVTrace[N], static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[6]), vheap_bt(rdram, static_cast<uint32_t>(ctx->r[29])).c_str());
    g_vtrace_orig[N](rdram, ctx);
}
template <int N> void vtrace_install() {
    if ((g_vtrace_orig[N] = psp_dispatch_probe_lookup(kVTrace[N]))) psp_dispatch_register(kVTrace[N], vtrace_hook<N>);
}
// debug (PSPRECOMP_TEXHEAP_LOG): FUN_0886A6A4(part), the model part's GE build step: +0x90 bit 0x40 = tried this frame,
// 0x20 = built. Logged when it builds or the bit changes, with how the flag's line was last written or undone
// (rollback.cpp dissidia_rb_line_desc).
FuncPtr g_orig_mbuild = nullptr;
uint32_t g_tex_last_alloc = 0;   // (debug) the newest overflow texture block
void mbuild_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t o = static_cast<uint32_t>(ctx->r[4]);
    const bool okp = psp_guest_ok(o);
    const uint32_t f0 = okp ? hw(rdram, o + 0x90u) : 0u, p84 = okp ? hw(rdram, o + 0x84u) : 0u;
    g_orig_mbuild(rdram, ctx);
    const uint32_t f1 = okp ? hw(rdram, o + 0x90u) : 0u;
    if (!okp || ((f0 & 0x20u) && f1 == f0)) return;
    static int n = 0; if (n++ > 4000) return;
    char d[160]; dissidia_rb_line_desc(o + 0x90u, d, sizeof d);
    std::fprintf(stderr, "[MBUILD] part %08X (+84 %08X) flags %08X -> %08X frame %llu%s | flag line %s\n", o, p84, f0, f1, static_cast<unsigned long long>(g_hc_frame), dissidia_rb_resim_active() ? " RESIM" : "", d);
    if ((f1 & 0x20u) && !(f0 & 0x20u) && g_tex_last_alloc) { std::fprintf(stderr, "[MBUILD]   newest overflow block %08X +3980:", g_tex_last_alloc); for (uint32_t k = 0; k < 12; k++) std::fprintf(stderr, " %08X", hw(rdram, g_tex_last_alloc + 0x3980u + k * 4u)); std::fprintf(stderr, "\n"); }
}
// FUN_0885C538(heap, ptr, align, ...): the game's generic heap free.
// debug (PSPRECOMP_FILEHEAP_LOG=<hex heap object>): allocations / frees on that heap, and frees of pointers inside its range on ANY heap
uint32_t fileheap_watch() { static const uint32_t h = ENV_HOT("PSPRECOMP_FILEHEAP_LOG") ? static_cast<uint32_t>(std::strtoul(ENV_HOT("PSPRECOMP_FILEHEAP_LOG"), nullptr, 16)) : 0u; return h; }
void heap_free_hook(uint8_t* rdram, recomp_context* ctx) {
    if (smallheap_log() && static_cast<uint32_t>(ctx->r[4]) == smallheap_log()) std::fprintf(stderr, "[SMALLHEAP] free %08X ra %08X step '%s' frame %llu\n", static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[31]), g_tt_step, static_cast<unsigned long long>(g_hc_frame));
    if (static_cast<uint32_t>(ctx->r[4]) == battle_heap() && bh_trace()) g_bh.erase(static_cast<uint32_t>(ctx->r[5]));
    if (const uint32_t w = fileheap_watch()) { const uint32_t hp = static_cast<uint32_t>(ctx->r[4]), p = static_cast<uint32_t>(ctx->r[5]); if (hp == w && (p == 0x08F05700u || p == 0x08F05710u || p == 0x08F05740u)) { static int n = 0; if (n++ < 600) std::fprintf(stderr, "[FILEHEAP] free heap %08X ptr %08X ra %08X\n", hp, p, static_cast<uint32_t>(ctx->r[31])); } }
    if ((static_cast<uint32_t>(ctx->r[4]) == kVramHeap || in_overflow(static_cast<uint32_t>(ctx->r[5]))) && texheap_log()) std::fprintf(stderr, "[TEXHEAP] free %08X (%s, heap %08X) ra %08X frame %llu%s bt%s\n", static_cast<uint32_t>(ctx->r[5]), in_overflow(static_cast<uint32_t>(ctx->r[5])) ? "overflow" : "vram", static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[31]), static_cast<unsigned long long>(g_hc_frame), dissidia_rb_resim_active() ? " RESIM" : "", vheap_bt(rdram, static_cast<uint32_t>(ctx->r[29])).c_str());
    if (static_cast<uint32_t>(ctx->r[4]) == kVramHeap && in_overflow(static_cast<uint32_t>(ctx->r[5]))) ctx->r[4] = static_cast<int32_t>(g_ov_heap);
    const uint32_t fheap = static_cast<uint32_t>(ctx->r[4]), fptr = static_cast<uint32_t>(ctx->r[5]);
    if (hc_on(fheap) && hc_ram(fheap) && hw(rdram, fheap + 36u) == 0x089C8E28u) {
        hc_verify(rdram, fheap, "before a free");
        const uint32_t al = static_cast<int32_t>(ctx->r[6]) > 0 ? static_cast<uint32_t>(ctx->r[6]) : hw(rdram, fheap + 12u), blk = fptr - ((al - 1u + 16u) & ~(al - 1u));
        hc_record(fheap, 'R', fptr, hc_ram(blk) ? hw(rdram, blk + 8u) : 0u, static_cast<uint32_t>(ctx->r[31]), blk);
        if (!hc_in_chain(rdram, fheap, blk)) { static int n = 0; if (n++ < 40) { std::fprintf(stderr, "[HEAPCHECK] f%llu free of %08X (block %08X) that is NOT in heap %08X's chain (double free / another heap's block), ra %08X step '%s'; the heap's last operations:\n", static_cast<unsigned long long>(g_hc_frame), fptr, blk, fheap, static_cast<uint32_t>(ctx->r[31]), g_tt_step); hc_dump_ring(fheap); } }
    }
    if (fheap == 0x08400000u || (g_vheap_blk && fheap == g_vheap_blk)) { static const bool vl = ENV_HOT("PSPRECOMP_VHEAP_LOG") != nullptr; if (vl) std::fprintf(stderr, "[VHEAP] free %08X ra %08X\n", fptr, static_cast<uint32_t>(ctx->r[31])); if (vl) std::fprintf(stderr, "[VHEAP]   bt%s\n", vheap_bt(rdram, static_cast<uint32_t>(ctx->r[29])).c_str()); }
    g_orig_heap_free(rdram, ctx);
    if (pool_leaklog() && g_pool_block && fheap == g_pool_block) g_pl.erase(fptr);
    if (g_pool_block && fheap == g_pool_block) g_pown.erase(fptr);
    if (hc_on(fheap)) hc_verify(rdram, fheap, "after a free");
    dissidia_tagteam_after_free(rdram, ctx, fheap, fptr);
}

// ---- Effect pool (EFFECT_ALLOCATOR) ----
// FUN_088A5054 at boot: sceKernelAllocMemoryBlock("EFFECT_ALLOCATOR", 0, 0x3DD000), then FUN_08867310(heap 0x09B4D420,
// base, 0x3DD000, 0x40) makes it the handle heap that every character's effect package (objx effe: FEP + FEPA) and the
// effect instances are allocated from (FUN_088673CC(heap, size) -> handle id, 0 = out of memory). Retail sizes it for
// two retail fighters; big modded or extra characters run it out. PSPRECOMP_EFFECT_POOL_EXTRA (bytes, 0 = retail) is
// bump-allocated right behind it.
//
// Tag team takes all region 1 has left. The extension MUST be contiguous with the retail block.
constexpr uint32_t kFxHeap = 0x09B4D420u;
constexpr uint32_t kSndHeap = 0x09B4CF80u;   // the sound manager's handle heap (same allocator)
int hh_idx(uint32_t heap) { return heap == kFxHeap ? 0 : heap == kSndHeap ? 1 : -1; }
const char* hh_name(uint32_t heap) { return heap == kFxHeap ? "fx" : "snd"; }
uint32_t g_fx_extra = 0x300000u; bool g_fx_extra_forced = false;
FuncPtr g_orig_fx_heap_init = nullptr, g_orig_fx_alloc = nullptr;
// ---- Handle heap bridge into region 2 ---- Region 1 is full, so a locked, never-freed "gap" block spans from a pool's
// end to a free block in region 2. The allocator follows the block list, so it works on both parts and no block crosses
// the gap.
//
// PSPRECOMP_FX_BRIDGE / PSPRECOMP_SND_BRIDGE=<bytes> (0 = off) force the sizes.
uint32_t g_gap_id[2] = {0, 0}, g_gap_blk[2] = {0, 0}, g_bridge_size[2] = {0, 0};
uint32_t bridge_env(const char* n, uint32_t def) { const char* e = std::getenv(n); return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) & ~0xFFu : def; }
uint32_t bridge_want(uint32_t heap) {
    if (!g_tt_pool_extra) return 0;
    const uint32_t keep = rd256(kObjdataTagSize) + 0x10000u, free2 = psp_kmem_free_region(2);
    const uint32_t avail = free2 > keep ? (free2 - keep) & ~0xFFFu : 0u;
    uint32_t want = heap == kSndHeap ? bridge_env("PSPRECOMP_SND_BRIDGE", 0x80000u) : bridge_env("PSPRECOMP_FX_BRIDGE", avail);
    if (want > avail) want = avail;
    return want >= 0x40000u ? want : 0u;   // not worth a gap below 256 KB
}
// after the heap's init over [base, base + size - H): the gap block at base + size - H, then the region 2 block
void hh_bridge(uint8_t* rdram, uint32_t heap, uint32_t gap_hdr, uint32_t ext, uint32_t ext_size) {
    const int hi = hh_idx(heap); const uint32_t H = 64u;
    uint32_t last = 0, n = 0; for (uint32_t b = MEM_W(rdram, heap + 12u); b && n < 100000; ++n, b = MEM_W(rdram, b + 16u)) last = b;
    if (!last || ext <= gap_hdr + H) return;
    const uint32_t id = MEM_W(rdram, heap + 16u); MEM_W_WRITE(rdram, heap + 16u, id + 1u);
    MEM_W_WRITE(rdram, gap_hdr, id); MEM_W_WRITE(rdram, gap_hdr + 4u, ext - gap_hdr - H); MEM_W_WRITE(rdram, gap_hdr + 8u, 1u);
    MEM_W_WRITE(rdram, gap_hdr + 12u, last); MEM_W_WRITE(rdram, gap_hdr + 16u, ext);
    MEM_W_WRITE(rdram, last + 16u, gap_hdr);
    MEM_W_WRITE(rdram, ext, 0u); MEM_W_WRITE(rdram, ext + 4u, ext_size - H); MEM_W_WRITE(rdram, ext + 8u, 0u); MEM_W_WRITE(rdram, ext + 12u, gap_hdr); MEM_W_WRITE(rdram, ext + 16u, 0u);
    g_gap_id[hi] = id; g_gap_blk[hi] = gap_hdr; g_bridge_size[hi] = ext_size;
    std::fprintf(stderr, "[HHEAP] %s heap bridged into region 2: gap block #%u at 0x%08X (locked, %u B), free block 0x%08X %u B\n", hh_name(heap), id, gap_hdr, ext - gap_hdr - H, ext, ext_size - H);
}
void fx_heap_init_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]), base = static_cast<uint32_t>(ctx->r[5]);
    const uint32_t size = static_cast<uint32_t>(ctx->r[6]);
    if (heap == kSndHeap && static_cast<uint32_t>(ctx->r[7]) == 0x40u && !g_gap_blk[1] && base < PSP_HI_RAM_BASE) {   // (a high-RAM sound heap needs no bridge)
        if (const uint32_t want = bridge_want(heap)) if (const uint32_t ext = psp_kmem_bump_alloc_named_r2(want, "SOUND_HEAP (region 2 part)")) {
            ctx->r[6] = static_cast<int32_t>(size - 64u);
            g_orig_fx_heap_init(rdram, ctx);
            hh_bridge(rdram, heap, base + size - 64u, ext, want);
            return;
        }
    }
    if (heap == kFxHeap && (size == kFxRetail || (g_emd && size == kEmdFx)) && (g_fx_extra || g_tt_pool_extra)) {
        uint32_t extra = (g_fx_extra + 0xFFu) & ~0xFFu;
        const uint32_t free1 = psp_kmem_free_region(1), keep = dissidia_tagteam_soundheap_pending() + (g_emd ? 0x100000u : kFxMargin);   // (Emendatus loads its code into region 1 later)
        // a big prescanned model's file heap, still to come (reserved at the first file request), keeps its room
        const uint32_t wm_keep = (g_staging != kRetailStaging && g_wm_block == 0) ? rd256(wm_total_for(g_staging)) : 0u;
        if (g_tt_pool_extra && !g_fx_extra_forced) extra = free1 > keep + wm_keep ? (free1 - keep - wm_keep) & ~0xFFu : 0u;   // tag team: fill region 1
        if (extra > free1) { std::fprintf(stderr, "[FXPOOL] effect pool extension %u B does not fit region 1 (%u B left): %u B\n", extra, free1, free1 & ~0xFFu); extra = free1 & ~0xFFu; }
        const uint32_t ext = extra ? psp_kmem_bump_alloc_named(extra, "EFFECT_ALLOCATOR (extension)") : 0u;
        if (ext && ext == base + size) {
            ctx->r[6] = static_cast<int32_t>(size + extra);
            std::fprintf(stderr, "[FXPOOL] effect pool 0x%08X: %u B (retail %u B + %u B)\n", base, size + extra, size, extra);
            if (const uint32_t want = bridge_want(heap)) if (const uint32_t ext2 = psp_kmem_bump_alloc_named_r2(want, "EFFECT_ALLOCATOR (region 2 part)")) {
                const uint32_t total = size + extra;
                ctx->r[6] = static_cast<int32_t>(total - 64u);
                g_orig_fx_heap_init(rdram, ctx);
                hh_bridge(rdram, heap, base + total - 64u, ext2, want);
                return;
            }
        } else {
            std::fprintf(stderr, "[FXPOOL] effect pool NOT extended: extension at 0x%08X, pool ends 0x%08X\n", ext, base + size);
        }
    }
    g_orig_fx_heap_init(rdram, ctx);
}
// ---- Effect engine heap ----
// FUN_08941388 at boot: FUN_08970F2C(heap, base, 0x40000, 0x1000 entries), the heap every playing effect's instance and
// elements come from (FUN_08971134, 0 = full: the effect or the element is dropped without a word). 256 KB are full within
// a minute of a 3v3, at other times on each copy (every player has their own local effects), and shots live on their
// effect. A block of 1 MB in GE window B (the rollback netcode tracks it) with more entries (< 0x8000: a short) replaces it.
// PSPRECOMP_FXHEAP_OLD=1: retail. PSPRECOMP_TEST_FXHEAP_FILL=<bytes>: a block of that size stays in use (test).
constexpr uint32_t kFxEngineHeap = 0x40000u, kFxEngineEntries = 0x1000u, kFxEngineHeapNew = 0x100000u;
FuncPtr g_orig_fxe_init = nullptr, g_orig_fxe_alloc = nullptr;
uint32_t g_fxengine_block = 0;
void fxe_init_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]);
    const bool engine = static_cast<uint32_t>(ctx->r[6]) == kFxEngineHeap && static_cast<uint32_t>(ctx->r[7]) == kFxEngineEntries;
    if (engine && !ENV_HOT("PSPRECOMP_FXHEAP_OLD")) {
        static const uint32_t block = track(psp_kmem_bump_alloc_xhi(kFxEngineHeapNew, "EFFECT_ENGINE_HEAP", true, true), kFxEngineHeapNew);   // (once: a later init uses it again)
        if ((g_fxengine_block = block)) { ctx->r[5] = static_cast<int32_t>(block); ctx->r[6] = static_cast<int32_t>(kFxEngineHeapNew); ctx->r[7] = 0x4000; }
        else std::fprintf(stderr, "[FXHEAP] no room for the bigger effect engine heap: retail size\n");
    }
    g_orig_fxe_init(rdram, ctx);
    if (!engine) return;
    std::fprintf(stderr, "[FXHEAP] effect engine heap 0x%08X: %u B at 0x%08X\n", heap, MEM_W(rdram, heap + 20u), MEM_W(rdram, heap + 24u));
    if (const char* e = ENV_HOT("PSPRECOMP_TEST_FXHEAP_FILL")) {
        recomp_context c = *ctx; c.r[4] = static_cast<int32_t>(heap); c.r[5] = static_cast<int32_t>(std::strtoul(e, nullptr, 0)); c.r[6] = 0; c.r[7] = 1;
        g_orig_fxe_alloc(rdram, &c);
        std::fprintf(stderr, "[FXHEAP] test: %u B filled\n", MEM_W(rdram, heap + 16u));
    }
}
void fxe_alloc_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]), size = static_cast<uint32_t>(ctx->r[5]);
    g_orig_fxe_alloc(rdram, ctx);
    static uint32_t fails = 0;
    if (!ctx->r[2] && ++fails <= 20) std::fprintf(stderr, "[FXHEAP] full: %u B refused, %u of %u B used (an effect is dropped)\n", size, MEM_W(rdram, heap + 16u), MEM_W(rdram, heap + 20u));
}
// walk the block list (heap+12: first block {id(0 = free), size, ?, prev, next}) for the free total
void fx_pool_free(const uint8_t* rdram, uint32_t* total, uint32_t* free_b, uint32_t* largest, uint32_t heap = kFxHeap) {
    uint32_t n = 0; *total = *free_b = *largest = 0;
    const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(heap));
    const int hi = hh_idx(heap);
    *total = h[1] + (hi >= 0 ? g_bridge_size[hi] : 0u);
    for (uint32_t b = h[3]; b && n < 100000; ++n) {
        const uint32_t* bk = reinterpret_cast<const uint32_t*>(rdram + psp_off(b));
        if (bk[0] == 0) { *free_b += bk[1]; *largest = std::max(*largest, bk[1]); }
        b = bk[4];
    }
}
uint32_t g_fx_fail_total = 0;
// ---- Handle heap instrumentation (PSPRECOMP_HHEAP_LOG=1): every allocation / free / compaction of the effect pool and the sound heap ----
// The two heaps share the allocator: FUN_08867310 init, FUN_088673CC alloc (first fit, id from heap+16), FUN_088674AC
// free (merges), FUN_088676B4 lock (+8 = 1), FUN_08867718 unlock, FUN_08867590 compaction (unlocked blocks slide down).
//
// Block header (64 B aligned): {id (0 = free), data size, locked, prev, next}; heap: {base, size, align, first block,
// next id}.
}  // namespace
int dissidia_tagteam_loading_char();   // tagteam.cpp: the character load_character is loading now (0 = none)
namespace {
bool hh_log() { static const bool v = ENV_HOT("PSPRECOMP_HHEAP_LOG") != nullptr; return v; }
struct HhOwner { uint32_t size, ra; int ch; };
std::vector<std::pair<uint32_t, HhOwner>> g_hh_own[2];   // per heap: id -> who allocated it
HhOwner* hh_owner(int hi, uint32_t id) { for (auto& e : g_hh_own[hi]) if (e.first == id) return &e.second; return nullptr; }
uint32_t hh_block(const uint8_t* rdram, uint32_t heap, uint32_t id) {
    const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(heap)); uint32_t n = 0;
    for (uint32_t b = h[3]; b && n < 100000; ++n) { const uint32_t* bk = reinterpret_cast<const uint32_t*>(rdram + psp_off(b)); if (bk[0] == id) return b; b = bk[4]; }
    return 0;
}
void hh_dump(const uint8_t* rdram, uint32_t heap, const char* tag) {
    const int hi = hh_idx(heap); if (hi < 0) return;
    const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(heap)); uint32_t n = 0;
    std::string line; char b[96];
    for (uint32_t blk = h[3]; blk && n < 100000; ++n) {
        const uint32_t* bk = reinterpret_cast<const uint32_t*>(rdram + psp_off(blk));
        if (bk[0] == 0) std::snprintf(b, sizeof b, " [%08X FREE %u]", blk, bk[1]);
        else { const HhOwner* o = hh_owner(hi, bk[0]); std::snprintf(b, sizeof b, " [%08X #%u %u%s c%d ra%08X]", blk, bk[0], bk[1], bk[2] ? " L" : "", o ? o->ch : -1, o ? o->ra : 0u); }
        line += b; blk = bk[4];
    }
    std::fprintf(stderr, "[HHEAP] %s blocks %s:%s\n", hh_name(heap), tag ? tag : "", line.c_str());
}
FuncPtr g_orig_hh_free = nullptr, g_orig_hh_compact = nullptr;
void hh_free_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]), id = static_cast<uint32_t>(ctx->r[5]);
    const int hi = hh_idx(heap);
    if (hi >= 0 && hh_log()) {
        const uint32_t blk = hh_block(rdram, heap, id); const HhOwner* o = hh_owner(hi, id);
        const uint32_t caller = MEM_W(rdram, ctx->r[29] + 0);
        std::fprintf(stderr, "[HHEAP] %s free #%u blk %08X size %u (alloc c%d ra %08X) ra %08X/%08X loading c%d\n", hh_name(heap), id, blk,
                     blk ? MEM_W(rdram, blk + 4) : 0u, o ? o->ch : -1, o ? o->ra : 0u, static_cast<uint32_t>(ctx->r[31]), caller, dissidia_tagteam_loading_char());
    }
    g_orig_hh_free(rdram, ctx);
    if (hi >= 0) { auto& v = g_hh_own[hi]; for (size_t i = 0; i < v.size(); i++) if (v[i].first == id) { v.erase(v.begin() + static_cast<long>(i)); break; } }
}
// ---- The sound system's bank registry ---- FUN_088A0DBC -> FUN_088A0EEC: 32 entries of 48 B at *0x089D6C80. A
// matching name gets refcount (+40) + 1 (old data stays), else a free entry (+0 == -1) is filled; -1 = full.
// FUN_088A0DFC releases, freed at 0. PSPRECOMP_SNDREG_LOG=1 (or PSPRECOMP_HHEAP_LOG) logs every call.
bool sndreg_log() { static const bool v = ENV_HOT("PSPRECOMP_SNDREG_LOG") || ENV_HOT("PSPRECOMP_HHEAP_LOG"); return v; }
FuncPtr g_orig_sndreg = nullptr, g_orig_sndunreg = nullptr;
std::string guest_str(const uint8_t* rdram, uint32_t a, size_t n = 40) { std::string r; if (!psp_guest_ok(a)) return r; for (size_t i = 0; i < n; i++) { const char c = static_cast<char>(rdram[psp_off((a + i))]); if (!c) break; r += (c >= 32 && c < 127) ? c : '?'; } return r; }
int sndreg_used(uint8_t* rdram, uint32_t sys) { int u = 0; for (uint32_t i = 0; i < 32; i++) if (MEM_W(rdram, sys + 48u * i) != -1) u++; return u; }
void sndreg_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t sys = static_cast<uint32_t>(ctx->r[4]), req = static_cast<uint32_t>(ctx->r[5]);
    const std::string name = guest_str(rdram, static_cast<uint32_t>(MEM_W(rdram, req + 4u)));
    const uint32_t data = static_cast<uint32_t>(MEM_W(rdram, req + 8u)), size = static_cast<uint32_t>(MEM_W(rdram, req + 12u));
    g_orig_sndreg(rdram, ctx);
    if (sndreg_log()) { const int idx = ctx->r[2];
        std::fprintf(stderr, "[SNDREG] register '%s' data %08X size %u -> #%d (refs %d, entry data %08X) loading c%d, %d of 32 used\n", name.c_str(), data, size, idx,
                     idx >= 0 ? MEM_W(rdram, sys + 48u * static_cast<uint32_t>(idx) + 40u) : 0, idx >= 0 ? static_cast<uint32_t>(MEM_W(rdram, sys + 48u * static_cast<uint32_t>(idx) + 4u)) : 0u,
                     dissidia_tagteam_loading_char(), sndreg_used(rdram, sys)); }
}
void sndunreg_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t sys = static_cast<uint32_t>(ctx->r[4]), idx = static_cast<uint32_t>(ctx->r[5]);
    const int refs = idx < 32u ? MEM_W(rdram, sys + 48u * idx + 40u) : -99;
    g_orig_sndunreg(rdram, ctx);
    if (sndreg_log()) std::fprintf(stderr, "[SNDREG] unregister #%d (refs %d -> %d), %d of 32 used\n", static_cast<int>(idx), refs, idx < 32u ? MEM_W(rdram, sys + 48u * idx + 40u) : -99, sndreg_used(rdram, sys));
}
// FUN_0883EBE4(holder): binds an effect pack (holder +32 = pool handle) to the effect manager, instance -> holder +40. Logged with the registry.
FuncPtr g_orig_fxbind = nullptr;
void fxbind_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t hold = static_cast<uint32_t>(ctx->r[4]); const uint32_t h = static_cast<uint32_t>(MEM_W(rdram, hold + 32u)), old = static_cast<uint32_t>(MEM_W(rdram, hold + 40u));
    g_orig_fxbind(rdram, ctx);
    // Always logged: a pack that is not bound has neither. inst = one of 45 records of 0x68 B at 0x08BFDC74 (+0x64
    // used, 0 = none free or bad data), its first word the effect engine's bank (-1 = refused).
    if (const uint32_t inst = static_cast<uint32_t>(MEM_W(rdram, hold + 40u)); h && (!inst || MEM_W(rdram, inst) == -1)) {
        int used = 0; for (uint32_t i = 0; i < 45u; i++) used += rdram[psp_off(0x08BFDC74u + 0x68u * i + 100u)] == 1;
        static int nf = 0; if (nf++ < 100) std::fprintf(stderr, "[FXPOOL] effect pack NOT bound: holder %08X handle %u loading c%d record %08X bank %08X (%d of 45 records used)\n", hold, h, dissidia_tagteam_loading_char(), inst, inst ? static_cast<uint32_t>(MEM_W(rdram, inst)) : 0u, used);
    }
    if (sndreg_log()) { const int hi = 0; const HhOwner* o = h ? hh_owner(hi, h) : nullptr; static int n = 0;
        if (n++ < 400) std::fprintf(stderr, "[FXBIND] holder %08X pack handle %u (alloc c%d) instance %08X -> %08X%s\n", hold, h, o ? o->ch : -1, old, static_cast<uint32_t>(MEM_W(rdram, hold + 40u)), old ? " (BOUND AGAIN)" : ""); }
}
void hh_compact_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]);
    uint32_t t0, f0, l0; if (hh_log()) fx_pool_free(rdram, &t0, &f0, &l0, heap);
    const uint32_t ra = static_cast<uint32_t>(ctx->r[31]), caller = MEM_W(rdram, ctx->r[29] + 0);
    g_orig_hh_compact(rdram, ctx);
    if (hh_log()) { uint32_t t1, f1, l1; fx_pool_free(rdram, &t1, &f1, &l1, heap);
        static int n = 0; if (n++ < 200) std::fprintf(stderr, "[HHEAP] %s compaction (ra %08X/%08X): largest %u -> %u of %u free\n", heap == kFxHeap ? "fx" : heap == kSndHeap ? "snd" : "?", ra, caller, l0, l1, f1); }
}
// Tag team: the pool fragments as characters come and go, so every character pack is allocated in a slot of one size
// (largest retail pack, 1172176 B, rounded up). Packs outside the window keep their size; a padded request that does
// not fit is retried exact. PSPRECOMP_FX_PACK_SLOT=<bytes> (0 = off).
uint32_t fx_pack_slot() { static const uint32_t v = [] { const char* e = ENV_HOT("PSPRECOMP_FX_PACK_SLOT"); return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) : 0x120000u; }(); return v; }
// Top-down allocation (mirror of FUN_088673CC): the highest free block that holds `size`, carved from its end. Same
// header and handle ids (heap+16), so the game's free / lock / compaction work unchanged. Returns the handle id, 0 = no
// room.
uint32_t hh_alloc_top(uint8_t* rdram, uint32_t heap, uint32_t size) {
    const uint32_t al = MEM_W(rdram, heap + 8u); if (!al || !size) return 0;
    auto rnd = [&](uint32_t v) { return (v + al - 1u) / al * al; };
    const uint32_t H = rnd(20u), N = rnd(size);
    uint32_t pick = 0, n = 0;
    for (uint32_t b = MEM_W(rdram, heap + 12u); b && n < 100000; ++n, b = MEM_W(rdram, b + 16u))
        if (MEM_W(rdram, b) == 0 && MEM_W(rdram, b + 4u) >= N) pick = b;
    if (!pick) return 0;
    const uint32_t id = MEM_W(rdram, heap + 16u); MEM_W_WRITE(rdram, heap + 16u, id + 1u);
    const uint32_t S = MEM_W(rdram, pick + 4u);
    if (S <= H + N) { MEM_W_WRITE(rdram, pick, id); return id; }   // too small to split: the whole block (as retail does)
    const uint32_t rem = S - H - N, u = pick + H + rem, nx = MEM_W(rdram, pick + 16u);
    MEM_W_WRITE(rdram, u, id); MEM_W_WRITE(rdram, u + 4u, N); MEM_W_WRITE(rdram, u + 8u, 0u); MEM_W_WRITE(rdram, u + 12u, pick); MEM_W_WRITE(rdram, u + 16u, nx);
    if (nx) MEM_W_WRITE(rdram, nx + 12u, u);
    MEM_W_WRITE(rdram, pick + 4u, rem); MEM_W_WRITE(rdram, pick + 16u, u);
    return id;
}
// Tag team placement: character packs take the lowest slot-sized hole and smaller allocations the highest hole that
// fits, so the two grow toward each other and a freed slot stays whole. PSPRECOMP_FX_SMALL_TOP=0: first fit for all.
bool fx_small_top() { static const bool v = [] { const char* e = ENV_HOT("PSPRECOMP_FX_SMALL_TOP"); return !e || std::atoi(e) != 0; }(); return v; }
void fx_alloc_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t heap = static_cast<uint32_t>(ctx->r[4]), size = static_cast<uint32_t>(ctx->r[5]);
    const uint32_t slot = fx_pack_slot();
    bool done = false;
    if (heap == kFxHeap && g_tt_pool_extra && slot && size >= 0xE0000u && size < slot) {
        const recomp_context sv = *ctx;
        ctx->r[5] = static_cast<int32_t>(slot);
        g_orig_fx_alloc(rdram, ctx);
        ctx->r[5] = sv.r[5];
        if (ctx->r[2] != 0) { done = true; static int n = 0; if (n++ < 40) std::fprintf(stderr, "[FXPOOL] effect pack alloc(%u) in a %u B slot -> id %d\n", size, slot, ctx->r[2]); }
        else { const int32_t keep_ra = ctx->r[31]; *ctx = sv; ctx->r[31] = keep_ra; }   // no slot free: the exact size
    }
    // The sound heap the same way: a character's two big blocks (~360 KB + 250-300 KB) from the bottom, the 1.6 KB
    // block between them and the 52-60 KB assist voice banks (voice_banks_load) from the top, so a departed character
    // leaves one ~650 KB hole.
    static const bool snd_top = [] { const char* e = ENV_HOT("PSPRECOMP_SND_SMALL_TOP"); return !e || std::atoi(e) != 0; }();
    if (!done && heap == kSndHeap && g_tt_pool_extra && snd_top && size && size < 0x20000u) {
        if (const uint32_t id = hh_alloc_top(rdram, heap, size)) { ctx->r[2] = static_cast<int32_t>(id); done = true; }
    }
    if (!done && heap == kFxHeap && g_tt_pool_extra && fx_small_top() && size && size < 0xE0000u) {
        if (const uint32_t id = hh_alloc_top(rdram, heap, size)) { ctx->r[2] = static_cast<int32_t>(id); done = true; }
    }
    if (!done) g_orig_fx_alloc(rdram, ctx);
    if (const int hi = hh_idx(heap); hi >= 0 && ctx->r[2] != 0) {
        const uint32_t id = static_cast<uint32_t>(ctx->r[2]), caller = MEM_W(rdram, ctx->r[29] + 0);
        g_hh_own[hi].push_back({id, HhOwner{size, caller, dissidia_tagteam_loading_char()}});
        if (hh_log()) { uint32_t t, f, l; fx_pool_free(rdram, &t, &f, &l, heap);
            std::fprintf(stderr, "[HHEAP] %s alloc(%u) -> #%u blk %08X ra %08X/%08X loading c%d (free %u largest %u)\n", hh_name(heap), size, id, hh_block(rdram, heap, id),
                         static_cast<uint32_t>(ctx->r[31]), caller, dissidia_tagteam_loading_char(), f, l); }
    }
    // an allocation that is huge, leaves under 1 MB free, or gets an id another live block already has is logged with
    // its caller and the chain (always on, rare).
    if (heap == kSndHeap && size && ctx->r[2] != 0) {
        const uint32_t id = static_cast<uint32_t>(ctx->r[2]); uint32_t t, f, l; fx_pool_free(rdram, &t, &f, &l, heap);
        int same = 0; for (uint32_t b = MEM_W(rdram, heap + 12u), n = 0; b && n < 100000; ++n, b = MEM_W(rdram, b + 16u)) if (MEM_W(rdram, b) == id) same++;
        static int nb = 0, nd = 0;
        if ((size >= 0x100000u || f < 0x100000u) && nb++ < 20) { std::fprintf(stderr, "[SNDHEAP] alloc(%u) -> #%u blk %08X: %u B free after (largest %u), caller %08X ra %08X, loading c%d\n", size, id, hh_block(rdram, heap, id), f, l, MEM_W(rdram, ctx->r[29] + 0), static_cast<uint32_t>(ctx->r[31]), dissidia_tagteam_loading_char()); if (nb <= 3) hh_dump(rdram, heap, "after a big / last alloc"); }
        if (same > 1 && nd++ < 20) { std::fprintf(stderr, "[SNDHEAP] DUP id #%u: %d live blocks carry it (next id word %u), alloc(%u) caller %08X\n", id, same, MEM_W(rdram, heap + 16u), size, MEM_W(rdram, ctx->r[29] + 0)); if (nd <= 3) hh_dump(rdram, heap, "duplicate id"); }
    }
    if (heap == kFxHeap && size && ctx->r[2] != 0) {
        const uint32_t id = static_cast<uint32_t>(ctx->r[2]); int same = 0; static int nd = 0;
        for (uint32_t b = MEM_W(rdram, heap + 12u), n = 0; b && n < 100000; ++n, b = MEM_W(rdram, b + 16u)) if (MEM_W(rdram, b) == id) same++;
        if (same > 1 && nd++ < 20) std::fprintf(stderr, "[FXHEAP] DUP id #%u: %d live blocks carry it (next id word %u), alloc(%u) caller %08X\n", id, same, MEM_W(rdram, heap + 16u), size, MEM_W(rdram, ctx->r[29] + 0));
    }
    if (heap == kSndHeap && size && ctx->r[2] == 0) {
        static int nsf = 0; uint32_t t, f, l; fx_pool_free(rdram, &t, &f, &l, heap);
        if (nsf++ < 50) std::fprintf(stderr, "[SNDHEAP] sound heap alloc(%u) FAILED: heap %u B, free %u B, largest free %u B (caller %08X, loading c%d)\n", size, t, f, l, MEM_W(rdram, ctx->r[29] + 0), dissidia_tagteam_loading_char());
        if (hh_log()) hh_dump(rdram, heap, "at the failure");
    }
    if (heap != kFxHeap || size == 0) return;
    static int nfail = 0, nbig = 0;
    if (ctx->r[2] == 0) {
        g_fx_fail_total++;
        if (nfail++ < 50) {
            uint32_t total, free_b, largest; fx_pool_free(rdram, &total, &free_b, &largest);
            std::fprintf(stderr, "[FXPOOL] effect pool alloc(%u) FAILED: pool %u B, free %u B, largest free %u B\n",
                         size, total, free_b, largest);
        }
        if (hh_log()) hh_dump(rdram, heap, "at the failure");
    } else if (size >= 0x40000u && nbig++ < 40) {
        std::fprintf(stderr, "[FXPOOL] effect pool alloc(%u) -> id %d\n", size, ctx->r[2]);
    }
}

// The effect allocator is the last big host-heap block requested at boot: print the final layout after it.
void partition_alloc_observer(const char* name, uint32_t, uint32_t) {
    if (name && std::strcmp(name, "EFFECT_ALLOCATOR") == 0) psp_kmem_log_layout("final, after the effect allocator");
}

}  // namespace

// hooks_io.cpp (largest model override) and PSPRECOMP_MODEL_BUDGET. Returns the budget in effect.
// The model staging budget (the largest model file the game can load, retail 0x264000), after the mods prescan: tagteam.cpp sizes its staging heap
// for mid-battle character loads from it (a 3.9 MB NT Lightning GMO did not fit the retail-sized 2.6 MB heap: tag-ins / FFA extras failed to load).
uint32_t dissidia_model_staging_budget() { prescan_mods_for_budget(); return g_staging; }
uint32_t dissidia_model_retail_staging() { return kRetailStaging; }
uint32_t dissidia_model_budget_request(uint32_t bytes) {
    if (bytes > g_staging) {
        uint32_t b = (bytes + 0xFFFu) & ~0xFFFu;
        b = b > kMaxStaging ? kMaxStaging : b;
        if (g_reserved) {   // the pool and file heap are already reserved for g_staging: it cannot grow any more
            if (b > g_staging) std::fprintf(stderr, "[MODELS] budget request %u B exceeds the reserved budget %u B (ignored)\n", b, g_staging);
        } else {
            g_staging = b;
        }
    }
    return g_staging;
}
uint32_t dissidia_model_budget() { return g_staging; }
// tagteam.cpp: extra characters in the battle (tag team) need more model pool room than the retail two fighters and
// assists. The pool request at the loading screen is then served from the host heap with `bytes` more (kept like the
// budget pool and reused every battle).
void dissidia_model_pool_request_extra(uint32_t bytes) { if (bytes > g_tt_pool_extra) g_tt_pool_extra = bytes; }
// tagteam.cpp: one line on the tag battle's memory after a mid-battle load (model pool, effect pool, texture overflow heap)
uint32_t dissidia_fx_fail_count() { return g_fx_fail_total; }
// The model pool's real usage. The heap object at the block start keeps `used` at +8, but that header word can be
// garbage; when it is out of range the allocated blocks of the chain (+20 sentinel, +0 next,
// +8 size) are summed instead. hdr_ok = the header's own value was usable. Returns false when neither is (usage unknown).
bool dissidia_model_pool_stats(const uint8_t* rdram, uint32_t* used, uint32_t* blocks, bool* hdr_ok) {
    *used = *blocks = 0; if (hdr_ok) *hdr_ok = false; if (!g_pool_block || !g_pool_size) return false;
    const uint32_t lo = g_pool_block, hi = g_pool_block + g_pool_size;
    auto in = [&](uint32_t a) { return a >= lo && a < hi; };
    const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(g_pool_block));
    static const bool force_chain = ENV_HOT("PSPRECOMP_POOLGEN_FORCECHAIN") != nullptr;   // test aid: pretend the header is unusable
    if (h[2] <= g_pool_size && !force_chain) { *used = h[2]; if (hdr_ok) *hdr_ok = true; }
    uint32_t sum = 0, n = 0; bool good = in(h[5]);
    for (uint32_t b = good ? h[5] : 0u; b && n < 20000u; ++n) {
        const uint32_t* bk = reinterpret_cast<const uint32_t*>(rdram + psp_off(b));
        if (b != h[5]) sum += bk[2];
        const uint32_t nx = bk[0]; if (nx == h[1] || !in(nx)) { good = (nx == h[1]); break; } b = nx;
    }
    *blocks = n;
    if (hdr_ok && *hdr_ok) return true;
    if (good && sum <= g_pool_size) { *used = sum; return true; }
    return false;
}
uint32_t dissidia_model_pool_free(const uint8_t* rdram) { uint32_t u, n; bool h; if (!dissidia_model_pool_stats(rdram, &u, &n, &h)) return 0; return g_pool_size > u ? g_pool_size - u : 0u; }   // tagteam.cpp: room left in the model pool (extras' assists)
uint32_t dissidia_model_pool_size() { return g_pool_size; }
// tagteam.cpp: the pool's range and its parts that can hold anything but zeros (see g_pool_touched), in address order; false: no pool of ours
bool dissidia_model_pool_used(uint32_t* lo, uint32_t* hi, std::vector<std::pair<uint32_t, uint32_t>>& out) {
    if (!g_pool_block || g_pool_touched.empty()) return false;
    *lo = g_pool_block; *hi = g_pool_block + rd256(g_pool_size); out.clear();   // (all of its block: a size from a switch may be odd)
    for (uint32_t p = 0; p < g_pool_touched.size(); p++) if (g_pool_touched[p]) {
        const uint32_t a = *lo + p * kPoolPiece, b = std::min(*hi, a + kPoolPiece); if (a >= b) break;
        if (!out.empty() && out.back().second == a) out.back().second = b; else out.push_back({a, b});
    }
    return true;
}
uint32_t dissidia_model_pool_block() { return g_pool_block; }
// tagteam.cpp (pool_own_sweep): starts a new generation and lists the tracked blocks of the earlier ones that are still in the pool's chain with the
// header size they were made with ({ptr, align, kind, char, header size}); blocks no longer in the chain that way are forgotten.
int dissidia_pool_own_take(const uint8_t* rdram, std::vector<std::array<uint32_t, 5>>& out) {
    const int gen = g_pown_gen++; int stale = 0;
    if (!g_pool_block || g_pown.empty()) return 0;
    std::map<uint32_t, uint32_t> chain; const uint32_t lo = g_pool_block, hi = g_pool_block + g_pool_size;
    const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(g_pool_block));
    for (uint32_t b = h[5], n = 0; b >= lo && b < hi && n < 40000u; ++n) { const uint32_t* bk = reinterpret_cast<const uint32_t*>(rdram + psp_off(b)); chain[b] = bk[2]; const uint32_t nx = bk[0]; if (nx <= b || nx >= hi) break; b = nx; }
    for (auto it = g_pown.begin(); it != g_pown.end();) {
        const PoolOwn& o = it->second;
        if (o.gen > gen) { ++it; continue; }
        auto c = chain.find(o.hdr);
        if (c == chain.end() || c->second != o.hsize) { stale++; it = g_pown.erase(it); continue; }   // (freed some other way, the address reused)
        out.push_back({it->first, o.align, static_cast<uint32_t>(o.kind), static_cast<uint32_t>(o.chr), o.hsize}); ++it;
    }
    return stale;
}
void dissidia_fx_pool_free(const uint8_t* rdram, uint32_t* total, uint32_t* free_b, uint32_t* largest) { fx_pool_free(rdram, total, free_b, largest); }
void dissidia_snd_heap_free(const uint8_t* rdram, uint32_t* total, uint32_t* free_b, uint32_t* largest) { fx_pool_free(rdram, total, free_b, largest, kSndHeap); }
bool dissidia_hheap_locked(const uint8_t* rdram, uint32_t heap, uint32_t id) { const uint32_t b = hh_block(rdram, heap, id); return !b || MEM_W(const_cast<uint8_t*>(rdram), b + 8u) != 0; }
void dissidia_bh_blocks(std::vector<std::array<uint32_t, 5>>& out) {   // tagteam.cpp diagnostics: every traced live battle-heap block {addr, size, ra, step hash, frame}
    for (auto& e : g_bh) { uint32_t h = 0; for (const char* c = e.second.step; c && *c; c++) h = h * 31u + static_cast<uint8_t>(*c); out.push_back({e.first, e.second.size, e.second.ra, h, static_cast<uint32_t>(e.second.frame)}); }
}
void dissidia_models_mem_summary(const uint8_t* rdram, const char* tag) {
    if (pool_leaklog() && tag && std::strstr(tag, "after the leftover unload")) { pool_leak_report(rdram, tag); g_pl_battle++; }
    auto heap_used = [&](uint32_t heap, uint32_t* end, uint32_t* used) { *end = *used = 0; if (!heap) return; const uint32_t* h = reinterpret_cast<const uint32_t*>(rdram + psp_off(heap)); *end = h[1]; *used = h[2]; };
    uint32_t pe, pu, te, tu, total, free_b, largest; heap_used(g_pool_block, &pe, &pu); { uint32_t u2, nb; bool hk; if (dissidia_model_pool_stats(rdram, &u2, &nb, &hk) && !hk) pu = u2; } heap_used(g_ov_heap, &te, &tu); fx_pool_free(rdram, &total, &free_b, &largest);
    uint32_t st, sf, sl; fx_pool_free(rdram, &st, &sf, &sl, 0x09B4CF80u);   // the sound manager's handle heap (same allocator)
    if (g_pool_block && ENV_HOT("PSPRECOMP_POOLDUMP")) { const uint32_t* w = reinterpret_cast<const uint32_t*>(rdram + psp_off(g_pool_block)); std::fprintf(stderr, "[POOLDUMP] %s: block %08X words %08X %08X %08X %08X %08X %08X %08X %08X\n", tag ? tag : "", g_pool_block, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]); }
    std::fprintf(stderr, "[MEMSUM] %s: model pool used %u of %u KB, effect pool free %u KB (largest %u KB) of %u KB, texture overflow used %u of %u KB, sound heap free %u KB (largest %u KB) of %u KB\n",
                 tag ? tag : "", pu >> 10, g_pool_size >> 10, free_b >> 10, largest >> 10, total >> 10, tu >> 10, g_ov_heap ? kOverflowSize >> 10 : 0u, sf >> 10, sl >> 10, st >> 10);
    { uint32_t be = 0, bu = 0; const uint32_t bh = battle_heap(); heap_used(bh, &be, &bu); if (be) std::fprintf(stderr, "[MEMSUM] %s: battle heap (FIELD::MEMORY 0x%08X) used %u of %u KB\n", tag ? tag : "", bh, bu >> 10, (be - bh) >> 10); }
    { uint32_t se = 0, su = 0; const uint32_t sh = g_smallobj_block ? g_smallobj_block : kSmallObjHeap; heap_used(sh, &se, &su); if (se > sh && se - sh < 0x100000u) std::fprintf(stderr, "[MEMSUM] %s: small object heap (0x%08X) used %u of %u B\n", tag ? tag : "", sh, su, se - sh); }
    { uint32_t oe = 0, ou = 0; heap_used(g_od_block, &oe, &ou); if (oe > g_od_block) std::fprintf(stderr, "[MEMSUM] %s: character file heap (OBJDATA 0x%08X) used %u of %u B\n", tag ? tag : "", g_od_block, ou, oe - g_od_block); }
    {   // the persistent manager heaps load_character draws from
        std::string s; for (const uint32_t mh : {g_modelmgr_block ? g_modelmgr_block : kModelMgrHeap, g_smallmgr_block ? g_smallmgr_block : kSmallMgrHeap, 0x099BA640u}) { uint32_t me = 0, mu = 0; heap_used(mh, &me, &mu); if (me > mh && me - mh < 0x400000u) s += " " + std::to_string(mu) + "/" + std::to_string(me - mh); }
        if (!s.empty()) std::fprintf(stderr, "[MEMSUM] %s: manager heaps (MODEL_MANAGER, 16 KB, menu) used/size B:%s\n", tag ? tag : "", s.c_str());
    }
    if (bh_trace()) {
        std::map<std::pair<uint32_t, std::string>, std::pair<uint32_t, uint32_t>> by; uint32_t tot = 0;
        for (auto& e : g_bh) { auto& v = by[{e.second.ra, e.second.step}]; v.first++; v.second += e.second.size; tot += e.second.size; }
        std::vector<std::pair<uint32_t, std::pair<uint32_t, std::string>>> v; std::map<std::pair<uint32_t, std::string>, std::pair<uint32_t, uint32_t>>::iterator it;
        for (it = by.begin(); it != by.end(); ++it) v.push_back({it->second.second, {it->first.first, it->first.second}});
        std::sort(v.rbegin(), v.rend());
        std::fprintf(stderr, "[BHTRACE] %s: %zu live blocks traced, %u B; top callers:", tag ? tag : "", g_bh.size(), tot);
        for (size_t i = 0; i < v.size() && i < 8; i++) std::fprintf(stderr, " %08X/%s=%uB x%u", v[i].second.first, v[i].second.second.c_str(), v[i].first, by[{v[i].second.first, v[i].second.second}].first);
        std::fprintf(stderr, "\n");
    }
    if (hh_log()) { hh_dump(rdram, kFxHeap, tag); hh_dump(rdram, kSndHeap, tag); }
}
constexpr uint32_t dissidia_model_budget_retail() { return kRetailStaging; }

// The game's memcpy (native: native_fns.cpp), with the rest of the model builder's vertex loop. First on the address after it: roster.cpp's hooks wrap this one.
static FuncPtr g_orig_guest_memcpy = nullptr;
// Called from the model builder's vertex loop (FUN_089B54E4 at 089B6000: r17 of r19 vertices done, the next index at r16 + 16, r23 the place after this one;
// stride at sp + 36, vertices at sp + 48), millions of times for an HD model: the rest of the loop's vertices too, and it ends.
static void vertex_loop_rest(uint8_t* rdram, recomp_context* ctx, uint32_t n) {
    const uint32_t left = static_cast<uint32_t>(ctx->r[19]) - static_cast<uint32_t>(ctx->r[17]), idx = static_cast<uint32_t>(ctx->r[16]) + 16u, to = static_cast<uint32_t>(ctx->r[23]);
    const uint32_t stride = psp_mem_read<uint32_t>(rdram, static_cast<uint32_t>(ctx->r[29]) + 36u), from = psp_mem_read<uint32_t>(rdram, static_cast<uint32_t>(ctx->r[29]) + 48u);
    if (!left || left > 0x100000u || n > 256u || stride > 256u || stride < n || !guest_plain(idx, left * 2u)) return;
    const uint8_t* ix = rdram + psp_off(idx); uint32_t last = 0;
    for (uint32_t i = 0; i < left; i++) { uint16_t k; std::memcpy(&k, ix + i * 2u, 2); last = std::max<uint32_t>(last, k); }
    const uint32_t out = left * n;
    if (!guest_apart(to, out, from, last * stride + n) || !guest_apart(to, out, idx, left * 2u)) return;
    uint8_t* d = rdram + psp_off(to); const uint8_t* v = rdram + psp_off(from);
    for (uint32_t i = 0; i < left; i++, d += n) { uint16_t k; std::memcpy(&k, ix + i * 2u, 2); std::memcpy(d, v + k * stride, n); }
    psp_wmark_range(psp_off(to), out);
    ctx->r[17] = ctx->r[19]; ctx->r[16] += static_cast<int32_t>(left * 2u); ctx->r[23] = static_cast<int32_t>(to + out);
}
static void guest_memcpy_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t n = static_cast<uint32_t>(ctx->r[6]);
    const uint32_t ra = static_cast<uint32_t>(ctx->r[31]);
    g_orig_guest_memcpy(rdram, ctx);
    if (ra == 0x089B602Cu) vertex_loop_rest(rdram, ctx, n);
}
// FUN_089B49F4(parent, type, n): the n-th chunk of a type, walked from the first one each time. A model builder asks for each vertex array of a part by
// number (an HD model: 56000 chunks for four fighters, twice): the walk goes on from what it already saw, for as long as one builder call runs.
static FuncPtr g_orig_chunk_find = nullptr, g_orig_build[2] = {};
static struct { uint32_t parent = 0, next = 0, end = 0; std::vector<uint32_t> at; } g_arrays;
template <int N> static void build_hook(uint8_t* rdram, recomp_context* ctx) { g_arrays.parent = 0; g_orig_build[N](rdram, ctx); g_arrays.parent = 0; }
static void chunk_find_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t ra = static_cast<uint32_t>(ctx->r[31]), parent = static_cast<uint32_t>(ctx->r[4]), type = static_cast<uint32_t>(ctx->r[5]), n = static_cast<uint32_t>(ctx->r[6]);
    if ((ra != 0x089B5910u && ra != 0x089B7954u) || type != 12u || !parent) { g_orig_chunk_find(rdram, ctx); return; }   // (12: the vertex arrays; the two callers in the loops)
    auto& g = g_arrays;
    if (g.parent != parent) {
        g.parent = parent; g.at.clear(); g.end = parent + psp_mem_read<uint32_t>(rdram, parent + 4u);
        g.next = psp_mem_read<int16_t>(rdram, parent) < 0 ? g.end : parent + psp_mem_read<uint32_t>(rdram, parent + 8u);
    }
    while (g.at.size() <= n && g.next < g.end) {
        const uint32_t size = psp_mem_read<uint32_t>(rdram, g.next + 4u);
        if ((psp_mem_read<uint16_t>(rdram, g.next) & 0x7FFFu) == type) g.at.push_back(g.next);
        if (!size) break;
        g.next += size;
    }
    if (n >= g.at.size()) { g.parent = 0; g_orig_chunk_find(rdram, ctx); return; }
    ctx->r[2] = ctx->r[4] = static_cast<int32_t>(g.at[n]); ctx->r[6] = ctx->r[8] = -1; ctx->r[7] = static_cast<int32_t>(g.end);
}
// ---- The drawing lists' room ----
// The renderer (FUN_088665F0) takes two buffers of 0x58400 B at boot and builds each picture's display list in them in turn (FUN_0886598C ->
// FUN_0899F5A4, the start of a list). Nothing checks the end: sized for two fighters, a 10-player match runs past it. The first buffer's end is the
// second's head (the GE then reads vertices as commands, [GE_GARBAGE_END]); behind the second lies the data archive's file object, and with its vtable
// overwritten the next character load reads nothing and works through stale bytes (27 Dec: 23 s frozen at a tag-in). The lists are built in a host
// block 4x the size instead; the game's own two buffers stay allocated, unused. Taken at boot on every copy, the opt-out included: the later blocks'
// addresses must be the same everywhere. PSPRECOMP_GELIST_OLD=1 = retail buffers.
constexpr uint32_t kGuListSize = 0x58400u, kGuListRoom = kGuListSize * 4u, kGuCtxPtr = 0x09AF6830u, kGuRenderer = 0x089D5EC0u;
uint32_t g_gulist_block = 0, g_gulist_own[2] = {};   // g_gulist_own: the two retail buffers
FuncPtr g_orig_gu_start = nullptr, g_orig_gu_finish = nullptr, g_gu_getmem = nullptr, g_orig_rend_free = nullptr;
void gu_start_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_0899F5A4(context, buffer, size)
    static const bool old = ENV_HOT("PSPRECOMP_GELIST_OLD") != nullptr, nodraw = ENV_HOT("PSPRECOMP_TEST_NODRAW_LISTS") != nullptr;
    const bool ours = static_cast<uint32_t>(ctx->r[6]) == kGuListSize;
    if (ours && g_gulist_block && !old) {
        const uint32_t rend = static_cast<uint32_t>(MEM_W(rdram, kGuRenderer)), which = static_cast<uint32_t>(MEM_W(rdram, rend + 0x8C0u)) & 1u;
        ctx->r[5] = static_cast<int32_t>(g_gulist_block + which * kGuListRoom); ctx->r[6] = static_cast<int32_t>(kGuListRoom);
        // The renderer sends the list by its own pointer (FUN_08865918: buffer[which]), so that one moves too; left alone (TEST_NODRAW_LISTS) nothing is drawn (27 Dec: splash for ever).
        if (!nodraw) {
            const uint32_t was = static_cast<uint32_t>(MEM_W(rdram, rend + which * 4u));
            if (was != static_cast<uint32_t>(ctx->r[5])) { g_gulist_own[which] = was; MEM_W_WRITE(rdram, rend + which * 4u, ctx->r[5]); }
        }
    }
    g_orig_gu_start(rdram, ctx);
    // PSPRECOMP_TEST_GELIST_PAD=<bytes>:<from list>: test aid, every list is that much longer (sceGuGetMemory: the GE jumps over it)
    static const char* e = ENV_HOT("PSPRECOMP_TEST_GELIST_PAD"); static unsigned pad = 0, from = 0, n = 0;
    if (static const bool on = e && std::sscanf(e, "%u:%u", &pad, &from) == 2; on && ours && g_gu_getmem && n++ >= from) { recomp_context c = *ctx; c.r[4] = static_cast<int32_t>(pad); g_gu_getmem(rdram, &c); }
}
void gu_finish_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_089A00D8: the list is complete (context: +4 start, +8 next free byte, +12 size)
    if (const uint32_t c = static_cast<uint32_t>(MEM_W(rdram, kGuCtxPtr))) {
        const uint32_t room = static_cast<uint32_t>(MEM_W(rdram, c + 12u)), used = static_cast<uint32_t>(MEM_W(rdram, c + 8u)) - static_cast<uint32_t>(MEM_W(rdram, c + 4u));
        static uint32_t peak = 0; static int over = 0;
        if (room >= kGuListSize) {
            if (used > room && over++ < 20) std::fprintf(stderr, "[GELIST] OVERRUN: a picture's drawing list took %u B, its buffer has %u B: what lies behind it is overwritten\n", used, room);
            if (used > peak + 0x8000u) { peak = used; std::fprintf(stderr, "[GELIST] longest drawing list so far: %u B of %u B (retail room %u B)\n", used, room, kGuListSize); }
        }
    }
    g_orig_gu_finish(rdram, ctx);
}
void rend_free_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_0886676C(renderer), the game's end: it frees buffer[0] and [1], so they are its own again
    const uint32_t rend = static_cast<uint32_t>(ctx->r[4]);
    for (uint32_t i = 0; i < 2; i++) if (g_gulist_own[i] && static_cast<uint32_t>(MEM_W(rdram, rend + i * 4u)) == g_gulist_block + i * kGuListRoom) MEM_W_WRITE(rdram, rend + i * 4u, static_cast<int32_t>(g_gulist_own[i]));
    g_orig_rend_free(rdram, ctx);
}
void gulist_install() {
    g_orig_gu_start = psp_dispatch_probe_lookup(0x0899F5A4u); g_orig_gu_finish = psp_dispatch_probe_lookup(0x089A00D8u); g_gu_getmem = psp_dispatch_probe_lookup(0x089A00F4u);
    if (!g_orig_gu_start || !g_orig_gu_finish) { std::fprintf(stderr, "[GELIST] hooks NOT installed (a target function is missing)\n"); return; }
    if (!(g_gulist_block = psp_kmem_bump_alloc_hi(2u * kGuListRoom, "DRAWING_LISTS"))) std::fprintf(stderr, "[GELIST] no room for the bigger drawing lists: retail buffers\n");
    if ((g_orig_rend_free = psp_dispatch_probe_lookup(0x0886676Cu))) psp_dispatch_register(0x0886676Cu, rend_free_hook);
    psp_dispatch_register(0x0899F5A4u, gu_start_hook); psp_dispatch_register(0x089A00D8u, gu_finish_hook);
}
// PSPRECOMP_TEST_ANMTRAP=1 (test aid): stops at a flipbook draw (FUN_089425DC) whose step is not one of its animation's
FuncPtr g_orig_anm_draw = nullptr;
void anm_trap_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]), anm = psp_guest_ok(obj, 4) ? static_cast<uint32_t>(MEM_W(rdram, obj)) : 0, clip = static_cast<uint32_t>(ctx->r[6]);
    const bool ok = psp_guest_ok(anm, 0x50); const uint32_t nseq = ok ? static_cast<uint32_t>(MEM_W(rdram, anm + 0x28u)) : 0;
    if (!ok || clip >= nseq || static_cast<uint32_t>(MEM_W(rdram, anm + static_cast<uint32_t>(MEM_W(rdram, anm + 0x38u)) + 12u * clip + 4u)) > 64u) {
        std::fprintf(stderr, "[ANMTRAP] obj %08X anm %08X step %u of %u ra %08X resim %d\n", obj, anm, clip, nseq, static_cast<uint32_t>(ctx->r[31]), dissidia_rb_resim_active() ? 1 : 0);
        auto dump = [&](const char* w, uint32_t a, uint32_t n) { for (uint32_t o = 0; o < n; o += 32u) { std::fprintf(stderr, "[ANMTRAP] %s %08X:", w, a + o); for (uint32_t i = 0; i < 32u; i += 4u) std::fprintf(stderr, " %08X", psp_guest_ok(a + o + i, 4) ? static_cast<uint32_t>(MEM_W(rdram, a + o + i)) : 0xEEEEEEEEu); std::fprintf(stderr, "\n"); } };
        dump("anm", anm, 0x60); for (int r = 16; r < 24; r++) { char n[8]; std::snprintf(n, sizeof n, "r%d", r); dump(n, static_cast<uint32_t>(ctx->r[r]), 0x100); }
        dump("stack", static_cast<uint32_t>(ctx->r[29]), 0x400); std::fflush(stderr); std::abort();
    }
    g_orig_anm_draw(rdram, ctx);
}
void dissidia_models_install() {
    gulist_install();
    if (std::getenv("PSPRECOMP_TEST_ANMTRAP") && (g_orig_anm_draw = psp_dispatch_probe_lookup(0x089425DCu))) psp_dispatch_register(0x089425DCu, anm_trap_hook);
    g_orig_chunk_find = psp_dispatch_probe_lookup(0x089B49F4u); g_orig_build[0] = psp_dispatch_probe_lookup(0x089B54E4u); g_orig_build[1] = psp_dispatch_probe_lookup(0x089B72F4u);
    if (g_orig_chunk_find && g_orig_build[0] && g_orig_build[1] && !ENV_HOT("PSPRECOMP_GUEST_MEMCPY_OLD")) {
        psp_dispatch_register(0x089B54E4u, build_hook<0>); psp_dispatch_register(0x089B72F4u, build_hook<1>); psp_dispatch_register(0x089B49F4u, chunk_find_hook);
    }
    if ((g_orig_guest_memcpy = psp_dispatch_probe_lookup(0x08935524u)) && !ENV_HOT("PSPRECOMP_GUEST_MEMCPY_OLD")) psp_dispatch_register(0x08935524u, guest_memcpy_hook);
    psp_kmem_set_partition_alloc_observer(partition_alloc_observer);
    if (const char* e = ENV_HOT("PSPRECOMP_EFFECT_POOL_EXTRA")) { g_fx_extra = static_cast<uint32_t>(std::strtoul(e, nullptr, 0)); g_fx_extra_forced = true; }
    if ((g_orig_fxe_alloc = psp_dispatch_probe_lookup(0x08971134u))) psp_dispatch_register(0x08971134u, fxe_alloc_hook);
    if (g_orig_fxe_alloc && (g_orig_fxe_init = psp_dispatch_probe_lookup(0x08970F2Cu))) psp_dispatch_register(0x08970F2Cu, fxe_init_hook);
    g_orig_fx_heap_init = psp_dispatch_probe_lookup(0x08867310u);
    g_orig_fx_alloc = psp_dispatch_probe_lookup(0x088673CCu);
    if (g_orig_fx_heap_init && g_orig_fx_alloc) {
        psp_dispatch_register(0x08867310u, fx_heap_init_hook);
        psp_dispatch_register(0x088673CCu, fx_alloc_hook);
        if ((g_orig_hh_free = psp_dispatch_probe_lookup(0x088674ACu))) psp_dispatch_register(0x088674ACu, hh_free_hook);
        if ((g_orig_hh_compact = psp_dispatch_probe_lookup(0x08867590u))) psp_dispatch_register(0x08867590u, hh_compact_hook);
        if ((g_orig_sndreg = psp_dispatch_probe_lookup(0x088A0EECu))) psp_dispatch_register(0x088A0EECu, sndreg_hook);
        if ((g_orig_fxbind = psp_dispatch_probe_lookup(0x0883EBE4u))) psp_dispatch_register(0x0883EBE4u, fxbind_hook);
        if ((g_orig_sndunreg = psp_dispatch_probe_lookup(0x088A0DFCu))) psp_dispatch_register(0x088A0DFCu, sndunreg_hook);
    } else {
        std::fprintf(stderr, "[FXPOOL] effect pool hooks NOT installed (a target function is missing)\n");
    }
    if (const char* e = ENV_HOT("PSPRECOMP_MODEL_POOL_EXTRA")) { g_pool_extra = static_cast<uint32_t>(std::strtoul(e, nullptr, 0)); g_pool_extra_forced = true; }
    if (const char* e = ENV_HOT("PSPRECOMP_MODEL_BUDGET")) dissidia_model_budget_request(static_cast<uint32_t>(std::strtoul(e, nullptr, 0)));
    g_orig_alloc = psp_dispatch_probe_lookup(0x0888204Cu);
    g_orig_register = psp_dispatch_probe_lookup(0x0884417Cu);
    g_orig_free = psp_dispatch_probe_lookup(0x0888208Cu);
    g_orig_heap_init = psp_dispatch_probe_lookup(0x0885C40Cu);
    if (!g_orig_alloc || !g_orig_register || !g_orig_free || !g_orig_heap_init) {
        std::fprintf(stderr, "[MODELS] model budget hooks NOT installed (a target function is missing)\n");
        g_staging = kRetailStaging;
        return;
    }
    g_orig_heap_alloc = psp_dispatch_probe_lookup(0x0885C6CCu);
    if (g_orig_heap_alloc) psp_dispatch_register(0x0885C6CCu, heap_alloc_hook);
    if ((g_orig_heap_free = psp_dispatch_probe_lookup(0x0885C538u))) psp_dispatch_register(0x0885C538u, heap_free_hook);
    if ((g_orig_small_alloc = psp_dispatch_probe_lookup(0x088820D8u))) psp_dispatch_register(0x088820D8u, small_alloc_hook);
    if (ENV_HOT("PSPRECOMP_VHEAP_LOG")) { vtrace_install<0>(); vtrace_install<1>(); vtrace_install<2>(); vtrace_install<3>(); }
    if (texheap_log() && (g_orig_mbuild = psp_dispatch_probe_lookup(0x0886A6A4u))) psp_dispatch_register(0x0886A6A4u, mbuild_hook);
    if ((g_orig_fxtab_objs = psp_dispatch_probe_lookup(0x0899350Cu)) && (g_orig_fxtab_arrays = psp_dispatch_probe_lookup(0x089424A4u))) {   // both or neither
        psp_dispatch_register(0x0899350Cu, fxtab_objs_hook); psp_dispatch_register(0x089424A4u, fxtab_arrays_hook);
    }
    psp_dispatch_register(0x0888204Cu, alloc_hook);
    psp_dispatch_register(kEmdPoolFn, emd_pool_hook);   // (empty space in the game's own EBOOT: nothing else calls it)
    psp_dispatch_register(0x0885C40Cu, heap_init_hook);
    psp_dispatch_register(0x0884417Cu, register_hook);
    psp_dispatch_register(0x0888208Cu, free_hook);
}

// rollback.cpp: the blocks outside user RAM to track (guest address, size)
const std::vector<std::pair<uint32_t, uint32_t>>& dissidia_model_rb_blocks() { return g_rb_track; }
uint32_t dissidia_model_fxengine_block(uint32_t* size) { *size = kFxEngineHeapNew; return g_fxengine_block; }   // the effect engine heap's host block, 0 = none
uint32_t dissidia_model_fxsys_block(uint32_t* size) { *size = kFxSysSize + kFxSysExtra; return g_fxsys_block; }   // the effect system heap's host block, 0 = none
bool dissidia_model_layout_fixed() { return layout_fixed(); }
void dissidia_model_rb_track(uint32_t a, uint32_t n) { track(a, n); }

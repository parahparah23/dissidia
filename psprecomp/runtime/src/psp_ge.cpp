#include "psp_ge.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "psp_debug_cam.h"
#include "psp_quit.h"
#include "psp_ge_texture.h"
#include "psp_prof.h"
#include "psp_ge_constants.h"
#include "psp_ge_draw.h"
#include "psp_ge_vertex.h"
#include "recomp.h"
#include "hle/psp_hle_kernel.h"  // psp_alloc_stack (needs recomp.h first)
#include "hle/psp_hle.h"         // psp_kmem_bump_alloc_named (spline scratch)

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

// Skinning diagnostics (PSPRECOMP_SKIN_DIAG): prim sequence number at which each bone matrix slot was last written.
uint32_t g_ge_bone_slot_last[8] = {0};
uint32_t g_ge_skin_prim_seq = 1;


// -- Module state --
static GeState g_ge_state;
uint32_t g_ge_state_gen = 1;
uint32_t g_ge_xf_gen = 1;
static bool g_ge_trace = false;
bool g_ge_skip_draws = false;
uint32_t g_ge_hud_mark = 0;
bool g_ge_hud_hidden = false;
bool g_ge_no_callbacks = false;   // PSPRECOMP_TAKE_CHECK: the same list a second time: its FINISH / SIGNAL handlers (guest code) have run already
static int g_total_lists = 0;
static int g_total_prims = 0;
static bool g_first_prim_logged = false;

// -- Signal callback state --
static uint8_t*  g_signal_rdram  = nullptr;
static uint32_t  g_signal_fn     = 0;
static uint32_t  g_signal_arg    = 0;
static int       g_signal_cb_uid = -1;

// -- Finish callback state --
static uint32_t  g_finish_fn  = 0;
static uint32_t  g_finish_arg = 0;

// -- GE-callback guest stack -- Lazily carved once from the top of PSP user memory (same allocator as thread stacks).
// GE callbacks run guest code that pushes a stack frame, so a zeroed ctx with sp=0 would corrupt low memory. Shared by
// FINISH and SIGNAL paths.
static uint32_t g_ge_cb_stack_top = 0;

static uint32_t ge_cb_stack(uint8_t* rdram) {
    if (g_ge_cb_stack_top == 0) {
        g_ge_cb_stack_top = psp_alloc_stack(rdram, 0x1000) + 0x1000 - 0x40;  // block's lowest addr -> sp at its top
        std::fprintf(stderr,
            "[GE] Callback guest stack carved: sp=0x%08X\n",
            g_ge_cb_stack_top);
    }
    return g_ge_cb_stack_top;
}

// -- Spline patches (GE_CMD_SPLINE, sceGuDrawSpline) -- A cubic B-spline surface from ucount x vcount control points at
// VADDR, tessellated on the CPU into float vertices in a guest scratch ring and drawn as an ordinary PRIM. Dissidia
// draws every FEP "locus" weapon trail this way (ch105, FUN_089656D8).
//
// PSPRECOMP_GE_SPLINE=0 skips spline patches; PSPRECOMP_GE_SPLINE_LOG=<n> logs the first n.
static int g_patch_div_u = 4, g_patch_div_v = 4, g_patch_prim = 0;
static bool g_patch_facing = false;
static uint32_t g_spline_buf = 0, g_spline_pos = 0;
static constexpr uint32_t kSplineBuf = 512u * 1024u;

static uint32_t spline_scratch(uint32_t bytes) {
    if (bytes == 0 || bytes > kSplineBuf) return 0;
    if (g_spline_buf == 0) {
        static bool tried = false;
        if (tried) return 0;
        tried = true;
        g_spline_buf = psp_kmem_bump_alloc_named(kSplineBuf, "GE_SPLINE_SCRATCH");
        std::fprintf(stderr, "[GE] spline patches: %u KiB vertex scratch %s 0x%08X\n", kSplineBuf / 1024u,
                     g_spline_buf ? "at" : "NOT allocated (no host heap left), patches not drawn;", g_spline_buf);
        if (g_spline_buf == 0) return 0;
    }
    if (g_spline_pos + bytes > kSplineBuf) g_spline_pos = 0;   // ring: a draw consumes its vertices before returning
    const uint32_t at = g_spline_buf + g_spline_pos;
    g_spline_pos += (bytes + 15u) & ~15u;
    return at;
}

static void ge_draw_spline(uint8_t* rdram, uint32_t data) {
    static const bool off = [] { const char* e = ENV_HOT("PSPRECOMP_GE_SPLINE"); return e && e[0] == '0'; }();
    static int log_left = [] { const char* e = ENV_HOT("PSPRECOMP_GE_SPLINE_LOG"); return e ? std::atoi(e) : 0; }();
    if (off) return;
    const int uc = static_cast<int>(data & 0xFF), vc = static_cast<int>((data >> 8) & 0xFF);
    const int ut = static_cast<int>((data >> 16) & 3), vt = static_cast<int>((data >> 18) & 3);
    if (uc < 4 || vc < 4) return;
    int du = std::max(1, g_patch_div_u), dv = std::max(1, g_patch_div_v);
    while ((uc - 3) * du * (vc - 3) * dv > 8000 && (du > 1 || dv > 1)) {   // PRIM counts are 16-bit: <= 48000 vertices
        if (du >= dv && du > 1) du--; else dv--;
    }
    static thread_local std::vector<DecodedVertex> cps, grid, cps_was, grid_was;
    ge_decode_vertices(rdram, g_ge_state, GE_PRIM_TRIANGLES, uc * vc, cps);
    int nu = 0, nv = 0;
    bool was = false;   // frame interpolation: the patch it was on the gameplay frame before
    struct PatchDone { ~PatchDone() { ge_draw_patch_done(); } } patch_done;
    ge_draw_patch_prev(g_ge_state, cps, uc, vc, &cps_was, &was);
    if (!ge_spline_tessellate(cps, uc, vc, ut, vt, du, dv, grid, &nu, &nv)) return;
    if (was) { int mu = 0, mv = 0; was = ge_spline_tessellate(cps_was, uc, vc, ut, vt, du, dv, grid_was, &mu, &mv) && mu == nu && mv == nv; }

    const uint32_t src = g_ge_state.vertex_type;
    const bool tc = ge_vtype_tc(src) != GE_VTYPE_TC_NONE, col = ge_vtype_col(src) != GE_VTYPE_COL_NONE,
               nrm = ge_vtype_nrm(src) != GE_VTYPE_NRM_NONE;
    const uint32_t vtype = (tc ? (GE_VTYPE_TC_FLOAT << GE_VTYPE_TC_SHIFT) : 0u) | (col ? (GE_VTYPE_COL_8888 << GE_VTYPE_COL_SHIFT) : 0u) |
                           (nrm ? (GE_VTYPE_NRM_FLOAT << GE_VTYPE_NRM_SHIFT) : 0u) | (GE_VTYPE_POS_FLOAT << GE_VTYPE_POS_SHIFT) |
                           (src & GE_VTYPE_THROUGH);
    const int stride = (tc ? 8 : 0) + (col ? 4 : 0) + (nrm ? 12 : 0) + 12;
    if (ge_vertex_stride(vtype) != stride) return;

    static thread_local std::vector<int> order;
    order.clear();
    int prim = GE_PRIM_TRIANGLES;
    if (g_patch_prim == 2) {                       // points
        prim = GE_PRIM_POINTS;
        for (int i = 0; i < nu * nv; i++) order.push_back(i);
    } else if (g_patch_prim == 1) {                // lines along u and v
        prim = GE_PRIM_LINES;
        for (int v = 0; v < nv; v++) for (int u = 0; u + 1 < nu; u++) { order.push_back(v * nu + u); order.push_back(v * nu + u + 1); }
        for (int u = 0; u < nu; u++) for (int v = 0; v + 1 < nv; v++) { order.push_back(v * nu + u); order.push_back((v + 1) * nu + u); }
    } else {                                       // two triangles per cell; PATCHFACING flips the winding
        for (int v = 0; v + 1 < nv; v++)
            for (int u = 0; u + 1 < nu; u++) {
                const int a = v * nu + u, b = a + 1, c = a + nu, d = c + 1;
                const int t[6] = {a, c, b, b, c, d};
                for (int k = 0; k < 6; k++) order.push_back(t[g_patch_facing ? (k / 3) * 3 + 2 - k % 3 : k]);
            }
    }
    const int count = static_cast<int>(order.size());
    if (count == 0 || count > 0xFFFF) return;
    const uint32_t at = spline_scratch(static_cast<uint32_t>(count * stride));
    if (at == 0) return;
    uint8_t* out = rdram + psp_off(at);
    psp_wmark_range(psp_off(at), static_cast<uint32_t>(count * stride));
    for (int i = 0; i < count; i++) {
        const DecodedVertex& v = grid[static_cast<size_t>(order[i])];
        uint8_t* o = out + static_cast<size_t>(i) * stride;
        if (tc) { std::memcpy(o, v.uv, 8); o += 8; }
        if (col) { std::memcpy(o, v.color, 4); o += 4; }
        if (nrm) { std::memcpy(o, v.normal, 12); o += 12; }
        std::memcpy(o, v.pos, 12);
    }
    if (log_left > 0) {
        log_left--;
        std::fprintf(stderr, "[GE] SPLINE %dx%d edges %d/%d div %d/%d (asked %d/%d) prim %d vtype %06X -> %dx%d grid, %d vertices at %08X\n",
                     uc, vc, ut, vt, du, dv, g_patch_div_u, g_patch_div_v, g_patch_prim, src & 0xFFFFFF, nu, nv, count, at);
    }
    const uint32_t keep_type = g_ge_state.vertex_type, keep_addr = g_ge_state.vertex_addr;
    g_ge_state.vertex_type = vtype;
    g_ge_state.vertex_addr = at;
    g_ge_state_gen += 2;
    ge_draw_prim_once(rdram, prim, count, was ? grid_was.data() : nullptr, order.data());
    g_ge_state.vertex_type = keep_type;
    g_ge_state.vertex_addr = keep_addr;
    g_ge_state_gen += 2;
}

// -- Call stack entry for CALL/RET --
struct GeCallStackEntry {
    uint32_t pc;
    uint32_t offset_addr;
    uint32_t base_addr;
};

// -- Helpers --

/// Resolve a 24-bit address field using the current BASE register. Mirrors PPSSPP getRelativeAddress: (offsetAddr +
/// (base | data)) & 0x0FFFFFFF. OFFSETADDR / ORIGIN shift every VADDR/IADDR/JUMP/CALL target; ignoring the offset
/// points 3D vertex fetches at address 0.
// PSPRECOMP_GE_XHILOG=1: a GE address with bits 28-29 clear in a legacy window of the extra region (psp_memory.h psp_ge_addr): built
// by a path that does not keep the top bits (the sceGu library's widened `ext 24, 4` always does).
static void ge_xhi_note(const char* what, uint32_t a, uint32_t pc) {
    static const bool on = ENV_HOT("PSPRECOMP_GE_XHILOG") != nullptr; static int n = 0;
    if (!on) return;
    static const bool all = ENV_HOT("PSPRECOMP_GE_XHILOG")[0] == '3';   // =3: every 1 MB region read, by kind (a map to compare runs)
    if (all) {
        static std::set<uint32_t> seen3; const uint32_t r = psp_ge_addr(a) >> 20;
        if (seen3.insert((uint32_t(uint8_t(what[0])) << 24) | (uint32_t(uint8_t(what[1])) << 16) | r).second) std::fprintf(stderr, "[GE_XHI] map %s %03X\n", what, r);
        return;
    }
    if (a & 0x30000000u) return;
    const uint32_t g = a & 0x0FFFFFFFu;
    static const bool img = ENV_HOT("PSPRECOMP_GE_XHILOG")[0] == '2';   // =2: also addresses in the game image (0x08800000-0x09B80000)
    if (img && g >= 0x08800000u && g < 0x09B80000u) {
        static std::set<uint64_t> seen2; static int n2 = 0;
        if (n2 < 200 && seen2.insert((uint64_t(uint8_t(what[0]) ^ uint8_t(what[1])) << 40) | (uint64_t(a >> 16) << 16) | (pc >> 16)).second) { n2++; std::fprintf(stderr, "[GE_XHI] image %s %08X pc %08X\n", what, a, pc); }
    }
    if ((g < 0x04000000u && g >= 0x00100000u) || (g >= 0x04800000u && g < 0x08000000u) || (g >= 0x04200000u && g < 0x04800000u && what[0] != 't'))
        {   // one line per (kind, 1 MB of address, 64 KB of list)
            static std::set<uint64_t> seen;
            if (n < 300 && seen.insert((uint64_t(uint8_t(what[0]) ^ uint8_t(what[1])) << 40) | (uint64_t(a >> 20) << 16) | (pc >> 16)).second) { n++; std::fprintf(stderr, "[GE_XHI] %s %08X pc %08X\n", what, a, pc); }
        }
}
extern uint32_t g_ge_cur_pc;
static inline uint32_t resolve_addr(uint32_t data) {
    const uint32_t a = g_ge_state.offset_addr + (g_ge_state.base_addr | (data & 0x00FFFFFF));
    ge_xhi_note("addr", a, g_ge_cur_pc);
    return psp_ge_addr(a);   // (the extra region's GE window: psp_memory.h)
}

/// Convert 24-bit GE float data to IEEE 754 float.
/// GE encodes floats as the upper 24 bits of a 32-bit IEEE float.
static inline float data_to_float(uint32_t data) {
    uint32_t bits = data << 8;
    float result;
    std::memcpy(&result, &bits, sizeof(float));
    return result;
}

// Diagnostic ring of the last CALL/JUMP transfers, dumped on the first unknown
// command so a list that ran off the end of a sub-list (e.g. into vertex data) can
// be traced back to the CALL that entered it.
static struct { uint32_t from, to; char kind; int depth; } g_nav_ring[32];
static unsigned g_nav_n = 0;
static inline void ge_nav_note(uint32_t from, uint32_t to, char kind, int depth) {
    auto& e = g_nav_ring[g_nav_n++ & 31];
    e.from = from; e.to = to; e.kind = kind; e.depth = depth;
}
// Diagnostic hook for the game module (rollback: who last wrote the lines a garbage list was entered from): called with the last CALL target before the first
// unknown command of a list that ran into data. nullptr = none.
void (*g_ge_garbage_probe)(uint32_t call_target) = nullptr;
// Game module hook: true when the list word at pc lies in a line that holds bytes an undo put back and no pass of the
// current timeline wrote again (an older frame's list). The interpreter checks such a line before running into it, as
// its CALLs can point into re-laid-out blocks. nullptr = none.
bool (*g_ge_stale_line)(uint32_t pc) = nullptr;
void (*g_ge_stale_test)(uint32_t addr, int op) = nullptr;   // (the same module: op 1 marks the line of addr stale, 0 = written again; PSPRECOMP_GE_STALE_SELFTEST)
static uint32_t ge_nav_last_call() { for (unsigned i = 0; i < 32; i++) { const auto& e = g_nav_ring[(g_nav_n - 1u - i) & 31]; if (e.kind == 'C') return e.to; } return 0; }
static void ge_nav_dump(uint32_t pc, const char* always = nullptr) {
    static int dumps = 0;
    static const int max_dumps = [] { const char* e = ENV_HOT("PSPRECOMP_GE_NAV_MAX"); return e ? std::atoi(e) : 4; }();   // PSPRECOMP_GE_NAV_MAX=n: n dumps (default 4; the boot uses them up)
    if (!always && dumps++ >= max_dumps) return;
    std::fprintf(stderr, "[GE_NAV] %s at pc=0x%08X; last CALL/JUMP transfers (oldest first):\n", always ? always : "unknown cmd", pc);
    for (unsigned i = 0; i < 32; i++) {
        const auto& e = g_nav_ring[(g_nav_n + i) & 31];
        if (e.from || e.to)
            std::fprintf(stderr, "[GE_NAV]   %c at=0x%08X -> 0x%08X depth=%d\n", e.kind, e.from, e.to, e.depth);
    }
}

// -- Atexit summary --
static void ge_atexit_summary() {
    std::fprintf(stderr,
        "[GE_SUMMARY] Total display lists processed: %d\n",
        g_total_lists);
    std::fprintf(stderr,
        "[GE_SUMMARY] Total PRIM commands: %d\n",
        g_total_prims);
}

// -- Public API --

const GeState& ge_get_state() {
    return g_ge_state;
}

GeState& ge_get_state_mut() {
    return g_ge_state;
}

void ge_init() {
    g_ge_state_gen += 2; g_ge_xf_gen++;
    g_ge_state.reset();

    // Set reasonable defaults
    g_ge_state.framebuf_format = GE_FORMAT_8888;
    // Hardware reset: material ambient white, alpha opaque (PPSSPP defaults),
    // so colourless vertices from a game that never sets them stay visible.
    g_ge_state.material_ambient = 0xFFFFFF;
    g_ge_state.material_alpha = 0xFF;
    g_ge_state.tex_scale_u = 1.0f;
    g_ge_state.tex_scale_v = 1.0f;
    g_ge_state.viewport_x_center = 2048.0f;
    g_ge_state.viewport_y_center = 2048.0f;
    g_ge_state.viewport_z_center = 32767.5f;
    g_ge_state.viewport_x_scale = 240.0f;
    g_ge_state.viewport_y_scale = -136.0f;
    g_ge_state.viewport_z_scale = 32767.5f;
    g_ge_state.min_z = 0;          // depth range default [0, 65535]
    g_ge_state.max_z = 65535;
    g_ge_state.shade_mode = 1;  // gouraud
    g_ge_state.depth_func = GE_COMP_GEQUAL;

    // Check GE trace env var
    const char* trace_env = ENV_HOT("PSPRECOMP_GE_TRACE");
    g_ge_trace = (trace_env && trace_env[0] == '1');

    if (g_ge_trace) {
        std::fprintf(stderr, "[GE] Trace mode enabled\n");
    }

    g_total_lists = 0;
    g_total_prims = 0;
    g_first_prim_logged = false;
    std::atexit(ge_atexit_summary); psp_on_quit(ge_atexit_summary);
    std::fprintf(stderr, "[GE] Initialized\n");
}

void ge_shutdown() {
    std::fprintf(stderr,
        "[GE] Shutdown (processed %d display lists)\n",
        g_total_lists);
}

void ge_set_signal_callback(
    uint8_t* rdram, uint32_t signal_fn,
    uint32_t signal_arg, int cb_uid
) {
    g_signal_rdram  = rdram;
    g_signal_fn     = signal_fn;
    g_signal_arg    = signal_arg;
    g_signal_cb_uid = cb_uid;
    std::fprintf(stderr,
        "[GE] Signal callback registered: fn=0x%08X arg=0x%08X uid=%d\n",
        signal_fn, signal_arg, cb_uid);
}

void ge_set_finish_callback(
    uint32_t finish_fn, uint32_t finish_arg
) {
    g_finish_fn  = finish_fn;
    g_finish_arg = finish_arg;
    std::fprintf(stderr,
        "[GE] Finish callback registered: fn=0x%08X arg=0x%08X\n",
        finish_fn, finish_arg);
}

uint32_t g_ge_cur_pc = 0;  // pc of the GE command being executed (trace aid)
uint8_t* g_dbg_rdram = nullptr;  // for psp_dispatch.cpp MEM_WATCH debug aid

bool ge_draw_dyn_trace_active();

// PSPRECOMP_GE_GARBAGE_SELFTEST=1 (regression check ge_garbage, tools/tagteam_test.py): once, run a synthetic slice of
// garbage (unknown commands and two 1x1 TRANSFERs into main RAM) in a private zeroed copy of the address space.
// Containment must drop both transfers and end the list at the 3rd unknown command. Logs one [GE_GARBAGE_SELFTEST]
// line.
static bool ge_walk_is_list(uint8_t* rdram, uint32_t pc, uint32_t stall, bool calls);
static void ge_garbage_selftest() {
    static bool done = false; if (done) return; done = true;
    const char* e = ENV_HOT("PSPRECOMP_GE_GARBAGE_SELFTEST"); if (!e || e[0] != '1') return;
    uint8_t* fake = static_cast<uint8_t*>(std::calloc(0x08000000u, 1)); if (!fake) return;
    auto w32 = [&](uint32_t a, uint32_t v) { std::memcpy(fake + psp_off(a), &v, 4); };
    auto r32 = [&](uint32_t a) { uint32_t v; std::memcpy(&v, fake + psp_off(a), 4); return v; };
    const uint32_t L = 0x08800000u, SRC = 0x08900000u, D1 = 0x08A00000u, D2 = 0x08A00010u;
    w32(SRC, 0xC0FFEE11u);
    const uint32_t list[] = { 0x03000000u,                                  // unknown command 1
        0xB2900000u, 0xB3080001u, 0xB4A00000u, 0xB5080001u, 0xEB000000u, 0xEC000000u, 0xEE000000u, 0xEA000001u,   // TRANSFER SRC -> D1, 1x1, 32 bpp
        0x03000000u, 0xF8000000u,                                           // unknown commands 2 and 3 (the list ends here)
        0xB4A00010u, 0xEA000001u,                                           // TRANSFER SRC -> D2
        0x0C000000u };                                                      // END
    for (size_t i = 0; i < sizeof(list) / 4; i++) w32(L + 4u * (uint32_t)i, list[i]);
    uint8_t* const keep_dbg = g_dbg_rdram;
    const GeListResult r = ge_process_display_list(fake, L, 0);
    g_dbg_rdram = keep_dbg;
    const bool x1 = r32(D1) == 0xC0FFEE11u, x2 = r32(D2) == 0xC0FFEE11u, ended = r.stopped_pc == L + 4u * 10u;
    std::fprintf(stderr, "[GE_GARBAGE_SELFTEST] transfer after 1 unknown command %s, transfer after 3 %s, list %s (stopped at +0x%X)\n",
        x1 ? "WRITTEN" : "dropped", x2 ? "WRITTEN" : "dropped", ended ? "ended at the 3rd unknown command" : "ran on", r.stopped_pc - L);
    const uint32_t Z = 0x08900100u; w32(Z, 0x10080000u); w32(Z + 4u, 0x08C00000u);   // BASE, JUMP 0x08C00000: empty memory
    const GeListResult z = ge_process_display_list(fake, Z, 0);
    g_dbg_rdram = keep_dbg;
    w32(0x08C10000u + 32u * 4u, 0x0B000000u);   // 32 NOPs, then RET: a list
    std::fprintf(stderr, "[GE_ZEROS_SELFTEST] the walk calls empty memory %s and a padded sub-list %s; a list in empty memory %s (after 0x%X bytes)\n",
        ge_walk_is_list(fake, 0x08C00000u, 0, true) ? "A LIST" : "no list", ge_walk_is_list(fake, 0x08C10000u, 0, true) ? "a list" : "NO LIST",
        z.stopped_pc - 0x08C00000u <= 0x4000u ? "was dropped" : "RAN ON", z.stopped_pc - 0x08C00000u);
    std::free(fake);
}

// Stale GE-list lines (docs/rollback-qa.md). After a rollback the list buffers hold an older frame's list where the
// re-simulation did not rewrite them (marked via g_ge_stale_line). Those commands are mostly valid and run; the hazard
// is a CALL or JUMP from there into data.
//
// So on entering a stale line, and at a CALL / JUMP in one, ge_walk_is_list first walks the target. If it is no list, a
// CALL is skipped and otherwise the list ends ([GE_STALE_SKIP] / [GE_STALE_END]).
static constexpr uint32_t GE_KNOWN_CMDS[8] = { 0xFFFDDFF7u, 0xFDCFFDFFu, 0xF9FB3FFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF3FFFFFu, 0xFFFDFFFFu, 0x00005FFFu };   // (the cases of ge_process_display_list's switch)
static inline bool ge_cmd_known(uint8_t c) { return (GE_KNOWN_CMDS[c >> 5] >> (c & 31)) & 1u; }
static uint32_t g_ge_slice_stall = 0;   // (diagnostic: the stall of the slice running now)
static char g_walk_why = 0; static uint32_t g_walk_at = 0;   // (diagnostic, [GE_WALK_WHY]: where and why the last walk stopped: S stall, R RET/END, F FINISH (old), U unknown, D depth, B budget, Z zeros)
static bool ge_walk(uint8_t* rdram, uint32_t pc, uint32_t base, uint32_t off, uint32_t stall, int depth, int& budget, bool calls) {
    // Zero words are NOPs, so emptied memory walked as a list up to the budget: a model block freed by an EX change kept
    // being CALLed by the list of before a rollback. 64 of them in a row are no list.
    static const bool zeros_old = ENV_HOT("PSPRECOMP_GE_ZEROS_OLD") != nullptr;
    int zeros = 0;
    while (budget-- > 0) {
        g_walk_at = pc;
        if (depth == 0 && stall != 0 && pc >= stall) { g_walk_why = 'S'; return true; }   // (the part of the list the CPU has not written yet)
        const uint32_t w = psp_mem_read<uint32_t>(rdram, pc); const uint8_t c = static_cast<uint8_t>(w >> 24); const uint32_t d = w & 0x00FFFFFFu;
        if (w != 0) zeros = 0; else if (++zeros >= 64 && !zeros_old) { g_walk_why = 'Z'; return false; }
        if (!ge_cmd_known(c)) { if (c == 0xFF) { pc += 4; continue; } g_walk_why = 'U'; return false; }
        switch (c) {
        case GE_CMD_RET: case GE_CMD_END: g_walk_why = 'R'; return true;
        // FINISH does not end a list, END does: the walk goes on as the interpreter does. A reused model block held
        // FINISH as its 9th word: the walk said "list" there, the GE fired the finish callback and ran on into data.
        case GE_CMD_FINISH: { static const bool old = ENV_HOT("PSPRECOMP_GE_WALK_FINISH_OLD") != nullptr; if (old) { g_walk_why = 'F'; return true; } break; }
        case GE_CMD_BASE: base = (d << 8) & 0xFF000000u; break;
        case GE_CMD_OFFSETADDR: off = d << 8; break;
        case GE_CMD_ORIGIN: off = pc; break;
        case GE_CMD_JUMP: pc = psp_ge_addr(off + (base | (d & 0x00FFFFFCu))); continue;
        case GE_CMD_CALL:
            if (!calls) break;   // (the entry walk: a CALL's target is walked when that CALL runs)
            if (depth >= 3) { g_walk_why = 'D'; return true; }
            if (!ge_walk(rdram, psp_ge_addr(off + (base | (d & 0x00FFFFFCu))), base, off, stall, depth + 1, budget, true)) return false;
            break;   // (RET gives back base / offset)
        default: break;
        }
        pc += 4;
    }
    g_walk_why = 'B'; return true;
}
static bool ge_walk_is_list(uint8_t* rdram, uint32_t pc, uint32_t stall, bool calls = true) { int budget = 1024; return ge_walk(rdram, pc, g_ge_state.base_addr, g_ge_state.offset_addr, stall, 0, budget, calls); }
uint64_t g_ge_stale_skips = 0;
static void ge_stale_refused(uint32_t list_addr, uint32_t pc, uint32_t target, char kind) {
    g_ge_stale_skips++;
    static int n = 0; if (n++ < 50) {
        if (kind == 'E') std::fprintf(stderr, "[GE_STALE_END] list 0x%08X ended at pc 0x%08X: a line an undo put back, what follows is not a list\n", list_addr, pc);
        else std::fprintf(stderr, "[GE_STALE_SKIP] list 0x%08X pc 0x%08X: %s to 0x%08X from a line an undo put back, the target is not a list (%s)\n",
            list_addr, pc, kind == 'C' ? "CALL" : "JUMP", target, kind == 'C' ? "CALL skipped" : "list ended");
    }
}

// A state-only re-simulated list (queued only for its GE state) can CALL a block the rollback changed without its own
// line being marked stale. So in those lists every CALL / JUMP target is walked first (ge_walk_is_list): a CALL into no
// list is skipped, a JUMP ends the list ([GE_RESIM_SKIP]). Live lists are untouched.
extern uint32_t g_ge_cur_list_info[4];
static bool ge_resim_list() { static const bool old = ENV_HOT("PSPRECOMP_GE_RESIM_WALK_OLD") != nullptr; return !old && (g_ge_cur_list_info[3] & 1u); }
// Live lists too, once a rollback restored state (restore epoch > 0): ffa_rb_100 r6/r7 on 846980b5, live lists
// 0x09844B80 / 0x0989D000 CALLed 0x0BBD3C60 / 0x0BBC6540, data by then, from unmarked lines. Lists of a battle that
// never rolled back are untouched. Only those targets are walked now.
static bool ge_walk_targets(uint32_t target) {
    if (ge_resim_list()) return true;
    static const bool old = ENV_HOT("PSPRECOMP_GE_LIVE_WALK_OLD") != nullptr || ENV_HOT("PSPRECOMP_GE_RESIM_WALK_OLD") != nullptr;
    if (old || g_ge_cur_list_info[2] == 0) return false;
    static const bool every = ENV_HOT("PSPRECOMP_GE_LIVE_WALK_EVERY_OLD") != nullptr;
    const bool walk = every || g_ge_cur_list_info[1] != g_ge_cur_list_info[2] || (g_ge_stale_line && g_ge_stale_line(target));
    static uint64_t n_walk = 0, n_skip = 0; (walk ? n_walk : n_skip)++;
    if (const uint64_t t = n_walk + n_skip; (t & (t - 1)) == 0 && t >= 4096) std::fprintf(stderr, "[GE_WALK] live-list CALL / JUMP targets after a restore: %llu walked (old list or put-back target line), %llu not walked\n", static_cast<unsigned long long>(n_walk), static_cast<unsigned long long>(n_skip));
    return walk;
}
uint64_t g_ge_resim_skips = 0;
static void ge_resim_refused(uint32_t list_addr, uint32_t pc, uint32_t target, char kind) {
    g_ge_resim_skips++;
    static int n = 0; if (n++ < 50) std::fprintf(stderr, "[GE_RESIM_SKIP] list 0x%08X pc 0x%08X: %s to 0x%08X in a %s list, the target is not a list (%s)\n",
        list_addr, pc, kind == 'C' ? "CALL" : "JUMP", target, (g_ge_cur_list_info[3] & 1u) ? "re-simulated" : "live", kind == 'C' ? "CALL skipped" : "list ended");
}

// PSPRECOMP_GE_STALE_SELFTEST=1 (regression check ge_stale, tools/tagteam_test.py): once, run synthetic lists in a
// private zeroed copy of the address space. A stale line must run on into a good sub-list, skip a CALL into data, and
// call it again once the line is rewritten; a JUMP onto a stale line holding data must end the list. Logs one
// [GE_STALE_SELFTEST] line.
static void ge_stale_selftest() {
    static bool done = false; if (done) return; done = true;
    const char* e = ENV_HOT("PSPRECOMP_GE_STALE_SELFTEST"); if (!e || e[0] != '1') return;
    uint8_t* fake = static_cast<uint8_t*>(std::calloc(0x08000000u, 1)); if (!fake) return;
    auto w32 = [&](uint32_t a, uint32_t v) { std::memcpy(fake + psp_off(a), &v, 4); };
    auto r32 = [&](uint32_t a) { uint32_t v; std::memcpy(&v, fake + psp_off(a), 4); return v; };
    const uint32_t L = 0x0BFE0000u, S = 0x0BFE0400u, G = 0x0BFE0800u, SRC = 0x0BFE1000u, D = 0x0BFE2000u, D2 = 0x0BFE3000u;   // (top of user RAM: no real list runs from here)
    w32(SRC, 0xC0FFEE22u);
    auto xfer = [&](uint32_t at, uint32_t dst) {   // TRANSFER SRC -> dst, 1x1, 32 bpp (9 words)
        const uint32_t x[] = { 0xB2000000u | (SRC & 0xFFFFFFu), 0xB30B0001u, 0xB4000000u | (dst & 0xFFFFFFu), 0xB50B0001u, 0xEB000000u, 0xEC000000u, 0xEE000000u, 0xEA000001u };
        for (uint32_t i = 0; i < 8; i++) w32(at + 4u * i, x[i]);
        return at + 32u;
    };
    for (uint32_t i = 0; i < 16; i++) w32(L + 4u * i, 0x00000000u);
    w32(L + 0x40u, 0x10000000u | ((S >> 8) & 0x0F0000u)); w32(L + 0x44u, 0x0A000000u | (S & 0xFFFFFFu));   // BASE + CALL S
    const uint32_t G0 = 0x0BFE0C00u;   // (G0: commands, then a JUMP into G: the walk must follow it)
    w32(L + 0x48u, 0x10000000u | ((G0 >> 8) & 0x0F0000u)); w32(L + 0x4Cu, 0x0A000000u | (G0 & 0xFFFFFFu));   // BASE + CALL G0
    w32(G0, 0x00000000u); w32(G0 + 4u, 0x00000000u); w32(G0 + 8u, 0x10000000u | ((G >> 8) & 0x0F0000u)); w32(G0 + 12u, 0x08000000u | (G & 0xFFFFFFu));   // NOP, NOP, BASE, JUMP G
    w32(L + 0x50u, 0x0C000000u);   // END
    w32(xfer(S, D), 0x0B000000u);   // RET
    { const uint32_t g = xfer(G, D2); for (uint32_t i = 0; i < 4; i++) w32(g + 4u * i, 0xF0000000u | i); }   // (unknown commands)
    uint8_t* const keep_dbg = g_dbg_rdram;
    if (g_ge_stale_test) g_ge_stale_test(L + 0x40u, 1);
    (void)ge_process_display_list(fake, L, 0);
    const bool s1 = r32(D) == 0xC0FFEE22u, g1 = r32(D2) == 0xC0FFEE22u; w32(D, 0); w32(D2, 0);
    if (g_ge_stale_test) g_ge_stale_test(L + 0x40u, 0);
    (void)ge_process_display_list(fake, L, 0);
    const bool g2 = r32(D2) == 0xC0FFEE22u;
    // Entering a stale line that holds data: list L2 JUMPs to its line 2 (a TRANSFER SRC -> D3, then unknown words), marked stale: the list must end on
    // entering it (D3 not written).
    const uint32_t L2 = 0x0BFE4000u, D3 = 0x0BFE5000u;
    w32(L2, 0x10000000u | ((L2 >> 8) & 0x0F0000u)); w32(L2 + 4u, 0x08000000u | ((L2 + 0x80u) & 0xFFFFFFu));   // BASE, JUMP line 2
    { const uint32_t g = xfer(L2 + 0x80u, D3); for (uint32_t i = 0; i < 4; i++) w32(g + 4u * i, 0xF0000000u | i); }
    if (g_ge_stale_test) g_ge_stale_test(L2 + 0x80u, 1);
    (void)ge_process_display_list(fake, L2, 0);
    if (g_ge_stale_test) g_ge_stale_test(L2 + 0x80u, 0);
    const bool e1 = r32(D3) == 0xC0FFEE22u;
    // a re-simulated list (no stale mark) CALLs G (a TRANSFER -> D2, then data): skipped while the list is a state-only
    // re-simulated one
    const uint32_t L3 = 0x0BFE6000u;
    w32(L3, 0x10000000u | ((G >> 8) & 0x0F0000u)); w32(L3 + 4u, 0x0A000000u | (G & 0xFFFFFFu)); w32(L3 + 8u, 0x0C000000u);   // BASE, CALL G, END
    w32(D2, 0);
    { const uint32_t keep = g_ge_cur_list_info[3]; g_ge_cur_list_info[3] = 1u; (void)ge_process_display_list(fake, L3, 0); g_ge_cur_list_info[3] = keep; }
    const bool r1 = r32(D2) == 0xC0FFEE22u;
    // (#236 part 2) the same CALL from a live list after a rollback (restore epoch 1): skipped too
    w32(D2, 0);
    { const uint32_t k3 = g_ge_cur_list_info[3], k2 = g_ge_cur_list_info[2]; g_ge_cur_list_info[3] = 0u; g_ge_cur_list_info[2] = 1u;
      (void)ge_process_display_list(fake, L3, 0); g_ge_cur_list_info[3] = k3; g_ge_cur_list_info[2] = k2; }
    const bool v1 = r32(D2) == 0xC0FFEE22u;
    // the same with FINISH between G's TRANSFER and its data: the walk must look past it (the finish callback is guest
    // code: off for this list)
    w32(G + 32u, 0x0F000000u); for (uint32_t i = 0; i < 4; i++) w32(G + 36u + 4u * i, 0xF0000000u | i);
    w32(D2, 0);
    { const uint32_t keep = g_ge_cur_list_info[3], fin = g_finish_fn; g_ge_cur_list_info[3] = 1u; g_finish_fn = 0; (void)ge_process_display_list(fake, L3, 0); g_ge_cur_list_info[3] = keep; g_finish_fn = fin; }
    const bool f1 = r32(D2) == 0xC0FFEE22u;
    g_dbg_rdram = keep_dbg;
    std::fprintf(stderr, "[GE_STALE_SELFTEST] %s; stale line 1: sub-list CALL %s, garbage CALL %s; written again: garbage CALL %s; JUMP onto a stale data line: %s; re-simulated list, garbage CALL: %s; live list after a rollback, garbage CALL: %s; CALL into FINISH then data: %s\n",
        g_ge_stale_test ? "hook on" : "no hook (GESTALE_OLD)", s1 ? "run" : "NOT RUN", g1 ? "RUN" : "skipped", g2 ? "run" : "NOT RUN", e1 ? "its TRANSFER RUN" : "list ended", r1 ? "RUN" : "skipped", v1 ? "RUN" : "skipped", f1 ? "RUN" : "skipped");
    std::free(fake);
}

GeListResult ge_process_display_list(
    uint8_t* rdram,
    uint32_t list_addr,
    uint32_t stall_addr
) {
    g_dbg_rdram = rdram;
    g_ge_slice_stall = stall_addr;
    ge_garbage_selftest();
    ge_stale_selftest();
    psp_prof::Scope prof_list(psp_prof::S_LIST);
    // Whatever way this list yields (END, stall, error), submit its pending
    // batched draw before returning to the queue.
    struct FlushOnExit { ~FlushOnExit() { ge_draw_flush(); } } flush_on_exit;
    uint32_t pc = list_addr;
    int prim_count = 0;
    int cmd_count = 0;

    // Call stack for CALL/RET
    std::array<GeCallStackEntry, GE_CALL_STACK_SIZE> call_stack{};
    int stack_ptr = 0;

    // Begin list: bind FBO, set viewport
    ge_texture_invalidate_hash_memo();   // the guest may have rewritten texture memory since the last session
    ge_draw_begin_list();

    // A list that ran into data (a battle abandoned mid-frame, a list buffer reused under a queued list) executes
    // garbage as commands and can break the persistent GE state (texture size exponents, BASE, ...) for every later
    // list. Such a slice (3+ unknown commands besides the game's own harmless 0xFF) puts the state back as it was at
    // its start.
    static const bool garbage_old = ENV_HOT("PSPRECOMP_GE_GARBAGE_OLD") != nullptr;
    struct GarbageGuard {
        GeState snap; int unk = 0; uint32_t pc0 = 0; const int* cmds; const bool on;   // (pc0: the first unknown command, for g_ge_garbage_probe)
        GarbageGuard(bool o, const int* c) : cmds(c), on(o) { if (on) snap = g_ge_state; }
        ~GarbageGuard() {
            if (!on || unk < 3) return;
            static int n = 0; if (n++ < 20) { extern uint32_t g_ge_cur_list_info[4]; std::fprintf(stderr, "[GE] a list ran into data (%d unknown commands): GE state restored to the start of the slice (uid %u, enqueued at restore epoch %u, now %u%s%s)\n", unk, g_ge_cur_list_info[0], g_ge_cur_list_info[1], g_ge_cur_list_info[2], (g_ge_cur_list_info[3] & 1u) ? ", state-only re-simulated list" : ", live list", (g_ge_cur_list_info[3] & 2u) ? ", a re-simulation is running" : ""); }
            if (n <= 20) {   // why the walk let this list's last CALL through: re-walk it as the CALL did (stall of the slice) and with no stall
                extern uint8_t* g_dbg_rdram; const uint32_t c = ge_nav_last_call();
                if (c && g_dbg_rdram) {
                    const bool on = ge_walk_targets(c); const bool v1 = ge_walk_is_list(g_dbg_rdram, c, g_ge_slice_stall); const char w1 = g_walk_why; const uint32_t a1 = g_walk_at;
                    const bool v0 = ge_walk_is_list(g_dbg_rdram, c, 0); const char w0 = g_walk_why; const uint32_t a0 = g_walk_at;
                    std::fprintf(stderr, "[GE_WALK_WHY] last CALL 0x%08X: walk %s now, slice stall 0x%08X: %s (%c at 0x%08X), no stall: %s (%c at 0x%08X); ge state base 0x%08X off 0x%08X\n",
                        c, on ? "on" : "OFF", g_ge_slice_stall, v1 ? "list" : "NOT a list", w1, a1, v0 ? "list" : "NOT a list", w0, a0, g_ge_state.base_addr, g_ge_state.offset_addr);
                }
            }
            if (g_ge_garbage_probe && n <= 20) { const uint32_t c = ge_nav_last_call(); if (c) g_ge_garbage_probe(c); if (pc0) g_ge_garbage_probe(((pc0 & ~0x3Fu) - 0x100u) | 1u); }   // (bit 0: around the first unknown command)
            g_ge_state = snap; g_ge_state_gen += 2; g_ge_xf_gen++;
        }
    } garbage_guard(!garbage_old, &cmd_count);
    // Garbage containment: a slice that met unknown commands is running data, not a list. Its TRANSFERs into main RAM
    // and SIGNAL callbacks (guest code) are dropped, and the list ends at its 3rd unknown command (state restored by
    // the guard above), so garbage never writes guest memory: the copies' memory stays equal even when one copy's GE
    // ran stale bytes after a rollback.
    static const bool garbage_drop = !(ENV_HOT("PSPRECOMP_GE_GARBAGE_DROP_OLD") && ENV_HOT("PSPRECOMP_GE_GARBAGE_DROP_OLD")[0] == '1');

    // Clear log-once flags for this list (allow re-warn per list)
    // Actually, keep across lists to avoid spam -- only clear on init

    uint32_t stale_ln = 0xFFFFFFFFu;   // (g_ge_stale_line: checked once each time the pc enters a 64-byte line)
    int zeros = 0;
    while (cmd_count < GE_MAX_COMMANDS) {
        g_ge_cur_pc = pc;
        if (g_ge_stale_line && (pc >> 6) != stale_ln) {
            stale_ln = pc >> 6;
            if (g_ge_stale_line(pc) && !ge_walk_is_list(rdram, pc, stall_addr, false)) {
                ge_stale_refused(list_addr, pc, pc, 'E');
                g_total_lists++;
                return GeListResult{pc, true, prim_count};
            }
        }
        // Stall check
        if (stall_addr != 0 && pc >= stall_addr) {
            if (g_ge_trace) {
                std::fprintf(stderr,
                    "[GE] Hit stall addr 0x%08X at pc 0x%08X\n",
                    stall_addr, pc);
            }
            // Return stalled result — caller keeps the list alive
            return GeListResult{pc, false, prim_count};
        }

        if (g_ge_hud_mark && (pc & 0x0FFFFFFFu) == g_ge_hud_mark) { ge_draw_hud_split(rdram, g_ge_state); ge_draw_pointer_release(rdram); g_ge_hud_hidden = ge_draw_hide_hud(); }
        uint32_t word = psp_mem_read<uint32_t>(rdram, pc);
        uint8_t cmd = static_cast<uint8_t>(word >> 24);
        uint32_t data = word & 0x00FFFFFF;

        // A zero word is a NOP: a list that jumped into empty memory read 16 MB of them up to the command limit (a hitch
        // each time it was run). 16 KB of zeros are no list: dropped, GE state restored by the guard above.
        if (word != 0) zeros = 0;
        else if (++zeros >= 4096) {
            static const bool old = ENV_HOT("PSPRECOMP_GE_ZEROS_OLD") != nullptr;
            if (!old) {
                static int n = 0; if (n++ < 10) { std::fprintf(stderr, "[GE] a list ran into empty memory at pc=0x%08X (list 0x%08X dropped)\n", pc, list_addr); ge_nav_dump(pc, "empty memory"); }
                garbage_guard.unk = 3; g_total_lists++;
                return GeListResult{pc, true, prim_count};
            }
        }

        // PSPRECOMP_GE_WATCH=<hex addr>: log every change of that guest word as
        // seen at command-fetch time (debug aid: who patches a list word).
        static const uint32_t watch_addr = ENV_HOT("PSPRECOMP_GE_WATCH")
            ? (uint32_t)std::strtoul(ENV_HOT("PSPRECOMP_GE_WATCH"), nullptr, 16) : 0;
        if (watch_addr) {
            static uint32_t last = 0xDEADBEEF; static int n = 0;
            uint32_t cur = psp_mem_read<uint32_t>(rdram, watch_addr);
            if (cur != last && n < 200) {
                n++;
                std::fprintf(stderr, "[WATCH] %08X: %08X -> %08X (list pc=%08X)\n", watch_addr, last, cur, pc);
                last = cur;
            }
        }
        // PSPRECOMP_GE_HEXDUMP=<hex addr>:<hex len>: hex-dump guest memory once,
        // at the PSPRECOMP_GE_HEXDUMP_AFTER'th skinned (vtype 0x431A) PRIM.
        {
            static const char* hd = ENV_HOT("PSPRECOMP_GE_HEXDUMP");
            static long hd_after = ENV_HOT("PSPRECOMP_GE_HEXDUMP_AFTER")
                ? std::atol(ENV_HOT("PSPRECOMP_GE_HEXDUMP_AFTER")) : 1;
            static long hd_n = 0; static bool hd_done = false;
            if (hd && !hd_done && cmd == GE_CMD_PRIM && g_ge_state.vertex_type == 0x431Au && ++hd_n >= hd_after) {
                hd_done = true;
                uint32_t a = (uint32_t)std::strtoul(hd, nullptr, 16);
                const char* c = std::strchr(hd, ':');
                uint32_t len = c ? (uint32_t)std::strtoul(c + 1, nullptr, 16) : 256;
                for (uint32_t o = 0; o < len; o += 16) {
                    std::fprintf(stderr, "[HEX] %08X:", a + o);
                    for (uint32_t k = 0; k < 16; k += 4)
                        std::fprintf(stderr, " %08X", psp_mem_read<uint32_t>(rdram, a + o + k));
                    std::fprintf(stderr, "\n");
                }
            }
        }
        // PSPRECOMP_GE_MEMDUMP=<path>: write rdram[0..0x4200000) = RAM 0x08000000.. then VRAM at +0x4000000 to a file at the
        // first skinned (vtype 0x431A) PRIM, for offline analysis.
        {
            static const char* md = ENV_HOT("PSPRECOMP_GE_MEMDUMP");
            static bool md_done = false;
            static long md_after = ENV_HOT("PSPRECOMP_GE_MEMDUMP_AFTER") ? std::atol(ENV_HOT("PSPRECOMP_GE_MEMDUMP_AFTER")) : 1;
            static long md_n = 0;
            if (md && !md_done && cmd == GE_CMD_PRIM && g_ge_state.vertex_type == 0x431Au && ++md_n >= md_after) {
                md_done = true;
                if (FILE* f = std::fopen(md, "wb")) {
                    std::fwrite(rdram, 1, 0x04200000u, f);
                    std::fclose(f);
                    std::fprintf(stderr, "[GE] memdump written to %s\n", md);
                }
            }
        }
        // PSPRECOMP_GE_RING_DUMP=<prim#>: keep the last 512 commands and dump
        // them at the <n>th non-through PRIM with >= 3 vertices (debug aid).
        static const long ring_at = ENV_HOT("PSPRECOMP_GE_RING_DUMP")
            ? std::atol(ENV_HOT("PSPRECOMP_GE_RING_DUMP")) : 0;
        static uint32_t ring_pc[1 << 17], ring_w[1 << 17];
        static unsigned ring_n = 0;
        static long ring_prims = 0;
        if (ring_at) {
            ring_pc[ring_n & 0x1FFFF] = pc; ring_w[ring_n & 0x1FFFF] = word; ring_n++;
            static const unsigned ring_vt = ENV_HOT("PSPRECOMP_GE_RING_VTYPE")
                ? (unsigned)std::strtoul(ENV_HOT("PSPRECOMP_GE_RING_VTYPE"), nullptr, 16) : 0;
            if (cmd == GE_CMD_PRIM && !(g_ge_state.vertex_type & 0x800000u)
                && (ring_vt == 0 || g_ge_state.vertex_type == ring_vt)
                && (data & 0xFFFF) >= 3 && ++ring_prims == ring_at) {
                static const long ring_len = ENV_HOT("PSPRECOMP_GE_RING_LEN")
                    ? std::atol(ENV_HOT("PSPRECOMP_GE_RING_LEN")) : 512;
                const unsigned want = (unsigned)std::min<long>(ring_len, 1 << 17);
                for (unsigned k = ring_n > want ? ring_n - want : 0; k < ring_n; k++) {
                    const uint32_t w = ring_w[k & 0x1FFFF];
                    const uint32_t c = w >> 24;
                    if (c == 0x2B || c == 0x3B || c == 0x3D || c == 0x3F || c == 0x41 || c == 0) continue;
                    std::fprintf(stderr, "[RING] %08X: %08X\n", ring_pc[k & 0x1FFFF], w);
                }
            }
        }

        if (g_ge_trace) {
            std::fprintf(stderr,
                "[GE:0x%08X] cmd=0x%02X data=0x%06X\n",
                pc, cmd, data);
        }

        switch (cmd) {   // commands whose effect never reaches a draw's batch key leave g_ge_state_gen alone
        case GE_CMD_NOP: case GE_CMD_VADDR: case GE_CMD_IADDR: case GE_CMD_PRIM: case GE_CMD_JUMP: case GE_CMD_BJUMP:
        case GE_CMD_CALL: case GE_CMD_RET: case GE_CMD_BASE: case GE_CMD_OFFSETADDR: case GE_CMD_ORIGIN:
            break;
        default:
            g_ge_state_gen++;
        }
        switch (cmd) {
        // ---- Control flow ----
        case GE_CMD_NOP:
            if (data >> 16 == 0xA5) g_ge_state.mark = data & 0xFFFF;
            break;

        case GE_CMD_END:
            if (g_ge_trace) {
                std::fprintf(stderr,
                    "[GE] END at 0x%08X (%d PRIMs, %d cmds)\n",
                    pc, prim_count, cmd_count);
            }
            ge_draw_end_list();   // marks front buffer dirty (liveness net)
            g_total_lists++;
            // Present is decoupled from list completion: it is driven only by the guest's page-flip
            // (sceDisplaySetFrameBuf), with ge_draw_present_if_stale as a no-flip safety net.
            return GeListResult{pc + 4, true, prim_count};

        case GE_CMD_FINISH: {
            ge_texture_invalidate_hash_memo();
            ge_draw_list_end();  // flush (the finish callback runs guest code); GE_SYNC=2 waits for the GPU here
            // FINISH signals that the display list is complete. It fires the game's registered finish callback
            // (sceGeSetCallback finish_func) with a0 = FINISH data & 0xffff (the token embedded in the list, 0xffff for
            // the frame tick) and a1 = the registered finish arg. The handler pushes a stack frame, so it needs a valid
            // guest sp.
            if (g_finish_fn != 0 && !g_ge_no_callbacks) {
                FuncPtr fn = RECOMP_LOOKUP(g_finish_fn);
                if (fn) {
                    static bool finish_logged = false;
                    if (!finish_logged) {
                        std::fprintf(stderr,
                            "[GE] finish-cb fn=0x%08X token=0x%04X "
                            "arg=0x%08X\n",
                            g_finish_fn, data & 0xFFFF, g_finish_arg);
                        finish_logged = true;
                    }
                    recomp_context fin_ctx{};
                    fin_ctx.r[4] = static_cast<int64_t>(data & 0xFFFF);
                    fin_ctx.r[5] = static_cast<int64_t>(g_finish_arg);
                    fin_ctx.r[29] = static_cast<int32_t>(
                        ge_cb_stack(rdram));
                    fn(rdram, &fin_ctx);
                } else {
                    static bool finish_miss_logged = false;
                    if (!finish_miss_logged) {
                        std::fprintf(stderr,
                            "[GE] FINISH: RECOMP_LOOKUP(0x%08X) MISS\n",
                            g_finish_fn);
                        finish_miss_logged = true;
                    }
                }
            }
            break;
        }

        case GE_CMD_SIGNAL: {
            ge_texture_invalidate_hash_memo();
            ge_draw_flush();  // the signal callback runs guest code
            // SIGNAL behaviors 0x10/0x11/0x12 are GE flow control
            // (PPSSPP GPUCommon::ProcessSignal): JUMP/CALL/RET. They
            // pair with the following END word, whose low 16 bits
            // supply the low half of the target address. The paired
            // END is consumed (skipped) -- it is NOT a list-end.
            // These must NOT fire the user signal callback.
            uint32_t behavior = (data >> 16) & 0xFF;
            uint32_t signal_val = data & 0xFFFF;
            if (behavior == 0x10 || behavior == 0x11) {
                uint32_t end_data =
                    psp_mem_read<uint32_t>(rdram, pc + 4);
                uint32_t target =
                    ((signal_val << 16) | (end_data & 0xFFFF))
                    & 0xFFFFFFFC;  // PPSSPP parity: keep bits 28-31
                                   // so uncached-space pcs still
                                   // compare against stall_addr
                if (g_ge_trace) {
                    std::fprintf(stderr,
                        "[GE] SIGNAL %s at 0x%08X -> 0x%08X\n",
                        behavior == 0x11 ? "CALL" : "JUMP",
                        pc, target);
                }
                if (behavior == 0x11) {
                    if (stack_ptr >= GE_CALL_STACK_SIZE) {
                        // PPSSPP behavior: ignore the call, skip the
                        // paired END and keep processing (do not park
                        // the list as stalled).
                        std::fprintf(stderr,
                            "[GE] SIGNAL CALL stack overflow "
                            "at 0x%08X -- skipping\n", pc);
                        pc += 4;
                        break;
                    }
                    // Return to the word AFTER the paired END
                    call_stack[stack_ptr].pc = pc + 8;
                    call_stack[stack_ptr].offset_addr =
                        g_ge_state.offset_addr;
                    call_stack[stack_ptr].base_addr =
                        g_ge_state.base_addr;
                    stack_ptr++;
                }
                pc = target - 4;  // -4: pc += 4 at end of loop
                break;
            }
            if (behavior == 0x12) {
                if (stack_ptr <= 0) {
                    std::fprintf(stderr,
                        "[GE] SIGNAL RET with empty stack "
                        "at 0x%08X\n", pc);
                    // Skip the paired END and keep processing --
                    // do not treat it as list-end.
                    pc += 4;
                    break;
                }
                stack_ptr--;
                g_ge_state.offset_addr =
                    call_stack[stack_ptr].offset_addr;
                g_ge_state.base_addr =
                    call_stack[stack_ptr].base_addr;
                if (g_ge_trace) {
                    std::fprintf(stderr,
                        "[GE] SIGNAL RET at 0x%08X -> 0x%08X\n",
                        pc, call_stack[stack_ptr].pc);
                }
                pc = call_stack[stack_ptr].pc - 4;
                break;
            }
            // Fire the registered GE signal callback, as the PSP GE interrupt handler does on a SIGNAL command during
            // list processing. The game's callback calls sceKernelSetEventFlag, which wakes the thread that calls
            // sceKernelSignalSema(uid=259).
            std::fprintf(stderr,
                "[GE] SIGNAL cmd at 0x%08X data=0x%06X fn=0x%08X\n",
                pc, data, g_signal_fn);
            if (garbage_guard.unk > 0) {   // (diagnostic, see GE_GARBAGE_XFER) a SIGNAL met after unknown commands: guest code run from garbage
                static int gs = 0; if (gs++ < 50) std::fprintf(stderr, "[GE_GARBAGE_SIGNAL] after %d unknown commands, list 0x%08X pc 0x%08X fn 0x%08X%s\n", garbage_guard.unk, list_addr, pc, g_signal_fn, garbage_drop ? " (dropped)" : "");
                if (garbage_drop) break;
            }
            if (g_signal_fn != 0 && !g_ge_no_callbacks) {
                FuncPtr fn = RECOMP_LOOKUP(g_signal_fn);
                if (fn) {
                    recomp_context sig_ctx{};
                    // a0 = SIGNAL data & 0xffff (the in-list token),
                    // matching the FINISH path. The handler runs guest
                    // code, so give it the carved guest stack.
                    sig_ctx.r[4] = static_cast<int64_t>(data & 0xFFFF);
                    sig_ctx.r[5] = static_cast<int64_t>(g_signal_arg);
                    sig_ctx.r[29] = static_cast<int32_t>(
                        ge_cb_stack(rdram));
                    fn(g_signal_rdram ? g_signal_rdram : rdram, &sig_ctx);
                } else {
                    std::fprintf(stderr,
                        "[GE] SIGNAL: RECOMP_LOOKUP(0x%08X) MISS\n",
                        g_signal_fn);
                }
            }
            break;
        }

        case GE_CMD_JUMP: {
            uint32_t target = resolve_addr(data & 0x00FFFFFC);
            if (g_ge_stale_line && g_ge_stale_line(pc) && !ge_walk_is_list(rdram, target, stall_addr)) {   // (stale line, target is not a list: see ge_walk_is_list)
                ge_stale_refused(list_addr, pc, target, 'J');
                g_total_lists++;
                return GeListResult{pc, true, prim_count};
            }
            if (ge_walk_targets(target) && !ge_walk_is_list(rdram, target, stall_addr)) { ge_resim_refused(list_addr, pc, target, 'J'); g_total_lists++; return GeListResult{pc, true, prim_count}; }
            ge_nav_note(pc, target, 'J', stack_ptr);
            pc = target - 4;  // -4 because pc += 4 at end of loop
            break;
        }

        case GE_CMD_CALL: {
            if (stack_ptr >= GE_CALL_STACK_SIZE) {
                std::fprintf(stderr,
                    "[GE] CALL stack overflow at 0x%08X (list dropped)\n", pc);
                g_total_lists++;
                return GeListResult{pc, true, prim_count};   // (a damaged list: dropped, never left "stalled")
            }
            if (g_ge_stale_line && g_ge_stale_line(pc)) {
                const uint32_t t = resolve_addr(data & 0x00FFFFFC);
                if (!ge_walk_is_list(rdram, t, stall_addr)) { ge_stale_refused(list_addr, pc, t, 'C'); break; }   // (the CALL is skipped, the list goes on)
            }
            if (const uint32_t t = resolve_addr(data & 0x00FFFFFC); ge_walk_targets(t)) {
                if (!ge_walk_is_list(rdram, t, stall_addr)) { ge_resim_refused(list_addr, pc, t, 'C'); break; }
            }
            call_stack[stack_ptr].pc = pc + 4;
            call_stack[stack_ptr].offset_addr =
                g_ge_state.offset_addr;
            call_stack[stack_ptr].base_addr =
                g_ge_state.base_addr;
            stack_ptr++;
            uint32_t target = resolve_addr(data & 0x00FFFFFC);
            ge_nav_note(pc, target, 'C', stack_ptr);
            { extern bool ge_draw_dyn_trace_active(); if (ge_draw_dyn_trace_active()) std::fprintf(stderr, "[DT]   CALL at=%08X -> %08X depth=%d\n", pc, target, stack_ptr); }
            pc = target - 4;
            break;
        }

        case GE_CMD_RET: {
            if (stack_ptr <= 0) {
                std::fprintf(stderr,
                    "[GE] RET with empty stack at 0x%08X (list dropped)\n", pc);
                // A list that runs into a RET of a sub-list has no END: it was damaged (written under the GE, or memory put back by the rollback netcode). Resuming
                // it never helps, and leaving it "stalled" jams every later DrawSync (1 frame/s): the rest of the list is dropped like an END.
                g_total_lists++;
                return GeListResult{pc, true, prim_count};
            }
            stack_ptr--;
            g_ge_state.offset_addr =
                call_stack[stack_ptr].offset_addr;
            g_ge_state.base_addr =
                call_stack[stack_ptr].base_addr;
            pc = call_stack[stack_ptr].pc - 4;
            break;
        }

        case GE_CMD_BJUMP:
            // Bounding box conditional jump -- skip for Phase 5
            break;

        // ---- Address / type ----
        case GE_CMD_BASE:
            g_ge_state.base_addr = (data << 8) & 0xFF000000;
            break;

        case GE_CMD_OFFSETADDR:
            g_ge_state.offset_addr = data << 8;
            {
                static int n = 0;
                if (n++ < 40)
                    std::fprintf(stderr, "[GE] OFFSETADDR 0x%08X at pc=0x%08X\n", g_ge_state.offset_addr, pc);
            }
            break;

        case GE_CMD_ORIGIN:
            g_ge_state.offset_addr = pc;
            {
                static int n = 0;
                if (n++ < 40)
                    std::fprintf(stderr, "[GE] ORIGIN at pc=0x%08X\n", pc);
            }
            break;

        case GE_CMD_VADDR:
            g_ge_state.vertex_addr = resolve_addr(data);
            break;

        case GE_CMD_IADDR:
            g_ge_state.index_addr = resolve_addr(data);
            break;

        case GE_CMD_VERTEXTYPE:
            g_ge_state.vertex_type = data;
            break;

        // ---- PRIM (draw) ----
        case GE_CMD_PRIM: {
            if (g_ge_state.texture_enable) ge_xhi_note("tex", (g_ge_state.tex_addr[0] & 0xFFFFFFu) | ((g_ge_state.tex_bufw[0] & 0xFF0000u) << 8), pc);
            int prim_type = (data >> 16) & 0x7;
            int count = data & 0xFFFF;
            prim_count++;
            g_total_prims++;
            if (!g_first_prim_logged) {
                std::fprintf(stderr,
                    "[GE] First PRIM command received! "
                    "list_id=%d type=%d count=%d\n",
                    g_total_lists, prim_type, count);
                g_first_prim_logged = true;
            }
            if (g_ge_trace) {
                std::fprintf(stderr,
                    "[GE] PRIM type=%d count=%d "
                    "vtype=0x%06X vaddr=0x%08X\n",
                    prim_type, count,
                    g_ge_state.vertex_type,
                    g_ge_state.vertex_addr);
            }
            {
                // Always-on cheap stats: how many 3D PRIMs fetch from a null vertex pointer.
                static unsigned long n3d = 0, n3d_null = 0, n3d_nulltex = 0;
                if (!(g_ge_state.vertex_type & 0x800000u) && count >= 3) {
                    n3d++;
                    if ((g_ge_state.vertex_addr & 0x0FFFFFFFu) < 0x08000000u
                        && (g_ge_state.vertex_addr & 0x0F000000u) == 0) n3d_null++;
                    if (g_ge_state.texture_enable && g_ge_state.tex_addr[0] == 0) n3d_nulltex++;
                    if (n3d % 50000 == 0 && (n3d <= 250000 || n3d % 5000000 == 0))
                        std::fprintf(stderr, "[GE_3D_STATS] 3d prims=%lu null-vertex-ptr=%lu null-tex-addr=%lu\n", n3d, n3d_null, n3d_nulltex);
                }
            }
            if (!g_ge_skip_draws && !g_ge_hud_hidden && !(g_ge_hud_mark && ge_draw_pointer_hold(rdram, prim_type, count))) ge_draw_prim(rdram, prim_type, count);
            // The GE advances its vertex (or index) pointer past the vertices
            // a PRIM consumed, so back-to-back PRIMs without a new VADDR walk
            // through the buffer (PPSSPP AdvanceVerts).
            {
                const int idx = ge_vtype_idx(g_ge_state.vertex_type);
                if (idx != GE_VTYPE_IDX_NONE) {
                    g_ge_state.index_addr += static_cast<uint32_t>(count)
                        * (idx == GE_VTYPE_IDX_8BIT ? 1u : idx == GE_VTYPE_IDX_16BIT ? 2u : 4u);
                } else {
                    g_ge_state.vertex_addr += static_cast<uint32_t>(count)
                        * static_cast<uint32_t>(ge_vertex_stride(g_ge_state.vertex_type));
                }
            }
            break;
        }

        // ---- Matrix data ----
        case GE_CMD_WORLDMATRIXNUMBER:
            g_ge_state.world_mtx_num = data & 0xF;
            break;
        case GE_CMD_WORLDMATRIXDATA:
            if (g_ge_state.world_mtx_num < 12) {
                g_ge_xf_gen++;
                g_ge_state.world_matrix[
                    g_ge_state.world_mtx_num++] =
                    data_to_float(data);
            }
            break;

        case GE_CMD_VIEWMATRIXNUMBER:
            g_ge_state.view_mtx_num = data & 0xF;
            break;
        case GE_CMD_VIEWMATRIXDATA:
            {   // PSPRECOMP_VM_LOG=<n>: log the list address of the first view-matrix word (camera hunt)
                static int vm_left = ENV_HOT("PSPRECOMP_VM_LOG") ? std::atoi(ENV_HOT("PSPRECOMP_VM_LOG")) : 0;
                if (vm_left > 0 && data_to_float(data) != 0.f && data_to_float(data) != 1.f) {
                    vm_left--;
                    std::fprintf(stderr, "[VM] list word @%08X = %08X (%g) idx=%u\n", g_ge_cur_pc, data, data_to_float(data), (unsigned)g_ge_state.view_mtx_num);
                }
            }
            if (g_ge_state.view_mtx_num < 12) {
                g_ge_xf_gen++;
                g_ge_state.view_matrix[
                    g_ge_state.view_mtx_num++] =
                    data_to_float(data);
                if (g_ge_state.view_mtx_num == 12) psp_debug_cam_view(g_ge_state.view_matrix);   // debug camera (psp_debug_cam.h)
            }
            break;

        case GE_CMD_PROJMATRIXNUMBER:
            g_ge_state.proj_mtx_num = data & 0xF;
            break;
        case GE_CMD_PROJMATRIXDATA:
            if (g_ge_state.proj_mtx_num < 16) {
                g_ge_xf_gen++;
                g_ge_state.proj_matrix[
                    g_ge_state.proj_mtx_num++] =
                    data_to_float(data);
                if (g_ge_state.proj_mtx_num == 16) {
                    static const bool plog = ENV_HOT("PSPRECOMP_PROJLOG") != nullptr;
                    const float* q = g_ge_state.proj_matrix; float b0 = q[0], b5 = q[5];
                    ge_apply_fov(g_ge_state.proj_matrix);
                    if (plog) std::fprintf(stderr, "[PROJ] in %.4f %.4f out %.4f %.4f w11 %.2f w15 %.2f\n", b0, b5, q[0], q[5], q[11], q[15]);
                }
            }
            break;

        case GE_CMD_BONEMATRIXNUMBER:
            g_ge_state.bone_mtx_num = data & 0x7F;
            break;
        case GE_CMD_BONEMATRIXDATA:
            static const bool bone_trace = ENV_HOT("PSPRECOMP_BONE_TRACE") != nullptr;
            if (bone_trace) {
                static int bt = 0;
                if (bt++ < 600)
                    std::fprintf(stderr, "[BONE] idx=%u raw=0x%06X f=%g\n",
                        (unsigned)g_ge_state.bone_mtx_num, data & 0xFFFFFF, data_to_float(data));
            }
            if (g_ge_state.bone_mtx_num < 96) {
                g_ge_xf_gen++;
                g_ge_bone_slot_last[g_ge_state.bone_mtx_num / 12] = g_ge_skin_prim_seq;
                g_ge_state.bone_matrix[
                    g_ge_state.bone_mtx_num++] =
                    data_to_float(data);
            }
            break;

        case GE_CMD_TGENMATRIXNUMBER:
            g_ge_state.tgen_mtx_num = data & 0xF;
            break;
        case GE_CMD_TGENMATRIXDATA:
            if (g_ge_state.tgen_mtx_num < 12) {
                g_ge_xf_gen++;
                g_ge_state.tgen_matrix[
                    g_ge_state.tgen_mtx_num++] =
                    data_to_float(data);
            }
            break;

        // ---- Viewport ----
        case GE_CMD_VIEWPORTXSCALE:
            g_ge_state.viewport_x_scale = data_to_float(data);
            break;
        case GE_CMD_VIEWPORTYSCALE:
            g_ge_state.viewport_y_scale = data_to_float(data);
            break;
        case GE_CMD_VIEWPORTZSCALE:
            g_ge_state.viewport_z_scale = data_to_float(data);
            break;
        case GE_CMD_VIEWPORTXCENTER:
            g_ge_state.viewport_x_center = data_to_float(data);
            break;
        case GE_CMD_VIEWPORTYCENTER:
            g_ge_state.viewport_y_center = data_to_float(data);
            break;
        case GE_CMD_VIEWPORTZCENTER:
            g_ge_state.viewport_z_center = data_to_float(data);
            break;

        case GE_CMD_TEXSCALEU:
            g_ge_state.tex_scale_u = data_to_float(data); g_ge_xf_gen++;
            break;
        case GE_CMD_TEXSCALEV:
            g_ge_state.tex_scale_v = data_to_float(data); g_ge_xf_gen++;
            break;
        case GE_CMD_TEXOFFSETU:
            g_ge_state.tex_offset_u = data_to_float(data); g_ge_xf_gen++;
            break;
        case GE_CMD_TEXOFFSETV:
            g_ge_state.tex_offset_v = data_to_float(data); g_ge_xf_gen++;
            break;

        case GE_CMD_OFFSETX:
            g_ge_state.offset_x = data;
            break;
        case GE_CMD_OFFSETY:
            g_ge_state.offset_y = data;
            break;

        // ---- Texture state ----
        case GE_CMD_TEXADDR0: case GE_CMD_TEXADDR1:
        case GE_CMD_TEXADDR2: case GE_CMD_TEXADDR3:
        case GE_CMD_TEXADDR4: case GE_CMD_TEXADDR5:
        case GE_CMD_TEXADDR6: case GE_CMD_TEXADDR7:
            g_ge_state.tex_addr[cmd - GE_CMD_TEXADDR0] = data;
            break;

        case GE_CMD_TEXBUFWIDTH0: case GE_CMD_TEXBUFWIDTH1:
        case GE_CMD_TEXBUFWIDTH2: case GE_CMD_TEXBUFWIDTH3:
        case GE_CMD_TEXBUFWIDTH4: case GE_CMD_TEXBUFWIDTH5:
        case GE_CMD_TEXBUFWIDTH6: case GE_CMD_TEXBUFWIDTH7:
            g_ge_state.tex_bufw[cmd - GE_CMD_TEXBUFWIDTH0] = data;
            break;

        case GE_CMD_TEXSIZE0: case GE_CMD_TEXSIZE1:
        case GE_CMD_TEXSIZE2: case GE_CMD_TEXSIZE3:
        case GE_CMD_TEXSIZE4: case GE_CMD_TEXSIZE5:
        case GE_CMD_TEXSIZE6: case GE_CMD_TEXSIZE7:
            g_ge_state.tex_size[cmd - GE_CMD_TEXSIZE0] = data;
            break;

        case GE_CMD_TEXFORMAT:
            g_ge_state.tex_format = data & 0xF;
            break;
        case GE_CMD_TEXMODE:
            g_ge_state.tex_mode = data;
            break;
        case GE_CMD_TEXFUNC:
            g_ge_state.tex_func = data & 0x7;
            g_ge_state.tex_func_rgba = (data & 0x100) != 0;
            g_ge_state.tex_func_double = (data & 0x10000) != 0;
            break;
        case GE_CMD_TEXFILTER:
            g_ge_state.tex_filter = data;
            break;
        case GE_CMD_TEXWRAP:
            g_ge_state.tex_wrap = data;
            break;
        case GE_CMD_TEXENVCOLOR:
            g_ge_state.tex_env_color = data;
            break;
        case GE_CMD_TEXFLUSH:
        case GE_CMD_TEXSYNC:
            break;  // No-op for our implementation

        // ---- CLUT ----
        case GE_CMD_CLUTADDR:
            g_ge_state.clut_addr = data;
            break;
        case GE_CMD_CLUTADDRUPPER:
            g_ge_state.clut_addr_upper = data;
            break;
        case GE_CMD_CLUTFORMAT:
            g_ge_state.clut_format = data;
            break;
        case GE_CMD_LOADCLUT:
            ge_xhi_note("clut", (g_ge_state.clut_addr & 0xFFFFFFu) | ((g_ge_state.clut_addr_upper << 8) & 0xFF000000u), pc);
            // The palette itself is read from guest memory at texture bind; the block count is kept for the
            // PPSSPP-compatible texture pack key (psp_tex_pack.h).
            g_ge_state.clut_load_blocks = data & 0x3F;
            break;

        // ---- Enable flags ----
        case GE_CMD_TEXTUREMAPENABLE:
            g_ge_state.texture_enable = (data & 1) != 0;
            break;
        case GE_CMD_LIGHTINGENABLE:
            g_ge_state.lighting_enable = (data & 1) != 0;
            break;
        case GE_CMD_ALPHABLENDENABLE:
            g_ge_state.alpha_blend_enable = (data & 1) != 0;
            break;
        case GE_CMD_ALPHATESTENABLE:
            g_ge_state.alpha_test_enable = (data & 1) != 0;
            break;
        case GE_CMD_ZTESTENABLE:
            g_ge_state.depth_test_enable = (data & 1) != 0;
            break;
        case GE_CMD_CULLFACEENABLE:
            g_ge_state.cull_enable = (data & 1) != 0;
            break;
        case GE_CMD_FOGENABLE:
            g_ge_state.fog_enable = (data & 1) != 0;
            break;
        case GE_CMD_STENCILTESTENABLE:
            g_ge_state.stencil_test_enable = (data & 1) != 0;
            break;
        case GE_CMD_COLORTESTENABLE:
            g_ge_state.color_test_enable = (data & 1) != 0;
            break;

        // Ignored enable flags (no effect in Phase 5)
        case GE_CMD_LIGHTENABLE0: case GE_CMD_LIGHTENABLE1:
        case GE_CMD_LIGHTENABLE2: case GE_CMD_LIGHTENABLE3:
            g_ge_state.light_enable[cmd - GE_CMD_LIGHTENABLE0] = (data & 1) != 0;
            break;
        case GE_CMD_DEPTHCLAMPENABLE:
        case GE_CMD_DITHERENABLE:
        case GE_CMD_ANTIALIASENABLE:
        case GE_CMD_PATCHCULLENABLE:
        case GE_CMD_LOGICOPENABLE:
            break;

        // ---- Render state ----
        case GE_CMD_CLEARMODE:
            g_ge_state.clear_mode = (data & 1) != 0;
            g_ge_state.clear_flags = (data >> 8) & 0x7;
            break;

        case GE_CMD_BLENDMODE:
            g_ge_state.blend_mode = data;
            break;
        case GE_CMD_BLENDFIXEDA:
            g_ge_state.blend_fix_a = data;
            break;
        case GE_CMD_BLENDFIXEDB:
            g_ge_state.blend_fix_b = data;
            break;

        case GE_CMD_ALPHATEST:
            g_ge_state.alpha_test = data;
            break;
        case GE_CMD_STENCILTEST:
            g_ge_state.stencil_test = data;
            break;
        case GE_CMD_STENCILOP:
            g_ge_state.stencil_op = data;
            break;
        case GE_CMD_ZTEST:
            g_ge_state.depth_func = data & 0x7;
            break;
        case GE_CMD_ZWRITEDISABLE:
            g_ge_state.depth_write_disable = (data & 1) != 0;
            break;
        case GE_CMD_CULL:
            g_ge_state.cull_face = data & 1;
            break;

        // ---- Framebuffer ----
        case GE_CMD_FRAMEBUFPTR:
            g_ge_state.framebuf_ptr = data;
            ge_draw_note_framebufptr();
            // Bind-on-FRAMEBUFPTR: a list that switches its render target mid-stream (clear buffer A then draw buffer
            // B) must composite into the right per-address FBO. Cheap (a bind).
            ge_draw_select_target(g_ge_state.framebuf_ptr);
            break;
        case GE_CMD_FRAMEBUFWIDTH:
            g_ge_state.framebuf_width = data;
            break;
        case GE_CMD_FRAMEBUFPIXFORMAT:
            g_ge_state.framebuf_format = data & 0x3;
            break;

        // ---- Material / ambient ----
        case GE_CMD_SHADEMODE:
            g_ge_state.shade_mode = data & 1;
            break;
        case GE_CMD_AMBIENTCOLOR:
            g_ge_state.ambient_color = data;
            break;
        case GE_CMD_AMBIENTALPHA:
            g_ge_state.ambient_alpha = data;
            break;
        case GE_CMD_MATERIALEMISSIVE:
            g_ge_state.material_emissive = data;
            break;
        case GE_CMD_MATERIALAMBIENT:
            g_ge_state.material_ambient = data;
            break;
        case GE_CMD_MATERIALALPHA:
            g_ge_state.material_alpha = data & 0xFF;
            break;
        case GE_CMD_MATERIALDIFFUSE:
            g_ge_state.material_diffuse = data;
            break;

        // ---- Fog ----
        case GE_CMD_FOGCOLOR:
            g_ge_state.fog_color = data;
            break;
        case GE_CMD_FOG1:
        case GE_CMD_FOG2:
            break;  // Store if needed later

        // ---- Region / scissor ----
        case GE_CMD_REGION1:
            g_ge_state.region1 = data;
            break;
        case GE_CMD_REGION2:
            g_ge_state.region2 = data;
            break;
        case GE_CMD_SCISSOR1:
            g_ge_state.scissor1 = data;
            break;
        case GE_CMD_SCISSOR2:
            g_ge_state.scissor2 = data;
            break;
        case GE_CMD_MINZ:
            g_ge_state.min_z = data & 0xFFFFu;
            break;
        case GE_CMD_MAXZ:
            g_ge_state.max_z = data & 0xFFFFu;
            break;

        // ---- Depth / Z buffer ----
        case GE_CMD_ZBUFPTR:
        case GE_CMD_ZBUFWIDTH:
            break;  // Not needed for Phase 5

        // ---- Mask ----
        case GE_CMD_MASKRGB:
            g_ge_state.mask_rgb = data & 0xFFFFFFu;
            break;
        case GE_CMD_MASKALPHA:
            g_ge_state.mask_alpha = data & 0xFFu;
            break;

        // ---- Color test ----
        case GE_CMD_COLORTEST:
            g_ge_state.color_test = data;
            break;
        case GE_CMD_COLORREF:
            g_ge_state.color_ref = data & 0xFFFFFFu;
            break;
        case GE_CMD_COLORTESTMASK:
            g_ge_state.color_test_mask = data & 0xFFFFFFu;
            break;

        // ---- Misc ignored for Phase 5 ----
        case GE_CMD_MORPHWEIGHT0: case GE_CMD_MORPHWEIGHT1:
        case GE_CMD_MORPHWEIGHT2: case GE_CMD_MORPHWEIGHT3:
        case GE_CMD_MORPHWEIGHT4: case GE_CMD_MORPHWEIGHT5:
        case GE_CMD_MORPHWEIGHT6: case GE_CMD_MORPHWEIGHT7:
        case GE_CMD_BOUNDINGBOX:
            break;  // ignored (must not fall into MATERIALSPECULAR)
        case GE_CMD_PATCHDIVISION:
            g_patch_div_u = static_cast<int>(data & 0x7F);
            g_patch_div_v = static_cast<int>((data >> 8) & 0x7F);
            break;
        case GE_CMD_PATCHPRIMITIVE:
            g_patch_prim = static_cast<int>(data & 3);
            break;
        case GE_CMD_PATCHFACING:
            g_patch_facing = (data & 1) != 0;
            break;
        case GE_CMD_SPLINE:
            if (!g_ge_skip_draws) ge_draw_spline(rdram, data);
            break;
        case GE_CMD_BEZIER: {
            static bool seen = false;   // not drawn yet; say so once
            if (!seen) { seen = true; std::fprintf(stderr, "[GE] BEZIER patch (0x%06X) not drawn: unimplemented\n", data & 0xFFFFFF); }
            break;
        }
        case GE_CMD_MATERIALSPECULAR:
            g_ge_state.material_specular = data;
            break;
        case GE_CMD_MATERIALUPDATE:
            g_ge_state.material_update = data & 7;
            break;
        case GE_CMD_LIGHTMODE:
            g_ge_state.light_mode = data & 1;
            break;
        case GE_CMD_MATERIALSPECULARCOEF:
        case GE_CMD_REVERSENORMAL:
        case GE_CMD_TEXMAPMODE: g_ge_state.tex_map_mode = data & 0xFFFFFF; break;
        case GE_CMD_TEXSHADELS: g_ge_state.tex_shade_ls = data & 0xFFFFFF; break;
        case GE_CMD_TEXLEVEL: case GE_CMD_TEXLODSLOPE:
        case GE_CMD_LOGICOP:
        case GE_CMD_DITH0: case GE_CMD_DITH1:
        case GE_CMD_DITH2: case GE_CMD_DITH3:
            break;  // ignored (must not fall into TRANSFERSRC)
        case GE_CMD_TRANSFERSRC:    g_ge_state.xfer_src = data; break;
        case GE_CMD_TRANSFERSRCW:   g_ge_state.xfer_src_w = data; break;
        case GE_CMD_TRANSFERDST:    g_ge_state.xfer_dst = data; break;
        case GE_CMD_TRANSFERDSTW:   g_ge_state.xfer_dst_w = data; break;
        case GE_CMD_TRANSFERSRCPOS: g_ge_state.xfer_src_pos = data; break;
        case GE_CMD_TRANSFERDSTPOS: g_ge_state.xfer_dst_pos = data; break;
        case GE_CMD_TRANSFERSIZE:   g_ge_state.xfer_size = data; break;
        case GE_CMD_TRANSFERSTART: {
            ge_draw_flush();  // the copy may overwrite textures/vertices pending draws use
            // Block transfer (sceGuCopyImage): rectangle copy between guest
            // memory areas, 16 or 32 bpp (PPSSPP GPUCommon::DoBlockTransfer).
            // This is how games upload textures / vertex data into VRAM.
            const GeState& g = g_ge_state;
            ge_xhi_note("xsrc", (g.xfer_src & 0xFFFFF0u) | ((g.xfer_src_w & 0xFF0000u) << 8), pc);
            ge_xhi_note("xdst", (g.xfer_dst & 0xFFFFF0u) | ((g.xfer_dst_w & 0xFF0000u) << 8), pc);
            const uint32_t sbase = psp_ge_addr((g.xfer_src & 0xFFFFF0u) | ((g.xfer_src_w & 0xFF0000u) << 8));
            const uint32_t dbase = psp_ge_addr((g.xfer_dst & 0xFFFFF0u) | ((g.xfer_dst_w & 0xFF0000u) << 8));
            const uint32_t sstride = g.xfer_src_w & 0x3FFu, dstride = g.xfer_dst_w & 0x3FFu;
            const uint32_t sx = g.xfer_src_pos & 0x3FFu, sy = (g.xfer_src_pos >> 10) & 0x3FFu;
            const uint32_t dx = g.xfer_dst_pos & 0x3FFu, dy = (g.xfer_dst_pos >> 10) & 0x3FFu;
            const uint32_t w = (g.xfer_size & 0x3FFu) + 1, h = ((g.xfer_size >> 10) & 0x3FFu) + 1;
            const uint32_t bpp = (data & 1) ? 4 : 2;
            static int xfer_n = 0;
            static const int xfer_max = [] { const char* e = ENV_HOT("PSPRECOMP_XFER_LOG"); return e ? std::atoi(e) : 24; }();   // PSPRECOMP_XFER_LOG=N: log the first N block transfers (default 24)
            if (xfer_n++ < xfer_max)
                std::fprintf(stderr, "[GE_XFER] 0x%08X(%u,%u,stride %u) -> 0x%08X(%u,%u,stride %u) %ux%u bpp=%u\n",
                             sbase, sx, sy, sstride, dbase, dx, dy, dstride, w, h, bpp);
            if ((dbase & 0x3F000000u) != 0x04000000u) {
                static int nv_n = 0;
                if (nv_n++ < 40)
                    std::fprintf(stderr, "[GE_XFER_NONVRAM] 0x%08X(%u,%u,stride %u) -> 0x%08X(%u,%u,stride %u) %ux%u bpp=%u\n",
                                 sbase, sx, sy, sstride, dbase, dx, dy, dstride, w, h, bpp);
            }
            // diagnostic: a block transfer into main / high RAM from a slice that already met unknown commands is
            // garbage writing guest memory.
            if (garbage_guard.unk > 0 && (dbase & 0x3F000000u) != 0x04000000u) {
                static int gx = 0; if (gx++ < 50) std::fprintf(stderr, "[GE_GARBAGE_XFER] after %d unknown commands, list 0x%08X pc 0x%08X: 0x%08X -> 0x%08X (%u,%u,stride %u) %ux%u bpp=%u%s\n",
                    garbage_guard.unk, list_addr, pc, sbase, dbase, dx, dy, dstride, w, h, bpp, garbage_drop ? " (dropped)" : "");
                if (garbage_drop) break;
            }
            ge_texture_invalidate_hash_memo();
            for (uint32_t row = 0; row < h; row++) {
                const uint32_t s = sbase + ((sy + row) * sstride + sx) * bpp;
                const uint32_t d = dbase + ((dy + row) * dstride + dx) * bpp;
                for (uint32_t k = 0; k < w * bpp; k++)
                    psp_mem_write<uint8_t>(rdram, d + k, psp_mem_read<uint8_t>(rdram, s + k));
            }
            break;
        }

        // ---- Light types / positions / directions / attenuation / colours ----
        case GE_CMD_LIGHTTYPE0: case GE_CMD_LIGHTTYPE1:
        case GE_CMD_LIGHTTYPE2: case GE_CMD_LIGHTTYPE3:
            g_ge_state.light_type[cmd - GE_CMD_LIGHTTYPE0] = data;
            break;
        case 0x63: case 0x64: case 0x65: case 0x66: case 0x67: case 0x68:
        case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: {
            const int k = cmd - 0x63;  // light = k/3, axis = k%3
            g_ge_state.light_pos[k / 3][k % 3] = data_to_float(data);
            break;
        }
        case 0x6F: case 0x70: case 0x71: case 0x72: case 0x73: case 0x74:
        case 0x75: case 0x76: case 0x77: case 0x78: case 0x79: case 0x7A: {
            const int k = cmd - 0x6F;
            g_ge_state.light_dir[k / 3][k % 3] = data_to_float(data);
            break;
        }
        case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: case 0x80:
        case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: {
            const int k = cmd - 0x7B;
            g_ge_state.light_att[k / 3][k % 3] = data_to_float(data);
            break;
        }
        case GE_CMD_LKS0: case GE_CMD_LKS1: case GE_CMD_LKS2: case GE_CMD_LKS3:
            g_ge_state.light_spot_exp[cmd - GE_CMD_LKS0] = data_to_float(data);
            break;
        case GE_CMD_LKO0: case GE_CMD_LKO1: case GE_CMD_LKO2: case GE_CMD_LKO3:
            g_ge_state.light_spot_cut[cmd - GE_CMD_LKO0] = data_to_float(data);
            break;
        case 0x8F: case 0x92: case 0x95: case 0x98:
            g_ge_state.light_amb[(cmd - 0x8F) / 3] = data & 0xFFFFFF;
            break;
        case 0x90: case 0x93: case 0x96: case 0x99:
            g_ge_state.light_dif[(cmd - 0x90) / 3] = data & 0xFFFFFF;
            break;
        case 0x91: case 0x94: case 0x97: case 0x9A:
            g_ge_state.light_spc[(cmd - 0x91) / 3] = data & 0xFFFFFF;
            break;

        default:
            // Log-once for truly unknown commands
            { static bool tw = false; if (ge_cmd_known(cmd) && !tw) { tw = true; std::fprintf(stderr, "[GE] GE_KNOWN_CMDS lists cmd 0x%02X, which the interpreter does not handle: update the table\n", cmd); } }
            if (cmd != 0xFF && !garbage_guard.unk++) garbage_guard.pc0 = pc;
            if (garbage_drop && garbage_guard.unk >= 3) {
                static int ge_n = 0; if (ge_n++ < 50) std::fprintf(stderr, "[GE_GARBAGE_END] list 0x%08X ended at pc 0x%08X: %d unknown commands (cmd 0x%02X data 0x%06X)\n", list_addr, pc, garbage_guard.unk, cmd, data);
                g_total_lists++;
                return GeListResult{pc, true, prim_count};   // (dropped like a damaged list; the guard restores the GE state)
            }
            if (!g_ge_state.cmd_warned[cmd]) {
                ge_nav_dump(pc);
                std::fprintf(stderr,
                    "[GE] Unknown cmd 0x%02X data=0x%06X "
                    "at pc=0x%08X\n",
                    cmd, data, pc);
                g_ge_state.cmd_warned[cmd] = true;
            }
            break;
        }

        pc += 4;
        cmd_count++;
    }

    if (cmd_count >= GE_MAX_COMMANDS) {
        static int n_limit = 0;
        if (n_limit++ < 50)
        std::fprintf(stderr,
            "[GE] Hit command limit (%d) without END "
            "at pc=0x%08X\n",
            GE_MAX_COMMANDS, pc);
        if (n_limit <= 3) ge_nav_dump(pc, "command limit");   // (a list that loops: the jumps it goes round)
        g_total_lists++;
        return GeListResult{pc, true, prim_count};   // (dropped: see RET with empty stack)
    }

    g_total_lists++;
    { static const bool lt = ENV_HOT("PSPRECOMP_INTERP_TRACE") != nullptr; if (lt) std::fprintf(stderr, "[GELIST] %08X..%08X %d commands %d prims\n", list_addr, pc, cmd_count, prim_count); }
    return GeListResult{pc, false, prim_count};
}

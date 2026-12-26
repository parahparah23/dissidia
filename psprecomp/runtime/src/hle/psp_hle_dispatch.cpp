#include <chrono>
#include "psp_memory.h"
#include <cstring>
#include <string>
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "hle/psp_hle_imports.h"
#include "psp_scheduler.h"
#include "psp_spike.h"
#include "recomp.h"

#include <array>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utility>

// ---- HLE Function Table ----
// Maps NID function name -> HLE implementation.
// Populated by per-module registration functions during init.
struct HleEntry {
    HleFunc func;
    const char* name;
};

static std::unordered_map<std::string, HleEntry> g_hle_by_name;

// ---- HLE Trace ----
// Controlled by PSPRECOMP_HLE_TRACE=1 environment variable.
// When enabled, every HLE call logs thread name and function name.
bool g_hle_trace_enabled = false;

// Trace wrapper slot table: each slot stores the original function
// pointer and name. The wrapper functions index into this table by
// compile-time slot number.
static constexpr int HLE_TRACE_MAX_SLOTS = psp_spike::kHleSlots;

struct HleTraceSlot {
    HleFunc original;
    const char* name;
};

static HleTraceSlot g_trace_slots[HLE_TRACE_MAX_SLOTS];
static int g_trace_slot_count = 0;

// ---- game-thread HLE call log + pre-call hook (rollback netcode) ----
// PSPRECOMP_HLE_GAMELOG=1: counts every HLE call by the game thread (psp_spike::tl_game) per function;
// psp_hle_gamelog_take() returns the counts since the last take (rollback.cpp logs them per frame). The counters are
// game-thread only.
//
// psp_hle_set_call_hook(): a game module is called on the game thread before "hard" HLE calls that mutate host state
// (file IO, kernel objects, memory partitions), e.g. so rollback can wait for confirmed pads.
bool g_hle_gamelog = false;
static uint32_t g_gl_counts[HLE_TRACE_MAX_SLOTS];
static bool g_slot_hard[HLE_TRACE_MAX_SLOTS];
static void (*g_hle_call_hook)(const char* name, uint8_t* rdram, recomp_context* ctx) = nullptr;
void psp_hle_set_call_hook(void (*fn)(const char*, uint8_t*, recomp_context*)) { g_hle_call_hook = fn; }
void psp_hle_gamelog_take(std::vector<std::pair<const char*, uint32_t>>* out) {
    out->clear();
    for (int i = 0; i < g_trace_slot_count; i++) if (g_gl_counts[i]) { out->push_back({g_trace_slots[i].name, g_gl_counts[i]}); g_gl_counts[i] = 0; }
}
static bool hle_is_hard(const char* n) {
    static const char* const pre[] = {"sceIo", "sceUmd", "sceKernelLoadModule", "sceKernelStartModule", "sceKernelCreate", "sceKernelStartThread", "sceKernelAllocPartitionMemory", "sceKernelFreePartitionMemory", "sceKernelDeleteThread", "sceKernelTerminate"};
    // read-only queries and the stream callback registration (part of the BGM refill) are not "hard"
    static const char* const soft[] = {"sceUmdGet", "sceUmdCheck", "sceIoGetstat", "sceIoSetAsyncCallback", "sceIoPollAsync"};
    for (const char* p : soft) if (!std::strncmp(n, p, std::strlen(p))) return false;
    for (const char* p : pre) if (!std::strncmp(n, p, std::strlen(p))) return true;
    return false;
}

// Trace wrapper implementation: logs thread name, function name,
// argument registers (a0-a3), optional a0 string, then calls the
// original function and logs the return value (v0).
static bool hle_trace_match(const char* name) {
    static const char* f = std::getenv("PSPRECOMP_HLE_TRACE_FILTER");
    if (!f || !*f) return true;
    std::string list(f);
    size_t i = 0;
    while (i <= list.size()) {
        size_t j = list.find(',', i);
        if (j == std::string::npos) j = list.size();
        if (j > i && std::strstr(name, list.substr(i, j - i).c_str())) return true;
        i = j + 1;
    }
    return false;
}

static void hle_trace_call(int slot, uint8_t* rdram,
                           recomp_context* ctx) {
    const auto& s = g_trace_slots[slot];
    if (psp_spike::tl_game) {
        if (g_hle_gamelog) g_gl_counts[slot]++;
        if (g_hle_call_hook && g_slot_hard[slot]) g_hle_call_hook(s.name, rdram, ctx);
    }
    if (!g_hle_trace_enabled && !psp_spike::enabled()) { s.original(rdram, ctx); return; }
    if (!g_hle_trace_enabled) {   // spike logger only: time the call, no trace output
        if (!psp_spike::tl_game) { s.original(rdram, ctx); return; }
        psp_spike::hle_begin(slot, s.name);
        const uint64_t t0 = psp_spike::ticks();
        s.original(rdram, ctx);
        psp_spike::hle_end(slot, t0);
        return;
    }
    if (!hle_trace_match(s.name)) { s.original(rdram, ctx); return; }
    PspThread* t = psp_get_current_thread();

    // Try to read a0 as a string if it looks like a valid PSP pointer
    const char* a0_str = "";
    char a0_buf[128] = {0};
    uint32_t a0 = ctx->r[4];
    uint32_t a0_masked = psp_off(a0);
    if (a0_masked >= 0x00800000U && a0_masked < 0x08000000U) {
        const char* ptr =
            reinterpret_cast<const char*>(rdram + a0_masked);
        // Only include if it looks like printable ASCII
        if (ptr[0] >= 0x20 && ptr[0] < 0x7F) {
            snprintf(a0_buf, sizeof(a0_buf),
                     " a0_str=\"%.64s\"", ptr);
            a0_str = a0_buf;
        }
    }

    std::fprintf(stderr,
        "[HLE-TRACE] %s: %s(a0=0x%08X, a1=0x%08X, "
        "a2=0x%08X, a3=0x%08X%s)\n",
        t ? t->name : "boot", s.name,
        ctx->r[4], ctx->r[5], ctx->r[6], ctx->r[7],
        a0_str);

    // Call original function
    s.original(rdram, ctx);

    // Log return value
    {
        static const auto t0 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr,
            "[HLE-TRACE] %s: %s -> v0=0x%08X v1=0x%08X t=%.1fms\n",
            t ? t->name : "boot", s.name,
            ctx->r[2], ctx->r[3], ms);
    }
}

// One wrapper function per slot; each calls hle_trace_call with its own slot number.
template <int N>
static void hle_trace_wrapper(uint8_t* rdram, recomp_context* ctx) {
    hle_trace_call(N, rdram, ctx);
}

template <int... Ns>
static constexpr std::array<HleFunc, sizeof...(Ns)>
make_trace_wrappers(std::integer_sequence<int, Ns...>) {
    return { &hle_trace_wrapper<Ns>... };
}

static constexpr auto g_trace_wrappers =
    make_trace_wrappers(std::make_integer_sequence<int, HLE_TRACE_MAX_SLOTS>{});

/// Allocate a trace wrapper slot for the given function.
/// Returns the wrapper function pointer that logs + dispatches.
/// If slots exhausted, returns the original function (no tracing).
static HleFunc alloc_trace_wrapper(HleFunc original,
                                   const char* name) {
    if (g_trace_slot_count >= HLE_TRACE_MAX_SLOTS) {
        // never silent: a "hard" call without a wrapper is one the rollback hook does not see
        std::fprintf(stderr,
            "[HLE] WARNING: out of wrapper slots, '%s' is neither traced nor seen by the rollback hook "
            "(raise psp_spike::kHleSlots)\n", name);
        return original;
    }
    int slot = g_trace_slot_count++;
    g_trace_slots[slot] = { original, name };
    g_slot_hard[slot] = hle_is_hard(name);
    return g_trace_wrappers[static_cast<size_t>(slot)];
}

// ---- Unimplemented import stubs (issue #40) ----
// Every generated-table stub whose name has no registered HLE handler is bound to a loud one-shot logger instead of
// being left as the emitted silent no-op.
static constexpr int HLE_UNIMPL_MAX_SLOTS = 512;

struct HleUnimplSlot {
    const RecompNidStub* stub;
    bool logged;
};

static HleUnimplSlot g_unimpl_slots[HLE_UNIMPL_MAX_SLOTS];
static int g_unimpl_slot_count = 0;

static void hle_unimpl_call(int slot, uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    HleUnimplSlot& s = g_unimpl_slots[slot];
    if (!s.logged) {
        s.logged = true;
        std::fprintf(stderr,
            "[HLE] UNIMPLEMENTED import %s called "
            "(NID 0x%08X, module %s, stub 0x%08X) — no-op returning 0\n",
            s.stub->func_name, s.stub->nid, s.stub->module_name,
            s.stub->stub_addr);
    }
    // Deterministic return: v0 = 0 (SCE_OK). The raw stub ("jr $ra; nop") would leave whatever was in r2, and callers
    // that use the result would branch on garbage.
    ctx->r[2] = SCE_OK;
}

template <int N>
static void hle_unimpl_wrapper(uint8_t* rdram, recomp_context* ctx) {
    hle_unimpl_call(N, rdram, ctx);
}

template <int... Ns>
static constexpr std::array<HleFunc, sizeof...(Ns)>
make_unimpl_wrappers(std::integer_sequence<int, Ns...>) {
    return { &hle_unimpl_wrapper<Ns>... };
}

static constexpr auto g_unimpl_wrappers =
    make_unimpl_wrappers(std::make_integer_sequence<int, HLE_UNIMPL_MAX_SLOTS>{});

// Shared overflow fallback: still loud, just not per-stub-identified.
static void hle_unimpl_overflow(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    static bool logged = false;
    if (!logged) {
        logged = true;
        std::fprintf(stderr,
            "[HLE] UNIMPLEMENTED import called (slot table overflowed at %d; "
            "raise HLE_UNIMPL_MAX_SLOTS to identify it) — no-op returning 0\n",
            HLE_UNIMPL_MAX_SLOTS);
    }
    ctx->r[2] = SCE_OK;  // deterministic v0, same as hle_unimpl_call
}

/// Allocate a loud unimplemented-stub wrapper bound to `stub`.
static HleFunc alloc_unimpl_wrapper(const RecompNidStub* stub) {
    if (g_unimpl_slot_count >= HLE_UNIMPL_MAX_SLOTS) {
        return &hle_unimpl_overflow;
    }
    int slot = g_unimpl_slot_count++;
    g_unimpl_slots[slot] = { stub, false };
    return g_unimpl_wrappers[static_cast<size_t>(slot)];
}

// ---- Unimplemented Syscall Logging ----
static std::unordered_set<uint32_t> g_unimpl_syscall_logged;
static bool g_strict_mode_hle = false;
static bool g_strict_checked_hle = false;

static void check_strict_mode() {
    if (!g_strict_checked_hle) {
        const char* env = std::getenv("PSPRECOMP_STRICT");
        g_strict_mode_hle = (env && env[0] == '1');
        g_strict_checked_hle = true;
    }
}

// ---- Registration ----

void psp_hle_register(const char* nid_name, HleFunc fn) {
    g_hle_by_name[nid_name] = { fn, nid_name };
}

// ---- Init ----

void psp_hle_init() {
    check_strict_mode();

    // Check trace environment variable
    const char* trace_env = std::getenv("PSPRECOMP_HLE_TRACE");
    g_hle_trace_enabled = (trace_env && trace_env[0] == '1');
    { const char* gl = std::getenv("PSPRECOMP_HLE_GAMELOG"); const char* rl = std::getenv("PSPRECOMP_ROLLBACK_HLELOG"); g_hle_gamelog = (gl && gl[0] == '1') || (rl && rl[0] && rl[0] != '0'); }

    // 1. Call per-module registration functions
    psp_hle_register_all_modules();

    std::fprintf(stderr, "[HLE] Registered %zu HLE functions\n",
                 g_hle_by_name.size());

    if (g_hle_trace_enabled) {
        std::fprintf(stderr,
            "[HLE] Trace mode ENABLED (PSPRECOMP_HLE_TRACE=1)\n");
    }

    // 2. Wire the generated import-stub table (issue #40: recomp_nid_stubs comes from <output>/syscall_table.cpp,
    //   emitted per-game from analysis.json imports[]) into the dispatch table. For each stub address, if an HLE
    //   function was registered by name, override the dispatch entry; otherwise bind a LOUD per-stub unimplemented
    //   handler that logs its NID name on first call (never silent).
    psp_hle_bind_stub_table(recomp_nid_stubs, recomp_nid_stub_count);

    if (g_strict_mode_hle) {
        std::fprintf(stderr, "[HLE] STRICT mode: unimplemented NIDs are loud no-ops on first call\n");
    }
}

/// Bind one generated import-stub table into the dispatch table. Called for
/// the game's own table at init, and by a game module for any extra
/// recompiled PRX it loads itself (e.g. Dissidia's LIBSUPPREACC).
void psp_hle_bind_stub_table(const RecompNidStub* stubs, int count) {
    int implemented = 0;
    int unimplemented = 0;

    for (int i = 0; i < count; i++) {
        const RecompNidStub& stub = stubs[i];
        auto it = g_hle_by_name.find(stub.func_name);

        if (it != g_hle_by_name.end()) {
            HleFunc fn = it->second.func;
            // Wrap in trace decorator if tracing is enabled
            if (g_hle_trace_enabled || psp_spike::enabled() || g_hle_gamelog || hle_is_hard(it->second.name)) {
                fn = alloc_trace_wrapper(fn, it->second.name);
            }
            // Register the (possibly wrapped) HLE function
            psp_dispatch_register(stub.stub_addr, fn);
            implemented++;
        } else {
            psp_dispatch_register(stub.stub_addr, alloc_unimpl_wrapper(&stub));
            unimplemented++;
        }
    }

    std::fprintf(stderr,
        "[HLE] Import stubs: %d/%d implemented, %d unimplemented\n",
        implemented, count, unimplemented);
}

// ---- Generated-table NID lookup (issue #40) ----
// Linear scan over recomp_nid_stubs, cached on first use. NIDs are
// PSP-API-universal constants, so runtime code may key on a NID (never on a
// per-game stub address) and resolve the current game's stub through here.
uint32_t psp_hle_stub_addr_for_nid(uint32_t nid) {
    static std::unordered_map<uint32_t, uint32_t> cache = [] {
        std::unordered_map<uint32_t, uint32_t> m;
        m.reserve(static_cast<size_t>(recomp_nid_stub_count));
        for (int i = 0; i < recomp_nid_stub_count; i++) {
            m.emplace(recomp_nid_stubs[i].nid, recomp_nid_stubs[i].stub_addr);
        }
        return m;
    }();
    auto it = cache.find(nid);
    return it != cache.end() ? it->second : 0;
}

// ---- Syscall Dispatch ----
// For actual SYSCALL instructions in the binary (not import stubs).
// Import stubs use the dispatch table override mechanism above.
// Actual syscall instructions are rare in Patapon (mostly debug traps with code=0).

void psp_hle_syscall(uint8_t* rdram, recomp_context* ctx, uint32_t code) {
    (void)rdram;

    // SYSCALL 0 = debug breakpoint, silently ignore
    if (code == 0) {
        return;
    }

    // Log unimplemented syscall codes (deduplicated)
    if (g_unimpl_syscall_logged.insert(code).second) {
        std::fprintf(stderr,
            "[HLE] UNIMPLEMENTED syscall code 0x%05X\n", code);
    }

    check_strict_mode();
    if (g_strict_mode_hle) {
        std::fprintf(stderr,
            "STRICT: aborting on unimplemented syscall 0x%05X\n", code);
        std::abort();
    }

    // Return SCE_OK by default
    ctx->r[2] = SCE_OK;
}

// ---- Module Registration ----
// Later plans (04-02 through 04-05) add real registration calls here.
// Each module provides a psp_hle_register_xxx() that calls psp_hle_register()
// for each NID it implements.

void psp_hle_register_all_modules() {
    // Kernel modules (04-02)
    psp_hle_register_kernel_thread();
    psp_hle_register_kernel_memory();

    // Kernel sync primitives (04-03)
    psp_hle_register_kernel_sema();
    psp_hle_register_kernel_mutex();
    psp_hle_register_kernel_lwmutex();
    psp_hle_register_kernel_eventflag();

    // File I/O (04-04)
    psp_hle_register_io();

    // Display, GE, power, ctrl, utility (04-05)
    psp_hle_register_display();
    psp_hle_register_ge();
    psp_hle_register_power();
    psp_hle_register_ctrl();
    psp_hle_register_utility();
    psp_hle_register_adhoc();  // overrides the no-op sceNet/sceWlan stubs above
    psp_hle_register_font();

    // SAS voice state machine
    psp_hle_register_sas();

    // ATRAC3/ATRAC3+ decoding (sceAtrac3plus)
    psp_hle_register_atrac();

    // sceMpeg movie playback
    psp_hle_register_mpeg();
}

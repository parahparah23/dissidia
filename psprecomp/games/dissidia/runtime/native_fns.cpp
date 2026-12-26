// games/dissidia/runtime/native_fns.cpp — native versions of three small functions of the game that make up most of the
// work of a character load: the copy (0x08935524) and fill (0x08935828) loops, one byte per pass, and the model
// library's "the k-th chunk of this type below that chunk" (0x089B49F4), which walks the chunks from the first one for
// every draw command of a model.
//
// They leave the same guest memory, write marks and registers as the recompiled ones, so linked players may differ in
// this. An unusual call (null page, a range across a 128 MB block, a copy onto its own tail) runs the recompiled one.
// PSPRECOMP_NATIVE_FNS_OLD=1: the recompiled ones. PSPRECOMP_NATIVE_FNS_CHECK=1: every call is done both ways and
// compared (slow).
#include "hle/psp_hle.h"
#include "recomp.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

FuncPtr g_copy = nullptr, g_fill = nullptr, g_find = nullptr;   // the recompiled ones

// n bytes at a lie in one piece of the mapping and none of them in the null page
bool plain_range(uint32_t a, uint32_t n) { const uint32_t e = a + n - 1u; return a >= 0x10000u && e >= a && (a >> 27) == (e >> 27); }

void copy_fn(uint8_t* rdram, recomp_context* ctx) {   // (dst, src, n)
    const uint32_t dst = static_cast<uint32_t>(ctx->r[4]), src = static_cast<uint32_t>(ctx->r[5]), n = static_cast<uint32_t>(ctx->r[6]);
    if (n) {
        if (!plain_range(dst, n) || !plain_range(src, n)) { g_copy(rdram, ctx); return; }
        const uint32_t d = PSP_OFF(dst), s = PSP_OFF(src);
        if (d > s && d - s < n) { g_copy(rdram, ctx); return; }   // the loop repeats the first d - s bytes
        std::memmove(rdram + d, rdram + s, n); psp_wmark_range(d, n);
    }
    ctx->r[2] = ctx->r[4]; ctx->r[5] = static_cast<int32_t>(src + n); ctx->r[7] = static_cast<int32_t>(dst + n);
    ctx->r[4] = ctx->r[6] = -1; ctx->r[8] = 0;
}

void fill_fn(uint8_t* rdram, recomp_context* ctx) {   // (dst, byte, n)
    const uint32_t dst = static_cast<uint32_t>(ctx->r[4]), n = static_cast<uint32_t>(ctx->r[6]);
    if (n) {
        if (!plain_range(dst, n)) { g_fill(rdram, ctx); return; }
        const uint32_t d = PSP_OFF(dst);
        std::memset(rdram + d, ctx->r[5] & 0xFF, n); psp_wmark_range(d, n);
    }
    ctx->r[2] = ctx->r[4]; ctx->r[8] = static_cast<int32_t>(dst + n);
    ctx->r[6] = ctx->r[7] = -1; ctx->r[9] = 0;
}

// A chunk: type (halfword, bit 15 = a short head), size of the head (halfword), size of the chunk (word), and with the
// long head the offset of the first chunk below it (word at +8). The chunks below follow each other up to the parent's end.
// A search depends on the parent's head and on the first 8 bytes of the chunks it passes and on nothing else, so the table
// of an earlier search answers it as long as those bytes are the same. They are compared every time: the walk reads them
// one after the other because each gives the address of the next, the comparison does not have to wait for them.
struct Below {
    struct Hit { uint32_t place, at; };
    uint32_t parent = 0, type = 0, head[3] = {}, end = 0;
    uint32_t stop = 0;              // where the walk ended when it came to the parent's end, else 0
    std::vector<uint32_t> off;      // the chunks below in their order: offset in the mapping
    std::vector<uint64_t> was;      // ... and their first 8 bytes
    std::vector<Hit> hit;           // those of this type (0 = any type)
};
constexpr uint32_t kMaxBelow = 8192;

uint64_t rd8(const uint8_t* rdram, uint32_t off) { uint64_t v; std::memcpy(&v, rdram + off, 8); return v; }

void make_table(uint8_t* rdram, Below& t, uint32_t parent, uint32_t type) {
    t.parent = parent; t.type = type; t.stop = 0; t.off.clear(); t.was.clear(); t.hit.clear();
    for (uint32_t k = 0; k < 3; k++) t.head[k] = MEM_WU(rdram, parent + 4u * k);
    t.end = parent + t.head[1];
    uint32_t at = static_cast<int16_t>(t.head[0]) < 0 ? t.end : parent + t.head[2];
    while (at < t.end) {
        if (t.off.size() == kMaxBelow || !plain_range(at, 8)) return;
        const uint32_t o = PSP_OFF(at); const uint64_t w = rd8(rdram, o); const uint32_t next = at + static_cast<uint32_t>(w >> 32);
        if (!type || (w & 0x7FFFu) == type) t.hit.push_back({static_cast<uint32_t>(t.off.size()), at});
        t.off.push_back(o); t.was.push_back(w);
        if (next <= at) return;
        at = next;
    }
    t.stop = at;
}

bool same_as_then(uint8_t* rdram, const Below& t, uint32_t n) {   // the parent's head and the first n chunks below it
    uint64_t d = (MEM_WU(rdram, t.parent) ^ t.head[0]) | (MEM_WU(rdram, t.parent + 4u) ^ t.head[1]) | (MEM_WU(rdram, t.parent + 8u) ^ t.head[2]);
    const uint32_t* off = t.off.data(); const uint64_t* was = t.was.data();
    for (uint32_t i = 0; i < n; i++) d |= rd8(rdram, off[i]) ^ was[i];
    return d == 0;
}

void find_fn(uint8_t* rdram, recomp_context* ctx) {   // (parent, type, k): the chunk's address or 0
    const uint32_t parent = static_cast<uint32_t>(ctx->r[4]), type = static_cast<uint32_t>(ctx->r[5]), k = static_cast<uint32_t>(ctx->r[6]);
    if (!parent) { ctx->r[2] = 0; return; }
    if (k > 0x7FFFFFFFu || type > 0x7FFFu || !plain_range(parent, 12)) { g_find(rdram, ctx); return; }
    static thread_local Below tab[8];
    Below& t = tab[((parent >> 4) ^ (parent >> 11) ^ type) & 7u];
    for (int pass = 0; pass < 2; pass++) {
        if (pass || t.parent != parent || t.type != type) make_table(rdram, t, parent, type);
        const bool found = k < t.hit.size();
        if (!found && !t.stop) continue;
        if (!same_as_then(rdram, t, found ? t.hit[k].place + 1u : static_cast<uint32_t>(t.off.size()))) continue;
        const bool stepped = found ? t.hit[k].place != 0 : !t.off.empty();
        ctx->r[4] = static_cast<int32_t>(found ? t.hit[k].at : t.stop); ctx->r[2] = found ? ctx->r[4] : 0;
        ctx->r[3] = stepped ? (found ? 1 : 0) : static_cast<int16_t>(t.head[0]);
        ctx->r[6] = found ? -1 : static_cast<int32_t>(k - static_cast<uint32_t>(t.hit.size())); ctx->r[7] = static_cast<int32_t>(t.end); ctx->r[8] = -1;
        return;
    }
    g_find(rdram, ctx);
}

// PSPRECOMP_NATIVE_FNS_CHECK=1: the native one, its result put away, then the recompiled one, whose result stays
template <void (*FN)(uint8_t*, recomp_context*), FuncPtr* ORIG, bool WRITES>
void check_fn(uint8_t* rdram, recomp_context* ctx) {
    static std::atomic<uint64_t> calls{0}, bad{0};
    recomp_context before = *ctx, mine = *ctx;
    const uint32_t dst = static_cast<uint32_t>(ctx->r[4]), n = static_cast<uint32_t>(ctx->r[6]); const bool mem = WRITES && n && plain_range(dst, n);
    std::vector<uint8_t> was, got;
    if (mem) was.assign(rdram + PSP_OFF(dst), rdram + PSP_OFF(dst) + n);
    FN(rdram, &mine);
    if (mem) { got.assign(rdram + PSP_OFF(dst), rdram + PSP_OFF(dst) + n); std::memcpy(rdram + PSP_OFF(dst), was.data(), n); }
    (*ORIG)(rdram, ctx);
    mine.preempt_budget = ctx->preempt_budget;
    const bool same = !std::memcmp(mine.r, ctx->r, sizeof mine.r) && (!mem || !std::memcmp(got.data(), rdram + PSP_OFF(dst), n));
    const uint64_t c = ++calls;
    if (!same && ++bad <= 20) std::fprintf(stderr, "[NATIVE] DIFFERENT: call %llu (%08X, %08X, %08X) from %08X: %08X, recompiled %08X\n", static_cast<unsigned long long>(c), before.r[4], before.r[5], before.r[6], before.r[31], mine.r[2], ctx->r[2]);
    if (c % 20000 == 0) std::fprintf(stderr, "[NATIVE] check of %s: %llu calls, %llu different\n", WRITES ? (FN == copy_fn ? "the copy" : "the fill") : "the chunk search", static_cast<unsigned long long>(c), static_cast<unsigned long long>(bad.load()));
}

}  // namespace

void dissidia_native_fns_install() {   // before the mods' code and all other hooks, which replace or wrap what is here
    const auto on = [](const char* n) { const char* e = std::getenv(n); return e && e[0] && e[0] != '0'; };
    if (on("PSPRECOMP_NATIVE_FNS_OLD")) return;
    const bool check = on("PSPRECOMP_NATIVE_FNS_CHECK");
    g_copy = psp_dispatch_probe_lookup(0x08935524u); g_fill = psp_dispatch_probe_lookup(0x08935828u); g_find = psp_dispatch_probe_lookup(0x089B49F4u);
    if (g_copy) psp_dispatch_register(0x08935524u, check ? check_fn<copy_fn, &g_copy, true> : copy_fn);
    if (g_fill) psp_dispatch_register(0x08935828u, check ? check_fn<fill_fn, &g_fill, true> : fill_fn);
    if (g_find) psp_dispatch_register(0x089B49F4u, check ? check_fn<find_fn, &g_find, false> : find_fn);
}

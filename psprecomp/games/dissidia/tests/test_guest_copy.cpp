// Host test of guest_copy.h: the copy of guest memory and the pointer search against plain loops over every word, on random memory: the same
// words in the same order, also with a callback that writes, a copy inside another, ranges of any length, and spans with a part left out.
//   tests/run_guest_copy_test.sh
#include "../runtime/guest_copy.h"

#include <cstdio>
#include <random>

static uint8_t* const g_mem = static_cast<uint8_t*>(std::calloc(PSP_MEM_SIZE, 1));   // the whole mapping; only the pages in use get memory
static int g_checks = 0, g_fails = 0;
static void check(bool ok, const char* what, unsigned n = 0) { g_checks++; if (!ok && ++g_fails <= 20) std::printf("FAIL %s (%u)\n", what, n); }
static uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_mem + psp_off(a), 4); return v; }
static void wr(uint32_t a, uint32_t v) { std::memcpy(g_mem + psp_off(a), &v, 4); }
static std::mt19937 rng(11);
static uint32_t rnd(uint32_t n) { return n ? rng() % n : 0u; }
using List = std::vector<std::pair<uint32_t, uint32_t>>;
constexpr uint32_t LO = GuestCopy::LO, HI = GuestCopy::HI;

static void copies(unsigned seed) {
    const uint32_t before = seed % 3 ? 0x09D1E920u : 0u, after = 0x09D4A5C0u;
    for (uint32_t a = LO; a < HI; a += 4) wr(a, rnd(seed % 2 ? 50000u : 40u) == 0 ? before : (a >> 14) % 3 ? rng() : 0u);
    std::vector<uint32_t> was(GuestCopy::WORDS); std::memcpy(was.data(), g_mem + psp_off(LO), was.size() * 4);
    const GuestCopy snap(g_mem);
    check(!std::memcmp(snap.data(), was.data(), was.size() * 4), "the copy", seed);
    for (int i = 0; i < 4000; i++) wr(LO + 4u * rnd(GuestCopy::WORDS), i % 4 ? rng() : after);
    for (uint32_t a : {LO, LO + 252u, LO + 256u, HI - 256u, HI - 4u}) wr(a, after);   // the borders of the blocks
    { const GuestCopy inner(g_mem); check(inner.at(LO) == after && snap.at(LO) == was[0] && inner.data() != snap.data(), "a copy inside another", seed); }
    List a, b;
    for (uint32_t p = LO; p < HI; p += 4) if (rd(p) != was[(p - LO) / 4]) a.push_back({p, was[(p - LO) / 4]});
    snap.each_changed(g_mem, [&](uint32_t p, uint32_t v) { b.push_back({p, v}); });
    check(a == b && !a.empty(), "changed words", seed);
    a.clear(); b.clear();
    for (uint32_t p = LO; p < HI; p += 4) if (rd(p) == after) a.push_back({p, was[(p - LO) / 4]});
    GuestCopy::each_word(g_mem, after, [&](uint32_t p) { b.push_back({p, snap.at(p)}); wr(p, snap.at(p)); });   // put back at once
    check(a == b && !a.empty(), "words of one value", seed);
    bool back = true; for (const auto& w : a) back &= rd(w.first) == w.second;
    check(back, "words put back", seed);
}

// words of [from, to) that point into [lo, hi), a rest of less than a word at the end left out
static List plain_words(uint32_t from, uint32_t to, uint32_t lo, uint32_t hi) {
    List l; for (uint32_t a = from; a < to && to - a >= 4u; a += 4) { const uint32_t v = rd(a); if (v >= lo && v < hi) l.push_back({a, v}); }
    return l;
}
static void searches() {
    constexpr uint32_t kBase = 0x0A000000u, kLo = 0x09D00000u, kHi = 0x09D40000u;
    for (unsigned k = 0; k < 20000; k++) {
        if (k % 200 == 0) for (uint32_t a = kBase; a < kBase + 0x4000u; a += 4) { const uint32_t r = rnd(300); wr(a, r == 0 ? kLo + rnd(kHi - kLo) : r == 1 ? kLo : r == 2 ? kHi : r == 3 ? kLo - 1u : r == 4 ? kHi - 1u : r < 100 ? 0u : rng()); }
        const uint32_t from = kBase + 4u * rnd(0x800), to = from + (k % 3 ? rnd(0x1800) : rnd(12));   // any length, also 0 to 3 bytes over the last word
        List l; guest_words_in(g_mem, from, to, kLo, kHi, [&](uint32_t a, uint32_t v) { l.push_back({a, v}); });
        check(l == plain_words(from, to, kLo, kHi), "pointers in a range", to - from);
    }
}

static void spans() {
    for (unsigned k = 0; k < 4000; k++) {
        const auto ranges = [&](uint32_t from, uint32_t end) { GuestSpans s; for (uint32_t a = from + rnd(40); a < end;) { const uint32_t e = std::min(end, a + 1u + rnd(60)); s.push_back({a, e}); a = e + 1u + rnd(40); } return s; };
        const uint32_t lo = 100u + rnd(100), hi = lo + rnd(200);
        const GuestSpans whole = ranges(0, 400), used = ranges(lo, hi), kept = guest_spans_keep(whole, lo, hi, used);
        const auto in = [](const GuestSpans& s, uint32_t a) { for (const auto& r : s) if (a >= r.first && a < r.second) return true; return false; };
        bool same = true, order = true;
        for (uint32_t a = 0; a < 420; a++) same &= in(kept, a) == (in(whole, a) && (a < lo || a >= hi || in(used, a)));
        for (size_t i = 0; i < kept.size(); i++) order &= kept[i].first < kept[i].second && (!i || kept[i - 1].second <= kept[i].first);
        check(same, "spans", k); check(order, "order of the spans", k);
    }
}

int main() {
    if (!g_mem) { std::printf("no memory\n"); return 1; }
    for (unsigned seed = 1; seed <= 8; seed++) copies(seed);
    { const GuestCopy none(nullptr); check(!none.data(), "no copy"); }
    GuestCopy::drop();
    { const GuestCopy again(g_mem); check(again.at(LO) == rd(LO), "after drop()"); }
    searches();
    spans();
    std::printf("guest copy: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}

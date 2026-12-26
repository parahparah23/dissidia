// The rollback tracker's big tables, its line hash and the copy it starts from (rollback.cpp). Apart from the engine, so that
// tests/test_rb_tables.cpp can compare them with the plain way of doing the same.
#pragma once
#include "psp_memory.h"
#include "psp_platform.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <thread>
#include <utility>
#include <vector>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace rbt {

// Zeros straight from the system: only the pages something is written to cost memory. nullptr: none left.
inline void* alloc_sparse(size_t n) {
    void* p = psp_plat::alloc_zeroed(n);
#if defined(__linux__) && defined(MADV_NOHUGEPAGE)
    if (p) madvise(p, n, MADV_NOHUGEPAGE);   // (one written page would cost 2 MB)
#endif
    return p;
}
struct Block { void* p = nullptr; size_t n = 0; };
// Gives the blocks back on a thread of its own: the 100 MB of a fight take the system 10 to 20 ms.
inline void free_aside(const std::vector<Block>& blocks) {
    const auto work = [blocks] { for (const Block& b : blocks) if (b.p) psp_plat::free_pages(b.p, b.n); };
    try { std::thread(work).detach(); } catch (const std::exception&) { work(); }
}

// A table of 2^k zeros (alloc_sparse). Without its memory it is empty and reads as zero at every index (a stray write lands in one spare
// element), so a look at it after the fight does no harm.
template <class T> class ZeroTable {
public:
    ZeroTable() = default;
    ZeroTable(const ZeroTable&) = delete;
    ZeroTable& operator=(const ZeroTable&) = delete;
    bool make(size_t n) {   // n = 2^k; false: no memory
        release();
        void* p = n && !(n & (n - 1)) ? alloc_sparse(n * sizeof(T)) : nullptr;
        if (!p) return false;
        p_ = static_cast<T*>(p); n_ = n; mask_ = n - 1;
        return true;
    }
    Block take() {   // the caller frees it; the table is empty
        const Block b{n_ ? p_ : nullptr, n_ * sizeof(T)};
        spare_ = T{}; p_ = &spare_; n_ = 0; mask_ = 0;
        return b;
    }
    void release() { const Block b = take(); if (b.p) psp_plat::free_pages(b.p, b.n); }
    bool empty() const { return n_ == 0; }
    size_t size() const { return n_; }
    T& operator[](size_t i) { return p_[i & mask_]; }
    const T& operator[](size_t i) const { return p_[i & mask_]; }
    const T* begin() const { return p_; }
    const T* end() const { return p_ + n_; }

private:
    T spare_{};
    T* p_ = &spare_;
    size_t n_ = 0, mask_ = 0;
};

constexpr uint32_t LINES_PER_PAGE = 64;
constexpr uint32_t LCG_LINE = (0x09AFB89Cu & PSP_ADDR_MASK) / 64u;   // the effect system's random numbers: never part of the state hash

// The value of one 64-byte line in the state hash: 0 for an all-zero line, guest pointers count as 0.
inline uint32_t line_contrib(uint32_t line, const uint8_t* p) {
    if (line == LCG_LINE) return 0;
    uint32_t h = 2166136261u; uint32_t any = 0;
    for (int i = 0; i < 64; i += 4) {
        uint32_t w; std::memcpy(&w, p + i, 4);
        if (w >= 0x08800000u && w < PSP_XHI_END) w = 0;
        any |= w;
        h = (h ^ w) * 16777619u; h ^= h >> 15;
    }
    if (!any) return 0;
    h ^= (line + 1u) * 0x9E3779B1u; h *= 0x85EBCA6Bu; h ^= h >> 13;
    return h ? h : 1u;
}

// line_contrib of a page's 64 lines, 16 of them side by side.
inline void page_contrib(uint32_t page, const uint8_t* p, uint32_t* out) {
    const uint32_t first = page * LINES_PER_PAGE;
#if defined(__SSE2__) || defined(__ARM_NEON)
#if defined(__SSE2__)
    using V = __m128i;
    const auto set1 = [](uint32_t v) { return _mm_set1_epi32(static_cast<int>(v)); };
    const auto load = [](const void* q) { return _mm_loadu_si128(static_cast<const __m128i*>(q)); };
    const auto store = [](void* q, V v) { _mm_storeu_si128(static_cast<__m128i*>(q), v); };
    const auto bxor = [](V a, V b) { return _mm_xor_si128(a, b); };
    const auto bor = [](V a, V b) { return _mm_or_si128(a, b); };
    const auto mul = [](V a, V c) {   // (SSE2 has no 32-bit low multiply)
        const V e = _mm_mul_epu32(a, c), o = _mm_mul_epu32(_mm_srli_epi64(a, 32), c);
        return _mm_unpacklo_epi32(_mm_shuffle_epi32(e, 0x08), _mm_shuffle_epi32(o, 0x08));
    };
    const auto xorshr15 = [](V a) { return _mm_xor_si128(a, _mm_srli_epi32(a, 15)); };
    const auto xorshr13 = [](V a) { return _mm_xor_si128(a, _mm_srli_epi32(a, 13)); };
    const V lo = set1(0x08800000u), span = set1((PSP_XHI_END - 0x08800000u) ^ 0x80000000u), sign = set1(0x80000000u);
    const auto no_ptr = [&](V w) { return _mm_andnot_si128(_mm_cmplt_epi32(_mm_xor_si128(_mm_sub_epi32(w, lo), sign), span), w); };
    const auto transpose = [](V& a, V& b, V& c, V& d) {
        const V t0 = _mm_unpacklo_epi32(a, b), t1 = _mm_unpacklo_epi32(c, d), t2 = _mm_unpackhi_epi32(a, b), t3 = _mm_unpackhi_epi32(c, d);
        a = _mm_unpacklo_epi64(t0, t1); b = _mm_unpackhi_epi64(t0, t1); c = _mm_unpacklo_epi64(t2, t3); d = _mm_unpackhi_epi64(t2, t3);
    };
#else
    using V = uint32x4_t;
    const auto set1 = [](uint32_t v) { return vdupq_n_u32(v); };
    const auto load = [](const void* q) { return vreinterpretq_u32_u8(vld1q_u8(static_cast<const uint8_t*>(q))); };
    const auto store = [](uint32_t* q, V v) { vst1q_u32(q, v); };
    const auto bxor = [](V a, V b) { return veorq_u32(a, b); };
    const auto bor = [](V a, V b) { return vorrq_u32(a, b); };
    const auto mul = [](V a, V c) { return vmulq_u32(a, c); };
    const auto xorshr15 = [](V a) { return veorq_u32(a, vshrq_n_u32(a, 15)); };
    const auto xorshr13 = [](V a) { return veorq_u32(a, vshrq_n_u32(a, 13)); };
    const V lo = set1(0x08800000u), span = set1(PSP_XHI_END - 0x08800000u);
    const auto no_ptr = [&](V w) { return vbicq_u32(w, vcltq_u32(vsubq_u32(w, lo), span)); };
    const auto transpose = [](V& a, V& b, V& c, V& d) {
        const uint32x4x2_t ab = vtrnq_u32(a, b), cd = vtrnq_u32(c, d);
        a = vcombine_u32(vget_low_u32(ab.val[0]), vget_low_u32(cd.val[0])); b = vcombine_u32(vget_low_u32(ab.val[1]), vget_low_u32(cd.val[1]));
        c = vcombine_u32(vget_high_u32(ab.val[0]), vget_high_u32(cd.val[0])); d = vcombine_u32(vget_high_u32(ab.val[1]), vget_high_u32(cd.val[1]));
    };
#endif
    const V prime = set1(16777619u);
    for (uint32_t l = 0; l < LINES_PER_PAGE; l += 16) {
        V h[4] = {set1(2166136261u), set1(2166136261u), set1(2166136261u), set1(2166136261u)}, any[4] = {set1(0), set1(0), set1(0), set1(0)};
        for (uint32_t i = 0; i < 64; i += 16) {
            V w[4][4];   // [group of four lines][word i / 4 + k of each]
            for (uint32_t g = 0; g < 4; g++) {
                const uint8_t* q = p + (l + g * 4) * 64 + i;
                w[g][0] = load(q); w[g][1] = load(q + 64); w[g][2] = load(q + 128); w[g][3] = load(q + 192);
                transpose(w[g][0], w[g][1], w[g][2], w[g][3]);
            }
            for (uint32_t k = 0; k < 4; k++)
                for (uint32_t g = 0; g < 4; g++) {
                    const V v = no_ptr(w[g][k]);
                    any[g] = bor(any[g], v);
                    h[g] = xorshr15(mul(bxor(h[g], v), prime));
                }
        }
        for (uint32_t g = 0; g < 4; g++) {
            uint32_t a[4], b[4], id[4];
            for (uint32_t k = 0; k < 4; k++) id[k] = (first + l + g * 4 + k + 1u) * 0x9E3779B1u;
            store(a, any[g]);
            store(b, xorshr13(mul(bxor(h[g], load(id)), set1(0x85EBCA6Bu))));
            for (uint32_t k = 0; k < 4; k++) out[l + g * 4 + k] = !a[k] ? 0u : b[k] ? b[k] : 1u;
        }
    }
    if (LCG_LINE / LINES_PER_PAGE == page) out[LCG_LINE % LINES_PER_PAGE] = 0;
#else
    for (uint32_t l = 0; l < LINES_PER_PAGE; l++) out[l] = line_contrib(first + l, p + l * 64);
#endif
}

// (The C library's memcmp goes byte by byte in some builds.)
inline bool page_same(const uint8_t* a, const uint8_t* b) {
    for (uint32_t o = 0; o < 4096; o += 512) {
        uint64_t d = 0;
        for (uint32_t i = 0; i < 512; i += 8) { uint64_t x, y; std::memcpy(&x, a + o + i, 8); std::memcpy(&y, b + o + i, 8); d |= x ^ y; }
        if (d) return false;
    }
    return true;
}

// The tracker's copy of the game's memory (shadow) with what every line and every page adds to the state hash. It begins as zeros; update()
// brings it up to date however old it is, so it can be made while the game still writes and be finished when the game stands still.
struct Copy {
    static constexpr uint32_t PAGES = PSP_MEM_SIZE >> 12;
    uint8_t* shadow = nullptr;
    ZeroTable<uint32_t> lhash;     // per line
    std::vector<uint32_t> phash;   // per page: its lines' values XORed
    std::vector<uint8_t> held;     // per page: update() put bytes there
    struct Stats { size_t looked = 0, copied = 0; int threads = 1; };

    bool make() {   // false: no memory
        shadow = static_cast<uint8_t*>(alloc_sparse(PSP_MEM_SIZE));
        phash.assign(PAGES, 0); held.assign(PAGES, 0);
        return lhash.make(static_cast<size_t>(PAGES) * LINES_PER_PAGE) && shadow;
    }
    void take(std::vector<Block>* out) {   // the caller frees the memory
        out->push_back({shadow, PSP_MEM_SIZE}); out->push_back(lhash.take());
        shadow = nullptr; phash.clear(); held.clear();
    }
    // pages: the tracked ones, ascending. touched: one bit per page, from psp_memory_touched (null: look at every page); a page without its bit
    // is all zero, as its copy is unless an earlier call put bytes there. Some more threads help, each with pages of its own. *stop ends it early.
    Stats update(const uint8_t* ram, const std::vector<uint32_t>& pages, const std::vector<uint64_t>* touched, int threads, const std::atomic<bool>* stop = nullptr) {
        std::atomic<size_t> next{0}, looked{0}, copied{0};
        const auto work = [&] {
            alignas(16) static const uint8_t zero[4096] = {};
            size_t n_looked = 0, n_copied = 0; uint32_t c[LINES_PER_PAGE];
            while (!(stop && stop->load(std::memory_order_relaxed))) {
                const size_t from = next.fetch_add(256, std::memory_order_relaxed), to = std::min(pages.size(), from + 256);
                if (from >= to) break;
                for (size_t i = from; i < to; i++) {
                    const uint32_t p = pages[i];
                    if (touched && !held[p] && !((*touched)[p >> 6] >> (p & 63) & 1)) continue;
                    n_looked++;
                    const uint8_t* a = ram + (static_cast<size_t>(p) << 12); uint8_t* sh = shadow + (static_cast<size_t>(p) << 12);
                    if (page_same(a, held[p] ? sh : zero)) continue;
                    n_copied++; held[p] = 1;
                    std::memcpy(sh, a, 4096);
                    page_contrib(p, sh, c);   // (of the copy: other threads can write the page meanwhile)
                    uint32_t x = 0;
                    for (uint32_t l = 0; l < LINES_PER_PAGE; l++) { x ^= c[l]; lhash[p * LINES_PER_PAGE + l] = c[l]; }
                    phash[p] = x;
                }
            }
            looked += n_looked; copied += n_copied;
        };
        std::vector<std::thread> more;
        try { more.reserve(static_cast<size_t>(std::max(threads, 1))); for (int i = 1; i < threads; i++) more.emplace_back(work); }
        catch (const std::exception&) {}   // (those already running and this one do it)
        work();
        for (std::thread& t : more) t.join();
        return {looked, copied, static_cast<int>(more.size()) + 1};
    }
    void keep_only(const std::vector<uint32_t>& pages) {   // every other page back to zeros (pages ascending)
        size_t k = 0;
        for (uint32_t p = 0; p < PAGES; p++) {
            while (k < pages.size() && pages[k] < p) k++;
            if (!held[p] || (k < pages.size() && pages[k] == p)) continue;
            std::memset(shadow + (static_cast<size_t>(p) << 12), 0, 4096); held[p] = 0; phash[p] = 0;
            for (uint32_t l = 0; l < LINES_PER_PAGE; l++) lhash[p * LINES_PER_PAGE + l] = 0;
        }
    }
    uint32_t hash() const { uint32_t h = 0; for (uint32_t x : phash) h ^= x; return h; }
};

}  // namespace rbt

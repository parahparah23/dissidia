// Two ways of looking through guest memory for the tag team code (tagteam.cpp).
//
// GuestCopy: a copy of guest RAM 0x08800000..0x09FFFFFF (program, static data, the game's heaps), taken before a fighter
// is constructed or destroyed and used afterwards to find those writes and take some of them back.
//
// The results are the same as those of the plain word loops they replace, in the same (address) order, so they are the
// same on every player's machine. PSPRECOMP_TAGTEAM_SNAP_OLD=1: a new cleared buffer each time and the plain loops.
//
// guest_words_in: every word of a range of guest memory that is a pointer into [lo, hi).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>
#include "psp_memory.h"

class GuestCopy {
public:
    static constexpr uint32_t LO = 0x08800000u, HI = 0x0A000000u, WORDS = (HI - LO) / 4;
    static bool old_way() { static const bool v = std::getenv("PSPRECOMP_TAGTEAM_SNAP_OLD") != nullptr; return v; }
    // ram: the guest memory mapping; nullptr = no copy (nothing may be read from it then).
    explicit GuestCopy(const uint8_t* ram) {
        if (!ram) return;
        if (old_way()) w_.reset(new uint32_t[WORDS]());
        else { w_ = std::move(kept()); if (!w_) w_.reset(new uint32_t[WORDS]); }   // (not cleared: the copy fills all of it)
        std::memcpy(w_.get(), ram + psp_off(LO), WORDS * 4u);
    }
    // The buffer stays for the next copy: making the pages of a new one takes longer than the copy itself.
    ~GuestCopy() { if (w_ && !old_way()) kept() = std::move(w_); }
    GuestCopy(const GuestCopy&) = delete;
    GuestCopy& operator=(const GuestCopy&) = delete;
    static void drop() { kept().reset(); }   // gives the kept buffer back (the battle is over)
    static bool has(uint32_t a) { return a >= LO && a < HI; }
    uint32_t operator[](uint32_t i) const { return w_[i]; }
    uint32_t at(uint32_t a) const { return w_[(a - LO) / 4]; }   // the word at guest address a, which has() holds
    const uint32_t* data() const { return w_.get(); }

    // f(address, old value) for every word that is not what it was, in address order.
    template <class F> void each_changed(const uint8_t* ram, F&& f) const {
        const uint8_t* now = ram + psp_off(LO); const uint32_t* was = w_.get(); const bool plain = old_way();
        for (uint32_t i = 0; i < WORDS; i += BLOCK) {
            uint32_t n[BLOCK], any = plain; std::memcpy(n, now + i * 4u, sizeof n);
            for (uint32_t k = 0; k < BLOCK; k++) any |= n[k] ^ was[i + k];
            if (any) for (uint32_t k = 0; k < BLOCK; k++) { uint32_t v; std::memcpy(&v, now + (i + k) * 4u, 4); if (v != was[i + k]) f(LO + (i + k) * 4u, was[i + k]); }
        }
    }
    // f(address) for every word of the copied range of guest RAM that holds v now, in address order.
    template <class F> static void each_word(const uint8_t* ram, uint32_t v, F&& f) {
        const uint8_t* now = ram + psp_off(LO); const bool plain = old_way();
        for (uint32_t i = 0; i < WORDS; i += BLOCK) {
            uint32_t n[BLOCK], any = plain; std::memcpy(n, now + i * 4u, sizeof n);
            for (uint32_t k = 0; k < BLOCK; k++) any |= static_cast<uint32_t>(n[k] == v);
            if (any) for (uint32_t k = 0; k < BLOCK; k++) { uint32_t x; std::memcpy(&x, now + (i + k) * 4u, 4); if (x == v) f(LO + (i + k) * 4u); }
        }
    }
private:
    static constexpr uint32_t BLOCK = 64;   // words looked at together: the test of a block without a hit becomes a few vector instructions
    static_assert(WORDS % BLOCK == 0, "whole blocks only");
    static std::unique_ptr<uint32_t[]>& kept() { static std::unique_ptr<uint32_t[]> b; return b; }   // game thread only
    std::unique_ptr<uint32_t[]> w_;
};

// f(address, word) for every whole word of guest memory [from, to) that is in [lo, hi), in address order. from is a multiple of 4.
template <class F> void guest_words_in(const uint8_t* ram, uint32_t from, uint32_t to, uint32_t lo, uint32_t hi, F&& f) {
    constexpr uint32_t BLOCK = 64;
    const uint32_t range = hi - lo;
    to &= ~3u;
    for (uint32_t a = from, n; a < to; a += n * 4u) {
        n = std::min(BLOCK, (to - a) / 4u);
        const uint8_t* p = ram + psp_off(a); uint32_t w[BLOCK], any = n < BLOCK;
        if (n == BLOCK) { std::memcpy(w, p, sizeof w); for (uint32_t k = 0; k < BLOCK; k++) any |= static_cast<uint32_t>(w[k] - lo < range); }
        if (any) for (uint32_t k = 0; k < n; k++) { uint32_t v; std::memcpy(&v, p + k * 4u, 4); if (v - lo < range) f(a + k * 4u, v); }
    }
}
using GuestSpans = std::vector<std::pair<uint32_t, uint32_t>>;   // address ranges [first, second), in address order
// `spans` with only the parts `used` of [lo, hi) left in it; what lies outside [lo, hi) stays whole.
inline GuestSpans guest_spans_keep(const GuestSpans& spans, uint32_t lo, uint32_t hi, const GuestSpans& used) {
    GuestSpans out;
    auto add = [&](uint32_t a, uint32_t b) { if (a < b) out.push_back({a, b}); };
    for (const auto& s : spans) {
        add(s.first, std::min(s.second, lo));
        for (const auto& u : used) add(std::max(s.first, std::max(u.first, lo)), std::min(s.second, std::min(u.second, hi)));
        add(std::max(s.first, hi), s.second);
    }
    return out;
}

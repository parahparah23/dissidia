// What a 2D draw (HUD piece, number, button prompt, text) was on the game frame before, so that the pictures in between can show it on its way.
//
// The game places its 2D things in screen pixels once per game frame, always in the same drawing order. A draw is looked for among those of its
// kind (texture, vertex format, count) from the last one found on: the first that is where it should be by now, else the nearest, each one passed
// over counting against it. Of several in just that place (a digit and the glow on it) it is the one of the nearest colour. One with other texture coordinates may be it as well when it has the same shape: a digit that changed in a number.
//
// It is shown on its way when it moved a little (kNear), or further but the way it moved before; anything else jumps as the game has it, such as a
// cursor that goes to the next line. A gauge that fills moves one of its edges. Fades go along, blinking does not.
//
// No dependencies: runtime/tests/test_blend.cpp tests it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

struct PspFlatVtx { float x, y; uint8_t c[4]; };   // clip space (-1 .. 1), colour

class PspFlatDraws {
public:
    static constexpr float kNear = 10.0f, kFar = 90.0f;   // PSP pixels per game frame
    int moving = 0, jumps = 0, fresh = 0;                 // of the list being drawn, for the log
    bool first_there = false;                             // as before 27 Dec 2026: the first one in just that place, whatever its colour

    // A new game frame begins. known: it directly follows the one that was recorded last.
    void next_frame(bool known) { std::swap(was_, now_); now_.clear(); known_ = known && !was_.rec.empty(); }
    // The frame that is being recorded starts over (its list is processed a second time).
    void again() { now_.clear(); }
    // A draw of display list `list`; record: the list is the first of its game frame. Its vertices on the frame before (same count, valid until the
    // next call), null: it is shown as it is.
    const PspFlatVtx* add(uint64_t kind, uint64_t look, const PspFlatVtx* v, uint32_t n, uint32_t list, bool record) {
        if (list != list_) { list_ = list; moving = jumps = fresh = 0; }
        uint32_t at = 0;
        if (known_) if (Grp* g = was_.find(kind)) at = pick(*g, look, v, n);
        const PspFlatVtx* const o = at ? &was_.v[was_.rec[at - 1].v] : nullptr;
        const Rec* const p = at ? &was_.rec[at - 1] : nullptr;
        float far = 0.f; uint32_t tip = 0; int tint = 0;   // the vertex that moved most
        if (o) for (uint32_t i = 0; i < n; i++) {
            if (const float d = px(v[i].x - o[i].x, v[i].y - o[i].y); d > far) { far = d; tip = i; }
            for (int c = 0; c < 4; c++) tint = std::max(tint, std::abs(int(v[i].c[c]) - int(o[i].c[c])));
        }
        if (record) {
            Rec r; r.look = look; r.v = uint32_t(now_.v.size()); r.n = n; r.tip = tip;
            if (o) { r.go[0] = v[0].x - o[0].x; r.go[1] = v[0].y - o[0].y; r.tip_go[0] = v[tip].x - o[tip].x; r.tip_go[1] = v[tip].y - o[tip].y; r.far = far; }
            now_.push(kind, r, v);
        }
        if (!o) { fresh++; return nullptr; }
        if (far < 0.01f && !tint) return nullptr;
        if (far > kNear) {   // a long way: only when it was on it before
            const uint32_t i = p->tip;
            const float off = i < n ? px(v[i].x - o[i].x - p->tip_go[0], v[i].y - o[i].y - p->tip_go[1]) : far;
            if (far > kFar || p->far < 1.0f || off > 0.35f * p->far + 2.0f) { jumps++; return nullptr; }
        }
        out_.assign(o, o + n);
        if (tint > 160) for (uint32_t i = 0; i < n; i++) std::memcpy(out_[i].c, v[i].c, 4);
        moving++;
        return out_.data();
    }
    static float px(float dx, float dy) { dx *= 240.0f; dy *= 136.0f; return std::sqrt(dx * dx + dy * dy); }
    static uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9FB21C651E98DF25ull; return h ^ (h >> 28); }

private:
    struct Rec { uint64_t look = 0; uint32_t v = 0, n = 0, next = 0, prev = 0, used = ~0u, tip = 0; float go[2] = {}, tip_go[2] = {}, far = 0.f; };
    struct Grp { uint64_t kind = 0; uint32_t first = 0, tail = 0, at = 0, list = ~0u; };   // at: the entry + 1 found last in `list`
    struct Tab {
        std::vector<Rec> rec; std::vector<PspFlatVtx> v; std::vector<Grp> grp; std::vector<uint32_t> slot;   // slot: open addressing, group + 1
        void clear() { rec.clear(); v.clear(); grp.clear(); std::fill(slot.begin(), slot.end(), 0u); }
        uint32_t mask() const { return uint32_t(slot.size()) - 1; }
        Grp* find(uint64_t kind) {
            if (slot.empty()) return nullptr;
            for (uint32_t i = uint32_t(kind) & mask(); slot[i]; i = (i + 1) & mask()) if (grp[slot[i] - 1].kind == kind) return &grp[slot[i] - 1];
            return nullptr;
        }
        void push(uint64_t kind, Rec& r, const PspFlatVtx* p) {
            const uint32_t i = uint32_t(rec.size()) + 1;
            Grp* g = find(kind);
            if (!g) {
                if ((grp.size() + 1) * 2 > slot.size()) {
                    slot.assign(std::max<size_t>(256, slot.size() * 2), 0u);
                    for (uint32_t k = 0; k < grp.size(); k++) place(k);
                }
                grp.push_back({}); g = &grp.back(); g->kind = kind; g->first = i;
                place(uint32_t(grp.size()) - 1);
            }
            r.prev = g->tail; if (g->tail) rec[g->tail - 1].next = i;
            g->tail = i;
            rec.push_back(r);
            v.insert(v.end(), p, p + r.n);
        }
        void place(uint32_t k) { uint32_t i = uint32_t(grp[k].kind) & mask(); while (slot[i]) i = (i + 1) & mask(); slot[i] = k + 1; }
    };
    static bool same_shape(const PspFlatVtx* a, const PspFlatVtx* b, uint32_t n) {
        for (uint32_t i = 1; i < n; i++) if (px((a[i].x - a[0].x) - (b[i].x - b[0].x), (a[i].y - a[0].y) - (b[i].y - b[0].y)) > 0.05f) return false;
        return true;
    }
    uint32_t pick(Grp& g, uint64_t look, const PspFlatVtx* v, uint32_t n) {
        const uint32_t last = g.list == list_ ? g.at : 0;
        uint32_t best = 0, there = 0; float cost = kFar; int off = 256;   // there: the one in just that place, off: how far its colour is
        const auto see = [&](uint32_t j, float skip) {   // true: this is it
            const Rec& c = was_.rec[j - 1]; const PspFlatVtx* const o = &was_.v[c.v];
            const float d = px(v[0].x - o[0].x - c.go[0], v[0].y - o[0].y - c.go[1]);
            const bool alike = c.look == look;
            if (alike && d < 0.02f) {
                int t = 0; if (!first_there) for (int k = 0; k < 4; k++) t = std::max(t, std::abs(int(v[0].c[k]) - int(o[0].c[k])));
                if (t < off) { off = t; there = j; }
                return t == 0;
            }
            const float all = d + skip + (alike ? 0.f : 12.0f);
            if (all < cost && (alike || same_shape(o, v, n))) { cost = all; best = j; }
            return false;
        };
        float skip = 0.f; int left = 32; bool found = false;
        for (uint32_t j = last ? was_.rec[last - 1].next : g.first; j && left; j = was_.rec[j - 1].next) if (was_.rec[j - 1].used != list_) { left--; if ((found = see(j, skip))) break; skip += 16.0f; }
        left = 8;
        if (!found) for (uint32_t j = last; j && left; j = was_.rec[j - 1].prev) if (left--; was_.rec[j - 1].used != list_ && see(j, 16.0f)) break;
        if (there) best = there;
        if (best) { was_.rec[best - 1].used = list_; g.at = best; g.list = list_; }
        return best;
    }
    Tab was_, now_;
    std::vector<PspFlatVtx> out_;
    bool known_ = false;
    uint32_t list_ = ~0u;
};

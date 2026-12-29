// What the controller vibrates for, decided from two looks at the fighters (no game memory here: tests/rumble_detect_test.cpp
// runs it on made-up fights). rumble.cpp takes the looks and plays the answers.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <vector>

namespace rumble {

enum Ev { EV_KO, EV_HP_TAKEN, EV_BROKEN, EV_BRV_TAKEN, EV_HP_LANDED, EV_BRV_LANDED, EV_BREAK_BONUS, EV_EXMODE, EV_BURST_OWN, EV_BURST_OTHER, EV_ASSIST, EV_N };

struct Fighter {
    uint32_t id = 0;        // the actor
    int chr = 0, hp = 0, hpmax = 1, brv = 0, base = 0;
    bool react = false;     // in a hit reaction
    bool exmode = false;
    uint8_t out = 0;        // actor +0x5B6 & 0x0C: his assist is out (kind 1 / kind 2)
    float gauge = 0.f;      // assist gauge
};
struct Sample {
    uint32_t me = 0;        // the fighter this machine's player drives (0: nobody)
    int phase = 3;          // 3 = the fight
    bool burst = false;
    uint32_t burst_by = 0, burst_on = 0;
    int paid = 0;           // Bravery the game itself moved to him for his hits since the last look
    bool moved = false;     // ... or to anybody (an assist's hit pays its owner)
    std::vector<Fighter> f;
    const Fighter* find(uint32_t id) const { for (const Fighter& x : f) if (x.id == id) return &x; return nullptr; }
};
struct Hit { Ev ev; int amount; };   // amount: Bravery or HP

// PSPRECOMP_RUMBLE_..._OLD=1, one each.
struct Old {
    bool match = false;     // MATCH: no check against the other fighters (refills, resets and rebuilt fighters vibrate again)
    bool gauge = false;     // GAUGE: an assist call is a fall of the assist gauge
    bool assist = false;    // ASSIST: ... a fall of as little as 5 (the gauge's own drain)
    bool paid = false;      // PAID: a hit is told by what the others lose, not by the game's own transfers
    bool burst = false;     // BURST: every EX Burst vibrates, "own" while the player is in EX Mode
};

inline std::vector<Hit> detect(const Sample& s0, const Sample& s1, const Old& old = Old()) {
    std::vector<Hit> out;
    if (s0.phase != 3 && s1.phase != 3) return out;   // (the frame that ends the fight carries the KO)
    if (s0.me != s1.me) {   // another fighter is followed (start, tag-in): no vibration for the change, but the last one's fall
        const Fighter *a = s0.find(s0.me), *b = s1.find(s0.me);
        if (a && b && a->chr == b->chr && a->hp > 0 && b->hp <= 0) out.push_back({EV_KO, a->hp});
        return out;
    }
    if (!s1.me) return out;
    const Fighter *p = s0.find(s1.me), *c = s1.find(s1.me);
    if (!p || !c) return out;
    if (!old.match && (p->chr != c->chr || p->hpmax != c->hpmax)) return out;   // another fighter was built into this actor

    bool hp_fell = false, others_react = false, spent = false, gained = false, matched = false, took = false, broke = false;
    bool loss8 = false, paid_above = false;
    const int d = c->brv - p->brv;
    int lost_all = 0;
    for (const Fighter& o : s1.f) {
        if (o.id == c->id) continue;
        const Fighter* q = s0.find(o.id);
        if (!q || q->chr != o.chr || q->hpmax != o.hpmax) continue;
        const int od = o.brv - q->brv;
        hp_fell |= o.hp < q->hp;
        others_react |= o.react;
        spent |= q->brv > 0 && o.brv == 0;
        gained |= od > 0;
        if (od < 0) lost_all += -od;
        matched |= od < 0 && std::abs(-od - d) <= 3;    // what he lost is what the player got (give or take a frame's regeneration)
        took |= od > 0 && od == -d;                     // and the other way round
        broke |= q->brv > 0 && o.brv == 0 && o.react;   // the player's hit took more than he had
        loss8 |= od <= -8;
        paid_above |= od >= 8 && od < 900 && o.brv > o.base;   // above base: not a refill; 900 and up: the break bonus arriving
    }
    matched |= d > 0 && lost_all == d;

    if (p->hp > 0 && c->hp <= 0) out.push_back({EV_KO, p->hp});
    else if (c->hp < p->hp) {
        if (old.match || c->react || spent) out.push_back({EV_HP_TAKEN, p->hp - c->hp});
    } else if (c->hp > 0 && p->brv > 0 && c->brv == 0) {
        if (c->react) out.push_back({EV_BROKEN, p->brv});
        else if (old.match || hp_fell || others_react) out.push_back({EV_HP_LANDED, p->brv});
        else if (gained) out.push_back({EV_BROKEN, p->brv});   // broken through armour
    } else if (c->hp > 0 && d <= -8 && (c->react || (!old.match && took))) {   // (a reaction's slow drain, -3 a frame, is no hit)
        out.push_back({EV_BRV_TAKEN, -d});
    } else if (c->hp > 0 && d > 8 && !c->react) {
        const bool above = c->brv > c->base;   // the refill after an HP attack or a break stops at base
        if (old.match || (d >= 900 && above)) out.push_back({d >= 900 ? EV_BREAK_BONUS : EV_BRV_LANDED, d});
        else if (s1.paid >= 8 || ((old.paid || s1.moved) && (matched || broke)) || (old.paid && above && (loss8 || others_react))) out.push_back({EV_BRV_LANDED, d});
    } else if (!old.match && c->hp > 0 && p->brv == 0 && c->brv == 0 && c->react && paid_above) {
        out.push_back({EV_BRV_TAKEN, 8});   // hit while broken: nothing left to lose
    }

    if (s1.burst && !s0.burst) {
        if (old.burst) out.push_back({p->exmode || c->exmode ? EV_BURST_OWN : EV_BURST_OTHER, 0});
        else if (s1.burst_by == c->id) out.push_back({EV_BURST_OWN, 0});
        else if (s1.burst_on == c->id) out.push_back({EV_BURST_OTHER, 0});
    } else if (c->exmode && !p->exmode) out.push_back({EV_EXMODE, 0});

    if (old.assist || old.gauge) {
        if (c->gauge < p->gauge - (old.assist ? 5.f : 300.f) && !c->react && !s1.burst) out.push_back({EV_ASSIST, 0});
    } else if (c->out & ~p->out) out.push_back({EV_ASSIST, 0});   // the gauge also empties without a call
    return out;
}

// Events wait here until their frame can no longer be simulated again (rollback). frame(): the events of one gameplay
// frame; redone = that frame was simulated again, so what it said before is void. take(settled): the events of the
// frames before `settled`, each once.
struct Queue {
    struct Item { uint32_t frame; Hit hit; };
    std::vector<Item> pending;
    std::deque<Item> played;
    void clear() { pending.clear(); played.clear(); }
    void frame(uint32_t f, const std::vector<Hit>& hits, bool redone) {
        if (redone) for (size_t i = pending.size(); i-- > 0;) if (pending[i].frame == f) pending.erase(pending.begin() + static_cast<long>(i));
        for (const Hit& h : hits) {
            bool had = false;   // (a corrected frame can shift an event that was already felt by a frame or two)
            if (redone) for (const Item& x : played) had |= x.hit.ev == h.ev && std::abs(static_cast<int>(x.frame - f)) <= 2;
            if (!had) pending.push_back({f, h});
        }
    }
    std::vector<Item> take(uint32_t settled) {
        std::vector<Item> due;
        for (size_t i = 0; i < pending.size();) {
            if (pending[i].frame >= settled) { i++; continue; }
            due.push_back(pending[i]); played.push_back(pending[i]);
            pending.erase(pending.begin() + static_cast<long>(i));
        }
        while (played.size() > 64) played.pop_front();
        return due;
    }
};

}  // namespace rumble

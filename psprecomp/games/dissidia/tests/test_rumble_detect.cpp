// What the controller vibrates for (runtime/rumble_detect.h) on made-up fights; the numbers are from real [RTRACE] logs.
// An argument MATCH / GAUGE / ASSIST / BURST / PAID turns that opt-out on: the test then fails.
#include "rumble_detect.h"
#include <cstdio>
#include <cstring>

using namespace rumble;
namespace {
Old g_old;
int g_bad = 0;
Fighter fighter(uint32_t id, int hp = 9844, int brv = 1076) { Fighter f; f.id = id; f.chr = static_cast<int>(id); f.hp = hp; f.hpmax = 9844; f.brv = brv; f.base = 1076; return f; }
Sample two() { Sample s; s.me = 1; s.f = {fighter(1), fighter(2)}; return s; }
Fighter& me(Sample& s) { return s.f[0]; }
Fighter& foe(Sample& s) { return s.f[1]; }
void expect(const char* what, const Sample& a, const Sample& b, std::initializer_list<Ev> want) {
    const std::vector<Hit> got = detect(a, b, g_old);
    bool same = got.size() == want.size();
    size_t i = 0;
    for (Ev e : want) { if (same && got[i].ev != e) same = false; i++; }
    if (same) return;
    g_bad++;
    std::printf("FAIL %s: got", what);
    for (const Hit& h : got) std::printf(" %d", h.ev);
    std::printf("\n");
}
void detection() {
    Sample a = two(), b;
    expect("nothing happens", a, a, {});
    b = a; foe(b).brv -= 200; foe(b).react = true; me(b).brv += 200; b.moved = true; expect("his Bravery hit lands", a, b, {EV_BRV_LANDED});
    me(a).brv = 3; b = a; foe(b).brv -= 29; me(b).brv = 35; b.moved = true; expect("a hit while refilling, the foe regenerating", a, b, {EV_BRV_LANDED}); a = two();
    me(a).brv = 747; foe(a).brv = 232; b = a; me(b).brv = 824; b.paid = 77; expect("a hit whose loss the foe regains in the same frame", a, b, {EV_BRV_LANDED}); a = two();
    b = a; me(b).brv -= 200; me(b).react = true; foe(b).brv += 200; expect("a Bravery hit on him", a, b, {EV_BRV_TAKEN});
    b = a; me(b).brv -= 200; foe(b).brv += 200; expect("a Bravery hit through armour", a, b, {EV_BRV_TAKEN});
    me(a).react = true; b = a; me(b).brv -= 3; expect("a reaction's drain", a, b, {});
    a = two(); me(a).brv = 23; b = a; me(b).brv = 189; expect("the refill after an HP attack", a, b, {});
    foe(a).react = true; b = a; me(b).brv = 189; expect("the refill while the foe still reels", a, b, {});
    me(a).brv = 1033; foe(a).brv = 1120; b = a; me(b).brv = 1076; foe(b).brv = 1076; expect("the refill while the foe falls back to his base", a, b, {});
    a = two(); me(a).brv = 0; b = a; me(b).brv = 1076; expect("a refill in one step is no break bonus", a, b, {});
    a = two(); me(a).brv = 1087; b = a; me(b).brv = 3071; expect("the break bonus", a, b, {EV_BREAK_BONUS});
    a = two(); me(a).brv = 2280; foe(a).brv = 0; foe(a).react = true; b = a; me(b).brv = 2364; expect("the rest of the break bonus, a frame later", a, b, {});
    b.paid = 84; expect("a hit on a broken foe", a, b, {EV_BRV_LANDED});
    a = two(); me(a).brv = 1111; b = a; me(b).brv = 0; foe(b).hp -= 1111; foe(b).react = true; expect("his HP attack lands", a, b, {EV_HP_LANDED});
    b = a; me(b).brv = 0; expect("his Bravery is reset", a, b, {});
    b = a; me(b).brv = 0; me(b).react = true; foe(b).brv += 290; expect("broken", a, b, {EV_BROKEN});
    b = a; me(b).brv = 0; foe(b).brv += 290; expect("broken through armour", a, b, {EV_BROKEN});
    a = two(); foe(a).brv = 5000; b = a; me(b).hp -= 2000; me(b).react = true; foe(b).brv = 0; expect("an HP attack on him", a, b, {EV_HP_TAKEN});
    a = two(); b = a; me(b).hp -= 2000; expect("HP rewritten without a hit", a, b, {});
    b = a; me(b).chr = 9; me(b).hp = 3000; me(b).brv = 40; expect("another fighter built into his actor", a, b, {});
    b = a; me(b).hp = -1260; me(b).react = true; expect("KO", a, b, {EV_KO});
    b = a; b.me = 2; expect("tag-in: the change itself", a, b, {});
    b = a; b.me = 0; me(b).hp = 0; expect("the fallen player's fighter is left: the KO still comes", a, b, {EV_KO});
    b = a; b.me = 0; expect("watching: nobody", a, b, {});
    Sample w = a; w.me = 0; b = w; me(b).hp -= 500; me(b).react = true; expect("watching: a hit is nobody's", w, b, {});
    b = a; b.f.push_back(fighter(3)); Sample b2 = b; b2.f[2].brv -= 300; b2.f[2].react = true; foe(b2).brv += 300; expect("others fight each other", b, b2, {});
    b = a; b.phase = 5; Sample r = b; me(r).brv += 500; expect("results screen", b, r, {});

    a = two(); me(a).gauge = 9900; b = a; me(b).gauge = 0; expect("the game empties the gauge without a call", a, b, {});
    b = a; me(b).gauge = 9893; expect("the gauge drains", a, b, {});
    b = a; me(b).out = 4; expect("assist call", a, b, {EV_ASSIST});

    a = two(); me(a).exmode = true; b = a; b.burst = true; b.burst_by = 2; b.burst_on = 3; expect("a burst between others", a, b, {});
    b.burst_on = 1; expect("a foe's burst on him", a, b, {EV_BURST_OTHER});
    b.burst_by = 1; b.burst_on = 2; expect("his own burst", a, b, {EV_BURST_OWN});
    a = two(); b = a; me(b).exmode = true; expect("EX Mode", a, b, {EV_EXMODE});
}
void rollback() {
    Queue q; const std::vector<Hit> hit = {{EV_BRV_TAKEN, 100}};
    auto n = [&](uint32_t settled) { return q.take(settled).size(); };
    auto want = [&](const char* what, size_t got, size_t w) { if (got != w) { g_bad++; std::printf("FAIL %s: %zu events, want %zu\n", what, got, w); } };
    q.frame(10, hit, false); want("an unsettled frame waits", n(10), 0); want("and plays once it is settled", n(11), 1); want("once", n(20), 0);
    q.frame(10, hit, true); want("simulated again: not repeated", n(20), 0);
    q.frame(30, hit, false); q.frame(30, {}, true); want("a mispredicted hit is never felt", n(40), 0);
    q.frame(50, {}, false); q.frame(50, hit, true); want("a hit only the correction shows is felt", n(60), 1);
    q.frame(51, hit, true); want("the same hit, shifted a frame by a later correction", n(60), 0);
}
}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        g_old.match |= !std::strcmp(argv[i], "MATCH"); g_old.gauge |= !std::strcmp(argv[i], "GAUGE");
        g_old.assist |= !std::strcmp(argv[i], "ASSIST"); g_old.burst |= !std::strcmp(argv[i], "BURST"); g_old.paid |= !std::strcmp(argv[i], "PAID");
    }
    detection();
    rollback();
    std::printf("%s (%d failed)\n", g_bad ? "FAIL" : "OK", g_bad);
    return g_bad ? 1 : 0;
}

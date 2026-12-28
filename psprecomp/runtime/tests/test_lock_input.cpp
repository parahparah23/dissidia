// The lock-on button gestures (games/dissidia/runtime/lock_input.h) and the button pairs of psp_padmap.h.
#include "lock_input.h"
#include <cstdio>
#include <vector>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

using namespace padmap;
using lockin::State;
// Runs `bits` for ms (a read every 8 ms) and appends each new non-zero command.
static void run(State& s, int64_t& t, uint32_t bits, int ms, std::vector<uint32_t>& got, int row = -1) {
    static uint32_t last = 0;
    for (const int64_t end = t + ms; t < end; t += 8, row = -1) {
        const uint32_t c = (lockin::step(s, bits, t, row) & lockin::CMD_MASK) >> lockin::CMD_SHIFT;
        if (c && c != last) got.push_back(c);
        last = c;
    }
}
static std::vector<uint32_t> play(std::initializer_list<std::pair<uint32_t, int>> seq) {
    State s; int64_t t = 1000; std::vector<uint32_t> got;
    for (const auto& [bits, ms] : seq) run(s, t, bits, ms, got);
    run(s, t, 0, 800, got);
    return got;
}
using V = std::vector<uint32_t>;
int main() {
    CHECK(play({{K_LOCK_L, 80}}) == V{lockin::LEFT});
    CHECK(play({{K_LOCK_R, 80}}) == V{lockin::RIGHT});
    CHECK(play({{K_LOCK_L, 280}}) == V{lockin::LEFT});                       // still a tap
    CHECK(play({{K_LOCK_L, 900}}) == V{lockin::CORE});                       // held: once, and no switch on release
    CHECK(play({{K_LOCK_R, 900}}) == V{lockin::CORE});
    CHECK(play({{K_LOCK_L, 40}, {K_LOCK_L | K_LOCK_R, 60}, {K_LOCK_R, 40}}) == V{lockin::NEAREST});   // both, 40 ms apart
    CHECK(play({{K_LOCK_L | K_LOCK_R, 600}}) == V{lockin::NEAREST});         // held together: nearest only
    CHECK((play({{K_LOCK_L, 200}, {K_LOCK_L | K_LOCK_R, 30}, {K_LOCK_R, 30}}) == V{lockin::LEFT, lockin::RIGHT}));   // a roll: two taps
    CHECK((play({{K_LOCK_L, 40}, {0, 24}, {K_LOCK_L, 40}}) == V{lockin::LEFT, lockin::LEFT}));   // two quick taps: two commands, a 0 between
    CHECK(play({{K_LOCK_LNOW, 16}}) == V{lockin::LEFT});                     // the direct ones act on the press
    CHECK(play({{K_LOCK_CORE, 900}}) == V{lockin::CORE});
    CHECK(play({{K_LOCK_NEAR, 40}}) == V{lockin::NEAREST});
    CHECK(play({{K_LOCK_NEAR, 900}}) == V{lockin::CORE});                    // held: the core, as with the triggers
    CHECK(play({{K_LOCK_LIST, 500}}) == V{lockin::LIST});                    // a level: as long as it is held
    {   // a tapped row of the list, the game bits untouched, the lock bits gone
        State s; int64_t t = 0; V got; run(s, t, K_L, 200, got, 2); CHECK(got == V{lockin::PICK + 2});
        CHECK((lockin::step(s, K_L | K_CROSS | K_LOCK_L, 5000) & ~lockin::CMD_MASK) == (K_L | K_CROSS));
    }
    {   // the press is sent at once (a tap acts on release, in the same read)
        State s; lockin::step(s, K_LOCK_L, 0);
        CHECK((lockin::step(s, 0, 50) >> lockin::CMD_SHIFT) == lockin::LEFT);
    }
    {   // pairs: both held = the pair's mask only; one held = its own
        Layout l{}; l.in[1] = K_CROSS; l.in[I_X0 + 3] = K_CIRCLE; l.chord[0] = {1, uint8_t(I_X0 + 3), K_LOCK_NEAR};
        CHECK(apply(l, 1ull << 1) == K_CROSS);
        CHECK(apply(l, 1ull << (I_X0 + 3)) == K_CIRCLE);
        CHECK(apply(l, (1ull << 1) | (1ull << (I_X0 + 3))) == K_LOCK_NEAR);
    }
    if (!fails) std::printf("lock_input: ok\n");
    return fails != 0;
}

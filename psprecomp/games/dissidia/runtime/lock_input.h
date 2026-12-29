// games/dissidia/runtime/lock_input.h - this machine's lock-on buttons turned into the command the simulation reads.
//
// The pad's lock pseudo-buttons (psp_padmap.h K_LOCK_*) are timing-dependent (tap / hold / both), so they are resolved
// here, on the machine whose pad it is, into a 4-bit command in pad bits 24..27. That field travels with the input word
// (offline, lock-step, rollback) and lockhold.cpp acts on each change to a non-zero value, on every copy alike.
// Pure (time comes in), tested by runtime/tests/test_lock_input.cpp.
#pragma once
#include "psp_padmap.h"
#include <cstdint>

namespace lockin {
constexpr uint32_t CMD_SHIFT = 24, CMD_MASK = 0xFu << CMD_SHIFT;
enum Cmd : uint32_t { NONE = 0, LEFT = 1, RIGHT = 2, NEAREST = 3, CORE = 4, LIST = 5, PICK = 8 };   // PICK + n: fighter n of the battle (a tapped row)
constexpr int64_t HOLD_MS = 300;   // a trigger (or a touch button) held this long is a hold (the EX core), not a tap
constexpr int64_t BOTH_MS = 120;   // the second trigger this soon after the first: both (the nearest enemy), neither switches
constexpr int64_t SEND_MS = 100;   // a command stays in the pad this long, then 0 for GAP_MS, so a 30 Hz read sees each
constexpr int64_t GAP_MS = 50;

struct State {
    bool down[3] = {}, used[3] = {};   // left, right, nearest
    int64_t at[3] = {};
    uint32_t prev = 0;             // the direct bits of the last call
    uint32_t q[4] = {}; int n = 0; // commands waiting to be sent
    uint32_t sending = 0; int64_t until = 0, gap = 0; int reads = 0;
    bool list_off = false;         // a card was picked: the list button opens it again only after it was let go
};

inline void push(State& s, uint32_t c) { if (s.n < 4) s.q[s.n++] = c; }

// raw: the pad with the K_LOCK_* bits. Returns it without them, with the command field. tap_row: the fighter of a card
// of the enemy list picked by a tap or its face button (-1 = none). Safe to call any number of times per frame.
inline uint32_t step(State& s, uint32_t raw, int64_t now_ms, int tap_row = -1) {
    const bool in[3] = {(raw & padmap::K_LOCK_L) != 0, (raw & padmap::K_LOCK_R) != 0, (raw & padmap::K_LOCK_NEAR) != 0};
    for (int i = 0; i < 3; i++) {
        if (in[i] && !s.down[i]) {
            s.down[i] = true; s.used[i] = false; s.at[i] = now_ms;
            if (const int o = 1 - i; i < 2 && s.down[o] && !s.used[o] && now_ms - s.at[o] <= BOTH_MS) { s.used[0] = s.used[1] = true; push(s, NEAREST); }
        }
        if (s.down[i] && !s.used[i] && now_ms - s.at[i] >= HOLD_MS) { s.used[i] = true; push(s, CORE); }
        if (!in[i] && s.down[i]) { s.down[i] = false; if (!s.used[i]) push(s, i == 0 ? LEFT : i == 1 ? RIGHT : NEAREST); }
    }
    const uint32_t edge = raw & ~s.prev;
    s.prev = raw;
    if (edge & padmap::K_LOCK_LNOW) push(s, LEFT);
    if (edge & padmap::K_LOCK_RNOW) push(s, RIGHT);
    if (edge & padmap::K_LOCK_CORE) push(s, CORE);
    if (tap_row >= 0 && tap_row < 8) { push(s, PICK + static_cast<uint32_t>(tap_row)); s.list_off = true; }
    if (!(raw & padmap::K_LOCK_LIST)) s.list_off = false;
    if (s.sending && now_ms >= s.until && s.reads >= 2) { s.sending = 0; s.gap = now_ms + GAP_MS; }
    if (!s.sending && s.n && now_ms >= s.gap) {
        s.sending = s.q[0]; for (int i = 1; i < s.n; i++) s.q[i - 1] = s.q[i]; s.n--;
        s.until = now_ms + SEND_MS; s.reads = 0;
    }
    if (s.sending) s.reads++;
    const uint32_t cmd = s.sending ? s.sending : (raw & padmap::K_LOCK_LIST) && !s.list_off && now_ms >= s.gap ? uint32_t(LIST) : 0u;
    return (raw & ~(padmap::K_LOCK_ALL | CMD_MASK)) | (cmd << CMD_SHIFT);
}
}  // namespace lockin

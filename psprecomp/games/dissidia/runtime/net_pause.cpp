// Pause on disconnect (online battles). A lock-step battle already stands still while input is missing, with every copy
// on the same frame. This file adds an on-screen countdown after 2 s, a longer give-up time, the "connection restored"
// message and the end decision (every copy ends the same way when its own wait runs out).
//
//   PSPRECOMP_NETPAUSE_S=<s>        how long the match waits for the missing player (default 28; the game itself gives up at 30); falls back to PSPRECOMP_TTLOCK_TIMEOUT
//   PSPRECOMP_NETPAUSE_SHOW_S=<s>   the hold length from which the countdown shows (default 2)
//   PSPRECOMP_NETPAUSE_OFF=1        old behaviour: no overlay, give up after 10 s
//   PSPRECOMP_TEST_NETDROP=<at_s>:<len_s>   test aid: this copy's network drops every packet (both directions) from <at_s> seconds after the
//                                   battle's first frame for <len_s> seconds
#include "net_pause.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "psp_ge_draw.h"

void psp_adhoc_test_drop_window(int64_t from_us, int64_t until_us);   // psp_hle_adhoc.cpp
void psp_adhoc_hold_peers(int64_t until_us);                          // psp_hle_adhoc.cpp: peers are not expired / timed out until then

namespace {
int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Cfg { bool off = false; double timeout_s = 28, show_s = 2; };   // below the 30 s (900 held frames) after which the game itself leaves the match, without the message
const Cfg& cfg() {
    static Cfg c = [] {
        Cfg k; const char* e;
        if ((e = std::getenv("PSPRECOMP_NETPAUSE_OFF")) && e[0] && e[0] != '0') k.off = true;
        if ((e = std::getenv("PSPRECOMP_NETPAUSE_S"))) k.timeout_s = std::atof(e);
        else if ((e = std::getenv("PSPRECOMP_TTLOCK_TIMEOUT"))) k.timeout_s = std::atof(e);
        if ((e = std::getenv("PSPRECOMP_NETPAUSE_SHOW_S"))) k.show_s = std::atof(e);
        return k;
    }();
    return c;
}

bool g_paused = false;
int64_t g_pause_start_us = 0, g_toast_us = 0;
uint32_t g_pause_frame = 0, g_last_frame = 0xFFFFFFFFu;
bool g_test_armed = false;
const int kToastY = 84;   // PSP pixels from the top: a little above the middle of the picture, clear of the HUD
}  // namespace

int64_t dissidia_net_pause_timeout_us() { return cfg().off ? 10000000 : static_cast<int64_t>(cfg().timeout_s * 1e6); }
bool dissidia_net_pause_active() { return g_paused; }

bool dissidia_net_pause_on_loss(uint32_t frame, int64_t silent_us, const char* who) {
    const Cfg& c = cfg();
    const int64_t limit = dissidia_net_pause_timeout_us();
    if (c.off) return silent_us <= limit;
    const std::string name = who && who[0] ? who : "another player";
    if (limit > 0 && silent_us >= limit) {
        std::fprintf(stderr, "[NETPAUSE] frame %u: %s did not come back within %.0f s: the match ends\n", frame, name.c_str(), limit / 1e6);
        char b[160];
        std::snprintf(b, sizeof b, "Connection lost\n%s did not come back in time.\nThe match ends.", name.c_str());
        ge_draw_toast(b, 4000, kToastY);
        g_paused = false;
        psp_adhoc_hold_peers(0);
        return false;
    }
    const int64_t t = now_us();
    if (silent_us >= 1500000) psp_adhoc_hold_peers(t + 2000000);   // from 1.5 s of silence the link layers keep the peer (they would expire it at 4 s); renewed every held frame
    if (silent_us < static_cast<int64_t>(c.show_s * 1e6)) return true;
    if (!g_paused) {
        g_paused = true; g_pause_start_us = t - silent_us; g_pause_frame = frame; g_toast_us = 0;
        std::fprintf(stderr, "[NETPAUSE] frame %u: nothing from %s for %.1f s: the match is paused for everyone (waits %.0f s)\n", frame, name.c_str(), silent_us / 1e6, limit / 1e6);
    }
    if (t - g_toast_us >= 100000) {
        g_toast_us = t;
        char b[200];
        if (limit > 0) {
            const int left = static_cast<int>((limit - silent_us + 999999) / 1000000);
            std::snprintf(b, sizeof b, "Connection lost\nWaiting for %s to reconnect...\nThe match ends in %d s", name.c_str(), left);
        } else std::snprintf(b, sizeof b, "Connection lost\nWaiting for %s to reconnect...", name.c_str());
        ge_draw_toast(b, 600, kToastY);
    }
    return true;
}

void dissidia_net_pause_frame(uint32_t frame) {
    if (g_last_frame == 0xFFFFFFFFu || frame < g_last_frame) {   // first frame of a battle
        g_paused = false;
        const char* d = std::getenv("PSPRECOMP_TEST_NETDROP");
        int a = 0, l = 0;
        if (d && !g_test_armed && std::sscanf(d, "%d:%d", &a, &l) == 2) {
            g_test_armed = true;
            const int64_t t = now_us();
            psp_adhoc_test_drop_window(t + a * 1000000ll, t + (a + l) * 1000000ll);
            std::fprintf(stderr, "[NETPAUSE] test: this copy's network drops from +%d s for %d s\n", a, l);
        }
    }
    g_last_frame = frame;
    if (!g_paused) return;
    g_paused = false;
    psp_adhoc_hold_peers(now_us() + 3000000);   // the peer's beacon (0.5 s) has not been seen yet: without this grace its 4 s expiry fires at once and ends the group
    std::fprintf(stderr, "[NETPAUSE] frame %u: connection restored after %.1f s (paused at frame %u): the match goes on\n", frame, (now_us() - g_pause_start_us) / 1e6, g_pause_frame);
    ge_draw_toast("Connection restored\nThe match goes on", 2500, kToastY);
}

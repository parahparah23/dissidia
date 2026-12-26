// The FPS counter's numbers and text (psp_fps_count.h).
#include "psp_fps_count.h"
#include <cstdio>
static int bad = 0;
static void check(const std::string& got, const char* want, const char* what) {
    if (got != want) bad++;
    std::printf("%s  %s: \"%s\"\n", got == want ? "ok  " : "FAIL", what, got.c_str());
}
static std::string window(FpsCount& c, int direct, uint64_t q, uint64_t q_real, bool fg = true) {   // 500 ms
    for (int i = 0; i < direct; i++) c.direct++;
    uint64_t all = 0, real = 0;
    c.take(q, q_real, &all, &real);
    if (real > all) bad++;
    return fps_counter_text(fg, 57.0, all, real, 500);
}
int main() {
    FpsCount c;
    c.restart(1000, 500);   // counts from before the counter was on are not this window's
    check(window(c, 28, 1000, 500, false), "57", "Off: the text as before");
    check(window(c, 0, 1056, 528), "112 (56)", "generating: all from the queue");
    check(window(c, 3, 1102, 553), "98 (56)", "into replay: queued and direct together, once each");
    check(window(c, 28, 1102, 553), "56 (56)", "stepped back or replay: nothing generated, equal");
    check(window(c, 0, 40, 20), "80 (40)", "a new presenter counts from 0");
    return bad != 0;
}

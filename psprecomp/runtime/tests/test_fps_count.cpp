// The FPS counter's numbers and text (psp_fps_count.h), counted through the presenter queue as vkgl does it.
#include "vk/vkgl_present_queue.h"
#include <cstdio>
#include <memory>
static int bad = 0;
static void check(const std::string& got, const char* want, const char* what) {
    if (got != want) bad++;
    std::printf("%s  %s: \"%s\"\n", got == want ? "ok  " : "FAIL", what, got.c_str());
}
static void queued(vkgl::PresentQueue& q, int real, int generated) {   // that many pictures shown by the presenter
    for (int i = 0; i < real + generated; i++) {
        vkgl::PresentItem it, out;
        it.slot = 0;
        it.late_ms = 1e18;
        it.real = i < real;
        q.push(it);
        if (q.next(&out)) q.done(out.slot, true);
    }
}
static std::string window(FpsCount& c, bool fg = true) {   // 500 ms
    uint64_t all = 0, real = 0;
    c.take(&all, &real);
    if (real > all) bad++;
    return fps_counter_text(fg, 57.0, all, real, 500);
}
int main() {
    auto q = std::make_unique<vkgl::PresentQueue>();
    queued(*q, 3, 3);
    FpsCount c;
    c.restart();   // pictures from before the counter was on are not this window's
    c.direct = 28;
    check(window(c, false), "57", "Off: the text as before");
    queued(*q, 9, 1);
    check(window(c), "20 (18)", "generating: all from the queue");
    // timed presentation ends and starts again within a window: the queue is destroyed, what it showed still counts
    q = std::make_unique<vkgl::PresentQueue>();
    queued(*q, 8, 7);
    check(window(c), "30 (16)", "a new presenter showing fewer of the game's own than the last (10/9, then 15/8)");
    queued(*q, 28, 28);
    q = std::make_unique<vkgl::PresentQueue>();   // replay takes over ...
    c.direct += 3;
    queued(*q, 2, 1);                             // ... and the generator again
    check(window(c), "124 (66)", "presenter replaced in the middle of a window, direct ones too");
    c.direct = 28;
    check(window(c), "56 (56)", "stepped back or replay: nothing generated, equal");
    return bad != 0;
}

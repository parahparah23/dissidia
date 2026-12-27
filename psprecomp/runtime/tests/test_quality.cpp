// Quality presets (psp_quality.h): which one a GPU gets, and that a step up never lowers a row.
#include "psp_quality.h"
#include <cstdio>
#include <tuple>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <utility>
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++fails; } } while (0)
static const PspQualityRow* row(const char* key) { for (const auto& r : k_quality_rows) if (!std::strcmp(r.key, key)) return &r; return nullptr; }
int main() {
    // phone, graphics card, its GB, processor threads, GB of memory
    CHECK(psp_quality_auto({true, false, 11.5, 8, 11.4, true}) == PSP_Q_MEDIUM);   // RP6: measured
    CHECK(psp_quality_auto({true, false, -1, 8, 14.5}) == PSP_Q_LOW);       // a phone without ray query (Pixel 10: Low 117 fps, Medium 79 on a 120 Hz screen)
    CHECK(psp_quality_auto({true, false, 5, 8, 5.4, true}) == PSP_Q_LOW);   // a recent phone with little memory
    CHECK(psp_quality_auto({true, true, 16, 8, 16}) == PSP_Q_LOW);          // Android, whatever the driver says
    CHECK(psp_quality_auto({false, false, 10, 8, 14.5}) == PSP_Q_LOW);      // shared memory says nothing
    CHECK(psp_quality_auto({false, false, 10, 8, 14.5, true}) == PSP_Q_MEDIUM);    // the Steam Deck: measured
    CHECK(psp_quality_auto({false, false, 10, 12, 29.9, true}) == PSP_Q_MEDIUM);   // a Ryzen 9600X's own graphics: measured
    CHECK(psp_quality_auto({false, false, -1, 16, 32}) == PSP_Q_LOW);       // OpenGL: unknown
    CHECK(psp_quality_auto({false, true, 2, 16, 32}) == PSP_Q_LOW);         // an old small card
    CHECK(psp_quality_auto({false, true, 4, 16, 32}) == PSP_Q_MEDIUM);
    CHECK(psp_quality_auto({false, true, 6, 20, 31.2}) == PSP_Q_HIGH);      // GTX 1660
    CHECK(psp_quality_auto({false, true, 16, 24, 62}) == PSP_Q_HIGH);       // Ultra is only ever chosen by hand
    CHECK(psp_quality_auto({false, true, -1, 16, 32}) == PSP_Q_MEDIUM);     // a card that does not say
    CHECK(psp_quality_auto({false, true, 8, 4, 16}) == PSP_Q_MEDIUM);       // a good card with a four-thread processor
    CHECK(psp_quality_auto({false, true, 8, 2, 16}) == PSP_Q_LOW);
    CHECK(psp_quality_auto({false, true, 8, 12, 7.8}) == PSP_Q_MEDIUM);     // 8 GB of memory, less what the firmware takes
    CHECK(psp_quality_auto({false, true, 8, 12, 3.9}) == PSP_Q_LOW);
    CHECK(psp_quality_auto({false, true, 8, 0, 0}) == PSP_Q_HIGH);          // the system does not say: only the card counts
    CHECK(psp_quality_auto({false, true, 4, 12, 16, false, 4}) == PSP_Q_MEDIUM && psp_quality_auto({false, true, 4, 12, 16, false, 3}) == PSP_Q_HIGH && psp_quality_auto({true, false, 8, 8, 12, true, 3}) == PSP_Q_MEDIUM);   // the screen counts for a small card
    for (const auto& r : k_quality_rows)
        for (int q = PSP_Q_LOW; q <= PSP_Q_ULTRA; ++q) CHECK(std::atof(r.value[q]) >= std::atof(r.value[q - 1]));
    for (const char* off : {"ssao", "contact_shadows", "ssr", "rt_shadow_level", "rt_refl_level", "post_aa"}) { CHECK(row(off)); if (row(off)) CHECK(!std::strcmp(row(off)->value[PSP_Q_LOW], "0")); }
    CHECK(row("render_scale") && !std::strcmp(row("render_scale")->value[PSP_Q_LOW], "2"));
    CHECK(row("relief") && !std::strcmp(row("relief")->value[PSP_Q_LOW], "2"));
    for (const char* rt : {"rt_shadow_level", "rt_refl_level"}) CHECK(row(rt) && !std::strcmp(row(rt)->value[PSP_Q_MEDIUM], "0"));
    CHECK(psp_quality_parse("ultra") == PSP_Q_ULTRA && psp_quality_parse("low") == PSP_Q_LOW && psp_quality_parse("auto") == PSP_Q_AUTO && psp_quality_parse("") == PSP_Q_AUTO && psp_quality_parse("9") == PSP_Q_AUTO);
    CHECK(psp_quality_parse("battery") == PSP_Q_BATTERY);
    for (const char* off : {"relief", "grass", "trees", "crystals", "marks", "water", "air", "ssao", "rt_shadow_level"}) CHECK(row(off) && !std::strcmp(row(off)->value[PSP_Q_BATTERY], "0"));
    for (const auto& [hz, fps] : {std::pair{0, 60}, {30, 30}, {48, 60}, {59, 60}, {60, 60}, {75, 90}, {90, 90}, {119, 120}, {120, 120}, {144, 150}, {165, 180}, {240, 240}, {360, 240}})   // the display's rate, never under it
        CHECK(psp_default_fps(hz, 16, false) == fps);
    CHECK(psp_default_fps(165, 8, true) == 120 && psp_default_fps(90, 8, true) == 90 && psp_default_fps(144, 2, false) == 60 && psp_default_fps(144, 0, false) == 150);
    {   // the benchmark's advice, with the numbers of 27 Dec (docs/GRAPHICS.md): battery, Low, Medium, High, Ultra
        const PspBench deck[] = {{}, {87, 77}, {85, 69}, {33, 16}, {}}, pixel[] = {{}, {76, 62}, {54, 49}, {17, 13}, {}}, gre[] = {{}, {240, 240}, {240, 240}, {229, 173}, {184, 158}}, slow[] = {{}, {28, 21}, {}, {}, {}}, tv[] = {{}, {60, 58}, {60, 58}, {59, 57.5}, {41, 30}};
        CHECK(psp_bench_pick(deck, 90) == PSP_Q_MEDIUM && psp_bench_pick(pixel, 120) == PSP_Q_LOW && psp_bench_pick(gre, 240) == PSP_Q_ULTRA && psp_bench_pick(slow, 60) == PSP_Q_LOW && psp_bench_pick(tv, 60) == PSP_Q_HIGH);
        CHECK(psp_bench_fps(85, 90) == 90 && psp_bench_fps(76, 120) == 90 && psp_bench_fps(184, 240) == 210 && psp_bench_fps(28, 60) == 30 && psp_bench_fps(59, 60) == 60 && psp_bench_fps(117, 120) == 120 && psp_bench_fps(60, 120) == 60);
    }
    // the presets' render scale stops at the display: Deck, 720p, 1080p, 1200p, ultrawide, 1440p, 4K, a portrait monitor, not known
    for (const auto& [w, h, most] : {std::tuple{1280, 800, 3.f}, {1280, 720, 3.f}, {1920, 1080, 4.f}, {1920, 1200, 4.f}, {3440, 1440, 6.f}, {2560, 1440, 6.f}, {3840, 2160, 8.f}, {1080, 1920, 2.5f}, {480, 272, 1.f}, {0, 0, 0.f}})
        CHECK(psp_quality_scale_cap(w, h) == most);
    {   // Automatic learns: seconds, slowest tenth, GPU ms, share of the scale, online
        const PspFight fine{60, 118, 2, 1}, slow{60, 50, 15, 1}, awful{60, 20, 40, 1}, blurred{60, 119, 8, 0.6}, mush{60, 87, 7.4, 0.46}, stalled{60, 40, 2, 1, true}, busy{60, 119, 6, 1}, brief{10, 20, 40, 1};
        const auto after = [](PspLearn l, const PspFight& f, int n, int fps = 120) { while (n--) l = psp_quality_learn(l, f, fps); return l; };
        const PspLearn med{PSP_Q_MEDIUM}, high{PSP_Q_HIGH};
        CHECK(after(high, slow, 1).level == PSP_Q_HIGH && after(high, slow, 2).level == PSP_Q_MEDIUM && after(high, awful, 1).level == PSP_Q_MEDIUM && after(high, awful, 9).level == PSP_Q_LOW);
        CHECK(after(high, blurred, 1).level == PSP_Q_HIGH && after(high, blurred, 2).level == PSP_Q_MEDIUM && after(high, mush, 1).level == PSP_Q_MEDIUM && after(high, stalled, 9).level == PSP_Q_HIGH && after(high, brief, 9).level == PSP_Q_HIGH && after(high, busy, 9).level == PSP_Q_HIGH);
        CHECK(after(high, fine, 1).level == PSP_Q_HIGH && after(high, fine, 2).level == PSP_Q_ULTRA && after(high, fine, 99).level == PSP_Q_ULTRA);
        CHECK(after(after(high, slow, 2), {60, 119, 1, 1}, 9).level == PSP_Q_MEDIUM && after(after(high, slow, 2), {60, 119, 1, 1}, 10).level == PSP_Q_HIGH);   // it was too much before: ten good fights first
        CHECK(after(med, {60, 59, 2, 1}, 2, 60).level == PSP_Q_HIGH && after(high, {60, 29, 9, 1}, 9, 30).level == PSP_Q_ULTRA && after(high, slow, 9, 0).level == PSP_Q_HIGH);
    }
    CHECK(psp_quality_rt(2, true, 1, 0) == 2 && psp_quality_rt(2, false, 1, 3) == 3);   // ray tracing under Automatic: the GPU's own level, then the preset's
    CHECK(psp_quality_rt(0, false, 1, 3) == 0 && psp_quality_rt(0, true, 1, 2) == 0);   // no hardware for it: never
    CHECK(psp_quality_rt(3, true, 4, 3) == 0);   // split screen: none
    CHECK(psp_quality_split(PSP_Q_HIGH, 0) == PSP_Q_HIGH && psp_quality_split(PSP_Q_ULTRA, 1) == PSP_Q_ULTRA);   // split screen: at most Medium for two views, Low for more, whatever was learned
    for (int q = PSP_Q_LOW; q <= PSP_Q_ULTRA; ++q) CHECK(psp_quality_split(q, 2) == (q >= PSP_Q_HIGH ? PSP_Q_MEDIUM : PSP_Q_LOW) && psp_quality_split(q, 3) == PSP_Q_LOW && psp_quality_split(q, 4) == PSP_Q_LOW);
    {   // split screen learns too, but a raise over its start has to hold what the preset under it held
        const auto fight = [](PspLearn l, double low, double gpu, int start, int n = 1, int fps = 144) { PspFight f; f.secs = 60; f.low = low; f.gpu_ms = gpu; while (n--) l = psp_quality_learn(l, f, fps, start); return l; };
        PspLearn l; l.level = PSP_Q_LOW;
        CHECK(fight(l, 36, 1.8, PSP_Q_LOW, 5).level == PSP_Q_LOW);            // four players at 36: never up (counted by view it read as 143)
        l = fight(l, 141, 1.8, PSP_Q_LOW, 2); CHECK(l.level == PSP_Q_MEDIUM);   // room in two fights: tried
        CHECK(fight(l, 130, 3.4, PSP_Q_LOW, 20).level == PSP_Q_MEDIUM);       // it holds: kept
        CHECK(fight(l, 82, 3.4, -1, 3).level == PSP_Q_MEDIUM);                // (one picture: 82 is no reason to go down)
        l = fight(l, 82, 3.4, PSP_Q_LOW); CHECK(l.level == PSP_Q_LOW && l.limit == PSP_Q_MEDIUM);   // it does not: back after one fight
        CHECK(fight(l, 143, 1.8, PSP_Q_LOW, 50).level == PSP_Q_LOW);          // and not tried again
        PspLearn h; h.level = PSP_Q_HIGH;                                       // learned by view before: finds its way down
        CHECK(fight(h, 40, 5, PSP_Q_LOW, 2).level == PSP_Q_LOW);
        PspLearn m; m.level = PSP_Q_MEDIUM;                                     // two players start with Medium: the usual rule down from there
        CHECK(fight(m, 90, 2, PSP_Q_MEDIUM, 5).level == PSP_Q_MEDIUM && fight(m, 40, 2, PSP_Q_MEDIUM, 2).level == PSP_Q_LOW);
    }
    { PspSplitViews w; CHECK(!w.step(false, 0, 1000) && w.step(true, 4, 2000) && w.views == 4);   // from the loading of the battle on
      CHECK(!w.step(false, 0, 3000) && !w.step(false, 0, 4400) && !w.step(true, 4, 4450) && w.views == 4);   // a cut between rounds changes nothing
      CHECK(!w.step(false, 0, 5000) && w.step(false, 0, 6500) && w.views == 0);   // left
      CHECK(w.step(true, 2, 7000) && w.step(true, 0, 7100) && w.views == 0); }   // another fight without split screen
    CHECK(psp_battery_fps(0) == 30 && psp_battery_fps(60) == 60);   // Battery Saver's frame cap, and one the player set while it is on
    {   // a headset: never the one-eyed effects; a standalone one is sharper the lower its rate is, and a preset picked by hand keeps its own scale (psp_settings.cpp quality_value)
        const auto scale = [](int hz) { const char* v = psp_quality_headset("render_scale", true, true, hz); return v ? std::atof(v) : 0.0; };
        CHECK(scale(0) == scale(72) && scale(72) >= scale(80) && scale(80) >= scale(90) && scale(90) >= scale(120) && scale(120) >= 1.5);
        for (int hz : {72, 80, 90, 120}) CHECK(std::atof(psp_quality_headset("render_scale", true, true, hz, true)) >= scale(hz));   // Space Warp leaves time for a sharper picture, never a coarser one
        CHECK(!psp_quality_headset("render_scale", true, false, 90, true) && !std::strcmp(psp_quality_headset("menu_render_scale", true, true, 90, true), "3"));
        CHECK(!psp_quality_headset("render_scale", false, true, 90) && !psp_quality_headset("render_scale", true, false, 90) && !psp_quality_headset("ssao", false, true, 90) && !std::strcmp(psp_quality_headset("ssao", true, false, 90), "0") && !std::strcmp(psp_quality_headset("rt_shadow_level", false, false, 72), "0"));
        CHECK(!std::strcmp(psp_quality_headset("grass", true, true, 72), "1") && !psp_quality_headset("grass", true, false, 72));
    }
    if (!fails) std::printf("quality: ok\n");
    return fails != 0;
}

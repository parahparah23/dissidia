// Quality presets (psp_quality.h): which one a GPU gets, and that a step up never lowers a row.
#include "psp_quality.h"
#include <cstdio>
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
    CHECK(psp_battery_fps(0) == 30 && psp_battery_fps(60) == 60);   // Battery Saver's frame cap, and one the player set while it is on
    {   // a headset: never the one-eyed effects; a standalone one is sharper the lower its rate is, and a preset picked by hand keeps its own scale (psp_settings.cpp quality_value)
        const auto scale = [](int hz) { const char* v = psp_quality_headset("render_scale", true, true, hz); return v ? std::atof(v) : 0.0; };
        CHECK(scale(0) == scale(72) && scale(72) >= scale(80) && scale(80) >= scale(90) && scale(90) >= scale(120) && scale(120) >= 1.5);
        CHECK(!psp_quality_headset("render_scale", false, true, 90) && !psp_quality_headset("render_scale", true, false, 90) && !psp_quality_headset("ssao", false, true, 90) && !std::strcmp(psp_quality_headset("ssao", true, false, 90), "0") && !std::strcmp(psp_quality_headset("rt_shadow_level", false, false, 72), "0"));
        CHECK(!std::strcmp(psp_quality_headset("grass", true, true, 72), "1") && !psp_quality_headset("grass", true, false, 72));
    }
    if (!fails) std::printf("quality: ok\n");
    return fails != 0;
}

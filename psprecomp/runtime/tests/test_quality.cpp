// Quality presets (psp_quality.h): which one a GPU gets, and that a step up never lowers a row.
#include "psp_quality.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++fails; } } while (0)
static const PspQualityRow* row(const char* key) { for (const auto& r : k_quality_rows) if (!std::strcmp(r.key, key)) return &r; return nullptr; }
int main() {
    // phone, graphics card, its GB, processor threads, GB of memory
    CHECK(psp_quality_auto({true, false, 11.5, 8, 11.4}) == PSP_Q_LOW);     // a phone
    CHECK(psp_quality_auto({true, true, 16, 8, 16}) == PSP_Q_LOW);          // Android, whatever the driver says
    CHECK(psp_quality_auto({false, false, 10, 8, 14.5}) == PSP_Q_LOW);      // shared memory says nothing
    CHECK(psp_quality_auto({false, false, 10, 8, 14.5, true}) == PSP_Q_MEDIUM);   // the Steam Deck: measured
    CHECK(psp_is_deck("AMD Custom GPU 0932 (RADV VANGOGH)") && psp_is_deck("AMD Custom GPU 0405 (RADV VANGOGH)") && !psp_is_deck("AMD Radeon 780M (RADV PHOENIX)") && !psp_is_deck(""));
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
    CHECK(row("relief") && !std::strcmp(row("relief")->value[PSP_Q_LOW], "1"));
    CHECK(psp_quality_parse("ultra") == PSP_Q_ULTRA && psp_quality_parse("low") == PSP_Q_LOW && psp_quality_parse("auto") == PSP_Q_AUTO && psp_quality_parse("") == PSP_Q_AUTO && psp_quality_parse("9") == PSP_Q_AUTO);
    CHECK(psp_quality_parse("battery") == PSP_Q_BATTERY);
    for (const char* off : {"relief", "grass", "trees", "crystals", "marks", "water", "air", "ssao", "rt_shadow_level"}) CHECK(row(off) && !std::strcmp(row(off)->value[PSP_Q_BATTERY], "0"));
    CHECK(psp_battery_fps(0) == 30 && psp_battery_fps(60) == 60);   // Battery Saver's frame cap, and one the player set while it is on
    {   // a headset: never the one-eyed effects; a standalone one is sharper the lower its rate is, and a preset picked by hand keeps its own scale (psp_settings.cpp quality_value)
        const auto scale = [](int hz) { const char* v = psp_quality_headset("render_scale", true, true, hz); return v ? std::atof(v) : 0.0; };
        CHECK(scale(0) == scale(72) && scale(72) >= scale(80) && scale(80) >= scale(90) && scale(90) >= scale(120) && scale(120) >= 1.5);
        for (int hz : {72, 80, 90, 120}) CHECK(std::atof(psp_quality_headset("render_scale", true, true, hz, true)) >= scale(hz));   // Space Warp leaves time for a sharper picture, never a coarser one
        CHECK(!psp_quality_headset("render_scale", true, false, 90, true) && !std::strcmp(psp_quality_headset("menu_render_scale", true, true, 90, true), "3"));
        CHECK(!psp_quality_headset("render_scale", false, true, 90) && !psp_quality_headset("render_scale", true, false, 90) && !psp_quality_headset("ssao", false, true, 90) && !std::strcmp(psp_quality_headset("ssao", true, false, 90), "0") && !std::strcmp(psp_quality_headset("rt_shadow_level", false, false, 72), "0"));
        CHECK(!psp_quality_headset("grass", true, true, 72));
    }
    if (!fails) std::printf("quality: ok\n");
    return fails != 0;
}

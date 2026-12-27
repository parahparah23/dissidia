#pragma once
// Quality presets (Settings > Graphics > Quality, saved as `quality`, env PSPRECOMP_QUALITY). A preset gives a value to every row below that the
// player has not set (settings.ini) and the environment does not set. docs/GRAPHICS.md "Quality presets".
#include <cstring>
#include <initializer_list>

enum PspQuality { PSP_Q_AUTO = -1, PSP_Q_BATTERY, PSP_Q_LOW, PSP_Q_MEDIUM, PSP_Q_HIGH, PSP_Q_ULTRA, PSP_Q_COUNT };
struct PspQualityRow { const char* key; const char* env; const char* value[PSP_Q_COUNT]; };   // settings.ini key, its variable, Battery Saver / Low / Medium / High / Ultra
/// Battery Saver also caps the frame rate (psp_battery_fps), which saves the most. Low is for weak or old shared graphics, Medium for the Steam Deck and phones like the RP6 (no ray tracing: it halves their frame rate), High for graphics cards. Looks that are a matter of taste (bloom, colours, sharpness, HDR) are in no preset.
inline constexpr PspQualityRow k_quality_rows[] = {
    {"render_scale", "PSPRECOMP_RENDER_SCALE", {"2", "2", "3", "4", "6"}},
    {"menu_render_scale", "PSPRECOMP_RENDER_SCALE", {"2", "2", "3", "4", "6"}},
    {"aniso", "PSPRECOMP_ANISO", {"1", "4", "4", "8", "16"}},
    {"post_aa", "PSPRECOMP_POST_AA", {"0", "0", "1", "2", "2"}},
    {"ssao", "PSPRECOMP_SSAO", {"0", "0", "1", "2", "3"}},
    {"contact_shadows", "PSPRECOMP_CONTACT_SHADOWS", {"0", "0", "1", "2", "3"}},
    {"ssr", "PSPRECOMP_SSR", {"0", "0", "0", "1", "3"}},
    {"rt_shadow_level", "PSPRECOMP_VK_RT", {"0", "0", "0", "2", "3"}},         // Automatic: the GPU's own level (psp_rt_level_for)
    {"rt_refl_level", "PSPRECOMP_VK_RT_REFL", {"0", "0", "0", "2", "3"}},      // the same
    {"relief", "PSPRECOMP_RELIEF", {"0", "2", "2", "3", "3"}},
    {"grass", "PSPRECOMP_GRASS", {"0", "2", "2", "3", "3"}},
    {"trees", "PSPRECOMP_TREES", {"0", "2", "2", "3", "3"}},
    {"crystals", "PSPRECOMP_CRYSTALS", {"0", "2", "2", "3", "3"}},
    {"marks", "PSPRECOMP_MARKS", {"0", "2", "2", "3", "3"}},
    {"water", "PSPRECOMP_WATER", {"0", "2", "2", "3", "3"}},
    {"air", "PSPRECOMP_AIR", {"0", "2", "2", "3", "3"}},
};
struct PspHardware { bool phone, discrete; double vram_gb; int threads; double ram_gb; bool ray_query = false; };   // 0 or less: unknown
/// What Automatic picks: the lowest of what the graphics chip, the processor and the memory can take. Ultra is only chosen by hand.
/// Graphics that share the processor's memory: Medium with ray query, which stands for a recent chip (Steam Deck, RP6 and a Ryzen's two-core
/// graphics hold 60 in the slowest second of a 3v3; docs/GRAPHICS.md "Quality presets"), else Low.
/// shortcut: threads stand for the processor's speed, a short speed test at the start if that puts someone in the wrong class.
inline int psp_quality_auto(const PspHardware& h) {
    const int gpu = h.phone || !h.discrete ? (h.ray_query ? PSP_Q_MEDIUM : PSP_Q_LOW) : h.vram_gb <= 0 ? PSP_Q_MEDIUM : h.vram_gb < 2.5 ? PSP_Q_LOW : h.vram_gb < 5.5 ? PSP_Q_MEDIUM : PSP_Q_HIGH;   // its memory as the measure of the card's class
    const int cpu = h.threads <= 0 ? PSP_Q_HIGH : h.threads < 4 ? PSP_Q_LOW : h.threads < 6 ? PSP_Q_MEDIUM : PSP_Q_HIGH;
    const int ram = h.ram_gb <= 0 ? PSP_Q_HIGH : h.ram_gb < 6 ? PSP_Q_LOW : h.ram_gb < 11 ? PSP_Q_MEDIUM : PSP_Q_HIGH;
    return gpu < cpu ? (gpu < ram ? gpu : ram) : (cpu < ram ? cpu : ram);
}
/// A headset, whatever the preset: null: the preset's value. Ray tracing and smooth edges know one eye only and stay off; `standalone` (the game runs on the headset itself) has no
/// time for the other effects of the finished picture either (shading in corners, reflections). With Automatic there (`automatic`): a sharper picture the lower the refresh rate hz is (0: not known yet), so that a fight of six stays under
/// the time of one picture; Dynamic Resolution takes care of the rest.
inline const char* psp_quality_headset(const char* key, bool standalone, bool automatic, int hz) {
    for (const char* k : {"rt_shadow_level", "rt_refl_level", "post_aa"}) if (!std::strcmp(key, k)) return "0";
    if (!standalone) return nullptr;
    for (const char* k : {"ssao", "contact_shadows", "ssr"}) if (!std::strcmp(key, k)) return "0";
    if (!automatic) return nullptr;
    if (!std::strcmp(key, "menu_render_scale")) return "3";
    for (const char* k : {"aniso", "relief", "grass", "trees", "crystals", "marks", "water", "air"}) if (!std::strcmp(key, k)) return "1";   // drawn twice
    if (!std::strcmp(key, "render_scale")) return hz <= 72 ? "3" : hz <= 80 ? "2.5" : hz <= 90 ? "2" : "1.5";
    return nullptr;
}
inline constexpr const char* k_quality_keys[PSP_Q_COUNT] = {"battery", "low", "medium", "high", "ultra"};
inline int psp_quality_parse(const char* s) {
    for (int q = 0; q < PSP_Q_COUNT; ++q) if (s && !std::strcmp(s, k_quality_keys[q])) return q;
    return PSP_Q_AUTO;
}
/// The frame cap (fights and menus) until the player sets one: the display's refresh rate hz, as a multiple of 30 (144 Hz: 150, vertical sync does
/// the rest), at most 240. 60 where the rate is not known and with a processor of under four threads; 120 for graphics that share its memory.
inline int psp_default_fps(int hz, int threads, bool shared) {
    const int f = hz <= 0 ? 60 : (hz < 240 ? hz + 27 : 240) / 30 * 30, most = threads > 0 && threads < 4 ? 60 : shared ? 120 : 240;
    return f < 30 ? 30 : f < most ? f : most;
}
/// Settings > Graphics > Benchmark: what one preset did, average and slowest second in frames per second (fps 0: not measured).
struct PspBench { double fps = 0, low = 0; };
/// The highest preset that keeps 60 in its slowest second (57: a screen's 60 with a frame lost), or nearly the cap where that is lower; else Low.
inline int psp_bench_pick(const PspBench (&b)[PSP_Q_COUNT], int cap) {
    int best = PSP_Q_LOW;
    for (int q = PSP_Q_MEDIUM; q < PSP_Q_COUNT; ++q) if (b[q].fps > 0 && b[q].low >= (cap < 60 ? 0.95 * cap : 57)) best = q;
    return best;
}
/// The cap that goes with it: the next multiple of 30 above its average, between 30 and the most the screen shows (cap).
inline int psp_bench_fps(double fps, int cap) { const int f = (int(fps) + 27) / 30 * 30; return f < 30 ? 30 : f < cap ? f : cap; }
/// The frame cap while Battery Saver is on: the one set since then, else 30.
inline int psp_battery_fps(int saved) { return saved > 0 ? saved : 30; }

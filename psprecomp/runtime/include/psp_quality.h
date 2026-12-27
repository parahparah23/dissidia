#pragma once
// Quality presets (Settings > Graphics > Quality, saved as `quality`, env PSPRECOMP_QUALITY). A preset gives a value to every row below that the
// player has not set (settings.ini) and the environment does not set. docs/GRAPHICS.md "Quality presets".
#include <cstring>
#include <initializer_list>

enum PspQuality { PSP_Q_AUTO = -1, PSP_Q_BATTERY, PSP_Q_LOW, PSP_Q_MEDIUM, PSP_Q_HIGH, PSP_Q_ULTRA, PSP_Q_COUNT };
struct PspQualityRow { const char* key; const char* env; const char* value[PSP_Q_COUNT]; };   // settings.ini key, its variable, Battery Saver / Low / Medium / High / Ultra
/// Battery Saver also caps the frame rate (psp_battery_fps), which saves the most. Low is what a phone runs comfortably, Medium the Steam Deck. Looks that are a matter of taste (bloom, colours, sharpness, HDR) are in no preset.
inline constexpr PspQualityRow k_quality_rows[] = {
    {"render_scale", "PSPRECOMP_RENDER_SCALE", {"2", "2", "3", "4", "6"}},
    {"menu_render_scale", "PSPRECOMP_RENDER_SCALE", {"2", "2", "3", "4", "6"}},
    {"aniso", "PSPRECOMP_ANISO", {"1", "1", "4", "8", "16"}},
    {"post_aa", "PSPRECOMP_POST_AA", {"0", "0", "1", "2", "2"}},
    {"ssao", "PSPRECOMP_SSAO", {"0", "0", "1", "2", "3"}},
    {"contact_shadows", "PSPRECOMP_CONTACT_SHADOWS", {"0", "0", "1", "2", "3"}},
    {"ssr", "PSPRECOMP_SSR", {"0", "0", "0", "1", "3"}},
    {"rt_shadow_level", "PSPRECOMP_VK_RT", {"0", "0", "1", "2", "3"}},         // Automatic: the GPU's own level (psp_rt_level_for)
    {"rt_refl_level", "PSPRECOMP_VK_RT_REFL", {"0", "0", "1", "2", "3"}},      // the same
    {"relief", "PSPRECOMP_RELIEF", {"0", "1", "2", "3", "3"}},
    {"grass", "PSPRECOMP_GRASS", {"0", "1", "2", "3", "3"}},
    {"trees", "PSPRECOMP_TREES", {"0", "1", "2", "3", "3"}},
    {"crystals", "PSPRECOMP_CRYSTALS", {"0", "1", "2", "3", "3"}},
    {"marks", "PSPRECOMP_MARKS", {"0", "1", "2", "3", "3"}},
    {"water", "PSPRECOMP_WATER", {"0", "1", "2", "3", "3"}},
    {"air", "PSPRECOMP_AIR", {"0", "1", "2", "3", "3"}},
};
struct PspHardware { bool phone, discrete; double vram_gb; int threads; double ram_gb; bool deck = false; };   // 0 or less: unknown
/// Its chip by the driver's name (RADV on SteamOS), the only shared one that was measured (docs/GRAPHICS.md "Quality presets").
inline bool psp_is_deck(const char* gpu) { return std::strstr(gpu, "VANGOGH") != nullptr; }
/// What Automatic picks: the lowest of what the graphics chip, the processor and the memory can take. Ultra is only chosen by hand.
/// shortcut: threads stand for the processor's speed, a short speed test at the start if that puts someone in the wrong class.
inline int psp_quality_auto(const PspHardware& h) {
    if (h.phone || !h.discrete) return h.deck && !h.phone ? PSP_Q_MEDIUM : PSP_Q_LOW;
    const int gpu = h.vram_gb <= 0 ? PSP_Q_MEDIUM : h.vram_gb < 2.5 ? PSP_Q_LOW : h.vram_gb < 5.5 ? PSP_Q_MEDIUM : PSP_Q_HIGH;   // its memory as the measure of the card's class
    const int cpu = h.threads <= 0 ? PSP_Q_HIGH : h.threads < 4 ? PSP_Q_LOW : h.threads < 6 ? PSP_Q_MEDIUM : PSP_Q_HIGH;
    const int ram = h.ram_gb <= 0 ? PSP_Q_HIGH : h.ram_gb < 6 ? PSP_Q_LOW : h.ram_gb < 11 ? PSP_Q_MEDIUM : PSP_Q_HIGH;
    return gpu < cpu ? (gpu < ram ? gpu : ram) : (cpu < ram ? cpu : ram);
}
/// A headset, whatever the preset: null: the preset's value. Ray tracing and smooth edges know one eye only and stay off; `standalone` (the game runs on the headset itself) has no
/// time for the other effects of the finished picture either (shading in corners, reflections). With Automatic there (`automatic`): a sharper picture the lower the refresh rate hz is (0: not known yet; `warp`: Space Warp runs, the game draws half of it), so that a fight of six stays under
/// the time of one picture; Dynamic Resolution takes care of the rest.
inline const char* psp_quality_headset(const char* key, bool standalone, bool automatic, int hz, bool warp = false) {
    for (const char* k : {"rt_shadow_level", "rt_refl_level", "post_aa"}) if (!std::strcmp(key, k)) return "0";
    if (!standalone) return nullptr;
    for (const char* k : {"ssao", "contact_shadows", "ssr"}) if (!std::strcmp(key, k)) return "0";
    if (!automatic) return nullptr;
    if (!std::strcmp(key, "menu_render_scale")) return "3";
    if (warp && !std::strcmp(key, "render_scale")) return hz <= 90 ? "3" : "2";
    if (!std::strcmp(key, "render_scale")) return hz <= 72 ? "3" : hz <= 80 ? "2.5" : hz <= 90 ? "2" : "1.5";
    return nullptr;
}
inline constexpr const char* k_quality_keys[PSP_Q_COUNT] = {"battery", "low", "medium", "high", "ultra"};
inline int psp_quality_parse(const char* s) {
    for (int q = 0; q < PSP_Q_COUNT; ++q) if (s && !std::strcmp(s, k_quality_keys[q])) return q;
    return PSP_Q_AUTO;
}
/// The frame cap while Battery Saver is on: the one set since then, else 30.
inline int psp_battery_fps(int saved) { return saved > 0 ? saved : 30; }

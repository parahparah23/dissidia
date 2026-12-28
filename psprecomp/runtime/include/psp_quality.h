#pragma once
// Quality presets (Settings > Graphics > Quality, saved as `quality`, env PSPRECOMP_QUALITY). A preset gives a value to every row below that the
// player has not set (settings.ini) and the environment does not set. docs/GRAPHICS.md "Quality presets".
#include <cstring>
#include <cstdint>
#include <initializer_list>

enum PspQuality { PSP_Q_AUTO = -1, PSP_Q_BATTERY, PSP_Q_LOW, PSP_Q_MEDIUM, PSP_Q_HIGH, PSP_Q_ULTRA, PSP_Q_COUNT };
struct PspQualityRow { const char* key; const char* env; const char* value[PSP_Q_COUNT]; };   // settings.ini key, its variable, Battery Saver / Low / Medium / High / Ultra
/// Battery Saver also caps the frame rate (psp_battery_fps), which saves the most. Low is for weak or old shared graphics, Medium for the Steam Deck and phones like the RP6 (no ray tracing: it halves their frame rate), High for graphics cards. Looks that are a matter of taste (bloom, colours, sharpness, HDR) are in no preset.
inline constexpr PspQualityRow k_quality_rows[] = {
    {"render_scale", "PSPRECOMP_RENDER_SCALE", {"2", "2", "3", "4", "6"}},
    {"menu_render_scale", "PSPRECOMP_RENDER_SCALE", {"2", "2", "3", "4", "6"}},
    {"aniso", "PSPRECOMP_ANISO", {"1", "4", "4", "16", "16"}},
    {"post_aa", "PSPRECOMP_POST_AA", {"0", "0", "1", "2", "2"}},
    {"ssao", "PSPRECOMP_SSAO", {"0", "0", "1", "3", "3"}},
    {"contact_shadows", "PSPRECOMP_CONTACT_SHADOWS", {"0", "0", "1", "3", "3"}},
    {"ssr", "PSPRECOMP_SSR", {"0", "0", "0", "2", "3"}},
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
struct PspHardware { bool phone, discrete; double vram_gb; int threads; double ram_gb; bool ray_query = false; float scale_cap = 0; };   // 0 or less: unknown
/// What Automatic picks: the lowest of what the graphics chip, the processor and the memory can take. Ultra only after fights that had room for it (psp_quality_learn).
/// Graphics that share the processor's memory: Medium with ray query, which stands for a recent chip (Steam Deck, RP6 and a Ryzen's two-core
/// graphics hold 60 in the slowest second of a 3v3; docs/GRAPHICS.md "Quality presets"), else Low.
/// shortcut: threads stand for the processor's speed, a short speed test at the start if that puts someone in the wrong class.
inline int psp_quality_auto(const PspHardware& h) {
    const int gpu = h.phone || !h.discrete ? (h.ray_query ? PSP_Q_MEDIUM : PSP_Q_LOW) : h.vram_gb <= 0 ? PSP_Q_MEDIUM : h.vram_gb < 2.5 ? PSP_Q_LOW : h.vram_gb < 5.5 && !(h.scale_cap > 0 && h.scale_cap <= 3) ? PSP_Q_MEDIUM : PSP_Q_HIGH;   // its memory as the measure of the card's class; on a screen that needs 3x at most High costs a smaller card about 0.6 of what it does at 4x
    const int cpu = h.threads <= 0 ? PSP_Q_HIGH : h.threads < 4 ? PSP_Q_LOW : h.threads < 6 ? PSP_Q_MEDIUM : PSP_Q_HIGH;
    const int ram = h.ram_gb <= 0 ? PSP_Q_HIGH : h.ram_gb < 6 ? PSP_Q_LOW : h.ram_gb < 11 ? PSP_Q_MEDIUM : PSP_Q_HIGH;
    return gpu < cpu ? (gpu < ram ? gpu : ram) : (cpu < ram ? cpu : ram);
}
/// Automatic in split screen: every view is a picture of its own, so a step lower and at most Medium for two, Low for three or four, and no ray tracing
/// (RTX 4060 Laptop, four players: High 46 pictures/s, High without ray tracing 103, Medium 134, Low 143 of 144). Where it starts: split screen learns on its own from there.
inline int psp_quality_split(int q, int views) {
    if (views < 2 || q <= PSP_Q_LOW) return q;
    return views == 2 && q >= PSP_Q_HIGH ? PSP_Q_MEDIUM : PSP_Q_LOW;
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
    for (const char* k : {"aniso", "relief", "grass", "trees", "crystals", "marks", "water", "air"}) if (!std::strcmp(key, k)) return "1";   // drawn twice
    if (warp && !std::strcmp(key, "render_scale")) return hz <= 90 ? "3" : "2";
    if (!std::strcmp(key, "render_scale")) return hz <= 72 ? "3" : hz <= 80 ? "2.5" : hz <= 90 ? "2" : "1.5";
    return nullptr;
}
/// The most a preset asks for of the render scales on a display of w x h pixels: the first step with a picture (480x272 at 1x) at least that large. More
/// would only be shrunk again. 0: display not known, no limit. The player's own scale is not limited.
inline float psp_quality_scale_cap(int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    const float need = w / 480.f < h / 272.f ? w / 480.f : h / 272.f;
    for (const float s : {1.f, 1.5f, 2.f, 2.5f, 3.f}) if (s >= need) return s;   // whole steps above that (k_rs_steps)
    return float(int(need) + (float(int(need)) < need));
}
inline constexpr const char* k_quality_keys[PSP_Q_COUNT] = {"battery", "low", "medium", "high", "ultra"};
inline int psp_quality_parse(const char* s) {
    for (int q = 0; q < PSP_Q_COUNT; ++q) if (s && !std::strcmp(s, k_quality_keys[q])) return q;
    return PSP_Q_AUTO;
}
/// Automatic's ray tracing level: the GPU's own (0: no hardware for it, which no learned level changes) at the preset the hardware starts with, else the preset's; none in split screen (once per view).
inline int psp_quality_rt(int gpu, bool start, int views, int preset) { return views > 1 || gpu == 0 ? 0 : start ? gpu : preset; }
/// The frame cap (fights and menus) until the player sets one: the display's refresh rate hz, as a multiple of 30 (144 Hz: 150, vertical sync does
/// the rest), at most 240. 60 where the rate is not known and with a processor of under four threads; 120 for graphics that share its memory.
inline int psp_default_fps(int hz, int threads, bool shared) {
    const int f = hz <= 0 ? 60 : (hz < 240 ? hz + 27 : 240) / 30 * 30, most = threads > 0 && threads < 4 ? 60 : shared ? 120 : 240;
    return f < 30 ? 30 : f < most ? f : most;
}
/// Automatic learns from the player's own fights: after each one it may move by one preset, never during one (psp_settings.cpp auto_*).
struct PspFight { int secs = 0; double low = 0, gpu_ms = 0, sharp = 1; bool online = false; };   // measured seconds, frames per second in the slowest tenth of them, graphics time per picture, Dynamic Resolution's mean share of the full scale
struct PspLearn { int level = 0, limit = PSP_Q_COUNT, bad = 0, good = 0; };                       // the preset in use, the lowest one that was too much, fights in a row that were too slow / had room
/// What a picture costs the graphics chip against Low, as a guess for a preset not tried yet (docs/GRAPHICS.md "Quality presets", measured 27 Dec).
inline constexpr double k_quality_cost[PSP_Q_COUNT] = {1, 1, 1.5, 4, 6};
/// `fps`: what the fights should hold (the cap and the display's rate, whichever is lower). Down: under 60 (or fps) in the slowest tenth, or Dynamic Resolution had to blur
/// the picture, twice in a row, at once when it is far off. Online a slow opponent holds the game up too, so there the graphics chip must be busy. Up: the next preset would hold up to 120 with a third to
/// spare; one that was too much is tried again only after ten good fights.
/// Split screen (`split_start`: the preset it starts with, -1: one picture): the views cost the processor and the replay too, which gpu_ms does not show. So a raise over the start
/// has to hold what the preset under it held, or it is taken back after one fight and not tried again (RTX 4060 Laptop, four players: Low 141 pictures/s, Medium 54-126).
inline PspLearn psp_quality_learn(PspLearn l, const PspFight& f, int fps, int split_start = -1) {
    if (f.secs < 20 || fps <= 0) return l;
    const double floor = 0.95 * (fps < 60 ? fps : 60), goal = fps < 120 ? fps : 120, load = f.gpu_ms * goal / 1000;   // share of a picture's time at goal
    if (split_start >= 0 && l.level > split_start && (f.low < 0.9 * goal || f.sharp < 0.7)) { l.limit = l.level--; l.bad = l.good = 0; return l; }
    const bool slow = f.low < floor && (!f.online || load > 0.5), blurred = f.sharp < 0.7;
    if (slow || blurred) {
        l.good = 0;
        if (l.level <= PSP_Q_LOW || (++l.bad < 2 && f.low >= 0.7 * floor && f.sharp >= 0.5)) return l;
        l.limit = l.level--; l.bad = 0;
        return l;
    }
    l.bad = 0;
    if (l.level >= PSP_Q_ULTRA || f.gpu_ms <= 0 || f.sharp < 0.95 || f.low < 0.9 * goal || load * k_quality_cost[l.level + 1] / k_quality_cost[l.level] > 0.67) { l.good = 0; return l; }
    if (split_start >= 0 && l.level + 1 >= l.limit) { l.good = 0; return l; }
    if (++l.good < (l.level + 1 >= l.limit ? 10 : 2)) return l;
    ++l.level; l.good = 0;
    return l;
}
/// The number of views Automatic goes by. A cut between two rounds is not the end of the fight: one picture again 1.5 s after it was left. True: it changed.
struct PspSplitViews {
    int views = 0; int64_t left = 0;
    bool step(bool in_fight, int planned, int64_t now) {
        if (in_fight) left = 0; else if (!left) left = now;
        const int v = in_fight ? (planned > 1 ? planned : 0) : now - left < 1500 ? views : 0;
        if (v == views) return false;
        views = v; return true;
    }
};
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

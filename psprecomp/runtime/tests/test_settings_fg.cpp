// The Frame Generation row of the real settings menu (psp_settings.cpp, included here so the test can drive its rows),
// with the download and the GPU faked: no network, settings.ini in a temporary folder. Linked against psprecomp_core.
// DUMP_SETTINGS=/dir writes PPM frames of the row. Built a second time with TEST_NO_FG: a build without frame generation.
#ifdef TEST_NO_FG
#undef PSPRECOMP_HAVE_FG
#endif
#include "psp_fg.h"
#include "psp_fg_install.h"
#include "psp_fg_logic.h"
#include "../fg_helper/lossless_find.h"
#ifdef PSPRECOMP_HAVE_VKGL
#include "vk/vkgl.h"
// which renderer the run "uses", and whether Vulkan can be chosen: never asked of this machine (its probe can fail under load,
// and the Graphics API row then does nothing)
namespace testvk { inline bool can_foveate() { return false; } inline bool can_space_warp() { return false; } bool active(); bool available(std::string* why); using vkgl::DeviceInfo; bool device_info(DeviceInfo* out); }
#include "psp_gl_window.h"   // inline users of the real vkgl: before the rename
#define vkgl testvk
#endif
// The toast, the window and its display are faked too (no window here).
#include <SDL.h>
#include "psp_event_loop.h"
#include "psp_ge_draw.h"
SDL_Window* test_window();
int test_display_of(SDL_Window*);
int test_display_mode(int, SDL_DisplayMode*);
void test_toast(const char*, int, int = 10);
#define psp_get_sdl_window() test_window()
#define SDL_GetWindowDisplayIndex(w) test_display_of(w)
#define SDL_GetCurrentDisplayMode(i, m) test_display_mode(i, m)
#define ge_draw_toast_deferred(...) test_toast(__VA_ARGS__)
#include "../src/psp_settings.cpp"
#include "test_settings_fg_stubs.h"

// ---- fakes ------------------------------------------------------------------------------------------------------------------
static bool g_vulkan_running = false, g_gpu_ok = true, g_files = false;
static std::atomic<int> g_installs{0}, g_release{0};   // g_release: 1 = let the download finish, 2 = let it fail
static FgMode g_applied = FgMode::Off;
static int g_mode_calls = 0, g_target = 0, g_target_calls = 0, g_fps_now = 60, g_display = 0, g_mode_reads = 0;
static int g_hz[2] = {144, 75};
static bool g_has_window = false;
static std::string g_toast;
SDL_Window* test_window() { return g_has_window ? reinterpret_cast<SDL_Window*>(&g_display) : nullptr; }   // only compared with null
int test_display_of(SDL_Window*) { return g_display; }
int test_display_mode(int i, SDL_DisplayMode* m) { ++g_mode_reads; *m = {}; m->refresh_rate = g_hz[i]; return 0; }
void test_toast(const char* t, int, int) { g_toast = t; }
#ifdef PSPRECOMP_HAVE_VKGL
bool testvk::active() { return g_vulkan_running; }
bool testvk::available(std::string*) { return true; }
bool testvk::device_info(DeviceInfo*) { return false; }
#endif
void psp_fg_set_mode(FgMode m) { g_applied = m; ++g_mode_calls; }
FgMode psp_fg_mode() { return g_applied; }
FgStats psp_fg_stats() { return {}; }   // asked by the vblank wait (psp_hle_display.cpp)
bool psp_fg_counting() { return false; }
static Lossless g_lossless{"", "", false, "Lossless Scaling was not found"};   // what the next look finds
static std::atomic<int> g_looks{0};
static std::atomic<bool> g_slow_disk{false};
Lossless psp_find_lossless(const std::string&) {
    ++g_looks;
    while (g_slow_disk) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return g_lossless;
}
std::string psp_take_lossless(const std::string&, const std::string&) { return "not in this test"; }   // the picker is Android's
static FgEngine g_engine_told = FgEngine::Mako;
static bool g_other = false;
void psp_fg_set_engine(FgEngine e) { g_engine_told = e; }
static FgQuality g_quality_told = FgQuality::Balanced;
void psp_fg_set_quality(FgQuality q) { g_quality_told = q; }
FgEngine psp_fg_engine() { return g_engine_told; }
bool psp_fg_other_generator() { return g_other; }
static std::string g_refused;
static int g_found = 0;
std::string psp_fg_refusal() { return g_refused; }
static bool g_damaged_files = false;
static int g_retries = 0;
bool psp_fg_retry() { ++g_retries; const bool d = g_damaged_files; g_damaged_files = false; return d; }
void psp_fg_dll_found() { ++g_found; }
void psp_fg_set_target(int fps, bool) { g_target = fps; ++g_target_calls; }
void psp_fg_allow(bool, bool) {}
void psp_fg_in_fight(bool) {}
void psp_fg_new_fight() {}
int psp_fg_real_cap(int target) { return target; }
int psp_fg_goal(int target) { return target; }
bool psp_fg_present(GLuint) { return false; }
bool psp_fg_needs_lists() { return false; }
bool psp_fg_can_generate() { return false; }
void psp_fg_replay_gate(bool, double) {}
void psp_fg_poll() {}
void psp_fg_replayed(GLuint) {}
void psp_fg_interrupt() {}
void psp_fg_note_rollback() {}
void psp_fg_shutdown() {}
bool psp_fg_available(std::string* why) {
    if (!g_gpu_ok && why) *why = "The Vulkan driver cannot share images and timeline semaphores with another program.";
    return g_gpu_ok;
}
bool psp_fg_installed() { return g_files; }
bool psp_fg_install(std::atomic<int>* pct, std::string* err) {
    ++g_installs;
    *pct = 42;
    while (!g_release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool ok = g_release.exchange(0) == 1;
    if (ok) g_files = true; else *err = "model/ops.spv: offline";
    return ok;
}

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static psp_sddialog::SetRow row_of(const std::string& label) {
    for (const auto& r : make_set_rows()) if (r.label == label) return r;
    return {};
}
static const char* const kRow = "Frame Generation (MAKO FG)";
static psp_sddialog::SetRow fg() { return row_of(kRow); }
static std::string saved(const char* key) {
    std::ifstream f(settings_path());
    std::string line, v = "<none>";
    while (std::getline(f, line)) if (line.rfind(std::string(key) + "=", 0) == 0) v = line.substr(std::strlen(key) + 1);
    return v;
}
static bool select_row(const std::string& label) {
    const auto rows = make_set_rows();
    for (size_t i = 0; i < rows.size(); i++) if (rows[i].label == label) { g_sel = int(i); return true; }
    return false;
}
static void right() { if (select_row(kRow)) change(1); }
static void left() { if (select_row(kRow)) change(-1); }
static void press() { if (select_row(kRow)) confirm_row(); }
// Ticks until the worker is through (or, for a download held by g_release, until the row says so).
static void tick_until(bool (*done)(), int line = __builtin_LINE()) {
    for (int i = 0; i < 2000; i++) {
        psp_settings_tick();
        if (done()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    ++g_fail; std::printf("FAIL: timed out, called from line %d\n", line);
}
static void reset(bool vulkan, const std::string& ini = "") {
    std::ofstream(settings_path(), std::ios::trunc) << ini;
    read_file();
    g_vulkan_running = vulkan; g_gpu_ok = true; g_restart_pending = false;
    g_fg_ready = false;
    g_built_page = -1;
    build_rows();
}
static void next_start() { g_fg_started = false; g_fg_ready = false; }   // the once-per-run state, as a new process has it
static void ticks(int n = 3) { while (n--) psp_settings_tick(); }
static void dump(const char* name, const char* row = kRow) {
    const char* dir = std::getenv("DUMP_SETTINGS");
    if (!dir) return;
    {
        auto t = std::make_shared<psp_sddialog::SdTheme>();
        auto spr = [](uint32_t c) { auto im = std::make_shared<psp_sddialog::SdImage>(); im->w = im->h = 1; im->px = {c}; psp_sddialog::SdSprite sp; sp.img = im; sp.w = sp.h = 1; return sp; };
        auto font = [](const char* f) { std::ifstream in(f, std::ios::binary); return std::make_shared<const std::vector<uint8_t>>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); };
        t->background = spr(0xFFE8D8D0); t->row_selected = spr(0xFF90402C); t->tab = spr(0xFF603020);
        t->text = 0xFF54322F; t->text_dim = 0xFF8C6662; t->panel_text = 0xFF563636;
        t->font_regular = font("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"); t->font_bold = font("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
        t->font_scale = 0.86f;
        psp_sddialog::set_theme(t);
    }
    psp_sddialog::SetScene sc;
    sc.cats = {{"Display", 0}, {"Graphics", 1}};
    sc.crumbs = {"Display"};
    sc.rows = make_set_rows();
    select_row(row);
    sc.sel = g_sel;
    // the default 960 x 544, and a 16:10 screen (480 x 300 units, 1440 x 900 pixels, for 1280 x 800)
    for (const auto& [scale, dh, size] : {std::tuple{2, 272, ""}, std::tuple{3, 300, "_16x10"}}) {
        psp_sddialog::Canvas c(scale, dh);
        psp_sddialog::SettingsView view;
        view.set_open(true);
        for (int i = 0; i < 60; i++) view.render(c, sc, i * 16.0);   // 1 s: the description has not begun to scroll
        if (FILE* f = std::fopen((std::string(dir) + "/" + name + size + ".ppm").c_str(), "wb")) {
            std::fprintf(f, "P6\n%d %d\n255\n", c.w, c.h);
            for (uint32_t px : c.px) { const unsigned char rgb[3] = {(unsigned char)px, (unsigned char)(px >> 8), (unsigned char)(px >> 16)}; std::fwrite(rgb, 1, 3, f); }
            std::fclose(f);
        }
    }
}

// The description panel shows four lines (about 82 characters each in the usual font; 78 here).
static int help_lines(const std::string& help) {
    int lines = 0; size_t used = 0;
    std::istringstream in(help.substr(help.find('\n') + 1));
    for (std::string l; std::getline(in, l);) {
        ++lines; used = 0;
        std::istringstream words(l);
        for (std::string w; words >> w;) { if (used && used + 1 + w.size() > 78) { ++lines; used = 0; } used += (used ? 1 : 0) + w.size(); }
    }
    return lines;
}
// Every row of every page, with every option it can have: its description fits the panel. A long one says something about each option: "=Name: text" lines.
static void check_descriptions() {
    CHECK(option_text("T\nAll.\n=Off: no.\n=Low|High: yes.\nEnd.", "High") == "T\nAll.\nHigh: yes.\nEnd.");
    CHECK(option_text("T\nAll.\n=Off: no.\n=Low|High: yes.\nEnd.", "Medium") == "T\nAll.\nEnd.");
    CHECK(option_text("T\n=Sharp: a.\n=Sharp Bilinear: b.", "Sharp Bilinear") == "T\nSharp Bilinear: b.");
    CHECK(option_text("T\n=1: Arena: a.\n=Auto: b.", "1: Arena") == "T\n1: Arena: a." && option_text("T\n=Auto: b.", "Auto (5.1)") == "T\nAuto: b.");
    CHECK(option_text("T\nOne.\n=On: a.", "Only") == "T\nOne." && option_text("No options: here", "On") == "No options: here");
    const int page = g_sub;
    int seen = 0;
    for (g_sub = 0; g_sub <= PAGES; ++g_sub) {
        if (g_sub == PAGE_CREDITS || g_sub == PAGE_SAVES || g_sub == PAGE_PICKS) continue;   // licences are read in full; the others are filled by a game
        if (g_sub < PAGES) { g_built_page = -1; build_rows(); }
        else { g_rows.clear(); for (int r = 0; r < ROW_COUNT; ++r) if (!(r >= ROW_SUB_PICKS && r <= ROW_PICK_END)) g_rows.push_back(Row(r)); }   // also the rows of other devices (headset, phone)
        const auto rows = make_rows();
        for (size_t i = 0; i < rows.size() && i < g_rows.size(); ++i) {
            if (g_rows[i] == ROW_REP_FILES) continue;   // lists the files
            std::vector<std::string> values{rows[i].value};
            std::istringstream in(rows[i].help);
            for (std::string l; std::getline(in, l);) if (!l.empty() && l[0] == '=') { std::istringstream names(l.substr(1, l.find(": ") - 1)); for (std::string n; std::getline(names, n, '|');) values.push_back(n); }
            for (const std::string& v : values) {
                std::string h = option_text(rows[i].help, v), badge;
                polish_help(h, badge);
                ++seen;
                if (help_lines(h) > 4 || h.find("\n=") != std::string::npos) { ++g_fail; std::printf("FAIL: description of \"%s\" at \"%s\" takes %d lines:\n%s\n", rows[i].label.c_str(), v.c_str(), help_lines(h), h.c_str()); }
            }
        }
    }
    CHECK(seen > 200);
    g_sub = PAGE_GRAPHICS; g_built_page = -1; build_rows();
    if (std::getenv("DUMP_SETTINGS")) { const int was = g_quality; for (g_quality = PSP_Q_AUTO; g_quality < PSP_Q_COUNT; ++g_quality) dump(("quality_" + std::to_string(g_quality + 1)).c_str(), "Quality"); g_quality = was; }
    g_sub = page; g_built_page = -1; build_rows();
}

int main() {
    const auto dir = std::filesystem::temp_directory_path() / ("test_settings_fg-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    const std::string ini = (dir / "settings.ini").string();
    psp_plat::setenv_("PSPRECOMP_SETTINGS", ini.c_str());
    for (const char* k : {"HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"}) psp_plat::setenv_(k, dir.c_str());   // nothing of the user's
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");
    static const int rates[] = {30, 60, 120, 1000};
    psp_settings_set_frame_rate_hook({rates, 4, [] { return g_fps_now; }, [](int) {}});
    g_page = 0;   // Display
    g_res.push_back({});   // Window Size lists the window's sizes, and there is no window

#ifndef PSPRECOMP_HAVE_FG
    reset(true);
    CHECK(!row_of("Battle Frame Cap").label.empty());
    CHECK(fg().label.empty());   // not listed
    std::filesystem::remove_all(dir);
#else
    // directly under Frame Rate, off by default, with the brief's help and credit
    reset(true);
    const auto rows = make_set_rows();
    for (size_t i = 0; i + 1 < rows.size(); i++) if (rows[i].label == "Battle Frame Cap") CHECK(rows[i + 1].label == kRow);
    CHECK(fg().value == "Off" && !fg().disabled && !fg().can_dec && fg().can_inc);
    CHECK(fg().badge.empty());   // saved is the rule: only the exceptions get a chip
    CHECK(fg().help.find("never the HUD or menus") != std::string::npos);
    CHECK(fg().help.find("\nOff: only frames the game drew. The first time") != std::string::npos && fg().help.find("Fill") == std::string::npos);   // the chosen option only
    CHECK(row_of("Battle Frame Cap").help.find("Frame Generation can fill up to this number.") != std::string::npos);
    CHECK(fg().help.find("MAKO FG by Eugenio Segala, CC BY-NC 4.0, unchanged, for non-commercial use.") != std::string::npos);
    check_descriptions();
    psp_settings_tick();
    CHECK(g_installs == 0 && g_applied == FgMode::Off);
    CHECK(g_mode_calls == 0 && g_target_calls == 0);   // off: nothing is told
    psp_plat::setenv_("PSPRECOMP_FRAME_GEN", "4");   // the choice is not read again every tick
    ticks();
    CHECK(g_applied == FgMode::Off && g_mode_calls == 0);
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");
    dump("fg_off");

    // picking a mode without the files starts one download; nothing is applied until it ends
    right();
    CHECK(saved("frame_gen") == "fill");
    tick_until([] { return fg().value == "Downloading 42 %"; });
    CHECK(g_applied == FgMode::Off);
    CHECK(!g_restart_pending);
    dump("fg_downloading");
    right();   // another mode meanwhile: no second download
    CHECK(saved("frame_gen") == "2");
    CHECK(g_installs == 1);
    g_release = 1;
    tick_until([] { return g_applied == FgMode::X2; });   // the last one picked, without a restart
    const int mode_calls = g_mode_calls, target_calls = g_target_calls;
    ticks();
    CHECK(g_mode_calls == mode_calls && g_target_calls == target_calls);   // only changes are told
    CHECK(fg().value == "2x" && !g_restart_pending && g_installs == 1);

    // the saved values, in order; files there: no download
    right(); CHECK(saved("frame_gen") == "3" && fg().value == "3x");
    right(); CHECK(saved("frame_gen") == "4" && fg().value == "4x" && !fg().can_inc);
    press(); CHECK(saved("frame_gen") == "off" && fg().value == "Off");
    press(); CHECK(saved("frame_gen") == "fill" && fg().value == "Fill to 60 fps");
    left(); CHECK(saved("frame_gen") == "off");
    tick_until([] { return !g_fg_busy; });
    CHECK(g_applied == FgMode::Off && g_installs == 1);

    // Off and leaving the menu during the download: it ends quietly and Off stays
    g_files = false;
    reset(true);
    right();
    tick_until([] { return fg().value == "Downloading 42 %"; });
    left();
    CHECK(fg().value == "Off");
    g_built_page = -1; g_rows.clear();   // the menu is gone
    g_release = 1;
    tick_until([] { return !g_fg_busy; });
    CHECK(g_applied == FgMode::Off && saved("frame_gen") == "off");

    // a failure returns to Off with the reason, and the next pick tries again
    g_files = false;
    reset(true);
    right();
    g_release = 2;
    tick_until([] { return !g_fg_busy; });
    CHECK(saved("frame_gen") == "off" && g_applied == FgMode::Off);
    CHECK(fg().value == "Off" && !fg().disabled && fg().can_inc);
    CHECK(row_of("Result").value == "Not installed");
    CHECK(row_of("Result").help == "Frame Generation\nNot installed: model/ops.spv: offline. Choose a mode to try again.");
    const int before = g_installs;
    right();
    CHECK(row_of("Result").label.empty());
    g_release = 1;
    tick_until([] { return g_applied == FgMode::Fill; });
    CHECK(g_installs == before + 1);

#ifdef PSPRECOMP_HAVE_VKGL
    // on OpenGL a pick saves Vulkan too and the restart question comes; nothing is applied while this run is OpenGL
    g_files = true;
    reset(false);
    right();
    CHECK(saved("frame_gen") == "fill" && saved("renderer") == "vulkan");
    CHECK(restart_wanted() && fg().badge == "Next start" && fg().value == "Fill to 60 fps");
    tick_until([] { return !g_fg_busy; });
    ticks();
    g_fps_now = 1000;   // the longest value the row has
    dump("fg_next_start");
    g_fps_now = 60;
    CHECK(g_applied == FgMode::Off);
    // stepping back to Off in the same visit takes both back
    left();
    CHECK(saved("frame_gen") == "off" && saved("renderer") == "<none>" && !restart_wanted());
    reset(false, "renderer=gl\n");
    right(); right(); left(); left();
    CHECK(saved("renderer") == "gl" && !restart_wanted());
    tick_until([] { return !g_fg_busy; });
    // another change that needs the restart keeps it
    reset(false);
    g_restart_pending = true;
    right(); left();
    CHECK(restart_wanted());
    tick_until([] { return !g_fg_busy; });
    // and on Vulkan with OpenGL saved for the next start, the pick takes that back
    reset(true, "renderer=gl\n");
    right();
    CHECK(saved("renderer") == "vulkan" && !restart_wanted());
    tick_until([] { return !g_fg_busy; });
#endif

    // files found damaged while the game runs: the next pick checks and downloads them again
    g_files = true;
    reset(true);
    right();
    tick_until([] { return !g_fg_busy; });
    {
        const int installs = g_installs, retries = g_retries;
        g_files = false;
        g_damaged_files = true;
        right();
        CHECK(g_retries == retries + 1);
        tick_until([] { return g_installs > 0 && fg().value == "Downloading 42 %"; });
        CHECK(g_installs == installs + 1 && g_applied == FgMode::Off);
        g_release = 1;
        tick_until([] { return g_applied == FgMode::X2; });
    }

    // a GPU that cannot: greyed with the reason, the saved choice left alone
    reset(true, "frame_gen=3\n");
    g_gpu_ok = false;
    CHECK(fg().disabled && fg().value == "Off" && !fg().can_inc && !fg().can_dec);
    CHECK(fg().help.find("cannot share images and timeline semaphores") != std::string::npos);
    right(); press();
    CHECK(saved("frame_gen") == "3");
    ticks();
    CHECK(g_applied == FgMode::Off);
    next_start();
    ticks();
    CHECK(g_applied == FgMode::Off);   // nothing was checked, so nothing runs
    dump("fg_greyed");

    // unknown values are off; PSPRECOMP_FRAME_GEN counts when nothing is saved
    reset(true, "frame_gen=8\n");
    CHECK(fg().value == "Off");
    psp_plat::setenv_("PSPRECOMP_FRAME_GEN", "4");
    reset(true);
    CHECK(fg().value == "4x");
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");

    // the saved value becomes PSPRECOMP_FRAME_GEN at the next start
    reset(true, "frame_gen=3\n");
    psp_settings_load_early();
    CHECK(std::getenv("PSPRECOMP_FRAME_GEN") && std::string(std::getenv("PSPRECOMP_FRAME_GEN")) == "3");

#ifdef PSPRECOMP_HAVE_VKGL
    // ---- the engine row (LSFG) ----
    static const char* const kEngine = "Frame Generation Engine";
    static const char* const kLsfgRow = "Frame Generation (LSFG)";
    static const char* const kHelp = "LSFG: uses your own copy of Lossless Scaling (3.3 or newer, from Steam), run by LSFG4-VK (GPL-3.0). Nothing from it is copied or changed.";
    const auto looked = [] { tick_until([] { return !g_ls_busy; }); };
    const auto reopen = [&] { lossless_look(); looked(); };
    const auto engine_row = [] { return row_of("Frame Generation Engine"); };
    const auto pick_engine = [](int d) { if (select_row("Frame Generation Engine")) change(d); };
    g_files = false;
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");
    reset(true);
    reopen();
    CHECK(engine_row().label.empty());   // no Lossless Scaling: not listed
    CHECK(fg().help.find(kHelp) == std::string::npos);

    // a slow disk: the menu does not wait for the search
    g_lossless = {"/games/Lossless.dll", "3.3.0.0", true, ""};
    g_slow_disk = true;
    lossless_look();
    reset(true);
    CHECK(engine_row().label.empty());
    g_slow_disk = false;
    looked();
    CHECK(engine_row().value == "MAKO FG" && engine_row().help.find("Eugenio Segala") != std::string::npos && engine_row().help.find(kHelp) == std::string::npos);
    {
        const auto rows = make_set_rows();
        for (size_t i = 0; i + 1 < rows.size(); i++) if (rows[i].label == kRow) CHECK(rows[i + 1].label == kEngine);
    }

    dump("engine_mako", kEngine);

    // with frame generation off the start looks for nothing; on with LSFG it does
    const auto started = [&](const char* ini) {
        reset(true, ini);
        next_start();
        const int looks = g_looks;
        ticks();
        looked();
        tick_until([] { return !g_fg_busy; });   // MAKO FG's file check, when that was started
        return g_looks - looks;
    };
    CHECK(started("frame_gen=off\nframe_gen_engine=lsfg\n") == 0);
    g_files = true;
    CHECK(started("frame_gen=2\n") == 0);
    const int found = g_found;
    CHECK(started("frame_gen=2\nframe_gen_engine=lsfg\n") == 1);
    CHECK(g_found == found + 1);   // a usable dll: psp_fg may start LSFG again
    g_files = false;
    reset(true);

    // LSFG: the first row's label follows, nothing is downloaded, the helper is told
    const int installs_before = g_installs;
    pick_engine(1);
    looked();
    CHECK(saved("frame_gen_engine") == "lsfg");
    CHECK(engine_row().value == "LSFG (Lossless Scaling)");
    CHECK(fg().label.empty() && row_of(kLsfgRow).value == "Off");
    CHECK(engine_row().help.find(kHelp) != std::string::npos);
    CHECK(row_of(kLsfgRow).help.find("your own copy of Lossless Scaling") != std::string::npos && row_of(kLsfgRow).help.find("MAKO") == std::string::npos);
    if (select_row(kLsfgRow)) change(1);
    looked();
    tick_until([] { return g_applied == FgMode::Fill; });
    CHECK(g_engine_told == FgEngine::Lsfg && g_installs == installs_before && !restart_wanted());
    dump("engine_lsfg", kEngine);

    // a refused picture size: the Result row, and it goes with it
    g_refused = fg_refused_text(5120, 1440);
    ticks();
    CHECK(row_of("Result").value == "Size 5120x1440 not supported");
    CHECK(row_of("Result").help == "Frame Generation\nSize 5120x1440 not supported: frame generation cannot run at it. Use a smaller window or a lower Render Scale.");
    dump("refused_size", "Result");
    // a host that could not start: the Result row says what the toast says
    for (const auto& [f, name] : {std::pair{FgFail::Missing, "fail_missing"}, {FgFail::TooOld, "fail_too_old"}, {FgFail::NoStart, "fail_no_start"},
                                  {FgFail::Damaged, "fail_damaged"}, {FgFail::Stopped, "fail_stopped"},
                                  {FgFail::Removed, "fail_removed"}}) {
        g_refused = fg_fail_text("LSFG", f, "psprecomp-fg-lsfg");
        ticks();
        CHECK(row_of("Result").value == (f == FgFail::Stopped ? "LSFG stopped" : "LSFG could not start"));
        std::string want = g_refused;
        want[want.find('\n')] = ' ';
        CHECK(row_of("Result").help == "Frame Generation\n" + want);
        dump(name, "Result");
    }
    g_refused.clear();
    ticks();
    CHECK(row_of("Result").label.empty());

    // the dll is removed: still listed, the reason is shown, real frames, the choice is kept
    g_lossless = {"", "", false, "Lossless Scaling was not found"};
    reopen();
    ticks();
    CHECK(engine_row().value == "LSFG (Lossless Scaling)");
    CHECK(row_of("Result").value == "Lossless Scaling was not found");
    CHECK(row_of(kLsfgRow).help.find("Lossless Scaling was not found") != std::string::npos);
    CHECK(g_applied == FgMode::Off && saved("frame_gen") == "fill");
    dump("engine_missing_dll", "Result");
    // back to MAKO FG: its files are fetched now
    pick_engine(-1);
    CHECK(saved("frame_gen_engine") == "mako" && !fg().label.empty());
    CHECK(engine_row().label.empty());   // nothing to choose any more
    tick_until([] { return fg().value == "Downloading 42 %"; });
    g_release = 1;
    tick_until([] { return g_applied == FgMode::Fill; });
    CHECK(g_engine_told == FgEngine::Mako && g_installs == installs_before + 1);

    // Frame Gen Mode: under the frame generation rows, saved, told, exported; an unknown value is Balanced
    {
        static const char* const kMode = "Frame Gen Mode";
        const auto mode_row = [] { return row_of("Frame Gen Mode"); };
        psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN_QUALITY");
        reset(true, "frame_gen=2\n");
        CHECK(mode_row().value == "Balanced" && mode_row().can_dec && mode_row().can_inc && !mode_row().disabled);
        const auto rows = make_set_rows();
        for (size_t i = 0; i + 1 < rows.size(); i++) if (rows[i].label == kRow) CHECK(rows[i + 1].label == kMode);
        if (select_row(kMode)) change(1);
        ticks();
        CHECK(saved("frame_gen_quality") == "performance" && mode_row().value == "Performance" && !mode_row().can_inc);
        CHECK(g_quality_told == FgQuality::Performance && !restart_wanted());
        if (select_row(kMode)) confirm_row();   // cycles round
        CHECK(saved("frame_gen_quality") == "quality");
        if (select_row(kMode)) confirm_row();
        CHECK(saved("frame_gen_quality") == "balanced");
        if (select_row(kMode)) change(-1);
        ticks();
        CHECK(saved("frame_gen_quality") == "quality" && g_quality_told == FgQuality::Quality);
        reset(true, "frame_gen_quality=performance\n");
        psp_settings_load_early();
        CHECK(std::getenv("PSPRECOMP_FRAME_GEN_QUALITY") && std::string(std::getenv("PSPRECOMP_FRAME_GEN_QUALITY")) == "performance");
        reset(true);
        CHECK(mode_row().value == "Performance");   // the environment counts when nothing is saved
        psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN_QUALITY");
        reset(true, "frame_gen_quality=turbo\n");
        CHECK(mode_row().value == "Balanced");
        reset(true);
        ticks();
    }

    // the saved engine is exported, and the environment counts when nothing is saved
    reset(true, "frame_gen_engine=lsfg\n");
    psp_settings_load_early();
    CHECK(std::getenv("PSPRECOMP_FRAME_GEN_ENGINE") && std::string(std::getenv("PSPRECOMP_FRAME_GEN_ENGINE")) == "lsfg");
    reset(true);
    CHECK(engine_row().value == "LSFG (Lossless Scaling)");
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN_ENGINE");

    // frame generation on at the start: lsfg-vk must not load into the game; off again: our setting goes
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");
    psp_plat::unsetenv_("DISABLE_LSFGVK");
    reset(true, "frame_gen=2\n");
    psp_settings_load_early();
    CHECK(std::getenv("DISABLE_LSFGVK") != nullptr);
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");
    reset(true, "frame_gen=off\n");
    psp_settings_load_early();
    CHECK(std::getenv("DISABLE_LSFGVK") == nullptr);
    psp_plat::setenv_("DISABLE_LSFGVK", "1");   // the player's own stays
    reset(true);
    psp_settings_load_early();
    CHECK(std::getenv("DISABLE_LSFGVK") != nullptr);
    psp_plat::unsetenv_("DISABLE_LSFGVK");
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");

    // another generator's layer is in the game: the choice is saved, nothing runs, restart is asked
    g_files = true;
    reset(true);
    g_other = true;
    psp_plat::unsetenv_("DISABLE_LSFGVK");
    psp_plat::unsetenv_("DISABLE_MAKO");
    right();
    tick_until([] { return !g_fg_busy; });
    ticks();
    CHECK(saved("frame_gen") == "fill" && restart_wanted() && g_applied == FgMode::Off);
    CHECK(fg().value == "Fill to 60 fps" && fg().badge == "Next start");   // a short value: the chip says when
    left();
    CHECK(!restart_wanted());
    // the layer survived a start that disabled it: no more asking, the row says to turn it off
    reset(true, "frame_gen=fill\n");
    psp_settings_load_early();
    CHECK(std::getenv("DISABLE_LSFGVK") && std::getenv("DISABLE_MAKO"));
    left();
    right();
    tick_until([] { return !g_fg_busy; });
    ticks();
    CHECK(saved("frame_gen") == "fill" && !restart_wanted() && g_applied == FgMode::Off);
    CHECK(fg().value == "Fill to 60 fps");
    CHECK(fg().help.find("turn it off") != std::string::npos);
    CHECK(row_of("Result").value == "Other layer active: turn it off");
    dump("other_layer", "Result");
    reset(true, "frame_gen=off\n");
    psp_settings_load_early();
    CHECK(!std::getenv("DISABLE_LSFGVK") && !std::getenv("DISABLE_MAKO"));
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");
    g_other = false;
    // which libraries count as another generator
    CHECK(psp_fg_layer_library("liblsfg-vk-layer.so") && psp_fg_layer_library("libmako-render.so"));
    CHECK(!psp_fg_layer_library("libmako-render-scaling.so") && !psp_fg_layer_library("libvulkan.so.1") && !psp_fg_layer_library("lsfg.json"));
    // no dll: no more starts until the mode changes or a look finds one
    FgNoDll nd;
    CHECK(!nd.holds(FgMode::X2, 0));
    nd.set(FgMode::X2, 0);
    CHECK(nd.holds(FgMode::X2, 0) && !nd.holds(FgMode::X3, 0) && !nd.holds(FgMode::X2, 0));
    nd.set(FgMode::X2, 0);
    CHECK(!nd.holds(FgMode::X2, 1));

    // changing the Graphics API row after a pick on OpenGL drops the restart that pick asked for
    reset(false);
    right();
    tick_until([] { return !g_fg_busy; });
    CHECK(g_fg_restart);
    g_sub = PAGE_ADV_GFX; g_built_page = -1; build_rows();
    CHECK(select_row("Graphics API"));
    change(-1);
    CHECK(!g_fg_restart);
    g_sub = -1; g_built_page = -1; build_rows();
    // a download that fails on OpenGL takes the renderer switch back
    g_files = false;
    reset(false, "renderer=gl\n");
    next_start();
    g_fg_undo = false;
    right();
    CHECK(saved("renderer") == "vulkan" && restart_wanted());
    g_release = 2;
    tick_until([] { return !g_fg_busy; });
    CHECK(saved("frame_gen") == "off" && saved("renderer") == "gl" && !restart_wanted());
    g_files = true;
    reset(true, "frame_gen=3\n");

    // Reset to Default Settings turns it off, for this run and for the one "Restart now" starts
    g_files = true;
    next_start();
    tick_until([] { return g_applied == FgMode::X3; });
    reset_all_settings();
    build_rows();
    CHECK(fg().value == "Off");
    ticks();
    CHECK(g_applied == FgMode::Off);
    CHECK(!std::getenv("PSPRECOMP_FRAME_GEN"));

    // a mode from an earlier run whose files are missing: fetched once at the start, then applied
    g_files = false;
    reset(true, "frame_gen=2\n");
    next_start();
    int installs = g_installs;
    tick_until([] { return fg().value == "Downloading 42 %"; });
    CHECK(g_applied == FgMode::Off);
    g_release = 1;
    tick_until([] { return g_applied == FgMode::X2; });
    ticks();
    CHECK(g_installs == installs + 1);
    // offline: Off, a toast with the reason, and the next start does not try again
    g_files = false;
    reset(true, "frame_gen=2\n");
    next_start();
    g_toast.clear();
    g_release = 2;
    tick_until([] { return !g_fg_busy && saved("frame_gen") == "off"; });
    CHECK(g_toast == "Frame Generation: Not installed: model/ops.spv: offline. Choose a mode to try again.");
    CHECK(row_of("Result").value == "Not installed");
    CHECK(row_of("Result").help == "Frame Generation\nNot installed: model/ops.spv: offline. Choose a mode to try again.");
    next_start();
    installs = g_installs;
    ticks();
    CHECK(!g_fg_busy && g_installs == installs);
    // with the menu open the Result row is enough
    reset(true);
    g_toast.clear();
    right();
    g_open = true;
    g_release = 2;
    for (int i = 0; i < 2000 && saved("frame_gen") != "off"; i++) { frame_gen_tick(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    g_open = false;
    CHECK(saved("frame_gen") == "off" && g_toast.empty());

    // the target: the cap, or for Unlocked the refresh rate of the display the window is on
    g_files = true;
    g_has_window = true;
    reset(true, "frame_gen=2\n");
    next_start();
    tick_until([] { return g_applied == FgMode::X2; });
    CHECK(g_target == 60);
    g_fps_now = 1000;
    ticks();
    CHECK(g_target == 144);
    const int reads = g_mode_reads;
    g_hz[0] = 120;
    ticks();
    CHECK(g_mode_reads == reads && g_target == 144);   // not asked every tick
    right();   // another mode: asked again
    tick_until([] { return g_applied == FgMode::X3; });
    CHECK(g_target == 120);
    g_display = 1;
    ticks();
    CHECK(g_target == 75);
    // Fill shows its target, and follows the cap in the same visit
    g_display = 0; g_hz[0] = 144;
    psp_vsync_set(0);
    reset(true, "frame_gen=fill\n");
    next_start();
    tick_until([] { return g_applied == FgMode::Fill; });
    g_fps_now = 120; ticks();
    CHECK(fg().value == "Fill to 120 fps" && g_target == 120);
    CHECK(fg().help.find("Vertical sync:") == std::string::npos);
    dump("fg_fill_120");
    g_fps_now = 30;
    CHECK(fg().value == "Fill to 30 fps");
    g_fps_now = 1000; ticks();
    CHECK(fg().value == "Fill to 144 fps" && g_target == 144);
    dump("fg_fill_unlocked");
    psp_vsync_set(1);
    CHECK(fg().help.find("Vertical sync:") == std::string::npos);   // Unlocked is the refresh rate
    g_hz[0] = 75; g_fg_display = -1;
    g_fps_now = 120;
    CHECK(fg().value == "Fill to 120 fps" && fg().help.find(std::string(kRow) + "\nThe screen shows at most 75 fps. ") == 0);
    dump("fg_fill_vsync");
    g_has_window = false;
    g_fps_now = 1000;
    CHECK(fg().value == "Fill Missing Frames");   // no window to ask
    g_fps_now = 60;
#endif

    tick_until([] { return !g_ls_busy && !g_fg_busy; });   // no worker reads the fakes while they are destroyed
    std::filesystem::remove_all(dir);
#endif
    if (g_fail) { std::printf("test_settings_fg: %d FAILED\n", g_fail); return 1; }
    std::printf("test_settings_fg: all passed\n");
    return 0;
}

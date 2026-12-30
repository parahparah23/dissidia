// psp_settings.cpp — in-game settings menu. See include/psp_settings.h.
#include "psp_env_gen.h"
#include "psp_wait.h"
#include "psp_relief.h"
#include "psp_grass.h"
#include "psp_livefx.h"
#include "psp_rumble.h"
#include "psp_env_hot.h"
#include "psp_settings.h"
#include "psp_keeplogs.h"
#include "psp_touch.h"
#include "psp_padmap.h"
#include "psp_vr.h"
#include "psp_platform.h"
#include "psp_ge_vertex.h"
#include "psp_runtime.h"
#include "psp_event_loop.h"
#include "psp_ge_draw.h"
#include "psp_hdr_store.h"
#include "psp_post.h"
#include "psp_screenfx.h"
#include "psp_rt.h"
#include "psp_ge_texture.h"
#include "hle/psp_savedata_dialog.h"
#include "hle/psp_sd_buttons.h"
#include "hle/psp_hle_adhoc.h"
#include "hle/psp_upnp.h"
#include "hle/psp_adhoc_pro.h"
#include "hle/psp_audio_sink.h"
#include "psp_netplay.h"
#include "hle/psp_cloud_service.h"
#include "hle/psp_cloud_glue.h"
#include "hle/psp_qr.h"
#include "hle/psp_saves_page.h"
#include "hle/psp_conflict_view.h"
#include "psp_file_dialog.h"
#include "psp_dynres.h"
#include "psp_gpu_driver.h"
#include "psp_gl_window.h"
#include "psp_discord.h"
#include "psp_achievements.h"
#include "psp_spectate_cfg.h"
#include "psp_rank_notify.h"
#include "psp_report.h"
#include "psp_crashreport.h"
#include "psp_texpacks.h"
#include "psp_fg.h"
#include "psp_fg_logic.h"
#include "psp_perfline.h"
#include "psp_fg_install.h"
#include "../fg_helper/lossless_find.h"
#include "psp_file_dialog.h"
#include "psp_dynres.h"
#include "psp_android.h"
#include "psp_game_module.h"
#include "psp_quality.h"
#include "psp_render_queue.h"
#include "psp_replay.h"
#include "psp_frame_hint.h"

#include <SDL.h>
#if defined(PSPRECOMP_HAVE_VKGL)
#include "vk/vkgl.h"
#endif
#include <algorithm>
#include <atomic>
#include <set>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#if !defined(_WIN32)
#include <unistd.h>
extern char** environ;   // (macOS has no declaration)
#endif
#include <map>
#include <memory>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// ---- saved settings --------------------------------------------------------
std::string settings_path() {
    const char* p = std::getenv("PSPRECOMP_SETTINGS");
    return (p && p[0]) ? p : "settings.ini";
}
std::string mods_dir_path() {
    if (const char* m = ENV_HOT("PSPRECOMP_MODS")) if (m[0]) return m;
    const std::string sp = settings_path();
    const size_t sl = sp.find_last_of("/\\");
    return (sl == std::string::npos ? std::string(".") : sp.substr(0, sl)) + "/mods";
}
std::map<std::string, std::string> g_saved;   // what settings.ini holds (keys the user changed in the menu)
int g_fg_choice = -1;                         // frame_gen_choice()'s answer; -1: look again
int g_fg_engine_choice = -1;                  // the same for frame_gen_engine_choice()
int g_fg_quality_choice = -1;                 // the same for frame_gen_quality()

void read_file() {
    g_saved.clear();
    g_fg_choice = g_fg_engine_choice = g_fg_quality_choice = -1;
    std::ifstream f(settings_path());
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back();
        while (!v.empty() && v.front() == ' ') v.erase(v.begin());
        g_saved[k] = v;
    }
}
void write_file(const char* key, const std::string& value);
std::string g_hdr_disp;         // the display the HDR settings belong to now (hdr_display_tick); empty = unknown, one set for all
std::string g_hdr_disp_name;    // the same, to show
const char* const k_hdr_env[4] = {"PSPRECOMP_HDR_PAPER", "PSPRECOMP_HDR_PEAK", "PSPRECOMP_HDR_BOOST", "PSPRECOMP_HDR_GAMUT"};   // as k_hdr_keys
std::string g_hdr_launch[4];    // the launch options' values, for displays without saved ones
void hdr_help(std::string& help) {   // "Saved." at the end of a row's text: say for which display
    if (!g_hdr_disp.empty() && help.size() > 6 && help.compare(help.size() - 6, 6, "Saved.") == 0) help.replace(help.size() - 6, 6, "Saved for this display (" + g_hdr_disp_name + ").");
}
std::string hdr_key(const char* key) { return g_hdr_disp.empty() ? key : std::string(key) + "@" + g_hdr_disp; }
bool keep_logs_on() { auto it = g_saved.find("keep_logs"); return it != g_saved.end() && it->second == "1"; }   // Debug > Keep All Logs
int chord_level() { const int ms = psp_ctrl_chord_ms(); return ms <= 0 ? 0 : ms <= 90 ? 1 : 2; }   // Controls > Button Chord Window: Off / Short (70 ms) / Medium (110 ms)
void save(const char* key, const std::string& value) {
    g_saved[key] = value;
    write_file(key, value);
}
void set_vr_view(int v) { v = std::clamp(v, 1, 3); psp_vr::set_view(psp_vr::Mode(v)); save("vr_view", std::to_string(v)); }
void set_vr_rate(int hz) { if (hz > 0) { psp_vr::set_rate(hz); save("vr_rate", std::to_string(hz)); } }
constexpr psp_vr::Comfort k_vr_comfort[3] = {psp_vr::Comfort::Full, psp_vr::Comfort::Edges, psp_vr::Comfort::Off};
int vr_comfort_step() { return int(std::find(k_vr_comfort, k_vr_comfort + 2, psp_vr::comfort()) - k_vr_comfort); }
void set_vr_comfort(int step) { if (step < 0 || step > 2) return; psp_vr::set_comfort(k_vr_comfort[step]); save("vr_comfort", std::to_string(int(k_vr_comfort[step]))); }
void set_vr_window(int w, int h) { psp_vr::set_window_size(w, h); save("vr_window_width", std::to_string(psp_vr::window_width())); save("vr_window_height", std::to_string(psp_vr::window_height())); }
void set_vr_hud_around(bool on) { psp_vr::set_hud_around(on); save("vr_hud_around", on ? "1" : "0"); }
void set_vr_foveation(int v) { psp_vr::set_foveation(v); save("vr_foveation", std::to_string(psp_vr::foveation())); }
void set_vr_space_warp(bool on) { psp_vr::set_space_warp(on); save("vr_space_warp", on ? "1" : "0"); }
void set_vr_own_directions(bool on) { psp_vr::set_own_directions(on); save("vr_own_directions", on ? "1" : "0"); }
void set_vr_menus_3d(bool on) { psp_vr::set_menus_3d(on); save("vr_menus_3d", on ? "1" : "0"); }
void unsave(const char* key) { g_saved.erase(key); }   // dropped at the next save()
void write_file(const char* key, const std::string& value) {
    g_fg_choice = g_fg_engine_choice = g_fg_quality_choice = -1;
    const std::string path = settings_path();
    std::ofstream f(path, std::ios::trunc);
    if (!f) {   // e.g. a file that `adb push` made read-only for the app (owner shell, mode 644): replace it with one the app owns
        f.clear();
        if (std::remove(path.c_str()) == 0) f.open(path, std::ios::trunc);
    }
    if (!f) { std::fprintf(stderr, "[SETTINGS] cannot write %s\n", path.c_str()); return; }
    f << "# Written by the in-game settings menu. Delete a line (or the file) to go back to the launch options.\n";
    for (const auto& kv : g_saved) f << kv.first << '=' << kv.second << '\n';
    std::fprintf(stderr, "[SETTINGS] saved %s=%s to %s\n", key, value.c_str(), path.c_str());
}

// ---- state -----------------------------------------------------------------
std::atomic<bool> g_open{false};
std::atomic<int> g_parked{0};          // guest threads waiting in psp_settings_guest_wait
bool g_enabled = true;
bool g_wait_release = false;           // after closing: game input stays blocked until all released
bool g_confirm_cross = true;
PspFrameRateHook g_fps{nullptr, 0, nullptr, nullptr};
PspVoiceHook g_voice{nullptr};
std::vector<PspDebugToggle> g_dbg_toggles;   // game-supplied Debug page rows
std::vector<PspCheat> g_cheats;              // game-supplied System > Cheats rows
std::vector<PspCredit> g_credits;            // game-supplied System > Credits rows
int g_cheat_armed = -1;   // the cheat the open question (g_dlg_kind 8) is about
std::string g_cheat_note; int g_cheat_note_row = -1;     // the last result, shown as the row's value
PspTexPackHook g_texpack{nullptr};
PspModPicks g_picks{};                  // Mods > the game module's own page of things in groups (psp_settings_set_mod_picks)
std::vector<std::string> g_pick_groups; std::vector<PspModPick> g_pick_items; int g_pick_group = 0, g_pick_del = 0; bool g_pick_del_armed = false, g_pick_clean_armed = false; std::string g_pick_note;
std::vector<PspModOption> g_mod_opts;   // Mods page: a game module's on/off options (psp_settings_add_mod_option)
std::vector<PspModInstaller> g_installers;   // Mods page: one Install row each (an ISO patch, a DLC folder, a DLC zip ...)
// Installers with the same group share one row: its value picks the member (left / right), Confirm runs it. g_inst_choice[i] (on the group's first member) = the member shown.
std::vector<int> g_inst_choice;
bool inst_same_group(size_t a, size_t b) { return g_installers[a].group && g_installers[b].group && !std::strcmp(g_installers[a].group, g_installers[b].group); }
bool inst_row_shown(size_t i) { if (!g_installers[i].group) return true; for (size_t k = 0; k < i; k++) if (inst_same_group(k, i)) return false; return true; }   // only a group's first member has a row
int inst_member(size_t rep) {   // the installer a row runs (the row's own, or the chosen member of its group)
    if (!g_installers[rep].group) return int(rep);
    if (g_inst_choice.size() != g_installers.size()) g_inst_choice.assign(g_installers.size(), -1);
    const int c = g_inst_choice[rep];
    return c >= 0 && c < int(g_installers.size()) && inst_same_group(rep, size_t(c)) ? c : int(rep);
}
void inst_cycle(size_t rep, int d) {
    std::vector<int> m; for (size_t k = 0; k < g_installers.size(); k++) if (inst_same_group(rep, k)) m.push_back(int(k));
    if (m.size() < 2) return;
    size_t at = 0; const int cur = inst_member(rep); for (size_t k = 0; k < m.size(); k++) if (m[k] == cur) at = k;
    g_inst_choice[rep] = m[(at + m.size() + size_t(d > 0 ? 1 : m.size() - 1)) % m.size()];
}
int g_install_cur = 0;                       // the installer whose picker is open / that is working
std::vector<unsigned> g_inst_rev;
std::vector<char> g_inst_busy;
int g_uninstall_pick = 0;               // which installed mod folder the Uninstall row names
std::vector<PspTexPack> g_texpacks;     // the installed texture packs (texpacks_refresh)
int g_texdel_pick = 0;                  // which pack the Delete a Texture Pack row names
bool g_texdel_armed = false;            // the next Confirm deletes it
std::string g_texpack_note;             // what the last delete did
bool g_tpi_picking = false;             // Install a Texture Pack: the file picker is open
bool g_ls_picking = false;              // Lossless.dll (Android): the file picker is open
std::atomic<bool> g_tpi_busy{false};    // an archive is being unpacked (worker thread)
std::atomic<bool> g_tpi_finished{false};// the worker is done: the main thread refreshes the rows
std::atomic<int> g_tpi_pct{0};
std::mutex g_tpi_mu;                    // guards g_tpi_text (written by the worker)
std::string g_tpi_text;                 // "Installing <name>" / the result
bool g_uninstall_armed = false;         // the next Confirm deletes it          // .label == nullptr: the game installs nothing from files
bool g_install_picking = false;         // the file picker for it is open
unsigned g_install_rev = 0;
bool g_install_busy = false;
std::string g_install_text;
std::string (*g_mods_info)() = nullptr;   // psp_settings_set_mods_info

bool can_foveate() {
#if defined(PSPRECOMP_HAVE_VKGL)
    return vkgl::can_foveate();
#else
    return false;
#endif
}
bool can_space_warp() {
#if defined(PSPRECOMP_HAVE_VKGL)
    return vkgl::can_space_warp();
#else
    return false;
#endif
}
// Graphics API (OpenGL / Vulkan). Chosen at start-up (the window is created for one or the other), so a change applies at the next start.
bool renderer_vulkan_at_start() {
#if defined(PSPRECOMP_HAVE_VKGL)
    return vkgl::active();
#else
    return false;
#endif
}
// Whether Vulkan can be chosen at all; *why says why not (shown in the row's description).
bool renderer_vulkan_available(std::string* why) {
#if defined(PSPRECOMP_HAVE_VKGL)
    return vkgl::available(why);
#else
    if (why) *why = "This build of the game was made without the Vulkan backend (the Vulkan headers or glslang were missing when it was compiled).";
    return false;
#endif
}
// ASTC texture pack files as GPU blocks (psp_ge_texture.cpp astc_gpu, issue #145): read at the first replacement, so a change applies at
// the next start. On unless astc_gpu=0 is saved (or PSPRECOMP_TEXPACK_ASTC_GPU=0 is set).
bool astc_gpu_at_start() { const char* e = ENV_HOT("PSPRECOMP_TEXPACK_ASTC_GPU"); return !(e && e[0] == '0'); }
bool astc_gpu_choice() { auto it = g_saved.find("astc_gpu"); return it != g_saved.end() ? it->second != "0" : astc_gpu_at_start(); }
bool renderer_vulkan_choice() {
    if (!renderer_vulkan_available(nullptr)) return false;
    auto it = g_saved.find("renderer");
    return it != g_saved.end() ? it->second == "vulkan" : renderer_vulkan_at_start();
}

// Custom GPU drivers (psp_gpu_driver.h): the driver in use, a live list to download more from, and delete. Applied at the next start.
std::string gpu_choice() {
    auto it = g_saved.find("gpu_driver");
    return it != g_saved.end() ? it->second : psp_gpu::selected();
}
int g_gpu_get_idx = 0;                 // the entry of the downloadable list shown by the Download row
bool g_gpu_picking = false;            // Add From File: the file picker is open
unsigned g_gpu_rev = 0;
bool g_gpu_list_asked = false;
// The choices of the GPU Driver row: the system driver, each installed one, and the saved one when it is no longer installed.
std::vector<psp_gpu::Installed> g_gpu_inst;
std::vector<std::string> gpu_ids(const std::string& cur) {
    g_gpu_inst = psp_gpu::installed();
    std::vector<std::string> ids{""};
    for (auto& in : g_gpu_inst) ids.push_back(in.id);
    if (!cur.empty() && std::find(ids.begin(), ids.end(), cur) == ids.end()) ids.push_back(cur);
    return ids;
}
std::string gpu_trim(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n - 1) + "~"; }
void gpu_choose(const std::string& id) {
    save("gpu_driver", id);
    psp_gpu::clear_crash(id);          // picking a driver again retries one that crashed
}
bool renderer_row_wanted() { return true; }   // always listed; greyed out with a reason when Vulkan is unavailable
bool voice_jp_choice();
bool voice_at_start();
bool updates_choice();
bool texpack_choice();
bool texpack_at_start();
int texpack_index();
const std::string& texpack_start_id();
std::vector<size_t> texpack_deletable();
void apply_texpack_index(int i);
void texpack_delete_confirm();
int rollback_setting();   // 0 off, 1 1-on-1 and Group Battle (default), 2 every mode
void texpacks_refresh();
std::string texpack_mods();
void texpack_install_choose();
bool texpack_download_wanted();
void texpack_download_start();
void texpack_install_tick();
void frame_gen_dll_choose();
void gpu_file_choose();
void gpu_file_tick();
void frame_gen_dll_tick();
void frame_gen_pick(int i);
void frame_gen_engine_pick(int i);
FgQuality frame_gen_quality();
void frame_gen_quality_pick(int i);
void lossless_look();
bool lsfg_chosen();
std::string frame_gen_result();
bool frame_gen_restart_helps();
int frame_gen_target();
int frame_gen_hz();
constexpr const char* kLsfgHelp = "LSFG uses your own copy of Lossless Scaling (3.3 or newer, from Steam), run by LSFG4-VK (GPL-3.0). Nothing from it is copied or changed.";
constexpr const char* k_fg_keys[] = {"off", "fill", "2", "3", "4"};   // saved as frame_gen / PSPRECOMP_FRAME_GEN, in FgMode order
std::atomic<bool> g_fg_busy{false};         // the worker checks or downloads the files; cleared on the main thread
std::atomic<bool> g_fg_downloading{false};
std::atomic<bool> g_fg_done{false};
std::atomic<int> g_fg_pct{0};
// The workers are detached and may still write when the game quits: what they write is never destroyed.
std::string& g_fg_failure = *new std::string;   // the worker's answer, read once g_fg_done is set ("" = the files are there)
std::string g_fg_status;                    // shown under the row after a failed download
bool g_fg_ready = false;                    // this run has checked the files
bool g_fg_started = false;                  // the once-per-run fetch of a mode picked in an earlier run
bool g_fg_restart = false;                  // a pick on OpenGL waits for the restart
bool g_fg_undo = false;                     // a pick in this visit of the menu changed the saved renderer ...
std::string g_fg_renderer_before;           // ... from this ("" = none saved)
FgMode g_fg_mode_told = FgMode::Off;        // what psp_fg was told last
FgEngine g_fg_engine_told = FgEngine::Mako;
FgQuality g_fg_quality_told = FgQuality::Balanced;
std::string g_fg_result_shown;              // frame_gen_result() as the rows were built
Lossless g_ls;                              // the last look for Lossless.dll
Lossless& g_ls_new = *new Lossless;         // the worker's (read once g_ls_done is set)
bool g_ls_known = false;                    // g_ls holds a look
std::atomic<bool> g_ls_busy{false}, g_ls_done{false};
int g_fg_target_told = 0;
bool g_fg_unlocked_told = false;
int g_fg_display = -1, g_fg_hz = 0;         // the window's display and its refresh rate (Unlocked)
int frame_gen_choice() {   // asked every tick: looked up again only after settings.ini was read or written
    if (g_fg_choice >= 0) return g_fg_choice;
    auto it = g_saved.find("frame_gen");
    const char* e = it != g_saved.end() ? it->second.c_str() : std::getenv("PSPRECOMP_FRAME_GEN");
    g_fg_choice = 0;
    for (int i = 1; e && i < 5; i++) if (!std::strcmp(e, k_fg_keys[i])) g_fg_choice = i;
    return g_fg_choice;
}

// FSR 1 sharpening levels as RCAS attenuation in hundredths of a stop (level 0 = RCAS off; 4 = AMD's 0.2 default region)
constexpr int k_fsr_levels[5] = {-1, 150, 100, 50, 20};
int wide_hud_pos() { const int m = ge_draw_wide_hud_mode(); return m == 0 ? 0 : m == 2 ? 1 : 2; }   // Spread HUD in menu order: Off, HP Bars Centred, On
int fsr_level() {   // the level nearest to the current setting
    const int s = psp_post_fsr_sharpness();
    if (s < 0) return 0;
    int best = 1;
    for (int i = 1; i < 5; ++i) if (std::abs(k_fsr_levels[i] - s) < std::abs(k_fsr_levels[best] - s)) best = i;
    return best;
}
enum Row : int { ROW_QUALITY, ROW_BENCH, ROW_DISPLAY, ROW_RES, ROW_SCALE, ROW_SCALE_MENU, ROW_HUD_SCALE, ROW_DYNRES, ROW_FPS, ROW_FPS_MENUS, ROW_FPSCOUNT, ROW_VSYNC, ROW_WIDE, ROW_WIDE_HUD, ROW_WIDE_HUD_AMT, ROW_TALL, ROW_FOV, ROW_LOCK_RING, ROW_SOFT, ROW_BLOOM, ROW_RENDERER, ROW_AA, ROW_SHARP, ROW_BRIGHT, ROW_CONTRAST, ROW_SAT, ROW_HDR, ROW_HDR_BOOST, ROW_HDR_GAMUT, ROW_HDR_PEAK, ROW_HDR_PAPER, ROW_SSAO, ROW_CONTACT, ROW_RELIEF, ROW_GRASS, ROW_TREES, ROW_CRYSTALS, ROW_MARKS, ROW_WATER, ROW_AIR, ROW_RT, ROW_RT_SOFT, ROW_RT_CHAR, ROW_RT_REFL, ROW_RT_REFL_FX, ROW_SSR, ROW_ANISO, ROW_UPSCALE, ROW_FSR_SHARP, ROW_VOLUME, ROW_SPEAKERS, ROW_REVERB, ROW_MUTE_BG, ROW_VOICE, ROW_TEXPACK, ROW_TOUCH, ROW_TOUCH_DPAD, ROW_TOUCH_EDIT, ROW_PROMPTS, ROW_LR_BUTTONS, ROW_CHORD, ROW_VIBRATION, ROW_MOUSE_CAM, ROW_P1_PAD, ROW_TEST_CTRL, ROW_KEYS_INFO, ROW_UPDATES, ROW_RESET_DEFAULTS, ROW_QUIT,
           ROW_NET_MODE, ROW_NET_SERVER, ROW_NET_ROOM, ROW_NET_PEERS, ROW_NET_DELAY, ROW_NET_ROLLBACK, ROW_NET_STATUS, ROW_NET_UPNP, ROW_NET_UPNP_STATUS, ROW_NET_PING, ROW_NET_AUTOSYNC, ROW_DISCORD, ROW_DISCORD_STATUS, ROW_ACH_ON, ROW_ACH_USER, ROW_ACH_PASS, ROW_ACH_LOGOUT, ROW_ACH_STATUS, ROW_SPEC_ON, ROW_SPEC_NAME, ROW_SPEC_RANK, ROW_SPEC_BG, ROW_SPEC_SERVER, ROW_SPEC_RECOVERY, ROW_SPEC_RESTORE, ROW_SPEC_WEB, ROW_SPEC_DISCORD_LINK, ROW_SPEC_DELETE,   // Network page
           ROW_PRO_SERVER, ROW_PRO_ADDR, ROW_PRO_BUILTIN, ROW_PRO_STATUS, ROW_PRO_OFFSET, ROW_PRO_MINTO, ROW_PRO_FORCED, ROW_PRO_ORI, ROW_PRO_NICK, ROW_PRO_MAC, ROW_PRO_CHAN, ROW_PRO_RELAY, ROW_PRO_EXT,   // Network page, "PPSSPP compatible" section
           ROW_CLOUD_PROVIDER, ROW_CLOUD_FOLDER, ROW_CLOUD_URL, ROW_CLOUD_USER, ROW_CLOUD_PASS, ROW_CLOUD_GOOGLE,
           ROW_CLOUD_AUTO, ROW_CLOUD_REPLAYS, ROW_CLOUD_NOW, ROW_CLOUD_STATUS,   // Cloud page
           ROW_REPORT, ROW_REP_TITLE, ROW_REP_DESC, ROW_REP_DUMP, ROW_REP_CONTACT, ROW_REP_CRASHASK, ROW_REP_FILES, ROW_REP_SEND, ROW_REP_STATUS,   // Debug > Report an issue
           ROW_PERF, ROW_KEEPLOGS, ROW_FX, ROW_SYNC, ROW_RING, ROW_GLOWSOFT, ROW_GLOWPASS, ROW_FXL_INT, ROW_FXL_RAD,   // Debug page
           ROW_DBG_CHORD, ROW_RESET_ALL, ROW_GRP0, ROW_GRP_END = ROW_GRP0 + 15,   // Debug page: chord window in ms, Reset All, one submenu row per game toggle group
           ROW_DBG0, ROW_DBG_END = ROW_DBG0 + 255,   // Debug page rows a game module adds (psp_settings_add_debug_toggle)
           ROW_GPU, ROW_GPU_GET, ROW_GPU_FILE, ROW_GPU_CMP, ROW_GPU_DEL,   // custom GPU drivers (Android): Drivers page
           ROW_SUB_HDR, ROW_SUB_RT,             // rows that open a sub-menu
           ROW_SUB_MODINST, ROW_SUB_ADV_NET, ROW_SUB_ADV_CTRL, ROW_SUB_ADV_GFX, ROW_SUB_ADV_FX,   // Mods > Install / Remove Mods, and the Advanced sub-menus of Network, Controls, Graphics and Effects
           ROW_SUB_ENV0, ROW_SUB_ENV_END = ROW_SUB_ENV0 + 15,   // Debug page: one row per developer-options category (psp_env_options.inc)
           ROW_ENV0, ROW_ENV_END = ROW_ENV0 + 63,               // a developer-options category page: one row per environment variable
           ROW_MODS_NONE, ROW_MODOPT0, ROW_MODOPT_END = ROW_MODOPT0 + 7,   // ROW_MODOPT: a game module's Mods page options (psp_settings_add_mod_option)
           ROW_MOD_INSTALL, ROW_MOD_INSTALL_END = ROW_MOD_INSTALL + 5, ROW_MOD_INSTALL_STATUS,   // Mods page: install a mod from a file / folder (a game module's PspModInstaller, up to 6), and how it went
           ROW_MOD_UNINSTALL,                                       // Mods page: delete an installed mod folder (pick, then confirm twice)
           ROW_MODS_FP,                                             // Mods page: the game module's fingerprint of the game data (psp_settings_set_mods_info)
           ROW_TEXPACK_DEL,                                         // Graphics page: delete an installed texture pack (pick, then confirm twice)
           ROW_TEXPACK_INSTALL, ROW_TEXPACK_INSTALL_STATUS,         // Graphics page: install a pack archive with the file picker, and how it went
           ROW_TEXPACK_DOWNLOAD,                                    // Graphics page: download the game's own pack (PspTexPackHook::download)
           ROW_VR_ON, ROW_VR_COMFORT, ROW_VR_VIEW, ROW_VR_DIRS, ROW_VR_RATE, ROW_VR_FOVEA, ROW_VR_WARP, ROW_VR_MENUS, ROW_VR_HUD_SIZE, ROW_VR_HUD_DIST, ROW_VR_HUD_AROUND, ROW_VR_WIN_W, ROW_VR_WIN_H,                                             // Display > VR: the headset's view (psp_vr.h)
           ROW_ASTC_GPU,                                            // Graphics > Advanced: ASTC pack files as GPU blocks
           ROW_FRAME_GEN, ROW_FRAME_GEN_ENGINE, ROW_FRAME_GEN_DLL, ROW_FRAME_GEN_QUALITY, ROW_FRAME_GEN_STATUS,  // Display page: frame generation, and why its download failed
           ROW_CLOUD_CONFLICTS,                 // Cloud page: saves waiting for a choice (opens Saves)
           ROW_EXT0, ROW_EXT_END = ROW_EXT0 + 219,   // Saves page: the rows psp_saves::Page builds (headers included)
           ROW_KEYMAP0, ROW_KEYMAP_END = ROW_KEYMAP0 + 31,   // Keyboard Controls sub-menu: one row per action (ROW_KEYMAP0 + index in padmap::kActions): press Cross, then the key
           ROW_PM0, ROW_PM_END = ROW_PM0 + 31,      // Controller Layout sub-menu: one row per action: press Cross, then the button
           ROW_PM_INFO, ROW_PM_NOPAD, ROW_PM_LR, ROW_PM_RESET, ROW_KM_RESET, ROW_KM_FIXED, ROW_PADMAP_PAGE,
           ROW_VIB_PAGE, ROW_VIB_RESET, ROW_VIBEV0, ROW_VIBEV_END = ROW_VIBEV0 + 15,   // Vibration Strength sub-menu: one slider per event a game names (psp_rumble_event)
           ROW_CHEAT0, ROW_CHEAT_END = ROW_CHEAT0 + 15,   // Cheats tab: rows a game module adds (psp_settings_add_cheat)
           ROW_SUB_PICKS, ROW_PICK_INSTALL, ROW_PICK_GROUP, ROW_PICK_DEL, ROW_PICK_CLEAN, ROW_PICK0, ROW_PICK_END = ROW_PICK0 + 255,   // Mods > a game module's picks
           ROW_CREDITS_PAGE, ROW_CREDIT0, ROW_CREDIT_END = ROW_CREDIT0 + 23,   // System > Credits: rows a game module adds (psp_settings_add_credit)
           ROW_SEC_WINDOW, ROW_SEC_HUD, ROW_SEC_VR, ROW_SEC_PERF, ROW_SEC_QUALITY, ROW_SEC_AA, ROW_SEC_TEX, ROW_SEC_ENGINE, ROW_SEC_COLOUR, ROW_SEC_HDR, ROW_SEC_LIGHT,
           ROW_SEC_RT, ROW_SEC_TOUCH, ROW_SEC_GAME, ROW_SEC_SESSION, ROW_SEC_REFL, ROW_SEC_SERVER, ROW_SEC_SYNC, ROW_SEC_DRIVER, ROW_SEC_MODS, ROW_SEC_DEV, ROW_SEC_DISCORD, ROW_SEC_ACH, ROW_SEC_SPECTATE, ROW_SEC_PAD, ROW_SEC_KEYBOARD, ROW_SEC_KEYS_MOVE, ROW_SEC_KEYS_BASIC, ROW_SEC_PM_BASIC, ROW_SEC_PM_EXTRA, ROW_SEC_PRO, ROW_SEC_CHEATS,   // section captions (not selectable)
           ROW_COUNT,
           ROW_MOD0 };   // Mods page: one toggle per mod, ROW_MOD0 + index in g_mods. Last, with no end: any number of mods
// Settings > Saves (psp_saves_page.h): its rows are ROW_EXT0 + i.
psp_saves::Page g_saves;
bool g_saves_env = false;               // the page has the game's folders (known once the game booted)
bool is_ext_row(int r) { return r >= ROW_EXT0 && r <= ROW_EXT_END; }
bool is_section(Row r) {
    if (is_ext_row(r)) { const auto& v = g_saves.rows(); const size_t i = size_t(r - ROW_EXT0); return i < v.size() && v[i].kind == psp_sddialog::SetKind::Header; }
    return r >= ROW_SEC_WINDOW && r < ROW_COUNT;
}
std::vector<Row> g_rows;
std::vector<std::pair<std::string, std::string>> p1_choices();
int p1_index(const std::vector<std::pair<std::string, std::string>>& v);
int g_sel = 0;
// Pages: the categories shown in the sidebar, and the sub-menus a row can open (PAGE_HDR under Image, PAGE_RT under Effects).
enum Page { PAGE_DISPLAY, PAGE_GRAPHICS, PAGE_IMAGE, PAGE_EFFECTS, PAGE_CONTROLS, PAGE_NETWORK, PAGE_CLOUD, PAGE_SYSTEM, PAGE_GPU, PAGE_DEBUG, PAGE_MODS,
            PAGE_SAVES, PAGE_HDR, PAGE_RT, PAGE_KEYS, PAGE_DBGGRP, PAGE_REPORT, PAGE_PADMAP, PAGE_MODINST, PAGE_ADV_NET, PAGE_ADV_CTRL, PAGE_ADV_GFX, PAGE_ADV_FX, PAGE_ENV0, PAGE_ENV_END = PAGE_ENV0 + 10, PAGE_CHEATS, PAGE_VIB, PAGE_CREDITS, PAGE_PICKS, PAGES };
constexpr int k_env_cats = 11;   // = EC_COUNT (psp_env_options.inc)
const char* const k_page_names[PAGES] = {"Display", "Graphics", "Image", "Effects", "Controls", "Network", "Cloud", "System", "Drivers", "Debug", "Mods", "Saves",
                                         "HDR", "Ray Tracing", "Keyboard Controls", "Group", "Report an issue", "Controller Layout", "Install / Remove Mods", "Advanced", "Advanced", "Advanced", "Advanced",
                                         "Camera", "Input", "Timing", "Graphics", "Effects tuning", "Vulkan", "Textures", "Audio / video", "Game data", "Game logs", "Engine logs", "Cheats", "Vibration Strength", "Credits", "Skins"};
int g_page = 0;                        // the category (an index into page_list()): L / R, Q / E or Tab, the sidebar
int g_sub = -1;                        // the open sub-menu page, -1 = none
int g_sel_page[PAGES] = {};
bool g_touch_ui = false;               // a touch screen is present (or the on-screen controls are forced on): the Controls tab is shown
// The categories this device shows: Drivers (custom GPU drivers) only where they can be used (an Adreno phone with the Android build),
// Controls on every device (its touch section only with a touch screen).
std::vector<int> g_pages;
std::vector<std::string> g_dbg_groups;   // the distinct PspDebugToggle::group names, in registration order (the Debug page's submenus)
int g_dbg_group = 0;                     // the group the PAGE_DBGGRP page shows
std::string page_title(int page) { return page == PAGE_PICKS && g_picks.label ? std::string(g_picks.label) : page == PAGE_DBGGRP && g_dbg_group >= 0 && g_dbg_group < int(g_dbg_groups.size()) ? g_dbg_groups[size_t(g_dbg_group)] : std::string(k_page_names[page]); }
const std::vector<int>& page_list() {
    if (g_pages.empty()) {
        g_pages = {PAGE_DISPLAY, PAGE_GRAPHICS, PAGE_IMAGE, PAGE_EFFECTS};
        g_pages.push_back(PAGE_CONTROLS);   // controller settings everywhere; its touch rows only with a touch screen
        g_pages.push_back(PAGE_NETWORK); g_pages.push_back(PAGE_SAVES); g_pages.push_back(PAGE_CLOUD); g_pages.push_back(PAGE_MODS); g_pages.push_back(PAGE_SYSTEM);
        if (!g_cheats.empty()) g_pages.push_back(PAGE_CHEATS);   // a game that registers cheats gets its own tab
        if (psp_gpu::supported(nullptr)) g_pages.push_back(PAGE_GPU);
        g_pages.push_back(PAGE_DEBUG);
    }
    return g_pages;
}
int page_id() { return g_sub >= 0 ? g_sub : page_list()[size_t(g_page)]; }
bool on_gfx() { return page_id() == PAGE_GRAPHICS || page_id() == PAGE_ADV_GFX; }   // the texture pack rows live on both
bool on_net() { return page_id() == PAGE_NETWORK || page_id() == PAGE_ADV_NET; }
bool on_mods() { return page_id() == PAGE_MODS || page_id() == PAGE_MODINST || page_id() == PAGE_PICKS; }
// Sidebar icon of a page (settings_render.inc draw_icon).
int page_icon(int page) { return page <= PAGE_SAVES ? page : page == PAGE_MODINST || page == PAGE_PICKS ? PAGE_MODS : page == PAGE_ADV_NET ? PAGE_NETWORK : page == PAGE_ADV_CTRL ? PAGE_CONTROLS : page == PAGE_ADV_GFX ? PAGE_GRAPHICS : (page == PAGE_HDR ? PAGE_IMAGE : page == PAGE_KEYS || page == PAGE_PADMAP || page == PAGE_VIB ? PAGE_CONTROLS : page == PAGE_DBGGRP || page == PAGE_REPORT ? PAGE_DEBUG : page == PAGE_CREDITS ? PAGE_SYSTEM : page == PAGE_CHEATS ? 12 : page >= PAGE_ENV0 ? PAGE_DEBUG : PAGE_EFFECTS); }
int g_ring_next = -1;                  // vertex upload mode saved for the next launch (-1 = unchanged)
bool g_dirty = true;
int g_drawn_scale = 0;
int64_t g_last_present = 0, g_draw_at = 0;   // when the menu was drawn last and wants to be drawn next
bool g_redraw = true;                  // draw it even if it looks the same (the window was resized or uncovered)
int g_ui_cap = 3;                      // the highest canvas scale the animated screen is drawn at (lowered when drawing is slow)
double g_ui_ms = 5.0;
int g_ui_interval = 15;                // ms between redraws: a slow CPU gets a lower frame rate before it gets a blurrier picture
int g_ui_calm = 0, g_ui_up = 0;
int64_t g_ui_active_at = 0;            // last time the player or an animation needed the full redraw rate
std::atomic<float> g_pending_rs{0};      // render scale waiting for the game to park
// two render scales: "render_scale" (while a battle runs) and "menu_render_scale" (everything else), both default 2x.
// The game module says which is live (psp_settings_set_in_game); the switch happens while the game thread is parked at
// the vblank wait.
std::atomic<float> g_rs_game{2}, g_rs_menu{2};   // the chosen values; atomic: the frame generation on the render thread reads them
std::atomic<bool> g_in_game{false};
std::atomic<int> g_split_planned{0};                               // the split-screen views this battle has or will have (0: one picture)
bool g_rs_split = true;                // false with PSPRECOMP_RENDER_SCALE=auto (one engine-chosen scale)
float g_rs_requested = 0;                 // the scale last asked for by a context switch (so a GPU-clamped value is not asked for again every tick)
bool g_dynres = true;                  // Dynamic Resolution
// VR Headset (Display > VR): a PC build with the headset output (vk/psp_xr.cpp). The Quest app is always on.
constexpr bool vr_pc_build() {
#if defined(PSPRECOMP_OPENXR) && !defined(__ANDROID__)
    return true;
#else
    return false;
#endif
}
bool g_vr_at_start = false, g_saved_renderer_off = false;   // the second: VR needs Vulkan, whatever Graphics API is saved
bool vr_env_on() { const char* e = std::getenv("PSPRECOMP_XR"); return e && e[0] == '1'; }
bool vr_on_at_start() { return g_vr_at_start; }
bool vr_on_saved() { auto it = g_saved.find("vr_headset"); return it != g_saved.end() ? it->second == "1" : g_vr_at_start; }
// The row shows when a headset is connected, and while it is on, so that it can be switched off without one.
std::atomic<bool> g_vr_seen{false}, g_vr_asking{false};
bool vr_row_wanted() { return vr_pc_build() && (psp_vr::headset() || vr_on_saved() || g_vr_seen); }
float desired_rs() { return g_in_game.load() ? g_rs_game : g_rs_menu; }
// The stage effects (Effects > Advanced): Off / Low / Medium / High each, no more than looks. The rows, the saved keys and the presets go by this table.
struct StageFx { Row row; const char* key; const char* env; int (*level)(); void (*set)(int); const char* label; const char* help; int (*cost)(int); };
const StageFx k_stage_fx[] = {   // cost: the badge, docs/GRAPHICS.md
    {ROW_RELIEF, "relief", "PSPRECOMP_RELIEF", psp_relief_level, psp_relief_set_level, "Raised Surfaces",
     "Raised surfaces (PSPRECOMP_RELIEF)\nGives painted stone, brick and carvings of a stage real depth. Looks only: nothing in a fight changes.\n=Low: made for phones.\n=Medium: adds finer steps and shadows inside the gaps, more GPU time.\n=High: the finest steps and shadows inside the gaps, the most GPU time.", [](int v) { return v; }},
    {ROW_GRASS, "grass", "PSPRECOMP_GRASS", psp_grass_level, psp_grass_set_level, "Grass",
     "Grass (PSPRECOMP_GRASS)\nReal blades that bend in the wind and under the fighters' feet on the lawns of The Rift and the meadow of the Crystal Tower. Looks only: nothing in a fight changes.\n=Low: made for phones.\n=Medium: more and finer blades, shown farther away.\n=High: the most and finest blades, shown the farthest.", [](int v) { return v > 0 ? 1 : 0; }},
    {ROW_TREES, "trees", "PSPRECOMP_TREES", psp_trees_level, psp_trees_set_level, "Trees",
     "Trees (PSPRECOMP_TREES)\nFuller crowns that sway in the same wind as the grass, on the Crystal Tower. Higher levels have more leaves. Looks only: nothing in a fight changes.", [](int v) { return v > 0 ? 1 : 0; }},
    {ROW_CRYSTALS, "crystals", "PSPRECOMP_CRYSTALS", psp_crystals_level, psp_crystals_set_level, "Crystals",
     "Crystals (PSPRECOMP_CRYSTALS)\nYou can see into the pink and blue stones of the Crystal World. Higher levels show more layers inside. Looks only: nothing in a fight changes.", [](int v) { return v > 0 ? 1 : 0; }},
    {ROW_MARKS, "marks", "PSPRECOMP_MARKS", psp_marks_level, psp_marks_set_level, "Hit Marks",
     "Hit marks (PSPRECOMP_MARKS)\nThe cracks of a hard hit stay on the floor or wall for the whole fight, and dust rolls away. Higher levels have room for more of them. Looks only: nothing in a fight changes.", [](int v) { return v > 0 ? 1 : 0; }},
    {ROW_WATER, "water", "PSPRECOMP_WATER", psp_water_level, psp_water_set_level, "Water",
     "Water (PSPRECOMP_WATER)\nRings, wakes and splashes where fighters run, land or fall on the water of Order's Sanctuary. Looks only: nothing in a fight changes.", [](int v) { return v > 0 ? 1 : 0; }},
    {ROW_AIR, "air", "PSPRECOMP_AIR", psp_air_level, psp_air_set_level, "Air",
     "Air (PSPRECOMP_AIR)\nSomething in the air that fits each stage: embers, petals, moon dust, pyreflies, confetti. Higher levels show more. Looks only: nothing in a fight changes.", [](int v) { return v > 0 ? 1 : 0; }},
};
const StageFx* stage_fx(int row) { for (const StageFx& f : k_stage_fx) if (f.row == row) return &f; return nullptr; }
// ---- Quality presets (psp_quality.h) ----
int g_quality = PSP_Q_AUTO;                                       // what was chosen
bool g_quality_env[std::size(k_quality_rows)] = {};               // set by the launch environment: no preset touches it
const char* quality_name(int q) { static const char* const k[] = {"Automatic", "Battery Saver", "Low", "Medium", "High", "Ultra"}; return k[q + 1]; }
extern float g_scale_cap;
PspHardware quality_hardware() {
    PspHardware h{false, false, -1, SDL_GetCPUCount(), SDL_GetSystemRAM() / 1024.0};
#ifdef __ANDROID__
    h.phone = true;
#endif
#ifdef PSPRECOMP_HAVE_VKGL
    if (vkgl::DeviceInfo d; vkgl::device_info(&d)) { h.discrete = d.discrete; h.vram_gb = d.vram_total_gb; h.ray_query = d.ray_query; }
#endif
    h.scale_cap = g_scale_cap;
    return h;
}
struct AutoLearned { PspLearn l; bool known = false; };
AutoLearned g_learned[4];                                         // what Automatic learned on this device and display (auto_load): one picture, then split screen with 2, 3 and 4 players, each on its own
int g_quality_views = 0;                                          // split screen: how many views this fight has (quality_split_tick), 0: one picture
int auto_slot() { return g_quality_views > 1 ? std::min(g_quality_views, 4) - 1 : 0; }
int auto_level(int slot) { return g_learned[slot].known ? g_learned[slot].l.level : psp_quality_split(psp_quality_auto(quality_hardware()), slot + 1); }
int quality_level() {   // the preset in use
    if (g_quality != PSP_Q_AUTO) return g_quality;
    const PspHardware h = quality_hardware();
    static const bool said = [&] { std::fprintf(stderr, "[SETTINGS] hardware: %s, %.1f GB video memory, %d processor threads, %.1f GB memory\n", h.discrete ? "graphics card" : h.ray_query ? "shared graphics with ray query" : "shared graphics", h.vram_gb, h.threads, h.ram_gb); return true; }();
    (void)said;
    return auto_level(auto_slot());
}
bool quality_warp() { return psp_vr::space_warp() && psp_vr::mode() != psp_vr::Mode::Window && can_space_warp(); }   // Space Warp in its fights
int quality_hz() { const int hz = psp_vr::shown_rate(); return hz ? hz : psp_vr::rate(); }   // a headset's
bool g_quality_cycling = false;
std::map<std::string, std::string> g_quality_test;                // quality_cycle_tick: rows of the running step that differ from the preset
std::string rs_text(float v);
void auto_load();
bool g_bench_boot = false;                                         // this start is the benchmark's
psp_gpu::Compare g_cmp;                                            // Drivers > Compare Drivers (psp_gpu_driver.h)
bool g_cmp_on = false, g_cmp_show = false;                         // this start is one driver's turn; the results wait to be shown
struct CmpDownloads { std::vector<psp_gpu::Remote> list; size_t at = 0; bool on = false; } g_cmp_dl;   // fetched one after another before it starts
float g_scale_cap = 0;                                            // psp_quality_scale_cap of the display the game is on, 0: none
float scale_cap_now() {
    SDL_Window* const w = psp_get_sdl_window(); SDL_DisplayMode dm{};
    if (!w || psp_vr::headset_wanted() || SDL_GetCurrentDisplayMode(std::max(0, SDL_GetWindowDisplayIndex(w)), &dm) != 0) return 0;
    int ww = 0, wh = 0, pw = 0, ph = 0; SDL_GetWindowSize(w, &ww, &wh); SDL_GetWindowSizeInPixels(w, &pw, &ph);
    const double dense = ww > 0 && pw > ww ? double(pw) / ww : 1;   // a scaled desktop gives the display's size in points
    return psp_quality_scale_cap(int(dm.w * dense + .5), int(dm.h * dense + .5));
}
std::string quality_value(const PspQualityRow& r) {   // what the preset gives a row
    if (auto it = g_quality_test.find(r.key); it != g_quality_test.end()) return it->second;
#ifdef __ANDROID__
    constexpr bool standalone = true;
#else
    constexpr bool standalone = false;
#endif
    if (psp_vr::headset_wanted()) if (const char* v = psp_quality_headset(r.key, standalone, g_quality == PSP_Q_AUTO, quality_hz(), quality_warp())) return v;
    if (g_quality == PSP_Q_AUTO && !std::strncmp(r.key, "rt_", 3))
        return std::to_string(psp_quality_rt(psp_rt_available() && g_psp_rt.default_level ? g_psp_rt.default_level() : 0, quality_level() == psp_quality_auto(quality_hardware()), g_quality_views, std::atoi(r.value[quality_level()])));
    const char* const v = r.value[quality_level()];
    if (g_scale_cap > 0 && std::strstr(r.key, "render_scale") && std::atof(v) > g_scale_cap) return rs_text(g_scale_cap);
    return v;
}
bool quality_own(const PspQualityRow& r) {   // the player's own value: saved under this key, or an older one that still counts for it
    if (g_saved.count(r.key)) return true;
    return (!std::strcmp(r.key, "menu_render_scale") && g_saved.count("render_scale")) || (!std::strcmp(r.key, "rt_shadow_level") && g_saved.count("rt_shadows"))
        || (!std::strcmp(r.key, "rt_refl_level") && g_saved.count("rt_reflections"));
}
// The two frame caps (battles, menus). Battery Saver has its own pair of keys, so the player's caps are back when it is left.
int g_fps_env[2] = {};                 // from the launch environment
const char* fps_key(bool menu) { return g_quality == PSP_Q_BATTERY ? (menu ? "battery_menu_fps" : "battery_fps") : (menu ? "menu_fps" : "fps"); }
int fps_wanted(bool menu) {   // 0: not set
    auto saved = [](const char* k) { auto it = g_saved.find(k); return it != g_saved.end() ? std::atoi(it->second.c_str()) : 0; };
    const int f = saved(fps_key(menu));
    return g_quality == PSP_Q_BATTERY ? psp_battery_fps(f) : f > 0 ? f : g_fps_env[menu];
}
// Not set by the player: the display's refresh rate (psp_default_fps). A headset has its own rates (psp_xr.cpp): fights are not capped there.
int fps_default(bool menu) {
    if (psp_vr::headset_wanted()) return menu ? 60 : 1000;
#ifdef __ANDROID__
    const int hz = psp_android_display_max_hz();
#else
    SDL_DisplayMode dm{};
    SDL_Window* const w = psp_get_sdl_window();
    const int hz = w && SDL_GetCurrentDisplayMode(std::max(0, SDL_GetWindowDisplayIndex(w)), &dm) == 0 ? dm.refresh_rate : 0;
#endif
    const PspHardware h = quality_hardware();
    return psp_default_fps(hz, h.threads, h.phone || !h.discrete);
}
void fps_apply() {
    for (const bool menu : {false, true}) if (auto set = menu ? g_fps.menu_set : g_fps.set) { const int f = fps_wanted(menu); set(f ? f : fps_default(menu)); }
}
bool quality_changed() {
    if (g_quality == PSP_Q_BATTERY && (g_saved.count("battery_fps") || g_saved.count("battery_menu_fps"))) return true;
    for (const auto& r : k_quality_rows) if (auto it = g_saved.find(r.key); it != g_saved.end() && std::atof(it->second.c_str()) != std::atof(quality_value(r).c_str())) return true;
    return false;
}
void quality_apply() {   // main thread, the renderer is up
    std::string log;
    g_scale_cap = scale_cap_now(); auto_load();
    for (size_t i = 0; i < std::size(k_quality_rows); ++i) {
        const PspQualityRow& r = k_quality_rows[i];
        if ((g_quality_env[i] || quality_own(r)) && !g_quality_cycling) continue;
        const std::string v = quality_value(r); const int n = std::atoi(v.c_str()); const std::string_view k = r.key;
        if (k == "render_scale") { if (g_rs_split) g_rs_game = float(std::atof(v.c_str())); }   // the tick switches to it (desired_rs)
        else if (k == "menu_render_scale") { if (g_rs_split) g_rs_menu = float(std::atof(v.c_str())); }
        else if (k == "aniso") ge_texture_set_aniso(n);
        else if (k == "post_aa") psp_post_set_aa(n);
        else if (k == "ssao") psp_fx_set_ssao(n);
        else if (k == "contact_shadows") psp_fx_set_contact(n);
        else if (k == "ssr") psp_fx_set_ssr(n);
        else if (k == "rt_shadow_level") { if (psp_rt_available()) psp_rt_set_quality(n); }
        else if (k == "rt_refl_level") { if (psp_rt_available()) psp_rt_refl_set_quality(n); }
        else for (const StageFx& f : k_stage_fx) if (k == f.key) f.set(n);
        log += " " + std::string(k) + "=" + v;
    }
    std::fprintf(stderr, "[SETTINGS] quality %s -> %s:%s\n", quality_name(g_quality), quality_name(quality_level()), log.c_str());
}
// ---- Automatic, learned from the player's fights (psp_quality_learn) ----
// Saved as auto_level=<preset>,<limit>,<bad>,<good>,<graphics chip and display>: with another chip or display it starts from the hardware's guess again.
std::string auto_where() {
    std::string name = "?";
#ifdef PSPRECOMP_HAVE_VKGL
    if (vkgl::DeviceInfo d; vkgl::device_info(&d)) name = d.name;
#endif
    return name + " " + rs_text(g_scale_cap) + "x";
}
// Split screen has its own: auto_level_2p, _3p, _4p.
std::string auto_key(int slot) { return slot ? "auto_level_" + std::to_string(slot + 1) + "p" : "auto_level"; }
void auto_save(int slot) {
    const PspLearn& l = g_learned[slot].l;
    char t[48]; std::snprintf(t, sizeof t, "%d,%d,%d,%d,", l.level, l.limit, l.bad, l.good);
    save(auto_key(slot).c_str(), t + auto_where());
}
void auto_load() {
    for (int slot = 0; slot < 4; ++slot) {
        g_learned[slot].known = false;
        auto it = g_saved.find(auto_key(slot)); if (it == g_saved.end()) continue;
        PspLearn l; int at = 0;
        if (std::sscanf(it->second.c_str(), "%d,%d,%d,%d,%n", &l.level, &l.limit, &l.bad, &l.good, &at) != 4 || !at || l.level < PSP_Q_LOW || l.level > PSP_Q_ULTRA || it->second.substr(at) != auto_where()) continue;
        g_learned[slot] = {l, true};
    }
}
void auto_tick() {   // one sample a second while a fight is played, the verdict once it is over
    static const bool test = std::getenv("PSPRECOMP_SETTINGS") && !std::getenv("PSPRECOMP_TEST_AUTO_LEARN");   // a test's own settings file: the preset stays put
    static std::vector<double> fps; static double gpu = 0, sharp = 0, gpu0 = 0; static uint32_t pics = 0, n0 = 0; static int64_t t0 = 0, left = 0; static bool online = false; static int slot = 0;   // slot: whose fight it is (one picture, or so many players)
    if (g_quality != PSP_Q_AUTO || test || g_bench_boot || g_quality_cycling || psp_vr::headset_wanted() || psp_fg_can_generate()) { fps.clear(); gpu = sharp = 0; pics = 0; t0 = left = 0; online = false; return; }
    const int64_t now = now_ms();
    if (g_in_game.load()) {
        left = 0;
        if (const int sl = auto_slot(); sl != slot) { slot = sl; fps.clear(); gpu = sharp = 0; pics = 0; t0 = 0; online = false; }
        if (!ge_draw_perf_gameplay() || g_open.load() || (slot && !psp_replay_showing())) { t0 = 0; return; }   // (split screen without the replay: the views take turns, a picture is one of them)
        double g = 0; const uint32_t n = ge_draw_pictures(&g);
        if (!t0) { t0 = now + 2000; n0 = 0; return; }   // two seconds for the start of a round or the way back from a menu
        if (now < t0) return;
        if (!n0) { t0 = now; n0 = n; gpu0 = g; return; }
        if (now - t0 < 1000) return;
        fps.push_back(1000.0 * (n - n0) / double(now - t0)); pics += n - n0; gpu += g - gpu0;
        sharp += ge_draw_chosen_scale() > 0 ? ge_draw_render_scale() / ge_draw_chosen_scale() : 1; online |= psp_adhoc_in_session() || psp_adhoc_connected();
        t0 = now; n0 = n; gpu0 = g;
        return;
    }
    if (fps.empty()) return;
    if (!left) left = now;
    if (now - left < 1500) return;   // over for good, not a cut between rounds
    std::sort(fps.begin(), fps.end());
    PspFight f{int(fps.size()), fps[fps.size() / 10], pics ? gpu / pics : 0, sharp / double(fps.size()), online};
    const int hz = psp_present_refresh_hz(), cap = g_fps.get ? g_fps.get() : 60, goal = hz > 0 && hz < cap ? hz : cap, before = auto_level(slot);
    PspLearn& was = g_learned[slot].l; if (!g_learned[slot].known) { was = {}; was.level = before; }
    const PspLearn l = psp_quality_learn(was, f, goal, slot ? psp_quality_split(psp_quality_auto(quality_hardware()), slot + 1) : -1);
    std::fprintf(stderr, "[AUTO] fight%s: %d s, slowest tenth %.0f fps of %d, GPU %.2f ms, scale %.0f %%%s: %s -> %s\n", slot ? (" of " + std::to_string(slot + 1) + " players").c_str() : "", f.secs, f.low, goal, f.gpu_ms, 100 * f.sharp, online ? ", online" : "", quality_name(before), quality_name(l.level));
    fps.clear(); gpu = sharp = 0; pics = 0; t0 = left = 0; online = false;
    if (!std::memcmp(&l, &was, sizeof l)) return;
    g_learned[slot] = {l, true};
    auto_save(slot);
    if (l.level == before) return;
    if (slot == auto_slot()) quality_apply();
    ge_draw_toast((std::string("Automatic graphics") + (slot ? " for " + std::to_string(slot + 1) + " players: " : ": ") + quality_name(before) + " to " + quality_name(l.level) + (l.level > before ? ". This device has room for more." : f.sharp < 0.7 ? ". The last fights had to lower the resolution." : ". The last fights ran too slowly.")).c_str(), 8000);
}
// The first start with the version that brought this: Automatic takes over from whatever was set, once (the player's word). A settings file of its own is a test's.
bool g_auto_once = false;
void auto_once() {
    if (g_bench_boot || g_saved.count("auto_once") || (std::getenv("PSPRECOMP_SETTINGS") && !std::getenv("PSPRECOMP_TEST_AUTO_ONCE"))) return;
    if (!g_saved.empty()) {
        for (const auto& r : k_quality_rows) g_auto_once |= g_saved.erase(r.key) > 0;
        for (const char* k : {"rt_shadows", "rt_reflections"}) g_auto_once |= g_saved.erase(k) > 0;
        if (auto q = g_saved.find("quality"); q != g_saved.end()) { g_auto_once |= q->second != "auto"; g_saved.erase(q); }   // (nothing saved = Automatic, or the launch option)
    }
    save("auto_once", "1");
    std::fprintf(stderr, "[SETTINGS] Quality is Automatic from here on (once%s)\n", g_auto_once ? ", replaced the player's values" : "");
}
void quality_choose(int q) {   // the row: the preset's values replace the player's own
    for (const auto& r : k_quality_rows) unsave(r.key);
    unsave("rt_shadows"); unsave("rt_reflections");
    unsave("battery_fps"); unsave("battery_menu_fps");
    const bool caps = q == PSP_Q_BATTERY || g_quality == PSP_Q_BATTERY;
    g_quality = q; g_psp_battery_saver = q == PSP_Q_BATTERY; std::fill(std::begin(g_quality_env), std::end(g_quality_env), false);
    save("quality", q == PSP_Q_AUTO ? "auto" : k_quality_keys[q]);
    quality_apply();
    if (!caps || g_fps.count < 1) return;
    fps_apply();
}
// One preset (or test step) measured in the running fight: `apply` it, two seconds for the new targets and programs, then `secs` of numbers. A pause or the end of the fight starts the step again.
struct QualityMeter { int phase = 0; int64_t t0 = 0, sec = 0; uint32_t n0 = 0, nsec = 0; double gpu0 = 0, low = 0, fps = 0, gpu = 0; };
template <class F> bool quality_measure(QualityMeter& m, double secs, F apply) {   // true once: fps, low (the slowest second) and gpu (ms per picture) are there
    const int64_t now = now_ms(); double gpu = 0; const uint32_t n = ge_draw_pictures(&gpu);
    if (!g_in_game.load() || !ge_draw_perf_gameplay() || g_open.load()) { m.phase = 0; return false; }
    if (m.phase == 0) { apply(); m.t0 = now; m.phase = 1; return false; }
    if (m.phase == 1) {
        if (now - m.t0 >= 2000) { m.t0 = m.sec = now; m.n0 = m.nsec = n; m.low = 1e9; m.gpu0 = gpu; m.phase = 2; }
        return false;
    }
    if (now - m.sec >= 1000) { m.low = std::min(m.low, 1000.0 * (n - m.nsec) / double(now - m.sec)); m.sec = now; m.nsec = n; }
    if (now - m.t0 < int64_t(secs * 1000)) return false;
    m.fps = 1000.0 * (n - m.n0) / double(now - m.t0); m.gpu = (gpu - m.gpu0) / std::max(1u, n - m.n0); m.low = std::min(m.low, m.fps); m.phase = 0;
    return true;
}
// PSPRECOMP_TEST_QUALITY_CYCLE=<seconds>:<step>;<step>..., a step = <preset>[,<row>=<value>][,replay=0|1]: the presets in turn, that long each, over and over, in one
// fight, so that they are compared on the same fight. Nothing is saved. [QCYCLE] lines: pictures per second, the slowest second, GPU time per picture.
void quality_cycle_tick() {
    static const char* const env = std::getenv("PSPRECOMP_TEST_QUALITY_CYCLE");
    if (!env) return;
    static std::vector<std::string> steps; static double secs = 0; static size_t at = 0; static QualityMeter m;
    if (steps.empty()) {
        char* e = nullptr; secs = std::max(1.0, std::strtod(env, &e));
        std::stringstream ss(*e ? e + 1 : e); for (std::string x; std::getline(ss, x, ';');) steps.push_back(x);
        if (steps.empty()) steps = {"auto"};
    }
    const std::string& step = steps[at % steps.size()];
    if (!quality_measure(m, secs, [&] {
        g_quality_cycling = true; g_quality_test.clear();
        std::stringstream ss(step); std::string x; std::getline(ss, x, ','); g_quality = psp_quality_parse(x.c_str());
        int replay = -1;
        while (std::getline(ss, x, ',')) if (const size_t q = x.find('='); q != std::string::npos) { if (x.compare(0, q, "replay")) g_quality_test[x.substr(0, q)] = x.substr(q + 1); else replay = std::atoi(x.c_str() + q + 1); }
        ge_draw_test_replay(replay);
        quality_apply();
    })) return;
    std::fprintf(stderr, "[QCYCLE] %s | %.1f fps | slowest second %.1f | GPU %.2f ms\n", step.c_str(), m.fps, m.low, m.gpu);
    ++at;
}
// ---- Graphics > Benchmark (docs/GRAPHICS.md "Benchmark"): the game starts again, straight into its heaviest scene (PspGameModule::benchmark_env), with saving off. Low to Ultra,
// twice round, then the results (dialog 10), the question whether to send them (11), and another start for the normal game. Windows and Android cannot start themselves: the player is
// asked to (13 before, 12 after) ----
struct Bench { bool on = false, over = false, sending = false; int first = PSP_Q_LOW, levels = PSP_Q_COUNT - PSP_Q_LOW, cap = 0, step = 0, pick = PSP_Q_LOW, pick_fps = 60; int64_t left_at = 0, leave_at = 0; QualityMeter m; int n[PSP_Q_COUNT] = {}; double fps_sum[PSP_Q_COUNT] = {}, gpu_sum[PSP_Q_COUNT] = {}, low[PSP_Q_COUNT] = {}; } g_bench;
std::atomic<int> g_bench_sent{0};      // 1 sent, -1 not sent (the sending thread)
void bench_boot_env() {                // at the end of the early load: over the player's launch options and saved settings
    if (!g_bench_boot) return;
    for (const char* const* e = psp_game_module()->benchmark_env; *e; ++e) { const std::string kv = *e; const size_t q = kv.find('='); psp_plat::setenv_(kv.substr(0, q).c_str(), kv.c_str() + q + 1); }
    psp_plat::setenv_("PSPRECOMP_NO_SAVE", "1");
    psp_plat::setenv_("PSPRECOMP_FRAME_GEN", "off");   // generated pictures are not what is measured
    psp_plat::setenv_("PSPRECOMP_FPS_COUNTER", "1");   // the player sees what is measured; their own choice stays saved
    if (g_cmp_on) {
        const std::string& id = g_cmp.list[size_t(g_cmp.at)].id;
        if (id.empty()) psp_plat::unsetenv_("PSPRECOMP_GPU_DRIVER"); else psp_plat::setenv_("PSPRECOMP_GPU_DRIVER", id.c_str());
        psp_gpu::clear_crash(id);
        psp_plat::setenv_("PSPRECOMP_RENDERER", "vulkan");
        std::fprintf(stderr, "[DRIVERS] turn of %s\n", id.empty() ? "the system driver" : id.c_str());
    }
    std::fprintf(stderr, "[BENCH] this start is the benchmark\n");
}
void bench_start() {
    g_bench.on = true; g_bench.cap = fps_default(false);
    if (g_cmp_on) { g_bench.first = g_cmp.level; g_bench.levels = 2; g_quality_test["rt_shadow_level"] = g_quality_test["rt_refl_level"] = "0"; }   // ray tracing off: not every driver has it, and all must draw the same
    if (g_fps.set) g_fps.set(g_bench.cap);   // what the screen can show
    std::fprintf(stderr, "[BENCH] started, at most %d fps\n", g_bench.cap);
}
bool bench_measured(int q) { return g_bench.n[q] > 0; }
bool bench_tick() {   // true: it is over
    Bench& b = g_bench;
    if (!b.on) return false;
    const int64_t now = now_ms();
    if (g_in_game.load()) b.left_at = 0; else if (!b.left_at) b.left_at = now;
    const bool stop = g_open.load() || (b.left_at && now - b.left_at > 5000);   // by the player (this menu), or the battle is over for good
    const int kFirst = b.first, kSteps = b.levels;
    if (!stop) {
        // a preset far too heavy for the device is not made worse by the ones above it
        while (b.step < 2 * kSteps) { const int q = kFirst + b.step % kSteps; if (q > kFirst && ((bench_measured(q - 1) && b.low[q - 1] < 25) || (b.step >= kSteps && !bench_measured(q)) || (!bench_measured(q - 1)))) ++b.step; else break; }
        if (b.step < 2 * kSteps) {
            const int q = kFirst + b.step % kSteps;
            if (!quality_measure(b.m, 4, [&] {
                g_quality_cycling = true; g_quality = q; g_psp_battery_saver = false; quality_apply();
                ge_draw_toast((std::string("Benchmark ") + std::to_string(b.step + 1) + " of " + std::to_string(2 * kSteps) + ": " + quality_name(q)).c_str(), 5000);
            })) return false;
            b.low[q] = b.n[q] ? std::min(b.low[q], b.m.low) : b.m.low; ++b.n[q]; b.fps_sum[q] += b.m.fps; b.gpu_sum[q] += b.m.gpu;
            std::fprintf(stderr, "[BENCH] %s | %.1f fps | slowest second %.1f | GPU %.2f ms\n", quality_name(q), b.m.fps, b.m.low, b.m.gpu);
            ++b.step;
            return false;
        }
    }
    b.on = false; b.over = true;
    if (b.step < kSteps) { std::fprintf(stderr, "[BENCH] stopped\n"); return true; }
    PspBench r[PSP_Q_COUNT];
    for (int q = PSP_Q_LOW; q < PSP_Q_COUNT; ++q) if (b.n[q]) r[q] = {b.fps_sum[q] / b.n[q], b.low[q]};
    b.pick = psp_bench_pick(r, b.cap); b.pick_fps = psp_bench_fps(r[b.pick].fps, b.cap);
    g_quality = b.pick; quality_apply();   // the questions at a speed the device can do; saved only by "Use these"
    std::fprintf(stderr, "[BENCH] done: %s at %d fps\n", quality_name(b.pick), b.pick_fps);
    return true;
}
std::string bench_text() {
    std::string t; char l[120];
    for (int q = PSP_Q_LOW; q < PSP_Q_COUNT; ++q) {
        if (g_bench.n[q]) std::snprintf(l, sizeof l, "%s: %.0f fps, slowest second %.0f\n", quality_name(q), g_bench.fps_sum[q] / g_bench.n[q], g_bench.low[q]);
        else std::snprintf(l, sizeof l, "%s: skipped, too heavy\n", quality_name(q));
        t += l;
    }
    std::snprintf(l, sizeof l, "Best for this device: %s with a battle frame cap of %d fps.", quality_name(g_bench.pick), g_bench.pick_fps);
    return t + l;
}
// Automatic follows the number of split-screen views from the loading of the battle on (the game's module says how many it will have) until the fight is left;
// PSPRECOMP_QUALITY_SPLIT=0: the same preset as for one picture.
void quality_split_tick() {
    static const bool on = [] { const char* e = std::getenv("PSPRECOMP_QUALITY_SPLIT"); return !(e && e[0] == '0'); }();
    static PspSplitViews w;
    if (!on || !w.step(g_in_game.load(), g_split_planned.load(), now_ms())) return;
    g_quality_views = w.views;
    if (g_quality == PSP_Q_AUTO) quality_apply();
}
int g_pending_wide = -1;               // widescreen (0 / 1) waiting for the game to park, -1 = none

// Display: fullscreen or a window. Window sizes: k x 480x272, or the Steam Deck's 1280 x 800 (k = K_DECK; the
// picture is letterboxed as on the Deck), or a size set by hand (k = -1, listed so the row can show it).
struct ResOpt { int k; int w, h; };
constexpr int k_fov_min = -20, k_fov_max = 40;
constexpr int K_DECK = 100, DECK_W = 1280, DECK_H = 800;
std::vector<ResOpt> g_res;
int g_win_sel = -1;                    // the window size used in Window mode (index into g_res)

// Navigation input (menu only).
uint32_t g_dir_held = 0;               // 1 up, 2 down, 4 left, 8 right (pad d-pad / left stick)
int64_t g_dir_next = 0;
int16_t g_lx = 0, g_ly = 0;
bool g_l3 = false, g_r3 = false;
uint32_t g_pad_dpad = 0;

SDL_Window* win() { return psp_get_sdl_window(); }
// The window is tall (a folding phone's inner screen): Display > Tall Screen is offered (psp_touch.h).
bool window_is_tall() {
    int w = 0, h = 0;
    if (!win()) return false;
    psp_gl_drawable_size(win(), &w, &h);
    return psp_touch_tall_window(w, h);
}

void build_res_options() {
    g_res.clear();
    SDL_Window* w = win();
    SDL_Rect r{0, 0, 0, 0};
    const int disp = w ? SDL_GetWindowDisplayIndex(w) : 0;
    if (SDL_GetDisplayUsableBounds(disp < 0 ? 0 : disp, &r) != 0 || r.w <= 0) {
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(disp < 0 ? 0 : disp, &dm) == 0) { r.w = dm.w; r.h = dm.h; }
    }
    int kmax = r.w > 0 ? std::min(r.w / 480, (r.h - 40) / 272) : 2;
    kmax = std::max(1, std::min(kmax, 8));
    for (int k = 1; k <= kmax; ++k) g_res.push_back({k, 480 * k, 272 * k});
    // The Steam Deck's screen as a window (to test the Deck's layout on a desktop), placed by width.
    if (r.w >= DECK_W && r.h - 40 >= DECK_H) {
        auto at = std::find_if(g_res.begin(), g_res.end(), [](const ResOpt& o) { return o.w > DECK_W; });
        g_res.insert(at, {K_DECK, DECK_W, DECK_H});
    }
}
bool is_fullscreen() {
    SDL_Window* w = win();
    return w && (SDL_GetWindowFlags(w) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
}
// Borderless window: windowed, no title bar or border, filling the display. Not offered on Android (always full screen).
bool is_borderless() {
    SDL_Window* w = win();
    return w && !is_fullscreen() && (SDL_GetWindowFlags(w) & SDL_WINDOW_BORDERLESS) != 0;
}
enum { DM_WINDOW, DM_BORDERLESS, DM_FULL };
bool display_has_borderless() {
#ifdef PSP_GLES
    return false;
#else
    return true;
#endif
}
int display_mode() { return is_fullscreen() ? DM_FULL : is_borderless() ? DM_BORDERLESS : DM_WINDOW; }
bool is_fixed_size() { return is_fullscreen() || is_borderless(); }   // the window size is not the user's choice (Window Size row hidden)
int res_index(int ww, int wh) {   // the option of that size, added as a hand-set size if there is none
    for (size_t i = 0; i < g_res.size(); ++i)
        if (g_res[i].w == ww && g_res[i].h == wh) return int(i);
    g_res.push_back({-1, ww, wh});
    return int(g_res.size()) - 1;
}
// The window size row's choice: the window itself when windowed; in fullscreen the size last used, else the saved
// one, else the largest whole multiple that fits.
void pick_window_size() {
    SDL_Window* w = win();
    if (w && !is_fixed_size()) {
        int ww = 0, wh = 0;
        SDL_GetWindowSize(w, &ww, &wh);
        g_win_sel = res_index(ww, wh);
        return;
    }
    if (g_win_sel >= 0 && g_win_sel < int(g_res.size())) {   // keep the earlier choice (the list may have been rebuilt)
        return;
    }
    int ww = 0, wh = 0;
    auto sz = g_saved.find("window_size");
    auto k = g_saved.find("window_scale");
    if (sz != g_saved.end() && std::sscanf(sz->second.c_str(), "%dx%d", &ww, &wh) == 2 && ww > 0 && wh > 0) {
        g_win_sel = res_index(ww, wh);
    } else if (k != g_saved.end() && std::atoi(k->second.c_str()) > 0) {
        const int n = std::atoi(k->second.c_str());
        g_win_sel = res_index(480 * n, 272 * n);
    } else {
        g_win_sel = 0;
        for (size_t i = 0; i < g_res.size(); ++i) if (g_res[i].k > 0 && g_res[i].k != K_DECK) g_win_sel = int(i);
    }
}

int menu_fps_index() {
    if (!g_fps.menu_get) return 0;
    const int f = g_fps.menu_get();
    int best = 0; for (int i = 0; i < g_fps.count; ++i) if (g_fps.rates[i] <= f) best = i;
    return best;
}
int fps_index() {
    if (!g_fps.get) return 0;
    const int f = g_fps.get();
    for (int i = 0; i < g_fps.count; ++i) if (g_fps.rates[i] == f) return i;
    return 0;
}
constexpr int k_max_rs = 16;
// Render scale steps.
constexpr float k_rs_steps[] = {1, 1.5f, 2, 2.5f, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
constexpr int k_rs_nsteps = int(sizeof k_rs_steps / sizeof k_rs_steps[0]);
static int rs_step_of(float v) { int b = 0; for (int i = 0; i < k_rs_nsteps; i++) if (std::fabs(k_rs_steps[i] - v) < std::fabs(k_rs_steps[b] - v)) b = i; return b; }
std::string rs_text(float v) { char t[16]; std::snprintf(t, sizeof t, "%g", v); return t; }
static float rs_parse(const std::string& v) { const float f = (float)std::atof(v.c_str()); return f > 0 ? k_rs_steps[rs_step_of(f)] : 0.f; }   // 16x = 7680x4352 (8K); the draw layer clamps to the GPU's max texture size

// ---- Network page --------------------------------------------------------------------------------------
constexpr const char* NET_DEFAULT_SERVER = "party.schindlershadow.com:27500";
bool g_net_internet = true;
std::string g_net_server = NET_DEFAULT_SERVER, g_net_room, g_net_peers, g_net_status, g_discord_status, g_upnp_status;
bool g_net_loaded = false;
int64_t g_status_next = 0;
// "PPSSPP compatible" network mode (psp_adhoc_pro.h): the options of PPSSPP's Networking page
bool g_net_pro = false;
psp_adhoc_pro::Settings g_pro;
const char* const k_pro_presets[] = {"socom.cc", "localhost"};   // PPSSPP's default server and the local one; "Custom" is the address typed below
constexpr int k_pro_presets_n = 2;
int pro_preset_index() {   // 0..n-1 a preset, n = Custom
    for (int i = 0; i < k_pro_presets_n; ++i) if (g_pro.server == k_pro_presets[i]) return i;
    return k_pro_presets_n;
}
const int k_pro_channels[4] = {0, 1, 6, 11};

// Text entry for the server / room / peers rows and the cloud fields: the host keyboard types directly; the on-screen keyboard (drawn by
// the settings view) is driven by pad, mouse or touch.
struct Edit {
    bool active = false;
    int field = 0;
    std::string buf;
    int row = 1, col = 0;   // the focused key of the on-screen keyboard
    bool shift = false, symbols = false;
} g_edit;
const char* edit_label() {
    static const char* const n[] = {"Server", "Room", "Direct Peers", "Sync Folder", "WebDAV Address", "WebDAV User", "WebDAV Password", "", "Short title (optional)", "Describe the issue", "Note for the developer (optional)", "Server Address", "Nickname", "Spectator Server", "Recovery Code", "User Name", "Password"};
    if (g_edit.field == 7) { static std::string t; psp_saves::TextAsk a; g_saves.text(&a); t = a.title; return t.c_str(); }
    return n[g_edit.field];
}
size_t edit_max() {
    static const size_t m[] = {63, 31, 127, 255, 255, 63, 63, 400, 100, 1500, 400, 63, 31, 63, 90, 63, 127};
    return m[g_edit.field];
}

// ---- Cloud page: the settings live in the cloud service (cloud.ini); this is the page's working copy ----
psp_cloud_svc::Config g_cloud;
unsigned g_cloud_rev = 0;
void cloud_load() { g_cloud = psp_cloud_svc::config(); }
void cloud_apply() { if (psp_cloud_svc::initialised()) psp_cloud_svc::set_config(g_cloud); }
std::string tail_fit(const std::string& s, size_t n) { return s.size() <= n ? s : "..." + s.substr(s.size() - (n - 3)); }

void net_load() {
    if (g_net_loaded) return;
    g_net_loaded = true;
    const char* m = ENV_HOT("PSPRECOMP_ADHOC_MODE");
    const char* sv = ENV_HOT("PSPRECOMP_ADHOC_SERVER");
    const char* rm = ENV_HOT("PSPRECOMP_ADHOC_ROOM");
    const char* pe = ENV_HOT("PSPRECOMP_ADHOC_PEERS");
    if (m && (m[0] == 'p' || m[0] == 'P')) { g_net_pro = true; g_net_internet = false; }
    else if (m && *m) g_net_internet = !(m[0] == 'l' || m[0] == 'L');
    else if (pe && *pe) g_net_internet = false;
    g_pro = psp_adhoc_pro::settings();
    if (g_pro.mac.empty()) g_pro.mac = psp_adhoc_pro::random_mac();   // like PPSSPP: a random MAC at the first start, kept (saved by net_apply)
    if (sv && *sv) g_net_server = sv;
    if (rm) g_net_room = rm;
    if (pe) g_net_peers = pe;
}
void net_apply() {   // use and remember the Network page's values
    psp_adhoc_configure(g_net_internet, g_net_server.c_str(), g_net_room.c_str(), g_net_peers.c_str());
    g_pro.on = g_net_pro;
    psp_adhoc_pro::set_settings(g_pro);
    save("net_mode", g_net_pro ? "pro" : g_net_internet ? "internet" : "lan");
    save("pro_server", g_pro.server);
    save("pro_builtin", g_pro.builtin ? "1" : "0");
    save("pro_offset", std::to_string(g_pro.offset));
    save("pro_min_timeout", std::to_string(g_pro.min_timeout_ms));
    save("pro_forced_connect", g_pro.forced_first_connect ? "1" : "0");
    save("pro_oriport", g_pro.ori_port ? "1" : "0");
    save("pro_channel", std::to_string(g_pro.channel));
    save("pro_ext", g_pro.ext ? "1" : "0");
    save("pro_nick", g_pro.nick);
    save("pro_mac", g_pro.mac);
    save("net_server", g_net_server);
    save("net_room", g_net_room);
    save("net_peers", g_net_peers);
    g_status_next = 0;
}
std::string g_ext_text;   // field 7
std::string g_rep_title, g_rep_desc;   // fields 8, 9 (Debug > Report an issue)
bool g_rep_dump = true;
bool g_rep_contact = true;   // "Include my names so the developer can contact me" (also used by the automatic desync report: psp_settings_report_contact)
bool g_crash_ask = true;          // settings.ini crash_report_ask: offer a bug report after a crash (default on)
std::string g_crash_note;         // the optional note typed in the crash question (edit field 10)
int g_crash_stage = -1;           // -1 no crash question; 0 asking, 1 sending, 2 sent, 3 not sent
bool g_crash_shown = false;       // the question was shown (or skipped) this run
std::string g_crash_result;       // stage 2 / 3: what to tell the player
std::string g_spec_recover_edit;   // field 14 (Restore With Recovery Code)
std::string g_spec_notice;          // the recovery code shown once after registering (dialog kind 3)
std::string g_spec_link_url;        // the web sign-in link shown in that dialog (kept for its Open On This Device button)
int g_spec_dlg = 0;                 // 1 recovery code, 2 web sign-in link + QR (dialog slot, one Close button)
static void setenv_bg(bool on) {   // the saved choice also lives in the environment (read by psp_rank_notify.cpp)
#ifdef _WIN32
    _putenv_s("PSPRECOMP_SPECTATE_BG", on ? "1" : "0"); psp_env_changed();
#else
    setenv("PSPRECOMP_SPECTATE_BG", on ? "1" : "0", 1);
#endif
}
std::string g_spec_server_edit;   // field 13 (Network > Spectator Server)
std::string g_ach_user, g_ach_pass;   // fields 15, 16 (System > RetroAchievements)
std::string& edit_target() {
    switch (g_edit.field) {
    case 7: return g_ext_text;
    case 8: return g_rep_title;
    case 9: return g_rep_desc;
    case 10: return g_crash_note;
    case 11: return g_pro.server;
    case 12: return g_pro.nick;
    case 13: g_spec_server_edit = psp_spectate_cfg::server(); return g_spec_server_edit;
    case 14: return g_spec_recover_edit;
    case 15: return g_ach_user;
    case 16: return g_ach_pass;
    case 0: return g_net_server;
    case 1: return g_net_room;
    case 2: return g_net_peers;
    case 3: return g_cloud.folder;
    case 4: return g_cloud.webdav_url;
    case 5: return g_cloud.webdav_user;
    default: return g_cloud.webdav_pass;
    }
}
// Settings text fields: the event loop sets SDL_ENABLE_SCREEN_KEYBOARD to 0 (the Steam Deck rule), which on Android also keeps the
// system keyboard (IME) from opening and closing. SDL reads the hint inside Start / StopTextInput, so allow it for these calls only.
static void text_input(bool on) {
#if defined(__ANDROID__)
    SDL_SetHint("SDL_ENABLE_SCREEN_KEYBOARD", "1");
#endif
    if (on) SDL_StartTextInput(); else SDL_StopTextInput();
#if defined(__ANDROID__)
    SDL_SetHint("SDL_ENABLE_SCREEN_KEYBOARD", "0");
#endif
}
void edit_begin(int field) {
    g_edit = Edit{};
    g_edit.active = true;
    g_edit.field = field;
    g_edit.buf = edit_target();
    text_input(true);
    g_dirty = true;
}
void saves_sync(int depth_dir);
void edit_end() {
    const bool ext = g_edit.active && g_edit.field == 7;
    g_edit.active = false; text_input(false); g_dirty = true;
    if (ext) { g_saves.text_done(false, ""); saves_sync(0); }   // cancelled
}
void build_rows();
void enter_sub(int page);
void edit_commit() {
    std::string v = g_edit.buf;
    if (g_edit.field == 7) {   // a Saves page question: hand the text over (paths keep their spaces)
        g_edit.active = false; text_input(false); g_dirty = true;
        g_saves.text_done(true, v);
        saves_sync(1);
        return;
    }
    if (g_edit.field != 16) {   // a password keeps its spaces
        while (!v.empty() && v.back() == ' ') v.pop_back();
        while (!v.empty() && v.front() == ' ') v.erase(v.begin());
    }
    if (g_edit.field == 0 && v.empty()) v = NET_DEFAULT_SERVER;
    if (g_edit.field == 11 && v.empty()) v = "127.0.0.1";
    const int field = g_edit.field;
    edit_target() = v;
    const int fld = g_edit.field;
    edit_end();
    if (field == 11 || field == 12) { net_apply(); build_rows(); }
    else if (fld == 14) { psp_spectate_cfg::recover_async(v); g_spec_recover_edit.clear(); }
    else if (fld == 16) {   // the password goes to the login and nowhere else
        psp_ach::login(g_ach_user, v);
        std::fill(g_ach_pass.begin(), g_ach_pass.end(), '\0'); g_ach_pass.clear();
        g_edit.buf.clear();
        build_rows();
    }
    else if (fld == 15) build_rows();
    else if (fld == 13) { psp_spectate_cfg::set_server(v); save("spectate_server", v); }
    else if (g_edit.field >= 8) {}
    else if (g_edit.field >= 3) cloud_apply();
    else net_apply();
}
void edit_append(char c) {
    if (c < 0x20 || c > 0x7e || g_edit.buf.size() >= edit_max()) return;
    g_edit.buf += c;
    g_dirty = true;
}
void edit_backspace() { if (!g_edit.buf.empty()) { g_edit.buf.pop_back(); g_dirty = true; } }
// The clipboard's text into the field (the Paste key, Ctrl+V): printable ASCII only, line breaks dropped, up to the field's length.
void edit_paste() {
    char* clip = SDL_GetClipboardText();
    if (!clip) return;
    for (const char* q = clip; *q; ++q)
        if (*q != '\r' && *q != '\n') edit_append(*q);
    SDL_free(clip);
    g_dirty = true;
}
// The on-screen keyboard's key `row`, `col` under the current layer (shift / symbols).
void edit_clamp_focus() {
    const auto keys = psp_sddialog::settings_keyboard(g_edit.shift, g_edit.symbols);
    g_edit.row = std::clamp(g_edit.row, 0, int(keys.size()) - 1);
    g_edit.col = std::clamp(g_edit.col, 0, int(keys[size_t(g_edit.row)].size()) - 1);
}
void edit_press(const psp_sddialog::SetKey& k) {
    switch (k.kind) {
    case 0: case 3: edit_append(k.ch); break;
    case 1: if (g_edit.symbols) g_edit.symbols = false; else g_edit.shift = !g_edit.shift; break;   // (in the symbol layer this key is "abc")
    case 2: g_edit.symbols = !g_edit.symbols; g_edit.shift = false; break;
    case 4: edit_backspace(); break;
    case 5: edit_commit(); return;
    case 6: edit_end(); return;
    case 7: edit_paste(); break;
    default: break;
    }
    edit_clamp_focus();
    g_dirty = true;
}
void edit_press_focus() {
    const auto keys = psp_sddialog::settings_keyboard(g_edit.shift, g_edit.symbols);
    edit_clamp_focus();
    edit_press(keys[size_t(g_edit.row)][size_t(g_edit.col)]);
}
// Moves the key focus; vertical moves keep the x position (the bottom row's keys are wider than the others').
void edit_move(int dr, int dc, const psp_sddialog::SetGeom* geom) {
    const auto keys = psp_sddialog::settings_keyboard(g_edit.shift, g_edit.symbols);
    edit_clamp_focus();
    if (dc) {
        const int n = int(keys[size_t(g_edit.row)].size());
        g_edit.col = (g_edit.col + dc + n) % n;
    }
    if (dr) {
        const int nr = int(keys.size());
        float cx = -1.f;
        if (geom && int(geom->keys.size()) == nr) cx = geom->keys[size_t(g_edit.row)][size_t(g_edit.col)].r.x + geom->keys[size_t(g_edit.row)][size_t(g_edit.col)].r.w / 2.f;
        g_edit.row = (g_edit.row + dr + nr) % nr;
        const int n = int(keys[size_t(g_edit.row)].size());
        if (cx >= 0.f && geom) {
            float best = 1e9f;
            for (int i = 0; i < n; ++i) {
                const auto& r = geom->keys[size_t(g_edit.row)][size_t(i)].r;
                const float d = std::fabs(r.x + r.w / 2.f - cx);
                if (d < best) { best = d; g_edit.col = i; }
            }
        } else g_edit.col = std::min(g_edit.col, n - 1);
    }
    g_dirty = true;
}

// ---- Mods: one toggle per mod folder -----------------------------------------------------------------------------------
// A mod folder has a mod.json; "enabled": false in it keeps the mod out of the game. Folders are looked for in
// PSPRECOMP_MODS_SRC (set by run.sh: mods/ in the repository) and the game's mods directory (PSPRECOMP_MODS, else
// <work>/mods). Mods are built in at game start, so a change applies at the next start.
struct ModEntry { std::string dir, name, where, status, key, desc; bool on = true, conflict = false; int roster_line = -1; };   // key: folder (rows of <mods>/.conflicts.txt)   // roster_line >= 0: a line of <mods>/roster.txt or retail_moves.txt (dir = that file)
std::vector<ModEntry> g_mods;
std::vector<size_t> uninstallable();   // below: the mod folders the Uninstall row offers
bool g_restart_pending = false;        // something was changed that only applies at the next start
bool restart_wanted() { return g_restart_pending || g_fg_restart; }
std::string read_text_file(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
size_t json_key_value(const std::string& js, const char* key, size_t from = 0) {   // index of the value after "key":, or npos
    const std::string k = std::string("\"") + key + "\"";
    size_t at = js.find(k, from);
    if (at == std::string::npos) return at;
    at = js.find(':', at + k.size());
    if (at == std::string::npos) return at;
    ++at;
    while (at < js.size() && (js[at] == ' ' || js[at] == '\t' || js[at] == '\n' || js[at] == '\r')) ++at;
    return at;
}
bool mod_json_enabled(const std::string& js) { const size_t v = json_key_value(js, "enabled"); return !(v != std::string::npos && js.compare(v, 5, "false") == 0); }
std::string mod_json_display(const std::string& js) {
    size_t v = json_key_value(js, "display");
    if (v == std::string::npos) v = json_key_value(js, "name");
    if (v == std::string::npos || v >= js.size() || js[v] != '"') return {};
    const size_t e = js.find('"', v + 1);
    return e == std::string::npos ? std::string() : js.substr(v + 1, e - v - 1);
}
std::string mod_json_description(const std::string& js) {   // "description": "..." (\n, \", \\ and \t unescaped), or ""
    const size_t v = json_key_value(js, "description");
    if (v == std::string::npos || v >= js.size() || js[v] != '"') return {};
    std::string out;
    for (size_t i = v + 1; i < js.size() && js[i] != '"'; ++i) {
        if (js[i] == '\\' && i + 1 < js.size()) {
            const char c = js[++i];
            out += c == 'n' ? '\n' : c == 't' ? ' ' : c;
        } else out += js[i];
    }
    return out;
}
void mods_scan(const std::string& root, const char* where) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return;
    std::vector<std::string> names;
    for (const auto& de : fs::directory_iterator(root, ec)) {
        const std::string n = de.path().filename().string();
        if (n.empty() || n[0] == '_' || n[0] == '.') continue;
        if (de.is_directory(ec) && fs::exists(de.path() / "mod.json", ec)) names.push_back(n);
    }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        ModEntry m;
        m.dir = root + "/" + n;
        m.key = n;
        const std::string js = read_text_file(m.dir + "/mod.json");
        m.on = mod_json_enabled(js);
        const std::string disp = mod_json_display(js);
        m.name = disp.empty() ? n : disp;
        m.desc = mod_json_description(js);
        m.where = where;
        // a one-line note the mod's tools leave about its state (e.g. "rebuild the game to finish installing it")
        m.status = read_text_file(m.dir + "/status.txt");
        while (!m.status.empty() && (m.status.back() == '\n' || m.status.back() == '\r')) m.status.pop_back();
        g_mods.push_back(std::move(m));
    }
}
// Extra characters installed into the mods folder (e.g. Playable Chaos) are lines of roster.txt; a line starting "#off# " is switched off.
void mods_scan_roster(const std::string& root) {
    std::ifstream f(root + "/roster.txt");
    std::string line;
    for (int n = 0; std::getline(f, line); ++n) {
        bool on = true;
        std::string spec = line;
        if (spec.compare(0, 6, "#off# ") == 0) { on = false; spec = spec.substr(6); }
        else if (spec.empty() || spec[0] == '#') continue;
        std::istringstream is(spec);
        std::string slot, code, tok, nm;
        if (!(is >> slot >> code) || slot.find_first_not_of("0123456789") != std::string::npos) continue;
        while (is >> tok) if (tok.compare(0, 3, "nm=") == 0) nm = tok.substr(3);
        for (char& ch : nm) if (ch == '_') ch = ' ';
        ModEntry m;
        m.dir = root + "/roster.txt"; m.roster_line = n; m.on = on;
        m.name = nm.empty() ? code : nm;
        m.where = "character";
        m.key = "roster.txt";
        g_mods.push_back(std::move(m));
    }
}
// New moves for retail characters (e.g. Bartz's Dissidia (2008) moves) are lines of retail_moves.txt ("[#off# ]<folder>
// <charId> <ids> nm=<label>", written by the game module's mod build); "#off# " hides them at the next start.
std::vector<std::string> g_moves_folders;    // folders with such a line: their own mod.json row would be a second switch
void mods_scan_moves(const std::string& root) {
    g_moves_folders.clear();
    std::ifstream f(root + "/retail_moves.txt");
    std::string line;
    for (int n = 0; std::getline(f, line); ++n) {
        bool on = true;
        std::string spec = line;
        if (spec.compare(0, 6, "#off# ") == 0) { on = false; spec = spec.substr(6); }
        else if (spec.empty() || spec[0] == '#') continue;
        std::istringstream is(spec);
        std::string folder, tok, nm;
        if (!(is >> folder)) continue;
        while (is >> tok) if (tok.compare(0, 3, "nm=") == 0) nm = tok.substr(3);
        for (char& ch : nm) if (ch == '_') ch = ' ';
        ModEntry m;
        m.dir = root + "/retail_moves.txt"; m.roster_line = n; m.on = on;
        m.name = nm.empty() ? folder : nm;
        m.where = "moves";
        m.key = folder;
        g_moves_folders.push_back(folder);
        g_mods.push_back(std::move(m));
    }
}
void mods_load() {
    g_mods.clear();
    mods_scan_moves(mods_dir_path());
    const size_t moves = g_mods.size();
    if (const char* src = ENV_HOT("PSPRECOMP_MODS_SRC")) mods_scan(src, "mods");
    mods_scan(mods_dir_path(), "the game's mods folder");
    g_mods.erase(std::remove_if(g_mods.begin() + std::ptrdiff_t(moves), g_mods.end(), [](const ModEntry& m) {
        const std::string folder = m.dir.substr(m.dir.find_last_of('/') + 1);
        return std::find(g_moves_folders.begin(), g_moves_folders.end(), folder) != g_moves_folders.end();
    }), g_mods.end());
    mods_scan_roster(mods_dir_path());
    {   // conflicts the game found at its last start (games/dissidia/runtime/hooks_io.cpp): "<key>\t<note>" lines
        std::ifstream cf(mods_dir_path() + "/.conflicts.txt");
        std::string line;
        while (std::getline(cf, line)) {
            const size_t t = line.find('\t');
            if (t == std::string::npos) continue;
            const std::string key = line.substr(0, t), note = line.substr(t + 1);
            for (ModEntry& m : g_mods)
                if (!m.key.empty() && m.key == key && m.on) { m.conflict = true; m.status += (m.status.empty() ? "" : "\n") + note; }
        }
    }
}
bool mod_set_enabled(size_t i, bool on) {
    if (i >= g_mods.size()) return false;
    if (g_mods[i].roster_line >= 0) {   // a roster.txt line: comment it out / back in
        std::vector<std::string> lines;
        { std::ifstream f(g_mods[i].dir); std::string l; while (std::getline(f, l)) lines.push_back(l); }
        std::string& l = lines[size_t(g_mods[i].roster_line) < lines.size() ? size_t(g_mods[i].roster_line) : 0];
        if (size_t(g_mods[i].roster_line) >= lines.size()) return false;
        const bool off = l.compare(0, 6, "#off# ") == 0;
        if (on && off) l = l.substr(6);
        else if (!on && !off) l = "#off# " + l;
        std::ofstream o(g_mods[i].dir, std::ios::trunc);
        if (!o) return false;
        for (const std::string& x : lines) o << x << "\n";
        g_mods[i].on = on;
        g_restart_pending = true;
        std::fprintf(stderr, "[SETTINGS] %s %s %s (next start)\n", g_mods[i].where == "moves" ? "moves" : "character", g_mods[i].name.c_str(), on ? "enabled" : "disabled");
        return true;
    }
    const std::string p = g_mods[i].dir + "/mod.json";
    std::string js = read_text_file(p);
    if (js.empty()) return false;
    const size_t v = json_key_value(js, "enabled");
    if (v != std::string::npos && (js.compare(v, 4, "true") == 0 || js.compare(v, 5, "false") == 0)) js.replace(v, js[v] == 't' ? 4 : 5, on ? "true" : "false");
    else { const size_t b = js.find('{'); if (b == std::string::npos) return false; js.insert(b + 1, std::string("\n  \"enabled\": ") + (on ? "true" : "false") + (js.find('"', b) != std::string::npos ? "," : "")); }
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << js;
    g_mods[i].on = on;
    g_restart_pending = true;
    std::fprintf(stderr, "[SETTINGS] mod %s %s (next start)\n", g_mods[i].dir.c_str(), on ? "enabled" : "disabled");
    return true;
}
// ---- Controls > Controller Layout / Keyboard Controls: remapping (psp_padmap.h) ----
// Press Cross on a row, then the button / key that should do it: a dialog (g_dlg_kind 3) waits for it. The settings menu itself never uses the layouts
// (it reads the raw SDL buttons and keys), the wait ends by itself after k_cap_ms and Esc / Guide / a click on Cancel end it at once: a bad layout cannot
// lock anybody out of the menu.
struct Capture { bool active = false, pad = false; int action = -1; int64_t t0 = 0; std::string guid; int first = -1; } g_cap;   // first: the pad input held, waiting for a second (a pair) or its release
constexpr int64_t k_cap_ms = 8000;
std::string g_pm_note; int64_t g_pm_note_at = 0;   // the last thing the remap did ("Square is now unbound"), shown on the info row for a while
PspPadSubject g_pm_pad;                            // the controller the layout page edits (refreshed while the page is shown)
bool pm_note_fresh() { return !g_pm_note.empty() && now_ms() - g_pm_note_at < 8000; }
std::string pad_short_name(const std::string& n) { return n.size() > 30 ? n.substr(0, 29) + "~" : n; }
std::string option_text(const std::string& help, const std::string& value);
const char* action_help(int a) {
    const uint32_t m = padmap::kActions[a].mask;
    if (m == padmap::CAM) return "Turns the camera back behind you in battle.";
    if (m == padmap::K_R2) return "The development kit's second right shoulder button: only mods use it.";
    if (m == padmap::K_LOCK_L || m == padmap::K_LOCK_R) return "Battle: tap switches the lock that way, holding locks the EX / summon core. Left and right together: nearest enemy.";
    if (m == padmap::K_LOCK_NEAR) return "Battle: tap: locks onto the nearest enemy. Hold: the EX core or summon core that is out.";
    if (m == padmap::K_LOCK_CORE) return "Battle: locks onto the EX core or summon core that is out.";
    if (m == padmap::K_LOCK_LIST) return "Battle: hold for the enemy list (holding L does the same). Up / down picks, let go to lock.";
    if (a >= padmap::kNumBasic) return "Presses both buttons at the same moment.";
    return "";
}
bool is_mod_row(Row r) { return r >= ROW_MOD0; }
// ---- Mods > a game module's page of things in groups (PspModPicks) --------------------------------------------------------
void mod_install_choose(int which);
void build_rows();
void picks_load() {   // the groups and the shown group's items, after anything changed
    g_pick_groups = g_picks.groups ? g_picks.groups() : std::vector<std::string>();
    g_pick_group = std::clamp(g_pick_group, 0, std::max(0, int(g_pick_groups.size()) - 1));
    g_pick_items = g_pick_groups.empty() ? std::vector<PspModPick>() : g_picks.items(size_t(g_pick_group));
    g_pick_del = std::clamp(g_pick_del, 0, std::max(0, int(g_pick_items.size()) - 1));
}
size_t picks_off() {   // how many of all groups are off
    size_t n = 0;
    for (size_t k = 0; k < g_pick_groups.size(); k++) for (const PspModPick& i : g_picks.items(k)) n += !i.on;
    return n;
}
const PspModPick* pick_shown() {   // the one the big view shows: the selected row's, else the group's first
    if (g_pick_items.empty() || g_sel < 0 || g_sel >= int(g_rows.size())) return nullptr;
    const Row r = g_rows[size_t(g_sel)];
    const size_t i = r == ROW_PICK_DEL ? size_t(g_pick_del) : r >= ROW_PICK0 && r <= ROW_PICK_END ? size_t(r - ROW_PICK0) : 0;
    return i < g_pick_items.size() ? &g_pick_items[i] : nullptr;
}
void pick_picture(const std::string& id, psp_sddialog::SetRow* o) {
    static std::map<std::string, std::shared_ptr<const PspModPicture>> read;   // (the rows are rebuilt all the time)
    static std::string group;
    const std::string now = g_pick_groups.empty() ? std::string() : g_pick_groups[size_t(g_pick_group)];
    if (group != now) { group = now; read.clear(); }
    const auto it = read.find(id);
    const std::shared_ptr<const PspModPicture> pic = it != read.end() ? it->second : (read[id] = g_picks.picture ? g_picks.picture(id) : nullptr);
    if (pic && pic->w > 0) { o->pic = std::shared_ptr<const std::vector<uint8_t>>(pic, &pic->rgba); o->pic_w = pic->w; o->pic_h = pic->h; }
}
void pick_row(Row r, psp_sddialog::MenuRow* m) {
    const bool sel = g_sel >= 0 && g_sel < int(g_rows.size()) && g_rows[size_t(g_sel)] == r;
    if (r == ROW_SUB_PICKS) { m->label = g_picks.label; m->help = g_picks.help; return; }
    if (r == ROW_PICK_INSTALL) { m->label = g_picks.install_label; m->help = g_picks.install_help; return; }
    if (r == ROW_PICK_CLEAN) {
        const size_t n = picks_off();
        m->label = "Delete All That Are Off";
        m->value = g_pick_clean_armed ? "Delete " + std::to_string(n) + "?" : std::to_string(n);
        m->help = "Delete all that are off\nConfirm, then Confirm again, deletes the files of every one that is switched off, of all groups, to free the space. To use them again, install the pack again.";
        return;
    }
    if (r == ROW_PICK_GROUP) {
        int on = 0; for (const PspModPick& i : g_pick_items) on += i.on;
        m->label = g_picks.group_label;
        m->value = g_pick_groups.empty() ? "none" : g_pick_groups[size_t(g_pick_group)] + "  " + std::to_string(on) + "/" + std::to_string(g_pick_items.size());
        m->can_dec = m->can_inc = g_pick_groups.size() > 1;
        m->help = std::string(g_picks.group_label) + "\n" + std::to_string(on) + " of " + std::to_string(g_pick_items.size()) + " are on. Left / right: another one.";
        return;
    }
    const size_t i = r == ROW_PICK_DEL ? size_t(g_pick_del) : size_t(r - ROW_PICK0);
    if (i >= g_pick_items.size()) return;
    const PspModPick& p = g_pick_items[i];
    if (r == ROW_PICK_DEL) {
        m->label = "Delete";
        m->value = (g_pick_del_armed ? "Delete " : "") + p.name + (g_pick_del_armed ? "?" : "");
        m->can_dec = m->can_inc = g_pick_items.size() > 1;
        m->help = "Delete\nLeft / right picks one; Confirm, then Confirm again, deletes its files. To use it again, install its pack again.";
        return;
    }
    m->label = p.name; m->value = p.on ? "On" : "Off"; m->can_dec = p.on; m->can_inc = !p.on;
    m->help = p.name + "\n" + (sel && !g_pick_note.empty() ? g_pick_note + "\n" : "") + p.note;
}
void pick_act(Row r, int d) {   // d: left / right; 0: confirm
    g_dirty = true;
    g_pick_note.clear();
    if (r == ROW_SUB_PICKS) { if (!d) { g_pick_del_armed = g_pick_clean_armed = false; enter_sub(PAGE_PICKS); } return; }
    const bool was_armed = std::exchange(g_pick_del_armed, false), clean_armed = std::exchange(g_pick_clean_armed, false);
    if (r == ROW_PICK_INSTALL) {
        for (size_t i = 0; !d && i < g_installers.size(); i++) if (g_installers[i].start == g_picks.install && g_installers[i].pick == 2) { mod_install_choose(int(i)); break; }
        return;
    }
    if (r == ROW_PICK_CLEAN) {
        if (d || !picks_off()) return;
        if (!clean_armed) { g_pick_clean_armed = true; return; }
        for (size_t k = 0; k < g_pick_groups.size(); k++) for (const PspModPick& i : g_picks.items(k)) if (!i.on) g_picks.remove(i.id);
        g_sel_page[page_id()] = g_sel;
        build_rows();
        return;
    }
    if (r == ROW_PICK_GROUP) {
        const int n = int(g_pick_groups.size());
        if (n > 1) { g_pick_group = (g_pick_group + (d ? d : 1) + n) % n; g_pick_del = 0; }
    } else if (r == ROW_PICK_DEL) {
        const int n = int(g_pick_items.size());
        if (n < 1) return;
        if (d) g_pick_del = (g_pick_del + d + n) % n;
        else if (!was_armed) g_pick_del_armed = true;
        else { g_picks.remove(g_pick_items[size_t(g_pick_del)].id); g_restart_pending = true; }
    } else if (const size_t i = size_t(r - ROW_PICK0); i < g_pick_items.size()) {
        const bool on = d ? d > 0 : !g_pick_items[i].on;
        if (on == g_pick_items[i].on) return;
        std::string why;
        if (g_picks.set_on(g_pick_items[i].id, on, &why)) g_restart_pending = true;
        else g_pick_note = why + ".";
    }
    g_sel_page[page_id()] = g_sel;
    build_rows();
}
bool is_modopt_row(Row r) { return r >= ROW_MODOPT0 && r <= ROW_MODOPT_END && size_t(r - ROW_MODOPT0) < g_mod_opts.size(); }
void modopt_set(Row r, bool on) { psp_settings_save_value(g_mod_opts[size_t(r - ROW_MODOPT0)].key, on ? "1" : "0"); }

// ---- Debug > developer options: one row per environment variable (psp_env_options.inc) ----
#include "psp_env_options.inc"
static_assert(EC_COUNT == k_env_cats, "page ids for the developer-options categories");
std::string env_key(const EnvOpt& o) { return std::string("env.") + o.name; }
// The value the variable has / will have: what the menu saved, else what the environment held when the game started.
std::string env_current(const EnvOpt& o) {
    auto it = g_saved.find(env_key(o));
    if (it != g_saved.end()) return it->second;
    const char* e = std::getenv((std::string("PSPRECOMP_") + o.name).c_str());
    return e ? e : "";
}
bool env_is_on(const EnvOpt& o) {
    const std::string v = env_current(o);
    return o.type == 'k' ? v != "0" : (!v.empty() && v != "0");
}
std::vector<std::string> env_presets(const EnvOpt& o) {   // "Default" first (stored as the empty string)
    std::vector<std::string> out{""};
    std::string cur;
    for (const char* c = o.values; ; ++c) {
        if (*c == '|' || !*c) { if (!cur.empty()) out.push_back(cur); cur.clear(); if (!*c) break; }
        else cur += *c;
    }
    return out;
}
std::vector<const EnvOpt*> env_cat_opts(int cat) {
    std::vector<const EnvOpt*> v;
    for (int i = 0; i < k_env_opt_count; ++i) if (k_env_opts[i].cat == cat) v.push_back(&k_env_opts[i]);
    return v;
}
const EnvOpt* env_row_opt(Row r) {   // the variable a row of an open developer-options page stands for
    const int page = page_id();
    if (r < ROW_ENV0 || r > ROW_ENV_END || page < PAGE_ENV0 || page > PAGE_ENV_END) return nullptr;
    const auto v = env_cat_opts(page - PAGE_ENV0);
    const size_t n = size_t(r - ROW_ENV0);
    return n < v.size() ? v[n] : nullptr;
}
void env_set(const EnvOpt& o, const std::string& v) { save(env_key(o).c_str(), v); }
// Left / right (d = +1 / -1) or confirm (wrap = true) on a developer-options row.
void env_change(const EnvOpt& o, int d, bool wrap) {
    if (o.type == 'c') {
        const auto pr = env_presets(o);
        const std::string cur = env_current(o);
        int i = 0;
        for (size_t k = 0; k < pr.size(); ++k) if (pr[k] == cur) i = int(k);
        int n = i + (d > 0 ? 1 : -1);
        if (wrap) n = (n % int(pr.size()) + int(pr.size())) % int(pr.size());
        n = std::clamp(n, 0, int(pr.size()) - 1);
        env_set(o, pr[size_t(n)]);
    } else if (o.type == 'k') env_set(o, d > 0 ? "" : "0");   // on = unset, off = 0
    else env_set(o, d > 0 ? "1" : "");
}

std::vector<psp_sddialog::MenuRow> make_rows() {
    std::vector<psp_sddialog::MenuRow> out;
    char buf[96];
    for (Row r : g_rows) {
        psp_sddialog::MenuRow m;
        if (r >= ROW_KEYMAP0 && r <= ROW_KEYMAP_END) {   // Keyboard Controls page
            const int a = int(r - ROW_KEYMAP0);
            if (a < padmap::kNumActions) {
                m.label = padmap::kActions[a].label;
                m.value = padmap::key_names(a);
                m.help = std::string(padmap::kActions[a].label) + "\nNow: " + m.value + ". Select this, then press the new key. A key already in use swaps places with it. Esc cancels. " + action_help(a);
            }
            out.push_back(std::move(m)); continue;
        }
        if (r >= ROW_PM0 && r <= ROW_PM_END) {   // Controller Layout page
            const int a = int(r - ROW_PM0);
            if (a < padmap::kNumActions) {
                m.label = padmap::kActions[a].label;
                m.value = g_pm_pad.present ? padmap::describe(padmap::layout(g_pm_pad.guid), a, g_pm_pad.style, g_pm_pad.deck, g_pm_pad.sdl_type, g_pm_pad.guid) : "-";
                m.help = std::string(padmap::kActions[a].label) + "\nOn " + g_pm_pad.name + ": " + m.value + ". Select this, then press the new button or trigger. A button already in use swaps places with it. Esc or Guide cancels. " + action_help(a);
            }
            out.push_back(std::move(m)); continue;
        }
        if (r == ROW_PM_INFO || r == ROW_PM_NOPAD || r == ROW_PM_LR || r == ROW_PM_RESET || r == ROW_KM_RESET || r == ROW_KM_FIXED || r == ROW_PADMAP_PAGE) {
            if (r == ROW_PM_INFO) {
                m.label = "Controller";
                m.value = pm_note_fresh() ? g_pm_note : pad_short_name(g_pm_pad.name);
                m.help = "Controller\n" + g_pm_pad.name + " (" + g_pm_pad.ids + (g_pm_pad.type == "UNKNOWN" ? "" : ", " + g_pm_pad.type) + "). This layout is saved for this controller only. To edit another one, press a button on it or pick it in Player 1 Controller.";
            } else if (r == ROW_PM_NOPAD) {
                m.label = "No controller connected";
                m.value = "Connect one, then press a button on it";
                m.help = "No controller\nConnect a controller or switch it on. If the game does not recognise it, send a report with Debug > Report an issue.";
            } else if (r == ROW_PM_LR) {
                m.label = "Swap L1 / R1 and L2 / R2";
                m.value = padmap::lr_swapped(g_pm_pad.guid) ? "On" : "Off"; m.toggle = true;
                m.help = "Swap the shoulder buttons\nOn: for a controller or adapter whose L1 does what L2 should do, and R1 what R2 should do. Saved for this kind of controller only.";
            } else if (r == ROW_PM_RESET) {
                m.label = "Reset to Default";
                m.value = g_pm_pad.present && padmap::layout_is_default(g_pm_pad.guid) ? "Default" : "Changed";
                m.help = "Reset this controller's layout\nPuts every button back to the standard layout: A / B / X / Y = Cross / Circle / Square / Triangle, LB / RB = L / R, LT dodge, RT dash, R3 camera re-center.";
            } else if (r == ROW_KM_RESET) {
                m.label = "Reset to Default";
                m.value = padmap::keys_are_default() ? "Default" : "Changed";
                m.help = "Reset the keyboard\nPuts every key back to the standard layout: arrows, X Z A S, Q W, Space, Tab, D F E V 1 2, C.";
            } else if (r == ROW_KM_FIXED) {
                m.label = "Esc or F1";
                m.value = "Settings menu";
                m.help = "Esc or F1 opens this menu and F11 (or Alt + Enter) switches full screen. These cannot be changed. The menu always uses arrows, X / Enter, Z / Backspace and Q / E.";
            } else {
                m.label = "Controller Layout";
                const PspPadSubject sp = psp_input_layout_pad();
                m.value = sp.present ? pad_short_name(sp.name) : "No controller";
                m.help = "Remap the controller\nChoose what each button and trigger does in the game, including the two-button moves (dodge, dash, EX Mode, summon, assists). Each controller keeps its own layout.";
            }
            out.push_back(std::move(m)); continue;
        }
        if (is_modopt_row(r)) {
            const PspModOption& o = g_mod_opts[size_t(r - ROW_MODOPT0)];
            m.label = o.label;
            m.value = psp_mod_option_on(o) ? "On" : "Off"; m.toggle = true;
            m.help = option_text(std::string(o.label) + "\n" + o.help, m.value) + " Takes effect the next time the game starts.";
            out.push_back(std::move(m));
            continue;
        }
        if (is_mod_row(r)) {
            const size_t i = size_t(r - ROW_MOD0);
            if (i < g_mods.size()) {
                m.label = g_mods[i].name + (g_mods[i].conflict ? "  (conflict)" : "");
                m.value = g_mods[i].on ? "On" : "Off"; m.toggle = true;
                m.help = g_mods[i].name + (g_mods[i].where == "moves" ? "\nNew moves for a character. On: you can equip them in the Abilities menu. Off: they are hidden. Takes effect the next time the game starts."
                    : g_mods[i].roster_line >= 0 ? "\nTurns this extra character on or off. Takes effect the next time the game starts."
                    : g_mods[i].desc.empty() ? "\nTurns this mod on or off. Folder: " + g_mods[i].dir + ". Takes effect the next time the game starts."
                    : "\n" + g_mods[i].desc + "\nTakes effect the next time the game starts.")
                    + (g_mods[i].status.empty() ? std::string() : "\n" + g_mods[i].status);
            }
            out.push_back(std::move(m));
            continue;
        }
        if (const EnvOpt* o = env_row_opt(r)) {
            m.label = o->name;
            if (o->type == 'c') {
                const std::string cur = env_current(*o);
                m.value = cur.empty() ? "Default" : cur;
                const auto pr = env_presets(*o);
                m.can_dec = m.can_inc = pr.size() > 1;
            } else {
                const bool on = env_is_on(*o);
                m.value = on ? "On" : "Off"; m.toggle = true;
                m.can_dec = on; m.can_inc = !on;
            }
            m.help = std::string("PSPRECOMP_") + o->name + "\n" + o->desc + (o->type == 'e' ? " Off by default." : o->type == 'k' ? " On by default." : " Default leaves it to the game.") +
                    " Takes effect the next time the game starts.";
            out.push_back(std::move(m));
            continue;
        }
        if (r >= ROW_SUB_ENV0 && r <= ROW_SUB_ENV_END) {
            const int cat = int(r - ROW_SUB_ENV0);
            if (cat < EC_COUNT) {
                int on = 0, n = 0;
                for (const EnvOpt* o : env_cat_opts(cat)) { ++n; const std::string cur = env_current(*o); if (o->type == 'k' ? cur == "0" : (!cur.empty() && cur != "0")) ++on; }
                m.label = k_env_cat_names[cat];
                m.value = on ? std::to_string(on) + " changed" : std::to_string(n) + " options";
                m.help = std::string(k_env_cat_names[cat]) + "\n" + k_env_cat_help[cat];
            }
            out.push_back(std::move(m));
            continue;
        }
        if (r >= ROW_GRP0 && r <= ROW_GRP_END) {   // a submenu of game toggles
            const size_t k = size_t(r - ROW_GRP0);
            if (k < g_dbg_groups.size()) {
                int on = 0, n = 0;
                for (const PspDebugToggle& t : g_dbg_toggles) if (t.group && g_dbg_groups[k] == t.group) { n++; on += t.get() ? 1 : 0; }
                m.label = g_dbg_groups[k];
                m.value = std::to_string(on) + " of " + std::to_string(n) + " on";
                m.help = g_dbg_groups[k] + "\nThe " + g_dbg_groups[k] + " switches (debug).";
            }
            out.push_back(std::move(m));
            continue;
        }
        if (r == ROW_VIB_PAGE || r == ROW_VIB_RESET || (r >= ROW_VIBEV0 && r <= ROW_VIBEV_END)) {   // Vibration Strength
            if (r == ROW_VIB_PAGE) {
                m.label = "Vibration Strength";
                const int n = psp_rumble_event_count();
                int changed = 0; for (int i = 0; i < n; i++) changed += psp_rumble_event_pct(i) != 100;
                m.value = !n ? "-" : changed ? std::to_string(changed) + " changed" : "All 100%";
                m.help = "Vibration strength per event\nHow strongly each event vibrates, from 0% (off) to 200%. Applies on top of the Vibration level.";
            } else if (r == ROW_VIB_RESET) {
                m.label = "Reset all to 100%";
                m.help = "Reset\nEvery event back to 100%.";
            } else {
                const int i = int(r - ROW_VIBEV0);
                m.label = psp_rumble_event_label(i);
                m.value = std::to_string(psp_rumble_event_pct(i)) + "%";
                m.help = std::string(psp_rumble_event_help(i)) + "\n0% turns it off, 100% is the default, 200% doubles it.";
            }
            out.push_back(std::move(m));
            continue;
        }
        if (r >= ROW_SUB_PICKS && r <= ROW_PICK_END) {
            pick_row(r, &m);
            out.push_back(std::move(m));
            continue;
        }
        if (r == ROW_CREDITS_PAGE || (r >= ROW_CREDIT0 && r <= ROW_CREDIT_END)) {   // System > Credits
            if (r == ROW_CREDITS_PAGE) {
                m.label = "Credits";
                m.help = "Credits\nThe projects and people this game builds on, and their licences.";
            } else if (size_t(r - ROW_CREDIT0) < g_credits.size()) {
                const PspCredit& c = g_credits[size_t(r - ROW_CREDIT0)];
                m.label = c.name;
                m.value = c.by ? c.by : "";
                m.help = c.help ? c.help : "";
            }
            out.push_back(std::move(m));
            continue;
        }
        if (r >= ROW_CHEAT0 && r <= ROW_CHEAT_END) {   // a game's cheat: Cross twice applies it
            const int i = int(r - ROW_CHEAT0);
            if (size_t(i) < g_cheats.size()) {
                m.label = g_cheats[size_t(i)].label;
                m.value = g_cheat_note_row == i ? g_cheat_note : std::string();
                m.help = std::string(g_cheats[size_t(i)].help) + " Your saves are backed up first. The change is written at the next in-game save.";
            }
            out.push_back(std::move(m));
            continue;
        }
        if (r >= ROW_DBG0 && r <= ROW_DBG_END) {   // a game's debug toggle (any number of them)
            const size_t i = size_t(r - ROW_DBG0);
            if (i < g_dbg_toggles.size()) {
                const bool on = g_dbg_toggles[i].get();
                m.label = g_dbg_toggles[i].label;
                m.value = on ? "On" : "Off"; m.toggle = true;
                m.can_dec = on; m.can_inc = !on;
                m.help = g_dbg_toggles[i].help;
            }
            out.push_back(std::move(m));
            continue;
        }
        switch (r) {
        case ROW_SEC_DEV: m.label = "Developer options"; break;
        case ROW_SEC_MODS: m.label = "Installed mods"; break;
        case ROW_MOD_INSTALL: case ROW_MOD_INSTALL + 1: case ROW_MOD_INSTALL + 2: case ROW_MOD_INSTALL + 3: case ROW_MOD_INSTALL + 4: case ROW_MOD_INSTALL_END: {
            const size_t i = size_t(r - ROW_MOD_INSTALL);
            if (i >= g_installers.size()) break;
            const int mem = inst_member(i);
            const PspModInstaller& in = g_installers[size_t(mem)];
            m.label = g_installers[i].group ? g_installers[i].group : in.label ? in.label : "";
            m.value = g_install_busy ? (g_install_cur == mem ? "working..." : "") : g_install_picking && g_install_cur == mem ? "choosing..." : in.variant && g_installers[i].group ? in.variant : "";
            if (g_installers[i].group) { int n = 0; for (size_t k = 0; k < g_installers.size(); k++) if (inst_same_group(i, k)) n++; m.can_dec = m.can_inc = n > 1 && !g_install_busy && !g_install_picking; }
            m.help = std::string(in.help ? in.help : "") +
                    (psp_filedlg::available() || in.pick == 3 ? "" : in.pick == 0 ? std::string("\nNo file picker on this system: put the file in the mods folder (") + mods_dir_path() + ") and choose this again."
                                                                   : std::string("\nNo file picker on this system, so this cannot be chosen here."));
            break;
        }
        case ROW_MOD_UNINSTALL: {
            const std::vector<size_t> v = uninstallable();
            if (g_uninstall_pick >= int(v.size())) g_uninstall_pick = 0;
            m.label = "Uninstall a Mod";
            m.value = v.empty() ? "none" : (g_uninstall_armed ? "Delete " : "") + g_mods[v[size_t(g_uninstall_pick)]].name + (g_uninstall_armed ? "?" : "");
            m.can_dec = m.can_inc = v.size() > 1;
            m.help = "Uninstall a mod\nPick an installed mod folder with left / right, then confirm twice to delete it and everything in it. "
                     "Takes effect the next time the game starts. Loose moves and characters are switched off with their own row instead.";
            break;
        }
        case ROW_MOD_INSTALL_STATUS: {
            const size_t nl = g_install_text.find('\n');
            m.label = g_install_busy ? "Working" : "Result";
            m.value = g_install_text.substr(0, nl);
            m.help = std::string(g_install_busy ? "Working\n" : "Last install\n") + g_install_text;
            break;
        }
        case ROW_MODS_FP: {
            const std::string t = g_mods_info ? g_mods_info() : std::string();
            const size_t nl = t.find('\n');
            m.label = "Game Data ID";
            m.value = t.substr(0, nl);
            m.help = "Game data fingerprint\n" + (nl == std::string::npos ? t : t.substr(nl + 1));
            break;
        }
        case ROW_MODS_NONE:
            m.label = "No mods found";
            m.value = "Add a mod folder to see it here";
            m.help = "No mods\nPut a mod folder (one with a mod.json) in " + mods_dir_path() + ". It then shows up here.";
            break;
        case ROW_DISPLAY: {
            const int dm = display_mode();
            m.label = "Display";
            if (dm == DM_FULL || dm == DM_BORDERLESS) {
                int dw = 0, dh = 0;
                if (win()) SDL_GetWindowSize(win(), &dw, &dh);
                std::snprintf(buf, sizeof buf, "%s  %d x %d", dm == DM_FULL ? "Fullscreen" : "Borderless", dw, dh);
                m.value = buf;
            } else m.value = "Window";
            m.can_dec = dm > DM_WINDOW;    // left: towards Window
            m.can_inc = dm < DM_FULL;                                           // right: towards Fullscreen
            m.help = display_has_borderless()
                ? "Window, borderless or fullscreen\nF11 or Alt+Enter switches fullscreen for this session.\n=Window: a normal window that you can move.\n=Borderless: a window with no border that fills the display, so alt-tabbing is quick.\n=Fullscreen: takes over the screen."
                : "Fullscreen or window\nF11 or Alt+Enter switches for this session.";
            break;
        }
        case ROW_RES: {
            const int i = g_win_sel < 0 || g_win_sel >= int(g_res.size()) ? 0 : g_win_sel;
            const ResOpt& o = g_res[size_t(i)];
            m.label = "Window Size";
            if (o.k == K_DECK) std::snprintf(buf, sizeof buf, "%d x %d (Deck)", o.w, o.h);
            else std::snprintf(buf, sizeof buf, "%d x %d", o.w, o.h);
            m.value = buf;
            int lo = i - 1, hi = i + 1;
            while (lo >= 0 && g_res[size_t(lo)].k < 0) lo--;
            while (hi < int(g_res.size()) && g_res[size_t(hi)].k < 0) hi++;
            m.can_dec = lo >= 0 || o.k < 0;
            m.can_inc = hi < int(g_res.size());
            m.help = is_fixed_size()
                ? "Window size\nUsed when Display is Window: multiples of the PSP's 480 x 272, or the Deck's screen."
                : "Window size\nMultiples of the PSP's 480 x 272, or the Deck's screen (1280 x 800).";
            break;
        }
        case ROW_SCALE: case ROW_SCALE_MENU: {
            const bool menu = r == ROW_SCALE_MENU;
            const float n = menu ? g_rs_menu : g_rs_game;
            const int pw = int(480 * n + 0.5f), ph = int(272 * n + 0.5f);
            m.label = menu ? "Render Scale (Menus)" : "Render Scale (In Game)";
            std::snprintf(buf, sizeof buf, "%gx  %d x %d", n, pw, ph);
            m.value = buf;
            m.can_dec = n > 1;
            m.can_inc = n < float(k_max_rs);
            char hb[256];
            std::snprintf(hb, sizeof hb, "Internal 3D resolution\nCurrently %d x %d (%gx the PSP's 480 x 272). Used %s. Higher is sharper and costs more GPU time. 2x suits most devices; 1.5x saves GPU time on phones and handhelds.", pw, ph, n, menu ? "in the menus and everywhere outside a battle" : "while a battle is running");
            m.help = hb;
            break;
        }
        case ROW_DYNRES: {
            const bool vk = renderer_vulkan_at_start(), on = vk && g_dynres;
            m.label = "Dynamic Resolution";
            m.value = !vk ? "Needs Vulkan" : on ? "On" : "Off"; m.toggle = vk;
            m.can_dec = on; m.can_inc = vk && !on;
            m.help = "Dynamic resolution\nLowers the resolution of a battle in small steps when the graphics chip cannot hold your Battle Frame Cap, and raises it again when there is room. Does not help when the processor is the slow part. With the cap on Unlocked it needs Vertical Sync. Uses extra graphics memory.";
            if (psp_vr::headset()) m.help = "Dynamic resolution\nLowers the resolution of the world in small steps (a fifth at most) when the graphics chip cannot keep up with the refresh rate, and raises it again when it can. The HUD stays sharp. It does not help when the processor is the slow part.";
            break;
        }
        case ROW_WIDE: {
            const bool on = g_pending_wide >= 0 ? g_pending_wide != 0 : ge_draw_widescreen();
            m.label = "Ultrawide";
            if (!on) m.value = "Off";
            else if (g_pending_wide >= 0) m.value = "On";
            else {
                const int w = ge_draw_widescreen_width();
                std::snprintf(buf, sizeof buf, w > 480 ? "On  (%d px wide)" : "On  (window not wider than 16:9)", w);
                m.value = buf;
            }
            m.can_dec = on; m.can_inc = !on;
            m.help = "Ultrawide (PSPRECOMP_WIDESCREEN)\nDraws battles wider to fill a screen wider than 16:9. The HUD keeps its size and backgrounds stretch.";
            break;
        }
        case ROW_FPS: {
            const int i = fps_index();
            m.label = "Battle Frame Cap";
            if (g_fps.rates[i] >= 1000) std::snprintf(buf, sizeof buf, "Unlocked");
            else std::snprintf(buf, sizeof buf, "%d fps", g_fps.rates[i]);
            m.value = buf;
            m.can_dec = i > 0;
            m.can_inc = i + 1 < g_fps.count;
            m.help = "Frame rate (multiples of 30)\nFrames per second in battles; the PSP ran 30. A fight keeps its normal speed while the device draws at least 30."
#ifdef PSPRECOMP_HAVE_FG
                     " Frame Generation can fill up to this number."
#endif
                     " Until you change it, it follows your screen's refresh rate.";
            break;
        }
        case ROW_FRAME_GEN: {
            const int target = frame_gen_target();
            const std::string fill = target < 1000 ? "Fill to " + std::to_string(target) + " fps" : "Fill Missing Frames";
            const std::string names[] = {"Off", fill, "2x", "3x", "4x"};
            const int hz = fg_screen_limited(psp_vsync_wanted() != 0, psp_perfline::present_mode) ? frame_gen_hz() : 0;
            std::string why;
            const bool avail = psp_fg_available(&why);
            const int i = avail ? frame_gen_choice() : 0;
            const bool lsfg = lsfg_chosen(), other = avail && psp_fg_other_generator(), helps = frame_gen_restart_helps();
            m.label = lsfg ? "Frame Generation (LSFG)" : "Frame Generation (MAKO FG)";
            if (i && !lsfg && g_fg_downloading) m.value = "Downloading " + std::to_string(g_fg_pct.load()) + " %";
            else m.value = names[i];
            m.disabled = !avail;
            m.can_dec = avail && i > 0;
            m.can_inc = avail && i < 4;
            if (other) why = helps ? "A lsfg-vk or MAKO layer is active on the game: restart the game first."
                                   : "Another frame generation layer (lsfg-vk or MAKO) is active: turn it off to use this.";
            else if (avail && lsfg && g_ls_known && !g_ls.ok) why = g_ls.why + ".";
            else if (avail) why.clear();
            m.help = m.label + "\n" + (hz > 0 && hz < target && target < 1000 ? "The screen shows at most " + std::to_string(hz) + " fps. " : std::string()) +
                     (why.empty() ? std::string() : why + " ") +
                     "Battles only, never the HUD or menus. Adds about one frame of input delay."
                     "\n=Off: only frames the game drew." + (lsfg ? "" : " The first time you turn it on, a small download is made from the author's page.") +
                     "\n=Fill: only the frames missing up to your Battle Frame Cap are generated."
                     "\n=2x|3x|4x: fewer real frames are drawn and the rest is generated, at 2560x1440 at most." +
                     (lsfg ? "\nLSFG4-VK (GPL-3.0), with your own copy of Lossless Scaling." : "\nMAKO FG by Eugenio Segala, CC BY-NC 4.0, unchanged, for non-commercial use.");
            // the chip says it: "(next start)" in the value cut off the row's name
            if (i && (!renderer_vulkan_at_start() || (other && helps))) m.help += " Takes effect the next time the game starts.";
            break;
        }
        case ROW_FRAME_GEN_ENGINE: {
            const bool lsfg = lsfg_chosen(), avail = psp_fg_available(nullptr);
            m.label = "Frame Generation Engine";
            m.value = lsfg ? "LSFG (Lossless Scaling)" : "MAKO FG";
            m.disabled = !avail;
            m.can_dec = avail && lsfg;
            m.can_inc = avail && !lsfg;
            m.help = "Frame Generation Engine\n=MAKO FG: made by Eugenio Segala, CC BY-NC 4.0. Needs nothing else.\n=LSFG: " + std::string(kLsfgHelp).substr(5);
            break;
        }
        case ROW_FRAME_GEN_DLL:   // Android: the phone has no Steam folder to look in
            m.label = "Lossless.dll";
            m.disabled = !psp_fg_available(nullptr);
            m.value = g_ls_picking ? "choosing..." : g_ls_known && !g_ls.dll.empty() ? (g_ls.ok ? "Version " + g_ls.version : "Cannot be used") : "Choose file";
            m.help = "Lossless.dll\nCopy Lossless.dll from the Lossless Scaling folder of your PC (Steam: Browse local files) to this device, then choose it here. "
                     "The game keeps a copy of its own." + (g_ls_known && !g_ls.ok && !g_ls.dll.empty() ? " " + g_ls.why + "." : std::string());
            break;
        case ROW_FRAME_GEN_QUALITY: {
            const int q = int(frame_gen_quality());
            const bool avail = psp_fg_available(nullptr);
            m.label = "Frame Gen Mode";
            m.value = q == 0 ? "Quality" : q == 2 ? "Performance" : "Balanced";
            m.disabled = !avail;
            m.can_dec = avail && q > 0;
            m.can_inc = avail && q < 2;
            m.help = std::string("Frame Gen Mode\nHow carefully the motion between two frames is searched.") + (lsfg_chosen() ?
                "\n=Quality: follows motion in finer detail and costs more graphics time.\n=Balanced: the default.\n=Performance: costs less and leaves more ghost images around fast movement. With a small picture it saves little." :
#if defined(_WIN32) || defined(__ANDROID__)
                "\n=Quality: the same as Balanced here.\n=Balanced: the default.\n=Performance: a narrower search that costs less graphics time on large pictures.");
#else
                "\n=Quality: searches in every frame and costs more graphics time.\n=Balanced: the default.\n=Performance: searches less often. No saving from it has been measured.");
#endif
            break;
        }
        case ROW_FRAME_GEN_STATUS:
            m.label = "Result";
            m.value = frame_gen_result();
            m.help = "Frame Generation\n" + m.value;
            std::replace(m.help.begin() + 17, m.help.end(), '\n', ' ');   // the toast's two lines, wrapped by the panel here
            if (m.value == psp_fg_refusal() || m.value.rfind("Not installed:", 0) == 0)
                m.value = m.value.substr(0, m.value.find(':'));   // too long for the row: the reason is in the description
            break;
        case ROW_RENDERER: {
            std::string why;
            const bool avail = renderer_vulkan_available(&why);
            const bool vk = renderer_vulkan_choice();
            m.label = "Graphics API";
            m.value = std::string(vk ? "Vulkan" : "OpenGL") + (vk != renderer_vulkan_at_start() ? "  (next start)" : "");
            m.disabled = !avail;
            m.can_dec = avail && vk;
            m.can_inc = avail && !vk;
            m.help = avail ? "Graphics API (PSPRECOMP_RENDERER)\nWhat the game draws with.\n=Vulkan: the default where the GPU supports it. HDR and ray tracing need it.\n=OpenGL: the fallback when Vulkan makes trouble.\nTakes effect the next time the game starts."
                           : "Graphics API: Vulkan unavailable\n" + why + " OpenGL is used.";
            break;
        }
        case ROW_VR_ON: {
            const bool on = vr_on_saved();
            m.label = "VR Headset (Experimental)";
            m.value = std::string(on ? "On" : "Off") + (on != vr_on_at_start() ? "  (next start)" : ""); m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "VR headset (experimental)\nStill in development: expect faults. Play in a VR headset connected to this PC (SteamVR, Meta Quest Link, WiVRn or another OpenXR program). Without one the game runs in its window. Needs Vulkan.";
            if (*psp_vr::headset_missing()) m.help = std::string("VR headset not in use\nReason: ") + psp_vr::headset_missing() + ".";
            break;
        }
        case ROW_VR_COMFORT: {
            static const char* const names[3] = {"Full", "Dark Edges Only", "Off"};
            const int i = vr_comfort_step();
            m.label = "Comfort";
            m.value = names[i];
            m.can_dec = i > 0; m.can_inc = i < 2;
            m.help = "Comfort\nAgainst motion sickness.\n=Full: the edges darken while you are moved, and view 1 does not turn or shake by itself. It follows your fighter in short dark steps.\n=Dark Edges Only: the edges darken while you are moved. View 1 keeps the game camera's turns and shakes.\n=Off: no dark edges, and white flashes at full brightness.";
            break;
        }
        case ROW_VR_HUD_SIZE: {
            const int v = psp_vr::hud_size();
            m.label = "HUD Size";
            m.value = std::to_string(v) + "%";
            m.can_dec = v > 70; m.can_inc = v < 120;
            m.help = "Size of the HUD in a fight\nA bigger HUD also moves outwards, so the middle of the view stays free.";
            break;
        }
        case ROW_VR_HUD_DIST: {
            const int v = psp_vr::hud_distance();
            m.label = "HUD Distance";
            m.value = std::to_string(v) + "%";
            m.can_dec = v > 75; m.can_inc = v < 175;
            m.help = "How far away the HUD of a fight floats\nIt looks as big as before; your eyes focus nearer or further. At 100% the status panels are 1.6 metres away.";
            break;
        }
        case ROW_VR_WIN_W: case ROW_VR_WIN_H: {
            const bool wide = r == ROW_VR_WIN_W; const int v = wide ? psp_vr::window_width() : psp_vr::window_height();
            m.label = wide ? "3D Window Width" : "3D Window Height";
            m.value = std::to_string(v) + "%";
            m.can_dec = v > 50; m.can_inc = v < 200;
            m.help = std::string(wide ? "Width" : "Height") + " of the screen in view 3 and in EX Bursts\nRaise both to make the picture bigger. Raise only one to see more of the arena on that side; nothing is stretched.";
            break;
        }
        case ROW_VR_HUD_AROUND: {
            const bool on = psp_vr::hud_around();
            m.label = "3D Window HUD";
            m.value = on ? "Around the Screen" : "On the Screen";
            m.can_dec = on; m.can_inc = !on;
            m.help = "HUD in view 3 and in EX Bursts\nWhere the HUD is in view 3 and in EX Bursts.\n=Around the Screen: HP, Bravery and gauges hang under the screen, accessories and messages stand above it.\n=On the Screen: where the game has them. HUD Size does not change it.";
            break;
        }
        case ROW_VR_RATE: {
            const int hz = psp_vr::rate();
            m.label = "Refresh Rate";
            const int now = psp_vr::shown_rate();   // the headset may hold another one (battery saver, heat): say so
            m.value = std::to_string(hz) + " Hz" + (now && now != hz ? " (now " + std::to_string(now) + ")" : "");
            m.can_dec = psp_vr::next_rate(hz, -1) != hz; m.can_inc = psp_vr::next_rate(hz, 1) != hz;
            m.help = "Refresh Rate\nPictures the headset shows in a second. Higher is smoother but needs more power. Go lower if fights stutter."
                     + (now && now != hz ? "\nThe headset holds its screen at " + std::to_string(now) + " Hz: turn off Battery Saver in its settings (General > Power), or let it cool down." : std::string());
            break;
        }
        case ROW_VR_FOVEA: {
            static const char* const names[3] = {"Off", "Low", "High"};
            const int v = psp_vr::foveation();
            m.label = "Foveated Rendering";
            m.value = names[v];
            m.can_dec = v > 0; m.can_inc = v < 2;
            m.help = "Foveated Rendering\nDraws the arena, the sky and effects less finely towards the edge of your view, which saves the graphics chip work. Fighters, numbers and the HUD stay sharp. No effect in view 3.\n=High: starts nearer to the middle and saves more.";
            break;
        }
        case ROW_VR_WARP: {
            const bool on = psp_vr::space_warp();
            m.label = "Space Warp";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Space Warp\nThe game draws half of the pictures and the headset works out the others, which leaves time for a sharper picture. Thin edges can shimmer, and controls answer a little later. On by itself from 90 Hz until you choose. Not in view 3.";
            break;
        }
        case ROW_VR_DIRS: {
            const bool on = psp_vr::own_directions();
            m.label = "View 2 Attacks and Dodges";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "View 2 Attacks and Dodges\nWhat the stick means in view 2.\n=On: up attacks towards the enemy and down away from them, wherever you stand. Dodges go where you push as you see it.\n=Off: attacks and dodges both go by where you push as you see it.";
            break;
        }
        case ROW_VR_MENUS: {
            const bool on = psp_vr::menus_3d();
            m.label = "Menus in 3D";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Menus in 3D\nMenus stand in the room in layers, with the text and the hand nearest. Videos stay flat.";
            break;
        }
        case ROW_VR_VIEW: {
            const int v = int(psp_vr::mode());
            m.label = "View";
            m.value = v == 3 ? "3: 3D Window" : v == 2 ? "2: Arena" : "1: Game Camera";
            m.can_dec = v > 1; m.can_inc = v < 3;
            m.help = "View (PSPRECOMP_XR_VIEW)\nEX Bursts are always shown on the floating screen.\n=1: Game Camera: you are where the game's own camera is.\n=2: Arena: you stand behind your fighter, facing the target.\n=3: 3D Window: the game on a floating screen, with depth. The most comfortable.";
            break;
        }
        case ROW_ASTC_GPU: {
            const bool on = astc_gpu_choice();
            m.label = "Compressed Textures on the GPU";
            m.value = std::string(on ? "On" : "Off") + (on != astc_gpu_at_start() ? "  (next start)" : ""); m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Compressed textures on the GPU (PSPRECOMP_TEXPACK_ASTC_GPU)\nKeeps ASTC texture packs compressed on the GPU: much less memory and faster loading. Turn it off only if textures are drawn wrong. Takes effect the next time the game starts.";
            break;
        }
        case ROW_VOLUME: {
            const int v = psp_audio_master_volume();
            m.label = "Master Volume";
            m.value = std::to_string(v) + "%";
            m.can_dec = v > 0; m.can_inc = v < 100;
            m.help = "Master volume\nThe loudness of all game audio. 100% is the original.";
            break;
        }
        case ROW_SPEAKERS: {
            const int s = psp_audio_speakers();
            m.label = "Speakers";
            m.value = s == 6 ? "5.1 Surround" : s == 2 ? "Stereo" : psp_audio_channels() == 6 ? "Auto (5.1)" : "Auto (Stereo)";
            m.can_dec = s != 0; m.can_inc = s != 6;
            m.help = "Speakers\n=Auto: 5.1 surround when the system's sound output is set to 5.1 or more, else stereo.\n=Stereo: always two channels.\n=5.1 Surround: the music plays in front and battle sounds come from where they happen, behind you too. Only for real 5.1 speakers: on others sounds can be lost.";
            break;
        }
        case ROW_REVERB: {
            const bool on = psp_audio_reverb();
            m.label = "Reverb";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Reverb\nThe echo of closed places, such as Pandaemonium or the Phantom Train. Open places have none. Saved.";
            break;
        }
        case ROW_MUTE_BG: {
            const bool on = psp_audio_mute_unfocused();
            m.label = "Mute When Not Focused";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Mute when not focused\nSilences the game while another window has focus.";
            break;
        }
        case ROW_VOICE: {
            const bool jp = voice_jp_choice();
            m.label = "Voice Language";
            m.value = std::string(jp ? "Japanese" : "English") + (jp != voice_at_start() ? "  (next start)" : "");
            m.can_dec = jp;
            m.can_inc = !jp;
            m.help = "Character voices and movie audio\nJapanese needs the voice pack made by tools/jp_audio.py from an undub or Japanese disc. Takes effect the next time the game starts."
                     "\nCredit: Japanese movie audio by VCKing101's method (Dissidia012-pc, MIT).";
            break;
        }
        case ROW_TEXPACK: {
            const int i = texpack_index(), n = int(g_texpacks.size());
            m.label = "Texture Pack";
            const bool later = i == 0 ? texpack_at_start() : (!texpack_at_start() || g_texpacks[size_t(i - 1)].id != texpack_start_id());
            m.value = (i == 0 ? std::string("Off") : g_texpacks[size_t(i - 1)].name) + (later ? "  (next start)" : "");
            m.can_dec = i > 0;
            m.can_inc = i < n;
            m.help = "Texture pack\nWhich installed HD texture pack to use, or Off. Takes effect the next time the game starts."
                     "\nCredit: the HD textures are our own upscales, made with Real-ESRGAN (Xintao Wang et al.).";
            break;
        }
        case ROW_TEXPACK_INSTALL: {
            m.label = "Install a Texture Pack";
            m.value = g_tpi_busy ? std::to_string(g_tpi_pct.load()) + "%" : g_tpi_picking ? "choosing..." : "";
            m.help = "Install a texture pack\nChoose a downloaded PPSSPP-style pack for Dissidia 012 (.zip; on a PC also .7z / .rar with 7-Zip installed). "
                     "It is used from the next start." +
                     (psp_filedlg::available() ? std::string() : "\nNo file picker on this system: put the archive in the mods folder (" + texpack_mods() + ") and choose this again.");
            break;
        }
        case ROW_TEXPACK_DOWNLOAD: {
            m.label = std::string("Download ") + (g_texpack.download_name ? g_texpack.download_name : "the HD textures");
            m.value = g_tpi_busy ? std::to_string(g_tpi_pct.load()) + "%" : "";
            m.help = std::string("Download the HD textures\n") + (g_texpack.download_help ? g_texpack.download_help : "") +
                     " Used from the next start.";
            break;
        }
        case ROW_TEXPACK_INSTALL_STATUS: {
            std::lock_guard<std::mutex> lk(g_tpi_mu);
            const size_t nl = g_tpi_text.find('\n');
            m.label = g_tpi_busy ? "Installing" : "Result";
            m.value = g_tpi_text.substr(0, nl);
            m.help = std::string(g_tpi_busy ? "Installing a texture pack\n" : "Last texture pack install\n") + g_tpi_text;
            break;
        }
        case ROW_TEXPACK_DEL: {
            const std::vector<size_t> v = texpack_deletable();
            if (g_texdel_pick >= int(v.size())) g_texdel_pick = 0;
            m.label = "Delete a Texture Pack";
            m.value = v.empty() ? "none" : (g_texdel_armed ? "Delete " : "") + g_texpacks[v[size_t(g_texdel_pick)]].name + (g_texdel_armed ? "?" : "");
            m.can_dec = m.can_inc = v.size() > 1;
            m.help = "Delete a texture pack\nPick an installed pack with left / right, then confirm twice to delete it. The pack in use "
                     "cannot be deleted: switch to another one and restart first." + (g_texpack_note.empty() ? std::string() : "\n" + g_texpack_note);
            break;
        }
        case ROW_TOUCH: {
            static const char* const names[3] = {"Auto", "On", "Off"};
            const int t = psp_touch_mode();
            m.label = "Touch Controls";
            m.value = names[t];
            m.can_dec = t > 0;
            m.can_inc = t < 2;
            m.help = "On-screen buttons (touch screens)\nThe game's buttons on the touch screen.\n=Auto: shown when you touch the screen, hidden when you press a controller button.\n=On: always shown.\n=Off: never shown.";
            break;
        }
        case ROW_PROMPTS: {
            static const char* const names[6] = {"Automatic", "PSP", "Xbox", "PlayStation", "Nintendo", "Keyboard"};
            const int v = psp_input_prompt_setting() + 1;
            m.label = "Button Prompts";
            m.value = names[std::clamp(v, 0, 5)];
            m.can_dec = v > 0;
            m.can_inc = v < 5;
            m.help = "Button prompts\nWhich buttons the game's prompts show.\n=Automatic: those of the controller or keyboard you used last.\nCredit: symbols drawn by VCKing101's code (Dissidia012-pc, MIT).";
            break;
        }
        case ROW_LR_BUTTONS: {
            const bool t = psp_input_lr_triggers();
            m.label = "L / R Buttons";
            m.value = t ? "Triggers" : "Shoulders";
            m.can_dec = t;
            m.can_inc = !t;
            m.help = "L and R on the controller\n=Shoulders: LB / RB press L and R. The triggers do what Controller Layout shows.\n=Triggers: only LT / RT press L and R.\nCredit: VCKing101's idea (Dissidia012-pc).";
            break;
        }
        case ROW_CHORD: {
            static const char* const names[3] = {"Off", "Short", "Medium"};
            const int v = chord_level();
            m.label = "Two-Button Timing";
            { const int ms = psp_ctrl_chord_ms(); m.value = (ms == 0 || ms == 70 || ms == 110) ? std::string(names[v]) : "Custom (" + std::to_string(ms) + " ms)"; }
            m.can_dec = v > 0;
            m.can_inc = v < 2;
            m.help = "Button chord window\nHolds a face button back for a moment in battle, so that R or L pressed just after it still counts as one move (R + Cross dodge, R + Triangle dash).\n=Off: buttons act at once.\n=Short: 70 ms, the default.\n=Medium: 110 ms.";
            break;
        }
        case ROW_MOUSE_CAM: {
            const bool on = psp_ctrl_mouse_camera();
            m.label = "Mouse Camera";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Mouse camera\nTurns the camera in a fight with the mouse, like the right stick.\n=On: the pointer stays in the window.\n=Off: the mouse is free (default).";
            break;
        }
        case ROW_VIBRATION: {
            static const char* const names[4] = {"Off", "Low", "Medium", "High"};
            const int v = psp_rumble_level();
            m.label = "Vibration";
            m.value = names[v];
            m.can_dec = v > 0;
            m.can_inc = v < 3;
            m.help = "Controller vibration\nRumbles when you are hit, when your Bravery breaks and when you are knocked out. A phone without a rumble controller vibrates itself.";
            break;
        }
        case ROW_P1_PAD: {
            const auto v = p1_choices();
            const int i = p1_index(v);
            m.label = "Player 1 Controller";
            m.value = v[size_t(i)].second;
            m.can_dec = i > 0;
            m.can_inc = i + 1 < int(v.size());
            m.help = "Which controller plays\n=Any Controller: every connected controller plays.\n=Keyboard Only: controllers are ignored.\n=" + m.value + ": only this controller plays.\nCredit: VCKing101's idea (Dissidia012-pc).";
            break;
        }
        case ROW_KEYS_INFO:
            m.label = "Keyboard Controls";
            m.value = padmap::keys_are_default() ? "Standard" : "Custom";
            m.help = "Keyboard controls\nSee and change every key. Two-button moves have one key each: D dodge, F dash, E EX Mode, V summon, 1 Brave assist, 2 HP assist."
                     "\nCredit: VCKing101's idea (Dissidia012-pc).";
            break;
        case ROW_TEST_CTRL:
            m.label = "Test Controls";
            m.help = "Check every button\nShows a PSP that lights each button and the stick as the game reads them, for each player. Leave with Esc, Back, or by holding Start and Select for 2 seconds.";
            break;
        case ROW_TOUCH_DPAD:
            m.label = "D-Pad in Battle";
            m.value = psp_touch_dpad_battle() ? "On" : "Off"; m.toggle = true;
            m.can_dec = psp_touch_dpad_battle(); m.can_inc = !m.can_dec;
            m.help = "On-screen D-pad during a fight\n=Off: hidden while you fight. It comes back in menus and the pause menu.\n=On: always on the screen.";
            break;
        case ROW_TOUCH_EDIT:
            m.label = "Edit Touch Controls";
            m.help = "Touch layout editor\nMove, resize or hide each on-screen control, and add combination buttons such as L+R.";
            break;
        case ROW_UPDATES: {
            const bool on = updates_choice();
            m.label = "Check for Updates";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on;
            m.can_inc = !on;
            m.help = "Update check\nLooks for a new release when you start the game and asks before installing it.";
            break;
        }
        case ROW_NET_MODE: {
            const int mi = g_net_pro ? 2 : g_net_internet ? 0 : 1;
            m.label = "Network";
            m.value = mi == 2 ? "PPSSPP Compatible" : mi == 0 ? "Internet" : "LAN";
            m.can_dec = mi > 0;
            m.can_inc = mi < 2;
            m.help = "Network\n=Internet: play with anyone.\n=LAN: players on your own network or under Direct Peers.\n=PPSSPP Compatible: play with PPSSPP users, without tag team and rollback.\nTakes effect the next time Communications mode starts.\nCredit: after VCKing101's design (Dissidia012-pc).";
            break;
        }
        case ROW_PRO_SERVER: {
            const int pi = pro_preset_index();
            m.label = "PRO Adhoc Server";
            m.value = pi < k_pro_presets_n ? k_pro_presets[pi] : "Custom";
            m.can_dec = pi > 0;
            m.can_inc = pi < k_pro_presets_n;
            m.help = "PRO ad-hoc server\nThe server that lists players and rooms: socom.cc (PPSSPP's default), this computer, or a custom address. Everyone must use the same server and Port Offset. Takes effect the next time Communications mode starts.";
            break;
        }
        case ROW_PRO_ADDR:
            m.label = "Server Address";
            m.value = g_pro.server;
            m.help = "Custom server address\nA host name or IP address, optionally host:port (default port 27312).";
            break;
        case ROW_PRO_BUILTIN: {
            m.label = "Built-in PRO Adhoc Server";
            m.value = g_pro.builtin ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_pro.builtin;
            m.can_inc = !g_pro.builtin;
            m.help = "Host the server yourself\nRuns a PRO ad-hoc server on this computer; the others enter its address as their server. For friends over the internet, forward TCP 27312 and the Port Offset ports. Takes effect the next time Communications mode starts.";
            break;
        }
        case ROW_PRO_STATUS: {
            static std::string t;
            t = g_pro.builtin ? "Built-in server " + psp_adhoc_pro::builtin_server_status() : std::string("Server ") + g_pro.server;
            m.label = "Server Status";
            m.value = t;
            m.help = "Server status\nWhether the built-in server is running and how many players are logged in.";
            break;
        }
        case ROW_PRO_OFFSET:
            m.label = "Port Offset";
            m.value = std::to_string(g_pro.offset);
            m.can_dec = g_pro.offset > 0;
            m.can_inc = g_pro.offset < 60000;
            m.help = "Port offset\nAdded to the game's port numbers (default 10000). Everyone in a session must use the same value. Left / right change it by 100, Cross adds 1000. Takes effect the next time Communications mode starts.";
            break;
        case ROW_PRO_MINTO:
            m.label = "Minimum Timeout";
            m.value = g_pro.min_timeout_ms == 0 ? "Default" : std::to_string(g_pro.min_timeout_ms) + " ms";
            m.can_dec = g_pro.min_timeout_ms > 0;
            m.can_inc = g_pro.min_timeout_ms < 15000;
            m.help = "Minimum timeout\nThe shortest time the game waits for the network. Raise it on a slow connection. Left / right change it by 50 ms.";
            break;
        case ROW_PRO_FORCED:
            m.label = "Forced First Connect";
            m.value = g_pro.forced_first_connect ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_pro.forced_first_connect;
            m.can_inc = !g_pro.forced_first_connect;
            m.help = "Forced first connect\nThe first connection attempt always waits for the other player. Can make connecting faster.";
            break;
        case ROW_PRO_ORI:
            m.label = "UPnP Use Original Port";
            m.value = g_pro.ori_port ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_pro.ori_port;
            m.can_inc = !g_pro.ori_port;
            m.help = "Use the original port\nFor players with a public address.\n=On: the game's own port numbers without the Port Offset, as on a real PSP.\n=Off: the Port Offset everywhere (default).";
            break;
        case ROW_PRO_NICK:
            m.label = "Nickname";
            m.value = g_pro.nick.empty() ? "Player name of the save" : g_pro.nick;
            m.help = "Nickname\nThe name other players see in the server's lobby. Empty uses the player name of your save.";
            break;
        case ROW_PRO_MAC:
            m.label = "MAC Address";
            m.value = g_pro.mac;
            m.help = "MAC address\nIdentifies you on the PRO server and must be unique among the players. Select this for a new random one.";
            break;
        case ROW_PRO_CHAN: {
            int ci = 0;
            for (int i = 0; i < 4; ++i) if (k_pro_channels[i] == g_pro.channel) ci = i;
            m.label = "WLAN Channel";
            m.value = ci == 0 ? "Automatic" : std::to_string(k_pro_channels[ci]);
            m.can_dec = ci > 0;
            m.can_inc = ci < 3;
            m.help = "WLAN channel\nThe ad-hoc channel the game sees. Some games only list rooms on their own channel.";
            break;
        }
        case ROW_PRO_EXT:
            m.label = "Extras (this game only)";
            m.value = g_pro.ext ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_pro.ext;
            m.can_inc = !g_pro.ext;
            m.help = "Extras between two copies of this game\nSync checks, the lower-lag pad link and mod pack sharing.\n=On: every player must run this game.\n=Off: PPSSPP players can join (default).\nTakes effect the next time Communications mode starts.";
            break;
        case ROW_PRO_RELAY:
            m.label = "Packet Relay / Infrastructure";
            m.value = "Not supported yet";
            m.help = "PPSSPP's relay server and infrastructure mode are not supported: players connect directly, so forward the Port Offset ports or use the same network or a VPN. There is no network chat.";
            break;
        case ROW_NET_SERVER:
            m.label = "Server";
            m.value = g_net_server;
            m.help = "Party server\nThe relay server for Internet play: a host name, or host:port.";
            break;
        case ROW_NET_ROOM:
            m.label = "Room";
            m.value = g_net_room.empty() ? "Public" : g_net_room;
            m.help = "Room\nPlayers in the same room see each other. Leave it empty for the public room, or use a name only your friends know.";
            break;
        case ROW_NET_PEERS:
            m.label = "Direct Peers";
            m.value = g_net_peers.empty() ? "None" : g_net_peers;
            m.help = "Direct peers\nExtra addresses to contact directly: host or host:port, separated by commas.";
            break;
        case ROW_NET_DELAY: {
            const int d = psp_netplay_delay_setting();
            m.label = "Network Delay";
            m.value = d == PSP_NETPLAY_AUTO_DELAY ? "Auto" : std::to_string(d) + (d == 1 ? " frame" : " frames");
            m.can_dec = d > PSP_NETPLAY_AUTO_DELAY;
            m.can_inc = d < PSP_NETPLAY_MAX_DELAY;
            m.help = "Network delay for online battles\nDelays your buttons by this many frames so the other player's input has time to arrive. Both players should use the same value. Battles that use rollback ignore it.\n=Auto: picked from the ping at the start of each battle (default).";
            break;
        }
        case ROW_NET_ROLLBACK: {
            const int mode = rollback_setting();
            m.label = "Rollback Netcode";
            m.value = mode == 0 ? "Off" : mode == 2 ? "All modes" : "1-on-1";
            m.can_dec = mode > 0;
            m.can_inc = mode < 2;
            m.help = "Rollback netcode\nHides lag by predicting the other players' buttons. Takes effect the next time the game starts.\n=Off: every battle waits for each player's buttons. A 1-on-1 is then played without it on both sides.\n=1-on-1: for 1-on-1 fights and Group Battle (default).\n=All modes: also for Tag Team and Free-for-all, which can still desync. All players there need the same setting.\nCredit: pad link after VCKing101's design (Dissidia012-pc).";
            break;
        }
        case ROW_NET_STATUS:
            m.label = "Status";
            m.value = g_net_status.empty() ? "..." : g_net_status;
            m.help = "Network status\nWhether the server answers and how many players are in your room. Communications mode starts the connection.";
            break;
        case ROW_NET_UPNP: {
            const bool on = psp_upnp_enabled();
            m.label = "UPnP Port Forward";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on;
            m.can_inc = !on;
            m.help = "UPnP port forwarding\nFor direct play across the internet without the party server. Asks your router to forward the game's port and shows your public address to give to friends. Needs UPnP on in the router.";
            break;
        }
        case ROW_NET_UPNP_STATUS:
            m.label = "UPnP";
            m.value = g_upnp_status.empty() ? "..." : g_upnp_status;
            m.help = "UPnP status\nWhether the router forwards the port, and your public address for friends to put under Direct Peers.";
            break;
        case ROW_NET_PING: {
            const bool on = ge_draw_ping_overlay();
            m.label = "Show Ping";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on;
            m.can_inc = !on;
            m.help = "Show ping\nShows the round trip to the slowest other player, in milliseconds, at the top right while you are online.";
            break;
        }
        case ROW_NET_AUTOSYNC: {
            const bool on = psp_netplay_auto_report();
            m.label = "Report Sync Problems";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on;
            m.can_inc = !on;
            m.help = "Send sync problem logs automatically\nWhen an online match goes out of sync, the game's log, system information and settings are sent to the developer afterwards, and a message tells you. No save data. Your names only if \"Include my names\" is on.";
            break;
        }
        case ROW_DISCORD: {
            const bool on = psp_discord::enabled();
            m.label = "Discord Status";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on;
            m.can_inc = !on;
            m.help = "Discord Rich Presence\nShows the mode, fighters and stage you are playing on your Discord profile. Needs the Discord desktop app running.";
            break;
        }
        case ROW_ACH_ON: {
            const bool on = psp_ach::enabled();
            m.label = "RetroAchievements";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "RetroAchievements\nEarn this game's achievements with your retroachievements.org account (casual mode only). Nothing is sent before you log in.\n=On: they pause in Tag Team, Free-for-all and Training, in online fights with rollback, after a cheat and with code mods.";
            break;
        }
        case ROW_ACH_USER:
            m.label = "User Name";
            m.value = g_ach_user.empty() ? "not set" : tail_fit(g_ach_user, 30);
            m.help = "RetroAchievements user name\nPress Cross to type it, then enter the password below.";
            break;
        case ROW_ACH_PASS:
            m.label = "Password";
            m.value = g_ach_user.empty() ? "enter the user name first" : "enter to log in";
            m.disabled = g_ach_user.empty();
            m.help = "RetroAchievements password\nPress Cross to type it: this logs you in. The password is not saved: the game keeps a login token in retroachievements.key next to settings.ini. With cloud sync on, your other devices are logged in too.";
            break;
        case ROW_ACH_LOGOUT:
            m.label = "Log Out";
            m.help = "Log out of RetroAchievements\nPress Cross: this device forgets the login. Earned achievements stay on your account.";
            break;
        case ROW_ACH_STATUS:
            m.label = "Status";
            m.value = psp_ach::status();
            m.help = "RetroAchievements status\nUnlocks made without a connection are sent when it is back, as long as the game stays open.";
            break;
        case ROW_SPEC_ON: {
            const bool on = psp_spectate_cfg::enabled();
            m.label = "Share My Online Matches";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on;
            m.can_inc = !on;
            m.help = "Share my online matches on the spectator site\nShares the player names, characters, stage and moves of your online matches, so others can watch live or later. Offline matches are never shared.";
            break;
        }
        case ROW_SPEC_NAME: {
            const bool save_name = psp_spectate_cfg::name_mode() == 1;
            m.label = "Name on the Site";
            m.value = save_name ? "Save Name" : "Discord Name";
            m.can_dec = save_name;
            m.can_inc = !save_name;
            m.help = "Name shown on the spectator site\n=Discord Name: your Discord display name while Discord is running, otherwise the save name.\n=Save Name: the player name of your save. Your Discord name is never sent.";
            break;
        }
        case ROW_SPEC_RANK: {
            const int rm = psp_spectate_cfg::rank_mode();
            m.label = "Rank Notifications";
            m.value = rm == 0 ? "Normal" : rm == 1 ? "All Changes" : "Off";
            m.can_dec = rm > 0; m.can_inc = rm < 2;
            m.help = "Rank notifications\nTells you in the menus after a match when your rank on the spectator site changed.\n=Normal: every rank up, and drops only from the top 20.\n=All Changes: every change.\n=Off: never.";
            break;
        }
        case ROW_SPEC_BG: {
            const bool on = psp_rank_bg_on();
            m.label = "Notify Me When the Game Is Closed";
            m.value = psp_rank_bg_status().empty() ? (on ? "On" : "Off") : psp_rank_bg_status();
            m.can_dec = on; m.can_inc = !on;
#if defined(__ANDROID__)
            m.help = "Notify me when the game is closed\nChecks your rank every 15 to 30 minutes in the background and posts a notification when it changes. Asks once for the notification permission. Only the spectator server is contacted.";
#else
            m.help = "Notify me when the game is closed\nA small helper checks your rank at login and every 20 minutes and shows a desktop notification when it changes, but not in Steam Deck Game Mode. It contacts only the spectator server. Turning this off removes it.";
#endif
            break;
        }
        case ROW_SPEC_SERVER:
            m.label = "Spectator Server";
            m.value = psp_spectate_cfg::server().empty() ? "None" : psp_spectate_cfg::server();
            m.help = "Spectator server\nThe spectator site's server: host or host:port. Nothing is shared while it is empty.";
            break;
        case ROW_SPEC_RECOVERY:
            m.label = "Show Recovery Code";
            m.value = psp_spectate_cfg::registration_status();
            m.help = "Recovery code\nShows the code that gets your shared matches back after a reinstall or on another device. Keep it private: anyone with it can take over your identity on the site.";
            break;
        case ROW_SPEC_RESTORE:
            m.label = "Reconnect With Recovery Code";
            m.value = "";
            m.help = "Restore with a recovery code\nType your recovery code to get your shared matches back on this install. You get a new code and the old one stops working.";
            break;
        case ROW_SPEC_DISCORD_LINK:
            m.label = "Link My Discord";
            m.value = psp_spectate_cfg::discord_link_state();
            m.help = "Link my Discord to my matches\nAll your installs count as one player on the spectator site, and you can sign in there with Discord. Sign in once on each install, with a link or QR code. Only your Discord user id is read, and it is stored hashed.";
            break;
        case ROW_SPEC_WEB:
            m.label = "Manage My Matches on the Web";
            m.value = psp_spectate_cfg::web_status();
            m.help = "Manage my matches on the web\nShows a single-use sign-in link and QR code for your own page on the spectator site.";
            break;
        case ROW_SPEC_DELETE:
            m.label = "Delete My Shared Matches";
            m.value = psp_spectate_cfg::delete_status();
            m.help = "Delete my shared matches\nDeletes every match you shared from the spectator site, with its history and replays. Matches shared by other players stay.";
            break;
        case ROW_DISCORD_STATUS:
            m.label = "Discord";
            m.value = g_discord_status.empty() ? "..." : g_discord_status;
            m.help = "Discord connection\nWhether the Discord app was found. You can start it at any time.";
            break;
        case ROW_CLOUD_PROVIDER:
            m.label = "Cloud Sync";
            m.value = psp_cloud_svc::provider_name(g_cloud.provider);
            m.can_dec = g_cloud.provider != psp_cloud_svc::Provider::Off;
            m.can_inc = g_cloud.provider != psp_cloud_svc::Provider::Google;
            m.help = "Keep saves in step between devices\nThe Saves page shows the status and keeps a backup of every save a sync replaced.\n=Folder: a folder another program syncs (Syncthing, OneDrive, a NAS).\n=WebDAV: a server such as Nextcloud.\n=Google Drive: a folder in your Drive.";
            break;
        case ROW_CLOUD_FOLDER:
            m.label = "Sync Folder";
            m.value = g_cloud.folder.empty() ? "not set" : tail_fit(g_cloud.folder, 30);
            m.help = "Folder\nA folder that another program keeps in sync between your devices, or a network share. " + g_cloud.folder;
            break;
        case ROW_CLOUD_URL:
            m.label = "WebDAV Address";
            m.value = g_cloud.webdav_url.empty() ? "not set" : tail_fit(g_cloud.webdav_url, 30);
            m.help = "WebDAV folder address\nThe folder on the server for the saves, e.g. https://cloud.example.com/remote.php/dav/files/me/Dissidia. Its parent folder must exist. " + g_cloud.webdav_url;
            break;
        case ROW_CLOUD_USER:
            m.label = "WebDAV User";
            m.value = g_cloud.webdav_user.empty() ? "not set" : tail_fit(g_cloud.webdav_user, 30);
            m.help = "WebDAV user name\nYour user name on the WebDAV server.";
            break;
        case ROW_CLOUD_PASS:
            m.label = "WebDAV Password";
            m.value = g_cloud.webdav_pass.empty() ? "not set" : "set";
            m.help = "WebDAV password\nFor Nextcloud, create an app password and use that. It is stored in cloud.ini next to settings.ini: keep that file private.";
            break;
        case ROW_CLOUD_GOOGLE: {
            const psp_cloud_svc::Status st = psp_cloud_svc::status();
            m.label = "Google Drive";
            if (st.state == psp_cloud_svc::Status::SigningIn) {
                m.value = st.user_code.empty() ? "contacting..." : st.user_code;
                m.help = "Signing in\n" + st.text + "\nSelect this to cancel.";
            } else if (g_cloud.google_refresh.empty()) {
                m.value = "Sign in...";
                m.help = "Sign in to Google Drive\nA code appears: enter it at google.com/device on your phone or computer. The game can only reach the folder it creates in your Drive.";
            } else {
                m.value = "Signed in";
                m.help = "Signed in to Google Drive\nSelect this to sign out on this device. The saves in your Drive stay.";
            }
            break;
        }
        case ROW_CLOUD_AUTO:
            m.label = "Sync Automatically";
            m.value = g_cloud.auto_sync ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_cloud.auto_sync; m.can_inc = !g_cloud.auto_sync;
            m.help = "Automatic sync\n=On: syncs when the game starts and a few seconds after each save.\n=Off: only with Sync Now.";
            break;
        case ROW_CLOUD_REPLAYS:
            m.label = "Include Replays";
            m.value = g_cloud.replays ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_cloud.replays; m.can_inc = !g_cloud.replays;
            m.help = "Replays\nReplay saves are large; leave this off unless you want them on every device.";
            break;
        case ROW_CLOUD_NOW: {
            const bool busy = psp_cloud_svc::status().state == psp_cloud_svc::Status::Syncing;
            m.label = "Sync Now";
            m.value = busy ? "working..." : "";
            m.help = "Sync now\nUploads changed saves and downloads newer ones.";
            break;
        }
        case ROW_CLOUD_STATUS: {
            const psp_cloud_svc::Status st = psp_cloud_svc::status();
            m.label = "Status";
            if (!psp_cloud_svc::initialised()) {
                m.value = "disabled";
                m.help = "Cloud sync\nCloud sync is switched off for this run (PSPRECOMP_CLOUD=0).";
                break;
            }
            m.value = st.state == psp_cloud_svc::Status::Syncing ? "working..." : st.state == psp_cloud_svc::Status::Error ? "problem" :
                      st.state == psp_cloud_svc::Status::NeedsChoice ? "needs choice" : st.state == psp_cloud_svc::Status::SigningIn ? "signing in" :
                      st.state == psp_cloud_svc::Status::Off ? "off" : "ok";
            m.help = "Cloud sync status\n" + st.text + (st.conflicts ? "\nSome saves changed on two devices: choose which to keep in Settings > Saves." : "");
            break;
        }
        case ROW_CLOUD_CONFLICTS: {
            const int n = psp_cloud_svc::status().conflicts;
            m.label = "Choose which saves to keep";
            m.value = std::to_string(n) + (n == 1 ? " save" : " saves");
            m.help = "Saves changed on two devices\nA save changed here and on another device since the last sync. Opens the Saves page, where you choose which one to keep.";
            break;
        }
        case ROW_GPU: {
            const std::string cur = gpu_choice();
            const std::vector<std::string> ids = gpu_ids(cur);
            std::string nm = "System default";
            int idx = 0;
            for (size_t i = 0; i < ids.size(); i++) if (ids[i] == cur) idx = int(i);
            std::string full;
            if (idx > 0) {   // the same short name the download list shows
                nm = psp_gpu::short_name(cur);
                bool have = false;
                for (auto& in : g_gpu_inst) if (in.id == cur) { have = true; full = "\nChosen: " + in.name + (in.version.empty() ? "" : ", " + in.version); }
                if (!have) nm += " (missing)";
            }
            m.label = "GPU Driver";
            m.value = gpu_trim(nm, 30) + (cur != psp_gpu::selected() ? "  (next start)" : "");
            m.can_dec = idx > 0;
            m.can_inc = idx + 1 < int(ids.size());
            m.help = (psp_gpu::bundled() ? std::string("GPU Driver\nIf one crashes, the game goes back to the headset's own. Takes effect the next time the game starts.\n") + (idx > 0 ? "Turnip: a free driver that comes with this app and does the same work faster." : "System default: the headset's own graphics driver.")
                : std::string() + "GPU driver (PSPRECOMP_GPU_DRIVER)\nThe Vulkan driver the game uses. If one crashes, the game goes back to the system's. Needs Graphics API: Vulkan. Takes effect the next time the game starts.\n" + (idx > 0 ? "A community build: can be faster or add ray tracing, and can also draw wrongly." : "System default: the phone's own driver."))
                + full + (psp_gpu::crashed(cur) ? std::string("\nThis driver crashed or drew a wrong picture last time. Choose it again to retry.") : std::string());
            break;
        }
        case ROW_GPU_GET: {
            const psp_gpu::Status st = psp_gpu::status();
            const std::vector<psp_gpu::Remote> cat = psp_gpu::catalog();
            m.label = "Download Driver";
            const bool busy = st.state == psp_gpu::Status::Busy;
            if (busy) m.value = "working...";
            else if (!psp_gpu::catalog_loaded()) m.value = st.state == psp_gpu::Status::Error ? "Press to retry" : "Press to load the list";
            else if (cat.empty()) m.value = "none found";
            else {
                const int i = std::min(std::max(g_gpu_get_idx, 0), int(cat.size()) - 1);
                bool have = false;
                for (auto& in : psp_gpu::installed()) if (in.id == cat[size_t(i)].id) have = true;
                std::snprintf(buf, sizeof buf, " %.1f MB", double(cat[size_t(i)].size) / 1e6);
                m.value = gpu_trim(cat[size_t(i)].name, 30) + buf + (have ? "  [installed]" : "");
                m.can_dec = i > 0;
                m.can_inc = i + 1 < int(cat.size());
            }
            m.help = "Download a GPU driver\nLeft / right browse the drivers made for this phone's graphics chip. Cross downloads the one shown and selects it for the next start."
                + (cat.empty() ? std::string() : "\nFrom github.com/" + cat[size_t(std::min(std::max(g_gpu_get_idx, 0), int(cat.size()) - 1))].repo)
                + "\nCredit: Mesa, bylaws (libadrenotools)."
                + (st.text.empty() ? std::string() : "\n" + st.text);
            break;
        }
        case ROW_GPU_FILE: {
            const psp_gpu::Status st = psp_gpu::status();
            m.label = "Add From File";
            m.value = g_gpu_picking ? "choosing..." : "Choose file";
            m.disabled = st.state == psp_gpu::Status::Busy;
            m.help = "Add a GPU driver from a file\nChoose a driver package (.zip or .adpkg.zip, as for Dolphin or Winlator) made for this phone's graphics chip. It is selected for the next start. Only use files from people you trust."
                + (st.text.empty() ? std::string() : "\n" + st.text);
            break;
        }
        case ROW_GPU_CMP:
            m.label = "Compare Drivers";
            m.value = g_cmp_dl.on ? "Downloading " + std::to_string(g_cmp_dl.at) + " of " + std::to_string(g_cmp_dl.list.size()) : "Start";
            m.disabled = !g_cmp_dl.on && (psp_gpu::status().state == psp_gpu::Status::Busy || (g_gpu_inst.empty() && psp_gpu::catalog().empty()));
            m.help = "Compare drivers\nPlays the same test battle with the phone's own driver and every installed one, shows how fast each was and offers the best. Can download the newest ones first. "
                     "Uses your graphics quality, without ray tracing. Keep the phone plugged in.";
            break;
        case ROW_GPU_DEL: {
            const std::string cur = gpu_choice();
            m.label = "Delete Driver";
            m.value = cur.empty() ? "" : gpu_trim(cur, 30);
            m.disabled = cur.empty();
            m.help = "Delete the selected driver\nRemoves it from this phone and goes back to the system driver.";
            break;
        }
        case ROW_SUB_HDR: {
            const bool avail = psp_hdr_available(), on = psp_hdr_wanted();
            m.label = "HDR Output";
            m.value = !avail ? "Unavailable" : on ? "On" : "Off";
            m.help = "HDR\nHDR output, highlights, colour, peak brightness and paper white, for HDR displays.";
            break;
        }
        case ROW_SUB_MODINST: {
            m.label = "Install / Remove Mods";
            m.value = g_install_busy ? "working..." : "";
            m.help = "Install / Remove Mods\nInstall a mod, a DLC skin mod, DLC or an ISO patch from a file or folder, or uninstall a mod.";
            break;
        }
        case ROW_SUB_ADV_NET:
            m.label = "Advanced";
            m.help = "Advanced network settings\nSync problem logs, UPnP, the PPSSPP Compatible options and the spectator site's server and recovery code.";
            break;
        case ROW_SUB_ADV_CTRL:
            m.label = "Advanced";
            m.help = "Advanced controller settings\nPlayer 1 controller, L / R on shoulders or triggers, the button chord window and Test Controls.";
            break;
        case ROW_SUB_ADV_GFX:
            m.label = "Advanced";
            m.help = "Advanced graphics settings\nThe graphics API, compressed textures on the GPU, and installing or deleting a texture pack.";
            break;
        case ROW_SUB_ADV_FX:
            m.label = "Advanced";
            m.help = "Advanced effect settings\nEach stage effect with its own level, or off. Quality (Graphics) sets them all at once.";
            break;
        case ROW_QUALITY: {
            m.label = "Quality";
            m.value = quality_name(g_quality);
            if (g_quality == PSP_Q_AUTO) m.value += std::string(" (") + quality_name(quality_level()) + ")";
            if (quality_changed()) m.value += ", custom";
            m.can_dec = g_quality > PSP_Q_AUTO; m.can_inc = g_quality < PSP_Q_ULTRA;
            m.help = std::string("Quality\nSets the resolution, textures, shadows, reflections and stage effects together.")
                     + "\n=Automatic: picks what suits this device, then learns from your fights. It never changes during one."
                       "\n=Battery Saver: effects off and 30 fps, for the longest play time."
                       "\n=Low: 2x resolution and simple stage effects, for older graphics chips."
                       "\n=Medium: up to 3x resolution and light shadows, for handhelds and phones."
                       "\n=High: up to 4x resolution, reflections and ray tracing, for graphics cards."
                       "\n=Ultra: up to 6x resolution and every effect at its highest, for fast graphics cards."
                     + (quality_changed() ? "\nCustom: you changed some of its rows. Choosing a quality again takes that back." : "");
            break;
        }
        case ROW_BENCH: {
            m.label = "Benchmark";
            m.value = psp_vr::headset_wanted() ? "Not in a headset" : "Start";
            m.help = "Benchmark\nStarts the game again in a heavy test scene and tries Low to Ultra there: about a minute, nothing to do. Then shows how fast each one was and which suits this device. "
                     "Nothing changes unless you say so.";
            break;
        }
        case ROW_SUB_RT: {
            static const char* const k_rq[4] = {"Off", "Low", "Medium", "High"};
            const bool avail = psp_rt_available();
            m.label = "Ray Tracing";
            m.value = !avail ? "Unavailable" : std::string("Shadows ") + k_rq[psp_rt_quality()];
            m.help = avail ? "Ray tracing\nShadows and reflections traced against the scene's real geometry. Needs a GPU with ray tracing."
                           : std::string("Ray tracing: unavailable\n") + psp_rt_unavailable_reason();
            break;
        }
        case ROW_SEC_WINDOW: m.label = "Window"; break;
        case ROW_SEC_HUD: m.label = "HUD"; break;
        case ROW_SEC_VR: m.label = "VR (Experimental)"; break;
        case ROW_SEC_PERF: m.label = "Performance"; break;
        case ROW_SEC_QUALITY: m.label = "Image quality"; break;
        case ROW_SEC_AA: m.label = "Edges and sharpness"; break;
        case ROW_SEC_TEX: m.label = "Textures"; break;
        case ROW_SEC_ENGINE: m.label = "Graphics engine"; break;
        case ROW_SEC_COLOUR: m.label = "Colour"; break;
        case ROW_SEC_HDR: m.label = "High dynamic range"; break;
        case ROW_SEC_LIGHT: m.label = "Lighting"; break;
        case ROW_SEC_RT: m.label = "Hardware"; break;
        case ROW_SEC_TOUCH: m.label = "Touch screen"; break;
        case ROW_SEC_PAD: m.label = "Controller"; break;
        case ROW_SEC_KEYBOARD: m.label = "Keyboard"; break;
        case ROW_SEC_KEYS_MOVE: m.label = "Two-button moves and camera"; break;
        case ROW_SEC_KEYS_BASIC: m.label = "Buttons"; break;
        case ROW_SEC_PM_BASIC: m.label = "Buttons"; break;
        case ROW_SEC_PM_EXTRA: m.label = "Two-button moves and camera (triggers can do these)"; break;
        case ROW_SEC_GAME: m.label = "Game"; break;
        case ROW_SEC_SESSION: m.label = "Session"; break;
        case ROW_SEC_REFL: m.label = "Reflections"; break;
        case ROW_SEC_SERVER: m.label = "Connection"; break;
        case ROW_SEC_PRO: m.label = "PPSSPP Compatible"; break;
        case ROW_SEC_DISCORD: m.label = "Discord"; break;
        case ROW_SEC_ACH: m.label = "RetroAchievements"; break;
        case ROW_SEC_SPECTATE: m.label = "Spectator Site"; break;
        case ROW_SEC_SYNC: m.label = "Sync"; break;
        case ROW_SEC_DRIVER: m.label = "Driver"; break;
        case ROW_SEC_CHEATS: m.label = "Cheats"; break;
        case ROW_SUB_PICKS: case ROW_PICK_INSTALL: case ROW_PICK_GROUP: case ROW_PICK_DEL: case ROW_PICK_CLEAN: case ROW_PICK0: case ROW_PICK_END:
        case ROW_COUNT: case ROW_CREDITS_PAGE: case ROW_CREDIT0: case ROW_CREDIT_END: break;   // (credits: handled above)
        case ROW_DBG_CHORD: {
            const int ms = psp_ctrl_chord_ms();
            m.label = "Button Chord Window (ms)";
            m.value = ms <= 0 ? "Off" : std::to_string(ms) + " ms";
            m.can_dec = ms > 0; m.can_inc = ms < 200;
            m.help = "Button chord window, fine (debug)\nThe same setting as Controls > Button Chord Window, in steps of 10 ms from 10 to 200. Default 70 ms.";
            break;
        }
        case ROW_REPORT:
            m.label = "Report an issue";
            m.value = "";
            m.help = "Report an issue\nDescribe a problem and send it to the developers with the game's log, your settings and your device type. It opens a GitHub issue.";
            break;
        case ROW_REP_TITLE:
            m.label = "Short title";
            m.value = g_rep_title.empty() ? "optional" : tail_fit(g_rep_title, 30);
            m.help = "Short title (optional)\nA few words for the issue's title. " + g_rep_title;
            break;
        case ROW_REP_DESC:
            m.label = "What went wrong";
            m.value = g_rep_desc.empty() ? "type here" : tail_fit(g_rep_desc, 30);
            m.help = "Describe the issue\nWhat you did, what you expected and what happened. " + g_rep_desc;
            break;
        case ROW_REP_DUMP:
            m.label = "Include memory dump";
            m.value = g_rep_dump ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_rep_dump; m.can_inc = !g_rep_dump;
            m.help = "Memory dump\nA compressed copy of the game's memory, which shows the developers what the game was doing. It can contain save data and your player name. Left out when too big.";
            break;
        case ROW_REP_CONTACT: {
            m.label = "Include my names";
            const std::string t = psp_report::contact_text(psp_report::contact_lines());
            m.value = g_rep_contact ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_rep_contact; m.can_inc = !g_rep_contact;
            m.help = "Include my names so the developer can contact me\nSent privately to the developer, never shown in the public issue. Would be sent: " + (g_rep_contact ? t : std::string("nothing (off)")) + ".";
            break;
        }
        case ROW_REP_CRASHASK:
            m.label = "Offer a report after a crash";
            m.value = g_crash_ask ? "On" : "Off"; m.toggle = true;
            m.can_dec = g_crash_ask; m.can_inc = !g_crash_ask;
            m.help = "Offer a bug report after a crash\n=On: if the game crashed or froze, the next start asks whether to send a bug report with that run's logs. Nothing is sent unless you say Yes.\n=Off: never asks.";
            break;
        case ROW_REP_FILES: {
            const auto fl = psp_report::preview(g_rep_dump);
            size_t tot = 0;
            std::string names;
            for (const auto& f : fl) { tot += f.size; names += (names.empty() ? "" : ", ") + f.name; }
            m.label = "Files to send";
            m.value = std::to_string(fl.size()) + " files";
            m.help = "Files to send\nYour user name and home folder are replaced by ~. Passwords and cloud sync settings are never included. The issue text and the linked files are public on GitHub.\n" + std::to_string(tot >> 20) + " MB before compression: " + names + ".";
            break;
        }
        case ROW_REP_SEND: {
            const bool busy = psp_report::status().state == psp_report::Status::Working;
            m.label = "Send report";
            m.value = busy ? "sending..." : "";
            m.disabled = busy || g_rep_desc.empty();
            m.help = g_rep_desc.empty() ? "Send report\nDescribe the issue first (What went wrong)." : "Send report\nSends the report. Back leaves without sending.";
            break;
        }
        case ROW_REP_STATUS: {
            const psp_report::Status st = psp_report::status();
            m.label = "Status";
            m.value = st.state == psp_report::Status::Working ? "working..." : st.state == psp_report::Status::Done ? "sent" : "problem";
            m.help = "Report status\n" + st.text + (st.issue_url.empty() ? "" : "\n" + st.issue_url);
            break;
        }
        case ROW_RESET_ALL:
            m.label = "Reset All";
            m.value = "";
            m.help = "Reset all Debug settings\nPuts every setting on this page and in its submenus back to its default.";
            break;
        case ROW_RESET_DEFAULTS:
            m.label = "Reset to Default Settings";
            m.value = "";
            m.help = "Reset to default settings\nPuts every setting back to its default. Saves, mods and texture packs are not touched. Some changes apply at the next start.";
            break;
        case ROW_QUIT:
            m.label = "Quit Game";
            m.help = "Quit\nCloses the game.";
            break;
        case ROW_VSYNC: {
            const int v = psp_vsync_wanted();
            m.label = "Vertical Sync";
            m.value = v == 2 ? "VRR" : v ? "On" : "Off";
            m.can_dec = v > 0; m.can_inc = v < 2;
            m.help = "Vertical sync\n=On: no tearing.\n=VRR: for a FreeSync, G-Sync or HDMI VRR screen, with Display on Fullscreen. Battles stay just under the screen's rate: the lowest delay without tearing.\n=Off: the lowest delay, but the picture can tear.";
            break;
        }
        case ROW_FPS_MENUS: {
            const int i = menu_fps_index();
            m.label = "Menu Frame Cap";
            if (g_fps.rates[i] >= 1000) std::snprintf(buf, sizeof buf, "Unlocked");
            else std::snprintf(buf, sizeof buf, "%d fps", g_fps.rates[i]);
            m.value = buf;
            m.can_dec = i > 0;
            m.can_inc = i + 1 < g_fps.count;
            m.help = "Menu frame cap\nThe highest frame rate of the game's menus. Animations keep their normal speed. Until you change it, it follows your screen's refresh rate. Online menus stay at 30.";
            break;
        }
        case ROW_FPSCOUNT: {
            const bool on = ge_draw_fps_counter();
            m.label = "FPS Counter";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "FPS counter\nShows the frames per second in the top-right corner."
#ifdef PSPRECOMP_HAVE_FG
                     " With Frame Generation on it shows two numbers, as 113 (56): pictures shown a second, and in brackets the ones the game drew itself."
#endif
                     ;
            break;
        }
        case ROW_PERF: {
            const bool on = ge_draw_perf_overlay();
            m.label = "Performance Overlay";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Performance overlay\nFor debugging, in the top-left corner: frame rate and frame times, battle lows, GPU usage, where the frame time goes, render scale and memory use.";
            break;
        }
        case ROW_KEEPLOGS: {
            const bool on = keep_logs_on();
            m.label = "Keep All Logs";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            char sz[48];
            const double mb = double(psp_keeplogs_size()) / (1024.0 * 1024.0);
            std::snprintf(sz, sizeof sz, "%.2f MB", mb);
            m.help = std::string("Keep all logs (debug)\nThe logs folder now holds ") + sz + ".\n=Off: only the logs of the last two runs are kept.\n=On: every run's log is compressed and never deleted automatically.";
            break;
        }
        case ROW_FX: {
            const bool avail = ge_draw_fx_available(), on = ge_draw_fx_shaders();
            m.label = "FX Shaders";
            m.value = !avail ? "Not loaded" : (on ? "On" : "Off");
            m.can_dec = avail && on; m.can_inc = avail && !on;
            m.help = avail ? "Effect shader overrides (mods/fx_shaders)\nOff draws effects the original way. This session only."
                           : "Effect shader overrides (mods/fx_shaders)\nNone loaded at start (no manifest, or PSPRECOMP_FX_SHADERS=0).";
            break;
        }
        case ROW_SYNC: {
            static const char* names[5] = {"Off", "Every batch", "Every list", "Every frame", "Flush only"};
            const int s = ge_draw_sync_mode();
            m.label = "GPU Sync";
            m.value = names[s < 0 || s > 4 ? 0 : s];
            m.can_dec = s > 0; m.can_inc = s < 4;
            m.help = "Flicker test (--ge-sync)\nWaits for the GPU at each step: slower, rules out timing. This session only.";
            break;
        }
        case ROW_WIDE_HUD: {
            const int pos = wide_hud_pos();
            static const char* const names[3] = {"Off", "HP Bars Centred", "On"};
            m.label = "Spread HUD";
            m.value = names[pos];
            m.can_dec = pos > 0; m.can_inc = pos < 2;
            m.help = "Ultrawide HUD layout (PSPRECOMP_WIDE_HUD)\nWhere the HUD is on a wide screen.\n=On: your side moves to the left edge and the opponent's to the right.\n=HP Bars Centred: portraits, HP and Bravery stay in the middle and only the top of the HUD spreads.\n=Off: the whole HUD stays in the middle.";
            break;
        }
        case ROW_WIDE_HUD_AMT: {
            const int v = ge_draw_wide_hud_amount();
            m.label = "Spread Amount";
            m.value = std::to_string(v) + "%";
            m.can_dec = v > 10; m.can_inc = v < 100;
            m.help = "How far Spread HUD moves the HUD's sides (PSPRECOMP_WIDE_HUD_AMOUNT)\n100% puts the HUD's sides at the window's edges. Lower values keep them closer to the middle.";
            break;
        }
        case ROW_FOV: {
            const int v = ge_fov_offset();
            m.label = "Field of View";
            m.value = v == 0 ? "Default" : (v > 0 ? "+" : "") + std::to_string(v) + "\xC2\xB0";
            m.can_dec = v > k_fov_min; m.can_inc = v < k_fov_max;
            m.help = "Field of view (PSPRECOMP_FOV)\nWidens (+) or narrows (-) the 3D camera's view, in degrees. A wider view shows more of the stage and makes the fighters smaller. At large values the HUD and lock-on ring drift a little off the fighters.";
            break;
        }
        case ROW_LOCK_RING: {
            const bool on = ge_draw_lock_ring();
            m.label = "Target Ring";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Target ring (PSPRECOMP_LOCK_RING)\nHow your target is marked.\n=On: a ring that stands in the scene and grows as you get closer.\n=Off: the game's flat crosshair.";
            break;
        }
        case ROW_TALL: {
            const bool on = psp_touch_tall_enabled();
            m.label = "Tall Screen";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Tall screen layout (PSPRECOMP_TALL_SCREEN)\nFor a nearly square screen, such as an opened folding phone. Needs the touch controls.\n=On: the picture fills the screen and the touch controls use their own layout.\n=Off: the 16:9 picture in the middle.";
            break;
        }
        case ROW_SOFT: {
            const bool on = ge_soft_focus();
            m.label = "Soft Focus";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Soft focus (PSPRECOMP_SOFT_FOCUS)\nSome stages blend a blurred copy of the picture over the scene for a dreamy look. Off is sharper.";
            break;
        }
        case ROW_BLOOM: {
            const bool on = ge_draw_bloom();
            m.label = "Bloom";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Bloom (PSPRECOMP_BLOOM)\nThe game's glow around the bright parts of the picture. Off is cleaner and sharper.";
            break;
        }
        case ROW_AA: {
            const int v = psp_post_aa();
            m.label = "Anti-Aliasing";
            m.value = v == POST_AA_SMAA ? "SMAA" : v == POST_AA_FXAA ? "FXAA" : "Off";
            m.can_dec = v > 0; m.can_inc = v < POST_AA_SMAA;
            m.help = "Post-process anti-aliasing (PSPRECOMP_POST_AA)\nSmooths jagged edges.\n=FXAA: cheap, but softens the whole picture.\n=SMAA: keeps textures and the HUD crisp for a little more GPU time.";
            break;
        }
        case ROW_SHARP: {
            const int v = psp_post_sharpen();
            m.label = "Sharpening";
            m.value = v ? "Level " + std::to_string(v) : "Off";
            m.can_dec = v > 0; m.can_inc = v < 4;
            m.help = "Sharpening (PSPRECOMP_SHARPEN)\nSharpens the finished picture, levels 1 to 4. Use it with FXAA to win back crispness. With the FSR 1 upscale filter it sets FSR's own sharpening.";
            break;
        }
        case ROW_BRIGHT: case ROW_CONTRAST: case ROW_SAT: {
            const int v = r == ROW_BRIGHT ? psp_post_brightness() : r == ROW_CONTRAST ? psp_post_contrast() : psp_post_saturation();
            const int lo = r == ROW_SAT ? 0 : 50, hi = r == ROW_SAT ? 200 : 150;
            m.label = r == ROW_BRIGHT ? "Brightness" : r == ROW_CONTRAST ? "Contrast" : "Saturation";
            m.value = v == 100 ? "Default" : std::to_string(v) + "%";
            m.can_dec = v > lo; m.can_inc = v < hi;
            m.help = r == ROW_BRIGHT ? "Brightness (PSPRECOMP_BRIGHTNESS)\nLifts or lowers the midtones without crushing blacks or clipping whites. 100% is the original."
                   : r == ROW_CONTRAST ? "Contrast (PSPRECOMP_CONTRAST)\nSpreads light and dark apart (above 100%) or pulls them together. 100% is the original."
                   : "Saturation (PSPRECOMP_SATURATION)\nColour strength. 110 to 125% suits most modern displays. 100% is the original.";
            break;
        }
        case ROW_HDR: {
            const bool avail = psp_hdr_available(), on = psp_hdr_wanted();
            const int enc = psp_hdr_encoding();
            m.label = "HDR Output";
            m.value = !avail ? "Unavailable" : on ? (enc == 1 ? "On (scRGB)" : enc == 2 ? "On (HDR10)" : enc == 3 ? "On (panel)" : "On (waiting)") : "Off";
            m.disabled = !avail;   // greyed out, the reason is in the description
            m.can_dec = avail && on; m.can_inc = avail && !on;
            m.help = avail ? "HDR output (PSPRECOMP_HDR)\nOn an HDR display, glowing effects (spells, beams, sparks) get brighter than white. Everything else keeps its normal look. Turn on HDR in your system's display settings first (not needed on Android)."
                           : std::string("HDR output: unavailable\n") + (g_psp_hdr.reason ? g_psp_hdr.reason() : "Needs the Vulkan renderer.");
            break;
        }
        case ROW_HDR_GAMUT: {
            static const char* const k_names[5] = {"Off", "Low", "Medium", "High", "Max"};
            const int v = psp_hdr_gamut();
            const bool panel = psp_hdr_encoding() == 3;   // an ordinary SDR window: the screen applies its own colour already
            const bool live = psp_hdr_available() && psp_hdr_wanted() && !panel;
            m.label = "HDR Colour";
            m.value = k_names[v];
            m.disabled = !live;
            m.can_dec = live && v > 0; m.can_inc = live && v < 4;
            m.help = panel ? "This screen's HDR mode keeps its own colours, so HDR colour is not needed." : !live ? "Only applies while HDR Output is on."
                   : "HDR colour (PSPRECOMP_HDR_GAMUT)\nWide-gamut screens (OLED) can show HDR colours drained next to SDR. This stretches the colours towards Display-P3 by the chosen amount. Max goes past it. Off is plain sRGB. Saved.";
            hdr_help(m.help);
            break;
        }
        case ROW_HDR_BOOST: {
            static const char* const k_names[4] = {"Off", "Low", "Medium", "High"};
            const int v = psp_hdr_boost();
            const bool live = psp_hdr_available() && psp_hdr_wanted();
            m.label = "HDR Highlights";
            m.value = k_names[v];
            m.disabled = !live;
            m.can_dec = live && v > 0; m.can_inc = live && v < 3;
            m.help = !live ? "Only applies while HDR Output is on."
                   : "HDR highlights (PSPRECOMP_HDR_BOOST)\nHow far glowing effects rise above normal white, up to the peak brightness. Text, menus and white skies are never lifted. Off shows plain SDR brightness. Saved.";
            hdr_help(m.help);
            break;
        }
        case ROW_HDR_PEAK: case ROW_HDR_PAPER: {
            const bool pk = r == ROW_HDR_PEAK;
            const int v = pk ? psp_hdr_peak() : psp_hdr_paper();
            m.label = pk ? "HDR Peak Brightness" : "HDR Paper White";
            const bool autop = pk ? psp_hdr_peak_auto() : psp_hdr_paper_auto();
            const bool live = psp_hdr_available() && psp_hdr_wanted();
            const bool locked = pk && psp_hdr_encoding() == 3;   // highlights end at the panel's own maximum
            m.value = locked && g_psp_hdr.peak ? std::to_string(g_psp_hdr.peak()) + " nits" : (autop ? "Auto (" : "") + std::to_string(v) + " nits" + (autop ? ")" : "");
            m.disabled = !live || locked;
            m.can_dec = live && !locked && !autop; m.can_inc = live && !locked && (autop || v < (pk ? 4000 : 1000));
            m.help = !live ? "Only applies while HDR Output is on." : locked ? "HDR peak brightness\nWhat this screen reports. The game uses its full brightness for highlights." : pk ? "HDR peak brightness (PSPRECOMP_HDR_PEAK)\nThe brightest level highlights reach, in nits. Auto uses what your display reports. In the test picture, raise it only until the diamond in the middle patch vanishes. Saved."
                   : "HDR paper white (PSPRECOMP_HDR_PAPER)\nHow bright ordinary white (the HUD, menus) is, in nits. Auto follows your system. Raise it in a bright room; higher values leave less room for glowing effects. The left patch of the test picture is this white. Saved.";
            hdr_help(m.help);
            break;
        }
        case ROW_SSAO: case ROW_CONTACT: case ROW_SSR: {
            const bool ao = r == ROW_SSAO, cs = r == ROW_CONTACT;
            const int v = ao ? psp_fx_ssao() : cs ? psp_fx_contact() : psp_fx_ssr();
            m.label = ao ? "Ambient Occlusion" : cs ? "Contact Shadows" : "Reflections";
            static const char* const k_q[4] = {"Off", "Low", "Medium", "High"};
            m.value = k_q[v];
            m.can_dec = v > 0; m.can_inc = v < 3;
            m.help = ao ? "Ambient occlusion, SSAO (PSPRECOMP_SSAO)\nDarkens creases and the ground around characters and objects. Higher levels cost more GPU time. Not for the Steam Deck at a high render scale."
                   : cs ? "Contact shadows (PSPRECOMP_CONTACT_SHADOWS)\nShort shadows from fighters and objects onto the floor and each other. Higher levels cost more GPU time."
                   : "Screen-space reflections (PSPRECOMP_SSR)\nFloors mirror the characters, ruins and sky. Only what is on screen can be reflected. Higher levels cost more GPU time.";
            break;
        }
        case ROW_RELIEF: case ROW_GRASS: case ROW_TREES: case ROW_CRYSTALS: case ROW_MARKS: case ROW_WATER: case ROW_AIR: {
            static const char* const k_q[4] = {"Off", "Low", "Medium", "High"};
            const StageFx& f = *stage_fx(r); const int v = f.level();
            m.label = f.label; m.value = k_q[v]; m.can_dec = v > 0; m.can_inc = v < 3; m.help = f.help;
            break;
        }
        case ROW_RT_SOFT: {
            static const char* const k_names[5] = {"Sharp", "Firm", "Normal", "Soft", "Very Soft"};
            const int v = psp_rt_softness();
            m.label = "Shadow Softness";
            m.value = k_names[v];
            const bool usable = psp_rt_available() && psp_rt_quality() >= 2;
            m.disabled = !usable;
            m.can_dec = usable; m.can_inc = usable;   // loops
            m.help = !psp_rt_available() ? std::string("Shadow softness: unavailable\n") + psp_rt_unavailable_reason()
                   : psp_rt_quality() < 2 ? "Shadow softness: needs Ray-Traced Shadows set to Medium or High."
                   : "Shadow softness (PSPRECOMP_RT_SOFT)\nHow wide the light is for ray-traced shadows. A wider light gives softer edges.\n=Sharp: almost a point light.\n=Firm: the default.";
            break;
        }
        case ROW_RT: {
            const bool avail = psp_rt_available();
            const int v = avail ? psp_rt_quality() : 0;
            m.label = "Ray-Traced Shadows";
            static const char* const k_rq[4] = {"Off", "Low", "Medium", "High"};
            m.value = k_rq[v];
            m.disabled = !avail;
            m.can_dec = v > 0; m.can_inc = avail && v < 3;
            m.help = avail ? "Ray-traced shadows (PSPRECOMP_VK_RT)\nShadows traced against the scene's real geometry, so objects shadow each other and the stage. Replaces Contact Shadows.\n=Low: hard edges.\n=Medium: soft edges, more GPU time.\n=High: soft edges, the most GPU time."
                           : std::string("Ray-traced shadows: unavailable\n") + psp_rt_unavailable_reason();
            break;
        }
        case ROW_RT_REFL: {
            const bool avail = psp_rt_available();
            const int v = avail ? psp_rt_refl_quality() : 0;
            m.label = "Ray-Traced Reflections";
            static const char* const k_rrq[4] = {"Off", "Low", "Medium", "High"};
            m.value = k_rrq[v];
            m.disabled = !avail;
            m.can_dec = v > 0; m.can_inc = avail && v < 3;
            m.help = avail ? "Ray-traced reflections (PSPRECOMP_VK_RT_REFL)\nFloors mirror the whole scene, including what is off screen or behind a fighter. Replaces Reflections.\n=Low: solid geometry only.\n=Medium: spells and beams too (see Effect Reflections).\n=High: spells and beams too, with smooth edges. Costs the most GPU time."
                           : std::string("Ray-traced reflections: unavailable\n") + psp_rt_unavailable_reason();
            break;
        }
        case ROW_RT_CHAR: {
            const bool usable = psp_rt_available() && psp_rt_quality() > 0;
            m.label = "Character Shadows";
            static const char* const names[3] = {"Off", "Soft", "Sharp"};
            m.value = names[psp_rt_char_shadows()];
            m.disabled = !usable;
            m.can_dec = usable && psp_rt_char_shadows() > 0;
            m.can_inc = usable && psp_rt_char_shadows() < 2;
            m.help = !psp_rt_available() ? std::string("Character shadows: unavailable\n") + psp_rt_unavailable_reason()
                   : psp_rt_quality() == 0 ? "Character shadows: needs Ray-Traced Shadows on."
                   : "Character shadows (PSPRECOMP_RT_CHAR_SHADOWS)\nRay-traced shadows on the fighters.\n=Off: none. The fighters keep the shading of their textures.\n=Soft: the stage's shadows fall on them and their own body shades them lightly.\n=Sharp: hard shadows, exactly like the stage.";
            break;
        }
        case ROW_RT_REFL_FX: {
            const bool usable = psp_rt_available() && psp_rt_refl_quality() >= 2;
            m.label = "Effect Reflections";
            m.value = psp_rt_refl_fx_enabled() ? "On" : "Off"; m.toggle = true;
            m.disabled = !usable;
            m.can_dec = m.can_inc = usable;
            m.help = !psp_rt_available() ? std::string("Effect reflections: unavailable\n") + psp_rt_unavailable_reason()
                   : psp_rt_refl_quality() < 2 ? "Effect reflections: needs Ray-Traced Reflections set to Medium or High."
                   : "Effect reflections (PSPRECOMP_RT_REFL_FX)\nSpells, beams and other glowing effects also show in ray-traced floor reflections. Can lag when many effects are on screen at once: turn it off if that happens.";
            break;
        }
        case ROW_ANISO: {
            const int v = ge_texture_aniso();
            m.label = "Anisotropic Filtering";
            m.value = v > 1 ? std::to_string(v) + "x" : "Off";
            m.can_dec = v > 1; m.can_inc = v < 16;
            m.help = "Anisotropic filtering (PSPRECOMP_ANISO)\nKeeps textures sharp at a slant, such as stage floors. Costs a little load time and video memory.";
            break;
        }
        case ROW_HUD_SCALE: {
            const int v = ge_draw_hud_scale();
            m.label = "HUD Resolution";
            m.value = v <= 0 ? std::string("Same as 3D") : v >= 100 ? std::string("Full") : std::to_string(v) + "%";
            m.can_dec = v > 0; m.can_inc = v < 100;
            m.help = "HUD resolution (PSPRECOMP_HUD_SCALE)\nHow sharp the text, numbers and gauges of a fight are when the 3D is drawn smaller than the window.\n=Full: as sharp as the window.\n=50%|75%: a little softer, and costs less.\n=Same as 3D: the fastest, and blurry at a low Render Scale.";
            break;
        }
        case ROW_UPSCALE: {
            static const char* const names[4] = {"Bilinear", "Sharp Bilinear", "Bicubic", "FSR 1"};
            const int v = psp_post_upscale();
            m.label = "Upscale Filter";
            m.value = names[v];
            m.can_dec = v > 0; m.can_inc = v < 3;
            m.help = "Upscale filter (PSPRECOMP_UPSCALE)\nHow the picture is stretched to the window.\n=Bilinear: plain and cheap.\n=Sharp Bilinear: keeps pixels crisp.\n=Bicubic: smoother.\n=FSR 1: upscales and sharpens. Works best with Render Scale 2x or more.";
            break;
        }
        case ROW_FSR_SHARP: {
            const int v = fsr_level();
            m.label = "FSR Sharpening";
            m.value = v ? std::string("Level ") + std::to_string(v) : "Off";
            m.can_dec = v > 0; m.can_inc = v < 4;
            m.help = "FSR sharpening pass (PSPRECOMP_FSR_SHARPNESS)\nThe sharpening that follows the FSR 1 upscale. Level 1 is faint, 4 is the strongest and can ring around text.";
            break;
        }
        case ROW_GLOWSOFT: {
            const bool on = ge_draw_fb_prefilter();
            m.label = "Glow Softening";
            m.value = ge_draw_render_scale() > 1 ? (on ? "On" : "Off") : "On  (render scale 1x: no effect)"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Ghost test (PSPRECOMP_FB_PREFILTER)\nAt render scale above 1, the glow passes sample the picture through its mipmaps. Flip it while looking at a ghost. This session only.";
            break;
        }
        case ROW_GLOWPASS: {
            const bool on = ge_draw_fb_snapshot();
            m.label = "Glow Passes";
            m.value = on ? "On" : "Off"; m.toggle = true;
            m.can_dec = on; m.can_inc = !on;
            m.help = "Ghost test (PSPRECOMP_GE_FEEDBACK)\nOff skips the passes that read the picture they draw into (the glow). If the ghost goes, it comes from there. This session only.";
            break;
        }
        case ROW_FXL_INT: case ROW_FXL_RAD: {
            const int w = r == ROW_FXL_RAD ? 1 : 0;
            const float v = psp_fx_light_scale(w);
            m.label = w ? "Effect Light Reach" : "Effect Light Brightness";
            std::snprintf(buf, sizeof buf, "x%.2f", v);
            m.value = buf;
            m.can_dec = v > 0.f; m.can_inc = v < 8.f;
            m.help = w ? "Effect lights (debug)\nHow far the light from glowing attack effects reaches. Default x1.5. Needs Ray-Traced Shadows."
                       : "Effect lights (debug)\nHow bright the light from glowing attack effects is. x0 is off, default x2.5. Needs Ray-Traced Shadows.";
            break;
        }
        case ROW_RING: {
            const int cur = ge_draw_ring_mode(), nx = g_ring_next >= 0 ? g_ring_next : cur;
            m.label = "Vertex Upload";
            std::snprintf(buf, sizeof buf, "%s%s", nx ? "Map" : "Sub", nx != cur ? "  (next launch)" : "");
            m.value = buf;
            m.can_dec = nx == 1; m.can_inc = nx == 0;
            m.help = "Flicker test (PSPRECOMP_GE_RING)\nHow vertices reach the GPU. Applies when the game next starts.";
            break;
        }
        }
        out.push_back(std::move(m));
    }
    return out;
}

// ---- the rows as the settings view draws them ----------------------------------------------------------------------
// Rows with a number of discrete positions are drawn as sliders (and can be dragged): steps / current position.
bool slider_of(Row r, int* steps, int* cur) {
    auto lin = [&](int lo, int hi, int step, int v) { *steps = (hi - lo) / step + 1; *cur = std::clamp((v - lo) / step, 0, *steps - 1); return true; };
    switch (r) {
    case ROW_FOV: return lin(k_fov_min, k_fov_max, 5, ge_fov_offset());
    case ROW_VR_HUD_SIZE: return lin(70, 120, 10, psp_vr::hud_size());
    case ROW_VR_WIN_W: return lin(50, 200, 10, psp_vr::window_width());
    case ROW_VR_WIN_H: return lin(50, 200, 10, psp_vr::window_height());
    case ROW_VR_HUD_DIST: return lin(75, 175, 25, psp_vr::hud_distance());
    case ROW_WIDE_HUD_AMT: return lin(10, 100, 10, ge_draw_wide_hud_amount());
    case ROW_VOLUME: return lin(0, 100, 5, psp_audio_master_volume());
    case ROW_BRIGHT: return lin(50, 150, 5, psp_post_brightness());
    case ROW_CONTRAST: return lin(50, 150, 5, psp_post_contrast());
    case ROW_SAT: return lin(0, 200, 5, psp_post_saturation());
    case ROW_HDR_PEAK: return lin(300, 4000, 100, psp_hdr_peak_auto() ? 300 : psp_hdr_peak());   // the first step is Auto
    case ROW_HDR_PAPER: return lin(70, 1000, 10, psp_hdr_paper_auto() ? 70 : psp_hdr_paper());
    case ROW_ANISO: {
        static const int lv[5] = {1, 2, 4, 8, 16};
        *steps = 5; *cur = 0;
        for (int i = 0; i < 5; ++i) if (lv[i] <= ge_texture_aniso()) *cur = i;
        return true;
    }
    case ROW_SHARP: *steps = 5; *cur = std::clamp(psp_post_sharpen(), 0, 4); return true;
    case ROW_AA: *steps = 3; *cur = std::clamp(psp_post_aa(), 0, 2); return true;
    case ROW_SSAO: *steps = 4; *cur = std::clamp(psp_fx_ssao(), 0, 3); return true;
    case ROW_RELIEF: case ROW_GRASS: case ROW_TREES: case ROW_CRYSTALS: case ROW_MARKS: case ROW_WATER: case ROW_AIR: *steps = 4; *cur = stage_fx(r)->level(); return true;
    case ROW_CONTACT: *steps = 4; *cur = std::clamp(psp_fx_contact(), 0, 3); return true;
    case ROW_SSR: *steps = 4; *cur = std::clamp(psp_fx_ssr(), 0, 3); return true;
    case ROW_RT: *steps = 4; *cur = psp_rt_available() ? std::clamp(psp_rt_quality(), 0, 3) : 0; return true;
    case ROW_RT_REFL: *steps = 4; *cur = psp_rt_available() ? std::clamp(psp_rt_refl_quality(), 0, 3) : 0; return true;
    case ROW_HDR_BOOST: *steps = 4; *cur = std::clamp(psp_hdr_boost(), 0, 3); return true;
    case ROW_HDR_GAMUT: *steps = 5; *cur = std::clamp(psp_hdr_gamut(), 0, 4); return true;
    case ROW_FSR_SHARP: *steps = 5; *cur = fsr_level(); return true;
    case ROW_FPS: if (g_fps.get && g_fps.count > 1) { *steps = g_fps.count; *cur = fps_index(); return true; } return false;
    case ROW_FPS_MENUS: if (g_fps.menu_get && g_fps.count > 1) { *steps = g_fps.count; *cur = menu_fps_index(); return true; } return false;
    case ROW_SYNC: *steps = 5; *cur = std::clamp(ge_draw_sync_mode(), 0, 4); return true;
    case ROW_TOUCH: *steps = 3; *cur = std::clamp(psp_touch_mode(), 0, 2); return true;
    case ROW_CHORD: *steps = 3; *cur = chord_level(); return true;
    case ROW_VIBRATION: *steps = 4; *cur = psp_rumble_level(); return true;
    case ROW_VIBEV0: case ROW_VIBEV0 + 1: case ROW_VIBEV0 + 2: case ROW_VIBEV0 + 3: case ROW_VIBEV0 + 4: case ROW_VIBEV0 + 5: case ROW_VIBEV0 + 6: case ROW_VIBEV0 + 7:
    case ROW_VIBEV0 + 8: case ROW_VIBEV0 + 9: case ROW_VIBEV0 + 10: case ROW_VIBEV0 + 11: case ROW_VIBEV0 + 12: case ROW_VIBEV0 + 13: case ROW_VIBEV0 + 14: case ROW_VIBEV_END:
        *steps = 21; *cur = std::clamp(psp_rumble_event_pct(int(r - ROW_VIBEV0)) / 10, 0, 20); return true;
    default: return false;
    }
}
psp_sddialog::SetKind row_kind(Row r) {
    using K = psp_sddialog::SetKind;
    if (is_ext_row(r)) { const auto& v = g_saves.rows(); const size_t i = size_t(r - ROW_EXT0); return i < v.size() ? v[i].kind : K::Info; }
    if (r == ROW_CLOUD_CONFLICTS || r == ROW_KEYS_INFO || r == ROW_PADMAP_PAGE || r == ROW_VIB_PAGE || r == ROW_CREDITS_PAGE) return K::Submenu;
    if (r >= ROW_PICK0 && r <= ROW_PICK_END) return K::Toggle;
    if (r == ROW_SUB_PICKS) return K::Submenu;
    if (r == ROW_PICK_GROUP) return K::Choice;
    if (r == ROW_PICK_DEL || r == ROW_PICK_CLEAN) return K::Danger;
    if (r == ROW_PICK_INSTALL) return K::Action;
    if (r >= ROW_CREDIT0 && r <= ROW_CREDIT_END) return K::Info;
    if (r == ROW_VIB_RESET) return K::Action;
    if (r >= ROW_KEYMAP0 && r <= ROW_KEYMAP_END) return K::Action;
    if (r >= ROW_PM0 && r <= ROW_PM_END) return K::Action;
    if (r == ROW_PM_LR || r == ROW_PM_RESET || r == ROW_KM_RESET) return K::Action;
    if (r == ROW_PM_INFO || r == ROW_PM_NOPAD || r == ROW_KM_FIXED) return K::Info;
    if (is_mod_row(r)) return K::Toggle;
    if (r >= ROW_SUB_ENV0 && r <= ROW_SUB_ENV_END) return K::Submenu;
    if (const EnvOpt* o = env_row_opt(r)) return o->type == 'c' ? K::Choice : K::Toggle;
    if (r >= ROW_DBG0 && r <= ROW_DBG_END) return K::Toggle;
    if (r >= ROW_CHEAT0 && r <= ROW_CHEAT_END) return K::Action;
    if (r >= ROW_GRP0 && r <= ROW_GRP_END) return K::Submenu;
    if (r == ROW_RESET_ALL || r == ROW_RESET_DEFAULTS || r == ROW_REP_SEND || r == ROW_BENCH) return K::Action;
    if (r == ROW_REPORT) return K::Submenu;
    if (r == ROW_REP_TITLE || r == ROW_REP_DESC) return K::Text;
    if (r == ROW_REP_FILES || r == ROW_REP_STATUS) return K::Info;
    if (r == ROW_REP_DUMP || r == ROW_REP_CONTACT || r == ROW_REP_CRASHASK) return K::Choice;
    if (r == ROW_DBG_CHORD) return K::Choice;
    if (r >= ROW_MOD_INSTALL && r <= ROW_MOD_INSTALL_END && size_t(r - ROW_MOD_INSTALL) < g_installers.size() && g_installers[size_t(r - ROW_MOD_INSTALL)].group) return K::Choice;   // (left / right picks the source, Confirm installs)
    switch (r) {
    case ROW_RT_REFL_FX:
    case ROW_DYNRES: case ROW_FPSCOUNT: case ROW_MOUSE_CAM: case ROW_TOUCH_DPAD: case ROW_VSYNC: case ROW_WIDE: case ROW_WIDE_HUD: case ROW_TALL: case ROW_LOCK_RING: case ROW_SOFT: case ROW_BLOOM: case ROW_REVERB: case ROW_MUTE_BG: case ROW_UPDATES: case ROW_NET_UPNP: case ROW_NET_ROLLBACK: case ROW_NET_PING: case ROW_NET_AUTOSYNC: case ROW_DISCORD: case ROW_ACH_ON: case ROW_SPEC_ON: case ROW_SPEC_NAME: case ROW_SPEC_RANK: case ROW_SPEC_BG: case ROW_HDR: case ROW_CLOUD_AUTO:
    case ROW_ASTC_GPU: case ROW_CLOUD_REPLAYS: case ROW_PERF: case ROW_KEEPLOGS: case ROW_FX: case ROW_GLOWSOFT: case ROW_GLOWPASS:
    case ROW_FXL_INT: case ROW_FXL_RAD: case ROW_RT_CHAR: case ROW_LR_BUTTONS: return K::Choice;   // Character Shadows: Off / Soft (named values, not a switch)
    case ROW_ACH_LOGOUT: case ROW_SPEC_RECOVERY: case ROW_SPEC_WEB: case ROW_SPEC_DISCORD_LINK: case ROW_SPEC_DELETE: case ROW_TEST_CTRL: case ROW_TOUCH_EDIT: case ROW_CLOUD_NOW: case ROW_CLOUD_GOOGLE: case ROW_GPU_FILE: case ROW_GPU_CMP: case ROW_GPU_DEL: case ROW_MOD_INSTALL: case ROW_MOD_INSTALL + 1: case ROW_MOD_INSTALL + 2: case ROW_MOD_INSTALL + 3: case ROW_MOD_INSTALL + 4: case ROW_MOD_INSTALL_END: case ROW_TEXPACK_INSTALL: case ROW_TEXPACK_DOWNLOAD: case ROW_FRAME_GEN_DLL: return K::Action;
    case ROW_MOD_UNINSTALL: case ROW_TEXPACK_DEL: case ROW_TEXPACK: return K::Choice;
    case ROW_QUIT: return K::Danger;
    case ROW_SUB_HDR: case ROW_SUB_RT: case ROW_SUB_MODINST: case ROW_SUB_ADV_NET: case ROW_SUB_ADV_CTRL: case ROW_SUB_ADV_GFX: case ROW_SUB_ADV_FX: return K::Submenu;
    case ROW_QUALITY: return K::Choice;
    case ROW_PRO_ADDR: case ROW_PRO_NICK: case ROW_SPEC_SERVER: case ROW_SPEC_RESTORE: return K::Text;
    case ROW_PRO_STATUS: case ROW_PRO_RELAY: return K::Info;
    case ROW_PRO_MAC: return K::Action;
    case ROW_NET_SERVER: case ROW_NET_ROOM: case ROW_NET_PEERS: case ROW_CLOUD_FOLDER: case ROW_CLOUD_URL: case ROW_CLOUD_USER: case ROW_CLOUD_PASS: case ROW_ACH_USER: case ROW_ACH_PASS: return K::Text;
    case ROW_NET_STATUS: case ROW_NET_UPNP_STATUS: case ROW_DISCORD_STATUS: case ROW_ACH_STATUS: case ROW_CLOUD_STATUS: case ROW_MODS_NONE: case ROW_MODS_FP: case ROW_MOD_INSTALL_STATUS: case ROW_TEXPACK_INSTALL_STATUS: case ROW_FRAME_GEN_STATUS: return K::Info;
    default: return is_section(r) ? K::Header : K::Choice;
    }
}
std::string trim_str(std::string v) {
    while (!v.empty() && v.back() == ' ') v.pop_back();
    size_t i = 0;
    while (i < v.size() && v[i] == ' ') ++i;
    return v.substr(i);
}
// Removes `phrase` from `text` (and the space before it); true when it was there.
bool peel(std::string& text, const char* phrase) {
    const size_t at = text.find(phrase);
    if (at == std::string::npos) return false;
    text.erase(at, std::strlen(phrase));
    while (at < text.size() && text[at] == ' ' && (at == 0 || text[at - 1] == ' ' || text[at - 1] == '\n')) text.erase(at, 1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) text.pop_back();
    return true;
}
// The description as the panel shows it: the environment variable names go from the title, and the "Saved." / "This session only." /
// "Takes effect ..." sentences become a small chip next to it.
// A line "=Name: text" of a description is about one option of the row: only the chosen one's is shown (value = "Name", or "Name" and more behind a
// space, comma or bracket; the longest name wins). "=Low|Medium: text" is for both.
std::string option_text(const std::string& help, const std::string& value) {
    std::string out, best; size_t len = 0;
    for (size_t a = 0; a <= help.size();) {
        const size_t nl = std::min(help.find('\n', a), help.size());
        const std::string line = help.substr(a, nl - a);
        a = nl + 1;
        const size_t colon = line.find(": ");
        if (line.empty() || line[0] != '=' || colon == std::string::npos) { if (nl != help.size() || !line.empty()) out += (out.empty() ? "" : "\n") + line; continue; }
        const size_t at = out.size();
        for (size_t b = 1; b < colon;) {
            const size_t e = std::min(line.find('|', b), colon);
            const std::string name = line.substr(b, e - b);
            b = e + 1;
            if (name.size() <= len || value.compare(0, name.size(), name) != 0) continue;
            if (value.size() > name.size() && !std::strchr(" ,(:", value[name.size()])) continue;
            len = name.size(); best = "\n" + name + line.substr(colon);
        }
        if (out.find('\x01') == std::string::npos) out.insert(at, 1, '\x01');   // where the options' line goes
    }
    if (const size_t at = out.find('\x01'); at != std::string::npos) out.replace(at, 1, best);
    return out;
}
void polish_help(std::string& help, std::string& badge) {
    const size_t nl = help.find('\n');
    std::string title = nl == std::string::npos ? std::string() : help.substr(0, nl);
    std::string body = nl == std::string::npos ? help : help.substr(nl + 1);
    const size_t env = title.find(" (PSPRECOMP_");
    if (env != std::string::npos) { const size_t close = title.find(')', env); if (close != std::string::npos) title.erase(env, close - env + 1); }
    if (peel(body, "Takes effect the next time the game starts.") | peel(body, "Takes effect the next time the game starts")) badge = "Next start";
    else if (peel(body, "Applies when the game next starts.")) badge = "Next start";
    peel(body, "Takes effect at once.");
    if (peel(body, "This session only.")) { if (badge.empty()) badge = "This session"; }
    peel(body, "Saved.");   // saving is the rule: only the exceptions get a chip
    // The footer names the confirm button and what it does on this row, in the player's own prompt style: the text does not repeat it.
    for (const char* t : {"Press Cross to open it.", "Press Cross to open.", "Press Cross to edit.", "Press Cross to type it.", "Press Cross."}) while (peel(body, t)) {}
    for (const char* t : {"Press Cross (or click)", "Press Cross"}) for (size_t at; (at = body.find(t)) != std::string::npos;) body.replace(at, std::strlen(t), "Select this");
    std::string o;   // collapse double spaces left behind
    for (char ch : body) if (!(ch == ' ' && !o.empty() && o.back() == ' ')) o += ch;
    help = nl == std::string::npos ? o : title + "\n" + o;
}
// Cost of a setting at its current value, shown as a badge on the description: "None", "Low", "Medium", "High" or "Very
// high". The badge uses the larger of the two, so a weak GPU is not told "Low".
//   ms:   < 0.03 None | < 0.15 Low | < 0.4 Medium | < 0.8 High | more Very high      (run-to-run spread <= 0.03 ms desktop, 0.3 RP6)
//                                   desktop  RP6
//   render scale (vs 1x)  2x         +0.12   +0.22      3x +0.17 / +0.82      4x +0.25 / +1.74      6x +0.50 / -      8x +0.89 / -
//   post AA               1 +0.035 / -       2 +0.125 / +0.26
//   upscale               bicubic +0.035 / +0.40     FSR +0.095 / +0.54        (sharp = bilinear)
//   sharpen (CAS, FSR off) +0.02 / -                  FSR sharpness (RCAS, FSR on) +0.035 / <= +0.17 at every level     brightness / contrast / saturation +0.055 / +0.035 / +0.025 (one shared pass)
//   HDR, anisotropic filtering, overlays, widescreen: <= +0.02 on both
//   SSAO 1-3             +0.105..0.115 / +0.10      contact shadows 1-3  +0.135..0.155 / +0.05
//   SSR  1 +0.745, 2 +0.775, 3 +0.705 / (2) +1.79
//   RT shadows  1 +0.49, 2 +0.555, 3 +0.825 (desktop only: the phone's own driver has no ray query)
//   RT reflections  1 +0.385, 2 +0.565, 3 +0.785;  effect reflections add +0.0..0.18 with one effect on screen
bool cost_of(Row r, std::string& out) {
    static const char* const k_lv[] = {"None", "Low", "Medium", "High", "Very high"};
    auto lv = [&](int i) { out = k_lv[std::clamp(i, 0, 4)]; return true; };
    switch (r) {
    case ROW_SCALE: case ROW_SCALE_MENU: { const float n = r == ROW_SCALE_MENU ? g_rs_menu : g_rs_game; return lv(n <= 1 ? 0 : n < 2 ? 1 : n == 2 ? 2 : 4); }
    case ROW_FPS: { const int f = g_fps.get ? g_fps.get() : 30; return lv(f <= 30 ? 1 : f <= 60 ? 2 : f <= 120 ? 3 : 4); }   // CPU + GPU, in proportion to the rate (not a GPU-ms row)
    case ROW_WIDE: return lv(0);
    case ROW_DYNRES: case ROW_FPSCOUNT: return lv(0);
    case ROW_FPS_MENUS: return lv(0);
    case ROW_PERF: return lv(0);
    case ROW_KEEPLOGS: return lv(0);
    case ROW_AA: { const int a = psp_post_aa(); return lv(a <= 0 ? 0 : a == 1 ? 1 : 2); }
    case ROW_SHARP: return lv(psp_post_sharpen() > 0 && psp_post_upscale() != POST_UP_FSR ? 1 : 0);   // the CAS pass; with FSR on, the FSR sharpness row replaces this slider (and carries its cost)
    case ROW_HUD_SCALE: { const int v = ge_draw_hud_scale(); return lv(v <= 0 ? 0 : v < 100 ? 1 : 2); }   // only while the 3D is smaller than that
    case ROW_UPSCALE: { const int u = psp_post_upscale(); return lv(u == POST_UP_BICUBIC || u == POST_UP_FSR ? 3 : 0); }
    case ROW_FSR_SHARP: return lv(psp_post_upscale() == POST_UP_FSR && psp_post_fsr_sharpness() >= 0 ? 1 : 0);   // FSR's sharpening pass (RCAS), only while FSR is on: +0.035 ms desktop, within noise (<= +0.17) on the RP6; levels 1-4 cost the same
    case ROW_BRIGHT: return lv(psp_post_brightness() != 100 ? 1 : 0);
    case ROW_CONTRAST: return lv(psp_post_contrast() != 100 ? 1 : 0);
    case ROW_SAT: return lv(psp_post_saturation() != 100 ? 1 : 0);
    case ROW_HDR: return lv(0);
    case ROW_SSAO: return lv(psp_fx_ssao() > 0 ? 1 : 0);
    case ROW_RELIEF: case ROW_GRASS: case ROW_TREES: case ROW_CRYSTALS: case ROW_MARKS: case ROW_WATER: case ROW_AIR: return lv(stage_fx(r)->cost(stage_fx(r)->level()));
    case ROW_CONTACT: return lv(psp_fx_contact() > 0 ? 1 : 0);
    case ROW_SSR: { const int l = psp_fx_ssr(); return lv(l <= 0 ? 0 : l == 1 ? 3 : 4); }
    case ROW_RT: { const int l = psp_rt_available() ? psp_rt_quality() : 0; return lv(l <= 0 ? 0 : l <= 2 ? 3 : 4); }
    case ROW_RT_REFL: { const int l = psp_rt_available() ? psp_rt_refl_quality() : 0; return lv(l <= 0 ? 0 : l == 1 ? 2 : 3); }
    case ROW_RT_SOFT: return lv(psp_rt_available() && psp_rt_quality() >= 2 ? 1 : 0);   // not measured separately
    case ROW_RT_REFL_FX: return lv(psp_rt_available() && psp_rt_refl_quality() >= 2 && psp_rt_refl_fx_enabled() ? 3 : 0);   // +0.18 ms with one effect on screen; grows with the number of effects (RP6: spells cost ~10 fps)
    case ROW_ANISO: return lv(0);
    default: return false;
    }
}
std::vector<psp_sddialog::SetRow> make_set_rows() {
    using psp_sddialog::SetKind;
    const std::vector<psp_sddialog::MenuRow> src = make_rows();
    std::vector<psp_sddialog::SetRow> out;
    for (size_t i = 0; i < src.size() && i < g_rows.size(); ++i) {
        const Row r = g_rows[i];
        if (is_ext_row(r)) {   // Settings > Saves: the page's own row
            const auto& v = g_saves.rows();
            const size_t k = size_t(r - ROW_EXT0);
            if (g_saves_env && k < v.size()) { psp_sddialog::SetRow o = v[k]; o.id = int(r); out.push_back(std::move(o)); }   // (no save folder yet: the page's rows are not for showing, the note below is)
            else {
                psp_sddialog::SetRow o; o.id = int(r); o.kind = psp_sddialog::SetKind::Info;
                o.label = "The save manager is not available";
                o.help = "Saves\nThe game's save folder is not known: the game is still starting, or saving is switched off for this run (PSPRECOMP_NO_SAVE).";
                out.push_back(std::move(o));
            }
            continue;
        }
        const psp_sddialog::MenuRow& m = src[i];
        psp_sddialog::SetRow o;
        o.id = int(r);
        o.kind = row_kind(r);
        o.label = m.label;
        o.value = m.value;
        o.help = m.help;
        o.can_dec = m.can_dec; o.can_inc = m.can_inc;
        o.disabled = m.disabled;
        int steps = 0, cur = 0;
        if (o.kind == SetKind::Choice && slider_of(r, &steps, &cur) && steps > 1) { o.kind = SetKind::Slider; o.steps = steps; o.cur = cur; }
        if (m.toggle && o.kind == SetKind::Choice) o.kind = SetKind::Toggle;   // every plain On / Off row is a switch, on every page
        if (o.kind == SetKind::Toggle) {
            const std::string v = m.value;
            auto word = [&](const char* w) { const size_t n = std::strlen(w); return v.compare(0, n, w) == 0 && (v.size() == n || v[n] == ' '); };
            if (word("On")) { o.on = true; o.value = trim_str(v.substr(2)); }
            else if (word("Off")) { o.on = false; o.value = trim_str(v.substr(3)); }
            else { o.on = false; o.value = v; }
        }
        if (r == ROW_SCALE || r == ROW_SCALE_MENU) {   // "2x  960 x 544" is a long value for a row: keep the multiplier (the description has the size)
            const size_t sp = o.value.find(' ');
            if (sp != std::string::npos) o.value = o.value.substr(0, sp);
        }
        o.help = option_text(o.help, m.value);
        polish_help(o.help, o.badge);
        cost_of(r, o.cost);
        if (r >= ROW_PICK0 && r <= ROW_PICK_END) if (const size_t k = size_t(r - ROW_PICK0); k < g_pick_items.size()) pick_picture(g_pick_items[k].id, &o);
        if (m.value.find("next start") != std::string::npos || m.value.find("next launch") != std::string::npos) o.badge = "Next start";
        out.push_back(std::move(o));
    }
    return out;
}

// ---- applying --------------------------------------------------------------
// After the user changed the highlighted row: remember that the game has to restart for it to apply.
void note_next_start() {
    if (g_sel < 0 || g_sel >= int(g_rows.size())) return;
    const Row r = g_rows[size_t(g_sel)];
    if (is_mod_row(r)) return;   // mod_set_enabled notes it
    if (r == ROW_FRAME_GEN || r == ROW_FRAME_GEN_ENGINE || r == ROW_FRAME_GEN_QUALITY) return;   // frame_gen_pick notes it, and can take it back
    if (row_kind(r) == psp_sddialog::SetKind::Text) return;
    const std::vector<psp_sddialog::SetRow> rows = make_set_rows();
    if (g_sel < int(rows.size()) && rows[size_t(g_sel)].badge == "Next start") g_restart_pending = true;
}
struct NextStartNote { ~NextStartNote() { note_next_start(); } };

void size_window(const ResOpt& o) {
    SDL_Window* w = win();
    if (!w) return;
    SDL_SetWindowSize(w, o.w, o.h);
    SDL_SetWindowPosition(w, SDL_WINDOWPOS_CENTERED_DISPLAY(SDL_GetWindowDisplayIndex(w)),
                          SDL_WINDOWPOS_CENTERED_DISPLAY(SDL_GetWindowDisplayIndex(w)));
}
void apply_display(int mode) {
    SDL_Window* w = win();
    if (!w) return;
    if (mode == DM_BORDERLESS && !display_has_borderless()) mode = DM_FULL;
    if (mode == display_mode()) return;
    if (mode == DM_FULL) {
        if (SDL_SetWindowFullscreen(w, SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
            std::fprintf(stderr, "[SETTINGS] fullscreen failed: %s\n", SDL_GetError());
        else SDL_SetWindowBordered(w, SDL_TRUE);
        save("display", "fullscreen");
    } else if (mode == DM_BORDERLESS) {
        SDL_SetWindowFullscreen(w, 0);
        SDL_SetWindowBordered(w, SDL_FALSE);
        const int disp = std::max(0, SDL_GetWindowDisplayIndex(w));
        SDL_Rect r{0, 0, 0, 0};
        if (SDL_GetDisplayBounds(disp, &r) == 0 && r.w > 0) {
            SDL_SetWindowPosition(w, r.x, r.y);
            SDL_SetWindowSize(w, r.w, r.h);
        }
        save("display", "borderless");
    } else {
        SDL_SetWindowFullscreen(w, 0);
        SDL_SetWindowBordered(w, SDL_TRUE);
        if (g_win_sel >= 0 && g_win_sel < int(g_res.size())) size_window(g_res[size_t(g_win_sel)]);
        save("display", "window");
    }
    std::fprintf(stderr, "[SETTINGS] display: %s\n", mode == DM_FULL ? "fullscreen" : mode == DM_BORDERLESS ? "borderless" : "window");
}
// Window size: resizes the window now, or (in fullscreen) is remembered for Window mode. Saved either way.
void apply_res(int i) {
    if (i < 0 || i >= int(g_res.size()) || g_res[size_t(i)].k < 0) return;
    g_win_sel = i;
    const ResOpt& o = g_res[size_t(i)];
    if (!is_fixed_size()) size_window(o);
    if (o.k == K_DECK) {
        unsave("window_scale");
        save("window_size", std::to_string(o.w) + "x" + std::to_string(o.h));
    } else {
        unsave("window_size");
        save("window_scale", std::to_string(o.k));
    }
    std::fprintf(stderr, "[SETTINGS] window size %dx%d%s\n", o.w, o.h, is_fixed_size() ? " (for Window mode)" : "");
}
void apply_render_scale(float n, bool menu) {
    n = k_rs_steps[rs_step_of(n)];
    (menu ? g_rs_menu : g_rs_game) = n;
    save(menu ? "menu_render_scale" : "render_scale", rs_text(n));
    if (menu == !g_in_game.load()) g_pending_rs = n;   // the live one: applied in tick once the game is parked (the other waits for its context)
}
void apply_fps(int i) {
    if (!g_fps.set || i < 0 || i >= g_fps.count) return;
    g_fps.set(g_fps.rates[i]);
    save(fps_key(false), std::to_string(g_fps.rates[i]));
}

// ---- frame generation (psp_fg.h) -----------------------------------------------------------------------------------------------------
FgEngine frame_gen_engine_choice() {
    if (g_fg_engine_choice < 0) {
        auto it = g_saved.find("frame_gen_engine");
        const char* e = it != g_saved.end() ? it->second.c_str() : std::getenv("PSPRECOMP_FRAME_GEN_ENGINE");
        g_fg_engine_choice = e && !std::strcmp(e, "lsfg");
    }
    return g_fg_engine_choice ? FgEngine::Lsfg : FgEngine::Mako;
}
bool lsfg_chosen() { return frame_gen_engine_choice() == FgEngine::Lsfg; }
FgQuality frame_gen_quality() {
    if (g_fg_quality_choice < 0) {
        auto it = g_saved.find("frame_gen_quality");
        g_fg_quality_choice = int(fg_quality_from(it != g_saved.end() ? it->second.c_str() : std::getenv("PSPRECOMP_FRAME_GEN_QUALITY")));
    }
    return FgQuality(g_fg_quality_choice);
}
void frame_gen_quality_pick(int i) {
    if (psp_fg_available(nullptr)) save("frame_gen_quality", kFgQualityKeys[i]);
}
// Looks for Lossless Scaling on a worker thread (it reads and hashes the dll: a slow disk must not hold up the menu). At the
// start and whenever the menu opens or the row is used, so that a dll that went away is seen.
void lossless_look() {
#ifdef PSPRECOMP_HAVE_FG
    if (g_ls_busy.exchange(true)) return;
    std::thread([] { g_ls_new = psp_find_lossless(); g_ls_done = true; }).detach();
#endif
}
void frame_gen_undo_renderer() {   // the renderer the player had before a pick on the row switched it
    g_fg_restart = false;
    if (!g_fg_undo) return;
    g_fg_undo = false;
    if (g_fg_renderer_before.empty()) { unsave("renderer"); write_file("renderer", ""); }
    else save("renderer", g_fg_renderer_before);
}
void frame_gen_rebuild() {
    if (page_id() == PAGE_DISPLAY) { g_sel_page[page_id()] = g_sel; build_rows(); }
}
// The files are checked (that hashes them) and, when missing, downloaded on a worker thread. One at a time.
// lsfg-vk and MAKO's layer are disabled at a start with a mode on: one that is loaded although both already are, stays.
bool frame_gen_restart_helps() { return !std::getenv("DISABLE_LSFGVK") || !std::getenv("DISABLE_MAKO"); }
// The Result row under Frame Generation ("" = no row).
std::string frame_gen_result() {
    if (!g_fg_status.empty()) return g_fg_status;
    if (!psp_fg_available(nullptr)) return psp_fg_refusal();   // the row itself says why
    if (frame_gen_choice() && psp_fg_other_generator() && !frame_gen_restart_helps())
        return "Other layer active: turn it off";
#ifdef __ANDROID__
    if (lsfg_chosen() && g_ls_known && g_ls.dll.empty()) return "Choose Lossless.dll above";
#endif
    if (lsfg_chosen() && g_ls_known && !g_ls.ok) return g_ls.why;
    return psp_fg_refusal();
}
void frame_gen_fetch() {
    if (lsfg_chosen() || g_fg_ready || psp_vr::headset() || !psp_fg_available(nullptr) || g_fg_busy.exchange(true)) return;
    g_fg_pct = 0;
    std::thread([] {
        std::string err;
        bool ok = psp_fg_installed();
        if (!ok) {
            g_fg_downloading = true;
            ok = psp_fg_install(&g_fg_pct, &err);
            std::fprintf(stderr, "[SETTINGS] frame generation download: %s\n", ok ? "installed" : err.c_str());
        }
        g_fg_failure = ok ? std::string() : "Not installed: " + err + ". Choose a mode to try again.";
        g_fg_done = true;
    }).detach();
}
void frame_gen_pick(int i) {
    if (!psp_fg_available(nullptr)) return;
    save("frame_gen", k_fg_keys[i]);
    g_fg_status.clear();
    const bool vk = renderer_vulkan_at_start();
    g_fg_restart = i && (!vk || (psp_fg_other_generator() && frame_gen_restart_helps()));
    if (i) {
        if (psp_fg_retry()) g_fg_ready = false;   // damaged files: check and download them again
        lossless_look();
        const auto it = g_saved.find("renderer");
        const std::string before = it == g_saved.end() ? std::string() : it->second;
        if (before == "gl" || (!vk && before != "vulkan")) {
            g_fg_undo = true;
            g_fg_renderer_before = before;
            save("renderer", "vulkan");
        }
        frame_gen_fetch();
    } else frame_gen_undo_renderer();   // back to Off in the same visit
    frame_gen_rebuild();   // the status row goes
}
void frame_gen_engine_pick(int i) {
    if (!psp_fg_available(nullptr)) return;
    save("frame_gen_engine", i ? "lsfg" : "mako");
    g_fg_status.clear();
    lossless_look();
    if (frame_gen_choice()) frame_gen_fetch();   // MAKO FG's files, when it is the one now
    frame_gen_rebuild();
}
void gpu_file_choose() {
    if (g_gpu_picking || psp_gpu::status().state == psp_gpu::Status::Busy) return;
    psp_filedlg::set_scratch_dir(psp_gpu::root_dir() + "/.picked");
    if (psp_filedlg::start(psp_filedlg::Kind::ImportArchive, "Choose a GPU driver", "")) g_gpu_picking = true;
    else ge_draw_toast_deferred("This device has no file picker.", 5000);
    g_dirty = true;
}
void gpu_file_tick() {
    std::string path, err;
    const psp_filedlg::State state = psp_filedlg::poll(&path, &err);
    if (state != psp_filedlg::State::Done && state != psp_filedlg::State::Cancelled && state != psp_filedlg::State::Failed) return;
    g_gpu_picking = false;
    if (state == psp_filedlg::State::Done) psp_gpu::install_file(path, true);   // Android: the picker's copy in .picked
    if (!err.empty()) ge_draw_toast_deferred(("GPU driver: " + err).c_str(), 5000);
    g_dirty = true;
}
void frame_gen_dll_choose() {
    if (g_ls_picking || g_tpi_picking || !psp_fg_available(nullptr)) return;
    const char* dll = std::getenv("PSPRECOMP_LSFG_DLL");
    if (!dll) return;
    psp_filedlg::set_scratch_dir(std::string(dll) + ".picked");
    if (psp_filedlg::start(psp_filedlg::Kind::ImportArchive, "Choose Lossless.dll", "")) g_ls_picking = true;
    g_dirty = true;
}
void frame_gen_dll_tick() {
    std::string path, err;
    const psp_filedlg::State state = psp_filedlg::poll(&path, &err);
    if (state != psp_filedlg::State::Done && state != psp_filedlg::State::Cancelled && state != psp_filedlg::State::Failed) return;
    g_ls_picking = false;
    const std::string dll = std::getenv("PSPRECOMP_LSFG_DLL");
    if (state == psp_filedlg::State::Done) {
        err = psp_take_lossless(path, dll);   // a wrong pick leaves the one there is
        lossless_look();
    }
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::u8path(dll + ".picked"), ec);
    if (!err.empty()) ge_draw_toast_deferred(("Lossless.dll: " + err).c_str(), 5000);
    g_dirty = true;
}
// The refresh rate of the display the window is on (0 = no window, or not told). Asked again only when the window changes display.
int frame_gen_hz() {
    if (!win()) return 0;
    if (const int display = SDL_GetWindowDisplayIndex(win()); display != g_fg_display) {
        SDL_DisplayMode dm{};
        g_fg_hz = SDL_GetCurrentDisplayMode(display, &dm) == 0 ? fg_screen_hz(dm.refresh_rate) : 0;
        g_fg_display = display;
    }
    return g_fg_hz;
}
// What Fill fills up to: the Battle Frame Cap, or for Unlocked the refresh rate (>= 1000 = not known).
int frame_gen_target() {
    const int fps = g_fps.get ? g_fps.get() : 1000;
    if (fps < 1000) return fps;
    const int hz = frame_gen_hz();
    return hz > 0 ? hz : fps;
}
// Display page open: is a headset connected? Asked when the page opens and every 5 seconds while it shows, on a thread of its own.
void vr_seen_tick() {
#if defined(PSPRECOMP_OPENXR) && !defined(__ANDROID__)
    static bool shown = false; static std::chrono::steady_clock::time_point next{};
    if (!g_open.load() || page_id() != PAGE_DISPLAY || psp_vr::headset()) { next = {}; return; }
    if (g_vr_seen != shown) { shown = g_vr_seen; frame_gen_rebuild(); g_dirty = true; }
    if (const auto now = std::chrono::steady_clock::now(); now >= next && !g_vr_asking.exchange(true)) {
        next = now + std::chrono::seconds(5);
        std::thread([] { g_vr_seen = psp_vr::headset_present(); g_vr_asking = false; }).detach();
    }
#endif
}
void frame_gen_tick() {
    if (!g_fg_started) {   // with frame generation off, nothing is started
        g_fg_started = true;
        if (frame_gen_choice()) { if (lsfg_chosen()) lossless_look(); else frame_gen_fetch(); }   // fetch: files not there yet
    }
    if (g_ls_done.exchange(false)) {
        g_ls = g_ls_new;
        g_ls_known = true;
        g_ls_busy = false;
        if (g_ls.ok) psp_fg_dll_found();
        if (lsfg_chosen() && frame_gen_choice() && !g_ls.ok) {
            static std::string logged;   // once per reason: the log has to say why LSFG is off
            if (logged != g_ls.why) std::fprintf(stderr, "[FG] LSFG is off: %s\n", (logged = g_ls.why).c_str());
            if (!g_open.load() && !psp_vr::headset()) ge_draw_toast_deferred(("Frame Generation: " + g_ls.why).c_str(), 5000);
        }
        frame_gen_rebuild();
        g_dirty = true;
    }
    if (g_fg_done.exchange(false)) {
        g_fg_ready = g_fg_failure.empty();
        if (!g_fg_ready && !lsfg_chosen()) {   // (with LSFG picked meanwhile, a failed download matters to nobody)
            g_fg_status = g_fg_failure;
            save("frame_gen", "off");
            frame_gen_undo_renderer();
            if (!g_open.load()) ge_draw_toast_deferred(("Frame Generation: " + g_fg_status).c_str(), 5000);
        }
        g_fg_downloading = false;
        g_fg_busy = false;
        frame_gen_rebuild();
        g_dirty = true;
    }
    // Only what was checked, in a run that really is Vulkan, on a GPU that can.
    FgMode mode = FgMode::Off;
    const FgEngine engine = frame_gen_engine_choice();
    if ((engine == FgEngine::Lsfg ? g_ls_known && g_ls.ok : g_fg_ready) && frame_gen_choice() && renderer_vulkan_at_start() &&
        psp_fg_available(nullptr) && !psp_fg_other_generator() && psp_vr::mode() == psp_vr::Mode::Off)   // (two eyes: the headset paces its own pictures)
        mode = FgMode(frame_gen_choice());
    if (engine != g_fg_engine_told) psp_fg_set_engine(g_fg_engine_told = engine);
    if (const FgQuality q = frame_gen_quality(); q != g_fg_quality_told) psp_fg_set_quality(g_fg_quality_told = q);
    if (const std::string r = frame_gen_result(); r != g_fg_result_shown) {
        g_fg_result_shown = r;
        frame_gen_rebuild();
        g_dirty = true;
    }
    const bool applied = mode != g_fg_mode_told;
    if (applied) psp_fg_set_mode(g_fg_mode_told = mode);
    if (mode == FgMode::Off || !g_fps.get) return;
    if (applied) g_fg_display = -1;   // ask the display again
    const int fps = frame_gen_target();
    const bool unlocked = g_fps.get() >= 1000;
    if (fps != g_fg_target_told || unlocked != g_fg_unlocked_told) psp_fg_set_target(g_fg_target_told = fps, g_fg_unlocked_told = unlocked);
}

// Voice language: the saved choice, else the launch environment; changes apply at the next start.
bool voice_jp_choice() {
    auto it = g_saved.find("voice");
    if (it != g_saved.end()) return it->second == "jp";
    const char* e = ENV_HOT("PSPRECOMP_VOICE");
    return e && (e[0] == 'j' || e[0] == 'J');
}
bool voice_at_start() {   // what this run was started with (the environment is final once the menu exists)
    static const bool v = [] { const char* e = ENV_HOT("PSPRECOMP_VOICE"); return e && (e[0] == 'j' || e[0] == 'J'); }();
    return v;
}
bool voice_row_wanted() { return g_voice.available && g_voice.available(); }
void apply_voice(bool jp) { save("voice", jp ? "jp" : "en"); }

// HD textures: the saved choice, else the launch environment (PSPRECOMP_TEX_REPLACE=0 turns them off), else on.
bool texpack_choice() {
    auto it = g_saved.find("hd_textures");
    if (it != g_saved.end()) return it->second != "0";
    const char* e = ENV_HOT("PSPRECOMP_TEX_REPLACE");
    return !(e && e[0] == '0');
}
bool texpack_at_start() {
    static const bool v = [] { const char* e = ENV_HOT("PSPRECOMP_TEX_REPLACE"); return !(e && e[0] == '0'); }();
    return v;
}
bool texpack_row_wanted() { return !g_texpacks.empty() || (g_texpack.available && g_texpack.available()); }

// The installed texture packs (psp_texpacks.h), read again whenever the Graphics page is built or a pack was deleted.
std::string texpack_mods() { return g_texpack.mods_dir ? g_texpack.mods_dir() : std::string(); }
void texpacks_refresh() { g_texpacks = psp_texpacks_list(texpack_mods()); }
// The pack this run uses ("" = none / Off): what the environment the game started with picks.
const std::string& texpack_start_id() {
    static const std::string id = texpack_at_start() ? psp_texpacks_active_id(texpack_mods()) : std::string();
    return id;
}
// 0 = Off, else 1 + the index in g_texpacks of the pack the saved choice picks (a pack installed after the choice wins over it).
int texpack_index() {
    if (!texpack_choice() || g_texpacks.empty()) return 0;
    auto it = g_saved.find("texture_pack"), at = g_saved.find("texture_pack_at");
    const char* eid = ENV_HOT("PSPRECOMP_TEXPACK_ID");
    const char* eat = ENV_HOT("PSPRECOMP_TEXPACK_AT");
    const std::string id = it != g_saved.end() ? it->second : (eid ? eid : "");
    const int64_t when = std::strtoll(at != g_saved.end() ? at->second.c_str() : (eat ? eat : "0"), nullptr, 10);
    const PspTexPack p = psp_texpacks_pick(g_texpacks, id, when);
    for (size_t i = 0; i < g_texpacks.size(); i++)
        if (g_texpacks[i].id == p.id) return int(i) + 1;
    return 0;
}
void apply_texpack_index(int i) {
    if (i <= 0 || i > int(g_texpacks.size())) { save("hd_textures", "0"); return; }
    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    g_saved["texture_pack"] = g_texpacks[size_t(i - 1)].id;
    g_saved["texture_pack_at"] = std::to_string(now);   // a pack installed after this moment is used instead (a fresh install)
    save("hd_textures", "1");
}
// The packs that may be deleted: all but the one in use this run (its files are being read).
std::vector<size_t> texpack_deletable() {
    std::vector<size_t> v;
    for (size_t i = 0; i < g_texpacks.size(); i++)
        if (g_texpacks[i].id != texpack_start_id()) v.push_back(i);
    return v;
}
void build_rows();
bool report_wanted();
// ---- Graphics page: install a texture pack archive (file picker -> worker thread -> psp_texpacks_install) ------------------------------
void texpack_install_start(const std::string& path) {
    if (g_tpi_busy.exchange(true)) return;
    g_tpi_pct = 0;
    const std::string shown = std::filesystem::u8path(path).filename().u8string();
    { std::lock_guard<std::mutex> lk(g_tpi_mu); g_tpi_text = "Installing " + shown + "..."; }
    const std::string mods = texpack_mods(), scratch = mods + "/.picked-texpack";
    std::thread([path, shown, mods, scratch] {
        std::string name, err;
        const bool ok = psp_texpacks_install(mods, path, shown, &g_tpi_pct, &name, &err);
        std::fprintf(stderr, "[SETTINGS] texture pack install from %s: %s\n", path.c_str(), ok ? ("ok, " + name).c_str() : err.c_str());
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::u8path(scratch), ec);   // Android's copy of the picked document
        {
            std::lock_guard<std::mutex> lk(g_tpi_mu);
            g_tpi_text = ok ? "Installed " + name + ". It is used from the next start." : "Not installed: " + err;
        }
        g_tpi_busy = false;
        g_tpi_finished = true;
    }).detach();
    g_dirty = true;
}
// ---- Graphics page: download the game's own pack (PspTexPackHook::download) ------------------------------------------------------------
bool texpack_download_wanted() {
    if (!g_texpack.download || !g_texpack.download_id) return false;
    for (const PspTexPack& p : g_texpacks)
        if (p.id == g_texpack.download_id || (g_texpack.download_name && p.name == g_texpack.download_name)) return false;
    return !g_texpack.download_check || g_texpack.download_check() == 1;   // the source is there as checked (the row appears once it is known)
}
void texpack_download_start() {
    if (!g_texpack.download || g_tpi_picking || g_tpi_busy.exchange(true)) return;
    g_tpi_pct = 0;
    const std::string what = g_texpack.download_name ? g_texpack.download_name : "the HD textures";
    { std::lock_guard<std::mutex> lk(g_tpi_mu); g_tpi_text = "Downloading " + what + "..."; }
    const std::string mods = texpack_mods();
    auto fn = g_texpack.download;
    std::thread([fn, mods, what] {
        std::string err;
        const bool ok = fn(mods, &g_tpi_pct, &err);
        std::fprintf(stderr, "[SETTINGS] download of %s: %s\n", what.c_str(), ok ? "installed" : err.c_str());
        {
            std::lock_guard<std::mutex> lk(g_tpi_mu);
            g_tpi_text = ok ? "Installed " + what + ". It is used from the next start." : "Not installed: " + err;
        }
        g_tpi_busy = false;
        g_tpi_finished = true;
    }).detach();
    if (on_gfx()) { g_sel_page[page_id()] = g_sel; build_rows(); }   // the status row
    g_dirty = true;
}
void texpack_install_choose() {
    if (g_tpi_busy || g_tpi_picking) return;
    const std::string mods = texpack_mods();
    if (mods.empty()) return;
    if (psp_filedlg::available()) {
        psp_filedlg::set_scratch_dir(mods + "/.picked-texpack");   // Android copies the picked document here
        std::string start_dir;   // packs are usually downloaded: start in Downloads when there is one
        const char* home = std::getenv("HOME");
        if (!home || !home[0]) home = std::getenv("USERPROFILE");
        if (home && home[0]) {
            std::error_code ec;
            const std::string d = std::string(home) + "/Downloads";
            if (std::filesystem::is_directory(std::filesystem::u8path(d), ec)) start_dir = d;
        }
        if (psp_filedlg::start(psp_filedlg::Kind::ImportArchive, "Choose a texture pack (.zip, .7z or .rar)", start_dir)) g_tpi_picking = true;
        g_dirty = true;
        return;
    }
    // no file picker (Steam Deck game mode): the newest .zip / .7z / .rar in the mods folder
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path best;
    fs::file_time_type best_t{};
    for (const auto& e : fs::directory_iterator(fs::u8path(mods), ec)) {
        std::string n = e.path().filename().u8string();
        for (char& c : n) c = char(std::tolower((unsigned char)c));
        const bool arch = (n.size() > 4 && n.compare(n.size() - 4, 4, ".zip") == 0) || (n.size() > 3 && n.compare(n.size() - 3, 3, ".7z") == 0) ||
                          (n.size() > 4 && n.compare(n.size() - 4, 4, ".rar") == 0);
        if (!arch || !e.is_regular_file(ec)) continue;
        const auto t = e.last_write_time(ec);
        if (best.empty() || t > best_t) { best = e.path(); best_t = t; }
    }
    if (!best.empty()) { texpack_install_start(best.u8string()); return; }
    { std::lock_guard<std::mutex> lk(g_tpi_mu); g_tpi_text = "This system has no file picker: put the pack's .zip in " + mods + " and choose this again."; }
    g_sel_page[page_id()] = g_sel;
    build_rows();
    g_dirty = true;
}
void texpack_install_tick() {
    if (g_tpi_picking) {
        std::string path, err;
        switch (psp_filedlg::poll(&path, &err)) {
        case psp_filedlg::State::Done: g_tpi_picking = false; texpack_install_start(path); break;
        case psp_filedlg::State::Cancelled: g_tpi_picking = false; g_dirty = true; break;
        case psp_filedlg::State::Failed: {
            g_tpi_picking = false;
            { std::lock_guard<std::mutex> lk(g_tpi_mu); g_tpi_text = "The file picker failed: " + err; }
            if (on_gfx()) { g_sel_page[page_id()] = g_sel; build_rows(); }
            g_dirty = true;
            break;
        }
        default: break;
        }
    }
    static int last_pct = -1;
    if (g_tpi_busy && g_tpi_pct.load() != last_pct) {
        last_pct = g_tpi_pct.load();
        if (on_gfx() && std::find(g_rows.begin(), g_rows.end(), ROW_TEXPACK_INSTALL_STATUS) == g_rows.end()) {
            g_sel_page[page_id()] = g_sel;
            build_rows();   // the status row appears
        }
        g_dirty = true;
    }
    if (g_tpi_finished.exchange(false)) {   // the new pack's rows (Texture Pack, Delete), the result
        if (on_gfx()) { g_sel_page[page_id()] = g_sel; build_rows(); }
        g_dirty = true;
    }
}

void texpack_delete_confirm() {
    const std::vector<size_t> v = texpack_deletable();
    if (v.empty()) return;
    if (g_texdel_pick >= int(v.size())) g_texdel_pick = 0;
    if (!g_texdel_armed) { g_texdel_armed = true; g_dirty = true; return; }
    g_texdel_armed = false;
    const PspTexPack p = g_texpacks[v[size_t(g_texdel_pick)]];
    std::string err;
    const bool ok = psp_texpacks_remove(texpack_mods(), p.id, &err);
    std::fprintf(stderr, "[SETTINGS] deleted texture pack %s (%s)%s\n", p.name.c_str(), p.dir.c_str(), ok ? "" : (": " + err).c_str());
    g_texpack_note = ok ? "Deleted " + p.name + "." : "Could not delete " + p.name + ": " + err;
    g_texdel_pick = 0;
    g_sel_page[page_id()] = g_sel;
    build_rows();
    g_dirty = true;
}

// Update check: read by the launcher (setup/install.cpp update_check_enabled) from settings.ini; PSPRECOMP_UPDATE_CHECK=0 forces it off.
bool updates_choice() {
    auto it = g_saved.find("check_updates");
    if (it != g_saved.end()) return it->second != "0";
    const char* e = ENV_HOT("PSPRECOMP_UPDATE_CHECK");
    return !(e && e[0] == '0');
}
void apply_updates(bool on) { save("check_updates", on ? "1" : "0"); }
// Discord Rich Presence applies at once (psp_discord), saved as discord=0|1 (exported as PSPRECOMP_DISCORD at the next
// start). Controls > Player 1 Controller: "any", each connected controller (by GUID), or "keyboard"; a saved controller
// that is not connected stays a choice ("(not connected)").
std::vector<std::pair<std::string, std::string>> p1_choices() {
    std::vector<std::pair<std::string, std::string>> v{{"any", "Any Controller"}};
    for (auto& pd : psp_input_pads()) v.push_back(pd);
    const std::string cur = psp_input_p1_controller();
    if (!cur.empty() && cur != "keyboard") {
        bool found = false;
        for (auto& e : v) found |= e.first == cur;
        if (!found) {
            auto it = g_saved.find("p1_controller_name");
            v.emplace_back(cur, (it != g_saved.end() ? it->second : std::string("Controller")) + " (not connected)");
        }
    }
    v.emplace_back("keyboard", "Keyboard Only");
    return v;
}
int p1_index(const std::vector<std::pair<std::string, std::string>>& v) {
    const std::string cur = psp_input_p1_controller().empty() ? "any" : psp_input_p1_controller();
    for (size_t i = 0; i < v.size(); i++) if (v[i].first == cur) return int(i);
    return 0;
}
void apply_upnp(bool on) {
    if (on == psp_upnp_enabled()) return;
    psp_upnp_set_enabled(on);
    save("net_upnp", on ? "1" : "0");
    g_upnp_status = psp_upnp_status();
}
// Rollback by default in 1-on-1 and Group Battle (PSPRECOMP_ROLLBACK); Tag Team and Free-for-all (PSPRECOMP_TTROLLBACK,
// PSPRECOMP_TAGTEAM_FFA_ROLLBACK) only with "All modes". Saved net_rollback: "off" Off, "all" All modes, anything else
// (none, "1v1", "0", "1") means 1-on-1.
int rollback_setting() { auto it = g_saved.find("net_rollback"); if (it == g_saved.end()) return 1; return it->second == "off" ? 0 : it->second == "all" ? 2 : 1; }
void apply_rollback(int mode) {
    mode = std::clamp(mode, 0, 2);
    if (mode == rollback_setting()) return;
    save("net_rollback", mode == 0 ? "off" : mode == 2 ? "all" : "1v1");   // read at the next start (the engine's hooks are installed then): PSPRECOMP_ROLLBACK / PSPRECOMP_TTROLLBACK
}
void apply_ping(bool on) {
    if (on == ge_draw_ping_overlay()) return;
    ge_draw_set_ping_overlay(on);
    save("net_ping", on ? "1" : "0");
}
void apply_autosync(bool on) {
    if (on == psp_netplay_auto_report()) return;
    psp_netplay_set_auto_report(on);
    save("auto_desync", on ? "1" : "0");
}
void apply_discord(bool on) {
    if (on == psp_discord::enabled()) return;
    psp_discord::set_enabled(on);
    save("discord", on ? "1" : "0");
    g_discord_status = psp_discord::status();
}

void build_rows();

void change(int d) {   // left / right on the selected row
    if (g_sel < 0 || g_sel >= int(g_rows.size())) return;
    if (is_ext_row(g_rows[size_t(g_sel)])) {
        if (!g_saves_env) return;
        g_saves.set_sel(g_sel);
        g_saves.change(g_sel, d);
        saves_sync(0);
        return;
    }
    NextStartNote note_;
    if (g_rows[size_t(g_sel)] == ROW_TEXPACK_DEL) {   // pick another pack (and disarm)
        const int n = int(texpack_deletable().size());
        if (n > 0) g_texdel_pick = (g_texdel_pick + d + n) % n;
        g_texdel_armed = false;
        g_dirty = true;
        return;
    }
    if (g_rows[size_t(g_sel)] >= ROW_MOD_INSTALL && g_rows[size_t(g_sel)] <= ROW_MOD_INSTALL_END) {   // a grouped installer row: another member
        const size_t i = size_t(g_rows[size_t(g_sel)] - ROW_MOD_INSTALL);
        if (i < g_installers.size() && g_installers[i].group && !g_install_busy && !g_install_picking) { inst_cycle(i, d); g_dirty = true; }
        return;
    }
    if (g_rows[size_t(g_sel)] >= ROW_SUB_PICKS && g_rows[size_t(g_sel)] <= ROW_PICK_END) { pick_act(g_rows[size_t(g_sel)], d); return; }
    if (g_rows[size_t(g_sel)] == ROW_MOD_UNINSTALL) {   // pick another mod folder (and disarm)
        const int n = int(uninstallable().size());
        if (n > 0) g_uninstall_pick = (g_uninstall_pick + d + n) % n;
        g_uninstall_armed = false;
        g_dirty = true;
        return;
    }
    if (is_modopt_row(g_rows[size_t(g_sel)])) { modopt_set(g_rows[size_t(g_sel)], d > 0); g_dirty = true; return; }
    if (is_mod_row(g_rows[size_t(g_sel)])) { const size_t i = size_t(g_rows[size_t(g_sel)] - ROW_MOD0); if (i < g_mods.size() && g_mods[i].on != (d > 0)) mod_set_enabled(i, d > 0); return; }
    if (const EnvOpt* o = env_row_opt(g_rows[size_t(g_sel)])) { env_change(*o, d, false); g_dirty = true; return; }
    if (g_rows[size_t(g_sel)] >= ROW_DBG0 && g_rows[size_t(g_sel)] <= ROW_DBG_END) {
        const size_t i = size_t(g_rows[size_t(g_sel)] - ROW_DBG0);
        if (i < g_dbg_toggles.size() && g_dbg_toggles[i].get() != (d > 0)) g_dbg_toggles[i].set(d > 0);
        g_dirty = true;
        return;
    }
    switch (g_rows[size_t(g_sel)]) {
    case ROW_DISPLAY:
        {
            int m = std::clamp(display_mode() + (d > 0 ? 1 : -1), int(DM_WINDOW), int(DM_FULL));
            if (m == DM_BORDERLESS && !display_has_borderless()) m = d > 0 ? int(DM_FULL) : int(DM_WINDOW);
            apply_display(m);
        }
        break;
    case ROW_RES: {
        int i = g_win_sel < 0 ? 0 : g_win_sel;
        if (g_res[size_t(i)].k < 0) {   // leave a hand-set size: the nearest listed size that way
            const int cw = g_res[size_t(i)].w;
            i = -1;
            for (int j = 0; j < int(g_res.size()); ++j) {
                const ResOpt& o = g_res[size_t(j)];
                if (o.k < 0) continue;
                if (d > 0 && o.w > cw) { i = j; break; }   // first larger
                if (d < 0 && o.w < cw) i = j;              // last smaller
            }
        } else {
            i += d;
            while (i >= 0 && i < int(g_res.size()) && g_res[size_t(i)].k < 0) i += d;
        }
        if (i >= 0 && i < int(g_res.size())) apply_res(i);
        break;
    }
    case ROW_SCALE: case ROW_SCALE_MENU: {
        const bool menu = g_rows[size_t(g_sel)] == ROW_SCALE_MENU;
        const int st = rs_step_of(menu ? g_rs_menu : g_rs_game) + d;
        if (st >= 0 && st < k_rs_nsteps) apply_render_scale(k_rs_steps[st], menu);
        break;
    }
    case ROW_WIDE: {
        const bool on = g_pending_wide >= 0 ? g_pending_wide != 0 : ge_draw_widescreen();
        if ((d > 0) != on) { g_pending_wide = d > 0 ? 1 : 0; save("widescreen", d > 0 ? "1" : "0"); g_sel_page[page_id()] = g_sel; build_rows(); }   // Spread HUD shows with it
        break;
    }
    case ROW_FPS: {
        const int i = fps_index() + d;
        if (i >= 0 && i < g_fps.count) apply_fps(i);
        break;
    }
    case ROW_FRAME_GEN: {
        const int i = frame_gen_choice() + d;
        if (i >= 0 && i <= 4) frame_gen_pick(i);
        break;
    }
    case ROW_FRAME_GEN_ENGINE: frame_gen_engine_pick(d > 0); break;
    case ROW_FRAME_GEN_QUALITY: {
        const int i = int(frame_gen_quality()) + d;
        if (i >= 0 && i <= 2) frame_gen_quality_pick(i);
        break;
    }
    case ROW_RENDERER: if (renderer_vulkan_available(nullptr)) { save("renderer", d > 0 ? "vulkan" : "gl"); g_fg_undo = g_fg_restart = false; } break;   // left: OpenGL, right: Vulkan
    case ROW_VR_ON: save("vr_headset", d > 0 ? "1" : "0"); break;
    case ROW_VR_COMFORT: set_vr_comfort(vr_comfort_step() + d); break;
    case ROW_VR_HUD_SIZE: psp_vr::set_hud_size(psp_vr::hud_size() + d * 10); save("vr_hud_size", std::to_string(psp_vr::hud_size())); break;
    case ROW_VR_HUD_DIST: psp_vr::set_hud_distance(psp_vr::hud_distance() + d * 25); save("vr_hud_distance", std::to_string(psp_vr::hud_distance())); break;
    case ROW_VR_MENUS: set_vr_menus_3d(d > 0); break;
    case ROW_VR_DIRS: set_vr_own_directions(d > 0); break;
    case ROW_VR_WARP: set_vr_space_warp(d > 0); break;
    case ROW_VR_HUD_AROUND: set_vr_hud_around(d > 0); break;
    case ROW_VR_FOVEA: set_vr_foveation(psp_vr::foveation() + d); break;
    case ROW_VR_WIN_W: set_vr_window(psp_vr::window_width() + d * 10, psp_vr::window_height()); break;
    case ROW_VR_WIN_H: set_vr_window(psp_vr::window_width(), psp_vr::window_height() + d * 10); break;
    case ROW_VR_VIEW: set_vr_view(int(psp_vr::mode()) + d); break;
    case ROW_VR_RATE: set_vr_rate(psp_vr::next_rate(psp_vr::rate(), d)); break;
    case ROW_ASTC_GPU: save("astc_gpu", d > 0 ? "1" : "0"); break;
    case ROW_GPU: {
        const std::string cur = gpu_choice();
        const std::vector<std::string> ids = gpu_ids(cur);
        int idx = 0;
        for (size_t i = 0; i < ids.size(); i++) if (ids[i] == cur) idx = int(i);
        const int n = idx + d;
        if (n >= 0 && n < int(ids.size())) gpu_choose(ids[size_t(n)]);
        break;
    }
    case ROW_GPU_GET: {
        const int n = int(psp_gpu::catalog().size());
        g_gpu_get_idx = std::min(std::max(g_gpu_get_idx + d, 0), std::max(n - 1, 0));
        break;
    }
    case ROW_GPU_FILE: case ROW_GPU_CMP: case ROW_GPU_DEL: break;
    case ROW_VOLUME: {
        const int cur = psp_audio_master_volume();
        const int v = std::clamp((cur + 4) / 5 * 5 + d * 5, 0, 100);   // snap to the 5% grid first (a hand-edited 53 goes to 55 / 50)
        if (v != cur) { psp_audio_set_master_volume(v); save("volume", std::to_string(v)); }
        break;
    }
    case ROW_VOICE: apply_voice(d > 0); break;   // left: English, right: Japanese
    case ROW_TEXPACK: apply_texpack_index(std::min(std::max(texpack_index() + d, 0), int(g_texpacks.size()))); break;
    case ROW_UPDATES: apply_updates(d > 0); break;
    case ROW_DISCORD: apply_discord(d > 0); break;
    case ROW_ACH_ON: psp_ach::set_enabled(d > 0); save("achievements", d > 0 ? "1" : "0"); build_rows(); break;
    case ROW_SPEC_ON: psp_spectate_cfg::set_enabled(d > 0); save("spectate", d > 0 ? "1" : "0"); if (d > 0) psp_spectate_cfg::register_async(); break;
    case ROW_SPEC_NAME: psp_spectate_cfg::set_name_mode(d > 0 ? 0 : 1); save("spectate_name", d > 0 ? "discord" : "save"); break;
    case ROW_SPEC_RANK: { const int m = std::clamp(psp_spectate_cfg::rank_mode() + d, 0, 2); psp_spectate_cfg::set_rank_mode(m); save("spectate_rank", m == 0 ? "normal" : m == 1 ? "all" : "off"); psp_rank_bg_refresh(); break; }
    case ROW_SPEC_BG: { const bool on = d > 0; save("spectate_bg", on ? "1" : "0"); setenv_bg(on); psp_rank_bg_set(on); break; }
    case ROW_LR_BUTTONS:
        if ((d > 0) != psp_input_lr_triggers()) { psp_input_set_lr_triggers(d > 0); save("lr_buttons", d > 0 ? "triggers" : "shoulders"); }
        break;
    case ROW_DBG_CHORD: {
        const int cur = psp_ctrl_chord_ms();
        const int nv = d > 0 ? std::min(200, (cur / 10 + 1) * 10) : std::max(0, ((cur + 9) / 10 - 1) * 10);
        if (nv != cur) { psp_ctrl_set_chord_ms(nv); save("chord_ms", std::to_string(nv)); }
        break;
    }
    case ROW_MOUSE_CAM:
        if ((d > 0) != psp_ctrl_mouse_camera()) { psp_ctrl_set_mouse_camera(d > 0); save("mouse_camera", d > 0 ? "1" : "0"); }
        break;
    case ROW_VIBEV0: case ROW_VIBEV0 + 1: case ROW_VIBEV0 + 2: case ROW_VIBEV0 + 3: case ROW_VIBEV0 + 4: case ROW_VIBEV0 + 5: case ROW_VIBEV0 + 6: case ROW_VIBEV0 + 7:
    case ROW_VIBEV0 + 8: case ROW_VIBEV0 + 9: case ROW_VIBEV0 + 10: case ROW_VIBEV0 + 11: case ROW_VIBEV0 + 12: case ROW_VIBEV0 + 13: case ROW_VIBEV0 + 14: case ROW_VIBEV_END: {
        const int i = int(g_rows[size_t(g_sel)] - ROW_VIBEV0);
        const int v = std::clamp((psp_rumble_event_pct(i) / 10 + d) * 10, 0, 200);
        psp_rumble_set_event_pct(i, v);
        save((std::string("vibration.") + psp_rumble_event_key(i)).c_str(), std::to_string(v));
        if (v > 0 && psp_rumble_level() > 0) { const PspRumbleStep st{0.6f, 0.6f, 150}; psp_rumble_event_pattern(i, &st, 1, 1.f); }   // a taste of the new strength
        break;
    }
    case ROW_VIBRATION: {
        const int v = std::clamp(psp_rumble_level() + d, 0, 3);
        psp_rumble_set_level(v);
        save("vibration", std::to_string(v));
        if (v > 0) psp_rumble(0.6f, 0.6f, 180);   // a taste of the new strength
        break;
    }
    case ROW_CHORD: {
        const int v = std::clamp(chord_level() + d, 0, 2);
        static const int ms[3] = {0, 70, 110};
        psp_ctrl_set_chord_ms(ms[v]);
        save("chord_ms", std::to_string(ms[v]));
        break;
    }
    case ROW_P1_PAD: {
        const auto v = p1_choices();
        const int i = std::clamp(p1_index(v) + d, 0, int(v.size()) - 1);
        psp_input_set_p1_controller(v[size_t(i)].first);
        save("p1_controller", v[size_t(i)].first);
        if (v[size_t(i)].first != "any" && v[size_t(i)].first != "keyboard") save("p1_controller_name", v[size_t(i)].second);
        break;
    }
    case ROW_KEYS_INFO: break;
    case ROW_PROMPTS: {
        const int v = std::clamp(psp_input_prompt_setting() + 1 + d, 0, 5);
        psp_input_set_prompt_setting(v - 1);
        static const char* const keys[6] = {"auto", "psp", "xbox", "playstation", "nintendo", "keyboard"};
        save("button_prompts", keys[v]);
        break;
    }
    case ROW_NET_UPNP: apply_upnp(d > 0); break;
    case ROW_NET_ROLLBACK: apply_rollback(rollback_setting() + (d > 0 ? 1 : -1)); break;
    case ROW_NET_PING: apply_ping(d > 0); break;
    case ROW_NET_AUTOSYNC: apply_autosync(d > 0); break;
    case ROW_TOUCH: {
        const int t = std::clamp(psp_touch_mode() + d, 0, 2);
        psp_touch_set_mode(t);
        save("touch", t == 0 ? "auto" : t == 1 ? "on" : "off");
        break;
    }
    case ROW_TOUCH_DPAD:
        if ((d > 0) != psp_touch_dpad_battle()) { psp_touch_set_dpad_battle(d > 0); save("touch_dpad_battle", d > 0 ? "1" : "0"); }
        break;
    case ROW_QUIT: case ROW_RESET_DEFAULTS: break;
    case ROW_NET_MODE: {   // left: Internet, middle: LAN, right: PPSSPP compatible
        const int cur = g_net_pro ? 2 : g_net_internet ? 0 : 1;
        const int nx = std::clamp(cur + d, 0, 2);
        if (nx != cur) {
            g_net_pro = nx == 2;
            g_net_internet = nx == 0;
            net_apply();
            g_sel_page[page_id()] = g_sel;
            build_rows();   // the rows differ: server and room, direct peers, or the PPSSPP options
        }
        break;
    }
    case ROW_PRO_SERVER: {
        const int pi = std::clamp(pro_preset_index() + d, 0, k_pro_presets_n);
        if (pi < k_pro_presets_n) g_pro.server = k_pro_presets[pi];
        else if (pro_preset_index() < k_pro_presets_n) g_pro.server = "127.0.0.1";   // Custom starts from the local address
        net_apply();
        g_sel_page[page_id()] = g_sel;
        build_rows();
        break;
    }
    case ROW_PRO_BUILTIN: g_pro.builtin = d > 0; net_apply(); break;
    case ROW_PRO_OFFSET: g_pro.offset = std::clamp(g_pro.offset + d * 100, 0, 60000); net_apply(); break;
    case ROW_PRO_MINTO: g_pro.min_timeout_ms = std::clamp(g_pro.min_timeout_ms + d * 50, 0, 15000); net_apply(); break;
    case ROW_PRO_FORCED: g_pro.forced_first_connect = d > 0; net_apply(); break;
    case ROW_PRO_EXT: g_pro.ext = d > 0; net_apply(); break;
    case ROW_PRO_ORI: g_pro.ori_port = d > 0; net_apply(); break;
    case ROW_PRO_CHAN: {
        int ci = 0;
        for (int i = 0; i < 4; ++i) if (k_pro_channels[i] == g_pro.channel) ci = i;
        g_pro.channel = k_pro_channels[std::clamp(ci + d, 0, 3)];
        net_apply();
        break;
    }
    case ROW_PRO_ADDR: case ROW_PRO_NICK: case ROW_PRO_MAC: case ROW_PRO_STATUS: case ROW_PRO_RELAY: break;
    case ROW_NET_DELAY: {
        const int v = std::clamp(psp_netplay_delay_setting() + d, PSP_NETPLAY_AUTO_DELAY, PSP_NETPLAY_MAX_DELAY);   // 0 = Auto
        psp_netplay_set_input_delay(v);
        save("net_input_delay", std::to_string(v));
        break;
    }
    case ROW_NET_SERVER: case ROW_NET_ROOM: case ROW_NET_PEERS: case ROW_NET_STATUS: case ROW_NET_UPNP_STATUS: case ROW_DISCORD_STATUS: case ROW_SPEC_SERVER: case ROW_ACH_USER: case ROW_ACH_PASS: case ROW_ACH_LOGOUT: case ROW_ACH_STATUS: break;
    case ROW_REP_DUMP: g_rep_dump = d > 0; break;
    case ROW_REP_CONTACT: g_rep_contact = d > 0; break;
    case ROW_REP_CRASHASK: g_crash_ask = d > 0; save("crash_report_ask", g_crash_ask ? "1" : "0"); break;
    case ROW_REPORT: case ROW_REP_TITLE: case ROW_REP_DESC: case ROW_REP_FILES: case ROW_REP_SEND: case ROW_REP_STATUS: break;
    case ROW_CLOUD_PROVIDER: {
        const int cur = int(g_cloud.provider), nx = std::clamp(cur + d, 0, 3);
        if (nx != cur) {
            g_cloud.provider = psp_cloud_svc::Provider(nx);
            cloud_apply();
            g_sel_page[page_id()] = g_sel;
            build_rows();   // the rows differ per provider
        }
        break;
    }
    case ROW_CLOUD_AUTO: if (g_cloud.auto_sync != (d > 0)) { g_cloud.auto_sync = d > 0; cloud_apply(); } break;
    case ROW_CLOUD_REPLAYS: if (g_cloud.replays != (d > 0)) { g_cloud.replays = d > 0; cloud_apply(); } break;
    case ROW_CLOUD_FOLDER: case ROW_CLOUD_URL: case ROW_CLOUD_USER: case ROW_CLOUD_PASS: case ROW_CLOUD_GOOGLE:
    case ROW_CLOUD_NOW: case ROW_CLOUD_STATUS: case ROW_SPEC_DELETE: case ROW_SPEC_RECOVERY: case ROW_SPEC_WEB: case ROW_SPEC_DISCORD_LINK: case ROW_SPEC_RESTORE: break;
    case ROW_DYNRES: if (renderer_vulkan_at_start()) { g_dynres = d > 0; save("dynamic_res", d > 0 ? "1" : "0"); } break;
    case ROW_VSYNC:
        if (const int v = std::clamp(psp_vsync_wanted() + (d > 0 ? 1 : -1), 0, 2); v != psp_vsync_wanted()) {
            psp_vsync_set(v);
            save("vsync", std::to_string(v));
        }
        break;
    case ROW_FPS_MENUS: {
        if (!g_fps.menu_set || g_fps.count < 1) break;
        const int i = std::clamp(menu_fps_index() + (d > 0 ? 1 : -1), 0, g_fps.count - 1);
        g_fps.menu_set(g_fps.rates[i]);
        save(fps_key(true), std::to_string(g_fps.rates[i]));
        break;
    }
    case ROW_FPSCOUNT:
        if ((d > 0) != ge_draw_fps_counter()) {
            ge_draw_set_fps_counter(d > 0);
            save("fps_counter", d > 0 ? "1" : "0");
        }
        break;
    case ROW_PERF:
        if ((d > 0) != ge_draw_perf_overlay()) {
            ge_draw_set_perf_overlay(d > 0);
            save("perf_overlay", d > 0 ? "1" : "0");
        }
        break;
    case ROW_KEEPLOGS:
        if ((d > 0) != keep_logs_on()) save("keep_logs", d > 0 ? "1" : "0");
        break;
    case ROW_FX:
        if (ge_draw_fx_available() && (d > 0) != ge_draw_fx_shaders()) ge_draw_set_fx_shaders(d > 0);
        break;
    case ROW_SYNC: {
        const int s = ge_draw_sync_mode() + d;
        if (s >= 0 && s <= 4) ge_draw_set_sync_mode(s);
        break;
    }
    case ROW_WIDE_HUD: {   // left / right: Off, HP Bars Centred, On (modes 0, 2, 1)
        static const int mode_of[3] = {0, 2, 1};
        const int pos = std::clamp(wide_hud_pos() + d, 0, 2);
        if (mode_of[pos] != ge_draw_wide_hud_mode()) {
            ge_draw_set_wide_hud_mode(mode_of[pos]); save("wide_hud", std::to_string(mode_of[pos]));
            g_sel_page[page_id()] = g_sel; build_rows();   // Spread Amount shows with it
        }
        break;
    }
    case ROW_WIDE_HUD_AMT: {
        const int v = std::clamp(ge_draw_wide_hud_amount() + d * 10, 10, 100);
        if (v != ge_draw_wide_hud_amount()) { ge_draw_set_wide_hud_amount(v); save("wide_hud_amount", std::to_string(v)); }
        break;
    }
    case ROW_TALL:
        if ((d > 0) != psp_touch_tall_enabled()) { psp_touch_set_tall_enabled(d > 0); save("tall_screen", d > 0 ? "1" : "0"); }
        break;
    case ROW_SPEAKERS: {
        static const int modes[3] = {0, 2, 6};
        const int i = psp_audio_speakers() == 6 ? 2 : psp_audio_speakers() == 2 ? 1 : 0, n = std::clamp(i + (d > 0 ? 1 : -1), 0, 2);
        if (n != i) { psp_audio_set_speakers(modes[n]); save("speakers", n == 0 ? "auto" : std::to_string(modes[n])); }
        break;
    }
    case ROW_REVERB:
        if ((d > 0) != psp_audio_reverb()) { psp_audio_set_reverb(d > 0); save("reverb", d > 0 ? "1" : "0"); }
        break;
    case ROW_MUTE_BG:
        if ((d > 0) != psp_audio_mute_unfocused()) { psp_audio_set_mute_unfocused(d > 0); save("mute_unfocused", d > 0 ? "1" : "0"); }
        break;
    case ROW_LOCK_RING:
        if ((d > 0) != ge_draw_lock_ring()) { ge_draw_enable_lock_ring(d > 0); save("lock_ring", d > 0 ? "1" : "0"); }
        break;
    case ROW_SOFT:
        if ((d > 0) != ge_soft_focus()) { ge_set_soft_focus(d > 0); save("soft_focus", d > 0 ? "1" : "0"); }
        break;
    case ROW_BLOOM:
        if ((d > 0) != ge_draw_bloom()) { ge_draw_set_bloom(d > 0); save("bloom", d > 0 ? "1" : "0"); }
        break;
    case ROW_AA: {
        const int v = std::min(int(POST_AA_SMAA), std::max(0, psp_post_aa() + d));
        if (v != psp_post_aa()) { psp_post_set_aa(v); save("post_aa", std::to_string(v)); }
        break;
    }
    case ROW_SHARP: {
        const int v = std::min(4, std::max(0, psp_post_sharpen() + d));
        if (v != psp_post_sharpen()) { psp_post_set_sharpen(v); save("sharpen", std::to_string(v)); }
        break;
    }
    case ROW_FOV: {
        const int v = std::clamp(ge_fov_offset() + d * 5, k_fov_min, k_fov_max);
        if (v != ge_fov_offset()) { ge_set_fov_offset(v); save("fov", std::to_string(v)); }
        break;
    }
    case ROW_BRIGHT: case ROW_CONTRAST: case ROW_SAT: {
        const Row r = g_rows[size_t(g_sel)];
        const int lo = r == ROW_SAT ? 0 : 50, hi = r == ROW_SAT ? 200 : 150;
        const int cur = r == ROW_BRIGHT ? psp_post_brightness() : r == ROW_CONTRAST ? psp_post_contrast() : psp_post_saturation();
        const int v = std::min(hi, std::max(lo, cur + d * 5));
        if (v == cur) break;
        if (r == ROW_BRIGHT) { psp_post_set_brightness(v); save("brightness", std::to_string(v)); }
        else if (r == ROW_CONTRAST) { psp_post_set_contrast(v); save("contrast", std::to_string(v)); }
        else { psp_post_set_saturation(v); save("saturation", std::to_string(v)); }
        break;
    }
    case ROW_HDR:
        if (!psp_hdr_available()) break;
        if ((d > 0) != psp_hdr_wanted()) { psp_hdr_set_wanted(d > 0); save("hdr", d > 0 ? "1" : "0"); }
        break;
    case ROW_HDR_GAMUT: {
        if (!psp_hdr_available() || !psp_hdr_wanted() || psp_hdr_encoding() == 3) break;
        const int v = std::min(4, std::max(0, psp_hdr_gamut() + d));
        if (v != psp_hdr_gamut()) { psp_hdr_set_gamut(v); save(hdr_key("hdr_gamut").c_str(), std::to_string(v)); }
        break;
    }
    case ROW_HDR_BOOST: {
        if (!psp_hdr_available() || !psp_hdr_wanted()) break;
        const int v = std::min(3, std::max(0, psp_hdr_boost() + d));
        if (v != psp_hdr_boost()) { psp_hdr_set_boost(v); save(hdr_key("hdr_boost").c_str(), std::to_string(v)); }
        break;
    }
    case ROW_HDR_PEAK: {
        if (!psp_hdr_available() || !psp_hdr_wanted()) break;
        if (psp_hdr_encoding() == 3) break;
        const int was = psp_hdr_peak_auto() ? 300 : psp_hdr_peak(), v = std::min(4000, std::max(300, was + d * 100));   // 300 = Auto
        if (v != was) { psp_hdr_set_peak(v < 400 ? 0 : v); save(hdr_key("hdr_peak").c_str(), v < 400 ? "0" : std::to_string(v)); }
        break;
    }
    case ROW_HDR_PAPER: {
        if (!psp_hdr_available() || !psp_hdr_wanted()) break;
        const int was = psp_hdr_paper_auto() ? 70 : psp_hdr_paper(), v = std::min(1000, std::max(70, was + d * 10));   // 70 = Auto
        if (v != was) { psp_hdr_set_paper(v < 80 ? 0 : v); save(hdr_key("hdr_paper").c_str(), v < 80 ? "0" : std::to_string(v)); }
        break;
    }
    case ROW_QUALITY: quality_choose(std::clamp(g_quality + d, int(PSP_Q_AUTO), int(PSP_Q_ULTRA))); break;
    case ROW_SSAO: {
        const int v = std::min(3, std::max(0, psp_fx_ssao() + d));
        if (v != psp_fx_ssao()) { psp_fx_set_ssao(v); save("ssao", std::to_string(v)); }
        break;
    }
    case ROW_RELIEF: case ROW_GRASS: case ROW_TREES: case ROW_CRYSTALS: case ROW_MARKS: case ROW_WATER: case ROW_AIR: {
        const StageFx& f = *stage_fx(g_rows[size_t(g_sel)]); const int v = std::clamp(f.level() + d, 0, 3);
        if (v != f.level()) { f.set(v); save(f.key, std::to_string(v)); }
        break;
    }
    case ROW_CONTACT: {
        const int v = std::min(3, std::max(0, psp_fx_contact() + d));
        if (v != psp_fx_contact()) { psp_fx_set_contact(v); save("contact_shadows", std::to_string(v)); }
        break;
    }
    case ROW_RT_CHAR: {
        if (!psp_rt_available() || psp_rt_quality() == 0) break;
        const int v = std::min(2, std::max(0, psp_rt_char_shadows() + d));
        if (v == psp_rt_char_shadows()) break;
        psp_rt_char_set_shadows(v);
        save("rt_char_shadows", std::to_string(v));
        break;
    }
    case ROW_RT_REFL_FX: {
        if (!psp_rt_available() || psp_rt_refl_quality() < 2) break;
        const bool on = !psp_rt_refl_fx_enabled();
        psp_rt_refl_fx_set_enabled(on);
        save("rt_refl_fx", on ? "1" : "0");
        break;
    }
    case ROW_RT_SOFT: {
        if (!psp_rt_available() || psp_rt_quality() < 2) break;
        const int v = ((psp_rt_softness() + (d > 0 ? 1 : -1)) % 5 + 5) % 5;   // loops: Very Soft -> Sharp and back
        if (v != psp_rt_softness()) { psp_rt_set_softness(v); save("rt_soft", std::to_string(v)); }
        break;
    }
    case ROW_RT: {
        if (!psp_rt_available()) break;
        const int was = psp_rt_quality(), v = std::min(3, std::max(0, was + d));
        if (v == was) break;
        psp_rt_set_quality(v);
        save("rt_shadow_level", std::to_string(v));
        const bool on = v > 0;
        if ((was > 0) == on) break;   // only the off <-> on edge touches the contact row
        // The ray-traced shadows replace the contact shadows: switch those off (remembering the level) and hide their row.
        if (on) {
            if (psp_fx_contact() > 0) save("contact_before_rt", std::to_string(psp_fx_contact()));
            psp_fx_set_contact(0); save("contact_shadows", "0");
        } else {
            auto it = g_saved.find("contact_before_rt");
            const int back = it != g_saved.end() ? std::atoi(it->second.c_str()) : psp_fx_contact();   // on from the start: the contact shadows' level was kept
            psp_fx_set_contact(back); save("contact_shadows", std::to_string(std::min(3, std::max(0, back))));
        }
        build_rows();
        break;
    }
    case ROW_RT_REFL: {
        if (!psp_rt_available()) break;
        const int v = std::min(3, std::max(0, psp_rt_refl_quality() + d));
        if (v == psp_rt_refl_quality()) break;
        psp_rt_refl_set_quality(v);
        save("rt_refl_level", std::to_string(v));
        build_rows();
        break;
    }
    case ROW_SSR: {
        const int v = std::min(3, std::max(0, psp_fx_ssr() + d));
        if (v != psp_fx_ssr()) { psp_fx_set_ssr(v); save("ssr", std::to_string(v)); }
        break;
    }
    case ROW_ANISO: {
        static const int lv[5] = {1, 2, 4, 8, 16};
        int i = 0;
        while (i < 4 && lv[i] < ge_texture_aniso()) ++i;
        i = std::min(4, std::max(0, i + d));
        if (lv[i] != ge_texture_aniso()) { ge_texture_set_aniso(lv[i]); save("aniso", std::to_string(lv[i])); }
        break;
    }
    case ROW_HUD_SCALE: {
        static const int k_pct[4] = {0, 50, 75, 100};
        int i = 0;
        while (i < 3 && k_pct[i] < ge_draw_hud_scale()) i++;
        i = std::clamp(i + d, 0, 3);
        if (k_pct[i] != ge_draw_hud_scale()) { ge_draw_set_hud_scale(k_pct[i]); save("hud_scale", std::to_string(k_pct[i])); }
        break;
    }
    case ROW_UPSCALE: {
        static const char* const keys[4] = {"bilinear", "sharp", "bicubic", "fsr"};
        const int v = std::min(3, std::max(0, psp_post_upscale() + d));
        if (v != psp_post_upscale()) { psp_post_set_upscale(v); save("upscale", keys[v]); }
        break;
    }
    case ROW_FSR_SHARP: {
        const int v = std::min(4, std::max(0, fsr_level() + d));
        if (v != fsr_level()) { psp_post_set_fsr_sharpness(k_fsr_levels[v]); save("fsr_sharp", std::to_string(k_fsr_levels[v])); }
        break;
    }
    case ROW_GLOWSOFT: ge_draw_set_fb_prefilter(d > 0); break;
    case ROW_GLOWPASS: ge_draw_set_fb_snapshot(d > 0); break;
    case ROW_FXL_INT: case ROW_FXL_RAD: {   // steps of 0.25 up to 2, then 0.5 up to 8
        const int w = g_rows[size_t(g_sel)] == ROW_FXL_RAD ? 1 : 0;
        const float v = psp_fx_light_scale(w), st = (d > 0 ? v >= 2.f : v > 2.f) ? 0.5f : 0.25f;
        const float nv = std::min(8.f, std::max(0.f, std::round((v + d * st) / 0.25f) * 0.25f));
        psp_fx_light_set_scale(w, nv);
        char b[16]; std::snprintf(b, sizeof b, "%g", nv);
        save(w ? "env.FX_LIGHT_RADIUS" : "env.FX_LIGHT_INTENSITY", b);   // exported as PSPRECOMP_FX_LIGHT_* at the next start
        break;
    }
    case ROW_RING: {
        const int nx = d > 0 ? 1 : 0;
        const int cur = g_ring_next >= 0 ? g_ring_next : ge_draw_ring_mode();
        if (nx != cur) {
            g_ring_next = nx;
            save("ge_ring", nx ? "map" : "sub");
        }
        break;
    }
    default: break;
    }
    g_dirty = true;
}

int g_built_page = -1;                 // the page build_rows last built (to keep the cursor on the same row when only the rows change)
void build_rows() {
    const bool had = g_built_page == page_id() && g_sel >= 0 && g_sel < int(g_rows.size());
    const Row keep = had ? g_rows[size_t(g_sel)] : ROW_SEC_WINDOW;
    g_rows.clear();
    auto add = [&](Row r) { g_rows.push_back(r); };
    switch (page_id()) {
    case PAGE_DISPLAY:
        add(ROW_SEC_WINDOW); add(ROW_DISPLAY); if (!is_fixed_size()) add(ROW_RES); add(ROW_WIDE); if (g_pending_wide >= 0 ? g_pending_wide != 0 : ge_draw_widescreen()) { add(ROW_WIDE_HUD); if (ge_draw_wide_hud()) add(ROW_WIDE_HUD_AMT); } add(ROW_FOV); if (ge_draw_has_lock_ring() && !psp_vr::headset()) add(ROW_LOCK_RING); if (window_is_tall()) add(ROW_TALL); add(ROW_UPSCALE);
        add(ROW_SEC_PERF);
        if (g_fps.get && g_fps.count > 1) add(ROW_FPS);
#ifdef PSPRECOMP_HAVE_FG
        if (!psp_vr::headset()) {   // a headset paces its own pictures
        add(ROW_FRAME_GEN);
#ifdef __ANDROID__
        add(ROW_FRAME_GEN_ENGINE);
        if (lsfg_chosen()) add(ROW_FRAME_GEN_DLL);
#else
        if (lsfg_chosen() || (g_ls_known && !g_ls.dll.empty())) add(ROW_FRAME_GEN_ENGINE);
#endif
        add(ROW_FRAME_GEN_QUALITY);
        if (!frame_gen_result().empty()) add(ROW_FRAME_GEN_STATUS);
        }
#endif
        if (g_fps.menu_get && g_fps.count > 1) add(ROW_FPS_MENUS);
        add(ROW_VSYNC);
        add(ROW_FPSCOUNT);
        if (std::any_of(g_dbg_toggles.begin(), g_dbg_toggles.end(), [](const PspDebugToggle& t) { return t.hud; })) add(ROW_SEC_HUD);
        for (size_t i = 0; i < g_dbg_toggles.size(); i++) if (g_dbg_toggles[i].hud) g_rows.push_back(Row(ROW_DBG0 + int(i)));
        if (vr_row_wanted() || psp_vr::headset()) add(ROW_SEC_VR);
        if (vr_row_wanted()) add(ROW_VR_ON);
        if (psp_vr::headset()) { add(ROW_VR_VIEW); add(ROW_VR_DIRS); add(ROW_VR_COMFORT); add(ROW_VR_HUD_SIZE); add(ROW_VR_HUD_DIST); add(ROW_VR_WIN_W); add(ROW_VR_WIN_H); add(ROW_VR_HUD_AROUND); add(ROW_VR_MENUS); if (psp_vr::next_rate(0, 1)) add(ROW_VR_RATE); add(ROW_DYNRES); if (can_foveate()) add(ROW_VR_FOVEA); if (can_space_warp()) add(ROW_VR_WARP); }
        break;
    case PAGE_GRAPHICS:
        add(ROW_QUALITY); if (psp_game_module()->benchmark_env) add(ROW_BENCH);
        add(ROW_SEC_QUALITY); add(ROW_SCALE_MENU); add(ROW_SCALE); add(ROW_HUD_SCALE); add(ROW_DYNRES); add(ROW_ANISO); add(ROW_SOFT); add(ROW_BLOOM);
        add(ROW_SEC_AA); add(ROW_AA); add(ROW_SHARP);
        texpacks_refresh();
        add(ROW_SEC_TEX);   // packs: switch, install one from a file, delete
        if (texpack_row_wanted()) add(ROW_TEXPACK);
        if (texpack_download_wanted()) add(ROW_TEXPACK_DOWNLOAD);
        { std::lock_guard<std::mutex> lk(g_tpi_mu); if (!g_tpi_text.empty()) add(ROW_TEXPACK_INSTALL_STATUS); }
        add(ROW_SUB_ADV_GFX);
        break;
    case PAGE_ADV_GFX:
        texpacks_refresh();
        add(ROW_SEC_TEX); add(ROW_TEXPACK_INSTALL);
        { std::lock_guard<std::mutex> lk(g_tpi_mu); if (!g_tpi_text.empty()) add(ROW_TEXPACK_INSTALL_STATUS); }
        if (!texpack_deletable().empty()) add(ROW_TEXPACK_DEL);
        add(ROW_ASTC_GPU);
        if (renderer_row_wanted()) { add(ROW_SEC_ENGINE); add(ROW_RENDERER); }
        break;
    case PAGE_IMAGE:
        add(ROW_SEC_COLOUR); add(ROW_BRIGHT); add(ROW_CONTRAST); add(ROW_SAT);
        add(ROW_SEC_HDR); add(ROW_SUB_HDR);
        break;
    case PAGE_HDR:
        add(ROW_HDR); add(ROW_HDR_BOOST); add(ROW_HDR_GAMUT); add(ROW_HDR_PEAK); add(ROW_HDR_PAPER);
        break;
    case PAGE_EFFECTS:
        add(ROW_SEC_LIGHT); add(ROW_SSAO);
        if (!psp_rt_active()) add(ROW_CONTACT);   // ray-traced shadows replace them
        if (!psp_rt_refl_active()) add(ROW_SSR);  // ray-traced reflections replace them
        add(ROW_SEC_RT); add(ROW_SUB_RT);
        add(ROW_SUB_ADV_FX);
        break;
    case PAGE_ADV_FX:
        for (const StageFx& f : k_stage_fx) add(f.row);
        break;
    case PAGE_KEYS:
        add(ROW_SEC_KEYS_BASIC);
        for (int i = 0; i < padmap::kNumBasic; i++) g_rows.push_back(Row(ROW_KEYMAP0 + i));
        add(ROW_SEC_KEYS_MOVE);
        for (int i = padmap::kNumBasic; i < padmap::kNumActions; i++) g_rows.push_back(Row(ROW_KEYMAP0 + i));
        add(ROW_KM_FIXED); add(ROW_KM_RESET);
        break;
    case PAGE_PADMAP:
        g_pm_pad = psp_input_layout_pad();
        if (!g_pm_pad.present) { add(ROW_PM_NOPAD); break; }
        add(ROW_PM_INFO);
        add(ROW_PM_LR);
        add(ROW_SEC_PM_BASIC);
        for (int i = 0; i < padmap::kNumBasic; i++) g_rows.push_back(Row(ROW_PM0 + i));
        add(ROW_SEC_PM_EXTRA);
        for (int i = padmap::kNumBasic; i < padmap::kNumActions; i++) g_rows.push_back(Row(ROW_PM0 + i));
        add(ROW_PM_RESET);
        break;
    case PAGE_RT:
        add(ROW_RT); add(ROW_RT_SOFT); add(ROW_RT_CHAR); add(ROW_RT_REFL); add(ROW_RT_REFL_FX);
        break;
    case PAGE_CONTROLS:
        add(ROW_SEC_PAD); add(ROW_PROMPTS); add(ROW_VIBRATION); if (psp_rumble_event_count() > 0) add(ROW_VIB_PAGE); add(ROW_PADMAP_PAGE);
        add(ROW_SEC_KEYBOARD); add(ROW_KEYS_INFO); if (!g_touch_ui) add(ROW_MOUSE_CAM);
        if (g_touch_ui) { add(ROW_SEC_TOUCH); add(ROW_TOUCH); add(ROW_TOUCH_DPAD); add(ROW_TOUCH_EDIT); }
        add(ROW_SUB_ADV_CTRL);
        break;
    case PAGE_ADV_CTRL:
        add(ROW_SEC_PAD); add(ROW_P1_PAD); add(ROW_LR_BUTTONS); add(ROW_CHORD); add(ROW_TEST_CTRL);
        break;
    case PAGE_GPU:
        add(ROW_SEC_DRIVER); add(ROW_GPU); if (!psp_gpu::bundled()) { if (psp_gpu::has_feed()) add(ROW_GPU_GET); add(ROW_GPU_FILE); if (psp_game_module()->benchmark_env) add(ROW_GPU_CMP); add(ROW_GPU_DEL); }   // the headset's app brings its own: the others do not run there
        break;
    case PAGE_NETWORK:
        net_load();
        add(ROW_SEC_SERVER); add(ROW_NET_MODE);
        if (g_net_pro) { add(ROW_PRO_SERVER); if (pro_preset_index() >= k_pro_presets_n) add(ROW_PRO_ADDR); add(ROW_PRO_BUILTIN); add(ROW_PRO_STATUS); }   // (PPSSPP's Networking page: the rest is under Advanced)
        else if (g_net_internet) { add(ROW_NET_SERVER); add(ROW_NET_ROOM); }
        else { add(ROW_NET_PEERS); }
        add(ROW_NET_DELAY);
        add(ROW_NET_ROLLBACK);
        add(ROW_NET_STATUS);
        if (!g_net_internet && !g_net_pro) { add(ROW_NET_UPNP); add(ROW_NET_UPNP_STATUS); }   // direct play needs the port reachable
        add(ROW_NET_PING);
        add(ROW_SEC_SPECTATE); add(ROW_SPEC_ON); add(ROW_SPEC_NAME); add(ROW_SPEC_RANK); add(ROW_SPEC_BG); add(ROW_SPEC_WEB); add(ROW_SPEC_DISCORD_LINK);
        if (psp_discord::available()) { add(ROW_SEC_DISCORD); add(ROW_DISCORD); add(ROW_DISCORD_STATUS); }
        add(ROW_SUB_ADV_NET);
        break;
    case PAGE_ADV_NET:
        net_load();
        add(ROW_SEC_SERVER); add(ROW_NET_AUTOSYNC);
        if (g_net_pro) {   // PPSSPP's Networking page
            add(ROW_SEC_PRO);
            add(ROW_PRO_OFFSET); add(ROW_PRO_MINTO); add(ROW_PRO_FORCED);
            add(ROW_NET_UPNP); add(ROW_NET_UPNP_STATUS); add(ROW_PRO_ORI);
            add(ROW_PRO_NICK); add(ROW_PRO_MAC); add(ROW_PRO_CHAN); add(ROW_PRO_EXT); add(ROW_PRO_RELAY);
        }
        add(ROW_SEC_SPECTATE); add(ROW_SPEC_SERVER); add(ROW_SPEC_RECOVERY); add(ROW_SPEC_RESTORE); if (psp_spectate_cfg::delete_available()) add(ROW_SPEC_DELETE);
        break;
    case PAGE_CLOUD:
        cloud_load();
        if (psp_cloud_svc::initialised()) {
            using P = psp_cloud_svc::Provider;
            add(ROW_SEC_SYNC); add(ROW_CLOUD_PROVIDER);
            if (g_cloud.provider == P::Folder) add(ROW_CLOUD_FOLDER);
            else if (g_cloud.provider == P::WebDav) { add(ROW_CLOUD_URL); add(ROW_CLOUD_USER); add(ROW_CLOUD_PASS); }
            else if (g_cloud.provider == P::Google) add(ROW_CLOUD_GOOGLE);
            if (g_cloud.provider != P::Off) { add(ROW_CLOUD_AUTO); add(ROW_CLOUD_REPLAYS); add(ROW_CLOUD_NOW); }
            add(ROW_CLOUD_STATUS);
            if (psp_cloud_svc::status().conflicts > 0) add(ROW_CLOUD_CONFLICTS);
        } else add(ROW_CLOUD_STATUS);     // cloud sync is not running in this session (PSPRECOMP_CLOUD=0)
        break;
    case PAGE_SAVES: {
        if (!g_saves_env) {
            const psp_saves::Env e = psp_cloud_glue_saves_env();
            if (!e.saves_root.empty()) { g_saves.set_env(e); g_saves.reset(); g_saves_env = true; }
        }
        if (!g_saves_env) { add(ROW_EXT0); break; }   // an Info row: the game has not started yet
        const size_t n = std::min<size_t>(g_saves.rows().size(), size_t(ROW_EXT_END - ROW_EXT0 + 1));
        for (size_t i = 0; i < n; i++) g_rows.push_back(Row(ROW_EXT0 + int(i)));
        g_sel_page[PAGE_SAVES] = g_saves.sel();
        break;
    }
    case PAGE_MODS:
        mods_load();
        if (!g_installers.empty() || !uninstallable().empty()) add(ROW_SUB_MODINST);
        if (g_picks.groups) add(ROW_SUB_PICKS);
        if (g_mods_info) add(ROW_MODS_FP);
        for (size_t i = 0; i < g_mod_opts.size() && i < 8; i++) add(Row(ROW_MODOPT0 + int(i)));   // options first: they are not installed mods
        add(ROW_SEC_MODS);
        if (g_mods.empty()) add(ROW_MODS_NONE);
        for (size_t i = 0; i < g_mods.size(); i++) g_rows.push_back(Row(ROW_MOD0 + int(i)));
        break;
    case PAGE_MODINST:
        mods_load();
        for (size_t i = 0; i < g_installers.size(); i++) if (inst_row_shown(i)) add(Row(ROW_MOD_INSTALL + int(i)));
        if (!g_install_text.empty()) add(ROW_MOD_INSTALL_STATUS);
        if (!uninstallable().empty()) add(ROW_MOD_UNINSTALL);
        break;
    case PAGE_DEBUG:
        if (report_wanted()) add(ROW_REPORT);
        add(ROW_PERF); add(ROW_KEEPLOGS); add(ROW_FX);
        for (size_t i = 0; i < g_dbg_toggles.size(); i++) if (g_dbg_toggles[i].under_fx) g_rows.push_back(Row(ROW_DBG0 + int(i)));   // (the Jecht combo helper)
        add(ROW_SYNC); add(ROW_RING); add(ROW_GLOWSOFT); add(ROW_GLOWPASS); add(ROW_FXL_INT); add(ROW_FXL_RAD);
        add(ROW_DBG_CHORD);
        for (size_t i = 0; i < g_dbg_toggles.size(); i++) if (!g_dbg_toggles[i].under_fx && !g_dbg_toggles[i].group && !g_dbg_toggles[i].hud) g_rows.push_back(Row(ROW_DBG0 + int(i)));
        for (size_t k = 0; k < g_dbg_groups.size(); k++) g_rows.push_back(Row(ROW_GRP0 + int(k)));
        add(ROW_SEC_DEV);
        for (int c = 0; c < EC_COUNT; c++) g_rows.push_back(Row(ROW_SUB_ENV0 + c));
        add(ROW_RESET_ALL);
        break;
    case PAGE_REPORT:
        add(ROW_REP_DESC); add(ROW_REP_TITLE); add(ROW_REP_DUMP); add(ROW_REP_CONTACT); add(ROW_REP_CRASHASK); add(ROW_REP_FILES); add(ROW_REP_SEND);
        if (psp_report::status().state != psp_report::Status::Idle) add(ROW_REP_STATUS);
        break;
    case PAGE_DBGGRP:
        for (size_t i = 0; i < g_dbg_toggles.size(); i++)
            if (g_dbg_toggles[i].group && g_dbg_group < int(g_dbg_groups.size()) && g_dbg_groups[size_t(g_dbg_group)] == g_dbg_toggles[i].group) g_rows.push_back(Row(ROW_DBG0 + int(i)));
        break;
    case PAGE_ENV0: case PAGE_ENV0 + 1: case PAGE_ENV0 + 2: case PAGE_ENV0 + 3: case PAGE_ENV0 + 4: case PAGE_ENV0 + 5:
    case PAGE_ENV0 + 6: case PAGE_ENV0 + 7: case PAGE_ENV0 + 8: case PAGE_ENV0 + 9: case PAGE_ENV0 + 10: {
        const size_t n = std::min<size_t>(env_cat_opts(page_id() - PAGE_ENV0).size(), size_t(ROW_ENV_END - ROW_ENV0 + 1));
        for (size_t i = 0; i < n; i++) g_rows.push_back(Row(ROW_ENV0 + int(i)));
        break;
    }
    default:   // PAGE_SYSTEM
        add(ROW_SEC_GAME);
        add(ROW_VOLUME); add(ROW_SPEAKERS); add(ROW_REVERB); add(ROW_MUTE_BG);
        if (voice_row_wanted()) add(ROW_VOICE);
        add(ROW_UPDATES); if (!g_credits.empty()) add(ROW_CREDITS_PAGE); add(ROW_RESET_DEFAULTS);
        add(ROW_SEC_ACH); add(ROW_ACH_ON);
        if (psp_ach::enabled()) {
            if (psp_ach::logged_in()) add(ROW_ACH_LOGOUT);
            else { add(ROW_ACH_USER); add(ROW_ACH_PASS); }
            add(ROW_ACH_STATUS);
        }
        add(ROW_SEC_SESSION); add(ROW_QUIT);
        break;
    case PAGE_VIB:
        add(ROW_SEC_PAD); for (int i = 0; i < psp_rumble_event_count() && i < 16; i++) add(Row(ROW_VIBEV0 + i));
        add(ROW_VIB_RESET);
        break;
    case PAGE_PICKS:
        picks_load();
        add(ROW_PICK_INSTALL);
        if (!g_install_text.empty()) add(ROW_MOD_INSTALL_STATUS);
        if (!g_pick_items.empty()) add(ROW_PICK_GROUP);
        for (size_t i = 0; i < g_pick_items.size() && i <= size_t(ROW_PICK_END - ROW_PICK0); i++) add(Row(ROW_PICK0 + int(i)));
        if (!g_pick_items.empty()) { add(ROW_PICK_DEL); if (picks_off()) add(ROW_PICK_CLEAN); }
        break;
    case PAGE_CREDITS:
        for (size_t i = 0; i < g_credits.size() && i <= size_t(ROW_CREDIT_END - ROW_CREDIT0); i++) add(Row(ROW_CREDIT0 + int(i)));
        break;
    case PAGE_CHEATS:
        add(ROW_SEC_CHEATS); for (size_t i = 0; i < g_cheats.size() && i < 16; i++) add(Row(ROW_CHEAT0 + int(i)));
        break;
    }
    g_sel = std::clamp(g_sel_page[page_id()], 0, std::max(0, int(g_rows.size()) - 1));
    if (page_id() == PAGE_SAVES) { g_built_page = page_id(); while (g_sel + 1 < int(g_rows.size()) && is_section(g_rows[size_t(g_sel)])) ++g_sel; return; }
    if (had) for (size_t i = 0; i < g_rows.size(); ++i) if (g_rows[i] == keep) { g_sel = int(i); break; }   // same row, wherever it moved to
    g_built_page = page_id();
    while (g_sel + 1 < int(g_rows.size()) && is_section(g_rows[size_t(g_sel)])) ++g_sel;   // never rest on a caption
}

// ---- the screen ------------------------------------------------------------------------------------------------
psp_sddialog::SettingsView g_view;
std::shared_ptr<psp_sddialog::Canvas> g_canvas;   // what it is drawn on
int64_t g_closed_at = 0;               // when the screen was closed; 0: it is open, or what it keeps is freed already
std::vector<psp_sddialog::SetRow> g_set_rows;   // the rows as drawn (rebuilt when something changes, and every 250 ms)
int64_t g_rows_next = 0;
int g_device = 0;                      // 0 pad, 1 keyboard / mouse, 2 touch: what the hints show
int g_hover_row = -1, g_hover_cat = -1, g_hover_part = 0, g_press_row = -1;
bool g_hover_back = false;
int g_dlg_kind = 0;                    // 0: the restart question, 1: Debug > Reset All (Yes / No), 2: the crash question, 3: key / button capture, 4: System > Reset to Default Settings (Yes / No)
bool g_dlg_open = false;               // the "restart now?" question is showing
int g_dlg_sel = 0, g_dlg_hover = -1;
bool g_focus_tabs = true;              // the category list (left) has the focus; Confirm / Right open the category, Back returns here
bool g_closing = false;                // the close animation is running (the game stays paused until it ends)
std::atomic<bool> g_request_open{false};
std::atomic<bool> g_request_saves{false};   // open on Settings > Saves (the save list's Triangle)
std::atomic<unsigned> g_open_serial{0};
std::atomic<bool> g_gate_dirty{false};

void set_open(bool open);
// ---- Test Controls: a full-screen PSP that lights what the input reads (SetTest, draw_test in psp_settings_render.inc) ----
struct TestState {
    std::atomic<bool> active{false};
    int player = 0;
    int view = 0;                         // compact canvases: 0 the PSP, 1 the controller panel
    int64_t exit_t0 = 0, next_t0 = 0;     // when the Start+Select / L+R hold began (0 = not held)
    int64_t view_t0 = 0; bool view_done = false;   // the Select + R hold (PSP / Controller view)
    bool next_done = false;               // the L+R hold already switched; wait for a release
    PspInputSample sample;
} g_test;
constexpr uint32_t T_SELECT = 0x0001, T_START = 0x0008, T_L = 0x0100, T_R = 0x0200;
void test_begin() {
    g_test.player = 0; g_test.view = 0; g_test.view_t0 = 0; g_test.view_done = false; g_test.exit_t0 = g_test.next_t0 = 0; g_test.next_done = false;
    g_test.sample = PspInputSample{};
    g_test.active = true;
    g_dirty = true;
    std::fprintf(stderr, "[SETTINGS] test controls open\n");
}
void test_end() {
    if (!g_test.active.exchange(false)) return;
    g_dirty = true;
    std::fprintf(stderr, "[SETTINGS] test controls closed\n");
}
void test_set_player(int p) {
    const int n = psp_input_sample_players();
    g_test.player = ((p % n) + n) % n;
    g_test.exit_t0 = g_test.next_t0 = 0;
    g_dirty = true;
}
void test_tick(int64_t t) {   // the holds: Start + Select 2 s leaves, L + R 1 s is the next player
    psp_input_sample(g_test.player, &g_test.sample);
    const uint32_t b = g_test.sample.buttons;
    uint32_t any = 0;   // leaving works from any player's input (a player with no device cannot press anything)
    for (int i = 0; i < psp_input_sample_players(); ++i) { PspInputSample o; psp_input_sample(i, &o); any |= o.buttons; }
    if ((b & (T_START | T_SELECT)) == (T_START | T_SELECT) || (any & (T_START | T_SELECT)) == (T_START | T_SELECT)) {
        if (!g_test.exit_t0) g_test.exit_t0 = t;
        if (t - g_test.exit_t0 >= 2000) { g_test.exit_t0 = 0; test_end(); return; }
    } else g_test.exit_t0 = 0;
    if ((b & (T_L | T_R)) == (T_L | T_R) && !g_test.exit_t0) {
        if (!g_test.next_t0) g_test.next_t0 = t;
        if (!g_test.next_done && t - g_test.next_t0 >= 1000) { g_test.next_done = true; test_set_player(g_test.player + 1); }
    } else { g_test.next_t0 = 0; g_test.next_done = false; }
    if ((b & (T_SELECT | T_R | T_START | T_L)) == (T_SELECT | T_R) && !g_test.exit_t0) {   // Select + R (only) for 1 s: the other view
        if (!g_test.view_t0) g_test.view_t0 = t;
        if (!g_test.view_done && t - g_test.view_t0 >= 1000) { g_test.view_done = true; g_test.view ^= 1; g_dirty = true; }
    } else { g_test.view_t0 = 0; g_test.view_done = false; }
}
bool report_wanted() { const char* o = ENV_HOT("PSPRECOMP_REPORT_OLD"); return !(o && o[0] && o[0] != '0'); }
// Debug > Report an issue > Send: hands the text and the facts only this file knows to psp_report (worker thread).
psp_report::Params report_base_params(const std::string& title, const std::string& desc, bool dump) {
    psp_report::Params p;
    p.title = title;
    p.description = desc;
    p.include_dump = dump;
    if (g_rep_contact) p.contact = psp_report::contact_lines();
    if (SDL_Window* w = win()) {
        int dw = 0, dh = 0, ww = 0, wh = 0;
        SDL_GetWindowSize(w, &ww, &wh);
        psp_gl_drawable_size(w, &dw, &dh);
        p.extra.push_back({"resolution", std::to_string(ww) + "x" + std::to_string(wh) + " (drawable " + std::to_string(dw) + "x" + std::to_string(dh) + ")"});
        p.extra.push_back({"video_driver", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : ""});
    }
    p.extra.push_back({"renderer", renderer_vulkan_at_start() ? "Vulkan" : "OpenGL"});
    std::string on, groups;
    for (const PspDebugToggle& t : g_dbg_toggles) {
        if (t.get() == t.def) continue;
        on += std::string(on.empty() ? "" : ", ") + (t.group ? std::string(t.group) + ": " : std::string()) + t.label + "=" + (t.get() ? "on" : "off");
    }
    p.extra.push_back({"tag_team_and_debug_switches_changed", on.empty() ? "none" : on});
    p.extra.push_back({"fps_setting", g_fps.get ? std::to_string(g_fps.get()) : ""});
    p.extra.push_back({"net_mode", g_net_internet ? "internet" : "lan"});
    p.extra.push_back({"cloud_sync", "provider " + std::to_string(int(g_cloud.provider))});
    for (const auto& kv : g_saved) {   // the saved settings are in settings.ini; a few that decide how the game looks
        if (kv.first == "renderer" || kv.first == "gpu_driver") p.extra.push_back({"saved_" + kv.first, kv.second});
    }
    return p;
}
void report_send() {
    if (g_rep_desc.empty() || psp_report::status().state == psp_report::Status::Working) return;
    if (!psp_report::start(report_base_params(g_rep_title, g_rep_desc, g_rep_dump))) return;
    g_sel_page[page_id()] = g_sel;
    build_rows();
    g_dirty = true;
}
// Every tick (also with the menu closed): a finished report opens its issue and says so.
void report_tick() {
    if (!psp_report::take_finished()) { static unsigned seen = 0; const unsigned r = psp_report::status().rev; if (r != seen) { seen = r; g_dirty = true; } return; }
    const psp_report::Status st = psp_report::status();
    g_dirty = true;
    if (g_crash_stage == 1) {   // the crash question's report: the result goes into its dialog (no browser)
        g_crash_stage = st.state == psp_report::Status::Done ? 2 : 3;
        g_crash_result = st.text + (st.issue_url.empty() ? "" : "\n" + st.issue_url);
        g_dlg_sel = 0;
        std::fprintf(stderr, "[CRASHREPORT] %s: %s\n", g_crash_stage == 2 ? "sent" : "not sent", st.text.c_str());
        return;
    }
    if (st.state == psp_report::Status::Done) {
        std::fprintf(stderr, "[REPORT] opening %s\n", st.issue_url.c_str());
        g_rep_title.clear(); g_rep_desc.clear();   // sent: the next report starts empty (a failed one keeps the text for a retry; the Include my names switch is a setting and stays)
        ge_draw_toast(st.text.c_str(), 5000);
        if (!st.issue_url.empty() && !ENV_HOT("PSPRECOMP_REPORT_NO_OPEN") && SDL_OpenURL(st.issue_url.c_str()) != 0)
            ge_draw_toast(("Open " + st.issue_url + " in a browser").c_str(), 6000);
    } else {
        ge_draw_toast("The report was not sent: see Debug > Report an issue", 5000);
    }
    if (g_open.load()) { g_sel_page[page_id()] = g_sel; build_rows(); }
}
bool restart_supported() {
#if defined(_WIN32) || defined(__ANDROID__)
    return false;
#else
    return true;
#endif
}
// Starts the game again the way it was started (run.sh exports the command; without it the same program and arguments).
#if !defined(_WIN32) && !defined(__ANDROID__)
std::vector<std::string> g_launch_env;   // the environment as the player started the game, before the saved settings are exported into it
#endif
void restart_now() {
#if !defined(_WIN32) && !defined(__ANDROID__)
    std::fprintf(stderr, "[SETTINGS] restarting the game\n");
    std::fflush(stderr);
    psp_crash::mark_clean_exit();
    // Our own exports must not come back as the player's launch options (a 2x render scale the quality preset then kept). PSPRECOMP_RESTART_ENV_OLD=1: they do.
    std::vector<char*> launch_env;
    for (std::string& e : g_launch_env) launch_env.push_back(e.data());
    launch_env.push_back(nullptr);
    char** const now_env = environ;
    if (!std::getenv("PSPRECOMP_RESTART_ENV_OLD")) environ = launch_env.data();
    if (const char* cmd = ENV_HOT("PSPRECOMP_RESTART_CMD")) { if (cmd[0]) execl("/bin/sh", "sh", "-c", cmd, static_cast<char*>(nullptr)); }
    else {
        std::ifstream f("/proc/self/cmdline", std::ios::binary);
        std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::vector<std::string> args;
        for (size_t a = 0; a < all.size();) { const size_t z = all.find('\0', a); args.push_back(all.substr(a, z == std::string::npos ? std::string::npos : z - a)); if (z == std::string::npos) break; a = z + 1; }
        std::vector<char*> av;
        for (std::string& a : args) av.push_back(a.data());
        av.push_back(nullptr);
        if (!av.empty() && av[0]) execv("/proc/self/exe", av.data());
    }
    environ = now_env;
    std::fprintf(stderr, "[SETTINGS] restart failed\n");
    ge_draw_toast("Could not restart: start the game again by hand", 3500);
#endif
}
void reset_all_debug() {   // Debug > Reset All: every setting of the Debug page back to its default, saved
    ge_draw_set_perf_overlay(false); save("perf_overlay", "0");
    save("keep_logs", "0");
    if (ge_draw_fx_available()) ge_draw_set_fx_shaders(true);
    ge_draw_set_sync_mode(0);
    g_ring_next = 0; save("ge_ring", "sub");
    ge_draw_set_fb_prefilter(true); ge_draw_set_fb_snapshot(true);
    psp_fx_light_set_scale(0, 2.5f); save("env.FX_LIGHT_INTENSITY", "2.5");
    psp_fx_light_set_scale(1, 1.5f); save("env.FX_LIGHT_RADIUS", "1.5");
    psp_ctrl_set_chord_ms(70); save("chord_ms", "70");
    for (const PspDebugToggle& t : g_dbg_toggles) if (t.get() != t.def) t.set(t.def);
    for (int c = 0; c < EC_COUNT; c++) for (const EnvOpt* o : env_cat_opts(c)) if (!env_current(*o).empty()) { env_set(*o, ""); g_restart_pending = true; }
    ge_draw_toast("Debug settings reset", 2000);
}
void reset_all_settings() {   // System > Reset to Default Settings: settings.ini back to a fresh one (texture pack choice kept; saves and mods are other files)
    reset_all_debug();
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN");   // the saved mode exported at the start: a restart inherits the environment
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN_ENGINE");
    psp_plat::unsetenv_("PSPRECOMP_FRAME_GEN_QUALITY");
    g_fg_undo = g_fg_restart = false;
    g_fg_status.clear();
    for (auto it = g_saved.begin(); it != g_saved.end();) {
        if (it->first.rfind("texture_pack", 0) == 0 || it->first.rfind("mod", 0) == 0) ++it; else it = g_saved.erase(it);
    }
    g_saved["auto_once"] = "1";   // (Quality is Automatic now anyway: what is picked from here on stays)
    write_file("*", "defaults");
    for (int m = 0; m < 2; ++m) { g_fps_env[m] = 0; psp_plat::unsetenv_(m ? "PSPRECOMP_MENU_FPS" : "PSPRECOMP_FPS"); }   // (a saved cap was exported at the start)
    fps_apply();
    psp_vsync_set_auto();
    psp_audio_set_speakers(0);
    psp_audio_set_reverb(true);
    psp_ach::set_enabled(true);
    g_restart_pending = true;   // most of the rest is read at the start
    ge_draw_toast("Settings reset to default", 2500);
}
void bench_send() {   // the results and what the device is; no logs, no names (psp_report.cpp leaves the files out for this kind)
    psp_report::Params p; p.kind = "benchmark"; p.title = "Benchmark"; p.include_dump = false;
    const PspHardware h = quality_hardware();
    char v[120];
    std::snprintf(v, sizeof v, "%s, %.1f GB video memory, %d threads, %.1f GB memory", h.discrete ? "card" : h.ray_query ? "shared, ray query" : "shared", h.vram_gb, h.threads, h.ram_gb);
    p.extra.push_back({"hardware", v});
    int dw = 0, dh = 0; if (SDL_Window* w = win()) psp_gl_drawable_size(w, &dw, &dh);
    p.extra.push_back({"resolution", std::to_string(dw) + "x" + std::to_string(dh)});
    p.extra.push_back({"renderer", renderer_vulkan_at_start() ? "Vulkan" : "OpenGL"});
    p.extra.push_back({"stage", std::to_string(psp_stage_id())});
    p.extra.push_back({"most_fps", std::to_string(g_bench.cap)});
    p.extra.push_back({"frame_generation", std::to_string(int(frame_gen_choice()))});
    for (int q = PSP_Q_LOW; q < PSP_Q_COUNT; ++q) if (g_bench.n[q]) {
        std::snprintf(v, sizeof v, "%.1f fps, slowest second %.1f, GPU %.2f ms", g_bench.fps_sum[q] / g_bench.n[q], g_bench.low[q], g_bench.gpu_sum[q] / g_bench.n[q]);
        p.extra.push_back({k_quality_keys[q], v});
    }
    p.extra.push_back({"advice", std::string(k_quality_keys[g_bench.pick]) + " " + std::to_string(g_bench.pick_fps)});
    p.retry = false;   // the game is about to close
    g_bench.sending = true;
    ge_draw_toast("Sending the benchmark results...", 60000);
    psp_report::send_background(p, [](bool ok) { g_bench_sent = ok ? 1 : -1; });
}
// ---- the crash question (g_dlg_kind 2): shown once at start when the run before ended abnormally (psp_crashreport.cpp) ----
void crash_send() {
    const psp_crash::Previous& pv = psp_crash::previous();
    psp_report::Params p = report_base_params("Crash report: " + pv.reason,
        (g_crash_note.empty() ? std::string("(no note) ") : "Player's note: " + g_crash_note + "\n") + "\nSent from the crash question at the start after a run that ended abnormally: " + pv.reason + ".", false);
    p.crash_since = long(pv.start ? pv.start : 1);
    p.extra.push_back({"previous_run_end", pv.reason});
    size_t pos = 0;
    while (pos < pv.detail.size()) {
        size_t nl = pv.detail.find('\n', pos);
        if (nl == std::string::npos) nl = pv.detail.size();
        const std::string line = pv.detail.substr(pos, nl - pos);
        const size_t eq = line.find('=');
        if (eq != std::string::npos) p.extra.push_back({line.substr(0, eq), line.substr(eq + 1)});
        pos = nl + 1;
    }
    if (psp_report::start(p)) { g_crash_stage = 1; std::fprintf(stderr, "[CRASHREPORT] sending the report (answer: Send)\n"); }
    else { g_crash_stage = 3; g_crash_result = "Another report is still being sent."; }
}
void crash_close() {
    g_crash_stage = -1; g_dlg_open = false; g_dlg_kind = 0; g_dlg_hover = -1;
    g_dirty = true;
    set_open(false);
}
std::string crash_text() {
    const std::string& why = psp_crash::previous().reason;
    switch (g_crash_stage) {
    case 0:
        return "The game closed unexpectedly last time (" + why + ").\nSend a bug report? It holds the logs of that run; your user name and passwords are removed.\nNothing is sent unless you choose Send." +
               (g_crash_note.empty() ? std::string() : "\nYour note: " + g_crash_note);
    case 1: return "Sending the report...";
    case 2: return "Report sent. Thank you!\n" + g_crash_result;
    default: return "The report was not sent.\n" + g_crash_result;
    }
}
std::vector<std::string> crash_buttons() {
    switch (g_crash_stage) {
    case 0: return {"Send report", "Add a note", "Don't ask again", "Not now"};   // the last one is Back
    case 1: return {"Close"};
    case 3: return {"Try again", "Close"};
    default: return {"Close"};
    }
}
void crash_choose(int i) {
    if (g_crash_stage == 0) {
        if (i == 0) { crash_send(); g_dlg_sel = 0; }
        else if (i == 1) { edit_begin(10); }
        else if (i == 2) { g_crash_ask = false; save("crash_report_ask", "0"); std::fprintf(stderr, "[CRASHREPORT] answer: Don't ask again\n"); crash_close(); }
        else { std::fprintf(stderr, "[CRASHREPORT] answer: Not now\n"); crash_close(); }
    } else if (g_crash_stage == 3 && i == 0) { crash_send(); g_dlg_sel = 0; }
    else crash_close();   // (a report still being sent carries on in the background)
    g_dirty = true;
}
void open_category(int page);
// ---- cloud sync prompts: g_dlg_kind 5 = the offer (sync is not set up), 6 = a save changed on two devices ----
std::atomic<int> g_cloud_prompt_req{0};          // bit 0: a save list is open (a conflict may be asked), bit 1: the Load list (the offer may be asked)
bool g_cloud_offer_on = true;                    // settings.ini cloud_offer: "Do not show me this again" sets it to 0
bool g_cloud_offer_shown = false;                // asked once per run
std::set<std::string> g_conflict_asked;          // conflicts already shown this run (Decide later is not asked again until the next start)
psp_saves::Compare g_conflict_cmp;               // the conflict the popup shows
std::string g_conflict_suffix;
int g_conflict_more = 0;
bool conflict_prepare() {   // the first conflict not asked yet: its comparison goes into g_conflict_cmp
    if (!psp_cloud_svc::initialised()) return false;
    const psp_cloud_svc::Status st = psp_cloud_svc::status();
    int left = 0;
    const psp_cloud::Item* pick = nullptr;
    for (const auto& it : st.items) {
        if (it.action != psp_cloud::Action::Conflict || g_conflict_asked.count(it.suffix)) continue;
        if (!pick) pick = &it; else ++left;
    }
    if (!pick) return false;
    const psp_saves::Env e = psp_cloud_glue_saves_env();
    psp_savemgr::SaveInfo mine;
    bool have = false;
    for (const auto& s : psp_savemgr::scan(e.saves_root, false)) if (s.suffix == pick->suffix) { mine = s; have = true; break; }
    g_conflict_suffix = pick->suffix;
    g_conflict_more = left;
    g_conflict_cmp = psp_saves::compare_conflict(psp_saves::slot_label(pick->suffix), e.device_name, have ? &mine : nullptr,
                                                 have ? psp_savemgr::save_summary(mine.path) : std::string(), *pick, left);
    return true;
}
std::vector<std::string> cloud_prompt_buttons() {
    // Google Drive only; WebDAV and a synced folder are set up in Settings > Cloud
    if (g_dlg_kind == 5) return {"Google Drive", "Not now", "Never"};
    std::vector<std::string> b = {"Keep this device", "Use the cloud"};
    if (g_conflict_more > 0) b.push_back("Keep newer of each");
    b.push_back("Decide later");
    return b;
}
std::string cloud_prompt_text() {
    if (g_dlg_kind == 6) return g_conflict_cmp.text;
    return "Keep your saves the same on every device. More options in Settings > Cloud.";
}
void cloud_prompt_close() { g_dlg_open = false; g_dlg_kind = 0; g_dlg_hover = -1; g_dirty = true; }
void conflict_resolve_all_newer() {
    for (const auto& it : psp_cloud_svc::status().items) {
        if (it.action != psp_cloud::Action::Conflict) continue;
        psp_cloud_svc::resolve(it.suffix, it.remote.mtime > it.local_mtime ? psp_cloud::Choice::KeepRemote : psp_cloud::Choice::KeepLocal);
        g_conflict_asked.insert(it.suffix);
    }
}
void cloud_prompt_choose(int i) {
    const std::vector<std::string> b = cloud_prompt_buttons();
    if (i < 0 || i >= int(b.size())) return;
    g_dlg_hover = -1;
    if (g_dlg_kind == 5) {
        std::fprintf(stderr, "[CLOUD] offer answer: %s\n", b[size_t(i)].c_str());
        if (i == 0) {
            cloud_load();
            g_cloud.provider = psp_cloud_svc::Provider::Google;
            cloud_apply();
            cloud_prompt_close();
            open_category(PAGE_CLOUD);   // the page asks for what the choice needs (a folder, the server and login); Google starts its sign-in here
            if (i == 0 && psp_cloud_svc::initialised() && !ENV_HOT("PSPRECOMP_TEST_NO_SIGNIN")) psp_cloud_svc::signin_start();
            return;
        }
        if (i == 2) { g_cloud_offer_on = false; save("cloud_offer", "0"); }
        cloud_prompt_close();
        set_open(false);
        return;
    }
    // kind 6: a conflict
    const std::string& label = b[size_t(i)];
    std::fprintf(stderr, "[CLOUD] conflict popup (%s) answer: %s\n", g_conflict_suffix.c_str(), label.c_str());
    if (label == "Keep this device") { psp_cloud_svc::resolve(g_conflict_suffix, psp_cloud::Choice::KeepLocal); g_conflict_asked.insert(g_conflict_suffix); }
    else if (label == "Use the cloud") { psp_cloud_svc::resolve(g_conflict_suffix, psp_cloud::Choice::KeepRemote); g_conflict_asked.insert(g_conflict_suffix); }
    else if (label == "Keep newer of each") conflict_resolve_all_newer();
    else g_conflict_asked.insert(g_conflict_suffix);   // Decide later
    if (conflict_prepare()) { g_dlg_sel = 0; g_dirty = true; return; }   // the next one
    cloud_prompt_close();
    set_open(false);
}
void cap_end(const char* note);
void cmp_begin(); void cmp_restart(); std::string cmp_text(); bool cmp_new_best();
std::vector<psp_gpu::Remote> cmp_missing() {   // the downloadable drivers that are not installed; a maker whose newest is there has none
    std::vector<psp_gpu::Remote> v = psp_gpu::compare_picks(psp_gpu::catalog());
    for (const auto& in : psp_gpu::installed()) v.erase(std::remove_if(v.begin(), v.end(), [&](const psp_gpu::Remote& r) { return r.id == in.id; }), v.end());
    return v;
}
std::vector<std::string> dialog_buttons() {
    if (g_dlg_kind == 3) return {"Cancel"};
    if (g_dlg_kind == 2) return crash_buttons();
    if (g_dlg_kind == 5 || g_dlg_kind == 6) return cloud_prompt_buttons();
    if (g_dlg_kind == 1 || g_dlg_kind == 4) return {"Reset", "Keep"};   // the button says what it does; the safe one is last (Back picks it) and pre-selected
    if (g_dlg_kind == 7) return {"Delete", "Keep"};
    if (g_dlg_kind == 8) return {"Apply", "Cancel"};
    if (g_dlg_kind == 9) return {"Quit", "Stay"};
    if (g_dlg_kind == 10) return {"Use these", "Keep mine"};
    if (g_dlg_kind == 11) return {"Send", "Don't send"};
    if (g_dlg_kind == 12) return {"Close the game"};
    if (g_dlg_kind == 13) return {restart_supported() ? "Start" : "Close the game", "Cancel"};
    if (g_dlg_kind == 14) return psp_gpu::compare_picks(cmp_missing()).empty() ? std::vector<std::string>{"Start", "Cancel"} : std::vector<std::string>{"Download and compare", "Installed only", "Cancel"};
    if (g_dlg_kind == 15) return cmp_new_best() ? std::vector<std::string>{"Use the best", "Keep mine"} : std::vector<std::string>{"OK"};
    if (restart_supported()) return {"Restart now", "Later"};
    return {"OK"};
}
void quit_now(const char* why) {
    std::fprintf(stderr, "[SETTINGS] quit %s\n", why);
    psp_crash::mark_clean_exit();
    g_should_exit.store(true);
    set_open(false);
}
void bench_leave() {   // back to the normal game
    if (restart_supported()) { set_open(false); g_bench.leave_at = now_ms() + (g_bench.sending ? 70000 : 0); return; }
    g_dlg_kind = 12; g_dlg_open = true; g_dlg_sel = 0; g_dirty = true;
}
void dialog_choose(int i) {
    const std::vector<std::string> b = dialog_buttons();
    if (g_dlg_kind == 3) { g_dlg_hover = -1; cap_end("Cancelled, nothing changed"); return; }
    if (g_dlg_kind == 2) { g_dlg_hover = -1; crash_choose(i); return; }
    if (g_dlg_kind == 5 || g_dlg_kind == 6) { cloud_prompt_choose(i); return; }
    g_dlg_open = false;
    g_dlg_hover = -1;
    if (g_dlg_kind == 1) { g_dlg_kind = 0; if (i == 0) reset_all_debug(); g_dirty = true; return; }
    if (g_dlg_kind == 4) { g_dlg_kind = 0; if (i == 0) reset_all_settings(); g_dirty = true; return; }
    if (g_dlg_kind == 7) { g_dlg_kind = 0; if (i == 0) psp_spectate_cfg::delete_matches(); g_dirty = true; return; }
    if (g_dlg_kind == 8) {
        g_dlg_kind = 0; g_dirty = true;
        const int c = g_cheat_armed; g_cheat_armed = -1;
        if (i != 0 || size_t(c) >= g_cheats.size()) return;
        g_cheat_note_row = c; g_cheat_note = g_cheats[size_t(c)].apply();
        std::fprintf(stderr, "[SETTINGS] cheat \"%s\": %s\n", g_cheats[size_t(c)].label, g_cheat_note.c_str());
        return;
    }
    if (g_dlg_kind == 9) {
        g_dlg_kind = 0; g_dirty = true;
        if (i != 0) return;
        quit_now("from the settings menu");
        return;
    }
    if (g_dlg_kind == 10) {
        if (i == 0) {
            g_learned[0] = {}; g_learned[0].l.level = g_bench.pick; g_learned[0].known = true; if (g_bench.pick < PSP_Q_ULTRA) g_learned[0].l.limit = g_bench.pick + 1;   // Automatic knows it from here on
            auto_save(0);
            quality_choose(g_bench.pick);
            if (g_fps.set) { g_fps.set(g_bench.pick_fps); save(fps_key(false), std::to_string(g_bench.pick_fps)); }
        }
        g_dlg_kind = 11; g_dlg_open = true; g_dlg_sel = 0; g_dirty = true;   // Send is pre-selected, Back means Don't send
        return;
    }
    if (g_dlg_kind == 11) {
        g_dlg_kind = 0; g_dirty = true;
        if (i == 0) bench_send();
        bench_leave();
        return;
    }
    if (g_dlg_kind == 12) {
        g_dlg_kind = 0; g_dirty = true;
        set_open(false);
        g_bench.leave_at = now_ms() + (g_bench.sending ? 70000 : 0);   // (the upload gives up after 60 s)
        return;
    }
    if (g_dlg_kind == 13) {
        g_dlg_kind = 0; g_dirty = true;
        if (i != 0) return;
        save("benchmark_start", "1");
        if (restart_supported()) { restart_now(); g_saved.erase("benchmark_start"); write_file("benchmark_start", ""); return; }   // only returns when it failed
        quit_now("for the benchmark");
        return;
    }
    if (g_dlg_kind == 14) {
        g_dlg_kind = 0; g_dirty = true;
        if (i + 1 >= int(b.size())) return;
        if (b.size() == 3 && i == 0) { g_cmp_dl = {psp_gpu::compare_picks(cmp_missing()), 0, true}; return; }   // gpu_compare_tick
        cmp_begin();
        return;
    }
    if (g_dlg_kind == 15) {
        g_dlg_kind = 0; g_dirty = true;
        set_open(false);
        if (b.size() != 2 || i != 0) return;
        gpu_choose(g_cmp.list[size_t(psp_gpu::compare_best(g_cmp))].id);
        save("renderer", "vulkan");   // a driver counts there only
        cmp_restart();
        return;
    }
    if (restart_supported() && i == 0) { restart_now(); return; }   // only returns when it failed
    (void)b;
    g_restart_pending = g_fg_restart = false;   // asked once
    set_open(false);
}
// The Saves page's dialogs share the restart question's dialog slot (the restart question wins).
bool saves_dlg(psp_saves::Dialog* d = nullptr) { return page_id() == PAGE_SAVES && !g_dlg_open && g_saves_env && g_saves.dialog(d); }
// Google sign-in whose code could not be copied to the clipboard: a QR code of the sign-in link, in the dialog slot (one Cancel button).
bool signin_qr_dlg(psp_sddialog::SetDialog* d = nullptr) {
    if (g_dlg_open) return false;
    const psp_cloud_svc::Status st = psp_cloud_svc::status();
    if (st.state != psp_cloud_svc::Status::SigningIn || st.user_code.empty() || !psp_cloud_signin_clip_failed()) return false;
    const std::string link = st.verify_url_complete.empty() ? st.verify_url : st.verify_url_complete;
    static std::string cached; static int n = 0; static std::vector<uint8_t> mods;
    if (cached != link) { cached = link; n = 0; mods.clear(); if (!psp_qr::encode(link, &n, &mods)) { n = 0; mods.clear(); } }
    if (n <= 0) return false;
    if (d) {
        d->active = true;
        d->title = "Sign in to Google Drive";
        d->text = "The code could not be copied.\nScan this with your phone, or open " + st.verify_url +
                  (st.verify_url_complete.empty() ? "\nand enter the code:\n" + st.user_code : "\n(the code is in the link: " + st.user_code + ")");
        d->buttons = {"Cancel"};
        d->qr_n = n; d->qr = mods;
    }
    return true;
}
// Spectator site: the recovery code (kind 1) and the web sign-in link as text + QR code (kind 2), in the dialog slot; neither is logged.
bool spec_dlg(psp_sddialog::SetDialog* d = nullptr) {
    if (g_dlg_open) return false;
    if (g_spec_dlg == 0) { if (!psp_spectate_cfg::web_link(false).fresh) return false; g_spec_dlg = 2; g_dlg_sel = 0; }
    static std::string cached; static int n = 0; static std::vector<uint8_t> mods; static psp_spectate_cfg::WebLink link;
    if (g_spec_dlg == 2) { const psp_spectate_cfg::WebLink w = psp_spectate_cfg::web_link(true); if (w.fresh) link = w; }
    if (g_spec_dlg == 2) g_spec_link_url = link.url;
    if (g_spec_dlg == 2 && cached != link.url) { cached = link.url; n = 0; mods.clear(); if (!psp_qr::encode(link.url, &n, &mods)) { n = 0; mods.clear(); } }
    if (d) {
        d->active = true;
        if (g_spec_dlg == 3) {
            d->title = "Your recovery code";
            d->text = "Write this down. It lets you get your match history back after a reinstall, and delete your matches if you lose the game.\n\n" + g_spec_notice;
        } else if (g_spec_dlg == 4) {
            d->title = "Link your Discord?";
            d->text = std::string("All your devices then count as one player on the spectator site, and you can sign in there with Discord.\n\n") +
                      "Link Now shows a link and a QR code: open it here or scan it with your phone. Each device needs this once.\n\nYou can also do it later: Network > Link My Discord.";
        } else if (g_spec_dlg == 1) {
            const psp_spectate_cfg::Key k = psp_spectate_cfg::key();
            d->title = "Recovery code";
            d->text = k.recovery.empty() ? std::string("There is no recovery code yet: it is issued when your install registers with the spectator server (the first online match you share, or Link My Discord).")
                                         : "Keep this private. Anyone with it can take over your shared matches.\n\n" + k.recovery;
        } else {
            d->title = link.discord ? "Link your Discord" : "Manage my matches on the web";
            d->text = std::string("Valid 10 minutes, one use. Open this link (or scan the QR code)") + (link.discord ? ", then press Link my Discord:\n" : ":\n") + link.url;
            if (const size_t h = d->text.find("#/me"); h != std::string::npos) d->text.insert(h, "\n");   // one line is too long for the dialog: the code would be cut off
            d->qr_n = n; d->qr = mods;
        }
        if (g_spec_dlg == 2) d->buttons = {"Open On This Device", "Close"};
        else if (g_spec_dlg == 4) d->buttons = {"Link Now", "Not Now"};   // (Back picks the last one)
        else d->buttons = {"Close"};
    }
    return true;
}
bool any_dlg() { return (g_dlg_open && !(g_dlg_kind == 2 && g_edit.active)) || saves_dlg() || signin_qr_dlg() || spec_dlg(); }
int dlg_n() {
    if (signin_qr_dlg()) return 1;
    if (spec_dlg()) { psp_sddialog::SetDialog sd; spec_dlg(&sd); return int(sd.buttons.size()); }
    if (g_dlg_open) return int(dialog_buttons().size());
    psp_saves::Dialog d;
    return saves_dlg(&d) ? int(d.buttons.size()) : 0;
}
void dlg_pick(int i) {
    if (signin_qr_dlg()) { g_dlg_hover = -1; psp_cloud_svc::signin_cancel(); return; }
    if (spec_dlg()) {
        g_dlg_hover = -1;
        if (g_spec_dlg == 2 && i == 0) {   // Open On This Device: hand the link to the system browser; the dialog stays up (the link is single use)
            if (!g_spec_link_url.empty() && SDL_OpenURL(g_spec_link_url.c_str()) != 0) std::fprintf(stderr, "[SPECSITE] cannot open the browser: %s\n", SDL_GetError());
            else if (!g_spec_link_url.empty()) std::fprintf(stderr, "[SPECSITE] opened the web sign-in link in the browser\n");
            g_dirty = true;
            return;
        }
        const int was = g_spec_dlg; g_spec_dlg = 0; g_dirty = true;
        if (was == 4) { if (i == 0) psp_spectate_cfg::discord_link_async(); }
        else if (was == 3 && psp_spectate_cfg::discord_offer_pending()) { psp_spectate_cfg::discord_offer_done(); g_spec_dlg = 4; g_dlg_sel = 0; }   // after the first recovery code: offer the Discord link once
        return;
    }
    if (g_dlg_open) { dialog_choose(i); return; }
    if (!saves_dlg()) return;
    g_dlg_hover = -1;
    g_saves.dialog_choose(i);
    g_dlg_sel = 0;
    saves_sync(0);
}

void enter_sub(int page);
void go_back();

void rebuild(int dir) {   // a different page is shown
    if (g_edit.active) edit_end();
    build_rows();
    g_view.page_changed(dir);
    g_hover_row = -1; g_press_row = -1;
    g_dirty = true;
    g_rows_next = 0;
}
size_t g_saves_depth = 0;              // the Saves page's level shown last (to animate going in and out)
void goto_category(int idx) {
    const int n = int(page_list().size());
    idx = std::clamp(idx, 0, n - 1);
    if (idx == g_page && g_sub < 0) return;
    g_sel_page[page_id()] = g_sel;
    if (g_saves_env && (page_id() == PAGE_SAVES || page_list()[size_t(idx)] == PAGE_SAVES)) {   // into or out of Saves: back to its top, file window closed
        if (page_id() == PAGE_SAVES) g_saves.set_sel(g_sel);
        g_saves.reset();
        g_saves_depth = 0;
        g_sel_page[PAGE_SAVES] = g_saves.sel();
    }
    const int dir = idx > g_page ? 1 : idx < g_page ? -1 : 0;
    g_page = idx;
    g_sub = -1;
    rebuild(dir);
}
void switch_page(int dir) {   // L / R: the next / previous category; wraps around
    const int n = int(page_list().size());
    goto_category((g_page + dir + n) % n);
}
void enter_sub(int page) {
    g_sel_page[page_id()] = g_sel;
    g_sub = page;
    g_sel_page[page] = 0;
    rebuild(1);
}
void leave_sub() {
    g_sel_page[page_id()] = g_sel;
    g_sub = -1;
    rebuild(-1);
}
// After the Saves page acted: its rows, level and questions may have changed.
void saves_sync(int) {
    if (page_id() != PAGE_SAVES || !g_saves_env) return;
    psp_saves::TextAsk a;
    if (g_saves.text(&a) && !g_edit.active) { g_ext_text = a.text; edit_begin(7); }
    const size_t d = g_saves.crumbs().size();
    g_sel_page[PAGE_SAVES] = g_saves.sel();
    build_rows();
    if (d != g_saves_depth) {
        g_view.page_changed(d > g_saves_depth ? 1 : -1);
        g_saves_depth = d;
        g_hover_row = -1; g_press_row = -1;
    }
    g_dirty = true;
    g_rows_next = 0;
}
int category_index(int page) {
    const auto& pl = page_list();
    for (size_t i = 0; i < pl.size(); ++i) if (pl[i] == page) return int(i);
    return -1;
}
void open_category(int page) {   // jump to a category and into its rows
    const int i = category_index(page);
    if (i < 0) return;
    goto_category(i);
    g_focus_tabs = false;
    g_dirty = true;
}

void go_back() {   // Back: cancel a text entry, else up one sub-menu level, else close
    if (any_dlg()) { dlg_pick(dlg_n() - 1); return; }
    if (g_edit.active) { edit_end(); return; }
    if (page_id() == PAGE_SAVES && g_saves_env && g_saves.in_sub()) { g_saves.set_sel(g_sel); g_saves.back(); saves_sync(-1); return; }
    if (g_sub >= 0) { leave_sub(); return; }
    if (!g_focus_tabs) { g_focus_tabs = true; g_dirty = true; return; }   // from a category's rows back to the category list
    set_open(false);
}

void set_open(bool open) {
    if (open) {
        if (g_closing) { g_closing = false; g_view.set_open(true); return; }   // changed our mind during the close animation
        if (open == g_open.load()) return;
        if (psp_adhoc_connected() || psp_adhoc_in_session()) {   // opening pauses the game, which would stall the other players
            ge_draw_toast("Settings are unavailable during multiplayer", 2500);
            std::fprintf(stderr, "[SETTINGS] menu not opened: in a multiplayer session\n");
            return;
        }
        build_res_options();
        pick_window_size();
        net_load();
        g_pages.clear();
        const char* tm = ENV_HOT("PSPRECOMP_TOUCH");
        g_touch_ui = SDL_GetNumTouchDevices() > 0 || psp_touch_enabled() || (tm && (!std::strcmp(tm, "on") || !std::strcmp(tm, "auto") || !std::strcmp(tm, "1")));
        g_page = std::clamp(g_page, 0, int(page_list().size()) - 1);
        g_sub = -1;
        g_focus_tabs = true;
        g_dlg_open = false; g_dlg_kind = 0;
        g_built_page = -1;
        if (g_saves_env) g_saves.reset();
        g_saves_depth = 0;
        g_sel_page[PAGE_SAVES] = g_saves.sel();
        ++g_open_serial;
        build_rows();
        g_view = psp_sddialog::SettingsView();
        g_view.set_open(true);
        g_dirty = true;
        g_rows_next = 0;
        g_dir_held = 0;
        g_press_row = g_hover_row = g_hover_cat = -1; g_hover_back = false;
        if (!g_fg_busy) g_fg_undo = false;   // a new visit (a download still running may yet fail and take its switch back)
        lossless_look();
        g_open = true;
        g_closed_at = 0;
        std::fprintf(stderr, "[SETTINGS] menu open (game paused)\n");
    } else {
        if (!g_open.load() || g_closing) return;
        if (g_dlg_open) { dialog_choose(g_dlg_kind == 5 ? 1 : int(dialog_buttons().size()) - 1); return; }   // Back / Esc on the question = Later (the crash question: Not now; the cloud offer: Not now, not Never)
        if (restart_wanted() && !g_should_exit.load() && !g_edit.active) {   // changes that need a restart: ask before closing
            g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1;
            return;
        }
        g_sel_page[page_id()] = g_sel;
        if (g_edit.active) edit_end();
        if (g_saves_env) { if (page_id() == PAGE_SAVES) g_saves.set_sel(g_sel); g_saves.reset(); }   // closes a file window, drops unpacked archives
        g_test.active = false;
        g_closing = true;
        g_view.set_open(false);
        std::fprintf(stderr, "[SETTINGS] menu closing\n");
    }
}
void open_unasked() { g_device = psp_input_device(); set_open(true); }   // not by a button of its own (which tells the device): the hints name what the player uses
// ---- Drivers > Compare Drivers: the state goes from start to start in the saved key driver_compare ----
bool cmp_store() {   // false: it did not reach the file, and the next start would do this turn again and again
    const std::string v = psp_gpu::compare_save(g_cmp);
    save("driver_compare", v);
    std::ifstream f(settings_path());
    for (std::string l; std::getline(f, l);) if (l == "driver_compare=" + v) return true;
    return false;
}
void cmp_clear() { g_saved.erase("driver_compare"); write_file("driver_compare", ""); }
void cmp_restart() {
#ifdef __ANDROID__
    psp_crash::mark_clean_exit();
    const std::string r = psp_android_restart();
    std::fprintf(stderr, "[DRIVERS] restart: %s\n", r.c_str());
    if (r == "ok") return;   // the process ends in a moment
#else
    restart_now();
#endif
    quit_now("to go on with another driver");   // the player opens the game again and it goes on
}
void cmp_begin() {
    g_cmp = {};
    g_cmp.level = std::clamp(quality_level(), int(PSP_Q_LOW), int(PSP_Q_HIGH));
    g_cmp.list.push_back({});
    for (const auto& in : psp_gpu::installed()) { psp_gpu::Compared e; e.id = in.id; g_cmp.list.push_back(e); }
    g_cmp.at = 0;
    if (cmp_store()) { cmp_restart(); return; }
    cmp_clear(); g_cmp_dl = {};
    ge_draw_toast("The settings cannot be saved", 4000);
}
bool cmp_driver_runs() {   // Vulkan is up, through the driver whose turn it is
    if (!g_in_game.load() && !ge_draw_pictures(nullptr)) return true;   // too early to tell
#ifdef PSPRECOMP_HAVE_VKGL
    if (!vkgl::active()) return false;
#endif
#ifdef __ANDROID__
    return psp_gpu::custom_driver_active() == !g_cmp.list[size_t(g_cmp.at)].id.empty();
#else
    return true;
#endif
}
void cmp_turn_over(bool ok) {
    psp_gpu::Compared& e = g_cmp.list[size_t(g_cmp.at)];
    const int q = g_bench.first;
    if (ok) {
        const double low = g_bench.low[q];
        e.low = e.runs ? std::min(e.low, low) : low;
        for (int k = 0; k < 2; ++k) if (g_bench.n[q + k]) e.fps[k] += g_bench.fps_sum[q + k] / g_bench.n[q + k];
        ++e.runs;
    } else e.failed = true;
    std::fprintf(stderr, "[DRIVERS] %s: %s, run %d, %.1f / %.1f fps, slowest second %.1f\n", e.id.empty() ? "system" : e.id.c_str(), ok ? "measured" : "did not work", e.runs, e.avg(0), e.avg(1), e.low);
    const bool give_up = !ok && e.id.empty();   // the phone's own driver does not get into the fight either: the others cannot be compared
    g_cmp.at = psp_gpu::compare_next(g_cmp); g_cmp.started = false;
    if (give_up || !cmp_store()) { cmp_clear(); std::fprintf(stderr, "[DRIVERS] given up\n"); }
    cmp_restart();
}
std::string cmp_name(const std::string& id) { return id.empty() ? "System default" : gpu_trim(psp_gpu::short_name(id), 30); }
std::string cmp_text() {   // the results, best first
    std::vector<psp_gpu::Compared> v = g_cmp.list;
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.failed != b.failed ? b.failed : a.avg(0) > b.avg(0); });
    std::string t; char l[160];
    for (size_t i = 0; i < v.size() && i < 7; ++i) {
        if (v[i].failed) std::snprintf(l, sizeof l, "%s: did not work\n", cmp_name(v[i].id).c_str());
        else std::snprintf(l, sizeof l, "%s: %.0f fps, slowest second %.0f\n", cmp_name(v[i].id).c_str(), v[i].avg(0), v[i].low);
        t += l;
    }
    if (v.size() > 7) t += "and " + std::to_string(v.size() - 7) + " slower ones\n";
    const int b = psp_gpu::compare_best(g_cmp);
    return t + (b < 0 ? "None of them could be measured." : "Best for this device: " + cmp_name(g_cmp.list[size_t(b)].id) + ".");
}
bool cmp_new_best() { const int b = psp_gpu::compare_best(g_cmp); return b >= 0 && g_cmp.list[size_t(b)].id != gpu_choice(); }
void cmp_boot(const std::string& saved) {   // early load: whose turn is it
    g_crash_shown = true;                   // a driver that took the game down is part of the comparison: no bug report question
    if (!psp_game_module()->benchmark_env || !psp_gpu::compare_load(saved, &g_cmp)) { cmp_clear(); return; }
    if (g_cmp.at >= 0) {
        if (g_cmp.started) {   // the start before this one did not get to its end
            std::fprintf(stderr, "[DRIVERS] %s ended the game\n", g_cmp.list[size_t(g_cmp.at)].id.c_str());
            g_cmp.list[size_t(g_cmp.at)].failed = true;
            g_cmp.at = psp_gpu::compare_next(g_cmp);
        }
        g_cmp.started = g_cmp.at >= 0;
        if (!cmp_store()) { cmp_clear(); return; }
    }
    if (g_cmp.at >= 0) g_cmp_on = g_bench_boot = true; else g_cmp_show = true;
}
void bench_boot_tick() {
    if (!g_bench_boot) return;
    static const int64_t t0 = now_ms(); static int64_t ready = 0;
    static bool no_battle = false, shown = false;
    const int64_t now = now_ms();
    if (g_cmp_on && !shown && !cmp_driver_runs()) { shown = true; cmp_turn_over(false); return; }
    if (!g_bench.on && !g_bench.over) {   // three seconds into the battle; a device that never gets there (no save to load) goes back
        if (g_open.load() || !g_in_game.load() || !ge_draw_perf_gameplay()) ready = 0; else if (!ready) ready = now; else if (now - ready > 3000) bench_start();
        if (now - t0 > 180000) { g_bench.over = no_battle = true; std::fprintf(stderr, "[BENCH] the battle did not start\n"); }
    }
    if ((bench_tick() || g_bench.over) && !shown) {
        shown = true;
        if (g_cmp_on) {
            if (!no_battle && g_bench.step < g_bench.levels) { cmp_clear(); std::fprintf(stderr, "[DRIVERS] stopped\n"); cmp_restart(); }   // by the player
            else cmp_turn_over(!no_battle);
            return;
        }
        if (!g_open.load()) open_unasked();
        g_dlg_hover = -1; g_gate_dirty.store(true);
        if (g_bench.step >= PSP_Q_COUNT - PSP_Q_LOW) { g_dlg_kind = 10; g_dlg_open = true; g_dlg_sel = 0; g_dirty = true; }
        else { ge_draw_toast("Benchmark stopped", 3000); bench_leave(); }
    }
    if (const int sent = g_bench_sent.exchange(0)) {
        ge_draw_toast(sent > 0 ? "Benchmark results sent. Thank you!" : "The benchmark results could not be sent", 4000);
        g_bench.sending = false;
        if (g_bench.leave_at) g_bench.leave_at = now + 2500;
    }
    if (g_bench.leave_at && now >= g_bench.leave_at) { g_bench.leave_at = 0; if (restart_supported()) restart_now(); quit_now("after the benchmark"); }
    // test rigs: PSPRECOMP_TEST_BENCH=<a><b>: answers the two questions 3 s after they came (0 = first button), then "Close the game"
    static const char* const t = std::getenv("PSPRECOMP_TEST_BENCH");
    static int64_t since = 0; static int kind = 0;
    if (!t || !t[0] || !t[1] || !g_dlg_open || g_dlg_kind < 10 || g_dlg_kind > 12) return;
    if (kind != g_dlg_kind) { kind = g_dlg_kind; since = now; }
    else if (now - since > 3000) { kind = 0; dialog_choose(g_dlg_kind == 12 ? 0 : t[g_dlg_kind - 10] - '0'); }
}
void finish_close() {   // the close animation has ended: give the game back
    g_closing = false;
    g_open = false;
    g_closed_at = now_ms();
    g_wait_release = true;
    psp_sddialog::menu_overlay_clear();
    psp_hdr_set_test(0, 0, 0, 0);
    ge_draw_present_overlay_now();
    g_gate_dirty.store(true);
    std::fprintf(stderr, "[SETTINGS] menu closed\n");
}

void move_sel(int d) {
    if (g_edit.active) { edit_move(d, 0, &g_view.geom()); return; }
    const int n = int(g_rows.size());
    if (!n) return;
    g_view.follow_selection();
    int s = g_sel;
    for (int i = 0; i < n; ++i) {   // skip captions
        s = (s + d + n) % n;
        if (!is_section(g_rows[size_t(s)])) break;
    }
    if (s != g_sel) { g_sel = s; g_dirty = true; }
}

// ---- Mods page: uninstall an installed mod folder -------------------------------------------------------------------------
// Only mod folders (a mod.json in a folder of the mods directory: ISO patch mods, installed packs) can be removed here; the
// moves and added characters that lie loose in the mods folder are switched off instead (their files are shared).
std::vector<size_t> uninstallable() {
    std::vector<size_t> v;
    for (size_t i = 0; i < g_mods.size(); i++)
        if (g_mods[i].roster_line < 0 && g_mods[i].where == "the game's mods folder") v.push_back(i);
    return v;
}
void mod_uninstall_confirm() {
    const std::vector<size_t> v = uninstallable();
    if (v.empty()) return;
    if (g_uninstall_pick >= int(v.size())) g_uninstall_pick = 0;
    if (!g_uninstall_armed) { g_uninstall_armed = true; g_dirty = true; return; }
    g_uninstall_armed = false;
    const ModEntry& m = g_mods[v[size_t(g_uninstall_pick)]];
    std::error_code ec;
    const auto n = std::filesystem::remove_all(std::filesystem::u8path(m.dir), ec);
    std::fprintf(stderr, "[SETTINGS] uninstalled mod %s (%s): %ju file(s)%s\n", m.name.c_str(), m.dir.c_str(), static_cast<uintmax_t>(n),
                 ec ? (" — error: " + ec.message()).c_str() : "");
    g_install_text = ec ? "Could not remove " + m.name + ": " + ec.message() : "Removed " + m.name + ". The game starts without it next time.";
    g_uninstall_pick = 0;
    mods_load();
    g_sel_page[page_id()] = g_sel;
    build_rows();
    g_dirty = true;
}

// ---- Mods page: install a mod from a file or folder (PspModInstaller) ---------------------------------------------------
void mod_install_start(const std::string& path) {
    if (g_install_cur >= 0 && g_install_cur < int(g_installers.size()) && g_installers[size_t(g_install_cur)].start && g_installers[size_t(g_install_cur)].start(path)) g_install_busy = true;
    g_dirty = true;
}
void mod_install_choose(int which) {
    if (which < 0 || which >= int(g_installers.size()) || g_install_picking || !g_installers[size_t(which)].start) return;
    const PspModInstaller& in = g_installers[size_t(which)];
    if (g_install_busy && !(in.pick == 3 && which == g_install_cur)) return;
    if (in.pick == 3) { g_install_cur = which; mod_install_start(in.extension); return; }
    g_install_cur = which;
    if (psp_filedlg::available()) {
        psp_filedlg::set_scratch_dir(mods_dir_path() + "/.picked");   // Android copies the picked document here
        std::string start_dir;   // mods are usually downloaded: start in Downloads when there is one
        const char* home = std::getenv("HOME");
        if (!home || !home[0]) home = std::getenv("USERPROFILE");
        if (home && home[0]) {
            std::error_code ec;
            const std::string d = std::string(home) + "/Downloads";
            if (std::filesystem::is_directory(std::filesystem::u8path(d), ec)) start_dir = d;
        }
        const psp_filedlg::Kind kind = in.pick == 1 ? psp_filedlg::Kind::ImportFolder : in.pick == 2 ? psp_filedlg::Kind::ImportArchive : psp_filedlg::Kind::ImportPatch;
        if (psp_filedlg::start(kind, in.dialog_title ? in.dialog_title : "Choose a file", start_dir)) g_install_picking = true;
        g_dirty = true;
        return;
    }
    // no file picker (Steam Deck game mode): the newest such file in the mods folder
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path best;
    fs::file_time_type best_t{};
    const std::string ext = in.extension ? in.extension : "";
    if (in.pick == 0 || in.pick == 2) {
        for (const auto& e : fs::directory_iterator(fs::u8path(mods_dir_path()), ec)) {
            std::string n = e.path().filename().u8string();
            if (ext.empty() || n.size() < ext.size()) continue;
            std::string tail = n.substr(n.size() - ext.size());
            for (char& c : tail) c = char(std::tolower((unsigned char)c));
            if (tail != ext || !e.is_regular_file(ec)) continue;
            const auto t = e.last_write_time(ec);
            if (best.empty() || t > best_t) { best = e.path(); best_t = t; }
        }
        if (!best.empty()) { mod_install_start(best.u8string()); return; }
        g_install_text = "This system has no file picker: put the " + ext + " file in " + mods_dir_path() + " and choose this again.";
    } else {
        g_install_text = "This system has no file picker: install it from a computer with the game's setup, or copy the folder into " + mods_dir_path() + "/" + (in.drop_dir ? in.drop_dir : "_dlc_import") + " and choose this again.";
        const std::string drop = mods_dir_path() + "/" + (in.drop_dir ? in.drop_dir : "_dlc_import");
        if (std::filesystem::is_directory(fs::u8path(drop), ec)) { mod_install_start(drop); return; }
    }
    g_sel_page[page_id()] = g_sel;
    build_rows();
    g_dirty = true;
}
void mod_install_tick() {
    if (g_install_picking) {
        std::string path, err;
        switch (psp_filedlg::poll(&path, &err)) {
        case psp_filedlg::State::Done: g_install_picking = false; mod_install_start(path); break;
        case psp_filedlg::State::Cancelled: g_install_picking = false; g_dirty = true; break;
        case psp_filedlg::State::Failed:
            g_install_picking = false;
            g_install_text = "The file picker failed: " + err;
            g_sel_page[page_id()] = g_sel;
            build_rows();
            g_dirty = true;
            break;
        default: break;
        }
    }
    if (g_inst_rev.size() != g_installers.size()) { g_inst_rev.assign(g_installers.size(), 0); g_inst_busy.assign(g_installers.size(), 0); }
    bool changed = false, any_busy = false, finished = false;
    std::string text;
    for (size_t i = 0; i < g_installers.size(); i++) {
        unsigned rev = 0;
        bool busy = false;
        std::string t;
        if (g_installers[i].status) g_installers[i].status(&rev, &busy, &t);
        any_busy = any_busy || busy;
        if (rev == g_inst_rev[i] && busy == bool(g_inst_busy[i])) continue;
        if (g_inst_busy[i] && !busy) finished = true;
        g_inst_rev[i] = rev;
        g_inst_busy[i] = busy ? 1 : 0;
        if (!t.empty()) text = t;
        changed = true;
    }
    if (!changed) return;
    const bool had = !g_install_text.empty();
    g_install_busy = any_busy;
    if (!text.empty()) g_install_text = text;
    if (finished) { std::error_code ec; std::filesystem::remove_all(std::filesystem::u8path(mods_dir_path() + "/.picked"), ec); }
    if (finished || had != !g_install_text.empty()) { g_sel_page[page_id()] = g_sel; build_rows(); }   // the new mod's row, the status row
    g_dirty = true;
}

void cap_end(const char* note) {
    if (!g_cap.active) return;
    g_cap.active = false;
    g_dlg_open = false; g_dlg_kind = 0; g_dlg_hover = -1;
    if (note && note[0]) { g_pm_note = note; g_pm_note_at = now_ms(); std::fprintf(stderr, "[SETTINGS] remap ended: %s\n", note); }
    build_rows();
    g_dirty = true; g_rows_next = 0;
}
void cap_begin(bool pad, int action) {
    if (action < 0 || action >= padmap::kNumActions) return;
    if (pad) {
        g_pm_pad = psp_input_layout_pad();
        if (!g_pm_pad.present) return;
        g_cap.guid = g_pm_pad.guid;
    }
    g_cap.active = true; g_cap.pad = pad; g_cap.action = action; g_cap.t0 = now_ms(); g_cap.first = -1;
    g_dlg_kind = 3; g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true;
    std::fprintf(stderr, "[SETTINGS] remap: waiting for a %s for %s\n", pad ? "controller button" : "key", padmap::kActions[action].label);
}
void cap_done(const std::string& note, const char* what) {
    std::fprintf(stderr, "[SETTINGS] remap: %s%s%s\n", what, note.empty() ? "" : " - ", note.c_str());
    psp_input_remap_changed();
    cap_end(note.empty() ? what : note.c_str());
}
// While the dialog waits: the next button / key is the new binding. Returns true when the event was used.
bool cap_event(const SDL_Event& ev) {
    const auto name_of = [&](int input) { return padmap::input_name(input, g_pm_pad.style, g_pm_pad.deck, g_pm_pad.sdl_type, g_pm_pad.guid); };
    // A pad binding is made when the button is let go, or when a second one goes down while it is held (a pair).
    const auto press = [&](int in) {
        if (g_cap.first < 0) { g_cap.first = in; g_cap.t0 = now_ms(); g_dirty = true; return; }
        if (in == g_cap.first) return;
        const std::string what = std::string(padmap::kActions[g_cap.action].label) + ": " + name_of(g_cap.first) + " + " + name_of(in);
        const std::string note = padmap::bind_chord(g_cap.guid, g_cap.action, g_cap.first, in);
        cap_done(note, what.c_str());
    };
    const auto release = [&](int in) {
        const std::string what = std::string(padmap::kActions[g_cap.action].label) + ": " + name_of(in);
        const std::string note = padmap::bind(g_cap.guid, g_cap.action, in);
        cap_done(note, what.c_str());
    };
    switch (ev.type) {
    case SDL_KEYDOWN: {
        if (ev.key.repeat) return true;
        const SDL_Keycode k = ev.key.keysym.sym;
        if (k == SDLK_ESCAPE || k == SDLK_F1 || k == SDLK_AC_BACK) { cap_end("Cancelled, nothing changed"); return true; }
        if (g_cap.pad) return true;                 // a controller is expected
        const SDL_Keycode key = padmap::game_key(ev.key.keysym);   // as the game will read it
        if (padmap::key_reserved(key)) { g_pm_note = std::string(SDL_GetKeyName(key)) + " is used by the game and cannot be changed"; g_pm_note_at = now_ms(); g_cap.t0 = now_ms(); g_dirty = true; return true; }
        const std::string note = padmap::bind_key(g_cap.action, key);
        cap_done(note, (std::string(padmap::kActions[g_cap.action].label) + ": " + SDL_GetKeyName(key)).c_str());
        return true;
    }
    case SDL_KEYUP: return false;   // (the release of the key that opened the dialog must still reach the key tracking)
    case SDL_TEXTINPUT: return true;
    case SDL_CONTROLLERBUTTONDOWN: {
        const uint8_t b = ev.cbutton.button;
        if (b == SDL_CONTROLLER_BUTTON_GUIDE) { cap_end("Cancelled, nothing changed"); return true; }
        if (!g_cap.pad) {   // waiting for a key: a controller's back button cancels (a pad cannot type)
            const uint8_t back = g_confirm_cross ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A;
            if (b == back) cap_end("Cancelled, nothing changed");
            return true;
        }
        if (psp_input_pad_guid(ev.cbutton.which) != g_cap.guid || b >= SDL_CONTROLLER_BUTTON_MAX) return true;
        press(b);
        return true;
    }
    // (releases still reach the event loop's held state)
    case SDL_CONTROLLERBUTTONUP:
        if (g_cap.pad && ev.cbutton.button == g_cap.first && psp_input_pad_guid(ev.cbutton.which) == g_cap.guid) release(g_cap.first);
        return false;
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP: {
        const int in = g_cap.pad && psp_input_pad_guid(ev.jbutton.which) == g_cap.guid ? psp_input_extra_input(ev.jbutton.which, ev.jbutton.button) : -1;
        if (in >= 0) { if (ev.type == SDL_JOYBUTTONDOWN) press(in); else if (in == g_cap.first) release(in); }
        return false;
    }
    case SDL_CONTROLLERAXISMOTION:
        if (g_cap.pad && (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) &&
            psp_input_pad_guid(ev.caxis.which) == g_cap.guid) {
            const int in = ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? padmap::I_LT : padmap::I_RT;
            if (ev.caxis.value > 16000) press(in);
            else if (in == g_cap.first && ev.caxis.value < 8000) release(in);
        }
        return false;
    default: return false;
    }
}

void confirm_row() {
    if (g_sel < 0 || g_sel >= int(g_rows.size())) return;
    {   // the remap screens
        const Row rr = g_rows[size_t(g_sel)];
        if (rr >= ROW_PM0 && rr <= ROW_PM_END) { cap_begin(true, int(rr - ROW_PM0)); return; }
        if (rr >= ROW_KEYMAP0 && rr <= ROW_KEYMAP_END) { cap_begin(false, int(rr - ROW_KEYMAP0)); return; }
        if (rr == ROW_PM_LR) { if (g_pm_pad.present) padmap::set_lr_swapped(g_pm_pad.guid, !padmap::lr_swapped(g_pm_pad.guid)); psp_input_remap_changed(); g_dirty = true; return; }
        if (rr == ROW_PM_RESET) { if (g_pm_pad.present) padmap::reset(g_pm_pad.guid); g_pm_note = "Back to the default layout"; g_pm_note_at = now_ms(); psp_input_remap_changed(); g_dirty = true; return; }
        if (rr == ROW_KM_RESET) { padmap::reset_keys(); psp_input_remap_changed(); g_dirty = true; return; }
        if (rr == ROW_PADMAP_PAGE) { enter_sub(PAGE_PADMAP); return; }
        if (rr == ROW_VIB_PAGE) { enter_sub(PAGE_VIB); return; }
        if (rr >= ROW_SUB_PICKS && rr <= ROW_PICK_END) { pick_act(rr, 0); return; }
        if (rr == ROW_CREDITS_PAGE) { enter_sub(PAGE_CREDITS); return; }
        if (rr >= ROW_CREDIT0 && rr <= ROW_CREDIT_END) return;
        if (rr == ROW_VIB_RESET) { for (int i = 0; i < psp_rumble_event_count(); i++) if (psp_rumble_event_pct(i) != 100) { psp_rumble_set_event_pct(i, 100); save((std::string("vibration.") + psp_rumble_event_key(i)).c_str(), "100"); } g_dirty = true; return; }
    }
    if (is_ext_row(g_rows[size_t(g_sel)])) {
        if (!g_saves_env) return;
        g_saves.set_sel(g_sel);
        g_saves.confirm(g_sel);
        saves_sync(0);
        return;
    }
    if (g_rows[size_t(g_sel)] == ROW_CLOUD_CONFLICTS) { open_category(PAGE_SAVES); return; }
    NextStartNote note_;
    if (is_modopt_row(g_rows[size_t(g_sel)])) { const Row r = g_rows[size_t(g_sel)]; modopt_set(r, !psp_mod_option_on(g_mod_opts[size_t(r - ROW_MODOPT0)])); g_dirty = true; return; }
    if (is_mod_row(g_rows[size_t(g_sel)])) { const size_t i = size_t(g_rows[size_t(g_sel)] - ROW_MOD0); if (i < g_mods.size()) mod_set_enabled(i, !g_mods[i].on); g_dirty = true; return; }
    if (g_rows[size_t(g_sel)] >= ROW_SUB_ENV0 && g_rows[size_t(g_sel)] <= ROW_SUB_ENV_END) { enter_sub(PAGE_ENV0 + int(g_rows[size_t(g_sel)] - ROW_SUB_ENV0)); return; }
    if (const EnvOpt* o = env_row_opt(g_rows[size_t(g_sel)])) {
        env_change(*o, o->type == 'c' ? 1 : (env_is_on(*o) ? -1 : 1), true);
        g_dirty = true;
        return;
    }
    if (g_rows[size_t(g_sel)] >= ROW_CHEAT0 && g_rows[size_t(g_sel)] <= ROW_CHEAT_END) {
        const int i = int(g_rows[size_t(g_sel)] - ROW_CHEAT0);
        if (size_t(i) >= g_cheats.size()) return;
        if (g_cheats[size_t(i)].available && !g_cheats[size_t(i)].available()) { g_cheat_armed = -1; g_cheat_note_row = i; g_cheat_note = "Load a save first"; g_dirty = true; return; }
        g_cheat_armed = i; g_dlg_kind = 8; g_dlg_open = true; g_dlg_sel = 1; g_dlg_hover = -1; g_dirty = true;   // asks first, Cancel pre-selected
        return;
    }
    if (g_rows[size_t(g_sel)] >= ROW_DBG0 && g_rows[size_t(g_sel)] <= ROW_DBG_END) {
        const size_t i = size_t(g_rows[size_t(g_sel)] - ROW_DBG0);
        if (i < g_dbg_toggles.size()) change(g_dbg_toggles[i].get() ? -1 : 1);
        return;
    }
    if (g_rows[size_t(g_sel)] >= ROW_GRP0 && g_rows[size_t(g_sel)] <= ROW_GRP_END) { g_dbg_group = int(g_rows[size_t(g_sel)] - ROW_GRP0); enter_sub(PAGE_DBGGRP); return; }
    switch (g_rows[size_t(g_sel)]) {
    case ROW_SUB_HDR: enter_sub(PAGE_HDR); return;
    case ROW_SUB_RT: enter_sub(PAGE_RT); return;
    case ROW_SUB_MODINST: enter_sub(PAGE_MODINST); return;
    case ROW_SUB_ADV_NET: enter_sub(PAGE_ADV_NET); return;
    case ROW_SUB_ADV_CTRL: enter_sub(PAGE_ADV_CTRL); return;
    case ROW_SUB_ADV_GFX: enter_sub(PAGE_ADV_GFX); return;
    case ROW_SUB_ADV_FX: enter_sub(PAGE_ADV_FX); return;
    case ROW_BENCH: if (!psp_vr::headset_wanted()) { g_dlg_kind = 13; g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; } return;
    case ROW_QUALITY: change(g_quality >= PSP_Q_ULTRA ? PSP_Q_AUTO - PSP_Q_ULTRA : 1); return;
    case ROW_KEYS_INFO: enter_sub(PAGE_KEYS); return;
    case ROW_REPORT: enter_sub(PAGE_REPORT); return;
    case ROW_REP_TITLE: edit_begin(8); return;
    case ROW_REP_DESC: edit_begin(9); return;
    case ROW_REP_CONTACT: change(g_rep_contact ? -1 : 1); return;
    case ROW_REP_CRASHASK: change(g_crash_ask ? -1 : 1); return;
    case ROW_REP_DUMP: change(g_rep_dump ? -1 : 1); return;
    case ROW_REP_FILES: case ROW_REP_STATUS: return;
    case ROW_REP_SEND: report_send(); return;
    case ROW_RESET_ALL: g_dlg_kind = 1; g_dlg_open = true; g_dlg_sel = 1; g_dlg_hover = -1; g_dirty = true; return;   // No is pre-selected
    case ROW_RESET_DEFAULTS: g_dlg_kind = 4; g_dlg_open = true; g_dlg_sel = 1; g_dlg_hover = -1; g_dirty = true; return;   // No is pre-selected
    case ROW_QUIT: g_dlg_kind = 9; g_dlg_open = true; g_dlg_sel = 1; g_dlg_hover = -1; g_dirty = true; return;   // Stay is pre-selected
    case ROW_DISPLAY:
        apply_display(display_mode() == DM_FULL ? DM_WINDOW : display_mode() + 1);   // cycle: Window, Borderless, Fullscreen
        break;
    case ROW_RES: {   // cycle forward
        const int i = g_win_sel < 0 ? -1 : g_win_sel;
        int j = (i + 1) % int(g_res.size());
        while (g_res[size_t(j)].k < 0) j = (j + 1) % int(g_res.size());
        apply_res(j);
        break;
    }
    case ROW_SCALE: case ROW_SCALE_MENU: {
        const bool menu = g_rows[size_t(g_sel)] == ROW_SCALE_MENU;
        apply_render_scale(k_rs_steps[(rs_step_of(menu ? g_rs_menu : g_rs_game) + 1) % k_rs_nsteps], menu);
        break;
    }
    case ROW_WIDE: change((g_pending_wide >= 0 ? g_pending_wide != 0 : ge_draw_widescreen()) ? -1 : 1); return;
    case ROW_FPS:
        apply_fps((fps_index() + 1) % g_fps.count);
        break;
    case ROW_FRAME_GEN: frame_gen_pick((frame_gen_choice() + 1) % 5); break;
    case ROW_FRAME_GEN_ENGINE: frame_gen_engine_pick(!lsfg_chosen()); break;
    case ROW_FRAME_GEN_QUALITY: frame_gen_quality_pick((int(frame_gen_quality()) + 1) % 3); break;
    case ROW_RENDERER: if (renderer_vulkan_available(nullptr)) { save("renderer", renderer_vulkan_choice() ? "gl" : "vulkan"); g_fg_undo = g_fg_restart = false; } break;
    case ROW_VR_ON: save("vr_headset", vr_on_saved() ? "0" : "1"); break;
    case ROW_VR_COMFORT: set_vr_comfort((vr_comfort_step() + 1) % 3); break;
    case ROW_VR_HUD_SIZE: change(psp_vr::hud_size() >= 120 ? -5 : 1); return;
    case ROW_VR_HUD_DIST: change(psp_vr::hud_distance() >= 175 ? -4 : 1); return;
    case ROW_DYNRES: change(g_dynres ? -1 : 1); return;
    case ROW_VR_MENUS: set_vr_menus_3d(!psp_vr::menus_3d()); break;
    case ROW_VR_DIRS: set_vr_own_directions(!psp_vr::own_directions()); break;
    case ROW_VR_WARP: set_vr_space_warp(!psp_vr::space_warp()); break;
    case ROW_VR_HUD_AROUND: set_vr_hud_around(!psp_vr::hud_around()); break;
    case ROW_VR_FOVEA: set_vr_foveation((psp_vr::foveation() + 1) % 3); break;
    case ROW_VR_WIN_W: change(psp_vr::window_width() >= 200 ? -15 : 1); return;
    case ROW_VR_WIN_H: change(psp_vr::window_height() >= 200 ? -15 : 1); return;
    case ROW_VR_VIEW: set_vr_view(int(psp_vr::mode()) % 3 + 1); break;
    case ROW_VR_RATE: { const int hz = psp_vr::rate(), up = psp_vr::next_rate(hz, 1); set_vr_rate(up != hz ? up : psp_vr::next_rate(0, 1)); break; }   // round
    case ROW_ASTC_GPU: save("astc_gpu", astc_gpu_choice() ? "0" : "1"); break;
    case ROW_GPU: {   // cycles round: system, each installed driver
        const std::string cur = gpu_choice();
        const std::vector<std::string> ids = gpu_ids(cur);
        size_t idx = 0;
        for (size_t i = 0; i < ids.size(); i++) if (ids[i] == cur) idx = i;
        gpu_choose(ids[(idx + 1) % ids.size()]);
        break;
    }
    case ROW_GPU_GET: {
        if (psp_gpu::status().state == psp_gpu::Status::Busy) break;
        const std::vector<psp_gpu::Remote> cat = psp_gpu::catalog();
        if (!psp_gpu::catalog_loaded()) { psp_gpu::refresh(); break; }
        if (cat.empty()) break;
        const psp_gpu::Remote& r = cat[size_t(std::min(std::max(g_gpu_get_idx, 0), int(cat.size()) - 1))];
        psp_gpu::install(r);
        break;
    }
    case ROW_GPU_FILE: gpu_file_choose(); break;
    case ROW_GPU_CMP:
        if (g_cmp_dl.on) { g_cmp_dl = {}; break; }
        if (psp_gpu::status().state != psp_gpu::Status::Busy) { g_dlg_kind = 14; g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1; }
        break;
    case ROW_GPU_DEL: {
        const std::string cur = gpu_choice();
        if (cur.empty()) break;
        psp_gpu::remove(cur);
        gpu_choose("");
        break;
    }
    case ROW_VOLUME: change(psp_audio_master_volume() >= 100 ? -20 : 1); return;
    case ROW_VOICE: apply_voice(!voice_jp_choice()); break;
    case ROW_TEXPACK: apply_texpack_index((texpack_index() + 1) % (int(g_texpacks.size()) + 1)); break;
    case ROW_UPDATES: apply_updates(!updates_choice()); break;
    case ROW_DISCORD: apply_discord(!psp_discord::enabled()); break;
    case ROW_ACH_ON: change(psp_ach::enabled() ? -1 : 1); return;
    case ROW_ACH_USER: edit_begin(15); return;
    case ROW_ACH_PASS: if (!g_ach_user.empty()) edit_begin(16); return;
    case ROW_ACH_LOGOUT: psp_ach::logout(); build_rows(); break;
    case ROW_ACH_STATUS: break;
    case ROW_SPEC_ON: { const bool on = !psp_spectate_cfg::enabled(); psp_spectate_cfg::set_enabled(on); save("spectate", on ? "1" : "0"); if (on) psp_spectate_cfg::register_async(); break; }
    case ROW_SPEC_NAME: { const int m = psp_spectate_cfg::name_mode() ? 0 : 1; psp_spectate_cfg::set_name_mode(m); save("spectate_name", m ? "save" : "discord"); break; }
    case ROW_SPEC_RANK: { const int m = (psp_spectate_cfg::rank_mode() + 1) % 3; psp_spectate_cfg::set_rank_mode(m); save("spectate_rank", m == 0 ? "normal" : m == 1 ? "all" : "off"); psp_rank_bg_refresh(); break; }
    case ROW_SPEC_BG: { const bool on = !psp_rank_bg_on(); save("spectate_bg", on ? "1" : "0"); setenv_bg(on); psp_rank_bg_set(on); break; }
    case ROW_NET_UPNP: apply_upnp(!psp_upnp_enabled()); break;
    case ROW_NET_UPNP_STATUS: break;
    case ROW_NET_ROLLBACK: apply_rollback((rollback_setting() + 1) % 3); break;
    case ROW_NET_PING: apply_ping(!ge_draw_ping_overlay()); break;
    case ROW_NET_AUTOSYNC: apply_autosync(!psp_netplay_auto_report()); break;
    case ROW_DISCORD_STATUS: break;
    case ROW_TOUCH: change(psp_touch_mode() >= 2 ? -2 : 1); return;
    case ROW_PROMPTS: change(psp_input_prompt_setting() >= PSP_PROMPT_KEYBOARD ? -5 : 1); return;
    case ROW_LR_BUTTONS: change(psp_input_lr_triggers() ? -1 : 1); return;
    case ROW_CHORD: change(chord_level() >= 2 ? -2 : 1); return;
    case ROW_MOUSE_CAM: change(psp_ctrl_mouse_camera() ? -1 : 1); return;
    case ROW_VIBRATION: change(psp_rumble_level() >= 3 ? -3 : 1); return;
    case ROW_P1_PAD: { const auto v = p1_choices(); change(p1_index(v) + 1 >= int(v.size()) ? -p1_index(v) : 1); return; }
    case ROW_TEST_CTRL: test_begin(); return;
    case ROW_TOUCH_DPAD: change(psp_touch_dpad_battle() ? -1 : 1); return;
    case ROW_TOUCH_EDIT: psp_touch_edit_begin(); return;
    case ROW_NET_MODE: change(g_net_pro ? -2 : 1); return;   // cycles round
    case ROW_PRO_SERVER: change(pro_preset_index() >= k_pro_presets_n ? -k_pro_presets_n : 1); return;
    case ROW_PRO_ADDR: edit_begin(11); return;
    case ROW_PRO_NICK: edit_begin(12); return;
    case ROW_PRO_BUILTIN: change(g_pro.builtin ? -1 : 1); return;
    case ROW_PRO_OFFSET: g_pro.offset = g_pro.offset + 1000 > 60000 ? 0 : g_pro.offset + 1000; net_apply(); break;
    case ROW_PRO_MINTO: g_pro.min_timeout_ms = g_pro.min_timeout_ms + 500 > 15000 ? 0 : g_pro.min_timeout_ms + 500; net_apply(); break;
    case ROW_PRO_FORCED: change(g_pro.forced_first_connect ? -1 : 1); return;
    case ROW_PRO_EXT: change(g_pro.ext ? -1 : 1); return;
    case ROW_PRO_ORI: change(g_pro.ori_port ? -1 : 1); return;
    case ROW_PRO_MAC: g_pro.mac = psp_adhoc_pro::random_mac(); net_apply(); break;
    case ROW_PRO_CHAN: change(g_pro.channel == 11 ? -3 : 1); return;
    case ROW_PRO_STATUS: case ROW_PRO_RELAY: break;
    case ROW_SPEC_SERVER: edit_begin(13); return;
    case ROW_NET_SERVER: edit_begin(0); return;
    case ROW_NET_ROOM: edit_begin(1); return;
    case ROW_NET_PEERS: edit_begin(2); return;
    case ROW_NET_DELAY: change(psp_netplay_delay_setting() >= PSP_NETPLAY_MAX_DELAY ? PSP_NETPLAY_AUTO_DELAY - PSP_NETPLAY_MAX_DELAY : 1); return;   // cycles round (Auto, 1 .. 8)
    case ROW_NET_STATUS: break;
    case ROW_CLOUD_PROVIDER: change(g_cloud.provider == psp_cloud_svc::Provider::Google ? -3 : 1); return;   // cycles round
    case ROW_CLOUD_FOLDER: edit_begin(3); return;
    case ROW_CLOUD_URL: edit_begin(4); return;
    case ROW_CLOUD_USER: edit_begin(5); return;
    case ROW_CLOUD_PASS: edit_begin(6); return;
    case ROW_CLOUD_GOOGLE:
        if (psp_cloud_svc::status().state == psp_cloud_svc::Status::SigningIn) psp_cloud_svc::signin_cancel();
        else if (g_cloud.google_refresh.empty()) psp_cloud_svc::signin_start();
        else { psp_cloud_svc::signout(); cloud_load(); g_sel_page[page_id()] = g_sel; build_rows(); }
        break;
    case ROW_CLOUD_AUTO: change(g_cloud.auto_sync ? -1 : 1); return;
    case ROW_CLOUD_REPLAYS: change(g_cloud.replays ? -1 : 1); return;
    case ROW_SPEC_DELETE: g_dlg_kind = 7; g_dlg_open = true; g_dlg_sel = 1; g_dlg_hover = -1; g_dirty = true; return;   // Keep is pre-selected
    case ROW_SPEC_RECOVERY: g_spec_dlg = 1; g_dlg_sel = 0; g_dirty = true; break;
    case ROW_SPEC_RESTORE: edit_begin(14); return;
    case ROW_SPEC_WEB: psp_spectate_cfg::weblogin_async(); g_dirty = true; break;
    case ROW_SPEC_DISCORD_LINK: psp_spectate_cfg::discord_link_async(); g_dirty = true; break;
    case ROW_CLOUD_NOW:
        if (psp_cloud_svc::configured() && psp_cloud_svc::status().state != psp_cloud_svc::Status::Syncing) psp_cloud_svc::sync_now();
        break;
    case ROW_CLOUD_STATUS: break;
    case ROW_MOD_INSTALL_STATUS: case ROW_MODS_FP: break;
    case ROW_MOD_INSTALL: case ROW_MOD_INSTALL + 1: case ROW_MOD_INSTALL + 2: case ROW_MOD_INSTALL + 3: case ROW_MOD_INSTALL + 4: case ROW_MOD_INSTALL_END: mod_install_choose(inst_member(size_t(g_rows[size_t(g_sel)] - ROW_MOD_INSTALL))); return;
    case ROW_TEXPACK_INSTALL: texpack_install_choose(); return;
    case ROW_FRAME_GEN_DLL: frame_gen_dll_choose(); return;
    case ROW_TEXPACK_DOWNLOAD: texpack_download_start(); return;
    case ROW_MOD_UNINSTALL: mod_uninstall_confirm(); return;
    case ROW_TEXPACK_DEL: texpack_delete_confirm(); return;
    case ROW_FPSCOUNT: change(ge_draw_fps_counter() ? -1 : 1); return;
    case ROW_FPS_MENUS: { const int i = menu_fps_index(); if (i + 1 < g_fps.count) change(1); else if (g_fps.menu_set) { g_fps.menu_set(g_fps.rates[0]); save(fps_key(true), std::to_string(g_fps.rates[0])); } return; }
    case ROW_VSYNC: if (psp_vsync_wanted() < 2) change(1); else { psp_vsync_set(0); save("vsync", "0"); } return;
    case ROW_PERF: change(ge_draw_perf_overlay() ? -1 : 1); return;
    case ROW_KEEPLOGS: change(keep_logs_on() ? -1 : 1); return;
    case ROW_FX: change(ge_draw_fx_shaders() ? -1 : 1); return;
    case ROW_SYNC: ge_draw_set_sync_mode((ge_draw_sync_mode() + 1) % 5); break;
    case ROW_RING: change((g_ring_next >= 0 ? g_ring_next : ge_draw_ring_mode()) ? -1 : 1); return;
    case ROW_LOCK_RING: change(ge_draw_lock_ring() ? -1 : 1); return;
    case ROW_SOFT: change(ge_soft_focus() ? -1 : 1); return;
    case ROW_BLOOM: change(ge_draw_bloom() ? -1 : 1); return;
    case ROW_SPEAKERS: if (psp_audio_speakers() != 6) change(1); else { psp_audio_set_speakers(0); save("speakers", "auto"); } return;
    case ROW_REVERB: change(psp_audio_reverb() ? -1 : 1); return;
    case ROW_MUTE_BG: change(psp_audio_mute_unfocused() ? -1 : 1); return;
    case ROW_TALL: change(psp_touch_tall_enabled() ? -1 : 1); return;
    case ROW_WIDE_HUD: change(wide_hud_pos() >= 2 ? -2 : 1); return;
    case ROW_WIDE_HUD_AMT: change(ge_draw_wide_hud_amount() >= 100 ? -9 : 1); return;
    case ROW_FOV: change(ge_fov_offset() >= k_fov_max ? -(k_fov_max - k_fov_min) / 5 : 1); return;
    case ROW_AA: change(psp_post_aa() >= POST_AA_SMAA ? -int(POST_AA_SMAA) : 1); return;
    case ROW_SHARP: change(psp_post_sharpen() >= 4 ? -4 : 1); return;
    case ROW_HDR: if (psp_hdr_available()) change(psp_hdr_wanted() ? -1 : 1); return;
    case ROW_SSAO: change(psp_fx_ssao() >= 3 ? -3 : 1); return;
    case ROW_RELIEF: case ROW_GRASS: case ROW_TREES: case ROW_CRYSTALS: case ROW_MARKS: case ROW_WATER: case ROW_AIR: change(stage_fx(g_rows[size_t(g_sel)])->level() >= 3 ? -3 : 1); return;
    case ROW_CONTACT: change(psp_fx_contact() >= 3 ? -3 : 1); return;
    case ROW_RT_SOFT: if (psp_rt_available() && psp_rt_quality() >= 2) change(1); return;
    case ROW_RT_REFL_FX: if (psp_rt_available() && psp_rt_refl_quality() >= 2) change(1); return;
    case ROW_RT_CHAR: if (psp_rt_available() && psp_rt_quality() > 0) change(psp_rt_char_shadows() >= 2 ? -2 : 1); return;
    case ROW_RT: if (psp_rt_available()) change(psp_rt_quality() >= 3 ? -3 : 1); return;
    case ROW_RT_REFL: if (psp_rt_available()) change(psp_rt_refl_quality() >= 3 ? -3 : 1); return;
    case ROW_SSR: change(psp_fx_ssr() >= 3 ? -3 : 1); return;
    case ROW_ANISO: change(ge_texture_aniso() >= 16 ? -4 : 1); return;
    case ROW_HUD_SCALE: change(ge_draw_hud_scale() >= 100 ? -3 : 1); return;
    case ROW_UPSCALE: change(psp_post_upscale() >= 3 ? -3 : 1); return;
    case ROW_FSR_SHARP: change(fsr_level() >= 4 ? -4 : 1); return;
    case ROW_GLOWSOFT: change(ge_draw_fb_prefilter() ? -1 : 1); return;
    case ROW_GLOWPASS: change(ge_draw_fb_snapshot() ? -1 : 1); return;
    case ROW_FXL_INT: case ROW_FXL_RAD: change(1); return;
    default: break;
    }
    g_dirty = true;
}


void confirm() {   // Confirm: open the highlighted category, or act on the highlighted row
    if (any_dlg()) { dlg_pick(g_dlg_sel); return; }
    if (g_focus_tabs && g_sub < 0) { g_focus_tabs = false; g_dirty = true; return; }
    confirm_row();
}

void nav(uint32_t dir) {
    g_device = 0;
    if (any_dlg()) {
        const int n = dlg_n();
        if (dir & (1 | 4)) g_dlg_sel = std::max(0, g_dlg_sel - 1);
        else if (dir & (2 | 8)) g_dlg_sel = std::min(n - 1, g_dlg_sel + 1);
        return;
    }
    if (g_edit.active) {
        const psp_sddialog::SetGeom* g = &g_view.geom();
        if (dir & 1) edit_move(-1, 0, g);
        else if (dir & 2) edit_move(1, 0, g);
        else if (dir & 4) edit_move(0, -1, g);
        else if (dir & 8) edit_move(0, 1, g);
        return;
    }
    if (g_focus_tabs && g_sub < 0) {   // the category list: up / down choose, right (or Confirm) goes in
        if (dir & 1) switch_page(-1);
        else if (dir & 2) switch_page(1);
        else if (dir & 8) { g_focus_tabs = false; g_dirty = true; }
        return;
    }
    if (dir & 1) move_sel(-1);
    else if (dir & 2) move_sel(1);
    else if (dir & 4) change(-1);
    else if (dir & 8) change(1);
}

uint32_t stick_dir() {
    const int t = 16000;
    if (g_ly < -t) return 1;
    if (g_ly > t) return 2;
    if (g_lx < -t) return 4;
    if (g_lx > t) return 8;
    return 0;
}
void held_dir_update() {   // pad d-pad / stick with repeat (keyboard uses the OS key repeat)
    const uint32_t d = g_pad_dpad ? g_pad_dpad : stick_dir();
    if (d == 0) { g_dir_held = 0; return; }
    const int64_t t = now_ms();
    if (d != g_dir_held) { g_dir_held = d; g_dir_next = t + 380; nav(d); }
    else if (t >= g_dir_next) { g_dir_next = t + 110; nav(d); }
}

uint32_t dpad_bit(uint8_t b) {
    switch (b) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return 1;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return 2;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return 4;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return 8;
    default: return 0;
    }
}

// ---- mouse and touch -----------------------------------------------------------------------------------------------
// Pointer positions arrive as fractions of the window; the overlay occupies the picture's rectangle (ge_draw_overlay_rect), so they are
// mapped to 480x272 canvas units, the space SettingsView's geometry is in.
int g_canvas_dh = psp_sddialog::SCREEN_H;   // design height of the settings canvas last drawn (taller on a tall window)
bool to_canvas(float fx, float fy, float* ux, float* uy) {
    float a, b, c, d;
    ge_draw_overlay_rect(&a, &b, &c, &d);
    if (c <= a || d <= b) return false;
    *ux = (fx - a) / (c - a) * float(psp_sddialog::SCREEN_W);
    *uy = (fy - b) / (d - b) * float(g_canvas_dh);   // the canvas' design height (taller on a tall window)
    return true;
}
bool mouse_to_canvas(int mx, int my, float* ux, float* uy) {
    int ww = 0, wh = 0;
    if (!win()) return false;
    SDL_GetWindowSize(win(), &ww, &wh);
    if (ww <= 0 || wh <= 0) return false;
    return to_canvas(float(mx) / float(ww), float(my) / float(wh), ux, uy);
}

struct Pointer {
    int mode = 0;               // 0 idle, 1 a row is held, 2 dragging a slider, 3 dragging the list, 4 dragging the scroll bar
    int row = -1;
    float x0 = 0, y0 = 0, scroll0 = 0, last_y = 0, vy = 0;
    int64_t last_t = 0;
    bool moved = false, touch = false;
    SDL_FingerID finger = 0;
} g_ptr;

const psp_sddialog::SetGeom::Row* geom_row(int idx) {
    for (const auto& r : g_view.geom().rows) if (r.idx == idx) return &r;
    return nullptr;
}
void slider_drag_to(int idx, float ux) {   // drag: set the slider's position from x
    const auto* gr = geom_row(idx);
    if (!gr || idx < 0 || idx >= int(g_rows.size()) || idx >= int(g_set_rows.size())) return;
    int steps = 0, cur = 0;
    const Row r = g_rows[size_t(idx)];
    if (!slider_of(r, &steps, &cur) || steps < 2) return;
    const float f = std::clamp((ux - gr->track.x - 3.f) / std::max(1.f, gr->track.w - 6.f), 0.f, 1.f);
    const int target = int(std::lround(f * float(steps - 1)));
    g_sel = idx;
    for (int guard = 0; cur != target && guard < steps + 2; ++guard) {
        const int before = cur;
        change(target > cur ? 1 : -1);
        slider_of(r, &steps, &cur);
        if (cur == before) break;   // the row refused (disabled, at an end)
    }
}
void row_tap(int idx) {   // a click / tap on a row's body
    if (idx < 0 || idx >= int(g_rows.size()) || idx >= int(g_set_rows.size())) return;
    using K = psp_sddialog::SetKind;
    const K k = g_set_rows[size_t(idx)].kind;
    g_sel = idx;
    g_focus_tabs = false;
    if (k == K::Header || k == K::Info || k == K::Slider) return;   // sliders are set by dragging or with their arrows
    confirm_row();
}

void pointer_hover(float ux, float uy) {
    const auto& G = g_view.geom();
    if (any_dlg()) { g_dlg_hover = -1; for (size_t i = 0; i < G.dlg_btns.size(); ++i) if (G.dlg_btns[i].has(ux, uy)) g_dlg_hover = int(i); return; }
    int row = -1, part = 0, cat = -1;
    bool back = G.back.has(ux, uy);
    if (!g_edit.active) {
        for (size_t i = 0; i < G.cats.size(); ++i) if (G.cats[i].has(ux, uy) && G.side.has(ux, uy)) cat = int(i);
        if (G.list.has(ux, uy))
            for (const auto& r : G.rows)
                if (r.r.has(ux, uy) && r.idx < int(g_set_rows.size()) && g_set_rows[size_t(r.idx)].kind != psp_sddialog::SetKind::Header) {
                    row = r.idx;
                    if (r.dec.has(ux, uy) && g_set_rows[size_t(r.idx)].kind != psp_sddialog::SetKind::Toggle) part = 1;
                    if (r.inc.has(ux, uy) && g_set_rows[size_t(r.idx)].kind != psp_sddialog::SetKind::Toggle) part = 2;
                    if (r.track.w > 0 && r.track.has(ux, uy)) part = 3;
                }
    }
    g_hover_row = row; g_hover_part = part; g_hover_cat = cat; g_hover_back = back;
}

void pointer_press(float ux, float uy, bool touch) {
    g_device = touch ? 2 : 1;
    pointer_hover(ux, uy);
    const auto& G = g_view.geom();
    if (any_dlg()) {
        for (size_t i = 0; i < G.dlg_btns.size(); ++i) if (G.dlg_btns[i].has(ux, uy)) { g_dlg_sel = int(i); g_ptr = Pointer{}; dlg_pick(int(i)); return; }
        return;
    }
    g_ptr = Pointer{};
    g_ptr.touch = touch; g_ptr.x0 = ux; g_ptr.y0 = uy; g_ptr.last_y = uy; g_ptr.last_t = now_ms();
    if (g_edit.active) {
        for (size_t r = 0; r < G.keys.size(); ++r)
            for (size_t k = 0; k < G.keys[r].size(); ++k)
                if (G.keys[r][k].r.has(ux, uy)) { g_edit.row = int(r); g_edit.col = int(k); edit_press_focus(); return; }
        return;
    }
    if (G.back.has(ux, uy)) { go_back(); return; }
    if (G.detail.has(ux, uy) && g_view.help_has_more()) { g_view.toggle_help(); g_dirty = true; return; }   // the whole description
    for (size_t i = 0; i < G.cats.size(); ++i)
        if (G.cats[i].has(ux, uy) && G.side.has(ux, uy)) {
            if (touch) { g_ptr.mode = 5; g_ptr.row = int(i); g_dirty = true; return; }   // touch: open it on release, a drag scrolls the category list
            goto_category(int(i)); g_focus_tabs = false; g_dirty = true; return;
        }
    if (touch && G.side.has(ux, uy)) { g_ptr.mode = 6; return; }   // empty space in the category list: drag it
    if (G.scroll_thumb.w > 0 && G.scroll_thumb.has(ux, uy)) { g_ptr.mode = 4; g_ptr.scroll0 = g_view.scroll_pos(); return; }
    if (G.scroll_track.w > 0 && G.scroll_track.has(ux, uy)) {   // jump to that part of the list, then drag
        const float f = std::clamp((uy - G.scroll_track.y) / std::max(1.f, G.scroll_track.h), 0.f, 1.f);
        g_view.set_scroll_pos(f * g_view.scroll_max());
        g_ptr.mode = 4; g_ptr.scroll0 = g_view.scroll_pos();
        return;
    }
    if (G.list.has(ux, uy)) {
        for (const auto& r : G.rows) {
            if (!r.r.has(ux, uy) || r.idx >= int(g_set_rows.size()) || r.idx >= int(g_rows.size())) continue;
            const auto& row = g_set_rows[size_t(r.idx)];
            if (row.kind == psp_sddialog::SetKind::Header) break;
            g_sel = r.idx;
            g_focus_tabs = false;
            g_view.follow_selection();
            const bool arrows = row.kind == psp_sddialog::SetKind::Choice || row.kind == psp_sddialog::SetKind::Slider;
            if (arrows && r.dec.w > 0 && r.dec.has(ux, uy)) { change(-1); return; }
            if (arrows && r.inc.w > 0 && r.inc.has(ux, uy)) { change(1); return; }
            if (row.kind == psp_sddialog::SetKind::Slider && r.track.w > 0 && r.track.has(ux, uy)) {
                g_ptr.mode = 2; g_ptr.row = r.idx;
                slider_drag_to(r.idx, ux);
                return;
            }
            g_ptr.mode = 1; g_ptr.row = r.idx; g_press_row = r.idx;
            g_dirty = true;
            return;
        }
        g_ptr.mode = 3; g_ptr.scroll0 = g_view.scroll_pos();   // empty space: drag the list
        g_view.fling(0.f);
    }
}
void pointer_move(float ux, float uy) {
    if (!g_ptr.touch || g_ptr.mode == 0) pointer_hover(ux, uy);
    if (g_ptr.mode == 0) return;
    const int64_t t = now_ms();
    const float dy = uy - g_ptr.y0, dx = ux - g_ptr.x0;
    if (g_ptr.mode == 2) { slider_drag_to(g_ptr.row, ux); return; }
    if (g_ptr.mode == 5 || g_ptr.mode == 6) {   // the category list under a finger: a drag scrolls it (a tap on a category opens it on release)
        if (g_ptr.mode == 5 && std::fabs(dy) > 5.f) { g_ptr.mode = 6; g_ptr.moved = true; }
        if (g_ptr.mode == 6) { g_view.scroll_cats(-(uy - g_ptr.last_y)); if (std::fabs(dy) > 5.f) g_ptr.moved = true; g_ptr.last_y = uy; g_dirty = true; }
        return;
    }
    if (g_ptr.mode == 1) {   // a held row turns into a list drag once the pointer travels
        if (std::fabs(dy) > 4.f || std::fabs(dx) > 8.f) {
            if (std::fabs(dy) >= std::fabs(dx)) { g_ptr.mode = 3; g_ptr.scroll0 = g_view.scroll_pos(); g_press_row = -1; g_ptr.moved = true; }
            else if (!g_ptr.touch) { g_press_row = -1; g_ptr.mode = 0; }
        }
        if (g_ptr.mode == 1) return;
    }
    if (g_ptr.mode == 3) {
        if (std::fabs(dy) > 3.f) g_ptr.moved = true;
        if (g_ptr.moved) {
            g_view.set_scroll_pos(std::clamp(g_ptr.scroll0 - dy, 0.f, g_view.scroll_max()));
            const float dt = float(t - g_ptr.last_t) / 1000.f;
            if (dt > 0.001f) g_ptr.vy = 0.6f * g_ptr.vy + 0.4f * ((g_ptr.last_y - uy) / dt);
        }
        g_ptr.last_y = uy; g_ptr.last_t = t;
    } else if (g_ptr.mode == 4) {
        const auto& G = g_view.geom();
        const float room = std::max(1.f, G.scroll_track.h - 8.f - (G.scroll_thumb.h - 4.f));
        g_view.set_scroll_pos(std::clamp(g_ptr.scroll0 + dy * g_view.scroll_max() / room, 0.f, g_view.scroll_max()));
    }
}
void pointer_release(float ux, float uy) {
    (void)ux; (void)uy;
    if (g_ptr.mode == 5 && !g_ptr.moved) { goto_category(g_ptr.row); g_focus_tabs = false; }   // a tap on a category
    else if (g_ptr.mode == 1 && !g_ptr.moved) row_tap(g_ptr.row);
    else if (g_ptr.mode == 3 && g_ptr.touch && g_ptr.moved && std::fabs(g_ptr.vy) > 30.f && now_ms() - g_ptr.last_t < 120) g_view.fling(std::clamp(g_ptr.vy, -700.f, 700.f));
    g_ptr = Pointer{};
    g_press_row = -1;
    g_dirty = true;
}

}  // namespace
float psp_settings_render_scale() { return g_rs_game; }
bool psp_settings_report_contact() { return g_rep_contact; }   // the "Include my names" switch (psp_netplay.cpp, automatic desync report)

void psp_settings_set_frame_rate_hook(const PspFrameRateHook& hook) { g_fps = hook; }
void psp_settings_set_voice_hook(const PspVoiceHook& hook) { g_voice = hook; }
void psp_settings_add_cheat(const PspCheat& c) { if (g_cheats.size() < 16) g_cheats.push_back(c); }
void psp_settings_add_credit(const PspCredit& c) { if (g_credits.size() < size_t(ROW_CREDIT_END - ROW_CREDIT0 + 1)) g_credits.push_back(c); }
void psp_settings_add_debug_toggle(const PspDebugToggle& t) {
    g_dbg_toggles.push_back(t);
    if (t.group && std::find(g_dbg_groups.begin(), g_dbg_groups.end(), t.group) == g_dbg_groups.end() && g_dbg_groups.size() < size_t(ROW_GRP_END - ROW_GRP0 + 1)) g_dbg_groups.push_back(t.group);
}
void psp_settings_set_texpack_hook(const PspTexPackHook& hook) { g_texpack = hook; }
void psp_settings_set_mods_info(std::string (*info)()) { g_mods_info = info; }
void psp_settings_set_mod_installer(const PspModInstaller& inst) { g_installers.assign(1, inst); }
void psp_settings_add_mod_installer(const PspModInstaller& inst) {
    bool has_row = false;
    for (const PspModInstaller& in : g_installers) has_row = has_row || (in.group && inst.group && !std::strcmp(in.group, inst.group));
    if (g_installers.size() < 6 || has_row) g_installers.push_back(inst);
}
void psp_settings_set_mod_picks(const PspModPicks& p) { g_picks = p; }
void psp_settings_add_mod_option(const PspModOption& opt) { if (g_mod_opts.size() < 8) g_mod_opts.push_back(opt); }
bool psp_mod_option_on(const PspModOption& opt) { const std::string v = psp_settings_saved_value(opt.key); return v.empty() ? opt.def : v != "0"; }

void psp_settings_load_early() {
#if !defined(_WIN32) && !defined(__ANDROID__)
    for (char** e = environ; e && *e; ++e) g_launch_env.emplace_back(*e);
#endif
    const char* e = ENV_HOT("PSPRECOMP_SETTINGS_MENU");
    g_enabled = !(e && e[0] == '0');
    e = ENV_HOT("PSPRECOMP_SWAP_AB");
    g_confirm_cross = !(e && e[0] && e[0] != '0');
    read_file();
    if (auto b = g_saved.find("benchmark_start"); b != g_saved.end()) {   // once
        g_bench_boot = psp_game_module()->benchmark_env != nullptr;
        g_saved.erase(b); write_file("benchmark_start", "");
    }
    if (auto c = g_saved.find("driver_compare"); c != g_saved.end()) cmp_boot(std::string(c->second));
    const bool fresh = g_saved.empty();
    auto_once();
    struct AtEnd { ~AtEnd() { bench_boot_env(); } } at_end;
    for (int i = 0; i < 4; i++) { const char* e = std::getenv(k_hdr_env[i]); g_hdr_launch[i] = e ? e : ""; }
    if (keep_logs_on()) psp_keeplogs_archive_async();   // gzip the run before (prev_run.log) into logs/, off the startup path
    { auto co = g_saved.find("cloud_offer"); g_cloud_offer_on = co == g_saved.end() || co->second != "0"; }
    { auto ca = g_saved.find("crash_report_ask"); g_crash_ask = ca == g_saved.end() || ca->second != "0"; }
    if (!std::getenv("PSPRECOMP_VSYNC")) psp_plat::setenv_("PSPRECOMP_VSYNC", "auto");   // default: VRR or On by the display (a saved vsync value below wins)
    if (!std::getenv("PSPRECOMP_FULLSCREEN") && !std::getenv("PSPRECOMP_BORDERLESS") && !std::getenv("PSPRECOMP_WINDOW") && !std::getenv("PSPRECOMP_SCALE"))
        psp_plat::setenv_("PSPRECOMP_FULLSCREEN", "1");   // default: full screen (a saved display value below wins)
    if (auto dr = g_saved.find("dynamic_res"); dr != g_saved.end()) psp_plat::setenv_("PSPRECOMP_DYNAMIC_RES", dr->second == "0" ? "0" : "1");
    { const char* dr = std::getenv("PSPRECOMP_DYNAMIC_RES"); g_dynres = !(dr && !std::strcmp(dr, "0")); }   // default: on
    {   // Rollback netcode: 1-on-1 by default (PSPRECOMP_ROLLBACK=1; the tag / FFA switches 0), All modes = all three 1, Off = all three 0; the environment wins
        const char* env_rb = std::getenv("PSPRECOMP_ROLLBACK");   // (PSPRECOMP_ROLLBACK=0 in the environment = off everywhere: the tag / FFA switches follow it)
        const int mode = (env_rb && env_rb[0] == '0') ? 0 : rollback_setting();
        if (!std::getenv("PSPRECOMP_ROLLBACK")) psp_plat::setenv_("PSPRECOMP_ROLLBACK", mode >= 1 ? "1" : "0");
        for (const char* v : {"PSPRECOMP_TTROLLBACK", "PSPRECOMP_TAGTEAM_FFA_ROLLBACK"})
            if (!std::getenv(v)) psp_plat::setenv_(v, mode == 2 ? "1" : "0");
    }
    if (auto it = g_saved.find("vr_headset"); vr_pc_build() && it != g_saved.end() && !std::getenv("PSPRECOMP_XR")) psp_plat::setenv_("PSPRECOMP_XR", it->second == "1" ? "1" : "0");
    g_vr_at_start = vr_env_on();
    if (vr_env_on() && vr_pc_build()) {   // the player looks at the headset, not at the window
        if (!std::getenv("PSPRECOMP_PAD_BACKGROUND")) psp_plat::setenv_("PSPRECOMP_PAD_BACKGROUND", "1");
        if (!std::getenv("PSPRECOMP_RENDERER")) { psp_plat::setenv_("PSPRECOMP_RENDERER", "vulkan"); g_saved_renderer_off = true; }
    }
    const float env_menu = std::getenv("PSPRECOMP_MENU_RENDER_SCALE") ? rs_parse(std::getenv("PSPRECOMP_MENU_RENDER_SCALE")) : 0.f;   // the VR app's default: menus sharper than fights
    const auto vr_env = [] {   // these two win over the saved choice, and count without one
        if (const char* e = std::getenv("PSPRECOMP_DYNAMIC_RES")) g_dynres = std::strcmp(e, "0") != 0;
        if (const char* e = std::getenv("PSPRECOMP_XR_RATE")) psp_vr::set_rate(std::atoi(e));
    };
    vr_env();
#ifdef PSPRECOMP_HAVE_FG
    // With frame generation on, lsfg-vk and MAKO's layer must not load into the game (never two generators), so this is set
    // before the Vulkan instance exists. The mark tells our setting, inherited by "Restart now", from the player's own.
    for (const char* var : {"DISABLE_LSFGVK", "DISABLE_MAKO"}) {
        const std::string mark = std::string("PSPRECOMP_FG_SET_") + var;
        if (frame_gen_choice()) {
            if (!std::getenv(var)) { psp_plat::setenv_(var, "1"); psp_plat::setenv_(mark.c_str(), "1"); }
        } else if (std::getenv(mark.c_str())) {
            psp_plat::unsetenv_(var);
            psp_plat::unsetenv_(mark.c_str());
        }
    }
#endif
    { const char* q = std::getenv("PSPRECOMP_QUALITY"); auto it = g_saved.find("quality"); g_quality = psp_quality_parse(it != g_saved.end() ? it->second.c_str() : q); g_psp_battery_saver = g_quality == PSP_Q_BATTERY; }
    for (size_t i = 0; i < std::size(k_quality_rows); ++i) { const char* v = std::getenv(k_quality_rows[i].env); g_quality_env[i] = v && v[0]; }
    for (int m = 0; m < 2; ++m) if (const char* v = std::getenv(m ? "PSPRECOMP_MENU_FPS" : "PSPRECOMP_FPS")) g_fps_env[m] = std::atoi(v);
    if ((fresh || g_saved.empty()) && g_quality != PSP_Q_BATTERY && env_menu <= 0) return;
    std::string applied;
    auto put = [&](const char* var, const std::string& v) {
        psp_plat::setenv_(var, v.c_str());
        applied += std::string(" ") + var + "=" + v;
    };
    for (const auto& kv : g_saved)   // developer options (Debug page): env.<NAME> = value; empty = the default (not set)
        if (kv.first.compare(0, 4, "env.") == 0 && kv.first.size() > 4) {
            if (kv.second.empty()) psp_plat::unsetenv_(("PSPRECOMP_" + kv.first.substr(4)).c_str());
            else put(("PSPRECOMP_" + kv.first.substr(4)).c_str(), kv.second);
        }
    if (auto vit = g_saved.find("volume"); vit != g_saved.end()) { psp_audio_set_master_volume(std::atoi(vit->second.c_str())); applied += " volume=" + std::to_string(psp_audio_master_volume()); }
    if (auto sit = g_saved.find("speakers"); sit != g_saved.end()) psp_audio_set_speakers(std::atoi(sit->second.c_str()));
    if (auto rit = g_saved.find("reverb"); rit != g_saved.end()) psp_audio_set_reverb(rit->second != "0");
    if (auto mit = g_saved.find("mute_unfocused"); mit != g_saved.end()) psp_audio_set_mute_unfocused(mit->second != "0");
    auto it = g_saved.find("display");
    if (it != g_saved.end() && it->second == "fullscreen") put("PSPRECOMP_FULLSCREEN", "1");
    else if (it != g_saved.end() && it->second == "borderless") { put("PSPRECOMP_FULLSCREEN", "0"); put("PSPRECOMP_BORDERLESS", "1"); }
    else if (it != g_saved.end() && it->second == "window") {
        put("PSPRECOMP_FULLSCREEN", "0");
        auto k = g_saved.find("window_scale");
        if (k != g_saved.end() && std::atoi(k->second.c_str()) > 0) { put("PSPRECOMP_SCALE", k->second); psp_plat::unsetenv_("PSPRECOMP_WINDOW"); }
    }
    {   // the game boots in the menus: the engine starts at the menu scale, the in-game one is switched to when a battle runs
        float saved_game = 0, saved_menu = 0;
        if ((it = g_saved.find("render_scale")) != g_saved.end()) saved_game = rs_parse(it->second);
        if ((it = g_saved.find("menu_render_scale")) != g_saved.end()) saved_menu = rs_parse(it->second);
        const char* ev = ENV_HOT("PSPRECOMP_RENDER_SCALE");
        const float envn = (ev && ev[0]) ? rs_parse(ev) : 0.f;
        const bool env_auto = ev && ev[0] && envn <= 0;   // PSPRECOMP_RENDER_SCALE=auto: the engine picks one scale, no split
        if (!env_auto || saved_game > 0 || saved_menu > 0) {
            const float fallback = envn > 0 ? envn : 2.f;
            const float game = saved_game > 0 ? saved_game : fallback;
            const float menu = saved_menu > 0 ? saved_menu : env_menu > 0 ? env_menu : (saved_game > 0 ? saved_game : fallback);   // an old single saved value covers both
            g_rs_game = std::min(game, float(k_max_rs)); g_rs_menu = std::min(menu, float(k_max_rs));
            put("PSPRECOMP_RENDER_SCALE", rs_text(g_rs_menu));
        } else g_rs_split = false;
    }
    if ((it = g_saved.find("widescreen")) != g_saved.end()) put("PSPRECOMP_WIDESCREEN", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("fov")) != g_saved.end()) put("PSPRECOMP_FOV", it->second);
    if ((it = g_saved.find("lock_ring")) != g_saved.end()) put("PSPRECOMP_LOCK_RING", it->second == "0" ? "0" : "1");
    if ((it = g_saved.find("soft_focus")) != g_saved.end()) put("PSPRECOMP_SOFT_FOCUS", it->second == "0" ? "0" : "1");
    if ((it = g_saved.find("bloom")) != g_saved.end()) put("PSPRECOMP_BLOOM", it->second == "0" ? "0" : "1");
    if ((it = g_saved.find("wide_hud")) != g_saved.end()) put("PSPRECOMP_WIDE_HUD", it->second == "0" ? "0" : it->second == "2" ? "2" : "1");
    if ((it = g_saved.find("wide_hud_amount")) != g_saved.end() && std::atoi(it->second.c_str()) > 0) put("PSPRECOMP_WIDE_HUD_AMOUNT", it->second);
    if ((it = g_saved.find("tall_screen")) != g_saved.end()) put("PSPRECOMP_TALL_SCREEN", it->second == "0" ? "0" : "1");
    if ((it = g_saved.find("post_aa")) != g_saved.end()) put("PSPRECOMP_POST_AA", it->second == "2" ? "2" : it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("aniso")) != g_saved.end()) put("PSPRECOMP_ANISO", it->second);
    if ((it = g_saved.find("sharpen")) != g_saved.end()) put("PSPRECOMP_SHARPEN", it->second);
    if ((it = g_saved.find("brightness")) != g_saved.end()) put("PSPRECOMP_BRIGHTNESS", it->second);
    if ((it = g_saved.find("contrast")) != g_saved.end()) put("PSPRECOMP_CONTRAST", it->second);
    if ((it = g_saved.find("saturation")) != g_saved.end()) put("PSPRECOMP_SATURATION", it->second);
    if ((it = g_saved.find("hdr")) != g_saved.end()) put("PSPRECOMP_HDR", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("hdr_gamut")) != g_saved.end()) put("PSPRECOMP_HDR_GAMUT", it->second);
    if ((it = g_saved.find("hdr_boost")) != g_saved.end()) put("PSPRECOMP_HDR_BOOST", it->second);
    if ((it = g_saved.find("hdr_peak")) != g_saved.end()) put("PSPRECOMP_HDR_PEAK", it->second);
    if ((it = g_saved.find("hdr_paper")) != g_saved.end()) put("PSPRECOMP_HDR_PAPER", it->second);
    if ((it = g_saved.find("ssao")) != g_saved.end()) put("PSPRECOMP_SSAO", it->second);
    for (const StageFx& f : k_stage_fx) if ((it = g_saved.find(f.key)) != g_saved.end()) put(f.env, it->second);
    if ((it = g_saved.find("contact_shadows")) != g_saved.end()) put("PSPRECOMP_CONTACT_SHADOWS", it->second);
    if ((it = g_saved.find("rt_soft")) != g_saved.end()) psp_rt_set_softness(std::atoi(it->second.c_str()));
    if ((it = g_saved.find("rt_refl_fx")) != g_saved.end()) psp_rt_refl_fx_set_enabled(it->second != "0");
    if ((it = g_saved.find("rt_char_shadows")) != g_saved.end()) psp_rt_char_set_shadows(std::atoi(it->second.c_str()));
    if ((it = g_saved.find("rt_shadow_level")) != g_saved.end()) put("PSPRECOMP_VK_RT", it->second);   // nothing saved: the GPU's level (psp_rt_level_for)
    else if ((it = g_saved.find("rt_shadows")) != g_saved.end()) put("PSPRECOMP_VK_RT", it->second == "1" ? "2" : "0");   // before the levels: on = Medium
    if ((it = g_saved.find("rt_refl_level")) != g_saved.end()) put("PSPRECOMP_VK_RT_REFL", it->second);
    else if ((it = g_saved.find("rt_reflections")) != g_saved.end()) put("PSPRECOMP_VK_RT_REFL", it->second == "1" ? "2" : "0");   // before the levels: on = Medium
    if ((it = g_saved.find("ssr")) != g_saved.end()) put("PSPRECOMP_SSR", it->second);
    if ((it = g_saved.find("upscale")) != g_saved.end() && (it->second == "bilinear" || it->second == "sharp" || it->second == "bicubic" || it->second == "fsr"))
        put("PSPRECOMP_UPSCALE", it->second);
    if ((it = g_saved.find("hud_scale")) != g_saved.end()) put("PSPRECOMP_HUD_SCALE", it->second);
    if ((it = g_saved.find("fsr_sharp")) != g_saved.end()) put("PSPRECOMP_FSR_SHARPNESS", it->second == "-1" ? std::string("off") : std::to_string(std::atoi(it->second.c_str()) / 100.0));
    if (const int f = fps_wanted(false)) put("PSPRECOMP_FPS", std::to_string(f));
    if ((it = g_saved.find("voice")) != g_saved.end() && (it->second == "jp" || it->second == "en"))
        put("PSPRECOMP_VOICE", it->second);
    if ((it = g_saved.find("frame_gen")) != g_saved.end()) put("PSPRECOMP_FRAME_GEN", it->second);
    if ((it = g_saved.find("frame_gen_engine")) != g_saved.end()) put("PSPRECOMP_FRAME_GEN_ENGINE", it->second);
    if ((it = g_saved.find("frame_gen_quality")) != g_saved.end()) put("PSPRECOMP_FRAME_GEN_QUALITY", it->second);
    if ((it = g_saved.find("hd_textures")) != g_saved.end() && (it->second == "0" || it->second == "1"))
        put("PSPRECOMP_TEX_REPLACE", it->second);
    if ((it = g_saved.find("texture_pack")) != g_saved.end()) put("PSPRECOMP_TEXPACK_ID", it->second);   // psp_texpacks.h
    if ((it = g_saved.find("texture_pack_at")) != g_saved.end()) put("PSPRECOMP_TEXPACK_AT", it->second);
    if ((it = g_saved.find("achievements")) != g_saved.end()) put("PSPRECOMP_ACHIEVEMENTS", it->second == "0" ? "0" : "1");
    if ((it = g_saved.find("discord")) != g_saved.end() && (it->second == "0" || it->second == "1")) put("PSPRECOMP_DISCORD", it->second);
    if ((it = g_saved.find("spectate")) != g_saved.end() && (it->second == "0" || it->second == "1")) put("PSPRECOMP_SPECTATE", it->second);
    if ((it = g_saved.find("spectate_name")) != g_saved.end()) put("PSPRECOMP_SPECTATE_NAME", it->second);
    if ((it = g_saved.find("spectate_rank")) != g_saved.end()) put("PSPRECOMP_SPECTATE_RANK", it->second);
    if ((it = g_saved.find("spectate_bg")) != g_saved.end() && (it->second == "0" || it->second == "1")) put("PSPRECOMP_SPECTATE_BG", it->second);
    if ((it = g_saved.find("spectate_server")) != g_saved.end() && !it->second.empty() && !ENV_HOT("PSPRECOMP_SPECTATE_SERVER")) put("PSPRECOMP_SPECTATE_SERVER", it->second);
    if ((it = g_saved.find("renderer")) != g_saved.end() && !g_saved_renderer_off && (it->second == "gl" || it->second == "vulkan")) put("PSPRECOMP_RENDERER", it->second);
    if ((it = g_saved.find("vr_rate")) != g_saved.end()) psp_vr::set_rate(std::atoi(it->second.c_str()));
    if ((it = g_saved.find("dynamic_res")) != g_saved.end()) g_dynres = it->second != "0";
    vr_env();
    if ((it = g_saved.find("vr_comfort")) != g_saved.end()) psp_vr::set_comfort(it->second == "0" ? psp_vr::Comfort::Off : it->second == "2" ? psp_vr::Comfort::Edges : psp_vr::Comfort::Full);   // (1 was On)
    if ((it = g_saved.find("vr_hud_size")) != g_saved.end()) if (const int v = std::atoi(it->second.c_str()); v > 0) psp_vr::set_hud_size(70 + (std::clamp(v, 70, 120) - 70) / 10 * 10);
    if ((it = g_saved.find("vr_hud_distance")) != g_saved.end()) if (const int v = std::atoi(it->second.c_str()); v > 0) psp_vr::set_hud_distance(75 + (std::clamp(v, 75, 175) - 75) / 25 * 25);
    {
        const auto pct = [&](const char* key) { auto f = g_saved.find(key); const int v = f == g_saved.end() ? 0 : std::atoi(f->second.c_str()); return v > 0 ? std::clamp(v, 50, 200) / 10 * 10 : 100; };
        psp_vr::set_window_size(pct("vr_window_width"), pct("vr_window_height"));
    }
    if ((it = g_saved.find("vr_foveation")) != g_saved.end()) psp_vr::set_foveation(std::atoi(it->second.c_str()));
    if ((it = g_saved.find("vr_hud_around")) != g_saved.end()) psp_vr::set_hud_around(it->second != "0");
    if ((it = g_saved.find("vr_space_warp")) != g_saved.end()) psp_vr::set_space_warp(it->second == "1");
    if ((it = g_saved.find("vr_own_directions")) != g_saved.end()) psp_vr::set_own_directions(it->second != "0");
    if ((it = g_saved.find("vr_menus_3d")) != g_saved.end()) psp_vr::set_menus_3d(it->second != "0");
    if ((it = g_saved.find("vr_view")) != g_saved.end() && (it->second == "1" || it->second == "2" || it->second == "3") && !ENV_HOT("PSPRECOMP_XR_VIEW")) put("PSPRECOMP_XR_VIEW", it->second);
    if ((it = g_saved.find("astc_gpu")) != g_saved.end() && (it->second == "0" || it->second == "1") && !ENV_HOT("PSPRECOMP_TEXPACK_ASTC_GPU"))
        put("PSPRECOMP_TEXPACK_ASTC_GPU", it->second);   // (an explicit env, e.g. a test's A/B, wins)
    if ((it = g_saved.find("gpu_driver")) != g_saved.end()) {
        if (it->second.empty()) psp_plat::unsetenv_("PSPRECOMP_GPU_DRIVER");
        else put("PSPRECOMP_GPU_DRIVER", it->second);
    }
    if ((it = g_saved.find("button_prompts")) != g_saved.end()) put("PSPRECOMP_BUTTON_PROMPTS", it->second);
    if ((it = g_saved.find("mouse_camera")) != g_saved.end()) psp_ctrl_set_mouse_camera(it->second == "1");
    if ((it = g_saved.find("vibration")) != g_saved.end()) psp_rumble_set_level(std::atoi(it->second.c_str()));
    for (const auto& kv : g_saved) if (kv.first.rfind("vibration.", 0) == 0 && kv.first.size() > 10) psp_rumble_set_event_pct_key(kv.first.c_str() + 10, std::atoi(kv.second.c_str()));
    if ((it = g_saved.find("lr_buttons")) != g_saved.end()) put("PSPRECOMP_LR_TRIGGERS", it->second == "triggers" ? "1" : "0");
    if ((it = g_saved.find("chord_ms")) != g_saved.end() && !it->second.empty()) put("PSPRECOMP_CHORD_MS", it->second);
    if ((it = g_saved.find("p1_controller")) != g_saved.end()) put("PSPRECOMP_P1_CONTROLLER", it->second);
    if ((it = g_saved.find("touch_dpad_battle")) != g_saved.end()) put("PSPRECOMP_TOUCH_DPAD_BATTLE", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("touch")) != g_saved.end() && (it->second == "auto" || it->second == "on" || it->second == "off"))
        put("PSPRECOMP_TOUCH", it->second);
    if ((it = g_saved.find("window_size")) != g_saved.end() && g_saved.count("display") && g_saved["display"] == "window"
        && it->second.find('x') != std::string::npos) {
        put("PSPRECOMP_WINDOW", it->second);
        psp_plat::unsetenv_("PSPRECOMP_SCALE");
    }
    if ((it = g_saved.find("net_mode")) != g_saved.end() && (it->second == "internet" || it->second == "lan" || it->second == "pro"))
        put("PSPRECOMP_ADHOC_MODE", it->second);
    {   // PPSSPP compatible mode (psp_adhoc_pro.h): the saved options become the environment variables, which win when already set
        static const struct { const char* key; const char* var; } pro_keys[] = {
            {"pro_server", "PSPRECOMP_PRO_SERVER"}, {"pro_builtin", "PSPRECOMP_PRO_BUILTIN_SERVER"}, {"pro_offset", "PSPRECOMP_PRO_PORT_OFFSET"},
            {"pro_min_timeout", "PSPRECOMP_PRO_MIN_TIMEOUT_MS"}, {"pro_forced_connect", "PSPRECOMP_PRO_FORCED_FIRST_CONNECT"},
            {"pro_oriport", "PSPRECOMP_PRO_ORIPORT"}, {"pro_ext", "PSPRECOMP_PRO_EXT"}, {"pro_channel", "PSPRECOMP_PRO_CHANNEL"}, {"pro_nick", "PSPRECOMP_PRO_NICK"}, {"pro_mac", "PSPRECOMP_PRO_MAC"}};
        for (const auto& k : pro_keys)
            if ((it = g_saved.find(k.key)) != g_saved.end() && !it->second.empty() && !std::getenv(k.var)) put(k.var, it->second);
    }
    if ((it = g_saved.find("net_server")) != g_saved.end() && !it->second.empty()) put("PSPRECOMP_ADHOC_SERVER", it->second);
    if ((it = g_saved.find("net_room")) != g_saved.end()) put("PSPRECOMP_ADHOC_ROOM", it->second);
    if ((it = g_saved.find("net_peers")) != g_saved.end()) put("PSPRECOMP_ADHOC_PEERS", it->second);
    if ((it = g_saved.find("net_upnp")) != g_saved.end()) put("PSPRECOMP_ADHOC_UPNP", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("net_ping")) != g_saved.end()) put("PSPRECOMP_PING_OVERLAY", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("auto_desync")) != g_saved.end()) put("PSPRECOMP_AUTO_DESYNC", it->second == "0" ? "0" : "1");
    if ((it = g_saved.find("net_input_delay")) != g_saved.end() && !it->second.empty()) put("PSPRECOMP_NET_DELAY", it->second);
    if (const int f = fps_wanted(true)) put("PSPRECOMP_MENU_FPS", std::to_string(f));
    if ((it = g_saved.find("fps_counter")) != g_saved.end()) put("PSPRECOMP_FPS_COUNTER", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("vsync")) != g_saved.end() && (it->second == "0" || it->second == "1" || it->second == "2")) put("PSPRECOMP_VSYNC", it->second);
    if ((it = g_saved.find("perf_overlay")) != g_saved.end()) put("PSPRECOMP_PERF_HUD", it->second == "1" ? "1" : "0");
    if ((it = g_saved.find("ge_ring")) != g_saved.end() && (it->second == "map" || it->second == "sub"))
        put("PSPRECOMP_GE_RING", it->second);
    std::fprintf(stderr, "[SETTINGS] %s:%s\n", settings_path().c_str(), applied.c_str());
}

bool psp_settings_menu_open() { return g_open.load(); }
bool psp_settings_test_open() { return g_test.active.load(); }

void psp_settings_request_open() { g_request_open.store(true); }
void psp_settings_request_open_saves() { g_request_saves.store(true); }
void psp_settings_cloud_prompt_window(bool load) { g_cloud_prompt_req.fetch_or(load ? 3 : 1); }
unsigned psp_settings_open_serial() { return g_open_serial.load(); }
bool psp_settings_take_gate_dirty() { return g_gate_dirty.exchange(false); }

bool psp_settings_handle_event(const SDL_Event& ev) {
    if (!g_enabled) return false;
    const bool open = g_open.load();
    if (open && g_cap.active && cap_event(ev)) return true;   // waiting for the button / key of a remap
    switch (ev.type) {
    case SDL_KEYDOWN: {
        const SDL_Keycode k = ev.key.keysym.sym;
        if (open && g_test.active) {   // the test screen: only these keys are the menu's (everything else is a button under test)
            if (k == SDLK_ESCAPE || k == SDLK_F1 || k == SDLK_AC_BACK) { if (!ev.key.repeat) test_end(); return true; }
            if (k == SDLK_F3) { if (!ev.key.repeat) { g_test.view ^= 1; g_dirty = true; } }
            else if (k == SDLK_PAGEDOWN || k == SDLK_F2) { if (!ev.key.repeat) test_set_player(g_test.player + 1); }
            else if (k == SDLK_PAGEUP) { if (!ev.key.repeat) test_set_player(g_test.player - 1); }
            return false;
        }
        if (k == SDLK_ESCAPE || k == SDLK_F1) {
            if (ev.key.repeat) return true;
            if (!open) { g_device = 1; set_open(true); return true; }
            if (g_closing) { return true; }
            if (g_edit.active) { edit_end(); return true; }   // cancel the text entry only
            if (k == SDLK_F1) set_open(false); else go_back();
            return true;
        }
        if (!open || g_closing) return false;
        g_device = 1;
        if (g_edit.active) {   // text arrives as SDL_TEXTINPUT; only navigation keys act here
            const psp_sddialog::SetGeom* g = &g_view.geom();
            switch (k) {
            case SDLK_UP: edit_move(-1, 0, g); break;
            case SDLK_DOWN: edit_move(1, 0, g); break;
            case SDLK_LEFT: edit_move(0, -1, g); break;
            case SDLK_RIGHT: edit_move(0, 1, g); break;
            case SDLK_BACKSPACE: edit_backspace(); break;
            case SDLK_v: if (ev.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)) edit_paste(); break;   // Ctrl+V (Cmd+V on a Mac)
            case SDLK_RETURN: case SDLK_KP_ENTER: if (!ev.key.repeat) edit_commit(); break;
            default: break;
            }
            return false;
        }
        switch (padmap::latin_key(ev.key.keysym)) {
        case SDLK_UP: nav(1); g_device = 1; break;
        case SDLK_DOWN: nav(2); g_device = 1; break;
        case SDLK_LEFT: nav(4); g_device = 1; break;
        case SDLK_RIGHT: nav(8); g_device = 1; break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_x: case SDLK_SPACE:
            if (!ev.key.repeat) confirm();
            break;
        case SDLK_z: case SDLK_BACKSPACE:
            if (!ev.key.repeat) go_back();
            break;
        case SDLK_q: case SDLK_PAGEUP:
            if (!ev.key.repeat) switch_page(-1);
            break;
        case SDLK_e: case SDLK_TAB: case SDLK_PAGEDOWN:
            if (!ev.key.repeat) switch_page(1);
            break;
        case SDLK_i:
            if (!ev.key.repeat && !any_dlg()) { g_view.toggle_help(); g_dirty = true; }
            break;
        default: break;
        }
        return false;   // the event loop still tracks key state (the game sees none while blocked)
    }
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP: {
        const bool down = ev.type == SDL_CONTROLLERBUTTONDOWN;
        const uint8_t b = ev.cbutton.button;
        if (b == SDL_CONTROLLER_BUTTON_LEFTSTICK) g_l3 = down;
        if (b == SDL_CONTROLLER_BUTTON_RIGHTSTICK) g_r3 = down;
        if (down && (b == SDL_CONTROLLER_BUTTON_GUIDE ||
                     ((b == SDL_CONTROLLER_BUTTON_LEFTSTICK || b == SDL_CONTROLLER_BUTTON_RIGHTSTICK) && g_l3 && g_r3))) {
            if (open && !g_closing) set_open(false); else { g_device = ev.cbutton.which == PSP_TOUCH_PAD_ID ? 2 : 0; set_open(true); }
            return true;
        }
        if (const uint32_t d = dpad_bit(b)) {
            if (down) g_pad_dpad = d; else if (g_pad_dpad == d) g_pad_dpad = 0;
        }
        if (open && g_test.active) return false;   // every pad button is under test: the menu does not take any
        if (!open || g_closing || !down) return false;
        g_device = ev.cbutton.which == PSP_TOUCH_PAD_ID ? 2 : 0;
        const uint8_t ok = g_confirm_cross ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B;
        const uint8_t back = g_confirm_cross ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A;
        if (g_edit.active) {   // the on-screen keyboard: confirm presses a key, back deletes (cancels when empty), Start = done, shoulders = layers
            if (b == ok) edit_press_focus();
            else if (b == back) { if (g_edit.buf.empty()) edit_end(); else edit_backspace(); }
            else if (b == SDL_CONTROLLER_BUTTON_START) edit_commit();
            else if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) { g_edit.shift = !g_edit.shift; g_edit.symbols = false; edit_clamp_focus(); }
            else if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) { g_edit.symbols = !g_edit.symbols; g_edit.shift = false; edit_clamp_focus(); }
            return false;
        }
        if (b == ok) confirm();
        else if (b == back) go_back();
        else if (b == SDL_CONTROLLER_BUTTON_START) set_open(false);
        else if (b == SDL_CONTROLLER_BUTTON_Y && !any_dlg()) { g_view.toggle_help(); g_dirty = true; }   // the whole description
        else if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) switch_page(-1);
        else if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) switch_page(1);
        return false;
    }
    case SDL_TEXTINPUT:
        if (open && g_edit.active) {
            for (const char* c = ev.text.text; *c; ++c) edit_append(*c);
            return true;
        }
        return false;
    case SDL_CONTROLLERAXISMOTION:
        if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) g_lx = ev.caxis.value;
        if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) g_ly = ev.caxis.value;
        return false;
    case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: {
        if (!open || g_closing) return false;
        if (g_test.active) {   // the test screen: click a player tab or Exit, right click leaves
            if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.which != SDL_TOUCH_MOUSEID) {
                float ux = 0, uy = 0;
                if (ev.button.button == SDL_BUTTON_RIGHT) test_end();
                else if (ev.button.button == SDL_BUTTON_LEFT && mouse_to_canvas(ev.button.x, ev.button.y, &ux, &uy)) {
                    const auto& g = g_view.geom();
                    if (g.test_exit.has(ux, uy)) test_end();
                    for (size_t i = 0; i < g.test_views.size(); ++i) if (g.test_views[i].has(ux, uy)) { g_test.view = int(i); g_dirty = true; }
                    for (size_t i = 0; i < g.test_tabs.size(); ++i) if (g.test_tabs[i].has(ux, uy)) test_set_player(int(i));
                }
            }
            return false;
        }
        if (ev.type == SDL_MOUSEWHEEL) {
            if (ev.wheel.which == SDL_TOUCH_MOUSEID || g_edit.active) return false;
            g_device = 1;
            if (any_dlg()) return false;
            int mx = 0, my = 0; float wx = 0, wy = 0;
            SDL_GetMouseState(&mx, &my);
            if (mouse_to_canvas(mx, my, &wx, &wy) && g_view.geom().side.has(wx, wy)) { g_view.scroll_cats(-float(ev.wheel.preciseY) * 22.f); return false; }   // over the category list
            g_view.fling(0.f);
            g_view.scroll_by(-float(ev.wheel.preciseY) * 22.f);
            return false;
        }
        if (ev.type == SDL_MOUSEMOTION ? ev.motion.which == SDL_TOUCH_MOUSEID : ev.button.which == SDL_TOUCH_MOUSEID) return false;
        float ux = 0, uy = 0;
        const int mx = ev.type == SDL_MOUSEMOTION ? ev.motion.x : ev.button.x, my = ev.type == SDL_MOUSEMOTION ? ev.motion.y : ev.button.y;
        if (!mouse_to_canvas(mx, my, &ux, &uy)) return false;
        if (ev.type == SDL_MOUSEMOTION) {
            if (g_device != 1 && std::abs(ev.motion.xrel) + std::abs(ev.motion.yrel) < 2) return false;   // a settling cursor does not take over from the pad
            g_device = 1;
            pointer_move(ux, uy);
        } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
            if (ev.button.button == SDL_BUTTON_LEFT) pointer_press(ux, uy, false);
            else if (ev.button.button == SDL_BUTTON_RIGHT) { g_device = 1; go_back(); }
        } else if (ev.button.button == SDL_BUTTON_LEFT) pointer_release(ux, uy);
        return false;
    }
    case SDL_FINGERDOWN: case SDL_FINGERMOTION: case SDL_FINGERUP: {
        if (!open || g_closing || psp_touch_editing()) return false;
        float ux = 0, uy = 0;
        if (!to_canvas(ev.tfinger.x, ev.tfinger.y, &ux, &uy)) return false;
        if (g_test.active) {   // the on-screen controls are under test: a touch on a tab or Exit is the menu's, the rest goes to the controls
            if (ev.type == SDL_FINGERDOWN) {
                const auto& g = g_view.geom();
                if (g.test_exit.has(ux, uy)) { test_end(); return true; }
                for (size_t i = 0; i < g.test_views.size(); ++i) if (g.test_views[i].has(ux, uy)) { g_test.view = int(i); g_dirty = true; return true; }
                for (size_t i = 0; i < g.test_tabs.size(); ++i) if (g.test_tabs[i].has(ux, uy)) { test_set_player(int(i)); return true; }
            }
            return false;
        }
        if (ev.type == SDL_FINGERDOWN) {
            if (g_ptr.mode != 0 && g_ptr.touch) return true;   // one finger drives the menu
            pointer_press(ux, uy, true);
            g_ptr.finger = ev.tfinger.fingerId;
        } else if (g_ptr.touch && g_ptr.finger == ev.tfinger.fingerId) {
            if (ev.type == SDL_FINGERMOTION) pointer_move(ux, uy);
            else pointer_release(ux, uy);
        }
        return true;
    }
    case SDL_WINDOWEVENT:
        if (open) {   // size change (or F11): the display rows follow
            if (!is_fixed_size()) pick_window_size();
            g_dirty = true;
        }
        return false;
    default:
        return false;
    }
}

static void quality_display_tick() {   // the presets' render scale follows the display too
    static int64_t next = 0;
    if (!win() || now_ms() < next) return;
    next = now_ms() + 2000;
    if (g_scale_cap != scale_cap_now()) quality_apply();
}
static void default_frame_rate_tick() {   // the caps the player has not set follow the display: another one, another rate
    static int64_t next = 0; static int told[2] = {};
    if (g_fps.count < 1 || !win() || now_ms() < next) return;
    next = now_ms() + 2000;
    for (const bool menu : {false, true}) {
        auto set = menu ? g_fps.menu_set : g_fps.set;
        if (!set || fps_wanted(menu)) continue;
        const int f = fps_default(menu);
        if (f == told[menu]) continue;
        std::fprintf(stderr, "[SETTINGS] default %s frame cap %d fps (the display's rate)\n", menu ? "menu" : "battle", told[menu] = f);
        set(f);
    }
}

// HDR settings per display (psp_hdr_store.h): when the game is on another display than before, that display's values apply.
static void hdr_display_tick() {
#ifndef __ANDROID__
    static int64_t next = 0;
    if (now_ms() < next) return;
    next = now_ms() + 1000;
    if (!psp_hdr_encoding()) return;
    std::string name = g_psp_hdr.display_id ? g_psp_hdr.display_id() : "";
    if (name.empty() && win()) if (const char* n = SDL_GetDisplayName(std::max(0, SDL_GetWindowDisplayIndex(win())))) name = n;
    static const char* test = ENV_HOT("PSPRECOMP_HDR_TEST_DISPLAY");   // a file with the name to use (tests)
    if (test) { std::ifstream f(test); name.clear(); std::getline(f, name); }
    const std::string id = hdr_display_key(name);
    if (id == g_hdr_disp) return;   // (empty: a display without a name uses the plain keys)
    g_hdr_disp = id; g_hdr_disp_name = name;
    if (hdr_adopt(g_saved, id)) write_file("hdr display", id);
    void (*const set[4])(int) = {psp_hdr_set_paper, psp_hdr_set_peak, psp_hdr_set_boost, psp_hdr_set_gamut};
    static const int dflt[4] = {0, 0, 1, 2};   // Auto, Auto, Low, Medium
    for (int i = 0; i < 4; i++) {
        const auto it = g_saved.find(hdr_key(k_hdr_keys[i]));
        const std::string& v = it != g_saved.end() ? it->second : g_hdr_launch[i];
        set[i](v.empty() ? dflt[i] : std::atoi(v.c_str()));
    }
    g_dirty = true;
    std::fprintf(stderr, "[HDR] display \"%s\": paper %d%s, peak %d%s, highlights %d, colour %d\n", id.c_str(), psp_hdr_paper(), psp_hdr_paper_auto() ? " (auto)" : "",
                 psp_hdr_peak(), psp_hdr_peak_auto() ? " (auto)" : "", psp_hdr_boost(), psp_hdr_gamut());
#endif
}

// The texts call the button that confirms Cross: `word` is what the player presses instead (on a touch screen he taps).
static void name_confirm(std::string& s, const std::string& word) {
    const bool tap = g_device == 2;
    if (word == "Cross" && !tap) return;
    const std::pair<const char*, std::string> names[] = {{tap ? "Press Cross (or click)" : "Press Cross", tap ? "Tap" : "Press " + word}, {"Press Cross", "Tap"},
                                                         {"(or Cross)", tap ? "(or a tap)" : "(or " + word + ")"}, {"; Cross downloads", (tap ? "; a tap" : "; " + word) + " downloads"},
                                                         {", Cross adds", (tap ? ", a tap" : ", " + word) + " adds"}};
    for (const auto& n : names)
        for (size_t i = 0, len = std::strlen(n.first); (i = s.find(n.first, i)) != std::string::npos; i += n.second.size()) s.replace(i, len, n.second);
}

void psp_settings_redraw() { g_redraw = true; }
int psp_settings_due_ms() { return int(std::clamp<int64_t>(g_draw_at - now_ms(), 0, 100)); }

void psp_settings_tick() {
    if (static int hz = -1, warp = 0; hz < 0 || (g_quality == PSP_Q_AUTO && psp_vr::headset_wanted() && (hz != quality_hz() || warp != quality_warp()))) { hz = quality_hz(); warp = quality_warp(); quality_apply(); }   // Automatic needs the graphics device, which is up now; in a headset it goes by the refresh rate
    quality_display_tick();
    quality_split_tick();
    quality_cycle_tick();
    auto_tick();
    if (g_auto_once) { g_auto_once = false; ge_draw_toast_deferred("Graphics quality is now Automatic: it adapts to this device. Change it in Settings > Graphics.", 8000); }
    bench_boot_tick();
    if (!g_bench_boot) default_frame_rate_tick();
    frame_gen_tick();
    vr_seen_tick();
    hdr_display_tick();
    if (g_cap.active && (now_ms() - g_cap.t0 > k_cap_ms || !g_open.load())) cap_end("Timed out, nothing changed");
    if (g_cap.active) g_dirty = true;   // the countdown
    report_tick();
    if (g_request_open.exchange(false) && !g_open.load()) { open_unasked(); g_gate_dirty.store(true); }
    {   // the run before ended abnormally: ask once, a few seconds after the start (psp_crashreport.cpp)
        static bool watch = false;
        if (!watch) { watch = true; psp_crash::install_event_watch(); }
        static int64_t shown_at = 0;
        static const int64_t t_first = now_ms();
        if (!g_crash_shown && now_ms() - t_first > 4000) {
            if (!psp_crash::popup_wanted() || !g_crash_ask) { g_crash_shown = true; std::fprintf(stderr, "[CRASHREPORT] no question (%s)\n", !g_crash_ask ? "turned off" : psp_crash::previous().abnormal ? "test run" : "previous run was not a crash"); }
            else if (!g_open.load() && !psp_adhoc_connected() && !psp_adhoc_in_session()) {
                open_unasked();
                if (g_open.load()) {
                    g_crash_shown = true; g_crash_stage = 0; g_crash_note.clear();
                    g_dlg_kind = 2; g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; g_gate_dirty.store(true);
                    shown_at = now_ms();
                    std::fprintf(stderr, "[CRASHREPORT] asking: %s\n", psp_crash::previous().reason.c_str());
                }
            }
        }
        if (g_cmp_show && now_ms() - t_first > 4000 && !g_open.load() && !g_dlg_open && !psp_adhoc_connected() && !psp_adhoc_in_session()) {   // Compare Drivers has finished: its results, once
            open_unasked();
            if (g_open.load()) { g_cmp_show = false; cmp_clear(); g_dlg_kind = 15; g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; g_gate_dirty.store(true); std::fprintf(stderr, "[DRIVERS] results:\n%s\n", cmp_text().c_str()); }
        }
        // test rigs: PSPRECOMP_TEST_CRASHPOPUP_ANSWER=send|notnow|never answers the question 3 s after it appeared (screenshots in between)
        static const char* ans = ENV_HOT("PSPRECOMP_TEST_CRASHPOPUP_ANSWER");
        if (ans && ans[0] && shown_at && g_crash_stage == 0 && now_ms() - shown_at > 3000)
            crash_choose(!std::strcmp(ans, "send") ? 0 : !std::strcmp(ans, "never") ? 2 : 3);
        if (ans && ans[0] && g_crash_stage >= 2 && shown_at && !g_edit.active) { static int64_t done_at = 0; if (!done_at) done_at = now_ms(); else if (now_ms() - done_at > 3000) { crash_choose(0); shown_at = 0; } }
    }
    {   // cloud sync prompts (a save list is open = a safe moment): a conflict first, else the offer on the Load list
        static const char* tp = ENV_HOT("PSPRECOMP_TEST_CLOUD_PROMPT");   // test rigs: <seconds after start> acts as if the Load list opened then
        static const int64_t t0 = now_ms();
        if (tp && tp[0] && now_ms() - t0 > int64_t(std::atoi(tp)) * 1000) { g_cloud_prompt_req.fetch_or(3); tp = nullptr; }
        const int req = g_cloud_prompt_req.load();
        if (req && !g_open.load() && !g_dlg_open && g_crash_shown && psp_cloud_svc::initialised()) {
            const bool conflict = conflict_prepare();
            const bool offer = !conflict && (req & 2) && g_cloud_offer_on && !g_cloud_offer_shown && !psp_cloud_svc::configured() &&
                               psp_cloud_svc::config().provider == psp_cloud_svc::Provider::Off;
            if (conflict || offer) {
                open_unasked();
                if (g_open.load()) {
                    g_cloud_prompt_req.store(0);
                    g_dlg_kind = conflict ? 6 : 5; g_dlg_open = true; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; g_gate_dirty.store(true);
                    if (offer) g_cloud_offer_shown = true;
                    std::fprintf(stderr, "[CLOUD] asking: %s\n", conflict ? ("save conflict " + g_conflict_suffix).c_str() : "the sync offer (sync is not set up)");
                }
            } else g_cloud_prompt_req.store(0);
        }
        static const char* ans = ENV_HOT("PSPRECOMP_TEST_CLOUD_ANSWER");   // test rigs: answers the popup (button number) 3 s after it showed
        static int64_t shown = 0;
        if (g_dlg_open && (g_dlg_kind == 5 || g_dlg_kind == 6)) { if (!shown) shown = now_ms(); else if (ans && ans[0] && now_ms() - shown > 3000) { shown = 0; cloud_prompt_choose(std::atoi(ans)); } }
        else shown = 0;
    }
    if (g_request_saves.exchange(false)) {
        if (!g_open.load()) { open_unasked(); g_gate_dirty.store(true); }
        if (g_open.load() && !g_closing) open_category(PAGE_SAVES);
    }
    {   // test rigs: PSPRECOMP_TEST_OPEN_TESTCONTROLS=<seconds after start> opens Settings > Controls > Test Controls by itself
        static const int at = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_OPEN_TESTCONTROLS"); return e ? std::atoi(e) : -1; }();
        static bool done = false;
        if (at >= 0 && !done && now_ms() > int64_t(at) * 1000) {
            if (!g_open.load()) { set_open(true); g_gate_dirty.store(true); }
            else { test_begin(); if (const char* v = ENV_HOT("PSPRECOMP_TEST_TESTCONTROLS_VIEW")) g_test.view = std::atoi(v) ? 1 : 0; done = true; }
        }
    }
    {   // test rigs: PSPRECOMP_TEST_OPEN_PAGE=padmap|keys|vib|credits|net|netspec|netpro[:<seconds after start>] opens Settings > Controls > Controller Layout / Keyboard Controls, or Settings > Network (netspec / netpro select the Spectator Site / PPSSPP Compatible section) by itself
        static const char* spec = ENV_HOT("PSPRECOMP_TEST_OPEN_PAGE");
        static int stage = 0;
        if (spec && spec[0] && stage < 2) {
            const char* colon = std::strchr(spec, ':');
            const int at = colon ? std::atoi(colon + 1) : 4;
            static const int64_t t_first = now_ms();
            if (now_ms() - t_first > int64_t(at) * 1000) {
                if (!g_open.load()) { if (stage == 0) { set_open(true); g_gate_dirty.store(true); } }
                else if (!g_closing) {
                    static const struct { const char* name; int cat, sub; } k_pages[] = {{"skins", PAGE_MODS, PAGE_PICKS}, {"modsinst", PAGE_MODS, PAGE_MODINST}, {"mods", PAGE_MODS, -1}, {"netadv", PAGE_NETWORK, PAGE_ADV_NET},
                        {"ctrladv", PAGE_CONTROLS, PAGE_ADV_CTRL}, {"ctrl", PAGE_CONTROLS, -1}, {"gfxadv", PAGE_GRAPHICS, PAGE_ADV_GFX}, {"gfxvr", PAGE_DISPLAY, -1}, {"gpu", PAGE_GPU, -1}, {"gfx", PAGE_GRAPHICS, -1}, {"fxadv", PAGE_EFFECTS, PAGE_ADV_FX}, {"vib", PAGE_CONTROLS, PAGE_VIB}, {"credits", PAGE_SYSTEM, PAGE_CREDITS}, {"debug", PAGE_DEBUG, -1}};
                    int pick = -1;
                    for (int k = 0; k < int(sizeof k_pages / sizeof k_pages[0]) && pick < 0; k++) { const size_t n = std::strlen(k_pages[k].name); if (!std::strncmp(spec, k_pages[k].name, n) && (!spec[n] || spec[n] == ':')) pick = k; }
                    if (pick >= 0) {
                        open_category(k_pages[pick].cat);
                        if (k_pages[pick].sub >= 0) enter_sub(k_pages[pick].sub);
                        if (!std::strcmp(k_pages[pick].name, "gfxvr")) for (size_t i = 0; i < g_rows.size(); i++) if (int(g_rows[i]) == ROW_VR_FOVEA || int(g_rows[i]) == ROW_VR_WARP) { g_sel = int(i); g_sel_page[page_id()] = g_sel; g_dirty = true; }   // the last row of the VR section
                        stage = 2;
                    } else if (!std::strncmp(spec, "net", 3)) {   // netspec / netpro: Settings > Network with the Spectator Site / PPSSPP Compatible section's first row selected
                        open_category(PAGE_NETWORK);
                        const int want = !std::strncmp(spec, "netpro", 6) ? ROW_PRO_SERVER : !std::strncmp(spec, "netspec", 7) ? ROW_SPEC_ON : -1;
                        for (size_t i = 0; want >= 0 && i < g_rows.size(); i++) if (int(g_rows[i]) == want) { g_sel = int(i); g_sel_page[page_id()] = g_sel; g_dirty = true; break; }
                        stage = 2;
                    } else {
                    open_category(PAGE_CONTROLS);
                    enter_sub(!std::strncmp(spec, "keys", 4) ? PAGE_KEYS : PAGE_PADMAP);
                    stage = 2;
                    }
                }
            }
        }
    }
    {   // test rigs: PSPRECOMP_TEST_SETTINGS_KEYS=up,down,left,right,enter,back,restart,... : one key press every 600 ms (from 2 s after the menu opened) through the keyboard handler
        static const char* spec = ENV_HOT("PSPRECOMP_TEST_SETTINGS_KEYS");
        static size_t at = 0; static int64_t next = 0;
        if (spec && spec[0] && g_open.load() && !g_closing && at < std::strlen(spec)) {
            if (!next) next = now_ms() + 2000;
            if (now_ms() >= next) {
                const char* e = std::strchr(spec + at, ',');
                const std::string k(spec + at, e ? size_t(e - (spec + at)) : std::strlen(spec + at));
                at = e ? size_t(e - spec) + 1 : std::strlen(spec);
                if (k == "restart") restart_now();   // the dialog's "Restart now"
                const SDL_Keycode sym = k == "up" ? SDLK_UP : k == "down" ? SDLK_DOWN : k == "left" ? SDLK_LEFT : k == "right" ? SDLK_RIGHT : k == "enter" ? SDLK_RETURN : k == "info" ? SDLK_i : k == "next" ? SDLK_e : SDLK_ESCAPE;
                SDL_Event ev{}; ev.type = SDL_KEYDOWN; ev.key.keysym.sym = sym; ev.key.state = SDL_PRESSED;
                psp_settings_handle_event(ev);
                next = now_ms() + 600;
            }
        }
    }
    {   // menu <-> in-game render scale: the game module reports the context; the targets are resized while the game thread is parked
        const float want = desired_rs();
        if (g_rs_split && !g_pending_rs.load() && want != g_rs_requested && want != ge_draw_chosen_scale()) { g_pending_rs = want; }
        g_rs_requested = want;
        if (!g_open.load() && g_pending_rs.load() && g_parked.load() > 0) {
            if (!ge_draw_set_render_scale(g_pending_rs.load())) std::fprintf(stderr, "[SETTINGS] render scale change refused (PSPRECOMP_GE_AB is on)\n");
            g_pending_rs = 0;
        }
    }
    const bool dyn = g_dynres && !g_bench_boot && g_in_game.load() && renderer_vulkan_at_start();
    const int cap = g_fps.get ? g_fps.get() : psp_vr::headset() ? 1000 : 30;
    int goal = psp_vr::headset() ? psp_dynres_goal(cap, 1, psp_vr::shown_rate() / (psp_vr::warping() ? 2 : 1), 0) : psp_dynres_goal(cap, psp_vsync_wanted(), psp_present_refresh_hz(), psp_present_cap_fps());
    if (goal > 0) goal = psp_fg_goal(goal);   // Frame Generation 2x / 3x / 4x: only the real frames have to reach their share
    ge_draw_dynamic_scale(!dyn ? 0.f : g_open.load() ? -1.f : float(goal));
    if (!g_open.load()) {
        if (g_closed_at && now_ms() - g_closed_at > 20000) {   // (opened again sooner, it need not paint its artwork and panels again)
            g_closed_at = 0;
            psp_sddialog::settings_free_images(std::move(g_canvas));
        }
        return;
    }
    if (!g_closing && (psp_adhoc_connected() || psp_adhoc_in_session())) {   // a match started while the menu was open (e.g. from a pad press queued before): give the game back
        std::fprintf(stderr, "[SETTINGS] closing: multiplayer session started\n");
        set_open(false);
    }
    if (g_test.active) test_tick(now_ms());
    else if (!g_closing) held_dir_update();
    // A render scale change waits until the game has parked (no display list in flight).
    if (g_pending_wide >= 0 && g_parked.load() > 0) {
        ge_draw_set_widescreen(g_pending_wide != 0);
        g_pending_wide = -1;
        g_dirty = true;
    }
    if (g_pending_rs && g_parked.load() > 0) {
        if (!ge_draw_set_render_scale(g_pending_rs))
            std::fprintf(stderr, "[SETTINGS] render scale change refused (PSPRECOMP_GE_AB is on)\n");
        g_pending_rs = 0;
        g_dirty = true;
    }
    { static bool done = false; if (!done && ENV_HOT("PSPRECOMP_TEST_SPEC_REGISTER")) { done = true; psp_spectate_cfg::register_async(); } }   // test rigs: register at start-up (no online match needed)
    {   // first registration with the spectator server: show the recovery code ONCE, as soon as the player is out of multiplayer (opens the menu, like the crash question)
        static int64_t next = 0; const int64_t tn = now_ms();
        if (tn >= next && g_spec_dlg == 0 && !g_dlg_open && psp_spectate_cfg::recovery_notice_pending()) {
            next = tn + 1000;
            if (!psp_adhoc_connected() && !psp_adhoc_in_session()) {
                std::string c; if (!g_open.load()) open_unasked();
                if (g_open.load() && psp_spectate_cfg::take_recovery_notice(&c)) { g_spec_notice = c; g_spec_dlg = 3; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; g_gate_dirty.store(true); std::fprintf(stderr, "[SPECSITE] showing the recovery code dialog (once)\n"); }
            }
        }
    }
    {   // registered players who were never offered the Discord link (registered before this existed): offer once, out of multiplayer
        static int64_t next = 0; const int64_t tn = now_ms();
        if (tn >= next && g_spec_dlg == 0 && !g_dlg_open && !psp_spectate_cfg::recovery_notice_pending()) {
            next = tn + 5000;
            if (!psp_adhoc_connected() && !psp_adhoc_in_session() && psp_spectate_cfg::discord_offer_pending()) {
                if (!g_open.load()) open_unasked();
                if (g_open.load()) { psp_spectate_cfg::discord_offer_done(); g_spec_dlg = 4; g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; g_gate_dirty.store(true); std::fprintf(stderr, "[SPECSITE] offering the Discord link (once)\n"); }
            }
        }
    }
    const int64_t t = now_ms();
    if (on_net() && !g_edit.active && t >= g_status_next) {   // keep the status line live
        g_status_next = t + 500;
        char st[128];
        psp_adhoc_status(st, sizeof st);
        if (g_net_status != st) { g_net_status = st; g_dirty = true; }
        const std::string us = psp_upnp_status();
        if (g_upnp_status != us) { g_upnp_status = us; g_dirty = true; }
        { std::string c; if (g_spec_dlg == 0 && !g_dlg_open && psp_spectate_cfg::take_recovery_notice(&c)) { g_spec_notice = c; g_spec_dlg = 3; g_dirty = true; } }   // (only while the Network page is up, i.e. the menu is open)
        const std::string ds = psp_discord::status();
        if (g_discord_status != ds) { g_discord_status = ds; g_dirty = true; }
    }
    if (page_id() == PAGE_SYSTEM && !g_edit.active && t >= g_status_next) {   // a login finishes on its own thread: the rows and the status follow
        g_status_next = t + 500;
        static std::string shown; static bool shown_in = false;
        const std::string st = psp_ach::status();
        const bool in = psp_ach::logged_in();
        if (in != shown_in) { shown_in = in; build_rows(); g_dirty = true; }
        if (st != shown) { shown = st; g_dirty = true; }
    }
    if (page_id() == PAGE_GPU && !g_edit.active) {   // the list / download run on a worker thread
        if (!g_gpu_list_asked && psp_gpu::has_feed()) { g_gpu_list_asked = true; psp_gpu::refresh(); }   // load the live list the first time the page is seen
        const psp_gpu::Status st = psp_gpu::status();
        if (st.revision != g_gpu_rev) {
            g_gpu_rev = st.revision;
            if (!st.installed_id.empty() && !g_cmp_dl.on) gpu_choose(st.installed_id);   // a driver that was just installed is the one the user wants
            g_dirty = true;
        }
        if (g_cmp_dl.on && st.state != psp_gpu::Status::Busy) {   // one that cannot be had is left out
            if (g_cmp_dl.at < g_cmp_dl.list.size()) psp_gpu::install(g_cmp_dl.list[g_cmp_dl.at++]);
            else { cmp_begin(); if (!g_open.load()) return; }
            g_dirty = true;
        }
    }
    if (on_mods() && !g_installers.empty()) mod_install_tick();
    if (g_tpi_picking || g_tpi_busy || g_tpi_finished) texpack_install_tick();
    if (g_ls_picking) frame_gen_dll_tick();
    if (g_gpu_picking) gpu_file_tick();
    if (on_gfx() && g_texpack.download_check) {   // the download's source check answered: the Download row appears (or stays away)
        static int shown = 0;
        const int now = g_texpack.download_check();
        if (now != shown) {
            shown = now; g_sel_page[page_id()] = g_sel; build_rows(); g_dirty = true;
            std::fprintf(stderr, "[SETTINGS] download row (%s): %s\n", g_texpack.download_name ? g_texpack.download_name : "?",
                         std::find(g_rows.begin(), g_rows.end(), ROW_TEXPACK_DOWNLOAD) != g_rows.end() ? "shown" : "hidden");
        }
    }
    if (page_id() == PAGE_SAVES && g_saves_env && !g_edit.active) {   // file window answers, cloud status, questions
        g_saves.set_sel(g_sel);              // (before tick: an answer from the file window may open another level with its own cursor)
        if (g_saves.tick(t)) saves_sync(0);
        if (g_saves.take_cloud_settings_request()) open_category(PAGE_CLOUD);
        static bool dlg_seen = false;
        const bool dlg_now = saves_dlg();
        if (dlg_now && !dlg_seen) { g_dlg_sel = 0; g_dlg_hover = -1; g_dirty = true; }
        dlg_seen = dlg_now;
    }
#ifndef __ANDROID__
    {   // the system's file window: a fullscreen game would hide it, so step aside while it is open (as for the Google sign-in)
        static bool minimized = false;
        const bool want = g_saves_env && g_saves.native_dialog_open() && win() &&
                          (SDL_GetWindowFlags(win()) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP));
        if (want && !minimized) { SDL_MinimizeWindow(win()); minimized = true; }
        else if (!(g_saves_env && g_saves.native_dialog_open()) && minimized) { minimized = false; SDL_RestoreWindow(win()); SDL_RaiseWindow(win()); }
    }
#endif
    if (page_id() == PAGE_CLOUD && !g_edit.active) {   // the sync runs on its own thread: redraw when its status changes
        const unsigned rev = psp_cloud_svc::status().revision;
        if (rev != g_cloud_rev) {
            g_cloud_rev = rev;
            const psp_cloud_svc::Config now = psp_cloud_svc::config();
            if (now.google_refresh != g_cloud.google_refresh || now.provider != g_cloud.provider) { cloud_load(); build_rows(); }   // a sign-in finished
            g_dirty = true;
        }
    }
    // The screen is animated, but only the background moves on its own: at full rate (the display's, never faster) while the player does something
    // or something slides, ~30 fps otherwise (the menu used to redraw up to ~140 times a second with nothing to show for it).
    // The picture is rendered at a lower scale when the CPU cannot keep up.
    if (g_dirty || g_test.active || g_edit.active || g_view.opening_or_closing() || g_closing) g_ui_active_at = t;
    {
        static int64_t hz_at = 0; static int floor_ms = 7;
        if (t - hz_at > 3000) {   // the display's refresh rate: no point redrawing faster
            hz_at = t;
            SDL_DisplayMode dm{};
            if (win() && SDL_GetWindowDisplayMode(win(), &dm) == 0 && dm.refresh_rate > 0) floor_ms = std::clamp(1000 / dm.refresh_rate - 2, 7, 14);
        }
        const bool active = t - g_ui_active_at < 900;
        const int iv = std::max(g_ui_interval, active ? floor_ms : 33);
        g_draw_at = std::max(t, g_last_present + iv);
        if (t < g_draw_at) return;
    }
    g_last_present = t;
    if ((g_dirty || t >= g_rows_next) && page_id() == PAGE_DISPLAY && g_sub < 0) {   // Window Size only shows while windowed
        const bool has_res = std::find(g_rows.begin(), g_rows.end(), ROW_RES) != g_rows.end();
        if (has_res == is_fixed_size()) build_rows();
    }
    if (g_dirty || t >= g_rows_next) {
        g_set_rows = make_set_rows();
        g_rows_next = t + 250;
        g_dirty = false;
        g_sel = std::clamp(g_sel, 0, std::max(0, int(g_set_rows.size()) - 1));
    }
    psp_sddialog::SetScene sc;
    for (int id : page_list()) sc.cats.push_back({k_page_names[id], page_icon(id)});
    sc.cat = g_page;
    sc.crumbs.push_back(k_page_names[page_list()[size_t(g_page)]]);
    if (g_sub >= 0) sc.crumbs.push_back(page_title(g_sub));
    sc.in_sub = g_sub >= 0;
    if (page_id() == PAGE_SAVES && g_saves_env) {
        for (const std::string& c : g_saves.crumbs()) sc.crumbs.push_back(c);
        sc.in_sub = g_saves.in_sub();
    }
    sc.focus_tabs = g_focus_tabs && g_sub < 0;
    sc.dlg.active = g_dlg_open && !(g_dlg_kind == 2 && g_edit.active);
    if (g_dlg_open && !(g_dlg_kind == 2 && g_edit.active)) {
        sc.dlg.title = g_dlg_kind == 3 ? std::string(g_cap.pad ? "Press a button for " : "Press a key for ") + (g_cap.action >= 0 ? padmap::kActions[g_cap.action].label : "") : g_dlg_kind == 2 ? "The game closed unexpectedly" : g_dlg_kind == 5 ? "Sync your saves with the cloud?" : g_dlg_kind == 6 ? g_conflict_cmp.title : g_dlg_kind == 4 ? "Reset to default settings" : g_dlg_kind == 7 ? "Delete my shared matches" : g_dlg_kind == 8 ? (size_t(g_cheat_armed) < g_cheats.size() ? g_cheats[size_t(g_cheat_armed)].label : "Cheat") : g_dlg_kind == 9 ? "Quit the game" : g_dlg_kind == 1 ? "Reset all Debug settings" : "Restart required";
        sc.dlg.text = g_dlg_kind == 3 ? (g_cap.pad ? "Press the button or trigger to use, or two together for a pair.\nOther controllers are ignored.\n" : "Press the key to use.\n") +
                                           std::string("Nothing pressed in ") + std::to_string(std::max<int64_t>(0, (k_cap_ms - (now_ms() - g_cap.t0) + 999) / 1000)) + " s: nothing changes. Esc" + (g_cap.pad ? ", Guide" : ", a controller's back button") + " or Cancel stops now."
                    : g_dlg_kind == 5 || g_dlg_kind == 6 ? cloud_prompt_text()
                    : g_dlg_kind == 2 ? crash_text() : g_dlg_kind == 4 ? "Put every setting back to its default?\nSaves, mods and texture packs are not touched."
                    : g_dlg_kind == 7 ? "Delete every match you shared from the spectator site?\nThis cannot be undone."
                    : g_dlg_kind == 8 ? "Apply this cheat to the loaded save?\nThe saves are backed up first; the change is written at the next in-game save."
                    : g_dlg_kind == 9 ? "Close the game?\nAnything not saved in the game is lost."
                    : g_dlg_kind == 1 ? "Set every setting on the Debug page back to its default?\nThe Tag Team switches and the developer options too."
                    : restart_supported() ? "Some of the changes only apply the next time the game starts.\nRestart now? Anything not saved in the game is lost."
                                          : "Some of the changes only apply the next time the game starts.\nStart the game again to use them.";
        if (g_dlg_kind == 10) { sc.dlg.title = "Benchmark results"; sc.dlg.text = bench_text(); }
        if (g_dlg_kind == 11) { sc.dlg.title = "Send the results to the developers?"; sc.dlg.text = "They help to choose better default settings.\nSent: the results, this device's model, processor, graphics chip and driver, and the game's version and mods.\nNo name, no logs, no saves."; }
        if (g_dlg_kind == 12) { sc.dlg.title = "Benchmark finished"; sc.dlg.text = "Close the game and open it again to play."; }
        if (g_dlg_kind == 13) { sc.dlg.title = "Benchmark"; sc.dlg.text = restart_supported() ? "The game starts again in a test battle of about a minute, then shows the results.\nAnything not saved in the game is lost."
                : "The test battle runs the next time the game starts, about a minute, then shows the results.\nClose the game now and open it again.\nAnything not saved in the game is lost."; }
        if (g_dlg_kind == 14) {
            const size_t have = psp_gpu::installed().size() + 1, more = cmp_missing().size();
            sc.dlg.title = "Compare drivers";
            sc.dlg.text = "Each driver plays the same test battle, about two minutes each. The game starts again for every one.\nIf it closes, open it again: it goes on with the next driver.\n"
                + std::to_string(have) + (have == 1 ? " driver is here" : " drivers are here") + " (with the phone's own)" + (more ? ", " + std::to_string(more) + " more can be downloaded." : ".") + "\nAnything not saved in the game is lost.";
        }
        if (g_dlg_kind == 15) { sc.dlg.title = "Driver comparison"; sc.dlg.text = cmp_text(); }
        sc.dlg.buttons = dialog_buttons();
        sc.dlg.sel = g_dlg_sel; sc.dlg.hover = g_dlg_hover;
    } else if (signin_qr_dlg(&sc.dlg)) {
        sc.dlg.sel = 0; sc.dlg.hover = g_dlg_hover;
    } else if (spec_dlg(&sc.dlg)) {
        sc.dlg.sel = std::clamp(g_dlg_sel, 0, int(sc.dlg.buttons.size()) - 1); sc.dlg.hover = g_dlg_hover;
    } else if (psp_saves::Dialog d; saves_dlg(&d)) {
        sc.dlg.active = true;
        sc.dlg.title = d.title;
        sc.dlg.text = d.text;
        sc.dlg.buttons = d.buttons;
        sc.dlg.sel = std::clamp(g_dlg_sel, 0, std::max(0, int(d.buttons.size()) - 1));
        sc.dlg.hover = g_dlg_hover;
    }
    sc.rows = g_set_rows;
    if (g_crash_stage >= 0 && g_dlg_kind == 2) { sc.rows.clear(); sc.cats.clear(); sc.crumbs.clear(); sc.crumbs.push_back("Bug report"); }
    if (g_dlg_open && (g_dlg_kind == 5 || g_dlg_kind == 6)) { sc.rows.clear(); sc.cats.clear(); sc.crumbs.clear(); sc.crumbs.push_back(g_dlg_kind == 5 ? "Cloud sync" : "Save conflict"); }   // the crash question stands alone
    sc.sel = g_sel;
    std::shared_ptr<const PspModPicture> view_pic;
    if (const PspModPick* p = page_id() == PAGE_PICKS && g_picks.view ? pick_shown() : nullptr) {
        static std::string id; static int64_t since = 0;
        if (id != p->id) { id = p->id; since = t; }
        sc.view = true;
        sc.view_note = t - since > 1500 ? "No picture" : "";
        const psp_sddialog::SetGeom& g = g_view.geom();
        if (g.view_w > 0 && (view_pic = g_picks.view(id, double(t - since) / 1000.0, g.view_w, g.view_h))) {
            sc.view_px = std::shared_ptr<const std::vector<uint8_t>>(view_pic, &view_pic->rgba); sc.view_w = view_pic->w; sc.view_h = view_pic->h;
        }
    }
    sc.hover_row = g_hover_row; sc.hover_cat = g_hover_cat; sc.hover_part = g_hover_part; sc.hover_back = g_hover_back;
    sc.press_row = g_press_row;
    sc.device = g_device;
    sc.confirm_cross = g_confirm_cross;
    sc.btn = psp_sd_buttons(psp_input_menu_prompts());
    const std::string confirm_word = g_device == 1 ? "Enter" : (g_confirm_cross ? sc.btn.cross : sc.btn.circle).word;
    for (psp_sddialog::SetRow& r : sc.rows) { name_confirm(r.help, confirm_word); name_confirm(r.value, confirm_word); }
    if (g_edit.active) {
        sc.kb.active = true;
        sc.kb.title = edit_label();
        sc.kb.text = g_edit.buf;
        sc.kb.secret = g_edit.field == 6 || g_edit.field == 16;
        sc.kb.shift = g_edit.shift; sc.kb.symbols = g_edit.symbols;
        sc.kb.row = g_edit.row; sc.kb.col = g_edit.col;
    }
    if (g_test.active) {
        psp_sddialog::SetTest& tt = sc.test;
        tt.active = true;
        tt.player = g_test.player;
        tt.view = g_test.view;
        for (int i = 0; i < psp_input_sample_players(); ++i) tt.players.push_back("Player " + std::to_string(i + 1));
        tt.buttons = g_test.sample.buttons;
        tt.lx = g_test.sample.lx; tt.ly = g_test.sample.ly;
        tt.present = g_test.sample.present;
        tt.device = g_test.sample.name;
        {   const PspInputSample& sm = g_test.sample;
            tt.pad = sm.pad; tt.rx = sm.rx; tt.ry = sm.ry; tt.lrx = sm.lraw_x; tt.lry = sm.lraw_y; tt.lt = sm.lt; tt.rt = sm.rt;
            tt.pad_buttons = sm.pad_buttons; tt.l2_map = sm.pad_l2_map; tt.r2_map = sm.pad_r2_map; tt.rs_map = sm.pad_rstick_map; tt.pad_map = sm.pad_map; }
        const int64_t tn = now_ms();
        tt.exit_frac = g_test.exit_t0 ? float(tn - g_test.exit_t0) / 2000.f : 0.f;
        tt.next_frac = g_test.next_t0 && !g_test.next_done ? float(tn - g_test.next_t0) / 1000.f : 0.f;
        tt.view_frac = g_test.view_t0 && !g_test.view_done ? float(tn - g_test.view_t0) / 1000.f : 0.f;
        tt.keyboard = true;
    }
    const int scale = std::max(1, std::min(psp_sddialog::output_scale(), g_ui_cap));
    const int dh = ge_draw_tall_rows();   // a tall window: the screen is as tall as the picture (480 x dh design units)
    const bool fresh = !g_canvas || g_canvas->scale != scale || g_canvas->dh != dh;
    if (fresh) { g_canvas = std::make_shared<psp_sddialog::Canvas>(scale, dh); g_canvas_dh = dh; g_redraw = true; }
    if (!g_redraw && g_view.can_wait(sc, double(t))) return;   // the picture on the screen stays (for a moment at least)
    g_redraw = false;
    const auto r0 = Clock::now();
    psp_sddialog::menu_overlay_draw([&] { g_view.render(*g_canvas, sc, double(t)); });
    {   // the HDR page: the test picture (psp_post.cpp) in the free space below its rows
        const psp_sddialog::SetGeom& g = g_view.geom();
        const float top = g.rows.empty() ? 0.f : g.rows.back().r.y + g.rows.back().r.h + 5.f, bot = g.list.y + g.list.h - 5.f;
        float a, b, c, d;
        ge_draw_overlay_rect(&a, &b, &c, &d);
        const float sx = (c - a) / float(psp_sddialog::SCREEN_W), sy = (d - b) / float(dh);
        if (page_id() == PAGE_HDR && psp_hdr_encoding() && !g_closing && !sc.dlg.active && !g_view.opening_or_closing() && g_view.page_p_ >= 1.f && top > 5.f && bot - top >= 24.f)
            psp_hdr_set_test(a + (g.list.x + 8.f) * sx, b + top * sy, a + (g.list.x + g.list.w - 8.f) * sx, b + std::min(bot, top + 60.f) * sy);
        else psp_hdr_set_test(0, 0, 0, 0);
    }
    const auto r1 = Clock::now();
    psp_sddialog::menu_overlay_publish(g_canvas, g_view.translucent());
    const double pub_ms = std::chrono::duration<double, std::milli>(Clock::now() - r1).count();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - r0).count();
    if (!fresh) g_ui_ms = g_ui_ms * 0.6 + ms * 0.4;   // (the first picture of a size makes the artwork and letters that are kept: it says nothing about the next ones)
    // Sharpness first: a slow CPU redraws less often (down to ~15 fps) at the full canvas scale; the interval follows the
    // draw time directly. Only a hopeless draw time lowers the scale, and never below 2.
    g_ui_interval = g_ui_ms > 12.0 ? std::min(66, int(g_ui_ms * 1.15) + 1) : 7;   // 7 ms between redraws at best: the picture follows the display
    if (g_ui_ms > 60.0 && g_ui_cap > 2) { --g_ui_cap; g_ui_ms = 30.0; }
    else if (g_ui_ms < 20.0 && g_ui_cap < psp_sddialog::MAX_SCALE && ++g_ui_up > 300) { ++g_ui_cap; g_ui_up = 0; }
    static int s_log_iv = 0, s_log_scale = 0;
    if (std::abs(g_ui_interval - s_log_iv) >= 10 || scale != s_log_scale) {
        s_log_iv = g_ui_interval; s_log_scale = scale;
        std::fprintf(stderr, "[SETTINGS] ui canvas scale %d (output %d, cap %d), redraw every %d ms, draw %.1f ms\n", scale, psp_sddialog::output_scale(), g_ui_cap, g_ui_interval, g_ui_ms);
    }
    const auto r2 = Clock::now();
    ge_draw_present_overlay_now();
    if (ENV_HOT("PSPRECOMP_SETTINGS_PROFILE")) {
        static double a_r = 0, a_p = 0, a_v = 0; static int n = 0;
        a_r += ms; a_p += pub_ms; a_v += std::chrono::duration<double, std::milli>(Clock::now() - r2).count();
        if (++n == 120) { std::fprintf(stderr, "[SETTINGS] per frame: draw %.1f ms, publish %.1f ms, present %.1f ms (interval %d)\n", a_r / n, a_p / n, a_v / n, g_ui_interval); a_r = a_p = a_v = 0; n = 0; }
    }
    if (g_closing && g_view.closed()) finish_close();
}

bool psp_settings_block_input(uint32_t raw_buttons) {
    if (g_open.load()) return true;
    if (g_wait_release) {
        if (raw_buttons == 0) g_wait_release = false;
        else return true;
    }
    return false;
}

void psp_settings_set_in_game(bool in_game, int split_views) { g_split_planned.store(split_views); g_in_game.store(in_game); }

static std::atomic<void (*)(uint8_t*, recomp_context*)> g_pause_tick{nullptr};
void psp_settings_set_pause_tick(void (*fn)(uint8_t*, recomp_context*)) { g_pause_tick.store(fn); }

void psp_settings_guest_wait(uint8_t* rdram, recomp_context* ctx) {
    if (!g_open.load(std::memory_order_relaxed)) {
        if (g_pending_rs.load(std::memory_order_relaxed) == 0) return;
        // a render scale switch (menus <-> battle) is waiting: stand still at the vblank until the main thread has resized the targets
        g_parked.fetch_add(1);
        for (int i = 0; i < 400 && g_pending_rs.load() != 0 && !g_open.load() && !g_should_exit.load(); i++) psp_sleep_for(std::chrono::milliseconds(5));
        g_parked.fetch_sub(1);
        return;
    }
    g_parked.fetch_add(1);
    for (int i = 1; g_open.load() && !g_should_exit.load(); i++) {
        psp_sleep_for(std::chrono::milliseconds(8));
        if (i % 2 == 0) if (auto* fn = g_pause_tick.load()) fn(rdram, ctx);
    }
    g_parked.fetch_sub(1);
}

std::string psp_settings_saved_value(const char* key) { auto it = g_saved.find(key); return it == g_saved.end() ? std::string() : it->second; }
void psp_settings_save_value(const char* key, const std::string& value) { save(key, value); }

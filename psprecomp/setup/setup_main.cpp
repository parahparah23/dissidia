// psprecomp_setup: the installer / launcher wizard.
//
// A small SDL2 program (Linux and Windows) that drives the install of a release on the player's machine: pick the game file,
// pick a folder, then run the steps in install.cpp (extract the disc, translate the game, compile it with the bundled
// toolchain) while showing progress, and finally start the game. The pages (App::*_page) are drawn by ui_view.cpp / ui_gfx.cpp in the
// Android setup app's look and are used with the mouse, the keyboard or a game controller. See docs/installer.md.
//
//   psprecomp_setup                          the wizard
//   psprecomp_setup --play [DIR]             start the installed game (the remembered install, or DIR) and exit
//   psprecomp_setup --launch                 the shortcut mode: check for an update (unless turned off), then start the game; a window
//                                            only matters when an update is found (or something fails)
//   psprecomp_setup --headless --iso FILE --dir DIR   the install steps without a window (prints the output; for scripts/tests)
//   psprecomp_setup --headless ... --saves SAVEDATA   also import the saves of a SAVEDATA folder
//   psprecomp_setup --headless ... --extra KEY=VALUE  turn on an extra / give its disc (repeatable; e.g. d1_moves=1 d1_iso=FILE)
//   psprecomp_setup --headless ... --dlc GAMEFOLDER   also import Dissidia 012's DLC (PSP/GAME/<id>: the .edat files) as a mod
//   psprecomp_setup --import-dlc GAMEFOLDER --dir DIR  copy the DLC into an install (an install step; no window)
//   psprecomp_setup --import-saves SAVEDATA --dir DIR  copy Dissidia 012 saves into an install (an install step; no window)
//   psprecomp_setup --remove-old-releases --dir DIR  delete the release folders of earlier versions of that install (the last step of a build; no window)
//   psprecomp_setup --root DIR               use DIR as the release folder instead of this program's folder
//   psprecomp_setup --report "TEXT" [--dir DIR] [--report-step "WHAT FAILED"]   send a "Report an issue" without a window (tests; PSPRECOMP_REPORT_URL picks the service)
//   psprecomp_setup --screenshots OUTDIR [--shot-size WxH]... [--shot-only TEXT]   write PNG images of every page and state (look checks; no
//                                            window) and exit; 1 when a text did not fit. Several sizes: one folder each. TEXT: part of the names.
#define SDL_MAIN_HANDLED   // keep the plain main() on Windows (see SDL_SetMainReady below)
#include <SDL.h>
#ifdef _WIN32
#include <SDL_syswm.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <functional>
#include <future>
#include <map>
#include <vector>
#include <thread>

#include "../runtime/src/hle/psp_savemgr.h"
#include "../runtime/include/psp_report.h"
#include "../games/dissidia/runtime/dlc_import.h"
#include "install.h"
#include "extras.h"
#include "psp_tex_pack.h"   // psp_astc_selftest (--astc-check)
#include "../runtime/include/psp_app_icon_installer.h"   // the wizard has its own icon, not the game's
#include "proc.h"
#include "payload.h"
#include "ui_view.h"
#include "third_party/miniz.h"
#include "third_party/portable-file-dialogs.h"

namespace fs = std::filesystem;

namespace {

int64_t now_ms() { return (int64_t)SDL_GetTicks64(); }

// ----------------------------------------------------------------------------------------------------- file browser
struct Entry {
    std::string name, path, info;
    bool dir = false, up = false, use_here = false, type_path = false;
};

// A failure text ("<what>\n\nWhy: ...\n\nWhat to do: ...") as (label, body) rows; a plain text is one row.
std::vector<std::pair<std::string, std::string>> paragraphs(const std::string& t) {
    std::vector<std::pair<std::string, std::string>> v;
    size_t a = 0;
    while (a <= t.size()) {
        size_t b = t.find("\n\n", a);
        std::string p = t.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (!p.empty()) {
            if (p.compare(0, 5, "Why: ") == 0) v.push_back({"Why", p.substr(5)});
            else if (p.compare(0, 12, "What to do: ") == 0) v.push_back({"What to do", p.substr(12)});
            else if (p.compare(0, 11, "Your game: ") == 0) v.push_back({"Your game", p.substr(11)});
            else v.push_back({v.empty() ? "What happened" : "More", p});
        }
        if (b == std::string::npos) break;
        a = b + 2;
    }
    if (v.empty()) v.push_back({"What happened", t});
    return v;
}

std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string human_size(uintmax_t n) {
    char b[32];
    if (n >= (1u << 30)) std::snprintf(b, sizeof b, "%.1f GB", n / double(1u << 30));
    else if (n >= (1u << 20)) std::snprintf(b, sizeof b, "%.0f MB", n / double(1u << 20));
    else std::snprintf(b, sizeof b, "%ju KB", n >> 10);
    return b;
}

struct Browser {
    bool want_dir = false;
    std::vector<std::string> exts = {".iso", ".cso"};   // the file endings listed (an extra's file: its ExtraDisc::patterns)
    fs::path cur;
    std::vector<Entry> list;

    void open(const fs::path& start, bool dirs_only) {
        want_dir = dirs_only;
        std::error_code ec;
        fs::path p = start;
        while (!p.empty() && !fs::is_directory(p, ec)) {
            fs::path parent = p.parent_path();
            if (parent == p) break;
            p = parent;
        }
        cur = p.empty() ? fs::path(setup::home_dir()) : p;
        refresh();
    }

    void refresh() {
        list.clear();
        std::error_code ec;
        if (want_dir) {
            Entry u; u.use_here = true; u.name = "Use this folder"; u.path = cur.string();
            list.push_back(u);
            Entry t; t.type_path = true; t.name = "Type a folder path...";
            list.push_back(t);
        }
        fs::path parent = cur.parent_path();
        if (!cur.empty() && parent != cur) { Entry u; u.up = true; u.dir = true; u.name = "Up one folder"; u.path = parent.string(); list.push_back(u); }
#ifdef _WIN32
        else {   // at a drive root: offer the other drives
            for (char d = 'A'; d <= 'Z'; d++) {
                std::string root = std::string(1, d) + ":\\";
                if (fs::exists(root, ec)) { Entry e; e.dir = true; e.name = root; e.path = root; list.push_back(e); }
            }
        }
#endif
        std::vector<Entry> dirs, files;
        for (fs::directory_iterator it(cur, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::string name = it->path().filename().string();
            if (name.empty() || name[0] == '.') continue;
            std::error_code e2;
            if (it->is_directory(e2)) {
                Entry e; e.dir = true; e.name = name + "/"; e.path = it->path().string();
                dirs.push_back(e);
            } else if (!want_dir && it->is_regular_file(e2)) {
                std::string ext = lower(it->path().extension().string());
                if (std::find(exts.begin(), exts.end(), ext) != exts.end()) {
                    Entry e; e.name = name; e.path = it->path().string();
                    e.info = human_size(it->file_size(e2));
                    files.push_back(e);
                }
            }
        }
        auto byname = [](const Entry& a, const Entry& b) { return lower(a.name) < lower(b.name); };
        std::sort(dirs.begin(), dirs.end(), byname);
        std::sort(files.begin(), files.end(), byname);
        list.insert(list.end(), files.begin(), files.end());
        list.insert(list.end(), dirs.begin(), dirs.end());
    }
};

// -------------------------------------------------------------------------------------------------------------- app
constexpr bool kShowAndroid = false;   // the Android version's options are hidden on PC for now; true brings them back

enum class Screen { Welcome, PickInfo, PickIso, PickUndub, Waiting, InstallDir, BrowseDir, TypePath, Options, Build, Log, Done, Failed, Checking, Working, UpdateAvail, Message, Report, ReportText, UninstallConfirm, DiscNeeded, Fighters };
// What a file/folder pick is for.
enum class Pick { Iso, Disc, Dir };   // Disc: the second disc image of an extra (pick_extra; setup/extras.cpp)

struct App {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    ui::View v;
    ui::Page cur;             // the page on screen (refresh() builds it from the state below)
    int sel = 0;              // the focused card
    bool quit = false, dirty = true;
    bool moved = true, going_back = false;       // the page changed since the last refresh
    std::string want_focus;                      // the title of the card to focus on the next page
    std::map<std::string, std::string> last_focus;   // page key -> the card that had the focus there
    int64_t guard_until = 0;  // a page that came by itself (the build ended): a press meant for the page before is ignored until then
    bool reduced = false;     // reduced motion (kept in ui.ini)
    std::string ui_file, version_text, try_file;   // try_file: see make_renderer
    int frames = 0;

    setup::Layout layout;
    setup::State state;
    std::string state_file;
    std::string layout_problem;

    Screen screen = Screen::Welcome;
    Browser br;
    ui::TextField field;
    std::string iso, workdir;
    setup::Options opt = [] { setup::Options o; o.steam = true; return o; }();   // Add to Steam starts switched on
    std::vector<psp_savemgr::Source> save_sources;   // PPSSPP / memory sticks that hold Dissidia 012 saves (found when Options opens)
    bool save_sources_scanned = false;
    std::map<std::string, size_t> save_counts;
    size_t save_count(const std::string& path) {
        auto it = save_counts.find(path);
        return it != save_counts.end() ? it->second : save_counts[path] = psp_savemgr::scan(path, true, true).size();
    }
    std::vector<dissidia_dlc::Source> dlc_sources;   // PPSSPP / memory sticks that hold Dissidia 012's DLC (found with the saves)
    std::string kind = "install";   // the running (or last) plan: install, rebuild, update, extras, steam, disc, android
    bool installing() const { return kind == "install"; }
    bool had_android = false;       // install.ini's choice, kept in the file while the option is hidden (kShowAndroid)
    void save_state() {
        setup::State s = state;
        if (!kShowAndroid) s.options.android = had_android;
        setup::save_state(state_file, s);
    }

    // update check (game/tools/update.py check)
    setup::Proc check_proc;
    setup::Proc notes_proc;       // release_notes.py of the offered update (fetches the GitHub release notes by itself)
    std::string notes_text;       // its output: "# vX" headings, "• " items; "" = none (yet)
    setup::UpdateInfo upd;
    std::string upd_line;         // the answer upd was read from (kept for an interrupted update)
    enum { NotChecked, Newest, Found } check_state = NotChecked;
    bool checking = false, manual_check = false, launch_mode = false;
    std::string shortcut_note;
    int64_t check_start = 0;
    std::string check_result;

    // native (system) file dialogs; the built-in browser is the fallback
    std::unique_ptr<pfd::open_file> file_dlg;
    std::unique_ptr<pfd::select_folder> dir_dlg;
    // Dialogs we no longer want. Destroying a pfd dialog blocks until the user closes it (it waits for the child
    // process / thread), which froze the whole wizard on Back / "Use the simple browser instead". They wait here and
    // are destroyed once they have finished, without ever blocking the render loop.
    std::vector<std::function<bool()>> dlg_graveyard;   // each returns true once its dialog finished (and has destroyed it)
    void drop_dialogs() {
        retire(std::move(file_dlg));
        retire(std::move(dir_dlg));
    }
    template <class D> void retire(std::unique_ptr<D> d) {
        if (!d) return;
#ifndef _WIN32
        d->kill();   // SIGKILL the zenity/kdialog child; reaping it is quick
#endif
        std::shared_ptr<D> sp(std::move(d));
        sp->close_async();   // Windows: post WM_CLOSE to the dialog's windows (never blocks); the helper process was killed above elsewhere
        dlg_graveyard.push_back([sp]() mutable {
            if (!sp->ready(0)) { sp->close_async(); return false; }   // keep asking until it is gone
            sp.reset();
            return true;
        });
    }
    bool dialogs_pending() const { return file_dlg || dir_dlg || !dlg_graveyard.empty(); }
    void reap_dialogs() {
        for (size_t i = 0; i < dlg_graveyard.size();) {
            if (dlg_graveyard[i]()) dlg_graveyard.erase(dlg_graveyard.begin() + i); else ++i;
        }
    }
    Pick pick = Pick::Iso;
    std::string pick_extra;   // Pick::Disc: the key of the extra whose disc is picked
    const setup::Extra* picked_extra() const { return setup::find_extra(pick_extra); }
    Screen before_pick = Screen::Welcome;
    // Included mods with an update whose disc image could not be found (their tool printed "NEED_DISC <extra key> ..."; docs/installer.md
    // "Included mods"): the DiscNeeded page asks for disc_keys.front()'s disc, the pick re-runs that extra's install with it, then the next key.
    // disc_note: why the page opened (shown on it).
    bool disc_refresh = false, disc_skip = false;
    std::vector<std::string> disc_keys;
    std::string disc_note;
    void note_need_disc(const std::string& text) {   // collects the extra keys of every NEED_DISC line in text
        for (size_t a = text.find("NEED_DISC "); a != std::string::npos; a = text.find("NEED_DISC ", a + 1)) {
            if (a > 0 && text[a - 1] != '\n') continue;
            const size_t b = a + 10, e = text.find_first_of(" \n", b);
            const std::string k = text.substr(b, e == std::string::npos ? std::string::npos : e - b);
            if (setup::find_extra(k) && std::find(disc_keys.begin(), disc_keys.end(), k) == disc_keys.end()) disc_keys.push_back(k);
        }
    }

    std::string step_note;      // what the optional steps (Steam, extras) reported, shown at the end
    bool step_failed = false;   // one of them failed
    bool extras_mode = false;   // the Options page opened from "Change extras" on an installed game: only the extras, applied without a rebuild

    // ---- the Dissidia NT fighters and how long they take here (nt_mod.py estimate; docs/installer.md) ----
    struct Fighter { std::string id, name; int seconds = 0; bool on = true; };   // seconds: 0 = it is there already
    std::vector<Fighter> fighters;
    setup::Proc est_proc;
    std::string est_for;        // what the running / last estimate was asked for (folder, graphics card, fighters)
    int est_jobs = 1, est_setup = 0;
    bool est_gpu = false;

    std::string est_key(const std::string& dir) const { return dir + (opt.on("nt_animations_only") ? "|animations" : "") + (opt.on("nt_gpu") ? "|gpu|" : "|cpu|") + opt.get("nt_fighters"); }
    void ask_estimate() {   // when the Options page shows the NT row turned on, and again when the folder, the card switch or the fighters changed
        const std::string dir = extras_mode ? cur_workdir() : workdir, want = est_key(dir);
        if (est_for == want || est_proc.busy() || !opt.on("nt_models")) return;
        est_for = want;
        std::vector<std::string> argv = {layout.python, (fs::path(layout.game_dir) / "tools/nt_mod.py").string(), "estimate", "--work", dir, "--only", opt.get("nt_fighters")};
        if (opt.on("nt_animations_only")) argv.push_back("--animations");
        if (!opt.on("nt_gpu")) argv.push_back("--no-gpu");
        fighters.clear();
        est_proc.start(argv, {{"PYTHONUNBUFFERED", "1"}}, "");
    }
    void pump_estimate() {
        std::string line;
        while (est_proc.read_line(line)) {
            int gpu = 0, at = 0;
            char id[64];
            Fighter f;
            if (std::sscanf(line.c_str(), "ESTIMATE jobs=%d setup=%d gpu=%d", &est_jobs, &est_setup, &gpu) == 3) est_gpu = gpu != 0;
            else if (std::sscanf(line.c_str(), "FIGHTER %63s %d %n", id, &f.seconds, &at) == 2 && at > 0) {
                f.id = id; f.name = line.substr((size_t)at);
                const std::string v = opt.get("nt_fighters");
                f.on = v == "all" || ("," + v + ",").find("," + f.id + ",") != std::string::npos;
                fighters.push_back(f);
            }
            dirty = true;
        }
    }
    int fighters_on() const { return (int)std::count_if(fighters.begin(), fighters.end(), [](const Fighter& f) { return f.on; }); }
    // "about 12 minutes" ("": nothing to build): the fighters that are on and not there yet, est_jobs of them at a time
    std::string fighters_time() const {
        int sum = 0, longest = 0;
        for (auto& f : fighters) if (f.on) { sum += f.seconds; longest = std::max(longest, f.seconds); }
        if (!sum) return "";
        const int m = (est_setup + std::max(longest, sum / std::max(est_jobs, 1)) + 59) / 60;
        if (m < 90) return m < 2 ? "about a minute" : "about " + std::to_string(m) + " minutes";
        char h[32];
        std::snprintf(h, sizeof h, "about %.1f hours", m / 60.0);
        return h;
    }
    void keep_fighters() {   // the page's ticks into the options
        std::string v;
        for (auto& f : fighters) if (f.on) v += (v.empty() ? "" : ",") + f.id;
        opt.set("nt_fighters", fighters_on() == (int)fighters.size() ? "all" : v);
        if (v.empty()) {   // none: the extra is off, and turned on again it means all
            opt.set("nt_fighters", "all"); opt.set("nt_models", "0");
            for (auto& f : fighters) f.on = true;
        }
    }

    // "Report an issue" (psp_report.cpp, the game's code)
    std::string rep_text;                 // what the player typed
    Screen rep_back = Screen::Welcome;    // where Back goes
    bool rep_sent = false;                // a report went out (rep_status says how it ended)
    bool rep_working = false;
    std::string rep_value, rep_url;       // "Issue #N opened" and its address
    std::string rep_failed_step;          // the step that failed (Failed page), put into the report
    std::string rep_status;               // last status line
    std::string marker_path;              // exists while an install runs (found at the next start = the last run did not end), with what it needs to go on

    // build
    setup::Proc proc;
    std::vector<setup::Step> plan;
    setup::Progress prog;
    std::vector<int64_t> step_ms;         // how long the finished steps took
    int64_t step_start = 0;
    ui::LogBuf logbuf;
    bool building = false;
    std::string fail_msg, fail_kind, fail_title;
    bool failed_play = false;             // the game did not start (Try again starts it again)
    setup::GameVersion old_game;          // ask_build: the game that is there and this release
    bool keep_old_game = false;           // "play it as it is" was chosen: not asked again in this run

    bool installed() const { return setup::game_installed(state.workdir); }

    void go(Screen s, const std::string& focus = "") {
        if (s == Screen::TypePath || s == Screen::ReportText) SDL_StartTextInput(); else SDL_StopTextInput();
        screen = s;
        want_focus = focus;
        moved = dirty = true;
        going_back = false;
    }
    void back(Screen s) { go(s); going_back = true; }   // to a page the player came from: its focus is where it was
    void surprise() { guard_until = now_ms() + 400; }

    static bool native_ok() { return pfd::settings::available(); }
    static std::string clock_text(int64_t ms) {
        char b[24];
        std::snprintf(b, sizeof b, "%d:%02d", (int)(ms / 60000), (int)(ms / 1000 % 60));
        return b;
    }

    // ---- something short that must not freeze the window ----
    std::string work_eyebrow, work_title, work_body;
    std::future<void> work;
    std::function<void()> work_done;
    void run_work(const char* eyebrow, const char* title, const char* body, std::function<void()> fn, std::function<void()> done) {
        work_eyebrow = eyebrow; work_title = title; work_body = body;
        work_done = std::move(done);
        work = std::async(std::launch::async, std::move(fn));
        go(Screen::Working);
    }
    void pump_work() {
        if (!work.valid() || work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        work.get();
        surprise();
        auto done = std::move(work_done);
        done();
    }

    // ---- Report an issue ----
    static std::string release_version(const std::string& root) {
        std::ifstream f(fs::path(root) / "release.json");
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        size_t at = s.find("\"version\"");
        if (at == std::string::npos) return "dev";
        at = s.find('"', s.find(':', at) + 1);
        const size_t e = at == std::string::npos ? at : s.find('"', at + 1);
        return e == std::string::npos ? "dev" : s.substr(at + 1, e - at - 1);
    }
    // Names the files of this install for the report (the same list the preview shows).
    void report_configure() {
        psp_report::Product pr;
        pr.name = "installer";
        pr.version = release_version(layout.root);
        const std::string wd = cur_workdir();
        const std::string logp = !log_path.empty() ? log_path : (fs::path(wd) / "setup.log").string();
        pr.files.push_back({"setup.log", logp, 8u << 20});
        if (!wd.empty()) {
            for (const char* n : {"last_run.log", "prev_run.log", "run.log"}) pr.files.push_back({n, (fs::path(wd) / n).string(), 8u << 20});
            std::error_code ec;
            for (auto it = fs::directory_iterator(wd, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
                const std::string n = it->path().filename().string(), l = lower(n);
                if (l.rfind("crash", 0) == 0 || l.rfind("hs_err", 0) == 0) pr.files.push_back({n, it->path().string(), 1u << 20});
            }
        }
        pr.save_dir = (fs::path(marker_path).parent_path() / "reports").string();
        pr.space_dir = wd.empty() ? setup::home_dir() : wd;
        std::error_code ec;
        if (!fs::exists(pr.space_dir, ec)) pr.space_dir = setup::home_dir();
        pr.facts.push_back({"installer_screen", cur.key});
#ifdef _WIN32
        pr.facts.push_back({"installer_platform", "windows"});
#elif defined(__APPLE__)
        pr.facts.push_back({"installer_platform", "macos"});
#else
        pr.facts.push_back({"installer_platform", "linux"});
#endif
        pr.facts.push_back({"extras", opt.get("hd_textures").empty() ? "" : "hd_textures=" + opt.get("hd_textures")});
        psp_report::set_product(pr);
    }
    std::string report_files_help() {
        report_configure();
        std::string s = "Your description, the installer's version, OS, CPU, memory, free space, which step failed";
        for (const auto& f : psp_report::preview(false)) {
            if (f.name == "report.json") continue;
            s += ", " + f.name;
        }
        return s + ". Your user name and home folder are replaced by ~. Never sent: your disc image, cloud.ini, saves.";
    }
    void begin_report(Screen from) {
        rep_back = from;
        rep_sent = rep_working = false;
        rep_status.clear();
        rep_url.clear();
        go(Screen::Report);
    }
    void send_report() {
        if (rep_working) return;
        if (rep_text.empty() && rep_failed_step.empty()) { edit_text(Screen::ReportText, rep_text, "The build stops at 40 percent..."); return; }
        report_configure();
        psp_report::Params p;
        p.description = rep_text;
        if (!rep_failed_step.empty()) p.description += (rep_text.empty() ? "" : "\n\n") + std::string("Failed: ") + rep_failed_step;
        p.title = "Installer: " + (rep_text.empty() ? rep_failed_step : ui::prefix(rep_text, 70));
        p.include_dump = false;
        if (!rep_failed_step.empty()) p.extra.push_back({"failure", rep_failed_step});
        if (!prog.stage.empty()) p.extra.push_back({"last_step", prog.stage});
        if (!prog.last_line.empty()) p.extra.push_back({"last_line", prog.last_line});
        dirty = true;
        if (!psp_report::start(p)) { rep_status = "A report is already being sent."; return; }
        rep_working = true;
        rep_sent = false;
        rep_status = "Collecting the report...";
    }
    void pump_report() {
        if (!rep_working) return;
        const psp_report::Status st = psp_report::status();
        if (st.text != rep_status && st.state == psp_report::Status::Working) { rep_status = st.text; dirty = true; }
        if (!psp_report::take_finished()) return;
        rep_working = false;
        rep_sent = true;
        rep_status = st.text;
        if (st.state == psp_report::Status::Done) {
            rep_value = st.text;
            rep_url = st.issue_url;
            std::fprintf(stderr, "[REPORT] %s %s\n", st.text.c_str(), st.issue_url.c_str());
            rep_text.clear();   // sent: the next report starts empty (a failed one keeps the text for a retry)
            const char* no = std::getenv("PSPRECOMP_REPORT_NO_OPEN");
            if (!(no && no[0] == '1')) SDL_OpenURL(st.issue_url.c_str());
        }
        log_line("report: " + rep_status + (rep_url.empty() ? "" : " " + rep_url));
        if (screen == Screen::Report) go(Screen::Report, rep_url.empty() ? "Send the report" : "Done");
    }

    // ---- the marker of a running install: what Resume needs ----
    std::string pending_file() const { return marker_path + ".ini"; }
    void marker(bool on) {
        if (marker_path.empty()) return;
        std::error_code ec;
        if (!on) { fs::remove(marker_path, ec); fs::remove(pending_file(), ec); return; }
        setup::State p;
        p.workdir = installing() ? workdir : state.workdir; p.iso = installing() ? iso : state.iso; p.version = state.version; p.options = kind == "update" || kind == "rebuild" ? state.options : opt;
        setup::save_state(pending_file(), p);
        if (FILE* f = std::fopen(marker_path.c_str(), "wb")) {
            std::fprintf(f, "install running\nkind=%s\nsteam=%d\nsaves=%s\ndlc=%s\nupdate=%s\n", kind.c_str(), opt.steam ? 1 : 0, opt.import_saves.c_str(), opt.import_dlc.c_str(), upd_line.c_str());
            std::fclose(f);
        }
    }
    // The last install never reached its end (the program was closed or crashed, power loss): offer to go on.
    void ask_interrupted() {
        std::map<std::string, std::string> m;
        {
            std::ifstream f(marker_path);
            for (std::string l; std::getline(f, l);) { const size_t e = l.find('='); if (e != std::string::npos) m[l.substr(0, e)] = l.substr(e + 1); }
        }
        const setup::State p = setup::load_state(pending_file());
        const std::string k = m["kind"], saves = m["saves"], dlc = m["dlc"], update = m["update"];   // a file cut off by a power loss has not all of them
        const bool steam = m["steam"] == "1";
        const std::string wd = p.workdir.empty() ? state.workdir : p.workdir;
        if (!wd.empty()) load_log((fs::path(wd) / "setup.log").string());
        std::function<void()> resume;
        if (k == "install" && !p.workdir.empty() && !p.iso.empty()) resume = [this, p, steam, saves, dlc] {
            iso = p.iso; workdir = p.workdir; opt = p.options;
            opt.steam = steam; opt.import_saves = saves; opt.import_dlc = dlc;
            screen = Screen::Welcome;
            start_install_or_ask();
        };
        else if (k == "rebuild" && installed()) resume = [this] { opt = state.options; start_plan(true); };
        else if (k == "update" && installed()) resume = [this, update] {
            upd_line = update; upd = setup::parse_update_line(upd_line);
            if (upd.available) { opt = state.options; start_plan(false, true); } else begin_check(true);
        };
        else if (k == "extras" && installed()) resume = [this, p, steam, saves, dlc] {
            opt = p.options; opt.steam = steam; opt.import_saves = saves; opt.import_dlc = dlc;
            extras_mode = true; workdir = state.workdir;
            start_install_or_ask();
        };
        Dialog d;
        d.key = "interrupted";
        d.title = k == "update" ? "The last update did not finish" : k == "extras" || k == "disc" ? "The last change did not finish" : "The last build did not finish";
        d.body = "It was stopped before it was done." + std::string(resume ? " Resume continues where it stopped; finished work is kept." : "");
        d.icon = ui::Icon::Refresh;
        d.back = [this] { marker(false); back(Screen::Welcome); start_checks(); };   // the marker goes with an answer: closing the window here asks again
        if (resume) d.cards.push_back(button(ui::Icon::Refresh, k == "update" ? "Resume the update" : k == "extras" ? "Resume" : "Resume the build", [this, resume] { marker(false); resume(); }, ui::Style::Primary));
        if (k == "install") d.cards.push_back(button(ui::Icon::Disc, "Start over", [this, p] { marker(false); if (!p.workdir.empty()) workdir = p.workdir; begin_pick(Pick::Iso, Screen::Welcome); }));
        d.cards.push_back(button(ui::Icon::Bug, "Report an issue", [this] { rep_failed_step = "The last run did not finish: the program was closed or crashed while it worked."; begin_report(Screen::Welcome); }));
        d.cards.push_back(button(ui::Icon::Close, "Not now", d.back));
        ask(d);
    }

    bool can_open_log() const {
        std::error_code ec;
        return !log_path.empty() && fs::is_regular_file(log_path, ec);
    }
    // Size of the disc image the game was just installed from, 0 when there is none to speak of.
    uintmax_t spare_disc_size() const {
        std::error_code ec;
        if (!installing() || iso.empty()) return 0;
        const uintmax_t n = fs::file_size(fs::u8path(iso), ec);
        return ec ? 0 : n;
    }
    // The installed game was not built from this release: ask what to do. False when there is nothing to ask.
    bool ask_build() {
        if (keep_old_game || !layout_problem.empty() || !installed()) return false;
        old_game = setup::game_version(layout, state.workdir);
        if (old_game.old) show_build_again();
        return old_game.old;
    }
    void show_build_again() {
        const std::string &have = old_game.game, want = "version " + old_game.release;
        const std::string why = have.empty() ? "The last build stopped before its end; the game that is there is the one from before." :
            have == old_game.release ? "The program files were changed after the game was built." :
            "The program files are " + want + ", but the game that is there was built from version " + have + ": an update stopped before its end, or the installer of another version was started.";
        const auto as_it_is = [this] { keep_old_game = true; play(); };
        Dialog d;
        d.key = "build again"; d.title = "Build the game again?"; d.icon = ui::Icon::Build;
        d.body = why + "\n\nBuilding compiles what changed. Your saves, settings and mods are kept. Online, all players should have the same version, or a fight can go out of sync.";
        d.back = [this, as_it_is] { if (launch_mode) as_it_is(); else back(Screen::Welcome); };
        d.cards = {button(ui::Icon::Build, "Build " + want + " now", [this] { opt = state.options; start_plan(true); }, ui::Style::Primary),
                   button(ui::Icon::Play, "Play the game as it is", as_it_is),
                   button(ui::Icon::Bug, "Report an issue", [this] { begin_report(Screen::Welcome); }),
                   button(ui::Icon::Close, "Go to the start page", [this] { back(Screen::Welcome); })};
        ask(d);
    }
    std::string cur_workdir() const { return !state.workdir.empty() ? state.workdir : workdir; }
    // Where Uninstall exports the saves: Documents, else the home folder.
    static std::string export_dir() {
        std::error_code ec;
        const std::filesystem::path d = std::filesystem::path(setup::home_dir()) / "Documents";
        return std::filesystem::is_directory(d, ec) ? d.string() : setup::home_dir();
    }
    static std::string uninstall_summary(const setup::UninstallResult& r) {
        if (!r.error.empty()) return "Nothing was removed: " + r.error + ".";
        std::string t = "Removed " + std::to_string(r.removed.size()) + (r.removed.size() == 1 ? " item." : " items.");
        if (!r.exported.empty()) t += "\n\nYour saves were copied to " + r.exported + ".";
        if (!r.kept.empty()) t += "\n\nYour saves were kept in " + r.kept + ".";
        if (!r.later.empty()) t += "\n\n" + std::to_string(r.later.size()) + " more: still in use, removed when this program closes.";
        if (!r.failed.empty()) { t += "\n\nCould not remove (delete by hand):"; for (const auto& f : r.failed) t += "\n" + f; }
        return t + "\n\nThis program closes now.";
    }

    void run_uninstall(int mode) {   // 0 keep the saves, 1 copy them out first, 2 remove them too
        setup::UninstallOptions uo;
        uo.keep_saves = mode == 0;
        if (mode == 1) uo.export_saves_to = export_dir();
        auto r = std::make_shared<setup::UninstallResult>();
        run_work("Uninstall", "Removing the game", "This takes a moment.", [this, r, uo] { *r = setup::uninstall(layout, cur_workdir(), uo); }, [this, r] {
            const bool ok = r->error.empty();
            if (ok) { state = setup::State(); workdir.clear(); check_state = NotChecked; }
            message(ok ? "The game was removed" : "Uninstall stopped", uninstall_summary(*r), Screen::Welcome, [this, ok] { if (ok) quit = true; else back(Screen::UninstallConfirm); }, !ok || !r->failed.empty());
        });
    }
    void ask_reset() {
        Dialog d;
        d.key = "reset"; d.title = "Reset game settings?"; d.icon = ui::Icon::Refresh;
        d.body = "All game options go back to default. Downloaded GPU drivers are removed too (use this if one stops the game from starting). Saves, game files and texture packs are kept.";
        d.focus = "Cancel";
        d.back = [this] { back(Screen::Welcome); };
        d.cards = {button(ui::Icon::Refresh, "Reset", [this] {
                       bool ok = true;
                       const std::string t = setup::reset_game_settings(cur_workdir(), &ok);
                       message(ok ? "Settings reset" : "Could not reset", t, Screen::Welcome, !ok);
                   }, ui::Style::Danger),
                   button(ui::Icon::Close, "Cancel", d.back)};
        ask(d);
    }
    // "Cancel the build?"; closing: the window was closed while it runs.
    void ask_cancel(bool closing) {
        if (screen == Screen::Message && dlg.key == "cancel") { if (closing) quit = true; return; }   // closed a second time
        Dialog d;
        d.key = "cancel"; d.title = closing ? "Stop and close?" : "Cancel the build?"; d.icon = ui::Icon::Warn;
        d.body = "Work done so far is kept; you can continue later.";
        const Screen from = screen == Screen::Log ? Screen::Log : Screen::Build;
        d.under = from;
        d.back = [this, from] { back(from); };
        d.cards = {button(ui::Icon::Build, "Keep building", d.back, ui::Style::Primary), button(ui::Icon::Close, closing ? "Stop and close" : "Yes, cancel", [this, closing] {
            if (closing) { quit = true; return; }
            proc.kill();
            building = false;
            fail("The installation was cancelled.", 0, true);
        }, ui::Style::Danger)};
        ask(d);
    }
    void retry() {
        if (failed_play) { failed_play = false; play(); }
        else if (plan.empty()) back(Screen::Welcome);
        else restart_plan();
    }

    // ---- actions ----
    void start_plan(bool rebuild, bool update = false, bool android_install = false, bool extras = false) {
        step_note.clear(); step_failed = false;
        if (extras) { if (kind != "steam" && kind != "disc") kind = "extras"; }   // the plan was made by the caller
        else kind = android_install ? "android" : update ? "update" : rebuild ? "rebuild" : "install";
        const setup::Options& o = (rebuild || update) ? state.options : opt;
        if (android_install) plan = setup::plan_android_install(layout, cur_workdir());
        else if (update) {
            plan = setup::plan_update(layout, state.workdir, o, upd, state.iso);
            if (!installed()) { plan.resize(1); plan[0].weight = 1; plan[0].base = 0; }   // no game yet: only the program files
        } else if (!extras) plan = rebuild ? setup::plan_rebuild(layout, state.workdir, o) : setup::plan_install(layout, iso, workdir, o);
        restart_plan();
    }
    void restart_plan() {
        const std::string dir = installing() ? workdir : state.workdir;
        log_open(dir.empty() ? fs::path(marker_path).parent_path().string() : dir);
        logbuf.clear();
        tail_lines.clear();
        rep_failed_step.clear();
        disc_keys.clear();
        failed_play = false;
        marker(true);
        prog = setup::Progress();
        prog.stage = plan[0].label;
        prog.explain = plan[0].explain;
        prog.start_ms = now_ms();
        step_ms.clear();
        building = true;
        go(Screen::Build, "Bigger log");
        start_step();
    }

    void start_step() {
        step_start = now_ms();
        const setup::Step& st = plan[(size_t)prog.step];
        if (proc.start(st.argv, st.env, "")) return;
        if (st.optional) prog.error = "Could not start: " + proc.error();   // pump_build() goes on as after an optional step that failed
        else fail("Could not start: " + proc.error());
    }

    // setup.log in the install folder: every build line plus the failure reason (the wizard has no console on Windows)
    FILE* logf = nullptr;
    std::string log_path;   // setup.log of this run (the log and failure pages open it)
    void log_open(const std::string& dir) {
        if (logf) { std::fclose(logf); logf = nullptr; }
        std::error_code ec;
        fs::create_directories(dir, ec);
        log_path = (fs::path(dir) / "setup.log").string();
        logf = std::fopen(log_path.c_str(), "ab");
        if (logf) { std::fprintf(logf, "\n===== psprecomp_setup run =====\n"); std::fflush(logf); }
    }
    std::deque<std::string> tail_lines;   // the last output lines (the failure reason looks at them)
    void show_line(const std::string& l) {   // the log panel; the file keeps every line as it is
        if (l.find("] PROGRESS ") != std::string::npos || l.rfind("PROGRESS ", 0) == 0) return;   // the numbers behind the bar
        const char* mark = "] Building CXX object ";
        const size_t a = l.find(mark);
        if (a == std::string::npos) { logbuf.push(l); return; }
        const size_t slash = l.find("/generated/");   // [13/419] Compiling battle/generated/batch_0075.cpp
        const size_t from = slash != std::string::npos && slash > 0 ? l.rfind('/', slash - 1) : l.rfind('/');
        std::string file = l.substr(from == std::string::npos || from < a ? a + std::strlen(mark) : from + 1);
        for (const std::string end : {".o", ".obj"}) if (file.size() > end.size() && file.compare(file.size() - end.size(), end.size(), end) == 0) file.resize(file.size() - end.size());
        logbuf.push(l.substr(0, a + 2) + "Compiling " + file);
    }
    void log_line(const std::string& l) {
        tail_lines.push_back(l);
        if (tail_lines.size() > 40) tail_lines.pop_front();
        show_line(l);
        if (logf) { std::fprintf(logf, "%s\n", l.c_str()); std::fflush(logf); }
    }
    void load_log(const std::string& path) {   // an earlier run's setup.log, for the log page
        std::ifstream f(path);
        if (!f) return;
        log_path = path;
        logbuf.clear();
        for (std::string l; std::getline(f, l);) show_line(l);
    }
    Screen log_back = Screen::Build;
    void open_log(Screen from) {
        log_back = from;
        go(Screen::Log);
    }
    void show_log_file() {
        if (logf) std::fflush(logf);
        std::string err;
        const Screen from = screen;
        if (!setup::open_on_desktop(log_path, true, &err)) message("Could not open the folder", err + ".\n\nThe file is " + log_path, from, true);
    }

    void fail(const std::string& msg, int code = 0, bool cancelled = false) {
        setup::FailureCtx fc;
        for (const std::string& t : tail_lines) fc.tail += t + "\n";
        const bool game_there = building && installed() && std::any_of(plan.begin(), plan.end(), [](const setup::Step& s) { return s.is_build; });
        building = false;
        if (!(cancelled && installing())) marker(false);   // a cancelled install can go on at the next start
        fc.step = prog.step >= 0 && prog.step < (int)plan.size() ? plan[(size_t)prog.step].label : "";
        fc.stage = prog.stage;
        fc.error = prog.error.empty() ? msg : prog.error;
        fc.workdir = cur_workdir();
        fc.exit_code = code;
        fc.cancelled = cancelled;
        const setup::Failure f = setup::explain_failure(fc);
        const std::deque<std::string> shown = tail_lines;   // the page shows the tool's last lines, not these two
        log_line("FAILED: " + msg);
        log_line("Reason (" + f.kind + "): " + f.why);
        tail_lines = shown;
        fail_msg = f.text();
        if (game_there) fail_msg += "\n\nYour game: It is still there and can be started: go back to the start page, then Play.";
        fail_kind = f.kind;
        fail_title = f.title();
        rep_failed_step = (prog.stage.empty() ? std::string() : prog.stage + ": ") + msg;
        if (!cancelled) surprise();
        go(Screen::Failed);
    }

    void pump_build() {
        std::string line;
        const int64_t until = now_ms() + 12;   // a flood of output must not hold up the window
        bool more = false;
        while (proc.read_line(line)) {
            std::fprintf(stderr, "%s\n", line.c_str());
            log_line(line);
            if (line.compare(0, 10, "NEED_DISC ") == 0) note_need_disc(line);
            setup::feed_line(prog, plan, line, now_ms());
            dirty = true;
            if (now_ms() > until) { more = true; break; }
        }
        if (more || !building || proc.busy()) return;
        const int code = proc.exit_code();
        const bool opt_step = prog.step < (int)plan.size() && plan[(size_t)prog.step].optional;
        if (code != 0 || !prog.error.empty()) {
            if (!opt_step) {
                fail(prog.error.empty() ? "A step failed (exit code " + std::to_string(code) + "); see setup.log in the install folder." : prog.error + ".", code);
                return;
            }
            // e.g. no Steam installed: told at the end, the install itself is fine
            const std::string lbl = plan[(size_t)prog.step].label;
            std::string why = prog.error.empty() ? prog.last_line : prog.error;
            if (why.rfind("error: ", 0) == 0) why.erase(0, 7);
            const std::string note = lbl.find("Steam") != std::string::npos ? "Not added to Steam" + (why.empty() ? std::string(".") : ": " + why) : lbl + ": not done" + (why.empty() ? std::string(".") : ": " + why);
            step_note = setup::add_note(step_note, note);
            step_failed = true;
            log_line("optional step failed: " + note);
            prog.error.clear();
        } else if (opt_step && plan[(size_t)prog.step].label.find("Steam") != std::string::npos) step_note = setup::add_note(step_note, "The game was added to your Steam library");
        prog.fraction = std::max(prog.fraction, setup::step_done_fraction(plan, prog.step));
        step_ms.push_back(now_ms() - step_start);
        dirty = true;
        if (prog.step + 1 < (int)plan.size()) {
            prog.step++;
            prog.stage = plan[(size_t)prog.step].label;
            prog.explain = plan[(size_t)prog.step].explain;
            prog.detail.clear();
            prog.last_line.clear();
            prog.sub = 0;
            prog.subs = 1;
            prog.compile_i = prog.compile_n = 0;
            start_step();
            return;
        }
        finish_plan();
    }

    void finish_plan() {
        building = false;
        marker(false);
        surprise();
        shortcut_note.clear();
        if (installing()) {
            state.workdir = workdir;
            state.iso = iso;
            state.version = "dev";
            state.options = opt;
            state.options.clear_actions();   // an added texture pack is done: the switch is off again next time
            write_settings();
        }
        const bool extras_run = kind == "extras" || kind == "steam" || kind == "disc";
        if (extras_run) { state.options = opt; state.options.clear_discs(); state.options.steam = false; opt.steam = false; }
        save_state();
        if (installing()) {
            std::string where, serr;
            if (setup::create_shortcut(workdir, layout.root, &where, &serr)) shortcut_note = "A menu entry was added";
            else shortcut_note = "No menu entry (" + serr + ")";
            setup::create_installer_shortcut(&serr);
            shortcut_note = setup::add_note(setup::add_note(shortcut_note, step_note), auto_disc_note);
        } else if (kind == "update") shortcut_note = step_note;
        if (kind == "update") {
            check_state = Newest;
            upd = setup::UpdateInfo();
            version_text = "v" + release_version(layout.root);
        }
        if (kind == "disc") {   // the mod rebuilt from the disc picked on the DiscNeeded page
            disc_refresh = extras_mode = false;
            const setup::Extra* e = disc_todo.empty() ? nullptr : setup::find_extra(disc_todo.front());
            if (!disc_todo.empty()) disc_todo.erase(disc_todo.begin());
            if (!disc_todo.empty()) { disc_keys = disc_todo; disc_note.clear(); go(Screen::DiscNeeded); return; }   // the next included mod that needs its disc
            message("Mod updated", (e ? e->title : std::string("The mod")) + " is up to date.", Screen::Welcome, [this] { if (launch_mode) play(); else back(Screen::Welcome); });
        } else if (extras_run) {
            extras_mode = false;
            message("Done", step_note.empty() ? "The extras are in place." : step_note + ".", Screen::Welcome, step_failed);
        } else if (kind == "update" && !disc_keys.empty()) {   // the app is updated, an included mod could not be: ask for its disc now
            const setup::Extra* e = setup::find_extra(disc_keys.front());
            disc_note = "The app is updated, but " + (e ? e->title : std::string("an included mod")) + " could not be updated with it.";
            go(Screen::DiscNeeded);
        } else go(Screen::Done);
    }

    void write_settings() {
        // settings.ini is the game's own file (key=value); only add the update option if the player has no entry yet.
        fs::path f = fs::path(workdir) / "settings.ini";
        std::string content;
        if (FILE* in = std::fopen(f.string().c_str(), "rb")) {
            char b[4096]; size_t n;
            while ((n = std::fread(b, 1, sizeof b, in)) > 0) content.append(b, n);
            std::fclose(in);
        }
        if (content.find("check_updates=") != std::string::npos) return;
        if (!content.empty() && content.back() != '\n') content += '\n';
        content += std::string("check_updates=") + (opt.check_updates ? "1" : "0") + "\n";
        if (FILE* out = std::fopen(f.string().c_str(), "wb")) { std::fwrite(content.data(), 1, content.size(), out); std::fclose(out); }
    }

    // ---- update check ----
    // At the start of the program: with the game installed and the check on, look for an update. --launch waits for the answer and plays;
    // the wizard shows it on the start page when it is there.
    void start_checks() {
        if (!installed() || !layout_problem.empty()) return;
        if (setup::update_check_enabled(state.workdir)) begin_check(false);
        else if (launch_mode) play();
    }
    void begin_check(bool manual) {
        if (!layout_problem.empty()) { go(Screen::Welcome); return; }
        manual_check = manual;
        if (manual || launch_mode) go(Screen::Checking);
        dirty = true;
        if (checking) return;   // already running: its answer counts for both
        check_result.clear();
        checking = true;
        check_start = now_ms();
        if (!check_proc.start(setup::update_check_argv(layout), {{"PYTHONUNBUFFERED", "1"}}, "")) {
            check_result = "ERROR " + check_proc.error();
            finish_check();
        }
    }
    void finish_check() {
        checking = false;
        dirty = true;
        const bool waiting = screen == Screen::Checking;
        upd = setup::parse_update_line(check_result);
        upd_line = check_result;
        check_state = upd.available ? Found : upd.error.empty() ? Newest : NotChecked;
        if (upd.available) {
            notes_text.clear();
            notes_proc.start(setup::release_notes_argv(layout, upd.current, upd.version), {{"PYTHONUNBUFFERED", "1"}}, "");
        }
        if (!waiting) return;   // the start page shows it
        surprise();
        if (upd.available) go(Screen::UpdateAvail);
        else if (manual_check)
            message("Updates", upd.error.empty() ? "You have the newest version." : "Could not check for updates: " + upd.error, Screen::Welcome, !upd.error.empty());
        else if (launch_mode) play();
        else back(Screen::Welcome);
    }
    void skip_check() {
        if (checking) check_proc.kill();
        checking = false;
        if (launch_mode && !manual_check) play(); else back(Screen::Welcome);
    }
    void pump_notes() {
        std::string line;
        const bool was = notes_proc.busy();
        while (notes_proc.read_line(line)) { notes_text += (notes_text.empty() ? "" : "\n") + line; dirty = true; }
        if (was != notes_proc.busy()) dirty = true;
    }
    void pump_check() {
        std::string line;
        while (check_proc.read_line(line))
            if (line.compare(0, 6, "UPDATE") == 0 || line.compare(0, 8, "NOUPDATE") == 0 || line.compare(0, 5, "ERROR") == 0) check_result = line;
        if (check_proc.busy() && now_ms() - check_start <= 15000) return;
        if (check_proc.busy()) { check_proc.kill(); check_result = "ERROR timed out"; }
        finish_check();
    }

    // Starts the game and closes this window. An older install of an included mod is brought up to date before every start
    // (docs/installer.md "Included mods"); one that needs its disc again is asked for, not skipped silently.
    void play() {
        if (ask_build()) return;
        const std::string wd = state.workdir.empty() ? workdir : state.workdir;
        auto notes = std::make_shared<std::string>();
        run_work("Dissidia 012", "Starting the game", "One moment.", [this, wd, notes, near_disc = state.iso, skip = disc_skip] { if (!skip) *notes = setup::migrate_included_mods(layout, wd, near_disc); }, [this, wd, notes] {
            if (!notes->empty()) std::fprintf(stderr, "%s", notes->c_str());
            disc_keys.clear();
            note_need_disc(*notes);
            if (!disc_keys.empty()) {
                if (logf == nullptr) log_open(wd);
                log_line(*notes);
                disc_note.clear();
                kind = "disc";
                go(Screen::DiscNeeded);
                return;
            }
            std::string err;
            if (setup::launch_game(wd, &err)) { quit = true; return; }
            plan.clear();
            prog = setup::Progress();
            fail(err);
            failed_play = true;
        });
    }

    // ---- picking files and folders: the system dialog when there is one, else (or on request) the built-in browser ----
    fs::path pick_start(Pick k) {
        std::error_code ec;
        if (k == Pick::Dir) return fs::path(workdir).parent_path();
        std::string cur = k == Pick::Disc ? (picked_extra() ? opt.get(picked_extra()->disc.key) : "") : iso;
        if (!cur.empty() && cur.compare(0, 3, "fd:") != 0) return fs::path(cur).parent_path();
        fs::path dl = fs::path(setup::home_dir()) / "Downloads";
        return fs::is_directory(dl, ec) ? dl : fs::path(setup::home_dir());
    }

    void begin_pick(Pick k, Screen from, bool explained = false) {
        pick = k;
        before_pick = from;
        if ((k == Pick::Iso || k == Pick::Disc) && !explained) { go(Screen::PickInfo); return; }   // first say what to pick and what is valid
        if (!native_ok()) { open_browser(); return; }
        const std::string start = pick_start(k).string();
#ifdef _WIN32
        pfd::last_error().clear();
#endif
        log_line(std::string("native dialog: opening the ") + (k == Pick::Dir ? "folder" : "file") + " chooser, start " + start);
        if (k == Pick::Dir) dir_dlg = std::make_unique<pfd::select_folder>("Choose the install folder", start);
        else {
            const setup::Extra* x = k == Pick::Disc ? picked_extra() : nullptr;
            std::string pat;   // e.g. "*.zip *.ZIP *.7z *.7Z": the extra's file types (a disc image by default)
            for (const std::string& ext : x ? x->disc.patterns : std::vector<std::string>{".iso", ".cso"}) pat += (pat.empty() ? "*" : " *") + ext + " *" + upper(ext);
            file_dlg = std::make_unique<pfd::open_file>(x ? "Choose: " + x->disc.page_title : std::string("Choose your Dissidia 012 disc image"), start,
                                                        std::vector<std::string>{x ? x->disc.filter_name : std::string("PSP disc images"), pat, "All files", "*"});
        }
        go(Screen::Waiting);
    }
    Screen pick_page() const { return pick == Pick::Dir ? before_pick : Screen::PickInfo; }   // where a cancelled choice returns to

    void open_browser() {
        drop_dialogs();
        br.exts = pick == Pick::Disc && picked_extra() ? picked_extra()->disc.patterns : std::vector<std::string>{".iso", ".cso"};
        br.open(pick_start(pick), pick == Pick::Dir);
        go(pick == Pick::Dir ? Screen::BrowseDir : pick == Pick::Disc ? Screen::PickUndub : Screen::PickIso);
    }
    void open_entry(const Entry& e) {
        if (e.type_path) edit_text(Screen::TypePath, br.cur.string(), "/path/to/a/folder");
        else if (e.dir) {
            const std::string came_from = e.up ? br.cur.filename().string() + "/" : "";
            br.cur = e.path;
            br.refresh();
            want_focus = came_from;
            dirty = true;
        } else picked(e.path);
    }

    // A picked folder gets its own subfolder (Dissidia012), unless it already is / holds that install.
    static std::string install_folder_in(const std::string& picked_dir) {
        std::error_code ec;
        const fs::path p = fs::u8path(picked_dir);
        const std::string leaf = p.filename().empty() ? p.parent_path().filename().u8string() : p.filename().u8string();
        if (leaf == "Dissidia012" || fs::is_directory(p / "disc0", ec) || fs::is_directory(p / "build", ec)) return picked_dir;
        return (p / "Dissidia012").u8string();
    }

    void picked(const std::string& path) {   // a chosen file (or folder when pick == Dir)
        if (pick == Pick::Dir) {
            workdir = install_folder_in(path);
            if (before_pick == Screen::Options) back(Screen::Options); else go(Screen::InstallDir);
        } else if (pick == Pick::Disc) {
            const setup::Extra* e = picked_extra();
            const std::string why = e && e->disc.check ? e->disc.check(path) : "";   // the right game, before anything is installed with it
            if (!why.empty()) {
                if (e) opt.set(e->disc.key, "");
                Dialog d;
                d.title = e && e->disc.patterns.front() == ".iso" ? "Wrong disc" : "Wrong file";
                d.key = "wrong"; d.body = why; d.icon = ui::Icon::Warn; d.under = Screen::PickInfo;
                d.back = [this] { back(before_pick); };
                d.cards = {button(ui::Icon::Folder, "Choose another file", [this] { back(Screen::PickInfo); }, ui::Style::Primary), button(ui::Icon::Back, "Back", d.back)};
                ask(d);
                return;
            }
            if (e) opt.set(e->disc.key, path);
            if (disc_refresh) { start_disc_refresh(path); return; }
            go(Screen::Options);
            start_install_or_ask();
        } else {
            iso = path;
            if (workdir.empty()) workdir = !state.workdir.empty() ? state.workdir : setup::default_install_dir();
            if (setup::undub_disc_problem(path).empty()) {   // a Dissidia 012 without the English voices (undub / Japanese)
                Dialog d;
                d.key = "undub"; d.title = "Undubbed disc"; d.icon = ui::Icon::Warn; d.under = Screen::PickInfo;
                d.body = "This game file has other voice data than the retail EU / US disc (an undub or Japanese release). The install works, "
                         "but mods that change voice data are not installed, and some things may not work.";
                d.back = [this] { back(Screen::PickInfo); };
                d.cards = {button(ui::Icon::Check, "Continue", [this] { go(Screen::InstallDir); }, ui::Style::Primary), button(ui::Icon::Folder, "Choose another file", d.back)};
                ask(d);
                return;
            }
            go(Screen::InstallDir);
        }
    }

    void poll_native() {
        reap_dialogs();
        std::string r;
        const bool dir = !file_dlg;
        if (file_dlg && file_dlg->ready(0)) {
            auto f = file_dlg->result();
            file_dlg.reset();
            if (!f.empty()) r = f[0];
        } else if (dir_dlg && dir_dlg->ready(0)) {
            r = dir_dlg->result();
            dir_dlg.reset();
        } else return;
        if (win) SDL_RaiseWindow(win);
        if (!r.empty()) { log_line("native dialog: picked " + r); picked(r); }
        else if (!dialog_failed(dir ? "folder chooser" : "file chooser")) back(pick_page());
    }

    // A native dialog that returned nothing because it could not open (not because the user cancelled): log why and
    // fall back to the built-in browser.
    bool dialog_failed(const char* what) {
#ifdef _WIN32
        std::string why = pfd::last_error();
        pfd::last_error().clear();
        if (why.empty()) return false;
        log_line(std::string("native dialog: the ") + what + " could not open: " + why + "; using the built-in one");
        open_browser();
        return true;
#else
        (void)what;
        return false;
#endif
    }

    // DiscNeeded: "Not now". The game starts with the older moves (launch), or the finished update's page comes next.
    void skip_disc() {
        const bool after_update = kind == "update";
        disc_refresh = false;
        disc_skip = true;   // not asked again in this run
        disc_keys.clear();
        if (launch_mode || !after_update) play(); else go(Screen::Done);
    }

    // The disc picked on the DiscNeeded page: that extra's own install step with it (no rebuild; the tool records the path in its
    // mod.json source_disc, so the next updates find it by themselves).
    std::vector<std::string> disc_todo;   // the keys still to do while such a step runs
    void start_disc_refresh(const std::string& path) {
        workdir = state.workdir;
        setup::Options prev = state.options;
        prev.clear_discs(); prev.import_saves.clear(); prev.import_dlc.clear(); prev.steam = false; prev.android = false;
        setup::Options o = prev;
        const setup::Extra* e = disc_keys.empty() ? nullptr : setup::find_extra(disc_keys.front());
        if (!e) { disc_refresh = false; go(Screen::Welcome); return; }
        o.set(e->key, "1");
        o.set(e->disc.key, path);
        extras_mode = true;
        plan = setup::plan_extras(layout, workdir, prev, o);
        if (plan.empty()) { disc_refresh = extras_mode = false; go(Screen::Welcome); return; }
        disc_todo = disc_keys;
        kind = "disc";
        start_plan(false, false, false, true);
    }

    void begin_steam() {   // only the Steam shortcut, for the installed game
        workdir = state.workdir;
        opt = state.options;
        plan = setup::plan_steam(layout, workdir);
        kind = "steam";
        start_plan(false, false, false, true);
    }

    void begin_extras() {
        extras_mode = true;
        workdir = state.workdir;
        opt = state.options;
        est_for.clear();   // (what is installed may have changed)
        opt.clear_discs();   // a saved path from the install is no longer valid
        go(Screen::Options, setup::extras().empty() ? "" : setup::extras()[0].title);
    }

    // Applies the extras that differ from what is installed: no rebuild.
    void start_extras() {
        const setup::Options& prev = state.options;
        setup::Options o = opt;
        if (prev.android && setup::android_build_exists(workdir)) o.android = false;   // its APK is already built
        plan = setup::plan_extras(layout, workdir, prev, o);   // removes what was turned off, adds what was turned on (setup/extras.cpp)
        if (plan.empty()) {
            state.options = opt; state.options.clear_discs();
            save_state();
            extras_mode = false;
            message("Extras", "Nothing needed to be added: the extras you chose are already in place.", Screen::Welcome);
            return;
        }
        kind = "extras";
        start_plan(false, false, false, true);
    }

    // The extras that need a second disc: use one found next to the first image the player picked (id / voices checked), else ask.
    std::vector<std::string> discs_still_needed() {
        const std::string ref = !iso.empty() ? iso : state.iso;
        auto need = setup::extras_needing_disc(layout, false, opt, extras_mode ? &state.options : nullptr);
        while (!need.empty()) {
            const setup::Extra* e = setup::find_extra(need[0]);
            const std::string f = e ? setup::find_extra_disc(e->key, ref) : "";
            if (f.empty()) break;
            opt.set(e->disc.key, f);
            std::fprintf(stderr, "Using %s from the same folder as your game file for: %s\n", f.c_str(), e->title.c_str());
            auto_disc_note += (auto_disc_note.empty() ? "" : "\n") + std::string("Used ") + fs::path(f).filename().string() + " (same folder) for " + e->title + ".";
            need = setup::extras_needing_disc(layout, false, opt, extras_mode ? &state.options : nullptr);
        }
        return need;
    }
    std::string auto_disc_note;   // which extra discs were found next to the game file (shown on the finished page)

    // Free space before anything starts: the whole install (or the extras) must fit; else say how much is missing and why.
    bool space_ok() {
        const std::string dir = extras_mode ? cur_workdir() : workdir;
        const std::string why = setup::space_problem(dir, setup::needed_bytes(false, dir, opt, extras_mode), false);
        if (why.empty()) return true;
        std::string body;
        for (const auto& p : paragraphs(why)) body += (body.empty() ? "" : "\n\n") + p.second;
        Dialog d;
        d.key = "space"; d.title = "Not enough space"; d.body = body; d.icon = ui::Icon::Warn; d.mood = ui::Mood::Danger; d.under = Screen::Options;
        d.back = [this] { back(Screen::Options); };
        if (!extras_mode) d.cards.push_back(button(ui::Icon::Folder, "Choose another folder", [this] { begin_pick(Pick::Dir, Screen::Options); }, ui::Style::Primary));
        d.cards.push_back(button(ui::Icon::Back, "Back", d.back));
        ask(d);
        return false;
    }

    void start_install_or_ask() {
        auto_disc_note.clear();
        auto need = discs_still_needed();   // extras built from a second disc image (undub, Dissidia 1) need it first
        if (!need.empty()) { pick_extra = need[0]; begin_pick(Pick::Disc, Screen::Options); return; }
        if (!space_ok()) return;
        if (extras_mode) { start_extras(); return; }
        std::error_code ec;
        fs::create_directories(workdir, ec);
        if (ec) {
            message("Cannot use this folder", "Cannot create " + workdir + ": " + ec.message() + ".\n\nChoose a folder you can write to.", Screen::InstallDir, true);
            return;
        }
        start_plan(false);
    }

    void toggle_extra(const setup::Extra& e, int dir) {
        dirty = true;
        if (e.picks) { if (!fighters.empty() && !est_proc.busy()) go(Screen::Fighters); return; }
        if (e.choices.empty()) {
            opt.set(e.key, opt.on(e.key) ? "0" : "1");
            if (!opt.on(e.key) && !e.disc.key.empty()) opt.set(e.disc.key, "");   // its disc is picked again when turned on
            return;
        }
        size_t i = 0;   // the next / previous choice
        const size_t n = e.choices.size();
        while (i < n && e.choices[i].value != opt.get(e.key)) i++;
        opt.set(e.key, e.choices[i >= n ? 0 : (i + n + (dir < 0 ? n - 1 : 1)) % n].value);
    }

    // ---- text entry ----
    void edit_text(Screen s, const std::string& text, const std::string& placeholder) {
        field = ui::TextField();
        field.max = s == Screen::TypePath ? 200 : 300;
        field.placeholder = placeholder;
        field.insert(text);
        go(s, "Done");
    }
    void text_done() {
        std::string t = field.text;
        if (screen == Screen::ReportText) { rep_text = t; go(Screen::Report, "Send the report"); return; }
        while (!t.empty() && t.back() == ' ') t.pop_back();
        std::error_code ec;
        if (t.empty()) back(Screen::BrowseDir);
        else if (fs::is_directory(fs::u8path(t), ec)) { br.open(fs::u8path(t), true); go(Screen::BrowseDir); }
        else if (!fs::u8path(t).is_absolute()) message("Not a full path", "Type the whole path, from the drive or the root folder on.", Screen::BrowseDir, true);
        else { workdir = t; go(Screen::InstallDir); }
    }
    // Pastes the clipboard into the text field (Ctrl+V, Shift+Insert, right-click). The path field drops the quotes and
    // blanks around it that Explorer's "Copy as path" adds.
    void paste_clipboard() {
        char* c = SDL_GetClipboardText();
        if (!c) return;
        std::string t = c;
        SDL_free(c);
        if (screen == Screen::TypePath) {
            t = t.substr(0, t.find_last_not_of(" \t\r\n\"") + 1);
            t.erase(0, std::min(t.size(), t.find_first_not_of(" \t\r\n\"")));
            t = t.substr(0, t.find_first_of("\r\n"));   // one line only
            field.text.clear();
            field.caret = 0;
        }
        for (char& ch : t) if (ch == '\n' || ch == '\t') ch = ' ';
        field.insert(t);
        dirty = true;
    }

    // Esc, B, the arrow at the top, the mouse's back button
    void cancel() {
        switch (screen) {
        case Screen::Waiting: drop_dialogs(); back(pick_page()); break;
        case Screen::PickIso: case Screen::PickUndub: back(Screen::PickInfo); break;
        case Screen::PickInfo: disc_refresh = disc_refresh && before_pick != Screen::DiscNeeded; back(before_pick); break;
        case Screen::BrowseDir: back(before_pick); break;
        case Screen::TypePath: back(Screen::BrowseDir); break;
        case Screen::ReportText: back(Screen::Report); break;
        case Screen::InstallDir: pick = Pick::Iso; before_pick = Screen::Welcome; back(Screen::PickInfo); break;
        case Screen::Fighters: keep_fighters(); back(Screen::Options); break;
        case Screen::Options: if (extras_mode) { extras_mode = false; back(Screen::Welcome); } else back(Screen::InstallDir); break;
        case Screen::Build: ask_cancel(false); break;
        case Screen::Log: back(log_back == Screen::Build && !building ? Screen::Welcome : log_back); break;
        case Screen::Checking: skip_check(); break;
        case Screen::Message: if (dlg.back) dlg.back(); break;
        case Screen::Failed: extras_mode = false; back(Screen::Welcome); break;
        case Screen::UpdateAvail: if (launch_mode) play(); else back(Screen::Welcome); break;
        case Screen::DiscNeeded: if (kind == "disc" && !launch_mode) back(Screen::Welcome); else skip_disc(); break;
        case Screen::Report: if (!rep_working) back(rep_back); break;
        case Screen::UninstallConfirm: back(Screen::Welcome); break;
        case Screen::Welcome: case Screen::Done: quit = true; break;
        case Screen::Working: break;
        }
    }

    // ---------------------------------------------------------------------------------------------------------------- pages
    // One function per page fills in a ui::Page: texts, cards and what each card does. How they look and move is ui_view.cpp's.
    // How to add one: docs/installer.md "The wizard's look".
    static ui::Card card(ui::Icon icon, const std::string& title, const std::string& summary, std::function<void()> act, ui::Style style = ui::Style::Normal) {
        ui::Card c;
        c.icon = icon; c.title = title; c.summary = summary; c.act = std::move(act); c.style = style;
        return c;
    }
    static ui::Card info(ui::Icon icon, const std::string& title, const std::string& text) { return card(icon, title, text, nullptr, ui::Style::Info); }
    static ui::Card primary(ui::Icon icon, const std::string& title, const std::string& summary, std::function<void()> act) {
        ui::Card c = card(icon, title, summary, std::move(act), ui::Style::Primary);
        c.pulse = true;
        return c;
    }
    static ui::Card button(ui::Icon icon, const std::string& title, std::function<void()> act, ui::Style style = ui::Style::Quiet, int cols = 1) {
        ui::Card c = card(icon, title, "", std::move(act), style);
        c.kind = ui::Kind::Button; c.cols = cols;
        return c;
    }
    static void head(ui::Page& p, const std::string& eyebrow, const std::string& title, const std::string& body) { p.eyebrow = upper(eyebrow); p.title = title; p.body = body; }

    // A question or message over the page it is about.
    struct Dialog {
        std::string key, title, body;
        ui::Icon icon = ui::Icon::Info;
        ui::Mood mood = ui::Mood::Crystal;
        std::vector<ui::Card> cards;
        std::string focus;              // the title of the card that has the focus first ("" = the first one)
        std::function<void()> back;     // Esc / B
        Screen under = Screen::Welcome;
    } dlg;
    void ask(Dialog d) {
        dlg = std::move(d);
        go(Screen::Message, dlg.focus);
    }
    // One message with OK. `then`: what OK (and Esc) does; `under`: the page behind it.
    void message(const std::string& title, const std::string& body, Screen under, std::function<void()> then, bool bad = false) {
        Dialog d;
        d.key = "msg " + title; d.title = title; d.body = body; d.under = under;
        d.icon = bad ? ui::Icon::Warn : ui::Icon::Check;
        d.back = then;
        d.cards = {button(ui::Icon::Check, "OK", then, ui::Style::Primary)};
        ask(d);
    }
    void message(const std::string& title, const std::string& body, Screen back_to, bool bad = false) { message(title, body, back_to, [this, back_to] { back(back_to); }, bad); }

    // One line for a card out of an extra's help (the panel on the left has all of it): the first sentence, without what is in brackets,
    // and only its first part when it is still long.
    static std::string first_sentence(std::string s) {
        for (size_t i = s.find(". "); i != std::string::npos; i = s.find(". ", i + 1))
            if (i < 3 || (s.compare(i - 3, 3, "e.g") && s.compare(i - 3, 3, "i.e"))) { s.resize(i + 1); break; }
        const size_t most = 66;
        for (size_t a; s.size() > most && (a = s.find(" (")) != std::string::npos;) { const size_t b = s.find(')', a); if (b == std::string::npos) break; s.erase(a, b + 1 - a); }
        for (const char* mark : {": ", ", "}) {
            const size_t a = s.find(mark);
            if (s.size() > most && a != std::string::npos && a > 24) s = s.substr(0, a) + ".";
        }
        return s;
    }
    static std::string shorten(const std::string& s, size_t most) {   // a long path or file name loses its middle
        const std::vector<int> c = ui::code_points(s);
        if (c.size() <= most) return s;
        std::string o = ui::prefix(s, most * 2 / 5) + "...";
        for (size_t i = c.size() - (most - most * 2 / 5 - 3); i < c.size(); i++) o += ui::utf8(c[i]);
        return o;
    }

    ui::Page page_for(Screen s) {
        ui::Page p;
        p.version = version_text;
        switch (s) {
        case Screen::Welcome: home_page(p); break;
        case Screen::PickInfo: pick_info_page(p); break;
        case Screen::Waiting: waiting_page(p); break;
        case Screen::PickIso: case Screen::PickUndub: case Screen::BrowseDir: browser_page(p); break;
        case Screen::TypePath: text_page(p, "Simple browser", "Type a folder path", "Type or paste the folder where the game goes. It is created when it does not exist."); break;
        case Screen::ReportText: text_page(p, "Report an issue", "What went wrong?", "A few words are enough: what you did, what you expected, what happened."); break;
        case Screen::InstallDir: folder_page(p); break;
        case Screen::Options: options_page(p); break;
        case Screen::Fighters: fighters_page(p); break;
        case Screen::Build: build_page(p); break;
        case Screen::Log: log_page(p); break;
        case Screen::Done: done_page(p); break;
        case Screen::Failed: failed_page(p); break;
        case Screen::Checking: case Screen::Working: busy_page(p, s); break;
        case Screen::UpdateAvail: update_page(p); break;
        case Screen::Message: {
            p.key = dlg.key; p.title = dlg.title; p.body = dlg.body; p.dialog_icon = dlg.icon; p.mood = dlg.mood; p.cards = dlg.cards;
            p.under = std::make_shared<ui::Page>(page_for(dlg.under));
            add_hints(*p.under, dlg.under);
            break;
        }
        case Screen::Report: report_page(p); break;
        case Screen::UninstallConfirm: uninstall_page(p); break;
        case Screen::DiscNeeded: disc_needed_page(p); break;
        }
        return p;
    }

    void home_page(ui::Page& p) {
        using ui::Icon;
        p.key = "home";
        const ui::Card report = card(Icon::Bug, "Report an issue", "Tell the developer what went wrong. You see what is sent first.", [this] { begin_report(Screen::Welcome); });
        const auto leave = [this] { quit = true; };
        if (!layout_problem.empty()) {
            head(p, "Setup", "Something is missing", layout_problem);
            p.hero = ui::Hero::Failed; p.mood = ui::Mood::Danger; p.level = .2f;
            p.cards = {report, button(Icon::Quit, "Quit", leave)};
            return;
        }
        ui::Card check = card(Icon::Download, "Check for updates", "Looks for a newer version on GitHub.", [this] { begin_check(true); });
        check.value = checking ? "Checking..." : check_state == Found ? "" : check_state == Newest ? "Up to date" : "";
        if (check_state == Found) {
            check = primary(Icon::Download, "Update available", upd.game_part() ? "Version " + upd.version + ". You have " + upd.current + "." : "A new version of this installer: " + upd.installer + ".",
                            [this] { go(Screen::UpdateAvail); });
        }
        if (installed()) {
            head(p, "Installed", "Dissidia 012", "Ready to play. Your saves and settings stay when you update, change extras or build again.");
            p.hero = ui::Hero::Done; p.mood = ui::Mood::Gold; p.level = 1;
            p.footer = state.workdir;
            ui::Card play_card = primary(Icon::Play, "Play", "Start the game.", [this] { play(); });
            play_card.pulse = check_state != Found;
            p.cards = {play_card};
            if (check_state == Found) p.cards.push_back(check);
            p.cards.push_back(card(Icon::Sliders, "Change extras", "HD textures, Japanese voices, other moves. No rebuild needed.", [this] { begin_extras(); }));
            if (check_state != Found) p.cards.push_back(check);
            const bool steam = setup::feature_available(layout, "steam");
            ui::Card st = card(Icon::Pad, "Add to Steam", "Adds the game to your Steam library. Steam restarts for a moment.", [this] { begin_steam(); });
            st.enabled = steam;
            if (!steam) st.value = "Not yet";
            p.cards.push_back(st);
            auto tile = [&](Icon i, const char* t, const char* detail, std::function<void()> act, ui::Style style = ui::Style::Quiet) {
                ui::Card c = card(i, t, "", std::move(act), style);
                c.cols = 2; c.detail = detail;
                p.cards.push_back(c);
                return p.cards.size() - 1;
            };
            const size_t first = tile(Icon::Build, "Rebuild the game", "Compiles the game again from your extracted files. Use this if the game does not start.", [this] { opt = state.options; start_plan(true); });
            p.cards[first].section = "MAINTENANCE";
            tile(Icon::Disc, "Install again", "Pick your game file and install from scratch. Your saves are kept.", [this] { begin_pick(Pick::Iso, Screen::Welcome); });
            tile(Icon::Refresh, "Reset game settings", "Sets every game option back to default. Use this if a setting stops the game from starting.", [this] { ask_reset(); });
            tile(Icon::Bug, "Report an issue", "Tell the developer what went wrong. You see what is sent first.", [this] { begin_report(Screen::Welcome); });
            tile(Icon::Close, "Uninstall", "Removes the game and its files. You choose what happens to your saves.", [this] { go(Screen::UninstallConfirm); }, ui::Style::Danger);
            tile(Icon::Quit, "Quit", "The game can be started from the menu entry or from here.", leave);
            return;
        }
        std::string body = "Builds the game on this computer from your own Dissidia 012 disc image (EU or US). Nothing of the game is downloaded.";
#ifdef __APPLE__
        body += "\n\nThe Mac version is an untested ALPHA: it may not build or run. It needs the Xcode Command Line Tools (run  xcode-select --install  in Terminal first). Please report what happens.";
#endif
        head(p, "Welcome", "Dissidia 012", body);
        p.hero = ui::Hero::Fill; p.level = .12f;
        p.cards = {primary(Icon::Install, "Install the game", "It takes a while. You can keep using the computer.", [this] {
                       if (workdir.empty()) workdir = setup::default_install_dir();
                       begin_pick(Pick::Iso, Screen::Welcome);
                   }),
                   check, report, button(Icon::Quit, "Quit", leave)};
    }

    void pick_info_page(ui::Page& p) {
        using ui::Icon;
        const setup::Extra* e = pick == Pick::Disc ? picked_extra() : nullptr;
        p.key = "pick " + (e ? e->key : std::string("iso"));
        p.back = p.big_crystal = true;
        const std::string how = "A file window opens next. Your file is only read, never uploaded.";
        if (e) {   // an extra's second disc (setup/extras.cpp)
            head(p, e->disc.eyebrow, e->disc.page_title, how);
            p.cards = {info(ui::icon_named(e->icon), e->disc.what + " (" + e->disc.exts + ")", e->disc.what_help), info(Icon::Check, e->disc.valid, e->disc.valid_help)};
        } else {
            head(p, "Step 1", "Your game file", how);
            p.cards = {info(Icon::Disc, "A Dissidia 012 disc image", "Your own copy of Dissidia 012 [duodecim] Final Fantasy as .iso or .cso (the whole disc)."),
                       info(Icon::Check, "Valid: EU or US release", "EU (ULES-01505, also the PSN version) or US (ULUS-10566). Unpack .zip / .7z first.")};
        }
        p.cards.push_back(primary(Icon::Folder, "Choose the file", native_ok() ? "Opens a file window." : "Opens the file list.", [this] { begin_pick(pick, before_pick, true); }));
    }

    void waiting_page(ui::Page& p) {
        p.key = "waiting";
        p.layout = ui::Layout::Center; p.hero = ui::Hero::Spin; p.back = true;
        const bool dir = pick == Pick::Dir;
        head(p, dir ? "Choose a folder" : "Choose a file", "Waiting for your choice", std::string("Pick the ") + (dir ? "folder" : "file") + " in the window that opened. It may be behind this one.");
        p.cards = {card(ui::Icon::Folder, "Use the simple browser instead", "Browse inside this program.", [this] { open_browser(); })};
    }

    void browser_page(ui::Page& p) {
        using ui::Icon;
        p.key = "browser " + br.cur.string();
        p.back = p.compact = p.details = p.big_crystal = true;
        const bool dirs = br.want_dir;
        const std::string leaf = br.cur.filename().empty() ? br.cur.string() : br.cur.filename().string();
        head(p, dirs ? "Choose a folder" : pick == Pick::Disc && picked_extra() ? picked_extra()->disc.page_title : std::string("Choose your game file"), leaf, "");
        p.body = shorten(br.cur.string(), 80);
        bool any = false;
        std::string first;   // where the focus starts: the first file, or the first folder when a folder is wanted
        for (const Entry& e : br.list) {
            ui::Card c = card(e.up ? Icon::Up : e.type_path ? Icon::Pen : e.dir ? Icon::Folder : Icon::Disc, e.name, "", [this, e] { open_entry(e); });
            c.value = e.info;
            if (first.empty() && !e.up && !e.type_path && !e.use_here && e.dir == dirs) first = e.name;
            if (!e.dir && !e.type_path && !e.use_here) any = true;
            if (e.use_here) {
                c = primary(Icon::Check, "Use this folder", install_folder_in(e.path), [this, e] { open_entry(e); });
                c.pinned = true;
                p.cards.push_back(c);
                continue;
            }
            if (e.dir && !e.up && c.title.size() > 1 && c.title.back() == '/') c.title.pop_back();
            p.cards.insert(p.cards.end() - (!p.cards.empty() && p.cards.back().pinned ? 1 : 0), c);
        }
        if (first.empty()) for (const Entry& e : br.list) if (first.empty() && e.dir && !e.up) first = e.name;
        if ((moved || cur.key != p.key) && !going_back && want_focus.empty()) want_focus = first;
        if (!want_focus.empty() && want_focus.back() == '/') want_focus.pop_back();
        if (!dirs && !any) {
            std::string l;
            for (const std::string& x : br.exts) l += (l.empty() ? "" : " or ") + x;
            p.cards.push_back(info(Icon::Info, "No " + l + " files here", "Go up, or open another folder."));
        }
    }

    void text_page(ui::Page& p, const char* eyebrow, const char* title, const char* body) {
        p.key = screen == Screen::TypePath ? "type path" : "type report";
        p.layout = ui::Layout::Text; p.back = true; p.field = &field;
        head(p, eyebrow, title, body);
        p.cards = {button(ui::Icon::Check, "Done", [this] { text_done(); }, ui::Style::Primary, 2), button(ui::Icon::Close, "Cancel", [this] { cancel(); }, ui::Style::Quiet, 2)};
    }

    void folder_page(ui::Page& p) {
        using ui::Icon;
        p.key = "folder";
        p.back = p.big_crystal = true;
        head(p, "Step 2", "Where to install", "The game's files and your saves go in this folder.");
        const long long free = setup::free_space(workdir);
        const bool full = free >= 0 && free < setup::kNeededBytes;
        p.cards = {info(full ? Icon::Warn : Icon::Storage, full ? "Not enough free space" : "Free space",
                        free < 0 ? "About " + human_size((uintmax_t)setup::kNeededBytes) + " are needed." :
                        human_size((uintmax_t)free) + " free there. About " + human_size((uintmax_t)setup::kNeededBytes) + " are needed" + (full ? ": pick a folder on another drive." : ".")),
                   primary(Icon::Install, "Install here", workdir, [this] { go(Screen::Options); }),
                   card(Icon::Folder, "Choose another folder", "Pick a different place for the installation.", [this] { begin_pick(Pick::Dir, Screen::InstallDir); })};
        if (workdir != setup::default_install_dir())
            p.cards.push_back(card(Icon::Refresh, "Use the suggested folder", setup::default_install_dir(), [this] { workdir = setup::default_install_dir(); focus_next("Install here"); }));
        p.footer = iso.empty() ? "" : "Game file: " + fs::path(iso).filename().string();
    }

    // The extras' rows come from the shared list (setup/extras.cpp, also the Android app's), then the desktop's own options.
    void options_page(ui::Page& p) {
        using ui::Icon;
        p.key = extras_mode ? "extras" : "options";
        p.back = p.compact = p.details = p.big_crystal = true;
        ask_estimate();
        if (extras_mode) head(p, "Installed game", "Change extras", "Turn extras on or off without a rebuild. Extras from a second disc keep their files when off.");
        else head(p, "Step 3", "Options", (iso.empty() ? std::string() : "Game file: " + fs::path(iso).filename().string() + ". ") + "Extras can be changed later without building again.");
        if (!save_sources_scanned) {
            save_sources = psp_savemgr::detect_sources(true);
            dlc_sources = dissidia_dlc::detect();
            if (opt.import_dlc.empty() && !dlc_sources.empty()) opt.import_dlc = dlc_sources[0].path;   // found: import it unless the player turns it off
            save_sources_scanned = true;
        }
        std::string section = "EXTRAS";
        auto add = [&](ui::Card c, const std::string& detail) {
            c.detail = detail;
            if (c.summary.empty()) c.summary = first_sentence(detail);
            c.section.swap(section);
            section.clear();
            p.cards.push_back(c);
        };
        for (const setup::Extra& e : setup::extras()) {
            if (!e.desktop || !setup::extra_problem(e).empty()) continue;   // e.g. the ASTC pack on a PC that failed its check
            const bool available = e.feature.empty() || setup::feature_available(layout, e.feature);
            if (!e.parent.empty() && !(opt.on(e.parent) && available)) continue;   // a sub-choice, while its switch is on
            if (e.key == "nt_gpu" && opt.on("nt_animations_only")) continue;       // (they need no graphics card)
            ui::Card c = card(ui::icon_named(e.icon), e.title, "", [this, &e] { toggle_extra(e, 1); });
            c.adjust = [this, &e](int d) { toggle_extra(e, d); };
            c.enabled = available;
            c.indent = e.parent.empty() ? 0.f : 28.f;
            std::string help = e.help;
            if (e.picks) {
                c.value = fighters.empty() ? (opt.get(e.key) == "all" ? "All" : "Some") : fighters_on() == (int)fighters.size() ? "All" : std::to_string(fighters_on()) + " of " + std::to_string(fighters.size());
                c.adjust = nullptr;
            } else if (e.choices.empty()) { c.kind = ui::Kind::Toggle; c.on = available && opt.on(e.key); }
            else {
                c.kind = ui::Kind::Choice;
                for (const auto& ch : e.choices) if (ch.value == opt.get(e.key)) { c.value = ch.label; help += (help.empty() ? "" : " ") + ch.help; }
            }
            if (!available) c.summary = "Not in this release yet.";
            else if (!e.disc.key.empty()) {
                const std::string have = opt.get(e.disc.key);
                c.note = !have.empty() ? "Uses " + shorten(fs::path(have).filename().string(), e.need_bytes > 0 ? 27 : 42) : e.disc.patterns.front() == ".iso" ? "Needs a second disc image" : "You choose the file next";
            }
            if (e.need_bytes > 0) c.note += (c.note.empty() ? "Needs about " : "  \xC2\xB7  ") + human_size((uintmax_t)setup::extra_bytes(e, opt)) + " of space";
            if (e.key == "nt_models" && c.on && !fighters.empty()) {
                const std::string t = fighters_time();
                c.note = t.empty() ? "All built already" : "A" + t.substr(1) + " on this PC  \xC2\xB7  " + human_size((uintmax_t)setup::extra_bytes(e, opt)) + " of space";
                const bool models = !opt.on("nt_animations_only");
                if (!t.empty()) help += " Here " + std::to_string(est_jobs) + (est_jobs == 1 ? " fighter is" : " fighters are") + " built at a time" + (!models ? "" : est_gpu ? ", with the graphics card" : ", without the graphics card") + ".";
                if (!t.empty() && models && !est_gpu && opt.on("nt_gpu")) help += " (It would save less than a minute.)";
            }
            add(c, help);
        }
        section = extras_mode ? "MORE" : "YOUR GAME";
        if (kShowAndroid) {
            ui::Card c = card(Icon::Install, "Android version", "", [this] { opt.android = !opt.android; changed(); });
            c.kind = ui::Kind::Toggle; c.enabled = setup::feature_available(layout, "android"); c.on = opt.android;
            add(c, "Also builds the Android version (an APK for phones and handhelds, 64-bit ARM). Needs a one-time download of Google's Android NDK (about 0.7 GB; by turning this on you accept its license, "
                   "developer.android.com/studio/terms) and some extra minutes.");
        }
        auto source = [&](Icon icon, const char* title, std::vector<std::pair<std::string, std::string>> from /* path, label */, std::string* value, const char* none, const char* help) {
            ui::Card c = card(icon, title, "", nullptr);
            if (from.empty()) { c.enabled = false; c.value = "None found"; c.summary = none; add(c, none); return; }
            c.summary = "From PPSSPP or a memory stick.";
            from.push_back({"", "Off"});
            c.kind = ui::Kind::Choice;
            c.adjust = [this, from, value](int d) {
                size_t i = 0;
                while (i < from.size() && from[i].first != *value) i++;
                *value = from[(i + from.size() + (size_t)(d < 0 ? from.size() - 1 : 1)) % from.size()].first;
                changed();
            };
            c.act = [f = c.adjust] { f(1); };
            c.value = "Off";
            for (const auto& s : from) if (s.first == *value) c.value = s.second;
            add(c, help);
        };
        std::vector<std::pair<std::string, std::string>> from;
        for (const auto& s : save_sources) from.push_back({s.path, s.label + " (" + std::to_string(save_count(s.path)) + ")"});
        source(Icon::Save, "Import saves", from, &opt.import_saves, "You can import them later in the game.",
               "Copies your Dissidia 012 saves from PPSSPP or a memory stick into the game, whatever their region. The originals are not changed. You can also do this later in the game (Settings > Saves, or Manage saves in the save list).");
        from.clear();
        for (const auto& s : dlc_sources) from.push_back({s.path, s.label + " (" + std::to_string(s.files) + " files)"});
        source(Icon::Download, "Import DLC", from, &opt.import_dlc, "You can add it later: Settings > Mods in the game.",
               "Copies Dissidia 012's downloadable content (extra costumes, music, Aerith's unlock) from PPSSPP or a PSP memory stick into the game as a mod, whatever the region. The originals are not changed. Settings > Mods in the game "
               "turns it on and off, and installs it later from a folder or a zip.");
        {
            ui::Card c = card(Icon::Pad, "Add to Steam", "", [this] { opt.steam = !opt.steam; changed(); });
            c.kind = ui::Kind::Toggle; c.enabled = setup::feature_available(layout, "steam"); c.on = c.enabled && opt.steam;
            add(c, "Adds the game to your Steam library, so it starts from Steam, Big Picture and the Steam Deck. Steam closes for a moment and starts again.");
        }
        if (!extras_mode) {
            ui::Card c = card(Icon::Refresh, "Check for updates", "", [this] { opt.check_updates = !opt.check_updates; changed(); });
            c.kind = ui::Kind::Toggle; c.on = opt.check_updates;
            add(c, "Looks for a newer version at every start. You can change it later in the game's settings.");
            ui::Card f = card(Icon::Folder, "Install folder", workdir, [this] { begin_pick(Pick::Dir, Screen::Options); });
            add(f, "The game's files and your saves go here: " + workdir);
        }
        // the start button stays in view under the list
        const std::string dir = extras_mode ? cur_workdir() : workdir;
        const long long need = setup::needed_bytes(false, dir, opt, extras_mode), free = setup::free_space(dir);
        std::string room;
        if (free >= 0 && need > 0) room = free < need ? "Not enough space: about " + human_size((uintmax_t)need) + " needed, " + human_size((uintmax_t)free) + " free." :
                                                       "Needs about " + human_size((uintmax_t)need) + ". " + human_size((uintmax_t)free) + " free.";
        ui::Card start = primary(extras_mode ? Icon::Check : Icon::Build, extras_mode ? "Apply changes" : "Start building",
                                 extras_mode && need <= 0 ? std::string("The game is not rebuilt.") : room, [this] { start_install_or_ask(); });
        start.pinned = true;
        start.detail = extras_mode ? std::string("Adds the extras you turned on and removes the HD textures if you turned them off. The game is not rebuilt.")
                                   : "Reads your game file and builds the game in " + workdir + ". You can cancel and continue later.";
        p.cards.push_back(start);
    }

    void fighters_page(ui::Page& p) {
        using ui::Icon;
        p.key = "fighters";
        p.back = p.compact = p.big_crystal = true;
        const int n = fighters_on();
        const std::string t = fighters_time();
        head(p, "Dissidia NT models", "Choose fighters", "The others keep their original model. A fighter that is built already is removed when you turn it off.");
        ui::Card all = button(Icon::Check, "Choose all", [this] { for (auto& f : fighters) f.on = true; changed(); }, ui::Style::Normal, 2);
        ui::Card none = button(Icon::Close, "Choose none", [this] { for (auto& f : fighters) f.on = false; changed(); }, ui::Style::Normal, 2);
        p.cards = {all, none};
        for (size_t i = 0; i < fighters.size(); i++) {
            const Fighter& f = fighters[i];
            const int m = (f.seconds + 59) / 60;
            ui::Card c = card(Icon::None, f.name, !f.seconds ? "Built already" : m == 1 ? "1 minute" : std::to_string(m) + " minutes", [this, i] { fighters[i].on = !fighters[i].on; changed(); });
            c.kind = ui::Kind::Toggle; c.on = f.on; c.cols = 2;
            p.cards.push_back(c);
        }
        ui::Card done = primary(Icon::Check, "Done", !n ? "No fighter: the Dissidia NT models are turned off." : std::to_string(n) + " of " + std::to_string(fighters.size()) + (t.empty() ? ". All built already." : ". A" + t.substr(1) + " on this PC."), [this] { cancel(); });
        done.pinned = true;
        p.cards.push_back(done);
    }

    std::string run_title() const {
        return kind == "update" ? "Updating" : kind == "rebuild" ? "Building the game" : kind == "steam" ? "Adding to Steam" : kind == "extras" || kind == "disc" ? "Adding extras" : "Building the game";
    }
    void build_page(ui::Page& p) {
        p.key = "build";
        p.layout = ui::Layout::Side; p.progress = true; p.hero = ui::Hero::Fill;
        const int64_t t = now_ms();
        head(p, run_title(), prog.stage.empty() ? "Starting" : prog.stage.substr(0, std::min(prog.stage.find(" ("), prog.stage.find(": "))), prog.explain.empty() ? std::string("Work that is done is kept.") : prog.explain);
        if (prog.compile_n > 0 && prog.compile_i > 0) p.body += " " + std::to_string(prog.compile_i) + " of " + std::to_string(prog.compile_n) + " files done.";
        else if (prog.detail.rfind("Downloading: ", 0) == 0) p.body += " " + prog.detail + " done.";
        p.level = (float)prog.fraction;
        p.percent = std::to_string((int)(prog.fraction * 100)) + "%";
        p.eta = kind == "update" && prog.step == 0 && plan.size() > 1 ? "Time left: known when the build starts" : setup::eta_text(prog, t);   // the download says nothing about the build
        p.elapsed = setup::elapsed_text(prog, t);
        const int n = (int)plan.size();
        p.step = prog.step;
        p.step_text = n > 1 ? "Step " + std::to_string(prog.step + 1) + " of " + std::to_string(n) : "";
        for (int i = 0; i < n; i++) {
            const setup::Step& s = plan[(size_t)i];
            p.weights.push_back((float)s.weight);
            ui::StepRow r;
            r.name = s.label;
            r.state = i < prog.step ? 2 : i == prog.step ? 1 : 0;
            const float part = s.weight > 0 ? (float)((prog.fraction - s.base) / s.weight) : 0.f;
            if (i == prog.step) { p.step_part = ui::clamp01(part); r.note = std::to_string((int)(p.step_part * 100)) + "%"; }
            else if (i < (int)step_ms.size() && i < prog.step) r.note = clock_text(step_ms[(size_t)i]);
            if (n > 1) p.steps.push_back(r);
        }
        p.log = &logbuf; p.log_title = "BUILD LOG"; p.live = true;
        p.footer = "The window can be minimised: the build goes on.";
        p.cards = {button(ui::Icon::Close, "Cancel", [this] { ask_cancel(false); }, ui::Style::Danger, 2), button(ui::Icon::Log, "Bigger log", [this] { open_log(Screen::Build); }, ui::Style::Normal, 2)};
        p.cards[1].pulse = false;
    }

    void log_page(ui::Page& p) {
        p.key = "log";
        p.layout = ui::Layout::Panel; p.back = true;
        p.log = &logbuf; p.live = building;
        p.log_title = building ? upper(run_title()) + "  \xC2\xB7  " + std::to_string((int)(prog.fraction * 100)) + "%" : "BUILD LOG";
        p.footer = log_path;
        p.cards = {button(ui::Icon::Back, building ? "Smaller log" : "Back", [this] { cancel(); }, ui::Style::Quiet, 2)};
        if (can_open_log()) p.cards.push_back(button(ui::Icon::Folder, "Show the file", [this] { show_log_file(); }, ui::Style::Quiet, 2));
    }

    void done_page(ui::Page& p) {
        using ui::Icon;
        p.key = "done";
        p.hero = ui::Hero::Done; p.mood = ui::Mood::Gold; p.level = 1;
        const bool game = installed();
        head(p, "Finished", kind == "update" ? "Updated" : "All done",
             !game ? "The new version is in place. Close this window and open the installer again to use it." :
             kind == "update" && upd.installer_part() ? "The new version is in place. The new installer is used the next time you open it." :
             kind == "update" ? "The new version is in place. Your saves and settings were kept." : "The game is built and ready to play.");
        if (!shortcut_note.empty()) p.body += "\n\n" + shortcut_note + ".";
        if (game) p.cards.push_back(primary(Icon::Play, "Play now", "Start the game.", [this] { play(); }));
        if (kShowAndroid && setup::android_build_exists(cur_workdir()))
            p.cards.push_back(card(Icon::Install, "Install on an Android device", "Installs " + cur_workdir() + "/android/dissidia.apk on a device connected with adb and copies the game files to it.",
                                   [this] { start_plan(false, false, true); }));
        if (const uintmax_t n = game ? spare_disc_size() : 0)
            p.cards.push_back(info(Icon::Disc, "Your disc image is not needed any more", "You can move or delete " + shorten(fs::u8path(iso).filename().u8string(), 40) + " (" + human_size(n) + "). Only a new installation asks for it again."));
        p.cards.push_back(card(Icon::Log, "View the build log", "Everything the installer did, step by step.", [this] { open_log(Screen::Done); }));
        if (game) p.cards.push_back(card(Icon::Back, "Back to the start", "Change extras, updates and maintenance.", [this] { go(Screen::Welcome); }));
        p.cards.push_back(button(Icon::Quit, "Quit", [this] { quit = true; }));
    }

    void failed_page(ui::Page& p) {
        using ui::Icon;
        p.key = "failed";
        const bool cancelled = fail_kind == "cancelled";
        p.hero = cancelled ? ui::Hero::Fill : ui::Hero::Failed; p.mood = cancelled ? ui::Mood::Crystal : ui::Mood::Danger;
        p.level = std::max(.12f, (float)prog.fraction);
        p.back = true;
        const auto parts = paragraphs(fail_msg);
        head(p, "Stopped", fail_title.empty() ? "Not finished" : fail_title, parts[0].second);
        for (size_t i = 1; i < parts.size(); i++) p.cards.push_back(info(parts[i].first == "Why" ? Icon::Info : Icon::Check, parts[i].first, parts[i].second));
        if (!cancelled) for (size_t i = tail_lines.size() > 5 ? tail_lines.size() - 5 : 0; i < tail_lines.size(); i++) p.tail.push_back(tail_lines[i]);
        const bool file = kind == "install" && (fail_kind == "iso" || fail_kind == "damaged" || fail_kind == "version");   // the same file would fail again
        if (file) p.cards.push_back(primary(Icon::Disc, "Choose another file", "Your folder and options are kept.", [this] { begin_pick(Pick::Iso, Screen::Welcome); }));
        ui::Card again = primary(Icon::Refresh, cancelled ? "Continue" : "Try again", cancelled ? "Goes on where it stopped." : "Runs the same steps again; finished work is kept.", [this] { retry(); });
        if (file) { again.style = ui::Style::Normal; again.pulse = false; }
        p.cards.push_back(again);
        if (!cancelled) p.cards.push_back(card(Icon::Bug, "Report an issue", "Tell the developer what went wrong. You see what is sent first.", [this] { begin_report(Screen::Failed); }));
        p.cards.push_back(button(Icon::Log, "View the log", [this] { open_log(Screen::Failed); }, ui::Style::Quiet, 3));
        p.cards.push_back(button(Icon::Folder, "Show the file", [this] { show_log_file(); }, ui::Style::Quiet, 3));
        p.cards.back().enabled = can_open_log();
        p.cards.push_back(button(Icon::Quit, "Quit", [this] { quit = true; }, ui::Style::Quiet, 3));
    }

    void busy_page(ui::Page& p, Screen s) {   // something short runs: the update check, starting the game, uninstalling
        p.key = s == Screen::Checking ? "checking" : "working";
        p.layout = ui::Layout::Center; p.hero = ui::Hero::Spin;
        if (s == Screen::Checking) {
            head(p, "Updates", "Checking for updates", "Looking for a newer version. Nothing about you is sent.");
            p.cards = {button(launch_mode ? ui::Icon::Play : ui::Icon::Close, launch_mode ? "Skip and play" : "Skip", [this] { skip_check(); })};
        } else head(p, work_eyebrow, work_title, work_body);
    }

    void update_page(ui::Page& p) {
        using ui::Icon;
        p.key = "update";
        p.layout = ui::Layout::Side; p.hero = ui::Hero::Fill; p.level = .5f; p.back = true;
        std::string body;
        if (!upd.game_part()) body = "The game stays at version " + upd.current + ". The new installer is used the next time you open it.";   // installer only (update.py --components)
        else {
            body = "You have " + upd.current + ". Your saves and settings are kept.";
            body += upd.rebuild && installed() ? " The game is built again afterwards, as at installation." : upd.relink && installed() ? " A short build step follows." : " Only program files change.";
        }
        head(p, "Update available", upd.game_part() ? "Version " + upd.version : "Installer " + upd.installer, body);
        ui::Card now = primary(Icon::Download, "Update now", "Download: " + human_size((uintmax_t)upd.size) + (upd.game_part() && upd.installer_part() ? ", with a new installer (" + upd.installer + ")" : std::string()) + ".",
                               [this] { opt = state.options; start_plan(false, true); });
        p.cards = {now, card(launch_mode ? Icon::Play : Icon::Close, launch_mode ? "Not now: play" : "Not now", launch_mode ? "Starts the game. You are asked again next time." : "You can update later from the start page.", [this] { cancel(); })};
        p.log_title = "WHAT'S NEW";
        p.notes = !notes_text.empty() ? notes_text : notes_proc.busy() ? "Loading the release notes..." : "The release notes could not be loaded.\nThey are at https://github.com/schindlershadow/dissidia/releases";
    }

    void report_page(ui::Page& p) {
        using ui::Icon;
        const bool sent = rep_sent && !rep_url.empty();
        p.key = "report";
        p.big_crystal = !sent; p.back = !rep_working;
        if (sent) { p.hero = ui::Hero::Done; p.mood = ui::Mood::Gold; }
        head(p, "Report an issue", sent ? "Sent" : "What went wrong?", sent ? "Thank you. The issue is open in your browser; answers appear there." : "Describe the problem, look at what is sent, then send it. Nothing is sent before you choose it.");
        if (!sent) {
            ui::Card c = card(Icon::Pen, rep_text.empty() ? "Describe the problem" : "Your description", rep_text.empty() ? "What you did, what you expected, what happened." : "\"" + rep_text + "\"",
                              [this] { edit_text(Screen::ReportText, rep_text, "The build stops at 40 percent..."); });
            c.enabled = !rep_working;
            p.cards.push_back(c);
            p.cards.push_back(info(Icon::Info, "What is sent", report_files_help()));
        }
        if (!rep_status.empty()) p.cards.push_back(info(sent ? Icon::Check : rep_working ? Icon::Up : Icon::Warn, sent ? rep_value : rep_working ? "Sending" : "Not sent", sent ? rep_url : rep_status));
        if (sent) p.cards.push_back(primary(Icon::File, "Open the issue again", "Opens it in your browser.", [this] { SDL_OpenURL(rep_url.c_str()); }));
        else if (!rep_working) {
            ui::Card c = primary(Icon::Up, "Send the report", "Sends it and opens the issue in your browser.", [this] { send_report(); });
            c.pulse = !rep_text.empty() || !rep_failed_step.empty();
            p.cards.push_back(c);
        }
        p.cards.push_back(button(Icon::Back, sent ? "Done" : "Back", [this] { cancel(); }));
        p.cards.back().enabled = !rep_working;
    }

    void uninstall_page(ui::Page& p) {
        using ui::Icon;
        p.key = "uninstall";
        p.mood = ui::Mood::Danger; p.back = p.big_crystal = true;
        head(p, "Uninstall", "Remove the game", "Removes the game and everything it and this program created on this computer: settings, logs, caches, texture packs, mods, menu entries and the Steam entry. What should happen to your saves?");
        std::string what;
        for (const std::string& t : setup::uninstall_targets(cur_workdir())) { std::error_code ec; if (fs::exists(fs::symlink_status(t, ec))) what += (what.empty() ? "" : "\n") + t; }
        p.cards = {card(Icon::Save, "Keep my saves", "Removes the rest. The saves stay in " + (fs::path(cur_workdir()) / "ms0").string() + ".", [this] { run_uninstall(0); }),
                   card(Icon::Folder, "Copy my saves, then remove everything", "The copy goes to " + (fs::path(export_dir()) / "Dissidia012-saves").string() + ". If it fails, nothing is removed.", [this] { run_uninstall(1); }),
                   card(Icon::Close, "Remove everything, saves too", "This cannot be undone.", [this] {
                       Dialog d;
                       d.key = "sure"; d.title = "Remove your saves too?"; d.body = "Every Dissidia 012 save in " + cur_workdir() + " is deleted. This cannot be undone."; d.icon = Icon::Warn; d.mood = ui::Mood::Danger;
                       d.under = Screen::UninstallConfirm;
                       d.back = [this] { back(Screen::UninstallConfirm); };
                       d.cards = {button(Icon::Back, "Keep them", d.back, ui::Style::Primary), button(Icon::Close, "Yes, remove everything", [this] { run_uninstall(2); }, ui::Style::Danger)};
                       ask(d);
                   }, ui::Style::Danger),
                   button(Icon::Back, "Cancel", [this] { cancel(); })};
        p.cards.push_back(info(Icon::Info, "What is removed", what.empty() ? "Nothing was found." : what));
    }

    void disc_needed_page(ui::Page& p) {   // the texts come from the extra (setup/extras.cpp), like the pick pages
        using ui::Icon;
        const setup::Extra* e = disc_keys.empty() ? nullptr : setup::find_extra(disc_keys.front());
        const std::string name = e ? e->title : std::string("An included mod"), disc = e ? e->disc.page_title : std::string("disc image");
        p.key = "disc needed " + name;
        p.back = p.big_crystal = true;
        head(p, "Mod update", name, disc_note.empty() ? name + " has an update in this release." : disc_note);
        p.cards = {info(Icon::Warn, disc + " not found", "The update is made from your own " + disc + ". It was not found where " + name + " was installed from, nor in or under the folder of your Dissidia 012 disc."),
                   primary(Icon::Disc, "Choose the " + disc, (e ? e->disc.what_help + " " : std::string()) + "Its place is remembered for the next updates.", [this] {
                       if (disc_keys.empty()) return;
                       disc_refresh = true; pick_extra = disc_keys.front(); opt = state.options; opt.clear_discs();
                       begin_pick(Pick::Disc, Screen::DiscNeeded);
                   }),
                   card(launch_mode || kind == "disc" ? Icon::Play : Icon::Close, launch_mode || kind == "disc" ? "Not now: play" : "Not now", "Keeps the older version. Online, players with the newer one may not receive it from you. You are asked again next time.", [this] { skip_disc(); })};
    }

    // ---- the key hints at the bottom ----
    void add_hints(ui::Page& p, Screen s) {
        auto h = [&](const char* key, char pad, const std::string& what, std::function<void()> act = nullptr, int sym = 0) { p.hints.push_back({key, pad, what, std::move(act), sym}); };
        if (p.field) {
            h("", 'A', "Type"); h("", 'X', "Delete"); h("", 'Y', "Space"); h("", 'S', "Done"); h("", 'B', "Cancel");
            h("Ctrl+V", 0, "Paste", [this] { paste_clipboard(); }); h("Enter", 0, "Done", [this] { text_done(); }); h("Esc", 0, "Cancel", [this] { cancel(); });
            return;
        }
        int n = 0;
        bool adjust = false;
        for (int i = 0; i < (int)p.cards.size(); i++) { n += ui::View::can_focus(p, i); adjust = adjust || (ui::View::can_focus(p, i) && p.cards[(size_t)i].kind != ui::Kind::Action && p.cards[(size_t)i].kind != ui::Kind::Button); }
        if (n > 1) h("ud", 'd', "Move");
        if (adjust) h("lr", 'd', "Change");
        if (n) h("Enter", 'A', "Choose", [this] { activate(); });
        if (s == Screen::Options) h("Ctrl+Enter", 'S', extras_mode ? "Apply" : "Start building", [this] { start_install_or_ask(); });
        if (s == Screen::BrowseDir) h("Ctrl+Enter", 'S', "Use this folder", [this] { picked(br.cur.string()); });
        if (s == Screen::Build) h("L", 'Y', "Bigger log", [this] { open_log(Screen::Build); }, SDLK_l);
        if (s == Screen::Failed) {
            h("L", 'X', "View the log", [this] { open_log(Screen::Failed); }, SDLK_l);
            if (fail_kind != "cancelled") h("R", 'Y', "Report", [this] { begin_report(Screen::Failed); }, SDLK_r);
        }
        if (s == Screen::Log && can_open_log()) h("O", 'X', "Show the file", [this] { show_log_file(); }, SDLK_o);
        if (s == Screen::Welcome || s == Screen::Done) {
            if (!v.g.software) h("M", 'V', reduced ? "Motion: off" : "Motion: on", [this] { set_reduced(!reduced); }, SDLK_m);
            h("F11", 0, "Fullscreen", [this] { toggle_fullscreen(); });
        }
        if (s != Screen::Welcome && s != Screen::Done && s != Screen::Working && !(s == Screen::Report && rep_working))
            h("Esc", 'B', s == Screen::Build ? "Cancel" : s == Screen::Checking ? "Skip" : s == Screen::UpdateAvail && launch_mode ? "Play" : "Back", [this] { cancel(); });
    }

    // Builds the current page again and keeps the focus on the same card.
    void refresh() {
        const std::string key = cur.key, title = sel >= 0 && sel < (int)cur.cards.size() ? cur.cards[(size_t)sel].title : "";
        if (!key.empty()) last_focus[key] = title;
        cur = page_for(screen);
        add_hints(cur, screen);
        auto find = [&](const std::string& t) { for (int i = 0; i < (int)cur.cards.size(); i++) if (!t.empty() && cur.cards[(size_t)i].title == t && ui::View::can_focus(cur, i)) return i; return -1; };
        int s = -1;
        if (moved || cur.key != key) {
            s = find(want_focus);
            if (s < 0 && going_back) s = find(last_focus[cur.key]);
            for (int i = 0; s < 0 && i < (int)cur.cards.size(); i++) if (cur.cards[(size_t)i].style == ui::Style::Primary && ui::View::can_focus(cur, i)) s = i;
            if (s < 0) s = ui::View::first_focus(cur);
            v.reveal();
        } else {
            s = find(!want_focus.empty() ? want_focus : title);
            if (s < 0) s = ui::View::can_focus(cur, sel) ? sel : ui::View::first_focus(cur);
            if (s != sel) v.reveal();
        }
        sel = s;
        moved = going_back = dirty = false;
        want_focus.clear();
    }
    void changed() { dirty = true; }
    void focus_next(const std::string& title) { want_focus = title; dirty = true; }

    // ---------------------------------------------------------------------------------------------------------------- input
    std::vector<SDL_GameController*> pads;
    int press = -1;                      // the card a mouse button or finger went down on
    ui::Hit press_hit;
    bool scroll_drag = false, touching = false, touch_moved = false, rehover = false;
    float down_x = 0, down_y = 0, last_y = 0;
    int64_t flash_until = 0;             // a key press shows the card pressed for a moment
    int rep_dx = 0, rep_dy = 0;          // the held direction of a controller
    int64_t rep_at = 0;
    SDL_Cursor *hand = nullptr, *arrow = nullptr;

    void set_pad(bool on, SDL_JoystickID id = -1) {
        if (on && id >= 0) {
            const SDL_GameControllerType t = SDL_GameControllerGetType(SDL_GameControllerFromInstanceID(id));
            v.ps_pad = t == SDL_CONTROLLER_TYPE_PS3 || t == SDL_CONTROLLER_TYPE_PS4 || t == SDL_CONTROLLER_TYPE_PS5;
        }
        if (on == v.pad) return;
        v.pad = on;
        dirty = true;
    }
    void set_reduced(bool on) {
        reduced = on;
        v.still = on || v.g.software;
        if (FILE* f = std::fopen(ui_file.c_str(), "wb")) { std::fprintf(f, "motion=%d\n", on ? 0 : 1); std::fclose(f); }
        dirty = true;
    }
    void toggle_fullscreen() {
        if (win) SDL_SetWindowFullscreen(win, SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN_DESKTOP ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
        dirty = true;
    }

    // Runs what a card or hint does. The page may be replaced while it runs, so the function is copied first.
    static void run(std::function<void()> f) { if (f) f(); }
    void activate() {
        if (now_ms() < guard_until || !ui::View::can_focus(cur, sel)) return;
        v.pressed = sel;
        flash_until = now_ms() + 90;
        run(cur.cards[(size_t)sel].act);
    }
    void adjust(int dir) {
        if (!ui::View::can_focus(cur, sel)) return;
        const ui::Card& c = cur.cards[(size_t)sel];
        if (c.adjust) { auto f = c.adjust; f(dir); }
        else if (c.kind == ui::Kind::Toggle && c.on == (dir < 0)) run(c.act);   // left = off, right = on
    }
    void focus(int i) {
        rehover = false;
        if (i != sel) { sel = i; dirty_draw = true; }
        v.reveal();
    }
    bool dirty_draw = true;   // draw again (the page itself did not change)
    void step(int dx, int dy) {
        if (cur.field && v.pad) { osk_step(dx, dy); return; }
        const int next = v.move(cur, sel, dx, dy);
        if (dx && next == sel) { adjust(dx); return; }
        if (dy && cur.log) { v.scroll(cur, (float)dy * 54, true); dirty_draw = true; return; }
        focus(next);
    }
    void page_step(int dir) {
        if (v.has_panel(cur)) { v.scroll(cur, (float)dir * 360, true); dirty_draw = true; return; }
        int s = sel;
        for (int i = 0; i < 8; i++) { const int n = v.move(cur, s, 0, dir); if ((n - s) * dir <= 0) break; s = n; }
        focus(s);
    }
    void to_end(bool end) {
        if (v.has_panel(cur)) { v.scroll_to(cur, end); dirty_draw = true; return; }
        int s = -1;
        for (int i = 0; i < (int)cur.cards.size(); i++) if (ui::View::can_focus(cur, i) && (s < 0 || end)) s = i;
        if (s >= 0) focus(s);
    }

    // the on-screen keyboard (controller and touch): four rows of ten keys and a row of five
    void osk_step(int dx, int dy) {
        static const int col[5] = {0, 1, 4, 7, 8}, key_at[10] = {0, 1, 2, 2, 2, 2, 2, 3, 4, 4};
        const bool low = field.key >= ui::KEY_SHIFT;
        int row = low ? 4 : field.key / 10, c = low ? field.key - ui::KEY_SHIFT : field.key % 10;
        if (dx) c = low ? (c + 5 + dx) % 5 : (c + 10 + dx) % 10;
        if (dy) {
            const int wide = low ? col[c] : c;
            row = (row + 5 + dy) % 5;
            c = row == 4 ? key_at[wide] : wide;
        }
        field.key = row == 4 ? ui::KEY_SHIFT + c : row * 10 + c;
        dirty_draw = true;
    }
    void osk_press(int k) {
        dirty_draw = true;
        if (k == ui::KEY_SHIFT) field.shift = !field.shift;
        else if (k == ui::KEY_SYMBOLS) field.symbols = !field.symbols;
        else if (k == ui::KEY_BACK) field.backspace();
        else if (k == ui::KEY_DONE) text_done();
        else { field.insert(ui::key_text(field, k)); if (k < ui::KEY_SHIFT) field.shift = false; }
    }

    void pad_button(int b) {
        if (cur.field) {
            switch (b) {
            case SDL_CONTROLLER_BUTTON_A: osk_press(field.key); return;
            case SDL_CONTROLLER_BUTTON_X: osk_press(ui::KEY_BACK); return;
            case SDL_CONTROLLER_BUTTON_Y: osk_press(ui::KEY_SPACE); return;
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: case SDL_CONTROLLER_BUTTON_LEFTSTICK: osk_press(ui::KEY_SHIFT); return;
            case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: osk_press(ui::KEY_SYMBOLS); return;
            case SDL_CONTROLLER_BUTTON_START: text_done(); return;
            case SDL_CONTROLLER_BUTTON_B: cancel(); return;
            }
            return;
        }
        if (now_ms() < guard_until) return;
        const char h = b == SDL_CONTROLLER_BUTTON_A ? 'A' : b == SDL_CONTROLLER_BUTTON_B ? 'B' : b == SDL_CONTROLLER_BUTTON_X ? 'X' : b == SDL_CONTROLLER_BUTTON_Y ? 'Y' : b == SDL_CONTROLLER_BUTTON_START ? 'S' : b == SDL_CONTROLLER_BUTTON_BACK ? 'V' : 0;
        if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) page_step(-1);
        else if (b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) page_step(1);
        else if (h) for (const ui::Hint& k : cur.hints) if (k.pad == h && k.act) { run(k.act); return; }
        if (b == SDL_CONTROLLER_BUTTON_START && screen != Screen::Options) activate();
    }
    bool pads_held() {   // held directions repeat; the right stick scrolls. True while something is held.
        int dx = 0, dy = 0, scroll = 0;
        for (SDL_GameController* p : pads) {
            const int lim = 16000;
            const int x = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY), r = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_RIGHTY);
            if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -lim) dy = -1;
            if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > lim) dy = 1;
            if (!dy && (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_LEFT) || x < -lim)) dx = -1;
            if (!dy && (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || x > lim)) dx = 1;
            if (std::abs(r) > 8000) scroll = r;
        }
        const int64_t t = now_ms();
        if (scroll) { set_pad(true); v.scroll(cur, (float)scroll / 32768 * 14, v.has_panel(cur)); dirty_draw = true; }
        if (dx != rep_dx || dy != rep_dy) {
            rep_dx = dx; rep_dy = dy; rep_at = t + 380;
            if (dx || dy) { set_pad(true); if (dirty) refresh(); step(dx, dy); }
        } else if ((dx || dy) && t >= rep_at) {
            rep_at = t + 75;
            if (dy || cur.field) step(dx, dy);   // left / right do not run through a switch
        }
        return dx || dy || scroll;
    }

    void key(const SDL_Keysym& k, bool repeat) {
        const bool ctrl = k.mod & (KMOD_CTRL | KMOD_GUI), alt = k.mod & KMOD_ALT;
        if (k.sym == SDLK_F11 || (k.sym == SDLK_RETURN && alt)) { if (!repeat) toggle_fullscreen(); return; }
        if (k.sym != SDLK_LSHIFT && k.sym != SDLK_RSHIFT && k.sym != SDLK_LCTRL && k.sym != SDLK_RCTRL && k.sym != SDLK_LALT && k.sym != SDLK_RALT) set_pad(false);
        const bool enter = k.sym == SDLK_RETURN || k.sym == SDLK_KP_ENTER;
        if (cur.field) {
            dirty_draw = true;
            switch (k.sym) {
            case SDLK_BACKSPACE: field.backspace(); return;
            case SDLK_DELETE: field.del(); return;
            case SDLK_LEFT: field.left(); return;
            case SDLK_RIGHT: field.right(); return;
            case SDLK_HOME: field.caret = 0; return;
            case SDLK_END: field.caret = field.text.size(); return;
            case SDLK_v: if (ctrl) paste_clipboard(); return;
            case SDLK_INSERT: if (k.mod & KMOD_SHIFT) paste_clipboard(); return;
            case SDLK_SPACE: return;   // typed
            case SDLK_ESCAPE: cancel(); return;
            default: break;
            }
        }
        if (enter && ctrl) for (const ui::Hint& h : cur.hints) if (h.key == "Ctrl+Enter") { if (!repeat) run(h.act); return; }
        if (enter || k.sym == SDLK_SPACE) { if (!repeat) activate(); return; }
        if (now_ms() < guard_until && !repeat && k.sym == SDLK_ESCAPE) return;
        switch (k.sym) {
        case SDLK_UP: step(0, -1); return;
        case SDLK_DOWN: step(0, 1); return;
        case SDLK_LEFT: if (!repeat) step(-1, 0); return;
        case SDLK_RIGHT: if (!repeat) step(1, 0); return;
        case SDLK_PAGEUP: page_step(-1); return;
        case SDLK_PAGEDOWN: page_step(1); return;
        case SDLK_HOME: to_end(false); return;
        case SDLK_END: to_end(true); return;
        case SDLK_TAB: {
            const int d = k.mod & KMOD_SHIFT ? -1 : 1, n = (int)cur.cards.size();
            for (int i = 1; i <= n; i++) { const int j = ((sel + d * i) % n + n) % n; if (ui::View::can_focus(cur, j)) { focus(j); break; } }
            return;
        }
        case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_AC_BACK: if (!repeat) cancel(); return;
        default: break;
        }
        if (!repeat && !ctrl && !alt) for (const ui::Hint& h : cur.hints) if (h.sym == k.sym && h.act) { run(h.act); return; }
    }

    // window coordinates -> pixels (they differ with display scaling on some systems)
    void to_pixels(int x, int y, float& px, float& py) const {
        int w = 1, h = 1, ow = 1, oh = 1;
        SDL_GetWindowSize(win, &w, &h);
        SDL_GetRendererOutputSize(ren, &ow, &oh);
        px = (float)x * (float)ow / (float)std::max(1, w);
        py = (float)y * (float)oh / (float)std::max(1, h);
    }
    void hover(bool take_focus) {
        const ui::Hit h = v.hit(v.mx, v.my);
        const bool card = h.what == ui::Hit::CardAt || h.what == ui::Hit::Less || h.what == ui::Hit::More;
        const bool live = card && ui::View::can_focus(cur, h.index);
        if (live && take_focus && h.index != sel) { sel = h.index; dirty_draw = true; }
        if (h.what == ui::Hit::KeyAt && field.key != h.index) { field.key = h.index; dirty_draw = true; }
        if (!hand) { hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND); arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW); }
        SDL_Cursor* c = live || h.what == ui::Hit::Back || h.what == ui::Hit::HintAt || h.what == ui::Hit::Live || h.what == ui::Hit::KeyAt ? hand : arrow;
        if (c && c != SDL_GetCursor()) SDL_SetCursor(c);
    }
    static bool same(const ui::Hit& a, const ui::Hit& b) { return a.what == b.what && a.index == b.index; }
    void click(const ui::Hit& h) {
        if (now_ms() < guard_until) return;
        switch (h.what) {
        case ui::Hit::CardAt: if (ui::View::can_focus(cur, h.index)) { sel = h.index; run(cur.cards[(size_t)sel].act); } break;
        case ui::Hit::Less: case ui::Hit::More: if (ui::View::can_focus(cur, h.index)) { sel = h.index; adjust(h.what == ui::Hit::Less ? -1 : 1); } break;
        case ui::Hit::Back: cancel(); break;
        case ui::Hit::HintAt: run(cur.hints[(size_t)h.index].act); break;
        case ui::Hit::Live: v.scroll_to(cur, true); break;
        default: break;
        }
    }
    void mouse(const SDL_Event& ev) {
        dirty_draw = true;
        if (ev.type == SDL_MOUSEWHEEL) {
            const bool panel = v.has_panel(cur) && v.pointer_over_panel(v.mx, v.my);
            float y = ev.wheel.preciseY;
            if (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) y = -y;
            if (v.scroll(cur, -y * (panel ? 72.f : 88.f), panel)) rehover = true;
            return;
        }
        const bool touch = ev.type == SDL_MOUSEMOTION ? ev.motion.which == SDL_TOUCH_MOUSEID : ev.button.which == SDL_TOUCH_MOUSEID;
        float x, y;
        to_pixels(ev.type == SDL_MOUSEMOTION ? ev.motion.x : ev.button.x, ev.type == SDL_MOUSEMOTION ? ev.motion.y : ev.button.y, x, y);
        if (ev.type == SDL_MOUSEMOTION) {
            const bool entered = v.mx < 0;   // the pointer was already there when the window or page came up: it takes no focus until it moves
            if (!touch && !entered && std::fabs(x - v.mx) + std::fabs(y - v.my) > 0) set_pad(false);
            v.mx = x; v.my = y;
            if (scroll_drag) { v.drag_scroll(cur, y); return; }
            if (touching) {   // a finger that moves scrolls the page under it
                if (std::fabs(y - down_y) > 10 * v.g.u) { touch_moved = true; v.pressed = press = -1; }
                if (touch_moved) v.scroll(cur, (last_y - y) / v.g.u, v.pointer_over_panel(down_x, down_y));
                last_y = y;
                return;
            }
            rehover = false;
            hover(!entered);
            if (press >= 0) v.pressed = same(v.hit(x, y), press_hit) ? press : -1;
            return;
        }
        v.mx = x; v.my = y;
        if (ev.type == SDL_MOUSEBUTTONDOWN) {
            if (ev.button.button == SDL_BUTTON_X1 || (ev.button.button == SDL_BUTTON_RIGHT && !cur.field)) { if (screen != Screen::Welcome && screen != Screen::Done) cancel(); return; }
            if (ev.button.button == SDL_BUTTON_RIGHT) { paste_clipboard(); return; }
            if (ev.button.button != SDL_BUTTON_LEFT) return;
            set_pad(touch && cur.field);   // a finger types on the on-screen keyboard
            touching = touch; touch_moved = false;
            down_x = x; down_y = last_y = y;
            hover(true);
            press_hit = v.hit(x, y);
            if (press_hit.what == ui::Hit::Scroll) { scroll_drag = true; v.drag_scroll(cur, y); return; }
            if (press_hit.what == ui::Hit::KeyAt) { osk_press(press_hit.index); return; }
            press = press_hit.what == ui::Hit::CardAt || press_hit.what == ui::Hit::Less || press_hit.what == ui::Hit::More ? press_hit.index : -1;
            v.pressed = ui::View::can_focus(cur, press) ? press : -1;
        } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
            const bool act = !scroll_drag && !touch_moved && press_hit.what != ui::Hit::None && same(v.hit(x, y), press_hit);
            const ui::Hit h = press_hit;
            scroll_drag = touching = false;
            press = v.pressed = -1;
            press_hit = {};
            if (touch) v.mx = v.my = -1;   // no hover after a finger
            if (act) click(h);
        }
    }

    void event(const SDL_Event& ev) {
        if (dirty) refresh();   // what is pressed belongs to the page as it is now
        switch (ev.type) {
        case SDL_QUIT:
            if (building) { if (screen == Screen::Message && dlg.key != "cancel") dlg.key = ""; ask_cancel(true); }
            else quit = true;
            break;
        case SDL_CONTROLLERDEVICEADDED:
            if (SDL_GameController* p = SDL_GameControllerOpen(ev.cdevice.which)) if (std::find(pads.begin(), pads.end(), p) == pads.end()) pads.push_back(p);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            for (size_t i = 0; i < pads.size(); i++) if (ev.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i]))) { SDL_GameControllerClose(pads[i]); pads.erase(pads.begin() + (long)i); break; }
            if (pads.empty()) set_pad(false);
            break;
        case SDL_CONTROLLERBUTTONDOWN: set_pad(true, ev.cbutton.which); pad_button(ev.cbutton.button); break;
        case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL: mouse(ev); break;
        case SDL_KEYDOWN: key(ev.key.keysym, ev.key.repeat != 0); break;
        case SDL_TEXTINPUT: if (cur.field) { field.insert(ev.text.text); dirty_draw = true; } break;
        case SDL_RENDER_TARGETS_RESET: case SDL_RENDER_DEVICE_RESET: v.g.reset_atlas(); v.lost_textures(); dirty_draw = true; break;
        case SDL_WINDOWEVENT:
            if (ev.window.event == SDL_WINDOWEVENT_LEAVE) { v.mx = v.my = -1; }
            dirty_draw = true;
            break;
        }
    }

    // ------------------------------------------------------------------------------------------------------------- the window
    void draw(int64_t t) {
        if (dirty) refresh();
        if (flash_until && t >= flash_until) { flash_until = 0; if (press < 0) v.pressed = -1; }
        int w = 0, h = 0, ow = 0, oh = 0;
        SDL_GetWindowSize(win, &w, &h);
        SDL_GetRendererOutputSize(ren, &ow, &oh);
        v.dpi = w > 0 ? std::max(1.f, (float)ow / (float)w) : 1.f;
        dirty_draw = false;
        v.render(cur, sel, (double)t);
        if (rehover && v.mx >= 0) hover(true);
        SDL_RenderPresent(ren);
        if (++frames == 3 && !v.g.software) { std::error_code ec; fs::remove(try_file, ec); }
    }
    void loop() {
        int64_t last_draw = 0, last_second = 0, shown_at = now_ms() + (launch_mode ? 400 : 0);
        bool shown = false;
        while (!quit) {
            const Uint32 fl = SDL_GetWindowFlags(win);
            const bool visible = shown && !(fl & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)), focused = fl & SDL_WINDOW_INPUT_FOCUS;
            const bool busy = building || checking || work.valid() || rep_working || dialogs_pending() || notes_proc.busy() || est_proc.busy();
            // How often to draw: 60 a second for changes, 30 for the slow motion of the background, 10 in the background, else only when something changed.
            const bool draws = dirty || dirty_draw || v.animating || flash_until;
            const int64_t gap = draws ? (focused || dirty || dirty_draw ? 16 : 100) : v.still ? -1 : focused ? 33 : 100;
            int64_t t = now_ms();
            int64_t wait = visible && gap >= 0 ? std::max<int64_t>(0, last_draw + gap - t) : 500;
            if (busy || !shown) wait = std::min<int64_t>(wait, 25);
            if (rep_dx || rep_dy) wait = std::min<int64_t>(wait, 12);
            SDL_Event ev;
            if (SDL_WaitEventTimeout(&ev, (int)wait)) do event(ev); while (!quit && SDL_PollEvent(&ev));
            if (quit) break;
            poll_native();
            pump_report();
            pump_notes();
            pump_estimate();
            if (checking) pump_check();
            if (building) pump_build();
            pump_work();
            if (pads_held() && !quit) wait = 0;
            if (quit) break;
            t = now_ms();
            if (building && t - last_second >= 1000) { last_second = t; dirty = true; }   // the clock
            if (!shown) {   // started by the game's shortcut: a window only when it takes a moment or there is something to decide
                if (t < shown_at && launch_mode && (screen == Screen::Checking || screen == Screen::Working)) continue;
                SDL_ShowWindow(win);
                shown = true;
                dirty = true;
            }
            const bool now_draws = dirty || dirty_draw || v.animating || flash_until, vis = !(SDL_GetWindowFlags(win) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN));
            if (vis && (now_draws || !v.still) && t - last_draw >= (now_draws ? 14 : gap)) { draw(t); last_draw = t; }
        }
    }
};

int run_headless(const setup::Layout& l, const std::string& iso, const std::string& dir, const std::string& saves, const std::string& dlc,
                 const std::vector<std::pair<std::string, std::string>>& extras) {
    std::string prob = l.problem();
    if (!prob.empty()) { std::fprintf(stderr, "error: %s\n", prob.c_str()); return 2; }
    std::error_code ec;
    fs::create_directories(dir, ec);
    setup::Options o;
    o.import_saves = saves;
    o.import_dlc = dlc;
    for (const auto& kv : extras) o.set(kv.first, kv.second);
    auto plan = setup::plan_install(l, iso, dir, o);
    setup::Progress prog;
    std::deque<std::string> tail;
    auto why_failed = [&](size_t i, int code, const std::string& err) {   // the plain-words reason (the same as the window's failure page)
        setup::FailureCtx fc;
        fc.step = plan[i].label; fc.stage = prog.stage; fc.error = err; fc.workdir = dir; fc.exit_code = code;
        for (const std::string& t : tail) fc.tail += t + "\n";
        std::fprintf(stderr, "\n%s\n", setup::explain_failure(fc).text().c_str());
    };
    if (const std::string sp = setup::space_problem(dir, setup::needed_bytes(false, dir, o, false), false); !sp.empty()) {
        std::fprintf(stderr, "error: %s\n", sp.c_str());
        return 1;
    }
    for (size_t i = 0; i < plan.size(); i++) {
        prog.step = (int)i;
        prog.sub = 0;
        prog.subs = 1;
        std::printf("== %s\n", plan[i].label.c_str());
        setup::Proc p;
        if (!p.start(plan[i].argv, plan[i].env, "")) { std::fprintf(stderr, "error: %s\n", p.error().c_str()); why_failed(i, 0, "Could not start: " + p.error()); return 1; }
        while (p.busy()) {
            std::string line;
            while (p.read_line(line)) {
                setup::feed_line(prog, plan, line, SDL_GetTicks64());
                std::printf("%s\n", line.c_str());
                tail.push_back(line);
                if (tail.size() > 40) tail.pop_front();
            }
            SDL_Delay(20);
        }
        if (p.exit_code() != 0 || !prog.error.empty()) { std::fprintf(stderr, "error: step '%s' failed (%d) %s\n", plan[i].label.c_str(), p.exit_code(), prog.error.c_str()); why_failed(i, p.exit_code(), prog.error); return 1; }
        prog.fraction = std::max(prog.fraction, setup::step_done_fraction(plan, (int)i));
        std::printf("== %s done (%d%%)\n", plan[i].label.c_str(), (int)(prog.fraction * 100));
    }
    std::printf("installed: %s\n", setup::game_binary(dir).c_str());
    return setup::game_installed(dir) ? 0 : 1;
}

// --report TEXT [--dir DIR]: the Report an issue upload without a window (tests, support). Prints the result; exit 0 when the issue was opened.
int run_report_cli(const setup::Layout& l, const std::string& dir, const std::string& text, const std::string& step) {
    psp_report::Product pr;
    pr.name = "installer";
    pr.version = App::release_version(l.root);
    pr.files.push_back({"setup.log", (fs::path(dir.empty() ? "." : dir) / "setup.log").string(), 8u << 20});
    pr.space_dir = dir.empty() ? "." : dir;
    pr.save_dir = (fs::path(dir.empty() ? "." : dir) / "reports").string();
    psp_report::set_product(pr);
    psp_report::Params p;
    p.description = text + (step.empty() ? "" : "\n\nFailed: " + step);
    p.title = "Installer: " + text.substr(0, 70);
    p.include_dump = false;
    if (!step.empty()) p.extra.push_back({"failure", step});
    for (const auto& f : psp_report::preview(false)) std::printf("file: %s (%zu bytes)\n", f.name.c_str(), f.size);
    if (!psp_report::start(p)) return 1;
    while (!psp_report::take_finished()) SDL_Delay(50);
    const psp_report::Status st = psp_report::status();
    std::printf("%s\n%s\n%s\n", st.state == psp_report::Status::Done ? "DONE" : "FAILED", st.text.c_str(), st.issue_url.c_str());
    return st.state == psp_report::Status::Done ? 0 : 1;
}

}  // namespace

#ifdef _WIN32
#include <windows.h>
#include <cstdio>
// The wizard is a GUI-subsystem program (no console window when started from Explorer). When started from a terminal its
// --headless / --play output still goes there: attach to the parent console.
static void attach_parent_console() {
    auto redirected = [](DWORD h) { const DWORD t = GetFileType(GetStdHandle(h)); return t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE; };   // > file, | program: keep it
    const bool out = redirected(STD_OUTPUT_HANDLE), err = redirected(STD_ERROR_HANDLE);   // (before AttachConsole, which can replace them)
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f;
        if (!out) freopen_s(&f, "CONOUT$", "w", stdout);
        if (!err) freopen_s(&f, "CONOUT$", "w", stderr);
    }
}
#else
static void attach_parent_console() {}
#endif

// --import-saves FROM --dir DIR: copy the Dissidia 012 saves of FROM (a SAVEDATA folder) into DIR/ms0/PSP/SAVEDATA under
// the installed game's disc ID (and the first Dissidia's saves under their own folder names). Run by the install plan as a step; no window.
static int import_saves_cli(const std::string& from, const std::string& workdir) {
    namespace sm = psp_savemgr;
    const std::string target = sm::installed_disc_id(workdir);
    if (target.empty()) { std::fprintf(stderr, "error: cannot tell the installed game's disc ID in %s\n", workdir.c_str()); return 1; }
    const std::string dest = (fs::path(workdir) / "ms0" / "PSP" / "SAVEDATA").string();
    std::error_code ec;
    fs::create_directories(dest, ec);
    auto saves = sm::scan(from, true, true);   // + the first Dissidia's saves: 012's New Game "Transfer save data" reads them (kept as they are)
    std::printf("%zu save(s) in %s\n", saves.size(), from.c_str());
    int failed = 0;
    for (auto& s : saves) {
        std::string dn;
        std::string err = sm::copy_save(s, dest, s.d1 ? sm::d1_target_disc(s.disc) : target, false, &dn);
        if (err.rfind("already exists", 0) == 0) { std::printf("%s: already in the game, kept\n", s.name.c_str()); continue; }   // never replace progress made in the new install
        if (err.empty()) std::printf("%s -> %s\n", s.name.c_str(), dn.c_str());
        else { std::fprintf(stderr, "%s: %s\n", s.name.c_str(), err.c_str()); failed++; }
    }
    return failed ? 1 : 0;
}

// --import-dlc FROM --dir DIR: copy the DLC files (.edat) under FROM (a PSP/GAME/<id> folder) into DIR/mods as the mod Dissidia 012 DLC.
// Run by the install plan as a step; no window.
static int import_dlc_cli(const std::string& from, const std::string& workdir) {
    const dissidia_dlc::Result r = dissidia_dlc::import_folder(from, (fs::path(workdir) / "mods").string());
    std::printf("%s\n", r.text.c_str());
    return r.ok ? 0 : 1;
}

// --remove-old-releases --dir DIR: run by the plans as their last step, after a build; no window. Only for a game that was built from this release.
static int remove_old_releases_cli(const std::string& root, const std::string& workdir) {
    const setup::GameVersion g = setup::game_version(setup::find_layout(root), workdir);
    if (!g.known || g.old) { std::printf("the game in %s was not built from this release: nothing is removed\n", workdir.c_str()); return 0; }
    setup::remove_old_releases(root, workdir, [](const std::string& line) { std::printf("%s\n", line.c_str()); std::fflush(stdout); });
    return 0;
}

// --screenshots: every page and state as PNG, without a window (SDL's software renderer on a picture in memory).
static bool write_png(SDL_Surface* s, const std::string& path) {
    std::vector<unsigned char> rgb((size_t)s->w * (size_t)s->h * 3);
    for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) {
        const uint32_t p = ((const uint32_t*)((const char*)s->pixels + y * s->pitch))[x];
        unsigned char* o = &rgb[((size_t)y * (size_t)s->w + (size_t)x) * 3];
        o[0] = (unsigned char)(p >> 16); o[1] = (unsigned char)(p >> 8); o[2] = (unsigned char)p;
    }
    size_t n = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(rgb.data(), s->w, s->h, 3, &n, 1, MZ_FALSE);
    FILE* f = png ? std::fopen(path.c_str(), "wb") : nullptr;
    const bool ok = f && std::fwrite(png, 1, n, f) == n;
    if (f) std::fclose(f);
    mz_free(png);
    return ok;
}

static int run_screenshots(App& app, const std::string& out, std::vector<std::pair<int, int>> sizes, const std::string& only) {
    std::error_code ec;
    fs::create_directories(out + "/game", ec);
    { std::ofstream(out + "/game/features.ini") << "hd_textures=1\njp_audio=1\nd1_moves=1\nnt_models=1\nandroid=1\nsteam=1\n"; }
    fs::create_directories(out + "/browse/Dissidia 012 (Europe)", ec);
    for (const char* d : {"Music", "Saves", "A folder with a rather long name that does not end where one expects it to end, but goes on for a while"}) fs::create_directories(out + "/browse/" + d, ec);
    { std::ofstream(out + "/browse/Dissidia 012 (Europe).iso") << std::string(3000, ' '); std::ofstream(out + "/browse/Dissidia 012 undub.cso") << std::string(2000, ' '); }
    if (sizes.empty()) sizes = {{1280, 720}};
    app.layout.game_dir = out + "/game";
    app.layout_problem.clear();
    app.version_text = "v1.1.0";
    app.save_sources_scanned = true;
    app.v.still = true;
    int n = 0, bad = 0;
    SDL_Surface* surf = nullptr;
    std::string dir;
    auto shot = [&](const char* name, int sel = -1) {
        if (!only.empty() && std::string(name).find(only) == std::string::npos) return;
        app.refresh();
        if (sel >= 0) app.sel = sel;
        app.v.g.cut.clear();
        app.v.reveal();
        app.v.settle();
        app.v.render(app.cur, app.sel, 1000);
        for (const std::string& t : app.v.g.cut) { std::printf("cut text on %s/%s: %s\n", dir.c_str(), name, t.c_str()); bad++; }
        if (!write_png(surf, dir + "/" + name + ".png")) { std::printf("cannot write %s/%s.png\n", dir.c_str(), name); bad++; }
        n++;
    };
    const App::Dialog none;
    for (const auto& size : sizes) {
        surf = SDL_CreateRGBSurfaceWithFormat(0, size.first, size.second, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* r = surf ? SDL_CreateSoftwareRenderer(surf) : nullptr;
        app.v.renderer_gone();
        std::string err;
        if (!r || !app.v.g.init(r, &err)) { std::fprintf(stderr, "cannot draw: %s\n", err.c_str()); return 1; }
        dir = sizes.size() > 1 ? out + "/" + std::to_string(size.first) + "x" + std::to_string(size.second) : out;
        fs::create_directories(dir, ec);
        app.state = setup::State();
        app.workdir = "/home/player/Games/Dissidia012";
        app.iso = "/home/player/Downloads/Dissidia 012 (Europe).iso";
        app.opt = setup::Options();
        app.opt.steam = true;
        app.opt.set("hd_textures", "1");
        app.save_sources.clear();
        app.dlc_sources.clear();
        app.kind = "install";
        app.v.pad = false;
        app.upd = setup::UpdateInfo();
        app.check_state = App::NotChecked;
        app.rep_text.clear(); app.rep_status.clear(); app.rep_url.clear(); app.rep_sent = false; app.rep_failed_step.clear();
        app.disc_keys.clear(); app.disc_note.clear();
        app.logbuf.clear(); app.tail_lines.clear(); app.log_path.clear(); app.shortcut_note.clear(); app.notes_text.clear();
        app.launch_mode = false;

        app.go(Screen::Welcome); shot("01_home");
        app.layout_problem = "The release folder is not complete: toolchain/bin/python3 is missing. Unpack the whole download again.";
        app.go(Screen::Welcome); shot("01b_home_problem");
        app.layout_problem.clear();
        // an installed game: the files game_installed() looks for
        const std::string inst = out + "/Games/Dissidia012";
        fs::create_directories(fs::path(setup::game_binary(inst)).parent_path(), ec);
        { std::ofstream(setup::game_binary(inst)) << "x"; }
        app.state.workdir = inst;
        if (app.installed()) {
            app.check_state = App::Newest;
            app.go(Screen::Welcome); shot("02_installed");
            shot("02b_installed_focus", (int)app.cur.cards.size() - 6);
            shot("02c_installed_uninstall", (int)app.cur.cards.size() - 2);
            app.checking = true; app.go(Screen::Welcome); shot("02d_installed_checking"); app.checking = false;
            app.upd.available = true; app.upd.version = "0.1.41"; app.upd.current = "0.1.40"; app.upd.size = 88 << 20; app.upd.rebuild = true;
            app.check_state = App::Found;
            app.go(Screen::Welcome); shot("02e_installed_update");
            app.v.pad = true; app.go(Screen::Welcome); shot("02f_installed_controller"); app.v.pad = false;
        } else { std::printf("the installed pages are missing: %s is not taken for an install\n", inst.c_str()); bad++; }
        app.pick = Pick::Iso; app.go(Screen::PickInfo); shot("03_pick_info");
        app.go(Screen::Waiting); shot("03b_waiting");
        app.br.exts = {".iso", ".cso"};
        app.br.open(out + "/browse", false); app.go(Screen::PickIso); shot("03c_browser");
        app.br.open(out + "/browse/Music", false); app.go(Screen::PickIso); shot("03d_browser_empty");
        app.br.cur = "/home/player/PSP"; app.br.list.resize(1);
        for (int i = 1; i <= 60; i++) { Entry e; e.name = "Game " + std::to_string(i) + ".iso"; e.info = "1.4 GB"; app.br.list.push_back(e); }
        app.go(Screen::PickIso, "Game 31.iso"); shot("03e_browser_long");
        for (const setup::Extra& e : setup::extras()) if (e.desktop && !e.disc.key.empty()) { app.pick = Pick::Disc; app.pick_extra = e.key; app.go(Screen::PickInfo); shot(("04_pick_" + e.key).c_str()); }
        app.pick_extra = "d1_moves"; app.before_pick = Screen::Options;
        {
            App::Dialog d;
            d.key = "wrong"; d.title = "Wrong disc"; d.icon = ui::Icon::Warn; d.under = Screen::PickInfo;
            d.body = "This is Dissidia 012, DISSIDIA duodecim FINAL FANTASY (ULUS10566). The moves come from the first game: pick your Dissidia Final Fantasy (2008, USA, ULUS-10437) disc image instead.";
            d.cards = {App::button(ui::Icon::Folder, "Choose another file", nullptr, ui::Style::Primary), App::button(ui::Icon::Back, "Back", nullptr)};
            app.ask(d); shot("04b_wrong_disc");
        }
        app.pick = Pick::Iso;
        app.go(Screen::InstallDir); shot("05_folder");
        app.br.open(out + "/browse", true); app.pick = Pick::Dir; app.go(Screen::BrowseDir); shot("05b_folder_browser"); app.pick = Pick::Iso;
        app.field = ui::TextField(); app.field.max = 200; app.field.insert("/home/player/Games");
        app.go(Screen::TypePath); shot("05c_type_path");
        app.v.pad = true; app.go(Screen::TypePath); shot("05d_type_path_controller"); app.v.pad = false;
        const std::string keep = app.workdir;
        app.workdir = "/home/player/A place far away/with a long path/that has many parts/and still goes on/until nobody can read it/Dissidia012";
        app.go(Screen::InstallDir); shot("05e_folder_long");
        app.workdir = keep;
        app.go(Screen::Options); shot("06_options");
        for (int i = 0; i < (int)app.cur.cards.size(); i++) if (ui::View::can_focus(app.cur, i)) shot(("06_options_focus" + std::to_string(i)).c_str(), i);
        app.opt.set("jp_audio", "1"); app.opt.set("undub_iso", "/home/player/Downloads/Dissidia 012 undub (a very long file name that needs a cut).iso"); app.opt.set("texture_add", "1");
        app.save_sources.push_back({"PPSSPP", "/home/player/.config/ppsspp/PSP/SAVEDATA"}); app.save_counts["/home/player/.config/ppsspp/PSP/SAVEDATA"] = 12; app.opt.import_saves = "/home/player/.config/ppsspp/PSP/SAVEDATA";
        app.go(Screen::Options, "Import saves"); shot("06b_options_more");
        app.v.pad = true; app.go(Screen::Options, "Japanese voices (undub)"); shot("06c_options_controller"); app.v.pad = false;
        app.opt.set("hd_textures", "0"); app.go(Screen::Options); shot("06d_options_no_textures"); app.opt.set("hd_textures", "1");
        app.opt.set("nt_models", "1"); app.est_for = app.est_key(app.workdir); app.est_jobs = 5; app.est_setup = 60; app.est_gpu = true; app.fighters.clear();   // (no tool runs here)
        for (const char* f : {"Bartz", "Cecil", "Cloud", "Cloud of Darkness", "Emperor", "Exdeath", "Firion", "Gabranth", "Garland", "Golbez", "Jecht", "Kain", "Kefka", "Kuja", "Lightning", "Onion Knight", "Warrior of Light"})
            app.fighters.push_back({f, f, 80, app.fighters.size() % 4 != 1});
        app.go(Screen::Options, "Dissidia NT models and animations"); shot("06e_options_nt");
        app.go(Screen::Options, "Fighters"); shot("06f_options_fighters");
        app.opt.set("nt_animations_only", "1"); app.est_for = app.est_key(app.workdir); app.go(Screen::Options, "Animations only"); shot("06h_options_nt_animations"); app.opt.set("nt_animations_only", "0");
        app.go(Screen::Fighters, "Cloud"); shot("06g_fighters");
        app.opt.set("nt_models", "0");
        app.extras_mode = true; app.go(Screen::Options); shot("07_extras"); app.extras_mode = false;
        app.message("Extras", "Nothing needed to be added: the extras you chose are already in place.", Screen::Welcome); shot("07b_message");
        {
            App::Dialog d;
            d.key = "space"; d.title = "Not enough space"; d.icon = ui::Icon::Warn; d.mood = ui::Mood::Danger; d.under = Screen::Options;
            for (const auto& p : paragraphs(setup::space_problem(inst, setup::free_space(inst) + (3LL << 30), false))) d.body += (d.body.empty() ? "" : "\n\n") + p.second;
            d.cards = {App::button(ui::Icon::Folder, "Choose another folder", nullptr, ui::Style::Primary), App::button(ui::Icon::Back, "Back", nullptr)};
            app.ask(d); shot("07c_no_space");
        }

        app.plan = setup::plan_install(app.layout, app.iso, inst, app.opt);
        app.prog = setup::Progress();
        app.prog.stage = app.plan[0].label; app.prog.explain = app.plan[0].explain; app.prog.start_ms = now_ms() - 1000;
        app.step_ms.clear();
        app.go(Screen::Build, "Bigger log"); shot("08_build_start");
        app.prog.step = 1; app.prog.stage = "Compiling the game"; app.prog.fraction = app.plan[1].base + app.plan[1].weight * .47;
        app.prog.explain = "Turns the translated code into a program. This is the long part.";
        app.prog.start_ms = now_ms() - 7 * 60 * 1000 - 12000; app.prog.compile_i = 183; app.prog.compile_n = 474; app.prog.compile_start_ms = now_ms() - 4 * 60 * 1000;
        app.step_ms = {48000};
        app.logbuf.push("[psp-build] STEP 3/5 Compiling the game");
        app.logbuf.push("$ cmake --build build --parallel 18");
        for (int i = 100; i <= 183; i++) {
            if (i == 160) app.logbuf.push("generated/batch_0061.cpp:20414:9: warning: unused label 'L_0890A3C4' [-Wunused-label] and a line that is long enough to need a second row in the panel, whatever its width is");
            app.show_line("[" + std::to_string(i) + "/474] Building CXX object CMakeFiles/dissidia.dir/generated/batch_0" + std::to_string(i) + ".cpp.o");
        }
        app.building = true;
        app.go(Screen::Build, "Bigger log"); shot("08b_build");
        app.go(Screen::Log); shot("08c_log");
        app.go(Screen::Build); app.refresh(); app.ask_cancel(false); shot("08d_cancel");
        app.building = false;
        app.shortcut_note = "A menu entry was added. The game was added to your Steam library";
        app.go(Screen::Done); shot("09_done");
        const std::string shown = app.state.workdir;
        const std::vector<std::string> tail = {"[181/474] Building CXX object CMakeFiles/dissidia.dir/generated/batch_0181.cpp.o", "[182/474] Building CXX object CMakeFiles/dissidia.dir/generated/batch_0182.cpp.o", "generated/batch_0183.cpp:1:1: error: CacheCheckFailed",
                                               "error: unable to write: No space left on device", "[psp-build] ERROR compiling failed (exit code 1)"};
        auto failure = [&](const char* name, const char* error, int code = 1, bool cancelled = false, const char* stage = "Compiling the game") {
            setup::FailureCtx fc;
            fc.step = "Building the game"; fc.stage = stage; fc.workdir = keep; fc.error = error; fc.exit_code = code; fc.cancelled = cancelled;
            const setup::Failure f = setup::explain_failure(fc);
            app.fail_msg = f.text(); app.fail_title = f.title(); app.fail_kind = f.kind;
            app.tail_lines.assign(tail.begin(), tail.end());
            app.go(Screen::Failed); shot(name);
        };
        app.log_path = out + "/game/features.ini";   // a file to offer
        failure("10_failed_space", "compiling failed:\n/work/output/generated/batch_0000.cpp:1:1: error: CacheCheckFailed");
        failure("10b_failed_iso", "not a 2048-byte-sector ISO 9660 image (no 'CD001' at sector 16)", 1, false, "Reading your game file");
        failure("10c_failed_compile", "compiling failed: generated/batch_0070.cpp:1234:5: error: boom");
        failure("10d_failed_memory", "A step failed (exit code -1).", -1);
        failure("10e_cancelled", "The installation was cancelled.", 0, true);
        app.go(Screen::Failed, "View the log"); shot("10f_failed_focus");
        app.log_path.clear();
        app.go(Screen::Checking); shot("11_checking");
        app.launch_mode = true; app.go(Screen::Checking); shot("11b_launch_checking");
        app.work_eyebrow = "Dissidia 012"; app.work_title = "Starting the game"; app.work_body = "One moment."; app.go(Screen::Working); shot("11c_launch_starting");
        app.upd.available = true; app.upd.version = "0.1.41"; app.upd.current = "0.1.40"; app.upd.size = 88 << 20; app.upd.rebuild = true;
        app.notes_text = "# v0.1.41\n\xE2\x80\xA2 Online battles start faster.\n\xE2\x80\xA2 The settings menu keeps its place when you come back to it from a page further down, which it did not do before on wide screens.\n\xE2\x80\xA2 Fixed a crash in the arcade.\n"
                         "# v0.1.40\n\xE2\x80\xA2 The first version with the new installer.";
        app.go(Screen::UpdateAvail); shot("11d_launch_update");
        app.launch_mode = false;
        app.upd.parts = "installer"; app.upd.installer = "1.2.0"; app.notes_text.clear();
        app.go(Screen::UpdateAvail); shot("11e_update_installer");
        app.upd.parts.clear();
        app.message("Updates", "You have the newest version.", Screen::Welcome); shot("11f_newest");
        app.kind = "update"; app.shortcut_note.clear(); app.go(Screen::Done); shot("11g_updated"); app.kind = "install";
        app.disc_keys = {"d1_moves"}; app.go(Screen::DiscNeeded); shot("12_disc_needed");
        app.go(Screen::Report); shot("13_report_empty");
        app.rep_text = "The compile step stops at 40 percent and the window closes. I tried it three times, once with a different folder on another drive, and it always ends at the same file.";
        app.rep_failed_step = "Compiling the game: A step failed (exit code 1)";
        app.go(Screen::Report); shot("13b_report");
        app.rep_working = true; app.rep_status = "Uploading the report (45%)"; app.go(Screen::Report); shot("13c_report_sending"); app.rep_working = false;
        app.rep_status = "The report could not be sent: no connection. A copy is saved at /home/player/.local/share/psprecomp/setup/reports/report-20261222.zip"; app.go(Screen::Report); shot("13d_report_failed");
        app.rep_sent = true; app.rep_value = "Issue #144 opened"; app.rep_url = "https://github.com/schindlershadow/dissidia/issues/144"; app.go(Screen::Report); shot("13e_report_sent");
        app.field = ui::TextField(); app.field.placeholder = "The build stops at 40 percent..."; app.go(Screen::ReportText); shot("13f_report_text_empty");
        app.field.insert(app.rep_text); app.go(Screen::ReportText); shot("13g_report_text");
        app.v.pad = true; app.field.shift = true; app.go(Screen::ReportText); shot("13h_report_text_controller"); app.v.pad = false;
        app.marker_path = out + "/game/install.running"; app.kind = "install"; app.marker(true); app.go(Screen::Welcome); app.ask_interrupted(); shot("14_interrupted"); app.marker_path.clear();
        app.go(Screen::Welcome); app.ask_reset(); shot("15_reset");
        app.old_game = {true, true, "0.1.39", "0.1.40"}; app.go(Screen::Welcome); app.show_build_again(); shot("15b_build_again");
        app.go(Screen::UninstallConfirm); shot("16_uninstall");
        app.v.mini = true; app.v.renderer_gone();
        SDL_DestroyRenderer(r);
        SDL_FreeSurface(surf);
        surf = SDL_CreateRGBSurfaceWithFormat(0, 1120, 340, 32, SDL_PIXELFORMAT_ARGB8888);   // the first-start window, at 200 %
        r = surf ? SDL_CreateSoftwareRenderer(surf) : nullptr;
        if (r && app.v.g.init(r, &err)) shot("17_unpacking"); else bad++;
        app.v.mini = false;
        app.v.renderer_gone();
        SDL_DestroyRenderer(r);
        SDL_FreeSurface(surf);
    }
    for (const char* d : {"/game", "/browse", "/Games"}) fs::remove_all(out + d, ec);
    std::printf("%d screenshots in %s\n", n, out.c_str());
    if (bad) std::printf("%d problems\n", bad);
    return bad ? 1 : 0;
}

// ---- windows and renderers ----
static void set_icon(SDL_Window* win) {
    if (SDL_Surface* ic = SDL_CreateRGBSurfaceWithFormatFrom((void*)k_app_icon_rgba, k_app_icon_w, k_app_icon_h, 32, k_app_icon_w * 4, SDL_PIXELFORMAT_RGBA32)) {
        SDL_SetWindowIcon(win, ic);
        SDL_FreeSurface(ic);
    }
}
// Before SDL_Init: real pixels on scaled displays, and Wayland when there is one (as the game does, runtime/src/psp_event_loop.cpp).
static void video_hints() {
#ifdef _WIN32
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_SCALING, "1");
#elif !defined(__APPLE__)
    if (std::getenv("WAYLAND_DISPLAY") && !std::getenv("SDL_VIDEODRIVER") && !std::getenv("GAMESCOPE_WAYLAND_DISPLAY")) SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland,x11");
#endif
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");   // the click that focuses the window also acts
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
}
// An accelerated renderer, else SDL's software one. A driver can also crash the program: `try_file` exists from here until the first
// pictures are on screen (renderer_works), so a start that finds it uses the software renderer, for a week. SDL_RENDER_DRIVER=software forces it.
static SDL_Renderer* make_renderer(SDL_Window* win, const std::string& try_file) {
    std::error_code ec;
    const char* forced = SDL_getenv("SDL_RENDER_DRIVER");
    const bool crashed = fs::exists(try_file, ec) && fs::file_time_type::clock::now() - fs::last_write_time(try_file, ec) < std::chrono::hours(24 * 7);
    SDL_Renderer* r = nullptr;
    if (forced) r = SDL_CreateRenderer(win, -1, std::strcmp(forced, "software") ? SDL_RENDERER_PRESENTVSYNC : SDL_RENDERER_SOFTWARE);
    else if (!crashed) {
        { std::ofstream(try_file) << "starting\n"; }
        r = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        SDL_RendererInfo info;
        if (r && SDL_GetRendererInfo(r, &info) == 0 && std::strncmp(info.name, "opengl", 6) == 0) {   // OpenGL without a GPU (llvmpipe) is slower than SDL's own and keeps every core busy
            typedef const unsigned char* (SDLCALL * GetString)(unsigned);
            const GetString get = (GetString)SDL_GL_GetProcAddress("glGetString");
            const char* gpu = get ? (const char*)get(0x1F01 /* GL_RENDERER */) : nullptr;
            const std::string g = gpu ? lower(gpu) : "";
            for (const char* soft : {"llvmpipe", "softpipe", "swrast", "swiftshader", "software", "gdi generic"})
                if (r && g.find(soft) != std::string::npos) { SDL_DestroyRenderer(r); r = nullptr; }
        }
    }
    if (!r) {
        if (!crashed) fs::remove(try_file, ec);   // no GPU, but no crash either: look again next time
        r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    }
    return r;
}
static void renderer_works(const std::string& try_file, bool software) {
    std::error_code ec;
    if (!software) fs::remove(try_file, ec);
}
static bool system_wants_no_motion() {
#ifdef _WIN32
    BOOL on = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) && !on;
#else
    return false;
#endif
}
static std::string pref_dir() {
    char* p = SDL_GetPrefPath("psprecomp", "setup");
    const std::string s = p ? p : "./";
    SDL_free(p);
    return s;
}

// Unpacks the bundled release, with a small window that shows how far it is.
static std::string unpack_payload_with_window(const std::filesystem::path& exe, const setup::Payload& pl,
                                              const std::filesystem::path& dest, bool quiet) {
    if (std::filesystem::exists(dest / ".payload-ok")) return "";
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    ui::View view;
    video_hints();
    const std::string try_file = pref_dir() + "render.try";
    if (!quiet && SDL_Init(SDL_INIT_VIDEO) == 0) {
        win = SDL_CreateWindow("Dissidia 012 Recompiled", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 560, 170, SDL_WINDOW_ALLOW_HIGHDPI);
        if (win) {
            set_icon(win);
            ren = make_renderer(win, try_file);
            std::string e;
            if (ren && !view.g.init(ren, &e)) { SDL_DestroyRenderer(ren); ren = nullptr; }
            view.still = view.g.software;
        }
    }
    int last = -1, frames = 0;
    int64_t drawn = 0;
    std::string err = setup::extract_payload(exe, pl, dest, [&](double f) {
        const int pct = (int)(f * 100);
        const int64_t t = now_ms();
        if (quiet && pct != last) { std::fprintf(stderr, "\runpacking %d%%", pct); if (pct == 100) std::fprintf(stderr, "\n"); }
        if (win && (pct != last || (!view.still && t - drawn >= 40))) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {}
            if (pct != last) SDL_SetWindowTitle(win, ("Dissidia 012 Recompiled: preparing " + std::to_string(pct) + "%").c_str());
            if (ren) {
                view.small_window("Preparing", "Unpacking the build tools. This happens once.", (float)f, (double)t);
                SDL_RenderPresent(ren);
                if (++frames == 3) renderer_works(try_file, view.g.software);
            }
            drawn = t;
        }
        last = pct;
        return true;
    });
    if (frames) renderer_works(try_file, view.g.software);
    view.renderer_gone();
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    return err;
}

int main(int argc, char** argv) {
    attach_parent_console();
#ifdef _WIN32
    SDL_setenv("PYTHONUTF8", "1", 0);   // the tools' output (release notes, paths) and the files they read are in the Windows code page otherwise
#endif
    std::string root, iso, dir, play_dir, shots, import_from, saves_from, import_dlc_from, dlc_from;
    std::vector<std::pair<int, int>> shot_sizes;
    std::string shot_only;
    bool autostart = false;
    bool headless = false, play = false, launch = false;
    std::string unpack_to, report_text, report_step, migrated_from, uninstall_mode;
    bool uninstall_cli = false, remove_old = false;
    std::vector<std::pair<std::string, std::string>> extras;
    std::vector<std::string> pass_args;   // this start's options, for the restart from a moved release folder
    for (int i = 1; i < argc; i++) pass_args.push_back(argv[i]);
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&](std::string& out) { if (i + 1 < argc) out = argv[++i]; };
        if (a == "--astc-check") {   // the Options page's check for the smaller texture pack (tests: run it on any PC)
            const setup::Extra* e = setup::find_extra("hd_astc");
            const std::string why = e ? setup::extra_problem(*e) : std::string("no such option");
            double ms = 0; std::string w2;
            psp_astc_selftest(&w2, &ms);
            char line[512];
            std::snprintf(line, sizeof line, "ASTC %s (decode %.1f ms per megapixel)\n", why.empty() ? "OK: the smaller texture pack is offered" : ("NOT OFFERED: " + why).c_str(), ms);
            std::fputs(line, stdout);
            if (i + 1 < argc) if (FILE* f = std::fopen(argv[i + 1], "w")) { std::fputs(line, f); std::fclose(f); }   // --astc-check FILE (Windows: no console)
            return why.empty() ? 0 : 1;
        }
        if (a == "--root") next(root);
        else if (a == "--iso") next(iso);
        else if (a == "--dir") next(dir);
        else if (a == "--import-saves") next(import_from);
        else if (a == "--saves") next(saves_from);
        else if (a == "--import-dlc") next(import_dlc_from);
        else if (a == "--dlc") next(dlc_from);
        else if (a == "--unpack") next(unpack_to);
        else if (a == "--migrated-from") next(migrated_from);
        else if (a == "--uninstall") { uninstall_cli = true; if (i + 1 < argc && argv[i + 1][0] != '-') uninstall_mode = argv[++i]; }   // keep-saves | export=DIR | all   // internal: started from the moved release folder; tidy the old one   // single-file release: unpack the bundled release folder there and exit
        else if (a == "--remove-old-releases") remove_old = true;
        else if (a == "--headless") headless = true;
        else if (a == "--autostart") autostart = true;   // test aid: with --iso and --dir, open the window straight on the install (as if Start installing was chosen)
        else if (a == "--extra" && i + 1 < argc) {
            const std::string kv = argv[++i];
            const size_t eq = kv.find('=');
            if (eq == std::string::npos || eq == 0) { std::fprintf(stderr, "--extra needs KEY=VALUE\n"); return 2; }
            extras.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
        }
        else if (a == "--report") next(report_text);
        else if (a == "--report-step") next(report_step);
        else if (a == "--launch") launch = true;
        else if (a == "--screenshots") next(shots);
        else if (a == "--shot-only") next(shot_only);
        else if (a == "--shot-size") {
            std::string z;
            int w = 0, h = 0;
            next(z);
            if (std::sscanf(z.c_str(), "%dx%d", &w, &h) != 2 || w < 320 || h < 180 || w > 7680 || h > 4320) { std::fprintf(stderr, "--shot-size needs WIDTHxHEIGHT\n"); return 2; }
            shot_sizes.push_back({w, h});
        }
        else if (a == "--play") { play = true; if (i + 1 < argc && argv[i + 1][0] != '-') play_dir = argv[++i]; }
        else { std::fprintf(stderr, "unknown option %s\n(see the header of setup_main.cpp)\n", a.c_str()); return 2; }
    }
    if (!import_from.empty()) {
        if (dir.empty()) { std::fprintf(stderr, "--import-saves needs --dir DIR\n"); return 2; }
        return import_saves_cli(import_from, dir);
    }
    if (!import_dlc_from.empty()) {
        if (dir.empty()) { std::fprintf(stderr, "--import-dlc needs --dir DIR\n"); return 2; }
        return import_dlc_cli(import_dlc_from, dir);
    }
    if (remove_old) {
        if (dir.empty()) { std::fprintf(stderr, "--remove-old-releases needs --dir DIR\n"); return 2; }
        return remove_old_releases_cli(root.empty() ? setup::self_exe().parent_path().string() : root, dir);
    }
    SDL_SetMainReady();
    // The install record (written by the wizard) is read early: once a game is installed, the release folder belongs in the
    // install folder (item: no work folder in the home folder). Older installs unpacked it to data_dir(): it is moved there
    // once, here, and the program restarts from the new place (see setup::move_release).
    char* early_pref = SDL_GetPrefPath("psprecomp", "setup");
    const setup::State early_state = setup::load_state(std::string(early_pref ? early_pref : "./") + "install.ini");
    if (early_pref) SDL_free(early_pref);
    auto installed_wd = [](const setup::State& st) {
        return !st.workdir.empty() && setup::game_installed(st.workdir) && !std::getenv("PSPRECOMP_SETUP_NO_RELOCATE");
    };
    // Single-file release: the release folder is appended to this program (payload.h); unpack it once, then run from there.
    if (root.empty() || !unpack_to.empty()) {
        setup::Payload pl;
        std::filesystem::path self = setup::self_exe();
        if (!self.empty() && setup::find_payload(self, pl)) {
            std::filesystem::path dest = unpack_to.empty() ? setup::data_dir() / ("v" + pl.version) : std::filesystem::path(unpack_to);
            if (unpack_to.empty() && installed_wd(early_state)) {
                // Installed already: the release folder lives in the install folder (<install>/setup/vX), not in the home folder.
                const std::filesystem::path home_copy = dest;
                dest = setup::release_home(early_state.workdir) / ("v" + pl.version);
                std::error_code mec;
                if (!setup::is_link(home_copy) && std::filesystem::exists(home_copy / ".payload-ok", mec) && setup::move_release(home_copy, dest).empty())
                    setup::finish_release_move(home_copy, dest);
            }
            std::string err = unpack_payload_with_window(self, pl, dest, headless || !unpack_to.empty());
            if (!err.empty()) {
                std::fprintf(stderr, "error: %s\n", err.c_str());
                if (unpack_to.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Dissidia 012 Recompiled", ("Could not unpack the setup files:\n" + err).c_str(), nullptr);
                return 1;
            }
            if (!unpack_to.empty()) { std::printf("unpacked to %s\n", dest.string().c_str()); return 0; }
            root = dest.string();
        } else if (!unpack_to.empty()) { std::fprintf(stderr, "this program has no bundled release (use the single-file download)\n"); return 2; }
    }
    if (root.empty()) {
        char* base = SDL_GetBasePath();
        root = base ? base : ".";
        SDL_free(base);
        while (root.size() > 1 && (root.back() == '/' || root.back() == '\\')) root.pop_back();
    }
    // Started from the path of an earlier version (a Steam entry): its files are gone, go on with the release that took over (payload.h).
    if (const std::filesystem::path now = setup::moved_release(root); !now.empty()) {
        std::vector<std::string> av{(now / setup::self_exe().filename()).string()};
        av.insert(av.end(), pass_args.begin(), pass_args.end());
        std::string serr;
        const bool window = report_text.empty() && !uninstall_cli && !headless && !play && shots.empty();   // the others answer on this console
        if (window && setup::spawn_detached(av, {}, now.string(), &serr)) return 0;
        root = now.string();
    }
    if (!migrated_from.empty()) setup::finish_release_move(migrated_from, root);
    else if (unpack_to.empty() && !headless && installed_wd(early_state) && setup::under_data_dir(root) &&
             std::filesystem::exists(std::filesystem::path(root) / "release.json")) {
        const std::filesystem::path self = setup::self_exe(), old_root = std::filesystem::weakly_canonical(root);
        const std::filesystem::path new_root = setup::release_home(early_state.workdir) / old_root.filename();
        std::error_code rec;
        const std::filesystem::path rel = std::filesystem::relative(self, old_root, rec);
        const std::string merr = (rec || rel.empty() || *rel.begin() == "..") ? std::string("not run from the release folder") : setup::move_release(old_root, new_root);
        if (merr.empty()) {
            std::vector<std::string> av{(new_root / rel).string()};
            for (const std::string& a : pass_args) av.push_back(a);
            av.push_back("--migrated-from");
            av.push_back(old_root.string());
            std::string serr;
            if (setup::spawn_detached(av, {}, new_root.string(), &serr)) return 0;
            std::fprintf(stderr, "cannot restart from %s: %s\n", new_root.string().c_str(), serr.c_str());
            setup::finish_release_move(old_root, new_root);   // run on from the link
        } else std::fprintf(stderr, "release folder stays in %s: %s\n", old_root.string().c_str(), merr.c_str());
    }
    setup::Layout layout = setup::find_layout(root);

    char* pref = SDL_GetPrefPath("psprecomp", "setup");
    std::string state_file = std::string(pref ? pref : "./") + "install.ini";
    const std::string pref2 = pref ? pref : "./";
    if (pref) SDL_free(pref);
    setup::State state = setup::load_state(state_file);

    if (!report_text.empty()) return run_report_cli(layout, dir, report_text, report_step);
    if (uninstall_cli) {   // --uninstall [keep-saves | export=DIR | all] [--dir DIR] (default keep-saves; prints what was removed)
        setup::UninstallOptions uo;
        uo.keep_saves = uninstall_mode.empty() || uninstall_mode == "keep-saves";
        if (uninstall_mode.rfind("export=", 0) == 0) uo.export_saves_to = uninstall_mode.substr(7);
        else if (!uo.keep_saves && uninstall_mode != "all") { std::fprintf(stderr, "--uninstall takes keep-saves, export=DIR or all\n"); return 2; }
        const std::string wd = dir.empty() ? state.workdir : dir;
        const setup::UninstallResult ur = setup::uninstall(layout, wd, uo);
        if (!ur.error.empty()) { std::fprintf(stderr, "error: %s\n", ur.error.c_str()); return 1; }
        for (const auto& f : ur.removed) std::printf("removed %s\n", f.c_str());
        for (const auto& f : ur.later) std::printf("removed after exit %s\n", f.c_str());
        for (const auto& f : ur.failed) std::printf("FAILED %s\n", f.c_str());
        if (!ur.kept.empty()) std::printf("kept %s\n", ur.kept.c_str());
        if (!ur.exported.empty()) std::printf("saves exported to %s\n", ur.exported.c_str());
        return ur.failed.empty() ? 0 : 1;
    }
    if (headless) {
        if (iso.empty() || dir.empty()) { std::fprintf(stderr, "--headless needs --iso FILE and --dir DIR\n"); return 2; }
        return run_headless(layout, iso, dir, saves_from, dlc_from, extras);
    }
    if (play) {
        std::string wd = play_dir.empty() ? state.workdir : play_dir;
        std::string err;
        if (wd.empty() || !setup::game_installed(wd)) { std::fprintf(stderr, "no installed game found%s\n", wd.empty() ? "" : (" in " + wd).c_str()); return 1; }
        if (const setup::GameVersion g = setup::game_version(layout, wd); g.old)
            std::fprintf(stderr, "note: this game was built from %s, not from this release (version %s): start the installer to build it again\n",
                         g.game.empty() ? "an earlier version" : ("version " + g.game).c_str(), g.release.c_str());
        setup::migrate_included_mods(layout, wd, state.iso);
        return setup::launch_game(wd, &err) ? 0 : (std::fprintf(stderr, "%s\n", err.c_str()), 1);
    }

    video_hints();
    if (!shots.empty()) SDL_SetHint(SDL_HINT_VIDEODRIVER, "dummy");   // no window
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (shots.empty() && !state.workdir.empty() && setup::game_installed(state.workdir)) {
        std::string where, serr;   // installs from before the menu entry existed get one at the next start
        setup::create_shortcut(state.workdir, layout.root, &where, &serr);
    }
    App app;
    app.layout = layout;
    app.layout_problem = layout.problem();
    if (app.layout_problem.empty() && shots.empty()) {
        // Extras that depend on a third-party download (none right now) are offered only while it is there as checked
        // (setup/extras.h check_url): fetch_textures.py --check-source answers; started now so the Options page finds the answer ready.
        setup::set_source_checker([layout](const setup::Extra& e) {
            setup::Proc p;
            if (!p.start({layout.python, (fs::path(layout.game_dir) / "tools/fetch_textures.py").string(), "--check-source", e.check_url, e.check_sha256},
                         {{"PYTHONUNBUFFERED", "1"}}, ""))
                return std::string("the check could not run: ") + p.error();
            std::string line, why = "the check gave no answer";
            const auto t0 = std::chrono::steady_clock::now();
            while (p.busy()) {
                while (p.read_line(line))
                    if (line.rfind("SOURCE ", 0) == 0) why = line == "SOURCE OK" ? "" : line.substr(line.rfind("SOURCE BAD ", 0) == 0 ? 11 : 7);
                if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(25)) { p.kill(); return std::string("the check timed out"); }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            while (p.read_line(line))
                if (line.rfind("SOURCE ", 0) == 0) why = line == "SOURCE OK" ? "" : line.substr(line.rfind("SOURCE BAD ", 0) == 0 ? 11 : 7);
            return why;
        });
        std::thread([] {
            for (const setup::Extra& e : setup::extras())
                if (!e.check_url.empty()) setup::extra_problem(e);
        }).detach();
    }
    app.state = state;
    app.state_file = state_file;
    app.workdir = state.workdir;
    app.iso = state.iso;
    app.opt = state.options;
    app.had_android = state.options.android;
    if (!kShowAndroid) app.opt.android = app.state.options.android = false;   // no switch on screen: do not build it unseen (install.ini keeps the choice)
    if (state.workdir.empty()) app.opt.steam = true;   // Add to Steam starts switched on
    app.launch_mode = launch;
    app.version_text = "v" + App::release_version(layout.root);
    app.v.g.software = false;
    app.ui_file = pref2 + "ui.ini";
    {
        std::ifstream f(app.ui_file);
        std::string l;
        app.reduced = std::getline(f, l) ? l == "motion=0" : system_wants_no_motion();
    }
    if (!shots.empty()) { const int rc = run_screenshots(app, shots, shot_sizes, shot_only); SDL_Quit(); return rc; }
    app.marker_path = pref2 + "install.running";

    // two thirds of the screen, 16:9, at least 1280x720 where that fits
    SDL_Rect area{0, 0, 1280, 800};
    SDL_GetDisplayUsableBounds(0, &area);
    const int most_w = std::max(640, area.w - 32), most_h = std::max(360, area.h - 64);
    int w = std::max(1280, area.w * 2 / 3);
    w = std::min(w, std::min(most_w, most_h * 16 / 9));
    app.win = SDL_CreateWindow("Dissidia 012 Recompiled", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, w * 9 / 16, SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!app.win) { std::fprintf(stderr, "cannot create a window: %s\n", SDL_GetError()); return 1; }
    SDL_SetWindowMinimumSize(app.win, std::min(960, w), std::min(540, w * 9 / 16));
    set_icon(app.win);
    const std::string try_file = pref2 + "render.try";
    std::string gerr;
    app.ren = make_renderer(app.win, try_file);
    if (app.ren && !app.v.g.init(app.ren, &gerr)) { SDL_DestroyRenderer(app.ren); app.ren = SDL_CreateRenderer(app.win, -1, SDL_RENDERER_SOFTWARE); if (app.ren && !app.v.g.init(app.ren, &gerr)) app.ren = nullptr; }
    if (!app.ren) {
        const std::string why = "Cannot draw the window: " + (gerr.empty() ? std::string(SDL_GetError()) : gerr);
        std::fprintf(stderr, "%s\n", why.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Dissidia 012 Recompiled", why.c_str(), nullptr);
        return 1;
    }
    app.v.still = app.reduced || app.v.g.software;
    app.try_file = try_file;
    { SDL_RendererInfo info; if (SDL_GetRendererInfo(app.ren, &info) == 0) std::fprintf(stderr, "[setup] drawing with %s\n", info.name); }
    if (autostart && !iso.empty() && !dir.empty()) { app.iso = iso; app.workdir = dir; app.start_install_or_ask(); }
    else if (fs::exists(app.marker_path) && app.layout_problem.empty()) app.ask_interrupted();
    else { app.start_checks(); if (!launch) app.ask_build(); }

    app.loop();
    renderer_works(try_file, app.v.g.software);   // a normal end is no driver crash, also when the window never showed (--launch without an update)

    if (app.building) app.proc.kill();   // the marker stays: the next start offers to go on
    app.drop_dialogs();
    if (app.dialogs_pending()) {
        // A native dialog is still open. Destroying a pfd dialog waits for it to close, so leave without running destructors.
        for (int i = 0; i < 25 && !app.dlg_graveyard.empty(); i++) { app.reap_dialogs(); SDL_Delay(20); }
        if (!app.dlg_graveyard.empty()) { std::fflush(nullptr); std::_Exit(0); }
    }
    app.v.renderer_gone();
    SDL_DestroyRenderer(app.ren);
    SDL_DestroyWindow(app.win);
    SDL_Quit();
    return 0;
}

#ifdef _WIN32
// GUI subsystem entry (SDL_MAIN_HANDLED keeps our own main()).
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return main(__argc, __argv); }
#endif

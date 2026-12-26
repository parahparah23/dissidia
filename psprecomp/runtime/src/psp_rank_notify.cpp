#include "psp_env_gen.h"
#include "psp_rank_notify.h"
#include "psp_platform.h"
#include "psp_spectate_cfg.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#include <spawn.h>
extern char** environ;
#endif
#ifdef __ANDROID__
#include <jni.h>
#include <SDL.h>
#endif

namespace fs = std::filesystem;
namespace {
std::mutex g_mu; std::string g_status; bool g_started = false;
std::string settings_path() { const char* p = std::getenv("PSPRECOMP_SETTINGS"); return p && *p ? p : "settings.ini"; }
std::string settings_dir() { const fs::path p(settings_path()); return p.has_parent_path() ? p.parent_path().string() : std::string("."); }
std::string alive_path() { return settings_dir() + "/rank_game_alive"; }
bool env_on(const char* n) { const char* e = std::getenv(n); return e && *e && *e != '0'; }
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string exe_path() {
#ifdef _WIN32
    char b[MAX_PATH]; const DWORD n = GetModuleFileNameA(nullptr, b, MAX_PATH); return std::string(b, n);
#else
    std::error_code ec; const fs::path p = fs::read_symlink("/proc/self/exe", ec); return ec ? "" : p.string();
#endif
}
std::string abs_settings() { std::error_code ec; return fs::absolute(fs::path(settings_path()), ec).string(); }

#ifndef _WIN32
int run(const std::vector<std::string>& a, bool quiet = true) {   // fork/exec without a shell; exit status, -1 = not started
    std::vector<char*> v; for (const auto& s : a) v.push_back(const_cast<char*>(s.c_str())); v.push_back(nullptr);
    pid_t pid; posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    if (quiet) { posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", 1, 0); posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", 1, 0); }
    const int rc = posix_spawnp(&pid, v[0], &fa, nullptr, v.data(), environ); posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) return -1; int st = 0; waitpid(pid, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
#endif

// ---------------------------------------------------------------------------------------------------------------- native notification (helper)
std::string notice_title(const psp_spectate_cfg::RankInfo& r) { return r.new_top3 ? "Dissidia 012: Top 3!" : r.kind == "down" ? "Dissidia 012: rank down" : "Dissidia 012: rank up!"; }
std::string notice_body(const psp_spectate_cfg::RankInfo& r) {
    const std::string was = r.old_rank > 0 ? " (was " + std::to_string(r.old_rank) + ")" : "";
    if (r.new_top3) return "You reached place " + std::to_string(r.new_rank) + was;
    return "You are now rank " + std::to_string(r.new_rank) + was;
}
bool show_native(const std::string& title, const std::string& body) {
#ifdef _WIN32
    // a toast through WinRT from PowerShell (the AppUserModelId of PowerShell itself: no shortcut needed)
    const std::string ps = "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType=WindowsRuntime] > $null;"
        "$x=[Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent([Windows.UI.Notifications.ToastTemplateType]::ToastText02);"
        "$t=$x.GetElementsByTagName('text');$t.Item(0).AppendChild($x.CreateTextNode('" + title + "'))>$null;$t.Item(1).AppendChild($x.CreateTextNode('" + body + "'))>$null;"
        "$n=[Windows.UI.Notifications.ToastNotification]::new($x);"
        "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\WindowsPowerShell\\v1.0\\powershell.exe').Show($n)";
    const std::string cmd = "powershell.exe -NoProfile -NonInteractive -WindowStyle Hidden -Command \"" + ps + "\"";
    STARTUPINFOA si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; PROCESS_INFORMATION pi{};
    std::string c = cmd; if (!CreateProcessA(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 15000); DWORD ec = 1; GetExitCodeProcess(pi.hProcess, &ec); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); return ec == 0;
#else
    if (run({"timeout", "20", "notify-send", "-a", "Dissidia 012", "-i", "applications-games", title, body}) == 0) return true;
    return run({"timeout", "20", "gdbus", "call", "--session", "--dest", "org.freedesktop.Notifications", "--object-path", "/org/freedesktop/Notifications", "--method",
                "org.freedesktop.Notifications.Notify", "Dissidia 012", "0", "", title, body, "[]", "{}", "8000"}) == 0;
#endif
}
}  // namespace

int psp_rank_helper_main(int argc, char** argv) {
    std::string base, settings;
    for (int i = 2; i + 1 < argc; i++) { if (!std::strcmp(argv[i], "--base")) base = argv[i + 1]; else if (!std::strcmp(argv[i], "--settings")) settings = argv[i + 1]; }
    if (!settings.empty()) psp_plat::setenv_("PSPRECOMP_SETTINGS", settings.c_str());
    if (!base.empty()) psp_plat::setenv_("PSPRECOMP_SPECTATE_HTTP", base.c_str());
    struct stat sb;   // the game itself is running: it shows the news in the game
    if (stat(alive_path().c_str(), &sb) == 0 && difftime(time(nullptr), sb.st_mtime) < 90 && !env_on("PSPRECOMP_TEST_RANK")) { std::fprintf(stderr, "[RANKBG] game running: nothing to do\n"); return 0; }
    psp_spectate_cfg::RankInfo r;
    if (const char* e = std::getenv("PSPRECOMP_TEST_RANK")) {   // test: a faked answer, no key, no network
        char k[16] = {}; int a = 0, b = 0; if (std::sscanf(e, "%15[a-z0-9]:%d:%d", k, &a, &b) != 3) return 2;
        r.ok = r.has_event = r.notify = true; r.kind = !std::strcmp(k, "down") ? "down" : a == 0 ? "ranked" : "up"; r.old_rank = a; r.new_rank = b; r.new_top3 = r.kind != "down" && b >= 1 && b <= 3;
    } else {
        const std::string b2 = psp_spectate_cfg::http_base(); const psp_spectate_cfg::Key k = psp_spectate_cfg::key();
        if (b2.empty() || !k.have || !k.registered) { std::fprintf(stderr, "[RANKBG] no spectator identity: nothing to do\n"); return 0; }
        std::string err; if (!psp_spectate_cfg::rank_poll(b2, k, &r, &err)) { std::fprintf(stderr, "[RANKBG] not reached: %s\n", err.c_str()); return 1; }
        if (r.has_event) psp_spectate_cfg::rank_ack(b2, k, r.seq);   // (the server keeps the event until acknowledged: told or filtered, it is done)
    }
    if (!r.has_event || !r.notify) { std::fprintf(stderr, "[RANKBG] rank %d, nothing to tell\n", r.rank); return 0; }
    const bool ok = show_native(notice_title(r), notice_body(r));
    std::fprintf(stderr, "[RANKBG] %s %d -> %d: notification %s\n", r.kind.c_str(), r.old_rank, r.new_rank, ok ? "shown" : "FAILED (no notification service?)");
    return ok ? 0 : 3;
}

// ----------------------------------------------------------------------------------------------------------------------- the game side
bool psp_rank_bg_on() { return env_on("PSPRECOMP_SPECTATE_BG") || [] { std::lock_guard<std::mutex> l(g_mu); return g_status == "on"; }(); }
std::string psp_rank_bg_status() { std::lock_guard<std::mutex> l(g_mu); return g_status == "on" ? "" : g_status; }

#ifdef __ANDROID__
namespace {
// org.psprecomp.game.RankJob (android/game_java): static methods through the activity's class loader (like FilePicker)
jclass rank_class(JNIEnv* env) {
    static jclass cls = nullptr; if (cls) return cls;
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity()); if (!act) return nullptr;
    jclass ac = env->GetObjectClass(act); jmethodID gcl = env->GetMethodID(ac, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = gcl ? env->CallObjectMethod(act, gcl) : nullptr; if (env->ExceptionCheck()) env->ExceptionClear();
    if (loader) {
        jclass lc = env->FindClass("java/lang/ClassLoader"); jmethodID load = env->GetMethodID(lc, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
        jstring n = env->NewStringUTF("org.psprecomp.game.RankJob"); jobject c = env->CallObjectMethod(loader, load, n);
        if (env->ExceptionCheck()) env->ExceptionClear(); else if (c) { cls = static_cast<jclass>(env->NewGlobalRef(c)); env->DeleteLocalRef(c); }
        env->DeleteLocalRef(n); env->DeleteLocalRef(lc); env->DeleteLocalRef(loader);
    }
    env->DeleteLocalRef(ac); env->DeleteLocalRef(act); return cls;
}
std::string java_call(const char* method, const std::string& a, const std::string& b, bool flag) {   // static String m(String, String, boolean)
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv()); jclass c = env ? rank_class(env) : nullptr; if (!c) return "this APK has no rank job (older build)";
    jmethodID m = env->GetStaticMethodID(c, method, "(Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/String;");
    if (!m) { env->ExceptionClear(); return "RankJob." + std::string(method) + " is missing"; }
    jstring ja = env->NewStringUTF(a.c_str()), jb = env->NewStringUTF(b.c_str());
    jstring r = static_cast<jstring>(env->CallStaticObjectMethod(c, m, ja, jb, flag ? JNI_TRUE : JNI_FALSE));
    env->DeleteLocalRef(ja); env->DeleteLocalRef(jb);
    if (env->ExceptionCheck()) { env->ExceptionClear(); return "the rank job failed"; }
    std::string out; if (r) { const char* s = env->GetStringUTFChars(r, nullptr); if (s) { out = s; env->ReleaseStringUTFChars(r, s); } env->DeleteLocalRef(r); }
    return out;
}
}
#endif

std::string psp_rank_bg_set(bool on) {
    std::string st;
    const bool active = on && psp_spectate_cfg::rank_mode() != 2;
    const std::string exe = exe_path(), base = psp_spectate_cfg::http_base(), settings = abs_settings();
#if defined(__ANDROID__)
    // ask for the notification permission once (Android 13+), then (un)schedule the periodic job; it also runs once soon
    if (active) { const std::string p = java_call("requestPermission", "", "", false); if (p != "ok" && !p.empty()) st = p; }
    const std::string r = java_call("setEnabled", base, fs::path(settings).parent_path().string(), active); if (r != "ok" && !r.empty()) st = r;
#elif defined(_WIN32)
    if (active) {
        const std::string tr = "\\\"" + exe + "\\\" --rank-poll --base " + base + " --settings \\\"" + settings + "\\\"";
        const std::string cmd = "schtasks /Create /F /TN DissidiaRankNotify /SC MINUTE /MO 20 /TR \"" + tr + "\" >NUL 2>&1";
        if (std::system(cmd.c_str()) != 0) st = "could not create the scheduled task";
    } else std::system("schtasks /Delete /F /TN DissidiaRankNotify >NUL 2>&1");
#else
    const char* h = std::getenv("HOME"); const std::string home = h ? h : "";
    const std::string unit = std::getenv("XDG_CONFIG_HOME") && *std::getenv("XDG_CONFIG_HOME") ? std::getenv("XDG_CONFIG_HOME") : home + "/.config";
    const fs::path sd = fs::path(unit) / "systemd/user", ad = fs::path(unit) / "autostart";
    std::error_code ec;
    if (active) {
        if (exe.empty() || home.empty()) st = "cannot find the game's path";
        else {
            const std::string cmd = "\"" + exe + "\" --rank-poll --base " + base + " --settings \"" + settings + "\"";
            fs::create_directories(sd, ec);
            { FILE* f = std::fopen((sd / "dissidia-rank.service").string().c_str(), "w"); if (f) { std::fprintf(f, "[Unit]\nDescription=Dissidia 012 rank notifications (one poll)\n\n[Service]\nType=oneshot\nExecStart=%s\n", cmd.c_str()); std::fclose(f); } }
            { FILE* f = std::fopen((sd / "dissidia-rank.timer").string().c_str(), "w"); if (f) { std::fprintf(f, "[Unit]\nDescription=Dissidia 012 rank notifications\n\n[Timer]\nOnStartupSec=2min\nOnUnitActiveSec=20min\nRandomizedDelaySec=60\n\n[Install]\nWantedBy=timers.target\n"); std::fclose(f); } }
            const bool sys_ok = run({"systemctl", "--user", "daemon-reload"}) == 0 && run({"systemctl", "--user", "enable", "--now", "dissidia-rank.timer"}) == 0;
            fs::remove(ad / "dissidia-rank.desktop", ec);   // older builds' autostart loop: never a resident process
            if (!sys_ok) st = "needs a systemd user session (no background process is used)";
        }
    } else {
        run({"systemctl", "--user", "disable", "--now", "dissidia-rank.timer"});
        fs::remove(sd / "dissidia-rank.timer", ec); fs::remove(sd / "dissidia-rank.service", ec); fs::remove(ad / "dissidia-rank.desktop", ec);
        run({"systemctl", "--user", "daemon-reload"});
    }
#endif
    std::lock_guard<std::mutex> l(g_mu); g_status = st.empty() ? (on ? "on" : "") : st; return st;
}
void psp_rank_bg_refresh() { if (psp_rank_bg_on()) psp_rank_bg_set(true); }

void psp_rank_alive_tick() {
    static int64_t last = -1000000;
    const int64_t t = now_ms();
    if (!g_started) {
        g_started = true;
        if (env_on("PSPRECOMP_SPECTATE_BG") && !env_on("PSPRECOMP_NO_SAVE")) { std::lock_guard<std::mutex> l(g_mu); g_status = "on"; }
        if (env_on("PSPRECOMP_SPECTATE_BG") || env_on("PSPRECOMP_TEST_RANK_BG")) psp_rank_bg_set(true);   // refresh the helper's path / server after an update
    }
    if (t - last < 30000) return; last = t;
    if (std::getenv("PSPRECOMP_NO_SAVE")) return;
    if (FILE* f = std::fopen(alive_path().c_str(), "wb")) { std::fputs("1", f); std::fclose(f); }
}

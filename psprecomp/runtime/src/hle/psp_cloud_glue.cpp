#include "psp_cloud_glue.h"

#include "psp_cloud_service.h"
#include "psp_startup.h"
#include "psp_savebackup.h"
#include "psp_savemgr.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>

namespace svc = psp_cloud_svc;
namespace fs = std::filesystem;

extern "C" const char* psp_savedata_namespace();   // psp_hle_utility.cpp

namespace {
std::atomic<bool> g_on{false};
std::mutex g_env_mu;

psp_saves::Env g_env;   // folders, filled at boot
bool disabled() {
    const char* e = std::getenv("PSPRECOMP_CLOUD");
    return e && e[0] == '0';
}
}  // namespace

void psp_cloud_glue_boot(const std::string& disc0_dir, const std::string& ms0_dir) {
    if (const char* ns = std::getenv("PSPRECOMP_NO_SAVE"); ns && ns[0] && ns[0] != '0') { std::fprintf(stderr, "[CLOUD] off, no daily backup (PSPRECOMP_NO_SAVE: the save data is never written)\n"); return; }
    {   // the day's backup, before a start-up sync may download anything (psp_savebackup.h)
        const fs::path ms0 = fs::u8path(ms0_dir);
        std::error_code ec;
        std::lock_guard<std::mutex> lk(g_env_mu);
        g_env.saves_root = (ms0 / "PSP" / "SAVEDATA").u8string();
        g_env.backup_root = (ms0 / "PSP" / "SAVEDATA_BACKUP").u8string();
        g_env.game_dir = fs::weakly_canonical(ms0, ec).parent_path().u8string();
        g_env.scratch_dir = (fs::u8path(g_env.game_dir) / "savemgr_tmp").u8string();
        g_env.disc_id = psp_savemgr::installed_disc_id(fs::u8path(disc0_dir).parent_path().u8string());
        if (!psp_savemgr::valid_disc_id(g_env.disc_id)) g_env.disc_id.clear();
        psp_startup_mark("cloud boot: before the daily backup");
        if (psp_savebackup::daily((ms0 / "PSP" / "SAVEDATA").u8string(), (ms0 / "PSP" / "SAVEDATA_BACKUP").u8string()))
            std::fprintf(stderr, "[SAVEMGR] daily backup made\n");
        psp_startup_mark("cloud boot: daily backup done");
    }
    if (disabled()) { std::fprintf(stderr, "[CLOUD] disabled (PSPRECOMP_CLOUD=0)\n"); return; }
    svc::Paths p;
    const fs::path ms0 = fs::u8path(ms0_dir);
    std::error_code ec;
    p.workdir = fs::weakly_canonical(ms0, ec).parent_path().u8string();
    p.saves_root = (ms0 / "PSP" / "SAVEDATA").u8string();
    p.backup_root = (ms0 / "PSP" / "SAVEDATA_BACKUP").u8string();
    p.disc_id = psp_savemgr::installed_disc_id(fs::u8path(disc0_dir).parent_path().u8string());
    if (!psp_savemgr::valid_disc_id(p.disc_id)) p.disc_id.clear();
    svc::init(p);
    psp_startup_mark("cloud boot: service initialised");
    g_on = true;
    if (svc::configured()) {
        const svc::Config c = svc::config();
        std::fprintf(stderr, "[CLOUD] %s sync %s (disc %s)\n", svc::provider_name(c.provider), c.auto_sync ? "on" : "manual only",
                     p.disc_id.empty() ? "?" : p.disc_id.c_str());
        svc::startup_sync();
    }
}

bool psp_cloud_glue_dialog_begin(bool fresh) {
    using Clock = std::chrono::steady_clock;
    static bool waiting = false, gave_up = false;   // about the sync that runs now (guest threads run one at a time)
    static Clock::time_point since;
    if (!g_on) return true;
    if (!svc::dialog_should_wait()) waiting = gave_up = false;
    else if (fresh && !gave_up) {
        if (!waiting) { waiting = true; since = Clock::now(); }
        if (Clock::now() - since < std::chrono::seconds(20)) return false;
        gave_up = true;
        std::fprintf(stderr, "[CLOUD] a sync is still running after 20 s; the save dialog goes on\n");
    }
    return svc::files_gate().try_lock();
}

void psp_cloud_glue_dialog_end() {
    if (g_on) svc::files_gate().unlock();
}

void psp_cloud_glue_slot_used(const std::string& save_dir) {
    std::string disc, suffix;
    if (g_on && psp_savemgr::split_name(save_dir, &disc, &suffix) && psp_savemgr::is_dissidia012_save(disc, "")) svc::slot_used(suffix);
}

void psp_cloud_glue_after_save() {
    if (g_on) svc::after_save();
}

psp_saves::Env psp_cloud_glue_saves_env() {
    psp_saves::Env e;
    {
        std::lock_guard<std::mutex> lk(g_env_mu);
        e = g_env;
    }
    e.device_name = svc::device_name();
    e.mod_saves = [] { return psp_savedata_namespace()[0] != 0; };
    if (!g_on) return e;
    e.cloud_status = [] { return svc::status(); };
    e.cloud_configured = [] { return svc::configured(); };
    e.cloud_sync = [] { svc::sync_now(); };
    e.cloud_resolve = [](const std::string& s, psp_cloud::Choice c) { svc::resolve(s, c); };
    e.cloud_delete = [](const std::string& s) { svc::remove_save(s); };
    return e;
}

void psp_cloud_glue_shutdown(int wait_ms) {
    if (!g_on) return;
    // The process ends after this: with the gate kept, a sync that is still working is not stopped halfway through
    // replacing a save (not for ever: a stopped game thread may hold it).
    if (!svc::shutdown(wait_ms))
        for (int i = 0; i < 100 && !svc::files_gate().try_lock(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    g_on = false;
}

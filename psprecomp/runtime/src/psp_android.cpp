// Android glue (compiled on Android only): where the game's files live, and the log.
//
// The APK holds only the runtime (libmain.so = core + the player's generated game, built on the PC) and SDL's Java
// activity, nothing of the game. The player copies the game data (the desktop work folder) to
// <ExternalStorage>/Android/data/org.psprecomp.game/files/game with adb or a file manager.
#ifdef __ANDROID__
#include <arpa/inet.h>
#include "psp_env_hot.h"
#include <dirent.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include "psp_android.h"
#include "psp_frame_hint.h"
#include "psp_render_queue.h"
#include "psp_crashreport.h"
#include "psp_gpu_driver.h"
#include "hle/psp_cloud_boot.h"
#include <chrono>
#include <thread>

#include <sched.h>
#include <SDL.h>
#include <android/log.h>
#include <jni.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include <sys/stat.h>

#include <cerrno>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

namespace {
int g_pipe[2] = {-1, -1};
FILE* g_logfile = nullptr;

void* log_pump(void*) {
    char buf[1024];
    std::string line;
    ssize_t n;
    while ((n = read(g_pipe[0], buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                __android_log_write(ANDROID_LOG_INFO, "psprecomp", line.c_str());
                if (g_logfile) { std::fwrite(line.data(), 1, line.size(), g_logfile); std::fputc('\n', g_logfile); }
                line.clear();
            } else line += buf[i];
        }
        if (g_logfile) std::fflush(g_logfile);
    }
    return nullptr;
}
}  // namespace

// <workdir>/env.txt: one KEY=VALUE per line (# comments) becomes an environment variable: the Android way to set PSPRECOMP_* flags.
// Loaded from a very early constructor too, because several flags are read by static initialisers before SDL_main runs.
static void load_env_file(const std::string& wd) {
    if (FILE* ef = std::fopen((wd + "/env.txt").c_str(), "r")) {
        char l[512];
        while (std::fgets(l, sizeof l, ef)) {
            std::string t(l);
            while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
            size_t eq = t.find('=');
            if (t.empty() || t[0] == '#' || eq == std::string::npos) continue;
            setenv(t.substr(0, eq).c_str(), t.substr(eq + 1).c_str(), 1);
        }
        std::fclose(ef);
    }
}
// Where the game folder is. Normally <external>/Android/data/<package>/files/game. A build made on the phone (Termux,
// docs/android.md) cannot write there (Android 11+), so it uses <external>/Android/media/<package>/game. The first that
// holds a game (disc0) wins; with neither, the Android/data one is created.
static bool has_game(const std::string& dir) {
    struct stat st;
    return stat((dir + "/disc0").c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
static std::string pick_workdir(const std::string& data_game) {
    const std::string from = "/Android/data/";
    const size_t at = data_game.find(from);
    if (at == std::string::npos || has_game(data_game)) return data_game;
    const std::string media = data_game.substr(0, at) + "/Android/media/" + data_game.substr(at + from.size());
    // <storage>/Android/media/<package>/files/game -> <storage>/Android/media/<package>/game (no "files" level: it is
    // the app's own media folder)
    const size_t files = media.rfind("/files/game");
    const std::string media_game = files == std::string::npos ? media : media.substr(0, files) + "/game";
    return has_game(media_game) ? media_game : data_game;
}
// The game folder in Android/media is indexed by Android's media scanner, so its texture PNGs would show in the gallery
// and photo pickers. A .nomedia file in the package folder hides it (the setup app also writes one; this covers adb /
// PC installs). Android/data is never indexed.
static void hide_from_gallery(const std::string& game) {
    const std::string media = "/Android/media/";
    const size_t at = game.find(media);
    const size_t slash = at == std::string::npos ? std::string::npos : game.rfind('/');
    if (slash == std::string::npos || slash <= at + media.size()) return;
    const std::string nm = game.substr(0, slash) + "/.nomedia";   // .../Android/media/<package>/.nomedia
    struct stat st;
    if (stat(nm.c_str(), &st) == 0) return;
    if (FILE* f = std::fopen(nm.c_str(), "wb")) std::fclose(f);
}
__attribute__((constructor(101))) static void early_env() {
    char pkg[128] = "org.psprecomp.game";   // the process is named after the package (the VR build has its own)
    if (FILE* f = std::fopen("/proc/self/cmdline", "r")) { if (!std::fgets(pkg, sizeof pkg, f)) std::strcpy(pkg, "org.psprecomp.game"); std::fclose(f); }
#ifdef PSPRECOMP_OPENXR   // the VR app's defaults; env.txt and saved settings still win. One core serves both apps: a phone keeps its own.
    if (!std::strcmp(pkg, "org.psprecomp.vr")) for (const auto& kv : {std::pair<const char*, const char*>{"PSPRECOMP_XR", "1"}, {"PSPRECOMP_RENDERER", "vulkan"}, {"PSPRECOMP_VR_NOCULL", "1"},
                           {"PSPRECOMP_TOUCH", "0"}, {"PSPRECOMP_PAD_BACKGROUND", "1"}, {"PSPRECOMP_VK_NO_RT", "1"},
                           {"SDL_GAMECONTROLLER_IGNORE_DEVICES", "0x2833/0x0160"}})   // Quest also shows the Touch controllers as a gamepad: psp_xr.cpp reads them
        setenv(kv.first, kv.second, 0);
#endif
    const std::string game = pick_workdir(std::string("/sdcard/Android/data/") + pkg + "/files/game");
    load_env_file(game);
    hide_from_gallery(game);
}

// The rate now can be a lower one: Android goes up when the game asks for it (psp_present_set_target_fps).
int psp_android_display_max_hz() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act || env->PushLocalFrame(32)) { if (env) env->ExceptionClear(); return 0; }
    // Each step only after the one before it worked: a JNI call with an exception pending aborts.
    auto call = [&](jobject o, const char* name, const char* sig) -> jobject {
        if (!o) return nullptr;
        const jmethodID m = env->GetMethodID(env->GetObjectClass(o), name, sig);
        jobject r = m ? env->CallObjectMethod(o, m) : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); return nullptr; }
        return r;
    };
    jobject disp = call(call(act, "getWindowManager", "()Landroid/view/WindowManager;"), "getDefaultDisplay", "()Landroid/view/Display;");
    jobject now = call(disp, "getMode", "()Landroid/view/Display$Mode;");
    jobjectArray modes = static_cast<jobjectArray>(call(disp, "getSupportedModes", "()[Landroid/view/Display$Mode;"));
    float best = 0;
    if (now && modes) {
        jclass mc = env->GetObjectClass(now);
        const jmethodID w = env->GetMethodID(mc, "getPhysicalWidth", "()I"), h = env->GetMethodID(mc, "getPhysicalHeight", "()I"), hz = env->GetMethodID(mc, "getRefreshRate", "()F");
        const int nw = env->CallIntMethod(now, w), nh = env->CallIntMethod(now, h);
        for (jsize i = 0, n = env->GetArrayLength(modes); i < n; ++i) {
            jobject m = env->GetObjectArrayElement(modes, i);
            if (env->CallIntMethod(m, w) == nw && env->CallIntMethod(m, h) == nh) best = std::max(best, float(env->CallFloatMethod(m, hz)));
            env->DeleteLocalRef(m);
        }
    }
    env->PopLocalFrame(nullptr);
    env->DeleteLocalRef(act);
    return int(best + 0.5f);
}

// Android Dynamic Performance Framework (API 33, loaded at run time so API 29 still works): a performance hint session
// reports target and actual frame time so CPU / GPU clocks rise in time, instead of only after a frame is late. Called
// once per presented frame by the presenting thread (psp_gl_swap). PSPRECOMP_ADPF=0 turns it off.
int psp_android_display_hdr_peak_nits() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act) return -1;
    int nits = -1;
    jclass ac = env->GetObjectClass(act);
    jmethodID gwm = ac ? env->GetMethodID(ac, "getWindowManager", "()Landroid/view/WindowManager;") : nullptr;
    jobject wm = gwm ? env->CallObjectMethod(act, gwm) : nullptr;
    jclass wmc = wm ? env->GetObjectClass(wm) : nullptr;
    jmethodID gdd = wmc ? env->GetMethodID(wmc, "getDefaultDisplay", "()Landroid/view/Display;") : nullptr;
    jobject disp = gdd ? env->CallObjectMethod(wm, gdd) : nullptr;
    jclass dc = disp ? env->GetObjectClass(disp) : nullptr;
    jmethodID ghc = dc ? env->GetMethodID(dc, "getHdrCapabilities", "()Landroid/view/Display$HdrCapabilities;") : nullptr;
    jobject hc = ghc ? env->CallObjectMethod(disp, ghc) : nullptr;
    if (hc) {
        jclass hcc = env->GetObjectClass(hc);
        jmethodID gml = hcc ? env->GetMethodID(hcc, "getDesiredMaxLuminance", "()F") : nullptr;
        if (gml) nits = static_cast<int>(env->CallFloatMethod(hc, gml));
        if (hcc) env->DeleteLocalRef(hcc);
        env->DeleteLocalRef(hc);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); nits = -1; }
    if (dc) env->DeleteLocalRef(dc);
    if (disp) env->DeleteLocalRef(disp);
    if (wmc) env->DeleteLocalRef(wmc);
    if (wm) env->DeleteLocalRef(wm);
    if (ac) env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
    return nits;
}

// A class of android/game_java through the activity's class loader (a global reference); null in an older APK.
static jclass game_class(JNIEnv* env, const char* name) {
    jclass cls = nullptr;
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!act) return nullptr;
    jclass ac = env->GetObjectClass(act), lc = env->FindClass("java/lang/ClassLoader");
    jmethodID gcl = env->GetMethodID(ac, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jmethodID load = env->GetMethodID(lc, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jobject loader = env->CallObjectMethod(act, gcl);
    jstring n = env->NewStringUTF(name);
    jobject c = loader ? env->CallObjectMethod(loader, load, n) : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); c = nullptr; }
    if (c) { cls = static_cast<jclass>(env->NewGlobalRef(c)); env->DeleteLocalRef(c); }
    env->DeleteLocalRef(n);
    if (loader) env->DeleteLocalRef(loader);
    env->DeleteLocalRef(lc); env->DeleteLocalRef(ac); env->DeleteLocalRef(act);
    return cls;
}
static jclass backlight_class(JNIEnv* env) { static const jclass cls = game_class(env, "org.psprecomp.game.Backlight"); return cls; }
std::string psp_android_restart() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jclass c = env ? game_class(env, "org.psprecomp.game.Restart") : nullptr;
    if (!c) return "this APK cannot restart itself";
    jmethodID m = env->GetStaticMethodID(c, "now", "()Ljava/lang/String;");
    jstring r = m ? static_cast<jstring>(env->CallStaticObjectMethod(c, m)) : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); return "the restart failed"; }
    std::string out;
    if (r) { if (const char* s = env->GetStringUTFChars(r, nullptr)) { out = s; env->ReleaseStringUTFChars(r, s); } env->DeleteLocalRef(r); }
    return out;
}
float psp_android_system_brightness() {   // render thread only
    static float v = -1.f;
    static auto next = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return v;
    next = now + std::chrono::seconds(1);   // the user may move the slider while playing
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jclass c = env ? backlight_class(env) : nullptr;
    if (!c) return v;
    const float r = env->CallStaticFloatMethod(c, env->GetStaticMethodID(c, "system", "()F"));
    if (env->ExceptionCheck()) env->ExceptionClear(); else v = r;
    return v;
}
void psp_android_window_brightness(float b) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jclass c = env ? backlight_class(env) : nullptr;
    if (!c) return;
    env->CallStaticVoidMethod(c, env->GetStaticMethodID(c, "set", "(F)V"), b);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

// A Wi-Fi lock that was held before: taken again or released (neither is reference counted, so a second call does no harm).
static void wifi_lock_switch(jobject lock, bool on) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (!env) return;
    jclass lc = env->GetObjectClass(lock);
    jmethodID m = lc ? env->GetMethodID(lc, on ? "acquire" : "release", "()V") : nullptr;
    if (m && !env->ExceptionCheck()) env->CallVoidMethod(lock, m);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (lc) env->DeleteLocalRef(lc);
}

// LAN play: Android's Wi-Fi stack drops broadcast / multicast packets unless the app holds a WifiManager.MulticastLock.
// Needs android.permission.CHANGE_WIFI_MULTICAST_STATE in the manifest (granted at install); without it acquire()
// throws and this only logs. PSPRECOMP_ADHOC_NOMCASTLOCK=1: not taken.
void psp_android_wifi_multicast_lock(bool on) {
    static bool done = false;
    static jobject held = nullptr;
    if (held) { wifi_lock_switch(held, on); return; }
    if (!on || done || ENV_HOT("PSPRECOMP_ADHOC_NOMCASTLOCK")) return;
    done = true;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act) return;
    bool ok = false;
    jclass ac = env->GetObjectClass(act);
    jmethodID gac = ac ? env->GetMethodID(ac, "getApplicationContext", "()Landroid/content/Context;") : nullptr;
    jobject app = gac ? env->CallObjectMethod(act, gac) : nullptr;
    jclass cc = app ? env->GetObjectClass(app) : nullptr;
    jmethodID gss = cc ? env->GetMethodID(cc, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : nullptr;
    jstring wifi = env->NewStringUTF("wifi");
    jobject wm = (gss && !env->ExceptionCheck()) ? env->CallObjectMethod(app, gss, wifi) : nullptr;
    jclass wmc = (wm && !env->ExceptionCheck()) ? env->GetObjectClass(wm) : nullptr;
    jmethodID cml = wmc ? env->GetMethodID(wmc, "createMulticastLock", "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;") : nullptr;
    jstring tag = env->NewStringUTF("psprecomp-lan");
    jobject lock = (cml && !env->ExceptionCheck()) ? env->CallObjectMethod(wm, cml, tag) : nullptr;
    jclass lc = (lock && !env->ExceptionCheck()) ? env->GetObjectClass(lock) : nullptr;
    jmethodID src = lc ? env->GetMethodID(lc, "setReferenceCounted", "(Z)V") : nullptr;
    jmethodID acq = lc ? env->GetMethodID(lc, "acquire", "()V") : nullptr;
    if (src && !env->ExceptionCheck()) env->CallVoidMethod(lock, src, JNI_FALSE);
    if (acq && !env->ExceptionCheck()) { env->CallVoidMethod(lock, acq); ok = !env->ExceptionCheck(); }
    if (env->ExceptionCheck()) { env->ExceptionClear(); ok = false; }
    if (ok) held = env->NewGlobalRef(lock);
    std::fprintf(stderr, "[ADHOC] Wi-Fi multicast lock %s\n", ok ? "held (LAN broadcasts reach the game)" : "NOT taken (no CHANGE_WIFI_MULTICAST_STATE permission in this APK?): LAN discovery may miss broadcasts");
    if (lc) env->DeleteLocalRef(lc);
    if (lock) env->DeleteLocalRef(lock);
    env->DeleteLocalRef(tag);
    if (wmc) env->DeleteLocalRef(wmc);
    if (wm) env->DeleteLocalRef(wm);
    env->DeleteLocalRef(wifi);
    if (cc) env->DeleteLocalRef(cc);
    if (app) env->DeleteLocalRef(app);
    if (ac) env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
}

// Online play: Wi-Fi power save delays packets by tens of ms at random. A WifiLock in WIFI_MODE_FULL_LOW_LATENCY (4)
// asks the driver for low latency (only while in the foreground with the screen on). Needs
// android.permission.WAKE_LOCK; without it acquire() throws and this only logs. Held while Communications Mode uses the
// network. PSPRECOMP_ADHOC_NOWIFILOCK=1: not taken.
void psp_android_wifi_low_latency_lock(bool on) {
    static bool done = false;
    static jobject held = nullptr;
    if (held) { wifi_lock_switch(held, on); return; }
    if (!on || done || ENV_HOT("PSPRECOMP_ADHOC_NOWIFILOCK")) return;
    done = true;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act) return;
    bool ok = false;
    jclass ac = env->GetObjectClass(act);
    jmethodID gac = ac ? env->GetMethodID(ac, "getApplicationContext", "()Landroid/content/Context;") : nullptr;
    jobject app = gac ? env->CallObjectMethod(act, gac) : nullptr;
    jclass cc = app ? env->GetObjectClass(app) : nullptr;
    jmethodID gss = cc ? env->GetMethodID(cc, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : nullptr;
    jstring wifi = env->NewStringUTF("wifi");
    jobject wm = (gss && !env->ExceptionCheck()) ? env->CallObjectMethod(app, gss, wifi) : nullptr;
    jclass wmc = (wm && !env->ExceptionCheck()) ? env->GetObjectClass(wm) : nullptr;
    jmethodID cwl = wmc ? env->GetMethodID(wmc, "createWifiLock", "(ILjava/lang/String;)Landroid/net/wifi/WifiManager$WifiLock;") : nullptr;
    jstring tag = env->NewStringUTF("psprecomp-online");
    jobject lock = (cwl && !env->ExceptionCheck()) ? env->CallObjectMethod(wm, cwl, static_cast<jint>(4) /* WIFI_MODE_FULL_LOW_LATENCY */, tag) : nullptr;
    jclass lc = (lock && !env->ExceptionCheck()) ? env->GetObjectClass(lock) : nullptr;
    jmethodID src = lc ? env->GetMethodID(lc, "setReferenceCounted", "(Z)V") : nullptr;
    jmethodID acq = lc ? env->GetMethodID(lc, "acquire", "()V") : nullptr;
    if (src && !env->ExceptionCheck()) env->CallVoidMethod(lock, src, JNI_FALSE);
    if (acq && !env->ExceptionCheck()) { env->CallVoidMethod(lock, acq); ok = !env->ExceptionCheck(); }
    if (env->ExceptionCheck()) { env->ExceptionClear(); ok = false; }
    if (ok) held = env->NewGlobalRef(lock);
    std::fprintf(stderr, "[ADHOC] Wi-Fi low-latency lock %s\n", ok ? "held (the radio does not sleep between packets while the game is on screen)" : "NOT taken (no WAKE_LOCK permission in this APK?): Wi-Fi power save may delay packets");
    if (lc) env->DeleteLocalRef(lc);
    if (lock) env->DeleteLocalRef(lock);
    env->DeleteLocalRef(tag);
    if (wmc) env->DeleteLocalRef(wmc);
    if (wm) env->DeleteLocalRef(wm);
    env->DeleteLocalRef(wifi);
    if (cc) env->DeleteLocalRef(cc);
    if (app) env->DeleteLocalRef(app);
    if (ac) env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
}

static std::atomic<int> g_pinned_tid[2];   // render thread, game thread: the two that choose their own cores
static std::atomic<bool> g_game_has_fast{false};   // the game's thread holds the fastest core: the render thread takes the next fastest

struct CoreSets { cpu_set_t any, fast, next; };
static const CoreSets& core_sets() {   // every core there is: sched_getaffinity leaves out those Android has parked, which is often the fastest
    static const CoreSets sets = [] {
        CoreSets s; CPU_ZERO(&s.any); CPU_ZERO(&s.fast); CPU_ZERO(&s.next);
        const int n = std::min<int>(int(sysconf(_SC_NPROCESSORS_CONF)), CPU_SETSIZE);
        std::vector<long> khz(size_t(std::max(n, 0)), 0);
        long best = 0, second = 0;
        for (int c = 0; c < n; c++) {
            CPU_SET(c, &s.any);
            char p[80]; std::snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
            if (FILE* f = std::fopen(p, "r")) { if (std::fscanf(f, "%ld", &khz[size_t(c)]) != 1) khz[size_t(c)] = 0; std::fclose(f); }
            best = std::max(best, khz[size_t(c)]);
        }
        for (long k : khz) if (k < best) second = std::max(second, k);
        for (int c = 0; c < n; c++) { const long k = khz[size_t(c)]; if (k && k == best) CPU_SET(c, &s.fast); else if (k && k == second) CPU_SET(c, &s.next); }
        return s;
    }();
    return sets;
}

// The calling thread on the cores of `want` only. Called once a frame, by the render thread and by the game's; `st` is the caller's own.
struct CorePin { const cpu_set_t* is_on = nullptr; int frames = 0, wait = 0, logged = 0; bool passed_on = false; };
static void run_on_cores(CorePin& st, const cpu_set_t* want, const char* who) {   // null = any core
    const CoreSets& s = core_sets();
    if (CPU_COUNT(&s.fast) == 0) return;
    if (want && CPU_COUNT(want) == 0) want = nullptr;
    if ((want && st.is_on && ++st.frames % 120 == 0) || (!want && !st.is_on && st.passed_on)) {   // a thread started by this one takes over its choice of cores: give it all of them back
        st.passed_on = want != nullptr;
        if (DIR* d = opendir("/proc/self/task")) {
            while (dirent* e = readdir(d)) {
                const pid_t t = pid_t(std::atoi(e->d_name)); cpu_set_t c;
                if (t <= 0 || t == g_pinned_tid[0].load() || t == g_pinned_tid[1].load() || t == gettid()) continue;
                if (sched_getaffinity(t, sizeof c, &c) == 0 && (CPU_EQUAL(&c, &s.fast) || CPU_EQUAL(&c, &s.next))) sched_setaffinity(t, sizeof s.any, &s.any);
            }
            closedir(d);
        }
    }
    if (want && st.is_on && st.frames % 30 == 0) {   // the kernel gives a thread all cores back when Android parks the one it is on
        cpu_set_t c;
        if (sched_getaffinity(0, sizeof c, &c) == 0 && !CPU_EQUAL(&c, st.is_on)) st.is_on = nullptr;
    }
    if (want == st.is_on || (st.wait > 0 && st.wait--)) return;
    if (sched_setaffinity(0, sizeof s.any, want ? want : &s.any) != 0) { st.wait = 30; return; }   // refused while the core is parked: again soon
    st.is_on = want; if (want) st.passed_on = true;
    if (st.logged++ < 6) std::fprintf(stderr, "[ANDROID] %s thread on %s\n", who, !want ? "any core" : want == &s.fast ? "the fastest core" : "the next fastest cores");
}

// The connection in use costs by the megabyte, as Android sees it: mobile data, a phone's hotspot. Needs
// android.permission.ACCESS_NETWORK_STATE. false when nothing is connected or it cannot be told.
bool psp_android_metered_network() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act) return false;
    bool metered = false;
    jclass ac = env->GetObjectClass(act);
    jstring name = env->NewStringUTF("connectivity");
    jmethodID gss = ac ? env->GetMethodID(ac, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : nullptr;
    jobject cm = (gss && !env->ExceptionCheck()) ? env->CallObjectMethod(act, gss, name) : nullptr;
    jclass cmc = (cm && !env->ExceptionCheck()) ? env->GetObjectClass(cm) : nullptr;
    jmethodID gan = cmc ? env->GetMethodID(cmc, "getActiveNetwork", "()Landroid/net/Network;") : nullptr;
    jobject net = (gan && !env->ExceptionCheck()) ? env->CallObjectMethod(cm, gan) : nullptr;
    jmethodID met = (net && !env->ExceptionCheck()) ? env->GetMethodID(cmc, "isActiveNetworkMetered", "()Z") : nullptr;
    if (met && !env->ExceptionCheck()) metered = env->CallBooleanMethod(cm, met);
    if (env->ExceptionCheck()) { env->ExceptionClear(); metered = false; }
    if (net) env->DeleteLocalRef(net);
    if (cmc) env->DeleteLocalRef(cmc);
    if (cm) env->DeleteLocalRef(cm);
    if (name) env->DeleteLocalRef(name);
    if (ac) env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
    return metered;
}

// The game's thread, once per game frame (PspGameBehind): the fastest core and, through a performance hint session of its own, a high clock while its work
// does not fit. PSPRECOMP_GAME_CORE_OLD=1 = as before (any core, no hint); not in Battery Saver.
void psp_android_game_hint() {
    typedef void* (*PFN_mgr)();
    typedef void* (*PFN_create)(void*, const int32_t*, size_t, int64_t);
    typedef int (*PFN_report)(void*, int64_t);
    static const bool on = [] { const char* o = std::getenv("PSPRECOMP_GAME_CORE_OLD"); const char* a = std::getenv("PSPRECOMP_ADPF"); return !(o && o[0] == '1') && !(a && a[0] == '0'); }();
    if (!on) return;
    static const int owner = int(gettid());   // the game's main thread waits for the picture first; another PSP thread doing so is not it
    if (int(gettid()) != owner) return;
    constexpr int64_t frame = 1000000000ll / 30, target = 4000000;   // target: far below a repeat's cost, so that Android goes for a high clock
    static PspGameBehind behind; static CorePin pin; static int64_t last_cpu = 0;
    static PFN_report report = nullptr; static void* session = nullptr; static bool tried = false;
    timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    const int64_t cpu = int64_t(ts.tv_sec) * 1000000000ll + ts.tv_nsec, busy = last_cpu ? cpu - last_cpu : 0;
    last_cpu = cpu;
    const bool held = behind.next(busy, frame, !g_psp_battery_saver);
    g_pinned_tid[1] = owner; g_game_has_fast.store(held, std::memory_order_relaxed);
    run_on_cores(pin, held ? &core_sets().fast : nullptr, "game");
    if (!held) return;
    if (!tried) {
        tried = true;
        void* lib = dlopen("libandroid.so", RTLD_NOW);
        auto get = lib ? reinterpret_cast<PFN_mgr>(dlsym(lib, "APerformanceHint_getManager")) : nullptr;
        auto create = lib ? reinterpret_cast<PFN_create>(dlsym(lib, "APerformanceHint_createSession")) : nullptr;
        report = lib ? reinterpret_cast<PFN_report>(dlsym(lib, "APerformanceHint_reportActualWorkDuration")) : nullptr;
        void* mgr = get ? get() : nullptr; const int32_t tid = owner;
        if (mgr && create && report) session = create(mgr, &tid, 1, target);
        std::fprintf(stderr, "[ANDROID] game thread: performance hint session %s\n", session ? "on" : "unavailable");
    }
    if (session && busy > 0) report(session, busy);
}

void psp_android_frame_hint() {
    typedef void* (*PFN_mgr)();
    typedef void* (*PFN_create)(void*, const int32_t*, size_t, int64_t);
    typedef int (*PFN_report)(void*, int64_t);
    static PFN_report report = nullptr;
    static void* session = nullptr;
    static bool tried = false, on = true;
    static int64_t last = 0, last_cpu = 0, target = 0, spun = 0;
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const int64_t now = int64_t(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
    if (!tried) {
        tried = true;
        const char* off = ENV_HOT("PSPRECOMP_ADPF");
        const char* f = ENV_HOT("PSPRECOMP_FPS");
        const int fps = f && std::atoi(f) >= 30 ? std::atoi(f) : 30;
        target = 1000000000ll / fps;
        on = !(off && off[0] == '0');
        void* lib = on ? dlopen("libandroid.so", RTLD_NOW) : nullptr;
        auto get = lib ? reinterpret_cast<PFN_mgr>(dlsym(lib, "APerformanceHint_getManager")) : nullptr;
        auto create = lib ? reinterpret_cast<PFN_create>(dlsym(lib, "APerformanceHint_createSession")) : nullptr;
        report = lib ? reinterpret_cast<PFN_report>(dlsym(lib, "APerformanceHint_reportActualWorkDuration")) : nullptr;
        void* mgr = get ? get() : nullptr;
        const int32_t tid = int32_t(gettid());
        if (mgr && create && report) session = create(mgr, &tid, 1, target);
        std::fprintf(stderr, "[ANDROID] performance hint session: %s (target %.1f ms)\n", session ? "on" : "unavailable", target / 1e6);
    }
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    const int64_t cpu = int64_t(ts.tv_sec) * 1000000000ll + ts.tv_nsec - g_render_awake_ns;   // (not the time it stayed awake for nothing)
    static PspFrameBehind behind;
    const bool awake = on && last && behind.next(now - last, cpu - last_cpu - spun, target);
    g_render_awake_until = awake ? std::chrono::steady_clock::now() + std::chrono::milliseconds(100) : std::chrono::steady_clock::time_point{};   // (no frames for longer: loading, paused)
    static CorePin pin; g_pinned_tid[0] = int(gettid());
    run_on_cores(pin, !behind.fast_core ? nullptr : g_game_has_fast.load(std::memory_order_relaxed) ? &core_sets().next : &core_sets().fast, "render");
    if (const int64_t told = session && last ? psp_frame_hint_ns(now - last, cpu - last_cpu, target) : 0) report(session, told);
    static PspFrameKick kick;
    const int64_t busy_for = on && last ? kick.next(now - last, cpu - last_cpu - spun, target) : 0; spun = 0;
    last = now; last_cpu = cpu;
    if (busy_for > 0) {
        do clock_gettime(CLOCK_MONOTONIC, &ts); while (int64_t(ts.tv_sec) * 1000000000ll + ts.tv_nsec - now < busy_for);
        spun = busy_for;
    }
}

std::string psp_android_workdir() {
    const char* ext = SDL_AndroidGetExternalStoragePath();
    return pick_workdir(std::string(ext ? ext : "/sdcard") + "/game");
}


// Developer side-load for a user adb cannot write to (a secondary Android user). With property
// debug.psprecomp.import_port set and `adb reverse tcp:<port> tcp:<port>` to tools/android_sideload.py, the app fetches
// the game files itself. Stream: "F <size> <relative path>\n" + bytes per file, "E\n" at the end.
static bool read_line(int fd, std::string& out) {
    out.clear();
    char c;
    while (true) { const ssize_t n = recv(fd, &c, 1, 0); if (n <= 0) return false; if (c == '\n') return true; out.push_back(c); if (out.size() > 4096) return false; }
}
static bool mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/') { const std::string d = path.substr(0, i); if (mkdir(d.c_str(), 0775) != 0 && errno != EEXIST) return false; }
    return true;
}
static bool import_from_host(const std::string& wd) {
    char val[PROP_VALUE_MAX] = {0};
    __system_property_get("debug.psprecomp.import_port", val);
    const int port = std::atoi(val);
    if (port <= 0) return false;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port); inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    if (fd < 0 || connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0) { std::fprintf(stderr, "[ANDROID] side-load: nothing listening on 127.0.0.1:%d\n", port); if (fd >= 0) close(fd); return false; }
    std::fprintf(stderr, "[ANDROID] side-load: receiving the game's files into %s\n", wd.c_str());
    mkdirs(wd);
    if (FILE* mk = std::fopen((wd + "/.importing").c_str(), "w")) std::fclose(mk);   // removed when the transfer is complete: a leftover marker means a partial copy
    std::string line; std::vector<char> buf(1 << 20);
    long long total = 0, next_log = 100ll << 20; int files = 0;
    bool ok = false;
    while (read_line(fd, line)) {
        if (line == "E") { ok = true; break; }
        long long size = 0; int off = 0;
        if (std::sscanf(line.c_str(), "F %lld %n", &size, &off) < 1 || off <= 0) break;
        const std::string rel = line.substr((size_t)off);
        if (rel.empty() || rel[0] == '/' || rel.find("..") != std::string::npos) { std::fprintf(stderr, "[ANDROID] side-load: refused path %s\n", rel.c_str()); break; }
        const std::string full = wd + "/" + rel;
        mkdirs(full.substr(0, full.rfind('/')));
        FILE* f = std::fopen(full.c_str(), "wb");
        long long left = size;
        while (left > 0) {
            const ssize_t n = recv(fd, buf.data(), (size_t)std::min<long long>(left, (long long)buf.size()), 0);
            if (n <= 0) { left = -1; break; }
            if (f) std::fwrite(buf.data(), 1, (size_t)n, f);
            left -= n; total += n;
            if (total >= next_log) { std::fprintf(stderr, "[ANDROID] side-load: %lld MB, %d files\n", total >> 20, files); next_log += 100ll << 20; }
        }
        if (f) std::fclose(f);
        if (left != 0) break;
        ++files;
    }
    close(fd);
    if (ok) std::remove((wd + "/.importing").c_str());
    std::fprintf(stderr, "[ANDROID] side-load: %s (%d files, %lld MB)\n", ok ? "done" : "FAILED", files, total >> 20);
    return ok;
}

// Swiped out of the recent apps, the game must end at once: Android destroys the activity only seconds later, and a
// reopen meanwhile would start a new activity in the same process with the old game in it. So with no task left the
// process ends (after a running cloud sync, 3 s at most); if our activity is destroyed otherwise, the orderly quit gets
// 2 s first.
static void watch_own_task() {
    if (ENV_HOT("PSPRECOMP_REENTRY_OLD")) return;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    JavaVM* vm = nullptr;
    if (!env || !act || env->GetJavaVM(&vm) != JNI_OK) return;
    jclass ac = env->GetObjectClass(act);
    const jmethodID destroyed = env->GetMethodID(ac, "isDestroyed", "()Z");
    const jmethodID service = env->GetMethodID(ac, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jstring name = env->NewStringUTF("activity");
    jobject am = service ? env->CallObjectMethod(act, service, name) : nullptr;
    jclass amc = am ? env->GetObjectClass(am) : nullptr;
    const jmethodID tasks = amc ? env->GetMethodID(amc, "getAppTasks", "()Ljava/util/List;") : nullptr;
    jclass list = env->FindClass("java/util/List");
    const jmethodID size = list ? env->GetMethodID(list, "size", "()I") : nullptr;
    const jobject mine = env->NewGlobalRef(act), manager = am ? env->NewGlobalRef(am) : nullptr;
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(name);
    env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
    if (amc) env->DeleteLocalRef(amc);
    if (am) env->DeleteLocalRef(am);
    if (list) env->DeleteLocalRef(list);
    if (!mine || !destroyed) return;
    std::thread([vm, mine, manager, destroyed, tasks, size] {
        JNIEnv* e = nullptr;
        if (vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return;
        auto count = [&]() -> int {   // -1: cannot tell
            if (!manager || !tasks || !size) return -1;
            jobject l = e->CallObjectMethod(manager, tasks);
            int n = l && !e->ExceptionCheck() ? e->CallIntMethod(l, size) : -1;
            if (e->ExceptionCheck()) { e->ExceptionClear(); n = -1; }
            if (l) e->DeleteLocalRef(l);
            return n;
        };
        bool had_task = false;
        int gone = 0;
        while (gone < 2 && !e->CallBooleanMethod(mine, destroyed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(gone ? 100 : 250));
            const int n = count();
            if (n > 0) had_task = true;
            gone = had_task && n == 0 ? gone + 1 : 0;
        }
        __android_log_print(ANDROID_LOG_WARN, "psprecomp", "%s: ending the process", gone >= 2 ? "the game was removed from the recent apps" : "the game's activity is destroyed");
        if (gone >= 2) psp_cloud_glue_shutdown(3000);   // the last save goes up
        else std::this_thread::sleep_for(std::chrono::seconds(2));
        psp_crash::mark_clean_exit();
        std::_Exit(0);
    }).detach();
}

void psp_android_init() {
    const std::string wd = psp_android_workdir();
    // stderr -> logcat (tag psprecomp) and <workdir>/last_run.log, like the desktop launcher's log
    // keep the previous run's log as prev_run.log (a restart after a crash / freeze must not erase the evidence). Only a real session replaces it:
    // a log under 64 KB (a start that died at once, or a second restart) leaves the older prev_run.log alone.
    {
        const std::string cur = wd + "/last_run.log", prev = wd + "/prev_run.log";
        struct stat sb;
        struct stat mk;
        const long min_size = stat((wd + "/running.marker").c_str(), &mk) == 0 ? (16 << 10) : (64 << 10);   // a run that left its marker did not quit normally: its log is the crash report's evidence
        if (stat(cur.c_str(), &sb) == 0 && sb.st_size >= min_size) { std::remove(prev.c_str()); std::rename(cur.c_str(), prev.c_str()); }
    }
    g_logfile = std::fopen((wd + "/last_run.log").c_str(), "w");
    if (g_logfile) setvbuf(g_logfile, nullptr, _IOLBF, 0);   // a line at a time (the pump also flushes after every read)
    if (pipe(g_pipe) == 0) {
        dup2(g_pipe[1], 2);
        dup2(g_pipe[1], 1);
        setvbuf(stderr, nullptr, _IONBF, 0);
        pthread_t t;
        pthread_create(&t, nullptr, log_pump, nullptr);
        pthread_detach(t);
    }
    if (chdir(wd.c_str()) != 0) std::fprintf(stderr, "[ANDROID] cannot enter %s (copy the game's work folder there)\n", wd.c_str());
    load_env_file(wd);
    watch_own_task();
    setenv("PSPRECOMP_DISC0", (wd + "/disc0").c_str(), 0);
    setenv("PSPRECOMP_MS0", (wd + "/ms0").c_str(), 0);
    setenv("PSPRECOMP_VK_CACHE_DIR", (wd + "/vk_cache").c_str(), 0);   // precompiled SPIR-V for the Vulkan backend (src/vk/psp_vk_glsl.h)
    if (const char* in = SDL_AndroidGetInternalStoragePath()) {
        // custom GPU drivers (psp_gpu_driver.h): dlopen refuses a library on the sd card
        setenv("PSPRECOMP_GPU_DRIVER_DIR", (std::string(in) + "/gpu_drivers").c_str(), 0);
        // MAKO FG's download and the picked Lossless.dll (psp_fg_install.cpp)
        setenv("PSPRECOMP_FG_DATA", in, 0);
        setenv("PSPRECOMP_LSFG_DLL", (std::string(in) + "/Lossless.dll").c_str(), 0);   // where Settings copies the picked file
    }
    if (SDL_RWops* rw = SDL_RWFromFile("gpu_driver.zip", "rb")) {   // the APK's assets/gpu_driver.zip (headset build): a driver of its own
        std::vector<uint8_t> z(size_t(std::max<Sint64>(0, SDL_RWsize(rw))));
        const bool ok = !z.empty() && SDL_RWread(rw, z.data(), 1, z.size()) == z.size();
        SDL_RWclose(rw);
        std::string err = "cannot read it";
        if (!ok || !psp_gpu::install_bundled(z, &err)) std::fprintf(stderr, "[GPU-DRIVER] the app's own driver: %s\n", err.c_str());
    }
    setenv("PSPRECOMP_FULLSCREEN", "1", 0);
    setenv("PSPRECOMP_VSYNC", "1", 0);
    std::fprintf(stderr, "[ANDROID] work folder %s\n", wd.c_str());
    // No game data (a user that never had the files copied, a wrong folder): say so, instead of a black screen.
    const char* d0 = ENV_HOT("PSPRECOMP_DISC0");
    auto has_files = [&]() { bool h = false; DIR* dir = d0 ? opendir(d0) : nullptr; if (dir) { while (dirent* e = readdir(dir)) if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) { h = true; break; } closedir(dir); } return h; };
    const bool partial = access((wd + "/.importing").c_str(), F_OK) == 0;   // an earlier side-load was cut short
    bool have = has_files() && !partial;
    // the side-load also runs on a phone that has the game already when the property is set (a developer's adb setprop): it adds or
    // replaces the files it is sent (e.g. a mods folder), the rest stays
    if (import_from_host(wd)) have = has_files();
    if (!have) {
        const std::string msg = std::string("The game's files were not found.\n\nReinstall the game with the installer to copy them to:\n") + wd;
        std::fprintf(stderr, "[ANDROID] ERROR: %s\n", msg.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Dissidia 012 Recompiled", msg.c_str(), nullptr);
        std::_Exit(1);
    }
}

std::string psp_android_device_id() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act) return "";
    std::string out;
    jclass ac = env->GetObjectClass(act);
    jmethodID gcr = ac ? env->GetMethodID(ac, "getContentResolver", "()Landroid/content/ContentResolver;") : nullptr;
    jobject cr = gcr ? env->CallObjectMethod(act, gcr) : nullptr;
    jclass sc = cr ? env->FindClass("android/provider/Settings$Secure") : nullptr;
    jmethodID gs = sc ? env->GetStaticMethodID(sc, "getString", "(Landroid/content/ContentResolver;Ljava/lang/String;)Ljava/lang/String;") : nullptr;
    jstring key = gs ? env->NewStringUTF("android_id") : nullptr;
    jstring id = key ? static_cast<jstring>(env->CallStaticObjectMethod(sc, gs, cr, key)) : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); id = nullptr; }
    if (const char* c = id ? env->GetStringUTFChars(id, nullptr) : nullptr) { out = c; env->ReleaseStringUTFChars(id, c); }
    if (id) env->DeleteLocalRef(id);
    if (key) env->DeleteLocalRef(key);
    if (sc) env->DeleteLocalRef(sc);
    if (cr) env->DeleteLocalRef(cr);
    if (ac) env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
    return out;
}

// ApplicationExitInfo of the previous process (crash popup, psp_crashreport.cpp): the newest entry of
// getHistoricalProcessExitReasons(pkg, 0, 1). Called once at start, before this process has its own entry, so it is the
// run that ended before.
std::string psp_android_last_exit() {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !act) return "";
    std::string out;
    auto cstr = [&](jobject s) -> std::string {
        if (!s) return "";
        const char* c = env->GetStringUTFChars(static_cast<jstring>(s), nullptr);
        std::string r = c ? c : "";
        if (c) env->ReleaseStringUTFChars(static_cast<jstring>(s), c);
        return r;
    };
    jclass ac = env->GetObjectClass(act);
    jmethodID gpn = ac ? env->GetMethodID(ac, "getPackageName", "()Ljava/lang/String;") : nullptr;
    jobject pkg = gpn ? env->CallObjectMethod(act, gpn) : nullptr;
    jmethodID gss = ac ? env->GetMethodID(ac, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : nullptr;
    jobject am = gss ? env->CallObjectMethod(act, gss, env->NewStringUTF("activity")) : nullptr;
    jclass amc = am ? env->GetObjectClass(am) : nullptr;
    jmethodID ghe = amc ? env->GetMethodID(amc, "getHistoricalProcessExitReasons", "(Ljava/lang/String;II)Ljava/util/List;") : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); ghe = nullptr; }
    jobject list = (ghe && pkg) ? env->CallObjectMethod(am, ghe, pkg, 0, 1) : nullptr;
    if (env->ExceptionCheck()) { env->ExceptionClear(); list = nullptr; }
    jclass lc = list ? env->GetObjectClass(list) : nullptr;
    jmethodID lsz = lc ? env->GetMethodID(lc, "size", "()I") : nullptr;
    jmethodID lget = lc ? env->GetMethodID(lc, "get", "(I)Ljava/lang/Object;") : nullptr;
    if (lsz && lget && env->CallIntMethod(list, lsz) > 0) {
        jobject info = env->CallObjectMethod(list, lget, 0);
        jclass ic = info ? env->GetObjectClass(info) : nullptr;
        jmethodID gr = ic ? env->GetMethodID(ic, "getReason", "()I") : nullptr;
        jmethodID gd = ic ? env->GetMethodID(ic, "getDescription", "()Ljava/lang/String;") : nullptr;
        jmethodID gt = ic ? env->GetMethodID(ic, "getTimestamp", "()J") : nullptr;
        if (gr) {
            const int r = env->CallIntMethod(info, gr);
            static const char* const names[] = {"unknown", "exit self", "signaled", "low memory (killed)", "crash", "native crash", "ANR", "initialization failure",
                                                "permission change", "excessive resource usage", "user requested", "user stopped", "dependency died", "other",
                                                "freezer", "package state change", "package updated"};
            jobject d = gd ? env->CallObjectMethod(info, gd) : nullptr;
            const long long ts = gt ? static_cast<long long>(env->CallLongMethod(info, gt)) : 0;
            out = std::to_string(r) + "|" + (r >= 0 && r <= 16 ? names[r] : "reason") + "|" + cstr(d) + "|" + std::to_string(ts);
            if (d) env->DeleteLocalRef(d);
        }
        if (ic) env->DeleteLocalRef(ic);
        if (info) env->DeleteLocalRef(info);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); out.clear(); }
    if (lc) env->DeleteLocalRef(lc);
    if (list) env->DeleteLocalRef(list);
    if (amc) env->DeleteLocalRef(amc);
    if (am) env->DeleteLocalRef(am);
    if (pkg) env->DeleteLocalRef(pkg);
    if (ac) env->DeleteLocalRef(ac);
    env->DeleteLocalRef(act);
    return out;
}
#endif

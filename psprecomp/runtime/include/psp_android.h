// Android glue, see psp_android.cpp.
#pragma once
#include <string>
#ifdef __ANDROID__
std::string psp_android_workdir();   // <external storage>/Android/data/<package>/files/game
void psp_android_init();
int psp_android_display_max_hz();         // the highest refresh rate the display has at its present size (Display.getSupportedModes), 0 = unknown
int psp_android_display_hdr_peak_nits();   // Display.getHdrCapabilities().getDesiredMaxLuminance(), or -1 when the display has no HDR / it cannot be read
float psp_android_system_brightness();     // the screen brightness the user has set, 0..1 (read once a second); -1 = unknown, or an APK without org.psprecomp.game.Backlight
std::string psp_android_restart();          // starts the game again (org.psprecomp.game.Restart); "ok" = this process is about to be ended, else why not
void psp_android_window_brightness(float v);   // the game window's own brightness, 0..1; negative = follow the system
void psp_android_wifi_multicast_lock(bool on);     // WifiManager.MulticastLock taken / released: the Wi-Fi driver passes LAN broadcasts (ad-hoc LAN beacons) to us
void psp_android_wifi_low_latency_lock(bool on);   // WifiManager.WifiLock (low latency) taken / released: Wi-Fi power save does not hold online packets back
bool psp_android_metered_network();                // ConnectivityManager.isActiveNetworkMetered(): mobile data or a hotspot; false without a connection
void psp_android_game_hint();        // once per game frame, on the game's thread: the fastest core and a high clock while its work does not fit (online rollback)
void psp_android_frame_hint();       // once per presented frame: Android performance hint (clocks up in time for the frame rate in use)             // log redirect, chdir, default PSPRECOMP_* paths (call first in main)
#endif
#ifdef __ANDROID__
/// Settings.Secure.ANDROID_ID: the same for this app on this device after an update, another one on another device; "" when it cannot be read.
std::string psp_android_device_id();
/// Why Android ended this app's previous process (ApplicationExitInfo, API 30+): "<reason number>|<reason name>|<description>|<timestamp ms>", or "" when unknown.
std::string psp_android_last_exit();
#endif

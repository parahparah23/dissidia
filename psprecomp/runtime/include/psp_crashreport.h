// psp_crashreport.h - did the previous run end abnormally? (the "send a bug report?" popup at the next start, shown by psp_settings.cpp)
//
// A marker file `running.marker` (in the game's working folder) is written at start and removed on a normal quit;
// finding it at the next start means a crash (fatal signals also leave `crash-<time>.txt`), a killed freeze, kill -9 or
// power loss. Not counted: normal quit (incl. SIGTERM), another running copy, an Android background kill unless
// ApplicationExitInfo says it crashed.
//
// PSPRECOMP_CRASHPOPUP=0 never asks; =1 asks even in test runs.
#pragma once
#include <ctime>
#include <string>

namespace psp_crash {

struct Previous {
    bool abnormal = false;
    std::string reason;    // one line for the dialog and the report: "crash (SIGSEGV)", "no clean exit (killed, frozen or power loss)", "Android: native crash"
    std::string detail;    // the facts for the report, "key=value" lines (signal, crash file, Android exit info, last version)
    std::time_t start = 0; // when the crashed run started (crash files older than this belong to earlier runs)
    std::string crash_file;
};

/// Early in main (after the settings were read): looks at the marker of the previous run, writes this run's marker, installs the crash handler.
void begin();
/// The previous run's verdict (valid after begin()).
const Previous& previous();
/// The run ended the normal way: the marker goes away. Safe to call more than once and from atexit.
void mark_clean_exit();
/// Android: the app went to / came back from the background (updates the marker). install_event_watch() hooks it up (needs SDL's event system).
void set_background(bool bg);
void install_event_watch();
/// True when a popup should be shown for the previous run (abnormal, not a test run, PSPRECOMP_CRASHPOPUP not 0).
bool popup_wanted();

}  // namespace psp_crash

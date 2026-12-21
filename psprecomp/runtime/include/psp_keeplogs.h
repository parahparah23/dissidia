#pragma once
// Debug > Keep All Logs (settings.ini: keep_logs=1). The launcher / run.sh / the Android log pump already move the
// finished run's last_run.log to prev_run.log before the new run starts.
#include <cstdint>

void psp_keeplogs_archive_async();   // gzip prev_run.log into logs/ on a background thread; returns at once (the caller checks keep_logs)
uint64_t psp_keeplogs_size();        // total bytes of logs/ (cached for a few seconds; for the settings row's help text)

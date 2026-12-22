#pragma once
// Debug > Keep All Logs (settings.ini: keep_logs=1). The finished run's last_run.log is already moved to prev_run.log
// at start. With the setting on, a background thread copies it to logs/run_YYYYMMDD_HHMMSS.log.gz (time = when that run
// ended). Nothing in logs/ is ever deleted.
#include <cstdint>

void psp_keeplogs_archive_async();   // gzip prev_run.log into logs/ on a background thread; returns at once (the caller checks keep_logs)
uint64_t psp_keeplogs_size();        // total bytes of logs/ (cached for a few seconds; for the settings row's help text)

// Start-up timeline: "[STARTUP] <ms since the process started> ms (+<since the last mark>) <what>" lines in the log, so
// a slow start can be read from last_run.log (a phone's log has no clock).
#pragma once
void psp_startup_mark(const char* what);

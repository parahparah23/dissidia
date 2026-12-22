// Start-up timeline: "[STARTUP] <ms since the process started> ms (+<since the last mark>) <what>" lines in the log, so
// a slow start can be read from last_run.log. The first mark also says how long the process lived before main().
// PSPRECOMP_STARTUP_LOG=0 turns the lines off.
#pragma once
void psp_startup_mark(const char* what);

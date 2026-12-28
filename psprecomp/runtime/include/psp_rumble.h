// Controller vibration. Generic: a game module asks for a rumble and the event loop (SDL thread) plays it on player 1's
// controller, falling back to the Android device vibrator if that controller cannot rumble. Strength follows Settings >
// Controls > Vibration (Off / Low / Medium / High, saved as "vibration").
#pragma once

// Any thread. low / high: the low- and high-frequency motors, 0..1 (scaled by the setting). ms: how long. A rumble asked for while
// another plays replaces it when it is at least as strong, else is dropped (a stream of small hits does not cut a KO short).
void psp_rumble(float low, float high, int ms);
// A pattern: up to 8 steps played in turn (low = high = 0 is a pause). A pattern requested while another plays replaces
// it if its priority is at least the playing one's, else it is dropped.
struct PspRumbleStep { float low, high; int ms; };
void psp_rumble_pattern(const PspRumbleStep* steps, int n, float priority);
int psp_rumble_level();            // 0 Off, 1 Low, 2 Medium, 3 High
void psp_rumble_set_level(int v);
void psp_rumble_pump();            // event loop: plays what was asked for
void psp_rumble_stop();            // any thread: ends what is playing (pause)
void psp_rumble_focus(bool on);    // event loop: the window lost / got the focus; without it nothing plays

// Per-event strength. A game module names its events once (any thread, idempotent by key); Settings > Controls >
// Vibration Strength shows a slider per event (0..200 %, saved as "vibration.<key>") and psp_rumble_event_pattern
// scales the steps by it (0 % = never). The runtime knows no event. PSPRECOMP_RUMBLE_EVENTS="key=pct,..." sets
// strengths for a run (test aid).
int psp_rumble_event(const char* key, const char* label, const char* help);   // returns the event's id
int psp_rumble_event_count();                       // events with a label (the ones the submenu lists), ids 0..count-1 in register order
const char* psp_rumble_event_key(int id);
const char* psp_rumble_event_label(int id);
const char* psp_rumble_event_help(int id);
int psp_rumble_event_pct(int id);                   // 0..200, default 100
void psp_rumble_set_event_pct(int id, int pct);
void psp_rumble_set_event_pct_key(const char* key, int pct);   // settings load (before the game registered the event)
void psp_rumble_event_pattern(int id, const PspRumbleStep* steps, int n, float priority);

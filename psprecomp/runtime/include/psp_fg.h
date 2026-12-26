// psp_fg.h: frame generation as the rest of the runtime sees it. Modes, targets and state; psp_fg.cpp ties the host
// client, the pacing and the renderer together.
#pragma once
#include <string>
#include "psp_fg_logic.h"
#include "psp_gl.h"

enum class FgMode { Off, Fill, X2, X3, X4 };
void psp_fg_set_mode(FgMode m);
FgMode psp_fg_mode();
enum class FgEngine { Mako, Lsfg };         // MAKO FG, or LSFG with the player's own Lossless Scaling
void psp_fg_set_engine(FgEngine e);         // the host is replaced at the next present
FgEngine psp_fg_engine();
void psp_fg_set_quality(FgQuality q);       // Frame Gen Mode: the context is opened again at the next present
// A lsfg-vk or MAKO Vulkan layer is loaded into the game: nothing may be generated on top of it (the next start disables
// both). False until the renderer is Vulkan; asked once then, layers load with the instance. Render thread.
// Linux only (psp_fg_host.cpp); neither project has a Windows layer, so Windows says false.
bool psp_fg_other_generator();
// The library of such a layer, by file name: lsfg-vk's liblsfg-vk-layer.so, MAKO's libmako-render.so (VK_LAYER_MAKO_render;
// its spatial scaling layer is another library and generates nothing).
inline bool psp_fg_layer_library(const std::string& file) {
    return file.find(".so") != std::string::npos && (file.find("lsfg") != std::string::npos || file.rfind("libmako-render.so", 0) == 0);
}
// Why no frames are generated (no host, or not at this picture size; "" = nothing to say): two lines, see fg_fail_text. Render thread.
std::string psp_fg_refusal();
// The player picked a mode: a host that was given up on is tried again. True: MAKO FG's files were found damaged, so they are
// to be checked (and downloaded) again.
bool psp_fg_retry();
void psp_fg_dll_found();                    // a look found a usable Lossless.dll: LSFG may be started again
// LSFG found no usable dll: no more starts until the mode changes or a look finds one (`found` counts those).
struct FgNoDll {
    bool on = false;
    FgMode mode{};
    unsigned looks = 0;
    void set(FgMode m, unsigned found) { on = true; mode = m; looks = found; }
    bool holds(FgMode m, unsigned found) { if (m != mode || found != looks) on = false; return on; }
};
void psp_fg_set_target(int fps, bool unlocked = false);            // what the player chose (Unlocked: the display's refresh rate)
// game module, any thread. cut_in: not allowed for a moment only (the fight goes on): nothing is judged afresh
void psp_fg_allow(bool fight, bool cut_in = false);
void psp_fg_new_fight();                    // game module: a battle has begun; its frame rate is judged afresh
void psp_fg_in_fight(bool in_fight);        // game module: a fight is on (a pause or a burst changes nothing)
int  psp_fg_goal(int target);               // fps Dynamic Resolution aims for; `target` without 2x / 3x / 4x
int  psp_fg_real_cap(int target);           // fps the game should draw at; `target` when nothing is capped
// The generator has taken over from frame replay (psp_replay.h), which could not keep up: every game frame must be drawn from
// its display list. Render thread.
bool psp_fg_needs_lists();
bool psp_fg_can_generate();             // a mode is picked and its generator runs or can take over (not stepped back)
// The replay gate (psp_ge_draw.cpp), while the generator is out. trial: it is comparing now; plain: plain drawing's rate, just measured (else 0).
void psp_fg_replay_gate(bool trial, double plain);
/// Can it be turned on here? *why says why not. Any thread; off the main thread the main thread's last answer.
bool psp_fg_available(std::string* why);
// Queues generated frames the host has finished since the real frame was presented, without waiting. Render thread, between
// the game's draws or when it is idle.
void psp_fg_poll();
// Render thread, for every picture frame replay shows (presented false: it left the one on screen in place).
void psp_fg_replayed(GLuint fbo);
bool psp_fg_present(GLuint fbo);            // render thread; true = everything for this frame was presented
struct FgStats { int real, shown, generated; bool active; };
FgStats psp_fg_stats();
// Render thread, FPS counter: a mode is picked and can run here (stepped back or replay showing included).
bool psp_fg_counting();
// Render thread: something else is about to be shown (menu, liveness present): queued frames are dropped at once.
void psp_fg_interrupt();
void psp_fg_note_rollback();                // any thread: a re-simulation ran; no blending across it
void psp_fg_shutdown();                     // render thread: host, images and presenter go

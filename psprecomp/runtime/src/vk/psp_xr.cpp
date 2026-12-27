// OpenXR headset output (issue #132). See psp_xr.h and docs/VR.md. The loader is opened at run time, like Vulkan's.
#include "psp_xr.h"
#include "psp_ge_draw.h"
#include "psp_settings.h"
#include "psp_ge_texture.h"
#include "psp_padmap.h"
#include "psp_event_loop.h"
#include "psp_vr.h"
#include "psp_spike.h"
#include "psp_wait.h"
#include <SDL.h>
#ifdef __ANDROID__
#include <jni.h>
#include <unistd.h>
#define XR_USE_PLATFORM_ANDROID
#endif
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#ifndef __ANDROID__
#include <openxr/openxr_loader_negotiation.h>
#include "psp_xr_runtime.h"
#include <fstream>
#include <iterator>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <filesystem>
#endif
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#define XR_FUNCS(X) \
    X(xrDestroyInstance) X(xrGetInstanceProperties) X(xrGetSystem) X(xrGetSystemProperties) X(xrEnumerateViewConfigurationViews) \
    X(xrCreateSession) X(xrDestroySession) X(xrBeginSession) X(xrEndSession) X(xrPollEvent) X(xrCreateReferenceSpace) X(xrDestroySpace) X(xrEnumerateSwapchainFormats) \
    X(xrCreateSwapchain) X(xrDestroySwapchain) X(xrEnumerateSwapchainImages) X(xrAcquireSwapchainImage) X(xrWaitSwapchainImage) X(xrReleaseSwapchainImage) \
    X(xrWaitFrame) X(xrBeginFrame) X(xrEndFrame) X(xrLocateViews) X(xrStringToPath) X(xrCreateActionSet) X(xrDestroyActionSet) X(xrCreateAction) \
    X(xrSuggestInteractionProfileBindings) X(xrAttachSessionActionSets) X(xrSyncActions) X(xrGetActionStateBoolean) \
    X(xrGetActionStateFloat) X(xrGetActionStateVector2f) X(xrGetVulkanGraphicsRequirements2KHR) X(xrCreateVulkanInstanceKHR) \
    X(xrGetVulkanGraphicsDevice2KHR) X(xrCreateVulkanDeviceKHR) X(xrApplyHapticFeedback) X(xrStopHapticFeedback)

namespace psp_xr {
namespace {
using clk = std::chrono::steady_clock;
PFN_xrGetInstanceProcAddr xrGetInstanceProcAddr = nullptr;
PFN_xrCreateInstance xrCreateInstance = nullptr;
PFN_xrEnumerateInstanceExtensionProperties xrEnumerateInstanceExtensionProperties = nullptr;
#define X(n) PFN_##n n = nullptr;
XR_FUNCS(X)
#undef X

XrInstance g_inst = XR_NULL_HANDLE;
XrSystemId g_sys = XR_NULL_SYSTEM_ID;
XrSession g_ses = XR_NULL_HANDLE;
XrSpace g_room = XR_NULL_HANDLE, g_local = XR_NULL_HANDLE;   // the headset's own space, and the one everything is placed in (face_forward)
bool g_face = false;        // the game just came to the front: look where forward is
struct Chain { XrSwapchain h = XR_NULL_HANDLE; std::vector<XrSwapchainImageVulkan2KHR> imgs; int w = 0, h_px = 0, used_w = 0, used_h = 0; bool filled = false, keep = false; };
Chain g_chain[LAYERS];
bool g_running = false, g_begun = false;
XrFrameState g_fs{XR_TYPE_FRAME_STATE};

uint32_t g_layers = 0;                               // pictures the headset puts together, last frame
float g_last_work = 0, g_work_now = 0;                                // ms, the picture before
double g_ms_image = 0, g_ms_end = 0, g_ms_pad = 0, g_ms_begin = 0, g_ms_release = 0, g_ms_pose = 0, g_ms_events = 0;   // for the [XR] line: waiting for an image, handing the frame over, controllers
struct Timed { double& t; clk::time_point a = clk::now(); ~Timed() { t += std::chrono::duration<double, std::milli>(clk::now() - a).count(); } };

PFN_xrGetDisplayRefreshRateFB g_get_rate = nullptr;
PFN_xrRequestDisplayRefreshRateFB g_ask_rate = nullptr;   // XR_FB_display_refresh_rate
std::vector<float> g_rates;
int g_asked_rate = 0;       // 0 = to ask (again)
clk::time_point g_rate_look{};
bool g_focus = false;       // the game is in front: only then does the headset follow its wish for a rate
uint32_t g_warp_w = 0, g_warp_h = 0;   // space warp: the size it wants for one eye, 0 = it has none
VkFormat g_warp_depth = VK_FORMAT_UNDEFINED; float g_warp_range[2] = {0.1f, 100.f};
bool g_can_dim = false;   // the headset can show the scene darker (psp_vr::fade)
bool ok(XrResult r, const char* what) {
    if (XR_FAILED(r)) std::fprintf(stderr, "[XR] %s failed (%d)\n", what, int(r));
    return XR_SUCCEEDED(r);
}

// ---- Controllers: the headset's controllers act as a virtual gamepad, so remapping, prompts and the settings menu work as usual ----
enum { A_A, A_B, A_X, A_Y, A_MENU, A_LCLICK, A_RCLICK, A_LTRIG, A_RTRIG, A_LGRIP, A_RGRIP, A_LSTICK, A_RSTICK, A_FACE, A_FACE_AT, A_N };
XrActionSet g_set = XR_NULL_HANDLE;
XrAction g_act[A_N] = {}, g_buzz = XR_NULL_HANDLE;
SDL_Joystick* g_pad = nullptr;
std::atomic<float> g_shake{0.f};   // how strongly the controllers are to vibrate now (vibrate)

// Where each action is on a controller; null: it has none. The paths under /user/hand/.
struct Pad { const char* profile; const char* ext; const char* at[A_N]; };
constexpr Pad kPads[] = {
    {"oculus/touch_controller", nullptr, {"right/input/a/click", "right/input/b/click", "left/input/x/click", "left/input/y/click", "left/input/menu/click", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/value", "right/input/squeeze/value", "left/input/thumbstick", "right/input/thumbstick", nullptr, nullptr}},
    {"bytedance/pico4_controller", "XR_BD_controller_interaction", {"right/input/a/click", "right/input/b/click", "left/input/x/click", "left/input/y/click", "left/input/menu/click", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/value", "right/input/squeeze/value", "left/input/thumbstick", "right/input/thumbstick", nullptr, nullptr}},
    {"hp/mixed_reality_controller", "XR_EXT_hp_mixed_reality_controller", {"right/input/a/click", "right/input/b/click", "left/input/x/click", "left/input/y/click", "left/input/menu/click", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/value", "right/input/squeeze/value", "left/input/thumbstick", "right/input/thumbstick", nullptr, nullptr}},
    {"htc/vive_cosmos_controller", "XR_HTC_vive_cosmos_controller_interaction", {"right/input/a/click", "right/input/b/click", "left/input/x/click", "left/input/y/click", "left/input/menu/click", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/click", "right/input/squeeze/click", "left/input/thumbstick", "right/input/thumbstick", nullptr, nullptr}},
    {"htc/vive_focus3_controller", "XR_HTC_vive_focus3_controller_interaction", {"right/input/a/click", "right/input/b/click", "left/input/x/click", "left/input/y/click", "left/input/menu/click", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/click", "right/input/squeeze/click", "left/input/thumbstick", "right/input/thumbstick", nullptr, nullptr}},
    // Valve Index: A and B on both hands, no menu button for the game: a press on the left trackpad. The grips by force: a hand always touches them.
    {"valve/index_controller", nullptr, {"right/input/a/click", "right/input/b/click", "left/input/a/click", "left/input/b/click", "left/input/trackpad/force", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/force", "right/input/squeeze/force", "left/input/thumbstick", "right/input/thumbstick", nullptr, nullptr}},
    // No face buttons: the right trackpad, pressed at the side where the button is on a pad (A_FACE)
    {"microsoft/motion_controller", nullptr, {nullptr, nullptr, nullptr, nullptr, "left/input/menu/click", "left/input/thumbstick/click", "right/input/thumbstick/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/click", "right/input/squeeze/click", "left/input/thumbstick", "right/input/thumbstick", "right/input/trackpad/click", "right/input/trackpad"}},
    {"htc/vive_controller", nullptr, {nullptr, nullptr, nullptr, nullptr, "left/input/menu/click", "left/input/trackpad/click", "right/input/menu/click",
     "left/input/trigger/value", "right/input/trigger/value", "left/input/squeeze/click", "right/input/squeeze/click", "left/input/trackpad", "right/input/trackpad", "right/input/trackpad/click", "right/input/trackpad"}},
    {"khr/simple_controller", nullptr, {"right/input/select/click", nullptr, nullptr, nullptr, "left/input/menu/click", nullptr, "right/input/menu/click", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr}},
};
std::vector<const char*> g_exts;   // the instance's extensions

bool make_actions() {
    static const struct { const char* name; XrActionType type; } defs[A_N] = {
        {"cross", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"circle", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"square", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"triangle", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {"start", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"select", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"camera", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {"l_button", XR_ACTION_TYPE_FLOAT_INPUT}, {"r_button", XR_ACTION_TYPE_FLOAT_INPUT}, {"left_grip", XR_ACTION_TYPE_FLOAT_INPUT}, {"right_grip", XR_ACTION_TYPE_FLOAT_INPUT},
        {"left_stick", XR_ACTION_TYPE_VECTOR2F_INPUT}, {"right_stick", XR_ACTION_TYPE_VECTOR2F_INPUT}, {"face", XR_ACTION_TYPE_BOOLEAN_INPUT}, {"face_place", XR_ACTION_TYPE_VECTOR2F_INPUT},
    };
    XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(si.actionSetName, "game"); std::strcpy(si.localizedActionSetName, "Game");
    if (!ok(xrCreateActionSet(g_inst, &si, &g_set), "xrCreateActionSet")) return false;
    for (int i = 0; i < A_N; i++) {
        XrActionCreateInfo ai{XR_TYPE_ACTION_CREATE_INFO};
        ai.actionType = defs[i].type; std::strcpy(ai.actionName, defs[i].name); std::strcpy(ai.localizedActionName, defs[i].name);
        if (!ok(xrCreateAction(g_set, &ai, &g_act[i]), defs[i].name)) return false;
    }
    XrActionCreateInfo hi{XR_TYPE_ACTION_CREATE_INFO};
    hi.actionType = XR_ACTION_TYPE_VIBRATION_OUTPUT; std::strcpy(hi.actionName, "vibration"); std::strcpy(hi.localizedActionName, "Vibration");
    if (!ok(xrCreateAction(g_set, &hi, &g_buzz), "vibration")) return false;
    for (const Pad& p : kPads) {
        if (p.ext && std::none_of(g_exts.begin(), g_exts.end(), [&](const char* e) { return !std::strcmp(e, p.ext); })) continue;
        std::vector<XrActionSuggestedBinding> b;
        for (int i = 0; i < A_N; i++) if (XrPath at; p.at[i] && XR_SUCCEEDED(xrStringToPath(g_inst, (std::string("/user/hand/") + p.at[i]).c_str(), &at))) b.push_back({g_act[i], at});
        for (const char* hand : {"/user/hand/left/output/haptic", "/user/hand/right/output/haptic"}) if (XrPath at; XR_SUCCEEDED(xrStringToPath(g_inst, hand, &at))) b.push_back({g_buzz, at});
        XrInteractionProfileSuggestedBinding s{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        if (XR_FAILED(xrStringToPath(g_inst, (std::string("/interaction_profiles/") + p.profile).c_str(), &s.interactionProfile))) continue;
        s.suggestedBindings = b.data(); s.countSuggestedBindings = uint32_t(b.size());
        ok(xrSuggestInteractionProfileBindings(g_inst, &s), p.profile);
    }
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1; at.actionSets = &g_set;
    return ok(xrAttachSessionActionSets(g_ses, &at), "xrAttachSessionActionSets");
}

bool act_bool(int a) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO}; gi.action = g_act[a];
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(g_ses, &gi, &s)) && s.isActive && s.currentState;
}
bool act_pressed(int a) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO}; gi.action = g_act[a];
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(g_ses, &gi, &s)) && s.isActive && s.currentState > 0.5f;
}
XrVector2f act_stick(int a) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO}; gi.action = g_act[a];
    XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
    return XR_SUCCEEDED(xrGetActionStateVector2f(g_ses, &gi, &s)) && s.isActive ? s.currentState : XrVector2f{0, 0};
}

// Both hands alike: which of a pad's two motors it was says nothing about a hand. In short pieces, so that one the game forgets to end does so by itself.
void vibrate() {
    static bool on = false; static float last = 0; static clk::time_point t{};
    const float s = g_shake.load(); const auto now = clk::now();
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO}; hi.action = g_buzz;
    if (s <= 0) { if (on) { on = false; xrStopHapticFeedback(g_ses, &hi); } return; }
    if (on && s == last && now - t < std::chrono::milliseconds(50)) return;
    XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION}; v.amplitude = s; v.duration = 100000000; v.frequency = XR_FREQUENCY_UNSPECIFIED;
    on = XR_SUCCEEDED(xrApplyHapticFeedback(g_ses, &hi, reinterpret_cast<const XrHapticBaseHeader*>(&v))); last = s; t = now;
}
int attach_pad() {
#if SDL_VERSION_ATLEAST(2, 24, 0)
    SDL_VirtualJoystickDesc d{}; d.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION; d.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER; d.naxes = 6; d.nbuttons = 15;
    d.Rumble = [](void*, Uint16 low, Uint16 high) { g_shake = float(std::max(low, high)) / 65535.f; return 0; };   // psp_rumble.cpp, SDL ends it with 0, 0
    return SDL_JoystickAttachVirtualEx(&d);
#else
    return SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 15, 0);
#endif
}

void read_controllers() {
    XrActiveActionSet as{g_set, XR_NULL_PATH};
    XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO}; sy.countActiveActionSets = 1; sy.activeActionSets = &as;
    const XrResult r = xrSyncActions(g_ses, &sy);
    if (XR_FAILED(r)) return;   // (not focused: every action reads as released)
    if (!g_pad) {
        const int idx = attach_pad();
        if (idx >= 0) { char id[40]; SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(idx), id, sizeof id); padmap::set_vr_pad(id); }
        g_pad = idx >= 0 ? SDL_JoystickOpen(idx) : nullptr;
        if (!g_pad) {
            static bool told = false;
            if (!told) { told = true; std::fprintf(stderr, "[XR] no virtual gamepad: %s\n", SDL_GetError()); }
            return;
        }
    }
    vibrate();
    {   // PSPRECOMP_XR_TEST_SWITCH=<seconds>: switches the view on its own, for a simulated headset without controllers
        static const int every = std::getenv("PSPRECOMP_XR_TEST_SWITCH") ? std::atoi(std::getenv("PSPRECOMP_XR_TEST_SWITCH")) : 0;
        static auto t = std::chrono::steady_clock::now();
        if (every > 0 && std::chrono::steady_clock::now() - t > std::chrono::seconds(every)) { t = std::chrono::steady_clock::now(); psp_vr::toggle_view(); }
    }

    XrVector2f l = act_stick(A_LSTICK);
    XrVector2f rs = act_stick(A_RSTICK);
    const XrVector2f fp = act_stick(A_FACE_AT);
    const bool face = act_bool(A_FACE), side = std::fabs(fp.x) > std::fabs(fp.y);   // a trackpad pressed where a pad has the button
    if (face) rs = {0, 0};
    const bool settings = psp_settings_menu_open(), fight = psp_vr::scene_drawn() && !psp_vr::menu_open() && !settings;
    uint32_t b = 0;
    auto set = [&](SDL_GameControllerButton k, bool on) { if (on) b |= 1u << k; };
    if (!fight) {   // menus: the left stick is the D-pad
        if (std::fabs(l.x) > std::fabs(l.y)) { set(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, l.x > 0.5f); set(SDL_CONTROLLER_BUTTON_DPAD_LEFT, l.x < -0.5f); }
        else { set(SDL_CONTROLLER_BUTTON_DPAD_UP, l.y > 0.5f); set(SDL_CONTROLLER_BUTTON_DPAD_DOWN, l.y < -0.5f); }
        l = {0, 0};
    }
    set(SDL_CONTROLLER_BUTTON_A, act_bool(A_A) || (face && !side && fp.y <= 0)); set(SDL_CONTROLLER_BUTTON_B, act_bool(A_B) || (face && side && fp.x > 0));
    set(SDL_CONTROLLER_BUTTON_X, act_bool(A_X) || (face && side && fp.x <= 0)); set(SDL_CONTROLLER_BUTTON_Y, act_bool(A_Y) || (face && !side && fp.y > 0));
    set(SDL_CONTROLLER_BUTTON_START, act_bool(A_MENU)); set(SDL_CONTROLLER_BUTTON_LEFTSTICK, act_bool(A_LCLICK));
    set(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, act_pressed(A_LTRIG)); set(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, act_pressed(A_RTRIG));
    set(SDL_CONTROLLER_BUTTON_RIGHTSTICK, act_bool(A_RCLICK));   // both sticks clicked: our settings, as on every pad
    for (int i = 0; i < 15; i++) SDL_JoystickSetVirtualButton(g_pad, i, (b >> i) & 1);
    auto axis = [](float v) { return Sint16(std::clamp(v, -1.f, 1.f) * 32767.f); };
    SDL_JoystickSetVirtualAxis(g_pad, SDL_CONTROLLER_AXIS_LEFTX, axis(l.x)); SDL_JoystickSetVirtualAxis(g_pad, SDL_CONTROLLER_AXIS_LEFTY, axis(-l.y));
    SDL_JoystickSetVirtualAxis(g_pad, SDL_CONTROLLER_AXIS_RIGHTX, axis(rs.x)); SDL_JoystickSetVirtualAxis(g_pad, SDL_CONTROLLER_AXIS_RIGHTY, axis(-rs.y));
    // The grips: dodge and dash (padmap::set_vr_pad). Not in menus, where a hand that just holds the controller would confirm; in our settings they can be bound.
    const bool grips = fight || settings;
    SDL_JoystickSetVirtualAxis(g_pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT, grips && act_pressed(A_LGRIP) ? 32767 : -32768);
    SDL_JoystickSetVirtualAxis(g_pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, grips && act_pressed(A_RGRIP) ? 32767 : -32768);
}

bool place_space(const XrPosef& at) {
    XrReferenceSpaceCreateInfo ri{XR_TYPE_REFERENCE_SPACE_CREATE_INFO}; ri.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; ri.poseInReferenceSpace = at;
    XrSpace s = XR_NULL_HANDLE;
    if (!ok(xrCreateReferenceSpace(g_ses, &ri, &s), "xrCreateReferenceSpace")) return false;
    if (g_local) xrDestroySpace(g_local);
    g_local = s;
    return true;
}
// The headset's "forward" is from its last recentring, maybe in another chair: the fight would be behind the player. When the game comes
// to the front and that is far off, forward becomes where the head points (level). The same when the headset corrects itself or the
// player recentres with its button: the head jumps. False: no pose yet.
bool face_forward() {
    XrViewLocateInfo vl{XR_TYPE_VIEW_LOCATE_INFO}; vl.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; vl.displayTime = g_fs.predictedDisplayTime; vl.space = g_room;
    XrViewState vs{XR_TYPE_VIEW_STATE}; XrView v[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; uint32_t n = 0;
    constexpr XrViewStateFlags both = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    if (!ok(xrLocateViews(g_ses, &vl, &vs, 2, &n, v), "xrLocateViews") || (vs.viewStateFlags & both) != both) return false;
    float p[3], q[4]; const auto &a = v[0].pose, &b = v[1].pose;
    const float o[4] = {a.orientation.x, a.orientation.y, a.orientation.z, a.orientation.w};
    const float m[3] = {0.5f * (a.position.x + b.position.x), 0.5f * (a.position.y + b.position.y), 0.5f * (a.position.z + b.position.z)};
    const bool turn = psp_vr::forward_off(m, o, p, q);
    std::fprintf(stderr, "[XR] head at %.2f,%.2f,%.2f, %.0f degrees from forward%s\n", m[0], m[1], m[2], 114.592f * std::atan2(q[1], q[3]), turn ? ": forward is now where it points" : "");
    place_space(turn ? XrPosef{{q[0], q[1], q[2], q[3]}, {p[0], p[1], p[2]}} : XrPosef{{0, 0, 0, 1}, {0, 0, 0}});
    return true;
}

void poll_events() {
    for (;;) {
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        if (xrPollEvent(g_inst, &ev) != XR_SUCCESS) return;
        if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { SDL_Event q{}; q.type = SDL_QUIT; SDL_PushEvent(&q); }
        if (ev.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) {
            const float hz = reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB&>(ev).toDisplayRefreshRate;
            std::fprintf(stderr, "[XR] display now at %.0f Hz\n", hz); psp_vr::report_rate(hz);
        }
        if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) std::fprintf(stderr, "[XR] the headset moves its forward\n");   // (seen as a jump of the head in next_frame)
        if (ev.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
        const XrSessionState st = reinterpret_cast<const XrEventDataSessionStateChanged&>(ev).state;
        std::fprintf(stderr, "[XR] session state %d\n", int(st));
        g_focus = st == XR_SESSION_STATE_FOCUSED; if (g_focus) { g_asked_rate = 0; g_face = true; }
        if (st == XR_SESSION_STATE_READY) {
            XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO}; bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            g_running = ok(xrBeginSession(g_ses, &bi), "xrBeginSession");
        } else if (st == XR_SESSION_STATE_STOPPING) {
            g_running = false;
            ok(xrEndSession(g_ses), "xrEndSession");
        } else if (st == XR_SESSION_STATE_EXITING || st == XR_SESSION_STATE_LOSS_PENDING) {
            g_running = false;
            SDL_Event q{}; q.type = SDL_QUIT; SDL_PushEvent(&q);
        }
    }
}

template <class F> bool load(const char* name, F& f, XrInstance inst) {
    PFN_xrVoidFunction p = nullptr;
    if (XR_FAILED(xrGetInstanceProcAddr(inst, name, &p)) || !p) return false;
    f = reinterpret_cast<F>(p);
    return true;
}
#ifndef __ANDROID__
bool steamvr_running() {
#ifdef _WIN32
    const HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); if (h == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e; e.dwSize = sizeof e; bool found = false;
    for (BOOL more = Process32FirstW(h, &e); more && !found; more = Process32NextW(h, &e)) found = !_wcsicmp(e.szExeFile, L"vrserver.exe");
    CloseHandle(h);
    return found;
#else
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) { std::ifstream f(it->path() / "comm"); std::string s; if (std::getline(f, s) && s == "vrserver") return true; }
    return false;
#endif
}
// No loader library: ask the active headset software directly, as the loader would (without API layers). quiet: only software that this does not start, no log.
bool open_runtime(std::string* err, PFN_xrGetInstanceProcAddr* out, bool quiet = false) {
    std::vector<std::string> places;
#ifdef _WIN32
    if (const char* own = std::getenv("XR_RUNTIME_JSON"); own && own[0]) places.push_back(own);
    wchar_t w[1024]; DWORD len = sizeof w;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime", RRF_RT_REG_SZ, nullptr, w, &len) == ERROR_SUCCESS) {
        char u[3072]; if (WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, nullptr, nullptr) > 0) places.push_back(u);
    }
#else
    places = manifest_places(std::getenv("XR_RUNTIME_JSON"), std::getenv("XDG_CONFIG_HOME"), std::getenv("HOME"), std::getenv("XDG_CONFIG_DIRS"));
#endif
    *err = "no headset software (OpenXR runtime) is set up on this PC";
    for (std::string path : places) {
#ifdef _WIN32
        const auto wide = [](const std::string& u) { wchar_t b[1024]; return std::wstring(MultiByteToWideChar(CP_UTF8, 0, u.c_str(), -1, b, 1024) > 0 ? b : L""); };
        std::ifstream f(wide(path).c_str());
#else
        if (char* real = realpath(path.c_str(), nullptr)) { path = real; std::free(real); }   // active_runtime.json is often a link: the library is found from where it points
        std::ifstream f(path);
#endif
        if (!f) continue;
        const std::string json(std::istreambuf_iterator<char>(f), {}), lib = manifest_library(json, path);
        if (quiet && manifest_steamvr(json) && !steamvr_running()) { *err = "SteamVR is not running"; continue; }
        if (lib.empty()) { *err = "the headset software's file " + path + " names no library"; continue; }
#ifdef _WIN32
        const std::wstring wl = wide(lib);
        HMODULE so = LoadLibraryExW(wl.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);   // its own folder first, for the libraries it needs
        if (!so) so = LoadLibraryW(wl.c_str());
        const auto negotiate = so ? reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(reinterpret_cast<void*>(GetProcAddress(so, "xrNegotiateLoaderRuntimeInterface"))) : nullptr;
#else
        void* so = SDL_LoadObject(lib.c_str());
        const auto negotiate = so ? reinterpret_cast<PFN_xrNegotiateLoaderRuntimeInterface>(SDL_LoadFunction(so, "xrNegotiateLoaderRuntimeInterface")) : nullptr;
#endif
        XrNegotiateLoaderInfo li{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION, sizeof(XrNegotiateLoaderInfo), 1, XR_CURRENT_LOADER_RUNTIME_VERSION, XR_MAKE_VERSION(1, 0, 0), XR_MAKE_VERSION(1, 0x3ff, 0xfff)};
        XrNegotiateRuntimeRequest rq{}; rq.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST; rq.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION; rq.structSize = sizeof rq;
        if (!negotiate || XR_FAILED(negotiate(&li, &rq)) || !rq.getInstanceProcAddr) { *err = "the headset software " + lib + " could not be opened"; continue; }
        *out = rq.getInstanceProcAddr;
        if (!quiet) std::fprintf(stderr, "[XR] headset software %s\n", lib.c_str());
        return true;
    }
    return false;
}
#endif
}  // namespace

bool active() { return g_ses != XR_NULL_HANDLE; }
void panel_size(int* w, int* h) { *w = 1440; *h = 816; }   // 3x: about what the panel covers on a Quest 3

bool start(std::string* err) {
    auto fail = [&](const std::string& m) { *err = m; if (g_inst) { xrDestroyInstance(g_inst); g_inst = XR_NULL_HANDLE; } return false; };
    void* lib = nullptr;
    for (const char* n : {static_cast<const char*>(std::getenv("PSPRECOMP_XR_LOADER")), "libopenxr_loader.so", "libopenxr_loader.so.1", "openxr_loader.dll"})
        if (n && !lib) lib = SDL_LoadObject(n);
    if (lib) xrGetInstanceProcAddr = reinterpret_cast<PFN_xrGetInstanceProcAddr>(SDL_LoadFunction(lib, "xrGetInstanceProcAddr"));
#ifdef __ANDROID__
    if (!xrGetInstanceProcAddr) return fail("the OpenXR loader was not found");
#else
    if (std::string why; !xrGetInstanceProcAddr && !open_runtime(&why, &xrGetInstanceProcAddr)) return fail(why);
#endif
    std::vector<const char*>& ext = g_exts; ext = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
#ifdef __ANDROID__
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    JavaVM* vm = nullptr; env->GetJavaVM(&vm);
    static jobject activity = env->NewGlobalRef(static_cast<jobject>(SDL_AndroidGetActivity()));
    PFN_xrInitializeLoaderKHR init = nullptr;
    if (!load("xrInitializeLoaderKHR", init, XR_NULL_HANDLE)) return fail("the OpenXR loader has no xrInitializeLoaderKHR");
    XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR}; li.applicationVM = vm; li.applicationContext = activity;
    if (XR_FAILED(init(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&li)))) return fail("xrInitializeLoaderKHR failed");
    XrInstanceCreateInfoAndroidKHR ai{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR}; ai.applicationVM = vm; ai.applicationActivity = activity;
    ci.next = &ai; ext.push_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
#endif
    if (!load("xrCreateInstance", xrCreateInstance, XR_NULL_HANDLE) || !load("xrEnumerateInstanceExtensionProperties", xrEnumerateInstanceExtensionProperties, XR_NULL_HANDLE))
        return fail("the OpenXR loader is incomplete");
    uint32_t n = 0;
    if (XR_FAILED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr))) return fail("no OpenXR runtime (no headset software) on this device");
    std::vector<XrExtensionProperties> have(n, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, n, &n, have.data());
    auto want = [&](const char* name) {
        for (const auto& e : have) if (!std::strcmp(e.extensionName, name)) { ext.push_back(name); return true; }
        return false;
    };
    for (const Pad& p : kPads) if (p.ext) want(p.ext);
    const bool perf = want(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    g_can_dim = want(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
    want(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    const bool warp = want(XR_FB_SPACE_WARP_EXTENSION_NAME);
#ifdef __ANDROID__
    want(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
#endif
    std::snprintf(ci.applicationInfo.applicationName, sizeof ci.applicationInfo.applicationName, "%s", psp_window_title());
    std::strcpy(ci.applicationInfo.engineName, "psprecomp");
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = uint32_t(ext.size()); ci.enabledExtensionNames = ext.data();
    XrResult r = xrCreateInstance(&ci, &g_inst);
    if (XR_FAILED(r)) return fail(r == XR_ERROR_RUNTIME_UNAVAILABLE || r == XR_ERROR_RUNTIME_FAILURE ? "the headset software is not running; start it, then the game" : "the headset software refused the game (xrCreateInstance " + std::to_string(int(r)) + ")");
#define X(f) if (!load(#f, f, g_inst)) return fail("OpenXR runtime without " #f);
    XR_FUNCS(X)
#undef X
    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO}; si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    r = xrGetSystem(g_inst, &si, &g_sys);
    if (XR_FAILED(r)) { std::fprintf(stderr, "[XR] xrGetSystem: %d\n", int(r)); return fail("no headset is connected; connect it, then start the game again"); }
    XrViewConfigurationView v[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    r = xrEnumerateViewConfigurationViews(g_inst, g_sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, v);
    if (XR_FAILED(r)) return fail("no stereo views (" + std::to_string(int(r)) + ")");
    XrGraphicsRequirementsVulkan2KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    if (XR_FAILED(xrGetVulkanGraphicsRequirements2KHR(g_inst, g_sys, &req))) return fail("xrGetVulkanGraphicsRequirements2KHR failed");
    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES}; xrGetInstanceProperties(g_inst, &ip);
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES}; XrSystemSpaceWarpPropertiesFB wp{XR_TYPE_SYSTEM_SPACE_WARP_PROPERTIES_FB};
    if (warp) sp.next = &wp;
    if (XR_SUCCEEDED(xrGetSystemProperties(g_inst, g_sys, &sp))) { g_warp_w = wp.recommendedMotionVectorImageRectWidth; g_warp_h = wp.recommendedMotionVectorImageRectHeight; }
    if (g_warp_w) std::fprintf(stderr, "[XR] space warp, motion pictures of %ux%u per eye\n", g_warp_w, g_warp_h);
    std::fprintf(stderr, "[XR] runtime %s, headset %s, wants %ux%u per eye%s\n", ip.runtimeName, sp.systemName, v[0].recommendedImageRectWidth, v[0].recommendedImageRectHeight, perf ? ", performance levels" : "");
    return true;
}

#ifndef __ANDROID__
}  // namespace psp_xr
// Everything of its own: the functions above belong to the session of this run.
bool psp_vr::headset_present() {
    if (psp_xr::g_inst != XR_NULL_HANDLE) return true;
    std::string err; PFN_xrGetInstanceProcAddr get = nullptr;
    if (!psp_xr::open_runtime(&err, &get, true)) return false;
    const auto fn = [&](const char* name, XrInstance inst, auto& f) { PFN_xrVoidFunction p = nullptr; if (XR_FAILED(get(inst, name, &p)) || !p) return false; f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(p); return true; };
    PFN_xrCreateInstance create; PFN_xrGetSystem system; PFN_xrDestroyInstance destroy; XrInstance inst = XR_NULL_HANDLE;
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    std::snprintf(ci.applicationInfo.applicationName, sizeof ci.applicationInfo.applicationName, "%s", psp_window_title());
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    if (!fn("xrCreateInstance", XR_NULL_HANDLE, create) || XR_FAILED(create(&ci, &inst))) return false;
    if (!fn("xrDestroyInstance", inst, destroy)) return false;
    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO}; si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY; XrSystemId id;
    const bool seen = fn("xrGetSystem", inst, system) && XR_SUCCEEDED(system(inst, &si, &id));
    destroy(inst);
    return seen;
}
namespace psp_xr {
#endif

VkResult create_instance(const VkInstanceCreateInfo* info, VkInstance* out) {
    XrVulkanInstanceCreateInfoKHR ci{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    ci.systemId = g_sys; ci.pfnGetInstanceProcAddr = vkGetInstanceProcAddr; ci.vulkanCreateInfo = info;
    VkResult vr = VK_ERROR_INITIALIZATION_FAILED;
    return ok(xrCreateVulkanInstanceKHR(g_inst, &ci, out, &vr), "xrCreateVulkanInstanceKHR") ? vr : (vr ? vr : VK_ERROR_INITIALIZATION_FAILED);
}
VkPhysicalDevice physical_device(VkInstance inst) {
    XrVulkanGraphicsDeviceGetInfoKHR gi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR}; gi.systemId = g_sys; gi.vulkanInstance = inst;
    VkPhysicalDevice d = VK_NULL_HANDLE;
    ok(xrGetVulkanGraphicsDevice2KHR(g_inst, &gi, &d), "xrGetVulkanGraphicsDevice2KHR");
    return d;
}
VkResult create_device(VkPhysicalDevice phys, const VkDeviceCreateInfo* info, VkDevice* out) {
    XrVulkanDeviceCreateInfoKHR ci{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    ci.systemId = g_sys; ci.pfnGetInstanceProcAddr = vkGetInstanceProcAddr; ci.vulkanPhysicalDevice = phys; ci.vulkanCreateInfo = info;
    VkResult vr = VK_ERROR_INITIALIZATION_FAILED;
    return ok(xrCreateVulkanDeviceKHR(g_inst, &ci, out, &vr), "xrCreateVulkanDeviceKHR") ? vr : (vr ? vr : VK_ERROR_INITIALIZATION_FAILED);
}

bool create_session(VkInstance inst, VkPhysicalDevice phys, VkDevice dev, uint32_t qf, std::string* err) {
    XrGraphicsBindingVulkan2KHR gb{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    gb.instance = inst; gb.physicalDevice = phys; gb.device = dev; gb.queueFamilyIndex = qf; gb.queueIndex = 0;
    XrSessionCreateInfo ci{XR_TYPE_SESSION_CREATE_INFO}; ci.next = &gb; ci.systemId = g_sys;
    if (!ok(xrCreateSession(g_inst, &ci, &g_ses), "xrCreateSession")) { g_ses = XR_NULL_HANDLE; *err = "xrCreateSession failed"; return false; }
    XrReferenceSpaceCreateInfo ri{XR_TYPE_REFERENCE_SPACE_CREATE_INFO}; ri.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; ri.poseInReferenceSpace.orientation.w = 1.f;
    // The picture holds sRGB-encoded values, so the image is an sRGB one, drawn with the values decoded (xr_copy in vkgl_core.cpp).
    uint32_t n = 0; xrEnumerateSwapchainFormats(g_ses, 0, &n, nullptr);
    std::vector<int64_t> f(n); xrEnumerateSwapchainFormats(g_ses, n, &n, f.data());
    const auto has = [&](VkFormat x) { return std::find(f.begin(), f.end(), int64_t(x)) != f.end(); };
    for (const VkFormat d : {VK_FORMAT_D16_UNORM, VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT}) if (has(d)) g_warp_depth = d;   // (the last one it has)
    if (!has(VK_FORMAT_R16G16B16A16_SFLOAT) || g_warp_depth == VK_FORMAT_UNDEFINED) g_warp_w = 0;
    const bool has_fmt = std::find(f.begin(), f.end(), int64_t(VK_FORMAT_R8G8B8A8_SRGB)) != f.end();
    if (!has_fmt || !ok(xrCreateReferenceSpace(g_ses, &ri, &g_room), "xrCreateReferenceSpace") || !place_space(ri.poseInReferenceSpace) || !make_actions()) {
        *err = has_fmt ? "could not set up the headset session" : "the headset has no RGBA8 sRGB images"; return false;
    }
    PFN_xrPerfSettingsSetPerformanceLevelEXT level = nullptr;
    const char* b = std::getenv("PSPRECOMP_XR_BOOST");   // 1: the highest level, 0: ask for none
    if (!(b && b[0] == '0') && load("xrPerfSettingsSetPerformanceLevelEXT", level, g_inst)) {
        const XrPerfSettingsLevelEXT l = b && b[0] == '1' ? XR_PERF_SETTINGS_LEVEL_BOOST_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
        ok(level(g_ses, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, l), "CPU level");
        ok(level(g_ses, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, l), "GPU level");
    }
#ifdef __ANDROID__
    PFN_xrSetAndroidApplicationThreadKHR set_thread = nullptr;   // this is the render thread: a fast core and a high priority
    if (load("xrSetAndroidApplicationThreadKHR", set_thread, g_inst)) ok(set_thread(g_ses, XR_ANDROID_THREAD_TYPE_RENDERER_MAIN_KHR, uint32_t(gettid())), "xrSetAndroidApplicationThreadKHR");
#endif
    PFN_xrEnumerateDisplayRefreshRatesFB list = nullptr;
    if (load("xrEnumerateDisplayRefreshRatesFB", list, g_inst) && load("xrGetDisplayRefreshRateFB", g_get_rate, g_inst) && load("xrRequestDisplayRefreshRateFB", g_ask_rate, g_inst)) {
        uint32_t k = 0; list(g_ses, 0, &k, nullptr); g_rates.resize(k);
        if (!k || !ok(list(g_ses, k, &k, g_rates.data()), "display rates")) k = 0;
        g_rates.resize(k);
        float hz = 0; if (XR_SUCCEEDED(g_get_rate(g_ses, &hz))) psp_vr::report_rate(hz);
        psp_vr::report_rates(g_rates.data(), int(k));
        std::fprintf(stderr, "[XR] display at %.0f Hz, can do", hz); for (float r : g_rates) std::fprintf(stderr, " %.0f", r); std::fprintf(stderr, "\n");
    }
    const char* v = std::getenv("PSPRECOMP_XR_VIEW");
    ge_texture_want_ids(true);   // the parts of the fight HUD are told apart by their textures
    psp_vr::start_headset(v && v[0] == '2' ? psp_vr::Mode::Arena : v && v[0] == '3' ? psp_vr::Mode::Window : psp_vr::Mode::GameCamera);
    return true;
}

void end_session() {
    if (!g_ses) return;
    set_async(false);   // no wait may be left in the session
    for (Chain& c : g_chain) { if (c.h) xrDestroySwapchain(c.h); c = Chain{}; }
    for (XrSpace* s : {&g_local, &g_room}) { if (*s) xrDestroySpace(*s); *s = XR_NULL_HANDLE; }
    if (g_set) { xrDestroyActionSet(g_set); g_set = XR_NULL_HANDLE; }
    ok(xrDestroySession(g_ses), "xrDestroySession");
    g_ses = XR_NULL_HANDLE; g_running = g_begun = g_focus = false;
    psp_vr::stop_headset();
}
void stop() { end_session(); if (g_inst) { xrDestroyInstance(g_inst); g_inst = XR_NULL_HANDLE; } }

bool size_changes(Layer l, int w, int h) {
    const Chain& c = g_chain[l];
    return c.h && (l == SCENE ? w > c.w || h > c.h_px : w != c.w || h != c.h_px);
}

VkImage acquire(Layer l, int w, int h, int* iw, int* ih) {
    if (!g_begun || !g_fs.shouldRender) return VK_NULL_HANDLE;
    Chain& c = g_chain[l];
    if (size_changes(l, w, h)) { xrDestroySwapchain(c.h); c = Chain{}; }
    if (!c.h) {
        XrSwapchainCreateInfo sc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        if (l == DEPTH) sc.usageFlags = XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sc.format = l == MOTION ? VK_FORMAT_R16G16B16A16_SFLOAT : l == DEPTH ? g_warp_depth : VK_FORMAT_R8G8B8A8_SRGB; sc.sampleCount = 1; sc.width = uint32_t(w); sc.height = uint32_t(h); sc.faceCount = sc.arraySize = sc.mipCount = 1;
        if (!ok(xrCreateSwapchain(g_ses, &sc, &c.h), "xrCreateSwapchain")) { c = Chain{}; return VK_NULL_HANDLE; }
        c.w = w; c.h_px = h;
        uint32_t n = 0; xrEnumerateSwapchainImages(c.h, 0, &n, nullptr);
        c.imgs.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        xrEnumerateSwapchainImages(c.h, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(c.imgs.data()));
        std::fprintf(stderr, "[XR] %s pictures %dx%d\n", l == SCENE ? "scene" : l == HUD ? "HUD" : l == MOTION ? "motion" : l == DEPTH ? "depth" : "panel", w, h);
    }
    Timed tm{g_ms_image};
    uint32_t i = 0;
    XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (!ok(xrAcquireSwapchainImage(c.h, &ai, &i), "xrAcquireSwapchainImage")) return VK_NULL_HANDLE;
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; wi.timeout = XR_INFINITE_DURATION;
    if (!ok(xrWaitSwapchainImage(c.h, &wi), "xrWaitSwapchainImage")) return VK_NULL_HANDLE;
    c.filled = true; c.used_w = w; c.used_h = h; *iw = c.w; *ih = c.h_px;
    return c.imgs[i].image;
}

bool can_warp() { return g_ses && g_warp_w; }
void warp_size(int* w, int* h) { *w = int(g_warp_w) * 2; *h = int(g_warp_h); }
VkFormat warp_depth_format(VkFormat otherwise) { return can_warp() ? g_warp_depth : otherwise; }
void set_warp_range(float z_near, float z_far) { const float k = psp_vr::mode() == psp_vr::Mode::Arena ? psp_vr::config().world_scale : 1.f; g_warp_range[0] = z_near * k; g_warp_range[1] = z_far * k; }
void keep_hud() { Chain& c = g_chain[HUD]; c.keep = c.h && c.used_w; }   // the image released last is shown once more
static unsigned g_hud_parts = 0;
void set_hud_parts(unsigned parts) { g_hud_parts = parts; }
static constexpr int kHudQuads = 32, kMaxLayers = 16;   // (as many as a Quest takes)
static constexpr int kThick = 6;
void end_frame() {
    if (!g_begun) return;
    g_begun = false;
    const psp_vr::Eyes& s = psp_vr::eyes_shown();
    Chain &sc = g_chain[SCENE], &pc = g_chain[PANEL];
    const bool hud = g_chain[HUD].filled || g_chain[HUD].keep; g_chain[HUD].keep = false;
    XrCompositionLayerProjectionView pv[2];
    for (int e = 0; e < 2; e++) {
        pv[e] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        const psp_vr::Eye& y = s.eye[e];
        pv[e].pose = {{y.quat[0], y.quat[1], y.quat[2], y.quat[3]}, {y.pos[0], y.pos[1], y.pos[2]}};
        pv[e].fov = {y.fov[0], y.fov[1], y.fov[2], y.fov[3]};
        pv[e].subImage.swapchain = sc.h;
        pv[e].subImage.imageRect = {{e * sc.used_w / 2, 0}, {sc.used_w / 2, sc.used_h}};
    }
    const Chain &mc = g_chain[MOTION], &dc = g_chain[DEPTH];
    XrCompositionLayerSpaceWarpInfoFB sw[2];
    if (mc.filled && dc.filled) psp_vr::note_warp();
    if (mc.filled && dc.filled) for (int e = 0; e < 2; e++) {
        sw[e] = {XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB};
        const XrRect2Di r{{e * mc.w / 2, 0}, {mc.w / 2, mc.h_px}};
        sw[e].motionVectorSubImage.swapchain = mc.h; sw[e].motionVectorSubImage.imageRect = r;
        sw[e].depthSubImage.swapchain = dc.h; sw[e].depthSubImage.imageRect = r;
        sw[e].appSpaceDeltaPose.orientation.w = 1.f;
        sw[e].minDepth = 0.f; sw[e].maxDepth = 1.f; sw[e].nearZ = g_warp_range[0]; sw[e].farZ = g_warp_range[1];
        pv[e].next = &sw[e];
    }
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION}; layer.space = g_local; layer.viewCount = 2; layer.views = pv;
    // The panel stands in the room, so it does not follow the head; over a fight it is see-through (premultiplied alpha).
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD}; quad.space = g_local; quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    const psp_vr::Room* room = psp_vr::room_shown();
    if ((sc.filled && !room) || hud) quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    quad.subImage.swapchain = pc.h; quad.subImage.imageRect = {{0, 0}, {pc.w, pc.h_px}};
    quad.pose.orientation.w = 1.f; quad.pose.position.z = -psp_vr::config().panel_dist;
    psp_vr::panel_metres(&quad.size.width, &quad.size.height);
    XrCompositionLayerColorScaleBiasKHR dim{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
    const float bright = room ? 1.f : psp_vr::fade();
    if (g_can_dim && bright < 1.f) { dim.colorScale = {bright, bright, bright, 1.f}; layer.next = &dim; }
    const bool scene = sc.filled && s.valid && (bright >= 1.f || (g_can_dim ? bright > 0.f : bright > 0.5f));
    const XrCompositionLayerBaseHeader* layers[kHudQuads + kThick + 4]; uint32_t n = 0;
    // The game's 2D over a fight, or a menu in layers: each part from its cell to its own place (psp_vr::HudPart), or the whole picture on the panel's place
    Chain& hc = g_chain[HUD];
    XrCompositionLayerQuad part[kHudQuads];
    const int parts = !hud ? 0 : s.split || s.layers ? std::min(kHudQuads, psp_vr::hud_parts()) : 1;
    for (int i = 0; i < parts; i++) {
        const psp_vr::HudPart& c = psp_vr::hud_part(i); int x, y; psp_vr::hud_cell(i, &x, &y);
        part[i] = quad;
        part[i].subImage.swapchain = hc.h;
        const int k = hc.w / 480;
        part[i].subImage.imageRect = {{x * k + 1, y * k + 1}, {c.w * k - 2, c.h * k - 2}};   // (a pixel in: nothing of the neighbours)
        if (!s.split && !s.layers) continue;
        float p[3], q[4], size[2]; psp_vr::hud_part_place(c, p, q, size);
        part[i].pose = {{q[0], q[1], q[2], q[3]}, {p[0], p[1], p[2]}}; part[i].size = {size[0], size[1]};
    }
    XrCompositionLayerQuad win[2];
    if (scene && s.window && !room) for (int e = 0; e < 2; e++) {   // a window at the panel's place, each eye with its own picture in it
        win[e] = quad; psp_vr::window_metres(&win[e].size.width, &win[e].size.height); win[e].layerFlags = 0; win[e].eyeVisibility = e ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT;
        win[e].subImage = pv[e].subImage; layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&win[e]);
    }
    else if (scene) layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
    // A thick piece (psp_vr::Piece::depth): darker copies of it behind it, as many as there are layers left
    XrCompositionLayerQuad side[kThick];
    XrCompositionLayerColorScaleBiasKHR shade{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR}; shade.colorScale = {0.26f, 0.23f, 0.2f, 1.f};
    int left = kMaxLayers - 1 - int(n); for (int i = 0; i < parts; i++) left -= g_hud_parts >> i & 1;
    for (int i = 0; i < parts; i++) if (g_hud_parts >> i & 1) {
        const float depth = room && psp_vr::hud_part(i).room == 2 ? room->piece[psp_vr::hud_part(i).piece].depth : 0.f;
        const int copies = depth > 0.f ? std::clamp(left, 0, kThick) : 0; left -= copies;
        for (int c = copies; c > 0; c--) {
            XrCompositionLayerQuad& q = side[c - 1]; q = part[i]; if (g_can_dim) q.next = &shade;
            const XrQuaternionf& o = q.pose.orientation; const float back = depth * float(c) / float(copies);
            q.pose.position.x -= back * 2 * (o.x * o.z + o.w * o.y); q.pose.position.y -= back * 2 * (o.y * o.z - o.w * o.x); q.pose.position.z -= back * (1 - 2 * (o.x * o.x + o.y * o.y));
            layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q);
        }
        layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&part[i]);
    }
    if (float p[3], q[4], size[2]; s.layers && psp_vr::room_panel(p, q, size)) { quad.pose = {{q[0], q[1], q[2], q[3]}, {p[0], p[1], p[2]}}; quad.size = {size[0], size[1]}; }
    if (pc.filled) layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
    { Timed tr{g_ms_release}; for (Chain& c : g_chain) if (c.filled) { XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; ok(xrReleaseSwapchainImage(c.h, &ri), "xrReleaseSwapchainImage"); c.filled = false; } }
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = g_fs.predictedDisplayTime; ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE; ei.layerCount = g_layers = n; ei.layers = layers;
    Timed tm{g_ms_end};
    ok(xrEndFrame(g_ses, &ei), "xrEndFrame");
}

// Android: the headset gives a thread the app names a better place among its cores. PSPRECOMP_XR_THREADS=0: only the render thread is named. (The Quest 3 refuses
// XR_ANDROID_THREAD_TYPE_RENDERER_WORKER_KHR for the helper that records draws.)
#ifdef __ANDROID__
static void name_thread(XrAndroidThreadTypeKHR type, int tid) {
    static const bool on = [] { const char* e = std::getenv("PSPRECOMP_XR_THREADS"); return !(e && e[0] == '0'); }();
    PFN_xrSetAndroidApplicationThreadKHR f = nullptr;
    if (on && g_ses && load("xrSetAndroidApplicationThreadKHR", f, g_inst) && ok(f(g_ses, type, uint32_t(tid)), "xrSetAndroidApplicationThreadKHR")) std::fprintf(stderr, "[XR] thread %d named as type %d\n", tid, int(type));
}
#endif

// The wait for the headset's rhythm on a thread of its own (set_async). Only xrWaitFrame runs there; everything else of a picture stays on the render thread.
static struct Waiter {
    std::thread th; std::mutex mu; std::condition_variable cv;
    bool asked = false, done = false, quit = false, good = false; XrFrameState fs{XR_TYPE_FRAME_STATE}; clk::time_point at{};
    void run() {
        std::unique_lock<std::mutex> lk(mu);
        for (;;) {
            cv.wait(lk, [&] { return asked || quit; });
            if (quit) return;
            lk.unlock();
            XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO}; XrFrameState f{XR_TYPE_FRAME_STATE};
            const bool g = ok(xrWaitFrame(g_ses, &wi, &f), "xrWaitFrame");
            lk.lock();
            fs = f; good = g; at = clk::now(); asked = false; done = true; cv.notify_all();
            psp_main_wake();
        }
    }
    void ask() { std::lock_guard<std::mutex> lk(mu); if (!th.joinable()) th = std::thread([this] { run(); }); asked = true; done = false; cv.notify_all(); }
    ~Waiter() { { std::lock_guard<std::mutex> lk(mu); quit = true; } cv.notify_all(); if (th.joinable()) th.join(); }
} g_waiter;
static bool g_async = false, g_pending = false;   // pending: asked for and not begun yet
static clk::time_point g_waited = clk::now();                // when the last wait ended
static void waited(bool good, clk::time_point at);

float last_work_ms() { return g_last_work; }
void next_frame() {
#ifdef __ANDROID__
    if (static int named = 0; psp_spike::g_game_tid.load(std::memory_order_relaxed) != named) { named = psp_spike::g_game_tid.load(); name_thread(XR_ANDROID_THREAD_TYPE_APPLICATION_MAIN_KHR, named); }
#endif
    psp_vr::begin_picture();
    { Timed tm{g_ms_events}; poll_events(); }
    if (!g_running) { SDL_Delay(20); return; }   // headset off or another app in front: do not spin
    if (const int hz = psp_vr::wanted_rate(); g_focus && hz && hz != g_asked_rate) {
        g_asked_rate = hz;
        for (float r : g_rates) if (std::lround(r) == hz && ok(g_ask_rate(g_ses, r), "display rate")) std::fprintf(stderr, "[XR] asked for %d Hz\n", hz);
        g_rate_look = clk::now() + std::chrono::seconds(2);
    }
    if (g_rate_look != clk::time_point{} && clk::now() > g_rate_look) {   // did the headset follow?
        g_rate_look = {}; float is = 0;
        if (g_get_rate && XR_SUCCEEDED(g_get_rate(g_ses, &is))) { std::fprintf(stderr, "[XR] display is at %.0f Hz two seconds later\n", is); psp_vr::report_rate(is); }
    }
    { Timed tm{g_ms_pad}; read_controllers(); }
    {   // PSPRECOMP_XR_TEST_FASTBOOT=1: test aid (Monado's simulated headset runs at 20 Hz), only every tenth picture waits for it, every third in a fight
        static const bool quick = std::getenv("PSPRECOMP_XR_TEST_FASTBOOT") != nullptr;
        static int k = 0;
        if (quick && !g_async && ++k % (psp_vr::scene_drawn() ? 3 : 10)) return;
    }
    const auto before = clk::now();
    g_work_now = std::chrono::duration<float, std::milli>(before - g_waited).count();
    if (g_async) { g_pending = true; g_waiter.ask(); return; }
    XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
    g_fs = {XR_TYPE_FRAME_STATE};
    const bool good = ok(xrWaitFrame(g_ses, &wi, &g_fs), "xrWaitFrame");
    waited(good, clk::now());
}
void set_async(bool on) { if (!on && g_async) frame_ready(-1); g_async = on; }
bool frame_ready(double wait_ms) {
    if (!g_pending) return true;
    {
        std::unique_lock<std::mutex> lk(g_waiter.mu);
        const auto over = [] { return g_waiter.done; };
        if (wait_ms < 0) g_waiter.cv.wait(lk, over);
        else if (!over() && !(wait_ms > 0 && g_waiter.cv.wait_for(lk, std::chrono::duration<double, std::milli>(wait_ms), over))) return false;
        g_fs = g_waiter.fs;
    }
    g_pending = false;
    waited(g_waiter.good, g_waiter.at);
    return true;
}
double frame_due_ms() { return g_pending ? std::max(0.0, double(g_fs.predictedDisplayPeriod) * 1e-6 - std::chrono::duration<double, std::milli>(clk::now() - g_waited).count()) : 0.0; }
// The headset's clock need not be ours: a picture counts as seen two pictures after its wait. The distance between the clocks is that of the waits
// that ended in time; one after a hitch ends late and says nothing about it.
clk::time_point shown_at() {
    static clk::time_point zero{};   // our clock when the headset's was 0
    static clk::time_point of{};     // the wait it was last looked at for
    if (of != g_waited) {
        of = g_waited;
        const auto z = g_waited + std::chrono::nanoseconds(2 * g_fs.predictedDisplayPeriod - g_fs.predictedDisplayTime);
        if (z < zero || z - zero > std::chrono::milliseconds(200)) zero = z; else zero += std::min<clk::duration>(z - zero, std::chrono::microseconds(10));
    }
    return zero + std::chrono::nanoseconds(g_fs.predictedDisplayTime);
}
// The wait is over: begin the picture and ask where the head will be when it is seen.
static void waited(bool good, clk::time_point at_) {
    if (!good) { SDL_Delay(20); return; }
    static clk::time_point t0 = at_; static int frames = 0; static double work = 0; static std::vector<float> each;   // one [XR] line every 5 s
    each.push_back(g_work_now); work += g_work_now;
    g_last_work = g_work_now;
    const clk::time_point last = g_waited = at_;
    if (++frames && last - t0 > std::chrono::seconds(5)) {
        const double s = std::chrono::duration<double>(last - t0).count();
        std::sort(each.begin(), each.end());
        const float room = float(g_fs.predictedDisplayPeriod) * 1e-6f; const size_t n = each.size();
        std::fprintf(stderr, "[XR] %.1f frames/s of %.0f, %.1f ms work per frame (image %.1f, end %.1f, controllers %.1f, begin %.1f, release %.1f, pose %.1f, events %.1f), %u layers, view %d, p50 %.1f p95 %.1f max %.1f, %d of %d too long\n", frames / s, 1e9 / std::max<double>(1, double(g_fs.predictedDisplayPeriod)), work / frames, g_ms_image / frames, g_ms_end / frames, g_ms_pad / frames, g_ms_begin / frames, g_ms_release / frames, g_ms_pose / frames, g_ms_events / frames, g_layers, int(psp_vr::mode()),
                     each[n / 2], each[n * 95 / 100], each[n - 1], int(each.end() - std::upper_bound(each.begin(), each.end(), room)), int(n));
        each.clear();
        g_ms_image = g_ms_end = g_ms_pad = g_ms_begin = g_ms_release = g_ms_pose = g_ms_events = 0;
        t0 = last; frames = 0; work = 0;
    }
    XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
    { Timed tm{g_ms_begin}; if (!ok(xrBeginFrame(g_ses, &bi), "xrBeginFrame")) return; }
    g_begun = true;
    Timed tp{g_ms_pose};
    if (g_face && face_forward()) g_face = false;
    XrViewLocateInfo vl{XR_TYPE_VIEW_LOCATE_INFO}; vl.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; vl.displayTime = g_fs.predictedDisplayTime; vl.space = g_local;
    XrViewState vs{XR_TYPE_VIEW_STATE}; XrView v[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}; uint32_t n = 0;
    if (!ok(xrLocateViews(g_ses, &vl, &vs, 2, &n, v), "xrLocateViews") || !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) return;   // keeps the last pose
    psp_vr::Eyes e; e.valid = true;
    for (int i = 0; i < 2; i++) {
        const XrPosef& p = v[i].pose; const XrFovf& f = v[i].fov;
        const float pos[3] = {p.position.x, p.position.y, p.position.z}, r[4] = {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, fov[4] = {f.angleLeft, f.angleRight, f.angleUp, f.angleDown};
        static const char* const test = std::getenv("PSPRECOMP_XR_TEST_TURN");   // test aid: the head turned this many degrees to the left; "a,b": and swaying by b degrees, once in two seconds
        static const float by = test ? float(std::atof(test)) : 0.f, sway = test && std::strchr(test, ',') ? float(std::atof(std::strchr(test, ',') + 1)) : 0.f;
        const float turn = (by + (sway != 0.f ? sway * float(std::sin(double(vl.displayTime % 2000000000) * 3.14159265e-9)) : 0.f)) * 0.00872665f;   // half the angle, radians
        const float ts = std::sin(turn), tc = std::cos(turn), q[4] = {tc * r[0] + ts * r[2], tc * r[1] + ts * r[3], tc * r[2] - ts * r[0], tc * r[3] - ts * r[1]};
        std::copy(pos, pos + 3, e.eye[i].pos); std::copy(q, q + 4, e.eye[i].quat); std::copy(fov, fov + 4, e.eye[i].fov);
    }
    static psp_vr::Eye before_; static clk::time_point at; static bool known = false;
    if (known && psp_vr::head_jumped(before_, e.eye[0], std::chrono::duration<double>(last - at).count())) g_face = true;   // put right in the next picture
    before_ = e.eye[0]; at = last; known = !g_face;
    psp_vr::set_eyes(e);
}
}  // namespace psp_xr

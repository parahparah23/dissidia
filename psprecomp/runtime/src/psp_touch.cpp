// On-screen touch controls and their layout editor, see include/psp_touch.h.
#include "psp_touch.h"
#include "psp_env_hot.h"
#include "psp_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "psp_gl.h"
#include "psp_ge_draw.h"

namespace {

// ===================================================================================================================
// Controls
// ===================================================================================================================
enum Type { T_STICK, T_DPAD, T_FACE, T_RECT, T_MENU, T_COMBO, T_MOVE };
using Btn = SDL_GameControllerButton;

struct Ctl {
    std::string id;
    Type type = T_FACE;
    float x = 0.5f, y = 0.5f;     // centre as a fraction of the window
    float s = 1.0f;               // size multiplier
    float a = 1.0f;               // opacity multiplier
    bool on = true;               // false: hidden and ignores touches
    std::vector<Btn> btns;        // what a press does (one button, or a combination)
    bool latch = false;           // a tap toggles the press (stays held) instead of pressing while touched
    bool latched = false;
    int face = -1;                // 0 triangle 1 circle 2 cross 3 square (symbol drawn on a T_FACE control)
    char glyph = 0;               // 'L' 'R' 'S'tart 'E' select: label of a T_RECT control
    int move = -1;                // PspTouchMove of a T_MOVE control
    bool held = false;            // T_MOVE: a finger pressed it (it stays pressed if it turns unusable)
    bool custom() const { return type == T_COMBO; }
    bool visible() const;         // drawn, and a touch there is no camera drag
    bool usable() const;          // T_MOVE: the game says it can be used
    bool active() const { return visible() && (usable() || held); }   // takes touches
    bool pressed = false;         // drawing state
};

std::vector<Ctl> g_ctl;
bool g_loaded = false;
bool g_float = false;             // floating stick: touching an empty part of the screen starts a stick right there (saved in the layout)

// short names of the buttons a combination can hold (picker order)
struct BtnName { Btn b; const char* name; };
const BtnName k_names[13] = {
    {SDL_CONTROLLER_BUTTON_DPAD_UP, "UP"}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, "DN"}, {SDL_CONTROLLER_BUTTON_DPAD_LEFT, "LF"}, {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, "RT"},
    {SDL_CONTROLLER_BUTTON_Y, "TRI"}, {SDL_CONTROLLER_BUTTON_B, "CIR"}, {SDL_CONTROLLER_BUTTON_A, "CRS"}, {SDL_CONTROLLER_BUTTON_X, "SQR"},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, "L"}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, "R"}, {SDL_CONTROLLER_BUTTON_START, "STA"}, {SDL_CONTROLLER_BUTTON_BACK, "SEL"},
    {SDL_CONTROLLER_BUTTON_MISC1, "R2"}};   // MISC1: R2 on the touch pad only (psp_event_loop.cpp)
const char* btn_name(Btn b) {
    for (auto& n : k_names) if (n.b == b) return n.name;
    return "?";
}
std::string combo_label(const Ctl& c) {
    std::string t;
    for (size_t i = 0; i < c.btns.size(); i++) { if (i) t += "+"; t += btn_name(c.btns[i]); }
    return t;
}

Ctl make(const char* id, Type t, float x, float y, std::vector<Btn> b = {}, int face = -1, char glyph = 0) {
    Ctl c;
    c.id = id; c.type = t; c.x = x; c.y = y; c.btns = std::move(b); c.face = face; c.glyph = glyph;
    return c;
}
// What the game module says the fighter can do now (psp_touch_set_moves). PSPRECOMP_TOUCH_MOVES=<mask> replaces it (tests).
std::atomic<uint32_t> g_moves{0};   // bit n: PspTouchMove n; plus the three below
constexpr uint32_t k_moves_one = 1u << 29, k_moves_fight = 1u << 30, k_moves_ex = 1u << 31;
const char* const k_move_ids[PSP_TOUCH_MOVES] = {"dodge", "dash", "abrv", "ahp", "ex", "lockl", "lockr", "locknear"};
uint32_t moves_now() {
    static const char* const force = ENV_HOT("PSPRECOMP_TOUCH_MOVES");
    return force ? (uint32_t)std::strtoul(force, nullptr, 0) | k_moves_fight : g_moves.load(std::memory_order_relaxed);
}
// Settings > Controls > D-Pad in Battle (settings.ini touch_dpad_battle, PSPRECOMP_TOUCH_DPAD_BATTLE=0|1, default off): the d-pad is gone while a fight
// runs (it only turns the camera there, which the right half of the screen does), and back in menus and the pause menu.
std::atomic<int> g_dpad_battle{-1};
bool dpad_battle() {
    int v = g_dpad_battle.load(std::memory_order_relaxed);
    if (v < 0) { const char* e = ENV_HOT("PSPRECOMP_TOUCH_DPAD_BATTLE"); v = e && e[0] == '1'; g_dpad_battle.store(v); }
    return v != 0;
}
bool g_edit = false;   // the layout editor is open
// One opponent: nothing to switch between, so one lock-on button is left and it is the game's own L. PSPRECOMP_TOUCH_ONELOCK_OLD=1 = all three always.
bool one_lock() {
    static const bool old = ENV_HOT("PSPRECOMP_TOUCH_ONELOCK_OLD") != nullptr;
    return !old && !g_edit && (moves_now() & k_moves_one);
}
bool Ctl::visible() const {
    const bool fight = (moves_now() & k_moves_fight) != 0;
    if (type == T_MOVE && !held && (move == PSP_TOUCH_LOCK_RIGHT || move == PSP_TOUCH_LOCK_NEAREST) && one_lock()) return false;
    return on && (type == T_MOVE ? held || fight : type != T_DPAD || !fight || dpad_battle());
}
bool Ctl::usable() const { return type != T_MOVE || (move == PSP_TOUCH_LOCK_LEFT && one_lock() && (moves_now() & k_moves_fight)) || ((moves_now() & k_moves_fight) && (moves_now() >> move & 1u)); }

Ctl make_move(int move, float x, float y) {
    static const Btn L = SDL_CONTROLLER_BUTTON_LEFTSHOULDER, R = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
    static const std::vector<Btn> btns[PSP_TOUCH_MOVES] = {{R, SDL_CONTROLLER_BUTTON_A}, {R, SDL_CONTROLLER_BUTTON_Y},
        {L, SDL_CONTROLLER_BUTTON_B}, {L, SDL_CONTROLLER_BUTTON_X}, {R, SDL_CONTROLLER_BUTTON_X},
        {SDL_CONTROLLER_BUTTON_PADDLE1}, {SDL_CONTROLLER_BUTTON_PADDLE2}, {SDL_CONTROLLER_BUTTON_PADDLE3}};   // lock commands (psp_event_loop.cpp)
    Ctl c = make(k_move_ids[move], T_MOVE, x, y, btns[move]);
    c.move = move;
    return c;
}

// ---- window shape ----------------------------------------------------------------------------------------------------
// Tall windows (a folding phone's inner screen, about square): the PSP's 480x272 picture fills the width (menus at the top of the
// window, battles in the middle with the 3D scene filling the rest; psp_touch_tall_layout, read by the presenter) and the controls get
// their own layout along the top and bottom edges.
bool tall_shape(int w, int h) { return w > 0 && h > 0 && (float)h - (float)w * 272.0f / 480.0f >= 0.3f * (float)w; }
// Settings > Display > Tall Screen (settings.ini tall_screen, PSPRECOMP_TALL_SCREEN=0|1, default on): off = a tall window is treated like
// any other (the 16:9 picture in the middle, the normal touch layout).
std::atomic<int> g_tall_on{-1};
bool tall_on() {
    int v = g_tall_on.load();
    if (v < 0) { const char* e = ENV_HOT("PSPRECOMP_TALL_SCREEN"); v = (e && e[0] == '0') ? 0 : 1; g_tall_on.store(v); }
    return v != 0;
}
bool eff_tall(int w, int h) { return tall_on() && tall_shape(w, h); }
float picture_bottom(float w) { return w * 272.0f / 480.0f; }
// The size unit of every control. Wide windows: the height, at most 0.625 x the width. Tall windows: what lets the
// bottom row (k_tall_row units) fit under a centred picture, at most as for a 16:9 screen of the same width and at
// least 0.8 of that (the picture then moves up, see psp_touch_tall_bottom).
constexpr float k_tall_row = 0.44f;
float unit_for(int w, int h, bool tall) {
    if (tall) {
        const float full = (float)w * 9.0f / 16.0f, fit = ((float)h - picture_bottom((float)w)) / 2.0f / k_tall_row;
        return std::max(1.0f, std::min(full, std::max(fit, 0.8f * full)));
    }
    return std::max(1.0f, std::min((float)h, (float)w * 0.625f));
}
std::recursive_mutex g_lock;   // the controls are read by the GL thread (drawing) and changed by the main thread (touches, editor)
bool g_tall = false;   // the layout loaded is the tall one
float g_u = 1.0f;      // size unit (pixels), unit_for the current window

// The lock-on buttons, at the bottom of the screen: left, nearest, right (pixels). Held, each locks the EX core.
void lock_controls(std::vector<Ctl>& v, float w, float h, const float (&x)[3], float y) {
    static const int moves[3] = {PSP_TOUCH_LOCK_LEFT, PSP_TOUCH_LOCK_NEAREST, PSP_TOUCH_LOCK_RIGHT};
    for (int i = 0; i < 3; i++) v.push_back(make_move(moves[i], x[i] / w, y / h));
}

// The five two-button moves on an arc round the face buttons (degrees, in PspTouchMove order).
void move_arc(std::vector<Ctl>& v, float w, float h, float fx, float fy, const float (&deg)[PSP_TOUCH_EX + 1]) {
    for (int i = 0; i <= PSP_TOUCH_EX; i++) {
        const float a = deg[i] * 0.01745329f;
        v.push_back(make_move(i, (fx + 0.30f * g_u * std::cos(a)) / w, (fy - 0.30f * g_u * std::sin(a)) / h));
    }
}

void default_controls_tall(std::vector<Ctl>& v, float w, float h) {
    // Everything a fight needs is round the two thumbs, which hold such a phone at its lower corners: the face buttons with the
    // moves in an arc and R above them on the right, the d-pad and stick with L above them on the left; only Select, menu and
    // Start are at the top. A game HUD strip pinned to the bottom (ge_draw_set_hud_zones) puts it all just above the strip.
    const float u = g_u, m = 0.04f * u, floor = h - (float)ge_draw_hud_bottom_rows() * w / 480.0f - 0.02f * u;
    const float ty = m + 0.055f * u;                                    // top row centre
    const float by = floor - 0.17f * u;                                 // d-pad and stick centre
    const float dx = m + 0.16f * u, sx = m + 0.32f * u + 0.05f * u + 0.17f * u;
    const float fx = w - m - 0.21f * u, fy = floor - 0.19f * u, d = 0.115f * u;
    const float ly = fy - 0.265f * u;                                   // L and R centre
    v.push_back(make("stick", T_STICK, sx / w, by / h));
    v.push_back(make("dpad", T_DPAD, dx / w, fy / h));                   // level with the face buttons
    v.push_back(make("tri", T_FACE, fx / w, (fy - d) / h, {SDL_CONTROLLER_BUTTON_Y}, 0));
    v.push_back(make("cir", T_FACE, (fx + d) / w, fy / h, {SDL_CONTROLLER_BUTTON_B}, 1));
    v.push_back(make("cro", T_FACE, fx / w, (fy + d) / h, {SDL_CONTROLLER_BUTTON_A}, 2));
    v.push_back(make("sqr", T_FACE, (fx - d) / w, fy / h, {SDL_CONTROLLER_BUTTON_X}, 3));
    v.push_back(make("l", T_RECT, (m + 0.13f * u) / w, ly / h, {SDL_CONTROLLER_BUTTON_LEFTSHOULDER}, -1, 'L'));
    v.push_back(make("r", T_RECT, (w - m - 0.13f * u) / w, ly / h, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}, -1, 'R'));
    v.push_back(make("select", T_RECT, (w * 0.5f - 0.16f * u) / w, ty / h, {SDL_CONTROLLER_BUTTON_BACK}, -1, 'E'));
    v.push_back(make("start", T_RECT, (w * 0.5f + 0.16f * u) / w, ty / h, {SDL_CONTROLLER_BUTTON_START}, -1, 'S'));
    v.push_back(make("menu", T_MENU, 0.5f, ty / h, {SDL_CONTROLLER_BUTTON_GUIDE}));
    move_arc(v, w, h, fx, fy, {215, 190, 115, 140, 165});
    const float g = 0.14f * u, lx = fx - 0.25f * u - g;                 // the lock-on buttons: a row left of Dodge, under the own fighter's feet
    lock_controls(v, w, h, {lx - 2 * g, lx - g, lx}, floor - 0.055f * u);
}

void default_controls(std::vector<Ctl>& v, float w, float h) {
    v.clear();
    if (g_tall) { default_controls_tall(v, w, h); return; }
    const float u = g_u, m = 0.05f * u;
    const bool wide = w >= 1.75f * u;
    const float fx = w - m - 0.26f * u, fy = h - m - 0.27f * u, d = 0.115f * u;
    const float dx = m + 0.22f * u, dy = fy;                            // d-pad in the corner, level with the face buttons
    const float sx = dx + 0.36f * u, sy = h - m - (wide ? 0.30f : 0.385f) * u;   // a fixed stick beside it, above the lock-on buttons (the floating one starts under the thumb)
    v.push_back(make("stick", T_STICK, sx / w, sy / h));
    v.push_back(make("dpad", T_DPAD, dx / w, dy / h));
    v.push_back(make("tri", T_FACE, fx / w, (fy - d) / h, {SDL_CONTROLLER_BUTTON_Y}, 0));
    v.push_back(make("cir", T_FACE, (fx + d) / w, fy / h, {SDL_CONTROLLER_BUTTON_B}, 1));
    v.push_back(make("cro", T_FACE, fx / w, (fy + d) / h, {SDL_CONTROLLER_BUTTON_A}, 2));
    v.push_back(make("sqr", T_FACE, (fx - d) / w, fy / h, {SDL_CONTROLLER_BUTTON_X}, 3));
    v.push_back(make("l", T_RECT, (m + 0.13f * u) / w, (m + 0.055f * u) / h, {SDL_CONTROLLER_BUTTON_LEFTSHOULDER}, -1, 'L'));
    v.push_back(make("r", T_RECT, (w - m - 0.13f * u) / w, (m + 0.055f * u) / h, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}, -1, 'R'));
    v.push_back(make("select", T_RECT, (w * 0.5f - 0.16f * u) / w, (h - m - 0.0375f * u) / h, {SDL_CONTROLLER_BUTTON_BACK}, -1, 'E'));
    v.push_back(make("start", T_RECT, (w * 0.5f + 0.16f * u) / w, (h - m - 0.0375f * u) / h, {SDL_CONTROLLER_BUTTON_START}, -1, 'S'));
    v.push_back(make("menu", T_MENU, 0.5f, (m + 0.04f * u) / h, {SDL_CONTROLLER_BUTTON_GUIDE}));
    // the lock-on buttons: on both sides of Select and Start; a narrow (4:3) window has no room there: a row above them, between the d-pad and the move buttons
    if (wide) {
        const float a = 0.335f * u, b = 0.465f * u, c = w * 0.5f, y = h - m - 0.055f * u;
        lock_controls(v, w, h, {c - a, c + a, c + b}, y);
    } else {
        const float c = (dx + 0.16f * u + fx - 0.345f * u) / 2, g = 0.14f * u, y = h - m - 0.15f * u;
        lock_controls(v, w, h, {c - g, c, c + g}, y);
    }
    for (auto& c : v) if (c.id == "start" || c.id == "select") c.s = 1.0f;
    move_arc(v, w, h, fx, fy, {195, 165, 75, 105, 135});
}

// ---- geometry (pixels) -----------------------------------------------------------------------------------------------
int g_win_w = 0, g_win_h = 0;
struct Circle { float x, y, r; };
struct Rect { float x, y, w, h; };

Circle circle_of(const Ctl& c) {
    const float h = g_u;
    float r = 0.075f * h;
    if (c.type == T_STICK) r = 0.17f * h;
    else if (c.type == T_MENU) r = 0.04f * h;
    else if (c.type == T_MOVE) r = 0.055f * h;
    return {c.x * g_win_w, c.y * g_win_h, r * c.s};
}
Rect rect_of(const Ctl& c) {
    const float h = g_u;
    float w = 0.26f * h, hh = 0.11f * h;
    if (c.type == T_DPAD) { w = hh = 0.32f * h; }
    else if (c.glyph == 'S' || c.glyph == 'E') { w = 0.22f * h; hh = 0.075f * h; }
    w *= c.s; hh *= c.s;
    return {c.x * g_win_w - w / 2, c.y * g_win_h - hh / 2, w, hh};
}
bool is_round(const Ctl& c) { return c.type == T_STICK || c.type == T_FACE || c.type == T_MENU || c.type == T_COMBO || c.type == T_MOVE; }
bool in_circle(const Circle& c, float x, float y, float grow = 1.25f) {
    const float dx = x - c.x, dy = y - c.y;
    return dx * dx + dy * dy <= c.r * grow * c.r * grow;
}
bool in_rect(const Rect& r, float x, float y, float grow = 0.0f) {
    return x >= r.x - grow && x <= r.x + r.w + grow && y >= r.y - grow && y <= r.y + r.h + grow;
}
bool hit(const Ctl& c, float x, float y) {
    if (is_round(c)) return in_circle(circle_of(c), x, y, c.type == T_STICK ? 1.5f : c.type == T_MENU ? 1.4f : 1.25f);
    return in_rect(rect_of(c), x, y, 0.02f * g_u);
}

// ===================================================================================================================
// Persistence: <work folder>/touch_layout.txt
//   ctl <id> x=.. y=.. s=.. a=.. on=0|1                              a built-in control
//   combo <id> x=.. y=.. s=.. a=.. on=0|1 latch=0|1 btns=L,R,TRI     a combination button
// ===================================================================================================================
// Tall windows keep their own layout (touch_layout_tall.txt): a folding phone switches between the two shapes and a layout made for one
// does not fit the other.
const char* layout_file() { return g_tall ? "touch_layout_tall.txt" : "touch_layout.txt"; }

Btn btn_from_name(const std::string& n, bool* ok) {
    for (auto& e : k_names) if (n == e.name) { *ok = true; return e.b; }
    *ok = false;
    return SDL_CONTROLLER_BUTTON_INVALID;
}

void save_layout() {
    FILE* f = std::fopen(layout_file(), "w");
    if (!f) { std::fprintf(stderr, "[TOUCH] cannot write %s\n", layout_file()); return; }
    std::fprintf(f, "# Touch control layout (edited in Settings > System > Edit Touch Controls). Positions are fractions of the window.\n");
    std::fprintf(f, "option stick=%s\n", g_float ? "floating" : "fixed");
    for (auto& c : g_ctl) {
        if (c.custom()) {
            std::string b;
            for (size_t i = 0; i < c.btns.size(); i++) { if (i) b += ","; b += btn_name(c.btns[i]); }
            std::fprintf(f, "combo %s x=%.4f y=%.4f s=%.3f a=%.3f on=%d latch=%d btns=%s\n", c.id.c_str(), c.x, c.y, c.s, c.a, c.on, c.latch, b.c_str());
        } else {
            std::fprintf(f, "ctl %s x=%.4f y=%.4f s=%.3f a=%.3f on=%d\n", c.id.c_str(), c.x, c.y, c.s, c.a, c.on);
        }
    }
    std::fclose(f);
}

void load_layout() {
    if (g_loaded || g_win_w <= 0) return;
    g_loaded = true;
    g_tall = eff_tall(g_win_w, g_win_h);
    g_u = unit_for(g_win_w, g_win_h, g_tall);
    default_controls(g_ctl, (float)g_win_w, (float)g_win_h);
    FILE* f = std::fopen(layout_file(), "r");
    g_float = !f;   // the default; an edited layout without a stick line has the fixed stick it was made with
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        std::vector<std::string> tok;
        size_t p = 0;
        while (p < l.size()) {
            size_t e = l.find(' ', p);
            if (e == std::string::npos) e = l.size();
            if (e > p) tok.push_back(l.substr(p, e - p));
            p = e + 1;
        }
        if (tok.size() == 2 && tok[0] == "option") { if (tok[1] == "stick=floating") g_float = true; else if (tok[1] == "stick=fixed") g_float = false; continue; }
        if (tok.size() < 2 || (tok[0] != "ctl" && tok[0] != "combo")) continue;
        Ctl* c = nullptr;
        for (auto& k : g_ctl) if (k.id == tok[1] && !k.custom() == (tok[0] == "ctl")) { c = &k; break; }
        Ctl fresh;
        if (!c) {
            if (tok[0] == "ctl") continue;   // an unknown built-in id (older/newer version): ignore
            fresh.type = T_COMBO; fresh.id = tok[1];
            c = &fresh;
        }
        for (size_t i = 2; i < tok.size(); i++) {
            const size_t eq = tok[i].find('=');
            if (eq == std::string::npos) continue;
            const std::string k = tok[i].substr(0, eq), v = tok[i].substr(eq + 1);
            if (k == "x") c->x = std::clamp((float)std::atof(v.c_str()), 0.0f, 1.0f);
            else if (k == "y") c->y = std::clamp((float)std::atof(v.c_str()), 0.0f, 1.0f);
            else if (k == "s") c->s = std::clamp((float)std::atof(v.c_str()), 0.4f, 3.0f);
            else if (k == "a") c->a = std::clamp((float)std::atof(v.c_str()), 0.2f, 2.5f);
            else if (k == "on") c->on = v != "0";
            else if (k == "latch") c->latch = v == "1";
            else if (k == "btns") {
                c->btns.clear();
                size_t q = 0;
                while (q <= v.size()) {
                    size_t e = v.find(',', q);
                    if (e == std::string::npos) e = v.size();
                    bool ok;
                    Btn b = btn_from_name(v.substr(q, e - q), &ok);
                    if (ok && std::find(c->btns.begin(), c->btns.end(), b) == c->btns.end()) c->btns.push_back(b);
                    q = e + 1;
                }
            }
        }
        if (c == &fresh && !fresh.btns.empty()) g_ctl.push_back(fresh);
    }
    std::fclose(f);
}

// ===================================================================================================================
// State and events
// ===================================================================================================================
struct Finger { float x, y, ox, oy; bool stick; int dpad = -1; bool rstick = false; };   // rstick: the right (camera) stick, always floating on the right half of the screen   // dpad: the d-pad control this finger went down on (it stays captured)   // ox,oy: where the finger went down (the centre of a floating stick)
std::map<SDL_FingerID, Finger> g_fingers;
struct Row { float x0, y0, x1, y1; int id; };
std::vector<Row> g_rows;                       // psp_touch_set_rows
std::chrono::steady_clock::time_point g_rows_at, g_tap_at;
std::map<SDL_FingerID, int> g_row_fingers;
int g_tap = -1;
struct { float x, y, w, h; } g_picture = {0, 0, 0, 0};
bool g_btn_state[SDL_CONTROLLER_BUTTON_MAX] = {};
int16_t g_ax = 0, g_ay = 0, g_rax = 0, g_ray = 0;   // left / right stick axes as last pushed
float g_knob_x = 0, g_knob_y = 0;
bool g_dpad_dir[4] = {};          // up right down left, for drawing
bool g_visible = false;
int g_mode = -1;                  // 0 auto, 1 on, 2 off
bool g_fl_active = false;         // drawing: a floating stick is being used
float g_fl_cx = 0, g_fl_cy = 0;
bool g_rfl_active = false;        // drawing: the right (camera) stick is being used
float g_rfl_cx = 0, g_rfl_cy = 0, g_rknob_x = 0, g_rknob_y = 0;

int resolve_mode() {
    if (g_mode >= 0) return g_mode;
    const char* e = ENV_HOT("PSPRECOMP_TOUCH");
#ifdef __ANDROID__
    g_mode = 0;
#else
    g_mode = 2;
#endif
    if (e && e[0]) {
        if (!std::strcmp(e, "on") || !std::strcmp(e, "1")) g_mode = 1;
        else if (!std::strcmp(e, "off") || !std::strcmp(e, "0")) g_mode = 2;
        else if (!std::strcmp(e, "auto")) g_mode = 0;
    }
    return g_mode;
}
bool shown() {
    const int m = resolve_mode();
    return g_edit || m == 1 || (m == 0 && g_visible);
}

void push_button(Btn b, bool down) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
    e.cbutton.which = PSP_TOUCH_PAD_ID;
    e.cbutton.button = (Uint8)b;
    e.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
    SDL_PushEvent(&e);
}
void push_axis(SDL_GameControllerAxis a, int16_t v) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_CONTROLLERAXISMOTION;
    e.caxis.which = PSP_TOUCH_PAD_ID;
    e.caxis.axis = (Uint8)a;
    e.caxis.value = v;
    SDL_PushEvent(&e);
}

// Recompute every control from the fingers and the latches; push the differences as controller events.
void recompute() {
    int want[SDL_CONTROLLER_BUTTON_MAX] = {};
    float sx = 0, sy = 0;
    g_fl_active = false;
    g_dpad_dir[0] = g_dpad_dir[1] = g_dpad_dir[2] = g_dpad_dir[3] = false;
    for (auto& c : g_ctl) c.pressed = false;
    float rx = 0, ry = 0;
    g_rfl_active = false;
    if (!g_edit) {
        for (auto& kv : g_fingers) {
            const Finger& f = kv.second;
            if (f.rstick) {   // the right stick: centred where the finger went down, the same size as the left one
                const float r = 0.17f * g_u;
                float dx = (f.x - f.ox) / r, dy = (f.y - f.oy) / r;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len > 1.0f) { dx /= len; dy /= len; }
                rx = dx; ry = dy;
                g_rfl_active = true; g_rfl_cx = f.ox; g_rfl_cy = f.oy;
                continue;
            }
            if (f.stick) {
                for (auto& c : g_ctl) {
                    if (c.type != T_STICK || (!c.on && !g_float)) continue;
                    Circle sc = circle_of(c);
                    if (g_float) { sc.x = f.ox; sc.y = f.oy; g_fl_active = true; g_fl_cx = f.ox; g_fl_cy = f.oy; }
                    float dx = (f.x - sc.x) / sc.r, dy = (f.y - sc.y) / sc.r;
                    const float len = std::sqrt(dx * dx + dy * dy);
                    if (len > 1.0f) { dx /= len; dy /= len; }
                    sx = dx; sy = dy;
                    c.pressed = true;
                }
                continue;
            }
            for (size_t ci = 0; ci < g_ctl.size(); ci++) {
                Ctl& c = g_ctl[ci];
                if (!c.active() || c.type == T_STICK || c.latch) continue;
                if (c.type == T_DPAD) {
                    const Rect r = rect_of(c);
                    const bool captured = f.dpad == (int)ci;   // a finger that went down on the d-pad keeps steering it, even outside the box
                    if (!captured && !in_rect(r, f.x, f.y, 0.03f * g_u)) continue;
                    const float cx = r.x + r.w / 2, cy = r.y + r.h / 2, dx = f.x - cx, dy = f.y - cy;
                    if (dx * dx + dy * dy <= (0.05f * g_u * c.s) * (0.05f * g_u * c.s)) { c.pressed = true; continue; }   // dead centre
                    const float ang = std::atan2(dy, dx);
                    // cardinal zones are 60 degrees wide, diagonals 30 (a thumb slightly off the axis must not add a second direction)
                    const float t = 0.5f, co = std::cos(ang), si = std::sin(ang);
                    if (si < -t) g_dpad_dir[0] = true;
                    if (co > t) g_dpad_dir[1] = true;
                    if (si > t) g_dpad_dir[2] = true;
                    if (co < -t) g_dpad_dir[3] = true;
                    c.pressed = true;
                    continue;
                }
                if (!hit(c, f.x, f.y)) continue;
                c.pressed = true;
                if (c.type == T_MOVE && c.move == PSP_TOUCH_LOCK_LEFT && one_lock()) want[SDL_CONTROLLER_BUTTON_LEFTSHOULDER]++;
                else for (Btn b : c.btns) want[b]++;
            }
        }
        for (auto& c : g_ctl) {
            if (c.on && c.latch && c.latched) { c.pressed = true; for (Btn b : c.btns) want[b]++; }
        }
        if (g_dpad_dir[0]) want[SDL_CONTROLLER_BUTTON_DPAD_UP]++;
        if (g_dpad_dir[1]) want[SDL_CONTROLLER_BUTTON_DPAD_RIGHT]++;
        if (g_dpad_dir[2]) want[SDL_CONTROLLER_BUTTON_DPAD_DOWN]++;
        if (g_dpad_dir[3]) want[SDL_CONTROLLER_BUTTON_DPAD_LEFT]++;
    }
    for (auto& c : g_ctl) c.held = c.pressed;
    for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++) {
        const bool now = want[b] > 0;
        if (now != g_btn_state[b]) { g_btn_state[b] = now; push_button((Btn)b, now); }
    }
    g_knob_x = sx; g_knob_y = sy;
    const float mag = std::sqrt(sx * sx + sy * sy);
    int16_t ax = 0, ay = 0;
    if (mag > 0.12f) {   // radial dead zone, rescaled so the full range is still reachable
        const float k = (mag - 0.12f) / (1.0f - 0.12f) / mag;
        ax = (int16_t)std::lround(std::clamp(sx * k, -1.0f, 1.0f) * 32767.0f);
        ay = (int16_t)std::lround(std::clamp(sy * k, -1.0f, 1.0f) * 32767.0f);
    }
    if (ax != g_ax) { g_ax = ax; push_axis(SDL_CONTROLLER_AXIS_LEFTX, ax); }
    if (ay != g_ay) { g_ay = ay; push_axis(SDL_CONTROLLER_AXIS_LEFTY, ay); }
    g_rknob_x = rx; g_rknob_y = ry;
    const float rmag = std::sqrt(rx * rx + ry * ry);
    int16_t rax = 0, ray = 0;
    if (rmag > 0.12f) {
        const float k = (rmag - 0.12f) / (1.0f - 0.12f) / rmag;
        rax = (int16_t)std::lround(std::clamp(rx * k, -1.0f, 1.0f) * 32767.0f);
        ray = (int16_t)std::lround(std::clamp(ry * k, -1.0f, 1.0f) * 32767.0f);
    }
    if (rax != g_rax) { g_rax = rax; push_axis(SDL_CONTROLLER_AXIS_RIGHTX, rax); }
    if (ray != g_ray) { g_ray = ray; push_axis(SDL_CONTROLLER_AXIS_RIGHTY, ray); }
}

void release_all() {
    g_fingers.clear(); g_row_fingers.clear(); g_tap = -1;
    for (auto& c : g_ctl) c.latched = c.held = false;
    recompute();
}

// ===================================================================================================================
// Layout editor (touch driven, drawn in the overlay)
// ===================================================================================================================
enum Act { A_NONE, A_DONE, A_RESET, A_ADD, A_STICKMODE, A_SIZE_DN, A_SIZE_UP, A_OPAC_DN, A_OPAC_UP, A_TOGGLE_ON, A_LATCH, A_BUTTONS, A_DELETE,
           A_PICK_OK, A_PICK_CANCEL, A_PICK_BASE = 100 };
struct UiBtn { Rect r; std::string text; Act act; bool lit; int icon = -1; };   // icon: index into k_names (the picker draws the button's shape)
std::vector<UiBtn> g_ui;
int g_sel = -1;                    // selected control (index into g_ctl)
bool g_pick = false;               // the button picker is open
bool g_pick_new = false;           // for a new combination
std::vector<Btn> g_pick_set;
struct Drag { int ctl; float dx, dy; };
std::map<SDL_FingerID, Drag> g_drags;
std::map<SDL_FingerID, bool> g_ui_fingers;   // fingers that went down on a UI button (they do not drag)

std::string new_combo_id() {
    for (int i = 1; i < 1000; i++) {
        char id[16];
        std::snprintf(id, sizeof id, "c%d", i);
        bool used = false;
        for (auto& c : g_ctl) if (c.id == id) used = true;
        if (!used) return id;
    }
    return "c0";
}

void build_ui() {
    g_ui.clear();
    const float h = (float)g_win_h, w = (float)g_win_w, u = g_u;   // positions: fractions of the window; sizes: the control unit
    const float bh = 0.085f * u, bw = 0.2f * u, gap = 0.015f * u;
    auto row = [&](float y, std::vector<std::pair<std::string, Act>> items, const std::vector<bool>& lit = {}) {
        const float total = items.size() * bw + (items.size() - 1) * gap;
        float x = w / 2 - total / 2;
        for (size_t i = 0; i < items.size(); i++) {
            g_ui.push_back({{x, y, bw, bh}, items[i].first, items[i].second, i < lit.size() && lit[i]});
            x += bw + gap;
        }
    };
    if (g_pick) {
        const float cw = 0.17f * u, ch = 0.1f * u, cg = 0.012f * u;
        const float x0 = w / 2 - (4 * cw + 3 * cg) / 2, y0 = h * 0.36f;
        for (int i = 0; i < 13; i++) {
            const bool lit = std::find(g_pick_set.begin(), g_pick_set.end(), k_names[i].b) != g_pick_set.end();
            g_ui.push_back({{x0 + (i % 4) * (cw + cg), y0 + (i / 4) * (ch + cg), cw, ch}, k_names[i].name, (Act)(A_PICK_BASE + i), lit, i});
        }
        const float by = y0 + 4 * (ch + cg) + 0.02f * u;
        g_ui.push_back({{w / 2 - bw - gap / 2, by, bw, bh}, "OK", A_PICK_OK, false});
        g_ui.push_back({{w / 2 + gap / 2, by, bw, bh}, "CANCEL", A_PICK_CANCEL, false});
        return;
    }
    row(0.31f * h, {{"DONE", A_DONE}, {"RESET", A_RESET}, {"ADD COMBO", A_ADD}, {g_float ? "STICK: FLOATING" : "STICK: FIXED", A_STICKMODE}});
    if (g_sel >= 0 && g_sel < (int)g_ctl.size()) {
        const Ctl& c = g_ctl[(size_t)g_sel];
        row(0.55f * h, {{"SIZE -", A_SIZE_DN}, {"SIZE +", A_SIZE_UP}, {"OPACITY -", A_OPAC_DN}, {"OPACITY +", A_OPAC_UP}});
        if (c.custom())
            row(0.65f * h, {{c.on ? "SHOWN" : "HIDDEN", A_TOGGLE_ON}, {c.latch ? "HOLD: TOGGLE" : "HOLD: WHILE TOUCHED", A_LATCH}, {"BUTTONS", A_BUTTONS}, {"DELETE", A_DELETE}});
        else
            row(0.65f * h, {{c.on ? "SHOWN" : "HIDDEN", A_TOGGLE_ON}});
    }
}

void close_picker(bool apply) {
    if (apply && !g_pick_set.empty()) {
        if (g_pick_new) {
            Ctl c;
            c.id = new_combo_id(); c.type = T_COMBO; c.x = 0.5f; c.y = 0.45f; c.btns = g_pick_set;
            g_ctl.push_back(c);
            g_sel = (int)g_ctl.size() - 1;
        } else if (g_sel >= 0 && g_ctl[(size_t)g_sel].custom()) {
            g_ctl[(size_t)g_sel].btns = g_pick_set;
        }
        save_layout();
    }
    g_pick = false;
}

void do_action(int act) {
    Ctl* c = (g_sel >= 0 && g_sel < (int)g_ctl.size()) ? &g_ctl[(size_t)g_sel] : nullptr;
    if (act >= A_PICK_BASE) {
        const Btn b = k_names[act - A_PICK_BASE].b;
        auto it = std::find(g_pick_set.begin(), g_pick_set.end(), b);
        if (it != g_pick_set.end()) g_pick_set.erase(it); else g_pick_set.push_back(b);
        return;
    }
    switch (act) {
    case A_DONE: g_edit = false; g_sel = -1; g_drags.clear(); save_layout(); release_all(); break;
    case A_RESET:
        default_controls(g_ctl, (float)g_win_w, (float)g_win_h);
        g_float = true;
        g_sel = -1;
        save_layout();
        break;
    case A_STICKMODE: g_float = !g_float; for (auto& k : g_ctl) if (k.type == T_STICK) k.on = true; break;
    case A_ADD: g_pick = true; g_pick_new = true; g_pick_set.clear(); break;
    case A_SIZE_DN: if (c) c->s = std::max(0.4f, c->s - 0.1f); break;
    case A_SIZE_UP: if (c) c->s = std::min(3.0f, c->s + 0.1f); break;
    case A_OPAC_DN: if (c) c->a = std::max(0.2f, c->a - 0.2f); break;
    case A_OPAC_UP: if (c) c->a = std::min(2.5f, c->a + 0.2f); break;
    case A_TOGGLE_ON: if (c) c->on = !c->on; break;
    case A_LATCH: if (c) { c->latch = !c->latch; c->latched = false; } break;
    case A_BUTTONS: if (c && c->custom()) { g_pick = true; g_pick_new = false; g_pick_set = c->btns; } break;
    case A_DELETE:
        if (c && c->custom()) { g_ctl.erase(g_ctl.begin() + g_sel); g_sel = -1; }
        break;
    case A_PICK_OK: close_picker(true); break;
    case A_PICK_CANCEL: close_picker(false); break;
    default: break;
    }
    if (act != A_ADD && act != A_BUTTONS && act < A_PICK_BASE) save_layout();
}

void edit_finger(const SDL_Event& ev, float x, float y) {
    const SDL_FingerID id = ev.tfinger.fingerId;
    build_ui();
    if (ev.type == SDL_FINGERUP) {
        g_drags.erase(id);
        g_ui_fingers.erase(id);
        return;
    }
    if (ev.type == SDL_FINGERDOWN) {
        for (auto& b : g_ui) {
            if (in_rect(b.r, x, y)) { g_ui_fingers[id] = true; do_action((int)b.act); return; }
        }
        if (g_pick) return;
        int found = -1;
        for (int i = (int)g_ctl.size() - 1; i >= 0; i--) {   // topmost (last drawn) first
            if (hit(g_ctl[(size_t)i], x, y)) { found = i; break; }
        }
        g_sel = found;
        if (found >= 0) g_drags[id] = {found, g_ctl[(size_t)found].x * g_win_w - x, g_ctl[(size_t)found].y * g_win_h - y};
        return;
    }
    // motion: drag
    auto it = g_drags.find(id);
    if (it != g_drags.end() && !g_ui_fingers.count(id)) {
        Ctl& c = g_ctl[(size_t)it->second.ctl];
        c.x = std::clamp((x + it->second.dx) / g_win_w, 0.02f, 0.98f);
        c.y = std::clamp((y + it->second.dy) / g_win_h, 0.02f, 0.98f);
    }
}

}  // namespace

void psp_touch_set_rows(const float* rects, const int* ids, int n) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_rows.clear();
    static const bool old = ENV_HOT("PSPRECOMP_TOUCH_ROWS_OLD") != nullptr;   // the windows take no taps
    if (old) return;
    for (int i = 0; i < n; i++) g_rows.push_back({rects[4 * i], rects[4 * i + 1], rects[4 * i + 2], rects[4 * i + 3], ids[i]});
    g_rows_at = std::chrono::steady_clock::now();
}
void psp_touch_set_picture(float x, float y, float w, float h) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_picture = {x, y, w, h};
}
int psp_touch_take_tap(int lo, int hi) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (g_tap < lo || g_tap >= hi) return -1;
    const int id = g_tap; g_tap = -1;
    return id;
}
int psp_touch_row_held(int lo, int hi) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (const auto& f : g_row_fingers) if (f.second >= lo && f.second < hi) return f.second;
    if (g_tap >= lo && g_tap < hi && std::chrono::steady_clock::now() - g_tap_at < std::chrono::milliseconds(150)) return g_tap;
    return -1;
}

void psp_touch_set_moves(bool fight, uint32_t usable, bool ex_move, bool one_target) {
    static const char* const force = ENV_HOT("PSPRECOMP_TOUCH_MOVES");
    if (force) return;
    static const bool tlog = ENV_HOT("PSPRECOMP_TOUCH_LOG") != nullptr;
    static int was = -1;
    if (tlog && was != (int)fight) { was = fight; std::fprintf(stderr, "[TOUCH] t=%u fight %d: d-pad %s\n", (unsigned)SDL_GetTicks(), (int)fight, fight && !dpad_battle() ? "hidden" : "shown"); }
    g_moves.store((usable & ((1u << PSP_TOUCH_MOVES) - 1)) | (fight ? k_moves_fight : 0u) | (ex_move ? k_moves_ex : 0u) | (one_target ? k_moves_one : 0u), std::memory_order_relaxed);
}

bool psp_touch_enabled() { return resolve_mode() != 2 || g_edit; }
bool psp_touch_tall_layout(int w, int h) { return psp_touch_enabled() && eff_tall(w, h); }
int psp_touch_tall_bottom(int w, int h) { return eff_tall(w, h) ? (int)std::ceil(k_tall_row * unit_for(w, h, true)) : 0; }
int psp_touch_tall_top(int w, int h) {
    if (!eff_tall(w, h)) return 0;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const float u = unit_for(w, h, true);
    bool corner = false;   // an edited layout with a control in a top corner: the HUD's corner icons go below it
    for (const Ctl& c : g_ctl) if (g_tall && c.on && c.y * h < 0.17f * u && std::abs(c.x - 0.5f) * w > 0.35f * u) corner = true;
    return (int)std::ceil((corner ? 0.17f : 0.03f) * u);
}
// The lowest edge (pixels from the window top) of the controls over the top of the picture while they are drawn (normal
// window: the menu button at the top-centre; tall layout: the whole top row): a toast placed lower does not cover them.
int psp_touch_top_clear(int w, int h) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!shown() || w <= 0 || h <= 0) return 0;
    if (g_tall) return int(std::ceil(0.17f * g_u));   // the tall layout's top row (Select, menu, Start)
    float low = 0.f;
    const float x0 = w * 0.3f, x1 = w * 0.7f;
    for (const Ctl& c : g_ctl) {
        if (!c.visible()) continue;
        float l, r, t, b;
        if (is_round(c)) { const Circle k = circle_of(c); l = k.x - k.r; r = k.x + k.r; t = k.y - k.r; b = k.y + k.r; }
        else { const Rect k = rect_of(c); l = k.x; r = k.x + k.w; t = k.y; b = k.y + k.h; }
        if (r > x0 && l < x1 && t < h * 0.3f) low = std::max(low, b);
    }
    return int(std::ceil(low));
}
bool psp_touch_tall_window(int w, int h) { return tall_shape(w, h); }
bool psp_touch_tall_enabled() { return tall_on(); }
void psp_touch_set_tall_enabled(bool on) { g_tall_on.store(on ? 1 : 0); }
bool psp_touch_dpad_battle() { return dpad_battle(); }
void psp_touch_set_dpad_battle(bool on) { g_dpad_battle.store(on ? 1 : 0); }
int psp_touch_mode() { return resolve_mode(); }
void psp_touch_set_mode(int m) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_mode = std::clamp(m, 0, 2);
    if (g_mode == 2) release_all();
}
bool psp_touch_editing() { return g_edit; }
void psp_touch_edit_begin() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (resolve_mode() == 2) g_mode = 0;
    g_visible = true;
    release_all();
    load_layout();
    g_edit = true;
    g_sel = -1;
    g_pick = false;
    g_drags.clear();
    g_ui_fingers.clear();
}

void psp_touch_event(const SDL_Event& ev) {
    // While the settings menu is open it takes the touches itself (tap, drag, sliders); the on-screen controls are hidden and let go.
    {
        static bool gated = false;
        if (psp_settings_menu_open() && !g_edit && !psp_settings_test_open()) {
            if (!gated) { gated = true; release_all(); }
            return;
        }
        gated = false;
    }
    switch (ev.type) {
    case SDL_CONTROLLERBUTTONDOWN:
        if (ev.cbutton.which != PSP_TOUCH_PAD_ID && !g_edit) g_visible = false;   // a real pad button: auto mode hides the controls
        return;
    case SDL_CONTROLLERAXISMOTION:
        if (ev.caxis.which != PSP_TOUCH_PAD_ID && std::abs((int)ev.caxis.value) > 16000 && !g_edit) g_visible = false;
        return;
    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION:
    case SDL_FINGERUP:
        break;
    default:
        return;
    }
    if (!psp_touch_enabled()) return;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (g_win_w <= 0 || g_win_h <= 0) return;   // not drawn yet: the layout is unknown
    load_layout();
    const float x = ev.tfinger.x * g_win_w, y = ev.tfinger.y * g_win_h;
    if (g_edit) { edit_finger(ev, x, y); return; }
    const SDL_FingerID id = ev.tfinger.fingerId;
    // A game window's row under the finger takes the touch (before the controls and the camera stick).
    if (g_row_fingers.count(id)) { if (ev.type == SDL_FINGERUP) g_row_fingers.erase(id); return; }
    if (ev.type == SDL_FINGERDOWN && g_picture.w > 0 && std::chrono::steady_clock::now() - g_rows_at < std::chrono::milliseconds(200)) {
        const float px = (x - g_picture.x) * 480.0f / g_picture.w, py = (y - g_picture.y) * 272.0f / g_picture.h;
        for (const Row& r : g_rows)
            if (px >= r.x0 && px <= r.x1 && py >= r.y0 && py <= r.y1) {
                g_row_fingers[id] = r.id; g_tap = r.id; g_tap_at = std::chrono::steady_clock::now();
                if (ENV_HOT("PSPRECOMP_TOUCH_LOG")) std::fprintf(stderr, "[TOUCH] row %d tapped\n", r.id);
                return;
            }
    }
    if (ev.type == SDL_FINGERUP) {
        g_fingers.erase(id);
    } else {
        if (!shown()) {                           // the first touch only shows the controls
            if (resolve_mode() == 0) g_visible = true;
            return;
        }
        auto it = g_fingers.find(id);
        if (it == g_fingers.end()) {
            bool is_stick = false, is_rstick = false;
            bool on_ctl = false, have_l = false, have_r = false;
            for (auto& c : g_ctl) if (c.visible() && c.type != T_STICK && hit(c, x, y)) on_ctl = true;
            for (auto& kv : g_fingers) { if (kv.second.stick) have_l = true; if (kv.second.rstick) have_r = true; }
            const bool right_half = x >= 0.5f * (float)g_win_w;
            if (g_float) {   // floating stick: a touch that is on no control, on the LEFT half, starts the left stick there (one at a time)
                is_stick = !on_ctl && !have_l && !right_half;
            } else {
                for (auto& c : g_ctl) if (c.type == T_STICK && c.on && !on_ctl && hit(c, x, y)) is_stick = true;
            }
            // The right (camera) stick: always floating, on the right half: a touch on no control starts it right there
            is_rstick = !is_stick && !on_ctl && !have_r && right_half;
            g_fingers[id] = {x, y, x, y, is_stick};
            g_fingers[id].rstick = is_rstick;
            if (!is_stick && !is_rstick)
                for (size_t ci = 0; ci < g_ctl.size(); ci++)
                    if (g_ctl[ci].visible() && g_ctl[ci].type == T_DPAD && hit(g_ctl[ci], x, y)) g_fingers[id].dpad = (int)ci;
            static const bool tlog = ENV_HOT("PSPRECOMP_TOUCH_LOG") != nullptr;
            if (tlog) std::fprintf(stderr, "[TOUCH] finger down %.0f,%.0f stick=%d rstick=%d float=%d\n", x, y, (int)is_stick, (int)is_rstick, (int)g_float);
            for (auto& c : g_ctl)   // a tap on a toggle-hold button flips it
                if (c.on && c.latch && !is_stick && !is_rstick && hit(c, x, y)) c.latched = !c.latched;
        } else {
            it->second.x = x; it->second.y = y;
        }
    }
    recompute();
}

// ===================================================================================================================
// Drawing
// ===================================================================================================================
namespace {
struct Vtx { float x, y, r, g, b, a; };
std::vector<Vtx> g_vtx;
float g_white[4] = {1, 1, 1, 0.6f};
float g_shade[4] = {0.02f, 0.02f, 0.08f, 0.45f};
GLuint g_prog = 0, g_vao = 0, g_vbo = 0;
GLint g_u_res = -1;

void tri(float x0, float y0, float x1, float y1, float x2, float y2, const float* c) {
    g_vtx.push_back({x0, y0, c[0], c[1], c[2], c[3]});
    g_vtx.push_back({x1, y1, c[0], c[1], c[2], c[3]});
    g_vtx.push_back({x2, y2, c[0], c[1], c[2], c[3]});
}
void quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, const float* c) {
    tri(x0, y0, x1, y1, x2, y2, c);
    tri(x0, y0, x2, y2, x3, y3, c);
}
void fill_rect(const Rect& r, const float* c) { quad(r.x, r.y, r.x + r.w, r.y, r.x + r.w, r.y + r.h, r.x, r.y + r.h, c); }
void fill_circle(float cx, float cy, float r, const float* c, int seg = 40) {
    for (int i = 0; i < seg; i++) {
        const float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * (i + 1) / seg;
        tri(cx, cy, cx + r * std::cos(a0), cy + r * std::sin(a0), cx + r * std::cos(a1), cy + r * std::sin(a1), c);
    }
}
void ring(float cx, float cy, float r, float t, const float* c, int seg = 48) {
    if (c == g_white) ring(cx, cy, r + t * 0.6f, t * 2.2f, g_shade, seg);   // dark halo under a white outline
    for (int i = 0; i < seg; i++) {
        const float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * (i + 1) / seg;
        const float ro = r, ri = r - t;
        quad(cx + ro * std::cos(a0), cy + ro * std::sin(a0), cx + ro * std::cos(a1), cy + ro * std::sin(a1),
             cx + ri * std::cos(a1), cy + ri * std::sin(a1), cx + ri * std::cos(a0), cy + ri * std::sin(a0), c);
    }
}
void line(float x0, float y0, float x1, float y1, float t, const float* c) {
    const float dx = x1 - x0, dy = y1 - y0, len = std::max(1e-3f, std::sqrt(dx * dx + dy * dy));
    const float nx = -dy / len * t / 2, ny = dx / len * t / 2;
    quad(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
}
void frame_rect(const Rect& r, float t, const float* c) {
    if (c == g_white) frame_rect({r.x - t * 0.6f, r.y - t * 0.6f, r.w + t * 1.2f, r.h + t * 1.2f}, t * 2.2f, g_shade);
    fill_rect({r.x, r.y, r.w, t}, c); fill_rect({r.x, r.y + r.h - t, r.w, t}, c);
    fill_rect({r.x, r.y, t, r.h}, c); fill_rect({r.x + r.w - t, r.y, t, r.h}, c);
}

// 5x7 bitmap font: A-Z 0-9 and a few symbols (the editor's and the combination labels' only text)
const char* glyph_rows(char ch) {
    static const struct { char c; const char* rows; } tab[] = {
        {'A', "01110" "10001" "10001" "11111" "10001" "10001" "10001"}, {'B', "11110" "10001" "10001" "11110" "10001" "10001" "11110"},
        {'C', "01110" "10001" "10000" "10000" "10000" "10001" "01110"}, {'D', "11110" "10001" "10001" "10001" "10001" "10001" "11110"},
        {'E', "11111" "10000" "10000" "11110" "10000" "10000" "11111"}, {'F', "11111" "10000" "10000" "11110" "10000" "10000" "10000"},
        {'G', "01110" "10001" "10000" "10111" "10001" "10001" "01111"}, {'H', "10001" "10001" "10001" "11111" "10001" "10001" "10001"},
        {'I', "01110" "00100" "00100" "00100" "00100" "00100" "01110"}, {'J', "00111" "00010" "00010" "00010" "00010" "10010" "01100"},
        {'K', "10001" "10010" "10100" "11000" "10100" "10010" "10001"}, {'L', "10000" "10000" "10000" "10000" "10000" "10000" "11111"},
        {'M', "10001" "11011" "10101" "10101" "10001" "10001" "10001"}, {'N', "10001" "11001" "10101" "10011" "10001" "10001" "10001"},
        {'O', "01110" "10001" "10001" "10001" "10001" "10001" "01110"}, {'P', "11110" "10001" "10001" "11110" "10000" "10000" "10000"},
        {'Q', "01110" "10001" "10001" "10001" "10101" "10010" "01101"}, {'R', "11110" "10001" "10001" "11110" "10100" "10010" "10001"},
        {'S', "01111" "10000" "10000" "01110" "00001" "00001" "11110"}, {'T', "11111" "00100" "00100" "00100" "00100" "00100" "00100"},
        {'U', "10001" "10001" "10001" "10001" "10001" "10001" "01110"}, {'V', "10001" "10001" "10001" "10001" "10001" "01010" "00100"},
        {'W', "10001" "10001" "10001" "10101" "10101" "10101" "01010"}, {'X', "10001" "10001" "01010" "00100" "01010" "10001" "10001"},
        {'Y', "10001" "10001" "01010" "00100" "00100" "00100" "00100"}, {'Z', "11111" "00001" "00010" "00100" "01000" "10000" "11111"},
        {'0', "01110" "10001" "10011" "10101" "11001" "10001" "01110"}, {'1', "00100" "01100" "00100" "00100" "00100" "00100" "01110"},
        {'2', "01110" "10001" "00001" "00010" "00100" "01000" "11111"}, {'3', "11110" "00001" "00001" "01110" "00001" "00001" "11110"},
        {'4', "00010" "00110" "01010" "10010" "11111" "00010" "00010"}, {'5', "11111" "10000" "11110" "00001" "00001" "10001" "01110"},
        {'6', "00110" "01000" "10000" "11110" "10001" "10001" "01110"}, {'7', "11111" "00001" "00010" "00100" "01000" "01000" "01000"},
        {'8', "01110" "10001" "10001" "01110" "10001" "10001" "01110"}, {'9', "01110" "10001" "10001" "01111" "00001" "00010" "01100"},
        {'+', "00000" "00100" "00100" "11111" "00100" "00100" "00000"}, {'-', "00000" "00000" "00000" "11111" "00000" "00000" "00000"},
        {'.', "00000" "00000" "00000" "00000" "00000" "01100" "01100"}, {':', "00000" "01100" "01100" "00000" "01100" "01100" "00000"},
        {'/', "00001" "00010" "00010" "00100" "01000" "01000" "10000"},
    };
    for (auto& g : tab) if (g.c == ch) return g.rows;
    return nullptr;
}
float text_width(const std::string& s, float cell) { return s.empty() ? 0 : (s.size() * 6 - 1) * cell; }
void text(const std::string& s, float x, float y, float cell, const float* c) {   // x,y = top-left
    float px = x;
    for (char ch : s) {
        const char* g = glyph_rows((char)std::toupper((unsigned char)ch));
        if (g)
            for (int row = 0; row < 7; row++)
                for (int col = 0; col < 5; col++)
                    if (g[row * 5 + col] == '1') fill_rect({px + col * cell, y + row * cell, cell, cell}, c);
        px += 6 * cell;
    }
}
void text_center(const std::string& s, float cx, float cy, float maxw, float cell, const float* c) {
    if (text_width(s, cell) > maxw) cell = maxw / ((s.size() * 6 - 1));
    text(s, cx - text_width(s, cell) / 2, cy - 3.5f * cell, cell, c);
}

const char* k_vs = R"GLSL(
in vec2 a_pos;
in vec4 a_col;
uniform vec2 u_res;
out vec4 v_col;
void main() {
    v_col = a_col;
    gl_Position = vec4(a_pos.x / u_res.x * 2.0 - 1.0, 1.0 - a_pos.y / u_res.y * 2.0, 0.0, 1.0);
}
)GLSL";
const char* k_fs = R"GLSL(
in vec4 v_col;
out vec4 o_col;
void main() { o_col = v_col; }
)GLSL";

GLuint compile(GLenum type, const char* body) {
    const char* src[2] = {PSP_GLSL_VERSION, body};
    GLuint s = glCreateShader(type);
    glShaderSource(s, 2, src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        std::fprintf(stderr, "[TOUCH] shader: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}
bool gl_init() {
    if (g_prog) return true;
    GLuint vs = compile(GL_VERTEX_SHADER, k_vs), fs = compile(GL_FRAGMENT_SHADER, k_fs);
    if (!vs || !fs) return false;
    g_prog = glCreateProgram();
    glAttachShader(g_prog, vs);
    glAttachShader(g_prog, fs);
    glBindAttribLocation(g_prog, 0, "a_pos");
    glBindAttribLocation(g_prog, 1, "a_col");
    glLinkProgram(g_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
    if (!ok) { std::fprintf(stderr, "[TOUCH] link failed\n"); glDeleteProgram(g_prog); g_prog = 0; return false; }
    g_u_res = glGetUniformLocation(g_prog, "u_res");
    glGenVertexArrays(1, &g_vao);
    glGenBuffers(1, &g_vbo);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)(2 * sizeof(float)));
    return true;
}

// translucent fill; neutral controls (r=g=b=1) are dark navy so they show on light screens, face buttons keep their tint
const float* fill_col(bool down, float r, float g, float b, float alpha_mul) {
    static float c[4];
    const bool neutral = r == 1 && g == 1 && b == 1;
    c[0] = neutral ? 0.10f : r; c[1] = neutral ? 0.10f : g; c[2] = neutral ? 0.30f : b;
    c[3] = std::min(1.0f, (down ? (neutral ? 0.60f : 0.65f) : (neutral ? 0.32f : 0.35f)) * alpha_mul);
    return c;
}
const float* line_col(float alpha_mul) {
    static float c[4];
    c[0] = c[1] = c[2] = 1; c[3] = std::min(1.0f, 0.6f * alpha_mul);
    return c;
}

// The shape of a PSP button, centred at cx,cy with half-size s: arrows for the d-pad, the four face symbols in their
// colours, L / R, Start (play triangle) and Select (two bars).
void draw_btn_icon(Btn b, float cx, float cy, float s, float alpha) {
    static const float tint[4][3] = {{0.35f, 0.85f, 0.55f}, {0.95f, 0.40f, 0.40f}, {0.45f, 0.65f, 1.0f}, {0.95f, 0.55f, 0.85f}};
    static float c[4];
    const float t = std::max(2.0f, s * 0.22f);
    auto col = [&](float r, float g, float bl) { c[0] = r; c[1] = g; c[2] = bl; c[3] = alpha; return c; };
    switch (b) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:   // arrows (head + stem), so they cannot be mistaken for Start's play triangle
        tri(cx, cy - s, cx + s * 0.8f, cy + s * 0.05f, cx - s * 0.8f, cy + s * 0.05f, col(1, 1, 1));
        fill_rect({cx - s * 0.25f, cy, s * 0.5f, s}, col(1, 1, 1));
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        tri(cx, cy + s, cx - s * 0.8f, cy - s * 0.05f, cx + s * 0.8f, cy - s * 0.05f, col(1, 1, 1));
        fill_rect({cx - s * 0.25f, cy - s, s * 0.5f, s}, col(1, 1, 1));
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
        tri(cx - s, cy, cx + s * 0.05f, cy - s * 0.8f, cx + s * 0.05f, cy + s * 0.8f, col(1, 1, 1));
        fill_rect({cx, cy - s * 0.25f, s, s * 0.5f}, col(1, 1, 1));
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
        tri(cx + s, cy, cx - s * 0.05f, cy + s * 0.8f, cx - s * 0.05f, cy - s * 0.8f, col(1, 1, 1));
        fill_rect({cx - s, cy - s * 0.25f, s, s * 0.5f}, col(1, 1, 1));
        break;
    case SDL_CONTROLLER_BUTTON_Y: {
        const float* k = col(tint[0][0], tint[0][1], tint[0][2]);
        line(cx, cy - s, cx + s, cy + s * 0.8f, t, k); line(cx + s, cy + s * 0.8f, cx - s, cy + s * 0.8f, t, k); line(cx - s, cy + s * 0.8f, cx, cy - s, t, k);
        break; }
    case SDL_CONTROLLER_BUTTON_B: ring(cx, cy, s, t, col(tint[1][0], tint[1][1], tint[1][2])); break;
    case SDL_CONTROLLER_BUTTON_A: {
        const float* k = col(tint[2][0], tint[2][1], tint[2][2]);
        line(cx - s, cy - s, cx + s, cy + s, t, k); line(cx + s, cy - s, cx - s, cy + s, t, k);
        break; }
    case SDL_CONTROLLER_BUTTON_X: frame_rect({cx - s, cy - s, 2 * s, 2 * s}, t, col(tint[3][0], tint[3][1], tint[3][2])); break;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: text_center("L", cx, cy, s * 4, s * 2 / 7.0f * 1.1f, col(1, 1, 1)); break;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: text_center("R", cx, cy, s * 4, s * 2 / 7.0f * 1.1f, col(1, 1, 1)); break;
    case SDL_CONTROLLER_BUTTON_MISC1: text_center("R2", cx, cy, s * 4, s * 2 / 7.0f * 0.9f, col(1, 1, 1)); break;
    case SDL_CONTROLLER_BUTTON_START:   // a play triangle inside a ring: unmistakable next to the d-pad's Right arrow
        ring(cx, cy, s * 1.15f, t, col(1, 1, 1));
        tri(cx - s * 0.35f, cy - s * 0.6f, cx + s * 0.6f, cy, cx - s * 0.35f, cy + s * 0.6f, col(1, 1, 1));
        break;
    case SDL_CONTROLLER_BUTTON_BACK:
        fill_rect({cx - s, cy - s * 0.55f, 2 * s, s * 0.4f}, col(1, 1, 1));
        fill_rect({cx - s, cy + s * 0.15f, 2 * s, s * 0.4f}, col(1, 1, 1));
        break;
    default: break;
    }
}
// a combination's buttons as a row (or rows) of icons inside a circle of radius r
void draw_combo_icons(const std::vector<Btn>& btns, float cx, float cy, float r, float alpha) {
    const int n = (int)btns.size();
    if (n == 0) return;
    const int rows = (n + 2) / 3;
    const float s = r * (rows == 1 ? (n == 1 ? 0.5f : n == 2 ? 0.36f : 0.28f) : rows == 2 ? 0.25f : 0.19f);
    const float step = s * 2.5f;
    for (int ro = 0; ro < rows; ro++) {
        const int from = ro * 3, cnt = std::min(3, n - from);
        const float y = cy + (ro - (rows - 1) * 0.5f) * step;
        for (int i = 0; i < cnt; i++) draw_btn_icon(btns[(size_t)(from + i)], cx + (i - (cnt - 1) * 0.5f) * step, y, s, alpha);
    }
}

void draw_stick(float cx, float cy, float r, float knob_x, float knob_y, float am, float lw) {
    fill_circle(cx, cy, r, fill_col(false, 1, 1, 1, am));
    ring(cx, cy, r, lw, g_white);
    const bool act = knob_x != 0 || knob_y != 0;
    const float kr = r * 0.42f * (act ? 1.2f : 1.0f);
    const float kx = cx + knob_x * (r - kr), ky = cy + knob_y * (r - kr);
    fill_circle(kx, ky, kr, fill_col(act, 1, 1, 1, am));
    ring(kx, ky, kr, lw, g_white);
}

// Moves what was drawn since vertex `from` so that its middle is at x, y.
void centre_drawn(size_t from, float x, float y) {
    if (from >= g_vtx.size()) return;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (size_t i = from; i < g_vtx.size(); i++) { x0 = std::min(x0, g_vtx[i].x); x1 = std::max(x1, g_vtx[i].x); y0 = std::min(y0, g_vtx[i].y); y1 = std::max(y1, g_vtx[i].y); }
    for (size_t i = from; i < g_vtx.size(); i++) { g_vtx[i].x += x - (x0 + x1) / 2; g_vtx[i].y += y - (y0 + y1) / 2; }
}
// The battle buttons' pictures, drawn as shapes. BRV, HP and EX stay words: they are the game's own names for them.
void draw_battle_icon(int move, const Circle& b, float lw, const float* c) {
    const float x = b.x, y = b.y, s = b.r * 0.55f, t = std::max(lw * 1.3f, b.r * 0.11f);
    const auto reticle = [&](float r) {   // a ring with four ticks: "lock on"
        ring(x, y, r, t * 0.8f, c);
        for (int i = 0; i < 4; i++) {
            const float dx = i == 0 ? 1.f : i == 2 ? -1.f : 0.f, dy = i == 1 ? 1.f : i == 3 ? -1.f : 0.f;
            line(x + dx * r * 0.7f, y + dy * r * 0.7f, x + dx * r * 1.45f, y + dy * r * 1.45f, t * 0.8f, c);
        }
    };
    switch (move) {
    case PSP_TOUCH_DODGE: {   // a step round: a three quarter turn with an arrow head
        const int n = 14;
        for (int i = 0; i < n; i++) {
            const float a0 = 3.14159f * (0.9f + 1.35f * i / n), a1 = 3.14159f * (0.9f + 1.35f * (i + 1) / n);
            line(x + s * std::cos(a0), y + s * 0.2f + s * std::sin(a0), x + s * std::cos(a1), y + s * 0.2f + s * std::sin(a1), t, c);
        }
        const float a = 3.14159f * 2.25f, ex = x + s * std::cos(a), ey = y + s * 0.2f + s * std::sin(a), tx = -std::sin(a), ty = std::cos(a);
        tri(ex + tx * s * 0.75f, ey + ty * s * 0.75f, ex + ty * s * 0.5f, ey - tx * s * 0.5f, ex - ty * s * 0.5f, ey + tx * s * 0.5f, c);
        break; }
    case PSP_TOUCH_DASH:   // two chevrons, going fast
        for (int i = 0; i < 2; i++) {
            const float ox = x - s * 0.55f + i * s * 0.75f;
            line(ox, y - s * 0.75f, ox + s * 0.6f, y, t, c); line(ox + s * 0.6f, y, ox, y + s * 0.75f, t, c);
        }
        break;
    case PSP_TOUCH_LOCK_LEFT:
    case PSP_TOUCH_LOCK_RIGHT: {   // a small reticle and an arrow head beside it
        const float d = move == PSP_TOUCH_LOCK_LEFT ? -1.f : 1.f, cx = x - d * s * 0.35f;
        ring(cx, y, s * 0.48f, t * 0.8f, c);
        fill_circle(cx, y, s * 0.13f, c, 16);
        tri(x + d * s * 1.15f, y, x + d * s * 0.45f, y - s * 0.6f, x + d * s * 0.45f, y + s * 0.6f, c);
        break; }
    case PSP_TOUCH_LOCK_NEAREST:
        reticle(s * 0.75f);
        fill_circle(x, y, s * 0.25f, c, 16);
        break;
    default: {
        const bool ex_move = move == PSP_TOUCH_EX && (moves_now() & k_moves_ex);
        text_center(ex_move ? "EX ATK" : move == PSP_TOUCH_ASSIST_BRV ? "BRV" : move == PSP_TOUCH_ASSIST_HP ? "HP" : "EX", x, y, b.r * 1.55f, b.r * 0.085f, c);
    }
    }
}

void draw_control(const Ctl& c, float lw) {
    if (c.type == T_STICK && g_float && !g_edit && !g_fl_active) return;   // floating stick: only drawn while in use
    const float am = c.on ? c.a : c.a * 0.55f;   // disabled controls (editor only) are drawn faint
    const float* wl = g_white;
    float white_local[4];
    std::memcpy(white_local, wl, sizeof white_local);
    g_white[3] = std::min(1.0f, 0.6f * am);
    const bool dn = c.pressed;
    const float grow = dn ? 1.16f : 1.0f;   // a pressed control is drawn larger (the touch area stays the same)
    if (c.type == T_STICK) {
        Circle b = circle_of(c);
        if (g_float && !g_edit) { b.x = g_fl_cx; b.y = g_fl_cy; }
        draw_stick(b.x, b.y, b.r, g_knob_x, g_knob_y, am, lw);
    } else if (c.type == T_DPAD) {
        // one cross: filled body, an outline with a dark halo, an arrow in every arm; a pressed arm is brighter and drawn larger
        const Rect r = rect_of(c);
        const float cx = r.x + r.w / 2, cy = r.y + r.h / 2, S = r.w / 2, A = S * 0.33f;
        const float px[12] = {-A, A, A, S, S, A, A, -A, -A, -S, -S, -A};
        const float py[12] = {-S, -S, -A, -A, A, A, S, S, A, A, -A, -A};
        const float* body = fill_col(false, 1, 1, 1, am);
        for (int i = 0; i < 12; i++) {
            const int j = (i + 1) % 12;
            tri(cx, cy, cx + px[i], cy + py[i], cx + px[j], cy + py[j], body);
        }
        for (int i = 0; i < 12; i++) {   // outline (dark halo first, then white)
            const int j = (i + 1) % 12;
            line(cx + px[i], cy + py[i], cx + px[j], cy + py[j], lw * 3.2f, g_shade);
        }
        for (int i = 0; i < 12; i++) {
            const int j = (i + 1) % 12;
            line(cx + px[i], cy + py[i], cx + px[j], cy + py[j], lw, g_white);
        }
        const float dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
        for (int i = 0; i < 4; i++) {
            const float qx = -dy[i], qy = dx[i];
            if (g_dpad_dir[i]) {   // the pressed arm: brighter and a little larger than the cross
                const float g = 1.12f;
                const float* hl = fill_col(true, 1, 1, 1, am);
                const float x0 = cx + dx[i] * A * 0.4f, y0 = cy + dy[i] * A * 0.4f, x1 = cx + dx[i] * S * g, y1 = cy + dy[i] * S * g;
                quad(x0 + qx * A * g, y0 + qy * A * g, x1 + qx * A * g, y1 + qy * A * g, x1 - qx * A * g, y1 - qy * A * g, x0 - qx * A * g, y0 - qy * A * g, hl);
            }
            const float k = g_dpad_dir[i] ? 1.12f : 1.0f;
            tri(cx + dx[i] * S * 0.82f * k, cy + dy[i] * S * 0.82f * k,
                cx + dx[i] * S * 0.50f * k + qx * A * 0.55f, cy + dy[i] * S * 0.50f * k + qy * A * 0.55f,
                cx + dx[i] * S * 0.50f * k - qx * A * 0.55f, cy + dy[i] * S * 0.50f * k - qy * A * 0.55f, g_white);
        }
    } else if (c.type == T_FACE || c.type == T_COMBO) {
        static const float tint[4][3] = {{0.35f, 0.85f, 0.55f}, {0.95f, 0.40f, 0.40f}, {0.45f, 0.65f, 1.0f}, {0.95f, 0.55f, 0.85f}};
        Circle b = circle_of(c);
        b.r *= grow;
        const bool latched_look = c.latch && c.latched;
        if (c.type == T_FACE) {
            const int i = c.face;
            fill_circle(b.x, b.y, b.r, fill_col(dn, tint[i][0], tint[i][1], tint[i][2], am));
            ring(b.x, b.y, b.r, lw, g_white);
            static float sym[4]; sym[0] = tint[i][0]; sym[1] = tint[i][1]; sym[2] = tint[i][2]; sym[3] = std::min(1.0f, 0.9f * am);
            const float s = b.r * 0.46f, t = lw * 1.3f;
            if (i == 0) {
                line(b.x, b.y - s, b.x + s, b.y + s * 0.8f, t, sym);
                line(b.x + s, b.y + s * 0.8f, b.x - s, b.y + s * 0.8f, t, sym);
                line(b.x - s, b.y + s * 0.8f, b.x, b.y - s, t, sym);
            } else if (i == 1) ring(b.x, b.y, s, t, sym);
            else if (i == 2) { line(b.x - s, b.y - s, b.x + s, b.y + s, t, sym); line(b.x + s, b.y - s, b.x - s, b.y + s, t, sym); }
            else frame_rect({b.x - s, b.y - s, 2 * s, 2 * s}, t, sym);
        } else {
            fill_circle(b.x, b.y, b.r, fill_col(dn || latched_look, 0.55f, 0.45f, 0.95f, am));
            ring(b.x, b.y, b.r, lw, g_white);
            if (c.latch) ring(b.x, b.y, b.r * 0.86f, lw * 0.6f, g_white);   // a second ring marks toggle-hold buttons
            draw_combo_icons(c.btns, b.x, b.y, b.r, std::min(1.0f, 0.95f * am));
        }
    } else if (c.type == T_MOVE) {
        static const float tint[PSP_TOUCH_MOVES][3] = {{0.45f, 0.65f, 1.0f}, {0.35f, 0.85f, 0.55f}, {0.95f, 0.40f, 0.40f}, {0.95f, 0.55f, 0.85f}, {1.0f, 0.75f, 0.25f},
                                                      {0.30f, 0.80f, 0.90f}, {0.30f, 0.80f, 0.90f}, {0.30f, 0.80f, 0.90f}};
        Circle b = circle_of(c);
        b.r *= grow;
        const bool grey = !g_edit && !c.usable() && !dn;
        const float* k = tint[c.move];
        fill_circle(b.x, b.y, b.r, grey ? fill_col(false, 0.42f, 0.42f, 0.45f, am * 1.2f) : fill_col(dn, k[0], k[1], k[2], am * (dn ? 1.0f : 1.4f)));
        if (grey) g_white[3] *= 0.45f;
        ring(b.x, b.y, b.r, lw, g_white);
        static float tc[4];
        tc[0] = tc[1] = tc[2] = grey ? 0.85f : 1.0f;
        tc[3] = std::min(1.0f, (grey ? 0.85f : 0.95f) * am);
        const size_t from = g_vtx.size();
        draw_battle_icon(c.move == PSP_TOUCH_LOCK_LEFT && one_lock() ? PSP_TOUCH_LOCK_NEAREST : c.move, b, lw, tc);   // (one opponent: the reticle, no arrow)
        centre_drawn(from, b.x, b.y);
    } else if (c.type == T_RECT) {
        Rect r = rect_of(c);
        if (grow != 1.0f) { r.x -= r.w * (grow - 1) / 2; r.y -= r.h * (grow - 1) / 2; r.w *= grow; r.h *= grow; }
        fill_rect(r, fill_col(dn, 1, 1, 1, am));
        frame_rect(r, lw, g_white);
        if (c.glyph == 'L' || c.glyph == 'R') {
            text_center(std::string(1, c.glyph), r.x + r.w / 2, r.y + r.h / 2, r.w, r.h / 9.0f, g_white);
        } else if (c.glyph == 'E') {
            const float sy = r.y + r.h / 2;
            fill_rect({r.x + r.w / 2 - r.h * 0.45f, sy - r.h * 0.22f, r.h * 0.9f, r.h * 0.12f}, g_white);
            fill_rect({r.x + r.w / 2 - r.h * 0.45f, sy + r.h * 0.10f, r.h * 0.9f, r.h * 0.12f}, g_white);
        } else {
            draw_btn_icon(SDL_CONTROLLER_BUTTON_START, r.x + r.w / 2, r.y + r.h / 2, r.h * 0.27f, std::min(1.0f, 0.9f * am));
        }
    } else if (c.type == T_MENU) {
        Circle b = circle_of(c);
        b.r *= grow;
        fill_circle(b.x, b.y, b.r, fill_col(dn, 1, 1, 1, am));
        ring(b.x, b.y, b.r, lw, g_white);
        for (int i = -1; i <= 1; i++) fill_rect({b.x - b.r * 0.5f, b.y + i * b.r * 0.34f - lw * 0.5f, b.r, lw}, g_white);
    }
    std::memcpy(g_white, white_local, sizeof g_white);
}

void draw_editor(float lw) {
    const float w = (float)g_win_w, h = (float)g_win_h;
    static float backdrop[4] = {0.0f, 0.0f, 0.05f, 0.5f};
    fill_rect({0, 0, w, h}, backdrop);
}

void draw_editor_ui(float lw) {
    const float w = (float)g_win_w, h = (float)g_win_h;
    build_ui();
    static float title[4] = {1, 1, 1, 1};
    const float cell = 0.0055f * g_u;
    text_center(g_pick ? "CHOOSE THE BUTTONS" : "EDIT TOUCH CONTROLS", w / 2, 0.215f * h, 0.7f * w, cell * 1.2f, title);
    if (!g_pick) {
        text_center(g_sel >= 0 ? "DRAG TO MOVE. USE THE BUTTONS BELOW." : "DRAG A CONTROL TO MOVE IT. TAP TO SELECT.", w / 2, 0.265f * h, 0.8f * w, cell * 0.75f, title);
    }
    // selection highlight
    if (!g_pick && g_sel >= 0 && g_sel < (int)g_ctl.size()) {
        static float hl[4] = {1.0f, 0.85f, 0.2f, 0.95f};
        const Ctl& c = g_ctl[(size_t)g_sel];
        if (is_round(c)) { const Circle b = circle_of(c); ring(b.x, b.y, b.r * 1.18f, lw * 1.2f, hl); }
        else { Rect r = rect_of(c); const float g = lw * 3; frame_rect({r.x - g, r.y - g, r.w + 2 * g, r.h + 2 * g}, lw * 1.2f, hl); }
    }
    for (auto& b : g_ui) {
        static float f1[4], f2[4] = {1, 1, 1, 0.9f};
        f1[0] = 0.12f; f1[1] = 0.14f; f1[2] = 0.35f; f1[3] = 0.92f;
        if (b.lit) { f1[0] = 0.85f; f1[1] = 0.65f; f1[2] = 0.15f; }
        fill_rect(b.r, f1);
        frame_rect(b.r, lw, f2);
        if (b.icon >= 0) draw_btn_icon(k_names[b.icon].b, b.r.x + b.r.w / 2, b.r.y + b.r.h / 2, std::min(b.r.w, b.r.h) * 0.28f, 1.0f);
        else text_center(b.text, b.r.x + b.r.w / 2, b.r.y + b.r.h / 2, b.r.w * 0.9f, b.r.h / 13.0f, f2);
    }
    if (g_pick) {
        static float c2[4] = {1, 1, 1, 1};
        if (g_pick_set.empty()) text_center("NOTHING YET", w / 2, 0.315f * h, 0.8f * w, cell, c2);
        else {   // the chosen buttons as shapes, joined by plus signs
            const float is = 0.03f * g_u, stepx = is * 2.6f;
            const float total = (float)g_pick_set.size() * stepx - is * 0.6f;
            float px = w / 2 - total / 2 + is;
            for (size_t i = 0; i < g_pick_set.size(); i++) {
                if (i) text_center("+", px - stepx / 2, 0.315f * h, is * 2, is * 0.25f, c2);
                draw_btn_icon(g_pick_set[i], px, 0.315f * h, is, 1.0f);
                px += stepx;
            }
        }
    }
}
}  // namespace

void psp_touch_draw(int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (resolve_mode() == 2 && !g_edit) return;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (w != g_win_w || h != g_win_h || (g_loaded && eff_tall(w, h) != g_tall)) {
        g_win_w = w; g_win_h = h;
        // the window changed shape (a folding phone opened or closed) or Tall Screen was switched: the other layout
        if (g_loaded && eff_tall(w, h) != g_tall) {
            release_all();
            g_sel = -1; g_pick = false; g_drags.clear(); g_ui_fingers.clear();   // an open editor stays open, on the other layout
            g_loaded = false;
        }
        g_u = unit_for(w, h, eff_tall(w, h));
    }
    load_layout();
    {   // PSPRECOMP_TOUCH_EDIT=1: open the layout editor at start (testing)
        static bool once = false;
        if (!once && g_loaded) { once = true; if (ENV_HOT("PSPRECOMP_TOUCH_EDIT")) psp_touch_edit_begin(); }
    }
    if (!shown()) return;
    g_vtx.clear();
    const float lw = std::max(2.0f, 0.006f * g_u);
    if (g_edit) draw_editor(lw);
    // a game window with rows is up (TAG-IN, the enemy list): the controls drawn over it step back, so its cards can be read
    float wx0 = 1e9f, wy0 = 1e9f, wx1 = -1e9f, wy1 = -1e9f;
    if (!g_edit && g_picture.w > 0 && std::chrono::steady_clock::now() - g_rows_at < std::chrono::milliseconds(200))
        for (const Row& r : g_rows) {
            wx0 = std::min(wx0, g_picture.x + r.x0 * g_picture.w / 480.0f); wx1 = std::max(wx1, g_picture.x + r.x1 * g_picture.w / 480.0f);
            wy0 = std::min(wy0, g_picture.y + r.y0 * g_picture.h / 272.0f); wy1 = std::max(wy1, g_picture.y + r.y1 * g_picture.h / 272.0f);
        }
    for (const Ctl& c : g_ctl) {
        if (!g_edit && !c.visible()) continue;
        const float x = c.x * g_win_w, y = c.y * g_win_h, m = (c.type == T_DPAD ? 0.15f : 0.06f) * g_u * c.s;
        if (x > wx0 - m && x < wx1 + m && y > wy0 - m && y < wy1 + m) { Ctl under = c; under.a *= 0.2f; draw_control(under, lw); }
        else draw_control(c, lw);
    }
    if (g_rfl_active && !g_edit) {   // the right (camera) stick, only while in use
        const float* wl = g_white; (void)wl;
        g_white[3] = 0.6f;
        draw_stick(g_rfl_cx, g_rfl_cy, 0.17f * g_u, g_rknob_x, g_rknob_y, 1.0f, lw);
    }
    if (g_edit) draw_editor_ui(lw);

    // ---- submit (state saved and restored: the GE tracks its own GL state) ----
    if (!gl_init()) return;
    GLint prev_prog = 0, prev_vao = 0, prev_abo = 0, prev_vp[4], prev_blend_src_rgb, prev_blend_dst_rgb, prev_blend_src_a, prev_blend_dst_a;
    GLboolean prev_blend = glIsEnabled(GL_BLEND), prev_depth = glIsEnabled(GL_DEPTH_TEST), prev_cull = glIsEnabled(GL_CULL_FACE),
              prev_scissor = glIsEnabled(GL_SCISSOR_TEST), prev_stencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean cmask[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_abo);
    glGetIntegerv(GL_VIEWPORT, prev_vp);
    glGetIntegerv(GL_BLEND_SRC_RGB, &prev_blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &prev_blend_dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &prev_blend_src_a);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &prev_blend_dst_a);
    glGetBooleanv(GL_COLOR_WRITEMASK, cmask);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST); glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_prog);
    glUniform2f(g_u_res, (float)w, (float)h);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(g_vtx.size() * sizeof(Vtx)), g_vtx.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g_vtx.size());
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev_abo);
    glBindVertexArray((GLuint)prev_vao);
    glUseProgram((GLuint)prev_prog);
    glBlendFuncSeparate(prev_blend_src_rgb, prev_blend_dst_rgb, prev_blend_src_a, prev_blend_dst_a);
    if (!prev_blend) glDisable(GL_BLEND);
    if (prev_depth) glEnable(GL_DEPTH_TEST);
    if (prev_cull) glEnable(GL_CULL_FACE);
    if (prev_scissor) glEnable(GL_SCISSOR_TEST);
    if (prev_stencil) glEnable(GL_STENCIL_TEST);
    glColorMask(cmask[0], cmask[1], cmask[2], cmask[3]);
    glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
}

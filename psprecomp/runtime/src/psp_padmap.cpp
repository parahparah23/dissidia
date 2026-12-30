// Controller + keyboard remapping, controller identification, the controller database, unmapped-joystick fallback and
// Steam Input handling.
#include "psp_padmap.h"
#include "psp_env_hot.h"
#include "psp_runtime.h"
#include "psp_settings.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#include "psp_controllerdb_data.inc"

namespace padmap {

const Action kActions[] = {
    {"cross", "Cross", K_CROSS},          {"circle", "Circle", K_CIRCLE},    {"square", "Square", K_SQUARE},     {"triangle", "Triangle", K_TRI},
    {"l", "L", K_L},                      {"r", "R", K_R},                   {"start", "Start", K_START},        {"select", "Select", K_SELECT},
    {"up", "D-pad Up", K_UP},             {"down", "D-pad Down", K_DOWN},    {"left", "D-pad Left", K_LEFT},     {"right", "D-pad Right", K_RIGHT},
    {"r2", "R2", K_R2},
    {"camera", "Camera re-center", CAM},
    {"dodge", "Dodge (R + Cross)", K_R | K_CROSS},          {"dash", "Dash (R + Triangle)", K_R | K_TRI},
    {"exmode", "EX Mode (R + Square)", K_R | K_SQUARE},     {"summon", "Summon (R + Circle)", K_R | K_CIRCLE},
    {"brave", "Brave assist (L + Circle)", K_L | K_CIRCLE}, {"hpassist", "HP assist (L + Square)", K_L | K_SQUARE},
    {"lockl", "Lock left (hold: core)", K_LOCK_L},          {"lockr", "Lock right (hold: core)", K_LOCK_R},
    {"locknear", "Lock nearest enemy", K_LOCK_NEAR},        {"lockcore", "Lock EX / summon core", K_LOCK_CORE},
    {"locklist", "Enemy list (hold)", K_LOCK_LIST},
};
const int kNumActions = int(sizeof kActions / sizeof *kActions);
const int kNumBasic = 13;

namespace {
std::mutex g_mu;
bool g_swap_ab = false, g_lr = false, g_r2_on = false, g_lock_on = false;
uint32_t g_l2 = K_L, g_r2 = K_R;
std::map<std::string, Layout> g_layouts;
std::string g_vr_guid;
std::vector<KeyBind> g_keys;
bool g_keys_loaded = false;

std::string saved(const std::string& key) { return psp_settings_saved_value(key.c_str()); }
const char* input_id(int i) {   // the name used in settings.ini
    if (i == I_LT) return "lefttrigger";
    if (i == I_RT) return "righttrigger";
    if (i >= I_X0) { static const auto names = [] { std::array<std::string, N_EXTRA> a; for (int k = 0; k < N_EXTRA; ++k) a[size_t(k)] = "extra" + std::to_string(k); return a; }(); return names[size_t(i - I_X0)].c_str(); }
    return SDL_GameControllerGetStringForButton(SDL_GameControllerButton(i));
}
int input_from_id(const std::string& s) {
    if (s == "lefttrigger") return I_LT;
    if (s == "righttrigger") return I_RT;
    if (s.rfind("extra", 0) == 0) { const int k = std::atoi(s.c_str() + 5); return k >= 0 && k < N_EXTRA ? I_X0 + k : -1; }
    const SDL_GameControllerButton b = SDL_GameControllerGetButtonFromString(s.c_str());
    return b == SDL_CONTROLLER_BUTTON_INVALID ? -1 : int(b);
}
Layout make_default(const std::string& guid = "") {
    Layout l{};
    l.in[SDL_CONTROLLER_BUTTON_A] = g_swap_ab ? K_CIRCLE : K_CROSS;
    l.in[SDL_CONTROLLER_BUTTON_B] = g_swap_ab ? K_CROSS : K_CIRCLE;
    l.in[SDL_CONTROLLER_BUTTON_X] = K_SQUARE;
    l.in[SDL_CONTROLLER_BUTTON_Y] = K_TRI;
    l.in[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = g_lr ? 0 : K_L;
    l.in[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = g_lr ? 0 : K_R;
    l.in[SDL_CONTROLLER_BUTTON_DPAD_UP] = K_UP;
    l.in[SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = K_RIGHT;
    l.in[SDL_CONTROLLER_BUTTON_DPAD_DOWN] = K_DOWN;
    l.in[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = K_LEFT;
    l.in[SDL_CONTROLLER_BUTTON_START] = K_START;
    l.in[SDL_CONTROLLER_BUTTON_BACK] = K_SELECT;
    l.in[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = CAM;
    l.in[I_LT] = g_lr ? K_L : g_l2;
    l.in[I_RT] = g_lr ? K_R : g_r2;
    // Lock-on: the triggers (or, with L / R there, the shoulders) switch the lock. The old launchers' Dodge / Dash on the triggers is not kept.
    if (g_lock_on && g_lr) { l.in[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = K_LOCK_L; l.in[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = K_LOCK_R; }
    else if (g_lock_on) {
        if (g_l2 == K_L || g_l2 == (K_R | K_CROSS)) l.in[I_LT] = K_LOCK_L;
        if (g_r2 == K_R || g_r2 == (K_R | K_TRI)) l.in[I_RT] = K_LOCK_R;
    }
    if (g_r2_on) l.in[SDL_CONTROLLER_BUTTON_LEFTSTICK] = K_R2;
    if (!guid.empty() && guid == g_vr_guid) {
        l.in[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = K_L; l.in[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = K_R;
        l.in[I_LT] = K_R | K_TRI; l.in[I_RT] = K_R | K_CROSS; l.in[SDL_CONTROLLER_BUTTON_LEFTSTICK] = K_SELECT;
    }
    return l;
}
std::string layout_to_string(const Layout& l, const std::string& guid) {   // only what differs from the defaults
    const Layout d = make_default(guid);
    std::string s;
    for (int i = 0; i < N_INPUTS; ++i)
        if (l.in[i] != d.in[i]) {
            char b[48];
            std::snprintf(b, sizeof b, "%s%s:%x", s.empty() ? "" : ",", input_id(i), unsigned(l.in[i]));
            s += b;
        }
    for (const Chord& c : l.chord)
        if (c.mask) { char b[80]; std::snprintf(b, sizeof b, "%s%s+%s:%x", s.empty() ? "" : ",", input_id(c.a), input_id(c.b), unsigned(c.mask)); s += b; }
    return s;
}
Layout string_to_layout(const std::string& s, const std::string& guid) {
    Layout l = make_default(guid);
    int nc = 0;
    size_t p = 0;
    while (p < s.size()) {
        size_t e = s.find(',', p);
        if (e == std::string::npos) e = s.size();
        const std::string item = s.substr(p, e - p);
        const size_t c = item.find(':');
        if (c != std::string::npos) {
            const std::string what = item.substr(0, c);
            const uint32_t m = uint32_t(std::strtoul(item.c_str() + c + 1, nullptr, 16));
            if (const size_t plus = what.find('+'); plus != std::string::npos) {
                const int a = input_from_id(what.substr(0, plus)), b = input_from_id(what.substr(plus + 1));
                if (a >= 0 && b >= 0 && a != b && nc < N_CHORDS) l.chord[nc++] = {uint8_t(a), uint8_t(b), m};
            } else if (const int in = input_from_id(what); in >= 0) l.in[in] = m;
        }
        p = e + 1;
    }
    return l;
}

// ---- keyboard ----
std::vector<KeyBind> default_keys() {
    std::vector<KeyBind> keys = {{SDLK_UP, K_UP}, {SDLK_RIGHT, K_RIGHT}, {SDLK_DOWN, K_DOWN}, {SDLK_LEFT, K_LEFT},
            {SDLK_x, K_CROSS}, {SDLK_RETURN, K_CROSS}, {SDLK_z, K_CIRCLE}, {SDLK_a, K_SQUARE}, {SDLK_s, K_TRI},
            {SDLK_q, K_L}, {SDLK_w, K_R}, {SDLK_SPACE, K_START}, {SDLK_TAB, K_SELECT},
            // One key for a move that takes two buttons at once (both go down in the same pad read, which the game needs: R held first blocks instead).
            {SDLK_d, K_R | K_CROSS}, {SDLK_f, K_R | K_TRI}, {SDLK_e, K_R | K_SQUARE}, {SDLK_v, K_R | K_CIRCLE},
            {SDLK_1, K_L | K_CIRCLE}, {SDLK_2, K_L | K_SQUARE}, {SDLK_c, CAM}};
    if (g_lock_on) keys.insert(keys.end(), {{SDLK_g, K_LOCK_L}, {SDLK_h, K_LOCK_R}, {SDLK_t, K_LOCK_NEAR}, {SDLK_y, K_LOCK_CORE}});
    if (g_r2_on) keys.push_back({SDLK_r, K_R2});
    return keys;
}
void load_keys_locked() {
    if (g_keys_loaded) return;
    g_keys_loaded = true;
    g_keys = default_keys();
    const std::string s = saved("keymap");
    if (s.empty()) return;
    std::vector<KeyBind> v;
    size_t p = 0;
    while (p < s.size()) {
        size_t e = s.find(',', p);
        if (e == std::string::npos) e = s.size();
        const std::string item = s.substr(p, e - p);
        const size_t c = item.find(':');
        if (c != std::string::npos) {
            const SDL_Keycode k = SDL_Keycode(std::strtol(item.c_str(), nullptr, 16));
            const uint32_t m = uint32_t(std::strtoul(item.c_str() + c + 1, nullptr, 16));
            if (k != SDLK_UNKNOWN && m && !key_reserved(k)) v.push_back({k, m});
        }
        p = e + 1;
    }
    if (!v.empty()) {
        for (const KeyBind& d : g_keys)
            if ((d.mask & K_LOCK_ALL) && std::none_of(v.begin(), v.end(), [&](const KeyBind& b) { return b.key == d.key || b.mask == d.mask; })) v.push_back(d);
        g_keys = v;
    }
}
void save_keys_locked() {
    const std::vector<KeyBind> d = default_keys();
    bool same = d.size() == g_keys.size();
    for (size_t i = 0; same && i < d.size(); ++i) same = d[i].key == g_keys[i].key && d[i].mask == g_keys[i].mask;
    std::string s;
    if (!same)
        for (const KeyBind& k : g_keys) { char b[40]; std::snprintf(b, sizeof b, "%s%x:%x", s.empty() ? "" : ",", unsigned(k.key), unsigned(k.mask)); s += b; }
    psp_settings_save_value("keymap", s);
}
}  // namespace

bool key_reserved(SDL_Keycode k) {
    switch (k) {
    case SDLK_UNKNOWN: case SDLK_ESCAPE: case SDLK_F1: case SDLK_F2: case SDLK_F6: case SDLK_F7: case SDLK_F8: case SDLK_F9: case SDLK_F11: case SDLK_PAGEUP: case SDLK_PAGEDOWN:
    case SDLK_LALT: case SDLK_RALT: case SDLK_LGUI: case SDLK_RGUI: case SDLK_LCTRL: case SDLK_RCTRL: case SDLK_AC_BACK: return true;
    default: return false;
    }
}

void set_defaults(bool swap_ab, bool lr_triggers, uint32_t l2, uint32_t r2) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_swap_ab == swap_ab && g_lr == lr_triggers && g_l2 == l2 && g_r2 == r2) return;
    g_swap_ab = swap_ab; g_lr = lr_triggers; g_l2 = l2; g_r2 = r2;
    g_layouts.clear();
}
void set_vr_pad(const std::string& guid) { std::lock_guard<std::mutex> lk(g_mu); g_vr_guid = guid; g_layouts.erase(guid); }   // (called from the render thread)
void set_lock_defaults(bool on) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_lock_on == on) return;
    g_lock_on = on;
    g_layouts.clear(); g_keys_loaded = false;
}
void set_r2_default(bool on) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_r2_on = on;
    g_layouts.clear(); g_keys_loaded = false;
}
Layout default_layout() { std::lock_guard<std::mutex> lk(g_mu); return make_default(); }
Layout layout(const std::string& guid) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_layouts.find(guid);
    if (it == g_layouts.end()) it = g_layouts.emplace(guid, string_to_layout(saved("pad." + guid), guid)).first;
    return it->second;
}
bool layout_is_default(const std::string& guid) {
    const Layout l = layout(guid);
    std::lock_guard<std::mutex> lk(g_mu);
    return layout_to_string(l, guid).empty();
}
std::string bind(const std::string& guid, int action, int input) {
    if (action < 0 || action >= kNumActions || input < 0 || input >= N_INPUTS) return "";
    Layout l = layout(guid);
    std::lock_guard<std::mutex> lk(g_mu);
    const uint32_t m = kActions[action].mask;
    std::vector<int> old;
    for (int i = 0; i < N_INPUTS; ++i) if (l.in[i] == m) old.push_back(i);
    if (std::find(old.begin(), old.end(), input) != old.end() && old.size() == 1) return "";
    const uint32_t displaced = l.in[input];
    l.in[input] = m;
    bool first = true;
    for (int o : old) { if (o == input) continue; l.in[o] = first ? displaced : 0; first = false; }
    for (Chord& c : l.chord) if (c.mask == m) c = {};
    std::string note;
    if (displaced && displaced != m) {
        bool still = false;
        for (int i = 0; i < N_INPUTS; ++i) still |= l.in[i] == displaced;
        if (!still) { const int a = action_of_mask(displaced); if (a >= 0) note = std::string(kActions[a].label) + " is now unbound"; }
    }
    g_layouts[guid] = l;
    psp_settings_save_value(("pad." + guid).c_str(), layout_to_string(l, guid));
    std::fprintf(stderr, "[PAD] layout %s: %s <- %s%s%s\n", guid.c_str(), kActions[action].label, input_id(input), note.empty() ? "" : " (", note.empty() ? "" : (note + ")").c_str());
    return note;
}
std::string bind_chord(const std::string& guid, int action, int a, int b) {
    if (action < 0 || action >= kNumActions || a < 0 || b < 0 || a >= N_INPUTS || b >= N_INPUTS || a == b) return "";
    Layout l = layout(guid);
    std::lock_guard<std::mutex> lk(g_mu);
    const uint32_t m = kActions[action].mask;
    for (Chord& c : l.chord) if (c.mask == m || (c.a == a && c.b == b) || (c.a == b && c.b == a)) c = {};
    Chord* place = nullptr;
    for (Chord& c : l.chord) if (!c.mask) { place = &c; break; }
    if (!place) return "No room for another button pair";
    *place = {uint8_t(a), uint8_t(b), m};
    for (int i = 0; i < N_INPUTS; ++i) if (l.in[i] == m) l.in[i] = 0;   // the pair replaces the action's single button
    g_layouts[guid] = l;
    psp_settings_save_value(("pad." + guid).c_str(), layout_to_string(l, guid));
    std::fprintf(stderr, "[PAD] layout %s: %s <- %s + %s\n", guid.c_str(), kActions[action].label, input_id(a), input_id(b));
    return "";
}
void reset(const std::string& guid) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_layouts.erase(guid);
    psp_settings_save_value(("pad." + guid).c_str(), "");
    std::fprintf(stderr, "[PAD] layout %s reset to the default\n", guid.c_str());
}

std::string input_name(int input, int style, bool deck, int type, const std::string& guid) {
    bool touch = !guid.empty();
    if (touch) { std::lock_guard<std::mutex> lk(g_mu); touch = guid == g_vr_guid; }
    if (touch) switch (input) {
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "Left trigger";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "Right trigger";
    case I_LT: return "Left grip";
    case I_RT: return "Right grip";
    default: break;
    }
    static const char* const xbox[] = {"A", "B", "X", "Y", "View", "Xbox", "Menu", "L3", "R3", "LB", "RB", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Share", "P1", "P2", "P3", "P4", "Touchpad"};
    static const char* const ps[] = {"Cross", "Circle", "Square", "Triangle", "Share", "PS", "Options", "L3", "R3", "L1", "R1", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Mute", "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4", "Touchpad"};
    static const char* const nin[] = {"A", "B", "X", "Y", "-", "Home", "+", "L3", "R3", "L", "R", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Capture", "P1", "P2", "P3", "P4", "Touchpad"};
    static const char* const dk[] = {"A", "B", "X", "Y", "View", "Steam", "Menu", "L3", "R3", "L1", "R1", "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "QAM", "R4", "L4", "R5", "L5", "Touchpad"};
    if (input == I_LT) return style == PSP_PROMPT_PLAYSTATION || deck ? "L2" : style == PSP_PROMPT_NINTENDO ? "ZL" : "LT";
    if (input == I_RT) return style == PSP_PROMPT_PLAYSTATION || deck ? "R2" : style == PSP_PROMPT_NINTENDO ? "ZR" : "RT";
    if (input >= I_X0 && input < N_INPUTS) return "Extra " + std::to_string(input - I_X0 + 1);
    if (input < 0 || input >= SDL_CONTROLLER_BUTTON_MAX) return "?";
    if (style == PSP_PROMPT_PLAYSTATION && !deck) {   // what Share and Options are called on the other PlayStation pads
        if (input == SDL_CONTROLLER_BUTTON_BACK && type == SDL_CONTROLLER_TYPE_PS5) return "Create";
        if (input == SDL_CONTROLLER_BUTTON_BACK && type == SDL_CONTROLLER_TYPE_PS3) return "Select";
        if (input == SDL_CONTROLLER_BUTTON_START && type == SDL_CONTROLLER_TYPE_PS3) return "Start";
    }
    const char* const* t = deck ? dk : style == PSP_PROMPT_PLAYSTATION ? ps : style == PSP_PROMPT_NINTENDO ? nin : xbox;
    return input < 21 ? t[input] : "?";
}
int action_of_mask(uint32_t mask) {
    for (int i = 0; i < kNumActions; ++i) if (kActions[i].mask == mask) return i;
    return -1;
}
std::string mask_name(uint32_t mask) {
    const int a = action_of_mask(mask);
    if (a >= 0) return kActions[a].label;
    static const struct { uint32_t bit; const char* n; } nm[] = {{K_L, "L"}, {K_R, "R"}, {K_R2, "R2"}, {K_UP, "Up"}, {K_DOWN, "Down"}, {K_LEFT, "Left"}, {K_RIGHT, "Right"},
        {K_CROSS, "Cross"}, {K_CIRCLE, "Circle"}, {K_SQUARE, "Square"}, {K_TRI, "Triangle"}, {K_START, "Start"}, {K_SELECT, "Select"},
        {K_LOCK_L, "Lock left"}, {K_LOCK_R, "Lock right"}, {K_LOCK_LNOW, "Lock left"}, {K_LOCK_RNOW, "Lock right"}, {K_LOCK_NEAR, "Lock nearest"}, {K_LOCK_CORE, "Lock core"}, {K_LOCK_LIST, "Enemy list"}};
    std::string r;
    for (auto& e : nm) if (mask & e.bit) { if (!r.empty()) r += " + "; r += e.n; }
    if (mask & CAM) r += r.empty() ? "Camera re-center" : " + Camera";
    return r.empty() ? "Nothing" : r;
}
int input_for(const Layout& l, uint32_t mask) {
    static constexpr int kOrder[] = {SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
                                     SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, I_LT, I_RT, SDL_CONTROLLER_BUTTON_BACK,
                                     SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK};
    for (int i : kOrder) if (l.in[i] == mask) return i;
    for (int i = 0; i < N_INPUTS; ++i) if (l.in[i] == mask) return i;
    return -1;
}
std::string describe(const Layout& l, int action, int style, bool deck, int type, const std::string& guid) {
    std::string s;
    for (int i = 0; i < N_INPUTS; ++i)
        if (l.in[i] == kActions[action].mask) { if (!s.empty()) s += " / "; s += input_name(i, style, deck, type, guid); }
    for (const Chord& c : l.chord)
        if (c.mask == kActions[action].mask) { if (!s.empty()) s += " / "; s += input_name(c.a, style, deck, type, guid) + " + " + input_name(c.b, style, deck, type, guid); }
    return s.empty() ? "Unbound" : s;
}

// ---- keyboard API ----
const std::vector<KeyBind>& keymap() { std::lock_guard<std::mutex> lk(g_mu); load_keys_locked(); return g_keys; }
uint32_t key_mask(SDL_Keycode k) {
    std::lock_guard<std::mutex> lk(g_mu);
    load_keys_locked();
    for (const KeyBind& b : g_keys) if (b.key == k) return b.mask;
    return 0;
}
SDL_Keycode first_key(uint32_t mask) {
    std::lock_guard<std::mutex> lk(g_mu);
    load_keys_locked();
    for (const KeyBind& b : g_keys) if (b.mask == mask) return b.key;
    return SDLK_UNKNOWN;
}
std::string key_names(int action) {
    std::lock_guard<std::mutex> lk(g_mu);
    load_keys_locked();
    std::string s;
    for (const KeyBind& b : g_keys) if (b.mask == kActions[action].mask) { if (!s.empty()) s += ", "; s += SDL_GetKeyName(b.key); }
    return s.empty() ? "Unbound" : s;
}
std::string key_label(SDL_Keycode k) {
    static const struct { SDL_Keycode key; const char* word; } kWords[] = {
        {SDLK_SPACE, "SPACE"}, {SDLK_LSHIFT, "SHIFT"}, {SDLK_RSHIFT, "SHIFT"}, {SDLK_LCTRL, "CTRL"}, {SDLK_RCTRL, "CTRL"}, {SDLK_LALT, "ALT"},
        {SDLK_RALT, "ALT"}, {SDLK_LGUI, "WIN"}, {SDLK_RGUI, "WIN"}, {SDLK_RETURN, "ENTER"}, {SDLK_KP_ENTER, "ENTER"}, {SDLK_ESCAPE, "ESC"},
        {SDLK_BACKSPACE, "BKSP"}, {SDLK_TAB, "TAB"}, {SDLK_CAPSLOCK, "CAPS"}, {SDLK_INSERT, "INS"}, {SDLK_DELETE, "DEL"}, {SDLK_PAGEUP, "PGUP"},
        {SDLK_PAGEDOWN, "PGDN"}, {SDLK_PRINTSCREEN, "PRTSC"}, {SDLK_SCROLLLOCK, "SCRLK"}, {SDLK_NUMLOCKCLEAR, "NUM"}, {SDLK_APPLICATION, "MENU"},
        {SDLK_KP_DIVIDE, "KP/"}, {SDLK_KP_MULTIPLY, "KP*"}, {SDLK_KP_MINUS, "KP-"}, {SDLK_KP_PLUS, "KP+"}, {SDLK_KP_PERIOD, "KP."},
        {SDL_SCANCODE_TO_KEYCODE(SDL_SCANCODE_NONUSBACKSLASH), "\\"}};
    for (const auto& w : kWords) if (w.key == k) return w.word;
    std::string s = SDL_GetKeyName(k);
    if (k >= 0x370 && !(k & SDLK_SCANCODE_MASK)) {   // Greek, Cyrillic ...: the sign a US keyboard has on that key, such keyboards show it too
        const char* us = SDL_GetScancodeName(SDL_GetScancodeFromKey(k));
        if (us[0]) s = us;
    }
    if (s.rfind("Keypad ", 0) == 0) s = "KP" + s.substr(7);
    for (size_t i = 0; i < s.size(); ++i) {   // capitals, the accented letters of Western Europe too
        unsigned char& c = reinterpret_cast<unsigned char&>(s[i]);
        if (c >= 'a' && c <= 'z') c -= 32;
        else if (i && static_cast<unsigned char>(s[i - 1]) == 0xC3 && c >= 0xA0 && c <= 0xBE && c != 0xB7) c -= 32;
    }
    return s.empty() ? "?" : s;
}
SDL_Keycode latin_key(const SDL_Keysym& k) {
    if (k.sym > 0x7F && !(k.sym & SDLK_SCANCODE_MASK) && k.scancode >= SDL_SCANCODE_A && k.scancode <= SDL_SCANCODE_Z) return SDLK_a + (k.scancode - SDL_SCANCODE_A);
    return k.sym;
}
SDL_Keycode game_key(const SDL_Keysym& k) {
    if (key_mask(k.sym)) return k.sym;
    if (k.scancode >= SDL_SCANCODE_1 && k.scancode <= SDL_SCANCODE_9) return SDLK_1 + (k.scancode - SDL_SCANCODE_1);
    if (k.scancode == SDL_SCANCODE_0) return SDLK_0;
    return latin_key(k);
}

void prompt_buttons(PspPrompts& p, const Layout& l, bool deck, bool labels, int type) {
    static constexpr uint32_t kMask[PSP_BTN_COUNT] = {K_CROSS, K_CIRCLE, K_SQUARE, K_TRI, K_L, K_R, K_START, K_SELECT};   // the order of PspPromptButton
    static const PspPromptLabel kPsp[PSP_BTN_COUNT] = {{PSP_POS_SOUTH, "Cross"}, {PSP_POS_EAST, "Circle"}, {PSP_POS_WEST, "Square"}, {PSP_POS_NORTH, "Triangle"},
                                                       {PSP_POS_NAMED, "L"}, {PSP_POS_NAMED, "R"}, {PSP_POS_START, "START"}, {PSP_POS_SELECT, "SELECT"}};
    static const char* const kFace[3][4] = {{"A", "B", "X", "Y"}, {"Cross", "Circle", "Square", "Triangle"}, {"B", "A", "Y", "X"}};   // Xbox, PlayStation, Nintendo by place
    for (int i = 0; i < PSP_BTN_COUNT; ++i) {
        PspPromptLabel& b = p.button[i];
        if (p.style == PSP_PROMPT_PSP) { b = kPsp[i]; continue; }
        b = PspPromptLabel{PSP_POS_NONE, {}};
        std::string name;
        if (p.style == PSP_PROMPT_KEYBOARD) {
            const SDL_Keycode k = first_key(kMask[i]);
            if (k == SDLK_UNKNOWN) continue;
            b.pos = k == SDLK_UP ? PSP_POS_UP : k == SDLK_RIGHT ? PSP_POS_RIGHT : k == SDLK_DOWN ? PSP_POS_DOWN : k == SDLK_LEFT ? PSP_POS_LEFT : PSP_POS_NAMED;
            name = key_label(k);
        } else {
            const int in = input_for(l, kMask[i]);
            if (in < 0) continue;
            switch (in) {
            case SDL_CONTROLLER_BUTTON_A: b.pos = labels ? PSP_POS_EAST : PSP_POS_SOUTH; break;
            case SDL_CONTROLLER_BUTTON_B: b.pos = labels ? PSP_POS_SOUTH : PSP_POS_EAST; break;
            case SDL_CONTROLLER_BUTTON_X: b.pos = labels ? PSP_POS_NORTH : PSP_POS_WEST; break;
            case SDL_CONTROLLER_BUTTON_Y: b.pos = labels ? PSP_POS_WEST : PSP_POS_NORTH; break;
            case SDL_CONTROLLER_BUTTON_START: b.pos = PSP_POS_START; break;
            case SDL_CONTROLLER_BUTTON_BACK: b.pos = PSP_POS_SELECT; break;
            case SDL_CONTROLLER_BUTTON_DPAD_UP: b.pos = PSP_POS_UP; break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: b.pos = PSP_POS_RIGHT; break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: b.pos = PSP_POS_DOWN; break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT: b.pos = PSP_POS_LEFT; break;
            default: b.pos = PSP_POS_NAMED; break;
            }
            if (b.pos <= PSP_POS_NORTH) name = kFace[p.style - PSP_PROMPT_XBOX][b.pos];
            else {
                name = input_name(in, p.style, deck, type);
                if (name.rfind("Paddle ", 0) == 0) name = "P" + name.substr(7);
                if (name.rfind("D-pad ", 0) != 0) for (char& c : name) if (c >= 'a' && c <= 'z') c -= 32;
            }
        }
        std::snprintf(b.name, sizeof b.name, "%s", name.c_str());
    }
}

std::string bind_key(int action, SDL_Keycode key) {
    if (action < 0 || action >= kNumActions || key_reserved(key)) return "";
    std::lock_guard<std::mutex> lk(g_mu);
    load_keys_locked();
    const uint32_t m = kActions[action].mask;
    SDL_Keycode old = SDLK_UNKNOWN;
    for (const KeyBind& b : g_keys) if (b.mask == m) { old = b.key; break; }
    uint32_t displaced = 0;
    for (const KeyBind& b : g_keys) if (b.key == key) displaced = b.mask;
    std::vector<KeyBind> v;
    for (const KeyBind& b : g_keys) if (b.mask != m && b.key != key) v.push_back(b);
    v.push_back({key, m});
    std::string note;
    if (displaced && displaced != m) {
        if (old != SDLK_UNKNOWN) v.push_back({old, displaced});   // swap: the other action takes this action's old key
        else {
            bool still = false;
            for (const KeyBind& b : v) still |= b.mask == displaced;
            if (!still) { const int a = action_of_mask(displaced); if (a >= 0) note = std::string(kActions[a].label) + " is now unbound"; }
        }
    }
    g_keys = v;
    save_keys_locked();
    std::fprintf(stderr, "[KEYS] %s <- %s%s%s\n", kActions[action].label, SDL_GetKeyName(key), note.empty() ? "" : " (", note.empty() ? "" : (note + ")").c_str());
    return note;
}
void reset_keys() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_keys = default_keys();
    g_keys_loaded = true;
    psp_settings_save_value("keymap", "");
    std::fprintf(stderr, "[KEYS] keyboard layout reset to the default\n");
}
bool keys_are_default() {
    std::lock_guard<std::mutex> lk(g_mu);
    load_keys_locked();
    const std::vector<KeyBind> d = default_keys();
    if (d.size() != g_keys.size()) return false;
    for (size_t i = 0; i < d.size(); ++i) if (d[i].key != g_keys[i].key || d[i].mask != g_keys[i].mask) return false;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Identification, database, Steam Input
// ---------------------------------------------------------------------------------------------------------------------------------
namespace {
constexpr int VALVE_VID = 0x28de, STEAM_VIRTUAL_PID = 0x11ff;
bool env_on(const char* n) { const char* v = std::getenv(n); return v && v[0] && v[0] != '0'; }
std::string hint(const char* n) { const char* v = SDL_GetHint(n); return v ? v : ""; }
bool in_vidpid_list(const std::string& list, int vid, int pid) {   // "0x045e/0x028e,0x28de/0x11ff" (also "0x045e/0x028e" with spaces)
    size_t p = 0;
    while (p < list.size()) {
        size_t e = list.find(',', p);
        if (e == std::string::npos) e = list.size();
        unsigned v = 0, d = 0;
        if (std::sscanf(list.substr(p, e - p).c_str(), " 0x%x/0x%x", &v, &d) == 2 && int(v) == vid && int(d) == pid) return true;
        p = e + 1;
    }
    return false;
}
void guid_ids(const SDL_JoystickGUID& g, int* vid, int* pid, int* ver) {
    Uint16 v = 0, p = 0, r = 0;
#if SDL_VERSION_ATLEAST(2, 26, 0)
    SDL_GetJoystickGUIDInfo(g, &v, &p, &r, nullptr);
#else
    (void)g;
#endif
    *vid = v; *pid = p; *ver = r;
}
const char* type_name(SDL_GameControllerType t) {
    switch (t) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "XBOX360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "XBOXONE";
    case SDL_CONTROLLER_TYPE_PS3: return "PS3";
    case SDL_CONTROLLER_TYPE_PS4: return "PS4";
    case SDL_CONTROLLER_TYPE_PS5: return "PS5";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "SWITCH_PRO";
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: return "SWITCH_JOYCON_LEFT";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: return "SWITCH_JOYCON_RIGHT";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return "SWITCH_JOYCON_PAIR";
#endif
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "VIRTUAL";
    case SDL_CONTROLLER_TYPE_AMAZON_LUNA: return "LUNA";
    case SDL_CONTROLLER_TYPE_GOOGLE_STADIA: return "STADIA";
    case SDL_CONTROLLER_TYPE_NVIDIA_SHIELD: return "SHIELD";
    default: return "UNKNOWN";
    }
}
}  // namespace

bool launched_by_steam() {
    return std::getenv("SteamGameId") || std::getenv("SteamAppId") || std::getenv("STEAM_COMPAT_APP_ID") || std::getenv("SteamVirtualGamepadInfo") ||
           (std::getenv("SteamDeck") && std::getenv("SteamDeck")[0] == '1');
}
bool is_steam_virtual_guid(const std::string& guid) {
    const SDL_JoystickGUID g = SDL_JoystickGetGUIDFromString(guid.c_str());
    int v, p, r;
    guid_ids(g, &v, &p, &r);
    return v == VALVE_VID && p == STEAM_VIRTUAL_PID;
}

void init_hints() {
    // Steam hands a game its controllers as "virtual gamepads" (VID 28de PID 11ff), which SDL hides unless
    // SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD is set. Set it too when our environment says Steam started us
    // (wrappers can lose Steam's variables); an existing value wins.
    if (launched_by_steam() && !env_on("PSPRECOMP_STEAM_NO_VIRTUAL")) SDL_SetHint("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD", "1");
}

void load_database() {
    // The built-in database first (SDL_GameControllerDB, zlib licence); lines for GUIDs the user's own SDL_GAMECONTROLLERCONFIG / _FILE define are
    // left out so the user's mapping keeps winning; PSPRECOMP_GAMECONTROLLERDB is loaded after this by the event loop.
    std::string user_cfg;
    if (const char* c = std::getenv("SDL_GAMECONTROLLERCONFIG")) user_cfg += c, user_cfg += '\n';
    if (const char* f = std::getenv("SDL_GAMECONTROLLERCONFIG_FILE")) {
        if (FILE* fp = std::fopen(f, "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, fp)) > 0) user_cfg.append(b, n); std::fclose(fp); }
    }
    std::string text;
    size_t total = 0;
    for (const char* c : k_controllerdb_chunks) total += std::strlen(c);
    text.reserve(total);
    for (const char* c : k_controllerdb_chunks) text += c;
    int skipped = 0;
    if (!user_cfg.empty()) {
        std::string kept;
        kept.reserve(text.size());
        size_t p = 0;
        while (p < text.size()) {
            size_t e = text.find('\n', p);
            if (e == std::string::npos) e = text.size();
            const std::string guid = text.substr(p, std::min<size_t>(32, e - p));
            if (guid.size() == 32 && user_cfg.find(guid) != std::string::npos) ++skipped;
            else kept.append(text, p, e - p + 1);
            p = e + 1;
        }
        text.swap(kept);
    }
    SDL_RWops* rw = SDL_RWFromConstMem(text.data(), int(text.size()));
    const int n = rw ? SDL_GameControllerAddMappingsFromRW(rw, 1) : -1;
    if (n < 0) std::fprintf(stderr, "[PAD] built-in controller database: %s\n", SDL_GetError());
    else std::fprintf(stderr, "[PAD] built-in controller database (SDL_GameControllerDB): %d mappings for this platform loaded%s\n", n, skipped ? " (user-defined GUIDs kept)" : "");
    std::fprintf(stderr, "[PAD] SDL %d.%d.%d; Steam launch: %s; hints: IGNORE_DEVICES='%s' IGNORE_DEVICES_EXCEPT='%s' ALLOW_STEAM_VIRTUAL_GAMEPAD=%s USE_BUTTON_LABELS=%s SteamVirtualGamepadInfo=%s\n",
                 SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL, launched_by_steam() ? "yes" : "no", hint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES).c_str(),
                 hint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT).c_str(), hint("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD").c_str(),
                 hint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS).c_str(), std::getenv("SteamVirtualGamepadInfo") ? std::getenv("SteamVirtualGamepadInfo") : "(unset)");
}

namespace {
std::mutex g_gen_mu;
std::vector<std::string> g_generic_guids;   // GUIDs for which adopt_unmapped_joystick made the mapping
bool is_generic_guid(const std::string& g) { std::lock_guard<std::mutex> lk(g_gen_mu); return std::find(g_generic_guids.begin(), g_generic_guids.end(), g) != g_generic_guids.end(); }
}  // namespace

// Some adapters report L1 / R1 and L2 / R2 the other way round from the database's entry for them (the same USB id is sold with both orders). Swapped in the
// mapping itself, so names, prompts and menus are right too. Kept per controller (settings.ini padlr.<guid>).
static std::vector<std::string> g_lr_done;   // GUIDs whose mapping is swapped now
bool lr_swapped(const std::string& guid) { return saved("padlr." + guid) == "1"; }
static void lr_apply(const std::string& guid, bool on) {
    const auto it = std::find(g_lr_done.begin(), g_lr_done.end(), guid);
    if (guid.size() != 32 || on == (it != g_lr_done.end())) return;
    char* const m = SDL_GameControllerMappingForGUID(SDL_JoystickGetGUIDFromString(guid.c_str()));
    if (!m) return;
    std::string s = m; SDL_free(m);
    const size_t c1 = s.find(','), c2 = c1 == std::string::npos ? c1 : s.find(',', c1 + 1);
    if (c2 == std::string::npos) return;
    std::string out = guid + s.substr(c1, c2 - c1);
    for (size_t p = c2 + 1; p < s.size();) {
        size_t e = s.find(',', p); if (e == std::string::npos) e = s.size();
        std::string item = s.substr(p, e - p); const size_t k = item.find(':');
        const std::string n = item.substr(0, k); const char* to = n == "leftshoulder" ? "lefttrigger" : n == "lefttrigger" ? "leftshoulder" : n == "rightshoulder" ? "righttrigger" : n == "righttrigger" ? "rightshoulder" : nullptr;
        if (to && k != std::string::npos) item = to + item.substr(k);
        if (!item.empty()) out += "," + item;
        p = e + 1;
    }
    if (SDL_GameControllerAddMapping((out + ",").c_str()) < 0) { std::fprintf(stderr, "[PAD] %s: the swapped mapping was refused: %s\n", guid.c_str(), SDL_GetError()); return; }
    if (on) g_lr_done.push_back(guid); else g_lr_done.erase(it);
    std::fprintf(stderr, "[PAD] %s: L1 / R1 and L2 / R2 %s\n", guid.c_str(), on ? "swapped" : "as the database has them");
}
void set_lr_swapped(const std::string& guid, bool on) { psp_settings_save_value(("padlr." + guid).c_str(), on ? "1" : ""); lr_apply(guid, on); }
void lr_connected(int idx) { char g[40] = ""; SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(idx), g, sizeof g); if (lr_swapped(g)) lr_apply(g, true); }

PadInfo describe_pad(SDL_GameController* gc, int idx) {
    PadInfo p;
    SDL_Joystick* js = SDL_GameControllerGetJoystick(gc);
    const char* n = SDL_GameControllerName(gc);
    p.name = n ? n : "Controller";
    char g[40] = "";
    const SDL_JoystickGUID guid = SDL_JoystickGetGUID(js);
    SDL_JoystickGetGUIDString(guid, g, sizeof g);
    p.guid = g;
    guid_ids(guid, &p.guid_vid, &p.guid_pid, &p.version);
    p.vid = idx >= 0 ? SDL_JoystickGetDeviceVendor(idx) : SDL_JoystickGetVendor(js);
    p.pid = idx >= 0 ? SDL_JoystickGetDeviceProduct(idx) : SDL_JoystickGetProduct(js);
    p.type = type_name(SDL_GameControllerGetType(gc));
    p.steam_virtual = p.guid_vid == VALVE_VID && p.guid_pid == STEAM_VIRTUAL_PID;
    if (char* m = SDL_GameControllerMapping(gc)) { p.mapping = m; p.has_mapping = true; SDL_free(m); }
    p.generic = is_generic_guid(p.guid);
    p.buttons = SDL_JoystickNumButtons(js); p.axes = SDL_JoystickNumAxes(js); p.hats = SDL_JoystickNumHats(js);
    if (p.steam_virtual && (p.vid != p.guid_vid || p.pid != p.guid_pid)) p.notes = "Steam Input virtual pad; the real pad behind it is " + p.name + " (" + p.type + ")";
    else if (p.steam_virtual) p.notes = "Steam Input virtual pad (no SteamVirtualGamepadInfo: the real pad type behind it is not known)";
    return p;
}
std::string log_line(const PadInfo& p) {
    char b[1536];
    std::snprintf(b, sizeof b,
        "[PAD] connected: \"%s\" guid=%s vid:pid=%04x:%04x (os %04x:%04x) version=%04x sdl_type=%s steam_virtual=%s buttons=%d axes=%d hats=%d mapping=%s%s%s",
        p.name.c_str(), p.guid.c_str(), p.vid, p.pid, p.guid_vid, p.guid_pid, p.version, p.type.c_str(), p.steam_virtual ? "yes" : "no", p.buttons, p.axes, p.hats,
        p.has_mapping ? (p.generic ? "generic-fallback " : "") : "no mapping", p.has_mapping ? p.mapping.c_str() : "", p.notes.empty() ? "" : (" | " + p.notes).c_str());
    return b;
}

bool sdl_would_ignore(int idx) {
    const char* nm = SDL_JoystickNameForIndex(idx);
    const std::string name = nm ? nm : "";
    auto ends = [&](const char* s) { const size_t n = std::strlen(s); return name.size() >= n && name.compare(name.size() - n, n, s) == 0; };
    if (ends(" Motion Sensors") || ends(" Accelerometer") || ends(" IR") || ends(" Motion Plus") || ends(" Nunchuk") || name == "uinput-fpc") return true;
    int vid, pid, ver;
    guid_ids(SDL_JoystickGetDeviceGUID(idx), &vid, &pid, &ver);
    if (vid == VALVE_VID && pid == STEAM_VIRTUAL_PID && hint("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD").empty()) return true;
    if (vid == VALVE_VID && pid == STEAM_VIRTUAL_PID && hint("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD") == "0") return true;
    const std::string except = hint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT);
    if (!except.empty()) return !in_vidpid_list(except, vid, pid);
    return in_vidpid_list(hint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES), vid, pid);
}

bool adopt_unmapped_joystick(int idx, std::string* log) {
    if (env_on("PSPRECOMP_NO_GENERIC_PAD") || SDL_IsGameController(idx)) return false;
    const char* nm = SDL_JoystickNameForIndex(idx);
    const std::string name = nm ? nm : "Joystick";
    char g[40] = "";
    const SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(idx);
    SDL_JoystickGetGUIDString(guid, g, sizeof g);
    int vid, pid, ver;
    guid_ids(guid, &vid, &pid, &ver);
    if (sdl_would_ignore(idx)) {
        if (log) *log = "[PAD] joystick \"" + name + "\" guid=" + g + " ignored by SDL's own rules (Steam virtual gamepad without the allow hint, SDL_GAMECONTROLLER_IGNORE_DEVICES, motion sensor ...)";
        return false;
    }
    static const char* const not_pads[] = {"keyboard", "mouse", "touchpad", "touch pad", "trackpad", "motion", "accelerometer", "gyro", "fingerprint", "consumer control", "system control", "power button"};
    std::string lower = name;
    for (char& c : lower) c = char(std::tolower((unsigned char)c));
    for (const char* w : not_pads)
        if (lower.find(w) != std::string::npos) {
            if (log) *log = "[PAD] joystick \"" + name + "\" guid=" + g + " has no controller mapping and looks like something else than a pad: not used";
            return false;
        }
    SDL_Joystick* js = SDL_JoystickOpen(idx);
    if (!js) return false;
    const int nb = SDL_JoystickNumButtons(js), na = SDL_JoystickNumAxes(js), nh = SDL_JoystickNumHats(js);
    SDL_JoystickClose(js);
    if (nb < 4 || (na < 2 && nh < 1)) {
        if (log) *log = "[PAD] joystick \"" + name + "\" guid=" + g + " has no controller mapping and too few inputs (" + std::to_string(nb) + " buttons, " + std::to_string(na) + " axes, " + std::to_string(nh) + " hats): not used";
        return false;
    }
    // Best guess: the layout most pads that SDL has no entry for share (Linux evdev / DirectInput Xbox-like): a b x y =
    // buttons 0-3, shoulders 4-5, back start 6-7, guide (when there are 11+ buttons) then the stick clicks, the D-pad
    // on the first hat, left stick = axes 0-1; with 6 axes the triggers are axes 2 and 5 and the right stick axes 3-4,
    // else the right stick is axes 2-3.
    std::string m = std::string(g) + "," + name + " (generic),a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7";
    int next = 8;
    if (nb >= 11) m += ",guide:b8,leftstick:b9,rightstick:b10", next = 11;
    else if (nb >= 10) m += ",leftstick:b8,rightstick:b9", next = 10;
    static const char* const spare[] = {"misc1", "paddle1", "paddle2", "paddle3", "paddle4", "touchpad"};
    for (int i = 0; i < 6 && next < nb; ++i, ++next) m += std::string(",") + spare[i] + ":b" + std::to_string(next);
    if (nh >= 1) m += ",dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8";
    if (na >= 2) m += ",leftx:a0,lefty:a1";
    if (na >= 6) m += ",lefttrigger:a2,rightx:a3,righty:a4,righttrigger:a5";
    else if (na >= 4) m += ",rightx:a2,righty:a3";
    m += std::string(",platform:") + SDL_GetPlatform();
    const int r = SDL_GameControllerAddMapping(m.c_str());
    if (r < 0) {
        if (log) *log = std::string("[PAD] joystick \"") + name + "\": could not add a generic mapping: " + SDL_GetError();
        return false;
    }
    { std::lock_guard<std::mutex> lk(g_gen_mu); g_generic_guids.push_back(g); }
    if (log) *log = "[PAD] joystick \"" + name + "\" guid=" + g + " vid:pid=" + [&] { char b[16]; std::snprintf(b, sizeof b, "%04x:%04x", vid, pid); return std::string(b); }() +
                    " (" + std::to_string(nb) + " buttons, " + std::to_string(na) + " axes, " + std::to_string(nh) + " hats) had no controller mapping: using a generic Xbox-like layout; fix it in Settings > Controls > Controller Layout. Mapping: " + m;
    return true;
}

std::vector<int> duplicate_ids(const std::vector<OpenPad>& open) {
    std::vector<int> dup;
    const char* pol = ENV_HOT("PSPRECOMP_STEAM_REAL_PADS");   // keep | hide | (auto)
    if (pol && !std::strcmp(pol, "keep")) return dup;
    std::vector<const OpenPad*> virt;
    for (const OpenPad& p : open) if (p.steam_virtual) virt.push_back(&p);
    if (virt.empty()) return dup;
    std::vector<bool> used(virt.size(), false);
    const bool hide_all = pol && !std::strcmp(pol, "hide");
    std::vector<const OpenPad*> others;
    for (const OpenPad& p : open) {
        if (p.steam_virtual) continue;
        if (p.vid == VALVE_VID || hide_all) {
            dup.push_back(p.id);
            for (size_t i = 0; i < virt.size(); ++i) if (!used[i]) { used[i] = true; break; }   // it is the source of one virtual pad
            continue;
        }   // a Steam Deck / Steam Controller / Steam's own device is always behind its virtual pad
        others.push_back(&p);
    }
    for (const OpenPad* p : others) {   // a real pad with the identity a virtual pad reports (SteamVirtualGamepadInfo): the one Steam forwards
        for (size_t i = 0; i < virt.size(); ++i)
            if (!used[i] && virt[i]->vid == p->vid && virt[i]->pid == p->pid && !(p->vid == VALVE_VID && p->pid == STEAM_VIRTUAL_PID)) { used[i] = true; dup.push_back(p->id); goto next; }
        for (size_t i = 0; i < virt.size(); ++i)   // no identity match (Steam did not say what is behind its virtual pad): one real pad per unused virtual pad is its source
            if (!used[i]) { used[i] = true; dup.push_back(p->id); goto next; }
    next:;
    }
    return dup;
}

}  // namespace padmap

// Button prompts: the input or key a prompt names (psp_padmap.cpp), the hints of the dialogs (psp_sd_buttons.h) and the symbols the game stores as
// halves (psp_tex_halves.h).
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "hle/psp_sd_buttons.h"
#include "psp_padmap.h"
#include "psp_runtime.h"
#include "psp_tex_halves.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static std::map<std::string, std::string> g_settings;
std::string psp_settings_saved_value(const char* key) { const auto it = g_settings.find(key); return it == g_settings.end() ? "" : it->second; }
void psp_settings_save_value(const char* key, const std::string& value) { g_settings[key] = value; }

using namespace padmap;

static PspPrompts prompts(int style, const Layout& l, bool deck = false, bool labels = false, int type = SDL_CONTROLLER_TYPE_PS4) {
    PspPrompts p{};
    p.style = style;
    prompt_buttons(p, l, deck, labels, type);
    return p;
}
// All eight as "name@place", in the order of PspPromptButton.
static std::string shown(const PspPrompts& p) {
    std::string s;
    for (const PspPromptLabel& b : p.button) s += (s.empty() ? "" : " ") + std::string(b.name) + "@" + std::to_string(int(b.pos));
    return s;
}
static void expect(const PspPrompts& p, const char* want, int line) {
    const std::string got = shown(p);
    if (got != want) { std::printf("FAIL %s:%d:\n  shown %s\n  want  %s\n", __FILE__, line, got.c_str(), want); failures++; }
}
#define SHOWS(p, want) expect(p, want, __LINE__)

static void test_inputs() {
    Layout l = default_layout();
    CHECK(input_for(l, K_CROSS) == SDL_CONTROLLER_BUTTON_A && input_for(l, K_TRI) == SDL_CONTROLLER_BUTTON_Y);
    CHECK(input_for(l, K_L) == SDL_CONTROLLER_BUTTON_LEFTSHOULDER);   // the trigger presses it too: the shoulder is named
    CHECK(input_for(l, CAM) == SDL_CONTROLLER_BUTTON_RIGHTSTICK);
    CHECK(input_for(l, K_R | K_CROSS) == -1);
    Layout n{};
    CHECK(input_for(n, K_CROSS) == -1);
    n.in[SDL_CONTROLLER_BUTTON_PADDLE2] = K_CROSS; CHECK(input_for(n, K_CROSS) == SDL_CONTROLLER_BUTTON_PADDLE2);
    n.in[SDL_CONTROLLER_BUTTON_LEFTSTICK] = K_CROSS; CHECK(input_for(n, K_CROSS) == SDL_CONTROLLER_BUTTON_LEFTSTICK);
    n.in[SDL_CONTROLLER_BUTTON_START] = K_CROSS; CHECK(input_for(n, K_CROSS) == SDL_CONTROLLER_BUTTON_START);
    n.in[I_RT] = K_CROSS; CHECK(input_for(n, K_CROSS) == I_RT);
    n.in[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = K_CROSS; CHECK(input_for(n, K_CROSS) == SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    n.in[SDL_CONTROLLER_BUTTON_X] = K_CROSS; CHECK(input_for(n, K_CROSS) == SDL_CONTROLLER_BUTTON_X);
    n.in[SDL_CONTROLLER_BUTTON_A] = K_R | K_CROSS; CHECK(input_for(n, K_CROSS) == SDL_CONTROLLER_BUTTON_X);   // a chord is not Cross
}

static void test_pads() {
    const Layout l = default_layout();
    SHOWS(prompts(PSP_PROMPT_PSP, l), "Cross@0 Circle@1 Square@2 Triangle@3 L@10 R@10 START@4 SELECT@5");
    SHOWS(prompts(PSP_PROMPT_XBOX, l), "A@0 B@1 X@2 Y@3 LB@10 RB@10 MENU@4 VIEW@5");
    SHOWS(prompts(PSP_PROMPT_XBOX, l, true), "A@0 B@1 X@2 Y@3 L1@10 R1@10 MENU@4 VIEW@5");
    SHOWS(prompts(PSP_PROMPT_PLAYSTATION, l), "Cross@0 Circle@1 Square@2 Triangle@3 L1@10 R1@10 OPTIONS@4 SHARE@5");
    SHOWS(prompts(PSP_PROMPT_PLAYSTATION, l, false, false, SDL_CONTROLLER_TYPE_PS5), "Cross@0 Circle@1 Square@2 Triangle@3 L1@10 R1@10 OPTIONS@4 CREATE@5");
    SHOWS(prompts(PSP_PROMPT_PLAYSTATION, l, false, false, SDL_CONTROLLER_TYPE_PS3), "Cross@0 Circle@1 Square@2 Triangle@3 L1@10 R1@10 START@4 SELECT@5");
    // the Controller Layout screen calls them the same
    const auto name = [&](uint32_t mask, int type) { return describe(l, action_of_mask(mask), PSP_PROMPT_PLAYSTATION, false, type); };
    CHECK(name(K_SELECT, SDL_CONTROLLER_TYPE_PS4) == "Share" && name(K_START, SDL_CONTROLLER_TYPE_PS4) == "Options");
    CHECK(name(K_SELECT, SDL_CONTROLLER_TYPE_PS5) == "Create" && name(K_START, SDL_CONTROLLER_TYPE_PS5) == "Options");
    CHECK(name(K_SELECT, SDL_CONTROLLER_TYPE_PS3) == "Select" && name(K_START, SDL_CONTROLLER_TYPE_PS3) == "Start");
    SHOWS(prompts(PSP_PROMPT_NINTENDO, l), "B@0 A@1 Y@2 X@3 L@10 R@10 +@4 -@5");
    SHOWS(prompts(PSP_PROMPT_NINTENDO, l, false, true), "A@1 B@0 X@3 Y@2 L@10 R@10 +@4 -@5");   // SDL's A is the right button there

    set_defaults(true, true, K_L, K_R);   // A and B swapped, L and R on the triggers
    SHOWS(prompts(PSP_PROMPT_XBOX, default_layout()), "B@1 A@0 X@2 Y@3 LT@10 RT@10 MENU@4 VIEW@5");
    SHOWS(prompts(PSP_PROMPT_PLAYSTATION, default_layout()), "Circle@1 Cross@0 Square@2 Triangle@3 L2@10 R2@10 OPTIONS@4 SHARE@5");
    SHOWS(prompts(PSP_PROMPT_NINTENDO, default_layout()), "A@1 B@0 Y@2 X@3 ZL@10 ZR@10 +@4 -@5");
    set_defaults(false, false, K_L, K_R);

    // Remapped on the Controller Layout screen: Cross on the right shoulder (R goes to A), Circle on the D-pad, Square on a stick click, L on Start.
    const std::string id = "03000000000000000000000000000000";
    padmap::bind(id, action_of_mask(K_CROSS), SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    padmap::bind(id, action_of_mask(K_CIRCLE), SDL_CONTROLLER_BUTTON_DPAD_UP);
    padmap::bind(id, action_of_mask(K_SQUARE), SDL_CONTROLLER_BUTTON_LEFTSTICK);
    SHOWS(prompts(PSP_PROMPT_XBOX, layout(id)), "RB@10 D-pad Up@6 L3@10 Y@3 LB@10 A@0 MENU@4 VIEW@5");
    CHECK(!g_settings["pad." + id].empty());
    reset(id);
    SHOWS(prompts(PSP_PROMPT_XBOX, layout(id)), "A@0 B@1 X@2 Y@3 LB@10 RB@10 MENU@4 VIEW@5");

    Layout n{};   // nothing presses them
    for (int s : {PSP_PROMPT_XBOX, PSP_PROMPT_PLAYSTATION, PSP_PROMPT_NINTENDO}) SHOWS(prompts(s, n), "@-1 @-1 @-1 @-1 @-1 @-1 @-1 @-1");
    // Every input has a name of its own on every kind of pad.
    for (int s : {PSP_PROMPT_XBOX, PSP_PROMPT_PLAYSTATION, PSP_PROMPT_NINTENDO})
        for (int in = 0; in < N_INPUTS; ++in) {
            Layout one{};
            one.in[in] = K_CROSS;
            const PspPromptLabel b = prompts(s, one).button[PSP_BTN_CROSS];
            CHECK(b.pos >= 0 && b.name[0] && !std::strchr(b.name, '?') && std::strlen(b.name) + 1 < sizeof b.name);
        }
}

static void test_keys() {
    SHOWS(prompts(PSP_PROMPT_KEYBOARD, Layout{}), "X@10 Z@10 A@10 S@10 Q@10 W@10 SPACE@10 TAB@10");
    bind_key(action_of_mask(K_CROSS), SDLK_UP);
    bind_key(action_of_mask(K_L), SDLK_KP_5);
    bind_key(action_of_mask(K_R), SDLK_LSHIFT);
    bind_key(action_of_mask(K_SELECT), SDLK_BACKSPACE);
    SHOWS(prompts(PSP_PROMPT_KEYBOARD, Layout{}), "UP@6 Z@10 A@10 S@10 KP5@10 SHIFT@10 SPACE@10 BKSP@10");
    reset_keys();

    CHECK(key_label(SDLK_PAGEUP) == "PGUP" && key_label(SDLK_KP_ENTER) == "ENTER" && key_label(SDLK_F12) == "F12" && key_label(SDLK_PERIOD) == ".");
    CHECK(key_label(0xE9) == "\xC3\x89" && key_label(0xFC) == "\xC3\x9C" && key_label(0xDF) == "\xC3\x9F" && key_label(0xF7) == "\xC3\xB7");   // é ü ß ÷
    CHECK(key_label(0x436) == "\xD0\xB6");   // (no key of this keyboard types it: the character itself)
    int named = 0;
    for (int sc = 1; sc < SDL_NUM_SCANCODES; ++sc) {
        const SDL_Keycode k = SDL_GetKeyFromScancode(SDL_Scancode(sc));
        if (k == SDLK_UNKNOWN || !SDL_GetKeyName(k)[0]) continue;
        const std::string s = key_label(k);
        bool capital = true;
        for (char c : s) capital = capital && !(c >= 'a' && c <= 'z');
        CHECK(capital && s.size() + 1 < sizeof(PspPromptLabel::name) && s.find('?') == std::string::npos);
        named++;
    }
    CHECK(named > 100);

    const auto key = [](SDL_Keycode sym, SDL_Scancode sc) { SDL_Keysym k{}; k.sym = sym; k.scancode = sc; return game_key(k); };
    CHECK(key(SDLK_1, SDL_SCANCODE_1) == SDLK_1);
    CHECK(key(SDLK_AMPERSAND, SDL_SCANCODE_1) == SDLK_1 && key_mask(key(SDLK_AMPERSAND, SDL_SCANCODE_1)) == (K_L | K_CIRCLE));   // AZERTY
    CHECK(key(0xE9, SDL_SCANCODE_2) == SDLK_2 && key(0xE0, SDL_SCANCODE_0) == SDLK_0);
    CHECK(key(SDLK_a, SDL_SCANCODE_Q) == SDLK_a && key(SDLK_y, SDL_SCANCODE_Z) == SDLK_y);   // by its letter, also where another keyboard has it
    CHECK(key(0x444, SDL_SCANCODE_A) == SDLK_a && key_mask(key(0x444, SDL_SCANCODE_A)) == K_SQUARE);   // Russian
    CHECK(key(0xFC, SDL_SCANCODE_LEFTBRACKET) == 0xFC && key(SDLK_UP, SDL_SCANCODE_UP) == SDLK_UP);
    const auto latin = [](SDL_Keycode sym, SDL_Scancode sc) { SDL_Keysym k{}; k.sym = sym; k.scancode = sc; return latin_key(k); };   // the settings menu's keys
    CHECK(latin(0x439, SDL_SCANCODE_Q) == SDLK_q && latin(SDLK_a, SDL_SCANCODE_Q) == SDLK_a && latin(SDLK_AMPERSAND, SDL_SCANCODE_1) == SDLK_AMPERSAND && latin(SDLK_TAB, SDL_SCANCODE_TAB) == SDLK_TAB);
    bind_key(action_of_mask(K_CROSS), SDLK_AMPERSAND);
    CHECK(key(SDLK_AMPERSAND, SDL_SCANCODE_1) == SDLK_AMPERSAND && key_mask(key(SDLK_AMPERSAND, SDL_SCANCODE_1)) == K_CROSS);   // bound itself
    reset_keys();
}

static void test_dialogs() {
    using psp_sddialog::SdButton;
    const auto is = [](const SdButton& b, SdButton::Look look, const char* word) { return b.look == look && b.word == word; };
    const psp_sddialog::SdButtons none, psp = psp_sd_buttons(prompts(PSP_PROMPT_PSP, default_layout()));
    CHECK(psp.cross.look == none.cross.look && psp.cross.word == none.cross.word && psp.l.look == none.l.look && psp.marks == none.marks && !psp.keys);
    const psp_sddialog::SdButtons x = psp_sd_buttons(prompts(PSP_PROMPT_XBOX, default_layout()));
    CHECK(is(x.cross, SdButton::Letter, "A") && is(x.circle, SdButton::Letter, "B") && is(x.triangle, SdButton::Letter, "Y") && is(x.l, SdButton::Cap, "LB") && x.marks && !x.keys);
    const psp_sddialog::SdButtons k = psp_sd_buttons(prompts(PSP_PROMPT_KEYBOARD, Layout{}));
    CHECK(is(k.cross, SdButton::Cap, "X") && is(k.start, SdButton::Cap, "SPACE") && k.keys);
    Layout l = default_layout();   // Cross and Triangle changed places, nothing presses Circle
    l.in[SDL_CONTROLLER_BUTTON_A] = K_TRI; l.in[SDL_CONTROLLER_BUTTON_Y] = K_CROSS; l.in[SDL_CONTROLLER_BUTTON_B] = 0;
    const psp_sddialog::SdButtons s = psp_sd_buttons(prompts(PSP_PROMPT_PLAYSTATION, l));
    CHECK(s.cross.look == SdButton::Triangle && s.triangle.look == SdButton::Cross && s.square.look == SdButton::Square && s.circle.look == none.circle.look && !s.marks);
}

struct Vtx { float pos[2], uv[2]; };
static bool close_to(float a, float b) { return std::fabs(a - b) < 1e-3f; }

static void test_halves() {
    const PspTexHalf top{{1, 1, 41, 21}, {1, 1, 41, 21}, {99, 1, 127, 21}, true};
    // as stored, and turned over below it: a sprite's two corners
    Vtx a[2] = {{{10, 10}, {1, 1}}, {{50, 30}, {41, 21}}}, b[2] = {{{10, 30}, {1, 21}}, {{50, 50}, {41, 1}}};
    CHECK(psp_tex_half_piece(top, a, 2, false) == 1 && psp_tex_half_piece(top, b, 2, false) == 2);
    CHECK(close_to(b[0].uv[1], 21) && close_to(b[1].uv[1], 1));   // only looked at
    CHECK(psp_tex_half_piece(top, b, 2, true) == 2);
    CHECK(close_to(b[0].uv[0], 99) && close_to(b[0].uv[1], 1) && close_to(b[1].uv[0], 127) && close_to(b[1].uv[1], 21));   // upright now
    CHECK(psp_tex_half_piece(top, a, 2, true) == 1 && close_to(a[0].uv[0], 1) && close_to(a[1].uv[1], 21));
    Vtx c[2] = {{{10, 10}, {1.5f, 1.5f}}, {{50, 30}, {40.5f, 20.5f}}};   // coordinates at the pixels' centres
    CHECK(psp_tex_half_piece(top, c, 2, false) == 1);
    Vtx other[2] = {{{0, 0}, {60, 30}}, {{20, 20}, {90, 60}}}, part[2] = {{{0, 0}, {1, 1}}, {{10, 10}, {11, 11}}};
    CHECK(psp_tex_half_piece(top, other, 2, false) == 0 && psp_tex_half_piece(top, part, 2, false) == 0);
    // a left half: its mirror image to the right, as four corners, enlarged and turned a little
    const PspTexHalf left{{54, 1, 63, 19}, {54, 1, 58, 19}, {58, 1, 62, 19}, false};
    for (int mirrored = 0; mirrored < 2; ++mirrored) {
        Vtx v[4];
        for (int i = 0; i < 4; ++i) {
            const float x = float(i & 1) * 27.f, y = float(i >> 1) * 54.f, u = float((i & 1) ^ mirrored);
            v[i] = {{100.f + x * 0.95f - y * 0.3f, 50.f + x * 0.3f + y * 0.95f}, {54.f + u * 9.f, 1.f + float(i >> 1) * 18.f}};
        }
        CHECK(psp_tex_half_piece(left, v, 4, true) == 1 + mirrored);
        const float* to = mirrored ? left.other : left.own;
        for (int i = 0; i < 4; ++i) CHECK(close_to(v[i].uv[0], to[i & 1 ? 2 : 0]) && close_to(v[i].uv[1], to[i & 2 ? 3 : 1]));
    }
    Vtx quarter[4] = {{{0, 0}, {54, 19}}, {{10, 0}, {54, 1}}, {{0, 10}, {63, 19}}, {{10, 10}, {63, 1}}};
    CHECK(psp_tex_half_piece(left, quarter, 4, false) == 0);
}

// R2 (pad bit 0x0800): unbound until a game module says a mod reads it.
static void test_r2() {
    const int r2 = action_of_mask(K_R2);
    CHECK(K_R2 == 0x0800 && r2 >= 0 && r2 < kNumBasic && std::string(kActions[r2].id) == "r2");
    CHECK(input_for(default_layout(), K_R2) == -1 && first_key(K_R2) == SDLK_UNKNOWN);
    set_r2_default(true);
    CHECK(input_for(default_layout(), K_R2) == SDL_CONTROLLER_BUTTON_LEFTSTICK && key_mask(SDLK_r) == K_R2);
    CHECK(layout_is_default("r2pad") && keys_are_default());
    set_r2_default(false);
    CHECK(input_for(default_layout(), K_R2) == -1 && key_mask(SDLK_r) == 0);
    bind("r2pad", r2, I_LT);
    CHECK(layout("r2pad").in[I_LT] == K_R2 && mask_name(K_R2) == "R2");
}

int main(int, char**) {
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);   // (the names of the keys need the keyboard, not a screen)
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("SDL: %s\n", SDL_GetError()); return 1; }
    test_inputs();
    test_pads();
    test_keys();
    test_dialogs();
    test_halves();
    test_r2();
    SDL_Quit();
    std::printf(failures ? "test_prompts: %d failure(s)\n" : "test_prompts: all passed\n", failures);
    return failures != 0;
}

// Controller + keyboard remapping and controller identification (psp_padmap.cpp).
//
// Remapping works on the SDL side: a physical input (an SDL game-controller button, or a trigger, or a keyboard key) is turned into a
// "function" (a PSP button, a chord of two PSP buttons, or the camera re-center) BEFORE the game sees anything, so the PSP button word the
// game / the lock-step input format receives is unchanged and online play stays in sync whatever the layouts are.
#pragma once
#include <SDL.h>
#include <cstdint>
#include <string>
#include <vector>

struct PspPrompts;   // psp_runtime.h

namespace padmap {

// The PSP button bits (as sceCtrl) and the camera pseudo-button (not a PSP button: Camera re-center).
constexpr uint32_t K_SELECT = 0x0001, K_START = 0x0008, K_UP = 0x0010, K_RIGHT = 0x0020, K_DOWN = 0x0040, K_LEFT = 0x0080, K_L = 0x0100,
                   K_R = 0x0200, K_R2 = 0x0800,   // R2: the development kit's second shoulder button, read by mods only
                   K_TRI = 0x1000, K_CIRCLE = 0x2000, K_CROSS = 0x4000, K_SQUARE = 0x8000;
constexpr uint32_t CAM = 0x80000000u;
// Lock-on commands (not PSP buttons): the game module that sets set_lock_defaults takes them out of the pad in its button filter.
// _L / _R / _NEAR are gesture inputs (tap = switch, hold = EX core; _L and _R together = nearest); the rest act at once (_LIST while held).
constexpr uint32_t K_LOCK_L = 0x10000u, K_LOCK_R = 0x20000u, K_LOCK_LNOW = 0x40000u, K_LOCK_RNOW = 0x80000u,
                   K_LOCK_NEAR = 0x100000u, K_LOCK_CORE = 0x200000u, K_LOCK_LIST = 0x400000u, K_LOCK_ALL = 0x7F0000u;

// What a row of the remap screens stands for. The first NUM_BASIC are single PSP buttons; the others are the extras (camera, chords).
struct Action { const char* id; const char* label; uint32_t mask; };
extern const Action kActions[];
extern const int kNumActions, kNumBasic;

// A controller's inputs: the SDL game-controller buttons (0 .. SDL_CONTROLLER_BUTTON_MAX-1), then the two analog triggers.
// Then the joystick's raw buttons that its controller mapping leaves unused (back buttons of handhelds): I_X0 + raw index.
constexpr int I_LT = SDL_CONTROLLER_BUTTON_MAX, I_RT = I_LT + 1, I_X0 = I_RT + 1, N_EXTRA = 64 - I_X0, N_INPUTS = 64;
struct Chord { uint8_t a, b; uint32_t mask; };   // two inputs held together; mask 0 = an unused place
constexpr int N_CHORDS = 8;
struct Layout { uint32_t in[N_INPUTS]; Chord chord[N_CHORDS]; };   // what each input does: a PSP button mask (| CAM), 0 = nothing
// What the held inputs (bit i = input i) press: every held chord's mask, and the single mask of each held input that is in no held chord.
inline uint32_t apply(const Layout& l, uint64_t held) {
    uint32_t m = 0; uint64_t used = 0;
    for (const Chord& c : l.chord) if (c.mask && ((held >> c.a) & 1u) && ((held >> c.b) & 1u)) { m |= c.mask; used |= (1ull << c.a) | (1ull << c.b); }
    held &= ~used;
    for (int i = 0; held; ++i, held >>= 1) if (held & 1u) m |= l.in[i];
    return m;
}

// The defaults depend on Controls > L / R Buttons and on PSPRECOMP_SWAP_AB / PSPRECOMP_PAD_L2 / _R2 (set once by the event loop).
void set_defaults(bool swap_ab, bool lr_triggers, uint32_t l2_mask, uint32_t r2_mask);
Layout default_layout();
void set_r2_default(bool on);                       // a game module has a mod on that reads R2: give it a default (left stick click, the R key)
void set_lock_defaults(bool on);                    // a game module reads the lock commands: triggers = lock left / right, keys G H T Y
void set_vr_pad(const std::string& guid);           // the headset's own controllers: the grips are the analog triggers (dodge, dash) and the left stick's click is Select
Layout layout(const std::string& guid);             // default + this controller's saved changes (settings.ini "pad.<guid>")
bool layout_is_default(const std::string& guid);
// Make `action` (index into kActions) answer to `input`; the action's old input(s) are released (the first one takes
// over what `input` did before: a swap). Saved. Returns a note ("Square is now unbound") when something was left
// without an input, else "".
std::string bind(const std::string& guid, int action, int input);
std::string bind_chord(const std::string& guid, int action, int a, int b);   // `action` also answers to a and b held together
void reset(const std::string& guid);                // back to the defaults (the saved entry is cleared)
std::string input_name(int input, int style /*PspPromptStyle*/, bool deck, int type, const std::string& guid = "");   // type: SDL_GameControllerType, for the PlayStation pads' Share and Options
std::string describe(const Layout& l, int action, int style, bool deck, int type, const std::string& guid = "");   // "A + LT" or "Unbound"
std::string mask_name(uint32_t mask);                // "Cross", "R + Cross", "Camera re-center"
int  action_of_mask(uint32_t mask);                  // -1 when no row stands for it
// The input that presses exactly `mask` (a chord does not count), -1 = none. Of several: a face button, then a shoulder, a trigger, Back / Start,
// a stick click, the rest.
int input_for(const Layout& l, uint32_t mask);

// ---- keyboard ----
struct KeyBind { SDL_Keycode key; uint32_t mask; };
const std::vector<KeyBind>& keymap();               // effective map (defaults + saved changes, settings.ini "keymap")
uint32_t key_mask(SDL_Keycode k);                   // 0 = not bound
SDL_Keycode first_key(uint32_t mask);               // the first key bound to exactly this mask, SDLK_UNKNOWN if none
bool key_reserved(SDL_Keycode k);                   // Esc, F1, F6-F9, F11 ...: used by the game / settings, cannot be rebound
std::string key_names(int action);                  // "X, Return"
std::string key_label(SDL_Keycode k);               // the short word on a key's cap: "SPACE", "PGUP", "KP5"
SDL_Keycode latin_key(const SDL_Keysym& k);         // the key pressed; a letter key that types no Latin letter is the one a US keyboard has there
// The key of the map a key press stands for. A bound key is itself; else a key of the number row is its digit (AZERTY types a sign there) and a
// letter key is latin_key(), so the default keys work on other keyboards too.
SDL_Keycode game_key(const SDL_Keysym& k);
std::string bind_key(int action, SDL_Keycode key);  // like bind(); saved
void reset_keys();
bool keys_are_default();

// ---- button prompts ----
// Fills p.button for p.style (PspPromptStyle): where on the pad each PSP button is and what is printed there, or its key. `labels`: SDL names this
// pad's face buttons by what is printed on them (a Nintendo pad's A is the right one). `type` as for input_name.
void prompt_buttons(PspPrompts& p, const Layout& l, bool deck, bool labels, int type);

// ---- identification ----
struct PadInfo {
    std::string name, guid, mapping, type, notes;
    int vid = 0, pid = 0, version = 0;              // as SDL reports them (the real pad behind a Steam virtual one when Steam says so)
    int guid_vid = 0, guid_pid = 0;                 // from the GUID (what the OS exposes: 28de:11ff for a Steam virtual gamepad)
    bool steam_virtual = false, generic = false, has_mapping = false;
    int buttons = 0, axes = 0, hats = 0;
};
// Called once before SDL_Init: Steam / ignore-list hints, and the database.
void init_hints();
// Called after SDL_Init(...GAMECONTROLLER): loads the built-in database (+ PSPRECOMP_GAMECONTROLLERDB) and logs the hints.
void load_database();
PadInfo describe_pad(SDL_GameController* gc, int device_index);
std::string log_line(const PadInfo& p);              // the "[PAD] ..." line
bool is_steam_virtual_guid(const std::string& guid);   // 28de:11ff
bool launched_by_steam();
// A joystick SDL has no controller mapping for: add a best-guess mapping (Xbox-like layout from its buttons / axes /
// hats) so it works and can be remapped. Returns true when a mapping was added and the device can now be opened as a
// game controller.
bool adopt_unmapped_joystick(int device_index, std::string* log);
/// L1 / R1 and L2 / R2 of one controller swapped (an adapter whose database entry has them the other way round); saved per controller.
bool lr_swapped(const std::string& guid);
void set_lr_swapped(const std::string& guid, bool on);
void lr_connected(int device_index);   // a controller was found, before it is opened: its saved choice
bool sdl_would_ignore(int device_index);             // Steam virtual gamepad without the allow hint, SDL_GAMECONTROLLER_IGNORE_DEVICES ...
// Steam Input: which open pads are duplicates of a Steam virtual one (the real device Steam is already forwarding). `open` = the open pads.
struct OpenPad { int id; std::string name; int vid, pid; bool steam_virtual; };
std::vector<int> duplicate_ids(const std::vector<OpenPad>& open);

}  // namespace padmap

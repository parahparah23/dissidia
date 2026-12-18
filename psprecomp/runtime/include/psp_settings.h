// psp_settings.h — in-game settings menu.
//
// An animated screen (SettingsView, drawn by psp_savedata_dialog.cpp / psp_settings_render.inc with the game's theme when its module
// installed one) shown as an overlay over the last game frame: a category sidebar, a scrolling list of rows (toggles, choices, sliders,
// actions, text fields, sub-menus) and a description panel. It works with a pad, the keyboard, a mouse and a touch screen. While it is
// open the game is paused (guest threads wait at their next vblank) and sees no input, and the on-screen touch controls are hidden.
// Choices apply live and are saved to settings.ini in the working directory (PSPRECOMP_SETTINGS overrides the path); on the next start
// the saved values win over PSPRECOMP_FULLSCREEN / PSPRECOMP_SCALE / PSPRECOMP_WINDOW / PSPRECOMP_RENDER_SCALE / PSPRECOMP_FPS.
//
// Categories (L / R shoulder, Q / E or Tab, the sidebar): Display, Graphics, Image (colour; sub-menu HDR), Effects (lighting; sub-menu Ray
// Tracing), Controls (touch screens only), Network (applied at once through psp_adhoc_configure; Discord status, psp_discord.h), Saves (the save
// manager, hle/psp_saves_page.h), Cloud, Mods, System, Drivers (Android, Adreno) and Debug.
//
// Open / close: Esc or F1 on the keyboard; Guide, or both stick buttons (L3 + R3), on a game controller; the touch controls' menu button;
// psp_settings_request_open() from a game module's own menu entry. PSPRECOMP_SETTINGS_MENU=0 disables it.
#pragma once

#include <cstdint>
#include <atomic>
#include <string>

union SDL_Event;

/// A game module that can run its logic at more than one rate registers this;
/// without it the menu has no Frame Rate row. `set` is called on the main
/// thread while the game is paused and must take effect at the next frame.
struct PspFrameRateHook {
    const int* rates;   // e.g. {30, 60}
    int count;
    int (*get)();
    void (*set)(int fps);
    int (*menu_get)() = nullptr;        // optional: the game's own menus have their own cap (Display > Menu Frame Cap, same choices as `rates`, saved as menu_fps)
    void (*menu_set)(int fps) = nullptr;
};
void psp_settings_set_frame_rate_hook(const PspFrameRateHook& hook);

/// A game module with an alternative voice language registers this; without it (or while `available`
/// says no, i.e. no voice pack is installed) the menu has no Voice row. The choice is saved as `voice=en|jp`
/// and exported as PSPRECOMP_VOICE at the next start (the game reads it once, while loading).
struct PspVoiceHook {
    bool (*available)();
};
void psp_settings_set_voice_hook(const PspVoiceHook& hook);

/// Same idea for texture packs: while `available` says a pack is installed, Settings > Graphics has a Texture Pack row (Off or one of
/// the installed packs, psp_texpacks.h; saved as `hd_textures=0|1` plus `texture_pack=<id>` / `texture_pack_at=<when>`, exported as
/// PSPRECOMP_TEX_REPLACE / PSPRECOMP_TEXPACK_ID / PSPRECOMP_TEXPACK_AT at the next start) and a row that deletes a pack. `mods_dir`: the
/// folder holding texpacks/ (and an older release's textures/).
struct PspTexPackHook {
    bool (*available)();
    std::string (*mods_dir)() = nullptr;
    // A pack the game can download itself (Dissidia: Dissidia Recomp HD, games/dissidia/runtime/texpack_download.cpp): while none of id
    // `download_id` (or named `download_name`) is installed, the page has a "Download <download_name>" row. `download` runs on a worker
    // thread and installs it into <mods_dir>/texpacks/<download_id>: progress 0-100 into `pct`; false and `err` when it failed.
    const char* download_id = nullptr;
    const char* download_name = nullptr;
    const char* download_help = nullptr;
    bool (*download)(const std::string& mods_dir, std::atomic<int>* pct, std::string* err) = nullptr;
    // Is what `download` fetches there as checked? 1 = yes, 0 = not known yet (the first call starts the check), -1 = no. The row is
    // offered only at 1 (null: always). Asked from the menu thread; it must not block.
    int (*download_check)() = nullptr;
};
void psp_settings_set_texpack_hook(const PspTexPackHook& hook);

/// A game module that can install mods from a file or folder (Dissidia: an .xdelta ISO patch, DLC from a folder or a zip) registers this: the Mods page then has
/// an Install row that opens the system's file picker (psp_file_dialog.h) and hands the picked file to `start`, which works
/// on its own thread; `status` is polled while the page is open (`revision` changes with the text, `busy` while it works).
/// Without a file picker (Steam Deck game mode), files ending in `extension` in the mods folder are installed instead.
/// The strings must stay valid (string literals).
struct PspModInstaller {
    const char* label;
    const char* help;
    const char* dialog_title;
    const char* extension;
    bool (*start)(const std::string& path);   // false: another install is running
    void (*status)(unsigned* revision, bool* busy, std::string* text);
    int pick = 0;   // what the file picker chooses: 0 a file ending in `extension`, 1 a folder, 2 an archive (.zip ...)
    const char* drop_dir = nullptr;   // pick 1 without a file picker: the folder (under the mods folder) to install instead; default "_dlc_import"
    const char* group = nullptr;      // installers with the same `group` share one row (the group's name); left / right picks which one (`variant` names it)
    const char* variant = nullptr;    // the choice's name in the group's row ("From a .zip file")
};
/// A game module's one Info row at the top of the Mods page: `info` returns "short value\nlonger help text" (called whenever the row is drawn: keep it cheap).
void psp_settings_set_mods_info(std::string (*info)());
void psp_settings_set_mod_installer(const PspModInstaller& inst);   // the only installer (replaces the others)
void psp_settings_add_mod_installer(const PspModInstaller& inst);   // one more Install row (up to 6)

/// A game module adds an on/off row to the Mods page, above the mod list (up to 8): saved in settings.ini under `key` ("1" / "0";
/// nothing saved = `def`), read back with psp_mod_option_on. Strings must stay valid (string literals). Takes effect at the next start.
struct PspModOption {
    const char* label;
    const char* help;
    const char* key;
    bool def = false;
};
void psp_settings_add_mod_option(const PspModOption& opt);
bool psp_mod_option_on(const PspModOption& opt);

/// A game module adds on/off rows to the Debug page (this session only, not saved): `get` says whether it is on, `set` switches it.
/// Any number up to 256 (the rows' animation-slot ids; the page scrolls) (under_fx: listed right below the FX Shaders row instead of at the end); the label and help text must stay valid (string literals).
struct PspDebugToggle {
    const char* label;
    const char* help;
    bool (*get)();
    void (*set)(bool on);
    bool under_fx = false;
    bool def = false;            // the value Debug > Reset All sets
    const char* group = nullptr; // not null: the row is on a submenu of the Debug page with this name (rows with the same name share one submenu)
};
void psp_settings_add_debug_toggle(const PspDebugToggle& toggle);

/// A game module's cheat on System > Cheats (up to 16): Cross twice runs `apply` on the menu thread; it returns the
/// short result shown as the row's value ("Done", "Load a save first"...). `available` (optional): false = the row only says "Load a save first". Strings must stay valid.
struct PspCheat {
    const char* label;
    const char* help;
    std::string (*apply)();
    bool (*available)() = nullptr;
};
void psp_settings_add_cheat(const PspCheat& cheat);

/// A game module's entry on System > Credits (up to 24): `name` is the row's label, `by` its value (the author), `help` what this
/// project took from it and under which licence (the first line is the help title; long text scrolls). Strings must stay valid.
struct PspCredit {
    const char* name;
    const char* by;
    const char* help;
};
void psp_settings_add_credit(const PspCredit& credit);

/// A game module remembers a value of its own in settings.ini (any thread; call rarely): `psp_settings_saved_value` is what the file held at the
/// last read or save ("" = nothing saved), `psp_settings_save_value` stores one and rewrites the file.
std::string psp_settings_saved_value(const char* key);
void psp_settings_save_value(const char* key, const std::string& value);

/// First thing in main(): read settings.ini and export the saved values as
/// the PSPRECOMP_* variables the window, renderer and game module read.
void psp_settings_load_early();

/// Main thread, every SDL event, before the event loop's own handling.
/// Returns true when the event was the menu hotkey (swallow it).
bool psp_settings_handle_event(const SDL_Event& ev);

/// Main thread, every event-loop iteration: menu input repeat, drawing,
/// presenting while the game is paused.
void psp_settings_tick();

bool psp_settings_menu_open();

/// True while Settings > Controls > Test Controls is showing: the on-screen touch controls then stay live over it (they are under test).
bool psp_settings_test_open();

/// Any thread: ask for the menu to open (the game's own menu entries - title screen, main menu, pause menu - call this). Takes effect
/// on the main thread's next tick; does nothing while the menu is already open or in a multiplayer session.
void psp_settings_request_open();

/// Any thread: open the menu on its Saves category (import / export, backups, cloud conflicts); the game's save list does this on Triangle.
void psp_settings_request_open_saves();
/// Any thread: a save list (Load / Save) of the game is open, a safe moment to ask something. `load`: it is the Load list. Opens, once each, the
/// cloud conflict popup (a save changed on two devices: shows how the copies differ and asks which to keep) and, on the Load list while
/// cloud sync is not set up, the sync offer (Google Drive first, then the others, "Not now", "Do not show me this again").
void psp_settings_cloud_prompt_window(bool load);
/// Counts the times the menu was opened: a caller that sees it change knows the saves may have changed meanwhile (the save list
/// refreshes itself).
unsigned psp_settings_open_serial();

/// Main thread: true once after the menu was opened or closed from inside psp_settings_tick (not by an event), so the event loop can
/// re-publish the (now gated, or released) input state.
bool psp_settings_take_gate_dirty();

/// Input gate for the game: true while the menu is open, and after it closes
/// until every button is released (`raw_buttons` = the host's PSP button bits).
bool psp_settings_block_input(uint32_t raw_buttons);

/// A game module's report: true while a battle (the in-game scene) runs, false in the menus and everywhere else. Picks which of the two
/// render scales (Settings: Render Scale (Menus) / (In Game)) is live; the switch happens while the game thread waits at the vblank. Any thread.
void psp_settings_set_in_game(bool in_game);

/// Guest threads (vblank wait): blocks while the menu is open (and briefly while a render scale switch is applied).
void psp_settings_guest_wait();

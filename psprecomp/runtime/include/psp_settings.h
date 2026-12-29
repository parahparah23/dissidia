// psp_settings.h — in-game settings menu.
//
// An animated settings screen (SettingsView) shown over the last game frame: category sidebar, scrolling rows and a
// description panel; pad, keyboard, mouse and touch. While open the game is paused and sees no input. Choices apply
// live and are saved to settings.ini (PSPRECOMP_SETTINGS overrides the path); saved values win over the PSPRECOMP_
// display environment variables.
//
// Categories (L / R shoulder, Q / E or Tab, the sidebar): Display, Graphics, Image (colour; sub-menu HDR), Effects (lighting; sub-menu Ray
// Tracing), Controls (touch screens only), Network (applied at once through psp_adhoc_configure; Discord status, psp_discord.h), Saves (the save
// manager, hle/psp_saves_page.h), Cloud, Mods, System, Drivers (Android, Adreno) and Debug.
//
// Open / close: Esc or F1; Guide or both stick buttons (L3 + R3) on a controller; the touch controls' menu button;
// psp_settings_request_open() from a game module's menu entry. PSPRECOMP_SETTINGS_MENU=0 disables it.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
struct recomp_context;

union SDL_Event;

/// The player's chosen Internal Resolution for play (n times), not the scale drawn right now.
float psp_settings_render_scale();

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

/// A game module with an alternative voice language registers this; without it (or while `available` says no, i.e. no
/// voice pack is installed) the menu has no Voice row. The choice is saved as `voice=en|jp` and exported as
/// PSPRECOMP_VOICE at the next start (the game reads it once, while loading).
struct PspVoiceHook {
    bool (*available)();
};
void psp_settings_set_voice_hook(const PspVoiceHook& hook);

/// Texture packs: while `available` says one is installed, Settings > Graphics has a Texture Pack row (psp_texpacks.h;
/// saved as `hd_textures`, `texture_pack`, `texture_pack_at`, exported as PSPRECOMP_TEX_REPLACE / PSPRECOMP_TEXPACK_ID
/// / PSPRECOMP_TEXPACK_AT at the next start) and a delete row. `mods_dir`: the folder holding texpacks/ (and textures/
/// of older releases).
struct PspTexPackHook {
    bool (*available)();
    std::string (*mods_dir)() = nullptr;
    // A pack the game can download itself (texpack_download.cpp): while none of id `download_id` (or named
    // `download_name`) is installed, the page has a "Download <download_name>" row. `download` runs on a worker thread
    // and installs into <mods_dir>/texpacks/<download_id>: progress 0-100 in `pct`; false and `err` on failure.
    const char* download_id = nullptr;
    const char* download_name = nullptr;
    const char* download_help = nullptr;
    bool (*download)(const std::string& mods_dir, std::atomic<int>* pct, std::string* err) = nullptr;
    // Is what `download` fetches there as checked? 1 = yes, 0 = not known yet (the first call starts the check), -1 = no. The row is
    // offered only at 1 (null: always). Asked from the menu thread; it must not block.
    int (*download_check)() = nullptr;
};
void psp_settings_set_texpack_hook(const PspTexPackHook& hook);

/// A game module that installs mods from a file or folder registers this: the Mods page gets an Install row that opens
/// the file picker and hands the choice to `start` (own thread); `status` is polled while the page is open (`revision`
/// changes with the text, `busy` while working).
///
/// Without a file picker (Steam Deck game mode), files ending in `extension` in the mods folder are installed instead.
/// The strings must stay valid (string literals).
struct PspModInstaller {
    const char* label;
    const char* help;
    const char* dialog_title;
    const char* extension;
    bool (*start)(const std::string& path);   // false: another install is running
    void (*status)(unsigned* revision, bool* busy, std::string* text);
    int pick = 0;   // what the file picker chooses: 0 a file ending in `extension`, 1 a folder, 2 an archive (.zip ...), 3 nothing: `start` gets `extension`, and is called again when the row is chosen while it works
    const char* drop_dir = nullptr;   // pick 1 without a file picker: the folder (under the mods folder) to install instead; default "_dlc_import"
    const char* group = nullptr;      // installers with the same `group` share one row (the group's name); left / right picks which one (`variant` names it)
    const char* variant = nullptr;    // the choice's name in the group's row ("From a .zip file")
};
/// A game module's one Info row at the top of the Mods page: `info` returns "short value\nlonger help text" (called whenever the row is drawn: keep it cheap).
void psp_settings_set_mods_info(std::string (*info)());
void psp_settings_set_mod_installer(const PspModInstaller& inst);   // the only installer (replaces the others)
void psp_settings_add_mod_installer(const PspModInstaller& inst);   // one more Install row (up to 6), or one more choice of a group that has its row

/// A game module adds an on/off row to the Mods page, above the mod list (up to 8): saved in settings.ini under `key`
/// ("1" / "0"; nothing saved = `def`), read back with psp_mod_option_on. Strings must stay valid (string literals).
/// Takes effect at the next start.
struct PspModOption {
    const char* label;
    const char* help;
    const char* key;
    bool def = false;
};
/// A game module's page under Mods with things in groups, each switched on and off (costumes by fighter ...), with a small picture each and a
/// large view of the selected one. Called on the settings thread; a change applies at the next start.
struct PspModPicture { std::vector<uint8_t> rgba; int w = 0, h = 0; };
struct PspModPick { std::string id, name, note; bool on = false; };   // `note`: one more line of help
struct PspModPicks {
    const char* label;                                           // the row on the Mods page, and the page's title
    const char* help;
    const char* group_label;                                     // "Fighter"
    std::vector<std::string> (*groups)();                        // none: the page only offers to install some
    std::vector<PspModPick> (*items)(size_t group);
    bool (*set_on)(const std::string& id, bool on, std::string* why);
    bool (*remove)(const std::string& id);
    std::shared_ptr<const PspModPicture> (*picture)(const std::string& id);   // may be null
    /// The selected one as it looks `seconds` after it was selected, at that size; null: not ready (asked again at the next redraw; must not block).
    std::shared_ptr<const PspModPicture> (*view)(const std::string& id, double seconds, int w, int h);
    const char* install_label;                                   // the page's first row: the file picker of the installer (psp_settings_add_mod_installer)
    const char* install_help;                                    // whose `start` is `install` and which takes an archive
    bool (*install)(const std::string& path);
};
void psp_settings_set_mod_picks(const PspModPicks& picks);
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
    bool hud = false;            // a player's choice, saved by `set`: listed on the Display page under HUD, not on the Debug page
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
void psp_settings_redraw();      // the window was resized or uncovered: draw the open menu again even if nothing in it changed
int psp_settings_due_ms();       // how long the open menu waits until it wants to draw again (it comes to rest when nothing changes)

/// True while Settings > Controls > Test Controls is showing: the on-screen touch controls then stay live over it (they are under test).
bool psp_settings_test_open();

/// Any thread: ask for the menu to open (the game's own menu entries call this). Takes effect on the main thread's next
/// tick; does nothing while the menu is already open or in a multiplayer session.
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

/// A game module reports true while a battle (the in-game scene) runs, false elsewhere. This picks which render scale
/// (Menus or In Game) is live; the switch happens while the game thread waits at the vblank. Any thread.
void psp_settings_set_in_game(bool in_game, int split_views = 0);   // split_views: how many split-screen views the battle has, known when it loads (0: one picture)

/// Guest threads (vblank wait): blocks while the menu is open (and briefly while a render scale switch is applied).
void psp_settings_guest_wait(uint8_t* rdram, recomp_context* ctx);

/// A game module's work that must go on while the menu holds the game (feeding streamed music): called about 60 times a second on every
/// parked guest thread, with that thread's context.
void psp_settings_set_pause_tick(void (*fn)(uint8_t* rdram, recomp_context* ctx));

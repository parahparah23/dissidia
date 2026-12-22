// psp_spectate_cfg.h: settings of the spectator-site sharing (docs/SPECTATOR_PROTOCOL.md section 2.4). The state lives
// here so the Settings > Network rows (psp_settings.cpp) and a game module's publisher (spectate.cpp) share it; thread
// safe.
//
// Defaults: sharing on (opt-out), name = Discord name when available, server = kDefaultServer (none until set). Saved
// in settings.ini as spectate, spectate_name, spectate_server and exported as PSPRECOMP_SPECTATE / _NAME / _SERVER (env
// wins). With PSPRECOMP_NO_SAVE only an explicit PSPRECOMP_SPECTATE_SERVER enables sending.
#pragma once
#include <cstdint>
#include <string>

namespace psp_spectate_cfg {
constexpr const char* kDefaultServer = "dissidia.schindlershadow.com:27610";   // UDP ingest; the web app / API are https://<host>/watch
bool enabled();
void set_enabled(bool on);
int name_mode();            // 0 Discord name (falls back to the save name when Discord is not connected), 1 save data name
void set_name_mode(int m);
std::string server();       // "host[:port]" or "" (= nothing is sent)
void set_server(const std::string& s);

// "Delete my shared matches": the game module registers a function that asks the spectator server to delete everything this install
// published (HTTP DELETE /api/my/matches); it returns a one-line result. delete_matches() runs it on a worker thread.
// ---- identity (publisher id + token + recovery code) ----
// Kept in its own file, never in settings.ini (which goes into logs and issue reports): `spectate.key` next to it (mode
// 600 where supported; "<settings path>.spectate.key" for a differently named settings file). The report uploader and
// crash report exclude every path containing "spectate.key" (is_forbidden). No log line prints any of it.
struct Key { bool have = false; uint64_t id = 0; uint8_t token[16] = {}; std::string recovery; bool registered = false; };
bool release_build();             // the version string is a plain x.y.z (an official release); anything else may not publish to the real site
bool debug_mode();                // every NON-release build, and PSPRECOMP_SPECTATE_DEBUG=1 / an automated test run in a release build: registers as a DEBUG publisher (own spectate_debug.key) so the server keeps its matches out of the normal site / rankings
Key key();                        // the stored identity (have = false before there is one)
void key_store(const Key& k);     // writes the file (mode 600)
std::string key_export();         // the key file's text for cloud sync ("" when there is none, or in a debug run)
bool key_import(const std::string& text);   // cloud sync: store a key from another device, only when this device has none (true = stored)
std::string key_path();           // for the report exclusion test only
std::string http_base();          // PSPRECOMP_SPECTATE_HTTP, else https://<server host>/watch ("" = no server)
/// Background (worker thread): POST <base>/api/register on first use -> {publisher_id, token, recovery_code}, stored in the key file. No-op when registered.
void register_async(bool force = false);   // force: the server said "register first" (ERROR 6): register again even though a key file exists
/// Background: POST <base>/api/recover {"recovery_code"} (the code alone) -> same id, NEW token and NEW code: replaces all three in the key file.
void recover_async(const std::string& text);
/// Background: POST <base>/api/weblogin with the token -> a short-lived single-use code and a link (result in web_link()).
void weblogin_async();
uint32_t key_generation();           // +1 whenever the key file was rewritten (register / recover): the sender reloads its identity and says HELLO again
bool recovery_notice_pending();   // a new code was issued and not shown yet
bool take_recovery_notice(std::string* code);   // true once after a register / recover: show the recovery code to the player ONCE
std::string registration_status();   // one non-secret line: "" / "registering..." / "registered" / "restored" / error text
struct WebLink { std::string url, code; bool fresh = false; };
WebLink web_link(bool consume);      // the last weblogin result (consume = clear it once read)
std::string web_status();            // "" / "working..." / error text
/// Anyone who needs the credentials as hex (the sender's HELLO, the delete request): publisher id as 16 hex digits, token as 32.
std::string id_hex(const Key& k);
std::string token_hex(const Key& k);

// ---- player identity (docs/SPECTATOR_PROTOCOL.md "Identity and ranking") ----
/// Where the saves live (ms0/PSP/SAVEDATA); set once at start. The sidecar file lives in the main save folder (<disc>GameData00).
void set_saves_root(const std::string& dir);
/// The per-player random UUID kept next to the save in `DSPLAYER.UID` (in the GameData00 save folder: cloud sync packs
/// it, so synced devices share it; save export never includes it). Created when the folder exists and has none. "" when
/// there is no save folder (or PSPRECOMP_NO_SAVE without PSPRECOMP_SPECTATE_SIDECAR_DIR). `regenerate` replaces it.
std::string sidecar_uuid(bool create = true, bool regenerate = false);
constexpr const char* kSidecarName = "DSPLAYER.UID";
/// Background: POST <base>/api/identity {discord_id?, link_uuid?} (publisher headers). Skips when nothing changed since
/// the last success (re-sent every 30 min); on {"regenerate":true} (the sidecar was copied between players) a new UUID
/// is made and sent. Test env: PSPRECOMP_SPECTATE_DISCORD_ID, PSPRECOMP_SPECTATE_SIDECAR_DIR.
void identity_sync_async(bool force = false);   // force: the Link My Discord button (skips the 30-minute duplicate filter)
std::string discord_link_state();
bool discord_offer_pending();    // registered, not linked to Discord, and the one-time offer dialog was not shown yet
void discord_offer_done();       // the offer was shown (never again)
std::string identity_status();   // non-secret one-liner for logs / tests: "" / "sent" / "regenerated" / error text
/// POST /api/my/profile with the publisher headers: erase this install's ratings, names and links (also deletes its matches).
std::string http_erase_profile(const std::string& base, const std::string& id_hex, const std::string& token_hex);

/// HTTP DELETE <base>/api/my/matches with the publisher headers; returns a one-line result (runs the request on the calling thread).
std::string http_delete_matches(const std::string& base, const std::string& id_hex, const std::string& token_hex);
using DeleteFn = std::string (*)();
void set_delete_hook(DeleteFn fn);
bool delete_available();
void delete_matches();
std::string delete_status();   // "" until used, then "working..." / the result line

// ---- rank-change notifications (tools/spectate_server/PROTOCOL_V2.md D.6, issue #179) ----
/// Rank notification mode, a per-player setting kept on the server and set from the game: 0 Normal (every rank up; a drop only from the top 20),
/// 1 All changes, 2 Off. settings.ini key `spectate_rank` = normal / all / off (env PSPRECOMP_SPECTATE_RANK).
int rank_mode();
void set_rank_mode(int m);   // also tells the server (background) when a key exists
struct RankInfo {
    bool ok = false;               // the server answered
    int rank = 0;                  // current rank (0 = unranked)
    int total = 0;                 // ranked players
    bool top3 = false;             // currently on the podium
    bool has_event = false;        // something changed since the last acknowledgement
    bool notify = false;           // and the player's setting says to tell them
    std::string kind;              // "up" / "down" / "ranked" (unranked -> ranked)
    int old_rank = 0, new_rank = 0;   // the net change (old 0 = was unranked)
    bool new_top3 = false;         // an UP that landed on place 1..3
    int seq = 0;                   // acknowledge up to this event id
    bool notify_all = false, notify_off = false;   // the server's copy of the setting
};
/// One synchronous poll (GET <base>/api/my/rank with the token); false = no answer. No log line prints a body.
bool rank_poll(const std::string& base, const Key& k, RankInfo* out, std::string* err = nullptr);
bool rank_ack(const std::string& base, const Key& k, int seq);
bool rank_push_mode(const std::string& base, const Key& k, int mode);
/// Game side: poll on a worker thread; rank_take() hands the result over once (main thread).
/// PSPRECOMP_TEST_RANK=<kind>:<old>:<new> (kind up / down / ranked / top3; old 0 = unranked) fakes the answer without a
/// server.
void rank_poll_async();
bool rank_take(RankInfo* out);
void rank_ack_async(int seq);
void rank_hint_set();    // the UDP ACK said rank events are waiting
bool rank_hint_take();
}  // namespace psp_spectate_cfg

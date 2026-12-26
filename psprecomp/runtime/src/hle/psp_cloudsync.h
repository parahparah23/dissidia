// Cloud sync of save folders between installs (Windows, Linux, Android ...) through a pluggable storage provider.
// Pure library (std::filesystem, no SDL, no network): service providers (WebDAV, Google Drive ...) implement
// `Provider`; the local-folder provider here covers any sync client (Syncthing, a Drive/OneDrive folder, a NAS mount)
// and the tests.
//
// What is stored: per save, keyed by its REGION-NEUTRAL SUFFIX ("GameData00", "FCard03", so a US and an EU install
// sync with each other):
//   <suffix>.save   the files that travel with the save folder, in one container (pack/unpack below)
//   <suffix>.meta   text: content hash, container checksum, PARAM.SFO mtime, the device that wrote it (ID and name), the disc ID it
//                   was saved under, the save's own title / detail line
// The blob is written first and the meta last, so a half-finished upload is never seen as a newer save.
//
// Deciding what to do (three-way): each install remembers the hash of every save as of its last sync (the "base").
//   local == remote            nothing to do
//   only one side has it       copy it over (a save is never deleted by a sync)
//   remote == base             only local changed  -> push
//   local  == base             only remote changed -> pull
//   otherwise                  both changed (or no base to tell): a CONFLICT, which is never resolved silently
// A save deleted in the save manager leaves a cloud deletion marker: unchanged copies elsewhere move to backups,
// changed ones upload again. The content hash skips PARAM.SFO (folder name differs by region). Pull re-signs PARAM.SFO
// and backs up the replaced save; a push in a conflict keeps the remote as <suffix>.bak.
#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace psp_cloud {

using Bytes = std::vector<uint8_t>;

// ---- storage provider: a flat folder of small named objects. Every call returns "" or an error text. ----
struct RemoteItem {
    std::string name;
    uint64_t size = 0;
};

class Provider {
public:
    virtual ~Provider() = default;
    virtual std::string label() const = 0;                          // "Folder /home/me/Sync", "Google Drive"
    virtual std::string list(std::vector<RemoteItem>* out) = 0;
    virtual std::string get(const std::string& name, Bytes* out) = 0;
    virtual std::string put(const std::string& name, const Bytes& data) = 0;   // create or replace
    virtual std::string remove(const std::string& name) = 0;        // a missing object is not an error
    // True when get() may be called from several threads at once (after list()): the start-up scan then downloads the small
    // per-save metadata files in parallel instead of one connection after the other.
    virtual bool concurrent_get() const { return false; }
};

// A folder on this machine (or any mounted/synced one). Created on first use.
std::unique_ptr<Provider> make_folder_provider(const std::string& dir);

// ---- hashing and the save container ----
std::string sha256_hex(const Bytes& data);

// Hash of a save folder's data files (everything psp_savemgr::save_files lists except PARAM.SFO): name, length and
// content of each in name order. "" when the folder has no data files.
std::string hash_save(const std::string& dir);

// Packs the files that travel with `dir` (PARAM.SFO included). "" on success.
std::string pack_save(const std::string& dir, Bytes* out);
// Unpacks into the (new, empty) folder `dir`. Refuses names that are not plain file names. "" on success.
std::string unpack_save(const Bytes& blob, const std::string& dir);

// ---- the remote metadata of one save ----
struct Meta {
    std::string hash;      // content hash of the data files (hash_save)
    std::string blob;      // sha256 of the whole .save container: catches damage in PARAM.SFO and the icons too ("" = old meta)
    std::string device;
    std::string disc;
    time_t mtime = 0;
    std::string device_name;   // "steamdeck", "Pixel 9", ... (the uploading device's Options::device_name; "" = older meta)
    std::string savetitle;     // SAVEDATA_TITLE / SAVEDATA_DETAIL of the uploaded save (one line each; for the conflict screen)
    std::string detail;
    std::string summary;       // psp_savemgr::save_summary of the uploaded save ("key=value;..."), "" = the uploader had no key / an older version
    bool deleted = false;      // a deletion marker: the save was deleted on `device` (hash = its last content); no .save goes with it
    bool valid() const { return !hash.empty(); }
};
std::string meta_to_text(const Meta& m);
Meta meta_from_text(const std::string& text);

// ---- synchronising ----
enum class Action {
    Same,        // identical on both sides
    Pushed,      // uploaded
    Pulled,      // downloaded (the old local save went to the backup folder)
    Conflict,    // both changed: nothing was done, see Item::local / Item::remote
    Skipped,     // left alone for now (the user's choice, or Options::allow_pull / in_use)
    Removed,     // deleted here because it was deleted on another device (moved into the backup folder)
    Error,       // Item::note says why
};

struct Item {
    std::string suffix;
    Action action = Action::Same;
    std::string note;        // error text, or a short description for the result list
    time_t local_mtime = 0;  // for the conflict screen
    Meta remote;
};

enum class Choice { KeepLocal, KeepRemote, Skip };

struct Options {
    std::string saves_root;      // this install's SAVEDATA folder
    std::string backup_root;     // where a replaced local save goes (not inside saves_root: the game lists that)
    std::string state_path;      // the file that remembers the base hashes and this device's ID (created)
    std::string disc_id;         // disc ID under which a pulled save is created locally
    std::string device_name;     // this device's name, written into the metadata of uploads (shown to the other devices)
    // The local folder name already holding `suffix` under any shared region's ID ("" = none). Null: disc_id+suffix.
    std::function<std::string(const std::string& suffix)> existing;
    // Conflicts: null = report them (Action::Conflict) and do nothing; else decide here.
    std::function<Choice(const Item&)> on_conflict;
    // Only these suffix kinds: false keeps out replays (big, rarely worth carrying). Default: everything.
    std::function<bool(const std::string& suffix)> include;
    // false = push-only run: a save that would be downloaded (or removed) is left alone (Action::Skipped).
    bool allow_pull = true;
    // Slots the running game has in memory: like allow_pull = false for these. Asked again right before a save is replaced.
    std::function<bool(const std::string& suffix)> in_use;
    // Held while a run reads or changes files of saves_root, never while it waits for the network: whoever holds it can
    // use the save files without seeing one half replaced. Null: no lock.
    std::mutex* gate = nullptr;
};

// Compares every local save with the remote ones and acts as described above. Returns one Item per save seen on either
// side. `*error` (when non-null) gets "" or the text of a failure that stopped everything (listing failed).
std::vector<Item> sync_all(Provider& p, const Options& o, std::string* error = nullptr);

// Applies a user's choice to one save of an earlier sync_all that reported a conflict. Returns the finished Item.
Item resolve_conflict(Provider& p, const Options& o, const std::string& suffix, Choice c);

// The user deleted `suffix` here: the cloud copy becomes a deletion marker (its .save kept as <suffix>.bak), so other
// devices move theirs to backups. Refused (Action::Skipped) when the cloud copy changed since this device's last sync:
// then it comes back.
Item delete_remote(Provider& p, const Options& o, const std::string& suffix);

// This device's ID (generated into the state file on first use).
std::string device_id(const std::string& state_path);

}  // namespace psp_cloud

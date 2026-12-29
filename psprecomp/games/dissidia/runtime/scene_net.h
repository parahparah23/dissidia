// games/dissidia/runtime/scene_net.h - Dissidia NT's intro, victory and defeat scenes of an online match (docs/multiplayer.md "NT scenes").
//
// A player whose own install has NT's scenes for a fighter of the match (tools/nt_mod.py) sends them to the players who have none, for this match only.
// What travels is p_<code>.share: NT's part alone, as deltas against the disc's files.
// No dependency on the running game (host test: tests/run_scene_net_test.sh). Not thread safe: the caller locks.
#pragma once
#include "skin_net.h"

namespace dissidia_skins {

/// p_<code>.share opened: "obj/p_<code>_1p.gmo" ... = the disc's model with NT's motions after its own, the camera rig and the intro's shots.
struct SceneFiles {
    int version = 0, frames = 0;            // of the converter; the intro's length, 30 a second
    uint32_t costumes = 0;                  // bit n: costume n
    std::map<std::string, Bytes> models;
    Bytes rig, shots;
};
/// Version, length and costumes only. False: not such a file.
bool scene_share_head(const Bytes& share, SceneFiles* out);
/// Nothing in the file is trusted. `disc` reads a file of the disc's package. The models must pass a skin's checks (same travel and same hit bones as the
/// disc's), and only NT's scenes may differ (skin_model_only_scenes, skin_rig_only_scenes).
bool scene_share_open(const Bytes& share, const std::string& code, const std::function<bool(const std::string& asset, Bytes* out)>& disc, SceneFiles* out, std::string* why);

constexpr int kSceneSlots = 12;             // fighters one player can provide: two of each of six players

/// Whose scenes a match uses. The hold for NT's longer intro is part of the fight's clock, so all must do the same: a fighter has NT's scenes when every
/// player holds them, and the host's word counts. Each player says 5 times a second until answered: his fighters, which he has scenes for, which he can't
/// have (another mod's model), whether his setting is on (one player with it on is enough for all). For each fighter the player with the lowest address who has them provides them, through a SkinNet of its own.
class SceneMatch {
public:
    struct Self { Mac mac{}; int member = 0; uint32_t nonce = 0; std::array<int, 2> picks{}; bool on = false; uint32_t has = 0, blocked = 0; int version = 0; };   // bit = fighter
    struct Entry { int fighter = 0; bool use = false; int frames = 0; uint32_t costumes = 0; Sha sha{}; };
    explicit SceneMatch(SkinNet& net) : net_(net) {}
    std::function<bool(int fighter, Bytes* share)> load;    // this copy's own file

    void begin(const Self& s, int64_t now_us);
    void on_message(const Mac& from, const uint8_t* d, size_t n, int64_t now_us);
    void tick(const std::vector<Mac>& group, int64_t now_us);
    bool decided() const { return on_ && decided_; }
    const std::vector<Entry>& entries() const { return entries_; }
    void end() { on_ = decided_ = false; entries_.clear(); basis_.clear(); heads_.clear(); }

private:
    struct Ask { Self s; bool hears = false; int64_t when = 0; };
    std::vector<std::pair<int, Mac>> plan(const std::vector<Mac>& group) const;
    void answer(const Mac& to, uint32_t nonce);
    SkinNet& net_;
    Self self_;
    bool on_ = false, decided_ = false;
    int64_t began_ = 0, next_ask_ = 0, host_at_ = 0;   // host_at_: the host was last heard, 0 = not in this match
    std::map<Mac, Ask> asks_;
    std::map<Mac, uint32_t> basis_;
    std::vector<Entry> entries_;
    std::map<Sha, std::pair<int, uint32_t>> heads_;     // length and costumes of the files looked into
};

}  // namespace dissidia_skins

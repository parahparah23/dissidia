// games/dissidia/runtime/skin_net.h - the picked skins of an online group, sent over the ad-hoc side channel (docs/multiplayer.md "Skins").
//
// Every player announces the skins of his picks; the others fetch what they do not have. Nothing a peer says is trusted: sizes are capped
// before anything is allocated, the hash must fit, and the model must pass the same checks as a local one, with the disc's travel and
// hit bones to the byte.
// This class has no dependency on the running game (host test: tests/run_skin_net_test.sh). Not thread safe: the caller locks.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace dissidia_skins {

using Bytes = std::vector<uint8_t>;
using Mac = std::array<uint8_t, 6>;
using Sha = std::array<uint8_t, 32>;

constexpr int kNetSlots = 2;                        // a player's main and tag-in
constexpr size_t kNetMaxRaw = 3u * 1024 * 1024 + 256 * 1024;   // model, aura and picture unpacked
constexpr size_t kNetMaxPacked = 2u * 1024 * 1024;  // ... and as sent (kept in memory: at most 4 MB per player)

struct SkinFiles { Bytes model, aura, face; };
enum class SkinState { None, Waiting, Ready, Failed };

Bytes skin_net_pack(const SkinFiles& f);                               // raw form: 3 x u32 size, then the files
bool skin_net_unpack(const Bytes& raw, SkinFiles* out);                // false: the sizes do not add up
/// Everything a received skin must be. `retail` is the disc's model of that fighter, `hit_bones` the bones its hits read (skin_hit_bones).
bool skin_net_check(const SkinFiles& f, const Bytes& retail, const std::vector<int>& hit_bones, std::string* why);

class SkinNet {
public:
    std::function<void(const Mac&, Bytes)> send;                       // ff:ff:ff:ff:ff:ff = everyone in the group
    std::function<bool(int fighter, Bytes* model, std::vector<int>* hit_bones)> retail;   // the disc's first costume
    std::function<Sha(const Bytes&)> sha256;
    // For other files than skins (scene_net.h): what replaces skin_net_check, and whether this copy has its own for a fighter (then it says that it
    // holds the announced ones and fetches nothing).
    std::function<bool(int fighter, const SkinFiles& f, std::string* why)> check;
    std::function<bool(int fighter)> own_already;

    explicit SkinNet(int slots = kNetSlots) : own_(size_t(slots)) {}

    /// This player's pick for a slot. fighter 0 = no skin there. False: the skin is too big to send.
    bool pick(int slot, int fighter, const SkinFiles* files);
    void on_message(const Mac& from, const uint8_t* d, size_t n, int64_t now_us);
    void tick(const std::vector<Mac>& group, int64_t now_us);          // about every 30 ms

    /// None also while nothing was heard from that player. `progress` 0..1.
    SkinState state(const Mac& who, int slot, float* progress = nullptr) const;
    int fighter(const Mac& who, int slot) const;                       // 0 = none
    bool files(const Mac& who, int slot, SkinFiles* out) const;        // of a Ready one
    const Sha& sha(const Mac& who, int slot) const;
    /// `who` said that it holds this skin, checked.
    bool peer_has(const Mac& who, const Sha& sha) const;
    bool heard(const Mac& who) const { return peers_.count(who) != 0; }
    size_t held(const Mac& who) const;                                 // bytes in memory for that player
    std::string why(const Mac& who, int slot) const;                   // of a Failed one
    bool peer_refused(const Mac& who, const Sha& sha) const;           // `who` got it and will not use it
    int own_fighter(int slot) const { return own_[size_t(slot)].fighter; }
    const Sha& own_sha(int slot) const { return own_[size_t(slot)].sha; }
    enum class Here { No, Yes, Refused };
    Here here(const Sha& sha, int fighter) const;                      // own or Ready, checked for that fighter; Refused: it failed the checks
    bool find(const Sha& sha, int fighter, SkinFiles* out) const;      // ... its files
    bool any() const;                                                  // somebody has picked a skin
    float progress() const;                                            // of everything on its way to this player, 1 = nothing is
    /// False: this copy cannot show skins (no rows, a full disk). It then says that it refuses every one, those it holds too, and fetches none.
    void can_show(bool on) { if (show_ != on) next_say_ = 0; show_ = on; }
    void clear();                                                      // received skins and own picks

private:
    struct Got {
        int fighter = 0;
        Sha sha{};
        uint32_t raw = 0, packed = 0;
        SkinState state = SkinState::None;
        std::string why;
        Bytes data;                              // packed
        std::vector<uint8_t> have;               // per piece
        size_t pieces = 0;
        std::map<uint32_t, int64_t> asked;       // piece -> when
    };
    struct Peer { std::vector<Got> slot; std::vector<Sha> has, refused; int64_t seen = 0; };
    struct Own { int fighter = 0; Sha sha{}; uint32_t raw = 0; Bytes packed; int say = 0; };   // say: how often an empty slot past the first two is still announced
    void finish(Got& g);
    void forget(const Sha& s);
    const Got* got(const Mac& who, int slot) const;
    std::map<Mac, Peer> peers_;
    std::vector<Own> own_;
    bool show_ = true;
    int64_t next_say_ = 0;
};

/// Whether the other players have been gone for 10 s. One steady clock: a match's setup can take longer than any fixed time after the picks.
struct MatchGone {
    int64_t seen = 0;
    bool left(int64_t now_us, bool in_session) { if (!seen || in_session) seen = now_us; return now_us - seen > 10000000; }
};

constexpr int kMatchSkins = 6;                      // skins used in one match (the rows kept for them)
constexpr int64_t kMatchWaitUs = 30000000, kMatchQuietUs = 3000000;   // the host's patience: with a skin somewhere / without

/// Which skins a match uses. All machines must load the same models, so the host decides once and tells everyone: a skin is used when every
/// player holds it. Each player asks from the moment the picks are final until it has the answer. Same rules as SkinNet (caller locks).
class SkinMatch {
public:
    struct Entry { Mac who{}; int member = 0, fighter = 0; Sha sha{}; bool use = false; };
    explicit SkinMatch(SkinNet& net) : net_(net) {}
    /// The picks are final (SkinNet::pick was called). member 0 = the host. `nonce`: another one for every match.
    void begin(const Mac& self, int member, uint32_t nonce, int64_t now_us);
    void on_message(const Mac& from, const uint8_t* d, size_t n, int64_t now_us);
    void tick(const std::vector<Mac>& group, int64_t now_us);
    bool running() const { return on_; }
    bool decided() const { return on_ && decided_; }
    /// Of a decided match, in the same order everywhere; at most kMatchSkins have `use`.
    const std::vector<Entry>& entries() const { return entries_; }
    void end() { on_ = decided_ = false; entries_.clear(); basis_.clear(); }

private:
    struct Ask { int member = 0; uint32_t nonce = 0; std::array<std::pair<int, Sha>, kNetSlots> pick; int64_t when = 0; };
    void answer(const Mac& to, uint32_t nonce);
    SkinNet& net_;
    Mac self_{};
    int member_ = 0;
    uint32_t nonce_ = 0;
    bool on_ = false, decided_ = false;
    int64_t began_ = 0, next_ask_ = 0;
    std::map<Mac, Ask> asks_;
    std::map<Mac, uint32_t> basis_;                 // whose question the decision answers
    std::vector<Entry> entries_;
};

}  // namespace dissidia_skins

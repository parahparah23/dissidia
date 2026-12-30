// games/dissidia/runtime/scene_net.cpp - see scene_net.h.
//
// Wire (little endian), each message behind an 'N' (skin_share.cpp; older builds ignore it): those of skin_net.cpp for the files, and
//   'q' 1 u8 member u32 nonce u8 fighter[2] u8 flags u32 has u32 blocked u16 version    flags: 1 takes part, 2 hears the host
//   'k' 1 u32 nonce u8 n, n x (u8 fighter u8 use u16 frames u16 costumes sha256[32])    the host's answer
#include "scene_net.h"
#include "net_delta.h"
#include "nt_scenes.h"
#include "skin_model.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <tuple>

namespace dissidia_skins {
namespace {
constexpr size_t kAsk = 20, kEntry = 38, kMaxPeers = 16;
constexpr uint32_t kMaxModel = 6u << 20, kMaxShots = 256u << 10;
constexpr int64_t kAskUs = 200000, kFreshUs = 3000000;
const Mac kAll{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
void put16(Bytes& b, uint32_t v) { for (int i = 0; i < 2; i++) b.push_back(uint8_t(v >> (8 * i))); }
void put32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); }
uint32_t get16(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

struct Part { char kind; uint32_t size; const uint8_t* delta; uint32_t n; };
bool parts(const Bytes& d, SceneFiles* out, std::vector<Part>* list) {   // tools/ntmod/scenes.py share()
    if (d.size() < 9 || std::memcmp(d.data(), "NTS1", 4) != 0) return false;
    out->version = int(get16(&d[4])); out->frames = int(get16(&d[6])); out->costumes = 0;
    size_t at = 9;
    for (int i = 0; i < d[8]; i++) {
        if (d.size() - at < 9) return false;
        const Part p{char(d[at]), get32(&d[at + 1]), d.data() + at + 9, get32(&d[at + 5])};
        at += 9;
        if (p.n > d.size() - at) return false;
        at += p.n;
        for (const Part& q : *list) if (q.kind == p.kind) return false;
        if (p.kind >= '1' && p.kind <= '9') out->costumes |= 1u << (p.kind - '0');
        else if (p.kind != 'r' && p.kind != 's') return false;
        list->push_back(p);
    }
    return at == d.size() && out->costumes && out->frames > 0 && out->frames <= 600;   // (20 s: what an opponent can make everybody watch)
}
}  // namespace

bool scene_share_head(const Bytes& share, SceneFiles* out) { std::vector<Part> list; return parts(share, out, &list); }

bool scene_share_open(const Bytes& share, const std::string& code, const std::function<bool(const std::string&, Bytes*)>& disc, SceneFiles* out, std::string* why) {
    std::vector<Part> list;
    *out = SceneFiles();
    if (!parts(share, out, &list)) { *why = "it is no scene file"; return false; }
    Bytes objx, first;
    if (!disc("obj/p_" + code + ".objx", &objx)) { *why = "the disc has no such fighter"; return false; }
    for (const Part& p : list) {
        const bool model = p.kind != 'r' && p.kind != 's';
        const std::string asset = p.kind == 'r' ? "obj/d_" + code + ".gmo" : "obj/p_" + code + "_" + p.kind + "p.gmo";
        Bytes src, got;
        if (p.kind != 's' && !disc(asset, &src)) { *why = "the disc has no " + asset; return false; }
        const Bytes retail = src;
        if (p.size > (model ? kMaxModel : kMaxShots) || (p.kind == 'r' && p.size > src.size())) { *why = "a file in it is too big"; return false; }
        if (model) src.insert(src.end(), first.begin(), first.end());
        if (!dissidia::apply_delta(Bytes(p.delta, p.delta + p.n), src, p.size, &got)) { *why = "it does not fit the disc's " + asset; return false; }
        if (p.kind == 's') { out->shots = std::move(got); continue; }
        if (!model) {
            if (!skin_model_check(got, why, kMaxModel)) return false;
            if (!skin_rig_only_scenes(got, retail)) { *why = "it changes other cameras than the victory and defeat ones"; return false; }
            out->rig = std::move(got);
            continue;
        }
        if (!skin_model_check(got, why, kMaxModel)) return false;
        if (!skin_model_same_travel(got, retail)) { *why = "it moves in another way than the disc's model"; return false; }
        if (!skin_model_only_scenes(got, retail)) { *why = "it changes other motions than NT's scenes"; return false; }
        if (!skin_model_same_hits(got, retail, skin_hit_bones(objx, retail))) { *why = "it has other hit bones than the disc's model"; return false; }
        if (first.empty()) first = got;
        out->models[asset] = std::move(got);
    }
    const dissidia::NtShots shots = dissidia::nt_scene_shots(out->shots);
    const auto intro = shots.scripts.find(1100u);
    if (intro == shots.scripts.end() || int(intro->second.size()) != out->frames) { *why = "damaged camera places"; return false; }
    if (out->rig.empty()) { *why = "it has no camera file"; return false; }
    return true;
}

void SceneMatch::begin(const Self& s, int64_t now) {
    for (const auto& [m, nonce] : basis_) if (const auto a = asks_.find(m); a != asks_.end() && a->second.s.nonce == nonce) asks_.erase(a);   // of the last match, answered
    end();
    self_ = s; began_ = now; next_ask_ = host_at_ = 0;
    on_ = true;
}

// The fighters that can have NT's scenes and who provides them, by fighter; the same on every machine that knows the same asks.
std::vector<std::pair<int, Mac>> SceneMatch::plan(const std::vector<Mac>& group) const {
    std::vector<const Self*> all{&self_};
    for (const Mac& m : group) all.push_back(&asks_.at(m).s);
    std::vector<std::pair<int, Mac>> out;
    uint32_t want = 0, no = 0;
    for (const Self* s : all) { no |= s->blocked; for (int f : s->picks) if (f > 0 && f < 32) want |= 1u << f; }
    for (int f = 1; f < 32; f++) {
        if (!((want & ~no) >> f & 1u)) continue;
        const Self* best = nullptr;         // of those with the setting on: who has it off brings nothing, but sees what another one brings
        bool same = true;                   // two versions of the converter can differ in length: then 012's scenes for all
        for (const Self* s : all) if (s->on && (s->has >> f & 1u) && (!best || s->mac < best->mac)) best = s;
        for (const Self* s : all) if (best && (s->has >> f & 1u)) same = same && s->version == best->version;
        if (best && same) out.emplace_back(f, best->mac);
    }
    return out;
}

void SceneMatch::answer(const Mac& to, uint32_t nonce) {
    Bytes b{'k', 1};
    put32(b, nonce);
    b.push_back(uint8_t(entries_.size()));
    for (const Entry& e : entries_) {
        b.push_back(uint8_t(e.fighter)); b.push_back(e.use ? 1 : 0);
        put16(b, uint32_t(e.frames)); put16(b, e.costumes);
        b.insert(b.end(), e.sha.begin(), e.sha.end());
    }
    net_.send(to, std::move(b));
}

void SceneMatch::on_message(const Mac& from, const uint8_t* d, size_t n, int64_t now) {
    if (n < 2 || d[1] != 1) return;
    if (d[0] == 'q' && n == kAsk) {
        if (!asks_.count(from) && asks_.size() >= kMaxPeers) return;
        Ask& a = asks_[from];
        a.s.mac = from; a.s.member = d[2]; a.s.nonce = get32(d + 3); a.s.picks = {d[7], d[8]};
        a.s.on = d[9] & 1; a.hears = d[9] & 2; a.s.has = get32(d + 10); a.s.blocked = get32(d + 14); a.s.version = int(get16(d + 18));
        a.when = now;
        if (on_ && a.s.member == 0) host_at_ = now;
        if (!on_ || self_.member != 0 || !decided_) return;
        const auto b = basis_.emplace(from, a.s.nonce).first;     // (as in SkinMatch: one that comes late gets the answer too, his next match does not)
        if (b->second == a.s.nonce) answer(from, a.s.nonce);
        return;
    }
    if (d[0] != 'k' || n < 7 || !on_ || decided_ || self_.member == 0 || get32(d + 2) != self_.nonce || d[6] > 2 * kSceneSlots || n != 7 + d[6] * kEntry) return;
    const auto host = asks_.find(from);
    if (host == asks_.end() || host->second.s.member != 0) return;
    entries_.clear();
    for (const uint8_t* p = d + 7; p != d + n; p += kEntry) {
        Entry e;
        e.fighter = p[0]; e.use = p[1] == 1; e.frames = int(get16(p + 2)); e.costumes = get16(p + 4);
        std::memcpy(e.sha.data(), p + 6, 32);
        entries_.push_back(e);
    }
    decided_ = true;
}

static bool quiet_old() { static const bool old = std::getenv("PSPRECOMP_NT_SCENES_QUIET_OLD") != nullptr; return old; }   // 3 s for every host

void SceneMatch::tick(const std::vector<Mac>& group, int64_t now) {
    if (!on_ || decided_) return;
    const auto fresh = [&](const Mac& m) { const auto a = asks_.find(m); return a != asks_.end() && now - a->second.when <= kFreshUs ? &a->second : nullptr; };
    const bool host = self_.member == 0 || host_at_;               // (once heard, for the whole match: this copy has told him so, and he counts on it)
    bool all = true, silent = false;
    for (const Mac& m : group) {
        const Ask* a = fresh(m);
        all = all && a;
        silent = silent || (!a && !net_.heard(m));                 // an older build says nothing at all
    }
    if (now >= next_ask_) {
        next_ask_ = now + kAskUs;
        Bytes b{'q', 1, uint8_t(self_.member)};
        put32(b, self_.nonce);
        b.push_back(uint8_t(self_.picks[0])); b.push_back(uint8_t(self_.picks[1])); b.push_back(uint8_t((self_.on ? 1 : 0) | (host ? 2 : 0)));
        put32(b, self_.has); put32(b, self_.blocked); put16(b, uint32_t(self_.version));
        net_.send(kAll, std::move(b));
    }
    const std::vector<std::pair<int, Mac>> list = all ? plan(group) : std::vector<std::pair<int, Mac>>();
    if (all) {                                                     // what this copy provides
        const auto mine = [&](int f) { for (const auto& [g, who] : list) if (g == f && who == self_.mac) return true; return false; };
        const auto slot_of = [&](int f) { int s = 0; while (s < kSceneSlots && net_.own_fighter(s) != f) s++; return s; };
        for (int s = 0; s < kSceneSlots; s++) if (net_.own_fighter(s) && !mine(net_.own_fighter(s))) net_.pick(s, 0, nullptr);
        for (const auto& [f, who] : list) {                        // (one that is announced keeps its place: the others would fetch it again)
            if (who != self_.mac || slot_of(f) < kSceneSlots) continue;
            const int slot = slot_of(0);
            SkinFiles files;
            if (slot < kSceneSlots && !(load(f, &files.model) && net_.pick(slot, f, &files))) self_.has &= ~(1u << f);   // (its file is gone)
        }
    }
    if (self_.member != 0) {
        // Without a word from the host in 3 s, and somebody in the group whose build never spoke here: that is the host, an older build. When everyone has
        // spoken he is only later than this copy (a slow start: giving up left him waiting 30 s for this copy's asks). One that was heard decides within 30 s, asks until then, and answers every ask
        // after it: only a dead connection keeps silent for as long again.
        if (host ? now - host_at_ > kMatchWaitUs : now - began_ > (silent || quiet_old() ? kMatchQuietUs : kMatchWaitUs)) decided_ = true;
        return;
    }
    bool wait = !all;
    entries_.clear();
    for (const Mac& m : group) if (const Ask* a = fresh(m); a && !a->hears) wait = true;
    for (const auto& [f, who] : list) {
        Entry e;
        e.fighter = f;
        bool refused = false, held = true;
        int slot = 0;
        if (who == self_.mac) { while (slot < kSceneSlots && net_.own_fighter(slot) != f) slot++; if (slot < kSceneSlots) e.sha = net_.own_sha(slot); }
        else { while (slot < kSceneSlots && net_.fighter(who, slot) != f) slot++; e.sha = net_.sha(who, slot); }
        if (slot == kSceneSlots) { wait = true; continue; }        // not announced yet
        const auto me = net_.here(e.sha, f);
        held = me == SkinNet::Here::Yes; refused = me == SkinNet::Here::Refused;
        for (const Mac& m : group) if (m != who && !net_.peer_has(m, e.sha)) { held = false; refused = refused || net_.peer_refused(m, e.sha); }
        e.use = held;
        wait = wait || (!held && !refused);
        if (held && !heads_.count(e.sha)) {                       // (asked about 30 times a second: opened once)
            SkinFiles files; SceneFiles head;
            const bool ok = (self_.has >> f & 1u ? load(f, &files.model) : net_.find(e.sha, f, &files)) && scene_share_head(files.model, &head);
            heads_[e.sha] = ok ? std::make_pair(head.frames, head.costumes) : std::make_pair(0, 0u);
        }
        if (held) std::tie(e.frames, e.costumes) = heads_[e.sha];
        e.use = held && e.frames;
        entries_.push_back(e);
    }
    if (wait && now - began_ < (silent ? kMatchQuietUs : kMatchWaitUs)) return;
    if (!all) entries_.clear();
    for (const Mac& m : group) if (const Ask* a = fresh(m); a && !a->hears) entries_.clear();   // it may have given up on this host
    decided_ = true;
    for (const Mac& m : group) if (const Ask* a = fresh(m)) { basis_[m] = a->s.nonce; answer(m, a->s.nonce); }
}

}  // namespace dissidia_skins

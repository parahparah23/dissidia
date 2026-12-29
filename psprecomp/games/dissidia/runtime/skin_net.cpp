// games/dissidia/runtime/skin_net.cpp - see skin_net.h.
//
// Wire (little endian; older builds ignore these types):
//   'S' 1 u8 slot u8 fighter sha256[32] u32 raw u32 packed   my pick for that slot, once a second (fighter 0, zeros: no skin)
//   's' sha256[32] u32 offset u16 length                     request a piece of the packed skin (at most kPiece bytes)
//   'd' sha256[32] u32 offset bytes                          a piece
//   'K' sha256[32]                                           I hold this skin and checked it, once a second
//   'X' sha256[32]                                           I got this skin and it did not pass the checks, once a second
//   'q' 1 u8 member u32 nonce 2 x (u8 fighter sha256[32])    which skins does this match use? My picks are final. 5 times a second until answered
//   'k' 1 u32 nonce u8 n, n x (mac[6] u8 member u8 fighter u8 use sha256[32])   the host's answer to the question with that nonce
// The hash is of the unpacked form (skin_net_pack).
#include "skin_net.h"
#include "gim_decode.h"
#include "skin_model.h"

#include <zlib.h>

#include <algorithm>
#include <cstring>

namespace dissidia_skins {
namespace {
constexpr size_t kPiece = 1024, kWindow = 64, kMaxFace = 128 * 1024, kMaxPeers = 16, kMaxHas = 16;
constexpr int64_t kResendUs = 400000, kSayUs = 1000000, kGoneUs = 2500000, kKeepUs = 30000000;   // (the group list can blink while a room is joined; received skins outlast a short network drop)
const Mac kAll{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
const Sha kNoSha{};
void put32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); }
uint32_t get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
Bytes head(char type, const Sha& s) { Bytes b{uint8_t(type)}; b.insert(b.end(), s.begin(), s.end()); return b; }
}  // namespace

Bytes skin_net_pack(const SkinFiles& f) {
    Bytes b;
    for (const Bytes* p : {&f.model, &f.aura, &f.face}) put32(b, uint32_t(p->size()));
    for (const Bytes* p : {&f.model, &f.aura, &f.face}) b.insert(b.end(), p->begin(), p->end());
    return b;
}

bool skin_net_unpack(const Bytes& raw, SkinFiles* out) {
    if (raw.size() < 12) return false;
    uint64_t at = 12;
    for (int i = 0; i < 3; i++) at += get32(&raw[size_t(i) * 4]);
    if (at != raw.size()) return false;
    auto p = raw.begin() + 12;
    int i = 0;
    for (Bytes* o : {&out->model, &out->aura, &out->face}) { const auto n = std::ptrdiff_t(get32(&raw[size_t(i++) * 4])); o->assign(p, p + n); p += n; }
    return true;
}

bool skin_net_check(const SkinFiles& f, const Bytes& retail, const std::vector<int>& hit_bones, std::string* why) {
    if (!skin_model_check(f.model, why)) return false;
    if (!skin_model_same_travel(f.model, retail)) { *why = "it moves in another way than the disc's model"; return false; }
    if (!skin_model_same_hits(f.model, retail, hit_bones)) { *why = "it has other hit bones than the disc's model"; return false; }
    if (!f.aura.empty() && !skin_aura_check(f.aura)) { *why = "a damaged aura file"; return false; }
    dissidia::GimImage g;
    if (!f.face.empty() && (f.face.size() > kMaxFace || !dissidia::gim_decode(f.face.data(), f.face.size(), 0, &g) || g.w > 256 || g.h > 256)) { *why = "a damaged picture"; return false; }
    return true;
}

bool SkinNet::pick(int slot, int fighter, const SkinFiles* files) {
    if (slot < 0 || size_t(slot) >= own_.size()) return false;
    Own o;
    o.say = 5;
    if (fighter > 0 && files) {
        const Bytes raw = skin_net_pack(*files);
        uLongf n = compressBound(uLong(raw.size()));
        o.packed.resize(n);
        if (raw.size() <= kNetMaxRaw && compress2(o.packed.data(), &n, raw.data(), uLong(raw.size()), 6) == Z_OK && n <= kNetMaxPacked) {
            o.packed.resize(n); o.packed.shrink_to_fit();
            o.fighter = fighter; o.raw = uint32_t(raw.size()); o.sha = sha256(raw);
        } else {
            o = Own();
            o.say = 5;
        }
    }
    const bool ok = o.fighter == fighter;
    if (o.fighter) forget(o.sha);
    own_[size_t(slot)] = std::move(o);
    next_say_ = 0;
    return ok;
}

void SkinNet::on_message(const Mac& from, const uint8_t* d, size_t n, int64_t now) {
    if (n < 33) return;
    Sha s;
    if (d[0] == 'S') {
        if (n != 44 || d[1] != 1 || d[2] >= own_.size()) return;
        if (!peers_.count(from) && peers_.size() >= kMaxPeers) return;
        Peer& p = peers_[from];
        p.seen = now;
        p.slot.resize(own_.size());
        Got& g = p.slot[d[2]];
        std::memcpy(s.data(), d + 4, 32);
        const uint32_t raw = get32(d + 36), packed = get32(d + 40);
        if (g.fighter == d[3] && g.sha == s && g.raw == raw && g.packed == packed) return;
        g = Got();
        g.fighter = d[3]; g.sha = s; g.raw = raw; g.packed = packed;
        if (!g.fighter) { g = Got(); return; }
        g.state = SkinState::Waiting;
        forget(s);
        if (raw < 12 || raw > kNetMaxRaw || !packed || packed > kNetMaxPacked) { g.state = SkinState::Failed; g.why = "it is too big"; return; }
        if (own_already && own_already(g.fighter)) { g.state = SkinState::Ready; next_say_ = 0; return; }
        for (const Own& o : own_)   // the same skin as an own pick: nothing to fetch
            if (o.fighter == g.fighter && o.sha == s && o.raw == raw && o.packed.size() == packed) { g.data = o.packed; g.state = SkinState::Ready; next_say_ = 0; return; }
        return;
    }
    std::memcpy(s.data(), d + 1, 32);
    if (d[0] == 's' && n == 39) {
        const uint32_t off = get32(d + 33);
        for (const Own& o : own_) {
            if (!o.fighter || o.sha != s) continue;
            if (off >= o.packed.size()) return;
            const size_t len = std::min<size_t>({size_t(d[37] | d[38] << 8), kPiece, o.packed.size() - off});
            Bytes b = head('d', s);
            put32(b, off);
            b.insert(b.end(), o.packed.begin() + off, o.packed.begin() + off + std::ptrdiff_t(len));
            send(from, std::move(b));
            return;
        }
        return;
    }
    const auto it = peers_.find(from);
    if (it == peers_.end()) return;
    if ((d[0] == 'K' || d[0] == 'X') && n == 33) {
        auto& h = d[0] == 'K' ? it->second.has : it->second.refused;
        auto& not_h = d[0] == 'K' ? it->second.refused : it->second.has;   // what it said last counts
        not_h.erase(std::remove(not_h.begin(), not_h.end(), s), not_h.end());
        if (std::find(h.begin(), h.end(), s) != h.end()) return;
        if (h.size() >= kMaxHas) h.erase(h.begin());
        h.push_back(s);
        return;
    }
    if (d[0] != 'd' || n < 38) return;
    const uint32_t off = get32(d + 33);
    const size_t len = n - 37;
    for (Got& g : it->second.slot) {
        if (g.state != SkinState::Waiting || g.sha != s) continue;
        if (off % kPiece || uint64_t(off) + len > g.packed || (len != kPiece && off + len != g.packed)) continue;   // not the shape a sender makes
        if (g.data.empty()) { g.data.assign(g.packed, 0); g.have.assign((g.packed + kPiece - 1) / kPiece, 0); }
        const uint32_t piece = off / kPiece;
        g.asked.erase(piece);
        if (g.have[piece]) continue;
        std::memcpy(&g.data[off], d + 37, len);
        g.have[piece] = 1;
        if (++g.pieces == g.have.size()) finish(g);
    }
}

// Newly announced: who had it from an earlier match may have dropped it since. Whoever still holds it says so every second.
void SkinNet::forget(const Sha& s) { for (auto& [m, p] : peers_) { p.has.erase(std::remove(p.has.begin(), p.has.end(), s), p.has.end()); p.refused.erase(std::remove(p.refused.begin(), p.refused.end(), s), p.refused.end()); } }

void SkinNet::finish(Got& g) {
    Bytes raw(g.raw), disc;
    uLongf n = g.raw;
    SkinFiles f;
    std::vector<int> bones;
    if (uncompress(raw.data(), &n, g.data.data(), uLong(g.data.size())) != Z_OK || n != g.raw || sha256(raw) != g.sha || !skin_net_unpack(raw, &f)) g.why = "its bytes are not what was announced";
    else if (check) { if (check(g.fighter, f, &g.why)) g.why.clear(); else if (g.why.empty()) g.why = "it is damaged"; }
    else if (!retail(g.fighter, &disc, &bones)) g.why = "the disc has no such fighter";
    else if (skin_net_check(f, disc, bones, &g.why)) g.why.clear();
    else if (g.why.empty()) g.why = "it is damaged";
    g.state = g.why.empty() ? SkinState::Ready : SkinState::Failed;
    if (g.state == SkinState::Failed) Bytes().swap(g.data);
    std::vector<uint8_t>().swap(g.have);
    g.asked.clear();
    next_say_ = 0;
}

void SkinNet::tick(const std::vector<Mac>& group, int64_t now) {
    for (auto it = peers_.begin(); it != peers_.end();) {
        if (std::find(group.begin(), group.end(), it->first) != group.end()) it->second.seen = now;
        if (now - it->second.seen > kGoneUs) { it->second.has.clear(); it->second.refused.clear(); }   // it may come back as a new start that holds nothing
        if (now - it->second.seen > kKeepUs) it = peers_.erase(it); else ++it;
    }
    if (group.empty()) return;
    if (now >= next_say_) {
        next_say_ = now + kSayUs;
        for (size_t i = 0; i < own_.size(); i++) {
            Own& o = own_[i];
            if (i >= size_t(kNetSlots) && !o.fighter && o.say-- <= 0) { o.say = 0; continue; }
            Bytes b{'S', 1, uint8_t(i), uint8_t(o.fighter)};
            b.insert(b.end(), o.sha.begin(), o.sha.end());
            put32(b, o.raw); put32(b, uint32_t(o.packed.size()));
            send(kAll, std::move(b));
        }
        std::vector<Sha> said;
        for (const auto& [m, p] : peers_) for (const Got& g : p.slot)
            if ((g.state == SkinState::Ready || g.state == SkinState::Failed || (!show_ && g.state == SkinState::Waiting)) && std::find(said.begin(), said.end(), g.sha) == said.end()) { said.push_back(g.sha); send(kAll, head(show_ && g.state == SkinState::Ready ? 'K' : 'X', g.sha)); }
    }
    if (!show_) return;
    for (auto& [m, p] : peers_) for (Got& g : p.slot) {
        if (g.state != SkinState::Waiting) continue;
        const uint32_t pieces = uint32_t((g.packed + kPiece - 1) / kPiece);
        const auto ask = [&](uint32_t piece) {
            Bytes b = head('s', g.sha);
            put32(b, piece * uint32_t(kPiece));
            b.push_back(uint8_t(kPiece & 0xff)); b.push_back(uint8_t(kPiece >> 8));
            g.asked[piece] = now;
            send(m, std::move(b));
        };
        for (auto& [piece, when] : g.asked) if (now - when > kResendUs) ask(piece);
        for (uint32_t i = 0; i < pieces && g.asked.size() < kWindow; i++) if ((g.have.empty() || !g.have[i]) && !g.asked.count(i)) ask(i);
    }
}

const SkinNet::Got* SkinNet::got(const Mac& who, int slot) const {
    const auto it = peers_.find(who);
    return it == peers_.end() || slot < 0 || size_t(slot) >= it->second.slot.size() ? nullptr : &it->second.slot[size_t(slot)];
}
SkinState SkinNet::state(const Mac& who, int slot, float* progress) const {
    const Got* g = got(who, slot);
    if (progress) *progress = !g ? 0.f : g->state == SkinState::Ready ? 1.f : g->have.empty() ? 0.f : float(g->pieces) / float(g->have.size());
    return g ? g->state : SkinState::None;
}
int SkinNet::fighter(const Mac& who, int slot) const { const Got* g = got(who, slot); return g ? g->fighter : 0; }
const Sha& SkinNet::sha(const Mac& who, int slot) const { const Got* g = got(who, slot); return g ? g->sha : kNoSha; }
std::string SkinNet::why(const Mac& who, int slot) const { const Got* g = got(who, slot); return g ? g->why : std::string(); }
bool SkinNet::files(const Mac& who, int slot, SkinFiles* out) const {
    const Got* g = got(who, slot);
    if (!g || g->state != SkinState::Ready) return false;
    Bytes raw(g->raw);
    uLongf n = g->raw;
    return uncompress(raw.data(), &n, g->data.data(), uLong(g->data.size())) == Z_OK && n == g->raw && skin_net_unpack(raw, out);
}
bool SkinNet::peer_has(const Mac& who, const Sha& sha) const {
    const auto it = peers_.find(who);
    return it != peers_.end() && std::find(it->second.has.begin(), it->second.has.end(), sha) != it->second.has.end();
}
size_t SkinNet::held(const Mac& who) const {
    const auto it = peers_.find(who);
    size_t n = 0;
    if (it != peers_.end()) for (const Got& g : it->second.slot) n += g.data.size();
    return n;
}
bool SkinNet::peer_refused(const Mac& who, const Sha& sha) const {
    const auto it = peers_.find(who);
    return it != peers_.end() && std::find(it->second.refused.begin(), it->second.refused.end(), sha) != it->second.refused.end();
}
SkinNet::Here SkinNet::here(const Sha& sha, int fighter) const {
    Here h = Here::No;
    if (fighter <= 0) return h;
    if (!show_) return Here::Refused;
    for (const Own& o : own_) if (o.fighter == fighter && o.sha == sha) return Here::Yes;
    for (const auto& [m, p] : peers_) for (const Got& g : p.slot) {
        if (g.state == SkinState::None || g.fighter != fighter || g.sha != sha) continue;
        if (g.state == SkinState::Ready) return Here::Yes;
        if (g.state == SkinState::Failed) h = Here::Refused;
    }
    return h;
}
bool SkinNet::find(const Sha& sha, int fighter, SkinFiles* out) const {
    if (fighter <= 0) return false;
    const auto open = [&](const Bytes& packed, uint32_t size) {
        Bytes raw(size);
        uLongf n = size;
        return uncompress(raw.data(), &n, packed.data(), uLong(packed.size())) == Z_OK && n == size && skin_net_unpack(raw, out);
    };
    for (const Own& o : own_) if (o.fighter == fighter && o.sha == sha) return open(o.packed, o.raw);
    for (const auto& [m, p] : peers_) for (const Got& g : p.slot) if (g.state == SkinState::Ready && g.fighter == fighter && g.sha == sha) return open(g.data, g.raw);
    return false;
}
bool SkinNet::any() const {
    for (const Own& o : own_) if (o.fighter) return true;
    for (const auto& [m, p] : peers_) for (const Got& g : p.slot) if (g.fighter) return true;
    return false;
}
float SkinNet::progress() const {
    size_t got = 0, all = 0;
    for (const auto& [m, p] : peers_) for (const Got& g : p.slot) if (g.state == SkinState::Waiting) { all += (g.packed + kPiece - 1) / kPiece; got += g.pieces; }
    return all ? float(got) / float(all) : 1.f;
}
void SkinNet::clear() { peers_.clear(); own_.assign(own_.size(), Own()); next_say_ = 0; }

// ---- which skins a match uses ----
namespace {
constexpr size_t kAsk = 7 + kNetSlots * 33, kEntry = 41, kMaxEntries = 12;
constexpr int64_t kAskUs = 200000, kFreshUs = 3000000;
}  // namespace

void SkinMatch::begin(const Mac& self, int member, uint32_t nonce, int64_t now) {
    end();
    self_ = self; member_ = member; nonce_ = nonce; began_ = now; next_ask_ = 0;
    on_ = true;
}

void SkinMatch::answer(const Mac& to, uint32_t nonce) {
    Bytes b{'k', 1};
    put32(b, nonce);
    b.push_back(uint8_t(entries_.size()));
    for (const Entry& e : entries_) {
        b.insert(b.end(), e.who.begin(), e.who.end());
        b.push_back(uint8_t(e.member)); b.push_back(uint8_t(e.fighter)); b.push_back(e.use ? 1 : 0);
        b.insert(b.end(), e.sha.begin(), e.sha.end());
    }
    net_.send(to, std::move(b));
}

void SkinMatch::on_message(const Mac& from, const uint8_t* d, size_t n, int64_t now) {
    if (n < 2 || d[1] != 1) return;
    if (d[0] == 'q' && n == kAsk) {
        if (!asks_.count(from) && asks_.size() >= kMaxPeers) return;
        Ask& a = asks_[from];
        a.member = d[2]; a.nonce = get32(d + 3); a.when = now;
        for (size_t i = 0; i < a.pick.size(); i++) { a.pick[i].first = d[7 + i * 33]; std::memcpy(a.pick[i].second.data(), d + 8 + i * 33, 32); }
        if (!on_ || member_ != 0 || !decided_) return;
        const auto b = basis_.emplace(from, a.nonce).first;   // (a player that comes too late gets the answer too)
        if (b->second == a.nonce) answer(from, a.nonce);      // another number: his next match, which is not decided yet
        return;
    }
    if (d[0] != 'k' || n < 7 || !on_ || decided_ || member_ == 0 || get32(d + 2) != nonce_ || d[6] > kMaxEntries || n != 7 + d[6] * kEntry) return;
    const auto host = asks_.find(from);
    if (host == asks_.end() || host->second.member != 0) return;
    int used = 0;
    entries_.clear();
    for (const uint8_t* p = d + 7; p != d + n; p += kEntry) {
        Entry e;
        std::memcpy(e.who.data(), p, 6); std::memcpy(e.sha.data(), p + 9, 32);
        e.member = p[6]; e.fighter = p[7];
        e.use = p[8] == 1 && ++used <= kMatchSkins;
        entries_.push_back(e);
    }
    decided_ = true;
}

void SkinMatch::tick(const std::vector<Mac>& group, int64_t now) {
    if (!on_ || decided_) return;
    if (now >= next_ask_) {
        next_ask_ = now + kAskUs;
        Bytes b{'q', 1, uint8_t(member_)};
        put32(b, nonce_);
        for (int i = 0; i < kNetSlots; i++) { b.push_back(uint8_t(net_.own_fighter(i))); b.insert(b.end(), net_.own_sha(i).begin(), net_.own_sha(i).end()); }
        net_.send(kAll, std::move(b));
    }
    if (member_ != 0) {
        if (now - began_ > kMatchWaitUs + 10000000) decided_ = true;   // the host is gone: no skins
        return;
    }
    bool wait = false;
    std::vector<Entry> list;
    for (int slot = 0; slot < kNetSlots; slot++) {   // every main before any tag-in, by address
        std::vector<Entry> row;
        if (net_.own_fighter(slot)) row.push_back({self_, member_, net_.own_fighter(slot), net_.own_sha(slot), false});
        for (const Mac& m : group) {
            const auto a = asks_.find(m);
            if (a == asks_.end() || now - a->second.when > kFreshUs) { wait = true; continue; }
            if (const auto& [f, sha] = a->second.pick[size_t(slot)]; f) row.push_back({m, a->second.member, f, sha, false});
        }
        std::sort(row.begin(), row.end(), [](const Entry& x, const Entry& y) { return x.who < y.who; });
        list.insert(list.end(), row.begin(), row.end());
    }
    if (list.size() > kMaxEntries) list.resize(kMaxEntries);
    int used = 0;
    for (Entry& e : list) {
        if (used == kMatchSkins) break;
        bool all = true, refused = false;
        const auto me = net_.here(e.sha, e.fighter);
        all = me == SkinNet::Here::Yes; refused = me == SkinNet::Here::Refused;
        for (const Mac& m : group) if (m != e.who && !net_.peer_has(m, e.sha)) { all = false; refused = refused || net_.peer_refused(m, e.sha); }
        e.use = all;
        used += all;
        wait = wait || (!all && !refused);
    }
    if (wait && now - began_ < (list.empty() && !net_.any() ? kMatchQuietUs : kMatchWaitUs)) return;
    entries_ = std::move(list);
    decided_ = true;
    for (const Mac& m : group) if (const auto a = asks_.find(m); a != asks_.end() && now - a->second.when <= kFreshUs) { basis_[m] = a->second.nonce; answer(m, a->second.nonce); }
}

}  // namespace dissidia_skins

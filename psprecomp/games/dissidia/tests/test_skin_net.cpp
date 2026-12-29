// Host test of skin_net.cpp: two players on an in-memory line that loses packets, and a player that lies.
#include "../runtime/skin_net.h"
#include "../runtime/skin_model.h"
#include "skin_model_fixture.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <random>
#include <tuple>
#include <zlib.h>

using namespace dissidia_skins;
static int g_bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); g_bad++; } } while (0)

static Sha fake_sha(const Bytes& b) { Sha s{}; uint64_t h = 1469598103934665603ull; for (uint8_t c : b) { h ^= c; h *= 1099511628211ull; } std::memcpy(s.data(), &h, 8); std::memcpy(s.data() + 8, &h, 8); return s; }
static const Mac A{2, 0, 0, 0, 0, 1}, Z{2, 0, 0, 0, 0, 2};

struct Line {   // A <-> Z
    SkinNet a, z;
    std::deque<std::pair<bool, Bytes>> q;   // to z?
    std::mt19937 rnd{7};
    double loss = 0;
    int64_t t = 0;
    size_t most = 0;
    std::function<bool(Bytes&)> edit;       // changes / drops what A sends
    Line() {
        const auto r = [](int f, Bytes* m, std::vector<int>* bones) { if (f != 14) return false; *m = model(); *bones = {1}; return true; };
        a.retail = z.retail = r; a.sha256 = z.sha256 = fake_sha;
        a.send = [this](const Mac&, Bytes b) { if (!edit || edit(b)) q.emplace_back(true, std::move(b)); };
        z.send = [this](const Mac&, Bytes b) { q.emplace_back(false, std::move(b)); };
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; i++) {
            t += 30000;
            a.tick({Z}, t); z.tick({A}, t);
            for (size_t n = q.size(); n; n--) {
                auto [to_z, b] = std::move(q.front()); q.pop_front();
                if (std::uniform_real_distribution<>(0, 1)(rnd) < loss) continue;
                (to_z ? z : a).on_message(to_z ? A : Z, b.data(), b.size(), t);
            }
            most = std::max(most, z.held(A));
        }
    }
};
static Bytes noise(size_t n, unsigned seed) { std::mt19937 r(seed); Bytes b(n); for (auto& c : b) c = uint8_t(r()); return b; }
static SkinFiles skin(Opt o = {}) {
    SkinFiles f; f.model = model(o);
    f.aura = words({1, 1}); f.aura.resize(88, 9);
    f.face = gim(64, 64); { const Bytes n = noise(64 * 64 * 4, 3); std::memcpy(&f.face[f.face.size() - n.size()], n.data(), n.size()); }   // (does not pack: many pieces)
    return f;
}

int main() {
    const SkinFiles good = skin();
    std::string why;
    CHECK(skin_net_check(good, model(), {1}, &why)); if (!why.empty()) std::printf("%s\n", why.c_str());

    {   // a whole skin through 10 % loss, byte for byte, and A learns that Z has it
        Line l; l.loss = 0.1;
        CHECK(l.a.pick(0, 14, &good));
        CHECK(l.z.state(A, 0) == SkinState::None);
        l.run(300);
        float p = 0;
        CHECK(l.z.state(A, 0, &p) == SkinState::Ready && p == 1.f && l.z.fighter(A, 0) == 14);
        SkinFiles f; CHECK(l.z.files(A, 0, &f)); CHECK(f.model == good.model && f.aura == good.aura && f.face == good.face);
        CHECK(l.z.state(A, 1) == SkinState::None && l.z.heard(A));
        CHECK(l.a.peer_has(Z, l.z.sha(A, 0)));
        CHECK(l.a.heard(Z) && l.a.state(Z, 0) == SkinState::None);
        l.a.pick(0, 0, nullptr); l.run(100);                       // the pick goes: the memory too
        CHECK(l.z.state(A, 0) == SkinState::None && l.z.held(A) == 0);
        l.a.pick(0, 14, &good); l.run(100); const Sha sha = l.z.sha(A, 0);
        l.t += 10000000; l.a.tick({}, l.t); l.z.tick({}, l.t);     // the line is dead for ten seconds: Z keeps the skin, A no longer counts on it (Z may have started anew)
        CHECK(l.z.state(A, 0) == SkinState::Ready && !l.a.peer_has(Z, sha));
        l.run(100); CHECK(l.a.peer_has(Z, sha));                   // back, through 10 % loss
        l.t += 31000000; l.z.tick({}, l.t);                        // A leaves the group
        CHECK(!l.z.heard(A) && l.z.held(A) == 0);
    }
    {   // both players pick the same skin, in different slots: both ready
        Line l; l.a.pick(0, 14, &good); l.z.pick(1, 14, &good); l.run(120);
        CHECK(l.z.state(A, 0) == SkinState::Ready && l.a.state(Z, 1) == SkinState::Ready && l.z.sha(A, 0) == l.a.sha(Z, 1));
    }
    {   // a second pick in the middle of a transfer: only the new one counts
        SkinFiles other = skin(); other.face = gim(32, 32);
        Line l; l.a.pick(0, 14, &good); l.run(2); CHECK(l.z.state(A, 0) == SkinState::Waiting);
        l.a.pick(0, 14, &other); l.run(100);
        SkinFiles f; CHECK(l.z.files(A, 0, &f) && f.face == other.face);
    }
    const auto fails = [&](const char* what, const SkinFiles& f, std::function<bool(Bytes&)> edit, int fighter = 14) {
        Line l; l.edit = std::move(edit); l.a.pick(0, fighter, &f); l.run(200);
        if (l.z.state(A, 0) != SkinState::Failed) { std::printf("not refused: %s (state %d)\n", what, int(l.z.state(A, 0))); g_bad++; }
        SkinFiles o; CHECK(!l.z.files(A, 0, &o)); CHECK(l.z.held(A) == 0); CHECK(!l.z.why(A, 0).empty()); CHECK(!l.a.peer_has(Z, l.z.sha(A, 0)));
    };
    const auto say = [](std::function<void(Bytes&)> f) { return [f](Bytes& b) { if (b[0] == 'S' && b[2] == 0) f(b); return true; }; };
    const auto w32 = [](Bytes& b, size_t o, uint32_t v) { std::memcpy(&b[o], &v, 4); };
    fails("bytes that do not fit the hash", good, [](Bytes& b) { if (b[0] == 'd') b.back() ^= 1; return true; });
    fails("raw size over the limit", good, say([&](Bytes& b) { w32(b, 36, uint32_t(kNetMaxRaw + 1)); }));
    fails("packed size over the limit", good, say([&](Bytes& b) { w32(b, 40, uint32_t(kNetMaxPacked + 1)); }));
    fails("no size", good, say([&](Bytes& b) { w32(b, 40, 0); }));
    fails("unpacks to more than it said", good, say([&](Bytes& b) { w32(b, 36, 1000); }));
    fails("unpacks to less than it said", good, say([&](Bytes& b) { uint32_t v; std::memcpy(&v, &b[36], 4); w32(b, 36, v + 1); }));
    fails("a fighter the disc does not have", good, nullptr, 77);
    { Opt o; o.index = 200; fails("a broken model", skin(o), nullptr); }
    { Opt o; o.travel = 9; fails("other travel", skin(o), nullptr); }
    { Opt o; o.other = 9; fails("other hits", skin(o), nullptr); }
    { SkinFiles f = good; f.aura.resize(50); fails("a cut aura", f, nullptr); }
    for (uint32_t n : {0u, 9u}) { SkinFiles f = good; f.aura = words({1, n}); f.aura.resize(8 + n * 80, 9); fails("an aura with a number of parts no pack may have", f, nullptr); }
    { SkinFiles f = good; f.face.resize(70); fails("a broken picture", f, nullptr); }
    { SkinFiles f = good; f.face.clear(); f.aura.clear(); Line l; l.a.pick(0, 14, &f); l.run(100); CHECK(l.z.state(A, 0) == SkinState::Ready); }   // both are optional

    {   // too big: not sent; endless pieces: memory stays under 4 MB
        SkinFiles f = good; f.face = noise(kNetMaxPacked + 1000, 1);
        Line l; CHECK(!l.a.pick(0, 14, &f)); l.run(30); CHECK(l.z.state(A, 0) == SkinState::None);
        f.face = noise(kNetMaxPacked - 60000, 1);
        Line m; CHECK(m.a.pick(0, 14, &f)); CHECK(m.a.pick(1, 14, &f)); m.run(400);
        CHECK(m.most > kNetMaxPacked && m.most <= 4u << 20);
        for (int i = 0; i < 1000; i++) { Bytes b{'d'}; b.resize(37 + 1024); b[33] = uint8_t(i); m.z.on_message(A, b.data(), b.size(), m.t); }
        CHECK(m.z.held(A) <= 4u << 20);
    }
    {   // noise and cut messages
        Line l; l.a.pick(0, 14, &good); std::mt19937 r(5); std::vector<Bytes> seen;
        l.edit = [&](Bytes& b) { seen.push_back(b); return true; }; l.run(40); l.edit = nullptr;
        for (int i = 0; i < 40000; i++) { Bytes b = seen[r() % seen.size()]; for (int k = r() % 4; k >= 0; k--) b[r() % b.size()] = uint8_t(r()); if (r() % 2) b.resize(r() % (b.size() + 1)); if (b.empty()) continue; Bytes c(b); l.z.on_message(A, c.data(), c.size(), l.t); if (i % 50 == 0) l.run(1); }
        CHECK(l.z.held(A) <= 4u << 20);
    }
    // ---- which skins a match uses ----
    struct Room {   // player 0 is the host
        struct P { SkinNet net; SkinMatch match{net}; bool gone = false; std::vector<Mac> group; };
        std::vector<std::unique_ptr<P>> p;
        std::deque<std::tuple<size_t, Mac, Bytes>> q;
        std::mt19937 rnd{11}; double loss = 0; int64_t t = 0; uint32_t nonce = 100;
        std::function<bool(size_t from, const Bytes&)> drop;
        static Mac mac(size_t i) { return {2, 0, 0, 0, 0, uint8_t(9 - i)}; }   // the host's address is the highest
        explicit Room(size_t n) {
            for (size_t i = 0; i < n; i++) {
                p.push_back(std::make_unique<P>());
                p[i]->net.retail = [](int f, Bytes* m, std::vector<int>* b) { if (f != 14) return false; *m = model(); *b = {1}; return true; };
                p[i]->net.sha256 = fake_sha;
                p[i]->net.send = [this, i](const Mac& to, Bytes b) { if (!drop || !drop(i, b)) q.emplace_back(i, to, std::move(b)); };
                for (size_t k = 0; k < n; k++) if (k != i) p[i]->group.push_back(mac(k));
            }
        }
        void run(int ticks) {
            for (int k = 0; k < ticks; k++) {
                t += 30000;
                for (size_t i = 0; i < p.size(); i++) if (!p[i]->gone) { p[i]->net.tick(p[i]->group, t); p[i]->match.tick(p[i]->group, t); }
                for (size_t n = q.size(); n; n--) {
                    const auto [from, to, b] = std::move(q.front()); q.pop_front();
                    for (size_t i = 0; i < p.size(); i++) {
                        if (i == from || p[i]->gone || (to != mac(i) && to[0] != 0xff) || std::uniform_real_distribution<>(0, 1)(rnd) < loss) continue;
                        p[i]->net.on_message(mac(from), b.data(), b.size(), t); p[i]->match.on_message(mac(from), b.data(), b.size(), t);
                    }
                }
            }
        }
        void begin(size_t i) { p[i]->match.begin(mac(i), int(i), nonce++, t); }
        std::string text(size_t i) { std::string s; if (!p[i]->match.decided()) return "?"; for (auto& e : p[i]->match.entries()) s += std::to_string(e.member) + (e.use ? "+" : "-"); return s; }
        bool all(const std::string& want) { bool ok = true; for (size_t i = 0; i < p.size(); i++) if (!p[i]->gone && text(i) != want) { std::printf("player %zu: '%s', not '%s'\n", i, text(i).c_str(), want.c_str()); ok = false; } return ok; }
    };
    {   // nobody has a skin: decided in a moment; and for the next match too
        Room r(3); for (size_t i = 0; i < 3; i++) r.begin(i); r.run(10); CHECK(r.all(""));
    }
    {   // the host has none, both others wear one (the same skin): used by all, in the same order, through loss, however late one comes
        Room r(3); r.loss = 0.2; r.p[1]->net.pick(0, 14, &good); r.p[2]->net.pick(0, 14, &good); r.begin(2); r.begin(1); r.run(40); CHECK(!r.p[1]->match.decided()); r.begin(0); r.run(300);
        CHECK(r.all("2+1+")); SkinFiles f; CHECK(r.p[0]->net.find(r.p[0]->match.entries()[0].sha, 14, &f) && f.model == good.model);
        // the next match: a player who is there early must not get the last answer
        r.loss = 0; r.p[2]->match.end(); r.p[2]->net.pick(0, 0, nullptr); r.begin(2); r.run(20); CHECK(r.text(2) == "?");
        r.begin(1); r.begin(0); r.run(100); CHECK(r.all("1+"));
    }
    {   // a skin that one player refuses, or that never arrives in time, is used by nobody
        Opt o; o.travel = 9; const SkinFiles bad = skin(o);
        Room r(3); r.p[1]->net.pick(0, 14, &bad); r.p[2]->net.pick(1, 14, &good); for (size_t i = 0; i < 3; i++) r.begin(i); r.run(200); CHECK(r.all("1-2+"));
        Room s(3); s.p[1]->net.pick(0, 14, &good); s.drop = [&](size_t from, const Bytes& b) { return from == 1 && b[0] == 'd'; };
        for (size_t i = 0; i < 3; i++) s.begin(i); s.run(500); CHECK(!s.p[0]->match.decided()); s.run(600); CHECK(s.all("1-"));
    }
    for (size_t who : {0, 2}) {   // a player whose disk got full after the last match, the host or another: that skin is used by nobody, and nobody waits for it
        Room r(3); r.p[1]->net.pick(0, 14, &good); for (size_t i = 0; i < 3; i++) r.begin(i); r.run(100); CHECK(r.all("1+"));
        r.run(110); r.p[who]->net.can_show(false); for (size_t i = 0; i < 3; i++) r.begin(i); r.run(60); CHECK(r.all("1-"));
        r.run(110); r.p[who]->net.can_show(true); for (size_t i = 0; i < 3; i++) r.begin(i); r.run(60); CHECK(r.all("1+"));
        Room f(3); f.p[who]->net.can_show(false); f.p[1]->net.pick(0, 14, &good); for (size_t i = 0; i < 3; i++) f.begin(i); f.run(100); CHECK(f.all("1-") && f.p[who]->net.held(Room::mac(1)) == 0);   // nor does it fetch one
    }
    {   // the one who sends leaves in the middle
        Room r(3); r.p[1]->net.pick(0, 14, &good); for (size_t i = 0; i < 3; i++) r.begin(i); r.run(2);
        r.p[1]->gone = true; r.p[0]->group = {Room::mac(2)}; r.p[2]->group = {Room::mac(0)}; r.run(300); CHECK(r.all(""));
        Room h(3); h.p[1]->net.pick(0, 14, &good); h.begin(1); h.begin(2); h.p[0]->gone = true; h.run(1400); CHECK(h.all(""));   // no host: nobody waits for good
    }
    {   // a skin that was checked for one fighter is never put on another, whoever says so
        Room r(2); r.p[1]->net.pick(0, 14, &good); r.begin(1); r.begin(0); r.run(100); CHECK(r.all("1+"));
        const Sha& sha = r.p[0]->match.entries()[0].sha; SkinFiles f;
        CHECK(r.p[0]->net.find(sha, 14, &f) && !r.p[0]->net.find(sha, 15, &f) && r.p[1]->net.find(sha, 14, &f) && !r.p[1]->net.find(sha, 15, &f));
        CHECK(r.p[0]->net.here(sha, 14) == SkinNet::Here::Yes && r.p[0]->net.here(sha, 15) == SkinNet::Here::No);
    }
    {   // four players with two each: six are used, every main first
        Room r(4); for (size_t i = 0; i < 4; i++) for (int s = 0; s < 2; s++) { SkinFiles f = good; f.aura[8] = uint8_t(i * 2 + size_t(s) + 1); r.p[i]->net.pick(s, 14, &f); }
        for (size_t i = 0; i < 4; i++) r.begin(i); r.run(400); CHECK(r.all("3+2+1+0+3+2+1-0-"));
    }
    {   // only the host's answer counts; noise
        Room r(2); r.p[1]->net.pick(0, 14, &good); r.begin(1); r.run(2);
        Bytes k{'k', 1, 0, 0, 0, 0, 0}; const uint32_t n = r.nonce - 1; std::memcpy(&k[2], &n, 4); r.p[1]->match.on_message({2, 0, 0, 0, 0, 77}, k.data(), k.size(), r.t); CHECK(!r.p[1]->match.decided());
        std::vector<Bytes> seen; r.drop = [&](size_t, const Bytes& b) { if (b[0] == 'q' || b[0] == 'k') seen.push_back(b); return false; }; r.begin(0); r.run(100); CHECK(r.all("1+")); r.drop = nullptr;
        for (int i = 0; i < 20000; i++) { Bytes b = seen[r.rnd() % seen.size()]; b[r.rnd() % b.size()] = uint8_t(r.rnd()); if (r.rnd() % 2) b.resize(r.rnd() % b.size()); if (b.empty()) continue; const size_t to = r.rnd() % 2; if (i % 100 == 0) r.begin(to); const Bytes c(b); r.p[to]->match.on_message(Room::mac(1 - to), c.data(), c.size(), r.t); }
    }
    {   // a match's files go 10 s after the other players, not in a slow setup or a short drop
        const int64_t s = 1000000; MatchGone g; int64_t t = 500 * s;
        CHECK(!g.left(t, false));                                                                  // the program just started
        for (int i = 0; i < 200; i++) CHECK(!g.left(t += s, true));                                // a setup of 200 s
        for (int i = 0; i < 10; i++) CHECK(!g.left(t += s, false));                                // gone for 10 s
        CHECK(!g.left(t += s, true)); CHECK(!g.left(t + 10 * s, false)); CHECK(g.left(t + 10 * s + 1, false));   // back: the clock starts again
        CHECK(g.left(t += 100 * s, false)); CHECK(!g.left(t += s, true));                           // the next match
    }
    std::printf(g_bad ? "skin_net: %d FAILED\n" : "skin_net: ok\n", g_bad);
    return g_bad != 0;
}

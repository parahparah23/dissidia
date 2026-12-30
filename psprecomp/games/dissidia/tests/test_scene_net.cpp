// Host test of scene_net.cpp: whose NT scenes a match uses, and what a received file must be.
// With arguments (a folder with the disc's files, a code, a .share file): opens a real one.
#include "../runtime/nt_scenes.h"
#include "../runtime/scene_net.h"
#include "skin_model_fixture.h"

#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <tuple>
#include <zlib.h>

using namespace dissidia_skins;
static int g_bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); g_bad++; } } while (0)
static Sha fake_sha(const Bytes& b) { Sha s{}; uint64_t h = 1469598103934665603ull; for (uint8_t c : b) { h ^= c; h *= 1099511628211ull; } std::memcpy(s.data(), &h, 8); return s; }

static Bytes delta(const Bytes& target, size_t source) {
    B ops{1}; put(ops, uint32_t(target.size())); ops.insert(ops.end(), target.begin(), target.end());
    uLongf n = compressBound(ops.size()); B z(n); compress(z.data(), &n, ops.data(), ops.size()); z.resize(n);
    B d{'N', 'P', 'D', '1'}; put(d, uint32_t(target.size())); put(d, uint32_t(source)); return cat({d, z});
}
static Bytes shots(uint32_t frames) {
    B b = words({0x4853544E, 1, 1100, frames});
    for (uint32_t i = 0; i < frames; i++) b = cat({b, floats({0, 0, 0, 0, 0, 1, 0, 1, 0, 20, 0})});
    return b;
}
static Bytes body(const Opt& o = {}, std::vector<std::string> nt = {"NT__900A"}, float travel = 1.f) { NtOpt x; x.first_name = "_900A"; x.nt = std::move(nt); x.nt_travel = travel; return model(o, x); }
static Bytes camera(float first = -1.f, const Opt& o = {}) { NtOpt x; x.first_name = "_010A"; x.first_other = first; return model(o, x); }
struct Build { int version = 24; uint32_t frames = 185, said = 185; Opt one, two; std::string kinds = "12rs"; size_t rig_more = 0, more = 0; std::vector<std::string> nt{"NT__900A"}; float nt_travel = 1.f; Bytes rig = camera(7.f); };
static Bytes heavy(Bytes m, size_t n) {   // n more bytes, in a block the game skips
    if (!n) return m;
    const uint32_t all = uint32_t(m.size() - 16 + n), size = uint32_t(n);
    std::memcpy(&m[20], &all, 4); m.resize(m.size() + n);
    const uint32_t h[4] = {15u | 16u << 16, size, 16, 16};
    std::memcpy(&m[m.size() - n], h, 16);
    const uint32_t body[2] = {0x80F1u, size - 16}; std::memcpy(&m[m.size() - n + 16], body, 8);
    return m;
}
static Bytes share(const Build& o = {}) {
    const Bytes disc = body({}, {}), first = heavy(body(o.one, o.nt, o.nt_travel), o.more);
    B b{'N', 'T', 'S', '1'}; put(b, uint16_t(o.version)); put(b, uint16_t(o.said)); b.push_back(uint8_t(o.kinds.size()));
    for (char k : o.kinds) {
        const Bytes t = k == 'r' ? o.rig : k == 's' ? shots(o.frames) : k == '1' ? first : body(o.two);
        const Bytes d = delta(t, k == 's' ? 0 : k == 'r' ? camera().size() : k == '1' ? disc.size() : disc.size() + first.size());
        b.push_back(uint8_t(k)); put(b, uint32_t(t.size() + (k == 'r' ? o.rig_more : 0))); put(b, uint32_t(d.size())); b = cat({b, d});
    }
    return b;
}
static bool disc(const std::string& a, Bytes* out) {
    if (a == "obj/p_sev200.objx") { *out = objx(1); return true; }
    if (a != "obj/p_sev200_1p.gmo" && a != "obj/p_sev200_2p.gmo" && a != "obj/d_sev200.gmo") return false;
    *out = a[4] == 'd' ? camera() : body({}, {}); return true;
}

struct Room {   // player 0 is the host
    struct P { SkinNet net{kSceneSlots}; SceneMatch match{net}; SceneMatch::Self self; bool old = false; std::vector<Mac> group; int loads = 0; };
    std::vector<std::unique_ptr<P>> p;
    std::deque<std::tuple<size_t, Mac, Bytes>> q;
    std::mt19937 rnd{11}; double loss = 0; int64_t t = 0; uint32_t nonce = 100; size_t pieces = 0;
    std::function<bool(size_t from, size_t to, const Bytes&)> drop;
    static Mac mac(size_t i) { return {2, 0, 0, 0, 0, uint8_t(9 - i)}; }
    explicit Room(size_t n) {
        for (size_t i = 0; i < n; i++) {
            p.push_back(std::make_unique<P>());
            P* x = p[i].get();
            x->self.mac = mac(i); x->self.member = int(i); x->self.on = true; x->self.version = 24;
            x->net.sha256 = fake_sha;
            x->net.check = [](int f, const SkinFiles& s, std::string* why) { SceneFiles o; return f == 14 && scene_share_open(s.model, "sev200", disc, &o, why); };
            x->net.own_already = [x](int f) { return f < 32 && (x->self.has >> f & 1u); };
            x->net.send = [this, i](const Mac& to, Bytes b) { pieces += b[0] == 'd'; q.emplace_back(i, to, std::move(b)); };
            x->match.load = [x](int f, Bytes* s) { x->loads++; if (f != 14) return false; *s = share(); return true; };
            for (size_t k = 0; k < n; k++) if (k != i) x->group.push_back(mac(k));
        }
    }
    void run(int ticks) {
        for (int k = 0; k < ticks; k++) {
            t += 30000;
            for (auto& x : p) if (!x->old) { x->net.tick(x->group, t); x->match.tick(x->group, t); }
            for (size_t n = q.size(); n; n--) {
                const auto [from, to, b] = std::move(q.front()); q.pop_front();
                for (size_t i = 0; i < p.size(); i++) {
                    if (i == from || p[i]->old || (to != mac(i) && to[0] != 0xff) || (drop && drop(from, i, b)) || std::uniform_real_distribution<>(0, 1)(rnd) < loss) continue;
                    p[i]->net.on_message(mac(from), b.data(), b.size(), t); p[i]->match.on_message(mac(from), b.data(), b.size(), t);
                }
            }
        }
    }
    void begin(size_t i) { p[i]->self.nonce = nonce++; p[i]->match.begin(p[i]->self, t); }
    void start() { for (size_t i = 0; i < p.size(); i++) begin(i); }
    std::string text(size_t i) { std::string s; if (!p[i]->match.decided()) return "?"; for (auto& e : p[i]->match.entries()) s += std::to_string(e.fighter) + (e.use ? "+" + std::to_string(e.frames) + "/" + std::to_string(e.costumes) : "-") + " "; return s; }
    bool all(const std::string& want) { bool ok = true; for (size_t i = 0; i < p.size(); i++) if (!p[i]->old && text(i) != want) { std::printf("player %zu: '%s', not '%s'\n", i, text(i).c_str(), want.c_str()); ok = false; } return ok; }
};
constexpr uint32_t F14 = 1u << 14;

int main(int argc, char** argv) {
    if (argc == 4) {
        const auto all = [](const std::string& f, Bytes* o) { std::ifstream s(f, std::ios::binary); o->assign(std::istreambuf_iterator<char>(s), {}); return !o->empty(); };
        Bytes b; SceneFiles o; std::string why;
        const bool ok = all(argv[3], &b) && scene_share_open(b, argv[2], [&](const std::string& a, Bytes* out) { return all(std::string(argv[1]) + "/" + a, out); }, &o, &why);
        std::printf("%s: %s%s, version %d, %d frames, costumes %X\n", argv[2], ok ? "ok" : "REFUSED: ", why.c_str(), o.version, o.frames, o.costumes);
        return !ok;
    }
    std::string why; SceneFiles o;
    CHECK(scene_share_open(share(), "sev200", disc, &o, &why)); if (!why.empty()) std::printf("%s\n", why.c_str());
    CHECK(o.models.size() == 2 && o.models["obj/p_sev200_1p.gmo"] == body() && o.costumes == 6 && o.frames == 185 && o.version == 24 && o.rig == camera(7.f) && o.shots == shots(185));
    const auto bad = [&](const char* what, const Bytes& b, const char* code = "sev200") { std::string w; SceneFiles f; if (scene_share_open(b, code, disc, &f, &w) || w.empty()) { std::printf("not refused: %s\n", what); g_bad++; } };
    bad("a fighter the disc has not", share(), "sev999");
    { Build b; b.more = 3500000; std::string w; SceneFiles f; CHECK(scene_share_open(share(b), "sev200", disc, &f, &w)); if (!w.empty()) std::printf("over 3 MB: %s\n", w.c_str());   // Onion Knight's, Kuja's
      b.more = 7000000; bad("over 6 MB", share(b)); }
    { Build b; b.one.travel = 9; bad("other travel", share(b)); }
    { Build b; b.nt = {"NT__1"}; bad("a move of the fight", share(b)); b.nt = {"_900B"}; bad("another motion", share(b)); b.nt = {"NT__902A"}; bad("a scene the disc has not", share(b)); b.nt = {"NT__900A", "NT__900A"}; bad("a scene twice", share(b)); }
    { Build b; b.nt_travel = 9; bad("a scene that goes somewhere else", share(b)); }
    { Build b; Opt all; all.other = 9; b.rig = camera(7.f, all); bad("another camera of the fight", share(b)); all = {}; all.frames = 30; b.rig = camera(-1.f, all); bad("a longer camera of the fight", share(b)); }
    { Build b; b.two.other = 9; bad("other hits", share(b)); }
    { Build b; b.two.index = 200; bad("a broken model", share(b)); }
    { Build b; b.kinds = "rs"; bad("no model", share(b)); b.kinds = "12s"; bad("no camera", share(b)); b.kinds = "12r"; bad("no shots", share(b)); b.kinds = "112rs"; bad("a costume twice", share(b)); b.kinds = "13rs"; bad("a costume the disc has not", share(b)); }
    { Build b; b.said = 100; bad("another length than it says", share(b)); b.said = b.frames = 601; bad("too long", share(b)); }
    { Build b; b.rig_more = 4; bad("a camera file bigger than the disc's", share(b)); }
    { const Bytes g = share(); std::mt19937 r(3); for (size_t n = 0; n < g.size(); n += 1 + g.size() / 97) bad("cut", Bytes(g.begin(), g.begin() + std::ptrdiff_t(n))); for (int i = 0; i < 3000; i++) { Bytes b = g; b[r() % b.size()] = uint8_t(r()); SceneFiles f; scene_share_open(b, "sev200", disc, &f, &why); } }

    {   // nobody has any; then the guest has them for the host's fighter, and for his own
        Room r(2); r.p[0]->self.picks = {14, 0}; r.start(); r.run(20); CHECK(r.all(""));
        for (int pick : {0, 1}) for (int owner : {0, 1}) {
            Room s(2); s.loss = 0.1; s.p[size_t(pick)]->self.picks = {14, 0}; s.p[size_t(1 - pick)]->self.picks = {3, 5}; s.p[size_t(owner)]->self.has = F14; s.start(); s.run(120); CHECK(s.all("14+185/6 "));
            SkinFiles f; CHECK(s.p[size_t(1 - owner)]->net.find(s.p[0]->match.entries()[0].sha, 14, &f) && f.model == share());
            s.run(40); const size_t sent = s.pieces; s.start(); s.run(40); CHECK(s.all("14+185/6 ") && s.pieces == sent);   // the rematch sends nothing again
            s.p[size_t(pick)]->self.picks = {3, 0}; s.start(); s.run(40); CHECK(s.all(""));                                      // the next fight has another fighter
        }
    }
    {   // both have them: nothing is sent. Two versions, one whose model of the fighter is another mod's: nobody uses them
        Room r(2); r.p[0]->self.picks = r.p[1]->self.picks = {14, 0}; r.p[0]->self.has = r.p[1]->self.has = F14; r.start(); r.run(40); CHECK(r.all("14+185/6 ") && r.pieces == 0);
        r.p[1]->self.version = 25; r.start(); r.run(40); CHECK(r.all("") && r.pieces == 0);
        r.p[1]->self.version = 24; r.p[1]->self.on = false; r.start(); r.run(40); CHECK(r.all("14+185/6 "));   // one owner with the setting on is enough
        r.p[0]->self.on = false; r.start(); r.run(40); CHECK(r.all(""));
        for (size_t off : {0, 1}) for (size_t owner : {0, 1}) { Room o(2); o.p[0]->self.picks = {14, 0}; o.p[owner]->self.has = F14; o.p[off]->self.on = false; o.start(); o.run(120); CHECK(o.all(off == owner ? "" : "14+185/6 ") && (off != owner || o.pieces == 0)); }   // an owner with it off brings nothing
        Room b(3); b.p[0]->self.picks = {14, 0}; b.p[0]->self.has = F14; b.p[2]->self.blocked = F14; b.start(); b.run(40); CHECK(b.all("") && b.pieces == 0);
    }
    {   // one of three can't take it (its checks fail); one gets no piece in time; a file that is gone
        Room r(3); r.p[1]->self.picks = {14, 0}; r.p[1]->self.has = F14; r.p[2]->net.check = [](int, const SkinFiles&, std::string* w) { *w = "no"; return false; }; r.start(); r.run(60); CHECK(r.all("14- "));
        Room s(3); s.p[1]->self.picks = {14, 0}; s.p[1]->self.has = F14; s.drop = [](size_t, size_t to, const Bytes& b) { return to == 2 && b[0] == 'd'; }; s.start(); s.run(900); CHECK(s.text(0) == "?"); s.run(200); CHECK(s.all("14- "));
        Room g(2); g.p[0]->self.picks = {15, 0}; g.p[0]->self.has = 1u << 15; g.start(); g.run(40); CHECK(g.all("") && g.p[0]->loads < 3);
    }
    {   // an older build in the match, as guest and as host: 3 s, then 012's scenes. A slow one that has been heard is waited for
        for (size_t who : {0, 1}) { Room r(3); r.p[2]->self.picks = {14, 0}; r.p[2]->self.has = F14; r.p[who]->old = true; r.start(); r.run(90); CHECK(r.text(2) == "?"); r.run(130); CHECK(r.all("")); }
        Room r(2); r.p[0]->self.picks = {14, 0}; r.p[0]->self.has = F14; r.run(40); r.begin(0); r.run(400); CHECK(r.text(0) == "?"); r.begin(1); r.run(60); CHECK(r.all("14+185/6 "));
        Room h(2); h.p[0]->self.picks = {14, 0}; h.p[0]->self.has = F14; h.run(40); h.begin(1); h.run(60); h.begin(0); h.run(60); CHECK(h.all("14+185/6 "));
    }
    {   // the host comes 4 s after the guests: they wait for him, and he doesn't wait for one that gave up (PSPRECOMP_NT_SCENES_QUIET_OLD=1 fails here)
        for (uint32_t has : {0u, F14}) { Room r(3); r.p[1]->self.picks = {14, 0}; r.p[1]->self.has = has; r.run(40); r.begin(1); r.run(133); r.begin(2); r.begin(0); r.run(60); CHECK(r.all(has ? "14+185/6 " : "")); }
    }
    {   // a fighter who comes back after a match without him: the guest dropped the file and must have it again before the host says yes
        for (double loss : {0., 0.2}) { Room r(2); r.loss = loss; r.p[0]->self.has = F14;
            for (int i = 0; i < 6; i++) { r.p[0]->self.picks = {i % 2 ? 3 : 14, 0}; r.start(); for (int k = 0; k < 300 && !r.p[1]->match.decided(); k++) r.run(1);
                SkinFiles f; CHECK(r.p[1]->match.decided() && (i % 2 || (r.p[1]->match.entries().size() == 1 && r.p[1]->net.find(r.p[1]->match.entries()[0].sha, 14, &f)))); r.run(50); CHECK(r.all(i % 2 ? "" : "14+185/6 ")); } }
    }
    {   // the host's answers are lost for 6 s after the guest has heard him: the guest waits, both do the same
        Room r(3); r.p[0]->self.picks = {14, 0}; r.p[0]->self.has = F14; r.drop = [&](size_t from, size_t to, const Bytes& b) { return (to == 2 && b[0] == 'd' && r.t < 4000000) || (from == 0 && to == 1 && r.t > 3500000 && r.t < 9500000); };
        r.start(); r.run(280); CHECK(r.p[0]->match.decided() && r.text(1) == "?"); r.run(80); CHECK(r.all("14+185/6 ") && r.p[0]->loads < 4);
    }
    {   // the guest never hears the host: it gives up, and the host, which hears that, does too
        Room r(2); r.p[0]->self.picks = {14, 0}; r.p[1]->self.has = F14; r.drop = [&](size_t from, size_t, const Bytes&) { return from == 0 && r.t < 4500000; }; r.start(); r.run(1200); CHECK(r.all(""));
    }
    {   // noise
        Room r(2); r.p[0]->self.picks = {14, 0}; r.p[1]->self.has = F14; std::vector<Bytes> seen; r.drop = [&](size_t, size_t, const Bytes& b) { seen.push_back(b); return false; }; r.start(); r.run(60); CHECK(r.all("14+185/6 ")); r.drop = nullptr;
        for (int i = 0; i < 20000; i++) { Bytes b = seen[r.rnd() % seen.size()]; b[r.rnd() % b.size()] = uint8_t(r.rnd()); if (r.rnd() % 2) b.resize(r.rnd() % b.size()); if (b.empty()) continue; const size_t to = r.rnd() % 2; if (i % 200 == 0) { r.begin(to); r.run(1); } const Bytes c(b); r.p[to]->net.on_message(Room::mac(1 - to), c.data(), c.size(), r.t); r.p[to]->match.on_message(Room::mac(1 - to), c.data(), c.size(), r.t); }
    }
    std::printf(g_bad ? "scene_net: %d FAILED\n" : "scene_net: ok\n", g_bad);
    return g_bad != 0;
}

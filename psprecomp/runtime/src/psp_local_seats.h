// Which local player (0..3) each controller belongs to when several people play on one PC (psp_event_loop.cpp). A controller keeps its player
// for as long as the number of players stays the same, over any number of battles: one that disconnects leaves its player without a controller
// and moves nobody else, and it gets the same player back when it returns.
// Or the players chose their places themselves (assign, the join screen): then nothing is dealt. A controller that went away gets its place back
// when it returns; where two of the same make are away nobody can tell them apart, so each waits for a button of it, the lowest place first.
#pragma once
#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <vector>

struct PspLocalSeats {
    struct Pad { int id; std::string guid, serial; bool pressed; };   // pressed: a button of it is down now
    int n = 0;                                                        // the number of players the seats were dealt for
    std::string p1;                                                   // Player 1 Controller: "" any, "keyboard", else a controller's GUID
    std::array<int, 4> id{-1, -1, -1, -1};
    std::array<std::string, 4> guid, serial;                          // whose seat it is, kept while the controller is away
    std::set<int> spare;                                              // controllers beyond the number of players
    static constexpr int kKeyboard = -2;                              // id of a place that plays on the keyboard (joined only)
    bool joined = false;                                              // the players took their places on the join screen

    void assign(const std::vector<Pad>& who) {                        // places 0, 1, ..; none = dealt automatically again
        joined = !who.empty(); n = joined ? static_cast<int>(std::min<size_t>(who.size(), 4)) : 0; id.fill(-1); guid.fill({}); serial.fill({}); spare.clear();
        for (int s = 0; s < n; s++) take(s, who[size_t(s)]);
    }
    unsigned missing() const { unsigned m = 0; for (int s = 0; s < n; s++) if (id[size_t(s)] == -1) m |= 1u << s; return m; }   // places without a controller

    int seat_of(int pad) const { for (int s = 0; s < 4; s++) if (id[size_t(s)] == pad) return s; return -1; }

    // `pads`: the controllers that count, in the order they were connected. True when a seat changed.
    bool update(int players, const std::string& p1_choice, const std::vector<Pad>& pads) {
        const std::array<int, 4> before = id;
        if (joined) {
            for (int& s : id) if (s >= 0 && std::none_of(pads.begin(), pads.end(), [&](const Pad& p) { return p.id == s; })) s = -1;
            for (const Pad& p : pads) {
                if (seat_of(p.id) >= 0) continue;
                const int s = claim(p);
                if (s >= 0) { take(s, p); spare.erase(p.id); } else spare.insert(p.id);
            }
        } else if (players != n || p1_choice != p1) deal(players, p1_choice, pads);
        else {
            for (int& s : id) if (s >= 0 && std::none_of(pads.begin(), pads.end(), [&](const Pad& p) { return p.id == s; })) s = -1;
            for (const Pad& p : pads) {
                if (seat_of(p.id) >= 0 || (spare.count(p.id) && !p.pressed)) continue;   // a spare one waits until somebody presses a button of it
                const int s = seat_for(p);
                if (s >= 0) { take(s, p); spare.erase(p.id); } else spare.insert(p.id);
            }
        }
        return id != before;
    }

private:
    bool open(int s, const Pad& p) const { return s < n && id[size_t(s)] < 0 && (s > 0 || p1.empty() || p1 == p.guid); }
    void take(int s, const Pad& p) { id[size_t(s)] = p.id; guid[size_t(s)] = p.guid; serial[size_t(s)] = p.serial; }
    int claim(const Pad& p) const {   // joined: the free place this controller gets now, -1 = none (yet)
        int same = -1, count = 0, any = -1;
        for (int s = n - 1; s >= 0; s--) if (id[size_t(s)] == -1) {
            any = s; if (guid[size_t(s)] != p.guid) continue;
            if (p.serial.size() && serial[size_t(s)] == p.serial) return s;
            same = s; count++;
        }
        if (p.pressed) return same >= 0 ? same : any;
        return count == 1 && !spare.count(p.id) ? same : -1;   // it just came back, and nobody else can be meant
    }
    int seat_for(const Pad& p) const {
        if (p1.size() && p1 == p.guid && open(0, p)) return 0;
        for (int s = 0; s < n; s++) if (open(s, p) && p.serial.size() && guid[size_t(s)] == p.guid && serial[size_t(s)] == p.serial) return s;
        for (int s = 0; s < n; s++) if (open(s, p) && guid[size_t(s)] == p.guid) return s;   // the same model: the one that was here
        for (int s = 1; s < n; s++) if (open(s, p)) return s;
        return open(0, p) ? 0 : -1;   // player 1 has the keyboard too: last
    }
    void deal(int players, const std::string& p1_choice, std::vector<Pad> pads) {
        const auto rank = [&](const Pad& p) { const int s = seat_of(p.id); return s < 0 ? 4 : s; };
        std::stable_sort(pads.begin(), pads.end(), [&](const Pad& a, const Pad& b) { return rank(a) < rank(b); });   // who had a seat keeps the order
        n = players; p1 = p1_choice; id.fill(-1); guid.fill({}); serial.fill({}); spare.clear();
        int s = 1;
        if (p1.empty()) s = static_cast<int>(pads.size()) < n ? 1 : 0;   // too few controllers: player 1 is on the keyboard
        else if (p1 != "keyboard") {
            const auto it = std::find_if(pads.begin(), pads.end(), [&](const Pad& p) { return p.guid == p1; });
            if (it != pads.end()) { take(0, *it); pads.erase(it); }
        }
        for (const Pad& p : pads) { if (s < n) take(s++, p); else spare.insert(p.id); }
    }
};

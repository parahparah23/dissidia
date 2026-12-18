// games/dissidia/runtime/tagteam_teams.h - the tag team code's ONE team model (2 Dec, branch ffa-nteams, user: "we should be able to set an arbitrary amount of 'teams'").
//
// N players (at most kMaxPlayers, sized for growth; the stage holds 3-4 today), each with a team id. Team count is free: Free-for-all = every player its own team, team
// modes = several players on one team. Every decision of the Free-for-all code (enemy or ally, is the match decided, who won, whose reserve, which row a result belongs
// to) asks this model; the game's own two sides (the retail record / reserve tables, the slot words) are only fed what retail needs and decide nothing.
//
// Player index = the Free-for-all's player number: 0 = you (P1), 1 = P2, 2 = P3, 3 = P4, 4.. = further players.
// Assignment text (PSPRECOMP_TAGTEAM_TEAMS, or the set-up's own): "0,1,2,3" (FFA of four), "0,0,1,1" (2 v 2), "0,1,1" (you against two who play together)...
// The ids are only labels (renumbered 0.. by first appearance); at least two different teams are needed.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>

constexpr int kMaxPlayers = 16;   // (15 Dec, #232 phase 3: seats beyond the stage, waiting to rotate in)

struct TeamModel {
    int n = 0;                    // players in the battle
    int team[kMaxPlayers] = {};   // team of each player, dense 0 .. nteams-1
    int nteams = 0;
    bool custom = false;          // an assignment was given (else: the mode's default)

    // the default of the Free-for-all: every player is his own team
    static TeamModel ffa(int players) {
        TeamModel m; m.n = players < 0 ? 0 : (players > kMaxPlayers ? kMaxPlayers : players);
        for (int i = 0; i < m.n; i++) m.team[i] = i;
        m.nteams = m.n; return m;
    }
    // parse "a,b,c,..." (separators , ; space or /): needs at least `players` entries (extra ones are ignored), two different teams; false = unusable (out is the default then)
    static bool parse(const char* s, int players, TeamModel& out) {
        out = ffa(players);
        if (!s || !*s || out.n < 2) return false;
        int raw[kMaxPlayers]; int cnt = 0; const char* p = s;
        while (*p && cnt < kMaxPlayers) {
            while (*p == ',' || *p == ';' || *p == ' ' || *p == '/') p++;
            if (!*p) break;
            char* end = nullptr; const long v = std::strtol(p, &end, 10);
            if (end == p) return false;   // not a number
            raw[cnt++] = static_cast<int>(v); p = end;
        }
        if (cnt < out.n) return false;
        TeamModel m; m.n = out.n; m.custom = true;
        int labels[kMaxPlayers]; int nl = 0;
        for (int i = 0; i < m.n; i++) {
            int t = -1; for (int k = 0; k < nl; k++) if (labels[k] == raw[i]) t = k;
            if (t < 0) { labels[nl] = raw[i]; t = nl++; }
            m.team[i] = t;
        }
        m.nteams = nl;
        if (m.nteams < 2) return false;
        out = m; return true;
    }
    // a player outside the model (unknown fighter, p < 0 or >= n) is his own team: a foe of everybody
    int team_of(int p) const { return p >= 0 && p < n ? team[p] : -1 - (p < 0 ? 0 : p); }
    bool same(int a, int b) const { return a >= 0 && b >= 0 && a < n && b < n && team[a] == team[b]; }
    int members(int t) const { int c = 0; for (int i = 0; i < n; i++) if (team[i] == t) c++; return c; }
    std::string str() const { std::string r; for (int i = 0; i < n; i++) { if (i) r += ","; r += std::to_string(team[i]); } return r; }
};

// ---- the synced online layout (3 Dec, branch lobby-rework) ----
// The host's team layout of an online Free-for-all travels as ONE byte: 2 bits of team id for each of the four seats (seat = the model's player index online = the fighter's
// game side + position: 0 / 1 = the slot fighters of side 0 / 1, 2 / 3 = the extras of side 0 / 1). 0 = no layout (the default: every seat his own team); the byte is
// carried in the host's beacon (lobby byte 7, so every member's lobby shows it) and in the host's roster message (the battle's, lock-step: every machine builds the
// same TeamModel from the same byte).
inline uint8_t teams_pack(const int* team, int n) {   // team ids 0..3 of the first four seats; an all-default layout (0,1,2,3) packs to 0
    uint8_t b = 0; for (int i = 0; i < 4; i++) b = static_cast<uint8_t>(b | ((i < n ? (team[i] & 3) : i) << (2 * i)));
    return b == 0xE4 ? 0 : b;
}
inline int teams_unpack_one(uint8_t b, int seat) { return b == 0 ? seat : (b >> (2 * seat)) & 3; }
// "0,0,1,1" text of the first n seats of a packed byte, for TeamModel::parse
inline std::string teams_text(uint8_t b, int n) { std::string r; for (int i = 0; i < n && i < 4; i++) { if (i) r += ","; r += std::to_string(teams_unpack_one(b, i)); } return r; }
// is the packed layout usable for n seats (at least two different teams among them)?
inline bool teams_usable(uint8_t b, int n) { if (b == 0 || n < 2) return false; bool seen[4] = {}; int k = 0; for (int i = 0; i < n && i < 4; i++) { const int t = teams_unpack_one(b, i); if (!seen[t]) { seen[t] = true; k++; } } return k >= 2; }

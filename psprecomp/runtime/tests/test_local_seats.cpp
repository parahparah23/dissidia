// psp_local_seats.h: who has which controller with 2 to 4 people on one PC.
#include "../src/psp_local_seats.h"
#include <cstdio>
static int g_bad = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); g_bad++; } } while (0)
using S = PspLocalSeats; using A = std::array<int, 4>;
static S::Pad pad(int id, const char* guid = "x", const char* serial = "", bool pressed = false) { return {id, guid, serial, pressed}; }
int main() {
    { S s; s.update(4, "", {pad(0), pad(1), pad(2), pad(3)}); CHECK((s.id == A{0, 1, 2, 3}));
      CHECK(s.update(4, "", {pad(0), pad(2), pad(3)})); CHECK((s.id == A{0, -1, 2, 3}));          // player 2's goes: nobody else moves
      s.update(4, "", {pad(0), pad(2), pad(3), pad(4)}); CHECK((s.id == A{0, 4, 2, 3}));            // back with a new id: player 2 again
      s.update(4, "", {pad(2), pad(3), pad(4)}); CHECK((s.id == A{-1, 4, 2, 3}));                   // player 1's: the keyboard is still there
      s.update(4, "", {pad(2), pad(3), pad(4), pad(5)}); CHECK((s.id == A{5, 4, 2, 3}));
      CHECK(!s.update(4, "", {pad(2), pad(3), pad(4), pad(5)})); }
    { S s; s.update(3, "", {pad(0), pad(1)}); CHECK((s.id == A{-1, 0, 1, -1}));                     // one too few: player 1 on the keyboard
      s.update(3, "", {pad(0), pad(1), pad(2)}); CHECK((s.id == A{2, 0, 1, -1})); }                 // a third one is player 1's, nobody moves
    { S s; s.update(4, "", {pad(0)}); CHECK((s.id == A{-1, 0, -1, -1}));
      s.update(4, "", {pad(0), pad(1)}); CHECK((s.id == A{-1, 0, 1, -1})); }                        // players 3 and 4 before player 1
    { S s; s.update(3, "", {pad(0, "a", "1"), pad(1, "a", "2"), pad(2, "b")});                      // two go at once and return the other way round
      s.update(3, "", {pad(2, "b")}); s.update(3, "", {pad(2, "b"), pad(3, "a", "2"), pad(4, "a", "1")}); CHECK((s.id == A{4, 3, 2, -1})); }
    { S s; s.update(3, "", {pad(0, "a"), pad(1, "b"), pad(2, "c")}); s.update(3, "", {pad(0, "a")});
      s.update(3, "", {pad(0, "a"), pad(3, "c")}); CHECK((s.id == A{0, -1, 3, -1})); }              // by model
    { S s; s.update(2, "", {pad(0), pad(1), pad(2)}); CHECK((s.id == A{0, 1, -1, -1})); CHECK(s.seat_of(2) < 0);
      s.update(2, "", {pad(0), pad(2)}); CHECK((s.id == A{0, -1, -1, -1}));                         // a spare one lying there does not take the seat ...
      s.update(2, "", {pad(0), pad(2, "x", "", true)}); CHECK((s.id == A{0, 2, -1, -1})); }          // ... until it is used
    { S s; s.update(3, "keyboard", {pad(0), pad(1), pad(2)}); CHECK((s.id == A{-1, 0, 1, -1}));
      s.update(3, "b", {pad(0), pad(1), pad(2, "b")}); CHECK((s.id == A{2, 0, 1, -1}));             // named: player 1's, also with too few of them
      s.update(4, "b", {pad(0), pad(1), pad(2, "b")}); CHECK((s.id == A{2, 0, 1, -1}));
      s.update(4, "b", {pad(0), pad(1)}); s.update(4, "b", {pad(0), pad(1), pad(5)}); CHECK((s.id == A{-1, 0, 1, 5}));
      s.update(4, "b", {pad(0), pad(1), pad(5), pad(6, "b")}); CHECK((s.id == A{6, 0, 1, 5})); }
    { S s; s.update(4, "", {pad(0), pad(1), pad(2), pad(3)}); s.update(4, "", {pad(0), pad(2), pad(3)}); s.update(4, "", {pad(0), pad(2), pad(3), pad(4)});
      s.update(2, "", {pad(0), pad(2), pad(3), pad(4)}); CHECK((s.id == A{0, 4, -1, -1})); }        // fewer players: 1 and 2 stay 1 and 2
    std::printf(g_bad ? "%d failed\n" : "local seats: all passed\n", g_bad);
    return g_bad != 0;
}

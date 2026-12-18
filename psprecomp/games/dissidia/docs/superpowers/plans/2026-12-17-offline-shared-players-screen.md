# Offline Tag Team uses the online players screen: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Every offline Tag Team mode (Team 1 vs 1, 2 vs 2, 3 vs 3, Free-for-all) opens the same players screen the online flow uses. It runs the same code, so a change to the online screen changes the offline one too. Retail Party Select and the old offline Free-for-all screen are no longer used.

**Architecture:** The online players screen (`tagteam_menu.cpp` `ffao_*`: rows, party panel, job drawer, CPU edits, team pills, Battle Lobby) is fed by `ffao_rows()`. That function reads `dissidia_tagteam_lobby_roster()`, which offline already returns one row (this copy, from `g_me`: picks, jobs, team, icon). The lobby is already editable offline (`lobby_sp()`). What is online-only is the HOST: three things tied to the retail Group Battle setup screen running underneath. (1) The frame clock (`ps` / `setup` / `list`). (2) The human's pick, which is the setup screen's own Cross on his row, opening Player Select. (3) The start: the host's go, then Enter Battle. This plan cuts the screen's per-frame body out of the online tick into one function behind a small host interface. It adds an offline host, which reuses the offline Free-for-all machinery that already exists: the screen drawn over the Battle Mode list, Player Select trips through Quick Battle (1-on-1) (`QB_PICK`), and the direct start through Quick Battle (Party) state 16 -> 28 (`QB_START`).

**Tech Stack:** C++17 game module `games/dissidia/runtime/` (no game code in `runtime/src`); harness `tools/tagteam_test.py` single-copy `sp_*` checks.

**Spec:** the user's device-test message of 17 Dec, item A, verbatim: "offline brings me to retail group battle team picker in every mode other than FFA. FFA still uses the old FFA menu. the online menu should work for offline, it should share code so updates to the online one automatically changes the offline one". There is no separate spec doc; rulings made against this line are provisional.

## Global Constraints

- Branch `rbqa-fixes-1211`. Commit and push after each task. No PRs, no main, no merges of other branches.
- Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. No model ids in code or commits.
- Every behaviour change has an `_OLD` env opt-out and a `tagteam_test.py` check that FAILS with the opt-out set. The opt-out for this plan is `PSPRECOMP_TAGTEAM_SPSHARED_OLD=1`: the whole old offline flow (Party Select for team modes, `ffa_screen` for Free-for-all).
- No game-specific code in `runtime/src`.
- Tests: niced, `PSPRECOMP_CLOUD=0`, in the background, at most 8 game copies on this host. Never rebuild a build dir a running test uses (`work_oppi` / `work_rel1211`, switch between them).
- The online flow must not change. The online regression set (g10 list + `mp_team1v1*`) stays green after every task.

## Review Focus

1. Back from a battle offline: the players screen must come back with the same rows, picks and jobs (today's `QB_RETURN` path), not Party Select and not the Mode Select.
2. Circle on the offline players screen leaves to the Mode Select. It must not open retail's "disconnect" dialog or any online-only prompt.
3. Offline Team 1 vs 1: P1 against one CPU row, with the teams fixed (`team_locked()`). P1's tag-ins come in on a KO, as online.
4. The Player Select trip for a 3RD-5TH pick or a tag-in returns to the same row and field it left from (`g_hop_slot` / `g_hop_field` today index the old FFA screen's slots).
5. Online-only rows and texts never show offline: the READY button, other members' rows, "waiting for the host", the room page, the overflow banner.

---

### Task 1: Spike: the offline team battle from the players screen's rows

The single real unknown. Offline Free-for-all already starts from records: `ffa_fill_party` writes the party from `dissidia_tagteam_ffa_p1_get` and the CPU slots `g_ffa_cfg[3]`. Offline team modes today start from what Party Select leaves: Party A (`P + 0x7C10`), the CPU party (`P + 0x7D4C`), the lineup (`P + 0x82F8`), and the Tournament screen's CPU rows (`sp_draw`, `ffa_prefill`). `fb_write_2v2` already writes these records by hand. Find out which records give a 2 vs 2 with P1 + one CPU teammate against two CPUs, with P1's picks 1-5 and each CPU row's fighters and jobs.

**Files:** none committed except a ledger note. Scratch runs only.

- [ ] **Step 1:** Run `sp_ffa_then_2v2` (it uses `fb_write_2v2`) with `PSPRECOMP_TAGTEAM_LOG=1`. Read which `[LOBBY]` / `[TTREC]` / slot lines show where each fighter came from (Party A member vs CPU party vs Tournament CPU row).
- [ ] **Step 2:** Pick one of two routes and write a ledger `Ruling:` line. (a) Team modes start through the same Free-for-all record path, with lobby mode 3 + teamplay + preset (the online Teams mode's own representation: `dissidia_tagteam_lobby_preset()` is already `mode 3 && teamplay`). (b) Team modes keep the Tournament path, with the records written from the rows (`fb_write_2v2` made general). Prefer (a): online Team P vs P already runs as mode 3 + preset, so the offline battle then matches the online one. Take (b) only if the offline battle side cannot build teams from mode 3 offline (for example `lobby_ffa_slots` caps at 3 CPU slots / 4 seats). Record the cap found.
- [ ] **Step 3:** Ledger the route, the records written, and the seat cap offline.

### Task 2: Cut the players screen's frame out of the online tick

**Files:**
- Modify: `runtime/tagteam_menu.cpp` (the online tick around `ffao_rows(rows, L, &humans)`, ~3600-3861)
- Test: `tools/tagteam_test.py` (no new check; the online set is the test)

**Interfaces:**
- Produces:
  ```
  struct PsHost {                       // what hosts the players screen this frame
      bool online;                      // true: the Group Battle setup screen (today's code)
      bool ready;                       // the screen may take input (online: list)
      bool started;                     // the battle start is under way (online: g_ffao_started)
      void (*pick)(int row, int field); // the human's own Player Select for a field (1 MAIN, 2 TAG-IN, 7..9 3RD..5TH)
      void (*done)();                   // the host's DONE after the Battle Lobby
      void (*back)();                   // Circle with no panel open
  };
  void ps_frame(const PsHost& h, uint32_t pressed);   // draw + input + events of the players screen
  ```
- `ps_frame` holds everything from `FfaoRow rows[16]; ... ffao_rows(...)` to `ffao_draw(...)`. The online tick keeps the clocks, go / armed, back-from-battle, and the `ffao_off` exits, then builds `PsHost{online=true, ...}` and calls `ps_frame`.

- [ ] **Step 1:** Move the body into `ps_frame`. Replace the three host-specific spots inside it with calls through `PsHost`: the Cross on the human's own MAIN / TAG-IN / 3RD-5TH field (today the setup screen's own step, `g_ffao_pick_*`), the host's DONE (today `g_ffao_lobby` -> Battle Lobby), and Circle.
- [ ] **Step 2:** Build both work dirs. Run the online set: `--only mp_team1v1,mp_team1v1_xrec,mp_team1v1_teamlock,mp_party_panel,mp_ffa_own_session,mp_ffa_group_picks,mp_teams_mode,mp_team_preset,mp_cpu_jobs12,mp_lobby_first,mp_ffa_nav --jobs 2`. Expected: all PASS (a pure move: no log line changes).
- [ ] **Step 3:** Commit `players screen: one frame function behind a host interface (no behaviour change)`.

### Task 3: The offline host

**Files:**
- Modify: `runtime/tagteam_menu.cpp` (`dissidia_tagteam_modesel_confirm`, `dissidia_tagteam_ffa_ps_return`, `draw()`'s `g_dlg_mode == 3` branch which calls `ffa_screen`, `qb_frame_hook` `QB_START`)
- Modify: `runtime/tagteam.cpp` only if Task 1 found a mode 3 offline cap
- Test: `tools/tagteam_test.py`

**Interfaces:**
- Consumes: `PsHost`, `ps_frame` (Task 2); Task 1's route.
- Produces: `bool spshared_on()` = `!PSPRECOMP_TAGTEAM_SPSHARED_OLD`; log tag `[SPSHARED]`.

- [ ] **Step 1: Write the failing checks** in `tools/tagteam_test.py`, in the single-copy `sp_*` style of `check_sp_team1v1`:
  - `check_sp_shared_2v2`: offline Tag Team 2 vs 2 from the Mode Select. Assert:
    - `[SPSHARED] players screen up (offline, 2 vs 2)`;
    - no Party Select object (`[FFA] ... Party route (state 16)` with no `16 -> 28`), no `ffa_screen` line;
    - the screen shows the `[CPUPLAN]` rows (1 CPU teammate + 2 CPU enemies);
    - the battle starts (`[FFAWALK] ... 0x30`) with P1's main from the pick.
  - `check_sp_shared_ffa`: offline Free-for-all opens `[SPSHARED] players screen up (offline, Free-for-all)`, not `ffa_screen`. Add a CPU row (`tt.addcpu` event), DONE, and the battle runs with 2 teams.
  - `check_sp_shared_back`: Review Focus 1. After a forfeit the same screen comes back with P1's picks unchanged (`[SPSHARED] back from the battle: picks main X tag Y`).
  - `check_sp_shared_pick`: Review Focus 4. A TAG-IN pick trip (`tt.pick 2` event) returns to field 2 of P1's row with the pick in it.
  - Each one also runs with `PSPRECOMP_TAGTEAM_SPSHARED_OLD=1`, which must FAIL.
- [ ] **Step 2:** Run them on the build without the change. Expected: FAIL (no `[SPSHARED]` lines).
- [ ] **Step 3: Implement the offline host.**
  - `modesel_confirm(sp)` offline, every Tag Team mode: go the way the Free-for-all goes today (`g_ms_ffa` path: the screen over the Battle Mode list, `g_dlg_mode = 3`). Set the lobby to the mode the row names: Free-for-all = mode 3; team rows = Task 1's representation (route a: mode 3 + teamplay + preset 1/2/3).
  - `draw()` `g_dlg_mode == 3`: `spshared_on()` ? `ps_frame(offline host)` : `ffa_screen(...)`.
  - The offline `PsHost`:
    - `ready = true` while the screen is up;
    - `pick(row, field)` = today's `QB_PICK` trip, with `g_hop_slot = row`, `g_hop_field = field`; the return (`dissidia_tagteam_ffa_ps_return`) writes the pick through `dissidia_tagteam_ffa_pick` / `_pick_x` (the same setters the online flow uses, so the roster row shows it) instead of `ffa_p1_set` / `ffa_set`;
    - `done` = the Battle Lobby, then `QB_START`;
    - `back` = today's offline Circle (`sp_back_direct` / the Mode Select).
  - `QB_START` at state 16: write the battle records from `ffao_rows()` by Task 1's route, then 16 -> 28 as today.
  - Hide the online-only parts when `!PsHost::online`: READY, member rows, the waiting texts, the room page (Review Focus 5).
- [ ] **Step 4:** Run the 4 new checks plus `sp_tag,sp_plain,sp_team1v1,sp_modesel_last,sp_ffa_ko_hud,sp_ffa_then_2v2`. Expected: new checks PASS; with `SPSHARED_OLD` the new checks FAIL and the old checks PASS.
- [ ] **Step 5:** Run the online set from Task 2 Step 2 again. Expected: all PASS.
- [ ] **Step 6:** Commit `offline Tag Team: the online players screen for every mode (SPSHARED_OLD)`, then push.

### Task 4: Offline Team 1 vs 1 and the leftovers

**Files:** `runtime/tagteam_menu.cpp`, `tools/tagteam_test.py`, `docs/testing.md`, `docs/tag-team.md`

- [ ] **Step 1: Failing check** `check_sp_shared_1v1`. Assert:
  - offline Team 1 vs 1 shows P1 and one CPU row;
  - no TEAM pill (the `[ONLINEMS] ffao field` log never reaches 6);
  - the battle runs one fighter a side, and P1's tag-in comes in on a KO (`KOLIST=slot0:30` as in `mp_team1v1`).
  - Review Focus 3.
- [ ] **Step 2:** Make it pass: `team_locked()` and the preset CPU fill already key on `lobby_preset()`, so this should only need the offline preset set in Task 3. Fix whatever the check shows.
- [ ] **Step 3: Circle check** `check_sp_shared_circle`: Circle on the screen with no panel open lands on the Mode Select within 3 s, and no `disconnect` / retail dialog line appears (Review Focus 2).
- [ ] **Step 4:**
  - Remove nothing. `ffa_screen` stays for `SPSHARED_OLD`.
  - Add the `docs/testing.md` rows for the 6 new checks.
  - Turn the TODO line into a DONE line in `docs/tag-team.md` on main (temp worktree from origin/main, the TODO rule).
- [ ] **Step 5:**
  - Full offline + online set green.
  - Commit and push.
  - Build the APK, install it on the RP6, add a claims line, send a Gotify, run the desktop build.

# Online FFA picks from our roster (issue #231): design and work log

Branch `rbqa-fixes-1211`, worktree `~/code/dissidia-rbmerge/psprecomp` (game code `games/dissidia`), host build
`cd ~/dissidia/work_rel1211 && nice cmake --build build -j8 --target psprecomp_runtime` (touch the changed sources first after a fast-forward).
Read this file first when continuing; update the "Work log" section after every step, commit and push right away.

## Why

Online free-for-all walks retail's Group Battle setup screen under our players screen. Every human is joined into retail's Party A / B (seat parity:
seats 0 / 2 = A, 1 / 3 = B), and a fighter pick goes through retail's own row claim: the picker opens retail's Player Select on a row of his party's column,
the host's claim handler (hook 0x08A7161C, `tagteam_menu.cpp`) writes the character into the row table at `0x09B6E056 + 58*party + 6*row` (byte 0 owner =
room member id, byte 1 char, byte 2 job) only if that row's owner byte is already the picker. Retail mirrors the local column into `GB_REGS` 0x09B6F2B4;
`gb_read_regs` (`tagteam.cpp`) turns that into `g_me.regs / own_mask`, our beacon, and the host's roster (`[TTCPU] roster`). So our "roster" is itself read
back from retail's rows, and every reader downstream (slot drivers `slot_driver_mac`, `party_order`, `stage_index`, job bytes, `orec_begin_battle`) sits on
retail's row layout.

Bugs of this class: the next-free-row race of two party mates (below), the owner guessed from the cursor (`FFAGRP`, 9 Dec), a party mate's first pick deciding
who drives the slot fighters (F23 / F24), the old Group Battle menu flashing through (`[FFAFLASH]`).

## Facts found (14 Dec)

- Retail needs both parties non-empty at Enter Battle (FUN_08A7046C; forced, the match ends at once "Round 0, 0 - 0").
- The party data table (0x09B18E50, `[0x089D7F38]`) and everything after it (party records, matchup block, round list) are built from the table blocks each
  machine sends for ITS OWN rows (owner byte == its id): FUN_08AB78E8 -> FUN_088F6D80 per row, FUN_088F6FFC / FUN_088F715C to the host, which sends the
  56284-byte table to all (docs/tag-team.md ~4329, ~5057). So every fielded fighter needs a real row in the row table, owned by a human.
- Rows written straight into the row table work: `bp_inject_rows` (`tagteam.cpp`) writes the host's CPU rows (owner = a human of that party) on every machine,
  every setup frame, and retail fields them.
- Retail's column must be filled from row 0 upward: a pick on row 1 above an empty row 0 is taken by the host ([FFAGRP] ... takes char ... slot 1) but never
  becomes the picker's own row (he asks again until mp_menus gives up). Tried and reverted 14 Dec (rollback-qa.md "#231 step 2a").
- The race: two party mates picking at the same moment both ask for the next free row by the roster's count (row 0); one is refused and asks again
  (`mp_menus.py --mode ffa --battle --n 3 --tag --concurrent`). The 9 Dec table search in the pick code never runs (the line before replaces row -1).

## Design

1. **Own picks in our beacon.** Each player publishes the character (and job) of his MAIN and TAG-IN in new beacon bytes (beacon version 10, length > 48).
   They come from the local picker's result, not from retail's rows.
2. **One column layout, computed the same on every machine.** For party p: the mains of p's members in seat order (members with a main), then their tag-ins in
   seat order. Contiguous from row 0 by construction; deterministic from the beacons, no host plan needed.
3. **Every machine writes that layout into its row table every setup frame** (owner byte = the member's room id, char, job), like `bp_inject_rows`, and
   clears rows past it. `GB_REGS`, `gb_read_regs`, the roster and every reader then see the same, race-free layout.
4. **Retail's claim is not used for FFA picks.** The local Player Select result goes to (1); the host claim handler no longer writes rows for FFA.
5. Old path behind `PSPRECOMP_TAGTEAM_FFAROSTER_OLD=1`. Regression checks: a new `mp_ffa_concurrent_picks` (3 copies, `--concurrent`) and the existing
   `mp_ffa_group_picks`, `mp_ffa_dup_pick`, `mp_ffa_stage_row`, `mp_ttdrv_roster`, `mp_ffa_own_tagin`, `mp_ffa_onlook` (docs/testing.md).

## Open questions (answer in order)

- Q1: where does the LOCAL machine see its Player Select result (the character chosen on YES) before / without the host's claim? Candidates: `GB_REGS`
  written on YES (comment at `GB_REGS`), the claim message itself (the client side of 0x08A7161C's sender), or the Player Select screen object.
- Q2: does opening Player Select need a row reserved by the host (owner byte), or can it open on a row we choose locally and only report the result?
  If it needs a reservation: reserve a private row per member (row = his planned row) through our own write, not retail's request.
- Q3: when the layout moves rows (A picks his main after C: C's main moves from row 0 to row 1), does retail's setup screen keep working (its row lists,
  screen +290 / +302 counts, GB_REGS)? `bp_inject_rows` rewrites rows freely, which suggests yes.
- Q4: jobs: row byte 2 is what retail carries into the battle's team record; the layout writes each row's job from the owner's beacon.

## Work log

- 14 Dec: design written; mapping of the pick path (see "Why"); planned-rows attempt reverted (rollback-qa.md "#231 step 2a").
- 14 Dec, step 2a again (FFAROW, opt-out `PSPRECOMP_TAGTEAM_FFAROW_OLD=1`):
  - The "gap" failure was OUR reader: `gb_read_regs` read `GB_REGS` and stopped at the first empty word, so a row above an empty row 0 was never the picker's.
    Online FFA now reads its column from the row table itself (all five rows, empty = char 0; `ffarow_on()`, tagteam.cpp).
  - Pick rows planned by SEAT (tagteam_menu.cpp, the ffao pick code, `[FFAROW]` log): member k of a party (k = his seat index among the same-parity seats)
    takes row k for his MAIN; a TAG-IN the first free row from m (= humans of that parity) up. Seat, not the party beacons: those lag (first try: C counted
    himself "member 0 of 1" and asked for row 0 too).
  - Effect: the party's row 0 / slot fighter is always the first seat's main, whoever picks first (before: the first picker's). mp_ffa_stage_row expects the
    old layout (C picks first and drives slot 0), so it now runs with FFAROW_OLD to keep stage_index under test.
  - New check `mp_ffa_concurrent_picks` (3 copies, `mp_menus.py --concurrent`): the party mates' first MAIN rows differ; fails with FFAROW_OLD.
  - Still open in this step: concurrent TAG-IN asks can still collide (refused, asked again).
  - Test run ffarow3 showed the seat plan wrong in two ways, fixed below.
- 14 Dec, step 2a findings (decompiled FUN_08A709EC host dispatcher, FUN_08A7140C reserve, FUN_08A7161C claim, FUN_08AB619C row-taken test):
  - Seat k is wrong: retail's party is not always the join parity the seat assumes (gap2), and the roster order differs early. k / m now come from retail's
    own party member list `0x09B6E020 + 12*party` (s16 room ids in join order, count at +10), my id = `*(*0x08A6D7E0) + 0x210`.
  - The race is on the CLIENT: reserve (type 5) and claim (type 6) go out together only at YES; if a mate's row update lands first the client closes its
    Player Select and the player must pick again. Host-side re-seat hooks in 08A7140C / 08A7161C never fired; removed.
  - Planned tag-in rows (m + k) removed the tag-in race too (conc6), but retail never starts Enter Battle with a gap in the column (gap4: row 2 empty
    under row 3). Tag-ins are back to the first free row from m. Planning them needs the host to compact the column before Enter (next step).
  - `mp_menus.py --tag-copies 0,2` picks tag-ins on some copies only (makes the gap case).
  - ffarow4: concurrent_picks, stage_row, group_picks, dup_pick, ttdrv_roster, own_tagin, onlook all PASS; concurrent_picks with FFAROW_OLD FAILs (rows 0 / 0).
- Host-side gap compaction dropped (user, 14 Dec: our own picks, no retail grouping). The FFAROW stopgap goes to main on its own (branch ffa-pick-rows).
- 14 Dec, the Design above, as FFAROSTER (opt-out `PSPRECOMP_TAGTEAM_FFAROSTER_OLD=1`; FFAROW_OLD / FFAGRP_OLD turn it off too):
  - Q1 answered (decompiled FUN_08AA06A4, the Player Select result handler, 08aa0000.c): result 2 = YES: char = FUN_08A81188(panel), row = screen object
    +0x154 -> +0x81B8; it writes `GB_REGS[row] = char` locally and calls FUN_08AB4A70(obj, row, char, 0) (client: reserve type 5 + claim type 6),
    FUN_08AB4B4C, FUN_08AB5170 (type 8), FUN_08AB51F4. Result 3 = taken back: FUN_08AB4A70(obj, row, -1). Every sender returns at once when
    FUN_08AB6DAC() == 1 (the host / offline), so FUN_08AB4A70's arguments are the pick on every machine, host included.
  - Q2: no reservation is needed to open Player Select (`add_cpu_direct` opens it on any row); FFAROSTER opens it on a row nobody holds (row 4 while the
    layout is shorter).
  - Code: tagteam.cpp `ffaroster_on`, NetPlayer `rid / pick_main / pick_tag`, beacon v10 bytes 18-20 = {0x80 | room id, main, tag} (FFA only; a human has at
    most 2 own rows there, so CPU-settings slots 1-2 are free), `ffa_inject_layout()` (every setup frame, before `gb_read_regs`: per party, mains in retail's
    member-list order, then tag-ins; owner = room id, job from the beacon, rows past it emptied, GB_REGS mirrored; `[FFAROSTER] party P ...` on change),
    `dissidia_tagteam_ffa_pick`. tagteam_menu.cpp: pick on a free row, hooks 0x08AB4A70 (records the pick, no send), 0x08AB5008 / 0x08AB5170 (no send) while the
    FFA screen is up; `ffao_set_job` updates the beacon's job.
  - `mp_ffa_concurrent_picks` now asserts: one MAIN and one TAG-IN ask per copy, the same final `[FFAROSTER]` columns on every copy, mates' four rows mains first.
  - roster1: every copy hung at the room screen: `parse_player` called `ffaroster_on()`, whose lobby lookup parses the beacons (endless recursion). Bytes 18-20 are
    now parsed on the marker alone (only FFA writes it).
  - roster2: layout right on all 3 copies (same columns, mains first, NETSYNC 0), group_picks PASS, but C's first MAIN Player Select was closed: the host relays
    each member's row posts inside type 0x16 (ids 0x61 / 0x62 / 0x160 from FUN_08AB4B4C / 51F4 / 508C), and everybody picks on row 4, so A's "row 4 = char 30"
    closed C's open dialog on row 4. Those three are muted too while the FFA screen is up.
  - roster3: 6 of 7 PASS (stage_row, group_picks, dup_pick, ttdrv_roster, own_tagin, onlook); concurrent_picks: C's first MAIN Player Select still closed, in
    the very frame the layout first wrote A's main into party 0 row 0 on C: retail closes an open Player Select when its party column changes. The layout now
    waits while this machine's own Player Select is open (`dissidia_tagteam_ffao_picking`, capped at 60 s) and lands right after.
  - roster4: same 6 PASS but about twice as slow, concurrent_picks FAIL (A asked twice for both): `g_ffao_picking` stays set seconds after YES, so the layout
    (and the "own row" line the harness waits for) came late and the harness picked again. The wait now ends at the pick's result (`g_ffao_dlg`, cleared in
    the 0x08AB4A70 hook).
  - roster5: timing back to normal, 6 PASS; concurrent_picks still FAIL: C's dialog on the shared free row 4 was closed while its own table was frozen, after
    retail's relayed posts (ids 0x7C = FUN_08AB4CD0 round settings for rows 0-4, 0xE0 = FUN_08AB6AD0); not muted (they carry the rules). Each party member now
    opens Player Select on his own free row from the bottom (4 - k, k = his index in retail's member list), as the old planned rows kept them apart.
  - roster6: concurrent_picks x2 PASS.
  - roster7: all 7 PASS (concurrent_picks, stage_row, group_picks, dup_pick, ttdrv_roster, own_tagin, onlook); with FFAROSTER_OLD concurrent_picks FAILs (C's
    tag-in asked twice). #231 done on the pick side. Next: #232 (no retail Group Battle session at all).
- 15 Dec, goal set with the user for #232 (replaces the narrower "own party membership" plan; remaining #231 baseline + Android build skipped for now):
  - Not limited by retail Group Battle at all: our own teams (free N teams of M, host-set; FFA = teams of 1) that never share a retail side, and 10+ players.
  - Battle: in-battle ally / enemy (lock-on, damage, assist, HUD marks, results) from OUR team table, not retail's two sides. Win = last team standing.
  - 10+ players by rotation: a host setting for fighters on stage (cap 6 for now, memory), the rest wait; rotate in on KO and by tag-in; host switch
    "no tag-in without a KO"; tag-in balance rules to be proposed as options in the design doc.
  - Room: keep retail's ad-hoc room only if it allows 10+ members, else our own. Modes: FFA + team modes. Plain retail 1v1 Group Battle stays compatible.
  - Picks: decompile retail's Player Select and call it properly (no spare-row / muted-sender tricks).
  - Order: design doc first (repo docs/own-session.md + a live Claude Doc), FFA first, then N-of-M teams, then rotation / 10+.
- 15 Dec: #232 design written: docs/own-session.md (+ Claude Doc https://claude.ai/artifact/XvttYMB9SEK2VZmDy4pZwR). Next: its spikes 0.1-0.3.
- 27 Dec, picks without a retail row (user, five players online: "P5 cannot add its tag-in. it just shows up as none"):
  - Cause: retail's party table is two columns of five rows. Seats 1, 3 and 5 share a column: three mains and three tag-ins need six rows, `ffa_inject_layout`
    keeps five. The pick was in P5's beacon all the time, but the players screen read the tag-in from the row only, the battle's order list took a rowless
    pick only with FIGHTERS above 2, and the owner's record travels in the table's rows, so such a fighter would have come from each machine's own save.
    The 12-player check picks mains only and the six-player one did not look at the tag-ins, so neither saw it.
  - Now: the players screen falls back to the beacon's tag-in. At Enter Battle each player builds the record of every pick of his that has no row (mains past
    the tenth fighter too) with the game's own function (`dissidia_tagteam_rowless_rows`), sends it with his rows, and the host puts all of them behind the
    party table it sends to everyone (`own_session.cpp`, `[ROWLESS]` lines). The battle takes a rowless main or tag-in only from that shared set, so no two machines can
    differ. No such pick = the same packets as before. No limit of its own: a full room's 16 x 5 picks fit.
  - Opt-out `PSPRECOMP_TAGTEAM_ROWLESS_OLD=1`; check `mp_ffa_rowless`.
- 27 Dec, how many play (user: "I started a FFA with 5 devices, why is there only 4 fighters", "there needs to be no limit", "6 fighters at once should be the max for FFA, no limit in the menus"):
  - At most six fighters are on the stage at once (what is tested). Five players now get six places too (it took six players before): `PSPRECOMP_TAGTEAM_STAGE5_OLD=1`.
  - The players screen has a row for every player in the room (it stopped at six, so players 7 and up could not pick at all, `ffa_seats_max`), and the Battle
    Lobby lists all of them ("On stage 6 of 8").
  - With more players than places the host sends all seats with the roster ('W'), every seat its own team, and the Teams modes' rotation runs
    (`ffa_queue`): a fallen fighter's own tag-in comes first; a player with none left makes room for the next waiting seat, whoever that is.
    Opt-out for these: `PSPRECOMP_TAGTEAM_FFAQUEUE_OLD=1`. Check `mp_ffa_queue` (8 copies).
  - A main the save has not unlocked (Lv 0) empties its whole column in retail's record. The menus do not offer one; tests that pick by event must avoid it (char 23 in the test save).
- 27 Dec, a forfeit with others still in (user: "I forfit the match on rp6 and everyone is still in, and for some reason they all control terra on their screen only"):
  - Cause: retail's link check `FUN_08907C0C` runs every frame. The host asks for every member of the match, a member for the host, and one who has left the group
    is a lost connection: the copy closes its link. The fight then went on offline on every screen, and offline this player drives the first slot fighter.
  - Now a player who forfeited is left out of that check (`link_check_hook`, tagteam_net.cpp); a connection really lost is still seen. A forfeit by a player who waits for a place takes him out of the line.
    Opt-out `PSPRECOMP_TTPAUSE_LINKCHECK_OLD=1`; check `mp_ffa_forfeit` (one player and then the room's host forfeit, the other two play on in sync).

# Test prompt: mod share packs only last while the room uses them

You are testing the "mod share: a received pack only lasts while a player of the group uses it" change in
schindlershadow/dissidia, commit c3803ed on branch claude/adoring-darwin-s8cfbt (the branch also carries 8eaf33f,
ASTC textures to the GPU, also untested; cherry-pick c3803ed onto main if you want to test it alone). It was written
without the game ISO: it compiles and its host test passes, but it has NEVER run in the game. Follow psprecomp/CLAUDE.md
(rule 10: verify in the running game). Read psprecomp/games/dissidia/docs/multiplayer.md "Mods that change a character
(verified packs)" and the DONE entry at the top of psprecomp/games/dissidia/docs/tag-team.md first.

## What changed

- Before: a pack received from another player (net_packs.cpp; today only bartz-dff v7, Bartz's Dissidia 1 moves,
  model and voice) stayed in the game until a restart, and later rooms were refused with "this game still has
  bartz-dff from an earlier lobby (restart the game ...)".
- Now: net_packs.cpp `drop_packs` runs on the game thread from the ad-hoc pump. When no player in the ad-hoc group right
  now uses an applied pack for 3 s, and no fight is loaded (`dissidia_in_battle_overlay`), every applied pack is taken out:
  - the PACKAGE index entries it redirected are put back as before: hooks_io.cpp `dissidia_mods_remove_override` ->
    `PackageMods::restore_override`, which also restores an earlier override of the same file;
  - the ablt / chrl / amas tables and the moves taught this session go back to the copy saved before the first pack
    (roster.cpp `dissidia_net_tables_save / _applied / _restore`);
  - a pack still used by someone in the group is applied again at once.

  The .net_cache files stay on disk. `PSPRECOMP_NETPACK_KEEP=1` = the old behaviour (use it for A/B).
- Log lines: "[NETPACK] tables saved before the online pack ...", "[NETPACK] bartz-dff v7 applied for this session",
  "[NETPACK] bartz-dff v7 taken out: ...", "[MODS] online pack: <file> served as before the pack again (sector N)",
  "[NETPACK] ... moves no longer taught", and on trouble "... table loaded again since the pack: left as it is" or
  "taken out (not everything: see above)".

## Setup

- Build the branch: desktop (`games/dissidia/tools/pipeline.sh <workdir>`) and the APK as usual. Run
  `games/dissidia/tests/run_package_mods_test.sh`: test_package_mods_undo must print "ok". (The test_hooks_io step after it
  already failed to link on the code before this change: note it, don't count it against this change.)
- Machine A: has mods/bartz-dff installed and on (with its .net deltas, so it is shareable).
  Machine B: no bartz-dff (RP6 or Deck; claim devices in ~/dissidia/tt/headless/claims.md). Machine C (optional): no
  bartz-dff either.
  Delete B's `<mods>/.net_cache` first for one run, to cover the download path too.

## Test steps (keep B's last_run.log for each)

1. A and B in one room (LAN and internet relay). B fetches and applies the pack. Fight A vs B with Bartz (1v1 and a
   2v2 tag battle with a Bartz CPU). Expect: no desync, as before.
2. B leaves the room (back to the main menu). Within about 3-4 s B's log should show "taken out" and every "served as
   before the pack again" line (6 files), with no "NOT in the game's index" and no "left as it is".
3. On B, offline: a Bartz fight (story / quick battle) has the RETAIL 012 Bartz moves, model and voice. Open Bartz's
   ability / equip menu: no D1 moves listed, no crash, no garbage text.
4. B joins a room with C (no mod): the match is allowed (before, it was refused with "restart the game"). Fight
   B vs C with Bartz on one side: no desync.
5. B joins A again: the pack comes back from the cache without a download ("applied for this session" again), and
   the A vs B Bartz fight stays in sync. Run tagteam_test.py's mp_pack_bartz_internet regression as well.
6. In a room with A and B, A turns the bartz-dff mod off (or leaves) while B stays. B drops the pack after 3 s,
   and an A(mod off) vs B match is allowed and stays in sync.
7. Leave the room DURING a fight (or have A disconnect mid-fight). B must not drop the pack until the fight is
   unloaded (no crash, the fight finishes or aborts as before), then it drops it.
8. Save on B while the pack is in, restart B with no room, and load that save: no crash, Bartz fine (the learnt D1
   ids stay as inert placeholders).
9. A/B check: the same as step 2/3 with `PSPRECOMP_NETPACK_KEEP=1` gives the old behaviour.

Report per step: pass or fail, the relevant log lines, and any desync (NETSYNC lines) or crash. Fix bugs on the same
branch (commit with the repo's commit footer), keep `PSPRECOMP_NETPACK_KEEP=1` as the opt-out, and update the DONE entry
at the top of tag-team.md with what was verified on which devices.

# Multiplayer (ad-hoc wireless over UDP)

Dissidia 012's "Communications" mode was written for two or more PSPs talking over ad-hoc WiFi. The native build
emulates that layer on top of UDP, so players on the same network, on one machine, or across the internet can play
each other: 1-on-1, Group Battle (with watchers), Tag Team 2 vs 2 / 3 vs 3 and Free-for-all, tested between PCs, Steam Decks
and Android devices over LAN, Wi-Fi and the internet.

The code is generic runtime code (`runtime/src/hle/psp_hle_adhoc.cpp`), not Dissidia-specific. The only game-specific
part is the frame-rate rule in `runtime/framerate.cpp`.

## Playing

Open Communications mode in the menu and challenge a player as on a PSP. Nothing else needs turning on: the network
layer starts when Communications mode is opened. Ten seconds after it was left, the player leaves the party server and nothing is
sent or received until it is opened again; a player who only plays alone is never registered there. Players need the same game
version and character set (do not mix a modded roster with an unmodded one). Packs listed below are the exception: they are sent to
players who lack them.

### Internet (the default)

By default the game connects to a **party server**, `party.schindlershadow.com`, which relays the game traffic
between players. Nobody has to forward a port or know anyone's address.

- Players in the same **room** see each other in the lobby. The default is the public room, where everyone using the
  server is. To play with friends only, all of you set the same room name (any name only you know).
- The settings page is **Settings (Esc / F1 / Guide) > Network** (L / R shoulder, Q / E or Tab switch pages):

  | Row | Meaning |
  |---|---|
  | Network | **Internet** (relay server, default) or **LAN** |
  | Server | the relay: a host name or `host:port` (default `party.schindlershadow.com:27500`); Cross edits |
  | Room | blank = the public room; Cross edits |
  | Direct Peers | LAN only: extra addresses to contact directly; Cross edits |
  | Network Delay | **Auto** (default) or 1-8 battle frames; see "Input delay" below |
  | Status | `Connected, 3 online`, `No answer from the server yet`, `Cannot find ...`, `LAN: 2 nearby`; `Starts in Communications mode` while the network is not in use |

  Editing text: type on a keyboard (Enter saves, Esc cancels), or with a controller pick a letter with left / right,
  add it with Cross, delete with Circle, and save with Start or the Done row. Changes apply at once and are saved
  in `settings.ini` (`net_mode`, `net_server`, `net_room`, `net_peers`, `net_input_delay`).
- Everything you send goes through the server, and the public room shows your player name to whoever is in it. The
  server never looks inside a game message and does not log them, but it has no accounts and no encryption: use a
  private room name for friends.

### LAN

Set Network to **LAN**. Players on the same network find each other by broadcast and show up in the lobby by name
(some routers and Wi-Fi isolation block broadcast; list the other player under Direct Peers then). No server is
involved, so it has the lowest latency.

Two copies on one machine (for testing) need LAN mode and separate work folders, because the game saves into its
folder:

```
cp -a ~/dissidia/work ~/dissidia/work2        # or symlink everything but ms0/, settings.ini
PSPRECOMP_ADHOC_MODE=lan PSPRECOMP_ADHOC_NICK=A tools/run.sh ~/dissidia/work  --window 960x544 &
PSPRECOMP_ADHOC_MODE=lan PSPRECOMP_ADHOC_NICK=B PSPRECOMP_DEBUG_PORT=10000 tools/run.sh ~/dissidia/work2 --window 960x544 &
```

The copies find each other over `127.0.0.1`: each takes the first free UDP port from 27312. Controllers only act on the
window that has focus (set `PSPRECOMP_PAD_BACKGROUND=1` to listen while unfocused). To test through a relay instead,
use `PSPRECOMP_ADHOC_MODE=internet PSPRECOMP_ADHOC_SERVER=127.0.0.1:27500`.

### Direct internet play without the server

In LAN mode a player can also be given an address directly (`PSPRECOMP_ADHOC_PEERS=friend.example.org`, or Direct
Peers in the menu). That needs UDP port 27312 reachable on both sides (forward it, or use a VPN such as ZeroTier,
Tailscale or WireGuard). Both players should list each other; a third and later player needs only one address,
because beacons carry the addresses of the peers each player hears (unknown addresses are probed for 15 s and dropped
if they do not answer).

**UPnP.** Turn on UPnP Port Forward on the Network page (LAN mode; or `PSPRECOMP_ADHOC_UPNP=1`) and the game asks the router to
forward its UDP port to this machine (`runtime/src/hle/psp_upnp.cpp`: SSDP discovery, the router's WANIPConnection or
WANPPPConnection service, AddPortMapping with a one-hour lease renewed every 30 minutes). The UPnP row then shows the public address
(`1.2.3.4:27312`) to give to friends for their Direct Peers. The forward is removed when UPnP is turned off or the game quits. Most
routers have UPnP off by default (UniFi among them); when no router answers or it refuses, the game says so and the port has to be
forwarded by hand. Only the router on the local network is contacted.

**Expect latency to matter.** Battles run on our pad link (see "Battles: our pad link"). The default network delay, Auto,
picks the delay from the measured ping at the start of every battle; a fixed 1-8 still works as before. The relay adds the
trip to the server on top of the direct path.

### Input delay

There is ONE network delay: Settings > Network > **Network Delay** (`PSPRECOMP_NET_DELAY=auto|1..8`, default Auto; saved as
`net_input_delay`, 0 = Auto; the old name `PSPRECOMP_NET_INPUT_DELAY` is still read when the new one is not set).
`runtime/src/hle/psp_netplay.cpp` (`psp_netplay_input_delay`) holds it; both online battle engines use it:

- plain battles: `comm_battle.cpp` (read again at every battle start, so a change in the menu applies to the next fight);
- tag team Communications battles: `tagteam_net.cpp` (the tag lock-step, see tag-team.md "Online: pad link and tag lock-step").

With N frames your own presses take effect N battle frames later and the other player's input has N frames longer to
arrive. The delays of both players add up; a rough guide is one frame per 70 ms of round-trip ping at 30 fps, the same
value on both sides (the two copies work with different values too, each pad is labelled by its frame). There is no
"Off" any more: 0 was the game's own exchange, which main's pad link replaces.

**Auto** (26 Nov). At every battle start `psp_netplay_pick_delay()` reads the ad-hoc pings of the slowest path to a player
who fights (`psp_adhoc_ping_stats`: the smoothed round trip, its jitter as TCP's RTTVAR, and the share of pings lost since
the players joined; a member who only watches does not count, it runs a trip behind on its own) and takes the smallest delay whose budget (two delays = 66.7 ms per frame at the 30 Hz logic) covers round trip +
4 x jitter + 12 ms; one frame more off a LAN (round trip over 20 ms: a lost packet's words come a frame later with the next
one), and one more when 1 % or more of the pings were lost. With no ping yet it is 2. The log says what it chose:
`[NETPLAY] network delay Auto: 4 frame(s) for a round trip of 110 ms, jitter 8 ms, 0.0 % of the pings lost`.
Plain battles keep it for the whole fight. The tag lock-step starts there and then follows the link (`tagteam_net.cpp`):

- the lead (the input delay felt) grows only when the other machine reports that our words keep arriving late (two holds
  of 8 ms or more in its last 5 s; at most once per 5.5 s, so the same holds are not counted twice), at most 1 above the start
  (`PSPRECOMP_TTLOCK_CAP_OLD=1`: 3);
- the retail rule that a waited frame samples the pad anyway (the lead climbed to 5 even on a LAN) is replaced: no new
  sample after a wait while every peer still holds 2 or more of our words;
- the battle begins with exactly the delay Auto chose, however long the wait for the roster, the start barrier or a slow
  first frame was: those waits, and the held frames of the first 5 s, add no sample (`PSPRECOMP_TTLOCK_STARTLEAD_OLD=1`:
  they do, and the copies that waited start 2 frames or more above the chosen delay). With no ping known yet they still do;
- a late word is waited for up to 25 ms (resending every 8 ms) before a whole frame is given up;
- a copy that runs ahead (it keeps holding frames for a player that has plenty of its words) gives up one frame itself,
  which moves the slack to its own side;
- after 10 s in which every player held 3 or more of our words and nobody waited, the lead gets one frame shorter, again
  and again; if it then has to grow within 40 s, the quiet time doubles, up to 80 s (`PSPRECOMP_TTLOCK_SHORTEN=0`: never shorter).

Measured with two copies on one PC (`PSPRECOMP_NET_LAG_MS` / `_JITTER_MS` / `_LOSS`, 60 s of moves, 30 fps, tag battle;
"over 50 ms" = delivered frames more than 50 ms apart in the whole battle, copy A / copy B; 0 mismatched frames everywhere):

| Link | Old: lead | Old: over 50 ms | Auto: lead | Auto: over 50 ms |
|---|---|---|---|---|
| clean (LAN) | 2 -> 5 | 27 / 25 (6 / 8 at full PC speed) | 1 | 4 / 7 |
| 80 ms round trip | 2 -> 4 | 3 / 3 | 3 | 13 / 13 (2 / 3 at full PC speed) |
| 80 ms + 30 ms jitter + 2 % loss (several runs each) | 2 -> 5 | 4 to 28 | 4-5 | 3 to 15 |
| 140 ms + 20 ms jitter | 2 -> 6 | 24 / 37 (9 / 22 at full PC speed) | 4-5 | 2 / 6 |

Frames over 50 ms also come from the PC itself: whenever the two copies dropped below 150 game frames per 5 s both had them,
whatever the netcode (old code included); compare runs only where the PC kept full speed.

Android: the ad-hoc layer also takes a `WIFI_MODE_FULL_LOW_LATENCY` Wi-Fi lock while online
(`psp_android_wifi_low_latency_lock`, `PSPRECOMP_ADHOC_NOWIFILOCK=1` = off; the manifest has `WAKE_LOCK`). It and the multicast lock are
released while the network sleeps (Communications mode left). Not tested on a phone.

### Desync check (tag team battles)

Plain battles are checked by the pad link (the game's own check value every 10 frames, 'checks agreed' in the
`PSPRECOMP_NET_LINK_LOG=1` log). The runtime's own per-field check below runs in tag team battles only (`tagteam_net.cpp` submits
the state of the delivered frames; `netplay.cpp` no longer hooks the game's exchange). Every copy hashes the battle state at every 10th frame the lock-step plays and sends the hashes to the others (on by default;
`PSPRECOMP_NET_SYNCCHECK=0` turns it off). `PSPRECOMP_NETSYNC_EVERY=1` (up to 30) changes the interval; set it on every copy to
find the exact frame of a split (the test tools do). Copies with different intervals, and builds that send every frame, compare the
frames both have. A split is found at most 9 frames later than with 1, and the repair starts that much later. Each copy
compares its values with those of every other player, not only with the first answer. With one other player in the group and a
direct path to them the hashes take that path instead of the server. Every 10 s the log says
`[NETSYNC] so far: frames compared N, mismatched M` (N: one per frame and other player, M: frames that differ from any player; what counts for a team or free-for-all fight: there `mp_test.py` prints "no lock-step statistics yet" and exits 0 whatever happened, use `mp_diverge.py`);
the first frame that differs is logged with every field that differs, and a message appears on screen:

```
[NETSYNC] DESYNC at frame 601 with 02:aa:be:3e:ad:25: 7 of 65 fields differ, first fighter0.pos.x local C1A7D9AD remote C1A9D9AD
[NETSYNC]   fighter0.pos.x           local C1A7D9AD remote C1A9D9AD
[NETSYNC]   fighter0.body.x          local C1A7FE53 remote C1A9FE96
...
```

The values: the battle clock; for each fighter its origin and body position, current script, motion time, the HP / brave
block (+0x10A8..+0x10B8), the assist gauge, and FNV hashes of the fighter struct in 256-byte blocks (`fighter1.block300`
= bytes +0x300..+0x3FF). Fields that differ between the two players by design (data only the local player's fighter
fills: camera, lock-on, the pad number, and any word holding a heap pointer, because the HUD and effects allocate per
view) are left out; the list is in `runtime/netplay.cpp` (`viewer_mask`). The flag words
+0x380, +0x388 and +0x5B0 are always compared, without their per-viewer bits, also when their value looks like a pointer
(`FLAG_WORD` in `runtime/rb_tables.h`): with a summon requested, +0x5B0 is `10010034` on a copy that has the fighter in view (an
address in the high RAM) and `90010030` on one that has not, and leaving it out on one copy only reports a split that is none. `PSPRECOMP_NETSYNC_DUMP=300,500` logs those
blocks word by word every frame (`[NETDUMP]`) so the two logs can be diffed to find the word behind a block mismatch.

The game has a much coarser check of its own (a sum of both fighters' positions and the battle clock every 10 frames,
sent in its input packets): when that one fails, the game ends the match (`[NETPLAY] the game's own lock-step checksum
failed at frame N`). Our check names the frame and the field before that happens.

## Ping and network warnings

Each copy pings the players in its group once a second (a PDP datagram to a reserved port, which the relay forwards like any other;
older builds do not answer and show `--`). **Show Ping** on the Network page (off by default; `PSPRECOMP_PING_OVERLAY=1`) puts the
round trip to the slowest other player at the top right while you are in a group, next to the frame rate if that is shown.

Network trouble is shown on screen for six seconds (and logged as `[NET]`), each kind at most every 10 to 60 s: In a fight the notice sits under the top edge, clear of the HUD; in the menus at the bottom edge, where it covers only the key hints (`psp_net_notice_set_y_fn`, set in `hooks_io.cpp`; `PSPRECOMP_NET_NOTICE_Y_OLD=1`: under the top edge everywhere).

| Message | When |
|---|---|
| no answer from the party server | Internet mode, 6 s after Communications mode started without an answer |
| lost the connection to the party server | nothing from the server for 6 s (it answers every second) |
| connection to *player* dropped out for N s | a player in your group silent for 2.5 s |
| *player* left (nothing received for 4 s) | the player is dropped |
| Ping to *player* is N ms (direct / through the relay / LAN): expect input lag + a Network Delay tip | **lock step only** (rollback off): the round trip over 120 ms for 3 s (each 45 s). The tip says what Network Delay is (Auto: frames now; or a fixed value and what this ping needs). With rollback the ping alone says nothing about lag, so there is no ping notice (10 Dec, user); the fight's own notices below say when the connection needs input delay or stalls. `PSPRECOMP_ADHOC_MSG_OLD=1` = the old text at 150 ms |
| Playing through the relay with *player* (ping N ms) + the cause | no direct path after the hole punch. The cause names a carrier-grade NAT when the introduced address is 100.64.0.0/10 or T-Mobile's 172.56.0.0/13 (or your own address is in 100.64/10, or a 10.x LAN address sits behind a public one that never answers: "probably"), else the firewall / router wording. Test aid `PSPRECOMP_ADHOC_FAKE_NAT=a.b.c.d` stands in for the player's public address in the message |
| unstable connection to *player*: N % of packets lost | 15 % or more of the last pings unanswered (40 % with rollback: every pad goes out several times) |
| waiting for *player*'s input (ping N ms) / watching: the fight is late | the fight had to wait more than 5 frames within 2 s (battle link). With rollback a wait means the other's input is later than the 8 frames it can guess ahead |
| slow connection to *player* (ping N ms): input delay is now N frames | rollback: the input delay rose (this copy's input arrives later there than the other copy can guess ahead); said again only for a higher delay (each 10 s at most), and "connection is steady again: no input delay" once it is back to none |
| unstable connection to *player* (ping, jitter) | rollback: 4 rollbacks of 6+ frames (200 ms: the other fighter visibly jumps) within 3 s; each 30 s at most, never over another network notice. The many small rollbacks of a phone on Wi-Fi (several a second, 2-3 frames) are normal and say nothing |
| the other player's game is an older version | the battle link fell back to the game's exchange |
| *reason*. The battle ends. | the battle link ended a fight (the other player left, out of sync, nothing for 10 s) |
| UPnP: ... | the router forwarded the port (with your public address), or why not |

**Status icons (10 Dec, user)**: two small badges at the top right of the picture (below the frame rate / ping if those are shown), both at once if
needed, each with a word over it: **LAG**, an orange lightning bolt = a lag spike (the game held a frame for a player's input, or a rollback corrected
6+ frames; up for 1.5 s after the last one; tag battles with rollback too) and **DELAY**, an amber hourglass = rollback needs input delay right now (the
auto input delay is above 0; gone once it is back to none). Each flashes red when what it stands for happens (a stall, a deep correction, the delay
turning on or rising), again if it is already up. `runtime/src/psp_ge_draw.cpp` `ge_draw_net_icon(which, ms, event)` / `present_net_icons` (scissored
clears, no GL program); `PSPRECOMP_TEST_NETICONS=1` shows both all the time, flashing every 2 s (screenshots).
In a tag battle the other teams' reserve rows are in that corner, so the icons and the frame rate / ping number go left of them (28 Dec, user, Pixel;
`ge_draw_set_corner_taken`, `PSPRECOMP_TAGTEAM_CORNER_OLD=1` = over the rows; check `sp_corner_free`).

The frame rate the group agreed on is no longer shown on screen (10 Dec, user; logged as `[FPS] negotiated frame rate`, `PSPRECOMP_FPS_TOAST=1` shows it).

## Settings menu

The in-game settings menu (Esc / F1, Guide) pauses the game, which would stall the other players, so it does not open while you are in a group with others: a message says so and the game carries on. Change settings before joining a room.

## Direct paths through the party server (hole punching)

In Internet mode everything used to go through the party server, so every packet paid the extra trip. Now, once two players are in
one group, a copy that was not introduced to the other yet asks the server for it (relay op INTRO, server version 2). The server sends both of them the
other's public address (what it sees) and the LAN address the other reported (relay op PEER). It handles one INTRO of a client every
250 ms and drops the rest, so a copy asks for one player at a time, every 300 ms, and again after 1.5 s without an answer (from the
fourth time on every 15 s). Both then send small T_PUNCH packets
to those addresses every 100 ms for up to 8 s, which opens most home routers to the other side. The first punch that arrives sets
the direct path, and from then on packets to that player go straight to the address it came from; broadcasts (lobby beacons) still
go through the server. A direct path is kept alive with a punch every 0.5 s; silent for 3 s, it is dropped and traffic goes through
the server again (tried again 15 s after the last request at the earliest). When the punches find no path, the next try comes after
15 s, 30 s, 1, 2 and 4 minutes, then every 5 minutes, and none during a fight; a new public address of the other player starts over.
Packets from outside the server are accepted only from the address a punch confirmed
for that player. An older server ignores INTRO and an older game never sends it: they play through the server as before.
The two sides notice the path a moment apart, and this can happen in the middle of a fight. The first one sends straight at once,
so it answers with a punch right away and repeats it every 40 ms for 0.4 s, and a copy that is still punching takes any packet
from an introduced address as the punch (a build without this ignores everything on the new path until a punch gets through,
half a second when one is lost).
`PSPRECOMP_ADHOC_DIRECT=0` keeps everything on the server. The `[ADHOC] direct:` log lines say what happened.

Tested 19 Nov 2026 with two copies and a local server: introduced, the direct path up on both, the battle link linked over it;
in the fight's minute the server forwarded 357 packets (the presence beacons) where a fight through it forwards about 4,200. With
one copy at `PSPRECOMP_ADHOC_DIRECT=0` the punches got no answer, both stayed on the server and the fight ran (359 checks agreed).
Not tested: real routers (strict or carrier-grade NAT gets no direct path and stays on the server), two players behind one real router.
The party server has to run the new `tools/adhoc_relay` for any of this.

**Two players behind one router (21 Dec).** The server introduces them with both addresses: the router's public one and the LAN one. The first punch to arrive used to set the path, often the one through the router's public address (its loop-back NAT) when the LAN punch came a few ms later, and the path stayed there. That cost an extra hop, and the notice said "Internet". Now the LAN address wins. A path that is up on another address keeps punching the LAN one and moves there when its punch arrives (`[ADHOC] direct: path to ... moved to its LAN address`). A path already on the LAN address stays put, because a punch through the router only refreshes it. The notice is shown again: "Connected directly to *player* (same network)". A second cause: a player introduced by the other side's request answered with its own INTRO before it had looked up its LAN address, so it sent 0.0.0.0 and the other side had no LAN address to try. It now looks the address up before that answer. `PSPRECOMP_ADHOC_LANPREF_OLD=1` keeps the first punch's address, as before. Test aid `PSPRECOMP_ADHOC_TEST_LANIP=a.b.c.d` sets the LAN address this copy reports: two copies on one machine report its LAN IP while the relay sees 127.0.0.1. Check `tagteam_test.py --only mp_direct_lanpref`. 28 Dec: on a fast LAN the path came up before one side had sent its LAN address; it was then never sent, or ignored by a side whose path was up, and that side stayed on the router's address. It is sent and taken after the path is up too (`PSPRECOMP_ADHOC_LANTELL_OLD=1` = as before, check `mp_direct_lantell`).

## Battles: our pad link

A 1-on-1 fight nobody watches runs on our own pad link (`games/dissidia/runtime/comm_battle.cpp`) instead of the game's exchange. The
game's exchange (`FUN_0890D664`) sends a 16-bit word a frame (12 buttons and 4 stick directions after its dead zone), so online
fighters only moved 8 ways; its input delay grows to 2 frames and never shrinks, and every late word freezes the fight. The link
replaces that function while the fight runs: each frame this copy's whole pad (buttons, stick at full resolution, turned by this copy's
free camera before sending) for frame f + delay goes over the ad-hoc side channel (type byte `B`), with this copy's last 8 frames in
every packet, so a lost packet is covered by the next. The other copy's pad for frame f is injected next to ours, and the analogue walk
works online. Every tenth frame the game's own check value (`FUN_0890CD90`) is compared; a difference ends the fight with the game's
error. When a pad is late the game waits that frame, as before, so the game's own timeout still ends a fight whose peer is gone (and
the link ends it after 10 s with nothing heard). The lobby, setup, results and Group Battle fights with watchers stay the game's.

**Watched fights (Group Battle).** The members who are not fighting watch each fight (the game's role 1, `FUN_0890DF58`). The
leading fighter (the game's player 0) keeps both pads of every frame it played and streams them to each watcher (STREAM, up to 36
frames a packet, from the first frame the watcher lacks; its WATCH packets say which); a watcher runs the fight from the stream,
injecting both pads as the fighters do, and compares the game's check values with the leader's. The fighters announce themselves to
the whole group and learn which member is the other fighter from its answer; they only link once both have seen every watcher the
game counts (`net+0x358`) announce itself, otherwise the fight (and its watchers) stays on the game's exchange. Link version 2;
version 1 copies count as older builds. Tested 19 Nov 2026 with three copies on one machine (Group Battle, Tournament, Lightning
against Lightning, one watcher): all three linked, 90 checks agreed on the watcher by frame 900, no waits, the watcher's picture
the leader's; with the watcher at `PSPRECOMP_NET_LINK=0` the fighters fell back after 5 s and the fight ran on the game's exchange
on all three.

**Group Battle rooms.** Until 19 November 2026 starting a Group Battle always failed with "Room has been deleted due to a
connection error": a member's request to enter waits for the host's answer without sending anything, and the matching layer
dropped any peer silent for 6 s, so by the time the host started, its `MatchingSelectTarget` (the accept) found nobody and
returned an error. Waiting requests are now dropped only when the player is gone from the network (its beacons stop).

Both copies announce the link at the fight's first frame; one that hears nothing within 5 s (an older build, or `PSPRECOMP_NET_LINK=0`)
keeps the game's exchange for that fight, so mixed versions still play. Injected sticks are never turned by the receiving copy's camera
and, while the link runs, are processed with the default stick constants whatever the local settings, so both copies compute the same
fight.

| Variable | Meaning |
|---|---|
| `PSPRECOMP_NET_LINK=0` | the game's own exchange |
| `PSPRECOMP_NET_DELAY=auto\|<frames>` | input delay: Auto (default, from the ping at battle start) or 1 to 8 frames |
| `PSPRECOMP_TTLOCK_ADAPT=0` | tag lock-step: the old fixed lead (retail sampling, no reports) |
| `PSPRECOMP_TTLOCK_SHORTWAIT_MS=<ms>` | tag lock-step: how long a late word is waited for before a frame is given up (25; 0 = off) |
| `PSPRECOMP_TTLOCK_LATE_MIN=<n>`, `_SHORTEN=0`, `_SHRINK_S=<s>`, `_SHRINK_MIN=<n>` | tag lock-step lead tuning (2 late holds; shortening on; 10 s; 3 words) |
| `PSPRECOMP_TTLOCK_STARTLEAD_OLD=1` | tag lock-step: waits before the first frame and in the first 5 s make the lead longer (as before) |
| `PSPRECOMP_TTLOCK_CAP_OLD=1` | tag lock-step: the lead may grow to 3 above the start instead of 1 |
| `PSPRECOMP_NET_LINK_LOG=1` | log the link (linked, every 900 frames: checks agreed, frames waited, how a fight ended) |
| `PSPRECOMP_NET_LINK_DROP=<percent>` | drop that share of the pad packets sent (tests) |

Tested 19 Nov 2026, two copies on one machine (LAN, Online Lobby 1-on-1, Lightning vs Lightning): linked, fights in sync with both
attacking (same Bravery and HP on both screens), 1,800 frames with no wait; copy A at 60 fps and copy B at 240 with 30 % of the pad
packets dropped: 79 checks agreed by frame 900, 16 frames waited; a copy with `PSPRECOMP_NET_LINK=0` against one with the link: the
link gave up after 5 s and the fight ran on the game's exchange. Not tested yet: two machines, through the relay, real latency.
Design from VCKing101's port (https://github.com/VCKing101/Dissidia012-pc, `docs/port/communication-mode.md`, MIT); our own code.

## Frame rate

Every player's wanted frame rate (from the settings menu) is shared in the beacons. When every player in a group asked for more
than 30, each keeps their own rate: above 30 a fight's logic runs at 30 Hz (30 Hz logic) and only the frames between are drawn
(tested: 60 against 240 fps, in sync). **Since 10 Dec this holds against a player at 30 too**: plain 30 fps runs the gameplay passes
only, which is exactly what a rollback's re-simulation runs, and forced rollbacks at 120 fps leave the checked state identical (VERIFY:
0 differing frames), so the drawn-only passes do not change the simulation. Online 120 against 30 fps, with and without 100 ms of lag
(`NET_SIMLAG=100,20,2`), rollback on: 156 of 156 checks agreed. (Until then a 30 fps player set everyone to 30, on the strength of the
frame-rate parity tests, which differ between two plain 30 fps runs as well.) This was measured on the 1-on-1 link only: in the
tag team's N-player lock-step, team3 at 30 against 120 fps split on the battle clock at the same frame in 3 of 4 desktop runs (0 of 2
with the old rule), so tag battles kept the old rule until 13 Dec. The cause was a summon cut-in ending a frame early on the faster copy (pause-time tasks ran on every
displayed frame, fixed in `task_run_hook`, `PSPRECOMP_L30_PAUSEDRAW_OLD=1` = old); since then lock-step tag battles keep every player's own rate too. Until 23 Dec tag battles with rollback kept the slowest player's rate (14 Dec: mixed rates split them); now everyone keeps their own rate there too. The one false alarm left was in the check itself: a chase's latched slow-motion rate is refreshed with the global step, which a 30 fps copy computes before the check and a faster one after it, so it is no longer compared (`dissidia_tagteam_chase_sig`, `PSPRECOMP_TAGTEAM_CHASELATCH_OLD=1` = old). `PSPRECOMP_NET_MIXED30_TAG=0` = the slowest rate for all in tag battles. `PSPRECOMP_NET_MIXED30=0` brings the old rule back everywhere;
`PSPRECOMP_NET_SAME_FPS=1` always uses the lowest rate. It returns to the player's own setting when the group ends. The agreed rate is logged (`[FPS] negotiated frame rate`); since 10 Dec it is not shown on screen. This logic is in
`runtime/framerate.cpp` (`psp_adhoc_group_fps_cap()`).

With the frame replay ([frame-rate.md](frame-rate.md) "Frame replay", Vulkan) a copy above 30 fps runs the game exactly like a player at plain 30 fps, and
the rest of this section does not apply to it. It is on where such a player may have their own rate: 1-on-1 and tag battles, with or without rollback.

Without it, above 30 fps a fight runs on 30 Hz logic: the game advances on one displayed frame in two, three or
four. Its network manager task (`FUN_0890E794`, which runs the battle's per-frame pad exchange `FUN_0890D664`) only runs on those logic
frames. Until 19 November 2026 it ran on every displayed frame; on the in-between frames the other copy's pad for the next frame was
not there yet, the exchange counted a waiting frame, and after the game's 900 waiting frames it ended the session without a message:
about 10 s into every online fight at 120 fps (two copies on one machine, LAN; 30 fps was fine). `PSPRECOMP_L30_NET_EVERY_FRAME=1`
brings the old behaviour back for tests.

## Options

| Variable | Meaning |
|---|---|
| `PSPRECOMP_ADHOC=0` | turn the emulation off (the old no-op stubs return, Communications mode then cannot connect) |
| `PSPRECOMP_ADHOC_MODE=lan\|internet` | how players find each other; default `internet` (`lan` if `PSPRECOMP_ADHOC_PEERS` is set and no mode is given). Saved settings win |
| `PSPRECOMP_ADHOC_SERVER=host[:port]` | the relay for Internet mode (default `party.schindlershadow.com:27500`) |
| `PSPRECOMP_ADHOC_ROOM=<name>` | room on the relay; empty = public |
| `PSPRECOMP_ADHOC_PORT=<n>` | LAN mode: first UDP port (default 27312) |
| `PSPRECOMP_ADHOC_SPAN=<n>` | how many consecutive ports are tried and probed (default 16, up to 64) |
| `PSPRECOMP_ADHOC_PEERS=a,b` | LAN mode: extra peers to contact directly: `host` or `host:port` (a bare host probes the whole port span) |
| `PSPRECOMP_ADHOC_NICK=<name>` | nickname other adhocctl clients see (default: the save's player name once a save is loaded, else "Player"; Discord status names players by it) |
| `PSPRECOMP_ADHOC_MAC=aa:bb:cc:dd:ee:ff` | virtual MAC; default is a random one kept per installation ([below](#one-mac-per-installation)) |
| `PSPRECOMP_ADHOC_LOG=1` | log every call and event with arguments, results and the first bytes of each message |
| `PSPRECOMP_PAD_BACKGROUND=1` | let controllers act while the window is unfocused |
| `PSPRECOMP_NET_INPUT_DELAY` | old name of `PSPRECOMP_NET_DELAY` |
| `PSPRECOMP_NET_SYNCCHECK=0` | turn the desync check off |
| `PSPRECOMP_NETSYNC_EVERY=<n>` | the desync check runs at every n-th logic frame (1 to 30, default 10) |
| `PSPRECOMP_NET_TRACE=1` | log every PTP / PDP message with the frame number (`[NETTRACE]`) and the lock-step state of every frame (`[NETLS] rc= frame= seq= lead=`) |
| `PSPRECOMP_NET_LAG_MS=<ms>`, `PSPRECOMP_NET_JITTER_MS=<ms>`, `PSPRECOMP_NET_LOSS=<percent>` | testing: delay (plus 0..jitter) or drop the game packets this copy receives; set on both copies (round trip = twice the delay) |
| `PSPRECOMP_NET_PERTURB=<frame>` | testing: move fighter 0 by 0.25 on this copy only after that lock-step frame (the desync check must report frame+1) |
| `PSPRECOMP_NETSYNC_DUMP=<hex offsets>` | log those fighter blocks word by word every frame (`[NETDUMP]`) |
| `PSPRECOMP_NET_VIEW_STICK=1` | testing: turn every pad slot's stick by the local camera again (the old desync, see "Camera and stick") |

Log lines start with `[ADHOC]` in `last_run.log`.

## How it works

The game uses four layers of the PSP network API; each is emulated:

| Layer | Calls | Emulation |
|---|---|---|
| Wlan / net helpers | `sceWlanGetEtherAddr`, `sceNetGetLocalEtherAddr`, `sceNetEtherNtostr` | a virtual MAC per installation ([below](#one-mac-per-installation)). The game asks for it after every save load; this opens no socket |
| Ad-hoc control (adhocctl) | `Init/Term/AddHandler/DelHandler`, `Create/Connect/Join/Disconnect/Scan`, `GetScanInfo/GetPeerList/GetPeerInfo` | a "group" is a name; peers advertise their group in beacons. Events (connect, disconnect, scan) are queued and delivered to the game's handlers |
| Matching | `MatchingInit/Create/Start/Stop/Delete`, `SelectTarget/CancelTarget/SendData/SetHelloOpt` | the lobby state machine: hello, request, accept, established, leave, cancel, data and ping/timeout, as events on the game's callback |
| PDP / PTP | `PdpCreate/Send/Recv`, `PtpListen/Open/Connect/Accept/Send/Recv/Flush/Close` | PDP is a datagram per call; PTP is a TCP-like reliable stream (connection ids, go-back-N retransmission, partial sends) |

Messages larger than 1.3 KB (the lobby hello is 4.7 KB) are split into 1.1 KB `T_FRAG` packets and reassembled by the receiver, because IP-fragmented datagrams are dropped by many routers (a home router's loop-back NAT did exactly that). Transport: one UDP socket and one network thread. In LAN mode the socket takes the first free port from 27312 and sends to the LAN, loopback and listed peers; in Internet mode every packet goes to the relay server. Packets start with `DSAH`, a type, the sender's MAC and a body
length. Types: beacon (nickname, group, wanted frame rate, known peers), PDP, matching, PTP. Beacons go out twice a second, and at once
when the player changes the group, the server answers for the first time or somebody comes into the group. On a LAN they
go straight to every known player; the search (every port from 27312 on this machine, by broadcast on the network, and the listed
peers) runs twice a second while nobody is known and every 5 s after that. The search includes the own port number: on another
machine it is the most likely one. A peer is dropped after 10 s of silence.

Guest callbacks never run on the network thread. They are queued and run on a game thread, from
`sceKernelCheckCallback` and the vblank wait (`psp_adhoc_pump`), because they call back into recompiled code.

Details worth knowing when changing it:

- A matching request that is still pending (sent, received, or accepted but not yet established) stays until it is
  accepted or cancelled, as on a PSP: both sides ping each other every second while it waits (a ping flag marks it as
  pending), so a host may take as long as it likes to start a room. Only when a side's pings stop for 10 s is the other
  side told (cancel for a requester that is gone, timeout for a target that is gone); a pending ping to a side that has
  no such request is answered with a cancel, so no stale entry is left when a cancel is lost.
- The lobby's hello (4.7 KB) goes to the whole group, and in Internet mode the server copies it to everyone in the room, so it is most of
  what a lobby costs. It is sent every second in the first 10 s, for 3 s after its content changed and while a member's pings get lost (a
  hello is lost with any of its pieces); otherwise every 2.2 s (the game asks for one in 5 s and gets the event of an unchanged one
  every 2 s at most). A player who comes into the group gets it straight away, addressed to it alone, three times a second apart. With
  one other member and a direct path to it, the hello takes that path. `PSPRECOMP_ADHOC_HELLO_OLD=1`: every second.
- The game checks every peer with `sceNetAdhocctlGetPeerInfo` and drops anyone whose `last_recv` (game clock) is older
  than 20 s, so the field is filled from the beacon time.
- After the PTP handshake the game keeps opening new sockets on the same ports whenever a connect fails. A SYN with no
  listener must be refused (RST) so it retries, and every packet carries a connection id so replies reach the right
  socket.
- `sceNetAdhocPtpSend` is `send()`-like: it queues what fits in the socket's buffer and writes the count into `*size`
  (0 on would-block). The game adds that count to what it has sent.
- Struct layouts follow PPSSPP: scan info 28 bytes, peer info 152 bytes, PDP stat 20, PTP stat 36 (the last two are
  unchecked against the game).

## Battle protocol

What the two PSPs exchange during a Communications fight (Group Battle; found with `PSPRECOMP_NET_TRACE=1`):

- Before the fight, over PTP (ports 0x64-0x66): the setup and each player's data (20 KB blocks on 0x64, a 4-byte hello
  and a 64-byte answer on 0x66).
- During the fight, nothing but pad input, over PDP port 0x67: every frame one 36-byte datagram to every peer. The
  battle's net object (EBOOT `FUN_0890D664`, called once per frame) reads the pad itself (`sceCtrlReadBufferPositive`),
  packs it into a 16-bit input word for frame `seq` and sends the newest 8 words (so a lost datagram is covered by the
  next ones), the oldest frame of that window, and the game's checksum with its frame (every 10 frames). It then plays
  frame `frame` if every player's input for it has arrived: it copies the inputs into the pad manager's per-player slots
  (`[0x089D6008] + 96 x player`, +64) and returns 0; otherwise it returns 1 and the battle waits for a frame. 2 = no
  battle, 3 = the checksums disagree (the match ends).
- The run-ahead (`seq - frame`, the local input delay) is 0 on a LAN. The pad is read only while
  `seq - (last frame played) < 4` (`FUN_0890D214`), so during waits the input can get up to 3 frames ahead, and stays
  there. That is the latency the stock game absorbs. Input Delay N holds the battle back at the start until the input
  runs N frames ahead (`FUN_0890D524`, "is this frame's input here", answers no) and raises the limit to 4 + N.
- A tag team battle (docs/tag-team.md "Multiplayer: N-player lock-step") replaces this with the runtime's own protocol on every member
  (the game's dispatcher `FUN_0890C5BC`): every member sends its input words to everyone, only the fighters' drivers are waited for.
- Both copies simulate the whole fight from the same inputs; nothing of the state is sent. So any difference in the
  simulation (an uninitialised value, a host-side random number, a frame-rate fix that depends on local timing) is a
  desync. The negotiated frame rate (both play at the lowest rate either asked for) is what keeps the step identical.

(The rows of the table below, and `mp_test.py`'s `NET_INPUT_DELAY` runs, measured the OLD input-delay hook in `netplay.cpp`, which is retired; plain battles are measured in "Battles: our pad link".)

### Testing (two copies, headless)

`tools/mp_test.py --work-a W1 --work-b W2 [--env 'PSPRECOMP_NET_LAG_MS=100 PSPRECOMP_NET_INPUT_DELAY=3'] [--secs 60]` boots
two copies on this machine (LAN mode, no window: `SDL_VIDEODRIVER=offscreen` with the NVIDIA EGL vendor file, private
settings and memory stick copies), walks both into a fight (A: Communications Mode > Group Battle > Create Room (Custom);
B: Search for a Room, join; A starts; A takes Party A, B Party B; Tournament; both pick Lightning; Enter Battle; Next until
the lock-step runs), presses a fixed list of moves on both through the debug socket, and prints the waits, the lead and
the desync summary of each copy. `--env-a 'PSPRECOMP_NET_PERTURB=600' --expect-desync` is the desync-check self test.
Results (30 fps, 60-120 s of moves each):

| Case (`PSPRECOMP_NET_*` on both copies) | Waits | Lead A / B | Desync check |
|---|---|---|---|
| (old netplay.cpp hook) none, Input Delay Off | 0 % | 0 / 1 | 3600 frames, 0 mismatched |
| none, Input Delay 3 | 0 % | 3 / 3 | 1800 frames, 0 mismatched |
| LAG_MS=100 (200 ms round trip), Off | 33 % | 2-3 / 2-3 | 1200 frames, 0 mismatched |
| LAG_MS=100, Input Delay 3 | 0.1 % | 5 / 3 | 1800 frames, 0 mismatched |
| LAG_MS=60 JITTER_MS=40 LOSS=2, Input Delay 3 | 0.1 % | 5 / 4-5 | 1760 frames, 0 mismatched |
| LAG_MS=60 JITTER_MS=40 LOSS=2, Off | 26-30 % | 2-3 / 2-3 | before the stick fix 3 of 6 runs desynced at frame 235 (see "Camera and stick") |
| none, A: PERTURB=600 | 0 % | 0 / 1 | both report frame 601, `fighter0.pos.x` first; the game's own check ends the match at frame 611 |

### Per-player settings must not reach the simulation (7 Dec, player reports on v0.1.35)

Three lock-step matches between a Windows PC and two phones split, two of them at frame 164. The PC had **Free camera
off** (`CAM_FREE=0`), and so did one of the phones. That setting skipped the camera hooks altogether (`camera.cpp`), and
the tag team's once-per-frame step (`dissidia_tagteam_frame`: line-up plan, partner spawns, end of the intro hold, KO
handling) and its camera manager pointer come from the camera update, so such a copy never ran them. Frame 164 (5.4 s) is
where the intro hold starts: a copy whose plan has run (and found no partner to wait for) and one whose plan never ran do
not hold alike. Two copies with the setting off stay in step with each other, but the CPU partners never come in on
either (offline too), and a 1 vs 1 Duel is never decided: the third report split about 6 s after its knockout, in the
end-of-battle scene, which is each machine's own.

- The camera hooks are installed with the free camera off as well; the stick, the camera hold and the wall handling do
  nothing then. `PSPRECOMP_CAM_FREE_HOOK_OLD=1`: old.
- Settings that change what the simulation does fall back to their default online, on every copy: Full-angle analog
  movement and Analog walk (`input.cpp`), the CPU play of added characters (`CPU_EXTRA_FIX`, `roster.cpp`). The player's
  choice still applies offline. `PSPRECOMP_ONLINE_INPUT_OLD=1`: old.
- The same end-scene split happened with the camera on in an online Team battle with **no partners** (one fighter per
  side): nothing ever set the battle "decided", so the lock-step ran on into the finish. Such a battle is now over once a
  slot fighter is out of HP (`lone_ko_decided`, `tagteam.cpp`; `PSPRECOMP_TAGTEAM_LONEKO_OLD=1`: old). Regression:
  `tagteam_test.py --only mp_ko_decided`.
- A saved "1 vs 1 Duel" lobby was thrown away when read back from `settings.ini` (mode 0 was rejected).
- **A new setting or option that gates a hook needs this check:** what else does the hook run, and does any of it change
  guest state? Regression: `tagteam_test.py --only mp_view_settings`.

### Camera and stick (the jitter desync, fixed)

Three of six runs with 60 ms + 0-40 ms jitter + 2 % loss and Input Delay Off once desynced at frame 235, right after copy
A's first stick input, with identical inputs on both copies; a tag battle desynced the same way when a fighter got up from
a knockdown with the stick held (yaw -1.99 on one copy, -1.15 on the other). Cause: **the runtime turned every player's
stick by the local view.**

- The stick reaches the battle like this: the net object (`FUN_0890D664`) reads the local pad and packs it into the 16-bit
  input word (`FUN_0890CE58`), which runs the stick processor `FUN_08872138` on the local stick; only its 4 virtual D-pad
  bits (0x1000-0x8000) are sent. Every machine unpacks every player's word into the pad slots (`FUN_0890D090`: each axis
  becomes 0x00 / 0x80 / 0xFF) and runs `FUN_08872138` again on each slot.
- `input.cpp` wraps `FUN_08872138` and turns the stick by `dissidia_camera_turn()`, how far this player's free camera
  (right stick) or held camera (no lock-on, e.g. after a knockdown or before the first lock) is turned from the game's
  camera, so that "up" goes into the screen. That ran for the slots too: on each machine both fighters' sticks were turned
  by that machine's view, which differs between the players (and is advanced by the wall clock, also on held-back frames).
- Fix (`input.cpp`): in a lock-step battle (`FUN_0890CE58` has run in this battle, or the player is in an ad-hoc group) the
  turn is applied only inside `FUN_0890CE58`, to the local stick before it is packed, so it is part of the input every
  machine receives; the slots are processed the same way everywhere. Per fighter by construction: each player's own word
  carries their own turn, so a human-driven tag partner works the same way. Single player is unchanged (that path is not
  taken). `PSPRECOMP_NET_VIEW_STICK=1` restores the old behaviour for A/B tests.
- The game's own conversion does not read the displayed camera: with the left stick held in a single-player battle, gdb
  read watchpoints on the camera manager's matrix / eye / target (`[0x08B3D6B8]`, +0x00..+0x5F) saw reads only inside
  the camera update `FUN_08B3CA24` and its copy-outs (render camera `FUN_088A5F1C`, global camera `[0x089D5EC0]+0x720` by
  `FUN_08B3C0D8`), and the global copy is read by the render-matrix builders and two unidentified battle-overlay readers
  (`FUN_08B53C20` eye, `FUN_08ABBC48` matrix). Two copies with one player's view turned by the right stick while moving
  stay in sync (below), which a movement conversion through the displayed camera could not. So the camera module's view
  polish (free camera, hold, smoothing, own collision, wall fade, hitcam= and tag entrance close-ups) stays on in
  multiplayer; none of it is disabled.

Tests, 30 fps, two copies on one machine (`mp_test.py --rstick`: the usual moves plus right-stick turns on both copies while
the left stick is held; tag battles: the same with `PSPRECOMP_TAGTEAM=1`, 2 v 2 with CPU partners; runs that stalled under
the GPU load of other sessions are left out):

| Case | Old stick turn (`PSPRECOMP_NET_VIEW_STICK=1`) | Fixed |
|---|---|---|
| Group Battle, right stick, LAN | 2 of 2 desynced at frame 345, the game ended the match at 352 | 2 of 2 in sync (2100 frames each) |
| Group Battle, right stick, LAG 60 + JITTER 40 + LOSS 2 | (the run stalled) | 2 of 2 in sync (1446-1521 frames) |
| Group Battle, no right stick, LAG 60 + JITTER 40 + LOSS 2 | 2 runs: no position desync | 2 runs: no position desync |
| Tag battle, right stick, LAN | 1 of 1 desynced at frame 435, the game ended the match at 441 | 2 of 2 in sync (2094-2100 frames) |
| Group Battle, right stick, copy A's view on the opponent's camera (`PSPRECOMP_CAM_VIEW_SLOT=1`) | - | in sync (2100 frames) |

Without the right stick the old frame-235 desync did not reproduce in two runs with the old turn (the camera code changed
since; not investigated), so the right stick is the repeatable pressure: it makes the turn non-zero at once.

**Showing another fighter (view only).** The camera manager's slot table (`mgr + 0x6D0 + 4 * i`) is simulation state:
every update `FUN_08B3CA24` steps the camera of every lock block listed there (`FUN_08B3C760`, `FUN_08B3B4FC`), and
movement uses that fighter's lock-block camera (inferred from that test; the per-slot reads were not traced). Re-pointing a side's entry to show another fighter (a test in the
lock-step tree) split the positions at the first stick input. Which slot is *shown* is per viewer: the update picks the
slot whose lock block has byte `+0x125` set (`FUN_08B3B308`, index stored at `mgr + 0x8B8`). `camera.cpp`
`dissidia_camera_set_view_slot(i)` (`PSPRECOMP_CAM_VIEW_SLOT=<i>` for tests) shows slot `i`'s camera by writing its
eye / look-at (the update's copy at `mgr + 0x110 + 0x30 * i`) into the final eye, view only. That copy is the slot's raw
camera, before the manager's final blend / pull-in (a metre or so from the game's own framing of the same slot), and a
fighter needs a slot entry (made the same way on every machine) for his camera to be stepped at all.
The "lock block" is the fighter's camera controller (0x310 B, docs/battle-engine/camera-hud.md 1.1). Since 11 Dec the 1v1 check hashes both
slot fighters' controllers (`fighter0.camctl` / `fighter1.camctl`; pointers and the +0x124 word with the per-viewer +0x125 byte left out), and a
rollback resync patches them word by word. A desync that leaves the controllers apart re-splits the walks after the fighters have been repaired
(rollback-qa.md, fault_corrupt). `PSPRECOMP_NETSYNC_CAMCTL_OLD=1` (both players) = not compared, as before.

Diagnostics for the rare mid-battle `blockD00` / extra-fighter desyncs (30 Nov, branch d00; env-gated, both machines): `PSPRECOMP_NETSYNC_WIDE=1` keeps the last 64
frames and dumps the first bad frame as [NETDUMPX] (diff the two logs: words differ per fighter); in WIDE mode `[D00LOG] frame F fighter I addr +OFF: old -> new` also dates every
change of a fighter's +0xD04..+0xDFF block (the +0xD08..+0xD37 ground-effect queue left out); `PSPRECOMP_NETSYNC_XWATCH=<extra index>:<hex off>` arms the [MEM_WATCH] writer trace
on that extra's word (slows the game: the desync did not show with it armed, 0 of 13 runs). `PSPRECOMP_NETSYNC_RING=1` (11 Dec) keeps the same 64-frame ring and [NETDUMPX] dump of the first bad frame (tag rollback battles too) WITHOUT WIDE's extra hashed values (rng, brains, extras), so a split that needs the normal check's timing, or that WIDE's own end-of-match `rng` mismatch would hide, is still dumped word by word. WIDE's `rng` value is compared only while the fight runs (battle phase <= 3, 11 Dec): the match-ending finish is presented per viewer and draws rand() on one copy only, after the outcome is fixed (`PSPRECOMP_NETSYNC_WIDE_RNGFIN_OLD=1` = always compared). Findings: in `mp_div_stale_team2_lan` 2 of ~25 runs desynced on +0xD3C of extra1 (a
float, 5.0 on A vs 4.0 on B from frame 813 on, every other word equal; +0xD00 block = counter +0, queue +8..+0x37 (count at +0x38), +0xD3C float get/set pair `0x08A61BB0`/`0x08B30890`,
+0xD40 owner pointer; the ctor sets it to 0, it never changed in the 8 runs logged, so a rare setter call whose value differs) and, in another run, on extra1 +0x3C4 for 2 frames (the known uninitialised-FPU word).

Fixed 27 Dec, the `blockD00` split: +0xD3C is an effect timer. FUN_08851974 (fighter update) counts it down and at 0 reloads it with `effect LCG % 5 + 2` and spawns an effect; only some
characters use it (Tidus, charId 19: all six splits of one `mp_teams12` match). Camera-dependent code draws from the same LCG (0x09AFB89C), so the reload differed per copy. The three
effect functions of the fighter update now draw from a value made of the shared random word, the lock-step frame and the actor (`own_fx_rng`, framerate.cpp).
`PSPRECOMP_FXTIMER_RNG_OLD=1` = old, check `mp_fx_timer`.

Still open: some jitter / loss runs stall at the start of the fight (both copies at under 1 fps, no lock-step frames); not looked into.
## Mods that change a character (verified packs)

A player who uses a known pack (today: Bartz's Dissidia 1 moves, `mods/bartz-dff`) can play online with players who
never installed it: as soon as both are in the same lobby, the other game fetches what it needs from that player
(about 760 KB: the moveset, the models and the voice bank, as deltas against the retail 012 files every player has),
caches it in `<mods>/.net_cache/`, and uses it while a player of the group uses it. A player's own characters are not changed by it.
Only the player who wants the moves needs the Dissidia 1 disc.

The pack is only for that room (16 Dec). Once no player in this player's ad-hoc group uses it (the room was left, or the
others turned the mod off) for 3 s, and no fight is loaded, `net_packs.cpp drop_packs` takes it out again: the PACKAGE
index entries are put back as they read before the pack (retail, or this player's own mod of that file:
`PackageMods::restore_override`, host test `tests/test_package_mods_undo.cpp`), and the 'ablt' records, the 'chrl' / 'amas'
rows and the moves taught this session go back to the copy saved before the first pack went in (`roster.cpp
dissidia_net_tables_save / _restore`; a table the game has loaded again since is left as it is). The cache files stay
for the next room, and a pack still in use by another player of the group goes back in at once. The pack never changes this player's save or own
characters (16 Dec, user; any pack): its moves are not taught to a save record (the customize screens do not list them, `PSPRECOMP_NETPACK_TEACHSAVE_OLD=1` = taught as
from 11 Dec), and each character a pack changes gains nothing in that room: its save record is held as it was when the pack went in and put back when the pack
is taken out and before any save is written (`roster.cpp dissidia_net_records_hold / _put_back`, `saveguard.cpp`; no EXP / level / AP / learnt ability, so the pack's
level tables can neither teach its moves nor skip retail ones; `PSPRECOMP_NETPACK_RECHOLD_OLD=1` = off). Teaching is not needed for sync: the CPU fighters' records
are built from the host's gear snapshot (`[CPUGEAR]`), checked in game as joiner and as host. The host blocks a pack made
(a few KB) stay allocated. `PSPRECOMP_NETPACK_KEEP=1`: the old behaviour (kept until the game is restarted).

**Three players, one owner (20 Dec, user: desktop + Deck + RP6 stuck in the lobby).** Two players who both RECEIVED a pack from a third refused each other ("this game still has bartz-dff from another player of the group": `refusal()` counted a pack only for a player who uses it), and took it out when the owner's link blinked out of the group list (a relay link can be gone from it for seconds). Now a player whose pack list has it ready without using it (applied) counts as having it, both for the match check and for keeping it in the lobby, and a received pack comes out after every match (`[NETPACK] the match is over: received packs come out`) and goes back in at once if a player of the group still uses it: received packs are for the match. `PSPRECOMP_NETPACK_COREC_OLD=1`: old. Test: `tagteam_test.py --only mp_pack3_corec` (three copies, C owns it).

Nothing a peer sends is trusted. The packs a game accepts are compiled into it (`games/dissidia/net_packs.json` ->
`runtime/net_packs.inc`, written by `tools/netpack.py record`): every file with its size and SHA-256, the SHA-256 of the
retail file the delta applies to, and the abilities. The receiving game applies the delta to its own retail file
(`runtime/net_delta.h`: every copy bounds-checked, output capped at the listed size, inflate capped; host test
`tests/run_net_delta_test.sh`, run under AddressSanitizer with corrupted and hostile deltas), keeps the result only if
size and SHA-256 match, stores it under that hash (never a name a peer sent), and builds the ability records itself
from the list. So a peer can make another game use exactly the listed files and abilities, or nothing.

Who may start a match (`net_packs.cpp` `allow_match`, through the ad-hoc layer's match filter): a player who uses a
pack this game does not know (another version, an edited mod, a build that is not the listed one) or has not been
received and verified yet is refused, and a player who uses a pack only plays with players who confirmed having it. A
refused player is not shown in the lobby. Two players without packs play as before.

Transport: a side channel of the ad-hoc layer (PDP to the reserved port 0xD1D1, `psp_adhoc_side_*`), so the party
server needs no change. Messages: a manifest every second (packs in use, packs ready), requests and 1 KB pieces of a
delta (24 in flight, resent after 0.4 s, given up after 90 s). A sender serves only the deltas `netpack.py deltas`
wrote (run by `charmod.py build`) for packs whose files it has installed byte for byte (`<mods>/.net/<sha256>.dlt`).

Tested 16 Nov 2026 with two instances in LAN mode: A with the pack and Ascendant Lance / Soul Eater equipped, B with an
empty mods folder. B fetched and verified all six files in the lobby within seconds, the match started, A picked Bartz
and B Lightning, and both screens showed the same Brave and HP values through Ascendant Lance and Soul Eater. With
one of A's deltas altered (valid format, different bytes), B threw that file away and the two players no longer saw
each other in the lobby. Not done yet: an on-screen note telling a refused player why.

Adding a pack: build the mod, `netpack.py record <mods dir> <folder> --version N` (updates the JSON and the .inc), rebuild
the game. The recorded hashes must be what `d1_moves.py` / the mod build makes on every machine (they are deterministic
for the same discs: rebuilding from scratch gave identical files).

**A received pack must equal a native install (27 Nov, pack v2).** A native install changes the game's data through the mod's main.bin: the new `ablt` records and the character's `chrl` row (abilities learned per level, used by CPU records). A pack received online makes both locally from the compiled-in list: the records copy a retail record and get the listed command / type / phase and **CP / AP costs** (`cp`, `cp_mastered`, `ap`), and the `chrl` row is replaced by the listed one (`netpack.py record` reads both from the mod's built main.bin; `dissidia_chrl_set_row`). Before v2 the costs and the `chrl` row differed, so a Bartz CPU fighter had other abilities on a machine that got the pack online and the fights desynced. `[ABLT]` log lines show the table hash and the records. Test: `tools/mp_diverge.py --pack` (in `tagteam_test.py --baseline` as `mp_pack_bartz_internet`). `PSPRECOMP_NETPACK_COSTS_OLD=1` = the old behaviour. When a pack changes anything else a fight reads (another table), add it to the pack too, or the players desync.

**Follow-ups keep their `after` (10 Dec).** A record's +6 is the ability it follows up (roster_mainbin.py `after`, from the mod's name map, e.g. Bartz's D1 follow-up `091B` after `091A`). The received record kept the copied retail record's +6 (`0906`), so the CPU Bartz's moves differed and the fight desynced (NETSYNC `extras`, `mp_pack_bartz_internet`). Each pack ability now carries an optional `after` (`net_packs.json`, written by `netpack.py record` from the entry's `after`); `PSPRECOMP_NETPACK_AFTER_OLD=1` = the copy's own. The check's fixture `~/dissidia/tt/s2/packmods_bartz` is a mods folder from `d1_moves.py install` (`bartz-dff/{mod.json,install/}`, pack v7).

**Same model budget with or without the pack (11 Dec).** The model staging budget is fixed at boot. It used to follow only the installed mods' model files, so a player who received the Bartz pack online had retail's budget and the player with the mod installed a bigger one; the called-in members then loaded differently and the extras' first action started on one machine only (desync from frame ~167). The budget now also covers the largest `obj/` file of every compiled-in pack (`net_packs.inc`), and the tag-team load heap is sized for it. `PSPRECOMP_NETPACK_BUDGET_OLD=1` = old. The receiver also gets the pack's `amas` row (`netpack.py` writes it; `PSPRECOMP_NETPACK_AMAS_OLD=1` = off), and the pack's abilities are kept as placeholders in the save until the pack is applied, then taught for that session (`PSPRECOMP_NETPACK_TEACH_OLD=1` = off; 16 Dec: no longer taught to the save, see above).

## Persistent desync (27 Nov)

The desync check cannot repair a fight, it only reports it. A fight that stays out of sync is a different fight on each machine (a player can be stunned or unable to move on one of them while the others play on). The first three reports show a 6 s toast; after that a toast about every 5 s of mismatching says "Out of sync with another player: ... Leave from the pause menu" and the log has `[NETSYNC] still out of sync with <mac> after N mismatched frames` (N: checked frames). No automatic resync or match end yet (needs state transfer / rollback). `PSPRECOMP_DESYNC_TOAST_OLD=1` = only the first three reports.

When such a lock-step fight ends, its log goes to the developer (Settings > Network > Advanced > Send Sync Problem Logs; `PSPRECOMP_AUTO_DESYNC=0`):
the first 64 KB of the run log (build, settings, mods) and the part from 64 KB before the last line `[NETSYNC] battle begins`, at most 1 MB
(of a longer one the first and the last half; the line comes once per fight, a cut-in or the pause menu is no new one), with `setup.log` (64 KB), `settings.ini` and `env.txt`. About 0.1 MB packed. If the service does not
answer, one more try after 2 minutes, not while a battle runs. `PSPRECOMP_REPORT_DRYRUN=<folder>` writes the zip there instead.

## Skins

Added skins (loose-file-mods.md "Skins") work online without the other players having the pack. Every skin may be used: it only changes looks, and each machine checks that itself. Nothing is installed: a received skin is there for the match and is gone afterwards.

- **Sending** (`runtime/skin_net.cpp`, the class is tested without the game; `runtime/skin_share.cpp` runs it on the ad-hoc side channel). When a match starts, each player announces the skins of his first two fighters (SHA-256, sizes); the others fetch model, aura and picture in pieces of 1 KB, 64 under way per skin (four skins take about 8 s with 150 ms of lag each way and 2 % loss). Nothing a peer says is trusted: sizes are capped before anything is allocated (2 MB packed per skin, 4 MB per player), the hash must fit, and the model must pass the same checks as one from a pack, with the disc's travel and hit bones to the byte (formats.md). Assist models are not sent: assists wear their usual outfit online.
- **One decision for all.** Every machine must load the same models, because even a skin's hidden hit bones are only equal up to rounding, and the checksums of a fight compare to the bit. So the setup exchange (net state 8, `own_session.cpp` `skins_wait`) waits until the host has decided: a skin is used when every player holds it. The host decides at once when somebody reports that a skin failed its checks, and after 30 s at the latest (3 s when nobody has a skin and a player says nothing). A skin that is not used becomes the fighter's first outfit on every machine, its owner's too. "Receiving skins: 45%" shows while it waits.
- **A copy that cannot store skins** (full disk, unwritable folder; asked with `skins_net_room` as the match starts) refuses every skin, also those it holds from the last match, so nobody wears one and its player is told why.
- **Places.** Six object table rows are kept for this (250..255, ids 953..958, costumes 13..18); every copy has them from the start, with or without skins of its own, as rows without a fighter. A match fills them in the same order everywhere: each player's first fighter by address, then the second ones. More than six skins: the rest wear the first outfit. The files are in `mods/.net_skins` during the match (emptied after it and at every start).
- **Who wears what**: the game builds a side's record from the party table with `FUN_088FABA4`; there, and in `dissidia_tagteam_ffa_char_look` for fighters made in the battle, an owner's costume number from 5 up is replaced by the agreed place or 1.
- After the match, or 10 s after the other players are gone, the rows are empty again. The rounds of a Group Battle share one setup, so its skins stay until the last round is over. What was received stays in memory while the player is in the group and for 30 s after, so neither a rematch nor a short network drop sends anything twice. That a player *holds* a skin is forgotten after 2.5 s without them: they may come back as a new start.
- Not in PPSSPP-compatible play.

Log: `[SKINS]` lines (`this match: member 0 ... used`, `side 0 fighter 31: look 5 -> 13`). Messages: the top of `skin_net.cpp`. Test aid: `PSPRECOMP_TAGTEAM_TEST_SAVELOOK=<costume>` dresses every fighter of that copy. Host tests: `tests/run_skin_net_test.sh`.

## NT scenes (29 Dec)

A player with a Dissidia NT mod (nt-models.md "NT's intro, victory and defeat scenes") shares its animations and cameras with the other players of the match, who see them on their own (original)
models. Nothing is installed: files go to `mods/.net_scenes/`, are served for the match and deleted after it (and at the next start, should the game be closed in between). NT's models are never sent.

- **What travels**: `p_<code>.share` (`tools/ntmod/scenes.py` `share`), 0.3 to 0.7 MB per fighter: deltas (`netpack.py`'s format) of the models with NT's motions and of the camera rig against the disc's
  files, and the intro's camera. `runtime/scene_net.cpp` `scene_share_open` checks it like a skin (model checks, the disc's travel and hit bones). Only the scenes may differ from the disc's files (`skin_model_only_scenes`: the five motions `_900A _902A _910A _910B _911A`
  with the disc's travel; `skin_rig_only_scenes`: the shots `_010A _020A`), so no move of the fight and no camera that steers one can come in this way. The intro is at most 20 s.
- **Transport**: a `SkinNet` of its own with 12 places; every message has an `'N'` in front, which older builds ignore. Who has a fighter provides it; of several the one with the lowest address.
- **One decision for all** (`SceneMatch`): NT's intro is longer than 012's, so its length is part of the fight's clock. The setup exchange waits (`skins_wait`) until the host has decided. A fighter
  has NT's scenes when every player holds them and at least one who has them of his own has "NT Intro and Victory Scenes" on. A player with it off brings nothing, but sees what another
  one brings (from his own files if he has them): all must play the same fight. 012's when a player has an older build (3 s without a word in the group, `SkinNet::heard`; a host who has
  spoken there and only starts later is waited for up to 30 s, `PSPRECOMP_NT_SCENES_QUIET_OLD=1`: 3 s for him too), has another mod's model of that fighter, or has
  scenes from another version of the converter. Then every copy plays 012's
  scenes for that fighter, also one that has NT's (`scene_fits`, hooks_io.cpp): the pose moves the body's position (actor `+0x110`), which the desync check compares. The same goes for a teammate
  whose fighter is nobody's own pick (picks are what is agreed on).
- **The hold** (`nt_online_hold`, framerate.cpp): from motion time 140 on both fighters play on, each to the end of its scene, and everything else stands still. It starts and ends by the fight's own state
  in the battle's task pass, so every copy does so on the same frame. Both fighters must have agreed scenes (each player sees his own fighter first): a fighter without NT scenes keeps the match at 012's length.
- A copy held here reads nothing of the setup exchange, so the exchange's blocks are resent every 200 ms until acknowledged (own_session.cpp `kResendMs`; `PSPRECOMP_TAGTEAM_OWNREC_RESEND_OLD=1`: every
  10th frame, 400 times at most, which a fast copy used up in the hold and the match never started). Check: `mp_own_confirm`.
- What was received stays in memory while the player is in the group: a rematch sends nothing again.
- Not in PPSSPP-compatible mode.

- **The same bones on every copy** (`plain_file_read` in `hooks_io.cpp`, `nt_plain_words` in `nt_scenes.cpp`). NT's models, and the 012 models in a `.share`, have 30 or more bones behind the disc's (finger joints, tails, hems, effects),
  and the game keeps a count of them in the fighter (+0xA04) that the fight's checks compare. So in a session every fighter model that is **not** agreed (refused, switched off, a teammate's, a CPU's, a later tag-in's) is changed while the file is
  read: the extra bones become one BlindData block, which the game skips, their skin goes to the disc's bone above them (the rest pose stays the same to the bit) and their lines in the motions name no bone. The file on disk does not change, and
  mods made by older converters get it too. A fighter mod whose first bones are not the disc's is left alone (logged). Until 29 Dec (v26, v27) such a fighter desynced at frame 0.
- A scene model may be 6 MB (Onion Knight's, Cloud of Darkness's, Kefka's and Kuja's are over the 3 MB of a skin); the reason of a refusal is logged on the copy that refuses.

Log: `[NTSCENES] this match: fighter 7 (for100): received | own files | not used`, `obj/p_ten110_1p.gmo: the disc's bones for this match`, `received scenes of fighter 5 are refused: <why>`, `online: the intro is held | let go at frame N` (the same N on every copy). Test: `tests/run_scene_net_test.sh`
(`KEEP=<file>` keeps the program: `<program> <folder with the disc's obj/> <code> <share file>` checks a real one).

## Build id (26 Nov)

Both players should run the same build: a different one can desync (plans, line-ups, banters, lock-step state). Every build sends its git commit and a netcode protocol version to the other players: at the end of the pack manifest (once a second while in a lobby; `'V'` u16 protocol, u8 length, commit string - older builds stop reading before it and show up as "an older build") and, in a tag battle, as a `'TV'` message on the roster channel. The log has `[BUILD]` lines. A different commit with the same protocol only warns on screen ("Online: another player runs build X (netcode 2), this game build Y (netcode 2). Fights may desync."). A different protocol version refuses the match on both sides, like a mod pack mismatch ("no match with a player in the lobby: ..."). Bump `kNetProtocolReal` (`runtime/net_packs.cpp`) when a change makes lock-step play incompatible. `PSPRECOMP_NETBUILD_FAKE=<id>[:<protocol>]` announces another build (tests).

## One MAC per installation

The game knows a Friend Card by its owner's MAC and a number, and it makes a new number whenever the MAC differs from the one in the save.
With a new MAC at every start one friend would fill the list of 25 cards after 25 evenings, and the cards of others would be overwritten.
So the first start makes a random MAC and keeps it in the file `net_identity` next to settings.ini (a settings file with another name:
`<settings path>.net_identity`), with a hash of the machine. (No host-name hash: every Steam Deck is called `steamdeck`.)

- A game folder copied to another machine gets a new MAC there: a server throws out the older of two players with one MAC.
- A second copy that runs at the same time takes a random MAC for that run. The log says so.
- The MAC is not read from the save, because people share save files. A save that is used on two machines gets a new number at every change
  of the machine.
- Delete the file for a new MAC. Where the machine cannot be told from others (no machine id) or the file cannot be written, every start has
  another MAC.

The MAC is only a random number, but it stays the same: the players of a room see it, and the party server logs it with the address and the
nickname (kept 90 days by default).

## The party server

`tools/adhoc_relay/` ([README](../../../tools/adhoc_relay/README.md)) is a small C++ UDP relay. A client registers into a
room with a cookie handshake (so a forged source address cannot make the server flood someone), then the server
copies its beacons to the rest of the room and its PDP / matching / PTP packets to the player whose MAC is the
destination (everyone else for the broadcast MAC). Packets are forwarded untouched; the client sends one copy and
the server fans out, so a 10-player room costs each player the same upstream as two. Per-client rate limits and a
32-player room size protect it. The client keeps the registration alive with a hello every second and treats 5 s of
silence as a lost server. It looks the server's name up at the start and again while the server does not answer (at once, after 5 and 10 s, then
every 20 s), in a thread of its own: a slow name server never holds the packets of a fight back. `party.schindlershadow.com` runs it as a user
service on a home server, with UDP 27500 forwarded; run your own with the README's two lines and point Server at it.

## PPSSPP compatible mode (`pro`, 3 Dec, opt-in)

A second transport that speaks PPSSPP's ad-hoc protocol on the wire instead of our `DSAH` packets, so this game can use a PRO ad-hoc server (PPSSPP's built-in one, `socom.cc`-style servers that still serve the classic protocol) and, in principle, play with PPSSPP. Select it with Settings > Network > Network > "PPSSPP Compatible" or `PSPRECOMP_ADHOC_MODE=pro`; it takes effect the next time the game calls `sceNetAdhocInit` (Communications mode). The DSAH / relay mode is the default and was not changed. Code: `runtime/src/hle/psp_adhoc_pro.cpp` (the transport), `psp_adhoc_pro_server.cpp` (the built-in server), `psp_hle_adhoc.cpp` (the dispatch only).

What is on the wire (all from PPSSPP's source, Core/HLE/proAdhoc*, sceNetAdhoc*, AdhocTransportP2P.cpp):
- **Lobby (TCP 27312 to the server).** Login: opcode 1, MAC (6), nickname (128 bytes), product code (9 chars, as the game gave `sceNetAdhocctlInit`: ULUS10566; the server crosslinks the EU codes to it). Then connect group (2 + 8-byte name), disconnect (3), scan (4), ping (0) every 2 s (the server drops a silent client after 15 s). The server answers with connect (nickname + MAC + IPv4 of every player already in the group, and of the newcomer to the others), connect-bssid (6; ends the connect), disconnect (IPv4), scan results + scan-complete, chat. The MAC <-> IP map is built from these; a datagram's sender MAC is looked up by its source IP, so two copies on one host need two loopback addresses (`PSPRECOMP_PRO_BIND=127.0.0.2` / `.3`), exactly PPSSPP's limit.
- **PDP.** A real UDP socket per PDP id bound to `port + offset` (default offset 10000: the game's port 0x64 -> UDP 10100); the payload is sent raw (no header) to the peer's IP : `port + offset`. With "UPnP use original port" the offset is 0 toward public IPs (PPSSPP applies it only together with UPnP). Datagrams from IPs that are not in the group are dropped.
- **PTP.** Real TCP: listen / bind on `port + offset`, non-blocking connect with PPSSPP's retry / refuse rules (a peer the server never announced = "nobody there": refused after `retry_int * (retry_cnt + 1)`), accept maps the peer's IP back to its MAC, send / recv are plain `send` / `recv` (0 bytes with a non-empty read = disconnected).
- **Matching** (on the matching port, inside PDP): byte opcode (PING 0, HELLO 1, JOIN 2, ACCEPT 3, CANCEL 4, BULK 5, BULK_ABORT 6, BIRTH 7, DEATH 8, BYE 9) then little-endian int32 length and the data; ACCEPT = opcode, optlen, sibling count, data, sibling MACs; BIRTH / DEATH = opcode + 6-byte MAC; PING / BYE = 1 byte. The state machine (peer states OFFER .. CANCEL_IN_PROGRESS, hello / keep-alive timers, time-outs, request / accept / cancel rules per mode, DATA_ACK made locally, the discard of hellos from a peer in the middle of a join) is PPSSPP's. `tools/pro_wire_check.py` checks a capture against these layouts.

Options (Settings > Network > "PPSSPP Compatible", saved in settings.ini; every one has an environment variable that wins over the saved value):

| PPSSPP option | here | env |
|---|---|---|
| PRO ad-hoc server (presets, custom) | PRO Adhoc Server: socom.cc / localhost / Custom + Server Address (`pro_server`) | `PSPRECOMP_PRO_SERVER=host[:port]` |
| Enable built-in ad hoc server | Built-in PRO Adhoc Server (`pro_builtin`; this copy hosts TCP 27312 and connects to it from its LAN address) | `PSPRECOMP_PRO_BUILTIN_SERVER=1` |
| Port offset | Port Offset, 0..60000 (`pro_offset`) | `PSPRECOMP_PRO_PORT_OFFSET` |
| Minimum timeout | Minimum Timeout, 0..15000 ms (`pro_min_timeout`): blocking calls wait at least this long | `PSPRECOMP_PRO_MIN_TIMEOUT_MS` |
| Forced first connect | Forced First Connect (`pro_forced_connect`) | `PSPRECOMP_PRO_FORCED_FIRST_CONNECT=1` |
| UPnP | UPnP Port Forward (the existing `net_upnp`; in this mode every PDP / PTP port, UDP and TCP, is forwarded: `psp_upnp_set_ports`) | `PSPRECOMP_ADHOC_UPNP=1` |
| UPnP use original port | UPnP Use Original Port (`pro_oriport`) | `PSPRECOMP_PRO_ORIPORT=1` |
| Nickname | Nickname (`pro_nick`; empty = the player name of the save) | `PSPRECOMP_PRO_NICK` / `PSPRECOMP_ADHOC_NICK` |
| MAC address | MAC Address (`pro_mac`; Cross = a new random one; a random one is made and kept at the first visit) | `PSPRECOMP_PRO_MAC` / `PSPRECOMP_ADHOC_MAC` |
| WLAN channel | WLAN Channel: Automatic / 1 / 6 / 11 (`pro_channel`; what sceNetAdhocctlGetScanInfo reports) | `PSPRECOMP_PRO_CHANNEL` |
| (ours) | Extras (this game only) (`pro_ext`) | `PSPRECOMP_PRO_EXT=1` |

Not done: the server-provided packet relay (aemu postoffice / "infrastructure" mode, ENet to the server) and everything that belongs to it (relay mode, UDP to the server, reliable relay datagrams, infrastructure DNS / username), the online server list (adhoc-servers.json), "show player port numbers", the simulated delay / jitter / loss options, network chat. The Settings page shows "Packet Relay / Infrastructure: Not supported yet".

**Extras (ours-vs-ours only).** Our own features that are not part of PPSSPP's protocol (the pad link of `comm_battle.cpp`, the NETSYNC checks, mod packs: the DSAH path's reserved side channels, PDP ports 0xFFF0 / 0xFF00+ / 0xD1D1) ride in this mode as one extra UDP port (0xFFF0 + offset) with the reserved port number as a 2-byte tag, only with `PSPRECOMP_PRO_EXT=1` / Settings "Extras". A PPSSPP peer never opens that port and drops them, but the pad link replaces the game's own exchange, so Extras must be OFF with a PPSSPP player in the session: then `PSPRECOMP_NET_LINK=0` is set (unless given) and battles use the game's retail exchange (one 36-byte PDP datagram per frame on port 0x67 + offset). Not in this mode: tag team / game-data beacons (`psp_adhoc_group_game_data`), the ping overlay, the pack match filter, frame-rate negotiation.

Tests (`tools/mp_test.py` / `mp_fast.py`, `--net pro`, optional `--pro-server host:port`): `python3 -P tools/mp_fast.py --work W --net pro --slot 5 --secs 120 --env PSPRECOMP_NET_LINK_LOG=1`: two copies on 127.0.0.2 / .3 log in to `tools/pro_adhoc_server.py` (started by the harness, packet log `pro_server_wire.txt`), create / join a room, start a Group Battle and fight: 3600 frames, 359 checks agreed, 0 frames waited, no mismatch; with PPSSPP's own built-in server (flatpak 1.19.3, scratch config dir, `--pro-server 127.0.0.1:27312`) the same (2700 frames, 270 checks, 0 mismatches). `MP_PRO_EXT=0` runs the retail-compatible subset (pad link off, only the game's own 36-byte exchange on the wire; the harness cannot see "in battle" without NETLINK lines there, read the wire capture instead). `PSPRECOMP_PRO_CAPTURE=<file>` writes every PDP datagram and server packet as hex.

Not tested yet: real latency / NAT, a third player, Android / Windows builds of this file (portable POSIX + Winsock shims, built here on Linux only). A real PPSSPP peer: next section.

### Real PPSSPP vs this game (stage 2, 3 Dec: `tools/ppsspp_vs.py`)

Flatpak PPSSPP 1.19.3 (scratch config, never the user's) against this game on one host: ours = pro mode, Extras OFF (`PSPRECOMP_PRO_EXT=0`, pad link off), retail 30 Hz logic, same disc (US ULUS10566); PPSSPP = its built-in pro server (127.0.0.1:27312), ours on 127.0.0.2 (`PSPRECOMP_PRO_BIND`).

Result, in the goals' order:
1. **Lobby: works both ways round that was tried** (ours hosts, PPSSPP searches): PPSSPP lists our room ("Ender", Customize), requests entry, ours accepts; the PTP connections (ports 100-102) are made, PPSSPP's player appears in ours and ours in PPSSPP's Party Select.
2. **Matching, party and setup records travel**: Party A / B picks, battle format ("Tournament", chosen on our side and shown on PPSSPP), both fighters in the line-up on both sides, Enter Battle, the pre-battle pages.
3. **The battle starts on both** (stage, fighters, HUD, the game's own PDP exchange, 36-byte datagrams on port 0x67 + offset, 30 per second, check word every 10 frames).
4. **Sync**: idle fighters stay in sync indefinitely (over 10000 frames = 5 min, every check agreed). With input it breaks, **first because of our own stick hook (found, FIXED)**, then at a smaller difference (open, see below).

**Found + fixed: `input.cpp` `dissidia_stick_process`.** For the exchanged pads of an online battle (the slots every machine fills from the 4 virtual D-pad bits of every player's word) the hook ran the game's own `FUN_08872138` and then OVERWROTE its output with `(ox, oy, 0, w)`, `w = (m - dz) / (1 - dz)` with our dead zone, so every walking step differed in the last digits from what retail (and PPSSPP) computes (first walking step: x `40C099C6` vs `40C09A60`, z `BEA60505` vs `BEA60479`; the game's check word sums the raw bits of both fighters' origin, so the check broke at the next multiple of 10). In pro mode with Extras off (`psp_adhoc_retail_mode()`, set at `sceNetAdhocInit`) an injected pad now only gets the game's own processing. DSAH / extras / link modes are unchanged (the old overwrite stays; it is part of the pad link's identical-bytes design). After the fix a walk of 60 frames (+ turning) is bit-identical on both sides.

**Also in retail mode:** FTZ / DAZ are set on the thread that called `sceNetAdhocInit` from init to term (`PSPRECOMP_PRO_FTZ=0/1` overrides; PPSSPP flushes denormals). It did not change the first divergence found below, so it is kept as the PPSSPP-like default only.

**Found + fixed (3 Dec, branch ppsspp-sync): the 1-ulp-class differences are PPSSPP's JIT arithmetic.** PPSSPP 1.19.3's x86 JIT (the default core) does not do the PSP's exact VFPU arithmetic our vendored interpreter does: `vdot` (quad) = SSE4.1 DPPS = `(p0+p1)+(p2+p3)` (sequential for the narrower ones and when its SIMD register cache cannot map the operands), `vtfm / vmmul / vhdp` = sequential `((p0+p1)+p2)+p3`, `vrcp` = `1.0f/x`, `vrsq` = `1.0f/sqrtf(x)`, `vsqrt` = `|sqrtf(x)|` (`USE_VFPU_DOT / USE_VFPU_SQRT` are false in 1.19.3; `vsin / vcos / vasin / vexp2 / vlog2 / vrexp2` are the same table-driven PSP results as our vendored ones: compared bit for bit on 2 M random inputs each against the flatpak's own `assets/vfpu` tables). In pro retail mode (Extras off) `h_AdhocInit` now switches our VFPU to that arithmetic (`PSPRECOMP_PRO_VDOT=jit`, the default there; `accurate` restores the PSP-exact one, `plain` / `pair` are experiment steps; restored at `sceNetAdhocTerm`). Not touched when Extras are on (our own lock-step keeps the exact arithmetic) and not a JIT-state model: the DPPS order is used for every quad `vdot`. Steps that were measured: plain float dots alone fixed the placement (`C14FFFF8`) and attack-start differences and left a walk difference at frame 240-282 (`vrcp / vrsq / vsqrt`); with all three (`jit`) six runs of 3100-4800 frames (idle, walks, attacks, jumps, dash, dodge, EX Mode on both fighters twice) stayed bit-identical (26 k frames, up to 131 s per fight; the game's own check word never failed), and with PPSSPP as host (`ppsspp_vs.py run --pp-host`) 2644 and 3163 frames, one earlier run diverged at frame 605 (`p0.y` 1 ulp in a jump arc; not reproduced; probably a `vdot` where PPSSPP's JIT had fallen back to the sequential sum because its register cache could not map the operands).

**Not done:** PPSSPP's IR interpreter / pure interpreter as the reference (`CPUCore` 2 / 0; the interpreter stopped answering the debugger earlier, so only the JIT was measured; a player on the interpreter would see `plain` dots and the PSP-exact `vrcp`, with IEEE `vrsq / vsqrt`), ARM64 PPSSPP (its JIT sums dots differently from DPPS: not measured), a JIT-state model for the 1-in-30k residue.

**Driving PPSSPP headless (what worked; Xvfb does not).** On Xvfb PPSSPP (GL or Vulkan) never starts its emulation thread ("CPU not started", black window; Vulkan needs DRI3). A headless Wayland compositor does: `tools/ppsspp_run.sh mutter` (mutter `--headless --virtual-monitor`), then `ppsspp_run.sh ppsspp ISO` with the scratch ini (GL backend, **software renderer**, VSync off, `RemoteDebuggerOnStartup = True`; the web debugger listens on a random port that is not 27312). Notes: the user's `~/.var/app/org.ppsspp.PPSSPP` is not used for config; the flatpak's Mesa still wrote shader-cache files under its `cache/` before `XDG_CACHE_HOME` + `MESA_SHADER_CACHE_DISABLE` were set in the launcher (the new entries were deleted again; `cache/mesa_shader_cache/index` was touched). The debugger API: use the raw client in `tools/ppsspp_ws.py` (PPSSPP sends fragmented text frames; the `websockets` package hangs on the handshake); `input.buttons.press` / `input.analog.send` for the pad, `memory.read` for state. `gpu.buffer.screenshot` fails headless; with the software renderer the framebuffer is real emulated VRAM (two 512x272 5551 buffers at 0x04000000 / 0x04044000) and `ppsspp_ws.fb_png` decodes it. A `cpu.breakpoint` stops the CPU on every hit (resume from the client at once); never leave one in the lobby (a stalled CPU for ~15 s drops the room: "Room has been deleted due to a connection error"). The interpreter core (CPUCore = 0) runs at ~2/3 speed with the software renderer and stopped answering the debugger after a while; the JIT core (1) was stable.

**Tools.** `ppsspp_vs.py nav|run|look|stop` (the Group Battle flow with ours as host, ~3 min to the fight, open-loop delays scaled by `--scale`), `ppsspp_trace.py trace|cmp` (PPSSPP breakpoint at `FUN_0890D664` -> `[RTRACE] f= clk= p0= p1=` lines, identical to ours with `PSPRECOMP_RETAIL_TRACE=1` `PSPRECOMP_NET_LINK=0`, `cmp` prints the first differing frame and the raw words around it), `ppsspp_run.sh`. Wire capture: `PSPRECOMP_PRO_CAPTURE` (ours; `pro_wire_check.py` on it: the PPSSPP side's PDP datagrams are the same 36-byte records as ours, the lobby records and PTP use PPSSPP's own formats; no tcpdump capture was taken, only ours).

**Retail-mode hooks of ours that stay active in a plain Group Battle (audit):** the stick processor (fixed above for exchanged pads), the camera module (view only; the stick turn happens in `NET_PACK` before the 8-way word is sent, so only what we send changes, not what we compute), `framerate.cpp` (30 Hz logic at the default 30 fps: the same simulation steps as retail), `netplay.cpp` (desync check, passive without Extras), `roster.cpp` / mods (off without a mod pack). Tag team / FFA / mods are not used in retail mode.

**4 Dec follow-up (branch ppsspp-120): a real user report (RP6 vs a Steam Deck on PPSSPP 1.20.4, "network sync failed").** What the RP6 log (APK of main 843fc1d8) showed and what was changed:
- **Cause 1 (the failure itself): the pad link was still offered.** `comm_battle.cpp` decided "link on" once at install (`[NETLINK] online battles on our pad link`), but retail mode only starts at `sceNetAdhocInit` (the `PSPRECOMP_NET_LINK=0` it sets came too late), so at the first battle frame this copy announced the link to a PPSSPP peer, held the game's own exchange for 5 s waiting for an answer that cannot come (`no answer from the other fighter's copy (an older build?)`) and sent nothing meanwhile: the PPSSPP side's game gave up waiting for pads (its "network sync failed"). Fixed: `link_on()` asks `psp_adhoc_retail_mode()` at every frame; in retail mode the link is never offered (no announce, no 5 s wait, no "older version" toast).
- **Cause 2 (would have desynced a few seconds later anyway): gameplay mods were active.** The save had the Bartz Dissidia 1 moves mod (`retail_moves.txt`: taught into the save record, 5712 `by_crc` overrides, Bartz models, a text override) and `[NETPACK]`. **Now retail mode turns every gameplay mod off:** decided at start from the saved / env settings (`psp_adhoc_retail_configured()`: mode `pro` and Extras off, `retail_gate()` in `hooks_io.cpp`; `PSPRECOMP_RETAIL_MODS=1` keeps the mods, tests only): mod folders (`mod_roots()`: by_crc / obj / text / xdelta overlays and code), loose overrides in the mods folder, `roster.txt` characters, the retail-moves teach, DLC mod folders, the xdelta tail and online mod packs (`net_packs`) are not loaded; `[MODS] PPSSPP-compatible mode (Extras off): gameplay mods are off in this run` is logged. **Kept (cannot change simulation state):** texture packs and HD textures (drawing only) and the Japanese voice pack (`voice_jp/`: sound only; the mod's own voice banks are dropped). A run started with mods and then switched to PPSSPP Compatible in the Settings cannot undo them: `sceNetAdhocInit` is refused (`psp_adhoc_set_retail_veto`, the toast says "gameplay mods are loaded in this run ... Restart the game") and the next start comes up with the mods off. In practice: with Settings > Network > "PPSSPP Compatible" + Extras off, mods are off for that whole run; switch the mode back (or turn Extras on) and restart to play with mods again.
- **Toast:** the misleading "the other player's game is an older version" is gone in retail mode; the first battle frame shows "PPSSPP Compatible match: gameplay mods are off."
- **Desync log (always on in retail mode, `retail_trace.cpp`):** a ring of the last 64 battle frames (net frame, battle clock, the raw origin words of both fighters = what the game's check word sums) is kept; when the game's own exchange reports different check words (`FUN_0890D664` returns 3) the log gets `[RETAILSYNC] ... differs from the other player's at net frame N`, the game's local check words (frame / value, net +0x1C) and the ring, and a toast "out of sync at frame N". `PSPRECOMP_RETAIL_TRACE=1` (+ `NET_LINK=0`) still prints every frame for `ppsspp_trace.py`.
- **PPSSPP 1.20.4 vs 1.19.3 (git diff of the tags; the Deck runs the flathub 1.20.4):** the x86 JIT's float code is identical (`x86/CompVFPU.cpp`, `CompFPU.cpp`, `Asm.cpp`, `RegCacheFPU` apart from a dropped unused parameter: no change; `MIPSVFPUUtils.cpp` only masks a shift count in `vfpu_sin / cos` for huge exponents (UB fix), `USE_VFPU_DOT / SQRT` unchanged), JIT block building is unchanged for the default options (branch continuation was already off in 1.19.3 (`continueBranches = false`), the removed code was dead), `sceCtrl` only changed who calls the vblank hook, `sceNetAdhoc.cpp` grew the aemu "postoffice" relay paths (not used in P2P mode). The IR interpreter (`CPUCore = 2`) changed but is not the Deck's core. So **no new arithmetic mode is needed**: `PSPRECOMP_PRO_VDOT=jit` is right for 1.19.3 and 1.20.4 alike; there is no "PPSSPP version" setting.
- **aarch64 (RP6): `tests/vfpu_retail/run.sh`** runs the runtime's own `vfpu_*` entry points in the retail configuration (jit arithmetic, FTZ/DAZ or FPCR.FZ on) over seeded random states that include denormals, infinities and tiny products (40 ops: vadd .. vtfm / vhtfm / vmmul / vrcp / vrsq / vsqrt / sin / cos / exp2 / log2 / asin / conversions, with prefixes) and prints a hash per op; `ARM=1 ADB_SERIAL=... tests/vfpu_retail/run.sh 100000` builds it with the NDK (aarch64, `-ffp-contract=off` like the runtime), runs it on the RP6 in `/data/local/tmp` (nothing installed) and compares: **all 40 hashes identical to x86-64** (100 k random cases per op; NaN results are canonicalised, since x86 makes 0xFFC00000 and ARM 0x7FC00000: unreachable in a sane fight). On x86 it also compares `vdot` (2, 3, 4 lanes), `vrcp`, `vrsq`, `vsqrt` with the SSE instructions PPSSPP's JIT emits (`DPPS`, `DIVSS`, `SQRTSS`): 0 mismatches. The runtime is built with `-ffp-contract=off` on ARM (otherwise clang fuses `a*b+c`), the float -> int conversions of the recompiled code are explicit (`psp_cvt_w_s`), and our NEON / SSE fast paths (`psp_vfpu_fast.h`) step aside for the dot products in retail mode (`bAccurateVdot` false) while the plain add / sub / mul / scale ones are IEEE-identical to the interpreter.

- **Sync against PPSSPP 1.20.4 (this host, x86-64; flathub 1.20.4 in a separate `FLATPAK_USER_DIR=~/dissidia/flatpak_1204` installation, the user's 1.19.3 untouched; scratch config; ours = host, Group Battle 1v1, Extras off, `PSPRECOMP_NET_LINK` NOT set (`ppsspp_vs.py run --link-default`), a synthetic gameplay mod (a zeroed `by_crc` override + `retail_moves.txt`) sitting in the mods folder, stick / button mash + R-chords for 120 s, `ppsspp_trace.py` beside it):** with the old build the pad link was announced and the fight never started properly; with the fix the match runs on the game's own exchange (`[MODS] ... gameplay mods are off`, `0 override(s) active`, no link announce, the "PPSSPP-compatible match" toast). Frame-by-frame comparison with PPSSPP's own trace: 1.20.4: run 1 (before the vfad / vqmul change) diverged at frame 894 by 1-2 ulp of fighter 1's origin and the game's own check word failed at frame 900 (the `[RETAILSYNC]` dump fired: frame, the four local check words, the 64-frame ring), run 2 diverged at frame 1887 for 3 frames then agreed again (no check failure), run 3 (631 frames, a KO) and run 4 (2374 frames) were bit-identical, run 5 diverged at frame 1644 (2 ulp of fighter 1's y, transient, the check word failed once); 1.19.3: one run, 3016 frames bit-identical (the earlier session's 26 k frames on 1.19.3 had one divergence in a PPSSPP-hosted run). So PPSSPP 1.20.4 shows the residue more often than 1.19.3 did (3 of 5 fights vs 1 of ~8 in all), even though its x86 JIT arithmetic is unchanged (see above): not explained. Every divergence is at the first 1-5 frames after a fighter starts moving from rest on sloped ground (x and z agree, the y word differs by 1-2 ulp, the rest of the move agrees again); the origin is written every frame by a generic vec4 copy (`0x089A3868`, called from `0x0883BD60`; movement writes come from `0x0883BF98` / `0x0883588C`, found with `tools/ppsspp_wtrace.py`: PPSSPP memory write breakpoints on the origin), so the arithmetic that differs sits in the position update before it (the ground-height / slope term is the suspect). Not found: it needs PPSSPP's inputs of that update (a debugger capture at a divergent frame) compared with ours; the likely cause class is still PPSSPP's register-cache-dependent choice between DPPS and scalar sums for a particular `vdot` / `vfad` site, which a per-instruction-site model of its block structure would have to reproduce. Harness notes: 4 of 10 PPSSPP-driven runs aborted on debugger-websocket time-outs while this host was at load 15-18 (the open-loop taps and `ppsspp_trace.py` compete for PPSSPP's single debugger thread; `ppsspp_ws.PP.call` now waits 40 s); the ones counted above are the complete runs.
**Stage 3 (relay) effort**: unchanged by this (a relay needs the aemu postoffice client, ~1 week); first the 1-ulp differences must be closed or a PPSSPP-vs-PPSSPP session over the same server kept as the reference for what "in sync" means for this game.

**7 Dec: the inline VFPU code broke compatible mode (v0.1.32 to v0.1.35), fixed.** The recompiled code's native VFPU ops (issue #159) are always PSP-exact and ignored the arithmetic switch of `h_AdhocInit`: matches with PPSSPP went out of sync at the first walking steps (z of a fighter 1 ulp off). A session on PPSSPP's arithmetic now runs at `g_vfpu_native = 1` (fast paths, no inline code); `PSPRECOMP_PRO_NATIVE_OLD=1` brings the bug back. Regression: `tools/ppsspp_compat_test.py` (`full_regression.sh` step `ppsspp`).

### ISO patch (xdelta) mods in PPSSPP-compatible mode, and the game-data check (5 Dec, branch ppsspp-xdelta)

**What stays on.** `retail_gate()` (`hooks_io.cpp`, mode `pro` + Extras off) used to turn every mod off. It now keeps the **ISO patch (xdelta) mods** (`mod.json` `"kind": "xdelta"`, the folders `mod_roots()` returns in this mode): they are the patched disc a PPSSPP player runs, so both sides can legitimately run the same patched game data. Kept: the patch's `install/` (by_crc) files, `package_tail.bin`, the patched EBOOT / overlay code and other changed disc files (`xmod_disc_path`), the code hooks (`dissidia_xmods_install`). Still off: our own gameplay mods (by_crc / obj / text folders, loose files in the mods folder, `roster.txt` characters, the Bartz Dissidia 1 moves teach, DLC mod folders, online mod packs). The `sceNetAdhocInit` veto (`g_gameplay_loaded`) counts only files that do not belong to an xdelta mod folder, so a run that started with an ISO patch may switch to PPSSPP Compatible without a restart. "xdelta" means exactly the patch that turns the retail disc into the patched disc: nothing else is added to the mod folder by the importer (the movies a patch made smaller are kept as the original on purpose: a movie cannot change the simulation).

**Same-mod check.** `xmod_fingerprint.cpp`: a 64-bit hash of every file the patch contributes (sorted `install/` without `textures/`, `usrdir/`, `package_tail.bin`, `code/eboot.patch` and the overlay ELFs), cached in `<mod folder>/fingerprint.cache` (key = sizes + mtimes), computed on a thread at start. Shown in Settings > Mods (*Game data fingerprint*: `Emendatus 11.18.26 (d1da72)` or `retail (no ISO patch)`), with the data hash and the patch file's SHA-256 prefix in the help text. `psp_adhoc_set_modinfo` (`psp_adhoc_pro.cpp`): in pro mode **with Extras on or off** every copy sends a "DMI1" datagram (flags, fingerprint, the patch name / data hash / patch hash of each patch; < 100 bytes) to the group every 2 s on the extra UDP port the Extras use (tag `0xFFF1`; the socket is created in retail mode too but only this tag is read there: no side channel, no pad link, nothing of the game's own traffic changes; a PPSSPP peer drops it). Result per player (`[MODINFO]` in the log, toasts, the Mods page help): same data = a note once; different = a toast every 12 s ("Game data differs: yours is X, Y's is Z. The match will go out of sync: both players need the same ISO patch") and a `[MODINFO] ... DIFFERENT game data` line; no beacon within 6 s = "PPSSPP or an older build: game data unknown" (a toast every 60 s that also names the patch you run and, when the check word has failed early, "their game data differs from yours"). The match is not blocked: the decision is the players'.

**Ours vs real PPSSPP: what could be found.** PPSSPP sends only the product code to the pro server (lobby login) and answers none of our extra datagrams, so there is no direct way to read its patch. Looked at: (1) the matching JOIN a PPSSPP guest sends (240 bytes of option data: the game's friend card, `FRNDCARD`, player name, message text, a few small values): two captures, one from a retail ISO and one from the Emendatus ISO, differ only in the 3 MAC bytes and one counter byte: no version, checksum or mod marker; (2) the hello option data (2416 bytes from our host; a PPSSPP-hosted hello was not captured: the `--pp-host` flow stalled at the party select in this session, left open); (3) the game's own check word: `FUN_0890D664` exchanges the first words at net frame ~10. **Reliable: (3).** A mismatch at net frame <= 30 (`kEarlyFrames`, `retail_trace.cpp`) on an idle start is different game data: the log gets `[RETAILSYNC] failed at net frame N (within the first 30): the other player's game data differs from ours (ours: ...)` and the toast reads "The PPSSPP player's game data differs from yours (yours: ...): check you both use the same ISO patch." (later mismatches keep the old out-of-sync text). The lobby shows what is known: "PPSSPP or older build: unknown" until the check word says otherwise ("looks modded" when we run retail, "differs from yours" when we run a patch). A character id that only exists in a patch (Aerith, charId 33) would show in the party / line-up records, but their layout was not decoded: not done.

**Tests (5 Dec, this host).** `mp_fast.py --net pro` (`MP_PRO_EXT=0`, Extras off, two copies, `PSPRECOMP_MODS` per side): same patch (Emendatus 11.18.26 both): both log `same game data`, the battle starts (`[RETAILBATTLE]`), no `[RETAILSYNC]`; different patches (11.18.26 against 11.11.26): both log `DIFFERENT game data` and the toast every 12 s. Ours (Emendatus 11.18.26, PPSSPP Compatible, Extras off) against the real PPSSPP 1.19.3 (scratch config, `ppsspp_vs.py`, a patched COPY of the US ISO kept in `~/dissidia/xdelta/emendatus_11.18.26.iso`, the user's ISO never written): 172 input steps (~2.5 min of fight), no `[RETAILSYNC]`, PPSSPP still in the fight, no "network sync failed". The same patched ours against PPSSPP on the unpatched US ISO: `[RETAILSYNC] failed at net frame 12 ... game data differs` and the "PPSSPP player's game data differs" toast. `tools/mp_test.py` `IN_BATTLE` now also accepts the new `[RETAILBATTLE] first battle frame` line, so `mp_fast.py` can walk to a retail-mode battle with Extras off.

## Not implemented

- **DONE 11-13 Dec (see "Rollback netcode" below: on by default for 1-on-1 and Group Battle since 13 Dec; tag team / FFA opt-in, open items in tag-team.md). Original text: TODO (large, not started; user 26 Nov): rollback netcode for high-ping play.** Players on mobile / carrier-grade NAT links play through the relay at 150-250 ms, where input delay (Network Delay) alone stalls or feels sluggish. See "Rollback: what it would need" below; the tag team lock-step (`tagteam_net.cpp`) would need the same snapshot / predict / re-simulate layer.

- `sceNetAdhocDiscover*` and game mode (`sceNetAdhocctlCreateEnterGameMode` and friends): the game imports Discover but
  nothing in Communications mode was seen to need it.
- Rollback (issue #66); see "Rollback: what it would need" below. Any form of authentication or encryption. A single
  relay host is a single point of failure.
- The Online Lobby (Communications Mode > Online Lobby) stops on a white screen: it jumps to `0x08A11ED8` in overlay 2,
  a function the analysis did not find (`[LOOKUP_MISS]`). Group Battle works.
- Infrastructure (WiFi access point) mode: the game does not use it.

## Rollback netcode (1-on-1 / Group Battle by default since 13 Dec; Settings > Network > "Rollback netcode"; issue #66)

**One netcode per tag / FFA battle (20 Dec, user: desktop on "All modes", Deck + RP6 on "1-on-1": lag without the delay icon, then a desync at a tag switch).** Each copy took the tag rollback switch from its own settings, so one copy ran rollback and the others lock-step (the rollback copy guessed 31 frames in 6000) and they split. Now every copy's build id (`TV`) carries `R` + can roll back + wants it; the host picks rollback when it wants it and every member can (its rollback engine is on), else lock step, and sends `TM` + the choice; no copy plays a frame before it has it (an older host: the copy's own setting). Logged as `[TTLOCK] netcode for this battle (the host's choice): ...`; a copy whose own setting differs gets a notice. `PSPRECOMP_TTRB_AGREE_OLD=1`: old. Check: `tagteam_test.py --only mp_rb_agree`. A badge at the top of the screen (`tagteam_hud.cpp` `netbadge`: ROLLBACK NETCODE / LOCK-STEP NETCODE, ping, input delay) shows which one runs; `PSPRECOMP_NETBADGE_OFF=1` hides it. The 1-on-1 pad link (comm_battle.cpp) still takes each copy's own setting.

**1-on-1 by default (13 Dec, user, v0.1.37)**: `rollback_setting()` (runtime/src/psp_settings.cpp) has three values, settings.ini `net_rollback`: `off` Off, `1v1` (the default, also no entry and the older builds' `0` / `1`, so a v0.1.36 player with it off gets it on) and `all`. 1-on-1 sets `PSPRECOMP_ROLLBACK=1` (1-on-1 fights and Group Battle) and `PSPRECOMP_TTROLLBACK` / `PSPRECOMP_TAGTEAM_FFA_ROLLBACK` to 0 (Tag Team and Free-for-all in lock-step); All modes sets all three; Off sets all three to 0. (12 Dec: opt-in everywhere; 11 Dec, never released: on everywhere.) At start-up, before anything else of settings.ini is applied (so also with no settings.ini at all), On sets `PSPRECOMP_ROLLBACK`, `PSPRECOMP_TTROLLBACK` and `PSPRECOMP_TAGTEAM_FFA_ROLLBACK` to 1 and Off sets them to 0; a variable already in the environment wins. The settings row lost "(experimental)" and its warning. Offline the engine's hooks (root runner, sim-task RNG, GE sublist guard, sound task) pass through: they act only in an online rollback battle.


**512 MB map (17 Dec, nt-installer)**: the GE stale-line table (`rollback.cpp` `GESTALE_WORDS`) was still sized for 128 MB, so a display list in the extra region read past it (`rb::ge_stale_line`, SIGSEGV within a minute of a forced-rollback 1-on-1). It is sized from `OFF_SPAN` now: forced rollbacks (`PSPRECOMP_ROLLBACK_FORCE=7`, `PSPRECOMP_NET_SIMLAG=100,20,2`) ran 120 s, ~800 rollbacks a copy, verify / FULLHASH counts as the older build's (37 / 3), with and without NT model mods. Open: on this build a tag battle with `PSPRECOMP_ROLLBACK=1 PSPRECOMP_TTROLLBACK=1 PSPRECOMP_TTRB_MISPREDICT=1` runs in plain lock-step (no `[TTRB]` line, 0 rollbacks); the older build (work_ntlvk) with the same variables does roll back.

**Switch (5 Dec, history)**: off by default (stalls, tag desyncs, Deck freezes) until 11 Dec. The setting (settings.ini `net_rollback=1`, warning in its help text) is turned into `PSPRECOMP_ROLLBACK=1` + `PSPRECOMP_TTROLLBACK=1` at start-up (the engine's hooks are installed then, so it takes effect after a restart); one switch covers 1-on-1, Group Battle and Tag Team. The environment variables win both ways (`=0` forces off).

**Different settings in one fight.** The two fighters agree on one mode while they announce the pad link (`comm_battle.cpp` `drain`): each PADS packet's flags byte says whether the copy runs rollback (2) and whether it can step down (4). Rollback needs both; if one has it off, the other steps down to lock step with its own Network Delay for this fight, before frame 0 (`[NETLINK] rollback netcode is off on the other copy: ...`, and a message on screen). The copy that has it off links only with a packet sent after the step down. This also works against an older build that has it off. An older build with rollback on never steps down; the copy with rollback off then ends the fight at once and says which setting differs, because the two modes check different values and the fight would end at the first check anyway. Watchers follow the leader's stream, which names the mode. Tag Team and Free-for-all have no such agreement: there every player must use the same setting.

Implemented in `runtime/rollback.cpp` (snapshots, re-simulation, resync) and `runtime/comm_battle.cpp` (prediction, pad exchange). Both
copies must run it. Only differences in memory are stored or sent.

- **Frame = one run of the battle scene's root task list** (30 Hz logic). No native stack needs saving: a re-simulation is a loop of root passes
  inside one call on the game thread, with draw/audio tasks skipped (framerate.cpp global step hook defers to `dissidia_rb_resim_active()`).
- **Snapshots are undo logs**: after each pass the tracked RAM pages are scanned (64-byte lines against a shadow copy, hot pages every frame,
  a slice of the cold pages per frame); only changed lines are kept with their old bytes, 48 frames deep. Measured: ~105 KB / ~1650 lines per
  frame, restore ~0.05 ms per rollback. Without the write journal (below) the cold slice is sized from a timed compare at battle start (`[ROLLBACK] page compare ... us`): about 1 ms
  of memcmp per frame (4096 pages on a desktop, ~330 on a Steam Deck), 3 ms while learning; `PSPRECOMP_ROLLBACK_SCAN_MS=<factor>` scales both.
  The first versions looked at all 21888 pages twice per root pass while learning and every frame for 600 frames after: 67 ms a frame on the
  Deck, 20 ms on the RP6 (a 240 Hz display runs 8 root passes per logic frame). Now only gameplay passes are scanned, the lock-step warm-up is
  60 gameplay frames (`PSPRECOMP_ROLLBACK_WARM`), and the state hash of those frames is kept (checks start at frame 10, not 170).
- **Prediction**: the other fighter's newest real pad is repeated. When the real pad differs, restore the undo records back to that frame and
  re-simulate to now (max `PSPRECOMP_ROLLBACK_MAX`, default 8 frames ahead). Input delay is 0 with rollback (the Network Delay setting is ignored; `PSPRECOMP_ROLLBACK_DELAY=<1..8>` brings a delay back) unless the other copy would have to wait for this copy's pads: each copy measures how many frames late the other's frames arrive (its frame at arrival minus the sender's frame at sending; per-second maxima, the smaller of the last two seconds so one hitch does not count) and sends it back in every pad packet; a copy's delay is that number minus `PSPRECOMP_ROLLBACK_MAX - 2`, at most 8 (so 0 until the other copy sees this one's frames 7 frames late, ~230 ms one way; up at once, down one frame after 3 s of a lower need; `[NETLINK] frame N: input delay a -> b (mine arrive L frames late there ...)`; `PSPRECOMP_ROLLBACK_DELAY_AUTO=0`: off). Until 10 Dec the delay came from the ping (half the smoothed ping plus its jitter, `PSPRECOMP_ROLLBACK_DELAY_PING=1`): Deck vs Pixel on Wi-Fi it went to 8 at every battle start on a ~400 ms ping spike and took ~60 s to come down, while neither copy ever waited for a pad. Each copy picks its own: it only decides how early its pads reach the other copy. **Time sync** (10 Dec): each pad packet carries the sender's frame and how many frames late the other copy's frames arrive there; half the difference of the two copies' numbers is how far a copy runs ahead (the trip cancels out). A copy ahead by more than 0.75 frame shifts its 30 Hz schedule 3 ms later per gameplay frame until within 0.25 (`[NETLINK] frame N: time sync: ...`; at 30, where the vertical syncs pace the fight, their grid moves instead; `PSPRECOMP_ROLLBACK_TIMESYNC=0`: off). Without it the copy that got ahead (an earlier battle start, a hitch past 100 ms on the other copy, which restarts that copy's 30 Hz schedule) stayed ahead: Deck vs Pixel on mobile data, the Deck guessed 1686 of 1765 frames of the Pixel's input, the Pixel 310, and every stick change of the Pixel's player rolled their fighter back 2-4 frames on the Deck. Test aid: `PSPRECOMP_TEST_TS_HITCH=<frame>:<ms>`.
  Re-simulation costs ~3.5-5 ms per frame. Rollbacks never cross a loading barrier (file IO): lock step until the pads before it are in.
- **Re-simulated frames draw nothing** (10 Dec): the re-simulation runs each frame's draw tasks (their state is game state) but not the frame end, so
  every re-simulated frame's display list went into the frame being built: the frame after a rollback drew the scene 2-8 times (11650 3D draws
  instead of ~2300, the HUD as often), older copies on top, so fighters and camera jumped back for a frame, and the present check then held the
  next frames back (they had 'lost' 80 % of the draws: the rollback felt like an fps drop). Lists enqueued while `g_ge_resim` is set now run for
  their state only (matrices, vertex / index pointers, transfers, signals; `psp_ge.cpp` skips PRIM / SPLINE). Forced rollbacks every 8 frames at
  90 fps, unchanged pads (`PSPRECOMP_INTERP_TRACE=1`, `tools/rb_view.py`): frames held 512+ -> 0-2 per copy, model jerk p99 50 -> 1.8 (no
  rollbacks: 0.7-1.6), 3838 -> 4775 frames shown in 40 s. `PSPRECOMP_ROLLBACK_DRAW_RESIM=1`: drawn as before. The rig's frame rate is `MP_FPS`
  (mp_test.py writes it to settings.ini; `PSPRECOMP_FPS` does not reach the copies): at 30 fps there are no drawn-only frames and none of this shows.
  Jerk of the 5 drawn frames after a rollback (same runs): fighters 1.3-1.5 -> 0.5, camera 0.35 -> 0.2 (no rollback: 0.08 / 0.04). What is left:
  lines only the drawn-only passes write (presentation steps between gameplay frames) go back k frames with the undo and nothing re-runs them.
  `PSPRECOMP_ROLLBACK_KEEP_DRAWN=1` (opt-in) gives them their live value back after the re-simulation: camera 0.2 -> 0.14, but fighters 0.5 -> 1.1
  (and worse away from rollbacks), so one of those lines is the drawn pose's input; not on by default.
- **Camera smoothing after a rollback** (10 Dec, user: "the entire stage and camera jerk with the enemy"): the lock-on camera frames both fighters,
  so a rollback that moved the enemy to where it really is moved the camera with it in one frame and the whole stage jumped. camera.cpp now keeps
  the camera going where it was going (eye / target last shown plus their last step) and fades the difference to the corrected camera out with
  `PSPRECOMP_ROLLBACK_CAM_SMOOTH_MS` (default 70; 0 = off): the stage glides, only the enemy snaps. View only (the final eye / target on the stack,
  like the stick turn; never in a re-simulated pass); a jump over 2.5 m (a cut) goes through. `[CAMRB]` counts the smoothed corrections. 90 fps,
  80 ms one way +-25, 2 % loss: camera jerk of the 5 drawn frames after a rollback 0.36 -> 0.19 (p95 1.5 -> 1.0; no rollback: 0.03), 0 differing checks.
- **Fighter smoothing after a rollback** (28 Dec, user: "going back and forth every few frames of movement"): a correction put the other fighters where they
  really are in one frame, against the direction they moved. rollback.cpp `glide` takes each fighter's place before and after the re-simulation and hands the
  renderer the difference (`ge_draw_set_shifts`: added to the draws whose world matrix stands at that fighter), fading out with
  `PSPRECOMP_ROLLBACK_GLIDE_MS` (default 70, as the camera; 0 = off). The overhead bars, target lines and mini map follow (`dissidia_rb_glide`). View only, the
  game's memory is not touched; a correction over 3.5 m (a teleport) and a resync go through. `PSPRECOMP_ROLLBACK_GLIDE_LOG=1`: `[RBGLIDE]`. Check
  `mp_rb_glide` (`PSPRECOMP_NET_SIMLAG=40,15,0`): largest jolt 0.905 -> 0.410 m, 0 differing checks; fails with `PSPRECOMP_ROLLBACK_GLIDE_MS=0`.
- **The interrupted frame draws nothing** (drawn-only frames; with the frame replay the list is sent at the end of its own frame, frame-rate.md "Input",
  and no rollback comes between): a frame's display list is enqueued in the next pass, and a rollback runs at that pass's start, so
  the list of the frame it interrupted was built before it and run after it. The undo and the re-simulated passes had changed what that list
  uses (its matrices / sublists went back to the rollback point, and the re-simulation does not build them again), so that one drawn frame
  showed the fighters and the camera at the frame rolled back to (90 fps trace: the fighter drawn 0.46 m back, the camera 0.25 m). The
  rollback now passes that frame's list tag to the render queue (`g_ge_stale_seq`): the list runs for its state only, like a re-simulated
  one, and the present check holds a frame buffer the newest frame did not draw into (it still holds the frame from two before), so the
  frame before stays on screen once more instead. `PSPRECOMP_ROLLBACK_DRAW_STALE=1`: drawn as before. 90 fps, 80 ms +-25, 2 % loss, both
  copies: presents showing an older frame than the one before 96 -> 0; model jerk of the 5 drawn frames after a rollback 1.2 / 2.6 -> 0.1-0.7
  (the rest is the enemy's own correction), camera 0.4-0.5 -> 0.05-0.1 (no rollback: 0.05); 0 differing checks. `pres_back.sh`-style check:
  count `[PRESENTED]` lines (`PSPRECOMP_INTERP_TRACE=1`) whose list tag is lower than the one before.
- **Stick hysteresis**: the other copy guesses a pad as the last one it got, so every change of the stick bytes is a wrong guess and a
  rollback there (online walking follows the stick's true angle, so the bytes matter). A touch stick moves a step or two nearly every frame
  under a resting thumb. Each copy keeps the stick it last played until it moves more than `PSPRECOMP_ROLLBACK_STICK_HYST` steps (of 255)
  on an axis (default 6, about 3 degrees at full tilt; letting go goes through at once; 0 = off). Desktop A/B, 50 ms one way, one copy's
  stick wobbling +-3 (`PSPRECOMP_TEST_STICK_NOISE=3`): the other copy's rollbacks went from 428 to 104 in 45 s. The 900-frame `[NETLINK]`
  line counts the wrong guesses by cause (buttons / stick only) and the samples the hysteresis held.
- **Desync repair** (never blocks, never ends the battle): a periodic state check (every 10 frames) that differs makes both copies log which hashed
  values differ (`VALS` messages: `[ROLLBACK] frame N: k of M hashed values differ ... name: here, there`), and the second fighter asks the first
  for a resync. Neither copy stops: each builds a snapshot of the hot pages as they were after the checked frame (live pages with the undo
  records put back, in a copy), the first fighter sends 16-bit hashes of every line (406-byte messages, 32-bit page numbers since 17 Dec), the second
  compares (the hash leaves guest-pointer words out), asks for the lines that differ while the hashes are still coming (NEED / DATA, <= 6 lines a
  message) and, when all are in, goes back to the frame, copies the differing words (never a word holding a guest heap pointer, never a line
  learned to differ by design) and re-simulates forward in one go (undo records are kept back to the frame while a resync runs, up to 360).
  Lines a file read wrote (the HLE notes the ranges) are never undone or patched: a rollback across a load had put an uninitialised 0xCD
  buffer back and ended a fight in a call through 0xCDCDCDCD (`PSPRECOMP_ROLLBACK_NOCROSS=1`: no rollback at all across a loading step). Pads and heartbeats keep
  flowing the whole time (any resync message counts as "heard"); a resync with no answer for 3.5 s (9 s at most) is dropped with a log line, retried
  after 4 s at the next differing check; `the battles differ` never ends a rollback battle. Messages stay below 450 bytes because the ad-hoc
  layer fragments larger ones and one lost fragment loses the whole message. The first fighter sends by the clock, 325 bytes a millisecond
  (2.6 Mbit/s) in a repair and 140 (1.1 Mbit/s) in one of the two learning passes of every fight, however many passes a second its display
  makes: sent by the pass, the 50 KB of hashes pushed the pads out of a small uplink. Two players of a tag battle who are served at once share
  1.5 times that, three and more twice. A hash packet that later ones overtook is asked for again after 40 ms, the last ones after 200 ms of
  silence (or the ping + 120 ms). A REQ says so with a byte behind its list; to a player who does not say it every hash packet of a repair goes
  out twice, as before. A request for a frame the first fighter has not played yet gets no answer and comes again after 700 ms; a learning pass
  that comes to nothing is tried again 2 to 4 s later. `PSPRECOMP_ROLLBACK_RS_PACE_OLD=1`: packets by the pass and twice, as before (each copy's
  own side).
- **Test options**: `PSPRECOMP_ROLLBACK_SCAN_MS=<factor>` (0.2 emulates a Deck's slow memory with the slices), `PSPRECOMP_ROLLBACK_FULLSCAN=1` (every page every frame:
  exact; a fight that diverges with slices and not with it means a page was found late), `PSPRECOMP_NET_SIMLAG=<one-way ms>,<jitter ms>,<loss %>` (also `_GATE=<file>`), `PSPRECOMP_ROLLBACK_FORCE=<n>`,
  `PSPRECOMP_ROLLBACK_CORRUPT[_PAD]=<frame>`, `PSPRECOMP_ROLLBACK_RESYNC_AT=<frame>`, `PSPRECOMP_ROLLBACK_PROBE`.
- **Input delay**: none with rollback (the effective delay is logged at each battle start, `[NETLINK] battle starts ... effective input delay 0
  frame(s) (rollback)`); the Auto pick (`[NETPLAY] network delay Auto`) and the Network Delay setting only apply to the lock-step link
  (`PSPRECOMP_ROLLBACK=0`) and team battles; the settings help and the high-ping toast say so.
- **Result** (two local copies, 100 ms one-way + 20 ms jitter + 1% loss, 90 s of random pads): ~130 checks agree on both, ~340 rollbacks per
  1200 frames, max depth 7, a handful of resyncs (mostly after rollbacks that crossed a loading barrier), no stalls. ROLLBACK=0 under the same lag
  still links and plays as before.
- WAN test (two local copies, 100 ms one-way + 20 ms jitter + 2 % loss, 90 s): 100 of 109 checks agree, the rest are repaired by resyncs of 1.8 to 2.4 s
  (the copies diverge after a rollback across a loading step, a few times a minute); 30 vs 240 fps copies without lag: 178 of 178 agree.
- **Providers (1 Dec).** The engine no longer talks to the pad link directly: `rollback.cpp` has `P_*` wrappers that call one provider, the pad link
  (`dissidia_comm_rb_*`, 2 pads) or the tag team lock-step (`dissidia_ttrb_*` in `tagteam_net.cpp`, N input streams). A provider supplies: whether a battle
  is on, the frame number, "a late real input differed from the guess: go back to frame f", the re-simulation hooks (put the frame's inputs in, advance the
  counters), the resync messages (who asks whom, where to send), an event signature (barriers) and host-side scalars (saved per pass).
  Other engine changes: a pass in which the lock-step made the game wait (no frame delivered) is no record of its own (its changes join the previous one);
  barriers also come from the provider's signature; only file reads made on the game thread count as loading (the audio streaming thread's reads do not,
  `PSPRECOMP_ROLLBACK_IO_ALL=1` = old rule) and the memory they filled is kept out of the undo log (never put back, never repaired; one mechanism,
  `psp_io_take_game_ranges`: reads by other threads are not noted, those lines are only learned as foreign during the warm-up).
  The non-blocking resync (above) runs on the provider too: the requester is the non-host (tag: the roster host, 1-on-1: the first fighter), the host keeps
  one snapshot per requested frame and a send queue per requesting player (a request for another frame while it serves is answered with ABORT, the
  requester gives up at once), it ends when every requester said DONE or went quiet.
- **Group Battle fights with watchers (10 Dec)**: they ran lock step with the Network Delay's input lag (a third player watching Pixel vs Deck: the fight felt
  laggy). Now the two fighters run rollback as in a 1-on-1 and the leader (player 0) streams a frame to the watchers once both of its pads are real
  (below the floor), so a watcher plays the confirmed fight about a round trip behind. The STREAM packet gets a flags byte (bit 0: the fighters run
  rollback); a watcher of such a fight seeds the effect emitters from the frame number as the fighters do (`dissidia_netplay_frame_delivered_rb`), or it
  would split at the first attack, and compares the state hash after every 10th frame with the leader's confirmed-frame hashes (`dissidia_rb_state_hash_now`;
  log only: `[NETLINK] watching: state after frame N differs`, a split watcher does not end the fighters' fight). 3 copies (`mp_fast.py --n 3`, 60 ms
  +-20, 2 % loss, 90 fps): fighters 66 of 66 checks, the watcher 66 of 66 state hashes, 7 frames waited. `PSPRECOMP_ROLLBACK_WATCHERS=0`: lock step
  whenever someone watches, as before. Each copy's stats line also counts its own button changes (`own button changes N`) and the watchers.
- **A watcher left the whole Group Battle at the KO (10 Dec, user: RP6 watching Deck vs Pixel)**: in rollback the leader streams a frame only once both
  of its pads are real, so when its fight ended the last frames (the finish) were not streamed yet, and the LEAVE went out at once: the watcher ran out of
  frames short of the finish and quit with the game's quit flag (`battle ends at frame 2734: the fighters left the battle`). Now the leader, when its
  fight ends (`handler_hook`, not ours any more), first takes the other copy's last pads and streams every frame it played (`rb_flush_step`: waits on
  the game thread only while those pads are missing, at most 150 ms; then the hook's later calls, which go on through the finish, resend every 20 ms
  until each watcher's WATCH says it has them, at most 2 s), then sends the LEAVE. Log: `[NETLINK] fight over at frame N: ...`. Two more end-of-fight
  fixes found with it: the other fighter's LEAVE is sticky (`Link::peer_left`; a `drain()` whose caller only wanted pads, rollback.cpp's confirm wait,
  dropped it and the leader sat 30 s on its finish), and a fighter whose game already started the finish (`finstart_hook` -> `dissidia_comm_finish_started`)
  plays it out alone with the other's last pad when the other copy's fight ended a few frames earlier, instead of quitting with "the other player left"
  (the copies' fights end a few frames apart). Repro (#194's, rollback on): `mp_fast.py --mode plain --n 3 --secs 5 --forfeit-stall 40 --env
  'PSPRECOMP_ROLLBACK=1 PSPRECOMP_NET_LINK_LOG=1 PSPRECOMP_NETLINK_TEST_KO=300 PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS=60'`: old exit 1 (watcher quits at
  frame 300), fixed exit 0. `PSPRECOMP_ROLLBACK_FLUSH_OLD=1` / `PSPRECOMP_ROLLBACK_FINISH_QUIT=1`: the old behaviour.
- **Tag battles on the pad link's system (10 Dec, user)**: tag / team / Free-for-all battles always ran on the same rollback engine (rollback.cpp) through
  their own input layer (tagteam_net.cpp, N players, one 16-bit word per driver per frame), which still had the fixed input delay 0 and no time sync.
  Now it has both, as the 1-on-1 pad link: each window packet ends with the forfeit word (always sent now, 0 = none) and a tail `'Y'` + the sender's frame
  + how late the receiver's frames arrive at the sender (smoothed, x 256) + the sustained lateness (per-second maxima, the smaller of the last two);
  `rbt_delay_step` picks the input delay from the latest player's report (none while every player gets this copy's words within 6 frames; up at once,
  down by one after 3 s; notices and the DELAY icon), `rbt_time_sync` slows this copy 3 ms per frame while it runs more than 0.75 frame ahead of any
  player. A rise of the delay repeats the sample over the frames it skips (no stall). Logs `[TTLOCK] frame N: input delay a -> b`, `time sync: ...`.
  `PSPRECOMP_TTRB_DELAY_AUTO=0` / `PSPRECOMP_TTRB_TIMESYNC=0` (or the `PSPRECOMP_ROLLBACK_*` ones): off.
- **A cut-in ended the engine's fight (10 Dec, user: the Pixel froze in a Group Battle fight, RP6 vs Pixel, Deck watching)**: framerate.cpp's
  `battle_running()` calls the fight over when no fighter was stepped for 60 display ticks; a summon's cut-in (and other sequences that stop the
  fighters' steps) lasts longer, so both fighters' engines logged `battle over` at frame ~1082 in the middle of the fight and started tracking again
  from scratch. Display ticks differ per machine, so each copy stopped at another game frame: the copies split (`battle_clock` one step apart, checks
  differing from frame 1260), resyncs patched the restarted state, and 30 frames later the Pixel's game thread jumped into garbage (`LOOKUP_MISS` at random
  addresses: frozen). Fix: rollback.cpp `rb_fight_on()`: a linked online fight in battle phase 3 is the fight while the link says so (the pump's stop,
  the loading-pass re-simulation and rb_journal's census use it). Log `[ROLLBACK] frame N: no fighter stepped for a while (a cut-in?), the fight goes
  on`. `PSPRECOMP_ROLLBACK_FIGHTON_OLD=1`: `battle_running()` only. Test aid: `PSPRECOMP_TEST_STALL=<at s>:<len s>` (framerate.cpp) pretends the
  fighters are not stepped. Open: a resync right after the engine restarted should not be able to corrupt the game (not reproduced).
- **The watcher flush in lock step too (10 Dec, user)**: without rollback every played frame is streamed at once, but the last packets can be lost and
  the LEAVE came right behind them; the leader now resends the last frames until each watcher has them (at most 2 s, through the hook's later calls)
  before the LEAVE, as with rollback.
- **Every game mode (10 Dec, user)**: the Rollback netcode setting now also sets `PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1`, so Free-for-all runs rollback too
  (it was held to lock step since 5 Dec, see tag-team.md); 1-on-1, Group Battle (with watchers) and Tag Team already did.
- Open: resyncs after barrier-crossing rollbacks should not be needed; Windows has no backtrace watchdog (compiled out); see tag-team.md for the tag battles' state.

### Rollback: architecture review (9 Dec) and the write journal

**Verdict.** The overall shape stays: a frame is one pass of the root task list on the game thread, a rollback puts guest memory back and
re-runs passes on the same thread. That is the only shape this runtime allows (guest threads are native threads, `docs/savestates.md`), and the
decompile (battle-engine/tasks.md, flow.md) confirms the pass is a clean boundary: the whole battle is the task runner `FUN_0888245C` walking
named Update / Draw tasks in priority order. What is wrong is how the engine decides **which memory belongs to the simulation**. Until now it
found changes by comparing RAM with a shadow copy (hot / sliced / far pages, catch-up scans) and guessed ownership (lines learned as "foreign"
in the warm-up, IO and GE ranges, noise learning, barriers set after the fact, about 20 special cases with their own switches). Every failure
class since 1 Dec (flashing, BGM, GE lists, splits after loads, tag desyncs, the hang after a resync) is a mis-classified line, and a guess that
differs per machine cannot be made "rock solid". Region whitelists from the decompile would not fix it either: the same heaps hold simulation and
presentation (FIELD heap: fighters' blocks and 40 HUD blocks; the scene task writes both).

**Change: attribute by writer, exactly.** Every guest store now marks its 64-byte line in a per-thread line map (`recomp.h` `psp_wmark`,
one TLS load and one byte store; also VFPU stores, the HLE's memcpy / memset / IO / SAS / ATRAC / ad-hoc writes and the game module's native
writes through `runtime/gw.h`). `runtime/rb_journal.cpp` runs the task lists with a native copy of the task runner that switches the map per
task, so the writer of every changed line is known: task function x pass kind (gameplay / drawn-only), the game thread outside tasks, other
threads, file reads. Ownership then follows from the writer and is the same on every machine; nothing is learned and no RAM is compared.

Each map also has one byte per 4 KB page after its 2 MB of line bytes (`psp_wmark` sets both: two byte stores), and the collector (`psp_wmap_take`) reads only the pages marked since its last look. Before (until 10 Dec) it read all line bytes of the five maps every gameplay frame, ~8 MB: 0.7 ms a frame on a desktop, 2.8 ms on a Steam Deck, 9.5 ms on a Pixel 10 Pro Fold (a third of the 33 ms frame; the phone's rollbacks then hitched). A map other threads write keeps a page's byte until 64 looks in a row found the page empty (a writer's two stores may become visible in either order on ARM). `PSPRECOMP_WMAP_FULLSCAN=1`: read every line byte as before (test).

**Census** (`PSPRECOMP_RB_CENSUS=<file>`, any fight, offline too; `PSPRECOMP_RB_CENSUS_VERIFY=<n>` also finds writes that bypass the journal):
per writer the lines it wrote, and which lines have more than one writer (`[RBJ]` lines, `<file>.csv`, `<file>.bin`).

**Journal engine (default since 10 Dec; `PSPRECOMP_ROLLBACK_JOURNAL=0` = the shadow-compare engine).** An undo record holds exactly the lines the
game thread wrote in the pass (pre-images from the shadow); lines other threads and file reads wrote, and the lines of the live tasks (sound
`FUN_088A1AE4`, frame end `FUN_08883EE8`, network manager `FUN_0890E794`: never re-run) are live, never undone. A line a sim task and a live task
both wrote is undone; a line the game thread and another thread (the sound thread) wrote is undone too since 22 Dec (`PSPRECOMP_ROLLBACK_SNDSHARE_OLD=1`: kept live), and the sound task no longer makes game objects foreign for good (`PSPRECOMP_ROLLBACK_SNDTASK_OLD=1`), only file data and the sound system's own memory (its windows, page 0997D000) stay live. A re-simulated pass runs every root task but the live
ones. Nothing is learned, no warm-up.

**The tracker's start** (`rollback.cpp` `init_tracker`, `rb_tables.h`): when the battle proper begins, the journal is switched on and then the
shadow copy is taken, so what other threads write meanwhile is marked and the next scan brings it in. About 94,000 pages are tracked, most of
them the free part of the model pool. A page nothing was ever written to is zero, like the fresh shadow, so it is neither read nor copied
(reading it would make it cost memory). `psp_memory_touched` names the written pages: the guest mapping's write watch on Windows, the page
table (`/proc/self/pagemap`) on Linux and Android; where neither answers, every page is read.

The copy is made twice (`rbt::Copy`). During the intro (battle phase 2) a thread already copies the written pages and works out their hashes while
the game goes on. At the start, with the game standing still, up to four threads compare every written page with that copy and copy and hash
again only those that changed; the outcome is that of a new copy. `PSPRECOMP_ROLLBACK_COPY_AHEAD=0`: only at the start.

The shadow and the tables (`ZeroTable`) are zero pages straight from the system: only what is written costs memory, about 115 MB in a fight, and
all of it goes back when the fight ends or the battle is left during the intro. Without memory for them the fight stays in lock step. Log:
`[ROLLBACK] copy of the game's memory made ahead: ...`, `[ROLLBACK] copy of the game's memory: ...` (the time the game stood still), `[MEM] rollback
start` / `rollback stop`. `PSPRECOMP_ROLLBACK_INIT_VERIFY=1` (test) reads every tracked page after the copy, compares it with the shadow and works
out all hashes again: `[ROLLBACK] INIT_VERIFY ok` or `FAILED` with the lines (it makes all pages resident and takes as long as a plain copy of
everything). With `PSPRECOMP_ROLLBACK_JOURNAL=0` lines that differ give `unclear`: nothing tells whether another thread wrote them meanwhile.
Host test: `tests/run_rb_tables_test.sh` (the plain way and this one over random pages, frames, undos and fights; `time` as its
argument measures both).

Measured on the desktop (two copies, `mp_fast.py`):

| | journal | shadow compare |
|---|---|---|
| forced rollbacks every 7 frames, unchanged pads (VERIFY), 30 and 120 fps | 0 differing frames | failures at 120 fps |
| capture per frame | 0.50-0.59 ms | 1.7-2.1 ms |
| re-simulated frame | 1.6-1.8 ms | 2.0-2.2 ms |
| `NET_SIMLAG=100,20,2`, 90 s, 30 / 120 fps | 44-50 rollbacks, depth 8, 0 differing checks | same |
| 120 fps against 30 fps (`NET_SIMLAG` on and off) | 156 of 156 checks agreed | - |

Two bugs on the way: `dissidia_rbj_install` registered its runner over framerate.cpp's 30 Hz logic hook (the drawn-only filter was lost; every
120 fps failure of both engines in the first runs), and the network manager was re-run by the re-simulation (it is live now). Fighter `+0x324`
is the fighters' update counter (`FUN_08833910` adds one and copies `+0x524` to `+0x526`), nothing reads it, so it is masked in the check.

**Resync (10 Dec): it did not repair, in either engine.** Forced desync tests (`PSPRECOMP_ROLLBACK_CORRUPT=<frame>`, `_CORRUPT_N=<frames>`:
the second fighter's copy moves fighter 0 by 0.25 per frame) found five faults, each fixed at its cause:
- Journal mode left the hot-page list empty, which the resync and the by-design learning compare: every pass served 0 pages and gave up
  after a 3.5 s freeze (twice per fight). The journal now marks the pages the game thread changes hot.
- A differing check asked for a resync only when `from + 2 < frame now`; with no lag the answer comes in exactly 2 frames after the checked
  frame, so no resync was ever asked for and the copies stayed split all fight. The request now waits in `rs_take` until the records exist
  (1v1 and the tag provider).
- The by-design learning works per line, and the fighters' blocks hold per-copy words (a local-player flag `+0x1078`, a view vector
  `+0x740..0x764`, handle-like words `+0x12DC..0x1E5C`, a counter `+0x5B0` that differs by 4): their whole lines, positions and timers
  beside those words, were never patched. In the structures the check reads (fighter blocks 0..0x1100, status blocks, battle object,
  extras) the learning now records words and a repair patches the other words. Elsewhere learned lines stay out whole: word patches of
  other memory (heap records whose counts and links are this copy's layout) made the game recurse until its stack ran out.
- The GE's list lines sat in `fdyn`, whose 65536-line cap the journal's live-line sync had filled with IO lines: a repair wrote the other
  copy's commands into a display list ("a list ran into data"). List lines now have their own uncapped set and are never patched.
- The resync re-simulated with its own loop, without the presentation / parity / sound keep and replaying the buffer flips in journal mode;
  rollback and resync now share `LiveKeep`.
Result: a one-frame desync is repaired in 4 of 4 runs (1-2 resyncs, then every check agrees to the end). Open: a 40-frame desync can still
hang the game thread at a later resync (an allocation-record chain, see the watchdog).

**Sound windows: lines, not pages (11 Dec, Group Battle rollback freeze).** The sound system's memory is per machine: foreign (never undone or
hashed), and `LiveKeep` writes it back after a re-simulation (the re-simulated frames' sound requests are dropped). It was four hard-coded
windows of whole pages (`S_RANGES`: the sound task's window + BGM ring 0x09990000-0x099C0000, 0x09B4C000, the BGM streamer page 0x098F5000, the
refill page 0x0993E000). The streamer is one heap block (0x098F5400..0x098F5580, pointer at 0x08C10D08); the rest of its page is the next heap
block, where the battle allocates text-system objects (FUN_0887D868, text system 0x089D6998): a refcount byte at +2 and a glyph-node list at
+488 whose nodes come from the text system's node pool (free ring 0x08BFCC0C.., cursors 0x08BFDBFC / 0x08BFDC00), which is ordinary state.
A rollback kept an object's list and count (foreign, written back by `LiveKeep`) while the re-simulated frame had freed its nodes into the
ring (undone and re-simulated): the next unref (`FUN_0887D68C`) freed them again, the ring took them twice, overflowed, and `FUN_0887DA08` spun
for ever (a fighter's copy froze at the end of a fight in 2 of 7 local 4-copy Group Battles; `[TASKPOOL] DOUBLE free` in 4 of 7). A census
(`PSPRECOMP_RB_CENSUS`) of a fight: in the windows the sound-side writers (sound task, other threads, file reads) write the streamer block,
the request queues and the ring; 0x098F5940..0x098F5D40 (089DDE7C / 088413D0 / 0888817C) and the menu heap 0x099BA680.. (088D15BC / 088D15E0)
are written by game tasks only. With the journal the keep now holds exactly the window lines a sound-side writer wrote in the fight (learned
from the journal's live and live-task lines and the sound task hook), and game-only lines in the windows are undone like any state
(`[ROLLBACK] sound lines kept live: N` at battle over). The journal's fresh start also discards the global other-thread and file-read maps
(`rb_journal.cpp`): they held every write since the last fight, the battle load's file reads included, and the first take of the fight handed
those heap lines over as written live in this fight. `PSPRECOMP_ROLLBACK_SKEEP_PAGES=1` (and the shadow-compare engine): whole windows as
before. Diagnostics: `PSPRECOMP_TASKPOOL_LOG=1` (ring use, every node `FUN_0887DA08` frees with its list / node line classes, `DOUBLE` frees,
every unref with the refcount and list line classes).

### Rollback: GE lists, barriers, loading passes (2 Dec findings)

- **Loading steps while a group is joined**: file callbacks run one per check on whichever thread checks (`callbacks_old_way()` in `psp_hle_kernel_thread.cpp`),
  the loading turbo is off, and all newcomers of a tag battle are loaded in the same frame. Offline the callbacks run on the main thread at every
  vblank wait (in a fight on the sound thread) and the newcomers come in one per frame ([loading.md](loading.md)).
- **Deck at 1 frame/s (real device)**: the first rollback put old bytes back under a display list the (slow, RT) GE had not run yet; the list ran to the command limit
  (`[GE] Hit command limit ... without END`) or into a stray RET and was kept as "stalled" in the GE queue forever, so every `sceGeListSync` waited 500+500 ms
  (`DrawSync timeout: 1 lists still pending`). Reproduced on the host with a slow GE: `PSPRECOMP_GE_SLOW=20:1 PSPRECOMP_GE_SLOW_FILE=<gate file>` + `NET_SIMLAG` (~50 % of
  two-copy runs, always at the first list built after a restore; none with `PSPRECOMP_ROLLBACK=0` or with forced rollbacks and unchanged pads). Fixes: lists that end without END
  (command limit, RET / CALL overflow) and lists without a stall address that did not end are dropped, never "stalled" (`psp_ge.cpp`, `psp_render_queue.cpp`); the GE is waited for
  (`render_queue_wait_caught_up`) before every undo / repair (`ge_quiesce`, `PSPRECOMP_ROLLBACK_NOGEWAIT=1` = off); the lines the GE read lists from are foreign (`psp_ge_take_list_ranges`,
  `PSPRECOMP_ROLLBACK_GELISTS=1` = old). After: 0 DrawSync timeouts in 3 runs with the slow GE (before: failures in ~half the runs). A failing list now logs the queue and the list head.
- **"Loading barriers" were BGM streaming**: the game thread refills the ATRAC ring (fd of `U_04BATTLE1.AT3`, 11-50 KB, about once a second) with `sceIoReadAsync`; every such read made a barrier
  (prediction paused until the confirmed frame, a 2-4 frame wait at 100 ms). Now a read only is a barrier when it fills lines that were not foreign before (`g_io_new_lines`;
  `PSPRECOMP_ROLLBACK_IO_BARRIER_ALL=1` = old rule): barriers in 90 s 14 -> 1.
- **97-105 k foreign lines**: the read ranges the game thread collected since boot (menus) were all marked foreign for the whole fight. Dropped at battle start (3 k now;
  `PSPRECOMP_ROLLBACK_OLDRANGES` is gone: no switch).
- **Frames outside a root pass**: the loading code runs the root list with mask 2 (`ROOT_LIST, 2, 2`; log `PSPRECOMP_ROLLBACK_OTHERPASS_LOG=1`) and calls the net update there; the frame counter advances and
  the simulation steps (`PSPRECOMP_ROLLBACK_WAITDIFF=1` logs `BETWEEN` lines: hashed state changed between two recorded passes). These steps are in no undo record's replay, so a rollback across them is
  not exact (`PSPRECOMP_ROLLBACK_FORCE_BARRIER=1` forces a rollback across each barrier with unchanged pads: ~4 of 25 verify wrong, all at frames with such a call). A late pad is now also taken in mask-2
  passes. `PSPRECOMP_NETLINK_OUTSIDE_STRICT=1` plays those frames in lock step (real pad, every earlier pad real, barrier): measured no better (see below), so it is off.
- Rollback refuses to re-simulate (or repair) when the undo records skip a frame (a frame delivered where no pass was recorded played frames twice in the RP6 log).
- `[ROLLBACK] trace:` lines are opt-in (`PSPRECOMP_ROLLBACK_TRACE=1`); the crossing dump needs `PSPRECOMP_ROLLBACK_LOG=1`.
- **State of the two-copy test** (`NET_SIMLAG=100,20,2`, 30 fps, 45-90 s): runs vary a lot: some end with 167 of 168 checks agreeing and 0-2 resyncs, others diverge at a fight-start loading
  sequence (frames ~60-100) or around frame 300 and no resync repairs it (FULLSCAN=1 splits too, so it is not a late-found line). Open: the simulation steps made in mask-2 passes (count depends on the
  load time) and the host state outside RAM must be recorded/replayed or locked; tag provider state blob not started.

- **Loading passes, second look (2 Dec, host rig `rollback_b2`, 30 fps, SIMLAG 100,20,2)**: with `PSPRECOMP_ROLLBACK_PASSLOG=1` every root-list pass around frame 40-130 is logged
  (`[PASS] mask m frame a -> b`). Frames 40-60 are delivered in mask-2 passes, later ones in mask-1 passes with a sporadic mask-2 delivery every ~15 frames; mask-2 passes that deliver
  nothing change no hashed state (`PSPRECOMP_ROLLBACK_WAITDIFF=1` prints `LOADPASS` lines). Which pass type delivers frame N differs between the copies (frame 82, 96, 118 ... in the logs),
  and a rollback replays every frame as a mask-1-type resim pass, so a re-simulation across such a frame is not exact: the 18-27 rollbacks of the first 120 frames are where the copies split.
  Now default: frames delivered in a loading pass are strict (real pad, waits up to 1.5 s, a pending late-pad rollback no longer blocks the wait: it runs at the next pass start;
  `PSPRECOMP_NETLINK_OUTSIDE_STRICT=0` = old), and the by-design noise learning waits until 90 frames after the last loading barrier (`PSPRECOMP_ROLLBACK_NOISE_EARLY=1` = old; its resync
  froze the copies 0.4-0.6 s instead of 2-3.5 s). Measured: 90 s runs, first split before frame 100 in about 3 of 5 runs (before: ~every second run), clean through 2700 frames in the others.
  `PSPRECOMP_ROLLBACK_LOADQUIET=<frames>`: no prediction for that many frames after a mask-2 delivery; 30 and 10 gave no split in 10 of 10 runs but the sporadic mask-2 deliveries keep
  prediction off (plain lock step at 100 ms: ~16 fps), so it is off by default. Open: replay mask-2 deliveries exactly (run the same tasks as the original pass), or predict only inside
  stretches without sporadic loading passes.

- **Exact replay of loading-pass frames (`PSPRECOMP_ROLLBACK_M2`, removed 2 Dec)**: the experiment stored a frame delivered by a mask-2 pass with the previous record and replayed it. It hung the game thread
  in `sceDisplayWaitVblankStart` (the undo also rewinds loader variables the loader thread has moved on from) and is gone. A loading step is never re-simulated: see "Foundation" below.

**Tag-team rollback is opt-in** (`tagteam_net.cpp`; Settings > Network > Rollback netcode "All modes" or `PSPRECOMP_TTROLLBACK=1`; `PSPRECOMP_ROLLBACK=0` turns all rollback off). It was off 2-4 Dec while the QA tag checks failed with it (2/13); after the fixes of 3-4 Dec (field ownership: assist changes on confirmed frames, the tag code's per-frame state saved, the out-of-map queue restored, a catch-up scan before every undo) QA passed every battle that started (10/10). Known open (forced-mispredict stress test): one hang right after a resync (an allocation record of the GE sublist pools linked to itself; the cause is not found yet: those heap lines are resynced like any other), one lock-step stall with both copies waiting, and FFA splits now and then (battle_clock first). 1-on-1 rollback stays on.

### Foundation: measure, then make it safe (2 Dec, phases 1-2 of `rollback/opus_design_review.md`)

Measurement (nothing here changes what the engine does; env switches are for tests):
- **Full-state hash**: one 32-bit contribution per 64-byte line of the tracked memory (guest pointer words count as 0; all-zero lines 0; the effect LCG's line is a static exclusion), XORed over all lines and updated
  line by line wherever the shadow changes (`h_set`: scan, undo, repair), so it costs O(changed lines) a frame. `h_all` = every tracked line, `h_all ^ h_fg` = without the foreign lines. Each record keeps both.
  It follows the shadow, so it is exact only when every page is scanned (`PSPRECOMP_ROLLBACK_FULLSCAN=1`, implied by `PSPRECOMP_ROLLBACK_FORCE` / `FORCE_BARRIER`); `exact=0` otherwise.
  Both copies send it with each confirmed 10th frame (`K_RS` kind 7) and log `[ROLLBACK] FULLHASH frame N differs` (the 66-value check and its diff logging are unchanged and still decide). A forced rollback with unchanged pads
  logs `VERIFY-FULL` per frame whose full hash changed. The RNG words 0x09AF84D0 / 0x09AFB89C are in tracked memory and therefore in the hash.
- **Per-rollback "restored but not rewritten" report** (`[ROLLBACK] REDO ...`, totals in the stats): for every line the undo puts back, its content before the rollback / right after the undo / after the
  re-simulation. NOT REWRITTEN = undone and never redone (the line is now 1-8 frames in the past); redone-different with unchanged pads = the re-simulation is not exact; written-only-by-resim. Each undo range
  carries the class of the scan that found it (pass = the gameplay pass's own scan, gap = between passes: drawn-only passes, other threads, callbacks; wait; load; drawn with `ATTRIB`), and the page list is printed
  per rollback (first 12, and every one under `LOG` / `FORCE`) and summed at the end (`REDO not-rewritten lines by page`).
- **Page digest** (`[PAGEHASH]`, only with an exact hash, i.e. FULLSCAN/FORCE): at every 300th frame + 60 both copies keep the hash of every 4 KB page, send it once the frame is confirmed and log which pages differ
  between the copies, by 64 KB block: the candidates for a static exclusion list (view state) shared by both copies. `PSPRECOMP_ROLLBACK_PAGEHASH=0` off.
- **Game-thread HLE calls** (`PSPRECOMP_ROLLBACK_HLELOG=1`, or `PSPRECOMP_HLE_GAMELOG=1` for the counters only; `=2` hard calls only): `psp_hle_dispatch.cpp` counts the calls of the game thread per function;
  `[HLEF] kind frame a->b: name xN ...` per pass (logic / drawn / load / RESIM), totals per kind in the stats. `*` marks the hard calls (file IO, kernel object creation, partition memory, thread control; not
  read-only queries like `sceUmdGetDriveStat`, `sceIoGetstat`, nor the BGM's `sceIoSetAsyncCallback`).
- `[NETSYNC] handshake fields` at every battle start: netcode version, rollback depth, input delay, steady setting, mods fingerprint (also the part without `by_crc`), next to the existing build / FMA / sim-maths line.

Safety defaults:
- **No rollback across a loading barrier** (1-on-1; the tag provider keeps its own rule): a late pad behind a barrier is not re-simulated (`late word ... not re-simulated`, counted as `refused`), and a repair does not
  re-simulate across one either; the check / resync repairs the copy. `PSPRECOMP_ROLLBACK_CROSS=1` = the old behaviour. The M2 code is gone.
  Since 11 Dec the tag provider stops at LOADING barriers too (it still crosses its own event barriers), and a resync whose frame lies before the newest load is
  dropped and asked again from a newer frame, in both providers (`PSPRECOMP_ROLLBACK_LOADCROSS=1` = old; tag-team.md "Rollback in the N-player lock-step").
- **Prediction only while the fight is steady**: no loading pass (mask 2), no barrier and no hard call within `PSPRECOMP_ROLLBACK_STEADY` (45) frames; every such event restarts the count, until then both copies
  play in lock step. Prediction depth stays bounded by `PSPRECOMP_ROLLBACK_MAX` (8). No input delay and no FPS cap were added.
- **A hard HLE call inside a predicted frame waits for the confirmed pads** (`hard_hook`, `PSPRECOMP_ROLLBACK_HARDWAIT=0` off, `2` log only): the game thread drains the link until every pad up to its frame is real
  (a stream refill into a known foreign buffer is benign: no wait). If a guessed pad turns out wrong the frame is "poisoned" (counted; the check / resync repairs it). A hard call inside a re-simulated frame is only logged.
- **Loading passes are strict from the first frame**: the first frames of a fight are delivered by mask-2 loading passes, which step the simulation whether or not the handler delivers; before, the warm-up answered
  'not delivered' after 25 ms, so the number of simulation steps depended on the wall clock (rollback_rt/t4: split at frame 10 with 0 rollbacks). `PSPRECOMP_NETLINK_STRICT_WARM=0` = old.
- **The foreign set is bounded and re-learned**: it is empty at every battle start; IO / GE ranges go into an aging set (a line not touched again for 1800 gameplay passes leaves it, cap 65536 lines), the learned
  set (other threads' writes in the warm-up) is fixed. `[ROLLBACK] foreign set at pass N` every 600 passes logs added / expired / capped per source.

- **Intro gate (state driven, shared)**: the pre-fight banters, the "VS name" zoom and the camera differ per player and run through the same root passes, and the first rollback of every split run (~frame 106-110) fell
  inside the intro (log: battle phase 0 at frame 1, 1 at 2, 2 at 3, **3 at frame 235**). 1-on-1 tracking (undo records, scan, prediction, checks of recorded frames) now starts only when the battle object
  (`*0x089D6A10 + 72`) reaches phase 3 (`[ROLLBACK] battle phase N at frame F` lines); until then strict lock-step. One detector, `dissidia_rb_battle_live()` in rollback.cpp, which the tag provider's gate
  (`dissidia_tagteam_rb_gate`) now also requires (banters are longer in tag battles: no frame counts). `PSPRECOMP_ROLLBACK_INTRO=1` = track from the first frame (old).
- **One repair mechanism per battle**: the 1-on-1 pad link never calls netplay.cpp's lock-step desync check / exchange / host patch (`dissidia_netplay_frame_delivered`, only the lock-step tag path does), so
  rollback's own check + resync is the only repair there. In a tag battle with rollback (opt-in) only the confirmed frames' 66 values are submitted (same `collect()` as rollback's record values),
  the host patch does not run, the "still out of sync" toast waits 30 s and the automatic upload is skipped (`psp_netplay_set_rb_owns_repair`). Lock-step tag battles (the default) are unchanged.

**Measured (2 Dec, host rig `rollback_fnd`, 30 fps, `NET_SIMLAG=100,20,2`, 90 s, 1-on-1):**
- Before (HEAD ddcc9d5b): 4 of 6 valid runs split (first differing check at frame 10, 30, 70, 70; 2 more runs did not reach the fight).
- After the intro gate and the wait fix: 7 of 8 runs clean (120 s, 185-209 checks agree, 210-456 rollbacks, 0 resyncs beyond the two noise-learning passes); 1 split at frame 990.
  Cause of the first-rollback split (found with `PSPRECOMP_ROLLBACK_FDUMP=<lo>,<hi>`: per frame the 66 values, page hashes, pads, RNG of both copies, diffed offline): a mask-1 pass that answers "not
  delivered" (the old 25 ms wait) makes the game fall into its loading loop, which delivers the frame in a MASK-2 pass; that frame's sim step differs from the same frame played in a mask-1 pass or re-simulated, so a
  copy that delivered a frame in a mask-2 pass and one that re-simulated it split (first diff always the first rollback window). Now a mask-1 pass waits up to `PSPRECOMP_NETLINK_LONGWAIT_MS` (1900; 250 until 10 Dec) for the
  real pad when it cannot predict (comm_battle.cpp). At 250 ms a mobile-like link (250+-150 ms one way, 20-50 % loss, `PSPRECOMP_NET_SIM_ALL=1 PSPRECOMP_NET_SIMLAG=250,150,50`) still sent the game into the loading loop many times a fight and split the copies at the next rollback (checks differed from frame ~280 in every run; the REDO lines show `wait`/`load` record classes and a re-simulation that rewrote ~100 lines instead of ~1000); with 1.9 s and the automatic input delay: 0 differing checks, ~25 fps at a 650 ms ping. 1.9 s is just under the 2 s where the pause countdown shows (a longer outage goes through the loading loop, which draws it, and the checks then ask for a resync). Also fixed on the way: the effect emitters' random numbers (framerate.cpp `fxemit_hook`) were seeded per machine on the pad link (it never set the lock-step
  frame): now `dissidia_netplay_frame_delivered_rb(frame + 1)` at every delivered and re-simulated frame; the intro gate above; the hash of frames delivered in loading passes is kept.
- Forced rollbacks (`FORCE=7`, unchanged pads), 66-value VERIFY: 0 mismatches in 1208 frames at 30/30 and 1180 frames at 30/120. Full-state VERIFY: every frame differs. Per rollback ~1900 lines are restored,
  of which ~40 % are NOT REWRITTEN (the non-sim tasks' writes: pages 09AF0000-09AF4000, 0997D000-09983000, 08B8x000, 0CCE8000, 0BD..., 0CD6x000) and ~15 % redone different with unchanged pads
  (0997E000-09982000 ~6000 lines each, 08BAE000, 08B63000, 08C10000/08C11000 pad manager): the list for the presentation/audio step and for a static hash exclusion list.
- Page digest between the copies at frame 660: ~630 of 6300 pages differ by design (view state), 77 of them foreign.
- Hard HLE calls of the game thread in a fight: `sceUmdGetDriveStat` every frame (a query, soft), `sceIoSetAsyncCallback` + `sceIoReadAsync` / `sceIoLseek` for the BGM about every 33 frames, `sceDmacMemcpy` 2 and
  `sceKernelCpuSuspendIntr/ResumeIntr`, `sceKernelGetSystemTimeLow` 3 per frame; no file open/read inside a fight after the first frames.
- Disk: the rollback code itself writes no files; all new output is stderr (the run log) and is limited by default (REDO: first 3 rollbacks, FULLHASH: 3 lines, hard calls <= 60, late words <= 40, foreign set every
  600 passes); the guest console output (`[GAME]`) and `[GE] Hit command limit` are rate-limited in the runtime. The per-frame / per-rollback reports need `PSPRECOMP_ROLLBACK_LOG=1`, `FORCE`, `HLELOG`.

### Online battle input paths (inventory, 1 Dec)

Every way a human's input reaches an online battle, and what runs it:

| Path | Who | Input source | Rollback |
|---|---|---|---|
| Pad link, fighters (`comm_battle.cpp` `handler_hook`, replaces EBOOT FUN_0890D664, role 0) | Online Lobby 1-on-1, Group Battle 1-on-1 without watchers | 2 pads, 6 bytes each, newest 8 frames per packet | yes (provider "comm", `dissidia_comm_rb_*`) |
| Pad link with watchers (same handler) | Group Battle fights that have members watching | as above; the leader (player 0) streams both pads of each confirmed frame to each watcher | yes since 10 Dec (the fighters; watchers play confirmed frames) |
| Watcher (`watch_hook`, replaces FUN_0890DF58, role 1) | Group Battle members who are not fighting | the leader's STREAM of both pads | follows the leader, no prediction of its own |
| Tag lock-step (`tagteam_net.cpp` `dispatch_hook`, replaces FUN_0890C5BC on every machine) | custom tag battles 2v2, 3v3, FFA, PvE, 2-10 humans, spectators of the group included | one 16-bit word per human per frame, sent to every other member, N streams (pad slots 0 / 1 + one per tag extra) with a driver schedule | yes (provider "tt", `dissidia_ttrb_*`) |
| The game's own exchange | `PSPRECOMP_NET_LINK=0`, `PSPRECOMP_TTLOCK=0`, a peer on an older build (5 s fallback), and the end of a tag battle after the decision (retail's end-of-battle exchange) | EBOOT's 16-bit words | no (retail lock step) |
| Party relay, LAN / internet ad-hoc | transport only (the packets above travel over it) | - | n/a |

Everything else (Quick Battle, Arcade, story, Chaos Shrine etc.) is offline. Spectator paths and the retail leftovers are the places where an online
fight still waits for the slowest player.

## Rollback: what it would need (original notes)

Notes from the input-delay / desync-check work (issue #66), for whoever builds rollback on top of it:

- **Inputs are already isolated.** The battle reads its inputs only from the pad slots `FUN_0890D664` fills, one frame
  at a time, and the frame number is explicit (`frame`, net object +72). A rollback layer can own that function: deliver
  a predicted input for the remote player when the real one is missing (return 0 instead of 1), remember what was
  predicted, and roll back when the real input differs.
- **Frame boundary.** `FUN_0890D664` runs at the same point of the main thread's frame every frame, with the same native
  call stack under it. That is the one place where a snapshot / restore of guest state can work despite the native-stack
  execution model (`docs/savestates.md`): restore guest memory and the main thread's registers there and return, and the
  main thread continues from a state it was in before. Other guest threads (audio, file loading) must not be in the
  middle of touching battle memory then; that has not been checked.
- **What to snapshot.** Not measured yet beyond the fighters: each fighter struct is about 0x1100 bytes, plus the battle
  object (`[0x089D6A10]`), the slow-motion object, effect / projectile actors, the RNG the battle uses (not found yet), the
  battle overlay's data section, and the runtime's own per-frame hook state in `games/dissidia/runtime` (frame-rate
  compensation, press latch, camera). The desync check's block hashes can be extended to find what else changes per
  frame.
- **View-side state is separate.** The fields the desync check masks (camera, lock-on, HUD, effect pointers) differ
  between the players and need not (and must not) be rolled back with the simulation; re-simulated frames must not draw
  or play sounds (the 30 Hz logic work's "drawn-only frames" skip list is the opposite case and a starting point).
- **The game's own checksum** compares positions every 10 frames and ends the match on a mismatch: a rollback
  implementation has to send its checksums from confirmed frames only, or turn it off.
- **Determinism risks seen in the code** (already a desync risk without rollback): `roster.cpp` `magi_pick` (modded
  characters whose magic picks a random element) advances a process-wide xorshift (`g_pick_rng`) and a call counter that
  live for the whole session, mixed with the actor address; two players whose games made a different number of picks
  before the match (a single-player fight first) pick differently. It should be reseeded from battle state at the start
  of each battle. Every native frame-rate compensation in `framerate.cpp` runs per update and must behave identically on
  both sides (both play at the negotiated rate, so they do today); `camera.cpp` and `framerate.cpp` read the wall clock,
  which is fine only while it feeds view-side state.
- **The camera.** The displayed camera is view state and the simulation does not read it (see "Camera and stick"); the
  stick turn by the local view is applied before the input is packed, so a rollback layer predicting or replaying inputs
  sees the turned stick as plain input. Re-simulated frames must not run the camera module's per-frame hook (it also
  calls `dissidia_tagteam_frame`, the tag team's swap / call-in safe point).
- **Re-simulation cost** (up to 8 frames per displayed frame) is unknown; the battle update was never timed without
  drawing.

**Tag battles (our lock-step, 20 Nov):** the end of a tag battle and a silent peer are handled by `tagteam_net.cpp` (lock-step stands down at the decision so retail's end-of-battle exchange can run; `PSPRECOMP_TTLOCK_TIMEOUT` s of silence from a needed player = quit like above), see tag-team.md "Lock-step end of battle".

# Spectator protocol v1 (game -> server), 3 Dec 2026

Status: v1, written before the game-side client; the client (`games/dissidia/runtime/spectate.cpp`) and the local sink
(`games/dissidia/tools/spectate_sink.py`) implement exactly this. Two other pieces are built from this file: the **server**
(ingest, merge/dedupe, history, replay storage, WebSocket fan-out) and the **web app** (live view, history, replays, 3D/2D viewer, effects).

Read-only guarantee: the game side only copies words out of guest RAM on the game thread (same reads the NETSYNC desync check does),
into a lock-free ring; a low-priority thread sends. Nothing is written to the game or to any lock-step packet.

Contents: 1 transport and framing, 2 identity / who publishes / dedupe, 3 messages, 4 per-tick fighter state, 5 events,
6 result, 7 quantisation / delta coding / bandwidth, 8 game facts the viewer needs, 9 server duties, 10 versioning, 11 open items.

## 1. Transport and framing

**Primary: UDP** (one datagram = one message, <= 1200 bytes, default port **27610**; the server address is a setting, see 2.4).
Why UDP: the game is real time, a lost tick is simply replaced by the next one, there is no head-of-line blocking and no TLS stack in
the runtime; the few things that must arrive (header, events, result) are retransmitted until the server acknowledges them (3.6).
**Alternative: WebSocket (wss) binary frames** carrying the same messages byte for byte (one message per frame, no datagram tag, the
publisher token goes in the `Authorization: Bearer` header of the upgrade). The server MAY offer it for publishers behind UDP-hostile
networks; the v1 game client speaks UDP only. Viewers never see this wire format: the server re-serves state to browsers in whatever
shape suits the web app (suggested JSON in section 9).

All integers little endian. `varint` = unsigned LEB128, `zz` = zigzag-encoded signed varint (`(n << 1) ^ (n >> 63)`).

### Datagram layout
```
off size field
0   4    magic            "DSPC"
4   1    version          1
5   1    type             see 3 (0x01.. publisher -> server, 0x81.. server -> publisher)
6   2    flags            bit0 = this message is a retransmission; others 0
8   8    publisher_id     random 64-bit id, generated once per install (persisted), public
16  8    match_id         0 for HELLO / BYE
24  4    seq              per publisher, +1 per datagram (replay / reorder detection, loss statistics)
28  2    len              payload length in bytes
30  len  payload
30+len 8 tag              first 8 bytes of HMAC-SHA256(token, bytes[0 .. 30+len))
```
`token` = 16 random bytes generated once per install (persisted next to settings.ini, never shown). It is sent in clear in the
first HELLO of a publisher_id (**trust on first use**): the server stores `publisher_id -> token`; every later datagram of that
publisher_id must carry a valid tag, otherwise it is dropped. This stops spoofing of an existing publisher by a third party who did
not see the HELLO; it is NOT confidentiality (match data is public by design). A server MAY reset the binding after a long idle time
(for example 30 days). The server answers only to the source address of a datagram with a valid tag (UDP amplification guard: the
WELCOME is shorter than the HELLO padded to 64 bytes, which the client does).
Server -> publisher datagrams use the same layout with the server's tag over the publisher's token.

## 2. Identity, who publishes, dedupe

### 2.1 Who publishes: EVERY client connects, ONE client sends ticks at a time
Choice and why:
* All lock-step games already run the same fight on every machine, so any machine can publish; the host/leader is the machine most
  likely to be the one that drops or lags, and a host drop must not end the broadcast.
* Having every client send full streams multiplies bandwidth by the player count (5v5 party: 10 copies) and makes the server merge
  nearly identical streams. Having only the host send fails when it drops.
* So: every opted-in client sends HELLO, MATCH_HEADER and a 1 Hz HEARTBEAT (a few bytes). The server answers each with an ACK that
  carries `active` (0/1). **The server marks exactly one publisher per match active** (default: lowest `rank`, the rank being the
  client's index in the sorted MAC list, so on a healthy match the lowest-MAC player's copy is active and every client agrees without
  talking); only the active one sends TICKS and EVENTS. If the active publisher stops sending (no datagram for 3 s) the server flips
  `active` on the next ranked heartbeat, and that client starts sending at once (it keeps the last 2 s of events in its ring, so the
  switch loses at most ~1 s of ticks; events are de-duplicated by `event_seq` / (tick, type, fids) on the server).
* If no ACK ever comes (server too old, packets filtered), the client falls back to: rank 0 sends ticks, the others stay on HEARTBEAT.
* Rollback netcode (1v1): the publisher reads only CONFIRMED frames (never predicted ones). The game side exposes
  `dissidia_spectate_frame_confirmed(frame)` for the rollback session to call; until it is wired the lock-step / logic-tick hook is used.
* Spectators of a match never publish (a human who is out for good in FFA still publishes as before; the `spectating` flag is per fighter).

### 2.2 match_id (agreed without extra game traffic)
`match_id = first 8 bytes of SHA-256( "DSPC1" | session_key | sorted MAC list | roster_signature | stage u16 | rules_signature | battle_ordinal u32 )`, where
* `session_key` = the ad-hoc room key (`psp_adhoc_group_key()`, identical for the whole room),
* the sorted MAC list = all group members' 6-byte MACs (`psp_adhoc_group_peers` + own), sorted ascending,
* `roster_signature` = the sorted list of (team, char id, costume, human?) of every fighter at battle start (the synced battle setup,
  which lock-step already requires to be identical),
* `rules_signature` = the rule bytes of the header (3.2),
* `battle_ordinal` = the lock-step battle counter (`dissidia_tagteam_battle_gen()`) in tag modes (agreed by every machine), else the
  count of battles this client has started since the room key last changed.
A client that joined the room after earlier battles may count differently in the 1v1 case and publish another id for the same fight.
Server fallback: two matches whose `session_key` hash (not sent; see `room_hash` in the header) and roster signature are equal and whose
first ticks arrive within 90 s of each other are the same match. The header therefore carries `room_hash` and `roster_hash`.
A rematch with an identical roster gets a different ordinal, so a different id; if ids collide with an ended match (TICKS arrive for a match
that has a RESULT, with tick numbers going back to 0), the server starts a new match record.

### 2.3 Names
`players[].name` UTF-8, <= 24 bytes. Source, user selectable (4 of the game's Settings > Network): the **Discord user name** (global
display name) when the Discord Rich Presence integration is connected and the user has not opted out of sending it, else the **save data
player name** (Data Config > Player Name, `PLAYER_NAME` 0x08BCEB40). CPU members are named `CPU`. A client that has no name sends `Player`.
The name sent is each client's OWN name for its own entry; the other entries are the room's adhoc nicknames (what the other clients
chose to show as their nickname in the lobby; the game side sets the nickname from the save name, so a peer's Discord name is only used
if that peer publishes: the server SHOULD prefer the name a player's own publisher sent in `HELLO.display_name` for that player's MAC
hash, see 3.1).

### 2.4 Settings (game side)
Settings > Network (all apply live): "Share my online matches on the spectator site" (default ON, opt-out); one line in the UI: "Shares
who plays what, the stage and the fight's moves with the spectator site, for online matches only; never sent offline". "Spectator name":
Discord name | Save name. "Spectator server": address `host[:port]` (default empty until the server exists; then filled in with the
default). Env: `PSPRECOMP_SPECTATE=0|1`, `PSPRECOMP_SPECTATE_SERVER=host[:port]`, `PSPRECOMP_SPECTATE_NAME=discord|save`,
`PSPRECOMP_SPECTATE_LOG=1`. Nothing is sent unless a server address is set AND the match is online; tests never send unless
`PSPRECOMP_SPECTATE_SERVER` is set explicitly.

## 3. Messages

### 3.1 0x01 HELLO (publisher -> server), padded to >= 64 bytes
```
u8   proto_min, u8 proto_max     (1, 1)
16B  token                       (first HELLO ever of this publisher_id; later ones may repeat it, ignored)
u8   platform                    0 linux, 1 windows, 2 android, 3 steamdeck/other
u8   flags                       bit0 = name came from Discord
str  game_version                u8 length + ASCII ("v0.1.28" or git commit)
str  display_name                this client's own player name (may be empty)
u8   mac_hash[8]                 first 8 bytes of SHA-256("DSPC1mac" | own MAC): links display_name to roster entry players[].mac_hash
```
Answer: 0x81 WELCOME. Resend every 2 s (up to 5 tries, then 60 s backoff) until WELCOME.

### 3.2 0x02 MATCH_HEADER (publisher -> server; every client; retransmitted until ACK'd and on every keyframe of an active publisher)
```
u8   header_version              1
u8   mode                        see table
u8   fighter_count               N (1..16)   total fighters that can appear on stage (slot fighters + tag extras)
u8   team_count                  2..8
u16  stage_id                    the game's battle setup stage id (0..21; names in 8: stage table)
u8   rules[8]                    rules_bytes: [0] time limit minutes 0=none, [1] rule set code, [2] assist mode (0 off, 1 on),
                                 [3] flags bit0 = HP only / bit1 = EX force on / bit2 = items, [4..7] reserved 0
                                 (when a field is not readable it is 255)
u64  room_hash                   first 8 bytes of SHA-256(session_key)   (never the key)
u64  roster_hash                 first 8 bytes of SHA-256(roster_signature)
u32  battle_ordinal
u32  start_unix                  seconds, publisher's clock at the first tick (server uses its own receive time as truth)
u8   player_count                P (humans), 0..16
for each player (P):
  u8   pid                       0.. index in this list
  u8   rank                      index in the sorted MAC list (0 = default active publisher)
  u8[8] mac_hash                 see HELLO
  u8   flags                     bit0 = this is the publishing client's own entry, bit1 = name from Discord, bit2 = left the match
  u8   team                      team index of the player's primary fighter
  str  name                      UTF-8, u8 length
for each fighter (N), index = fid (stable for the whole match):
  u8   fid
  u8   team                      0..team_count-1 (1v1: 0 / 1; 2v2: 0,0 / 1,1; FFA: 0,1,2,3 or any grouping)
  u8   owner                     pid of the player who drives it (the player's party order), 0xFF = CPU
  u8   char_id                   1..33 the game's character table (8), 0 = unknown
  u8   costume                   0..3 (0 = manikin / Imitation look), 0xFF unknown
  u8   role                      0 main (slot fighter), 1 tag partner / extra, 2 reserve (party member that is not on stage yet)
  u16  hp_max                    u16 (stat +0x10B0 saturated to 65535; the viewer scales bars by it)
  u16  brv_base                  base bravery (+0x10AC) saturated
  u8   party_pos                 position in the owner's party order (0 = first)
  str  char_name                 optional override for modded characters (roster.txt nm=), empty for retail
u8   header_rev                  LAST byte of the header: 1, +1 whenever the fighter list changes (a tag extra appears, a slot's character changes after a
                                 tag-in / KO replacement, an owner becomes known); the server keeps the highest revision seen for a match and
                                 replaces its fighter list and player list by that header's. Readers that do not know it stop before it.
```
`fighter_count` grows only with `header_rev`; `fid`s are never reused for another slot. The server never takes a fighter away: when the
list grows it sends live viewers the new info before the ticks that carry the newcomer, and its next state record is a keyframe (a
keyframe's length gives its fighter count, a delta has as many as the state it changes; ticks before the growth hold fewer fighters). A slot fighter keeps its `fid` when the retail game
replaces its character: the `char_id` of that fid changes in the next revision and a TAG_IN event marks the tick.

Mode table (`mode`): 0 unknown, 1 1v1 pad link (Communications / Quick Battle online; includes the rollback path), 2 Group Battle
(game's own room), 3 Tag 2v2, 4 Tag 3v3, 5 FFA (any team layout), 6 PvE tag (humans vs CPU party), 7 Assist battle (assists on,
1v1 or tag), 8 Party 5v5 (retail party battle), 9 other. The mode is a hint for the UI; the real layout is `team` / `fighter_count`.
The header is the single source of truth for `fid`, teams, chars; ticks only carry fids.

### 3.3 0x03 TICKS (active publisher -> server): a batch of 1..4 consecutive logic ticks, plus events
```
u32  first_tick
u8   tick_count                  K (1..4)
u8   flags                       bit0 = first tick is a KEYFRAME (all fighters complete); bit1 = battle is paused / frozen (game pause menu)
u16  event_base_seq              event_seq of the first event record in this datagram
u8   event_count                 E (0..32); events here are every event with seq > last acked (retransmit window) up to 32
[ for each tick: tick record, see 4 ]
[ E x event record, see 5 ]
```
A keyframe is sent every 60 ticks (2 s) and on active-publisher takeover and when the server's ACK says `want_key`.
A batch of K ticks at 30 Hz is 33 ms * K of audio-visual time; default K = 3 (10 datagrams/s), the server MAY set `K` / `decimate` in WELCOME.
Datagrams carry the **absolute** `first_tick`, so loss is harmless and decoding is stateless: **the first tick record of every datagram is
a full record** (all fighters, absolute values); the following ticks of the same datagram are deltas against the previous record in the
datagram. This costs ~28 B/fighter once per datagram (see 7). `flags.bit0` is always 1 in v1 (first record is full); a server ACK with
`want_key` forces an *extended* keyframe, which in v1 is identical to a normal one (reserved for the v1.1 entity list).

### 3.4 0x04 HEARTBEAT (any publisher, 1 Hz)  `u32 tick, u8 state (0 lobby/loading, 1 fighting, 2 ended), u8 active_I_believe, u16 reserved`
### 3.5 0x05 RESULT (publisher -> server, any publisher; retransmitted until ACK flag `result_ok`)  see 6
### 3.6 0x82 ACK (server -> publisher), at most 2 per second per publisher
```
u8   have_header                 1 = the server has this match's header (stop retransmitting it)
u8   active                      1 = you are the active publisher: send TICKS / EVENTS
u8   want_key                    1 = send an extended keyframe now
u8   result_ok                   1 = the RESULT was stored
u32  last_tick                   the server's newest tick of this match
u16  acked_event_seq             every event with seq <= this is stored; do not resend
u16  K_max                       maximum ticks per datagram the server wants (default 4)
u8   decimate                    publish every n-th logic tick (default 1; the server raises it when overloaded)
-- optional trailing fields (a reader takes what the payload length covers) --
u32  budget_bps                  link budget, 0 = no limit
u8   bflags                      bit0 = degraded: send no ticks, only events / heartbeats
u8   quality                     0..100
u32  echo_seq                    the publisher datagram seq this ACK answers
u8   rflags                      bit0 = rank-change notifications are waiting (GET /api/my/rank)
u16  viewers                     people watching this match live now (the game shows a small notice when it rises)
```
### 3.7 0x81 WELCOME (server -> publisher): `u8 proto, u8 flags (bit0 = full, you are throttled), u16 K_max, u8 decimate, u32 server_unix, str motd`
### 3.8 0x06 BYE (publisher -> server): `u8 reason` (0 normal, 1 left the room, 2 closed game, 3 opted out). Sent best effort when the match ends or sharing is switched off.
### 3.9 0x83 ERROR (server -> publisher): `u8 code (1 bad version, 2 bad tag, 3 rate limited, 4 banned, 5 unknown match)`, `str text`. Client backs off 60 s on 2..4.

## 4. Per-tick fighter state

`tick` = the battle's logic tick (30 per second, the game's gameplay frame): the lock-step frame number in the tag modes
(`dissidia_netplay_ls_frame()`), else `floor(battle_age / 2)` (battle age counts 1/60 s ticks of running battle, 2 per logic tick).
Tick 0 = the first fighting tick (after the intro / banter); ticks before that are not published. `clock_s = tick / 30`.

### 4.1 Full tick record (first tick of every datagram)
```
varint  active_mask              bit f = fighter f (fid) is present in this record (on stage or parked); others are omitted
for each present fighter in fid order:
  i16   x, y, z                  position, game units * 32 (range +-1024 u), from actor +0x80 / +0x84 / +0x88
  u8    yaw                    facing, 256 steps per turn: yaw = atan2(fx, fz) over the facing vector at actor +0x350 / +0x358, 0 = +z axis,
                               counter-clockwise from above (+x = 64); see 8 for the verification note
  u16   script                   current script id (actor +0x180, the id the move table / p_se keys on; fallbacks: low 16 of +0x540)
  u16   motion                   current motion (clip) index: the u16 at +2 of the p_se script row at actor +0x17C; 0xFFFF = unknown
  u16   mtime                    motion time in 1/4 timeline tick, actor +0x1A8 (timeline ticks are 1/60 s); saturates at 65535 (273 s)
  varint hp                      live HP: (status +0xC) - (status +0x8), min 0, status = *(actor + 0x52C)
  zz     brv                     live bravery: i16 at status +0x14 (negative = broken-and-cleared); sent as a signed varint
  u8    ex                       EX gauge 0..200 (status +0x18 float, 0..10000, * 0.02)
  u8    assist                   assist gauge 0..200 (status +0x1C float, 0..10000, * 0.02), 255 = fighter has no assist
  u16   flags                    see 4.3
  u8    target                   fid of the fighter's lock-on target (actor +0x2FC), 0xFF none
```
~26-28 bytes per fighter; 2 fighters ~58 B, 10 fighters ~280 B. This is the dominant cost of a datagram (once per datagram).

### 4.2 Delta tick record (every following tick of the datagram)
```
varint  changed_mask             bit f = fighter f differs from the previous tick in this datagram (0 = "nothing changed")
for each changed fighter, in fid order:
  u8    fmask                    bit0 pos (3 x zz delta in 1/32 u), bit1 yaw (zz delta, wraps), bit2 script+motion (u16 + u16 absolute),
                                 bit3 mtime (u16 absolute) , bit4 hp (zz delta), bit5 brv (zz delta), bit6 ex/assist (2 x u8 absolute),
                                 bit7 flags+target (u16 + u8 absolute)
  fields in that order
```
mtime rule (matches the server's decoder): in a delta record a fighter is in `changed_mask` whenever ANY of its fields differs from the previous
record, including a plain motion-time step; its `fmask` is then 0 if only the motion time advanced by exactly 8 quanta (2 timeline ticks = one
logic tick). With bit3 (mtime) clear the decoder adds 8 to the motion time **only if bit2 (script + motion) is also clear**, else the motion time
stays as it was. A fighter NOT in `changed_mask` is carried over unchanged (hit stop / pause: nothing moved).
A fighter missing from `active_mask` of a full record keeps its previous state (a fighter that has never been seen is all zero with the `tagged_out` flag); the client omits fighters that are not constructed yet.

### 4.3 Fighter flags (u16)
| bit | name | source |
|---|---|---|
| 0 | ko | live HP 0 or ko state (fighter is out; viewer plays the defeat) |
| 1 | down | on the floor / knocked down (script classes 5xx-7xx + game's down state) |
| 2 | broken | bravery broken (brv <= 0 and the break window; the glass-shatter state) |
| 3 | ex_mode | EX Mode on (actor +0x5B2 bit 2) |
| 4 | ex_burst | in an EX Burst (burster or victim; controller `*0x08A405E0`, +0x278 != 0, +0x26C burster, +0x270 victim) |
| 5 | summon | a summon is active for this fighter's side (viewer shows the summon effect; the summon's own actor is an aux entity, 8) |
| 6 | assist | this fighter's assist partner is on stage |
| 7 | tagged_out | parked / reserve: not on stage (position is off-stage, viewer hides it) |
| 8 | spectating | the human who drives it is out for good and spectates (FFA, tag) |
| 9 | airborne | y above the ground at its position (position y > ground + 0.5 u; viewer may recompute) |
| 10 | frozen | frozen / hit stop (actor +0x908 bit 1) |
| 11 | invulnerable | armour / invincible window (best effort, may stay 0) |
| 12 | local | this fighter is the publishing client's own fighter (actor +0x5B0 bit 2); differs per publisher, ignore for merging |
| 13 | cpu | CPU driven |
| 14,15 | reserved | 0 |

### 4.4 0x07 ENTITIES (active publisher -> server): the non-fighter battle objects (spectator-3, optional)
Sent right after each TICKS datagram with the **same `first_tick` and tick count** (an old server ignores the unknown type; a datagram that is lost leaves the objects out for those ticks only: every
datagram is self-contained). Objects are the magi **bullets** (projectiles, beams, orbs: the battle overlay's bullet update FUN_08AD2AF4, one per bullet), summoned objects (actor kind 3), assists (kind 1),
EX cores (kind 6) and other kind != 0 actors. Read only; at most 32 per tick (`slot` 0..31, stable while the object lives; `gen` changes when a slot is reused).
```
u32  first_tick
u8   tick_count                 K (1..4)
first tick:  varint present_mask (bit = slot), then per present slot (ascending) a full entity record
next ticks:  varint present_mask, varint changed_mask (subset of present), per changed slot: u8 fmask
             bit0 = a full record follows (new slot, or owner / kind / type / gen changed), else bit1 pos (3 x zz delta, 1/32 u), bit2 yaw (zz delta, wraps) + pitch (zz delta),
             bit3 state, life, scale (3 x u8 absolute); a present slot that is not in changed_mask is unchanged
full entity record (16 B):  u8 owner (fid, 0xFF none)  u8 kind (1 bullet, 2 beam, 3 summon, 4 assist, 5 EX core, 6 other)  u16 type  u8 gen  i16 x,y,z (game units * 32)
             u8 yaw (256 / turn, as fighters)  i8 pitch (+-64 = +-90 deg, + up)  u8 state (bullet: 0 birth, 1 flight, 2 dying; actors 1)  u8 life (age / lifetime * 255, 255 unknown / no limit)
             u8 scale (bullet size * 32, 0 unknown)
```
`type`: bullets = the magi record id (u16 at the emitter's record, 0xFFFF unknown), assists = the assist's character id, summoned objects / others = the actor's script id. `owner` = the fighter that owns the
emitter / master (an assist's bullets belong to the caller).
**Assists** (kind 4) are listed only while they are out (the game keeps the dismissed actor, on script 1, where its last attack ended). Their `state` and `life` bytes hold the actor's script id (low, high) and
`scale` is 1, which marks this encoding: the viewer animates the assist from it. Streams without the mark (older clients) have `state` 1, `scale` 0; a viewer hides an assist there once it stands still. Server storage: an R_ENT record (u32 tick, u8 n, n x (slot, owner, kind, type, gen, x, y, z, yaw, pitch, state, life, scale)) before the tick's KEY / DELTA, written only when the list changed; an
empty list is written when the objects are gone. Web JSON: the tick message carries `"o": [[slot, owner, kind, type, gen, x, y, z (m), yaw (rad), pitch (i8), state, life, scale], ...]` while objects exist.
HP_MOVE (0x17, `extra` = the title): the title is read from the character's text bank (glyph codes, see `spectate.cpp`), "Bravery Break!" style prompts never reach it.

## 5. Events

Event record (inside TICKS, retransmitted until ACK'd, ordered by `seq`):
```
u16  seq        publisher-wide event sequence, wraps; the server de-duplicates by (tick, type, a, b) across publishers
varint tick     the logic tick it happened on (absolute)
u8   type
u8   a          fid of the main fighter (victim / actor), 0xFF none
u8   b          fid of the other fighter (attacker / target / replaced), 0xFF none
zz   value      type dependent (below), 0 if unused
u8   n          number of extra bytes (0..8; HP_MOVE: 0..32, servers accept up to 32 for any type)
u8[n] extra
```
| type | name | a | b | value | note / how the client detects it |
|---|---|---|---|---|---|
| 0x01 | BRV_BREAK | victim | attacker | bravery stolen (BRV points the attacker received) | victim's BRV crosses to <= 0 from > 0 in one tick |
| 0x02 | BRV_HIT | victim | attacker | BRV damage (positive) | victim BRV decreases; NOT emitted for every tick of a multi-hit flurry within 3 ticks (merged, summed) |
| 0x03 | HP_HIT | victim | attacker | HP damage | live HP drops |
| 0x04 | KO | victim | killer / 0xFF | victim's remaining team members (0 = team out) | live HP reaches 0 |
| 0x05 | EX_MODE_START | fighter | | | EX flag rises |
| 0x06 | EX_MODE_END | fighter | | 1 = ran out, 2 = EX burst finished it, 0 unknown | EX flag falls |
| 0x07 | EXB_START | burster | victim | | EX Burst controller becomes active |
| 0x08 | EXB_END | burster | victim | 1 = completed (hit landed), 0 = failed / cancelled | controller becomes inactive |
| 0x09 | SUMMON | summoner | | summon id (game's summon index, 0xFFFF unknown) | summon cut-in starts (summon flag rises) |
| 0x0A | ASSIST_CALL | caller | | assist char id | assist gauge drops by >= 4500 in a tick while the assist flag rises |
| 0x0B | TAG_IN | fighter in | 0xFF | in-char \| out-char << 8 \| hp_max << 16 | slot's fighter changes (tag modes, party battle, KO replacement, FFA reserve). `value` (added 5 Dec 2026, backward compatible: old readers ignore it, 0 = unknown): the character now standing in the fid (u8), the character that stood there before when the body was replaced in place (u8, 0 = unchanged / unknown), and the incoming character's hp_max (15 bits, 0 = unknown). A TAG_IN is also sent when a slot's body changes while it stands on the field. The header lists only ONE character per fid (the highest `header_rev`), so a viewer must take the character at a time from these events (and, in older recordings, from the entrance BANTER line that follows). |
| 0x0C | TAG_OUT | fighter out | fighter in | 1 = KO, 0 = voluntary / swap | same event, second record for the leaving fighter |
| 0x0D | WALL_RUSH | attacker | victim | | reserved in v1 client (not emitted yet; the viewer should not depend on it) |
| 0x0E | CHASE | attacker | victim | 0 start, 1 hit, 2 miss | START only when a foe's blow-away of the victim (scripts 700/701/750/751, not repeated within 60 ticks) is followed within 45 ticks by the attacker's dash (>= 2 ticks at >= 2.5 units/tick, closing on the victim from <= 30 units), emitted at the dash, once per chase (see CHASE_END 0x1C); the rest reserved |
| 0x0F | EX_CORE_PICKUP | fighter | | 1 = EX core, 2 = EX force orb | reserved in v1 client |
| 0x10 | STAGE_TRAP | victim | | trap id | reserved in v1 client |
| 0x11 | PLAYER_LEFT | fighter(s) of that player's first fid | | pid | player disconnected / forfeited / closed the game |
| 0x12 | PAUSE | | | 1 pause, 0 resume | pause menu (lock-step games pause for everybody) |
| 0x13 | LOW_HP | fighter | | | HP <= 25% (convenience for the viewer's heartbeat sound / vignette) |
| 0x14 | LOCK_ON | fighter | target | | lock-on target changed |
| 0x15 | MATCH_START | | | | tick 0 |
| 0x16 | MATCH_END | winner team or 0xFF | | result code (see 6) | the fight ends; the RESULT message follows |
| 0x17 | HP_MOVE | attacker | | | **optional (3 Dec, spectator-2).** The game started its HP-attack name banner (the navy plate with the white serif title, e.g. "Gungnir"). `extra` = the short title, UTF-8, <= 32 bytes, nothing else of the game's text. Sent only when the title could be read; a viewer shows no banner without it. Read only: the client hooks the banner start (FUN_08856D70) and copies the string out of the fighter's text bank. |
| 0x18 | SE | emitter fighter or 0xFF | | cue = 100 x bank id + slot (the game's sound id; assists carry +50000) | **audio (spectator-audio).** The game requested a sound effect (FUN_088A24D4 category 1). Read only; emitter known for timeline `sound` ops (0x0303 / 0x0311), 0xFF for hit sounds and stage SE (the viewer places those at the victim / centre). Deduped (same cue + emitter within 2 ticks) and rate limited (4 per tick) by the client. |
| 0x19 | VOICE | speaker fighter or 0xFF | | cue (voice bank id x 100 + slot; the engine's variant offset is included) | a fighter voice line (category 2, FUN_0884EA08 voice slot). 3 per tick at most. |
| 0x1A | BGM | 0xFF | 1 playing, 0 stopped / faded out | for b = 1: `bgm_entry.bin` track id in the low 10 bits, seconds played so far in the bits above (`id \| secs << 10`); 0 for a stop | the battle music: sent at the match start (the track usually started while the battle loaded), when the game starts (FUN_0889F234) or fades out (FUN_0889F264) a track, and repeated every 5 s as a state beacon so a viewer who joins or seeks late learns the track and the position. The viewer maps the id to the disc's `DATA/BGM/<file>` through `bgm_entry.bin` of its own ISO. |
| 0x1B | BRV_MOVE | attacker | | ability id (low 16 bits, the game's `ablt` id, e.g. 0x0F05) \| type << 16 (0 brave, 1 HP) | **optional (4 Dec, spectator-log2).** The fighter started an attack (brave or HP): `extra` = the move's name, UTF-8, <= 32 bytes, read from the player's own game data (nothing of the game's text is shipped): the fighter's current action -> its comb command -> the `ablt` record -> the ability-name table. Sent at the start of the command (once per combo, not per press), only when the name could be read; old viewers ignore the type. A viewer labels the attacker's BRV hits of the next ~3 s with it (and its HP hit when no HP_MOVE banner came). |
| 0x1C | CHASE_END | attacker | victim | 0 petered out (1.5 s without a dash at the victim or a blow-away), 1 victim KO, 2 attacker KO / out or victim out, 3 another attacker took over | **optional (4 Dec).** The chase that CHASE (0x0E) started on that victim is over. **One CHASE start per chase**: while the same attacker's chase of a victim is running, further confirmed dashes only keep it alive (older clients re-sent CHASE every 0.2-0.4 s of one chase). Every CHASE start is closed by a CHASE_END, except a chase still running at MATCH_END. Receivers that do not know 0x1C ignore it; a viewer that sees no CHASE_END in a stream treats a repeat of CHASE for the same pair within 5 s as the same chase. |
| 0x1D | BANTER | speaker fid (0xFF unknown) | bit 0 = kind (0 start-of-battle / intro line, 1 a called-in or tagged-in fighter's entrance line), bits 1..6 = the speaker's character id (0 unknown), **bit 7 = "not played in the game"** (5 Dec, spectator-banter2: the game LOADED this fighter's line but never started it, e.g. the recording player's own quote in a 1v1; see below) | **ticks since the line started** (>= 0; the event's tick is the tick it was published on, which can be later than the start: see below) | **optional (4 Dec, spectator-banter).** The game started a streamed voice line: the pre-battle banter (the retail intro's quote, and in the tag modes every start-of-battle partner's quote) or the entrance line of a fighter that tags / is called in. `extra` = the line's file stem (`<abbr>_battle_<NN>`, ASCII, e.g. `sf_battle_65`; the viewer reads `voice/<lang>/battle/<stem>.at3` from its own disc). Read only: the client wraps `FUN_08B0D938` (start the loaded line object; the loader `FUN_08B0D7F4` names the speaker's actor) and the entrance code of tagteam.cpp. These lines are NOT sound requests, so they never appear as VOICE (0x19). **Always recorded, even before the match is published**: the intro is over (or far advanced) when a client gets to publish, and a tag battle publishes only once its start-of-battle partners are in (the retail intro is held for their banters), so the intro lines of the first published tick carry `value` = ticks since they began (up to a few hundred); a viewer places a line at `event tick - value`, which can be before the first published tick (playback of such a stream starts early, see the web app). At most 4 lines per tick; an old client never sends it. |
| 0x1E | BANTER_TEXT | speaker fid | chunk index (0..3) | same `value` as the BANTER it belongs to | **optional.** The line's caption (the subtitle the game shows), UTF-8, <= 32 bytes per event, <= 4 chunks, concatenated in index order; (speaker, value) pairs a chunk with its line. Read from the player's own game data (the caption text bank `0x09B6C2B0`, record = the halfword at +16 of the line's name record), never shipped with the client or the viewer; not sent when the text could not be read. |
| 0x1F | BANTER_ANIM | speaker fid | 0 | same `value` as the BANTER it belongs to | **optional (5 Dec, spectator-banter2).** The speaker's pose when his line began, `extra` = `"<script>,<motion>,<mt>"` (decimal: the actor's script id `+0x180`, motion id `+0x17E` and motion time `+0x1A8 * 4`, the same numbers as the ENT records' script / motion / mtime). In the retail intro this is the intro pose (script 1100, per fighter motion ids 3899 / 3900 / 3901 ...): a viewer with the disc plays that motion on the real model during the line, one without it plays a generic intro stance. Paired with its line by (speaker, `value`). |
**Lines the game did not play (BANTER bit 7).** The loader `FUN_08B0D7F4` runs for every fighter's line but the retail 1v1 intro plays only the enemy's (`FUN_08B0D938`): the recording player's own line is loaded and silent. On the first drain of a battle the client also publishes every loaded-but-unplayed intro line, flagged with bit 7, with its caption (the player's own text bank) and the speaker's pose sampled when the first line of the battle played. `value` of such a line is chosen so that it sits just before the earliest played line (the viewer's own length estimate of the line + 0.5 s); a viewer may re-pack it (the web app does, with the decoded clip's real length) and orders the intro: unplayed lines first, then the retail-played lines in time order. Old viewers see char id + 64 for such a line; old clients never send the flag.
**HP attacks can land in two stages.** The game itself applies an HP attack's damage twice: the hit, then a follow-up of exactly 25 % of it about 6-10 ticks later (as the victim's reaction script changes, e.g. 750 -> 754), so the stream has two HP_HIT events for one attack (same victim, same attacker). They are real events; a viewer should show them as one multi-hit attack (sum the HP_HITs on one victim < ~0.6 s apart). Since 4 Dec the client also keeps the first stage's attacker for the follow-up.

**Event order.** In the stored record stream and on the wire an event record FOLLOWS the state record of its tick; the web JSON (`webcompat.Conv`) therefore puts it into that tick's message (before 4 Dec it rode the next tick's message, which made viewers derive a second event from the state change).

The server forwards events to viewers unchanged and uses them for history stats; the viewer's effects layer keys on `type` and `a` / `b`,
and on the tick for synchronisation with the animation (play the effect when the interpolated state reaches `tick`).
Types 0x0D, 0x0F, 0x10 are defined so the web app can build the effects now; they will be switched on without a protocol change.

## 6. Result (0x05 RESULT payload)
```
u8   result_version  1
u8   end_kind        0 unknown, 1 KO, 2 time up, 3 forfeit / disconnect, 4 draw, 5 aborted (match cancelled before tick 300)
u8   winner_team     team index, 0xFF = none / draw
u32  end_tick
u8   fighter_count N
for each fighter: u8 fid, u16 hp_left, i16 brv_left, u16 ko_count, u32 hp_damage_dealt, u32 brv_damage_dealt, u16 max_combo (0 if unknown), u16 reserved
u8   player_count P
for each player: u8 pid, u8 placement (1 = winner; FFA rank), u32 score (game's result points, 0 if not read)
```
Sent by every client when the match ends (the lock-step result is identical), retransmitted until ACK'd; the server keeps the first and
checks the others for agreement.

**Result extensions (optional trailer, added 3 Dec; backward compatible).** After the player list a publisher MAY append:
```
u8   ext_count
for each: u8 type, u16 len, len bytes
  type 1  FIGHTER_FLAGS  len = fighter_count: one u8 per fighter in the fighter list's order
          bit0 = the fighter started / entered the fight (0 = a planned fighter that never came in: "did not enter")
          bit1 = a tag-in came in for it (the free-for-all result's "A > B")
  type 2  PLANNED        u8 n, then n x (u8 fid, u8 char_id): planned partners / reserves that never entered, `fid` = the fighter
          they stood behind (free-for-all result screen; at most 16)
```
A reader that predates the trailer stops after the player list; a reader that knows it skips unknown types and ignores a cut trailer.
The server passes the fields through: stored result JSON `fighters[].started` / `tagged_in` and `planned: [{fid, char_id}]`, and the same
keys in the web header's `result` (`webcompat.header`). Publishers without the data (non-FFA, older builds) simply omit the trailer.

## 7. Quantisation, delta coding, bandwidth

| field | encoding | resolution / range |
|---|---|---|
| position | i16, 1/32 u | 3.1 cm-ish (game units are about metres), +-1024 u; stages are < +-300 u |
| yaw | u8 | 1.4 degrees |
| motion time | u16, 1/4 timeline tick | 4 ms; one logic tick = 8 quanta |
| HP | varint | exact |
| BRV | zz varint | exact |
| gauges | u8, 0.5 % | |
| tick | varint / u32 | 30/s |

Estimated size (to be replaced by the numbers measured by the client in the report):
* full record per fighter ~28 B; delta record ~2 B idle, ~6 B moving.
* datagram: 30 header + 8 tag + 3 ticks (1 full + 2 delta) + events: 2 fighters ~ 100 B, 4 fighters ~ 190 B, 10 fighters ~ 400 B.
* 10 datagrams per second: **1v1 ~ 1.0 KB/s**, 4 fighters ~ 1.9 KB/s, 10 fighters ~ 4 KB/s; plus HEARTBEAT ~ 50 B/s per client; events
  ~ 20-60 B each, a fight has 1-3 per second. One match costs the server's uplink ~ viewers x that; ingest is ~ 1-4 KB/s per match.
* Standby publishers cost ~ 100 B/s each (heartbeat + header retransmission until ack).
Viewer side: the server forwards TICKS decoded or raw; browsers interpolate with a 150-250 ms jitter buffer. With `decimate = 2` (15 Hz)
the stream halves; the viewer interpolates between ticks (positions linear, yaw shortest arc, motion time linear within one motion index).

## 8. Game facts the viewer / web app needs
* **Characters** (`char_id`): 1 Warrior of Light, 2 Garland, 3 Firion, 4 Emperor, 5 Onion Knight, 6 Cloud of Darkness, 7 Cecil, 8 Golbez,
  9 Bartz, 10 Exdeath, 11 Terra, 12 Kefka, 13 Cloud, 14 Sephiroth, 15 Squall, 16 Ultimecia, 17 Zidane, 18 Kuja, 19 Tidus, 20 Jecht,
  21 Shantotto, 22 Gabranth, 23 Chaos, 24 Kain, 25 Gilgamesh, 26 Tifa, 27 Laguna, 28 Yuna, 29 Prishe, 30 Vaan, 31 Lightning,
  32 Feral Chaos, 33 Aerith. Costume 0 = manikin (the "Imitation..." crystal look), 1..3 = outfits. Modded characters: `char_name`.
* **Stages** (`stage_id`): 0 Old Chaos Shrine, 1 Pandaemonium, 3 World of Darkness, 4 Lunar Subterrane, 5 The Rift, 6 Kefka's Tower,
  7 Planet's Core, 8 Ultimecia's Castle, 9 Crystal World, 10 Dream's End, 11 Edge of Madness, 12 Order's Sanctuary, 15 Empyreal Paradox,
  16 Sky Fortress Bahamut, 17 Orphan's Cradle, 18 Phantom Train, 19 M.S. Prima Vista, 20 Crystal Tower, 21 Pandaemonium Top Floor
  (2 = the second Pandaemonium map `two05`, 11 = `org00`, both unused by Quick Battle; 13, 14 have no map; table measured in spectator.md Spectator-5).
* **Animation**: `motion` is the clip index in the character's motion bank (the n-th clip of `p_<code>.objx`'s motion set / the `p_se`
  type-8 timeline index), `mtime` is the position inside that clip in timeline ticks (60/s). The Studio's `moves.js` reads the same
  tables: `motion_map` maps script id -> motion index; this stream gives both so a viewer without the table still plays the right clip
  (`motion`), and a viewer with it can verify (`script`). Motion index 0xFFFF = unknown: fall back to a script-class pose (idle if script
  < 100, run, hit-react 500-798, blow-away 700/701/750/751, evade/guard 400-471, KO).
* **Coordinates**: right-handed, y up, units about metres, x/z the floor. Origin = the stage's centre as the game uses it; per-stage
  bounds are in the game's stage data, not sent. `yaw` is derived from the facing vector the game draws the model with (`+0x350/+0x358`);
  the viewer should verify the sign/offset once with a known pose and flip with a constant if needed (the sink prints yaw for a check).
* **HP/BRV**: `hp_max`, `brv_base` in the header; a fighter's BRV bar is `brv` (can exceed base after steals), HP bar is `hp / hp_max`.
* **Teams**: header `team` per fid. 2v2/3v3: one team index per side. FFA any grouping. A "fighter" is anything with a HUD slot: slot
  fighters and the tag modes' extras. Assist partners / summons are NOT fighters; they appear as flags + events in v1 (aux entity list is
  a v1.1 extension, section 11).
* **Pause**: ticks stop while the pause menu is up (lock-step games pause for everybody); TICKS carry flag bit1 for it. Hit stop and
  slow-motion keep ticks flowing with unchanged `mtime` (the stream shows it by `mtime` not advancing by 8).

## 9. Server duties (for the server and web app agents)
* Validate version, tag, size; per-publisher rate limit (<= 40 datagrams/s, <= 8 KB/s); drop anything that fails the tag.
* Track matches by `match_id` with the 2.2 fallback merge; keep the header, the newest tick, the event list, the result; elect the active
  publisher (2.1) and send ACKs; store ticks for replay (full records can be the datagrams themselves, ~1-4 KB/s => ~5 MB for a 20 min
  match, compress per match).
* Live list: matches with a header and a tick within 10 s. Serve to browsers over WebSocket. Suggested JSON per batch:
  `{"m": "<hex id>", "t": 12345, "f": [{"i":0,"x":1.25,"y":0,"z":-3.5,"yaw":1.57,"s":10000,"mo":59,"mt":12.5,"hp":3200,"brv":1100,"ex":50,"as":100,"fl":8,"tg":1}], "e": [{"q":17,"t":12340,"k":"brv_break","a":0,"b":1,"v":900}]}`.
* Names are user-provided: escape on output, length-limit, apply a profanity filter if the site wants one. Honour opt-out: a `BYE reason 3`
  ends and (server option) deletes that match.
* Do not trust `winner_team`/stats beyond display: any publisher can lie; cross-check publishers when more than one reports.

(Identity, ranking and what is kept on deletion: tools/spectate_server/PROTOCOL_V2.md section D.)

## 10. Versioning
`version` byte in every datagram; HELLO carries `proto_min..proto_max`; the server picks and rejects others with ERROR 1. v1 additions
that keep the version: new event types, new flag bits (readers must ignore unknown), trailing bytes in ACK / WELCOME (readers ignore
extra), longer `extra` in events. Anything that changes a layout bumps the version.

## 11. Open items (known gaps of v1, not blockers)
* Aux entities: done in spectator-3 as the separate 0x07 ENTITIES datagram (4.4).
* Wall rush, EX core pickup, stage trap events are defined but not yet emitted by the client (no stable game-side signal found yet).
* `rules[]` bytes: only the fields the client can read are filled; the rest are 255.
* Camera stream (the retail broadcast camera) is not part of v1; the viewer chooses its own camera.
* Result stats (damage dealt, combos) are derived from the event stream by the client; may be 0 when a match is joined mid-way.

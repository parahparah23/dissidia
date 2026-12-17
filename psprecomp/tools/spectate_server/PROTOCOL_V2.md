# Spectator protocol v2 (delta over SPECTATOR_PROTOCOL.md v1) - the one document for the client side

v2 changes three things: (A) the token never travels over UDP any more (registration and recovery over HTTPS), (B) the server tells each
publisher a link budget, (C) web sign-in for deleting your matches. Everything else (match_id, MATCH_HEADER, TICKS, events, RESULT,
the per-tick state, ACK/active election) is exactly v1. The server speaks v2 only (datagram version byte 2).
Base URL: `https://dissidia.schindlershadow.com/watch` (`<base>` below); UDP `dissidia.schindlershadow.com:27610`.

## A. Identity: register once over HTTPS, never send the token on UDP
1. **Register** (once per install, when sharing is first used): `POST <base>/api/register` (empty JSON body) ->
   `{"proto":2,"publisher_id":"<16 hex>","token":"<32 hex>","recovery_code":"XXXX-XXXX-XXXX-XXXX-XXXX","udp_port":27610}`.
   Rate limited per IP (HTTP 429: retry later, do not loop). Persist `publisher_id` (u64), `token` (16 bytes) and `recovery_code` next to
   settings.ini. The publisher_id and token are secrets: never show them, never log them, never put them in a URL, a report or a screenshot.
   Show the recovery code to the player ONCE with the text "Write this down. It lets you get your match history back after a reinstall,
   and delete your matches if you lose the game."
2. **Datagrams**: header byte `version = 2`; `publisher_id` = the registered id; `tag` = first 8 bytes of HMAC-SHA256(token, datagram bytes before the tag), as in v1.
3. **HELLO (0x01)** no longer contains the token. New payload: `u8 proto_min(2), u8 proto_max(2), u8 platform, u8 flags, str game_version,
   str display_name, u8[8] mac_hash` (padded to >= 64 bytes total, as before). It is tagged like every other datagram.
4. **No TOFU, no rebinding over UDP.** If the server does not know the publisher_id it answers ERROR code **6 "register first"**
   (the only untagged answers are ERROR 6 and ERROR 1; their tag field is 8 zero bytes). On 6: register (step 1), save, retry HELLO. A
   datagram with a bad tag is dropped silently. ERROR 4 = banned (stop, back off 60 s, as in v1).
5. **Sequence numbers**: `seq` counts up per datagram per session; a valid HELLO resets the server's replay window, so start at any value
   (1 is fine) after every HELLO; never reuse a seq within one session.
6. **Recovery** (reinstall, lost settings): `POST <base>/api/recover` `{"recovery_code":"..."}` (the code alone is enough: it is 100 bits and
   identifies the publisher; `"publisher_id"` may be added but is optional) -> same JSON as register, with the old publisher_id, a NEW token and
   a NEW recovery code (the old token and old code are dead; replace all three on disk). 403 = wrong code, 429 = rate limited (per IP, and
   5 wrong codes per id per hour; back off and tell the player). Settings entry "Reconnect with recovery code" asks only for the code.
   An id can only be re-keyed by this call or by the server admin; there is no takeover by timing out.
7. **Delete my matches from the game**: `DELETE <base>/api/my/matches` with headers `X-Spectate-Publisher: <id hex>` and
   `X-Spectate-Token: <token hex>` -> `{"deleted":n,"anonymised":m}`. Semantics: matches nobody else shared are deleted; in matches other
   players also shared, your name becomes "Player N". (A player who lost the install can do the same on the website, or via
   `POST <base>/api/my/matches/delete {"recovery_code":"..."}`.)
8. **Opt-out BYE (reason 3)** follows the same rule: a match nobody else contributed to is not stored; otherwise it stays and your
   own name claims are dropped ("Player N" unless another player's client sent a name for you).

## B. Link quality and budget (server -> client, optional trailing fields; v1 readers ignore them)
- **HEARTBEAT (0x04)**: the old `u16 reserved` is `u16 rtt_ms` = the client's smoothed round-trip time to the server (0 = unknown),
  measured with the ACK's `echo_seq` (below).
- **ACK (0x82)** after the 13 v1 bytes: `u32 budget_bps` (0 = no limit), `u8 bflags` (bit0 = degraded: event-only, no ticks; `decimate` is authoritative for the tick rate), `u8 quality` (0..100),
  `u32 echo_seq` (the `seq` of the client datagram this ACK answers). Parse only if the payload is >= 23 bytes.
- **decimate** (existing ACK field) now follows link quality: 1 = 30 Hz, 2 = 15 Hz, 3 = 10 Hz, 15 = 2 Hz (worst links, bflags bit0 set);
  `K_max` stays 4. With decimate d the client sends every d-th logic tick; tick i of a datagram is `first_tick + i*d`, and the sender writes
  `d-1` into bits 4..7 of the datagram `flags`. Events are never decimated.
- Standby clients keep sending 1 Hz heartbeats (with `rtt_ms`); the server picks the active publisher by link score (loss, jitter, RTT,
  late ticks) with hysteresis (better by 15 points for 3 s); `ACK.active` stays the only thing that tells a client to send ticks.

## C. Web sign-in from the game (so players can manage their matches on the website)
`POST <base>/api/weblogin` with headers `X-Spectate-Publisher` and `X-Spectate-Token` ->
`{"code":"XXXXX-XXXXX","expires_in":600,"link":"https://dissidia.schindlershadow.com/watch/#/me?code=XXXXX-XXXXX"}`.
The code is single use and valid 10 minutes; the link carries it in the URL fragment (never sent to servers, never in access logs).
Settings > Network > Spectator gets a button **"Manage my matches on the web"** that calls this and shows the link as selectable text plus a
QR code of `link` (and "valid 10 minutes, one use"). Do not store the code. Rate limited (429) per publisher.

## Client checklist (in order)
1. Setting "Share my online matches" (opt-out, default on) unchanged. On first use or after ERROR 6: `POST /api/register`, persist, show recovery code once.
2. Switch all datagrams to version 2; HELLO without token (A.3); tag with the registered token; seq restarts after HELLO.
3. Parse the optional ACK fields; apply `decimate` (+ flags bits 4..7 on TICKS); report `rtt_ms` in HEARTBEAT.
4. Settings entries: "Manage my matches on the web" (C), "Delete my matches" (A.7), "Reconnect with recovery code" (A.6).
5. Never print publisher_id, token or recovery code to last_run.log, reports or the UI except the one-time recovery code display.

## D. Player identity and ranking (spectator-7, issue #179)

### D.1 What a "player" is
A player on the site is a SET of publisher ids (installs). Everything below is recomputed from stored facts (`pub_ident`, `manual_links`, the rating records), so a merge, an unlink or an erase re-rates everybody; nothing is incremental.
Links, in this order of trust (none of them uses the save data's own hash / player id, because many players share a downloaded save):
1. **Discord (HTTPS, preferred).** The client sends the numeric Discord user id it read from Discord's READY event: `POST <base>/api/identity` with the usual `X-Spectate-Publisher` / `X-Spectate-Token` headers and body
   `{"discord_id":"<digits>","link_uuid":"<uuid>"}` (either field optional; the same two fields are also accepted in the `/api/register` and `/api/recover` bodies). The server stores only `HMAC-SHA256(server secret, id)` (secret = 32 random bytes inside the DB), never shows it,
   and every publisher id that ever reported the same hash is one player. Sent at the first match after (re)registration, on every new match, and when the value changes (at most once per 30 min otherwise). Answer: `{"ok":true,"regenerate":false}`. 400 = malformed value, 401 = bad token, 429 = rate limit.
2. **Sidecar UUID (phone without Discord).** A per-player random UUID (v4) in the file `DSPLAYER.UID` INSIDE the main save folder (`ms0/PSP/SAVEDATA/<disc>GameData00/`), not in the PSP save data (not listed in PARAM.SFO, the game never reads it). Cloud sync packs it into the save container
   (`pack_save`; it is not part of `hash_save`, so creating it never triggers a sync) and writes it back on download, so a synced PC and phone share it. The save list's "export save" / .zip skips it, so downloaded or shared saves never carry a player's identity.
   Publishers that report the same UUID are one player, UNLESS that UUID was reported together with two different Discord ids (a copied file): then the UUID links nobody (Discord links still apply) and the answer to every non-Discord publisher of that UUID is `{"regenerate":true}`.
   The client then writes a fresh UUID and posts it. A save folder that does not exist yet has no sidecar; nothing is sent until one does.
3. **Manual (web "My matches" page).** "Link another device": sign in on that page with this device's one-time code ("Manage my matches on the web" in the game, `POST /api/me/link {"code":"XXXXX-XXXXX"}`, single use, 10 min) or the other install's recovery code (`{"recovery_code":...}`), which adds a link edge; "Unlink"
   (`POST /api/me/unlink {"device":"<8 hex>"}`) removes the device's manual edges AND clears its stored Discord hash / UUID (it re-links by itself only if it reports them again; the answer says `may_relink`).
4. **Display name** = the latest name any install of the player sent (`pub_names`, from the match headers: Discord name or save name). Renaming does not reset anything. "Player N" names (anonymised) never replace a real one.

### D.2 Ranking (`ranking.py`)
* Model: OpenSkill, Plackett-Luce variant (Weng-Lin; mu0 25, sigma0 25/3, beta 25/6, tau 25/300, kappa 1e-4), re-implemented without dependencies. It rates any number of teams of any size: 1v1, 2v2 / 3v3, free-for-all with any count (each human is a team, ordered by `placement`).
* Order: conservative score `mu - 3*sigma`. Rank numbers 1..N for players with at least `min_rated_matches` (default 5) rated matches; others are "Unranked" (`rank: null`) and listed after the ranked ones (`order` is the list position). No inactivity decay.
* A match is rated only if it is finished (RESULT without `incomplete`) and has human players on at least two different teams. CPUs (fighters with owner 255, CPU-filled sides) are ignored; a team with no human is dropped; humans nobody can be identified for are rated for that match only and never listed.
  W / L / D and "matches" use the same filter (finished, >= 2 humans). A team's placement = best placement of its humans, else `winner_team` (win 1, others 2), a draw ties all teams.
* Deterministic: matches are replayed in `(started, id)` order from the minimal rating records.

### D.3 What is kept when someone deletes (retention)
`rating_records` hold one minimal row per match: key, date, mode, per participant {team, placement, pseudonymous publisher id, characters + costumes} and the result. No names, no replays, no Discord id. They are written when a match is stored and updated when segments are appended / merged.
* Delete my matches (game, web, delete-all) and opt-out BYE: replay data and the name vanish as before (anonymised "Player N" in others' replays, whole match deleted if nobody else shared it; the name row is removed) but the rating records stay, so the player keeps their rank (shown as "Anonymous player" until a new match carries a name again) and identity links stay.
* **Erase my player profile** (`POST /api/me/erase-profile` with the web session, or `DELETE /api/my/profile` with the publisher headers): deletes the matches as above, blanks the player's publisher ids in every rating record (their opponents keep their own ratings, recomputed), and removes names, Discord hash, sidecar UUID and manual links. Admin match deletion (`delete_key`) also removes the rating record.
* Matches purged by retention (`keep_days` / `max_matches`) keep their rating records.

### D.4 Live updates and API
`/ws/lobby` additionally pushes `{"type":"history","match":<header>}` when a finished match is stored (or a segment appended), `{"type":"history","reload":true}` after deletions / merges / unlinks, and `{"type":"players"}` whenever ratings may have changed; the web app inserts the row / refetches (diffed).
`GET /api/players?q=&sort=rank|matches|recent|name&limit=` -> `{players:[{id,name,rank,ranked,order,rating:{mu,sigma,score},matches,rated,wins,losses,draws,last,chars,top_chars,top_costume:{char,costume}}],total,ranked,min_rated}`;
`GET /api/players/<id or name>` adds `recent`. `top_costume` = the costume used most with the most-played character (the podium's model). `/api/me` adds `devices` (`id`, `this`, `via` = discord/sidecar/manual, first/last seen) and `player`. `POST /admin/rerate` re-reads everything after a CLI change.

### D.5 Client checklist (additions)
6. After registration and at every new match: `POST /api/identity` with the Discord id when Discord is connected (`psp_discord::user_id()`) and the sidecar UUID when the save folder exists; on `regenerate:true` write a new `DSPLAYER.UID` and post again. Never print either value.
7. Chase events: see SPECTATOR_PROTOCOL.md 5 (a blow-away followed by the attacker's dash).

### D.6 Rank-change notifications (rank-notify)
Server (`ranknotify.py`, tables `rank_state` / `rank_events` / `rank_settings`): after every re-rating (`ranking()`; a new match, an identity change, a deletion) each publisher's rank (its player's rank, `null` = unranked) is compared with the stored snapshot; a change to a ranked place becomes an event `(old, new)`.
Events are per install (publisher id), not per merged player: a phone and a PC of one player each get their own copy and acknowledge it independently. The first run after a deploy and an install seen for the first time only baseline (no flood). Dropping back to unranked (erase, merge) is not an event.
Rules: **up** = smaller rank number, or unranked -> ranked (`kind:"ranked"`); **down** = larger number. `top3` = an up that lands on 1..3. Normal mode: every up notifies, a down only when the old rank was <= 20; `notify_all`: every change; `notify_off`: nothing (off wins). Several unacknowledged events collapse into one net change (first old -> last new; out and back = nothing).
Endpoints (publisher headers as in C; 401 bad token, 429 `rank_per_pub_hour` = 240):
* `GET /api/my/rank` -> `{ok, rank, ranked, previous_rank, total_ranked, top3 (currently on the podium), rated, min_rated, settings:{notify_all, notify_off}, seq (id of the newest unacknowledged event, 0 = none), events:[{id,at,old,new}], summary:null | {kind:"up"|"down"|"ranked", old, new, top3, notify}, notify}`.
* `POST /api/my/rank/ack {"upto":<seq>}` -> `{ok, pending}`. Clients acknowledge what they showed AND what the setting filtered out.
* `POST /api/my/rank/settings {"notify_all":bool,"notify_off":bool}` (either field) -> `{ok, settings}`. Game: Settings > Network > Spectator Site > "Rank notifications: Normal / All changes / Off" (`spectate_rank`); the install's choice is pushed whenever it differs from the server's copy.
* UDP ACK (0x82) gets a trailing `u8 rflags` after `echo_seq` (payload >= 24 bytes): bit0 = events are waiting, so a running game polls at once. (A finished match is rated after the last ACK, so the game also polls when it is back in the menus.)
Erase profile deletes the rank rows of the install. Tests: `psprecomp/tools/test_spectate_ranknotify.py`.
Clients: the game (`rank_fx.cpp`, in-game effects at the title / start menu only), Android `RankJob` (JobScheduler, ~20 min), desktop helper `psprecomp_runtime --rank-poll` (systemd user timer / XDG autostart / Windows Task Scheduler), see games/dissidia/docs/spectator.md "Rank notifications".

## Match details after the friend card (15 Dec 2026)

MATCH_HEADER may carry, after the friend card, `u8 count` then `count` entries `{u8 type, u16 len, len bytes}` (a reader skips types it does not know; an
older server stops before them). Sent by `spectate.cpp put_details`, parsed by `schema.parse_details`, kept in the stored INFO and served in the web header.

* **type 1, rules:** `u8 judgement` (0 none, 1 Cosmos, 2 Chaos, 3 double, 4 random; game byte `0x09AFDE52`), 4 bytes rule header (`0x09AFDE50`),
  `u8 n`, `s16[n]` rule scalers (`0x09AFDE6E`, the 21 values of referee.md "Global rule scalers"). Web header: `details: {judgement, judgement_name, rule_header, scalers}`.
* **type 2, one fighter's build:** `u8 fid, u8 level, u8 set, u16 equipment[4]` (weapon, arm, head, body; 0xFFFF empty), `u8 n, u16 accessory[n]`,
  `u8 assist char, u8 assist costume, u16 summonstone` (0xFFFF none), `u16 ATK, u16 DEF, u32 HP max, u16 base BRV`, then (newer clients) `u8 job` (0..15 Freelancer .. Sage, 0xFF none), `u8 n`, `u8 advanced job[n]` (the team's, up to 3). Web header: `fighters[fid].build`.
  Read from the fighter's character record (`actor+0x30C`, the 0x778 save-layout record; set = `+0x10 + 0xC6*record[0x773]`) and the actor's stats
  (`+0x109C` ATK, `+0x10A0` DEF, `+0x10B0` HP, `+0x10AC` BRV). `PSPRECOMP_SPECTATE_DETAILS_OLD=1` leaves the trailer out.

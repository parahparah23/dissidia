# Dissidia spectator server

One self-contained Python (>= 3.9, stdlib only) asyncio process, separate from the unauthenticated UDP `adhoc_relay`.
Stack: the report service (`tools/report_service`) is stdlib Python behind Apache and the relay is a systemd user service; this follows
both. The relay has no Dockerfile, so none is shipped (a `python:3-slim` image with the four .py files would do).

Implements `docs/SPECTATOR_PROTOCOL.md` v1 (branch spectator-client) for ingest, and the shapes the web app (`spectator/web`, branch
spectator-web) expects. All publisher-protocol code is in `schema.py`; web-app shapes in `webcompat.py`.

```
game --UDP 27610--> ingest (HMAC tag, TOFU publisher binding, rate limits, replay guard, active-publisher election + ACK, dedupe by tick)
   -> per-match delay buffer (delay_ms, 750) -> KEY/DELTA/EVENT stream records
   -> viewers (WebSocket)   and   SQLite (finished matches)  -> history REST + replay
```
## Ingest (protocol sections 1-3, 9)
* Protocol v2 (`PROTOCOL_V2.md`, the document for the client): publishers register over HTTPS (`POST /api/register` -> publisher_id, token,
  recovery code); UDP carries only publisher_id + HMAC tag, never the token. No trust-on-first-use and no rebinding by timeout: an unknown id gets
  ERROR 6 "register first"; an id is re-keyed only by `POST /api/recover` (recovery code) or the admin CLI `rekey`. HELLO must be >= 64 bytes.
* Per publisher 40 datagrams/s and 8 KB/s (config), per source IP bucket, registration 10/h and recovery 20/h per IP (5 wrong recoveries per id per hour lock that id out), replay window of 64 sequence numbers (reset by a valid HELLO).
* Matches: by `match_id`; fallback merge by `room_hash` + `roster_hash` + ordinal within 90 s. Headers of later publishers must agree
  (roster hash, stage, fighters) or are refused.
* Election (2.1): one active publisher per match, lowest `rank` among those heard in the last `active_silence_s` (3 s), sticky while it
  sends ticks; a silent active is replaced on the next ranked heartbeat; the new active gets `want_key`. ACKs (<= 2/s per publisher) carry
  active / have_header / result_ok / last_tick / acked_event_seq / K_max / decimate (decimate 2 above `decimate_above_live` live matches).
  Ticks from any publisher are accepted and de-duplicated by tick number inside the delay window; events by (tick, type, a, b).
  The first RESULT wins, later ones are compared (mismatch counted + logged).
* A match ends when RESULT arrives (flushed after the delay), all publishers sent BYE/ended, or nothing arrives for `idle_timeout_s`
  (stored with `incomplete: true`). BYE reason 3 (opt-out): nobody else contributed -> not stored; otherwise stored without that publisher's own name claims. Matches under `min_store_frames` ticks (default 300 = 10 s) are dropped unless a viewer watched them and they finished; the log says why (`not stored: too short (ticks=.., min_store_frames=.., finished=.., watched=..)`).
  `GET /api/live/<key>`: `{state:"live"}` | 200 `{state:"finished", stored:true, id, match}` | 410 `{state:"ended", stored:false}` (ended, not saved) | 404 unknown: the web app uses it after a refresh of a live URL. A RESULT more than 60 ticks behind the ticks already received is ignored (`result_early_ignored`); a MATCH_HEADER of a finished match opens no phantom (`header_after_result`); a newer `header_rev` replaces the fighter/player lists; events from different publishers within 4 ticks are deduped.
* Spec ambiguities resolved in `schema.py` header (mtime +8 rule when bit3 clear, absent fighters carried forward): confirm with the client side.

## Stream records (native, binary)
One WS binary message = one stored record (see `schema.py`): INFO json, KEY (full state, every 60 ticks), DELTA (changed-field masks),
EVENT, END json. Live catch-up = INFO + last KEY + deltas/events since. Replay sends the stored records unchanged, so replay == live
byte for byte (tested for all modes, also `replay.bin`). Storage: SQLite, one zlib blob per match (about 30-40 KB/min for 4 fighters).

## API
All paths below are under `base_path` (`/watch` in production; `/healthz` also works unprefixed for monitors).
Native and web-app endpoints are the same endpoints (the web app's shapes were adopted; nothing differs for a "good reason" except
the extra binary stream below).
| | |
|---|---|
| `GET /healthz`, `/metrics` | liveness; counters (json) |
| `GET /api/live` | `{matches:[header+live:true,viewers,duration,link]}` |
| `WS /ws/lobby` | `{type:'lobby',matches}` every second (web app) |
| `WS /ws/live/:id` | web app stream: `{type:'info',match}`, catch-up + live spec-section-9 tick json `{m,t,f:[{i,x,y,z,yaw,s,mo,mt,hp,brv,ex,as,fl,tg}],e:[{q,t,k,a,b,v}]}` (x/y/z = raw/32, yaw radians, mt = mtime/4, events ride on the next tick message), `{type:'viewers',n}`, `{type:'end',result}`, close |
| `GET /api/matches?mode=duel\|tag2\|tag3\|ffa\|group\|party\|pve\|assist\|other\|N&char=ID&player=substr&stage=N&result=time&sort=long&from=YYYY-MM-DD&to=..&limit=&offset=` | `{total,matches:[header]}`, header = web shape (`id,mode,stage_id,rules[8],team_count,start_unix,players,fighters[{fid,team,owner,char_id,costume,role,hp_max,brv_base,party_pos,char_name,name}],result{winner_team,end_kind,end_tick,fighters[...]},duration,live`) plus `frames,winner,reason,events,size,keys` |
| `GET /api/matches/ID` | header + `keys` (keyframe ticks) |
| `GET /api/matches/ID/replay` | web replay file `{format:'dissidia-spectator-replay',version:1,match,frames:[tick json]}` |
| `GET /api/matches/ID/replay.bin` | stored binary records, each prefixed u32 LE length |
| `GET /api/players?q=`, `/api/players/NAME` | `{players:[{name,matches,wins,last,chars}]}`, detail + `losses`, `recent` |
| `WS /ws/live?match=ID` (binary) | native compact stream: list json, `{"op":"sub"|"unsub"|"list"|"watch"}`, records |
| `WS /ws/replay/ID[?speed=2&seek=TICK]` (binary) | native replay at 1x/2x/seek: `{"op":"speed","x":2}`, `pause`, `play`, `{"op":"seek","frame":TICK}` (answered by text `{"t":"seek"}` + keyframe/deltas) |
| `POST /api/register`, `POST /api/recover`, `POST /api/weblogin`, `DELETE /api/my/matches`, `POST /api/my/matches/delete` | accounts: see `PROTOCOL_V2.md` (HTTPS only, never CORS-enabled) |
| `POST /api/session`, `GET /api/me`, `DELETE /api/me/matches/ID`, `POST /api/me/delete-all`, `POST /api/me/rotate`, `POST /api/session/logout` | web "My matches": session cookie `dsid` (HttpOnly, SameSite=Strict, Path=/watch, Secure, 24 h, server-side store); POST/DELETE also need our own `Origin`; sign-in by one-time code (from the game) or recovery code |
| `POST /admin/revoke?pub=<16hex>` / `unrevoke` | `Authorization: Bearer <admin_key>`; or CLI `spectate_server.py revoke <pub>`; revoked publishers get ERROR 4 |
| anything else | static web app from `static_dir` (SPA fallback) |
Web app build: `cd spectator/web && npm ci && npm run build`, then copy `dist/` into `static_dir` (the app uses relative URLs, same origin).
The web app's own mock server and this server speak the same shapes; `SPECTATOR_SERVER=http://host:8800 npm run dev` points the dev server at it.

## Privacy and deletion
Deleting 'my matches' (game, web or recovery code): a match nobody else shared is deleted; in a match other players shared, my slot's name becomes
"Player N" (also inside the stored replay) and my publisher link is dropped. Publisher ids, tokens and recovery codes never appear in any
API, stream, replay or log (tested by grepping every public output). Tokens are stored as needed for the HMAC check, recovery codes only as a hash; the DB and its directory are mode 600.
Admin: `spectate_server.py rekey <id>` (new token + code), `who <match id>` (publisher ids of a match, for abuse handling), `revoke/unrevoke <id>`.

Names are only what the client sent (HELLO display_name / header player names; `CPU` for CPU). No IP is stored (rate-limit buckets are memory
only). Only the publisher id + token (needed for the tag check) are kept; matches link to publisher ids for "delete my matches".
Retention: `keep_days` (90), `max_matches`, `max_db_mb` (oldest first, hourly or `purge`). In-progress matches are lost on a hard crash. On SIGTERM (restart/redeploy) live matches are *suspended* (table `suspended`) and reloaded as live matches at the next start: a publisher that keeps sending resumes the SAME match (no idle data for `idle_timeout_s` -> finished as usual). If a match was already stored as unfinished (no RESULT) and a match with the same key starts within `resume_window_s` (600) with ticks that continue, the new segment is appended to the stored match instead of creating another.

## Site analytics and caching (15 Dec 2026)

- `POST /api/beacon`: anonymous page counts and load timings from the viewer (`spectator/web/src/analytics.js`) and the homepage. Stored in
  `analytics.db` next to the database (`analytics.py`): page kind (never a name or match id: anything unknown is `other`), referring host,
  screen class, touch or not, disc state, timings (first byte, page shown, saved disc ready, first 3D figure). A visitor is
  sha256(day salt + address + browser)[:16]; the salt is random per UTC day and the previous day's is deleted, so hashes can not be linked
  across days. No address and no cookie are stored. DNT / Sec-GPC requests are dropped; 0.5 beacons/s per address (burst 30); rows older
  than 400 days are deleted. `"analytics": false` in the config turns it off.
- `GET /api/analytics?days=N` (Bearer admin key): the summary the viewer's `#/stats` page shows. CLI: `python3 analytics.py <analytics.db> [days]`.
- Static files: `assets/<name>-<hash>.*` are `max-age=31536000, immutable`; everything else carries ETag + Last-Modified and answers
  304 to If-None-Match / If-Modified-Since (index.html stays `no-cache`, so a deploy is seen at once).

## Ops
JSON config (`spectate_server.example.json`; `--config` or `$SPECTATE_CONFIG`), stderr logs (journald) with a stats line per minute,
`/healthz`. CLI: `serve | tokens | revoke P | unrevoke P | purge | stats | merge ID ID ...` (`merge` joins stored matches of one key into the first id in tick order, keeps the final RESULT, deletes the others; run it with the server stopped or idle). The web app is read from `static_dir` on every request, so a web-only update needs no restart (`NO_RESTART=1 deploy/install.sh user`); `install.sh user` otherwise restarts the server and asks first when `/api/live` shows live matches.

### Deploy (NOT done; needs the user's go-ahead)
Site: `https://dissidia.schindlershadow.com/watch` (config `base_path: "/watch"`, web app built with `SPECTATOR_BASE=/watch/`, API/WS
URLs relative to the base; `/` is the static homepage, deploy/homepage). Use `deploy/install.sh` (idempotent):
```
psprecomp/tools/spectate_server/deploy/install.sh user          # no sudo: build web app, install ~/.local/lib/dissidia_spectate,
                                                                 # data ~/.local/share/dissidia_spectate, user unit dissidia-spectate, health check
sudo psprecomp/tools/spectate_server/deploy/install.sh root     # each step printed + confirmed: Apache vhost, a2enmod/a2ensite, homepage,
                                                                 # configtest + reload, certbot --apache --cert-name schindlershadow.duckdns.org --expand
                                                                 # (all current SANs kept) + dissidia.schindlershadow.com, configtest + reload
deploy/uninstall.sh user [--purge-data]    sudo deploy/uninstall.sh root
```
By hand: DNS CNAME `dissidia -> schindlershadow.duckdns.org`; router forward UDP 27610 -> this host. See the script header for env overrides
(INSTALL_PREFIX for a scratch test, SKIP_SYSTEMD=1, HTTP_PORT, UDP_PORT). The vhost is `deploy/dissidia.conf.in` (same proxy + websocket
rewrite pattern as the jellyfin vhost; `ProxyPass /watch http://127.0.0.1:8800/watch`). Update later: rerun `install.sh user`.

## Link quality, budget, viewer adaptation
* Per publisher: loss (sequence gaps), jitter (heartbeat spacing + tick arrival), late/out-of-order ticks, bandwidth, client-reported RTT -> score 0..100.
  Active publisher = best link with hysteresis (15 points for 3 s; a silent active is replaced at once). `/api/live` entries carry
  `link:{quality,rtt_ms,loss_pct,jitter_ms,late_pct,kbps,decimate,event_only,publishers,active,takeovers,quality_switches}`.
* The ACK tells each publisher its budget (decimate 1/2/3/15 = 30/15/10/2 Hz, `budget_bps`): see `PROTOCOL_V2.md` section B.
* Viewers are never kicked for being slow: when the socket write buffer passes `viewer_degrade_bytes` the native stream drops to keyframes + events
  (deltas resume after the next keyframe), the web JSON stream drops to 10 Hz, then keyframes only; recovery is stepwise. Only a viewer
  that backs up past `viewer_kick_bytes` (4 MB) is disconnected. The server pings viewers every 25 s.

## Tools / tests (in `psprecomp/tools/`)
* `spectate_fake_pub.py` synthetic publisher, modes 1-9, full client behaviour (HELLO, header, heartbeats, active/ACK, events, RESULT, BYE), `--dup/--drop/--kill-first`.
* `test_spectate.py` (`python3 -I psprecomp/tools/test_spectate.py`, ~2.5 min, 14 tests; includes lossy+slow vs good publisher, slow viewer, base path, registration, recovery, rotate, delete-anonymise vs delete-all, id leak grep, web sessions); Playwright for the web UI: `cd spectator/web && npx vite build --base /watch/ && node tests/me_checks.mjs` (real server, 25 checks): decode vs generated state for all modes, live == replay
  byte-identical, seek, takeover after host drop with 10% loss, idle finalisation, bad tag/TOFU/revoke/opt-out/rate limit, web-app shapes,
  filters, static, retention.
* `spectate_loadtest.py --matches 50 --viewers 500 --seconds 40 [--compat]`.

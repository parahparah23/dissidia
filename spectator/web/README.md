# Dissidia 012 Spectator (web app)

Live lobby, match view, history, replays and player pages for online Dissidia 012 battles, in the game's own design language
(navy/indigo plates, gold serif type, crystal gauges, light rays, angular frames) built from CSS, SVG and shaders only.
It talks to the spectator server over the protocol in [`psprecomp/docs/SPECTATOR_PROTOCOL.md`](../../psprecomp/docs/SPECTATOR_PROTOCOL.md).

```
npm install
npm run mock        # mock server on :8787 (synthetic matches: live WebSocket + REST history), no game needed
npm run dev         # vite dev server, proxies /api and /ws to the mock (SPECTATOR_SERVER=http://host:port for a real one)
npm run build       # dist/ (static files; serve from any web server, base is relative)
npm test            # Playwright (system Chrome) functional checks against the mock
npm run shots       # every screenshot: lobby, live 3D / 2D, history, replay, each event effect, mobile  (SHOTS=dir to choose where)
npm run shots:iso   # real models from your own ISO (ISO=/path/to/disc.iso, read-only; see below)
```

## Why no framework

Plain ES modules + Vite. The app is a handful of pages made of DOM that is rebuilt rarely, while everything that moves (HUD gauges at
60 Hz, effects, the 3D scene) is imperative anyway and would bypass a virtual DOM. First load is the shell, the router and the lobby
(~65 kB of JS before gzip, plus fonts); three.js (~540 kB, 138 kB gzip) and the viewers are a dynamic chunk fetched when a match opens.

## Layout

| path | what |
|---|---|
| `src/protocol.js` | **the only module that knows the wire**: spec JSON -> normalised match / frame / event model, REST + WebSocket client, replay file read / write |
| `src/session.js` | frame buffer, clock, interpolation, jitter buffer (live) / seek and speed (replay), event dispatch, derived events (HP/BRV drops, KO and EX flags) |
| `src/ui/` | pages (lobby, history, detail = replay player, players), the match widget (`matchview.js`), HUD (`hud.js`), shell |
| `src/fx/engine.js` | event effects (see below), levels full / calm / off |
| `src/view2d/` | Canvas 2D top-down viewer (always works) |
| `src/view3d/` | three.js viewer, loaded lazily: procedural arena, original procedural per-character stand-ins (`standins.js`, `figures.js`, `standin_data.js`), ISO rigs, follow / free / per-fighter cameras |
| `src/iso/` | the viewer's own ISO: `isofs.js` (ISO9660 + PACKAGE.BIN via `Blob.slice`), `gmo.js` (ported from `studio/`), `rigs.js` (character id + costume -> rig, script/motion -> clip) |
| `mock/` | synthetic match generator (`sim.js`) and mock server (`server.mjs`); speaks the spec's JSON |
| `tests/` | Playwright checks and screenshot scripts |
| `public/models/` | unused since the procedural stand-ins (old CC0 KayKit glbs, kept for reference), see `CREDITS.md` |

## What was built against what

The protocol spec was published while this was being written. The per-tick JSON follows spec section 9 exactly (`m,t,f[{i,x,y,z,yaw,s,mo,mt,hp,brv,ex,as,fl,tg}],e[{q,t,k,a,b,v}]`,
flags per 4.3, metres, `mt` in 60 Hz timeline ticks, ex/assist 0..200, events by name or number). **Not specified there, so guessed and isolated
in `protocol.js` (`API`, `fromWireMatch`, `normResult`)**: the REST history/lobby/player endpoints, the match header JSON the server serves
(the spec's header field names are accepted as is: `stage_id`, `char_id`, `hp_max`, `brv_base`, `owner`, `players[]`), the WebSocket envelope
(`{type:'info'|'end'|'viewers'|'lobby'}` around the tick messages) and the replay file (`{format:'dissidia-spectator-replay', match, frames:[tick messages]}`).
When the server branch defines them, change that one file. The mock server serves exactly the draft so the app is testable now.

## Viewers

* **3D** (three.js): arena disc, crystal shards and light beams are generated (hue per stage id); fighters are original procedural stand-ins until an ISO is loaded.
  Stand-in clips come from flags + script class (`scriptClass` in `protocol.js`) + measured speed; an HP hit event makes the attacker use the spin clip.
  Cameras: **Follow** (auto-frames the fighters, sits on the side of the action), **Free** (orbit), **Fighter** (behind the chosen fighter, keys 1-9).
* **2D** top-down (Canvas): used when WebGL is missing, when the 3D chunk fails, or when chosen (`2D map` button / Settings). Same cameras.
* **Game models**: header button "Game ISO". Chromium: File System Access API picker; Firefox / Safari: `<input type=file>`; both read through `Blob.slice`, the file never leaves the browser.
  Character id + costume -> `obj/p_<code>_<1p|2p|3p|zako>.gmo`; the animation is the stream's `motion` index when present, else the moveset's `motion_map` (script -> motion) from `obj/p_<code>.objx`;
  pose = motion `start + mt/2` frames (looping for idle/run). Models upgrade in place when the ISO is loaded mid-match.
* Test-only ISO path loader: `tests/shots_iso.mjs` hands the ISO path to a hidden file input and calls `window.__spectator.useIsoFile(file)`. Read-only; nothing is extracted to disk or committed.

## Effects (`src/fx/engine.js`)

BRV break (shatter shards + BREAK banner), HP hit (flash, slash, screen-edge flare, damage number, light shake), KO (slow-mo, desaturating vignette, K.O. / FINISH banner),
EX mode aura (3D flame shader + HUD glow), EX burst cinematic (letterbox, rays, title, slow-mo), summon card, assist call, tag-in banner, wall-rush radial lines, chase streaks,
EX core pickup (orb flies to the gauge), result screen (stats table, replay button). Effects are DOM/CSS/SVG plus one particle canvas (pool of 500), at most 28 live elements.
`prefers-reduced-motion` (or Settings > Effects > Calm) turns off particles, shake, slow-mo and spinning rays and keeps fades; "Off" shows HUD and results only.
Wall rush / EX core / stage trap are not emitted by the game client yet (spec 5); the effects exist and also fire from the mock.

## Replay player

Play / pause (Space), step (`.` `,`), speed 0.25-4x, seek bar (drag, arrow keys, Home/End) with clickable event markers (KO, BRV break, EX burst, EX mode, summon, assist, tag in, wall rush, EX core), restart, camera keys (`c`, 1-9, `f` fullscreen),
Save (downloads the replay JSON). **Open replay** in the header loads such a file (or `.json.gz`) with no server at all.

## Not done / next

* Portraits and stage pictures from the ISO (menu GIMs): the loader for models is in; the paths of the menu art still need mapping. Fighters show a crystal monogram instead.
* Aux entities (assist partner, summon actors) are v1.1 in the spec; assists and summons show as effects only.
* ISO file handles are not remembered between visits (Chromium could keep them in IndexedDB like the Studio does).
* Real ISO ids: `mo` (motion index) is trusted as the GMO motion index; verify once against live data (the sink prints it).

## spectator-7 additions
* **Players**: ranked list (global rank, OpenSkill rating `mu - 3 sigma`, unranked after) updated live; lazy 3D podium (`src/ui/podium.js`, three.js chunk) for the top three with the most-played character in its most-used costume (real model with your disc, tinted stand-in otherwise); one still frame with reduced motion.
* **History** gets new finished matches live over `/ws/lobby` (`src/alerts.js` `lobbyEvents`, diffed rows). **No disc banner** under the header (Not now = this session, "Don't show again" = localStorage `dissidia-isobanner-never`).
* **Audio**: Distance volume (Settings, on by default): inverse model, full volume inside 12 m of the camera, floor 0.12; music and UI untouched (`distanceGain` in `src/audio/engine.js`).
* **Music picker** (under the match log, `src/audio/musicpick.js`): Match music / No music / any track of the viewer's disc / the bundled CC0 tracks, kept in the browser. A disc track that cannot be loaded (saved disc data without music) falls back to a bundled track with a note.
* Colours: models are never tinted; name tags / rings / HUD accents use the team colour only with real teams, neutral per-player accents in 1v1 and plain FFA (`fighterColor`). Camera defaults to Follow each session.
* Perf: `node tests/s7_scrollperf.mjs` (4x / 6x CPU throttle, vsync off, p95 frame ms). Firefox is not scriptable by playwright-core here (needs its patched build): not measured.
* Move effects and EX Bursts: `tests/s23_*.mjs` (`ISO=<disc.iso> RP=<replay dir> GL=gpu`; without them they skip); `tests/s23_fxshots.mjs` makes a picture sheet of chosen ticks. How it works: `psprecomp/games/dissidia/docs/spectator.md`.
* Tests: `tests/s7_*.mjs` (banner, podium, colors, audio distance, chase on stored replays, live History / Players against the real server).

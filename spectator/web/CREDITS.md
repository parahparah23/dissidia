# Credits and licences of everything bundled in the web app

No game asset of any kind is in this repository. Character models, animations and textures are only ever read from the viewer's own
Dissidia 012 ISO, inside the viewer's browser (`src/iso/`), and are never uploaded, stored or committed.

## Stand-in figures (used when the viewer has not loaded an ISO)

Since 4 Dec 2026 the stand-ins are ORIGINAL procedural low-poly figures generated in code (`src/view3d/figures.js` + the per-character data table `standin_data.js`): colour schemes, proportions and weapon types only, no game art, no ripped or fan-made models, no third-party assets. The KayKit files below are no longer loaded (kept in `public/models/` for reference only):

| Asset | Author | Licence | Source |
|---|---|---|---|
| `public/models/{Knight,Mage,Barbarian,Rogue}.glb` | Kay Lousberg (KayKit) | **CC0 1.0** (public domain dedication; credit appreciated, not required) | KayKit "Adventurers Character Pack 1.0", https://github.com/KayKit-Game-Assets/KayKit-Character-Pack-Adventures-1.0 (its `LICENSE.txt` is copied to `public/models/KAYKIT_LICENSE.txt`) |

The glb files are the pack's characters with unused clips, scale/translation tracks and morph targets stripped to shrink them
(~0.5 MB each instead of 3.6 MB). Licence verified by reading the pack's `LICENSE.txt` (CC0, "free to use in personal, educational and
commercial projects") on 3 Dec 2026. No Mixamo asset, no Sketchfab asset, no CC-BY asset is used.

## Fonts (SIL Open Font License 1.1, installed from npm through `@fontsource`)

* Cinzel (headings, HUD letters) - The Cinzel Project Authors, https://github.com/NDISCOVER/Cinzel
* EB Garamond (body text and all digits, through a `unicode-range` face named "Digits") - Octavio Pardo, Georg Duffner, https://github.com/octaviopardo/EBGaramond12

## Code

* three.js (MIT) - rendering, `GLTFLoader`, `OrbitControls`, `SkeletonUtils`.
* Vite (MIT), ws (MIT), playwright-core (Apache-2.0): build and test tooling only.
* `src/iso/gmo.js`, `src/iso/isofs.js`: ported from this repository's own `studio/` (GMO/GIM parsing, ISO + PACKAGE.BIN reader).

## Audio (src/audio/)

No game audio is in this repository or in any build. With the viewer's own ISO the game's sound effects, voice lines and music are decoded in the viewer's browser and held in memory only.

Without an ISO the viewer plays bundled **CC0** music and sound effects (`public/audio/`, ~4.2 MB of Ogg Opus, fetched only once sound is on): 5 battle tracks by Juhani Junkala (SubspaceAudio) and HydroGene, and effects from Kenney, CoMiGo, Kronbits, lentikula and artisticdude. Every file, author, source URL and licence is listed in `public/audio/CREDITS.txt` (linked from the page footer; licences verified on each source page on 3 Dec 2026). `tools/build_audio.sh` re-creates the encoded files from the original downloads. If a sample cannot load or decode (old Safari without Ogg Opus), the original WebAudio synthesis in `src/audio/synth.js` plays instead; UI ticks are always synthesised.

| Part | Author | Licence | Notes |
|---|---|---|---|
| `src/audio/vendor/carta5/` (ATRAC3plus decoder, the game's music) | aynik, https://github.com/aynik/carta5 (npm `carta5` 0.6.0) | **ISC** (its `LICENSE` is kept next to the code) | pure JavaScript, no wasm; loaded lazily in a Web Worker the first time music is needed. ffmpeg.wasm was not used: the npm `@ffmpeg/core` build is GPL-2.0-or-later. The encoder half is only used by the mock-disc test. |
| `src/audio/vendor/carta3/` (ATRAC3 decoder, the game's streamed banter / voice lines) | aynik, https://github.com/aynik/carta3 (npm `carta3` 0.6.0) | **ISC** (its `LICENSE` is kept next to the code) | pure JavaScript, no wasm; decode path only is used (`decodeWavePcm`); loaded lazily the first time a banter line is played. Read for network / dynamic-import / node-builtin use before vendoring: none |
| `src/audio/vendor/sndbank.js`, `sharedsnd.js` (SSCF / PS-ADPCM sound banks, cue -> bank table) | this project (`studio/`) | the project's own licence | made ES modules; table of the 233 banks of the disc, no audio |
| `src/audio/synth.js` (hit, break, KO, EX, summon, menu ticks, ambient loop) | this project | the project's own licence | generated with WebAudio oscillators / noise, no samples; nothing is copied from any recording |

## Character portraits, icons and series logos

Not bundled: loaded at run time from https://github.com/Niosa/D012FFRT (pinned commit), the "Dissidia 012 Final Fantasy HD Enhanced Project" by Niosai and contributors, CC BY-SA 4.0, shown unchanged. Its licence requires the full attribution chain (AUTHORS + NOTICE, including ajb3art, eldi13, Kenney, DDO1_Models, Rozalin) to stay visible: it is in the page footer and in `public/audio/CREDITS.txt`, and must not be removed while the art is used.

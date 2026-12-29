# Dissidia 012 Recompiled

Dissidia 012 Duodecim (PSP), recompiled into a native game for PC, Steam Deck and Android. No emulator. https://dissidia.schindlershadow.com

You need **your own copy of the game** (`.iso` or `.cso`). No game data is included here or in the downloads: the installer
builds the game on your device from your copy.

<img alt="Cloud and Sephiroth" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/01-cloud-sephiroth.jpg" />

| <img alt="Lightning against Jecht" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/02-lightning-jecht.jpg" /> | <img alt="Warrior of Light against Garland" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/03-warrior-garland.jpg" /> |
|---|---|
| Lightning against Jecht | Warrior of Light against Garland |

The pictures show Ultra quality with the HD textures and the optional Dissidia NT fighters, which are built from your own copy of Dissidia NT.

## Install

Download **one** file for your device (newest release):

| Device | Download |
|---|---|
| **Windows** PC | [DissidiaRecomp-Setup-windows-x86_64.exe](https://github.com/schindlershadow/dissidia/releases/download/v0.1.39/DissidiaRecomp-Setup-windows-x86_64.exe) |
| **Linux** PC / **Steam Deck** | [DissidiaRecomp-Setup-linux-x86_64](https://github.com/schindlershadow/dissidia/releases/download/v0.1.39/DissidiaRecomp-Setup-linux-x86_64) |
| **Android** phone / handheld | [DissidiaRecomp-Setup-android.apk](https://github.com/schindlershadow/dissidia/releases/download/v0.1.39/DissidiaRecomp-Setup-android.apk) |
| **Meta Quest 3 / 3S** (VR, experimental) | the Android app above, from the release after v0.1.39 on |
| **Mac**, Apple silicon or Intel (alpha, never tried on a real Mac) | on the [Releases page](https://github.com/schindlershadow/dissidia/releases), from the release after v0.1.39 on |

1. **Run the setup.**
   - **Windows:** double-click the `.exe`. If SmartScreen warns you, click **More info > Run anyway**.
   - **Linux / Steam Deck** (Desktop Mode): right-click the file > Properties > Permissions > tick **Is executable**, then double-click it.
   - **Mac:** run `xcode-select --install` once in Terminal, unpack the file, run `xattr -dr com.apple.quarantine <the unpacked folder>`, then
     start `DissidiaRecomp` in that folder.
   - **Android:** open the `.apk` and allow your browser or file manager to install apps.
2. **Pick your game file** when asked.
3. **Choose extras** (all optional): HD textures, Japanese voices (needs an undub disc image), save import, **Add to Steam** (PC).
4. **Wait for the build.** The setup translates and compiles your copy of the game: a few minutes to half an hour. Keep the device
   plugged in and awake.
5. **Play** from the shortcut the setup made (Start Menu, app menu, Steam or your Android home screen).

On a PC the game's shortcut checks for updates each time you start it; on Android the setup app shows a notification when an update is out. The setup app can also uninstall the game.

**Game files that work:** the European PSN release (`ULES01505`, the one the project is built against) and the US UMD (`ULUS10566`).
`.iso` and `.cso` are read directly; convert other formats (ZSO, DAX, `.bin`, PSN `.PBP`) to `.iso` first, for example with
`maxcso --decompress`.

**Problems?** Attach the setup's `setup.log` (in the install folder) to a [bug report](https://github.com/schindlershadow/dissidia/issues).
Change notes for every version are on the [Releases page](https://github.com/schindlershadow/dissidia/releases).

## Features

**Graphics and performance**
- Graphics presets from Battery Saver to Ultra; Automatic picks one for your hardware and adjusts it after your fights, and a built-in benchmark
  shows the frame rate and recommends one ([presets](psprecomp/docs/GRAPHICS.md#quality-presets))
- High frame rates: any multiple of 30 up to 240, or Unlocked (the default, with VRR on screens that support it, else VSync), with game logic, menus and EX Burst timing kept correct ([frame rate](psprecomp/games/dissidia/docs/frame-rate.md))
- Any resolution and screen shape: render scale, widescreen, ultrawide (HUD spread to the edges) and tall / folding-phone screens. The fight HUD stays
  sharp at a low render scale (HUD Resolution)
- HD textures: the Dissidia Recomp HD pack from the setup, plus your own packs; install several and switch in Settings
  ([texture packs](psprecomp/games/dissidia/docs/texture-packs.md))
- Frame generation in battles (Vulkan, Linux, Windows and Android; off by default): [MAKO FG](https://huggingface.co/eugeniosegala/MAKO-FG), downloaded on your
  click, or LSFG with your own Lossless Scaling ([frame generation](psprecomp/games/dissidia/docs/frame-rate.md#frame-generation))
- Dynamic resolution keeps heavy fights smooth (Vulkan)
- Living stages: grass, trees, water, crystals, wind and hit marks, each with its own setting
- Vulkan or OpenGL; ray-traced shadows and reflections (Vulkan; on by default on GPUs with ray tracing, at a level that fits the GPU), ambient occlusion, raised stage surfaces, HDR output and anti-aliasing

<img alt="Left: original look. Right: Ultra with HD textures and NT fighters" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/05-before-after.jpg" />

Left: the original look. Right: Ultra with HD textures and NT fighters.

<img alt="A 2 vs 2 on an ultrawide screen" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/10-ultrawide.jpg" />

**Game modes**
- **Tag Team Battle**: 2 vs 2, 3 vs 3 and Free-for-all, offline and online, with tag-ins and up to six fighters on the stage

https://github.com/user-attachments/assets/7d6b4027-0d1e-4408-b9d3-4469f7246c71

Full video: [Dissidia 012 2v2 Tag Team](https://youtu.be/7bOgYl0NlL4?t=50)

- Tag Team HUD in the style of Dissidia NT: HP bars over the fighters, target lines and a mini map. Cards show who summons on whom and who
  knocked out whom
- Lock-on for team fights: tap L2 / R2 for the enemy on the left / right, both for the nearest, hold one for the EX or summon core. Hold L for
  a list of all enemies, with those targeting you first ([tag team](psprecomp/games/dissidia/docs/tag-team.md))

| <img alt="Tag Team 3 vs 3" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/06-tag-team-3v3.jpg" /> | <img alt="Who summons on whom" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/07-summon-card.jpg" /> |
|---|---|
| Tag Team 3 vs 3 | Who summons on whom |

| <img alt="A knock-out in Free-for-all" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/08-ko-band.jpg" /> | <img alt="The lock-on list" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/09-lock-on-list.jpg" /> |
|---|---|
| A knock-out in Free-for-all | The lock-on list |

| <img alt="The Battle Lobby" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/12-battle-lobby.jpg" /> | <img alt="Training with frame data and inputs" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/11-training.jpg" /> |
|---|---|
| The Battle Lobby | Training with frame data and inputs |

- **Watch**: live and stored matches from the spectator site, played inside the game ([watch mode](psprecomp/games/dissidia/docs/watch-mode.md))
- **Training**: CPU behaviour options (stand, guard, dodge, recovery), frame data, hitboxes, cancel windows, input history and position
  reset ([training](psprecomp/games/dissidia/docs/training.md))
- In Tag Team modes: Opponent Info for every fighter, and job bonuses for every fighter
- The Bartz D1 moves as an optional mod (needs a Dissidia Final Fantasy disc image)

**Play anywhere**
- **VR (experimental)**: Meta Quest 3 / 3S as its own app, or a PC headset through OpenXR, with three views ([VR](psprecomp/docs/VR.md))
- Controllers work out of the box, with remapping, vibration and Steam Input; keyboard and optional mouse camera; touch controls with
  icons on Android; back buttons can be mapped ([controllers](psprecomp/games/dissidia/docs/controllers.md), [Steam Deck](psprecomp/games/dissidia/docs/steamdeck.md))
- Cloud save sync between devices through a folder, WebDAV or Google Drive ([cloud sync](psprecomp/games/dissidia/docs/cloud-sync.md))
- Saves from any region (US, EU or JP) work with any disc ([savedata](psprecomp/games/dissidia/docs/savedata.md))
- 5.1 surround sound: battle sounds come from where they happen ([audio](psprecomp/games/dissidia/docs/audio.md))
- Japanese voices, in the movies too, from an undub disc ([audio](psprecomp/games/dissidia/docs/audio.md))
- [RetroAchievements](psprecomp/games/dissidia/docs/retroachievements.md) in casual mode, with your own account
- Discord Rich Presence ([discord](psprecomp/games/dissidia/docs/discord.md))
- Android: install and compare GPU drivers in Settings > Drivers ([android](psprecomp/docs/android.md))
- An in-game settings menu, from the title screen, the start menu or the battle pause menu
  ([settings](psprecomp/games/dissidia/docs/settings-menu.md))
- For pictures and videos: **Settings > Debug > Free Camera** and **Hide HUD**

<img alt="The settings menu" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/13-settings.jpg" />

**Mods**
- New characters and new moves with the Move Studio and the Blender add-on (below)
- Dissidia NT fighters as an optional extra on PC, built from your own Dissidia NT install, with NT's intro and victory scenes ([NT models](psprecomp/games/dissidia/docs/nt-models.md))

  <img alt="Yuna's intro from Dissidia NT, with Valefor" src="https://raw.githubusercontent.com/schindlershadow/dissidia/readme-pictures/04-yuna-nt-intro.jpg" />

- Share Mods sends mods from one of your devices to another over your network
- Community `.xdelta` ISO patches install as mods you can switch on and off ([xdelta mods](psprecomp/games/dissidia/docs/xdelta-mods.md))

## Controls

| Keyboard | PSP |
|---|---|
| Arrow keys | D-pad |
| **X** / **Z** / **A** / **S** | Cross / Circle / Square / Triangle |
| **Q** / **W** | L / R |
| **Space** / **Tab** | Start / Select |
| **Esc** or **F1** | Settings (on a pad: **Guide**, or **L3 + R3**) |

Everything can be remapped in Settings > Controls.

## Online play

Communications mode works over the internet instead of the PSP's ad-hoc WiFi. Open Communications mode and everyone in the same room
shows up in the lobby: the game connects through a party server, so no port forwarding is needed. The default room is public; to play
with friends only, set the same room name under **Settings > Network**. LAN play is on the same page.

- Online modes: 1-on-1, Group Battle (with watchers), Tag Team 2 vs 2 and 3 vs 3, and Free-for-all.
- Everyone needs the same game version. Supported mods (such as the Bartz D1 moves) are sent to players who don't have them.
- Each player keeps their own frame rate in a fight. Online menus run at 30.
- **Network Delay** (default Auto) trades input delay for smoothness on slow connections.
- **Rollback netcode** (Settings > Network) is on by default for 1-on-1 fights and Group Battle. Tag Team and Free-for-all use lock-step
  unless you pick **All modes** (it can still desync there). In those modes every player needs the same setting.
- Live matches, history and replays can be watched on the [spectator site](https://dissidia.schindlershadow.com/watch)
  <img width="988" height="1024" alt="image" src="https://github.com/user-attachments/assets/153f62e4-4beb-4eb3-b6ab-52365d12e031" />

- Global Ranking system
  <img width="1280" height="900" alt="image" src="https://github.com/user-attachments/assets/3fcae312-3ed9-4069-9f46-b03d798bf82f" />


Details: [multiplayer.md](psprecomp/games/dissidia/docs/multiplayer.md).

## Making characters

A character is one folder in `mods/`: menu pictures, moves and models as files you can read and edit. Added characters run only in
this native build, not on a PSP or in PPSSPP. Up to 29 added characters load at once.

1. **Create** them in the Move Studio: open `studio/index.html`, set the mods folder and your game ISO, and pick **+ New character…**.
   Choose a name, a series and the retail character to build on (its skeleton, animations, voice and moves are the start).
2. **Make moves**: copy moves from any character, place events on the timeline, tune damage and knock-back, edit effects, **Save**.
   The **Character** tab sets the name, slot and menu pictures.
3. **Model and animate** in Blender with the add-on: import the character's folder, model or retarget, then **Save moves to folder**.
4. **Play**: every folder in `mods/` is built in when the game starts, and the character appears on the Quick Battle grid. Delete
   the folder (or set `"enabled": false` in its `mod.json`) to remove them.
5. **Share** by zipping the folder. It holds data only, no scripts; anything borrowed from the retail game is read from the other
   player's own disc.

To change one of the game's own characters, pick them in the Studio, edit, and press **Save as mod**.

More: [mods/README.md](mods/README.md) (folder layout, command-line tools), [studio/README.md](studio/README.md),
[blender/README.md](blender/README.md), and the [technical docs](psprecomp/games/dissidia/docs/README.md) (roster, file formats,
events, audio, how the build works).

## Building from source

Most people should use the installer. To build from a checkout instead (Linux or macOS, about 8 GB of disk), put your game at
`~/dissidia/game.iso`, then:

```bash
git clone https://github.com/schindlershadow/dissidia ~/dissidia/repo
~/dissidia/repo/psprecomp/games/dissidia/tools/install.sh ~/dissidia/game.iso
```

This installs the build tools (`apt` or Homebrew, plus Rust), extracts and decrypts the game and compiles it; if it stops part-way, run
it again. Play with `~/dissidia/work/play.sh`; update with the same command plus `--update`.

More: [native-build.md](psprecomp/games/dissidia/docs/native-build.md) (every step and runtime option),
[installer.md](psprecomp/docs/installer.md) (the installer and release pipeline), [android.md](psprecomp/docs/android.md),
[testing.md](psprecomp/games/dissidia/docs/testing.md) (the test harnesses).

## About

This started as a fork of [PSPRecomp](https://github.com/wizardengineer/psprecomp), a static recompiler and runtime for PSP games, and
has grown into its own project; everything Dissidia-specific lives in `psprecomp/games/dissidia/`. It was developed with heavy use of
an AI assistant (Claude, by Anthropic), which did most of the reverse engineering and wrote most of the code, under my direction and
testing. Findings in the docs carry a confidence (confirmed / inferred / medium / low); inferred ones are educated guesses from
disassembly.

Not in this repository: game data (bring your own disc), texture packs (downloaded by the setup from their authors' releases),
third-party mod ports and game artwork.

## Credits

The same list is in the game under Settings > System > Credits, and each setting whose feature builds on someone else's work names them in its help.

- [PSPRecomp](https://github.com/wizardengineer/psprecomp): the recompiler and runtime this project grew from (GPL-2.0).
- [PPSSPP](https://github.com/hrydgard/ppsspp): VFPU maths (`psprecomp/runtime/src/vfpu_ppsspp`, GPL-2.0+), and the emulator used for every comparison and trace.
- [DissDlcToolkit](https://github.com/adriangl/DissDlcToolkit) (adriangl): the object-table format and the DLC route.
- [dissidia-012-sora](https://github.com/MatNyaga/dissidia-012-sora) (MatNyaga): notes on effect-package ids and CPU AI.
- [VCKing101/Dissidia012-pc](https://github.com/VCKing101/Dissidia012-pc) (VCKing101, MIT): the button prompt drawing (their code,
  `games/dissidia/runtime/button_prompts.cpp`); the design of the online pad link and the direct connections, which rollback runs on;
  L / R on the triggers, the player 1 controller choice and one key per two-button move; analogue walking and the world map camera's follow
  dead zone; the summons, PP and KP cheats; Japanese movies with the English picture; and their research notes
  (`games/dissidia/docs/research/vcking101/`, with their licence). Details: `games/dissidia/docs/related-projects.md`.
- [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) (Xintao Wang et al., BSD-3-Clause): the model our HD texture upscales were made with.
- [DissidiaDecompProject](https://github.com/RocherBrockas/DissidiaDecompProject) (Pierre Brossy / RocherBrockas, MIT): file format notes,
  the stage geometry (DES4, notes by Sky Noxt) and the text cipher.
- Gojo's Memory Expansion: their EBOOT patch and heap map showed where tag team makes room for fighters joining mid-battle.
- [pspdecrypt](https://github.com/John-K/pspdecrypt) (John-K, GPL-3.0): the setup runs it to decrypt the EBOOT.BIN of your own disc image.
- [AdrenoToolsDrivers](https://github.com/K11MCH1/AdrenoToolsDrivers) (K11MCH1): the Turnip driver list of Settings > Drivers on Android,
  loaded with [libadrenotools](https://github.com/bylaws/libadrenotools) and liblinkernsbypass (bylaws, BSD-2-Clause).
- More driver builds in that list, all made from Mesa: Turnip by [StevenMXZ](https://github.com/StevenMXZ/freedreno_turnip-CI),
  [MrPurple666](https://github.com/MrPurple666/purple-turnip) and [whitebelyash](https://github.com/whitebelyash/freedreno_turnip-CI);
  [FreePVR](https://github.com/freesilicon/mesa) (FreeSilicon) for the Pixel 10 and 11;
  [PanVK](https://github.com/adesyaefull/panvk-kbase-android-g925-release) (adesyaefull) for the Mali-G925.
- [atracdenc](https://github.com/dcherednik/atracdenc): ATRAC3 encoding for new BGM.
- [AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR): the EASU / RCAS upscale filter (MIT; `psprecomp/runtime/third_party/fsr1`, ported to GLSL in `psp_post.cpp`).
- [ARM astc-encoder](https://github.com/ARM-software/astc-encoder): ASTC decoding for the phone texture format (Apache-2.0; `psprecomp/runtime/third_party/astcenc`).
- [MAKO FG](https://huggingface.co/eugeniosegala/MAKO-FG) by Eugenio Segala ([CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/), unchanged, non-commercial
  use): the default frame generation model, downloaded from the author by your game, never shipped. [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk)
  (PancakeTAS) showed the way for Lossless Scaling on Linux.
- [LSFG4-VK](https://github.com/AreChen/LSFG4-VK) (AreChen, GPL-3.0-only, with DXVK's DXBC translator, zlib, and PicoSHA2, MIT;
  `psprecomp/runtime/third_party/lsfg4-vk`) and [Bloodframe](https://github.com/ducvd89/bloodframe)'s MAKO runtime with
  [volk](https://github.com/zeux/volk) (MIT; `psprecomp/runtime/third_party/bloodframe-mako`): only in the separate frame generation
  helper programs.
- Fonts: Cinzel, Crimson Text, Noto Sans and Noto Sans Mono (SIL Open Font License 1.1).
- Libraries: [SDL2](https://libsdl.org) (zlib), [FreeType](https://freetype.org) (FreeType License), [FFmpeg](https://ffmpeg.org)'s
  libavcodec / libavutil (LGPL-2.1+), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache-2.0), [zlib](https://zlib.net),
  [glslang](https://github.com/KhronosGroup/glslang) (BSD-3-Clause), [Vulkan Headers](https://github.com/KhronosGroup/Vulkan-Headers)
  (Apache-2.0), [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) (MIT), [glad](https://github.com/Dav1dde/glad),
  [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) (Project Nayuki, MIT), [rcheevos](https://github.com/RetroAchievements/rcheevos) (MIT), [XZ Embedded](https://tukaani.org/xz/embedded.html)
  (0BSD), the Mozilla CA bundle (MPL-2.0), [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (zlib); in the setup
  [miniz](https://github.com/richgel999/miniz) (MIT), [portable-file-dialogs](https://github.com/samhocevar/portable-file-dialogs) (WTFPL),
  [OpenSSL](https://openssl.org) (Apache-2.0, in pspdecrypt), and on Android [zig](https://ziglang.org), [python-build-standalone](https://github.com/astral-sh/python-build-standalone)
  and [musl](https://musl.libc.org). Every release carries their notices and licence texts in `THIRD-PARTY-NOTICES.txt`
  (`release/third_party_notices.py`; the PC download's `licenses/` folder, the Android setup app's assets).
- Everyone in the Dissidia modding community without whom this work could never have happened.

## Licence

GPL-2.0 (see `psprecomp/LICENSE`). Dissidia 012 Duodecim and Final Fantasy are trademarks of Square Enix; this project is not affiliated
with or endorsed by Square Enix.

# Dissidia 012 docs

Everything about the game itself, the native build and the modding tools, in one place. Paths in these docs are relative to `psprecomp/games/dissidia/` unless they say otherwise.

## Start here
- [The top-level README](../../../../README.md#install): install and play with the setup app (Windows, Linux, Steam Deck, Android);
  [building from source](../../../../README.md#building-from-source).
- [installer.md](../../../docs/installer.md): design of the setup app, releases and update checks.
- [android.md](../../../docs/android.md): Android: the setup app, building on the phone, what runs on the device, how the APK is put together.
- [steamdeck.md](steamdeck.md): the Steam Deck in detail (Game Mode, controls, performance, the from-source `deck_setup.sh` route, troubleshooting).
- [native-build.md](native-build.md): what each setup step does, the work folder, every runtime option (window, scaling, input, camera).
- [settings-menu.md](settings-menu.md): the in-game Settings screen (from the title, start and pause menus): every page and row.
- [frame-rate.md](frame-rate.md): frame rates above 30 (any multiple of 30 up to 240): how the game paces itself and what was patched; frame generation (modes, engines, fallbacks, measurements).
- [loose-file-mods.md](loose-file-mods.md): how loose files replace `PACKAGE.BIN` entries, the model size budget, package index internals.
- [texture-packs.md](texture-packs.md): HD texture packs (ours and a player's own PPSSPP-style pack): loading, installing, dumping, upscaling.
- [multiplayer.md](multiplayer.md): Communications mode over UDP (LAN, one machine, internet), options, how the ad-hoc stack is emulated.
- [replay-fidelity.md](replay-fidelity.md): why Battle Replays drifted, the walk data kept next to them, what cannot be replayed.
- [savedata.md](savedata.md): saves between regions: `savemgr` list / import / export; `savetool` to repair a damaged character record.
- [cloud-sync.md](cloud-sync.md): saves between devices through a folder, WebDAV or Google Drive.
- [retroachievements.md](retroachievements.md): RetroAchievements (login, when achievements pause, how it works).
- [discord.md](discord.md): Discord Rich Presence (mode, fighters, stage, the other players on your Discord profile).
- [controllers.md](controllers.md): controllers, keyboard and mouse.
- [vibration.md](vibration.md): controller vibration: every event, its strength and length, when nothing vibrates.
- [split-screen.md](split-screen.md): 2 to 4 players on one PC: setting it up, how it works, switches.
- [training.md](training.md): Training mode options.
- [startup.md](startup.md): where the start-up time goes, splash, cloud prompts.
- [loading.md](loading.md): what a load between menu and fight waits for, loads during a fight, read ahead, switches.
- [settings-costs.md](settings-costs.md): what each graphics setting costs.
- [xdelta-mods.md](xdelta-mods.md): ISO patch (xdelta) mods.
- [testing.md](testing.md): which harness to use, the battle test harness, frame-rate parity tests, testing on a phone or a Deck.

## Tag team, online and spectator
- [tag-team.md](tag-team.md): tag team / free-for-all: open items and design.
- [own-session.md](own-session.md): online tag modes on our own session (#232), with its work log. [ffa-roster-picks.md](ffa-roster-picks.md): the pick rows before it (#231).
- [rollback-qa.md](rollback-qa.md): the rollback test suite and known failures. [l30-frame-spread.md](l30-frame-spread.md): why the slow-tick frame spread is off.
- [spectator.md](spectator.md): the game-side publisher; protocol: [SPECTATOR_PROTOCOL](../../../docs/SPECTATOR_PROTOCOL.md).
- [watch-mode.md](watch-mode.md): Communications > Watch: live and past matches from the spectator site, shown by the game itself.
- [battle-replay.md](battle-replay.md): the game's Battle Replay saves: format, playing one without menus, putting one on the spectator site.

## Making characters
Short guides next to the tools, and the full reference here:
- [../mods/README.md](../../../../mods/README.md): character mod folders. Reference: [character-mods.md](character-mods.md) (`mod.json`, moveset files, avatars, bodies, weapons, recipes, every event).
- [../studio/README.md](../../../../studio/README.md): Move Studio. Reference: [move-studio.md](move-studio.md) (every panel, the dummy, the effect editor).
- [../blender/README.md](../../../../blender/README.md): the Blender add-on. Reference: [blender-addon.md](blender-addon.md) (Moves & events, Character mods panel, control rig, base body).

## Reference
- [stage-light-sources.md](stage-light-sources.md): which stage pieces are light sources (texture hash, colour), for HDR and ray-traced lighting.
- [battle-engine/](battle-engine/README.md): the retail battle engine, read from the code (scene, actor, damage, camera, AI, menus).
- [recompiler-delay-slot-entries.md](recompiler-delay-slot-entries.md): function entries in a delay slot (open recompiler case).
- [roster.md](roster.md): roster tables, extra charIds, the Quick Battle grid, main.bin records, `new_character.py`, model size budget, ability names.
- [moves-and-events.md](moves-and-events.md): how a move is defined, and what every timeline event op does.
- [formats.md](formats.md): disc layout, PACKAGE.BIN / PACKAGE_INFO.BIN, per-character files, effects (FEP), weapons.
- [spawned-objects.md](spawned-objects.md): the `wpnp` table and the objects `hold_prop` / `summon_object` spawn (Gilgamesh's swords, Yuna's aeons).
- [effects.md](effects.md): how the game draws effects (placement, timing, colour and blending, every component), and corrections to the FEP notes.
- [stage-light-sources.md](stage-light-sources.md): lamps, crystals, lava and lasers of every stage with texture hash and position, for ray-traced lights and HDR.
- [audio.md](audio.md): reverb, 5.1 speakers, extra BGM tracks, voice banks.
- [related-projects.md](related-projects.md): other Dissidia 012 projects (VCKing101's port, DissidiaDecompProject, RecompLauncher), credited, and what is worth taking from them.
- [research/vcking101/](research/vcking101/README.md): VCKing101's six research notes (pad module, battle camera, movesets and their format, character assets, roster and save), MIT, with how their addresses map to ours.
- [character-lighting.md](character-lighting.md): live key and rim lighting on character bodies in the native build (`body.lighting`).
- [spring-bones.md](spring-bones.md): how the game swings capes, hair, skirts and weapon chains, and giving a mod character a physics cape.
- Custom effect shaders are an engine feature: [psprecomp/FX_SHADERS.md](../../../FX_SHADERS.md).
- Engine docs: [ARCHITECTURE](../../../ARCHITECTURE.md), [DEBUGGING](../../../DEBUGGING.md), [ENV_FLAGS](../../../docs/ENV_FLAGS.md), [GRAPHICS](../../../docs/GRAPHICS.md), [VULKAN_PORT](../../../docs/VULKAN_PORT.md), [TROUBLESHOOTING](../../../docs/TROUBLESHOOTING.md).

## Archive
Dated research notes. The runtime and Move Studio code cite them as the spec, so keep them:
- [archive/event-ops/](archive/event-ops/README.md): the per-op research behind moves-and-events.md (14 notes, 23 Oct).
- [archive/fx-components/](archive/fx-components/README.md): the research behind effects.md (7 notes, 24 Oct; G.md: 8888 glows, channel 111, the line / point emitters).
- [archive/hit-reaction/](archive/hit-reaction/README.md): how a hit moves the defender (reactions, knock-back, gravity, hit-stun, juggles; 24 Oct). Move Studio's dummy follows it.
- [archive/hit-contact/](archive/hit-contact/README.md): the hit contact test (spheres, kinds, sweep, conditions; 24 Oct).
- [archive/projectile-flight/](archive/projectile-flight/README.md): how projectiles spawn, fly, home and hit (24 Oct).
- [archive/attacker-movement/](archive/attacker-movement/README.md): how a move moves the fighter doing it (root motion, homing dashes, lunges, air physics, landing; 24 Oct).
- [archive/guard-dodge-walls/](archive/guard-dodge-walls/README.md): guard, the clash table and its outcomes, dodges, wall rushes (24 Oct). Move Studio's dummy follows it.
- [archive/ablt-fields/](archive/ablt-fields/README.md): the ability records' CP, AP, equip bonus and other fields (24 Oct).
- [archive/shared-sounds/](archive/shared-sounds/README.md): every sound bank on the disc, cue numbers, and which banks battle loads (24 Oct).
- [archive/open-questions/](archive/open-questions/): later answers on events, attack records, effects, projectiles, the dummy and the CPU.

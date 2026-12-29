# The intro's camera

Used by `spectator/web/src/view3d/burstcam.js` and `src/banter/lines.js`. The victory scene uses the same rigs: [finish.md](finish.md).

## The rigs

Every character has a camera object `obj/d_<code>.gmo` + `.objx` (all but 32 `org210` and 33 `sev120`). Its bone `camera_include` is the camera:
the eye is the bone's position, it looks along -Z, and **the Z scale is the vertical field of view in degrees**. The rig stands at the
fighter's place and is turned by his yaw (`FUN_08B10210` → `08B3AF9C`; `FUN_08B3AE14(ctl, motion)` starts a motion).
So each character is framed for his own size, which one camera for all cannot do.

| Motion | Frames | Shot |
|---|---|---|
| 2000 | 80 | the player's own fighter |
| 2010 | 56 | wide, low |
| 2020 | 23 | close |
| 2030 | 68 | both ("vs") |
| 2090 .. 2120 | | not used by the standard intro |
| 2220, 2230 | 400 (loop from 140), 400 (loop from 120) | victory, defeat; four characters' 2220 ends at 440 or 460 |
| 10000 | | EX Burst prompts |

The position and lens curves are cubic Beziers: a key's in / out values are handle offsets (in = -out = a third of the slope), not slopes. The keys are rounded and made for whole frames at 30 a second,
so the viewer evens them out before it draws in between (`smoothShot`). Test: `spectator/web/tests/s29_victory_motion.mjs` (`ISO=`).

## The script: `<stage>.enc`

`ENCO`, in `map/maparc_<stage>_1.mpk`; counts at +8..+0x1C, data from +0x20: spots × 0x14 `{id, x, y, z, yaw in degrees}`, places × 8, A × 0x24,
cameras × 0x14 `{s16 index, s16 motion, f32 offset}`, steps × 0x24, selection × 0x10. A step (s16): [0] sequence, [1] step, [2] how it ends
(6 = after a time), [4] ticks (1/60 s), [6..9] what the fighters do (12 = the script that follows, 1100 / 1110), [10] whose camera (5 player, 6 enemy,
7 / 8 slots, 1 the normal one), [11] camera index, [12] operation. The ticks are waited **before** the step. In game, 1v1: player's 1100 for 160 ticks, both fighters'
1100 again for the enemy's shots (160), 1110 (140), the fight starts at tick 460. The pose is at actor `+0x180`, its time in ticks at `+0x1A8`.

Operations: 2 / 4 fades, 9 end, 10 play line k (`FUN_08B11114`), 11 name plates (`FUN_08B1114C`), 12 show / hide, 13 caption (`FUN_08B11334`: ticks, k). Sequence 0 is the long
intro, 1 the quick one (only 1110). A shot is started on both fighters' controllers (`FUN_08B3AE14`).

The standard intro: player 1100 with camera 2000 (60 ticks); enemy 1100 with 2010 (96 + 30), then 2020 (82); both 1110 with 2030 (42); 58; 78.

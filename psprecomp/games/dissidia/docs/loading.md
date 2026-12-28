# Loading: from the menu to the fight

What a load waits for, what it computes, and what is left. Start-up (before the title screen) is in [startup.md](startup.md).

- [Files and callbacks](#files-and-callbacks)
- [Loading turbo](#loading-turbo-off-by-default)
- [Characters who come in during a fight](#characters-who-come-in-during-a-fight)
- [Read ahead](#read-ahead)
- [Online](#online)
- [What is left](#what-is-left)
- [Switches](#switches)
- [Measuring and tests](#measuring-and-tests)

## Files and callbacks

While a loading picture is up, a file that the caller waits for is read in the background and `0x0885CC70` draws frames until the file's
callback has set the flag at `0x089D4E30`: at least one frame per file. A 1v1 reads about 45 files between the VS page and the intro.

Such a load is a chain of file callbacks: `0x08871718` starts the seek, the seek's callback (`0x08863968`, then `0x08871AB0`) starts the read,
and the read's (`0x088637A8`, then `0x08871AD4`) calls back whoever asked for the file. The main thread (`ffst_thread`) created them all. As on
the PSP, the runtime runs a callback on the thread that created it, while that thread is in a callback wait; here that is
`sceDisplayWaitVblankStartCB`, once per frame, before the thread sleeps (`runtime/include/hle/psp_callbacks.h`,
`runtime/src/hle/psp_hle_kernel_thread.cpp`):

- All pending callbacks of the thread run, in the order in which they were created. One that starts the next read is served again in the
  same wait, so open, seek, read and close of a file fit into one frame. This ends after 64 callbacks or 1 ms before the vblank (with the
  frame replay of `psp_replay.h`, which puts the wait off until the frame's list was handed over, after 1 ms).
- The other callback waits (`sceKernel...CB`, `sceKernelCheckCallback`, `sceKernelDelayThread`) do the same for their thread.
- In a fight (a fighter was updated in the last 60 frames) the callbacks stay on the sound thread, one per block, except while the main
  thread itself waits for a file. The start of a track and the jingle and the line of a knock-out are read inside callbacks, and a disk
  that takes 40 ms for a read would hold up a frame of the fight for 58 ms at 120 Hz.
- A callback whose thread comes to no callback wait for 500 ms runs on another thread that is in one, with a log line
  (`[HLE] callback uid=... ran late, after ... ms, on "..."`). It should not appear in normal play.
- Two callbacks of one thread never run next to each other: while one runs on another thread, its own thread runs none.
- The table of callbacks and the table of open files are locked for each look-up only, never while a callback or a read runs.

Before, one callback ran per check on whichever thread checked: mostly the sound thread, once per block of 512 samples (11.6 ms).
Measured offline, the recompiled file code of the game with real files of the disc (17 files of a fight, 5.7 MB):

| | 120 Hz | 60 Hz | 30 Hz |
|---|---|---|---|
| per file, one callback per sound block (`PSPRECOMP_CB_OLD=1`) | 23.4 ms | 29.5 ms | 34.4 ms |
| per file | 8.3 ms | 16.7 ms | 33.3 ms |
| the 448 KB file that is streamed when the battle setup closes, before / after | 650 / 8 ms | 667 / 16 ms | 667 / 33 ms |

## Loading turbo (off by default)

`PSPRECOMP_LOAD_TURBO=1` (`runtime/load_wait.cpp`): a frame of the loop at `0x0885CC70` in which file callbacks ran does not sleep until its
vblank; the game's clock moves on to the vblank instead. The game sees the same frames and vblanks, only sooner, and at most one picture per
vblank period is shown. The 17 files then take about 40 ms at every frame rate (141 / 284 / 566 ms without it at 120 / 60 / 30 Hz). What the game
animates on the loading picture runs faster meanwhile.

## Characters who come in during a fight

The start partners of a party battle are loaded in the first frames of its intro, waiting members ahead of their entrance, extras' own
assists when they are made (tag-team.md). All of it is work of the game thread inside a frame, most of it processor time; the disk is 2 to
12 ms of it as long as the files are in the system's file cache.

| Work | Before | Now | Code |
|---|---|---|---|
| `LOAD_FILE_GROUP` of a fighter's model files (processor time, all 161, offline) | median 57 ms, longest 128 | 16 ms, 33 | `runtime/native_fns.cpp` |
| Copy of guest memory around a constructor, and the search in it (`spawn_fighter`, `xas_build`, `apply_drive`, `rebuild_begin`) | about 25 ms each | 6 to 9 ms | `runtime/guest_copy.h` |
| Search for pointers to a fallen member's blocks (`leftover_scan`): first of a battle / later ones | 89-140 / 30-57 ms | 13-24 / 8-15 ms | `guest_words_in`, `dissidia_model_pool_used` |
| Several newcomers at once | all in one frame | the files of one character per frame, one assist actor per frame | `spread_on()` in tagteam.cpp |

- **Native functions.** Most of a character load was spent in three small functions of the game: the copy (`0x08935524`) and fill
  (`0x08935828`) loops, one byte per pass, and the model library's "k-th chunk of this type below that chunk" (`0x089B49F4`), which walks the
  chunks from the first one for every draw command of a model. The native ones leave the same guest memory, write marks and registers. The
  chunk search keeps a table per parent and compares it with memory at every call. Normal fight loads use them too.
- **The model pool in `leftover_scan`.** Most of the pool was never used and is zero. Reading all of it also made the system give it memory
  (about 280 MB); now only the pieces that ever held a block are read.
- **The constructors themselves are not spread.** A new fighter's lock block stands in the camera manager's slot until the fighter starts,
  and what the constructor registered is taken back from the copy made before it: with several of them pending over several frames the
  camera could follow the wrong one, and the values taken back would be several frames old.

## Read ahead

`runtime/include/psp_readahead.h`: files the game will need soon are read once in the background, so that they are in the system's file cache
when the game reads them. Nothing is kept by us and no guest memory is touched. One thread of the lowest priority with handles of its own
reads pieces of 256 KB, but only while the game itself has read nothing for 100 ms, so it never slows a loading screen on a hard disk. At
most 32 MB wait at a time.

- Disc files of 256 KB to 16 MB that the game opens for itself: music (`DATA/BGM/*.AT3`), code overlays.
- The characters who come in later in this battle, the next member of each side first (`lineup_read_ahead` in tagteam.cpp): model, motion and
  voice files of the character, from the package or from a mod's loose file (`dissidia_assets_read_ahead` in hooks_io.cpp). The start
  partners once the line-up is planned, the waiting members one second into the fight.

The files of one character (4.3 MB in 8 reads) on an SSD with a cold cache: 25 to 44 ms; after the read ahead 1.5 to 2.4 ms. With a warm
cache there is nothing to gain. It counts for the first battles after the computer was started, on hard disks and SD cards.

## Online

- While an ad-hoc group is joined (a linked session, split screen too) callbacks run the old way, one per check on whichever thread checks
  and none in the vblank wait. The players' loading passes are compared with each other
  ([multiplayer.md](multiplayer.md), "Rollback: GE lists, barriers, loading passes"), and the callbacks decide in which pass a file has arrived.
- The turbo and the spreading are off in a linked session: the frame in which a fighter appears is game state.
- Native functions, the copy of guest memory, the pointer search and the read ahead leave the same guest memory and are always on.

## What is left

From the start of the game to the first controllable frame of a 1v1:

| Wait | Time | |
|---|---|---|
| Copyright pages and logos before the title | 1.5 to 2.8 s each | the game's pages; tests move their clock (`fast_boot_title` in direct_battle.cpp) |
| VS page | until Cross is pressed | the game's page |
| One frame per file behind a loading picture (`0x0885CC70`) | 45 files: 0.4 / 0.75 / 1.5 s at 120 / 60 / 30 Hz | the turbo takes most of it |
| Loading page closing (`0x088EBEBC`) and the start of the scene | about 0.6 s | the game's fade |
| Intro of the fight | about 7.8 s | the game's camera, banners and voices |

Waits in the runtime that do not count on this way: a new guest thread waits up to 50 ms for its first turn (`psp_scheduler.cpp`; the game
starts two threads at boot, others only for movies and the data install), message pipes poll every millisecond (the game uses none), and
`render_queue_wait_caught_up` polls every millisecond for the picture's lists at a member change (nearly all of that wait is work of the
renderer).

## Switches

| Variable | Default | Effect |
|---|---|---|
| `PSPRECOMP_CB_OLD=1` | off | callbacks the old way, also offline |
| `PSPRECOMP_CB_FIGHT=1` | off | callbacks on the main thread in a fight too |
| `PSPRECOMP_DELAY_OLD=1` | off | `sceKernelDelayThread` with the standard sleep (on Windows up to 2 ms late) |
| `PSPRECOMP_LOAD_TURBO=1` | off | loading turbo |
| `PSPRECOMP_READAHEAD=0` | on | no read ahead |
| `PSPRECOMP_TAGTEAM_LOADSPREAD_OLD=1` | off | all newcomers of a tag battle in one frame |
| `PSPRECOMP_IO_SHAREDPOS_OLD=1` | off | one file position for all threads: a seek of another thread can redirect a read |
| `PSPRECOMP_NATIVE_FNS_OLD=1` | off | the recompiled copy, fill and chunk search |
| `PSPRECOMP_NATIVE_FNS_CHECK=1` | off | every call of them both ways; `[NATIVE] DIFFERENT` on a difference, a count every 20000 calls (slow) |
| `PSPRECOMP_TAGTEAM_SNAP_OLD=1` | off | a new copy of guest memory for each constructor, plain loops |
| `PSPRECOMP_TTLOCK_LEFTSCAN_FULL=1` | off | the pointer search reads the whole model pool |
| `PSPRECOMP_TTLOCK_LEFTSCAN_CHECK=1` | off | both searches, `[LEFTSCAN] check: ... same result as the whole pool` / `DIFFERENT from the whole pool` |

`_CB_OLD`, `_DELAY_OLD`, `_LOAD_TURBO`, `_READAHEAD` and `_NATIVE_FNS_OLD` are also rows of Debug > Developer options (Timing, Game data);
a change there counts from the next start of the game.

## The drawing lists' room (a tag-in that froze for 23 s)

The renderer (`FUN_088665F0`) takes two buffers of 0x58400 B (361,472) at boot, 0x09844B80 and 0x0989D000, and builds each picture's display list in them in
turn (`FUN_0886598C` -> `FUN_0899F5A4`, the start of a list). Nothing checks the end. The size is for two fighters; a crowded match runs past it:

- the first buffer's end is the second's head: the GE reads vertices as commands (`[GE_GARBAGE_END] list 0x0989D000 ...`, data 0x808080 = a vertex colour);
- behind the second lies the data archive's file object (0x098F5400). With its vtable overwritten the next character load reads nothing (`[LOOKUP_MISS]` with
  a0 = 0x098F5411, `[HITCH]` "file reads 0 B") and the model loader works through stale bytes: 27 Dec, 10-player soak, seven copies froze 23 s at a tag-in.

Measured in two 10-player matches: lists of 391,832 and 362,896 B on two of ten copies in one, up to 257 KB (no overrun) in the other. Four fighters: about 140 KB.

**The renderer sends the list by its own pointer** (`FUN_08865918` -> `FUN_0899FA64`, the word at renderer + which * 4). The first version (27 Dec) moved the start only: the GE got the empty
retail buffer and the start-up splash stayed for ever over a running game. Since 28 Dec the hook writes the new address into that word too; besides the start and the send only the shutdown reads it (`FUN_0886676C` frees both buffers; a hook gives the retail addresses back first).

`gu_start_hook` (`runtime/hooks_models.cpp`) starts the lists in a host block (`DRAWING_LISTS`, high RAM) with 4x the room. The game's own buffers stay allocated,
unused. The block is taken at boot on every copy, the opt-out included: the addresses of the later blocks must be the same everywhere.

- `PSPRECOMP_GELIST_OLD=1`: the retail buffers.
- `[GELIST] longest drawing list so far: N B of M B` (each 32 KB more); `[GELIST] OVERRUN` = a list ran past its buffer.
- `PSPRECOMP_TEST_GELIST_PAD=<bytes>:<from list>`: test aid, every list that much longer. Check: `tagteam_test.py --only sp_gelist_room`.

## Measuring and tests

- `PSPRECOMP_TEST_SCENELOG=1` (`[SCENE]`) and `PSPRECOMP_TEST_APPTRACE=1` (`[APPST]`) print the steps from the menu to the fight with their times.
  Runs of the same build differ by about a second, so compare several.
- `[HLE] CheckCallback: DISPATCHING ... thread="..."` names the thread a callback ran on (the first 60; all with `PSPRECOMP_IO_LOG=1`, which also
  prints `[IO] read ahead: X MB in Y ms`).
- `[HITCH]` lines name the tag team steps of a frame longer than 45 ms (`PSPRECOMP_TAGTEAM_HITCH=<ms>`), with the time and the bytes of its file reads.
- `[IO] fd N: another thread moved the file between a seek and its read` (the first 50): two guest threads used the data archive at the same moment. The
  read is right all the same (`runtime/include/hle/psp_file_seek.h`: a read starts where its own thread's seek, or the asynchronous operation's seek, went).
  Before 27 Dec 2026 such a read could return another file's bytes. Found by reading the code, never seen in a log. (The 23 s freeze at a tag-in was something else: the drawing lists, below.)
- Unit tests (ctest): `callback_tests`, `readahead_tests`, `file_seek_tests` (fails with `PSPRECOMP_IO_SHAREDPOS_OLD=1`). `tests/run_native_fns_test.sh` compares the native functions with the loops they replace,
  `tests/run_guest_copy_test.sh` the copy of guest memory and the pointer search with a look at every word.

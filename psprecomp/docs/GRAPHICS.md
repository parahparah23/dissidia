# Graphics: PSP GE to OpenGL 3.3

How the runtime translates the PSP Graphics Engine (GE) into OpenGL 3.3 under SDL2. This is a
deep-dive companion to [ARCHITECTURE.md](../ARCHITECTURE.md); everything described here is the
behavior of the code as written, including its approximations and known gaps.

## Contents

- [Overview](#overview)
- [Display-List Interpretation](#display-list-interpretation)
- [Vertex Pipeline](#vertex-pipeline)
- [Texture Pipeline](#texture-pipeline)
- [Raster State Mapping](#raster-state-mapping)
- [Threading and Present](#threading-and-present)
- [What Is Not Implemented](#what-is-not-implemented)
- [Debugging Hooks](#debugging-hooks)
- [Surface relief](#surface-relief)
- [Living stages](#living-stages)

## Overview

The PSP's GE is a command-stream GPU: the game writes a *display list* (a sequence of 32-bit
command words) into PSP RAM and submits it with `sceGeListEnQueue`. The runtime replaces the
hardware with a software interpreter (`runtime/src/psp_ge.cpp`) that walks the list on the main
thread, tracks GE register state, and turns `PRIM` commands into `glDrawArrays` calls against a
480x272 offscreen FBO. Vertex transform happens entirely on the CPU; the GL shader is a fixed
pass-through "uber-shader". Presenting a frame blits the FBO to the window and swaps.

```mermaid
flowchart LR
    subgraph Game threads
        G[Guest code builds<br/>display list in PSP RAM] --> E[sceGeListEnQueue HLE]
        E --> Q[GE list FIFO<br/>psp_render_queue.cpp]
        D[sceDisplaySetFrameBuf HLE] --> P[FramePresent slot<br/>blocking]
    end
    subgraph Main thread
        Q --> I[Display-list interpreter<br/>psp_ge.cpp]
        I --> V[Vertex decode + CPU transform<br/>psp_ge_vertex.cpp]
        I --> T[Texture decode + cache<br/>psp_ge_texture.cpp]
        V --> GL[glDrawArrays into<br/>480x272 FBO<br/>psp_ge_draw.cpp]
        T --> GL
        P --> B[FBO blit to window<br/>SDL_GL_SwapWindow]
    end
```

Key files:

| File | Role |
|------|------|
| `runtime/src/psp_ge.cpp` | Display-list interpreter and `GeState` state machine |
| `runtime/src/psp_ge_vertex.cpp` | Vertex format decode and CPU transform to NDC |
| `runtime/src/psp_ge_texture.cpp` | Texture/CLUT decode, swizzle, texture cache |
| `runtime/src/psp_ge_draw.cpp` | FBO, VBO upload, GL state mapping, draw, present |
| `runtime/src/psp_ge_shader.cpp` | The single GLSL 330 shader pair |
| `runtime/src/psp_render_queue.cpp` | Cross-thread queue; the only path to GL |
| `runtime/src/hle/psp_hle_ge.cpp` | `sceGe*` HLE entry points |
| `runtime/src/hle/psp_hle_display.cpp` | `sceDisplay*` HLE entry points |
| `runtime/include/psp_ge_constants.h` | Command IDs, VTYPE fields, format enums (derived from PPSSPP) |

## Display-List Interpretation

### Command format

Each display-list word is `[31:24] = command, [23:0] = data`. Float-valued commands (matrices,
viewport, texture scale) encode the *upper 24 bits* of an IEEE 754 float; the interpreter
reconstructs the value as `data << 8` reinterpreted as float (`data_to_float`).

`ge_process_display_list(rdram, list_addr, stall_addr)` is a fetch/decode/execute loop over a
single `GeState` instance (a global; there is one GE, mirroring the hardware). Most commands
just store their data into a `GeState` field — addresses, the VTYPE bitfield, matrices, texture
registers, enables, blend/depth/cull words. The interesting ones are below. A safety valve
(`GE_MAX_COMMANDS` = 4M commands) stops runaway lists, and unknown commands warn once per
command ID (`cmd_warned[256]`).

### Addressing

`BASE` (0x10) stores `(data << 8) & 0xFF000000`; 24-bit address fields in `VADDR`, `IADDR`,
`JUMP`, and `CALL` are resolved as `base_addr | (data & 0x00FFFFFF)`. `OFFSETADDR` and `ORIGIN`
update `offset_addr` (saved/restored across calls, but not otherwise applied to address
resolution in this implementation).

### Flow control

- **JUMP** (0x08): `pc = resolve_addr(data & ~3)`.
- **CALL** (0x0A): pushes `{return pc, offset_addr, base_addr}` onto a 32-entry call stack
  (`GE_CALL_STACK_SIZE`), then jumps. Overflow stops processing and parks the list as stalled
  (it stays in the queue and never completes).
- **RET** (0x0B): pops and restores `offset_addr`/`base_addr`. Underflow parks the list as
  stalled, like CALL overflow.
- **BJUMP** (0x09, bounding-box conditional jump): treated as a no-op — the jump is never
  taken, so everything is conservatively processed.
- **END** (0x0C): terminates the list, returns `completed = true`, and — if the list drew at
  least one PRIM — auto-presents the frame (`ge_present_frame`) so rendered content becomes
  visible even when the game does not call `sceDisplaySetFrameBuf` again immediately.
- **FINISH** (0x0F): does *not* end the list. It fires the registered GE finish callback (from
  `sceGeSetCallback`) synchronously: the handler is resolved with `RECOMP_LOOKUP` and invoked
  with `a0 = data & 0xFFFF` (the token the game embedded in the list), `a1 = finish_arg`, and
  `sp` pointing at a lazily-carved 4 KB guest stack — GE callbacks run real recompiled guest
  code that pushes stack frames, so a zero `sp` would corrupt low memory.

### SIGNAL (0x0E) — including flow-control behaviors

`SIGNAL`'s data is `[23:16] = behavior, [15:0] = signal value`. Behaviors 0x10–0x12 are GE
*flow control*, matching PPSSPP's `GPUCommon::ProcessSignal`:

- **0x10 JUMP / 0x11 CALL**: the SIGNAL pairs with the *following* `END` word. The 32-bit
  target is `(signal_value << 16) | (END data & 0xFFFF)`, masked with `0xFFFFFFFC` (bits 28–31
  are kept so uncached-space PCs still compare correctly against the stall address). The paired
  END is consumed — it is **not** a list end. CALL pushes onto the same call stack as
  `GE_CMD_CALL`; on stack overflow the call is skipped (PPSSPP parity) rather than parking the
  list.
- **0x12 RET**: pops the call stack; with an empty stack it skips the paired END and continues.

This matters for games that keep essentially all real geometry in SIGNAL-called sub-lists.
Before these behaviors were implemented, every such sub-list was skipped and the screen was
empty.

Any other behavior falls through to the *user signal callback* path: the handler registered by
`sceGeSetCallback` is invoked like the FINISH callback (`a0 = data & 0xFFFF`,
`a1 = signal_arg`, carved guest stack). The suspend/continue behavior distinctions (0x01–0x03)
and the relative/offset flow-control variants (0x13–0x18) are not implemented.

### Stall address and list lifecycle

The stall address implements the PSP's producer/consumer protocol: the game enqueues a list
whose tail it is still writing, with `stall_addr` marking the write frontier. Before each
fetch, the interpreter checks `pc >= stall_addr` (when `stall_addr != 0`) and, if hit, returns
a *stalled* result with the current PC. The list stays in the queue; when the game calls
`sceGeListUpdateStallAddr`, the queue entry's stall address is advanced, the `stalled` flag is
cleared, and processing later resumes from the saved PC.

### List enqueue from HLE

`hle_sceGeListEnQueue` (`runtime/src/hle/psp_hle_ge.cpp`) pushes
`{uid, list_addr, stall_addr, current_pc}` onto the GE FIFO and returns the UID immediately —
the game thread does not wait for rendering. UIDs are 1-based because PPSSPP returns 1-based GE
list IDs and the game passes the UID back to `UpdateStallAddr` (a 0 UID caused mismatches).
`sceGeListEnQueueHead` is treated identically (no priority semantics). `sceGeDrawSync` and
`sceGeListSync` both map to `render_queue_draw_sync` (per-list sync is not tracked):
mode 0 blocks until the FIFO drains, with a 500 ms timeout safety valve against lost lists;
mode 1 polls. `sceGeSetCallback` reads the 4-word `sceGeCallbackData` struct from guest memory,
registers the signal/finish handlers, and also calls the guest's
`sceKernelRegisterSubIntrHandler`/`EnableSubIntr` shims so the observable boot sequence stays
in lock-step with PPSSPP. `sceGeEdramGetAddr`/`GetSize` return `0x04000000` / 2 MB.

## Vertex Pipeline

### Vertex formats

`GE_CMD_VERTEXTYPE` stores the raw VTYPE bitfield; `psp_ge_vertex.cpp` decodes all of it:

| Component | Widths | Normalization |
|-----------|--------|---------------|
| Texcoord (TC) | u8, s16, float | u8 / 128, s16 / 32768, float as-is |
| Color (COL) | 565, 5551, 4444, 8888 | expanded to RGBA8 (5551 alpha is 0 or 255) |
| Normal (NRM) | s8, s16, float | s8 / 127, s16 / 32767 |
| Position (POS) | s8, s16, float | raw values (no scaling) |
| Index (IDX) | u8, u16, u32 | read from `IADDR` |
| Weights | u8, u16, float, count 1–8 | **stride accounted for, data skipped** (no skinning) |

`ge_vertex_stride` reproduces the PSP's packing rules, including alignment: 16-bit components
align the running offset to 2, float components to 4, and the total stride is padded to the
alignment of the largest component. Indexed draws read the index buffer first and then address
`vertex_addr + index * stride`; non-indexed draws are sequential.

### Through mode vs. transform mode

Bit 23 of VTYPE selects *through mode* (pre-transformed screen coordinates). Through-mode
vertices are mapped directly to NDC for the 480x272 screen:
`x/240 - 1`, `1 - y/136`, `z/65535`.

Transform mode runs the standard PSP chain on the CPU: model → world → view → projection.
World/view are 4x3 matrices, projection is 4x4, all uploaded **column-major** via the
`*MATRIXNUMBER`/`*MATRIXDATA` command pairs — the transform helpers match PPSSPP's
`Vec3ByMatrix43`/`Vec3ByMatrix44` exactly (translation lives at flat indices 9/10/11 of the
4x3). An earlier row-major interpretation of the same data collapsed every vertex to a single
point; the column-major convention is load-bearing. After projection, a perspective divide by
`clip.w` produces NDC (skipped when `|w| < 1e-6`).

After projection produces NDC, transform-mode draws map through the PSP viewport registers
(`VIEWPORTXSCALE/YSCALE/XCENTER/YCENTER`) and screen offset (`OFFSETX`/`OFFSETY`, 1/16
subpixel) to `glViewport`, and the depth range (`VIEWPORTZSCALE/ZCENTER`) to `glDepthRange`
(`ge_compute_viewport_depth` in `psp_ge_viewport.cpp`, applied per-PRIM in `ge_draw_prim`,
issue #23). The mapping mirrors PPSSPP's `ConvertViewportAndScissor` for the 1:1, non-accurate
-depth FBO: `left = vpXCenter - offsetX - |vpXScale|`, `w = |2·vpXScale|` (PSP top-left flipped
to GL bottom-left), depth `[(vpZCenter-vpZScale), (vpZCenter+vpZScale)]/65535`. For a full-screen
viewport this reduces to the previous `glViewport(0,0,480,272)`. Through-mode (2D/sprite) draws
already bake the full-screen 240/136 mapping into NDC, so they keep the full-buffer viewport and
an identity depth range. (`MINZ`/`MAXZ` are now stored in `GeState` but the active depth range
uses the viewport Z registers, per PPSSPP's non-accurate-depth path.)

In both modes, UVs are post-processed with `TEXSCALEU/V` and `TEXOFFSETU/V`.

### Temporary degenerate-matrix fallbacks

> **Temporary.** Two fallbacks in `ge_transform_vertices` compensate for a known open
> guest-side bug: recompiled FPU/VFPU code currently computes broken view/projection matrices
> (the view arrives all-zero; the projection arrives NaN/Inf or with a collapsed X/Y diagonal).
> They must be removed once the guest uploads sane matrices — the second one relies on a
> game-specific mapping and produces no depth ordering, so it cannot survive into 3D gameplay.

1. **All-zero view → identity.** If every element of the view matrix is zero, the view
   transform is skipped (world space is used as view space).
2. **Degenerate projection → game-installed NDC mapping.** If any projection element is
   non-finite or `|m[0]|`/`|m[5]|` < 1e-6, the projection is bypassed and the game module's
   fallback (installed with `ge_vertex_set_degenerate_fallback`) maps *world* space directly to
   NDC. With no fallback installed, world space is passed through with a one-time warning.
   Such a mapping can make 2D screens render correctly, but it is not a general projection.

Both fallbacks log once (`view matrix all-zero -- identity fallback engaged` /
`proj matrix degenerate -- NDC-direct fallback engaged`), so their engagement is visible in any
run log.

## Texture Pipeline

### Texture addressing and formats

Texturing uses mip level 0 only: `TEXADDR0` supplies the low 24 address bits and bits [23:16]
of `TEXBUFWIDTH0` supply address bits [31:24]. Width/height come from `TEXSIZE0` as
`1 << log2`. Supported formats, all converted to RGBA8 for GL:

| GE format | Decode |
|-----------|--------|
| 5650 / 5551 / 4444 | 16-bit channel expansion (5551: 1-bit alpha → 0 or 255) |
| 8888 | memcpy |
| CLUT4 | each nibble indexes the palette (low nibble = even pixel) |
| CLUT8 | each byte indexes the palette |
| CLUT16/32, DXT1/3/5 | **not implemented** — filled with opaque magenta |

### CLUT mechanics

The palette address combines two registers: `CLUTADDR` holds the low 24 bits and
`CLUTADDRUPPER`'s data word is shifted left 8 to form bits 24–27
(`(clut_addr & 0xFFFFFF) | ((clut_addr_upper << 8) & 0x0F000000)`), matching PPSSPP. Getting
this upper-bits encoding wrong is what previously made all CLUT texels transparent — the
palette was being read from zeroed RAM.

`CLUTFORMAT` selects the palette entry format (5650/5551/4444/8888, all expanded to RGBA8; 256
entries are always read). The shift/mask/start fields of `CLUTFORMAT` are parsed but
deliberately unused (explicit `(void)` casts) — index remapping is not implemented.
`LOADCLUT` is a no-op; the palette is re-read from guest memory at every texture decode, so
"load" timing is subsumed by the content-hash cache check below.

### Swizzle

When `TEXMODE` bit 0 is set, texture data is stored in the PSP's tiled ("swizzled") layout:
16-byte-wide by 8-row-tall tiles. `unswizzle_texture` linearizes it before format conversion.
Unswizzle is only applied when `width_bytes >= 16 && height >= 8`; smaller textures are used
as-is.

### Texture cache

A fixed 256-entry cache (`TexCacheEntry`, `psp_ge_texture.h`) keyed by
**(psp_addr, content_hash)** where the hash is FNV-1a over the first `min(size, 4096)` bytes of
the texture data in guest memory. On every `ge_texture_bind`:

1. The hash is recomputed from current guest memory (so CPU writes to a texture naturally miss
   the stale entry — there is no explicit invalidation protocol).
2. Exact (addr, hash) match → bind cached GL texture, refresh its `last_frame`.
3. Otherwise an empty slot is used, or the least-recently-used entry (smallest `last_frame`) is
   evicted and its GL texture deleted; the texture is then decoded and uploaded with
   `glTexImage2D(GL_RGBA8, ...)`.

The pictures have a limit in bytes too, because a texture pack's can take several MB each: a sixteenth of the
RAM and at most a quarter of the graphics card's memory, 256 MB to 1 GB (`PSPRECOMP_TEX_CACHE_MB`). An upload
above it deletes up to four of the longest unused textures, never one that was drawn in the last 600 display
lists. `ge_texture_trim` lets a game module shrink the cache on its loading screens. The `[MEM]` log line shows
the sum as `game textures`.

A texture without mip levels sets `GL_TEXTURE_MAX_LEVEL` to 0 **before** its first `glTexImage2D`: the Vulkan
layer makes an image with only the levels that MAX_LEVEL allows at that moment (a full chain adds a third).
Code that wants `glGenerateMipmap` on a new texture leaves MAX_LEVEL at its default.

Sampler state is fixed: `GL_NEAREST` min/mag filter and `GL_CLAMP_TO_EDGE` wrap, regardless of
the game's `TEXFILTER`/`TEXWRAP` registers (which are stored but unused). The CLUT contents are
*not* part of the cache key — a palette swap over identical texel data will incorrectly hit the
old cache entry.

## Raster State Mapping

`ge_draw_prim` sets GL state per draw call. PSP → GL mapping as implemented:

| PSP state | GL translation | Notes |
|-----------|---------------|-------|
| `ALPHABLENDENABLE` + `BLENDMODE` | `glBlendFunc` + `glBlendEquation` | Factors map 1:1 where GL has an equivalent; the `DOUBLE*` (2x) factors degrade to their non-doubled forms; `ABSDIFF` degrades to `GL_FUNC_ADD` |
| `BLENDFIXEDA` | `glBlendColor(r,g,b,1.0)` when src factor = FIXA | FIXB also maps to `GL_CONSTANT_COLOR` but its constant is never uploaded — GL has a single blend color, FIXA wins |
| `ALPHATESTENABLE` + `ALPHATEST` | fragment-shader compare + `discard` | func = bits [2:0], ref = bits [15:8]/255; the AND-mask byte is ignored |
| `ZTESTENABLE` + `ZTEST` | `glEnable(GL_DEPTH_TEST)` + `glDepthFunc` | All 8 compare funcs map directly |
| `ZWRITEDISABLE` | `glDepthMask` | |
| `CULLFACEENABLE` + `CULL` | `glEnable(GL_CULL_FACE)`; 0 → `GL_BACK`, 1 → `GL_FRONT` | PSP cull is winding-order based; this fixed-face mapping is an approximation |
| `TEXFUNC` | fragment-shader branch | MODULATE / DECAL / REPLACE / ADD; BLEND is simplified (the texture environment color is not used) |
| `SHADEMODE` | none | tracked; GL 3.3 core is always smooth-shaded |
| Stencil, scissor, region, color test, logic op, dither, RGB/alpha masks, MINZ/MAXZ, fog | none | registers tracked (or ignored); no GL calls are emitted |

### Clear mode

The PSP has no clear command; games clear by drawing a full-screen rectangle with
`CLEARMODE` enabled. The runtime translates this specially: when `clear_mode` is set, the PRIM
is not drawn — instead the first vertex is decoded for its color, and `glClear` is issued with
buffers selected by the clear flags (bit 0 → color, bit 1 → stencil, bit 2 → depth; if no flags
are set, color+depth). Two quirks of this translation: the clear always covers the whole FBO
(the rectangle's actual extent is ignored), and the depth mask is forced on for the clear.

### Primitives

`PRIM`'s data is `[18:16] = type, [15:0] = count`. POINTS/LINES/LINE_STRIP/TRIANGLES/
TRIANGLE_STRIP/TRIANGLE_FAN map directly to their GL equivalents. **RECTANGLES** (PSP sprites,
type 6) have no GL analog: each pair of vertices (top-left, bottom-right) is expanded on the
CPU into two triangles (6 vertices), synthesizing the other two corners from the pair's
coordinates and UVs.

Draws go through one streaming VBO: vertices are packed into a 24-byte layout (3 floats
position, 2 floats UV, 4 bytes color), uploaded with `GL_STREAM_DRAW`, and rendered with a
single `glDrawArrays` per PRIM command. There is no batching across PRIMs. The vertex shader is
a pure pass-through (`gl_Position = vec4(a_position, 1.0)`) because all transformation already
happened on the CPU.

The render target is a 480x272 RGBA8 FBO with a 24-bit depth renderbuffer, created once at
startup (`ge_draw_init`); `ge_draw_begin_list` binds it and sets a full-buffer default viewport
at the start of every list. The precise per-draw viewport and depth range are applied in
`ge_draw_prim` from the live PSP viewport/depth registers (issue #23), since those registers may
be set after `begin_list`.

## Threading and Present

### Why all GL is on the main thread

Game threads are OS threads running recompiled guest code; on macOS, GL calls must come from
the thread that owns the context. The render queue (`psp_render_queue.cpp`) is therefore the
*only* path by which graphics work reaches GL — this is invariant #3 in ARCHITECTURE.md. The
SDL window and GL 3.3 core context are created on the main thread at boot
(`psp_runtime_init_sdl` in `psp_event_loop.cpp`: SDL video init, context attributes 3.3 core +
double buffer, 480x272 window, `SDL_GL_CreateContext`, then
`gladLoadGL((GLADloadfunc)SDL_GL_GetProcAddress)`), followed by `ge_init`, `ge_draw_init`, and
`ge_texture_init` (`main.cpp`).

### Queue protocol

One mutex + condvars guard two independent paths:

1. **Blocking single-slot path (`render_queue_post`)** — used by `sceDisplaySetFrameBuf`'s
   `FramePresent` request. The game thread writes the global request slot, notifies, and waits
   on the condvar until the main thread marks it done (or `g_should_exit` is set; there is
   deliberately no timeout — the game thread must block until GL work completes).
2. **Non-blocking GE FIFO (`render_queue_enqueue_ge_list`)** — `sceGeListEnQueue` appends a
   `GePendingList` and returns immediately with the UID. `sceGeListUpdateStallAddr` mutates the
   entry in place and clears its `stalled` flag.

The main thread runs `psp_event_loop`: pump SDL events (quit handling), call
`render_queue_process()`, and sleep 1 ms — the sleep is skipped while GE lists are pending so
they drain faster. `render_queue_process` first services a pending FramePresent, then snapshots
all non-stalled FIFO entries, **releases the lock during list interpretation** (so game threads
are not blocked behind GL work), and re-acquires it to write back results: completed lists are
removed, stalled lists stay with their saved PC. When the queue empties, `g_ge_done_cv` wakes
any thread blocked in `render_queue_draw_sync`. The finish callback is *not* fired at
queue-drain time — it fires per-list at the FINISH command, as on hardware (firing it again at
drain time was a real double-fire bug, issue #10).

When all game threads exit, the event loop lingers 3 seconds (still draining the queue) so
final frames are flushed before shutdown.

### Present

`ge_present_frame` is reached two ways: a `FramePresent` request from `sceDisplaySetFrameBuf`,
or the auto-present at a display list's END when the list drew PRIMs. Either way it blits the
480x272 FBO to the default framebuffer (`glBlitFramebuffer`, scaled to the current window size,
`GL_NEAREST`) and calls `SDL_GL_SwapWindow`.

Two consequences of how this is implemented:

- The `fb_addr`/`fb_stride`/`fb_format` arguments are accepted and ignored — present never
  reads the guest framebuffer in PSP VRAM. Anything the CPU draws directly into the
  framebuffer (software rendering, `sceGeEdram` writes) is invisible; only GE-rendered FBO
  content is shown. Double-buffer flips via `sceDisplaySetFrameBuf` all present the same FBO.
- Frame pacing is driven by the *guest*, not the renderer: `sceDisplayWaitVblankStart` sleeps
  on the game thread to the next simulated vblank (60 Hz, or the battle frame rate above 60).
  Whether the swap then waits for the display is the Vertical Sync setting
  (`runtime/src/psp_present_sync.cpp`, `PSPRECOMP_VSYNC`): off = Vulkan IMMEDIATE / MAILBOX or
  GL swap interval 0, on = FIFO / swap interval -1 or 1, which on a VRR display lets the refresh
  follow the game. It can change while running: the Vulkan layer rebuilds its swapchain at the
  next swap (the same path as the HDR switch), GL changes the swap interval on the presenting thread.

### Frame replay (Vulkan)

A display list can be recorded instead of drawn (`ge_draw_take_begin` / `_end`, a "take" in the Vulkan layer: `take_*` in
`runtime/src/vk/vkgl_core.cpp`) and then be drawn any number of times, each time at another point between the frame before (t = 0) and this one
(t = 1), without the list and next to no CPU time.

- While a list is recorded, every draw carries two sets of matrices: its own and those of the draw that was the same thing one frame before
  (`ip_apply` in `psp_ge_draw.cpp`; games/dissidia/docs/frame-rate.md "Which draw was which"). The draw's own go into its uniform block, the
  previous ones into a list of blend jobs. A play (`take_play`) runs one compute shader that writes the blended matrices into the uniform
  blocks (`kBlendShader`), a second one for the vertices of effect meshes (`kVtxShader`), and submits the recorded command buffer again.
- An image that the recording reads first and draws into later (a feedback pass, the displayed buffer itself) is copied before the first play and put
  back before every other one, so all plays start alike.
- Two recordings may wait for their turn when the computer is busy, and the game draws into two buffers in turn: the buffer being shown is then
  already part of a later recording. What uses a buffer in the normal way first plays everything recorded into it, so a picture is shown, and read for
  screenshots, between `take_view(id)` and `take_view(0)` (`FrontView`): what that recording drew is used as it is.
- The fighters' triangles for the rays and the fighter mask are indexed parts that stay with the capture workers (`g_rt_parts`, `g_rml_parts`). While a
  list is recorded each part also names its vertices on the frame before (`PspTriPart::was`, `cap_collect`), and `take_parts` hands both to the vertex blend,
  every vertex once. With NT models and ray tracing on a recorded list takes 4.4 ms in a 1v1 and 6.8 in a 3v3 (drawn the usual way: 2.4 and 4.4; desktop).
  `PSPRECOMP_TAKE_FLATTEN_OLD=1` takes the parts apart into separate triangles first (7.2 and 15.5 ms).
- **Is it worth it?** A recorded list still costs more than a drawn one, and no picture can be shown while it is made. Where the replay misses nine
  tenths of its goal, `ReplayGate` (`psp_replay_gate.h`) measures both ways in turn, once two looks in a row missed it (the first seconds of a
  fight are slow while things are still being made; a hitch starts only the running look again). The replay stays only if drawing shows less than 0.87 of its pictures: it
  steps the game at 30 and shows it 40-80 ms later, and one look is off by 10 % and more (58 with and 56 without kept it on for a minute at 60, where drawing
  showed 70-80). Not used in Battery Saver. `PSPRECOMP_REPLAY_GATE_OLD=1` compares only below three quarters and accepts
  up to 15 % fewer pictures (RP6, limited by the graphics chip: 80 with, 91 without, stayed on). It looks again after 30 s (a first off: 5 s), then after twice as long
  each time, and once per hold sooner where the drawing falls under 0.8 of the rate it won with, again once the replay has reached its goal (`PSPRECOMP_REPLAY_GATE_ONCE_OLD=1`: one look, 30 s at once, no sooner) (`[REPLAY] ... with it, ... without`). Not while a frame generation mode
  runs or can take over (there the choice is replay or the generator, games/dissidia/docs/frame-rate.md); while the generator is stepped back or cannot run it
  compares as without it. `PSPRECOMP_REPLAY_GATE=0`: always replay. Measure with that.
- With many big character models recording is too much, so a scene over `PSPRECOMP_TAKE_HEAVY_TRIS` stops the recording until none came for a minute (`tk_note_scene`): each switch
  moves the picture in time, and with NT models just over the limit a fighter out of view for 2 s was enough for two of them (`PSPRECOMP_TAKE_HEAVY_OLD=1`: those 2 s). A stand-in
  drawn for a fighter has bones of its own; it blends from the ones it had on the frame before (`psp_model_lod_prev_bones`).
- **A turn at the last moment** (`ge_draw_set_late_view`): the game may give a motion of view space with every play. A draw with the scene's
  projection gets it between view and projection, one whose vertices are already in clip space gets it as a clip-space matrix, and a 2D mark that follows a
  point of the scene (the lock-on ring) moves with that point; the rest (HUD, menus, full-screen pictures) stays (`take_late`, kinds 1 to 3). It costs a few
  more matrices in the blend shader and no draw. So that something is there to turn into the picture, the game can ask for a wider view when it leaves
  things out: `ge_draw_set_cull_room(aspect, room)` draws a projection with exactly that aspect ratio `room` times as wide, which undoes the widening.
- `ge_draw_take_ok()` says whether the renderer can. It cannot with the global-illumination trial, the debug camera, or the diagnostic drawing modes.
- **The HDR highlight layer** is part of the recording: its noted draws read the uniforms and vertices of the draws they repeat, which are blended already.
  Notes are drawn at the latest where a recording begins or ends (`mirror_run` in `take_begin` / `take_end`), because they point into its memory. Whether
  the shown picture has a layer is kept with its recording (`GeTakeFrame::glow`): `GlowLayer::used` is about the newest one.
  `PSPRECOMP_TAKE_HDR_OLD=1`: no replay with HDR highlights on.
- **FX shader overrides** (`fx_shaders` packs) are part of the recording: `ensure_batch` gives the previous matrices to the program that draws, and
  `psp_fx_begin_batch` blends the override's own matrices, eye position, clock and age. The turn at the last moment leaves their view and eye alone
  (the light stays the game frame's). `PSPRECOMP_TAKE_FXSHADER_OLD=1`: no replay while a pack is on; `PSPRECOMP_FX_SHADER_LOG=2` (GPU timers) also stops it.
- When the graphics card is the brake, one picture is drawn at a time (`psp_replay_run`), so a waiting game frame goes first; else one hitch adds to
  the delay for good (`PSPRECOMP_REPLAY_LIST_WAITS_OLD=1`: up to three in a row, as before).
- **Screen effects and ray tracing** are part of the recording (`psp_screenfx_replays()`). What they derive from the camera (projection and its
  inverse, light and up direction, view matrix and its inverse, lights in view space) is blended with `take_prev_uniform`; its `turn` argument says how the
  turn at the last moment changes the value. The reflection mask and the ray-tracing scene are built from vertices the CPU captured, so while recording
  the frame before is captured too (`g_rml_tris_was`, `g_rml_mesh_was`, `g_rt_tris_was`, `g_rt_fx_tris_was`) and `take_vertices` blends them on the
  card. Each recording has its own acceleration structures (`Take::rt`); a play builds them again after the vertex blend, only when t changed and
  something in the scene moves. One scene per list: a second one ends the recording. `PSPRECOMP_TAKE_FX_OLD=1`: no replay with any of these effects,
  `_SSR_OLD`: not with screen-space reflections, `_RT_OLD`: not with ray tracing.
- **Memory of the vertices**: what the CPU writes for a play lies in the card's memory where the CPU reaches all of it (resizable BAR), the triangles of the
  ray-tracing structures too (`RtAccel::make_buffer`): in main memory the vertex blend wrote them over PCIe, 9.8 ms a picture instead of 0.5 with 260,000
  triangles (RX 7900 GRE; `PSPRECOMP_VK_RT_PLAINMEM_OLD=1`). The CPU must never read them back: a buffer that is too small is followed by a second one, not
  copied (`Take::vsrc_full`, `PSPRECOMP_TAKE_VSRC_COPY_OLD=1`).
- **Frees**: what is freed while a recording may still use it waits for that recording. One that was played and dropped holds nothing any more. Waiting for a whole frame without a free is not enough: with ray tracing on a slow graphics chip every frame has some, and graphics memory fills up once the replay stops (Deck: 8 GB in a minute). `[VKMEM]` prints `held by recordings`; check `sp_replay_rt_free`.
- **Measuring**: `PSPRECOMP_TEST_REPLAY_FLIP=<ms>` turns replay off and on within one fight; compare only that way, with `PSPRECOMP_DYNAMIC_RES=0`. Two runs of
  a fight do not show the same view. `PSPRECOMP_VK_PASSPROF=1`: `take blend` and `take` are the two parts of a play, `take: ...` the passes inside it.
- Grass, leaves, marks, water and what floats in the air have programs of their own. Theirs are blended too: the matrices with `take_prev`, their clocks
  and places with `take_prev_uniform(loc, was, n)` (any float uniform; one that shares its 16 bytes with a whole number is refused and logged). What is
  left out because the camera does not see it (blades, stage pieces) is tested against both cameras, with room for the late turn (`kTkSeen`).
- `psp_replay.cpp` decides which recording is shown when: for each refresh of the display (`DwmGetCompositionTimingInfo` on Windows, else a clock
  corrected by the swap chain) it picks the recording and t. The same recording at the same t is not drawn again. A window nobody sees gets one
  picture per game frame. The settings menu, the performance overlay and toasts draw over the last picture as usual.
- **Check**: `PSPRECOMP_TAKE_CHECK=<n>` draws every n-th list both ways and compares the pictures (`[TAKECHK]`: mean and worst difference, share of pixels
  off by more than 8). `_PLAYS=<k>`: compare after k plays; `_T=<0..1>`: at this t; `_ALL=1`: a line for each list; `_SELF=1`: both times the usual way, which shows what the check itself makes different; `_DIR=<folder>`: writes the pictures
  that differ. `PSPRECOMP_TAKE_LOG=<n>` prints what the first n recordings hold. `PSPRECOMP_TAKES=0`: no recordings.
- The recordings' uniform blocks, vertices and uploads are kept for the next ones and freed after 600 frames without a recording (a menu after a fight).

### Graphics memory (Vulkan)

- The layer takes memory from the driver in blocks of 64 MB (`PSPRECOMP_VK_BLOCK_MB`) through the VMA library; an image or buffer above half a block gets
  memory of its own. What is reserved and not in use is usually about a block per kind of memory, and for some seconds the one taken ahead.
- VMA gives an empty block back at once. `mem_allocate` / `mem_free` in `runtime/src/vk/psp_vk_context.cpp` stand between it and the driver: a block that is
  given back waits five seconds and is handed out again when one is wanted, because a call to the driver can hold up a frame. Blocks that are not
  wanted go back one per frame, or all at once when the driver has no memory left.
- A thread makes these calls (`mem_job`), one at a time. `Context::memory_ahead` looks at the blocks every 32 frames: when the largest gap of a kind of
  memory is below a quarter of a block and more is in use than before, the thread takes the next block. It waits until it is wanted, or until that memory has
  not grown for 20 seconds. The render thread still takes the first, smaller blocks of each kind (8, 16 and 32 MB), the memory of large images, and the blocks
  of heaps up to 1 GB. `PSPRECOMP_VK_BLOCK_AHEAD=0`, or blocks above 64 MB: no thread, none is taken ahead.
- The window's depth image is made when something first tests, clears or copies depth in framebuffer 0; showing pictures needs none. The copy of a render
  target for draws that read what they draw into (`snapshot_of`) is freed after 600 frames without such a draw.
- The name of a texture is never used again. The table of names (`TexTable` in `runtime/src/vk/vkgl_internal.h`) is in pieces of 1024, and a piece whose textures
  are all gone is freed: a tag fight uses up thousands of names a minute.
- `[VKMEM]` in the log, every 600 frames: memory in use and reserved, the number of objects, then the render thread's calls to the driver since the last line
  (count, time, longest), the blocks the thread took ahead, and the memory that waits to be used again. The `[MEM]` lines show the same sums as `vulkan` and
  `vulkan reserved`.

### Present-time post-processing

`runtime/src/psp_post.cpp` replaces the final `glBlitFramebuffer` in `present_blit` when any effect is on. It draws the shown
render target's colour texture through one fragment shader into the window rectangle, so the game's own glow and blur chain is
never touched and the effects work at every render scale. All three effects are Settings > Effects rows and are saved:

| Setting | Env | Values |
|---|---|---|
| Anti-Aliasing | `PSPRECOMP_POST_AA` | 0 off, 1 FXAA (compact edge-directed blend, 2 texels along the edge; `PSPRECOMP_FXAA_OLD=1`: 8, which broke up small text) |
| Sharpening | `PSPRECOMP_SHARPEN` | 0 off, 1..4 (contrast-adaptive sharpening, after AMD CAS) |
| Upscale Filter | `PSPRECOMP_UPSCALE` | `bilinear` (as before), `sharp` (sharp bilinear), `bicubic` (Catmull-Rom) |

`PSPRECOMP_POST_AA=2` selects SMAA 1x ('high' preset) instead of FXAA: three passes at render-target resolution (luma edge detection,
blend-weight calculation with the area / search lookup textures, neighbourhood blending) that run before the upscale / sharpen pass.
The reference shaders and lookup tables (MIT licence) are embedded by `tools/gen_smaa.py` into `runtime/src/psp_smaa_data.cpp`.
Unlike FXAA it leaves flat areas, textures and text untouched. A failed shader build falls back to FXAA.

Ray-traced shadow softness (`PSPRECOMP_RT_SOFT`, Settings > Effects > Ray Tracing > Shadow Softness, saved as `rt_soft`): levels 0..4 = Sharp, Firm
(default), Normal, Soft, Very Soft, i.e. a light-disc half-angle of 0.012, 0.025, 0.04, 0.075, 0.12 over which Medium / High spread their
rays. `PSPRECOMP_RT_SOFT=<float>` sets the angle directly until a level is chosen in the menu.

Effect reflections (`PSPRECOMP_RT_REFL_FX=0/1`, Settings > Effects > Ray Tracing > Effect Reflections, saved as `rt_refl_fx`, On by default):
spells, beams and other blended effects in the ray-traced reflection (docs/VULKAN_PORT.md). Used with Ray-Traced Reflections Medium or High
(Low reflects solid geometry only; the row is greyed out there). Off skips both the effects capture and the effect rays. Cost badge High: the cost grows with the effects on screen (RP6 Medium: ~84.6 fps in a plain fight, ~67-72 while casting every 3 s), and the help warns that it can lag when many effects happen at once.

An exact integer-scale (nearest) present keeps its hard pixels: the upscale filter does not apply there, FXAA and sharpening still do.
If the shader fails to build, the plain blit is used. The pass resets the cached GL state afterwards (`glc::invalidate`).

The passes make their textures at the first use and only those they read: FSR's picture between its two passes only when it also
sharpens, the scene copy of the final pass only with HDR output, the reflectivity masks of the screen-space effects (four full-size
textures) only for reflections and contact shadows. What has not been used for 240 presents is deleted again (`psp_post_idle`,
`psp_screenfx_idle`, `effects_idle` in psp_ge_draw.cpp), so an effect that is switched off costs no graphics memory.

### Colour grade and HDR output

A second, final pass (`psp_post_final`, same file) runs once per present, after the HUD, menus and overlays, over the whole
window. It first needs a copy of the finished window and, with HDR output, one of the scene taken before the overlays
(`psp_post_scene_snapshot`), and writes the result back into the default framebuffer. It runs only when a grade is set or an HDR swapchain is live.

| Setting | Env | Values |
|---|---|---|
| Brightness | `PSPRECOMP_BRIGHTNESS` | 50..150 %, gamma on the midtones, 100 = unchanged |
| Contrast | `PSPRECOMP_CONTRAST` | 50..150 %, 100 = unchanged |
| Saturation | `PSPRECOMP_SATURATION` | 0..200 %, 100 = unchanged |
| HDR Output | `PSPRECOMP_HDR` | 0 / 1; unset (nothing saved) = automatic, on when an HDR display is detected (below). Vulkan renderer only, and only when the surface offers an HDR format |
| HDR Highlights | `PSPRECOMP_HDR_BOOST` | 0 off, 1 low (default), 2 medium, 3 high |
| HDR Peak Brightness | `PSPRECOMP_HDR_PEAK` | 400..4000 nits; 0 / unset = Auto: the display's own peak, 1000 if it reports none (below) |
| HDR Paper White | `PSPRECOMP_HDR_PAPER` | 80..1000 nits; 0 / unset = Auto: the system's own white, 203 (BT.2408 reference white) if it does not say (below) |
| (debug) | `PSPRECOMP_HDR_FORMAT=hdr10` | prefer HDR10 over scRGB when the surface offers both |
| (test) | `PSPRECOMP_VK_TEST_HDR` | 1 scRGB, 2 HDR10, 3 panel headroom: run the HDR path on an SDR swapchain. The `REC` / `rec` captures then also write the float picture (`.f32`) |
| (test) | `PSPRECOMP_HDR_STATS=1` | `[HDRSTATS]` every 15 presents: brightest value and pixels above 1.0 in the highlight layer (the read back stalls frames) |

HDR: the picture itself is the SDR one at paper white (smooth areas are debanded: `deband` in `psp_post.cpp`, at most about one 8-bit step, off with `PSPRECOMP_HDR_DEBAND=0`). Only the light of glowing effects rises above it. This matters
because the PSP clips every blend at white and its effects are built on that: Meltdown and Holy stack additive sprites far past 1.0 and
then blend soft smoke over the clipped white. Rendering the scene in fp16 without the clip changes those pictures (the smoke uncovers
colours that the white hid, white cores turn orange or blue, soft text edges show halos). Guessing highlights from the finished picture
does not work either: white text and logos look just like sparks.

**Highlight layer** (`GlowLayer` in `psp_ge_draw.cpp`, only while an HDR swapchain is live and HDR Highlights is not off). An fp16 layer per
main target, sharing its depth, holds how much light the effects piled up. Additive 3D draws (destination factor ONE, or a constant of
at least 0.5) add to it; every later draw multiplies it by its own destination factor, so smoke dims it and an opaque draw hides it.
Through-mode (2D) draws never add light, so text, menus and logos cannot rise above paper white. Draws before the first additive one of a
picture are skipped. The layer restarts at the target's colour clear. The draws are not issued twice on the spot: `vkgl::mirror_to` notes them and `vkgl::mirror_flush`
draws them all in one render pass, before the depth buffer they are tested against is cleared, at `glFinish`, or when the picture is shown. Draws that write
depth are not noted: the light is tested against the finished depth buffer, so what they cover is gone already (the exceptions are light drawn without a depth
test and light already replayed). "Opaque" cannot be told from the blend state, because the game draws its opaque models with alpha blending on.
Cost on the Retroid Pocket 6 in a battle with effects, HDR off = 109 fps: 72 when every later draw was noted, 89 without the depth writers, 100 with
the layer in R11G11B10F instead of RGBA16F (Android only; PC keeps the finer format).

**Stage pieces.** Lamps, crystals and the like are drawn opaque and would stay at paper white. The pieces in `builtin_shines` (`psp_screenfx.cpp`; texture hash + vertex
format, 1..4 times their own light) add to the highlight layer as well. `shine <hash> <vertex format> <0..4>` lines in `stage_lights.txt` replace a stage's
built-in ones, live. Only depth-tested 3D pieces count. The list and how it was found: `games/dissidia/docs/stage-light-sources.md`. 2D draws cover the layer without a depth test:
a later HUD quad writes nearer depth where it is transparent, which left the portrait uncovered.

**Final pass** (`lift` in `psp_post.cpp`). `amt = strength x smoothstep(0.45, 1, brightest SDR channel) x (1 - exp(-2.5 x max(light - 0.6, 0)))`, strength 0 /
0.35 / 0.65 / 1 for HDR Highlights off / low / medium / high, `light` = the layer's brightest channel. The pixel is multiplied by `1 + (peak / paper - 1) x amt`, and on the
way it leans towards the light's own hue by `amt x min(peak / paper - 1, 1) x exp(-1.2 x max(light - 1, 0))` (each channel may only go down to the hue's value). So a fire or an Ultima ring glows in its
colour, a white-hot core (light far above 1) keeps the hue SDR shows, and a display without headroom shows the SDR picture. Light below 0.6 is
ignored: stages draw faint additive passes over floors and skies at 0.36 to 0.5, and counting them left white specks on the floor. A pixel the overlays changed (HUD, menus, dialogs) differs from the scene snapshot and stays at paper white.
Screenshots (the mark button, break screenshots, the `S` capture) hold the SDR picture from before the HDR output, so an HDR fault never shows in one: use the `.f32` captures.

**Metadata.** With `VK_EXT_hdr_metadata`, scRGB and HDR10 swapchains tell the display the peak and paper white in use (`Context::set_hdr_metadata`, sent again when either
changes), so a TV need not dim the picture for light the game never sends.

**One set per display.** Paper white, peak, highlights and colour are saved as `hdr_paper@<display>=...` (`psp_hdr_store.h`, `hdr_display_tick` in `psp_settings.cpp`). The name comes from SDL, under gamescope from the
screen's EDID (a docked Deck). Values without a display (older files) go to the first HDR display seen; others start with the launch options or the defaults. HDR Output is one setting for all. Android and unnamed displays use the
plain keys. `PSPRECOMP_HDR_TEST_DISPLAY=<file>` takes the name from a file.

**Panel headroom (encoding 3, Android).** Android raises the screen's brightness for HDR windows only on some phones. On a panel that reports an HDR
peak below 600 nits (Retroid Pocket 6: 420) an scRGB window is only dimmer and duller. There the swapchain stays SDR (10 bits when offered), the game window asks for full brightness
(`org.psprecomp.game.Backlight`, `WindowManager.LayoutParams.screenBrightness`), and the final pass draws ordinary white at the brightness the user has set (read once a second,
so the system slider keeps working), which leaves the rest for highlights: about 4.5x at 22%. At full user brightness there is no headroom and the picture equals SDR. The scaling is a pure 2.2 power, so
tones keep their look, and HDR Colour is off (the panel's own colour mode applies). The user's setting is never written; Android drops the window's value when the
game is not in front.

**Automatic default** (`hdr_display`, `src/vk/psp_hdr_display.cpp`). An offered HDR format is not enough: Mesa lists them on SDR displays too. Wayland:
an output's image description (`wp_color_management_v1`) has the PQ or HLG curve, or a peak of at least 4x its reference white. gamescope: the offered format is enough, its Vulkan layer lists them only while its
output is in HDR, and its root window property `GAMESCOPE_HDR_OUTPUT_FEEDBACK` says when that ends. Windows: a DXGI output is in the `G2084_P2020` colour space. Any HDR monitor of the desktop counts, not only the one the game opens on.
Android: the display reports an HDR peak (panel headroom included). `[VK] display: ...` in the log says what was found. A saved On or Off always wins.

**Display changes while playing** (docking a Deck, HDR switched in the system settings). `hdr_display_now` starts a thread that asks again every 2 s. When HDR mode went on or off, the
swapchain is rebuilt at the next present, and once more 2 s later in case the driver's format list lags; a new peak or white applies without a rebuild. On Windows the outputs are
enumerated again only when the DXGI factory is out of date (enumerating wakes a sleeping second graphics card). Not on Android, where the display is read when the window is made.

**Peak brightness (Auto)** comes from the same place: DXGI's `MaxLuminance`, Android's HDR peak, Wayland's `target_luminance`. GNOME sends 10000 there (the end of the PQ curve, no
information) and gamescope sends nothing, so on Linux the monitor's EDID (`/sys/class/drm/*/edid`, HDR static metadata) is the fallback, for gamescope its corrected copy
(`GAMESCOPE_PATCHED_EDID_FILE`: the Deck OLED's own EDID says 604 nits, the copy 1015). Too high a value makes the display clip the highlights flat; with several HDR displays the lowest counts.
In panel headroom mode the setting does not apply: highlights end at the panel's maximum, `1 / panel` times ordinary white, at most 5x.

**Paper white (Auto).** Windows: the "SDR content brightness" of the display. gamescope: the root window property `GAMESCOPE_SDR_ON_HDR_CONTENT_BRIGHTNESS`, a float's bits, on its first X
server (`:0`; games run on `:1`). Other Wayland desktops scale a game's 203 nits to their own white themselves, so 203 is sent, and the display's peak is converted the same way
(`peak x 203 / reference white`). Android: 203 = the brightness the user has set.

**Test picture.** Settings > Image > HDR shows one below its rows while HDR is live (`psp_hdr_set_test`, drawn by the final pass): a paper-white sheet, a patch far above any display's maximum
with a diamond at the peak setting (it vanishes once the setting reaches what the display can show), and two sample glows that go through the same `lift` as the game's effects.

The Vulkan swapchain asks for
`R16G16B16A16_SFLOAT` + `EXTENDED_SRGB_LINEAR` (scRGB, 1.0 = 80 nits) first and `A2B10G10R10` + `HDR10_ST2084` (PQ, encoded in the
shader) second; the default framebuffer becomes fp16 while HDR is live. Toggling the row rebuilds the swapchain at the next present.
HDR needs the system's HDR mode on and a compositor that exposes it (Windows, Wayland compositors with HDR, gamescope, Android
panels); X11 offers none, and the row then reads Unavailable with the reason. SDL2 tries X11 before Wayland, so on a Wayland
desktop with X authorization (any session started from the desktop) the game opened through XWayland and never saw an HDR format.
With the Vulkan renderer `psp_runtime_init_sdl` therefore sets `SDL_HINT_VIDEODRIVER=wayland,x11` when `WAYLAND_DISPLAY` is set,
unless the user set `SDL_VIDEODRIVER` or the game runs under gamescope (which shows only X11 windows).

### Anisotropic filtering

`PSPRECOMP_ANISO=1|2|4|8|16` (Settings > Graphics > Anisotropic Filtering, saved as `aniso`; default off). Above 1, game textures
are uploaded with a generated mip chain (`psp_ge_texture.cpp`, cache-miss uploads only; movies and render targets are not
touched), textures the game samples with linear minification use `GL_LINEAR_MIPMAP_LINEAR`, and `GL_TEXTURE_MAX_ANISOTROPY_EXT`
is set (clamped to the driver limit; drivers without the extension keep 1). Textures the game samples with nearest stay nearest.
Texture-pack replacements get mips too. Changing the level reloads the texture cache on the render thread at the next bind.

## What Is Not Implemented

Honest inventory of GE features the interpreter accepts but does not execute, with the
consequence of each. "Tracked" means the register value is stored in `GeState`.

| Feature | Status | Consequence |
|---------|--------|-------------|
| SIGNAL behaviors 0x13–0x18 (relative/offset jump/call/ret) | fall through to the user-callback path | a game using them would corrupt list flow |
| SIGNAL suspend/continue semantics (0x01–0x03) | treated as plain callback signals | no list pause/resume semantics |
| Lighting (all `LIGHT*` commands, light enables, `LIGHTMODE`) | ignored | vertex colors pass through unlit; lit 3D scenes will look wrong |
| Texture matrix (`TGENMATRIX*`, `TEXMAPMODE`, `TEXSHADELS`) | matrix stored, never applied | UV generation modes (env mapping etc.) render with raw UVs |
| Bone matrices / skinning, morph weights | weights skipped in vertex decode (stride only) | skinned meshes render in bind pose at best |
| Bezier/spline patches (`BEZIER`, `SPLINE`, `PATCH*`) | ignored | curved-surface geometry never drawn |
| Block transfers (`TRANSFERSTART` + src/dst regs) | ignored | GE-side memory copies (e.g. VRAM uploads, image blits) silently do nothing |
| `BJUMP` (bounding-box conditional jump) | never jumps | conservative: everything is processed, minor overdraw |
| `bufw != width` textures | `bufw` parsed then unused; rows assumed contiguous at `width` | textures whose buffer stride differs from their width decode sheared |
| CLUT shift/mask/start, CLUT16/CLUT32, DXT1/3/5 | shift/mask/start parsed and discarded; formats render magenta | palette index remapping breaks; unsupported formats are visually loud |
| Mipmaps (levels 1–7) | only `TEXADDR0`/`TEXSIZE0` used | no minification chain; just level 0 with NEAREST |
| `TEXFILTER` / `TEXWRAP` | tracked, sampler fixed at NEAREST + CLAMP_TO_EDGE | no bilinear filtering, no UV repeat/mirror |
| Stencil (`STENCILTEST`/`STENCILOP`) | tracked, no GL stencil calls | stencil-masked effects missing; FBO has no stencil attachment |
| Scissor / region / screen offset | tracked, never applied | draws are never clipped to sub-rectangles |
| Viewport registers (transform mode) | **applied** — scale/offset → `glViewport`, Z scale/center → `glDepthRange` (`ge_compute_viewport_depth`, issue #23) | transformed geometry lands at the correct screen position and depth; through-mode 2D still uses the baked full-screen NDC mapping |
| Color test, logic op, dither, `MASKRGB`/`MASKALPHA` | ignored | corresponding per-fragment effects missing |
| `MINZ`/`MAXZ` (depth-range clamp) | stored; active depth range derived from viewport Z (PPSSPP non-accurate-depth path) | per-fragment depth clamp not applied |
| Fog (`FOG1`/`FOG2` ignored; color stored) | no shader fog | fogged scenes render unfogged |
| `DOUBLE*` blend factors, `ABSDIFF` blend op, FIXB blend constant | approximated (see raster table) | subtle blending differences vs. hardware |
| Clear-mode rectangle extent | full-buffer `glClear` | partial clears clear the whole screen |
| `sceGeGetCmd` | returns 0 | games introspecting GE state get nothing |
| `sceGeListEnQueueHead` priority, per-list `sceGeListSync` | mapped to plain enqueue / all-lists sync | ordering/sync fidelity reduced; safe for single-producer use |

## Debugging Hooks

All GE debug switches are environment variables read at startup; diagnostics go to stderr.

| Hook | Effect |
|------|--------|
| `PSPRECOMP_GE_TRACE=1` | Per-command trace from the interpreter: `[GE:0xPC] cmd=0xNN data=0xNNNNNN`, plus SIGNAL/CALL/RET/END/stall events. Very verbose. |
| `PSPRECOMP_SCREENSHOT=/path.tga` | Writes one TGA of the FBO at the first present after any PRIM (including clear-mode) has been drawn. Without it, a final `frame.tga` is auto-captured at shutdown if anything was drawn. |
| `PSPRECOMP_GE_TEST=1` / `PSPRECOMP_GE_TEST_ONLY=1` | Runs the synthetic renderer self-test (`psp_ge_test.cpp`) after GL init; `_ONLY` captures the test frame and exits before the game thread starts — verifies the GL side independently of game asset loading. |
| `PSPRECOMP_GEOM_SELFTEST=1` | Injects one synthetic non-sprite draw through the PRIM counters, proving the GRAPHICS/NO-GRAPHICS verdict logic is not a constant-false oracle. |

Always-on instrumentation in `ge_draw_prim` / `psp_ge.cpp` (no env var needed):

- `[DRAW_PRIM]` — rate-limited per-draw log (first 50, every 25th, first 5 non-clear).
- `[GE_GEOM_HEARTBEAT]` — every 256 PRIMs, a flushed tally of real (non-sprite, non-clear) vs.
  sprite vs. clear draws; survives kills and hangs, unlike atexit output.
- `[GE_GEOM_REAL_DRAW]` — printed once at the first real geometry draw.
- `[GE_SUMMARY]` / `[GE_PRIM_DETAIL]` / `[GE_GEOM_VERDICT]` — atexit totals: lists processed,
  PRIMs by (type, clear) bucket, and a one-line GRAPHICS/NO-GRAPHICS verdict consumed by the
  verification harness.

For live inspection of display-list memory and GE-adjacent guest structures, the runtime's TCP
debug socket on port 9999 (live memory inspection) works while the game runs; PPSSPP serves as the
behavioral oracle for diffing (see README, Verification Methodology).

## Screen-space effects (SSAO, contact shadows, reflections)

`runtime/src/psp_screenfx.cpp`, settings rows Ambient Occlusion / Contact Shadows / Reflections (Off / Low / Medium / High = 0-3; env
`PSPRECOMP_SSAO`, `PSPRECOMP_CONTACT_SHADOWS`, `PSPRECOMP_SSR`; debug socket `FX <ssao> <contact> <ssr>`). All off by default.

They run on the finished 3D scene of a displayed buffer, not on the presented picture: by present time the depth buffer
holds only the game's glow / HUD passes (all ~0). `fx_track` in `psp_ge_draw.cpp` counts depth-writing 3D draws per target
and, at the first through-mode draw that follows a run of them (the glow downsample, then the HUD), copies the depth and
runs the passes. The glow chain and HUD are drawn afterwards, so neither is darkened or reflected. Widescreen works: the
game rescales clip x outside the projection matrix (`draw_wide_x`), so the effects take the projection with that same
scale applied to row 0.

Passes (cost is what matters on a handheld: the first version, full resolution, took the RP6 from 120 to 55 fps):
1. half resolution: one pass computes AO + contact shadow (RG) and the reflection (premultiplied RGBA, MRT);
   With ray tracing at Low (the higher of the two levels) passes 1 and 2 run at a third instead (`fx_div()`, 26 Dec): Deck, 1440x816, ray pass 2.95 -> 1.75 ms, 82-84 ->
   86-89 pictures/s at a 90 limit; RP6, 960x544, 4.2 -> 2.1 ms, 78-103 -> 104-116 pictures/s at a 120 limit; 0.1-1.4 % of the pixels change by more than 8 of 255, at edges. `PSPRECOMP_RT_LOW_SIZE_OLD=1`: half;
2. half resolution: depth-aware blur of the AO / shadow in two directions (5 taps each);
3. full resolution: AO * (1 - shadow) multiplied into the scene (2x2 depth-weighted upsample, so nothing bleeds across a
   silhouette), then the reflection blended over the result, so a shadow darkens the floor but not the reflection in it.
RGB only: the buffer's alpha is the GE stencil. Samples per effect scale with the level (AO 5/8/12, shadow 6/10/14,
reflection 10/16/22 steps). `PSPRECOMP_FX_DEBUG=1` logs the GPU time (desktop) and per-pass timestamps.

- View-space positions come from the inverse of the PSP projection matrix and the draw's `glDepthRange` (the depth is
  non-linear and 16-bit). The projection / view pair is the one most depth-writing draws used (majority vote): the last
  draw's can belong to a character or effect with a matrix of its own, which made the light direction, and so the shadows,
  follow the player.
- The sky dome is real geometry (~250 units away on the stages tried): everything beyond `PSPRECOMP_FX_SKY_DIST` (150) is
  background. Effects fade out between `PSPRECOMP_FX_FADE_START` (30) and `_END` (70) view units: the 16-bit depth is too
  coarse there and AO / shadows hallucinate occluders (a distant backdrop wall went black without the fade).
- Contact shadows: ray length `PSPRECOMP_CONTACT_LEN` view units (2.5, a fighter is about 2.4 tall), `PSPRECOMP_CONTACT_THICK`
  (0.5); the light is mostly overhead in world space (`PSPRECOMP_LIGHT_X/Y/Z`, default 0.4 / 1 / 0.3; the game's own lights
  are not read) and only lights surfaces that face it.
- Fighters do not shadow themselves (contact and ray-traced shadows): the low-poly models and their solid hair / fur / fringe cards
  left blotches over faces and bodies. Skinned draws go into the mask list as material byte 1 (`fighter_capture`; a reflective byte is
  always >= 32), so the mask marks visible fighter pixels; there the screen-space march skips samples on fighter pixels and the shadow
  ray passes fighter triangles (low bit of their `rt_tri_col` coverage) within `PSPRECOMP_RT_SELF_LEN`. The stage and objects still
  shadow fighters. `PSPRECOMP_SELF_SHADOW=1` restores the old self-shadowing.
- Which surfaces reflect (issue #2): a per-texture reflectivity table (`psp_refl_table.h`, keyed by texture-pack id, 0..1; a texture
  not listed does not reflect). The game module supplies a built-in list (Dissidia: `games/dissidia/runtime/refl_materials.cpp`,
  134 stage textures: water, ice, crystal, marble, polished tiles, some metal), `reflectivity.txt` in the game folder
  (`<id> <reflectivity>` per line, `#` comments; `PSPRECOMP_REFLECTIVITY` for another path) overrides it and is re-read while the
  game runs. Draw side: a depth-writing 3D draw whose texture is reflective is issued a second time into a per-target mask layer
  (`rml_*` in `psp_ge_draw.cpp`, the effects layer's FBO code: RGBA8 + own depth; colour 0 and alpha = reflectivity through the GE
  shader's alpha override, so alpha-tested texels stay out). Pass side: before pass 1 a resolve (`k_fs_mask`) writes the
  reflectivity into the alpha of the half-resolution colour copy wherever the mask's depth is still the scene's (something
  non-reflective drawn later hides it); pass 1 reads it from `u_color`, which costs no sampler (the Vulkan layer allows 4).
  Reflection strength is reflectivity x Fresnel x distance fade in any orientation, so walls reflect too; the screen-space and
  ray-traced reflections both use it. A material also has a roughness, a metal and a water flag (`<id> <reflectivity> [roughness] [metal] [water]`;
  packed with the reflectivity into the mask byte: 3 + 3 + 1 + 1 bits): roughness damps the grazing-angle Fresnel boost
  (Schlick with roughness), widens the ray-traced lobe (`PSPRECOMP_REFL_ROUGH_JITTER`, 0.12 at roughness 1) and drives a separable,
  depth-aware blur of the reflection layer limited to reflective neighbours (`k_fs_rblur`, `PSPRECOMP_REFL_BLUR` = 10 half-res
  texels at roughness 1 for a 816-line picture, `PSPRECOMP_REFL_BLUR_OFF=1`), so water stays a mirror and polished stone gets a
  soft sheen; a metal tints its reflection by its own colour and reflects more head-on (base 0.5). Built-in roughness: water 0.1,
  glass / crystal 0.05-0.1, ice 0.15, marble 0.3, tiles 0.4, stone / panels 0.45-0.5, metal 0.4-0.55 (metal), wood 0.6. Cost of the
  blur on the RX 7900 GRE: within run-to-run noise of the pass.
  A water material (`[water]` = 1; flowing water is a flat floor with a scrolling ripple pattern) tilts its reflection normal by the
  brightness gradient of the scene's own ripples over a 4-texel span (`PSPRECOMP_REFL_WAVE` 0.8 per unit of gradient, at most
  `PSPRECOMP_REFL_WAVE_MAX` 0.08), so the reflection stretches along the waves and flows with them instead of sitting on the water
  as a still mirror (stage 12, 100 ms apart: mean frame-to-frame change of the reflection layer 0.23 before, ~2-3 after). A larger
  tilt or a 1.5-texel span broke it into a harsh half-resolution speckle. Without a table (another game) the old rule stays: every upward-facing surface.
  `PSPRECOMP_REFL_MASK_DEBUG=1` tints reflective surfaces green by their reflectivity (red: roughness, blue: metal); `PSPRECOMP_REFL_LOG=1` prints each
  surface texture id once (`[REFL] stage <id> texture <id> reflectivity <r>`) to find the one to put in `reflectivity.txt`.
  The screen-space reflection only shows what is on screen.
  Fighters: an HD model with a material map (games/dissidia/docs/character-lighting.md "Metal reflections") puts its
  metal triangles in the mask as reflective metal bytes that also carry the fighter mark (metal and water bits both
  set; `fighter_at` and `mask_material` read the pair as a fighter's metal, never as water).
- A fighter gets no SSAO from fighters (the fighter mask, as for contact shadows): layered hair cards turned black at the outline.
  Character Shadows on Sharp keeps it.
- Tuning: `PSPRECOMP_SSAO_RADIUS` (0.09 of the distance to the camera), `PSPRECOMP_SSR_LEN` (0.6).
  `PSPRECOMP_FX_VIEW` is gone with the single-pass rewrite; use the `FX` socket command to compare.

## Quality presets

Settings > Graphics > Quality: Automatic (default) / Battery Saver / Low / Medium / High / Ultra, saved as `quality`, env `PSPRECOMP_QUALITY`. The table is
`runtime/include/psp_quality.h`, applied by `quality_apply` in `psp_settings.cpp` at the first tick (the graphics device is up then) and when the row changes.

| Row | Battery Saver | Low | Medium | High | Ultra |
|---|---|---|---|---|---|
| Render scale (game and menus), at most what the screen can show | 2x | 2x | 3x | 4x | 6x |
| Anisotropic filtering | 1 | 4 | 4 | 16 | 16 |
| Anti-aliasing | Off | Off | FXAA | SMAA | SMAA |
| Ambient Occlusion, Contact Shadows | Off | Off | Low | High | High |
| Reflections (SSR) | Off | Off | Off | Medium | High |
| Ray-traced shadows and reflections | Off | Off | Off | Medium | High |
| Raised Surfaces, Grass, Trees, Crystals, Hit Marks, Water, Air | Off | Medium | Medium | High | High |
| Battle and menu frame cap | 30 | own, else the screen's rate | same | same | same |

- A row the player set (its key is in settings.ini) or the launch environment sets keeps its value: the Quality row then says "custom".
  Choosing a quality takes the player's values for these rows back. Bloom, soft focus, colours, sharpness, upscaling and HDR are taste and in no preset.
- **The render scale stops at the display** (`psp_quality_scale_cap`): the first step whose picture is at least as large as the screen, so 3x on the Deck, 4x at 1080p, 6x at 1440p, 8x at 4K.
  It follows a change of display within two seconds. A scale the player sets is not limited. Not in a headset.
- **Automatic learns** (`psp_quality_learn`, `auto_tick`). It starts from the hardware (`psp_quality_auto`) and measures every fight of 20 seconds or more: pictures per second, graphics time, how far Dynamic Resolution
  went down. After the fight, never during it, it may move by one preset, and a message says so and why. Down after two fights in a row (one if far off: under 42, or half the render scale) whose slowest tenth is under 60 or the cap, or which ran at under 70 % of the
  render scale; online only if the graphics chip was busy, as a slow opponent holds the game up too. Up after two fights if the next preset would hold the cap (at most 120 counted) with a third to spare; a preset that was too much before needs ten.
  Saved as `auto_level` with the graphics chip and the display's limit; another chip or display starts again. The benchmark's result counts as learned once "Use these" is chosen. No ray tracing on a GPU whose own level is 0. Off with Frame Generation, in a headset and with a settings file of its own
  (`PSPRECOMP_SETTINGS`, tests) unless `PSPRECOMP_TEST_AUTO_LEARN=1`. `[AUTO]` lines.
- **Once after the update** (`auto_once`): the first start with this version sets Quality to Automatic and drops the player's own values for the rows of the table (not the frame caps), with a message if that changed anything.
  The mark is `auto_once=1` in settings.ini. Not with `PSPRECOMP_SETTINGS`, unless `PSPRECOMP_TEST_AUTO_ONCE=1`.
- **In a headset** (`psp_quality_headset`): ray tracing and anti-aliasing know one eye only and are off in every preset; on a standalone headset ambient
  occlusion, contact shadows and reflections too, for its speed. With Automatic the stage effects stay on Low and texture filtering at 1 (everything is drawn twice), with menus at 3x and the fight's render scale by the
  refresh rate: 72 Hz 3x, 80 Hz 2.5x, 90 Hz 2x, 120 Hz 1.5x, and while Space Warp is on (by itself from 90 Hz) 3x up to 90 Hz and 2x above; it follows a change of the rate, of Space Warp and of the view (view 3 has none). A preset picked by hand keeps its own scale. Numbers: [VR.md](VR.md).
- **In split screen** (`psp_quality_split`) Automatic goes a step lower, at most Medium, for two views and to Low for three or four, without ray tracing: every view is
  a picture of its own. From the loading of the battle (`dissidia_split_planned`) until 1.5 s after the fight is left (`PspSplitViews`), so nothing changes during play or between rounds; a preset picked by hand or a row the player set stays. That is where it starts, from the hardware and not from what normal fights taught it: 2, 3 and 4 players each learn and save their own preset (`auto_level_2p`, `_3p`, `_4p`), so neither side changes the other's. Measured only while frame replay shows the pictures, when each holds all views (all views together count as one picture). Graphics time says little about what several views cost, so a preset over the start has to hold 90 % of the goal (the frame cap or the display's rate, at most 120) in the slowest tenth of a fight; else it is taken back after that fight and not tried again. Four players, RTX 4060 Laptop, 144 Hz:
  High 46 pictures/s, High without ray tracing 103, Medium 134, Low 143. `PSPRECOMP_QUALITY_SPLIT=0`: as for one picture.
- Battery Saver has its own frame caps, saved as `battery_fps` and `battery_menu_fps` when the player changes a cap while it is on; without them 30
  (`psp_battery_fps`). On the RP6 a fight at 30 took 2.7 W, at 60 3.3 W (whole device, 25 Dec). `fps` and `menu_fps` stay as they were and apply again when it is left. Automatic never picks it.
- **Calibration, 27 Dec** (the presets and Automatic follow from it). 3v3, all six fighters moving, dynamic resolution off, the presets taking turns inside one fight
  (`PSPRECOMP_TEST_QUALITY_CYCLE`), so they are compared on the same fight. Average fps / slowest second; caps RP6 and Pixel 120, Deck 90, others 240. "Old Medium" had ray tracing on Low.

  | Phantom Train | Low | Medium | Old Medium | High | Ultra |
  |---|---|---|---|---|---|
  | Retroid Pocket 6 | 107 / 87 to 111 / 95 | 90 / 65 to 98 / 84 | 54 / 47 | 24 / 20 | 10 / 8 |
  | Steam Deck | 87 / 77 | 85 / 69 | 70 / 50 | 33 / 16 | 17 / 13 |
  | Pixel 10 Pro Fold, cool | 117 / 115 | 79 / 77 | none | 39 / 38 | 13 / 12 |
  | the same, warm (Medium: 25 times in a row, five minutes) | 59 to 88 | 48 to 80, mostly 50 to 62 | none | 13 to 34 | 8 to 16 |
  | Ryzen 9600X's own graphics (2 cores) | 231 / 188 | 70 / 60 | 65 / 64 | 21 / 21 | 9 |
  | GTX 1660 Super (no ray tracing) | 177 | 139 | none | 124 / 119 | 86 / 83 |
  | RTX 3070 Laptop | 140 / 103 | 114 / 113 | 94 / 78 | 97 / 77 | 91 / 75 |
  | RX 7900 GRE | 240 | 240 | 233 | 229 / 173 | 184 / 158 |

  Order's Sanctuary, Low / Medium: RP6 106 / 107 (slowest 81 / 85), Deck 90 / 90. Fights differ by 10 to 20 fps from run to run; heat adds to it on a phone.
  What each step costs the graphics chip on top of Low (6.4 ms on the RP6, 2.2 on the Deck): filtering 4x, anti-aliasing and all stage effects under 0.6 ms, which is why Low has the first and the last;
  3x 0.7 and 1.9; ambient occlusion with contact shadows on Low about 0.3 and 1.1 (at 3x 2.6 and 2.0); reflections (SSR) 0.8 and 3.8; ray-traced shadows on Low 5.1 and 4.7, reflections 3.5 and 2.1, both 5.7 and 6.4, both on Medium 16 and 7.4.
  So ray tracing is what a shared chip cannot carry in a 3v3. On the RTX 3070 the processor is the limit: Low 160, with ambient occlusion, contact shadows and SMAA 106, with ray tracing on Medium 98, with stage effects on High 128.
- **High and Ultra, one setting at a time** (27 Dec; before "High" had filtering 8, ambient occlusion and contact shadows on Medium, SSR on Low). 3v3 with fighters that stand still, RX 7900 GRE at 8x (four times the pixels
  of 1080p, so that the chip is busy), stage id 0, High = 4.5 ms: ray-traced shadows off -0.9, Low -0.8, **High +1.3**; ray-traced reflections off or Low 0 to +0.3, **High +1.0**; ambient occlusion Low -0.3, High +0.2; contact shadows, SSR
  (with ray-traced reflections on), stage effects on Medium: 0. RTX 3070 Laptop at 10x with its clock held at 1200 MHz, presets by turns: the new High +0.4 ms over the old one, Ultra +0.5 ms. Desktop at 8x: High 2.8 against 2.7 ms, Ultra 3.7. At 1080p a quarter of all that. In the
  pictures (stage ids 0, 1, 12, 17) only ray tracing on or off is plain to see; its Low and High look nearly alike, and Medium and Low lose the reflections and the soft shadows and nothing else. So High has the best of what is nearly free and Ultra adds the ray tracing's last step and SSR High. In a moving 3v3 the fight changes the numbers
  more than any one setting. A graphics card is held back by the processor here (RTX 3070: 3 to 5 ms of graphics time at 80 to 120 fps).
- **Benchmark** (Settings > Graphics > Benchmark, not in a headset). The game starts again, straight into its heaviest scene (`PspGameModule::benchmark_env`; Dissidia: a 3v3 on the Phantom Train with all
  six moving), with saving off (`PSPRECOMP_NO_SAVE`), the FPS counter on, dynamic resolution off and the cap at the most the screen shows. Low to Ultra, twice round, two seconds to settle and four measured each: about 50 seconds. A preset
  under 25 fps in its slowest second ends the round. Opening Settings stops it. Then: the results with the advice (`psp_bench_pick`: the highest preset whose slowest second is 57 or more; `psp_bench_fps`: the next multiple
  of 30 above its average), "Use these" / "Keep mine", then whether to send them (Back = no), then the normal game again. Linux restarts itself; on Windows and Android the player is asked to close the game and open it.
  The start is the saved key `benchmark_start=1`, removed as soon as it is read, so a crash in the benchmark is not repeated. Sent: report kind `benchmark` (device, graphics chip, driver, version, mods, the numbers; no logs, no name),
  kept as one line each by `tools/report_service/report_service.py`, without address and without a GitHub issue; read them with `report_service.py benchmarks`.
  27 Dec, Low / Medium / High / Ultra average fps and advice: RP6 106 / 88 / 19 / - Medium at 90; Deck 99 / 97 / 39 / 13 Medium at 120 (hidden screen of 120 Hz); RTX 3070 Laptop 148 / 141 / 132 / 113 Ultra at 120; that laptop's own Radeon 105 / 59 / 26 / - Low at 120; RX 7900 GRE 239 / 239 / 239 / 214 Ultra at 240.
- **Compare Drivers** (Settings > Drivers, Android). The same fight once per driver, each in a start of its own (the app restarts itself): the phone's own driver, then either the installed ones or also
  the newest build of each maker in the download list (`compare_picks`; Qualcomm's own packages are left out). Vulkan, ray tracing off for all, the player's quality (Low to High) and the one above; about two minutes a driver. Those within 10 % of the best run again in reverse order, because a warm phone is slower.
  Another driver has to beat an earlier one by more than 3 %, the system's first (`compare_best`). A driver that ends the game counts as failed and the next start goes on. The result is shown once at the next normal start: "Use the best" / "Keep mine".
  State: the saved key `driver_compare`; log lines `[DRIVERS]`; nothing is sent.
- **The frame caps, until the player sets them** (`psp_default_fps`, `default_frame_rate_tick`): fights and menus follow the refresh rate of the screen the window is on, as the next multiple of 30 (144 Hz: 150, vertical sync
  does the rest), at most 240. 120 at most with shared graphics; 60 where the rate is unknown or the processor has under four threads. Android: the highest rate the screen offers at its size, since it only goes up when a game asks.
  Another screen (a dock) changes them within two seconds. In a headset fights are uncapped, menus 60. Until 27 Dec: fights unlocked, menus 60.
- Steam Deck, 25 Dec, hidden 1280x800 window, a 1v1 on Crystal Tower whose CPU fighter stood still (`BT_NO_FREEZE` unset: a real fight costs more), with a cap of 90 (Battery Saver: its own 30); the chip's power, not the whole Deck's.

  | Quality | fps | GPU ms at clock | Chip |
  |---|---|---|---|
  | Battery Saver | 30 | 1.29 at 322 MHz | 3.6 W |
  | Low | 89 | 1.54 at 565 MHz | 5.1 W |
  | Medium | 89 | 6.33 at 929 MHz | 7.9 W |
  | High | 79 | 11.52 at 1534 MHz | 14.1 W |

  All stage effects together at 2x scale, as if at 1600 MHz: Low / Medium / High +0.02 / +0.13 / +0.26 ms on Crystal Tower, nothing measurable on Order's Sanctuary.
- Steam Deck, Medium with ray-traced shadows and reflections on Low (Automatic until 27 Dec). 26 Dec, 1v1 in motion, that setup, cap 90, all 18 stages, 15 s each (three stages twice):
  82 fps on average. Under 75: Ultimecia's Castle 68, Phantom Train 61 and 68 (lowest 5 s: 55). Low with the same ray tracing, six stages: 80 on average there, Phantom Train 85.
  3v3 is the worst case and slower: Phantom Train 50 on Medium, 54 on Low; Order's Sanctuary 69 and 67.
- `battle_test.py` turns ray tracing off unless a test asks for it (`PSPRECOMP_VK_RT=1`, `PSPRECOMP_VK_RT_REFL=1`); a player with an RTX or RX 6000 card or newer has it on with Automatic: ask for it when a table should show what players get.
- Steam Deck, 3v3 in motion (five fighters played by the computer, the player's stands), all 18 stages, cap 90, 15 s each, **without ray tracing**:

  | Quality | Average fps | Slowest 5 s | Stages at 80+ | Stages at 60+ | GPU ms | Render list, CPU ms | Chip |
  |---|---|---|---|---|---|---|---|
  | Low | 86 | 64 (Phantom Train) | 17 | 18 | 2.1 | 8.9 | 9.3 W |
  | Medium | 81 | 60 (Crystal World) | 12 | 18 | 6.1 | 10.2 | 11.9 W |

  One run can be 10 fps off, the fighters move: Phantom Train on Medium gave 57 to 77 over 14 runs. Repeat a stage before trusting its number.
  These tables are from before stage pieces that stand still shared their blending (`games/dissidia/docs/frame-rate.md`, "Drawing the frames between"). Phantom Train, Medium, 3v3, old and new taking turns, five
  runs each, the middle one: 68 -> 73 fps without ray tracing, 51 -> 53 with it. The steadier number is the render list's time (`PSPRECOMP_PROF=1`), for 4,000 draws: 12.8 -> 11.7 ms, with ray tracing 14.5 -> 11.9.
  With the frame replay (the game at 30, the graphics chip draws the pictures between), Phantom Train, Medium, cap 90, before and after taking turns, three runs each, the middle one:

  | | Pictures/s | GPU ms | Chip |
  |---|---|---|---|
  | 1v1 | 89 -> 90 (the cap) | 7.5 -> 8.1 | 10.7 -> 8.3 W |
  | 1v1, ray tracing Low | 73 -> 75 | 12.4 -> 13.3 | 14.8 -> 13.7 W |
  | 3v3 | 72 -> 88 | 7.3 -> 8.0 | 12.4 -> 8.4 W |
  | 3v3, ray tracing Low | 57 -> 52 | 15.6 -> 18.6 | 14.0 -> 12.0 W |

  With the replay the graphics chip is the limit when ray tracing is on, no longer the processor.
  Retroid Pocket 6 (Adreno 740, Turnip), Phantom Train, Automatic (Low with ray tracing Low), 2x, cap 120, four runs each, without the replay: 1v1 63 to 68 fps, 3v3 48 to 50. The graphics chip is
  the limit there (98 % busy at 680 MHz).

  The processor is the limit, not the graphics chip: the thread that prepares the picture. Medium makes that work longer. On the PC (Crystal Tower, 3v3 standing still, noisy, other
  programs running) all stage effects off saved about 1.7 of 7.1 ms of it; one at a time Raised Surfaces 0.7, Grass 0.35, Trees 0.3.
  Keeping the triangle numbers on the card and remembering draws without a shape (`StageMeshes::find`) took that scene from 6.7 to 7.0 down to about 5.8 ms
  (about 5.4 with all stage effects off), and Medium on the Deck from 68 to 76 fps on average; the clock (below) took it to 81.
- **The processor's clock.** The render thread slept a little between two jobs, many times a frame. The Deck then took it for lightly loaded and kept its clock near 2.2 GHz
  while the fight ran at 55 fps. `PspStayAwake` (`psp_frame_hint.h`): after two seconds under 95 % of the frame cap in a fight, the thread waits awake
  (`g_render_awake_until`, `psp_render_queue.cpp`) until that fight ends, and the clock goes to 3.2 GHz and more. Phantom Train, 3v3 on Medium without ray tracing: 53 -> about 65 fps, chip 6.5 -> 11 W.
  Not while the frame replay shows the pictures: one slow moment at the start of a fight had the thread wait awake to its end. Steam Deck, 3v3, 90 pictures/s, stage effects at the preset, screen effects off,
  same fight: 8.4 -> 5.3 W, no late frames; a game frame is on the screen about 9 ms later (delay 16 -> 25 ms), the clock is lower.
  Only where graphics and processor share a chip, with 4 threads or more, and not in Battery Saver. Android has its own version (`PSPRECOMP_ADPF`).
- Automatic takes the lowest of three classes (`psp_quality_auto`). Graphics that share the memory with the processor, phones too: Medium with ray query, which stands for a recent chip (Steam Deck, RP6 with the Turnip driver,
  Ryzen with RDNA 2 or newer), Low without it (Pixel 10, Vega, a phone maker's driver that leaves it out) and under OpenGL (the card is not known there); a graphics card by its memory, under 2.5 GB Low, under 5.5 GB Medium, else High. Processor: under 4 threads Low,
  under 6 Medium. Memory: under 6 GB Low, under 11 GB Medium. Never Ultra. Ray tracing keeps its own rule (`psp_rt_level_for`): off on shared graphics, Medium on a card, High from 9.5 GB.
  The log says what it saw: `[SETTINGS] hardware: ...` and `[SETTINGS] quality Automatic -> High: ...`.
- RP6, Crystal Tower, 120 fps cap, whole device on battery (25 Dec): Low 119 fps at 5.2 W, Automatic (Low + ray tracing Low) 117 at 6.8, Medium 93 at 7.3,
  High 46 at 6.5, Ultra 19 at 5.9. Low capped at 60: 3.4 W.
- Each stage effect has its own row, with Off, under Effects > Advanced.
- A new row: one line in `k_quality_rows`, its setter in `quality_apply`.
- The test tools write `quality=low` into the settings they start the game with, so that a picture or a timing does not depend on the machine.

## Surface relief

Settings row Raised Surfaces (Effects > Advanced), Off / Low / Medium / High = 0-3, saved as `relief`, env `PSPRECOMP_RELIEF`. Without
a saved value it follows Quality.

- A stage draw (the stage itself or a moving prop, vertex types 0x11A and 0x99) whose texture has a height map is drawn with its own program (`runtime/src/psp_relief.cpp`): the view ray is
  followed into the surface (parallax occlusion mapping, 0.1 world units deep; a rule may ask for up to 3 times that) and the slope is lit. Low takes 5
  steps, Medium 8-16 and 3 shadow steps, High 10-24 and 5 shadow steps; the effect fades out by 20 (Low) or 40 units.
- **It never writes depth.** A sunk wall with its own depth lets whatever is just behind it show through. So ray tracing
  and ambient occlusion still see flat walls.
- A picture that does not repeat (`psp_relief_repeats`) keeps the ray inside it; else a dark line shows at its edge.
- Seams: where a picture stops on a wall (or is mirrored) the neighbour is shifted differently and a line shows. An `ends` line per texture
  says where that is (1/512 of the texture, with the margin in x and y); in the margin the shift goes down to nothing, the light on the shape stays.
  The game module's `ends` were measured on the stage models: borders between two triangles in one plane whose picture does not go on.
  Only the cast shadow is left out there, since the neighbour's shadow is not known. A wall painted over several textures (Pandaemonium's crystal
  cells) needs `raised <depth> <low> <high>`: one brightness scale for all its tiles, or their heights differ where they meet.
- A see-through draw (blended, alpha under 0.6: glass, light) stays as painted; a wall the game fades out flattens on the way.
- The height map is made from the texture when it loads (`psp_relief_height.cpp`), on a thread, one after the other (0.05 to 0.2 s each; flat until then), by a rule per texture id: flat slabs with
  joints (`grid`, `rects`), narrow lines cut in (`joints`), bright parts standing out (`raised`), both (`framed`: brick
  between pillars), craters (`bowls`), machined metal and carved blocks (`plates`), a grate (`bars`). No rule = flat. The game
  module supplies the rules (`psp_relief_set_builtin`; `games/dissidia/runtime/relief_materials.cpp`).
- `plates` cuts the picture into patches of one colour; each patch is flat, the darker the deeper, so cloudy paint does not turn into bumps. The main
  face is the painted level. `r g b level` puts every patch of that tint (its share of each colour, half to nearly twice as bright) at one level: the
  red panels of a floor all lie 0.3 up, a dark inlay is flush.
- `joints`, `raised`, `framed` and `plates` smooth the picture along its own lines first, so that a straight edge comes out straight.
- `bars` lists every bar and wire. The grate is drawn in two layers on every level: the metal on top with hard edges and straight sides, the ground
  behind it one full depth lower, in the metal's shadow and filled in where the metal hides it. Its map (`psp_relief_layers`) holds that ground
  and the distance to the metal's edge.
- The number after the depth of `joints` and `framed` is the gain: 2-3 for faint lines, below 0 for light mortar.
- In `joints` a dark place shorter than an eighth of the picture is a stain, not a joint, and stays flat. Stone with faint
  joints and blotchy faces still comes out crumpled: give it `plates`, or `rects`, stone by stone.
- Clouds painted on a flat face get no rule at all: they slide over the face when the camera moves (`2de26e62083a11b6`, the broken ends of the fallen pillars in
  the Old Chaos Shrine; put it in `k_solid` of `stone_corners.cpp` so that its edges stay round).
- On a stage change the height maps not used for the longest time leave the graphics memory until 64 are left (at most about 90 MB; never one of the stage just played): `ge_texture_relief_new_stage`,
  `psp_relief_drop`. Their textures are loaded again when they are next drawn, which makes the map again.
- The height map leaves outlines as the model has them. Where a real outline is needed the stage's draw gets another mesh (`GeStageMeshes`,
  `ge_draw_set_stage_meshes`, any level but Off; `games/dissidia/runtime/stage_meshes.cpp`): the teeth of the gears in Ultimecia's Castle
  (`gear_teeth.cpp`) and round corners on everything solid (`stone_corners.cpp`). The picture, the ray-traced scene and the reflection mask all
  use it. Picture only: nothing is written to the game's memory, so collision does not have it and a player with the setting off stays in sync.
- A helper thread makes the meshes from the draws seen so far; they come into use together, at the start of a picture. The game sends only what
  the camera sees, so the first pictures of a stage, and parts seen for the first time, have the model's own shape for a moment. The same
  vertices in more than 24 places are taken as a part that moves: it is worked out once, in the place it was first seen.
- New parts get two jobs: first a short one (finer models and gear teeth, 1-50 ms), which never waits, then the whole stage with its round corners (0.1-0.8 s on a PC), after
  a rest of twice the time of the last one. So a statue is there almost at once and only its neighbours' corners come later. `PSPRECOMP_STAGE_MESH_LOG=1` logs each job.
- A few stage models that were plainly too coarse are made finer first (`games/dissidia/runtime/stage_models.cpp`: the statues of the Old
  Chaos Shrine, the stairs' rails in Ultimecia's Castle, the middle of Order's Sanctuary and its poles with the moons). Each triangle becomes a
  curved patch through the game's own points; baked colours are interpolated, and so are picture coordinates, except on a flat face that
  stays in its plane, where the picture stays where it was in the world (a ring painted on a disc stays a ring). An edge next to anything
  that is not part of the model stays its line. A point that lies on another triangle of the model goes where that triangle goes (the
  stairs' planks end on the side of the rail). A new point leaves the flat triangle by at most the model's limit (6 cm; 16 cm sideways on
  the stairs, heights unchanged). A model is named by its textures and a box in the world, with a few numbers: no vertex data is stored.
- The statues also get the shape that is only painted on them: their picture's light and dark, smoothed (nothing finer than about 10 cm)
  and against its surroundings, moves the surface up to 5 cm along its normal; faint mottling is left flat. The game's own points inside
  the smooth surface move up to 10 cm toward their neighbours (their bases, where people stand, are left as they are). The picture comes
  from the texture upload through `GeStageMeshes::picture` (the pack's or the game's, shrunk to 128 pixels on the spot); until it is there
  they are only rounder. On the coarse level a model has fewer pieces.
- The poles with the moons are built anew (`stage_model_build`): each connected part that is a pole (points on a few rings around one
  axis) or a flat crescent (two arcs between two tips) is measured on the game's mesh, then replaced by a round shaft with a slight taper,
  shallow flutes, two low steps for a foot and a collar under its top (up to 1.5 times as thick as the square was), a round cap, a needle,
  or a crescent with a lens for a cross-section. Height, place and outline stay; picture coordinates and baked colours are those of the
  nearest place of the part itself. A mesh with built parts is drawn without the painted relief (`GeStageMesh::plain`): its shape is real,
  and on a thin round shaft the relief left dark jagged bands along the outline.
- Corners are cut back into the building, never built up: nothing stands out of the model's own walls. Where a point goes depends only on
  where it is (`Field::move`), so draws that touch still touch, whatever their materials; a border gets every point its neighbours have on it.
  The radius is at most 0.22 units and follows the object (0.35 of the narrower wall); edges under 0.045 stay sharp. Walls that meet at 37 to
  139 degrees are rounded: flatter is only a bend, sharper is a blade. Solid is every texture with a relief rule plus `k_solid`, minus
  `k_sharp`; glass, crystal, water, lava, light, leaves and gears stay as they are. Things that only stick into each other do not bend each
  other, and a spot too tangled for a round stays sharp.
- The basin in the middle of Order's Sanctuary is one sweep of its wall's profile round half a circle, with a round rim that runs round the
  horns (`build_basin`). Its baked light showed the old flat pieces, so it is evened out along the new surface; the floor keeps its own.
- The game draws every piece of a stage, also those behind the camera. A piece whose box is outside the picture is skipped (`stage_off_screen`, `psp_box_view.h`; the box comes from its
  mesh). Not skipped: pieces with grass or leaves, and everything while the ray-traced scene needs it. Dream's End: 3,920 draws -> 1,762 in one view. On the Deck the frame rate gained nothing that stands out from the noise (3v3, three stages, three runs each). It tests one view: a headset needs both eyes'.
  Checked with the same frozen fight from 200 views on eight stages, skip off and on: only what moves by itself differed. Phantom Train's carriage is open at both ends, so the
  arch and the track beyond them are seen: what lies outside the carriage cannot be left out.
- Drawing: the helper thread gives every stage draw a mesh, also those whose shape stays the game's (`GeStageMesh::own`): each vertex once and
  the triangles by number. Vertices go to the graphics card once (`g_mesh_store` in `psp_ge_draw.cpp`: one buffer, filled again when it is
  full or the stage changes); so do
  their triangle numbers; a frame only says which parts are drawn, neighbours joined (about 1.5 calls per batch), so a stage of 2,900 draws takes about 500 batches. The
  reflection mask uses the same numbers. Additive blending and `MX 2` still copy the vertices.
- Layers of the same triangles on top of each other (the two water pictures of Order's Sanctuary) must be cut the same way, or one hides the other in dark triangles: `round_corners` starts every triangle at its
  first point, whatever corner the layer lists first.
- `PSPRECOMP_STAGE_MESH_LOG=1` logs each job: draws, triangles before and after, time. `MX 0|1|2` on the debug socket: own shapes, new ones,
  new ones with every moved point painted green.
- Cost on the Deck over all 18 stages (720p window, 3x, frozen first view): Low +0.6 ms on average, +1.4 at most (Phantom Train); High +1.05 on average, +2.5 at most
  (Pandaemonium); a whole frame takes 2.0 to 4.6 ms. Corners and new models are lost in the noise.
- No shimmer of its own: camera turned by a quarter pixel per picture in Old Chaos Shrine, average flicker of the picture 0.34-0.82 grey levels (of 255) flat and at most 0.06 more with relief (Low at 2x, High at 1x and 3x). What flickers is the edge of far geometry.
- Cost, frozen views of two stages: Deck (720p window, 3x) Low +0.7 / +1.0 ms, Medium +0.6 / +1.3 ms a frame. That is the relief; the new
  shapes add at most 0.13 ms there (three stages, Low and High).
  Retroid Pocket 6 (1080p, 2x): 60 frames per second in a quiet fight, Low on all 18 stages, Medium on the four that were tried, with short
  dips on Sky Fortress Bahamut and Phantom Train that they also have with the setting off. Sky Fortress Bahamut can also stay near
  30 for a while (1 of 9 runs; 6 of 11 before the clock kick in `psp_frame_hint.h`). The GPU gets faster with the resident meshes
  (Ultimecia's Castle 13.0 -> 9.5 ms: fewer calls). The limit there is the render thread and its clock (`psp_frame_hint.h`).
  RTX 3070 Laptop (1080p, 4x): the whole setting at most 0.4 ms a frame, High too (four stages). Compare within one run and with nothing else
  on the card: its clock, and with it the milliseconds, changes by up to 5 times.
- New rules: `PSPRECOMP_RELIEF_LOG=1` lists a stage's textures without a rule, `PSPRECOMP_RELIEF_MAP=<file>` replaces the
  built-in rules, `PSPRECOMP_RELIEF_FLIP=<s>` switches off and on every s seconds and logs the GPU time of each.

## Grass

Settings row Grass (Effects > Advanced), Off / Low / Medium / High = 0-3, saved as `grass`, env `PSPRECOMP_GRASS`. Without a saved value it follows
Quality. It works with Raised Surfaces off too.

- Real blades on the grass the game only paints. Two stages have it: The Rift (the lawn `eeff11e537eb4687`, and the grassy edges of its
  paving `3179fa2219c8ccf7` and kerbs `38307583948b3804`) and the Crystal Tower (the meadow `17647b2a48b18a9e`). No other stage has a floor
  that shows grass. The Crystal Tower's hills (`08b1e0796535de45`) are 100 units away and stay painted. A new one: one line in `k_kinds`.
- Where blades stand (`games/dissidia/runtime/stage_grass.cpp`): on a jittered grid over ground that faces up (normal y over 0.75), where
  the picture is green (the pack's or the game's, from the texture upload), and where no other solid surface is in the way of the blade or of its sway. Place, height, lean
  and tint come from a hash of the place: always the same, and the game's random numbers are not touched. Blades reach 55 units from the
  middle of the stage and thin out to 72; the walls of both arenas stand nearer.
- The helper thread of the stage meshes makes them (`GeStageMesh::grass`), in tiles of 24 units, so that a new piece of ground does not send all of them again.
  At most 4 MB go to the graphics card a picture.
- Drawing (`runtime/src/psp_grass.cpp`): right after the ground's own batch, with its state, matrix and baked light. All corners of a blade
  carry its root, so its colour is the ground's there, at a soft mip level. The vertex shader adds the shape, bends it, shrinks it within 2.2
  units of the camera, and lets blades go one by one with distance while the rest get wider. Cells of 6
  units that are out of view or too far away are not sent.
- Wind (`runtime/include/psp_wind.h`): one function for the whole stage, asked at a place in the world, so gusts travel over the meadow at 4.5
  units a second with calm between them. The text is C++ and GLSL at once, `test_wind` runs what the shader runs. In a gust a blade's tip goes
  about its own height to the side, each blade a little later than the next, and gets lighter, so gusts are seen from afar. The clock moves once a picture in even steps that follow
  the real time (`WindClock`): moved by the measured time between pictures, leaves tremble. All waves are whole after 20 turns, where it starts again.
- Fighters press the grass down (`runtime/include/psp_grass_push.h`): each at its feet, the way it came, upright again after 2.5 seconds, and
  a ring where it lands. The drawing reads their places (`dissidia_fighter_places`); at most 8 / 16 / 24 pushes on Low / Medium / High, and cells
  nobody is near are drawn without them. The second drawing for the ambient occlusion has the same pushes and wind.
- Blades write depth, so ambient occlusion and the fog and light on top of the ground treat them as part of the scene. The ray-traced scene
  and the reflection mask do not have them: they cast no ray-traced shadow and are not mirrored.
- Picture only: nothing is written to the game's memory, there is no collision, and a player with the setting off stays in sync.

| Level | Corners a blade | Blades a square unit | Seen up to | Crystal Tower: blades, memory | Vertices a picture |
|---|---|---|---|---|---|
| Low | 3 | 8 | 26 | 130,000, 17 MB | 24,000 (The Rift: 6,500) |
| Medium | 5 | 16 | 34 | 260,000, 57 MB | 103,000 (29,000) |
| High | 5 | 24 | 45 | 390,000, 86 MB | 237,000 (57,000) |

- Cost on a GTX 1660 (Vulkan, 6x): High about +0.5 ms a frame at its full clock on the Crystal Tower, Low and Medium lost in
  the noise. Deck (720p window, 3x), Low / Medium / High: The Rift +0.05 / +0.15 / +0.25 ms, Crystal Tower +0.13 / +0.35 / +0.6 ms. Retroid Pocket 6
  (Turnip, 2x, graphics chip at 401 of 680 MHz): The Rift +0.03 / +0.11 / +0.26 ms, Crystal Tower +0.27 / +0.91 / +1.76 ms, and with Ambient
  Occlusion on High, which needs the blades a second time, +0.71 / +1.81 / +3.19 ms. It holds 60 fps on every level. At 120 fps with Ambient
  Occlusion, High needs the chip's full clock (85 % busy), so phones start on Low.
- Ambient Occlusion leaves blades out: `psp_grass_draw_again` draws them once more into a mask (`psp_screenfx.cpp`, only with both
  on), a blade gets the light of the ground it stands on and shades nothing, walls and fighters still shade it. Without that the grass
  on the Crystal Tower lost 28 % of its brightness on High.
- `PSPRECOMP_WIND_STEP=<ms>` moves the wind by that much every picture, for films and measurements.
- `GRASS 0..3` on the debug socket sets the level (not saved); `PSPRECOMP_STAGE_MESH_LOG=1` also logs the blades made and drawn.

## Trees

Level 0-3 (`psp_trees_level()`, env `PSPRECOMP_TREES`, `TREES 0..3` on the debug socket), the same automatic choice as Grass, and independent of
it. The Crystal Tower's big trees (`31f1d162daa56583`) have it; another one is a line in `k_leaves`.

- Leafy sprigs on the game's flat branches (`stage_leaves` in `games/dissidia/runtime/stage_grass.cpp`). A sprig is a square on its corner with
  the corner of the tree's own picture that shows one twig, sits where the branch's picture has leaves, and is as light as the game's crown. Which sprigs a
  tree has depends only on its own triangles and the level: other parts that come into view never change them.
- The branches are drawn in the same mesh, by the same shader (`k_leaf_grow`), in place of the game's draw, so they move with their sprigs.
  The game's shape stays in `GeStageMesh` (`hidden`) for the ray-traced scene and the reflection mask.
- The wind is the grass' (`psp_wind.h`), asked at the place of each branch: a gust that crosses the meadow bends the tree it passes. The ends of
  the branches go up to 0.45 units, the trunk stands still, tips of sprigs move a little more.
- Cut out at half alpha (no white outlines), a sprig seen from its edge vanishes. Within 3 units of the camera, and in front of the player, a
  pattern of points shows what is behind: blended, hundreds of sprigs over each other would be solid again.

| Level | Sprigs a square unit of branch | Seen up to | Sprigs on the stage | Vertices a picture (one tree in view) |
|---|---|---|---|---|
| Low | 2 | 70 | 3,600 | 4,400 |
| Medium | 3.5 | 110 | 5,200 | 6,400 |
| High | 5.5 | 160 | 7,400 | 9,200 |

- Cost on a GTX 1660 (Vulkan, 720p window, 3x): High about +0.02 ms a frame, Low and Medium lost in the noise.

## Crystals

Level 0-3 (`psp_crystals_level()`, env `PSPRECOMP_CRYSTALS`, `CRYSTALS 0..3` on the debug socket), the same automatic choice as Grass, and
independent of Raised Surfaces: both are parts of one program per pair of levels (`runtime/src/psp_relief.cpp`), built when first needed.

- One sees into the stone. Behind the painted surface the shader follows the bent view ray and draws, on a few sets of parallel planes, faces that
  flash each from its own side and the cracks along their edges, and (Medium and High) the picture of the stone's far side. The planes stand in the stone's
  own space: they shift against the surface as the camera moves, and go with a stone that moves. The painted bright edges stay on the surface.
- `<texture id> crystal <0..1> [1]` in the rules of the relief (`games/dissidia/runtime/relief_materials.cpp`), next to another rule for the same
  texture if it has one. The 1 is for a picture that holds several parts: no far side (it would show a neighbour), and a faint one keeps its painted shade.
- Crystal World: the pink stones fully (0.8, 0.9), the blue slabs faintly (0.35); the amber ones have no rule and stay as they are, to the pixel.
  Lunar Subterrane: none, its walls of crystals stay solid (a player's wish).
- It never writes depth. A stone that the game fades in front of the camera goes back to its painted look on the way.
- Shapes stay sharp: a crystal line does not make a texture solid for the round corners.

| Level | Sets of planes x planes of each | Far side | Fades out between |
|---|---|---|---|
| Low | 3 x 1 | no | 20 and 35 |
| Medium | 4 x 2 | yes | 30 and 55 |
| High | 5 x 3 | yes | 45 and 80 |

- Cost on a GTX 1660 (Vulkan) shared with other programs, so rough: 720p window at 3x, a normal view, Low / Medium / High +0.01 / +0.07 / +0.08 ms a
  frame. With one stone over 42 % of the picture at 6x a frame takes about 17 / 41 / 44 % longer. Off costs nothing: the game's own program draws.

## Living stages

Three effects that each work without the others, 0-3 = Off / Low / Medium / High: marks (`PSPRECOMP_MARKS`), water (`PSPRECOMP_WATER`), air
(`PSPRECOMP_AIR`). Without a level of their own they follow the Quality preset, as Raised Surfaces does. `MARKS n`, `WATER n`, `AIR n` on the debug socket change them in a running fight.

- Drawing: `runtime/src/psp_livefx.cpp`. What it remembers, without any drawing: `runtime/include/psp_livefx_sim.h` (ctest `livefx`). What the game's stages have:
  `games/dissidia/runtime/stage_live.cpp`; the fighters' places: `dissidia_live_fighters` in `framerate.cpp`.
- Picture only: the game's memory is read, never written, and its random numbers are not touched. Time is the drawing's clock, so a frame the rollback
  replays changes nothing. A fight with everything on High in one copy only stays in sync.
- Off costs nothing: no pass, no captured draw, the same picture to the pixel.
- Checked online 25 Dec: every stage effect on High in one copy and off in the other, LAN, team of 2 and free-for-all, one copy at 30 and one at 120 fps (each kept its own rate): 0 mismatched frames, with 33 and 12 kept pieces of broken floor.
- Cost on other machines, 25 Dec. RP6 on Low, clock fixed at 401 MHz, Crystal Tower: +0.02 ms, the same with air and marks on High. RTX 3070 laptop, Ultra with ray
  tracing at 1080p: air and water below what can be measured. RX 7900 GRE at 3440x1440, 5x, ray tracing on Ultra: all seven stage effects on High together
  +0.3 ms on the Crystal Tower, +0.15 ms on the Crystal World (the card lowers its clock at the 240 fps limit: multiply the time by the clock).
- Works with and without the screen effects. With them, `fx_track` finds the end of the scene: rings are drawn before them (so reflections bend with the rings), dust, splashes
  and air after them. Without them `live_track` (`psp_ge_draw.cpp`) finds it and draws both there.
- `PSPRECOMP_LIVE_FLIP=<s>` turns the drawing off and on every s seconds and logs the GPU time of each; `PSPRECOMP_LIVE_LOG=1` logs each piece that is kept, and once a second how many there are.

**Marks.** The cracks and plates of the game's own slam effects stay on the floor or wall, and dust rolls away from the hit.

- A blended draw with one of the 23 crack and plate textures (`k_mark_tex`) is noted as a piece: its look, its place and its strength. Once it stands still, or the game begins to fade it, it is ours: the
  game's draw is left out and we draw the same picture in its place, from a copy of its vertices, state, light and texture. So it stays when the game's effect is over, and the effect itself is not touched.
- A piece goes where the game draws its own: after the stage, before shadows and fighters (`psp_marks_scene`). It has the finer shape of Raised Surfaces when the game's draw had it.
- When all pieces of a hit vanish within 0.35 s, the rollback took it back: they go, and their dust too. A hit replayed at a slightly other place is the same mark.
- High also copies the depth of the picture, for soft edges of the dust and to drop a plate where its floor is gone.

They stay for the whole fight, until newer ones need the room: then the oldest hit fades. A pause or the settings menu does not remove them; another stage or a new fight does (its age goes back).

| Level | Pieces at most (a slam has 40 to 70) | Dust puffs | Cost |
|---|---|---|---|
| Low | 160 | 14 | 0.06 ms |
| Medium | 320 | 28 | 0.08 ms |
| High | 640 | 48 | 0.20 ms, 0.12-0.15 of it the depth copy |

The costs were measured at earlier limits (64, 128 and 256 pieces); each piece is one draw call.
RP6 after six wall slams (Crystal Tower, 1v1, scale 2, GPU at 615 MHz, 26 Dec), GPU time a picture with the marks drawn and not: 198 pieces with Low's look (more than
Low keeps) 3.30 against 2.96 ms (+0.34); High, 363 pieces, 3.71 against 2.94 ms (+0.77). Both kept 119-120 pictures/s with frame replay (8.3 ms a picture).

**Water.** Rings where a fighter runs, lands or is slammed down, with foam and round drops on a hit. Medium and High add slow rings around a fighter who stands, and spray.

- Only Order's Sanctuary has water fighters can reach: its whole floor, at height 0. Where the other stages show water, it is far outside or a backdrop (`games/dissidia/docs/effects.md`). A new
  one: `LiveStage::water` and `water_y`.
- A landing that turns into a slam is one hit. A hit younger than 0.3 s goes when its fighter is suddenly somewhere else or no longer down: the rollback took it back.

| Level | Rings at most | Drops, spray puffs of the hardest hit | Cost |
|---|---|---|---|
| Low | 12 | 14, 0 | 0.019 ms |
| Medium | 24 | 40, 6 | 0.024 ms |
| High | 40 | 90, 16 | 0.025 ms |

**Air.** One list per stage of what floats there (`k_shrine` ... `k_madness`): shape, count, two colours, size, way, wind.

- The specks fill a box of 26 x 12 x 26 in front of the camera that wraps, so their number is fixed. Place and look come from a hash of the speck's number, all in the vertex shader; nothing is sent per picture but a few numbers.
- They fade out within 4.5 units of the camera and are faint in front of a fighter. Only drawn while there are fighters.
- Low draws 35 % of a list's count, Medium 65 %. High on the Crystal World, one of the fullest: 880 specks.
- The wind and its clock are the grass' and the trees' (`psp_wind.h`): a gust that bends the grass carries the seeds and leaves over it.
- Cost on Orphan's Cradle: Low 0.009, Medium 0.019, High 0.039 ms. Edge of Madness: lost in the noise.

Costs: GTX 1660 Super, Vulkan, 1920x1088, each effect drawn 60 to 200 times and divided, clocks not fixed; the water's with few rings on screen. Other machines: "Cost on other machines" above and [Quality presets](#quality-presets).

## Marking a spot

F2 (or `MARK` on the debug socket) records what is on screen when something looks wrong. It saves two files in `marks/` in the game's
folder, named after the time, and a message names them:

- `.png`: the window as shown.
- `.txt`: version, stage, where the fighters stand, the camera as a `DCAM LOOK` line for the debug socket (after `DCAM 1`, it brings the
  view back), the graphics settings that were saved, the surface in the middle of the screen (texture id, distance, place in the world) and
  every other surface of the 3D scene with the part of the screen it covers. Raised-surface rules and texture packs use the same ids.

It works in the debug camera (F5) too, so a detail can be put in the middle first. In a menu without a 3D scene only the picture is useful.
Code: `runtime/src/psp_mark.cpp`, picking in `psp_mark_pick.cpp` (`test_mark`).

## Marking a spot

F2, or X on a controller while Select is held (or `MARK` on the debug socket), records what is on screen when something looks wrong. It saves two files in `marks/` in the game's
folder, named after the time, and a message names them:

- `.png`: the window as shown.
- `.txt`: version, stage, the fighters (place, costume 1-3, script, motion and its frame), the camera as a `DCAM LOOK` line
  for the debug socket (after `DCAM 1`, it brings the view back), the graphics settings that were saved, the surface in the middle of
  the screen (texture id, distance, place in the world) and every other surface of the 3D scene with the part of the screen it covers.
  Texture packs and the NT models' `fx_shaders/manifest.json` use the same ids.

X is the button the prompts call X: with Nintendo prompts the top one (Triangle), otherwise the left one (Square). The game does not see that X.
While the tag-in menu uses that button (Triangle: bench place 1, Square: place 4), it picks that place and makes no mark.

It works in the debug camera (F5) too, so a detail can be put in the middle first. In a menu without a 3D scene only the picture is useful.
Code: `runtime/src/psp_mark.cpp`, picking in `psp_mark_pick.cpp` (`test_mark`).

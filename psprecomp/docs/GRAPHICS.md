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
- **A turn at the last moment** (`ge_draw_set_late_view`): the game may give a motion of view space with every play. A draw with the scene's
  projection gets it between view and projection, one whose vertices are already in clip space gets it as a clip-space matrix, and a 2D mark that follows a
  point of the scene (the lock-on ring) moves with that point; the rest (HUD, menus, full-screen pictures) stays (`take_late`, kinds 1 to 3). It costs a few
  more matrices in the blend shader and no draw. So that something is there to turn into the picture, the game can ask for a wider view when it leaves
  things out: `ge_draw_set_cull_room(aspect, room)` draws a projection with exactly that aspect ratio `room` times as wide, which undoes the widening.
- `ge_draw_take_ok()` says whether the renderer can. It cannot with anything that draws a second time outside the list's own draws
  (screen-space effects, ray tracing, FX shader overrides), with the debug camera, or with the diagnostic drawing modes.
- `psp_replay.cpp` decides which recording is shown when: for each refresh of the display (`DwmGetCompositionTimingInfo` on Windows, else a clock
  corrected by the swap chain) it picks the recording and t. The same recording at the same t is not drawn again. A window nobody sees gets one
  picture per game frame. The settings menu, the performance overlay and toasts draw over the last picture as usual.
- **Check**: `PSPRECOMP_TAKE_CHECK=<n>` draws every n-th list both ways and compares the pictures (`[TAKECHK]`: mean and worst difference, share of pixels
  off by more than 8). `_PLAYS=<k>`: compare after k plays; `_T=<0..1>`: at this t; `_ALL=1`: a line for each list; `_DIR=<folder>`: writes the pictures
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
| Anti-Aliasing | `PSPRECOMP_POST_AA` | 0 off, 1 FXAA (compact edge-directed blend) |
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
| HDR Output | `PSPRECOMP_HDR` | 0 / 1. Vulkan renderer only, and only when the surface offers an HDR format |
| HDR Highlights | `PSPRECOMP_HDR_BOOST` | 0 off, 1 low (default), 2 medium, 3 high |
| HDR Peak Brightness | `PSPRECOMP_HDR_PEAK` | 400..4000 nits, default 1000 |
| HDR Paper White | `PSPRECOMP_HDR_PAPER` | 80..400 nits, default 203 (BT.2408 reference white) |
| HDR Scene | `PSPRECOMP_HDR_SCENE` | 0 / 1 (default off, saved `hdr_scene`). Needs HDR Output live (Vulkan); greyed out otherwise |
| (debug) | `PSPRECOMP_HDR_FORMAT=hdr10` | prefer HDR10 over scRGB when the surface offers both |

HDR: the game is SDR, so this is an inverse tone map, not native HDR. The picture is linearised and SDR white is placed at paper
white. Only SMALL bright features rise above it: a pixel is lifted by how far it stands out from the average of 8 neighbours (rings
of 6 and 11 window pixels) and by how bright it is, scaled by HDR Highlights (`PSPRECOMP_HDR_BOOST` 0 off, 1 low (default), 2 medium,
3 high) and the peak. Large bright areas (menus, white skies, white stages) are never lifted: an earlier version that lifted
everything above 0.45 linear blew them out on the Deck's OLED. A pixel the overlays changed (HUD text, menus, dialogs) differs from the
scene snapshot and is left at paper white. The Vulkan swapchain asks for
`R16G16B16A16_SFLOAT` + `EXTENDED_SRGB_LINEAR` (scRGB, 1.0 = 80 nits) first and `A2B10G10R10` + `HDR10_ST2084` (PQ, encoded in the
shader) second; the default framebuffer becomes fp16 while HDR is live. Toggling the row rebuilds the swapchain at the next present.
HDR needs the system's HDR mode on and a compositor that exposes it (Windows, Wayland compositors with HDR, gamescope, Android
panels); X11 offers none, and the row then reads Unavailable with the reason. SDL2 tries X11 before Wayland, so on a Wayland
desktop with X authorization (any session started from the desktop) the game opened through XWayland and never saw an HDR format.
With the Vulkan renderer `psp_runtime_init_sdl` therefore sets `SDL_HINT_VIDEODRIVER=wayland,x11` when `WAYLAND_DISPLAY` is set,
unless the user set `SDL_VIDEODRIVER` or the game runs under gamescope (which shows only X11 windows).

**HDR Scene (native HDR, opt-in).** With it on (and an HDR swapchain live, so the Vulkan renderer only) the scene targets
(`make_target`, the render-scale resize, the feedback / fx scratch copies, the screen-fx colour and effect buffers, the SMAA
intermediates and the final pass's scene / window copies) are `RGBA16F` instead of `RGBA8`. The game and the GE emulation assume
8-bit clamping, so the uber shader now ends with `frag_color = clamp(color, 0, 1)`: an un-blended draw writes exactly what it did
before, and only the blend unit (additive glows, spell flashes, beams) can take a pixel past 1.0. The final pass keeps those values
(extended-sRGB EOTF, no clamp in the grade) on top of the local-contrast highlight lift and stops at the peak. Turning it off, or HDR
Output off, reallocates the targets back to `RGBA8` (`ge_draw_sync_scene_format`, run from the settings tick once the game has
parked) and SDR output is unchanged by the shader clamp (RGBA8 targets clamp the same way). Screenshots / `S` captures convert
fp16 to 8 bit (clamped) in the Vulkan layer's `read_pixels`. Known limits: destination alpha (GE stencil) also accumulates past 1 in an
additive blend; subtractive blends can store negatives (the final pass clamps them to 0). `[DRAW] HDR Scene on: N target(s) now RGBA16F`
in the log confirms the switch.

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
- Tuning: `PSPRECOMP_SSAO_RADIUS` (0.09 of the distance to the camera), `PSPRECOMP_SSR_LEN` (0.6).
  `PSPRECOMP_FX_VIEW` is gone with the single-pass rewrite; use the `FX` socket command to compare.

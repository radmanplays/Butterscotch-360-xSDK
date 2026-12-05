# Architectural Decisions

Each decision records what was chosen, why, and what would make us revisit it.
Decisions marked **Accepted** are in force; **Proposed** ones are planned with the
Milestone that implements them.

---

## D-001 — Base the port on upstream `ButterscotchRunner/Butterscotch`, not the old fork

**Status:** Accepted (Milestone 1)

**Decision:** The working repository is a clone of `ButterscotchRunner/Butterscotch`.
Upstream `main` is checked out on branch `xbox360`, preserving upstream history.
`ceilingtilefan/Butterscotch-360` is a read-only reference clone outside the repository.

**Pinned revision:** `bef541a9b2dfb3240121ae79e95529473ff87c4f`
(2026-11-26, "Rediscover gamepads after restarting game").

**Why:** The task is to track the current runner, including its parser, VM, WAD-version
support and renderer interface. The old fork predates all of that and its D3D9-oriented
architecture is explicitly out of scope.

**Consequence:** Xbox-specific code lives in new, clearly separated directories. Upstream
files are modified only where the current architecture requires a platform hook, and every
such patch is listed in `docs/ARCHITECTURE.md` ("Upstream modifications").

---

## D-002 — xSDK is a pinned external dependency

**Status:** Accepted (Milestone 1)

**Decision:** xSDK is not vendored into the Butterscotch tree. The build consumes an
external xSDK checkout through its own CMake toolchain file. The required revision is
recorded here and in `docs/PORTING_STATUS.md`; the update procedure is in
`docs/ARCHITECTURE.md`.

**Pinned revision:** `9e6de98f6b5d737bce0fecd2864edae94bdd2637`
(2026-11-16, "Align every malloc block on 16 bytes, as VMX needs").

**Why:** xSDK ships its own toolchain, `libxsdk.a`, shader tooling and packaging scripts.
Copying it into the game repository would make both projects harder to update and would
hide which xSDK revision a build used.

**Revisit if:** xSDK begins publishing versioned releases with a stable ABI, at which
point pinning a release tag instead of a commit is preferable.

---

## D-003 — Use the modern platform model (`main.c` + `loop()`), not the legacy `ps2` model

**Status:** Accepted (Milestone 1)

**Decision:** `PLATFORM=xbox360` follows the same model as `src/switch` and `src/vita`:
the platform backend provides `main()` (which parses/constructs `CommandLineArgs` and
calls `loop()` from `src/loop.c`) and the `platform*` functions declared in
`src/platformdefs.h`. `src/loop.c` stays in the build and continues to own DataWin
loading, VM creation, the Renderer/AudioSystem choice, the Runner and the frame loop.

**Why:** Upstream documents `ps2`, `ps3` and `android` as legacy ("This list should
NEVER grow"). Those platforms remove `src/loop.c` and duplicate the whole startup and
main loop. Following that model would fork the engine and make upstream updates
expensive.

**Consequence:** The Xbox 360 backend must not re-implement game loading. Anything
xSDK-specific is reached through the platform functions, the Renderer vtable and the
AudioSystem vtable.

---

## D-004 — Add a native renderer enum value and one renderer-creation hook

**Status:** Accepted (Milestone 1, implemented with Milestone 3)

**Decision:** Add `XBOX360` to `enum GraphicsAPI` in `src/platformdefs.h`, guarded so
other builds are unaffected, and add the corresponding branch in `src/loop.c`'s renderer
selection. The renderer is created by `X360Renderer_create()` in `src/xbox360/`.

`src/loop.c` currently hard-codes per-renderer texture preloading (`GLRenderer_ensureTextureLoaded`
/ `GLLegacyRenderer_ensureTextureLoaded`). A platform upload hook is added for the Xbox
renderer in the same block, so eager texture loading keeps working.

**Why:** `loop.c` is shared, but renderer selection is genuinely a platform concern.
A single enum value plus a creation branch is the smallest patch that preserves upstream
behaviour. The alternative — a separate main loop — was rejected in D-003.

**Upstream note:** This patch is a candidate for an upstream abstraction (a renderer
factory), but it is kept minimal until the port proves the interface.

---

## D-005 — Rendering is eDRAM-based and every frame is resolved

**Status:** Accepted (Milestone 3)

**Decision:** The renderer follows the Xenos model directly:

1. `xsdk_present_begin()` returns the address of the next front buffer (1280x720;
   letterboxed on 4:3 by xSDK).
2. Drawing goes to an eDRAM colour target with an optional depth buffer.
3. Transparent/ordered drawing is done in eDRAM with blending enabled.
4. `xsdk_gpu_resolve()` copies the target into that front buffer and clears eDRAM.

Off-screen surfaces are tiled `XSDK_FORMAT_A8R8G8B8` textures filled by
`xsdk_gpu_resolve_texture()`. Reading a surface or the screen uses
`xsdk_texture_download_rows()` only when the engine explicitly asks for pixels
(`surface_get_pixels`), never per frame.

**Why:** There is no framebuffer the CPU writes. Xenos only presents what a resolve
copies out of eDRAM. Pretending otherwise would produce a black or stale screen.

**Consequence:** Changing render targets mid-frame ends the current eDRAM pass. The
renderer must flush batched geometry, resolve the outgoing target, then re-establish
target, depth state, shaders, literals and texture slot 0, because a resolve invalidates
them (xSDK `docs/GUIDE.md`, "Textures, render targets and resolves").

---

## D-006 — No OpenGL layer, no D3D9 compatibility layer

**Status:** Accepted

**Decision:** `ENABLE_LEGACY_GL` and `ENABLE_MODERN_GL` are forced `OFF` for
`PLATFORM=xbox360`, and no `vendor/glad`, GLFW, SDL or GLES code is linked. The Xenos
renderer implements `src/renderer.h` directly.

**Why:** The task forbids D3D9 as the graphics architecture, and there is no OpenGL
implementation for the Xbox 360 in this toolchain. A translation layer would add an
untestable failure surface.

**Consequence:** GameMaker GLSL shaders cannot be passed through. They need conversion
to xSDK's shader pipeline (see D-007).

---

## D-007 — Shaders: compiled built-ins and an offline GameMaker shader sidecar

**Status:** Accepted/implemented (Milestones 4/5); real-title SHDR coverage still unproven

**Decision:**
- The renderer's own sprite, tile, text and primitive pipelines use GLSL sources
  compiled at build time with `xsdk_add_shaders()`. They are not generated at runtime.
- GameMaker shader assets (`gpu_set_shader`, `shader_set`, uniforms, samplers) are translated by
  `tools/xbox360/gm_shaders.py` into `data.x360shaders`, generated from the user's legally obtained
  game and never committed. The tool refuses shaders it cannot lower.
- Until a shader is successfully compiled, `gpuSetShader` logs the shader name and the
  reason once, and the draw is rejected rather than silently drawn with a default shader.

**Why:** xSDK's shader compiler (xost) accepts a documented subset of GLSL 4.50 and
shader-model-3 HLSL, not arbitrary GLSL ES 1.0 from GameMaker. Pretending every game
shader works would be a false compatibility claim; silently substituting a white texture
or the default shader is explicitly forbidden by the porting specification.

**Revisit if:** xost gains a GLSL ES front end, or a reliable transpiler is added.

---

## D-008 — Audio: xSDK render driver plus a dedicated bounded mixer/feeder

**Status:** Accepted/implemented (Milestone 4); audible output and playback correctness unverified.

**Decision:** `AudioSystem` is implemented (`src/audio_system.h`) backed by
`xsdk_audio_open/next_frame/queue_frame`:

- Decoding (OGG via upstream `stb_vorbis`, WAV via the existing parsers) happens on the
  engine/audio thread, never in xSDK's callback.
- One feeder thread waits in `xsdk_audio_next_frame()`, mixes the active voices into the
  256-sample, 6-channel, 48 kHz float frame, applies gain/fades, and queues it.
- Sample-rate conversion is done by the mixer with a bounded per-voice state. Source
  rates other than 48 kHz must be resampled, not replayed at the wrong speed.
- The number of frames ahead is fixed at open time (default 8, i.e. ~43 ms); the queue
  never grows without bound.
- Missing/underrun frames are explicit silence and are counted; xSDK stats
  (`silent`, `fewest_queued`, `longest_wait_us`) are exposed in diagnostics.

**Why:** xSDK's audio callback is a kernel thread and must stay short. Decoding or
allocating there would cause dropouts. The old port's wrong playback speed is
specifically called out as a regression to avoid, so rate conversion is part of the
design rather than an afterthought.

---

## D-009 — Filesystem: upstream `OverlayFileSystem` over xSDK path semantics

**Status:** Proposed (Milestone 5)

**Decision:** Keep upstream `OverlayFileSystem` (game directory plus save overlay) and
its `FileSystem` vtable. Implement the backend with newlib/POSIX calls that xSDK
provides, rooted at `game:\` (title directory). Writes and saves go to the same overlay
directory that upstream uses; on console the save location is chosen explicitly
(`game:\` is read-only on a disc, so a writable drive such as `hdd:` is used and
documented per deployment).

**Why:** The parser and VM expect the existing file abstraction. xSDK already supplies
`open/read/write/stat/opendir` and drives (`game:`, `hdd:`, `usb:`, `dvd:`), so a second
filesystem layer is unnecessary.

**Open question:** exact save-folder default for disc vs. HDD deployments; resolved in
Milestone 5 with the launcher layout.

---

## D-010 — All WAD versions stay enabled; desktop-only features are compile-time disabled

**Status:** Accepted (Milestone 1)

**Decision:** `ENABLE_WAD14`, `ENABLE_WAD16`, `ENABLE_WAD17` stay `ON` unless a measured
size problem forces a single-version build. For `PLATFORM=xbox360`:
`ENABLE_LEGACY_GL=OFF`, `ENABLE_MODERN_GL=OFF`, `VIDEO_BACKEND=none`,
`ENABLE_FILE_PICKER=OFF`, and the VM tracing/profiler defaults are `OFF` in Release
(available in Debug).

**Why:** WAD version support is the core compatibility surface (Undertale 1.08 uses
WAD16; DELTARUNE data is used as a parser regression). Removing it to save binary size
before measuring would be an unjustified compatibility cut.

**Consequence:** The link must not pull in GL, GLAD, FFmpeg, tinyfd or desktop audio.

---

## D-011 — Physics stays upstream

**Status:** Accepted (Milestone 1)

**Decision:** Build upstream Box2D as it does today (`ENABLE_PHYSICS`), with its existing
`-fno-fast-math -ffp-contract=off` flags, unless cross-compilation proves it impossible.
No physics rewrite.

**Why:** Physics behaviour is part of compatibility, and Box2D is portable C.

---

## D-012 — Unsupported operations fail loudly, once

**Status:** Accepted

**Decision:** Every renderer/audio/filesystem entry point that cannot yet do the right
thing either returns an honest failure (`false`, `0`, `-1`) or logs a single, rate-limited
diagnostic naming the operation. No function reports success while doing nothing.

**Why:** Required by the porting specification and by basic debugging sanity: a silent
no-op turns a missing feature into an unexplained visual or gameplay bug.

---

## D-013 — Frame pacing comes from `xsdk_present_begin`

**Status:** Accepted (Milestone 2)

**Decision:** Do not implement a custom vblank loop. The frame is acquired with
`xsdk_present_begin()` (called by the renderer's `beginFrame` through
`X360_presentBegin`, or lazily by the no-op bootstrap swap), and ended with
`xsdk_gpu_resolve()` + `xsdk_present_end()` in `platformSwapBuffers`. Acquisition blocks
until a front buffer is free. `platformSleepUntil` uses `clock_gettime(CLOCK_MONOTONIC)`
for the deadline and `xsdk_thread_sleep` for the bulk of the wait, yielding only for the
last millisecond.

**Why:** xSDK owns the display, the scaler and vblank pacing. A second timing mechanism
would fight it and is exactly the class of bug the specification warns about.

**Consequence:** The resolve must happen after `Runner_drawGUI`, which is why presentation
lives in `platformSwapBuffers` rather than `endFrameEnd`.

---

## D-014 — Platform layer owns the GPU and display; renderer owns eDRAM passes

**Status:** Accepted (Milestone 2)

**Decision:** `platformInit` opens the GPU and the 720p presentation chain;
`platformExit` resolves any unfinished frame, closes presentation and closes the GPU.
The renderer acquires the front buffer and binds eDRAM, but does not flip. Platform code
(`src/xbox360/platform.c`, `x360_input.c`, `log.c`) is isolated from engine code; the
shared engine only sees the standard `platform*` interface and, in Milestone 3, the
renderer factory.

**Why:** Keeping device lifetime in one place prevents double-open/double-close on
`game_change` and gives shutdown a single, testable path. It also keeps xSDK types out of
the VM and renderer interface.

**Consequence:** For Milestone 2 the engine bootstrap selects the upstream no-op renderer
and `platformSwapBuffers` acquires/presents the frame itself. This is an explicit
bootstrap configuration, not a renderer; Milestone 3 removes the fallback from `main.c`
and `CMakeLists.txt`.

---

## D-015 — Threads: one drawing thread, one audio feeder, explicit placement

**Status:** Proposed (Milestones 2 and 6)

**Decision:** The main thread owns the VM, input, renderer and all GPU calls, as xSDK
requires. The audio feeder is a separate thread created with an explicit stack size and
placed away from the main thread's hardware thread so a long frame cannot starve audio.
No other threads are created by the port.

**Why:** xSDK's GPU layer is not thread-safe; the audio feeder must run independently to
avoid underruns. Thread placement is one of the platform's documented capabilities.

---

## D-016 — Texture decoding and real sampling are in scope (no white-texture substitutes)

**Status:** Accepted (Milestone 3)

**Decision:** The Xbox 360 renderer decodes the game's real texture pages and samples them.
`PLATFORM=xbox360` compiles `src/image/*.c` and adds `src/image` to the include path, so
`ImageDecoder_decodeToRgba` (wuffs with the bzip2 fallback) is available. Page load mirrors
the GL renderer: `DataWin_loadTxtrIfNeeded` → optional `readFileBinary` for external textures
→ decode → tiled `XSDK_FORMAT_R8G8B8A8` texture (`xsdk_texture_create`/`_upload`) →
`xsdk_gpu_invalidate`. Untextured draws bind one shared 1×1 white texture rather than
disabling sampling.

**Why:** `docs/PORTING_SPEC.md` §5 forbids replacing unsupported shaders/textures with white
textures or no-op rendering. Decoding on the console is required for any visible game, and the
decoder is already endian-safe and WAD-version aware upstream.

**Revisit if:** a page format appears that wuffs cannot decode; then log it explicitly rather
than substituting.

---

## D-017 — One renderer source, no per-function `#ifdef`s; shaders built for every xbox360 build

**Status:** Accepted (Milestone 3)

**Decision:** `src/xbox360/x360_renderer.c` is a single source compiled whenever
`PLATFORM=xbox360`, independent of `ENABLE_XBOX360_RENDERER` (which only chooses at runtime
whether the renderer is created). Consequently `xsdk_add_shaders(butterscotch
src/xbox360/shaders/x360.vert src/xbox360/shaders/x360.frag)` runs for **every** xbox360 build,
because the renderer's `#include "butterscotch_shaders.h"` must resolve either way. The
shader generation needs glslang and the host `libxsc.so`.

**Why:** A single source with no conditional compilation is easier to reason about and to
cross-compile, and the CMake `PLATFORM` branch already isolates Xbox-specific code. Gating the
shader generation on the renderer option would make an engine build fail to compile.

**Revisit if:** shader generation proves too slow or fragile to run unconditionally.

---

## D-018 — CPU clip-space transformation with Xenos Y-up viewport; alpha test in the fragment shader

**Status:** Accepted (Milestone 3, revised after the black-screen diagnosis)

**Decision:**
- The hand-assembled default vertex shader is a pass-through: it fetches clip-space position,
  colour and UV and exports them directly. `x360_renderer.c` transforms each vertex by
  `MATRIX_WORLD_VIEW_PROJECTION` on the CPU before upload. Full-target quads and blits are built
  directly in `[-1, 1]` and are not transformed again.
- Xenos maps clip `y = +1` to the top row, so GUI/surface cameras use negative orthographic heights
  and blits use `clip_y = 1 - 2*y/height`; no GL-style `z = 2z - w` / `flipClipY` fix-up is applied.
- Alpha test is implemented in the fragment shader with a push constant
  (`if (u_alpha_test.y > 0.5 && colour.a < u_alpha_test.x) discard;`) because Xenos has no
  fixed-function alpha test. The renderer's alpha-test enable/reference feed that constant.

**Why:** `xsc`-compiled vertex shaders produced no visible geometry on Xenos, and the earlier
hand-assembled prototype also corrupted its vertex-index register by encoding fetch slots with
one bit each instead of the required two. A minimal pass-through shader plus CPU transformation
avoids those hazards. Xenos genuinely lacks a fixed-function alpha test, so the shader remains the
correct place for it.

---

## D-019 — Clear is a resolve-clear colour, not a mid-frame eDRAM clear

**Status:** Accepted (Milestone 3)

**Decision:** `clearScreen` records the requested colour with `X360_setResolveClear`, which
`platformSwapBuffers` passes to `xsdk_gpu_resolve`; eDRAM is cleared to that colour **after**
the resolve, preparing the next frame. The renderer also draws an explicit full-target
clip-space quad for the current frame's clear so the visible result is correct immediately.
`clearDepth` only sets `xsdk_gpu_set_depth_clear` (used by the frame-end resolve).

**Why:** On Xenos the only CPU-addressable way to set the resolve/clear colour is the resolve
call; there is no separate eDRAM clear packet. Clearing depth mid-frame without also clearing
colour is not possible, which is a documented limitation rather than a silent no-op.

**Consequence:** A game that clears depth mid-frame without clearing colour gets the
frame-start depth clear only; this is recorded in `COMPATIBILITY.md`.

---

## D-020 — Audio is a real mixer: whole-asset decode on the main thread, mixing on an xSDK feeder thread

**Status:** Accepted (Milestone 4)

**Decision:** `src/audio/xbox360/x360_audio_system.c` implements the `AudioSystem` vtable with a
real output path, not a stub:
- Assets are decoded **once, whole**, to interleaved `int16` PCM on the calling (main) thread and
  held in an LRU cache (48 slots / 48 MB, refcounted, idle entries evicted only). Ogg Vorbis uses
  `stb_vorbis`; PCM/float WAV (8/16/24/32-bit and `WAVE_FORMAT_EXTENSIBLE`) uses a hand-written
  parser. This is `src/audio/xbox360/` only; no upstream code changed.
- A dedicated thread created with `xsdk_thread_create` pulls 256-sample, 6-channel, 48 kHz float
  frames with `xsdk_audio_next_frame` and submits them with `xsdk_audio_queue_frame` (xSDK has no
  mixer). Mixing (linear-interpolation resampling, per-voice gain, pan, fades, looping) happens on
  that thread; decode and cache insertion never run there.
- A voice holds a decode reference while it plays and drops it when it ends, is stopped, or is
  stolen, so the cache can evict; an `RTL_CRITICAL_SECTION` guards the voice pool and cache.
- Embedded `AUDO` audio is the primary path; external files referenced by `SOND` and
  `playEncoded` (used by the FMOD compatibility layer) are also implemented.

**Why:** `PORTING_SPEC.md` §5 forbids a silent audio stub. Decoding off the feeder thread keeps
the mixer fed during load; the feeder thread is required because xSDK hands out frames rather than
providing a callback.

**Consequence:** A sound whose data cannot be decoded, or whose `AGRP` group is not loaded, is
logged and produces no voice rather than silence or wrong audio.

---

## D-021 — Unsupported renderer features warn once instead of silently no-op'ing

**Status:** Accepted (Milestone 3/4)

**Decision:** Every `Renderer` entry point the Xenos backend does not implement (for example a user
surface that cannot get an eDRAM region, or a GameMaker shader the sidecar skipped) logs a single
`X360: <feature> is not implemented yet` warning through `x360WarnOnce()` and then behaves
as a defined failure (returns `false`/`-1`/`0`, or draws nothing). `x360SetRenderTarget` refuses a
user surface with no region instead of accepting it and drawing to the host framebuffer anyway.

**Why:** `PORTING_SPEC.md` §5 and the project brief require unsupported features to fail
visibly, so a title that needs them is diagnosable from the log rather than appearing to work.

**Revisit if:** any of these gains a real implementation; then remove its warning. GML shaders,
`sprite_create_from_surface`, fog state, surfaces and surface readback, text/fonts and
`draw_vertex_buffer` have since been implemented; see D-007, D-024..D-028.

---

## D-022 — `xenia_scan`'s skipped instructions are a Xenia limitation, not a port defect

**Status:** Accepted (informational)

**Decision:** `xsdk_add_xex` runs `tools/xenia_scan.py`, which currently reports **698 instructions
Xenia skips** in the engine image (694 at an earlier revision). They are predominantly `rldic`
in wuffs (image decode), box2d, newlib and engine/VM functions. This is recorded as an emulator
limitation: xSDK's own test title and the reference `Dusklight` show the same pattern, and xSDK's
`docs/GETTING_STARTED.md` states the console executes these correctly.

**Why:** The count looks alarming and must not be mistaken for a broken build or a port bug.
`xenia_scan` is a static scan; it does not run anything.

**Consequence:** Under Xenia the affected functions are unreliable, so Xenia is used only as a
crash/startup smoke check and the console log is authoritative. Recorded in `COMPATIBILITY.md`
and `TESTING.md`.

---

## D-023 — Audio groups (`AGRP`) load from `audiogroup<N>.dat`; a missing group fails clearly

**Status:** Accepted (Milestone 4)

**Decision:** `groupLoad` mirrors the miniaudio backend: group 0 is `data.win`; group *N* is
parsed from `audiogroup<N>.dat` (or the `AGRP` entry's `path`) with `parseAudo` enabled and the
main game's `lazyLoadAudio`/`mappedFile` settings. If the file is missing, an empty `DataWin` is
recorded so later group indexes stay aligned. `groupIsLoaded` returns whether the index is in the
loaded array, and `playSound` of a sound in a group that is not loaded logs a warning and produces
no voice (it does not silently fall back to `data.win`).

**Why:** The miniaudio backend already does this, and silently substituting the main `data.win`
for a group's audio would play the wrong sound. Undertale 1.08 keeps its audio in `data.win`
(group 0), but other WAD16 titles use groups.

---

## D-024 — Text/font rendering goes through the game's real font pipeline

**Status:** Accepted (Milestone 3)

**Decision:** `drawText`/`drawTextColor`/`drawTextUI` mirror `GLRenderer` exactly, glyph by glyph:
halign/valign, per-line width and kerning, the font's scale, gradient colours and per-glyph
textured quads through the shared quad batch. A glyph's texture is addressed as a *page index*
(the data.win `TXTR` page, a sprite font's own page, or the pseudo page `X360_PAGE_UI_FONT = -2`),
so the same batch path draws it. The built-in UI font (used before the game supplies a font) is
built lazily into a 512x512 POT atlas. GM 2023.2+ sprite fonts subtract `font->spriteOriginYAdjust`
from the glyph Y. `x360BatchTexture()` resolves a page index to a texture and whether it is
power-of-two.

**Why:** The brief requires text through the actual game font/resource pipeline rather than a
bespoke text path, so a title's fonts and colours look right and share the renderer's state.

---

## D-025 — A user surface owns an eDRAM region above the host framebuffer's tiles

**Status:** Accepted (Milestone 3)

**Decision:** A surface is a tiled `R8G8B8A8` texture (target and sample source) plus a run of
eDRAM **colour-only** tiles above the host framebuffer's. Binding it renders into its region;
resetting resolves the region into the texture with the resolve's clears **off** (so the contents
survive `surface_set_target`/`surface_reset_target`) and restores the host framebuffer. The region
is cleared once, to transparent black, on first bind. The host layout is `xsdk_gpu_set_target(w,h)`:
depth at `[0,t)`, colour at `[t,2t)`, `t = xsdk_gpu_target_tiles(w,h)`; the tile bitmap allocator
starts at `hostTileEnd = 2t`. Surface targets and textures are padded to a multiple of 32 (the
resolve works in whole 8x8 blocks) and UVs divide by the padded size, so padding is never visible.
Depth is **shared** with the host framebuffer (a documented limitation: a surface that uses depth
testing would disturb the room's depth). `drawSurface*` sample through the pseudo page index
`X360_PAGE_SURFACE_BASE - surfaceID` (`X360_PAGE_SURFACE_BASE = -1000`); `surface_get_texture`
returns a handle with `X360_TEXTURE_HANDLE_SURFACE_FLAG` set. Readback/copy use
`xsdk_texture_download_rows`/`upload_rows` after an `xsdk_gpu_fence`; `set_pixels`/`upload_pixels`
while bound also blit the new texels back into the region.

**Why:** GML surfaces must keep their pixels across target switches, and rendering them straight
into the host framebuffer would corrupt the frame on screen. The Xenos eDRAM is only 10 MB
(2048 tiles); the host framebuffer at 720p uses 1440 of them, leaving ~608 for surfaces, so a
full-screen surface cannot get a region. Such a surface logs once and refuses render; its texture
and readback still work. No silent fallback to the host framebuffer.

---

## D-026 — Textured primitives resolve a texture handle; legacy UVs are remapped on the CPU

**Status:** Accepted (Milestone 3)

**Decision:** `primitive_begin_texture` receives a texture handle
(`sprite_get_texture`/`surface_get_texture`), not a page, so it resolves it through
`x360ResolveTextureHandle` and keeps the resulting page index (surfaces included). When the
caller uses legacy `d3d_*` texture coordinates, each vertex's UV (0..1 over the sprite) is remapped
through the sprite's `tpag` sub-rect as it arrives, mirroring the GL backend's
`uLocalUV`/`uTextureRect` shader path on the CPU instead of in the fragment shader.
`draw_vertex_buffer` converts a caller `VertexBuffer` (position, colour read back as the native
`0xAARRGGBB` word so the byte order is endianness-independent, texcoord) into the renderer's fixed
vertex layout and draws it with the requested primitive and texture.

**Why:** Without the handle resolution a primitive textured with a surface sampled the wrong
texture, and without the UV remap `d3d_*` primitives sampled the whole page. The brief asks for
vertex-buffer drawing if a title needs it; GMS 1.4 titles (Undertale included) do not, but the
entry point now behaves correctly rather than warning.

---

## D-027 — GameMaker shaders are compiled offline into a `data.x360shaders` sidecar

**Status:** Accepted (Milestone 3)

**Decision:** The Xenos takes precompiled microcode and has no GLSL front end, so a GameMaker
shader's GLSL ES source cannot be handed to the GPU the way the GL backend does.
`tools/xbox360/gm_shaders.py` reads the `SHDR` chunk of a user's `data.win`, translates each
shader's GLSL ES to Vulkan GLSL 450 (attributes and varyings to explicit locations, non-sampler
uniforms into one std430 push-constant block, samplers to bindings), compiles it with the host
`glslang -V` and the pinned `libxsc`, and writes the microcode plus a map from GameMaker's
uniform/sampler/attribute names to where they landed into `data.x360shaders` beside `data.win`.
The renderer loads that sidecar, binds a shader when the game calls `shader_set`, and feeds the
GameMaker built-ins (`gm_Matrices`, `gm_FogColour`, `gm_AlphaTestEnabled`, `gm_AlphaRefValue`)
from its own state each draw, exactly as `GLRenderer` does. `shader_set_uniform_f`/`i`/`f_array`
write the stage constant shadow.

**Why:** The brief rules out "shaders impossible" without investigating the toolchain. The pinned
`xsc` cannot load `int`/`bool` uniform constants, an unconditional `discard`, or data-dependent
array indexing; the tool lowers `bool`/`int` uniforms to `float` and converts at each use, and
refuses (skips) any shader it cannot lower. A skipped shader is **not** replaced by the default
pair: the flush drops the draw, so a missing effect is visible rather than silently wrong. The
sidecar is derived from the user's own legally obtained game and is never committed (it is in
`.gitignore`). Only synthetic GM-style shaders can be exercised here; no local `data.win` has a
non-empty `SHDR` chunk, so real-title shader coverage is unproven.

---

## D-028 — Fog state is supplied to shaders; surfaces share the host's real depth base

**Status:** Accepted (Milestone 3)

**Decision:** Three renderer corrections found while reviewing D-024..D-026:

1. **Fog.** `gpu_set_fog` was tracked but never drawn. It now stores the range and supplies
   `gm_FogColour` to GameMaker shaders. The hand-assembled pass-through default vertex shader has
   no per-vertex fog factor, so default-pair fog stays disabled rather than being faked; the
   fragment push constant still carries the fog colour for GameMaker shaders.
2. **Surface depth placement.** A surface's target passed depth tile `0`, which is over the host
   framebuffer's colour tiles; a depth write while a surface was bound would have corrupted the
   frame. It now starts at the host's own depth base (`hostTileEnd / 2`), which is what the
   "shared depth" comment always claimed.
3. **Shaders on the primitive paths.** `draw_primitive_*`, `draw_vertex_buffer` and
   `draw_triangle` wrote the default pair's constants without programming the default pair, so
   with a GameMaker shader set they shaded through the shader while overwriting its constant
   block. They now go through one helper that programs the shader the draw must use (the current
   GameMaker shader or the default pair) and sets its constants, and drops the draw when the
   shader is unavailable, as the quad batch already did.

**Why:** Each was a real defect: a silent no-op (forbidden), a frame-corrupting overlap, and a
wrong-shader/wrong-constants draw. The internal full-target clear and surface blit deliberately
force the default pair (they are engine draws, not game draws).

## D-029 — The application surface is a real surface, blitted to the screen at the frame end

**Status:** Accepted (Milestone 3)

**Decision:** A real application surface is **lazy**: direct-to-host rendering remains the default
for titles that never touch it. When a title requests it through draw/get-texture/get-pixels/
set-target, `ensureApplicationSurface` creates (or resizes in place) an eDRAM-backed surface at the
game's logical resolution, the room draws into it, and `endFrameEnd` letterbox-blits it to the host
before the GUI. Host room views are letterboxed and centred in pixel space for titles whose logical
resolution differs from 720p. `beginGUI` now honours the pass's target surface — `draw_pre` targets the application
surface, the GUI/`draw_post`/overlay target the host — instead of always binding the host, and
letterboxes a GUI pass onto the host into the port as `GLCommon_beginGUI` does. When eDRAM cannot
hold the surface, the host framebuffer serves as the application surface again (the previous
behaviour), logged once, and `draw_surface(application_surface)` then warns; the fallback is not
retried.

**Why:** The room previously drew straight into the host framebuffer, so a game whose logical
resolution is smaller than 1280x720 (Undertale is 640x480) rendered at that resolution in the
corner of the screen, and `draw_surface(application_surface)` had no texture to sample. A real
application surface fixes both and mirrors the reference backend. The GUI had the same problem: it
was stretched to the full framebuffer instead of letterboxed to match the room, so the two no
longer align; both now use the same letterbox rectangle. The fallback is kept so a title whose
application surface cannot get a region still runs, and the failure is logged rather than silent.

## D-030 — Audio streaming: a per-voice incremental decoder, decoded on the feeder thread

**Status:** Accepted (Milestone 3)

**Decision:** `audio_create_stream`/`audio_destroy_stream` are implemented. Each *stream voice*
holds its own incremental decoder and a bounded source-frame window
(`X360_STREAM_WINDOW_FRAMES`) that the mixer refills as playback advances, so a streamed file
plays without decoding the whole asset up front and the same stream can play at several
independent positions. Stream ids are allocated from a separate range
(`X360_AUDIO_STREAM_ID_BASE = 90000`) **below** the instance-id base
(`X360_AUDIO_INSTANCE_ID_BASE = 100000`), so the existing voice selectors, which split only on the
instance base, read a stream id as a sound with no change; real `SOND` indices are far below
90000. This deliberately relaxes D-020's "no decoding on the audio thread" rule for streams only:
whole-asset decode for ordinary sounds still happens off-lock on the main thread, and the
streaming decoder runs on the feeder thread under the same `RTL_CRITICAL_SECTION` that guards the
voice pool. Caps: `X360_AUDIO_MAX_STREAM_VOICES = 8`, `X360_AUDIO_MAX_STREAMS = 32`.

**Why:** GameMaker's stream API plays a file that may be larger than memory, so the whole-asset
model does not apply. A per-voice decoder and window is the simplest correct model (a per-stream
one could not play the same stream at two positions), and the id-range choice avoids rewriting
every instance-versus-sound comparison in the backend. Undertale's music is embedded `AUDO`
played with `audio_play_sound`, so the target title is not expected to exercise this path.

## D-031 — VM unknown/stubbed function logs are on for xbox360

**Status:** Accepted (Milestone 3)

**Decision:** The `xbox360` platform branch sets `VM_STUB_LOGS_DEFAULT ON`, so
`ENABLE_VM_STUB_LOGS` is defined for the console build. A function the engine does not implement
then logs once per call site to `<title>.log` beside the `.xex` instead of pushing `undefined`
silently.

**Why:** D-012 and the port's standing rule require unsupported operations to fail loudly. Without
this define an unimplemented GameMaker function was a silent undefined — exactly the "silent
no-op" the rule forbids — and the log is the only diagnostic channel a console build has. Logging
does not change behaviour, so the cost is only a few lines in the log.

## D-032 — Depth/stencil surfaces are not implemented; every surface shares one depth region

**Status:** Accepted (Milestone 3)

**Decision:** A surface is not given its own depth/stencil region. Every surface (including the
application surface) binds the same depth base — eDRAM's reserved depth band above the host colour
tiles (`hostTileEnd / 2`) — and stencil is created disabled. A title that uses a depth/stencil
surface is not silently wrong: nothing in GMS 1.4 GML can request one, and the shared band is
cleared every frame by the present resolve. There is likewise no MRT: `xsdk_gpu_set_targets`
supports up to four colour targets, but no GMS 1.4 GML reaches it. Render-to-texture *chains*
(`surface_set_target` A, draw, reset, then draw A into B) already work, because a surface is a real
texture.

**Why:** A per-surface depth region costs as many eDRAM tiles as the surface's colour region
(`xsdk_gpu_target_tiles` counts both). The host framebuffer already takes 1440 of eDRAM's 2048
tiles, so a 640x480 surface would need 240 colour **plus** 240 depth tiles instead of 240 — halving
the number of the title's own surfaces that fit, and starving them for a feature a pure-GML 2D
title never uses. Depth testing in this engine is reachable only through the legacy `d3d_*` layer
(`setDepthState` is called only from `d3dApplyState`), and `GLRenderer` itself clears a surface's
depth only at creation, so depth persistence is already the reference behaviour. The limit is
therefore documented (`COMPATIBILITY.md`, `TESTING.md`) rather than paid for by every title.

## D-033 — The controller can drive GML keyboard and mouse input, configured by CONFIG.JSN

**Status:** Accepted (Milestone 5)

**Decision:** The Xbox 360 has no keyboard or mouse, but many 2D GameMaker titles read
`keyboard_check*` and `mouse_*` instead of the gamepad API (Undertale's menus are the common case).
`src/xbox360/x360_input.c` therefore translates controller 1 into those GML inputs. The mapping has
a compiled-in default — d-pad and left stick → arrow keys, A → `Z`/Enter, B → `X`/Shift, X →
`C`/Ctrl, Start → Enter, Back → Escape — which an optional `CONFIG.JSN` beside the `.xex` overrides
per source (`keyboardMapping.map`, names or numeric key codes; a source mapped to `null` is
cleared; `stickThreshold` tunes the stick→direction threshold). A button may map to several keys
because titles differ on whether "confirm" is `Z` or Enter. Controller → keyboard is **on by
default**. Controller → mouse is **off by default** and enabled through `mouseMapping`
(`stick`, `speed`, `deadzone`, and `left`/`right`/`middle`/`wheelUp`/`wheelDown` sources): it moves
a virtual cursor from the right stick and feeds button/wheel events, and `platformGetMousePos`
returns that cursor only when it is enabled. The effective mapping is logged once at startup, so
the translation is never silent, and with mouse mapping off the port reports a fixed position rather
than inventing movement.

**Why:** the PS2 port of this engine does exactly this, config-driven, through
`RunnerKeyboard_onKeyDown/onKeyUp`; the Xbox 360 port needed the same capability for its target
title, whose menus are keyboard-driven. A compiled-in default makes it work out of the box while
`CONFIG.JSN` keeps it fully controllable. Gamepad-API detection is informational only: a title may
use both native gamepad input and synthetic keys, and disabling translation for it broke menus.
`{"keyboardMapping": false}` disables the default for a specific game. Mouse emulation remains
opt-in because fabricating clicks changes how a title behaves in ways its author did not ask for.

## D-034 — Rumble: a real `gamepad_set_vibration` builtin feeding `XamInputSetState`

**Status:** Accepted (Milestone 5)

**Decision:** `gamepad_set_vibration(device, left, right)` is registered as a GML builtin (it was
not, before). It stores the clamped 0..1 motor strengths in the device's `GamepadSlot`
(`vibrationLeft`/`vibrationRight`). `RunnerGamepadState` gains a `rumbleSupported` flag; the Xbox
360 input layer sets it and, once per frame, pushes changed values to the hardware with
`XamInputSetState(slot, 0, &INPUT_VIBRATION)`, sending a zero vibration when a controller
disconnects. On a backend that does not set `rumbleSupported`, the builtin logs once that the
request is recorded but no controller will vibrate.

**Why:** the engine had no rumble anywhere — not even a desktop backend — and `docs/ARCHITECTURE.md`
incorrectly claimed rumble was already sent. `XamInputSetState` is verified working on hardware
(xSDK `docs/HARDWARE.md`), so this is a genuine, small addition rather than a fabricated feature.
The `rumbleSupported` flag keeps the "never a silent no-op" rule: a platform without rumble says so
instead of letting a game believe a controller is vibrating.

## D-035 — Video playback is MPEG-1 through the vendored pl_mpeg decoder

**Status:** Accepted (Milestone 5)

**Decision:** `VIDEO_BACKEND` gains an `mpeg1` option, which is the Xbox 360 default, and the
single-file MIT-licensed `pl_mpeg` decoder is vendored under `vendor/pl_mpeg` (with its license).
`src/video/mpeg1/mpeg1_video.c` implements the `VideoDecoder` vtable on top of it: it opens an
MPEG-1 program stream, decodes video into an RGBA buffer and uploads it with
`surfaceUploadPixels` (the same path the FFmpeg backend uses), and extracts the MP2 audio track
once into `butterscotch_video_extract.wav`, which the audio system streams, so the existing
audio-driven master clock keeps picture and sound together. Because a title's own video is almost
never MPEG-1, `open()` falls back to a `.mpg`/`.mpeg` sibling produced by
`tools/xbox360/gm_video.sh` (the host-side sidecar approach the shader pipeline uses) and logs the
substitution; if nothing MPEG-1 exists it logs a clear warning and the open fails, so the title
skips the video exactly as the old null backend did. The backend is compiled with
`-fno-fast-math` so the IDCT and synthesis window use ordinary IEEE arithmetic.

**Why:** the console has no H.264/WMV decoder and xSDK exposes no video codec; there is no small,
testable decoder for the containers GMS titles ship. MPEG-1 is the one real format a dependency-free
decoder can handle on the PowerPC cores, and pl_mpeg is small, permissively licensed and auditable.
Refusing to implement video at all would leave a documented gap the port could actually close;
faking it, or silently substituting the null backend, is forbidden by the port's rules. The
conversion step is explicit and logged, and a non-MPEG-1 file still fails loudly and diagnosably.

## D-036 — TXTR pages keep decoded QOI streams; the cache reserve is sized to the working set

**Status:** Accepted (current hardening work)

**Decision:** Embedded `2zoq` textures keep their decompressed `fioq` stream on `Texture` after a
page is evicted, so a reload skips BZip2. GM 2022.9's exact declared BZ2 length sizes the scratch
buffer instead of the old `width * height * 5` upper bound. RGB under alpha 0 is zeroed inside QOI
decode, avoiding a second full-page pass, while still preserving the decoder's running colour and
index state. The page cache keeps its 96 MB budget but lowers the decode reserve from 48 MB to
24 MB: the Pizza Tower working set is about five 2048² pages, which the old reserve could not hold,
causing repeated decode/upload cycles. Dynamic pages remain non-evictable and no draw is reordered.

**Why:** The Pizza Tower log showed 60 TXTR loads and 56 evictions for only 11 unique page IDs.
The reserve change and stream cache remove most of that work on both console and emulator; the
exact-length allocation and fused transparent-RGB zeroing remove large unnecessary memory passes.
Verbose per-page/decode logs are compile-time opt-in on the console because xSDK writes each line
synchronously. No controlled Pizza Tower fps number has been measured by the maintainer, and the
user reports it is still very slow/laggy on console, so this is a code-level improvement, not a
claimed console benchmark.

## D-037 — Multi-WAD titles report Windows to the VM and normalize `game_change()` paths

**Status:** Accepted (current hardening work)

**Decision:** `src/xbox360/main.c` sets `args.osType = OS_WINDOWS`, matching the Vita, Switch,
webOS and embedded ports. The backend is selected by compile-time flags, so the reported value does
not change Xbox platform behavior, but shipped Windows WADs branch on GML `os_type`; Deltarune's
switch has no Xbox case and previously never called `game_change()`. `extractRunnerArguments()` now
handles quoted and escaped tokens, `-game=<file>` is accepted, `buildGameChangeTargetPath()`
normalizes separators/`.`/`..`/trailing slashes and maps root-relative values to the current volume,
and the overlay filesystem treats `game:/` and other volume prefixes as absolute. The copied
game-argument array is allocated separately instead of aliasing and growing the source array.

**Why:** Without this change the chapter selector reached `PLACE_CHAPTER_SELECT_2x` but could never
load `chapterN_windows/data.win`. The fix is minimal and keeps the WAD's own Windows handoff logic
instead of adding a game-specific patch. Path construction was verified with a standalone path test;
an in-game chapter click has not been performed by the maintainer, and the user reports Deltarune is
still buggy on hardware.

## D-038 — Rely on the resolve clear instead of a per-frame full-screen clear quad

**Status:** Accepted (2026-11-30)

**Decision:** `x360BeginFrame()` still restores the full viewport/scissor and sets the resolve clear
to `X360_EDRAM_CLEAR_ARGB`, but it draws the black full-screen quad only on the first frame. Later
frames rely on the eDRAM clear performed by every present's resolve. No game draw order, texture
state or resolve behavior changed.

**Why:** Every frame was paying for two full-screen pixel-shader passes: the frame-start clear and
the game's own `draw_clear`. Instrumentation found no extra blue triangle primitive, and the blue
wedge persisted when right-side quads were suppressed, pointing at the repeated clear pass rather
than texture addressing. Removing it made the wedge disappear in Xenia Edge captures at 12 s, 20 s
and 40 s, and a fixed 30-second Xenia A/B advanced 120 → 240 frames. This is Xenia-only evidence;
the user reported the wedge on physical hardware before this change, so a hardware recheck is
required before claiming it is fixed there.

## D-039 — Restore the application-surface contract separately from explicit surface targets

**Status:** Accepted (2026-12-04)

**Decision:** `x360SetRenderTarget()` treats an implicit reset to
`runner->applicationSurfaceId` differently from an explicit GML
`surface_set_target(application_surface)`. Before switching away from a user surface, the renderer
saves the active view/projection/camera and CPort state. An implicit application-surface restore
binds the real eDRAM region when it exists, restores the saved room view and projection, and uses
the game's logical application dimensions for viewport, scissor and CPort instead of the padded
texture dimensions. The host-framebuffer fallback restores the saved view, camera, viewport,
scissor and CPort rather than inheriting state from the user surface. Explicit application-surface
targeting still behaves like a normal user-surface bind. `SURFACE_CAMERA` is not left active after
the reset.

**Why:** This is the renderer contract implemented by `glSetRenderTarget` and
`glLegacySetRenderTarget`; the Xbox path previously ignored `implicitApplicationSurface`, so an
actual application-surface ID could take the generic padded-surface path and leave the room view
behind. Muffet pet-scene and dying-Undyne effects rely on this path. The implementation was
compiled and exercised in Xenia, but the actual game scenes were not reached, so the scene-level
claim remains unverified and the physical-console claim remains pending.

## D-040 — Use a full-pitch dynamic page plus TPAG offsets for GPU surface capture

**Status:** Accepted (2026-12-04)

**Decision:** `x360CreateSpriteFromSurface()` flushes the pending batch, requests a real
eDRAM-backed application surface when it receives `APPLICATION_SURFACE_ID`, and resolves the
requested region through the production Xenos path. The dynamic page remains full-width to the
source target's eDRAM pitch (`s->targetWidth`) and the requested rectangle is represented by
non-zero TPAG `sourceX/sourceY`; the page is not compacted a second time. The resolver restores the
source target and its port afterward and disables resolve clears so it does not erase the surface
it just read. `removeback` (bottom-left colour key) and `smooth` are handled; when the GPU resolve
is not applicable, a CPU readback crops the requested rectangle into a compact page, leaves
outside-surface pixels transparent, and uses zero TPAG offsets. The dynamic page, TPAG entry and
sprite are allocated above the frozen `data.win` counts, and dynamic pages are excluded from the
static TXTR LRU so a live captured sprite cannot be evicted.

**Why:** A crop must be represented exactly once. The full-pitch representation avoids the
scrambled rows caused by resolving with an undersized destination pitch and keeps the top-left
orientation; the compact fallback is the safe path for out-of-bounds calls such as
`obj_fakeborderdraw` at `(-68,250)`. A controlled self-test (0 pixel mismatches, correct non-zero
crop, drawn sprite and recreate) and a temporary Xenia injection of `obj_fakeborderdraw` (770x143
crop matched the 640x480 readback with 0 mismatches, outside pixels transparent) exercised both
paths. The injection and dumps were removed. Actual Muffet and dying-Undyne scenes remain
scene-unverified.

## D-041 — Keep capture diagnostics and test hooks out of release gameplay

**Status:** Accepted (2026-12-04)

**Decision:** The deterministic capture self-test lives behind `X360_CAPTURE_SELFTEST`, whose
define is commented out in the release source. Temporary playback, forced application-surface,
scene-injection, framebuffer-dump and speed/exit harness edits were removed from `main.c`,
`loop.c`, `platform.c` and `x360_renderer.c` before the clean build. The release XEX was built
twice and produced identical SHA-256
`f2fa9847532801f8acac905906d3a3438254a8bc0755d2fa73042b8ea11628b6`; a smoke run reached
`room_introstory` without capture-test or scene-inject log lines.

**Why:** The previous diagnostic build forced application-surface behavior and wrote raw frames,
which are not acceptable in normal gameplay. Keeping the self-test opt-in preserves a reproducible
regression check without changing release behavior or exposing copyrighted captures.

## D-042 — Treat the two reference implementations as algorithm references, not source to transplant

**Status:** Accepted (2026-12-04)

**Decision:** The David2dev commit
`7123ecfc2177992ee3d3f8b80cee8a10dc602478` (dynamic page/TPAG/sprite and cache separation) and the
Ral-sei `x360CreateSpriteFromSurface` CPU-readback implementation were inspected as behavioral
references. Their D3D9/OXDK renderer APIs were not copied wholesale; the required behavior was
adapted to the xSDK/Xenos renderer. No substantial source was transplanted, so no new third-party
notice is added. The upstream `upstream-sync.yml` workflow was also corrected to create or update
the `upstream` remote.

**Why:** The reference repositories use a different graphics API and architecture. Adapting the
algorithm keeps the existing xSDK renderer, preserves the project's licensing and attribution
model, and avoids importing XDK/OXDK-specific code that cannot be maintained here.

## D-043 — Reserve the whole local-slot range on the fixed VM locals stack

**Status:** Accepted (2026-12-05)

**Decision:** `resolveLocalSlot()` calls `reserveLocalSlots(ctx, slot)`. The helper verifies that
the frame is the topmost frame, that `localsTop` still equals the frame's base plus
`localVarsCount`, and that the requested end fits in `VM_LOCALS_STACK_SIZE`. It grows the frame by
the actual `slot + 1 - localVarsCount` entries, initialises every added `RValue` with
`RValue_makeUndefined()`, and advances `localVarsCount` and `localsTop` by that same amount.
Capacity failure, non-topmost growth and inconsistent frame state are hard VM errors rather than
assertions that disappear in Release. The call-frame entry path also checks capacity with
`requireMessageFormatted`.

**Why:** Commit `e72eb14` replaced the old heap-grown local array with a fixed stack but advanced
the count by one for any out-of-range slot. A nested call to the same code can extend the shared
slot map by several entries while the outer frame is suspended. When the outer frame resumes, its
map entry can be several positions past its recorded `localVarsCount`; the old code then returned a
slot outside the frame's reserved range and advanced the stack top by one, letting the frame read
or write another frame's locals. The deterministic self-test fails on the old behaviour for WAD 14,
16 and 17 and passes after this change. `c987546` is the first known good revision in the surface
sequence; `9f1907e` is the first bad revision because it merges `e72eb14`.

## D-044 — Reject right/bottom-overflowing capture rectangles at the GPU resolver

**Status:** Accepted (2026-12-05)

**Decision:** `x360ResolveSurfaceRegion()` rejects negative origins, zero/negative sizes, origins
outside the surface and any rectangle for which `x + w > width` or `y + h > height`, using signed
64-bit arithmetic. Rejected rectangles go through the CPU readback path, which already clips
per pixel and leaves outside-surface pixels transparent. The CPU crop adds the source coordinate
and destination row/column in 64-bit arithmetic before narrowing, and the readback/page
allocations reject 32-bit `size_t` and pitch overflow. The page-height calculation is also done in
64-bit arithmetic before being clamped to the target height.

**Why:** The Xenos resolve has no source clipping; a rectangle crossing the logical surface edge
would capture eDRAM padding or stale texels. The CPU fallback is slower but correct for these
call sites, including `obj_fakeborderdraw`'s negative/overhanging crop. The development capture
self-test now exercises negative and right/bottom-out-of-bounds crops in addition to the original
in-bounds crop, and passed in Xenia Edge at `room_introstory`.

## D-045 — Keep VM and capture diagnostics behind explicit development build options

**Status:** Accepted (2026-12-05)

**Decision:** `ENABLE_VM_SELFTESTS` (compile definition `ENABLE_VM_SELFTESTS`) adds the
`--selftest-vm-locals` entry point. `ENABLE_X360_SELFTESTS` defines `X360_CAPTURE_SELFTEST=1` for
the deterministic renderer test. `ENABLE_X360_CAPTURE_PROFILE` defines `X360_CAPTURE_PROFILE=1` for
aggregate capture/resolve/readback/fence/allocation/upload/flush counters, logged every 60
captures. `X360_PROFILER_FRAMES` enables the existing GML profiler at a chosen frame interval. All
are off in the clean Release build.

**Why:** These hooks are valuable for reproducing the regression and for future bisects, but the
renderer self-test changes draw state and the capture profiler writes to the synchronous console
log. Keeping them behind CMake options preserves normal gameplay and makes the release build
reproducible. The clean Release XEX built twice with SHA-256
`4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14`; the diagnostic build that
enables all hooks also compiles, and its renderer self-test reported `PASS (0 failure(s))` in Xenia
Edge at `room_introstory`. The actual Muffet, dying-Undyne, Hotland and frame-time checks remain
unverified because the local Xenia Edge host did not present a guest frame and the scenes were not
reached.

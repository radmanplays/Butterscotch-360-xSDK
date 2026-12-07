# Architecture

This document describes the implemented and planned structure of the Xbox 360 port.
It is deliberately concrete about which parts exist in source today and which are still
design. "Implemented" means code exists and compiles; it does not imply hardware testing.

Status labels used throughout the project:

- **Host-tested** — built and exercised on the host machine.
- **Cross-compiled** — built with `powerpc-xsdk-elf`; not run.
- **Emulator-tested** — run under Xenia or another emulator.
- **Console-tested** — run on a physical Xbox 360.

As of the current build, the engine `.xex` (renderer included) is cross-compiled reproducibly from
a clean tree and emulator-launched in Xenia Edge with local config/patches. Nothing in the current
build is console-tested; visible-frame and audio checks are incomplete on this host (see
`docs/PORTING_STATUS.md`, `docs/TESTING.md`).

---

## 1. Layers

```
┌──────────────────────────────────────────────────────────────────┐
│ Game data (data.win) and GameMaker bytecode                      │
├──────────────────────────────────────────────────────────────────┤
│ Upstream Butterscotch: DataWin parser, VM, Runner, main loop     │
│   src/data_win.c, src/vm.c, src/runner.c, src/loop.c             │
├──────────────────────────────────────────────────────────────────┤
│ Upstream interfaces: Renderer, AudioSystem, FileSystem,          │
│ platformdefs.h platform* functions, runner_gamepad.h             │
├──────────────────────────────────────────────────────────────────┤
│ Xbox 360 backend (this port)                                     │
│   src/xbox360/        platform, startup, input, renderer         │
│   src/audio/xbox360/  xSDK audio backend                         │
├──────────────────────────────────────────────────────────────────┤
│ xSDK (pinned, external): GPU, shaders, present, audio, threads,  │
│ newlib/POSIX, XAM input, ELF→XEX packaging                       │
├──────────────────────────────────────────────────────────────────┤
│ Kernel / XAM / Xenos hardware                                    │
└──────────────────────────────────────────────────────────────────┘
```

The port does not modify the DataWin parser, the VM or the Runner. The only shared
files patched are listed in section 9.

---

## 2. Startup and lifetime

`PLATFORM=xbox360` uses the modern platform model (see D-003).

1. xSDK's `xsdk_start` (inside `libxsdk.a`) opens the log, runs constructors and calls
   the title's `main`.
2. `src/xbox360/main.c` builds a `CommandLineArgs` with:
   - `dataWinPath = "game:/data.win"` (the title's own directory),
   - `saveFolder = "game:/"` provisionally (writable when the title runs from the hard
     disk; D-009's disc/HDD save split is still open),
   - `renderer = XBOX360` when built with `ENABLE_XBOX360_RENDERER`, otherwise `NOOP` (the
     bootstrap renderer used to exercise parsing/VM/presentation without drawing),
   - `osType = OS_XBOX360`,
   - in-memory DataWin loading (`DATAWINLOADTYPE_LOAD_IN_MEMORY_AHEAD_OF_TIME`).
3. `loop()` in `src/loop.c` loads DataWin, creates the VM, calls `platformInit`, creates
   the renderer and audio system, creates the Runner, and runs the frame loop.
4. On exit, `loop()` destroys the Runner, renderer and audio system and calls
   `platformExit`, which resolves any unfinished frame, closes presentation and the GPU.
   xSDK then returns to the dashboard.

`platformInit(reqW, reqH, title, headless, fullscreen)`:

- writes the pinned revision line to the xSDK log,
- refuses `headless` (the console has no hidden window or off-screen fallback),
- calls `xsdk_gpu_open()`,
- calls `xsdk_present_open(XSDK_DISPLAY_720P, 2, 1, &w, &h)` and stores the
  returned drawable size,
- reports the real size through `platformGetWindowSize`,
- registers the `xsdk_on_terminate` handler, which only raises a flag read by
  `platformHandleEvents`.

## 3. Frame loop and timing

Per frame, `src/loop.c` calls `platformHandleEvents`, updates the VM and Runner, calls
`platformSwapBuffers` at the end, then `platformSleepUntil`.

- `platformHandleEvents` polls all four `XamInputGetState` slots and translates controller 1 into
  the GML keyboard/mouse inputs described in §6. Real keyboard and mouse hardware is never
  fabricated; only the explicit, logged controller mapping produces those events.
- The renderer's `beginFrame` calls `X360_presentBegin()`, which calls
  `xsdk_present_begin()` and records the front-buffer address. The renderer then binds
  eDRAM with `xsdk_gpu_set_target` and draws the room, GUI and overlay into it.
- `platformSwapBuffers()` runs after `Runner_drawGUI`, so the GUI is part of the same
  eDRAM pass. It resolves eDRAM into the acquired front buffer with
  `xsdk_gpu_resolve(address, w, h, 0xFF000000)` and calls `xsdk_present_end()`.
  (An earlier draft put the resolve in `endFrameEnd`; the upstream loop draws the GUI
  after that callback, so the resolve was moved to the swap.)
- With the no-op bootstrap renderer nothing acquires the frame, so
  `platformSwapBuffers()` acquires it itself. This keeps vblank pacing and the present
  path exercised before the renderer exists; it intentionally draws nothing.
- `platformSleepUntil` sleeps with `xsdk_thread_sleep` while more than 1 ms remains and
  yields for the final millisecond. It never waits a whole frame and cannot drift: the
  deadline is absolute (`nowNanos()` from `clock_gettime(CLOCK_MONOTONIC)`).

## 4. Rendering

### 4.1 Coordinate and colour conventions

GameMaker draws in pixels with y downwards. The hand-assembled default vertex shader is a
pass-through, so the renderer transforms vertices to clip space on the CPU. Xenos maps clip
`y = +1` to the top row, so GUI/surface cameras use negative orthographic heights and blit corners
use `clip_y = 1 - 2*y/height`; no GL-style `z = 2z - w` / `flipClipY` fix-up is applied (D-018).
`box`/GUI drawing uses the same pipeline with an orthographic projection.

Colours in the renderer interface are GameMaker BGR (`0xBBGGRR`) with a separate alpha.
They are converted once to the `A8R8G8B8` representation the GPU samples and blends.

### 4.2 Frame structure and targets

Xenos draws only into eDRAM. A frame is one eDRAM pass, optionally with depth:

```
present_begin -> address, width, height
  set_target(width, height)          (colour + depth, viewport)
  clear if requested
  ... opaque geometry ...
  ... alpha-blended geometry (sorted/submitted in engine order) ...
  resolve(address, width, height, clear)
present_end
```

`beginView` sets the viewport and scissor for the room view. `beginGUI` binds the pass's target
(see the application surface below) and sets an orthographic projection over the GUI rectangle;
when the target is the host framebuffer it letterboxes the GUI into the port exactly as
`GLCommon_beginGUI` does, so a GUI smaller than the screen is centred and scaled rather than
stretched.

**Off-screen render targets are implemented (D-025).** `setRenderTarget(surfaceID)` flushes the
batch and switches to the surface's own eDRAM tile region; `setRenderTarget(-1)`/
`RENDER_TARGET_HOST_FRAMEBUFFER` returns to the host target and re-applies
target/depth/shader/literal/slot-0 state, because a resolve invalidates it. A surface is a tiled
`A8R8G8B8` texture (`xsdk_texture_create`, dimensions padded to the resolve's 32-pixel
requirement) whose pixels live in a dedicated colour-only eDRAM region; on unbind the region is
resolved into the texture with `xsdk_gpu_resolve_target`. A surface that would need more tiles
than the host frame leaves free (notably a full-screen surface) refuses to become a render target
— `surface_set_target` returns 0 — while its texture and pixel readback still work.
`createSurface`/`surfaceExists`/`surfaceResize`/`surfaceFree`/`surfaceGetWidth`/`surfaceGetHeight`,
`drawSurface`/`drawSurfaceTiled`/`surfaceCopy`/`surfaceGetPixels`/`surfaceSetPixels` are
implemented.

**The application surface is optional and lazy (D-029).** Direct-to-host rendering remains the
default for titles that never touch it. When a title requests it through draw/get-texture/
get-pixels/set-target, `ensureApplicationSurface` creates (or resizes) an eDRAM-backed surface at
the game's logical resolution, the room draws into it, and `endFrameEnd` letterbox-blits it to the
host before the GUI. Host room/viewport rectangles are letterboxed and centred in pixel space for
titles whose logical resolution is smaller than 720p. When eDRAM cannot hold the surface, the host
framebuffer is used with a one-time warning; `application_surface_draw_enable(false)` suppresses
the blit so the title draws it.

**Depth/stencil surfaces are not implemented, and are logged (D-032).** A surface shares one depth
region with every other surface (eDRAM's reserved depth band above the host colour tiles); a
per-surface depth region would double a surface's tile cost and starve the title's own surfaces.
Depth testing in this engine is reachable only through the legacy `d3d_*` layer — `setDepthState` is
called only from `d3dApplyState` — so a pure-GML 2D title never tests depth and is unaffected. The
shared depth band is cleared every frame by the present resolve, so it does not go stale across
frames. Stencil is created disabled and GameMaker exposes no stencil API. There is no
multiple-render-target API in GMS 1.4 (`xsdk_gpu_set_targets` supports up to four, but no GML
reaches it); render-to-texture *chains* (`surface_set_target` A, draw, reset, then draw A into B)
work because surfaces are real textures.

### 4.3 Geometry batching

Sprite work needs no index buffer. Each sprite/tile/primitive batch appends six-vertex quads
(or raw vertices) to a CPU staging array, then flushes them into GPU memory:

- Vertex layout `X360Vertex { float x,y,z; float r,g,b,a; float u,v; }` (stride 36),
  `XSDK_PRIMITIVE_TRIANGLE_LIST`, non-indexed (`xsdk_gpu_draw` auto-indexes).
- GPU storage is one 4 MB bump arena (`xsdk_gpu_alloc`). Every flush bump-allocates its own
  region, so regions are never reused within a frame and queued draws stay valid; the arena
  wraps only after a `xsdk_gpu_fence`/`xsdk_gpu_wait`.
- A batch is flushed when the texture, blend/depth/raster/alpha-test state, matrix or target
  changes, or when it reaches 4096 quads.
- CPU writes to GPU memory use volatile 32-bit stores, followed by `xsdk_gpu_invalidate()`
  before the draw.
- No per-frame `malloc` on the draw path: the staging array and arena are allocated once.

### 4.4 Textures

GameMaker texture pages arrive as PNG/QOI/BZip2 blobs (`Texture` in `src/data_win.h`).
`ImageDecoder_decodeToRgba` (wuffs, with the bzip2 fallback) produces RGBA8. The renderer
uploads that into a tiled `A8R8G8B8` texture with `xsdk_texture_upload`, then calls
`xsdk_gpu_invalidate`.

- Texture pages may be non-power-of-two; xSDK accepts the actual dimensions.
- Filtering is point or linear per `gpu_set_texfilter`, via the sampler state.
- Wrap mode is clamp for the default sprite pipeline; GM repeats are handled by
  generating the needed UVs/geometry rather than by relying on desktop wrap behaviour.
- Texture upload is deferred until first use when `lazyTextures` is on. The CPU blob is
  released after upload.
- Texture memory is tracked per page and reported in diagnostics.

Atlas sub-rects come from `TexturePageItem` (`targetX/targetY/sourceX/sourceY/...`) and
are converted to normalized UVs exactly as the GL renderers do, including the
`textureGetUVs` contract.

### 4.5 Fonts and text

**Implemented (D-024).** Fonts are texture pages plus glyph metrics from the data file, drawn
as textured quads through the same batch as sprites; a sprite-font's glyphs use
`targetY - font->spriteOriginYAdjust`. `drawText`/`drawTextColor`/`drawTextUI` mirror the
`GLRenderer` path, including colour interpolation across the four corners, scaling, rotation,
line separation and the `#`-escaped control codes. The UI font is packed into a 512×512 POT
atlas exposed as a pseudo page (`X360_PAGE_UI_FONT`); xSDK's `xsdk_text_*` fixed bitmap font is
used only for developer diagnostics, never for game text.

### 4.6 Blending, alpha test, colour write

- `gpuSetBlendMode`/`gpuSetBlendModeExt` map GL blend factors to `XsdkBlend`. Unsupported
  factor pairs are logged once and fall back to the closest defined pair.
- Alpha test is implemented in the pixel shader (comparison + `discard`) because Xenos
  has no fixed-function alpha test. `gpuSetAlphaTestRef` updates the constant.
- `gpuSetColorWriteEnable` maps to the blend state's write mask.
- Premultiplied vs. straight alpha follows upstream's GL blend-factor mapping; no reference
  screenshot verification was performed for this fork.

### 4.7 Shaders

- Built-in pipelines: GLSL sources under `src/xbox360/shaders/`, compiled at build time
  by `xsdk_add_shaders()`.
- GameMaker shaders: **implemented as an offline sidecar (D-027).** The Xenos has no runtime
  shader compiler, so `tools/xbox360/gm_shaders.py` extracts the `SHDR` chunk from `data.win`,
  translates GameMaker's GLSL ES to Vulkan GLSL 450, compiles it to Xenos microcode with the
  pinned xsc (host `glslang -V` + `libxsc`), and writes `data.x360shaders` beside the title. At
  runtime the renderer loads that sidecar and binds a shader when the game calls `shader_set`.
  `shadersSupported()` returns **true** when the sidecar loaded. A shader that the sidecar could
  not compile, or a title shipped without the sidecar, is reported in the log and the affected
  draws are **dropped** — never silently drawn with the default pair (D-021, D-027).
- Uniforms/samplers are bound by name through the `xsdk_shader` push-constant/sampler metadata
  recorded in the sidecar; the built-in `gm_Matrices[5]`, `gm_FogColour`, `gm_AlphaTestEnabled`
  and `gm_AlphaRefValue` are uploaded each draw, and a shader's own uniforms are set from the
  GameMaker uniform setters.

This is the highest-risk area and is isolated so the rest of the renderer works with the
built-in shaders even when a game shader is unsupported.

### 4.8 Video playback

The console has no H.264/WMV decoder and xSDK exposes no video codec, so `VIDEO_BACKEND=mpeg1`
(the Xbox 360 default) plays **MPEG-1 program streams** through the vendored, MIT-licensed
`vendor/pl_mpeg` decoder (D-035). `src/video/mpeg1/mpeg1_video.c` implements the shared
`VideoDecoder` vtable:

- `open` probes the file with `plm_probe`; if it is not an MPEG-1 program stream it tries a
  `.mpg`/`.mpeg` sibling produced by `tools/xbox360/gm_video.sh` and logs the substitution. With no
  MPEG-1 file the open fails and the title skips the video, exactly as the old null backend did —
  the failure is logged, never silent.
- `update` decodes the frames due for the current clock, converts the last one to RGBA and keeps it;
  `draw` uploads it with `surfaceUploadPixels`, the same renderer entry point the FFmpeg backend
  uses, so video shares the surface path.
- The extracted audio track (`extractAudio`) is written to `butterscotch_video_extract.wav`, which
  the audio system streams; the audio position is the master clock (`setMasterClock`), so picture and
  sound stay together.
- The decoder is compiled with `-fno-fast-math` so the IDCT and synthesis window use ordinary IEEE
  arithmetic.

## 5. Audio

`src/audio/xbox360/x360_audio_system.c` implements `src/audio_system.h` as a **real mixer**
(D-020); it is not a stub. It produces no sound only if the game plays nothing.

- A sound's whole asset is decoded to 16-bit PCM on the caller's (main) thread and held in a
  refcounted LRU cache (48 slots / 48 MB, idle-only eviction), so the audio thread never
  decodes or allocates.
- A single feeder thread calls `xsdk_audio_next_frame()` and mixes all active voices
  into one 6-channel 48 kHz float frame of 256 samples, with per-voice resampling,
  gain, pitch, pan and looping.
- Voice state is allocated from a fixed pool; sounds that cannot get a voice are
  reported, not silently dropped.
- Fades are advanced in `update()` on the main thread, not per xSDK callback.
- The queue is bounded by `xsdk_audio_open(frames_ahead)`; the code never submits more
  than one frame per `next_frame` call.
- Embedded `AUDO` assets are the primary source; external files and `playEncoded` are
  supported. `AGRP` groups load from `audiogroup<N>.dat`; a sound in an unloaded group logs and
  produces no voice.
- Streaming (`audio_create_stream`) is implemented: each stream voice holds an incremental
  decoder and a bounded source-frame window that the mixer refills as playback advances, so a
  streamed file plays without decoding the whole asset up front. Stream ids live in their own
  range (90000..) below the instance ids, so the existing voice selectors treat a stream id as a
  sound. The mixer (feeder thread) decodes bounded chunks for streams only, under the same lock;
  whole-asset decode for ordinary sounds still happens on the main thread (D-030).
- Channel mapping: mono → front left/right; stereo → front left/right; anything else is
  downmixed to the 5.1 layout with documented weights. Master volume multiplies every
  channel. A `RTL_CRITICAL_SECTION` guards the voice pool and cache.

## 6. Input

`src/xbox360/x360_input.c` polls `XamInputGetState` once per `platformHandleEvents`
call, debounces nothing, and fills the upstream gamepad state:

- Buttons map to `runner_gamepad.h` constants.
- Sticks are passed through with the deadzone policy documented in
  `docs/COMPATIBILITY.md`; triggers map to the engine's trigger fields.
- Rumble: `gamepad_set_vibration` (a GML builtin, D-034) stores the requested motor strengths in the
  `GamepadSlot`; the input layer pushes changed values with `XamInputSetState` (and a zero vibration
  when a controller disconnects). A backend that cannot drive the motors sets `rumbleSupported`
  false and the builtin reports the request as unsupported instead of pretending it took effect.
- Keyboard and mouse hardware is absent on the console, but controller 1 is translated into the GML
  keyboard/mouse inputs many 2D titles read (D-033). The mapping is a compiled-in default —
  d-pad/left stick → arrows, A → `Z`/Enter, B → `X`/Shift, X → `C`/Ctrl, Start → Enter, Back →
  Escape — overridden per source by an optional `CONFIG.JSN`, with the effective mapping logged at
  startup. Controller → keyboard stays on for every title, including games that use the gamepad
  API; gamepad detection only logs. `{"keyboardMapping": false}` in `CONFIG.JSN` disables it.
  Controller → mouse remains opt-in (`mouseMapping`); with it off, `platformGetMousePos` reports a
  fixed position.

## 7. Filesystem

Upstream `OverlayFileSystem` is kept. It resolves reads against the game directory and
writes against the save overlay. On the console the game directory is `game:\`, and the
save overlay is a writable directory documented per deployment (D-009). xSDK maps
`game:`, `hdd:`, `usb:` and `dvd:` and provides POSIX file calls, so the backend is thin.

All file opens are checked. A missing data file, texture blob or audio asset produces a
named error; no path silently returns an empty buffer.

## 8. Memory

See `docs/MEMORY.md` for the budget and allocation rules. Summary:

- CPU heap: newlib `malloc`; large allocations are avoided on hot paths.
- GPU memory: few large `xsdk_gpu_alloc` blocks, suballocated on 64 KiB pages, with
  explicit fences.
- Textures/surfaces: one GPU allocation per texture or surface; freed when the engine
  frees them.
- Diagnostics: per-category counters, peak, failures.

## 9. Upstream modifications

This list must stay small and reviewed. Each entry names the file, the change and why.

| File | Change | Reason | Status |
|---|---|---|---|
| `CMakeLists.txt` | Add `PLATFORM=xbox360` toolchain validation, audio backend, feature defaults, console link/packaging block, no-op engine bootstrap. | Native xSDK build. | Applied |
| `src/platformdefs.h` | Add `XBOX360` to `enum GraphicsAPI`. | Select the native renderer. | Applied (no selector yet) |
| `src/loop.c` | Create `X360Renderer` (`ENABLE_XBOX360_RENDERER`), create `X360AudioSystem` (`USE_XBOX360_AUDIO`). | Shared loop must know the backend (D-004). | Applied |
| `src/loop.c` | Exclude `PLATFORM_XBOX360` from the POSIX crash-signal handler (`sigaction` is not provided by newlib/xSDK). | The console kernel owns fatal-error handling; the code would not link/behave as on desktop. | Applied |
| `src/runner.c` | Clear a view-backed surface on every frame, even when room background drawing is disabled. | View targets persist across frames; stale pixels produce trails. Mirrors the earlier upstream ghosting fix `82bbf0f`. | Applied; hardware retest pending |
| `src/xbox360/x360_renderer.c` | Clear the full host framebuffer before automatic application-surface presentation. | The app-surface blit only covers the letterboxed game rectangle; clear prevents stale pixels outside it. | Applied; hardware retest pending |

The platform layer itself is new code: `src/xbox360/main.c`, `platform.c`, `log.c`,
`x360_input.c`, `x360_input.h`, `x360_platform.h`, `x360_renderer.{h,c}`, `shaders/*`.

Everything else is new files under `src/xbox360/`, `src/audio/xbox360/` and `docs/`.

## 10. Pinned dependencies and update procedure

Recorded pins live in `docs/PORTING_STATUS.md`.

**Updating Butterscotch:**

1. `git fetch upstream`, confirm `upstream/main` is the intended revision.
2. Merge into `xbox360`; resolve conflicts. Conflict resolution must preserve the three
   patched upstream files' intent, not blindly take either side.
3. Re-run the host build (`BACKEND=noop`) and the cross build.
4. Re-run the renderer/audio smoke tests available in the environment.
5. Record the new pin and results in `PORTING_STATUS.md`.

**Updating xSDK:**

1. Check out the new xSDK revision in the external clone.
2. Read its `docs/GETTING_STARTED.md` and `docs/PITFALLS.md` for changed requirements.
3. Rebuild the toolchain if the revision changes GCC/binutils/newlib patches.
4. Rebuild `libxsdk.a` and the project; run the samples the port depends on.
5. Update the pin and note any API changes in `DECISIONS.md`.

## 11. Diagnostics

- `platformLog` routes to `xsdk_log_write`, which writes `<title>.log` in `game:\`.
- Debug builds keep assertions and VM tracing; Release removes them.
- Runtime counters: frame time, GPU waits/fences, audio underruns, memory by category,
  texture/surface counts, draw calls and batches.
- A developer overlay can use xSDK's text API; it is compiled out of Release.
- All logs include the pinned Butterscotch and xSDK revisions at startup.

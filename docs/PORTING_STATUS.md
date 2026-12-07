# Porting Status

**Last updated:** 2026-12-07 (view-surface and application-surface exterior ghosting fixes prepared; physical-console retest pending).
**2026-12-07 application-surface exterior trails:** `x360EndFrameEnd()` now clears the full host framebuffer before blitting the application surface when automatic application-surface presentation is active. The app surface only covers the letterboxed game rectangle; clearing the host target prevents previous-frame pixels from persisting outside it. Build and hardware retest pending.


**2026-12-07 view-surface ghosting:** `Runner_drawViews()` now clears a view-backed surface every frame, even when `drawBackgroundColor` is false. The previous conditional allowed persistent surface pixels from the prior frame to remain visible behind moving objects. This mirrors the earlier upstream ghosting fix in commit `82bbf0f` (`Clear the surface on draw if we are using it as a view`). The change is source-reviewed only; no Xbox 360 build, Xenia scene run, or physical-console retest was available during this update. Ask the hardware tester to repeat the Muffet scene and confirm both surface creation and moving-object trails.
 A clean
Release build of the full engine produces SHA-256
`4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14`. Native AArch64 Xenia Edge,
with local configuration and patches, previously booted Undertale, Deltarune and Pizza Tower; during
this pass the installed Xenia Edge build failed before presentation (watchdog
`no guest frame presented in 2000 watchdog ticks`; some earlier runs also ended in SIGSEGV),
including an older XEX that had previously run. A fresh clean-build run loaded `room_introstory` and
then stalled without presenting a frame for 75 seconds. The emulator blocker therefore prevents new
scene evidence in this pass. On physical
hardware the user reports Undertale runs fine with very small visual glitches, Deltarune runs but is
buggy/under work, and Pizza Tower is very slow/laggy with many visual bugs; these console results are
user-reported, not independently verified here. Audible audio and actual input effects remain
unverified on this host.

**2026-12-04 surface-capture update:** `x360SetRenderTarget()` now distinguishes an implicit
application-surface restore from an explicit `surface_set_target(application_surface)` and saves /
restores view, projection, camera and CPort state when switching targets. `x360CreateSpriteFromSurface()`
resolves the real eDRAM-backed application surface into a dynamic texture page and TPAG/sprite, with
a CPU-readback fallback for out-of-bounds rectangles; dynamic pages are kept out of the static TXTR
LRU so live captured sprites cannot be evicted. A dev-only self-test (disabled in the release build)
passed on the real application surface: `readOk=1 mismatches=0`, sprite `2583`, TPAG `src=240,180
160x120`, page `26` (`640x320`), `sprite-page: mismatches=0`, `drawn-sprite: mismatches=0`, and a
recreate returned the same sprite id. A temporary Xenia-only `obj_fakeborderdraw` injection at
Undertale frame 2705 produced a `770x143` capture from `(-68,250)`; the generated crop matched the
640x480 application-surface readback pixel-for-pixel (`mismatches=0`), with outside-surface pixels
transparent. Those injections and raw dumps were removed before the clean build. The actual Muffet
pet scene and dying Undyne were not reached through normal gameplay, Hotland's triangle corruption
was not reproduced, and no physical-console verification was possible. No emulator/device MCP was
available; verification used local builds and Xenia Edge scripts only. The pre-existing 164 deletions
remain untouched, and `docs/PORTING_SPEC.md` was not modified.

**2026-12-05 regression update (branch tip `9f1907e`):** the new large-scale artifacts and slowdown
were traced to a VM local-slot regression introduced by `e72eb14` and first present in the
`9f1907e` upstream-sync merge, not to a later change in `x360_renderer.c`. `c987546`, which contains
the surface implementation but not `e72eb14`, is the first known good revision in this sequence;
`3be2ef0` is the earlier pre-surface baseline. The new fixed VM locals stack must reserve every slot
through the requested index, initialise the added RValues as undefined, and advance
`localVarsCount`/`localsTop` by the real amount; overflow now aborts instead of writing past the
fixed stack. A deterministic nested-call self-test fails on the old one-slot growth for WAD 14, 16
and 17 and passes on the fixed code. The argument/default-slot stack contract also has a synthetic
`return 42` self-test, and callback argument-region leaks in `array_sort` and `json_load` were
fixed. Surface capture now rejects right/bottom-overflowing regions with 64-bit arithmetic and
routes them to the CPU clipping fallback; the dev-only capture self-test was extended for negative
and out-of-bounds crops, `removeback`, `smooth`, origin and app-surface restoration. The diagnostic
XEX executed that test at `room_introstory` in Xenia Edge and reported `PASS (0 failure(s))`, with
0 mismatches for the application surface, GPU crop, drawn sprite and recreate. The emulator then
stalled before presenting a guest frame (watchdog, with SIGSEGV in some earlier runs), so Muffet,
dying Undyne, Hotland and performance remain scene-unverified. The opt-in
`ENABLE_X360_CAPTURE_PROFILE` counters are compiled but have no valid scene measurement to report.

**Branch:** `xbox360`
**Current milestone:** 5 — runtime verification and hardening. The engine `.xex`
(`PLATFORM=xbox360`, `BUTTERSCOTCH_XBOX360_ENGINE=ON`, `ENABLE_XBOX360_RENDERER=ON`) builds
(SHA-256 `4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14`). On a
native AArch64 Xenia Edge build it loads Undertale, Deltarune and Pizza Tower; Deltarune reaches
`PLACE_CHAPTER_SELECT_2x` and the chapter `game_change()` handoff now reports Windows to the VM so
sibling `chapterN_windows/data.win` files load. Undertale and Deltarune frames were captured in
Xenia Edge. Console results are user-reported as described above; audible audio and input effects
are not independently verified (sections 6–7; see `TESTING.md`).

---

## 1. Pinned revisions

| Dependency | Revision | Date | Location |
|---|---|---|---|
| Butterscotch | `bef541a9b2dfb3240121ae79e95529473ff87c4f` | 2026-11-26 | upstream `main` merged into branch `xbox360` |
| xSDK | `9e6de98f6b5d737bce0fecd2864edae94bdd2637` | 2026-11-16 | external clone; consumed via `<xsdk>/cmake/xsdk.cmake` |
| Toolchain | binutils 2.47, GCC 15.3.0, newlib 4.6.0.20260123 | — | built by xSDK `tools/toolchain/build.sh`, target `powerpc-xsdk-elf` |

Upstream history is preserved: `upstream = https://github.com/ButterscotchRunner/Butterscotch`,
remote `upstream/main` at the pinned commit. The 2026-11-26 merge also brings upstream's single-allocation Wuffs BZ2 decoder fix.

Reference-only clone (not a dependency): `ceilingtilefan/Butterscotch-360`, kept outside
the repository.

---

## 2. Environment

- Host: Ubuntu 24.04.3 LTS (noble), aarch64 (root shell), 8 CPUs, ~72 GB free on `/`.
  **Not Termux.** Host compilers are `gcc`/`cc` 13 (no clang installed); `make`, `cmake`,
  `ninja`, `bison`, `flex`, `patch`, `python3`, `git`, `curl` present.
- Host packages installed for the toolchain build: `ninja-build`, `bison`, `flex`, `texinfo`,
  `libgmp-dev`, `libmpfr-dev`, `libmpc-dev`, `m4`, `zlib1g-dev`, and a complete `libc6-dev`
  (multiarch headers at `/usr/include/aarch64-linux-gnu/bits/libc-header-start.h`).
- **Sandbox filesystem quirk (root cause of the earlier binutils failure).** `/root` is a
  `qroot-bind` mount where the sandbox returns `EFAULT` ("Bad address") when resolving a
  **relative** path that contains `..` and whose target does not exist; GCC reports that as
  a fatal error. Binutils' `-I../bfd` include search therefore failed at
  `bits/libc-header-start.h`. The plain rootfs (`/tmp`) is free of the quirk. Relative
  include paths into the workspace mount can also hang host `gcc`; use **absolute** `-I`
  paths (CMake/Ninja do).
- xSDK: pinned commit `9e6de98f6b5d737bce0fecd2864edae94bdd2637` (`$HOME/ref/xsdk`), also
  copied to `<workspace>/ref/xsdk` where it is built.
- Toolchain: relocated to `<workspace>` (no quirk) and **built to completion** there:
  `PREFIX=<workspace>/xsdk-gcc WORK=<workspace>/xsdk-gcc-work JOBS=2 bash <workspace>/ref/xsdk/tools/toolchain/build.sh`.
  Installed and verified: binutils **2.47** (`GNU ld (GNU Binutils) 2.47.20260726`),
  GCC **15.3.0** (`powerpc-xsdk-elf-gcc (GCC) 15.3.0`), newlib **4.6.0**
  (`_NEWLIB_VERSION "4.6.0"`). Live prefix `<workspace>/xsdk-gcc`; the old empty
  `$HOME/xsdk-gcc` is unused. A C-only `libstdc++.a` placeholder was created so xSDK's
  hardcoded `-lstdc++` link works for C targets; the full C++ runtime (`gcc-stage2`) is not built.
- `/root` is a `qroot-bind` mount that is **extremely slow and intermittently fails**
  (`EAGAIN`/`ECONNREFUSED`/"Resource temporarily unavailable") for directory traversal and
  multi-file reads. `git status`/`diff` time out; a recursive copy or a full-tree compile
  routinely stalls. Individual file reads work. This, not the toolchain, is what blocks the
  engine cross-build here (section 6).
- `git status/diff/write-tree/rev-parse` have timed out/hung in this environment and
  `git commit` previously failed (`unable to write new index file`), so repository/index
  operations and working-tree cleanliness are **not safely verifiable** from here. Do not
  rely on git plumbing until run in a healthy environment.
- No physical Xbox 360 is available here. Native AArch64 Xenia Edge works with local
  config/patches, but it is not a substitute for console testing.

---

## 3. Audit summary

The full audit is reflected in `ARCHITECTURE.md` and `DECISIONS.md`. Key findings:

1. Current upstream expects a console platform to provide `main()` plus the `platform*`
   functions and to call `loop()`. `ps2`/`ps3`/`android` are legacy and remove
   `src/loop.c`; that list is documented upstream as never growing.
2. The renderer interface (`src/renderer.h`) is much richer than the old port's: sprites,
   sub-rects, four-corner tinting, nine-slice, tiles, text, primitives, vertex buffers,
   surfaces, application surface, blend/alpha-test/colour-write state, shaders and
   uniforms, depth state.
3. `loop.c` selects renderer and audio backend itself; a new enum value and branches are
   required (D-004).
4. xSDK has no framebuffer the CPU writes: presentation is `present_begin` → draw into
   eDRAM → `resolve` → `present_end`. Surfaces are tiled textures filled by a resolve.
5. xSDK GPU allocations are 64 KiB-page granular; textures attach on 4 KB; vertex/index
   data on 4 bytes; constants on 64 bytes. CPU writes need volatile 32-bit stores and an
   invalidate before use.
6. xSDK shaders are GLSL 4.50 subset or SM3 HLSL compiled offline by `xsdk_add_shaders`.
   Arbitrary GameMaker GLSL ES is not accepted; this is the main compatibility risk.
7. xSDK audio is 256-sample, 6-channel, 48 kHz float frames fed by a title thread; there
   is no mixer. Butterscotch's audio system needs a full mixer/resampler backend.
8. xSDK provides POSIX file I/O with `game:`, `hdd:`, `usb:`, `dvd:` drives, so the
   upstream overlay filesystem can be kept.
9. WAD14/16/17 support and the VM/parser stay upstream. Physics (Box2D) is portable and
   stays enabled unless cross-compilation proves otherwise.
10. The old port's 4:3 handling and audio-speed bugs are documented lessons; they are
    not inherited by design, but the new path is untested.

---

## 4. Completed work

- [x] Repository bootstrapped from upstream `main`, branch `xbox360`, upstream history
      intact; `AGENTS.md` and `docs/` present.
- [x] xSDK audited at the pinned revision (README, GETTING_STARTED, GUIDE, PITFALLS, PARITY,
      HARDWARE, headers, samples, CMake integration). The pinned xSDK is now checked out **and
      built** in this environment (see below).
- [x] Butterscotch audited (CMake structure, platform interface, renderer/audio/file
      interfaces, `loop.c` selection logic, console backends).
- [x] Mandatory documents created and maintained: `PORTING_SPEC.md`, `PORTING_STATUS.md`,
      `ARCHITECTURE.md`, `DECISIONS.md`, `COMPATIBILITY.md`, `MEMORY.md`.
- [x] xSDK pin recorded in `deps/xsdk.rev`; update procedure in `ARCHITECTURE.md`.
- [x] `PLATFORM=xbox360` CMake integration:
      - requires `<xsdk>/cmake/xsdk.cmake` (fails with a clear message otherwise);
      - forces GL renderers off, `VIDEO_BACKEND=none`, `AUDIO_BACKEND=xbox360`;
      - builds the self-checking probe with `xsdk_add_xex()` unless `BUTTERSCOTCH_XBOX360_ENGINE=ON`;
      - engine path defaults to the no-op renderer/audio bootstrap; `ENABLE_XBOX360_RENDERER`
        is now an opt-in option (still incomplete) instead of being forced off.
- [x] `tools/xbox360_probe/main.c`: GPU open, 720p present, resolve, pixel readback,
      PASS/FAIL checks, 180 frames or Back, clean shutdown.
- [x] `docs/BUILDING.md` with host, probe and toolchain commands.
- [x] Milestone 1 committed as `12fab06`.
- [x] Milestone 2 platform layer committed as part of `dbf402b`:
      - `src/xbox360/main.c`: fixed console configuration (`game:/data.win`,
        `OS_XBOX360`, in-memory DataWin load); selects `XBOX360` renderer when
        `ENABLE_XBOX360_RENDERER` is defined, else `NOOP`.
      - `src/xbox360/platform.c`: GPU/display lifetime, 720p presentation, eDRAM
        resolve and present, frame acquisition for the renderer, terminate handling,
        frame pacing.
      - `src/xbox360/x360_input.c`: four `XamInputGetState` slots mapped to the
        upstream gamepad state, including analog triggers and pressed/released edges.
      - `src/xbox360/log.c`: plain-text `platformLog` through `xsdk_log_write_bytes`.
      - `src/xbox360/x360_platform.h`: internal renderer/platform present contract.
      - `src/platformdefs.h`: `XBOX360` added to `enum GraphicsAPI`.
- [x] Milestone 3 preparation (committed in `dbf402b`, host-only): `src/xbox360/x360_renderer.{h,c}`
      skeleton with complete vtable stubs and basic frame acquire/eDRAM target setup; guarded
      `ENABLE_XBOX360_RENDERER` hooks in `src/loop.c` and `src/xbox360/main.c`.
- [x] xSDK was first checked out at `ade2c81…` and later moved to the current pin
      (`9e6de98f6b5d737bce0fecd2864edae94bdd2637`) under `<workspace>/ref/xsdk`; its
      `powerpc-xsdk-elf` cross toolchain was built to completion.
- [x] `build/libxsdk.a` built (4,343,914 bytes) and the host shader compiler
      `build/host/libxsc.so` built.
- [x] **Milestone 1 minimal XEX built with xSDK**: `tools/xbox360_probe/main.c` packaged to
      `butterscotch_probe.xex` (397,312 bytes, valid `XEX2` header).
- [ ] Host desktop build linked end to end (host is Android; pre-existing GL link issue noted).
- [x] Milestone 3 renderer **implementation written and cross-compiled** (PowerPC; links into
      the engine `.xex` — section 5.10; **not yet run** on emulator/console).
      `src/xbox360/x360_renderer.c` (≈67 KB, single source with no per-function `#ifdef`s) now
      implements the full `Renderer` vtable:
      - **Page upload**: `DataWin_loadTxtrIfNeeded` → optional external file →
        `ImageDecoder_decodeToRgbaEx` (Wuffs/bzip2, exact GM 2022.9 scratch length, cached QOI
        stream, transparent RGB zeroed during QOI decode) → linear `XSDK_FORMAT_R8G8B8A8` texture,
        then `xsdk_gpu_invalidate`. A 96 MB LRU cache with a 24 MB decode reserve bounds decoded
        pages; dynamic pages are never evicted. Clamped addressing and point/linear filtering are
        used as before; one shared 1×1 white texture serves untextured draws.
      - **Geometry**: `X360Vertex { float x,y,z; float r,g,b,a; float u,v; }` (stride 36),
        `XSDK_PRIMITIVE_TRIANGLE_LIST`, six vertices per quad, non-indexed. Vertex data lives in
        a 4 MB bump arena (`xsdk_gpu_alloc`); each flush bump-allocates its own region so queued
        draws stay valid, waiting on a fence (`xsdk_gpu_fence`/`_wait`) before wrapping. CPU
        writes use volatile 32-bit stores + `xsdk_gpu_invalidate`.
      - **State**: full blend-mode/factor mapping (mirrors the GL renderer), alpha test in the
        fragment-shader push constant, colour-write mask, depth test/write/cull; every state
        setter flushes the pending batch first so quads keep the state they were issued with.
      - **Draws**: sprite/part/pos/tiled, rectangle/line/triangle, `primitiveBegin`/`End`,
        `textureGetUVs`, texture handles (`tpagIndex+1`), nine-slice through the shared defaults.
      - **Frame/view/GUI**: `beginFrame` acquires the front buffer, sets the eDRAM target and
        reloads the shader pair (a resolve drops it); `beginView` mirrors `GLCommon_beginView`
        + `VMBuiltins_applyD3DDefaultView`; `beginGUI` mirrors `GLCommon_setGuiProjection`;
        `clearScreen` is a full-target clip-space quad plus `X360_setResolveClear`.
      - **Still stubbed and logged**: nothing in the renderer. The GameMaker shader system is
        implemented through an offline sidecar (D-027). Fog state is stored and supplied to
        GameMaker shaders, but the hand-assembled pass-through default vertex shader has no fog
        factor (D-028); a shader the sidecar could not compile is dropped at draw time, never
        silently replaced. Everything below is implemented.
- [x] Milestone 3 text/fonts (D-024): `drawText`/`drawTextColor`/`drawTextUI` mirror
      `GLRenderer` glyph by glyph (halign/valign, per-line width, kerning, scale, gradient
      colours) as per-glyph textured quads through the shared batch. A glyph is addressed as a
      page index — the data.win `TXTR` page, a sprite font's page, or the pseudo page
      `X360_PAGE_UI_FONT` — and the built-in UI font is a lazily built 512x512 POT atlas.
- [x] Milestone 3 surfaces (D-025): each surface is a tiled `R8G8B8A8` texture plus a run of
      eDRAM colour-only tiles above the host framebuffer's; binding renders into the region,
      resetting resolves it into the texture with clears off (contents survive) and restores the
      host. Tile bitmap allocator, padded targets, `create/exists/resize/free`,
      `setRenderTarget`, `drawSurface`/`Color`/`Tiled`, `copy`/`get_pixels`/`set_pixels`/
      `upload_pixels` (fence + download/upload rows) and the flagged texture handle are all
      implemented. A surface with no free region logs once and refuses render (texture/readback
      still work). Depth is shared with the host (documented limitation).
- [x] Milestone 3 primitives/vertex buffers (D-026): `primitive_begin_texture` resolves a texture
      handle (sprites and surfaces) instead of treating it as a page; legacy `d3d_*` UVs are
      remapped through the sprite sub-rect on the CPU; `draw_vertex_buffer` converts a caller
      `VertexBuffer` (position, native `0xAARRGGBB` colour, texcoord) to the fixed layout and
      draws it with the requested primitive and texture.
- [x] Milestone 3 shaders and build wiring: `x360.frag` is the fragment source for
      `tools/xbox360/gen_default_shaders.py`; `x360.vert` remains reference GLSL only. The default
      vertex shader is hand-assembled as a CPU-clip-space pass-through with no fog factor. The
      generated header is wired into every xbox360 renderer build through CMake.
      `src/xbox360/platform.c`/`x360_platform.h` track a configurable resolve/clear colour
      (`X360_setResolveClear`) used by `platformSwapBuffers`.
- [x] Milestone 3 GameMaker shaders (D-027): `tools/xbox360/gm_shaders.py` extracts the `SHDR`
      chunk from a user's `data.win`, translates each GLSL ES shader to Vulkan GLSL 450 with
      std430 push-constant packing and bool/int lowering, compiles it with `glslang -V` + the
      pinned `libxsc`, and writes `data.x360shaders` (magic `B360SHDR`, version 1). The renderer
      loads that sidecar, binds a shader on `shader_set`, feeds the GameMaker built-ins each draw
      and implements `shader_get_uniform`/`shader_set_uniform_f`/`_i`/`_f_array`. A shader the
      tool skipped is dropped at draw time, never silently replaced by the default pair.
      `gm_shaders_dump.py` reads a sidecar back; `--selftest` compiles four synthetic GM-style
      shaders. The sidecar is derived from the user's own game and is not committed.
- [x] Milestone 3 fog (D-028): fog state is stored and supplied to GameMaker shaders as
      `gm_FogColour`; `gpu_set_fog` no longer silently discards it. Default-pair fog is disabled
      because the hand-assembled pass-through vertex stage has no per-vertex fog factor.
- [x] Milestone 4 — **real audio backend** (`src/audio/xbox360/x360_audio_system.{h,c}`, D-020).
      No silent stub remains: the backend decodes whole assets to PCM on the main thread (Ogg
      Vorbis via `stb_vorbis`; PCM/float WAV including `WAVE_FORMAT_EXTENSIBLE`), mixes 32 voices
      with linear-interpolation resampling to 48 kHz, per-voice gain/pitch/pan/fades and seamless
      looping, and feeds 256-sample 6-channel float frames to xSDK from a dedicated feeder thread
      (`xsdk_audio_open`/`next_frame`/`queue_frame`/`close`). An `RTL_CRITICAL_SECTION` guards the
      voice pool and an LRU refcounted decode cache. Embedded `AUDO`, external files and
      `playEncoded` are implemented; `AGRP` groups load from `audiogroup<N>.dat` (D-023);
      `audio_create_stream` uses a per-voice incremental decoder (D-030). `src/loop.c` now sets `options.parseAudo`
      for `USE_XBOX360_AUDIO` (previously the embedded `AUDO` chunk was never parsed on xbox360).
- [x] Renderer defect fixes (D-021): page state is stored as **indexes** and resolved on use,
      fixing a use-after-free after `x360EnsurePageCapacity` reallocates; `x360TextureSetStage`
      flushes the batch before switching page; shader and white-texture leaks are fixed with
      per-resource ready flags; and every still-unimplemented entry point
      (`sprite_create_from_surface`, a user surface that cannot get a region) logs a one-time
      warning and fails visibly instead of silently no-op'ing.
- [x] Input warning fixed: `src/xbox360/x360_input.c` writes the controller GUID with
      `snprintf(slot->guid, sizeof(slot->guid), …)`; `-Wstringop-truncation` is gone.
- [x] Test packaging: `tools/xbox360/package.sh` assembles a package (`.xex` + `run.sh` +
      `README.txt`) from any build directory; `tools/xbox360/run.sh` launches it under Xenia
      (Windows) or copies it to a console over FTP, with every path configurable.
- [x] `.gitignore` covers `build-xbox360/`, `dist/`, `*.xex` and `*.elf` so build/package output
      never lands in the source repository.
- [x] Milestone 5 — **audio streaming** (D-030): `audio_create_stream`/`audio_destroy_stream` are
      implemented with a per-voice incremental decoder and a bounded source-frame window refilled on
      the feeder thread; stream ids live below the instance-id base so existing voice selectors read
      a stream as a sound. `sprite_create_from_surface` and multi-sampler shaders
      (`texture_set_stage` + `shader_get_sampler_index`, sampler bindings assigned in GLSL
      declaration order) are implemented.
- [x] Milestone 5 — **application surface** (D-029): the application surface is a real X360 surface
      created/resized through the shared surface path, with the host-target GUI pass letterboxed
      exactly as `GLCommon_beginGUI`; when eDRAM cannot hold it the renderer falls back to the
      direct-to-host path with a one-time warning (never silently). The blit uses a point sampler
      to match the desktop `glBlitFramebuffer(..., GL_NEAREST)`.
- [x] Milestone 5 — **controller → keyboard/mouse mapping** (D-033): `src/xbox360/x360_input.c`
      translates controller 1 into the GML keyboard/mouse inputs many 2D titles read, with a
      compiled-in default (d-pad/left stick → arrows, A → `Z`/Enter, B → `X`/Shift, X → `C`/Ctrl,
      Start → Enter, Back → Escape) overridden per source by an optional `CONFIG.JSN` beside the
      `.xex`. Controller → keyboard is on by default; controller → mouse (right stick cursor,
      configurable buttons/wheel) is opt-in. The effective mapping is logged at startup.
      `platformGetMousePos` returns the mapped cursor only when mouse mapping is enabled.
- [x] Milestone 5 — **rumble** (D-034): `gamepad_set_vibration(device, left, right)` is a real GML
      builtin (previously absent) storing clamped motor strengths in the `GamepadSlot`;
      `RunnerGamepadState.rumbleSupported` lets a backend report it cannot vibrate (the builtin logs
      once instead of silently no-op'ing). The Xbox 360 input layer pushes changed values with
      `XamInputSetState` and zeroes the motors on disconnect.
- [x] Milestone 5 — **MPEG-1 video playback** (D-035): `VIDEO_BACKEND=mpeg1` is the Xbox 360
      default and `src/video/mpeg1/mpeg1_video.c` implements the `VideoDecoder` vtable on the
      vendored, MIT-licensed `vendor/pl_mpeg` decoder (compiled with `-fno-fast-math`). It plays
      MPEG-1 program streams, uploads frames through `surfaceUploadPixels`, extracts the audio track
      to `butterscotch_video_extract.wav` for the audio system to stream (audio is the master
      clock), and falls back to a `.mpg`/`.mpeg` sibling produced by `tools/xbox360/gm_video.sh`,
      logging the substitution. A non-MPEG-1 file with no sibling fails the open with a clear
      warning, exactly as the old null backend did.
- [x] Milestone 5 — docs and tools: `docs/ARCHITECTURE.md` §4.8 and §6 describe video and input;
      `docs/COMPATIBILITY.md`, `docs/BUILDING.md` §2.2 and `docs/TESTING.md` cover the new
      features; `tools/xbox360/gm_video.sh` transcodes a video to MPEG-1.

---

## 5. Build and test results

### 5.1 Probe syntax check (host)

```sh
clang -fsyntax-only -std=c17 -Wall -Wextra -Werror -D__XSDK__ \
  -I$HOME/ref/xsdk/include tools/xbox360_probe/main.c
```

Result: **exit 0**, no warnings.

### 5.2 CMake rejects a missing xSDK toolchain

```sh
cmake -S . -B build-xcheck -DPLATFORM=xbox360
```

Result: **exit 1** with:

```
PLATFORM=xbox360 requires xSDK's toolchain file:
  -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake
```

### 5.3 Host configure (Android/Termux)

```sh
cmake -S . -B build-host -G Ninja -DBACKEND=noop -DENABLE_NOOP_RENDERER=ON \
  -DENABLE_LEGACY_GL=OFF -DENABLE_MODERN_GL=OFF -DVIDEO_BACKEND=none \
  -DCMAKE_BUILD_TYPE=Release
```

Result: **success** (Clang 21.1.8, configured in ~6 s).

Compile: **all 108 objects build**; the final link fails because Termux defines
`__ANDROID__`, so unmodified `src/gl_common/gl_common.h` includes `<GLES3/gl3.h>` and
calls `glBindFramebuffer` etc., while the host has no `libGLESv2` and upstream links no
GL library in this configuration. 20 undefined GL symbols.

A/B check against pristine upstream `CMakeLists.txt` (stashed the port's changes,
reconfigured the same build directory, rebuilt): **the identical 20 undefined-symbol
errors**. The failure is therefore pre-existing on this host, not caused by the port.
A desktop Linux/macOS build with a supported backend remains to be run in CI or on
another machine.

### 5.4 Cross toolchain build (complete)

Earlier attempts under `$HOME` failed at binutils with
`fatal error: ../bfd/bits/libc-header-start.h: Bad address`. Root cause: the `/root`
`qroot-bind` mount returns `EFAULT` for relative `..` paths with no target (section 2).
The build was moved to the plain rootfs and run to completion:

```sh
PREFIX=<workspace>/xsdk-gcc WORK=<workspace>/xsdk-gcc-work JOBS=2 \
  bash <workspace>/ref/xsdk/tools/toolchain/build.sh
```

Result: **success**, all stages installed at `<workspace>/xsdk-gcc`. Verified:

```sh
<workspace>/xsdk-gcc/bin/powerpc-xsdk-elf-ld  --version  # GNU ld (GNU Binutils) 2.47.20260726
<workspace>/xsdk-gcc/bin/powerpc-xsdk-elf-gcc --version  # powerpc-xsdk-elf-gcc (GCC) 15.3.0
grep _NEWLIB_VERSION …/powerpc-xsdk-elf/include/_newlib_version.h  # 4.6.0
```

Logs under `<workspace>/xsdk-gcc-work/logs/`. The full C++ runtime (`gcc-stage2`) was
**not** built; a C-only `libstdc++.a` placeholder satisfies xSDK's hardcoded `-lstdc++`
for the C-only probe/engine link.

### 5.5 xSDK library build

```sh
make -C <workspace>/ref/xsdk TOOLCHAIN=<workspace>/xsdk-gcc/bin/powerpc-xsdk-elf-
```

Result: **success**. `build/libxsdk.a` = 4,343,914 bytes; host shader compiler
`build/host/libxsc.so` also built (needed by `xsdk_add_shaders`).

### 5.6 Milestone 1 probe XEX (PowerPC + XEX packaging)

`tools/xbox360_probe/main.c` was cross-compiled and packaged:

```sh
# compile with the xsdk toolchain, link libxsdk.a, then:
python3 <workspace>/ref/xsdk/tools/elf2xex.py probe.elf butterscotch_probe.xex
```

Result: **`butterscotch_probe.xex`, 397,312 bytes, header magic `XEX2`** (verified with
`od`). `xenia_scan.py` over the ELF reports only three Xenia-skipped instructions in newlib
`_dtoa_r`/`plan_values` (expected, not a port defect). This is **cross-compiled**, not
emulator- or console-tested.

### 5.7 Engine CMake configure (cross)

```sh
cmake -S <repo> -B <workspace>/engine-build -G Ninja \
  -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<workspace>/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc
```

Result: **configure succeeds** (103 compile steps generated) and `xsdk_add_shaders` runs the
host toolchain, producing `butterscotch_shaders.h` (4,713 bytes, exit 0). The build was
completed later — see section 5.10.

### 5.8 Platform-layer syntax check (host)

```sh
clang -fsyntax-only -std=c17 -Wall -Wextra -Werror -D__XSDK__ \
  -DENABLE_WAD14 -DENABLE_WAD16 -DENABLE_WAD17 -DENABLE_PHYSICS -DENABLE_FMOD \
  -I$HOME/ref/xsdk/include -Isrc -Isrc/xbox360 \
  -Ivendor/stb/ds -Ivendor/stb/vorbis -Ivendor/stb/image -Ivendor/box2d/include \
  src/xbox360/platform.c src/xbox360/x360_input.c \
  src/xbox360/log.c src/xbox360/main.c
```

Result: **exit 0**, no warnings under `-Wall -Wextra -Werror`. This validates the xSDK
API usage and the upstream type contracts, not PowerPC code generation or console behaviour.

### 5.9 Host CMake re-check after the CMake changes

```sh
cmake -S . -B build-host -G Ninja -DBACKEND=noop -DENABLE_NOOP_RENDERER=ON \
  -DENABLE_LEGACY_GL=OFF -DENABLE_MODERN_GL=OFF -DVIDEO_BACKEND=none \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-host -j3
```

Configure: **success**. Build: **same pre-existing failure** as section 5.3 — 20 undefined
GL symbols from `src/gl_common/gl_common.c` on Android/Termux. The `XBOX360` enum addition
and the CMake changes did not introduce new diagnostics.

### 5.10 Full engine cross-build — VERIFIED (2026-11-17)

The full engine was cross-compiled from a copy of the working tree on the reliable `/tmp`
filesystem, because the `/root` workspace mount stalls multi-file reads (section 2).

**Backup (done first, read-only on the source).** The whole working tree, including
uncommitted changes, was copied to `<workspace>/bs-src` and archived:

```sh
tar -C <workspace>/bs-src -czf <workspace>/backup/butterscotch-360-worktree-<ts>.tar.gz .
# 6.2 MB; the original /root tree is untouched. The copy excludes only src/android
# (upstream-only, not compiled for xbox360), .git and the generated build dirs.
```

**Configure:**

```sh
cmake -S <workspace>/bs-src -B <workspace>/engine-build2 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<workspace>/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
```

Configure: **success** (6.2 s; GCC 15.3.0 cross-compiler identified). `xsdk_add_shaders`
generated `butterscotch_shaders.h` (4,713 bytes).

**Build:**

```sh
cmake --build <workspace>/engine-build2      # == ninja -j4
```

Result: **build succeeds, exit 0** — 102 objects compiled, executable linked, `.xex`
packaged. Exactly **one** source error had to be fixed first (below). The only warning is a
`-Wstringop-truncation` on `src/xbox360/x360_input.c:97` (a bounded `strncpy` of a 63-byte
GUID into a 64-byte field; benign).

Artifacts in `<workspace>/engine-build2/`:

| Artifact | Size | Check |
|---|---|---|
| `butterscotch` (ELF) | 5,052,832 bytes | `readelf`: `PowerPC`, type `EXEC`, entry `0x822cff80` |
| `butterscotch.xex` | 3,190,784 bytes | header magic `XEX2` |

`xenia_scan.py` (run automatically by `xsdk_add_xex`) reports **698 instructions Xenia skips**
(in wuffs / box2d / newlib `_dtoa_r` / `plan_values`) — informational only, not a build
failure. Renderer symbols `X360Renderer_create`, `x360Init` and `x360LoadPage` are present in
the ELF, confirming the renderer is compiled into the engine image.

**The one fix required to build** (`src/xbox360/x360_renderer.c`, function `x360LoadPage`):

```c
// was:  if (!dw || !dw->txtr.present || (uint32_t)pageId >= dw->txtr.count) { ... }
// 'present' is a member of Texture, not of the Txtr container. Replaced with:
    if (!dw || (uint32_t)pageId >= dw->txtr.count) { ... }
    Texture *txtr = &dw->txtr.textures[pageId];
    DataWin_loadTxtrIfNeeded(dw, (uint32_t)pageId);
    if (!txtr->present) { ... }   // proper per-texture presence check
```

No other compile or link errors. This is a **cross-compiled** result only: the engine has
**not** been executed under an emulator or on a console (see sections 6–7).

### 5.11 Clean reproducible engine build — VERIFIED (2026-11-17)

After the renderer fixes, the audio backend, the `loop.c` `parseAudo` gate and the input fix, the
engine was rebuilt from scratch to confirm the result is reproducible and not an artefact of an
incremental build directory.

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,216,992 bytes | `83d6958ac909443bc9df87779145dc393fbeda6df6e686eda5ab38a92f8b2e02` |
| `butterscotch.xex` | 3,309,568 bytes | `03c0acf3adce103f1b553255814935ccc52524b532714ad5f2c2b98dc888ae6e` |

### 5.12 Clean reproducible engine build — VERIFIED (2026-11-18)

After the renderer fixes, the audio backend, the `loop.c` `parseAudo` gate, the input fix, text
rendering, surfaces and the primitive/vertex-buffer work, the engine was rebuilt from scratch to
confirm the result is reproducible and not an artefact of an incremental build directory.

**Configure (fresh directory):**

```sh
rm -rf <workspace>/engine-final2
cmake -S <workspace>/bs-src -B <workspace>/engine-final2 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<workspace>/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build <workspace>/engine-final2
```

Result: **success, no warnings or errors**, and the outputs are **byte-identical** to the
incremental build, which confirms reproducibility:

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,217,124 bytes | `aa834b291a1568e757cfc5e75b938caeda133fb5a856500338a5de831ec9856f` |
| `butterscotch.xex` | 3,325,952 bytes | `2cd55f3d675b08833cf7ffb34f63cc62d876a9159a6396f83e32e7da2387f7e8` |

The `.xex` header is `XEX2`. `xsdk_add_xex` runs `xenia_scan.py`, which reports the same 698
skipped instructions (D-022). See `docs/TESTING.md` for the ordered smoke test to run on
hardware.

### 5.13 Clean reproducible engine build — VERIFIED (2026-11-18, final)

The build was repeated once more from a **fresh directory** after the GameMaker shader runtime
(D-027), fog and the surface depth-base / primitive-shader fixes (D-028), to confirm the current
source still reproduces and that the package holds the exact new `.xex`.

**Configure (fresh directory):**

```sh
rm -rf <workspace>/engine-final4
cmake -S <workspace>/bs-src -B <workspace>/engine-final4 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<workspace>/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build <workspace>/engine-final4
```

Result: **success, no warnings or errors**, and the clean build is **byte-identical** to the
incremental build, which confirms reproducibility. (The build is deterministic: rebuilding an
unchanged tree reproduces the same bytes. Debug line info is retained even in Release, so a
change that shifts a source line — even a comment — changes the binary; identical source gives
identical output.)

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,217,244 bytes | `2d2f12c709e2d9e68130cca512deccad1cd76c8b93eccdfbaaf2939ab6b99baa` |
| `butterscotch.xex` | 3,350,528 bytes | `c58371c6187b342c5c1a9b00c6e440c0412c922a9403a4b889fa1c502ddfdaad` |

`tools/xbox360/package.sh` was re-run against this build, and `dist/xbox360/butterscotch.xex`
hashes to `c58371c6…daad` — i.e. the package holds exactly this `.xex`.

### 5.14 Clean reproducible engine build — VERIFIED (2026-11-18, session final)

The build was repeated from a **fresh directory** after the application surface (D-029), audio
streaming (D-030), `sprite_create_from_surface` and multi-sampler shaders, the point-sampled
application-surface blit, and the VM unknown-function logs (D-031), to confirm the current source
still reproduces and that the package holds the exact new `.xex`.

**Configure (fresh directory):**

```sh
rm -rf <workspace>/engine-final5
cmake -S <workspace>/bs-src -B <workspace>/engine-final5 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<workspace>/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build <workspace>/engine-final5
```

Result: **success, no warnings or errors** (104/104 targets). A second, independent clean build in
`<workspace>/engine-repro` produced a **byte-identical** `butterscotch.xex`
(`cmp` reported no difference), which confirms reproducibility. The build is deterministic: an
unchanged tree reproduces the same bytes. Debug line info is retained even in Release, so a change
that shifts a source line — even a comment — changes the binary.

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,217,472 bytes | `34b3a943de9dfe16703ebbfb90ca66c3b26f1c9ed25ef7da067842fcd3811217` |
| `butterscotch.xex` | 3,366,912 bytes | `9595347eb9ac87ba6d8767d24c80723cd04a026b0e2047399767bf81a2276522` |

`tools/xbox360/package.sh <workspace>/engine-final5 <workspace>/dist-final` was run against this
build, and `dist-final/butterscotch.xex` hashes to `9595347e…6522` — i.e. the package holds exactly
this `.xex` (`cmp` reported no difference).

The `.xex` is a XEX2 image whose execution info carries title id `0x42535443` (`BSTC`) and version
`0.1.1.1`, as set by `xsdk_add_xex(butterscotch TITLE_ID 0x42535443 NAME "Butterscotch")`. The build
leaves `BUTTERSCOTCH_COMMIT_HASH`/`BUTTERSCOTCH_COMMIT_DATE` at their `unknown` default, because the
canonical configure command does not pass them; pass `-DBUTTERSCOTCH_COMMIT_HASH=$(git rev-parse HEAD)`
to stamp a build with its commit (which then also changes its bytes).

### 5.15 Clean reproducible engine build — VERIFIED (2026-11-19, input mapping + rumble + MPEG-1 video)

The build was repeated from a **fresh directory** after the controller→keyboard/mouse mapping
(D-033), rumble (D-034) and the MPEG-1 video backend (D-035, compiled with `-fno-fast-math`), to
confirm the current source reproduces and that the package holds the exact new `.xex`.

**Configure (fresh directory):**

```sh
rm -rf <workspace>/engine-video
cmake -S <workspace>/bs-src -B <workspace>/engine-video -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<workspace>/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build <workspace>/engine-video
```

Result: **success, no warnings or errors** (104/104 targets). A second, independent clean build in
`<workspace>/engine-video-b` produced a **byte-identical** `.xex` and ELF (`cmp` reported no
difference), confirming reproducibility.

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,423,288 bytes | `92f2f569a980b11113277055139e4fca0f0fb7625a3b8e21863733a6c1e182e3` |
| `butterscotch.xex` | 3,485,696 bytes | `6a0f071ab3e80e19f820f9cefb2b738ab380bd8e45cbf56a90b2f70fe09ca788` |

That table is the historical Milestone 5 video build. The current branch tip builds SHA-256
`4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14`.

`tools/xbox360/package.sh <workspace>/engine-video <workspace>/dist-video` was run against this
build, and `dist-video/butterscotch.xex` hashes to `6a0f071a…` — the package holds exactly this
`.xex` (`cmp` reported no difference). The `.xex` still carries title id `0x42535443` (`BSTC`).

The `mpeg1_video.c` object is the only one that gets `-fno-fast-math -ffp-contract=off` (a decoder
must use ordinary IEEE arithmetic); every other object keeps the engine flags. This is the only
binary-affecting change in this milestone beyond the new sources, and it is confirmed to be applied
after `-ffast-math` on the compile line.

## 6. Blockers

1. Physical-console results are user-reported only; the maintainer has not independently retested
   the corrected build. The user reports Deltarune is buggy and Pizza Tower is very slow/laggy with
   many visual bugs, so neither is ready to advertise as hardware-working.
2. Xenia Edge is smoke/capture evidence here and requires local config/patches plus
   `postprocess_antialiasing` off; root-window capture can be black while the guest advances, but
   child-window capture works after dismissing the Xenia profile dialog.
3. Audible audio and actual input effects remain unverified.
4. The blue triangular artifact in earlier Deltarune chapter-selector captures is gone in Xenia Edge
   after removing the redundant frame-start clear. The user reported it on hardware before this
   change, so a hardware recheck is still needed.
5. Release state is READY pending the repository PRIVATE-to-public flip.

## 7. Next actions (in order)

1. Recheck Deltarune on physical hardware to confirm the blue wedge is gone there too, and fix the
   other reported console visual bugs.
2. Optimize Pizza Tower's console performance and re-measure with a controlled fps test. Deltarune's
   fixed 30-second Xenia A/B (120 frames before, 240 after the frame-start clear removal) is an
   emulator-only measurement.
3. Verify Deltarune's chapter handoff with an in-game click and confirm the second `data.win` loads.
4. Verify audible audio and real button/stick effects on a usable emulator or console.
5. Update these docs with the results, then flip the repository public if desired.

## 8. Build and test commands (canonical)

See `docs/BUILDING.md`. The short forms:

```sh
# Host syntax check (probe and platform layer)
clang -fsyntax-only -std=c17 -Wall -Wextra -Werror -D__XSDK__ \
  -I$HOME/ref/xsdk/include tools/xbox360_probe/main.c
clang -fsyntax-only -std=c17 -Wall -Wextra -Werror -D__XSDK__ \
  -DENABLE_WAD14 -DENABLE_WAD16 -DENABLE_WAD17 -DENABLE_PHYSICS -DENABLE_FMOD \
  -I$HOME/ref/xsdk/include -Isrc -Isrc/xbox360 \
  -Ivendor/stb/ds -Ivendor/stb/vorbis -Ivendor/stb/image -Ivendor/box2d/include \
  src/xbox360/platform.c src/xbox360/x360_input.c src/xbox360/log.c src/xbox360/main.c

# Probe (needs toolchain + libxsdk.a)
cmake -S . -B build-xbox360 -G Ninja -DPLATFORM=xbox360 \
  -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN="$HOME/xsdk-gcc" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360

# Engine, native Xenos renderer (same toolchain). XSDK_TOOLCHAIN defaults to $HOME/xsdk-gcc.
cmake -S . -B build-xbox360-engine -G Ninja -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN="$HOME/xsdk-gcc" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360-engine
```

> **Verified engine build (2026-11-17):** the exact configure/build commands used, with the
> source tree copied to `<workspace>/bs-src` and built in `<workspace>/engine-build2`,
> are recorded in section 5.10. That build produced `butterscotch.xex` successfully.

---

## 9. Changed files (tracked in git history + this session)

Committed through `dbf402b`: project docs (`docs/*`, `AGENTS.md`), `deps/xsdk.rev`,
`CMakeLists.txt` Xbox 360 integration/probe path, `tools/xbox360_probe/main.c`,
`src/platformdefs.h` (`XBOX360`), guarded hooks in `src/loop.c`, Xbox 360 platform layer
and renderer skeleton in `src/xbox360/*`, and devcontainer/scripts.

This session (2026-11-17/18, commits on `xbox360`):

- `src/xbox360/x360_renderer.c` — defect fixes (page-index state instead of page pointers, fixing
  a use-after-free after capacity realloc; `textureSetStage` flushes before switching page;
  shader/white-texture leak fixes; user-surface render target refused) and one-time warnings on
  every still-unimplemented entry point (D-021).
- `src/xbox360/x360_renderer.c` — **text/font rendering** through the game font pipeline (D-024),
  **surfaces** as eDRAM regions with draw/copy/readback/write (D-025), and **textured primitives +
  `draw_vertex_buffer`** (D-026).
- `src/audio/xbox360/x360_audio_system.{h,c}` — **real** mixer, replacing the silent stub
  (D-020, D-023).
- `src/loop.c` — `options.parseAudo` is now also set for `USE_XBOX360_AUDIO`, so the embedded
  `AUDO` chunk is parsed on xbox360.
- `src/xbox360/main.c` — comment corrected: `textures.bin` is a PS Vita bundle and is not used on
  xbox360; only `data.win` (plus any files the game reads) is needed.
- `src/xbox360/x360_input.c` — controller GUID written with `snprintf` (warning fix).
- `tools/xbox360/package.sh`, `tools/xbox360/run.sh`, `tools/xbox360/README.txt` — test packaging
  and a path-configurable launcher (new).
- `.gitignore` — ignores `build-xbox360/`, `dist/`, `*.xex`, `*.elf`.
- `docs/PORTING_STATUS.md`, `docs/COMPATIBILITY.md`, `docs/DECISIONS.md` (D-020–D-026),
  `docs/BUILDING.md`, `docs/TESTING.md` (new), `README.md` — this update.

Hardening/performance changes committed in `0c775e0`: `src/xbox360/main.c` reports Windows to the VM
for the Deltarune chapter handoff;
`src/loop.c` gained quote-aware `game_change` argument parsing, path normalization and an
argument-array alias fix; `src/overlay_file_system.c` recognizes console volume prefixes;
`src/image/image_decoder.c` uses exact BZ2 lengths, caches decompressed QOI streams and zeroes
transparent RGB during decode; `src/xbox360/x360_renderer.c` lowers the decode reserve to 24 MB
and caches QOI streams per texture; verbose decode/page logs are opt-in on the console. The 2026-11-30
follow-up in `x360BeginFrame()` relies on the per-frame resolve clear and keeps only a first-frame
full-screen clear; in Xenia Edge this removed the Deltarune blue wedge and doubled the fixed-window
frame count (120 → 240 frames in 30 s). Hardware recheck is pending.

No upstream VM, parser or core renderer implementations were modified. The probe build,
`libxsdk.a` and the cross toolchain live outside the repository under `<workspace>/`.

**Local commits (this session, on top of `5a5baba`):**

| Commit | Subject |
|---|---|
| `8912f37` | `xbox360: fix renderer page-state lifetime and warn on unsupported features` |
| `cb79746` | `xbox360: real audio backend (Ogg/WAV decode, mixer, xSDK feeder thread)` |
| `7856414` | `xbox360: silence input GUID warning and correct the asset comment` |
| `55d4450` | `xbox360: test packaging and launch helpers` |
| `5085508` | `docs(xbox360): record audio backend, renderer fixes, packaging and test plan` |
| `2d20c35` | `docs(xbox360): record this session's local commit hashes` |
| `c64ae6c` | `docs(xbox360): use $HOME rather than a machine-specific toolchain path` |
| `6f20a9b` | `xbox360: implement text/font rendering (drawText, drawTextColor, drawTextUI)` |
| `ad8ef0f` | `xbox360: implement surfaces (eDRAM render targets, draw, copy, pixels)` |
| `970dd18` | `xbox360: fix textured primitives, add legacy UV remap and draw_vertex_buffer` |
| `71beaff` | `docs: record text, surfaces and primitive/vertex-buffer work (D-024..D-026)` |
| `f9b604e` | `docs: fix the host syntax-check command; record it as passing` |
| `cfe7ae6` | `xbox360: make a surface's texture current before draw_surface samples it` |
| `1b49e4f` | `docs: record the final clean build hashes (XEX 2cd55f3d..., 3,325,952 B)` |
| `4ecbab9` | `xbox360: run GameMaker shaders through an offline-compiled sidecar` |
| `338fa86` | `xbox360: fog, surface depth placement, and shaders on the primitive paths` |
| `0339b6c` | `docs: shaders (D-027), fog and surface depth (D-028)` |
| `fa6032b` | `docs: final clean build hashes, package and comment refresh` |
| `92b071b` | `docs: name the final docs commit in the session table` |
| `3a5837c` | `x360: implement sprite_create_from_surface and multi-sampler shaders` |
| `95d28d9` | `x360 audio: implement audio_create_stream / audio_destroy_stream` |
| `03ae0cc` | `x360: make application_surface a real surface` |
| `ac16bd3` | `x360: point-sample the application-surface blit` |
| `cf41f3f` | `x360: log unimplemented GameMaker functions to the title log` |
| `779036a` | `docs: application surface (D-029), audio streaming (D-030), VM logs (D-031), depth limit (D-032)` |

The row above is followed by a small commit that names itself in this table; `origin/xbox360`'s HEAD
is that commit.

The work is committed from the `<workspace>/bs-src` worktree, where git is reliable (the
workspace mount hangs on `git status`/`diff`/`commit`). The earlier work and all of the above are
**pushed to `origin/xbox360`**; see section 5.14 for the clean-build and package verification.

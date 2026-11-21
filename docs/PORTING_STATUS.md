# Porting Status

**Last updated:** 2026-11-21 (the **full Xbox 360 engine cross-compiles to a valid `.xex`**, two
**clean rebuilds are byte-identical**, and a native AArch64 Xenia Edge build runs it into the main
loop and renders real Undertale frames. A real-hardware startup freeze was reproduced in the
emulator and fixed in `11cfbba`; the Xenos black screen was fixed in `1da0d50`. A first physical-console test reported
upside-down textures and an intermittent uncleared screen; clip-space Y and full-target culling are
corrected in the current tree. The corrected build has not yet been tested on a physical console.)
**Branch:** `xbox360`
**HEAD:** branch tip; the renderer fix is `1da0d50 xbox360: fix black screen in Xenos default shader and surface blit`
**Current milestone:** 5 — first runtime verification. The engine `.xex`
(`PLATFORM=xbox360`, `BUTTERSCOTCH_XBOX360_ENGINE=ON`, `ENABLE_XBOX360_RENDERER=ON`) builds
reproducibly (SHA-256 `a8dfeb8046ec0337eca2a00995e927cd07a2b81db3464d9b54b255334b35d929`). On a
native AArch64 Xenia Edge build it loads Undertale, opens the display, initializes the renderer and
audio mixer, loads two rooms and dispatches ~2000 frames. Real Undertale frames are now rendered
and captured in Xenia Edge; audible audio, input mapping and physical-console rendering remain
unverified (sections 6–7; see `TESTING.md` §"Emulator verification" and §"Black-screen diagnosis").

---

## 1. Pinned revisions

| Dependency | Revision | Date | Location |
|---|---|---|---|
| Butterscotch | `af7f70188d128815ca7ed8c52f9e93fb8d939d39` | 2026-11-14 | working repository, branch `xbox360` |
| xSDK | `ade2c81d914634834d77394c5d9f8c4575f395bc` | 2026-11-14 | external clone; consumed via `<xsdk>/cmake/xsdk.cmake` |
| Toolchain | binutils 2.47, GCC 15.3.0, newlib 4.6.0.20260123 | — | built by xSDK `tools/toolchain/build.sh`, target `powerpc-xsdk-elf` |

Upstream history is preserved: `upstream = https://github.com/ButterscotchRunner/Butterscotch`,
remote `upstream/main` at the pinned commit.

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
- xSDK: pinned commit `ade2c81d914634834d77394c5d9f8c4575f395bc` (`$HOME/ref/xsdk`), also
  copied to `/tmp/opencode/ref/xsdk` where it is built.
- Toolchain: relocated to `/tmp/opencode` (no quirk) and **built to completion** there:
  `PREFIX=/tmp/opencode/xsdk-gcc WORK=/tmp/opencode/xsdk-gcc-work JOBS=2 bash /tmp/opencode/ref/xsdk/tools/toolchain/build.sh`.
  Installed and verified: binutils **2.47** (`GNU ld (GNU Binutils) 2.47.20260726`),
  GCC **15.3.0** (`powerpc-xsdk-elf-gcc (GCC) 15.3.0`), newlib **4.6.0**
  (`_NEWLIB_VERSION "4.6.0"`). Live prefix `/tmp/opencode/xsdk-gcc`; the old empty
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
- No physical Xbox 360 and no working Xenia environment here. Anything needing the
  console is **unverified** and is labelled as such.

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
- [x] xSDK cloned/checked out at the pinned commit (`ade2c81…`) under `/tmp/opencode/ref/xsdk`
      and its `powerpc-xsdk-elf` cross toolchain built to completion.
- [x] `build/libxsdk.a` built (4,343,914 bytes) and the host shader compiler
      `build/host/libxsc.so` built.
- [x] **Milestone 1 minimal XEX built with xSDK**: `tools/xbox360_probe/main.c` packaged to
      `butterscotch_probe.xex` (397,312 bytes, valid `XEX2` header).
- [ ] Host desktop build linked end to end (host is Android; pre-existing GL link issue noted).
- [x] Milestone 3 renderer **implementation written and cross-compiled** (PowerPC; links into
      the engine `.xex` — section 5.10; **not yet run** on emulator/console).
      `src/xbox360/x360_renderer.c` (≈67 KB, single source with no per-function `#ifdef`s) now
      implements the full `Renderer` vtable:
      - **Page upload**: `DataWin_loadTxtrIfNeeded` → optional external file → `ImageDecoder_decodeToRgba`
        (wuffs/bzip2) → tiled `XSDK_FORMAT_R8G8B8A8` texture (`xsdk_texture_create`/`_upload`),
        then `xsdk_gpu_invalidate`. POT pages use `XSDK_ADDRESS_WRAP`, non-POT `XSDK_ADDRESS_CLAMP`;
        point/linear filter from `renderer->texFilter`; one shared 1×1 white texture for
        untextured draws.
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
        implemented through an offline sidecar (D-027) and fog is implemented in the default
        shaders (D-028); a shader the sidecar could not compile is dropped at draw time, never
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
- [x] Milestone 3 shaders and build wiring: `src/xbox360/shaders/x360.{vert,frag}` (GLSL 450,
      push-constant MVP, world-view and fog range; fragment alpha test and fog colour) and
      `xsdk_add_shaders(butterscotch …)` in the `PLATFORM=xbox360` CMake branch, generated for
      every xbox360 build because the renderer source is globbed in either way.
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
- [x] Milestone 3 fog (D-028): the default vertex shader computes the depth-based fog factor and
      the fragment shader mixes `gm_FogColour`; `gpu_set_fog` stores the range and flushes.
      `x360GpuSetFog` was previously a silent no-op.
- [x] Milestone 4 — **real audio backend** (`src/audio/xbox360/x360_audio_system.{h,c}`, D-020).
      No silent stub remains: the backend decodes whole assets to PCM on the main thread (Ogg
      Vorbis via `stb_vorbis`; PCM/float WAV including `WAVE_FORMAT_EXTENSIBLE`), mixes 32 voices
      with linear-interpolation resampling to 48 kHz, per-voice gain/pitch/pan/fades and seamless
      looping, and feeds 256-sample 6-channel float frames to xSDK from a dedicated feeder thread
      (`xsdk_audio_open`/`next_frame`/`queue_frame`/`close`). An `RTL_CRITICAL_SECTION` guards the
      voice pool and an LRU refcounted decode cache. Embedded `AUDO`, external files and
      `playEncoded` are implemented; `AGRP` groups load from `audiogroup<N>.dat` (D-023);
      streaming is the one unsupported path and logs. `src/loop.c` now sets `options.parseAudo`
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
PREFIX=/tmp/opencode/xsdk-gcc WORK=/tmp/opencode/xsdk-gcc-work JOBS=2 \
  bash /tmp/opencode/ref/xsdk/tools/toolchain/build.sh
```

Result: **success**, all stages installed at `/tmp/opencode/xsdk-gcc`. Verified:

```sh
/tmp/opencode/xsdk-gcc/bin/powerpc-xsdk-elf-ld  --version  # GNU ld (GNU Binutils) 2.47.20260726
/tmp/opencode/xsdk-gcc/bin/powerpc-xsdk-elf-gcc --version  # powerpc-xsdk-elf-gcc (GCC) 15.3.0
grep _NEWLIB_VERSION …/powerpc-xsdk-elf/include/_newlib_version.h  # 4.6.0
```

Logs under `/tmp/opencode/xsdk-gcc-work/logs/`. The full C++ runtime (`gcc-stage2`) was
**not** built; a C-only `libstdc++.a` placeholder satisfies xSDK's hardcoded `-lstdc++`
for the C-only probe/engine link.

### 5.5 xSDK library build

```sh
make -C /tmp/opencode/ref/xsdk TOOLCHAIN=/tmp/opencode/xsdk-gcc/bin/powerpc-xsdk-elf-
```

Result: **success**. `build/libxsdk.a` = 4,343,914 bytes; host shader compiler
`build/host/libxsc.so` also built (needed by `xsdk_add_shaders`).

### 5.6 Milestone 1 probe XEX (PowerPC + XEX packaging)

`tools/xbox360_probe/main.c` was cross-compiled and packaged:

```sh
# compile with the xsdk toolchain, link libxsdk.a, then:
python3 /tmp/opencode/ref/xsdk/tools/elf2xex.py probe.elf butterscotch_probe.xex
```

Result: **`butterscotch_probe.xex`, 397,312 bytes, header magic `XEX2`** (verified with
`od`). `xenia_scan.py` over the ELF reports only three Xenia-skipped instructions in newlib
`_dtoa_r`/`plan_values` (expected, not a port defect). This is **cross-compiled**, not
emulator- or console-tested.

### 5.7 Engine CMake configure (cross)

```sh
cmake -S <repo> -B /tmp/opencode/engine-build -G Ninja \
  -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc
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
uncommitted changes, was copied to `/tmp/opencode/bs-src` and archived:

```sh
tar -C /tmp/opencode/bs-src -czf /tmp/opencode/backup/butterscotch-360-worktree-<ts>.tar.gz .
# 6.2 MB; the original /root tree is untouched. The copy excludes only src/android
# (upstream-only, not compiled for xbox360), .git and the generated build dirs.
```

**Configure:**

```sh
cmake -S /tmp/opencode/bs-src -B /tmp/opencode/engine-build2 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
```

Configure: **success** (6.2 s; GCC 15.3.0 cross-compiler identified). `xsdk_add_shaders`
generated `butterscotch_shaders.h` (4,713 bytes).

**Build:**

```sh
cmake --build /tmp/opencode/engine-build2      # == ninja -j4
```

Result: **build succeeds, exit 0** — 102 objects compiled, executable linked, `.xex`
packaged. Exactly **one** source error had to be fixed first (below). The only warning is a
`-Wstringop-truncation` on `src/xbox360/x360_input.c:97` (a bounded `strncpy` of a 63-byte
GUID into a 64-byte field; benign).

Artifacts in `/tmp/opencode/engine-build2/`:

| Artifact | Size | Check |
|---|---|---|
| `butterscotch` (ELF) | 5,052,832 bytes | `readelf`: `PowerPC`, type `EXEC`, entry `0x822cff80` |
| `butterscotch.xex` | 3,190,784 bytes | header magic `XEX2` |

`xenia_scan.py` (run automatically by `xsdk_add_xex`) reports **694 instructions Xenia skips**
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
rm -rf /tmp/opencode/engine-final2
cmake -S /tmp/opencode/bs-src -B /tmp/opencode/engine-final2 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/engine-final2
```

Result: **success, no warnings or errors**, and the outputs are **byte-identical** to the
incremental build, which confirms reproducibility:

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,217,124 bytes | `aa834b291a1568e757cfc5e75b938caeda133fb5a856500338a5de831ec9856f` |
| `butterscotch.xex` | 3,325,952 bytes | `2cd55f3d675b08833cf7ffb34f63cc62d876a9159a6396f83e32e7da2387f7e8` |

The `.xex` header is `XEX2`. `xsdk_add_xex` runs `xenia_scan.py`, which reports the same 694
skipped instructions (D-022). See `docs/TESTING.md` for the ordered smoke test to run on
hardware.

### 5.13 Clean reproducible engine build — VERIFIED (2026-11-18, final)

The build was repeated once more from a **fresh directory** after the GameMaker shader runtime
(D-027), fog and the surface depth-base / primitive-shader fixes (D-028), to confirm the current
source still reproduces and that the package holds the exact new `.xex`.

**Configure (fresh directory):**

```sh
rm -rf /tmp/opencode/engine-final4
cmake -S /tmp/opencode/bs-src -B /tmp/opencode/engine-final4 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/engine-final4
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
rm -rf /tmp/opencode/engine-final5
cmake -S /tmp/opencode/bs-src -B /tmp/opencode/engine-final5 -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/engine-final5
```

Result: **success, no warnings or errors** (104/104 targets). A second, independent clean build in
`/tmp/opencode/engine-repro` produced a **byte-identical** `butterscotch.xex`
(`cmp` reported no difference), which confirms reproducibility. The build is deterministic: an
unchanged tree reproduces the same bytes. Debug line info is retained even in Release, so a change
that shifts a source line — even a comment — changes the binary.

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,217,472 bytes | `34b3a943de9dfe16703ebbfb90ca66c3b26f1c9ed25ef7da067842fcd3811217` |
| `butterscotch.xex` | 3,366,912 bytes | `9595347eb9ac87ba6d8767d24c80723cd04a026b0e2047399767bf81a2276522` |

`tools/xbox360/package.sh /tmp/opencode/engine-final5 /tmp/opencode/dist-final` was run against this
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
rm -rf /tmp/opencode/engine-video
cmake -S /tmp/opencode/bs-src -B /tmp/opencode/engine-video -G Ninja \
  -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/engine-video
```

Result: **success, no warnings or errors** (104/104 targets). A second, independent clean build in
`/tmp/opencode/engine-video-b` produced a **byte-identical** `.xex` and ELF (`cmp` reported no
difference), confirming reproducibility.

| Artifact | Size | sha256 |
|---|---|---|
| `butterscotch` (ELF) | 5,423,288 bytes | `92f2f569a980b11113277055139e4fca0f0fb7625a3b8e21863733a6c1e182e3` |
| `butterscotch.xex` | 3,485,696 bytes | `6a0f071ab3e80e19f820f9cefb2b738ab380bd8e45cbf56a90b2f70fe09ca788` |

`tools/xbox360/package.sh /tmp/opencode/engine-video /tmp/opencode/dist-video` was run against this
build, and `dist-video/butterscotch.xex` hashes to `6a0f071a…` — the package holds exactly this
`.xex` (`cmp` reported no difference). The `.xex` still carries title id `0x42535443` (`BSTC`).

The `mpeg1_video.c` object is the only one that gets `-fno-fast-math -ffp-contract=off` (a decoder
must use ordinary IEEE arithmetic); every other object keeps the engine flags. This is the only
binary-affecting change in this milestone beyond the new sources, and it is confirmed to be applied
after `-ffast-math` on the compile line.

## 6. Blockers

1. **No physical console (current blocker).** A native AArch64 Xenia Edge build with software
   Vulkan is available here, but there is no Xbox 360. Cross-compilation, boot, room loading and
   the basic rendering path are verified in the emulator; **physical-console behaviour is not**.
   The incremental rendering tests (filtering, blending, alpha test, depth, culling) are still
   **pending a console** and must not be reported as passing until they have actually run there.
2. **Renderer is emulator-verified, not console-verified.** It links into the engine `.xex` and
   now draws real Undertale frames in Xenia Edge, including the application-surface blit.
   Surfaces / render-target switching, `surface_get_pixels`/`set_pixels`, text/fonts,
   `draw_vertex_buffer` (D-024..D-026), GameMaker shaders through the offline sidecar (D-027), fog
   (D-028), the application surface (D-029), `sprite_create_from_surface` and multi-sampler shaders
   are now **implemented**; a GameMaker shader the sidecar could not compile is dropped at draw time
   rather than silently faked (D-021). Depth/stencil *surfaces* (a per-surface depth target) and
   full-screen surfaces as render targets are not supported, and are logged (D-029). MRT is not
   applicable to GMS 1.4. `ENABLE_XBOX360_RENDERER` stays opt-in.
3. **Audio is implemented but unverified.** `src/audio/xbox360/` is a real mixer (D-020), not a
   stub, but it has never run, so no playback, pitch, loop or mixing behaviour is verified.
   Streaming (`audio_create_stream`/`audio_destroy_stream`) is implemented with a per-voice
   incremental decoder and a bounded window, decoded on the feeder thread (D-030), but it too is
   unrun.
4. **Git/repo tooling unreliable on the workspace mount.** `git status`/`diff` time out or
   hang and a prior `git commit` failed with index errors. A copy of `.git` was made into the
   `/tmp` tree so commits can be attempted from a reliable filesystem (section 7).

## 7. Next actions (in order)

1. **Run the engine image (current blocking step).** The engine now cross-compiles
   (section 5.10); the next step is to actually run `butterscotch.xex` under Xenia (on a
   supported host) or on a console. Only that moves the renderer from *cross-compiled* to
   *emulator*/*console* verified. Then test rendering incrementally, in this order, fixing
   defects as they appear: **clear/present → textured quad → texture filtering → blending →
   alpha test → depth → culling.** Add a small self-test draw (or extend
   `tools/xbox360_probe`) that exercises each path so the result is observable rather than
   inferred.
2. **Iterate Milestone 3.** The GameMaker shader system is implemented as an offline sidecar
   (D-027): `tools/xbox360/gm_shaders.py` compiles the game's GLSL ES to Xenos microcode ahead of
   time and the runtime binds it. It has only been exercised against synthetic GameMaker-style
   shaders, so the next step is to run it against a real title's `data.win` on a host with the
   pinned compiler and record which constructs compile, then run the title with the generated
   `data.x360shaders` sidecar. Fog is implemented in the default shaders (D-028). Keep changes
   isolated to `src/xbox360/`.
3. **Verify the newly implemented paths on hardware.** In order, and recording each result:
   the application surface (the room fills the screen at the game's aspect ratio, and
   `draw_surface(application_surface)`/`surface_getpixel(application_surface)` sample the room);
   the GUI letterbox (GUI and room share the same rectangle); `sprite_create_from_surface`
   (the baked sprite draws and `sprite_delete` frees it); multi-sampler shaders
   (`texture_set_stage` + `shader_get_sampler_index`); and audio streaming
   (`audio_create_stream`/`audio_destroy_stream`). Any that fail should be fixed against the
   reference backend, then re-tested.
4. **Verify the audio backend on hardware.** It is implemented (D-020) but unrun: confirm
   output, pitch, looping, fades, group gain and simultaneous voices against the desktop build,
   and check the feeder thread starts and stops cleanly at title exit.
5. After each verifiable step, update `PORTING_STATUS.md`, `COMPATIBILITY.md`,
   `ARCHITECTURE.md`/`DECISIONS.md` as needed, and commit logically scoped changes from a
   healthy git environment.

**Explicit next action:** with no emulator/console available in this environment, the next
verifiable step is to run `butterscotch.xex` under Xenia on a supported host (or on a console) and
exercise the renderer in the order above; until then all rendering behaviour is **unverified**.
The uncommitted Xbox 360 work has since been committed and pushed to `origin/xbox360` from the
`/tmp/opencode/bs-src` worktree (section 5.14); continue committing there.

---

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
> source tree copied to `/tmp/opencode/bs-src` and built in `/tmp/opencode/engine-build2`,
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

No upstream VM, parser or core renderer implementations were modified. The probe build,
`libxsdk.a` and the cross toolchain live outside the repository under `/tmp/opencode/`.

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

The work is committed from the `/tmp/opencode/bs-src` worktree, where git is reliable (the
workspace mount hangs on `git status`/`diff`/`commit`). The earlier work and all of the above are
**pushed to `origin/xbox360`**; see section 5.14 for the clean-build and package verification.

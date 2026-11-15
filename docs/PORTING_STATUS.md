# Porting Status

**Last updated:** 2026-11-15 (session resumed; toolchain build in progress)
**Branch:** `xbox360`
**Current milestone:** 2 — Platform layer (implemented, cross build pending)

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

- Host: Android/Termux, aarch64, 8 cores, ~1.9 GB RAM, 84 GB free.
- Host compiler: clang 21.1.8 (`gcc`/`g++` are clang symlinks).
- Installed for the build: `cmake 4.3.4`, `ninja`, `bison`, `flex`, `texinfo`,
  `libmpc`, `libgmp`, `libmpfr`, `patch`, `curl`, `xz-utils`.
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
- [x] Network access and host tooling verified.
- [x] xSDK cloned and audited (README, GETTING_STARTED, GUIDE, PITFALLS, PARITY,
      HARDWARE, headers, samples `hello`/`triangle`/`sound`, CMake integration).
- [x] Butterscotch audited (CMake structure, platform interface, renderer/audio/file
      interfaces, `loop.c` selection logic, `switch`/`vita`/`ps2` backends).
- [x] Mandatory documents created: `PORTING_SPEC.md`, `PORTING_STATUS.md`,
      `ARCHITECTURE.md`, `DECISIONS.md`, `COMPATIBILITY.md`, `MEMORY.md`.
- [x] xSDK pin recorded in `deps/xsdk.rev`; update procedure in `ARCHITECTURE.md`.
- [x] `PLATFORM=xbox360` CMake integration:
      - requires `<xsdk>/cmake/xsdk.cmake` (fails with a clear message otherwise);
      - forces GL renderers off, `VIDEO_BACKEND=none`, `AUDIO_BACKEND=xbox360`;
      - builds the self-checking probe with `xsdk_add_xex()`;
      - has a gated full-engine branch (`BUTTERSCOTCH_XBOX360_ENGINE=ON`) that is not
        yet expected to link.
- [x] `tools/xbox360_probe/main.c`: GPU open, 720p present, resolve, pixel readback,
      PASS/FAIL checks, 180 frames or Back, clean shutdown.
- [x] `docs/BUILDING.md` with host, probe and toolchain commands.
- [x] Milestone 1 committed as `12fab06` (probe, CMake integration, documents).
- [x] Milestone 2 platform layer:
      - `src/xbox360/main.c`: fixed console configuration (`game:/data.win`,
        `OS_XBOX360`, in-memory DataWin load); currently selects the no-op renderer
        until the Xenos renderer exists.
      - `src/xbox360/platform.c`: GPU/display lifetime, 720p presentation, eDRAM
        resolve and present, frame acquisition for the renderer, terminate handling,
        millisecond-granularity frame pacing.
      - `src/xbox360/x360_input.c`: four `XamInputGetState` slots mapped to the
        upstream gamepad state, including analog triggers and pressed/released edges.
      - `src/xbox360/log.c`: plain-text `platformLog` through `xsdk_log_write_bytes`
        (no ANSI escapes in the console log).
      - `src/xbox360/x360_platform.h`: internal renderer/platform present contract.
      - `src/platformdefs.h`: `XBOX360` added to `enum GraphicsAPI`.
- [x] CMake bootstrap path: `PLATFORM=xbox360` engine builds use the no-op renderer
      until `X360Renderer_create()` exists; the audio backend is declared but not
      enabled until `src/audio/xbox360` exists, so audio intentionally falls back to
      the upstream no-op audio system.
- [x] Milestone 3 preparation (host-only): `src/xbox360/x360_renderer.{h,c}` skeleton
      with complete vtable stubs and basic frame acquire/eDRAM target setup; guarded
      `ENABLE_XBOX360_RENDERER` selection hooks added in `src/loop.c` and `src/xbox360/main.c`
      (bootstrap still forces no-op). Host syntax check: `clang -fsyntax-only ... src/xbox360/x360_renderer.c` → exit 0.
- [ ] Minimal XEX built with xSDK (blocked on the toolchain build).
- [ ] Host desktop build linked end to end (host is Android; see section 5).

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

### 5.4 Toolchain build

```sh
PREFIX=$HOME/xsdk-gcc WORK=$HOME/xsdk-gcc-work JOBS=3 \
  bash $HOME/ref/xsdk/tools/toolchain/build.sh
```

First attempt (15:27–15:51): binutils (~29 MB) and GCC (~101 MB) downloaded and
checksum-verified; the newlib download from `sourceware.org` failed with
`curl: (28) Connection timed out after 300002 milliseconds`. The script exited with code
28 before any compile step.

Recovery (15:54): fetched the pinned archive from `https://mirrors.kernel.org/sourceware/newlib/`,
verified the script's SHA-256 (`6ff27e3b…` → OK), placed it in `$WORK/src`, and restarted
the script. Binutils completed (`binutils.done` stamped 16:07).

Build attempts have been cancelled repeatedly by session/server or device restarts
(device instability during long builds). The script reuses completed stages
(`binutils.done`) and re-runs `gcc-stage1` (no `.done` stamp yet), but `make` can reuse
existing objects in `$HOME/xsdk-gcc-work/build/gcc-stage1` (411 `.o` files observed at
17:28), so progress is partially incremental across restarts. Current run: started 17:33
with `JOBS=1`, same `PREFIX`/`WORK` (`nohup`, `gcc-stage1` make in progress). For
stability it was made slower without restart by applying `renice -n 19` and `ionice -c 3`
to active build processes (future restarts should prefer `nice -n 19 ionice -c 3 ...`).
**No completed toolchain yet.** Full output is captured in `$HOME/toolchain-build.log`. If
the device restarts, restart (preferably `nice -n 19 ionice -c 3 JOBS=1 ...`) and update
this section.

Separately (host, independent of the cross toolchain), `make -C $HOME/ref/xsdk -j2 build/host/libxsc.so`
completed successfully on 2026-11-15 and produced `build/host/libxsc.so` (~1.7M).

### 5.5 Platform-layer syntax check (host)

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

### 5.6 Host CMake re-check after the CMake changes

```sh
cmake -S . -B build-host -G Ninja -DBACKEND=noop -DENABLE_NOOP_RENDERER=ON \
  -DENABLE_LEGACY_GL=OFF -DENABLE_MODERN_GL=OFF -DVIDEO_BACKEND=none \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-host -j3
```

Configure: **success**. Build: **same pre-existing failure** as section 5.3 — 20 undefined
GL symbols from `src/gl_common/gl_common.c` on Android/Termux. The `XBOX360` enum addition
and the CMake changes did not introduce new diagnostics.

## 6. Blockers

1. **Toolchain build not finished / unstable host.** Until `powerpc-xsdk-elf-gcc` and
   `xsdk/build/libxsdk.a` exist, there is no cross build and no XEX. The first attempt
   failed on a newlib download timeout (exit 28); recovery completed binutils but
   `gcc-stage1` has been interrupted repeatedly by session/server/device restarts on this
   Android/Termux device. Likely contributors (not definitively proven without kernel/OOM
   logs): memory pressure during GCC compilation, sustained CPU/thermal load, or Android
   killing the session/process. Mitigations in use: `JOBS=1`, reuse of completed stages and
   existing gcc-stage1 objects, `nohup`, swap present (~4Gi), and lowered scheduling/IO
   priority (`nice -n 19`, `ionice -c 3`) on the active build (slower, more stable).
   Current run: 17:33, `gcc-stage1` make in progress. Continuation is possible but may
   require multiple restarts; a more capable Linux host (or prebuilt `powerpc-xsdk-elf`
   toolchain) would be more reliable. Android/Termux as the full bootstrap host remains
   unproven.
2. **Renderer absent.** The engine bootstrap uses the no-op renderer, so it can prove
   DataWin parsing, the VM and platform lifetime, but it draws nothing. Milestone 3 must
   implement `src/xbox360/x360_renderer.c` before any graphical claim.
3. **Audio absent.** `AUDIO_BACKEND=xbox360` has no sources yet and deliberately falls
   through to the upstream no-op audio system.
4. **Shader tooling partly absent.** `xsdk_add_shaders()` needs glslang (and glslang-xenon
   for HLSL) and xost's host compiler library. `make -C $HOME/ref/xsdk -j2 build/host/libxsc.so`
   completed successfully on 2026-11-15 (host `gcc`, `build/host/libxsc.so` ~1.7M).
   glslang/glslang-xenon are still not obtained. Not needed for the probe (no shaders),
   but required from Milestone 3.
5. **No console or emulator.** Everything above is host-only or unbuilt.

## 7. Next actions (in order)

1. Wait for the toolchain script; record its real outcome. If binutils/GCC fails, capture
   the failing phase and log. The sources are already local, so reruns skip downloads.
2. Build xSDK (`make -C "$HOME/ref/xsdk"`) to produce `build/libxsdk.a`.
3. Cross-compile the probe and fix the first PowerPC compile issues.
4. Cross-compile the engine bootstrap with `BUTTERSCOTCH_XBOX360_ENGINE=ON` and fix platform
   integration issues (no renderer output yet).
5. Implement Milestone 3: `src/xbox360/x360_renderer.c` (clear, textured quad, texture
   pages), add the `XBOX360` branch to `loop.c`, switch `main.c` from `NOOP` to `XBOX360`,
   and add the clear/present compatibility row.
6. Implement the audio backend, then enable `USE_XBOX360_AUDIO`.
7. Keep `PORTING_STATUS.md`, `COMPATIBILITY.md` and `MEMORY.md` current after each step.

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
  -DCMAKE_TOOLCHAIN_FILE=$HOME/ref/xsdk/cmake/xsdk.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360

# Engine bootstrap (no-op renderer; expects the same toolchain)
cmake -S . -B build-xbox360-engine -G Ninja -DPLATFORM=xbox360 \
  -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DCMAKE_TOOLCHAIN_FILE=$HOME/ref/xsdk/cmake/xsdk.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360-engine
```

---

## 9. Changed files so far

- `AGENTS.md` (project instructions, provided)
- `docs/PORTING_SPEC.md` (provided)
- `docs/PORTING_STATUS.md`, `docs/ARCHITECTURE.md`, `docs/DECISIONS.md`,
  `docs/COMPATIBILITY.md`, `docs/MEMORY.md`, `docs/BUILDING.md` (new)
- `deps/xsdk.rev` (new pin)
- `CMakeLists.txt` (`PLATFORM=xbox360` integration; no-op bootstrap renderer for the
  engine; desktop paths unchanged)
- `tools/xbox360_probe/main.c` (new)
- `src/xbox360/main.c`, `platform.c`, `log.c`, `x360_input.c`, `x360_input.h`,
  `x360_platform.h` (Milestone 2 platform layer)
- `src/xbox360/x360_renderer.h`, `x360_renderer.c` (Milestone 3 skeleton: full vtable
  stubs, frame acquire/target setup via `X360_presentBegin`/`xsdk_gpu_set_target`, resolve
  delegated to `platformSwapBuffers`; host syntax-checked, **not enabled/wired in build**)
- `src/platformdefs.h` (`XBOX360` enum value)
- `src/loop.c` (excludes `PLATFORM_XBOX360` from POSIX crash-signal handler; adds guarded
  `ENABLE_XBOX360_RENDERER` include/creation hook for Milestone 3, inactive in bootstrap)
- `src/xbox360/main.c` (selects `XBOX360` renderer when `ENABLE_XBOX360_RENDERER` is
  defined, else `NOOP` bootstrap)
- No upstream VM, parser or renderer implementation modified (only guarded selection glue).

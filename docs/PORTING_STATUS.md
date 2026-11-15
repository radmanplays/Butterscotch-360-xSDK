# Porting Status

**Last updated:** 2026-11-15
**Branch:** `xbox360`
**Current milestone:** 1 — Audit and project setup (in progress)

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

At 2026-11-15 15:45: binutils and GCC archives downloaded (GCC ~101 MB); newlib
downloading. No compile step has run. **No result yet.**

## 6. Blockers

1. **Toolchain build not finished.** Until `powerpc-xsdk-elf-gcc` and
   `xsdk/build/libxsdk.a` exist, there is no cross build and no XEX.
   Android/Termux as the host is unproven for this bootstrap.
2. **Shader tooling absent.** `xsdk_add_shaders()` needs glslang (and glslang-xenon for
   HLSL) and xost's `build/host/libxsc.so`. Not needed for the probe (no shaders), but
   required from Milestone 3.
3. **No console or emulator.** Everything above is host-only or unbuilt.

## 7. Next actions (in order)

1. Wait for the toolchain script; record its real outcome. If it fails, capture the
   failing phase and log, and try the documented Debian/WSL path or a Linux container if
   available.
2. Build xSDK (`make`) to produce `build/libxsdk.a`.
3. Cross-compile the probe and fix any portability issues (this is the first real
   `powerpc-xsdk-elf` compile).
4. Implement Milestone 2: `src/xbox360/main.c`, `platform*` functions, logging, input,
   display open/close. Then Milestone 3: clear/present renderer.
5. Only after renderer and audio backends exist, enable `BUTTERSCOTCH_XBOX360_ENGINE`.
6. Keep `PORTING_STATUS.md`, `COMPATIBILITY.md` and `MEMORY.md` current after each step.

---

## 8. Build and test commands (canonical)

See `docs/BUILDING.md`. The short forms:

```sh
# Host syntax/configure check
clang -fsyntax-only -std=c17 -Wall -Wextra -Werror -D__XSDK__ \
  -I$HOME/ref/xsdk/include tools/xbox360_probe/main.c

# Probe (needs toolchain + libxsdk.a)
cmake -S . -B build-xbox360 -G Ninja -DPLATFORM=xbox360 \
  -DCMAKE_TOOLCHAIN_FILE=$HOME/ref/xsdk/cmake/xsdk.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360
```

---

## 9. Changed files so far

- `AGENTS.md` (project instructions, provided)
- `docs/PORTING_SPEC.md` (provided)
- `docs/PORTING_STATUS.md`, `docs/ARCHITECTURE.md`, `docs/DECISIONS.md`,
  `docs/COMPATIBILITY.md`, `docs/MEMORY.md`, `docs/BUILDING.md` (new)
- `deps/xsdk.rev` (new pin)
- `CMakeLists.txt` (added `PLATFORM=xbox360` integration; desktop paths unchanged)
- `tools/xbox360_probe/main.c` (new)
- No upstream engine source modified yet.

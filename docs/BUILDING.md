# Building the Xbox 360 Port

Commands are written for a POSIX shell. On Termux, `$HOME` is inside the app sandbox;
the examples use `$HOME/ref`.

## 1. Prerequisites

- xSDK's toolchain for `powerpc-xsdk-elf` (binutils 2.47, GCC 15.3.0, newlib
  4.6.0.20260123), built by xSDK's `tools/toolchain/build.sh` and installed to
  `$HOME/xsdk-gcc` by default.
- xSDK at the pinned revision, built once so that `build/libxsdk.a` exists.
- CMake 3.25+ and Ninja.
- For titles with GLSL/HLSL shaders: `glslang` (and `glslang-xenon` for HLSL) plus
  xSDK's xost build, `build/host/libxsc.so`.

### 1.1 GitHub Codespaces / devcontainer

This repo includes `.devcontainer/` for continuing the port in GitHub Codespaces (or a
local VS Code devcontainer). The container installs host build packages but does **not**
build the cross toolchain or xSDK automatically (they are large and long-running).

After the container is created:

```sh
export XSDK_ROOT="${XSDK_ROOT:-$HOME/xsdk}"
git clone https://github.com/xenosworks/xsdk "$XSDK_ROOT"
git -C "$XSDK_ROOT" checkout 9e6de98f6b5d737bce0fecd2864edae94bdd2637

PREFIX="${XSDK_PREFIX:-$HOME/xsdk-gcc}" WORK="${XSDK_WORK:-$HOME/xsdk-gcc-work}" JOBS=$(nproc) \
  bash "$XSDK_ROOT/tools/toolchain/build.sh"

make -C "$XSDK_ROOT" -j"$(nproc)" build/libxsdk.a build/host/libxsc.so
```

Then use `-DCMAKE_TOOLCHAIN_FILE="$XSDK_ROOT/cmake/xsdk.cmake"` for probe/engine builds
(sections 2–3). Cross-compiles are produced in the Codespace; physical Xbox 360 testing
still requires console hardware. Keep `deps/xsdk.rev` and `docs/PORTING_STATUS.md` in
sync with the revisions actually used.

```sh
git clone https://github.com/xenosworks/xsdk "$HOME/ref/xsdk"
git -C "$HOME/ref/xsdk" checkout 9e6de98f6b5d737bce0fecd2864edae94bdd2637

# Toolchain (long; see xSDK docs/GETTING_STARTED.md for host requirements).
PREFIX="$HOME/xsdk-gcc" WORK="$HOME/xsdk-gcc-work" JOBS=3 \
    bash "$HOME/ref/xsdk/tools/toolchain/build.sh"

# xSDK itself: produces build/libxsdk.a.
make -C "$HOME/ref/xsdk" -j4
```

If `sourceware.org` times out while fetching newlib, place the same archive in
`$WORK/src/newlib-4.6.0.20260123.tar.gz` from a sourceware mirror (for example
`https://mirrors.kernel.org/sourceware/newlib/`) and rerun the script; it verifies the
archive's SHA-256 and skips downloads that are already present.

## 2. Milestone 1 probe (no Butterscotch engine code)

This is what `PLATFORM=xbox360` builds until the Xenos renderer is wired in. It opens the
GPU and display, resolves a cleared frame, reads a pixel back, and logs PASS/FAIL.

```sh
cmake -S . -B build-xbox360 -G Ninja \
  -DPLATFORM=xbox360 \
  -DCMAKE_TOOLCHAIN_FILE="$HOME/ref/xsdk/cmake/xsdk.cmake" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360
# -> build-xbox360/xbox360_probe.xex
```

Deploy the `.xex` and its log to a writable drive the console can see. xSDK writes
`<title>.log` (here `xbox360_probe.log`) next to the executable on `game:\`; with
`net_log.txt` beside the `.xex`, xSDK streams the same lines to `tools/net_log.py` on a
PC. See xSDK `docs/GETTING_STARTED.md`.

The probe exits after 180 frames or when Back is pressed. Its exit status is 0 only if
every check passed; the last log line reports the counts.

## 3. Engine (native Xenos renderer)

The engine target is gated behind `BUTTERSCOTCH_XBOX360_ENGINE=ON`. Add
`-DENABLE_XBOX360_RENDERER=ON` to build and select the native Xenos renderer; without it the
build selects the upstream no-op renderer, which is still useful for exercising DataWin
parsing, the VM, input polling and presentation pacing without drawing.

`-DXSDK_TOOLCHAIN=<prefix>` overrides the toolchain location (CMake's cache default is
`$ENV{HOME}/xsdk-gcc`), which is how a toolchain built elsewhere is used.

```sh
cmake -S . -B build-xbox360-engine -G Ninja \
  -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE="$HOME/ref/xsdk/cmake/xsdk.cmake" \
  -DXSDK_TOOLCHAIN="$HOME/xsdk-gcc" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360-engine
# -> build-xbox360-engine/butterscotch.xex
```

`xsdk_add_shaders()` compiles `src/xbox360/shaders/x360.{vert,frag}` for **every** xbox360
build (the renderer source is always compiled), so `glslang` and `build/host/libxsc.so` must
be present even for a no-op-renderer engine build. `docs/PORTING_STATUS.md` records which
renderer features are implemented and which are still stubs.

### 2.1 GameMaker shaders (optional `data.x360shaders` sidecar)

The Xenos has no GLSL front end, so a title's GameMaker shaders are compiled on the host into a
sidecar that sits beside `data.win`. The engine loads `game:\data.x360shaders` at startup; if the
file is absent, `shader_set` draws with the default pair only when the game sets no shader, and a
shader the sidecar lacks drops the draw.

```sh
python3 tools/xbox360/gm_shaders.py /path/to/data.win --xsdk-root /path/to/xsdk
# -> /path/to/data.x360shaders
```

It needs `glslang` on `PATH` and the xSDK host compiler (`build/host/libxsc.so`). The sidecar is
derived from the user's own legally obtained game and is **never committed** (`.gitignore`). Run
the tool against a real `data.win` to see which shaders compile; `tools/xbox360/gm_shaders_dump.py`
prints a sidecar's contents. `--selftest` compiles synthetic GM-style shaders (writes to the temp
directory) so the pipeline can be checked without a game.

### 2.2 Video playback (MPEG-1)

The console has no H.264/WMV decoder and xSDK exposes no video codec, so the Xbox 360 build
(`VIDEO_BACKEND=mpeg1`) plays **MPEG-1 program streams** through the vendored
`vendor/pl_mpeg` decoder. A title's own videos are almost never MPEG-1, so transcode them to
`.mpg` with the bundled tool and place the result beside `butterscotch.xex`, next to `data.win`:

```sh
tools/xbox360/gm_video.sh /path/to/intro.mp4 /path/to/intro.mpg
```

It needs `ffmpeg` on `PATH`. MPEG-1 only accepts standard frame sizes, so the default scales and
pads to 640x480 keeping the aspect ratio; pass a `-vf scale=...` argument to choose another size.
`video_open("intro.mp4")` then plays `intro.mpg` automatically and logs the substitution. If no
MPEG-1 file exists the open fails, the reason is logged, and the title continues exactly as the old
null backend did. Pass `-DVIDEO_BACKEND=none` to a configure to build without any decoder.

### 2.3 Diagnosing unsupported functions

The `xbox360` platform branch sets `VM_STUB_LOGS_DEFAULT ON`, so `ENABLE_VM_STUB_LOGS` is defined
and a GameMaker function the engine does not implement logs once per call site to `<title>.log`
beside the `.xex` (xSDK writes stdout/stderr there, and to DbgPrint when `dbgprint.txt` is present)
instead of pushing `undefined` silently. This is the primary way to find out which feature a title
needs that the port does not yet provide; it only adds log lines and does not change behaviour.
Pass `-DENABLE_VM_STUB_LOGS=OFF` to a configure to silence it.

## 3.1 Host syntax check of the platform layer

This compiles the console layer against xSDK's headers with the host compiler. It catches
API misuse and type errors but does not prove PowerPC code generation. `<build-dir>` is the
xbox360 build directory: it holds `butterscotch_shaders.h`, which `xsdk_add_shaders()` generates
for `x360_renderer.c`.

```sh
cc -fsyntax-only -std=c17 -Wall -Wextra -Werror -D_GNU_SOURCE -D__XSDK__ \
  -DENABLE_WAD14 -DENABLE_WAD16 -DENABLE_WAD17 -DENABLE_PHYSICS -DENABLE_FMOD \
  -I"$HOME/ref/xsdk/include" -I<build-dir> -Isrc -Isrc/xbox360 -Isrc/image \
  -Ivendor/stb/ds -Ivendor/stb/vorbis -Ivendor/stb/image -Ivendor/box2d/include \
  -Ivendor/md5 -Ivendor/sha1 -Ivendor/base64 -Ivendor/miniaudio \
  src/xbox360/platform.c src/xbox360/x360_input.c src/xbox360/log.c src/xbox360/main.c \
  src/xbox360/x360_renderer.c
```

## 3.2 Package and run

`tools/xbox360/package.sh` copies the `.xex`, a launcher and a README into a package directory
(default `dist/xbox360`, which is git-ignored):

```sh
tools/xbox360/package.sh build-xbox360-engine dist/xbox360
```

`data.win` is the game's own data file and is **not** included; put the `data.win` you are
entitled to use beside the `.xex`. Then:

```sh
# Xenia Edge native build (needs the local config/patches from TESTING.md; postprocess_antialiasing off)
dist/xbox360/run.sh xenia

# A console over FTP (RGH/JTAG dashboard with FTP)
CONSOLE=192.168.0.50 FTP_USER=user FTP_PASS=pass dist/xbox360/run.sh console
```

`run.sh` reads `XENIA`, `XENIA_ARGS`, `CONSOLE`, `FTP_USER`, `FTP_PASS` and `FTP_DIR` from the
environment; no machine-specific path is baked in. The full test checklist is in `docs/TESTING.md`.

`CONFIG.JSN` (optional, beside the `.xex`) configures the controller→keyboard/mouse mapping.
Controller→keyboard is on by default for every title, including games that use the native gamepad
API; gamepad detection only logs and never disables it. Add `{"keyboardMapping": false}` to disable
it for a specific game. Controller→mouse is opt-in through `mouseMapping`. The effective mapping is
logged at startup. See `docs/COMPATIBILITY.md` §5 and `docs/DECISIONS.md` D-033 for the accepted keys
and an example.

## 4. Host sanity build (no console toolchain)

This checks that the shared engine and the new CMake branches still configure and compile
for a desktop target. It uses the no-op renderer and no video, so no GL/FFmpeg is needed.

```sh
cmake -S . -B build-host -G Ninja \
  -DBACKEND=noop -DENABLE_NOOP_RENDERER=ON \
  -DENABLE_LEGACY_GL=OFF -DENABLE_MODERN_GL=OFF \
  -DVIDEO_BACKEND=none -DCMAKE_BUILD_TYPE=Release
cmake --build build-host -j4
```

## 5. Debug and Release

- `CMAKE_BUILD_TYPE=Release`: optimised, assertions and VM tracing off by default.
- `CMAKE_BUILD_TYPE=Debug`: keeps diagnostics. Console stack traces are limited; the log
  is the primary tool.
- `-DWERROR=ON` turns warnings into errors for CI-style checks.

## 6. Reading results

- Console log: `<title>.log` in the title's directory (`game:\`).
- The probe prints `PASS`/`FAIL` lines and `probe: checks: N passed, M failed`.
- A failed `xsdk_present_begin` with `0xC00000B5` means the GPU stopped responding; see
  xSDK `docs/PITFALLS.md`.
- The port logs its pinned Butterscotch/xSDK revisions at startup.

## 7. Clean rebuild of the toolchain

Changing xSDK's toolchain patches or options requires deleting the install and work tree,
as xSDK documents:

```sh
rm -rf "$HOME/xsdk-gcc" "$HOME/xsdk-gcc-work"
```

then repeat section 1.

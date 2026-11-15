# Compatibility and Regression Status

This page records what the port actually supports and how it was verified. It is updated
at every milestone. A feature is never marked working because it compiles.

**Verification levels:** `none` → `cross-compiled` → `emulator` → `console`.
"Aspired" means the code path exists but no game has exercised it.

Last updated: 2026-11-15 (Milestone 2 code complete; cross build pending).

---

## 1. Current headline

| Area | State |
|---|---|
| Build system (`PLATFORM=xbox360`) | probe and engine bootstrap paths configured on the host; cross build pending |
| Platform startup / display | implemented; host syntax-checked only |
| Xenos renderer | not implemented (bootstrap uses the no-op renderer) |
| Audio backend | not implemented (no-op audio system) |
| Input | four-controller mapping implemented; host syntax-checked only |
| Game loading / VM | upstream code retained; not yet run on console |
| Physical console testing | not available in this environment |

## 2. Engine and data

Upstream Butterscotch is used unmodified for parsing and execution. Its own compatibility
therefore applies, subject to the platform pieces below.

| Feature | Status | Notes |
|---|---|---|
| WAD14 and earlier | build-enabled | parser retained |
| WAD15/16 (Undertale 1.08 target) | build-enabled | parser retained |
| WAD17 | build-enabled | parser retained |
| Bytecode VM | upstream | no VM rewrite |
| Rooms, instances, events, inheritance | upstream | |
| Alarms, timelines | upstream | |
| Data structures, arrays, maps | upstream | |
| Views and cameras | upstream + renderer | renderer side pending |
| Physics (Box2D) | build-enabled | cross-compilation to confirm |
| Video playback | disabled | `VIDEO_BACKEND=none`; documented limitation |
| File picker | disabled | console has no desktop picker |

## 3. Renderer

Everything below is `none` until Milestone 3–4. The table is the acceptance list for the
renderer, not a claim of current support.

| Feature | Status | Milestone |
|---|---|---|
| Clear / present | none | 3 |
| Textured quad | none | 3 |
| Texture page upload and sampling | none | 3 |
| Point/linear filtering | none | 3 |
| Sprite draw, origin, scale, rotation | none | 4 |
| Partial sprite draw | none | 4 |
| Sprite colours (four-corner tint) | none | 4 |
| Nine-slice sprites | none | 4 |
| Tiles and tilemaps | none | 4 |
| Room backgrounds | none | 4 |
| Fonts and text | none | 4 |
| Blending modes and alpha | none | 4 |
| Alpha test | none | 4 |
| Colour write mask | none | 4 |
| Primitives (points/lines/triangles) | none | 4 |
| Vertex buffers | none | 4 |
| Surfaces (create/use/free/copy/resize) | none | 4 |
| Application surface | none | 4 |
| `surface_get_pixels` / `set_pixels` | none | 4 |
| Viewports, scissor, cameras | none | 4 |
| GUI layer | none | 4 |
| Depth state / 3D | none | 4 |
| GameMaker shaders | none | 4 (partial expected; see D-007) |
| Fog | none | 4 |
| MRT / render-to-texture chains | none | 4+ |

### Display and aspect ratio

| Case | Status |
|---|---|
| Present chain (eDRAM resolve to front buffer, vblank pacing) | implemented in `platform.c`; syntax-checked only |
| 1280x720 on 16:9 | platform reports 1280x720; renderer output none |
| 4:3 letterboxing (xSDK behaviour) | handled by xSDK; not console-tested |
| Game logical resolutions other than 1280x720 | engine application surface; not tested |
| GUI positioning under scaling | none |
| Resolution changes | none (xSDK exposes 720p only) |

## 4. Audio

| Feature | Status | Milestone |
|---|---|---|
| 48 kHz / 6-channel output through xSDK | none | 6 |
| OGG playback | none | 6 |
| WAV playback | none | 6 |
| Sample-rate conversion | none | 6 |
| Pitch and gain | none | 6 |
| Looping | none | 6 |
| Pause/resume/stop | none | 6 |
| Multiple simultaneous sounds | none | 6 |
| Streaming music | none | 6 |
| External audio files | none | 6 |
| Audio underrun reporting | none | 6 |

## 5. Input

| Feature | Status | Notes |
|---|---|---|
| Buttons, sticks, triggers | implemented (`cross-compiled` pending) | `XamInputGetState` mapping in `src/xbox360/x360_input.c`; no console test |
| Rumble | not implemented | upstream GML has no rumble entry point; no fake support added |
| Four controllers | implemented (`cross-compiled` pending) | slots 0–3 map to XAM users 0–3 |
| Keyboard / mouse | unsupported | console has no keyboard/mouse path in xSDK; position is fixed, events are not fabricated |
| Chatpad, wheel, guitar | unsupported | xSDK lacks capabilities query |

## 6. Filesystem and saves

| Feature | Status | Notes |
|---|---|---|
| Read game data from `game:/` | implemented via upstream overlay FS | `dataWinPath = game:/data.win`; console test pending |
| Overlay/save directory | provisional `game:/` | writable on HDD launches; D-009 disc/HDD split still open |
| Save data packages (XAM) | not planned initially | document per-game need |
| External assets | same filesystem backend | paths are not yet console-tested |
| Disc vs. HDD deployment | design | save path differs |

## 7. Known limitations (current, honest)

- No physical Xbox 360 is available in this environment; console results cannot be
  produced here.
- Shader-model compatibility for arbitrary GameMaker shaders is unproven. Games relying
  heavily on custom shaders must be treated as unsupported until tested.
- Video playback is disabled.
- Keyboard/mouse-dependent games are unsupported.
- The old port's known 4:3 problems are not inherited by design, but the new path is
  untested.

## 8. Test record

Append-only. Every entry states the exact command and the real result.

| Date | Test | Command | Result |
|---|---|---|---|
| 2026-11-15 | Upstream checkout | `git log -1` on branch `xbox360` | `af7f701…` present |
| 2026-11-15 | xSDK checkout | `git -C <xsdk> rev-parse HEAD` | `ade2c81…` |
| 2026-11-15 | Toolchain build | `PREFIX=$HOME/xsdk-gcc WORK=$HOME/xsdk-gcc-work JOBS=1 nice -n 19 ionice -c 3 bash $HOME/ref/xsdk/tools/toolchain/build.sh` (Termux) | first attempt: newlib download timeout (exit 28); binutils completed 16:07; `gcc-stage1` interrupted repeatedly by device/session restarts (likely memory/thermal/Android kill pressure), restarted 17:33 with `JOBS=1` (nohup; 411 existing `.o` reusable) and lowered to `nice 19`/idle IO for stability (in progress) |
| 2026-11-15 | xSDK host shader compiler | `make -C $HOME/ref/xsdk -j2 build/host/libxsc.so` | exit 0; `build/host/libxsc.so` built (host, ~1.7M) |
| 2026-11-15 | Host configure/build (`BACKEND=noop`) | see `PORTING_STATUS.md` §5.3, §5.6 | configure passes; link fails on 20 pre-existing GL symbols (Android host) |
| 2026-11-15 | Probe syntax check | `clang -fsyntax-only … tools/xbox360_probe/main.c` | exit 0 |
| 2026-11-15 | Platform-layer syntax check | `clang -fsyntax-only … src/xbox360/{platform,x360_input,log,main}.c` | exit 0 with `-Werror` |
| 2026-11-15 | X360 renderer skeleton syntax check | `clang -fsyntax-only -std=gnu11 -Wall -Wextra -Werror -D__XSDK__ -DENABLE_WAD14 -DENABLE_WAD16 -DENABLE_WAD17 -Isrc -Ivendor/stb/ds -Ivendor/stb/vorbis -Ivendor/stb/image -Ivendor/md5 -Ivendor/sha1 -Ivendor/base64 -Ivendor/miniaudio -Ivendor/box2d/include -I$HOME/ref/xsdk/include src/xbox360/x360_renderer.c` | exit 0 |
| 2026-11-15 | CMake rejects missing toolchain | `cmake -S . -B build-xcheck -DPLATFORM=xbox360` | exit 1 with the xSDK toolchain message |

## 9. Regression targets

When hardware or a working emulator is available, the following are the minimum
regression set. None has run yet.

1. Undertale 1.08: boot, title screen, first room, save, room transition, 30-minute run.
2. DELTARUNE data: parser load and one room (parser regression only).
3. A small GM 1.4 game: sprites, tiles, text, surfaces.
4. Audio pitch/duration comparison against desktop for 22.05/44.1/48 kHz sources.
5. 4:3 output with a 1280x720 logical game.
6. Surface create/copy/readback test scene.

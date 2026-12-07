# Compatibility and Regression Status

This page records what the port actually supports and how it was verified. It is updated
at every milestone. A feature is never marked working because it compiles.

**Verification levels:** `none` → `cross-compiled` → `emulator` → `console`.
"Aspired" means the code path exists but no game has exercised it.

Last updated: 2026-12-07 (view-surface and application-surface exterior ghosting fixes prepared; physical-console retest pending).
**2026-12-07 application-surface exterior trails:** clear the full host framebuffer before the automatic application-surface blit, since the blit covers only the letterboxed game rectangle. Build and physical-console retest pending.


**2026-12-07 view-surface ghosting patch:** `Runner_drawViews()` now clears each view-backed surface on every frame, independent of `drawBackgroundColor`, matching the earlier upstream ghosting correction (`82bbf0f`). This is a source-level fix only. Build, Xenia scene, and physical-console verification are pending; the Muffet scene is the requested hardware regression target.
 Native AArch64
Xenia Edge, with local patches/config, previously booted Undertale, Deltarune and Pizza Tower; the
local Xenia Edge build now fails before presentation (`no guest frame presented in 2000 watchdog
ticks`; some earlier runs also ended in SIGSEGV) even for an older XEX. A fresh clean-build run
loaded `room_introstory` and then stalled for 75 seconds without a presented frame, so this pass has
no new emulator scene evidence. The
current clean Release XEX SHA-256 is
`4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14`. Maintainer checks are in
Xenia Edge; physical-console results on 2026-11-27 are user-reported and not independently
verified here. Real Undertale and Deltarune frames were captured from the Xenia Edge child window in
earlier passes; audible audio and actual input effects remain unverified on this Xvfb/llvmpipe host.

**2026-12-04 surface/sprite-capture update:** the Xenos renderer now implements the renderer
contract for implicit application-surface restores (separate from explicit
`surface_set_target(application_surface)`) and a real `sprite_create_from_surface` path: pending
batches are flushed, the eDRAM source is resolved into a dynamic texture page, TPAG source offsets
retain a non-zero crop, and a dynamic sprite is registered. A CPU-readback fallback handles
out-of-bounds rectangles such as the `obj_fakeborderdraw` caller's `(-68,250)` crop. Dynamic pages
are excluded from static TXTR eviction. A disabled-by-default dev self-test passed on the real
application-surface path (0 pixel mismatches, correct crop, drawn sprite and recreate). A temporary
Xenia-only injection of `obj_fakeborderdraw` verified the generated `770x143` crop against the
full application-surface readback with 0 mismatches, but the actual Muffet pet scene, dying Undyne,
Hotland rooms, and physical console remain **unverified**. The clean Release XEX SHA-256 is
`f2fa9847532801f8acac905906d3a3438254a8bc0755d2fa73042b8ea11628b6`; no emulator/device MCP exists
in this environment, so Xenia scene checks were local harness runs only.

**2026-12-05 Issue #1 update:** the new rendering artifacts and severe slowdown are attributed to
the fixed-VM-locals regression from upstream commit `e72eb14`, first included in the `9f1907e`
merge. `c987546` is the first known good revision in the surface sequence; `3be2ef0` is the
pre-surface baseline. The fixed VM reserves every requested local slot, initialises added values as
undefined, counts the real addition and aborts on fixed-stack overflow. Nested-call and argument
self-tests pass on WAD 14, 16 and 17. The capture resolver now rejects right/bottom-out-of-bounds
rectangles using 64-bit arithmetic and routes them to the CPU clipping fallback. The deterministic
renderer self-test now also covers negative and out-of-bounds crops, `removeback`, `smooth`, sprite
origin and app-surface restoration. The diagnostic XEX executed it at `room_introstory` in Xenia
Edge and reported `PASS (0 failure(s))`, but the emulator still stalled before presenting a guest
frame (watchdog, with SIGSEGV in some earlier runs). Actual Muffet, dying Undyne, Hotland and
performance results remain unverified, and no physical-console test was possible.

---

## 1. Current headline

| Area | State |
|---|---|
| Build system (`PLATFORM=xbox360`) | full engine `.xex` cross-compiles reproducibly; current SHA-256 `4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14` |
| Platform startup / display | emulator-launched in Xenia Edge with local config/patches at 1280x720; user reports console startup for all three test titles |
| Xenos renderer | **emulator-verified (software Vulkan)**: initialization completes, texture pages upload, and real Undertale/Deltarune frames are drawn in Xenia Edge. The earlier Deltarune blue wedge is gone in current Xenia captures after removing a redundant frame-start clear; a controlled Xenia A/B measured 120 → 240 frames in a fixed 30 s window. User reports Undertale has only very small visual glitches on console; Deltarune and Pizza Tower have significant visual bugs; hardware recheck of the wedge fix is pending |
| Application-surface / captured sprites | **emulator-verified for controlled paths; scene-unverified**: implicit application-surface restore and `sprite_create_from_surface` resolve/readback, dynamic-page/TPAG/sprite creation were exercised in Xenia; the synthetic application-surface self-test and a temporary `obj_fakeborderdraw` capture matched their references with 0 pixel mismatches. Actual Muffet pet scene and dying Undyne were not reached; physical-console check pending |
| Audio backend | **emulator-launched**: mixer starts at 48 kHz / 6 channels / 32 voices in one clean run. Audible output, pitch, looping and streaming not verified; some emulator runs stall in Xenia's `XAudioRegisterRenderDriverClient` emulation |
| Input | four-controller mapping plus controller→keyboard/mouse translation and rumble (D-033, D-034) compiled; key injection under software Vulkan could not be correlated to in-game state — **unverified** |
| Game loading / VM | Undertale, Deltarune and Pizza Tower boot in Xenia Edge; Deltarune reaches `PLACE_CHAPTER_SELECT_2x`, and the chapter handoff now loads sibling `chapterN_windows/data.win` files through `game_change()` |
| VM local slots / arguments | **automated-test verified on host, not scene-verified**: the fixed stack reserves non-contiguous slots, initialises them as undefined and aborts instead of overflowing; nested growth and argument/default-slot self-tests pass for WAD 14/16/17. The `e72eb14` one-slot growth fails the same nested test in the temporary prefix tree |
| Surface capture bounds | **automated-test verified in Xenia Edge; scene-unverified**: right/bottom overflows use 64-bit arithmetic and CPU clipping; the dev capture self-test adds negative, out-of-bounds, `removeback`, `smooth`, origin and app-surface restoration checks and reported `PASS (0 failure(s))` at `room_introstory`. The emulator did not present a guest frame |
| Video playback | MPEG-1 via vendored pl_mpeg (D-035) cross-compiled; not run; Undertale uses no video |
| Physical console testing | **user-reported 2026-11-27**: Undertale runs fine with very small visual glitches; Deltarune runs but is buggy/under work; Pizza Tower is very slow/laggy with many visual bugs. No independent console verification by the maintainer |

### 1.1 Physical-console reports (user-reported, 2026-11-27)

The maintainer has no physical console and cannot independently confirm these results. The user
reported:

| Title | Console result |
|---|---|
| Undertale | Runs fine, with only very small visual glitches. |
| Deltarune | Runs, but is too buggy and still being worked on. A blue triangular artifact was visible in earlier Xenia captures and was reported on hardware too; it is gone in current Xenia captures after removing the redundant frame-start clear, but has not been rechecked on hardware. |
| Pizza Tower | Runs but is really slow/laggy and has many visual bugs. No controlled fps measurement was taken. |

The only controlled frame-count measurement so far is Xenia Edge software Vulkan, not hardware: a
fixed 30-second Deltarune window advanced 120 frames before the frame-start clear removal and 240
frames after it. No controlled Pizza Tower figure exists yet.

These are game-level reports, not per-feature certification. The per-feature rows below remain
marked by what was independently observed in this workspace.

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
| Physics (Box2D) | build-enabled | cross-compiled; box2d linked into the engine `.xex` |
| Video playback | MPEG-1 only | `VIDEO_BACKEND=mpeg1`; H.264/MP4, WMV/VC-1 and the other codecs GMS titles ship cannot be decoded here, so a title's video must be transcoded with `tools/xbox360/gm_video.sh`. A non-MPEG-1 file logs a clear warning and the title continues |
| File picker | disabled | console has no desktop picker |

## 3. Renderer

The renderer is cross-compiled into the engine `.xex` (Milestone 3). Every "implemented" row below
is code-complete and compiles for PowerPC. Base rendering was observed in Xenia Edge and real frames
were captured; rows with active emulator evidence say so. Nothing in this table has been
independently verified by the maintainer on a physical console; the game-level console reports are
in §1.1.

| Feature | Status | Milestone |
|---|---|---|
| Clear / present | implemented; not independently console-tested by the maintainer | 3 |
| Textured quad | implemented; not independently console-tested by the maintainer | 3 |
| Texture page upload and sampling | implemented; not independently console-tested by the maintainer | 3 |
| Point/linear filtering | implemented; not independently console-tested by the maintainer | 3 |
| Sprite draw, origin, scale, rotation | implemented; not independently console-tested by the maintainer | 4 |
| Partial sprite draw | implemented; not independently console-tested by the maintainer | 4 |
| Sprite colours (four-corner tint) | implemented; not independently console-tested by the maintainer | 4 |
| Nine-slice sprites | implemented via `drawSpritePart` defaults | 4 |
| Tiles and tilemaps | implemented via `drawSpritePart` defaults | 4 |
| Room backgrounds | implemented (same path) | 4 |
| Fonts and text | implemented through the game font pipeline (D-024) | 4 |
| Blending modes and alpha | implemented; not independently console-tested by the maintainer | 4 |
| Alpha test | implemented in the fragment shader | 4 |
| Colour write mask | implemented; not independently console-tested by the maintainer | 4 |
| Primitives (points/lines/triangles) | implemented, textured handles resolved, legacy UVs remapped (D-026) | 4 |
| Vertex buffers (`drawVertexBuffer`) | implemented (D-026) | 4 |
| Surfaces (create/use/free/resize) | implemented as eDRAM regions above the host framebuffer (D-025) | 4 |
| Application surface | created lazily only when a title requests it (draw/get-texture/get-pixels/set-target); otherwise the room draws directly to the host. When enabled it is an eDRAM surface at the game's logical resolution, letterbox-blitted to 720p; eDRAM exhaustion falls back to the screen with a one-time warning (D-029) | 4 |
| `surface_get_pixels` / `set_pixels` | implemented via texture download/upload (D-025) | 4 |
| `drawSurface` / `surfaceCopy` | implemented (D-025) | 4 |
| `draw_surface(application_surface)` | implemented: `application_surface` is a real sampleable surface (D-029); warns only on the eDRAM fallback | 4 |
| User-surface render target | bound to its eDRAM region; refused (returns false) and logs once only when no region fits | 4 |
| Viewports, scissor, cameras | implemented; not independently console-tested by the maintainer | 4 |
| GUI layer | implemented; letterboxed into the port as GLCommon_beginGUI does (D-029); cross-compiled, unrun | 4 |
| Depth state / 3D | depth test/write/cull implemented; **depth/stencil surfaces not implemented** (a surface shares one depth region with every other; depth testing is reachable only via the legacy `d3d_*` layer) and logged; the shared depth is cleared each frame by the present resolve | 4 |
| GameMaker shaders | supported for the subset the pinned xsc compiles: `tools/xbox360/gm_shaders.py` compiles a user's `data.win` SHDR into a `data.x360shaders` sidecar the renderer loads; a shader the tool skipped is dropped at draw time, never silently replaced (D-027) | 4 |
| Multi-sampler shaders (`texture_set_stage`) | implemented: samplers are bound in GLSL declaration order and `shader_get_sampler_index` returns that index (D-027) | 4 |
| Fog | **currently disabled in the default shader**: the hand-assembled pass-through vertex stage has no fog factor (see `TESTING.md`); a GameMaker shader still receives `gm_FogColour` as on GL (D-027) | 4 |
| MRT | not applicable: GMS 1.4 exposes no multiple-render-target API (`xsdk_gpu_set_targets` supports up to four, but no GML reaches it) | 4 |
| Render-to-texture chains (`surface_set_target` A → draw → reset → draw A into B) | work: surfaces are real textures | 4 |
| Unimplemented GameMaker functions | log once per call site to `<title>.log` (`ENABLE_VM_STUB_LOGS`, D-031); never a silent undefined | 4 |

### Display and aspect ratio

| Case | Status |
|---|---|
| Present chain (eDRAM resolve to front buffer, vblank pacing) | implemented in `platform.c`; emulator-verified in Xenia Edge |
| 1280x720 on 16:9 | platform reports 1280x720; renderer draws to it in Xenia Edge; per-feature console behavior not independently verified |
| 4:3 letterboxing (xSDK behaviour) | handled by xSDK; per-feature console behavior not independently verified |
| Game logical resolutions other than 1280x720 | host room views are letterboxed/centred in pixel space; a real application surface is created lazily only when the title requests it and is letterbox-blitted to the 1280x720 host (D-029) |
| GUI positioning under scaling | GUI layer implemented (mirrors GL projection); cross-compiled but unrun |
| Resolution changes | none (xSDK exposes 720p only) |

## 4. Audio

The backend is a real mixer (`src/audio/xbox360/`, Milestone 4, D-020). It links and satisfies the
`AudioSystem` vtable with an actual xSDK output path. The mixer starts under Xenia Edge
(`X360 audio: mixer started ...`), but audible output and playback correctness are not verified on
an emulator or console.

| Feature | Status | Milestone |
|---|---|---|
| 48 kHz / 6-channel output through xSDK | implemented via a feeder thread (`xsdk_audio_open`/`next_frame`/`queue_frame`); unrun | 4 |
| OGG playback | implemented (`stb_vorbis`, whole-asset decode); unrun | 4 |
| WAV playback | implemented (PCM 8/16/24/32-bit, float32, `WAVE_FORMAT_EXTENSIBLE`); unrun | 4 |
| Sample-rate conversion | implemented (linear interpolation to 48 kHz); unrun | 4 |
| Pitch and gain | implemented (per-voice rate from `SOND` pitch; gain from volume × group gain) | 4 |
| Looping | implemented (seamless, position wraps within the decoded buffer) | 4 |
| Pause/resume/stop | implemented (`pauseSound`/`resumeSound`/`stopSound`/`stopAll`) | 4 |
| Multiple simultaneous sounds | implemented (32-voice pool, LRU steal) | 4 |
| Streaming music | implemented: `createStream`/`destroyStream` use a per-voice incremental decoder with a bounded window, decoded on the feeder thread (D-030) | 4 |
| External audio files | implemented (`SOND` file path via the overlay filesystem) | 4 |
| Audio groups (`AGRP`) | implemented from `audiogroup<N>.dat`; a missing/unloaded group fails clearly (D-023) | 4 |
| Spatial audio | `setSoundSpatial` maps x to left/right pan; `setListenerPosition` is accepted (no distance model) | 4 |
| Fades | implemented (`setGroupGain` over time; per-voice fade in/out) | 4 |
| Audio underrun reporting | xSDK reports; not surfaced by the port | 4 |

## 5. Input

| Feature | Status | Notes |
|---|---|---|
| Buttons, sticks, triggers | implemented; gamepad detection observed in Xenia Edge; effects not verified | `XamInputGetState` mapping in `src/xbox360/x360_input.c` |
| Rumble | implemented; not independently console-tested by the maintainer | `gamepad_set_vibration` (new GML builtin) records per-controller motor strengths; the platform pushes them through `XamInputSetState` when they change (D-034). A backend without rumble logs once that the request is recorded but no controller will vibrate |
| Four controllers | implemented; not independently console-tested by the maintainer | slots 0–3 map to XAM users 0–3 |
| Controller → keyboard | implemented, on by default for every title | controller 1 is translated into GML key events so titles that read `keyboard_check*` respond. Gamepad-API detection only logs and never disables it. `{"keyboardMapping": false}` in `CONFIG.JSN` disables it; per-button overrides and the startup log remain (D-033). Effects not verified |
| Controller → mouse | implemented; not independently console-tested by the maintainer | opt-in through `CONFIG.JSN` (`mouseMapping`): the right stick moves the cursor, RT/LT/RB/LB drive the buttons and wheel. Off by default because inventing clicks changes how a title behaves (D-033) |
| Keyboard / mouse hardware | unsupported | the console has none and xSDK exposes none; the port only fabricates input through the explicit mapping above, and never otherwise |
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

- No physical Xbox 360 is available here. Native Xenia Edge runs the title only with local
  config/patches (`allow_game_relative_writes`, a `DC_LUT_AUTOFILL` patch,
  `postprocess_antialiasing` off); plain Xenia setups without a display controller may still fail
  at `xsdk_present_open` (`0xC00000BB`). Emulator results are smoke evidence only.
- `xenia_scan` reports 698 skipped instructions in the current engine image; these are a Xenia
  limitation, not a port defect (D-022).
- Shader-model compatibility for arbitrary GameMaker shaders is unproven. The pinned `xsc`
  compiler cannot load `int`/`bool` uniform constants, an unconditional `discard`, or
  data-dependent array indexing; `gm_shaders.py` works around the first with float lowering and
  skips shaders it cannot lower. A skipped shader is dropped at draw time (never silently drawn
  with the default pair), so a game relying on one renders visibly wrong and diagnosably.
- Video playback is MPEG-1 only. The console has no H.264/WMV decoder and xSDK exposes no video
  codec, so the port ships the MIT-licensed `pl_mpeg` MPEG-1/MP2 decoder (`VIDEO_BACKEND=mpeg1`,
  D-035). A title's own video (usually H.264/MP4 or WMV/VC-1) must be transcoded with
  `tools/xbox360/gm_video.sh` and placed beside the `.xex`; `video_open("intro.mp4")` then plays
  `intro.mpg` and logs the substitution. A file that is not MPEG-1 and has no `.mpg`/`.mpeg`
  sibling logs a clear warning and the title continues exactly as the old null backend did. Video
  is unrun, so sync (audio is the master clock) and decode throughput are unverified.
- Games that read `keyboard_check*`/`mouse_*` work through the controller mapping (D-033), not
  through real keyboard/mouse hardware, which the console does not have. The translation stays on
  even for gamepad-API titles; add `{"keyboardMapping": false}` to `CONFIG.JSN` to disable it. The
  effective mapping is logged, so it is never silent.
- Rumble needs `gamepad_set_vibration`, which is now a real GML builtin (D-034). A title that never
  calls it (the target title does not) will never vibrate; a title that calls it on a backend
  without rumble logs once that the request is recorded but nothing will vibrate.
- GameMaker shaders (GLSL) cannot run on the Xenos as source: it needs precompiled microcode and
  has no runtime GLSL compiler. The port compiles them offline (`tools/xbox360/gm_shaders.py`,
  glslang + `xsc`) into `data.x360shaders` beside `data.win`; the sidecar is derived from the
  user's own legally obtained game and is not committed. Without the sidecar, `shader_set` uses
  the default pair only if the game sets no shader; a shader that is set but absent drops the
  draw (D-027). Fog state is passed to GameMaker shaders as `gm_FogColour`, but the
  hand-assembled default vertex shader has no fog factor, so default-pair fog is disabled.
- Surfaces, text/fonts and `surface_get_pixels`/`set_pixels` are implemented (D-024, D-025) but
  unrun. A full-screen surface cannot get an eDRAM region (the eDRAM is 10 MB and the host
  framebuffer already uses most of it); such a surface logs once and refuses render, though its
  texture and readback still work.
- Depth/stencil surfaces are not implemented: every surface shares one depth region (eDRAM's
  reserved depth band above the host colour tiles), because a per-surface depth region would double
  a surface's tile cost and starve the title's own surfaces. Depth testing is reachable only
  through the legacy `d3d_*` layer, so a pure-GML 2D title is unaffected; the shared band is cleared
  every frame by the present resolve. Stencil is created disabled; GMS 1.4 exposes no stencil API.
  See D-032.
- There is no MRT in GMS 1.4 (no GML reaches `xsdk_gpu_set_targets`); render-to-texture chains work
  because surfaces are real textures.
- The application surface is a real surface letterbox-blitted to the host (D-029), so a game whose
  room is smaller than 1280x720 fills the screen. The blit's orientation is corrected for Xenos's
  Y-up clip space and verified in Xenia Edge; letterbox geometry and physical-console rendering are
  not independently verified by the maintainer.
- Audio is a whole-asset mixer for ordinary sounds: a very large music track is decoded to PCM in
  full at first play. `audio_create_stream` is implemented with a per-voice incremental decoder and
  a bounded window (D-030), decoded on the feeder thread; the target title's embedded `AUDO` music
  is not expected to use it.
- Unimplemented GameMaker functions log once per call site to `<title>.log` (D-031), so a title that
  uses an unsupported feature shows it in the log instead of silently returning undefined.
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
| 2026-11-17 | Cross toolchain (binutils/gcc/newlib) | `PREFIX=<workspace>/xsdk-gcc WORK=<workspace>/xsdk-gcc-work JOBS=2 bash <xsdk>/tools/toolchain/build.sh` | **success**: binutils 2.47.20260726, `powerpc-xsdk-elf-gcc (GCC) 15.3.0`, newlib 4.6.0 |
| 2026-11-17 | xSDK library build | `make -C <workspace>/ref/xsdk TOOLCHAIN=<workspace>/xsdk-gcc/bin/powerpc-xsdk-elf-` | **success**: `build/libxsdk.a` = 4,343,914 bytes; host `libxsc.so` built |
| 2026-11-17 | Probe `.xex` packaging | `python3 <xsdk>/tools/elf2xex.py probe.elf butterscotch_probe.xex` | **success**: 397,312 bytes, header `XEX2` |
| 2026-11-17 | Engine CMake configure (cross) | `cmake -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON -DENABLE_XBOX360_RENDERER=ON -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc` | **configure succeeds**; 103 compile steps; `butterscotch_shaders.h` generated (4,713 bytes) |
| 2026-11-17 | Engine cross-build | `cmake -S <workspace>/bs-src -B <workspace>/engine-build2 -G Ninja -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON -DENABLE_XBOX360_RENDERER=ON -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=<workspace>/xsdk-gcc -DCMAKE_BUILD_TYPE=Release` then `cmake --build <workspace>/engine-build2` | **success** (exit 0): `butterscotch` ELF 5,052,832 B (`PowerPC`, `EXEC`), `butterscotch.xex` 3,190,784 B, header `XEX2`. One compile fix needed in `x360_renderer.c` (`x360LoadPage`: `Txtr` has no `present`) |
| 2026-11-17 | Engine `.xex` packaging | `xsdk_add_xex` POST_BUILD (`xenia_scan.py` + `elf2xex.py`) | **success (historical)**: valid `XEX2`; `xenia_scan` reported 694 skipped instructions then; the current build reports 698 |
| 2026-11-17 | Engine runtime (emulator/console) | — | **not run**: no Xenia (Linux aarch64) and no console in this environment; all rendering behaviour remains unverified |
| 2026-11-17 | Renderer defect fixes | `ninja -C engine-clean CMakeFiles/butterscotch.dir/src/xbox360/x360_renderer.c.obj` | **success**, no warnings. Page state now stored as indexes (fixes use-after-free after page-capacity realloc); `textureSetStage` flushes before switching page; shader/texture leaks fixed with per-resource ready flags; unsupported entry points log once (D-021) |
| 2026-11-17 | Real audio backend | `ninja -C engine-clean CMakeFiles/butterscotch.dir/src/audio/xbox360/x360_audio_system.c.obj` | **success**, no warnings. `stb_vorbis` + WAV decode, LRU refcounted cache, 32-voice mixer, feeder thread (D-020) |
| 2026-11-17 | AUDO parse gate | build + `git diff src/loop.c` | **fixed**: `options.parseAudo` is now set for `USE_XBOX360_AUDIO` too; previously the embedded `AUDO` chunk was never parsed on xbox360 |
| 2026-11-17 | Input warning | `ninja … src/xbox360/x360_input.c.obj` | **fixed**: `-Wstringop-truncation` gone; the controller GUID is now written with `snprintf(slot->guid, sizeof(slot->guid), …)` |
| 2026-11-17 | Clean reproducible engine build | `rm -rf <workspace>/engine-clean2` then the exact configure/build in `PORTING_STATUS.md` §5.11 | **success**, no warnings, and byte-identical to the incremental build: `butterscotch.xex` sha256 `03c0acf3…` (3,309,568 B), `butterscotch` ELF 5,216,992 B sha256 `83d6958a…` |
| 2026-11-17 | `xenia_scan` investigation | `python3 <xsdk>/tools/xenia_scan.py butterscotch.elf` (categorised) | **expected (historical)**: 694 skipped = 692 `rldic` + 2 `mcrf` at that revision; current build reports 698. A Xenia gap, not a port defect (D-022) |
| 2026-11-17 | Test package | `tools/xbox360/package.sh <workspace>/engine-clean <out>` | **success**: `butterscotch.xex` (3,309,568 B, header `XEX2`) + `run.sh` + `README.txt` |
| 2026-11-18 | Clean reproducible engine build (text, surfaces, primitives) | `rm -rf <workspace>/engine-final2` then the exact configure/build in `PORTING_STATUS.md` §5.12 | **success**, no warnings, and byte-identical to the incremental build: `butterscotch.xex` sha256 `2cd55f3d…` (3,325,952 B), `butterscotch` ELF 5,217,124 B sha256 `aa834b29…` |
| 2026-11-18 | Host syntax check of the platform layer + renderer | the corrected command in `BUILDING.md` §3.1 (`cc -fsyntax-only -std=c17 -Wall -Wextra -Werror -D_GNU_SOURCE -D__XSDK__ … -I<build-dir>`) | **success**, no warnings or errors (`platform.c`, `x360_input.c`, `log.c`, `main.c`, `x360_renderer.c`) |
| 2026-11-18 | GML shader pipeline (sidecar) | `python3 tools/xbox360/gm_shaders.py --selftest --xsdk-root <workspace>/ref/xsdk` | **success**: all four synthetic GM-style shaders compile (passthrough, grayscale, arrays, built-ins); `gm_shaders_dump.py` reads the sidecar back (uniform offsets match std430: `gm_Matrices[5]` at float 0, `u_colours[2]` at float 80, `u_values[4]` at float 88). A real title's shaders cannot be tested here: no local `data.win` has a non-empty `SHDR` chunk |
| 2026-11-18 | Engine build after shader runtime + fog | `cmake --build <workspace>/engine-final2` | **success**, no warnings; `butterscotch_shaders.h` regenerates with the fog push blocks (`X360_VERT_PUSH_REGISTERS = 9`, `X360_FRAG_PUSH_REGISTERS = 2`) and the static assertions match |
| 2026-11-19 | Input mapping + rumble syntax check | the exact flags from `engine-final5/build.ninja` plus `-fsyntax-only`, on `src/xbox360/x360_input.c`, `src/xbox360/platform.c`, `src/runner_gamepad.c`, `src/vm_builtins.c` | **success**, no warnings |
| 2026-11-19 | MPEG-1 video backend syntax check | the same flags plus `-isystem vendor/pl_mpeg`, on `src/video/mpeg1/mpeg1_video.c` | **success** after adding `(void) decoder;` to the empty `quit`; pl_mpeg itself compiles clean under `-Wall -Wextra -Wvla` |
| 2026-11-19 | Clean reproducible engine build (input mapping, rumble, MPEG-1 video) | `rm -rf <workspace>/engine-video` then the exact configure/build in `PORTING_STATUS.md` §5.15 | **success**, 104/104 targets, no warnings; `butterscotch.xex` sha256 `6a0f071a…` (3,485,696 B), `butterscotch` ELF 5,423,288 B sha256 `92f2f569…`; a second clean build (`engine-video-b`) is byte-identical; `xenia_scan` still reports the same 694 skipped instructions (no new Xenia gaps) |
| 2026-11-19 | `gm_video.sh` | `sh -n tools/xbox360/gm_video.sh` | **success** (syntax). It shells out to ffmpeg, which is not installed here, so a real transcode is not exercised in this environment |
| 2026-11-27 | Real guest frame capture | Xenia Edge child-window capture with dialog dismissed and `postprocess_antialiasing` off | Undertale and Deltarune frames captured from the Xbox 360 renderer; saved as `undertale-x360.png` and `deltarune-x360.png` in the workspace |
| 2026-11-27 | Physical console reports | user test on Xbox 360 hardware | Undertale runs fine with very small visual glitches; Deltarune runs but is buggy/under work; Pizza Tower is very slow/laggy with many visual bugs. User-reported, not independently verified here |
| 2026-11-30 | Deltarune wedge/fps A/B | Xenia Edge child-window capture and 30 s frame counter | Removing the redundant frame-start full-screen clear eliminated the blue wedge at 12 s, 20 s and 40 s capture points and advanced 240 frames vs 120 frames in a fixed 30 s window. Xenia-only; hardware recheck pending |

## 9. Regression targets

When hardware or a working emulator is available, the following are the minimum
regression set. Boot/room checks have run in Xenia Edge and the user has run the three games on
hardware, but the full checklist (save, 30-minute stability, audio, scaling) has not been completed.

1. Undertale 1.08: boot, title screen, first room, save, room transition, 30-minute run.
2. DELTARUNE data: parser load and one room (parser regression only).
3. A small GM 1.4 game: sprites, tiles, text, surfaces.
4. Audio pitch/duration comparison against desktop for 22.05/44.1/48 kHz sources.
5. 4:3 output with a 1280x720 logical game.
6. Surface create/copy/readback test scene.
7. Controller → keyboard: a room that reads `keyboard_check_pressed(vk_left/right/up/down)` and
   `keyboard_check_pressed(ord("Z"))`, driven by controller 1, with and without a `CONFIG.JSN`.
8. Controller → mouse (opt-in): `mouse_x`/`mouse_y` follow the right stick; `mouse_check_button`
   responds to the configured buttons.
9. Rumble: a room calling `gamepad_set_vibration(0, 1, 1)`; confirm both motors run and stop.
10. Video: `gm_video.sh` a short clip to MPEG-1, `video_open`/`video_draw`/`video_close` it; check
    picture, aspect, sync against the extracted audio, and the `video_start`/`video_end` events.

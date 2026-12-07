# Testing the Xbox 360 Port

This is the ordered test plan for the Xbox 360 port, and the record of how far it has actually
been verified. **A build that compiles is not a tested build.** Maintainer checks are in Xenia Edge;
hardware results in this file are user-reported unless explicitly said to be independently
verified.

## Verification levels

Each level is a real, observable step. A claim must name the highest level it reached.

| Level | What it means |
|---|---|
| **cross-compiled** | The PowerPC toolchain produced the object/ELF; nothing ran. |
| **packaged** | A valid `XEX2` was produced and assembled into a package. |
| **emulator launched** | Xenia loaded the `.xex` and reached the first log line. |
| **title menu reached** | The game's own title screen was drawn and the log shows the DataWin loaded. |
| **gameplay reached** | A room loaded and instances ran (input moves the player). |
| **input tested** | Every button/stick/trigger produces the expected in-game effect. |
| **audio tested** | Music and SFX are audible, at the right pitch/speed, and loops/stop correctly. |
| **console tested** | The above ran on physical Xbox 360 hardware. |

### Currently verified

| Level | Status |
|---|---|
| cross-compiled | **yes** — engine `.xex`, byte-identical on a clean rebuild |
| packaged | **yes** — `tools/xbox360/package.sh` produces `.xex` + launcher + README |
| emulator launched | **yes** — native AArch64 Xenia Edge, guest reaches `data.win` load and xSDK display open |
| title menu reached | **partly** — first room loads and the main loop runs, including a room transition and texture-page uploads (Undertale has no separate title screen); Deltarune reaches `PLACE_CHAPTER_SELECT_2x` |
| gameplay reached | **yes (emulator only)** — room 0 → room 1 transition, instances run, ~2000 guest frames observed; user reports all three games run on hardware |
| input tested | **no** — key injection could not be correlated with in-game state under software Vulkan |
| audio tested | **no** — mixer starts in one emulator run, but audible output cannot be validated headlessly |
| console tested | **user-reported** — Undertale runs fine with very small visual glitches; Deltarune runs but is buggy/under work; Pizza Tower is very slow/laggy with many visual bugs. Not independently verified here |

### 2026-12-04: surface capture and `sprite_create_from_surface`

**Highest validation reached:** build-verified (two clean Release builds), automated self-test
verified in Xenia for the real application-surface path, and Xenia-verified for a controlled
`obj_fakeborderdraw` capture plus a clean boot smoke test. **Not** physical-console verified, and
the actual Muffet pet scene, dying Undyne, and Hotland rooms were not scene-verified.

Clean build command (run twice into separate directories):

```bash
cmake -S /tmp/opencode/bs-src -B /tmp/opencode/engine-clean-N -G Ninja \
  -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/engine-clean-N
```

Both builds produced `/tmp/opencode/engine-clean-{1,2}/butterscotch.xex` with identical SHA-256
`f2fa9847532801f8acac905906d3a3438254a8bc0755d2fa73042b8ea11628b6`. The Issue #1 fix tree was
later built twice from clean directories into `/tmp/opencode/engine-issue1-clean{3,4}`; both XEX
files are byte-identical at SHA-256
`4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14` (3,506,176 bytes).

The dev-only capture self-test is guarded by the `ENABLE_X360_SELFTESTS` CMake option (which
defines `X360_CAPTURE_SELFTEST=1`); it is `OFF` by default and not compiled into the clean Release
build. When enabled against the real application surface it reported:

- `X360 capture-test surface: readOk=1 mismatches=0`
- `sprite_create_from_surface returned 2583`
- `tpag src=240,180 160x120 tgt=0,0 160x120 page=26 pageSize=640x320`
- `sprite-page: mismatches=0`
- `drawn-sprite: mismatches=0`
- recreate returned the same sprite id

The test used a non-zero crop on a real eDRAM-backed application surface and checked the four
corners, centre marker, borders, TPAG metadata, generated-page pixels, and the drawn sprite.
Limitations: the host-target half of the deterministic test was not implemented, and the run did
one recreate rather than a long create/draw/delete stress cycle.

For the Muffet/Undyne-adjacent caller, a temporary Xenia-only injection created
`obj_fakeborderdraw` at Undertale frame 2705 in `room_battle`. The guest log showed:

- `X360 scene-inject: created obj_fakeborderdraw at frame 2705`
- `X360: created sprite 2583 (770x143) from surface 0 at (-68,250) on page 26`

The CPU fallback was then checked by dumping a 640x480 application-surface readback and the
generated `770x143` crop; the valid region matched pixel-for-pixel (`mismatches=0`) and pixels
outside the source surface were transparent. The scene injection and all framebuffer / capture
dumps were removed before the clean build.

A clean-XEX smoke run in Xenia reached `loop: entering main loop` and
`Room changed: room_start (room 0) -> room_introstory (room 1)` with no `capture-test`,
`scene-inject`, or surface-capture logs. Missing local config / music files produced the expected
`NtCreateFile` and audio warnings. This is emulator-only evidence.

Still not run: the actual Muffet pet scene, dying Undyne, Hotland reproductions, a long
create/draw/delete stress test, dynamic-page cache pressure with live captured sprites,
Deltarune/Pizza Tower profiling, and physical-console validation.

The port is **runtime-verified in an emulator up to the main loop**, with real Undertale and
Deltarune frames captured from Xenia Edge. Audible audio and actual input effects remain
visually/audibly unverified. See §"Emulator verification (2026-11-20)", §"2026-11-27: guest frame
capture and console reports" below, and `COMPATIBILITY.md` §1.1.

## What you need

- A packaged directory: `tools/xbox360/package.sh <build-dir> dist/xbox360` (see `BUILDING.md`).
- `data.win` from the game you are entitled to test, placed **beside** `butterscotch.xex`.
  Undertale 1.08 (GameMaker 1.4.1804, WAD16) is the target. Do not commit it.
- If the title uses shaders, also generate `data.x360shaders` beside it:
  `python3 tools/xbox360/gm_shaders.py <data.win> --xsdk-root <xsdk>` (needs `glslang` and
  `build/host/libxsc.so`). Without it, `shader_set` draws drop.
- If the title plays video, transcode each video to MPEG-1 beside the `.xex` with
  `tools/xbox360/gm_video.sh` (`BUILDING.md` §2.2). The port plays MPEG-1 only.
- Optionally, a `CONFIG.JSN` beside the `.xex` to change the controller→keyboard/mouse mapping
  (`BUILDING.md` §3.2). Without it the compiled-in default applies.
- Either an RGH/JTAG Xbox 360 with an FTP dashboard, or a native AArch64 Xenia Edge build with
  the local configuration and patches described below.

## Known environment limits

- **Xenia Canary cannot run on this host.** Its official Quickstart requires an x86 CPU with
  AVX/AVX2 and its Linux AppImage is x86-64. x86 emulation with box64 fails at GTK startup.
- **Xenia Edge (native AArch64 source build) runs the title**, but only with three local emulator
  changes: `allow_game_relative_writes = true` (otherwise the guest log is silently downgraded to
  read-only), an emulated `DC_LUT_AUTOFILL` done bit (register `0x1928`, otherwise `fill_lut()`
  times out), and `postprocess_antialiasing` off (emulator-side FXAA is not a port feature and makes
  software-rendered capture/presentation unreliable). With those, the guest reaches the main loop.
  No hardware GPU is
  available: rendering runs through Mesa `llvmpipe` (software Vulkan) on a dummy X display. This
  is enough to capture real guest frames and check them pixel-by-pixel (see below), but it is not
  a substitute for a physical console.
- **Xenia Edge is unstable here.** Repeated runs stop at different points (some at
  `XAudioRegisterRenderDriverClient` during audio init) and some end in an emulator SIGSEGV.
  Treat emulator results as smoke evidence only; the console is the real test.
- **`xenia_scan` reports 698 skipped instructions** in the current engine image. These are a Xenia
  limitation, not a port defect: the console executes them correctly (D-022). Under Xenia the
  affected functions are unreliable.

## Emulator verification (2026-11-20)

A native AArch64 Xenia Edge build (source commit `e49f15f59`, Clang 21, LTO off) was used to
reproduce and debug the real-hardware startup freeze. Guest log from the fixed XEX:

```
VM: Reset complete
VM: Reset complete
Runner: reset: after VM_reset
Runner: reset: savedRoomStates ready
Runner: reset: calling audio stopAll
Runner: reset: audio stopAll done
Runner: reset: complete
Runner: initializing renderer
X360: native Xenos renderer initialized
Runner: initializing audio
X360 audio: mixer started (48000 Hz, 6 channels, 32 voices)
Runner: initialization complete
loop: entering main loop
Runner: Room loaded: room_start (room 0) with 2 instances
Room changed: room_start (room 0) -> room_introstory (room 1)
X360: loaded TXTR page 22 (1024x2048), 19 (1024x1024), 6 (1024x2048)
```

The pre-fix XEX stopped immediately after `Runner: reset: calling audio stopAll`, pinpointing a
calloc-zeroed critical section entered by `x360StopAll()` before `x360Init()` — fixed by
initializing the lock in `X360AudioSystem_create()` (commit `11cfbba`).

Shader translation succeeded for four guest shader permutations; Xenia reported a 1280x720
swapchain and the guest dispatch loop ran ~2000 frames. **Audible audio and input mapping remain
unverified** because the host has no audio device and input injection could not be correlated to
game state. Visual output has since been checked in Xenia Edge (see the next section); physical
console rendering is user-reported as described below, not independently verified here.

## Black-screen diagnosis and fix (2026-11-20)

The first fixed XEX (SHA-256 `ffdb44eb97eb8b6c9ab9ba3f980f85edc20ac2aebcea7a443462950a9937b408`)
booted into Undertale with working audio, but the screen stayed black. Isolating the stages:

1. Every GLSL vertex shader compiled by `xsc` produced no visible geometry on Xenos, even with
   `gl_Position` hardcoded. The alternative prototype in `gen_default_vs.py` failed for a
   concrete reason: each instruction in a Xenos `kExec` block consumes **two** bits of the
   `sequence` field (bit `2*i` marks fetch `i`), but the prototype used `0b0111` instead of
   `0b010101`. Slot 5 was decoded as an ALU instruction that clobbered the vertex-index register.
2. `tools/xbox360/gen_default_shaders.py` now hand-assembles the default vertex shader with the
   xSDK encoders (`xasm.encode`, `xdis.container_emit`) using `sequence = 0b010101`. The build
   fails if its disassembly is not exactly three `vfetch_full` instructions with no `serialize`
   or ALU operations. The shader is a pass-through: the renderer transforms each vertex into
   clip space on the CPU (`x360TransformToClip`) and uploads the result.
3. The application surface itself was correct (a 640x480 texture dump contained real Undertale
   pixels), and the blit draw executed at the expected letterboxed rectangle, but its standalone
   upload-and-draw produced black. Routing the presentation quad through `x360EmitQuad`/
   `x360FlushBatch` — the same batch every other textured quad uses — fixed it. The quad is drawn
   with the default shader pair and alpha testing forced off, then the previous shader and alpha
   state are restored.

Verification: a CPU-side framebuffer dump (temporary diagnostic, since removed) went from a
histogram containing only `921600: #000000FF` plus the 20,480 transparent padding pixels to real
frame content (`727974: #000000FF`, `150111: #C08226FF`, `22482: #4A290BFF`, `1989: #FFFFFFFF`).
An Xvfb/Xenia Edge screenshot of the same build confirms the Undertale intro frame visually; a
copy is at `undertale-x360-xenia-frame.png` in the workspace. Fog is currently disabled in the
default shader (the pass-through vertex stage has no fog factor); a GameMaker shader still gets
`gm_FogColour`.

The final XEX was built twice from clean directories with identical SHA-256:
`42b86a91422daaabc855955ba01fdb0a166b809ef5199ecbe1ec2e151f113fd0` (commit `1da0d50`).

## Hardware bug report and orientation fix (2026-11-21)

The first physical-console test of the `42b86a9...` build reported three symptoms: a blue/cyan
first frame, textures (including text) appearing upside down and mirrored, and a screen that
sometimes did not clear. Only one of the three has a confirmed code-level cause:

1. **Orientation — fixed.** Xenos's viewport maps clip `y = +1` to the *top* row of the target
   (`PA_CL_VPORT_YSCALE` is negative), but the port treated clip Y as top-down. GUI and surface
   cameras used a positive orthographic height (GL flips clip Y in its vertex shader; Xenos does
   not), and the application-surface and surface-to-target blits mapped pixel `y = 0` to clip
   `y = -1`. All four now use the Y-up convention: negative orthographic heights for the GUI and
   surface cameras, and `clip_y = 1 - 2*y/height` for blit corners. Multiple Xenia Edge screenshots
   of the corrected build show upright, left-to-right intro text; the "mirrored" appearance was
   the same upside-down text. This is emulator verification, not physical-console verification.
2. **Screen not clearing — likely addressed, not reproduced.** Full-target clears and the two
   blit paths took their cull setting from the game's current raster state. If the game left
   back-face culling enabled, the clear quad could be culled and stale eDRAM would remain. Those
   draws now force culling off (`x360ApplyRasterNoCull`, and a saved/restored `r->cull` around the
   batched application-surface blit). The symptom could not be reproduced under Xenia Edge, so it
   is not claimed as confirmed fixed.
3. **Blue/cyan first frame — no code change.** xSDK's `xsdk_present_open()` pre-fills every present
   buffer with black, so an uninitialised front buffer is not the cause. The most likely source is
   the game's own first clear colour or the console splash handover. It needs a hardware retest to
   determine whether it lasts one frame or longer.

The corrected XEX was again built twice from clean directories; both builds are byte-identical
with SHA-256 `a8dfeb8046ec0337eca2a00995e927cd07a2b81db3464d9b54b255334b35d929` (change in
`src/xbox360/x360_renderer.c`). Three Xenia Edge screenshots of this build are in
`screenshots/undertale-x360-xenia-frame-{1,2,3}.png` in the workspace.

## Logs

- **Console:** `butterscotch.log` beside the `.xex` (`game:\`).
- **Xenia:** `cache\butterscotch.log` under Xenia's folder; `DbgPrint` output is in `xenia.log`.
- With `net_log.txt` beside the `.xex`, xSDK streams the same lines over the network to
  `tools/net_log.py` on a PC — the easiest way to watch a console run.

## Ordered smoke test

Run the steps in order. Stop at the first failure and report it with the log excerpt. Do not skip
ahead: a later pass with an earlier failure is not a pass.

### 1. Start-up (Xenia or console)

| Check | Expected |
|---|---|
| The `.xex` loads | Log begins `butterscotch-xbox360: Butterscotch <rev>, xSDK <rev>` |
| Platform init | `butterscotch-xbox360: starting 'Butterscotch'` |
| GPU + display open | No `xsdk_gpu_open failed` / `xsdk_present_open failed` **on a console** |
| DataWin parse | Log shows the game data loaded; no parse error |
| First frame | A cleared frame is presented; on a console the screen is not black for long |

Xenia note: with the configuration above, reaching the main loop is expected. Older Xenia Canary
or no-display-controller setups may still fail at `xsdk_present_open` (`0xC00000BB`); that only
confirms the `.xex` and platform layer load.

### 2. Title screen

| Check | Expected |
|---|---|
| Title graphics draw | Sprites/backgrounds/text visible and correctly positioned |
| Application surface | A 640x480 (or the title's logical size) room fills the screen, centred with black bars, not rendered at game resolution in a corner (D-029). Log: `X360: application surface is surface N (WxH)` |
| GUI alignment | The GUI (HUD/menus) uses the same rectangle as the room, so it lines up with the room rather than being stretched (D-029) |
| Text/fonts | The game's own font renders (not a fallback); colours and alignment match desktop (D-024) |
| Surfaces | If the game uses `surface_create`/`draw_surface`, no `out of tiles` warning and the surface contents persist across `surface_set_target`/`reset` (D-025) |
| `draw_surface(application_surface)` | Draws the room as it was rendered; if it is a blank/black rectangle, or warns about no application surface, note it (D-029) |
| GameMaker shaders | If the title ships shaders, generate `data.x360shaders` first; with it present the shader effects draw. A `dropped` draw means the tool could not compile that shader (D-027) |
| Colours | Not washed out, not inverted, alpha correct |
| Texture pages | No missing/white pages where the game expects art |
| Scale/aspect | 16:9 1280x720; 4:3 letterboxes (xSDK) |

### 3. Input

| Check | Expected |
|---|---|
| D-pad / left stick | Menu navigation, movement |
| Face buttons | Confirm/cancel as the game defines |
| Triggers / shoulders | As the game defines |
| Start / Back | Pause; Back may also exit the probe |
| Controllers 2–4 | Recognised in slots 1–3 |
| Controller → keyboard (default on) | In a title whose menus read `keyboard_check*` (Undertale), the d-pad/stick move the selection and A/Start confirm, B/Back cancel. The log lists the effective map (`xbox360: controller->keyboard mapping enabled`) |
| Controller → mouse (opt-in) | With `mouseMapping.enabled` in `CONFIG.JSN`, the right stick moves the cursor and the configured buttons click. With it off, `mouse_x`/`mouse_y` stay fixed |
| Rumble | A room that calls `gamepad_set_vibration(0, l, r)` runs both motors; they stop when it is called with 0, and on controller disconnect. The log must not show `gamepad_set_vibration: ... no rumble support` |

### 4. Gameplay

| Check | Expected |
|---|---|
| Room load / transition | Rooms render, no crash |
| Sprite rotation/scale/colour | Matches the desktop build |
| Blending | Additive/subtractive effects correct |
| Depth / 3D scenes | Correct occlusion |
| Save | Writes without error (path depends on launch drive; see `COMPATIBILITY.md` §6) |

### 5. Audio

| Check | Expected |
|---|---|
| Music plays | Audible, correct pitch and speed (not fast/slow) |
| SFX play | Audible, correct volume, not clipped |
| Simultaneous sounds | Several voices mix without dropouts |
| Looping | Seamless; no click or gap at the loop point |
| Stop / pause / resume | Immediate and correct |
| Group volume | `audio_sound_gain`/group changes take effect |
| Streaming (if used) | `audio_create_stream`/`audio_play_sound` on a stream plays and stops; `audio_destroy_stream` frees it (D-030) |
| Title exit | The feeder thread stops; no hang at exit |

### 6. Video playback (only if the title calls `video_open`)

| Check | Expected |
|---|---|
| Transcode | `tools/xbox360/gm_video.sh intro.mp4 intro.mpg` produces a playable `.mpg` |
| Playback | `video_open`/`video_draw` show the picture, right side up and correctly scaled |
| Substitution | The log shows `video: '<file>' is not MPEG-1; using the MPEG-1 file '<file>.mpg' instead` |
| Audio sync | The extracted track stays in sync (audio is the master clock) |
| Events | `video_start`/`video_end` async events fire; the title continues after the video |
| Not MPEG-1 | A title video with no `.mpg`/`.mpeg` sibling logs a clear warning and the title continues (no crash, no hang) |

### 7. Stability

| Check | Expected |
|---|---|
| 30-minute run | No crash, no memory growth, no audio underrun |
| Return to dashboard | Clean exit, log flushed |

## Unsupported features (expected to log, not crash)

These paths are not implemented. A title that uses one logs a **single** warning and renders
without that feature. Seeing the warning is expected; a crash is not.

- GML shaders the sidecar could not compile — `a draw with an unavailable GameMaker shader`. Run
  `tools/xbox360/gm_shaders.py` against the title's `data.win` to produce `data.x360shaders`
  first; with the sidecar present, shaders that compiled draw through it. A shader the tool
  skipped drops its draw (never the default pair).
- A user surface that cannot get an eDRAM region (a full-screen surface, roughly) —
  `set_render_target to a surface with no eDRAM region (out of tiles)`. Its texture and readback
  still work.
- Depth/stencil surfaces — no per-surface depth target; every surface shares one depth region
  (D-032). Only a title that depth-tests through the legacy `d3d_*` layer is affected.
- Any GameMaker function the engine does not implement — `VM: [<code>] Unknown function "<name>"!`
  once per call site (D-031). This is the expected way to discover a missing feature.
- Video that is not MPEG-1 and has no `.mpg`/`.mpeg` sibling — `video: '<file>' is not an MPEG-1
  program stream and no .mpg/.mpeg sibling exists`. The title skips the video and continues. See
  `docs/BUILDING.md` §2.2 to transcode it.
- A backend without rumble — `gamepad_set_vibration: this gamepad backend has no rumble support`.
  The Xbox 360 backend *does* support rumble, so seeing this there is a bug, not the expected path.

Text/fonts, surfaces (create/use/free/resize/draw/copy/readback/write), textured primitives,
`draw_vertex_buffer` (D-024–D-026), GameMaker shaders through the sidecar (D-027), fog state for
GameMaker shaders (D-028; default-pair fog is disabled), the application surface (D-029), `sprite_create_from_surface`, multi-sampler shaders
(`texture_set_stage` + `shader_get_sampler_index`), audio streaming (D-030), controller →
keyboard/mouse (D-033) and rumble (D-034) are **implemented** and must be exercised, not expected to
warn. Verify the shader pipeline first with
`python3 tools/xbox360/gm_shaders.py --selftest --xsdk-root <xsdk>`, which needs no game.

If any warning appears and the game misbehaves in exactly that area, that is the documented
limitation, not a new bug.

## Reporting a failure

Include, in this order:

1. **Level reached** (from the table above) and the step number that failed.
2. **Hardware/emulator**: console model and dashboard, or Xenia build and version.
3. **Artifact**: the `butterscotch.xex` sha256 (`sha256sum butterscotch.xex`).
4. **Game**: title, version, and `data.win` size (do not attach the file).
5. **The log**, from the first line to the failure, verbatim (redact personal paths if needed).
6. **What you expected vs. what happened**, and whether it reproduces every launch.

For a rendering fault, a photo/screenshot of the screen is the most useful evidence. For an audio
fault, note which sound, what it should sound like, and what it does instead (pitch, speed, loop
point).

## Recording a result

When a step passes, add a row to the test record in `docs/COMPATIBILITY.md` with the date, the
exact command, and the real result — and raise the corresponding row in "Currently verified"
above. Do not mark a feature working because it compiles.

## 2026-11-26: upstream/xSDK merge, BZ2 memory fix and controller double input

`upstream/main` was merged into `xbox360` (upstream `bef541a`, including its
one-allocation Wuffs BZ2 decoder fix) and the xSDK pin moved to `9e6de98`.
The port's own large decoder allocation was reconciled with the upstream fix:
one heap decoder is now shared by every texture page, so the 4.2 MB struct no
longer sits on the thread stack and is not reallocated per page. Decoded texture
pages are kept in an LRU cache with a 96 MB budget and a 24 MB decode reserve;
dynamic pages are never evicted. GM 2022.9's exact BZ2 length now sizes the scratch buffer, and the
decompressed QOI stream is retained on each texture so an evicted page can reload without BZ2.

The controller-to-keyboard translation was once suspected of making Undertale
skip menu entries, so it was disabled automatically for titles that use the
gamepad API. That auto-disable has been removed: keyboard emulation is on for
every title, including ones that read both the native gamepad state and synthetic
key presses. The static `data.win` scan and the runtime gamepad-builtin counter
are now used only for logging. Put `{"keyboardMapping": false}` in `CONFIG.JSN`
beside the XEX to turn the translation off for a specific game.

Two clean out-of-tree Release builds at that point produced byte-identical XEX files with SHA-256
`d7d39c4208783f9899b00aa4197df8d04813c4eaa600b9a16cdacba5b5e25446`. The current working tree's
two clean builds are byte-identical at
`4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14`.

### Emulator recheck with five-minute runs (2026-11-26)

Earlier Xenia Edge runs of these two titles produced no `butterscotch.log` and
stopped after the first pixel-shader translation. Re-running with five-minute
waits and checking the engine log and Xenia trace, rather than relying on a
single screenshot, changed the picture:

- **Pizza Tower** boots and keeps running. Its `butterscotch.log` grows past
  37 KB, loads `PizzaTower_GM2` (WAD 17 / GameMaker 2022.9.0.0), maps 13189 VM
  functions, executes the global init scripts and walks the `lang\*.def`
  files. Xenia's trace continues past that point (`credits.txt`). A later run
  with only the XEX, `data.win` and `options.ini` in the folder reached 76 KB
  of log with repeated successful `BZ2 wuffs done` / QOI decodes, TXTR page
  loads and LRU evictions, and logged the current pinned revisions
  (`bef541a` / `9e6de98`). No assertion or fatal error was logged.
- **Deltarune** stalled when launched from its full distribution folder, which
  contains a very large `mus/` tree and five chapter folders. A clean folder
  containing only `butterscotch.xex`, `data.win` and `options.ini` boots into
  `PLACE_CHAPTER_SELECT_2x` (room 0), detects the gamepad, decodes a TXTR page
  with `BZ2 wuffs done (ok, decoded=1337747)` followed by a successful QOI
  decode, and logs `X360: loaded TXTR page 1 (2048x2048, 16384 KB, cache 16384 KB)`.
  This directly exercises the BZ2/page-cache fix that the old hardware logs
  failed on. No assertion was logged.

Xenia's `GuestScheduler: no guest frame presented in 2000 watchdog ticks`
warning appears during slow software-rendered start-up and is not fatal; the
guest keeps making progress afterwards. Under this Xvfb + llvmpipe host,
Xenia's root-window capture can be black even while the guest log advances, so
a blank root capture alone is not evidence of a stall; child-window capture
works after the Xenia profile dialog is dismissed (see the 2026-11-27 capture
section). **The three games now boot in Xenia Edge.** Audible audio and input
effects remain unverified here; physical-console results are user-reported.

## 2026-11-27: performance and multi-`data.win` fixes

### Texture page working set

The Pizza Tower log analysed above contained 60 TXTR page loads and 56 evictions but only 11
unique page IDs. The old 48 MB decode reserve could hold just six 2048×2048 pages, so a short
repeating page cycle evicted and fully decoded pages on every access. The reserve is now 24 MB
(96 MB total budget stays unchanged), and every embedded `2zoq` page keeps its decompressed
`fioq` stream after eviction. That removes BZ2 from reloads; the exact declared BZ2 length also
reduces a 2048×2048 decode's scratch allocation from about 20 MB to the actual QOI size. RGB under
alpha 0 is zeroed inside QOI decode instead of in a second full-page pass, and per-page/decode
info logs are compile-time opt-in on the console (`X360_VERBOSE_PAGE_LOGS`,
`X360_VERBOSE_TEXTURE_DECODE_LOGS`) because xSDK writes each line synchronously. No draw order,
texture format or cache-eviction safety property was changed. These are real-console improvements,
not Xenia-only workarounds; no controlled fps number has been measured on hardware. The user
reports Pizza Tower is still very slow/laggy on console, so no improvement is claimed from these
changes.

### Deltarune chapter handoff

The selector WAD hands off to `chapterN_windows/data.win` through GML `game_change()` inside an
`os_type` switch that only has a Windows case. The Xbox port reported `OS_XBOX360` (16), so no case
ran and no second WAD was ever loaded. It now reports `OS_WINDOWS` to the VM, matching the Vita,
Switch, webOS and embedded ports; the backend is selected at compile time, so no Xbox platform
behavior depends on the reported value. `buildGameChangeTargetPath()` now normalizes separators,
`.`/`..` and trailing slashes, maps root-relative `-game /data.win` to the current volume root,
and accepts quoted or absolute `-game` values. The overlay filesystem recognizes `game:/` and
other volume prefixes as absolute, and the copied game-argument array no longer aliases and grows
itself forever. A standalone path check produced:

```text
game:/data.win + /chapter1_windows + data.win -> game:/chapter1_windows/data.win
game:/chapter1_windows/data.win + /../ + data.win -> game:/data.win
game:/chapter1_windows/data.win + /../chapter2_windows + data.win -> game:/chapter2_windows/data.win
```

The chapter handoff has been reasoned about and path-tested; it has not been driven through an
in-game click by the maintainer. The user reports Deltarune runs on hardware but is buggy and still
being worked on.

## 2026-11-27: guest frame capture and console reports

Real guest frames were captured from the Xenia Edge **child** window (the "No Profiles Found"
dialog was dismissed first; `postprocess_antialiasing` stayed off). Root-window capture on this
Xvfb/llvmpipe host can remain black while the guest advances, so it is not used as evidence here.

| Capture | Guest state | File |
|---|---|---|
| Undertale | `room_introstory` after room 0 → room 1 | `undertale-x360.png` |
| Deltarune | `PLACE_CHAPTER_SELECT_2x`, chapter selector | `deltarune-x360.png` |

The earlier captures came from XEX SHA-256
`bb8d3f026b9cbca605a5f3c1fce29ee4507304d9658678d4a26bc5943c890e04`. They are Xenia Edge evidence,
not physical-console captures, and are workspace artifacts rather than repository files. That build's
Deltarune capture contained a blue triangular wedge: 7,160 blue-dominant pixels with bounding
box x=1120..1278, y=271..359 in the 1280×653 child-window image, growing from a 2-pixel edge at
y=271 to 159 pixels at y=359. The same room captured with the Linux/GL renderer
(`delshot.1200.0.png`, 640×480) had no blue-dominant pixels. The user reported seeing the blue
triangle on physical hardware too, so it was not treated as a Xenia-only artifact.

Two controlled A/B XEX builds changed `x360ApplySampler()` from unconditional clamp to GL-matching
wrap for POT pages, and applied GL's `fract()` to `primLocalUV` before transforming local texture
coordinates. Both produced the identical 7,160-pixel wedge at the identical bounding box, so POT
address mode and local-UV wrapping are not the cause. Temporary renderer instrumentation found no
separate blue-coloured triangle primitive or vertex-buffer draw in that screen region; nearby draws
were ordinary white-tinted page-1 quads whose alpha ramps up over successive frames.

Removing the redundant frame-start full-screen black clear from `x360BeginFrame()` resolved the
wedge in Xenia Edge. Every present already resolves eDRAM back to `X360_EDRAM_CLEAR_ARGB`, so the
draw was repeated work; it is now issued only for the first frame. The current clean Release XEX is
SHA-256 `f2fa9847532801f8acac905906d3a3438254a8bc0755d2fa73042b8ea11628b6`. Child-window captures
at 12 s, 20 s and 40 s after the main loop (`final-deltarune-12s.png`, `final-deltarune-20s.png`,
`final-deltarune-40s.png` in the workspace) contain zero blue-dominant pixels. `final-undertale-12s.png`
confirms Undertale still renders with the same build. These are Xenia Edge results; the user has not
rechecked hardware since this change.

A fixed 30-second Xenia Edge measurement with a lightweight frame counter (removed from the final
build) advanced 120 frames before the change and 240 frames after it, i.e. about 4 fps to 8 fps
under software Vulkan. This is an emulator-only measurement, not a physical-console benchmark.

### User-reported physical console results (2026-11-27)

Not independently verified by the maintainer.

| Title | Result |
|---|---|
| Undertale | Runs fine, with only very small visual glitches. |
| Deltarune | Runs, but is too buggy and still being worked on; blue triangle also reported on hardware. |
| Pizza Tower | Really slow/laggy, with many visual bugs. No controlled fps figure was measured. |

The user's Deltarune report predates the frame-start clear removal; physical-console verification of
the wedge fix is still pending.

## 2026-12-05: Issue #1 VM regression, capture bounds and build verification

This pass tested the branch tip `9f1907e` with uncommitted fixes in a detached worktree. No commit,
push, stage or workspace reset was performed; the 164 pre-existing deletions in `/tmp/opencode/bs-src`
and `docs/PORTING_SPEC.md` were not touched.

### Revision bisect and VM regression

| Revision | Role | Observed behaviour |
|---|---|---|
| `3be2ef0` | Pre-surface baseline | Old heap-grown `localVars` implementation allocates `slot + 1`; no new fixed-stack regression |
| `c987546` | Surface implementation, before the upstream VM merge | Contains the same old heap-grown local implementation; first known good revision in this sequence |
| `e72eb14` | Upstream “Change local variable allocation strategy” | Introduces fixed VM locals stack and one-slot growth; this is the introducing commit |
| `9f1907e` | Upstream-sync merge (branch tip) | First bad revision; includes `e72eb14` but no later `x360_renderer.c` change |

The synthetic nested-call test expands the same code's local-slot map from two to six entries in an
inner call, then resumes the outer frame and accesses slots 2–5. On the pre-fix `9f1907e` logic in
`/tmp/opencode/wt-prefix` it fails for every enabled WAD:

```text
Error: VM locals self-test failed at line 85 (WAD 14): outer.localVarsCount == 6 && ctx.localsTop == 6
Error: VM locals self-test failed at line 85 (WAD 16): outer.localVarsCount == 6 && ctx.localsTop == 6
Error: VM locals self-test failed at line 85 (WAD 17): outer.localVarsCount == 6 && ctx.localsTop == 6
prefix-selftest-exit=1
```

The fixed tree passes the same test and the argument/default-slot test:

```text
$ /tmp/opencode/vm-selftest-build/butterscotch --selftest-vm-locals
VM locals self-test: PASS
VM argument self-test: PASS
selftest-exit=0
```

The argument test executes a synthetic `return 42` script with two declared parameters for WAD 14,
16 and 17. It checks that no-argument calls leave two undefined default slots, a supplied string
argument survives as an independent copy, defaults remain undefined, and callee locals are freed.
The test is compiled only with `-DENABLE_VM_SELFTESTS=ON`.

### Renderer capture bounds and self-test extensions

`x360ResolveSurfaceRegion()` now rejects rectangles whose `x + w` or `y + h` exceeds the logical
surface using 64-bit arithmetic, so the GPU resolve never reads eDRAM padding. Such rectangles use
the CPU readback/clipping path, which leaves outside-surface pixels transparent; that path also
performs crop-coordinate addition and readback/page-buffer size checks in 64-bit arithmetic so
extreme coordinates or dimensions cannot overflow. The development
self-test was extended to check a negative-coordinate crop, a right/bottom out-of-bounds crop,
`removeback` colour keying, `smooth`, `xorig`/`yorig`, and restoration of the application surface,
CPort and view state. The `ENABLE_X360_SELFTESTS=ON` diagnostic XEX
(SHA-256 `5b2a41d161c0305f9ea25f3f1c463d28d309e83708ef6096ecad876a70699d38`) executed the test at
`room_introstory` in Xenia Edge before the emulator presented a guest frame. It passed:

```text
X360 capture-test surface: readOk=1 mismatches=0
X360 capture-test sprite: 160x120 tpag src=240,180 160x120 tgt=0,0 160x120 page=26 pageSize=640x320
X360 capture-test sprite-page: mismatches=0 (0=pass)
X360 capture-test drawn-sprite: mismatches=0 (0=pass)
X360 capture-test: recreate returned 2583 (first was 2583)
X360 capture-test: PASS (0 failure(s))
```

The silent negative-coordinate and right/bottom CPU-fallback cases, `removeback`, `smooth`, origin
and state-restoration checks all completed without a failure message. This is synthetic renderer
evidence, not proof that the real Muffet or dying-Undyne scenes are fixed.

### Build and tool results

`git diff --check` exited 0. Clean Release builds into `/tmp/opencode/engine-issue1-clean3` and
`/tmp/opencode/engine-issue1-clean4` both succeeded and produced the identical XEX:

```text
4853d66637ce8a42176faaea448d658af47a098b647b48a71534a56fbd128b14  butterscotch.xex
```

The first parallel build hit a transient toolchain internal compiler error under host memory
pressure; rebuilding with `-j2` completed with exit 0. The clean build uses the standard command:

```bash
cmake -S /tmp/opencode/wt-fix -B /tmp/opencode/engine-issue1-cleanN -G Ninja \
  -DPLATFORM=xbox360 -DBUTTERSCOTCH_XBOX360_ENGINE=ON \
  -DENABLE_XBOX360_RENDERER=ON \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/opencode/ref/xsdk/cmake/xsdk.cmake \
  -DXSDK_TOOLCHAIN=/tmp/opencode/xsdk-gcc -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/opencode/engine-issue1-cleanN -j2
```

The diagnostic Xbox build with `-DENABLE_X360_SELFTESTS=ON -DENABLE_VM_SELFTESTS=ON
-DENABLE_X360_CAPTURE_PROFILE=ON -DX360_PROFILER_FRAMES=60` also compiled with exit 0 and produced
the self-test XEX above. Its run confirmed that the GML profiler interval is active, but the
profiler output is from `room_introstory`, not a valid before/after scene benchmark.

### Xenia and scene status

The local Xenia Edge environment now stops before presentation with
`no guest frame presented in 2000 watchdog ticks`, and some earlier runs also ended in a SIGSEGV,
including a previously working XEX. A fresh 75-second clean-build smoke run loaded `data.win`,
initialised the renderer and audio, loaded `room_introstory`, and then stalled without presenting a
guest frame; the process was stopped by `timeout` (exit 124), not by a clean game exit. Consequently
this pass did **not** scene-verify Muffet's pet stage, dying Undyne, Hotland, or post-scene gameplay,
and it has no valid new before/after frame-time numbers. The diagnostic run did execute the
synthetic capture self-test and passed it, and an earlier diagnostic Xenia run reached `room_battle`,
but neither is evidence that the actual scenes are fixed. No physical Xbox 360 was available. All
rendering/performance claims above are limited to build, host VM and Xenia synthetic self-test
verification unless explicitly labelled otherwise.


## Issue #1: Muffet and dying-Undyne surface-capture regression

Issue [#1](https://github.com/radmanplays/Butterscotch-360-xSDK/issues/1) remains open until both
real scenes below have been exercised on the same candidate XEX. The deterministic capture
self-test is useful coverage of allocation, crop bounds, page contents and state restoration, but
it does not reproduce the games' complete draw-call sequences.

Before recording a pass, capture the XEX commit and SHA-256, game/data.win version, console or
emulator build, and the test result. Use the same settings and scene progression for the
before/after comparison.

| Scene | Required verification |
|---|---|
| Undertale — Muffet pet stage | Reach the pet stage; trigger the surface-backed sprite/capture effect; confirm the captured image is complete, correctly oriented and stable across repeated frames. |
| Undertale — dying Undyne | Reach the dying sequence; confirm each surface-backed effect renders without stale rows, tiled corruption, flicker or unexpected frame-rate collapse. |
| After each scene | Continue gameplay, leave/re-enter the room where possible, and confirm dynamic texture pages are released/reused without corrupting later draws. |

Record separate outcomes for physical Xbox 360 and Xenia Edge. An emulator pass does not establish a
hardware pass, and a synthetic renderer self-test does not establish either scene pass. Do not close
Issue #1 or describe it as fixed until both scenes pass on the intended hardware; attach fresh
captures and the tested XEX hash to the issue.


## Xbox 360 surface regression fixture

A minimal GameMaker: Studio 1.4 / WAD16 fixture is in
`tests/xbox360_surface_regression/`. It creates a 320x240 user surface, clears and
redraws it each frame, moves one object inside the surface and another in the
application surface, and draws four corner markers plus distinct screen-edge
sentinels. Build the fixture as a small Windows `data.win` and place it beside
the diagnostic `butterscotch.xex`; the fixture README contains the exact setup
and expected output.

The **Xbox 360 surface regression build** workflow cross-compiles a Debug XEX
with `ENABLE_X360_SELFTESTS=ON`, packages the fixture sources, and uploads the
result. It does not claim emulator or hardware success: Xenia is not configured
on the hosted runner, and the fixture's `data.win` must be built with
GameMaker. Run the artifact in Xenia or on an Xbox 360 and retain the complete
screen capture and `butterscotch.log`.

The Xenos capture self-test also checks that a freed surface ID is never reused,
matching GameMaker's surface-ID semantics and upstream Butterscotch PR #557.

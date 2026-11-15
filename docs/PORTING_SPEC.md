# Project: Build a stable, maintainable Xbox 360 port of Butterscotch using xSDK

You are working on an ambitious native Xbox 360 port of Butterscotch, the open-source GameMaker: Studio runner.

Your task is to inspect the repositories below, understand their architecture and limitations, and implement a high-quality Xbox 360 port using the latest available Butterscotch source and xenosworks/xsdk.

This is not supposed to be a quick proof of concept. The objective is a properly engineered, stable, performant, maintainable Xbox 360 application that can run supported GameMaker games and can be updated when upstream Butterscotch improves.

## 1. Repositories

Inspect all three repositories before making architectural decisions:

**Latest upstream Butterscotch:**
https://github.com/ButterscotchRunner/Butterscotch

This is the authoritative source for the current GameMaker runner. Use its latest main branch, not the old codebase in the Xbox 360 fork.

**Existing Xbox 360 port:**
https://github.com/ceilingtilefan/Butterscotch-360

Treat this as a reference implementation and a source of lessons learned. It is not the foundation of the new project.

**Xbox 360 SDK:**
https://github.com/xenosworks/xsdk

Use this as the native Xbox 360 platform SDK. Follow its toolchain, CMake integration, hardware documentation, APIs, testing procedures and code guidelines.

Before writing code:

1. Inspect the complete directory structures of all three repositories.
2. Read their READMEs, licences, build configurations, source files, headers, tests, documentation, open issues and relevant pull requests.
3. Check their actual latest commits and record the exact commit hashes that will be used.
4. Read xSDK's `SCOPE.md`, `TODO.md`, `CODE_GUIDELINES.md`, `docs/GUIDE.md`, `docs/GETTING_STARTED.md`, `docs/HARDWARE.md`, `docs/PITFALLS.md` and `docs/PARITY.md`.
5. Inspect Butterscotch's current `CMakeLists.txt`, `src/platformdefs.h`, renderer interfaces, audio interfaces, filesystem interfaces, main loop, platform backends, PS2 implementation, parser, VM and test suite.
6. Inspect the old port's entry point, renderer, audio implementation, filesystem, parser changes and Visual Studio project.
7. Identify incompatibilities between current upstream Butterscotch and the old port. Do not assume old source files can simply be copied into the new project.
8. Produce a concise technical audit and implementation plan, then continue into implementation. Do not stop after writing the plan.

## 2. Architectural decision

**Build a fresh Xbox 360 port from the latest upstream Butterscotch code, with xSDK as its native platform layer.**

Do not base the new implementation on the old Xbox 360 fork.

Start from a clean fork or working branch of the latest upstream Butterscotch. Preserve the original upstream history and make the Xbox-specific changes isolated, understandable and easy to merge with future upstream updates.

Keep the old Xbox 360 repository available as a reference.

Reuse individual concepts or code from it only when they have been reviewed, adapted and tested. Do not blindly copy its old renderer, audio system, filesystem, parser or XDK-specific startup code.

Do not rewrite the GameMaker virtual machine, data parser or other core systems without a demonstrated compatibility or portability reason. Prefer the latest upstream implementations.

The project should be structured so that:

- Upstream Butterscotch changes can be merged without repeatedly rewriting the Xbox port.
- Xbox-specific functionality is isolated in platform/backend files.
- xSDK remains a separately identifiable dependency, pinned to a known commit or version.
- Fixes to common engine functionality can be contributed upstream where appropriate.
- The Xbox implementation does not contaminate desktop or other console backends.
- There is a documented procedure for updating both Butterscotch and xSDK.

## 3. Native Xbox 360 build system

Use xSDK's native GCC/PowerPC toolchain and CMake integration.

Read the actual xSDK build files and sample projects before designing the integration.

The documented xSDK integration includes:

- `cmake/xsdk.cmake`
- `xsdk_add_xex()`
- `xsdk_add_shaders()`
- `libxsdk.a`
- `powerpc-xsdk-elf` toolchain
- xSDK's ELF-to-XEX packaging system

Build the project as a native Xbox 360 `.xex`.

Use the supported xSDK compiler and runtime rather than trying to adapt the old Visual Studio XDK project.

Do not compile all C source files as C++ just to bypass compiler errors. Preserve the language and ABI expected by upstream Butterscotch. Resolve actual compatibility problems properly.

Do not use:

- The old `.sln` or `.vcxproj` as the primary build system.
- `xtl.h` or proprietary XDK-only dependencies.
- Direct3D 9/D3DX9 as the new graphics architecture.
- XDK XAudio2 as the new audio architecture.
- Forced inclusion of the old port's MSVC compatibility header.
- Leaked Microsoft SDK files, binaries, firmware, microcode or other proprietary material.

Respect xSDK's public reverse-engineering-based implementation and licensing requirements.

The build should have clear Debug and Release configurations. Debug should retain useful diagnostics and assertions. Release should use measured optimizations appropriate for the Xbox 360.

Make warnings visible and fix meaningful warnings. Do not hide errors by disabling diagnostics.

## 4. Integrate with current Butterscotch architecture

Current upstream has evolved considerably since the old Xbox fork.

Read the actual current interfaces instead of assuming the old port's interfaces still apply.

In particular, inspect:

- `src/platformdefs.h`
- `src/renderer.h`
- Current platform backends
- Current audio backend architecture
- Current filesystem interface
- Main loop and frame pacing
- Data loading and parser options
- WAD-version configuration
- Texture and surface handling
- Input handling
- Current CMake target structure

The current platform interface includes functions such as:

- `platformInit`
- `platformInitFunctions`
- `platformExit`
- `platformSwapBuffers`
- `platformHandleEvents`
- `platformSleepUntil`

The renderer also has a considerably richer interface than the old fork. Preserve its actual current functionality.

Create a native Xbox 360 platform backend and a native Xenos renderer that implement the current upstream interfaces.

Keep platform-specific source code in clearly separated Xbox-specific files. Only modify common engine files where absolutely necessary.

Do not create placeholder functions that report successful rendering, audio playback or file access when nothing actually happened.

Any unsupported functionality must be explicitly detected, logged and documented.

## 5. Native Xenos graphics renderer

Implement a proper renderer using xSDK's GPU and texture APIs.

This is one of the most important parts of the project.

Do not simply recreate the old D3D9 renderer using different function names.

Use the real capabilities of xSDK:

- GPU initialization and shutdown.
- Presentation and frame synchronization.
- Xenos texture creation and management.
- Tiled texture layouts.
- Render targets and resolves.
- Vertex and index buffers.
- Shader compilation and loading.
- GPU command recording where useful.
- GPU fences and resource lifetime management.
- Proper blending and texture sampling.
- Viewports, scissor rectangles and clipping.
- Primitive rendering.
- Off-screen surfaces.
- Application surfaces.
- Texture filtering.
- Color and alpha handling.

Read the xSDK GPU headers and sample renderers thoroughly before implementing the backend.

Use xSDK's shader compilation pipeline, including xost and `xsdk_add_shaders()`, for shaders that can be built ahead of time.

Do not assume that desktop OpenGL shaders, runtime D3DX compilation or arbitrary desktop GLSL can be used directly on the Xbox 360.

Investigate how current Butterscotch handles GameMaker shaders. Determine which shader capabilities can be implemented natively, which need conversion or compilation, and which cannot be supported yet.

Do not silently replace unsupported shaders with white textures or no-op rendering.

### Rendering correctness

The renderer must preserve GameMaker's actual rendering behavior as closely as possible.

Pay particular attention to:

- Sprite origins and offsets.
- Sprite scaling and rotation.
- Sprite subimages and animation.
- Partial sprite rendering.
- Transparent texture pixels.
- Texture atlas coordinates.
- Tilemaps and room backgrounds.
- Blend modes.
- Alpha blending.
- Color tinting.
- Text and fonts.
- Camera and view transformations.
- GUI rendering.
- Application surfaces.
- Render-to-texture operations.
- Surfaces created and destroyed during gameplay.
- Primitive drawing and vertex buffers.

Implement the full renderer interface required by current upstream, or clearly document and report individual unsupported operations.

Do not optimize away correctness.

### GPU resource management

GPU memory must have explicit ownership and lifetime rules.

Use xSDK's GPU allocations and texture APIs correctly.

Remember that xSDK GPU allocations have 64 KB page granularity. Do not allocate hundreds or thousands of tiny GPU allocations if they can be suballocated from larger blocks.

Use proper alignment, including the documented texture and vertex/index-buffer alignment requirements.

Use GPU fences before reusing memory that may still be referenced by queued GPU commands.

Invalidate GPU caches after CPU-side writes where required.

Respect xSDK's requirement for correct writes to write-combined GPU memory. Use the documented volatile 32-bit stores or the appropriate xSDK memory-copy implementation rather than ordinary stores that may be combined into unsupported accesses.

Keep GPU operations on one drawing thread.

Avoid CPU readbacks and unnecessary GPU/CPU synchronization.

Use render-target and resolve operations rather than repeatedly copying full render surfaces through CPU memory.

Do not assume that a GPU allocation is immediately safe to reuse after a draw call.

## 6. Display and aspect ratio

Support normal Xbox 360 display output through xSDK.

Use the dimensions returned by the xSDK presentation initialization functions. Do not hardcode the assumption that the game itself renders at 1280x720.

Support the game's native logical resolution and preserve its aspect ratio.

Handle:

- 16:9 displays.
- 4:3 displays.
- Letterboxing and pillarboxing where appropriate.
- Different GameMaker game resolutions.
- Correct viewport scaling.
- Integer scaling where suitable.
- Correct positioning of GUI elements.
- Viewports and cameras.
- Resolution changes where the SDK supports them.

The old port had known 4:3 problems. Do not repeat that implementation.

Test aspect-ratio behavior using several logical resolutions, not just Undertale.

Use xSDK's presentation and vblank synchronization facilities rather than inventing an unreliable frame-pacing mechanism.

## 7. CPU, frame pacing and performance

The Xbox 360 has a three-core PowerPC Xenon CPU with six hardware threads.

Do not design the application as though it has modern desktop CPU performance.

Profile before optimizing, and optimize the actual expensive paths.

Important areas include:

- GML bytecode interpretation.
- Instance updates.
- Collision and spatial queries.
- Sprite rendering.
- Texture loading.
- Asset decompression.
- Audio decoding and mixing.
- Surface operations.
- Room loading.
- Memory allocation.

Keep the VM's execution behavior correct.

Respect GameMaker's room speed and timing behavior. Do not force every game into a fixed 60 FPS simulation if its original room speed is different.

Separate simulation timing from presentation where appropriate.

Ensure that slow frames do not cause runaway catch-up loops.

Use bounded accumulators and sensible recovery behavior after a temporary stall.

Input events must not disappear during catch-up frames.

Do not add unnecessary threads. Use the main/drawing thread for GPU operations, and consider separate workers for audio and expensive background loading only when there is a measured benefit.

Do not put locks, heap allocations, logging or expensive processing in high-frequency rendering paths.

Measure:

- Average frame time.
- Worst frame time.
- Frame-time variance.
- VM time.
- Rendering time.
- GPU wait time.
- Texture upload time.
- Audio underruns.
- Memory high-water mark.

A stable frame rate is more important than an impressive average benchmark.

## 8. Memory management

Memory management is a major requirement, not an afterthought.

The Xbox 360 has 512 MB of physical memory, but xSDK's hardware documentation records approximately 480 MB of memory available to a title after kernel and system allocations.

Do not assume all 480 MB is available as free heap. The executable, system allocations, heap, physical GPU allocations and game resources must all be accounted for.

Create a memory-management document and add useful runtime memory diagnostics.

Track at least:

- Executable/static memory.
- General heap usage.
- Parsed `data.win` memory.
- Room and instance memory.
- Texture CPU memory.
- Texture GPU memory.
- Surface/render-target memory.
- Shader memory.
- Audio decoding buffers.
- Audio playback buffers.
- Temporary allocations.
- Peak memory use.
- Failed allocations.

Keep a measured safety reserve rather than allowing the game to consume nearly all available memory.

### Avoiding fragmentation

Use allocation patterns appropriate to a long-running console application.

- Avoid unnecessary small allocations in frequently executed code.
- Reuse temporary buffers.
- Pool frequently created/destroyed objects where profiling justifies it.
- Avoid allocating GPU resources one tiny object at a time.
- Reuse texture and surface resources when safe.
- Release resources when rooms or games no longer need them.
- Check every allocation result.
- Handle allocation failure cleanly.
- Avoid unbounded caches.

Inspect xSDK's current newlib allocator and its large-allocation memory-mapping behavior. Do not build a second allocator without a demonstrated need.

Do not make assumptions about xSDK's heap or physical-memory behavior. Use its current documentation and tests.

### Lazy loading

Investigate and use Butterscotch's existing options and mechanisms for:

- Lazy room loading.
- Lazy texture loading.
- Lazy audio loading.
- Per-chunk loading of game data.

Make these useful on Xbox 360 without introducing incorrect asset lifetimes or excessive loading stalls.

Use asynchronous loading only when it is safe with the current engine architecture.

Make memory usage predictable during transitions between rooms.

### Stack limitations

xSDK documents a 1 MB default main-thread stack.

Avoid large stack arrays and deep recursion. Use appropriately managed heap or static storage for large temporary buffers.

Set sensible explicit stack sizes for any additional threads.

Test for stack overflows and long-running memory leaks.

## 9. Audio system

Replace the old XAudio2 backend with a native xSDK audio backend.

Read:

- Current Butterscotch audio architecture.
- xSDK `include/xsdk/audio.h`.
- xSDK `src/audio.c`.
- xSDK audio examples.
- xSDK audio hardware and threading documentation.

The xSDK audio API supplies 256-sample frames per channel, at 48 kHz, with six channels.

The audio architecture must:

- Maintain stable playback speed.
- Support the source formats used by supported games.
- Convert sample rates correctly.
- Handle mono and stereo sources properly.
- Handle channel layouts appropriately.
- Support volume and master volume.
- Support per-sound gain.
- Support pitch changes.
- Support looping.
- Support pausing and resuming.
- Support stopping individual sounds and all sounds.
- Support simultaneous sound instances.
- Support fades and gain interpolation.
- Support seeking and track position where the engine requires it.
- Handle external audio assets.
- Handle embedded audio assets.
- Avoid excessive memory consumption.

Preserve the semantics expected by the current Butterscotch audio interface.

### Real-time audio requirements

Do not perform OGG decoding, WAV parsing, large allocations or blocking filesystem operations inside a real-time audio callback.

Use a suitable feeder/mixer thread and a bounded audio queue.

Fill missing audio frames with silence rather than submitting invalid data.

Monitor xSDK audio statistics, including silent frames and queue starvation.

The old port had audio playing at incorrect speeds. Treat this as a serious regression test.

Test known sounds with different sample rates and compare their duration and pitch against a desktop reference.

Do not assume that swapping sample bytes alone fixes big-endian audio behavior. Test the complete decode, conversion, mixing and output pipeline.

## 10. Controller input

Use xSDK's controller input facilities rather than the old XInput implementation.

Support:

- D-pad.
- Analog sticks.
- A, B, X and Y.
- Start and Back.
- Triggers.
- Controller disconnect and reconnect.
- Input transitions.
- Correct GameMaker key mappings.
- Configurable mappings where appropriate.

Handle analog deadzones sensibly.

Do not allow a disconnected controller to leave keys permanently stuck.

Preserve current upstream input semantics and integrate the Xbox controls through its existing platform/input abstraction.

Do not poll excessively or add unnecessary input latency.

## 11. Filesystem and game data

Use xSDK's supported filesystem/POSIX functionality.

Respect the documented behavior of the `game:`, `hdd:`, `usb:` and other supported paths.

Implement a robust game-data directory convention.

Support:

- `data.win`.
- External audio assets.
- Other external game assets.
- Configuration files.
- Save data.
- Required asset subdirectories.

Do not assume that every POSIX function available on desktop is implemented by xSDK.

Compare every filesystem/system call Butterscotch actually needs against xSDK's current `docs/PARITY.md` and implementation.

If an operation is not supported, implement a proper alternative or explicitly report the limitation. Do not pretend that it succeeded.

Check file sizes, integer overflows, short reads, short writes, invalid handles, allocation failures and path lengths.

Ensure that game saves are not corrupted by an interrupted write. Use safe temporary-file and rename behavior where appropriate and supported.

## 12. Parser, VM and compatibility

Use the latest upstream parser and VM.

Do not downgrade the engine to match the old Xbox fork.

The current Butterscotch repository supports WAD versions 8–17, through its WAD 14, WAD 16 and WAD 17 build options.

Preserve upstream's supported bytecode functionality unless there is a measured platform limitation.

Build with appropriate bytecode-version options. Do not unnecessarily restrict the Xbox build to bytecode version 16 simply because the original port targeted Undertale.

### Lessons from the old Xbox port

Inspect the old fork's DELTARUNE parser work, including its special sprite type handling and mask-skipping changes.

Understand the underlying bugs and verify whether current upstream already contains the relevant fixes.

Use these as regression tests.

Particularly verify:

- GameMaker 2 `GEN8` handling.
- Bytecode version 16 compatibility.
- Special sprite formats.
- SWF-related sprite records.
- Sprite mask parsing.
- Correct parser position after optional or skipped data.
- Initialization and destruction of parser-owned memory.
- Invalid and truncated input handling.

Do not blindly import old parser changes if current upstream has already solved the issue.

Do not mistake parsing a special sprite successfully for fully rendering that sprite. Document and test both operations independently.

### Primary compatibility targets

Use the following as important test cases:

1. Undertale 1.08, GameMaker Studio 1.4.1804, bytecode/WAD version 16.
2. DELTARUNE SURVEY_PROGRAM, as a separate GameMaker 2 compatibility test.
3. Additional games using the other WAD versions supported by upstream.

Undertale is the main regression target, but the final project must remain a general-purpose GameMaker runner, not become an Undertale-specific executable.

Do not hardcode Undertale game logic into the VM or renderer.

Do not commit copyrighted game data or assets. Test with locally supplied game files.

## 13. GameMaker feature coverage

Create a compatibility checklist from current Butterscotch and its compatibility list.

The port should preserve functionality for:

- Bytecode interpretation.
- Game objects and instances.
- Events and inherited events.
- Timelines.
- Alarms.
- Variables and data structures.
- Arrays and maps.
- Rooms.
- Views and cameras.
- Sprites and animation.
- Backgrounds and tiles.
- Fonts and text.
- Audio groups and sound instances.
- Surfaces.
- Shaders.
- Particles and effects where supported.
- File access.
- Save data.
- Input.
- Timing and random number generation.

Pay special attention to functions or extensions that are stubbed or incomplete in upstream itself.

Do not claim universal compatibility merely because a game reaches its title screen.

Test actual gameplay and transitions.

## 14. Performance configuration and feature selection

Use current upstream's build-time feature switches intelligently.

Evaluate the cost and necessity of:

- WAD14 support.
- WAD16 support.
- WAD17 support.
- Legacy OpenGL.
- Modern OpenGL.
- Physics.
- FMOD.
- Video playback.
- Image decoding.

Do not compile desktop graphics libraries into the Xbox target.

Disable features that cannot run on the platform only after confirming their dependencies and impact.

Do not arbitrarily remove engine features merely to reduce binary size.

Prefer build-time elimination of genuinely unused code rather than maintaining a permanently reduced, incompatible fork.

Video playback may initially use the upstream no-video configuration if xSDK does not support the necessary backend. Make this an explicit, documented limitation rather than leaving a broken video subsystem.

## 15. Testing and quality assurance

Testing must be part of implementation.

Create tests for the Xbox platform backend and renderer, and reuse upstream tests wherever possible.

### Host-side testing

Build and test common code on desktop with:

- Debug configuration.
- AddressSanitizer.
- UndefinedBehaviorSanitizer where compatible.
- Parser regression tests.
- Invalid/truncated `data.win` tests.
- Resource lifetime tests.
- Memory leak checks.
- Audio conversion tests.
- Rendering reference tests where possible.

The Xbox-specific implementation must not break existing upstream desktop builds.

### xSDK build testing

Build the SDK sample projects and its own tests using the documented toolchain.

Build the Butterscotch Xbox target using the xSDK CMake toolchain.

Check:

- Correct PowerPC target.
- Correct big-endian behavior.
- Correct calling convention.
- Correct linking.
- Correct XEX packaging.
- No missing imports.
- No unresolved symbols.
- No compiler warnings left unexplained.
- No accidental desktop dependencies.

### Xbox 360 hardware testing

The actual console is the source of truth.

Use xSDK's logs, tests and hardware documentation.

Xenia may be used for quick startup and crash checks, but do not use a successful Xenia run as proof of hardware compatibility.

On actual Xbox 360 hardware, test:

1. Startup.
2. Game discovery and data loading.
3. Initial room loading.
4. Title/menu navigation.
5. Controller input.
6. Sprite rendering.
7. Transparency and blending.
8. Audio playback.
9. Music playback.
10. Sound effects.
11. Game-speed consistency.
12. Transitions between rooms.
13. Save/load behavior.
14. 4:3 output.
15. 16:9 output.
16. Extended gameplay.
17. Memory stability.
18. Repeated room transitions.
19. Error handling.
20. Clean application exit.

Run longer sessions to identify memory leaks, fragmentation, audio underruns and accumulated resource-lifetime bugs.

If physical console access is unavailable, clearly label hardware-dependent tests as unverified. Never claim that a game works on a real Xbox 360 when it has only been tested in an emulator.

## 16. Diagnostics and profiling

Create useful logging without flooding the frame loop.

Log:

- Startup and shutdown.
- xSDK initialization status.
- Game discovery.
- Game metadata and WAD version.
- Parser errors.
- Unsupported functionality.
- Renderer errors.
- Shader compilation/loading errors.
- Texture loading failures.
- Audio initialization errors.
- Audio underrun statistics.
- Allocation failures.
- Memory usage and high-water marks.
- Frame timing.
- GPU synchronization failures.

Where possible, provide a diagnostic mode that shows performance and memory statistics.

A crash should leave enough information to identify the subsystem that failed.

Do not silently swallow errors.

## 17. Upstream updateability

Future Butterscotch updates are a major design requirement.

Make the port maintainable as upstream evolves.

Keep platform-specific changes out of the common VM and parser.

Maintain a clean upstream remote and record the exact upstream commit currently integrated.

Pin the xSDK dependency to a known revision. Document how to update it independently.

Create a document explaining:

- How to update Butterscotch from upstream main.
- How to update xSDK.
- Which files contain Xbox-only changes.
- Which patches affect common engine code.
- Which patches could be submitted upstream.
- How to run the regression suite after an update.
- How to build the XEX after an update.

Keep local modifications small and isolated.

Do not silently merge a new upstream revision without testing the Xbox build and compatibility targets.

If a common engine fix is unavoidable, make it a small, separately identifiable change.

## 18. Documentation and deliverables

Produce:

1. Working Xbox 360 source code.
2. Native xSDK CMake build configuration.
3. Xbox-specific platform backend.
4. Native Xenos renderer.
5. xSDK audio backend.
6. xSDK input integration.
7. Filesystem integration.
8. Memory diagnostics.
9. Logging and error handling.
10. Host-side regression tests.
11. Xbox-specific tests where practical.
12. Build instructions.
13. Deployment instructions for supported RGH/JTAG consoles.
14. Known limitations.
15. Performance and memory documentation.
16. Upstream synchronization instructions.
17. A README describing supported features and compatibility.

Document which features are complete, partial or unsupported.

Do not use a feature checklist that marks a feature complete just because its function exists. It must actually work.

## 19. Implementation strategy

Work in small, testable milestones.

Suggested order:

**Milestone 1 — Audit and project setup**
- Inspect all sources and record revisions.
- Set up the new branch/repository.
- Pin xSDK.
- Create the cross-compilation build.
- Produce a minimal XEX using xSDK.
- Confirm that common upstream desktop builds remain unaffected.

**Milestone 2 — Platform and startup**
- Initialize the xSDK runtime.
- Initialize logging.
- Handle controller input.
- Open the display.
- Implement startup and clean shutdown.
- Load a minimal game configuration.

**Milestone 3 — Basic renderer**
- Implement clear/present.
- Render a textured quad.
- Upload and sample a texture.
- Verify scaling and display output.
- Test GPU synchronization.

**Milestone 4 — Butterscotch renderer integration**
- Implement the renderer interface.
- Support sprites, texture pages, fonts, blending, primitives, views and surfaces.
- Test graphical reference cases.

**Milestone 5 — Game loading and VM**
- Integrate current upstream data parsing and VM.
- Test Undertale's data.
- Verify GameMaker 1.4/WAD16 behavior.
- Test room and object initialization.

**Milestone 6 — Audio**
- Implement the xSDK audio backend.
- Verify sample-rate conversion, playback speed and pitch.
- Test OGG/WAV, looping and simultaneous sounds.
- Measure audio underruns.

**Milestone 7 — Memory and performance**
- Implement memory tracking.
- Optimize allocations.
- Implement safe lazy loading.
- Profile the VM and renderer.
- Reduce expensive CPU and GPU operations.

**Milestone 8 — Compatibility and stability**
- Run Undertale regressions.
- Run DELTARUNE parser regressions.
- Test room transitions, saves and extended sessions.
- Fix crashes and incorrect behavior.

**Milestone 9 — Updateability and release preparation**
- Finalize upstream synchronization.
- Finalize build documentation.
- Produce a clean Release XEX.
- Publish an honest compatibility and limitations checklist.

Do not artificially stop at a milestone if it is possible to complete the next one. Continue implementing and testing until the environment or missing hardware genuinely prevents further progress.

## 20. Critical engineering rules

- Correctness before optimization.
- Measure before optimizing.
- Preserve upstream behavior.
- Prefer clean platform abstractions.
- No unnecessary rewrites of the VM.
- No obsolete XDK dependencies.
- No fake implementation of unsupported features.
- No unchecked allocations.
- No unchecked file operations.
- No unsafe assumptions about byte order.
- No unbounded per-frame allocations.
- No GPU resource reuse before synchronization.
- No large stack allocations.
- No uncontrolled audio-buffer growth.
- No busy-wait infinite loops on fatal errors.
- No silent loss of rendering or audio functionality.
- No false claims about hardware testing.
- Keep commits small and logically separated.
- Follow xSDK's code guidelines wherever applicable.

## Final objective

Deliver a genuine, native Xbox 360 version of the latest Butterscotch engine using xSDK.

It should be:

- Stable over long play sessions.
- Efficient with the Xbox 360's memory and CPU.
- Correct with the Xenos GPU and its memory requirements.
- Reliable with audio and controller input.
- Capable of running Undertale 1.08.
- Progressively compatible with additional supported GameMaker games.
- Easy to update when upstream Butterscotch changes.
- Clearly documented and testable.

The existing Xbox 360 port is a reference for lessons learned, not a foundation to preserve.

Make the new implementation clean enough that it can continue evolving alongside upstream Butterscotch instead of becoming another abandoned, outdated console fork.

Start by inspecting the actual checked-out source revisions and producing the audit. Then implement the project, build it, run every test available in the environment, and clearly report anything that still requires physical Xbox 360 verification.
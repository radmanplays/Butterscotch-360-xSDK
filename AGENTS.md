# Butterscotch Xbox 360 — Project Instructions

## Main Objective

Build a stable, maintainable native Xbox 360 port of the latest upstream Butterscotch GameMaker runner using xenosworks/xsdk.

The existing Butterscotch-360 repository is a reference implementation only. The new port must be based on current upstream Butterscotch and use xSDK as its native platform layer.

## Mandatory Project Documents

These files are the persistent source of truth:

- docs/PORTING_SPEC.md — Complete project requirements.
- docs/PORTING_STATUS.md — Current progress, completed work, blockers and next actions.
- docs/ARCHITECTURE.md — Current system architecture.
- docs/DECISIONS.md — Accepted technical decisions and their reasoning.
- docs/COMPATIBILITY.md — Compatibility and regression-test results.

Read these documents before beginning implementation and whenever resuming work after compaction or a new session.

Do not rely exclusively on conversation history.

## Architectural Rules

- Use the latest compatible upstream Butterscotch source.
- Use xSDK, its native PowerPC toolchain and CMake integration.
- Use a native Xenos graphics backend.
- Keep Xbox-specific functionality isolated from common engine code.
- Do not use the old XDK/D3D9/XAudio2 implementation as the new architecture.
- Do not unnecessarily rewrite the VM or data parser.
- Keep upstream updates straightforward.
- Pin and document upstream and xSDK revisions.

## Hardware Requirements

The Xbox 360 has limited CPU, memory and GPU resources.

Always consider:

- Approximately 480 MB maximum title memory as documented by xSDK, minus allocations already in use.
- GPU allocation granularity and alignment.
- Big-endian PowerPC behavior.
- GPU synchronization and resource lifetimes.
- The six hardware threads.
- The limited default thread stack.
- Audio buffering and real-time processing.
- Memory fragmentation and long-session stability.

Measure performance instead of guessing.

## Engineering Rules

- Correctness before optimization.
- Check every allocation and resource operation.
- Do not silently ignore errors.
- Do not introduce unbounded allocations.
- Do not reuse GPU memory before synchronization.
- Do not perform expensive operations inside real-time audio callbacks.
- Keep changes isolated and understandable.
- Preserve existing user changes.
- Inspect git status and diffs before committing.
- Do not claim that functionality works without testing it.

## Persistent Progress

After completing each milestone:

1. Update PORTING_STATUS.md.
2. Record changed files and important implementation details.
3. Record build and test commands and their actual results.
4. Record remaining problems and hardware-dependent verification.
5. Update DECISIONS.md if an important architectural decision changed.
6. Make a logically scoped Git commit when appropriate.

Before ending a session, leave an explicit next action.

After compaction or a new session, reread the project documents and inspect git status, git log and outstanding changes before continuing.

## Hardware Verification

An emulator build is not proof of physical Xbox 360 compatibility.

Clearly distinguish:
- Host-side tested.
- Cross-compiled successfully.
- Emulator tested.
- Physical Xbox 360 tested.

Never claim physical hardware verification without actual console test results.

# Xbox 360 surface regression fixture

This is a small GameMaker: Studio 1.4 / WAD16-compatible test scene for isolating
surface trails, stale pixels, viewport/scissor errors, and the cyan bands reported
after surface creation.

## Build the test game

The repository intentionally does not contain a compiled `data.win` or a
GameMaker project binary. Create a new GameMaker: Studio 1.4 project and:

1. Set the room size to **640x480**.
2. Create an object named `obj_surface_regression`.
3. Paste `Create.gml`, `Step.gml`, and `Draw.gml` into that object's matching events.
4. Place one instance of the object in the room.
5. Build the project for Windows to produce `data.win`.
6. Copy that `data.win` beside the diagnostic `butterscotch.xex` on Xenia or the console.

The fixture uses only built-in GML functions. It does not need Undertale assets,
shaders, sound, or a save file.

## What it tests

- A real 320x240 user surface created at runtime.
- Clearing and redrawing that surface every frame.
- Switching between the user surface and the room/application surface.
- A moving white block inside the user surface.
- A moving cyan circle outside the user surface.
- Fixed red/green/blue/yellow surface-corner markers.
- Distinct cyan, magenta, yellow and green screen-edge sentinels.

## Expected result

- Exactly one white block and one cyan circle are visible at their current positions.
- No previous positions remain as trails.
- All four corner markers remain in their correct corners.
- The four screen-edge sentinels stay at the edges and retain their colours.
- No extra cyan/blue bands appear outside the intentional cyan top edge or anywhere
  else in the frame.

Photograph or capture the whole 1280x720 output, including the edges. Please also
save the adjacent `butterscotch.log` and record the diagnostic XEX SHA-256.

## Diagnostic XEX

Run the GitHub Actions workflow **Xbox 360 surface regression build** manually.
It cross-compiles a diagnostic XEX with `ENABLE_X360_SELFTESTS=ON`, packages it,
and uploads the XEX plus this fixture as an artifact. The renderer's existing
capture self-test runs when the app surface is active and writes pixel-check
results to the log.

The workflow does **not** run Xenia: the hosted runner has no configured Xenia
Edge environment, no Undertale/test-game `data.win`, and no physical Xenos GPU.
Use the produced artifact with your own Xenia setup or console. A green build is
not evidence that the rendering regression passed.

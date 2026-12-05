#include <stddef.h>

#include "common.h"
#include "loop.h"
#include "platformdefs.h"

// Startup for the native Xbox 360 backend. xSDK's libxsdk.a supplies the real entry point: it opens
// the log, runs constructors and calls main(). The title directory is game:\ (the folder the .xex
// was launched from), which is where data.win and any files the game itself reads are placed.
// (textures.bin is a PS Vita bundle and is not used here.)
//
// There is no command line on the console. The configuration below is the port's fixed configuration;
// development-only switches remain in CommandLineArgs for later debugging builds.

int main(int argc, char *argv[]) {
    (void) argc;

    CommandLineArgs args = {0};

    args.exitAtFrame = -1;
#ifdef ENABLE_VM_TRACING
    args.traceBytecodeAfterFrame = 0;
#endif
    args.speedMultiplier = 1.0;
    args.fastForwardSpeed = 0.0;
    // The shipped Windows data.win files (Deltarune's chapter selector included) hand off to
    // other WADs in an os_type switch that only has a Windows case. Other embedded ports already
    // report Windows to the VM; the backend is chosen by compile-time flags, so do the same here.
    args.osType = OS_WINDOWS;
#ifdef X360_PROFILER_FRAMES
    // Development builds only (-DX360_PROFILER_FRAMES=N). The profiler itself is only compiled in
    // when the platform's ENABLE_VM_GML_PROFILER option is enabled; this just selects the report
    // interval without changing normal gameplay.
    args.profilerFramesBetween = X360_PROFILER_FRAMES;
#else
    args.profilerFramesBetween = 0;
#endif
    args.loadType = DATAWINLOADTYPE_LOAD_IN_MEMORY_AHEAD_OF_TIME;

    // Milestone 2 bootstrap by default: the engine can run with the no-op renderer to exercise
    // DataWin parsing, the VM, the platform layer, input, presentation pacing and shutdown.
    // When the native Xenos renderer is enabled in the build (Milestone 3), select it here.
#ifdef ENABLE_XBOX360_RENDERER
    args.renderer = XBOX360;
#else
    args.renderer = NOOP;
#endif

    args.dataWinPath = "game:/data.win";
    args.saveFolder = "game:/";

    const char *argv0 = (argc > 0 && argv != NULL && argv[0] != NULL) ? argv[0] : "game:/butterscotch.xex";
    const int result = loop(args, argv0);

    freeCommandLineArgs(&args);
    return result;
}

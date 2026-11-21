#include <stdint.h>
#include <string.h>

#include "common.h"
#include "gettime.h"
#include "platformdefs.h"
#include "runner_mouse.h"
#include "x360_input.h"
#include "x360_platform.h"

#include "xsdk/display.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/terminate.h"
#include "xsdk/thread.h"

// Platform layer for the native Xbox 360 backend.
//
// Ownership:
//   - platformInit() opens the GPU and the 720p presentation chain and platformExit() closes them.
//   - The renderer acquires the front buffer with X360_presentBegin() at the start of a drawn frame
//     and draws into eDRAM. platformSwapBuffers() resolves eDRAM into that front buffer and queues it.
//   - When no renderer acquires a frame (the no-op bootstrap renderer), platformSwapBuffers() still
//     acquires and presents a frame so display pacing and the present path are exercised.
//
// The display is fixed at 1280x720; GameMaker's window functions report that size regardless of the
// game's requested window. The engine scales through its application surface.

static Runner *s_runner = NULL;
static int32_t s_width = 0;
static int32_t s_height = 0;
static bool s_platform_open = false;
static bool s_gpu_open = false;
static bool s_present_open = false;
static bool s_frame_begun = false;
static bool s_present_failing = false;
static uint32_t s_frame_address = 0;
static volatile bool s_terminate_requested = false;
static uint32_t s_resolve_clear = X360_EDRAM_CLEAR_ARGB;

static void x360_on_terminate(void) {
    // Called by the kernel when Xbox Home ends the title. Only signal the frame loop here: no
    // allocation, no GPU call, no log from a frozen title.
    s_terminate_requested = true;
}

bool X360_presentBegin(void) {
    if (s_frame_begun)
        return true;
    if (!s_present_open)
        return false;

    uint32_t address = 0;
    const NTSTATUS status = xsdk_present_begin(&address, X360_PRESENT_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) {
        // A controller that disconnects or the Guide opening can make one acquisition fail; do not
        // flood the log when it fails for several frames in a row.
        if (!s_present_failing)
            logError("xbox360: xsdk_present_begin failed: 0x%08X\n", (unsigned) status);
        s_present_failing = true;
        return false;
    }
    if (s_present_failing) {
        logInfo("xbox360: presentation recovered\n");
        s_present_failing = false;
    }

    s_frame_address = address;
    s_frame_begun = true;
    return true;
}

uint32_t X360_presentAddress(void) {
    return s_frame_address;
}

bool platformInit(int32_t reqW, int32_t reqH, const char *title, bool headless, bool fullscreen) {
    (void) reqW;
    (void) reqH;
    (void) fullscreen;

    if (headless) {
        // The console has no window to hide and no off-screen path worth pretending to render into.
        logError("xbox360: headless mode is not supported on the console\n");
        return false;
    }

    logInfo("butterscotch-xbox360: Butterscotch %s, xSDK %s\n",
        X360_BUTTERSCOTCH_REVISION, X360_XSDK_REVISION);
    logInfo("butterscotch-xbox360: starting '%s'\n", title != NULL ? title : "Butterscotch");

    NTSTATUS status = xsdk_gpu_open();
    if (!NT_SUCCESS(status)) {
        logError("xbox360: xsdk_gpu_open failed: 0x%08X\n", (unsigned) status);
        return false;
    }
    s_gpu_open = true;

    uint32_t width = 0;
    uint32_t height = 0;
    status = xsdk_present_open(XSDK_DISPLAY_720P, X360_PRESENT_BUFFERS, X360_PRESENT_SWAP_INTERVAL,
        &width, &height);
    if (!NT_SUCCESS(status)) {
        logError("xbox360: xsdk_present_open failed: 0x%08X\n", (unsigned) status);
        (void) xsdk_gpu_close();
        s_gpu_open = false;
        return false;
    }
    s_present_open = true;

    s_width = (int32_t) width;
    s_height = (int32_t) height;
    s_frame_begun = false;
    s_frame_address = 0;
    s_present_failing = false;
    s_terminate_requested = false;
    s_resolve_clear = X360_EDRAM_CLEAR_ARGB;
    s_platform_open = true;

    xsdk_on_terminate(x360_on_terminate);

    logInfo("xbox360: display open at %dx%d\n", (int) width, (int) height);
    return true;
}

void platformInitFunctions(Runner *runner) {
    s_runner = runner;
    if (runner != NULL) {
        runner->setCursor = NULL;
        runner->currentCursor = GML_CR_DEFAULT;
    }
}

void platformExit(void) {
    // A frame can be left acquired if the engine stops between beginFrame and swap. Resolve it so
    // the GPU is not torn down with an unfinished target.
    if (s_frame_begun) {
        xsdk_gpu_resolve(s_frame_address, (uint32_t) s_width, (uint32_t) s_height, s_resolve_clear);
        xsdk_present_end();
        s_frame_begun = false;
    }

    if (s_present_open) {
        xsdk_present_close();
        s_present_open = false;
    }

    if (s_gpu_open) {
        const NTSTATUS status = xsdk_gpu_close();
        if (!NT_SUCCESS(status))
            logError("xbox360: xsdk_gpu_close failed: 0x%08X\n", (unsigned) status);
        s_gpu_open = false;
    }

    s_platform_open = false;
    s_runner = NULL;
}

void platformSwapBuffers(void) {
    if (!s_present_open)
        return;

    // With the native renderer the frame was acquired in beginFrame. With the no-op bootstrap
    // renderer nothing acquired it yet; acquire it here so the display still vblanks and the
    // present path stays covered.
    if (!s_frame_begun && !X360_presentBegin())
        return;

    // Be explicit about the clear here: a surface resolve earlier in the frame toggles the copy
    // control bits, and if those were left off the host eDRAM would keep last frame's GUI and the
    // next frame would draw over stale pixels.
    xsdk_gpu_set_resolve_clears(true, true);
    xsdk_gpu_resolve(s_frame_address, (uint32_t) s_width, (uint32_t) s_height, s_resolve_clear);

    // Queue the frame; the vblank callback shows it once the GPU has finished it. The display stays
    // alive if present_end fails, and the next frame tries again.
    xsdk_present_end();
    s_frame_begun = false;
}

bool platformHandleEvents(void) {
    if (s_terminate_requested)
        return true;
    X360Input_poll(s_runner);
    return s_terminate_requested;
}

void platformGetMousePos(double *xPos, double *yPos) {
    // There is no mouse hardware. The controller->mouse mapping (CONFIG.JSN) may drive a virtual
    // cursor; otherwise this reports a fixed position rather than inventing movement.
    X360Input_getMousePos(xPos, yPos);
}

bool platformGetWindowSize(int32_t *outW, int32_t *outH) {
    if (outW == NULL || outH == NULL || !s_platform_open)
        return false;
    *outW = s_width;
    *outH = s_height;
    return true;
}

bool platformGetScaledWindowSize(int32_t *outW, int32_t *outH) {
    // The display scales 1280x720 to the console's output; the engine sees the drawable size.
    return platformGetWindowSize(outW, outH);
}

void platformSetWindowSize(int32_t width, int32_t height) {
    // window_set_size() cannot resize the console's video mode. The engine's application surface
    // still follows the game's requested size, so log only when the request differs from the
    // drawable and do not change the presentation size.
    static bool warned = false;
    if (!warned && (width != s_width || height != s_height)) {
        logWarn("xbox360: window size %dx%d ignored; the display is %dx%d\n",
            (int) width, (int) height, (int) s_width, (int) s_height);
        warned = true;
    }
}

void platformSetWindowTitle(const char *title) {
    // There is no title bar; keep the name in the log for game_change diagnostics.
    logInfo("xbox360: title '%s'\n", title != NULL ? title : "");
}

void X360_setResolveClear(uint32_t argb) {
    s_resolve_clear = argb;
}

void *platformGetProcAddress(const char *name) {
    // No OpenGL on the console. Returning a symbol would make the GL path think it can run.
    (void) name;
    return NULL;
}

void platformSleepUntil(uint64_t time) {
    // xsdk_thread_sleep has millisecond granularity, so sleep while more than a millisecond remains
    // and yield for the last one. A failed sleep is harmless: the spin below still reaches the
    // deadline.
    for (;;) {
        const uint64_t now = nowNanos();
        if (now >= time)
            return;
        const uint64_t remaining = time - now;
        if (remaining > 1000000)
            (void) xsdk_thread_sleep((uint32_t) ((remaining - 1000000) / 1000000));
        else
            YIELD();
    }
}

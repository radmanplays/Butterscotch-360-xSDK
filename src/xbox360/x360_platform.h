#ifndef _BS_X360_PLATFORM_H_
#define _BS_X360_PLATFORM_H_

#include <stdbool.h>
#include <stdint.h>

// Internal interface between the Xbox 360 platform layer and the native renderer.
//
// The platform owns the GPU and display lifetime. The renderer acquires the frame with
// X360_presentBegin() in its beginFrame callback, draws into eDRAM, and the shared loop calls
// platformSwapBuffers() afterwards; that function resolves eDRAM into the acquired front buffer,
// waits for the GPU where necessary, and calls xsdk_present_end().

enum {
    // Two front buffers and one vblank per frame: enough for the engine's frame pacing without
    // allowing a late frame to queue up behind several others.
    X360_PRESENT_BUFFERS = 2,
    X360_PRESENT_SWAP_INTERVAL = 1,
    // The Guide's first opening held a frame up 2.7 s (xSDK docs/HARDWARE.md, "The Guide, milestone 37").
    X360_PRESENT_TIMEOUT_MS = 5000,
    // eDRAM is cleared to opaque black after each resolve. The renderer clears it again at the
    // start of every frame; this value only defines the state of the pass it inherits.
    X360_EDRAM_CLEAR_ARGB = 0xFF000000u,
};

// Pinned revisions reported in the log at startup. Keep in sync with deps/xsdk.rev and the
// Butterscotch commit recorded in docs/PORTING_STATUS.md.
#define X360_BUTTERSCOTCH_REVISION "af7f70188d128815ca7ed8c52f9e93fb8d939d39"
#define X360_XSDK_REVISION "ade2c81d914634834d77394c5d9f8c4575f395bc"

// Acquires the next front buffer and stores its address. Idempotent within a frame: a second call
// before platformSwapBuffers() returns the same buffer. Returns false (and logs at a bounded rate)
// if the display is not open or the front buffer could not be acquired.
bool X360_presentBegin(void);

// Address of the front buffer acquired by X360_presentBegin(), or 0 before the first success.
uint32_t X360_presentAddress(void);

// Sets the ARGB colour used when the platform resolves/clears eDRAM for the current frame.
// Defaults to X360_EDRAM_CLEAR_ARGB.
void X360_setResolveClear(uint32_t argb);

#endif /* _BS_X360_PLATFORM_H_ */

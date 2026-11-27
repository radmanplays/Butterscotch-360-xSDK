// Xbox 360 build probe: the Milestone 1 deliverable for the Butterscotch port.
// It opens xSDK's log, GPU and display, resolves a cleared frame into the front buffer every frame,
// reads one pixel of the first resolved frame back through a texture download, logs PASS/FAIL and
// leaves after a fixed number of frames (or Back). No Butterscotch code is linked; this proves the
// toolchain, libxsdk, the link script, XEX packaging and the core present/resolve path.

#include <stdbool.h>
#include <stdint.h>

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/texture.h"

enum {
	SPLASH_MS = 1500,
	BUFFERS = 2,
	SWAP_INTERVAL = 1,
	// The Guide's first opening held a frame up 2.7 s (xsdk docs/HARDWARE.md, "The Guide, milestone 37").
	BEGIN_TIMEOUT_MS = 5000,
	FENCE_TIMEOUT_MS = 2000,
	CLEAR_ARGB = 0xFF3050A0,
	MAX_WIDTH = 1280,
	FRAMES = 180,
};

static uint32_t passed_count;
static uint32_t failed_count;

static void check(const char *name, bool passed)
{
	xsdk_log_write("%s: %s", passed ? "PASS" : "FAIL", name);
	passed_count += passed;
	failed_count += !passed;
}

// Pixel (x, y) of a resolved frame. The front buffer is laid out as a tiled A8R8G8B8 texture and holds
// each pixel's bytes B, G, R, A, so download untiles it and the word is swapped (xsdk docs/HARDWARE.md,
// "A title's buffer on screen").
static uint32_t frame_pixel(uint32_t address, uint32_t width, uint32_t height, uint32_t x, uint32_t y)
{
	XsdkTexture frame;
	if (width > MAX_WIDTH || !NT_SUCCESS(xsdk_texture_init(&frame, XSDK_FORMAT_A8R8G8B8, width, height, 1, true)))
		return 0;
	xsdk_texture_attach(&frame, xsdk_present_pixels(address));
	static uint32_t row[MAX_WIDTH];
	xsdk_texture_download_rows(&frame, 0, y, 1, row, sizeof row);
	return __builtin_bswap32(row[x]);
}

static void check_first_frame(uint32_t address, uint32_t width, uint32_t height)
{
	const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	if (!NT_SUCCESS(status))
		xsdk_log_write("probe: xsdk_gpu_wait failed: 0x%08X", (unsigned)status);
	const uint32_t points[][2] = {
		{ 0, 0 },
		{ width / 2, height / 2 },
		{ width - 1, height - 1 },
	};
	bool held = NT_SUCCESS(status);
	for (uint32_t i = 0; i < sizeof points / sizeof points[0] && held; i++) {
		const uint32_t pixel = frame_pixel(address, width, height, points[i][0], points[i][1]);
		if (pixel != CLEAR_ARGB) {
			xsdk_log_write("probe: pixel (%u, %u) held %08X, not %08X", (unsigned)points[i][0],
				(unsigned)points[i][1], (unsigned)pixel, (unsigned)CLEAR_ARGB);
			held = false;
		}
	}
	check("probe: the first resolved frame holds the clear colour", held);
}

int main(void)
{
	xsdk_log_write("butterscotch-xbox360: probe start");
	// Keep in sync with src/xbox360/x360_platform.h and deps/xsdk.rev.
	xsdk_log_write("butterscotch-xbox360: Butterscotch bef541a9b2dfb3240121ae79e95529473ff87c4f, xSDK 9e6de98f6b5d737bce0fecd2864edae94bdd2637");

	const NTSTATUS splash = xsdk_splash_show(SPLASH_MS);
	if (!NT_SUCCESS(splash))
		xsdk_log_write("probe: xsdk_splash_show failed: 0x%08X (continuing)", (unsigned)splash);

	NTSTATUS status = xsdk_gpu_open();
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("probe: xsdk_gpu_open failed: 0x%08X", (unsigned)status);
		check("probe: the GPU opens", false);
		return 1;
	}
	check("probe: the GPU opens", true);

	uint32_t width = 0;
	uint32_t height = 0;
	status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &width, &height);
	if (!NT_SUCCESS(status)) {
		xsdk_log_write("probe: xsdk_present_open failed: 0x%08X", (unsigned)status);
		check("probe: the display opens", false);
		(void)xsdk_gpu_close();
		return 1;
	}
	xsdk_log_write("probe: the display is %ux%u", (unsigned)width, (unsigned)height);
	check("probe: the display opens", true);
	check("probe: the drawable is 1280x720", width == 1280 && height == 720);

	bool presented = true;
	bool escaped = false;
	uint32_t frames_done = 0;
	for (uint32_t frame = 0; frame < FRAMES; frame++) {
		INPUT_STATE input = { 0 };
		if (XamInputGetState(0, 0, &input) == ERROR_SUCCESS && (input.gamepad.buttons & INPUT_GAMEPAD_BACK)) {
			escaped = true;
			break;
		}
		uint32_t address = 0;
		const NTSTATUS begun = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		if (!NT_SUCCESS(begun)) {
			xsdk_log_write("probe: xsdk_present_begin failed at frame %u: 0x%08X", (unsigned)frame,
				(unsigned)begun);
			presented = false;
			break;
		}
		// A resolve copies eDRAM into the front buffer, then clears eDRAM for the next frame.
		xsdk_gpu_resolve(address, width, height, CLEAR_ARGB);
		// Frame 0 copies whatever eDRAM held; frame 1 is the first cleared frame.
		if (frame == 1)
			check_first_frame(address, width, height);
		xsdk_present_end();
		frames_done = frame + 1;
	}
	check("probe: every frame was presented", presented);
	xsdk_log_write("probe: %u frames%s", (unsigned)frames_done, escaped ? ", Back pressed" : "");

	xsdk_present_close();
	status = xsdk_gpu_close();
	if (!NT_SUCCESS(status))
		xsdk_log_write("probe: xsdk_gpu_close failed: 0x%08X", (unsigned)status);
	check("probe: the GPU closes", NT_SUCCESS(status));

	xsdk_log_write("probe: checks: %u passed, %u failed", (unsigned)passed_count, (unsigned)failed_count);
	xsdk_log_write("butterscotch-xbox360: probe done");
	return failed_count == 0 ? 0 : 1;
}

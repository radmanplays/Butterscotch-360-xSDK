#ifndef _BS_X360_RENDERER_H_
#define _BS_X360_RENDERER_H_

#include "common.h"
#include "renderer.h"

// Native Xbox 360 (Xenos) renderer. Created by the Xbox 360 platform path in loop.c once
// the renderer is wired in (Milestone 3). The platform layer owns display/GPU lifetime and
// performs the final eDRAM resolve + present in platformSwapBuffers().
Renderer* X360Renderer_create(void);

#endif /* _BS_X360_RENDERER_H_ */
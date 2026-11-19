#ifndef _BS_X360_INPUT_H_
#define _BS_X360_INPUT_H_

struct Runner;

// Polls XamInputGetState for the console's four controller slots and fills the upstream gamepad
// state, pushes any requested rumble through XamInputSetState, and translates controller 1 into the
// GML keyboard/mouse inputs the mapping in CONFIG.JSN (or the compiled-in default) describes.
// Called once per frame from platformHandleEvents().
void X360Input_poll(struct Runner *runner);

// Cursor position in window pixels for platformGetMousePos(). Reports (0,0) unless the controller to
// mouse mapping is enabled, so the port never invents mouse movement the title did not ask for.
void X360Input_getMousePos(double *xPos, double *yPos);

#endif /* _BS_X360_INPUT_H_ */

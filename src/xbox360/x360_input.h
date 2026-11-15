#ifndef _BS_X360_INPUT_H_
#define _BS_X360_INPUT_H_

struct Runner;

// Polls XamInputGetState for the console's four controller slots and fills the upstream gamepad
// state. Called once per frame from platformHandleEvents(). Keyboard and mouse input do not exist
// on the console; this backend never fabricates them.
void X360Input_poll(struct Runner *runner);

#endif /* _BS_X360_INPUT_H_ */

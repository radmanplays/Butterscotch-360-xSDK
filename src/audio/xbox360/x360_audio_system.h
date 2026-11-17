#ifndef _BS_X360_AUDIO_SYSTEM_H_
#define _BS_X360_AUDIO_SYSTEM_H_

#include "common.h"
#include "audio_system.h"

// Native Xbox 360 audio backend.
//
// Decodes embedded (AUDO) or external sound data -- Ogg Vorbis and PCM WAV -- to 16-bit PCM,
// mixes the active voices into the kernel's 256-sample, 48 kHz, six-channel float frames on a
// dedicated feeder thread, and plays them through xsdk_audio_*. The structure is opaque; only
// the AudioSystem base is exposed and it must remain the first member so the vtable callbacks
// can cast an AudioSystem* back to the backend.
typedef struct X360AudioSystem X360AudioSystem;

X360AudioSystem* X360AudioSystem_create(void);

#endif /* _BS_X360_AUDIO_SYSTEM_H_ */

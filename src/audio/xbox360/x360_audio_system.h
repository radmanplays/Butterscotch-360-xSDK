#ifndef _BS_X360_AUDIO_SYSTEM_H_
#define _BS_X360_AUDIO_SYSTEM_H_

#include "common.h"
#include "audio_system.h"

// Stub Xbox 360 audio backend (Milestone 4 bootstrap).
// Silent/no-op implementation compatible with the engine's AudioSystem interface so the
// console build can link and run without audio. Replace with an xSDK-backed mixer that feeds
// 256-sample 48 kHz float frames (no decoding/allocation in the real-time callback).

typedef struct {
    AudioSystem base;
} X360AudioSystem;

X360AudioSystem* X360AudioSystem_create(void);

#endif /* _BS_X360_AUDIO_SYSTEM_H_ */

#include "x360_audio_system.h"
#include "fmod/fmod.h"
#include "data_win.h"
#include "stb_ds.h"

#include <stdlib.h>

static void x360Init(AudioSystem* audio, DataWin* dataWin, MAYBE_UNUSED FileSystem* fileSystem) {
    audio->dw = dataWin;
    arrput(audio->audioGroups, dataWin);
}

static void x360Destroy(AudioSystem* audio) {
    Fmod_audioDestroy(audio);
    free(audio->groupGains);
    arrfree(audio->audioGroups);
    free(audio);
}

static void x360Update(AudioSystem* audio, float deltaTime) {
    AudioSystem_updateGroupGains(audio, deltaTime);
}

static int32_t x360PlaySound(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundIndex, MAYBE_UNUSED int32_t priority, MAYBE_UNUSED bool loop) {
    return -1;
}

static int32_t x360PlayEncoded(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED const uint8_t* data, MAYBE_UNUSED size_t bytes, MAYBE_UNUSED bool loop) {
    return -2;
}

static void x360SetSoundSpatial(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t instanceId, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float z, MAYBE_UNUSED float vx, MAYBE_UNUSED float vy, MAYBE_UNUSED float vz, MAYBE_UNUSED float ref, MAYBE_UNUSED float max, MAYBE_UNUSED float factor) {}
static void x360SetListenerPosition(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float z) {}
static void x360StopSound(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) {}
static void x360StopAll(MAYBE_UNUSED AudioSystem* audio) {}
static bool x360IsPlaying(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) { return false; }
static void x360PauseSound(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) {}
static void x360ResumeSound(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) {}
static void x360PauseAll(MAYBE_UNUSED AudioSystem* audio) {}
static void x360ResumeAll(MAYBE_UNUSED AudioSystem* audio) {}
static void x360SetSoundGain(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance, MAYBE_UNUSED float gain, MAYBE_UNUSED uint32_t timeMs) {}
static float x360GetSoundGain(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) { return 1.0f; }
static void x360SetSoundPitch(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance, MAYBE_UNUSED float pitch) {}
static float x360GetSoundPitch(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) { return 1.0f; }
static float x360GetTrackPosition(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) { return 0.0f; }
static void x360SetTrackPosition(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance, MAYBE_UNUSED float positionSeconds) {}
static float x360GetSoundLength(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t soundOrInstance) { return 1.0f; }
static void x360SetMasterGain(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED float gain) {}
static void x360SetMasterGainForListener(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED float gain, MAYBE_UNUSED int32_t listenerId) {}
static void x360SetChannelCount(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t count) {}
static void x360SetGroupGain(AudioSystem* audio, int32_t groupIndex, float gain, uint32_t timeMs) { AudioSystem_setGroupGain(audio, groupIndex, gain, timeMs); }
static void x360GroupLoad(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t groupIndex) {}
static bool x360GroupIsLoaded(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t groupIndex) { return true; }
static int32_t x360CreateStream(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED const char* filename) { return -1; }
static bool x360DestroyStream(MAYBE_UNUSED AudioSystem* audio, MAYBE_UNUSED int32_t streamIndex) { return false; }

static AudioSystemVtable x360Vtable;

X360AudioSystem* X360AudioSystem_create(void) {
    X360AudioSystem* audio = (X360AudioSystem*)safeCalloc(1, sizeof(X360AudioSystem));
    x360Vtable.init = x360Init;
    x360Vtable.destroy = x360Destroy;
    x360Vtable.update = x360Update;
    x360Vtable.playSound = x360PlaySound;
    x360Vtable.setSoundSpatial = x360SetSoundSpatial;
    x360Vtable.setListenerPosition = x360SetListenerPosition;
    x360Vtable.stopSound = x360StopSound;
    x360Vtable.stopAll = x360StopAll;
    x360Vtable.isPlaying = x360IsPlaying;
    x360Vtable.pauseSound = x360PauseSound;
    x360Vtable.resumeSound = x360ResumeSound;
    x360Vtable.pauseAll = x360PauseAll;
    x360Vtable.resumeAll = x360ResumeAll;
    x360Vtable.suspend = x360PauseAll;
    x360Vtable.resume = x360ResumeAll;
    x360Vtable.setSoundGain = x360SetSoundGain;
    x360Vtable.getSoundGain = x360GetSoundGain;
    x360Vtable.setSoundPitch = x360SetSoundPitch;
    x360Vtable.getSoundPitch = x360GetSoundPitch;
    x360Vtable.getTrackPosition = x360GetTrackPosition;
    x360Vtable.setTrackPosition = x360SetTrackPosition;
    x360Vtable.getSoundLength = x360GetSoundLength;
    x360Vtable.setMasterGain = x360SetMasterGain;
    x360Vtable.setMasterGainForListener = x360SetMasterGainForListener;
    x360Vtable.setChannelCount = x360SetChannelCount;
    x360Vtable.setGroupGain = x360SetGroupGain;
    x360Vtable.groupLoad = x360GroupLoad;
    x360Vtable.groupIsLoaded = x360GroupIsLoaded;
    x360Vtable.createStream = x360CreateStream;
    x360Vtable.destroyStream = x360DestroyStream;
    x360Vtable.playEncoded = x360PlayEncoded;
    audio->base.vtable = &x360Vtable;
    return audio;
}

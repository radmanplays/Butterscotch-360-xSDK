// Native Xbox 360 audio backend. See x360_audio_system.h.
//
// The mixer is deliberately small and allocation-free on the audio thread:
//   * playSound decodes the whole asset to 16-bit PCM on the caller's (main) thread and caches it,
//     so the feeder thread only ever reads finished PCM.
//   * A fixed voice pool is mixed into each 256-sample frame the kernel hands the feeder.
//   * A critical section guards the voice pool and the decode cache; it is held for the length of
//     one mix, which is short because no decoding or allocation happens there.

#include "x360_audio_system.h"
#include "fmod/fmod.h"
#include "data_win.h"
#include "gettime.h"
#include "log.h"
#include "stb_ds.h"

#include "xsdk/audio.h"
#include "xsdk/kernel.h"
#include "xsdk/thread.h"

// Ogg Vorbis decoding. The Xenos is big-endian; stb_vorbis only consults this for an optional fast
// path it does not take here, but defining it keeps the decoder's own arithmetic in the right
// domain. stb_vorbis.c is compiled once, into this translation unit.
#define STB_VORBIS_BIG_ENDIAN 1
#include "stb_vorbis.c"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    // Voices are cheap (a few dozen bytes each) but decoding is not, so keep the pool modest.
    X360_AUDIO_MAX_VOICES = 32,
    // One cache slot per possible voice plus headroom, so a busy slot is never evicted to make room.
    X360_AUDIO_CACHE_SLOTS = 48,
    // Instance ids start here; below it a value names a SOND index, as the other backends do.
    X360_AUDIO_INSTANCE_ID_BASE = 100000,
    X360_AUDIO_FEEDER_STACK = 64 * 1024,
    X360_AUDIO_FEED_WAIT_MS = 100,
    // Decoded PCM the cache may hold before it evicts the least recently used idle entry.
    X360_AUDIO_CACHE_BYTES = 48 * 1024 * 1024,
};

typedef struct {
    bool used;
    bool isEncoded;
    int32_t groupIndex;
    int32_t audioFile;
    // playEncoded keys on buffer identity; external files key on pathKey; embedded on group/file.
    const uint8_t *encodedKey;
    size_t encodedBytes;
    char *pathKey;
    int16_t *pcm; // interleaved, `channels` channels
    uint32_t frames;
    uint32_t channels;
    uint32_t sampleRate;
    size_t bytes;
    int32_t refs;     // voices playing this entry
    uint64_t lastUse; // nowNanos() at the last acquire
} X360Decoded;

typedef struct {
    bool active;
    int32_t instanceId;
    int32_t soundIndex; // -1 for encoded voices
    int32_t groupIndex; // -1 for encoded voices
    int32_t decoded;    // index into decoded[]
    double position;    // source frames
    double rateRatio;   // source sample rate / output sample rate
    float pitch;
    bool loop;
    bool paused;
    float gain; // user gain, defaults to the sound's volume
    float startGain;
    float targetGain;
    float fadeRemaining;
    float fadeTotal;
    float pan; // -1 full left .. +1 full right
    int32_t priority;
} X360Voice;

struct X360AudioSystem {
    AudioSystem base; // must stay first

    X360Voice voices[X360_AUDIO_MAX_VOICES];
    X360Decoded decoded[X360_AUDIO_CACHE_SLOTS];
    size_t cacheBytes;

    FileSystem *fileSystem;
    float masterGain;
    float listenerX, listenerY, listenerZ;

    int32_t nextInstanceCounter;
    uint32_t mixRate;

    RTL_CRITICAL_SECTION lock;
    HANDLE feeder;
    bool opened;
    volatile bool stop;
};

// ===[ Little-endian readers (WAV is little-endian regardless of host) ]===

static uint16_t readU16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t readU32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// ===[ Decoders ]===

// Parses a RIFF/WAVE header and returns the PCM properties without touching the samples. Shared by
// the full decode and by the cheap length probe.
static bool x360WavHeader(const uint8_t *data, size_t bytes, uint16_t *outFormat, uint16_t *outChannels,
    uint32_t *outRate, uint16_t *outBits, size_t *outDataOffset, size_t *outDataSize) {
    if (bytes < 12 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) return false;

    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    size_t dataOffset = 0, dataSize = 0;
    bool haveFmt = false, haveData = false;

    size_t p = 12;
    while (p + 8 <= bytes) {
        const uint8_t *id = data + p;
        const uint32_t size = readU32le(data + p + 4);
        const size_t body = p + 8;
        if (memcmp(id, "fmt ", 4) == 0 && body + 16 <= bytes) {
            format = readU16le(data + body);
            channels = readU16le(data + body + 2);
            rate = readU32le(data + body + 4);
            bits = readU16le(data + body + 14);
            // WAVE_FORMAT_EXTENSIBLE: the real format is the first two bytes of the sub-format GUID.
            if (format == 0xFFFE && size >= 40 && body + 26 <= bytes)
                format = readU16le(data + body + 24);
            haveFmt = true;
        } else if (memcmp(id, "data", 4) == 0) {
            dataOffset = body;
            dataSize = size;
            haveData = true;
        }
        p = body + size + (size & 1); // chunks are word-aligned
        if (haveFmt && haveData) break;
    }

    if (!haveFmt || !haveData || channels == 0 || channels > 2 || rate == 0) return false;
    if (dataOffset > bytes) return false;
    if (dataOffset + dataSize > bytes) dataSize = bytes - dataOffset;
    if (dataSize == 0) return false;

    *outFormat = format;
    *outChannels = channels;
    *outRate = rate;
    *outBits = bits;
    *outDataOffset = dataOffset;
    *outDataSize = dataSize;
    return true;
}

static bool x360DecodeWav(const uint8_t *data, size_t bytes, int16_t **outPcm, uint32_t *outFrames,
    uint32_t *outChannels, uint32_t *outRate) {
    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    size_t dataOffset = 0, dataSize = 0;
    if (!x360WavHeader(data, bytes, &format, &channels, &rate, &bits, &dataOffset, &dataSize)) return false;

    const uint32_t bytesPerSample = (uint32_t)(bits / 8);
    if (bytesPerSample == 0) return false;
    const uint32_t frameBytes = bytesPerSample * channels;
    const uint32_t frames = (uint32_t)(dataSize / frameBytes);
    if (frames == 0) return false;

    int16_t *pcm = (int16_t *)safeMalloc((size_t)frames * channels * sizeof(int16_t));
    const uint8_t *s = data + dataOffset;
    for (uint32_t i = 0; i < frames * channels; i++) {
        int32_t value;
        if (format == 1 && bits == 16) {
            value = (int16_t)readU16le(s);
        } else if (format == 1 && bits == 8) {
            value = ((int32_t)s[0] - 128) << 8;
        } else if (format == 1 && bits == 24) {
            int32_t v = (int32_t)(s[0] | (s[1] << 8) | (s[2] << 16));
            if (v & 0x800000) v -= 0x1000000;
            value = v >> 8;
        } else if (format == 1 && bits == 32) {
            value = (int16_t)(readU32le(s) >> 16);
        } else if (format == 3 && bits == 32) {
            const uint32_t raw = readU32le(s);
            float f;
            memcpy(&f, &raw, sizeof(f));
            if (f > 1.0f) f = 1.0f;
            else if (f < -1.0f) f = -1.0f;
            value = (int32_t)(f * 32767.0f);
        } else {
            free(pcm);
            return false;
        }
        pcm[i] = (int16_t)value;
        s += bytesPerSample;
    }

    *outPcm = pcm;
    *outFrames = frames;
    *outChannels = channels;
    *outRate = rate;
    return true;
}

static bool x360DecodeOgg(const uint8_t *data, size_t bytes, int16_t **outPcm, uint32_t *outFrames,
    uint32_t *outChannels, uint32_t *outRate) {
    int error = 0;
    stb_vorbis *v = stb_vorbis_open_memory(data, (int)bytes, &error, NULL);
    if (v == NULL) return false;

    const stb_vorbis_info info = stb_vorbis_get_info(v);
    const uint32_t channels = (uint32_t)info.channels;
    const uint32_t rate = (uint32_t)info.sample_rate;
    if (channels == 0 || channels > 2 || rate == 0) {
        stb_vorbis_close(v);
        return false;
    }

    uint32_t capacity = stb_vorbis_stream_length_in_samples(v);
    if (capacity < 1024) capacity = 1024;
    int16_t *pcm = (int16_t *)safeMalloc((size_t)capacity * channels * sizeof(int16_t));

    uint32_t frames = 0;
    for (;;) {
        if (frames == capacity) {
            capacity *= 2;
            pcm = (int16_t *)safeRealloc(pcm, (size_t)capacity * channels * sizeof(int16_t));
        }
        const int got = stb_vorbis_get_samples_short_interleaved(
            v, (int)channels, pcm + (size_t)frames * channels,
            (int)((capacity - frames) * channels));
        if (got <= 0) break;
        frames += (uint32_t)got;
    }
    stb_vorbis_close(v);

    if (frames == 0) {
        free(pcm);
        return false;
    }
    *outPcm = pcm;
    *outFrames = frames;
    *outChannels = channels;
    *outRate = rate;
    return true;
}

// Decodes a whole asset. Returns false (and logs nothing) when the container is not one we know.
static bool x360Decode(const uint8_t *data, size_t bytes, int16_t **outPcm, uint32_t *outFrames,
    uint32_t *outChannels, uint32_t *outRate) {
    if (data == NULL || bytes < 4) return false;
    if (memcmp(data, "OggS", 4) == 0) return x360DecodeOgg(data, bytes, outPcm, outFrames, outChannels, outRate);
    if (memcmp(data, "RIFF", 4) == 0) return x360DecodeWav(data, bytes, outPcm, outFrames, outChannels, outRate);
    return false;
}

// The length of an asset in seconds without decoding the samples: only the header is parsed.
static float x360ProbeLength(const uint8_t *data, size_t bytes) {
    if (data == NULL || bytes < 4) return 0.0f;
    if (memcmp(data, "OggS", 4) == 0) {
        int error = 0;
        stb_vorbis *v = stb_vorbis_open_memory(data, (int)bytes, &error, NULL);
        if (v == NULL) return 0.0f;
        const uint32_t frames = stb_vorbis_stream_length_in_samples(v);
        const uint32_t rate = (uint32_t)stb_vorbis_get_info(v).sample_rate;
        stb_vorbis_close(v);
        return rate > 0 ? (float)frames / (float)rate : 0.0f;
    }
    if (memcmp(data, "RIFF", 4) == 0) {
        uint16_t format = 0, channels = 0, bits = 0;
        uint32_t rate = 0;
        size_t dataOffset = 0, dataSize = 0;
        if (!x360WavHeader(data, bytes, &format, &channels, &rate, &bits, &dataOffset, &dataSize)) return 0.0f;
        const uint32_t frameBytes = (uint32_t)(bits / 8) * channels;
        if (frameBytes == 0 || rate == 0) return 0.0f;
        return (float)(dataSize / frameBytes) / (float)rate;
    }
    return 0.0f;
}

// ===[ Decode cache ]===

static void x360FreeDecodedLocked(X360AudioSystem *a, int32_t slot) {
    X360Decoded *d = &a->decoded[slot];
    a->cacheBytes -= d->bytes;
    free(d->pcm);
    free(d->pathKey);
    memset(d, 0, sizeof(*d));
}

static int32_t x360FindDecodedLocked(X360AudioSystem *a, bool isEncoded, int32_t group, int32_t file,
    const uint8_t *key, size_t keyBytes, const char *pathKey) {
    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) {
        X360Decoded *d = &a->decoded[i];
        if (!d->used || d->isEncoded != isEncoded) continue;
        if (isEncoded) {
            if (d->encodedKey == key && d->encodedBytes == keyBytes) return (int32_t)i;
        } else if (pathKey != NULL) {
            if (d->pathKey != NULL && strcmp(d->pathKey, pathKey) == 0) return (int32_t)i;
        } else if (d->groupIndex == group && d->audioFile == file) {
            return (int32_t)i;
        }
    }
    return -1;
}

// Chooses a slot for `needed` more bytes, evicting idle entries (oldest first) as required. Returns
// -1 only when every slot is referenced by a playing voice.
static int32_t x360EvictLocked(X360AudioSystem *a, size_t needed) {
    while (a->cacheBytes + needed > X360_AUDIO_CACHE_BYTES) {
        int32_t victim = -1;
        uint64_t oldest = UINT64_MAX;
        for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) {
            const X360Decoded *d = &a->decoded[i];
            if (!d->used || d->refs > 0) continue;
            if (d->lastUse < oldest) {
                oldest = d->lastUse;
                victim = (int32_t)i;
            }
        }
        if (victim < 0) break;
        x360FreeDecodedLocked(a, victim);
    }

    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++)
        if (!a->decoded[i].used) return (int32_t)i;

    int32_t victim = -1;
    uint64_t oldest = UINT64_MAX;
    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) {
        const X360Decoded *d = &a->decoded[i];
        if (d->refs > 0) continue;
        if (d->lastUse < oldest) {
            oldest = d->lastUse;
            victim = (int32_t)i;
        }
    }
    if (victim >= 0) x360FreeDecodedLocked(a, victim);
    return victim;
}

// Takes ownership of `pcm`. Returns the slot index with refs set to 1, or -1 on failure.
static int32_t x360InsertDecodedLocked(X360AudioSystem *a, bool isEncoded, int32_t group, int32_t file,
    const uint8_t *key, size_t keyBytes, const char *pathKey, int16_t *pcm, uint32_t frames,
    uint32_t channels, uint32_t rate) {
    const size_t bytes = (size_t)frames * channels * sizeof(int16_t);
    const int32_t slot = x360EvictLocked(a, bytes);
    if (slot < 0) return -1;

    X360Decoded *d = &a->decoded[slot];
    memset(d, 0, sizeof(*d));
    d->used = true;
    d->isEncoded = isEncoded;
    d->groupIndex = group;
    d->audioFile = file;
    d->encodedKey = key;
    d->encodedBytes = keyBytes;
    if (pathKey != NULL) {
        const size_t len = strlen(pathKey) + 1;
        d->pathKey = (char *)safeMalloc(len);
        memcpy(d->pathKey, pathKey, len);
    }
    d->pcm = pcm;
    d->frames = frames;
    d->channels = channels;
    d->sampleRate = rate;
    d->bytes = bytes;
    d->refs = 1;
    d->lastUse = nowNanos();
    a->cacheBytes += bytes;
    return slot;
}

// ===[ Voice pool ]===

static void x360ReleaseVoiceDecoded(X360AudioSystem *a, X360Voice *v) {
    if (v->decoded >= 0 && (uint32_t)v->decoded < X360_AUDIO_CACHE_SLOTS) {
        X360Decoded *d = &a->decoded[v->decoded];
        if (d->refs > 0) d->refs--;
    }
    v->decoded = -1;
}

// Returns a free voice, stealing the lowest-priority one if the pool is full.
static X360Voice *x360AllocVoiceLocked(X360AudioSystem *a) {
    X360Voice *best = NULL;
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        if (!a->voices[i].active) return &a->voices[i];
        if (best == NULL || a->voices[i].priority < best->priority) best = &a->voices[i];
    }
    if (best != NULL) x360ReleaseVoiceDecoded(a, best);
    return best;
}

// Visits every voice selected by a GML "sound or instance" argument.
typedef void (*X360VoiceAction)(X360AudioSystem *a, X360Voice *v, void *user);

typedef struct {
    float gain;
    uint32_t timeMs;
} X360GainParams;

static void x360ForEachVoice(X360AudioSystem *a, int32_t soundOrInstance, X360VoiceAction action, void *user) {
    if (soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE) {
        for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
            X360Voice *v = &a->voices[i];
            if (v->active && v->instanceId == soundOrInstance) {
                action(a, v, user);
                return;
            }
        }
        return;
    }
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (v->active && v->soundIndex == soundOrInstance) action(a, v, user);
    }
}

// ===[ Mixing ]===

static void x360MixFrame(X360AudioSystem *a, float *out) {
    const uint32_t samples = XSDK_AUDIO_FRAME_SAMPLES;
    for (uint32_t i = 0; i < XSDK_AUDIO_FRAME_FLOATS; i++) out[i] = 0.0f;

    RtlEnterCriticalSection(&a->lock);
    for (uint32_t v = 0; v < X360_AUDIO_MAX_VOICES; v++) {
        X360Voice *voice = &a->voices[v];
        if (!voice->active || voice->paused) continue;

        const X360Decoded *dec = &a->decoded[voice->decoded];
        if (!dec->used || dec->pcm == NULL || dec->frames == 0) continue;

        const float groupGain = AudioSystem_getGroupGain(&a->base, voice->groupIndex);
        const float gain = voice->gain * groupGain * a->masterGain;
        const float pan = voice->pan;
        const float leftGain = gain * (pan <= 0.0f ? 1.0f : 1.0f - pan);
        const float rightGain = gain * (pan >= 0.0f ? 1.0f : 1.0f + pan);
        const double step = voice->rateRatio * (double)voice->pitch;
        const uint32_t channels = dec->channels;

        for (uint32_t s = 0; s < samples; s++) {
            if (voice->position >= (double)dec->frames) {
                if (voice->loop) {
                    voice->position -= (double)dec->frames;
                } else {
                    // Ended: drop the decode reference so the cache can evict the entry.
                    x360ReleaseVoiceDecoded(a, voice);
                    voice->active = false;
                    break;
                }
            }
            const uint32_t i0 = (uint32_t)voice->position;
            const uint32_t i1 = (i0 + 1 < dec->frames) ? i0 + 1 : (voice->loop ? 0 : i0);
            const float frac = (float)(voice->position - (double)i0);

            float l, r;
            if (channels >= 2) {
                const float a0 = dec->pcm[(size_t)i0 * 2 + 0];
                const float a1 = dec->pcm[(size_t)i1 * 2 + 0];
                const float b0 = dec->pcm[(size_t)i0 * 2 + 1];
                const float b1 = dec->pcm[(size_t)i1 * 2 + 1];
                l = (a0 + (a1 - a0) * frac) * (1.0f / 32768.0f);
                r = (b0 + (b1 - b0) * frac) * (1.0f / 32768.0f);
            } else {
                const float a0 = dec->pcm[i0];
                const float a1 = dec->pcm[i1];
                l = r = (a0 + (a1 - a0) * frac) * (1.0f / 32768.0f);
            }

            out[XSDK_AUDIO_FRONT_LEFT * samples + s] += l * leftGain;
            out[XSDK_AUDIO_FRONT_RIGHT * samples + s] += r * rightGain;
            voice->position += step;
        }
    }
    RtlLeaveCriticalSection(&a->lock);

    // Clamp the front channels the voices feed; the rest are silent.
    for (uint32_t c = XSDK_AUDIO_FRONT_LEFT; c <= XSDK_AUDIO_FRONT_RIGHT; c++) {
        for (uint32_t s = 0; s < samples; s++) {
            float *value = &out[c * samples + s];
            if (*value > 1.0f) *value = 1.0f;
            else if (*value < -1.0f) *value = -1.0f;
        }
    }
}

static uint32_t x360FeederEntry(void *context) {
    X360AudioSystem *a = (X360AudioSystem *)context;
    for (;;) {
        float *frame = NULL;
        const NTSTATUS status = xsdk_audio_next_frame(X360_AUDIO_FEED_WAIT_MS, &frame);
        if (status == STATUS_IO_TIMEOUT) continue;
        if (!NT_SUCCESS(status)) break; // closed
        if (a->stop) break;
        x360MixFrame(a, frame);
        xsdk_audio_queue_frame();
    }
    return 0;
}

// ===[ Vtable ]===

static void x360Init(AudioSystem *audio, DataWin *dataWin, FileSystem *fileSystem) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    audio->dw = dataWin;
    arrput(audio->audioGroups, dataWin);
    a->fileSystem = fileSystem;
    a->masterGain = 1.0f;
    a->mixRate = XSDK_AUDIO_RATE_HZ;
    a->nextInstanceCounter = 0;
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) a->voices[i].decoded = -1;
    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) a->decoded[i].audioFile = -1;
    RtlInitializeCriticalSection(&a->lock);

    const NTSTATUS status = xsdk_audio_open(0);
    if (!NT_SUCCESS(status)) {
        logError("X360 audio: xsdk_audio_open failed: 0x%08X; audio is disabled\n", (unsigned)status);
        return;
    }
    HANDLE feeder = 0;
    const NTSTATUS created = xsdk_thread_create(&feeder, X360_AUDIO_FEEDER_STACK, x360FeederEntry, a);
    if (!NT_SUCCESS(created)) {
        logError("X360 audio: feeder thread failed: 0x%08X; audio is disabled\n", (unsigned)created);
        xsdk_audio_close();
        return;
    }
    a->feeder = feeder;
    a->opened = true;
    logInfo("X360 audio: mixer started (48000 Hz, 6 channels, %d voices)\n", X360_AUDIO_MAX_VOICES);
}

static void x360Destroy(AudioSystem *audio) {
    X360AudioSystem *a = (X360AudioSystem *)audio;

    if (a->opened) {
        a->stop = true;
        const NTSTATUS closed = xsdk_audio_close(); // wakes the feeder out of xsdk_audio_next_frame
        if (!NT_SUCCESS(closed)) logWarn("X360 audio: xsdk_audio_close failed: 0x%08X\n", (unsigned)closed);
        if (a->feeder != 0) {
            const int64_t timeout = -50000000; // 5 s, relative
            const NTSTATUS joined = NtWaitForSingleObjectEx(a->feeder, USER_MODE, 0, &timeout);
            if (joined != STATUS_SUCCESS)
                logWarn("X360 audio: the feeder thread did not end: 0x%08X\n", (unsigned)joined);
            NtClose(a->feeder);
            a->feeder = 0;
        }
        a->opened = false;
    }

    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) {
        free(a->decoded[i].pcm);
        free(a->decoded[i].pathKey);
    }

    Fmod_audioDestroy(audio);
    free(audio->groupGains);
    arrfree(audio->audioGroups);
    free(a);
}

static void x360Update(AudioSystem *audio, float deltaTime) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (deltaTime <= 0) return;

    RtlEnterCriticalSection(&a->lock);
    AudioSystem_updateGroupGains(audio, deltaTime);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active || v->fadeRemaining <= 0) continue;
        v->fadeRemaining -= deltaTime;
        if (v->fadeRemaining <= 0) {
            v->fadeRemaining = 0;
            v->gain = v->targetGain;
        } else {
            v->gain = v->startGain + (v->targetGain - v->startGain) * (1.0f - v->fadeRemaining / v->fadeTotal);
        }
    }
    RtlLeaveCriticalSection(&a->lock);
}

// Resolves the encoded bytes for a SOND index. For embedded sounds this may read the AUDO entry
// from the data file; the caller must not hold the lock across it.
static const uint8_t *x360SoundBytes(X360AudioSystem *a, int32_t soundIndex, Sound *sound, size_t *outBytes,
    int32_t *outGroupIndex, bool *outInAudo, char **outPath) {
    *outBytes = 0;
    *outPath = NULL;

    const bool isRegular = (sound->flags & AUDIO_ENTRY_FLAG_REGULAR) == AUDIO_ENTRY_FLAG_REGULAR;
    const bool isEmbedded = (sound->flags & AUDIO_ENTRY_FLAG_IS_EMBEDDED) != 0;
    const bool isCompressed = (sound->flags & AUDIO_ENTRY_FLAG_IS_COMPRESSED) != 0;
    const bool inAudo = !isRegular || isEmbedded || isCompressed;
    *outInAudo = inAudo;

    const int32_t groupIndex = sound->audioGroup >= 0 ? sound->audioGroup : 0;
    *outGroupIndex = groupIndex;

    if (inAudo) {
        if (groupIndex >= (int32_t)arrlen(a->base.audioGroups)) {
            logWarn("X360 audio: sound %d ('%s') needs audio group %d, which is not loaded\n", soundIndex,
                sound->name != NULL ? sound->name : "?", groupIndex);
            return NULL;
        }
        DataWin *group = a->base.audioGroups[groupIndex];
        if (group == NULL || sound->audioFile < 0 || (uint32_t)sound->audioFile >= group->audo.count) {
            logWarn("X360 audio: sound %d ('%s') has no embedded audio (file %d)\n", soundIndex,
                sound->name != NULL ? sound->name : "?", sound->audioFile);
            return NULL;
        }
        DataWin_loadAudoIfNeeded(group, (uint32_t)sound->audioFile);
        AudioEntry *entry = &group->audo.entries[sound->audioFile];
        if (entry->data == NULL || entry->dataSize == 0) return NULL;
        *outBytes = entry->dataSize;
        return entry->data;
    }

    // External file: resolve a path and read it. The caller frees *outPath.
    if (a->fileSystem == NULL || sound->file == NULL || sound->file[0] == '\0') return NULL;
    char filename[512];
    if (strchr(sound->file, '.') != NULL)
        snprintf(filename, sizeof(filename), "%s", sound->file);
    else
        snprintf(filename, sizeof(filename), "%s.ogg", sound->file);

    char *path = a->fileSystem->vtable->resolvePath(a->fileSystem, filename);
    if (path == NULL) {
        logWarn("X360 audio: could not resolve path for sound %d ('%s')\n", soundIndex,
            sound->name != NULL ? sound->name : "?");
        return NULL;
    }
    *outPath = path;
    return NULL; // the caller reads the file by path
}

static int32_t x360PlaySound(AudioSystem *audio, int32_t soundIndex, int32_t priority, bool loop) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (!a->opened) return -1;

    DataWin *dw = audio->dw;
    if (dw == NULL || soundIndex < 0 || (uint32_t)soundIndex >= dw->sond.count) return -1;
    Sound *sound = &dw->sond.sounds[soundIndex];

    bool inAudo = false;
    int32_t groupIndex = 0;
    size_t byteCount = 0;
    char *externalPath = NULL;
    const uint8_t *bytes = x360SoundBytes(a, soundIndex, sound, &byteCount, &groupIndex, &inAudo, &externalPath);

    uint8_t *externalData = NULL;
    if (!inAudo) {
        if (externalPath == NULL) return -1;
        int32_t size = 0;
        if (!a->fileSystem->vtable->readFileBinary(a->fileSystem, externalPath, &externalData, &size) ||
            externalData == NULL || size <= 0) {
            logWarn("X360 audio: could not read '%s'\n", externalPath);
            free(externalPath);
            free(externalData);
            return -1;
        }
        bytes = externalData;
        byteCount = (size_t)size;
    }
    if (bytes == NULL || byteCount == 0) {
        free(externalPath);
        free(externalData);
        return -1;
    }

    // Cache hit?
    int32_t slot;
    RtlEnterCriticalSection(&a->lock);
    slot = x360FindDecodedLocked(a, false, groupIndex, inAudo ? sound->audioFile : -1, NULL, 0, externalPath);
    if (slot >= 0) {
        a->decoded[slot].refs++;
        a->decoded[slot].lastUse = nowNanos();
    }
    RtlLeaveCriticalSection(&a->lock);

    if (slot < 0) {
        // Decode off the lock: this is the one slow step and it runs on the main thread, so the
        // feeder keeps mixing what is already playing.
        int16_t *pcm = NULL;
        uint32_t frames = 0, channels = 0, rate = 0;
        const bool ok = x360Decode(bytes, byteCount, &pcm, &frames, &channels, &rate);
        free(externalData);
        if (!ok) {
            logWarn("X360 audio: failed to decode sound %d ('%s')\n", soundIndex,
                sound->name != NULL ? sound->name : "?");
            free(externalPath);
            return -1;
        }
        RtlEnterCriticalSection(&a->lock);
        slot = x360InsertDecodedLocked(a, false, groupIndex, inAudo ? sound->audioFile : -1, NULL, 0,
            externalPath, pcm, frames, channels, rate);
        RtlLeaveCriticalSection(&a->lock);
        if (slot < 0) {
            free(pcm);
            free(externalPath);
            logWarn("X360 audio: decode cache full, dropping sound %d\n", soundIndex);
            return -1;
        }
    }
    free(externalPath);

    float pitch = sound->pitch > 0.01f ? sound->pitch : 1.0f;
    float volume = sound->volume;

    RtlEnterCriticalSection(&a->lock);
    X360Voice *voice = x360AllocVoiceLocked(a);
    int32_t instanceId = -1;
    if (voice != NULL) {
        const uint32_t rate = a->decoded[slot].sampleRate;
        voice->active = true;
        voice->soundIndex = soundIndex;
        voice->groupIndex = groupIndex;
        voice->decoded = slot;
        voice->position = 0.0;
        voice->rateRatio = (double)rate / (double)a->mixRate;
        voice->pitch = pitch;
        voice->loop = loop;
        voice->paused = false;
        voice->gain = volume;
        voice->startGain = volume;
        voice->targetGain = volume;
        voice->fadeRemaining = 0.0f;
        voice->fadeTotal = 0.0f;
        voice->pan = sound->pan;
        voice->priority = priority;
        voice->instanceId = X360_AUDIO_INSTANCE_ID_BASE + a->nextInstanceCounter++;
        instanceId = voice->instanceId;
    } else {
        X360Decoded *d = &a->decoded[slot];
        if (d->refs > 0) d->refs--;
    }
    RtlLeaveCriticalSection(&a->lock);

    if (instanceId < 0) logWarn("X360 audio: no free voice for sound %d\n", soundIndex);
    return instanceId;
}

static int32_t x360PlayEncoded(AudioSystem *audio, const uint8_t *data, size_t bytes, bool loop) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (!a->opened || data == NULL || bytes == 0) return -1;

    int32_t slot;
    RtlEnterCriticalSection(&a->lock);
    slot = x360FindDecodedLocked(a, true, 0, -1, data, bytes, NULL);
    if (slot >= 0) {
        a->decoded[slot].refs++;
        a->decoded[slot].lastUse = nowNanos();
    }
    RtlLeaveCriticalSection(&a->lock);

    if (slot < 0) {
        int16_t *pcm = NULL;
        uint32_t frames = 0, channels = 0, rate = 0;
        if (!x360Decode(data, bytes, &pcm, &frames, &channels, &rate)) {
            logWarn("X360 audio: failed to decode encoded buffer\n");
            return -1;
        }
        RtlEnterCriticalSection(&a->lock);
        slot = x360InsertDecodedLocked(a, true, 0, -1, data, bytes, NULL, pcm, frames, channels, rate);
        RtlLeaveCriticalSection(&a->lock);
        if (slot < 0) {
            free(pcm);
            return -1;
        }
    }

    RtlEnterCriticalSection(&a->lock);
    X360Voice *voice = x360AllocVoiceLocked(a);
    int32_t instanceId = -1;
    if (voice != NULL) {
        const uint32_t rate = a->decoded[slot].sampleRate;
        voice->active = true;
        voice->soundIndex = -1;
        voice->groupIndex = -1;
        voice->decoded = slot;
        voice->position = 0.0;
        voice->rateRatio = (double)rate / (double)a->mixRate;
        voice->pitch = 1.0f;
        voice->loop = loop;
        voice->paused = false;
        voice->gain = 1.0f;
        voice->startGain = 1.0f;
        voice->targetGain = 1.0f;
        voice->fadeRemaining = 0.0f;
        voice->fadeTotal = 0.0f;
        voice->pan = 0.0f;
        voice->priority = 0;
        voice->instanceId = X360_AUDIO_INSTANCE_ID_BASE + a->nextInstanceCounter++;
        instanceId = voice->instanceId;
    } else {
        X360Decoded *d = &a->decoded[slot];
        if (d->refs > 0) d->refs--;
    }
    RtlLeaveCriticalSection(&a->lock);
    return instanceId;
}

static void x360StopVoice(X360AudioSystem *a, X360Voice *v, MAYBE_UNUSED void *user) {
    x360ReleaseVoiceDecoded(a, v);
    v->active = false;
}

static void x360StopSound(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    RtlEnterCriticalSection(&a->lock);
    x360ForEachVoice(a, soundOrInstance, x360StopVoice, NULL);
    RtlLeaveCriticalSection(&a->lock);
}

static void x360StopAll(AudioSystem *audio) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        x360ReleaseVoiceDecoded(a, v);
        v->active = false;
    }
    RtlLeaveCriticalSection(&a->lock);
}

static bool x360IsPlaying(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    bool playing = false;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active || v->paused) continue;
        if (soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE) {
            if (v->instanceId == soundOrInstance) { playing = true; break; }
        } else if (v->soundIndex == soundOrInstance) {
            playing = true;
            break;
        }
    }
    RtlLeaveCriticalSection(&a->lock);
    return playing;
}

static void x360PauseVoice(X360AudioSystem *a, X360Voice *v, void *user) {
    (void)a;
    v->paused = *(bool *)user;
}

static void x360PauseSound(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    bool pause = true;
    RtlEnterCriticalSection(&a->lock);
    x360ForEachVoice(a, soundOrInstance, x360PauseVoice, &pause);
    RtlLeaveCriticalSection(&a->lock);
}

static void x360ResumeSound(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    bool resume = false;
    RtlEnterCriticalSection(&a->lock);
    x360ForEachVoice(a, soundOrInstance, x360PauseVoice, &resume);
    RtlLeaveCriticalSection(&a->lock);
}

static void x360PauseAll(AudioSystem *audio) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) a->voices[i].paused = true;
    RtlLeaveCriticalSection(&a->lock);
}

static void x360ResumeAll(AudioSystem *audio) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) a->voices[i].paused = false;
    RtlLeaveCriticalSection(&a->lock);
}

static void x360SetSoundSpatial(AudioSystem *audio, int32_t instanceId, float x, MAYBE_UNUSED float y,
    MAYBE_UNUSED float z, MAYBE_UNUSED float vx, MAYBE_UNUSED float vy, MAYBE_UNUSED float vz,
    MAYBE_UNUSED float ref, float max, MAYBE_UNUSED float factor) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active || v->instanceId != instanceId) continue;
        // Reduce 3D to a simple pan: full right at +max from the listener, full left at -max.
        float relative = x - a->listenerX;
        if (max <= 0.0f) max = 1.0f;
        float pan = relative / max;
        if (pan > 1.0f) pan = 1.0f;
        else if (pan < -1.0f) pan = -1.0f;
        v->pan = pan;
        break;
    }
    RtlLeaveCriticalSection(&a->lock);
}

static void x360SetListenerPosition(AudioSystem *audio, float x, float y, float z) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    a->listenerX = x;
    a->listenerY = y;
    a->listenerZ = z;
}

static void x360SetGainVoice(X360AudioSystem *a, X360Voice *v, void *user) {
    (void)a;
    X360GainParams *params = user;
    v->startGain = v->gain;
    v->targetGain = params->gain;
    v->fadeTotal = (float)params->timeMs / 1000.0f;
    v->fadeRemaining = v->fadeTotal;
    if (params->timeMs == 0) {
        v->fadeRemaining = 0;
        v->gain = params->gain;
    }
}

static void x360SetSoundGain(AudioSystem *audio, int32_t soundOrInstance, float gain, uint32_t timeMs) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    X360GainParams params = { gain, timeMs };
    RtlEnterCriticalSection(&a->lock);
    x360ForEachVoice(a, soundOrInstance, x360SetGainVoice, &params);
    RtlLeaveCriticalSection(&a->lock);
}

static float x360GetSoundGain(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    float gain = 1.0f;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        if ((soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE && v->instanceId == soundOrInstance) ||
            (soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE && v->soundIndex == soundOrInstance)) {
            gain = v->gain;
            break;
        }
    }
    RtlLeaveCriticalSection(&a->lock);
    return gain;
}

static void x360SetPitchVoice(X360AudioSystem *a, X360Voice *v, void *user) {
    (void)a;
    v->pitch = *(float *)user;
}

static void x360SetSoundPitch(AudioSystem *audio, int32_t soundOrInstance, float pitch) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    float value = pitch > 0.01f ? pitch : 0.01f;
    RtlEnterCriticalSection(&a->lock);
    x360ForEachVoice(a, soundOrInstance, x360SetPitchVoice, &value);
    RtlLeaveCriticalSection(&a->lock);
}

static float x360GetSoundPitch(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    float pitch = 1.0f;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        if ((soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE && v->instanceId == soundOrInstance) ||
            (soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE && v->soundIndex == soundOrInstance)) {
            pitch = v->pitch;
            break;
        }
    }
    RtlLeaveCriticalSection(&a->lock);
    return pitch;
}

static float x360GetTrackPosition(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    float seconds = 0.0f;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        if ((soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE && v->instanceId == soundOrInstance) ||
            (soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE && v->soundIndex == soundOrInstance)) {
            const X360Decoded *d = &a->decoded[v->decoded];
            if (d->sampleRate > 0) seconds = (float)(v->position / (double)d->sampleRate);
            break;
        }
    }
    RtlLeaveCriticalSection(&a->lock);
    return seconds;
}

static void x360SetTrackPosition(AudioSystem *audio, int32_t soundOrInstance, float positionSeconds) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        if ((soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE && v->instanceId == soundOrInstance) ||
            (soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE && v->soundIndex == soundOrInstance)) {
            const X360Decoded *d = &a->decoded[v->decoded];
            double frame = (double)positionSeconds * (double)d->sampleRate;
            if (frame < 0.0) frame = 0.0;
            if (frame >= (double)d->frames) frame = (double)d->frames;
            v->position = frame;
            break;
        }
    }
    RtlLeaveCriticalSection(&a->lock);
}

static float x360GetSoundLength(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;

    // An active voice knows its length exactly.
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        if ((soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE && v->instanceId == soundOrInstance) ||
            (soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE && v->soundIndex == soundOrInstance)) {
            const X360Decoded *d = &a->decoded[v->decoded];
            const float seconds = d->sampleRate > 0 ? (float)d->frames / (float)d->sampleRate : 0.0f;
            RtlLeaveCriticalSection(&a->lock);
            return seconds;
        }
    }
    RtlLeaveCriticalSection(&a->lock);

    if (soundOrInstance < 0 || soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE) return 0.0f;

    DataWin *dw = audio->dw;
    if (dw == NULL || (uint32_t)soundOrInstance >= dw->sond.count) return 0.0f;
    Sound *sound = &dw->sond.sounds[soundOrInstance];

    // Header-only probe; it does not decode the samples.
    bool inAudo = false;
    int32_t groupIndex = 0;
    size_t byteCount = 0;
    char *externalPath = NULL;
    const uint8_t *bytes = x360SoundBytes(a, soundOrInstance, sound, &byteCount, &groupIndex, &inAudo, &externalPath);
    float seconds = 0.0f;
    if (inAudo) {
        if (bytes != NULL) seconds = x360ProbeLength(bytes, byteCount);
    } else if (externalPath != NULL && a->fileSystem != NULL) {
        uint8_t *data = NULL;
        int32_t size = 0;
        if (a->fileSystem->vtable->readFileBinary(a->fileSystem, externalPath, &data, &size) && data != NULL && size > 0)
            seconds = x360ProbeLength(data, (size_t)size);
        free(data);
    }
    free(externalPath);
    return seconds;
}

static void x360SetMasterGain(AudioSystem *audio, float gain) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    a->masterGain = gain;
}

static void x360SetMasterGainForListener(AudioSystem *audio, float gain, MAYBE_UNUSED int32_t listenerId) {
    x360SetMasterGain(audio, gain);
}

static void x360SetChannelCount(MAYBE_UNUSED AudioSystem *audio, MAYBE_UNUSED int32_t count) {
    // The kernel output is fixed at six channels; GML's channel count does not change it.
}

static void x360SetGroupGain(AudioSystem *audio, int32_t groupIndex, float gain, uint32_t timeMs) {
    RtlEnterCriticalSection(&((X360AudioSystem *)audio)->lock);
    AudioSystem_setGroupGain(audio, groupIndex, gain, timeMs);
    RtlLeaveCriticalSection(&((X360AudioSystem *)audio)->lock);
}

// Loads an AGRP group from audiogroup<N>.dat, as the other backends do. Group 0 is data.win and is
// always present. When the file is missing the group is still recorded (with no data) so later
// group indexes stay aligned, matching the miniaudio backend.
static void x360GroupLoad(AudioSystem *audio, int32_t groupIndex) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (groupIndex <= 0) return;
    if (audio->dw == NULL || audio->dw->agrp.count <= (uint32_t)groupIndex) {
        logWarn("X360 audio: audio group %d is not in the AGRP chunk\n", groupIndex);
        return;
    }

    AudioGroup *entry = &audio->dw->agrp.audioGroups[groupIndex];
    char buf[512];
    if (entry->path == NULL)
        snprintf(buf, sizeof(buf), "audiogroup%d.dat", groupIndex);
    else
        snprintf(buf, sizeof(buf), "%s", entry->path);

    if (a->fileSystem == NULL || !a->fileSystem->vtable->fileExists(a->fileSystem, buf)) {
        logWarn("X360 audio: audio group %d ('%s') is not in the file system\n", groupIndex, buf);
        arrput(audio->audioGroups, (DataWin *)safeCalloc(1, sizeof(DataWin)));
        return;
    }

    DataWinParserOptions options = {0};
    options.parseAudo = true;
    options.lazyLoadAudio = audio->dw->lazyLoadAudio;
    if (audio->dw->mappedFile) options.loadType = DATAWINLOADTYPE_MAP_FILE;
    char *path = a->fileSystem->vtable->resolvePath(a->fileSystem, buf);
    DataWin *group = DataWin_parse(path, options);
    free(path);
    arrput(audio->audioGroups, group);
}

static bool x360GroupIsLoaded(AudioSystem *audio, int32_t groupIndex) {
    return groupIndex >= 0 && arrlen(audio->audioGroups) > groupIndex;
}

static int32_t x360CreateStream(MAYBE_UNUSED AudioSystem *audio, MAYBE_UNUSED const char *filename) {
    logWarn("X360 audio: createStream is not implemented\n");
    return -1;
}

static bool x360DestroyStream(MAYBE_UNUSED AudioSystem *audio, MAYBE_UNUSED int32_t streamIndex) { return false; }

static AudioSystemVtable x360Vtable;

X360AudioSystem *X360AudioSystem_create(void) {
    X360AudioSystem *a = (X360AudioSystem *)safeCalloc(1, sizeof(X360AudioSystem));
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
    a->base.vtable = &x360Vtable;
    return a;
}

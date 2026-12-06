// Native Xbox 360 audio backend. See x360_audio_system.h.
//
// The mixer is deliberately small, and allocation-free on the audio thread for ordinary sounds:
//   * playSound decodes the whole asset to 16-bit PCM on the caller's (main) thread and caches it,
//     so the feeder thread only ever reads finished PCM.
//   * A fixed voice pool is mixed into each 256-sample frame the kernel hands the feeder.
//   * A critical section guards the voice pool and the decode cache; it is held for the length of
//     one mix, which is short because no decoding or allocation happens there for a normal sound.
//   * Streams (audio_create_stream) are the exception: a stream is far too long to decode whole, so
//     each stream voice owns a small decoder and a window of decoded frames that the feeder refills
//     as playback advances. That refill decodes a bounded chunk under the lock; it is the only work
//     the feeder does beyond mixing, and it is bounded so the lock hold stays far below a frame.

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
    // audio_create_stream ids start here and run up to the instance base, so a stream id is still
    // read as a "sound" by the voice selectors (which split only on the instance base) while never
    // colliding with a SOND index.
    X360_AUDIO_STREAM_ID_BASE = 90000,
    X360_AUDIO_MAX_STREAMS = 32,
    // Concurrent stream voices. Each owns a decoder and a PCM window, so this bounds the memory a
    // title can make the mixer hold.
    X360_AUDIO_MAX_STREAM_VOICES = 8,
    // Source frames a stream voice keeps decoded ahead of its play position. Refilled as playback
    // advances, so a long track never needs its whole decoded form in memory.
    X360_STREAM_WINDOW_FRAMES = 4096,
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

    // Streaming voice (audio_create_stream). stream is -1 for a decoded voice. A stream is decoded
    // incrementally: the decoder and the window are owned per voice because the same stream can
    // play more than once at independent positions.
    int32_t stream;         // index into streams[], or -1
    stb_vorbis *vorbis;     // OGG decoder (owned), or NULL for a WAV stream
    size_t wavPos;          // WAV byte offset of the next frame
    int16_t *window;        // decoded frames, interleaved, owned
    uint32_t windowStart;   // absolute source frame of window[0]
    uint32_t windowCount;   // frames decoded into the window
} X360Voice;

// One audio_create_stream file. The encoded bytes are held for the life of the stream because the
// Vorbis decoder reads them in place; only the small decoded window lives in the voice.
typedef struct {
    bool active;
    bool isOgg;
    char *path;        // resolved path (owned)
    uint8_t *fileData; // whole encoded file (owned)
    size_t fileBytes;
    // WAV view into fileData
    size_t wavOffset;
    size_t wavDataSize;
    uint32_t wavFrameBytes;
    uint16_t wavFormat;
    uint16_t wavBits;
    uint32_t channels;
    uint32_t sampleRate;
    uint32_t totalFrames;
    float lengthSeconds;
} X360Stream;

struct X360AudioSystem {
    AudioSystem base; // must stay first

    X360Voice voices[X360_AUDIO_MAX_VOICES];
    X360Decoded decoded[X360_AUDIO_CACHE_SLOTS];
    X360Stream streams[X360_AUDIO_MAX_STREAMS];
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

// Converts one sample of a WAV data chunk to 16-bit PCM. Shared by the whole-asset decoder and
// the streaming WAV path.
static int16_t x360WavSample(uint16_t format, uint16_t bits, const uint8_t *s) {
    if (format == 1 && bits == 16) return (int16_t)readU16le(s);
    if (format == 1 && bits == 8) return (int16_t)(((int32_t)s[0] - 128) << 8);
    if (format == 1 && bits == 24) {
        int32_t v = (int32_t)(s[0] | (s[1] << 8) | (s[2] << 16));
        if (v & 0x800000) v -= 0x1000000;
        return (int16_t)(v >> 8);
    }
    if (format == 1 && bits == 32) return (int16_t)(readU32le(s) >> 16);
    if (format == 3 && bits == 32) {
        const uint32_t raw = readU32le(s);
        float f;
        memcpy(&f, &raw, sizeof(f));
        if (f > 1.0f) f = 1.0f;
        else if (f < -1.0f) f = -1.0f;
        return (int16_t)(int32_t)(f * 32767.0f);
    }
    return 0;
}

static bool x360DecodeWav(const uint8_t *data, size_t bytes, int16_t **outPcm, uint32_t *outFrames,
    uint32_t *outChannels, uint32_t *outRate) {
    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    size_t dataOffset = 0, dataSize = 0;
    if (!x360WavHeader(data, bytes, &format, &channels, &rate, &bits, &dataOffset, &dataSize)) return false;
    if (!((format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) ||
          (format == 3 && bits == 32)))
        return false;

    const uint32_t bytesPerSample = (uint32_t)(bits / 8);
    if (bytesPerSample == 0) return false;
    const uint32_t frameBytes = bytesPerSample * channels;
    const uint32_t frames = (uint32_t)(dataSize / frameBytes);
    if (frames == 0) return false;

    int16_t *pcm = (int16_t *)safeMalloc((size_t)frames * channels * sizeof(int16_t));
    const uint8_t *s = data + dataOffset;
    for (uint32_t i = 0; i < frames * channels; i++) {
        pcm[i] = x360WavSample(format, bits, s);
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

static void x360ReleaseVoice(X360AudioSystem *a, X360Voice *v);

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
    if (best != NULL) x360ReleaseVoice(a, best);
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

// ===[ Streaming (audio_create_stream) ]===
//
// A stream is decoded on demand: the voice keeps a window of X360_STREAM_WINDOW_FRAMES source
// frames decoded ahead of its play position, refilled from its own decoder as playback advances.
// Only this small window (plus the encoded file, which is compressed) is held, so a long track
// never needs its whole decoded form in memory. The decoder and window are per voice because the
// same stream may play more than once at independent positions.

static void x360ReleaseVoiceStream(X360AudioSystem *a, X360Voice *v) {
    (void)a;
    if (v->vorbis != NULL) {
        stb_vorbis_close(v->vorbis);
        v->vorbis = NULL;
    }
    free(v->window);
    v->window = NULL;
    v->windowStart = 0;
    v->windowCount = 0;
    v->stream = -1;
    v->active = false;
}

// Releases whatever a voice is playing and marks it free. The single place a voice's decoder or
// cache reference is dropped.
static void x360ReleaseVoice(X360AudioSystem *a, X360Voice *v) {
    if (v->stream >= 0) {
        x360ReleaseVoiceStream(a, v);
        return;
    }
    x360ReleaseVoiceDecoded(a, v);
    v->active = false;
}

// Moves a voice's decoder to `frame`. Vorbis seeking lands on the page before the frame and decodes
// forward, so it is exact but not free; it is only used on a jump (a seek, or a loop wrap).
static bool x360StreamSeekDecoder(X360Stream *st, X360Voice *v, uint32_t frame) {
    if (st->isOgg) {
        if (v->vorbis == NULL) return false;
        return stb_vorbis_seek(v->vorbis, frame) != 0;
    }
    size_t offset = (size_t)frame * st->wavFrameBytes;
    if (offset > st->wavDataSize) offset = st->wavDataSize;
    v->wavPos = offset;
    return true;
}

// Decodes up to `frames` source frames into `out` (interleaved). Returns how many it produced; 0
// means the decoder is at the end.
static uint32_t x360StreamDecode(X360Stream *st, X360Voice *v, int16_t *out, uint32_t frames) {
    if (st->isOgg) {
        if (v->vorbis == NULL) return 0;
        const int got = stb_vorbis_get_samples_short_interleaved(
            v->vorbis, (int)st->channels, out, (int)(frames * st->channels));
        return got > 0 ? (uint32_t)got : 0;
    }

    const uint8_t *base = st->fileData + st->wavOffset;
    const uint32_t bytesPerSample = (uint32_t)(st->wavBits / 8);
    uint32_t produced = 0;
    while (produced < frames && v->wavPos + st->wavFrameBytes <= st->wavDataSize) {
        const uint8_t *src = base + v->wavPos;
        for (uint32_t c = 0; c < st->channels; c++)
            out[(size_t)produced * st->channels + c] = x360WavSample(st->wavFormat, st->wavBits,
                src + (size_t)c * bytesPerSample);
        v->wavPos += st->wavFrameBytes;
        produced++;
    }
    return produced;
}

// Ensures the window covers at least `need` frames starting at the voice's current position,
// repositioning the decoder first if the position left the window. Returns false only when no
// frame at all is available (the end of a non-looping stream).
static bool x360StreamFill(X360AudioSystem *a, X360Voice *v, uint32_t need) {
    X360Stream *st = &a->streams[v->stream];
    if (v->window == NULL || st->channels == 0) return false;
    if (need > X360_STREAM_WINDOW_FRAMES) need = X360_STREAM_WINDOW_FRAMES;

    const uint32_t want = (uint32_t)v->position;
    const uint32_t end = v->windowStart + v->windowCount;
    if (want < v->windowStart || want > end) {
        // A jump (a seek or a loop wrap): move the decoder, then decode from there.
        if (!x360StreamSeekDecoder(st, v, want)) return false;
        v->windowStart = want;
        v->windowCount = 0;
    } else if (want > v->windowStart) {
        // Drop the frames already consumed so the window starts at the play position.
        const uint32_t drop = want - v->windowStart;
        memmove(v->window, v->window + (size_t)drop * st->channels,
            (size_t)(v->windowCount - drop) * st->channels * sizeof(int16_t));
        v->windowStart = want;
        v->windowCount -= drop;
    }

    while (v->windowCount < need) {
        const uint32_t room = X360_STREAM_WINDOW_FRAMES - v->windowCount;
        if (room == 0) break;
        const uint32_t got = x360StreamDecode(st, v, v->window + (size_t)v->windowCount * st->channels, room);
        if (got == 0) break;
        v->windowCount += got;
    }
    return v->windowCount >= 1;
}

// Mixes one stream voice. Reads only from the window; decoding happens here, on the feeder thread,
// in bounded chunks (unlike a whole-asset decode, which is done off the lock on the main thread).
static void x360MixStreamVoice(X360AudioSystem *a, X360Voice *v, float *out, uint32_t samples) {
    X360Stream *st = &a->streams[v->stream];
    if (!st->active || st->totalFrames == 0) {
        x360ReleaseVoiceStream(a, v);
        return;
    }

    const float groupGain = AudioSystem_getGroupGain(&a->base, v->groupIndex);
    const float gain = v->gain * groupGain * a->masterGain;
    const float pan = v->pan;
    const float leftGain = gain * (pan <= 0.0f ? 1.0f : 1.0f - pan);
    const float rightGain = gain * (pan >= 0.0f ? 1.0f : 1.0f + pan);
    const double step = v->rateRatio * (double)v->pitch;
    const uint32_t channels = st->channels;

    for (uint32_t s = 0; s < samples; s++) {
        uint32_t i0 = (uint32_t)v->position;
        if (i0 < v->windowStart || i0 >= v->windowStart + v->windowCount) {
            if (!x360StreamFill(a, v, 2)) {
                x360ReleaseVoiceStream(a, v);
                return;
            }
            i0 = (uint32_t)v->position;
        }
        const uint32_t i0w = i0 - v->windowStart;
        const bool haveNext = (i0w + 1 < v->windowCount);
        const uint32_t i1w = haveNext ? i0w + 1 : i0w;
        const float frac = haveNext ? (float)(v->position - (double)i0) : 0.0f;

        float l, r;
        if (channels >= 2) {
            const float a0 = v->window[(size_t)i0w * 2 + 0];
            const float a1 = v->window[(size_t)i1w * 2 + 0];
            const float b0 = v->window[(size_t)i0w * 2 + 1];
            const float b1 = v->window[(size_t)i1w * 2 + 1];
            l = (a0 + (a1 - a0) * frac) * (1.0f / 32768.0f);
            r = (b0 + (b1 - b0) * frac) * (1.0f / 32768.0f);
        } else {
            const float a0 = v->window[i0w];
            const float a1 = v->window[i1w];
            l = r = (a0 + (a1 - a0) * frac) * (1.0f / 32768.0f);
        }

        out[XSDK_AUDIO_FRONT_LEFT * samples + s] += l * leftGain;
        out[XSDK_AUDIO_FRONT_RIGHT * samples + s] += r * rightGain;

        v->position += step;
        if (v->position >= (double)st->totalFrames) {
            if (v->loop) {
                // Wrap; the next fill sees the position jump and seeks the decoder back.
                v->position = fmod(v->position, (double)st->totalFrames);
            } else {
                x360ReleaseVoiceStream(a, v);
                return;
            }
        }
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

        if (voice->stream >= 0) {
            x360MixStreamVoice(a, voice, out, samples);
            continue;
        }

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
                    x360ReleaseVoice(a, voice);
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
        if (__atomic_load_n(&a->stop, __ATOMIC_ACQUIRE)) break;
        if (status == STATUS_IO_TIMEOUT) continue;
        if (!NT_SUCCESS(status)) break; // closed
        if (__atomic_load_n(&a->stop, __ATOMIC_ACQUIRE)) break;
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
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) a->voices[i].stream = -1;
    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) a->decoded[i].audioFile = -1;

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
        __atomic_store_n(&a->stop, true, __ATOMIC_RELEASE);
        const NTSTATUS closed = xsdk_audio_close(); // wakes the feeder out of xsdk_audio_next_frame
        if (!NT_SUCCESS(closed)) logWarn("X360 audio: xsdk_audio_close failed: 0x%08X\n", (unsigned)closed);
        if (a->feeder != 0) {
            const int64_t timeout = -50000000; // 5 s, relative
            const NTSTATUS joined = NtWaitForSingleObjectEx(a->feeder, USER_MODE, 0, &timeout);
            if (joined != STATUS_SUCCESS) {
                // The feeder may still be reading mixer, decoder and stream buffers. Leak the
                // backend rather than closing its handle or freeing memory that the thread uses.
                logWarn("X360 audio: feeder did not exit (0x%08X); retaining backend to avoid use-after-free\n",
                    (unsigned)joined);
                return;
            }
            NtClose(a->feeder);
            a->feeder = 0;
        }
        a->opened = false;
    }

    for (uint32_t i = 0; i < X360_AUDIO_CACHE_SLOTS; i++) {
        free(a->decoded[i].pcm);
        free(a->decoded[i].pathKey);
    }

    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        if (a->voices[i].vorbis != NULL) stb_vorbis_close(a->voices[i].vorbis);
        free(a->voices[i].window);
    }
    for (uint32_t i = 0; i < X360_AUDIO_MAX_STREAMS; i++) {
        free(a->streams[i].path);
        free(a->streams[i].fileData);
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

// Starts a stream. The decoder and the window are opened before the lock is taken, because both
// are slow and the feeder thread must not wait on them; the lock is held only to place the voice.
static int32_t x360PlayStream(X360AudioSystem *a, int32_t slot, int32_t priority, bool loop) {
    if (slot < 0 || (uint32_t)slot >= X360_AUDIO_MAX_STREAMS || !a->streams[slot].active) {
        logWarn("X360 audio: invalid stream %d\n", slot);
        return -1;
    }
    X360Stream *st = &a->streams[slot];

    stb_vorbis *vorbis = NULL;
    if (st->isOgg) {
        int error = 0;
        vorbis = stb_vorbis_open_memory(st->fileData, (int)st->fileBytes, &error, NULL);
        if (vorbis == NULL) {
            logWarn("X360 audio: could not open stream %d ('%s') (error %d)\n", slot,
                st->path != NULL ? st->path : "?", error);
            return -1;
        }
    }
    int16_t *window = (int16_t *)safeMalloc(
        (size_t)X360_STREAM_WINDOW_FRAMES * st->channels * sizeof(int16_t));

    RtlEnterCriticalSection(&a->lock);
    uint32_t streamVoices = 0;
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++)
        if (a->voices[i].active && a->voices[i].stream >= 0) streamVoices++;
    X360Voice *voice = (streamVoices >= X360_AUDIO_MAX_STREAM_VOICES) ? NULL : x360AllocVoiceLocked(a);
    int32_t instanceId = -1;
    if (voice != NULL) {
        voice->active = true;
        voice->stream = slot;
        voice->decoded = -1;
        voice->vorbis = vorbis;
        voice->wavPos = 0;
        voice->window = window;
        voice->windowStart = 0;
        voice->windowCount = 0;
        voice->soundIndex = X360_AUDIO_STREAM_ID_BASE + slot;
        voice->groupIndex = 0;
        voice->position = 0.0;
        voice->rateRatio = (double)st->sampleRate / (double)a->mixRate;
        voice->pitch = 1.0f;
        voice->loop = loop;
        voice->paused = false;
        voice->gain = 1.0f;
        voice->startGain = 1.0f;
        voice->targetGain = 1.0f;
        voice->fadeRemaining = 0.0f;
        voice->fadeTotal = 0.0f;
        voice->pan = 0.0f;
        voice->priority = priority;
        voice->instanceId = X360_AUDIO_INSTANCE_ID_BASE + a->nextInstanceCounter++;
        instanceId = voice->instanceId;
    }
    RtlLeaveCriticalSection(&a->lock);

    if (instanceId < 0) {
        if (vorbis != NULL) stb_vorbis_close(vorbis);
        free(window);
        logWarn("X360 audio: no free voice for stream %d\n", slot);
    }
    return instanceId;
}

static int32_t x360PlaySound(AudioSystem *audio, int32_t soundIndex, int32_t priority, bool loop) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (!a->opened) return -1;

    // A stream id is not a SOND index; it names an audio_create_stream slot.
    if (soundIndex >= X360_AUDIO_STREAM_ID_BASE && soundIndex < X360_AUDIO_INSTANCE_ID_BASE)
        return x360PlayStream(a, soundIndex - X360_AUDIO_STREAM_ID_BASE, priority, loop);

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
    x360ReleaseVoice(a, v);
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
        x360ReleaseVoice(a, v);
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

// The sample rate of whatever a voice plays: its stream, or its decoded cache entry.
static uint32_t x360VoiceRate(X360AudioSystem *a, const X360Voice *v) {
    if (v->stream >= 0) return a->streams[v->stream].sampleRate;
    if (v->decoded >= 0) return a->decoded[v->decoded].sampleRate;
    return 0;
}

// The total length in seconds of whatever a voice plays.
static float x360VoiceLengthSeconds(X360AudioSystem *a, const X360Voice *v) {
    if (v->stream >= 0) {
        const X360Stream *st = &a->streams[v->stream];
        return st->sampleRate > 0 ? (float)st->totalFrames / (float)st->sampleRate : 0.0f;
    }
    if (v->decoded >= 0) {
        const X360Decoded *d = &a->decoded[v->decoded];
        return d->sampleRate > 0 ? (float)d->frames / (float)d->sampleRate : 0.0f;
    }
    return 0.0f;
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
            const uint32_t rate = x360VoiceRate(a, v);
            if (rate > 0) seconds = (float)(v->position / (double)rate);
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
            if (v->stream >= 0) {
                X360Stream *st = &a->streams[v->stream];
                double frame = (double)positionSeconds * (double)st->sampleRate;
                if (frame < 0.0) frame = 0.0;
                if (st->totalFrames > 0 && frame >= (double)st->totalFrames) frame = (double)st->totalFrames;
                v->position = frame;
                // Move the decoder now and empty the window, so the next fill starts at `frame`.
                x360StreamSeekDecoder(st, v, (uint32_t)frame);
                v->windowStart = (uint32_t)frame;
                v->windowCount = 0;
            } else {
                const X360Decoded *d = &a->decoded[v->decoded];
                double frame = (double)positionSeconds * (double)d->sampleRate;
                if (frame < 0.0) frame = 0.0;
                if (frame >= (double)d->frames) frame = (double)d->frames;
                v->position = frame;
            }
            break;
        }
    }
    RtlLeaveCriticalSection(&a->lock);
}

static float x360GetSoundLength(AudioSystem *audio, int32_t soundOrInstance) {
    X360AudioSystem *a = (X360AudioSystem *)audio;

    // A stream names an audio_create_stream slot, which knows its length without playing.
    if (soundOrInstance >= X360_AUDIO_STREAM_ID_BASE && soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE) {
        const int32_t slot = soundOrInstance - X360_AUDIO_STREAM_ID_BASE;
        if (slot >= 0 && (uint32_t)slot < X360_AUDIO_MAX_STREAMS && a->streams[slot].active)
            return a->streams[slot].lengthSeconds;
        return 0.0f;
    }

    // An active voice knows its length exactly.
    RtlEnterCriticalSection(&a->lock);
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (!v->active) continue;
        if ((soundOrInstance >= X360_AUDIO_INSTANCE_ID_BASE && v->instanceId == soundOrInstance) ||
            (soundOrInstance < X360_AUDIO_INSTANCE_ID_BASE && v->soundIndex == soundOrInstance)) {
            const float seconds = x360VoiceLengthSeconds(a, v);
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

// audio_create_stream: opens a file as a stream. The encoded bytes are read now (the Vorbis
// decoder reads them in place) and the header is probed for the format and length; decoding is
// deferred to playback, one window at a time.
static int32_t x360CreateStream(AudioSystem *audio, const char *filename) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (filename == NULL || filename[0] == '\0' || a->fileSystem == NULL) return -1;

    int32_t slot = -1;
    for (uint32_t i = 0; i < X360_AUDIO_MAX_STREAMS; i++)
        if (!a->streams[i].active) { slot = (int32_t)i; break; }
    if (slot < 0) {
        logWarn("X360 audio: no free stream slots for '%s'\n", filename);
        return -1;
    }

    char *resolved = a->fileSystem->vtable->resolvePath(a->fileSystem, filename);
    if (resolved == NULL) {
        logWarn("X360 audio: could not resolve stream '%s'\n", filename);
        return -1;
    }
    uint8_t *data = NULL;
    int32_t size = 0;
    if (!a->fileSystem->vtable->readFileBinary(a->fileSystem, resolved, &data, &size) || data == NULL || size < 4) {
        logWarn("X360 audio: could not read stream '%s'\n", filename);
        free(resolved);
        free(data);
        return -1;
    }

    X360Stream st;
    memset(&st, 0, sizeof(st));
    st.path = resolved;
    st.fileData = data;
    st.fileBytes = (size_t)size;

    if (memcmp(data, "OggS", 4) == 0) {
        int error = 0;
        stb_vorbis *v = stb_vorbis_open_memory(data, size, &error, NULL);
        if (v == NULL) {
            logWarn("X360 audio: stream '%s' is not decodable Ogg Vorbis (error %d)\n", filename, error);
            free(resolved);
            free(data);
            return -1;
        }
        const stb_vorbis_info info = stb_vorbis_get_info(v);
        st.isOgg = true;
        st.channels = (uint32_t)info.channels;
        st.sampleRate = (uint32_t)info.sample_rate;
        st.totalFrames = stb_vorbis_stream_length_in_samples(v);
        stb_vorbis_close(v);
        if (st.totalFrames == 0) {
            // The header had no usable length; count once by decoding. Rare, and only here.
            int16_t *pcm = NULL;
            uint32_t frames = 0, ch = 0, rate = 0;
            if (x360DecodeOgg(data, (size_t)size, &pcm, &frames, &ch, &rate)) {
                st.totalFrames = frames;
                free(pcm);
            }
        }
    } else if (memcmp(data, "RIFF", 4) == 0) {
        uint16_t format = 0, channels = 0, bits = 0;
        uint32_t rate = 0;
        size_t dataOffset = 0, dataSize = 0;
        if (!x360WavHeader(data, (size_t)size, &format, &channels, &rate, &bits, &dataOffset, &dataSize)) {
            logWarn("X360 audio: stream '%s' is not a readable WAV file\n", filename);
            free(resolved);
            free(data);
            return -1;
        }
        st.isOgg = false;
        st.wavFormat = format;
        st.wavBits = bits;
        st.wavOffset = dataOffset;
        st.wavDataSize = dataSize;
        st.wavFrameBytes = (uint32_t)(bits / 8) * channels;
        st.channels = channels;
        st.sampleRate = rate;
        st.totalFrames = st.wavFrameBytes > 0 ? (uint32_t)(dataSize / st.wavFrameBytes) : 0;
    } else {
        logWarn("X360 audio: stream '%s' is neither Ogg Vorbis nor WAV\n", filename);
        free(resolved);
        free(data);
        return -1;
    }

    if (st.channels == 0 || st.sampleRate == 0 || st.totalFrames == 0) {
        logWarn("X360 audio: stream '%s' has no decodable audio\n", filename);
        free(resolved);
        free(data);
        return -1;
    }
    st.lengthSeconds = (float)st.totalFrames / (float)st.sampleRate;
    st.active = true;
    a->streams[slot] = st;

    const int32_t streamIndex = X360_AUDIO_STREAM_ID_BASE + slot;
    logInfo("X360 audio: created stream %d for '%s' (%.1fs)\n", streamIndex, filename, st.lengthSeconds);
    return streamIndex;
}

static bool x360DestroyStream(AudioSystem *audio, int32_t streamIndex) {
    X360AudioSystem *a = (X360AudioSystem *)audio;
    if (streamIndex < X360_AUDIO_STREAM_ID_BASE || streamIndex >= X360_AUDIO_INSTANCE_ID_BASE) {
        logWarn("X360 audio: invalid stream index %d for destroy\n", streamIndex);
        return false;
    }
    const int32_t slot = streamIndex - X360_AUDIO_STREAM_ID_BASE;
    if (slot < 0 || (uint32_t)slot >= X360_AUDIO_MAX_STREAMS || !a->streams[slot].active) return false;

    RtlEnterCriticalSection(&a->lock);
    // Stop every voice playing this stream, so no decoder is left reading the bytes being freed.
    for (uint32_t i = 0; i < X360_AUDIO_MAX_VOICES; i++) {
        X360Voice *v = &a->voices[i];
        if (v->active && v->stream == slot) x360ReleaseVoiceStream(a, v);
    }
    X360Stream *st = &a->streams[slot];
    free(st->path);
    free(st->fileData);
    memset(st, 0, sizeof(*st));
    RtlLeaveCriticalSection(&a->lock);

    logInfo("X360 audio: destroyed stream %d\n", streamIndex);
    return true;
}

static AudioSystemVtable x360Vtable;

X360AudioSystem *X360AudioSystem_create(void) {
    X360AudioSystem *a = (X360AudioSystem *)safeCalloc(1, sizeof(X360AudioSystem));
    // Runner_reset() calls stopAll() before audio init, so the lock must be
    // valid as soon as the object exists — entering a calloc-zeroed critical
    // section hangs forever on Xenon.
    RtlInitializeCriticalSection(&a->lock);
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

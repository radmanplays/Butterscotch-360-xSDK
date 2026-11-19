// Native MPEG-1 video backend (pl_mpeg).
//
// GMS 1.4 titles call video_open()/video_draw() with whatever container the author shipped - most
// commonly H.264/MP4 or WMV/VC-1 on Windows. No decoder for those exists for the Xbox 360 toolchain,
// and there is no video codec in xSDK, so this backend plays MPEG-1 program streams (MPEG-1 video +
// MPEG-2 Layer II audio), which a single small, dependency-free, MIT-licensed decoder (pl_mpeg) can
// handle on the console's PowerPC cores.
//
// A title's own file is usually not MPEG-1. In that case open() looks for an MPEG-1 sibling produced
// by tools/xbox360/gm_video.sh (the same host-side sidecar approach the shader pipeline uses) and
// says so in the log. If nothing MPEG-1 exists the open fails and the engine skips the video exactly
// as the null backend does; it never silently plays nothing while claiming success.
//
// Audio: the audio track is decoded once into a WAV that the audio system streams (the same
// butterscotch_video_extract.wav path the FFmpeg backend uses), so video/audio stay in sync through
// the existing audio stream clock.

#include "video.h"

#include "gettime.h"
#include "log.h"
#include "stdio_compat.h"
#include "string_compat.h"
#include "utils.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define MPEG1_VIDEO_FALLBACK_FPS 30.0
#define MPEG1_VIDEO_MIN_FPS 1.0
#define MPEG1_VIDEO_MAX_FPS 1000.0
#define MPEG1_VIDEO_MAX_CATCHUP_FRAMES 120
#define MPEG1_VIDEO_MASTER_JUMP_SECONDS 0.25
// A cap on the extracted audio, so a long or damaged file cannot exhaust the console's memory.
#define MPEG1_VIDEO_MAX_AUDIO_BYTES (64u * 1024u * 1024u)
#define MPEG1_VIDEO_WAV_PATH "butterscotch_video_extract.wav"

typedef struct {
    plm_t* plm;
    char* openedPath; // the file actually opened (owned), for logging

    int32_t width;
    int32_t height;
    double frameDurationSeconds;
    double durationSeconds;

    uint8_t* rgba; // width * height * 4
    bool hasFrame;

    double presentedSeconds; // video time of the frame sitting in rgba
    double nextDueSeconds;   // video time at which the next frame slot opens
    uint64_t startNanos;     // monotonic timestamp the playback clock started at
    bool clockStarted;

    double masterClock;           // latest position reported by the audio track, in seconds
    double masterAnchorClock;     // audio position that masterAnchorVideoTime corresponds to
    double masterAnchorVideoTime; // video time the master clock is anchored to
    double lastMasterClock;       // previous master clock value, used to spot restarts
    bool hasMasterSample;
    bool masterClockValid; // the audio track is currently driving playback

    bool hasVideo;
    bool finished;
    bool paused;
    bool loop;
} Mpeg1VideoDecoder;

// ===[ Path helpers ]===

static const char* mpeg1PathSeparator(const char* path) {
    const char* slash = strrchr(path, '/');
    const char* backslash = strrchr(path, '\\');
    if (slash == NULL) return backslash;
    if (backslash == NULL) return slash;
    return (slash > backslash) ? slash : backslash;
}

// Replaces the final path component's extension (or appends one when there is none).
static char* mpeg1ReplaceExtension(const char* path, const char* ext) {
    const char* sep = mpeg1PathSeparator(path);
    const char* dot = strrchr(path, '.');
    if (dot == NULL || (sep != NULL && dot < sep)) dot = path + strlen(path);

    const size_t prefix = (size_t) (dot - path);
    const size_t extLen = strlen(ext);
    char* out = (char*) safeMalloc(prefix + extLen + 1);
    memcpy(out, path, prefix);
    memcpy(out + prefix, ext, extLen + 1);
    return out;
}

// Opens path and checks that it really is an MPEG program stream with a video track. Returns NULL
// (destroying anything it created) when it is not, so the caller can try the next candidate.
static plm_t* mpeg1TryOpen(const char* path) {
    if (path == NULL) return NULL;
    plm_t* plm = plm_create_with_filename(path);
    if (plm == NULL) return NULL;

    const int probed = plm_probe(plm, 32 * 1024);
    if (!probed || !plm_has_headers(plm) || plm_get_num_video_streams(plm) < 1) {
        plm_destroy(plm);
        return NULL;
    }
    return plm;
}

// Opens url as MPEG-1, falling back to a .mpg/.mpeg sibling. On success *outPath (when non-NULL)
// receives an owned copy of the path that was opened.
static plm_t* mpeg1OpenProgram(const char* url, char** outPath) {
    plm_t* plm = mpeg1TryOpen(url);
    char* opened = NULL;
    if (plm != NULL) {
        opened = safeStrdup(url);
    } else {
        static const char* const extensions[] = { ".mpg", ".mpeg" };
        for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]) && plm == NULL; i++) {
            char* alt = mpeg1ReplaceExtension(url, extensions[i]);
            plm = mpeg1TryOpen(alt);
            if (plm != NULL) {
                opened = alt;
                logInfo("video: '%s' is not MPEG-1; using the MPEG-1 file '%s' instead\n", url, alt);
            } else {
                free(alt);
            }
        }
    }

    if (plm == NULL) {
        logWarn("video: '%s' is not an MPEG-1 program stream and no .mpg/.mpeg sibling exists; "
                "this build only plays MPEG-1 video (see docs/BUILDING.md)\n", url);
        return NULL;
    }
    if (outPath != NULL) *outPath = opened;
    else free(opened);
    return plm;
}

// ===[ Playback clock ]===

static bool mpeg1MasterClockJumped(Mpeg1VideoDecoder* d, double positionSeconds) {
    return d->hasMasterSample && positionSeconds < d->lastMasterClock - MPEG1_VIDEO_MASTER_JUMP_SECONDS;
}

static double mpeg1TargetSeconds(Mpeg1VideoDecoder* d, uint64_t now) {
    if (d->masterClockValid) {
        if (!d->hasMasterSample || mpeg1MasterClockJumped(d, d->masterClock)) {
            d->masterAnchorClock = d->masterClock;
            d->masterAnchorVideoTime = d->hasFrame ? d->presentedSeconds : 0.0;
            d->hasMasterSample = true;
        }
        return d->masterAnchorVideoTime + (d->masterClock - d->masterAnchorClock);
    }
    if (!d->clockStarted) {
        d->startNanos = now;
        d->clockStarted = true;
    }
    return (double) (now - d->startNanos) / 1000000000.0;
}

static int32_t mpeg1FramesDue(Mpeg1VideoDecoder* d, double targetSeconds) {
    const double behind = targetSeconds - d->nextDueSeconds;
    if (behind < 0.0) return 0;
    const int32_t due = 1 + (int32_t) (behind / d->frameDurationSeconds);
    if (due <= MPEG1_VIDEO_MAX_CATCHUP_FRAMES) return due;

    d->nextDueSeconds = targetSeconds;
    return 1;
}

// ===[ Vtable: lifecycle ]===

static bool mpeg1VideoDecoderInit(void) {
    return true;
}

static void mpeg1VideoDecoderQuit(VideoDecoder* decoder) {
    (void) decoder;
}

static void mpeg1VideoDecoderClose(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL) return;

    if (d->plm != NULL) {
        plm_destroy(d->plm);
        d->plm = NULL;
    }
    if (d->openedPath != NULL) {
        free(d->openedPath);
        d->openedPath = NULL;
    }
    if (d->rgba != NULL) {
        free(d->rgba);
        d->rgba = NULL;
    }

    d->width = 0;
    d->height = 0;
    d->frameDurationSeconds = 1.0 / MPEG1_VIDEO_FALLBACK_FPS;
    d->presentedSeconds = 0;
    d->nextDueSeconds = 0;
    d->startNanos = 0;
    d->clockStarted = false;
    d->hasFrame = false;
    d->masterClock = 0;
    d->masterAnchorClock = 0;
    d->masterAnchorVideoTime = 0;
    d->lastMasterClock = 0;
    d->hasMasterSample = false;
    d->masterClockValid = false;
    d->durationSeconds = 0;
    d->hasVideo = false;
    d->finished = false;
    d->paused = false;
    d->loop = false;
}

static bool mpeg1VideoDecoderOpen(VideoDecoder* decoder, const char* url) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL || url == NULL) return false;

    mpeg1VideoDecoderClose(decoder);

    char* openedPath = NULL;
    plm_t* plm = mpeg1OpenProgram(url, &openedPath);
    if (plm == NULL) return false;

    const int width = plm_get_width(plm);
    const int height = plm_get_height(plm);
    if (width <= 0 || height <= 0) {
        logWarn("video: '%s' has no usable video dimensions (%dx%d)\n", url, width, height);
        free(openedPath);
        plm_destroy(plm);
        return false;
    }

    uint8_t* rgba = (uint8_t*) safeMalloc((size_t) width * (size_t) height * 4u);
    if (rgba == NULL) {
        free(openedPath);
        plm_destroy(plm);
        return false;
    }

    double fps = plm_get_framerate(plm);
    if (fps < MPEG1_VIDEO_MIN_FPS || fps > MPEG1_VIDEO_MAX_FPS) fps = MPEG1_VIDEO_FALLBACK_FPS;

    d->plm = plm;
    d->openedPath = openedPath;
    d->width = width;
    d->height = height;
    d->rgba = rgba;
    d->frameDurationSeconds = 1.0 / fps;
    d->durationSeconds = plm_get_duration(plm);
    d->presentedSeconds = 0;
    d->nextDueSeconds = 0;
    d->startNanos = 0;
    d->clockStarted = false;
    d->hasFrame = false;
    d->masterClock = 0;
    d->masterAnchorClock = 0;
    d->masterAnchorVideoTime = 0;
    d->lastMasterClock = 0;
    d->hasMasterSample = false;
    d->masterClockValid = false;
    d->hasVideo = true;
    d->finished = false;
    d->paused = false;
    d->loop = false;

    logInfo("video: opened '%s' (%dx%d, %.2f fps, %.2f s)\n",
        openedPath != NULL ? openedPath : url, width, height, fps, d->durationSeconds);
    return true;
}

// ===[ Vtable: transport ]===

static bool mpeg1VideoDecoderIsRunning(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    return d != NULL && d->hasVideo && !d->finished;
}

static bool mpeg1VideoDecoderIsPaused(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    return d != NULL && d->paused;
}

static void mpeg1VideoDecoderPause(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d != NULL) d->paused = true;
}

static void mpeg1VideoDecoderResume(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL) return;
    d->paused = false;
    d->clockStarted = false;
    d->hasMasterSample = false;
}

static void mpeg1VideoDecoderSetLoop(VideoDecoder* decoder, bool loop) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d != NULL) d->loop = loop;
}

static void mpeg1VideoDecoderSetMasterClock(VideoDecoder* decoder, double positionSeconds) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL) return;
    d->masterClock = positionSeconds;
    d->lastMasterClock = positionSeconds;
    d->hasMasterSample = positionSeconds >= 0.0;
    d->masterClockValid = positionSeconds >= 0.0;
}

static int32_t mpeg1VideoDecoderUpdate(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL || d->plm == NULL || !d->hasVideo) return VIDEO_FRAME_NONE;
    if (d->finished) return VIDEO_FRAME_NONE;
    if (d->hasFrame && d->paused) return VIDEO_FRAME_HELD;

    const uint64_t now = nowNanos();
    const double targetSeconds = mpeg1TargetSeconds(d, now);
    const int32_t framesToDecode = mpeg1FramesDue(d, targetSeconds);
    if (framesToDecode <= 0) return VIDEO_FRAME_HELD;

    bool gotFrame = false;
    bool wrapped = false;
    for (int32_t i = 0; i < framesToDecode; i++) {
        const bool keep = (i == framesToDecode - 1);
        plm_frame_t* frame = plm_decode_video(d->plm);
        if (frame == NULL) {
            if (!d->loop) {
                d->finished = true;
                break;
            }
            plm_rewind(d->plm);
            d->presentedSeconds = 0;
            d->hasFrame = false;
            wrapped = true;
            frame = plm_decode_video(d->plm);
            if (frame == NULL) {
                d->finished = true;
                break;
            }
        }
        if (keep) {
            // The frame pointer is only valid until the next decode, so convert the frame we keep.
            plm_frame_to_rgba(frame, d->rgba, d->width * 4);
            d->presentedSeconds = frame->time;
            d->hasFrame = true;
            gotFrame = true;
        }
    }

    if (wrapped) {
        d->nextDueSeconds = framesToDecode * d->frameDurationSeconds;
    } else {
        d->nextDueSeconds += framesToDecode * d->frameDurationSeconds;
    }

    if (!gotFrame) return VIDEO_FRAME_NONE;
    return wrapped ? VIDEO_FRAME_LOOPED : VIDEO_FRAME_READY;
}

static void mpeg1VideoDecoderDraw(VideoDecoder* decoder, Runner* runner, int32_t surfaceId) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL || d->rgba == NULL || runner == NULL || runner->renderer == NULL) return;
    if (runner->renderer->vtable->surfaceUploadPixels == NULL) return;
    runner->renderer->vtable->surfaceUploadPixels(runner->renderer, surfaceId, d->width, d->height, d->rgba);
}

static double mpeg1VideoDecoderDuration(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    return d == NULL ? 0.0 : d->durationSeconds;
}

static double mpeg1VideoDecoderPosition(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    if (d == NULL || !d->hasFrame) return 0.0;
    return d->presentedSeconds;
}

static int32_t mpeg1VideoDecoderWidth(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    return d == NULL ? 0 : d->width;
}

static int32_t mpeg1VideoDecoderHeight(VideoDecoder* decoder) {
    Mpeg1VideoDecoder* d = (Mpeg1VideoDecoder*) decoder->impl;
    return d == NULL ? 0 : d->height;
}

// ===[ Audio extraction ]===

typedef struct {
    uint8_t* bytes;
    uint32_t size;
    uint32_t capacity;
} Mpeg1WavBuffer;

static void mpeg1WavWriteHeader(uint8_t* wav, uint32_t dataSize, int32_t channels, int32_t sampleRate) {
    memcpy(wav, "RIFF", 4);
    const uint32_t riffSize = 36 + dataSize;
    memcpy(wav + 4, &riffSize, 4);
    memcpy(wav + 8, "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4);
    const uint32_t fmtSize = 16;
    memcpy(wav + 16, &fmtSize, 4);
    const uint16_t audioFormat = 1;
    memcpy(wav + 20, &audioFormat, 2);
    const uint16_t numChannels = (uint16_t) channels;
    memcpy(wav + 22, &numChannels, 2);
    const uint32_t rate = (uint32_t) sampleRate;
    memcpy(wav + 24, &rate, 4);
    const uint32_t byteRate = (uint32_t) (sampleRate * channels * 2);
    memcpy(wav + 28, &byteRate, 4);
    const uint16_t blockAlign = (uint16_t) (channels * 2);
    memcpy(wav + 32, &blockAlign, 2);
    const uint16_t bitsPerSample = 16;
    memcpy(wav + 34, &bitsPerSample, 2);
    memcpy(wav + 36, "data", 4);
    memcpy(wav + 40, &dataSize, 4);
}

static void mpeg1WavPush(Mpeg1WavBuffer* buffer, const uint8_t* data, uint32_t size) {
    if (size == 0) return;
    if (buffer->size + size > MPEG1_VIDEO_MAX_AUDIO_BYTES) return;
    if (buffer->size + size > buffer->capacity) {
        buffer->capacity = buffer->size + size + 65536;
        buffer->bytes = (uint8_t*) safeRealloc(buffer->bytes, buffer->capacity);
    }
    memcpy(buffer->bytes + buffer->size, data, size);
    buffer->size += size;
}

static bool mpeg1VideoDecoderExtractAudio(VideoDecoder* decoder, Runner* runner, const char* url) {
    (void) decoder;
    if (runner == NULL || runner->fileSystem == NULL || url == NULL) return false;
    FileSystem* fs = runner->fileSystem;

    plm_t* plm = mpeg1OpenProgram(url, NULL);
    if (plm == NULL) return false;
    if (plm_get_num_audio_streams(plm) < 1 || !plm_get_audio_enabled(plm)) {
        plm_destroy(plm);
        return false;
    }

    const int sampleRate = plm_get_samplerate(plm);
    if (sampleRate <= 0) {
        plm_destroy(plm);
        return false;
    }

    Mpeg1WavBuffer buffer = {0};
    int16_t frame[PLM_AUDIO_SAMPLES_PER_FRAME * 2];
    while (true) {
        plm_samples_t* samples = plm_decode_audio(plm);
        if (samples == NULL) break;
        for (unsigned int i = 0; i < samples->count; i++) {
            float left = samples->interleaved[(i << 1) + 0];
            float right = samples->interleaved[(i << 1) + 1];
            if (left < -1.0f) left = -1.0f;
            if (left > 1.0f) left = 1.0f;
            if (right < -1.0f) right = -1.0f;
            if (right > 1.0f) right = 1.0f;
            frame[(i << 1) + 0] = (int16_t) (left * 32767.0f);
            frame[(i << 1) + 1] = (int16_t) (right * 32767.0f);
        }
        mpeg1WavPush(&buffer, (const uint8_t*) frame, samples->count * 2u * sizeof(int16_t));
        if (buffer.size >= MPEG1_VIDEO_MAX_AUDIO_BYTES) {
            logWarn("video: extracted audio reached the %u byte cap; the rest is dropped\n",
                (unsigned) MPEG1_VIDEO_MAX_AUDIO_BYTES);
            break;
        }
    }
    plm_destroy(plm);

    if (buffer.size == 0) {
        free(buffer.bytes);
        return false;
    }

    const uint32_t wavSize = 44 + buffer.size;
    uint8_t* wav = (uint8_t*) safeMalloc(wavSize);
    mpeg1WavWriteHeader(wav, buffer.size, 2, sampleRate);
    memcpy(wav + 44, buffer.bytes, buffer.size);
    free(buffer.bytes);

    const bool wrote = fs->vtable->writeFileBinary(fs, MPEG1_VIDEO_WAV_PATH, wav, (int32_t) wavSize);
    free(wav);
    return wrote;
}

// ===[ Backend factory ]===

static VideoDecoderVtable mpeg1VideoDecoderVtable;

VideoDecoder* VideoDecoder_createBackend(void) {
    VideoDecoder* decoder = (VideoDecoder*) safeCalloc(1, sizeof(VideoDecoder));
    Mpeg1VideoDecoder* impl = (Mpeg1VideoDecoder*) safeCalloc(1, sizeof(Mpeg1VideoDecoder));
    impl->frameDurationSeconds = 1.0 / MPEG1_VIDEO_FALLBACK_FPS;

    mpeg1VideoDecoderVtable.init = mpeg1VideoDecoderInit;
    mpeg1VideoDecoderVtable.quit = mpeg1VideoDecoderQuit;
    mpeg1VideoDecoderVtable.open = mpeg1VideoDecoderOpen;
    mpeg1VideoDecoderVtable.close = mpeg1VideoDecoderClose;
    mpeg1VideoDecoderVtable.extractAudio = mpeg1VideoDecoderExtractAudio;
    mpeg1VideoDecoderVtable.isRunning = mpeg1VideoDecoderIsRunning;
    mpeg1VideoDecoderVtable.isPaused = mpeg1VideoDecoderIsPaused;
    mpeg1VideoDecoderVtable.pause = mpeg1VideoDecoderPause;
    mpeg1VideoDecoderVtable.resume = mpeg1VideoDecoderResume;
    mpeg1VideoDecoderVtable.setLoop = mpeg1VideoDecoderSetLoop;
    mpeg1VideoDecoderVtable.setMasterClock = mpeg1VideoDecoderSetMasterClock;
    mpeg1VideoDecoderVtable.update = mpeg1VideoDecoderUpdate;
    mpeg1VideoDecoderVtable.draw = mpeg1VideoDecoderDraw;
    mpeg1VideoDecoderVtable.duration = mpeg1VideoDecoderDuration;
    mpeg1VideoDecoderVtable.position = mpeg1VideoDecoderPosition;
    mpeg1VideoDecoderVtable.width = mpeg1VideoDecoderWidth;
    mpeg1VideoDecoderVtable.height = mpeg1VideoDecoderHeight;

    decoder->vtable = &mpeg1VideoDecoderVtable;
    decoder->impl = impl;
    return decoder;
}

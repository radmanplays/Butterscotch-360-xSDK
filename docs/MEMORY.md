# Memory Management

The Xbox 360 has 512 MB of physical RAM. xSDK documents roughly 480 MB available to a
title after the kernel and system modules take theirs. That figure is a ceiling, not a
heap size: the `.xex` image, xSDK/newlib runtime, heap, GPU allocations and game assets
all come out of it.

The engine and probe `.xex` files build, and the engine boots in Xenia Edge with local
config/patches. Values marked *estimate* remain planning figures unless a log or diagnostic records
them; no physical-console heap measurements are available for the current build.

---

## 1. Budget

| Category | Planned ceiling | Notes |
|---|---|---|
| Title image (code, rodata, static data) | measure | Release `.xex`; reported by the linker map |
| xSDK + newlib runtime | measure | included in the title image / heap start |
| Parsed `data.win` structures | game-dependent | parser metadata, strings, rooms, objects, code |
| Room/instance memory | game-dependent | grows with room size |
| Texture CPU copies | 96 MB page cache + small QOI stream cache | decoded pages are kept in an LRU cache (24 MB decode reserve); one reusable heap BZ2 decoder; dynamic pages are never evicted |
| Texture GPU memory | game-dependent | 4 bytes/texel, tiled A8R8G8B8, 4 KB alignment |
| Surfaces/render targets | bounded by engine `MAX_SURFACES` | 4 bytes/px plus alignment |
| Shaders | < 1 MB planned | microcode plus constants |
| Audio decoded data | game-dependent | ordinary sounds are decoded whole-asset into an LRU cache; `audio_create_stream` uses a per-voice incremental decoder with a bounded window |
| Audio mix buffers | < 256 KB | 8 frames ahead ≈ 48 KiB plus voice state |
| Vertex ring / staging | 1–4 MB planned | reused every frame, not reallocated |
| Temporary/loading spike | measure per transition | |
| **Safety reserve** | **32 MB minimum** | never allocatable by game assets |

The reserve is enforced by refusing large optional allocations (for example a new
surface or texture upload) once free heap would drop below it, with a named log message.
It is not a hard kernel limit; it is a policy to keep the dashboard, the Guide and
fragmentation from turning a full heap into a crash.

## 2. CPU heap

- The heap is newlib's, backed by xSDK's `sbrk`. xSDK documents that the heap can grow
  into all free title memory and that its top decommits in 64 KiB chunks when `free`
  trims it.
- Do not add a second general-purpose allocator. Only add pools where profiling shows a
  hot, fixed-size allocation pattern.
- Every allocation is checked. On failure:
  1. log category, requested size, current usage and free memory;
  2. free optional caches (lazy texture CPU copies, decoded-but-unused audio);
  3. retry once where the caller can tolerate it;
  4. otherwise fail the operation cleanly (do not continue with `NULL`).
- Avoid variable-length arrays and large stack buffers; upstream already builds with
  `-Wvla`. The default thread stack is 1 MB.

### Large buffers

Anything that can be tens of megabytes (decoded music, a full-screen surface readback)
uses `mmap(NULL, bytes, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0)` so it
can be released independently of the heap, or is streamed in bounded chunks. This
requires a measured need; it is not the default.

## 3. GPU memory

- `xsdk_gpu_alloc` allocates whole 64 KiB pages and starts page-aligned. Never allocate
  one small object per call. The renderer allocates:
  - one vertex ring block (e.g. 2–4 MiB) suballocated per frame;
  - one block for shader microcode/constants if xSDK does not already share it;
  - one allocation per texture page and per surface.
- Textures must be attached on 4 KB boundaries; the texture API owns its allocation, so
  the renderer does not hand-place textures inside a shared block.
- Vertex streams are 4-byte aligned; index lists are 4-byte aligned and at most 65,535
  indices per draw (xSDK limit).
- Write GPU memory only with volatile 32-bit stores or xSDK's `memcpy`. Call
  `xsdk_gpu_invalidate(address, bytes)` after CPU writes and before the draws that read
  them.
- Reuse rules:
  - A front buffer returned by `xsdk_present_begin` is safe: the GPU has finished with
    the frame that last used it.
  - Any other buffer being rewritten needs `xsdk_gpu_fence()` + `xsdk_gpu_wait()` (with a
    timeout and a logged failure) before the CPU writes it.
  - The vertex ring is multi-buffered by frames in flight so waiting is rare; a fence
    wait is the fallback, not the normal path.
- GPU allocation failures are fatal to the operation that needs them, logged with the
  requested size and the GPU stats, and never papered over.

## 4. Textures and surfaces

- Decoded texture pages are RGBA8: `4 × width × height` bytes, allocated by the image
  decoder. Upload to a tiled `A8R8G8B8` GPU texture of the same dimensions.
- If a page is only used once, free the CPU copy immediately after upload. If a page may
  be re-uploaded (surface, dynamic texture), keep one CPU copy and account for it.
- Surfaces are GPU textures plus, on explicit `surface_get_pixels`, a temporary CPU
  buffer that the caller owns or that is freed immediately after download.
- Surface dimensions are the engine's requested size; internal allocation is rounded up
  to the resolve granularity and accounted as such.
- Freeing a texture/surface waits for GPU completion only when it may still be
  referenced by queued work. The renderer tracks that with the frame's fence rather than
  stalling on every free.

## 5. Audio memory

- Decoded PCM is bounded per sound; ordinary music is decoded whole-asset at first play, while
  `audio_create_stream` decodes bounded chunks incrementally rather than holding a full stream.
- Voice pool: fixed array sized at startup (planned 32–64 voices), each with a small
  resampler state. No allocation while mixing.
- Output queue: at most 16 frames ahead (xSDK maximum), default 8. One frame is
  `256 × 6 × 4 = 6144` bytes, so the queue is at most 96 KiB.
- OGG/WAV decoding happens outside the xSDK callback; partial frames are buffered, and
  underruns output silence and increment a counter.

## 6. Fragmentation and long sessions

- No unbounded caches. Texture/audio caches have explicit caps and eviction.
- Room transitions free what the engine frees; the port does not add hidden retention.
- Frequent small allocations in the VM are upstream behaviour and are not rewritten
  without evidence. The port measures them first.
- The renderer's per-frame path performs no allocation.
- Surface/texture churn is visible in diagnostics; if a game creates and destroys
  surfaces every frame, the renderer reports the rate rather than silently growing.

## 7. Diagnostics

Planned counters, exposed in the developer overlay and the log:

- `heap_used`, `heap_peak`, `heap_free` (via newlib `sbrk` state or `malloc` wrappers),
- `datawin_bytes` (parser allocations, estimated from the loader),
- `texture_cpu_bytes`, `texture_gpu_bytes`, `texture_count`,
- `surface_gpu_bytes`, `surface_count`,
- `audio_decoded_bytes`, `audio_queue_bytes`, `audio_underruns`,
- `gpu_alloc_bytes`, `gpu_alloc_failures`,
- `frame_alloc_count` (must be zero on the steady-state draw path).

`malloc`/`free` wrapping is planned with the toolchain's linker `--wrap` support. If the
toolchain or xSDK runtime makes that unreliable, the same totals are kept by wrapping the
port's own allocation helpers and by accounting for the large known consumers
(textures, surfaces, audio). Any gap is documented rather than estimated away.

## 8. Acceptance checks

- A 30-minute run with room transitions shows a flat heap curve after warm-up.
- No GPU allocation smaller than 64 KiB.
- No `malloc` in the renderer's per-frame path (counter stays at zero).
- Free heap never falls below the 32 MB reserve during normal play.
- Audio queue never exceeds its configured depth; underruns are counted.
- `surface_get_pixels` and texture uploads do not leak their temporary buffers.


## 8. Current renderer cache behavior (2026-11-27)

- Decoded TXTR pages live in a 96 MB LRU cache. Before each decode, pages are evicted until
  `pageBytes + 24 MB <= 96 MB`. Dynamic pages created from surfaces are never evicted.
- Each embedded `2zoq` texture also retains its decompressed `fioq` stream (typically far smaller
  than the RGBA page), so a page reload after eviction skips BZip2. The scratch buffer is sized from
  GM 2022.9's exact declared decompressed length when available, with the old upper bound as a safe
  fallback.
- These are designed ceilings and behavioral measurements from logs, not physical-console heap
  profiler results. The reserve was lowered from 48 MB because the Pizza Tower working set exceeded
  the old eviction threshold; no increase above 96 MB was made because earlier Undertale tests
  failed allocations at much lower effective caps.

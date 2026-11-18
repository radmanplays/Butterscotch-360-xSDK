#include "x360_renderer.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "data_win.h"
#include "default_font/default_font.h"
#include "file_system.h"
#include "image_decoder.h"
#include "log.h"
#include "math_compat.h"
#include "matrix_math.h"
#include "platformdefs.h"
#include "renderer.h"
#include "runner.h"
#include "text_utils.h"
#include "utils.h"
#include "vm_builtins.h"
#include "x360_platform.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

// The shaders and the register numbers their resources landed in, generated from
// src/xbox360/shaders/x360.vert and x360.frag by xsdk_add_shaders (CMakeLists.txt).
#include "butterscotch_shaders.h"

// Native Xbox 360 (Xenos) renderer.
//
// Draws through the Xenos with a single shader pair: one vertex format carries a position,
// a colour and a texture coordinate, and every sprite, rectangle, line and primitive goes
// through the same triangle-list batch. Untextured draws sample a 1x1 white texture, so the
// fragment shader needs no branch. Alpha testing lives in the fragment shader because the
// Xenos has no fixed-function alpha test.
//
// The frame is drawn into eDRAM; the platform layer resolves it into the acquired front
// buffer and presents in platformSwapBuffers() after GUI drawing (see x360_platform.h).
//
// Known gaps, all logged at the call site:
//   * Surfaces are tracked but have no GPU storage: a user surface cannot be rendered to or
//     sampled yet, and surface_get_pixels/set_pixels are unsupported.
//   * The GML shader system is not implemented (the Xenos runs one fixed shader pair).
//   * Mid-frame depth clears are not possible on the Xenos without clearing colour too, so
//     clearDepth() only changes what the frame-end resolve clears depth to.

// ===[ Vertex format ]===

// Position, colour then texture coordinate, laid out by location for x360.vert:
// location 0 POSITION FLOAT3 @ 0, 1 COLOR FLOAT4 @ 12, 2 TEXCOORD FLOAT2 @ 28.
typedef struct {
    float x, y, z;
    float r, g, b, a;
    float u, v;
} X360Vertex;

enum {
    X360_VERTEX_STRIDE = (int)sizeof(X360Vertex),
    X360_COLOR_OFFSET = 12,
    X360_UV_OFFSET = 28,

    // Quads held in the CPU staging buffer before a flush; a multiple of 6 so no quad splits.
    X360_MAX_QUADS = 4096,
    X360_MAX_VERTICES = X360_MAX_QUADS * 6,

    // A bump arena the flushes copy their vertices into. A flush reuses no region within a
    // frame, so a queued draw always reads the data it was issued with; the arena only wraps
    // after a fence, by which point the GPU has finished everything before it.
    X360_VERTEX_ARENA_BYTES = 4 * 1024 * 1024,

    // Texture handles from spriteGetTexture are tpagIndex + 1 so 0 stays "no texture".
    X360_TEXTURE_HANDLE_SURFACE_FLAG = 0x80000000u,

    // A pseudo page index for the embedded default UI font atlas (drawTextUI). It is not a
    // data.win TXTR page, so it sits below every real page index (-1 is the white texture).
    X360_PAGE_UI_FONT = -2,
    // Surfaces are sampled through pseudo page indexes too, encoded as
    // X360_PAGE_SURFACE_BASE - surfaceID so they never collide with a real page or the two above.
    X360_PAGE_SURFACE_BASE = -1000,
};

// ===[ Texture pages ]===

typedef struct {
    XsdkTexture texture;
    bool loaded;
    bool failed;
    int32_t width;
    int32_t height;
    bool pot; // power of two on both axes, so the sampler may wrap (as GL does)
} X360Page;

// ===[ Surfaces ]===
//
// A surface owns three things: a tiled texture (what a draw_surface samples, and what a resolve
// writes), a region of eDRAM it renders into, and nothing else. The region is a run of eDRAM tiles
// after the host framebuffer's, so rendering to a surface never disturbs the frame on screen.
//
// The eDRAM region is deliberately not cleared by the resolve that copies it into the texture: a
// GML surface keeps its contents across surface_set_target/surface_reset_target, so clearing on
// every unbind would lose them. It is cleared once, to transparent black, the first time it is
// bound; after that the region holds the surface's pixels.
typedef struct {
    bool exists;
    int32_t width, height; // the size GML sees
    // The target and texture are padded up to a multiple of 32 because a resolve works in whole
    // 8x8 blocks and the eDRAM target is laid out in 80x16 tiles. Sampling uses the padded size
    // for its UVs, so the padding is never visible.
    uint32_t targetWidth, targetHeight;
    XsdkTexture texture;
    bool textureReady;
    bool pot;
    uint32_t colorTile; // first eDRAM tile of the region, 0 when there is none
    uint32_t tiles;     // tiles reserved for the region
    bool hasRegion;
    bool regionCleared;
} X360Surface;

// ===[ Renderer ]===

typedef struct {
    Renderer base; // must be first

    // GPU resources, created in init once platformInit() has opened the GPU.
    XsdkShader vertShader;
    XsdkShader fragShader;
    bool shadersReady;
    // Per-resource validity: init can fail part-way, and destroy must free exactly what was made.
    bool vertShaderReady;
    bool fragShaderReady;
    bool whiteTextureReady;
    XsdkTexture whiteTexture;
    XsdkSamplerState whiteSampler;
    XsdkBlendState blendState;
    XsdkDepthStencilState depthState;
    XsdkRasterState rasterState;
    XsdkSamplerState samplerState;
    uint32_t samplerFilter;
    uint32_t samplerWrap;

    // The embedded default UI font (drawTextUI, and the fallback font for drawText when the
    // game set none). Its atlas is its own texture; the synthetic Font/tpag pair give the shared
    // text path the same shape it sees for a data.win font. The atlas is built lazily because a
    // title that never draws text should never pay for it.
    bool uiFontTried;
    bool uiFontReady;
    XsdkTexture uiFontTexture;
    Font uiFont;
    FontGlyph uiFontGlyphs[DEFAULTFONT_GLYPH_COUNT];
    TexturePageItem uiFontTpag;

    X360Page *pages;
    uint32_t pageCount;

    // Vertex arena (GPU) and the CPU staging buffer feeding it.
    volatile uint32_t *vertexArena;
    uint32_t vertexArenaAddress;
    uint32_t vertexArenaOffset;
    X360Vertex *batchVerts;
    uint32_t batchVertexCount;
    // The batch keeps a page *index*, not a pointer: the page array is reallocated when a new page
    // loads, so a stored pointer would dangle. -1 means the white texture.
    int32_t batchPageIndex;

    // Primitives accumulate apart from the quad batch so their topology survives.
    X360Vertex *primVerts;
    uint32_t primCapacity;
    uint32_t primCount;
    int32_t primType;
    int32_t primPageIndex; // -1 means the white texture
    bool primActive;
    // When legacy (d3d_*) texture coordinates are in use the caller's UVs are 0..1 over the
    // sprite, not the page, so each vertex is remapped through the sprite's sub-rect as it arrives
    // (the GL backend does this in its shader with uLocalUV/uTextureRect).
    bool primLocalUV;
    float primUVRect[4]; // left, top, width, height in page UVs

    // Surfaces: a texture, an eDRAM region to render into, and the bookkeeping for both.
    X360Surface *surfaces;
    uint32_t surfaceCount;
    uint32_t surfaceCapacity;
    // The surface currently bound as the render target, or -1 for the host framebuffer. It is a
    // surface *id*, so the array may reallocate while one is bound.
    int32_t boundSurface;
    // The first eDRAM tile the host framebuffer does not use; surface regions are allocated from
    // here up. Derived from the frame size in beginFrame.
    uint32_t hostTileEnd;
    // Which eDRAM tiles are spoken for, one bit a tile.
    uint8_t surfaceTileBits[XSDK_EDRAM_TILES / 8];

    // Tracked draw state, applied to the GPU at every flush.
    bool blendEnable;
    int32_t blendMode;
    BlendFactors blendFactors;
    bool alphaTestEnable;
    uint8_t alphaTestRef;
    bool colorWriteR, colorWriteG, colorWriteB, colorWriteA;
    bool fogEnable;
    uint32_t fogColor;
    bool depthTest, depthWrite, cull;

    int32_t frameW;
    int32_t frameH;
    bool frameActive;
    bool guiActive;
    bool savedDepthTest, savedDepthWrite, savedCull;
    Matrix4f savedGuiWorld;
} X360Renderer;

// ===[ Forward declarations ]===

static void x360ApplyProjection(Renderer *renderer, const Matrix4f *viewMatrix, const Matrix4f *projectionMatrix);
static X360Surface *x360SurfaceAt(X360Renderer *r, int32_t surfaceID);
static void x360ReleaseSurfaceStorage(X360Renderer *r, X360Surface *s);
static void x360BindHostTarget(X360Renderer *r);
static bool x360TextureSizeForPage(X360Renderer *r, int32_t index, int32_t *outW, int32_t *outH);
static bool x360ResolveTextureHandle(X360Renderer *r, uint32_t handle, TexturePageItem **outTpag, int32_t *outPageIndex);

// ===[ Small helpers ]===

static float x360Clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static uint32_t x360PackArgb(uint32_t bgr, float alpha) {
    uint32_t a = (uint32_t)(x360Clamp01(alpha) * 255.0f + 0.5f);
    return (a << 24) | ((uint32_t)BGR_R(bgr) << 16) | ((uint32_t)BGR_G(bgr) << 8) | (uint32_t)BGR_B(bgr);
}

static void x360SetVert(X360Vertex *v, float x, float y, float z, uint32_t bgr, float alpha, float u, float vv) {
    v->x = x; v->y = y; v->z = z;
    v->r = (float)BGR_R(bgr) / 255.0f;
    v->g = (float)BGR_G(bgr) / 255.0f;
    v->b = (float)BGR_B(bgr) / 255.0f;
    v->a = x360Clamp01(alpha);
    v->u = u; v->v = vv;
}

// ===[ GPU state translation ]===

static uint32_t x360BlendFactor(int32_t factor) {
    switch (factor) {
        case bm_zero: return XSDK_BLEND_ZERO;
        default:
        case bm_one: return XSDK_BLEND_ONE;
        case bm_src_color: return XSDK_BLEND_SRC_COLOR;
        case bm_inv_src_color: return XSDK_BLEND_ONE_MINUS_SRC_COLOR;
        case bm_src_alpha: return XSDK_BLEND_SRC_ALPHA;
        case bm_inv_src_alpha: return XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
        case bm_dest_alpha: return XSDK_BLEND_DST_ALPHA;
        case bm_inv_dest_alpha: return XSDK_BLEND_ONE_MINUS_DST_ALPHA;
        case bm_dest_color: return XSDK_BLEND_DST_COLOR;
        case bm_inv_dest_color: return XSDK_BLEND_ONE_MINUS_DST_COLOR;
        case bm_src_alpha_sat: return XSDK_BLEND_SRC_ALPHA_SATURATE;
    }
}

// The same source and destination factors GLCommon_blendModeTo{S,D}Factor pick, and the
// same operation GLCommon_blendModeToEquation picks (bm_max is ADD, as in GL).
static void x360BlendModeToFactors(int32_t mode, int32_t *src, int32_t *dst, uint32_t *op) {
    switch (mode) {
        default:
        case bm_normal: *src = bm_src_alpha; *dst = bm_inv_src_alpha; *op = XSDK_BLEND_OP_ADD; break;
        case bm_add: *src = bm_src_alpha; *dst = bm_one; *op = XSDK_BLEND_OP_ADD; break;
        case bm_subtract: *src = bm_zero; *dst = bm_inv_src_color; *op = XSDK_BLEND_OP_ADD; break;
        case bm_reverse_subtract: *src = bm_src_alpha; *dst = bm_one; *op = XSDK_BLEND_OP_REVERSE_SUBTRACT; break;
        case bm_min: *src = bm_one; *dst = bm_one; *op = XSDK_BLEND_OP_MIN; break;
        case bm_max: *src = bm_src_alpha; *dst = bm_inv_src_color; *op = XSDK_BLEND_OP_ADD; break;
    }
}

static void x360ApplyBlend(X360Renderer *r, bool opaque) {
    XsdkBlend blend;
    memset(&blend, 0, sizeof(blend));

    if (!opaque && r->blendEnable) {
        int32_t src, dst, srcA, dstA;
        uint32_t op, opA;
        if (r->blendMode == bm_complex) {
            src = r->blendFactors.src; dst = r->blendFactors.dst;
            srcA = r->blendFactors.srcAlpha; dstA = r->blendFactors.dstAlpha;
            op = opA = XSDK_BLEND_OP_ADD;
        } else {
            x360BlendModeToFactors(r->blendMode, &src, &dst, &op);
            srcA = src; dstA = dst; opA = op;
        }
        blend.color_source = x360BlendFactor(src);
        blend.color_dest = x360BlendFactor(dst);
        blend.color_op = op;
        blend.alpha_source = x360BlendFactor(srcA);
        blend.alpha_dest = x360BlendFactor(dstA);
        blend.alpha_op = opA;
    } else {
        blend.color_source = XSDK_BLEND_ONE;
        blend.color_dest = XSDK_BLEND_ZERO;
        blend.color_op = XSDK_BLEND_OP_ADD;
        blend.alpha_source = XSDK_BLEND_ONE;
        blend.alpha_dest = XSDK_BLEND_ZERO;
        blend.alpha_op = XSDK_BLEND_OP_ADD;
    }

    blend.write_mask = (r->colorWriteR ? XSDK_WRITE_RED : 0) |
                       (r->colorWriteG ? XSDK_WRITE_GREEN : 0) |
                       (r->colorWriteB ? XSDK_WRITE_BLUE : 0) |
                       (r->colorWriteA ? XSDK_WRITE_ALPHA : 0);

    xsdk_gpu_blend_state(&r->blendState, &blend);
    xsdk_gpu_set_blend(&r->blendState);
}

static void x360ApplyDepth(X360Renderer *r, bool forceOff) {
    XsdkDepthStencil depth;
    memset(&depth, 0, sizeof(depth));
    depth.depth_test = forceOff ? false : r->depthTest;
    depth.depth_write = forceOff ? false : r->depthWrite;
    depth.depth_compare = XSDK_COMPARE_LESS_EQUAL;
    xsdk_gpu_depth_stencil_state(&r->depthState, &depth);
    xsdk_gpu_set_depth_stencil(&r->depthState);
}

static void x360ApplyRaster(X360Renderer *r) {
    XsdkRaster raster;
    memset(&raster, 0, sizeof(raster));
    // GameMaker and D3D titles wind front faces clockwise; GL's default CCW becomes CW here
    // because the Xenos uses the same Y-down clip space the engine's matrices already are.
    raster.cull = r->cull ? XSDK_CULL_BACK : XSDK_CULL_NONE;
    raster.front_clockwise = true;
    raster.fill = XSDK_FILL_SOLID;
    xsdk_gpu_raster_state(&r->rasterState, &raster);
    xsdk_gpu_set_raster(&r->rasterState);
}

static void x360ApplySampler(X360Renderer *r, bool pot) {
    uint32_t filter = r->base.texFilter ? XSDK_FILTER_LINEAR : XSDK_FILTER_POINT;
    uint32_t wrap = pot ? XSDK_ADDRESS_WRAP : XSDK_ADDRESS_CLAMP;
    if (filter != r->samplerFilter || wrap != r->samplerWrap) {
        XsdkSampler sampler;
        memset(&sampler, 0, sizeof(sampler));
        sampler.mag_filter = filter;
        sampler.min_filter = filter;
        sampler.mip_filter = XSDK_FILTER_POINT;
        sampler.address_u = wrap;
        sampler.address_v = wrap;
        sampler.address_w = wrap;
        sampler.max_anisotropy = 0;
        sampler.min_level = 0;
        sampler.level_count = 1;
        sampler.border = XSDK_BORDER_BLACK;
        xsdk_texture_sampler_state(&r->samplerState, &sampler);
        r->samplerFilter = filter;
        r->samplerWrap = wrap;
    }
}

static void x360ApplyAlphaTest(X360Renderer *r) {
    float values[4];
    values[0] = r->alphaTestEnable ? (float)r->alphaTestRef / 255.0f : 0.0f;
    values[1] = r->alphaTestEnable ? 1.0f : 0.0f;
    values[2] = 0.0f;
    values[3] = 0.0f;
    xsdk_gpu_set_pixel_constants(X360_FRAG_PUSH, values, X360_FRAG_PUSH_REGISTERS);
}

static void x360LoadShaders(X360Renderer *r) {
    xsdk_gpu_set_shaders(&r->vertShader, &r->fragShader);
    xsdk_built_shader_set_literals(&x360_vert);
    xsdk_built_shader_set_literals(&x360_frag);
}

// The MVP is the only per-draw constant; the shaders themselves load once per frame.
static void x360SetMvp(X360Renderer *r) {
    xsdk_gpu_set_vertex_constants(X360_VERT_PUSH,
        r->base.gmlMatrices[MATRIX_WORLD_VIEW_PROJECTION].m, X360_VERT_PUSH_REGISTERS);
}

// ===[ Vertex arena ]===

// Returns a GPU address for bytes of vertex data, bump-allocating from the arena. A full
// arena waits for a fence so the GPU has finished the frame's earlier draws, then wraps.
static uint32_t x360ArenaAlloc(X360Renderer *r, uint32_t bytes) {
    bytes = (bytes + 3u) & ~3u;
    if (r->vertexArenaOffset + bytes > X360_VERTEX_ARENA_BYTES) {
        if (r->vertexArenaOffset != 0) {
            const uint32_t fence = xsdk_gpu_fence();
            xsdk_gpu_wait(fence, 1000);
        }
        r->vertexArenaOffset = 0;
    }
    const uint32_t address = r->vertexArenaAddress + r->vertexArenaOffset;
    r->vertexArenaOffset += bytes;
    return address;
}

// Copies vertices into GPU memory with volatile 32-bit stores (write-combined memory) and
// drops the GPU's cached copy.
static void x360UploadVertices(X360Renderer *r, uint32_t address, const X360Vertex *verts, uint32_t count) {
    const uint32_t bytes = count * (uint32_t)sizeof(X360Vertex);
    volatile uint32_t *dst = r->vertexArena + (address - r->vertexArenaAddress) / 4;
    const uint32_t *src = (const uint32_t *)verts;
    for (uint32_t i = 0; i < bytes / 4; i++)
        dst[i] = src[i];
    xsdk_gpu_invalidate(address, bytes);
}

// Resolves a page index to its page. The page array is reallocated when a new page loads, so the
// batch and primitive state store indexes and resolve them on every use rather than holding a
// pointer that could dangle.
static X360Page *x360PageAt(X360Renderer *r, int32_t index) {
    if (index < 0 || (uint32_t)index >= r->pageCount) return NULL;
    return &r->pages[index];
}

// Resolves a page index to the texture a draw samples and whether that texture is a power of two
// on both axes (so the sampler may wrap, as GL does). The UI font's atlas is its own texture and
// is power of two; a surface's texture is addressed through a pseudo page index too. -1 and any
// invalid index fall back to the white texture.
static const XsdkTexture *x360BatchTexture(X360Renderer *r, int32_t index, bool *outPot) {
    if (index == X360_PAGE_UI_FONT) {
        *outPot = true;
        return &r->uiFontTexture;
    }
    if (index <= X360_PAGE_SURFACE_BASE) {
        X360Surface *s = x360SurfaceAt(r, X360_PAGE_SURFACE_BASE - index);
        if (s != NULL && s->textureReady) {
            *outPot = s->pot;
            return &s->texture;
        }
        *outPot = true;
        return &r->whiteTexture;
    }
    X360Page *page = x360PageAt(r, index);
    if (page != NULL) {
        *outPot = page->pot;
        return &page->texture;
    }
    *outPot = true;
    return &r->whiteTexture;
}

// ===[ Batch ]===

static void x360FlushBatch(X360Renderer *r) {
    if (r->batchVertexCount == 0) return;
    if (!r->frameActive || !r->shadersReady) {
        r->batchVertexCount = 0;
        return;
    }

    const uint32_t address = x360ArenaAlloc(r, r->batchVertexCount * (uint32_t)sizeof(X360Vertex));
    x360UploadVertices(r, address, r->batchVerts, r->batchVertexCount);

    bool pot = true;
    const XsdkTexture *texture = x360BatchTexture(r, r->batchPageIndex, &pot);

    x360SetMvp(r);
    x360ApplyAlphaTest(r);
    x360ApplySampler(r, pot);
    x360ApplyBlend(r, false);
    x360ApplyRaster(r);
    x360ApplyDepth(r, false);
    xsdk_gpu_set_texture(X360_FRAG_SAMPLER_0_0, texture, &r->samplerState);

    xsdk_gpu_set_vertices(0, address, r->batchVertexCount * (uint32_t)sizeof(X360Vertex));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, r->batchVertexCount);
    r->batchVertexCount = 0;
    // batchPageIndex is deliberately left set: a flush between two quads of the same texture keeps it.
}

// Adds one quad (two triangles) to the batch, flushing first if the texture changed or the
// batch is full. Corners are top-left, top-right, bottom-right, bottom-left.
static void x360EmitQuad(X360Renderer *r, int32_t pageIndex,
    float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
    float u0, float v0, float u1, float v1,
    uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3, float alpha)
{
    if (!r->frameActive || !r->shadersReady) return;
    if (r->batchPageIndex != pageIndex || r->batchVertexCount + 6 > X360_MAX_VERTICES)
        x360FlushBatch(r);
    r->batchPageIndex = pageIndex;

    const float z = r->base.drawDepth;
    const float ca = x360Clamp01(alpha);
    X360Vertex *v = &r->batchVerts[r->batchVertexCount];
    x360SetVert(&v[0], x0, y0, z, c0, ca, u0, v0);
    x360SetVert(&v[1], x1, y1, z, c1, ca, u1, v0);
    x360SetVert(&v[2], x2, y2, z, c2, ca, u1, v1);
    x360SetVert(&v[3], x3, y3, z, c3, ca, u0, v1);
    v[4] = v[0];
    v[5] = v[2];
    r->batchVertexCount += 6;
}

// ===[ Texture pages ]===

static bool x360EnsurePageCapacity(X360Renderer *r, uint32_t needed) {
    if (needed <= r->pageCount) return true;
    uint32_t newCount = r->pageCount ? r->pageCount : 16;
    while (newCount < needed) newCount *= 2;
    X360Page *pages = (X360Page *)safeRealloc(r->pages, newCount * sizeof(X360Page));
    if (!pages) return false;
    for (uint32_t i = r->pageCount; i < newCount; i++)
        memset(&pages[i], 0, sizeof(X360Page));
    r->pages = pages;
    r->pageCount = newCount;
    return true;
}

// Loads (once) the TXTR page `pageId` and returns its index, or -1 if it is missing or failed. The
// index, not a pointer, is returned because loading another page can realloc the page array.
static int32_t x360LoadPage(X360Renderer *r, int32_t pageId) {
    if (pageId < 0) return -1;
    if (!x360EnsurePageCapacity(r, (uint32_t)pageId + 1)) return -1;

    X360Page *page = &r->pages[pageId];
    if (page->loaded) return page->failed ? -1 : pageId;

    page->loaded = true;

    DataWin *dw = r->base.dataWin;
    if (!dw || (uint32_t)pageId >= dw->txtr.count) {
        page->failed = true;
        logWarn("X360: TXTR page %d is out of range\n", pageId);
        return -1;
    }

    Texture *txtr = &dw->txtr.textures[pageId];
    DataWin_loadTxtrIfNeeded(dw, (uint32_t)pageId);
    if (!txtr->present) {
        page->failed = true;
        logWarn("X360: TXTR page %d is not present\n", pageId);
        return -1;
    }

    uint8_t *externalData = NULL;
    int32_t externalSize = 0;
    if (txtr->externalPath != NULL && r->base.runner != NULL && r->base.runner->fileSystem != NULL)
        r->base.runner->fileSystem->vtable->readFileBinary(
            r->base.runner->fileSystem, txtr->externalPath, &externalData, &externalSize);

    const bool gm2022_5 = DataWin_isVersionAtLeast(dw, 2022, 5, 0, 0);
    int32_t w = 0, h = 0;
    uint8_t *pixels = ImageDecoder_decodeToRgba(
        externalData ? externalData : txtr->blobData,
        externalData ? (size_t)externalSize : (size_t)txtr->blobSize,
        gm2022_5, &w, &h);
    free(externalData);

    if (pixels == NULL || w <= 0 || h <= 0) {
        free(pixels);
        page->failed = true;
        logWarn("X360: failed to decode TXTR page %d\n", pageId);
        return -1;
    }

    const NTSTATUS status = xsdk_texture_create(
        &page->texture, XSDK_FORMAT_R8G8B8A8, (uint32_t)w, (uint32_t)h, 1, true);
    if (!NT_SUCCESS(status)) {
        free(pixels);
        page->failed = true;
        logWarn("X360: TXTR page %d upload failed: 0x%08X\n", pageId, (unsigned)status);
        return -1;
    }

    xsdk_texture_upload(&page->texture, 0, pixels, (uint32_t)w * 4u);
    xsdk_gpu_invalidate(page->texture.address, page->texture.size_bytes);
    free(pixels);

    page->width = w;
    page->height = h;
    page->pot = ((w & (w - 1)) == 0) && ((h & (h - 1)) == 0);
    logInfo("X360: loaded TXTR page %d (%dx%d)\n", pageId, w, h);
    return pageId;
}

static bool x360ResolveSprite(X360Renderer *r, int32_t tpagIndex, TexturePageItem **outTpag, int32_t *outPageIndex) {
    DataWin *dw = r->base.dataWin;
    if (!dw || tpagIndex < 0 || (uint32_t)tpagIndex >= dw->tpag.count) return false;
    TexturePageItem *tpag = &dw->tpag.items[tpagIndex];
    const int32_t pageIndex = x360LoadPage(r, tpag->texturePageId);
    if (pageIndex < 0) return false;
    *outTpag = tpag;
    *outPageIndex = pageIndex;
    return true;
}

// ===[ Sprite and shape drawing ]===

static void x360DrawSprite(Renderer *renderer, int32_t tpagIndex, float x, float y,
    float originX, float originY, float xscale, float yscale, float angleDeg, uint32_t color, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveSprite(r, tpagIndex, &tpag, &pageIndex)) return;
    X360Page *page = x360PageAt(r, pageIndex);

    const float tw = (float)page->width;
    const float th = (float)page->height;
    const float u0 = (float)tpag->sourceX / tw;
    const float v0 = (float)tpag->sourceY / th;
    const float u1 = (float)(tpag->sourceX + tpag->sourceWidth) / tw;
    const float v1 = (float)(tpag->sourceY + tpag->sourceHeight) / th;

    const float lx0 = (float)tpag->targetX - originX;
    const float ly0 = (float)tpag->targetY - originY;
    const float lx1 = lx0 + (float)tpag->targetWidth;
    const float ly1 = ly0 + (float)tpag->targetHeight;

    Matrix4f transform;
    Matrix4f_setTransform2D(&transform, x, y, xscale, yscale, -angleDeg * ((float)M_PI / 180.0f));
    float x0, y0, x1, y1, x2, y2, x3, y3;
    Matrix4f_transformPoint(&transform, lx0, ly0, &x0, &y0);
    Matrix4f_transformPoint(&transform, lx1, ly0, &x1, &y1);
    Matrix4f_transformPoint(&transform, lx1, ly1, &x2, &y2);
    Matrix4f_transformPoint(&transform, lx0, ly1, &x3, &y3);

    x360EmitQuad(r, pageIndex, x0, y0, x1, y1, x2, y2, x3, y3, u0, v0, u1, v1,
        color, color, color, color, alpha);
}

static void x360DrawSpritePartColor(Renderer *renderer, int32_t tpagIndex,
    float srcOffX, float srcOffY, float srcW, float srcH, float x, float y,
    float xscale, float yscale, float angleDeg, float pivotX, float pivotY,
    uint32_t color1, uint32_t color2, uint32_t color3, uint32_t color4, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveSprite(r, tpagIndex, &tpag, &pageIndex)) return;
    X360Page *page = x360PageAt(r, pageIndex);

    const float tw = (float)page->width;
    const float th = (float)page->height;
    const float u0 = (float)(tpag->sourceX + srcOffX) / tw;
    const float v0 = (float)(tpag->sourceY + srcOffY) / th;
    const float u1 = (float)(tpag->sourceX + srcOffX + srcW) / tw;
    const float v1 = (float)(tpag->sourceY + srcOffY + srcH) / th;

    float x0, y0, x1, y1, x2, y2, x3, y3;
    if (angleDeg == 0.0f) {
        x0 = x; y0 = y;
        x1 = x + srcW * xscale; y1 = y;
        x2 = x + srcW * xscale; y2 = y + srcH * yscale;
        x3 = x; y3 = y + srcH * yscale;
    } else {
        const float angleRad = -angleDeg * ((float)M_PI / 180.0f);
        const float cosA = cosf(angleRad);
        const float sinA = sinf(angleRad);
        const float qx[4] = { x, x + srcW * xscale, x + srcW * xscale, x };
        const float qy[4] = { y, y, y + srcH * yscale, y + srcH * yscale };
        float cx[4], cy[4];
        for (int i = 0; i < 4; i++) {
            const float dx = qx[i] - pivotX;
            const float dy = qy[i] - pivotY;
            cx[i] = cosA * dx - sinA * dy + pivotX;
            cy[i] = sinA * dx + cosA * dy + pivotY;
        }
        x0 = cx[0]; y0 = cy[0]; x1 = cx[1]; y1 = cy[1];
        x2 = cx[2]; y2 = cy[2]; x3 = cx[3]; y3 = cy[3];
    }

    x360EmitQuad(r, pageIndex, x0, y0, x1, y1, x2, y2, x3, y3, u0, v0, u1, v1,
        color1, color2, color3, color4, alpha);
}

static void x360DrawSpritePart(Renderer *renderer, int32_t tpagIndex,
    float srcOffX, float srcOffY, float srcW, float srcH, float x, float y,
    float xscale, float yscale, float angleDeg, float pivotX, float pivotY, uint32_t color, float alpha)
{
    x360DrawSpritePartColor(renderer, tpagIndex, srcOffX, srcOffY, srcW, srcH, x, y,
        xscale, yscale, angleDeg, pivotX, pivotY, color, color, color, color, alpha);
}

static void x360DrawSpritePos(Renderer *renderer, int32_t tpagIndex,
    float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveSprite(r, tpagIndex, &tpag, &pageIndex)) return;
    X360Page *page = x360PageAt(r, pageIndex);

    const float tw = (float)page->width;
    const float th = (float)page->height;
    const float u0 = (float)tpag->sourceX / tw;
    const float v0 = (float)tpag->sourceY / th;
    const float u1 = (float)(tpag->sourceX + tpag->sourceWidth) / tw;
    const float v1 = (float)(tpag->sourceY + tpag->sourceHeight) / th;

    x360EmitQuad(r, pageIndex, x1, y1, x2, y2, x3, y3, x4, y4, u0, v0, u1, v1,
        0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, alpha);
}

// The white-texture quad used by every untextured shape.
static void x360EmitColoredQuad(X360Renderer *r,
    float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
    uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3, float alpha)
{
    x360EmitQuad(r, -1, x0, y0, x1, y1, x2, y2, x3, y3, 0.5f, 0.5f, 0.5f, 0.5f,
        c0, c1, c2, c3, alpha);
}

static void x360DrawRectangle(Renderer *renderer, float x1, float y1, float x2, float y2,
    uint32_t color, float alpha, bool outline)
{
    X360Renderer *r = (X360Renderer *)renderer;
    if (outline) {
        x360EmitColoredQuad(r, x1, y1, x2 + 1, y1, x2 + 1, y1 + 1, x1, y1 + 1, color, color, color, color, alpha);
        x360EmitColoredQuad(r, x1, y2, x2 + 1, y2, x2 + 1, y2 + 1, x1, y2 + 1, color, color, color, color, alpha);
        x360EmitColoredQuad(r, x1, y1 + 1, x1 + 1, y1 + 1, x1 + 1, y2, x1, y2, color, color, color, color, alpha);
        x360EmitColoredQuad(r, x2, y1 + 1, x2 + 1, y1 + 1, x2 + 1, y2, x2, y2, color, color, color, color, alpha);
    } else {
        x360EmitColoredQuad(r, x1, y1, x2 + 1, y1, x2 + 1, y2 + 1, x1, y2 + 1, color, color, color, color, alpha);
    }
}

static void x360DrawRectangleColor(Renderer *renderer, float x1, float y1, float x2, float y2,
    uint32_t color1, uint32_t color2, uint32_t color3, uint32_t color4, float alpha, bool outline)
{
    X360Renderer *r = (X360Renderer *)renderer;
    if (outline) {
        // Edges carry the colours of the corners they run between.
        const float mx = (x1 + x2) * 0.5f;
        const float my = (y1 + y2) * 0.5f;
        x360EmitColoredQuad(r, x1, y1, x2 + 1, y1, x2 + 1, y1 + 1, x1, y1 + 1, color1, color2, color2, color1, alpha);
        x360EmitColoredQuad(r, x1, y2, x2 + 1, y2, x2 + 1, y2 + 1, x1, y2 + 1, color4, color3, color3, color4, alpha);
        x360EmitColoredQuad(r, x1, y1 + 1, x1 + 1, y1 + 1, x1 + 1, y2, x1, y2, color1, color1, color4, color4, alpha);
        x360EmitColoredQuad(r, x2, y1 + 1, x2 + 1, y1 + 1, x2 + 1, y2, x2, y2, color2, color2, color3, color3, alpha);
        (void)mx; (void)my;
    } else {
        x360EmitColoredQuad(r, x1, y1, x2 + 1, y1, x2 + 1, y2 + 1, x1, y2 + 1, color1, color2, color3, color4, alpha);
    }
}

static void x360DrawLine(Renderer *renderer, float x1, float y1, float x2, float y2,
    float width, uint32_t color, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.0001f) return;
    const float halfW = width * 0.5f;
    const float px = (-dy / len) * halfW;
    const float py = (dx / len) * halfW;
    x360EmitColoredQuad(r, x1 + px, y1 + py, x1 - px, y1 - py, x2 - px, y2 - py, x2 + px, y2 + py,
        color, color, color, color, alpha);
}

static void x360DrawLineColor(Renderer *renderer, float x1, float y1, float x2, float y2,
    float width, uint32_t color1, uint32_t color2, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.0001f) return;
    const float halfW = width * 0.5f;
    const float px = (-dy / len) * halfW;
    const float py = (dx / len) * halfW;
    x360EmitColoredQuad(r, x1 + px, y1 + py, x1 - px, y1 - py, x2 - px, y2 - py, x2 + px, y2 + py,
        color1, color1, color2, color2, alpha);
}

static void x360DrawTriangle(Renderer *renderer, float x1, float y1, float x2, float y2, float x3, float y3,
    uint32_t color1, uint32_t color2, uint32_t color3, float alpha, bool outline)
{
    X360Renderer *r = (X360Renderer *)renderer;
    if (outline) {
        x360DrawLineColor(renderer, x1, y1, x2, y2, 1.0f, color1, color2, alpha);
        x360DrawLineColor(renderer, x2, y2, x3, y3, 1.0f, color2, color3, alpha);
        x360DrawLineColor(renderer, x3, y3, x1, y1, 1.0f, color3, color1, alpha);
        return;
    }

    // A triangle is not a quad, so it goes in as a triangle-list primitive.
    if (!r->frameActive || !r->shadersReady) return;
    x360FlushBatch(r);

    X360Vertex verts[3];
    const float z = r->base.drawDepth;
    x360SetVert(&verts[0], x1, y1, z, color1, alpha, 0.0f, 0.0f);
    x360SetVert(&verts[1], x2, y2, z, color2, alpha, 0.0f, 0.0f);
    x360SetVert(&verts[2], x3, y3, z, color3, alpha, 0.0f, 0.0f);
    const uint32_t address = x360ArenaAlloc(r, sizeof(verts));
    x360UploadVertices(r, address, verts, 3);

    x360SetMvp(r);
    x360ApplyAlphaTest(r);
    x360ApplySampler(r, true);
    x360ApplyBlend(r, false);
    x360ApplyRaster(r);
    x360ApplyDepth(r, false);
    xsdk_gpu_set_texture(X360_FRAG_SAMPLER_0_0, &r->whiteTexture, &r->samplerState);
    xsdk_gpu_set_vertices(0, address, (uint32_t)sizeof(verts));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 3);
}

// Tiles the sprite across the room, clipped to the visible world AABB when the projection is
// 2D affine (mirrors GLRenderer's drawTiled).
static void x360DrawTiled(X360Renderer *r, int32_t pageIndex,
    float gridX, float gridY, float tileW, float tileH, bool tileX, bool tileY,
    float roomW, float roomH, float quadOffX0, float quadW, float quadOffY0, float quadH,
    float u0, float v0, float u1, float v1, uint32_t color, float alpha)
{
    if (tileW <= 0.0f || tileH <= 0.0f) return;

    float startX, endX, startY, endY;
    if (tileX) {
        startX = fmodf(gridX, tileW);
        if (startX > 0.0f) startX -= tileW;
        endX = roomW;
    } else {
        startX = gridX;
        endX = startX + tileW;
    }
    if (tileY) {
        startY = fmodf(gridY, tileH);
        if (startY > 0.0f) startY -= tileH;
        endY = roomH;
    } else {
        startY = gridY;
        endY = startY + tileH;
    }

    const Matrix4f *projection = &r->base.gmlMatrices[MATRIX_WORLD_VIEW_PROJECTION];
    Matrix4f invProjection;
    if (Matrix4f_isAffine2D(projection) && Matrix4f_inverse(&invProjection, projection)) {
        static const float ndcCorners[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, 1.0f } };
        float visMinX = 0.0f, visMinY = 0.0f, visMaxX = 0.0f, visMaxY = 0.0f;
        for (int i = 0; i < 4; i++) {
            float wx, wy;
            Matrix4f_transformPoint(&invProjection, ndcCorners[i][0], ndcCorners[i][1], &wx, &wy);
            if (i == 0 || wx < visMinX) visMinX = wx;
            if (i == 0 || wx > visMaxX) visMaxX = wx;
            if (i == 0 || wy < visMinY) visMinY = wy;
            if (i == 0 || wy > visMaxY) visMaxY = wy;
        }
        if (tileX) {
            if (visMinX > startX) startX += floorf((visMinX - startX) / tileW) * tileW;
            if (visMaxX < endX) endX = visMaxX;
        }
        if (tileY) {
            if (visMinY > startY) startY += floorf((visMinY - startY) / tileH) * tileH;
            if (visMaxY < endY) endY = visMaxY;
        }
    }
    if (startX >= endX || startY >= endY) return;

    const int32_t tilesX = (int32_t)((endX - startX) / tileW) + 1;
    const int32_t tilesY = (int32_t)((endY - startY) / tileH) + 1;
    if (tilesX <= 0 || tilesY <= 0) return;

    for (int32_t iy = 0; iy < tilesY; iy++) {
        const float dy = startY + (float)iy * tileH;
        if (dy >= endY) break;
        const float y0 = dy + quadOffY0;
        const float y1 = y0 + quadH;
        for (int32_t ix = 0; ix < tilesX; ix++) {
            const float dx = startX + (float)ix * tileW;
            if (dx >= endX) break;
            const float x0 = dx + quadOffX0;
            const float x1 = x0 + quadW;
            x360EmitQuad(r, pageIndex, x0, y0, x1, y0, x1, y1, x0, y1, u0, v0, u1, v1,
                color, color, color, color, alpha);
        }
    }
}

static void x360DrawSpriteTiled(Renderer *renderer, int32_t tpagIndex,
    float originX, float originY, float x, float y, float xscale, float yscale,
    bool tileX, bool tileY, float roomW, float roomH, uint32_t color, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveSprite(r, tpagIndex, &tpag, &pageIndex)) return;
    X360Page *page = x360PageAt(r, pageIndex);

    const float axScale = fabsf(xscale);
    const float ayScale = fabsf(yscale);
    const float tileW = (float)tpag->boundingWidth * axScale;
    const float tileH = (float)tpag->boundingHeight * ayScale;

    const float tw = (float)page->width;
    const float th = (float)page->height;
    const float u0 = (float)tpag->sourceX / tw;
    const float v0 = (float)tpag->sourceY / th;
    const float u1 = (float)(tpag->sourceX + tpag->sourceWidth) / tw;
    const float v1 = (float)(tpag->sourceY + tpag->sourceHeight) / th;

    const float localX0 = (float)tpag->targetX - originX;
    const float localY0 = (float)tpag->targetY - originY;
    const float quadOffX0 = originX * axScale + xscale * localX0;
    const float quadOffY0 = originY * ayScale + yscale * localY0;
    const float quadW = xscale * (float)tpag->targetWidth;
    const float quadH = yscale * (float)tpag->targetHeight;

    x360DrawTiled(r, pageIndex, x - originX * axScale, y - originY * ayScale, tileW, tileH,
        tileX, tileY, roomW, roomH, quadOffX0, quadW, quadOffY0, quadH,
        u0, v0, u1, v1, color, alpha);
}

// ===[ Frame, views and GUI ]===

static void x360Init(Renderer *renderer, DataWin *dataWin) {
    X360Renderer *r = (X360Renderer *)renderer;
    renderer->dataWin = dataWin;

    r->boundSurface = -1;
    // The host framebuffer is 1280x720 (see x360_platform.h) and its depth sits before its colour,
    // so it takes twice the colour tiles. Until beginFrame knows the real size, keep surface
    // regions above those tiles.
    r->hostTileEnd = xsdk_gpu_target_tiles(1280, 720) * 2;

    Matrix4f world;
    Matrix4f_identity(&world);
    renderer->gmlMatrices[MATRIX_WORLD] = world;
    renderer->gmlMatrices[MATRIX_VIEW] = world;
    renderer->gmlMatrices[MATRIX_PROJECTION] = world;
    renderer->gmlMatrices[MATRIX_WORLD_VIEW] = world;
    renderer->gmlMatrices[MATRIX_WORLD_VIEW_PROJECTION] = world;

    r->batchVerts = (X360Vertex *)safeMalloc(X360_MAX_VERTICES * sizeof(X360Vertex));
    r->vertexArena = xsdk_gpu_alloc(X360_VERTEX_ARENA_BYTES);
    if (r->vertexArena == NULL) {
        logError("X360: failed to allocate the %u-byte vertex arena\n", (unsigned)X360_VERTEX_ARENA_BYTES);
        return;
    }
    r->vertexArenaAddress = xsdk_gpu_address(r->vertexArena);

    // The shaders: one pair for every draw, with the vertex layout x360.vert declares.
    NTSTATUS status = xsdk_shader_load(&r->vertShader, x360_vert.container, x360_vert.container_bytes);
    if (NT_SUCCESS(status)) {
        r->vertShaderReady = true;
        status = xsdk_shader_load(&r->fragShader, x360_frag.container, x360_frag.container_bytes);
    }
    if (NT_SUCCESS(status)) {
        r->fragShaderReady = true;
        static const XsdkVertexElement layout[] = {
            { .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT3, .offset_bytes = 0 },
            { .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = X360_COLOR_OFFSET },
            { .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = X360_UV_OFFSET },
        };
        status = xsdk_shader_set_vertex_layout(&r->vertShader, layout, 3,
            (const uint32_t[]){ (uint32_t)X360_VERTEX_STRIDE });
    }
    if (!NT_SUCCESS(status)) {
        logError("X360: shader setup failed: 0x%08X\n", (unsigned)status);
        return;
    }

    // A 1x1 white texture for untextured draws.
    status = xsdk_texture_create(&r->whiteTexture, XSDK_FORMAT_R8G8B8A8, 1, 1, 1, true);
    if (!NT_SUCCESS(status)) {
        logError("X360: white texture creation failed: 0x%08X\n", (unsigned)status);
        return;
    }
    r->whiteTextureReady = true;
    static const uint32_t white = 0xFFFFFFFFu;
    xsdk_texture_upload(&r->whiteTexture, 0, &white, 4);
    xsdk_gpu_invalidate(r->whiteTexture.address, r->whiteTexture.size_bytes);

    r->samplerFilter = 0xFFFFFFFFu; // force the first applySampler to build the state
    r->samplerWrap = 0xFFFFFFFFu;
    x360ApplySampler(r, true);

    r->shadersReady = true;
    logInfo("X360: native Xenos renderer initialized\n");
}

static void x360Destroy(Renderer *renderer) {
    X360Renderer *r = (X360Renderer *)renderer;
    VMBuiltins_resetD3D(renderer);

    // Free whatever init managed to create, even if it failed part-way (shadersReady is only set
    // once everything succeeded).
    if (r->uiFontReady) xsdk_texture_free(&r->uiFontTexture);
    if (r->whiteTextureReady) xsdk_texture_free(&r->whiteTexture);
    if (r->fragShaderReady) xsdk_shader_free(&r->fragShader);
    if (r->vertShaderReady) xsdk_shader_free(&r->vertShader);
    if (r->pages) {
        for (uint32_t i = 0; i < r->pageCount; i++)
            if (r->pages[i].loaded && !r->pages[i].failed)
                xsdk_texture_free(&r->pages[i].texture);
        free(r->pages);
    }
    if (r->vertexArena)
        xsdk_gpu_free(r->vertexArena);

    free(r->batchVerts);
    free(r->primVerts);
    if (r->surfaces) {
        for (uint32_t i = 0; i < r->surfaceCount; i++)
            if (r->surfaces[i].exists)
                x360ReleaseSurfaceStorage(r, &r->surfaces[i]);
        free(r->surfaces);
    }
    free(r);
}

static void x360BeginFrame(Renderer *renderer, int32_t gameW, int32_t gameH, int32_t windowW, int32_t windowH) {
    (void)gameW; (void)gameH;
    X360Renderer *r = (X360Renderer *)renderer;

    r->frameActive = false;
    r->batchVertexCount = 0;
    r->batchPageIndex = -1;
    r->vertexArenaOffset = 0;
    r->guiActive = false;
    // A new frame always starts on the host framebuffer.
    r->boundSurface = -1;

    int32_t width = windowW;
    int32_t height = windowH;
    if (width <= 0 || height <= 0) {
        width = 1280;
        height = 720;
        platformGetWindowSize(&width, &height);
    }

    X360_setResolveClear(X360_EDRAM_CLEAR_ARGB);
    if (!X360_presentBegin())
        return;

    // Resolve width must be a multiple of 32; the 720p present path uses 1280x720.
    xsdk_gpu_set_target((uint32_t)width, (uint32_t)height);
    xsdk_gpu_set_resolve_clears(true, true);
    xsdk_gpu_set_depth_clear(1.0f, 0);
    xsdk_gpu_set_viewport(0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f);
    xsdk_gpu_set_scissor(0, 0, (uint32_t)width, (uint32_t)height);
    // The host framebuffer's depth and colour tiles; surface regions are allocated above them.
    r->hostTileEnd = xsdk_gpu_target_tiles((uint32_t)width, (uint32_t)height) * 2;

    // The previous frame's resolve dropped the shaders and texture slot 0; load the pair for
    // this frame (every draw after shares it, and a flush only updates constants).
    if (r->shadersReady)
        x360LoadShaders(r);
    renderer->CPortX = 0;
    renderer->CPortY = 0;
    renderer->CPortW = width;
    renderer->CPortH = height;

    r->frameW = width;
    r->frameH = height;
    r->frameActive = true;
}

static void x360EndFrameInit(MAYBE_UNUSED Renderer *renderer) {}

static void x360EndFrameEnd(Renderer *renderer) {
    // A surface left bound by a room-pass surface_set_target would make the frame-end resolve write
    // the wrong region; put the host framebuffer back. (Well-behaved GML resets its target.)
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->boundSurface >= 0) x360BindHostTarget(r);
    // Resolve/present happens in platformSwapBuffers() after GUI drawing.
}

static void x360BeginView(Renderer *renderer, MAYBE_UNUSED int32_t viewX, MAYBE_UNUSED int32_t viewY,
    MAYBE_UNUSED int32_t viewW, MAYBE_UNUSED int32_t viewH,
    int32_t portX, int32_t portY, int32_t portW, int32_t portH, MAYBE_UNUSED float viewAngle)
{
    X360Renderer *r = (X360Renderer *)renderer;
    x360FlushBatch(r);

    // The Xenos viewport is top-down, as D3D's is, and GLCommon_beginView only converts for
    // GL, so the port rectangle is used as given.
    xsdk_gpu_set_viewport((float)portX, (float)portY, (float)portW, (float)portH, 0.0f, 1.0f);
    xsdk_gpu_set_scissor((uint32_t)portX, (uint32_t)portY, (uint32_t)portW, (uint32_t)portH);
    renderer->CPortX = portX;
    renderer->CPortY = portY;
    renderer->CPortW = portW;
    renderer->CPortH = portH;

    int32_t viewCurrent = 0;
    if (renderer->runner != NULL && renderer->runner->viewsEnabled)
        viewCurrent = renderer->runner->viewCurrent;
    RuntimeView *view = &renderer->runner->views[viewCurrent];
    renderer->cameraCurrent = view->cameraId;
    GMLCamera *camera = Runner_getCameraById(renderer->runner, renderer->cameraCurrent);
    x360ApplyProjection(renderer, &camera->viewMatrix, &camera->projectionMatrix);
    VMBuiltins_applyD3DDefaultView(renderer, (float)viewX, (float)viewY, (float)viewW, (float)viewH, viewAngle);
}

static void x360EndView(Renderer *renderer) {
    x360FlushBatch((X360Renderer *)renderer);
}

static void x360ApplyProjection(Renderer *renderer, const Matrix4f *viewMatrix, const Matrix4f *projectionMatrix) {
    // Flush first so pending quads draw under the projection they were issued with.
    x360FlushBatch((X360Renderer *)renderer);
    Renderer_applyProjection(renderer, viewMatrix, projectionMatrix);
}

static void x360BeginGUI(Renderer *renderer, int32_t guiW, int32_t guiH,
    int32_t portX, int32_t portY, int32_t portW, int32_t portH, MAYBE_UNUSED int32_t targetSurfaceId)
{
    X360Renderer *r = (X360Renderer *)renderer;

    // Every GUI pass on this port targets the host framebuffer (the application surface is the
    // screen), so a surface left bound by a room pass must not receive the GUI.
    if (r->boundSurface >= 0) x360BindHostTarget(r);

    if (!r->guiActive) {
        r->savedDepthTest = r->depthTest;
        r->savedDepthWrite = r->depthWrite;
        r->savedCull = r->cull;
        r->savedGuiWorld = renderer->gmlMatrices[MATRIX_WORLD];
        r->guiActive = true;
    }

    r->depthTest = false;
    r->depthWrite = false;
    r->cull = false;
    x360FlushBatch(r);

    Matrix4f identity;
    Matrix4f_identity(&identity);
    renderer->gmlMatrices[MATRIX_WORLD] = identity;

    xsdk_gpu_set_viewport((float)portX, (float)portY, (float)portW, (float)portH, 0.0f, 1.0f);
    xsdk_gpu_set_scissor((uint32_t)portX, (uint32_t)portY, (uint32_t)portW, (uint32_t)portH);
    renderer->CPortX = portX;
    renderer->CPortY = portY;
    renderer->CPortW = portW;
    renderer->CPortH = portH;

    // The GUI camera is an orthographic projection over the game's GUI size, centred on the
    // origin and looking down +z (mirrors GLCommon_setGuiProjection, without the GL-only
    // clip-Y flip the Xenos does not need).
    renderer->cameraCurrent = GUI_CAMERA;
    GMLCamera *camera = &renderer->runner->guiCamera;
    camera->allocated = true;
    camera->viewX = 0.0; camera->viewY = 0.0;
    camera->viewWidth = guiW; camera->viewHeight = guiH;
    camera->borderX = 0; camera->borderY = 0;
    camera->speedX = 0; camera->speedY = 0;
    camera->objectId = -1;
    camera->viewAngle = 0;

    Matrix4f_Orthographic(&camera->projectionMatrix, (float)guiW, (float)guiH, 32000.0f, 0.0f);
    const float cx = (float)guiW * 0.5f;
    const float cy = (float)guiH * 0.5f;
    Matrix4f_identity(&camera->viewMatrix);
    Matrix4f_LookAt(&camera->viewMatrix, cx, cy, -16000.0f, cx, cy, 16000.0f, 0.0f, 1.0f, 0.0f);

    x360ApplyProjection(renderer, &camera->viewMatrix, &camera->projectionMatrix);
}

static void x360SetGuiProjection(Renderer *renderer, int32_t guiW, int32_t guiH,
    MAYBE_UNUSED int32_t portW, MAYBE_UNUSED int32_t portH, MAYBE_UNUSED bool renderingToUserSurface)
{
    X360Renderer *r = (X360Renderer *)renderer;
    x360FlushBatch(r);

    GMLCamera *camera = &renderer->runner->guiCamera;
    Matrix4f_Orthographic(&camera->projectionMatrix, (float)guiW, (float)guiH, 32000.0f, 0.0f);
    x360ApplyProjection(renderer, &camera->viewMatrix, &camera->projectionMatrix);
}

static void x360EndGUI(Renderer *renderer) {
    X360Renderer *r = (X360Renderer *)renderer;
    x360FlushBatch(r);
    renderer->gmlMatrices[MATRIX_WORLD] = r->savedGuiWorld;
    r->depthTest = r->savedDepthTest;
    r->depthWrite = r->savedDepthWrite;
    r->cull = r->savedCull;
    r->guiActive = false;
}

// ===[ Unsupported features ]===
//
// Anything the Xenos renderer does not implement warns once, so a title that uses it shows up in
// the log instead of silently drawing nothing. The flag lives at the call site.

static void x360WarnOnce(bool *flag, const char *feature) {
    if (*flag) return;
    *flag = true;
    logWarn("X360: %s is not implemented yet\n", feature);
}

// ===[ Text ]===
//
// The text path mirrors GLRenderer's drawText: it walks the font's glyphs, honours halign/valign,
// per-line width, kerning, gradient colours and the font's own scale, and emits one textured quad
// per glyph through the same batch as every other draw. The only Xenos-specific part is that a
// glyph's texture is addressed as a page index (a data.win TXTR page, a sprite-font glyph's own
// page, or the UI font's pseudo page) rather than a GL texture id.

// Builds the default UI font atlas and its synthetic Font/tpag pair the first time it is needed.
static bool x360EnsureUiFont(X360Renderer *r) {
    if (r->uiFontReady) return true;
    if (r->uiFontTried) return false;
    r->uiFontTried = true;

    const NTSTATUS status = xsdk_texture_create(
        &r->uiFontTexture, XSDK_FORMAT_R8G8B8A8, DEFAULTFONT_ATLAS_W, DEFAULTFONT_ATLAS_H, 1, true);
    if (!NT_SUCCESS(status)) {
        logWarn("X360: default UI font atlas creation failed: 0x%08X\n", (unsigned)status);
        return false;
    }

    uint8_t *rgba = (uint8_t *)safeMalloc(DEFAULT_FONT_RGBA_BYTES);
    if (rgba == NULL) {
        xsdk_texture_free(&r->uiFontTexture);
        logWarn("X360: default UI font atlas buffer allocation failed\n");
        return false;
    }
    DefaultFont_writeRGBA(rgba);
    xsdk_texture_upload(&r->uiFontTexture, 0, rgba, DEFAULTFONT_ATLAS_W * 4u);
    xsdk_gpu_invalidate(r->uiFontTexture.address, r->uiFontTexture.size_bytes);
    free(rgba);

    DefaultFont_initialize(&r->uiFont, r->uiFontGlyphs, DEFAULT_FONT_UI);
    memset(&r->uiFontTpag, 0, sizeof(r->uiFontTpag));
    r->uiFontTpag.present = true;
    r->uiFontTpag.sourceWidth = DEFAULTFONT_ATLAS_W;
    r->uiFontTpag.sourceHeight = DEFAULTFONT_ATLAS_H;
    r->uiFontTpag.targetWidth = DEFAULTFONT_ATLAS_W;
    r->uiFontTpag.targetHeight = DEFAULTFONT_ATLAS_H;
    r->uiFontTpag.texturePageId = -1;

    r->uiFontReady = true;
    logInfo("X360: default UI font atlas ready (%dx%d)\n", DEFAULTFONT_ATLAS_W, DEFAULTFONT_ATLAS_H);
    return true;
}

// Resolved font state shared by every glyph of one drawText call.
typedef struct {
    Font *font;
    TexturePageItem *fontTpag; // single TPAG for regular fonts (nullptr for sprite fonts)
    int32_t pageIndex;         // the page a regular font's glyphs live on (X360_PAGE_UI_FONT for the UI font)
    int32_t texW, texH;
    Sprite *spriteFontSprite;  // source sprite for sprite fonts (nullptr for regular fonts)
} X360FontState;

// Resolves a font to its texture state. Returns false if the font cannot be drawn.
static bool x360ResolveFontState(X360Renderer *r, DataWin *dw, Font *font, X360FontState *state) {
    state->font = font;
    state->fontTpag = NULL;
    state->pageIndex = -1;
    state->texW = 0;
    state->texH = 0;
    state->spriteFontSprite = NULL;

    if (DefaultFont_isDefault(font)) {
        if (!x360EnsureUiFont(r)) return false;
        state->fontTpag = &r->uiFontTpag;
        state->pageIndex = X360_PAGE_UI_FONT;
        state->texW = DEFAULTFONT_ATLAS_W;
        state->texH = DEFAULTFONT_ATLAS_H;
        return true;
    }

    if (!font->isSpriteFont) {
        const int32_t fontTpagIndex = font->tpagIndex;
        if (fontTpagIndex < 0 || (uint32_t)fontTpagIndex >= dw->tpag.count) return false;
        state->fontTpag = &dw->tpag.items[fontTpagIndex];
        const int32_t pageIndex = x360LoadPage(r, state->fontTpag->texturePageId);
        if (pageIndex < 0) return false;
        X360Page *page = x360PageAt(r, pageIndex);
        if (page == NULL) return false;
        state->pageIndex = pageIndex;
        state->texW = page->width;
        state->texH = page->height;
    } else if (font->spriteIndex >= 0 && dw->sprt.count > (uint32_t)font->spriteIndex) {
        state->spriteFontSprite = &dw->sprt.sprites[font->spriteIndex];
    }
    return true;
}

// Resolves one glyph's page, UVs and local position. Returns false if the glyph cannot be drawn.
static bool x360ResolveGlyph(X360Renderer *r, DataWin *dw, X360FontState *state, FontGlyph *glyph,
    float cursorX, float cursorY, int32_t *outPageIndex, float *outU0, float *outV0, float *outU1,
    float *outV1, float *outLocalX0, float *outLocalY0)
{
    Font *font = state->font;
    if (font->isSpriteFont && state->spriteFontSprite != NULL) {
        Sprite *sprite = state->spriteFontSprite;
        const int32_t glyphIndex = (int32_t)(glyph - font->glyphs);
        if (glyphIndex < 0 || glyphIndex >= (int32_t)sprite->textureCount) return false;

        const int32_t tpagIdx = sprite->tpagIndices[glyphIndex];
        if (tpagIdx < 0 || (uint32_t)tpagIdx >= dw->tpag.count) return false;
        TexturePageItem *glyphTpag = &dw->tpag.items[tpagIdx];
        const int32_t pageIndex = x360LoadPage(r, glyphTpag->texturePageId);
        if (pageIndex < 0) return false;
        X360Page *page = x360PageAt(r, pageIndex);
        if (page == NULL || page->width <= 0 || page->height <= 0) return false;

        const float tw = (float)page->width;
        const float th = (float)page->height;
        *outPageIndex = pageIndex;
        *outU0 = (float)glyphTpag->sourceX / tw;
        *outV0 = (float)glyphTpag->sourceY / th;
        *outU1 = (float)(glyphTpag->sourceX + glyphTpag->sourceWidth) / tw;
        *outV1 = (float)(glyphTpag->sourceY + glyphTpag->sourceHeight) / th;

        // Sprite-font glyphs sit at the cell offset. GM 2023.2+ subtracts the sprite origin,
        // pre-2023.2 it cancels (see GameMaker-HTML5 commit a7c5b90).
        *outLocalX0 = cursorX + (float)glyph->offset;
        *outLocalY0 = cursorY + (float)(int32_t)glyphTpag->targetY - (float)font->spriteOriginYAdjust;
    } else {
        *outPageIndex = state->pageIndex;
        *outU0 = (float)(state->fontTpag->sourceX + glyph->sourceX) / (float)state->texW;
        *outV0 = (float)(state->fontTpag->sourceY + glyph->sourceY) / (float)state->texH;
        *outU1 = (float)(state->fontTpag->sourceX + glyph->sourceX + glyph->sourceWidth) / (float)state->texW;
        *outV1 = (float)(state->fontTpag->sourceY + glyph->sourceY + glyph->sourceHeight) / (float)state->texH;

        *outLocalX0 = cursorX + glyph->offset;
        *outLocalY0 = cursorY + DefaultFont_glyphYOffset(font, glyph->character);
    }
    return true;
}

// The shared body of drawText/drawTextColor/drawTextUI.
static void x360DrawTextInternal(Renderer *renderer, const char *text, float x, float y,
    float xscale, float yscale, float angleDeg, uint32_t _c1, uint32_t _c2, uint32_t _c3, uint32_t _c4,
    float alpha, float lineSeparation, bool useUiFont)
{
    if (text == NULL) return;
    X360Renderer *r = (X360Renderer *)renderer;
    DataWin *dw = renderer->dataWin;

    Font *font = NULL;
    if (useUiFont) {
        if (!x360EnsureUiFont(r)) return;
        font = &r->uiFont;
    } else {
        const int32_t fontIndex = renderer->drawFont;
        if (dw != NULL && fontIndex >= 0 && dw->font.count > (uint32_t)fontIndex) {
            font = &dw->font.fonts[fontIndex];
        } else {
            // No font was set (or it is out of range): fall back to the embedded default, which
            // the shared code makes the renderer's current font so measurements agree.
            const int32_t defaultFontIndex = DefaultFont_ensureLoaded(dw);
            if (defaultFontIndex >= 0 && dw != NULL && dw->font.count > (uint32_t)defaultFontIndex) {
                renderer->drawFont = defaultFontIndex;
                font = &dw->font.fonts[defaultFontIndex];
            }
        }
    }
    if (font == NULL) return;

    X360FontState fontState;
    if (!x360ResolveFontState(r, dw, font, &fontState)) return;

    const int32_t textLen = (int32_t)strlen(text);
    if (textLen == 0) return;

    const int32_t lineCount = TextUtils_countLines(text, textLen);
    const float lineStride = (0.0f > lineSeparation)
        ? TextUtils_lineStride(font)
        : (lineSeparation / (font->scaleY != 0.0f ? font->scaleY : 1.0f));

    // Vertical alignment offset.
    const float totalHeight = (float)lineCount * lineStride;
    float valignOffset = 0.0f;
    if (renderer->drawValign == 1) valignOffset = -totalHeight / 2.0f;
    else if (renderer->drawValign == 2) valignOffset = -totalHeight;

    const float angleRad = -angleDeg * ((float)M_PI / 180.0f);
    Matrix4f transform;
    Matrix4f_setTransform2D(&transform, x, y, xscale * font->scaleX, yscale * font->scaleY, angleRad);

    // HTML5 subtracts ascenderOffset from the per-line y offset.
    float cursorY = valignOffset - (float)font->ascenderOffset;
    int32_t lineStart = 0;

    uint32_t c1 = _c1, c2 = _c2, c3 = _c3, c4 = _c4;
    const bool needsLerpingOnTheFly = c1 != c2 || c2 != c3 || c3 != c4;

    for (int32_t lineIdx = 0; lineIdx < lineCount; lineIdx++) {
        int32_t lineEnd = lineStart;
        while (textLen > lineEnd && !TextUtils_isNewlineChar(text[lineEnd])) lineEnd++;
        const int32_t lineLen = lineEnd - lineStart;

        const float lineWidth = TextUtils_measureLineWidth(font, text + lineStart, lineLen);
        float halignOffset = 0.0f;
        if (renderer->drawHalign == 1) halignOffset = -lineWidth / 2.0f;
        else if (renderer->drawHalign == 2) halignOffset = -lineWidth;

        float cursorX = halignOffset;
        float gradientX = 0.0f;

        int32_t pos = 0;
        uint16_t ch = 0;
        bool hasCh = false;
        if (lineLen > pos) {
            ch = TextUtils_decodeUtf8(text + lineStart, lineLen, &pos);
            hasCh = true;
        }

        while (hasCh) {
            FontGlyph *glyph = TextUtils_findGlyph(font, ch);

            uint16_t nextCh = 0;
            const bool hasNext = lineLen > pos;
            if (hasNext) nextCh = TextUtils_decodeUtf8(text + lineStart, lineLen, &pos);

            if (glyph != NULL) {
                const float advance = (float)glyph->shift;
                const float leftFrac = (lineWidth > 0.0f) ? (gradientX / lineWidth) : 0.0f;
                const float rightFrac = (lineWidth > 0.0f) ? ((gradientX + advance) / lineWidth) : 1.0f;
                if (needsLerpingOnTheFly) {
                    c1 = (uint32_t)Color_lerp((int32_t)_c1, (int32_t)_c2, leftFrac);
                    c2 = (uint32_t)Color_lerp((int32_t)_c1, (int32_t)_c2, rightFrac);
                    c3 = (uint32_t)Color_lerp((int32_t)_c4, (int32_t)_c3, rightFrac);
                    c4 = (uint32_t)Color_lerp((int32_t)_c4, (int32_t)_c3, leftFrac);
                }

                bool drewSuccessfully = false;
                if (ch == ' ') {
                    drewSuccessfully = true;
                } else if (glyph->sourceWidth != 0 && glyph->sourceHeight != 0) {
                    int32_t glyphPage;
                    float u0, v0, u1, v1, localX0, localY0;
                    if (x360ResolveGlyph(r, dw, &fontState, glyph, cursorX, cursorY, &glyphPage,
                            &u0, &v0, &u1, &v1, &localX0, &localY0)) {
                        const float localX1 = localX0 + (float)glyph->sourceWidth;
                        const float localY1 = localY0 + (float)glyph->sourceHeight;
                        float x0, y0, x1, y1, x2, y2, x3, y3;
                        Matrix4f_transformPoint(&transform, localX0, localY0, &x0, &y0);
                        Matrix4f_transformPoint(&transform, localX1, localY0, &x1, &y1);
                        Matrix4f_transformPoint(&transform, localX1, localY1, &x2, &y2);
                        Matrix4f_transformPoint(&transform, localX0, localY1, &x3, &y3);
                        x360EmitQuad(r, glyphPage, x0, y0, x1, y1, x2, y2, x3, y3, u0, v0, u1, v1,
                            c1, c2, c3, c4, alpha);
                        drewSuccessfully = true;
                    }
                }

                cursorX += glyph->shift;
                gradientX += glyph->shift;
                if (drewSuccessfully && hasNext) {
                    const float kern = TextUtils_getKerningOffset(glyph, nextCh);
                    cursorX += kern;
                    gradientX += kern;
                }
            }

            ch = nextCh;
            hasCh = hasNext;
        }

        cursorY += lineStride;
        if (textLen > lineEnd) lineStart = TextUtils_skipNewline(text, lineEnd, textLen);
        else lineStart = lineEnd;
    }
}

static void x360DrawText(Renderer *renderer, const char *text, float x, float y,
    float xscale, float yscale, float angleDeg, float lineSeparation)
{
    const uint32_t color = renderer->drawColor;
    x360DrawTextInternal(renderer, text, x, y, xscale, yscale, angleDeg,
        color, color, color, color, renderer->drawAlpha, lineSeparation, false);
}

static void x360DrawTextColor(Renderer *renderer, const char *text, float x, float y,
    float xscale, float yscale, float angleDeg, int32_t c1, int32_t c2, int32_t c3, int32_t c4,
    float alpha, float lineSeparation)
{
    x360DrawTextInternal(renderer, text, x, y, xscale, yscale, angleDeg,
        (uint32_t)c1, (uint32_t)c2, (uint32_t)c3, (uint32_t)c4, alpha, lineSeparation, false);
}

static void x360DrawTextUI(Renderer *renderer, const char *text, float x, float y,
    float xscale, float yscale, float angleDeg, int32_t c1, int32_t c2, int32_t c3, int32_t c4,
    float alpha, float lineSeparation)
{
    x360DrawTextInternal(renderer, text, x, y, xscale, yscale, angleDeg,
        (uint32_t)c1, (uint32_t)c2, (uint32_t)c3, (uint32_t)c4, alpha, lineSeparation, true);
}

// ===[ Clear and flush ]===

static void x360Flush(Renderer *renderer) {
    x360FlushBatch((X360Renderer *)renderer);
}

// A full-target clip-space quad, drawn with an identity transform so it covers the target whatever
// the current view projection is. Blending and depth testing are forced off. Used to clear the
// screen and to clear a freshly bound surface's eDRAM region.
static void x360DrawFullTargetQuad(X360Renderer *r, uint32_t color, float alpha) {
    if (!r->frameActive || !r->shadersReady) return;

    const float ca = x360Clamp01(alpha);
    X360Vertex verts[6];
    x360SetVert(&verts[0], -1.0f, -1.0f, 0.0f, color, ca, 0.0f, 0.0f);
    x360SetVert(&verts[1], 1.0f, -1.0f, 0.0f, color, ca, 1.0f, 0.0f);
    x360SetVert(&verts[2], 1.0f, 1.0f, 0.0f, color, ca, 1.0f, 1.0f);
    x360SetVert(&verts[3], -1.0f, 1.0f, 0.0f, color, ca, 0.0f, 1.0f);
    verts[4] = verts[0];
    verts[5] = verts[2];

    const uint32_t address = x360ArenaAlloc(r, sizeof(verts));
    x360UploadVertices(r, address, verts, 6);

    Matrix4f identity;
    Matrix4f_identity(&identity);

    xsdk_gpu_set_vertex_constants(X360_VERT_PUSH, identity.m, X360_VERT_PUSH_REGISTERS);
    const float noAlphaTest[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    xsdk_gpu_set_pixel_constants(X360_FRAG_PUSH, noAlphaTest, X360_FRAG_PUSH_REGISTERS);
    x360ApplySampler(r, true);
    xsdk_gpu_set_texture(X360_FRAG_SAMPLER_0_0, &r->whiteTexture, &r->samplerState);
    x360ApplyBlend(r, true);
    x360ApplyRaster(r);
    x360ApplyDepth(r, true);
    xsdk_gpu_set_vertices(0, address, (uint32_t)sizeof(verts));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 6);
}

static void x360ClearScreen(Renderer *renderer, uint32_t color, float alpha) {
    X360Renderer *r = (X360Renderer *)renderer;

    // The frame-end resolve clears eDRAM to this colour, preparing the next frame.
    X360_setResolveClear(x360PackArgb(color, alpha));
    if (!r->frameActive || !r->shadersReady) return;

    x360FlushBatch(r);
    x360DrawFullTargetQuad(r, color, alpha);
}

// ===[ Surfaces ]===
//
// A surface is a tiled texture plus a region of eDRAM to draw into. The region is a run of eDRAM
// tiles above the host framebuffer's, so drawing to a surface never disturbs the frame on screen:
// binding a surface moves the target to its region, and resetting resolves that region into the
// surface's texture and makes the host framebuffer the target again.
//
// The region is not cleared by that resolve - a GML surface keeps its contents across
// surface_set_target/surface_reset_target - so it is cleared once, to transparent black, the first
// time it is bound. Depth is shared with the host framebuffer (eDRAM is not big enough for a depth
// buffer per surface); a surface drawn with depth testing on tests against the host's depth, which
// a 2D title does not do.

static X360Surface *x360SurfaceAt(X360Renderer *r, int32_t surfaceID) {
    if (surfaceID < 0 || (uint32_t)surfaceID >= r->surfaceCount) return NULL;
    X360Surface *s = &r->surfaces[surfaceID];
    return s->exists ? s : NULL;
}

// The pseudo page index a surface is sampled through (see x360BatchTexture).
static int32_t x360SurfacePageIndex(int32_t surfaceID) {
    return X360_PAGE_SURFACE_BASE - surfaceID;
}

static void x360EnsureSurfaceCapacity(X360Renderer *r, uint32_t needed) {
    if (needed <= r->surfaceCapacity) return;
    uint32_t newCap = r->surfaceCapacity ? r->surfaceCapacity * 2 : 8;
    while (newCap < needed) newCap *= 2;
    r->surfaces = (X360Surface *)safeRealloc(r->surfaces, newCap * sizeof(X360Surface));
    memset(&r->surfaces[r->surfaceCapacity], 0, (newCap - r->surfaceCapacity) * sizeof(X360Surface));
    r->surfaceCapacity = newCap;
}

// Allocates `count` consecutive eDRAM tiles from above the host framebuffer, or returns
// XSDK_EDRAM_TILES when no run that long is free.
static uint32_t x360AllocTiles(X360Renderer *r, uint32_t count) {
    if (count == 0 || count > XSDK_EDRAM_TILES) return XSDK_EDRAM_TILES;
    uint32_t start = 0;
    uint32_t run = 0;
    for (uint32_t tile = r->hostTileEnd; tile < XSDK_EDRAM_TILES; tile++) {
        const bool used = ((r->surfaceTileBits[tile >> 3] >> (tile & 7)) & 1u) != 0;
        if (used) { run = 0; continue; }
        if (run == 0) start = tile;
        run++;
        if (run == count) {
            for (uint32_t t = start; t < start + count; t++)
                r->surfaceTileBits[t >> 3] |= (uint8_t)(1u << (t & 7));
            return start;
        }
    }
    return XSDK_EDRAM_TILES;
}

static void x360FreeTiles(X360Renderer *r, uint32_t start, uint32_t count) {
    for (uint32_t t = start; t < start + count && t < XSDK_EDRAM_TILES; t++)
        r->surfaceTileBits[t >> 3] &= (uint8_t)~(1u << (t & 7));
}

// Creates (or, after a release, recreates) a surface's texture and eDRAM region.
static void x360InitSurfaceStorage(X360Renderer *r, X360Surface *s) {
    // A resolve works in whole 8x8 blocks and the target is laid out in 80x16 tiles, so round both
    // sides up to a multiple of 32. Sampling divides by the padded size, so the padding is hidden.
    s->targetWidth = (uint32_t)((s->width + 31) & ~31);
    s->targetHeight = (uint32_t)((s->height + 31) & ~31);
    if (s->targetWidth == 0) s->targetWidth = 32;
    if (s->targetHeight == 0) s->targetHeight = 32;
    s->pot = ((s->targetWidth & (s->targetWidth - 1)) == 0) && ((s->targetHeight & (s->targetHeight - 1)) == 0);

    const NTSTATUS status = xsdk_texture_create(
        &s->texture, XSDK_FORMAT_R8G8B8A8, s->targetWidth, s->targetHeight, 1, true);
    s->textureReady = NT_SUCCESS(status);
    if (!s->textureReady)
        logWarn("X360: surface texture %ux%u creation failed: 0x%08X\n",
            (unsigned)s->targetWidth, (unsigned)s->targetHeight, (unsigned)status);

    const uint32_t tiles = xsdk_gpu_target_tiles(s->targetWidth, s->targetHeight);
    const uint32_t tile = x360AllocTiles(r, tiles);
    if (tile == XSDK_EDRAM_TILES) {
        s->hasRegion = false;
        s->colorTile = 0;
        s->tiles = 0;
        logWarn("X360: no eDRAM region left for a %dx%d surface (%u tiles); it can be sampled, read "
            "and written but not drawn into\n", s->width, s->height, (unsigned)tiles);
    } else {
        s->hasRegion = true;
        s->colorTile = tile;
        s->tiles = tiles;
    }
    s->regionCleared = false;
}

static void x360ReleaseSurfaceStorage(X360Renderer *r, X360Surface *s) {
    if (s->textureReady) {
        xsdk_texture_free(&s->texture);
        s->textureReady = false;
    }
    if (s->hasRegion) {
        x360FreeTiles(r, s->colorTile, s->tiles);
        s->hasRegion = false;
    }
    s->regionCleared = false;
}

// Restores the viewport and scissor to the current pass's port, which a target switch clobbers.
static void x360ReapplyPort(X360Renderer *r) {
    Renderer *renderer = (Renderer *)r;
    xsdk_gpu_set_viewport((float)renderer->CPortX, (float)renderer->CPortY,
        (float)renderer->CPortW, (float)renderer->CPortH, 0.0f, 1.0f);
    xsdk_gpu_set_scissor((uint32_t)renderer->CPortX, (uint32_t)renderer->CPortY,
        (uint32_t)renderer->CPortW, (uint32_t)renderer->CPortH);
}

// Resolves the bound surface's region into its texture and leaves no surface bound. The resolve
// drops the shaders and texture slot 0 and undoes the target, so the caller must set them again
// before drawing.
static void x360ResolveBoundSurface(X360Renderer *r) {
    if (r->boundSurface < 0) return;
    X360Surface *s = x360SurfaceAt(r, r->boundSurface);
    r->boundSurface = -1;
    if (s == NULL || !s->hasRegion || !s->textureReady) return;
    if (!r->frameActive || !r->shadersReady) return;

    // Clear neither colour (the surface keeps its contents) nor depth (it is the host's).
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    xsdk_gpu_set_resolve_clears(false, false);
    xsdk_gpu_resolve_target(0, &s->texture, zero);
    xsdk_gpu_set_resolve_clears(true, true);
}

// Makes the host framebuffer the target again, resolving any bound surface first.
static void x360BindHostTarget(X360Renderer *r) {
    x360FlushBatch(r);
    if (r->boundSurface < 0) return;
    x360ResolveBoundSurface(r);
    if (!r->frameActive || !r->shadersReady) return;
    xsdk_gpu_set_target((uint32_t)r->frameW, (uint32_t)r->frameH);
    xsdk_gpu_set_depth_clear(1.0f, 0);
    x360LoadShaders(r);
    x360ReapplyPort(r);
}

// Binds a user surface as the target, resolving whatever was bound before it.
static bool x360BindSurfaceTarget(X360Renderer *r, int32_t surfaceID, X360Surface *s) {
    if (r->boundSurface == surfaceID) return true;
    x360FlushBatch(r);
    if (r->boundSurface >= 0) x360ResolveBoundSurface(r);

    r->boundSurface = surfaceID;
    if (!r->frameActive || !r->shadersReady) return true;

    // Colour from the surface's region, depth from the host framebuffer's (shared; see above).
    xsdk_gpu_set_target_at(s->targetWidth, s->targetHeight, s->colorTile, 0);
    x360LoadShaders(r);

    if (!s->regionCleared) {
        x360DrawFullTargetQuad(r, 0x000000, 0.0f);
        s->regionCleared = true;
    }

    // A surface's own projection: an orthographic view over it with (0,0) at its top-left, as
    // GLRenderer sets up its surface camera.
    Renderer *renderer = (Renderer *)r;
    renderer->cameraCurrent = SURFACE_CAMERA;
    GMLCamera *camera = &renderer->runner->surfaceCamera;
    camera->allocated = true;
    camera->viewX = 0.0; camera->viewY = 0.0;
    camera->viewWidth = s->width; camera->viewHeight = s->height;
    camera->borderX = 0; camera->borderY = 0;
    camera->speedX = 0; camera->speedY = 0;
    camera->objectId = -1;
    camera->viewAngle = 0;
    Matrix4f_Orthographic(&camera->projectionMatrix, (float)s->width, (float)s->height, 32000.0f, 0.0f);
    const float cx = (float)s->width * 0.5f;
    const float cy = (float)s->height * 0.5f;
    Matrix4f_identity(&camera->viewMatrix);
    Matrix4f_LookAt(&camera->viewMatrix, cx, cy, -16000.0f, cx, cy, 16000.0f, 0.0f, 1.0f, 0.0f);
    x360ApplyProjection(renderer, &camera->viewMatrix, &camera->projectionMatrix);

    xsdk_gpu_set_viewport(0.0f, 0.0f, (float)s->targetWidth, (float)s->targetHeight, 0.0f, 1.0f);
    xsdk_gpu_set_scissor(0, 0, s->targetWidth, s->targetHeight);
    renderer->CPortX = 0; renderer->CPortY = 0;
    renderer->CPortW = (int32_t)s->targetWidth; renderer->CPortH = (int32_t)s->targetHeight;
    return true;
}

// Makes the surface's texture hold the latest drawn content: if it is bound, resolve it and set
// the target back so drawing can continue.
static void x360EnsureSurfaceTextureCurrent(X360Renderer *r, int32_t surfaceID, X360Surface *s) {
    if (r->boundSurface != surfaceID || !s->hasRegion || !s->textureReady) return;
    if (!r->frameActive || !r->shadersReady) return;
    x360FlushBatch(r);
    const float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    xsdk_gpu_set_resolve_clears(false, false);
    xsdk_gpu_resolve_target(0, &s->texture, zero);
    xsdk_gpu_set_resolve_clears(true, true);
    xsdk_gpu_set_target_at(s->targetWidth, s->targetHeight, s->colorTile, 0);
    x360LoadShaders(r);
    x360ReapplyPort(r);
}

// Draws the surface's texture over its whole eDRAM region, so a CPU upload while the surface is
// bound is not overwritten by the region's older contents on the next unbind.
static void x360BlitTextureToTarget(X360Renderer *r, X360Surface *s) {
    if (!r->frameActive || !r->shadersReady || !s->hasRegion || !s->textureReady) return;

    // The logical region in clip space. The Xenos clip space is Y-down, so clip y = -1 is the
    // target's top row, which is the texture's first row (v = 0).
    const float uw = (float)s->width / (float)s->targetWidth;
    const float uh = (float)s->height / (float)s->targetHeight;
    const float xL = -1.0f, xR = -1.0f + 2.0f * uw;
    const float yT = -1.0f, yB = -1.0f + 2.0f * uh;

    X360Vertex verts[6];
    x360SetVert(&verts[0], xL, yT, 0.0f, 0xFFFFFF, 1.0f, 0.0f, 0.0f);
    x360SetVert(&verts[1], xR, yT, 0.0f, 0xFFFFFF, 1.0f, uw, 0.0f);
    x360SetVert(&verts[2], xR, yB, 0.0f, 0xFFFFFF, 1.0f, uw, uh);
    x360SetVert(&verts[3], xL, yB, 0.0f, 0xFFFFFF, 1.0f, 0.0f, uh);
    verts[4] = verts[0];
    verts[5] = verts[2];

    const uint32_t address = x360ArenaAlloc(r, sizeof(verts));
    x360UploadVertices(r, address, verts, 6);

    Matrix4f identity;
    Matrix4f_identity(&identity);
    xsdk_gpu_set_vertex_constants(X360_VERT_PUSH, identity.m, X360_VERT_PUSH_REGISTERS);
    const float noAlphaTest[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    xsdk_gpu_set_pixel_constants(X360_FRAG_PUSH, noAlphaTest, X360_FRAG_PUSH_REGISTERS);
    x360ApplySampler(r, s->pot);
    xsdk_gpu_set_texture(X360_FRAG_SAMPLER_0_0, &s->texture, &r->samplerState);
    x360ApplyBlend(r, true);
    x360ApplyRaster(r);
    x360ApplyDepth(r, true);
    xsdk_gpu_set_vertices(0, address, (uint32_t)sizeof(verts));
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 6);
}

// The padded dimensions behind a page index that addresses a surface, the UI font or a data.win
// page, for the texture_get_* entry points.
static bool x360TextureSizeForPage(X360Renderer *r, int32_t index, int32_t *outW, int32_t *outH) {
    if (index == X360_PAGE_UI_FONT) {
        *outW = DEFAULTFONT_ATLAS_W;
        *outH = DEFAULTFONT_ATLAS_H;
        return true;
    }
    if (index <= X360_PAGE_SURFACE_BASE) {
        X360Surface *s = x360SurfaceAt(r, X360_PAGE_SURFACE_BASE - index);
        if (s == NULL || !s->textureReady) return false;
        *outW = (int32_t)s->targetWidth;
        *outH = (int32_t)s->targetHeight;
        return true;
    }
    X360Page *page = x360PageAt(r, index);
    if (page == NULL || page->width <= 0 || page->height <= 0) return false;
    *outW = page->width;
    *outH = page->height;
    return true;
}

static int32_t x360CreateSpriteFromSurface(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID,
    MAYBE_UNUSED int32_t x, MAYBE_UNUSED int32_t y, MAYBE_UNUSED int32_t w, MAYBE_UNUSED int32_t h,
    MAYBE_UNUSED bool removeback, MAYBE_UNUSED bool smooth, MAYBE_UNUSED int32_t xorig, MAYBE_UNUSED int32_t yorig)
{
    static bool warned = false;
    x360WarnOnce(&warned, "sprite_create_from_surface");
    return -1;
}

static void x360DeleteSprite(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t spriteIndex) {
    // Sprites created from surfaces never exist, so there is nothing to delete. No warning: a
    // delete of a sprite the port refused to create is expected, not a lost feature.
}

static int32_t x360CreateSurface(Renderer *renderer, int32_t width, int32_t height) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (width <= 0 || height <= 0) {
        logWarn("X360: surface_create with a non-positive size %dx%d\n", width, height);
        return -1;
    }

    // Reuse the lowest free slot, as GLRenderer does, so a title that creates and frees surfaces
    // in a loop does not grow the array without bound.
    uint32_t id = 0;
    while (id < r->surfaceCount && r->surfaces[id].exists) id++;
    if (id == r->surfaceCount) {
        x360EnsureSurfaceCapacity(r, id + 1);
        r->surfaceCount = id + 1;
    }

    X360Surface *s = &r->surfaces[id];
    memset(s, 0, sizeof(*s));
    s->exists = true;
    s->width = width;
    s->height = height;
    x360InitSurfaceStorage(r, s);
    logInfo("X360: created surface %u (%dx%d, %ux%u target, %u tiles%s)\n",
        id, width, height, (unsigned)s->targetWidth, (unsigned)s->targetHeight, (unsigned)s->tiles,
        s->hasRegion ? "" : ", no region");
    return (int32_t)id;
}

static bool x360SurfaceExists(Renderer *renderer, int32_t surfaceID) {
    return x360SurfaceAt((X360Renderer *)renderer, surfaceID) != NULL;
}

static bool x360SetRenderTarget(Renderer *renderer, int32_t surfaceID, MAYBE_UNUSED bool implicitApplicationSurface) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (surfaceID == APPLICATION_SURFACE_ID || surfaceID == RENDER_TARGET_HOST_FRAMEBUFFER) {
        x360BindHostTarget(r);
        return true;
    }
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL) return false;
    if (!s->hasRegion) {
        static bool warned = false;
        x360WarnOnce(&warned, "set_render_target to a surface with no eDRAM region (out of tiles)");
        return false;
    }
    return x360BindSurfaceTarget(r, surfaceID, s);
}

static int32_t x360EnsureApplicationSurface(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t width, MAYBE_UNUSED int32_t height) {
    // The application surface is the screen itself: the room draws straight into eDRAM and is
    // never blitted, so there is no separate surface to hand back.
    return APPLICATION_SURFACE_ID;
}

static float x360GetSurfaceWidth(Renderer *renderer, int32_t surfaceID) {
    X360Surface *s = x360SurfaceAt((X360Renderer *)renderer, surfaceID);
    return s ? (float)s->width : 0.0f;
}

static float x360GetSurfaceHeight(Renderer *renderer, int32_t surfaceID) {
    X360Surface *s = x360SurfaceAt((X360Renderer *)renderer, surfaceID);
    return s ? (float)s->height : 0.0f;
}

// The source rectangle in UVs over the padded texture, and the local quad size. A negative
// srcWidth means "the whole surface", as GLRenderer treats it.
static bool x360SurfaceQuadUV(X360Surface *s, int32_t *srcLeft, int32_t *srcTop, int32_t *srcWidth,
    int32_t *srcHeight, float *u0, float *v0, float *u1, float *v1)
{
    if (*srcWidth < 0) { *srcLeft = 0; *srcTop = 0; *srcWidth = s->width; *srcHeight = s->height; }
    if (*srcWidth <= 0 || *srcHeight <= 0) return false;
    const float tw = (float)s->targetWidth;
    const float th = (float)s->targetHeight;
    *u0 = (float)*srcLeft / tw;
    *v0 = (float)*srcTop / th;
    *u1 = (float)(*srcLeft + *srcWidth) / tw;
    *v1 = (float)(*srcTop + *srcHeight) / th;
    return true;
}

static void x360DrawSurfaceColor(Renderer *renderer, int32_t surfaceID,
    int32_t srcLeft, int32_t srcTop, int32_t srcWidth, int32_t srcHeight,
    float x, float y, float xscale, float yscale, float angleDeg,
    uint32_t color1, uint32_t color2, uint32_t color3, uint32_t color4, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || !s->textureReady) {
        if (surfaceID == APPLICATION_SURFACE_ID) {
            static bool warned = false;
            x360WarnOnce(&warned, "draw_surface(application_surface) (the screen is not a texture)");
        }
        return;
    }
    // If the surface is currently the render target its texture is stale until it is resolved;
    // drawing it (e.g. a surface that samples itself, or one surface onto another) needs the
    // texture to hold what has been drawn so far.
    x360EnsureSurfaceTextureCurrent(r, surfaceID, s);
    float u0, v0, u1, v1;
    if (!x360SurfaceQuadUV(s, &srcLeft, &srcTop, &srcWidth, &srcHeight, &u0, &v0, &u1, &v1)) return;

    Matrix4f transform;
    Matrix4f_setTransform2D(&transform, x, y, xscale, yscale, -angleDeg * ((float)M_PI / 180.0f));
    float x0, y0, x1, y1, x2, y2, x3, y3;
    Matrix4f_transformPoint(&transform, 0.0f, 0.0f, &x0, &y0);
    Matrix4f_transformPoint(&transform, (float)srcWidth, 0.0f, &x1, &y1);
    Matrix4f_transformPoint(&transform, (float)srcWidth, (float)srcHeight, &x2, &y2);
    Matrix4f_transformPoint(&transform, 0.0f, (float)srcHeight, &x3, &y3);
    x360EmitQuad(r, x360SurfacePageIndex(surfaceID), x0, y0, x1, y1, x2, y2, x3, y3,
        u0, v0, u1, v1, color1, color2, color3, color4, alpha);
}

static void x360DrawSurface(Renderer *renderer, int32_t surfaceID,
    int32_t srcLeft, int32_t srcTop, int32_t srcWidth, int32_t srcHeight,
    float x, float y, float xscale, float yscale, float angleDeg, uint32_t color, float alpha)
{
    x360DrawSurfaceColor(renderer, surfaceID, srcLeft, srcTop, srcWidth, srcHeight, x, y,
        xscale, yscale, angleDeg, color, color, color, color, alpha);
}

static void x360DrawSurfaceTiled(Renderer *renderer, int32_t surfaceID, float x, float y,
    float xscale, float yscale, float roomW, float roomH, uint32_t color, float alpha)
{
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || !s->textureReady) return;
    x360EnsureSurfaceTextureCurrent(r, surfaceID, s);

    const float axScale = fabsf(xscale);
    const float ayScale = fabsf(yscale);
    const float tileW = (float)s->width * axScale;
    const float tileH = (float)s->height * ayScale;
    const float u1 = (float)s->width / (float)s->targetWidth;
    const float v1 = (float)s->height / (float)s->targetHeight;

    x360DrawTiled(r, x360SurfacePageIndex(surfaceID), x, y, tileW, tileH, true, true,
        roomW, roomH, 0.0f, xscale * (float)s->width, 0.0f, yscale * (float)s->height,
        0.0f, 0.0f, u1, v1, color, alpha);
}

static void x360SurfaceResize(Renderer *renderer, int32_t surfaceID, int32_t width, int32_t height) {
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || width <= 0 || height <= 0) return;
    const bool wasBound = (r->boundSurface == surfaceID);
    if (wasBound) {
        x360FlushBatch(r);
        x360ResolveBoundSurface(r);
    }
    x360ReleaseSurfaceStorage(r, s);
    s->width = width;
    s->height = height;
    x360InitSurfaceStorage(r, s);
    if (wasBound) x360BindSurfaceTarget(r, surfaceID, s);
    logInfo("X360: resized surface %d to %dx%d (%u tiles)\n", surfaceID, width, height, (unsigned)s->tiles);
}

static void x360SurfaceFree(Renderer *renderer, int32_t surfaceID) {
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL) return;
    // Put the host framebuffer back before the region goes away, so later draws do not land in
    // tiles another surface may take.
    if (r->boundSurface == surfaceID) x360BindHostTarget(r);
    x360ReleaseSurfaceStorage(r, s);
    memset(s, 0, sizeof(*s));
}

static void x360SurfaceCopy(Renderer *renderer, int32_t destSurfaceID, int32_t destX, int32_t destY,
    int32_t srcSurfaceID, int32_t srcX, int32_t srcY, int32_t srcW, int32_t srcH, bool part)
{
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *src = x360SurfaceAt(r, srcSurfaceID);
    X360Surface *dst = x360SurfaceAt(r, destSurfaceID);
    if (src == NULL || dst == NULL || !src->textureReady || !dst->textureReady) return;

    if (!part || srcW < 0) { srcX = 0; srcY = 0; srcW = src->width; srcH = src->height; }
    if (srcW <= 0 || srcH <= 0) return;

    // Make both textures current, read the source, blit the region into the destination's pixels
    // and write them back. Exact and simple; surface_copy is not a hot path.
    x360EnsureSurfaceTextureCurrent(r, srcSurfaceID, src);
    x360EnsureSurfaceTextureCurrent(r, destSurfaceID, dst);

    const uint32_t srcPitch = src->targetWidth * 4u;
    const uint32_t dstPitch = dst->targetWidth * 4u;
    uint8_t *srcBuf = (uint8_t *)safeMalloc((size_t)srcPitch * src->targetHeight);
    uint8_t *dstBuf = (uint8_t *)safeMalloc((size_t)dstPitch * dst->targetHeight);
    if (srcBuf == NULL || dstBuf == NULL) { free(srcBuf); free(dstBuf); return; }

    // Any resolve that produced these textures must have finished before the CPU reads them.
    const uint32_t fence = xsdk_gpu_fence();
    xsdk_gpu_wait(fence, 1000);
    xsdk_texture_download_rows(&src->texture, 0, 0, src->targetHeight, srcBuf, srcPitch);
    xsdk_texture_download_rows(&dst->texture, 0, 0, dst->targetHeight, dstBuf, dstPitch);

    for (int32_t row = 0; row < srcH; row++) {
        const int32_t sy = srcY + row;
        const int32_t dy = destY + row;
        if (sy < 0 || sy >= src->height || dy < 0 || dy >= dst->height) continue;
        int32_t sx = srcX;
        int32_t dx = destX;
        int32_t count = srcW;
        if (sx < 0) { dx -= sx; count += sx; sx = 0; }
        if (dx < 0) { sx -= dx; count += dx; dx = 0; }
        if (sx + count > src->width) count = src->width - sx;
        if (dx + count > dst->width) count = dst->width - dx;
        if (count <= 0) continue;
        memcpy(dstBuf + (size_t)dy * dstPitch + (size_t)dx * 4u,
            srcBuf + (size_t)sy * srcPitch + (size_t)sx * 4u, (size_t)count * 4u);
    }

    free(srcBuf);
    xsdk_texture_upload(&dst->texture, 0, dstBuf, dstPitch);
    xsdk_gpu_invalidate(dst->texture.address, dst->texture.size_bytes);
    free(dstBuf);

    if (r->boundSurface == destSurfaceID) x360BlitTextureToTarget(r, dst);
}

static bool x360SurfaceGetPixels(Renderer *renderer, int32_t surfaceID, uint8_t *outRGBA) {
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || !s->textureReady || outRGBA == NULL) return false;
    x360EnsureSurfaceTextureCurrent(r, surfaceID, s);

    const uint32_t pitch = s->targetWidth * 4u;
    uint8_t *tmp = (uint8_t *)safeMalloc((size_t)pitch * s->targetHeight);
    if (tmp == NULL) return false;

    // The resolve that produced the texture must have finished before the CPU reads it.
    const uint32_t fence = xsdk_gpu_fence();
    xsdk_gpu_wait(fence, 1000);
    xsdk_texture_download_rows(&s->texture, 0, 0, s->targetHeight, tmp, pitch);

    // The texture is R8G8B8A8, so its rows are already RGBA bytes; only the padding is dropped.
    for (int32_t y = 0; y < s->height; y++)
        memcpy(outRGBA + (size_t)y * (size_t)s->width * 4u, tmp + (size_t)y * pitch, (size_t)s->width * 4u);
    free(tmp);
    return true;
}

static bool x360SurfaceSetPixels(Renderer *renderer, int32_t surfaceID, const uint8_t *rgba) {
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || !s->textureReady || rgba == NULL) return false;

    const bool bound = (r->boundSurface == surfaceID);
    if (bound) x360EnsureSurfaceTextureCurrent(r, surfaceID, s);

    // The GPU may still be reading the texture; wait before overwriting it.
    const uint32_t fence = xsdk_gpu_fence();
    xsdk_gpu_wait(fence, 1000);
    for (int32_t y = 0; y < s->height; y++)
        xsdk_texture_upload_rows(&s->texture, 0, (uint32_t)y, 1,
            rgba + (size_t)y * (size_t)s->width * 4u, (uint32_t)s->width * 4u);
    xsdk_gpu_invalidate(s->texture.address, s->texture.size_bytes);

    if (bound) x360BlitTextureToTarget(r, s);
    return true;
}

static void x360SurfaceUploadPixels(Renderer *renderer, int32_t surfaceID,
    int32_t w, int32_t h, const uint8_t *rgba)
{
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || !s->textureReady || rgba == NULL || w <= 0 || h <= 0) return;
    if (w > s->width) w = s->width;
    if (h > s->height) h = s->height;

    const bool bound = (r->boundSurface == surfaceID);
    if (bound) x360EnsureSurfaceTextureCurrent(r, surfaceID, s);

    const uint32_t fence = xsdk_gpu_fence();
    xsdk_gpu_wait(fence, 1000);
    for (int32_t y = 0; y < h; y++)
        xsdk_texture_upload_rows(&s->texture, 0, (uint32_t)y, 1,
            rgba + (size_t)y * (size_t)w * 4u, (uint32_t)w * 4u);
    xsdk_gpu_invalidate(s->texture.address, s->texture.size_bytes);

    if (bound) x360BlitTextureToTarget(r, s);
}

// ===[ Blend, filter and fog state ]===

static BlendFactors x360GpuGetBlendFactors(Renderer *renderer) { return ((X360Renderer *)renderer)->blendFactors; }
static int32_t x360GpuGetBlendMode(Renderer *renderer) { return ((X360Renderer *)renderer)->blendMode; }

static void x360GpuSetBlendMode(Renderer *renderer, int32_t mode) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (mode == r->blendMode) return;
    x360FlushBatch(r);
    r->blendMode = mode;
    int32_t src, dst;
    uint32_t op;
    x360BlendModeToFactors(mode, &src, &dst, &op);
    r->blendFactors.src = src;
    r->blendFactors.dst = dst;
    r->blendFactors.srcAlpha = src;
    r->blendFactors.dstAlpha = dst;
}

static void x360GpuSetBlendModeExt(Renderer *renderer, int32_t sfactor, int32_t dfactor, int32_t sfactor_alpha, int32_t dfactor_alpha) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (sfactor == r->blendFactors.src && dfactor == r->blendFactors.dst &&
        sfactor_alpha == r->blendFactors.srcAlpha && dfactor_alpha == r->blendFactors.dstAlpha &&
        r->blendMode == bm_complex)
        return;
    x360FlushBatch(r);
    r->blendMode = bm_complex;
    r->blendFactors.src = sfactor;
    r->blendFactors.dst = dfactor;
    r->blendFactors.srcAlpha = sfactor_alpha;
    r->blendFactors.dstAlpha = dfactor_alpha;
}

static void x360GpuSetBlendEnable(Renderer *renderer, bool enable) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->blendEnable == enable) return;
    x360FlushBatch(r);
    r->blendEnable = enable;
}

static bool x360GpuGetBlendEnable(Renderer *renderer) { return ((X360Renderer *)renderer)->blendEnable; }

static void x360GpuSetTexFilter(Renderer *renderer, bool enable) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->base.texFilter == enable) return;
    x360FlushBatch(r);
    r->base.texFilter = enable;
}

static void x360GpuSetAlphaTestEnable(Renderer *renderer, bool enable) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->alphaTestEnable == enable) return;
    x360FlushBatch(r);
    r->alphaTestEnable = enable;
}

static bool x360GpuGetAlphaTestEnable(Renderer *renderer) { return ((X360Renderer *)renderer)->alphaTestEnable; }

static void x360GpuSetAlphaTestRef(Renderer *renderer, uint8_t ref) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->alphaTestRef == ref) return;
    x360FlushBatch(r);
    r->alphaTestRef = ref;
}

static void x360GpuSetColorWriteEnable(Renderer *renderer, bool red, bool green, bool blue, bool alpha) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->colorWriteR == red && r->colorWriteG == green && r->colorWriteB == blue && r->colorWriteA == alpha) return;
    x360FlushBatch(r);
    r->colorWriteR = red;
    r->colorWriteG = green;
    r->colorWriteB = blue;
    r->colorWriteA = alpha;
}

static void x360GpuGetColorWriteEnable(Renderer *renderer, bool *red, bool *green, bool *blue, bool *alpha) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (red) *red = r->colorWriteR;
    if (green) *green = r->colorWriteG;
    if (blue) *blue = r->colorWriteB;
    if (alpha) *alpha = r->colorWriteA;
}

static void x360GpuSetFog(Renderer *renderer, bool enable, uint32_t color, float start, float end) {
    // Fog needs a shader stage the Xenos renderer does not have yet; tracked so the state can
    // be applied once it does.
    (void)start; (void)end;
    X360Renderer *r = (X360Renderer *)renderer;
    r->fogEnable = enable;
    r->fogColor = color;
}

// ===[ Primitives ]===

static uint32_t x360PrimitiveType(int32_t type) {
    switch (type) {
        case PRIMITIVE_POINTS: return XSDK_PRIMITIVE_POINT_LIST;
        case PRIMITIVE_LINES: return XSDK_PRIMITIVE_LINE_LIST;
        case PRIMITIVE_LINE_STRIP: return XSDK_PRIMITIVE_LINE_STRIP;
        case PRIMITIVE_TRIANGLES: return XSDK_PRIMITIVE_TRIANGLE_LIST;
        case PRIMITIVE_TRIANGLE_STRIP: return XSDK_PRIMITIVE_TRIANGLE_STRIP;
        case PRIMITIVE_TRIANGLE_FAN: return XSDK_PRIMITIVE_TRIANGLE_FAN;
        default: return XSDK_PRIMITIVE_TRIANGLE_LIST;
    }
}

static void x360PrimitiveBegin(Renderer *renderer, int32_t kind) {
    X360Renderer *r = (X360Renderer *)renderer;
    r->primType = kind;
    r->primPageIndex = -1;
    r->primLocalUV = false;
    r->primUVRect[0] = 0.0f; r->primUVRect[1] = 0.0f;
    r->primUVRect[2] = 1.0f; r->primUVRect[3] = 1.0f;
    r->primCount = 0;
    r->primActive = true;
}

static void x360PrimitiveBeginTexture(Renderer *renderer, int32_t kind, int32_t texture) {
    X360Renderer *r = (X360Renderer *)renderer;
    r->primType = kind;
    r->primCount = 0;
    r->primActive = true;
    r->primLocalUV = false;
    r->primUVRect[0] = 0.0f; r->primUVRect[1] = 0.0f;
    r->primUVRect[2] = 1.0f; r->primUVRect[3] = 1.0f;

    // The argument is a texture handle from sprite_get_texture/surface_get_texture, not a page, so
    // resolve it the same way the textured stage does: a sprite handle names its tpag (whose page
    // and sub-rect we need), a surface handle names a whole surface texture.
    r->primPageIndex = -1;
    TexturePageItem *tpag = NULL;
    int32_t pageIndex = -1;
    if (x360ResolveTextureHandle(r, (uint32_t)texture, &tpag, &pageIndex)) {
        r->primPageIndex = pageIndex;
        if (tpag != NULL) {
            int32_t w = 0, h = 0;
            x360TextureSizeForPage(r, pageIndex, &w, &h);
            if (w > 0 && h > 0) {
                r->primUVRect[0] = (float)tpag->sourceX / (float)w;
                r->primUVRect[1] = (float)tpag->sourceY / (float)h;
                r->primUVRect[2] = (float)tpag->sourceWidth / (float)w;
                r->primUVRect[3] = (float)tpag->sourceHeight / (float)h;
            }
        }
        // d3d_* passes give UVs 0..1 over the sprite; draw_primitive_begin_texture gives page UVs.
        r->primLocalUV = renderer->legacyTextureCoordinates;
    }
}

static void x360DrawVertex(Renderer *renderer, float x, float y, float z, uint32_t colour, float alpha, float u, float v) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (!r->primActive) return;
    if (r->primLocalUV) {
        u = r->primUVRect[0] + u * r->primUVRect[2];
        v = r->primUVRect[1] + v * r->primUVRect[3];
    }
    if (r->primCount >= r->primCapacity) {
        r->primCapacity = r->primCapacity ? r->primCapacity * 2 : 256;
        r->primVerts = (X360Vertex *)safeRealloc(r->primVerts, r->primCapacity * sizeof(X360Vertex));
    }
    x360SetVert(&r->primVerts[r->primCount++], x, y, z, colour, alpha, u, v);
}

static void x360PrimitiveEnd(Renderer *renderer) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (!r->primActive) return;
    r->primActive = false;
    if (r->primCount == 0 || !r->frameActive || !r->shadersReady) { r->primCount = 0; return; }

    x360FlushBatch(r);

    bool pot = true;
    const XsdkTexture *texture = x360BatchTexture(r, r->primPageIndex, &pot);
    const uint32_t address = x360ArenaAlloc(r, r->primCount * (uint32_t)sizeof(X360Vertex));
    x360UploadVertices(r, address, r->primVerts, r->primCount);

    x360SetMvp(r);
    x360ApplyAlphaTest(r);
    x360ApplySampler(r, pot);
    x360ApplyBlend(r, false);
    x360ApplyRaster(r);
    x360ApplyDepth(r, false);
    xsdk_gpu_set_texture(X360_FRAG_SAMPLER_0_0, texture, &r->samplerState);
    xsdk_gpu_set_vertices(0, address, r->primCount * (uint32_t)sizeof(X360Vertex));
    xsdk_gpu_draw(x360PrimitiveType(r->primType), r->primCount);
    r->primCount = 0;
}

static void x360DrawVertexBuffer(Renderer *renderer, VertexBuffer *buffer, int32_t primitive,
    int32_t texture, int32_t offset, int32_t count)
{
    X360Renderer *r = (X360Renderer *)renderer;
    if (buffer == NULL || buffer->format == NULL || buffer->data == NULL) return;
    const uint32_t stride = buffer->format->stride;
    if (stride == 0) return;

    const int32_t total = (int32_t)(buffer->size / stride);
    if (total <= 0) return;
    if (offset < 0) offset = 0;
    if (offset > total) offset = total;
    if (count < 0) count = total - offset;
    if (offset + count > total) count = total - offset;
    if (count <= 0) return;
    if (!r->frameActive || !r->shadersReady) return;

    // The buffer samples one texture, so it cannot share the quad batch's texture state.
    x360FlushBatch(r);

    bool pot = true;
    const XsdkTexture *tex = &r->whiteTexture;
    bool hasTexcoord = false;
    for (int e = 0; e < buffer->format->numElements; e++)
        if (buffer->format->elements[e].usage == VERTEX_USAGE_TEXCOORD) hasTexcoord = true;

    if (texture != -1 && hasTexcoord) {
        TexturePageItem *tpag = NULL;
        int32_t pageIndex = -1;
        if (x360ResolveTextureHandle(r, (uint32_t)texture, &tpag, &pageIndex))
            tex = x360BatchTexture(r, pageIndex, &pot);
    }

    // Convert the caller's vertex layout to the renderer's fixed one.
    X360Vertex *verts = (X360Vertex *)safeMalloc((size_t)count * sizeof(X360Vertex));
    if (verts == NULL) return;
    for (int32_t i = 0; i < count; i++) {
        const uint8_t *v = buffer->data + (size_t)(offset + i) * stride;
        float px = 0.0f, py = 0.0f, pz = 0.0f, u = 0.0f, vv = 0.0f;
        uint32_t bgr = 0xFFFFFFu;
        float alpha = 1.0f;
        for (int e = 0; e < buffer->format->numElements; e++) {
            const VertexElement *el = &buffer->format->elements[e];
            const uint8_t *p = v + el->offset;
            if (el->usage == VERTEX_USAGE_POSITION && (el->type == VERTEX_TYPE_FLOAT2 ||
                    el->type == VERTEX_TYPE_FLOAT3 || el->type == VERTEX_TYPE_FLOAT4)) {
                const float *f = (const float *)p;
                px = f[0]; py = f[1];
                pz = (el->type == VERTEX_TYPE_FLOAT2) ? 0.0f : f[2];
            } else if (el->usage == VERTEX_USAGE_COLOR && el->type == VERTEX_TYPE_COLOR) {
                // GML stores a colour as the native 32-bit word 0xAARRGGBB, so read it back as a
                // word (endianness-independent) rather than as four bytes.
                uint32_t word;
                memcpy(&word, p, sizeof(word));
                bgr = ((word >> 16) & 0xFFu) << 16 | ((word >> 8) & 0xFFu) << 8 | (word & 0xFFu);
                alpha = (float)((word >> 24) & 0xFFu) / 255.0f;
            } else if (el->usage == VERTEX_USAGE_TEXCOORD && el->type == VERTEX_TYPE_FLOAT2) {
                const float *f = (const float *)p;
                u = f[0]; vv = f[1];
            }
        }
        x360SetVert(&verts[i], px, py, pz, bgr, alpha, u, vv);
    }

    const uint32_t address = x360ArenaAlloc(r, (uint32_t)count * (uint32_t)sizeof(X360Vertex));
    x360UploadVertices(r, address, verts, (uint32_t)count);
    free(verts);

    x360SetMvp(r);
    x360ApplyAlphaTest(r);
    x360ApplySampler(r, pot);
    x360ApplyBlend(r, false);
    x360ApplyRaster(r);
    x360ApplyDepth(r, false);
    xsdk_gpu_set_texture(X360_FRAG_SAMPLER_0_0, tex, &r->samplerState);
    xsdk_gpu_set_vertices(0, address, (uint32_t)count * (uint32_t)sizeof(X360Vertex));
    xsdk_gpu_draw(x360PrimitiveType(primitive), (uint32_t)count);
}

// ===[ GML shaders (not implemented) ]===

// GML shaders compile GLSL for a GL backend; the Xenos has its own fixed vertex/fragment programs,
// so the whole shader interface is unsupported. gpuSetShader tracks the index so the shared code's
// bookkeeping stays consistent, and each entry point warns once.

static void x360GpuSetShader(Renderer *renderer, int32_t shaderIndex) {
    static bool warned = false;
    x360WarnOnce(&warned, "GML shaders (shader_set)");
    renderer->currentShader = shaderIndex;
}
static void x360GpuResetShader(Renderer *renderer) { renderer->currentShader = -1; }
static int32_t x360ShaderGetUniform(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t shaderIndex, MAYBE_UNUSED char *uniform) { return -1; }
static int32_t x360ShaderGetSamplerIndex(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t shaderIndex, MAYBE_UNUSED char *uniform) { return -1; }
static void x360ShaderSetUniformF(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t handle, MAYBE_UNUSED int32_t count, MAYBE_UNUSED float v1, MAYBE_UNUSED float v2, MAYBE_UNUSED float v3, MAYBE_UNUSED float v4) {}
static void x360ShaderSetUniformFArray(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t handle, MAYBE_UNUSED float *values, MAYBE_UNUSED uint32_t count) {}
static void x360ShaderSetUniformI(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t handle, MAYBE_UNUSED int32_t count, MAYBE_UNUSED int32_t v1, MAYBE_UNUSED int32_t v2, MAYBE_UNUSED int32_t v3, MAYBE_UNUSED int32_t v4) {}
static bool x360ShaderIsCompiled(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t shader) { return false; }
static bool x360ShadersSupported(void) { return false; }

// ===[ Texture handles ]===

static bool x360ResolveTextureHandle(X360Renderer *r, uint32_t handle, TexturePageItem **outTpag, int32_t *outPageIndex) {
    if (handle == 0) return false;
    if (handle & X360_TEXTURE_HANDLE_SURFACE_FLAG) {
        const int32_t surfaceID = (int32_t)(handle & ~X360_TEXTURE_HANDLE_SURFACE_FLAG);
        X360Surface *s = x360SurfaceAt(r, surfaceID);
        if (s == NULL || !s->textureReady) return false;
        if (outTpag != NULL) *outTpag = NULL;
        *outPageIndex = x360SurfacePageIndex(surfaceID);
        return true;
    }
    return x360ResolveSprite(r, (int32_t)handle - 1, outTpag, outPageIndex);
}

static uint32_t x360SpriteGetTexture(Renderer *renderer, int32_t tpagIndex) {
    X360Renderer *r = (X360Renderer *)renderer;
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveSprite(r, tpagIndex, &tpag, &pageIndex)) return 0;
    return (uint32_t)(tpagIndex + 1);
}

static uint32_t x360SurfaceGetTexture(Renderer *renderer, int32_t surfaceID) {
    X360Renderer *r = (X360Renderer *)renderer;
    X360Surface *s = x360SurfaceAt(r, surfaceID);
    if (s == NULL || !s->textureReady) return 0;
    return X360_TEXTURE_HANDLE_SURFACE_FLAG | (uint32_t)surfaceID;
}

static float x360TextureGetTexelWidth(Renderer *renderer, uint32_t texID) {
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveTextureHandle((X360Renderer *)renderer, texID, &tpag, &pageIndex)) return 1.0f;
    int32_t w, h;
    if (!x360TextureSizeForPage((X360Renderer *)renderer, pageIndex, &w, &h) || w <= 0) return 1.0f;
    return 1.0f / (float)w;
}

static float x360TextureGetTexelHeight(Renderer *renderer, uint32_t texID) {
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveTextureHandle((X360Renderer *)renderer, texID, &tpag, &pageIndex)) return 1.0f;
    int32_t w, h;
    if (!x360TextureSizeForPage((X360Renderer *)renderer, pageIndex, &w, &h) || h <= 0) return 1.0f;
    return 1.0f / (float)h;
}

static bool x360TextureGetUVs(Renderer *renderer, uint32_t texID, float *outUVs) {
    TexturePageItem *tpag;
    int32_t pageIndex;
    if (!x360ResolveTextureHandle((X360Renderer *)renderer, texID, &tpag, &pageIndex)) return false;
    int32_t width, height;
    if (!x360TextureSizeForPage((X360Renderer *)renderer, pageIndex, &width, &height)) return false;
    if (tpag == NULL) {
        // A surface handle covers the whole texture (no tpag sub-region).
        outUVs[0] = 0.0f; outUVs[1] = 0.0f; outUVs[2] = 1.0f; outUVs[3] = 1.0f;
        return true;
    }
    const float divW = 1.0f / (float)width;
    const float divH = 1.0f / (float)height;
    outUVs[0] = (float)tpag->sourceX * divW;                              // left
    outUVs[1] = (float)tpag->sourceY * divH;                              // top
    outUVs[2] = outUVs[0] + (float)tpag->sourceWidth * divW;             // right
    outUVs[3] = outUVs[1] + (float)tpag->sourceHeight * divH;            // bottom
    return true;
}

static void x360TextureSetStage(Renderer *renderer, int32_t slot, uint32_t texID) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (slot < 0) {
        logWarn("X360: invalid texture stage %d\n", slot);
        return;
    }
    if (slot == 0) {
        // The batched shader samples one texture; stage 0 picks it for the next flush. Resolve and
        // flush first, so quads already queued keep the texture they were issued with.
        TexturePageItem *tpag;
        int32_t pageIndex;
        const bool resolved = x360ResolveTextureHandle(r, texID, &tpag, &pageIndex);
        x360FlushBatch(r);
        r->batchPageIndex = resolved ? pageIndex : -1;
    }
}

// ===[ Matrices, depth state, clear depth ]===

static void x360SetMatrix(Renderer *renderer, int32_t matrixType, Matrix4f matrix) {
    if (matrixType < 0 || matrixType >= MATRICES_MAX) return;
    if (memcmp(&renderer->gmlMatrices[matrixType], &matrix, sizeof(Matrix4f)) == 0) return;
    x360FlushBatch((X360Renderer *)renderer);

    renderer->gmlMatrices[matrixType] = matrix;

    // Recompute the derived matrices whenever one changes (as GLRenderer does).
    const Matrix4f *world = &renderer->gmlMatrices[MATRIX_WORLD];
    const Matrix4f *view = &renderer->gmlMatrices[MATRIX_VIEW];
    const Matrix4f *projection = &renderer->gmlMatrices[MATRIX_PROJECTION];
    Matrix4f worldView, worldViewProjection;
    Matrix4f_multiply(&worldView, view, world);
    Matrix4f_multiply(&worldViewProjection, projection, &worldView);
    renderer->gmlMatrices[MATRIX_WORLD_VIEW] = worldView;
    renderer->gmlMatrices[MATRIX_WORLD_VIEW_PROJECTION] = worldViewProjection;
}

static void x360SetDepthState(Renderer *renderer, bool test, bool write, bool cull) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (r->depthTest == test && r->depthWrite == write && r->cull == cull) return;
    x360FlushBatch(r);
    r->depthTest = test;
    r->depthWrite = write;
    r->cull = cull;
}

static void x360ClearDepth(Renderer *renderer, float depth) {
    // A Xenos depth clear can only ride along with a colour resolve, so this sets what the
    // frame-end resolve clears depth to; the current frame's depth is left as it is.
    x360FlushBatch((X360Renderer *)renderer);
    xsdk_gpu_set_depth_clear(depth, 0);
}

// ===[ Vtable ]===

static RendererVtable x360Vtable;

Renderer* X360Renderer_create(void) {
    X360Renderer *r = (X360Renderer *)safeCalloc(1, sizeof(X360Renderer));
    r->base.vtable = &x360Vtable;

    x360Vtable.init = x360Init;
    x360Vtable.destroy = x360Destroy;
    x360Vtable.beginFrame = x360BeginFrame;
    x360Vtable.endFrameInit = x360EndFrameInit;
    x360Vtable.endFrameEnd = x360EndFrameEnd;
    x360Vtable.beginView = x360BeginView;
    x360Vtable.endView = x360EndView;
    x360Vtable.applyProjection = x360ApplyProjection;
    x360Vtable.beginGUI = x360BeginGUI;
    x360Vtable.setGuiProjection = x360SetGuiProjection;
    x360Vtable.endGUI = x360EndGUI;
    x360Vtable.drawSprite = x360DrawSprite;
    x360Vtable.drawSpritePart = x360DrawSpritePart;
    x360Vtable.drawSpritePartColor = x360DrawSpritePartColor;
    x360Vtable.drawSpritePos = x360DrawSpritePos;
    x360Vtable.drawRectangle = x360DrawRectangle;
    x360Vtable.drawRectangleColor = x360DrawRectangleColor;
    x360Vtable.drawLine = x360DrawLine;
    x360Vtable.drawTriangle = x360DrawTriangle;
    x360Vtable.drawLineColor = x360DrawLineColor;
    x360Vtable.drawText = x360DrawText;
    x360Vtable.drawTextColor = x360DrawTextColor;
    x360Vtable.drawTextUI = x360DrawTextUI;
    x360Vtable.primitiveBegin = x360PrimitiveBegin;
    x360Vtable.primitiveBeginTexture = x360PrimitiveBeginTexture;
    x360Vtable.primitiveEnd = x360PrimitiveEnd;
    x360Vtable.drawVertex = x360DrawVertex;
    x360Vtable.drawVertexBuffer = x360DrawVertexBuffer;
    x360Vtable.flush = x360Flush;
    x360Vtable.clearScreen = x360ClearScreen;
    x360Vtable.createSpriteFromSurface = x360CreateSpriteFromSurface;
    x360Vtable.deleteSprite = x360DeleteSprite;
    x360Vtable.gpuGetBlendFactors = x360GpuGetBlendFactors;
    x360Vtable.gpuGetBlendMode = x360GpuGetBlendMode;
    x360Vtable.gpuSetBlendMode = x360GpuSetBlendMode;
    x360Vtable.gpuSetBlendModeExt = x360GpuSetBlendModeExt;
    x360Vtable.gpuSetBlendEnable = x360GpuSetBlendEnable;
    x360Vtable.gpuSetTexFilter = x360GpuSetTexFilter;
    x360Vtable.gpuSetAlphaTestEnable = x360GpuSetAlphaTestEnable;
    x360Vtable.gpuGetAlphaTestEnable = x360GpuGetAlphaTestEnable;
    x360Vtable.gpuSetAlphaTestRef = x360GpuSetAlphaTestRef;
    x360Vtable.gpuSetColorWriteEnable = x360GpuSetColorWriteEnable;
    x360Vtable.gpuGetColorWriteEnable = x360GpuGetColorWriteEnable;
    x360Vtable.gpuGetBlendEnable = x360GpuGetBlendEnable;
    x360Vtable.gpuSetFog = x360GpuSetFog;
    // drawTile and drawTiledPart are left NULL: the shared defaults derive both from drawSpritePart.
    x360Vtable.drawSpriteTiled = x360DrawSpriteTiled;
    x360Vtable.createSurface = x360CreateSurface;
    x360Vtable.surfaceExists = x360SurfaceExists;
    x360Vtable.setRenderTarget = x360SetRenderTarget;
    x360Vtable.ensureApplicationSurface = x360EnsureApplicationSurface;
    x360Vtable.getSurfaceWidth = x360GetSurfaceWidth;
    x360Vtable.getSurfaceHeight = x360GetSurfaceHeight;
    x360Vtable.drawSurface = x360DrawSurface;
    x360Vtable.drawSurfaceColor = x360DrawSurfaceColor;
    x360Vtable.drawSurfaceTiled = x360DrawSurfaceTiled;
    x360Vtable.surfaceResize = x360SurfaceResize;
    x360Vtable.surfaceFree = x360SurfaceFree;
    x360Vtable.surfaceCopy = x360SurfaceCopy;
    x360Vtable.surfaceGetPixels = x360SurfaceGetPixels;
    x360Vtable.surfaceSetPixels = x360SurfaceSetPixels;
    x360Vtable.surfaceUploadPixels = x360SurfaceUploadPixels;
    x360Vtable.gpuSetShader = x360GpuSetShader;
    x360Vtable.gpuResetShader = x360GpuResetShader;
    x360Vtable.shaderGetUniform = x360ShaderGetUniform;
    x360Vtable.shaderGetSamplerIndex = x360ShaderGetSamplerIndex;
    x360Vtable.shaderSetUniformF = x360ShaderSetUniformF;
    x360Vtable.shaderSetUniformFArray = x360ShaderSetUniformFArray;
    x360Vtable.shaderSetUniformI = x360ShaderSetUniformI;
    x360Vtable.spriteGetTexture = x360SpriteGetTexture;
    x360Vtable.surfaceGetTexture = x360SurfaceGetTexture;
    x360Vtable.textureGetTexelWidth = x360TextureGetTexelWidth;
    x360Vtable.textureGetTexelHeight = x360TextureGetTexelHeight;
    x360Vtable.textureGetUVs = x360TextureGetUVs;
    x360Vtable.textureSetStage = x360TextureSetStage;
    x360Vtable.shaderIsCompiled = x360ShaderIsCompiled;
    x360Vtable.shadersSupported = x360ShadersSupported;
    x360Vtable.setMatrix = x360SetMatrix;
    x360Vtable.setDepthState = x360SetDepthState;
    x360Vtable.clearDepth = x360ClearDepth;

    r->base.drawColor = 0xFFFFFF;
    r->base.drawAlpha = 1.0f;
    r->base.drawFont = -1;
    r->base.drawHalign = 0;
    r->base.drawValign = 0;
    r->base.circlePrecision = 24;
    r->base.currentShader = -1;
    r->base.texFilter = true;
    Matrix4f_identity(&r->base.gmlMatrices[MATRIX_WORLD]);

    r->blendEnable = true;
    r->blendMode = bm_normal;
    r->blendFactors.src = bm_src_alpha;
    r->blendFactors.dst = bm_inv_src_alpha;
    r->blendFactors.srcAlpha = bm_src_alpha;
    r->blendFactors.dstAlpha = bm_inv_src_alpha;
    r->alphaTestEnable = false;
    r->alphaTestRef = 0;
    r->colorWriteR = r->colorWriteG = r->colorWriteB = r->colorWriteA = true;
    r->fogEnable = false;
    r->fogColor = 0;
    r->depthTest = false;
    r->depthWrite = false;
    r->cull = false;
    r->frameW = 1280;
    r->frameH = 720;
    r->frameActive = false;
    // -1 is the white texture; calloc would leave these 0, which is a real page index.
    r->batchPageIndex = -1;
    r->primPageIndex = -1;

    return (Renderer *)r;
}

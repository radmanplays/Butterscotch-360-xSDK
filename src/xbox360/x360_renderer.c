#include "x360_renderer.h"

#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "data_win.h"
#include "log.h"
#include "matrix_math.h"
#include "renderer.h"
#include "runner.h"
#include "utils.h"
#include "vm_builtins.h"
#include "x360_platform.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"

// Minimal native Xenos renderer skeleton (Milestone 3 bootstrap).
//
// Current state: acquires a present buffer and establishes an eDRAM colour target each
// frame, then relies on the platform layer to resolve/present in platformSwapBuffers.
// Drawing, textures, surfaces and shaders are not implemented yet; most vtable entries
// are safe stubs derived from the no-op renderer so the engine can run against this
// backend as features are added incrementally.

typedef struct {
    Renderer base; // must be first

    int32_t *surfaceWidths;
    int32_t *surfaceHeights;
    bool *surfaceExistsFlag;
    uint32_t surfaceCount;
    uint32_t surfaceCapacity;

    bool blendEnable;
    int32_t blendMode;
    BlendFactors blendFactors;
    bool alphaTestEnable;
    uint8_t alphaTestRef;
    bool colorWriteR, colorWriteG, colorWriteB, colorWriteA;
    bool fogEnable;
    uint32_t fogColor;

    int32_t frameW;
    int32_t frameH;
    bool frameActive;
} X360Renderer;

static void x360EnsureSurfaceCapacity(X360Renderer *r, uint32_t needed) {
    if (needed <= r->surfaceCapacity) return;
    uint32_t newCap = r->surfaceCapacity ? r->surfaceCapacity * 2 : 16;
    while (newCap < needed) newCap *= 2;
    r->surfaceWidths = (int32_t *)safeRealloc(r->surfaceWidths, newCap * sizeof(int32_t));
    r->surfaceHeights = (int32_t *)safeRealloc(r->surfaceHeights, newCap * sizeof(int32_t));
    r->surfaceExistsFlag = (bool *)safeRealloc(r->surfaceExistsFlag, newCap * sizeof(bool));
    for (uint32_t i = r->surfaceCapacity; i < newCap; i++) {
        r->surfaceWidths[i] = 0;
        r->surfaceHeights[i] = 0;
        r->surfaceExistsFlag[i] = false;
    }
    r->surfaceCapacity = newCap;
    if (needed > r->surfaceCount) r->surfaceCount = needed;
}

static uint32_t x360_pack_bgr_alpha(uint32_t bgr, float alpha) {
    uint32_t r = BGR_R(bgr);
    uint32_t g = BGR_G(bgr);
    uint32_t b = BGR_B(bgr);
    float a = alpha;
    if (a < 0.0f) a = 0.0f;
    if (a > 1.0f) a = 1.0f;
    uint32_t ai = (uint32_t)(a * 255.0f + 0.5f);
    return (ai << 24) | (r << 16) | (g << 8) | b;
}

static void x360Init(Renderer *renderer, DataWin *dataWin) {
    renderer->dataWin = dataWin;
    Matrix4f world;
    Matrix4f_identity(&world);
    renderer->gmlMatrices[MATRIX_WORLD] = world;
    logInfo("X360: native renderer initialized (skeleton)\n");
}

static void x360Destroy(Renderer *renderer) {
    VMBuiltins_resetD3D(renderer);
    X360Renderer *r = (X360Renderer *)renderer;
    free(r->surfaceWidths);
    free(r->surfaceHeights);
    free(r->surfaceExistsFlag);
    free(r);
}

static void x360BeginFrame(Renderer *renderer, int32_t gameW, int32_t gameH, int32_t windowW, int32_t windowH) {
    (void)gameW; (void)gameH; (void)windowW; (void)windowH;
    X360Renderer *r = (X360Renderer *)renderer;
    r->frameActive = false;
    if (!X360_presentBegin())
        return;

    // Platform reports the drawable/present size; resolve width must be a multiple of 32 (1280 is).
    r->frameW = 1280;
    r->frameH = 720;
    xsdk_gpu_set_target((uint32_t)r->frameW, (uint32_t)r->frameH);
    r->frameActive = true;
}

static void x360EndFrameInit(MAYBE_UNUSED Renderer *renderer) {}
static void x360EndFrameEnd(MAYBE_UNUSED Renderer *renderer) {
    // Resolve/present is performed by platformSwapBuffers() after GUI drawing (D-013).
}
static void x360BeginView(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t viewX, MAYBE_UNUSED int32_t viewY, MAYBE_UNUSED int32_t viewW, MAYBE_UNUSED int32_t viewH, MAYBE_UNUSED int32_t portX, MAYBE_UNUSED int32_t portY, MAYBE_UNUSED int32_t portW, MAYBE_UNUSED int32_t portH, MAYBE_UNUSED float viewAngle) {}
static void x360EndView(MAYBE_UNUSED Renderer *renderer) {}
static void x360ApplyProjection(Renderer *renderer, const Matrix4f *viewMatrix, const Matrix4f *projectionMatrix) {
    Renderer_applyProjection(renderer, viewMatrix, projectionMatrix);
}
static void x360BeginGUI(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t guiW, MAYBE_UNUSED int32_t guiH, MAYBE_UNUSED int32_t portX, MAYBE_UNUSED int32_t portY, MAYBE_UNUSED int32_t portW, MAYBE_UNUSED int32_t portH, MAYBE_UNUSED int32_t targetSurfaceId) {}
static void x360SetGuiProjection(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t guiW, MAYBE_UNUSED int32_t guiH, MAYBE_UNUSED int32_t portW, MAYBE_UNUSED int32_t portH, MAYBE_UNUSED bool renderingToUserSurface) {}
static void x360EndGUI(MAYBE_UNUSED Renderer *renderer) {}

static void x360DrawSprite(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float originX, MAYBE_UNUSED float originY, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}
static void x360DrawSpritePart(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex, MAYBE_UNUSED float srcOffX, MAYBE_UNUSED float srcOffY, MAYBE_UNUSED float srcW, MAYBE_UNUSED float srcH, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED float pivotX, MAYBE_UNUSED float pivotY, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}
static void x360DrawSpritePartColor(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex, MAYBE_UNUSED float srcOffX, MAYBE_UNUSED float srcOffY, MAYBE_UNUSED float srcW, MAYBE_UNUSED float srcH, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED float pivotX, MAYBE_UNUSED float pivotY, MAYBE_UNUSED uint32_t color1, MAYBE_UNUSED uint32_t color2, MAYBE_UNUSED uint32_t color3, MAYBE_UNUSED uint32_t color4, MAYBE_UNUSED float alpha) {}
static void x360DrawSpritePos(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex, MAYBE_UNUSED float x1, MAYBE_UNUSED float y1, MAYBE_UNUSED float x2, MAYBE_UNUSED float y2, MAYBE_UNUSED float x3, MAYBE_UNUSED float y3, MAYBE_UNUSED float x4, MAYBE_UNUSED float y4, MAYBE_UNUSED float alpha) {}
static void x360DrawRectangle(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float x1, MAYBE_UNUSED float y1, MAYBE_UNUSED float x2, MAYBE_UNUSED float y2, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha, MAYBE_UNUSED bool outline) {}
static void x360DrawRectangleColor(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float x1, MAYBE_UNUSED float y1, MAYBE_UNUSED float x2, MAYBE_UNUSED float y2, MAYBE_UNUSED uint32_t color1, MAYBE_UNUSED uint32_t color2, MAYBE_UNUSED uint32_t color3, MAYBE_UNUSED uint32_t color4, MAYBE_UNUSED float alpha, MAYBE_UNUSED bool outline) {}
static void x360DrawLine(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float x1, MAYBE_UNUSED float y1, MAYBE_UNUSED float x2, MAYBE_UNUSED float y2, MAYBE_UNUSED float width, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}
static void x360DrawLineColor(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float x1, MAYBE_UNUSED float y1, MAYBE_UNUSED float x2, MAYBE_UNUSED float y2, MAYBE_UNUSED float width, MAYBE_UNUSED uint32_t color1, MAYBE_UNUSED uint32_t color2, MAYBE_UNUSED float alpha) {}
static void x360DrawTriangle(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float x1, MAYBE_UNUSED float y1, MAYBE_UNUSED float x2, MAYBE_UNUSED float y2, MAYBE_UNUSED float x3, MAYBE_UNUSED float y3, MAYBE_UNUSED uint32_t color1, MAYBE_UNUSED uint32_t color2, MAYBE_UNUSED uint32_t color3, MAYBE_UNUSED float alpha, MAYBE_UNUSED bool outline) {}
static void x360DrawText(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED const char *text, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED float lineSeparation) {}
static void x360DrawTextColor(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED const char *text, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED int32_t c1, MAYBE_UNUSED int32_t c2, MAYBE_UNUSED int32_t c3, MAYBE_UNUSED int32_t c4, MAYBE_UNUSED float alpha, MAYBE_UNUSED float lineSeparation) {}
static void x360DrawTextUI(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED const char *text, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED int32_t c1, MAYBE_UNUSED int32_t c2, MAYBE_UNUSED int32_t c3, MAYBE_UNUSED int32_t c4, MAYBE_UNUSED float alpha, MAYBE_UNUSED float lineSeparation) {}
static void x360Flush(MAYBE_UNUSED Renderer *renderer) {}
static void x360ClearScreen(MAYBE_UNUSED Renderer *renderer, uint32_t color, float alpha) {
    (void)x360_pack_bgr_alpha(color, alpha);
    // TODO(M3): clear eDRAM colour target (and depth when enabled). A resolve will clear
    // to X360_EDRAM_CLEAR_ARGB by default; explicit mid-frame clears need a draw or a
    // resolve/rebind strategy that preserves eDRAM state correctly.
}

static int32_t x360CreateSpriteFromSurface(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED int32_t x, MAYBE_UNUSED int32_t y, MAYBE_UNUSED int32_t w, MAYBE_UNUSED int32_t h, MAYBE_UNUSED bool removeback, MAYBE_UNUSED bool smooth, MAYBE_UNUSED int32_t xorig, MAYBE_UNUSED int32_t yorig) { return -1; }
static void x360DeleteSprite(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t spriteIndex) {}

static BlendFactors x360GpuGetBlendFactors(Renderer *renderer) { return ((X360Renderer *)renderer)->blendFactors; }
static int32_t x360GpuGetBlendMode(Renderer *renderer) { return ((X360Renderer *)renderer)->blendMode; }
static void x360GpuSetBlendMode(Renderer *renderer, int32_t mode) { ((X360Renderer *)renderer)->blendMode = mode; }
static void x360GpuSetBlendModeExt(Renderer *renderer, int32_t sfactor, int32_t dfactor, int32_t sfactor_alpha, int32_t dfactor_alpha) {
    X360Renderer *r = (X360Renderer *)renderer;
    r->blendFactors.src = sfactor; r->blendFactors.dst = dfactor;
    r->blendFactors.srcAlpha = sfactor_alpha; r->blendFactors.dstAlpha = dfactor_alpha;
}
static void x360GpuSetBlendEnable(Renderer *renderer, bool enable) { ((X360Renderer *)renderer)->blendEnable = enable; }
static void x360GpuSetAlphaTestEnable(Renderer *renderer, bool enable) { ((X360Renderer *)renderer)->alphaTestEnable = enable; }
static bool x360GpuGetAlphaTestEnable(Renderer *renderer) { return ((X360Renderer *)renderer)->alphaTestEnable; }
static void x360GpuSetAlphaTestRef(Renderer *renderer, uint8_t ref) { ((X360Renderer *)renderer)->alphaTestRef = ref; }
static void x360GpuSetColorWriteEnable(Renderer *renderer, bool red, bool green, bool blue, bool alpha) {
    X360Renderer *r = (X360Renderer *)renderer; r->colorWriteR = red; r->colorWriteG = green; r->colorWriteB = blue; r->colorWriteA = alpha;
}
static void x360GpuGetColorWriteEnable(Renderer *renderer, bool *red, bool *green, bool *blue, bool *alpha) {
    X360Renderer *r = (X360Renderer *)renderer;
    if (red) *red = r->colorWriteR; if (green) *green = r->colorWriteG; if (blue) *blue = r->colorWriteB; if (alpha) *alpha = r->colorWriteA;
}
static bool x360GpuGetBlendEnable(Renderer *renderer) { return ((X360Renderer *)renderer)->blendEnable; }
static void x360GpuSetTexFilter(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED bool enable) {}
static void x360GpuSetFog(Renderer *renderer, bool enable, uint32_t color, float start, float end) { (void)start; (void)end; X360Renderer *r = (X360Renderer *)renderer; r->fogEnable = enable; r->fogColor = color; }
static void x360DrawTile(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED RoomTile *tile, MAYBE_UNUSED float offsetX, MAYBE_UNUSED float offsetY) {}
static void x360DrawSpriteTiled(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex, MAYBE_UNUSED float originX, MAYBE_UNUSED float originY, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED bool tileX, MAYBE_UNUSED bool tileY, MAYBE_UNUSED float roomW, MAYBE_UNUSED float roomH, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}
static void x360PrimitiveBegin(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t kind) {}
static void x360PrimitiveBeginTexture(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t kind, MAYBE_UNUSED int32_t texture) {}
static void x360PrimitiveEnd(MAYBE_UNUSED Renderer *renderer) {}
static void x360DrawVertex(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float z, MAYBE_UNUSED uint32_t colour, MAYBE_UNUSED float alpha, MAYBE_UNUSED float u, MAYBE_UNUSED float v) {}
static void x360DrawVertexBuffer(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED VertexBuffer *buffer, MAYBE_UNUSED int32_t primitive, MAYBE_UNUSED int32_t texture, MAYBE_UNUSED int32_t offset, MAYBE_UNUSED int32_t count) {}

static int32_t x360CreateSurface(Renderer *renderer, int32_t width, int32_t height) {
    X360Renderer *r = (X360Renderer *)renderer; uint32_t id = r->surfaceCount; x360EnsureSurfaceCapacity(r, id + 1);
    r->surfaceWidths[id] = width; r->surfaceHeights[id] = height; r->surfaceExistsFlag[id] = true; return (int32_t)id;
}
static bool x360SurfaceExists(Renderer *renderer, int32_t surfaceID) {
    X360Renderer *r = (X360Renderer *)renderer; if (surfaceID < 0 || (uint32_t)surfaceID >= r->surfaceCount) return false; return r->surfaceExistsFlag[surfaceID];
}
static bool x360SetRenderTarget(MAYBE_UNUSED Renderer *renderer, int32_t surfaceID, MAYBE_UNUSED bool implicitApplicationSurface) {
    if (surfaceID == APPLICATION_SURFACE_ID || surfaceID == RENDER_TARGET_HOST_FRAMEBUFFER) return true; return x360SurfaceExists(renderer, surfaceID);
}
static int32_t x360EnsureApplicationSurface(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t width, MAYBE_UNUSED int32_t height) { return APPLICATION_SURFACE_ID; }
static float x360GetSurfaceWidth(Renderer *renderer, int32_t surfaceID) {
    X360Renderer *r = (X360Renderer *)renderer; if (surfaceID < 0 || (uint32_t)surfaceID >= r->surfaceCount || !r->surfaceExistsFlag[surfaceID]) return 0.0f; return (float)r->surfaceWidths[surfaceID];
}
static float x360GetSurfaceHeight(Renderer *renderer, int32_t surfaceID) {
    X360Renderer *r = (X360Renderer *)renderer; if (surfaceID < 0 || (uint32_t)surfaceID >= r->surfaceCount || !r->surfaceExistsFlag[surfaceID]) return 0.0f; return (float)r->surfaceHeights[surfaceID];
}
static void x360DrawSurface(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED int32_t srcLeft, MAYBE_UNUSED int32_t srcTop, MAYBE_UNUSED int32_t srcWidth, MAYBE_UNUSED int32_t srcHeight, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}
static void x360DrawSurfaceColor(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED int32_t srcLeft, MAYBE_UNUSED int32_t srcTop, MAYBE_UNUSED int32_t srcWidth, MAYBE_UNUSED int32_t srcHeight, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float angleDeg, MAYBE_UNUSED uint32_t color1, MAYBE_UNUSED uint32_t color2, MAYBE_UNUSED uint32_t color3, MAYBE_UNUSED uint32_t color4, MAYBE_UNUSED float alpha) {}
static void x360DrawSurfaceTiled(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED float x, MAYBE_UNUSED float y, MAYBE_UNUSED float xscale, MAYBE_UNUSED float yscale, MAYBE_UNUSED float roomW, MAYBE_UNUSED float roomH, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}
static void x360SurfaceResize(Renderer *renderer, int32_t surfaceID, int32_t width, int32_t height) {
    X360Renderer *r = (X360Renderer *)renderer; if (surfaceID < 0 || (uint32_t)surfaceID >= r->surfaceCount || !r->surfaceExistsFlag[surfaceID]) return; r->surfaceWidths[surfaceID] = width; r->surfaceHeights[surfaceID] = height;
}
static void x360SurfaceFree(Renderer *renderer, int32_t surfaceID) {
    X360Renderer *r = (X360Renderer *)renderer; if (surfaceID < 0 || (uint32_t)surfaceID >= r->surfaceCount) return; r->surfaceExistsFlag[surfaceID] = false; r->surfaceWidths[surfaceID] = 0; r->surfaceHeights[surfaceID] = 0;
}
static void x360SurfaceCopy(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t destSurfaceID, MAYBE_UNUSED int32_t destX, MAYBE_UNUSED int32_t destY, MAYBE_UNUSED int32_t srcSurfaceID, MAYBE_UNUSED int32_t srcX, MAYBE_UNUSED int32_t srcY, MAYBE_UNUSED int32_t srcW, MAYBE_UNUSED int32_t srcH, MAYBE_UNUSED bool part) {}
static bool x360SurfaceGetPixels(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED uint8_t *outRGBA) { return false; }
static bool x360SurfaceSetPixels(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED const uint8_t *rgba) { return false; }
static void x360SurfaceUploadPixels(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID, MAYBE_UNUSED int32_t w, MAYBE_UNUSED int32_t h, MAYBE_UNUSED const uint8_t *rgba) {}
static void x360DrawTiledPart(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex, MAYBE_UNUSED int32_t srcX, MAYBE_UNUSED int32_t srcY, MAYBE_UNUSED int32_t srcW, MAYBE_UNUSED int32_t srcH, MAYBE_UNUSED float dstX, MAYBE_UNUSED float dstY, MAYBE_UNUSED float dstW, MAYBE_UNUSED float dstH, MAYBE_UNUSED uint32_t color, MAYBE_UNUSED float alpha) {}

static void x360GpuSetShader(Renderer *renderer, int32_t shaderIndex) { renderer->currentShader = shaderIndex; }
static void x360GpuResetShader(Renderer *renderer) { renderer->currentShader = -1; }
static int32_t x360ShaderGetUniform(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t shaderIndex, MAYBE_UNUSED char *uniform) { return -1; }
static int32_t x360ShaderGetSamplerIndex(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t shaderIndex, MAYBE_UNUSED char *uniform) { return -1; }
static void x360ShaderSetUniformF(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t handle, MAYBE_UNUSED int32_t count, MAYBE_UNUSED float v1, MAYBE_UNUSED float v2, MAYBE_UNUSED float v3, MAYBE_UNUSED float v4) {}
static void x360ShaderSetUniformFArray(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t handle, MAYBE_UNUSED float *values, MAYBE_UNUSED uint32_t count) {}
static void x360ShaderSetUniformI(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t handle, MAYBE_UNUSED int32_t count, MAYBE_UNUSED int32_t v1, MAYBE_UNUSED int32_t v2, MAYBE_UNUSED int32_t v3, MAYBE_UNUSED int32_t v4) {}
static uint32_t x360SpriteGetTexture(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t tpagIndex) { return 0; }
static uint32_t x360SurfaceGetTexture(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t surfaceID) { return 0; }
static float x360TextureGetTexelWidth(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED uint32_t texID) { (void)renderer; (void)texID; return 1.0f; }
static float x360TextureGetTexelHeight(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED uint32_t texID) { (void)renderer; (void)texID; return 1.0f; }
static bool x360TextureGetUVs(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED uint32_t texID, MAYBE_UNUSED float *outUVs) { (void)renderer; (void)texID; (void)outUVs; return false; }
static void x360TextureSetStage(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t slot, MAYBE_UNUSED uint32_t texID) {}
static bool x360ShaderIsCompiled(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED int32_t shader) { (void)renderer; (void)shader; return false; }
static bool x360ShadersSupported(void) { return false; }
static void x360SetMatrix(Renderer *renderer, int32_t matrixType, Matrix4f matrix) { if (matrixType >= 0 && matrixType < MATRICES_MAX) renderer->gmlMatrices[matrixType] = matrix; }
static void x360SetDepthState(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED bool test, MAYBE_UNUSED bool write, MAYBE_UNUSED bool cull) {}
static void x360ClearDepth(MAYBE_UNUSED Renderer *renderer, MAYBE_UNUSED float depth) {}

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
    x360Vtable.drawTile = x360DrawTile;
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
    x360Vtable.drawTiledPart = x360DrawTiledPart;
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
    r->frameW = 1280;
    r->frameH = 720;
    r->frameActive = false;

    return (Renderer *)r;
}
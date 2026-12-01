#include "RSDK/Core/RetroEngine.hpp"
#include "RSDK/Graphics/CTR/C3DPresent.hpp"

#if RETRO_PLATFORM == RETRO_3DS

#include <3ds.h>
#include <citro3d.h>
#include <string.h>

#include "present_shbin.h"

using namespace RSDK;

enum { TOP_W = 400, BOTTOM_W = 320, SCREEN_H = 240, TEX_W = 512, TEX_H = 256 };

struct Vertex {
    float x, y, z, u, v;
};

static bool sReady, sFailed, sCore, sCoreFailed;
static C3D_RenderTarget *sTarget;
static C3D_RenderTarget *sBottomTarget;
static C3D_Tex sTex;
static DVLB_s *sDvlb;
static shaderProgram_s sProgram;
static int sProjLoc;
static C3D_Mtx sProj;
static C3D_Mtx sBottomProj;
static void *sStaging; // VRAM is not writable by the CPU from an installed title, define a linear memory buffer
static Vertex *sQuad;       // top screen, in screen pixels
static Vertex *sBottomQuad; // bottom screen, in screen pixels
static C3D_BufInfo sTopBuf;
static C3D_BufInfo sBottomBuf;
static C3D_AttrInfo sAttr;

void C3DPresent::ShutdownCore()
{
    if (!sCore)
        return;
    C3D_FrameSync(); // the last frame's commands and transfers are done
    if (sTarget) {
        C3D_RenderTargetDelete(sTarget);
        sTarget = NULL;
    }
    if (sBottomTarget) {
        C3D_RenderTargetDelete(sBottomTarget);
        sBottomTarget = NULL;
    }
    if (sTex.data)
        C3D_TexDelete(&sTex);
    if (sDvlb) {
        DVLB_Free(sDvlb);
        sDvlb = NULL;
    }
    if (sStaging) {
        linearFree(sStaging);
        sStaging = NULL;
    }
    if (sQuad) {
        linearFree(sQuad);
        sQuad = NULL;
    }
    if (sBottomQuad) {
        linearFree(sBottomQuad);
        sBottomQuad = NULL;
    }
    C3D_Fini();
    sCore = sReady = false;
}

void *C3DPresent::Staging() { return sStaging; }

bool C3DPresent::InitCore()
{
    if (sCore)
        return true;
    if (sCoreFailed)
        return false;
    sCoreFailed = true;
    // The GPU command buffer must hold the renderer's 3D scene state and batched 2D commands.
    if (!C3D_Init(0x20000)) {
        PrintLog(PRINT_NORMAL, "CTR GPU renderer: Citro3D initialization failed; using the software renderer");
        return false;
    }
    sCore       = true;
    sCoreFailed = false;
    return true;
}

bool C3DPresent::Init()
{
    if (sReady)
        return true;
    if (sFailed)
        return false; // If failed, do not retry
    sFailed = true;
    if (!InitCore())
        return false;

    // With a depth buffer for the GPU renderer's 3D scenes.
    sTarget = C3D_RenderTargetCreate(SCREEN_H, TOP_W, GPU_RB_RGB565, GPU_RB_DEPTH24_STENCIL8);
    if (!sTarget) {
        PrintLog(PRINT_NORMAL, "CTR GPU renderer: could not create the top-screen render target");
        return false;
    }
    C3D_RenderTargetSetOutput(sTarget, GFX_TOP, GFX_LEFT,
                              GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |
                                  GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    sBottomTarget = C3D_RenderTargetCreate(SCREEN_H, BOTTOM_W, GPU_RB_RGB565, GPU_RB_DEPTH24_STENCIL8);
    if (!sBottomTarget) {
        PrintLog(PRINT_NORMAL, "CTR GPU renderer: could not create the bottom-screen render target");
        return false;
    }
    C3D_RenderTargetSetOutput(sBottomTarget, GFX_BOTTOM, GFX_LEFT,
                              GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |
                                  GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));

    if (!C3D_TexInitVRAM(&sTex, TEX_W, TEX_H, GPU_RGB565)) {
        PrintLog(PRINT_NORMAL, "CTR GPU renderer: could not allocate the presentation texture");
        return false;
    }
    C3D_TexSetFilter(&sTex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&sTex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

    sStaging = linearAlloc(TEX_W * TEX_H * 2);
    if (sStaging)
        memset(sStaging, 0, TEX_W * TEX_H * 2);
    sQuad       = (Vertex *)linearAlloc(4 * sizeof(Vertex));
    sBottomQuad = (Vertex *)linearAlloc(4 * sizeof(Vertex));
    if (!sStaging || !sQuad || !sBottomQuad) {
        PrintLog(PRINT_NORMAL, "CTR GPU renderer: could not allocate presentation buffers");
        return false;
    }

    // Positions are screen pixels (y down). The PICA samples memory row 0 at v = 1 and the last row of the texture
    // (255) at v = 0, so the picture (rows 0..239 of 256) runs from v = 1 at the top of the screen down to
    // v = 1 - 240/256 at the bottom.
    const int topWidth = screens[0].size.x ? screens[0].size.x : TOP_W;
    const float u = (float)topWidth / TEX_W, v = (float)SCREEN_H / TEX_H;
    const float vBottom = 1.0f - v;
    sQuad[0] = { 0, 0, 0.5f, 0, 1.0f };
    sQuad[1] = { 0, (float)SCREEN_H, 0.5f, 0, vBottom };
    sQuad[2] = { (float)topWidth, 0, 0.5f, u, 1.0f };
    sQuad[3] = { (float)topWidth, (float)SCREEN_H, 0.5f, u, vBottom };
    sBottomQuad[0] = { 0, 0, 0.5f, 0, 1.0f };
    sBottomQuad[1] = { 0, (float)SCREEN_H, 0.5f, 0, vBottom };
    sBottomQuad[2] = { (float)BOTTOM_W, 0, 0.5f, (float)BOTTOM_W / TEX_W, 1.0f };
    sBottomQuad[3] = { (float)BOTTOM_W, (float)SCREEN_H, 0.5f, (float)BOTTOM_W / TEX_W, vBottom };

    sDvlb = DVLB_ParseFile((u32 *)present_shbin, sizeof(present_shbin));
    if (!sDvlb) {
        PrintLog(PRINT_NORMAL, "CTR GPU renderer: could not load the presentation shader");
        return false;
    }
    shaderProgramInit(&sProgram);
    shaderProgramSetVsh(&sProgram, &sDvlb->DVLE[0]);
    C3D_BindProgram(&sProgram);
    sProjLoc = shaderInstanceGetUniformLocation(sProgram.vertexShader, "projection");

    AttrInfo_Init(&sAttr);
    AttrInfo_AddLoader(&sAttr, 0, GPU_FLOAT, 3); // position
    AttrInfo_AddLoader(&sAttr, 1, GPU_FLOAT, 2); // texture coordinates
    C3D_SetAttrInfo(&sAttr);

    BufInfo_Init(&sTopBuf);
    BufInfo_Add(&sTopBuf, sQuad, sizeof(Vertex), 2, 0x10);
    BufInfo_Init(&sBottomBuf);
    BufInfo_Add(&sBottomBuf, sBottomQuad, sizeof(Vertex), 2, 0x10);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, (GPU_TEVSRC)0, (GPU_TEVSRC)0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);

    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_CullFace(GPU_CULL_NONE);
    Mtx_OrthoTilt(&sProj, 0.0f, (float)topWidth, (float)SCREEN_H, 0.0f, 0.0f, 1.0f, true);
    Mtx_OrthoTilt(&sBottomProj, 0.0f, (float)BOTTOM_W, (float)SCREEN_H, 0.0f, 0.0f, 1.0f, true);

    sReady  = true;
    sFailed = false;
    return true;
}

bool C3DPresent::Ready() { return sReady; }
void *C3DPresent::Target() { return sTarget; }
void *C3DPresent::Projection() { return &sProj; }

namespace
{

// Copies a set of row into the staging buffer to be then transfered to the GPU
void UploadPicture(const unsigned short *src, int pitch, int width)
{
    if (width > TEX_W)
        width = TEX_W;
    unsigned short *dst = (unsigned short *)sStaging;
    for (int y = 0; y < SCREEN_H; ++y)
        memcpy(dst + y * TEX_W, src + y * pitch, (size_t)width * 2);
    GSPGPU_FlushDataCache(sStaging, TEX_W * TEX_H * 2);

    C3D_SyncDisplayTransfer((u32 *)sStaging, GX_BUFFER_DIM(TEX_W, TEX_H), (u32 *)sTex.data, GX_BUFFER_DIM(TEX_W, TEX_H),
                            GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |
                                GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
}

// The presentation pipeline: GPU work from the 2D/3D renderer may have changed the shared Citro3D state.
void BindPresentState(C3D_BufInfo *buf)
{
    C3D_BindProgram(&sProgram);
    C3D_SetAttrInfo(&sAttr);
    C3D_SetBufInfo(buf);
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, (GPU_TEVSRC)0, (GPU_TEVSRC)0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_TexBind(0, &sTex);
}

void DrawPicture(C3D_RenderTarget *target, C3D_BufInfo *buf, const C3D_Mtx *proj)
{
    C3D_FrameBegin(0);
    C3D_FrameDrawOn(target);
    BindPresentState(buf);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, sProjLoc, (C3D_Mtx *)proj);
    C3D_DrawArrays(GPU_TRIANGLE_STRIP, 0, 4);
    C3D_FrameEnd(0);
}

} // namespace

void C3DPresent::Present(const unsigned short *src, int pitch, int width)
{
    if (!sReady || !src || width <= 0)
        return;
    if (width > TEX_W)
        width = TEX_W;

    UploadPicture(src, pitch, width);
    const float u = (float)width / TEX_W;
    sQuad[0].u = sQuad[1].u = 0;
    sQuad[2].u = sQuad[3].u = u;
    sQuad[2].x = sQuad[3].x = (float)width;
    DrawPicture(sTarget, &sTopBuf, &sProj);
}

void C3DPresent::PresentBottom(const unsigned short *src, int pitch, int width)
{
    if (!sReady || !src || width <= 0)
        return;
    if (width > TEX_W)
        width = TEX_W;

    UploadPicture(src, pitch, width);
    const float u = (float)width / TEX_W;
    sBottomQuad[0].u = sBottomQuad[1].u = 0;
    sBottomQuad[2].u = sBottomQuad[3].u = u;
    sBottomQuad[2].x = sBottomQuad[3].x = (float)width;
    DrawPicture(sBottomTarget, &sBottomBuf, &sBottomProj);
}

void C3DPresent::PresentBottomBackground()
{
    if (!sReady)
        return;
    C3D_FrameBegin(0);
    C3D_FrameDrawOn(sBottomTarget);
    // The clear colour is a pixel in the target's format: RGB565 black is 0, not the RGBA8 opaque black 0x000000FF
    // (whose low 16 bits would be a bright blue).
    C3D_RenderTargetClear(sBottomTarget, C3D_CLEAR_COLOR, 0x00000000, 0);
    C3D_FrameEnd(0);
}

#endif

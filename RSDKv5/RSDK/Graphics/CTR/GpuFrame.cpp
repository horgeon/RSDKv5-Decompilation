#include "RSDK/Core/RetroEngine.hpp"
#include "RSDK/Graphics/CTR/GpuFrame.hpp"
#include "RSDK/Graphics/CTR/GpuFrameCmd.hpp"
#include "RSDK/Graphics/CTR/GpuRender.hpp"
#include "RSDK/Graphics/CTR/GpuScene3D.hpp"

#if RETRO_PLATFORM == RETRO_3DS

#include <string.h>

using namespace RSDK;

bool GpuFrame::lineBufDirty = true;
bool GpuFrame::active;
bool GpuFrame::pending;
bool GpuFrame::bottomScreenActive;
bool GpuFrame::drawingBottom;
unsigned GpuFrame::contentVersion;

// Whether the top screen was being recorded when the game switched to the bottom screen.
static bool sTopRecording;

using namespace RSDK::GpuFrame;

namespace
{

unsigned MAX_CMDS, ARENA_SIZE;

Cmd *sCmds;
uint8 *sArena;
unsigned sCount, sArenaUsed;
uint8 sLineBuf[SCREEN_YSIZE];
int16 sEndClip[4];

// Allocate as big as a buffer as we can
bool Alloc()
{
    static bool failed;
    if (sCmds)
        return true;
    if (failed)
        return false;
    static const unsigned kSizes[][2] = { { 8192, 384 * 1024 }, { 4096, 256 * 1024 }, { 2048, 96 * 1024 } };
    for (const auto &sz : kSizes) {
        sCmds  = (Cmd *)malloc(sz[0] * sizeof(Cmd));
        sArena = (uint8 *)malloc(sz[1]);
        if (sCmds && sArena) {
            MAX_CMDS = sz[0], ARENA_SIZE = sz[1];
            return true;
        }
        free(sCmds);
        free(sArena);
        sCmds  = NULL;
        sArena = NULL;
    }
    failed = true;
    PrintLog(PRINT_NORMAL, "CTR GPU renderer: command buffers unavailable; using the software renderer");
    return false;
}

// Returns NULL when the buffers are full (caller should then draw immediately).
Cmd *NewCmd(CmdType type, uint32 arenaBytes = 0)
{
    if (sCount >= MAX_CMDS || sArenaUsed + arenaBytes > ARENA_SIZE) {
        GpuFrame::Hazard("COMMAND LIMIT");
        return NULL;
    }
    Cmd *c = &sCmds[sCount++];
    memset(c, 0, sizeof(*c));
    c->type    = type;
    c->clip[0] = (int16)currentScreen->clipBound_X1;
    c->clip[1] = (int16)currentScreen->clipBound_Y1;
    c->clip[2] = (int16)currentScreen->clipBound_X2;
    c->clip[3] = (int16)currentScreen->clipBound_Y2;
    c->pos[0]    = currentScreen->position.x;
    c->pos[1]    = currentScreen->position.y;
    c->arena     = sArenaUsed;
    c->arenaSize = arenaBytes;
    sArenaUsed += (arenaBytes + 3) & ~3u;
    return c;
}

// Update our copy of line buffer when the game is rewriting it during drawing.
bool SyncLineBuffer()
{
    if (!lineBufDirty)
        return true;
    lineBufDirty = false;
    if (!memcmp(sLineBuf, gfxLineBuffer, sizeof(sLineBuf)))
        return true;
    Cmd *c = NewCmd(CMD_LINEBUF, sizeof(sLineBuf));
    if (!c)
        return false;
    memcpy(sArena + c->arena, gfxLineBuffer, sizeof(sLineBuf));
    memcpy(sLineBuf, gfxLineBuffer, sizeof(sLineBuf));
    return true;
}

Cmd *BeginCmd(CmdType type, uint32 arenaBytes = 0)
{
    if (!SyncLineBuffer())
        return NULL;
    return NewCmd(type, arenaBytes);
}

void SetClip(const int16 *clip)
{
    currentScreen->clipBound_X1 = clip[0];
    currentScreen->clipBound_Y1 = clip[1];
    currentScreen->clipBound_X2 = clip[2];
    currentScreen->clipBound_Y2 = clip[3];
}

} // namespace

void GpuFrame::Begin()
{
    active = false;
    pending = false;
    bottomScreenActive = false;
    drawingBottom      = false;
    sTopRecording      = false;
    // The bottom screen is drawn by the game into screens[1]; anything it does not cover stays black.
    memset(screens[1].frameBuffer, 0, (size_t)screens[1].pitch * screens[1].size.y * sizeof(uint16));
    GpuScene3D::BeginFrame();
    if (videoSettings.screenCount != 1 || !Alloc())
        return;
    sCount     = 0;
    sArenaUsed = 0;
    memcpy(sLineBuf, gfxLineBuffer, sizeof(sLineBuf));
    lineBufDirty = false;
    // The stream starts by setting the line buffer the frame starts with.
    Cmd *c = NewCmd(CMD_LINEBUF, sizeof(sLineBuf));
    if (!c)
        return;
    memcpy(sArena + c->arena, sLineBuf, sizeof(sLineBuf));
    active    = true;
    pending   = false;
}

void GpuFrame::BeginBottom()
{
    if (!drawingBottom) {
        sTopRecording = active;
        active        = false;
        drawingBottom = true;
    }
    bottomScreenActive = true;
}

void GpuFrame::EndBottom()
{
    if (!drawingBottom)
        return;
    drawingBottom = false;
    active        = sTopRecording;
    sTopRecording = false;
}

void GpuFrame::End()
{
    if (!active)
        return;
    active = false;
    sEndClip[0] = (int16)screens[0].clipBound_X1;
    sEndClip[1] = (int16)screens[0].clipBound_Y1;
    sEndClip[2] = (int16)screens[0].clipBound_X2;
    sEndClip[3] = (int16)screens[0].clipBound_Y2;
    pending = sCount > 1;
}

void GpuFrame::Shutdown()
{
    active = pending = bottomScreenActive = drawingBottom = false;
    sTopRecording = false;
    free(sCmds);
    free(sArena);
    sCmds = NULL;
    sArena = NULL;
    MAX_CMDS = ARENA_SIZE = sCount = sArenaUsed = 0;
}

void GpuFrame::Hazard(const char *why)
{
    (void)why;
    // The bottom screen is never recorded: a hazard there must not replay the top screen's pending commands.
    if (drawingBottom)
        return;
    if (active) {
        sEndClip[0] = (int16)screens[0].clipBound_X1;
        sEndClip[1] = (int16)screens[0].clipBound_Y1;
        sEndClip[2] = (int16)screens[0].clipBound_X2;
        sEndClip[3] = (int16)screens[0].clipBound_Y2;
    }
    active  = false;
    pending = sCount > 1;
    Flush();
}

void GpuFrame::Flush()
{
    if (!pending)
        return;
    pending = false;
    active  = false;
    ScreenInfo *const keepScreen = currentScreen;
    currentScreen                = &screens[0];
    for (unsigned i = 0; i < sCount; ++i) {
        const Cmd &c = sCmds[i];
        const int32 *p = c.p;
        if (c.type == CMD_LINEBUF) {
            memcpy(gfxLineBuffer, sArena + c.arena, sizeof(sLineBuf));
            continue;
        }
        SetClip(c.clip);
        currentScreen->position.x = c.pos[0];
        currentScreen->position.y = c.pos[1];
        switch (c.type) {
            case CMD_FILL: FillScreen((uint32)p[0], p[1], p[2], p[3]); break;
            case CMD_LINE: DrawLine(p[0], p[1], p[2], p[3], (uint32)p[4], p[5], p[6], p[7]); break;
            case CMD_RECT: DrawRectangle(p[0], p[1], p[2], p[3], (uint32)p[4], p[5], p[6], p[7]); break;
            case CMD_CIRCLE: DrawCircle(p[0], p[1], p[2], (uint32)p[3], p[4], p[5], p[6]); break;
            case CMD_CIRCLE_OUTLINE: DrawCircleOutline(p[0], p[1], p[2], p[3], (uint32)p[4], p[5], p[6], p[7]); break;
            case CMD_FACE: DrawFace((Vector2 *)(sArena + c.arena), p[0], p[1], p[2], p[3], p[4], p[5]); break;
            case CMD_BLENDED_FACE: {
                Vector2 *v      = (Vector2 *)(sArena + c.arena);
                uint32 *colors = (uint32 *)(sArena + c.arena + p[0] * sizeof(Vector2));
                DrawBlendedFace(v, colors, p[0], p[1], p[2]);
                break;
            }
            case CMD_SCENE3D: GpuScene3D::Replay(sArena + c.arena); break;
            case CMD_FACES: {
                const uint8 *at = sArena + c.arena;
                for (int32 f = 0; f < p[0]; ++f) {
                    const int32 n = ((const int32 *)at)[0], rgb = ((const int32 *)at)[1];
                    DrawFace((Vector2 *)(at + 8), n, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, p[1], p[2]);
                    at += 8 + n * sizeof(Vector2);
                }
                break;
            }
            case CMD_BLENDED_FACES: {
                const uint8 *at = sArena + c.arena;
                for (int32 f = 0; f < p[0]; ++f) {
                    const int32 n = *(const int32 *)at;
                    DrawBlendedFace((Vector2 *)(at + 4), (uint32 *)(at + 4 + n * sizeof(Vector2)), n, p[1], p[2]);
                    at += 4 + n * (sizeof(Vector2) + sizeof(uint32));
                }
                break;
            }
            case CMD_SPRITE: DrawSpriteFlipped(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9]); break;
            case CMD_ROTO: DrawSpriteRotozoom(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], (int16)p[11], p[12], p[13], p[14]); break;
            case CMD_LAYER: {
                TileLayer *layer = (TileLayer *)(uintptr_t)p[0];
                // The scanline table the layer's draw reads was filled by ProcessParallax just before the call;
                // later layers overwrote it, so the copy taken then goes back.
                const int y1 = c.clip[1], y2 = c.clip[3];
                if (y2 > y1)
                    memcpy(&scanlines[y1], sArena + c.arena, (size_t)(y2 - y1) * sizeof(ScanlineInfo));
                switch (c.kind) {
                    case LAYER_HSCROLL: DrawLayerHScroll(layer); break;
                    case LAYER_VSCROLL: DrawLayerVScroll(layer); break;
                    case LAYER_ROTOZOOM: DrawLayerRotozoom(layer); break;
                    case LAYER_BASIC: DrawLayerBasic(layer); break;
                    default: break;
                }
                break;
            }
            default: break;
        }
    }
    SetClip(sEndClip);
    currentScreen = keepScreen;
    sCount = sArenaUsed = 0;
}

bool GpuFrame::Present()
{
    if (pending) {
        const Stream stream = { sCmds, sCount, sArena };
        if (GpuRender::Render(stream)) {
            pending = false;
            sCount = sArenaUsed = 0;
            return true; // the frame is on screen already
        }
    }
    Flush();
    return false;
}

void GpuFrame::InvalidateContent()
{
    ++contentVersion;
    // While a scene loads the draw lists do not run, so the bottom would keep showing the previous scene's frame
    // (the paused HUD, for instance) under a black top screen. Present it black until the new scene draws.
    memset(screens[1].frameBuffer, 0, (size_t)screens[1].pitch * screens[1].size.y * sizeof(uint16));
    bottomScreenActive = false;
}

uint32 GpuFrame::tileDirty[TILE_COUNT / 32];
bool GpuFrame::tileDirtyAny;

void GpuFrame::TilesChanged(unsigned first, unsigned count)
{
    for (unsigned t = first; t < first + count && t < TILE_COUNT; ++t)
        tileDirty[t >> 5] |= 1u << (t & 31);
    tileDirtyAny = true;
}

// ---------------------------------------------------------------- recording

bool GpuFrame::RecFill(uint32 color, int32 aR, int32 aG, int32 aB)
{
    Cmd *c = BeginCmd(CMD_FILL);
    if (!c)
        return false;
    c->p[0] = (int32)color, c->p[1] = aR, c->p[2] = aG, c->p[3] = aB;
    return true;
}

bool GpuFrame::RecLine(int32 x1, int32 y1, int32 x2, int32 y2, uint32 color, int32 alpha, int32 ink, bool32 sr)
{
    Cmd *c = BeginCmd(CMD_LINE);
    if (!c)
        return false;
    c->p[0] = x1, c->p[1] = y1, c->p[2] = x2, c->p[3] = y2, c->p[4] = (int32)color, c->p[5] = alpha, c->p[6] = ink, c->p[7] = sr;
    return true;
}

bool GpuFrame::RecRect(int32 x, int32 y, int32 w, int32 h, uint32 color, int32 alpha, int32 ink, bool32 sr)
{
    Cmd *c = BeginCmd(CMD_RECT);
    if (!c)
        return false;
    c->p[0] = x, c->p[1] = y, c->p[2] = w, c->p[3] = h, c->p[4] = (int32)color, c->p[5] = alpha, c->p[6] = ink, c->p[7] = sr;
    return true;
}

bool GpuFrame::RecCircle(int32 x, int32 y, int32 r, uint32 color, int32 alpha, int32 ink, bool32 sr)
{
    Cmd *c = BeginCmd(CMD_CIRCLE);
    if (!c)
        return false;
    c->p[0] = x, c->p[1] = y, c->p[2] = r, c->p[3] = (int32)color, c->p[4] = alpha, c->p[5] = ink, c->p[6] = sr;
    return true;
}

bool GpuFrame::RecCircleOutline(int32 x, int32 y, int32 ri, int32 ro, uint32 color, int32 alpha, int32 ink, bool32 sr)
{
    Cmd *c = BeginCmd(CMD_CIRCLE_OUTLINE);
    if (!c)
        return false;
    c->p[0] = x, c->p[1] = y, c->p[2] = ri, c->p[3] = ro, c->p[4] = (int32)color, c->p[5] = alpha, c->p[6] = ink, c->p[7] = sr;
    return true;
}

// Add a new face to our command buffer.
// Piggy-back on the last one if it has the same type.
// NULL when the buffers are full.
static uint8 *FaceRecord(CmdType type, uint32 bytes, int32 alpha, int32 ink)
{
    if (!SyncLineBuffer())
        return NULL;
    Cmd *last = sCount ? &sCmds[sCount - 1] : NULL;
    if (last && last->type == type && last->p[1] == alpha && last->p[2] == ink && last->arena + last->arenaSize == sArenaUsed
        && last->clip[0] == currentScreen->clipBound_X1 && last->clip[1] == currentScreen->clipBound_Y1 && last->clip[2] == currentScreen->clipBound_X2
        && last->clip[3] == currentScreen->clipBound_Y2 && last->pos[0] == currentScreen->position.x && last->pos[1] == currentScreen->position.y) {
        if (sArenaUsed + bytes > ARENA_SIZE) {
            GpuFrame::Hazard("ARENA FULL");
            return NULL;
        }
        uint8 *at = sArena + sArenaUsed;
        sArenaUsed += bytes;
        last->arenaSize += bytes;
        ++last->p[0];
        return at;
    }
    Cmd *c = NewCmd(type, bytes);
    if (!c)
        return NULL;
    c->p[0] = 1, c->p[1] = alpha, c->p[2] = ink;
    return sArena + c->arena;
}

bool GpuFrame::RecFace(Vector2 *vertices, int32 n, int32 r, int32 g, int32 b, int32 alpha, int32 ink)
{
    if (n < 0 || n > 64)
        return false; // not recorded: the caller draws it, after a flush
    uint8 *at = FaceRecord(CMD_FACES, 8 + (uint32)n * sizeof(Vector2), alpha, ink);
    if (!at)
        return false;
    int32 *head = (int32 *)at;
    head[0]     = n;
    head[1]     = ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
    memcpy(at + 8, vertices, (size_t)n * sizeof(Vector2));
    return true;
}

bool GpuFrame::RecBlendedFace(Vector2 *vertices, uint32 *colors, int32 n, int32 alpha, int32 ink)
{
    if (n < 0 || n > 64)
        return false;
    uint8 *at = FaceRecord(CMD_BLENDED_FACES, 4 + (uint32)n * (sizeof(Vector2) + sizeof(uint32)), alpha, ink);
    if (!at)
        return false;
    *(int32 *)at = n;
    memcpy(at + 4, vertices, (size_t)n * sizeof(Vector2));
    memcpy(at + 4 + n * sizeof(Vector2), colors, (size_t)n * sizeof(uint32));
    return true;
}

bool GpuFrame::RecSprite(int32 x, int32 y, int32 w, int32 h, int32 sprX, int32 sprY, int32 dir, int32 ink, int32 alpha, int32 sheet)
{
    Cmd *c = BeginCmd(CMD_SPRITE);
    if (!c)
        return false;
    c->p[0] = x, c->p[1] = y, c->p[2] = w, c->p[3] = h, c->p[4] = sprX, c->p[5] = sprY, c->p[6] = dir, c->p[7] = ink, c->p[8] = alpha, c->p[9] = sheet;
    return true;
}

bool GpuFrame::RecRoto(int32 x, int32 y, int32 pivotX, int32 pivotY, int32 w, int32 h, int32 sprX, int32 sprY, int32 scaleX, int32 scaleY, int32 dir,
                       int16 rot, int32 ink, int32 alpha, int32 sheet)
{
    Cmd *c = BeginCmd(CMD_ROTO);
    if (!c)
        return false;
    c->p[0] = x, c->p[1] = y, c->p[2] = pivotX, c->p[3] = pivotY, c->p[4] = w, c->p[5] = h, c->p[6] = sprX, c->p[7] = sprY, c->p[8] = scaleX;
    c->p[9] = scaleY, c->p[10] = dir, c->p[11] = rot, c->p[12] = ink, c->p[13] = alpha, c->p[14] = sheet;
    return true;
}

uint8 *GpuFrame::RecScene3D(uint32 bytes)
{
    Cmd *c = BeginCmd(CMD_SCENE3D, bytes);
    return c ? sArena + c->arena : NULL;
}

bool GpuFrame::RecLayer(TileLayer *layer, int kind)
{
    const int y1 = currentScreen->clipBound_Y1, y2 = currentScreen->clipBound_Y2;
    const unsigned lines = y2 > y1 ? (unsigned)(y2 - y1) : 0;
    Cmd *c = BeginCmd(CMD_LAYER, lines * (unsigned)sizeof(ScanlineInfo));
    if (!c)
        return false;
    c->kind = (uint8)kind;
    c->p[0] = (int32)(uintptr_t)layer;
    if (lines)
        memcpy(sArena + c->arena, &scanlines[y1], lines * sizeof(ScanlineInfo));
    return true;
}

#endif

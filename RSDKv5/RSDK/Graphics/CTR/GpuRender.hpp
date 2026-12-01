#pragma once

#include "RSDK/Graphics/CTR/GpuFrameCmd.hpp"

#if RETRO_PLATFORM == RETRO_3DS

namespace RSDK
{
namespace GpuRender
{

enum Reason {
    REASON_OK,
    REASON_NO_GPU,       // citro3d or the renderer could not start
    REASON_UNSUPPORTED,  // a command the GPU path does not do (the type is in LastUnsupported)
    REASON_INK,          // an ink effect not done yet
    REASON_PALETTE_LINES, // screen lines using different palette banks (the water line)
    REASON_TILE_RANGE,   // tile index outside the atlas
    REASON_ATLAS_FULL,
    REASON_QUAD_LIMIT,
    REASON_SPRITE_SIZE,
    REASON_BAD_DATA,
};

// Render a GpuFrame with the GPU
// true when the frame was drawn on the GPU and presented, false when nothing drawn.
bool Render(const GpuFrame::Stream &stream);
void Shutdown();

} // namespace GpuRender
} // namespace RSDK

#endif

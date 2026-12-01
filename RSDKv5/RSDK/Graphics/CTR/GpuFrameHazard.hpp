#pragma once

// Forward declarations needed by palette code without pulling in the whole engine header.

#if RETRO_PLATFORM == RETRO_3DS

namespace RSDK
{
namespace GpuFrame
{
extern bool active;
extern bool pending;
extern bool lineBufDirty;
void Hazard(const char *why);
} // namespace GpuFrame
} // namespace RSDK

#define GPUFRAME_PALETTE_HAZARD()                                                                                                                    \
    do {                                                                                                                                             \
        if (RSDK::GpuFrame::active || RSDK::GpuFrame::pending)                                                                                       \
            RSDK::GpuFrame::Hazard("PALETTE");                                                                                                       \
    } while (0)

#define GPUFRAME_LINEBUF_CHANGED() (RSDK::GpuFrame::lineBufDirty = true)

#else

#define GPUFRAME_LINEBUF_CHANGED() ((void)0)
#define GPUFRAME_PALETTE_HAZARD()

#endif

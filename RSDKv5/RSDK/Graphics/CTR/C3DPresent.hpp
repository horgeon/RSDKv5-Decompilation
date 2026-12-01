#pragma once

// Copy of internal screen framebuffer using GPU
// Uses textured quad through shaders

#if RETRO_PLATFORM == RETRO_3DS

namespace RSDK
{
namespace C3DPresent
{

// Initializes Citro3D's shared GPU state.
bool InitCore();
// At exit, before gfxExit: waits for the GPU's queued work and releases Citro3D resources.
void ShutdownCore();

bool Init();
bool Ready();

// For the GPU renderer, which draws into the same top-screen target.
struct C3D_RenderTarget_tag;
void *Target(); // C3D_RenderTarget*
void *Projection(); // C3D_Mtx*
// The 512x256 linear staging buffer (16-bit texels): free for the GPU renderer, which does not present through it.
void *Staging();

// Draws `src` (`width`x240 RGB565 with `pitch` pixels per row) on the top screen and presents it.
void Present(const unsigned short *src, int pitch, int width);
// Draws `src` (`width`x240 RGB565 with `pitch` pixels per row) on the bottom screen and presents it.
void PresentBottom(const unsigned short *src, int pitch, int width);
// Clears the bottom screen to black and presents it (no game content this frame).
void PresentBottomBackground();

} // namespace C3DPresent
} // namespace RSDK

#endif

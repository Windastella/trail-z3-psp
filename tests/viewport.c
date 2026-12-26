// Checks for the full-panel PSP viewport geometry and render-height helpers.
#include <assert.h>
#include <stdio.h>
#include "snes/ppu.h"
#include "src/features.h"
#include "src/types.h"

int main(void) {
  // Full-width PSP panel: 480 pixels = 256 + 2 * kPpuExtraLeftRight.
  assert(kPpuExtraLeftRight == 112);
  assert(256 + 2 * kPpuExtraLeftRight == 480);
  // The game-logic widescreen extension follows the PPU side space.
  assert((int)kExtendScreenSide == (int)kPpuExtraLeftRight);

  // Render-height helper matches the frame traversal modes.
  assert(PpuRenderHeight(0) == 224);
  assert(PpuRenderHeight(kPpuRenderFlags_Height240) == 240);
  assert(PpuRenderHeight(kPpuRenderFlags_Height272) == 272);

  // Overscan caps: 240 mode exposes 16 rows, 272 mode exposes 48 (224 + 48).
  assert(PpuExtraBottomMax(kPpuRenderFlags_Height240) == 16);
  assert(PpuExtraBottomMax(kPpuRenderFlags_Height272) == 48);
  assert(224 + PpuExtraBottomMax(kPpuRenderFlags_Height272) == 272);

  puts("Viewport checks passed");
  return 0;
}

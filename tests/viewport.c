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

  // Sprite/ancilla OAM round-trip. The PPU unwraps 9-bit X at 256 + extra, so
  // any screen X inside [-(512 - (256 + extra)), 256 + extra) must encode
  // (9th bit from the full coordinate) and decode back unchanged instead of
  // wrapping at the original 256-pixel viewport.
  {
    int extra = kPpuExtraLeftRight;
    int split = 256 + extra;
    for (int sx = -(512 - split); sx < split; sx++) {
      uint16 ux = (uint16)sx;
      uint8 oamx = (uint8)ux;
      uint8 high = (uint8)((ux >> 8) & 1);
      int dec = oamx + high * 256;
      if (dec >= split)
        dec -= 512;
      assert(dec == sx);
    }
  }

  puts("Viewport checks passed");
  return 0;
}

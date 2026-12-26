
#ifndef ZELDA3_SNES_PPU_H_
#define ZELDA3_SNES_PPU_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "snes/saveload.h"
typedef struct Ppu Ppu;

#include "src/types.h"

typedef struct BgLayer {
  uint16_t hScroll;
  uint16_t vScroll;
  // -- snapshot starts here
  bool tilemapWider;
  bool tilemapHigher;
  uint16_t tilemapAdr;
  // -- snapshot ends here
  uint16_t tileAdr;
} BgLayer;

enum {
  kPpuXPixels = 256 + kPpuExtraLeftRight * 2,
  kPpuTileCacheSize = 512,
};

typedef uint16_t PpuZbufType;

typedef struct PpuTileCacheEnt {
  uint32_t key, fwd, rev;
} PpuTileCacheEnt;

typedef struct PpuPixelPrioBufs {
  // This holds the prio in the upper 8 bits and the color in the lower 8 bits.
  PpuZbufType data[kPpuXPixels];
} PpuPixelPrioBufs;

// One 8-pixel sprite sliver selected for a scanline. The native PSP renderer
// consumes these records instead of rasterizing the software sprite buffer.
// slot: 0..255 = OBJ char table 0, 256..511 = OBJ char table 1,
//       0x8000 | tile = coop player-2 private tile storage.
// flags: bit 0 = horizontal flip, bit 1 = player-2 tile storage.
typedef struct PpuSpriteSliver {
  int16_t x;
  uint16_t slot;
  uint8_t row;
  uint8_t palette;
  uint8_t prio;
  uint8_t flags;
} PpuSpriteSliver;

enum {
  kPpuSpriteSliver_HFlip = 1,
  kPpuSpriteSliver_Player2 = 2,
};

enum {
  kPpuRenderFlags_NewRenderer = 1,
  // Render mode7 upsampled by 4x4
  kPpuRenderFlags_4x4Mode7 = 2,
  // Use 240 height instead of 224
  kPpuRenderFlags_Height240 = 4,
  // Disable sprite render limits
  kPpuRenderFlags_NoSpriteLimits = 8,
  // Use 272 height instead of 224 (PSP fullscreen)
  kPpuRenderFlags_Height272 = 16,
};

// Vertical resolution selected by the render flags (224 default, 240/272 for
// the extended-height modes). Keep in sync with ZeldaDrawPpuFrameWithCallback.
static FORCEINLINE int PpuRenderHeight(uint32_t render_flags) {
  if (render_flags & kPpuRenderFlags_Height272)
    return 272;
  return (render_flags & kPpuRenderFlags_Height240) ? 240 : 224;
}

// Maximum overscan rows below line 224 that may be exposed. The 240-line mode
// exposes 16 rows; the 272-line mode exposes 48.
static FORCEINLINE int PpuExtraBottomMax(uint32_t render_flags) {
  return (render_flags & kPpuRenderFlags_Height272) ? 48 : 16;
}


struct Ppu {
  bool lineHasSprites;
  uint8_t lastBrightnessMult;
  uint8_t lastMosaicModulo;
  uint8_t renderFlags;
  uint32_t renderPitch;
  uint8_t *renderBuffer;
  uint8_t extraLeftCur, extraRightCur, extraLeftRight, extraBottomCur;
  float mode7PerspectiveLow, mode7PerspectiveHigh;

  // TMW / TSW etc
  uint8 screenEnabled[2];
  uint8 screenWindowed[2];
  uint8 mosaicEnabled;
  uint8 mosaicSize;
  // object/sprites
  uint16_t objTileAdr1;
  uint16_t objTileAdr2;
  uint8_t objSize;
  // Window
  uint8_t window1left;
  uint8_t window1right;
  uint8_t window2left;
  uint8_t window2right;
  uint32_t windowsel;

  // color math
  uint8_t clipMode;
  uint8_t preventMathMode;
  bool addSubscreen;
  bool subtractColor;
  bool halfColor;
  uint8 mathEnabled;
  uint8_t fixedColorR, fixedColorG, fixedColorB;
  // settings
  bool forcedBlank;
  uint8_t brightness;
  uint8_t mode;

  // vram access
  uint16_t vramPointer;
  uint16_t vramIncrement;
  bool vramIncrementOnHigh;
  // cgram access
  uint8_t cgramPointer;
  bool cgramSecondWrite;
  uint8_t cgramBuffer;
  // oam access
  uint16_t oamAdr;
  bool oamSecondWrite;
  uint8_t oamBuffer;

  // background layers
  BgLayer bgLayer[4];
  uint8_t scrollPrev;
  uint8_t scrollPrev2;
  
  // mode 7
  int16_t m7matrix[8]; // a, b, c, d, x, y, h, v
  uint8_t m7prev;
  bool m7largeField;
  bool m7charFill;
  bool m7xFlip;
  bool m7yFlip;
  bool m7extBg_always_zero;
  // mode 7 internal
  int32_t m7startX;
  int32_t m7startY;

  uint16_t oam[0x110];
  
  // store 31 extra entries to remove the need for clamp
  uint8_t brightnessMult[32 + 31];
  uint8_t brightnessMultHalf[32 * 2];
  uint16_t cgram[0x100];
  uint8_t mosaicModulo[kPpuXPixels];
  PpuPixelPrioBufs bgBuffers[2];
  PpuPixelPrioBufs objBuffer;
  uint16_t vram[0x8000];
  ScreenPixel colorMap[256];
  ScreenPixel halfAdd[256];
  // Precomputed fixed-color/no-subscreen blend result indexed by
  // [clip_mask][layer][cgram_index]. See PpuBuildBlendMap.
  ScreenPixel blendMap[2][8][256];
  uint32_t paletteVersion;
  uint32_t colorMapPaletteVersion;
  uint32_t blendPaletteVersion;
  uint32_t blendConfigKey;
  bool colorMapValid;
  bool blendMapValid;
  // Per-frame cache of expanded tile rows, keyed by VRAM address and depth.
  PpuTileCacheEnt tileCache[kPpuTileCacheSize];
  uint16_t tileCacheGen;
  uint32_t halfAddKey;
  bool halfAddValid;
  uint8_t halfAddIndex;
  uint8_t activeSprites[128];
  int activeSpriteCount;
  // Separate pose tiles keep the second player out of the game's OAM/VRAM.
  int player2Count;
  uint16_t player2Oam[24], player2Tiles[0x1b0];
  uint8_t player2Sizes[12];
};

Ppu* ppu_init();
void ppu_free(Ppu* ppu);
void ppu_reset(Ppu* ppu);
void ppu_handleVblank(Ppu* ppu);
void ppu_runLine(Ppu* ppu, int line);
// Prepare scanline |line - 1| (mosaic state and sprite evaluation) without
// rasterizing it. |slivers| receives up to 34 selected sprite slivers.
// When |fill_obj_buffer| is false only slivers are produced and the software
// object-pixel buffer is left untouched.
void ppu_prepareLine(Ppu* ppu, int line, PpuSpriteSliver *slivers, int *sliver_count, bool fill_obj_buffer);
// Rasterize scanline |line - 1| with the reference software compositor.
void ppu_renderLineSoftware(Ppu* ppu, int line);
uint8_t ppu_read(Ppu* ppu, uint8_t adr);
void ppu_write(Ppu* ppu, uint8_t adr, uint8_t val);
void ppu_saveload(Ppu *ppu, SaveLoadFunc *func, void *ctx);
void PpuBeginDrawing(Ppu *ppu, uint8_t *buffer, size_t pitch, uint32_t render_flags);

// Returns the current render scale, 1x = 256px, 2x=512px, 4x=1024px
int PpuGetCurrentRenderScale(Ppu *ppu, uint32_t render_flags);

void PpuSetMode7PerspectiveCorrection(Ppu *ppu, int low, int high);
void PpuSetExtraSideSpace(Ppu *ppu, int left, int right, int bottom);

#endif  // ZELDA3_SNES_PPU_H_

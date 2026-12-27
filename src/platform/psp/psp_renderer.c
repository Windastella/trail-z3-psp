#include "../../util.h"
#include "psp_platform.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <psputils.h>
#include <string.h>

#include "../../config.h"
#include "../../coop.h"
#include "../../coop_menu.h"
#include "../../digit_font.h"
#include "../../zelda_rtl.h"
#include "../../../snes/ppu.h"

// Native PSP gameplay renderer.
//
// Live PPU tiles, palettes and selected sprite slivers are drawn with the PSP
// Graphics Engine directly to the backbuffer. Scanlines whose state cannot be
// sampled equivalently by the GE (Mode 7, windows, mosaic, unusual subscreen
// configurations) are composited by the shared reference span renderer into a
// bounded software strip texture and drawn as one quad per contiguous run.

enum {
  kPanelWidth = 480,
  kPanelHeight = 272,
  kBufferStride = 512,
  kFrameBytes = kBufferStride * kPanelHeight * (int)sizeof(uint16),
  kAtlasSize = 512,
  kAtlasTilesPerRow = kAtlasSize / 8,
  kBgAtlasSlots = 4096,
  kBgTileSlots = 3 * 1024,
  kPlayer2BgSlotBase = kBgTileSlots,
  kPlayer2MaxTiles = 27,
  kSpriteAtlasSlots = 4096,
  kSoftStride = 512,
  kSoftHeight = 256,
  kMaxLines = 240,
  kMaxSpritesPerLine = 34,
  kClutPoolSize = 1024,
  kClutEntries = 128,
  kListWords = 262144,
  kTileVerts = 4096,
};

typedef struct PspVertex {
  uint16 u, v;
  int16 x, y, z;
} PspVertex;

typedef struct PspSolidVertex {
  int16 x, y, z;
} PspSolidVertex;

enum {
  kLine_Blank,
  kLine_NativeFixed,
  kLine_Software,
};

// Background/subscreen draw modes. Normal and SubBackdrop/Additive/Subtract
// select the CLUT and blend state used for a native span.
enum {
  kBgDraw_Normal,
  kBgDraw_SubBackdrop,
  kBgDraw_Additive,
  kBgDraw_Subtract,
};

typedef struct PspLineState {
  uint8 kind;
  uint8 screenEnabled[2];
  uint8 mathEnabled;
  uint8 addSubscreen, subtractColor, halfColor;
  uint8 fixedR, fixedG, fixedB;
  uint8 brightness;
  uint8 clipMode, preventMathMode;
  uint8 mosaicEnabled, mosaicSize;
  uint8 extraLeftCur, extraRightCur, extraBottomCur;
  uint8 mode;
  uint8 forcedBlank;
  uint8 subBackdrop;
  uint8 subAdditive;
  uint8 subDark;
  uint32 windowsel;
  BgLayer bgLayer[4];
  uint8 spriteCount;
  PpuSpriteSliver sprites[kMaxSpritesPerLine];
} PspLineState;

typedef struct PspSpan {
  int y0, y1;
  PspLineState *state;
} PspSpan;

typedef struct PspClutKey {
  uint8 layer, palette;
  uint8 brightness, mathEnabled, addSubscreen, subtractColor, halfColor;
  uint8 fixedR, fixedG, fixedB, subDark;
} PspClutKey;

enum {
  kTextureBg = 0,
  kTextureSprite = 1,
  kTextureSoft = 2,
  kTextureNone = -1,
};

static uint16 s_soft[kSoftHeight * kSoftStride] __attribute__((aligned(64)));
static uint8 s_bgAtlas[kAtlasSize * kAtlasSize] __attribute__((aligned(64)));
static uint8 s_sprAtlas[kAtlasSize * kAtlasSize] __attribute__((aligned(64)));
static uint16 s_bgSrc[kBgAtlasSlots][16] __attribute__((aligned(4)));
static uint16 s_sprSrc[kSpriteAtlasSlots][16] __attribute__((aligned(4)));
static uint16 s_bgStamp[kBgAtlasSlots];
static uint16 s_sprStamp[kSpriteAtlasSlots];
static uint8 s_bgRowMask[kBgAtlasSlots];
static uint8 s_sprRowMask[kSpriteAtlasSlots];

typedef struct PspBgEnsureKey {
  uint16 hScroll, vScroll, tilemapAdr, tileAdr, tileRow;
  uint8 wider, higher, valid;
} PspBgEnsureKey;
static PspBgEnsureKey s_bgEnsure[6];
static PspClutKey s_clutKeys[kClutPoolSize];
static uint16 s_clutData[kClutPoolSize][kClutEntries] __attribute__((aligned(64)));
static uint32 s_list[kListWords] __attribute__((aligned(64)));
static PspVertex s_bgVerts[8][kTileVerts];
static PspLineState s_lines[kMaxLines];
static PspSpan s_spans[kMaxLines];

static int s_width;
static int s_viewportX, s_viewportY;
static int s_extraLeftRight;
static int s_rows;
static uint16 s_stampGen;
static int s_bgDirtyMin, s_bgDirtyMax;
static int s_sprDirtyMin, s_sprDirtyMax;
static int s_softMinY, s_softMaxY;
static int s_clutCount;
static int s_spanCount;
static bool s_bgAtlasHashPinned, s_sprAtlasHashPinned;
static int s_boundTex = kTextureNone;
static int s_listBytes;
static bool s_display_enabled;

static void PspApplyBaseState(void) {
  sceGuEnable(GU_SCISSOR_TEST);
  sceGuDisable(GU_DEPTH_TEST);
  sceGuDisable(GU_CULL_FACE);
  sceGuDisable(GU_DITHER);
  sceGuDisable(GU_COLOR_TEST);
  sceGuDisable(GU_BLEND);
  sceGuEnable(GU_TEXTURE_2D);
  sceGuEnable(GU_ALPHA_TEST);
  sceGuAlphaFunc(GU_GREATER, 0, 0xff);
  sceGuTexFilter(GU_NEAREST, GU_NEAREST);
  sceGuTexWrap(GU_CLAMP, GU_CLAMP);
  sceGuTexScale(1.0f, 1.0f);
  sceGuTexOffset(0.0f, 0.0f);
  sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
  sceGuClutMode(GU_PSM_5551, 0, 0xff, 0);
  s_boundTex = kTextureNone;
}

static bool PspRenderer_Init(SDL_Window *window) {
  (void)window;
  s_display_enabled = false;
  sceGuInit();
  sceGuStart(GU_DIRECT, s_list);
  sceGuDrawBuffer(GU_PSM_5551, NULL, kBufferStride);
  sceGuDispBuffer(kPanelWidth, kPanelHeight, (void *)kFrameBytes, kBufferStride);
  sceGuOffset(2048 - kPanelWidth / 2, 2048 - kPanelHeight / 2);
  sceGuViewport(2048, 2048, kPanelWidth, kPanelHeight);
  sceGuScissor(0, 0, kPanelWidth, kPanelHeight);
  PspApplyBaseState();
  sceGuClearColor(0xff000000);
  sceGuClear(GU_COLOR_BUFFER_BIT);
  sceGuFinish();
  sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
  return true;
}

static void PspRenderer_Destroy(void) {
  sceGuDisplay(GU_FALSE);
  sceGuTerm();
  s_display_enabled = false;
}

static void PspRenderer_BeginDraw(int width, int height, uint8 **pixels, int *pitch) {
  (void)width; (void)height;
  // Gameplay renders through PspRenderer_RenderFrame directly. Keep the
  // interface valid for callers that expect the RendererFuncs shape.
  if (pixels) *pixels = NULL;
  if (pitch) *pitch = 0;
}

static void PspRenderer_EndDraw(void) {
}

static uint8 *PspAtlasSlotPtr(uint8 *atlas, int slot) {
  int tx = slot & (kAtlasTilesPerRow - 1);
  int ty = slot >> 6;
  return atlas + (ty * 8) * kAtlasSize + tx * 8;
}

static void PspMarkAtlasDirty(int *dmin, int *dmax, int slot) {
  int tx = slot & (kAtlasTilesPerRow - 1);
  int ty = slot >> 6;
  int start = (ty * 8) * kAtlasSize + tx * 8;
  int end = start + 7 * kAtlasSize + 8;
  if (start < *dmin) *dmin = start;
  if (end > *dmax) *dmax = end;
}

static uint8 PspDecodeTile(uint8 *dst, const uint16 *src, bool depth4, int palette, bool encode) {
  uint8 opaque_rows = 0;
  for (int row = 0; row < 8; row++) {
    uint16 w0 = src[row];
    uint16 w1 = depth4 ? src[8 + row] : 0;
    uint8 *line = dst + row * kAtlasSize;
    bool any = false;
    for (int x = 0; x < 8; x++) {
      int bit = 7 - x;
      int pixel = ((w0 >> bit) & 1) | (((w0 >> (8 + bit)) & 1) << 1);
      if (depth4)
        pixel |= ((w1 >> bit) & 1) << 2 | (((w1 >> (8 + bit)) & 1) << 3);
      if (pixel)
        any = true;
      line[x] = encode ? (uint8)(palette * 16 + pixel) : (uint8)pixel;
    }
    if (any)
      opaque_rows |= (uint8)(1 << row);
  }
  return opaque_rows;
}

// Background tile slots are indexed by layer and 10-bit tile number. The
// first three layers occupy slots 0..3071; coop player-2 tiles share unused
// slots 3072+, one slot per (tile, palette) because their pixels are palette
// encoded for a single GE draw call.
static int PspBgSlotForTile(int layer, int tileNum) {
  return layer * 1024 + (tileNum & 0x3ff);
}

static int PspEnsureBgTile(Ppu *ppu, const PspLineState *ls, int layer, int tileNum) {
  int slot = PspBgSlotForTile(layer, tileNum);
  if (s_bgStamp[slot] == s_stampGen)
    return slot;
  bool depth4 = layer != 2;
  int nwords = depth4 ? 16 : 8;
  uint16 src[16] = { 0 };
  int base = ls->bgLayer[layer].tileAdr + (tileNum & 0x3ff) * nwords;
  for (int i = 0; i < nwords; i++)
    src[i] = ppu->vram[(base + i) & 0x7fff];
  if (memcmp(s_bgSrc[slot], src, sizeof(src)) != 0) {
    memcpy(s_bgSrc[slot], src, sizeof(src));
    s_bgRowMask[slot] = PspDecodeTile(PspAtlasSlotPtr(s_bgAtlas, slot), src, depth4, 0, false);
    PspMarkAtlasDirty(&s_bgDirtyMin, &s_bgDirtyMax, slot);
  }
  s_bgStamp[slot] = s_stampGen;
  return slot;
}

static int PspEnsurePlayer2Tile(Ppu *ppu, const PspLineState *ls, int usedTile, int palette) {
  (void)ls;
  int slot = kPlayer2BgSlotBase + usedTile * 8 + palette;
  if (s_bgStamp[slot] == s_stampGen)
    return slot;
  uint16 src[16];
  for (int i = 0; i < 16; i++)
    src[i] = ppu->player2Tiles[usedTile * 16 + i];
  if (memcmp(s_bgSrc[slot], src, sizeof(src)) != 0) {
    memcpy(s_bgSrc[slot], src, sizeof(src));
    s_bgRowMask[slot] = PspDecodeTile(PspAtlasSlotPtr(s_bgAtlas, slot), src, true, palette, true);
    PspMarkAtlasDirty(&s_bgDirtyMin, &s_bgDirtyMax, slot);
  }
  s_bgStamp[slot] = s_stampGen;
  return slot;
}

static int PspEnsureSpriteTile(Ppu *ppu, const PspLineState *ls, const PpuSpriteSliver *sl) {
  if (sl->flags & kPpuSpriteSliver_Player2) {
    int usedTile = sl->slot & 0xff;
    if (usedTile >= kPlayer2MaxTiles)
      usedTile = 0;
    return PspEnsurePlayer2Tile(ppu, ls, usedTile, sl->palette);
  }
  int tileIndex = (sl->slot & 0x1ff);
  int slot = (tileIndex * 8 + sl->palette) & (kSpriteAtlasSlots - 1);
  if (s_sprStamp[slot] == s_stampGen)
    return slot;
  int table = (tileIndex >> 8) & 1;
  int usedTile = tileIndex & 0xff;
  int objAdr = table ? ppu->objTileAdr2 : ppu->objTileAdr1;
  uint16 src[16];
  for (int i = 0; i < 16; i++)
    src[i] = ppu->vram[(objAdr + usedTile * 16 + i) & 0x7fff];
  if (memcmp(s_sprSrc[slot], src, sizeof(src)) != 0) {
    memcpy(s_sprSrc[slot], src, sizeof(src));
    s_sprRowMask[slot] = PspDecodeTile(PspAtlasSlotPtr(s_sprAtlas, slot), src, true, sl->palette, true);
    PspMarkAtlasDirty(&s_sprDirtyMin, &s_sprDirtyMax, slot);
  }
  s_sprStamp[slot] = s_stampGen;
  return slot;
}

static uint16 PspBgTileWord(const Ppu *ppu, const PspLineState *ls, int layer,
                            int screenX, int screenY) {
  const BgLayer *bgl = &ls->bgLayer[layer];
  uint32 sx = (uint32)(screenX + bgl->hScroll);
  uint32 sy = (uint32)(screenY + bgl->vScroll);
  int off = bgl->tilemapAdr;
  off += ((sy >> 3) & 0x1f) << 5;
  if ((sy & 0x100) && bgl->tilemapHigher)
    off += bgl->tilemapWider ? 0x800 : 0x400;
  if ((sx & 0x100) && bgl->tilemapWider)
    off += 0x400;
  off += (sx >> 3) & 0x1f;
  return ppu->vram[off & 0x7fff];
}


static void PspBgLayerExtent(const PspLineState *ls, int layer, int *xMin, int *xMax) {
  // The reference compositor never extends BG3 into the widescreen side
  // padding (PpuWindows_Clear treats layer 2 specially).
  *xMin = layer == 2 ? 0 : -ls->extraLeftCur;
  *xMax = layer == 2 ? 256 : 256 + ls->extraRightCur;
}

static void PspEnsureBgTilesForRow(Ppu *ppu, const PspLineState *ls, int layer, int y) {
  int xMin, xMax;
  PspBgLayerExtent(ls, layer, &xMin, &xMax);
  int rem = (xMin + ls->bgLayer[layer].hScroll) % 8;
  if (rem < 0)
    rem += 8;
  int startX = xMin - rem;
  for (int x = startX; x < xMax; x += 8) {
    uint16 tile = PspBgTileWord(ppu, ls, layer, x, y);
    PspEnsureBgTile(ppu, ls, layer, tile & 0x3ff);
  }
}

static void PspEnsureLineAtlas(Ppu *ppu, PspLineState *ls, const PpuSpriteSliver *slivers,
                               int count, int y) {
  for (int sub = 0; sub < 2; sub++) {
    if (sub && !ls->subBackdrop && !ls->subAdditive && !ls->subDark)
      continue;
    for (int layer = 0; layer < 3; layer++) {
      if (!(ls->screenEnabled[sub] & (1 << layer)))
        continue;
      const BgLayer *bgl = &ls->bgLayer[layer];
      // The reference compositor passes the 1-based scanline to the background
      // sampler, so buffer row y samples source line y + 1.
      uint16 tileRow = (uint16)((y + 1 + bgl->vScroll) >> 3);
      PspBgEnsureKey *key = &s_bgEnsure[sub * 3 + layer];
      if (key->valid && key->hScroll == bgl->hScroll && key->vScroll == bgl->vScroll &&
          key->tileRow == tileRow && key->tilemapAdr == bgl->tilemapAdr &&
          key->tileAdr == bgl->tileAdr && key->wider == bgl->tilemapWider &&
          key->higher == bgl->tilemapHigher)
        continue;
      PspEnsureBgTilesForRow(ppu, ls, layer, y + 1);
      key->hScroll = bgl->hScroll;
      key->vScroll = bgl->vScroll;
      key->tilemapAdr = bgl->tilemapAdr;
      key->tileAdr = bgl->tileAdr;
      key->tileRow = tileRow;
      key->wider = bgl->tilemapWider;
      key->higher = bgl->tilemapHigher;
      key->valid = 1;
    }
  }
  for (int i = 0; i < count; i++)
    PspEnsureSpriteTile(ppu, ls, &slivers[i]);
}

static void PspBuildBrightness(uint8 brightness, uint8 bright[64], uint8 brightHalf[64]) {
  for (int i = 0; i < 32; i++) {
    uint8 v = (uint8)(((((i << 3) | (i >> 2)) * brightness) / 15) >> 3);
    bright[i] = v;
    brightHalf[i * 2] = brightHalf[i * 2 + 1] = v;
  }
  for (int i = 32; i < 64; i++)
    bright[i] = bright[31];
}

static uint16 PspPackColor5551(uint32 r, uint32 g, uint32 b) {
  return (uint16)(0x8000 | (r & 31) | ((g & 31) << 5) | ((b & 31) << 10));
}


static uint16 PspTransformFixed(const PspLineState *ls, const uint8 bright[64],
                                const uint8 brightHalf[64], int mathLayer, uint16 color) {
  uint32 r = color & 31, g = (color >> 5) & 31, b = (color >> 10) & 31;
  bool math_on = mathLayer < 6 && (ls->mathEnabled & (1u << mathLayer)) != 0;
  if (math_on) {
    const uint8 *map = (!ls->addSubscreen && ls->halfColor) ? brightHalf : bright;
    uint32 r2 = ls->fixedR, g2 = ls->fixedG, b2 = ls->fixedB;
    if (ls->subtractColor) {
      r = r >= r2 ? r - r2 : 0;
      g = g >= g2 ? g - g2 : 0;
      b = b >= b2 ? b - b2 : 0;
    } else {
      r += r2;
      g += g2;
      b += b2;
    }
    return PspPackColor5551(map[r], map[g], map[b]);
  }
  return PspPackColor5551(bright[r], bright[g], bright[b]);
}

static int PspGetClut(const Ppu *ppu, const PspLineState *ls, int layer, int palette) {
  PspClutKey key;
  memset(&key, 0, sizeof(key));
  key.layer = (uint8)layer;
  key.palette = (uint8)palette;
  key.brightness = ls->brightness;
  key.mathEnabled = ls->mathEnabled;
  key.addSubscreen = ls->addSubscreen;
  key.subtractColor = ls->subtractColor;
  key.halfColor = ls->halfColor;
  key.fixedR = ls->fixedR;
  key.fixedG = ls->fixedG;
  key.fixedB = ls->fixedB;
  key.subDark = ls->subDark;
  for (int i = 0; i < s_clutCount; i++)
    if (memcmp(&s_clutKeys[i], &key, sizeof(key)) == 0)
      return i;
  if (s_clutCount >= kClutPoolSize) {
    s_clutCount = kClutPoolSize;
    return kClutPoolSize - 1;
  }
  int idx = s_clutCount++;
  s_clutKeys[idx] = key;
  uint16 *out = s_clutData[idx];
  memset(out, 0, kClutEntries * sizeof(out[0]));
  uint8 bright[64], brightHalf[64];
  PspBuildBrightness(ls->brightness, bright, brightHalf);

  if (layer == 4) {
    // Subscreen BG1 blended over the main backdrop. This is used when only
    // the backdrop layer has color math enabled; main layers are drawn later
    // over this composite and need no math of their own.
    const uint8 *map = ls->halfColor ? brightHalf : bright;
    uint32 r0 = ppu->cgram[0] & 31;
    uint32 g0 = (ppu->cgram[0] >> 5) & 31;
    uint32 b0 = (ppu->cgram[0] >> 10) & 31;
    for (int i = 1; i < 16; i++) {
      uint16 color = ppu->cgram[palette * 16 + i];
      uint32 sr = color & 31, sg = (color >> 5) & 31, sb = (color >> 10) & 31;
      uint32 r, g, b;
      if (ls->subtractColor) {
        r = r0 >= sr ? r0 - sr : 0;
        g = g0 >= sg ? g0 - sg : 0;
        b = b0 >= sb ? b0 - sb : 0;
      } else {
        r = r0 + sr;
        g = g0 + sg;
        b = b0 + sb;
      }
      out[i] = PspPackColor5551(map[r], map[g], map[b]);
    }
  } else if (layer == 5) {
    // Dark-room lamp cone subtract operand. Index 0 (a transparent cone tile
    // pixel) carries the fixed color; opaque pixels carry their raw palette
    // color. The subtract pass reads this as an opaque texture (alpha test
    // off), so both subtract from the main screen.
    out[0] = PspPackColor5551(ls->fixedR, ls->fixedG, ls->fixedB);
    for (int i = 1; i < 16; i++) {
      uint16 color = ppu->cgram[palette * 16 + i];
      out[i] = PspPackColor5551(color & 31, (color >> 5) & 31, (color >> 10) & 31);
    }
  } else if (layer == 3) {
    // Sprites: all 8 palettes encoded as palette * 16 + pixel.
    for (int p = 0; p < 8; p++) {
      int mathLayer = ls->subDark ? 6 : (p >= 4 ? 4 : 6);
      for (int i = 1; i < 16; i++) {
        uint16 color = ppu->cgram[0x80 + p * 16 + i];
        out[p * 16 + i] = PspTransformFixed(ls, bright, brightHalf, mathLayer, color);
      }
    }
  } else {
    bool depth4 = layer != 2;
    int maxEntry = depth4 ? 16 : 4;
    int mathLayer = ls->subDark ? 6 : layer;
    for (int i = 1; i < maxEntry; i++) {
      int cgIndex = depth4 ? palette * 16 + i : palette * 4 + i;
      uint16 color = ppu->cgram[cgIndex];
      out[i] = PspTransformFixed(ls, bright, brightHalf, mathLayer, color);
    }
  }
  sceKernelDcacheWritebackRange(out, kClutEntries * sizeof(out[0]));
  return idx;
}

static uint16 PspBackdropColor(const Ppu *ppu, const PspLineState *ls) {
  uint8 bright[64], brightHalf[64];
  PspBuildBrightness(ls->brightness, bright, brightHalf);
  return PspTransformFixed(ls, bright, brightHalf, ls->subDark ? 6 : 5, ppu->cgram[0]);
}

static void PspCaptureLineState(const Ppu *ppu, PspLineState *ls) {
  memset(ls, 0, sizeof(*ls));
  ls->screenEnabled[0] = ppu->screenEnabled[0];
  ls->screenEnabled[1] = ppu->screenEnabled[1];
  ls->mathEnabled = ppu->mathEnabled;
  ls->addSubscreen = ppu->addSubscreen;
  ls->subtractColor = ppu->subtractColor;
  ls->halfColor = ppu->halfColor;
  ls->fixedR = ppu->fixedColorR;
  ls->fixedG = ppu->fixedColorG;
  ls->fixedB = ppu->fixedColorB;
  ls->brightness = ppu->brightness;
  ls->clipMode = ppu->clipMode;
  ls->preventMathMode = ppu->preventMathMode;
  ls->mosaicEnabled = ppu->mosaicEnabled;
  ls->mosaicSize = ppu->mosaicSize;
  ls->extraLeftCur = ppu->extraLeftCur;
  ls->extraRightCur = ppu->extraRightCur;
  ls->extraBottomCur = ppu->extraBottomCur;
  ls->mode = ppu->mode;
  ls->forcedBlank = ppu->forcedBlank;
  ls->windowsel = ppu->windowsel;
  for (int i = 0; i < 4; i++)
    ls->bgLayer[i] = ppu->bgLayer[i];
}

static bool PspWindowActive(const PspLineState *ls) {
  for (int layer = 0; layer < 6; layer++) {
    uint32 flags = ls->windowsel >> (layer * 4);
    if (flags & 0x0a)  // window 1 / window 2 enable bits
      return true;
  }
  return false;
}

static bool PspColorWindowNormal(const PspLineState *ls) {
  // cwin.bits is zero when no colour window is enabled. Reproduce the
  // reference per-span gate exactly for that case.
  static const uint8 kCwBitsMod[8] = { 0x00, 0xff, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00 };
  uint32 clip_math = (uint32)kCwBitsMod[ls->clipMode + 4] |
                     ((uint32)kCwBitsMod[ls->preventMathMode + 4] << 8);
  bool clip_on = (clip_math & 1) != 0;
  bool math_on = ((clip_math >> 8) & 1) != 0;
  return clip_on && math_on;
}

static uint8 PspClassifyLine(PspLineState *ls) {
  if (ls->mode != 1 || ls->mosaicEnabled != 0)
    return kLine_Software;
  if (PspWindowActive(ls) || !PspColorWindowNormal(ls))
    return kLine_Software;
  bool sub_rendered = ls->preventMathMode != 3 && ls->addSubscreen &&
                      ls->mathEnabled != 0 && ls->screenEnabled[1] != 0;
  if (sub_rendered) {
    // Fast path: BG1 is the only subscreen layer and only the backdrop has
    // color math. Draw a native backdrop+subscreen composite and render the
    // main layers and sprites over it. With a nonzero fixed color, transparent
    // subscreen pixels also need the reference compositor's per-pixel rules.
    if (ls->mathEnabled == 0x20 && ls->screenEnabled[1] == 0x01 &&
        (ls->fixedR | ls->fixedG | ls->fixedB) == 0) {
      ls->subBackdrop = 1;
      return kLine_NativeFixed;
    }
    // Additive BG1-only subscreen overlay (rain, forest canopy, mist, ...):
    // draw the main screen natively and add BG1 over it with the GE's additive
    // blend. The exact per-pixel color math would force the whole screen
    // through the software compositor. BG3 is excluded from color math on the
    // SNES (the HUD layer), so the additive pass is drawn before BG3's
    // high-priority tiles instead of on top of them.
    if (!ls->subtractColor && ls->screenEnabled[1] == 0x01 &&
        (ls->screenEnabled[0] & 0x09) == 0 &&
        (ls->mathEnabled & 0x17) == 0x12) {
      ls->subAdditive = 1;
      return kLine_NativeFixed;
    }
    // Dark-room lamp/light-cone subtraction (Hyrule Castle sewers, Palace of
    // Darkness, Castle tower, ...): BG1 is the only subscreen layer and it
    // subtracts in place of the fixed color wherever it is opaque. The main
    // screen is BG2 (+BG3 HUD) and OBJ, with BG2/OBJ/backdrop math-enabled.
    // Draw the main screen raw and subtract the BG1 cone with the GE instead of
    // the per-pixel software compositor.
    if (ls->subtractColor && !ls->halfColor && ls->screenEnabled[1] == 0x01 &&
        (ls->screenEnabled[0] & 0x09) == 0 && (ls->screenEnabled[0] & 0x02) != 0 &&
        (ls->mathEnabled & 0x36) == 0x32) {
      ls->subDark = 1;
      return kLine_NativeFixed;
    }
    // Other rendered-subscreen combinations need per-pixel main/subscreen
    // resolution; keep those spans on the exact reference compositor.
    return kLine_Software;
  }
  return kLine_NativeFixed;
}

// OAM order selects a single object pixel before its priority is compared
// with the backgrounds. GU's priority passes disagree if a later, higher
// priority sliver covers an earlier sliver. Use the PPU for those rows.
static bool PspSpritePriorityConflict(const PpuSpriteSliver *slivers, int count) {
  for (int i = 0; i < count; i++) {
    for (int j = i + 1; j < count; j++) {
      int dx = slivers[j].x - slivers[i].x;
      if (dx > -8 && dx < 8 && slivers[j].prio > slivers[i].prio)
        return true;
    }
  }
  return false;
}

// The first half of the sprite palettes (0-3) is never color-mathed on the
// SNES. The dark-room subtract pass covers the whole span, so leave rows with
// such a sprite on the exact software compositor.
static bool PspAnyNonMathSprite(const PpuSpriteSliver *slivers, int count) {
  for (int i = 0; i < count; i++) {
    if ((slivers[i].palette & 7) < 4)
      return true;
  }
  return false;
}

static void PspProcessLine(Ppu *ppu, int line) {
  if (line <= 0)
    return;
  int y = line - 1;
  if (y >= s_rows)
    return;
  PpuSpriteSliver slivers[kMaxSpritesPerLine];
  int count = 0;
  PspLineState *ls = &s_lines[y];
  PspCaptureLineState(ppu, ls);
  uint8 kind;
  // Match the reference ppu_runLine: rows below 224 + extraBottomCur are
  // blanked even when the PPU is otherwise enabled.
  if (ls->forcedBlank || line >= 225 + ls->extraBottomCur) {
    kind = kLine_Blank;
  } else {
    kind = PspClassifyLine(ls);
  }

  // Native lines only need sprite slivers; software lines also need the
  // reference object-pixel buffer for exact compositing.
  ppu_prepareLine(ppu, line, slivers, &count, kind == kLine_Software);

  if (kind == kLine_Blank) {
    ls->kind = kLine_Blank;
    return;
  }
  if (kind == kLine_NativeFixed && (ls->screenEnabled[0] & 0x10) &&
      PspSpritePriorityConflict(slivers, count)) {
    kind = kLine_Software;
    ppu_prepareLine(ppu, line, NULL, NULL, true);
  }
  if (kind == kLine_NativeFixed && ls->subDark &&
      PspAnyNonMathSprite(slivers, count)) {
    kind = kLine_Software;
    ppu_prepareLine(ppu, line, NULL, NULL, true);
  }
  if (kind == kLine_Software) {
    ls->kind = kLine_Software;
    ppu_renderLineSoftware(ppu, line);
    if (y < s_softMinY)
      s_softMinY = y;
    if (y > s_softMaxY)
      s_softMaxY = y;
    return;
  }

  ls->kind = kind;
  ls->spriteCount = (uint8)count;
  if (count)
    memcpy(ls->sprites, slivers, (size_t)count * sizeof(slivers[0]));
  PspEnsureLineAtlas(ppu, ls, slivers, count, y);
}

static void PspLineCallback(void *ctx, Ppu *ppu, int line) {
  (void)ctx;
  PspProcessLine(ppu, line);
}

static void PspListFlush(void) {
  sceGuFinish();
  sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
  sceGuStart(GU_DIRECT, s_list);
  s_listBytes = 0;
  PspApplyBaseState();
}

static void PspMaybeFlush(int bytes) {
  if (s_listBytes + bytes + 1024 > kListWords * (int)sizeof(s_list[0]))
    PspListFlush();
}

static void PspBindTexture(int tex) {
  if (s_boundTex == tex)
    return;
  s_boundTex = tex;
  if (tex == kTextureBg) {
    sceGuTexMode(GU_PSM_T8, 0, 0, GU_FALSE);
    sceGuTexImage(0, kAtlasSize, kAtlasSize, kAtlasSize, s_bgAtlas);
  } else if (tex == kTextureSprite) {
    sceGuTexMode(GU_PSM_T8, 0, 0, GU_FALSE);
    sceGuTexImage(0, kAtlasSize, kAtlasSize, kAtlasSize, s_sprAtlas);
  } else {
    sceGuTexMode(GU_PSM_5551, 0, 0, GU_FALSE);
    sceGuTexImage(0, kSoftStride, kSoftHeight, kSoftStride, s_soft);
  }
  sceGuTexFlush();
}

static void PspSetOpaqueAtlasState(void) {
  sceGuEnable(GU_TEXTURE_2D);
  sceGuEnable(GU_ALPHA_TEST);
  sceGuDisable(GU_BLEND);
  sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
}

// Additive subscreen overlay (rain/forest/mist): dst + src in the 5551
// framebuffer (saturating at 5 bits like the SNES), or dst/2 + src/2 for the
// half-color variant.
static void PspSetAdditiveAtlasState(bool half) {
  sceGuEnable(GU_TEXTURE_2D);
  sceGuEnable(GU_ALPHA_TEST);
  sceGuEnable(GU_BLEND);
  sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
  if (half)
    sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0x80808080u, 0x80808080u);
  else
    sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0xffffffffu, 0xffffffffu);
}

// Dark-room lamp cone subtract (rain/forest/mist's subtractive counterpart):
// dst - src in the 5551 framebuffer, saturating at zero. The cone CLUT is
// opaque everywhere, so alpha test is off and transparent cone pixels subtract
// the fixed color.
static void PspSetSubtractAtlasState(void) {
  sceGuEnable(GU_TEXTURE_2D);
  sceGuDisable(GU_ALPHA_TEST);
  sceGuEnable(GU_BLEND);
  sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
  sceGuBlendFunc(GU_REVERSE_SUBTRACT, GU_FIX, GU_FIX, 0xffffffffu, 0xffffffffu);
}

static void PspSetSoftState(void) {
  sceGuEnable(GU_TEXTURE_2D);
  sceGuDisable(GU_ALPHA_TEST);
  sceGuDisable(GU_BLEND);
  sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
}

static void PspSetSolidState(void) {
  sceGuDisable(GU_TEXTURE_2D);
  sceGuDisable(GU_ALPHA_TEST);
  sceGuDisable(GU_BLEND);
}

static uint32 PspColor5551To8888(uint16 c) {
  uint32 r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
  uint32 r8 = (r << 3) | (r >> 2);
  uint32 g8 = (g << 3) | (g >> 2);
  uint32 b8 = (b << 3) | (b >> 2);
  return 0xff000000 | (b8 << 16) | (g8 << 8) | r8;
}

static void PspDrawSolidRect(int scx, int scy, int scw, int sch,
                             int x, int y, int w, int h, uint32 color8888) {
  if (w <= 0 || h <= 0 || scw <= 0 || sch <= 0)
    return;
  PspMaybeFlush(256);
  PspSetSolidState();
  sceGuScissor(scx, scy, scw, sch);
  sceGuColor(color8888);
  PspSolidVertex *v = sceGuGetMemory(2 * sizeof(PspSolidVertex));
  v[0].x = (int16)x; v[0].y = (int16)y; v[0].z = 0;
  v[1].x = (int16)(x + w); v[1].y = (int16)(y + h); v[1].z = 0;
  sceGuDrawArray(GU_SPRITES, GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, v);
  s_listBytes += 2 * sizeof(PspSolidVertex) + 256;
}

static bool PspAtlasHashPinNeeded(int tex) {
  if (tex == kTextureBg)
    return !s_bgAtlasHashPinned;
  if (tex == kTextureSprite)
    return !s_sprAtlasHashPinned;
  return false;
}

static void PspAtlasHashPin(int tex, PspVertex *v, int vertex_count) {
  // PPSSPP's hardware texture cache tracks the highest V coordinate seen when
  // deciding how much of a 512-row texture to hash. Add one fully clipped
  // vertex at v=512 to the first draw of each atlas per frame so updates to
  // any atlas row are detected. Real hardware ignores the clipped pair; the
  // explicit TEXFLUSH in PspBindTexture handles its cache coherency.
  if (tex == kTextureBg)
    s_bgAtlasHashPinned = true;
  else if (tex == kTextureSprite)
    s_sprAtlasHashPinned = true;
  else
    return;
  v[vertex_count].u = 0; v[vertex_count].v = kAtlasSize;
  v[vertex_count].x = -1024; v[vertex_count].y = -1024; v[vertex_count].z = 0;
  v[vertex_count + 1].u = 1; v[vertex_count + 1].v = kAtlasSize;
  v[vertex_count + 1].x = -1023; v[vertex_count + 1].y = -1023; v[vertex_count + 1].z = 0;
}

static void PspDrawBgVerts(const PspLineState *ls, int layer, int palette, int y0, int y1,
                           const PspVertex *verts, int vertex_count, int mode) {
  if (vertex_count <= 0)
    return;
  bool pin = PspAtlasHashPinNeeded(kTextureBg);
  int draw_count = vertex_count + (pin ? 2 : 0);
  int bytes = draw_count * (int)sizeof(PspVertex);
  PspMaybeFlush(bytes + 512);
  PspBindTexture(kTextureBg);
  if (mode == kBgDraw_Additive)
    PspSetAdditiveAtlasState(ls->halfColor != 0);
  else if (mode == kBgDraw_Subtract)
    PspSetSubtractAtlasState();
  else
    PspSetOpaqueAtlasState();
  int ax = layer == 2 ? s_viewportX + s_extraLeftRight
                      : s_viewportX + (s_extraLeftRight - ls->extraLeftCur);
  int aw = layer == 2 ? 256 : 256 + ls->extraLeftCur + ls->extraRightCur;
  sceGuScissor(ax, s_viewportY + y0, aw, y1 - y0);
  int clut;
  if (mode == kBgDraw_SubBackdrop)
    clut = PspGetClut(g_zenv.ppu, ls, 4, palette);
  else if (mode == kBgDraw_Subtract)
    clut = PspGetClut(g_zenv.ppu, ls, 5, palette);
  else
    clut = PspGetClut(g_zenv.ppu, ls, layer, palette);
  sceGuClutLoad(2, s_clutData[clut]);
  PspVertex *v = sceGuGetMemory(bytes);
  memcpy(v, verts, (size_t)(vertex_count * sizeof(PspVertex)));
  if (pin)
    PspAtlasHashPin(kTextureBg, v, vertex_count);
  sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                 draw_count, NULL, v);
  s_listBytes += bytes + 512;
}

static void PspDrawBgSpanLayer(const PspSpan *sp, int layer, bool prioHigh) {
  const PspLineState *ls = sp->state;
  if (!(ls->screenEnabled[0] & (1 << layer)))
    return;
  int xMin, xMax;
  PspBgLayerExtent(ls, layer, &xMin, &xMax);
  int hScroll = ls->bgLayer[layer].hScroll;
  int vScroll = ls->bgLayer[layer].vScroll;
  int rem = (xMin + hScroll) % 8;
  if (rem < 0) rem += 8;
  int startX = xMin - rem;
  rem = (sp->y0 + 1 + vScroll) % 8;
  if (rem < 0) rem += 8;
  int startY = sp->y0 - rem;
  int counts[8] = { 0 };
  for (int screenY = startY; screenY < sp->y1; screenY += 8) {
    for (int screenX = startX; screenX < xMax; screenX += 8) {
      uint16 tile = PspBgTileWord(g_zenv.ppu, ls, layer, screenX, screenY + 1);
      if (((tile & 0x2000) != 0) != prioHigh)
        continue;
      int palette = (tile & 0x1c00) >> 10;
      int vc = counts[palette];
      if (vc + 2 > kTileVerts)
        continue;
      int slot = PspBgSlotForTile(layer, tile & 0x3ff);
      int u0 = (slot & (kAtlasTilesPerRow - 1)) * 8;
      int v0 = (slot >> 6) * 8;
      int u1 = u0 + 8, v1 = v0 + 8;
      if (tile & 0x4000) { int t = u0; u0 = u1; u1 = t; }
      if (tile & 0x8000) { int t = v0; v0 = v1; v1 = t; }
      int x = s_viewportX + s_extraLeftRight + screenX;
      int y = s_viewportY + screenY;
      PspVertex *a = &s_bgVerts[palette][vc];
      a[0].u = (uint16)u0; a[0].v = (uint16)v0;
      a[0].x = (int16)x; a[0].y = (int16)y; a[0].z = 0;
      a[1].u = (uint16)u1; a[1].v = (uint16)v1;
      a[1].x = (int16)(x + 8); a[1].y = (int16)(y + 8); a[1].z = 0;
      counts[palette] = vc + 2;
    }
  }
  for (int palette = 0; palette < 8; palette++) {
    if (counts[palette])
      PspDrawBgVerts(ls, layer, palette, sp->y0, sp->y1, s_bgVerts[palette], counts[palette], kBgDraw_Normal);
  }
}

// BG1 subscreen span: the backdrop+subscreen composite (subBackdrop), the
// additive overlay (subAdditive), or the dark-room lamp-cone subtract
// (subDark).
static void PspDrawSubOverlaySpan(const PspSpan *sp, int mode) {
  const PspLineState *ls = sp->state;
  if (mode == kBgDraw_SubBackdrop ? !ls->subBackdrop :
      mode == kBgDraw_Additive ? !ls->subAdditive : !ls->subDark)
    return;
  if (!(ls->screenEnabled[1] & 1))
    return;
  int layer = 0;
  int xMin, xMax;
  PspBgLayerExtent(ls, layer, &xMin, &xMax);
  int hScroll = ls->bgLayer[layer].hScroll;
  int vScroll = ls->bgLayer[layer].vScroll;
  int rem = (xMin + hScroll) % 8;
  if (rem < 0) rem += 8;
  int startX = xMin - rem;
  rem = (sp->y0 + 1 + vScroll) % 8;
  if (rem < 0) rem += 8;
  int startY = sp->y0 - rem;
  int counts[8] = { 0 };
  for (int screenY = startY; screenY < sp->y1; screenY += 8) {
    for (int screenX = startX; screenX < xMax; screenX += 8) {
      uint16 tile = PspBgTileWord(g_zenv.ppu, ls, layer, screenX, screenY + 1);
      int palette = (tile & 0x1c00) >> 10;
      int vc = counts[palette];
      if (vc + 2 > kTileVerts)
        continue;
      int slot = PspBgSlotForTile(layer, tile & 0x3ff);
      int u0 = (slot & (kAtlasTilesPerRow - 1)) * 8;
      int v0 = (slot >> 6) * 8;
      int u1 = u0 + 8, v1 = v0 + 8;
      if (tile & 0x4000) { int t = u0; u0 = u1; u1 = t; }
      if (tile & 0x8000) { int t = v0; v0 = v1; v1 = t; }
      int x = s_viewportX + s_extraLeftRight + screenX;
      int y = s_viewportY + screenY;
      PspVertex *a = &s_bgVerts[palette][vc];
      a[0].u = (uint16)u0; a[0].v = (uint16)v0;
      a[0].x = (int16)x; a[0].y = (int16)y; a[0].z = 0;
      a[1].u = (uint16)u1; a[1].v = (uint16)v1;
      a[1].x = (int16)(x + 8); a[1].y = (int16)(y + 8); a[1].z = 0;
      counts[palette] = vc + 2;
    }
  }
  for (int palette = 0; palette < 8; palette++) {
    if (counts[palette])
      PspDrawBgVerts(ls, layer, palette, sp->y0, sp->y1, s_bgVerts[palette], counts[palette], mode);
  }
}

static void PspDrawSubBackdrops(void) {
  for (int i = 0; i < s_spanCount; i++)
    PspDrawSubOverlaySpan(&s_spans[i], kBgDraw_SubBackdrop);
}

static void PspDrawSubAdditives(void) {
  for (int i = 0; i < s_spanCount; i++)
    PspDrawSubOverlaySpan(&s_spans[i], kBgDraw_Additive);
}

static void PspDrawSubDarken(void) {
  for (int i = 0; i < s_spanCount; i++)
    PspDrawSubOverlaySpan(&s_spans[i], kBgDraw_Subtract);
}

static void PspDrawSpriteVerts(int tex, const PspLineState *ls, const PspVertex *verts,
                               int vertex_count) {
  if (vertex_count <= 0)
    return;
  bool pin = PspAtlasHashPinNeeded(tex);
  int draw_count = vertex_count + (pin ? 2 : 0);
  int bytes = draw_count * (int)sizeof(PspVertex);
  PspMaybeFlush(bytes + 512);
  PspBindTexture(tex);
  PspSetOpaqueAtlasState();
  int ax = s_viewportX + (s_extraLeftRight - ls->extraLeftCur);
  int aw = 256 + ls->extraLeftCur + ls->extraRightCur;
  sceGuScissor(ax, s_viewportY, aw, s_rows);
  int clut = PspGetClut(g_zenv.ppu, ls, 3, 0);
  sceGuClutLoad(16, s_clutData[clut]);
  PspVertex *v = sceGuGetMemory(bytes);
  memcpy(v, verts, (size_t)(vertex_count * sizeof(PspVertex)));
  if (pin)
    PspAtlasHashPin(tex, v, vertex_count);
  sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                 draw_count, NULL, v);
  s_listBytes += bytes + 512;
}

static void PspDrawSpritePass(int prioIndex) {
  for (int row = 0; row < s_rows; row++) {
    PspLineState *ls = &s_lines[row];
    if (ls->kind != kLine_NativeFixed)
      continue;
    if (!(ls->screenEnabled[0] & 0x10) || ls->spriteCount == 0)
      continue;
    PspVertex normal[2 * kMaxSpritesPerLine];
    PspVertex guest[2 * kMaxSpritesPerLine];
    int nc = 0, gc = 0;
    for (int i = (int)ls->spriteCount - 1; i >= 0; i--) {
      const PpuSpriteSliver *sl = &ls->sprites[i];
      if ((sl->prio & 3) != prioIndex)
        continue;
      bool player2 = (sl->flags & kPpuSpriteSliver_Player2) != 0;
      int slot;
      if (player2) {
        int used = sl->slot & 0xff;
        if (used >= kPlayer2MaxTiles)
          used = 0;
        slot = kPlayer2BgSlotBase + used * 8 + sl->palette;
      } else {
        slot = (((sl->slot & 0x1ff) * 8) + sl->palette) & (kSpriteAtlasSlots - 1);
      }
      int u0 = (slot & (kAtlasTilesPerRow - 1)) * 8;
      int v0 = (slot >> 6) * 8 + (sl->row & 7);
      int u1 = u0 + 8, v1 = v0 + 1;
      if (sl->flags & kPpuSpriteSliver_HFlip) { int t = u0; u0 = u1; u1 = t; }
      int x = s_viewportX + s_extraLeftRight + sl->x;
      int y = s_viewportY + row;
      PspVertex *dst = player2 ? &guest[gc] : &normal[nc];
      if (player2)
        gc += 2;
      else
        nc += 2;
      dst[0].u = (uint16)u0; dst[0].v = (uint16)v0;
      dst[0].x = (int16)x; dst[0].y = (int16)y; dst[0].z = 0;
      dst[1].u = (uint16)u1; dst[1].v = (uint16)v1;
      dst[1].x = (int16)(x + 8); dst[1].y = (int16)(y + 1); dst[1].z = 0;
    }
    if (nc)
      PspDrawSpriteVerts(kTextureSprite, ls, normal, nc);
    if (gc)
      PspDrawSpriteVerts(kTextureBg, ls, guest, gc);
  }
}

static void PspDrawBgLayerAllSpans(int layer, bool prioHigh) {
  for (int i = 0; i < s_spanCount; i++) {
    const PspSpan *sp = &s_spans[i];
    if (sp->state->screenEnabled[0] & (1 << layer))
      PspDrawBgSpanLayer(sp, layer, prioHigh);
  }
}

static void PspDrawBackdrops(void) {
  for (int i = 0; i < s_spanCount; i++) {
    const PspSpan *sp = &s_spans[i];
    const PspLineState *ls = sp->state;
    int ax = s_viewportX + (s_extraLeftRight - ls->extraLeftCur);
    int aw = 256 + ls->extraLeftCur + ls->extraRightCur;
    int py = s_viewportY + sp->y0;
    int ph = sp->y1 - sp->y0;
    uint16 cc = PspBackdropColor(g_zenv.ppu, ls);
    PspDrawSolidRect(ax, py, aw, ph, ax, py, aw, ph, PspColor5551To8888(cc));
  }
}

static bool PspBgStateEqual(const PspLineState *a, const PspLineState *b) {
  if (a->kind != b->kind ||
      a->subBackdrop != b->subBackdrop ||
      a->subAdditive != b->subAdditive ||
      a->subDark != b->subDark ||
      a->screenEnabled[0] != b->screenEnabled[0] ||
      a->screenEnabled[1] != b->screenEnabled[1] ||
      a->mathEnabled != b->mathEnabled ||
      a->addSubscreen != b->addSubscreen ||
      a->subtractColor != b->subtractColor ||
      a->halfColor != b->halfColor ||
      a->fixedR != b->fixedR || a->fixedG != b->fixedG || a->fixedB != b->fixedB ||
      a->brightness != b->brightness ||
      a->clipMode != b->clipMode || a->preventMathMode != b->preventMathMode ||
      a->mosaicEnabled != b->mosaicEnabled || a->mosaicSize != b->mosaicSize ||
      a->extraLeftCur != b->extraLeftCur || a->extraRightCur != b->extraRightCur ||
      a->extraBottomCur != b->extraBottomCur ||
      a->windowsel != b->windowsel)
    return false;
  for (int i = 0; i < 4; i++) {
    if (a->bgLayer[i].hScroll != b->bgLayer[i].hScroll ||
        a->bgLayer[i].vScroll != b->bgLayer[i].vScroll ||
        a->bgLayer[i].tilemapWider != b->bgLayer[i].tilemapWider ||
        a->bgLayer[i].tilemapHigher != b->bgLayer[i].tilemapHigher ||
        a->bgLayer[i].tilemapAdr != b->bgLayer[i].tilemapAdr ||
        a->bgLayer[i].tileAdr != b->bgLayer[i].tileAdr)
      return false;
  }
  return true;
}

static void PspBuildSpans(void) {
  s_spanCount = 0;
  int y = 0;
  while (y < s_rows) {
    PspLineState *ls = &s_lines[y];
    if (ls->kind != kLine_NativeFixed) {
      y++;
      continue;
    }
    int y0 = y;
    while (y + 1 < s_rows) {
      PspLineState *next = &s_lines[y + 1];
      if (next->kind != kLine_NativeFixed || !PspBgStateEqual(ls, next))
        break;
      y++;
    }
    PspSpan *sp = &s_spans[s_spanCount++];
    sp->y0 = y0;
    sp->y1 = y + 1;
    sp->state = ls;
    y++;
  }
}

static void PspDrawSoftRect(int top, int bottom, int x, int y, int width, int height) {
  PspVertex *v = sceGuGetMemory(2 * sizeof(PspVertex));
  v[0] = (PspVertex){0, (uint16)top, (int16)x, (int16)y, 0};
  v[1] = (PspVertex){(uint16)s_width, (uint16)bottom, (int16)(x + width), (int16)(y + height), 0};
  sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                 2, NULL, v);
  s_listBytes += 2 * (int)sizeof(PspVertex) + 64;
}

static void PspDrawSoftStrips(void) {
  if (s_softMinY > s_softMaxY)
    return;
  PspMaybeFlush(1024);
  PspBindTexture(kTextureSoft);
  PspSetSoftState();
  sceGuScissor(s_viewportX, s_viewportY, s_width, s_rows);
  int y = s_softMinY;
  while (y <= s_softMaxY) {
    if (s_lines[y].kind != kLine_Software) { y++; continue; }
    int y0 = y;
    while (y <= s_softMaxY && s_lines[y].kind == kLine_Software)
      y++;
    PspDrawSoftRect(y0, y, s_viewportX, s_viewportY + y0, s_width, y - y0);
  }
}

static void PspDrawDigitPixels(int x, int y, int digit, uint32 color8888) {
  const uint8 *p = kDigitFont + digit * 10;
  for (int row = 0; row < 10; row++) {
    int v = p[row];
    for (int col = 0; v; col++, v >>= 1) {
      if (v & 1) {
        PspDrawSolidRect(s_viewportX, s_viewportY, s_width, s_rows,
                         s_viewportX + x + col, s_viewportY + y + row, 1, 1, color8888);
      }
    }
  }
}

static void PspDrawOverlays(bool coop, int fps) {
  if (coop) {
    CoopMarker markers[2];
    int count = Coop_GetMarkers(markers, s_width, s_rows);
    for (int i = 0; i < count; i++) {
      uint32 color = PspColor5551To8888(PackRGBColor(markers[i].color));
      for (int j = 0; j < 4; j++) {
        int w = (3 - j) * 2 + 1;
        PspDrawSolidRect(s_viewportX, s_viewportY, s_width, s_rows,
                         s_viewportX + markers[i].x - (3 - j),
                         s_viewportY + markers[i].y + j, w, 1, color);
      }
    }
  }
  if (fps >= 0) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", fps);
    for (int pass = 0; pass < 2; pass++) {
      int x = 2 + (pass ? 0 : 1);
      int y = pass ? 0 : 1;
      uint32 color = pass ? 0xffffffff : 0xff404040;
      for (const char *s = buf; *s; s++, x += 8)
        PspDrawDigitPixels(x, y, *s - '0', color);
    }
  }
}

static void PspDrawNativeFrame(void) {
  PspDrawBackdrops();
  PspDrawSubBackdrops();
  static const uint8 kPriorityOrder[] = { 1, 2, 6, 7, 8, 10, 11, 12, 14, 15 };
  for (size_t i = 0; i < countof(kPriorityOrder); i++) {
    int level = kPriorityOrder[i];
    switch (level) {
    case 1: PspDrawBgLayerAllSpans(2, false); break;
    case 2: case 6: case 10: case 14:
      PspDrawSpritePass((level - 2) / 4);
      break;
    case 7: PspDrawBgLayerAllSpans(1, false); break;
    case 8: PspDrawBgLayerAllSpans(0, false); break;
    case 11: PspDrawBgLayerAllSpans(1, true); break;
    case 12: PspDrawBgLayerAllSpans(0, true); break;
    case 15:
      // Additive BG1 subscreen overlay (rain/forest/mist) and the dark-room
      // lamp-cone subtract go over the main screen's BG2/OBJ but under BG3's
      // high-priority tiles (the HUD, which the SNES excludes from color math).
      PspDrawSubAdditives();
      PspDrawSubDarken();
      PspDrawBgLayerAllSpans(2, true);
      break;
    }
  }
}

static void PspBeginFrame(void) {
  s_listBytes = 0;
  s_boundTex = kTextureNone;
  sceGuStart(GU_DIRECT, s_list);
  PspApplyBaseState();
  sceGuScissor(0, 0, kPanelWidth, kPanelHeight);
  sceGuClearColor(0xff000000);
  sceGuClear(GU_COLOR_BUFFER_BIT);
}

static void PspPresentFrame(void) {
  sceGuFinish();
  sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
  sceDisplayWaitVblankStart();
  sceGuSwapBuffers();
  if (!s_display_enabled) {
    sceGuDisplay(GU_TRUE);
    s_display_enabled = true;
  }
}

void PspRenderer_RenderFrame(int width, int height, uint32 render_flags, bool coop, int fps) {
  Ppu *ppu = g_zenv.ppu;
  s_width = width;
  s_rows = height;
  s_viewportX = (kPanelWidth - width) / 2;
  s_viewportY = (kPanelHeight - height) / 2;
  if (CoopMenu_IsOpen()) {
    int pitch = kSoftStride * sizeof(uint16);
    CoopMenu_Draw((uint8 *)s_soft, pitch, width, height);
    sceKernelDcacheWritebackRange(s_soft, height * pitch);
    PspBeginFrame();
    PspBindTexture(kTextureSoft);
    PspSetSoftState();
    PspDrawSoftRect(0, height, s_viewportX, s_viewportY, width, height);
    PspPresentFrame();
    return;
  }
  s_extraLeftRight = ppu->extraLeftRight;
  s_bgDirtyMin = INT_MAX;
  s_bgDirtyMax = -1;
  s_sprDirtyMin = INT_MAX;
  s_sprDirtyMax = -1;
  s_softMinY = INT_MAX;
  s_softMaxY = -1;
  s_clutCount = 0;
  s_spanCount = 0;
  s_bgAtlasHashPinned = false;
  s_sprAtlasHashPinned = false;
  memset(s_bgEnsure, 0, sizeof(s_bgEnsure));
  if (++s_stampGen == 0) {
    s_stampGen = 1;
    memset(s_bgStamp, 0, sizeof(s_bgStamp));
    memset(s_sprStamp, 0, sizeof(s_sprStamp));
  }

  // Reuse the shared PPU traversal (IRQ, HDMA and end-of-frame state). The
  // software buffer is only used for spans that need exact software work.
  ZeldaDrawPpuFrameWithCallback((uint8 *)s_soft,
                                (size_t)kSoftStride * sizeof(uint16),
                                render_flags, PspLineCallback, NULL);

  if (s_bgDirtyMax >= s_bgDirtyMin)
    sceKernelDcacheWritebackRange(s_bgAtlas + s_bgDirtyMin, s_bgDirtyMax - s_bgDirtyMin + 1);
  if (s_sprDirtyMax >= s_sprDirtyMin)
    sceKernelDcacheWritebackRange(s_sprAtlas + s_sprDirtyMin, s_sprDirtyMax - s_sprDirtyMin + 1);
  if (s_softMinY <= s_softMaxY) {
    sceKernelDcacheWritebackRange((uint8 *)s_soft + s_softMinY * kSoftStride * (int)sizeof(uint16),
                                  (s_softMaxY - s_softMinY + 1) * kSoftStride * (int)sizeof(uint16));
  }

  PspBuildSpans();

  PspBeginFrame();

  if (s_spanCount)
    PspDrawNativeFrame();
  PspDrawSoftStrips();
  PspDrawOverlays(coop, fps);

  PspPresentFrame();
}

const struct RendererFuncs kPspRendererFuncs = {
  PspRenderer_Init,
  PspRenderer_Destroy,
  PspRenderer_BeginDraw,
  PspRenderer_EndDraw,
};

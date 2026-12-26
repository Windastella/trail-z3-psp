#include "coop_state.h"
#include <string.h>

// Little-endian helpers over byte-packed streams. Peers are little-endian
// (PSP MIPS / Linux x86); the existing GamePacket framing already assumes the
// same, so no byte swapping is applied here.
static void Put16(uint8 *p, uint16 v) { memcpy(p, &v, sizeof(v)); }
static uint16 Get16(const uint8 *p) {
  uint16 v;
  memcpy(&v, p, sizeof(v));
  return v;
}

// Encode changed 16-bit words as runs: uint16 run_count then per run
// { uint16 offset, uint16 len, uint16 data[len] }. Does not touch `mirror`.
static int DiffWords(const uint16 *cur, const uint16 *mirror, int n, uint8 *out, int cap) {
  if (cap < 2)
    return -1;
  int pos = 2;  // reserve run_count
  int runs = 0;
  int i = 0;
  while (i < n) {
    if (cur[i] == mirror[i]) {
      i++;
      continue;
    }
    int start = i;
    while (i < n && cur[i] != mirror[i])
      i++;
    int len = i - start;
    if (pos + 4 + len * 2 > cap)
      return -1;
    Put16(out + pos, (uint16)start);
    Put16(out + pos + 2, (uint16)len);
    memcpy(out + pos + 4, cur + start, (size_t)len * 2);
    pos += 4 + len * 2;
    if (++runs > 0xffff)
      return -1;  // cannot encode as uint16 run_count
  }
  Put16(out, (uint16)runs);
  return pos;
}

int CoopState_DiffVram(const uint16 *cur, uint16 *mirror, uint8 *out, int cap) {
  int n = DiffWords(cur, mirror, kCoopState_VramWords, out, cap);
  if (n >= 0)
    memcpy(mirror, cur, (size_t)kCoopState_VramWords * 2);
  return n;
}

int CoopState_ApplyVram(uint16 *dst, const uint8 *in, int len) {
  if (len < 2)
    return -1;
  int runs = Get16(in);
  int pos = 2;
  for (int r = 0; r < runs; r++) {
    if (pos + 4 > len)
      return -1;
    int off = Get16(in + pos);
    int n = Get16(in + pos + 2);
    pos += 4;
    if (n == 0 || off + n > kCoopState_VramWords || pos + n * 2 > len)
      return -1;
    memcpy(dst + off, in + pos, (size_t)n * 2);
    pos += n * 2;
  }
  return pos;
}

int CoopState_DiffSram(const uint8 *cur, uint8 *mirror, uint8 *out, int cap) {
  if (cap < 2)
    return -1;
  int pos = 2;  // reserve block_count
  int blocks = 0;
  int total = kCoopState_SramBytes / kCoopState_SramBlock;
  for (int b = 0; b < total; b++) {
    const uint8 *c = cur + b * kCoopState_SramBlock;
    const uint8 *m = mirror + b * kCoopState_SramBlock;
    if (memcmp(c, m, kCoopState_SramBlock) == 0)
      continue;
    if (pos + 1 + kCoopState_SramBlock > cap)
      return -1;
    out[pos] = (uint8)b;
    memcpy(out + pos + 1, c, kCoopState_SramBlock);
    pos += 1 + kCoopState_SramBlock;
    blocks++;
  }
  Put16(out, (uint16)blocks);
  memcpy(mirror, cur, kCoopState_SramBytes);
  return pos;
}

int CoopState_ApplySram(uint8 *dst, const uint8 *in, int len) {
  if (len < 2)
    return -1;
  int blocks = Get16(in);
  int pos = 2;
  for (int b = 0; b < blocks; b++) {
    if (pos + 1 + kCoopState_SramBlock > len)
      return -1;
    int idx = in[pos];
    memcpy(dst + idx * kCoopState_SramBlock, in + pos + 1, kCoopState_SramBlock);
    pos += 1 + kCoopState_SramBlock;
  }
  return pos;
}

void CoopState_Capture(const Ppu *ppu, const Dma *dma,
                       uint8 hdma_en_copy, uint8 irq_latch, uint16 bg3_irq_scroll,
                       CoopWorldState *out) {
  out->screenEnabled[0] = ppu->screenEnabled[0];
  out->screenEnabled[1] = ppu->screenEnabled[1];
  out->screenWindowed[0] = ppu->screenWindowed[0];
  out->screenWindowed[1] = ppu->screenWindowed[1];
  out->mosaicEnabled = ppu->mosaicEnabled;
  out->mosaicSize = ppu->mosaicSize;
  out->objTileAdr1 = ppu->objTileAdr1;
  out->objTileAdr2 = ppu->objTileAdr2;
  out->objSize = ppu->objSize;
  out->window1left = ppu->window1left;
  out->window1right = ppu->window1right;
  out->window2left = ppu->window2left;
  out->window2right = ppu->window2right;
  out->windowsel = ppu->windowsel;
  out->clipMode = ppu->clipMode;
  out->preventMathMode = ppu->preventMathMode;
  out->addSubscreen = ppu->addSubscreen ? 1 : 0;
  out->subtractColor = ppu->subtractColor ? 1 : 0;
  out->halfColor = ppu->halfColor ? 1 : 0;
  out->mathEnabled = ppu->mathEnabled;
  out->fixedColorR = ppu->fixedColorR;
  out->fixedColorG = ppu->fixedColorG;
  out->fixedColorB = ppu->fixedColorB;
  out->forcedBlank = ppu->forcedBlank ? 1 : 0;
  out->brightness = ppu->brightness;
  out->mode = ppu->mode;
  for (int i = 0; i < 4; i++)
    out->bgLayer[i] = ppu->bgLayer[i];
  for (int i = 0; i < 8; i++)
    out->m7matrix[i] = ppu->m7matrix[i];
  out->m7largeField = ppu->m7largeField ? 1 : 0;
  out->m7charFill = ppu->m7charFill ? 1 : 0;
  out->m7xFlip = ppu->m7xFlip ? 1 : 0;
  out->m7yFlip = ppu->m7yFlip ? 1 : 0;
  out->extraLeftRight = ppu->extraLeftRight;
  out->renderFlags = ppu->renderFlags;
  out->extraLeftCur = ppu->extraLeftCur;
  out->extraRightCur = ppu->extraRightCur;
  out->extraBottomCur = ppu->extraBottomCur;
  out->irq_latch = irq_latch;
  out->bg3_irq_scroll = bg3_irq_scroll;
  out->hdma_en_copy = hdma_en_copy;
  for (int i = 0; i < 2; i++) {
    const DmaChannel *dc = &dma->channel[6 + i];
    CoopHdmaChannel *hc = &out->hdma[i];
    hc->aAdr = dc->aAdr;
    hc->aBank = dc->aBank;
    hc->bAdr = dc->bAdr;
    hc->mode = dc->mode;
    hc->indBank = dc->indBank;
    hc->indirect = dc->indirect ? 1 : 0;
  }
  memcpy(out->oam, ppu->oam, sizeof(out->oam));
  memcpy(out->cgram, ppu->cgram, sizeof(out->cgram));
  out->player2Count = (uint8)ppu->player2Count;
  if (out->player2Count) {
    memcpy(out->player2Oam, ppu->player2Oam, sizeof(out->player2Oam));
    memcpy(out->player2Tiles, ppu->player2Tiles, sizeof(out->player2Tiles));
    memcpy(out->player2Sizes, ppu->player2Sizes, sizeof(out->player2Sizes));
  } else {
    // Nothing is drawn from the player-2 arrays, so keep them canonical: two
    // peers with no guest sprite then hash identically.
    memset(out->player2Oam, 0, sizeof(out->player2Oam));
    memset(out->player2Tiles, 0, sizeof(out->player2Tiles));
    memset(out->player2Sizes, 0, sizeof(out->player2Sizes));
  }
}

void CoopState_Apply(const CoopWorldState *in, Ppu *ppu, Dma *dma) {
  bool cgram_changed = memcmp(ppu->cgram, in->cgram, sizeof(in->cgram)) != 0;

  ppu->screenEnabled[0] = in->screenEnabled[0];
  ppu->screenEnabled[1] = in->screenEnabled[1];
  ppu->screenWindowed[0] = in->screenWindowed[0];
  ppu->screenWindowed[1] = in->screenWindowed[1];
  ppu->mosaicEnabled = in->mosaicEnabled;
  ppu->mosaicSize = in->mosaicSize;
  ppu->objTileAdr1 = in->objTileAdr1;
  ppu->objTileAdr2 = in->objTileAdr2;
  ppu->objSize = in->objSize;
  ppu->window1left = in->window1left;
  ppu->window1right = in->window1right;
  ppu->window2left = in->window2left;
  ppu->window2right = in->window2right;
  ppu->windowsel = in->windowsel;
  ppu->clipMode = in->clipMode;
  ppu->preventMathMode = in->preventMathMode;
  ppu->addSubscreen = in->addSubscreen != 0;
  ppu->subtractColor = in->subtractColor != 0;
  ppu->halfColor = in->halfColor != 0;
  ppu->mathEnabled = in->mathEnabled;
  ppu->fixedColorR = in->fixedColorR;
  ppu->fixedColorG = in->fixedColorG;
  ppu->fixedColorB = in->fixedColorB;
  ppu->forcedBlank = in->forcedBlank != 0;
  ppu->brightness = in->brightness;
  ppu->mode = in->mode;
  for (int i = 0; i < 4; i++)
    ppu->bgLayer[i] = in->bgLayer[i];
  for (int i = 0; i < 8; i++)
    ppu->m7matrix[i] = in->m7matrix[i];
  ppu->m7largeField = in->m7largeField != 0;
  ppu->m7charFill = in->m7charFill != 0;
  ppu->m7xFlip = in->m7xFlip != 0;
  ppu->m7yFlip = in->m7yFlip != 0;
  ppu->extraLeftRight = in->extraLeftRight;
  ppu->renderFlags = in->renderFlags;
  ppu->extraLeftCur = in->extraLeftCur;
  ppu->extraRightCur = in->extraRightCur;
  ppu->extraBottomCur = in->extraBottomCur;
  memcpy(ppu->oam, in->oam, sizeof(in->oam));
  if (cgram_changed) {
    memcpy(ppu->cgram, in->cgram, sizeof(in->cgram));
    ppu->paletteVersion++;
  }
  ppu->player2Count = in->player2Count;
  memcpy(ppu->player2Oam, in->player2Oam, sizeof(in->player2Oam));
  memcpy(ppu->player2Tiles, in->player2Tiles, sizeof(in->player2Tiles));
  memcpy(ppu->player2Sizes, in->player2Sizes, sizeof(in->player2Sizes));
  for (int i = 0; i < 2; i++) {
    DmaChannel *dc = &dma->channel[6 + i];
    const CoopHdmaChannel *hc = &in->hdma[i];
    dc->aAdr = hc->aAdr;
    dc->aBank = hc->aBank;
    dc->bAdr = hc->bAdr;
    dc->mode = hc->mode;
    dc->indBank = hc->indBank;
    dc->indirect = hc->indirect != 0;
  }
}

// Bounds-checked byte/word writers and readers for the frame codec.
typedef struct Wr { uint8 *p, *end; } Wr;
static bool W8(Wr *w, uint8 v) {
  if ((size_t)(w->end - w->p) < 1)
    return false;
  *w->p++ = v;
  return true;
}
static bool W16(Wr *w, uint16 v) {
  if ((size_t)(w->end - w->p) < 2)
    return false;
  memcpy(w->p, &v, 2);
  w->p += 2;
  return true;
}
static bool W32(Wr *w, uint32 v) {
  if ((size_t)(w->end - w->p) < 4)
    return false;
  memcpy(w->p, &v, 4);
  w->p += 4;
  return true;
}
static bool WBytes(Wr *w, const void *src, size_t n) {
  if ((size_t)(w->end - w->p) < n)
    return false;
  memcpy(w->p, src, n);
  w->p += n;
  return true;
}

typedef struct Rd { const uint8 *p, *end; } Rd;
static bool R8(Rd *r, uint8 *v) {
  if ((size_t)(r->end - r->p) < 1)
    return false;
  *v = *r->p++;
  return true;
}
static bool R16(Rd *r, uint16 *v) {
  if ((size_t)(r->end - r->p) < 2)
    return false;
  memcpy(v, r->p, 2);
  r->p += 2;
  return true;
}
static bool R32(Rd *r, uint32 *v) {
  if ((size_t)(r->end - r->p) < 4)
    return false;
  memcpy(v, r->p, 4);
  r->p += 4;
  return true;
}
static bool RBytes(Rd *r, void *dst, size_t n) {
  if ((size_t)(r->end - r->p) < n)
    return false;
  memcpy(dst, r->p, n);
  r->p += n;
  return true;
}

void CoopState_SyncEncoder(CoopStateEncoder *enc, const CoopWorldState *in) {
  memcpy(enc->cgram, in->cgram, sizeof(enc->cgram));
  memcpy(enc->hdmaTable, in->hdmaTable, sizeof(enc->hdmaTable));
  enc->player2Count = in->player2Count;
  memcpy(enc->player2Oam, in->player2Oam, sizeof(enc->player2Oam));
  memcpy(enc->player2Tiles, in->player2Tiles, sizeof(enc->player2Tiles));
  memcpy(enc->player2Sizes, in->player2Sizes, sizeof(enc->player2Sizes));
  enc->initialized = true;
}

int CoopState_EncodeFrame(CoopStateEncoder *enc, const CoopWorldState *in,
                          uint8 *out, int cap) {
  Wr w = { out, out + cap };
  bool ok = true;

  ok &= W32(&w, in->tick);
  ok &= W32(&w, in->seq);
  ok &= W16(&w, (uint16)in->guest_x);
  ok &= W16(&w, (uint16)in->guest_y);
  ok &= W8(&w, in->guest_anim);
  ok &= W8(&w, in->guest_dir);
  ok &= W8(&w, in->screenEnabled[0]);
  ok &= W8(&w, in->screenEnabled[1]);
  ok &= W8(&w, in->screenWindowed[0]);
  ok &= W8(&w, in->screenWindowed[1]);
  ok &= W8(&w, in->mosaicEnabled);
  ok &= W8(&w, in->mosaicSize);
  ok &= W16(&w, in->objTileAdr1);
  ok &= W16(&w, in->objTileAdr2);
  ok &= W8(&w, in->objSize);
  ok &= W8(&w, in->window1left);
  ok &= W8(&w, in->window1right);
  ok &= W8(&w, in->window2left);
  ok &= W8(&w, in->window2right);
  ok &= W32(&w, in->windowsel);
  ok &= W8(&w, in->clipMode);
  ok &= W8(&w, in->preventMathMode);
  ok &= W8(&w, in->addSubscreen);
  ok &= W8(&w, in->subtractColor);
  ok &= W8(&w, in->halfColor);
  ok &= W8(&w, in->mathEnabled);
  ok &= W8(&w, in->fixedColorR);
  ok &= W8(&w, in->fixedColorG);
  ok &= W8(&w, in->fixedColorB);
  ok &= W8(&w, in->forcedBlank);
  ok &= W8(&w, in->brightness);
  ok &= W8(&w, in->mode);
  for (int i = 0; i < 4; i++) {
    ok &= W16(&w, in->bgLayer[i].hScroll);
    ok &= W16(&w, in->bgLayer[i].vScroll);
    ok &= W8(&w, in->bgLayer[i].tilemapWider ? 1 : 0);
    ok &= W8(&w, in->bgLayer[i].tilemapHigher ? 1 : 0);
    ok &= W16(&w, in->bgLayer[i].tilemapAdr);
    ok &= W16(&w, in->bgLayer[i].tileAdr);
  }
  for (int i = 0; i < 8; i++)
    ok &= W16(&w, (uint16)in->m7matrix[i]);
  ok &= W8(&w, in->m7largeField);
  ok &= W8(&w, in->m7charFill);
  ok &= W8(&w, in->m7xFlip);
  ok &= W8(&w, in->m7yFlip);
  ok &= W8(&w, in->extraLeftRight);
  ok &= W8(&w, in->renderFlags);
  ok &= W8(&w, in->extraLeftCur);
  ok &= W8(&w, in->extraRightCur);
  ok &= W8(&w, in->extraBottomCur);
  ok &= W8(&w, in->music_cmd);
  ok &= W8(&w, in->sfx_ambient);
  ok &= W8(&w, in->sfx1);
  ok &= W8(&w, in->sfx2);
  ok &= W8(&w, in->markerMask);
  ok &= W16(&w, (uint16)in->markerX[0]);
  ok &= W16(&w, (uint16)in->markerX[1]);
  ok &= W16(&w, (uint16)in->markerY[0]);
  ok &= W16(&w, (uint16)in->markerY[1]);
  ok &= W8(&w, in->irq_latch);
  ok &= W16(&w, in->bg3_irq_scroll);
  ok &= W8(&w, in->hdma_en_copy);
  for (int i = 0; i < 2; i++) {
    ok &= W16(&w, in->hdma[i].aAdr);
    ok &= W8(&w, in->hdma[i].aBank);
    ok &= W8(&w, in->hdma[i].bAdr);
    ok &= W8(&w, in->hdma[i].mode);
    ok &= W8(&w, in->hdma[i].indBank);
    ok &= W8(&w, in->hdma[i].indirect);
  }
  ok &= WBytes(&w, in->oam, sizeof(in->oam));
  if (!ok)
    return -1;

  // CGRAM changed-word delta against the encoder mirror.
  int cg = DiffWords(in->cgram, enc->cgram, 0x100, w.p, (int)(w.end - w.p));
  if (cg < 0)
    return -1;
  w.p += cg;

  // Dynamic HDMA table changed-word delta against the encoder mirror.
  int hd = DiffWords(in->hdmaTable, enc->hdmaTable, kCoopState_HdmaTableWords,
                     w.p, (int)(w.end - w.p));
  if (hd < 0)
    return -1;
  w.p += hd;

  // Player-2 pose: sent only when it changed (or on the first frame).
  bool p2_changed = !enc->initialized ||
      enc->player2Count != in->player2Count ||
      memcmp(enc->player2Oam, in->player2Oam, sizeof(in->player2Oam)) != 0 ||
      memcmp(enc->player2Tiles, in->player2Tiles, sizeof(in->player2Tiles)) != 0 ||
      memcmp(enc->player2Sizes, in->player2Sizes, sizeof(in->player2Sizes)) != 0;
  if (!W8(&w, p2_changed ? 1 : 0))
    return -1;
  if (p2_changed) {
    if (!W8(&w, in->player2Count) ||
        !WBytes(&w, in->player2Oam, sizeof(in->player2Oam)) ||
        !WBytes(&w, in->player2Tiles, sizeof(in->player2Tiles)) ||
        !WBytes(&w, in->player2Sizes, sizeof(in->player2Sizes)))
      return -1;
  }

  // Commit mirrors only after the whole frame encoded successfully.
  memcpy(enc->cgram, in->cgram, sizeof(enc->cgram));
  memcpy(enc->hdmaTable, in->hdmaTable, sizeof(enc->hdmaTable));
  if (p2_changed) {
    enc->player2Count = in->player2Count;
    memcpy(enc->player2Oam, in->player2Oam, sizeof(enc->player2Oam));
    memcpy(enc->player2Tiles, in->player2Tiles, sizeof(enc->player2Tiles));
    memcpy(enc->player2Sizes, in->player2Sizes, sizeof(enc->player2Sizes));
  }
  enc->initialized = true;
  return (int)(w.p - out);
}

int CoopState_DecodeFrame(const uint8 *in, int len, CoopWorldState *out) {
  Rd r = { in, in + len };
  bool ok = true;
  uint16 t16 = 0;
  uint8 t8 = 0;

  ok &= R32(&r, &out->tick);
  ok &= R32(&r, &out->seq);
  ok &= R16(&r, &t16);
  out->guest_x = (int16)t16;
  ok &= R16(&r, &t16);
  out->guest_y = (int16)t16;
  ok &= R8(&r, &out->guest_anim);
  ok &= R8(&r, &out->guest_dir);
  ok &= R8(&r, &out->screenEnabled[0]);
  ok &= R8(&r, &out->screenEnabled[1]);
  ok &= R8(&r, &out->screenWindowed[0]);
  ok &= R8(&r, &out->screenWindowed[1]);
  ok &= R8(&r, &out->mosaicEnabled);
  ok &= R8(&r, &out->mosaicSize);
  ok &= R16(&r, &out->objTileAdr1);
  ok &= R16(&r, &out->objTileAdr2);
  ok &= R8(&r, &out->objSize);
  ok &= R8(&r, &out->window1left);
  ok &= R8(&r, &out->window1right);
  ok &= R8(&r, &out->window2left);
  ok &= R8(&r, &out->window2right);
  ok &= R32(&r, &out->windowsel);
  ok &= R8(&r, &out->clipMode);
  ok &= R8(&r, &out->preventMathMode);
  ok &= R8(&r, &out->addSubscreen);
  ok &= R8(&r, &out->subtractColor);
  ok &= R8(&r, &out->halfColor);
  ok &= R8(&r, &out->mathEnabled);
  ok &= R8(&r, &out->fixedColorR);
  ok &= R8(&r, &out->fixedColorG);
  ok &= R8(&r, &out->fixedColorB);
  ok &= R8(&r, &out->forcedBlank);
  ok &= R8(&r, &out->brightness);
  ok &= R8(&r, &out->mode);
  for (int i = 0; i < 4; i++) {
    ok &= R16(&r, &out->bgLayer[i].hScroll);
    ok &= R16(&r, &out->bgLayer[i].vScroll);
    ok &= R8(&r, &t8);
    out->bgLayer[i].tilemapWider = t8 != 0;
    ok &= R8(&r, &t8);
    out->bgLayer[i].tilemapHigher = t8 != 0;
    ok &= R16(&r, &out->bgLayer[i].tilemapAdr);
    ok &= R16(&r, &out->bgLayer[i].tileAdr);
  }
  for (int i = 0; i < 8; i++) {
    ok &= R16(&r, &t16);
    out->m7matrix[i] = (int16)t16;
  }
  ok &= R8(&r, &out->m7largeField);
  ok &= R8(&r, &out->m7charFill);
  ok &= R8(&r, &out->m7xFlip);
  ok &= R8(&r, &out->m7yFlip);
  ok &= R8(&r, &out->extraLeftRight);
  ok &= R8(&r, &out->renderFlags);
  ok &= R8(&r, &out->extraLeftCur);
  ok &= R8(&r, &out->extraRightCur);
  ok &= R8(&r, &out->extraBottomCur);
  ok &= R8(&r, &out->music_cmd);
  ok &= R8(&r, &out->sfx_ambient);
  ok &= R8(&r, &out->sfx1);
  ok &= R8(&r, &out->sfx2);
  ok &= R8(&r, &out->markerMask);
  ok &= R16(&r, &t16);
  out->markerX[0] = (int16)t16;
  ok &= R16(&r, &t16);
  out->markerX[1] = (int16)t16;
  ok &= R16(&r, &t16);
  out->markerY[0] = (int16)t16;
  ok &= R16(&r, &t16);
  out->markerY[1] = (int16)t16;
  ok &= R8(&r, &out->irq_latch);
  ok &= R16(&r, &out->bg3_irq_scroll);
  ok &= R8(&r, &out->hdma_en_copy);
  for (int i = 0; i < 2; i++) {
    ok &= R16(&r, &out->hdma[i].aAdr);
    ok &= R8(&r, &out->hdma[i].aBank);
    ok &= R8(&r, &out->hdma[i].bAdr);
    ok &= R8(&r, &out->hdma[i].mode);
    ok &= R8(&r, &out->hdma[i].indBank);
    ok &= R8(&r, &out->hdma[i].indirect);
  }
  ok &= RBytes(&r, out->oam, sizeof(out->oam));
  if (!ok)
    return -1;

  // CGRAM delta patched onto the previous CGRAM held by `out`.
  uint16 runs = 0;
  if (!R16(&r, &runs))
    return -1;
  for (int k = 0; k < runs; k++) {
    uint16 off = 0, n = 0;
    if (!R16(&r, &off) || !R16(&r, &n))
      return -1;
    if (n == 0 || off + n > 0x100)
      return -1;
    if (!RBytes(&r, out->cgram + off, (size_t)n * 2))
      return -1;
  }

  // HDMA table delta patched onto the previous table held by `out`.
  if (!R16(&r, &runs))
    return -1;
  for (int k = 0; k < runs; k++) {
    uint16 off = 0, n = 0;
    if (!R16(&r, &off) || !R16(&r, &n))
      return -1;
    if (n == 0 || off + n > kCoopState_HdmaTableWords)
      return -1;
    if (!RBytes(&r, out->hdmaTable + off, (size_t)n * 2))
      return -1;
  }

  // Player-2 pose, present only when it changed.
  uint8 p2_changed = 0;
  if (!R8(&r, &p2_changed))
    return -1;
  if (p2_changed) {
    if (!R8(&r, &out->player2Count) ||
        !RBytes(&r, out->player2Oam, sizeof(out->player2Oam)) ||
        !RBytes(&r, out->player2Tiles, sizeof(out->player2Tiles)) ||
        !RBytes(&r, out->player2Sizes, sizeof(out->player2Sizes)))
      return -1;
  }
  return (int)(r.p - in);
}

int CoopState_DiffVramBudget(const uint16 *cur, uint16 *mirror, uint8 *out, int cap) {
  if (cap < 8)
    return -1;
  int pos = 2;  // reserve run_count
  int runs = 0;
  for (int i = 0; i < kCoopState_VramWords; ) {
    if (cur[i] == mirror[i]) {
      i++;
      continue;
    }
    int start = i, len = 0;
    while (start + len < kCoopState_VramWords && cur[start + len] != mirror[start + len])
      len++;
    int room = (cap - pos - 4) / 2;
    if (room <= 0)
      break;
    if (len > room)
      len = room;
    Put16(out + pos, (uint16)start);
    Put16(out + pos + 2, (uint16)len);
    memcpy(out + pos + 4, cur + start, (size_t)len * 2);
    memcpy(mirror + start, cur + start, (size_t)len * 2);
    pos += 4 + len * 2;
    runs++;
    i = start + len;
  }
  Put16(out, (uint16)runs);
  return pos;
}

int CoopState_DiffSramBudget(const uint8 *cur, uint8 *mirror, uint8 *out, int cap) {
  if (cap < 2)
    return -1;
  int pos = 2;  // reserve block_count
  int blocks = 0;
  int total = kCoopState_SramBytes / kCoopState_SramBlock;
  for (int b = 0; b < total; b++) {
    const uint8 *c = cur + b * kCoopState_SramBlock;
    uint8 *m = mirror + b * kCoopState_SramBlock;
    if (memcmp(c, m, kCoopState_SramBlock) == 0)
      continue;
    if (pos + 1 + kCoopState_SramBlock > cap)
      break;
    out[pos] = (uint8)b;
    memcpy(out + pos + 1, c, kCoopState_SramBlock);
    memcpy(m, c, kCoopState_SramBlock);
    pos += 1 + kCoopState_SramBlock;
    blocks++;
  }
  Put16(out, (uint16)blocks);
  return pos;
}

static uint32 HashWords(uint32 h, const uint16 *p, int n) {
  for (int i = 0; i < n; i++) {
    uint16 v = p[i];
    h = (h ^ (v & 0xff)) * 16777619u;
    h = (h ^ (v >> 8)) * 16777619u;
  }
  return h;
}

uint32 CoopState_Hash(const CoopWorldState *ws, const uint16 *vram, const uint8 *sram) {
  // Canonical encoding: a zeroed encoder sends every nonzero CGRAM/HDMA word
  // and the full player-2 block, so the result depends only on `ws`.
  static CoopStateEncoder scratch_enc;
  static uint8 scratch[kCoopState_MaxPayload];
  memset(&scratch_enc, 0, sizeof(scratch_enc));
  int n = CoopState_EncodeFrame(&scratch_enc, ws, scratch, (int)sizeof(scratch));
  uint32 h = 2166136261u;
  for (int i = 0; i < n; i++)
    h = (h ^ scratch[i]) * 16777619u;
  h = HashWords(h, vram, kCoopState_VramWords);
  for (int i = 0; i < kCoopState_SramBytes; i++)
    h = (h ^ sram[i]) * 16777619u;
  return h;
}


void CoopStateStream_SyncHost(CoopStateStream *s, const CoopWorldState *ws,
                              const uint16 *vram, const uint8 *sram) {
  CoopState_SyncEncoder(&s->enc, ws);
  memcpy(s->vram, vram, sizeof(s->vram));
  memcpy(s->sram, sram, sizeof(s->sram));
  s->seq = 0;
  s->resync = false;
}

void CoopStateStream_ResetHost(CoopStateStream *s) {
  memset(&s->enc, 0, sizeof(s->enc));
  memset(s->vram, 0, sizeof(s->vram));
  memset(s->sram, 0, sizeof(s->sram));
  s->resync = true;
}

int CoopStateStream_Build(CoopStateStream *s, CoopWorldState *ws,
                          const uint16 *vram, const uint8 *sram,
                          uint8 *out, int cap) {
  if (cap < kCoopState_PayloadHeader + 8)
    return -1;
  ws->seq = ++s->seq;
  int pos = kCoopState_PayloadHeader;
  int n = CoopState_EncodeFrame(&s->enc, ws, out + pos, cap - pos);
  if (n < 0)
    return -1;
  int state_len = n;
  pos += n;

  int budget = IntMin(cap - pos, kCoopState_DeltaBudget);
  int vram_len = 0;
  if (budget >= 8) {
    vram_len = CoopState_DiffVramBudget(vram, s->vram, out + pos, budget);
    if (vram_len < 0)
      return -1;
    pos += vram_len;
    budget = IntMin(cap - pos, kCoopState_DeltaBudget - vram_len);
  }
  int sram_len = 0;
  if (budget >= 2) {
    sram_len = CoopState_DiffSramBudget(sram, s->sram, out + pos, budget);
    if (sram_len < 0)
      return -1;
    pos += sram_len;
  }

  uint16 flags = s->resync ? kCoopStateFlag_Resync : 0;
  s->resync = false;
  uint32 hash = CoopState_Hash(ws, vram, sram);
  Put16(out + 4, (uint16)state_len);
  Put16(out + 6, (uint16)vram_len);
  Put16(out + 8, (uint16)sram_len);
  Put16(out + 10, flags);
  memcpy(out + 0, &ws->seq, 4);
  memcpy(out + 12, &hash, 4);
  return pos;
}

bool CoopState_ParseHeader(const uint8 *payload, int len, CoopStateFrame *out) {
  if (len < kCoopState_PayloadHeader)
    return false;
  memcpy(&out->seq, payload + 0, 4);
  out->state_len = Get16(payload + 4);
  out->vram_len = Get16(payload + 6);
  out->sram_len = Get16(payload + 8);
  out->flags = Get16(payload + 10);
  memcpy(&out->hash, payload + 12, 4);
  return (int)out->state_len + (int)out->vram_len + (int)out->sram_len <=
         len - kCoopState_PayloadHeader;
}

int CoopStateStream_Apply(const uint8 *payload, int len, const CoopStateFrame *frame,
                          CoopWorldState *ws, uint16 *vram, uint8 *sram,
                          bool *matched) {
  int pos = kCoopState_PayloadHeader;
  int n = CoopState_DecodeFrame(payload + pos, frame->state_len, ws);
  if (n < 0 || n != frame->state_len)
    return -1;
  pos += frame->state_len;
  if (frame->vram_len) {
    if (frame->vram_len < 2 || pos + frame->vram_len > len)
      return -1;
    if (CoopState_ApplyVram(vram, payload + pos, frame->vram_len) != frame->vram_len)
      return -1;
    pos += frame->vram_len;
  }
  if (frame->sram_len) {
    if (frame->sram_len < 2 || pos + frame->sram_len > len)
      return -1;
    if (CoopState_ApplySram(sram, payload + pos, frame->sram_len) != frame->sram_len)
      return -1;
    pos += frame->sram_len;
  }
  if (matched)
    *matched = CoopState_Hash(ws, vram, sram) == frame->hash;
  return pos;
}


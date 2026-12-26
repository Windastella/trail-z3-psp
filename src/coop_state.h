#pragma once
#include "types.h"
#include "snes/ppu.h"
#include "snes/dma.h"

// Host->guest state streaming for host-authoritative co-op
// (see COOP_HOST_AUTHORITY.md). This module owns:
//   - CoopWorldState: the PPU/DMA render-input subset the shared render path
//     (ZeldaDrawPpuFrameWithCallback) reads, plus the three g_ram scalars and
//     the HDMA channel 6/7 configuration it depends on.
//   - Delta encoding for the two large buffers that change independently of
//     the per-frame register stream: VRAM (tile/background data) and the
//     8 KB SRAM mirror that feeds the guest's private map/inventory menu.
//
// Encoded streams are byte-packed. Multi-byte fields are written with
// memcpy/Get16 so an unaligned buffer on PSP can never fault.

enum {
  kCoopState_VramWords = 0x8000,
  kCoopState_SramBytes = 8192,
  kCoopState_SramBlock = 32,
};

// Mirrors the DmaChannel fields SimpleHdma_Init reads for channels 6 and 7.
// hdmaActive is intentionally omitted: dma_startDma(HDMAEN_copy, true) derives
// it on the guest from hdma_en_copy.
typedef struct CoopHdmaChannel {
  uint16 aAdr;
  uint8 aBank, bAdr, mode, indBank, indirect;
} CoopHdmaChannel;

// Everything needed to reproduce the host's rendered frame on the guest.
// POD and fixed-width; use CoopState_EncodeFrame/DecodeFrame for the wire.
// tick/seq and the guest_* echo fields are caller-owned; CoopState_Capture only
// fills the PPU/DMA-derived fields.
typedef struct CoopWorldState {
  uint32 tick, seq;
  // PPU register subset (snes/ppu.h).
  uint8 screenEnabled[2], screenWindowed[2];
  uint8 mosaicEnabled, mosaicSize;
  uint16 objTileAdr1, objTileAdr2;
  uint8 objSize;
  uint8 window1left, window1right, window2left, window2right;
  uint32 windowsel;
  uint8 clipMode, preventMathMode, addSubscreen, subtractColor, halfColor;
  uint8 mathEnabled, fixedColorR, fixedColorG, fixedColorB;
  uint8 forcedBlank, brightness, mode;
  BgLayer bgLayer[4];
  int16 m7matrix[8];
  uint8 m7largeField, m7charFill, m7xFlip, m7yFlip;
  uint8 extraLeftRight, renderFlags;
  // Scalars the shared render traversal reads from g_ram.
  uint8 irq_flag;
  uint16 selectfile_var8;
  uint8 hdma_en_copy;
  // HDMA channels 6 and 7.
  CoopHdmaChannel hdma[2];
  // Dynamic render buffers.
  uint16 oam[0x110];
  uint16 cgram[0x100];
  uint8 player2Count;
  uint16 player2Oam[24];
  uint16 player2Tiles[0x1b0];
  uint8 player2Sizes[12];
  // Guest echo for movement prediction/reconciliation.
  int16 guest_x, guest_y;
  uint8 guest_anim, guest_dir;
} CoopWorldState;

// Capture the render-relevant state from the host's live PPU/DMA plus the
// three g_ram scalars. Leaves tick/seq and the guest_* echo fields untouched.
void CoopState_Capture(const Ppu *ppu, const Dma *dma,
                       uint8 hdma_en_copy, uint8 irq_flag, uint16 selectfile_var8,
                       CoopWorldState *out);

// Push streamed state into the guest's Ppu/Dma. Bumps ppu->paletteVersion when
// cgram changed so PpuBeginDrawing rebuilds its color/blend caches. It does
// NOT write the g_ram scalars (hdma_en_copy / irq_flag / selectfile_var8) or
// touch hdmaActive (derived from hdma_en_copy); the guest frame loop copies
// those into g_ram before calling the render path.
void CoopState_Apply(const CoopWorldState *in, Ppu *ppu, Dma *dma);

// Host-side send state for the CoopWorldState wire codec. Keeps mirrors so
// unchanged CGRAM and player-2 pose data are omitted from each frame.
typedef struct CoopStateEncoder {
  bool initialized;
  uint16 cgram[0x100];
  uint8 player2Count;
  uint16 player2Oam[24];
  uint16 player2Tiles[0x1b0];
  uint8 player2Sizes[12];
} CoopStateEncoder;

// Encode the scalar/OAM/CGRAM/player2 portion of `in` into `out`. CGRAM is
// sent as a changed-word delta; player-2 data is sent only when it changed.
// The fixed part (scalars + OAM + empty CGRAM delta + player-2 flag) is 672
// bytes; a changed CGRAM adds its delta stream and a changed player-2 pose
// adds 925 bytes. Returns bytes written, or -1 if `cap` is too small (encoder
// mirrors are left untouched so a retry still carries the pending change).
int CoopState_EncodeFrame(CoopStateEncoder *enc, const CoopWorldState *in,
                          uint8 *out, int cap);

// Decode a frame into `out`. `out->cgram` must hold the previous CGRAM (it is
// patched in place); player-2 fields are only overwritten when the frame
// carries them, so the previous pose is preserved across unchanged frames.
// Returns bytes consumed, or -1 if the stream is truncated/malformed.
int CoopState_DecodeFrame(const uint8 *in, int len, CoopWorldState *out);

// Diff `cur` against the host's last-sent `mirror` and write changed runs to
// `out`. Format: uint16 run_count, then per run: uint16 offset, uint16 len,
// len * uint16 data (little-endian words). On success the mirror is updated
// to `cur` and the byte count written is returned. Returns -1 if the encoded
// delta would exceed `cap`; the mirror is left untouched in that case so the
// caller can fall back to a full burst and retry.
int CoopState_DiffVram(const uint16 *cur, uint16 *mirror, uint8 *out, int cap);

// Apply a VRAM delta stream of `len` bytes to `dst`. Returns the number of
// bytes consumed, or -1 if the stream is truncated/malformed.
int CoopState_ApplyVram(uint16 *dst, const uint8 *in, int len);

// Diff `cur` against the host's last-sent `mirror` at 32-byte block
// granularity and write changed blocks to `out`. Format: uint16 block_count,
// then per block: uint8 block_index, uint8 data[32]. Same return/rollback
// contract as CoopState_DiffVram.
int CoopState_DiffSram(const uint8 *cur, uint8 *mirror, uint8 *out, int cap);

// Apply an SRAM delta stream of `len` bytes to `dst`. Returns bytes consumed,
// or -1 if the stream is truncated/malformed.
int CoopState_ApplySram(uint8 *dst, const uint8 *in, int len);

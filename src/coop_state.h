#pragma once
#include "types.h"
#include "snes/ppu.h"
#include "snes/dma.h"

// Host->guest state streaming for host-authoritative co-op
// (see COOP_HOST_AUTHORITY.md). This module owns:
//   - CoopWorldState: the PPU/DMA render-input subset the shared render path
//     (ZeldaDrawPpuFrameWithCallback) reads, plus the g_ram scalars and the
//     HDMA channel 6/7 configuration (and dynamic table) it depends on, the
//     audio commands the host NMI consumed, and the player markers.
//   - Delta encoding for the two large buffers that change independently of
//     the per-frame register stream: VRAM (tile/background data) and the
//     8 KB SRAM mirror that feeds the guest's private map/inventory menu.
//   - The per-frame payload: state frame + VRAM delta + SRAM delta, a parity
//     hash, and the resync flag (§4.3 / §4.5 of the plan).
//
// Encoded streams are byte-packed. Multi-byte fields are written with
// memcpy/Get16 so an unaligned buffer on PSP can never fault.

enum {
  kCoopState_VramWords = 0x8000,
  kCoopState_SramBytes = 8192,
  kCoopState_SramBlock = 32,
  // hdma_table_dynamic (g_ram+0x1DBA0): the shared render traversal reads it
  // through HDMA channel 6/7 sources 0x1b00/0x1be0/0x1bf0.
  kCoopState_HdmaTableWords = 224,
  // One host->guest frame payload: 16 byte header, then the state frame, then
  // the VRAM delta, then the SRAM delta.
  kCoopState_PayloadHeader = 16,
  kCoopState_DeltaBudget = 6144,  // delta bytes per frame (bounded bursts)
  kCoopState_MaxPayload = 8192,
};

// Payload header flags.
enum {
  // The host dropped its mirrors: the guest must zero its VRAM/SRAM/state
  // before applying this frame.
  kCoopStateFlag_Resync = 1,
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
  // Side columns/rows the host rendered for the current camera, already
  // clamped to extraLeftRight. The host derives these from g_ram at capture
  // time, so the guest never runs its own camera logic.
  uint8 extraLeftCur, extraRightCur, extraBottomCur;
  // Scalars the shared render traversal reads from g_ram.
  uint8 irq_latch;
  uint16 bg3_irq_scroll;
  uint8 hdma_en_copy;
  // HDMA channels 6 and 7.
  CoopHdmaChannel hdma[2];
  // hdma_table_dynamic contents (delta coded on the wire).
  uint16 hdmaTable[kCoopState_HdmaTableWords];
  // Audio commands the host NMI consumed this frame (music + sound effects).
  // The guest replays them through its own NMI so both devices stay in sync.
  uint8 music_cmd, sfx_ambient, sfx1, sfx2;
  // Off-screen player markers in viewport coordinates (bit0 = host, bit1 =
  // guest). Each device clamps them to its own window.
  uint8 markerMask;
  int16 markerX[2], markerY[2];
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
// three g_ram scalars. Leaves tick/seq, the hdma table, audio, markers and the
// guest_* echo fields untouched (filled by the game-side capture wrapper).
void CoopState_Capture(const Ppu *ppu, const Dma *dma,
                       uint8 hdma_en_copy, uint8 irq_latch, uint16 bg3_irq_scroll,
                       CoopWorldState *out);

// Push streamed state into the guest's Ppu/Dma. Bumps ppu->paletteVersion when
// cgram changed so PpuBeginDrawing rebuilds its color/blend caches. It does
// NOT write the g_ram scalars (hdma_en_copy / irq_latch / bg3_irq_scroll /
// hdma_table_dynamic) or touch hdmaActive (derived from hdma_en_copy); the
// guest frame loop copies those into g_ram before calling the render path.
void CoopState_Apply(const CoopWorldState *in, Ppu *ppu, Dma *dma);

// Host-side send state for the CoopWorldState wire codec. Keeps mirrors so
// unchanged CGRAM, HDMA table and player-2 pose data are omitted from each
// frame.
typedef struct CoopStateEncoder {
  bool initialized;
  uint16 cgram[0x100];
  uint16 hdmaTable[kCoopState_HdmaTableWords];
  uint8 player2Count;
  uint16 player2Oam[24];
  uint16 player2Tiles[0x1b0];
  uint8 player2Sizes[12];
} CoopStateEncoder;

// Adopt `in` as the already-transferred state: the next frame only carries
// what changed since (used right after a snapshot join).
void CoopState_SyncEncoder(CoopStateEncoder *enc, const CoopWorldState *in);

// Encode the scalar/OAM/CGRAM/HDMA/player2 portion of `in` into `out`. CGRAM
// and the HDMA table are sent as changed-word deltas; player-2 data is sent
// only when it changed. The fixed part (scalars + audio + markers + OAM +
// empty CGRAM/HDMA deltas + player-2 flag) is 690 bytes; changed CGRAM/HDMA
// runs add their delta streams and a changed player-2 pose adds 925 bytes.
// Returns bytes written, or -1 if `cap` is too small (encoder mirrors are left
// untouched so a retry still carries the pending change).
int CoopState_EncodeFrame(CoopStateEncoder *enc, const CoopWorldState *in,
                          uint8 *out, int cap);

// Decode a frame into `out`. `out->cgram` and `out->hdmaTable` must hold the
// previous values (they are patched in place); player-2 fields are only
// overwritten when the frame carries them, so the previous pose is preserved
// across unchanged frames. Returns bytes consumed, or -1 if the stream is
// truncated/malformed.
int CoopState_DecodeFrame(const uint8 *in, int len, CoopWorldState *out);

// Hash of everything the guest renders from: the canonical encoding of `ws`
// plus VRAM and SRAM. Host and guest compare it to detect a broken delta
// stream. Not reentrant (uses a scratch encoder).
uint32 CoopState_Hash(const CoopWorldState *ws, const uint16 *vram, const uint8 *sram);

// Diff `cur` against the host's last-sent `mirror` and write changed runs to
// `out`. Format: uint16 run_count, then per run: uint16 offset, uint16 len,
// len * uint16 data (little-endian words). On success the mirror is updated
// to `cur` and the byte count written is returned. Returns -1 if the encoded
// delta would exceed `cap`; the mirror is left untouched in that case so the
// caller can fall back to a full burst and retry.
int CoopState_DiffVram(const uint16 *cur, uint16 *mirror, uint8 *out, int cap);

// Budgeted variant of CoopState_DiffVram: writes at most `cap` bytes and
// advances `mirror` only for the runs that were written, so a large change is
// drained over several frames. Runs are split at the cap boundary. Requires
// cap >= 8; returns the bytes written (at least 2).
int CoopState_DiffVramBudget(const uint16 *cur, uint16 *mirror, uint8 *out, int cap);

// Apply a VRAM delta stream of `len` bytes to `dst`. Returns the number of
// bytes consumed, or -1 if the stream is truncated/malformed.
int CoopState_ApplyVram(uint16 *dst, const uint8 *in, int len);

// Diff `cur` against the host's last-sent `mirror` at 32-byte block
// granularity and write changed blocks to `out`. Format: uint16 block_count,
// then per block: uint8 block_index, uint8 data[32]. Same return/rollback
// contract as CoopState_DiffVram.
int CoopState_DiffSram(const uint8 *cur, uint8 *mirror, uint8 *out, int cap);

// Budgeted variant of CoopState_DiffSram; same contract as
// CoopState_DiffVramBudget (requires cap >= 2; returns the bytes written).
int CoopState_DiffSramBudget(const uint8 *cur, uint8 *mirror, uint8 *out, int cap);

// Apply an SRAM delta stream of `len` bytes to `dst`. Returns bytes consumed,
// or -1 if the stream is truncated/malformed.
int CoopState_ApplySram(uint8 *dst, const uint8 *in, int len);

// Host-side send state for the whole per-frame payload: the frame encoder
// mirrors plus mirrors of the VRAM and SRAM the guest currently holds.
typedef struct CoopStateStream {
  CoopStateEncoder enc;
  uint16 vram[kCoopState_VramWords];
  uint8 sram[kCoopState_SramBytes];
  uint32 seq;
  bool resync;
} CoopStateStream;

// Host: adopt the live state as the guest's baseline (after a snapshot).
void CoopStateStream_SyncHost(CoopStateStream *s, const CoopWorldState *ws,
                              const uint16 *vram, const uint8 *sram);

// Host: forget what the guest holds. The next payload carries
// kCoopStateFlag_Resync and every nonzero word/block is sent again.
void CoopStateStream_ResetHost(CoopStateStream *s);

// Host: encode one frame payload. Assigns ws->seq = ++s->seq. Returns the
// payload length, or -1 if `cap` is too small.
int CoopStateStream_Build(CoopStateStream *s, CoopWorldState *ws,
                          const uint16 *vram, const uint8 *sram,
                          uint8 *out, int cap);

// Payload header.
typedef struct CoopStateFrame {
  uint32 seq;
  uint16 state_len, vram_len, sram_len, flags;
  uint32 hash;
} CoopStateFrame;

bool CoopState_ParseHeader(const uint8 *payload, int len, CoopStateFrame *out);

// Guest: decode + apply a complete payload. `ws`/`vram`/`sram` hold the
// previous frame's state. Returns the payload length consumed, or -1 if the
// payload is malformed. *matched is set when the applied state hashes to the
// host's value.
int CoopStateStream_Apply(const uint8 *payload, int len, const CoopStateFrame *frame,
                          CoopWorldState *ws, uint16 *vram, uint8 *sram,
                          bool *matched);

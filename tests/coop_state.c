// Round-trip checks for the co-op VRAM/SRAM delta codec (Phase 0).
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "src/coop_state.h"

static uint16 cur_vram[kCoopState_VramWords];
static uint16 mirror_vram[kCoopState_VramWords];
static uint16 snap_vram[kCoopState_VramWords];
static uint16 dst_vram[kCoopState_VramWords];

static uint8 cur_sram[kCoopState_SramBytes];
static uint8 mirror_sram[kCoopState_SramBytes];
static uint8 snap_sram[kCoopState_SramBytes];
static uint8 dst_sram[kCoopState_SramBytes];

// Worst-case VRAM delta: 16384 single-word runs * (4 header + 2 data) bytes.
static uint8 packet[kCoopState_VramWords * 4];

static uint32 rng = 0x1234567u;
static uint32 Rnd(void) {
  rng = rng * 1664525u + 1013904223u;
  return rng;
}

static void TestVramRoundTrip(void) {
  for (int i = 0; i < kCoopState_VramWords; i++)
    mirror_vram[i] = (uint16)Rnd();
  memcpy(cur_vram, mirror_vram, sizeof(cur_vram));
  for (int k = 0; k < 600; k++)
    cur_vram[Rnd() % kCoopState_VramWords] ^= (uint16)(Rnd() | 1);
  memcpy(dst_vram, mirror_vram, sizeof(dst_vram));

  int n = CoopState_DiffVram(cur_vram, mirror_vram, packet, (int)sizeof(packet));
  assert(n > 0);
  assert(memcmp(mirror_vram, cur_vram, sizeof(cur_vram)) == 0);

  int consumed = CoopState_ApplyVram(dst_vram, packet, n);
  assert(consumed == n);
  assert(memcmp(dst_vram, cur_vram, sizeof(cur_vram)) == 0);

  // A second diff with no further changes is an empty (2-byte) stream.
  n = CoopState_DiffVram(cur_vram, mirror_vram, packet, (int)sizeof(packet));
  assert(n == 2);
  assert(packet[0] == 0 && packet[1] == 0);
  assert(CoopState_ApplyVram(dst_vram, packet, n) == 2);
}

static void TestVramRollbackOnCap(void) {
  memcpy(cur_vram, mirror_vram, sizeof(cur_vram));
  for (int i = 0; i < kCoopState_VramWords; i += 2)
    cur_vram[i] ^= 1;  // alternating: worst-case number of runs
  memcpy(snap_vram, mirror_vram, sizeof(snap_vram));

  // Too small: must fail and leave the mirror untouched.
  int n = CoopState_DiffVram(cur_vram, mirror_vram, packet, 4);
  assert(n == -1);
  assert(memcmp(mirror_vram, snap_vram, sizeof(snap_vram)) == 0);

  // Retry with room: succeeds and the mirror now tracks cur.
  n = CoopState_DiffVram(cur_vram, mirror_vram, packet, (int)sizeof(packet));
  assert(n > 0);
  assert(memcmp(mirror_vram, cur_vram, sizeof(cur_vram)) == 0);
  assert(CoopState_ApplyVram(dst_vram, packet, n) == n);
  assert(memcmp(dst_vram, cur_vram, sizeof(cur_vram)) == 0);
}

static void TestVramMalformed(void) {
  uint16 target[4] = {0, 0, 0, 0};
  uint8 bad[8] = {1, 0};  // run_count = 1, but no run data follows
  assert(CoopState_ApplyVram(target, bad, (int)sizeof(bad)) == -1);
  assert(CoopState_ApplyVram(target, bad, 1) == -1);
  memset(bad, 0, sizeof(bad));
  bad[0] = 1;  // run_count = 1
  bad[2] = 0xff; bad[3] = 0xff;  // offset
  bad[4] = 2;    // len = 2, but data missing/overruns
  assert(CoopState_ApplyVram(target, bad, 8) == -1);
}

static void TestSramRoundTrip(void) {
  for (int i = 0; i < kCoopState_SramBytes; i++)
    mirror_sram[i] = (uint8)Rnd();
  memcpy(cur_sram, mirror_sram, sizeof(cur_sram));
  int blocks = kCoopState_SramBytes / kCoopState_SramBlock;
  for (int k = 0; k < 20; k++) {
    int b = (int)(Rnd() % (uint32)blocks) * kCoopState_SramBlock;
    cur_sram[b + (Rnd() & (kCoopState_SramBlock - 1))] ^= 0x5a;
  }
  memcpy(dst_sram, mirror_sram, sizeof(dst_sram));

  int n = CoopState_DiffSram(cur_sram, mirror_sram, packet, (int)sizeof(packet));
  assert(n > 0);
  assert(memcmp(mirror_sram, cur_sram, sizeof(cur_sram)) == 0);

  int consumed = CoopState_ApplySram(dst_sram, packet, n);
  assert(consumed == n);
  assert(memcmp(dst_sram, cur_sram, sizeof(cur_sram)) == 0);

  // Steady state: empty stream.
  n = CoopState_DiffSram(cur_sram, mirror_sram, packet, (int)sizeof(packet));
  assert(n == 2);
  assert(packet[0] == 0 && packet[1] == 0);
  assert(CoopState_ApplySram(dst_sram, packet, n) == 2);
}

static void TestSramRollbackOnCap(void) {
  for (int i = 0; i < kCoopState_SramBytes; i++)
    cur_sram[i] = (uint8)~mirror_sram[i];  // every block differs
  memcpy(snap_sram, mirror_sram, sizeof(snap_sram));
  int n = CoopState_DiffSram(cur_sram, mirror_sram, packet, 8);
  assert(n == -1);
  assert(memcmp(mirror_sram, snap_sram, sizeof(snap_sram)) == 0);
  n = CoopState_DiffSram(cur_sram, mirror_sram, packet, (int)sizeof(packet));
  assert(n > 0);
  assert(memcmp(mirror_sram, cur_sram, sizeof(cur_sram)) == 0);
}

static Ppu host_ppu, guest_ppu;
static Dma host_dma, guest_dma;
static CoopWorldState ws;

static void TestCaptureApplyRoundTrip(void) {
  memset(&host_ppu, 0, sizeof(host_ppu));
  memset(&guest_ppu, 0, sizeof(guest_ppu));
  memset(&host_dma, 0, sizeof(host_dma));
  memset(&guest_dma, 0, sizeof(guest_dma));
  memset(&ws, 0, sizeof(ws));

  host_ppu.screenEnabled[0] = 0x17;
  host_ppu.screenEnabled[1] = 0x13;
  host_ppu.screenWindowed[0] = 1;
  host_ppu.mosaicEnabled = 1;
  host_ppu.mosaicSize = 3;
  host_ppu.objTileAdr1 = 0x4000;
  host_ppu.objTileAdr2 = 0x5000;
  host_ppu.objSize = 2;
  host_ppu.window1left = 0x10;
  host_ppu.window1right = 0x20;
  host_ppu.window2left = 0x30;
  host_ppu.window2right = 0x40;
  host_ppu.windowsel = 0x03020100u;
  host_ppu.clipMode = 2;
  host_ppu.preventMathMode = 1;
  host_ppu.addSubscreen = true;
  host_ppu.subtractColor = true;
  host_ppu.halfColor = false;
  host_ppu.mathEnabled = 0x22;
  host_ppu.fixedColorR = 5;
  host_ppu.fixedColorG = 6;
  host_ppu.fixedColorB = 7;
  host_ppu.forcedBlank = false;
  host_ppu.brightness = 15;
  host_ppu.mode = 1;
  host_ppu.bgLayer[2].hScroll = 0x1234;
  host_ppu.bgLayer[2].vScroll = 0x5678;
  host_ppu.bgLayer[2].tilemapWider = true;
  host_ppu.bgLayer[2].tilemapAdr = 0x2000;
  host_ppu.bgLayer[3].tileAdr = 0x3000;
  host_ppu.m7matrix[3] = -1234;
  host_ppu.m7matrix[5] = 2000;
  host_ppu.m7largeField = true;
  host_ppu.m7charFill = true;
  host_ppu.m7xFlip = true;
  host_ppu.m7yFlip = false;
  host_ppu.extraLeftRight = 96;
  host_ppu.renderFlags = 5;
  for (int i = 0; i < 0x110; i++)
    host_ppu.oam[i] = (uint16)Rnd();
  for (int i = 0; i < 0x100; i++)
    host_ppu.cgram[i] = (uint16)Rnd();
  host_ppu.player2Count = 7;
  for (int i = 0; i < 24; i++)
    host_ppu.player2Oam[i] = (uint16)Rnd();
  for (int i = 0; i < 0x1b0; i++)
    host_ppu.player2Tiles[i] = (uint16)Rnd();
  for (int i = 0; i < 12; i++)
    host_ppu.player2Sizes[i] = (uint8)Rnd();

  host_dma.channel[6].aAdr = 0xdd27;
  host_dma.channel[6].aBank = 0x0a;
  host_dma.channel[6].bAdr = 0x22;
  host_dma.channel[6].mode = 4;
  host_dma.channel[6].indirect = false;
  host_dma.channel[7].aAdr = 0x1b00;
  host_dma.channel[7].aBank = 0x00;
  host_dma.channel[7].bAdr = 0x26;
  host_dma.channel[7].mode = 2;
  host_dma.channel[7].indirect = true;
  host_dma.channel[7].indBank = 0x7e;

  guest_ppu.paletteVersion = 5;
  ws.tick = 99;
  ws.seq = 7;
  ws.guest_x = 42;

  CoopState_Capture(&host_ppu, &host_dma, 0x40, 0x80, 0x1234, &ws);
  // Caller-owned fields must be untouched by capture.
  assert(ws.tick == 99 && ws.seq == 7 && ws.guest_x == 42);

  CoopState_Apply(&ws, &guest_ppu, &guest_dma);

  assert(guest_ppu.screenEnabled[0] == 0x17 && guest_ppu.screenEnabled[1] == 0x13);
  assert(guest_ppu.screenWindowed[0] == 1);
  assert(guest_ppu.mosaicEnabled == 1 && guest_ppu.mosaicSize == 3);
  assert(guest_ppu.objTileAdr1 == 0x4000 && guest_ppu.objTileAdr2 == 0x5000);
  assert(guest_ppu.objSize == 2);
  assert(guest_ppu.window1left == 0x10 && guest_ppu.window2right == 0x40);
  assert(guest_ppu.windowsel == 0x03020100u);
  assert(guest_ppu.addSubscreen == true && guest_ppu.subtractColor == true &&
         guest_ppu.halfColor == false);
  assert(guest_ppu.mathEnabled == 0x22);
  assert(guest_ppu.fixedColorR == 5 && guest_ppu.fixedColorB == 7);
  assert(guest_ppu.forcedBlank == false && guest_ppu.brightness == 15 &&
         guest_ppu.mode == 1);
  assert(guest_ppu.bgLayer[2].hScroll == 0x1234 &&
         guest_ppu.bgLayer[2].vScroll == 0x5678 &&
         guest_ppu.bgLayer[2].tilemapWider == true &&
         guest_ppu.bgLayer[2].tilemapAdr == 0x2000 &&
         guest_ppu.bgLayer[3].tileAdr == 0x3000);
  assert(guest_ppu.m7matrix[3] == -1234 && guest_ppu.m7matrix[5] == 2000);
  assert(guest_ppu.m7largeField == true && guest_ppu.m7charFill == true &&
         guest_ppu.m7xFlip == true && guest_ppu.m7yFlip == false);
  assert(guest_ppu.extraLeftRight == 96 && guest_ppu.renderFlags == 5);
  assert(memcmp(guest_ppu.oam, host_ppu.oam, sizeof(host_ppu.oam)) == 0);
  assert(memcmp(guest_ppu.cgram, host_ppu.cgram, sizeof(host_ppu.cgram)) == 0);
  assert(guest_ppu.player2Count == 7);
  assert(memcmp(guest_ppu.player2Oam, host_ppu.player2Oam,
                sizeof(host_ppu.player2Oam)) == 0);
  assert(memcmp(guest_ppu.player2Tiles, host_ppu.player2Tiles,
                sizeof(host_ppu.player2Tiles)) == 0);
  assert(memcmp(guest_ppu.player2Sizes, host_ppu.player2Sizes,
                sizeof(host_ppu.player2Sizes)) == 0);

  assert(ws.hdma[0].aAdr == 0xdd27 && ws.hdma[0].aBank == 0x0a &&
         ws.hdma[0].bAdr == 0x22 && ws.hdma[0].mode == 4 &&
         ws.hdma[0].indirect == 0);
  assert(ws.hdma[1].aAdr == 0x1b00 && ws.hdma[1].indirect == 1 &&
         ws.hdma[1].indBank == 0x7e);
  assert(guest_dma.channel[6].aAdr == 0xdd27 &&
         guest_dma.channel[6].aBank == 0x0a &&
         guest_dma.channel[6].bAdr == 0x22 &&
         guest_dma.channel[6].mode == 4 &&
         guest_dma.channel[6].indirect == false);
  assert(guest_dma.channel[7].aAdr == 0x1b00 &&
         guest_dma.channel[7].indirect == true &&
         guest_dma.channel[7].indBank == 0x7e);
  // hdmaActive is derived from hdma_en_copy, not from CoopState_Apply.
  assert(guest_dma.channel[6].hdmaActive == false);
  assert(ws.hdma_en_copy == 0x40 && ws.irq_flag == 0x80 &&
         ws.selectfile_var8 == 0x1234);

  // cgram changed once -> paletteVersion bumped once; identical re-apply is a
  // no-op for the cache version.
  assert(guest_ppu.paletteVersion == 6);
  CoopState_Apply(&ws, &guest_ppu, &guest_dma);
  assert(guest_ppu.paletteVersion == 6);
}

static CoopStateEncoder enc;
static CoopWorldState host_ws, guest_ws;
static uint8 frame[4096];

static void TestFrameCodec(void) {
  memset(&enc, 0, sizeof(enc));
  memset(&guest_ws, 0, sizeof(guest_ws));
  memset(&host_ws, 0, sizeof(host_ws));
  host_ws.tick = 123;
  host_ws.seq = 45;
  host_ws.guest_x = 77;
  host_ws.guest_y = 88;
  host_ws.guest_anim = 3;
  host_ws.guest_dir = 2;
  CoopState_Capture(&host_ppu, &host_dma, 0x41, 0x81, 0x2222, &host_ws);

  int n = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n > 0);
  assert(CoopState_DecodeFrame(frame, n, &guest_ws) == n);
  assert(guest_ws.tick == 123 && guest_ws.seq == 45);
  assert(guest_ws.guest_x == 77 && guest_ws.guest_y == 88 &&
         guest_ws.guest_anim == 3 && guest_ws.guest_dir == 2);
  assert(guest_ws.screenEnabled[0] == host_ws.screenEnabled[0] &&
         guest_ws.screenWindowed[0] == host_ws.screenWindowed[0]);
  assert(guest_ws.windowsel == host_ws.windowsel);
  assert(guest_ws.mode == host_ws.mode &&
         guest_ws.brightness == host_ws.brightness);
  assert(guest_ws.bgLayer[2].hScroll == host_ws.bgLayer[2].hScroll &&
         guest_ws.bgLayer[2].tilemapWider == host_ws.bgLayer[2].tilemapWider);
  assert(guest_ws.m7matrix[3] == host_ws.m7matrix[3]);
  assert(guest_ws.m7largeField == host_ws.m7largeField);
  assert(guest_ws.irq_flag == 0x81 && guest_ws.hdma_en_copy == 0x41 &&
         guest_ws.selectfile_var8 == 0x2222);
  assert(guest_ws.hdma[0].aAdr == host_ws.hdma[0].aAdr &&
         guest_ws.hdma[1].indirect == host_ws.hdma[1].indirect);
  assert(memcmp(guest_ws.oam, host_ws.oam, sizeof(host_ws.oam)) == 0);
  assert(memcmp(guest_ws.cgram, host_ws.cgram, sizeof(host_ws.cgram)) == 0);
  assert(guest_ws.player2Count == host_ws.player2Count);
  assert(memcmp(guest_ws.player2Tiles, host_ws.player2Tiles,
                sizeof(host_ws.player2Tiles)) == 0);

  // Unchanged second frame: fixed scalar+OAM+CGRAM-delta+flag = 672 bytes.
  int n2 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n2 == 672);
  assert(CoopState_DecodeFrame(frame, n2, &guest_ws) == n2);

  // A single CGRAM word change adds one 6-byte run (header already counted).
  host_ws.cgram[100] ^= 0x1234;
  int n3 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n3 == 672 + 6);
  assert(CoopState_DecodeFrame(frame, n3, &guest_ws) == n3);
  assert(guest_ws.cgram[100] == host_ws.cgram[100]);

  // A player-2 pose change carries the 925-byte raw block; CGRAM is unchanged
  // relative to the encoder mirror updated by the previous frame.
  host_ws.player2Count = 9;
  host_ws.player2Oam[0] ^= 0xffff;
  int n4 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n4 == 672 + 925);
  assert(CoopState_DecodeFrame(frame, n4, &guest_ws) == n4);
  assert(guest_ws.player2Count == 9 &&
         guest_ws.player2Oam[0] == host_ws.player2Oam[0]);

  // Cap rollback: a too-small buffer fails and leaves the encoder mirrors
  // untouched, so a retry still carries the pending CGRAM change.
  host_ws.cgram[200] ^= 0x00ff;
  assert(CoopState_EncodeFrame(&enc, &host_ws, frame, 400) == -1);
  int n5 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n5 == 672 + 6);  // cgram run only; player-2 mirrors already match
  assert(CoopState_DecodeFrame(frame, n5, &guest_ws) == n5);
  assert(guest_ws.cgram[200] == host_ws.cgram[200]);
  assert(guest_ws.player2Count == 9);
}

int main(void) {
  TestVramRoundTrip();
  TestVramRollbackOnCap();
  TestVramMalformed();
  TestSramRoundTrip();
  TestSramRollbackOnCap();
  TestCaptureApplyRoundTrip();
  TestFrameCodec();
  printf("ok\n");
  return 0;
}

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
  host_ppu.extraLeftCur = 6;
  host_ppu.extraRightCur = 7;
  host_ppu.extraBottomCur = 8;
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
  assert(guest_ppu.extraLeftCur == 6 && guest_ppu.extraRightCur == 7 &&
         guest_ppu.extraBottomCur == 8);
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
  assert(ws.hdma_en_copy == 0x40 && ws.irq_latch == 0x80 &&
         ws.bg3_irq_scroll == 0x1234);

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
  host_ws.music_cmd = 0x1a;
  host_ws.sfx_ambient = 0x2b;
  host_ws.sfx1 = 0x3c;
  host_ws.sfx2 = 0x4d;
  host_ws.markerMask = 3;
  host_ws.markerX[0] = -12;
  host_ws.markerY[0] = 40;
  host_ws.markerX[1] = 300;
  host_ws.markerY[1] = -7;
  host_ws.hdmaTable[7] = 0x4321;
  host_ws.hdmaTable[kCoopState_HdmaTableWords - 1] = 0xbeef;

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
  assert(guest_ws.irq_latch == 0x81 && guest_ws.hdma_en_copy == 0x41 &&
         guest_ws.bg3_irq_scroll == 0x2222);
  assert(guest_ws.hdma[0].aAdr == host_ws.hdma[0].aAdr &&
         guest_ws.hdma[1].indirect == host_ws.hdma[1].indirect);
  assert(guest_ws.music_cmd == 0x1a && guest_ws.sfx_ambient == 0x2b &&
         guest_ws.sfx1 == 0x3c && guest_ws.sfx2 == 0x4d);
  assert(guest_ws.markerMask == 3 && guest_ws.markerX[0] == -12 &&
         guest_ws.markerY[0] == 40 && guest_ws.markerX[1] == 300 &&
         guest_ws.markerY[1] == -7);
  assert(guest_ws.hdmaTable[7] == 0x4321 &&
         guest_ws.hdmaTable[kCoopState_HdmaTableWords - 1] == 0xbeef);
  assert(memcmp(guest_ws.oam, host_ws.oam, sizeof(host_ws.oam)) == 0);
  assert(memcmp(guest_ws.cgram, host_ws.cgram, sizeof(host_ws.cgram)) == 0);
  assert(guest_ws.player2Count == host_ws.player2Count);
  assert(memcmp(guest_ws.player2Tiles, host_ws.player2Tiles,
                sizeof(host_ws.player2Tiles)) == 0);

  // Unchanged second frame: fixed scalar+OAM+CGRAM/HDMA deltas+flag = 690 bytes.
  int n2 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n2 == 690);
  assert(CoopState_DecodeFrame(frame, n2, &guest_ws) == n2);

  // A single CGRAM word change adds one 6-byte run (header already counted).
  host_ws.cgram[100] ^= 0x1234;
  int n3 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n3 == 690 + 6);
  assert(CoopState_DecodeFrame(frame, n3, &guest_ws) == n3);
  assert(guest_ws.cgram[100] == host_ws.cgram[100]);

  // A player-2 pose change carries the 925-byte raw block; CGRAM is unchanged
  // relative to the encoder mirror updated by the previous frame.
  host_ws.player2Count = 9;
  host_ws.player2Oam[0] ^= 0xffff;
  int n4 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n4 == 690 + 925);
  assert(CoopState_DecodeFrame(frame, n4, &guest_ws) == n4);
  assert(guest_ws.player2Count == 9 &&
         guest_ws.player2Oam[0] == host_ws.player2Oam[0]);

  // Cap rollback: a too-small buffer fails and leaves the encoder mirrors
  // untouched, so a retry still carries the pending CGRAM change.
  host_ws.cgram[200] ^= 0x00ff;
  assert(CoopState_EncodeFrame(&enc, &host_ws, frame, 400) == -1);
  int n5 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n5 == 690 + 6);  // cgram run only; player-2 mirrors already match
  assert(CoopState_DecodeFrame(frame, n5, &guest_ws) == n5);
  assert(guest_ws.cgram[200] == host_ws.cgram[200]);
  assert(guest_ws.player2Count == 9);

  // An HDMA table word change adds one 6-byte run.
  host_ws.hdmaTable[10] ^= 0x00ff;
  int n6 = CoopState_EncodeFrame(&enc, &host_ws, frame, (int)sizeof(frame));
  assert(n6 == 690 + 6);
  assert(CoopState_DecodeFrame(frame, n6, &guest_ws) == n6);
  assert(guest_ws.hdmaTable[10] == host_ws.hdmaTable[10]);
}

// The hash must only depend on the render state, so two peers that applied the
// same pixels hash identically, and any difference shows up.
static void TestHash(void) {
  static CoopWorldState a, b;
  static uint16 va[kCoopState_VramWords], vb[kCoopState_VramWords];
  static uint8 sa[kCoopState_SramBytes], sb[kCoopState_SramBytes];

  memset(&a, 0, sizeof(a));
  memset(va, 0, sizeof(va));
  memset(sa, 0, sizeof(sa));
  a.screenEnabled[0] = 0x11;
  a.cgram[3] = 0x7fff;
  a.hdmaTable[9] = 0x1234;
  a.oam[5] = 0xbeef;
  va[100] = 0x55aa;
  sa[70] = 0x99;
  b = a;
  memcpy(vb, va, sizeof(va));
  memcpy(sb, sa, sizeof(sa));

  uint32 h = CoopState_Hash(&a, va, sa);
  assert(h == CoopState_Hash(&b, vb, sb));

  b.cgram[3] ^= 1;
  assert(CoopState_Hash(&b, vb, sb) != h);
  b = a;
  b.oam[5] ^= 1;
  assert(CoopState_Hash(&b, vb, sb) != h);
  b = a;
  b.hdmaTable[9] ^= 1;
  assert(CoopState_Hash(&b, vb, sb) != h);
  b = a;
  b.extraLeftCur ^= 1;
  assert(CoopState_Hash(&b, vb, sb) != h);
  b = a;
  vb[100] ^= 1;
  assert(CoopState_Hash(&b, vb, sb) != h);
  memcpy(vb, va, sizeof(va));
  sb[70] ^= 1;
  assert(CoopState_Hash(&b, vb, sb) != h);
}

// Budgeted diffs must respect the byte budget and still converge.
static void TestBudgetedDiffs(void) {
  static uint8 out[8192];
  static uint16 dst[kCoopState_VramWords];
  static uint8 dst_sram[kCoopState_SramBytes];

  // Alternating words: worst case for run splitting.
  for (int i = 0; i < kCoopState_VramWords; i++)
    cur_vram[i] = (i & 1) ? (uint16)(0x1000 + i) : 0;
  memset(mirror_vram, 0, sizeof(mirror_vram));
  memset(dst, 0, sizeof(dst));
  int frames = 0, total = 0;
  while (memcmp(mirror_vram, cur_vram, sizeof(mirror_vram)) != 0) {
    int n = CoopState_DiffVramBudget(cur_vram, mirror_vram, out, 100);
    assert(n >= 2 && n <= 100);
    assert(CoopState_ApplyVram(dst, out, n) == n);
    total += n;
    assert(++frames < 2000);
  }
  assert(memcmp(dst, cur_vram, sizeof(dst)) == 0);
  assert(CoopState_DiffVramBudget(cur_vram, mirror_vram, out, 100) == 2);
  assert(total > 100);

  for (int i = 0; i < kCoopState_SramBytes; i++)
    cur_sram[i] = (i & 1) ? (uint8)(0x11 + i) : 0;
  memset(mirror_sram, 0, sizeof(mirror_sram));
  memset(dst_sram, 0, sizeof(dst_sram));
  frames = 0;
  while (memcmp(mirror_sram, cur_sram, sizeof(mirror_sram)) != 0) {
    int n = CoopState_DiffSramBudget(cur_sram, mirror_sram, out, 40);
    assert(n >= 2 && n <= 40);
    assert(CoopState_ApplySram(dst_sram, out, n) == n);
    assert(++frames < 1000);
  }
  assert(memcmp(dst_sram, cur_sram, sizeof(dst_sram)) == 0);
  assert(CoopState_DiffSramBudget(cur_sram, mirror_sram, out, 40) == 2);
}

static CoopStateStream stream;
static CoopWorldState send_ws, recv_ws;
static uint16 host_vram[kCoopState_VramWords], guest_vram[kCoopState_VramWords];
static uint8 host_sram[kCoopState_SramBytes], guest_sram[kCoopState_SramBytes];
static uint8 payload[kCoopState_MaxPayload];

// SyncHost -> steady frame is one packet; changes drain over several frames;
// a resync rebuilds everything from zero.
static void TestStream(void) {
  memset(&stream, 0, sizeof(stream));
  memset(&send_ws, 0, sizeof(send_ws));
  memset(&recv_ws, 0, sizeof(recv_ws));
  for (int i = 0; i < kCoopState_VramWords; i++) {
    host_vram[i] = (uint16)Rnd();
    guest_vram[i] = host_vram[i];
  }
  for (int i = 0; i < kCoopState_SramBytes; i++) {
    host_sram[i] = (uint8)Rnd();
    guest_sram[i] = host_sram[i];
  }
  send_ws.screenEnabled[0] = 0x17;
  send_ws.brightness = 15;
  send_ws.cgram[5] = 0x7fff;
  send_ws.hdmaTable[3] = 0x0200;
  send_ws.oam[1] = 0x1234;
  recv_ws = send_ws;

  CoopStateStream_SyncHost(&stream, &send_ws, host_vram, host_sram);

  send_ws.tick = 1;
  int n = CoopStateStream_Build(&stream, &send_ws, host_vram, host_sram,
                                payload, (int)sizeof(payload));
  CoopStateFrame f;
  assert(CoopState_ParseHeader(payload, n, &f));
  assert(f.seq == 1 && f.state_len == 690 && f.vram_len == 2 && f.sram_len == 2);
  assert(n == kCoopState_PayloadHeader + f.state_len + f.vram_len + f.sram_len);
  assert(n < 1024);  // steady state fits one packet
  bool matched = false;
  assert(CoopStateStream_Apply(payload, n, &f, &recv_ws, guest_vram, guest_sram,
                               &matched) == n);
  assert(matched && f.flags == 0);

  // Scatter changes across VRAM/SRAM/CGRAM/HDMA; draining converges.
  for (int k = 0; k < 40; k++)
    host_vram[Rnd() % kCoopState_VramWords] ^= (uint16)(Rnd() | 1);
  for (int k = 0; k < 6; k++)
    host_sram[(Rnd() % kCoopState_SramBytes) & ~31u] ^= 0x5a;
  send_ws.cgram[9] ^= 0x0101;
  send_ws.hdmaTable[4] ^= 0x0040;
  int frames = 0;
  do {
    n = CoopStateStream_Build(&stream, &send_ws, host_vram, host_sram,
                              payload, (int)sizeof(payload));
    assert(CoopState_ParseHeader(payload, n, &f));
    matched = false;
    assert(CoopStateStream_Apply(payload, n, &f, &recv_ws, guest_vram, guest_sram,
                                 &matched) == n);
    assert(++frames < 200);
  } while (!matched);
  assert(memcmp(guest_vram, host_vram, sizeof(guest_vram)) == 0);
  assert(memcmp(guest_sram, host_sram, sizeof(guest_sram)) == 0);

  // A large change is budgeted over several frames instead of one burst.
  for (int i = 0; i < kCoopState_VramWords; i++)
    host_vram[i] ^= (uint16)(i * 7 + 1);
  frames = 0;
  do {
    n = CoopStateStream_Build(&stream, &send_ws, host_vram, host_sram,
                              payload, (int)sizeof(payload));
    assert(CoopState_ParseHeader(payload, n, &f));
    matched = false;
    assert(CoopStateStream_Apply(payload, n, &f, &recv_ws, guest_vram, guest_sram,
                                 &matched) == n);
    assert(++frames < 400);
  } while (!matched);
  assert(frames > 1);
  assert(memcmp(guest_vram, host_vram, sizeof(guest_vram)) == 0);

  // Guest lost the stream: ResetHost makes the next frame a resync and the
  // guest rebuilds from zero until the hash matches again.
  for (int i = 0; i < kCoopState_VramWords; i++)
    host_vram[i] = (uint16)Rnd();
  CoopStateStream_ResetHost(&stream);
  send_ws.screenEnabled[0] = 0x01;
  frames = 0;
  do {
    n = CoopStateStream_Build(&stream, &send_ws, host_vram, host_sram,
                              payload, (int)sizeof(payload));
    assert(CoopState_ParseHeader(payload, n, &f));
    assert(f.flags == (frames == 0 ? kCoopStateFlag_Resync : 0));
    if (f.flags & kCoopStateFlag_Resync) {
      memset(&recv_ws, 0, sizeof(recv_ws));
      memset(guest_vram, 0, sizeof(guest_vram));
      memset(guest_sram, 0, sizeof(guest_sram));
    }
    matched = false;
    assert(CoopStateStream_Apply(payload, n, &f, &recv_ws, guest_vram, guest_sram,
                                 &matched) == n);
    assert(++frames < 200);
  } while (!matched);
  assert(memcmp(guest_vram, host_vram, sizeof(guest_vram)) == 0);
  assert(recv_ws.screenEnabled[0] == 0x01);
}

int main(void) {
  TestVramRoundTrip();
  TestVramRollbackOnCap();
  TestVramMalformed();
  TestSramRoundTrip();
  TestSramRollbackOnCap();
  TestCaptureApplyRoundTrip();
  TestFrameCodec();
  TestHash();
  TestBudgetedDiffs();
  TestStream();
  printf("ok\n");
  return 0;
}

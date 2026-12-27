// Round-trip checks for the thin-guest position packet (COOP_HOST_AUTHORITY.md).
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "src/coop_state.h"

static CoopPos a, b;
static uint8 buf[kCoop_MaxPayload];

static void FillLinkPose(CoopLinkPose *p, uint8 count, uint8 seed) {
  p->count = count;
  p->world_x = 0x345 + seed;
  p->world_y = 0x987 - seed;
  p->action = seed + 1;
  for (int i = 0; i < kCoop_MaxLinkSprites; i++) {
    p->x[i] = (uint8)(0x40 + seed + i);
    p->y[i] = (uint8)(0x80 - seed + i);
    p->chr[i] = (uint8)(i * 2 + seed);
    p->attr[i] = (uint8)((i + seed) & 3);
    p->ext[i] = (uint8)((i + seed) & 3);
  }
  p->graphics_index = (uint16)(0x1200 + seed);
  p->var1 = (uint16)(0x100 + seed);
  p->var2 = (uint16)(0x240 + seed);
  p->var3 = seed;
  p->var4 = (uint8)(seed + 1);
  p->var5 = (uint8)(0x8b + seed);
  p->pushed_blocks_index = seed;
  p->var6 = (uint16)(0x11 + seed);
  p->var7 = (uint16)(0x22 + seed);
  p->travel_bird = (uint16)(0x33 + seed);
}

int main(void) {
  memset(&a, 0, sizeof(a));
  a.seq = 12345;
  a.available_items = 0x00000006;
  a.dungeon_rooms = 0x0001ffff;
  a.guest_slots[0] = 2;
  a.loadout_ack = 17;
  a.guest_hud_addr = 0x6040;
  a.guest_item_tiles[2] = 0x28aa;
  a.menu_flags = 7;
  a.palace = 2;
  a.floor = -1;
  a.module = 7;
  a.submodule = 2;
  a.room = 260;
  a.tm = 0x16;
  a.ts = 1;
  a.bgmode = 9;
  a.mosaic = 7;
  a.inidisp = 15;
  a.cgwsel = 2;
  a.cgadsub = 0xb3;
  a.coldata[0] = 32;
  a.coldata[1] = 64;
  a.coldata[2] = 128;
  for (int i = 0; i < 4; i++)
    a.sc[i] = (uint8)(0x13 + i);
  a.anim_pack = 0x5a;
  a.anim_phase = 2;
  a.windows[3] = 42;
  a.tmw = 17;
  a.bg1h = -77;
  a.bg1v = 272;
  a.bg2h = 256;
  a.bg2v = 1000;
  a.extra_left = 5;
  a.extra_right = 6;
  a.extra_bottom = 7;
  FillLinkPose(&a.host, kCoop_MaxLinkSprites, 0);
  FillLinkPose(&a.guest, 4, 5);
  a.audio = (CoopAudioState){
    .bank_revision = 762, .music_revision = 513, .ambient_revision = 2049,
    .bank = kCoopAudioBank_Dungeon, .track = 0x1a, .music_mode = 0xf2,
    .ambient = 1, .area = 2, .entrance = 3, .sfx1 = 4, .sfx2 = 5,
  };
  a.tile_patch_count = 0;

  // Without a room context or patches: the per-frame packet must stay small.
  a.has_room_ctx = 0;
  int n = CoopPos_Encode(&a, buf, (int)sizeof(buf));
  assert(n > 0 && n < 272);
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, n, &b) == n);
  assert(memcmp(&a, &b, sizeof(a)) == 0);

  // With the room context (sent only on room change).
  a.has_room_ctx = 1;
  a.room_ctx.room = 260;
  a.room_ctx.module = 7;
  a.room_ctx.submodule = 0;
  a.room_ctx.floor = 3;
  a.room_ctx.palace = 0xff;
  a.room_ctx.main_theme = 3;
  a.room_ctx.quadrant_size = 0x12;
  a.room_ctx.doorway = 2;
  a.room_ctx.flags = 3;
  a.room_ctx.palette_swap = 1;
  a.room_ctx.hud_pal = 4;
  a.room_ctx.entrance = 0x2b;
  a.room_ctx.entrance_pos = 0x816;
  a.room_ctx.patch_count = 2;
  a.room_ctx.patch_addr[0] = 0x816;
  a.room_ctx.patch_value[0] = 0xda4;
  a.room_ctx.patch_addr[1] = 0x818;
  a.room_ctx.patch_value[1] = 0xda6;
  int n2 = CoopPos_Encode(&a, buf, (int)sizeof(buf));
  assert(n2 == n + 13 + 3 + 8);  // + entrance_pos, patch_count, 2 patches
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, n2, &b) == n2);
  assert(memcmp(&a, &b, sizeof(a)) == 0);

  // Dynamic background patches (doors/torches/water/blocks).
  a.has_room_ctx = 0;
  memset(&a.room_ctx, 0, sizeof(a.room_ctx));
  a.tile_patch_count = 2;
  a.tile_patch_addr[0] = 0x123;
  a.tile_patch_value[0] = 0xda4;
  a.tile_patch_addr[1] = 0x124;
  a.tile_patch_value[1] = 0xda6;
  int n3 = CoopPos_Encode(&a, buf, (int)sizeof(buf));
  assert(n3 == n + 8);  // 2 patches (patch_count is part of the base)
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, n3, &b) == n3);
  assert(memcmp(&a, &b, sizeof(a)) == 0);

  // Truncated streams and too-small buffers are rejected.
  assert(CoopPos_Decode(buf, n3 - 1, &b) == -1);
  assert(CoopPos_Decode(buf, 3, &b) == -1);
  assert(CoopPos_Encode(&a, buf, 16) == -1);

  // A busy screen and a room context must fit the reassembly buffer.
  a.world_map_zoom = 2;
  a.world_map_x = 256;
  a.world_map_y = 456;
  a.has_palette = 1;
  a.palette[255] = 0x7fff;
  a.oam_count = kCoop_MaxOamSprites;
  a.tile_patch_count = kCoop_MaxTilePatches;
  a.has_room_ctx = 1;
  a.room_ctx.patch_count = kCoop_MaxRoomPatches;
  int busy = CoopPos_Encode(&a, buf, sizeof(buf));
  assert(busy > 1024);
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, busy, &b) == busy);
  assert(memcmp(&a, &b, sizeof(a)) == 0);

  a.audio.bank = kCoopAudioBank_Count;
  busy = CoopPos_Encode(&a, buf, sizeof(buf));
  assert(busy > 0 && CoopPos_Decode(buf, busy, &b) == -1);

  a.audio.bank = kCoopAudioBank_Dungeon;
  a.bg3h = -3;
  a.bg3v = 17;
  a.dialogue_update = kCoopDialogue_Show;
  // A busy scene and incompressible dialogue fit in the reassembly buffer.
  for (int i = 0; i < kCoop_DialogueMapWords; i++)
    a.dialogue_map[i] = i;
  for (int i = 0; i < kCoop_DialogueGlyphWords; i++)
    a.dialogue_glyphs[i] = i * 13;
  int full = CoopPos_Encode(&a, buf, sizeof(buf));
  assert(full > busy);
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, full, &b) == full);
  assert(memcmp(&a, &b, sizeof(a)) == 0);
  assert(CoopPos_Decode(buf, full - 1, &b) == -1);

  // Blank areas and repeated border tiles should compress.
  memset(a.dialogue_map, 0, sizeof(a.dialogue_map));
  memset(a.dialogue_glyphs, 0, sizeof(a.dialogue_glyphs));
  a.dialogue_map[0] = 7;
  a.dialogue_glyphs[42] = 1;
  int compact = CoopPos_Encode(&a, buf, sizeof(buf));
  assert(compact > busy && compact < busy + 100);
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, compact, &b) == compact);
  assert(memcmp(&a, &b, sizeof(a)) == 0);

  a.dialogue_update = kCoopDialogue_Clear;
  int clear = CoopPos_Encode(&a, buf, sizeof(buf));
  assert(clear > busy && clear < compact);
  memset(&b, 0, sizeof(b));
  assert(CoopPos_Decode(buf, clear, &b) == clear);
  assert(b.dialogue_update == kCoopDialogue_Clear);
  assert(memcmp(a.dialogue_map, b.dialogue_map, sizeof(a.dialogue_map)) == 0);
  assert(b.dialogue_glyphs[42] == 0);

  a.room = a.room_ctx.room = 0x80;
  a.module = a.room_ctx.module = 11;
  a.room_ctx.special_exit = 0;
  a.room_ctx.sprite_packs[0] = 70;
  a.room_ctx.sprite_packs[1] = 73;
  a.room_ctx.sprite_packs[2] = 55;
  a.room_ctx.sprite_packs[3] = 54;
  memset(a.dialogue_glyphs, 0, sizeof(a.dialogue_glyphs));
  int special = CoopPos_Encode(&a, buf, sizeof(buf));
  memset(&b, 0, sizeof(b));
  assert(special == clear + 5);
  assert(CoopPos_Decode(buf, special, &b) == special);
  assert(memcmp(&a, &b, sizeof(a)) == 0);
  a.room_ctx.special_exit = 16;
  assert(CoopPos_Encode(&a, buf, sizeof(buf)) == special);
  assert(CoopPos_Decode(buf, special, &b) == -1);

  a.room_ctx.special_exit = 0;
  a.module = 18;
  a.dialogue_update = kCoopDialogue_GameOver;
  a.has_game_over_obj = a.has_iris = 1;
  for (int i = 0; i < kCoop_DialogueMapWords; i++)
    a.dialogue_map[i] = i;
  for (int i = 0; i < kCoop_DialogueGlyphWords; i++)
    a.dialogue_glyphs[i] = i * 13;
  for (int i = 0; i < kCoop_GameOverFontWords; i++)
    a.game_over_font[i] = i * 7;
  for (int i = 0; i < kCoop_GameOverObjWords; i++)
    a.game_over_obj[i] = i * 3;
  for (int i = 0; i < kCoop_IrisLines; i++)
    a.iris[i] = (255 - i) << 8 | i;
  int death = CoopPos_Encode(&a, buf, sizeof(buf));
  memset(&b, 0, sizeof(b));
  assert(death > full);
  assert(CoopPos_Decode(buf, death, &b) == death);
  assert(memcmp(&a, &b, sizeof(a)) == 0);
  assert(CoopPos_Decode(buf, death - 1, &b) == -1);

  printf("ok\n");
  return 0;
}

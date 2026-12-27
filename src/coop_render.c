#include "coop_render.h"
#include "coop.h"
#include "zelda_rtl.h"
#include "variables.h"
#include "dungeon.h"
#include "overworld.h"
#include "load_gfx.h"
#include "misc.h"
#include "nmi.h"
#include "messaging.h"
#include "assets.h"
#include "snes/ppu.h"
#include "snes/snes_regs.h"

// The guest builds the background from its own game data, applies streamed
// tile patches, and renders sprites at the positions supplied by the host.

static int s_loaded_room = -1;
static uint8 s_loaded_module;
static uint8 s_loaded_overlay;
static uint8 s_loaded_anim_pack;
static bool s_world_map_loaded;
static bool s_game_over_active;
static uint16 s_pre_death_obj[kCoop_GameOverObjWords];
static uint16 s_pre_death_font[kCoop_GameOverFontWords];
static uint16 s_pre_death_map[kCoop_DialogueMapWords];
static uint16 s_playfield_vram[0x4000];
static uint16 s_playfield_marker_tiles[0x200];

// Rebuild an overworld ambient overlay (rain 0x9f, forest, mist, ...) into the
// BG1 tilemap locally. The host blends it over BG2 with CGADSUB/TS and scrolls
// BG1, all of which is streamed.
static void LoadOverworldOverlayLocal(const CoopPos *p) {
  uint8 ov = p->overlay_id;
  uint16 area = overworld_screen_index;
  map16_load_src_off = 0x390;
  map16_load_var2 = (0x390 - 0x400 & 0xf80) >> 7;
  map16_load_dst_off = (0x390 - 0x10 & 0x3e) >> 1;
  overlay_index = ov;
  overworld_screen_index = ov;
  OverworldLoad_LoadSubOverlayMap32();
  Map16ToMap8(&g_ram[0x4000], 0x1000);
  NMI_UpdateSubscreenOverlay();
  overworld_screen_index = area;
  s_loaded_overlay = ov;
}

void CoopRender_ResetRoom(void) {
  s_loaded_room = -1;
  s_loaded_module = 0;
  s_loaded_overlay = 0xff;
  s_loaded_anim_pack = 0;
  s_world_map_loaded = false;
  s_game_over_active = false;
}

bool CoopRender_RoomLoaded(void) {
  return s_loaded_room >= 0;
}

// Rebuild a dungeon room's background locally: tilemaps, CHR and palette all
// come from the room's own data, seeded by the small room context packet.
static void LoadDungeonRoom(const CoopRoomCtx *ctx) {
  Ppu *ppu = g_zenv.ppu;
  player_is_indoors = 1;
  main_module_index = 7;
  submodule_index = 0;
  dungeon_room_index = ctx->room;
  dung_cur_floor = ctx->floor;
  cur_palace_index_x2 = ctx->palace;
  main_tile_theme_index = ctx->main_theme;
  quadrant_fullsize_x = ctx->quadrant_size >> 4;
  quadrant_fullsize_y = ctx->quadrant_size & 0xf;
  is_standing_in_doorway = ctx->doorway;
  palette_swap_flag = ctx->palette_swap;
  hud_palette = ctx->hud_pal;
  which_entrance = ctx->entrance;
  hdr_dungeon_dark_with_lantern = (ctx->flags >> 1) & 1;
  dung_want_lights_out = ctx->flags & 1;

  // Same room-entry data the host sets when entering a dungeon.
  memcpy(movable_block_datas, kMovableBlockDataInit, kMovableBlockDataInit_SIZE);
  memcpy(dung_torch_data, kTorchDataInit, kTorchDataInit_SIZE);
  memset(memorized_tile_addr, 0, 0x100);
  memset(pots_revealed_in_room, 0, 0x280);

  // Room tilemap + torches/doors: fills the room buffers and uploads the four
  // BG1/BG2 quadrants straight into our own VRAM.
  Dungeon_LoadAndDrawRoom();
  DecompressAnimatedDungeonTiles(kDungAnimatedTiles[main_tile_theme_index]);
  misc_sprites_graphics_index = 10;
  InitializeTilesets();
  palette_sp6r_indoors = 10;
  Dungeon_LoadPalettes();
  memcpy(ppu->cgram, main_palette_buffer, sizeof(ppu->cgram));
  ppu->paletteVersion++;
  zelda_ppu_write(BG12NBA, 0x22);
  zelda_ppu_write(BG34NBA, 7);
  s_loaded_room = ctx->room;
  s_loaded_module = 7;
}

// Rebuild an overworld screen's background locally: the screen's map16
// quadrants, CHR and palette come from the screen id. The BG2 ring itself is
// rebuilt each frame from the map16 data for the streamed camera
// (BuildOverworldRing).
static void LoadOverworldRoom(const CoopRoomCtx *ctx) {
  Ppu *ppu = g_zenv.ppu;
  uint8 sc = (uint8)ctx->room;   // overworld_screen_index (bit 6 = dark world)
  player_is_indoors = 0;
  main_module_index = 9;
  submodule_index = 0;
  overworld_screen_index = sc;
  overworld_area_index = sc;
  Overworld_LoadGFXAndScreenSize();
  bool special = sc >= 0x80;
  if (special) {
    dungeon_room_index = 0x180 + ctx->special_exit;
    sprite_gfx_subset_0 = ctx->sprite_packs[0];
    sprite_gfx_subset_1 = ctx->sprite_packs[1];
    sprite_gfx_subset_2 = ctx->sprite_packs[2];
    sprite_gfx_subset_3 = ctx->sprite_packs[3];
  }
  OverworldLoadScreensPaletteSet();
  if (special) {
    Overworld_LoadSpecialAreaGraphics(ctx->special_exit);
    Palette_SpecialOw();
  } else {
    Overworld_LoadPalettes(kOverworldBgPalettes[sc], overworld_sprite_palettes[sc]);
    Palette_SetOwBgColor();
    Overworld_LoadPalettesInner();
  }
  InitializeTilesets();
  ow_entrance_value = ctx->entrance_pos;
  Overworld_DrawQuadrantsAndOverlays();
  // Runtime map16 changes the host memorized for this screen (opened doors,
  // destroyed rocks, event overlays).
  {
    int n = ctx->patch_count > kCoop_MaxRoomPatches ? kCoop_MaxRoomPatches : ctx->patch_count;
    for (int i = 0; i < n; i++) {
      memorized_tile_addr[i] = ctx->patch_addr[i];
      memorized_tile_value[i] = ctx->patch_value[i];
      if ((ctx->patch_addr[i] >> 1) < 0x1000)
        dung_bg2[ctx->patch_addr[i] >> 1] = ctx->patch_value[i];
    }
    num_memorized_tiles = (uint16)n * 2;
  }
  memcpy(ppu->cgram, main_palette_buffer, sizeof(ppu->cgram));
  ppu->paletteVersion++;
  zelda_ppu_write(BG12NBA, 0x22);
  zelda_ppu_write(BG34NBA, 7);
  s_loaded_room = ctx->room;
  s_loaded_module = 9;
  s_loaded_overlay = 0xff;  // force the overlay to be rebuilt
}

// Fill the visible part of the overworld BG2 ring (64x64 tiles) from the
// screen's map16 data for the current camera.
static void BuildOverworldRing(const CoopPos *p) {
  Ppu *ppu = g_zenv.ppu;
  const BgLayer *bg = &ppu->bgLayer[1];
  if (!bg->tilemapWider || !bg->tilemapHigher || bg->tilemapAdr > 0x7000)
    return;
  uint16 *ring = ppu->vram + bg->tilemapAdr;
  const uint16 *map8 = GetMap16toMap8Table();
  int side = ppu->extraLeftRight;
  int height = (ppu->renderFlags & kPpuRenderFlags_Height240) ? 240 : 224;
  int left = (p->bg2h - side) & ~7;
  int top = p->bg2v & ~7;
  for (int y = top; y < p->bg2v + height + 1; y += 8) {
    int map_y = y - overworld_offset_base_y;
    int row = (map_y & overworld_offset_mask_y) * 4;
    int dst_y = ((y & 0x100) ? 0x800 : 0) + ((y & 0xf8) << 2);
    for (int x = left; x < p->bg2h + 256 + side; x += 8) {
      int map_x = (x >> 3) - overworld_offset_base_x;
      int dst_x = ((x & 0x100) ? 0x400 : 0) + ((x & 0xf8) >> 3);
      if ((unsigned)map_y >= overworld_offset_mask_y + 16u ||
          (unsigned)map_x >= overworld_offset_mask_x + 2u) {
        ring[dst_y + dst_x] = 0;
        continue;
      }
      int tile = dung_bg2[row + ((map_x & overworld_offset_mask_x) >> 1)];
      ring[dst_y + dst_x] = tile < 0xea8
          ? map8[tile * 4 + ((map_y & 8) >> 2) + (map_x & 1)] : 0;
    }
  }
}

// Link's tile upload (the guest has no NMI uploads of its own): same copies
// NMI_DoUpdates performs for the player sprites.
static void UploadLinkTiles(void) {
  memcpy(&g_zenv.vram[0x4100], &kLinkGraphics[dma_source_addr_0 - 0x8000], 0x40);
  memcpy(&g_zenv.vram[0x4120], &kLinkGraphics[dma_source_addr_1 - 0x8000], 0x40);
  memcpy(&g_zenv.vram[0x4140], &kLinkGraphics[dma_source_addr_2 - 0x8000], 0x20);
  memcpy(&g_zenv.vram[0x4000], &kLinkGraphics[dma_source_addr_3 - 0x8000], 0x40);
  memcpy(&g_zenv.vram[0x4020], &kLinkGraphics[dma_source_addr_4 - 0x8000], 0x40);
  memcpy(&g_zenv.vram[0x4040], &kLinkGraphics[dma_source_addr_5 - 0x8000], 0x20);
  memcpy(&g_zenv.vram[0x4050], &g_ram[dma_source_addr_6], 0x40);
  memcpy(&g_zenv.vram[0x4070], &g_ram[dma_source_addr_7], 0x40);
  memcpy(&g_zenv.vram[0x4090], &g_ram[dma_source_addr_8], 0x40);
  memcpy(&g_zenv.vram[0x40b0], &g_ram[dma_source_addr_9], 0x20);
  memcpy(&g_zenv.vram[0x40c0], &g_ram[dma_source_addr_10], 0x40);
  memcpy(&g_zenv.vram[0x4150], &g_ram[dma_source_addr_11], 0x40);
  memcpy(&g_zenv.vram[0x4170], &g_ram[dma_source_addr_12], 0x40);
  memcpy(&g_zenv.vram[0x4190], &g_ram[dma_source_addr_13], 0x40);
  memcpy(&g_zenv.vram[0x41b0], &g_ram[dma_source_addr_14], 0x20);
  memcpy(&g_zenv.vram[0x41c0], &g_ram[dma_source_addr_15], 0x40);
  memcpy(&g_zenv.vram[0x4200], &g_ram[dma_source_addr_16], 0x40);
  memcpy(&g_zenv.vram[0x4220], &g_ram[dma_source_addr_17], 0x40);
  memcpy(&g_zenv.vram[0x4240], &g_ram[0xbd40], 0x40);
  memcpy(&g_zenv.vram[0x4300], &g_ram[dma_source_addr_18], 0x40);
  memcpy(&g_zenv.vram[0x4320], &g_ram[dma_source_addr_19], 0x40);
  memcpy(&g_zenv.vram[0x4340], &g_ram[0xbd80], 0x40);
}

// Select the Link graphics set from the streamed dma inputs.
static void SelectLinkGraphics(const CoopLinkPose *lp) {
  link_dma_graphics_index = lp->graphics_index;
  link_dma_var1 = lp->var1;
  link_dma_var2 = lp->var2;
  link_dma_var3 = lp->var3;
  link_dma_var4 = lp->var4;
  link_dma_var5 = lp->var5;
  pushedblocks_some_index = lp->pushed_blocks_index;
  dma_var6 = lp->var6;
  dma_var7 = lp->var7;
  flag_travel_bird = lp->travel_bird;
  NMI_PreparePlayerGraphics();
}

// Other visible sprites (enemies, ancilla, effects) at the host's OAM slots,
// so the guest's OAM is an exact copy of the host's (same priority order).
static void ApplyOtherSprites(Ppu *ppu, const CoopPos *p) {
  int n = p->oam_count > kCoop_MaxOamSprites ? kCoop_MaxOamSprites : p->oam_count;
  for (int i = 0; i < n; i++) {
    int s = p->oam_slot[i];
    if (s >= 128)
      continue;
    ppu->oam[s * 2] = p->oam_x[i] | (p->oam_y[i] << 8);
    ppu->oam[s * 2 + 1] = p->oam_chr[i] | (p->oam_attr[i] << 8);
    ppu->oam[0x100 + (s >> 3)] |= (p->oam_ext[i] & 3) << (2 * (s & 7));
  }
}

// Host player: sprites live in the main OAM (at the host's slots) and their
// tiles in VRAM.
static void ApplyHostPlayer(Ppu *ppu, const CoopLinkPose *lp, int base, bool upload_tiles) {
  for (int i = 0; i < 128; i++) {
    ppu->oam[i * 2] = 0xf000;  // y = 0xf0 hides the sprite
    ppu->oam[i * 2 + 1] = 0;
  }
  memset(&ppu->oam[0x100], 0, 16 * sizeof(uint16));
  int n = lp->count > kCoop_MaxLinkSprites ? kCoop_MaxLinkSprites : lp->count;
  for (int i = 0; i < n; i++) {
    int s = base + i;
    if (s >= 128)
      break;
    ppu->oam[s * 2] = lp->x[i] | (lp->y[i] << 8);
    ppu->oam[s * 2 + 1] = lp->chr[i] | (lp->attr[i] << 8);
    int hi = (lp->ext[i] & 1) | ((lp->ext[i] >> 1) & 1) << 1;
    ppu->oam[0x100 + (s >> 3)] |= hi << (2 * (s & 7));
  }
  if (n && upload_tiles) {
    SelectLinkGraphics(lp);
    UploadLinkTiles();
  }
}


// Guest player: the host-computed pose, with its own tiles in the private
// player-2 buffers (both Links share the same OAM charnums).
static void ApplyGuestPlayer(Ppu *ppu, const CoopLinkPose *lp) {
  int n = lp->count > kCoop_MaxLinkSprites ? kCoop_MaxLinkSprites : lp->count;
  ppu->player2Count = n;
  for (int i = 0; i < n; i++) {
    ppu->player2Oam[i * 2] = lp->x[i] | (lp->y[i] << 8);
    ppu->player2Oam[i * 2 + 1] = lp->chr[i] | (lp->attr[i] << 8);
    ppu->player2Sizes[i] = lp->ext[i];
  }
  if (!n)
    return;
  SelectLinkGraphics(lp);
  uint16 *tiles = ppu->player2Tiles;
  memset(tiles, 0, 0x1b0 * sizeof(uint16));
  memcpy(tiles, kLinkGraphics + (dma_source_addr_3 - 0x8000), 64);
  memcpy(tiles + 0x20, kLinkGraphics + (dma_source_addr_4 - 0x8000), 64);
  memcpy(tiles + 0x40, kLinkGraphics + (dma_source_addr_5 - 0x8000), 32);
  memcpy(tiles + 0x100, kLinkGraphics + (dma_source_addr_0 - 0x8000), 64);
  memcpy(tiles + 0x120, kLinkGraphics + (dma_source_addr_1 - 0x8000), 64);
  memcpy(tiles + 0x140, kLinkGraphics + (dma_source_addr_2 - 0x8000), 32);
  memcpy(tiles + 0x50, g_ram + dma_source_addr_6, 64);
  memcpy(tiles + 0x70, g_ram + dma_source_addr_7, 64);
  memcpy(tiles + 0x90, g_ram + dma_source_addr_8, 64);
  memcpy(tiles + 0x150, g_ram + dma_source_addr_11, 64);
  memcpy(tiles + 0x170, g_ram + dma_source_addr_12, 64);
  memcpy(tiles + 0x190, g_ram + dma_source_addr_13, 64);
}

static void LoadWorldMap(uint16 room) {
  uint16 *vram = g_zenv.vram;
  memcpy(s_playfield_vram, vram, sizeof(s_playfield_vram));
  memcpy(s_playfield_marker_tiles, vram + 0x4600, sizeof(s_playfield_marker_tiles));
  WorldMap_FillTilemapWithEF();
  TransferMode7Characters();
  NMI_UpdateLoadLightWorldMap();
  if (room & 0x40) {
    memcpy(g_ram + 0x1000, kDarkOverworldTilemap, 1024);
    NMI_UploadDarkWorldMap();
  }
  WorldMap_LoadSpriteGFX();
  NMI_UpdateBGCharHalf();
  s_world_map_loaded = true;
}

static void ApplyDialogue(const CoopPos *p) {
  if (p->dialogue_update != kCoopDialogue_None)
    memcpy(g_zenv.vram + kCoop_DialogueMapAddr, p->dialogue_map, sizeof(p->dialogue_map));
  if (p->dialogue_update == kCoopDialogue_Show || p->dialogue_update == kCoopDialogue_GameOver)
    memcpy(g_zenv.vram + kCoop_DialogueGlyphAddr, p->dialogue_glyphs, sizeof(p->dialogue_glyphs));
  if (p->dialogue_update == kCoopDialogue_GameOver)
    memcpy(g_zenv.vram + kCoop_GameOverFontAddr, p->game_over_font, sizeof(p->game_over_font));
}

static void ApplyGameOverTiles(const CoopPos *p) {
  bool active = p->module == 18;
  uint16 *obj = g_zenv.vram + kCoop_GameOverObjAddr;
  uint16 *font = g_zenv.vram + kCoop_GameOverFontAddr;
  if (active && !s_game_over_active) {
    memcpy(s_pre_death_obj, obj, sizeof(s_pre_death_obj));
    memcpy(s_pre_death_font, font, sizeof(s_pre_death_font));
    memcpy(s_pre_death_map, g_zenv.vram + kCoop_DialogueMapAddr, sizeof(s_pre_death_map));
  } else if (!active && s_game_over_active) {
    memcpy(obj, s_pre_death_obj, sizeof(s_pre_death_obj));
    memcpy(font, s_pre_death_font, sizeof(s_pre_death_font));
    memcpy(g_zenv.vram + kCoop_DialogueMapAddr, s_pre_death_map, sizeof(s_pre_death_map));
  }
  s_game_over_active = active;
  if (p->has_game_over_obj)
    memcpy(obj, p->game_over_obj, sizeof(p->game_over_obj));
}

void CoopRender_ApplyPos(const CoopPos *p) {
  ApplyGameOverTiles(p);
  if (Coop_IsPausedMenu(p->module, p->submodule)) {
    ApplyDialogue(p);
    return;
  }
  Ppu *ppu = g_zenv.ppu;
  bool world_map = p->world_map_zoom != 0;
  if (!world_map && s_world_map_loaded) {
    memcpy(ppu->vram, s_playfield_vram, sizeof(s_playfield_vram));
    memcpy(ppu->vram + 0x4600, s_playfield_marker_tiles, sizeof(s_playfield_marker_tiles));
    s_world_map_loaded = false;
  }
  if (!world_map && p->has_room_ctx) {
    uint8 mod = p->room_ctx.module == 11 ? 9 : p->room_ctx.module;
    if (p->room_ctx.room != s_loaded_room || mod != s_loaded_module) {
      if (mod == 7)
        LoadDungeonRoom(&p->room_ctx);
      else if (mod == 9)
        LoadOverworldRoom(&p->room_ctx);
    }
  }
  // Overworld ambient overlay (rain/forest/mist): rebuilt into the BG1 tilemap
  // when the overlay id changes (and after a room reload).
  if (!world_map && s_loaded_module == 9) {
    if (p->overlay_id == 0)
      s_loaded_overlay = 0;
    else if (p->overlay_id != s_loaded_overlay)
      LoadOverworldOverlayLocal(p);
  }

  if (p->has_palette && memcmp(ppu->cgram, p->palette, sizeof(ppu->cgram))) {
    memcpy(ppu->cgram, p->palette, sizeof(ppu->cgram));
    ppu->paletteVersion++;
  }

  // Background PPU config exactly as the host renders the room.
  zelda_ppu_write(TM, p->tm);
  zelda_ppu_write(TS, p->ts);
  zelda_ppu_write(TMW, p->tmw);
  zelda_ppu_write(TSW, p->tsw);
  for (int i = 0; i < sizeof(p->windows); i++)
    zelda_ppu_write(W12SEL + i, p->windows[i]);
  zelda_ppu_write(BGMODE, p->bgmode);
  zelda_ppu_write(MOSAIC, p->mosaic);
  zelda_ppu_write(INIDISP, p->inidisp);
  zelda_ppu_write(CGWSEL, p->cgwsel);
  zelda_ppu_write(CGADSUB, p->cgadsub);
  zelda_ppu_write(COLDATA, p->coldata[0]);
  zelda_ppu_write(COLDATA, p->coldata[1]);
  zelda_ppu_write(COLDATA, p->coldata[2]);
  for (int i = 0; i < 4; i++)
    zelda_ppu_write(BG1SC + i, p->sc[i]);
  // Animated background tiles: the same frame of the animation as the host
  // (the host uploads them from its NMI).
  if (!world_map && s_loaded_module == 9 && p->room == s_loaded_room &&
      (p->anim_pack == 0x58 || p->anim_pack == 0x5a) &&
      (p->anim_pack != s_loaded_anim_pack || animated_tile_vram_addr != 0x3c00)) {
    DecompressAnimatedOverworldTiles(p->anim_pack);
    s_loaded_anim_pack = p->anim_pack;
  }
  animated_tile_data_src = (uint16)(0xa680 + ((p->anim_phase % 3) << 10));
  if (!world_map && animated_tile_vram_addr)
    memcpy(&g_zenv.vram[animated_tile_vram_addr], &g_ram[animated_tile_data_src], 0x400);
  zelda_ppu_write(BG1HOFS, (uint8)p->bg1h);
  zelda_ppu_write(BG1HOFS, (uint8)(p->bg1h >> 8));
  zelda_ppu_write(BG1VOFS, (uint8)p->bg1v);
  zelda_ppu_write(BG1VOFS, (uint8)(p->bg1v >> 8));
  zelda_ppu_write(BG2HOFS, (uint8)p->bg2h);
  zelda_ppu_write(BG2HOFS, (uint8)(p->bg2h >> 8));
  zelda_ppu_write(BG2VOFS, (uint8)p->bg2v);
  zelda_ppu_write(BG2VOFS, (uint8)(p->bg2v >> 8));
  zelda_ppu_write(BG3HOFS, (uint8)p->bg3h);
  zelda_ppu_write(BG3HOFS, (uint8)(p->bg3h >> 8));
  zelda_ppu_write(BG3VOFS, (uint8)p->bg3v);
  zelda_ppu_write(BG3VOFS, (uint8)(p->bg3v >> 8));
  ppu->extraLeftCur = p->extra_left;
  ppu->extraRightCur = p->extra_right;
  ppu->extraBottomCur = p->extra_bottom;

  HDMAEN_copy = 0;
  if (world_map) {
    if (!s_world_map_loaded)
      LoadWorldMap(p->room);
    zelda_ppu_write(M7B, 0);
    zelda_ppu_write(M7B, 0);
    zelda_ppu_write(M7C, 0);
    zelda_ppu_write(M7C, 0);
    zelda_ppu_write(M7X, (uint8)p->world_map_x);
    zelda_ppu_write(M7X, (uint8)(p->world_map_x >> 8));
    zelda_ppu_write(M7Y, (uint8)p->world_map_y);
    zelda_ppu_write(M7Y, (uint8)(p->world_map_y >> 8));
    overworld_map_flags = p->world_map_zoom - 1;
    OverworldMap_SetupHdma();
    HDMAEN_copy = 0xc0;
  } else if (p->has_iris) {
    memcpy(hdma_table_dynamic, p->iris, sizeof(p->iris));
    HdmaSetup(0, 0xf2fb, 0x41, (uint8)WH0, (uint8)WH0, 0);
    HDMAEN_copy = 0x80;
  }
  irq_flag = 0;

  // Dynamic background patches: words that differ from what we built when the
  // room changed (doors, torches, water, pushed blocks, event overlays).
  int np = p->tile_patch_count > kCoop_MaxTilePatches ? kCoop_MaxTilePatches : p->tile_patch_count;
  for (int i = 0; i < np; i++) {
    uint16 a = p->tile_patch_addr[i];
    if (s_loaded_module == 7 && p->module == 7 && p->room == s_loaded_room && a < 0x2000)
      ppu->vram[a] = p->tile_patch_value[i];
    else if (s_loaded_module == 9 && (p->module == 9 || p->module == 11) &&
             p->room == s_loaded_room && a < 0x1000)
      dung_bg2[a] = p->tile_patch_value[i];
  }

  // The overworld's BG2 ring is rebuilt from the screen's map16 data for the
  // streamed camera (the host streams columns into it as it scrolls).
  if (s_loaded_module == 9 && (p->module == 9 || p->module == 11))
    BuildOverworldRing(p);

  ApplyHostPlayer(ppu, &p->host, p->host_oam_base & 0x7f, !world_map);
  ApplyGuestPlayer(ppu, &p->guest);
  if (!world_map && p->guest_hud_addr >= 0x6000 && p->guest_hud_addr <= 0x6fb9) {
    uint16 *item = ppu->vram + p->guest_hud_addr + 37;
    item[0] = p->guest_item_tiles[0];
    item[1] = p->guest_item_tiles[1];
    item[32] = p->guest_item_tiles[2];
    item[33] = p->guest_item_tiles[3];
  }
  ApplyOtherSprites(ppu, p);
  ApplyDialogue(p);
}



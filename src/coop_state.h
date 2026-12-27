#pragma once
#include "types.h"

// Host-owned scene updates. The guest rebuilds room assets locally and applies
// host camera, tile patches, and sprite poses without running gameplay.

// Encoded streams are byte-packed. Multi-byte fields are written with
// memcpy so an unaligned buffer on PSP can never fault.

enum {
  kCoop_MaxLinkSprites = 12,
  kCoop_MaxRoomPatches = 48,
  kCoop_MaxTilePatches = 24,
  kCoop_MaxOamSprites = 128 - kCoop_MaxLinkSprites,     // non-player sprites per frame
  kCoop_DialogueMapAddr = 0x6120, // BG3 rows below the HUD
  kCoop_DialogueMapWords = 0x6400 - kCoop_DialogueMapAddr,
  kCoop_DialogueGlyphAddr = 0x7c00,
  kCoop_DialogueGlyphWords = 0x3f0,
  kCoop_GameOverObjAddr = 0x4400,
  kCoop_GameOverObjWords = 0x200,
  kCoop_GameOverFontAddr = 0x7800,
  kCoop_GameOverFontWords = kCoop_DialogueGlyphAddr - kCoop_GameOverFontAddr,
  kCoop_IrisLines = 240,
  kCoop_MaxPayload = 9216,     // scene, dialogue, and Game Over graphics can share a frame
};

// The two Link sprites as the host computed them: OAM entries plus the
// inputs that select Link's tile graphics (NMI_PreparePlayerGraphics).
typedef struct CoopLinkPose {
  uint16 world_x, world_y;
  uint8 action;
  uint8 count;
  uint8 x[kCoop_MaxLinkSprites];
  uint8 y[kCoop_MaxLinkSprites];
  uint8 chr[kCoop_MaxLinkSprites];
  uint8 attr[kCoop_MaxLinkSprites];
  uint8 ext[kCoop_MaxLinkSprites];   // bit0 = x high bit, bit1 = size
  uint16 graphics_index;             // link_dma_graphics_index
  uint16 var1, var2;
  uint8 var3, var4, var5;
  uint8 pushed_blocks_index;
  uint16 var6, var7, travel_bird;
} CoopLinkPose;

// What the guest needs to rebuild a room's background locally (sent on room
// change only).
typedef struct CoopRoomCtx {
  uint16 room;
  uint8 module, submodule;
  uint8 floor;          // dung_cur_floor
  uint8 palace;         // cur_palace_index_x2
  uint8 main_theme;     // main_tile_theme_index
  uint8 quadrant_size;  // quadrant_fullsize_x << 4 | quadrant_fullsize_y
  uint8 doorway;        // is_standing_in_doorway
  uint8 flags;          // bit0 want_lights_out, bit1 dark_with_lantern
  uint8 palette_swap;   // palette_swap_flag
  uint8 hud_pal;
  uint8 entrance;
  uint16 entrance_pos;   // ow_entrance_value: the exit/entrance tile position
  uint8 special_exit;    // exit index for special overworld screens
  uint8 sprite_packs[4]; // special exits inherit some packs from the prior area
  // Runtime map16 patches for the screen (memorized_tile_*: opened doors,
  // destroyed rocks, event overlays). A handful of words, sent once per room.
  uint8 patch_count;
  uint16 patch_addr[kCoop_MaxRoomPatches];
  uint16 patch_value[kCoop_MaxRoomPatches];
} CoopRoomCtx;

typedef enum CoopAudioBank {
  kCoopAudioBank_Overworld,
  kCoopAudioBank_Dungeon,
  kCoopAudioBank_Ending,
  kCoopAudioBank_Count,
} CoopAudioBank;

typedef struct CoopAudioState {
  uint16 bank_revision, music_revision, ambient_revision;
  uint8 bank, track, music_mode, ambient;
  uint8 area, entrance;  // local MSU track selection
  uint8 sfx1, sfx2;
} CoopAudioState;

typedef enum CoopDialogueUpdate {
  kCoopDialogue_None,
  kCoopDialogue_Show,
  kCoopDialogue_Clear,
  kCoopDialogue_GameOver,
} CoopDialogueUpdate;

// Per-frame position/config stream (about 200 B).
typedef struct CoopPos {
  uint32 seq;
  uint32 available_items;
  uint32 dungeon_rooms;
  uint8 guest_slots[4], loadout_ack;
  uint16 guest_hud_addr, guest_item_tiles[4];
  uint8 menu_flags, palace;
  int8 floor;
  uint8 module, submodule;
  uint16 room;
  // Ambient overlay id (rain 0x9f, forest 0x9d/0x9e, ...): the guest builds
  // that overlay's BG1 tilemap locally.
  uint8 overlay_id;
  // Background PPU config (the raw values the host renders a dungeon room
  // with). The guest writes them into its own PPU.
  uint8 tm, ts, bgmode, mosaic, inidisp, cgwsel, cgadsub;
  uint8 coldata[3];
  uint8 has_palette;
  uint16 palette[256];
  uint8 windows[7], tmw, tsw;   // W12SEL through WH3, plus screen masks
  uint8 sc[4];                    // BG1SC..BG4SC (tilemap address + size bits)
  uint8 world_map_zoom;           // 0 = gameplay, 1/2 = host Mode 7 zoom table
  uint16 world_map_x, world_map_y; // Mode 7 center
  uint8 anim_pack;                // host-selected overworld graphics pack
  uint8 anim_phase;               // animated background tile phase (0..2)
  int16 bg1h, bg1v, bg2h, bg2v, bg3h, bg3v;
  uint8 extra_left, extra_right, extra_bottom;
  // Entities: the two players, plus every other visible sprite the host draws
  // (enemies, ancilla, effects). They are drawn after the player sprites.
  CoopLinkPose host, guest;
  uint8 host_oam_base;                 // host Link's OAM slot (matches the host)
  uint8 oam_count;
  uint8 oam_slot[kCoop_MaxOamSprites];
  uint8 oam_x[kCoop_MaxOamSprites];
  uint8 oam_y[kCoop_MaxOamSprites];
  uint8 oam_chr[kCoop_MaxOamSprites];
  uint8 oam_attr[kCoop_MaxOamSprites];
  uint8 oam_ext[kCoop_MaxOamSprites];   // bit0 = x high bit, bit1 = size
  CoopAudioState audio;
  // Dynamic background patches: words of the room's loaded background that
  // differ from what the guest built when the room changed (dungeon BG tilemaps
  // / overworld map16: doors, torches, water, blocks, event overlays). Sent
  // while they differ, so a dropped frame is repaired by the next one.
  uint8 tile_patch_count;
  uint16 tile_patch_addr[kCoop_MaxTilePatches];
  uint16 tile_patch_value[kCoop_MaxTilePatches];
  // Set when the room at `room` has not been sent before.
  uint8 has_room_ctx;
  CoopRoomCtx room_ctx;
  uint8 dialogue_update;
  uint16 dialogue_map[kCoop_DialogueMapWords];
  uint16 dialogue_glyphs[kCoop_DialogueGlyphWords];
  uint16 game_over_font[kCoop_GameOverFontWords];
  uint8 has_game_over_obj, has_iris;
  uint16 game_over_obj[kCoop_GameOverObjWords];
  uint16 iris[kCoop_IrisLines];
} CoopPos;

// Wire codec. Returns bytes written/consumed, or -1 if `cap` is too small /
// the stream is malformed.
int CoopPos_Encode(const CoopPos *in, uint8 *out, int cap);
int CoopPos_Decode(const uint8 *in, int len, CoopPos *out);

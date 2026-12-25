#include "coop.h"
#include "zelda_rtl.h"
#include "variables.h"
#include "assets.h"
#include "player.h"
#include "player_oam.h"
#include "nmi.h"
#include "misc.h"
#include "hud.h"
#include "dungeon.h"
#include "overworld.h"
#include "snes/ppu.h"

// Only player-local registers are exchanged. Room state, enemies, health,
// ammunition, acquired upgrades and story flags always belong to one world.
typedef struct PlayerState {
  uint8 motion[0x50], action[15], swim[0x30], dash[12], previous[4];
  uint8 recoil[2], sword_delay, dash_timer, grass, floor, mirror, spin;
} PlayerState;

typedef struct Loadout {
  uint8 y, x, l, r, bottle, current;
} Loadout;

static PlayerState guest, host;
static Loadout guest_items, host_items;
static uint8 host_pad[12], guest_pad[12];
static bool joined, swapped, guest_menu, have_items, moved, active;
static bool arriving;
static uint8 held_host, held_guest;
static uint8 start_module;
static uint16 start_room;
static int guest_x, guest_y;

void Coop_ResetPlayers(void) {
  joined = swapped = guest_menu = have_items = moved = active = arriving = false;
  memset(guest_pad, 0, sizeof(guest_pad));
  coop_guest_input = 0;
  held_host = held_guest = 0;
}

static void PlayerRegisters(PlayerState *p, bool load) {
#define FIELD(field, reg) do { if (load) memcpy(&(reg), &p->field, sizeof(p->field)); \
                              else memcpy(&p->field, &(reg), sizeof(p->field)); } while (0)
  FIELD(motion, g_ram[0x20]);
  FIELD(action, g_ram[0x300]);
  FIELD(swim, g_ram[0x31c]);
  FIELD(dash, g_ram[0x370]);
  FIELD(previous, g_ram[0xfc2]);
  FIELD(recoil, link_recoilmode_timer);
  FIELD(sword_delay, link_sword_delay_timer);
  FIELD(dash_timer, link_dash_ctr);
  FIELD(grass, draw_water_ripples_or_grass);
  FIELD(floor, link_is_on_lower_level);
  FIELD(mirror, link_is_on_lower_level_mirror);
  FIELD(spin, link_spin_attack_step_counter);
#undef FIELD
}

static Loadout Items(void) {
  return (Loadout){hud_cur_item, hud_cur_item_x, hud_cur_item_l, hud_cur_item_r,
                   link_item_bottle_index, current_item_y};
}

static void Equip(Loadout s) {
  hud_cur_item = s.y;
  hud_cur_item_x = s.x;
  hud_cur_item_l = s.l;
  hud_cur_item_r = s.r;
  link_item_bottle_index = s.bottle;
  current_item_y = s.current;
}

static bool Playing(void) {
  return (main_module_index == 7 || main_module_index == 9 || main_module_index == 11) &&
         !submodule_index;
}

static uint16 Room(void) {
  return player_is_indoors ? dungeon_room_index : overworld_screen_index;
}

CoopParty Coop_Party(void) {
  CoopParty party = { .x = link_x_coord, .y = link_y_coord, .room = Room(),
    .module = main_module_index, .submodule = submodule_index, .floor = dung_cur_floor,
    .host_item = hud_cur_item, .guest_item = have_items ? guest_items.y : 0,
    .health = link_health_current };
  if (joined) {
    memcpy(&party.guest_y, guest.motion, 2);
    memcpy(&party.guest_x, guest.motion + 2, 2);
  }
  return party;
}

bool Coop_EnterGuest(void) {
  if (!active || swapped || !Playing())
    return false;
  PlayerRegisters(&host, false);
  host_items = Items();
  memcpy(host_pad, g_ram + 0xf0, sizeof(host_pad));
  PlayerRegisters(&guest, true);
  Equip(guest_items);
  memcpy(g_ram + 0xf0, guest_pad, sizeof(guest_pad));
  swapped = true;
  return true;
}

void Coop_LeaveGuest(void) {
  PlayerRegisters(&guest, false);
  guest_items = Items();
  PlayerRegisters(&host, true);
  Equip(host_items);
  memcpy(g_ram + 0xf0, host_pad, sizeof(host_pad));
  swapped = false;
}

// Match the game's one-frame NMI input latch on both players.
void Coop_LatchInput(void) {
  uint8 pad[12];
  memcpy(pad, g_ram + 0xf0, sizeof(pad));
  memcpy(g_ram + 0xf0, guest_pad, sizeof(guest_pad));
  uint16 keys = coop_guest_input;
  if ((keys & 0x30) == 0x30) keys ^= 0x30;
  if ((keys & 0xc0) == 0xc0) keys ^= 0xc0;
  NMI_ReadJoypads(keys);
  memcpy(guest_pad, g_ram + 0xf0, sizeof(guest_pad));
  memcpy(g_ram + 0xf0, pad, sizeof(pad));
}

void Coop_BeginPlayers(void) {
  active = moved = false;
  g_zenv.ppu->player2Count = 0;
  if (guest_menu) {
    memcpy(host_pad, g_ram + 0xf0, sizeof(host_pad));
    memcpy(g_ram + 0xf0, guest_pad, sizeof(guest_pad));
    return;
  }
  if (!Playing()) {
    if (main_module_index != 14)
      joined = false;
    if (main_module_index <= 5)
      have_items = false;
    return;
  }
  if (flag_is_link_immobilized || link_player_handler_state == kPlayerState_AsleepInBed ||
      link_player_handler_state == kPlayerState_HoldUpItem)
    return;
  if (!joined) {
    arriving = have_items;
    if (arriving) {
      // Discard inputs latched during loading. Neither player walks on the
      // arrival tick, even if the losing exit was held throughout the fade.
      held_host = joypad1H_last & kJoypadH_AnyDir;
      held_guest = guest_pad[0] & kJoypadH_AnyDir;
      memset(g_ram + 0xf0, 0, 8);
      memset(guest_pad, 0, 8);
    }
    PlayerRegisters(&guest, false);
    if (!have_items)
      guest_items = Items();
    joined = have_items = true;
  }
  if (!arriving) {
    held_host &= joypad1H_last;
    held_guest &= guest_pad[0];
    joypad1H_last &= ~held_host;
    guest_pad[0] &= ~held_guest;
  }
  start_room = Room();
  start_module = main_module_index;
  active = true;
}

void Coop_MoveGuest(void) {
  // Host control and edge checks run first. Once an exit has fired, no other
  // control handler can choose another exit during the same simulation tick.
  if (!active || moved || Room() != start_room || main_module_index != start_module ||
      flag_is_link_immobilized || !Coop_EnterGuest())
    return;
  moved = true;
  if ((filtered_joypad_H & 0x10) && !flag_block_link_menu && !flag_custom_spell_anim_active) {
    // The guest can open the common inventory with their own selected slots.
    Coop_LeaveGuest();
    Equip(guest_items);
    guest_menu = true;
    overworld_map_state = 0;
    saved_module_for_menu = main_module_index;
    main_module_index = 14;
    submodule_index = 1;
    active = false;
    return;
  }
  Hud_ValidateLoadout();
  Hud_HandleItemSwitchInputs();
  Link_Main();
  if (Playing() && Room() == start_room) {
    if (player_is_indoors) {
      Dungeon_HandleCamera();
      if (!submodule_index && !is_standing_in_doorway)
        Dungeon_TryScreenEdgeTransition();
    } else {
      current_area_of_player = (link_y_coord & 0x1e00) >> 5 | (link_x_coord & 0x1e00) >> 8;
      Overworld_OperateCameraScroll();
      if (main_module_index == 11) {
        ScrollAndCheckForSOWExit();
      } else {
        Overworld_UseEntrance();
        if (Playing())
          OverworldHandleTransitions();
      }
    }
  }
  if ((!Playing() && main_module_index != 14) || Room() != start_room) {
    // Leave the initiator in the engine's primary registers through loading.
    // On the first controllable destination tick both inherit this position.
    guest_items = Items();
    Equip(host_items);
    memcpy(g_ram + 0xf0, host_pad, sizeof(host_pad));
    swapped = joined = active = false;
    return;
  }
  Coop_LeaveGuest();
}

// LinkOam_Main and the graphics selector normally share twelve sprite entries
// and one set of tile uploads. Capture the guest's pose in private PPU storage.
static void PrepareGuestSprites(void) {
  Ppu *ppu = g_zenv.ppu;
  uint8 saved[0x1000];
  memcpy(saved, g_ram, sizeof(saved));
  for (int i = 0; i < 128; i++)
    oam_buf[i].y = 0xf0;
  LinkOam_Main();
  NMI_PreparePlayerGraphics();
  guest_x = (int16)(link_x_coord - BG2HOFS_copy2);
  guest_y = (int16)(link_y_coord - BG2VOFS_copy2);
  if (guest_x >= -8 && guest_x < 248 && guest_y >= -16 && guest_y < 224) {
    int base = sort_sprites_offset_into_oam_buffer >> 2;
    for (int i = base; i < base + 12; i++) {
      OamEnt o = oam_buf[i];
      if (o.y == 0xf0)
        continue;
      int n = ppu->player2Count++;
      ppu->player2Oam[n * 2] = o.x | o.y << 8;
      ppu->player2Oam[n * 2 + 1] = o.charnum | o.flags << 8;
      ppu->player2Sizes[n] = bytewise_extended_oam[i];
    }
    uint16 *tiles = ppu->player2Tiles;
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
  uint8 x = player_oam_x_offset, y = player_oam_y_offset, blink = countdown_for_blink;
  memcpy(g_ram, saved, sizeof(saved));
  player_oam_x_offset = x;
  player_oam_y_offset = y;
  countdown_for_blink = blink;
}

void Coop_EndPlayers(void) {
  if (guest_menu) {
    memcpy(g_ram + 0xf0, host_pad, sizeof(host_pad));
    if (main_module_index != 14) {
      guest_items = Items();
      Equip(host_items);
      guest_menu = false;
      Hud_Rebuild();
    }
    return;
  }
  if (active && (!Playing() || Room() != start_room || main_module_index != start_module)) {
    if (main_module_index != 14)
      joined = false;
    active = false;
  }
  if (active && moved) {
    // Item switching may have drawn the guest's icon into the shared HUD.
    // Keep that buffer canonical and select the local icon only during upload.
    Hud_DrawLocalItem(hud_tile_indices_buffer);
    flag_update_hud_in_nmi = 1;
  }
  if (active && moved && arriving) {
    PlayerRegisters(&guest, false);
    arriving = false;
  }
  if (moved && Coop_EnterGuest()) {
    PrepareGuestSprites();
    Coop_LeaveGuest();
  }
}

void Coop_LocalHud(uint16 *dst) {
  if (coop_role == kSessionRole_Guest && active && moved) {
    Loadout saved = Items();
    Equip(guest_items);
    Hud_DrawLocalItem(dst);
    Equip(saved);
  }
}

int Coop_GetMarkers(CoopMarker out[2], int width, int height) {
  if (!g_zenv.ppu->player2Count)
    return 0;
  for (int i = 0; i < 2; i++) {
    int x = (i ? guest_x : (int16)(link_x_coord - BG2HOFS_copy2)) + width / 2 - 120;
    int y = (i ? guest_y : (int16)(link_y_coord - BG2VOFS_copy2)) - 10;
    out[i].x = IntMin(width - 5, IntMax(4, x));
    out[i].y = IntMin(height - 5, IntMax(0, y));
    out[i].color = i ? 0xff66cc66 : 0xffffddff;
  }
  return 2;
}

void Coop_DrawMarkers(uint8 *pixels, int pitch, int width, int height) {
  CoopMarker markers[2];
  int count = Coop_GetMarkers(markers, width, height);
  for (int i = 0; i < count; i++) {
    int x = markers[i].x, y = markers[i].y;
    ScreenPixel color = PackRGBColor(markers[i].color);
    for (int j = 0; j < 4; j++) {
      ScreenPixel *row = (ScreenPixel *)(pixels + pitch * (y + j));
      for (int dx = j - 3; dx <= 3 - j; dx++)
        row[x + dx] = color;
    }
  }
}

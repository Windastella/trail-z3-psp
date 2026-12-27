#include "coop.h"
#include "audio.h"
#include "coop_menu.h"
#include "zelda_rtl.h"
#include "variables.h"
#include "assets.h"
#include "ancilla.h"
#include "sprite.h"
#include "load_gfx.h"
#include "player.h"
#include "player_oam.h"
#include "nmi.h"
#include "misc.h"
#include "hud.h"
#include "dungeon.h"
#include "overworld.h"
#include "snes/ppu.h"
#include "snes/dma.h"

// Only player-local registers are exchanged. Room state, enemies, health,
// ammunition, acquired upgrades and story flags always belong to one world.
typedef struct PlayerState {
  uint8 motion[0x50], action[8], action_tail[5], swim[0x30], dash[12], previous[4];
  uint8 state_bits, picking_throw_state;
  uint8 recoil[2], sword_delay, dash_timer, grass, floor, mirror, bunny, spin;
  uint8 ancilla_target, sprite_target, sprite_lift, lift_action;
} PlayerState;

typedef struct Loadout {
  uint8 y, x, l, r, bottle, current;
} Loadout;

static PlayerState guest, host;
static Loadout guest_items, host_items;
static uint8 host_pad[12], guest_pad[12];
static bool joined, swapped, have_items, moved, active;
static bool arriving;
static uint8 held_host, held_guest;
static uint16 guest_pause_buttons;
static uint8 start_module;
static uint16 start_room;
static int guest_x, guest_y;
static uint16 guest_item_tiles[4];
static bool host_sprite_visible;
static int guest_carried_sprite = -1;

static void CancelGuestCarry(void);


typedef struct MapScroll {
  uint16 source, column, row, transition, area;
  uint8 camera_delta[3];
} MapScroll;

static MapScroll guest_map_scroll;

static void SaveMapScroll(MapScroll *scroll) {
  scroll->source = map16_load_src_off;
  scroll->column = map16_load_dst_off;
  scroll->row = map16_load_var2;
  scroll->transition = overworld_screen_transition;
  scroll->area = current_area_of_player;
  memcpy(scroll->camera_delta, byte_7E069E, sizeof(scroll->camera_delta));
}

static void LoadMapScroll(const MapScroll *scroll) {
  map16_load_src_off = scroll->source;
  map16_load_dst_off = scroll->column;
  map16_load_var2 = scroll->row;
  overworld_screen_transition = scroll->transition;
  current_area_of_player = scroll->area;
  memcpy(byte_7E069E, scroll->camera_delta, sizeof(scroll->camera_delta));
}

bool Coop_IsSimulatingGuest(void) {
  return swapped;
}

// The guest's registers (and its movement) are live only while the host
// simulates or poses the guest player. Transitions started there are refused:
// the guest follows the host's room instead of changing it.
bool Coop_GuestTransitionsBlocked(void) {
  return swapped;
}

// Diagnostics: how many transitions the guest tried to start (tests).
uint32 coop_guest_transition_rejects;

// Each player has their own camera viewport. The game normally keeps the
// primary player's viewport in the active registers, so swap it along with the
// rest of the player state whenever the guest is simulated or rendered.
typedef struct Viewport {
  uint16 bg1_hofs, bg1_vofs;
  uint16 bg2_hofs, bg2_vofs;
  uint16 bg1_hofs_copy, bg1_vofs_copy;
  uint16 bg2_hofs_copy, bg2_vofs_copy;
  uint16 bg1_hofs_subpixel, bg1_vofs_subpixel;
  uint16 cam_x_scroll_low, cam_x_scroll_hi;
  uint16 cam_y_scroll_low, cam_y_scroll_hi;
  uint16 ow_unk1, ow_unk1_neg, ow_unk3, ow_unk3_neg;
  uint16 ow_trans_dir_bits2;
} Viewport;

enum {
  kViewport_Main,
  kViewport_Guest,
};

static Viewport s_viewports[2];
static uint8 s_active_viewport;

static void Viewport_Save(Viewport *v) {
  v->bg1_hofs = BG1HOFS_copy2;
  v->bg1_vofs = BG1VOFS_copy2;
  v->bg2_hofs = BG2HOFS_copy2;
  v->bg2_vofs = BG2VOFS_copy2;
  v->bg1_hofs_copy = BG1HOFS_copy;
  v->bg1_vofs_copy = BG1VOFS_copy;
  v->bg2_hofs_copy = BG2HOFS_copy;
  v->bg2_vofs_copy = BG2VOFS_copy;
  v->bg1_hofs_subpixel = BG1HOFS_subpixel;
  v->bg1_vofs_subpixel = BG1VOFS_subpixel;
  v->cam_x_scroll_low = camera_x_coord_scroll_low;
  v->cam_x_scroll_hi = camera_x_coord_scroll_hi;
  v->cam_y_scroll_low = camera_y_coord_scroll_low;
  v->cam_y_scroll_hi = camera_y_coord_scroll_hi;
  v->ow_unk1 = overworld_unk1;
  v->ow_unk1_neg = overworld_unk1_neg;
  v->ow_unk3 = overworld_unk3;
  v->ow_unk3_neg = overworld_unk3_neg;
  v->ow_trans_dir_bits2 = overworld_screen_trans_dir_bits2;
}

static void Viewport_Load(const Viewport *v) {
  BG1HOFS_copy2 = v->bg1_hofs;
  BG1VOFS_copy2 = v->bg1_vofs;
  BG2HOFS_copy2 = v->bg2_hofs;
  BG2VOFS_copy2 = v->bg2_vofs;
  BG1HOFS_copy = v->bg1_hofs_copy;
  BG1VOFS_copy = v->bg1_vofs_copy;
  BG2HOFS_copy = v->bg2_hofs_copy;
  BG2VOFS_copy = v->bg2_vofs_copy;
  BG1HOFS_subpixel = v->bg1_hofs_subpixel;
  BG1VOFS_subpixel = v->bg1_vofs_subpixel;
  camera_x_coord_scroll_low = v->cam_x_scroll_low;
  camera_x_coord_scroll_hi = v->cam_x_scroll_hi;
  camera_y_coord_scroll_low = v->cam_y_scroll_low;
  camera_y_coord_scroll_hi = v->cam_y_scroll_hi;
  overworld_unk1 = v->ow_unk1;
  overworld_unk1_neg = v->ow_unk1_neg;
  overworld_unk3 = v->ow_unk3;
  overworld_unk3_neg = v->ow_unk3_neg;
  overworld_screen_trans_dir_bits2 = v->ow_trans_dir_bits2;
}

static void Viewport_SaveActive(void) {
  Viewport_Save(&s_viewports[s_active_viewport]);
}

static void Viewport_Select(int which) {
  if (which == s_active_viewport)
    return;
  Viewport_SaveActive();
  s_active_viewport = (uint8)which;
  Viewport_Load(&s_viewports[which]);
}

// Make the active viewport the primary player's viewport. Used when the guest
// becomes the initiator of a transition and stays in the primary registers.
static void Viewport_AdoptActiveAsMain(void) {
  if (s_active_viewport == kViewport_Main)
    return;
  Viewport_SaveActive();
  s_viewports[kViewport_Main] = s_viewports[kViewport_Guest];
  s_active_viewport = kViewport_Main;
}

void Coop_ResetPlayers(void) {
  CancelGuestCarry();
  Ancilla_CancelGuestProjectiles();
  joined = swapped = have_items = moved = active = arriving = false;
  memset(guest_pad, 0, sizeof(guest_pad));
  coop_guest_input = 0;
  held_host = held_guest = 0;
  guest_pause_buttons = 0;
  Viewport_Select(kViewport_Main);
}

static bool Playing(void);
static Loadout Items(void);
static void Equip(Loadout s);

// Return to solo play when Player 2 leaves or the synchronized exchange fails.
void Coop_DisconnectGuest(void) {
  if (swapped)
    Coop_LeaveGuest();
  Coop_ResetPlayers();
  coop_guest_active = false;
  if (g_zenv.ppu)
    g_zenv.ppu->player2Count = 0;
}

// A safe point is an ordinary controllable gameplay frame, not a menu,
// cutscene, room transition, or scripted entrance.
bool Coop_CanJoin(void) {
  if (!Playing() || flag_is_link_immobilized || flag_custom_spell_anim_active ||
      flag_block_link_menu || trigger_special_entrance)
    return false;
  if (link_player_handler_state == kPlayerState_AsleepInBed ||
      link_player_handler_state == kPlayerState_HoldUpItem)
    return false;
  return true;
}

static void PlayerRegisters(PlayerState *p, bool load) {
#define FIELD(field, reg) do { if (load) memcpy(&(reg), &p->field, sizeof(p->field)); \
                              else memcpy(&p->field, &(reg), sizeof(p->field)); } while (0)
  FIELD(motion, g_ram[0x20]);
  FIELD(action, g_ram[0x300]);
  FIELD(state_bits, link_state_bits);
  FIELD(picking_throw_state, link_picking_throw_state);
  FIELD(action_tail, g_ram[0x30a]);
  FIELD(swim, g_ram[0x31c]);
  FIELD(dash, g_ram[0x370]);
  FIELD(previous, g_ram[0xfc2]);
  FIELD(recoil, link_recoilmode_timer);
  FIELD(sword_delay, link_sword_delay_timer);
  FIELD(dash_timer, link_dash_ctr);
  FIELD(grass, draw_water_ripples_or_grass);
  FIELD(floor, link_is_on_lower_level);
  FIELD(mirror, link_is_on_lower_level_mirror);
  FIELD(bunny, link_is_bunny_mirror);
  FIELD(spin, link_spin_attack_step_counter);
  FIELD(ancilla_target, flag_is_ancilla_to_pick_up);
  FIELD(sprite_target, flag_is_sprite_to_pick_up);
  FIELD(sprite_lift, flag_is_sprite_to_pick_up_cached);
  FIELD(lift_action, tile_action_index);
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

bool Coop_GuestOwnsSprite(int k) {
  return guest_carried_sprite == k && sprite_state[k] == 10;
}

bool Coop_GuestLiftingAncilla(int k) {
  return joined && guest.ancilla_target == k + 1 && (guest.state_bits & 0x80);
}

void Coop_RejectGuestAncillaLift(void) {
  guest.ancilla_target = 0;
  guest.picking_throw_state = 2;
}

void Coop_ClaimCarriedSprite(int k) {
  if (swapped)
    guest_carried_sprite = k;
  else if (guest_carried_sprite == k)
    guest_carried_sprite = -1;

  // Both players can press A on the same tick. Release the one whose
  // pending request lost once the sprite has accepted its carrier.
  PlayerState *other = swapped ? &host : &guest;
  if (other->sprite_lift == k + 1) {
    other->sprite_lift = 0;
    other->picking_throw_state = 2;
  }
}

void Coop_ClearGuestSpriteTarget(void) {
  guest.sprite_target = 0;
}

static void CancelGuestCarry(void) {
  if (guest_carried_sprite >= 0 && sprite_state[guest_carried_sprite] == 10)
    Sprite_DropCarried(guest_carried_sprite);
  guest_carried_sprite = -1;
  if (guest.ancilla_target && guest.ancilla_target <= 10) {
    int k = guest.ancilla_target - 1;
    if ((ancilla_type[k] == 7 || ancilla_type[k] == 0x2c) && ancilla_K[k]) {
      ancilla_K[k] = ancilla_R[k] = 0;
      ancilla_z[k] = ancilla_z_vel[k] = 0;
    }
  }
  guest.ancilla_target = 0;
}

bool Coop_EnterGuest(void) {
  return active && Playing() && Coop_EnterGuestCarry();
}

bool Coop_EnterGuestCarry(void) {
  if (!joined || swapped)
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

bool Coop_IsGameplayDialogue(uint8 module, uint8 submodule) {
  return module == 14 && (submodule == 2 || submodule == 11);
}

bool Coop_IsPausedMenu(uint8 module, uint8 submodule) {
  return module == 14 && (submodule == 1 || submodule == 3 || submodule == 7);
}

bool Coop_HostMenuPaused(void) {
  return coop_role == kSessionRole_Host && Coop_IsPausedMenu(main_module_index, submodule_index);
}

// Match the game's one-frame NMI input latch on both players.
void Coop_LatchInput(void) {
  uint8 pad[12];
  memcpy(pad, g_ram + 0xf0, sizeof(pad));
  memcpy(g_ram + 0xf0, guest_pad, sizeof(guest_pad));
  guest_pause_buttons &= coop_guest_input;
  if (Coop_HostMenuPaused())
    guest_pause_buttons = coop_guest_input;
  uint16 keys = coop_guest_input & ~guest_pause_buttons;
  if ((keys & 0x30) == 0x30) keys ^= 0x30;
  if ((keys & 0xc0) == 0xc0) keys ^= 0xc0;
  NMI_ReadJoypads(keys);
  memcpy(guest_pad, g_ram + 0xf0, sizeof(guest_pad));
  memcpy(g_ram + 0xf0, pad, sizeof(pad));
}

void Coop_BeginPlayers(void) {
  // The engine's primary player always uses the primary viewport while the
  // frame is simulated. Restore it after a frame that rendered the guest's
  // local viewport.
  Viewport_Select(kViewport_Main);
  active = moved = false;
  if (guest_carried_sprite >= 0 && sprite_state[guest_carried_sprite] != 10) {
    guest_carried_sprite = -1;
    if ((guest.state_bits & 0x80) && !guest.ancilla_target)
      guest.picking_throw_state = 2;
  }
  if (!coop_guest_active) {
    joined = false;
    return;
  }
  if (!Playing()) {
    if (main_module_index != 14) {
      if (joined) {
        CancelGuestCarry();
        Ancilla_CancelGuestProjectiles();
      }
      joined = false;
    }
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
    uint8 handler = link_player_handler_state;
    if (handler == kPlayerState_HeavyLift)
      link_player_handler_state = kPlayerState_Ground;
    PlayerRegisters(&guest, false);
    link_player_handler_state = handler;
    guest.ancilla_target = guest.sprite_target = guest.sprite_lift = 0;
    guest.state_bits &= 0x7f;
    guest.picking_throw_state = 0;
    // Both players begin at the primary player's viewport and then diverge.
    Viewport_Save(&s_viewports[kViewport_Guest]);
    SaveMapScroll(&guest_map_scroll);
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

// Horizontal span the shared host viewport renders, relative to the host
// camera: the 256-wide SNES window plus the side space the PPU is allowed to
// draw. Uses the same source and clamp as the streamed extra_left/extra_right
// and PpuSetExtraSideSpace, so it matches what the guest sees on screen.
// Must be called with the host viewport selected.
static void GuestViewportHorizontalBounds(int *left, int *right) {
  int extra_left, extra_right, extra_bottom;
  int side = (int)g_zenv.ppu->extraLeftRight;
  ZeldaGetPpuSideSpace(&extra_left, &extra_right, &extra_bottom);
  *left = -IntMin(IntMax(extra_left, 0), side);
  *right = 256 + IntMin(IntMax(extra_right, 0), side);
}

// Called with Player 2's registers live and the host's camera selected.
static bool RecoverGuestOutsideViewport(void) {
  int x = (int16)(link_x_coord - BG2HOFS_copy2);
  int y = (int16)(link_y_coord - BG2VOFS_copy2);
  int height = (g_zenv.ppu->renderFlags & kPpuRenderFlags_Height240) ? 240 : 224;
  int left, right;
  GuestViewportHorizontalBounds(&left, &right);
  if (x >= left && x < right && (unsigned)y < (unsigned)height)
    return false;

  // Restore the host's location and movement state while retaining Player 2's
  // own facing and equipment.
  uint8 facing = link_direction_facing;
  uint8 carry_state = link_state_bits & 0x80;
  uint8 lift = link_picking_throw_state, timer = some_animation_timer;
  uint8 steps = some_animation_timer_steps, action = tile_action_index;
  uint8 handler = link_player_handler_state, handler_timer = player_handler_timer;
  uint8 speed = link_speed_setting;
  uint8 ancilla_target = flag_is_ancilla_to_pick_up;
  PlayerRegisters(&host, true);
  link_direction_facing = facing;
  link_state_bits = (link_state_bits & 0x7f) | carry_state;
  link_picking_throw_state = lift;
  if (carry_state) {
    some_animation_timer = timer;
    some_animation_timer_steps = steps;
    tile_action_index = action;
    player_handler_timer = handler_timer;
    link_player_handler_state = handler;
    link_speed_setting = speed;
  } else if (link_player_handler_state == kPlayerState_HeavyLift) {
    link_player_handler_state = kPlayerState_Ground;
  }
  flag_is_ancilla_to_pick_up = ancilla_target;
  flag_is_sprite_to_pick_up = flag_is_sprite_to_pick_up_cached = 0;
  return true;
}

void Coop_MoveGuest(void) {
  if (!coop_guest_active) {
    Viewport_Select(kViewport_Main);
    return;
  }
  // Host control and edge checks run first. Once an exit has fired, no other
  // control handler can choose another exit during the same simulation tick.
  if (!active || moved || Room() != start_room || main_module_index != start_module ||
      flag_is_link_immobilized || !Coop_EnterGuest())
    return;
  moved = true;
  if (RecoverGuestOutsideViewport()) {
    Viewport_Save(&s_viewports[kViewport_Guest]);
    SaveMapScroll(&guest_map_scroll);
    Coop_LeaveGuest();
    return;
  }
  int camera_x = BG2HOFS_copy2, camera_y = BG2VOFS_copy2;
  int clamp_left, clamp_right;
  GuestViewportHorizontalBounds(&clamp_left, &clamp_right);
  // Simulate the guest in its own viewport.
  Viewport_Select(kViewport_Guest);
  bool overworld = !player_is_indoors;
  MapScroll host_map_scroll;
  if (overworld) {
    SaveMapScroll(&host_map_scroll);
    LoadMapScroll(&guest_map_scroll);
  }
  CoopMenu_ApplyGuestLoadout();
  Hud_ValidateLoadout();
  Hud_HandleItemSwitchInputs();
  Link_Main();
  if (Playing() && Room() == start_room) {
    int height = (g_zenv.ppu->renderFlags & kPpuRenderFlags_Height240) ? 240 : 224;
    int x = (int16)(link_x_coord - camera_x);
    int y = (int16)(link_y_coord - camera_y);
    int clamped_x = IntMin(IntMax(x, clamp_left), clamp_right - 1);
    int clamped_y = IntMin(IntMax(y, 0), height - 1);
    if (clamped_x != x) {
      link_x_coord = camera_x + clamped_x;
      link_subpixel_x = link_actual_vel_x = link_x_vel = 0;
    }
    if (clamped_y != y) {
      link_y_coord = camera_y + clamped_y;
      link_subpixel_y = link_actual_vel_y = link_y_vel = 0;
    }
  }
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
    // The initiator's viewport becomes the primary viewport as well.
    Viewport_AdoptActiveAsMain();
    guest_items = Items();
    Equip(host_items);
    memcpy(g_ram + 0xf0, host_pad, sizeof(host_pad));
    CancelGuestCarry();
    Ancilla_CancelGuestProjectiles();
    swapped = joined = active = false;
    return;
  }
  if (overworld) {
    SaveMapScroll(&guest_map_scroll);
    LoadMapScroll(&host_map_scroll);
  }
  // Shared actors update with the same camera on both systems.
  Viewport_Select(kViewport_Main);
  Coop_LeaveGuest();
}

// LinkOam_Main writes 8-bit coordinates. Recover each piece's offset from
// its player before clipping, so a distant player cannot wrap into view.
static bool ClipPlayerOam(OamEnt *oam, uint8 *extended, int x, int y) {
  const Ppu *ppu = g_zenv.ppu;
  int side = ppu->extraLeftRight;
  int height = (ppu->renderFlags & kPpuRenderFlags_Height240) ? 240 : 224;
  int size = (*extended & 2) ? 16 : 8;
  int tile_x = x + (int8)(oam->x - x);
  int tile_y = y + (int8)(oam->y - y);
  if (oam->y == 0xf0 || tile_x + size <= -side ||
      tile_x >= 256 + side || tile_y + size <= 0 || tile_y >= height) {
    oam->y = 0xf0;
    return false;
  }
  *extended = (*extended & ~1) | ((tile_x & 0x100) != 0);
  return true;
}

// Select the guest camera only after the shared actor update has finished.
static void Coop_ProjectGuestView(int link_oam_base) {
  int old_x = BG2HOFS_copy2, old_y = BG2VOFS_copy2;
  int shake_x = (int16)(BG2HOFS_copy - old_x);
  int shake_y = (int16)(BG2VOFS_copy - old_y);
  int bg1_offset_x = (int16)(BG1HOFS_copy - BG1HOFS_copy2);
  int bg1_offset_y = (int16)(BG1VOFS_copy - BG1VOFS_copy2);
  Viewport_Select(kViewport_Guest);
  int dx = (int16)(old_x - BG2HOFS_copy2);
  int dy = (int16)(old_y - BG2VOFS_copy2);
  BG2HOFS_copy = BG2HOFS_copy2 + shake_x;
  BG2VOFS_copy = BG2VOFS_copy2 + shake_y;
  BG1HOFS_copy = BG1HOFS_copy2 + bg1_offset_x;
  BG1VOFS_copy = BG1VOFS_copy2 + bg1_offset_y;
  if (player_is_indoors && dung_hdr_collision_2_mirror) {
    BG1HOFS_copy = BG2HOFS_copy + dung_floor_x_offs;
    BG1VOFS_copy = BG2VOFS_copy + dung_floor_y_offs;
  }
  if (dx == 0 && dy == 0)
    return;

  int side = g_zenv.ppu->extraLeftRight;
  int height = (g_zenv.ppu->renderFlags & kPpuRenderFlags_Height240) ? 240 : 224;
  for (int i = 0; i < 128; i++) {
    OamEnt *oam = &oam_buf[i];
    if (oam->y == 0xf0)
      continue;
    if (i >= link_oam_base && i < link_oam_base + 12) {
      // Link's full world position is available to the clipping pass below.
      oam->x += dx;
      oam->y += dy;
      continue;
    }
    uint8 *extended = &bytewise_extended_oam[i];
    int x = oam->x + ((*extended & 1) << 8);
    int y = oam->y;
    if (x >= 256 + side)
      x -= 512;
    if (y > 0xf0)
      y -= 256;
    x += dx;
    y += dy;
    int size = (*extended & 2) ? 16 : 8;
    if (x + size <= -side || x >= 256 + side || y + size <= 0 || y >= height) {
      oam->y = 0xf0;
      continue;
    }
    oam->x = (uint8)x;
    oam->y = (uint8)y;
    *extended = (*extended & ~1) | ((x & 0x100) != 0);
  }
}

// Link tile-graphics selector for the guest player, captured while the guest's
// registers are live (PrepareGuestSprites) so the guest can pick the same
// tiles locally.
static uint8 guest_action;
static uint16 guest_dma_graphics_index, guest_dma_var1, guest_dma_var2;
static uint8 guest_dma_var3, guest_dma_var4, guest_dma_var5, guest_dma_pushed_blocks;
static uint16 guest_dma_var6, guest_dma_var7, guest_dma_travel_bird;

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
  guest_action = link_player_handler_state;
  guest_dma_graphics_index = link_dma_graphics_index;
  guest_dma_var1 = link_dma_var1;
  guest_dma_var2 = link_dma_var2;
  guest_dma_var3 = link_dma_var3;
  guest_dma_var4 = link_dma_var4;
  guest_dma_var5 = link_dma_var5;
  guest_dma_pushed_blocks = pushedblocks_some_index;
  guest_dma_var6 = dma_var6;
  guest_dma_var7 = dma_var7;
  guest_dma_travel_bird = flag_travel_bird;
  guest_x = (int16)(link_x_coord - BG2HOFS_copy2);
  guest_y = (int16)(link_y_coord - BG2VOFS_copy2);
  int base = sort_sprites_offset_into_oam_buffer >> 2;
  for (int i = base; i < base + 12; i++) {
    OamEnt *o = &oam_buf[i];
    uint8 *extended = &bytewise_extended_oam[i];
    if (!ClipPlayerOam(o, extended, guest_x, guest_y))
      continue;
    int n = ppu->player2Count++;
    ppu->player2Oam[n * 2] = o->x | o->y << 8;
    ppu->player2Oam[n * 2 + 1] = o->charnum | o->flags << 8;
    ppu->player2Sizes[n] = *extended;
  }
  if (ppu->player2Count) {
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
  if (!coop_guest_active) {
    g_zenv.ppu->player2Count = 0;
    return;
  }
  if (Coop_HostMenuPaused()) {
    active = false;
    return;
  }
  g_zenv.ppu->player2Count = 0;
  if (active && (!Playing() || Room() != start_room || main_module_index != start_module)) {
    if (main_module_index != 14) {
      if (joined) {
        CancelGuestCarry();
        Ancilla_CancelGuestProjectiles();
      }
      joined = false;
    }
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
  if (active && moved) {
    int base = sort_sprites_offset_into_oam_buffer >> 2;
    if (coop_role == kSessionRole_Guest)
      Coop_ProjectGuestView(base);
    int x = (int16)(link_x_coord - BG2HOFS_copy2);
    int y = (int16)(link_y_coord - BG2VOFS_copy2);
    host_sprite_visible = false;
    for (int i = base; i < base + 12; i++)
      host_sprite_visible |= ClipPlayerOam(&oam_buf[i], &bytewise_extended_oam[i], x, y);
  }
  if (Coop_EnterGuest()) {
    bool recovered = RecoverGuestOutsideViewport();
    if (recovered) {
      Viewport_Save(&s_viewports[kViewport_Guest]);
      SaveMapScroll(&guest_map_scroll);
    }
    if (moved || recovered) {
      Hud_GetLocalItemTiles(guest_item_tiles);
      PrepareGuestSprites();
    }
    Coop_LeaveGuest();
  }
}

// Viewport-relative marker positions for both players (bit0 = host, bit1 =
// guest). Host-only overlay.
static int RelativeMarkers(int16 xs[2], int16 ys[2]) {
  int mask = 0;
  if (host_sprite_visible) {
    xs[0] = (int16)(link_x_coord - BG2HOFS_copy2);
    ys[0] = (int16)(link_y_coord - BG2VOFS_copy2);
    mask |= 1;
  }
  if (g_zenv.ppu->player2Count) {
    xs[1] = (int16)guest_x;
    ys[1] = (int16)guest_y;
    mask |= 2;
  }
  return mask;
}

// Link tile-graphics selector for the guest player, captured while the guest's
// registers are live (PrepareGuestSprites).

static void CapturePoseInputs(CoopLinkPose *p) {
  p->graphics_index = link_dma_graphics_index;
  p->var1 = link_dma_var1;
  p->var2 = link_dma_var2;
  p->var3 = link_dma_var3;
  p->var4 = link_dma_var4;
  p->var5 = link_dma_var5;
  p->pushed_blocks_index = pushedblocks_some_index;
  p->var6 = dma_var6;
  p->var7 = dma_var7;
  p->travel_bird = flag_travel_bird;
}

static void CaptureGuestPoseInputs(CoopLinkPose *p) {
  p->graphics_index = guest_dma_graphics_index;
  p->var1 = guest_dma_var1;
  p->var2 = guest_dma_var2;
  p->var3 = guest_dma_var3;
  p->var4 = guest_dma_var4;
  p->var5 = guest_dma_var5;
  p->pushed_blocks_index = guest_dma_pushed_blocks;
  p->var6 = guest_dma_var6;
  p->var7 = guest_dma_var7;
  p->travel_bird = guest_dma_travel_bird;
}

// Host player: the 12 Link OAM entries the host is about to draw.
static void CaptureHostPose(CoopLinkPose *p) {
  int base = sort_sprites_offset_into_oam_buffer >> 2;
  if (base > 128 - kCoop_MaxLinkSprites)
    base = 128 - kCoop_MaxLinkSprites;
  p->count = kCoop_MaxLinkSprites;
  for (int i = 0; i < kCoop_MaxLinkSprites; i++) {
    const OamEnt *o = &oam_buf[base + i];
    p->x[i] = o->x;
    p->y[i] = o->y;
    p->chr[i] = o->charnum;
    p->attr[i] = o->flags;
    p->ext[i] = bytewise_extended_oam[base + i];
  }
  CapturePoseInputs(p);
}

// Guest player: the pose the host resolver prepared (player2 buffers).
static void CaptureGuestPose(CoopLinkPose *p) {
  const Ppu *ppu = g_zenv.ppu;
  int n = ppu->player2Count;
  if (n > kCoop_MaxLinkSprites)
    n = kCoop_MaxLinkSprites;
  p->count = (uint8)n;
  for (int i = 0; i < n; i++) {
    uint16 oam0 = ppu->player2Oam[i * 2], oam1 = ppu->player2Oam[i * 2 + 1];
    p->x[i] = oam0 & 0xff;
    p->y[i] = oam0 >> 8;
    p->chr[i] = oam1 & 0xff;
    p->attr[i] = oam1 >> 8;
    p->ext[i] = ppu->player2Sizes[i];
  }
  for (int i = n; i < kCoop_MaxLinkSprites; i++) {
    p->x[i] = 0;
    p->y[i] = 0xf0;
    p->chr[i] = 0;
    p->attr[i] = 0;
    p->ext[i] = 0;
  }
  CaptureGuestPoseInputs(p);
}

// Keep refreshing words that changed during this room, including words that
// reverted to their original value. Rotate through them when the frame fills.
static uint16 s_bg_mirror[0x2000];
static uint8 s_bg_changed[0x2000 / 8];
static int s_bg_mirror_room = -1;
static uint8 s_bg_mirror_module;
static uint16 s_bg_mirror_scan;

static void CaptureBackgroundPatches(CoopPos *out) {
  Ppu *ppu = g_zenv.ppu;
  out->tile_patch_count = 0;
  const uint16 *cur = NULL;
  int nwords = 0;
  if (out->module == 7) {
    cur = ppu->vram;
    nwords = 0x2000;              // BG1 + BG2 tilemaps
  } else if (out->module == 9 || out->module == 11) {
    cur = dung_bg2;
    nwords = 0x1000;              // overworld map16 grid
  }
  uint8 module = out->module == 11 ? 9 : out->module;
  if (cur && (out->room != s_bg_mirror_room || module != s_bg_mirror_module)) {
    // The guest rebuilt this room locally: adopt the current background as
    // the baseline (the room context goes out on the same frame).
    s_bg_mirror_room = out->room;
    s_bg_mirror_module = module;
    s_bg_mirror_scan = 0;
    memset(s_bg_changed, 0, sizeof(s_bg_changed));
    memcpy(s_bg_mirror, cur, (size_t)nwords * 2);
    return;
  }
  if (cur == NULL)
    return;
  int count = 0;
  int start = s_bg_mirror_scan % nwords;
  for (int k = 0; k < nwords && count < kCoop_MaxTilePatches; k++) {
    int i = start + k;
    if (i >= nwords)
      i -= nwords;
    uint8 bit = 1u << (i & 7);
    if (cur[i] != s_bg_mirror[i])
      s_bg_changed[i >> 3] |= bit;
    if (s_bg_changed[i >> 3] & bit) {
      out->tile_patch_addr[count] = (uint16)i;
      out->tile_patch_value[count] = cur[i];
      count++;
      s_bg_mirror_scan = (uint16)(i + 1);
    }
  }
  out->tile_patch_count = (uint8)count;
}

// Host: every visible sprite that is not one of the two players (enemies,
// ancilla, effects) in OAM order, so the guest draws what the host draws.
static void CaptureOtherSprites(CoopPos *out) {
  const Ppu *ppu = g_zenv.ppu;
  int base = sort_sprites_offset_into_oam_buffer >> 2;
  if (base > 128 - kCoop_MaxLinkSprites)
    base = 128 - kCoop_MaxLinkSprites;
  out->host_oam_base = (uint8)base;
  int n = 0;
  for (int i = 0; i < 128 && n < kCoop_MaxOamSprites; i++) {
    if (i >= base && i < base + kCoop_MaxLinkSprites)
      continue;  // the host player's sprites come from CoopLinkPose
    uint16 o0 = ppu->oam[i * 2], o1 = ppu->oam[i * 2 + 1];
    if ((o0 >> 8) == 0xf0)
      continue;  // hidden
    int ext = (ppu->oam[0x100 + (i >> 3)] >> (2 * (i & 7))) & 3;
    out->oam_slot[n] = (uint8)i;
    out->oam_x[n] = (uint8)o0;
    out->oam_y[n] = (uint8)(o0 >> 8);
    out->oam_chr[n] = (uint8)o1;
    out->oam_attr[n] = (uint8)(o1 >> 8);
    out->oam_ext[n] = (uint8)ext;
    n++;
  }
  out->oam_count = (uint8)n;
}

void Coop_CapturePos(CoopPos *out) {
  Ppu *ppu = g_zenv.ppu;
  out->module = main_module_index;
  out->submodule = submodule_index;
  out->room = player_is_indoors ? dungeon_room_index : overworld_screen_index;
  out->overlay_id = (uint8)overlay_index;
  out->tm = TM_copy;
  out->ts = TS_copy;
  out->bgmode = BGMODE_copy;
  out->mosaic = MOSAIC_copy;
  out->inidisp = INIDISP_copy;
  out->cgwsel = CGWSEL_copy;
  out->cgadsub = CGADSUB_copy;
  out->coldata[0] = COLDATA_copy0;
  out->coldata[1] = COLDATA_copy1;
  out->coldata[2] = COLDATA_copy2;
  for (int i = 0; i < 3; i++)
    out->windows[i] = (uint8)(ppu->windowsel >> (i * 8));
  out->windows[3] = ppu->window1left;
  out->windows[4] = ppu->window1right;
  out->windows[5] = ppu->window2left;
  out->windows[6] = ppu->window2right;
  out->tmw = ppu->screenWindowed[0];
  out->tsw = ppu->screenWindowed[1];
  out->world_map_zoom = 0;
  if (out->module == 14 && out->submodule == 7 && (out->bgmode & 7) == 7) {
    out->world_map_zoom = 1 + (g_zenv.dma->channel[6].aAdr == 0xbdd6);
    out->world_map_x = M7X_copy;
    out->world_map_y = M7Y_copy;
  }
  out->anim_pack = player_is_indoors ? 0 : overworld_animated_tile_pack;
  out->anim_phase = (animated_tile_data_src >= 0xa680 && animated_tile_data_src <= 0xae80)
      ? (uint8)((animated_tile_data_src - 0xa680) >> 10) : 0;
  for (int i = 0; i < 4; i++) {
    const BgLayer *bg = &ppu->bgLayer[i];
    out->sc[i] = (uint8)((bg->tilemapAdr >> 8) | (bg->tilemapWider ? 1 : 0) |
                         (bg->tilemapHigher ? 2 : 0));
  }
  out->bg1h = (int16)BG1HOFS_copy;
  out->bg1v = (int16)BG1VOFS_copy;
  out->bg2h = (int16)BG2HOFS_copy;
  out->bg2v = (int16)BG2VOFS_copy;
  out->bg3h = (int16)BG3HOFS_copy2;
  out->bg3v = (int16)BG3VOFS_copy2;
  int left, right, bottom;
  ZeldaGetPpuSideSpace(&left, &right, &bottom);
  out->extra_left = (uint8)UintMin(left, (int)ppu->extraLeftRight);
  out->extra_right = (uint8)UintMin(right, (int)ppu->extraLeftRight);
  out->extra_bottom = (uint8)UintMin(bottom, 16);
  uint8 slots[] = { guest_items.y, guest_items.x, guest_items.l, guest_items.r };
  CoopMenu_Capture(out, slots);
  out->guest_hud_addr = ppu->player2Count ? word_7E0219 : 0;
  memcpy(out->guest_item_tiles, guest_item_tiles, sizeof(out->guest_item_tiles));
  CoopParty party = Coop_Party();
  out->host.world_x = party.x;
  out->host.world_y = party.y;
  out->host.action = link_player_handler_state;
  out->guest.world_x = party.guest_x;
  out->guest.world_y = party.guest_y;
  out->guest.action = ppu->player2Count ? guest_action : 0;
  CaptureHostPose(&out->host);
  CaptureGuestPose(&out->guest);
  CaptureOtherSprites(out);
  ZeldaCaptureCoopAudio(&out->audio);
  CaptureBackgroundPatches(out);
  out->has_room_ctx = 0;
}

// Host: the small room context the guest needs to rebuild this room locally.
void Coop_FillRoomCtx(CoopRoomCtx *c) {
  memset(c, 0, sizeof(*c));
  c->room = player_is_indoors ? dungeon_room_index : overworld_screen_index;
  c->module = main_module_index;
  c->submodule = submodule_index;
  if (Coop_IsGameplayDialogue(c->module, c->submodule)) {
    c->module = saved_module_for_menu;
    c->submodule = 0;
  }
  c->floor = dung_cur_floor;
  c->palace = (uint8)cur_palace_index_x2;
  c->main_theme = main_tile_theme_index;
  c->quadrant_size = (uint8)((quadrant_fullsize_x << 4) | (quadrant_fullsize_y & 0xf));
  c->doorway = is_standing_in_doorway;
  c->flags = (uint8)((dung_want_lights_out & 1) | ((hdr_dungeon_dark_with_lantern & 1) << 1));
  c->palette_swap = palette_swap_flag;
  c->hud_pal = hud_palette;
  c->entrance = which_entrance;
  c->entrance_pos = ow_entrance_value;
  if (!player_is_indoors && c->room >= 0x80) {
    c->special_exit = dungeon_room_index & 0xf;
    c->sprite_packs[0] = sprite_gfx_subset_0;
    c->sprite_packs[1] = sprite_gfx_subset_1;
    c->sprite_packs[2] = sprite_gfx_subset_2;
    c->sprite_packs[3] = sprite_gfx_subset_3;
  }
  int n = num_memorized_tiles >> 1;
  if (n > kCoop_MaxRoomPatches)
    n = kCoop_MaxRoomPatches;
  c->patch_count = (uint8)n;
  for (int i = 0; i < n; i++) {
    c->patch_addr[i] = memorized_tile_addr[i];
    c->patch_value[i] = memorized_tile_value[i];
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
  if (Coop_IsRenderOnlyGuest())
    return 0;  // the guest draws the two player sprites from streamed poses
  if (!active || !moved)
    return 0;
  int16 xs[2], ys[2];
  int mask = RelativeMarkers(xs, ys);
  int count = 0;
  for (int i = 0; i < 2; i++) {
    if (!(mask & (1 << i)))
      continue;
    int x = xs[i] + width / 2 - 120;
    int y = ys[i] - 10;
    out[count].x = IntMin(width - 5, IntMax(4, x));
    out[count].y = IntMin(height - 5, IntMax(0, y));
    out[count].color = i ? 0xff66cc66 : 0xffffddff;
    count++;
  }
  return count;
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

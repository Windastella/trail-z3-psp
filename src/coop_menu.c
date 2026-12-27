#include "coop_menu.h"
#include "assets.h"
#include "coop.h"
#include "features.h"
#include "hud.h"
#include "launcher_font.h"
#include "messaging.h"
#include "variables.h"
#include "zelda_rtl.h"

#include <stdio.h>
#include <string.h>

enum {
  kMenuClosed, kMenuInventory, kMenuMap,
  kMenuCanOpen = 1, kMenuIndoors = 2, kMenuExtraSlots = 4,
  kInventorySlots = 4,
};

static const char *const kItemNames[] = {
  "None", "Bow", "Boomerang", "Hookshot", "Bombs", "Mushroom / Powder",
  "Fire Rod", "Ice Rod", "Bombos", "Ether", "Quake", "Lamp", "Hammer",
  "Shovel / Flute", "Bug Net", "Book of Mudora", "Bottle", "Cane of Somaria",
  "Cane of Byrna", "Cape", "Magic Mirror", "Bottle 1", "Bottle 2", "Bottle 3", "Bottle 4",
};

static const char *const kSlotNames[kInventorySlots] = { "Y", "X", "L", "R" };

static struct {
  uint8 page, slot, item, zoom;
  uint16 previous, consumed;
  int pan_x, pan_y;
  uint32 inventory, rooms;
  uint16 room, positions[2][2];
  uint8 flags, palace;
  int8 floor;
  uint8 slots[4], revision, ack;
} menu;

static struct {
  uint8 revision, applied;
  uint8 slots[4];
} request;

static uint32 AvailableItems(void) {
  uint32 items = 1;
  for (int item = 1; item < countof(kItemNames); item++)
    if (Hud_DoWeHaveThisItem(item))
      items |= 1u << item;
  if (items >> kHudItem_Bottle1)
    items &= ~(1u << kHudItem_BottleOld);
  return items;
}

static uint8 MenuFlags(void) {
  bool playing = (main_module_index == 7 || main_module_index == 9 || main_module_index == 11) &&
      !submodule_index && !flag_is_link_immobilized && !flag_block_link_menu &&
      !flag_custom_spell_anim_active && !trigger_special_entrance;
  return (playing ? kMenuCanOpen : 0) |
         (player_is_indoors ? kMenuIndoors : 0) |
         ((enhanced_features0 & kFeatures0_SwitchLR) ? kMenuExtraSlots : 0);
}

static uint32 DungeonRooms(unsigned palace, int floor, uint16 current_room) {
  const uint8 *rooms = DungeonMap_GetFloorRooms(palace, floor);
  if (!rooms)
    return 0;
  uint32 visible = 0;
  for (int i = 0; i < 25; i++) {
    unsigned room = rooms[i];
    if (room != 0x0f && (room == current_room || (save_dung_info[room] & 0xf) ||
                         (link_dungeon_map & (0x8000u >> palace))))
      visible |= 1u << i;
  }
  return visible;
}

void CoopMenu_Capture(CoopPos *pos, const uint8 slots[4]) {
  pos->available_items = AvailableItems();
  pos->menu_flags = MenuFlags();
  pos->palace = cur_palace_index_x2 >> 1;
  pos->floor = (int8)dung_cur_floor;
  pos->dungeon_rooms = player_is_indoors ? DungeonRooms(pos->palace, pos->floor, pos->room) : 0;
  memcpy(pos->guest_slots, slots, sizeof(pos->guest_slots));
  pos->loadout_ack = request.applied;
}

void CoopMenu_ReceiveScene(const CoopPos *pos) {
  menu.flags = pos->menu_flags;
  menu.inventory = pos->available_items | 1;
  menu.room = pos->room;
  menu.rooms = pos->dungeon_rooms;
  menu.palace = pos->palace;
  menu.floor = pos->floor;
  menu.positions[0][0] = pos->host.world_x;
  menu.positions[0][1] = pos->host.world_y;
  menu.positions[1][0] = pos->guest.world_x;
  menu.positions[1][1] = pos->guest.world_y;
  menu.ack = pos->loadout_ack;
  if (menu.revision == menu.ack)
    memcpy(menu.slots, pos->guest_slots, sizeof(menu.slots));
}

void CoopMenu_Reset(void) {
  memset(&menu, 0, sizeof(menu));
  memset(&request, 0, sizeof(request));
}

uint8 CoopMenu_GetRequest(uint8 slots[4]) {
  memcpy(slots, menu.slots, sizeof(menu.slots));
  return menu.revision != menu.ack ? menu.revision : 0;
}

void CoopMenu_ReceiveRequest(uint8 revision, const uint8 slots[4]) {
  if (!slots) {
    memset(&request, 0, sizeof(request));
  } else if (revision) {
    request.revision = revision;
    memcpy(request.slots, slots, sizeof(request.slots));
  }
}

void CoopMenu_ApplyGuestLoadout(void) {
  if (request.revision == request.applied)
    return;
  for (int i = 0; i < kInventorySlots; i++)
    if (Hud_DoWeHaveThisItem(request.slots[i]))
      *GetCurrentItemButtonPtr(i) = request.slots[i];
  Hud_UpdateEquippedItem();
  request.applied = request.revision;
}

static void RefreshHostMenu(void) {
  CoopParty party = Coop_Party();
  menu.flags = MenuFlags();
  menu.inventory = AvailableItems();
  menu.room = party.room;
  menu.palace = cur_palace_index_x2 >> 1;
  menu.floor = (int8)dung_cur_floor;
  if (menu.flags & kMenuIndoors)
    menu.rooms = DungeonRooms(menu.palace, menu.floor, menu.room);
  menu.positions[0][0] = party.x;
  menu.positions[0][1] = party.y;
  menu.positions[1][0] = party.guest_x;
  menu.positions[1][1] = party.guest_y;
  for (int i = 0; i < kInventorySlots; i++)
    menu.slots[i] = *GetCurrentItemButtonPtr(i);
}

static void EquipSelection(void) {
  if (!(menu.inventory & (1u << menu.item)))
    return;
  menu.slots[menu.slot] = menu.item;
  if (coop_role == kSessionRole_Guest) {
    if (++menu.revision == 0)
      menu.revision = 1;
  } else {
    *GetCurrentItemButtonPtr(menu.slot) = menu.item;
    Hud_UpdateEquippedItem();
    Hud_Rebuild();
  }
}

uint16 CoopMenu_FilterInput(uint16 input) {
  if (coop_role == kSessionRole_None)
    return input;
  enum { kA = 0x100, kB = 1, kStart = 8, kSelect = 4, kX = 0x200,
         kUp = 0x10, kDown = 0x20, kLeft = 0x40, kRight = 0x80 };
  uint16 pressed = input & ~menu.previous;
  menu.previous = input;
  menu.consumed &= input;
  if (coop_role == kSessionRole_Host) {
    menu.flags = MenuFlags();
    if (menu.page || (pressed & (kStart | kX | kSelect)))
      RefreshHostMenu();
  }
  uint16 map_button = (menu.flags & kMenuExtraSlots) && menu.slots[1] ? kSelect : kX;
  if (!menu.page) {
    if (!(menu.flags & kMenuCanOpen) || !(pressed & (kStart | map_button)))
      return input & ~menu.consumed;
    menu.page = (pressed & kStart) ? kMenuInventory : kMenuMap;
    menu.slot = 0;
    menu.item = menu.slots[0] < countof(kItemNames) ? menu.slots[0] : 0;
    menu.zoom = menu.pan_x = menu.pan_y = 0;
  } else if (pressed & (kB | kStart | (menu.page == kMenuMap ? map_button : 0))) {
    menu.page = kMenuClosed;
  } else if (menu.page == kMenuInventory) {
    if ((menu.flags & kMenuExtraSlots) && (pressed & (kLeft | kRight))) {
      menu.slot = (menu.slot + ((pressed & kRight) ? 1 : 3)) % kInventorySlots;
      menu.item = menu.slots[menu.slot] < countof(kItemNames) ? menu.slots[menu.slot] : 0;
    }
    if (pressed & (kUp | kDown)) {
      int step = pressed & kDown ? 1 : countof(kItemNames) - 1;
      do {
        menu.item = (menu.item + step) % countof(kItemNames);
      } while (menu.item && !(menu.inventory & (1u << menu.item)));
    }
    if (pressed & kA)
      EquipSelection();
  } else if (!(menu.flags & kMenuIndoors)) {
    if (pressed & kA) {
      menu.zoom ^= 1;
      menu.pan_x = menu.pan_y = 0;
    }
    if (menu.zoom) {
      menu.pan_x = IntMin(IntMax(menu.pan_x + 2 * (!!(input & kRight) - !!(input & kLeft)), -512), 512);
      menu.pan_y = IntMin(IntMax(menu.pan_y + 2 * (!!(input & kDown) - !!(input & kUp)), -512), 512);
    }
  }
  menu.consumed |= input;
  return 0;
}

bool CoopMenu_IsOpen(void) {
  return menu.page != kMenuClosed;
}

typedef struct MenuCanvas {
  uint8 *pixels;
  int pitch, width, height;
} MenuCanvas;

static void Rect(MenuCanvas *c, int x, int y, int w, int h, ScreenPixel color) {
  for (int row = IntMax(y, 0); row < IntMin(y + h, c->height); row++) {
    ScreenPixel *dst = (ScreenPixel *)(c->pixels + row * c->pitch);
    for (int col = IntMax(x, 0); col < IntMin(x + w, c->width); col++)
      dst[col] = color;
  }
}

static void Text(MenuCanvas *c, int x, int y, const char *text, uint32 rgb) {
  ScreenPixel color = PackRGBColor(rgb);
  for (; *text; text++) {
    const LauncherGlyph *glyph = &kLauncherFont[(uint8)*text - kLauncherFontFirst];
    for (int row = 0; row < kLauncherFontHeight; row++)
      for (int col = 0; col < glyph->width; col++)
        if (glyph->rows[row] & (1 << col))
          Rect(c, x + col, y + row, 1, 1, color);
    x += glyph->width + 1;
  }
}

static void DrawInventory(MenuCanvas *c, int left) {
  Text(c, left + 16, 14, "Inventory", 0xf4d68b);
  int nslots = menu.flags & kMenuExtraSlots ? kInventorySlots : 1;
  for (int i = 0; i < nslots; i++) {
    int x = left + 16 + (i & 1) * 116, y = 36 + (i >> 1) * 26;
    Rect(c, x, y, 108, 21, PackRGBColor(i == menu.slot ? 0x36546b : 0x202c40));
    Text(c, x + 5, y + 5, kSlotNames[i], 0xf4d68b);
    uint8 item = menu.slots[i];
    Text(c, x + 16, y + 5, item < countof(kItemNames) ? kItemNames[item] : kItemNames[0], 0xffffff);
  }
  int y = 96;
  for (int i = 0; i < countof(kItemNames); i++) {
    if ((menu.inventory & (1u << i)) && i < menu.item)
      y -= 14;
  }
  for (int i = 0; i < countof(kItemNames); i++) {
    if (!(menu.inventory & (1u << i)))
      continue;
    if (y >= 82 && y <= c->height - 44) {
      if (i == menu.item)
        Rect(c, left + 16, y, 224, 14, PackRGBColor(0x36546b));
      Text(c, left + 22, y + 1, kItemNames[i], 0xffffff);
    }
    y += 14;
  }
  Text(c, left + 16, c->height - 22,
       nslots > 1 ? "Left/Right Slot   A Equip   B Close" : "Up/Down Item   A Equip   B Close", 0xf4d68b);
}

static ScreenPixel MapColor(uint16 value) {
#ifdef PSP
  return value | 0x8000;
#else
  return PackRGBColor((value & 31) * 255 / 31 << 16 |
                      ((value >> 5) & 31) * 255 / 31 << 8 |
                      ((value >> 10) & 31) * 255 / 31);
#endif
}

static int OverworldMapCoordinate(uint16 position, bool dark) {
  return dark ? 128 + (position >> 4) : position >> 3;
}

static void DrawOverworldMap(MenuCanvas *c, int left) {
  bool dark = (menu.room & 0x40) != 0;
  const uint16 *palette = kOverworldMapPaletteData + (dark ? 128 : 0);
  int local = coop_role == kSessionRole_Guest;
  int px = OverworldMapCoordinate(menu.positions[local][0], dark);
  int py = OverworldMapCoordinate(menu.positions[local][1], dark);
  int scale = menu.zoom ? 1 : 3;
  int start_x = menu.zoom ? px + menu.pan_x - 128 : 256 - 128 * scale;
  int start_y = menu.zoom ? py + menu.pan_y - (c->height - 46) / 2 : 256 - (c->height - 46) * scale / 2;
  for (int y = 22; y < c->height - 24; y++) {
    ScreenPixel *dst = (ScreenPixel *)(c->pixels + y * c->pitch) + left;
    int my = start_y + (y - 22) * scale;
    for (int x = 0; x < 256; x++) {
      int mx = start_x + x * scale;
      unsigned tile = 0xef;
      if (dark) {
        if ((unsigned)(mx - 128) < 256 && (unsigned)(my - 128) < 256)
          tile = kDarkOverworldTilemap[((my - 128) >> 3) * 32 + ((mx - 128) >> 3)];
      } else if ((unsigned)mx < 512 && (unsigned)my < 512) {
        int tx = mx >> 3, ty = my >> 3;
        int quadrant = (tx >> 5) + (ty >> 5) * 2;
        tile = kLightOverworldTilemap[quadrant * 1024 + (ty & 31) * 32 + (tx & 31)];
      }
      uint8 color = kOverworldMapGfx[tile * 64 + (my & 7) * 8 + (mx & 7)];
      dst[x] = MapColor(palette[color & 0x7f]);
    }
  }
  for (int i = 0; i < 2; i++) {
    if (i && !coop_guest_active)
      break;
    int x = (OverworldMapCoordinate(menu.positions[i][0], dark) - start_x) / scale;
    int y = (OverworldMapCoordinate(menu.positions[i][1], dark) - start_y) / scale + 22;
    if ((unsigned)x < 256 && y >= 22 && y < c->height - 24)
      Rect(c, left + x - 2, y - 2, 5, 5, PackRGBColor(i ? 0x62ffff : 0x92ff80));
  }
  Text(c, left + 16, 6, dark ? "Dark World" : "Light World", 0xf4d68b);
  Text(c, left + 16, c->height - 18,
       menu.zoom ? "D-Pad Pan   A Zoom Out   B Close" : "A Zoom In   B Close", 0xf4d68b);
}

static void DrawDungeonMap(MenuCanvas *c, int left) {
  char title[32];
  snprintf(title, sizeof(title), "Dungeon map   Floor %d", menu.floor);
  Text(c, left + 16, 14, title, 0xf4d68b);
  const uint8 *rooms = DungeonMap_GetFloorRooms(menu.palace, menu.floor);
  for (int i = 0; rooms && i < 25; i++) {
    if (!(menu.rooms & (1u << i)))
      continue;
    int x = left + 61 + i % 5 * 27, y = 38 + i / 5 * 27;
    Rect(c, x, y, 24, 24, PackRGBColor(rooms[i] == menu.room ? 0x92ff80 : 0x36546b));
  }
  Text(c, left + 16, c->height - 22, "B Close", 0xf4d68b);
}

void CoopMenu_Draw(uint8 *pixels, int pitch, int width, int height) {
  MenuCanvas canvas = { pixels, pitch, width, height };
  int left = (width - 256) / 2;
  Rect(&canvas, 0, 0, width, height, PackRGBColor(0x101725));
  if (menu.page == kMenuInventory)
    DrawInventory(&canvas, left);
  else if (menu.flags & kMenuIndoors)
    DrawDungeonMap(&canvas, left);
  else
    DrawOverworldMap(&canvas, left);
}

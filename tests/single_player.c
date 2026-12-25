#include "src/launcher.h"
#include <SDL.h>
#include <assert.h>
#include "src/zelda_rtl.h"
#include "src/variables.h"
#include "src/assets.h"
#include "src/dungeon.h"
#include "src/load_gfx.h"
#include "src/overworld.h"

// Exercise the normal startup path immediately after selecting Single Player.
LauncherOutcome __wrap_Launcher_Run(const LauncherConfig *config) {
  return (LauncherOutcome){.start_game = true, .role = kSessionRole_None};
}

// These paths read 16-bit values from byte-addressed streams. On PSP those
// reads fault when the address is odd, so UBSan alignment checking must pass.
static void ExerciseUnalignedAccessPaths(void) {
  {
    static uint8 src[1600];
    static uint16 vram[0x800];
    Do3To4High(vram, src + 1);
    Do3To4Low(vram, src + 1);
  }

  {
    dung_toggle_floor_pos[0] = 1;
    dung_num_toggle_floor = 2;
    dung_num_toggle_palace = 0;
    dung_bg2_attr_table[1] = 0x80;
    dung_bg2_attr_table[2] = 0x01;
    Dungeon_LoadSingleDoorTileAttribute();
  }

  {
    // Chest records are 3 bytes each, so every other record is at an odd
    // byte offset. Find one whose room has no earlier record.
    const uint8 *cd = kDungeonRoomChests;
    int chosen = -1;
    for (int i = 0; i + 2 < (int)kDungeonRoomChests_SIZE; i += 3) {
      if ((i & 1) == 0)
        continue;
      uint16 rec = WORD(cd[i]);
      if ((rec & 0x8000) || cd[i + 2] == 0xff)
        continue;
      bool seen_earlier = false;
      for (int j = 0; j < i; j += 3) {
        if ((WORD(cd[j]) & 0x7fff) == (rec & 0x7fff))
          seen_earlier = true;
      }
      if (!seen_earlier) {
        chosen = i;
        break;
      }
    }
    assert(chosen >= 0);
    dungeon_room_index = WORD(cd[chosen]) & 0x7fff;
    dung_chest_locations[0] = 0x100;
    vram_upload_offset = 0;
    int chest_position = -1;
    uint8 item = OpenChestForItem(0x58, &chest_position);
    assert(item != 0xff);
    assert(chest_position != -1);
  }

  {
    // Dungeon secret tables are also 3-byte records.
    const uint8 *sec = kDungeonSecrets;
    uint32 size = kDungeonSecrets_SIZE;
    int chosen_room = -1;
    for (int r = 0; r * 2 + 1 < (int)size && r < 320; r++) {
      uint32 voff = WORD(sec[r * 2]);
      if (voff + 2 > size)
        continue;
      bool has_odd = (voff & 1) != 0, terminated = false;
      for (uint32 i = 0; i + 2 <= size - voff && i < 300; i += 3) {
        if (i & 1)
          has_odd = true;
        if (WORD(sec[voff + i]) == 0xffff) {
          terminated = true;
          break;
        }
      }
      if (has_odd && terminated) {
        chosen_room = r;
        break;
      }
    }
    assert(chosen_room >= 0);
    dungeon_room_index = chosen_room;
    RevealPotItem(0, 0xffff);  // walks the list, then stops at the terminator
  }

  {
    // Overworld secrets use the same packed 3-byte layout.
    const uint8 *sec = kOverworldSecrets;
    uint32 size = kOverworldSecrets_SIZE;
    int chosen_screen = -1;
    for (int s = 0; s * 2 + 1 < (int)kOverworldSecrets_Offs_SIZE && s < 0x80; s++) {
      uint32 voff = kOverworldSecrets_Offs[s];
      if (voff + 2 > size)
        continue;
      bool has_odd = (voff & 1) != 0, terminated = false;
      for (uint32 i = 0; i + 2 <= size - voff && i < 300; i += 3) {
        if (i & 1)
          has_odd = true;
        if (WORD(sec[voff + i]) == 0xffff) {
          terminated = true;
          break;
        }
      }
      if (has_odd && terminated) {
        chosen_screen = s;
        break;
      }
    }
    assert(chosen_screen >= 0);
    overworld_screen_index = chosen_screen;
    assert(Overworld_RevealSecret(0xffff) == 0);
  }
}

bool __real_ZeldaRunFrame(int input);
bool __wrap_ZeldaRunFrame(int input) {
  static int frames;
  bool reload = getenv("RELOAD_SAVE") != NULL;
  // Press Start through the title, select slot one, then enter a name on a fresh run.
  if (frames >= 600 && main_module_index == 0 && frames % 20 == 0)
    input = 8;
  if (frames == 850) {
    assert(main_module_index == 1 && submodule_index == 5);
    assert(selectfile_arr1[0] == reload);
    input = 8;
  }
  if (!reload && frames == 950) {
    assert(main_module_index == 4);
    input = 1;
  }
  if (!reload && frames == 990)
    input = 8;

  bool result = __real_ZeldaRunFrame(input);
  if (++frames == 1100) {
    if (reload) {
      assert(main_module_index == 14);  // Opening dialogue in the starting room.
      puts("Loaded saved game");
    } else {
      assert(main_module_index == 1 && selectfile_arr1[0] == 1);
      puts("Created save in slot one");
    }
    ExerciseUnalignedAccessPaths();
    SDL_Event quit = {.type = SDL_QUIT};
    SDL_PushEvent(&quit);
  }
  return result;
}

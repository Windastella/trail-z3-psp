#include "src/launcher.h"
#include <SDL.h>
#include <assert.h>
#include "src/zelda_rtl.h"
#include "src/variables.h"

// Exercise the normal startup path immediately after selecting Single Player.
LauncherOutcome __wrap_Launcher_Run(const LauncherConfig *config) {
  return (LauncherOutcome){.start_game = true, .role = kSessionRole_None};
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
    SDL_Event quit = {.type = SDL_QUIT};
    SDL_PushEvent(&quit);
  }
  return result;
}

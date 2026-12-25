#include "src/launcher.h"
#include <SDL.h>

// Exercise the normal startup path immediately after selecting Single Player.
LauncherOutcome __wrap_Launcher_Run(const LauncherConfig *config) {
  return (LauncherOutcome){.start_game = true, .role = kSessionRole_None};
}

bool __real_ZeldaRunFrame(int input);
bool __wrap_ZeldaRunFrame(int input) {
  static int frames;
  bool result = __real_ZeldaRunFrame(input);
  if (++frames == 600) {
    SDL_Event quit = {.type = SDL_QUIT};
    SDL_PushEvent(&quit);
    puts("Single Player reached 600 frames");
  }
  return result;
}

#ifndef ZELDA3_LAUNCHER_H_
#define ZELDA3_LAUNCHER_H_

#include "types.h"
#include "session.h"
#include "util.h"

typedef struct LauncherOptions {
  bool show_fps;
  bool show_fps_title;
  uint8 weather_effects;
  uint8 button_layout;
  uint8 tile_renderer;
} LauncherOptions;

typedef struct LauncherConfig {
  SDL_Window *window;
  const struct RendererFuncs *renderer;
  int width;
  int height;
  LauncherOptions options;
} LauncherConfig;

typedef struct LauncherOutcome {
  bool start_game;
  bool quit;
  SessionRole role;
  char peer_name[kSessionMaxName];
  LauncherOptions options;
} LauncherOutcome;

LauncherOutcome Launcher_Run(const LauncherConfig *config);

#endif  // ZELDA3_LAUNCHER_H_

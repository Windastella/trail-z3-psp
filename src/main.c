#include "coop.h"
#include "coop_menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <SDL.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "snes/ppu.h"

#include "types.h"
#include "features.h"
#include "variables.h"

#include "zelda_rtl.h"
#include "zelda_cpu_infra.h"

#include "config.h"
#include "assets.h"
#include "asset_file.h"
#include "load_gfx.h"
#include "util.h"
#include "digit_font.h"
#include "audio.h"
#include "launcher.h"
#include "platform/psp/psp_platform.h"

static bool g_run_without_emu = 0;

// Forwards
static bool LoadRom(const char *filename);
static void LoadLinkGraphics();
static void RenderNumber(uint8 *dst, size_t pitch, int n, bool big);
static void HandleInput(int keyCode, int modCode, bool pressed);
static void HandleCommand(uint32 j, bool pressed);
static int RemapSdlButton(int button);
static void HandleGamepadInput(int button, bool pressed);
static void HandleGamepadAxisInput(int gamepad_id, int axis, int value);
static void OpenOneGamepad(int i);
static void HandleVolumeAdjustment(int volume_adjustment);
static void LoadAssets();
#ifndef PSP
static void SwitchDirectory();
#endif
#ifdef PSP
static int RemapPspButton(int button);
#endif

enum {
  kDefaultFullscreen = 0,
  kMaxWindowScale = 10,
  kDefaultFreq = 44100,
  kDefaultChannels = 2,
  kDefaultSamples = 2048,
};

static const char kWindowTitle[] = "TRAIL";
static uint32 g_win_flags = SDL_WINDOW_RESIZABLE;
static SDL_Window *g_window;

static uint8 g_paused, g_turbo, g_replay_turbo = true, g_cursor = true;
static uint8 g_current_window_scale;
static uint8 g_gamepad_buttons;
static int g_input1_state;
static bool g_display_perf;
static int g_curr_fps;
static int g_ppu_render_flags = 0;
static int g_snes_width, g_snes_height;
static int g_sdl_audio_mixer_volume = SDL_MIX_MAXVOLUME;
static struct RendererFuncs g_renderer_funcs;
static uint32 g_gamepad_modifiers;
static uint16 g_gamepad_last_cmd[kGamepadBtn_Count];

void NORETURN Die(const char *error) {
  fprintf(stderr, "Error: %s\n", error);
#ifdef PSP
  PspPlatform_ShowError(error);
#endif
  exit(1);
}

void ChangeWindowScale(int scale_step) {
  if ((SDL_GetWindowFlags(g_window) & (SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED)) != 0)
    return;
  int screen = SDL_GetWindowDisplayIndex(g_window);
  if (screen < 0) screen = 0;
  int max_scale = kMaxWindowScale;
  SDL_Rect bounds;
  int bt = -1, bl, bb, br;
  if (SDL_GetDisplayUsableBounds(screen, &bounds) == 0) {
    if (SDL_GetWindowBordersSize(g_window, &bt, &bl, &bb, &br) != 0) {
      bl = br = bb = 1;
      bt = 31;
    }
    // Allow a scale level slightly above the max that fits on screen
    int mw = (bounds.w - bl - br + g_snes_width / 4) / g_snes_width;
    int mh = (bounds.h - bt - bb + g_snes_height / 4) / g_snes_height;
    max_scale = IntMin(mw, mh);
  }
  int new_scale = IntMax(IntMin(g_current_window_scale + scale_step, max_scale), 1);
  g_current_window_scale = new_scale;
  int w = new_scale * g_snes_width;
  int h = new_scale * g_snes_height;

  //SDL_RenderSetLogicalSize(g_renderer, w, h);
  SDL_SetWindowSize(g_window, w, h);
  if (bt >= 0) {
    // Center the window on top of the mouse
    int mx, my;
    SDL_GetGlobalMouseState(&mx, &my);
    int wx = IntMax(IntMin(mx - w / 2, bounds.x + bounds.w - bl - br - w), bounds.x + bl);
    int wy = IntMax(IntMin(my - h / 2, bounds.y + bounds.h - bt - bb - h), bounds.y + bt);
    SDL_SetWindowPosition(g_window, wx, wy);
  } else {
    SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
  }
}

#define RESIZE_BORDER 20
static SDL_HitTestResult HitTestCallback(SDL_Window *win, const SDL_Point *pt, void *data) {
  uint32 flags = SDL_GetWindowFlags(win);
  if ((flags & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0 || (flags & SDL_WINDOW_FULLSCREEN) != 0)
    return SDL_HITTEST_NORMAL;

  if ((SDL_GetModState() & KMOD_CTRL) != 0)
    return SDL_HITTEST_DRAGGABLE;

  int w, h;
  SDL_GetWindowSize(win, &w, &h);

  if (pt->y < RESIZE_BORDER) {
    return (pt->x < RESIZE_BORDER) ? SDL_HITTEST_RESIZE_TOPLEFT :
           (pt->x >= w - RESIZE_BORDER) ? SDL_HITTEST_RESIZE_TOPRIGHT : SDL_HITTEST_RESIZE_TOP;
  } else if (pt->y >= h - RESIZE_BORDER) {
    return (pt->x < RESIZE_BORDER) ? SDL_HITTEST_RESIZE_BOTTOMLEFT :
           (pt->x >= w - RESIZE_BORDER) ? SDL_HITTEST_RESIZE_BOTTOMRIGHT : SDL_HITTEST_RESIZE_BOTTOM;
  } else {
    if (pt->x < RESIZE_BORDER) {
      return SDL_HITTEST_RESIZE_LEFT;
    } else if (pt->x >= w - RESIZE_BORDER) {
      return SDL_HITTEST_RESIZE_RIGHT;
    }
  }
  return SDL_HITTEST_NORMAL;
}

static void DrawPpuFrameWithPerf() {
  bool menu_open = CoopMenu_IsOpen();
  if (menu_open)
    ZeldaDrawPpuFrameWithCallback(NULL, 0, g_ppu_render_flags, NULL, NULL);
  if (menu_open
#ifdef PSP
      && g_config.tile_renderer == kTileRenderer_Sdl
#endif
  ) {
    uint8 *pixels = NULL;
    int pitch = 0;
    g_renderer_funcs.BeginDraw(g_snes_width, g_snes_height, &pixels, &pitch);
    if (pixels) {
      CoopMenu_Draw(pixels, pitch, g_snes_width, g_snes_height);
      g_renderer_funcs.EndDraw();
    }
    return;
  }
#ifdef PSP
  if (g_config.tile_renderer != kTileRenderer_Sdl) {
    // Native PSP rendering: tile/sprite data goes straight to the GE backbuffer.
    // Complex scanline spans are composited in bounded software strips.
    PspRenderer_RenderFrame(g_snes_width, g_snes_height, g_ppu_render_flags,
                            coop_role != 0, g_display_perf ? g_curr_fps : -1);
  } else {
    int render_scale = PpuGetCurrentRenderScale(g_zenv.ppu, g_ppu_render_flags);
    uint8 *pixel_buffer = 0;
    int pitch = 0;
    g_renderer_funcs.BeginDraw(g_snes_width * render_scale,
                               g_snes_height * render_scale,
                               &pixel_buffer, &pitch);
    ZeldaDrawPpuFrame(pixel_buffer, pitch, g_ppu_render_flags);
    if (coop_role)
      Coop_DrawMarkers(pixel_buffer, pitch, g_snes_width, g_snes_height);
    if (g_display_perf)
      RenderNumber(pixel_buffer + pitch * render_scale, pitch, g_curr_fps, render_scale == 4);
    g_renderer_funcs.EndDraw();
  }
#else
  int render_scale = PpuGetCurrentRenderScale(g_zenv.ppu, g_ppu_render_flags);
  uint8 *pixel_buffer = 0;
  int pitch = 0;

  g_renderer_funcs.BeginDraw(g_snes_width * render_scale,
                             g_snes_height * render_scale,
                             &pixel_buffer, &pitch);
  ZeldaDrawPpuFrame(pixel_buffer, pitch, g_ppu_render_flags);
  if (coop_role)
    Coop_DrawMarkers(pixel_buffer, pitch, g_snes_width, g_snes_height);
  if (g_display_perf)
    RenderNumber(pixel_buffer + pitch * render_scale, pitch, g_curr_fps, render_scale == 4);
  g_renderer_funcs.EndDraw();
#endif

  // Count complete presentations, including simulation, audio waits and vsync.
  if (g_display_perf || g_config.display_perf_title) {
    static uint32 start, frames;
    uint32 now = SDL_GetTicks();
    uint32 elapsed = now - start;
    if (!start || elapsed > 2000) {
      start = now;
      frames = 0;
    } else if (elapsed >= 1000) {
      g_curr_fps = ((frames + 1) * 1000 + elapsed / 2) / elapsed;
      frames = 0;
      start = now;
    } else {
      frames++;
    }
  }
}

static SDL_mutex *g_audio_mutex;
static uint8 *g_audiobuffer, *g_audiobuffer_cur, *g_audiobuffer_end;
static int g_frames_per_block;
static uint8 g_audio_channels;

static void SDLCALL AudioCallback(void *userdata, Uint8 *stream, int len) {
  if (SDL_LockMutex(g_audio_mutex)) Die("Mutex lock failed!");
  while (len != 0) {
    if (g_audiobuffer_end - g_audiobuffer_cur == 0) {
      ZeldaRenderAudio((int16*)g_audiobuffer, g_frames_per_block, g_audio_channels);
      g_audiobuffer_cur = g_audiobuffer;
      g_audiobuffer_end = g_audiobuffer + g_frames_per_block * g_audio_channels * sizeof(int16);
    }
    int n = IntMin(len, g_audiobuffer_end - g_audiobuffer_cur);
    if (g_sdl_audio_mixer_volume == SDL_MIX_MAXVOLUME) {
      memcpy(stream, g_audiobuffer_cur, n);
    } else {
      SDL_memset(stream, 0, n);
      SDL_MixAudioFormat(stream, g_audiobuffer_cur, AUDIO_S16, n, g_sdl_audio_mixer_volume);
    }
    g_audiobuffer_cur += n;
    stream += n;
    len -= n;
  }

  ZeldaDiscardUnusedAudioFrames();
  SDL_UnlockMutex(g_audio_mutex);
}

// State for sdl renderer
static SDL_Renderer *g_renderer;
static SDL_Texture *g_texture;
static SDL_Rect g_sdl_renderer_rect;

static bool SdlRenderer_Init(SDL_Window *window) {

  if (g_config.shader)
    fprintf(stderr, "Warning: Shaders are supported only with the OpenGL backend\n");

  SDL_Renderer *renderer = SDL_CreateRenderer(g_window, -1,
                                              g_config.output_method == kOutputMethod_SDLSoftware ? SDL_RENDERER_SOFTWARE :
                                              SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (renderer == NULL) {
    printf("Failed to create renderer: %s\n", SDL_GetError());
    return false;
  }
  SDL_RendererInfo renderer_info;
  SDL_GetRendererInfo(renderer, &renderer_info);
  if (kDebugFlag) {
    printf("Supported texture formats:");
    for (int i = 0; i < renderer_info.num_texture_formats; i++)
      printf(" %s", SDL_GetPixelFormatName(renderer_info.texture_formats[i]));
    printf("\n");
  }
  g_renderer = renderer;
#ifndef PSP
  if (!g_config.ignore_aspect_ratio)
    SDL_RenderSetLogicalSize(renderer, g_snes_width, g_snes_height);
#endif
  if (g_config.linear_filtering)
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "best");

  int tex_mult = (g_ppu_render_flags & kPpuRenderFlags_4x4Mode7) ? 4 : 1;
#ifdef PSP
  // The PSP renderer only supports BGR565/ABGR1555/ABGR4444/ABGR8888 textures.
  // ABGR1555 matches the PPU's native 5-bit channels and halves bandwidth.
  Uint32 texture_format = SDL_PIXELFORMAT_ABGR1555;
#else
  Uint32 texture_format = SDL_PIXELFORMAT_ARGB8888;
#endif
  g_texture = SDL_CreateTexture(renderer, texture_format, SDL_TEXTUREACCESS_STREAMING,
                                g_snes_width * tex_mult, g_snes_height * tex_mult);
  if (g_texture == NULL) {
    printf("Failed to create texture: %s\n", SDL_GetError());
    return false;
  }
  return true;
}

static void SdlRenderer_Destroy() {
  SDL_DestroyTexture(g_texture);
  SDL_DestroyRenderer(g_renderer);
}

static void SdlRenderer_BeginDraw(int width, int height, uint8 **pixels, int *pitch) {
  g_sdl_renderer_rect.w = width;
  g_sdl_renderer_rect.h = height;
  if (SDL_LockTexture(g_texture, &g_sdl_renderer_rect, (void **)pixels, pitch) != 0) {
    printf("Failed to lock texture: %s\n", SDL_GetError());
    return;
  }
  // Renderers write ScreenPixel words; MIPS faults on unaligned accesses.
  assert(*pixels != NULL && ((uintptr_t)*pixels & (kScreenPixelBytes - 1)) == 0 &&
         (*pitch & (kScreenPixelBytes - 1)) == 0);
}

static void SdlRenderer_EndDraw() {

//  uint64 before = SDL_GetPerformanceCounter();
  SDL_UnlockTexture(g_texture);
//  uint64 after = SDL_GetPerformanceCounter();
//  float v = (double)(after - before) / SDL_GetPerformanceFrequency();
//  printf("%f ms\n", v * 1000);
  SDL_RenderClear(g_renderer);
#ifdef PSP
  // The PSP backend ignores the viewport offset used by SDL logical scaling.
  SDL_Rect dst = {0, 0, 480, 272};
  if (!g_config.ignore_aspect_ratio) {
    // Integer-scale to fit the panel, then center the image. For the PSP
    // widescreen viewport (424x240) this is an exact 1:1 copy.
    int scale = IntMin(480 / g_snes_width, 272 / g_snes_height);
    if (scale < 1)
      scale = 1;
    dst.w = g_snes_width * scale;
    dst.h = g_snes_height * scale;
    dst.x = (480 - dst.w) / 2;
    dst.y = (272 - dst.h) / 2;
  }
  SDL_RenderCopy(g_renderer, g_texture, &g_sdl_renderer_rect, &dst);
#else
  SDL_RenderCopy(g_renderer, g_texture, &g_sdl_renderer_rect, NULL);
#endif
  SDL_RenderPresent(g_renderer); // vsyncs to 60 FPS?
}

static const struct RendererFuncs kSdlRendererFuncs  = {
  &SdlRenderer_Init,
  &SdlRenderer_Destroy,
  &SdlRenderer_BeginDraw,
  &SdlRenderer_EndDraw,
};

#ifndef PSP
void OpenGLRenderer_Create(struct RendererFuncs *funcs, bool use_opengl_es);

#undef main
#endif
int main(int argc, char** argv) {
  const char *config_file = NULL;
#ifdef PSP
  // SDL2main passes the EBOOT boot path in argv[0]. Switch to that directory so
  // the assets, config, and saves installed next to the EBOOT are found.
  PspPlatform_Init(argc > 0 ? argv[0] : NULL);
  argc--, argv++;
#else
  argc--, argv++;
  if (argc >= 2 && strcmp(argv[0], "--config") == 0) {
    config_file = argv[1];
    argc -= 2, argv += 2;
  } else {
    SwitchDirectory();
  }
#endif
  PspPlatform_Log("Reading configuration");
  ParseConfigFile(config_file);
#ifdef PSP
  // The PSP has a fixed 480x272 display and no desktop OpenGL. The enhanced
  // 4x4 mode7 renderer needs a 1024-wide texture, which exceeds the PSP
  // renderer's 512x512 texture limit.
  g_config.output_method = kOutputMethod_SDL;
  g_config.enhanced_mode7 = false;
  // Native PSP presentation waits for vblank.
  g_config.disable_frame_delay = true;
  // PSP cannot afford the legacy per-pixel renderer; always use the row renderer.
  g_config.new_renderer = true;
  // Restore the SNES 32-sprite/34-sliver scanline limits. Removing them is a
  // PC-only enhancement that multiplies software-render cost on busy lines.
  g_config.no_sprite_limits = false;
  // Center a 424×240 viewport on the PSP panel at 1:1 integer scale.
  g_config.extended_aspect_ratio = 84;
  g_config.extend_y = true;
  g_config.ignore_aspect_ratio = false;
  g_config.features0 |= kFeatures0_ExtendScreen64 | kFeatures0_WidescreenVisualFixes;
#endif
  g_snes_width = g_config.extended_aspect_ratio * 2 + 256;
  g_snes_height = g_config.extend_y ? 240 : 224;

  // Delay actually setting those features in ram until any snapshots finish playing.
  g_wanted_zelda_features = g_config.features0;

  g_ppu_render_flags = g_config.new_renderer * kPpuRenderFlags_NewRenderer |
                       g_config.enhanced_mode7 * kPpuRenderFlags_4x4Mode7 |
                       g_config.extend_y * kPpuRenderFlags_Height240 |
                       g_config.no_sprite_limits * kPpuRenderFlags_NoSpriteLimits;
  g_display_perf = g_config.display_perf;

  if (g_config.fullscreen == 1)
    g_win_flags ^= SDL_WINDOW_FULLSCREEN_DESKTOP;
  else if (g_config.fullscreen == 2)
    g_win_flags ^= SDL_WINDOW_FULLSCREEN;

  // Window scale (1=100%, 2=200%, 3=300%, etc.)
  g_current_window_scale = (g_config.window_scale == 0) ? 2 : IntMin(g_config.window_scale, kMaxWindowScale);

  // audio_freq: Use common sampling rates (see user config file. values higher than 48000 are not supported.)
  if (g_config.audio_freq < 11025 || g_config.audio_freq > 48000)
    g_config.audio_freq = kDefaultFreq;

  // Currently, the SPC/DSP implementation only supports up to stereo.
  if (g_config.audio_channels < 1 || g_config.audio_channels > 2)
    g_config.audio_channels = kDefaultChannels;

  // audio_samples: power of 2
  if (g_config.audio_samples <= 0 || ((g_config.audio_samples & (g_config.audio_samples - 1)) != 0))
    g_config.audio_samples = kDefaultSamples;

  PspPlatform_Log("Initializing SDL");
  // set up SDL
#ifdef PSP
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) != 0) {
#else
  if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
#endif
    PspPlatform_Log("Failed to init SDL: %s", SDL_GetError());
    printf("Failed to init SDL: %s\n", SDL_GetError());
    return 1;
  }

  bool custom_size  = g_config.window_width != 0 && g_config.window_height != 0;
  int window_width  = custom_size ? g_config.window_width  : g_current_window_scale * g_snes_width;
  int window_height = custom_size ? g_config.window_height : g_current_window_scale * g_snes_height;

#ifdef PSP
  // The PSP display is always 480x272; SDL scales the logical frame into it.
  (void)custom_size;
  window_width = 480;
  window_height = 272;
  g_renderer_funcs = kSdlRendererFuncs;
#else
  if (g_config.output_method == kOutputMethod_OpenGL ||
      g_config.output_method == kOutputMethod_OpenGL_ES) {
    g_win_flags |= SDL_WINDOW_OPENGL;
    OpenGLRenderer_Create(&g_renderer_funcs, (g_config.output_method == kOutputMethod_OpenGL_ES));
  } else {
    g_renderer_funcs = kSdlRendererFuncs;
  }
#endif

  SDL_Window* window = SDL_CreateWindow(kWindowTitle, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, window_width, window_height, g_win_flags);
  if(window == NULL) {
    PspPlatform_Log("Failed to create window: %s", SDL_GetError());
    printf("Failed to create window: %s\n", SDL_GetError());
    return 1;
  }
  g_window = window;
  SDL_SetWindowHitTest(window, HitTestCallback, NULL);

  if (!g_renderer_funcs.Initialize(window)) {
    PspPlatform_Log("Renderer initialization failed: %s", SDL_GetError());
    return 1;
  }

#ifdef PSP
  if (SDL_NumJoysticks() > 0) {
    SDL_Joystick *psp_joystick = SDL_JoystickOpen(0);
    if (psp_joystick)
      SDL_JoystickEventState(SDL_ENABLE);
    else
      fprintf(stderr, "Failed to open PSP controller: %s\n", SDL_GetError());
  }
#else
  for (int i = 0; i < SDL_NumJoysticks(); i++)
    OpenOneGamepad(i);
#endif

  LauncherConfig launcher_config;
  memset(&launcher_config, 0, sizeof(launcher_config));
  launcher_config.window = window;
  launcher_config.renderer = &g_renderer_funcs;
  launcher_config.width = g_snes_width;
  launcher_config.height = g_snes_height;
  launcher_config.options.show_fps = g_config.display_perf;
  launcher_config.options.show_fps_title = g_config.display_perf_title;
  launcher_config.options.weather_effects = g_config.weather_effects;
  launcher_config.options.button_layout = g_config.button_layout;
  launcher_config.options.tile_renderer = g_config.tile_renderer;

  const bool original_autosave = g_config.autosave;
  const bool original_enable_msu = g_config.enable_msu;
  const char *original_language = g_config.language;
  bool engine_initialized = false;
#ifdef PSP
  bool using_psp_renderer = false;
#endif
  SDL_AudioDeviceID device = 0;
  SDL_AudioSpec want = { 0 }, have;

  for (;;) {
    launcher_config.options.show_fps = g_config.display_perf;
    launcher_config.options.show_fps_title = g_config.display_perf_title;
    launcher_config.options.weather_effects = g_config.weather_effects;
    launcher_config.options.button_layout = g_config.button_layout;
    launcher_config.options.tile_renderer = g_config.tile_renderer;
    PspPlatform_Log("Opening launcher");
    LauncherOutcome launched = Launcher_Run(&launcher_config);
    PspPlatform_Log("Launcher: %s", !launched.start_game ? "Quit" :
                    launched.role == kSessionRole_Host ? "Host" :
                    launched.role == kSessionRole_Guest ? "Guest" : "Single Player");
    g_display_perf = launched.options.show_fps;
    g_config.display_perf = launched.options.show_fps;
    g_config.display_perf_title = launched.options.show_fps_title;
    g_config.weather_effects = launched.options.weather_effects;
    g_config.button_layout = launched.options.button_layout;
    g_config.tile_renderer = launched.options.tile_renderer;
    if (!launched.start_game)
      break;

    g_config.autosave = original_autosave;
    g_config.enable_msu = original_enable_msu;
    g_config.language = original_language;
    g_wanted_zelda_features = g_config.features0;
    g_ppu_render_flags = g_config.new_renderer * kPpuRenderFlags_NewRenderer |
                         g_config.enhanced_mode7 * kPpuRenderFlags_4x4Mode7 |
                         g_config.extend_y * kPpuRenderFlags_Height240 |
                         g_config.no_sprite_limits * kPpuRenderFlags_NoSpriteLimits;
    if (launched.role != kSessionRole_None) {
      g_config.autosave = false;
      g_config.enable_msu = false;
      g_config.language = NULL;
#ifdef PSP
      // Keep the SNES scanline sprite limits (see the PSP config override above).
      g_ppu_render_flags = kPpuRenderFlags_NewRenderer |
                           (g_config.extend_y ? kPpuRenderFlags_Height240 : 0);
#else
      g_ppu_render_flags = kPpuRenderFlags_NewRenderer | kPpuRenderFlags_NoSpriteLimits |
                           (g_config.extend_y ? kPpuRenderFlags_Height240 : 0);
#endif
      fprintf(stderr, "Starting game as %s with %s\n",
              launched.role == kSessionRole_Host ? "host" : "guest",
              launched.peer_name[0] ? launched.peer_name : "peer");
    }

    if (!engine_initialized) {
      PspPlatform_Log("Loading assets");
      LoadAssets();
      PspPlatform_Log("Loading player graphics");
      LoadLinkGraphics();
      PspPlatform_Log("Initializing game engine");
      ZeldaInitialize();
      PspPlatform_Log("Setting up music and language");
      g_audio_mutex = SDL_CreateMutex();
      if (!g_audio_mutex)
        Die("No mutex");
      if (g_config.enable_audio) {
        want.freq = g_config.audio_freq;
        want.format = AUDIO_S16;
        want.channels = g_config.audio_channels;
        want.samples = g_config.audio_samples;
        want.callback = &AudioCallback;
        PspPlatform_Log("Opening audio device");
        device = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (device == 0) {
          PspPlatform_Log("Failed to open audio device: %s", SDL_GetError());
          printf("Failed to open audio device: %s\n", SDL_GetError());
          return 1;
        }
        PspPlatform_Log("Audio ready: %d Hz, %u channels, %u samples", have.freq, have.channels, have.samples);
        g_audio_channels = have.channels;
        g_frames_per_block = (534 * have.freq) / 32000;
        g_audiobuffer = malloc(g_frames_per_block * have.channels * sizeof(int16));
      }
      if (argc >= 1 && !g_run_without_emu)
        LoadRom(argv[0]);
      PspPlatform_Log("Preparing saves");
      struct stat save_dir;
      if (stat("saves", &save_dir) != 0)
        mkdir("saves", 0755);
      engine_initialized = true;
    } else {
      ZeldaReset(true);
    }
    g_zenv.ppu->extraLeftRight = UintMin(g_config.extended_aspect_ratio, kPpuExtraLeftRight);
    ZeldaEnableMsu(g_config.enable_msu);
    ZeldaSetLanguage(g_config.language);

    if (launched.role != kSessionRole_Guest)
      ZeldaReadSram();
    PspPlatform_Log("Starting session");
    if (!Coop_Start(launched.role)) {
      Coop_Stop();
      if (launched.role == kSessionRole_Guest) {
        if (device)
          SDL_PauseAudioDevice(device, 1);
        continue;
      }
      Die("Co-op startup failed. Check both devices and reconnect.");
    }

#ifdef PSP
    if (g_config.tile_renderer == kTileRenderer_Sdl) {
      PspPlatform_Log("Using SDL tile renderer");
    } else {
      // The launcher uses SDL. Release its GU resources before taking over the display.
      g_renderer_funcs.Destroy();
      g_renderer_funcs = kPspRendererFuncs;
      g_renderer_funcs.Initialize(window);
      using_psp_renderer = true;
      PspPlatform_Log("Using PSP GU tile renderer");
    }
#endif

    bool running = true;
    bool guest_disconnect = false;
    SDL_Event event;
    uint32 lastTick = SDL_GetTicks();
    uint32 curTick = 0;
    uint32 frameCtr = 0;
#ifdef PSP
    uint32 coop_frames = 0, coop_net_ms = 0, coop_sim_ms = 0, coop_draw_ms = 0;
    uint32 coop_max_net_ms = 0;
#endif
    bool audiopaused = true;
    g_paused = 0;
    g_turbo = 0;
    if (g_config.autosave)
      HandleCommand(kKeys_Load + 0, true);
    PspPlatform_Log("Entering game loop");
    while (running) {

      while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_CONTROLLERDEVICEADDED:
          OpenOneGamepad(event.cdevice.which);
          break;
        case SDL_CONTROLLERAXISMOTION:
          HandleGamepadAxisInput(event.caxis.which, event.caxis.axis, event.caxis.value);
          break;
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP: {
          int b = RemapSdlButton(event.cbutton.button);
          if (b >= 0)
            HandleGamepadInput(b, event.type == SDL_CONTROLLERBUTTONDOWN);
          break;
        }
        case SDL_MOUSEWHEEL:
          if (SDL_GetModState() & KMOD_CTRL && event.wheel.y != 0)
            ChangeWindowScale(event.wheel.y > 0 ? 1 : -1);
          break;
        case SDL_MOUSEBUTTONDOWN:
          if (event.button.button == SDL_BUTTON_LEFT && event.button.state == SDL_PRESSED && event.button.clicks == 2) {
            if ((g_win_flags & SDL_WINDOW_FULLSCREEN_DESKTOP) == 0 && (g_win_flags & SDL_WINDOW_FULLSCREEN) == 0 && SDL_GetModState() & KMOD_SHIFT) {
              g_win_flags ^= SDL_WINDOW_BORDERLESS;
              SDL_SetWindowBordered(g_window, (g_win_flags & SDL_WINDOW_BORDERLESS) == 0);
            }
          }
          break;
#ifdef PSP
        case SDL_JOYBUTTONDOWN:
        case SDL_JOYBUTTONUP: {
          int b = RemapPspButton(event.jbutton.button);
          if (b >= 0)
            HandleGamepadInput(b, event.type == SDL_JOYBUTTONDOWN);
          break;
        }
        case SDL_JOYAXISMOTION:
          HandleGamepadAxisInput(event.jaxis.which, event.jaxis.axis, event.jaxis.value);
          break;
#endif
        case SDL_KEYDOWN:
          HandleInput(event.key.keysym.sym, event.key.keysym.mod, true);
          break;
        case SDL_KEYUP:
          HandleInput(event.key.keysym.sym, event.key.keysym.mod, false);
          break;
        case SDL_QUIT:
          running = false;
          break;
        }
      }

      if (!running)
        break;
      if (g_paused != audiopaused) {
        audiopaused = g_paused;
        if (device)
          SDL_PauseAudioDevice(device, audiopaused);
      }

      if (g_paused) {
        SDL_Delay(16);
        continue;
      }

      // Clear gamepad inputs when joypad directional inputs to avoid wonkiness
      int inputs = g_input1_state;
      if (g_input1_state & 0xf0)
        g_gamepad_buttons = 0;
      inputs |= g_gamepad_buttons;

#ifdef PSP
      uint32 net_start = coop_role ? SDL_GetTicks() : 0;
#endif
      if (coop_role) {
        uint16 synced = inputs;
        if (!Coop_Frame(&synced)) {
          if (launched.role == kSessionRole_Guest) {
            guest_disconnect = true;
            running = false;
            break;
          }
          Coop_Stop();
          Die("Co-op connection lost or game state disagreed. Reconnect to play.");
        }
        inputs = synced;
      }
      if (frameCtr == 0)
        PspPlatform_Log("Running first game frame");
#ifdef PSP
      uint32 sim_start = coop_role ? SDL_GetTicks() : 0;
#endif
      SDL_LockMutex(g_audio_mutex);
      bool is_replay = ZeldaRunFrame(inputs);
      SDL_UnlockMutex(g_audio_mutex);

      frameCtr++;

      if ((g_turbo ^ (is_replay & g_replay_turbo)) && (frameCtr & (g_turbo ? 0xf : 0x7f)) != 0) {
        continue;
      }

      if (frameCtr == 1)
        PspPlatform_Log("Rendering first game frame");
#ifdef PSP
      uint32 draw_start = coop_role ? SDL_GetTicks() : 0;
#endif
      DrawPpuFrameWithPerf();
#ifdef PSP
      if (coop_role) {
        uint32 net_ms = sim_start - net_start;
        coop_net_ms += net_ms;
        if (net_ms > coop_max_net_ms)
          coop_max_net_ms = net_ms;
        coop_sim_ms += draw_start - sim_start;
        coop_draw_ms += SDL_GetTicks() - draw_start;
        if (++coop_frames == 300 || frameCtr == 60) {
          PspPlatform_Log("Co-op %u frames, average ms: exchange %u, simulation %u, presentation %u, peak exchange %u",
                          (unsigned)coop_frames, (unsigned)(coop_net_ms / coop_frames),
                          (unsigned)(coop_sim_ms / coop_frames),
                          (unsigned)(coop_draw_ms / coop_frames), (unsigned)coop_max_net_ms);
          coop_frames = coop_net_ms = coop_sim_ms = coop_draw_ms = coop_max_net_ms = 0;
        }
      }
#endif
      if (frameCtr == 1 || frameCtr == 60 || frameCtr == 600 || frameCtr % 3600 == 0)
        PspPlatform_Log("Rendered frame %u, module %u", (unsigned)frameCtr, main_module_index);

      if (g_config.display_perf_title) {
        char title[60];
        snprintf(title, sizeof(title), "%s | FPS: %d", kWindowTitle, g_curr_fps);
        SDL_SetWindowTitle(g_window, title);
      }

      // if vsync isn't working, delay manually
      curTick = SDL_GetTicks();

      if (!g_config.disable_frame_delay) {
        static const uint8 delays[3] = { 17, 17, 16 }; // 60 fps
        lastTick += delays[frameCtr % 3];

        if (lastTick > curTick) {
          uint32 delta = lastTick - curTick;
          if (delta > 500) {
            lastTick = curTick - 500;
            delta = 500;
          }
          SDL_Delay(delta);
        } else if (curTick - lastTick > 500) {
          lastTick = curTick;
        }
      }
    }


    if (g_config.autosave)
      HandleCommand(kKeys_Save + 0, true);
    if (coop_role)
      Coop_Stop();
    g_input1_state = 0;
    g_gamepad_buttons = 0;
    g_gamepad_modifiers = 0;
    memset(g_gamepad_last_cmd, 0, sizeof(g_gamepad_last_cmd));
    if (device)
      SDL_PauseAudioDevice(device, 1);
    if (guest_disconnect) {
#ifdef PSP
      if (using_psp_renderer) {
        g_renderer_funcs.Destroy();
        g_renderer_funcs = kSdlRendererFuncs;
        if (!g_renderer_funcs.Initialize(window)) {
          PspPlatform_Log("Renderer initialization failed: %s", SDL_GetError());
          return 1;
        }
        using_psp_renderer = false;
      }
#endif
      continue;
    }
    break;
  }

  if (device) {
    SDL_PauseAudioDevice(device, 1);
    SDL_CloseAudioDevice(device);
  }
  if (g_audio_mutex)
    SDL_DestroyMutex(g_audio_mutex);
  free(g_audiobuffer);
  g_renderer_funcs.Destroy();
  SDL_DestroyWindow(window);
  SDL_Quit();
  PspPlatform_Log("Game shutdown complete");
  return 0;
}

static void RenderDigit(uint8 *dst, size_t pitch, int digit, uint32 color, bool big) {
  const uint8 *p = kDigitFont + digit * 10;
  ScreenPixel c = PackRGBColor(color);
  if (!big) {
    for (int y = 0; y < 10; y++, dst += pitch) {
      int v = *p++;
      for (int x = 0; v; x++, v >>= 1) {
        if (v & 1)
          *(ScreenPixel *)(dst + x * kScreenPixelBytes) = c;
      }
    }
  } else {
    for (int y = 0; y < 10; y++, dst += pitch * 2) {
      int v = *p++;
      for (int x = 0; v; x++, v >>= 1) {
        if (v & 1) {
          *(ScreenPixel *)(dst + (x * 2 + 1) * kScreenPixelBytes) = c;
          *(ScreenPixel *)(dst + x * 2 * kScreenPixelBytes) = c;
          uint8 *dst2 = dst + pitch;
          *(ScreenPixel *)(dst2 + (x * 2 + 1) * kScreenPixelBytes) = c;
          *(ScreenPixel *)(dst2 + x * 2 * kScreenPixelBytes) = c;
        }
      }
    }
  }
}

static void RenderNumber(uint8 *dst, size_t pitch, int n, bool big) {
  char buf[32], *s;
  int x = 2;
  sprintf(buf, "%d", n);
  for (s = buf; *s; s++, x += 8)
    RenderDigit(dst + ((pitch + (x + 1) * kScreenPixelBytes) << big), pitch, *s - '0', 0x404040, big);
  for (s = buf, x = 2; *s; s++, x += 8)
    RenderDigit(dst + ((x * kScreenPixelBytes) << big), pitch, *s - '0', 0xffffff, big);
}

static void HandleCommand_Locked(uint32 j, bool pressed);

static void HandleCommand(uint32 j, bool pressed) {
  if (j <= kKeys_Controls_Last) {
    static const uint8 kKbdRemap[] = { 0, 4, 5, 6, 7, 2, 3, 8, 0, 9, 1, 10, 11 };
    if (pressed)
      g_input1_state |= 1 << kKbdRemap[j];
    else
      g_input1_state &= ~(1 << kKbdRemap[j]);
    return;
  }

  if (coop_role && j != kKeys_DisplayPerf && j != kKeys_VolumeUp && j != kKeys_VolumeDown)
    return;
  if (j == kKeys_Turbo) {
    g_turbo = pressed;
    return;
  }

  // Everything that might access audio state
  // (like SaveLoad and Reset) must have the lock.
  SDL_LockMutex(g_audio_mutex);
  HandleCommand_Locked(j, pressed);
  SDL_UnlockMutex(g_audio_mutex);
}

void ZeldaApuLock() {
  SDL_LockMutex(g_audio_mutex);
}

void ZeldaApuUnlock() {
  SDL_UnlockMutex(g_audio_mutex);
}


static void HandleCommand_Locked(uint32 j, bool pressed) {
  if (!pressed)
    return;
  if (j <= kKeys_Load_Last) {
    SaveLoadSlot(kSaveLoad_Load, j - kKeys_Load);
  } else if (j <= kKeys_Save_Last) {
    SaveLoadSlot(kSaveLoad_Save, j - kKeys_Save);
  } else if (j <= kKeys_Replay_Last) {
    SaveLoadSlot(kSaveLoad_Replay, j - kKeys_Replay);
  } else if (j <= kKeys_LoadRef_Last) {
    SaveLoadSlot(kSaveLoad_Load, 256 + j - kKeys_LoadRef);
  } else if (j <= kKeys_ReplayRef_Last) {
    SaveLoadSlot(kSaveLoad_Replay, 256 + j - kKeys_ReplayRef);
  } else {
    switch (j) {
    case kKeys_CheatLife: PatchCommand('w'); break;
    case kKeys_CheatEquipment: PatchCommand('W'); break;
    case kKeys_CheatKeys: PatchCommand('o'); break;
    case kKeys_CheatWalkThroughWalls: PatchCommand('E'); break;
    case kKeys_ClearKeyLog: PatchCommand('k'); break;
    case kKeys_StopReplay: PatchCommand('l'); break;
    case kKeys_Fullscreen:
      g_win_flags ^= SDL_WINDOW_FULLSCREEN_DESKTOP;
      SDL_SetWindowFullscreen(g_window, g_win_flags & SDL_WINDOW_FULLSCREEN_DESKTOP);
      g_cursor = !g_cursor;
      SDL_ShowCursor(g_cursor);
      break;
    case kKeys_Reset:
      ZeldaReset(true);
      break;
    case kKeys_Pause: g_paused = !g_paused; break;
    case kKeys_PauseDimmed:
      g_paused = !g_paused;
      break;
    case kKeys_ReplayTurbo: g_replay_turbo = !g_replay_turbo; break;
    case kKeys_WindowBigger: ChangeWindowScale(1); break;
    case kKeys_WindowSmaller: ChangeWindowScale(-1); break;
    case kKeys_DisplayPerf: g_display_perf ^= 1; break;
    case kKeys_ToggleRenderer: g_ppu_render_flags ^= kPpuRenderFlags_NewRenderer; break;
    case kKeys_VolumeUp:
    case kKeys_VolumeDown: HandleVolumeAdjustment(j == kKeys_VolumeUp ? 1 : -1); break;
    default: assert(0);
    }
  }
}

static void HandleInput(int keyCode, int keyMod, bool pressed) {
  int j = FindCmdForSdlKey(keyCode, keyMod);
  if (j != 0)
    HandleCommand(j, pressed);
}

static void OpenOneGamepad(int i) {
  if (SDL_IsGameController(i)) {
    SDL_GameController *controller = SDL_GameControllerOpen(i);
    if (!controller)
      fprintf(stderr, "Could not open gamepad %d: %s\n", i, SDL_GetError());
  }
}

static int RemapSdlButton(int button) {
  switch (button) {
  case SDL_CONTROLLER_BUTTON_A: return kGamepadBtn_A;
  case SDL_CONTROLLER_BUTTON_B: return kGamepadBtn_B;
  case SDL_CONTROLLER_BUTTON_X: return kGamepadBtn_X;
  case SDL_CONTROLLER_BUTTON_Y: return kGamepadBtn_Y;
  case SDL_CONTROLLER_BUTTON_BACK: return kGamepadBtn_Back;
  case SDL_CONTROLLER_BUTTON_GUIDE: return kGamepadBtn_Guide;
  case SDL_CONTROLLER_BUTTON_START: return kGamepadBtn_Start;
  case SDL_CONTROLLER_BUTTON_LEFTSTICK: return kGamepadBtn_L3;
  case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return kGamepadBtn_R3;
  case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return kGamepadBtn_L1;
  case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return kGamepadBtn_R1;
  case SDL_CONTROLLER_BUTTON_DPAD_UP: return kGamepadBtn_DpadUp;
  case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return kGamepadBtn_DpadDown;
  case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return kGamepadBtn_DpadLeft;
  case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return kGamepadBtn_DpadRight;
  default: return -1;
  }
}

#ifdef PSP
// SDL PSP joystick button indices (see SDL's src/joystick/psp/SDL_sysjoystick.c).
static int RemapPspButton(int button) {
  switch (button) {
  case 0: return kGamepadBtn_X;          // Triangle
  case 1: return kGamepadBtn_A;          // Circle
  case 2: return kGamepadBtn_B;          // Cross
  case 3: return kGamepadBtn_Y;          // Square
  case 4: return kGamepadBtn_L1;         // L
  case 5: return kGamepadBtn_R1;         // R
  case 6: return kGamepadBtn_DpadDown;   // Down
  case 7: return kGamepadBtn_DpadLeft;   // Left
  case 8: return kGamepadBtn_DpadUp;     // Up
  case 9: return kGamepadBtn_DpadRight;  // Right
  case 10: return kGamepadBtn_Back;      // Select
  case 11: return kGamepadBtn_Start;     // Start
  default: return -1;
  }
}
#endif

static void HandleGamepadInput(int button, bool pressed) {
  if (!!(g_gamepad_modifiers & (1 << button)) == pressed)
    return;
  g_gamepad_modifiers ^= 1 << button;
  if (pressed)
    g_gamepad_last_cmd[button] = FindCmdForGamepadButton(button, g_gamepad_modifiers);
  if (g_gamepad_last_cmd[button] != 0)
    HandleCommand(g_gamepad_last_cmd[button], pressed);
}

static void HandleVolumeAdjustment(int volume_adjustment) {
  g_sdl_audio_mixer_volume = IntMin(IntMax(0, g_sdl_audio_mixer_volume + volume_adjustment * (SDL_MIX_MAXVOLUME >> 4)), SDL_MIX_MAXVOLUME);
  printf("[SDL mixer volume]=%i\n", g_sdl_audio_mixer_volume);
}

// Approximates atan2(y, x) normalized to the [0,4) range
// with a maximum error of 0.1620 degrees
// normalized_atan(x) ~ (b x + x^2) / (1 + 2 b x + x^2)
static float ApproximateAtan2(float y, float x) {
  uint32 sign_mask = 0x80000000;
  float b = 0.596227f;
  // Extract the sign bits
  uint32 ux_s = sign_mask & *(uint32 *)&x;
  uint32 uy_s = sign_mask & *(uint32 *)&y;
  // Determine the quadrant offset
  float q = (float)((~ux_s & uy_s) >> 29 | ux_s >> 30);
  // Calculate the arctangent in the first quadrant
  float bxy_a = b * x * y;
  if (bxy_a < 0.0f) bxy_a = -bxy_a;  // avoid fabs
  float num = bxy_a + y * y;
  float atan_1q = num / (x * x + bxy_a + num + 0.000001f);
  // Translate it to the proper quadrant
  uint32_t uatan_2q = (ux_s ^ uy_s) | *(uint32 *)&atan_1q;
  return q + *(float *)&uatan_2q;
}

static void HandleGamepadAxisInput(int gamepad_id, int axis, int value) {
  static int last_gamepad_id, last_x, last_y;
  if (axis == SDL_CONTROLLER_AXIS_LEFTX || axis == SDL_CONTROLLER_AXIS_LEFTY) {
    // ignore other gamepads unless they have a big input
    if (last_gamepad_id != gamepad_id) {
      if (value > -16000 && value < 16000)
        return;
      last_gamepad_id = gamepad_id;
      last_x = last_y = 0;
    }
    *(axis == SDL_CONTROLLER_AXIS_LEFTX ? &last_x : &last_y) = value;
    int buttons = 0;
    if (last_x * last_x + last_y * last_y >= 10000 * 10000) {
      // in the non deadzone part, divide the circle into eight 45 degree
      // segments rotated by 22.5 degrees that control which direction to move.
      // todo: do this without floats?
      static const uint8 kSegmentToButtons[8] = {
        1 << 4,           // 0 = up
        1 << 4 | 1 << 7,  // 1 = up, right
        1 << 7,           // 2 = right
        1 << 7 | 1 << 5,  // 3 = right, down
        1 << 5,           // 4 = down
        1 << 5 | 1 << 6,  // 5 = down, left
        1 << 6,           // 6 = left
        1 << 6 | 1 << 4,  // 7 = left, up
      };
      uint8 angle = (uint8)(int)(ApproximateAtan2(last_y, last_x) * 64.0f + 0.5f);
      buttons = kSegmentToButtons[(uint8)(angle + 16 + 64) >> 5];
    }
    g_gamepad_buttons = buttons;
  } else if ((axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
    if (value < 12000 || value >= 16000)  // hysteresis
      HandleGamepadInput(axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? kGamepadBtn_L2 : kGamepadBtn_R2, value >= 12000);
  }
}

static bool LoadRom(const char *filename) {
  size_t length = 0;
  uint8 *file = ReadWholeFile(filename, &length);
  if(!file) Die("Failed to read file");
  bool result = EmuInitialize(file, length);
  free(file);
  return result;
}

static bool ParseLinkGraphics(uint8 *file, size_t length) {
  if (length < 27 || memcmp(file, "ZSPR", 4) != 0)
    return false;
  uint32 pixel_offs = DWORD(file[9]);
  uint32 pixel_length = WORD(file[13]);
  uint32 palette_offs = DWORD(file[15]);
  uint32 palette_length = WORD(file[19]);
  if ((uint64)pixel_offs + pixel_length > length ||
      (uint64)palette_offs + palette_length > length ||
      pixel_length != 0x7000)
    return false;
  if (kPalette_ArmorAndGloves_SIZE != 150 || kLinkGraphics_SIZE != 0x7000)
    Die("ParseLinkGraphics: Invalid asset sizes");
  memcpy(kLinkGraphics, file + pixel_offs, 0x7000);
  if (palette_length >= 120)
    memcpy(kPalette_ArmorAndGloves, file + palette_offs, 120);
  if (palette_length >= 124)
    memcpy(kGlovesColor, file + palette_offs + 120, 4);
  return true;
}

static void LoadLinkGraphics() {
  if (g_config.link_graphics) {
    fprintf(stderr, "Loading Link Graphics: %s\n", g_config.link_graphics);
    size_t length = 0;
    uint8 *file = ReadWholeFile(g_config.link_graphics, &length);
    if (file == NULL || !ParseLinkGraphics(file, length))
      Die("Unable to load file");
    free(file);
  }
}


const uint8 *g_asset_ptrs[kNumberOfAssets];
uint32 g_asset_sizes[kNumberOfAssets];

static void LoadAssets() {
  size_t length = 0;
  uint8 *data = ReadWholeFile("zelda3_assets.dat", &length);
  if (!data) {
    size_t bps_length, bps_src_length;
    uint8 *bps, *bps_src;
    bps = ReadWholeFile("zelda3_assets.bps", &bps_length);
    if (!bps)
#ifdef PSP
      Die("Missing zelda3_assets.dat. Copy zelda3_assets.dat next to EBOOT.PBP (see BUILDING.md).");
#else
      Die("Failed to read zelda3_assets.dat. Please see the README for information about how you get this file.");
#endif
    bps_src = ReadWholeFile("zelda3.sfc", &bps_src_length);
    if (!bps_src)
      Die("Missing file: zelda3.sfc");
    data = ApplyBps(bps_src, bps_src_length, bps, bps_length, &length);
    if (!data)
      Die("Unable to apply zelda3_assets.bps. Please make sure you got the right version of 'zelda3.sfc'");
  }

  const char *reason = NULL;
  if (AssetFile_ValidateData(data, length, &reason) != kAssetFile_Ok)
    Die(reason);

  uint32 asset_data_offs;
  memcpy(&asset_data_offs, data + 84, sizeof(asset_data_offs));
  uint32 offset = 88 + kNumberOfAssets * 4 + asset_data_offs;

  for (size_t i = 0; i < kNumberOfAssets; i++) {
    uint32 size;
    memcpy(&size, data + 88 + i * 4, sizeof(size));
    offset = (offset + 3) & ~3;
    g_asset_sizes[i] = size;
    g_asset_ptrs[i] = data + offset;
    offset += size;
  }

  if (g_config.features0 & kFeatures0_DimFlashes) { // patch dungeon floor palettes
    kPalette_DungBgMain[0x484] = 0x70;
    kPalette_DungBgMain[0x485] = 0x95;
    kPalette_DungBgMain[0x486] = 0x57;
  }
}

// Go some steps up and find zelda3.ini
#ifndef PSP
static void SwitchDirectory() {
  char buf[4096];
  if (!getcwd(buf, sizeof(buf) - 32))
    return;
  size_t pos = strlen(buf);

  for (int step = 0; pos != 0 && step < 3; step++) {
    memcpy(buf + pos, "/zelda3.ini", 12);
    FILE *f = fopen(buf, "rb");
    if (f) {
      fclose(f);
      buf[pos] = 0;
      if (step != 0) {
        printf("Found zelda3.ini in %s\n", buf);
        int err = chdir(buf);
        (void)err;
      }
      return;
    }
    pos--;
    while (pos != 0 && buf[pos] != '/' && buf[pos] != '\\')
      pos--;
  }
}
#endif

MemBlk FindInAssetArray(int asset, int idx) {
  return FindIndexInMemblk((MemBlk) { g_asset_ptrs[asset], g_asset_sizes[asset] }, idx);
}

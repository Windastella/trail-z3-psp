#include "launcher.h"
#include "util.h"
#include "config.h"
#include "asset_file.h"
#include "launcher_font.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>

#ifndef PSP
#include <sys/wait.h>
#endif

#define RGB(r, g, b) ((uint32)(r) << 16 | (uint32)(g) << 8 | (uint32)(b))
#ifdef PSP
#define kRomExpectedPath "ms0:/roms/zelda3.sfc"
#else
#define kRomExpectedPath "roms/zelda3.sfc"
#endif
#define kAssetExpectedPath "zelda3_assets.dat"

enum {
  kColBg = RGB(8, 10, 18),
  kColPanel = RGB(20, 26, 42),
  kColPanelHi = RGB(30, 48, 84),
  kColText = RGB(238, 240, 248),
  kColDim = RGB(150, 162, 184),
  kColGold = RGB(250, 206, 92),
  kColLine = RGB(82, 96, 132),
  kColError = RGB(255, 126, 126),
  kColGreen = RGB(126, 238, 154),
  kColDisabled = RGB(92, 100, 122),
};

typedef struct LauncherCtx {
  const LauncherConfig *cfg;
  SDL_Window *window;
  const struct RendererFuncs *renderer;
  int w, h;
  const SessionProvider *session;
  LauncherOptions options;
} LauncherCtx;

enum {
  kIn_Up = 1 << 0,
  kIn_Down = 1 << 1,
  kIn_Left = 1 << 2,
  kIn_Right = 1 << 3,
  kIn_Confirm = 1 << 4,
  kIn_Back = 1 << 5,
  kIn_Alt = 1 << 6,
};

typedef struct InputState {
  int axis_x, axis_y;
  int caxis_x, caxis_y;
} InputState;

typedef struct MenuEntry {
  char label[80];
  char value[24];
  bool disabled;
} MenuEntry;

enum {
  kGlyph_Cross = 0,
  kGlyph_Circle,
  kGlyph_Triangle,
  kGlyph_Square,
};

static void PutPixel(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y, uint32 color) {
  if (px != NULL && (unsigned)x < (unsigned)ctx->w && (unsigned)y < (unsigned)ctx->h)
    *(ScreenPixel *)(px + y * pitch + x * kScreenPixelBytes) = PackRGBColor(color);
}

static void FillRect(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y, int w, int h, uint32 color) {
  if (px == NULL)
    return;
  int x0 = IntMax(x, 0), y0 = IntMax(y, 0);
  int x1 = IntMin(x + w, ctx->w), y1 = IntMin(y + h, ctx->h);
  ScreenPixel pixel = PackRGBColor(color);
  for (int yy = y0; yy < y1; yy++) {
    ScreenPixel *dst = (ScreenPixel *)(px + yy * pitch);
    for (int xx = x0; xx < x1; xx++)
      dst[xx] = pixel;
  }
}

static void DrawHLine(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y, int w, uint32 color) {
  FillRect(ctx, px, pitch, x, y, w, 1, color);
}

static void DrawRectOutline(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y, int w, int h, uint32 color) {
  DrawHLine(ctx, px, pitch, x, y, w, color);
  DrawHLine(ctx, px, pitch, x, y + h - 1, w, color);
  FillRect(ctx, px, pitch, x, y, 1, h, color);
  FillRect(ctx, px, pitch, x + w - 1, y, 1, h, color);
}

static void DrawLine(LauncherCtx *ctx, uint8 *px, int pitch, int x0, int y0, int x1, int y1, uint32 color) {
  int dx = x1 > x0 ? x1 - x0 : x0 - x1;
  int dy = y1 > y0 ? y1 - y0 : y0 - y1;
  int sx = x0 < x1 ? 1 : -1;
  int sy = y0 < y1 ? 1 : -1;
  int err = dx - dy;
  for (;;) {
    PutPixel(ctx, px, pitch, x0, y0, color);
    if (x0 == x1 && y0 == y1)
      break;
    int e2 = err * 2;
    if (e2 > -dy) { err -= dy; x0 += sx; }
    if (e2 < dx) { err += dx; y0 += sy; }
  }
}

static int GlyphAdvance(unsigned char ch, int scale) {
  if (ch < kLauncherFontFirst || ch > kLauncherFontLast)
    ch = '?';
  return (kLauncherFont[ch - kLauncherFontFirst].width + 1) * scale;
}

static int TextWidthN(const char *s, size_t n, int scale) {
  int w = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '\n')
      continue;
    w += GlyphAdvance((unsigned char)s[i], scale);
  }
  if (w >= scale)
    w -= scale;
  return w;
}

static int TextWidth(const char *s, int scale) {
  return TextWidthN(s, strlen(s), scale);
}

static void DrawTextN(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y,
                      const char *s, size_t n, uint32 color, int scale) {
  for (size_t i = 0; i < n; i++) {
    unsigned char ch = (unsigned char)s[i];
    if (ch < kLauncherFontFirst || ch > kLauncherFontLast)
      ch = '?';
    const LauncherGlyph *g = &kLauncherFont[ch - kLauncherFontFirst];
    for (int row = 0; row < kLauncherFontHeight; row++) {
      uint8 bits = g->rows[row];
      for (int col = 0; col < g->width; col++) {
        if (bits & (1 << col))
          FillRect(ctx, px, pitch, x + col * scale, y + row * scale, scale, scale, color);
      }
    }
    x += (g->width + 1) * scale;
  }
}

static void DrawText(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y,
                     const char *s, uint32 color, int scale) {
  DrawTextN(ctx, px, pitch, x, y, s, strlen(s), color, scale);
}

static void DrawTextCentered(LauncherCtx *ctx, uint8 *px, int pitch, int y,
                             const char *s, uint32 color, int scale) {
  int x = (ctx->w - TextWidth(s, scale)) / 2;
  if (x < 2) x = 2;
  DrawText(ctx, px, pitch, x, y, s, color, scale);
}
static int DrawWrappedText(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y,
                           int max_w, const char *text, uint32 color, int scale) {
  int line_h = (kLauncherFontHeight + 2) * scale;
  int cx = x, cy = y;
  const char *p = text;
  while (*p) {
    if (*p == '\n') {
      cx = x;
      cy += line_h;
      p++;
      continue;
    }
    if (*p == ' ') {
      if (cx > x)
        cx += GlyphAdvance(' ', scale);
      p++;
      continue;
    }
    const char *word = p;
    while (*p && *p != ' ' && *p != '\n')
      p++;
    size_t len = (size_t)(p - word);
    int ww = TextWidthN(word, len, scale);
    if (cx > x && cx + ww > x + max_w) {
      cx = x;
      cy += line_h;
    }
    if (ww > max_w) {
      for (size_t i = 0; i < len; i++) {
        int cw = GlyphAdvance((unsigned char)word[i], scale);
        if (cx > x && cx + cw > x + max_w) {
          cx = x;
          cy += line_h;
        }
        DrawTextN(ctx, px, pitch, cx, cy, word + i, 1, color, scale);
        cx += cw;
      }
    } else {
      DrawTextN(ctx, px, pitch, cx, cy, word, len, color, scale);
      cx += ww;
    }
  }
  return cy + line_h;
}

static bool FrameBegin(LauncherCtx *ctx, uint8 **out_px, int *out_pitch) {
  uint8 *px = NULL;
  int pitch = 0;
  ctx->renderer->BeginDraw(ctx->w, ctx->h, &px, &pitch);
  if (px != NULL)
    FillRect(ctx, px, pitch, 0, 0, ctx->w, ctx->h, kColBg);
  *out_px = px;
  *out_pitch = pitch;
  return px != NULL;
}

static void FrameEnd(LauncherCtx *ctx) {
  ctx->renderer->EndDraw();
}

#ifdef PSP
static void DrawButtonGlyph(LauncherCtx *ctx, uint8 *px, int pitch, int cx, int cy,
                            int type, uint32 color) {
  switch (type) {
  case kGlyph_Cross:
    DrawLine(ctx, px, pitch, cx - 3, cy - 3, cx + 3, cy + 3, color);
    DrawLine(ctx, px, pitch, cx + 3, cy - 3, cx - 3, cy + 3, color);
    break;
  case kGlyph_Circle:
    for (int dy = -4; dy <= 4; dy++) {
      for (int dx = -4; dx <= 4; dx++) {
        int d = dx * dx + dy * dy;
        if (d >= 12 && d <= 20)
          PutPixel(ctx, px, pitch, cx + dx, cy + dy, color);
      }
    }
    break;
  case kGlyph_Triangle:
    DrawLine(ctx, px, pitch, cx, cy - 4, cx + 4, cy + 3, color);
    DrawLine(ctx, px, pitch, cx, cy - 4, cx - 4, cy + 3, color);
    DrawLine(ctx, px, pitch, cx - 4, cy + 3, cx + 4, cy + 3, color);
    break;
  default:
    DrawRectOutline(ctx, px, pitch, cx - 3, cy - 3, 7, 7, color);
    break;
  }
}
#endif

static int DrawHintItem(LauncherCtx *ctx, uint8 *px, int pitch, int x, int y,
                        int glyph, const char *key, const char *label, uint32 color) {
#ifdef PSP
  (void)key;
  DrawButtonGlyph(ctx, px, pitch, x + 5, y + 4, glyph, color);
  DrawText(ctx, px, pitch, x + 14, y, label, color, 1);
  return x + 14 + TextWidth(label, 1) + 10;
#else
  (void)glyph;
  int kw = TextWidth(key, 1);
  FillRect(ctx, px, pitch, x, y - 2, kw + 4, 13, kColPanel);
  DrawRectOutline(ctx, px, pitch, x, y - 2, kw + 4, 13, kColLine);
  DrawText(ctx, px, pitch, x + 2, y, key, color, 1);
  DrawText(ctx, px, pitch, x + kw + 7, y, label, color, 1);
  return x + kw + 7 + TextWidth(label, 1) + 10;
#endif
}

static void DrawFooter(LauncherCtx *ctx, uint8 *px, int pitch, const char *confirm_label,
                       const char *back_label, const char *extra) {
  int bar_y = ctx->h - 22;
  FillRect(ctx, px, pitch, 0, bar_y, ctx->w, 22, RGB(13, 16, 27));
  DrawHLine(ctx, px, pitch, 0, bar_y, ctx->w, kColLine);
  int y = bar_y + 6;
  int x = 8;
  if (confirm_label != NULL)
    x = DrawHintItem(ctx, px, pitch, x, y, kGlyph_Cross, "Enter", confirm_label, kColText);
  if (back_label != NULL)
    x = DrawHintItem(ctx, px, pitch, x, y, kGlyph_Circle, "Esc", back_label, kColText);
  if (extra != NULL && extra[0] != '\0') {
    int tw = TextWidth(extra, 1);
    if (x + tw <= ctx->w - 4)
      DrawText(ctx, px, pitch, x, y, extra, kColDim, 1);
  }
}

static void DrawHeader(LauncherCtx *ctx, uint8 *px, int pitch, const char *title, const char *subtitle) {
  int scale = TextWidth(title, 2) <= ctx->w - 12 ? 2 : 1;
  int ty = scale == 2 ? 6 : 11;
  DrawTextCentered(ctx, px, pitch, ty, title, kColGold, scale);
  if (subtitle != NULL && subtitle[0] != '\0') {
    int sy = scale == 2 ? 29 : 25;
    DrawTextCentered(ctx, px, pitch, sy, subtitle, kColDim, 1);
  }
  DrawHLine(ctx, px, pitch, 8, 43, ctx->w - 16, kColLine);
}

static void DrawMenuList(LauncherCtx *ctx, uint8 *px, int pitch, const MenuEntry *entries,
                         int count, int selected, int y0, int row_h) {
  for (int i = 0; i < count; i++) {
    int y = y0 + i * row_h;
    bool sel = i == selected;
    uint32 fg = entries[i].disabled ? kColDisabled : (sel ? kColGold : kColText);
    if (sel) {
      FillRect(ctx, px, pitch, 24, y - 3, ctx->w - 48, 16, kColPanelHi);
      DrawRectOutline(ctx, px, pitch, 24, y - 3, ctx->w - 48, 16, kColGold);
      DrawLine(ctx, px, pitch, 32, y + 1, 36, y + 5, kColGold);
      DrawLine(ctx, px, pitch, 32, y + 9, 36, y + 5, kColGold);
    }
    DrawText(ctx, px, pitch, 42, y, entries[i].label, fg, 1);
    if (entries[i].value[0] != '\0') {
      uint32 vg = sel ? kColGold : kColDim;
      DrawText(ctx, px, pitch, ctx->w - 34 - TextWidth(entries[i].value, 1), y,
               entries[i].value, vg, 1);
    }
  }
}
static uint32 AxisEdge(int value, int *state, uint32 neg_mask, uint32 pos_mask) {
  uint32 m = 0;
  int prev = *state;
  if (value < -16000 && prev >= -16000)
    m |= neg_mask;
  if (value > 16000 && prev <= 16000)
    m |= pos_mask;
  *state = value;
  return m;
}

static uint32 PollInput(LauncherCtx *ctx, InputState *st, bool *quit) {
  uint32 mask = 0;
  (void)ctx;
  *quit = false;
  SDL_Event ev;
  while (SDL_PollEvent(&ev)) {
    switch (ev.type) {
    case SDL_QUIT:
      *quit = true;
      break;
    case SDL_KEYDOWN:
      if (ev.key.repeat)
        break;
      switch (ev.key.keysym.sym) {
      case SDLK_UP: case SDLK_w: mask |= kIn_Up; break;
      case SDLK_DOWN: case SDLK_s: mask |= kIn_Down; break;
      case SDLK_LEFT: case SDLK_a: mask |= kIn_Left; break;
      case SDLK_RIGHT: case SDLK_d: mask |= kIn_Right; break;
      case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: mask |= kIn_Confirm; break;
      case SDLK_ESCAPE: case SDLK_BACKSPACE: mask |= kIn_Back; break;
      case SDLK_x: mask |= kIn_Alt; break;
      default: break;
      }
      break;
    case SDL_CONTROLLERDEVICEADDED:
      if (SDL_IsGameController(ev.cdevice.which))
        SDL_GameControllerOpen(ev.cdevice.which);
      break;
    case SDL_CONTROLLERBUTTONDOWN:
      switch (ev.cbutton.button) {
      case SDL_CONTROLLER_BUTTON_DPAD_UP: mask |= kIn_Up; break;
      case SDL_CONTROLLER_BUTTON_DPAD_DOWN: mask |= kIn_Down; break;
      case SDL_CONTROLLER_BUTTON_DPAD_LEFT: mask |= kIn_Left; break;
      case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: mask |= kIn_Right; break;
      case SDL_CONTROLLER_BUTTON_A:
      case SDL_CONTROLLER_BUTTON_START: mask |= kIn_Confirm; break;
      case SDL_CONTROLLER_BUTTON_B: mask |= kIn_Back; break;
      case SDL_CONTROLLER_BUTTON_X: mask |= kIn_Alt; break;
      default: break;
      }
      break;
    case SDL_CONTROLLERAXISMOTION:
      if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY)
        mask |= AxisEdge(ev.caxis.value, &st->caxis_y, kIn_Up, kIn_Down);
      else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX)
        mask |= AxisEdge(ev.caxis.value, &st->caxis_x, kIn_Left, kIn_Right);
      break;
#ifdef PSP
    case SDL_JOYBUTTONDOWN:
      switch (ev.jbutton.button) {
      case 8: mask |= kIn_Up; break;
      case 6: mask |= kIn_Down; break;
      case 7: mask |= kIn_Left; break;
      case 9: mask |= kIn_Right; break;
      case 2: case 11: mask |= kIn_Confirm; break;  // Cross / Start
      case 1: case 10: mask |= kIn_Back; break;     // Circle / Select
      case 0: mask |= kIn_Alt; break;               // Triangle
      default: break;
      }
      break;
    case SDL_JOYAXISMOTION:
      if (ev.jaxis.axis == 1)
        mask |= AxisEdge(ev.jaxis.value, &st->axis_y, kIn_Up, kIn_Down);
      else if (ev.jaxis.axis == 0)
        mask |= AxisEdge(ev.jaxis.value, &st->axis_x, kIn_Left, kIn_Right);
      break;
#endif
    default:
      break;
    }
  }
  return mask;
}

static bool FileHasData(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && st.st_size > 0;
}

static bool PathExists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0;
}

static bool ReadFileSafe(const char *path, uint8 **out_data, size_t *out_size) {
  FILE *f = fopen(path, "rb");
  if (f == NULL)
    return false;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return false;
  }
  long size = ftell(f);
  if (size < 0) {
    fclose(f);
    return false;
  }
  rewind(f);
  uint8 *data = (uint8 *)malloc((size_t)size + 1);
  if (data == NULL) {
    fclose(f);
    return false;
  }
  size_t got = fread(data, 1, (size_t)size, f);
  fclose(f);
  if (got != (size_t)size) {
    free(data);
    return false;
  }
  data[size] = 0;
  *out_data = data;
  *out_size = (size_t)size;
  return true;
}

#ifdef PSP
static bool WriteFileSafe(const char *path, const uint8 *data, size_t size) {
  FILE *f = fopen(path, "wb");
  if (f == NULL)
    return false;
  size_t wrote = fwrite(data, 1, size, f);
  bool ok = wrote == size && fflush(f) == 0;
  if (fclose(f) != 0)
    ok = false;
  if (!ok)
    remove(path);
  return ok;
}
#endif
enum {
  kFlow_Start = 0,
  kFlow_Back = 1,
  kFlow_Quit = 2,
  kFlow_Retry = 3,
};

enum {
  kSetup_Ready = 0,
  kSetup_Retry = 1,
  kSetup_Quit = 2,
};

enum {
  kConv_Ready = 0,
  kConv_Retry = 1,
  kConv_Quit = 2,
};

static int ShowChoiceScreen(LauncherCtx *ctx, InputState *in, const char *title,
                            const char *message, const char *const *labels, int count,
                            bool error_style) {
  int sel = 0;
  for (;;) {
    uint8 *px = NULL;
    int pitch = 0;
    if (FrameBegin(ctx, &px, &pitch)) {
      DrawHeader(ctx, px, pitch, title, NULL);
      int y = 54;
      y = DrawWrappedText(ctx, px, pitch, 18, y, ctx->w - 36, message,
                          error_style ? kColError : kColText, 1);
      int start_y = IntMax(y + 10, ctx->h - 44 - count * 20);
      MenuEntry entries[4];
      memset(entries, 0, sizeof(entries));
      for (int i = 0; i < count && i < 4; i++)
        snprintf(entries[i].label, sizeof(entries[i].label), "%s", labels[i]);
      DrawMenuList(ctx, px, pitch, entries, count, sel, start_y, 20);
      DrawFooter(ctx, px, pitch, "Select", NULL, NULL);
      FrameEnd(ctx);
    }
    bool quit = false;
    uint32 mask = PollInput(ctx, in, &quit);
    if (quit)
      return -1;
    if (mask & kIn_Up)
      sel = (sel + count - 1) % count;
    if (mask & kIn_Down)
      sel = (sel + 1) % count;
    if (mask & kIn_Confirm)
      return sel;
    if (mask & kIn_Back)
      return count - 1;
    SDL_Delay(16);
  }
}

#ifndef PSP
static bool MakeAbsPath(const char *path, char *out, size_t out_size) {
  if (path[0] == '/') {
    snprintf(out, out_size, "%s", path);
    return true;
  }
  char cwd[1024];
  if (getcwd(cwd, sizeof(cwd)) == NULL)
    return false;
  snprintf(out, out_size, "%s/%s", cwd, path);
  return true;
}
#endif

static bool ReplaceFile(const char *tmp_path, const char *dst_path) {
  if (rename(tmp_path, dst_path) == 0)
    return true;
  remove(dst_path);
  return rename(tmp_path, dst_path) == 0;
}

static bool FindSetupRom(char *path, size_t path_size) {
#ifdef PSP
  if (!PathExists("ms0:/roms"))
    mkdir("ms0:/roms", 0755);
  if (FileHasData("ms0:/roms/zelda3.sfc")) {
    snprintf(path, path_size, "ms0:/roms/zelda3.sfc");
    return true;
  }
#else
  if (FileHasData("roms/zelda3.sfc")) {
    snprintf(path, path_size, "roms/zelda3.sfc");
    return true;
  }
  if (FileHasData("zelda3.sfc")) {
    snprintf(path, path_size, "zelda3.sfc");
    return true;
  }
#endif
  path[0] = '\0';
  return false;
}

static void DrawPreparingFrame(LauncherCtx *ctx, uint32 start_ms) {
  uint8 *px = NULL;
  int pitch = 0;
  if (!FrameBegin(ctx, &px, &pitch))
    return;
  DrawHeader(ctx, px, pitch, "GAME DATA", "Preparing game data...");
  DrawTextCentered(ctx, px, pitch, 64, "Converting your US ROM to zelda3_assets.dat.", kColText, 1);
  int dots = (int)((SDL_GetTicks() - start_ms) / 350) % 4;
  char wait[40];
  snprintf(wait, sizeof(wait), "Please wait%.*s", dots, "...");
  DrawTextCentered(ctx, px, pitch, 82, wait, kColDim, 1);
  int bar_x = 40, bar_w = ctx->w - 80, bar_y = 108;
  DrawRectOutline(ctx, px, pitch, bar_x, bar_y, bar_w, 12, kColLine);
  int inner = bar_w - 4;
  int fill = (int)(((SDL_GetTicks() - start_ms) / 16) % (uint32)(inner + 1));
  FillRect(ctx, px, pitch, bar_x + 2, bar_y + 2, fill, 8, kColGold);
  DrawFooter(ctx, px, pitch, NULL, NULL, "Keep the game open");
  FrameEnd(ctx);
}

static int ShowConvertFailure(LauncherCtx *ctx, InputState *in, const char *message) {
  const char *labels[2] = { "Retry", "Quit" };
  int choice = ShowChoiceScreen(ctx, in, "GAME DATA", message, labels, 2, true);
  if (choice == 0)
    return kConv_Retry;
  return kConv_Quit;
}
#ifndef PSP
static pid_t StartExtractor(const char *rom_path, const char *tmp_path) {
  char rom_abs[1280], tmp_abs[1280], script_abs[1280];
  if (!MakeAbsPath(rom_path, rom_abs, sizeof(rom_abs)) ||
      !MakeAbsPath(tmp_path, tmp_abs, sizeof(tmp_abs)) ||
      !MakeAbsPath("assets/restool.py", script_abs, sizeof(script_abs)))
    return -1;
  if (!PathExists(script_abs))
    return -1;
  pid_t pid = fork();
  if (pid == 0) {
    execlp("python3", "python3", script_abs, "--extract-from-rom", "-r", rom_abs,
           "--output", tmp_abs, (char *)NULL);
    _exit(127);
  }
  return pid;
}

static int RunConvertScreen(LauncherCtx *ctx, InputState *in, const char *rom_path) {
  const char *tmp_path = "zelda3_assets.dat.tmp";
  remove(tmp_path);
  pid_t pid = StartExtractor(rom_path, tmp_path);
  if (pid < 0) {
    return ShowConvertFailure(ctx, in,
        "Unable to start the asset extractor.\n"
        "Make sure Python 3, Pillow and PyYAML are installed and assets/restool.py is present.");
  }
  uint32 start = SDL_GetTicks();
  int status = 0;
  bool done = false;
  while (!done) {
    bool quit = false;
    PollInput(ctx, in, &quit);
    if (quit) {
      kill(pid, SIGTERM);
      waitpid(pid, &status, 0);
      remove(tmp_path);
      return kConv_Quit;
    }
    pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid)
      done = true;
    DrawPreparingFrame(ctx, start);
    if (!done)
      SDL_Delay(16);
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    remove(tmp_path);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
      return ShowConvertFailure(ctx, in,
          "Unable to start Python 3.\n"
          "Install Python 3 with Pillow and PyYAML, then select Retry.");
    }
    return ShowConvertFailure(ctx, in,
        "The ROM could not be converted.\n"
        "Make sure roms/zelda3.sfc (or zelda3.sfc) is a supported US ROM and that there "
        "is enough free disk space, then select Retry.");
  }
  uint8 *out = NULL;
  size_t out_len = 0;
  const char *reason = NULL;
  bool valid = ReadFileSafe(tmp_path, &out, &out_len) &&
               AssetFile_ValidateData(out, out_len, &reason) == kAssetFile_Ok;
  free(out);
  if (!valid) {
    remove(tmp_path);
    return ShowConvertFailure(ctx, in,
        "Converted game data failed validation.\nSelect Retry to convert the ROM again.");
  }
  if (!ReplaceFile(tmp_path, "zelda3_assets.dat")) {
    remove(tmp_path);
    return ShowConvertFailure(ctx, in,
        "Could not replace zelda3_assets.dat.\nCheck write permissions and free disk space, then select Retry.");
  }
  return kConv_Ready;
}
#else
static int RunConvertScreen(LauncherCtx *ctx, InputState *in, const char *rom_path) {
  const char *tmp_path = "zelda3_assets.dat.tmp";
  remove(tmp_path);
  DrawPreparingFrame(ctx, SDL_GetTicks());
  uint8 *bps = NULL;
  size_t bps_len = 0;
  if (!ReadFileSafe("zelda3_assets.bps", &bps, &bps_len)) {
    return ShowConvertFailure(ctx, in,
        "On-device conversion needs a compatible zelda3_assets.bps file.\n"
        "Copy zelda3_assets.dat next to EBOOT.PBP (see BUILDING.md), or place "
        "zelda3_assets.bps next to it, then select Retry.");
  }
  uint8 *rom = NULL;
  size_t rom_len = 0;
  if (!ReadFileSafe(rom_path, &rom, &rom_len)) {
    free(bps);
    return ShowConvertFailure(ctx, in,
        "Could not read the ROM at ms0:/roms/zelda3.sfc.\n"
        "Check that the file is readable and select Retry.");
  }
  size_t out_len = 0;
  uint8 *out = ApplyBps(rom, rom_len, bps, bps_len, &out_len);
  free(rom);
  free(bps);
  if (out == NULL) {
    return ShowConvertFailure(ctx, in,
        "The ROM does not match zelda3_assets.bps.\nUse a supported US ROM, then select Retry.");
  }
  const char *reason = NULL;
  bool valid = AssetFile_ValidateData(out, out_len, &reason) == kAssetFile_Ok;
  bool wrote = valid && WriteFileSafe(tmp_path, out, out_len);
  free(out);
  if (!wrote) {
    remove(tmp_path);
    return ShowConvertFailure(ctx, in, valid ?
        "Could not write zelda3_assets.dat. Check free space on the Memory Stick." :
        "Converted game data failed validation.");
  }
  if (!ReplaceFile(tmp_path, "zelda3_assets.dat")) {
    remove(tmp_path);
    return ShowConvertFailure(ctx, in, "Could not rename the converted file to zelda3_assets.dat.");
  }
  return kConv_Ready;
}
#endif

static int RunSetup(LauncherCtx *ctx, InputState *in) {
  for (;;) {
    const char *reason = NULL;
    AssetFileStatus st = AssetFile_ValidateFile(kAssetExpectedPath, &reason);
    if (st == kAssetFile_Ok)
      return kSetup_Ready;
    char rom_path[256];
    if (!FindSetupRom(rom_path, sizeof(rom_path))) {
      char msg[640];
      snprintf(msg, sizeof(msg),
          "Game data is missing. Place your US ROM at %s, then select Check Again.", kRomExpectedPath);
#ifndef PSP
      if (strlen(msg) + 80 < sizeof(msg))
        strcat(msg, "\nAn existing zelda3.sfc beside the executable is also accepted.");
#endif
      if (st == kAssetFile_Invalid)
        strncat(msg, "\nThe existing zelda3_assets.dat is invalid and will be rebuilt.",
                sizeof(msg) - strlen(msg) - 1);
      const char *labels[2] = { "Check Again", "Quit" };
      int choice = ShowChoiceScreen(ctx, in, "GAME DATA", msg, labels, 2, false);
      if (choice == 0)
        continue;
      return kSetup_Quit;
    }
    int r = RunConvertScreen(ctx, in, rom_path);
    if (r == kConv_Retry)
      continue;
    if (r == kConv_Quit)
      return kSetup_Quit;
  }
}
static int ShowSessionError(LauncherCtx *ctx, InputState *in, const char *title,
                            const char *message, const char *back_label) {
  const char *labels[2] = { "Retry", back_label != NULL ? back_label : "Back" };
  int choice = ShowChoiceScreen(ctx, in, title, message, labels, 2, true);
  if (choice < 0)
    return kFlow_Quit;
  return choice == 0 ? kFlow_Retry : kFlow_Back;
}

enum {
  kMain_Single = 0,
  kMain_Host,
  kMain_Join,
  kMain_Options,
  kMain_Quit,
};

static int ScreenMain(LauncherCtx *ctx, InputState *in) {
  static const char *const kLabels[5] = { "Single Player", "Host Game", "Join Game", "Options", "Quit" };
  int selected = 0;
  for (;;) {
    uint8 *px = NULL;
    int pitch = 0;
    if (FrameBegin(ctx, &px, &pitch)) {
      DrawHeader(ctx, px, pitch, "ZELDA 3 PSP", "A Link to the Past  v" APP_VERSION);
      MenuEntry entries[5];
      memset(entries, 0, sizeof(entries));
      for (int i = 0; i < 5; i++)
        snprintf(entries[i].label, sizeof(entries[i].label), "%s", kLabels[i]);
      DrawMenuList(ctx, px, pitch, entries, 5, selected, 66, 22);
      DrawFooter(ctx, px, pitch, "Select", NULL, NULL);
      FrameEnd(ctx);
    }
    bool quit = false;
    uint32 mask = PollInput(ctx, in, &quit);
    if (quit)
      return kMain_Quit;
    if (mask & kIn_Up)
      selected = (selected + 4) % 5;
    if (mask & kIn_Down)
      selected = (selected + 1) % 5;
    if (mask & kIn_Confirm)
      return selected;
    SDL_Delay(16);
  }
}

static const char *WeatherEffectsName(uint8 value) {
  return value == kWeatherEffects_Off ? "Off" :
         value == kWeatherEffects_Reduced ? "Reduced" : "Full";
}

static void ToggleWeatherEffects(LauncherCtx *ctx) {
  ctx->options.weather_effects = (uint8)((ctx->options.weather_effects + 1) % 3);
}

static void ToggleTileRenderer(LauncherCtx *ctx) {
  ctx->options.tile_renderer = ctx->options.tile_renderer == kTileRenderer_Sdl
                              ? kTileRenderer_PspGu : kTileRenderer_Sdl;
}

static const char *TileRendererName(uint8 value) {
  return value == kTileRenderer_Sdl ? "SDL" : "GU";
}

static void ToggleOption(LauncherCtx *ctx, int row) {
  if (row == 0) {
    ctx->options.show_fps = !ctx->options.show_fps;
  }
#ifndef PSP
  else if (row == 1) {
    ctx->options.show_fps_title = !ctx->options.show_fps_title;
  } else if (row == 2) {
    ToggleWeatherEffects(ctx);
  }
#else
  else if (row == 1) {
    ToggleWeatherEffects(ctx);
  } else if (row == 2) {
    ToggleTileRenderer(ctx);
  }
#endif
}

static int ScreenOptions(LauncherCtx *ctx, InputState *in) {
  int selected = 0;
  const int count = 4;
  for (;;) {
    uint8 *px = NULL;
    int pitch = 0;
    if (FrameBegin(ctx, &px, &pitch)) {
      DrawHeader(ctx, px, pitch, "OPTIONS", "Launcher settings");
      MenuEntry entries[4];
      memset(entries, 0, sizeof(entries));
      snprintf(entries[0].label, sizeof(entries[0].label), "FPS Counter");
      snprintf(entries[0].value, sizeof(entries[0].value), "%s", ctx->options.show_fps ? "On" : "Off");
#ifndef PSP
      snprintf(entries[1].label, sizeof(entries[1].label), "FPS In Window Title");
      snprintf(entries[1].value, sizeof(entries[1].value), "%s", ctx->options.show_fps_title ? "On" : "Off");
      snprintf(entries[2].label, sizeof(entries[2].label), "Weather Effects");
      snprintf(entries[2].value, sizeof(entries[2].value), "%s", WeatherEffectsName(ctx->options.weather_effects));
      snprintf(entries[3].label, sizeof(entries[3].label), "Back");
#else
      snprintf(entries[1].label, sizeof(entries[1].label), "Weather Effects");
      snprintf(entries[1].value, sizeof(entries[1].value), "%s", WeatherEffectsName(ctx->options.weather_effects));
      snprintf(entries[2].label, sizeof(entries[2].label), "Tile Renderer");
      snprintf(entries[2].value, sizeof(entries[2].value), "%s", TileRendererName(ctx->options.tile_renderer));
      snprintf(entries[3].label, sizeof(entries[3].label), "Back");
#endif
      DrawMenuList(ctx, px, pitch, entries, count, selected, 70, 22);
      const char *desc = NULL;
      if (selected == 0)
        desc = "Show the FPS counter during gameplay.";
#ifndef PSP
      else if (selected == 1)
        desc = "Show the FPS counter in the window title.";
      else if (selected == 2)
        desc = "Starting area rain and lightning.";
#else
      else if (selected == 1)
        desc = "Starting area rain and lightning.";
      else if (selected == 2)
        desc = "GU is fast; SDL uses software tile rendering.";
#endif
      if (desc != NULL)
        DrawTextCentered(ctx, px, pitch, 52, desc, kColDim, 1);
      DrawFooter(ctx, px, pitch, selected == count - 1 ? "Back" : "Toggle", "Back", NULL);
      FrameEnd(ctx);
    }
    bool quit = false;
    uint32 mask = PollInput(ctx, in, &quit);
    if (quit)
      return kFlow_Quit;
    if (mask & kIn_Up)
      selected = (selected + count - 1) % count;
    if (mask & kIn_Down)
      selected = (selected + 1) % count;
    if (mask & kIn_Left || mask & kIn_Right) {
      if (selected < count - 1)
        ToggleOption(ctx, selected);
    }
    if (mask & kIn_Confirm) {
      if (selected == count - 1)
        return kFlow_Back;
      ToggleOption(ctx, selected);
    }
    if (mask & kIn_Back)
      return kFlow_Back;
    SDL_Delay(16);
  }
}
static void DrawLobbyPlayers(LauncherCtx *ctx, uint8 *px, int pitch, SessionRole role,
                             const SessionPeer *local, const SessionPeer *remote,
                             bool has_remote) {
  int x = 18, y = 52, w = ctx->w - 36, h = 46;
  FillRect(ctx, px, pitch, x, y, w, h, kColPanel);
  DrawRectOutline(ctx, px, pitch, x, y, w, h, kColLine);
  char line[160];
  const char *local_name = local != NULL && local->name[0] ? local->name : "Player";
  if (role == kSessionRole_Host) {
    snprintf(line, sizeof(line), "Host: %s (You)   Ready", local_name);
    DrawText(ctx, px, pitch, x + 8, y + 8, line, kColText, 1);
    if (has_remote && remote != NULL) {
      snprintf(line, sizeof(line), "Guest: %s   %s", remote->name,
               remote->ready ? "Ready" : "Not Ready");
      DrawText(ctx, px, pitch, x + 8, y + 24, line, remote->ready ? kColGreen : kColGold, 1);
    } else {
      DrawText(ctx, px, pitch, x + 8, y + 24, "Guest: Waiting for a player...", kColDim, 1);
    }
  } else {
    const char *host_name = has_remote && remote != NULL ? remote->name : "Host";
    snprintf(line, sizeof(line), "Host: %s", host_name);
    DrawText(ctx, px, pitch, x + 8, y + 8, line, kColText, 1);
    bool ready = local != NULL && local->ready;
    snprintf(line, sizeof(line), "Guest: %s (You)   %s", local_name, ready ? "Ready" : "Not Ready");
    DrawText(ctx, px, pitch, x + 8, y + 24, line, ready ? kColGreen : kColGold, 1);
  }
}

static int RunHostSession(LauncherCtx *ctx, InputState *in, SessionRole *role_out,
                          char *peer_out, size_t peer_size) {
  char err[128];
  if (!ctx->session->HostStart("Zelda3 PSP", err, sizeof(err))) {
    char msg[512];
    snprintf(msg, sizeof(msg), "Could not host a game.\n%s", err);
    return ShowSessionError(ctx, in, "HOST GAME", msg, "Back");
  }
  int selected = 0;
  char status[128];
  snprintf(status, sizeof(status), "Advertising one open slot...");
  bool guest_joined = false;
  bool start_sent = false;
  uint32 start_sent_ms = 0;
  SessionPeer guest;
  memset(&guest, 0, sizeof(guest));

  for (;;) {
    uint32 ev = ctx->session->Poll();
    if (ev & kSessionEvent_GuestJoined) {
      const SessionPeer *r = ctx->session->RemotePeer();
      if (r != NULL)
        guest = *r;
      guest.ready = false;
      guest_joined = true;
      start_sent = false;
      snprintf(status, sizeof(status), "Guest joined. Waiting for Ready.");
    }
    if (ev & kSessionEvent_GuestReady) {
      guest.ready = ctx->session->GuestReady();
      if (!start_sent) {
        snprintf(status, sizeof(status), "%s",
                 guest.ready ? "Guest is ready. Select Start Game." : "Guest is not ready.");
      }
    }
    if (ev & kSessionEvent_GuestLeft) {
      guest_joined = false;
      memset(&guest, 0, sizeof(guest));
      start_sent = false;
      ctx->session->HostReopenSlot();
      snprintf(status, sizeof(status), "Guest left. Slot reopened.");
    }
    if (ev & kSessionEvent_StartAcked) {
      *role_out = kSessionRole_Host;
      snprintf(peer_out, peer_size, "%s", guest.name);
      return kFlow_Start;
    }
    if (ev & kSessionEvent_Failed) {
      char msg[512];
      snprintf(msg, sizeof(msg), "The Ad Hoc session failed.\n%s", ctx->session->Error());
      return ShowSessionError(ctx, in, "HOST GAME", msg, "Back");
    }
    if (start_sent && SDL_GetTicks() - start_sent_ms > 8000) {
      return ShowSessionError(ctx, in, "HOST GAME",
          "The guest did not acknowledge the start request.\nSelect Retry to host again.", "Back");
    }
    const SessionPeer *rp = ctx->session->RemotePeer();
    if (guest_joined && rp != NULL) {
      guest = *rp;
      guest.ready = ctx->session->GuestReady();
    }

    bool can_start = guest_joined && guest.ready && !start_sent;
    uint8 *px = NULL;
    int pitch = 0;
    if (FrameBegin(ctx, &px, &pitch)) {
      DrawHeader(ctx, px, pitch, "HOST LOBBY", "Ad Hoc local play");
      DrawLobbyPlayers(ctx, px, pitch, kSessionRole_Host, ctx->session->LocalPeer(), &guest, guest_joined);
      DrawTextCentered(ctx, px, pitch, 106, status, kColDim, 1);
      MenuEntry entries[2];
      memset(entries, 0, sizeof(entries));
      snprintf(entries[0].label, sizeof(entries[0].label), "Start Game");
      snprintf(entries[0].value, sizeof(entries[0].value), "%s",
               start_sent ? "Starting..." : (can_start ? "" : "Waiting"));
      entries[0].disabled = !can_start;
      snprintf(entries[1].label, sizeof(entries[1].label), "Cancel");
      DrawMenuList(ctx, px, pitch, entries, 2, selected, 126, 22);
      const char *extra = ctx->session->SimulateToggleGuest != NULL ? "X: Sim guest" : NULL;
      DrawFooter(ctx, px, pitch, selected == 0 ? "Start" : "Cancel", "Cancel", extra);
      FrameEnd(ctx);
    }
    bool quit = false;
    uint32 mask = PollInput(ctx, in, &quit);
    if (quit)
      return kFlow_Quit;
    if (mask & kIn_Up)
      selected = (selected + 1) % 2;
    if (mask & kIn_Down)
      selected = (selected + 1) % 2;
    if ((mask & kIn_Alt) && ctx->session->SimulateToggleGuest != NULL)
      ctx->session->SimulateToggleGuest();
    if (mask & kIn_Back)
      return kFlow_Back;
    if (mask & kIn_Confirm) {
      if (selected == 1)
        return kFlow_Back;
      if (selected == 0 && can_start) {
        ctx->session->HostSendStart();
        start_sent = true;
        start_sent_ms = SDL_GetTicks();
        snprintf(status, sizeof(status), "Starting game... waiting for guest.");
      }
    }
    SDL_Delay(16);
  }
}

static int ScreenHostGame(LauncherCtx *ctx, InputState *in, SessionRole *role_out,
                          char *peer_out, size_t peer_size) {
  for (;;) {
    int r = RunHostSession(ctx, in, role_out, peer_out, peer_size);
    if (r == kFlow_Start)
      return r;
    ctx->session->HostStop();
    if (r != kFlow_Retry)
      return r;
  }
}
static int RunDiscovery(LauncherCtx *ctx, InputState *in, uint32 *host_id_out,
                        char *host_name_out, size_t host_name_size) {
  char err[128];
  for (;;) {
    if (!ctx->session->ScanStart(err, sizeof(err))) {
      char msg[512];
      snprintf(msg, sizeof(msg), "Could not search for games.\n%s", err);
      int r = ShowSessionError(ctx, in, "JOIN GAME", msg, "Back");
      if (r == kFlow_Retry)
        continue;
      return r;
    }
    int selected = 0;
    SessionPeer hosts[kSessionMaxHosts];
    memset(hosts, 0, sizeof(hosts));
    bool retry_scan = false;
    for (;;) {
      uint32 ev = ctx->session->Poll();
      SessionConnectState state = ctx->session->ConnectState();
      if (state == kSessionConnect_Failed || (ev & kSessionEvent_Failed)) {
        char msg[512];
        const char *e = ctx->session->Error();
        snprintf(msg, sizeof(msg), "Search failed.\n%s", e != NULL && e[0] ? e : "Check WLAN and try again.");
        ctx->session->ScanStop();
        int r = ShowSessionError(ctx, in, "JOIN GAME", msg, "Back");
        if (r == kFlow_Retry) {
          retry_scan = true;
          break;
        }
        return r;
      }
      uint8 *px = NULL;
      int pitch = 0;
      if (state == kSessionConnect_Results) {
        int host_count = ctx->session->GetHosts(hosts, kSessionMaxHosts);
        int rows = host_count + 1;
        if (selected >= rows)
          selected = rows - 1;
        if (FrameBegin(ctx, &px, &pitch)) {
          DrawHeader(ctx, px, pitch, "JOIN GAME", "Select a nearby game");
          if (host_count == 0) {
            DrawTextCentered(ctx, px, pitch, 58, "No games found.", kColDim, 1);
            DrawTextCentered(ctx, px, pitch, 72, "Start Host Game on another PSP.", kColDim, 1);
          }
          MenuEntry entries[kSessionMaxHosts + 1];
          memset(entries, 0, sizeof(entries));
          for (int i = 0; i < host_count; i++)
            snprintf(entries[i].label, sizeof(entries[i].label), "%s", hosts[i].name);
          snprintf(entries[host_count].label, sizeof(entries[host_count].label), "Refresh");
          DrawMenuList(ctx, px, pitch, entries, rows, selected, host_count == 0 ? 96 : 74, 20);
          DrawFooter(ctx, px, pitch, selected < host_count ? "Join" : "Refresh", "Back", NULL);
          FrameEnd(ctx);
        }
        bool quit = false;
        uint32 mask = PollInput(ctx, in, &quit);
        if (quit) {
          ctx->session->ScanStop();
          return kFlow_Quit;
        }
        if (mask & kIn_Up)
          selected = (selected + rows - 1) % rows;
        if (mask & kIn_Down)
          selected = (selected + 1) % rows;
        if (mask & kIn_Back) {
          ctx->session->ScanStop();
          return kFlow_Back;
        }
        if (mask & kIn_Confirm) {
          if (selected < host_count) {
            *host_id_out = hosts[selected].id;
            snprintf(host_name_out, host_name_size, "%s", hosts[selected].name);
            ctx->session->ScanStop();
            return kFlow_Start;
          }
          ctx->session->ScanStop();
          retry_scan = true;
          break;
        }
      } else {
        if (FrameBegin(ctx, &px, &pitch)) {
          DrawHeader(ctx, px, pitch, "JOIN GAME", "Scanning for hosts");
          int dots = (int)((SDL_GetTicks() / 350) % 4);
          char line[64];
          snprintf(line, sizeof(line), "Searching for nearby games%.*s", dots, "...");
          DrawTextCentered(ctx, px, pitch, 80, line, kColText, 1);
          DrawTextCentered(ctx, px, pitch, 98, "Make sure the host selected Host Game.", kColDim, 1);
          DrawFooter(ctx, px, pitch, NULL, "Cancel", NULL);
          FrameEnd(ctx);
        }
        bool quit = false;
        uint32 mask = PollInput(ctx, in, &quit);
        if (quit) {
          ctx->session->ScanStop();
          return kFlow_Quit;
        }
        if (mask & kIn_Back) {
          ctx->session->ScanStop();
          return kFlow_Back;
        }
      }
      SDL_Delay(16);
    }
    if (!retry_scan)
      return kFlow_Back;
  }
}
static int RunGuestLobby(LauncherCtx *ctx, InputState *in, const char *host_name,
                         SessionRole *role_out, char *peer_out, size_t peer_size) {
  int selected = 0;
  for (;;) {
    uint32 ev = ctx->session->Poll();
    if (ev & kSessionEvent_HostStarted) {
      ctx->session->GuestAckStart();
      *role_out = kSessionRole_Guest;
      const SessionPeer *rp = ctx->session->RemotePeer();
      snprintf(peer_out, peer_size, "%s", rp != NULL && rp->name[0] ? rp->name : host_name);
      return kFlow_Start;
    }
    if ((ev & kSessionEvent_Failed) || ctx->session->ConnectState() == kSessionConnect_Failed) {
      char msg[512];
      const char *e = ctx->session->Error();
      snprintf(msg, sizeof(msg), "The session ended.\n%s",
               e != NULL && e[0] ? e : "The host is no longer available.");
      int r = ShowSessionError(ctx, in, "GUEST LOBBY", msg, "Back");
      if (r == kFlow_Retry)
        ctx->session->Leave();
      return r;
    }
    const SessionPeer *lp = ctx->session->LocalPeer();
    const SessionPeer *rp = ctx->session->RemotePeer();
    bool local_ready = lp != NULL && lp->ready;
    uint8 *px = NULL;
    int pitch = 0;
    if (FrameBegin(ctx, &px, &pitch)) {
      DrawHeader(ctx, px, pitch, "GUEST LOBBY", host_name);
      DrawLobbyPlayers(ctx, px, pitch, kSessionRole_Guest, lp, rp, true);
      const char *status = local_ready ? "Waiting for the host to start..." : "Select Ready when you are set.";
      DrawTextCentered(ctx, px, pitch, 106, status, kColDim, 1);
      MenuEntry entries[2];
      memset(entries, 0, sizeof(entries));
      snprintf(entries[0].label, sizeof(entries[0].label), "Ready");
      snprintf(entries[0].value, sizeof(entries[0].value), "%s", local_ready ? "On" : "Off");
      snprintf(entries[1].label, sizeof(entries[1].label), "Leave");
      DrawMenuList(ctx, px, pitch, entries, 2, selected, 126, 22);
      DrawFooter(ctx, px, pitch, selected == 0 ? "Toggle" : "Leave", "Leave", NULL);
      FrameEnd(ctx);
    }
    bool quit = false;
    uint32 mask = PollInput(ctx, in, &quit);
    if (quit) {
      ctx->session->Leave();
      return kFlow_Quit;
    }
    if (mask & kIn_Up)
      selected = (selected + 1) % 2;
    if (mask & kIn_Down)
      selected = (selected + 1) % 2;
    if (mask & kIn_Back) {
      ctx->session->Leave();
      return kFlow_Back;
    }
    if (mask & kIn_Confirm) {
      if (selected == 0) {
        ctx->session->SetGuestReady(!local_ready);
      } else {
        ctx->session->Leave();
        return kFlow_Back;
      }
    }
    SDL_Delay(16);
  }
}

static int RunGuestSession(LauncherCtx *ctx, InputState *in, uint32 host_id, const char *host_name,
                           SessionRole *role_out, char *peer_out, size_t peer_size) {
  char err[128];
  if (!ctx->session->ConnectToHost(host_id, err, sizeof(err))) {
    char msg[512];
    snprintf(msg, sizeof(msg), "Could not join %s.\n%s", host_name, err);
    return ShowSessionError(ctx, in, "JOIN GAME", msg, "Back");
  }
  uint32 start_ms = SDL_GetTicks();
  for (;;) {
    uint32 ev = ctx->session->Poll();
    SessionConnectState state = ctx->session->ConnectState();
    if (state == kSessionConnect_Connected)
      break;
    if ((ev & kSessionEvent_Failed) || state == kSessionConnect_Failed) {
      char msg[512];
      const char *e = ctx->session->Error();
      snprintf(msg, sizeof(msg), "Could not join %s.\n%s", host_name,
               e != NULL && e[0] ? e : "Check that the host is still available.");
      int r = ShowSessionError(ctx, in, "JOIN GAME", msg, "Back");
      if (r == kFlow_Retry) {
        ctx->session->CancelConnect();
        return kFlow_Retry;
      }
      if (r == kFlow_Back)
        ctx->session->CancelConnect();
      return r;
    }
    uint8 *px = NULL;
    int pitch = 0;
    if (FrameBegin(ctx, &px, &pitch)) {
      DrawHeader(ctx, px, pitch, "JOIN GAME", host_name);
      int dots = (int)(((SDL_GetTicks() - start_ms) / 350) % 4);
      char line[100];
      snprintf(line, sizeof(line), "Connecting to %s%.*s", host_name, dots, "...");
      DrawTextCentered(ctx, px, pitch, 80, line, kColText, 1);
      DrawTextCentered(ctx, px, pitch, 98, "Waiting for the host to accept.", kColDim, 1);
      DrawFooter(ctx, px, pitch, NULL, "Cancel", NULL);
      FrameEnd(ctx);
    }
    bool quit = false;
    uint32 mask = PollInput(ctx, in, &quit);
    if (quit) {
      ctx->session->CancelConnect();
      return kFlow_Quit;
    }
    if (mask & kIn_Back) {
      ctx->session->CancelConnect();
      return kFlow_Back;
    }
    SDL_Delay(16);
  }
  return RunGuestLobby(ctx, in, host_name, role_out, peer_out, peer_size);
}

static int ScreenJoinGame(LauncherCtx *ctx, InputState *in, SessionRole *role_out,
                          char *peer_out, size_t peer_size) {
  for (;;) {
    uint32 host_id = 0;
    char host_name[kSessionMaxName];
    memset(host_name, 0, sizeof(host_name));
    int dr = RunDiscovery(ctx, in, &host_id, host_name, sizeof(host_name));
    if (dr != kFlow_Start)
      return dr;
    for (;;) {
      int r = RunGuestSession(ctx, in, host_id, host_name, role_out, peer_out, peer_size);
      if (r == kFlow_Start || r == kFlow_Quit)
        return r;
      if (r == kFlow_Back)
        break;
      if (r == kFlow_Retry)
        continue;
    }
  }
}
LauncherOutcome Launcher_Run(const LauncherConfig *config) {
  LauncherOutcome out;
  memset(&out, 0, sizeof(out));
  out.role = kSessionRole_None;

  LauncherCtx ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.cfg = config;
  ctx.window = config->window;
  ctx.renderer = config->renderer;
  ctx.w = config->width;
  ctx.h = config->height;
  ctx.session = Session_GetPlatformProvider();
  ctx.options = config->options;

  InputState in;
  memset(&in, 0, sizeof(in));

  if (RunSetup(&ctx, &in) != kSetup_Ready) {
    out.quit = true;
    out.options = ctx.options;
    return out;
  }

  for (;;) {
    int m = ScreenMain(&ctx, &in);
    if (m == kMain_Quit) {
      ctx.session->Leave();
      out.quit = true;
      break;
    }
    if (m == kMain_Options) {
      if (ScreenOptions(&ctx, &in) == kFlow_Quit) {
        ctx.session->Leave();
        out.quit = true;
        break;
      }
      continue;
    }
    if (m == kMain_Single) {
      out.start_game = true;
      out.role = kSessionRole_None;
      out.peer_name[0] = '\0';
      break;
    }
    if (m == kMain_Host) {
      int r = ScreenHostGame(&ctx, &in, &out.role, out.peer_name, sizeof(out.peer_name));
      if (r == kFlow_Start) {
        out.start_game = true;
        break;
      }
      if (r == kFlow_Quit) {
        ctx.session->Leave();
        out.quit = true;
        break;
      }
      ctx.session->Leave();
      continue;
    }
    if (m == kMain_Join) {
      int r = ScreenJoinGame(&ctx, &in, &out.role, out.peer_name, sizeof(out.peer_name));
      if (r == kFlow_Start) {
        out.start_game = true;
        break;
      }
      if (r == kFlow_Quit) {
        ctx.session->Leave();
        out.quit = true;
        break;
      }
      ctx.session->Leave();
      continue;
    }
  }
  out.options = ctx.options;
  return out;
}










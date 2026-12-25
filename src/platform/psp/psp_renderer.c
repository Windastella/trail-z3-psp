#include "../../util.h"
#include "psp_platform.h"

#include <assert.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <psputils.h>
#include <string.h>

#include "../../config.h"

enum {
  kPanelWidth = 480,
  kPanelHeight = 272,
  kBufferStride = 512,
  kTextureHeight = 256,
  kFrameBytes = kBufferStride * kPanelHeight * sizeof(uint16),
};

typedef struct PspVertex {
  uint16 u, v;
  int16 x, y, z;
} PspVertex;

static uint16 s_pixels[kTextureHeight * kBufferStride] __attribute__((aligned(64)));
static uint32 s_list[1024] __attribute__((aligned(64)));
static int s_width, s_height;
static bool s_display_enabled;

static bool PspRenderer_Init(SDL_Window *window) {
  (void)window;
  s_display_enabled = false;
  sceGuInit();
  sceGuStart(GU_DIRECT, s_list);
  sceGuDrawBuffer(GU_PSM_5551, NULL, kBufferStride);
  sceGuDispBuffer(kPanelWidth, kPanelHeight, (void *)kFrameBytes, kBufferStride);
  sceGuOffset(2048 - kPanelWidth / 2, 2048 - kPanelHeight / 2);
  sceGuViewport(2048, 2048, kPanelWidth, kPanelHeight);
  sceGuScissor(0, 0, kPanelWidth, kPanelHeight);
  sceGuEnable(GU_SCISSOR_TEST);
  sceGuDisable(GU_DEPTH_TEST);
  sceGuDisable(GU_BLEND);
  sceGuEnable(GU_TEXTURE_2D);
  sceGuTexMode(GU_PSM_5551, 0, 0, GU_FALSE);
  sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
  sceGuTexWrap(GU_CLAMP, GU_CLAMP);
  int filter = g_config.linear_filtering ? GU_LINEAR : GU_NEAREST;
  sceGuTexFilter(filter, filter);
  sceGuClearColor(0xff000000);
  sceGuFinish();
  sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
  return true;
}

static void PspRenderer_Destroy(void) {
  sceGuDisplay(GU_FALSE);
  sceGuTerm();
}

static void PspRenderer_BeginDraw(int width, int height, uint8 **pixels, int *pitch) {
  assert(width > 0 && width <= kBufferStride && height > 0 && height <= kTextureHeight);
  s_width = width;
  s_height = height;
  *pixels = (uint8 *)s_pixels;
  *pitch = kBufferStride * sizeof(s_pixels[0]);
}

static void PspRenderer_EndDraw(void) {
  int width = kPanelWidth, height = kPanelHeight;
  if (!g_config.ignore_aspect_ratio) {
    int scale = IntMax(1, IntMin(kPanelWidth / s_width, kPanelHeight / s_height));
    width = s_width * scale;
    height = s_height * scale;
  }
  int x = (kPanelWidth - width) / 2;
  int y = (kPanelHeight - height) / 2;

  // The PPU writes into the texture the GE reads. Publish those CPU writes
  // and invalidate cached texels before reusing the same texture address.
  int rows = s_height;
  if (g_config.linear_filtering) {
    // Clamp filtering to the active image inside the power-of-two texture.
    if (s_width < kBufferStride) {
      for (int row = 0; row < s_height; row++) {
        uint16 *line = s_pixels + row * kBufferStride;
        line[s_width] = line[s_width - 1];
      }
    }
    if (s_height < kTextureHeight) {
      memcpy(s_pixels + s_height * kBufferStride,
             s_pixels + (s_height - 1) * kBufferStride,
             kBufferStride * sizeof(s_pixels[0]));
      rows++;
    }
  }
  sceKernelDcacheWritebackRange(s_pixels, rows * kBufferStride * sizeof(s_pixels[0]));
  sceGuStart(GU_DIRECT, s_list);
  if (width != kPanelWidth || height != kPanelHeight)
    sceGuClear(GU_COLOR_BUFFER_BIT);
  sceGuTexImage(0, kBufferStride, kTextureHeight, kBufferStride, s_pixels);
  sceGuTexFlush();
  PspVertex *vertices = sceGuGetMemory(2 * sizeof(*vertices));
  vertices[0] = (PspVertex){0, 0, x, y, 0};
  vertices[1] = (PspVertex){s_width, s_height, x + width, y + height, 0};
  sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                 2, NULL, vertices);
  sceGuFinish();
  sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
  sceDisplayWaitVblankStart();
  sceGuSwapBuffers();
  if (!s_display_enabled) {
    sceGuDisplay(GU_TRUE);
    s_display_enabled = true;
  }
}

const struct RendererFuncs kPspRendererFuncs = {
  PspRenderer_Init,
  PspRenderer_Destroy,
  PspRenderer_BeginDraw,
  PspRenderer_EndDraw,
};

#include "psp_platform.h"

#ifdef PSP

#include <pspdebug.h>
#include <psppower.h>
#include <pspiofilemgr.h>
#include <pspkernel.h>
#include <pspmoduleinfo.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// SDL2main provides the module info, exit callback and main() wrapper.
// Give the main thread some extra stack headroom for the game code.
PSP_MAIN_THREAD_STACK_SIZE_KB(512);

static bool PspPlatform_DirHasAppFiles(const char *dir) {
  static const char *const kProbeFiles[] = {
    "zelda3_assets.dat", "zelda3.ini", "EBOOT.PBP", "PBOOT.PBP",
  };
  char path[600];
  for (size_t i = 0; i < sizeof(kProbeFiles) / sizeof(kProbeFiles[0]); i++) {
    snprintf(path, sizeof(path), "%s%s", dir, kProbeFiles[i]);
    FILE *f = fopen(path, "rb");
    if (f != NULL) {
      fclose(f);
      return true;
    }
  }
  return false;
}

static void PspPlatform_SetWorkingDirectory(const char *boot_path) {
  char dir[512];
  if (boot_path == NULL || boot_path[0] == '\0')
    return;

  size_t len = strlen(boot_path);
  if (len >= sizeof(dir))
    len = sizeof(dir) - 1;
  memcpy(dir, boot_path, len);
  dir[len] = '\0';

  // argv[0] is the EBOOT boot path, e.g. "ms0:/PSP/GAME/Zelda3/EBOOT.PBP"
  // (or "host0:/..." when launched over PSPLink). Switch to the directory
  // that contains it so the game's relative fopen() calls work on hardware.
  char candidate[600];
  char *slash = strrchr(dir, '/');
  if (slash != NULL) {
    *(slash + 1) = '\0';  // keep the trailing slash
    snprintf(candidate, sizeof(candidate), "%s", dir);
  } else {
    snprintf(candidate, sizeof(candidate), ".");
  }

  if (!PspPlatform_DirHasAppFiles(candidate) && boot_path[0] != '\0') {
    // The boot path may already be the directory itself.
    char as_dir[600];
    snprintf(as_dir, sizeof(as_dir), "%s%s", boot_path,
             boot_path[len - 1] == '/' ? "" : "/");
    if (PspPlatform_DirHasAppFiles(as_dir))
      snprintf(candidate, sizeof(candidate), "%s", as_dir);
  }

  if (chdir(candidate) != 0)
    sceIoChdir(candidate);
}

static SceInt64 log_start;
static bool log_enabled;

void PspPlatform_Log(const char *format, ...) {
  if (!log_enabled)
    return;
  // Close each checkpoint so a later crash cannot strand it in a stdio buffer.
  FILE *file = fopen("last-run.log", "a");
  if (!file)
    return;
  unsigned ms = (unsigned)((sceKernelGetSystemTimeWide() - log_start) / 1000);
  fprintf(file, "[%u ms] ", ms);
  va_list args;
  va_start(args, format);
  vfprintf(file, format, args);
  va_end(args);
  fputc('\n', file);
  fclose(file);
}

void PspPlatform_Init(const char *boot_path) {
  PspPlatform_SetWorkingDirectory(boot_path);
  log_start = sceKernelGetSystemTimeWide();
  FILE *file = fopen("last-run.log", "w");
  if (file) {
    fprintf(file, "Zelda 3 PSP v%s\n", APP_VERSION);
    log_enabled = fclose(file) == 0;
  }
  // Use the PSP performance clock for software PPU rendering.
  scePowerSetClockFrequency(333, 333, 166);
}

void PspPlatform_ShowError(const char *error) {
  PspPlatform_Log("Fatal: %s", error);
  pspDebugScreenInit();
  pspDebugScreenSetXY(0, 0);
  pspDebugScreenPrintf("Zelda3 PSP\n\nError: %s\n\nPress HOME to return to the XMB.\n", error);
  sceKernelDelayThread(8 * 1000 * 1000);
}

#else

void PspPlatform_Init(const char *boot_path) { (void)boot_path; }
void PspPlatform_ShowError(const char *error) { (void)error; }

#endif

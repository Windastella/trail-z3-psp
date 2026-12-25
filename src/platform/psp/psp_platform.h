#ifndef ZELDA3_PSP_PLATFORM_H_
#define ZELDA3_PSP_PLATFORM_H_

// Prepare the PSP runtime: switch to the directory containing the EBOOT so
// relative asset/config/save paths resolve, and make sure the saves folder exists.
void PspPlatform_Init(const char *boot_path);

#ifdef PSP
struct RendererFuncs;
extern const struct RendererFuncs kPspRendererFuncs;
void PspPlatform_Log(const char *format, ...) __attribute__((format(printf, 1, 2)));
#else
#define PspPlatform_Log(...) ((void)0)
#endif

// Show a fatal error message on the PSP screen before the process exits.
void PspPlatform_ShowError(const char *error);

#endif  // ZELDA3_PSP_PLATFORM_H_

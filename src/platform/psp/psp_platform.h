#ifndef ZELDA3_PSP_PLATFORM_H_
#define ZELDA3_PSP_PLATFORM_H_

// Prepare the PSP runtime: switch to the directory containing the EBOOT so
// relative asset/config/save paths resolve, and make sure the saves folder exists.
void PspPlatform_Init(const char *boot_path);

// Show a fatal error message on the PSP screen before the process exits.
void PspPlatform_ShowError(const char *error);

#endif  // ZELDA3_PSP_PLATFORM_H_

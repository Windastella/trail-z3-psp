#ifndef ZELDA3_ASSET_FILE_H_
#define ZELDA3_ASSET_FILE_H_

#include "types.h"

typedef enum AssetFileStatus {
  kAssetFile_Ok = 0,
  kAssetFile_Missing,
  kAssetFile_Invalid,
} AssetFileStatus;

// Same checks the game loader applies: signature, asset count, and every
// entry's bounds inside the file.
AssetFileStatus AssetFile_ValidateData(const uint8 *data, size_t length, const char **reason);
AssetFileStatus AssetFile_ValidateFile(const char *path, const char **reason);
bool AssetFile_Exists(const char *path);

#endif  // ZELDA3_ASSET_FILE_H_

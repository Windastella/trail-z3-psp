#include "asset_file.h"
#include "assets.h"
#include <stdio.h>
#include <string.h>

static uint32 ReadU32(const uint8 *p) {
  uint32 v;
  memcpy(&v, p, sizeof(v));
  return v;
}

AssetFileStatus AssetFile_ValidateData(const uint8 *data, size_t length, const char **reason) {
  static const char kSig[] = { kAssets_Sig };

  if (data == NULL) {
    if (reason) *reason = "Game data is missing.";
    return kAssetFile_Missing;
  }
  if (length < 16 + 32 + 32 + 8 + (size_t)kNumberOfAssets * 4) {
    if (reason) *reason = "Game data is incomplete.";
    return kAssetFile_Invalid;
  }
  if (memcmp(data, kSig, sizeof(kSig)) != 0) {
    if (reason) *reason = "Game data has an invalid signature.";
    return kAssetFile_Invalid;
  }
  if (ReadU32(data + 80) != kNumberOfAssets) {
    if (reason) *reason = "Game data has an unexpected asset count.";
    return kAssetFile_Invalid;
  }

  uint64 offset = 88 + (uint64)kNumberOfAssets * 4 + ReadU32(data + 84);
  if (offset > length) {
    if (reason) *reason = "Game data is truncated.";
    return kAssetFile_Invalid;
  }
  for (size_t i = 0; i < kNumberOfAssets; i++) {
    uint32 size = ReadU32(data + 88 + i * 4);
    offset = (offset + 3) & ~(uint64)3;
    if (offset + size > length) {
      if (reason) *reason = "Game data is corrupt.";
      return kAssetFile_Invalid;
    }
    offset += size;
  }
  if (reason) *reason = "";
  return kAssetFile_Ok;
}

bool AssetFile_Exists(const char *path) {
  FILE *f = fopen(path, "rb");
  if (f == NULL)
    return false;
  fclose(f);
  return true;
}

AssetFileStatus AssetFile_ValidateFile(const char *path, const char **reason) {
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    if (reason) *reason = "Game data is missing.";
    return kAssetFile_Missing;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    if (reason) *reason = "Unable to read game data.";
    return kAssetFile_Invalid;
  }
  long size = ftell(f);
  if (size < 0) {
    fclose(f);
    if (reason) *reason = "Unable to read game data.";
    return kAssetFile_Invalid;
  }
  if (size == 0) {
    fclose(f);
    if (reason) *reason = "Game data is incomplete.";
    return kAssetFile_Invalid;
  }
  uint8 *data = (uint8 *)malloc((size_t)size);
  if (data == NULL) {
    fclose(f);
    if (reason) *reason = "Out of memory while checking game data.";
    return kAssetFile_Invalid;
  }
  rewind(f);
  size_t got = fread(data, 1, (size_t)size, f);
  fclose(f);
  AssetFileStatus status;
  if (got != (size_t)size) {
    if (reason) *reason = "Unable to read game data.";
    status = kAssetFile_Invalid;
  } else {
    status = AssetFile_ValidateData(data, (size_t)size, reason);
  }
  free(data);
  return status;
}

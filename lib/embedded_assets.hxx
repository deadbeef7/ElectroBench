// Access to the shaders and assets packed into the executable at build time.
//
// tools/embed_assets.cxx generates build/embedded_assets/ at build time: the
// raw blob, the path/offset/size table included here, and an assembly stub
// that places the blob in the binary. Mark the shaders and assets directories
// as build prerequisites of this header's users so an edit is always packed.
#pragma once

#include <string>

struct EmbeddedAsset {
  const char *path;
  unsigned long long offset;
  unsigned long long size;
};

#if defined(__APPLE__)
extern "C" const unsigned char electrobench_embedded_blob[]
    __asm__("_electrobench_embedded_blob");
#else
extern "C" const unsigned char electrobench_embedded_blob[];
#endif

#include "../build/embedded_assets/embedded_assets_table.inc"

// Number of files and total bytes packed into the executable (printed at
// startup and used in "not packed" error messages).
inline size_t embeddedAssetCount() { return kEmbeddedAssetCount; }
inline unsigned long long embeddedAssetBytes() {
  unsigned long long total = 0;
  for (size_t i = 0; i < kEmbeddedAssetCount; i++) {
    const unsigned long long end =
        kEmbeddedAssets[i].offset + kEmbeddedAssets[i].size;
    if (end > total) total = end;
  }
  return total;
}

// Looks a logical path ("shaders/armory/uzi_frag.glsl", "assets/MP5.obj") up
// in the embedded table. Backslashes and a leading "./" are accepted.
inline const EmbeddedAsset *findEmbeddedAsset(const std::string &logicalPath) {
  std::string key = logicalPath;
  for (char &c : key) {
    if (c == '\\') c = '/';
  }
  while (key.size() > 2 && key[0] == '.' && key[1] == '/') key.erase(0, 2);
  for (size_t i = 0; i < kEmbeddedAssetCount; i++) {
    if (key == kEmbeddedAssets[i].path) return &kEmbeddedAssets[i];
  }
  return nullptr;
}

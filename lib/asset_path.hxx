// Asset path resolution shared by all three scenes.
//
// Shaders and assets are packed into the executable (lib/embedded_assets.hxx),
// so the binary works on its own. A copy on disk still wins when one exists:
// the current working directory first (repo checkout / make builds), then the
// executable's parent directory and its own directory. That keeps shader and
// asset editing instant while the embedded copy is the fallback.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#include "embedded_assets.hxx"

// opt-in tracing of every resolved asset path, see main.cxx's --trace-assets.
inline bool &assetTraceFlag() {
  static bool on = false;
  return on;
}
inline bool assetTraceSelected() { return assetTraceFlag(); }

inline bool assetFileExists(const std::string &p) {
  std::ifstream f(p, std::ios::binary);
  return f.good();
}

// Returns the first variant of the path that exists: CWD-relative, then
// relative to the executable's parent directory, then the executable's own
// directory, then the embedded copy (the logical path is returned unchanged
// for that case). Falls back to the original path so the caller reports its
// usual "file not found" error.
//
// The CWD-first order is a real trap: run the exe from a checkout that still
// holds an old shaders/ folder and THAT folder wins, silently ignoring a
// freshly copied one next to the exe. The trace exists so that is visible
// instead of inferred from a frame that matches nothing.
inline std::string resolveAssetPath(const char *path) {
  const std::string p(path);
  if (assetFileExists(p)) {
    if (assetTraceSelected()) std::printf("  asset %-34s -> %s\n", path, p.c_str());
    return p;
  }

  char *base = SDL_GetBasePath();
  if (base) {
    const std::string exeDir(base);
    SDL_free(base);
    const std::string fromParent = exeDir + "../" + p;
    if (assetFileExists(fromParent)) {
      if (assetTraceSelected()) std::printf("  asset %-34s -> %s\n", path, fromParent.c_str());
      return fromParent;
    }
    const std::string fromExeDir = exeDir + p;
    if (assetFileExists(fromExeDir)) {
      if (assetTraceSelected()) std::printf("  asset %-34s -> %s\n", path, fromExeDir.c_str());
      return fromExeDir;
    }
  }
  if (const EmbeddedAsset *e = findEmbeddedAsset(p)) {
    if (assetTraceSelected())
      std::printf("  asset %-34s -> embedded in executable (%llu bytes)\n", path, e->size);
    return p;
  }
  if (assetTraceSelected()) std::printf("  asset %-34s -> NOT FOUND\n", path);
  return p;
}

// Byte size of an ALREADY-RESOLVED path (on disk or embedded), or -1. Takes the
// resolved path rather than the logical one so a caller that prints the path
// and its size together resolves once: resolving twice would print each asset
// line twice under --trace-assets, and a diagnostic nobody can read is no
// diagnostic.
inline long assetSizeOf(const std::string &resolvedPath) {
  std::ifstream f(resolvedPath, std::ios::binary | std::ios::ate);
  if (f.good()) return static_cast<long>(f.tellg());
  if (const EmbeddedAsset *e = findEmbeddedAsset(resolvedPath))
    return static_cast<long>(e->size);
  return -1;
}

// Reads a resolved asset (disk path first, then embedded) into bytes.
inline bool readAssetBinary(const std::string &resolvedPath,
                            std::vector<unsigned char> &out) {
  std::ifstream f(resolvedPath, std::ios::binary);
  if (f.good()) {
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    f.seekg(0, std::ios::beg);
    if (size >= 0) {
      out.resize(static_cast<size_t>(size));
      if (size > 0) f.read(reinterpret_cast<char *>(out.data()), size);
      if (f.good() || f.eof()) return true;
    }
    out.clear();
  }
  if (const EmbeddedAsset *e = findEmbeddedAsset(resolvedPath)) {
    const unsigned char *begin = electrobench_embedded_blob + e->offset;
    out.assign(begin, begin + e->size);
    return true;
  }
  return false;
}

// Reads a resolved text asset (shader source) into a std::string.
inline bool readAssetText(const std::string &resolvedPath, std::string &out) {
  std::vector<unsigned char> bytes;
  if (!readAssetBinary(resolvedPath, bytes)) return false;
  out.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  return true;
}

// Same as readAssetText, but as a malloc'd NUL-terminated C string the caller
// frees with free(). Returns nullptr when the asset is missing.
inline char *readAssetTextMalloc(const char *logicalPath) {
  std::string text;
  if (!readAssetText(logicalPath, text)) return nullptr;
  char *buf = static_cast<char *>(std::malloc(text.size() + 1));
  if (!buf) return nullptr;
  std::memcpy(buf, text.data(), text.size());
  buf[text.size()] = '\0';
  return buf;
}

// =============================================================================
// ElectroBench -- PS Vita: on-disk cache of the shaders SceShaccCg compiles.
//
// The scene 1 shaders are big (a raymarched atmosphere and a full water BRDF),
// and SceShaccCg -- the console's runtime GLSL->GXM compiler -- spends a long
// time on programs that size on a 444 MHz Cortex-A9. That bill used to be paid
// on every single launch, before scene 1 could draw a frame: about two minutes
// of black screen.
//
// vitaGL can serialise an already-compiled shader (`vglGetShaderBinary`) and
// rebuild a shader handle from those bytes (`glShaderBinary`), which is the
// same program the GXM shader patcher registers. Keeping that blob on the
// memory card turns the compile into a one-time cost per shader: the next
// launch loads the program in milliseconds.
//
// A miss is harmless: the caller compiles from source as usual and the result
// is written back for the next run. A stale or damaged entry is detected (the
// blob carries a magic, a length and a checksum) and simply recompiled.
//
// The key hashes the shader source, its stage and kVersion, so editing a
// shader -- or the compiler settings it is built with -- invalidates it.
//
// Textured stages are never restored from the cache. This vitaGL builds a
// sampler list while it compiles a stage (`sceShaccCgGetParameterBufferIndex`
// plus parameter name for every parameter of class texture) and glLinkProgram
// matches the linked program's texture parameters against that list, by
// resource index and then by name, to reserve the fragment texture units. A
// blob does not carry that list, so a restored *textured* stage links but binds
// no textures and the scene draws black. A stand-in shader that declared the
// same samplers before the restore was tried and did not reproduce the list on
// hardware: scene 1, whose sea, sky and HUD stages all sample, came up black
// from the packed blobs. Those stages therefore compile from source on every
// launch; only stages without samplers are cached and packed.
//
// Blobs can also ship inside the VPK: `vita/shaders/cache/<hash>.gxp` is packed
// under app0:/shaders/cache and Load() falls back to it when the memory card
// has no entry, so a fresh install starts warm. The memory card always wins, so
// a blob the console rewrote itself is never shadowed by an older packed one.
// =============================================================================
#pragma once

#include <GL/glew.h>

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

// The host render harness builds the Vita code path (`ELECTROBENCH_VITA`) on a
// desktop compiler to check it, so the cache is gated on the console toolchain
// rather than on that define.
#if 0  // cache disabled: always compile from source, keep the prewarm bar
#define EB_SHADER_CACHE 1
#include <psp2/io/stat.h>
#endif

namespace shadercache {

// Bump when the way a shader is compiled changes without its source changing
// (compiler options, semantic binding mode, a vitaGL upgrade).
constexpr uint32_t kVersion = 1;

#ifdef EB_SHADER_CACHE

constexpr const char *kDir = "ux0:/data/ELEB00002/shaders";
constexpr const char *kPackedDir = "app0:/shaders/cache";
constexpr uint32_t kMagic = 0x58474245u;  // "EBGX"

struct Header {
  uint32_t magic;
  uint32_t version;
  uint32_t length;  // bytes of program blob that follow
  uint32_t check;   // FNV-1a of the blob
};

inline uint64_t Hash(const char *data, size_t len, GLenum stage) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  for (size_t i = 0; i < len; i++) {
    h ^= (unsigned char)data[i];
    h *= 1099511628211ull;
  }
  h ^= (uint64_t)stage;
  h *= 1099511628211ull;
  h ^= (uint64_t)kVersion;
  return h * 1099511628211ull;
}

inline uint32_t Checksum(const void *data, size_t len) {
  const unsigned char *p = (const unsigned char *)data;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; i++) {
    h ^= p[i];
    h *= 16777619u;
  }
  return h;
}

inline void EnsureDir() {
  static bool ready = false;
  if (ready) return;
  ready = true;
  sceIoMkdir("ux0:/data/ELEB00002", 0777);  // vita_main makes it too
  sceIoMkdir(kDir, 0777);
}

inline void NameFor(char *out, size_t size, const char *src, GLenum stage) {
  std::snprintf(out, size, "%016llx.gxp",
                (unsigned long long)Hash(src, std::strlen(src), stage));
}

// The memory card first, then the copy that shipped inside the VPK.
inline FILE *OpenEntry(const char *name) {
  char path[160];
  std::snprintf(path, sizeof(path), "%s/%s", kDir, name);
  if (FILE *f = std::fopen(path, "rb")) return f;
  std::snprintf(path, sizeof(path), "%s/%s", kPackedDir, name);
  return std::fopen(path, "rb");
}

inline bool HasSamplers(const char *src) {
  return std::strstr(src, "sampler") != nullptr;
}

// Rebuilds `shader` from its cached program. Returns true when the handle now
// carries a GXM program, in which case the caller must not call
// glCompileShader: the handle has no source to translate.
inline bool Load(GLuint shader, const char *src, GLenum stage) {
  // Textured stages cannot be restored (see the note above): compile them.
  if (HasSamplers(src)) return false;
  EnsureDir();
  char name[40];
  NameFor(name, sizeof(name), src, stage);
  FILE *f = OpenEntry(name);
  if (!f) return false;
  Header head;
  const bool headOk = std::fread(&head, sizeof(head), 1, f) == 1;
  if (!headOk || head.magic != kMagic || head.version != kVersion ||
      head.length < 16 || head.length > (4u << 20)) {
    std::fclose(f);
    return false;
  }
  void *blob = std::malloc(head.length);
  const size_t got = blob ? std::fread(blob, 1, head.length, f) : 0;
  std::fclose(f);
  if (!blob || got != head.length || Checksum(blob, head.length) != head.check) {
    std::free(blob);
    return false;
  }
  glShaderBinary(1, &shader, 0, blob, (GLsizei)head.length);
  std::free(blob);
  return true;
}

// Saves the program `shader` just compiled, for the next launch.
inline void Save(GLuint shader, const char *src, GLenum stage) {
  // Never write a stage Load() would refuse, it only fills the card.
  if (HasSamplers(src)) return;
  EnsureDir();
  // vitaGL ignores the buffer size it is handed and copies the whole program,
  // so the scratch is generous (the console's GXM programs are tens of KB) and
  // the length it reports is checked afterwards. One scratch serves every
  // shader, and settings never change after startup.
  static const size_t kCap = 256u << 10;
  static void *blob = nullptr;
  if (!blob) blob = std::malloc(kCap);
  if (!blob) return;
  GLsizei size = 0;
  vglGetShaderBinary(shader, (GLsizei)kCap, &size, blob);
  if (size < 16 || (size_t)size > kCap) return;
  Header head;
  head.magic = kMagic;
  head.version = kVersion;
  head.length = (uint32_t)size;
  head.check = Checksum(blob, (size_t)size);
  char name[40];
  NameFor(name, sizeof(name), src, stage);
  char path[160];
  std::snprintf(path, sizeof(path), "%s/%s", kDir, name);
  if (FILE *f = std::fopen(path, "wb")) {
    const bool ok = std::fwrite(&head, sizeof(head), 1, f) == 1 &&
                    std::fwrite(blob, 1, (size_t)size, f) == (size_t)size;
    std::fclose(f);
    if (!ok) std::remove(path);  // never leave a half-written entry behind
  }
}

// ---------------------------------------------------------------- programs
// A linked program can be cached as well (vitaGL's glGetProgramBinary /
// glProgramBinary), which restores both stages *and* the vertex attribute
// bindings the link produced. It is still subject to the sampler rule above:
// the program blob embeds the two stage blobs and glProgramBinary relinks them,
// so a restored program whose stages declare samplers comes back with no
// texture units mapped and samples nothing. Restoring the sea and the HDR
// camera that way is what turned scene 1 black while the one-sampler HUD (drawn
// last, straight into the framebuffer) still showed. Only programs whose two
// stages are sampler-free are therefore cached here; a textured pair compiles
// from source at launch, as it did before the program cache existed.
constexpr uint32_t kProgramVersion = 1;

inline bool ProgramCacheable(const char *vs, const char *fs) {
  return !HasSamplers(vs) && !HasSamplers(fs);
}

inline uint64_t ProgramHash(const char *vs, const char *fs) {
  uint64_t h = 1469598103934665603ull;
  for (const char *p = vs; *p; p++) {
    h ^= (unsigned char)*p;
    h *= 1099511628211ull;
  }
  h *= 1099511628211ull;
  for (const char *p = fs; *p; p++) {
    h ^= (unsigned char)*p;
    h *= 1099511628211ull;
  }
  h ^= (uint64_t)kProgramVersion;
  return h * 1099511628211ull;
}

inline FILE *OpenProgramEntry(const char *vs, const char *fs) {
  char name[48];
  std::snprintf(name, sizeof(name), "p%016llx.gxp",
                (unsigned long long)ProgramHash(vs, fs));
  return OpenEntry(name);
}

// Restores `prog` (a fresh program handle) from the program cache. Returns true
// only when the program reports linked, so a damaged or stale blob falls back
// to the caller's normal compile.
inline bool LoadProgram(GLuint prog, const char *vs, const char *fs) {
  // A textured program cannot be restored (see the note above); an older blob
  // on the card from a build that tried is ignored here.
  if (!ProgramCacheable(vs, fs)) return false;
  EnsureDir();
  FILE *f = OpenProgramEntry(vs, fs);
  if (!f) return false;
  Header head;
  const bool headOk = std::fread(&head, sizeof(head), 1, f) == 1;
  if (!headOk || head.magic != kMagic || head.version != kProgramVersion ||
      head.length < 16 || head.length > (8u << 20)) {
    std::fclose(f);
    return false;
  }
  void *blob = std::malloc(head.length);
  const size_t got = blob ? std::fread(blob, 1, head.length, f) : 0;
  std::fclose(f);
  if (!blob || got != head.length || Checksum(blob, head.length) != head.check) {
    std::free(blob);
    return false;
  }
  GLenum format = 0;
  glProgramBinary(prog, format, blob, (GLsizei)head.length);
  std::free(blob);
  GLint ok = GL_FALSE;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  return ok != GL_FALSE;
}

// Saves `prog` after it linked, together with the attribute bindings it was
// linked with.
inline void SaveProgram(GLuint prog, const char *vs, const char *fs) {
  // Never write a program LoadProgram() would refuse.
  if (!ProgramCacheable(vs, fs)) return;
  static const size_t kCap = 1u << 20;
  static void *blob = nullptr;
  if (!blob) blob = std::malloc(kCap);
  if (!blob) return;
  GLsizei size = 0;
  GLenum format = 0;
  glGetProgramBinary(prog, (GLsizei)kCap, &size, &format, blob);
  if (size < 16 || (size_t)size > kCap) return;
  Header head;
  head.magic = kMagic;
  head.version = kProgramVersion;
  head.length = (uint32_t)size;
  head.check = Checksum(blob, (size_t)size);
  char name[48];
  std::snprintf(name, sizeof(name), "p%016llx.gxp",
                (unsigned long long)ProgramHash(vs, fs));
  char path[192];
  std::snprintf(path, sizeof(path), "%s/%s", kDir, name);
  if (FILE *f = std::fopen(path, "wb")) {
    const bool ok = std::fwrite(&head, sizeof(head), 1, f) == 1 &&
                    std::fwrite(blob, 1, (size_t)size, f) == (size_t)size;
    std::fclose(f);
    if (!ok) std::remove(path);
  }
}


#else  // !EB_SHADER_CACHE

inline bool HasSamplers(const char *) { return false; }
inline bool Load(GLuint, const char *, GLenum) { return false; }
inline void Save(GLuint, const char *, GLenum) {}
inline bool LoadProgram(GLuint, const char *, const char *) { return false; }
inline void SaveProgram(GLuint, const char *, const char *) {}

#endif

// In-memory cache of compiled programs for a single launch. The disk cache is
// disabled, so prewarm's work would otherwise be thrown away and every scene
// would recompile everything (freezing on the large composite shader). Keeping
// the handles alive in process memory lets the scenes reuse prewarm's programs.
inline std::map<std::string, GLuint> &MemPrograms() {
  static std::map<std::string, GLuint> m;
  return m;
}
inline std::string MemKey(const char *vs, const char *fs) {
  return std::string(vs ? vs : "") + "\x1f" + std::string(fs ? fs : "");
}
inline GLuint MemLoadProgram(const char *vs, const char *fs) {
  auto &m = MemPrograms();
  auto it = m.find(MemKey(vs, fs));
  return it == m.end() ? 0u : it->second;
}
inline void MemSaveProgram(const char *vs, const char *fs, GLuint prog) {
  if (prog) MemPrograms()[MemKey(vs, fs)] = prog;
}
// Android destroys the EGL context between scenes, which invalidates every
// program handle kept here. Call this when the context goes away.
inline void MemClear() { MemPrograms().clear(); }

}  // namespace shadercache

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
// Textured stages need one extra step. This vitaGL builds a sampler list while
// it compiles a stage (`sceShaccCgGetParameterBufferIndex` + parameter name for
// every parameter of class texture) and glLinkProgram matches the linked
// program's texture parameters against that list, by resource index and then
// by name, to reserve the fragment texture units. The packed program does not
// carry the list, so a cached *textured* stage links and binds no textures --
// the scene draws black.
//
// So for a textured stage the cache first compiles a tiny stand-in that
// declares the same samplers, in the same order, and actually samples each one
// (SceShaccCg drops parameters a shader does not use). That stand-in costs a
// few milliseconds and rebuilds exactly the sampler list the real program had:
// resource indices are handed out in texture-declaration order. The cached
// program is then restored over it with glShaderBinary, which replaces the GXM
// program but leaves the sampler list alone. If the stand-in does not compile,
// Load() reports a miss and the caller compiles the real source as usual.
//
// The stand-in's own program is leaked into the shader patcher by
// glShaderBinary (it overwrites the handle's program pointer without freeing
// it). It is a handful of instructions per stage, once per launch, which is
// the price of having a sampler list at all.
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

// The host render harness builds the Vita code path (`ELECTROBENCH_VITA`) on a
// desktop compiler to check it, so the cache is gated on the console toolchain
// rather than on that define.
#if defined(ELECTROBENCH_VITA) && defined(__vita__)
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
constexpr int kMaxSamplers = 16;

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

struct SamplerInfo {
  char name[64];
  bool cube;
};

// Sampler uniforms in the order they are declared, skipping comments. That
// order is the resource-index order SceShaccCg hands out, so a stand-in that
// declares them in this order reproduces the real stage's sampler list.
inline int FindSamplers(const char *src, SamplerInfo *out, int cap) {
  int n = 0;
  for (const char *p = src; *p && n < cap;) {
    if (p[0] == '/' && p[1] == '/') {
      while (*p && *p != '\n') p++;
      continue;
    }
    if (p[0] == '/' && p[1] == '*') {
      p += 2;
      while (p[0] && !(p[0] == '*' && p[1] == '/')) p++;
      if (*p) p += 2;
      continue;
    }
    if (std::strncmp(p, "sampler", 7) == 0) {
      const bool cube = std::strncmp(p, "samplerCube", 11) == 0;
      const char *t = p + 7;
      while (*t >= '0' && *t <= '9') t++;                        // sampler2D
      while ((*t >= 'A' && *t <= 'Z') || (*t >= 'a' && *t <= 'z')) t++;
      while (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r') t++;
      size_t k = 0;
      while ((*t >= 'A' && *t <= 'Z') || (*t >= 'a' && *t <= 'z') ||
             (*t >= '0' && *t <= '9') || *t == '_') {
        if (k + 1 < sizeof(out[n].name)) out[n].name[k++] = *t;
        t++;
      }
      out[n].name[k] = '\0';
      if (k) {
        out[n].cube = cube;
        n++;
      }
      p = t;
      continue;
    }
    p++;
  }
  return n;
}

// Smallest shader SceShaccCg will compile that declares (and samples) the same
// samplers as `src`, in the same order.
inline bool BuildStub(const char *src, GLenum stage, char *out, size_t cap) {
  SamplerInfo s[kMaxSamplers];
  const int n = FindSamplers(src, s, kMaxSamplers);
  if (n <= 0) return false;
  const bool frag = stage == GL_FRAGMENT_SHADER;
  size_t len = 0;
  len += (size_t)std::snprintf(out + len, cap - len, "#version 100\n");
  if (len >= cap) return false;
  if (frag) {
    len += (size_t)std::snprintf(out + len, cap - len,
                                 "precision mediump float;\n");
    if (len >= cap) return false;
  }
  for (int i = 0; i < n; i++) {
    len += (size_t)std::snprintf(out + len, cap - len, "uniform %s %s;\n",
                                 s[i].cube ? "samplerCube" : "sampler2D",
                                 s[i].name);
    if (len >= cap) return false;
  }
  len += (size_t)std::snprintf(out + len, cap - len,
                               "void main() {\n    vec4 ebSample = vec4(0.0);\n");
  if (len >= cap) return false;
  for (int i = 0; i < n; i++) {
    len += (size_t)std::snprintf(out + len, cap - len, "    ebSample += %s(%s, %s);\n",
                                 s[i].cube ? "textureCube" : "texture2D", s[i].name,
                                 s[i].cube ? "vec3(0.0)" : "vec2(0.0)");
    if (len >= cap) return false;
  }
  len += (size_t)std::snprintf(out + len, cap - len, "    %s = ebSample;\n}\n",
                               frag ? "gl_FragColor" : "gl_Position");
  return len < cap;
}

// Rebuilds `shader` from its cached program. Returns true when the handle now
// carries a GXM program, in which case the caller must not call
// glCompileShader: the handle has no source to translate.
inline bool Load(GLuint shader, const char *src, GLenum stage) {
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
  if (HasSamplers(src)) {
    // Rebuild the sampler list the blob does not carry (see the note above),
    // then let the real program take the handle back.
    char stub[4096];
    if (!BuildStub(src, stage, stub, sizeof(stub))) {
      std::free(blob);
      return false;
    }
    const char *stubSrc = stub;
    glShaderSource(shader, 1, &stubSrc, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      // The stand-in did not compile: the caller's normal compile is the
      // fallback, and it rewrites this entry for the next launch.
      std::free(blob);
      return false;
    }
  }
  glShaderBinary(1, &shader, 0, blob, (GLsizei)head.length);
  std::free(blob);
  return true;
}

// Saves the program `shader` just compiled, for the next launch.
inline void Save(GLuint shader, const char *src, GLenum stage) {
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

#else  // !EB_SHADER_CACHE

inline bool Load(GLuint, const char *, GLenum) { return false; }
inline void Save(GLuint, const char *, GLenum) {}

#endif

}  // namespace shadercache

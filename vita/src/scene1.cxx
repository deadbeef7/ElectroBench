// ElectroBench — the ocean scene of the single ElectroBench binary: a
// recreation of the 3DMark2001 SE pixel shader 1.4 workload
// (sea + sky + clouds + reflections) on OpenGL 3.3 core.
//
// This translation unit is NOT a program of its own. It exports
// RunOceanScene(), which main.cxx calls as the first scene of the one and
// only ElectroBench executable (the same in-process SDL session; no second
// binary, no child process).
//

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <GL/glew.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>

#include "../lib/asset_path.hxx"

extern bool gWindowedMode;
#include "font_atlas.hxx" // shared HUD font data and atlas layout
#include "jobs.hxx"      // startup CPU work on the spare cores (see Setup)
#include "post.hxx"      // shared HDR camera (see its header for what it replaces)
#include "prewarm.hxx"     // first-launch shader compile screen
#include "frame_stats.hxx" // frame-time percentiles and the GPU timer
#include "shader_cache.hxx" // Vita: GXM programs compiled once, then loaded from disk


#define NAME "ElectroBench - Scene 1"
#define WIDTH 1366
#define HEIGHT 768
#define BENCH_MILLISECONDS 45000 // 45 s like the original ElectroBench

#ifdef ELECTROBENCH_VITA
// 288² instead of 384², and warped (see BuildSeaMesh): the console pays for every
// vertex twice, once here and once displaced in the vertex shader, and the outer
// half of this patch is sub-pixel at an eye height of 7.5 m in any case.
static const int kSeaResolution = 288;
#else
static const int kSeaResolution = 384;   // vertices per side of the ocean grid (2.25x the
                                         // vertex count of 256 — pushed for realism)
#endif
static const float kSeaSize = 4096.0f;   // world size of the ocean patch: reaches past the
#ifndef ELECTROBENCH_VITA
// The reflection probe renders the raymarched sky into six faces every time it
// refreshes, so its size is a per-frame cost, not just a quality knob: at 768²
// the probe was several times the work of the visible frame. The sky it mirrors
// is smooth, so 256² (linearly filtered, no mip chain) is indistinguishable in
// the sea and costs a sixteenth as much, which also keeps the cube's render
// target well away from the memory a 4 GB phone has to spare.
static const int kEnvMapSize = 256;
#endif
static const int kNoiseSize = 256;       // fBm noise texture size
static const int kRippleSize = 256;      // ripple gradient texture size
#define MAX_CLOUDS 9                     // must match sky_frag.glsl and sea_frag.glsl

static const float kCloudAzim[MAX_CLOUDS] = {0.18f, 0.88f, 1.75f, 2.65f, 3.75f, 4.65f, 5.75f, 0.30f, 0.80f};
static const float kCloudElev[MAX_CLOUDS] = {0.190f, 0.300f, 0.250f, 0.380f, 0.220f, 0.330f, 0.160f, 0.420f, 0.465f};
static const float kCloudRad[MAX_CLOUDS]  = {0.048f, 0.037f, 0.030f, 0.043f, 0.027f, 0.036f, 0.050f, 0.026f, 0.030f};
static const float kCloudStretch[MAX_CLOUDS] = {3.3f, 2.4f, 2.1f, 2.8f, 2.2f, 2.3f, 3.6f, 4.6f, 4.2f};
static const float kSkyZenith[3]  = {0.012f, 0.016f, 0.048f}; // deep blue-black overhead
static const float kSkyMid[3]     = {0.028f, 0.022f, 0.048f}; // dark slatemauve mid sky
static const float kSkyHorizon[3] = {0.115f, 0.055f, 0.062f}; // warm maroon horizon band
static const int kFoamSize = 256;        // foam texture size


static const float kCloudDrift[MAX_CLOUDS] = {-0.0025f, 0.0032f, -0.0018f, 0.0022f, -0.0027f, 0.0015f, 0.0020f, -0.0015f, 0.0012f};
static float gCloudAzimDrift[MAX_CLOUDS];

static float gCloudPhase[MAX_CLOUDS];
static void UpdateCloudAzim(float t) {
  for (int i = 0; i < MAX_CLOUDS; i++) {
    gCloudAzimDrift[i] = kCloudAzim[i] + kCloudDrift[i] * t;
    gCloudPhase[i] = gCloudAzimDrift[i] * 9.0f;
  }
}

// ------------------------------------------------------------ tiny math utils
struct Vec3 {
  float x, y, z;
};

static inline Vec3 Vec3Add(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 Vec3Sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline Vec3 Vec3Scale(const Vec3 &a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float Vec3Dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 Vec3Cross(const Vec3 &a, const Vec3 &b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static inline Vec3 Vec3Normalize(const Vec3 &v) {
  float len = std::sqrt(Vec3Dot(v, v));
  if (len <= 1e-8f) return {0.0f, 0.0f, 0.0f};
  return {v.x / len, v.y / len, v.z / len};
}

// Column-major 4x4 matrices (OpenGL convention).
using Mat4 = std::array<float, 16>;

static void Mat4Identity(Mat4 &m) { m.fill(0.0f); m[0] = m[5] = m[10] = m[15] = 1.0f; }

static void Mat4Multiply(Mat4 &out, const Mat4 &a, const Mat4 &b) {
  Mat4 r;
  for (int c = 0; c < 4; c++)
    for (int row = 0; row < 4; row++) {
      float s = 0.0f;
      for (int k = 0; k < 4; k++) s += a[k * 4 + row] * b[c * 4 + k];
      r[c * 4 + row] = s;
    }
  out = r;
}

static void Mat4Perspective(Mat4 &m, float fovYDeg, float aspect, float zNear, float zFar) {
  m.fill(0.0f);
  float f = 1.0f / std::tan(fovYDeg * 3.14159265358979f / 360.0f);
  m[0] = f / aspect;
  m[5] = f;
  m[10] = (zFar + zNear) / (zNear - zFar);
  m[11] = -1.0f;
  m[14] = (2.0f * zFar * zNear) / (zNear - zFar);
}

static void Mat4LookAt(Mat4 &m, const Vec3 &eye, const Vec3 &center, const Vec3 &up) {
  Vec3 f = Vec3Normalize(Vec3Sub(center, eye)); // forward
  Vec3 s = Vec3Normalize(Vec3Cross(f, up));     // right
  Vec3 u = Vec3Cross(s, f);                     // corrected up basis
  Mat4Identity(m);
  m[0] = s.x;   m[4] = s.y;   m[8]  = s.z;
  m[1] = u.x;   m[5] = u.y;   m[9]  = u.z;
  m[2] = -f.x;  m[6] = -f.y;  m[10] = -f.z;
  m[12] = -Vec3Dot(s, eye);
  m[13] = -Vec3Dot(u, eye);
  m[14] = Vec3Dot(f, eye);
}

// --------------------------------------------------------------- file helpers
static char *ReadTextFile(const char *filename) {
  FILE *f = std::fopen(filename, "rb");
  if (!f) return nullptr;
  std::fseek(f, 0, SEEK_END);
  long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  char *buf = (char *)std::malloc((size_t)size + 1);
  size_t rd = std::fread(buf, 1, (size_t)size, f);
  buf[rd] = '\0';
  std::fclose(f);
  return buf;
}

static double NowSeconds() {
  return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

// ------------------------------------------------------------ shader plumbing
#if defined(__ANDROID__)
void PortLog(const char *fmt, ...);  // android/jni/android_sdl.cxx
#define SCENE1_LOG(...) PortLog(__VA_ARGS__)
#elif defined(ELECTROBENCH_VITA)
void VitaLog(const char *fmt, ...);
#define SCENE1_LOG(...) VitaLog(__VA_ARGS__)
#else
#define SCENE1_LOG(...) ((void)0)
#endif

#if defined(__ANDROID__)
void PortSetPhase(const char *phase);  // android/jni/android_sdl.cxx
#define SCENE1_PHASE(p) PortSetPhase(p)
#else
#define SCENE1_PHASE(p) ((void)0)
#endif

struct Program {
  GLuint handle = 0;
  std::vector<std::pair<std::string, GLint>> uniforms;

  GLint loc(const char *name) {
    for (auto &u : uniforms)
      if (u.first == name) return u.second;
    GLint l = glGetUniformLocation(handle, name);
    uniforms.emplace_back(name, l);
    return l;
  }
};

static GLuint CompileShader(GLenum type, const char *src, const char *name,
                            bool *okOut = nullptr, bool reuseCache = true,
                            bool *cachedOut = nullptr) {
  GLuint sh = glCreateShader(type);
  const double started = NowSeconds();
  // The Vita recompiled these programs from scratch on every launch, which for
  // the two scene 1 shaders meant minutes of black screen before the first
  // frame. A cached GXM program skips SceShaccCg entirely.
  if (reuseCache && shadercache::Load(sh, src, type)) {
    if (okOut) *okOut = true;
    if (cachedOut) *cachedOut = true;
    SCENE1_LOG("scene1: shader %s loaded from cache (%.0f ms)", name,
               (NowSeconds() - started) * 1000.0);
    return sh;
  }
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = GL_FALSE;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  const double ms = (NowSeconds() - started) * 1000.0;
  if (!ok) {
    char log[4096];
    glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
    std::fprintf(stderr, "%s shader (%s) failed to compile:\n%s\n",
                 type == GL_VERTEX_SHADER ? "Vertex" : "Fragment", name, log);
    SCENE1_LOG("scene1: %s shader %s failed to compile after %.0f ms",
               type == GL_VERTEX_SHADER ? "vertex" : "fragment", name, ms);
    SCENE1_LOG("scene1: %s", log);
  } else {
    shadercache::Save(sh, src, type);
    SCENE1_LOG("scene1: %s shader %s compiled in %.0f ms (%s)",
               type == GL_VERTEX_SHADER ? "vertex" : "fragment", name, ms,
               shadercache::HasSamplers(src)
                   ? "textured - stage cache skips it, the program is cached instead"
                   : "saved for the next launch");
  }
  if (okOut) *okOut = ok != GL_FALSE;
  return sh;
}

#ifdef ELECTROBENCH_VITA
static bool ProgramIsLinked(const Program &p) {
  if (!p.handle) return false;
  GLint ok = GL_FALSE;
  glGetProgramiv(p.handle, GL_LINK_STATUS, &ok);
  return ok != GL_FALSE;
}
#endif

static Program LinkProgram(const char *vsPath, const char *fsPath) {
  Program p;
  char *vs = ReadTextFile(vsPath);
  char *fs = ReadTextFile(fsPath);
  if (!vs || !fs) {
    std::fprintf(stderr, "Cannot read shaders %s / %s (run from the repo root)\n", vsPath, fsPath);
    SCENE1_LOG("scene1: cannot read shaders %s / %s", vsPath, fsPath);
    std::exit(EXIT_FAILURE);
  }
  // A whole-program blob restores both stages and the attribute bindings the
  // link produced, so a warm cache skips the compiles entirely.
  p.handle = glCreateProgram();
  if (p.handle && shadercache::LoadProgram(p.handle, vs, fs)) {
    SCENE1_LOG("scene1: program %s + %s from the program cache", vsPath, fsPath);
    std::free(vs);
    std::free(fs);
    return p;
  }
  if (p.handle) glDeleteProgram(p.handle);
  p.handle = 0;
  // A program rebuilt from the cache that will not link means the entry is
  // unusable (a stale blob, a different compiler): compile both stages from
  // source once, which also rewrites the cache, rather than losing the scene.
  for (int attempt = 0; attempt < 2; attempt++) {
    bool vertexOk = false, fragmentOk = false;
    bool vertexCached = false, fragmentCached = false;
    const bool reuseCache = attempt == 0;
    GLuint v = CompileShader(GL_VERTEX_SHADER, vs, vsPath, &vertexOk, reuseCache,
                             &vertexCached);
    GLuint f = CompileShader(GL_FRAGMENT_SHADER, fs, fsPath, &fragmentOk, reuseCache,
                             &fragmentCached);
    // vitaGL's glLinkProgram walks the compiled GXP program's parameter list
    // without checking that compilation produced one. When SceShaccCg rejects a
    // shader the GXP pointer is NULL and that walk data-aborts inside sceGxm, so
    // check the compile result here and let the caller take its fallback. A
    // shader rebuilt from the cache counts as compiled: it already carries a
    // registered GXM program, it simply has no COMPILE_STATUS to report.
    if (!vertexOk || !fragmentOk) {
      SCENE1_LOG("scene1: not linking %s + %s: the %s shader did not compile",
                 vsPath, fsPath, !vertexOk ? "vertex" : "fragment");
      glDeleteShader(v);
      glDeleteShader(f);
      break;
    }
    p.handle = glCreateProgram();
    glAttachShader(p.handle, v);
    glAttachShader(p.handle, f);
    glLinkProgram(p.handle);
    GLint ok = GL_FALSE;
    glGetProgramiv(p.handle, GL_LINK_STATUS, &ok);
    glDeleteShader(v);
    glDeleteShader(f);
    if (ok) {
      SCENE1_LOG("scene1: program %s + %s compiled from source and saved", vsPath, fsPath);
      shadercache::SaveProgram(p.handle, vs, fs);
      break;
    }
    char log[4096];
    glGetProgramInfoLog(p.handle, sizeof(log), nullptr, log);
    std::fprintf(stderr, "Program %s/%s failed to link:\n%s\n", vsPath, fsPath, log);
    SCENE1_LOG("scene1: program %s + %s failed to link", vsPath, fsPath);
    SCENE1_LOG("scene1: %s", log);
    glDeleteProgram(p.handle);
    p.handle = 0;
    if (!vertexCached && !fragmentCached) break;
    SCENE1_LOG("scene1: %s + %s came from the shader cache - recompiling from source",
               vsPath, fsPath);
  }
  std::free(vs);
  std::free(fs);
  return p;
}

static float xf_mod(float x, float m);
static float yf_mod(float y, float m);

static float Hash01(int x, int y, int seed) {
  unsigned int h = (unsigned int)(x * 374761393u + y * 668265263u + seed * 1442695041u);
  h = (h ^ (h >> 13)) * 1274126177u;
  h = h ^ (h >> 16);
  return (h & 0x7fffffffu) / (float)0x7fffffffu;
}

static float ValueNoise(float u, float v, int seed) {
  float x = u, y = v;
  int xi = (int)std::floor(x), yi = (int)std::floor(y);
  float xf = x - (float)xi, yf = y - (float)yi;
  float u2 = xf * xf * (3.0f - 2.0f * xf);
  float v2 = yf * yf * (3.0f - 2.0f * yf);
  float a = Hash01(xi, yi, seed),     b = Hash01(xi + 1, yi, seed);
  float c = Hash01(xi, yi + 1, seed), d = Hash01(xi + 1, yi + 1, seed);
  return a + (b - a) * u2 + (c - a) * v2 + (a - b - c + d) * u2 * v2;
}

static float TileableFbm(float u, float v, int octaves, float baseFreq, int seed) {
  // Tileable in [0,1) by sampling the noise on a torus through 4 blends.
  float sum = 0.0f, amp = 0.5f, freq = baseFreq;
  for (int o = 0; o < octaves; o++) {
    float x = u * freq, y = v * freq;
    float n00 = ValueNoise(x, y, seed);
    float n10 = ValueNoise(x - freq, y, seed);
    float n01 = ValueNoise(x, y - freq, seed);
    float n11 = ValueNoise(x - freq, y - freq, seed);
    float bx = xf_mod(x, freq), by = yf_mod(y, freq);
    float nx = n00 + (n10 - n00) * bx;
    float ny = n01 + (n11 - n01) * bx;
    float n = nx + (ny - nx) * by;
    sum += n * amp;
    amp *= 0.5f;
    freq *= 2.0f;
  }
  return sum;
}

static float xf_mod(float x, float m) { float t = x / m; return (t - std::floor(t)) * m; }
static float yf_mod(float y, float m) { float t = y / m; return (t - std::floor(t)) * m; }
static void FillRippleData(std::vector<unsigned char> *out) {
  std::vector<unsigned char> &px = *out;
  px.resize((size_t)kRippleSize * kRippleSize * 2);
  for (int y = 0; y < kRippleSize; y++) {
    for (int x = 0; x < kRippleSize; x++) {
      float u = x / (float)kRippleSize, v = y / (float)kRippleSize;
      float a = TileableFbm(u, v, 4, 3.0f, 11) - 0.5f;
      float b = TileableFbm(u, v, 4, 3.0f, 71) - 0.5f;
      float a2 = TileableFbm(u + 0.37f, v + 0.19f, 4, 6.0f, 23) - 0.5f;
      float b2 = TileableFbm(u + 0.61f, v + 0.44f, 4, 6.0f, 37) - 0.5f;
      px[(y * kRippleSize + x) * 2 + 0] = (unsigned char)std::lround(std::fmin(1.0f, std::fmax(0.0f, 0.5f + a + a2 * 0.5f)) * 255.0f);
      px[(y * kRippleSize + x) * 2 + 1] = (unsigned char)std::lround(std::fmin(1.0f, std::fmax(0.0f, 0.5f + b + b2 * 0.5f)) * 255.0f);
    }
  }
}

static GLuint UploadRippleTexture(const std::vector<unsigned char> &px) {
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, kRippleSize, kRippleSize, 0, GL_RG, GL_UNSIGNED_BYTE, px.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glGenerateMipmap(GL_TEXTURE_2D);
  return tex;
}

// RGBA fBm noise for the cloud shader (R/G used as two independent fields).
static void FillNoiseData(std::vector<unsigned char> *out) {
  std::vector<unsigned char> &px = *out;
  px.resize((size_t)kNoiseSize * kNoiseSize * 4);
  for (int y = 0; y < kNoiseSize; y++) {
    for (int x = 0; x < kNoiseSize; x++) {
      float u = x / (float)kNoiseSize, v = y / (float)kNoiseSize;
      float r = TileableFbm(u, v, 2, 4.0f, 101);
      float g = TileableFbm(u, v, 2, 6.0f, 202);
      px[(y * kNoiseSize + x) * 4 + 0] = (unsigned char)std::lround(r * 255.0f);
      px[(y * kNoiseSize + x) * 4 + 1] = (unsigned char)std::lround(g * 255.0f);
      px[(y * kNoiseSize + x) * 4 + 2] = (unsigned char)std::lround(r * g * 255.0f);
      px[(y * kNoiseSize + x) * 4 + 3] = 255;
    }
  }
}

static GLuint UploadNoiseTexture(const std::vector<unsigned char> &px) {
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kNoiseSize, kNoiseSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glGenerateMipmap(GL_TEXTURE_2D);
  return tex;
}

// Grayscale foam / wave-detail texture.
static void FillFoamData(std::vector<unsigned char> *out) {
  std::vector<unsigned char> &px = *out;
  px.resize((size_t)kFoamSize * kFoamSize * 4);
  for (int y = 0; y < kFoamSize; y++) {
    for (int x = 0; x < kFoamSize; x++) {
      float u = x / (float)kFoamSize, v = y / (float)kFoamSize;
      float n = TileableFbm(u, v, 5, 8.0f, 303);
      float streak = TileableFbm(u * 0.4f, v, 4, 5.0f, 404);
      float val = std::fmin(1.0f, std::fmax(0.0f, n * 0.65f + streak * 0.55f));
      unsigned char c = (unsigned char)std::lround(val * 255.0f);
      px[(y * kFoamSize + x) * 4 + 0] = c;
      px[(y * kFoamSize + x) * 4 + 1] = c;
      px[(y * kFoamSize + x) * 4 + 2] = c;
      px[(y * kFoamSize + x) * 4 + 3] = 255;
    }
  }
}

static GLuint UploadFoamTexture(const std::vector<unsigned char> &px) {
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kFoamSize, kFoamSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glGenerateMipmap(GL_TEXTURE_2D);
  return tex;
}

// ------------------------------------------------------------ geometry + glbin
struct Mesh {
  GLuint vao = 0;
  GLuint vbo = 0;
  int indexCount = 0;
  GLenum mode = GL_TRIANGLES;
};

static Mesh gSeaMesh, gDomeMesh;
static GLuint gEmptyVao = 0;

// The grid is uniform everywhere but on the Vita, where it is warped: nodes
// crowd around the stretch of water the shot is framed on and stretch out to the
// patch's rim, where one cell covers a fraction of a pixel. That is where the
// old uniform grid spent most of its vertices, and the warp lets the Vita draw
// 44% fewer of them while resolving the crests near the camera several times
// finer. Every node carries the size of its own cell, because the vertex stage
// band-limits waves against the grid and one global cell size would throw away
// the near detail the warp just bought.
#ifdef ELECTROBENCH_VITA
static const float kWarpCentreX = 52.0f, kWarpCentreZ = 6.0f;  // the dolly's own run
#endif
static void BuildSeaMesh() {
  const int res = kSeaResolution;
  const float size = kSeaSize;
  const int quads = res - 1;
  std::vector<float> coords((size_t)res), cells((size_t)res);
  for (int i = 0; i < res; i++) {
    const float u = 2.0f * (float)i / (float)quads - 1.0f;
#ifdef ELECTROBENCH_VITA
    float w = std::pow(std::fabs(u), 1.7f);
    if (u < 0.0f) w = -w;
    coords[(size_t)i] = 0.5f * size * w;
#else
    coords[(size_t)i] = 0.5f * size * u;
#endif
  }
  for (int i = 0; i < res; i++) {
    const float back = std::fabs(coords[(size_t)i] -
                                 coords[(size_t)(i > 0 ? i - 1 : i)]);
    const float fwd = std::fabs(coords[(size_t)(i + 1 < res ? i + 1 : i)] -
                                coords[(size_t)i]);
    cells[(size_t)i] = back > fwd ? back : fwd;
  }
  std::vector<float> verts;
  std::vector<unsigned int> idx;
  verts.reserve((size_t)res * res * 3);
  idx.reserve((size_t)quads * quads * 6);
  for (int z = 0; z < res; z++) {
    for (int x = 0; x < res; x++) {
      float fx = coords[(size_t)x];
      float fz = coords[(size_t)z];
#ifdef ELECTROBENCH_VITA
      fx += kWarpCentreX;
      fz += kWarpCentreZ;
#endif
      verts.push_back(fx);
      verts.push_back(fz);
      verts.push_back(cells[(size_t)x] > cells[(size_t)z] ? cells[(size_t)x]
                                                         : cells[(size_t)z]);
    }
  }
  for (int z = 0; z < quads; z++)
    for (int x = 0; x < quads; x++) {
      unsigned int i0 = (unsigned int)(z * res + x);
      idx.push_back(i0); idx.push_back(i0 + res); idx.push_back(i0 + 1);
      idx.push_back(i0 + 1); idx.push_back(i0 + res); idx.push_back(i0 + res + 1);
    }
  gSeaMesh.indexCount = (int)idx.size();
  std::printf("scene1: sea grid %dx%d, %d vertices, %d triangles\n", res, res,
              (int)(verts.size() / 3), gSeaMesh.indexCount / 3);
  std::fflush(stdout);
  glGenVertexArrays(1, &gSeaMesh.vao);
  glGenBuffers(1, &gSeaMesh.vbo);
  glBindVertexArray(gSeaMesh.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gSeaMesh.vbo);
  glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
  GLuint ebo;
  glGenBuffers(1, &ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0); // aXZ
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(1); // aCell
  glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)(2 * sizeof(float)));
  glBindVertexArray(0);
  (void)ebo; // owned by the VAO
}

static void BuildDomeMesh() {
#ifdef ELECTROBENCH_VITA
  // The sky behind it is raymarched per pixel; the sphere just has to cover the
  // frame, and 48 x 24 does that with 2,300 triangles instead of 5,200.
  const int seg = 48, rings = 24;
#else
  const int seg = 72, rings = 36; // full sphere; enough for the sun disc
#endif
  std::vector<float> verts;
  std::vector<unsigned int> idx;
  for (int r = 0; r <= rings; r++) {
    float phi = (float)r / rings * 3.14159265f;
    float cy = std::cos(phi);   // +1 (top) -> -1 (bottom)
    float cr = std::sin(phi);   // horizontal radius, 0 -> 1 -> 0
    for (int s = 0; s <= seg; s++) {
      float th = (float)s / seg * 3.14159265f * 2.0f;
      verts.push_back(cr * std::cos(th));
      verts.push_back(cy);
      verts.push_back(cr * std::sin(th));
    }
  }
  for (int r = 0; r < rings; r++)
    for (int s = 0; s < seg; s++) {
      unsigned int i0 = (unsigned int)(r * (seg + 1) + s);
      unsigned int i1 = i0 + (unsigned int)(seg + 1);
      idx.push_back(i0); idx.push_back(i0 + 1); idx.push_back(i1);
      idx.push_back(i0 + 1); idx.push_back(i1 + 1); idx.push_back(i1);
    }
  gDomeMesh.indexCount = (int)idx.size();
  glGenVertexArrays(1, &gDomeMesh.vao);
  glGenBuffers(1, &gDomeMesh.vbo);
  glBindVertexArray(gDomeMesh.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gDomeMesh.vbo);
  glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
  GLuint ebo;
  glGenBuffers(1, &ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
  glBindVertexArray(0);
  (void)ebo;
}

// ----------------------------------------------------------- camera + state
static SDL_Window *gWindow = nullptr;
static SDL_GLContext gContext = nullptr;
static int gWindowWidth = WIDTH, gWindowHeight = HEIGHT;

static Program gSeaProg, gSkyProg, gHudProg;
static GLuint gRippleTex = 0, gNoiseTex = 0, gFoamTex = 0, gFontTex = 0;
static GLuint gEnvCube = 0, gEnvFbo = 0, gEnvDepth = 0;
// Whether the reflection probe's cube is actually renderable on this driver.
// When it is not, the sea falls back to its analytic dusk sky instead of
// sampling a texture that was never written.
static bool gEnvCubeReady = false;

static Vec3 gSunDir = {0.824f, 0.287f, 0.489f};

static Vec3 gCamPos = {0.0f, 7.0f, 0.0f};
static float gCamYaw = 0.0f, gCamPitch = -0.05f;
static bool gAutoCam = true;

static int gCurrentScroll = 10;

static double gStartTime = 0.0;
static double gSceneTime = 0.0;


static bool gResultsShown = false;
static double gResultsElapsed = 0.0, gResultsFps = 0.0, gResultsScore = 0.0;
static double gResultsShownAt = 0.0;

static const double kResultsScreenSeconds = 12.0;
static const char *gSceneName = "Scene 1";
double gFusedTideScore = 0.0;
static bool gFusedDone = false;
static bool gStandaloneScene = false;
static int gFrame = 0, gFps = 0, gFrameAccum = 0;
static double gFpsTimer = 0.0;
static framestats::Stats gStats;
static framestats::GpuTimer gGpu;
static double gSmoothFps = 0.0;

static bool gQuit = false;

static const char *gScreenshotPath = nullptr; // current capture target
static std::vector<float> gShotTimes;         // seconds at which to capture
static size_t gNextShot = 0;
static int gWindowWidthOverride = 0;          // --width, 0 = full resolution
static bool gDumpEnv = false;                 // --dump-env: write cubemap faces to /tmp once
static bool gDumpEnvDone = false;

static GLuint gHudVao = 0, gHudVbo = 0;
static int gHudQuadCount = 0;

// The auto camera is an out-and-back move, not an endless orbit: one lap
// dollies straight forward along the reference view, turns left in place, then
// eases both back to the pose the shot is framed from. Every lap therefore
// begins and ends on the same reference framing instead of chasing its own
// tail around the scene.
static float Smooth01(float x) {
  if (x < 0.0f) x = 0.0f;
  if (x > 1.0f) x = 1.0f;
  return x * x * (3.0f - 2.0f * x);
}

static void UpdateAutoCamera(float t) {
  const float kCycle = 26.0f;                            // lap: forward, turn, restore
  const float kForward = 24.0f;                          // units pushed towards the sun
  const float kTurnLeft = 0.38f;                         // ~22 deg of yaw
  const float kEyeX = 42.0f, kEyeY = 7.5f, kEyeZ = 0.0f; // the reference pose

  float ph = (float)std::fmod((double)t, (double)kCycle);
  if (ph < 0.0f) ph += kCycle;

  float forward = 0.0f, left = 0.0f;
  if (ph < 9.0f) {
    forward = Smooth01(ph / 9.0f);                    // 0-9s: move forward
  } else if (ph < 16.0f) {
    forward = 1.0f;
    left = Smooth01((ph - 9.0f) / 7.0f);              // 9-16s: turn left, in place
  } else {
    float back = Smooth01((ph - 16.0f) / (kCycle - 16.0f));
    forward = 1.0f - back;                            // 16-26s: restore both
    left = 1.0f - back;
  }

  float yawSun = std::atan2(gSunDir.x, gSunDir.z);
  float yaw = yawSun + left * kTurnLeft;
  const float pitch = 0.030f; // horizon high in frame: sky ~25%, sea ~75%

  gCamPos.x = kEyeX + std::sin(yawSun) * kForward * forward;
  gCamPos.y = kEyeY;
  gCamPos.z = kEyeZ + std::cos(yawSun) * kForward * forward;

  Vec3 fwd = {std::sin(yaw) * std::cos(pitch), std::sin(pitch),
              std::cos(yaw) * std::cos(pitch)};
  gCamYaw = std::atan2(fwd.x, fwd.z);
  gCamPitch = std::asin(fwd.y);
}

static Vec3 OrbitCamPos() {
  float cx = gCamPitch * 3.14159265f / 180.0f;
  float cy = gCamYaw;
  float d = (float)gCurrentScroll * 1.6f + 8.0f;
  Vec3 pos;
  pos.x = gCamPos.x + std::sin(cy) * std::cos(cx) * d;
  pos.y = gCamPos.y + std::sin(cx) * d + 3.0f;
  pos.z = gCamPos.z + std::cos(cy) * std::cos(cx) * d;
  if (pos.y < 2.5f) pos.y = 2.5f; // never dive under the bigger swell
  return pos;
}

static void CreateEnvResources() {
#ifdef ELECTROBENCH_VITA
  glGenTextures(1, &gEnvCube);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  const unsigned char black[4] = {0, 0, 0, 255};
  for (int i = 0; i < 6; i++)
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA, 1, 1, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, black);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#else
  glGenTextures(1, &gEnvCube);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  for (int i = 0; i < 6; i++)
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA16F, kEnvMapSize, kEnvMapSize, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
  // Linear, not mipmapped: the cube is a render target whose mip chain used to
  // be rebuilt every frame (see DrawSkyToEnvMap), and its reflection is blurred
  // by the water anyway.
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
#endif

  glGenFramebuffers(1, &gEnvFbo);
  glGenRenderbuffers(1, &gEnvDepth);
  glBindRenderbuffer(GL_RENDERBUFFER, gEnvDepth);
#ifndef ELECTROBENCH_VITA
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kEnvMapSize, kEnvMapSize);
#endif
  glBindFramebuffer(GL_FRAMEBUFFER, gEnvFbo);
#ifndef ELECTROBENCH_VITA
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gEnvDepth);
#endif
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  gEnvCubeReady = false;
}


static void BindSkyUniforms(const Mat4 &vp) {
  glUseProgram(gSkyProg.handle);
  glUniformMatrix4fv(gSkyProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform3f(gSkyProg.loc("uSunDir"), gSunDir.x, gSunDir.y, gSunDir.z);
  glUniform1f(gSkyProg.loc("uTime"), (float)gSceneTime);
  glUniform3f(gSkyProg.loc("uZenithColor"), 0.012f, 0.016f, 0.048f);  // deep blue-black overhead
  glUniform3f(gSkyProg.loc("uMidColor"), 0.028f, 0.022f, 0.048f);     // dark slate-mauve mid sky
  glUniform3f(gSkyProg.loc("uHorizonColor"), 0.115f, 0.055f, 0.062f); // warm maroon horizon band
  glUniform3f(gSkyProg.loc("uSunColor"), 1.55f, 0.72f, 0.30f);        // deeper orange sun
  glUniform1i(gSkyProg.loc("uCloudCount"), MAX_CLOUDS);
  glUniform1fv(gSkyProg.loc("uCloudAzim"), MAX_CLOUDS, gCloudAzimDrift);
  glUniform1fv(gSkyProg.loc("uCloudPhase"), MAX_CLOUDS, gCloudPhase);
  glUniform1fv(gSkyProg.loc("uCloudElev"), MAX_CLOUDS, kCloudElev);
  glUniform1fv(gSkyProg.loc("uCloudRadius"), MAX_CLOUDS, kCloudRad);
  glUniform1fv(gSkyProg.loc("uCloudStretch"), MAX_CLOUDS, kCloudStretch);
}

// Desktop/Android only: render the sky dome into the 768² cubemap, then
// mipmap it. The Vita no longer samples this cube (sea_frag.glsl's uEnvCube),
// so the probe pass does not run there at all — and kEnvMapSize, the FBO
// attachments and the readback below only exist on that path, so the whole
// function is compiled out on the Vita.
#ifndef ELECTROBENCH_VITA
static void DrawSkyToEnvMap(const Mat4 &proj) {
  static const GLenum faces[6] = {GL_TEXTURE_CUBE_MAP_POSITIVE_X, GL_TEXTURE_CUBE_MAP_NEGATIVE_X,
                                  GL_TEXTURE_CUBE_MAP_POSITIVE_Y, GL_TEXTURE_CUBE_MAP_NEGATIVE_Y,
                                  GL_TEXTURE_CUBE_MAP_POSITIVE_Z, GL_TEXTURE_CUBE_MAP_NEGATIVE_Z};
  static const Vec3 fwd[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
  static const Vec3 up[6] = {{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};

  glViewport(0, 0, kEnvMapSize, kEnvMapSize);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE); // the dome is seen from the inside
  glBindFramebuffer(GL_FRAMEBUFFER, gEnvFbo);

  // A driver that cannot render to RGBA16F would leave every draw to this
  // target undefined, so ask once (with a face attached) instead of assuming.
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, faces[0], gEnvCube, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    gEnvCubeReady = false;
    SCENE1_LOG("scene1: env probe target is not renderable - sea uses the analytic sky");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    return;
  }
  gEnvCubeReady = true;

  glUseProgram(gSkyProg.handle);
  glBindVertexArray(gDomeMesh.vao);

  Mat4 view;
  for (int i = 0; i < 6; i++) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, faces[i], gEnvCube, 0);
    Mat4Identity(view);
    Mat4LookAt(view, {0, 0, 0}, fwd[i], up[i]);
    Mat4 vp;
    Mat4Multiply(vp, proj, view);
    BindSkyUniforms(vp);
    glUniform1i(gSkyProg.loc("uCloudCount"), 9);
    glUniform3f(gSkyProg.loc("uCenter"), 0.0f, 0.0f, 0.0f);
    glUniform1f(gSkyProg.loc("uRadius"), 10.0f);
    glUniform1f(gSkyProg.loc("uTonemap"), 0.0f);
    glDrawElements(GL_TRIANGLES, gDomeMesh.indexCount, GL_UNSIGNED_INT, nullptr);
  }
  // Detach the probe target before touching the cube again: the last face is
  // still attached to gEnvFbo at this point, and updating a texture that is
  // attached to the draw framebuffer is undefined in ES 3.0 - a feedback loop
  // that some mobile drivers fault on. No mip chain is generated either; the
  // cube is filtered linearly (CreateEnvResources).
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glEnable(GL_CULL_FACE);
}
#else
// No probe pass on the Vita: the 1x1 placeholder cube never needs redrawing.
static void DrawSkyToEnvMap(const Mat4 &proj) { (void)proj; }
#endif
static void UpdateEnvMap(const Mat4 &envProj) {
#ifndef ELECTROBENCH_VITA
  DrawSkyToEnvMap(envProj);
#endif
  (void)envProj;
}

static void DumpEnvFacesOnce() {
#ifdef ELECTROBENCH_VITA
#else
  if (!gDumpEnv || gDumpEnvDone) return;
  gDumpEnvDone = true;
  static const GLenum faces[6] = {GL_TEXTURE_CUBE_MAP_POSITIVE_X, GL_TEXTURE_CUBE_MAP_NEGATIVE_X,
                                  GL_TEXTURE_CUBE_MAP_POSITIVE_Y, GL_TEXTURE_CUBE_MAP_NEGATIVE_Y,
                                  GL_TEXTURE_CUBE_MAP_POSITIVE_Z, GL_TEXTURE_CUBE_MAP_NEGATIVE_Z};
  static const char names[6] = {'x','X','y','Y','z','Z'};
  glBindFramebuffer(GL_FRAMEBUFFER, gEnvFbo);
  glViewport(0, 0, kEnvMapSize, kEnvMapSize);
  std::vector<unsigned char> rgb((size_t)kEnvMapSize * kEnvMapSize * 3);
  for (int i = 0; i < 6; i++) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, faces[i], gEnvCube, 0);
    glReadPixels(0, 0, kEnvMapSize, kEnvMapSize, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
    char path[64];
    std::snprintf(path, sizeof(path), "/tmp/env_%c.ppm", names[i]);
    FILE *f = std::fopen(path, "wb");
    if (f) {
      std::fprintf(f, "P6\n%d %d\n255\n", kEnvMapSize, kEnvMapSize);
      for (int row = kEnvMapSize - 1; row >= 0; row--) // GL rows are bottom-up
        std::fwrite(&rgb[(size_t)row * kEnvMapSize * 3], 1, (size_t)kEnvMapSize * 3, f);
      std::fclose(f);
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  std::printf("env faces dumped\n");
  std::fflush(stdout);
#endif
}

// ------------------------------------------------------------------- HUD
static void BuildFontAtlas() {
  std::vector<unsigned char> px((size_t)kFontAtlasW * kFontAtlasH * 4);
  FontAtlasFillRGBA(px.data(), px.size());
  glGenTextures(1, &gFontTex);
  glBindTexture(GL_TEXTURE_2D, gFontTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kFontAtlasW, kFontAtlasH, 0,
               GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void RenderText(float x, float y, const char *text, float scale = 2.0f) {
  static std::vector<float> buf;
  buf.clear();
  float pen = x;
  for (const char *p = text; *p; ++p) {
    unsigned char c = (unsigned char)*p;
    if (!FontAtlasHasGlyph(c)) {
      pen += (float)kFontAtlasCell * scale * 0.75f;
      continue;
    }
    float uv[4];
    FontAtlasGlyphUV(c, uv);
    const float u0 = uv[0], v0 = uv[1], u1 = uv[2], v1 = uv[3];
    const float glyphSize = (float)kFontAtlasCell * scale;
    float x0 = pen, y0 = y, x1 = pen + glyphSize, y1 = y + glyphSize;
    auto push = [&](float px, float py, float u, float v) {
      buf.push_back(px); buf.push_back(py); buf.push_back(u); buf.push_back(v);
    };
    push(x0, y0, u0, v0); push(x1, y0, u1, v0); push(x1, y1, u1, v1);
    push(x0, y0, u0, v0); push(x1, y1, u1, v1); push(x0, y1, u0, v1);
    pen += (float)kFontAtlasCell * scale;
  }
  gHudQuadCount = (int)buf.size() / 4;
  if (!gHudQuadCount) return;
  glBindBuffer(GL_ARRAY_BUFFER, gHudVbo);
  glBufferData(GL_ARRAY_BUFFER, buf.size() * sizeof(float), buf.data(), GL_DYNAMIC_DRAW);
  glUseProgram(gHudProg.handle);
  glUniform2f(gHudProg.loc("uResolution"), (float)gWindowWidth, (float)gWindowHeight);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gFontTex);
  glUniform1i(gHudProg.loc("uAtlas"), 0);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gHudVao);
  glDrawArrays(GL_TRIANGLES, 0, gHudQuadCount);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glEnable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
}

#ifdef ELECTROBENCH_VITA
// One-shot diagnostic for a black screen: says what a render target actually
// holds after a pass, because "nothing on screen" does not say whether the sky,
// the sea or the composite is the empty one. Bytes rather than floats: vitaGL
// reads back through GXM's transfer path, which converts for us, and a 480x272
// window keeps the sample cost to one stall on one frame.
static float HalfToFloat(unsigned short h) {
  const unsigned int sign = (h & 0x8000u) << 16;
  unsigned int exp = (h >> 10) & 0x1fu;
  unsigned int mant = h & 0x3ffu;
  if (exp == 0) {
    if (mant == 0) return 0.0f; // signed zero
    // denormal
    exp = 1;
    while ((mant & 0x400u) == 0) { mant <<= 1; exp--; }
    mant &= 0x3ffu;
  } else if (exp == 0x1f) {
    // inf / nan
    unsigned int u = sign | 0x7f800000u | (mant ? 0x400000u : 0);
    float f; std::memcpy(&f, &u, 4); return f;
  }
  exp = exp + (127 - 15);
  unsigned int u = sign | (exp << 23) | (mant << 13);
  float f; std::memcpy(&f, &u, 4); return f;
}

static void ProbeTarget(const char *tag, bool presented) {
  const int w = gWindowWidth / 2, h = gWindowHeight / 2;
  const int x = gWindowWidth / 4, y = gWindowHeight / 4;
  glFinish();
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  const GLenum err0 = glGetError();
  (void)err0;
  double sr = 0.0, sg = 0.0, sb = 0.0;
  unsigned lit = 0, peak = 0;
  if (presented) {
    // Default framebuffer is RGBA8: read bytes directly (safe on Vita).
    std::vector<unsigned char> px((size_t)w * h * 4, 0);
    glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    const GLenum err = glGetError();
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
      const unsigned r = px[i * 4 + 0], g = px[i * 4 + 1], b = px[i * 4 + 2];
      sr += r; sg += g; sb += b;
      const unsigned sum = r + g + b;
      if (sum > 24) lit++;
      if (sum > peak) peak = sum;
    }
    const double n = (double)w * (double)h;
    SCENE1_LOG("scene1: probe %-14s mean %.1f,%.1f,%.1f peak %u lit %.1f%% err 0x%04x",
               tag, sr / n, sg / n, sb / n, peak, 100.0 * (double)lit / n,
               (unsigned)err);
  } else {
    // HDR target is RGBA16F. vitaGL rejects some type enums for float buffers,
    // so try several readback types until one succeeds and report which.
    struct ReadType { GLenum type; const char *name; };
    const ReadType types[] = {
        { GL_UNSIGNED_BYTE, "byte" },
        { GL_FLOAT, "float" },
        { GL_HALF_FLOAT, "half" },
    };
    std::vector<unsigned char> raw((size_t)w * h * 4 * 4, 0);
    GLenum err = GL_NO_ERROR;
    const char *used = "none";
    for (const auto &rt : types) {
      glFinish();
      glGetError();
      glReadPixels(x, y, w, h, GL_RGBA, rt.type, raw.data());
      err = glGetError();
      if (err == GL_NO_ERROR) { used = rt.name; break; }
    }
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
      float r, g, b;
      if (std::strcmp(used, "byte") == 0) {
        r = raw[i * 4 + 0] / 255.0f;
        g = raw[i * 4 + 1] / 255.0f;
        b = raw[i * 4 + 2] / 255.0f;
      } else if (std::strcmp(used, "float") == 0) {
        const float *fp = reinterpret_cast<const float *>(raw.data());
        r = fp[i * 4 + 0]; g = fp[i * 4 + 1]; b = fp[i * 4 + 2];
      } else if (std::strcmp(used, "half") == 0) {
        const unsigned short *hp = reinterpret_cast<const unsigned short *>(raw.data());
        r = HalfToFloat(hp[i * 4 + 0]);
        g = HalfToFloat(hp[i * 4 + 1]);
        b = HalfToFloat(hp[i * 4 + 2]);
      } else {
        r = g = b = 0.0f;
      }
      unsigned ri = (unsigned)std::lround(std::fmin(255.0f, r * 255.0f));
      unsigned gi = (unsigned)std::lround(std::fmin(255.0f, g * 255.0f));
      unsigned bi = (unsigned)std::lround(std::fmin(255.0f, b * 255.0f));
      sr += ri; sg += gi; sb += bi;
      const unsigned sum = ri + gi + bi;
      if (sum > 24) lit++;
      if (sum > peak) peak = sum;
    }
    const double n = (double)w * (double)h;
    SCENE1_LOG("scene1: probe %-14s mean %.1f,%.1f,%.1f peak %u lit %.1f%% type=%s err 0x%04x",
               tag, sr / n, sg / n, sb / n, peak, 100.0 * (double)lit / n,
               used, (unsigned)err);
  }
}
#endif

// ------------------------------------------------------------------- setup
static postproc::Pipeline gPost;
static postproc::Settings gPostSettings;

// Where the scene stopped, with the GPU pools' headroom, so a spinlog from a
// black screen says which call killed it instead of ending at vglInitExtended.
#ifdef ELECTROBENCH_VITA
static void LogStep(const char *step) {
  // The elapsed time is what tells a spinlog where a slow start went: the
  // shader steps carry SceShaccCg's whole cost, the rest are milliseconds.
  static const double started = NowSeconds();
  SCENE1_LOG("scene1: %s [+%d ms, vitaGL free ram %u KB, vram %u KB]", step,
             (int)((NowSeconds() - started) * 1000.0),
             (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10),
             (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10));
}
#else
static void LogStep(const char *) {}
#endif

static bool Setup() {
  // Compile before any geometry exists: SceShaccCg compiles from the process
  // heap, so staging vectors or uploads must not be competing with it.
  LogStep("setup start");
  gSeaProg = LinkProgram(resolveAssetPath("shaders/ps14/sea_vert.glsl").c_str(), resolveAssetPath("shaders/ps14/sea_frag.glsl").c_str());
  LogStep("sea program");
  gSkyProg = LinkProgram(resolveAssetPath("shaders/ps14/sky_vert.glsl").c_str(), resolveAssetPath("shaders/ps14/sky_frag.glsl").c_str());
  LogStep("sky program");
  gHudProg = LinkProgram(resolveAssetPath("shaders/ps14/hud_vert.glsl").c_str(), resolveAssetPath("shaders/ps14/hud_frag.glsl").c_str());
  LogStep("hud program");
#ifdef ELECTROBENCH_VITA
  if (!ProgramIsLinked(gSkyProg)) {
    SCENE1_LOG("scene1: sky program rejected - using fallback");
    gSkyProg = LinkProgram(resolveAssetPath("shaders/ps14/sky_vert.glsl").c_str(),
                           resolveAssetPath("shaders/ps14/fallback_sky_frag.glsl").c_str());
    LogStep("fallback sky program");
  }
  if (!ProgramIsLinked(gSeaProg)) {
    SCENE1_LOG("scene1: sea program rejected - using fallback");
    gSeaProg = LinkProgram(resolveAssetPath("shaders/ps14/sea_vert.glsl").c_str(),
                           resolveAssetPath("shaders/ps14/fallback_sea_frag.glsl").c_str());
    LogStep("fallback sea program");
  }
  if (!ProgramIsLinked(gSeaProg) || !ProgramIsLinked(gSkyProg) || !ProgramIsLinked(gHudProg)) {
    SCENE1_LOG("scene1: no usable program set (sky=%d sea=%d hud=%d) - skipping the scene",
               (int)ProgramIsLinked(gSkyProg), (int)ProgramIsLinked(gSeaProg),
               (int)ProgramIsLinked(gHudProg));
    return false;
  }
  SCENE1_LOG("scene1: setup %dx%d, %d cores for the worker threads, gl error 0x%04x, sky=%d sea=%d hud=%d",
             gWindowWidth, gWindowHeight, jobs::CoreCount(), (unsigned)glGetError(),
             (int)ProgramIsLinked(gSkyProg), (int)ProgramIsLinked(gSeaProg),
             (int)ProgramIsLinked(gHudProg));
  // A -1 here is a uniform the program does not have, and a dead sky or sea
  // with every uniform alive points at the draws, not the shaders.
  SCENE1_LOG("scene1: sky uniform locations vp=%d sun=%d time=%d tonemap=%d center=%d radius=%d",
             (int)gSkyProg.loc("uViewProj"), (int)gSkyProg.loc("uSunDir"),
             (int)gSkyProg.loc("uTime"), (int)gSkyProg.loc("uTonemap"),
             (int)gSkyProg.loc("uCenter"), (int)gSkyProg.loc("uRadius"));
  SCENE1_LOG("scene1: sea uniform locations vp=%d time=%d eye=%d sun=%d ripple=%d env=%d foam=%d hdr=%d clouds=%d",
             (int)gSeaProg.loc("uViewProj"), (int)gSeaProg.loc("uTime"),
             (int)gSeaProg.loc("uEyePos"), (int)gSeaProg.loc("uSunDir"),
             (int)gSeaProg.loc("uRippleTex"), (int)gSeaProg.loc("uSkyEnvTex"),
             (int)gSeaProg.loc("uFoamTex"), (int)gSeaProg.loc("uHdrOut"),
             (int)gSeaProg.loc("uCloudCount"));
  SCENE1_LOG("scene1: hud uniform locations res=%d atlas=%d",
             (int)gHudProg.loc("uResolution"), (int)gHudProg.loc("uAtlas"));
#endif

  BuildSeaMesh();
  LogStep("sea mesh");
  BuildDomeMesh();
  LogStep("sky dome");
  BuildFontAtlas();
  LogStep("font atlas");

  glGenVertexArrays(1, &gEmptyVao);
  glGenVertexArrays(1, &gHudVao);
  glGenBuffers(1, &gHudVbo);
  glBindVertexArray(gHudVao);
  glBindBuffer(GL_ARRAY_BUFFER, gHudVbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
  glBindVertexArray(0);
  std::vector<unsigned char> ripplePx, noisePx, foamPx;
  jobs::Start(3, [&](int which) {
    if (which == 0) {
      FillRippleData(&ripplePx);
    } else if (which == 1) {
      FillNoiseData(&noisePx);
    } else {
      FillFoamData(&foamPx);
    }
  });
  CreateEnvResources();
  LogStep("env resources");
  jobs::WaitAll();
  gRippleTex = UploadRippleTexture(ripplePx);
  gNoiseTex = UploadNoiseTexture(noisePx);
  gFoamTex = UploadFoamTexture(foamPx);
  LogStep("textures uploaded");
  std::vector<unsigned char>().swap(ripplePx);
  std::vector<unsigned char>().swap(noisePx);
  std::vector<unsigned char>().swap(foamPx);

  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glClearColor(0.055f, 0.035f, 0.075f, 1.0f); // dusk background (only visible if geometry ever gaps)
  gPostSettings.exposure = 1.35f;
  gPostSettings.bloom = 0.095f;
  gPostSettings.threshold = 1.35f;
  gPostSettings.knee = 0.75f;
  gPostSettings.aberration = 0.0090f;
  gPostSettings.vignette = 0.18f;
  gPostSettings.grain = 0.018f;
  gPostSettings.flare = 1.0f;
  if (postproc::Init(gPost, gWindowWidth, gWindowHeight)) {
    SCENE1_LOG("scene1: camera HDR RGBA16F, %d-level bloom, ACES composite",
               postproc::kLevels);
  } else {
    SCENE1_LOG("scene1: HDR target unavailable - in-shader response curve");
  }
  LogStep("setup done");
  return true;
}

// -------------------------------------------------------------- render passes
static Mat4 gProj;

static void DrawSea(const Mat4 &view, double timeSec, const Vec3 &eye) {
  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  glUseProgram(gSeaProg.handle);
  glBindVertexArray(gSeaMesh.vao);
  glDepthMask(GL_TRUE);
  glUniformMatrix4fv(gSeaProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform1f(gSeaProg.loc("uTime"), (float)timeSec);
  // v0.6's vertex band limit drops waves shorter than a few quads. The grid's
  // cell size is a per-vertex attribute now: the Vita's grid is warped, so no
  // single number describes it.
  glUniform1f(gSeaProg.loc("uHdrOut"), gPost.ready ? 1.0f : 0.0f);
  glUniform3f(gSeaProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(gSeaProg.loc("uSunDir"), gSunDir.x, gSunDir.y, gSunDir.z);
  glUniform3f(gSeaProg.loc("uHorizonColor"), 0.10f, 0.052f, 0.062f); // dark maroon haze, melts into the sky band
  glUniform3f(gSeaProg.loc("uWaterColor"), 0.034f, 0.020f, 0.052f);
#ifdef ELECTROBENCH_VITA
  glUniform1f(gSeaProg.loc("uEnvCube"), 0.0f);
#else
  glUniform1f(gSeaProg.loc("uEnvCube"), gEnvCubeReady ? 1.0f : 0.0f);
#endif
  glUniform3fv(gSeaProg.loc("uSkyZenith"), 1, kSkyZenith);
  glUniform3fv(gSeaProg.loc("uSkyMid"), 1, kSkyMid);
  glUniform3fv(gSeaProg.loc("uSkyHorizon"), 1, kSkyHorizon);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gRippleTex);
  glUniform1i(gSeaProg.loc("uRippleTex"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  glUniform1i(gSeaProg.loc("uSkyEnvTex"), 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, gFoamTex);
  glUniform1i(gSeaProg.loc("uFoamTex"), 2);

  glUniform1i(gSeaProg.loc("uCloudCount"), MAX_CLOUDS);
  glUniform1fv(gSeaProg.loc("uCloudAzim"), MAX_CLOUDS, gCloudAzimDrift);
  glUniform1fv(gSeaProg.loc("uCloudPhase"), MAX_CLOUDS, gCloudPhase);
  glUniform1fv(gSeaProg.loc("uCloudElev"), MAX_CLOUDS, kCloudElev);
  glUniform1fv(gSeaProg.loc("uCloudRadius"), MAX_CLOUDS, kCloudRad);
  glUniform1fv(gSeaProg.loc("uCloudStretch"), MAX_CLOUDS, kCloudStretch);
  glDrawElements(GL_TRIANGLES, gSeaMesh.indexCount, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
}

static void DrawSkyScreen(const Mat4 &view, const Vec3 &eye) {
  Mat4 vp;
  Mat4Multiply(vp, gProj, view);

  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE); 
  glBindVertexArray(gDomeMesh.vao);
  BindSkyUniforms(vp);
  glUniform3f(gSkyProg.loc("uCenter"), eye.x, eye.y, eye.z);
  glUniform1f(gSkyProg.loc("uRadius"), 5000.0f);
  glUniform1f(gSkyProg.loc("uTonemap"), gPost.ready ? 0.0f : 1.0f);
  glDrawElements(GL_TRIANGLES, gDomeMesh.indexCount, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glDepthMask(GL_TRUE);
  glEnable(GL_DEPTH_TEST);
}

static void RenderHUD() {
  char line1[128];
  std::snprintf(line1, sizeof(line1), "FPS: %d", gFps);
  RenderText(16.0f, 16.0f, line1);
}

static void RenderResults() {
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  glClearColor(0.012f, 0.012f, 0.022f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  char big[96], timeLine[128], hint[96];
  char frameLine[160], gpuLine[128];
  std::snprintf(big, sizeof(big), "SCORE : %.2f", gResultsScore);
  std::snprintf(timeLine, sizeof(timeLine), "Time : %.1fs   Average FPS : %.1f",
                gResultsElapsed, gResultsFps);
  std::snprintf(hint, sizeof(hint), "%s score", gSceneName);
  // The average alone hides the stutter: repeat the run's spread and what the
  // GPU actually spent on a frame next to it.
  std::snprintf(frameLine, sizeof(frameLine),
                "1%% low %.1f FPS   p99 %.2f ms   p99.9 %.2f ms", gStats.LowFps(),
                gStats.PercentileMs(0.99), gStats.PercentileMs(0.999));
  if (gGpu.Samples() > 0)
    std::snprintf(gpuLine, sizeof(gpuLine), "GPU %.2f ms average over %lld frames",
                  gGpu.AverageMs(), gGpu.Samples());
  else
    std::snprintf(gpuLine, sizeof(gpuLine), "GPU timing unavailable on this driver");

  float cx = 0.5f * (float)gWindowWidth;
  float cy = 0.5f * (float)gWindowHeight;
  RenderText(cx - (float)std::strlen(big) * 8.0f * 2.0f, cy - 42.0f, big, 4.0f);
  RenderText(cx - (float)std::strlen(timeLine) * 8.0f, cy + 30.0f, timeLine);
  RenderText(cx - (float)std::strlen(hint) * 8.0f, cy + 64.0f, hint);
  // Narrow windows (the Vita's 960 px) take a smaller face rather than running
  // off the edge.
  const float frameScale = std::min(
      2.0f, ((float)gWindowWidth - 40.0f) / (8.0f * (float)std::strlen(frameLine)));
  RenderText(cx - 4.0f * frameScale * (float)std::strlen(frameLine), cy + 98.0f,
             frameLine, frameScale);
  const float gpuScale = std::min(
      2.0f, ((float)gWindowWidth - 40.0f) / (8.0f * (float)std::strlen(gpuLine)));
  RenderText(cx - 4.0f * gpuScale * (float)std::strlen(gpuLine), cy + 132.0f,
             gpuLine, gpuScale);
}

static void WriteScreenshotPPM(const char *path);

static void RenderScene() {
  double now = NowSeconds();

  // ---- results screen: scene cleared, score on the window, then exit ----
  if (gResultsShown) {
    RenderResults();
    SDL_GL_SwapWindow(gWindow);
    if (now - gResultsShownAt >= kResultsScreenSeconds) {
      if (gStandaloneScene) {
        SDL_Quit();
        std::exit(0);
      }
      gFusedDone = true; 
    }
    return;
  }

  float t = (float)(now - gStartTime); 
  if (!gShotTimes.empty() && gNextShot < gShotTimes.size() &&
      t >= gShotTimes[gNextShot]) {
    t = gShotTimes[gNextShot];
  }
  gSceneTime = (double)t;               
  UpdateCloudAzim(t);

  // ---- camera ----
  if (gAutoCam) {
    UpdateAutoCamera(t);
  }
  Vec3 eye = gAutoCam ? gCamPos : OrbitCamPos();

  Mat4 view;
  {
    float cy = std::cos(gCamYaw), sy = std::sin(gCamYaw);
    float cp = std::cos(gCamPitch), sp = std::sin(gCamPitch);
    Vec3 fwd = {sy * cp, sp, cy * cp};
    Vec3 target = Vec3Add(eye, Vec3Scale(fwd, 50.0f));
    Mat4LookAt(view, eye, target, {0, 1, 0});
  }

  float aspect = (float)gWindowWidth / (float)gWindowHeight;
  Mat4Perspective(gProj, 45.0f, aspect, 0.5f, 6000.0f); 
  // The probe re-renders the whole sky into six cube faces. Doing that on every
  // frame cost more than the frame the player sees and made a phone GPU drop
  // the context; the cloud drift over a quarter of a second is invisible in a
  // water reflection, so refresh on a clock instead (and after a resize).
  static bool gEnvMapDrawn = false;
  static double gEnvMapTime = 0.0;
  static int gEnvMapW = 0, gEnvMapH = 0;
  // ---- per-frame timing: CPU frame time and, where the driver has it, the
  // GPU time actually spent inside this frame's passes ----
  static double gLastFrameTime = -1.0;
  if (gLastFrameTime < 0.0) gLastFrameTime = now;
  gStats.Add(now - gLastFrameTime);
  gLastFrameTime = now;
  gGpu.Init();
  gGpu.Begin();

  SCENE1_PHASE("env probe");
  Mat4 envProj;
  Mat4Perspective(envProj, 90.0f, 1.0f, 0.1f, 20.0f);
  if (!gEnvMapDrawn || gEnvMapW != gWindowWidth || gEnvMapH != gWindowHeight ||
      t - gEnvMapTime >= 0.25) {
    UpdateEnvMap(envProj);
    gEnvMapDrawn = true;
    gEnvMapTime = t;
    gEnvMapW = gWindowWidth;
    gEnvMapH = gWindowHeight;
  }
  DumpEnvFacesOnce();

  // ---- pass 2: the HDR camera target (default framebuffer if unavailable) ----
  const bool hdr = postproc::Begin(gPost, gWindowWidth, gWindowHeight);
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  SCENE1_PHASE("sky pass");
  DrawSkyScreen(view, eye);
#ifdef ELECTROBENCH_VITA
  static int probeFrame = 0;
  const bool probing = (++probeFrame == 3);
  if (probing) ProbeTarget("hdr after sky", false);
#endif
  SCENE1_PHASE("sea pass");
  DrawSea(view, gSceneTime, eye);
#ifdef ELECTROBENCH_VITA
  if (probing) ProbeTarget("hdr after sea", false);
#endif
  SCENE1_PHASE("post pass");
  if (hdr) postproc::End(gPost, gPostSettings, t);
  SCENE1_PHASE("hud pass");
  RenderHUD();
#ifdef ELECTROBENCH_VITA
  if (probing) ProbeTarget("presented", true);
#endif
  gGpu.End();
  gGpu.Collect();

    if (gScreenshotPath && gNextShot < gShotTimes.size() &&
        now - gStartTime >= (double)gShotTimes[gNextShot]) {
#ifdef ELECTROBENCH_VITA
      {
        void PortShotTrace(const char *fmt, ...);
        PortShotTrace("shot trigger: t=%.2f target=%.2f path=%s",
                      now - gStartTime, (double)gShotTimes[gNextShot],
                      gScreenshotPath ? gScreenshotPath : "(null)");
      }
#endif
      WriteScreenshotPPM(gScreenshotPath);
      gNextShot++;
      if (gNextShot >= gShotTimes.size()) {
        SDL_Quit();
        std::exit(0);
      }
    }

    SCENE1_PHASE("present");
    SDL_GL_SwapWindow(gWindow);

  // ---- fps + benchmark timer ----
  gFrame++;
  gFrameAccum++;
  double dt = now - gFpsTimer;
  if (dt >= 1.0) {
    gFps = (int)std::lround(gFrameAccum / dt);
    SCENE1_LOG("scene1: t=%.1f fps=%d frames=%lld",
               now - gStartTime, gFps, (long long)gFrame);
    {
      char stats[256];
      gStats.Format(stats, sizeof(stats), "scene 1");
      SCENE1_LOG("scene1: %s", stats);
    }
    if (gGpu.Samples() > 0)
      SCENE1_LOG("scene1: gpu %.2f ms last, %.2f ms mean over %lld frames",
                 gGpu.LastMs(), gGpu.AverageMs(), gGpu.Samples());
    double inst = gFrameAccum / dt;
    gSmoothFps = gSmoothFps > 0.0 ? gSmoothFps * 0.8 + inst * 0.2 : inst;
    gFrameAccum = 0;
    gFpsTimer = now;
    char title[256];
    std::snprintf(title, sizeof(title), "%s - FPS : %d", NAME, gFps);
    SDL_SetWindowTitle(gWindow, title);
  }
  if ((now - gStartTime) * 1000.0 >= (double)BENCH_MILLISECONDS) {
    double elapsed = now - gStartTime;
    double fps = (double)gFrame / elapsed;
    double score = fps * fps * 2.0;
    std::printf("Benchmark Results - Time : %.1fs, Average FPS : %.1f, Score : %.2f\n",
                elapsed, fps, score);
    std::fflush(stdout);
    gStats.Print("scene 1");
    {
      char stats[256];
      gStats.Format(stats, sizeof(stats), "scene 1");
      SCENE1_LOG("%s", stats);
      if (gGpu.Samples() > 0)
        SCENE1_LOG("scene1: gpu %.2f ms mean over %lld frames",
                   gGpu.AverageMs(), gGpu.Samples());
      else
        SCENE1_LOG("scene1: gpu timing unavailable on this driver");
    }
    gFusedTideScore = score; 
    gResultsElapsed = elapsed;
    gResultsFps = fps;
    gResultsScore = score;
    gResultsShownAt = now;
    gResultsShown = true;
  }
}

static void ProcessKeys(const SDL_Event &event) {
  if (event.key.keysym.sym == SDLK_ESCAPE) {
    gQuit = true;
  }
}

static void ChangeSize(int w, int h) {
  if (h == 0) h = 1;
  gWindowWidth = w;
  gWindowHeight = h;
  glViewport(0, 0, w, h);
}

// -------------------------------------------------------- visual-test support
static bool ParseShotTimes(const char *arg) {
  gShotTimes.clear();
  const char *p = arg;
  while (*p) {
    char *end = nullptr;
    double v = std::strtod(p, &end);
    if (end == p) return false;
    gShotTimes.push_back((float)v);
    p = end;
    if (*p == ',') p++;
    else if (*p != '\0') return false;
  }
  return !gShotTimes.empty();
}

int OceanSceneParseArgs(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--shot-times") && i + 1 < argc) {
      if (!ParseShotTimes(argv[++i])) {
        std::fprintf(stderr, "Bad --shot-times list: %s\n", argv[i]);
        return EXIT_FAILURE;
      }
    } else if (!std::strcmp(argv[i], "--width") && i + 1 < argc) {
      gWindowWidthOverride = std::atoi(argv[++i]);
    } else if (!std::strcmp(argv[i], "--dump-env")) {
      gDumpEnv = true;
    }
  }
  return EXIT_SUCCESS;
}

void OceanSceneSetScreenshot(const char *path) { gScreenshotPath = path; }

void OceanSceneSetShotTime(float t) {
  if (gShotTimes.empty()) gShotTimes.push_back(t);
}

void OceanSceneSetStandalone(bool standalone) { gStandaloneScene = standalone; }

static void WriteScreenshotPPM(const char *path) {
  const int w = gWindowWidth, h = gWindowHeight;
  std::vector<unsigned char> rgba((size_t)w * h * 4);
  std::vector<unsigned char> rgb((size_t)w * h * 3);
  glFinish();
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  // Read the back buffer: the frame has not been swapped yet, and reading the
  // front buffer faults on the Vita's transfer path.
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  size_t lit = 0;
  for (size_t i = 0; i < (size_t)w * h; i++) {
    rgb[i * 3 + 0] = rgba[i * 4 + 0];
    rgb[i * 3 + 1] = rgba[i * 4 + 1];
    rgb[i * 3 + 2] = rgba[i * 4 + 2];
    if (rgba[i * 4 + 0] + rgba[i * 4 + 1] + rgba[i * 4 + 2] > 24) lit++;
  }
  FILE *f = std::fopen(path, "wb");
  if (!f) {
    std::fprintf(stderr, "Cannot write screenshot %s\n", path);
    return;
  }
  std::fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = h - 1; y >= 0; y--) 
    std::fwrite(&rgb[(size_t)y * w * 3], 1, (size_t)w * 3, f);
  std::fclose(f);
  std::printf("Screenshot written: %s  lit=%zu/%d sample0=%d sample_mid=%d sample_last=%d\n",
             path, lit, w * h, (int)rgb[0], (int)rgb[((size_t)w * h / 2) * 3],
             (int)rgb[((size_t)w * h - 1) * 3]);
  std::fflush(stdout);
}
int RunOceanScene(bool *gaveUpOut) {
  if (gaveUpOut) *gaveUpOut = false;

  if (SDL_Init(SDL_INIT_VIDEO) < 0) {
    std::fprintf(stderr, "SDL could not initialize! SDL_Error: %s\n", SDL_GetError());
    return EXIT_FAILURE;
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

  int winW = WIDTH, winH = HEIGHT;
  if (gWindowWidthOverride > 0) {
    winW = gWindowWidthOverride;
    winH = (gWindowWidthOverride * HEIGHT + WIDTH / 2) / WIDTH;
  }

  gWindow = SDL_CreateWindow(NAME, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, winW, winH,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE
                             | (gWindowedMode ? 0u : SDL_WINDOW_FULLSCREEN_DESKTOP));
  if (!gWindow) {
    std::fprintf(stderr, "Window could not be created! SDL_Error: %s\n", SDL_GetError());
    return EXIT_FAILURE;
  }
  if (!gWindowedMode) {
    int dw = winW, dh = winH;
    SDL_GetWindowSize(gWindow, &dw, &dh);
    if (dw > 0 && dh > 0) {
      winW = dw;
      winH = dh;
      gWindowWidth = dw;
      gWindowHeight = dh;
    }
  }
  if (gWindowWidthOverride > 0) {
    gWindowWidth = winW;  
    gWindowHeight = winH;
    glViewport(0, 0, winW, winH);
  }
  gContext = SDL_GL_CreateContext(gWindow);
  if (!gContext) {
    std::printf("Dusk ocean scene: OpenGL 3.3 core context unavailable — skipping this scene\n");
    std::fflush(stdout);
    SDL_Quit();
    if (gaveUpOut) *gaveUpOut = true;
    return 1;
  }
  std::printf("Display: %s %dx%d | capture with Win+PrtScr, or --screenshot FILE\n",
              gWindowedMode ? "windowed" : "borderless fullscreen",
              gWindowWidth, gWindowHeight);
  std::fflush(stdout);
  SDL_GL_SetSwapInterval(0);

  if (glewInit() != GLEW_OK) {
    std::fprintf(stderr, "glewInit failed\n");
    return EXIT_FAILURE;
  }

  std::printf("Renderer: %s | %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));

#ifdef EB_SHADER_CACHE
  // Both scenes' programs, before the first frame: on a fresh install this is
  // the whole SceShaccCg bill, paid once with a bar on screen instead of
  // twice behind a black one.
  prewarm::Run(gWindow);
#endif

  if (!Setup()) {
    SCENE1_LOG("scene1: setup incomplete - scene skipped");
    SDL_GL_DeleteContext(gContext);
    SDL_DestroyWindow(gWindow);
    SDL_Quit();
    if (gaveUpOut) *gaveUpOut = true;
    return 1;
  }

  gStartTime = NowSeconds();
  gFpsTimer = gStartTime;

  SDL_Event event;
  while (!gQuit && !gFusedDone) {
    while (SDL_PollEvent(&event) != 0) {
      if (event.type == SDL_QUIT) {
        gQuit = true;
      } else if (event.type == SDL_KEYDOWN) {
        ProcessKeys(event);
      } else if (event.type == SDL_WINDOWEVENT) {
        if (event.window.event == SDL_WINDOWEVENT_RESIZED) {
          ChangeSize(event.window.data1, event.window.data2);
        }
      }
    }
    RenderScene();
  }

  SDL_GL_DeleteContext(gContext);
  SDL_DestroyWindow(gWindow);
  SDL_Quit();
  if (gQuit) return 2;
  return 0;
}

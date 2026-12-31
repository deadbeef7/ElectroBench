// ElectroBench — the ocean scene of the single ElectroBench binary: a
// recreation of the 3DMark2001 SE pixel shader 1.4 workload
// (sea + sky + clouds + reflections) on OpenGL 3.3 core.
//
// This translation unit is NOT a program of its own. It exports
// RunOceanScene(), which main.cxx calls as the second scene of the one and
// only ElectroBench executable (the same in-process SDL session; no second
// binary, no child process).
//

#include <array>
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
#include "../lib/framestats.hxx"
#include "../lib/hardware.hxx"
#include "../lib/runreport.hxx"
#include "../lib/benchpause.hxx"
#include "post.hxx"

extern bool gWindowedMode;
Uint32 BenchCreateFullscreenFlag();
void BenchApplyDesktopFullscreen(SDL_Window *win);
#include "../lib/hud_font.hxx" // shared smooth HUD font
#include "../lib/loading_card.hxx"


#define NAME "ElectroBench - Scene 2"
#define WIDTH 1366
#define HEIGHT 768
#define BENCH_MILLISECONDS 45000 // 45 s like the original ElectroBench

static const int kSeaResolution = 2048;  // vertices per side (2 m quads). Coarser grids
                                         // undersample the 16-37 m chop into flat
                                         // reflective plates that read as faceting.
static const float kSeaSize = 4096.0f;   // world size of the ocean patch: reaches past the
                                         // visible horizon in every direction the camera can look
static const int kEnvMapSize = 768;      // cubemap face resolution — higher fidelity reflections
static const int kRippleSize = 256;      // ripple gradient texture size
#define MAX_CLOUDS 9                     // must match sky_frag.glsl and sea_frag.glsl

static const float kCloudAzim[MAX_CLOUDS] = {0.18f, 0.88f, 1.75f, 2.65f, 3.75f, 4.65f, 5.75f, 0.30f, 0.80f};
static const float kCloudElev[MAX_CLOUDS] = {0.190f, 0.300f, 0.250f, 0.380f, 0.220f, 0.330f, 0.160f, 0.420f, 0.465f};
static const float kCloudRad[MAX_CLOUDS]  = {0.048f, 0.037f, 0.030f, 0.043f, 0.027f, 0.036f, 0.050f, 0.026f, 0.030f};
static const float kCloudStretch[MAX_CLOUDS] = {3.3f, 2.4f, 2.1f, 2.8f, 2.2f, 2.3f, 3.6f, 4.6f, 4.2f};
static const int kFoamSize = 256;        // foam texture size

// ------------------------------------------------------- wave spectrum table
// One Phillips-spectrum sample set, shared by the vertex displacement and the
// fragment normals (uploaded as uniforms). 16 components on a jittered polar
// grid, with deep-water dispersion w = sqrt(g k): the same input an FFT ocean
// starts from, evaluated analytically so the gradients are exact.
static const int kWaveCount = 16;
static float gWaveDir[kWaveCount * 2];
static float gWaveK[kWaveCount];
static float gWaveAmp[kWaveCount];
static float gWaveOmega[kWaveCount];
static float gWavePhase[kWaveCount];

static unsigned int gWaveSeed = 0x1f2e3d4cu;
static float WaveRand() {
  gWaveSeed = gWaveSeed * 1664525u + 1013904223u;
  return (float)(gWaveSeed >> 8) / 16777216.0f;
}

static void BuildWaveSpectrum() {
  // Big open-sea swell with a wind chop on top. The eight bands run from
  // 165 m down to 6.4 m: the long waves raise tall rolling mountains, and the
  // short bands add steep faces and breaking whitecaps. The Phillips energy is
  // compressed toward a broad shoulder so both scales stay in the picture.
  const float windSpeed = 16.0f; // m/s
  const float windAngle = 0.45f; // radians, the swell's dominant direction
  const float gravity = 9.81f;
  const float L = windSpeed * windSpeed / gravity;
  float weights[kWaveCount];
  float raw[kWaveCount];
  float peak = 0.0f;
  for (int i = 0; i < kWaveCount; i++) {
    const int radial = i % 8;      // eight log-spaced wavelength bands
    const int spread = i / 8;      // two directions around the wind
    float k = 0.038f * std::pow(26.0f, (float)radial / 7.0f); // 0.038..0.989
    // Jitter the direction: eight bands sharing four exact angles interfere
    // into a visible lattice, which is not what a wind sea looks like.
    float angle = windAngle + ((float)spread - 0.5f) * 1.10f +
                  (WaveRand() - 0.5f) * 0.55f;
    float cosA = std::cos(angle - windAngle);
    float w = k * L;
    float p = std::exp(-1.0f / (w * w)) / (k * k * k * k) * (cosA * cosA + 1e-3f);
    gWaveK[i] = k;
    gWaveDir[i * 2 + 0] = std::cos(angle);
    gWaveDir[i * 2 + 1] = std::sin(angle);
    gWaveOmega[i] = std::sqrt(gravity * k);
    gWavePhase[i] = WaveRand() * 6.2831853f;
    raw[i] = p;
    if (p > peak) peak = p;
  }
  float weightSum = 0.0f;
  for (int i = 0; i < kWaveCount; i++) {
    // The raw Phillips tail is ~1/k^4, which would leave nearly every metre of
    // amplitude in the longest waves. Raising the normalised energy to 0.40
    // spreads it over the swell bands, and the random factor breaks the
    // symmetry between the eight bands.
    float norm = std::fmax(raw[i], 1e-4f * peak) / peak;
    weights[i] = std::pow(norm, 0.40f) * (0.68f + 0.64f * WaveRand());
    weightSum += weights[i];
  }
  // Total surface-height variance 11.0 m^2 (std ~3.3 m, peaks near 7 m).
  const float variance = 11.0f;
  for (int i = 0; i < kWaveCount; i++)
    gWaveAmp[i] = std::sqrt(2.0f * variance * weights[i] / weightSum);
}

static void UploadWaveSpectrum(GLuint prog) {
  // Cache the five locations per program; several programs ask every frame.
  struct WaveLocs {
    GLuint prog = 0;
    GLint dir = -1, k = -1, amp = -1, omega = -1, phase = -1;
  };
  static WaveLocs cache[8];
  WaveLocs *entry = nullptr;
  for (WaveLocs &c : cache) {
    if (c.prog == prog) { entry = &c; break; }
    if (!c.prog) { c.prog = prog; entry = &c; break; }
  }
  if (!entry) return;
  if (entry->dir < 0 && entry->k < 0) {
    entry->dir = glGetUniformLocation(prog, "uWaveDir");
    entry->k = glGetUniformLocation(prog, "uWaveK");
    entry->amp = glGetUniformLocation(prog, "uWaveAmp");
    entry->omega = glGetUniformLocation(prog, "uWaveOmega");
    entry->phase = glGetUniformLocation(prog, "uWavePhase");
  }
  glUniform2fv(entry->dir, kWaveCount, gWaveDir);
  glUniform1fv(entry->k, kWaveCount, gWaveK);
  glUniform1fv(entry->amp, kWaveCount, gWaveAmp);
  glUniform1fv(entry->omega, kWaveCount, gWaveOmega);
  glUniform1fv(entry->phase, kWaveCount, gWavePhase);
}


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

  // Column-major OpenGL look-at matrix:
  // columns are right, up, -forward, translation.
  m[0] = s.x;   m[4] = s.y;   m[8]  = s.z;
  m[1] = u.x;   m[5] = u.y;   m[9]  = u.z;
  m[2] = -f.x;  m[6] = -f.y;  m[10] = -f.z;
  m[12] = -Vec3Dot(s, eye);
  m[13] = -Vec3Dot(u, eye);
  m[14] = Vec3Dot(f, eye);
}

// --------------------------------------------------------------- file helpers
static char *ReadTextFile(const char *filename) {
  return readAssetTextMalloc(filename);
}

static double NowSeconds() {
  return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

// ------------------------------------------------------------ shader plumbing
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

static GLuint CompileShader(GLenum type, const char *src, const char *name) {
  GLuint sh = glCreateShader(type);
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = GL_FALSE;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
    std::fprintf(stderr, "%s shader (%s) failed to compile:\n%s\n",
                 type == GL_VERTEX_SHADER ? "Vertex" : "Fragment", name, log);
  }
  return sh;
}

static Program LinkProgram(const char *vsPath, const char *fsPath) {
  Program p;
  char *vs = ReadTextFile(vsPath);
  char *fs = ReadTextFile(fsPath);
  if (!vs || !fs) {
    const char *bad = !vs ? vsPath : fsPath;
    std::fprintf(stderr,
                 "Cannot read shader %s: not on disk and not packed into this "
                 "executable (%zu assets packed).\n"
                 "Rebuild with make so tools/embed_assets packs shaders/ and assets/.\n",
                 bad, embeddedAssetCount());
    std::exit(EXIT_FAILURE);
  }
  GLuint v = CompileShader(GL_VERTEX_SHADER, vs, vsPath);
  GLuint f = CompileShader(GL_FRAGMENT_SHADER, fs, fsPath);
  p.handle = glCreateProgram();
  glAttachShader(p.handle, v);
  glAttachShader(p.handle, f);
  glLinkProgram(p.handle);
  GLint ok = GL_FALSE;
  glGetProgramiv(p.handle, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetProgramInfoLog(p.handle, sizeof(log), nullptr, log);
    std::fprintf(stderr, "Program %s/%s failed to link:\n%s\n", vsPath, fsPath, log);
  }
  glDeleteShader(v);
  glDeleteShader(f);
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

// Tileable ripple gradient texture: two phase-shifted RG noise channels.
static GLuint CreateRippleTexture() {
  std::vector<unsigned char> px(kRippleSize * kRippleSize * 2);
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

// Foam / wave-detail texture. Three independent channels so a shader can
// combine a billowy base, torn foam lace and fine vertical fibres without the
// three octaves lining up into one pattern.
static GLuint CreateFoamTexture() {
  std::vector<unsigned char> px(kFoamSize * kFoamSize * 4);
  for (int y = 0; y < kFoamSize; y++) {
    for (int x = 0; x < kFoamSize; x++) {
      float u = x / (float)kFoamSize, v = y / (float)kFoamSize;
      float billow = TileableFbm(u, v, 5, 7.0f, 303);
      float ridge = TileableFbm(u, v, 4, 5.0f, 404);
      ridge = 1.0f - std::fabs(2.0f * ridge - 1.0f);   // thin torn lace
      float fibre = TileableFbm(u * 0.32f, v, 5, 9.0f, 505);
      auto byte = [](float v) {
        return (unsigned char)std::lround(std::fmin(1.0f, std::fmax(0.0f, v)) * 255.0f);
      };
      px[(y * kFoamSize + x) * 4 + 0] = byte(billow);
      px[(y * kFoamSize + x) * 4 + 1] = byte(ridge);
      px[(y * kFoamSize + x) * 4 + 2] = byte(fibre);
      px[(y * kFoamSize + x) * 4 + 3] = 255;
    }
  }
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

static Mesh gSeaMesh, gDomeMesh, gMetalMesh;
static GLuint gEmptyVao = 0;
static GLuint gMetalInstVbo = 0;
static size_t gMetalInstCapacity = 0;

static void BuildSeaMesh() {
  const int res = kSeaResolution;
  const float size = kSeaSize;
  const int quads = res - 1;
  std::vector<float> verts;
  std::vector<unsigned int> idx;
  verts.reserve((size_t)res * res * 4);
  idx.reserve((size_t)quads * quads * 6);
  for (int z = 0; z < res; z++) {
    for (int x = 0; x < res; x++) {
      float fx = ((float)x / (float)quads - 0.5f) * size;
      float fz = ((float)z / (float)quads - 0.5f) * size;
      verts.push_back(fx);
      verts.push_back(fz);
      verts.push_back(x / (float)quads); // uv
      verts.push_back(z / (float)quads);
    }
  }
  for (int z = 0; z < quads; z++)
    for (int x = 0; x < quads; x++) {
      unsigned int i0 = (unsigned int)(z * res + x);
      idx.push_back(i0); idx.push_back(i0 + res); idx.push_back(i0 + 1);
      idx.push_back(i0 + 1); idx.push_back(i0 + res); idx.push_back(i0 + res + 1);
    }
  gSeaMesh.indexCount = (int)idx.size();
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
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(1); // aUV
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
  glBindVertexArray(0);
  (void)ebo; // owned by the VAO
}

static void BuildDomeMesh() {
  const int seg = 72, rings = 36; // full sphere; enough for the sun disc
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

static void BuildSphereMesh() {
  const int seg = 64, rings = 32;
  std::vector<float> verts;
  std::vector<unsigned int> idx;
  for (int r = 0; r <= rings; r++) {
    float phi = (float)r / rings * 3.14159265f;
    float cy = std::cos(phi);
    float cr = std::sin(phi);
    for (int s = 0; s <= seg; s++) {
      float th = (float)s / seg * 3.14159265f * 2.0f;
      float nx = cr * std::cos(th), ny = cy, nz = cr * std::sin(th);
      verts.push_back(nx); verts.push_back(ny); verts.push_back(nz);
      // Unit sphere: the position doubles as the outward normal.
      verts.push_back(nx); verts.push_back(ny); verts.push_back(nz);
    }
  }
  for (int r = 0; r < rings; r++)
    for (int s = 0; s < seg; s++) {
      unsigned int i0 = (unsigned int)(r * (seg + 1) + s);
      unsigned int i1 = i0 + (unsigned int)(seg + 1);
      idx.push_back(i0); idx.push_back(i0 + 1); idx.push_back(i1);
      idx.push_back(i0 + 1); idx.push_back(i1 + 1); idx.push_back(i1);
    }
  gMetalMesh.indexCount = (int)idx.size();
  glGenVertexArrays(1, &gMetalMesh.vao);
  glGenBuffers(1, &gMetalMesh.vbo);
  glBindVertexArray(gMetalMesh.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gMetalMesh.vbo);
  glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
  GLuint ebo;
  glGenBuffers(1, &ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
  // One instance per metal ball: centre+radius, tint.
  glGenBuffers(1, &gMetalInstVbo);
  glBindBuffer(GL_ARRAY_BUFFER, gMetalInstVbo);
  gMetalInstCapacity = 32 * 8 * sizeof(float);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gMetalInstCapacity, nullptr, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
  glVertexAttribDivisor(2, 1);
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                        (void *)(4 * sizeof(float)));
  glVertexAttribDivisor(3, 1);
  glBindVertexArray(0);
  (void)ebo; // owned by the VAO
}

// ----------------------------------------------------------- camera + state
static SDL_Window *gWindow = nullptr;
static SDL_GLContext gContext = nullptr;
static int gWindowWidth = WIDTH, gWindowHeight = HEIGHT;

static Program gSeaProg, gSkyProg, gHudProg;
static Program gMetalProg, gSplashProg, gRingProg, gCrownProg;
static postproc::Pipeline gPost;
static postproc::Settings gPostSettings;
static GLuint gRippleTex = 0, gFoamTex = 0, gFontTex = 0;
static GLuint gEnvCube = 0, gEnvFbo = 0, gEnvDepth = 0;

// Sun 5 degrees above the sea line, on the same azimuth as before. A low sun
// stretches the light path through the haze: the disc reddens, the glitter
// path runs long toward the eye, and the clouds light from below.
static Vec3 gSunDir = {0.8568f, 0.0872f, 0.5083f};

static Vec3 gCamPos = {0.0f, 7.0f, 0.0f};
static float gCamYaw = 0.0f, gCamPitch = -0.05f;
static bool gAutoCam = true;

static int gCurrentScroll = 10;

static double gStartTime = 0.0;
static double gSceneTime = 0.0;
static double gEnvLastT = -1e30; // env cubemap is refreshed a few times a second


static bool gResultsShown = false;
static double gResultsElapsed = 0.0, gResultsFps = 0.0, gResultsScore = 0.0;
static double gResultsShownAt = 0.0;

static const double kResultsScreenSeconds = 8.0;
static const char *gSceneName = "Scene 2";
double gFusedTideScore = 0.0;
double gFusedTideFps = 0.0;
static framestats::Stats gStats;
static framestats::GpuTimer gGpu;
static bool gFusedDone = false;
static bool gStandaloneScene = false;
static int gFrame = 0, gFps = 0, gFrameAccum = 0;
static double gFpsTimer = 0.0;
static double gSmoothFps = 0.0;

static bool gQuit = false;
static bool gWarmRender = false;

static const char *gScreenshotPath = nullptr; // current capture target
static std::vector<float> gShotTimes;         // seconds at which to capture
static size_t gNextShot = 0;
static int gWindowWidthOverride = 0;          // --width, 0 = full resolution
static bool gDumpEnv = false;                 // --dump-env: write cubemap faces to /tmp once
static bool gDumpEnvDone = false;

static GLuint gHudVao = 0, gHudVbo = 0, gHudEbo = 0, gHudInstVbo = 0;
static size_t gHudInstCapacity = 0;
static GLuint gSplashVao = 0, gSplashVbo = 0, gSplashEbo = 0;
static size_t gSplashCapacity = 0;
static GLuint gRingVao = 0, gRingVbo = 0, gRingInstVbo = 0;
static size_t gRingInstCapacity = 0;
static int gRingIndexCount = 0;
static GLuint gCrownVao = 0, gCrownVbo = 0, gCrownInstVbo = 0;
static size_t gCrownInstCapacity = 0;
static int gCrownIndexCount = 0;

static const float kAutoEye[3] = {42.0f, 7.5f, 0.0f};

// One leg of the turnover. The view holds for a second, swings half a circle in
// eight seconds, holds again, and then swings back the other way. Balls keep
// falling through every leg, on the side the camera faces.
static const float kTurnLeg = 10.0f;

static float AutoYawAt(double t) {
  const float base = std::atan2(gSunDir.x, gSunDir.z);
  const double legD = std::floor(t / (double)kTurnLeg);
  const float leg = (float)legD;
  float f = (float)(t / (double)kTurnLeg - legD);
  f = (f - 0.10f) / 0.80f; // 1 s hold, 8 s turn, 1 s hold
  f = std::fmax(0.0f, std::fmin(1.0f, f));
  f = f * f * (3.0f - 2.0f * f);
  return base + 3.14159265f * (leg + f);
}

static void UpdateAutoCamera(float t) {
  // The eye stays where it is. The view opens on the sun and turns away; when
  // that drop of balls is done it turns around again, and so on.
  const float yaw = AutoYawAt((double)t);
  const float pitch = 0.030f; // horizon high in frame: sky ~25%, sea ~75%

  gCamPos = {kAutoEye[0], kAutoEye[1], kAutoEye[2]};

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

// ------------------------------------------------------- polished metal balls
// Twelve chrome spheres in two rows drop into the sea ahead of the camera and
// sink. Twelve more, larger and further out, fill the horizon behind them, and
// six giants fall from high overhead far out at sea and throw huge splashes.
// The fall and every splash are evaluated analytically from the scene clock,
// so a screenshot at a fixed time always shows the same frame.
static const int kMetalNearCount = 12;    // the two close rows
static const int kMetalFarCount = 12;     // two far rows spread across the horizon
static const int kMetalDistantCount = 6;  // giants way behind, falling from high up
static const int kMetalCount = kMetalNearCount + kMetalFarCount + kMetalDistantCount;
static const int kMetalDrawMax = 32;      // size of uSpheres[] in metal_frag.glsl
static const float kMetalCycle = 8.4f;    // seconds per drop, respawn included
static const float kMetalGravity = 9.81f;
static const int kMetalSplashMax = 64;    // 2 drop cycles for every ball, with headroom
static const float kMetalRadius[kMetalCount] = {
    2.30f, 1.75f, 3.10f, 2.00f, 2.80f, 1.95f, 2.55f, 1.90f, 2.95f, 2.20f, 2.40f, 1.80f,
    6.60f, 5.40f, 8.00f, 6.00f, 7.40f, 5.80f, 6.20f, 5.00f, 9.00f, 6.80f, 7.80f, 5.60f,
    13.0f, 16.5f, 11.5f, 18.0f, 14.5f, 12.5f};
static const float kMetalTint[kMetalCount][3] = {
    {0.96f, 0.98f, 1.00f}, {0.99f, 0.95f, 0.89f}, {0.89f, 0.93f, 0.98f},
    {0.99f, 0.97f, 0.94f}, {0.91f, 0.95f, 1.00f}, {0.98f, 0.96f, 0.90f},
    {0.97f, 0.99f, 1.00f}, {1.00f, 0.94f, 0.88f}, {0.90f, 0.94f, 1.00f},
    {0.99f, 0.98f, 0.95f}, {0.92f, 0.96f, 1.00f}, {0.99f, 0.95f, 0.89f},
    {0.98f, 0.99f, 1.00f}, {1.00f, 0.95f, 0.90f}, {0.91f, 0.95f, 1.00f},
    {0.99f, 0.97f, 0.93f}, {0.97f, 0.99f, 1.00f}, {0.99f, 0.95f, 0.89f},
    {0.95f, 0.98f, 1.00f}, {0.99f, 0.94f, 0.87f}, {0.90f, 0.94f, 1.00f},
    {0.99f, 0.97f, 0.93f}, {0.97f, 0.99f, 1.00f}, {1.00f, 0.95f, 0.89f},
    {0.96f, 0.98f, 1.00f}, {1.00f, 0.95f, 0.90f}, {0.90f, 0.94f, 1.00f},
    {0.99f, 0.97f, 0.93f}, {0.97f, 0.99f, 1.00f}, {0.99f, 0.95f, 0.89f}};

struct MetalBody {
  Vec3 center;
  float radius;
  bool visible;
};

struct MetalSpawnInfo {
  Vec3 anchor;   // point on the mean water plane the body falls toward
  Vec3 drift;    // horizontal velocity, m/s
  float startY;  // centre height at release, m
  float t1;      // contact with the wave surface, seconds after release
  Vec3 hit1;     // contact point on the real wave surface
  float vImpact; // downward speed at the contact, m/s
  double cycleStart;
};

struct MetalSplash {
  Vec3 pos;       // contact point on the wave surface
  float time;     // absolute scene time
  float strength; // 1.0 at the impact
  float speed;    // impact speed, m/s
  int sphere;     // which ball made this splash
};

// Radius of the ball's waterline circle. The crown sheet leaves the sea on
// this ring, so it wraps the ball instead of growing out of its inside.
static float MetalWaterlineRadius(const MetalBody &b, float surfaceY) {
  const float sub = std::fmax(0.0f, std::fmin(2.0f * b.radius,
                                               surfaceY - (b.center.y - b.radius)));
  const float r = std::sqrt(std::fmax(0.0f, b.radius * b.radius
                                      - (b.radius - sub) * (b.radius - sub)));
  // Keep the ring just outside the skin, so no sheet or drop starts inside it.
  return r * 1.02f + 0.05f;
}

// Splash size follows the ball. A heavy sphere throws a sheet and a spray
// many times the size of a small one, so every splash length is scaled by the
// radius. 2.30 m is the mean of the close row, which sets the unit size.
static float MetalSplashScale(const MetalBody &b) {
  return std::fmax(0.55f, std::fmin(9.00f, b.radius / 2.30f));
}

// True when a point lies inside the ball, where no water can be.
static bool MetalInsideBall(const MetalBody &b, const Vec3 &p) {
  const float dx = p.x - b.center.x;
  const float dy = p.y - b.center.y;
  const float dz = p.z - b.center.z;
  return dx * dx + dy * dy + dz * dz < b.radius * b.radius;
}

static bool MetalInsideAnyBall(const MetalBody *balls, int count, const Vec3 &p) {
  for (int i = 0; i < count; i++) {
    if (MetalInsideBall(balls[i], p)) return true;
  }
  return false;
}

static float SmoothStepF(float e0, float e1, float x) {
  float t = (x - e0) / (e1 - e0);
  if (t < 0.0f) t = 0.0f;
  if (t > 1.0f) t = 1.0f;
  return t * t * (3.0f - 2.0f * t);
}

// The same field the sea vertex shader draws, including its distance band
// limit, so a contact point sits on the surface you can actually see.
static float CpuWaveHeight(float x, float z, float t, float eyeX, float eyeZ) {
  const float dist = std::sqrt((x - eyeX) * (x - eyeX) + (z - eyeZ) * (z - eyeZ));
  const float cell = kSeaSize / (float)(kSeaResolution - 1);
  float h = 0.0f;
  for (int i = 0; i < kWaveCount; i++) {
    const float lambda = 6.2831853f / gWaveK[i];
    const float pixelFade = SmoothStepF(1.5f, 4.0f, lambda / std::fmax(dist * 0.0018f, 1e-3f));
    const float gridFade = SmoothStepF(2.2f, 4.2f, lambda / std::fmax(cell, 1e-3f));
    const float fade = pixelFade * gridFade;
    if (fade <= 0.0f) continue;
    const float phase = (gWaveDir[i * 2] * x + gWaveDir[i * 2 + 1] * z) * gWaveK[i]
                      + t * gWaveOmega[i] + gWavePhase[i];
    const float s = std::sin(phase);
    h += gWaveAmp[i] * fade * (s + 0.20f * s * std::fabs(s));
  }
  return h;
}

static float MetalSurfaceY(const MetalSpawnInfo &s, float age) {
  const float x = s.anchor.x + s.drift.x * age;
  const float z = s.anchor.z + s.drift.z * age;
  return CpuWaveHeight(x, z, (float)(s.cycleStart + age), gCamPos.x, gCamPos.z);
}

// Centre height of a body in free flight.
static float MetalBallisticY(float startY, float vy0, float age) {
  return startY + vy0 * age - 0.5f * kMetalGravity * age * age;
}

// First age where the falling body's lowest point reaches the wave surface.
// The surface moves while the body travels, so step forward and then bisect.
static bool MetalFindContact(const MetalSpawnInfo &s, float R, float startY, float vy0,
                             float from, float span, float &tHit, float &surfaceY) {
  const float step = 0.004f;
  struct Gap {
    const MetalSpawnInfo &s;
    float R, startY, vy0, from;
    float operator()(float age) const {
      return MetalBallisticY(startY, vy0, age - from) - R - MetalSurfaceY(s, age);
    }
  } gap = {s, R, startY, vy0, from};

  float prev = from;
  for (float age = from + step; age <= from + span; age += step) {
    if (gap(age) <= 0.0f) {
      float lo = prev, hi = age;
      for (int k = 0; k < 30; k++) {
        const float mid = 0.5f * (lo + hi);
        if (gap(mid) > 0.0f) lo = mid; else hi = mid;
      }
      tHit = hi;
      surfaceY = MetalSurfaceY(s, hi);
      return true;
    }
    prev = age;
  }
  return false;
}

// Camera pose at a past instant, without disturbing the live camera globals.
// A drop is laid out for the view the camera has when the ball lands, so each
// new set of balls falls in front of the camera that is looking at it.
static void CameraPoseAt(double t, Vec3 &eye, float &yaw) {
  eye = {kAutoEye[0], kAutoEye[1], kAutoEye[2]};
  yaw = AutoYawAt(t);
}

// A drop is fully determined by its sphere index and cycle, and both the body
// and the splash passes ask for the same two cycles every frame. Two slots per
// sphere keep the contact solve off the per-frame path.
struct MetalSpawnCache {
  bool valid = false;
  long long cycle = 0;
  MetalSpawnInfo info;
};
static MetalSpawnCache gSpawnCache[kMetalCount][2];

static void MetalSpawn(int i, long long cycle, MetalSpawnInfo &s) {
  for (int slot = 0; slot < 2; slot++) {
    const MetalSpawnCache &c = gSpawnCache[i][slot];
    if (c.valid && c.cycle == cycle) {
      s = c.info;
      return;
    }
  }

  const double phase = (double)i * ((double)kMetalCycle / kMetalCount);
  const double cycleStart = phase + (double)cycle * (double)kMetalCycle;
  s.cycleStart = cycleStart;
  const bool distant = i >= kMetalNearCount + kMetalFarCount;
  s.startY = distant
      ? 88.0f + 36.0f * Hash01(i, 3, (int)(cycle & 0xffff))
      : 23.0f + 8.0f * Hash01(i, 3, (int)(cycle & 0xffff));
  const float R = kMetalRadius[i];

  // The camera keeps turning, so a drop is aimed at the view it will land in.
  // Pass 1 uses the free-fall time from the flat water; pass 2 uses the real
  // contact time found by that solve.
  float landAge = std::sqrt(2.0f * std::fmax(s.startY - R, 1.0f) / kMetalGravity);
  for (int pass = 0; pass < 2; pass++) {
    Vec3 eye;
    float yaw = 0.0f;
    CameraPoseAt(cycleStart + (double)landAge, eye, yaw);

    const Vec3 fwd = {std::sin(yaw), 0.0f, std::cos(yaw)};
    const Vec3 right = {std::cos(yaw), 0.0f, -std::sin(yaw)};
    float lane = 0.0f, dist = 0.0f, side = 1.0f, jitter = 0.0f;
    if (i < kMetalNearCount) {
      // Two rows of six. The back row sits further out, so every ball stays in
      // frame and the rows do not pile up on each other.
      const int kHalf = kMetalNearCount / 2;
      const int col = i % kHalf;
      const int row = i / kHalf;
      side = (col & 1) ? 1.0f : -1.0f;
      // Lanes stay inside the frame the camera has at the landing, because a
      // ground point off to the side leaves the view while the camera turns.
      lane = side * (4.6f + 4.4f * (float)(col / 2));
      jitter = (Hash01(i, (int)(cycle & 0xffff), 91) - 0.5f) * 1.6f;
      dist = 28.0f + 13.0f * (float)row
           + 8.0f * Hash01(i, 7, 13) + 1.5f * (float)(cycle % 3);
    } else if (i < kMetalNearCount + kMetalFarCount) {
      // The far rows: bigger bodies spread wide across the horizon. Six lanes
      // per side, each pair further out and wider than the last, so the back
      // of the scene stays full of falling spheres.
      const int fc = i - kMetalNearCount;
      side = (fc & 1) ? 1.0f : -1.0f;
      const int rank = fc / 2;
      lane = side * (8.0f + 11.0f * (float)rank);
      jitter = (Hash01(i, (int)(cycle & 0xffff), 77) - 0.5f) * 4.0f;
      dist = 88.0f + 8.0f * (float)rank + 10.0f * Hash01(i, 9, 31);
    } else {
      // Distant giants: three lanes per side, far out at sea, each pair wider
      // than the last. They fall from high overhead and land way behind the
      // other rows, throwing splashes that stand against the sky.
      const int dc = i - kMetalNearCount - kMetalFarCount;
      side = (dc & 1) ? 1.0f : -1.0f;
      const int rank = dc / 2;
      lane = side * (34.0f + 46.0f * (float)rank);
      jitter = (Hash01(i, (int)(cycle & 0xffff), 55) - 0.5f) * 14.0f;
      dist = 215.0f + 68.0f * (float)rank + 42.0f * Hash01(i, 5, 41);
    }

    s.anchor = Vec3Add(eye, Vec3Add(Vec3Scale(fwd, dist), Vec3Scale(right, lane + jitter)));
    s.anchor.y = 0.0f;
    s.drift = Vec3Add(Vec3Scale(fwd, -0.55f), Vec3Scale(right, side * 0.25f));

    // First contact: solve against the moving wave surface, not the flat plane.
    float wy1 = 0.0f;
    if (!MetalFindContact(s, R, s.startY, 0.0f, 0.0f, 10.0f, s.t1, wy1)) {
      s.t1 = std::sqrt(2.0f * (s.startY - R) / kMetalGravity);
      wy1 = MetalSurfaceY(s, s.t1);
    }
    s.hit1 = {s.anchor.x + s.drift.x * s.t1, wy1, s.anchor.z + s.drift.z * s.t1};
    s.vImpact = kMetalGravity * s.t1;
    landAge = s.t1;
  }

  MetalSpawnCache &slot = gSpawnCache[i][(int)(cycle & 1)];
  slot.valid = true;
  slot.cycle = cycle;
  slot.info = s;
}

static MetalBody EvalMetalBody(int i, double t) {
  const double phase = (double)i * ((double)kMetalCycle / kMetalCount);
  const long long cycle = (long long)std::floor((t - phase) / (double)kMetalCycle);
  const double cycleStart = phase + (double)cycle * (double)kMetalCycle;
  const float age = (float)(t - cycleStart);
  const float R = kMetalRadius[i];

  MetalSpawnInfo s;
  MetalSpawn(i, cycle, s);

  MetalBody body;
  body.radius = R;
  body.center = Vec3Add(s.anchor, Vec3Scale(s.drift, age));
  if (age < s.t1) {
    body.center.y = MetalBallisticY(s.startY, 0.0f, age);
  } else {
    // From the first contact it goes straight down: no bounce, no float.
    const float b = age - s.t1;
    body.center.y = s.hit1.y + R - 4.5f * b - 0.5f * kMetalGravity * b * b;
  }
  body.visible = age < s.t1 + 1.9f;
  return body;
}

static void Mat4MetalSphere(Mat4 &m, const Vec3 &pos, float radius) {
  m.fill(0.0f);
  m[0] = m[5] = m[10] = radius;
  m[12] = pos.x;
  m[13] = pos.y;
  m[14] = pos.z;
  m[15] = 1.0f;
}

// Impact events from the current and previous drop cycle, so a splash that
// starts just before a cycle boundary still renders. Rings, crowns and spray
// all ask for the same time in one frame, so the list is built once and reused.
static int GatherSplashes(double t, MetalSplash *out, int maxOut) {
  static double cacheT = -1e30;
  static MetalSplash cache[kMetalSplashMax];
  static int cacheN = 0;
  if (t != cacheT) {
    cacheT = t;
    cacheN = 0;
    for (int i = 0; i < kMetalCount; i++) {
      const double phase = (double)i * ((double)kMetalCycle / kMetalCount);
      const long long cycle = (long long)std::floor((t - phase) / (double)kMetalCycle);
      for (long long c = cycle - 1; c <= cycle; c++) {
        if (c < 0) continue;
        MetalSpawnInfo s;
        MetalSpawn(i, c, s);
        const double cycleStart = phase + (double)c * (double)kMetalCycle;
        if (cacheN < kMetalSplashMax) {
          cache[cacheN].pos = s.hit1;
          cache[cacheN].time = (float)(cycleStart + s.t1);
          cache[cacheN].strength = 1.0f;
          cache[cacheN].speed = s.vImpact;
          cache[cacheN].sphere = i;
          cacheN++;
        }
      }
    }
  }
  const int n = cacheN < maxOut ? cacheN : maxOut;
  for (int i = 0; i < n; i++) out[i] = cache[i];
  return n;
}

// --------------------------------------------------------------- env cubemap
static void CreateEnvResources() {
  glGenTextures(1, &gEnvCube);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  for (int i = 0; i < 6; i++) {
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA16F, kEnvMapSize, kEnvMapSize, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
  }
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

  glGenFramebuffers(1, &gEnvFbo);
  glGenRenderbuffers(1, &gEnvDepth);
  glBindRenderbuffer(GL_RENDERBUFFER, gEnvDepth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kEnvMapSize, kEnvMapSize);
  glBindFramebuffer(GL_FRAMEBUFFER, gEnvFbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gEnvDepth);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}


static void BindSkyUniforms(const Mat4 &vp) {
  glUseProgram(gSkyProg.handle);
  glUniformMatrix4fv(gSkyProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform3f(gSkyProg.loc("uSunDir"), gSunDir.x, gSunDir.y, gSunDir.z);
  glUniform1f(gSkyProg.loc("uTime"), (float)gSceneTime);
  glUniform3f(gSkyProg.loc("uZenithColor"), 0.022f, 0.034f, 0.085f);  // deep blue-violet overhead
  glUniform3f(gSkyProg.loc("uHorizonColor"), 0.300f, 0.150f, 0.085f); // dusty rose-orange horizon band
  glUniform3f(gSkyProg.loc("uSunColor"), 1.75f, 0.86f, 0.72f);        // hot pale rose sun
  glUniform1i(gSkyProg.loc("uCloudCount"), MAX_CLOUDS);
  glUniform1fv(gSkyProg.loc("uCloudAzim"), MAX_CLOUDS, gCloudAzimDrift);
  glUniform1fv(gSkyProg.loc("uCloudPhase"), MAX_CLOUDS, gCloudPhase);
  glUniform1fv(gSkyProg.loc("uCloudElev"), MAX_CLOUDS, kCloudElev);
  glUniform1fv(gSkyProg.loc("uCloudRadius"), MAX_CLOUDS, kCloudRad);
  glUniform1fv(gSkyProg.loc("uCloudStretch"), MAX_CLOUDS, kCloudStretch);
}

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
    glDrawElementsInstanced(GL_TRIANGLES, gDomeMesh.indexCount,
                            GL_UNSIGNED_INT, nullptr, 1);
  }
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glEnable(GL_CULL_FACE);
}

static void DumpEnvFacesOnce() {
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
}

// ------------------------------------------------------------------- HUD
static void BuildFontAtlas() {
  gFontTex = LoadHudFontTexture();
}

static float TextWidth(const char *text, float scale) {
  return HudFontTextWidth(text, scale);
}

static void RenderText(float x, float y, const char *text, float scale = 2.0f) {
  static std::vector<float> buf;
  buf.clear();
  HudFontBuildInstances(buf, x, y, text, scale);
  const GLsizei instances = (GLsizei)(buf.size() / 8);
  if (!instances) return;
  glBindBuffer(GL_ARRAY_BUFFER, gHudInstVbo);
  const size_t bytes = buf.size() * sizeof(float);
  if (bytes > gHudInstCapacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, buf.data(), GL_DYNAMIC_DRAW);
    gHudInstCapacity = bytes;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, buf.data());
  }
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
  glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr, instances);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glEnable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
}

// ------------------------------------------------------------------- setup
static void Setup() {
  BuildWaveSpectrum();
  gStats.Reset();
  gGpu.Init();
  BuildSeaMesh();
  BuildDomeMesh();
  BuildFontAtlas();

  glGenVertexArrays(1, &gEmptyVao);
  // HUD: one unit quad, one instance record per glyph.
  glGenVertexArrays(1, &gHudVao);
  glGenBuffers(1, &gHudVbo);
  glGenBuffers(1, &gHudEbo);
  glGenBuffers(1, &gHudInstVbo);
  glBindVertexArray(gHudVao);
  static const float kUnitQuad[16] = {0.0f, 0.0f, 0.0f, 0.0f,
                                      1.0f, 0.0f, 1.0f, 0.0f,
                                      1.0f, 1.0f, 1.0f, 1.0f,
                                      0.0f, 1.0f, 0.0f, 1.0f};
  static const unsigned int kQuadIdx[6] = {0, 1, 2, 0, 2, 3};
  glBindBuffer(GL_ARRAY_BUFFER, gHudVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kUnitQuad), kUnitQuad, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gHudEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kQuadIdx), kQuadIdx, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
  glBindBuffer(GL_ARRAY_BUFFER, gHudInstVbo);
  gHudInstCapacity = 512 * 8 * sizeof(float);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gHudInstCapacity, nullptr, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
  glVertexAttribDivisor(2, 1);
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                        (void *)(4 * sizeof(float)));
  glVertexAttribDivisor(3, 1);
  glBindVertexArray(0);

  BuildSphereMesh();
  gRippleTex = CreateRippleTexture();
  gFoamTex = CreateFoamTexture();
  CreateEnvResources();

  gSeaProg = LinkProgram(resolveAssetPath("shaders/dusk/sea_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/sea_frag.glsl").c_str());
  gSkyProg = LinkProgram(resolveAssetPath("shaders/dusk/sky_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/sky_frag.glsl").c_str());
  gHudProg = LinkProgram(resolveAssetPath("shaders/dusk/hud_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/hud_frag.glsl").c_str());
  gMetalProg = LinkProgram(resolveAssetPath("shaders/dusk/metal_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/metal_frag.glsl").c_str());
  gSplashProg = LinkProgram(resolveAssetPath("shaders/dusk/splash_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/splash_frag.glsl").c_str());
  gRingProg = LinkProgram(resolveAssetPath("shaders/dusk/splash_ring_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/splash_ring_frag.glsl").c_str());
  gCrownProg = LinkProgram(resolveAssetPath("shaders/dusk/splash_crown_vert.glsl").c_str(), resolveAssetPath("shaders/dusk/splash_crown_frag.glsl").c_str());

  // Splash particles: one indexed point, one 6-float instance per particle.
  glGenVertexArrays(1, &gSplashVao);
  glGenBuffers(1, &gSplashVbo);
  glGenBuffers(1, &gSplashEbo);
  glBindVertexArray(gSplashVao);
  static const unsigned int kPointIdx = 0u;
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gSplashEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kPointIdx), &kPointIdx, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, gSplashVbo);
  gSplashCapacity = 16384 * 6 * sizeof(float);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gSplashCapacity, nullptr, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(4 * sizeof(float)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(5 * sizeof(float)));
  for (int a = 0; a < 4; a++) glVertexAttribDivisor((GLuint)a, 1);
  glBindVertexArray(0);

  // Ring mesh: a UV grid, so the foam ribbon can follow the wave surface.
  {
    const int kRingSeg = 40;
    std::vector<float> uv;
    std::vector<unsigned int> idx;
    for (int r = 0; r <= kRingSeg; r++)
      for (int c = 0; c <= kRingSeg; c++) {
        uv.push_back((float)c / (float)kRingSeg * 2.0f - 1.0f);
        uv.push_back((float)r / (float)kRingSeg * 2.0f - 1.0f);
      }
    for (int r = 0; r < kRingSeg; r++)
      for (int c = 0; c < kRingSeg; c++) {
        unsigned int i0 = (unsigned int)(r * (kRingSeg + 1) + c);
        idx.push_back(i0); idx.push_back(i0 + kRingSeg + 1); idx.push_back(i0 + 1);
        idx.push_back(i0 + 1); idx.push_back(i0 + kRingSeg + 1); idx.push_back(i0 + kRingSeg + 2);
      }
    gRingIndexCount = (int)idx.size();
    glGenVertexArrays(1, &gRingVao);
    glGenBuffers(1, &gRingVbo);
    glBindVertexArray(gRingVao);
    glBindBuffer(GL_ARRAY_BUFFER, gRingVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(uv.size() * sizeof(float)), uv.data(), GL_STATIC_DRAW);
    GLuint ebo;
    glGenBuffers(1, &ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(idx.size() * sizeof(unsigned int)), idx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
    // One 8-float instance per ring patch: centre+radius, style+alpha.
    glGenBuffers(1, &gRingInstVbo);
    glBindBuffer(GL_ARRAY_BUFFER, gRingInstVbo);
    gRingInstCapacity = (size_t)kMetalSplashMax * 2 * 8 * sizeof(float);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gRingInstCapacity, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
    glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                          (void *)(4 * sizeof(float)));
    glVertexAttribDivisor(2, 1);
    glBindVertexArray(0);
    (void)ebo; // owned by the VAO
  }

  // Crown mesh: a cylinder grid. The vertex shader turns it into the fluted
  // wall of water, so it is built once and reused by every splash.
  {
    const int kSeg = 96, kBand = 14;
    std::vector<float> grid;
    std::vector<unsigned int> idx;
    for (int b = 0; b <= kBand; b++)
      for (int s = 0; s <= kSeg; s++) {
        grid.push_back((float)s / (float)kSeg);
        grid.push_back((float)b / (float)kBand);
      }
    for (int b = 0; b < kBand; b++)
      for (int s = 0; s < kSeg; s++) {
        unsigned int i0 = (unsigned int)(b * (kSeg + 1) + s);
        idx.push_back(i0); idx.push_back(i0 + kSeg + 1); idx.push_back(i0 + 1);
        idx.push_back(i0 + 1); idx.push_back(i0 + kSeg + 1); idx.push_back(i0 + kSeg + 2);
      }
    gCrownIndexCount = (int)idx.size();
    glGenVertexArrays(1, &gCrownVao);
    glGenBuffers(1, &gCrownVbo);
    glBindVertexArray(gCrownVao);
    glBindBuffer(GL_ARRAY_BUFFER, gCrownVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(grid.size() * sizeof(float)), grid.data(), GL_STATIC_DRAW);
    GLuint ebo;
    glGenBuffers(1, &ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(idx.size() * sizeof(unsigned int)), idx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
    // One 16-float instance per crown or jet: centre+radius, ball, shape,
    // misc (seed, foot).
    glGenBuffers(1, &gCrownInstVbo);
    glBindBuffer(GL_ARRAY_BUFFER, gCrownInstVbo);
    gCrownInstCapacity = (size_t)kMetalSplashMax * 2 * 16 * sizeof(float);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gCrownInstCapacity, nullptr, GL_DYNAMIC_DRAW);
    for (int a = 0; a < 4; a++) {
      glEnableVertexAttribArray((GLuint)(1 + a));
      glVertexAttribPointer((GLuint)(1 + a), 4, GL_FLOAT, GL_FALSE,
                            16 * sizeof(float), (void *)((size_t)a * 4 * sizeof(float)));
      glVertexAttribDivisor((GLuint)(1 + a), 1);
    }
    glBindVertexArray(0);
    (void)ebo; // owned by the VAO
  }

  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glClearColor(0.055f, 0.035f, 0.075f, 1.0f); // dusk background (only visible if geometry ever gaps)

  gPostSettings.exposure = 1.00f;
  gPostSettings.bloom = 0.055f;
  gPostSettings.threshold = 1.35f;
  gPostSettings.knee = 0.75f;
  gPostSettings.aberration = 0.0090f;
  gPostSettings.vignette = 0.18f;
  gPostSettings.grain = 0.018f;
  gPostSettings.flare = 1.0f;
  // Chrome spheres over a dusk sea: focus on the nearest sphere, the far
  // swells and the sky soften; the low sun smears the dirt on the glass.
  gPostSettings.nearPlane = 0.5f;
  gPostSettings.farPlane = 6000.0f;
  gPostSettings.dofFocus = 22.0f;
  gPostSettings.dofStrength = 3.0f;
  gPostSettings.dofFar = 0.28f;
  gPostSettings.lensDirt = 0.40f;
  // Photographic finish: 4x supersampling, gentle sharpening, a little dust
  // on the front element and a thin-lens depth of field, all shared with
  // scene 4 through the post pipeline (ELECTROBENCH_SSAA=N overrides the
  // supersampling factor, ELECTROBENCH_NOFX=1 switches the lens effects off).
  gPost.ssaaScale = 4;
  gPostSettings.sharpen = 0.26f;
  gPostSettings.saturation = 0.97f;
  gPostSettings.contrast = 1.04f;
  if (const char *s = std::getenv("ELECTROBENCH_SSAA")) {
    int v = std::atoi(s);
    if (v >= 1 && v <= 6) gPost.ssaaScale = v;
  }
  if (const char *s = std::getenv("ELECTROBENCH_NOFX")) {
    if (std::atoi(s) != 0) { gPostSettings.dofStrength = 0.0f; gPostSettings.lensDirt = 0.0f; gPostSettings.sharpen = 0.0f; }
  }
  // Custom 2x SSAA in every scene by default; ELECTROBENCH_MSAA=4 selects
  // hardware MSAA instead.
  int hdrSamples = 0;
  if (const char *s = std::getenv("ELECTROBENCH_MSAA")) hdrSamples = std::atoi(s);
  if (postproc::Init(gPost, gWindowWidth, gWindowHeight, hdrSamples)) {
    if (gPost.ssaaPath)
      std::printf("Camera: HDR RGBA16F, custom 2x SSAA, %d-level bloom, ACES composite\n",
                  postproc::Pipeline::kLevels);
    else
      std::printf("Camera: HDR RGBA16F, %dx MSAA, %d-level bloom, ACES composite\n",
                  gPost.samples, postproc::Pipeline::kLevels);
  } else {
    std::printf("Camera: HDR target unavailable - drawing with the in-shader "
                "response curve\n");
  }
  std::fflush(stdout);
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
  glUniform3f(gSeaProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform1f(gSeaProg.loc("uGridCell"), kSeaSize / (float)(kSeaResolution - 1));
  glUniform3f(gSeaProg.loc("uSunDir"), gSunDir.x, gSunDir.y, gSunDir.z);
  glUniform3f(gSeaProg.loc("uWaterColor"), 0.012f, 0.036f, 0.056f);
  glUniform1f(gSeaProg.loc("uHdrOut"), gPost.ready ? 1.0f : 0.0f);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gRippleTex);
  glUniform1i(gSeaProg.loc("uRippleTex"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  glUniform1i(gSeaProg.loc("uSkyEnvTex"), 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, gFoamTex);
  glUniform1i(gSeaProg.loc("uFoamTex"), 2);

  UploadWaveSpectrum(gSeaProg.handle);

  glUniform1i(gSeaProg.loc("uCloudCount"), MAX_CLOUDS);
  glUniform1fv(gSeaProg.loc("uCloudAzim"), MAX_CLOUDS, gCloudAzimDrift);
  glUniform1fv(gSeaProg.loc("uCloudPhase"), MAX_CLOUDS, gCloudPhase);
  glUniform1fv(gSeaProg.loc("uCloudElev"), MAX_CLOUDS, kCloudElev);
  glUniform1fv(gSeaProg.loc("uCloudRadius"), MAX_CLOUDS, kCloudRad);
  glUniform1fv(gSeaProg.loc("uCloudStretch"), MAX_CLOUDS, kCloudStretch);
  glDrawElementsInstanced(GL_TRIANGLES, gSeaMesh.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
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
  glDrawElementsInstanced(GL_TRIANGLES, gDomeMesh.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glDepthMask(GL_TRUE);
  glEnable(GL_DEPTH_TEST);
}

// ------------------------------------------------------- splashes + spheres
static void DrawSplashRings(double t, const Mat4 &view) {
  MetalSplash events[kMetalSplashMax];
  const int n = GatherSplashes(t, events, kMetalSplashMax);
  if (!n) return;

  // Every wash and waterline is one 8-float instance: centre+radius,
  // style+alpha. All rings draw in one instanced call.
  static std::vector<float> inst;
  inst.clear();
  const float life = 2.6f;
  for (int i = 0; i < n; i++) {
    const float age = (float)(t - events[i].time);
    if (age < 0.0f || age > life) continue;
    const float k = age / life;
    // The wash follows the ball, like the crown.
    const MetalBody ball = EvalMetalBody(events[i].sphere, t);
    const float surfY = CpuWaveHeight(ball.center.x, ball.center.z, (float)t,
                                      gCamPos.x, gCamPos.z);
    const float sc = MetalSplashScale(ball);
    const float washR = (0.9f + 4.2f * std::sqrt(k)) * sc
                      * (0.80f + 0.020f * events[i].speed);

    // Foam wash: the patchy field that spreads behind the crest. It grows with
    // the ball, so a far sphere leaves a readably wide ring.
    inst.push_back(ball.center.x);
    inst.push_back(surfY);
    inst.push_back(ball.center.z);
    inst.push_back(washR);
    inst.push_back(1.0f);
    inst.push_back(events[i].strength * std::pow(1.0f - k, 1.9f) * 0.85f);
    inst.push_back(0.0f);
    inst.push_back(0.0f);

    // Waterline: the bright ring where the crown meets the surface.
    inst.push_back(ball.center.x);
    inst.push_back(surfY);
    inst.push_back(ball.center.z);
    inst.push_back(washR * 0.42f);
    inst.push_back(0.0f);
    inst.push_back(events[i].strength * std::pow(1.0f - k, 1.5f) * 0.55f);
    inst.push_back(0.0f);
    inst.push_back(0.0f);
  }
  if (inst.empty()) return;

  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  glUseProgram(gRingProg.handle);
  glUniformMatrix4fv(gRingProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform3f(gRingProg.loc("uEyePos"), gCamPos.x, gCamPos.y, gCamPos.z);
  glUniform1f(gRingProg.loc("uGridCell"), kSeaSize / (float)(kSeaResolution - 1));
  glUniform1f(gRingProg.loc("uTime"), (float)t);
  UploadWaveSpectrum(gRingProg.handle);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gFoamTex);
  glUniform1i(gRingProg.loc("uFoamTex"), 0);

  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(gRingVao);
  glBindBuffer(GL_ARRAY_BUFFER, gRingInstVbo);
  const size_t bytes = inst.size() * sizeof(float);
  if (bytes > gRingInstCapacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, inst.data(), GL_DYNAMIC_DRAW);
    gRingInstCapacity = bytes;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, inst.data());
  }
  glDrawElementsInstanced(GL_TRIANGLES, gRingIndexCount, GL_UNSIGNED_INT,
                          nullptr, (GLsizei)(inst.size() / 8));

  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
}

// The thrown water itself: a 3D crown that rises out of the surface, opens
// into a trumpet and falls back, plus the central jet that follows it.
static void DrawSplashCrown(double t, const Mat4 &view) {
  MetalSplash events[kMetalSplashMax];
  const int n = GatherSplashes(t, events, kMetalSplashMax);
  if (!n) return;

  // Every crown and jet is one 16-float instance: centre+radius, ball,
  // shape (height, rise, alpha, jet), misc (seed, foot).
  static std::vector<float> inst;
  inst.clear();
  const float life = 1.55f;
  for (int i = 0; i < n; i++) {
    const float age = (float)(t - events[i].time);
    if (age < 0.0f || age > life) continue;
    const float k = age / life;

    const float strength = events[i].strength;
    const float speed = events[i].speed;
    // Seed from the event itself, never its index: the gather index shifts
    // when a drop cycle rolls over and would re-roll a crown mid-flight.
    const float seed = events[i].time * 0.37f + events[i].pos.x * 0.113f + events[i].pos.z * 0.071f;

    // The splash follows the ball: the crown stays centred under it while it
    // drifts, and the foot sits on the surface that is there now. The ball
    // itself lets the shader keep the water out of it.
    const MetalBody ball = EvalMetalBody(events[i].sphere, t);
    const float cx = ball.center.x;
    const float cz = ball.center.z;
    const float surfY = CpuWaveHeight(cx, cz, (float)t, gCamPos.x, gCamPos.z);
    const float foot = MetalWaterlineRadius(ball, surfY);
    const float sc = MetalSplashScale(ball);
    auto pushInstance = [&](float radius, float height, float rise,
                            float alpha, float jet) {
      inst.push_back(cx);
      inst.push_back(surfY);
      inst.push_back(cz);
      inst.push_back(radius);
      inst.push_back(ball.center.x);
      inst.push_back(ball.center.y);
      inst.push_back(ball.center.z);
      inst.push_back(ball.radius);
      inst.push_back(height);
      inst.push_back(rise);
      inst.push_back(alpha);
      inst.push_back(jet);
      inst.push_back(seed);
      inst.push_back(foot);
      inst.push_back(0.0f);
      inst.push_back(0.0f);
    };

    // Crown: grows fast, holds, then drops back into the sea.
    const float rise = SmoothStepF(0.0f, 0.14f, k) * (1.0f - SmoothStepF(0.34f, 0.94f, k));
    if (rise > 0.001f) {
      const float scale = 0.55f + 0.030f * speed;
      const float baseR = (0.85f + 1.35f * std::sqrt(k)) * scale * sc;
      const float height = (0.95f + 0.050f * speed) * strength * sc;
      const float alpha = strength * 0.95f * (1.0f - SmoothStepF(0.72f, 1.0f, k));
      pushInstance(baseR, height, rise, alpha, 0.0f);
    }

    // Jet: the central column that follows the ball back up, a beat later.
    const float jAge = age - 0.22f;
    const float jLife = 1.15f;
    if (jAge > 0.0f && jAge < jLife) {
      const float jk = jAge / jLife;
      const float jRise = SmoothStepF(0.0f, 0.30f, jk) * (1.0f - SmoothStepF(0.45f, 1.0f, jk));
      const float jScale = 0.55f + 0.030f * speed;
      const float baseR = (0.85f + 1.35f * std::sqrt(k)) * jScale * sc;
      const float height = (0.95f + 0.050f * speed) * strength * sc;
      pushInstance(baseR * 0.58f, height * 1.45f, jRise,
                   strength * 0.90f * (1.0f - 0.55f * jk), 1.0f);
    }
  }
  if (inst.empty()) return;

  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  glUseProgram(gCrownProg.handle);
  glUniformMatrix4fv(gCrownProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform3f(gCrownProg.loc("uEyePos"), gCamPos.x, gCamPos.y, gCamPos.z);
  glUniform3f(gCrownProg.loc("uSunDir"), gSunDir.x, gSunDir.y, gSunDir.z);
  glUniform1f(gCrownProg.loc("uTime"), (float)t);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gFoamTex);
  glUniform1i(gCrownProg.loc("uFoamTex"), 0);

  // Water is a thin sheet: draw both sides, blend, do not hide what is behind.
  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(gCrownVao);
  glBindBuffer(GL_ARRAY_BUFFER, gCrownInstVbo);
  const size_t bytes = inst.size() * sizeof(float);
  if (bytes > gCrownInstCapacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, inst.data(), GL_DYNAMIC_DRAW);
    gCrownInstCapacity = bytes;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, inst.data());
  }
  glDrawElementsInstanced(GL_TRIANGLES, gCrownIndexCount, GL_UNSIGNED_INT,
                          nullptr, (GLsizei)(inst.size() / 16));

  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
}

static void DrawSplashParticles(double t, const Mat4 &view) {
  MetalSplash events[kMetalSplashMax];
  const int n = GatherSplashes(t, events, kMetalSplashMax);

  static std::vector<float> verts;
  verts.clear();
  const float life = 2.1f;
  const int kDrops = 240;

  // Every ball that is on screen, so no drop can sit in one of them.
  MetalBody balls[kMetalCount];
  int ballCount = 0;
  for (int i = 0; i < kMetalCount; i++) {
    const MetalBody b = EvalMetalBody(i, t);
    if (b.visible) balls[ballCount++] = b;
  }

  for (int i = 0; i < n; i++) {
    const float age = (float)(t - events[i].time);
    if (age <= 0.0f || age > life) continue;
    // Same reason as the crown: the seed must not follow the gather index.
    const int seed = (int)(events[i].time * 977.0f) + (int)(events[i].pos.x * 977.0f)
                   + (int)(events[i].pos.z * 613.0f) + 1048576;
    const float strength = events[i].strength;
    const float impactSpeed = events[i].speed;
    // Centred under the ball, like the crown.
    const MetalBody ball = EvalMetalBody(events[i].sphere, t);
    const float cx = ball.center.x;
    const float cz = ball.center.z;
    const float surfY = CpuWaveHeight(cx, cz, (float)t, gCamPos.x, gCamPos.z);
    const float foot = MetalWaterlineRadius(ball, surfY);
    const float sc = MetalSplashScale(ball);
    const float dropLifeScale = 0.62f + 0.38f * sc;

    // Droplets: a crown thrown outward plus a slower central jet. Each one
    // flies a ballistic arc with air drag, so it rises, hangs and falls back.
    for (int j = 0; j < kDrops; j++) {
      const float a1 = Hash01(j, 1, seed);
      const float a2 = Hash01(j, 2, seed);
      const float a3 = Hash01(j, 3, seed);
      const float a4 = Hash01(j, 4, seed);
      const float dropLife = (0.55f + 1.05f * a4) * dropLifeScale;
      if (age > dropLife) continue;

      const float ang = a1 * 6.2831853f;
      const float rim = (a2 < 0.22f) ? 0.10f : (0.45f + 0.75f * a2);
      const float speed = impactSpeed * sc * (0.15f + 0.32f * a3)
                        * (0.55f + 0.45f * strength);
      const float tilt = 0.26f + 0.80f * a3; // radians away from vertical
      const float vy = speed * std::cos(tilt);
      const float vr = speed * std::sin(tilt) * (0.35f + rim);
      // Time-integral of a decaying velocity: fast at first, then slowing.
      const float travel = (1.0f - std::exp(-1.25f * age)) / 1.25f;

      // Launch from the waterline ring, not the middle of the ball, so no drop
      // starts inside the sphere and pops out of it.
      const float reach = foot + vr * travel;
      Vec3 p = {cx + std::cos(ang) * reach,
                surfY + vy * travel - 0.5f * kMetalGravity * age * age,
                cz + std::sin(ang) * reach};
      if (p.y < surfY - 0.15f) continue; // already back in the sea
      if (MetalInsideAnyBall(balls, ballCount, p)) continue; // water cannot be there
      // A drop a metre from the lens reads as a floating ball, not spray.
      const float ndx = p.x - gCamPos.x, ndy = p.y - gCamPos.y, ndz = p.z - gCamPos.z;
      if (ndx * ndx + ndy * ndy + ndz * ndz < 2.25f) continue;

      const float fade = std::pow(std::fmax(0.0f, 1.0f - age / dropLife), 1.5f);
      // A few fat blobs among a lot of fine spray.
      const float size = sc * (a3 > 0.82f ? 0.130f + 0.110f * a1
                                          : 0.032f + 0.060f * a1 * a1);
      verts.push_back(p.x);
      verts.push_back(p.y);
      verts.push_back(p.z);
      verts.push_back(fade * strength * 0.95f);
      verts.push_back(size);
      verts.push_back(0.0f); // hard droplet
    }

    // Mist: fine atomised water that swells and drifts off the impact point.
    for (int j = 0; j < 44; j++) {
      const float b1 = Hash01(j, 11, seed);
      const float b2 = Hash01(j, 12, seed);
      const float b3 = Hash01(j, 13, seed);
      const float mistLife = (1.1f + 0.9f * b3) * dropLifeScale;
      if (age > mistLife) continue;
      const float ang = b1 * 6.2831853f;
      const float r = foot + sc * (0.5f + 1.9f * b2)
                    * (0.8f + 0.9f * std::sqrt(age));
      Vec3 p = {cx + std::cos(ang) * r,
                surfY + sc * (0.35f + 1.1f * b3) * age,
                cz + std::sin(ang) * r};
      if (MetalInsideAnyBall(balls, ballCount, p)) continue;
      const float fade = (1.0f - age / mistLife) * (1.0f - age / mistLife);
      verts.push_back(p.x);
      verts.push_back(p.y);
      verts.push_back(p.z);
      verts.push_back(fade * strength * 0.55f);
      verts.push_back(sc * (0.50f + 0.95f * (0.6f + age)));
      verts.push_back(1.0f); // soft mist
    }
  }
  if (verts.empty()) return;

  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  glUseProgram(gSplashProg.handle);
  glUniformMatrix4fv(gSplashProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform1f(gSplashProg.loc("uPxScale"),
              (float)postproc::RenderHeight(gPost) * 1.20711f);

  glBindBuffer(GL_ARRAY_BUFFER, gSplashVbo);
  const size_t bytes = verts.size() * sizeof(float);
  if (bytes > gSplashCapacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, verts.data(), GL_DYNAMIC_DRAW);
    gSplashCapacity = bytes;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, verts.data());
  }

  glEnable(GL_PROGRAM_POINT_SIZE);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(gSplashVao);
  glDrawElementsInstanced(GL_POINTS, 1, GL_UNSIGNED_INT, nullptr,
                          (GLsizei)(verts.size() / 6));
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDisable(GL_PROGRAM_POINT_SIZE);
  glDepthMask(GL_TRUE);

  (void)life;
}

static void DrawMetalSpheres(const Mat4 &view, const Vec3 &eye, double t) {
  float sphereData[kMetalDrawMax * 4];
  float tintData[kMetalDrawMax * 3];
  // One 8-float instance per ball: centre+radius, tint.
  static std::vector<float> inst;
  inst.clear();
  int active = 0;

  for (int i = 0; i < kMetalCount; i++) {
    const MetalBody b = EvalMetalBody(i, t);
    // Keep the ball while any part of it is above the surface: the sea hides
    // the rest. Only a body fully under the water may not reflect into others.
    if (!b.visible || b.center.y < -b.radius) continue;
    if (active >= kMetalDrawMax) continue;
    const float sx = b.center.x, sy = b.center.y, sz = b.center.z, sr = b.radius;
    sphereData[active * 4 + 0] = sx;
    sphereData[active * 4 + 1] = sy;
    sphereData[active * 4 + 2] = sz;
    sphereData[active * 4 + 3] = sr;
    tintData[active * 3 + 0] = kMetalTint[i][0];
    tintData[active * 3 + 1] = kMetalTint[i][1];
    tintData[active * 3 + 2] = kMetalTint[i][2];
    inst.push_back(sx);
    inst.push_back(sy);
    inst.push_back(sz);
    inst.push_back(sr);
    inst.push_back(kMetalTint[i][0]);
    inst.push_back(kMetalTint[i][1]);
    inst.push_back(kMetalTint[i][2]);
    inst.push_back(0.0f);
    active++;
  }
  if (!active) return;

  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  glUseProgram(gMetalProg.handle);
  glUniformMatrix4fv(gMetalProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform3f(gMetalProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(gMetalProg.loc("uSunDir"), gSunDir.x, gSunDir.y, gSunDir.z);
  glUniform1f(gMetalProg.loc("uTime"), (float)t);
  glUniform1f(gMetalProg.loc("uHdrOut"), gPost.ready ? 1.0f : 0.0f);
  glUniform1i(gMetalProg.loc("uSphereCount"), active);
  glUniform4fv(gMetalProg.loc("uSpheres[0]"), active, sphereData);
  glUniform3fv(gMetalProg.loc("uSphereTint[0]"), active, tintData);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvCube);
  glUniform1i(gMetalProg.loc("uSkyEnvTex"), 1);
  UploadWaveSpectrum(gMetalProg.handle);

  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glBindVertexArray(gMetalMesh.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gMetalInstVbo);
  const size_t bytes = inst.size() * sizeof(float);
  if (bytes > gMetalInstCapacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, inst.data(), GL_DYNAMIC_DRAW);
    gMetalInstCapacity = bytes;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, inst.data());
  }
  glDrawElementsInstanced(GL_TRIANGLES, gMetalMesh.indexCount,
                          GL_UNSIGNED_INT, nullptr, active);
  glBindVertexArray(0);
  glActiveTexture(GL_TEXTURE0);
}

static void RenderHUD() {
  char line1[128];
  std::snprintf(line1, sizeof(line1), "FPS: %d", gFps);
  RenderText(16.0f, 16.0f, line1);
}

static void DrawPauseMenu() {
  benchpause::DrawMenu(gWindowWidth, gWindowHeight,
                       [](float x, float y, const char *text, float scale) {
                         RenderText(x, y, text, scale);
                       });
}

// Pause menu Restart: start the scene clock, statistics and GPU timer over
// from zero without rebuilding the GL scene.
static void RestartBenchmark() {
  gStartTime = benchpause::EffectiveNow();
  gFpsTimer = gStartTime;
  gSceneTime = 0.0;
  gEnvLastT = -1e30;
  gResultsShown = false;
  gFusedDone = false;
  gFps = 0;
  gSmoothFps = 0.0;
  gFrame = 0;
  gFrameAccum = 0;
  gStats.Reset();
  gGpu.lastMs = 0.0;
  gGpu.totalMs = 0.0;
  gGpu.samples = 0;
  gGpu.head = 0;
  gGpu.pending = 0;
  std::printf("Benchmark restarted\n");
  std::fflush(stdout);
}

static void RenderResults() {
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  glClearColor(0.012f, 0.012f, 0.022f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  char big[96], timeLine[128], hint[96];
  char frameLine[160], gpuLine[128];
  std::snprintf(big, sizeof(big), "SCORE : %.0f", gResultsScore);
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
  RenderText(cx - TextWidth(big, 4.0f) * 0.5f, cy - 42.0f, big, 4.0f);
  RenderText(cx - TextWidth(timeLine, 2.0f) * 0.5f, cy + 30.0f, timeLine);
  RenderText(cx - TextWidth(hint, 2.0f) * 0.5f, cy + 64.0f, hint);
  // Narrow windows take a smaller face rather than running off the edge.
  const float frameScale = std::min(
      2.0f, ((float)gWindowWidth - 40.0f) /
                std::max(TextWidth(frameLine, 1.0f), 1.0f));
  RenderText(cx - TextWidth(frameLine, frameScale) * 0.5f, cy + 98.0f,
             frameLine, frameScale);
  const float gpuScale = std::min(
      2.0f, ((float)gWindowWidth - 40.0f) /
                std::max(TextWidth(gpuLine, 1.0f), 1.0f));
  RenderText(cx - TextWidth(gpuLine, gpuScale) * 0.5f, cy + 132.0f,
             gpuLine, gpuScale);
  if (runreport::compareValid()) {
    char cmp[160];
    runreport::formatCompare(cmp, sizeof(cmp));
    const float cmpScale = std::min(
        2.0f, ((float)gWindowWidth - 40.0f) /
                  std::max(TextWidth(cmp, 1.0f), 1.0f));
    RenderText(cx - TextWidth(cmp, cmpScale) * 0.5f, cy + 166.0f, cmp,
               cmpScale);
  }
}

static void WriteScreenshotPPM(const char *path);

static void RenderScene() {
  // Paused time (menu open, including the focus-loss pause) is removed from
  // the clock, so the scene holds its frame and the run keeps its time.
  const double now = benchpause::Clock(NowSeconds());
  const bool paused = benchpause::state().menu;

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
  Mat4 envProj;
  Mat4Perspective(envProj, 90.0f, 1.0f, 0.1f, 20.0f);
  // The clouds drift slowly, so the six-face sky capture is refreshed at 5 Hz
  // instead of every frame; a time jump (capture or restart) refreshes at once.
  if (gEnvLastT < -1e20 || std::fabs(t - gEnvLastT) >= 0.20) {
    DrawSkyToEnvMap(envProj);
    gEnvLastT = t;
  }
  DumpEnvFacesOnce();

  // ---- pass 2: main framebuffer (HDR camera target when available) ----
  if (!paused) gGpu.Begin(); // paused frames are not part of the GPU average
  const bool hdr = postproc::Begin(gPost, gWindowWidth, gWindowHeight);
  glViewport(0, 0, hdr ? postproc::RenderWidth(gPost) : gWindowWidth,
             hdr ? postproc::RenderHeight(gPost) : gWindowHeight);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  DrawSkyScreen(view, eye);
  DrawSea(view, gSceneTime, eye);
  DrawSplashRings(gSceneTime, view);
  DrawMetalSpheres(view, eye, gSceneTime);
  // The crown is a sheet in front of and behind the ball: draw it after the
  // spheres so its depth is tested against them and its near wall blends over.
  DrawSplashCrown(gSceneTime, view);
  DrawSplashParticles(gSceneTime, view);
  if (hdr) postproc::End(gPost, gPostSettings, t);
  if (!paused) {
    gGpu.End();
    gGpu.Collect();
  }
  if (gWarmRender) {
    // Hidden warm-up frame: the loading card is drawn over it next.
    glBindVertexArray(0);
    return;
  }
  RenderHUD();
  if (paused) DrawPauseMenu();
  if (benchpause::TakeCapture()) {
    benchpause::SaveCapture("electrobench-capture", gWindowWidth, gWindowHeight);
  }

  if (!paused && gScreenshotPath && gNextShot < gShotTimes.size() &&
      now - gStartTime >= (double)gShotTimes[gNextShot]) {
    WriteScreenshotPPM(gScreenshotPath);
    gNextShot++;
    if (gNextShot >= gShotTimes.size()) {
      SDL_Quit();
      std::exit(0);
    }
  }

    SDL_GL_SwapWindow(gWindow);

  if (paused) return; // statistics and timers only count running frames

  // ---- fps + benchmark timer ----
  gFrame++;
  gFrameAccum++;
  static double lastFrameTime = -1.0;
  double frameDt = lastFrameTime < 0.0 ? 0.0 : now - lastFrameTime;
  lastFrameTime = now;
  gStats.Add(frameDt);
  double dt = now - gFpsTimer;
  if (gTimingsVerbose && dt >= 1.0)
    std::printf("  [timings] scene 2: %d frames in %.2fs, %.2f ms/frame, GPU %.2f ms\n",
                gFrameAccum, dt, 1000.0 * dt / (gFrameAccum > 0 ? gFrameAccum : 1),
                gGpu.LastMs());
  if (dt >= 1.0) {
    gFps = (int)std::lround(gFrameAccum / dt);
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
    std::printf("Benchmark Results - Time : %.1fs, Average FPS : %.1f, Score : %.0f\n",
                elapsed, fps, score);
    gStats.Print("scene 2");
    if (gGpu.Samples() > 0)
      std::printf("GPU timing (scene 2): average %.2f ms/frame, CPU submit %.2f ms/frame\n",
                  gGpu.AverageMs(),
                  1000.0 / (fps > 0.0 ? fps : 1.0) - gGpu.AverageMs());
    std::fflush(stdout);
    runreport::recordSceneResult(1, score, fps, gStats, gGpu, gWindowWidth,
                                 gWindowHeight);
    if (gStandaloneScene) runreport::finalizeRun("scene2", score);
    gFusedTideScore = score;
    gFusedTideFps = fps;
    gResultsElapsed = elapsed;
    gResultsFps = fps;
    gResultsScore = score;
    gResultsShownAt = now;
    gResultsShown = true;
  }
}

static void ProcessKeys(const SDL_Event &event) {
  if (gResultsShown) {
    if (event.key.keysym.sym == SDLK_ESCAPE) gQuit = true;
    return;
  }
  benchpause::OnKeyDown(event.key.keysym.sym);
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
  std::vector<unsigned char> rgb((size_t)w * h * 3);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
  FILE *f = std::fopen(path, "wb");
  if (!f) {
    std::fprintf(stderr, "Cannot write screenshot %s\n", path);
    return;
  }
  std::fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = h - 1; y >= 0; y--) 
    std::fwrite(&rgb[(size_t)y * w * 3], 1, (size_t)w * 3, f);
  std::fclose(f);
  std::printf("Screenshot written: %s\n", path);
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
                             | BenchCreateFullscreenFlag());
  if (!gWindow) {
    std::fprintf(stderr, "Window could not be created! SDL_Error: %s\n", SDL_GetError());
    return EXIT_FAILURE;
  }
  gContext = SDL_GL_CreateContext(gWindow);
  if (!gContext) {
    std::printf("Dusk ocean scene: OpenGL 3.3 core context unavailable — skipping this scene\n");
    std::fflush(stdout);
    SDL_Quit();
    if (gaveUpOut) *gaveUpOut = true;
    return 1;
  }
  BenchApplyDesktopFullscreen(gWindow);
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
  std::printf("Display: %s %dx%d | capture with Win+PrtScr, or --screenshot FILE (outputs a ppm file)\n",
              gWindowedMode ? "windowed" : "borderless fullscreen",
              gWindowWidth, gWindowHeight);
  std::fflush(stdout);
  SDL_GL_SetSwapInterval(0);

  // GLEW built for GLX (as most Linux distributions ship it) loads every GL function on an EGL
  // context too (SDL on Wayland), and then returns GLEW_ERROR_NO_GLX_DISPLAY: not a failure
  GLenum glewError = glewInit();
  if (glewError != GLEW_OK && glewError != GLEW_ERROR_NO_GLX_DISPLAY) {
    std::fprintf(stderr, "glewInit failed: %s\n", glewGetErrorString(glewError));
    return EXIT_FAILURE;
  }

  {
    const char *gpuRenderer = (const char *)glGetString(GL_RENDERER);
    const char *gpuVendor = (const char *)glGetString(GL_VENDOR);
    const char *gpuVersion = (const char *)glGetString(GL_VERSION);
    hardware::recordGpu(gpuRenderer, gpuVendor, gpuVersion);
    std::printf("GPU: %s | %s | %s\n", gpuRenderer ? gpuRenderer : "(unknown)",
                gpuVendor ? gpuVendor : "(unknown)",
                gpuVersion ? gpuVersion : "(unknown)");
  }

  // The loading card runs in this scene's GL 3.3 context. Setup() compiles
  // the shaders and loads the assets while the card is already on screen,
  // then one hidden scene frame pre-warms the pipelines. Automated captures
  // (--screenshot / --shot-times) skip the card and the warm-up.
  const bool skipLoading = gScreenshotPath != nullptr || !gShotTimes.empty();
  loading_card::Renderer loadingCard;
  const bool loadingScreen = !skipLoading && loadingCard.Init();
  const double loadingStart = loading_card::NowSeconds();
  if (loadingScreen) {
    loadingCard.Draw(gWindowWidth, gWindowHeight, 0.35, 2, 3,
                     "DUSK OCEAN", 0.36f, 0.76f, 1.00f);
    SDL_GL_SwapWindow(gWindow);
  }

  Setup();

  gStartTime = NowSeconds();
  gFpsTimer = gStartTime;
  benchpause::ResetAll();

  if (loadingScreen) {
    gWarmRender = true;
    gStartTime = NowSeconds() - 5.5;
    gFpsTimer = gStartTime;
    RenderScene();
    gWarmRender = false;
    glFinish();
    auto onLoadingResize = [](int w, int h) { ChangeSize(w, h); };
    const bool loaded = loading_card::FinishLoading(
        loadingCard, gWindow, gWindowWidth, gWindowHeight, loadingStart,
        2, 3, "DUSK OCEAN", 0.36f, 0.76f, 1.00f, onLoadingResize);
    loadingCard.Shutdown();
    if (!loaded) {
      SDL_GL_DeleteContext(gContext);
      SDL_DestroyWindow(gWindow);
      SDL_Quit();
      return 2;
    }
    gStartTime = NowSeconds();
    gFpsTimer = gStartTime;
    gSceneTime = 0.0;
    gEnvLastT = -1e30;
    gResultsShown = false;
    gFusedDone = false;
    gQuit = false;
    gFrame = 0;
    gFps = 0;
    gFrameAccum = 0;
    gSmoothFps = 0.0;
    gStats.Reset();
    gGpu.lastMs = 0.0;
    gGpu.totalMs = 0.0;
    gGpu.samples = 0;
    gGpu.head = 0;
    gGpu.pending = 0;
    benchpause::ResetAll();
    SDL_SetWindowTitle(gWindow, NAME);
  }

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
        } else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST &&
                   event.window.windowID == SDL_GetWindowID(gWindow)) {
          // Only this window counts: a focus event left over from the loading
          // window or another scene's window must not pause the run.
          if (!gResultsShown) benchpause::OnFocusLost();
        }
      }
    }
    if (benchpause::TakeRestart()) RestartBenchmark();
    if (benchpause::TakeQuit()) gQuit = true;
    RenderScene();
  }

  SDL_GL_DeleteContext(gContext);
  SDL_DestroyWindow(gWindow);
  SDL_Quit();
  if (gQuit) return 2;
  return 0;
}

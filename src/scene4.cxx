// ElectroBench — scene 4 of the single ElectroBench binary: "Cliffhanger", a
// snowy mountain airbase tribute. One GL 3.3 context, the shared HDR camera
// pipeline, instanced pines with culling and LOD, snow and smoke overdraw,
// dynamic explosion lights, a depth-limited volumetric blizzard, shockwave
// distortion, terrain tracks and thousands of GPU-driven snow streaks.
//
// Like scenes 1-3 this translation unit exports one entry point,
// RunCliffScene(), and is linked straight into the ElectroBench executable.

#include <algorithm>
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
#include "../lib/hud_font.hxx"
#include "../lib/loading_card.hxx"

#define CLIFF_NAME "ElectroBench - Scene 4"
#define CLIFF_WIDTH 1280
#define CLIFF_HEIGHT 720
#define CLIFF_BENCH_MS 45000

// --------------------------------------------------------------- math block
struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };
static inline Vec3 V3(float x, float y, float z) { return {x, y, z}; }
static inline Vec3 VAdd(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 VSub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline Vec3 VScale(const Vec3 &a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float VDot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 VCross(const Vec3 &a, const Vec3 &b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static inline float VLen(const Vec3 &a) { return std::sqrt(VDot(a, a)); }
static inline Vec3 VNorm(const Vec3 &a) {
  float l = VLen(a);
  return l > 1e-7f ? VScale(a, 1.0f / l) : Vec3{0.0f, 1.0f, 0.0f};
}
static inline Vec3 VMix(const Vec3 &a, const Vec3 &b, float t) {
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
static inline float ClampF(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float SmoothStepF(float a, float b, float x) {
  float t = ClampF((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

using Mat4 = std::array<float, 16>;
static void Mat4Identity(Mat4 &m) {
  m.fill(0.0f);
  m[0] = m[5] = m[10] = m[15] = 1.0f;
}
static void Mat4Multiply(Mat4 &out, const Mat4 &a, const Mat4 &b) {
  Mat4 r{};
  for (int c = 0; c < 4; c++)
    for (int rw = 0; rw < 4; rw++) {
      float s = 0.0f;
      for (int k = 0; k < 4; k++) s += a[k * 4 + rw] * b[c * 4 + k];
      r[c * 4 + rw] = s;
    }
  out = r;
}
static void Mat4Perspective(Mat4 &m, float fovYDeg, float aspect, float zn, float zf) {
  m.fill(0.0f);
  float f = 1.0f / std::tan(fovYDeg * 3.14159265358979f / 360.0f);
  m[0] = f / aspect;
  m[5] = f;
  m[10] = (zf + zn) / (zn - zf);
  m[11] = -1.0f;
  m[14] = (2.0f * zf * zn) / (zn - zf);
}
static void Mat4LookAt(Mat4 &m, const Vec3 &eye, const Vec3 &center, const Vec3 &up) {
  Vec3 f = VNorm(VSub(center, eye));
  Vec3 s = VNorm(VCross(f, up));
  Vec3 u = VCross(s, f);
  Mat4 r{};
  r[0] = s.x;  r[4] = s.y;  r[8]  = s.z;
  r[1] = u.x;  r[5] = u.y;  r[9]  = u.z;
  r[2] = -f.x; r[6] = -f.y; r[10] = -f.z;
  r[12] = -VDot(s, eye);
  r[13] = -VDot(u, eye);
  r[14] = VDot(f, eye);
  r[15] = 1.0f;
  m = r;
}
static void Mat4Ortho(Mat4 &m, float l, float r, float b, float t, float n, float f) {
  m.fill(0.0f);
  m[0] = 2.0f / (r - l);
  m[5] = 2.0f / (t - b);
  m[10] = -2.0f / (f - n);
  m[12] = -(r + l) / (r - l);
  m[13] = -(t + b) / (t - b);
  m[14] = -(f + n) / (f - n);
  m[15] = 1.0f;
}
static Mat4 MakeModel(const Vec3 &pos, float yaw, float pitch, float roll,
                      const Vec3 &scale) {
  float cy = std::cos(yaw), sy = std::sin(yaw);
  float cp = std::cos(pitch), sp = std::sin(pitch);
  float cr = std::cos(roll), sr = std::sin(roll);
  Vec3 ex{cy * cr + sy * sp * sr, cp * sr, -sy * cr + cy * sp * sr};
  Vec3 ey{-cy * sr + sy * sp * cr, cp * cr, sy * sr + cy * sp * cr};
  Vec3 ez{sy * cp, -sp, cy * cp};
  ex = VScale(ex, scale.x);
  ey = VScale(ey, scale.y);
  ez = VScale(ez, scale.z);
  Mat4 m;
  m[0] = ex.x;  m[1] = ex.y;  m[2] = ex.z;  m[3] = 0.0f;
  m[4] = ey.x;  m[5] = ey.y;  m[6] = ey.z;  m[7] = 0.0f;
  m[8] = ez.x;  m[9] = ez.y;  m[10] = ez.z; m[11] = 0.0f;
  m[12] = pos.x; m[13] = pos.y; m[14] = pos.z; m[15] = 1.0f;
  return m;
}
static void Mat4InverseViewProj(const Mat4 &view, float fovYDeg, float aspect,
                                float zn, float zf, const Vec3 &eye, Mat4 &out) {
  // Inverse of the rigid view matrix.
  Mat4 invView;
  invView.fill(0.0f);
  invView[0] = view[0]; invView[1] = view[4]; invView[2] = view[8];
  invView[4] = view[1]; invView[5] = view[5]; invView[6] = view[9];
  invView[8] = view[2]; invView[9] = view[6]; invView[10] = view[10];
  invView[12] = eye.x; invView[13] = eye.y; invView[14] = eye.z; invView[15] = 1.0f;

  float f = 1.0f / std::tan(fovYDeg * 3.14159265358979f / 360.0f);
  float A = (zf + zn) / (zn - zf);
  float B = (2.0f * zf * zn) / (zn - zf);
  float m00 = f / aspect;
  float m11 = f;
  Mat4 invProj;
  invProj.fill(0.0f);
  invProj[0] = B / m00;
  invProj[5] = B / m11;
  invProj[11] = 1.0f;
  invProj[14] = -B;
  invProj[15] = A;
  Mat4Multiply(out, invView, invProj);
}

// --------------------------------------------------------------- CPU hashing
static float Hash01(int x, int y, int seed = 0) {
  unsigned int h = (unsigned int)x * 374761393u + (unsigned int)y * 668265263u +
                   (unsigned int)seed * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  h ^= h >> 16;
  return (float)(h & 0xffffffu) / 16777216.0f;
}
static float VNoise2(float x, float y) {
  int xi = (int)std::floor(x), yi = (int)std::floor(y);
  float fx = x - xi, fy = y - yi;
  fx = fx * fx * (3.0f - 2.0f * fx);
  fy = fy * fy * (3.0f - 2.0f * fy);
  float a = Hash01(xi, yi, 11);
  float b = Hash01(xi + 1, yi, 11);
  float c = Hash01(xi, yi + 1, 11);
  float d = Hash01(xi + 1, yi + 1, 11);
  return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}
static float Fbm2(float x, float y, int oct) {
  float n = 0.0f, amp = 0.5f, norm = 0.0f;
  for (int i = 0; i < oct; i++) {
    n += amp * VNoise2(x, y);
    norm += amp;
    float nx = x * 0.8f - y * 0.6f, ny = x * 0.6f + y * 0.8f;
    x = nx * 2.03f + 17.3f;
    y = ny * 2.03f + 9.1f;
    amp *= 0.5f;
  }
  return n / norm;
}
static float Ridged2(float x, float y, int oct) {
  float n = 0.0f, amp = 0.55f, norm = 0.0f;
  for (int i = 0; i < oct; i++) {
    float v = 1.0f - std::fabs(VNoise2(x, y) * 2.0f - 1.0f);
    n += amp * v * v;
    norm += amp;
    float nx = x * 0.8f - y * 0.6f, ny = x * 0.6f + y * 0.8f;
    x = nx * 2.05f + 13.7f;
    y = ny * 2.05f + 7.3f;
    amp *= 0.5f;
  }
  return n / norm;
}

// ------------------------------------------------------------------ terrain
// Flat airbase rectangle in the valley, steep snowy walls on three sides and a
// cliff drop past the runway ramp at +Z for the cliffhanger finale.
static float TerrainHeight(float x, float z) {
  float ridge = Ridged2(x * 0.016f + 4.1f, z * 0.016f - 2.3f, 4);
  float roll = Fbm2(x * 0.032f + 10.2f, z * 0.032f + 5.7f, 4);
  float edge = std::fmax(std::fabs(x) / 86.0f, std::fabs(z + 5.0f) / 112.0f);
  edge += (roll - 0.5f) * 0.05f;
  // The walls rise over a wider band so they read as snow-laden slopes with
  // terraces and gullies rather than as a cliff around the valley.
  float m = SmoothStepF(0.90f, 2.05f, edge);
  float h = m * (34.0f + 116.0f * ridge * ridge + 28.0f * roll);
  h += SmoothStepF(1.60f, 3.1f, edge) * (58.0f + 88.0f * ridge);
  // Gullies and spurs cut into the slopes.
  h += m * (Ridged2(x * 0.045f + 1.7f, z * 0.045f + 8.1f, 3) - 0.45f) * 9.0f;
  // Cliff fall past z = 84 inside the runway corridor.
  float drop = SmoothStepF(84.0f, 102.0f, z) *
               (1.0f - SmoothStepF(34.0f, 64.0f, std::fabs(x))) * 56.0f;
  h -= drop;
  return h;
}
static Vec3 TerrainNormal(float x, float z, float e = 1.6f) {
  float hx = TerrainHeight(x + e, z) - TerrainHeight(x - e, z);
  float hz = TerrainHeight(x, z + e) - TerrainHeight(x, z - e);
  return VNorm(V3(-hx, 2.0f * e, -hz));
}

// ---------------------------------------------------------------- shader I/O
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
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
    std::fprintf(stderr, "cliff scene: %s shader failed:\n%s\n", name, log);
  }
  return sh;
}
static Program LinkProgram(const char *vsPath, const char *fsPath) {
  std::string vs, fs;
  if (!readAssetText(vsPath, vs) || !readAssetText(fsPath, fs)) {
    std::fprintf(stderr, "cliff scene: cannot read shader %s or %s\n", vsPath, fsPath);
    return {};
  }
  Program p;
  p.handle = glCreateProgram();
  GLuint v = CompileShader(GL_VERTEX_SHADER, vs.c_str(), vsPath);
  GLuint fr = CompileShader(GL_FRAGMENT_SHADER, fs.c_str(), fsPath);
  glAttachShader(p.handle, v);
  glAttachShader(p.handle, fr);
  glLinkProgram(p.handle);
  GLint ok = 0;
  glGetProgramiv(p.handle, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetProgramInfoLog(p.handle, sizeof(log), nullptr, log);
    std::fprintf(stderr, "cliff scene: link %s+%s failed:\n%s\n", vsPath, fsPath, log);
  }
  glDeleteShader(v);
  glDeleteShader(fr);
  return p;
}

static double NowSeconds() {
  return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

// --------------------------------------------------------------- mesh builder
struct Vertex {
  float px, py, pz;
  float nx, ny, nz;
  float u, v;
  float r, g, b, a;
  float mat;
};
struct MeshData {
  std::vector<Vertex> v;
  std::vector<unsigned int> idx;
};
struct MeshBuilder {
  MeshData *d = nullptr;
  void Vert(const Vec3 &p, const Vec3 &n, const Vec3 &c, float mat,
            float u = 0.0f, float v = 0.0f) {
    Vertex x{p.x, p.y, p.z, n.x, n.y, n.z, u, v, c.x, c.y, c.z, 1.0f, mat};
    d->v.push_back(x);
  }
  unsigned int AddVertex(const Vec3 &p, const Vec3 &n, const Vec3 &c, float mat) {
    Vert(p, n, c, mat);
    return (unsigned int)d->v.size() - 1;
  }
  void Quad(const Vec3 &a, const Vec3 &b, const Vec3 &c, const Vec3 &dd,
            const Vec3 &n, const Vec3 &col, float mat) {
    unsigned int i = (unsigned int)d->v.size();
    Vert(a, n, col, mat, 0, 0);
    Vert(b, n, col, mat, 1, 0);
    Vert(c, n, col, mat, 1, 1);
    Vert(dd, n, col, mat, 0, 1);
    d->idx.push_back(i); d->idx.push_back(i + 1); d->idx.push_back(i + 2);
    d->idx.push_back(i); d->idx.push_back(i + 2); d->idx.push_back(i + 3);
  }
  void Box(const Vec3 &center, const Vec3 &half, const Vec3 &col, float mat,
           float yaw = 0.0f, float pitch = 0.0f, float roll = 0.0f) {
    float cy = std::cos(yaw), sy = std::sin(yaw);
    float cp = std::cos(pitch), sp = std::sin(pitch);
    float cr = std::cos(roll), sr = std::sin(roll);
    Vec3 ex{cy * cr + sy * sp * sr, cp * sr, -sy * cr + cy * sp * sr};
    Vec3 ey{-cy * sr + sy * sp * cr, cp * cr, sy * sr + cy * sp * cr};
    Vec3 ez{sy * cp, -sp, cy * cp};
    Vec3 hx = VScale(ex, half.x), hy = VScale(ey, half.y), hz = VScale(ez, half.z);
    auto corner = [&](float sx, float sy2, float sz) {
      return VAdd(center, VAdd(VScale(hx, sx), VAdd(VScale(hy, sy2), VScale(hz, sz))));
    };
    Quad(corner(1, -1, -1), corner(1, 1, -1), corner(1, 1, 1), corner(1, -1, 1), ex, col, mat);
    Quad(corner(-1, -1, 1), corner(-1, 1, 1), corner(-1, 1, -1), corner(-1, -1, -1), VScale(ex, -1), col, mat);
    Quad(corner(-1, 1, -1), corner(-1, 1, 1), corner(1, 1, 1), corner(1, 1, -1), ey, col, mat);
    Quad(corner(-1, -1, 1), corner(-1, -1, -1), corner(1, -1, -1), corner(1, -1, 1), VScale(ey, -1), col, mat);
    Quad(corner(-1, -1, 1), corner(1, -1, 1), corner(1, 1, 1), corner(-1, 1, 1), ez, col, mat);
    Quad(corner(1, -1, -1), corner(-1, -1, -1), corner(-1, 1, -1), corner(1, 1, -1), VScale(ez, -1), col, mat);
  }
  void Cylinder(const Vec3 &a, const Vec3 &b, float ra, float rb, int seg,
                const Vec3 &col, float mat) {
    Vec3 axis = VSub(b, a);
    float len = VLen(axis);
    if (len < 1e-5f) return;
    Vec3 ay = VScale(axis, 1.0f / len);
    Vec3 ref = std::fabs(ay.y) < 0.9f ? V3(0, 1, 0) : V3(1, 0, 0);
    Vec3 ax = VNorm(VCross(ay, ref));
    Vec3 az = VCross(ay, ax);
    std::vector<Vec3> n0(seg + 1), n1(seg + 1);
    for (int i = 0; i <= seg; i++) {
      float ang = 6.2831853f * (float)i / (float)seg;
      Vec3 dir = VAdd(VScale(ax, std::cos(ang)), VScale(az, std::sin(ang)));
      n0[i] = dir;
      n1[i] = dir;
    }
    for (int i = 0; i < seg; i++) {
      Vec3 p0 = VAdd(a, VScale(n0[i], ra));
      Vec3 p1 = VAdd(a, VScale(n0[i + 1], ra));
      Vec3 p2 = VAdd(b, VScale(n1[i + 1], rb));
      Vec3 p3 = VAdd(b, VScale(n1[i], rb));
      Vec3 nn = VNorm(VAdd(n0[i], n0[i + 1]));
      Quad(p0, p1, p2, p3, nn, col, mat);
      // Caps.
      unsigned int ia = AddVertex(a, VScale(ay, -1.0f), col, mat);
      unsigned int ib = AddVertex(VAdd(a, VScale(n0[i], ra)), VScale(ay, -1.0f), col, mat);
      unsigned int ic = AddVertex(VAdd(a, VScale(n0[i + 1], ra)), VScale(ay, -1.0f), col, mat);
      d->idx.push_back(ia); d->idx.push_back(ic); d->idx.push_back(ib);
      unsigned int ja = AddVertex(b, ay, col, mat);
      unsigned int jb = AddVertex(VAdd(b, VScale(n1[i + 1], rb)), ay, col, mat);
      unsigned int jc = AddVertex(VAdd(b, VScale(n1[i], rb)), ay, col, mat);
      d->idx.push_back(ja); d->idx.push_back(jb); d->idx.push_back(jc);
    }
  }
  void Cone(const Vec3 &base, float radius, float height, int seg,
            const Vec3 &col, float mat) {
    Vec3 apex{base.x, base.y + height, base.z};
    for (int i = 0; i < seg; i++) {
      float a0 = 6.2831853f * (float)i / (float)seg;
      float a1 = 6.2831853f * (float)(i + 1) / (float)seg;
      Vec3 dir0{std::cos(a0), 0.0f, std::sin(a0)};
      Vec3 dir1{std::cos(a1), 0.0f, std::sin(a1)};
      Vec3 p0 = VAdd(base, VScale(dir0, radius));
      Vec3 p1 = VAdd(base, VScale(dir1, radius));
      Vec3 nn = VNorm(VAdd(VAdd(VScale(dir0, height), V3(0, radius * 0.35f, 0)),
                          VScale(dir1, height)));
      unsigned int ia = AddVertex(p0, nn, col, mat);
      unsigned int ib = AddVertex(p1, nn, col, mat);
      unsigned int ic = AddVertex(apex, nn, col, mat);
      d->idx.push_back(ia); d->idx.push_back(ic); d->idx.push_back(ib);
      Vec3 bn = V3(0, -1, 0);
      unsigned int ca = AddVertex(base, bn, col, mat);
      unsigned int cb = AddVertex(p0, bn, col, mat);
      unsigned int cc = AddVertex(p1, bn, col, mat);
      d->idx.push_back(ca); d->idx.push_back(cc); d->idx.push_back(cb);
    }
  }
};

// ---------------------------------------------------------------- scene data
struct Explosion { float t; Vec3 pos; float radius; float strength; };
static const Explosion kExplosions[] = {
    {11.2f, V3(48.0f, 1.0f, -8.0f), 24.0f, 1.25f},
    {15.6f, V3(-37.0f, 1.0f, -28.0f), 42.0f, 2.40f},
    {20.2f, V3(21.5f, 1.0f, -28.0f), 18.0f, 0.95f},
    {24.2f, V3(52.0f, 1.0f, 2.0f), 24.0f, 1.15f},
    {28.6f, V3(-46.0f, 1.0f, -48.0f), 18.0f, 0.92f},
    {33.2f, V3(-10.0f, 1.0f, 30.0f), 16.0f, 0.95f},
    {38.8f, V3(11.0f, 1.0f, 61.0f), 17.0f, 1.00f},
    {43.2f, V3(-6.0f, 1.0f, 87.0f), 20.0f, 1.15f},
    // One huge blast that levels the rest of Hangar B.
    {25.0f, V3(34.0f, 1.0f, -36.0f), 46.0f, 2.65f},
};
static const int kExplosionCount = (int)(sizeof(kExplosions) / sizeof(kExplosions[0]));
static const int kBigBlast = 8;

struct Grenade { float t; Vec3 pos; };
static const Grenade kGrenades[] = {
    {7.5f, V3(-10.0f, 0.4f, -18.0f)},
    {12.0f, V3(8.0f, 0.4f, -22.0f)},
    {16.5f, V3(-16.0f, 0.4f, 0.0f)},
    {20.5f, V3(14.0f, 0.4f, 8.0f)},
    {24.0f, V3(-6.0f, 0.4f, 20.0f)},
    {28.5f, V3(8.0f, 0.4f, 26.0f)},
    {32.0f, V3(-12.0f, 0.4f, 46.0f)},
    {36.0f, V3(6.0f, 0.4f, 56.0f)},
    {39.5f, V3(-5.0f, 0.4f, 72.0f)},
};
static const int kGrenadeCount = (int)(sizeof(kGrenades) / sizeof(kGrenades[0]));

struct CamKey { float t; Vec3 eye; Vec3 target; float fov; };
static const CamKey kCamKeys[] = {
    {0.0f,  V3(48.0f, 30.0f, -100.0f), V3(0.0f, 6.0f, 5.0f), 50.0f},
    {6.5f,  V3(45.0f, 15.5f, -75.0f), V3(2.0f, 5.0f, -8.0f), 55.0f},
    {11.0f, V3(18.0f, 9.0f, -22.0f),   V3(48.0f, 4.0f, -8.0f), 58.0f},
    {15.0f, V3(4.0f, 6.5f, -24.0f),    V3(-36.0f, 7.5f, -28.0f), 58.0f},
    {17.4f, V3(-5.0f, 9.0f, -31.0f),   V3(-37.0f, 8.5f, -28.0f), 60.0f},
    {20.0f, V3(-16.0f, 7.0f, -14.0f),  V3(38.0f, 5.0f, -14.0f), 54.0f},
    {24.5f, V3(-16.0f, 10.0f, -50.0f), V3(28.0f, 7.0f, -42.0f), 58.0f},
    // After the huge blast the camera stays over the base and simply turns
    // to follow each explosion down the runway. It never heads for the cliff.
    {27.6f, V3(-10.0f, 8.0f, -40.0f),  V3(20.0f, 6.0f, -34.0f), 58.0f},
    {31.2f, V3(-6.0f, 6.8f, -12.0f),   V3(-4.0f, 3.5f, 20.0f), 60.0f},
    {34.2f, V3(-6.5f, 6.0f, 12.0f),    V3(-10.0f, 3.0f, 30.0f), 62.0f},
    {38.8f, V3(-6.0f, 6.0f, 26.0f),    V3(11.0f, 3.0f, 61.0f), 64.0f},
    {44.8f, V3(-6.5f, 6.8f, 38.0f),    V3(-6.0f, 3.0f, 87.0f), 62.0f},
};
static const int kCamKeyCount = (int)(sizeof(kCamKeys) / sizeof(kCamKeys[0]));

static Vec3 HermiteV(const Vec3 &p0, const Vec3 &p1, const Vec3 &p2, const Vec3 &p3,
                     float t0, float t1, float t2, float t3, float t) {
  float dt = t2 - t1;
  float u = ClampF((t - t1) / dt, 0.0f, 1.0f);
  Vec3 d1 = (t2 - t0) > 1e-5f ? VScale(VSub(p2, p0), 1.0f / (t2 - t0))
                             : VScale(VSub(p2, p1), 1.0f / std::fmax(dt, 1e-5f));
  Vec3 d2 = (t3 - t1) > 1e-5f ? VScale(VSub(p3, p1), 1.0f / (t3 - t1))
                             : VScale(VSub(p2, p1), 1.0f / std::fmax(dt, 1e-5f));
  float u2 = u * u, u3 = u2 * u;
  float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
  float h10 = u3 - 2.0f * u2 + u;
  float h01 = -2.0f * u3 + 3.0f * u2;
  float h11 = u3 - u2;
  Vec3 r = VScale(p1, h00);
  r = VAdd(r, VScale(d1, h10 * dt));
  r = VAdd(r, VScale(p2, h01));
  r = VAdd(r, VScale(d2, h11 * dt));
  return r;
}
static void CameraAt(float t, Vec3 &eye, Vec3 &target, float &fov, Vec3 *forwardOut = nullptr) {
  if (t <= kCamKeys[0].t) {
    eye = kCamKeys[0].eye; target = kCamKeys[0].target; fov = kCamKeys[0].fov;
    if (forwardOut) *forwardOut = VNorm(VSub(target, eye));
    return;
  }
  if (t >= kCamKeys[kCamKeyCount - 1].t) {
    eye = kCamKeys[kCamKeyCount - 1].eye;
    target = kCamKeys[kCamKeyCount - 1].target;
    fov = kCamKeys[kCamKeyCount - 1].fov;
    if (forwardOut) *forwardOut = VNorm(VSub(target, eye));
    return;
  }
  int i = 0;
  while (i + 2 < kCamKeyCount && t > kCamKeys[i + 1].t) i++;
  int i0 = i > 0 ? i - 1 : 0;
  int i3 = i + 2 < kCamKeyCount ? i + 2 : kCamKeyCount - 1;
  const CamKey &a = kCamKeys[i0], &b = kCamKeys[i], &c = kCamKeys[i + 1], &d = kCamKeys[i3];
  eye = HermiteV(a.eye, b.eye, c.eye, d.eye, a.t, b.t, c.t, d.t, t);
  target = HermiteV(a.target, b.target, c.target, d.target, a.t, b.t, c.t, d.t, t);
  float u = ClampF((t - b.t) / (c.t - b.t), 0.0f, 1.0f);
  float su = u * u * (3.0f - 2.0f * u);
  fov = b.fov + (c.fov - b.fov) * su;

  // Handheld drift and blast shake.
  float shake = 0.0f;
  for (int e = 0; e < kExplosionCount; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 0.9f) continue;
    float k = 1.0f - age / 0.9f;
    shake += k * k * kExplosions[e].strength;
  }
  float sway = 0.035f;
  Vec3 right = VNorm(VCross(VSub(target, eye), V3(0, 1, 0)));
  Vec3 up = VNorm(VCross(right, VSub(target, eye)));
  float sh = 0.30f * shake;
  eye = VAdd(eye, VScale(right, std::sin(t * 37.0f) * sh + std::sin(t * 0.7f) * sway));
  eye = VAdd(eye, VScale(up, std::sin(t * 43.1f + 1.3f) * sh + std::cos(t * 0.53f) * sway));
  target = VAdd(target, VScale(right, std::sin(t * 31.7f + 0.4f) * sh * 0.6f));
  target = VAdd(target, VScale(up, std::sin(t * 39.3f + 2.1f) * sh * 0.6f));
  float floorY = TerrainHeight(eye.x, eye.z) + 2.2f;
  if (eye.y < floorY) eye.y = floorY;
  if (forwardOut) *forwardOut = VNorm(VSub(target, eye));
}

static Vec3 SnowmobilePos(float t) {
  if (t < 30.0f) return V3(0.0f, 0.35f, 20.0f);
  if (t < 43.5f) {
    float s = t - 30.0f;
    float z = 20.0f + 64.0f * (s / 13.5f);
    float x = 0.85f * std::sin(s * 0.42f) * SmoothStepF(0.0f, 3.0f, s);
    float ramp = ClampF((z - 76.0f) / 8.0f, 0.0f, 1.0f) * 3.0f;
    float bob = 0.04f * std::sin(t * 17.0f);
    return V3(x, 0.28f + ramp + bob, z);
  }
  float age = t - 43.5f;
  float x = 0.80f * std::sin(age * 1.15f + 0.2f);
  float y = 3.0f + 8.5f * age - 4.9f * age * age;
  float z = 84.8f + 7.5f * age;
  return V3(x, y, z);
}
static float SnowmobilePitch(float t) {
  if (t < 30.0f) return 0.0f;
  if (t < 43.5f) {
    float z = 20.0f + 64.0f * ((t - 30.0f) / 13.5f);
    return (z > 76.0f && z < 84.0f) ? -0.36f : 0.0f;
  }
  float age = t - 43.5f;
  float vy = 8.5f - 9.8f * age;
  return -std::atan2(vy, 7.5f) * 0.7f;
}

// ------------------------------------------------------------------ GL state
static const Vec3 kSunDir = VNorm(V3(-0.42f, 0.50f, 0.85f));
static const Vec3 kSunColor = V3(4.25f, 3.25f, 2.20f);
static const Vec3 kSkyColor = V3(0.33f, 0.43f, 0.60f);
static const Vec3 kGroundColor = V3(0.24f, 0.26f, 0.30f);
static const Vec3 kFogColor = V3(0.19f, 0.25f, 0.34f);
static const float kFogDensity = 0.0052f;
static const float kNear = 0.15f;
static const float kFar = 900.0f;

static Program gSkyProg, gSkyFillProg, gSurfaceProg, gShadowProg, gSmokeProg, gFxProg, gSnowProg, gFogProg, gHudProg;
static postproc::Pipeline gPost;
static postproc::Settings gPostSettings;
static GLuint gFontTex = 0;
static GLuint gHudVao = 0, gHudVbo = 0, gHudEbo = 0, gHudInstVbo = 0;
static size_t gHudInstCapacity = 0;
static GLuint gFullVao = 0, gFullEbo = 0;

struct SurfaceMesh {
  GLuint vao = 0, vbo = 0, ebo = 0, instVbo = 0;
  int indexCount = 0;
  size_t instCapacity = 0;
};
static SurfaceMesh gTerrainMesh, gWorldMesh, gTreeNearMesh, gTreeFarMesh, gCubeMesh;
static GLuint gTrailTex = 0;
static const int kTrailW = 256, kTrailH = 256;
static unsigned char gTrailData[kTrailW * kTrailH];
static bool gTrailDirty = true;
static Vec3 gTrailPrev{0, 0, 0};
static bool gTrailPrevValid = false;

static const int kShadowSize = 4096;
static GLuint gShadowFbo = 0, gShadowTex = 0;
static Mat4 gLightVP;
static bool gShadowReady = false;

static GLuint gSmokeVao = 0, gSmokeVbo = 0, gSmokeEbo = 0, gSmokeInstVbo = 0;
static size_t gSmokeInstCapacity = 0;
static GLuint gFxVao = 0, gFxVbo = 0, gFxEbo = 0, gFxInstVbo = 0;
static size_t gFxInstCapacity = 0;
static GLuint gSnowVao = 0, gSnowVbo = 0, gSnowEbo = 0;

static GLuint gFogFbo = 0, gFogDepth = 0;
static int gFogW = 0, gFogH = 0;

struct TreeInst {
  Vec3 pos;
  float scale;
  float yaw;
  float seed;
};
static std::vector<TreeInst> gTrees;
static std::vector<float> gTreeShadowRec;

// Baked ground contact shadows and destructible hangar panels.
struct ContactFoot {
  float x, z, hx, hz, cs, sn, radius, strength;
  bool round;
};
static std::vector<ContactFoot> gContacts;
static GLuint gContactTex = 0;
static const int kContactSize = 512;
static const float kContactMinX = -70.0f, kContactMaxX = 70.0f;
static const float kContactMinZ = -85.0f, kContactMaxZ = 95.0f;

// One sheet of hangar cladding. rot0 is its rest orientation (local x along
// the hangar axis, local y outward, local z up the arch), so the surface
// shader can lay corrugation out in metres on every sheet.
struct HangarPanel {
  Vec3 pos, half, col;
  Mat4 rot0;
  float mat, seed;
  int ev;
  int chunk = -1;        // rigid body the sheet belongs to once torn off
  Vec3 offPos;           // sheet centre in the chunk's frame
  float offRot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};   // row-major 3x3
};
static std::vector<HangarPanel> gHangarPanels;
static std::vector<std::vector<int>> gChunks;   // sheets welded into each torn-off piece

static const int kSnowInstanceCount = 56000;
static const int kMaxLights = 12;
static int gLightCount = 0;
static float gLightPos[kMaxLights * 4];
static float gLightCol[kMaxLights * 3];
static int gDrawnTreesNear = 0, gDrawnTreesFar = 0;

static SDL_Window *gWindow = nullptr;
static SDL_GLContext gContext = nullptr;
static int gWindowWidth = CLIFF_WIDTH, gWindowHeight = CLIFF_HEIGHT;
static bool gQuit = false, gWarmRender = false, gFusedDone = false, gStandaloneScene = false;
static bool gResultsShown = false;
static double gResultsShownAt = 0.0;
static double gStartTime = 0.0, gFpsTimer = 0.0, gSceneTime = 0.0;
static int gFrame = 0, gFps = 0, gFrameAccum = 0;
static double gSmoothFps = 0.0;
static double gResultsElapsed = 0.0, gResultsFps = 0.0, gResultsScore = 0.0;
static framestats::Stats gStats;
static framestats::GpuTimer gGpu;
static const double kResultsScreenSeconds = 8.0;
static const char *gScreenshotPath = nullptr;
static std::vector<float> gShotTimes;
static size_t gNextShot = 0;
static int gWindowWidthOverride = 0;
static Mat4 gProj, gView;

// ------------------------------------------------- storm sky and IBL captures
// The storm sky (sky_frag.glsl) is ray-marched once per frame into a
// display-sized texture, which every supersampled sky pixel then reads. The
// same shader is captured into two cubemaps every quarter of a second:
//   gEnvTex    sky + distant ranges + the snow field below the horizon, for
//              image-based lighting: diffuse through nine spherical-harmonic
//              coefficients (projected on the CPU from the read-back faces),
//              specular through the mip chain (roughness picks the level);
//   gSkyEnvTex clouds and sun glow only, for aerial perspective, the blizzard
//              fog and the sun's visibility (alpha = transmittance toward the
//              sun, so the texel under the disc says how much sun gets through).
static const int kEnvSize = 128;
static const int kSkyEnvSize = 32;
static const double kEnvInterval = 0.25;
static const float kSnowAlbedo = 0.90f;
static GLuint gEnvTex = 0, gSkyEnvTex = 0, gEnvFbo = 0;
static GLuint gSkyTex = 0, gSkyFbo = 0;
static int gSkyW = 0, gSkyH = 0;
static bool gSkyHalfRes = false;
static Vec3 gShIrrRgb[9];       // SH irradiance coefficients, rgb per coefficient
static float gSunVis = 1.0f, gSunVisFrom = 1.0f, gSunVisTo = 1.0f;
static double gEnvTime = -1e9, gEnvPrevTime = -1e9;
static float gEnvSceneTime = 0.0f;
static bool gEnvValid = false;
static Vec3 gSunLight = kSunColor;   // sun irradiance after the cloud deck
static float gFocusDist = 20.0f;     // lens focus distance for the frame (snowflake bokeh)
static const Vec3 kFaceDir[6] = {V3(1, 0, 0), V3(-1, 0, 0), V3(0, 1, 0),
                                 V3(0, -1, 0), V3(0, 0, 1), V3(0, 0, -1)};
static const Vec3 kFaceUp[6] = {V3(0, -1, 0), V3(0, -1, 0), V3(0, 0, 1),
                                V3(0, 0, -1), V3(0, -1, 0), V3(0, -1, 0)};
static Vec3 gFaceRight[6], gFaceUpv[6];

static bool Mat4Inverse(const Mat4 &m, Mat4 &out) {
  float a[4][8];
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) a[r][c] = m[c * 4 + r];
    for (int c = 0; c < 4; c++) a[r][4 + c] = (r == c) ? 1.0f : 0.0f;
  }
  for (int c = 0; c < 4; c++) {
    int piv = c;
    for (int r = c + 1; r < 4; r++)
      if (std::fabs(a[r][c]) > std::fabs(a[piv][c])) piv = r;
    if (std::fabs(a[piv][c]) < 1e-9f) return false;
    if (piv != c)
      for (int k = 0; k < 8; k++) std::swap(a[c][k], a[piv][k]);
    float inv = 1.0f / a[c][c];
    for (int k = 0; k < 8; k++) a[c][k] *= inv;
    for (int r = 0; r < 4; r++) {
      if (r == c) continue;
      float f = a[r][c];
      if (f == 0.0f) continue;
      for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k];
    }
  }
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < 4; c++) out[c * 4 + r] = a[r][4 + c];
  return true;
}

static void DrawSkyPass(Program &prog, const Mat4 &invVP, const Vec3 &eye, int mode,
                        const Vec3 &groundRad) {
  glUseProgram(prog.handle);
  glUniformMatrix4fv(prog.loc("uInvViewProj"), 1, GL_FALSE, invVP.data());
  glUniform3f(prog.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(prog.loc("uSunDir"), kSunDir.x, kSunDir.y, kSunDir.z);
  glUniform3f(prog.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
  glUniform1f(prog.loc("uTime"), gEnvSceneTime);
  glUniform1f(prog.loc("uHdrOut"), 1.0f);
  glUniform1i(prog.loc("uMode"), mode);
  glUniform3f(prog.loc("uGroundRad"), groundRad.x, groundRad.y, groundRad.z);
  glBindVertexArray(gFullVao);
  glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
}

static void CaptureCubemap(GLuint tex, int size, const Mat4 *faceInv, int mode,
                           const Vec3 &groundRad, std::vector<float> *readback) {
  glBindFramebuffer(GL_FRAMEBUFFER, gEnvFbo);
  glViewport(0, 0, size, size);
  for (int f = 0; f < 6; f++) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, tex, 0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glClear(GL_COLOR_BUFFER_BIT);
    DrawSkyPass(gSkyProg, faceInv[f], V3(0, 0, 0), mode, groundRad);
    // Read each face straight off the framebuffer: reading a cubemap face back
    // with GetTexImage is not reliable on every driver (llvmpipe returns nothing).
    if (readback)
      glReadPixels(0, 0, size, size, GL_RGBA, GL_FLOAT,
                   &(*readback)[(size_t)f * size * size * 4]);
  }
}

// Read the six faces back and integrate them: the nine SH irradiance
// coefficients (rgb each, band constants folded in) and the irradiance a
// horizontal surface receives from the upper hemisphere alone.
static void IntegrateCubemap(const std::vector<float> &px, int size, float shRgb[27],
                             float upIrr[3]) {
  static const float kBasis[9] = {0.282095f, 0.488603f, 0.488603f, 0.488603f,
                                  1.092548f, 1.092548f, 0.315392f, 1.092548f, 0.546274f};
  static const float kBand[9] = {3.141593f, 2.094395f, 2.094395f, 2.094395f,
                                 0.785398f, 0.785398f, 0.785398f, 0.785398f, 0.785398f};
  for (int k = 0; k < 27; k++) shRgb[k] = 0.0f;
  for (int k = 0; k < 3; k++) upIrr[k] = 0.0f;
  const float ds = 2.0f / (float)size;
  for (int f = 0; f < 6; f++) {
    const float *face = &px[(size_t)f * size * size * 4];
    for (int j = 0; j < size; j++) {
      float t = ((float)j + 0.5f) * ds - 1.0f;
      for (int i = 0; i < size; i++) {
        float s = ((float)i + 0.5f) * ds - 1.0f;
        const float *p = &face[((size_t)j * size + i) * 4];
        Vec3 d = VNorm(VAdd(kFaceDir[f], VAdd(VScale(gFaceRight[f], s), VScale(gFaceUpv[f], t))));
        float omega = ds * ds / std::pow(1.0f + s * s + t * t, 1.5f);
        float y[9];
        y[0] = 1.0f;
        y[1] = d.y; y[2] = d.z; y[3] = d.x;
        y[4] = d.x * d.y; y[5] = d.y * d.z; y[6] = 3.0f * d.z * d.z - 1.0f;
        y[7] = d.x * d.z; y[8] = d.x * d.x - d.y * d.y;
        for (int k = 0; k < 9; k++) {
          float w = kBasis[k] * kBand[k] * y[k] * omega;
          shRgb[k * 3 + 0] += p[0] * w;
          shRgb[k * 3 + 1] += p[1] * w;
          shRgb[k * 3 + 2] += p[2] * w;
        }
        if (d.y > 0.0f)
          for (int c = 0; c < 3; c++) upIrr[c] += p[c] * d.y * omega;
      }
    }
  }
}

static void UpdateEnvironment(float t) {
  if (!gEnvTex) return;
  const bool debug = std::getenv("ELECTROBENCH_DEBUG_ENV") != nullptr;
  GLint prevFbo = 0, prevVp[4];
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
  glGetIntegerv(GL_VIEWPORT, prevVp);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  gEnvSceneTime = t;

  Mat4 faceInv[6];
  for (int f = 0; f < 6; f++) {
    Mat4 view, proj, vp;
    Mat4LookAt(view, V3(0, 0, 0), kFaceDir[f], kFaceUp[f]);
    Mat4Perspective(proj, 90.0f, 1.0f, 0.1f, 10.0f);
    Mat4Multiply(vp, proj, view);
    Mat4Inverse(vp, faceInv[f]);
    // The axes Mat4LookAt builds, so a read-back texel maps back to a direction.
    Vec3 fw = VNorm(kFaceDir[f]);
    Vec3 rt = VNorm(VCross(fw, kFaceUp[f]));
    gFaceRight[f] = rt;
    gFaceUpv[f] = VCross(rt, fw);
  }

  std::vector<float> px((size_t)6 * kEnvSize * kEnvSize * 4);
  float shRgb[27], upIrr[3];
  // Pass 1: upper hemisphere only, to get the sky irradiance on flat ground.
  CaptureCubemap(gEnvTex, kEnvSize, faceInv, 1, V3(0, 0, 0), &px);
  IntegrateCubemap(px, kEnvSize, shRgb, upIrr);
  // Snow field radiance: sun (when the clouds allow it, on the lit share of
  // the ground) plus sky, reflected by the snow albedo.
  Vec3 groundRad = VScale(VAdd(VScale(gSunLight, kSunDir.y * 0.70f), V3(upIrr[0], upIrr[1], upIrr[2])),
                          kSnowAlbedo / 3.14159265f);
  // Pass 2: with the ground in place, for the lighting coefficients.
  CaptureCubemap(gEnvTex, kEnvSize, faceInv, 1, groundRad, &px);
  glGenerateMipmap(gEnvTex);
  IntegrateCubemap(px, kEnvSize, shRgb, upIrr);
  // One vec3 per coefficient is what the shader takes.
  for (int k = 0; k < 9; k++)
    gShIrrRgb[k] = V3(shRgb[k * 3 + 0], shRgb[k * 3 + 1], shRgb[k * 3 + 2]);
  // Pass 3: sky only, for fog and the sun's visibility through the deck.
  std::vector<float> spx((size_t)6 * kSkyEnvSize * kSkyEnvSize * 4);
  CaptureCubemap(gSkyEnvTex, kSkyEnvSize, faceInv, 2, V3(0, 0, 0), &spx);
  glGenerateMipmap(gSkyEnvTex);
  {
    // Texel under the sun: the face with the largest component, then its centre.
    int best = 0;
    float bestDot = -2.0f;
    for (int f = 0; f < 6; f++) {
      float d = VDot(kSunDir, kFaceDir[f]);
      if (d > bestDot) { bestDot = d; best = f; }
    }
    float s = VDot(kSunDir, gFaceRight[best]) / bestDot;
    float tt = VDot(kSunDir, gFaceUpv[best]) / bestDot;
    int i = (int)ClampF((s + 1.0f) * 0.5f * (float)kSkyEnvSize, 0.0f, (float)(kSkyEnvSize - 1));
    int j = (int)ClampF((tt + 1.0f) * 0.5f * (float)kSkyEnvSize, 0.0f, (float)(kSkyEnvSize - 1));
    float tr = spx[((size_t)best * kSkyEnvSize * kSkyEnvSize + (size_t)j * kSkyEnvSize + (size_t)i) * 4 + 3];
    if (debug) {
      float maxA = 0.0f;
      for (size_t q = 3; q < spx.size(); q += 4) maxA = std::fmax(maxA, spx[q]);
      // Direction the chosen texel actually looks at.
      float ss = ((float)i + 0.5f) / (float)kSkyEnvSize * 2.0f - 1.0f;
      float st = ((float)j + 0.5f) / (float)kSkyEnvSize * 2.0f - 1.0f;
      Vec3 td = VNorm(VAdd(kFaceDir[best], VAdd(VScale(gFaceRight[best], ss), VScale(gFaceUpv[best], st))));
      std::printf("[env] sun texel face %d (%d %d) tr %.3f maxA %.3f | sun (%.3f %.3f %.3f) texel dir (%.3f %.3f %.3f) dot %.3f\n",
                  best, i, j, tr, maxA, kSunDir.x, kSunDir.y, kSunDir.z, td.x, td.y, td.z, VDot(td, kSunDir));
    }
    gSunVisFrom = gSunVis;
    // Partial disc: the transmittance along the sun ray, with a floor so the
    // sun never vanishes completely behind the deck.
    gSunVisTo = ClampF(std::pow(tr, 1.4f), 0.18f, 1.0f);
    gEnvPrevTime = gEnvTime;
    gEnvTime = t;
  }
  gEnvValid = true;
  if (debug) {
    auto Mean = [&](const std::vector<float> &v) {
      Vec3 m{0, 0, 0};
      for (size_t i = 0; i < v.size(); i += 4) { m.x += v[i]; m.y += v[i + 1]; m.z += v[i + 2]; }
      return VScale(m, 1.0f / (float)(v.size() / 4));
    };
    Vec3 me = Mean(px), ms = Mean(spx);
    auto DumpFaces = [&](const std::vector<float> &v, int size, const char *name, int chan) {
      for (int f = 0; f < 6; f++) {
        char path[128];
        std::snprintf(path, sizeof(path), "/tmp/%s_face_%d.ppm", name, f);
        FILE *g = std::fopen(path, "wb");
        if (!g) continue;
        std::fprintf(g, "P6\n%d %d\n255\n", size, size);
        std::vector<unsigned char> rgb((size_t)size * size * 3, 0);
        for (int j = 0; j < size; j++) for (int i = 0; i < size; i++) {
          const float *q = &v[((size_t)f * size * size + (size_t)j * size + i) * 4];
          float x = chan < 0 ? (q[0] + q[1] + q[2]) / 3.0f : q[chan];
          float y = (x * 0.92f * (2.51f * x * 0.92f + 0.03f)) / (x * 0.92f * (2.43f * x * 0.92f + 0.59f) + 0.14f);
          y = std::pow(std::clamp(y, 0.0f, 1.0f), 1.0f / 2.2f);
          rgb[((size_t)j * size + i) * 3] = rgb[((size_t)j * size + i) * 3 + 1] = rgb[((size_t)j * size + i) * 3 + 2] = (unsigned char)(y * 255.0f + 0.5f);
        }
        std::fwrite(rgb.data(), 1, rgb.size(), g);
        std::fclose(g);
      }
    };
    DumpFaces(px, kEnvSize, "env", -1);
    DumpFaces(spx, kSkyEnvSize, "skyenv", 3);
    std::printf("[env] t=%.2f sunVis %.3f upIrr (%.3f %.3f %.3f) ground (%.3f %.3f %.3f) "
                "envMean (%.3f %.3f %.3f) skyMean (%.3f %.3f %.3f)\n",
                (double)t, gSunVisTo, upIrr[0], upIrr[1], upIrr[2], groundRad.x, groundRad.y, groundRad.z,
                me.x, me.y, me.z, ms.x, ms.y, ms.z);
    std::fflush(stdout);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
  glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
  glDepthMask(GL_TRUE);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
}

double gFusedCliffScore = 0.0f;
double gFusedCliffFps = 0.0f;

// ----------------------------------------------------------- mesh construction
static void AddContact(float x, float z, float hx, float hz, float yaw, float strength,
                       float radius, bool round = false) {
  ContactFoot f;
  f.x = x; f.z = z; f.hx = hx; f.hz = hz;
  f.cs = std::cos(yaw); f.sn = std::sin(yaw);
  f.radius = radius; f.strength = strength; f.round = round;
  gContacts.push_back(f);
}

// --------------------------------------------------------- arched hangars
// Two arched steel hangars (the Cliffhanger airbase's): a low vertical wall
// to the spring line, then a segmental arch clad in corrugated sheets laid
// round the curve, the Nissen-hut way, so the ribs follow the arch. Every
// sheet is one destructible panel with its own rest orientation, tint and
// small imperfections; the steel frame underneath is static and stays
// standing once the cladding has been blown off.

struct HangarArch {
  float cx, cz, a, b, spring, hz;   // centre, half span, rise, wall height, half length
};

// Point, outward normal and arc tangent on the arch at angle th (0 = crown).
static void ArchFrame(const HangarArch &h, float th, Vec3 &p, Vec3 &n, Vec3 &t) {
  float sx = std::sin(th), cx = std::cos(th);
  p = V3(h.cx + h.a * sx, h.spring + h.b * cx, h.cz);
  Vec3 nn{h.b * sx, h.a * cx, 0.0f};
  Vec3 tt{h.a * cx, -h.b * sx, 0.0f};
  n = VNorm(nn);
  t = VNorm(tt);
}

// Rotation whose local x is the hangar axis (-world z), local y the sheet's
// outward normal and local z its up-the-arch direction.
static Mat4 SheetRotation(const Vec3 &n, const Vec3 &t) {
  Vec3 ex{0.0f, 0.0f, -1.0f};
  Vec3 ey = n;
  Vec3 ez = t;
  // ex x ey must equal ez for a right-handed frame; flip the axis if not.
  if (VDot(VCross(ex, ey), ez) < 0.0f) { ex = VScale(ex, -1.0f); ez = VCross(ex, ey); ez = VNorm(ez); }
  Mat4 m;
  Mat4Identity(m);
  m[0] = ex.x; m[1] = ex.y; m[2] = ex.z;
  m[4] = ey.x; m[5] = ey.y; m[6] = ey.z;
  m[8] = ez.x; m[9] = ez.y; m[10] = ez.z;
  return m;
}

static Mat4 RotationFromEuler(float yaw, float pitch, float roll) {
  return MakeModel(V3(0, 0, 0), yaw, pitch, roll, V3(1, 1, 1));
}

static void AddFrameBox(MeshBuilder &mb, const Vec3 &c, const Vec3 &ex, const Vec3 &ey,
                        const Vec3 &ez, float hx, float hy, float hz, const Vec3 &col, float mat) {
  // Six quads of an oriented box from its own axes.
  Vec3 X = VScale(ex, hx), Y = VScale(ey, hy), Z = VScale(ez, hz);
  auto P = [&](float sx, float sy, float sz) {
    return VAdd(c, VAdd(VScale(X, sx), VAdd(VScale(Y, sy), VScale(Z, sz))));
  };
  mb.Quad(P(1, -1, -1), P(1, 1, -1), P(1, 1, 1), P(1, -1, 1), ex, col, mat);
  mb.Quad(P(-1, -1, 1), P(-1, 1, 1), P(-1, 1, -1), P(-1, -1, -1), VScale(ex, -1), col, mat);
  mb.Quad(P(-1, 1, -1), P(-1, 1, 1), P(1, 1, 1), P(1, 1, -1), ey, col, mat);
  mb.Quad(P(-1, -1, 1), P(-1, -1, -1), P(1, -1, -1), P(1, -1, 1), VScale(ey, -1), col, mat);
  mb.Quad(P(-1, -1, 1), P(1, -1, 1), P(1, 1, 1), P(-1, 1, 1), ez, col, mat);
  mb.Quad(P(1, -1, -1), P(-1, -1, -1), P(-1, 1, -1), P(1, 1, -1), VScale(ez, -1), col, mat);
}

// Steel members that become wreckage when a hangar is levelled: registered
// here and turned into rigid bodies by BuildBodies(), so the arch ribs and
// purlins of the doomed hangar are standing steel until the blast and flying
// beams afterwards.
struct BeamSpec { Vec3 pos, ex, ey, ez, half; };
static std::vector<BeamSpec> gBeamSpecs;

// Steel frame of one hangar: arched ribs, purlins, wall columns and a curb.
// dynamicUpper: the ribs and purlins go to the rigid-body set instead of the
// static mesh (they stand in place until a blast breaks them loose).
static void AddHangarFrame(MeshBuilder &mb, const HangarArch &h, const Vec3 &steel,
                           const Vec3 &concrete, bool dynamicUpper = false) {
  const int kRibs = 7;
  const int kSeg = 18;
  const float ribIn = 0.22f;   // how far the rib sits inside the cladding
  for (int r = 0; r < kRibs; r++) {
    float z = h.cz - h.hz + (float)r * (2.0f * h.hz / (float)(kRibs - 1));
    for (int s = 0; s < kSeg; s++) {
      float th0 = -1.5707963f + 3.1415926f * (float)s / (float)kSeg;
      float th1 = -1.5707963f + 3.1415926f * (float)(s + 1) / (float)kSeg;
      Vec3 p0, n0, t0, p1, n1, t1;
      ArchFrame(h, th0, p0, n0, t0);
      ArchFrame(h, th1, p1, n1, t1);
      Vec3 mid = VScale(VAdd(p0, p1), 0.5f);
      Vec3 n = VNorm(VAdd(n0, n1));
      mid = VAdd(mid, VScale(n, -ribIn));
      mid.z = z;
      float len = 0.5f * VLen(VSub(p1, p0)) + 0.02f;
      Vec3 t = VNorm(VSub(p1, p0));
      if (dynamicUpper) gBeamSpecs.push_back({mid, V3(0, 0, -1), n, t, V3(0.09f, 0.14f, len)});
      else AddFrameBox(mb, mid, V3(0, 0, 1), n, t, 0.09f, 0.14f, len, steel, 2.0f);
    }
    // Wall columns under the rib's feet.
    for (int side = -1; side <= 1; side += 2) {
      Vec3 c{h.cx + (float)side * (h.a - ribIn), h.spring * 0.5f, z};
      AddFrameBox(mb, c, V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, 1), 0.10f, h.spring * 0.5f, 0.12f, steel, 2.0f);
    }
  }
  // Purlins along the length at seven stations round the arch.
  for (int k = 0; k < 7; k++) {
    float th = -1.5707963f + 3.1415926f * ((float)k + 0.5f) / 7.0f;
    Vec3 p, n, t;
    ArchFrame(h, th, p, n, t);
    Vec3 c = VAdd(p, VScale(n, -0.10f));
    c.z = h.cz;
    if (dynamicUpper) {
      // Purlins break into four lengths.
      for (int q = 0; q < 4; q++) {
        Vec3 cq = c;
        cq.z = h.cz - h.hz + ((float)q + 0.5f) * (h.hz * 0.5f);
        gBeamSpecs.push_back({cq, V3(0, 0, -1), n, t, V3(h.hz * 0.25f, 0.05f, 0.06f)});
      }
    } else {
      AddFrameBox(mb, c, V3(0, 0, 1), n, t, h.hz, 0.05f, 0.06f, steel, 2.0f);
    }
  }
  // Concrete curb round the foot and a door frame on the +z end.
  mb.Box(V3(h.cx, 0.12f, h.cz), V3(h.a + 0.35f, 0.12f, h.hz + 0.35f), concrete, 3.0f);
  const float doorHalf = h.a * 0.62f, doorH = h.spring + h.b * 0.42f;
  Vec3 zF{h.cz + h.hz + 0.12f};
  mb.Box(V3(h.cx - doorHalf - 0.15f, doorH * 0.5f, zF.x), V3(0.15f, doorH * 0.5f, 0.14f), steel, 2.0f);
  mb.Box(V3(h.cx + doorHalf + 0.15f, doorH * 0.5f, zF.x), V3(0.15f, doorH * 0.5f, 0.14f), steel, 2.0f);
  mb.Box(V3(h.cx, doorH + 0.15f, zF.x), V3(doorHalf + 0.3f, 0.15f, 0.14f), steel, 2.0f);
  // Two sliding door leaves pushed apart, hanging on the outside of the end wall.
  for (int side = -1; side <= 1; side += 2) {
    Vec3 c{h.cx + (float)side * (doorHalf + 1.6f), doorH * 0.5f - 0.1f, h.cz + h.hz + 0.30f};
    mb.Box(c, V3(1.7f, doorH * 0.5f - 0.1f, 0.07f), V3(0.16f, 0.19f, 0.19f), 2.0f);
    for (int b = 0; b < 4; b++)
      mb.Box(VAdd(c, V3(0, -doorH * 0.5f + 0.6f + (float)b * (doorH * 0.5f - 0.5f), 0.09f)),
             V3(1.7f, 0.05f, 0.03f), steel, 2.0f);
  }
}

// Utility pole line along both sides of the runway.
static const float kPoleX = 16.5f, kPoleZ0 = -62.0f, kPoleSpacing = 20.0f;
static const int kPoleCount = 8;
static const Vec3 kPoleWood{0.250f, 0.190f, 0.132f};
static const Vec3 kPorcelain{0.62f, 0.62f, 0.58f};
static const Vec3 kWireCol{0.030f, 0.030f, 0.030f};
static float PoleHeight(int i, int side) { return 9.0f + 0.5f * Hash01(i * 2 + (side > 0 ? 1 : 0), 7, 917); }

static void AddWorldProps(MeshData &d) {
  MeshBuilder mb;
  mb.d = &d;
  const Vec3 asphalt{0.052f, 0.058f, 0.068f};
  const Vec3 lineCol{0.58f, 0.53f, 0.40f};
  const Vec3 concrete{0.18f, 0.19f, 0.20f};
  const Vec3 darkMetal{0.055f, 0.060f, 0.068f};
  const Vec3 tankCol{0.64f, 0.67f, 0.70f};
  const Vec3 redCol{0.48f, 0.055f, 0.040f};
  const Vec3 crateCol{0.24f, 0.20f, 0.13f};

  // Ploughed runway and taxi aprons.
  mb.Box(V3(0.0f, 0.05f, -3.0f), V3(7.2f, 0.07f, 79.0f), asphalt, 3.0f);
  mb.Box(V3(42.0f, 0.035f, -8.0f), V3(23.0f, 0.045f, 30.0f), concrete, 3.0f);
  mb.Box(V3(-38.0f, 0.035f, -28.0f), V3(21.0f, 0.045f, 25.0f), concrete, 3.0f);
  mb.Box(V3(28.0f, 0.03f, -38.0f), V3(13.0f, 0.04f, 16.0f), concrete, 3.0f);
  // Centre dashes and edge stripes.
  for (float z = -74.0f; z <= 68.0f; z += 11.0f)
    mb.Box(V3(0.0f, 0.125f, z), V3(0.13f, 0.015f, 2.8f), lineCol, 3.0f);
  mb.Box(V3(-6.45f, 0.125f, -3.0f), V3(0.10f, 0.015f, 72.0f), lineCol, 3.0f);
  mb.Box(V3(6.45f, 0.125f, -3.0f), V3(0.10f, 0.015f, 72.0f), lineCol, 3.0f);

  // Hangar A (left) and Hangar B (right-back): the steel frames are static
  // geometry; the cladding is built from destructible sheets in
  // BuildHangarPanels(), so an explosion can tear it off and leave the frame.
  {
    HangarArch A{-38.0f, -30.0f, 11.0f, 7.0f, 4.0f, 17.0f};
    HangarArch B{34.0f, -38.0f, 10.0f, 6.4f, 3.8f, 14.0f};
    const Vec3 steel{0.075f, 0.080f, 0.086f};
    AddHangarFrame(mb, A, steel, concrete);
    AddHangarFrame(mb, B, steel, concrete, true);
    // Dark interior floor so the open door reads as depth, not a hole.
    mb.Box(V3(A.cx, 0.075f, A.cz), V3(A.a - 0.3f, 0.02f, A.hz - 0.2f), V3(0.045f, 0.047f, 0.050f), 13.0f);
    mb.Box(V3(B.cx, 0.075f, B.cz), V3(B.a - 0.3f, 0.02f, B.hz - 0.2f), V3(0.045f, 0.047f, 0.050f), 13.0f);
  }

  // Control tower.
  mb.Box(V3(26.0f, 7.0f, -57.0f), V3(3.0f, 7.0f, 3.0f), concrete, 3.0f);
  mb.Box(V3(26.0f, 15.6f, -57.0f), V3(4.4f, 2.3f, 4.4f), V3(0.50f, 0.53f, 0.56f), 1.0f);  // light grey cab
  mb.Box(V3(26.0f, 15.7f, -52.55f), V3(4.0f, 1.55f, 0.07f), V3(0.05f, 0.07f, 0.09f), 4.0f);
  mb.Box(V3(21.55f, 15.7f, -57.0f), V3(0.07f, 1.55f, 4.0f), V3(0.05f, 0.07f, 0.09f), 4.0f);
  mb.Box(V3(30.45f, 15.7f, -57.0f), V3(0.07f, 1.55f, 4.0f), V3(0.05f, 0.07f, 0.09f), 4.0f);
  mb.Box(V3(26.0f, 15.7f, -61.45f), V3(4.0f, 1.55f, 0.07f), V3(0.05f, 0.07f, 0.09f), 4.0f);
  // Balcony deck and rail around the cab.
  mb.Box(V3(26.0f, 13.25f, -57.0f), V3(4.8f, 0.16f, 4.8f), concrete, 3.0f);
  for (int sx = -1; sx <= 1; sx += 2)
    for (int sz = -1; sz <= 1; sz += 2)
      mb.Cylinder(V3(26.0f + sx * 4.55f, 13.4f, -57.0f + sz * 4.55f),
                  V3(26.0f + sx * 4.55f, 14.35f, -57.0f + sz * 4.55f), 0.055f, 0.055f, 6, darkMetal, 2.0f);
  mb.Box(V3(26.0f, 14.35f, -52.45f), V3(4.6f, 0.055f, 0.055f), darkMetal, 2.0f);
  mb.Box(V3(26.0f, 14.35f, -61.55f), V3(4.6f, 0.055f, 0.055f), darkMetal, 2.0f);
  mb.Box(V3(21.45f, 14.35f, -57.0f), V3(0.055f, 0.055f, 4.6f), darkMetal, 2.0f);
  mb.Box(V3(30.55f, 14.35f, -57.0f), V3(0.055f, 0.055f, 4.6f), darkMetal, 2.0f);
  mb.Box(V3(26.0f, 18.1f, -57.0f), V3(5.0f, 0.32f, 5.0f), darkMetal, 2.0f);
  mb.Cylinder(V3(26.0f, 18.3f, -57.0f), V3(26.0f, 27.0f, -57.0f), 0.11f, 0.07f, 8, darkMetal, 2.0f);
  mb.Box(V3(26.0f, 27.2f, -57.0f), V3(0.18f, 0.18f, 0.18f), V3(1.0f, 0.2f, 0.1f), 15.0f);

  // Radar station.
  mb.Box(V3(-52.0f, 1.6f, -55.0f), V3(5.0f, 1.6f, 5.0f), concrete, 3.0f);
  mb.Cylinder(V3(-52.0f, 3.2f, -55.0f), V3(-52.0f, 7.6f, -55.0f), 1.25f, 0.95f, 12, darkMetal, 2.0f);
  mb.Cylinder(V3(-52.0f, 8.2f, -55.0f), V3(-49.2f, 10.6f, -53.2f), 4.3f, 4.0f, 20, tankCol, 12.0f);
  for (int sx = -1; sx <= 1; sx += 2)
    for (int sz = -1; sz <= 1; sz += 2)
      mb.Cylinder(V3(-52.0f + sx * 4.3f, 3.2f, -55.0f + sz * 4.3f),
                  V3(-52.0f + sx * 0.55f, 6.6f, -55.0f + sz * 0.55f), 0.11f, 0.08f, 6, darkMetal, 2.0f);
  mb.Box(V3(-45.9f, 1.1f, -50.6f), V3(0.75f, 1.1f, 0.5f), V3(0.20f, 0.23f, 0.22f), 1.0f);

  // Fuel depot: three detailed storage tanks with domed roofs, stiffening
  // ribs, trim rings, ladders, vents, pipework and a bund wall.
  const Vec3 tankPos[3] = {V3(48.0f, 0.0f, -8.0f), V3(55.0f, 0.0f, -2.0f), V3(50.0f, 0.0f, 5.0f)};
  const int kTankSeg = 48;
  auto AddFuelTank = [&](const Vec3 &b, float seed) {
    // Shell in three slightly tapered courses with a dark skirt and curb ring.
    mb.Cylinder(b, VAdd(b, V3(0, 0.50f, 0)), 3.30f, 3.27f, kTankSeg, tankCol, 12.0f);
    mb.Cylinder(VAdd(b, V3(0, 0.50f, 0)), VAdd(b, V3(0, 3.60f, 0)), 3.27f, 3.25f, kTankSeg, tankCol, 12.0f);
    mb.Cylinder(VAdd(b, V3(0, 3.60f, 0)), VAdd(b, V3(0, 6.82f, 0)), 3.25f, 3.22f, kTankSeg, tankCol, 12.0f);
    mb.Cylinder(b, VAdd(b, V3(0, 0.32f, 0)), 3.37f, 3.37f, kTankSeg, darkMetal, 2.0f);
    mb.Cylinder(VAdd(b, V3(0, 6.82f, 0)), VAdd(b, V3(0, 7.06f, 0)), 3.31f, 3.31f, kTankSeg, darkMetal, 2.0f);
    // Shallow domed roof: snow settles on the shallow dome.
    mb.Cylinder(VAdd(b, V3(0, 7.06f, 0)), VAdd(b, V3(0, 7.34f, 0)), 3.27f, 2.70f, kTankSeg, tankCol, 12.0f);
    mb.Cylinder(VAdd(b, V3(0, 7.34f, 0)), VAdd(b, V3(0, 7.50f, 0)), 2.70f, 1.70f, kTankSeg, tankCol, 12.0f);
    mb.Cylinder(VAdd(b, V3(0, 7.50f, 0)), VAdd(b, V3(0, 7.58f, 0)), 1.70f, 0.55f, 24, tankCol, 12.0f);
    // Hard-edged red hazard band with dark steel trim strips.
    mb.Cylinder(VAdd(b, V3(0, 2.90f, 0)), VAdd(b, V3(0, 2.99f, 0)), 3.31f, 3.31f, kTankSeg, darkMetal, 2.0f);
    mb.Cylinder(VAdd(b, V3(0, 2.99f, 0)), VAdd(b, V3(0, 3.73f, 0)), 3.325f, 3.325f, kTankSeg, redCol, 8.0f);
    mb.Cylinder(VAdd(b, V3(0, 3.73f, 0)), VAdd(b, V3(0, 3.82f, 0)), 3.31f, 3.31f, kTankSeg, darkMetal, 2.0f);
    // Vertical stiffening ribs around the shell.
    for (int r = 0; r < 12; r++) {
      float ang = seed + 6.2831853f * (float)r / 12.0f;
      float ca = std::cos(ang), sa = std::sin(ang);
      Vec3 rc = VAdd(b, V3(ca * 3.27f, 3.86f, sa * 3.27f));
      mb.Box(rc, V3(0.055f, 2.96f, 0.075f), tankCol, 12.0f, std::atan2(ca, sa));
    }
    // Roof vents, manway hatch and center breather stack.
    mb.Cylinder(VAdd(b, V3(1.25f, 7.42f, 0.70f)), VAdd(b, V3(1.25f, 7.95f, 0.70f)), 0.26f, 0.22f, 12, tankCol, 12.0f);
    mb.Cylinder(VAdd(b, V3(1.25f, 7.95f, 0.70f)), VAdd(b, V3(1.25f, 8.08f, 0.70f)), 0.40f, 0.32f, 12, darkMetal, 2.0f);
    mb.Cylinder(VAdd(b, V3(-1.15f, 7.36f, -0.85f)), VAdd(b, V3(-1.15f, 7.64f, -0.85f)), 0.50f, 0.50f, 16, tankCol, 12.0f);
    mb.Cylinder(VAdd(b, V3(-1.15f, 7.64f, -0.85f)), VAdd(b, V3(-1.15f, 7.78f, -0.85f)), 0.58f, 0.50f, 16, darkMetal, 2.0f);
    mb.Cylinder(VAdd(b, V3(0, 7.56f, 0)), VAdd(b, V3(0, 9.00f, 0)), 0.18f, 0.13f, 12, darkMetal, 2.0f);
    mb.Cylinder(VAdd(b, V3(0, 9.00f, 0)), VAdd(b, V3(0, 9.24f, 0)), 0.30f, 0.12f, 12, darkMetal, 2.0f);
    // Roof-edge handrail on short posts.
    const int kPosts = 16;
    for (int k = 0; k < kPosts; k++) {
      float a0 = 6.2831853f * (float)k / (float)kPosts;
      float a1 = 6.2831853f * (float)(k + 1) / (float)kPosts;
      Vec3 p0 = VAdd(b, V3(std::cos(a0) * 3.02f, 7.10f, std::sin(a0) * 3.02f));
      Vec3 p1 = VAdd(b, V3(std::cos(a1) * 3.02f, 7.10f, std::sin(a1) * 3.02f));
      mb.Cylinder(p0, VAdd(p0, V3(0, 0.62f, 0)), 0.032f, 0.032f, 6, darkMetal, 2.0f);
      mb.Cylinder(VAdd(p0, V3(0, 0.62f, 0)), VAdd(p1, V3(0, 0.62f, 0)), 0.032f, 0.032f, 6, darkMetal, 2.0f);
      mb.Cylinder(VAdd(p0, V3(0, 0.34f, 0)), VAdd(p1, V3(0, 0.34f, 0)), 0.026f, 0.026f, 6, darkMetal, 2.0f);
    }
    // Access ladder facing the airfield, with rails, rungs and a downpipe.
    Vec3 ld = VNorm(V3(-0.16f, 0.0f, -1.0f));
    Vec3 tan{-ld.z, 0.0f, ld.x};
    float lyaw = std::atan2(tan.x, tan.z);
    for (int side = -1; side <= 1; side += 2) {
      Vec3 rp = VAdd(b, VAdd(VScale(ld, 3.42f), VScale(tan, side * 0.32f)));
      mb.Cylinder(VAdd(rp, V3(0, 0.22f, 0)), VAdd(rp, V3(0, 7.36f, 0)), 0.045f, 0.045f, 8, darkMetal, 2.0f);
    }
    for (int r = 0; r < 19; r++) {
      float y = 0.45f + (float)r * 0.37f;
      Vec3 rp = VAdd(b, VAdd(VScale(ld, 3.40f), V3(0, y, 0)));
      mb.Box(rp, V3(0.032f, 0.032f, 0.32f), darkMetal, 2.0f, lyaw);
    }
    Vec3 pp = VAdd(b, VAdd(VScale(ld, 3.44f), VScale(tan, 0.78f)));
    mb.Cylinder(VAdd(pp, V3(0, 0.15f, 0)), VAdd(pp, V3(0, 6.55f, 0)), 0.10f, 0.10f, 10, darkMetal, 2.0f);
    mb.Cylinder(VAdd(pp, V3(0, 6.55f, 0)), VAdd(pp, VAdd(VScale(ld, -0.42f), V3(0, 6.55f, 0))), 0.10f, 0.10f, 10, darkMetal, 2.0f);
    // Flange collars where the pipe elbows meet.
    mb.Cylinder(VAdd(pp, V3(0, 1.20f, 0)), VAdd(pp, V3(0, 1.38f, 0)), 0.17f, 0.17f, 10, tankCol, 12.0f);
    mb.Cylinder(VAdd(pp, V3(0, 5.20f, 0)), VAdd(pp, V3(0, 5.38f, 0)), 0.17f, 0.17f, 10, tankCol, 12.0f);
    AddContact(b.x, b.z, 3.5f, 3.5f, 0.0f, 0.80f, 4.3f, true);
  };
  for (int i = 0; i < 3; i++) AddFuelTank(tankPos[i], (float)i * 0.35f);
  // Interconnecting pipe manifold with flanges and a valve body.
  auto AddPipe = [&](const Vec3 &a, const Vec3 &b) {
    mb.Cylinder(a, b, 0.18f, 0.18f, 14, darkMetal, 2.0f);
    Vec3 dir = VNorm(VSub(b, a));
    Vec3 mid = VMix(a, b, 0.5f);
    mb.Cylinder(VAdd(mid, VScale(dir, -0.28f)), VAdd(mid, VScale(dir, 0.28f)), 0.34f, 0.34f, 14, tankCol, 12.0f);
    mb.Cylinder(VAdd(mid, VScale(dir, -0.20f)), VAdd(mid, VScale(dir, -0.06f)), 0.42f, 0.42f, 14, tankCol, 12.0f);
    mb.Cylinder(VAdd(mid, VScale(dir, 0.06f)), VAdd(mid, VScale(dir, 0.20f)), 0.42f, 0.42f, 14, tankCol, 12.0f);
    mb.Box(VAdd(mid, V3(0, 0.48f, 0)), V3(0.34f, 0.26f, 0.34f), darkMetal, 2.0f, 0.4f);
    mb.Cylinder(VAdd(mid, V3(0, 0.70f, 0)), VAdd(mid, V3(0, 0.86f, 0)), 0.28f, 0.28f, 12, redCol, 8.0f);
  };
  AddPipe(V3(48.0f, 5.2f, -8.0f), V3(55.0f, 5.2f, -2.0f));
  AddPipe(V3(55.0f, 5.2f, -2.0f), V3(50.0f, 5.2f, 5.0f));
  mb.Box(V3(42.0f, 0.6f, -19.0f), V3(11.0f, 0.6f, 0.35f), concrete, 3.0f);
  mb.Box(V3(42.0f, 0.6f, 11.0f), V3(11.0f, 0.6f, 0.35f), concrete, 3.0f);
  mb.Box(V3(31.0f, 0.6f, -4.0f), V3(0.35f, 0.6f, 15.0f), concrete, 3.0f);
  mb.Box(V3(53.0f, 0.6f, -4.0f), V3(0.35f, 0.6f, 15.0f), concrete, 3.0f);

  // Snowmobile launch ramp at the cliff edge.
  mb.Box(V3(0.0f, 1.48f, 80.0f), V3(3.8f, 0.13f, 4.32f), V3(0.16f, 0.17f, 0.18f), 1.0f, 0.0f, -0.358f, 0.0f);
  mb.Box(V3(-3.3f, 1.1f, 79.8f), V3(0.22f, 1.0f, 3.8f), darkMetal, 2.0f);
  mb.Box(V3(3.3f, 1.1f, 79.8f), V3(0.22f, 1.0f, 3.8f), darkMetal, 2.0f);

  // Trucks.
  auto AddTruck = [&](const Vec3 &pos, float yaw) {
    Vec3 cf{std::sin(yaw), 0.0f, std::cos(yaw)};
    AddContact(pos.x + cf.x * 1.2f, pos.z + cf.z * 1.2f, 1.5f, 3.2f, yaw, 0.50f, 1.1f);
    mb.Box(VAdd(pos, V3(0.0f, 1.25f, 0.5f)), V3(1.15f, 1.05f, 2.3f), V3(0.16f, 0.19f, 0.17f), 1.0f, yaw);
    mb.Box(VAdd(pos, V3(0.0f, 1.05f, 3.0f)), V3(1.05f, 0.85f, 0.85f), V3(0.15f, 0.18f, 0.16f), 1.0f, yaw);
    Vec3 fwd{std::sin(yaw), 0.0f, std::cos(yaw)};
    Vec3 side{std::cos(yaw), 0.0f, -std::sin(yaw)};
    for (int s = -1; s <= 1; s += 2)
      for (int w = 0; w < 2; w++) {
        Vec3 wp = VAdd(pos, VAdd(VScale(side, s * 1.12f), VScale(fwd, w ? 2.4f : -0.7f)));
        wp.y = 0.45f;
        mb.Cylinder(VAdd(wp, VScale(side, -0.17f)), VAdd(wp, VScale(side, 0.17f)), 0.45f, 0.45f, 10,
                    V3(0.025f, 0.025f, 0.03f), 9.0f);
      }
  };
  AddTruck(V3(19.0f, 0.0f, 10.0f), 0.25f);
  AddTruck(V3(-15.0f, 0.0f, 17.0f), -0.12f);
  AddTruck(V3(12.0f, 0.0f, -19.0f), 1.35f);
  AddTruck(V3(34.0f, 0.0f, 22.0f), -0.45f);

  // Crates and cargo stacks.
  for (int i = 0; i < 26; i++) {
    float x = -25.0f + Hash01(i, 3, 44) * 45.0f;
    float z = -22.0f + Hash01(i, 7, 55) * 58.0f;
    if (std::fabs(x) < 9.0f && z < 72.0f && z > -78.0f) x += 16.0f;
    float s = 0.65f + Hash01(i, 11, 66) * 0.65f;
    float yaw = (Hash01(i, 13, 77) - 0.5f) * 1.2f;
    Vec3 c = crateCol;
    c.x *= 0.75f + 0.5f * Hash01(i, 17, 88);
    c.y *= 0.75f + 0.5f * Hash01(i, 19, 99);
    mb.Box(V3(x, s * 0.7f, z), V3(s, s * 0.7f, s), c, 5.0f, yaw);
    AddContact(x, z, s * 1.1f, s * 1.1f, yaw, 0.50f, 0.9f);
    if ((i % 4) == 0)
      mb.Box(V3(x + 0.2f, s * 2.1f, z - 0.1f), V3(s * 0.72f, s * 0.55f, s * 0.72f), c, 5.0f, yaw + 0.3f);
  }

  // Utility poles along the runway, after the scene 3 poles and pared down
  // to what an airbase carries: creosoted timber shafts, two crossarms of pin
  // insulators, a transformer can on every third pole, a street lamp on every
  // other one and catenary wires strung pole to pole.
  for (int side = -1; side <= 1; side += 2) {
    const float dir = -(float)side;            // from the shaft toward the runway
    for (int i = 0; i < kPoleCount; i++) {
      float z = kPoleZ0 + (float)i * kPoleSpacing;
      float h = PoleHeight(i, side);
      float lean = (Hash01(i, 21, 918 + side) - 0.5f) * 0.08f;
      Vec3 top{kPoleX * (float)side + lean, h, z + lean * 0.5f};
      Vec3 ax{dir, 0.0f, 0.0f};
      mb.Cylinder(V3(kPoleX * (float)side, 0.0f, z), top, 0.16f, 0.10f, 10, kPoleWood, 17.0f);
      const float armY = h - 0.75f, lowY = h - 1.95f;
      auto arm = [&](float y, float reach, float back) {
        Vec3 c = VAdd(top, VScale(ax, (reach - back) * 0.5f));
        c.y = y;
        mb.Box(c, V3((reach + back) * 0.5f, 0.06f, 0.07f), darkMetal, 2.0f);
      };
      arm(armY, 1.75f, 0.35f);
      arm(lowY, 1.35f, 0.35f);
      auto insulator = [&](float y, float reach) {
        Vec3 p = VAdd(top, VScale(ax, reach));
        p.y = y + 0.06f;
        Vec3 q = p;
        q.y += 0.17f;
        mb.Cylinder(p, q, 0.045f, 0.035f, 6, kPorcelain, 3.0f);
        Vec3 s1 = p, s2 = p;
        s1.y += 0.04f;
        s2.y += 0.09f;
        mb.Cylinder(s1, s2, 0.075f, 0.06f, 6, kPorcelain, 3.0f);
      };
      for (int k = 0; k < 3; k++) insulator(armY, 0.30f + 0.55f * (float)k);
      for (int k = 0; k < 2; k++) insulator(lowY, 0.35f + 0.60f * (float)k);
      if (i % 3 == 1) {
        Vec3 c = VAdd(top, VScale(ax, -0.42f));
        mb.Cylinder(V3(c.x, h - 2.9f, c.z), V3(c.x, h - 1.9f, c.z), 0.21f, 0.21f, 10,
                    V3(0.36f, 0.37f, 0.39f), 2.0f);
      }
      if (i % 2 == 0) {
        const float ly = h - 1.25f;
        Vec3 bc = VAdd(top, VScale(ax, 0.75f));
        bc.y = ly;
        mb.Box(bc, V3(0.75f, 0.035f, 0.035f), darkMetal, 2.0f);
        Vec3 hc = VAdd(top, VScale(ax, 1.45f));
        hc.y = ly - 0.09f;
        mb.Box(hc, V3(0.30f, 0.07f, 0.17f), darkMetal, 2.0f);
        Vec3 lc = hc;
        lc.y -= 0.07f;
        mb.Box(lc, V3(0.24f, 0.02f, 0.12f), V3(1.0f, 0.80f, 0.52f), 15.0f);
      }
      AddContact(kPoleX * (float)side, z, 0.35f, 0.35f, 0.0f, 0.45f, 0.7f, true);
    }
    // Wires: three on the top arm, two on the lower arm and a telecom cable
    // under a bracket, each sagging between its two poles.
    auto attach = [&](int i, float y, float reach) {
      float z = kPoleZ0 + (float)i * kPoleSpacing;
      float lean = (Hash01(i, 21, 918 + side) - 0.5f) * 0.08f;
      return V3(kPoleX * (float)side + lean + dir * reach, y, z);
    };
    auto wire = [&](const Vec3 &a, const Vec3 &b, float sag, float r) {
      const int segs = 8;
      Vec3 prev = a;
      for (int k = 1; k <= segs; k++) {
        float tt = (float)k / (float)segs;
        Vec3 pt = VMix(a, b, tt);
        pt.y -= 4.0f * sag * tt * (1.0f - tt);
        mb.Cylinder(prev, pt, r, r, 4, kWireCol, 2.0f);
        prev = pt;
      }
    };
    for (int i = 0; i + 1 < kPoleCount; i++) {
      float h0 = PoleHeight(i, side), h1 = PoleHeight(i + 1, side);
      for (int k = 0; k < 3; k++) {
        float reach = 0.30f + 0.55f * (float)k;
        wire(attach(i, h0 - 0.52f, reach), attach(i + 1, h1 - 0.52f, reach), 0.55f, 0.012f);
      }
      for (int k = 0; k < 2; k++) {
        float reach = 0.35f + 0.60f * (float)k;
        wire(attach(i, h0 - 1.72f, reach), attach(i + 1, h1 - 1.72f, reach), 0.50f, 0.012f);
      }
      wire(attach(i, h0 - 3.10f, 0.25f), attach(i + 1, h1 - 3.10f, 0.25f), 0.75f, 0.030f);
    }
  }

  // Footprints for the baked ground contact shadows.
  AddContact(-38.0f, -30.0f, 11.5f, 17.4f, 0.0f, 0.62f, 1.9f);
  AddContact(34.0f, -38.0f, 10.5f, 14.4f, 0.0f, 0.62f, 1.9f);
  AddContact(26.0f, -57.0f, 3.4f, 3.4f, 0.0f, 0.55f, 1.4f);
  AddContact(-52.0f, -55.0f, 5.2f, 5.2f, 0.0f, 0.50f, 1.6f);
  AddContact(48.0f, -8.0f, 3.25f, 3.25f, 0.0f, 0.55f, 1.5f, true);
  AddContact(55.0f, -2.0f, 3.25f, 3.25f, 0.0f, 0.55f, 1.5f, true);
  AddContact(50.0f, 5.0f, 3.25f, 3.25f, 0.0f, 0.55f, 1.5f, true);
  AddContact(42.0f, -19.0f, 11.0f, 0.4f, 0.0f, 0.35f, 0.9f);
  AddContact(42.0f, 11.0f, 11.0f, 0.4f, 0.0f, 0.35f, 0.9f);
  AddContact(31.0f, -4.0f, 0.4f, 15.0f, 0.0f, 0.35f, 0.9f);
  AddContact(53.0f, -4.0f, 0.4f, 15.0f, 0.0f, 0.35f, 0.9f);
  AddContact(0.0f, 80.0f, 3.9f, 4.4f, 0.0f, 0.40f, 1.1f);
}

// Terrain mesh: a fine grid over the airbase (0.6 m cells, so the vertex
// shader can displace sastrugi and drifts into the snowfield) growing
// geometrically coarser out to the far ranges, where only the big shapes show.
static void BuildTerrainMesh(MeshData &d) {
  std::vector<float> coords;
  const float inner = 112.0f, fine = 0.6f;
  for (float x = -inner; x <= inner + 1e-3f; x += fine) coords.push_back(x);
  std::vector<float> outer;
  float step = fine;
  for (float x = inner; x < 520.0f; x += step) { outer.push_back(x + step); step *= 1.075f; }
  for (size_t i = outer.size(); i-- > 0;) coords.insert(coords.begin(), -outer[i]);
  for (float v : outer) coords.push_back(v);
  const int N = (int)coords.size() - 1;
  d.v.reserve((size_t)(N + 1) * (N + 1));
  for (int zi = 0; zi <= N; zi++) {
    for (int xi = 0; xi <= N; xi++) {
      float x = coords[xi], z = coords[zi];
      float y = TerrainHeight(x, z);
      Vec3 n = TerrainNormal(x, z, 1.2f);
      float var = 0.92f + 0.14f * Fbm2(x * 0.08f, z * 0.08f, 3);
      Vertex v{x, y, z, n.x, n.y, n.z, x * 0.1f, z * 0.1f,
               0.78f * var, 0.84f * var, 0.92f * var, 1.0f, 0.0f};
      d.v.push_back(v);
    }
  }
  d.idx.reserve((size_t)N * N * 6);
  for (int zi = 0; zi < N; zi++) {
    for (int xi = 0; xi < N; xi++) {
      unsigned int i0 = (unsigned int)(zi * (N + 1) + xi);
      unsigned int i1 = i0 + 1;
      unsigned int i2 = i0 + (unsigned int)(N + 1);
      unsigned int i3 = i2 + 1;
      d.idx.push_back(i0); d.idx.push_back(i2); d.idx.push_back(i1);
      d.idx.push_back(i1); d.idx.push_back(i2); d.idx.push_back(i3);
    }
  }
}

// Pines are built the scene 3 way: a flared, crooked bark trunk, limbs, and
// the crown from many small pointed foliage cards, each with its own green
// tint and a shading normal bent toward the crown. A dark inner mass fills the
// gaps so no sky shows through the boughs. Snow rests on top as white cards.
static float PineRand(unsigned int &s) {
  s = s * 1664525u + 1013904223u;
  return (float)((s >> 8) & 0x00ffffffu) / 16777216.0f;
}
static Vec3 PineRandDir(unsigned int &s) {
  float z = PineRand(s) * 2.0f - 1.0f;
  float a = PineRand(s) * 6.2831853f;
  float r = std::sqrt(std::fmax(0.0f, 1.0f - z * z));
  return {r * std::cos(a), z, r * std::sin(a)};
}
static void AddFoliageCard(MeshData &d, const Vec3 &base, const Vec3 &tip, const Vec3 &side,
                           float halfW, const Vec3 &col, const Vec3 &n, float mat) {
  const Vec3 axis = VSub(tip, base);
  const Vec3 shoulder = VAdd(base, VScale(axis, 0.42f));
  const Vec3 s1 = VAdd(shoulder, VScale(side, halfW));
  const Vec3 s2 = VSub(shoulder, VScale(side, halfW));
  unsigned int i = (unsigned int)d.v.size();
  // Card coordinates: v runs base (0) to tip (1), u across the kite with the
  // twig on the centre line, which is what the needle-spray cut-out in the
  // surface shader is drawn in.
  const Vec2 cardUv[4] = {{0.5f, 0.0f}, {1.0f, 0.42f}, {0.5f, 1.0f}, {0.0f, 0.42f}};
  const Vec3 corners[4] = {base, s1, tip, s2};
  for (int k = 0; k < 4; k++) {
    const Vec3 &p = corners[k];
    Vertex v{p.x, p.y, p.z, n.x, n.y, n.z, cardUv[k].x, cardUv[k].y, col.x, col.y, col.z, 1.0f, mat};
    d.v.push_back(v);
  }
  d.idx.push_back(i); d.idx.push_back(i + 1); d.idx.push_back(i + 2);
  d.idx.push_back(i); d.idx.push_back(i + 2); d.idx.push_back(i + 3);
}
static void AddPineSpray(MeshData &d, const Vec3 &base, const Vec3 &dir, const Vec3 &crownOut,
                         float len, float halfW, const Vec3 &col, unsigned int &rs) {
  Vec3 ddir = VNorm(VAdd(dir, VScale(PineRandDir(rs), 0.20f)));
  Vec3 tip = VAdd(base, VScale(ddir, len));
  Vec3 side = VCross(ddir, V3(0.0f, 1.0f, 0.0f));
  if (VLen(side) < 0.05f) side = VCross(ddir, V3(1.0f, 0.0f, 0.0f));
  side = VNorm(side);
  float rollA = (PineRand(rs) - 0.5f) * 1.1f;
  side = VNorm(VAdd(VScale(side, std::cos(rollA)),
                    VScale(VCross(ddir, side), std::sin(rollA))));
  Vec3 leafN = VCross(ddir, side);
  Vec3 shadeN = VNorm(VAdd(VScale(leafN, 0.40f), VScale(crownOut, 0.82f)));
  float tone = 0.70f + 0.58f * PineRand(rs);
  Vec3 c = VScale(col, tone);
  c.x *= 0.86f + 0.30f * PineRand(rs);
  AddFoliageCard(d, base, tip, side, halfW, c, shadeN, 11.0f);
}
static void BuildPineMesh(MeshData &d, bool nearLod) {
  unsigned int rs = nearLod ? 0x51f15e5u : 0x9a71c3du;
  const Vec3 bark{0.105f, 0.082f, 0.064f};
  const Vec3 barkDark{0.058f, 0.046f, 0.038f};
  const Vec3 pine{0.040f, 0.078f, 0.038f};
  const Vec3 pine2{0.056f, 0.100f, 0.050f};
  const Vec3 snowCol{0.80f, 0.85f, 0.93f};
  const Vec3 coreCol{0.016f, 0.030f, 0.018f};
  {
    MeshBuilder mb;
    mb.d = &d;
    int seg = nearLod ? 9 : 5;
    const float topY = nearLod ? 8.7f : 8.3f;
    mb.Cylinder(V3(0, -0.15f, 0), V3(0.05f, 0.55f, 0.03f), 0.36f, 0.25f, seg, barkDark, 10.0f);
    mb.Cylinder(V3(0.05f, 0.55f, 0.03f), V3(-0.06f, 3.2f, 0.05f), 0.25f, 0.16f, seg, bark, 10.0f);
    mb.Cylinder(V3(-0.06f, 3.2f, 0.05f), V3(0.04f, 6.2f, -0.02f), 0.16f, 0.08f, seg, bark, 10.0f);
    mb.Cylinder(V3(0.04f, 6.2f, -0.02f), V3(0.0f, topY, 0.0f), 0.08f, 0.024f, seg, bark, 10.0f);
    // Dark inner foliage mass: gaps between boughs read as deep shade.
    if (nearLod) {
      for (int i = 0; i < 5; i++) {
        float k = (float)i / 4.0f;
        mb.Cone(V3(0.0f, 1.30f + k * 4.7f, 0.0f), 1.30f - 1.02f * k, 2.25f - 0.55f * k, 9, coreCol, 11.0f);
      }
    } else {
      mb.Cone(V3(0, 1.25f, 0), 1.38f, 4.2f, 7, coreCol, 11.0f);
      mb.Cone(V3(0, 4.2f, 0), 0.92f, 3.7f, 7, coreCol, 11.0f);
    }
    const int tiers = nearLod ? 10 : 7;
    for (int ti = 0; ti < tiers; ti++) {
      float t = (float)ti / (float)(tiers - 1);
      float y = 1.00f + t * 6.85f;
      float R = 0.40f + 2.28f * std::pow(1.0f - t, 0.80f);
      int branches = nearLod ? (int)std::lround(9.0f - 3.0f * t) : 7;
      float twist = (float)ti * 2.399963f + PineRand(rs) * 0.5f;
      for (int b = 0; b < branches; b++) {
        float ang = twist + 6.2831853f * (float)b / (float)branches + (PineRand(rs) - 0.5f) * 0.30f;
        Vec3 radial{std::cos(ang), 0.0f, std::sin(ang)};
        float blen = R * (0.72f + 0.34f * PineRand(rs));
        Vec3 basePt{radial.x * 0.06f, y + (PineRand(rs) - 0.5f) * 0.16f, radial.z * 0.06f};
        Vec3 brdir = VNorm(V3(radial.x, -0.10f - 0.26f * PineRand(rs) - 0.12f * t, radial.z));
        Vec3 tipPt = VAdd(basePt, VScale(brdir, blen));
        if (nearLod)
          mb.Cylinder(basePt, VMix(basePt, tipPt, 0.72f), 0.030f + 0.022f * R, 0.010f, 4, bark, 10.0f);
        Vec3 crownOut = VNorm(VAdd(radial, V3(0.0f, 0.50f - 0.25f * t, 0.0f)));
        if (nearLod) {
          for (int c = 0; c < 4; c++) {
            float f = (c < 3) ? (0.18f + 0.34f * (float)c) : 0.46f;
            Vec3 bp = VMix(basePt, tipPt, f);
            bp.y -= 0.03f * f;
            float sideAng = (c < 3) ? ((PineRand(rs) - 0.5f) * 0.35f)
                                    : ((ti & 1 ? 1.0f : -1.0f) * (0.62f + 0.28f * PineRand(rs)));
            float ca = std::cos(sideAng), sa = std::sin(sideAng);
            Vec3 sdir = VNorm(V3(radial.x * ca - radial.z * sa,
                                 -0.12f - 0.22f * PineRand(rs),
                                 radial.x * sa + radial.z * ca));
            float len = (0.72f + 0.42f * PineRand(rs)) * (0.62f + 0.50f * R) * (1.0f - 0.22f * f);
            AddPineSpray(d, bp, sdir, crownOut, len, len * (0.22f + 0.10f * PineRand(rs)),
                         ((ti + c) & 1) ? pine : pine2, rs);
          }
          // Snow load resting on the upper face of the bough.
          int snowCards = R < 0.55f ? 2 : 1;
          for (int sc = 0; sc < snowCards; sc++) {
            float f = 0.34f + 0.30f * (float)sc + 0.14f * PineRand(rs);
            Vec3 sp = VMix(basePt, tipPt, f);
            sp.y += 0.10f + 0.07f * PineRand(rs);
            float sang = ang + (PineRand(rs) - 0.5f) * 0.7f;
            Vec3 sdir = VNorm(V3(std::cos(sang), 0.08f, std::sin(sang)));
            Vec3 stip = VAdd(sp, VScale(sdir, R * (0.44f + 0.26f * PineRand(rs))));
            Vec3 sside = VNorm(V3(-std::sin(sang), 0.0f, std::cos(sang)));
            float sw = R * (0.15f + 0.10f * PineRand(rs));
            Vec3 sn = VNorm(VAdd(V3(0.0f, 0.92f, 0.0f), VScale(radial, 0.28f)));
            AddFoliageCard(d, sp, stip, sside, sw, VScale(snowCol, 0.90f + 0.14f * PineRand(rs)), sn, 16.0f);
          }
        } else {
          for (int c = 0; c < 3; c++) {
            float f = 0.20f + 0.34f * (float)c;
            Vec3 bp = VMix(basePt, tipPt, f);
            float len = (0.90f + 0.55f * PineRand(rs)) * (0.62f + 0.50f * R);
            AddPineSpray(d, bp, brdir, crownOut, len, len * (0.28f + 0.10f * PineRand(rs)),
                         ((ti + c) & 1) ? pine2 : pine, rs);
          }
          if (PineRand(rs) < 0.80f) {
            Vec3 sp = VMix(basePt, tipPt, 0.55f);
            sp.y += 0.13f;
            Vec3 stip = VAdd(sp, VScale(radial, R * 0.62f));
            Vec3 sside = VNorm(V3(-radial.z, 0.0f, radial.x));
            AddFoliageCard(d, sp, stip, sside, R * 0.20f, snowCol, V3(0.0f, 1.0f, 0.0f), 16.0f);
          }
        }
      }
    }
    // Leader spire and its snow cap.
    int leadCards = nearLod ? 6 : 3;
    for (int c = 0; c < leadCards; c++) {
      float a = (float)c * 2.399963f + 0.4f;
      Vec3 base{0.0f, 7.55f + 0.12f * (float)c, 0.0f};
      Vec3 dir = VNorm(V3(std::cos(a) * 0.30f, 1.0f, std::sin(a) * 0.30f));
      float len = (1.05f - 0.08f * (float)c) * (nearLod ? 1.0f : 0.9f);
      AddPineSpray(d, base, dir, V3(0, 1, 0), len, len * 0.24f, (c & 1) ? pine2 : pine, rs);
    }
    Vec3 capBase{0.05f, 8.30f, 0.0f};
    Vec3 capTip{0.0f, topY + 0.30f, 0.0f};
    AddFoliageCard(d, capBase, capTip, V3(0.20f, 0.0f, 0.0f), 0.24f, snowCol,
                   VNorm(V3(0.25f, 0.95f, 0.1f)), 16.0f);
    AddFoliageCard(d, capBase, capTip, V3(0.0f, 0.0f, 0.20f), 0.24f, snowCol,
                   VNorm(V3(-0.25f, 0.95f, 0.1f)), 16.0f);
  }
}

static void BuildCubeMesh(MeshData &d) {
  MeshBuilder mb;
  mb.d = &d;
  mb.Box(V3(0, 0, 0), V3(0.5f, 0.5f, 0.5f), V3(1, 1, 1), 0.0f);
}

static void UploadStaticInstance(GLuint vbo, const Mat4 &model, const Vec3 &tint,
                                 float seed, float matOverride, float emissive) {
  float rec[24];
  for (int i = 0; i < 16; i++) rec[i] = model[i];
  rec[16] = tint.x; rec[17] = tint.y; rec[18] = tint.z; rec[19] = seed;
  rec[20] = matOverride; rec[21] = emissive; rec[22] = 0.0f; rec[23] = 0.0f;
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(rec), rec);
}

static SurfaceMesh CreateSurfaceMesh(const MeshData &mesh, size_t instCapacityBytes) {
  SurfaceMesh sm;
  sm.indexCount = (int)mesh.idx.size();
  sm.instCapacity = instCapacityBytes;
  glGenVertexArrays(1, &sm.vao);
  glGenBuffers(1, &sm.vbo);
  glGenBuffers(1, &sm.ebo);
  glGenBuffers(1, &sm.instVbo);
  glBindVertexArray(sm.vao);
  glBindBuffer(GL_ARRAY_BUFFER, sm.vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(mesh.v.size() * sizeof(Vertex)), mesh.v.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sm.ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(mesh.idx.size() * sizeof(unsigned int)), mesh.idx.data(), GL_STATIC_DRAW);
  const GLsizei stride = (GLsizei)sizeof(Vertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)12);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)24);
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, (void *)32);
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride, (void *)48);

  glBindBuffer(GL_ARRAY_BUFFER, sm.instVbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)instCapacityBytes, nullptr, GL_DYNAMIC_DRAW);
  const GLsizei istride = 24 * sizeof(float);
  for (int a = 0; a < 4; a++) {
    glEnableVertexAttribArray(5 + a);
    glVertexAttribPointer(5 + a, 4, GL_FLOAT, GL_FALSE, istride, (void *)(a * 4 * sizeof(float)));
    glVertexAttribDivisor(5 + a, 1);
  }
  glEnableVertexAttribArray(9);
  glVertexAttribPointer(9, 4, GL_FLOAT, GL_FALSE, istride, (void *)(16 * sizeof(float)));
  glVertexAttribDivisor(9, 1);
  glEnableVertexAttribArray(10);
  glVertexAttribPointer(10, 4, GL_FLOAT, GL_FALSE, istride, (void *)(20 * sizeof(float)));
  glVertexAttribDivisor(10, 1);
  glBindVertexArray(0);
  return sm;
}

static void BuildTreeInstances() {
  gTrees.clear();
  for (int zi = -26; zi <= 26; zi++) {
    for (int xi = -28; xi <= 28; xi++) {
      float x = (float)xi * 6.3f + (Hash01(xi, zi, 201) - 0.5f) * 5.0f;
      float z = (float)zi * 6.3f - 5.0f + (Hash01(xi, zi, 202) - 0.5f) * 5.0f;
      if (std::fabs(x) < 82.0f && z > -112.0f && z < 90.0f) continue;
      if (std::fabs(x) < 15.0f && z > -86.0f && z < 94.0f) continue;
      float h = TerrainHeight(x, z);
      if (h < 0.35f || h > 92.0f) continue;
      Vec3 n = TerrainNormal(x, z, 2.5f);
      if (n.y < 0.60f) continue;
      float r = Hash01(xi, zi, 203);
      if (r > 0.78f) continue;
      TreeInst t;
      t.pos = V3(x, h - 0.12f, z);
      t.scale = 0.82f + Hash01(xi, zi, 204) * 1.15f;
      t.yaw = Hash01(xi, zi, 205) * 6.2831853f;
      t.seed = Hash01(xi, zi, 206);
      gTrees.push_back(t);
    }
  }
}

// ------------------------------------------------------------- snow particles
static void ClearTrail() {
  std::memset(gTrailData, 0, sizeof(gTrailData));
  gTrailDirty = true;
  gTrailPrevValid = false;
}
static void UploadTrailIfDirty() {
  if (!gTrailDirty || !gTrailTex) return;
  glBindTexture(GL_TEXTURE_2D, gTrailTex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kTrailW, kTrailH, GL_RED, GL_UNSIGNED_BYTE, gTrailData);
  gTrailDirty = false;
}
static void StampTrailSegment(const Vec3 &a, const Vec3 &b) {
  // Texture covers x [-12,12], z [15,85].
  float ax = (a.x + 12.0f) / 24.0f * (float)(kTrailW - 1);
  float az = (a.z - 15.0f) / 70.0f * (float)(kTrailH - 1);
  float bx = (b.x + 12.0f) / 24.0f * (float)(kTrailW - 1);
  float bz = (b.z - 15.0f) / 70.0f * (float)(kTrailH - 1);
  if ((az < 0 && bz < 0) || (az > kTrailH && bz > kTrailH)) return;
  int steps = (int)std::fmax(std::fabs(bz - az), std::fabs(bx - ax)) + 1;
  steps = steps > 64 ? 64 : steps;
  for (int s = 0; s <= steps; s++) {
    float u = (float)s / (float)steps;
    float px = ax + (bx - ax) * u;
    float pz = az + (bz - az) * u;
    int ix = (int)std::lround(px), iz = (int)std::lround(pz);
    for (int dz = -1; dz <= 1; dz++) {
      for (int dx = -3; dx <= 3; dx++) {
        int tx = ix + dx, tz = iz + dz;
        if (tx < 0 || tx >= kTrailW || tz < 0 || tz >= kTrailH) continue;
        float w = (1.0f - std::fabs((float)dx) / 3.6f) * (dz == 0 ? 1.0f : 0.55f);
        unsigned char &cell = gTrailData[tz * kTrailW + tx];
        int nv = (int)cell + (int)(w * 150.0f);
        cell = (unsigned char)(nv > 255 ? 255 : nv);
      }
    }
  }
  gTrailDirty = true;
}

// ------------------------------------------------------ destructible hangars
static void BuildHangarPanels() {
  gHangarPanels.clear();
  const Vec3 wallCol{0.165f, 0.190f, 0.180f};
  const Vec3 doorCol{0.14f, 0.16f, 0.17f};
  const Vec3 darkMetal{0.052f, 0.057f, 0.064f};
  const Vec3 concrete{0.18f, 0.19f, 0.20f};
  const float T = 0.008f;   // half thickness of a corrugated sheet
  int pieceId = 0;

  auto add = [&](int ev, const Vec3 &pos, const Vec3 &n, const Vec3 &t, const Vec3 &half,
                 const Vec3 &col, float mat, float rnd) {
    HangarPanel p{};
    p.ev = ev;
    p.rot0 = SheetRotation(n, t);
    // Small imperfections: a sheet sits a centimetre or two proud of its
    // neighbours and leans a fraction of a degree, never a tidy grid.
    float proud = (rnd - 0.5f) * 0.006f;
    p.pos = VAdd(pos, VScale(n, proud));
    p.half = half;
    p.col = col;
    p.mat = mat;
    p.seed = rnd;
    gHangarPanels.push_back(p);
  };

  auto buildHangar = [&](int ev, const HangarArch &h, float tintSeed) {
    // Round the arch: sheets 2.5 m long up the curve, 1 m along the axis.
    float arcLen = 0.0f;
    Vec3 pp, pn, pt;
    ArchFrame(h, 0.0f, pp, pn, pt);
    Vec3 prev = pp;
    const int kProbe = 64;
    for (int i = 1; i <= kProbe; i++) {
      float th = -1.5707963f + 3.1415926f * (float)i / (float)kProbe;
      ArchFrame(h, th, pp, pn, pt);
      if (i == 1) prev = pp;
      if (i > 1) arcLen += VLen(VSub(pp, prev));
      prev = pp;
    }
    const int kSeg = (int)std::lround(arcLen / 2.5f);
    const int kBay = (int)std::lround(2.0f * h.hz / 1.0f);
    const float bayW = 2.0f * h.hz / (float)kBay;
    // Stagger the rings half a sheet so the seams do not line up into long
    // lines down the roof.
    // Lay a row of sheets along the hangar axis between zLo and zHi, optionally
    // staggered by a fraction of a bay. The end sheets are clipped to the
    // extents so a staggered row leaves no half-bay holes at either end.
    auto addRow = [&](float zLo, float zHi, float stagger, auto place) {
      float z = zLo - stagger * bayW;
      int b = 0;
      while (z < zHi - 0.02f) {
        float z0 = std::fmax(z, zLo);
        float z1 = std::fmin(z + bayW, zHi);
        if (z1 - z0 > 0.12f) place(b, 0.5f * (z0 + z1), 0.5f * (z1 - z0));
        z += bayW;
        b++;
      }
    };
    for (int s = 0; s < kSeg; s++) {
      float th0 = -1.5707963f + 3.1415926f * (float)s / (float)kSeg;
      float th1 = -1.5707963f + 3.1415926f * (float)(s + 1) / (float)kSeg;
      Vec3 p0, n0, t0, p1, n1, t1;
      ArchFrame(h, th0, p0, n0, t0);
      ArchFrame(h, th1, p1, n1, t1);
      Vec3 mid = VAdd(VScale(VAdd(p0, p1), 0.5f), VScale(VNorm(VAdd(n0, n1)), 0.06f));
      Vec3 n = VNorm(VAdd(n0, n1));
      Vec3 t = VNorm(VSub(p1, p0));
      float len = 0.5f * VLen(VSub(p1, p0)) * 0.9965f;
      // Alternate rings are staggered half a sheet so the seams do not line
      // up into long lines down the roof.
      addRow(h.cz - h.hz, h.cz + h.hz, (s & 1) ? 0.5f : 0.0f, [&](int b, float zc, float halfW) {
        float r = Hash01(ev * 1000 + s, b, 77 + (int)(tintSeed * 10.0f));
        Vec3 col = VScale(wallCol, 0.97f + 0.06f * r);
        col.z *= 0.97f + 0.06f * Hash01(s, b, ev);
        Vec3 c = mid;
        c.z = zc;
        add(ev, c, n, t, V3(halfW * 0.9965f, T, len), col, 1.0f, r);
      });
    }
    // Walls to the spring line: two rows of 1 m x 2 m sheets on each side,
    // the upper row staggered by half a sheet.
    for (int side = -1; side <= 1; side += 2) {
      Vec3 n{(float)side, 0.0f, 0.0f};
      Vec3 t{0.0f, 1.0f, 0.0f};
      for (int row = 0; row < 2; row++) {
        float y0 = (float)row * (h.spring * 0.5f);
        addRow(h.cz - h.hz, h.cz + h.hz, (row == 1) ? 0.5f : 0.0f, [&](int b, float zc, float halfW) {
          float r = Hash01(ev * 77 + b, row, 31 + side + 5);
          Vec3 col = VScale(wallCol, 0.97f + 0.06f * r);
          Vec3 c{h.cx + (float)side * (h.a + 0.06f), y0 + h.spring * 0.25f, zc};
          add(ev, c, n, t, V3(halfW * 0.9965f, T, h.spring * 0.25f * 0.9965f), col, 1.0f, r);
        });
      }
    }
    // End walls: sheets filling the arch profile; the +z end leaves the
    // door opening clear below doorH.
    const float doorHalf = h.a * 0.62f, doorH = h.spring + h.b * 0.42f;
    for (int end = -1; end <= 1; end += 2) {
      Vec3 n{0.0f, 0.0f, (float)end};
      Vec3 t{1.0f, 0.0f, 0.0f};
      const int kCols = (int)std::lround(2.0f * h.a / 1.0f);
      const float colW = 2.0f * h.a / (float)kCols;
      for (int col = 0; col < kCols; col++) {
        float x0 = h.cx - h.a + (float)col * colW;
        float xc = x0 + colW * 0.5f;
        float u = (xc - h.cx) / h.a;
        float topY = h.spring + h.b * std::sqrt(std::fmax(1.0f - u * u, 0.0f));
        for (float y0 = 0.0f; y0 < topY - 0.3f; y0 += 2.0f) {
          float y1 = std::fmin(y0 + 2.0f, topY);
          if (y1 - y0 < 0.5f) continue;
          float yc = 0.5f * (y0 + y1);
          if (end > 0 && std::fabs(xc - h.cx) < doorHalf && yc < doorH) continue;
          float r = Hash01(ev * 13 + col, (int)(y0 * 3.0f), 61 + end);
          Vec3 c{xc, yc, h.cz + (float)end * (h.hz + 0.06f)};
          Vec3 col3 = end > 0 ? VScale(doorCol, 0.86f + 0.26f * r) : VScale(wallCol, 0.93f + 0.14f * r);
          add(ev, c, n, t, V3(colW * 0.5f * 0.9965f, T, 0.5f * (y1 - y0) * 0.9965f), col3, 1.0f, r);
        }
      }
    }
    // A red-and-white band of trim sheets along the crown.
    (void)pieceId;
  };

  HangarArch A{-38.0f, -30.0f, 11.0f, 7.0f, 4.0f, 17.0f};
  HangarArch B{34.0f, -38.0f, 10.0f, 6.4f, 3.8f, 14.0f};
  buildHangar(1, A, 0.3f);
  buildHangar(2, B, 0.7f);

  // Group the sheets of each hangar into random chunks. A blast does not peel
  // off neat single sheets: it tears the cladding into ragged pieces of
  // several sheets still fixed to a sliver of purlin. Chunks grow from random
  // seed sheets over their neighbours and stop at random sizes, so no two
  // blasts leave the same wreckage.
  std::vector<int> order(gHangarPanels.size());
  for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
  for (size_t i = order.size(); i > 1; i--) {
    size_t j = (size_t)(Hash01((int)i, 5, 3001) * (float)i);
    std::swap(order[i - 1], order[j]);
  }
  std::vector<std::vector<int>> chunks;
  for (int seedIdx : order) {
    if (gHangarPanels[seedIdx].chunk >= 0) continue;
    int id = (int)chunks.size();
    chunks.push_back({});
    float h1 = Hash01(seedIdx, 9, 3002), h2 = Hash01(seedIdx, 11, 3003);
    int target = 1 + (int)(h1 * h2 * 13.0f);
    std::vector<int> frontier{seedIdx};
    gHangarPanels[seedIdx].chunk = id;
    while (!frontier.empty() && (int)chunks[id].size() < target) {
      int cur = frontier.back();
      frontier.pop_back();
      chunks[id].push_back(cur);
      const HangarPanel &c = gHangarPanels[cur];
      for (size_t j = 0; j < gHangarPanels.size(); j++) {
        HangarPanel &o = gHangarPanels[j];
        if (o.chunk >= 0 || o.ev != c.ev) continue;
        if (VLen(VSub(o.pos, c.pos)) > 2.7f) continue;
        if (Hash01(cur * 131 + (int)j, 7, 3004) < 0.72f) {
          o.chunk = id;
          frontier.push_back((int)j);
        }
      }
    }
  }
  // Every sheet records where it sits in its chunk, crumpled a little: the
  // welds that hold a torn piece together are never flat.
  for (size_t k = 0; k < chunks.size(); k++) {
    Vec3 c{0.0f, 0.0f, 0.0f};
    for (int i : chunks[k]) c = VAdd(c, gHangarPanels[i].pos);
    c = VScale(c, 1.0f / (float)chunks[k].size());
    for (int i : chunks[k]) {
      HangarPanel &p = gHangarPanels[i];
      p.offPos = VSub(p.pos, c);
      float a = (Hash01(i, 3, 3005) - 0.5f) * 0.55f, b = (Hash01(i, 5, 3006) - 0.5f) * 0.55f;
      Mat4 cr = RotationFromEuler(a, b, 0.0f);
      Mat4 tmp;
      Mat4Multiply(tmp, cr, p.rot0);
      for (int r = 0; r < 3; r++)
        for (int cc = 0; cc < 3; cc++) p.offRot[r * 3 + cc] = tmp[cc * 4 + r];
    }
  }
  gChunks = chunks;
}

// ------------------------------------------------------------- rigid bodies
// A small impulse-based rigid-body solver. Every torn-off hangar chunk, steel
// beam and lump of debris is a body with a diagonal inertia tensor. Each step
// applies gravity and quadratic air drag, tests the corners of the body
// against the snow and answers every contact with a normal impulse, a
// friction impulse and a positional correction. Pieces therefore tumble,
// bounce, slide and come to rest leaning on the snow the way real wreckage
// does, instead of dropping straight down and sticking where they land.
// The simulation is deterministic and advanced to the requested time, so a
// frame requested at any moment (screenshots) sees the same wreckage.

struct Quat { float x, y, z, w; };
static Quat QuatMul(const Quat &a, const Quat &b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
          a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
          a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static Quat QuatNormalize(Quat q) {
  float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (l < 1e-8f) return Quat{0.0f, 0.0f, 0.0f, 1.0f};
  return Quat{q.x / l, q.y / l, q.z / l, q.w / l};
}
// Row-major rotation matrix of a unit quaternion.
static void QuatToMat3(const Quat &q, float m[9]) {
  float x = q.x, y = q.y, z = q.z, w = q.w;
  m[0] = 1.0f - 2.0f * (y * y + z * z); m[1] = 2.0f * (x * y - z * w);     m[2] = 2.0f * (x * z + y * w);
  m[3] = 2.0f * (x * y + z * w);         m[4] = 1.0f - 2.0f * (x * x + z * z); m[5] = 2.0f * (y * z - x * w);
  m[6] = 2.0f * (x * z - y * w);         m[7] = 2.0f * (y * z + x * w);     m[8] = 1.0f - 2.0f * (x * x + y * y);
}
static Vec3 Mat3MulVec(const float m[9], const Vec3 &v) {
  return V3(m[0] * v.x + m[1] * v.y + m[2] * v.z,
            m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z);
}
static Vec3 Mat3MulVecT(const float m[9], const Vec3 &v) {
  return V3(m[0] * v.x + m[3] * v.y + m[6] * v.z,
            m[1] * v.x + m[4] * v.y + m[7] * v.z,
            m[2] * v.x + m[5] * v.y + m[8] * v.z);
}
// Quaternion of the rotation whose columns are the orthonormal axes.
static Quat QuatFromAxes(const Vec3 &ex, const Vec3 &ey, const Vec3 &ez) {
  float m[9] = {ex.x, ey.x, ez.x, ex.y, ey.y, ez.y, ex.z, ey.z, ez.z};
  float tr = m[0] + m[4] + m[8];
  Quat q;
  if (tr > 0.0f) {
    float s = 0.5f / std::sqrt(tr + 1.0f);
    q.w = 0.25f / s; q.x = (m[7] - m[5]) * s; q.y = (m[2] - m[6]) * s; q.z = (m[3] - m[1]) * s;
  } else if (m[0] > m[4] && m[0] > m[8]) {
    float s = 2.0f * std::sqrt(1.0f + m[0] - m[4] - m[8]);
    q.w = (m[7] - m[5]) / s; q.x = 0.25f * s; q.y = (m[1] + m[3]) / s; q.z = (m[2] + m[6]) / s;
  } else if (m[4] > m[8]) {
    float s = 2.0f * std::sqrt(1.0f + m[4] - m[0] - m[8]);
    q.w = (m[2] - m[6]) / s; q.x = (m[1] + m[3]) / s; q.y = 0.25f * s; q.z = (m[5] + m[7]) / s;
  } else {
    float s = 2.0f * std::sqrt(1.0f + m[8] - m[0] - m[4]);
    q.w = (m[3] - m[1]) / s; q.x = (m[2] + m[6]) / s; q.y = (m[5] + m[7]) / s; q.z = 0.25f * s;
  }
  return QuatNormalize(q);
}

struct Body {
  Vec3 pos{0.0f, 0.0f, 0.0f}, vel{0.0f, 0.0f, 0.0f}, angVel{0.0f, 0.0f, 0.0f};
  Quat q{0.0f, 0.0f, 0.0f, 1.0f};
  Vec3 pos0{0.0f, 0.0f, 0.0f}, vel0{0.0f, 0.0f, 0.0f}, angVel0{0.0f, 0.0f, 0.0f};
  Quat q0{0.0f, 0.0f, 0.0f, 1.0f};
  Vec3 half{0.5f, 0.5f, 0.5f};     // bounding half extents, body frame
  float invMass = 1.0f, invI[3] = {1.0f, 1.0f, 1.0f};
  float drag = 0.05f;              // quadratic air drag coefficient
  float rest = 0.18f, fric = 0.75f;
  int first = -1, count = 0;       // member sheets (hangar chunks)
  int cFirst = 0, cCount = 0;      // contact corners in gCorners (body frame)
  Vec3 col{0.2f, 0.2f, 0.2f};
  float mat = 2.0f;
  float breakT = 1e9f;
  bool asleep = false;
  float stillT = 0.0f;
};
static std::vector<Body> gBodies;
static std::vector<Vec3> gCorners;
static std::vector<int> gMembers;     // sheet indices of hangar chunks
static std::vector<int> gChunkBody;   // chunk -> body, -1 when it never breaks
static float gSimTime = 0.0f;

static void BodySetInertia(Body &b, float mass) {
  // Box inertia about the bounding extents; thin pieces get a thickness floor
  // so a sheet does not spin up without limit.
  float hx = b.half.x, hy = std::fmax(b.half.y, 0.08f), hz = b.half.z;
  b.invMass = 1.0f / mass;
  b.invI[0] = 3.0f / (mass * (hy * hy + hz * hz));
  b.invI[1] = 3.0f / (mass * (hx * hx + hz * hz));
  b.invI[2] = 3.0f / (mass * (hx * hx + hy * hy));
}

static Vec3 BodyInvInertia(const Body &b, const float R[9], const Vec3 &a) {
  Vec3 l = Mat3MulVecT(R, a);
  return Mat3MulVec(R, V3(l.x * b.invI[0], l.y * b.invI[1], l.z * b.invI[2]));
}

static void SimStepBody(Body &b, float dt) {
  const Vec3 up{0.0f, 1.0f, 0.0f};
  {
    // Gravity and air drag: a thin sheet flutters down far slower than a beam.
    b.vel.y -= 9.81f * dt;
    float sp = VLen(b.vel);
    b.vel = VScale(b.vel, 1.0f / (1.0f + b.drag * sp * dt));
    b.angVel = VScale(b.angVel, 1.0f / (1.0f + 0.9f * dt));
    b.pos = VAdd(b.pos, VScale(b.vel, dt));
    Quat wq{b.angVel.x * 0.5f * dt, b.angVel.y * 0.5f * dt, b.angVel.z * 0.5f * dt, 0.0f};
    Quat dq = QuatMul(wq, b.q);
    b.q = QuatNormalize(Quat{b.q.x + dq.x, b.q.y + dq.y, b.q.z + dq.z, b.q.w + dq.w});

    float R[9];
    QuatToMat3(b.q, R);
    int contacts = 0;
    float deepest = 0.0f;
    for (int k = b.cFirst; k < b.cFirst + b.cCount; k++) {
      Vec3 r = Mat3MulVec(R, gCorners[k]);
      Vec3 pw = VAdd(b.pos, r);
      float ground = TerrainHeight(pw.x, pw.z) + 0.02f;
      if (pw.y >= ground) continue;
      contacts++;
      deepest = std::fmax(deepest, ground - pw.y);
      Vec3 vp = VAdd(b.vel, VCross(b.angVel, r));
      float jn = 0.0f;
      if (vp.y < 0.0f) {
        Vec3 rn = VCross(r, up);
        float denom = b.invMass + VDot(up, VCross(BodyInvInertia(b, R, rn), r));
        jn = -(1.0f + b.rest) * vp.y / std::fmax(denom, 1e-6f);
        b.vel = VAdd(b.vel, VScale(up, jn * b.invMass));
        b.angVel = VAdd(b.angVel, VScale(BodyInvInertia(b, R, rn), jn));
      }
      // Friction, also against the resting load when the normal impulse is zero.
      Vec3 vp2 = VAdd(b.vel, VCross(b.angVel, r));
      Vec3 vt{vp2.x, 0.0f, vp2.z};
      float vtLen = VLen(vt);
      if (vtLen > 1e-4f) {
        Vec3 tdir = VScale(vt, -1.0f / vtLen);
        Vec3 rt = VCross(r, tdir);
        float denomT = b.invMass + VDot(tdir, VCross(BodyInvInertia(b, R, rt), r));
        float jt = vtLen / std::fmax(denomT, 1e-6f);
        float lim = b.fric * std::fmax(jn, 9.81f * dt / b.invMass);
        jt = std::fmin(jt, lim);
        b.vel = VAdd(b.vel, VScale(tdir, jt * b.invMass));
        b.angVel = VAdd(b.angVel, VScale(BodyInvInertia(b, R, rt), jt));
      }
    }
    if (contacts > 0) {
      // Snow gives: push the body out of the ground gradually rather than
      // snapping, which also lets heavy pieces sink a little as they settle.
      b.pos.y += deepest * std::fmin(0.6f, 6.0f * dt) * 4.0f;
      b.vel.x *= 1.0f - 1.5f * dt;
      b.vel.z *= 1.0f - 1.5f * dt;
      if (VLen(b.vel) < 0.25f && VLen(b.angVel) < 0.5f) b.stillT += dt; else b.stillT = 0.0f;
      if (b.stillT > 0.7f) { b.asleep = true; b.vel = V3(0, 0, 0); b.angVel = V3(0, 0, 0); }
    } else {
      b.stillT = 0.0f;
    }
  }
}

static void SimulateBodiesTo(float t) {
  if (t < gSimTime) {
    // Seeking backwards (replay): restore every body and start again.
    for (Body &b : gBodies) { b.pos = b.pos0; b.q = b.q0; b.vel = b.vel0; b.angVel = b.angVel0; b.asleep = false; b.stillT = 0.0f; }
    gSimTime = 0.0f;
  }
  const float dt = 1.0f / 90.0f;
  while (gSimTime < t - 1e-6f) {
    float step = std::fmin(dt, t - gSimTime);
    for (Body &b : gBodies) {
      if (b.asleep) continue;
      if (gSimTime < b.breakT && gSimTime + step >= b.breakT) {
        // The piece is loose from this instant; before it hangs in place.
        b.pos = b.pos0; b.q = b.q0;
      }
      if (gSimTime < b.breakT) continue;
      SimStepBody(b, step);
    }
    gSimTime += step;
  }
}

// Launch impulse a blast gives a piece at distance d from its centre.
static void BlastLaunch(Body &b, const Explosion &ex, const Vec3 &outN, bool big, float dist,
                        int seed) {
  float h1 = Hash01(seed, 17, 811), h2 = Hash01(seed, 23, 812);
  float h3 = Hash01(seed, 29, 813), h4 = Hash01(seed, 31, 814);
  float radial = ClampF(1.0f - dist / (big ? 70.0f : 40.0f), 0.25f, 1.0f);
  Vec3 d = VSub(b.pos0, ex.pos);
  float dl = VLen(d);
  Vec3 dn = dl > 0.01f ? VScale(d, 1.0f / dl) : V3(0.0f, 1.0f, 0.0f);
  // Pieces peel away from the blast, pushed also by the face they sat on and
  // lifted by the fireball's updraught; a random sideways component keeps the
  // spray from looking radial.
  Vec3 dir = VNorm(VAdd(VAdd(dn, VScale(outN, 0.55f)), V3(0.0f, 0.30f, 0.0f)));
  Vec3 tangH{-d.z, 0.0f, d.x};
  float tl = std::sqrt(tangH.x * tangH.x + tangH.z * tangH.z);
  Vec3 tang = tl > 1e-3f ? VScale(tangH, 1.0f / tl) : V3(1.0f, 0.0f, 0.0f);
  float speed = big ? (22.0f + 22.0f * h1) : (9.0f + 9.0f * h1) * (0.6f + 0.4f * ex.strength);
  b.vel0 = VAdd(VScale(dir, speed * radial * (0.65f + 0.5f * h4)),
                VAdd(V3(0.0f, (big ? 6.0f + 8.0f * h2 : 2.0f + 4.0f * h2) * radial, 0.0f),
                     VScale(tang, (h3 - 0.5f) * speed * 0.8f * radial)));
  b.angVel0 = V3((h1 - 0.5f) * (big ? 10.0f : 7.0f) * radial,
                 (h2 - 0.5f) * (big ? 8.0f : 5.5f) * radial,
                 (h3 - 0.5f) * (big ? 12.0f : 8.0f) * radial);
  b.vel = b.vel0;
  b.angVel = b.angVel0;
}

// Give a body the corners of a box in its own frame.
static void BodyBoxCorners(Body &b) {
  b.cFirst = (int)gCorners.size();
  b.cCount = 8;
  for (int k = 0; k < 8; k++) {
    gCorners.push_back(V3(((k & 1) ? 1.0f : -1.0f) * b.half.x, ((k & 2) ? 1.0f : -1.0f) * b.half.y,
                          ((k & 4) ? 1.0f : -1.0f) * b.half.z));
  }
}

// Turn the hangar chunks, the levelled hangar's steel and the debris of every
// blast into bodies with their break times and launch velocities.
static void BuildBodies() {
  gBodies.clear();
  gCorners.clear();
  gMembers.clear();
  const Vec3 steel{0.30f, 0.32f, 0.34f};

  // Hangar chunks. The inner blast of the left hangar tears the sheets within
  // its reach; any other blast tears the cladding next to it; the huge blast
  // takes the rest of Hangar B whole.
  gChunkBody.assign(gChunks.size(), -1);
  for (size_t k = 0; k < gChunks.size(); k++) {
    const std::vector<int> &mem = gChunks[k];
    const int ev = gHangarPanels[mem[0]].ev;
    Vec3 c{0.0f, 0.0f, 0.0f};
    for (int i : mem) c = VAdd(c, gHangarPanels[i].pos);
    c = VScale(c, 1.0f / (float)mem.size());
    int pickEv = -1;
    float best = 1e9f, pickDist = 0.0f;
    for (int e = 0; e < kExplosionCount; e++) {
      float d = VLen(VSub(c, kExplosions[e].pos));
      float R = (ev == 2 && e == kBigBlast) ? 1e9f
              : ((e == 1) ? 10.5f : 6.0f + 5.0f * kExplosions[e].strength);
      if (d < R && kExplosions[e].t < best) { best = kExplosions[e].t; pickEv = e; pickDist = d; }
    }
    if (pickEv < 0) continue;
    Body b;
    b.first = (int)gMembers.size();
    b.count = (int)mem.size();
    Vec3 bb{0.0f, 0.0f, 0.0f};
    Vec3 outN{0.0f, 0.0f, 0.0f};
    b.cFirst = (int)gCorners.size();
    for (int i : mem) {
      gMembers.push_back(i);
      const HangarPanel &p = gHangarPanels[i];
      outN = VAdd(outN, Vec3{p.rot0[4], p.rot0[5], p.rot0[6]});
      // The sheet's four corners, crumpled into the chunk's frame.
      for (int k2 = 0; k2 < 4; k2++) {
        Vec3 lc{((k2 & 1) ? 1.0f : -1.0f) * p.half.x, 0.0f, ((k2 & 2) ? 1.0f : -1.0f) * p.half.z};
        Vec3 wc = VAdd(p.offPos, V3(p.offRot[0] * lc.x + p.offRot[1] * lc.y + p.offRot[2] * lc.z,
                                     p.offRot[3] * lc.x + p.offRot[4] * lc.y + p.offRot[5] * lc.z,
                                     p.offRot[6] * lc.x + p.offRot[7] * lc.y + p.offRot[8] * lc.z));
        gCorners.push_back(wc);
        bb = V3(std::fmax(bb.x, std::fabs(wc.x)), std::fmax(bb.y, std::fabs(wc.y)),
                std::fmax(bb.z, std::fabs(wc.z)));
      }
    }
    b.cCount = b.count * 4;
    b.half = V3(std::fmax(bb.x, 0.2f), std::fmax(bb.y, 0.05f), std::fmax(bb.z, 0.2f));
    BodySetInertia(b, 15.0f * (float)mem.size());
    b.pos0 = c;
    b.pos = c;
    b.drag = 0.05f;
    b.rest = 0.15f;
    b.fric = 0.85f;
    const Explosion &ex = kExplosions[pickEv];
    b.breakT = ex.t + 0.03f + pickDist * 0.0045f + Hash01((int)k, 3, 820) * 0.05f;
    BlastLaunch(b, ex, VNorm(outN), pickEv == kBigBlast, pickDist, (int)k * 7 + 1);
    gBodies.push_back(b);
    gChunkBody[k] = (int)gBodies.size() - 1;
  }

  // Steel ribs and purlins of the levelled hangar: heavy, low drag, so they
  // travel far and hit the snow hard.
  for (size_t i = 0; i < gBeamSpecs.size(); i++) {
    const BeamSpec &sp = gBeamSpecs[i];
    Body b;
    b.half = sp.half;
    b.col = VScale(steel, 0.92f + 0.16f * Hash01((int)i, 3, 830));
    b.mat = 2.0f;
    b.pos0 = sp.pos;
    b.pos = sp.pos;
    b.q0 = QuatFromAxes(sp.ex, sp.ey, sp.ez);
    b.q = b.q0;
    BodyBoxCorners(b);
    float vol = 8.0f * sp.half.x * sp.half.y * sp.half.z;
    BodySetInertia(b, 7850.0f * vol * 0.22f);
    b.drag = 0.012f;
    b.rest = 0.22f;
    b.fric = 0.6f;
    float d = VLen(VSub(sp.pos, kExplosions[kBigBlast].pos));
    b.breakT = kExplosions[kBigBlast].t + 0.02f + d * 0.003f;
    BlastLaunch(b, kExplosions[kBigBlast], V3(0.0f, 1.0f, 0.0f), true, d, (int)i * 13 + 5);
    gBodies.push_back(b);
  }

  // Debris of every blast: torn plate, splintered planks and lumps of frozen
  // ground, in irregular sizes rather than neat cubes.
  for (int e = 0; e < kExplosionCount; e++) {
    const bool huge = (e == kBigBlast);
    const int pieces = huge ? 70 : 36;
    const float boost = huge ? 1.6f : 1.0f;
    for (int k = 0; k < pieces; k++) {
      float h1 = Hash01(e * 41 + k, 2, 701), h2 = Hash01(e * 41 + k, 4, 702), h3 = Hash01(e * 41 + k, 6, 703);
      float h4 = Hash01(e * 41 + k, 8, 704);
      Body b;
      int kind = k % 5;
      if (kind == 0) {        // steel plate
        b.half = V3(0.18f + 0.35f * h1, 0.012f, 0.20f + 0.45f * h2);
        b.col = VScale(V3(0.24f, 0.25f, 0.27f), 0.7f + 0.6f * h3);
        b.mat = 2.0f;
      } else if (kind == 1) { // plank
        b.half = V3(0.05f + 0.06f * h1, 0.02f + 0.015f * h2, 0.35f + 0.6f * h3);
        b.col = VScale(V3(0.30f, 0.22f, 0.14f), 0.75f + 0.5f * h4);
        b.mat = 5.0f;
      } else {                // lump of frozen ground or concrete
        b.half = V3(0.08f + 0.22f * h1, 0.06f + 0.14f * h2, 0.09f + 0.20f * h3);
        b.col = VScale(V3(0.26f, 0.26f, 0.27f), 0.6f + 0.7f * h4);
        b.mat = 3.0f;
      }
      float ang = h1 * 6.2831853f;
      float rad = h2 * 1.6f;
      b.pos0 = VAdd(kExplosions[e].pos, V3(std::cos(ang) * rad, 0.3f + 0.7f * h3, std::sin(ang) * rad));
      b.pos = b.pos0;
      b.q0 = QuatNormalize(Quat{h1 - 0.5f, h2 - 0.5f, h3 - 0.5f, 1.0f});
      b.q = b.q0;
      BodyBoxCorners(b);
      BodySetInertia(b, 12.0f + 50.0f * h1 * h2);
      b.drag = 0.03f;
      b.rest = 0.30f;
      b.fric = 0.7f;
      b.breakT = kExplosions[e].t + 0.01f + 0.02f * h4;
      float horiz = (4.0f + 11.0f * h2) * boost;
      b.vel0 = V3(std::cos(ang) * horiz, (8.0f + 14.0f * h3) * boost, std::sin(ang) * horiz);
      b.angVel0 = V3((h1 - 0.5f) * 24.0f, (h2 - 0.5f) * 18.0f, (h3 - 0.5f) * 24.0f);
      b.vel = b.vel0;
      b.angVel = b.angVel0;
      gBodies.push_back(b);
    }
  }
  gSimTime = 0.0f;
}

static void PushCubeRecord(std::vector<float> &rec, const Mat4 &m, const Vec3 &col,
                           float mat, float emissive = 0.0f, bool localFrame = true) {
  size_t base = rec.size();
  rec.resize(base + 24);
  float *r = &rec[base];
  for (int k = 0; k < 16; k++) r[k] = m[k];
  r[16] = col.x; r[17] = col.y; r[18] = col.z; r[19] = 0.0f;
  // Local-frame flag: the surface shader lays the material out in the box's
  // own axes (metres), so corrugation and planks keep their scale.
  r[20] = mat; r[21] = emissive; r[22] = 0.0f; r[23] = localFrame ? 1.0f : 0.0f;
}

static void GatherDynamicCubes(float t, std::vector<float> &cubeRec) {
  cubeRec.clear();
  // Snowmobile removed: explosions are ground artillery impacts.
  (void)t;

  // Skip the heavy 12-second physics catch-up during the warm-up frame.
  if (!gWarmRender) SimulateBodiesTo(t);

  // Hangar cladding: sheets that never break loose stay on the frame; the
  // others ride on their chunk's body, each at its own offset in the chunk.
  float R[9], m9[9];
  for (const HangarPanel &p : gHangarPanels) {
    Mat4 m;
    int bi = (p.chunk >= 0) ? gChunkBody[p.chunk] : -1;
    if (bi < 0 || t < gBodies[bi].breakT) {
      m = p.rot0;
    } else {
      const Body &b = gBodies[bi];
      QuatToMat3(b.q, R);
      for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
          m9[r * 3 + c] = R[r * 3] * p.offRot[c] + R[r * 3 + 1] * p.offRot[3 + c] + R[r * 3 + 2] * p.offRot[6 + c];
      Vec3 tp = VAdd(b.pos, Mat3MulVec(R, p.offPos));
      for (int c = 0; c < 3; c++) {
        float e = (c == 0) ? p.half.x * 2.0f : (c == 1) ? p.half.y * 2.0f : p.half.z * 2.0f;
        for (int r = 0; r < 3; r++) m[c * 4 + r] = m9[r * 3 + c] * e;
      }
      m[12] = tp.x; m[13] = tp.y; m[14] = tp.z; m[15] = 1.0f;
    }
    Vec3 ext = VScale(p.half, 2.0f);
    const float e[3] = {ext.x, ext.y, ext.z};
    for (int c = 0; c < 3; c++) {
      m[c * 4 + 0] *= e[c]; m[c * 4 + 1] *= e[c]; m[c * 4 + 2] *= e[c];
    }
    if (bi < 0 || t < gBodies[bi].breakT) {
      m[12] = p.pos.x; m[13] = p.pos.y; m[14] = p.pos.z; m[15] = 1.0f;
    }
    PushCubeRecord(cubeRec, m, p.col, p.mat);
  }

  // Loose steel and debris: one box each.
  static int dbg = 0;
  if (dbg == 0 && getenv("ELECTROBENCH_DEBUG_BODIES")) {
    dbg = 1;
    int shown = 0;
    for (const Body &b : gBodies) {
      if (b.first >= 0 || shown >= 3) continue;
      shown++;
      float R[9]; QuatToMat3(b.q, R);
      std::fprintf(stderr, "body t=%.2f breakT=%.2f pos=(%.2f %.2f %.2f) q=(%.3f %.3f %.3f %.3f) Rcol2=(%.2f %.2f %.2f) half=(%.2f %.2f %.2f)\n",
                   t, b.breakT, b.pos.x, b.pos.y, b.pos.z, b.q.x, b.q.y, b.q.z, b.q.w, R[2], R[5], R[8], b.half.x, b.half.y, b.half.z);
    }
  }
  for (const Body &b : gBodies) {
    if (b.first >= 0) continue;
    Mat4 m;
    QuatToMat3(b.q, R);
    const float e[3] = {b.half.x * 2.0f, b.half.y * 2.0f, b.half.z * 2.0f};
    for (int c = 0; c < 3; c++) {
      for (int r = 0; r < 3; r++) m[c * 4 + r] = R[r * 3 + c] * e[c];
      m[c * 4 + 3] = 0.0f;
    }
    m[12] = b.pos.x; m[13] = b.pos.y; m[14] = b.pos.z; m[15] = 1.0f;
    PushCubeRecord(cubeRec, m, b.col, b.mat);
  }
}

static void BuildContactTexture() {
  std::vector<unsigned char> data((size_t)kContactSize * kContactSize, 255);
  for (int iz = 0; iz < kContactSize; iz++) {
    float z = kContactMinZ + ((float)iz + 0.5f) / (float)kContactSize * (kContactMaxZ - kContactMinZ);
    for (int ix = 0; ix < kContactSize; ix++) {
      float x = kContactMinX + ((float)ix + 0.5f) / (float)kContactSize * (kContactMaxX - kContactMinX);
      float ao = 1.0f;
      for (const ContactFoot &f : gContacts) {
        float dx = x - f.x, dz = z - f.z;
        float lx = dx * f.cs + dz * f.sn;
        float lz = -dx * f.sn + dz * f.cs;
        float outside;
        bool inside;
        if (f.round) {
          float d = std::sqrt(lx * lx + lz * lz) - f.hx;
          inside = d < 0.0f;
          outside = std::fmax(d, 0.0f);
        } else {
          float qx = std::fmax(std::fabs(lx) - f.hx, 0.0f);
          float qz = std::fmax(std::fabs(lz) - f.hz, 0.0f);
          inside = (qx == 0.0f && qz == 0.0f);
          outside = std::sqrt(qx * qx + qz * qz);
        }
        float fall = 1.0f - SmoothStepF(0.0f, f.radius, outside);
        float a = inside ? f.strength : f.strength * fall;
        ao *= 1.0f - a;
      }
      data[(size_t)iz * kContactSize + ix] = (unsigned char)(ClampF(ao, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
  }
  glGenTextures(1, &gContactTex);
  glBindTexture(GL_TEXTURE_2D, gContactTex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kContactSize, kContactSize, 0, GL_RED,
               GL_UNSIGNED_BYTE, data.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// ------------------------------------------------------------------ setup
static void Setup() {
  gStats.Reset();
  gGpu.Init();
  BuildTreeInstances();

  // Terrain and merged airbase mesh.
  MeshData terrain, world, pineNear, pineFar, cube;
  BuildTerrainMesh(terrain);
  AddWorldProps(world);
  BuildHangarPanels();
  BuildBodies();
  BuildContactTexture();
  BuildPineMesh(pineNear, true);
  BuildPineMesh(pineFar, false);
  BuildCubeMesh(cube);

  gTerrainMesh = CreateSurfaceMesh(terrain, 24 * sizeof(float));
  gWorldMesh = CreateSurfaceMesh(world, 24 * sizeof(float));
  const size_t treeCap = std::fmax((size_t)1, gTrees.size()) * 24 * sizeof(float);
  gTreeNearMesh = CreateSurfaceMesh(pineNear, treeCap);
  gTreeFarMesh = CreateSurfaceMesh(pineFar, treeCap);
  gCubeMesh = CreateSurfaceMesh(cube, 1024 * 24 * sizeof(float));

  Mat4 ident;
  Mat4Identity(ident);
  UploadStaticInstance(gTerrainMesh.instVbo, ident, V3(1, 1, 1), 0.0f, -1.0f, 0.0f);
  UploadStaticInstance(gWorldMesh.instVbo, ident, V3(1, 1, 1), 0.0f, -1.0f, 0.0f);
  // Every tree in one record list; the shadow pass uploads it to the cheap
  // far-LOD buffer each frame, the main pass uploads culled near/far lists.
  {
    gTreeShadowRec.assign(gTrees.size() * 24, 0.0f);
    for (size_t i = 0; i < gTrees.size(); i++) {
      const TreeInst &t = gTrees[i];
      Mat4 m = MakeModel(t.pos, t.yaw, 0.0f, 0.0f, V3(t.scale, t.scale, t.scale));
      float *r = &gTreeShadowRec[i * 24];
      for (int k = 0; k < 16; k++) r[k] = m[k];
      r[16] = 0.82f + 0.32f * t.seed;
      r[17] = 0.86f + 0.28f * t.seed;
      r[18] = 0.80f + 0.32f * t.seed;
      r[19] = t.seed;
      r[20] = -1.0f; r[21] = 0.0f; r[22] = 0.0f; r[23] = 0.0f;
    }
  }

  // Fullscreen triangle VAO for sky, fog and post-style passes.
  glGenVertexArrays(1, &gFullVao);
  glGenBuffers(1, &gFullEbo);
  glBindVertexArray(gFullVao);
  static const unsigned int fullIdx[3] = {0u, 1u, 2u};
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gFullEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(fullIdx), fullIdx, GL_STATIC_DRAW);
  glBindVertexArray(0);

  // HUD glyph batches.
  gFontTex = LoadHudFontTexture();
  glGenVertexArrays(1, &gHudVao);
  glGenBuffers(1, &gHudVbo);
  glGenBuffers(1, &gHudEbo);
  glGenBuffers(1, &gHudInstVbo);
  glBindVertexArray(gHudVao);
  static const float unitQuad[16] = {0, 0, 0, 0, 1, 0, 1, 0, 1, 1, 1, 1, 0, 1, 0, 1};
  static const unsigned int quadIdx[6] = {0, 1, 2, 0, 2, 3};
  glBindBuffer(GL_ARRAY_BUFFER, gHudVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(unitQuad), unitQuad, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gHudEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(quadIdx), quadIdx, GL_STATIC_DRAW);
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
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(4 * sizeof(float)));
  glVertexAttribDivisor(3, 1);
  glBindVertexArray(0);

  // Billboard VAOs for smoke/fire/snow.
  auto InitBillboardVao = [](GLuint &vao, GLuint &vbo, GLuint &ebo, GLuint &instVbo,
                             size_t instCapacity, bool instanced) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ebo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(unitQuad), unitQuad, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(quadIdx), quadIdx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
    if (instanced) {
      glGenBuffers(1, &instVbo);
      glBindBuffer(GL_ARRAY_BUFFER, instVbo);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)instCapacity, nullptr, GL_DYNAMIC_DRAW);
      glEnableVertexAttribArray(2);
      glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)0);
      glVertexAttribDivisor(2, 1);
      glEnableVertexAttribArray(3);
      glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)(3 * sizeof(float)));
      glVertexAttribDivisor(3, 1);
      glEnableVertexAttribArray(4);
      glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float), (void *)(7 * sizeof(float)));
      glVertexAttribDivisor(4, 1);
    }
    glBindVertexArray(0);
  };
  InitBillboardVao(gSmokeVao, gSmokeVbo, gSmokeEbo, gSmokeInstVbo, 2400 * 12 * sizeof(float), true);
  InitBillboardVao(gFxVao, gFxVbo, gFxEbo, gFxInstVbo, 900 * 12 * sizeof(float), true);
  GLuint noInst = 0;
  InitBillboardVao(gSnowVao, gSnowVbo, gSnowEbo, noInst, 0, false);

  // Trail texture.
  glGenTextures(1, &gTrailTex);
  glBindTexture(GL_TEXTURE_2D, gTrailTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kTrailW, kTrailH, 0, GL_RED, GL_UNSIGNED_BYTE, gTrailData);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  // Shader programs.
  gSkyProg = LinkProgram(resolveAssetPath("shaders/cliff/sky_vert.glsl").c_str(),
                         resolveAssetPath("shaders/cliff/sky_frag.glsl").c_str());
  gSurfaceProg = LinkProgram(resolveAssetPath("shaders/cliff/surface_vert.glsl").c_str(),
                             resolveAssetPath("shaders/cliff/surface_frag.glsl").c_str());
  gShadowProg = LinkProgram(resolveAssetPath("shaders/cliff/shadow_vert.glsl").c_str(),
                            resolveAssetPath("shaders/cliff/shadow_frag.glsl").c_str());
  gSmokeProg = LinkProgram(resolveAssetPath("shaders/cliff/smoke_vert.glsl").c_str(),
                           resolveAssetPath("shaders/cliff/smoke_frag.glsl").c_str());
  gFxProg = LinkProgram(resolveAssetPath("shaders/cliff/fx_vert.glsl").c_str(),
                        resolveAssetPath("shaders/cliff/fx_frag.glsl").c_str());
  gSnowProg = LinkProgram(resolveAssetPath("shaders/cliff/snow_vert.glsl").c_str(),
                          resolveAssetPath("shaders/cliff/snow_frag.glsl").c_str());
  gFogProg = LinkProgram(resolveAssetPath("shaders/cliff/fog_vert.glsl").c_str(),
                         resolveAssetPath("shaders/cliff/fog_frag.glsl").c_str());
  gSkyFillProg = LinkProgram(resolveAssetPath("shaders/cliff/sky_vert.glsl").c_str(),
                             resolveAssetPath("shaders/cliff/skyfill_frag.glsl").c_str());
  gHudProg = LinkProgram(resolveAssetPath("shaders/dusk/hud_vert.glsl").c_str(),
                         resolveAssetPath("shaders/dusk/hud_frag.glsl").c_str());

  // Shadow map: one static sun shadow pass covers terrain, airbase and pines.
  // 4096 over a 236 m square is 5.8 cm per texel, fine enough that the
  // blocker search can resolve contact-hardening penumbrae at the foot of a
  // pole or a hangar frame.
  glGenFramebuffers(1, &gShadowFbo);
  glGenTextures(1, &gShadowTex);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, kShadowSize, kShadowSize, 0,
               GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
  const float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
  glBindFramebuffer(GL_FRAMEBUFFER, gShadowFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gShadowTex, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  const bool shadowComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (shadowComplete) {
    Vec3 center = V3(0.0f, 4.0f, 0.0f);
    Vec3 lightEye = VAdd(center, VScale(kSunDir, 190.0f));
    Mat4 lightView;
    Mat4LookAt(lightView, lightEye, center, V3(0.0f, 1.0f, 0.0f));
    Mat4 lightProj;
    Mat4Ortho(lightProj, -118.0f, 118.0f, -118.0f, 118.0f, 2.0f, 420.0f);
    Mat4Multiply(gLightVP, lightProj, lightView);
    gShadowReady = true;
  }

  // Render target for the depth-limited volumetric blizzard pass.
  glGenFramebuffers(1, &gFogFbo);
  glGenTextures(1, &gFogDepth);
  glBindTexture(GL_TEXTURE_2D, gFogDepth);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0,
               GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindFramebuffer(GL_FRAMEBUFFER, gFogFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gFogDepth, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  // Storm sky texture (ray-marched once per frame) and its target.
  if (const char *s = std::getenv("ELECTROBENCH_SKYHALF")) gSkyHalfRes = std::atoi(s) != 0;
  {
    const int div = gSkyHalfRes ? 2 : 1;
    gSkyW = (gWindowWidth + div - 1) / div;
    gSkyH = (gWindowHeight + div - 1) / div;
    glGenTextures(1, &gSkyTex);
    glBindTexture(GL_TEXTURE_2D, gSkyTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, gSkyW, gSkyH, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &gSkyFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, gSkyFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gSkyTex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  // Environment cubemaps for image-based lighting (with mips for the
  // roughness-dependent specular lookup) and for aerial perspective.
  {
    glGenTextures(1, &gEnvTex);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvTex);
    for (int f = 0; f < 6; f++)
      glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA16F, kEnvSize, kEnvSize, 0,
                   GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glGenTextures(1, &gSkyEnvTex);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyEnvTex);
    for (int f = 0; f < 6; f++)
      glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA16F, kSkyEnvSize, kSkyEnvSize, 0,
                   GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glGenFramebuffers(1, &gEnvFbo);
  }

  // Camera and lens for the photoreal pass. Exposure is set per frame from
  // the sky's measured brightness (see RenderScene), so the frame keeps a
  // consistent key as the sun comes and goes behind the deck.
  gPostSettings = postproc::Settings{};
  gPostSettings.exposure = 0.90f;
  gPostSettings.bloom = 0.070f;
  gPostSettings.aberration = 0.0022f;
  gPostSettings.vignette = 0.26f;
  gPostSettings.grain = 0.010f;
  gPostSettings.flare = 0.55f;
  gPostSettings.threshold = 1.15f;
  gPostSettings.knee = 0.60f;
  gPostSettings.nearPlane = kNear;
  gPostSettings.farPlane = kFar;
  // Depth of field: a 35 mm lens at about f/4. The focus plane follows the
  // camera's look-at point; the far blur stays small so the ranges stay legible,
  // while flakes within a couple of metres of the lens bloom into bokeh discs.
  gPostSettings.dofStrength = 4.0f;
  gPostSettings.dofFar = 0.30f;
  gPostSettings.lensDirt = 0.55f;
  gPostSettings.saturation = 0.94f;
  gPostSettings.contrast = 1.06f;
  gPostSettings.lift[0] = 0.006f;
  gPostSettings.lift[1] = 0.009f;
  gPostSettings.lift[2] = 0.016f;
  gPostSettings.sharpen = 0.32f;
  // Custom supersampling: 4x linear (16 samples per pixel) by default, which is
  // what gives alpha-tested pine needles and cladding edges clean silhouettes.
  // ELECTROBENCH_SSAA overrides it (1 = no supersampling, 2 = four samples,
  // 3 or 4 = more); ELECTROBENCH_MSAA=4 selects hardware MSAA instead.
  int hdrSamples = 0;
  gPost.ssaaScale = 4;
  if (const char *s = std::getenv("ELECTROBENCH_SSAA")) {
    int v = std::atoi(s);
    if (v >= 1 && v <= 6) gPost.ssaaScale = v;
  }
  if (const char *s = std::getenv("ELECTROBENCH_MSAA")) hdrSamples = std::atoi(s);
  if (std::getenv("ELECTROBENCH_NOFX")) {
    gPostSettings.dofStrength = 0.0f;
    gPostSettings.sharpen = 0.0f;
    gPostSettings.lensDirt = 0.0f;
    gPostSettings.saturation = 1.0f;
    gPostSettings.contrast = 1.0f;
    gPostSettings.lift[0] = gPostSettings.lift[1] = gPostSettings.lift[2] = 0.0f;
  }
  if (postproc::Init(gPost, gWindowWidth, gWindowHeight, hdrSamples)) {
    if (gPost.ssaaPath)
      std::printf("Camera: HDR RGBA16F, custom %dx SSAA (%d samples/pixel), %d-level bloom, ACES composite\n",
                  gPost.ssaaScale, gPost.ssaaScale * gPost.ssaaScale, postproc::Pipeline::kLevels);
    else
      std::printf("Camera: HDR RGBA16F, %dx MSAA, %d-level bloom, ACES composite\n",
                  gPost.samples, postproc::Pipeline::kLevels);
  } else {
    std::printf("Camera: HDR target unavailable - drawing with the in-shader "
                "response curve\n");
  }
  std::fflush(stdout);

  ClearTrail();
  UploadTrailIfDirty();
}

// ------------------------------------------------------------ runtime gather
static bool FrustumVisible(const Mat4 &vp, const Vec3 &center, float radius) {
  // Column-major rows of the view-projection matrix.
  const Vec3 r0{vp[0], vp[4], vp[8]};
  const Vec3 r1{vp[1], vp[5], vp[9]};
  const Vec3 r2{vp[2], vp[6], vp[10]};
  const Vec3 r3{vp[3], vp[7], vp[11]};
  const float d0 = vp[12], d1 = vp[13], d2 = vp[14], d3 = vp[15];
  struct Plane { Vec3 n; float d; };
  const Plane planes[6] = {
      {VAdd(r3, r0), d3 + d0}, {VSub(r3, r0), d3 - d0},
      {VAdd(r3, r1), d3 + d1}, {VSub(r3, r1), d3 - d1},
      {VAdd(r3, r2), d3 + d2}, {VSub(r3, r2), d3 - d2},
  };
  for (const Plane &p : planes) {
    float len = VLen(p.n);
    if (len < 1e-6f) continue;
    if ((VDot(p.n, center) + p.d) / len < -radius) return false;
  }
  return true;
}

static void UploadCulledTrees(const Mat4 &vp, const Vec3 &eye) {
  gDrawnTreesNear = 0;
  gDrawnTreesFar = 0;
  std::vector<float> nearRec, farRec;
  nearRec.reserve(512 * 24);
  farRec.reserve(768 * 24);
  for (const TreeInst &t : gTrees) {
    float dist = VLen(VSub(t.pos, eye));
    if (dist > 310.0f) continue;
    float radius = 7.0f * t.scale;
    if (!FrustumVisible(vp, VAdd(t.pos, V3(0, 4.0f * t.scale, 0)), radius)) continue;
    bool nearLod = dist < 135.0f;
    std::vector<float> &rec = nearLod ? nearRec : farRec;
    Mat4 m = MakeModel(t.pos, t.yaw, 0.0f, 0.0f, V3(t.scale, t.scale, t.scale));
    size_t base = rec.size();
    rec.resize(base + 24);
    float *r = &rec[base];
    for (int k = 0; k < 16; k++) r[k] = m[k];
    r[16] = 0.82f + 0.32f * t.seed;
    r[17] = 0.86f + 0.28f * t.seed;
    r[18] = 0.80f + 0.32f * t.seed;
    r[19] = t.seed;
    r[20] = -1.0f; r[21] = 0.0f; r[22] = 0.0f;
    // Far-LOD cards are drawn solid (mode 2): at that distance the needles
    // are sub-pixel and the cut-out would only alias.
    r[23] = nearLod ? 0.0f : 2.0f;
    if (nearLod) gDrawnTreesNear++; else gDrawnTreesFar++;
  }
  auto Upload = [](GLuint vbo, const std::vector<float> &rec) {
    if (rec.empty()) return;
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(rec.size() * sizeof(float)), rec.data());
  };
  Upload(gTreeNearMesh.instVbo, nearRec);
  Upload(gTreeFarMesh.instVbo, farRec);
}

struct SmokeInst {
  Vec3 center; float size, rot, alpha, seed; float kind; Vec3 tint;
};
struct FxInst {
  Vec3 center; float size, rot, alpha, seed; float kind; Vec3 tint;
};

static void AddLight(const Vec3 &pos, float radius, const Vec3 &color) {
  if (gLightCount >= kMaxLights) return;
  int i = gLightCount++;
  gLightPos[i * 4 + 0] = pos.x;
  gLightPos[i * 4 + 1] = pos.y;
  gLightPos[i * 4 + 2] = pos.z;
  gLightPos[i * 4 + 3] = radius;
  gLightCol[i * 3 + 0] = color.x;
  gLightCol[i * 3 + 1] = color.y;
  gLightCol[i * 3 + 2] = color.z;
}

static void GatherLights(float t, const Vec3 &snowPos) {
  gLightCount = 0;
  // Persistent warm apron and tower lamps.
  AddLight(V3(25.0f, 14.0f, -52.0f), 30.0f, VScale(V3(1.0f, 0.60f, 0.28f), 5.5f));
  AddLight(V3(-10.0f, 7.0f, -26.0f), 26.0f, VScale(V3(1.0f, 0.66f, 0.34f), 4.0f));
  AddLight(V3(46.0f, 7.0f, 12.0f), 26.0f, VScale(V3(1.0f, 0.66f, 0.34f), 4.0f));

  // Explosion flashes and lingering burning wreck light.
  for (int e = 0; e < kExplosionCount; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 10.0f) continue;
    float flash = std::exp(-age * 2.6f);
    float fire = SmoothStepF(0.0f, 0.15f, age) * std::exp(-age * 0.42f);
    float flick = 0.84f + 0.16f * std::sin(t * 21.0f + (float)e * 1.7f);
    float intensity = (flash * 32.0f + fire * 5.2f * flick) * kExplosions[e].strength;
    if (intensity < 0.15f) continue;
    AddLight(VAdd(kExplosions[e].pos, V3(0.0f, 1.8f, 0.0f)),
             kExplosions[e].radius * (1.25f + 0.45f * flash),
             VScale(V3(1.0f, 0.40f + 0.14f * fire, 0.10f + 0.06f * fire), intensity));
  }

}

static void GatherSmokeAndFx(float t, const Vec3 &eye, std::vector<SmokeInst> &smoke,
                             std::vector<FxInst> &fx) {
  smoke.clear();
  fx.clear();
  // Smoke grenades: 84 puffs each, emitted over 4.2 s, 8.2 s lifetime.
  for (int g = 0; g < kGrenadeCount; g++) {
    for (int k = 0; k < 84; k++) {
      float emitT = kGrenades[g].t + (float)k / 84.0f * 4.2f;
      float age = t - emitT;
      if (age <= 0.0f || age > 8.2f) continue;
      float s1 = Hash01(g * 97 + k, 13, 301);
      float s2 = Hash01(g * 97 + k, 17, 302);
      float s3 = Hash01(g * 97 + k, 19, 303);
      float s4 = Hash01(g * 97 + k, 23, 304);
      Vec3 origin = kGrenades[g].pos;
      Vec3 vel{(s1 - 0.5f) * 1.4f, 0.70f + s2 * 0.85f, (s3 - 0.5f) * 1.3f};
      Vec3 wind{2.7f, 0.10f, 0.85f};
      Vec3 p = VAdd(origin, VScale(vel, age));
      p = VAdd(p, VScale(wind, age * (0.88f + 0.30f * s4)));
      p.x += std::sin(s1 * 17.0f + age * 0.75f) * age * 0.42f;
      p.z += std::cos(s3 * 13.0f + age * 0.65f) * age * 0.42f;
      p.y += age * age * 0.050f;
      SmokeInst si;
      si.center = p;
      si.size = 0.72f + age * (1.35f + 0.35f * s4) + s4 * 0.60f;
      si.rot = s2 * 6.2831853f + age * 0.09f * (s1 - 0.5f);
      si.alpha = SmoothStepF(0.0f, 0.42f, age) * (1.0f - SmoothStepF(5.2f, 8.2f, age)) * 0.40f;
      si.seed = s1;
      si.kind = 0.0f;
      si.tint = V3(0.30f + 0.04f * s4, 0.32f + 0.04f * s4, 0.36f + 0.03f * s4);
      smoke.push_back(si);
    }
  }
  // Explosion smoke columns: dark puffs per blast, rolling with the wind. The
  // huge blast gets more, bigger and faster puffs so it dwarfs the rest.
  for (int e = 0; e < kExplosionCount; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 8.5f) continue;
    bool huge = (e == kBigBlast);
    int puffCount = huge ? 110 : (e == 1 ? 84 : 50);
    float boost = huge ? 1.75f : 1.0f;
    float column = (e == 1) ? 1.75f : 1.0f;
    float strengthSize = 0.80f + 0.20f * kExplosions[e].strength;
    for (int k = 0; k < puffCount; k++) {
      float s1 = Hash01(e * 71 + k, 29, 401);
      float s2 = Hash01(e * 71 + k, 31, 402);
      float s3 = Hash01(e * 71 + k, 37, 403);
      float s4 = Hash01(e * 71 + k, 41, 404);
      Vec3 base = kExplosions[e].pos;
      Vec3 vel{(s1 - 0.5f) * 7.2f * boost, (1.8f + s2 * 4.6f) * boost * column, (s3 - 0.5f) * 7.2f * boost};
      Vec3 wind{3.2f, 0.12f, 1.0f};
      Vec3 p = VAdd(base, VScale(vel, std::fmin(age, 2.6f)));
      p = VAdd(p, VScale(wind, age * 0.62f));
      p.y += age * (1.05f + 0.45f * s1) * (0.65f + 0.45f * kExplosions[e].strength);
      p.x += std::sin(s3 * 11.0f + age * 0.6f) * age * 0.55f * boost;
      p.z += std::cos(s1 * 9.0f + age * 0.5f) * age * 0.55f * boost;
      float fadeStart = 4.6f + s2 * 1.6f;
      SmokeInst si;
      si.center = p;
      si.size = (1.65f + age * (2.35f + s4 * 1.45f) + (float)(k % 5) * 0.24f) *
                (huge ? 1.85f : strengthSize);
      si.rot = s3 * 6.2831853f + age * 0.14f * (s1 - 0.5f);
      float puffAlpha = huge ? 0.56f : 0.78f;
      // The soot column forms as the fireball cools: for the first half second
      // the blast is still fire, and the smoke rolls out of it afterwards.
      float sootDelay = huge ? 0.75f : 0.45f;
      si.alpha = SmoothStepF(sootDelay, sootDelay + 1.1f, age) * (1.0f - SmoothStepF(fadeStart, 8.5f, age)) * puffAlpha;
      si.seed = s2;
      si.kind = 1.0f;
      // Soot is dark, but not black: warm dark grey-brown, lighter for the
      // huge blast that tears up more of the snow-covered ground.
      float shade = (huge ? 0.21f : 0.15f) + 0.08f * s4;
      si.tint = V3(shade, shade * 0.92f, shade * 0.84f);
      smoke.push_back(si);
    }

    // Snow kicked up from the ground by the blast front.
    if (age >= 0.0f && age < 2.6f) {
      for (int k = 0; k < 16; k++) {
        float s1 = Hash01(e * 67 + k, 43, 451);
        float s2 = Hash01(e * 67 + k, 47, 452);
        float s3 = Hash01(e * 67 + k, 53, 453);
        float s4 = Hash01(e * 67 + k, 59, 454);
        float ang = s1 * 6.2831853f;
        float sp = 2.4f + 5.2f * s2;
        Vec3 base = kExplosions[e].pos;
        Vec3 p{base.x + std::cos(ang) * sp * age, base.y + 0.35f + (0.45f + s3 * 0.8f) * age * 1.2f - 0.30f * age * age,
               base.z + std::sin(ang) * sp * age};
        float ground = TerrainHeight(p.x, p.z) + 0.75f;
        if (p.y < ground) p.y = ground;
        SmokeInst si;
        si.center = p;
        si.size = 1.0f + age * (2.6f + 0.9f * s4) + s4 * 0.6f;
        si.rot = s3 * 6.2831853f + age * 0.15f * (s1 - 0.5f);
        si.alpha = SmoothStepF(0.0f, 0.15f, age) * (1.0f - SmoothStepF(1.0f, 2.6f, age)) * 0.28f;
        si.seed = s1;
        si.kind = 2.0f;
        si.tint = V3(0.82f, 0.88f, 0.96f);
        smoke.push_back(si);
      }
    }

    // Fireball, shock front and embers for 4 s after the blast.
    if (age >= 0.0f && age < 4.0f) {
      float fade = 1.0f - SmoothStepF(1.25f, 3.1f, age);
      bool huge = (e == kBigBlast);
      int fireCount = huge ? 18 : (e == 1 ? 16 : 6);
      float boost = huge ? 1.7f : 1.0f;
      float strengthRad = 0.75f + 0.25f * kExplosions[e].strength;
      float strengthSize = 0.55f + 0.45f * kExplosions[e].strength;
      for (int k = 0; k < fireCount; k++) {
        if (fade <= 0.001f) continue;
        float s1 = Hash01(e * 23 + k, 7, 501);
        float s2 = Hash01(e * 23 + k, 11, 502);
        float s3 = Hash01(e * 23 + k, 13, 503);
        float ang = s1 * 6.2831853f;
        float rad = (0.75f + 1.30f * s2) * (0.55f + age * 1.0f) * boost * strengthRad;
        Vec3 wind{2.0f, 0.0f, 0.7f};
        // The left-hangar blast is born inside the building: its fire starts
        // at mid-height and climbs fast through the roof.
        float fireBaseY = (e == 1) ? 3.0f : 0.90f;
        float fireRise = (e == 1) ? 2.6f : 1.0f;
        FxInst f;
        f.center = VAdd(kExplosions[e].pos,
                        VAdd(V3(std::cos(ang) * rad,
                                fireBaseY + age * (1.5f + 1.2f * s3) * fireRise + s2 * 1.2f,
                                std::sin(ang) * rad),
                             VScale(wind, age * 0.45f)));
        f.size = (3.3f + age * 5.4f) * (0.60f + 0.42f * s2) *
                 strengthSize * (huge ? 1.55f : 1.0f) * (e == 1 ? 1.35f : 1.0f);
        f.rot = s3 * 6.2831853f + age * (0.55f + s1 * 0.7f);
        f.alpha = fade * (0.58f + 0.25f * s1);
        f.seed = s1;
        f.kind = 0.0f;
        f.tint = V3(1.0f, 0.74f + 0.12f * s2, 0.42f + 0.12f * s3);
        fx.push_back(f);
      }
      // The left-hangar blast holds a long, big core flash in the middle of
      // the building, then a tall flame column climbs out through the roof.
      // The white-hot core: a 2,000 kg bomb's fireball is some twenty metres
      // across within a tenth of a second and stays incandescent for over half
      // a second before it cools to smoke.
      float flashDur = (e == 1) ? 0.60f : 0.38f;
      if (age < flashDur) {
        FxInst c;
        float flashY = (e == 1) ? 3.2f + age * 4.0f : 1.4f + age * 1.6f;
        c.center = VAdd(kExplosions[e].pos, V3(0.0f, flashY, 0.0f));
        c.size = ((e == 1 ? 4.4f : 2.6f) + age * (e == 1 ? 6.0f : 4.4f)) *
                 (0.6f + 0.4f * kExplosions[e].strength) * (huge ? 1.6f : 1.0f);
        c.rot = 0.3f + age * 0.4f;
        c.alpha = std::pow(1.0f - age / flashDur, 2.6f) * 0.85f;
        c.seed = 0.73f;
        c.kind = 0.0f;
        c.tint = V3(1.0f, 0.88f, 0.68f);
        fx.push_back(c);
      }
      if (e == 1 && fade > 0.001f) {
        for (int k = 0; k < 5; k++) {
          float sk = Hash01(23 + k, 17, 521);
          float sk2 = Hash01(23 + k, 19, 522);
          FxInst f;
          float ang = sk * 6.2831853f;
          float rad = 1.2f + 1.8f * sk2;
          f.center = VAdd(kExplosions[e].pos,
                          V3(std::cos(ang) * rad,
                             2.6f + age * (4.2f + 1.2f * sk) + (float)k * 0.9f,
                             std::sin(ang) * rad));
          f.size = (2.6f + age * 3.4f) * (0.80f + 0.30f * sk2);
          f.rot = sk * 6.2831853f + age * (0.45f + 0.5f * sk);
          f.alpha = fade * (0.50f + 0.24f * sk);
          f.seed = sk2;
          f.kind = 0.0f;
          f.tint = V3(1.0f, 0.72f + 0.14f * sk, 0.40f + 0.10f * sk2);
          fx.push_back(f);
        }
      }
      if (age < 2.9f) {
        int emberCount = (e == kBigBlast) ? 80 : (e == 1 ? 70 : 40);
        for (int k = 0; k < emberCount; k++) {
          float s1 = Hash01(e * 53 + k, 3, 601);
          float s2 = Hash01(e * 53 + k, 5, 602);
          float s3 = Hash01(e * 53 + k, 9, 603);
          float ang = s1 * 6.2831853f;
          float horiz = (2.0f + s2 * 8.5f) * boost;
          Vec3 v0{std::cos(ang) * horiz, (4.0f + s3 * 11.0f) * boost, std::sin(ang) * horiz};
          Vec3 p = VAdd(VAdd(kExplosions[e].pos, V3(0, 1.0f, 0)),
                        VAdd(VScale(v0, age), V3(0, -4.9f * age * age, 0)));
          FxInst f;
          f.center = p;
          f.size = 0.055f + s2 * 0.12f;
          f.rot = s3 * 6.28f;
          f.alpha = std::pow(1.0f - age / 2.9f, 1.2f) * (0.6f + 0.4f * s1);
          f.seed = s1;
          f.kind = 2.0f;
          f.tint = V3(1.0f, 0.46f + 0.20f * s1, 0.12f);
          fx.push_back(f);
        }
      }
    }
  }

  // Dust bursts where the cladding tears loose: two dry grey puffs per torn
  // piece, timed with the shock that broke it.
  for (size_t i = 0; i < gHangarPanels.size(); i++) {
    const HangarPanel &p = gHangarPanels[i];
    int bi = (p.chunk >= 0) ? gChunkBody[p.chunk] : -1;
    if (bi < 0) continue;
    float age = t - gBodies[bi].breakT;
    if (age <= 0.0f || age > 5.2f) continue;
    int base = (int)i;
    for (int k = 0; k < 2; k++) {
      float s1 = Hash01(base * 7 + k, 61, 471);
      float s2 = Hash01(base * 7 + k, 67, 472);
      float s3 = Hash01(base * 7 + k, 71, 473);
      float s4 = Hash01(base * 7 + k, 73, 474);
      float a = age - s1 * 0.30f;
      if (a <= 0.0f) continue;
      Vec3 p0 = VAdd(p.pos, V3((s1 - 0.5f) * 1.8f, (s2 - 0.5f) * 1.2f, (s3 - 0.5f) * 1.8f));
      Vec3 c = VAdd(p0, V3(((s1 - 0.5f) * 1.4f + 1.5f) * a,
                           (0.40f + 0.30f * s2) * a + 0.03f * a * a,
                           ((s3 - 0.5f) * 1.4f + 0.5f) * a));
      SmokeInst si;
      si.center = c;
      si.size = 1.0f + a * (1.5f + 0.70f * s4) + s4 * 0.45f;
      si.rot = s3 * 6.2831853f + a * 0.10f * (s1 - 0.5f);
      si.alpha = SmoothStepF(0.0f, 0.25f, a) * (1.0f - SmoothStepF(2.6f + s1 * 1.4f, 5.2f, a)) * 0.22f;
      si.seed = s2;
      si.kind = 3.0f;
      si.tint = V3(0.35f + 0.06f * s2, 0.34f + 0.05f * s2, 0.33f + 0.04f * s2);
      smoke.push_back(si);
    }
  }

  // Runway lamp glows and the snowmobile headlight halo.
  for (int i = 0; i < 8; i++) {
    float z = -70.0f + (float)i * 20.0f;
    for (int s = -1; s <= 1; s += 2) {
      if (i % 2 != 0) continue;   // lamps hang on every other pole
      float lx = kPoleX * (float)s - 1.45f * (float)s;
      float fl = 0.92f + 0.08f * std::sin(t * 13.0f + (float)i * 2.1f + (float)s);
      FxInst g;
      g.center = V3(lx, PoleHeight(i, s) - 1.41f, z);
      g.size = 1.15f;
      g.rot = 0.0f;
      g.alpha = 0.32f * fl;
      g.seed = 0.2f;
      g.kind = 3.0f;
      g.tint = V3(1.0f, 0.64f, 0.30f);
      fx.push_back(g);
    }
  }

  // Small flames flickering on the burning wreckage after the fireball dies.
  for (int e = 0; e < kExplosionCount; e++) {
    float age = t - kExplosions[e].t;
    if (age < 1.4f || age > 9.5f) continue;
    float life = 1.0f - SmoothStepF(7.0f, 9.5f, age);
    for (int k = 0; k < 4; k++) {
      float s1 = Hash01(e * 19 + k, 3, 911);
      float s2 = Hash01(e * 19 + k, 7, 912);
      float s3 = Hash01(e * 19 + k, 11, 913);
      float flick = 0.72f + 0.28f * std::sin(t * (7.0f + 4.0f * s1) + (float)k * 2.1f);
      float fxX = kExplosions[e].pos.x + (s1 - 0.5f) * 4.2f;
      float fxZ = kExplosions[e].pos.z + (s3 - 0.5f) * 4.2f;
      FxInst f;
      f.center = V3(fxX, TerrainHeight(fxX, fxZ) + 0.55f + s2 * 0.7f + 0.15f * flick, fxZ);
      f.size = (0.85f + 0.75f * s2) * (0.75f + 0.25f * flick);
      f.rot = s3 * 6.2831853f + t * 0.25f;
      f.alpha = life * SmoothStepF(1.4f, 2.4f, age) * (0.55f + 0.35f * flick);
      f.seed = s1;
      f.kind = 0.0f;
      f.tint = V3(1.0f, 0.55f + 0.2f * s2, 0.24f);
      fx.push_back(f);
    }
  }


  // Fade any billboard that would swallow the camera, so flying through a
  // blast cloud never turns the whole frame into a flat colour.
  for (SmokeInst &si : smoke) {
    float d = VLen(VSub(si.center, eye));
    float k = ClampF((d - si.size * 1.15f) / (si.size * 1.25f + 0.001f), 0.0f, 1.0f);
    si.alpha *= k;
  }

  // Back-to-front smoke ordering.
  std::sort(smoke.begin(), smoke.end(), [&](const SmokeInst &a, const SmokeInst &b) {
    return VDot(VSub(a.center, eye), VSub(a.center, eye)) >
           VDot(VSub(b.center, eye), VSub(b.center, eye));
  });
}

// ------------------------------------------------------------- draw helpers
static void SetLightUniforms(Program &p) {
  glUniform1i(p.loc("uLightCount"), gLightCount);
  if (gLightCount > 0) {
    glUniform4fv(p.loc("uLightPos"), gLightCount, gLightPos);
    glUniform3fv(p.loc("uLightColor"), gLightCount, gLightCol);
  }
}

static void DrawSurfaceMesh(const SurfaceMesh &mesh, int instanceCount) {
  if (instanceCount <= 0) return;
  glBindVertexArray(mesh.vao);
  glDrawElementsInstanced(GL_TRIANGLES, mesh.indexCount, GL_UNSIGNED_INT, nullptr, instanceCount);
}

static void DrawScene(float t, const Vec3 &eye, const Vec3 &target, float fov,
                      const Mat4 &view, const Mat4 &proj, const Mat4 &vp,
                      const Mat4 &invVp, bool hdr, int rw, int rh) {
  const float aspect = (float)gWindowWidth / (float)gWindowHeight;

  // Environment captures every quarter of a second, and the sun's slow passage
  // behind the deck between them.
  if (!gEnvValid || (double)t - gEnvTime >= kEnvInterval) UpdateEnvironment(t);
  {
    double span = gEnvTime - gEnvPrevTime;
    float u = span > 1e-6 ? (float)ClampF(((double)t - gEnvPrevTime) / span, 0.0, 1.0) : 1.0f;
    gSunVis = gSunVisFrom + (gSunVisTo - gSunVisFrom) * u;
    gSunLight = VScale(kSunColor, gSunVis);
    gFocusDist = ClampF(VLen(VSub(target, eye)), 6.0f, 90.0f);
  }

  // Storm sky: the deck is ray-marched once per frame into a display-sized
  // texture, then every supersampled sky pixel reads it and adds the sun disc.
  if (gSkyTex) {
    GLint prevFbo = 0, prevVp[4];
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevVp);
    glBindFramebuffer(GL_FRAMEBUFFER, gSkyFbo);
    glViewport(0, 0, gSkyW, gSkyH);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    DrawSkyPass(gSkyProg, invVp, eye, 0, V3(0, 0, 0));
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
  }
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glUseProgram(gSkyFillProg.handle);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gSkyTex);
  glUniform1i(gSkyFillProg.loc("uSkyTex"), 0);
  glUniformMatrix4fv(gSkyFillProg.loc("uInvViewProj"), 1, GL_FALSE, invVp.data());
  glUniform3f(gSkyFillProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(gSkyFillProg.loc("uSunDir"), kSunDir.x, kSunDir.y, kSunDir.z);
  glUniform3f(gSkyFillProg.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
  glUniform1f(gSkyFillProg.loc("uSunVis"), gSunVis);
  glUniform1f(gSkyFillProg.loc("uHdrOut"), hdr ? 1.0f : 0.0f);
  glBindVertexArray(gFullVao);
  glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);

  // Gather dynamic lights, smoke and effects.
  GatherLights(t, V3(0.0f, 0.0f, 0.0f));
  std::vector<SmokeInst> smoke;
  std::vector<FxInst> fx;
  GatherSmokeAndFx(t, eye, smoke, fx);

  // Dynamic cubes: snowmobile, hangar panels and explosion debris.
  std::vector<float> cubeRec;
  cubeRec.reserve(2048 * 24);
  GatherDynamicCubes(t, cubeRec);
  const GLsizei cubeCount = (GLsizei)(cubeRec.size() / 24);
  if (!cubeRec.empty()) {
    glBindBuffer(GL_ARRAY_BUFFER, gCubeMesh.instVbo);
    const size_t cubeBytes = cubeRec.size() * sizeof(float);
    if (cubeBytes > gCubeMesh.instCapacity) {
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)cubeBytes, cubeRec.data(), GL_DYNAMIC_DRAW);
      gCubeMesh.instCapacity = cubeBytes;
    } else {
      glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)cubeBytes, cubeRec.data());
    }
  }

  // Dynamic 2048 sun shadow pass: terrain, airbase, pines, the snowmobile,
  // flying hangar panels and debris all cast shadows.
  if (gShadowReady) {
    GLint prevFbo = 0, prevVp[4];
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevVp);
    glBindFramebuffer(GL_FRAMEBUFFER, gShadowFbo);
    glViewport(0, 0, kShadowSize, kShadowSize);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glUseProgram(gShadowProg.handle);
    glUniformMatrix4fv(gShadowProg.loc("uLightVP"), 1, GL_FALSE, gLightVP.data());
    glBindVertexArray(gTerrainMesh.vao);
    glDrawElementsInstanced(GL_TRIANGLES, gTerrainMesh.indexCount, GL_UNSIGNED_INT, nullptr, 1);
    glBindVertexArray(gWorldMesh.vao);
    glDrawElementsInstanced(GL_TRIANGLES, gWorldMesh.indexCount, GL_UNSIGNED_INT, nullptr, 1);
    if (!gTrees.empty()) {
      glBindBuffer(GL_ARRAY_BUFFER, gTreeFarMesh.instVbo);
      glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(gTreeShadowRec.size() * sizeof(float)),
                      gTreeShadowRec.data());
      glBindVertexArray(gTreeFarMesh.vao);
      glDrawElementsInstanced(GL_TRIANGLES, gTreeFarMesh.indexCount, GL_UNSIGNED_INT, nullptr,
                              (GLsizei)gTrees.size());
    }
    if (cubeCount > 0) {
      glBindVertexArray(gCubeMesh.vao);
      glDrawElementsInstanced(GL_TRIANGLES, gCubeMesh.indexCount, GL_UNSIGNED_INT, nullptr, cubeCount);
    }
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, gShadowTex);
    glActiveTexture(GL_TEXTURE0);
  }

  // Opaque world: terrain, buildings, culled instanced pines, debris/snowmobile.
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glUseProgram(gSurfaceProg.handle);
  glUniformMatrix4fv(gSurfaceProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniform3f(gSurfaceProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(gSurfaceProg.loc("uSunDir"), kSunDir.x, kSunDir.y, kSunDir.z);
  glUniform3f(gSurfaceProg.loc("uSunColor"), gSunLight.x, gSunLight.y, gSunLight.z);
  glUniform3f(gSurfaceProg.loc("uSkyColor"), kSkyColor.x, kSkyColor.y, kSkyColor.z);
  glUniform3f(gSurfaceProg.loc("uGroundColor"), kGroundColor.x, kGroundColor.y, kGroundColor.z);
  glUniform3f(gSurfaceProg.loc("uFogColor"), kFogColor.x, kFogColor.y, kFogColor.z);
  glUniform1f(gSurfaceProg.loc("uFogDensity"), kFogDensity);
  glUniform1f(gSurfaceProg.loc("uTime"), t);
  glUniform1f(gSurfaceProg.loc("uHdrOut"), hdr ? 1.0f : 0.0f);
  glUniform1i(gSurfaceProg.loc("uShadowMap"), 1);
  glUniformMatrix4fv(gSurfaceProg.loc("uLightVP"), 1, GL_FALSE, gLightVP.data());
  glUniform1f(gSurfaceProg.loc("uShadowTexel"), 1.0f / (float)kShadowSize);
  glUniform1f(gSurfaceProg.loc("uShadowBias"), 0.0015f);
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, gContactTex);
  glUniform1i(gSurfaceProg.loc("uContactTex"), 3);
  // Image-based lighting: the captured environment (diffuse via SH, specular
  // via the mip chain) and the sky-only capture for aerial perspective.
  glActiveTexture(GL_TEXTURE4);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gEnvTex);
  glUniform1i(gSurfaceProg.loc("uEnvMap"), 4);
  glActiveTexture(GL_TEXTURE5);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyEnvTex);
  glUniform1i(gSurfaceProg.loc("uSkyEnv"), 5);
  glUniform3fv(gSurfaceProg.loc("uShIrr[0]"), 9, &gShIrrRgb[0].x);
  glUniform1f(gSurfaceProg.loc("uEnvMaxLod"), 7.0f);
  glUniform1f(gSurfaceProg.loc("uFocusDist"), gFocusDist);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gTrailTex);
  glUniform1i(gSurfaceProg.loc("uTrailTex"), 0);
  SetLightUniforms(gSurfaceProg);

  UploadTrailIfDirty();
  DrawSurfaceMesh(gTerrainMesh, 1);
  DrawSurfaceMesh(gWorldMesh, 1);

  // Instanced forest: frustum culling and near/far LOD on the CPU, drawn in
  // two glDrawElementsInstanced batches.
  UploadCulledTrees(vp, eye);
  glDisable(GL_CULL_FACE);
  if (gDrawnTreesNear > 0) DrawSurfaceMesh(gTreeNearMesh, gDrawnTreesNear);
  if (gDrawnTreesFar > 0) DrawSurfaceMesh(gTreeFarMesh, gDrawnTreesFar);
  glEnable(GL_CULL_FACE);

  // Dynamic instanced boxes: snowmobile, hangar panels and explosion debris.
  if (cubeCount > 0) {
    glBindVertexArray(gCubeMesh.vao);
    glDrawElementsInstanced(GL_TRIANGLES, gCubeMesh.indexCount, GL_UNSIGNED_INT, nullptr, cubeCount);
    glBindVertexArray(0);
  }

  // Volumetric blizzard: copy scene depth, then ray-march snow plumes limited
  // by that depth and blend the result over the opaque frame.
  if (hdr && gPost.ready) {
    if (gFogW != rw || gFogH != rh) {
      gFogW = rw;
      gFogH = rh;
      glBindTexture(GL_TEXTURE_2D, gFogDepth);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, rw, rh, 0,
                   GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
      glBindFramebuffer(GL_FRAMEBUFFER, gFogFbo);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gFogDepth, 0);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, gPost.msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gFogFbo);
    glBlitFramebuffer(0, 0, rw, rh, 0, 0, rw, rh, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, gPost.msFbo);
    glViewport(0, 0, rw, rh);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(gFogProg.handle);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gFogDepth);
    glUniform1i(gFogProg.loc("uDepth"), 0);
    glUniformMatrix4fv(gFogProg.loc("uInvViewProj"), 1, GL_FALSE, invVp.data());
    glUniform3f(gFogProg.loc("uEyePos"), eye.x, eye.y, eye.z);
    Vec3 fwd = VNorm(VSub(target, eye));
    glUniform3f(gFogProg.loc("uForward"), fwd.x, fwd.y, fwd.z);
    glUniform3f(gFogProg.loc("uSunDir"), kSunDir.x, kSunDir.y, kSunDir.z);
    glUniform3f(gFogProg.loc("uSunColor"), gSunLight.x, gSunLight.y, gSunLight.z);
    glUniform3f(gFogProg.loc("uFogColor"), kFogColor.x, kFogColor.y, kFogColor.z);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyEnvTex);
    glUniform1i(gFogProg.loc("uSkyEnv"), 2);
    glActiveTexture(GL_TEXTURE0);
    glUniform1f(gFogProg.loc("uTime"), t);
    glUniform1f(gFogProg.loc("uNear"), kNear);
    glUniform1f(gFogProg.loc("uFar"), kFar);
    glUniform1f(gFogProg.loc("uDensity"), 0.0026f);
    glUniform1f(gFogProg.loc("uHdrOut"), 1.0f);
    // Sun and explosion visibility for the volumetric light shafts.
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, gShadowTex);
    glUniform1i(gFogProg.loc("uShadowMap"), 1);
    glActiveTexture(GL_TEXTURE0);
    glUniformMatrix4fv(gFogProg.loc("uLightVP"), 1, GL_FALSE, gLightVP.data());
    glUniform1f(gFogProg.loc("uShadowTexel"), 1.0f / (float)kShadowSize);
    SetLightUniforms(gFogProg);
    glBindVertexArray(gFullVao);
    glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
  }

  // Camera-facing vectors for billboards.
  Vec3 fwd = VNorm(VSub(target, eye));
  Vec3 camRight = VNorm(VCross(fwd, V3(0, 1, 0)));
  Vec3 camUp = VNorm(VCross(camRight, fwd));

  // Smoke: alpha blended, depth tested, no depth write.
  if (!smoke.empty()) {
    std::vector<float> rec(smoke.size() * 12);
    for (size_t i = 0; i < smoke.size(); i++) {
      const SmokeInst &s = smoke[i];
      float *r = &rec[i * 12];
      r[0] = s.center.x; r[1] = s.center.y; r[2] = s.center.z;
      r[3] = s.size; r[4] = s.rot; r[5] = s.alpha; r[6] = s.seed;
      r[7] = s.kind; r[8] = s.tint.x; r[9] = s.tint.y; r[10] = s.tint.z; r[11] = 0.0f;
    }
    glBindBuffer(GL_ARRAY_BUFFER, gSmokeInstVbo);
    const size_t bytes = rec.size() * sizeof(float);
    if (bytes > gSmokeInstCapacity) {
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, rec.data(), GL_DYNAMIC_DRAW);
      gSmokeInstCapacity = bytes;
    } else {
      glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, rec.data());
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glUseProgram(gSmokeProg.handle);
    glUniformMatrix4fv(gSmokeProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
    glUniform3f(gSmokeProg.loc("uCamRight"), camRight.x, camRight.y, camRight.z);
    glUniform3f(gSmokeProg.loc("uCamUp"), camUp.x, camUp.y, camUp.z);
    glUniform3f(gSmokeProg.loc("uEyePos"), eye.x, eye.y, eye.z);
    glUniform3f(gSmokeProg.loc("uSunDir"), kSunDir.x, kSunDir.y, kSunDir.z);
    glUniform3f(gSmokeProg.loc("uSunColor"), gSunLight.x, gSunLight.y, gSunLight.z);
    glUniform3f(gSmokeProg.loc("uSkyColor"), kSkyColor.x, kSkyColor.y, kSkyColor.z);
    glUniform3fv(gSmokeProg.loc("uShIrr[0]"), 9, &gShIrrRgb[0].x);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyEnvTex);
    glUniform1i(gSmokeProg.loc("uSkyEnv"), 3);
    glActiveTexture(GL_TEXTURE0);
    glUniform3f(gSmokeProg.loc("uGroundColor"), kGroundColor.x, kGroundColor.y, kGroundColor.z);
    glUniform3f(gSmokeProg.loc("uFogColor"), kFogColor.x, kFogColor.y, kFogColor.z);
    glUniform1f(gSmokeProg.loc("uFogDensity"), kFogDensity);
    glUniform1f(gSmokeProg.loc("uTime"), t);
    glUniform1f(gSmokeProg.loc("uHdrOut"), hdr ? 1.0f : 0.0f);
    // Soft particles: the fog pass left the opaque scene depth in gFogDepth.
    const bool softParticles = hdr && gPost.ready;
    glUniform1f(gSmokeProg.loc("uSoftParticles"), softParticles ? 1.0f : 0.0f);
    glUniformMatrix4fv(gSmokeProg.loc("uInvViewProj"), 1, GL_FALSE, invVp.data());
    glUniform2f(gSmokeProg.loc("uViewport"), (float)rw, (float)rh);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, gFogDepth);
    glUniform1i(gSmokeProg.loc("uDepth"), 2);
    glActiveTexture(GL_TEXTURE0);
    SetLightUniforms(gSmokeProg);
    // Smoke particles read the sun shadow map: plumes in a hangar's or ridge's
    // shadow lose direct sun, so billows sit in the scene lighting.
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, gShadowTex);
    glUniform1i(gSmokeProg.loc("uShadowMap"), 1);
    glActiveTexture(GL_TEXTURE0);
    glUniformMatrix4fv(gSmokeProg.loc("uLightVP"), 1, GL_FALSE, gLightVP.data());
    glUniform1f(gSmokeProg.loc("uShadowTexel"), 1.0f / (float)kShadowSize);
    glBindVertexArray(gSmokeVao);
    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr, (GLsizei)smoke.size());
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
  }

  // Fireballs, shock rings and embers: additive.
  if (!fx.empty()) {
    std::vector<float> rec(fx.size() * 12);
    for (size_t i = 0; i < fx.size(); i++) {
      const FxInst &s = fx[i];
      float *r = &rec[i * 12];
      r[0] = s.center.x; r[1] = s.center.y; r[2] = s.center.z;
      r[3] = s.size; r[4] = s.rot; r[5] = s.alpha; r[6] = s.seed;
      r[7] = s.kind; r[8] = s.tint.x; r[9] = s.tint.y; r[10] = s.tint.z; r[11] = 0.0f;
    }
    glBindBuffer(GL_ARRAY_BUFFER, gFxInstVbo);
    const size_t bytes = rec.size() * sizeof(float);
    if (bytes > gFxInstCapacity) {
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, rec.data(), GL_DYNAMIC_DRAW);
      gFxInstCapacity = bytes;
    } else {
      glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, rec.data());
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glUseProgram(gFxProg.handle);
    glUniformMatrix4fv(gFxProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
    glUniform3f(gFxProg.loc("uCamRight"), camRight.x, camRight.y, camRight.z);
    glUniform3f(gFxProg.loc("uCamUp"), camUp.x, camUp.y, camUp.z);
    glUniform1f(gFxProg.loc("uTime"), t);
    glBindVertexArray(gFxVao);
    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr, (GLsizei)fx.size());
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
  }

  // Procedural snow streaks, 48k instances in one hosted draw call.
  {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glUseProgram(gSnowProg.handle);
    glUniformMatrix4fv(gSnowProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
    glUniform3f(gSnowProg.loc("uCamPos"), eye.x, eye.y, eye.z);
    glUniform3f(gSnowProg.loc("uCamRight"), camRight.x, camRight.y, camRight.z);
    glUniform3f(gSnowProg.loc("uCamUp"), camUp.x, camUp.y, camUp.z);
    glUniform3f(gSnowProg.loc("uWind"), 4.2f, -3.6f, 1.7f);
    glUniform3f(gSnowProg.loc("uSunColor"), gSunLight.x, gSunLight.y, gSunLight.z);
    glUniform1f(gSnowProg.loc("uTime"), t);
    // Bokeh: the same thin-lens circle of confusion the post depth of field
    // uses, expressed in render-target pixels (the scene is supersampled).
    glUniform1f(gSnowProg.loc("uFocusDist"), gFocusDist);
    glUniform1f(gSnowProg.loc("uBokehScale"), gPostSettings.dofStrength * (float)rw / (float)gWindowWidth);
    glUniform1f(gSnowProg.loc("uPixPerMetre"), 0.5f * (float)rh / std::tan(fov * 3.14159265f / 360.0f));
    glUniform3f(gSnowProg.loc("uSkyAmbient"), gShIrrRgb[0].x * 0.09f * 1.15f,
                gShIrrRgb[0].y * 0.09f * 1.15f, gShIrrRgb[0].z * 0.09f * 1.15f);
    glUniform1f(gSnowProg.loc("uHdrOut"), hdr ? 1.0f : 0.0f);
    glBindVertexArray(gSnowVao);
    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr, kSnowInstanceCount);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
  }
  (void)aspect;
}

// ------------------------------------------------------------------- HUD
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
static void RenderHUD() {
  char line[160];
  std::snprintf(line, sizeof(line), "FPS: %d   Scene 4   Cliffhanger   trees %d + %d",
                gFps, gDrawnTreesNear, gDrawnTreesFar);
  RenderText(16.0f, 16.0f, line);
}
static void DrawPauseMenu() {
  benchpause::DrawMenu(gWindowWidth, gWindowHeight,
                       [](float x, float y, const char *text, float scale) {
                         RenderText(x, y, text, scale);
                       });
}

static void RestartBenchmark() {
  gStartTime = benchpause::EffectiveNow();
  gFpsTimer = gStartTime;
  gSceneTime = 0.0;
  gResultsShown = false;
  gFusedDone = false;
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
  ClearTrail();
  std::printf("Benchmark restarted\n");
  std::fflush(stdout);
}

static void RenderResults() {
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  glClearColor(0.025f, 0.035f, 0.055f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  char big[96], timeLine[128], hint[96], frameLine[160], gpuLine[128];
  std::snprintf(big, sizeof(big), "SCORE : %.0f", gResultsScore);
  std::snprintf(timeLine, sizeof(timeLine), "Time : %.1fs   Average FPS : %.1f",
                gResultsElapsed, gResultsFps);
  std::snprintf(hint, sizeof(hint), "Scene 4 score");
  std::snprintf(frameLine, sizeof(frameLine),
                "1%% low %.1f FPS   p99 %.2f ms   p99.9 %.2f ms", gStats.LowFps(),
                gStats.PercentileMs(0.99), gStats.PercentileMs(0.999));
  if (gGpu.Samples() > 0)
    std::snprintf(gpuLine, sizeof(gpuLine), "GPU %.2f ms average over %lld frames",
                  gGpu.AverageMs(), gGpu.Samples());
  else
    std::snprintf(gpuLine, sizeof(gpuLine), "GPU timing unavailable on this driver");
  float cx = 0.5f * (float)gWindowWidth, cy = 0.5f * (float)gWindowHeight;
  RenderText(cx - TextWidth(big, 4.0f) * 0.5f, cy - 42.0f, big, 4.0f);
  RenderText(cx - TextWidth(timeLine, 2.0f) * 0.5f, cy + 30.0f, timeLine);
  RenderText(cx - TextWidth(hint, 2.0f) * 0.5f, cy + 64.0f, hint);
  const float frameScale = std::min(2.0f, ((float)gWindowWidth - 40.0f) /
                                             std::max(TextWidth(frameLine, 1.0f), 1.0f));
  RenderText(cx - TextWidth(frameLine, frameScale) * 0.5f, cy + 98.0f, frameLine, frameScale);
  const float gpuScale = std::min(2.0f, ((float)gWindowWidth - 40.0f) /
                                           std::max(TextWidth(gpuLine, 1.0f), 1.0f));
  RenderText(cx - TextWidth(gpuLine, gpuScale) * 0.5f, cy + 132.0f, gpuLine, gpuScale);
  if (runreport::compareValid()) {
    char cmp[160];
    runreport::formatCompare(cmp, sizeof(cmp));
    const float cmpScale = std::min(2.0f, ((float)gWindowWidth - 40.0f) /
                                             std::max(TextWidth(cmp, 1.0f), 1.0f));
    RenderText(cx - TextWidth(cmp, cmpScale) * 0.5f, cy + 166.0f, cmp, cmpScale);
  }
}

static void WriteScreenshotPPM(const char *path);
static void RenderScene() {
  const double now = benchpause::Clock(NowSeconds());
  const bool paused = benchpause::state().menu;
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
  if (!gShotTimes.empty() && gNextShot < gShotTimes.size() && t >= gShotTimes[gNextShot])
    t = gShotTimes[gNextShot];
  gSceneTime = (double)t;

  Vec3 eye, target;
  float fov;
  CameraAt(t, eye, target, fov);
  Mat4 view, proj, vp, invVp;
  Mat4LookAt(view, eye, target, V3(0, 1, 0));
  float aspect = (float)gWindowWidth / (float)gWindowHeight;
  Mat4Perspective(proj, fov, aspect, kNear, kFar);
  Mat4Multiply(vp, proj, view);
  Mat4InverseViewProj(view, fov, aspect, kNear, kFar, eye, invVp);
  gProj = proj;
  gView = view;


  // Motion-blur vector from the change in where the camera looks.
  postproc::Settings settings = gPostSettings;
  settings.shockCount = 0;
  {
    Vec3 e0, tg0;
    float f0;
    CameraAt(t - 0.05f, e0, tg0, f0);
    Mat4 v0, vp0;
    Mat4LookAt(v0, e0, tg0, V3(0, 1, 0));
    Mat4 p0;
    Mat4Perspective(p0, f0, aspect, kNear, kFar);
    Mat4Multiply(vp0, p0, v0);
    auto Project = [&](const Mat4 &m, const Vec3 &p, float &u, float &v) {
      float x = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
      float y = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
      float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
      w = std::fabs(w) > 1e-4f ? w : 1e-4f;
      u = (x / w) * 0.5f + 0.5f;
      v = (y / w) * 0.5f + 0.5f;
    };
    Vec3 probe = VAdd(eye, VScale(VNorm(VSub(target, eye)), 20.0f));
    float u1, vv1, uu0, vv0;
    Project(vp, probe, u1, vv1);
    Project(vp0, probe, uu0, vv0);
    settings.blurX = ClampF((u1 - uu0) * 0.30f, -0.009f, 0.009f);
    settings.blurY = ClampF((vv1 - vv0) * 0.30f, -0.009f, 0.009f);
  }
  // Shock fronts: expanding pressure waves projected from each blast.
  for (int e = 0; e < kExplosionCount && settings.shockCount < 8; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 0.45f) continue;
    Vec3 wp = VAdd(kExplosions[e].pos, V3(0, 1.5f, 0));
    float x = vp[0] * wp.x + vp[4] * wp.y + vp[8] * wp.z + vp[12];
    float y = vp[1] * wp.x + vp[5] * wp.y + vp[9] * wp.z + vp[13];
    float w = vp[3] * wp.x + vp[7] * wp.y + vp[11] * wp.z + vp[15];
    if (w <= 0.001f) continue;
    float u = (x / w) * 0.5f + 0.5f;
    float v = (y / w) * 0.5f + 0.5f;
    if (u < -0.25f || u > 1.25f || v < -0.25f || v > 1.25f) continue;
    int s = settings.shockCount++;
    settings.shock[s][0] = u;
    settings.shock[s][1] = v;
    settings.shock[s][2] = 0.06f + age * 0.92f;
    settings.shock[s][3] = (1.0f - age / 0.45f) * 0.012f * kExplosions[e].strength;
  }
  // Heat haze: rising hot air over each fireball shimmers the frame.
  settings.heatCount = 0;
  for (int e = 0; e < kExplosionCount && settings.heatCount < 8; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 2.8f) continue;
    Vec3 wp = VAdd(kExplosions[e].pos, V3(0.0f, 1.8f, 0.0f));
    float x = vp[0] * wp.x + vp[4] * wp.y + vp[8] * wp.z + vp[12];
    float y = vp[1] * wp.x + vp[5] * wp.y + vp[9] * wp.z + vp[13];
    float w = vp[3] * wp.x + vp[7] * wp.y + vp[11] * wp.z + vp[15];
    if (w <= 0.001f) continue;
    float u = (x / w) * 0.5f + 0.5f;
    float v = (y / w) * 0.5f + 0.5f;
    if (u < -0.35f || u > 1.35f || v < -0.35f || v > 1.35f) continue;
    float rise = std::min(age / 0.12f, 1.0f);
    float fadeH = 1.0f - age / 2.8f;
    int h = settings.heatCount++;
    settings.heat[h][0] = u;
    settings.heat[h][1] = v + age * 0.015f;
    settings.heat[h][2] = 0.085f + age * 0.055f;
    settings.heat[h][3] = rise * fadeH * fadeH * 0.0030f *
                          (0.65f + 0.35f * kExplosions[e].strength);
  }

  // Ray-marched screen-space ambient occlusion and reflections.
  settings.ssao = 1;
  settings.ssr = 1;
  settings.ssaoStrength = 0.66f;
  settings.ssaoRadius = 1.45f;
  // Snow is a poor mirror except at grazing angles (the environment BRDF in
  // the surface shader covers that), so screen-space reflections stay faint
  // and mostly show on the wet tarmac and puddles.
  settings.ssrStrength = 0.16f;
  for (int i = 0; i < 16; i++) {
    settings.viewProj[i] = vp[i];
    settings.invViewProj[i] = invVp[i];
  }
  settings.eye[0] = eye.x;
  settings.eye[1] = eye.y;
  settings.eye[2] = eye.z;

  if (!paused) gGpu.Begin();
  // Warm-up frame: stay at 1x resolution and skip the SSAA resolve/post pass
  // so the loading card does not freeze for tens of seconds. Shader pipelines
  // are still exercised; the full-quality path runs on the first real frame.
  bool hdr;
  if (gWarmRender) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, gWindowWidth, gWindowHeight);
    hdr = false;
  } else {
    hdr = postproc::Begin(gPost, gWindowWidth, gWindowHeight);
  }
  const int rw = hdr ? postproc::RenderWidth(gPost) : gWindowWidth;
  const int rh = hdr ? postproc::RenderHeight(gPost) : gWindowHeight;
  glViewport(0, 0, rw, rh);
  glClearColor(0.30f, 0.38f, 0.48f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  DrawScene(t, eye, target, fov, view, proj, vp, invVp, hdr, rw, rh);
  if (hdr) postproc::End(gPost, settings, t);
  if (!paused) {
    gGpu.End();
    gGpu.Collect();
  }
  if (gWarmRender) {
    glBindVertexArray(0);
    return;
  }
  RenderHUD();
  if (paused) DrawPauseMenu();
  if (benchpause::TakeCapture())
    benchpause::SaveCapture("electrobench-capture", gWindowWidth, gWindowHeight);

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
  if (paused) return;

  gFrame++;
  gFrameAccum++;
  static double lastFrameTime = -1.0;
  double frameDt = lastFrameTime < 0.0 ? 0.0 : now - lastFrameTime;
  lastFrameTime = now;
  gStats.Add(frameDt);
  double dt = now - gFpsTimer;
  if (gTimingsVerbose && dt >= 1.0)
    std::printf("  [timings] scene 4: %d frames in %.2fs, %.2f ms/frame, GPU %.2f ms\n",
                gFrameAccum, dt, 1000.0 * dt / (gFrameAccum > 0 ? gFrameAccum : 1),
                gGpu.LastMs());
  if (dt >= 1.0) {
    gFps = (int)std::lround(gFrameAccum / dt);
    double inst = gFrameAccum / dt;
    gSmoothFps = gSmoothFps > 0.0 ? gSmoothFps * 0.8 + inst * 0.2 : inst;
    gFrameAccum = 0;
    gFpsTimer = now;
    char title[256];
    std::snprintf(title, sizeof(title), "%s - FPS : %d", CLIFF_NAME, gFps);
    SDL_SetWindowTitle(gWindow, title);
  }
  if ((now - gStartTime) * 1000.0 >= (double)CLIFF_BENCH_MS) {
    double elapsed = now - gStartTime;
    double fps = (double)gFrame / elapsed;
    double score = fps * fps * 2.0;
    std::printf("Benchmark Results - Time : %.1fs, Average FPS : %.1f, Score : %.0f\n",
                elapsed, fps, score);
    gStats.Print("scene 4");
    if (gGpu.Samples() > 0)
      std::printf("GPU timing (scene 4): average %.2f ms/frame, CPU submit %.2f ms/frame\n",
                  gGpu.AverageMs(), 1000.0 / (fps > 0.0 ? fps : 1.0) - gGpu.AverageMs());
    std::fflush(stdout);
    runreport::recordSceneResult(3, score, fps, gStats, gGpu, gWindowWidth, gWindowHeight);
    if (gStandaloneScene) runreport::finalizeRun("scene4", score);
    gFusedCliffScore = score;
    gFusedCliffFps = fps;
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

int CliffSceneParseArgs(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--shot-times") && i + 1 < argc) {
      if (!ParseShotTimes(argv[++i])) {
        std::fprintf(stderr, "Bad --shot-times list: %s\n", argv[i]);
        return EXIT_FAILURE;
      }
    } else if (!std::strcmp(argv[i], "--width") && i + 1 < argc) {
      gWindowWidthOverride = std::atoi(argv[++i]);
    }
  }
  return EXIT_SUCCESS;
}
void CliffSceneSetScreenshot(const char *path) { gScreenshotPath = path; }
void CliffSceneSetShotTime(float t) {
  if (gShotTimes.empty()) gShotTimes.push_back(t);
}
void CliffSceneSetStandalone(bool standalone) { gStandaloneScene = standalone; }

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

int RunCliffScene(bool *gaveUpOut) {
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

  int winW = CLIFF_WIDTH, winH = CLIFF_HEIGHT;
  if (gWindowWidthOverride > 0) {
    winW = gWindowWidthOverride;
    winH = (gWindowWidthOverride * CLIFF_HEIGHT + CLIFF_WIDTH / 2) / CLIFF_WIDTH;
  }
  gWindow = SDL_CreateWindow(CLIFF_NAME, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                             winW, winH,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE |
                                 BenchCreateFullscreenFlag());
  if (!gWindow) {
    std::fprintf(stderr, "Window could not be created! SDL_Error: %s\n", SDL_GetError());
    return EXIT_FAILURE;
  }
  gContext = SDL_GL_CreateContext(gWindow);
  if (!gContext) {
    std::printf("Cliffhanger scene: OpenGL 3.3 core context unavailable - skipping this scene\n");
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
                gpuVendor ? gpuVendor : "(unknown)", gpuVersion ? gpuVersion : "(unknown)");
  }

  const bool skipLoading = gScreenshotPath != nullptr || !gShotTimes.empty();
  loading_card::Renderer loadingCard;
  const bool loadingScreen = !skipLoading && loadingCard.Init();
  const double loadingStart = loading_card::NowSeconds();
  if (loadingScreen) {
    loadingCard.Draw(gWindowWidth, gWindowHeight, 0.35, 4, 4,
                     "CLIFFHANGER", 0.72f, 0.84f, 1.00f);
    SDL_GL_SwapWindow(gWindow);
  }

  Setup();

  gStartTime = NowSeconds();
  gFpsTimer = gStartTime;
  gSceneTime = 0.0;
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

  if (loadingScreen) {
    gWarmRender = true;
    gStartTime = NowSeconds() - 12.0;
    gFpsTimer = gStartTime;
    RenderScene();
    gWarmRender = false;
    glFinish();
    auto onLoadingResize = [](int w, int h) { ChangeSize(w, h); };
    const bool loaded = loading_card::FinishLoading(
        loadingCard, gWindow, gWindowWidth, gWindowHeight, loadingStart,
        4, 4, "CLIFFHANGER", 0.72f, 0.84f, 1.00f, onLoadingResize);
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
    ClearTrail();
    benchpause::ResetAll();
    SDL_SetWindowTitle(gWindow, CLIFF_NAME);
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

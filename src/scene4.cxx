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
  float m = SmoothStepF(0.92f, 1.65f, edge);
  float h = m * (34.0f + 116.0f * ridge * ridge + 28.0f * roll);
  h += SmoothStepF(1.55f, 2.9f, edge) * (58.0f + 88.0f * ridge);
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
    {6.5f,  V3(38.0f, 15.0f, -72.0f),  V3(2.0f, 5.0f, -8.0f), 55.0f},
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
static const Vec3 kSunDir = VNorm(V3(-0.42f, 0.31f, 0.85f));
static const Vec3 kSunColor = V3(4.25f, 3.25f, 2.20f);
static const Vec3 kSkyColor = V3(0.33f, 0.43f, 0.60f);
static const Vec3 kGroundColor = V3(0.24f, 0.26f, 0.30f);
static const Vec3 kFogColor = V3(0.19f, 0.25f, 0.34f);
static const float kFogDensity = 0.0030f;
static const float kNear = 0.15f;
static const float kFar = 900.0f;

static Program gSkyProg, gSurfaceProg, gShadowProg, gSmokeProg, gFxProg, gSnowProg, gFogProg, gHudProg;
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

static const int kShadowSize = 2048;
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

struct HangarPanel {
  Vec3 pos, half, col, vel, landPos, angVel;
  float roll, mat, breakT, landT, strength, seed;
  float yaw0, pitch0;
  int ev;
};
static std::vector<HangarPanel> gHangarPanels;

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

double gFusedCliffScore = 0.0;
double gFusedCliffFps = 0.0;

// ----------------------------------------------------------- mesh construction
static void AddContact(float x, float z, float hx, float hz, float yaw, float strength,
                       float radius, bool round = false) {
  ContactFoot f;
  f.x = x; f.z = z; f.hx = hx; f.hz = hz;
  f.cs = std::cos(yaw); f.sn = std::sin(yaw);
  f.radius = radius; f.strength = strength; f.round = round;
  gContacts.push_back(f);
}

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

  // Hangar A (left) and Hangar B (right-back) are built from destructible
  // panels in BuildHangarPanels(), so an explosion can tear them apart.

  // Control tower.
  mb.Box(V3(26.0f, 7.0f, -57.0f), V3(3.0f, 7.0f, 3.0f), concrete, 3.0f);
  mb.Box(V3(26.0f, 15.6f, -57.0f), V3(4.4f, 2.3f, 4.4f), V3(0.22f, 0.26f, 0.30f), 1.0f);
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

  // Runway light poles: steel posts with warm emissive lamps.
  for (int i = 0; i < 8; i++) {
    float z = -70.0f + (float)i * 20.0f;
    for (int s = -1; s <= 1; s += 2) {
      float x = 10.5f * (float)s;
      mb.Cylinder(V3(x, 0.0f, z), V3(x, 6.7f, z), 0.10f, 0.07f, 8, darkMetal, 2.0f);
      mb.Box(V3(x - 0.45f * (float)s, 6.65f, z), V3(0.55f, 0.08f, 0.08f), darkMetal, 2.0f);
      mb.Box(V3(x - 0.92f * (float)s, 6.54f, z), V3(0.32f, 0.06f, 0.18f), V3(1.0f, 0.72f, 0.4f), 15.0f);
      AddContact(x, z, 0.35f, 0.35f, 0.0f, 0.45f, 0.7f, true);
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

static void BuildTerrainMesh(MeshData &d) {
  const int N = 250;
  const float extent = 520.0f;
  d.v.reserve((N + 1) * (N + 1));
  for (int zi = 0; zi <= N; zi++) {
    for (int xi = 0; xi <= N; xi++) {
      float x = -extent + 2.0f * extent * (float)xi / (float)N;
      float z = -extent + 2.0f * extent * (float)zi / (float)N;
      float y = TerrainHeight(x, z);
      Vec3 n = TerrainNormal(x, z, 2.0f);
      float var = 0.92f + 0.14f * Fbm2(x * 0.08f, z * 0.08f, 3);
      Vertex v{x, y, z, n.x, n.y, n.z, x * 0.1f, z * 0.1f,
               0.78f * var, 0.84f * var, 0.92f * var, 1.0f, 0.0f};
      d.v.push_back(v);
    }
  }
  d.idx.reserve(N * N * 6);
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
  auto push = [&](const Vec3 &p) {
    Vertex v{p.x, p.y, p.z, n.x, n.y, n.z, 0.0f, 0.0f, col.x, col.y, col.z, 1.0f, mat};
    d.v.push_back(v);
  };
  push(base); push(s1); push(tip); push(s2);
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
  const Vec3 wallCol{0.175f, 0.200f, 0.190f};
  const Vec3 roofCol{0.120f, 0.135f, 0.140f};
  const Vec3 darkMetal{0.052f, 0.057f, 0.064f};
  const Vec3 redCol{0.44f, 0.050f, 0.036f};
  const float T = 0.14f;
  auto add = [&](int ev, const Vec3 &pos, const Vec3 &half, const Vec3 &col, float mat, float roll,
                 float yaw0 = 0.0f, float pitch0 = 0.0f) {
    HangarPanel p{};
    p.ev = ev; p.pos = pos; p.half = half; p.col = col; p.mat = mat; p.roll = roll;
    p.yaw0 = yaw0; p.pitch0 = pitch0;
    gHangarPanels.push_back(p);
  };
  int pieceId = 0;
  // Shred a wall into ragged cladding shards: every row and every cell has its
  // own random size, depth, colour and slight tilt in and out of the wall
  // plane, so the facade reads as a jumble of torn plates instead of a grid.
  auto shredWall = [&](int ev, const Vec3 &c0, const Vec3 &uAxis, const Vec3 &vAxis,
                       const Vec3 &normal, float W, float H, float colW, float rowH,
                       const Vec3 &baseCol, float mat, float thick, bool sideWall,
                       float tilt) {
    float v = 0.0f;
    int row = 0;
    while (v < H - 0.02f) {
      int ri = ++pieceId;
      float h = rowH * (0.45f + 1.20f * Hash01(ri, 17, ev * 131 + 11));
      if (v + h > H || H - (v + h) < rowH * 0.30f) h = H - v;
      float u = 0.0f;
      while (u < W - 0.02f) {
        int ci = ++pieceId;
        float w = colW * (0.42f + 1.30f * Hash01(ci, 11, ev * 131 + 7 + row * 13));
        if (u + w > W || W - (u + w) < colW * 0.26f) w = W - u;
        int id = ci * 97 + ri * 7 + row * 31;
        float r1 = Hash01(id, 23, ev * 131 + 13), r2 = Hash01(id, 29, ev * 131 + 17);
        float r3 = Hash01(id, 31, ev * 131 + 19), r4 = Hash01(id, 37, ev * 131 + 23);
        float r5 = Hash01(id, 41, ev * 131 + 29), r6 = Hash01(id, 43, ev * 131 + 31);
        // Each plate is its own size and shifts off the cell centre, so edges
        // stagger over their neighbours instead of lining up in rows.
        float pw = w * (1.22f + 0.35f * r1);
        float ph = h * (1.18f + 0.36f * r2);
        Vec3 ctr = VAdd(VAdd(c0, VScale(uAxis, u + w * 0.5f + (r1 - 0.5f) * 0.16f * w)),
                        VScale(vAxis, v + h * 0.5f + (r2 - 0.5f) * 0.14f * h));
        float tk = thick * (0.55f + 0.45f * r3);
        ctr = VAdd(ctr, VScale(normal, tk + thick * (r4 - 0.5f) * 0.9f));
        Vec3 col = VScale(baseCol, 0.72f + 0.50f * r5);
        col.x *= 0.88f + 0.24f * r6;
        col.y *= 0.92f + 0.18f * r1;
        col.z *= 0.92f + 0.18f * r2;
        if (r6 > 0.86f) col = VMix(col, V3(0.115f, 0.082f, 0.060f), 0.60f);
        else if (r6 < 0.10f) col = VScale(col, 0.70f);
        Vec3 half = sideWall ? V3(tk, ph * 0.5f, pw * 0.5f)
                             : V3(pw * 0.5f, ph * 0.5f, tk);
        float inJit = (r6 - 0.5f) * tilt;
        float outJit = (r4 - 0.5f) * tilt * 0.8f;
        float yawJit = (r1 - 0.5f) * tilt * 0.9f;
        if (sideWall)
          add(ev, ctr, half, col, mat, outJit, yawJit, inJit);
        else
          add(ev, ctr, half, col, mat, inJit, yawJit, outJit);
        u += w;
      }
      v += h;
      row++;
    }
  };
  // Roof plate shredder: ragged plates across both gable slopes, each nudged
  // off the slope in its own direction so the roof never reads as a grid.
  auto shredRoof = [&](int ev, float cx, float cz, float ridgeY, float eaveY, float run,
                       float slabHZ, const Vec3 &baseCol, float thick) {
    float rise = ridgeY - eaveY;
    float L = std::sqrt(run * run + rise * rise);
    for (int s = -1; s <= 1; s += 2) {
      float baseRoll = -(float)s * std::atan2(rise, run);
      float cr = std::cos(baseRoll), sr = std::sin(baseRoll);
      float midX = cx + (float)s * run * 0.5f, midY = 0.5f * (ridgeY + eaveY);
      float nrx = -sr, nry = cr;
      float lz = cz - slabHZ;
      int row = 0;
      while (lz < cz + slabHZ - 0.02f) {
        int ri = ++pieceId;
        float h = 1.95f * (0.45f + 1.20f * Hash01(ri, 57, 720 + ev * 17));
        if (lz + h > cz + slabHZ || cz + slabHZ - (lz + h) < 0.55f) h = cz + slabHZ - lz;
        float lx = -L * 0.5f;
        while (lx < L * 0.5f - 0.02f) {
          int ci = ++pieceId;
          float w = 1.50f * (0.42f + 1.30f * Hash01(ci, 51, 700 + ev * 17 + row * 19));
          if (lx + w > L * 0.5f || L * 0.5f - (lx + w) < 0.40f) w = L * 0.5f - lx;
          int id = ci * 89 + ri * 13 + row * 29;
          float r1 = Hash01(id, 61, 733), r2 = Hash01(id, 67, 741), r3 = Hash01(id, 71, 757);
          float r4 = Hash01(id, 73, 761), r5 = Hash01(id, 79, 773);
          float pw = w * (1.22f + 0.35f * r1);
          float ph = h * (1.18f + 0.36f * r2);
          float px = lx + w * 0.5f + (r1 - 0.5f) * 0.16f * w;
          float pz = lz + h * 0.5f + (r2 - 0.5f) * 0.14f * h;
          float tk = thick * (0.55f + 0.45f * r3);
          float lift = tk + thick * (r4 - 0.5f) * 0.8f;
          Vec3 ctr{midX + cr * px + nrx * lift, midY + sr * px + nry * lift, pz};
          Vec3 col = VScale(baseCol, 0.68f + 0.55f * r5);
          col.x *= 0.88f + 0.22f * r1;
          col.z *= 0.92f + 0.16f * r2;
          if (r5 > 0.87f) col = VMix(col, V3(0.17f, 0.11f, 0.07f), 0.55f);
          add(ev, ctr, V3(pw * 0.5f, tk, ph * 0.5f),
              col, 1.0f, baseRoll + (r5 - 0.5f) * 0.12f,
              (r2 - 0.5f) * 0.14f, (r1 - 0.5f) * 0.10f);
          lx += w;
        }
        lz += h;
        row++;
      }
    }
  };

  // Hangar A (left): blast 1 reaches its right-front corner at t = 15.6 s and
  // tears off only the cladding it can reach.
  {
    const int ev = 1;
    const float cx = -38.0f, cz = -30.0f, hx = 11.0f, hz = 17.0f, hh = 8.8f;
    shredWall(ev, V3(cx - hx, 0.0f, cz + hz), V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, 1),
              2.0f * hx, hh, 1.85f, 1.70f, wallCol, 1.0f, T, false, 0.055f);
    shredWall(ev, V3(cx - hx, 0.0f, cz - hz), V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, -1),
              2.0f * hx, hh, 1.95f, 1.75f, wallCol, 1.0f, T, false, 0.055f);
    shredWall(ev, V3(cx - hx, 0.0f, cz - hz), V3(0, 0, 1), V3(0, 1, 0), V3(-1, 0, 0),
              2.0f * hz, hh, 2.05f, 1.70f, wallCol, 1.0f, T, true, 0.020f);
    shredWall(ev, V3(cx + hx, 0.0f, cz + hz), V3(0, 0, -1), V3(0, 1, 0), V3(1, 0, 0),
              2.0f * hz, hh, 2.05f, 1.70f, wallCol, 1.0f, T, true, 0.020f);
    shredWall(ev, V3(cx - 5.6f, 0.10f, cz + hz + 0.24f), V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, 1),
              11.2f, 7.3f, 1.40f, 1.50f, darkMetal, 2.0f, 0.12f, false, 0.040f);
    for (int i = 0; i < 6; i++) {
      float h = Hash01(i, 91, 781);
      float x = cx - hx * 0.72f + ((float)i + 0.5f) * (2.0f * hx * 0.72f / 6.0f);
      add(ev, V3(x + (h - 0.5f) * 0.08f, 8.00f + (h - 0.5f) * 0.05f, cz + hz + 0.40f),
          V3(hx * 0.72f / 6.0f * 1.04f, 0.21f * (0.8f + 0.4f * h), 0.10f),
          VScale(redCol, 0.85f + 0.30f * h), 8.0f, (h - 0.5f) * 0.06f);
    }
    shredRoof(ev, cx, cz, hh + 3.9f, hh - 0.15f, hx + 0.55f, hz + 0.75f, roofCol, 0.14f);
  }
  // Hangar B (right-back): blast 2 clips its left-front corner at t = 20.2 s,
  // then the huge blast at t = 25.0 s tears down every remaining piece.
  {
    const int ev = 2;
    const float cx = 34.0f, cz = -38.0f, hx = 10.0f, hz = 14.0f, hh = 8.0f;
    shredWall(ev, V3(cx - hx, 0.0f, cz + hz), V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, 1),
              2.0f * hx, hh, 1.85f, 1.65f, wallCol, 1.0f, T, false, 0.055f);
    shredWall(ev, V3(cx - hx, 0.0f, cz - hz), V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, -1),
              2.0f * hx, hh, 1.95f, 1.70f, wallCol, 1.0f, T, false, 0.055f);
    shredWall(ev, V3(cx - hx, 0.0f, cz - hz), V3(0, 0, 1), V3(0, 1, 0), V3(-1, 0, 0),
              2.0f * hz, hh, 2.00f, 1.65f, wallCol, 1.0f, T, true, 0.020f);
    shredWall(ev, V3(cx + hx, 0.0f, cz + hz), V3(0, 0, -1), V3(0, 1, 0), V3(1, 0, 0),
              2.0f * hz, hh, 2.00f, 1.65f, wallCol, 1.0f, T, true, 0.020f);
    shredWall(ev, V3(cx - 4.8f, 0.10f, cz + hz + 0.24f), V3(1, 0, 0), V3(0, 1, 0), V3(0, 0, 1),
              9.6f, 6.6f, 1.35f, 1.45f, darkMetal, 2.0f, 0.12f, false, 0.040f);
    for (int i = 0; i < 5; i++) {
      float h = Hash01(i, 93, 783);
      float x = cx - hx * 0.70f + ((float)i + 0.5f) * (2.0f * hx * 0.70f / 5.0f);
      add(ev, V3(x + (h - 0.5f) * 0.08f, 7.22f + (h - 0.5f) * 0.05f, cz + hz + 0.40f),
          V3(hx * 0.70f / 5.0f * 1.04f, 0.20f * (0.8f + 0.4f * h), 0.10f),
          VScale(redCol, 0.85f + 0.30f * h), 8.0f, (h - 0.5f) * 0.06f);
    }
    shredRoof(ev, cx, cz, hh + 3.3f, hh - 0.15f, hx + 0.55f, hz + 0.65f, roofCol, 0.14f);
  }
  // Blast response: the shock from each nearby impact tears loose only the
  // panels it reaches. Hangar B's remaining shell is torn down whole by the
  // huge blast. Every piece follows a ballistic path and settles in the snow.
  for (size_t i = 0; i < gHangarPanels.size(); i++) {
    HangarPanel &p = gHangarPanels[i];
    const Explosion &part = kExplosions[p.ev];
    Vec3 dp = VSub(p.pos, part.pos);
    float distPart = VLen(dp);
    float partR = (p.ev == 1) ? 15.5f : 17.0f;
    int pickEv = -1;
    if (distPart < partR) pickEv = p.ev;
    else if (p.ev == 2) pickEv = kBigBlast;
    if (pickEv < 0) { p.breakT = 1e9f; continue; }
    const Explosion &ex = kExplosions[pickEv];
    bool big = (pickEv == kBigBlast);
    Vec3 d = VSub(p.pos, ex.pos);
    float dist = VLen(d);
    float h1 = Hash01((int)i, 17, 811), h2 = Hash01((int)i, 23, 812);
    float h3 = Hash01((int)i, 29, 813), h4 = Hash01((int)i, 31, 814);
    float radial = ClampF(1.0f - dist / (big ? 70.0f : 38.0f), 0.10f, 1.0f);
    Vec3 dn = dist > 0.01f ? VScale(d, 1.0f / dist) : V3(0.0f, 1.0f, 0.0f);
    dn = VNorm(VAdd(dn, V3(0.0f, 0.30f, 0.0f)));
    Vec3 tangH{-d.z, 0.0f, d.x};
    float tl = std::sqrt(tangH.x * tangH.x + tangH.z * tangH.z);
    Vec3 tang = tl > 1e-3f ? VScale(tangH, 1.0f / tl) : V3(1.0f, 0.0f, 0.0f);
    float speed = big ? (8.5f + 8.0f * h1)
                      : (2.4f + 2.6f * h1) * (0.6f + 0.4f * ex.strength);
    p.vel = VAdd(VScale(dn, speed * radial * (0.65f + 0.5f * h4)),
                 VAdd(V3(0.0f, (big ? 3.5f + 5.5f * h2 : 1.0f + 2.4f * h2) * radial, 0.0f),
                      VScale(tang, (h3 - 0.5f) * speed * 0.8f * radial)));
    p.angVel = V3((h1 - 0.5f) * (big ? 7.0f : 4.0f) * radial,
                  (h2 - 0.5f) * (big ? 5.5f : 3.2f) * radial,
                  (h3 - 0.5f) * (big ? 8.0f : 4.6f) * radial);
    p.breakT = ex.t + 0.03f + dist * 0.0045f + h4 * 0.05f;
    p.seed = h1;
    float y0 = std::fmax(p.pos.y, 0.4f);
    float vy = p.vel.y;
    float L = (vy + std::sqrt(vy * vy + 19.6f * std::fmax(y0 - 0.6f, 0.2f))) / 9.8f;
    p.landT = std::fmax(L, 0.12f);
    Vec3 lp = VAdd(p.pos, VAdd(VScale(p.vel, p.landT), V3(0.0f, -4.9f * p.landT * p.landT, 0.0f)));
    float ground = TerrainHeight(lp.x, lp.z) +
                   std::fmin(p.half.x, std::fmin(p.half.y, p.half.z)) * 0.55f + 0.06f;
    if (lp.y < ground) lp.y = ground;
    p.landPos = lp;
    p.strength = radial;
  }
}

static void PanelMatrix(const HangarPanel &p, float t, Mat4 &out) {
  float age = t - p.breakT;
  if (age <= 0.0f) {
    out = MakeModel(p.pos, p.yaw0, p.pitch0, p.roll, VScale(p.half, 2.0f));
    return;
  }
  float airAge = std::fmin(age, p.landT);
  Vec3 pos = VAdd(p.pos, VAdd(VScale(p.vel, airAge), V3(0.0f, -4.9f * airAge * airAge, 0.0f)));
  if (age >= p.landT) {
    pos = p.landPos;
  } else {
    float floorY = TerrainHeight(pos.x, pos.z);
    if (pos.y < floorY) pos.y = floorY;
  }
  out = MakeModel(pos, p.yaw0 + p.angVel.y * airAge, p.pitch0 + p.angVel.x * airAge,
                  p.roll + p.angVel.z * airAge, VScale(p.half, 2.0f));
}

static void PushCubeRecord(std::vector<float> &rec, const Mat4 &m, const Vec3 &col,
                           float mat, float emissive = 0.0f) {
  size_t base = rec.size();
  rec.resize(base + 24);
  float *r = &rec[base];
  for (int k = 0; k < 16; k++) r[k] = m[k];
  r[16] = col.x; r[17] = col.y; r[18] = col.z; r[19] = 0.0f;
  r[20] = mat; r[21] = emissive; r[22] = 0.0f; r[23] = 0.0f;
}

static void GatherDynamicCubes(float t, std::vector<float> &cubeRec) {
  cubeRec.clear();
  // Snowmobile removed: explosions are ground artillery impacts.
  (void)t;

  // Destructible hangar panels: intact, then torn loose by the blast.
  for (const HangarPanel &p : gHangarPanels) {
    Mat4 m;
    PanelMatrix(p, t, m);
    PushCubeRecord(cubeRec, m, p.col, p.mat);
  }
  // Explosion debris chunks.
  for (int e = 0; e < kExplosionCount; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 6.5f) continue;
    const bool huge = (e == kBigBlast);
    const int chunks = huge ? 90 : 46;
    const float boost = huge ? 1.75f : 1.0f;
    for (int k = 0; k < chunks; k++) {
      float s1 = Hash01(e * 41 + k, 2, 701);
      float s2 = Hash01(e * 41 + k, 4, 702);
      float s3 = Hash01(e * 41 + k, 6, 703);
      float ang = s1 * 6.2831853f;
      float horiz = (3.0f + s2 * 10.0f) * boost;
      Vec3 v0{std::cos(ang) * horiz, (5.0f + s3 * 12.0f) * boost, std::sin(ang) * horiz};
      Vec3 p = VAdd(VAdd(kExplosions[e].pos, V3(0, 0.5f, 0)),
                    VAdd(VScale(v0, age), V3(0, -4.9f * age * age, 0)));
      float s = 0.10f + s2 * 0.30f;
      // Ballistic flight until the chunk hits the snow, then it lies still.
      // A small bounce settles it, and snow slowly buries it over 6 s.
      float tRest = age;
      float h = 0.0f;
      {
        Vec3 base = VAdd(kExplosions[e].pos, V3(0, 0.5f, 0));
        float prevY = base.y;
        float step = 0.02f;
        Vec3 vel = v0;
        Vec3 cur = base;
        float tt = 0.0f;
        bool rest = false;
        while (tt < age && tt < 6.0f) {
          float dt = std::fmin(step, age - tt);
          vel.y -= 19.6f * dt;
          cur = VAdd(cur, VScale(vel, dt));
          tt += dt;
          float gnd = TerrainHeight(cur.x, cur.z) + s * 0.5f;
          if (cur.y < gnd) {
            cur.y = gnd;
            if (std::fabs(vel.y) > 2.2f) {
              vel.y = -vel.y * 0.32f;
              vel.x *= 0.55f; vel.z *= 0.55f;
            } else {
              rest = true;
              break;
            }
          }
          (void)prevY;
        }
        p = cur;
        tRest = rest ? tt : age;
        h = std::fmax(0.0f, 1.0f - age / 6.0f);
      }
      float bury = SmoothStepF(3.6f, 6.0f, age);
      p.y -= s * 0.45f * bury;
      float spin = std::fmin(age, tRest);
      Mat4 m = MakeModel(p, spin * (2.0f + 4.0f * s1), spin * (1.5f + 3.0f * s3),
                         spin * (1.0f + 2.0f * s2),
                         V3(s * (0.75f + 0.7f * s1), s * (0.35f + 0.55f * s3),
                            s * (0.6f + 0.8f * s2)));
      Vec3 col = (k % 3 == 0) ? V3(0.22f, 0.23f, 0.25f) : V3(0.055f, 0.058f, 0.064f);
      if (k % 7 == 0) col = V3(0.16f, 0.10f, 0.065f);
      col = VScale(col, 0.78f + 0.50f * s1);
      col = VMix(col, V3(0.55f, 0.60f, 0.68f), SmoothStepF(3.6f, 6.0f, age) * 0.45f);
      (void)h;
      PushCubeRecord(cubeRec, m, col, (k % 3 == 0) ? 6.0f : 2.0f);
    }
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
  gHudProg = LinkProgram(resolveAssetPath("shaders/dusk/hud_vert.glsl").c_str(),
                         resolveAssetPath("shaders/dusk/hud_frag.glsl").c_str());

  // Shadow map: one static sun shadow pass covers terrain, airbase and pines.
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

  gPostSettings = postproc::Settings{};
  gPostSettings.exposure = 0.92f;
  gPostSettings.bloom = 0.100f;
  gPostSettings.aberration = 0.008f;
  gPostSettings.vignette = 0.23f;
  gPostSettings.grain = 0.013f;
  gPostSettings.flare = 0.90f;
  gPostSettings.threshold = 1.08f;
  gPostSettings.knee = 0.55f;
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
    r[20] = -1.0f; r[21] = 0.0f; r[22] = 0.0f; r[23] = 0.0f;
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
    float flash = std::exp(-age * 5.0f);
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
      si.alpha = SmoothStepF(0.0f, 0.16f, age) * (1.0f - SmoothStepF(fadeStart, 8.5f, age)) * puffAlpha;
      si.seed = s2;
      si.kind = 1.0f;
      float shade = (huge ? 0.085f : 0.06f) + 0.06f * s4;
      si.tint = V3(shade, shade * 0.94f, shade * 0.90f);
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
      float fade = 1.0f - SmoothStepF(1.00f, 2.9f, age);
      bool huge = (e == kBigBlast);
      int fireCount = huge ? 12 : (e == 1 ? 16 : 5);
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
        f.size = (2.1f + age * 3.6f) * (0.60f + 0.42f * s2) *
                 strengthSize * (huge ? 1.45f : 1.0f) * (e == 1 ? 1.35f : 1.0f);
        f.rot = s3 * 6.2831853f + age * (0.55f + s1 * 0.7f);
        f.alpha = fade * (0.58f + 0.25f * s1);
        f.seed = s1;
        f.kind = 0.0f;
        f.tint = V3(1.0f, 0.74f + 0.12f * s2, 0.42f + 0.12f * s3);
        fx.push_back(f);
      }
      // The left-hangar blast holds a long, big core flash in the middle of
      // the building, then a tall flame column climbs out through the roof.
      float flashDur = (e == 1) ? 0.80f : 0.42f;
      if (age < flashDur) {
        FxInst c;
        float flashY = (e == 1) ? 3.2f + age * 4.0f : 1.2f + age * 1.2f;
        c.center = VAdd(kExplosions[e].pos, V3(0.0f, flashY, 0.0f));
        c.size = ((e == 1 ? 3.2f : 1.8f) + age * (e == 1 ? 6.5f : 4.5f)) *
                 (0.6f + 0.4f * kExplosions[e].strength) * (huge ? 1.6f : 1.0f);
        c.rot = 0.3f + age * 0.4f;
        c.alpha = std::pow(1.0f - age / flashDur, 2.6f) * 0.55f;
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
      float shockAge = age;
      if (shockAge < 0.95f) {
        FxInst s;
        s.center = VAdd(kExplosions[e].pos, V3(0, 1.3f, 0));
        s.size = 5.5f + shockAge * 39.0f * kExplosions[e].strength;
        s.rot = 0.0f;
        s.alpha = std::pow(1.0f - shockAge / 0.95f, 2.4f) * 0.16f;
        s.seed = 0.3f;
        s.kind = 1.0f;
        s.tint = V3(0.62f, 0.78f, 1.0f);
        fx.push_back(s);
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
    if (p.breakT > 100.0f) continue;
    float age = t - p.breakT;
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
      float lx = 10.5f * (float)s - 0.92f * (float)s;
      float fl = 0.92f + 0.08f * std::sin(t * 13.0f + (float)i * 2.1f + (float)s);
      FxInst g;
      g.center = V3(lx, 6.48f, z);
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

  // Sky first, fullscreen, no depth write.
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glUseProgram(gSkyProg.handle);
  glUniformMatrix4fv(gSkyProg.loc("uInvViewProj"), 1, GL_FALSE, invVp.data());
  glUniform3f(gSkyProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(gSkyProg.loc("uSunDir"), kSunDir.x, kSunDir.y, kSunDir.z);
  glUniform3f(gSkyProg.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
  glUniform1f(gSkyProg.loc("uTime"), t);
  glUniform1f(gSkyProg.loc("uHdrOut"), hdr ? 1.0f : 0.0f);
  glBindVertexArray(gFullVao);
  glDrawElementsInstanced(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr, 1);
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
  glUniform3f(gSurfaceProg.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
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
    glUniform3f(gFogProg.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
    glUniform3f(gFogProg.loc("uFogColor"), kFogColor.x, kFogColor.y, kFogColor.z);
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
    glUniform3f(gSmokeProg.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
    glUniform3f(gSmokeProg.loc("uSkyColor"), kSkyColor.x, kSkyColor.y, kSkyColor.z);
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
    glUniform3f(gSnowProg.loc("uSunColor"), kSunColor.x, kSunColor.y, kSunColor.z);
    glUniform1f(gSnowProg.loc("uTime"), t);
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
    settings.blurX = ClampF((u1 - uu0) * 0.30f, -0.014f, 0.014f);
    settings.blurY = ClampF((vv1 - vv0) * 0.30f, -0.014f, 0.014f);
  }
  // Shock fronts: expanding pressure waves projected from each blast.
  for (int e = 0; e < kExplosionCount && settings.shockCount < 8; e++) {
    float age = t - kExplosions[e].t;
    if (age < 0.0f || age > 0.55f) continue;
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
    settings.shock[s][3] = (1.0f - age / 0.55f) * 0.045f * kExplosions[e].strength;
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
  settings.ssrStrength = 0.58f;
  for (int i = 0; i < 16; i++) {
    settings.viewProj[i] = vp[i];
    settings.invViewProj[i] = invVp[i];
  }
  settings.eye[0] = eye.x;
  settings.eye[1] = eye.y;
  settings.eye[2] = eye.z;

  if (!paused) gGpu.Begin();
  const bool hdr = postproc::Begin(gPost, gWindowWidth, gWindowHeight);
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

// ElectroBench — scene 3 of the single ElectroBench binary: the power-lines (its LAIN)
// scene. 
//
// Like src/scene1.cxx and src/scene2.cxx, this translation unit is NOT a
// program of its own. It exports RunPoleScene(), which main.cxx calls as the
// third scene of the ElectroBench executable.
//

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <GL/glew.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>
#ifndef SDL_GL_SAMPLES
#define SDL_GL_SAMPLES SDL_GL_MULTISAMPLESAMPLES
#endif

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
// --------------------------------------------------------------- math block
struct Vec3 {
  float x, y, z;
};
static inline Vec3 Vec3Add(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 Vec3Scale(const Vec3 &a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline Vec3 Vec3Sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline float Vec3Dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 Vec3Cross(const Vec3 &a, const Vec3 &b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static inline float Vec3Len(const Vec3 &a) {
  return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}
static inline Vec3 Vec3Norm(const Vec3 &a) {
  float l = Vec3Len(a);
  return l > 1e-8f ? Vec3Scale(a, 1.0f / l) : Vec3{0.0f, 1.0f, 0.0f};
}
static inline Vec3 Vec3PerpTo(const Vec3 &v) {
  const Vec3 ref = (std::fabs(v.y) < 0.9f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
  return Vec3Norm(Vec3Cross(v, ref));
}

using Mat4 = std::array<float, 16>;
static void Mat4Identity(Mat4 &m) { m.fill(0.0f); m[0] = m[5] = m[10] = m[15] = 1.0f; }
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
static void Mat4Perspective(Mat4 &m, float fovYDeg, float aspect, float zNear, float zFar) {
  m.fill(0.0f);
  float f = 1.0f / std::tan(fovYDeg * 3.14159265f / 360.0f);
  m[0] = f / aspect;
  m[5] = f;
  m[10] = (zFar + zNear) / (zNear - zFar);
  m[11] = -1.0f;
  m[14] = (2.0f * zFar * zNear) / (zNear - zFar);
}
static void Mat4LookAt(Mat4 &m, const Vec3 &eye, const Vec3 &center, const Vec3 &up) {
  Vec3 f = Vec3Norm(Vec3Sub(center, eye));
  Vec3 s = Vec3Norm(Vec3Cross(f, up));
  Vec3 u = Vec3Cross(s, f);
  Mat4 r{};
  r[0] = s.x;  r[4] = s.y;  r[8] = s.z;
  r[1] = u.x;  r[5] = u.y;  r[9] = u.z;
  r[2] = -f.x; r[6] = -f.y; r[10] = -f.z;
  r[12] = -Vec3Dot(s, eye);
  r[13] = -Vec3Dot(u, eye);
  r[14] = Vec3Dot(f, eye);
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
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
    std::fprintf(stderr, "pole scene: shader %s failed:\n%s\n", name, log);
  }
  return sh;
}

static Program LinkProgram(const char *vsPath, const char *fsPath) {
  std::string vs, fs;
  if (!readAssetText(vsPath, vs)) {
    std::fprintf(stderr,
                 "pole scene: cannot read shader %s: not on disk and not packed "
                 "into this executable (%zu assets packed)\n",
                 vsPath, embeddedAssetCount());
    return {};
  }
  if (!readAssetText(fsPath, fs)) {
    std::fprintf(stderr,
                 "pole scene: cannot read shader %s: not on disk and not packed "
                 "into this executable (%zu assets packed)\n",
                 fsPath, embeddedAssetCount());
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
    char log[2048];
    glGetProgramInfoLog(p.handle, sizeof(log), nullptr, log);
    std::fprintf(stderr, "pole scene: link %s+%s failed:\n%s\n", vsPath, fsPath, log);
  }
  glDeleteShader(v);
  glDeleteShader(fr);
  return p;
}

// ------------------------------------------------------------------ constants
static const char *const gName = "ElectroBench - Scene 3 (Lain)";
static const int WIDTH = 1280, HEIGHT = 720;
static const float kGroundY = 0.0f;
static double gSimTime;
// The sun's path across the 45 s run. It starts as an afternoon sun high on
// the right of the corridor (blue sky, yellow sun), swings down and left to a
// low sunset position (the azimuth keeps turning, so every shadow rotates
// around its caster instead of stretching in one fixed direction), and then
// stays low just above the horizon while the sky settles into orange.
static Vec3 SunDirAt(float t) {
  auto seg = [](float a, float b, float x) {
    float f = (x - a) / (b - a);
    f = std::min(std::max(f, 0.0f), 1.0f);
    return f * f * (3.0f - 2.0f * f);
  };
  // Azimuth is measured from +Z toward +X (which is screen left when the eye
  // looks up the corridor): -18 deg (open sky, upper right of the view) ->
  // +10 deg (just left of the corridor axis) while the sun goes down, so the
  // shadows swing around their casters as it lowers.
  const float azDeg = -18.0f + (10.0f - (-18.0f)) * seg(3.0f, 29.0f, t);
  // Elevation: 24 deg afternoon until t = 4 s -> 2.5 deg at the sunset
  // position (t = 27 s). The sun never goes below the horizon; it stays low
  // there while the sky turns orange around it.
  const float elevDeg = 24.0f + (2.5f - 24.0f) * seg(4.0f, 27.0f, t);
  const float az = azDeg * 3.14159265f / 180.0f;
  const float el = elevDeg * 3.14159265f / 180.0f;
  return Vec3Norm({std::sin(az) * std::cos(el), std::sin(el), std::cos(az) * std::cos(el)});
}
static Vec3 SunDir() { return SunDirAt((float)gSimTime); }
// The cross street's centreline, measured along the corridor. It sits in the
// gap between the 6th and 7th poles of both main lines, so no pole ends up
// standing in the junction itself.
static const float kCrossZ = 58.5f;

// ---------------------------------------------------------------- scene state
static Program gSkyProg, gObjProg, gHudProg;

// Scene 3 is drawn into a half-float MSAA target and finished by the shared
// camera pipeline: every pass writes linear radiance and one ACES composite
// puts the frame on screen, with the bloom pyramid carrying the glare the
// sun, the wet kerb and the galvanised steel actually throw.
static postproc::Pipeline gPost;
static postproc::Settings gPostSettings;

static GLuint gFontTex = 0;
static GLuint gSkyVao = 0, gSkyVbo = 0, gSkyIbo = 0;
static int gSkyIndexCount = 0;

static const float kShadowTexelTarget = 0.055f; 
static const Vec3 kShadowMin{-140.0f, 0.0f, -120.0f};
static const Vec3 kShadowMax{140.0f, 40.0f, 360.0f};
static GLuint gShadowFbo = 0, gShadowTex = 0, gShadowProg = 0;
static GLuint gShadowVao = 0, gShadowIbo = 0;
static GLint gShadowLightVpLoc = -1;
static int gShadowTexSize = 0, gShadowIndexCount = 0;
static bool gShadowReady = false;
static bool gShadowLastSunValid = false;
static Vec3 gShadowLastSun{0.0f, 0.0f, 0.0f};
static double gSkyEnvLastT = -1e30;
static Mat4 gLightVP;
static float gShadowTexelWorld = kShadowTexelTarget, gShadowBias = 0.0f;
static float gShadowNear = 0.0f, gShadowFar = 1.0f; // light-space depth range
static std::vector<unsigned int> gCasterIdx;

static const int kEnvSize = 256;
static GLuint gSkyCube = 0, gSkyEnvFbo = 0, gSkyEnvDepth = 0;
static bool gSkyEnvReady = false;
static GLuint gObjVao = 0, gObjVbo = 0, gObjIbo = 0;
static int gObjIndexCount = 0;
static SDL_Window *gWindow = nullptr;
static SDL_GLContext gContext = nullptr;
static int gWindowWidth = WIDTH, gWindowHeight = HEIGHT;

static int gFrame = 0, gFps = 0, gFrameAccum = 0;
static double gFpsTimer = 0.0;
static double gStartTime = 0.0;
static bool gQuit = false;
static bool gWarmRender = false;
static bool gFusedDone = false;
static bool gStandaloneScene = false;
static double gResultsShownAt = 0.0;
static bool gResultsShown = false;
static double gResultsElapsed = 0.0, gResultsFps = 0.0, gResultsScore = 0.0;
static const double kResultsScreenSeconds = 8.0;
double gFusedPoleScore = 0.0;
double gFusedPoleFps = 0.0;
static framestats::Stats gStats;
static framestats::GpuTimer gGpu;

static const char *gScreenshotPath = nullptr;
static const char *gDumpShadowPath = nullptr; // --dump-shadow-map FILE
static std::vector<float> gShotTimes;
static size_t gNextShot = 0;
static int gWindowWidthOverride = 0;

// ------------------------------------------------------------------- camera
static bool gAutoCam = true;
static Vec3 gCamPos{0.0f, 2.0f, 4.0f};
static float gCamYaw = 0.0f, gCamPitch = -0.06f, gCamDist = 7.0f;

static void UpdateAutoCamera(float t) {
  const float span = 161.0f;   
  float z = 4.0f + std::fmod(t * 2.6f, span);
  gCamPos = {2.0f + std::sin(t * 0.05f) * 0.30f,        
             1.55f + 0.18f * std::sin(t * 0.11f),        
             z};
  Vec3 target{-1.15f, 7.6f, z + 17.0f};
  Vec3 f = Vec3Norm(Vec3Sub(target, gCamPos));
  gCamYaw = std::atan2(-f.x, -f.z);
  gCamPitch = std::asin(f.y) * -1.0f;  
}

static Vec3 OrbitCamPos() {
  float cp = std::cos(gCamPitch), sp = std::sin(gCamPitch);
  Vec3 pos;
  pos.x = gCamPos.x + std::sin(gCamYaw) * cp * gCamDist;
  pos.y = gCamPos.y + sp * gCamDist;
  pos.z = gCamPos.z + std::cos(gCamYaw) * cp * gCamDist;
  if (pos.y < 0.5f) pos.y = 0.5f;                       
  return pos;
}
struct ObjVertex { float x, y, z, nx, ny, nz, r, g, b, mat, alpha; };
static std::vector<ObjVertex> gVerts;
static std::vector<unsigned int> gIdx;

static const float kMatPaint = 0.0f;     
static const float kMatWood = 1.0f;
static const float kMatGround = 2.0f;
static const float kMatShadow = 12.0f;
static const float kMatRoad = 3.0f;
static const float kMatLine = 4.0f;       
static const float kMatCable = 5.0f;
static const float kMatCeramic = 6.0f;
static const float kMatMetal = 7.0f;
static const float kMatWall = 8.0f;
static const float kMatRoof = 9.0f;
static const float kMatGlass = 10.0f;
static const float kMatLeaf = 11.0f;
static const float kMatGlow = 13.0f;     
static const float kMatSteel = 14.0f;
static const float kMatKerb = 15.0f;
static const float kMatConcrete = 16.0f;
static const float kMatPaving = 17.0f;   // concrete slab footways
static const float kMatBark = 18.0f;     // tree trunks and limbs
static const float kMatEnamel = 19.0f;   // painted steel transformer and switch tanks
static const float kMatPoleConcrete = 20.0f; // spun concrete pole shafts
static const float kMatPoleWood = 21.0f; // creosoted timber pole shafts
static const float kMatBlockWall = 22.0f; // concrete block boundary walls
static const Vec3 kConcreteGrey{0.016f, 0.016f, 0.018f};
static const Vec3 kPoleMetal{0.175f, 0.186f, 0.204f};
static const Vec3 kPoleConcrete{0.335f, 0.318f, 0.290f};
static const Vec3 kPoleSteel{0.400f, 0.418f, 0.436f};
static const Vec3 kPoleWood{0.250f, 0.190f, 0.132f};

static const Vec3 kWoodDark{0.165f, 0.115f, 0.085f};  
static const Vec3 kWoodOld{0.230f, 0.180f, 0.140f};   
static const Vec3 kCeramic{0.780f, 0.760f, 0.700f};  
static const Vec3 kCable{0.055f, 0.050f, 0.055f};    
static const Vec3 kCableOld{0.085f, 0.075f, 0.070f};
static const Vec3 kMetal{0.190f, 0.195f, 0.200f};   
static const Vec3 kSteelGalv{0.252f, 0.261f, 0.273f}; 
static const Vec3 kSteelArm{0.014f, 0.014f, 0.016f};  
static const Vec3 kSteelPlate{0.560f, 0.545f, 0.505f};
static const Vec3 kGravel{0.158f, 0.156f, 0.153f};  
static const float kRoadX = 2.6f;    
static const float kRoadHalf = 2.7f;    
static const float kRoadY = 0.030f;

// Looking up the corridor is the shot, except at the cross street, where the
// eye glances down each arm as it passes the mouth the way a driver checks the
// side road, then picks the corridor back up and carries on.
//
// Each look aims at a point 24 m along the arm from the junction centre rather
// than turning by a fixed yaw. A fixed angle is only right for one eye position:
// the dolly covers 2.6 m a second, so the same yaw a second earlier points
// across the front gardens of the near corner and the frame fills with a house
// wall instead of the street. The arm point also carries its own height, a
// little above the road, because the corridor's look point is 26 m up the run
// and deliberately raised to hold the wire web in frame: reusing that pitch
// down a side street pushed the road onto the bottom edge.
static Vec3 CrossLookPoint(float t, const Vec3 &eye, const Vec3 &corridorLook) {
  const float kSpeed = 2.6f;
  const float tJ = (kCrossZ - 4.0f) / kSpeed;   // eye level with the junction
  const float u = t - tJ;                       // seconds either side of that
  if (u <= -2.0f || u >= 7.0f) return corridorLook;
  auto seg = [u](float a, float b) {
    float f = (u - a) / (b - a);
    f = std::min(std::max(f, 0.0f), 1.0f);
    return f * f * (3.0f - 2.0f * f);
  };
  float w;
  if (u < 0.0f) w = seg(-2.0f, -0.7f);
  else if (u < 1.5f) w = 1.0f - 2.0f * seg(0.0f, 1.5f);
  else w = -(1.0f - seg(3.8f, 7.0f));
  if (w == 0.0f) return corridorLook;
  const float armX = w > 0.0f ? kRoadX + 24.0f : kRoadX - 24.0f;
  const float a = std::fabs(w);
  const Vec3 arm{armX, eye.y + 1.35f, kCrossZ};
  return {corridorLook.x + (arm.x - corridorLook.x) * a,
          corridorLook.y + (arm.y - corridorLook.y) * a,
          corridorLook.z + (arm.z - corridorLook.z) * a};
}

static const float kPaintY = 0.050f;
static const float kKerbTopY = 0.190f;
static bool gXformOn = false;
static float gXfS = 0.0f, gXfC = 1.0f, gXfPx = 0.0f, gXfPz = 0.0f;
static void BeginCrossFrame(float px, float pz) {
  gXformOn = true;
  gXfS = 1.0f;   // +90 degrees: local +Z becomes world +X
  gXfC = 0.0f;
  gXfPx = px;
  gXfPz = pz;
}
static void EndCrossFrame() { gXformOn = false; }
static Vec3 XformPoint(const Vec3 &v) {
  if (!gXformOn) return v;
  return {gXfPx + v.x * gXfC + v.z * gXfS, v.y, gXfPz - v.x * gXfS + v.z * gXfC};
}
static Vec3 XformNormal(const Vec3 &n) {
  if (!gXformOn) return n;
  return {n.x * gXfC + n.z * gXfS, n.y, -n.x * gXfS + n.z * gXfC};
}

static void PushVert(const Vec3 &p, const Vec3 &n, const Vec3 &c,
                     float mat = kMatPaint, float alpha = 1.0f) {
  const Vec3 pp = XformPoint(p);
  const Vec3 nn = XformNormal(n);
  gVerts.push_back({pp.x, pp.y, pp.z, nn.x, nn.y, nn.z, c.x, c.y, c.z, mat, alpha});
}
static void AddCylinder(const Vec3 &base, const Vec3 &top, float rBase, float rTop,
                        int segs, const Vec3 &color, float mat = kMatPaint) {
  Vec3 axis = Vec3Norm(Vec3Sub(top, base));
  Vec3 helper = std::abs(axis.y) > 0.9f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
  Vec3 s = Vec3Norm(Vec3Cross(axis, helper));
  Vec3 u = Vec3Cross(axis, s);
  unsigned int start = (unsigned int)gVerts.size();
  for (int i = 0; i <= segs; i++) {
    float a = (float)i / segs * 6.2831853f;
    Vec3 dir = Vec3Add(Vec3Scale(s, std::cos(a)), Vec3Scale(u, std::sin(a)));
    Vec3 n = dir;
    PushVert(Vec3Add(base, Vec3Scale(dir, rBase)), n, color, mat);
    PushVert(Vec3Add(top, Vec3Scale(dir, rTop)), n, color, mat);
  }
  for (int i = 0; i < segs; i++) {
    unsigned int a = start + (unsigned int)i * 2;
    gIdx.push_back(a); gIdx.push_back(a + 1); gIdx.push_back(a + 2);
    gIdx.push_back(a + 1); gIdx.push_back(a + 3); gIdx.push_back(a + 2);
  }
  for (int cap = 0; cap < 2; cap++) {
    Vec3 c = cap ? top : base;
    Vec3 n = cap ? axis : Vec3Scale(axis, -1.0f);
    float r = cap ? rTop : rBase;
    unsigned int ci = (unsigned int)gVerts.size();
    PushVert(c, n, color, mat);
    for (int i = 0; i <= segs; i++) {
      float a = (float)i / segs * 6.2831853f;
      Vec3 dir = Vec3Add(Vec3Scale(s, std::cos(a)), Vec3Scale(u, std::sin(a)));
      PushVert(Vec3Add(c, Vec3Scale(dir, r)), n, color, mat);
    }
    for (int i = 0; i < segs; i++) {
      unsigned int a = ci + 1 + (unsigned int)i;
      if (cap) { gIdx.push_back(ci); gIdx.push_back(a); gIdx.push_back(a + 1); }
      else     { gIdx.push_back(ci); gIdx.push_back(a + 1); gIdx.push_back(a); }
    }
  }
}

static void AddWire(const Vec3 &a, const Vec3 &b, float sag, float radius,
                    int samples, const Vec3 &color, float mat = kMatCable);

static Vec3 WirePoint(const Vec3 &a, const Vec3 &b, float sag, float t) {
  Vec3 delta = Vec3Sub(b, a);
  float len = Vec3Len(delta);
  if (len < 1e-3f) return a;
  Vec3 dir = Vec3Scale(delta, 1.0f / len);
  Vec3 side = Vec3PerpTo(dir);
  Vec3 up = Vec3Norm(Vec3Cross(side, dir));
  float halfSpan = len * 0.5f;
  Vec3 mid = Vec3Add(a, Vec3Scale(delta, 0.5f));
  float x = (t - 0.5f) * len;
  float y = sag * (1.0f - 4.0f * (t - 0.5f) * (t - 0.5f));
  float tail = sag * 0.06f * (std::cosh(x / (halfSpan * 0.72f)) - 1.0f)
             / (float)std::cosh(halfSpan / (halfSpan * 0.72f));
  return Vec3Add(Vec3Add(mid, Vec3Scale(dir, x)), Vec3Scale(up, -y - tail));
}

static std::vector<Vec3> gDropAnchors;
static void AddTelecomBundle(const Vec3 &a, const Vec3 &b, int seed,
                             float radius, int samples, const Vec3 &color) {
  // Bundles run level pole to pole, like the conductors above them.
  const float sag = 0.0f;
  AddWire(a, b, sag, radius, samples, color, kMatCable);
  int drops = 2 + (seed % 2);                    
  for (int i = 0; i < drops; i++) {
    float t = 0.18f + 0.62f * (float)((seed * 13 + i * 29) % 100) / 100.0f;
    Vec3 peel = WirePoint(a, b, sag, t);
    Vec3 p{peel.x, peel.y - 0.035f, peel.z};
    AddCylinder(Vec3Add(peel, Vec3{0, -0.035f, 0}), Vec3Add(peel, Vec3{0, 0.035f, 0}),
                0.030f, 0.030f, 6, kMetal, kMatMetal);
    int best = -1;
    float bestD = 1e9f;
    const size_t n = gDropAnchors.size();
    for (size_t kk = 0; kk < n; kk++) {
      const Vec3 &q = gDropAnchors[(kk + (size_t)seed * 3 + (size_t)i) % n];
      float dxz = std::sqrt((q.x - p.x) * (q.x - p.x) + (q.z - p.z) * (q.z - p.z));
      if (dxz > 11.0f || q.y > p.y - 1.6f) continue;   // too far / uphill
      if (dxz < bestD) { bestD = dxz; best = (int)((kk + (size_t)seed * 3 +
                                                   (size_t)i) % n); }
    }
    if (best >= 0) {
      const Vec3 &q = gDropAnchors[best];
      AddWire(p, q, 0.16f + 0.10f * (float)(i % 2), radius * 0.55f, 9, color,
              kMatCable);
    } else {
      float len = 1.05f + 0.85f * (float)((seed * 23 + i * 13) % 100) / 100.0f;
      Vec3 q{p.x, p.y - len, p.z};
      AddWire(p, q, 0.08f, radius * 0.55f, 5, color, kMatCable);
      AddCylinder(q, Vec3Add(q, Vec3{0, -0.11f, 0}), 0.030f, 0.022f, 6,
                  kCableOld, kMatMetal);
      AddCylinder(Vec3Add(q, Vec3{0, -0.01f, 0}), Vec3Add(q, Vec3{0, 0.06f, 0}),
                  0.026f, 0.026f, 6, kCeramic, kMatCeramic);
    }
  }
}


static void AddWire(const Vec3 &a, const Vec3 &b, float sag, float radius,
                    int samples, const Vec3 &color, float mat) {
  Vec3 delta = Vec3Sub(b, a);
  float len = Vec3Len(delta);
  if (len < 1e-3f) return;

  std::vector<Vec3> centres(samples + 1);
  for (int i = 0; i <= samples; i++) {
    centres[i] = WirePoint(a, b, sag, (float)i / samples);
  }
  unsigned int start = (unsigned int)gVerts.size();
  for (int i = 0; i <= samples; i++) {
    Vec3 t0 = centres[i < samples ? i + 1 : i];
    Vec3 t1 = centres[i > 0 ? i - 1 : i];
    Vec3 tang = Vec3Norm(Vec3Sub(t0, t1));
    Vec3 s2 = Vec3PerpTo(tang);
    Vec3 u2 = Vec3Norm(Vec3Cross(s2, tang));
    for (int k = 0; k < 4; k++) {
      float a2 = (float)k * 1.5707963f;
      Vec3 n = Vec3Add(Vec3Scale(s2, std::cos(a2)), Vec3Scale(u2, std::sin(a2)));
      PushVert(Vec3Add(centres[i], Vec3Scale(n, radius)), n, color, mat);
    }
  }
  for (int i = 0; i < samples; i++) {
    unsigned int r0 = start + (unsigned int)i * 4;
    unsigned int r1 = r0 + 4;
    for (int k = 0; k < 4; k++) {
      unsigned int p0 = r0 + (unsigned int)k;
      unsigned int p1 = r0 + (unsigned int)((k + 1) % 4);
      unsigned int q0 = r1 + (unsigned int)k;
      unsigned int q1 = r1 + (unsigned int)((k + 1) % 4);
      gIdx.push_back(p0); gIdx.push_back(q0); gIdx.push_back(q1);
      gIdx.push_back(p0); gIdx.push_back(q1); gIdx.push_back(p1);
    }
  }
}

static void AddBox(const Vec3 &center, const Vec3 &half, const Vec3 &color,
                   float mat = kMatPaint) {
  static const int quads[6][4] = {
      {0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1},
      {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
  static const Vec3 norms[6] = {{0, 0, 1},  {0, 0, -1}, {1, 0, 0},
                                {-1, 0, 0}, {0, 1, 0},  {0, -1, 0}};
  Vec3 c[8];
  int m = 0;
  for (int dz = -1; dz <= 1; dz += 2)
    for (int dy = -1; dy <= 1; dy += 2)
      for (int dx = -1; dx <= 1; dx += 2)
        c[m++] = {center.x + half.x * dx, center.y + half.y * dy, center.z + half.z * dz};
  for (int q = 0; q < 6; q++) {
    unsigned int s = (unsigned int)gVerts.size();
    for (int k = 0; k < 4; k++) PushVert(c[quads[q][k]], norms[q], color, mat);
    gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
    gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
  }
}

static float Hash01(unsigned int n) {
  n = (n ^ 61u) ^ (n >> 16);
  n *= 9u;
  n ^= n >> 4;
  n *= 0x27d4eb2du;
  n ^= n >> 15;
  return (float)(n & 0x00ffffffu) / 16777216.0f;
}

// Lumpy ellipsoid used for tree crowns, hedge lobes and ground mounds. The
// radius is pushed in and out with a deterministic hash so no two blobs read
// as a perfect ball, and the colour darkens toward the underside, which gives
// the mass depth without a texture. Winding points outward.
static void AddLump(const Vec3 &c, const Vec3 &r, int segs, int rings,
                    const Vec3 &color, float mat, unsigned int seed,
                    float lump = 0.16f, float bottomDark = 0.34f) {
  unsigned int start = (unsigned int)gVerts.size();
  for (int j = 0; j <= rings; j++) {
    float v = (float)j / (float)rings;
    float phi = v * 3.14159265f;
    float sy = std::cos(phi), sr = std::sin(phi);
    for (int i = 0; i <= segs; i++) {
      float th = (float)i / (float)segs * 6.2831853f;
      Vec3 n{std::cos(th) * sr, sy, std::sin(th) * sr};
      float h = Hash01(seed * 7919u + (unsigned int)(j * 173 + i * 37));
      if (j == 0 || j == rings) h = 0.5f;   // keep the poles closed
      float d = 1.0f + (h - 0.5f) * 2.0f * lump;
      Vec3 p{c.x + n.x * r.x * d, c.y + n.y * r.y * d, c.z + n.z * r.z * d};
      Vec3 nn = Vec3Norm({n.x / std::max(r.x, 1e-3f), n.y / std::max(r.y, 1e-3f),
                          n.z / std::max(r.z, 1e-3f)});
      float up = std::min(std::max(n.y * 0.5f + 0.5f, 0.0f), 1.0f);
      float shade = (1.0f - bottomDark) * (1.0f - up * up) + 1.06f * up * up;
      float var = 0.86f + 0.28f * Hash01(seed * 104729u + (unsigned int)(j * 59 + i * 13));
      PushVert(p, nn, Vec3Scale(color, shade * var), mat);
    }
  }
  for (int j = 0; j < rings; j++) {
    for (int i = 0; i < segs; i++) {
      unsigned int a = start + (unsigned int)(j * (segs + 1) + i);
      unsigned int b = a + (unsigned int)(segs + 1);
      gIdx.push_back(a); gIdx.push_back(a + 1); gIdx.push_back(b);
      gIdx.push_back(a + 1); gIdx.push_back(b + 1); gIdx.push_back(b);
    }
  }
}

enum PoleModel {
  kPoleConcreteModel = 0,
  kPoleSteelModel = 1,
  kPoleWoodModel = 2,
  kPoleHFrameModel = 3,
};
struct PoleSpec {
  float x, z; float height; bool transformer; bool serviceSpool;
  float leanX, leanZ;
  int model = kPoleConcreteModel;
  int variant = 0;
};
// Per-model shaft taper: concrete 32 cm at the foot to 19 cm at the top,
// steel a little slimmer, timber pole the classic heavier base.
static float ModelRootRadius(int model) {
  if (model == kPoleWoodModel) return 0.150f;
  if (model == kPoleSteelModel) return 0.155f;
  return 0.168f;
}
static float ModelTopRadius(int model) {
  if (model == kPoleWoodModel) return 0.090f;
  if (model == kPoleSteelModel) return 0.088f;
  return 0.100f;
}
static Vec3 PoleAxisAt(const PoleSpec &p, float h) {
  float f = h / p.height;
  return {p.x + p.leanX * f, h, p.z + p.leanZ * f};
}
static float TrunkRadius(const PoleSpec &p, float h) {
  float f = std::min(std::max(h / p.height, 0.0f), 1.25f);
  return ModelRootRadius(p.model) +
         (ModelTopRadius(p.model) - ModelRootRadius(p.model)) * f;
}

// Where a span with no insulator to hang from actually meets the shaft.
// A span that ends on PoleAxisAt() disappears into the pole and looks attached;
// one that stops a fixed offset away from the axis (0.2 m, 0.9 m, whatever the
// scatter picked) leaves a gap of daylight and reads as hanging in midair.
// This returns the point on the trunk's surface facing `toward`, so the run
// visibly starts and stops on the pole it names.
static Vec3 PoleSurfaceToward(const PoleSpec &p, float h, const Vec3 &toward) {
  const Vec3 axis = PoleAxisAt(p, h);
  const float dx = toward.x - axis.x;
  const float dz = toward.z - axis.z;
  const float d = std::sqrt(dx * dx + dz * dz);
  if (d < 1e-4f) return axis;
  const float r = TrunkRadius(p, h) + 0.012f;  // the cable sits on the surface
  return {axis.x + dx / d * r, h, axis.z + dz / d * r};
}
static std::vector<PoleSpec> gLineA, gLineB;
// Reaches are signed offsets from the shaft along the road side axis: positive
// is over the road, negative over the footway. Japanese concrete poles carry
// long crossarms that span BOTH sides of the shaft, with rows of pin insulators
// on them, so the bars are centred on the pole and the wire attachment reads
// the same numbers as the hardware.
static float PoleRoadSide(const PoleSpec &p) { return p.x < kRoadX ? 1.0f : -1.0f; }
static const float kArmDrop = 0.55f;      // primary arm below the pole top
static const float kArmGap = 1.10f;       // primary to low-voltage arm gap
static const float kTelecomDrop = 2.55f;  // primary arm to telecom bracket
static const float kTopSpools[2] = {-0.60f, 0.60f};

// Japanese poles do not carry one long symmetrical crossarm. Each pole copies
// one of two layouts seen in street photos: a single long top arm toward the
// road with three pin insulators and rod brackets on the far side, or a stack
// of long bars on the road side over a bank of light finned transformers.
struct PoleArm {
  float dx, dz;   // unit horizontal direction from the shaft axis
  float r0, r1;   // start and end reach from the shaft along that direction
  float y;        // arm height
  float t[4];     // insulator positions as fractions of r0..r1
  int n;          // number of insulators
  int kind;       // 0 = steel channel arm, 1 = round rod bracket
};
struct PolePlan {
  PoleArm prim[2]; int nPrim;
  PoleArm low[2];  int nLow;
  int primArm[4], primIns[4];  // wire attachment: arm index and insulator
  int lowArm[4], lowIns[4];
  int style;           // 0 = photo A (twin barrel cans), 1 = photo B (can stack)
  float armY, lowY, telY;
  float spReach[2];    // top spool positions toward the road
  float telReach;      // telecom drop bracket length toward the road
};
static PoleArm MakeArm(float side, float deg, float r0, float r1, float y,
                       const float *t, int n, int kind = 0) {
  float a = deg * 0.0174533f;
  PoleArm arm;
  arm.dx = side * std::cos(a);
  arm.dz = std::sin(a);
  arm.r0 = r0; arm.r1 = r1; arm.y = y;
  arm.kind = kind;
  arm.n = n;
  for (int k = 0; k < 4; k++) arm.t[k] = (k < n) ? t[k] : t[n - 1];
  return arm;
}
static PolePlan MakePolePlan(const PoleSpec &p) {
  // Two pole layouts copied from Japanese utility-pole photos. Style 0: one
  // long top arm toward the road with three pin insulators, a round rod
  // bracket each side, a two-level comm cluster and two dark barrel cans
  // straddling the shaft. Style 1: a stack of long bars all on the road side,
  // three light ribbed transformers under them and a small can far side.
  PolePlan pl;
  const float side = PoleRoadSide(p);
  const unsigned int hb = (unsigned int)(std::fabs(p.z) * 173.0f) +
                          (unsigned int)(std::fabs(p.x) * 29.0f);
  const int style = (Hash01(hb + 7u) < 0.5f) ? 0 : 1;
  pl.style = style;
  const float armY = p.height - (style == 0 ? 0.78f : 0.80f);
  const float lowY = p.height - (style == 0 ? 2.05f : 2.08f);
  // Style 1 stacks the comm bars right under the power bars so the three
  // transformers hang from the lower bar clear of the boxes and loops.
  const float telY = armY - (style == 0 ? kTelecomDrop : 2.10f);
  pl.armY = armY; pl.lowY = lowY; pl.telY = telY;
  if (style == 0) {
    static const float a0t[3] = {0.26f, 0.54f, 0.84f};
    static const float a1t[1] = {0.93f};
    static const float l0t[3] = {0.30f, 0.60f, 0.88f};
    static const float l1t[1] = {0.92f};
    pl.prim[0] = MakeArm(side, 0.0f, 0.10f, 2.12f, armY, a0t, 3, 0);
    pl.prim[1] = MakeArm(-side, 0.0f, 0.10f, 1.46f, armY - 0.28f, a1t, 1, 1);
    pl.low[0] = MakeArm(side, 0.0f, 0.10f, 1.72f, lowY, l0t, 3, 0);
    pl.low[1] = MakeArm(-side, 0.0f, 0.10f, 1.40f, lowY - 0.26f, l1t, 1, 1);
  } else {
    static const float a0t[3] = {0.26f, 0.56f, 0.88f};
    static const float a1t[4] = {0.22f, 0.46f, 0.68f, 0.90f};
    static const float l0t[3] = {0.28f, 0.60f, 0.88f};
    static const float l1t[1] = {0.92f};
    pl.prim[0] = MakeArm(side, 0.0f, 0.10f, 1.92f, armY, a0t, 3, 0);
    pl.prim[1] = MakeArm(side, 0.0f, 0.10f, 1.98f, armY - 0.56f, a1t, 4, 0);
    pl.low[0] = MakeArm(side, 0.0f, 0.10f, 1.62f, lowY, l0t, 3, 0);
    pl.low[1] = MakeArm(-side, 0.0f, 0.10f, 0.62f, lowY - 0.30f, l1t, 1, 1);
  }
  pl.nPrim = 2;
  pl.nLow = 2;
  if (style == 0) {
    pl.primArm[0] = 0; pl.primIns[0] = 0;
    pl.primArm[1] = 0; pl.primIns[1] = 1;
    pl.primArm[2] = 0; pl.primIns[2] = 2;
    pl.primArm[3] = 1; pl.primIns[3] = 0;
  } else {
    pl.primArm[0] = 0; pl.primIns[0] = 0;
    pl.primArm[1] = 0; pl.primIns[1] = 2;
    pl.primArm[2] = 1; pl.primIns[2] = 1;
    pl.primArm[3] = 1; pl.primIns[3] = 3;
  }
  pl.lowArm[0] = 0; pl.lowIns[0] = 0;
  pl.lowArm[1] = 0; pl.lowIns[1] = 1;
  pl.lowArm[2] = 0; pl.lowIns[2] = 2;
  pl.lowArm[3] = 1; pl.lowIns[3] = 0;
  pl.spReach[0] = 0.28f;
  pl.spReach[1] = 0.62f;
  pl.telReach = 0.54f;
  return pl;
}
static Vec3 ArmInsBase(const PoleSpec &p, const PoleArm &arm, int k) {
  Vec3 a = PoleAxisAt(p, arm.y);
  const float rr = arm.r0 + (arm.r1 - arm.r0) * arm.t[k];
  return {a.x + arm.dx * rr, arm.y + 0.087f, a.z + arm.dz * rr};
}
static Vec3 ArmInsulatorTop(const PoleSpec &p, int i) {
  const PolePlan pl = MakePolePlan(p);
  i = ((i % 4) + 4) % 4;
  const PoleArm &arm = pl.prim[pl.primArm[i]];
  const int k = pl.primIns[i] < arm.n ? pl.primIns[i] : arm.n - 1;
  return Vec3Add(ArmInsBase(p, arm, k), Vec3{0, 0.205f, 0});
}
static Vec3 Arm2InsulatorTop(const PoleSpec &p, int i) {
  const PolePlan pl = MakePolePlan(p);
  i = ((i % 4) + 4) % 4;
  const PoleArm &arm = pl.low[pl.lowArm[i]];
  const int k = pl.lowIns[i] < arm.n ? pl.lowIns[i] : arm.n - 1;
  return Vec3Add(ArmInsBase(p, arm, k), Vec3{0, 0.205f, 0});
}
static Vec3 TelecomBracketTop(const PoleSpec &p, float reach) {
  const PolePlan pl = MakePolePlan(p);
  const Vec3 a = PoleAxisAt(p, pl.telY);
  const float spread = pl.style == 0 ? 1.10f : 0.80f;
  return {a.x + PoleRoadSide(p) * spread * reach, pl.telY + 0.15f,
          a.z + 0.08f * reach};
}
static Vec3 PoleTopInsulatorTop(const PoleSpec &p) {
  Vec3 a = PoleAxisAt(p, p.height + 0.24f);
  return {a.x, p.height + 0.24f, a.z};
}
static Vec3 TopBracketInsulatorTop(const PoleSpec &p, float reach) {
  Vec3 a = PoleAxisAt(p, p.height + 0.24f);
  const PolePlan pl = MakePolePlan(p);
  const float r = reach < 0.0f ? pl.spReach[0] : pl.spReach[1];
  return {a.x + PoleRoadSide(p) * r, p.height + 0.24f, a.z};
}

static void AddInsulator(const Vec3 &ib) {
  AddCylinder(ib, Vec3Add(ib, Vec3{0, 0.055f, 0}), 0.052f, 0.046f, 6, kMetal,
              kMatMetal);
  float iy = ib.y + 0.055f;
  for (int i = 0; i < 3; i++) {
    float f = (float)i;
    AddCylinder({ib.x, iy, ib.z}, {ib.x, iy + 0.036f, ib.z}, 0.060f - 0.004f * f,
                0.085f - 0.006f * f, 8, kCeramic, kMatCeramic);
    iy += 0.036f;
  }
  AddCylinder({ib.x, iy, ib.z}, {ib.x, iy + 0.050f, ib.z}, 0.068f, 0.040f, 8,
              kCeramic, kMatCeramic);
  Vec3 top = Vec3Add(ib, Vec3{0, 0.205f, 0});
  for (float s : {-1.0f, 1.0f})
    AddWire(top, {ib.x + s * 0.080f, ib.y + 0.150f, ib.z + 0.030f}, 0.004f,
            0.006f, 3, kCable, kMatCable);
}

static void AddBoxYaw(const Vec3 &center, const Vec3 &half, float yaw,
                      const Vec3 &color, float mat = kMatPaint) {
  static const int quads[6][4] = {
      {0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1},
      {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
  const float cy = std::cos(yaw), sy = std::sin(yaw);
  const Vec3 ax{cy, 0.0f, sy}, az{-sy, 0.0f, cy}, ay{0.0f, 1.0f, 0.0f};
  const Vec3 nrm[6] = {Vec3Scale(az, -1.0f), az, Vec3Scale(ay, -1.0f),
                       ay, Vec3Scale(ax, -1.0f), ax};
  Vec3 c[8];
  int m = 0;
  for (int dz = -1; dz <= 1; dz += 2)
    for (int dy = -1; dy <= 1; dy += 2)
      for (int dx = -1; dx <= 1; dx += 2) {
        float lx = half.x * (float)dx, ly = half.y * (float)dy,
              lz = half.z * (float)dz;
        c[m++] = {center.x + ax.x * lx + az.x * lz,
                  center.y + ay.y * ly,
                  center.z + ax.z * lx + az.z * lz};
      }
  for (int q = 0; q < 6; q++) {
    unsigned int s = (unsigned int)gVerts.size();
    for (int k = 0; k < 4; k++) PushVert(c[quads[q][k]], nrm[q], color, mat);
    gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
    gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
  }
}

// One short channel arm: web, flanges, closed end, U-bolt clamp, knee brace,
// shaft band and its insulators. `big` marks the primary arms.
static void AddArmHardware(const PoleSpec &p, const PoleArm &arm,
                           const Vec3 &col, float mat, bool big) {
  const Vec3 c = PoleAxisAt(p, arm.y);
  const Vec3 d{arm.dx, 0.0f, arm.dz};
  const float yaw = std::atan2(d.z, d.x);
  if (arm.kind == 1) {
    // Round rod bracket with a dark clamp head at its tip and a short stay.
    const Vec3 a{c.x + d.x * arm.r0, arm.y, c.z + d.z * arm.r0};
    const Vec3 b{c.x + d.x * arm.r1, arm.y, c.z + d.z * arm.r1};
    AddCylinder(a, b, 0.026f, 0.021f, 8, kSteelGalv, kMatSteel);
    const Vec3 end{c.x + d.x * (arm.r1 + 0.03f), arm.y,
                   c.z + d.z * (arm.r1 + 0.03f)};
    AddBoxYaw(end, {0.050f, 0.092f, 0.070f}, yaw, kMetal, kMatMetal);
    AddBoxYaw({end.x, end.y - 0.02f, end.z}, {0.032f, 0.072f, 0.052f}, yaw,
              {0.085f, 0.085f, 0.085f}, kMatEnamel);
    const float bandY = arm.y;
    const Vec3 band = PoleAxisAt(p, bandY);
    const float br = TrunkRadius(p, bandY);
    AddCylinder({band.x, bandY - 0.032f, band.z}, {band.x, bandY + 0.032f, band.z},
                br + 0.026f, br + 0.026f, 10, kSteelArm, kMatSteel);
    for (int k = 0; k < arm.n; k++) AddInsulator(ArmInsBase(p, arm, k));
    return;
  }
  const float len = arm.r1 - arm.r0;
  const float rm = arm.r0 + len * 0.5f;
  const Vec3 mid{c.x + d.x * rm, arm.y, c.z + d.z * rm};
  const float depth = big ? 0.050f : 0.042f;
  AddBoxYaw(mid, {len * 0.5f, depth, 0.011f}, yaw, col, mat);
  AddBoxYaw({mid.x, mid.y + depth - 0.002f, mid.z},
            {len * 0.5f, 0.011f, depth}, yaw, col, mat);
  AddBoxYaw({mid.x, mid.y - depth + 0.002f, mid.z},
            {len * 0.5f, 0.011f, depth}, yaw, col, mat);
  const Vec3 end{c.x + d.x * arm.r1, arm.y, c.z + d.z * arm.r1};
  AddBoxYaw(end, {0.030f, depth + 0.038f, depth + 0.014f}, yaw, col, mat);
  const Vec3 clamp{c.x + d.x * (arm.r0 + 0.17f), arm.y,
                   c.z + d.z * (arm.r0 + 0.17f)};
  AddBoxYaw(clamp, {0.028f, depth + 0.044f, depth + 0.020f}, yaw, kMetal,
            kMatMetal);
  const float by = arm.y - (big ? 0.55f : 0.34f);
  const Vec3 ba = PoleAxisAt(p, by);
  const float br = TrunkRadius(p, by);
  const Vec3 braceEnd{mid.x - d.x * len * 0.26f, arm.y - depth - 0.01f,
                      mid.z - d.z * len * 0.26f};
  AddCylinder({ba.x + d.x * br, by, ba.z + d.z * br}, braceEnd, 0.026f, 0.022f,
              6, kSteelArm, kMatSteel);
  const Vec3 band = PoleAxisAt(p, arm.y);
  const float rr = TrunkRadius(p, arm.y);
  AddCylinder({band.x, arm.y - 0.032f, band.z}, {band.x, arm.y + 0.032f, band.z},
              rr + 0.026f, rr + 0.026f, 10, kSteelArm, kMatSteel);
  for (int k = 0; k < arm.n; k++) AddInsulator(ArmInsBase(p, arm, k));
}

static void AddStepBolts(const PoleSpec &p, float from, float to, float side) {
  int i = 0;
  for (float h = from; h <= to + 1e-3f; h += 0.30f, i++) {
    float s = (i & 1) ? -side : side;
    Vec3 a = PoleAxisAt(p, h);
    float r = TrunkRadius(p, h);
    AddCylinder({a.x + s * (r - 0.02f), h, a.z}, {a.x + s * (r + 0.10f), h, a.z},
                0.024f, 0.019f, 5, kSteelArm, kMatSteel);
  }
}

static void AddGuyWire(const PoleSpec &p, float side, float zSign) {
  float hAtt = p.height - 0.95f;
  Vec3 att = PoleAxisAt(p, hAtt);
  float r = TrunkRadius(p, hAtt);
  att.x += side * (r + 0.11f);
  AddBox({att.x - side * 0.06f, att.y, att.z}, {0.05f, 0.13f, 0.09f}, kSteelArm,
         kMatSteel);
  Vec3 mid{att.x + side * 0.13f, att.y - 0.44f, att.z + zSign * 0.28f};
  AddCylinder(att, mid, 0.026f, 0.023f, 5, kSteelGalv, kMatSteel);
  Vec3 anc{p.x + side * 0.62f, 0.34f, p.z + zSign * 3.40f};
  AddWire(mid, anc, 0.03f, 0.015f, 5, kSteelGalv, kMatSteel);
  // White porcelain guy-wire strain insulator part-way down the stay.
  {
    Vec3 ball = Vec3Add(mid, Vec3Scale(Vec3Sub(anc, mid), 0.34f));
    AddLump(ball, {0.072f, 0.092f, 0.072f}, 10, 6, kCeramic, kMatCeramic,
            (unsigned int)std::fabs(p.z * 13.0f + 5.0f), 0.025f, 0.18f);
  }
  AddCylinder({anc.x - side * 0.30f, -0.10f, anc.z}, {anc.x, 0.42f, anc.z},
              0.042f, 0.032f, 6, kSteelGalv, kMatSteel);
  // Sunk block with a soil mound around the foot instead of a cube resting on
  // the verge.
  AddBox({anc.x - side * 0.13f, 0.11f, anc.z}, {0.36f, 0.14f, 0.36f},
         {0.230f, 0.222f, 0.208f}, kMatPaint);
  AddLump({anc.x - side * 0.13f, 0.01f, anc.z}, {0.62f, 0.09f, 0.62f}, 9, 3,
          {0.058f, 0.060f, 0.044f}, kMatGround,
          (unsigned int)std::fabs(anc.x * 31.0f + anc.z * 17.0f), 0.20f, 0.0f);
  // Yellow-and-black guard sleeve on the lower guy wire.
  for (int k = 0; k < 5; k++) {
    float t0 = 0.08f + 0.075f * (float)k;
    float t1 = t0 + 0.075f;
    Vec3 g0 = Vec3Add(anc, Vec3Scale(Vec3Sub(mid, anc), t0));
    Vec3 g1 = Vec3Add(anc, Vec3Scale(Vec3Sub(mid, anc), t1));
    const Vec3 col = (k % 2 == 0) ? Vec3{0.640f, 0.560f, 0.100f}
                                  : Vec3{0.045f, 0.045f, 0.045f};
    AddCylinder(g0, g1, 0.036f, 0.036f, 6, col, kMatPaint);
  }
}
static void AddSlackCoil(const PoleSpec &p, float h, float side, int turns,
                         float radius, float pitch) {
  float r0 = TrunkRadius(p, h);
  Vec3 a = PoleAxisAt(p, h);
  float cx = a.x + side * (r0 + radius);
  const int steps = turns * 12;
  const float coilRun = (float)turns * radius * 0.62f;
  AddCylinder({a.x + side * (r0 - 0.02f), h + pitch * 0.5f, a.z},
              {cx, h + pitch * 0.5f, a.z}, 0.022f, 0.022f, 5, kSteelArm,
              kMatSteel);
  Vec3 prev{cx + radius * 0.28f, h + pitch * 0.5f, a.z};
  for (int i = 1; i <= steps; i++) {
    float t = (float)i / (float)steps;
    float ang = t * (float)turns * 6.28318f;
    Vec3 cur{cx + radius * 0.28f * std::cos(ang),
             h + pitch * 0.5f + radius * std::sin(ang),
             a.z + coilRun * t};
    AddWire(prev, cur, 0.0f, 0.0115f, 2, kCable, kMatCable);
    prev = cur;
  }
  AddWire(prev, {a.x + side * (r0 + 0.03f), h + pitch * 0.5f + 0.06f, a.z},
          0.05f, 0.0115f, 8, kCable, kMatCable);
}

static void AddSlackLoop(const PoleSpec &p, float h, float side, float radius) {
  float r0 = TrunkRadius(p, h);
  Vec3 a = PoleAxisAt(p, h);
  const int steps = 22;
  Vec3 prev = a;
  for (int i = 1; i <= steps; i++) {
    float t = (float)i / (float)steps;
    float ang = 3.14159f * t;
    Vec3 cur{a.x + side * (r0 + 0.10f + radius * std::sin(ang) * 0.85f),
             h - radius * (1.0f - std::cos(ang)) * 0.5f,
             a.z};
    AddWire(prev, cur, 0.0f, 0.0115f, 2, kCable, kMatCable);
    prev = cur;
  }
  AddWire(prev, a, 0.0f, 0.0115f, 2, kCable, kMatCable);
}
static void AddPylon(float x, float z, float height) {
  const Vec3 steel{0.170f, 0.172f, 0.180f};
  const Vec3 galv{0.215f, 0.220f, 0.232f};
  const float footHalf = height * 0.175f;   
  const float kneeY = height * 0.34f;      
  const float kneeHalf = footHalf * 0.46f;
  const float topHalf = height * 0.048f;
  for (int c = 0; c < 4; c++) {
    float sx = (c == 0 || c == 3) ? -1.0f : 1.0f;
    float sz = (c < 2) ? -1.0f : 1.0f;
    AddBox({x + sx * footHalf, 0.16f, z + sz * footHalf},
           {0.78f, 0.16f, 0.78f}, {0.255f, 0.250f, 0.238f}, kMatConcrete);
  }
  for (int c = 0; c < 4; c++) {
    float sx = (c == 0 || c == 3) ? -1.0f : 1.0f;
    float sz = (c < 2) ? -1.0f : 1.0f;
    AddCylinder({x + sx * footHalf, 0.12f, z + sz * footHalf},
                {x + sx * kneeHalf, kneeY, z + sz * kneeHalf}, 0.195f,
                0.145f, 5, steel, kMatSteel);
  }
  for (int c = 0; c < 4; c++) {
    float sx = (c == 0 || c == 3) ? -1.0f : 1.0f;
    float sz = (c < 2) ? -1.0f : 1.0f;
    AddCylinder({x + sx * kneeHalf, kneeY, z + sz * kneeHalf},
                {x + sx * topHalf, height, z + sz * topHalf}, 0.145f, 0.095f,
                5, steel, kMatSteel);
  }
  for (int s = 0; s < 4; s++) {
    float ax = (s == 0 || s == 3) ? -kneeHalf : kneeHalf;
    float az = (s < 2) ? -kneeHalf : kneeHalf;
    AddCylinder({x + ax, kneeY, z + az}, {x - ax, kneeY, z + az}, 0.105f,
                0.105f, 4, steel, kMatSteel);
    AddCylinder({x + ax, kneeY, z + az}, {x + ax, kneeY, z - az}, 0.105f,
                0.105f, 4, steel, kMatSteel);
  }
  for (float t = 0.0f; t < 0.94f; t += 0.235f) {
    float h = kneeY * (t + 0.118f);
    float hb = footHalf + (kneeHalf - footHalf) * ((t + 0.118f));
    for (int s = 0; s < 4; s++) {
      int n = (s + 1) & 3;
      float a0x = (s == 0 || s == 3) ? -hb : hb;
      float a0z = (s < 2) ? -hb : hb;
      float a1x = (n == 0 || n == 3) ? -hb : hb;
      float a1z = (n < 2) ? -hb : hb;
      AddCylinder({x + a0x, h, z + a0z}, {x + a1x, h + kneeY * 0.235f,
                                         z + a1z}, 0.085f, 0.085f, 3, steel,
                  kMatSteel);
    }
  }
  auto crossarm = [&](float y, float halfLen) {
    AddBox({x, y + 0.38f, z}, {halfLen, 0.38f, 0.42f}, steel, kMatSteel);
    AddBox({x, y - 0.34f, z}, {halfLen, 0.34f, 0.38f}, steel, kMatSteel);
    int bays = (int)(halfLen / 1.9f);
    for (int b = -bays; b <= bays; b++) {
      float bx = b * 1.9f;
      AddCylinder({x + bx, y - 0.34f, z}, {x + bx, y + 0.38f, z}, 0.105f,
                  0.105f, 4, steel, kMatSteel);
      if (std::fabs(bx) > topHalf + 0.4f && std::fabs(bx) < halfLen - 1.0f) {
        float sgn = bx < 0.0f ? -1.0f : 1.0f;
        AddCylinder({x + bx, y - 0.34f, z},
                    {x + bx - sgn * 1.9f, y - 1.45f, z}, 0.085f, 0.085f, 3,
                    steel, kMatSteel);
      }
    }
  };
  const float upperY = height * 0.735f, lowerY = height * 0.545f;
  crossarm(upperY, height * 0.345f);
  crossarm(lowerY, height * 0.265f);

  const Vec3 shed{0.300f, 0.288f, 0.262f};  
  auto insulator = [&](float ix, float iy) {
    AddBox({ix, iy + 0.13f, z}, {0.24f, 0.19f, 0.24f}, galv, kMatSteel);
    const float drop = 1.55f;             
    AddCylinder({ix, iy - 0.05f, z}, {ix, iy - drop - 0.05f, z}, 0.055f,
                0.046f, 5, steel, kMatSteel);
    const int sheds = 7;
    for (int i = 0; i < sheds; i++) {
      float t = (float)(i + 1) / (float)(sheds + 1);
      float y = iy - 0.05f - drop * t;
      float rr = 0.150f - 0.052f * t;     
      AddCylinder({ix, y - 0.042f, z}, {ix, y + 0.042f, z}, rr, rr, 6,
                  shed, kMatCeramic);
    }
    AddCylinder({ix, iy - drop - 0.04f, z}, {ix, iy - drop - 0.34f, z},
                0.050f, 0.040f, 6, steel, kMatSteel);
  };
  {
    const float uh = height * 0.345f, lh = height * 0.265f;
    for (float f : {0.94f, 0.66f, 0.38f})
      insulator(x + uh * f, upperY + 0.02f);
    for (float f : {0.90f, 0.58f})
      insulator(x - lh * f, lowerY + 0.02f);
  }
}

// ---------------------------------------------------- modern pole hardware
static void AddPoleShaft(const PoleSpec &p, int model) {
  const float jointH = p.height * 0.46f;
  Vec3 b = PoleAxisAt(p, kGroundY);
  Vec3 m = PoleAxisAt(p, jointH);
  Vec3 t = PoleAxisAt(p, p.height);
  float rb = TrunkRadius(p, kGroundY);
  float rm = TrunkRadius(p, jointH);
  float rt = TrunkRadius(p, p.height);
  if (model == kPoleWoodModel) {
    // Creosoted timber pole: two lengths of slightly irregular taper, a
    // weathered cap and steel bands where the arms and stay wires bite in.
    AddCylinder(b, m, rb, rm, 10, kPoleWood, kMatPoleWood);
    AddCylinder(m, t, rm, rt, 10, kPoleWood, kMatPoleWood);
    AddCylinder({t.x, p.height - 0.025f, t.z}, {t.x, p.height + 0.035f, t.z},
                rt + 0.012f, rt + 0.002f, 10, {0.090f, 0.086f, 0.080f},
                kMatMetal);
    for (float h : {0.55f, p.height - kArmDrop - 0.07f,
                    p.height - kArmDrop - kArmGap - 0.07f,
                    p.height - kArmDrop - kTelecomDrop}) {
      Vec3 c = PoleAxisAt(p, h);
      float r = TrunkRadius(p, h);
      AddCylinder({c.x, h - 0.035f, c.z}, {c.x, h + 0.035f, c.z},
                  r + 0.012f, r + 0.012f, 10, kSteelGalv, kMatMetal);
    }
    return;
  }
  if (model == kPoleSteelModel) {
    // Galvanised steel tube: two lengths with a flanged sleeve at the joint.
    AddCylinder(b, m, rb, rm, 14, kPoleSteel, kMatSteel);
    AddCylinder(m, t, rm * 0.992f, rt, 12, kPoleSteel, kMatSteel);
    AddCylinder({m.x, jointH - 0.060f, m.z}, {m.x, jointH + 0.060f, m.z},
                rm + 0.017f, rm + 0.017f, 12, kSteelGalv, kMatMetal);
    for (float h : {0.34f, 1.10f, 2.30f, p.height - kArmDrop - kArmGap,
                    p.height - kArmDrop - kTelecomDrop, p.height - 0.95f}) {
      Vec3 c = PoleAxisAt(p, h);
      float r = TrunkRadius(p, h);
      AddCylinder({c.x, h - 0.030f, c.z}, {c.x, h + 0.030f, c.z},
                  r + 0.011f, r + 0.011f, 10, kSteelGalv, kMatMetal);
    }
    return;
  }
  // Spun reinforced-concrete pole, the standard Japanese distribution pole:
  // a pale grey tapered shaft cast in two lengths, with a faint joint seam,
  // a cast lifting hole and zinc-plated band clamps at the hardware heights.
  AddCylinder(b, m, rb, rm, 16, kPoleConcrete, kMatPoleConcrete);
  AddCylinder(m, t, rm * 0.994f, rt, 16, kPoleConcrete, kMatPoleConcrete);
  AddCylinder({m.x, jointH - 0.02f, m.z}, {m.x, jointH + 0.02f, m.z},
              rm + 0.004f, rm + 0.004f, 16, Vec3Scale(kPoleConcrete, 0.80f),
              kMatPoleConcrete);
  AddCylinder({t.x, p.height - 0.02f, t.z}, {t.x, p.height + 0.02f, t.z},
              rt + 0.008f, rt + 0.004f, 14, kSteelGalv, kMatMetal);
  {
    Vec3 hc = PoleAxisAt(p, 1.62f);
    float hr = TrunkRadius(p, 1.62f);
    float side = PoleRoadSide(p);
    AddCylinder({hc.x + side * (hr - 0.004f), 1.62f, hc.z},
                {hc.x + side * (hr + 0.022f), 1.62f, hc.z}, 0.036f, 0.030f, 6,
                {0.060f, 0.056f, 0.050f}, kMatPaint);
  }
  for (float h : {1.10f, 2.30f, p.height - kArmDrop - kArmGap,
                  p.height - kArmDrop - kTelecomDrop, p.height - 0.95f}) {
    Vec3 c = PoleAxisAt(p, h);
    float r = TrunkRadius(p, h);
    AddCylinder({c.x, h - 0.030f, c.z}, {c.x, h + 0.030f, c.z},
                r + 0.011f, r + 0.011f, 10, kSteelGalv, kMatMetal);
  }
}

static void AddPoleFoot(const PoleSpec &p, int model) {
  Vec3 base = PoleAxisAt(p, kGroundY);
  AddCylinder({base.x, kGroundY - 0.02f, base.z}, {base.x, 0.10f, base.z},
              0.50f, 0.32f, 8, {0.30f, 0.24f, 0.18f}, kMatGround);
  float r = TrunkRadius(p, 0.05f);
  if (model == kPoleSteelModel) {
    AddCylinder({base.x, 0.03f, base.z}, {base.x, 0.29f, base.z}, r + 0.083f,
                r + 0.053f, 10, kSteelArm, kMatSteel);
  } else if (model == kPoleWoodModel) {
    AddCylinder({base.x, 0.02f, base.z}, {base.x, 0.20f, base.z}, r + 0.035f,
                r + 0.028f, 10, {0.245f, 0.236f, 0.220f}, kMatConcrete);
  }
}

static void AddRiserDuct(const PoleSpec &p, float side) {
  const float ductR = 0.038f;
  const Vec3 duct{0.128f, 0.126f, 0.120f};
  const float h0 = 0.26f, h1 = p.height - 1.05f;
  Vec3 a = PoleAxisAt(p, h0);
  Vec3 b = PoleAxisAt(p, h1);
  a.x -= side * (TrunkRadius(p, h0) + ductR + 0.006f);
  b.x -= side * (TrunkRadius(p, h1) + ductR + 0.006f);
  AddCylinder(a, b, ductR, ductR, 8, duct, kMatMetal);
  for (float h = 0.75f; h < h1; h += 1.35f) {
    Vec3 c = PoleAxisAt(p, h);
    float r = TrunkRadius(p, h);
    AddBox({c.x - side * (r + ductR + 0.012f), h, c.z}, {0.052f, 0.024f, 0.050f},
           kSteelGalv, kMatSteel);
  }
  // the sweep where the duct turns into the ground, then a service box
  AddCylinder(a, {a.x + side * 0.13f, 0.055f, a.z}, ductR, ductR * 0.92f, 8, duct,
              kMatMetal);
  Vec3 sb = PoleAxisAt(p, 1.75f);
  sb.x -= side * (TrunkRadius(p, 1.75f) + ductR + 0.075f);
  AddBox(sb, {0.085f, 0.145f, 0.115f}, {0.180f, 0.178f, 0.170f}, kMatMetal);
  AddBox({sb.x - side * 0.088f, sb.y, sb.z}, {0.010f, 0.105f, 0.085f},
         {0.240f, 0.238f, 0.230f}, kMatPaint);
}

// White control box strapped low on the shaft, with its door latch on
// the street face. Returns the cable gland under the lid for the link wire.
static Vec3 AddWhiteBox(const PoleSpec &p, float side) {
  const float h = 3.02f;
  const Vec3 axis = PoleAxisAt(p, h);
  const float r = TrunkRadius(p, h);
  const Vec3 c{axis.x + side * (r + 0.150f), h, axis.z};
  AddBox(c, {0.145f, 0.235f, 0.190f}, {0.820f, 0.828f, 0.812f}, kMatEnamel);
  AddBox({c.x + side * 0.147f, h, c.z}, {0.008f, 0.190f, 0.150f},
         {0.775f, 0.782f, 0.768f}, kMatPaint);
  AddBox({c.x + side * 0.156f, h - 0.03f, c.z + 0.090f},
         {0.007f, 0.050f, 0.034f}, {0.365f, 0.370f, 0.362f}, kMatMetal);
  for (float dy : {-0.175f, 0.175f}) {
    const Vec3 b = PoleAxisAt(p, h + dy);
    const float br = TrunkRadius(p, h + dy) + 0.010f;
    AddCylinder({b.x, h + dy - 0.026f, b.z}, {b.x, h + dy + 0.026f, b.z},
                br, br, 10, kSteelArm, kMatSteel);
  }
  Vec3 gland{axis.x + side * (r + 0.265f), h + 0.285f, axis.z};
  AddCylinder({c.x, h + 0.235f, c.z}, gland, 0.030f, 0.025f, 6, kMetal,
              kMatMetal);
  return gland;
}

// Run of white boxes down one line, joined pole to pole by one thin link wire
// that sags between the glands.
static void AddWhiteBoxRun(const std::vector<PoleSpec> &line, const int *idx,
                           int n) {
  Vec3 prev{};
  for (int i = 0; i < n; i++) {
    const PoleSpec &p = line[idx[i]];
    const Vec3 node = AddWhiteBox(p, PoleRoadSide(p));
    if (i > 0)
      AddWire(prev, node, 0.42f, 0.011f, 16, kCableOld, kMatCable);
    prev = node;
  }
}

static void AddFiberClosure(const PoleSpec &p, float side) {
  // The splice closure an aerial fibre run leaves on the shaft: black for a
  // copper bundle, light grey where optical fibre has been brought in, with a
  // few metres of spare cable looped under it.
  Vec3 a = PoleAxisAt(p, 6.35f);
  float r = TrunkRadius(p, 6.35f);
  const bool fibre = ((((int)(p.z * 3.0f)) & 1) != 0);
  const Vec3 shell = fibre ? Vec3{0.360f, 0.372f, 0.370f}
                           : Vec3{0.062f, 0.062f, 0.060f};
  AddCylinder({a.x + side * (r - 0.01f), 6.35f, a.z},
              {a.x + side * (r + 0.10f), 6.35f, a.z}, 0.030f, 0.030f, 6, kMetal,
              kMatMetal);
  AddBox({a.x + side * (r + 0.20f), 6.30f, a.z}, {0.075f, 0.145f, 0.085f},
         shell, kMatEnamel);
  AddBox({a.x + side * (r + 0.20f), 6.46f, a.z}, {0.062f, 0.020f, 0.070f},
         fibre ? Vec3{0.100f, 0.100f, 0.098f} : Vec3{0.105f, 0.104f, 0.100f},
         kMatEnamel);
  // spare fibre loop hanging off the same bracket
  const int steps = 16;
  Vec3 prev{a.x + side * (r + 0.24f), 6.15f, a.z};
  for (int i = 1; i <= steps; i++) {
    float t = (float)i / (float)steps;
    float ang = 3.14159f * t;
    Vec3 cur{a.x + side * (r + 0.24f + 0.16f * std::sin(ang)),
             6.15f - 0.30f * (1.0f - std::cos(ang)) * 0.5f, a.z + 0.30f * t};
    AddWire(prev, cur, 0.0f, 0.009f, 2, kCable, kMatCable);
    prev = cur;
  }
  AddWire(prev, {a.x + side * (r + 0.02f), 6.05f, a.z + 0.30f}, 0.02f, 0.009f,
          4, kCable, kMatCable);
}

static void AddPolePlates(const PoleSpec &p, float side) {
  Vec3 a = PoleAxisAt(p, 2.55f);
  float r = TrunkRadius(p, 2.55f);
  // Pole number / owner plate: white enamel plate with a green owner band.
  AddBox({a.x + side * (r + 0.014f), 2.55f, a.z}, {0.016f, 0.155f, 0.105f},
         {0.760f, 0.752f, 0.712f}, kMatPaint);
  AddBox({a.x + side * (r + 0.026f), 2.64f, a.z}, {0.008f, 0.030f, 0.095f},
         {0.085f, 0.250f, 0.135f}, kMatPaint);
  AddBox({a.x + side * (r + 0.026f), 2.55f, a.z}, {0.008f, 0.018f, 0.075f},
         {0.075f, 0.075f, 0.070f}, kMatPaint);
  // Address / warning plate lower down on two thirds of the poles: a blue
  // enamel strip with a pale legend band, the way Japanese poles carry them.
  if ((((int)(p.z * 1.1f)) & 3) != 1) {
    Vec3 b = PoleAxisAt(p, 1.92f);
    float rb = TrunkRadius(p, 1.92f);
    const Vec3 plateCol = ((((int)(p.z * 2.3f)) & 1) == 0)
                              ? Vec3{0.075f, 0.165f, 0.360f}
                              : Vec3{0.070f, 0.300f, 0.195f};
    AddBox({b.x + side * (rb + 0.012f), 1.92f, b.z}, {0.014f, 0.115f, 0.075f},
           plateCol, kMatPaint);
    AddBox({b.x + side * (rb + 0.024f), 1.90f, b.z}, {0.006f, 0.022f, 0.058f},
           {0.730f, 0.730f, 0.700f}, kMatPaint);
    AddBox({b.x + side * (rb + 0.024f), 1.985f, b.z}, {0.006f, 0.016f, 0.046f},
           {0.730f, 0.730f, 0.700f}, kMatPaint);
  }
  // Yellow-and-black striped guard sleeve around the foot of the pole, the
  // reflective wrap Japanese poles wear against traffic and bicycles.
  const int guardBands = 5 + ((int(p.z * 0.37f) & 1));
  for (int k = 0; k < guardBands; k++) {
    float y0 = 0.36f + 0.100f * (float)k;
    float y1 = y0 + 0.100f;
    float rr = TrunkRadius(p, 0.5f * (y0 + y1)) + 0.009f;
    const Vec3 col = (k % 2 == 0) ? Vec3{0.640f, 0.560f, 0.100f}
                                  : Vec3{0.045f, 0.045f, 0.045f};
    AddCylinder(PoleAxisAt(p, y0), PoleAxisAt(p, y1), rr, rr, 12, col, kMatPaint);
  }
  // small yellow warning tag above the number plate
  Vec3 c2 = PoleAxisAt(p, 1.35f);
  float r3 = TrunkRadius(p, 1.35f);
  AddBox({c2.x + side * (r3 + 0.014f), 1.35f, c2.z}, {0.014f, 0.085f, 0.060f},
         {0.640f, 0.560f, 0.100f}, kMatPaint);
}

static void AddPhotoCluster(const PoleSpec &p, const PolePlan &pl, float side,
                            const Vec3 &col, float mat) {
  // Two horizontal comm channels through the shaft at the comm height, like
  // the crossbars that carry the cable mess in the pole photos, with spool
  // insulators at the ends, splice boxes and loops of spare cable.
  const Vec3 axis = PoleAxisAt(p, pl.telY);
  const float tl = pl.telY;
  const float lUp = pl.style == 0 ? 1.36f : 1.32f;
  const float rUp = pl.style == 0 ? 1.18f : 0.82f;
  const float lLo = pl.style == 0 ? 1.06f : 1.08f;
  const float rLo = pl.style == 0 ? 0.94f : 0.56f;
  {
    const float x0 = axis.x - side * rUp, x1 = axis.x + side * lUp;
    const float xm = (x0 + x1) * 0.5f, hl = (x1 - x0) * 0.5f;
    const float y = tl + 0.14f;
    AddBox({xm, y, axis.z}, {hl, 0.048f, 0.012f}, col, mat);
    AddBox({xm, y + 0.044f, axis.z}, {hl, 0.011f, 0.050f}, col, mat);
    AddBox({xm, y - 0.044f, axis.z}, {hl, 0.011f, 0.050f}, col, mat);
    AddBox({x0, y, axis.z}, {0.028f, 0.085f, 0.058f}, kMetal, kMatMetal);
    AddBox({x1, y, axis.z}, {0.028f, 0.085f, 0.058f}, kMetal, kMatMetal);
    for (float s2 : {-1.0f, 1.0f}) {
      const float ex = axis.x + side * s2 * (s2 > 0.0f ? lUp : rUp) * 0.70f;
      const float by = tl - 0.66f;
      const Vec3 ba = PoleAxisAt(p, by);
      AddCylinder({ba.x + side * s2 * TrunkRadius(p, by), by, axis.z},
                  {ex, y - 0.06f, axis.z}, 0.026f, 0.022f, 6, kSteelArm,
                  kMatSteel);
    }
  }
  {
    const float x0 = axis.x - side * rLo, x1 = axis.x + side * lLo;
    const float xm = (x0 + x1) * 0.5f, hl = (x1 - x0) * 0.5f;
    const float y = tl - 0.38f;
    AddBox({xm, y, axis.z}, {hl, 0.040f, 0.011f}, col, mat);
    AddBox({xm, y + 0.036f, axis.z}, {hl, 0.010f, 0.042f}, col, mat);
    AddBox({x0, y, axis.z}, {0.026f, 0.072f, 0.050f}, kMetal, kMatMetal);
    AddBox({x1, y, axis.z}, {0.026f, 0.072f, 0.050f}, kMetal, kMatMetal);
  }
  for (float s2 : {-1.0f, 1.0f}) {
    const float exU = axis.x + side * s2 * (s2 > 0.0f ? lUp : rUp) * 0.90f;
    const float exL = axis.x + side * s2 * (s2 > 0.0f ? lLo : rLo) * 0.90f;
    for (int row = 0; row < 2; row++) {
      const float ex = row == 0 ? exU : exL;
      const float ey = tl + (row == 0 ? 0.18f : -0.34f);
      AddCylinder({ex, ey, axis.z}, {ex, ey + 0.13f, axis.z}, 0.048f, 0.040f,
                  8, kCeramic, kMatCeramic);
      AddCylinder({ex, ey + 0.13f, axis.z}, {ex, ey + 0.18f, axis.z}, 0.040f,
                  0.018f, 8, kCeramic, kMatCeramic);
    }
  }
  AddBox({axis.x + side * 0.16f, tl + 0.30f, axis.z - 0.14f},
         {0.085f, 0.140f, 0.072f}, {0.062f, 0.062f, 0.060f}, kMatEnamel);
  AddBox({axis.x - side * 0.14f, tl + 0.04f, axis.z + 0.15f},
         {0.072f, 0.118f, 0.060f}, {0.070f, 0.070f, 0.068f}, kMatEnamel);
  AddBox({axis.x + side * 0.12f, tl - 0.18f, axis.z + 0.11f},
         {0.066f, 0.102f, 0.070f}, {0.250f, 0.250f, 0.244f}, kMatMetal);
  for (int k = 0; k < 2; k++) {
    const float zz = axis.z + (k == 0 ? -0.24f : 0.28f);
    AddWire({axis.x + side * 0.32f, tl + 0.10f, zz},
            {axis.x + side * 0.50f, tl - 0.58f, zz + 0.12f}, 0.03f, 0.014f, 8,
            kCable, kMatCable);
    AddWire({axis.x + side * 0.50f, tl - 0.58f, zz + 0.12f},
            {axis.x - side * 0.20f, tl - 0.30f, zz}, 0.10f, 0.014f, 8,
            kCable, kMatCable);
  }
  for (float off : {-0.16f, 0.16f}) {
    const float ty = tl - 0.36f, by = 2.90f;
    const Vec3 t2 = PoleAxisAt(p, ty);
    const Vec3 b2 = PoleAxisAt(p, by);
    AddCylinder({t2.x + side * (TrunkRadius(p, ty) + 0.030f), ty, t2.z + off},
                {b2.x + side * (TrunkRadius(p, by) + 0.030f), by, b2.z + off},
                0.022f, 0.022f, 6, {0.050f, 0.050f, 0.048f}, kMatEnamel);
  }
}

static void AddPhotoCan(const PoleSpec &p, const PolePlan &pl, const Vec3 &c,
                        float canR, float canH, const Vec3 &tank, bool finned,
                        float bushDz, int primA, int primB, float side,
                        float tiltDeg = 0.0f) {
  const Vec3 trim = Vec3Scale(tank, 0.86f);
  // The barrel hangs along its own axis; tiltDeg leans that axis away from
  // the shaft at the foot, the way the cans hang in the photo.
  const float tr = tiltDeg * 0.0174533f;
  const Vec3 ax{side * std::sin(tr), std::cos(tr), 0.0f};
  const Vec3 bot = Vec3Add(c, Vec3Scale(ax, -canH * 0.5f));
  const Vec3 top = Vec3Add(c, Vec3Scale(ax, canH * 0.5f));
  AddCylinder(bot, top, canR, canR * 0.985f, 18, tank, kMatEnamel);
  AddCylinder(top, Vec3Add(top, Vec3Scale(ax, 0.07f)), canR * 0.94f,
              canR * 0.86f, 18, trim, kMatMetal);
  AddCylinder(Vec3Add(bot, Vec3Scale(ax, -0.05f)),
              Vec3Add(bot, Vec3Scale(ax, 0.015f)), canR * 0.92f, canR, 18,
              trim, kMatMetal);
  if (finned) {
    // Cooling ribs run the length of the barrel, so a ribbed transformer keeps
    // its ribs when it hangs tilted from the bracket.
    for (int f = 0; f < 10; f++) {
      const float a = 6.2831853f * (float)f / 10.0f;
      const Vec3 off{std::cos(a) * (canR + 0.006f), 0.0f,
                     std::sin(a) * (canR + 0.006f)};
      AddCylinder(Vec3Add(Vec3Add(bot, off), Vec3Scale(ax, canH * 0.12f)),
                  Vec3Add(Vec3Add(top, off), Vec3Scale(ax, -canH * 0.12f)),
                  0.026f, 0.026f, 5, trim, kMatEnamel);
    }
  } else {
    for (float ry : {-0.26f, 0.0f, 0.26f}) {
      AddCylinder(Vec3Add(c, Vec3Scale(ax, ry * canH - 0.018f)),
                  Vec3Add(c, Vec3Scale(ax, ry * canH + 0.018f)), canR + 0.010f,
                  canR + 0.010f, 18, tank, kMatEnamel);
    }
  }
  const Vec3 topEnd = Vec3Add(top, Vec3Scale(ax, 0.07f));
  for (float bz : {-bushDz, bushDz}) {
    const Vec3 bt{topEnd.x, topEnd.y, topEnd.z + bz};
    AddCylinder(bt, {bt.x, bt.y + 0.08f, bt.z}, 0.040f, 0.046f, 8, kCeramic,
                kMatCeramic);
    AddCylinder({bt.x, bt.y + 0.08f, bt.z}, {bt.x, bt.y + 0.16f, bt.z},
                0.032f, 0.024f, 6, kMetal, kMatMetal);
    AddWire({bt.x, bt.y + 0.17f, bt.z},
            ArmInsulatorTop(p, bz < 0.0f ? primA : primB), 0.05f, 0.009f, 6,
            kCable, kMatCable);
  }
  for (float bz : {-bushDz * 0.6f, bushDz * 0.6f}) {
    const Vec3 lt = Vec3Add(c, Vec3Add(Vec3Scale(ax, canH * 0.16f),
                                       Vec3{side * (canR - 0.02f), 0.0f, bz}));
    AddCylinder(lt, {lt.x + side * 0.09f, lt.y, lt.z}, 0.034f, 0.028f, 6,
                kCeramic, kMatCeramic);
    AddWire({lt.x + side * 0.10f, lt.y, lt.z},
            {lt.x + side * 0.10f, lt.y - 0.70f, lt.z}, 0.02f, 0.008f, 5,
            kCable, kMatCable);
  }
  AddBox(Vec3Add(c, Vec3{side * (canR + 0.02f), 0.05f, 0.0f}),
         {0.010f, 0.080f, 0.120f}, {0.560f, 0.545f, 0.500f}, kMatPaint);
  AddWire(Vec3Add(bot, Vec3{side * (canR + 0.01f), 0.0f, 0.0f}),
          PoleAxisAt(p, 3.05f), 0.10f, 0.008f, 6, kSteelGalv, kMatCable);
}


static void AddPhotoTransformers(const PoleSpec &p, const PolePlan &pl,
                                 float side) {
  const Vec3 axis = PoleAxisAt(p, p.height);
  const float h = p.height;
  if (pl.style == 0) {
    // Photo A: two dark barrel cans hugging the shaft on a through-bolted
    // cross bracket just under the comm cluster, with a diagonal stay and a
    // switch box.
    const Vec3 tank{0.228f, 0.232f, 0.240f};
    const float canR = 0.300f, canH = 1.00f;
    const float cy = h - 4.34f;
    const float barY = h - 3.76f;
    AddBox({axis.x, barY, axis.z}, {0.92f, 0.040f, 0.040f}, kSteelArm,
           kMatSteel);
    for (float s2 : {-1.0f, 1.0f}) {
      const Vec3 c{axis.x + side * s2 * 0.57f, cy, axis.z};
      AddPhotoCan(p, pl, c, canR, canH, tank, false, 0.13f, 2, 3, side, 0.0f);
      for (float dx : {-0.12f, 0.12f})
        AddBox({c.x + dx, barY - 0.20f, c.z}, {0.035f, 0.24f, 0.045f},
               kSteelArm, kMatSteel);
      AddBox({c.x, cy + canH * 0.5f + 0.05f, c.z}, {0.22f, 0.035f, 0.30f},
             kSteelArm, kMatSteel);
    }
    const float sby = h - 5.16f;
    const Vec3 sb = PoleAxisAt(p, sby);
    AddCylinder({sb.x + side * TrunkRadius(p, sby), sby, sb.z},
                {axis.x + side * 0.88f, barY - 0.03f, axis.z}, 0.026f, 0.022f,
                6, kSteelArm, kMatSteel);
    AddBox({axis.x + side * 0.22f, h - 2.44f, axis.z + 0.10f},
           {0.11f, 0.18f, 0.13f}, {0.30f, 0.30f, 0.29f}, kMatMetal);
  } else {
    // Photo B: three light ribbed transformers hung tilted on the road side
    // under the lower bars, stepping down and out away from the shaft, plus a
    // small dark can low on the far side.
    const Vec3 tank{0.630f, 0.640f, 0.625f};
    struct CanSpec { float dx, dz, topY, r, hgt, tilt; };
    // They sit along the road-side bar, so they step sideways (dx) with only
    // a small depth offset (dz) and hang clear below the comm cluster.
    const CanSpec cans[3] = {
        {0.50f, -0.34f, h - 3.52f, 0.290f, 1.18f, 12.0f},
        {0.96f, 0.30f, h - 3.94f, 0.280f, 1.14f, 20.0f},
        {1.42f, -0.22f, h - 4.36f, 0.265f, 1.08f, 27.0f}};
    const float arm2Y = pl.lowY;
    const Vec3 arm2 = PoleAxisAt(p, arm2Y);
    const float arm2R = TrunkRadius(p, arm2Y);
    for (int i = 0; i < 3; i++) {
      const CanSpec &cs = cans[i];
      const float tr = cs.tilt * 0.0174533f;
      const Vec3 ax{side * std::sin(tr), std::cos(tr), 0.0f};
      const Vec3 top{axis.x + side * cs.dx, cs.topY, axis.z + cs.dz};
      const Vec3 c = Vec3Add(top, Vec3Scale(ax, -cs.hgt * 0.5f));
      AddPhotoCan(p, pl, c, cs.r, cs.hgt, tank, true, 0.12f, 2, 3, side,
                  cs.tilt);
      AddBox({top.x, cs.topY + 0.16f, top.z}, {0.24f, 0.030f, 0.30f},
             kSteelArm, kMatSteel);
      AddCylinder({arm2.x + side * arm2R, arm2Y - 0.04f, arm2.z},
                  {top.x, cs.topY + 0.14f, top.z}, 0.030f, 0.026f, 6,
                  kSteelArm, kMatSteel);
      const Vec3 foot = Vec3Add(c, Vec3Scale(ax, -cs.hgt * 0.5f));
      AddBox({foot.x, foot.y - 0.06f, foot.z}, {cs.r + 0.05f, 0.035f, 0.24f},
             kSteelArm, kMatSteel);
      if (i != 1) {
        const float lowH = foot.y - 0.80f;
        const Vec3 lb = PoleAxisAt(p, lowH);
        AddCylinder({lb.x + side * TrunkRadius(p, lowH), lowH, lb.z},
                    {foot.x, foot.y - 0.08f, foot.z}, 0.030f, 0.024f, 6,
                    kSteelArm, kMatSteel);
      }
    }
    {
      const Vec3 dark{0.235f, 0.240f, 0.248f};
      const Vec3 c{axis.x - side * 0.44f, h - 4.72f, axis.z + 0.16f};
      AddPhotoCan(p, pl, c, 0.215f, 0.80f, dark, false, 0.09f, 1, 0, side,
                  0.0f);
      AddBox({c.x, c.y + 0.52f, c.z}, {0.26f, 0.035f, 0.26f}, kSteelArm,
             kMatSteel);
      const float by2 = h - 4.20f;
      const Vec3 bb = PoleAxisAt(p, by2);
      AddCylinder({bb.x - side * TrunkRadius(p, by2), by2, bb.z},
                  {c.x, c.y + 0.49f, c.z}, 0.028f, 0.024f, 6, kSteelArm,
                  kMatSteel);
    }
    AddBox({axis.x + side * 0.26f, h - 4.70f, axis.z - 0.12f},
           {0.11f, 0.20f, 0.14f}, {0.36f, 0.37f, 0.36f}, kMatMetal);
    AddBox({axis.x + side * 0.24f, h - 5.30f, axis.z + 0.10f},
           {0.10f, 0.16f, 0.12f}, {0.32f, 0.32f, 0.31f}, kMatMetal);
  }
}

static void AddPole(const PoleSpec &p, bool concrete = false) {
  Vec3 base = PoleAxisAt(p, kGroundY);
  Vec3 top = PoleAxisAt(p, p.height);
  const float side = PoleRoadSide(p);
  const int model = concrete ? p.model : kPoleSteelModel;
  const bool hframe = (model == kPoleHFrameModel);
  const int shaftModel = hframe ? kPoleConcreteModel : model;
  AddPoleShaft(p, shaftModel);
  AddPoleFoot(p, shaftModel);
  PoleSpec partner = p;
  if (hframe) {
    // H-frame: a paired concrete shaft tied to the main shaft with steel
    // crossbeams and a diagonal brace. On the far line the partner moves
    // toward the road so the pair reads clearly; on the near line it moves
    // back from the kerb to keep the carriageway clear.
    partner.model = kPoleConcreteModel;
    partner.x = p.x > kRoadX ? p.x + side * 1.72f : p.x - side * 1.72f;
    partner.z = p.z + 0.06f;
    AddPoleShaft(partner, kPoleConcreteModel);
    AddPoleFoot(partner, kPoleConcreteModel);
  }
  // Timber poles carry timber crossarms; all other models use steel channel.
  const bool woodArms = (model == kPoleWoodModel);
  const Vec3 armCol = woodArms ? kPoleWood : kSteelArm;
  const float armMat = woodArms ? kMatPoleWood : kMatSteel;

  float armY = p.height - kArmDrop;
  Vec3 armC = PoleAxisAt(p, armY);
  const float arm2Y = armY - kArmGap;
  if (hframe) {
    const float cx = (p.x + partner.x) * 0.5f;
    const float span = std::fabs(p.x - partner.x);
    AddBox({cx, armY + 0.02f, p.z}, {span * 0.5f + 0.26f, 0.075f, 0.075f},
           kSteelArm, kMatSteel);
    AddBox({cx, arm2Y - 0.12f, p.z}, {span * 0.5f + 0.22f, 0.065f, 0.065f},
           kSteelArm, kMatSteel);
    AddBox({cx, p.height * 0.80f, p.z}, {span * 0.5f + 0.20f, 0.050f, 0.050f},
           kSteelArm, kMatSteel);
    AddCylinder({p.x + side * 0.05f, p.height * 0.80f, p.z},
                {partner.x, arm2Y - 0.10f, partner.z}, 0.036f, 0.036f, 5,
                kSteelArm, kMatSteel);
    for (float bx : {p.x, partner.x}) {
      AddBox({bx, armY + 0.02f, p.z}, {0.09f, 0.12f, 0.12f}, kMetal,
             kMatMetal);
      AddBox({bx, arm2Y - 0.12f, p.z}, {0.085f, 0.11f, 0.11f}, kMetal,
             kMatMetal);
    }
  }
  // Per-pole arm layout: short bracket arms at mixed angles instead of long
  // symmetrical crossarms. The wire attachments read the same plan.
  const PolePlan plan = MakePolePlan(p);
  for (int k = 0; k < plan.nPrim; k++)
    AddArmHardware(p, plan.prim[k], armCol, armMat, true);
  for (int k = 0; k < plan.nLow; k++)
    AddArmHardware(p, plan.low[k], armCol, armMat, false);
  // The comm cluster and transformers below follow the same photo layout.
  // Slim top stub: two spool insulators on the road side carry the service
  // drops, with the static wire on the pole top.
  {
    Vec3 tb = PoleAxisAt(p, p.height + 0.02f);
    const float sr1 = plan.spReach[1];
    AddBox({tb.x + side * (sr1 * 0.5f), p.height + 0.02f, tb.z},
           {sr1 * 0.5f + 0.05f, 0.046f, 0.046f}, armCol, armMat);
    AddBox({tb.x + side * (sr1 * 0.5f), p.height + 0.070f, tb.z},
           {sr1 * 0.5f + 0.03f, 0.011f, 0.056f}, armCol, armMat);
    for (int k = 0; k < 2; k++) {
      float reach = plan.spReach[k];
      AddBox({tb.x + side * reach, p.height + 0.10f, tb.z},
             {0.050f, 0.040f, 0.065f}, kMetal, kMatMetal);
      AddCylinder({tb.x + side * reach, p.height + 0.13f, tb.z},
                  {tb.x + side * reach, p.height + 0.24f, tb.z}, 0.058f, 0.050f,
                  8, kCeramic, kMatCeramic);
    }
    Vec3 stay = PoleAxisAt(p, p.height - 0.34f);
    float str = TrunkRadius(p, p.height - 0.34f);
    AddCylinder({tb.x + side * sr1 * 0.82f, p.height - 0.01f, tb.z},
                {stay.x + side * str, stay.y, stay.z}, 0.020f, 0.020f, 4,
                armCol, armMat);
  }
  AddCylinder(top, Vec3Add(top, Vec3{0, 0.18f, 0}), 0.05f, 0.058f, 8, kCeramic,
              kMatCeramic);
  AddCylinder(Vec3Add(top, Vec3{0, 0.18f, 0}), Vec3Add(top, Vec3{0, 0.24f, 0}),
              0.058f, 0.038f, 8, kCeramic, kMatCeramic);
  AddCylinder({top.x + 0.06f, p.height - 0.20f, top.z},
              {top.x + 0.13f, p.height + 0.60f, top.z}, 0.021f, 0.010f, 5,
              kSteelGalv, kMatSteel);

  {
    const float eside = -side;
    Vec3 prev = PoleAxisAt(p, 0.32f);
    prev.x += eside * (TrunkRadius(p, 0.32f) + 0.024f);
    AddWire(prev, {base.x + eside * 0.19f, 0.14f, base.z}, 0.01f, 0.012f, 3,
            kSteelGalv, kMatCable);
    for (float h = 1.4f; h <= 5.01f; h += 1.2f) {
      Vec3 cur = PoleAxisAt(p, h);
      cur.x += eside * (TrunkRadius(p, h) + 0.024f);
      AddWire(prev, cur, 0.012f, 0.012f, 3, kSteelGalv, kMatCable);
      Vec3 mid{(prev.x + cur.x) * 0.5f, (prev.y + cur.y) * 0.5f,
               (prev.z + cur.z) * 0.5f};
      Vec3 clip0 = PoleAxisAt(p, mid.y);   
      AddCylinder(clip0, mid, 0.019f, 0.019f, 4, kSteelArm, kMatSteel);
      prev = cur;
    }
  }

  AddStepBolts(p, 3.15f, 6.15f, side);
  {
    Vec3 pa = PoleAxisAt(p, 2.35f);
    float pr = TrunkRadius(p, 2.35f);
    AddCylinder({pa.x + pr, 2.35f, pa.z}, {pa.x + pr + 0.035f, 2.35f, pa.z},
                pr + 0.030f, pr + 0.030f, 8, kSteelArm, kMatSteel);
    AddBox({pa.x + pr + 0.042f, 2.62f, pa.z}, {0.012f, 0.085f, 0.062f},
           kSteelPlate, kMatMetal);
    AddBox({pa.x + pr + 0.058f, 2.62f, pa.z}, {0.006f, 0.020f, 0.050f},
           {0.075f, 0.070f, 0.065f}, kMatMetal);
    AddBox({pa.x + pr + 0.058f, 2.545f, pa.z}, {0.006f, 0.012f, 0.050f},
           {0.075f, 0.070f, 0.065f}, kMatMetal);
  }
  const bool servicePole = (model != kPoleWoodModel);
  if (servicePole && ((((int)(p.z * 0.5f)) % 2) == 0))
    AddSlackCoil(p, 5.2f, -side, 6, 0.30f, 1.15f);
  if (servicePole && ((((int)(p.z * 0.7f)) % 3) == 1))
    AddSlackLoop(p, 6.5f, side, 0.85f);
  if (servicePole && ((((int)(p.z * 1.3f)) % 3) == 0 ||
                      model == kPoleSteelModel))
    AddFiberClosure(p, side);
  if (hframe || ((((int)(p.z * 0.4f)) % 3) == 0)) {
    AddGuyWire(p, side, 1.0f);
    if (hframe || ((((int)(p.z * 0.8f)) % 5) == 0)) AddGuyWire(p, side, -1.0f);
  }

  if (p.serviceSpool) {
    Vec3 sa = PoleAxisAt(p, 5.4f);
    float sr = TrunkRadius(p, 5.4f);
    AddCylinder({sa.x - sr, 5.4f, sa.z}, {sa.x - sr - 0.10f, 5.4f, sa.z}, 0.035f,
                0.035f, 6, kMetal, kMatMetal);
    AddCylinder({sa.x - sr - 0.10f, 5.4f, sa.z}, {sa.x - sr - 0.13f, 5.4f, sa.z},
                0.135f, 0.135f, 10, kSteelArm, kMatSteel);
    AddCylinder({sa.x - sr - 0.13f, 5.4f, sa.z}, {sa.x - sr - 0.24f, 5.4f, sa.z},
                0.135f, 0.135f, 10, kSteelArm, kMatSteel);
    AddCylinder({sa.x - sr - 0.17f, 5.4f, sa.z}, {sa.x - sr - 0.22f, 5.4f, sa.z},
                0.052f, 0.052f, 8, kMetal, kMatMetal);
  }
  // The photo-style comm cluster carries the bundles instead of a rack.
  if (((int(p.z * 7.0f)) % 3) == 0) {
    Vec3 ca = PoleAxisAt(p, 3.9f);
    float cr = TrunkRadius(p, 3.9f);
    float cx = ca.x + cr + 0.075f;
    for (float by : {3.99f, 4.41f})
      AddBox({ca.x + cr * 0.5f, by, ca.z}, {0.075f, 0.030f, 0.075f}, kSteelArm,
             kMatSteel);
    AddCylinder({cx, 3.9f, ca.z}, {cx, 4.5f, ca.z}, 0.11f, 0.11f, 8, kMetal,
                kMatMetal);
    AddCylinder({cx, 4.36f, ca.z}, {cx, 4.40f, ca.z}, 0.125f, 0.125f, 8,
                kSteelArm, kMatSteel);
    AddBox({cx, 4.06f, ca.z}, {0.055f, 0.045f, 0.115f}, kSteelArm, kMatSteel);
  }

  AddPhotoCluster(p, plan, side, armCol, armMat);
  AddPhotoTransformers(p, plan, side);
  if (servicePole) {
    AddRiserDuct(p, side);
  }
  AddPolePlates(p, side);
  // Black cable junction box strapped to the shaft under the telecom rack,
  // with its small grey rating plate.
  if (servicePole && ((((int)(p.z * 1.7f)) & 1) == 0)) {
    float jy = armY - kTelecomDrop - 0.24f;
    Vec3 jb = PoleAxisAt(p, jy);
    float jr = TrunkRadius(p, jy);
    AddBox({jb.x + side * (jr + 0.070f), jy, jb.z}, {0.070f, 0.135f, 0.190f},
           {0.060f, 0.060f, 0.058f}, kMatEnamel);
    AddBox({jb.x + side * (jr + 0.144f), jy + 0.04f, jb.z},
           {0.006f, 0.060f, 0.120f}, {0.300f, 0.298f, 0.290f}, kMatPaint);
    for (float dy : {-0.12f, 0.12f}) {
      Vec3 bb = PoleAxisAt(p, jy + dy);
      float br = TrunkRadius(p, jy + dy) + 0.012f;
      AddCylinder({bb.x, jy + dy - 0.024f, bb.z}, {bb.x, jy + dy + 0.024f, bb.z},
                  br, br, 10, kSteelArm, kMatSteel);
    }
  }
}
// Tangled extras between two lines: diagonal spans that skip a pole, long
// cross-street runs to another bay, and low slack leads. Together with the
// drooping conductors they break up the old straight ladder of lines into
// the web a real Japanese distribution line carries.
static void AddTangleSpans(const std::vector<PoleSpec> &lineA,
                           const std::vector<PoleSpec> &lineB, unsigned int seed) {
  const int nb = (int)lineB.size();
  for (int i = 0; i < (int)lineA.size(); i++) {
    const PoleSpec &p = lineA[i];
    unsigned int base = seed + (unsigned int)i * 977u;
    // diagonals that skip one or two poles on the same line
    for (int k = 0; k < 3; k++) {
      int j = i + 2 + (k & 1);
      if (j >= (int)lineA.size()) break;
      const PoleSpec &q = lineA[j];
      unsigned int hs = base + (unsigned int)k * 131u;
      float h1 = 4.8f + 3.9f * Hash01(hs + 1u);
      float h2 = 4.8f + 3.9f * Hash01(hs + 2u);
      h1 = std::min(h1, p.height - 0.6f);
      h2 = std::min(h2, q.height - 0.6f);
      const Vec3 a = PoleSurfaceToward(p, h1, PoleAxisAt(q, h1));
      const Vec3 b = PoleSurfaceToward(q, h2, PoleAxisAt(p, h2));
      AddWire(a, b, 0.45f + 0.60f * Hash01(hs + 3u),
              0.007f + 0.006f * Hash01(hs + 4u), 16,
              (k & 1) ? kCableOld : kCable, kMatCable);
    }
    // cross-street diagonals that land on another bay
    for (int k = 0; k < 4 && nb > 0; k++) {
      unsigned int hs = base + 0x3000u + (unsigned int)k * 173u;
      int j = i - 2 + (int)(Hash01(hs + 1u) * 6.0f);
      j = ((j % nb) + nb) % nb;
      const PoleSpec &q = lineB[j];
      float h1 = 3.6f + 5.2f * Hash01(hs + 2u);
      float h2 = 3.6f + 5.2f * Hash01(hs + 3u);
      h1 = std::min(h1, p.height - 0.6f);
      h2 = std::min(h2, q.height - 0.6f);
      const Vec3 a = PoleSurfaceToward(p, h1, PoleAxisAt(q, h1));
      const Vec3 b = PoleSurfaceToward(q, h2, PoleAxisAt(p, h2));
      AddWire(a, b, 0.30f + 0.60f * Hash01(hs + 4u),
              0.006f + 0.006f * Hash01(hs + 5u), 18,
              (k % 3 == 0) ? kCable : kCableOld, kMatCable);
    }
    // low slack leads to the next pole, hanging down toward head height
    if (i + 1 < (int)lineA.size()) {
      const PoleSpec &q = lineA[i + 1];
      for (int k = 0; k < 3; k++) {
        unsigned int hs = base + 0x6000u + (unsigned int)k * 97u;
        float h1 = 3.2f + 1.5f * Hash01(hs + 1u);
        float h2 = 3.2f + 1.5f * Hash01(hs + 2u);
        const Vec3 a = PoleSurfaceToward(p, h1, PoleAxisAt(q, h1));
        const Vec3 b = PoleSurfaceToward(q, h2, PoleAxisAt(p, h2));
        AddWire(a, b, 0.35f + 0.35f * Hash01(hs + 3u),
                0.008f + 0.005f * Hash01(hs + 4u), 14,
                (k == 0) ? kCable : kCableOld, kMatCable);
      }
    }
  }
}

static void AddQuad(const Vec3 &p0, const Vec3 &p1, const Vec3 &p2,
                    const Vec3 &p3, const Vec3 &color, float mat) {
  Vec3 n = Vec3Norm(Vec3Cross(Vec3Sub(p1, p0), Vec3Sub(p3, p0)));
  unsigned int s = (unsigned int)gVerts.size();
  PushVert(p0, n, color, mat);
  PushVert(p1, n, color, mat);
  PushVert(p2, n, color, mat);
  PushVert(p3, n, color, mat);
  gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
  gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
}
static void AddTri(const Vec3 &p0, const Vec3 &p1, const Vec3 &p2,
                   const Vec3 &color, float mat) {
  Vec3 n = Vec3Norm(Vec3Cross(Vec3Sub(p1, p0), Vec3Sub(p2, p0)));
  unsigned int s = (unsigned int)gVerts.size();
  PushVert(p0, n, color, mat);
  PushVert(p1, n, color, mat);
  PushVert(p2, n, color, mat);
  gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
}
// A tuft of grass blades rather than a box: five to eight tapered quads
// leaning out of the gutter. Real verge weeds read by silhouette, and a
// boxed silhouette is the one thing that instantly says "primitive".
static void AddWeedTuft(float x, float z, unsigned int seed) {
  unsigned int s = seed;
  auto rnd = [&]() {
    s = s * 1664525u + 1013904223u;
    return (float)((s >> 8) & 1023u) / 1023.0f;
  };
  int blades = 5 + (int)(rnd() * 4.0f);
  for (int b = 0; b < blades; b++) {
    float ang = rnd() * 6.2831853f;
    float spread = 0.04f + 0.10f * rnd();
    float bx = x + std::cos(ang) * spread;
    float bz = z + std::sin(ang) * spread;
    float hgt = 0.18f + 0.24f * rnd();
    float w = 0.020f + 0.016f * rnd();
    Vec3 side{-std::sin(ang), 0.0f, std::cos(ang)};
    Vec3 tip{bx + std::cos(ang) * (0.05f + 0.16f * rnd()), hgt,
             bz + std::sin(ang) * (0.05f + 0.16f * rnd())};
    Vec3 p0{bx - side.x * w, 0.015f, bz - side.z * w};
    Vec3 p1{bx + side.x * w, 0.015f, bz + side.z * w};
    Vec3 p2{tip.x + side.x * w * 0.15f, tip.y, tip.z + side.z * w * 0.15f};
    Vec3 p3{tip.x - side.x * w * 0.15f, tip.y, tip.z - side.z * w * 0.15f};
    AddQuad(p0, p1, p2, p3,
            {0.062f + 0.050f * rnd(), 0.100f + 0.055f * rnd(), 0.055f},
            kMatLeaf);
  }
}

// Wall and roof palette. The corridor is graded in daylight now, so these are
// real paint and tile colours: cream, warm plaster, pale grey and blue-grey
// render, under slate, terracotta and dark grey tiled roofs.
static const Vec3 kWallTints[5] = {
    {0.560f, 0.535f, 0.470f}, {0.640f, 0.600f, 0.520f}, {0.470f, 0.500f, 0.520f},
    {0.680f, 0.640f, 0.560f}, {0.430f, 0.480f, 0.520f}};
static const Vec3 kRoofTints[3] = {
    {0.125f, 0.140f, 0.170f}, {0.290f, 0.130f, 0.095f}, {0.165f, 0.165f, 0.160f}};

// Footprints of everything placed so far, in world space, so a second street
// running through the corridor's back gardens can leave a lot empty instead of
// putting a second house through the first one's walls.
struct HouseSite { float x, z, halfW, halfD; };
static std::vector<HouseSite> gHouseSites;
static bool HouseSiteClear(float x, float z, float w, float d) {
  const Vec3 site = XformPoint({x, 0.0f, z});
  const float hw = w * 0.5f + 0.52f, hd = d * 0.5f + 0.52f;
  for (const HouseSite &f : gHouseSites)
    if (std::fabs(site.x - f.x) < hw + f.halfW &&
        std::fabs(site.z - f.z) < hd + f.halfD)
      return false;
  return true;
}

// Corridor houses go down before the side street exists; keep their footprints
// out of the side-street carriageway.
static bool ClearOfCrossRoad(float z, float d) {
  const float z0 = z - d * 0.5f - 0.08f, z1 = z + d * 0.5f + 0.08f;
  return z1 < kCrossZ - kRoadHalf - 0.02f || z0 > kCrossZ + kRoadHalf + 0.02f;
}

static void AddHouse(float x, float z, float w, float d, float h, float face) {
  const Vec3 site = XformPoint({x, 0.0f, z});
  gHouseSites.push_back({site.x, site.z, w * 0.5f + 0.52f, d * 0.5f + 0.52f});
  int pick = (int)std::fmod(std::fabs(std::sin(x * 12.9898f + z * 78.233f)) *
                                43758.5453f,
                            5.0f);
  const Vec3 &wall = kWallTints[pick];
  const Vec3 &roof = kRoofTints[pick % 3];
  float streetX = face * w * 0.5f;
  const Vec3 trim{0.600f, 0.580f, 0.535f};      // painted timber trim
  const Vec3 fascia{0.300f, 0.290f, 0.270f};    // dark stained bargeboard
  const Vec3 glass{0.040f, 0.052f, 0.068f};
  const Vec3 litCol{0.960f, 0.700f, 0.390f};

  // Concrete plinth, then the rendered wall above it.
  const float plinthH = 0.32f;
  AddBox({x, plinthH * 0.5f, z}, {w * 0.5f + 0.06f, plinthH * 0.5f, d * 0.5f + 0.06f},
         {0.380f, 0.368f, 0.350f}, kMatConcrete);
  AddBox({x, plinthH + h * 0.5f, z}, {w * 0.5f, h * 0.5f, d * 0.5f}, wall,
         kMatWall);

  const float ov = 0.46f;
  const float rh = 0.70f + 0.08f * (float)(pick % 3);
  float yEave = plinthH + h;
  float yRidge = yEave + rh;
  float x0 = x - w * 0.5f - ov, x1 = x + w * 0.5f + ov;
  float zA = z - d * 0.5f - ov, zB = z + d * 0.5f + ov;
  Vec3 r0{x0, yRidge, z}, r1{x1, yRidge, z};
  Vec3 eA{x0, yEave, zA}, eB{x1, yEave, zA};
  Vec3 eC{x1, yEave, zB}, eD{x0, yEave, zB};
  AddQuad(r0, r1, eB, eA, roof, kMatRoof);
  AddQuad(r1, r0, eD, eC, roof, kMatRoof);
  AddQuad(eA, eB, eC, eD, Vec3Add(roof, Vec3{0, 0.10f, 0}), kMatRoof);
  // Close the gable ends: triangular walls from the wall top up to the ridge,
  // so the attic is not an open gap under the roof.
  {
    const float xgL = x - w * 0.5f, xgR = x + w * 0.5f;
    const float zgA = z - d * 0.5f, zgB = z + d * 0.5f;
    AddTri({xgR, yEave, zgA}, {xgR, yRidge, z}, {xgR, yEave, zgB}, wall, kMatWall);
    AddTri({xgL, yEave, zgB}, {xgL, yRidge, z}, {xgL, yEave, zgA}, wall, kMatWall);
  }
  AddCylinder({x0, yRidge + 0.02f, z}, {x1, yRidge + 0.02f, z}, 0.062f, 0.062f,
              6, Vec3Add(roof, Vec3{0.05f, 0.03f, 0.02f}), kMatRoof);
  // Soffits, eave fascia and bargeboards give the roof an edge with thickness.
  for (int e = 0; e < 2; e++) {
    const float ze = e ? zB : zA;
    const float sgn = e ? -1.0f : 1.0f;
    AddBox({x, yEave - 0.022f, ze - sgn * 0.23f},
           {w * 0.5f + ov - 0.01f, 0.022f, 0.23f}, {0.520f, 0.500f, 0.460f},
           kMatPaint);
    AddBox({x, yEave - 0.065f, ze}, {w * 0.5f + ov, 0.070f, 0.030f}, fascia,
           kMatPaint);
  }
  for (int e = 0; e < 2; e++) {
    const float xe = e ? x1 + 0.005f : x0 - 0.005f;
    for (int s2 = 0; s2 < 2; s2++) {
      const float ze = s2 ? zB : zA;
      Vec3 p0, p1, p2, p3;
      if (e) {   // +X gable: outward normal +X
        if (!s2) { // zA slope
          p0 = {xe, yEave - 0.11f, ze}; p1 = {xe, yEave, ze};
          p2 = {xe, yRidge, z};        p3 = {xe, yRidge - 0.11f, z};
        } else {
          p0 = {xe, yRidge - 0.11f, z}; p1 = {xe, yRidge, z};
          p2 = {xe, yEave, ze};        p3 = {xe, yEave - 0.11f, ze};
        }
        AddQuad(p0, p1, p2, p3, fascia, kMatPaint);
      } else {   // -X gable: outward normal -X
        if (!s2) {
          p0 = {xe, yEave - 0.11f, ze}; p1 = {xe, yRidge - 0.11f, z};
          p2 = {xe, yRidge, z};        p3 = {xe, yEave, ze};
        } else {
          p0 = {xe, yRidge - 0.11f, z}; p1 = {xe, yEave - 0.11f, ze};
          p2 = {xe, yEave, ze};        p3 = {xe, yRidge, z};
        }
        AddQuad(p0, p1, p2, p3, fascia, kMatPaint);
      }
    }
  }
  // Gutters along both eaves and a downpipe at the street corner.
  {
    const Vec3 gutter{0.300f, 0.295f, 0.285f};
    for (float gz2 : {zA + 0.055f, zB - 0.055f}) {
      AddBox({x, yEave - 0.100f, gz2}, {w * 0.5f + ov - 0.02f, 0.048f, 0.048f},
             gutter, kMatMetal);
      for (float gx : {x0 + 0.10f, x1 - 0.10f})
        AddCylinder({gx, yEave - 0.145f, gz2}, {gx, yEave - 0.075f, gz2},
                    0.030f, 0.030f, 6, gutter, kMatMetal);
    }
    float dx = x0 + 0.09f;
    AddCylinder({dx, 0.20f, zA + 0.055f}, {dx, yEave - 0.11f, zA + 0.055f},
                0.043f, 0.043f, 8, gutter, kMatMetal);
    AddCylinder({dx, yEave - 0.16f, zA + 0.055f},
                {dx, yEave - 0.07f, zA + 0.16f}, 0.043f, 0.043f, 6, gutter,
                kMatMetal);
    for (float sy : {1.05f, 2.25f})
      AddBox({dx, sy, zA + 0.055f}, {0.058f, 0.022f, 0.058f}, gutter, kMatMetal);
  }
  // Roof water tank on a steel stand.
  if (pick % 3 != 1) {
    float tx = x - w * 0.22f, tz = z + d * 0.10f;
    const Vec3 tank{0.090f, 0.094f, 0.100f};
    for (int l = 0; l < 4; l++) {
      float lx = tx + (l & 1 ? 0.26f : -0.26f);
      float lz = tz + (l & 2 ? 0.22f : -0.22f);
      AddCylinder({lx, yRidge - 0.45f, lz}, {lx, yRidge + 0.52f, lz}, 0.045f,
                  0.045f, 4, {0.120f, 0.116f, 0.110f}, kMatMetal);
    }
    AddCylinder({tx, yRidge + 0.52f, tz}, {tx, yRidge + 1.02f, tz}, 0.34f, 0.31f,
                10, tank, kMatMetal);
  }
  // TV aerial.
  {
    float ax = x + w * 0.28f, az = z - d * 0.06f;
    AddCylinder({ax, yRidge - 0.45f, az}, {ax, yRidge + 0.95f, az}, 0.028f,
                0.020f, 4, {0.150f, 0.148f, 0.145f}, kMatMetal);
    for (int k = 0; k < 2; k++)
      AddBox({ax, yRidge + 0.62f + 0.24f * k, az}, {0.30f, 0.016f, 0.016f},
             {0.150f, 0.148f, 0.145f}, kMatMetal);
  }
  // Brick chimney on every third house.
  if (pick % 3 == 2) {
    const float cz2 = z + d * 0.20f, cx2 = x - w * 0.20f;
    AddBox({cx2, yRidge + 0.16f, cz2}, {0.26f, 0.55f, 0.26f},
           {0.330f, 0.160f, 0.110f}, kMatConcrete);
    AddBox({cx2, yRidge + 0.74f, cz2}, {0.32f, 0.05f, 0.32f},
           {0.360f, 0.350f, 0.335f}, kMatConcrete);
    for (float py : {yRidge + 0.40f, yRidge + 0.58f})
      AddBox({cx2, py, cz2}, {0.27f, 0.014f, 0.27f}, {0.230f, 0.220f, 0.205f},
             kMatConcrete);
  }
  // Window helper: frame, glass, cross mullions, projecting sill.
  auto addWindowX = [&](float wallX, float out, float wz, float wy, float hw,
                        float hh, bool lit) {
    AddBox({wallX + out * 0.035f, wy, wz}, {0.050f, hh + 0.085f, hw + 0.085f},
           trim, kMatPaint);
    AddBox({wallX + out * 0.070f, wy, wz}, {0.022f, hh, hw},
           lit ? litCol : glass, lit ? kMatGlow : kMatGlass);
    AddBox({wallX + out * 0.094f, wy, wz}, {0.012f, hh, 0.026f}, trim, kMatPaint);
    AddBox({wallX + out * 0.094f, wy, wz}, {0.012f, 0.024f, hw}, trim, kMatPaint);
    AddBox({wallX + out * 0.085f, wy - hh - 0.100f, wz},
           {0.080f, 0.032f, hw + 0.13f}, trim, kMatPaint);
  };
  auto addWindowZ = [&](float wallZ, float out, float wx, float wy, float hw,
                        float hh, bool lit) {
    AddBox({wx, wy, wallZ + out * 0.035f}, {hw + 0.085f, hh + 0.085f, 0.050f},
           trim, kMatPaint);
    AddBox({wx, wy, wallZ + out * 0.070f}, {hw, hh, 0.022f},
           lit ? litCol : glass, lit ? kMatGlow : kMatGlass);
    AddBox({wx, wy, wallZ + out * 0.094f}, {0.026f, hh, 0.012f}, trim, kMatPaint);
    AddBox({wx, wy, wallZ + out * 0.094f}, {hw, 0.024f, 0.012f}, trim, kMatPaint);
    AddBox({wx, wy - hh - 0.100f, wallZ + out * 0.085f},
           {hw + 0.13f, 0.032f, 0.080f}, trim, kMatPaint);
  };

  const float wyG = plinthH + 1.02f;             // ground-floor window centre
  const float wyU = yEave - 0.78f;               // first-floor window centre
  const float streetWallX = x + streetX;
  // Street facade: two windows either side of the front door, plus two
  // smaller bedroom windows above.
  for (int i = 0; i < 2; i++) {
    const float sgn = i ? 1.0f : -1.0f;
    const float wzG = z + sgn * d * 0.30f;
    addWindowX(streetWallX, face, wzG, wyG, 0.34f, 0.50f, ((pick + i) % 4) == 0);
    const float wzU = z + sgn * d * 0.26f;
    addWindowX(streetWallX, face, wzU, wyU, 0.30f, 0.38f, ((pick + i) % 5) == 2);
  }
  // Front door with a recessed frame, panels, handle, step and a small canopy.
  {
    const float dz = z;
    const float doorH = 2.00f, doorHW = 0.46f;
    const float doorY = plinthH + doorH * 0.5f;
    const Vec3 doorCol = (pick % 2) ? Vec3{0.225f, 0.120f, 0.065f}
                                    : Vec3{0.095f, 0.150f, 0.165f};
    AddBox({streetWallX + face * 0.040f, doorY, dz},
           {0.055f, doorH * 0.5f + 0.075f, doorHW + 0.095f}, trim, kMatPaint);
    AddBox({streetWallX + face * 0.090f, doorY, dz},
           {0.025f, doorH * 0.5f - 0.01f, doorHW}, doorCol, kMatWood);
    for (float py : {doorY - 0.47f, doorY + 0.42f})
      AddBox({streetWallX + face * 0.118f, py, dz},
             {0.008f, 0.33f, doorHW - 0.14f}, Vec3Scale(doorCol, 0.78f),
             kMatWood);
    AddBox({streetWallX + face * 0.135f, doorY - 0.06f, dz + 0.34f},
           {0.022f, 0.045f, 0.035f}, {0.560f, 0.480f, 0.280f}, kMatMetal);
    AddBox({streetWallX + face * 0.24f, 0.11f, dz},
           {0.26f, 0.11f, doorHW + 0.20f}, {0.380f, 0.368f, 0.350f},
           kMatConcrete);
    AddBox({streetWallX + face * 0.26f, plinthH + doorH + 0.17f, dz},
           {0.30f, 0.045f, doorHW + 0.24f}, roof, kMatRoof);
  }
  // Gable and back walls: a pair of windows on each floor.
  for (int e = 0; e < 2; e++) {
    const float zg = e ? z + d * 0.5f : z - d * 0.5f;
    const float out = e ? 1.0f : -1.0f;
    for (int i = 0; i < 2; i++) {
      const float sgn = i ? 1.0f : -1.0f;
      const float wx = x + sgn * w * 0.23f;
      addWindowZ(zg, out, wx, wyG, 0.32f, 0.48f, ((pick + i + e) % 5) == 4);
      addWindowZ(zg, out, wx * 0.96f + x * 0.04f, wyU, 0.29f, 0.36f,
                 ((pick + i + e) % 6) == 3);
    }
  }
  // Wall-mounted outdoor AC unit near the front corner of the street facade.
  if (pick % 2 == 0) {
    const float cx2 = streetWallX + face * 0.18f;
    const float acz = z + d * 0.45f;
    AddBox({cx2, 0.66f, acz}, {0.17f, 0.22f, 0.28f},
           {0.230f, 0.225f, 0.215f}, kMatMetal);
    for (int g = -1; g <= 1; g++)
      AddBox({cx2 + face * 0.175f, 0.66f + 0.11f * g, acz},
             {0.012f, 0.014f, 0.25f}, {0.150f, 0.147f, 0.140f}, kMatMetal);
    // Steel angle brackets carry the unit off the wall, and a drip hose runs
    // from its back corner down to the ground.
    for (float s : {-0.20f, 0.20f}) {
      AddBox({cx2, 0.425f, acz + s}, {0.21f, 0.022f, 0.026f},
             {0.130f, 0.125f, 0.118f}, kMatMetal);
      AddBox({streetWallX + face * 0.03f, 0.55f, acz + s},
             {0.022f, 0.16f, 0.026f}, {0.130f, 0.125f, 0.118f}, kMatMetal);
      AddCylinder({cx2 + face * 0.12f, 0.42f, acz + s},
                  {streetWallX + face * 0.035f, 0.18f, acz + s}, 0.016f, 0.016f,
                  5, {0.130f, 0.125f, 0.118f}, kMatMetal);
    }
    AddCylinder({cx2 + face * 0.10f, 0.45f, acz - 0.20f},
                {cx2 + face * 0.10f, 0.02f, acz - 0.20f}, 0.014f, 0.014f, 5,
                {0.520f, 0.510f, 0.490f}, kMatMetal);
  }
  // Small projecting entrance canopy on alternate houses.
  if (pick % 2 == 1) {
    Vec3 deck{0.330f, 0.310f, 0.280f};
    AddBox({x + streetX + face * 0.50f, 2.42f, z - d * 0.18f},
           {0.50f, 0.05f, 0.60f}, deck, kMatRoof);
    for (float pz2 : {z - d * 0.18f, z + d * 0.38f}) {
      const float px2 = x + streetX + face * 0.95f;
      AddCylinder({px2, -0.06f, pz2}, {px2, 0.075f, pz2}, 0.155f, 0.125f, 8,
                  {0.360f, 0.350f, 0.330f}, kMatConcrete);
      AddCylinder({px2, 0.03f, pz2}, {px2, 2.40f, pz2}, 0.055f, 0.045f, 6,
                  deck, kMatPaint);
    }
    for (int b = 0; b < 4; b += 2) {
      const float bz = z - d * 0.18f + (b ? 0.55f : -0.55f);
      AddBox({x + streetX + face * 0.52f, 2.80f, bz}, {0.035f, 0.36f, 0.035f},
             deck, kMatPaint);
    }
    AddBox({x + streetX + face * 0.52f, 3.14f, z - d * 0.18f},
           {0.045f, 0.035f, 0.62f}, deck, kMatPaint);
  }
  Vec3 anchor{x + streetX + face * 0.16f, plinthH + h * 0.80f, z + d * 0.30f};
  AddBox({anchor.x - face * 0.04f, anchor.y, anchor.z}, {0.07f, 0.045f, 0.045f},
         kMetal, kMatMetal);
  AddCylinder({anchor.x, anchor.y + 0.04f, anchor.z},
              {anchor.x, anchor.y + 0.17f, anchor.z}, 0.030f, 0.026f, 6,
              kCeramic, kMatCeramic);
  gDropAnchors.push_back(XformPoint({anchor.x, anchor.y + 0.17f, anchor.z}));
}

static void AddPropertyLine(float x, float z0, float z1, float mirror) {
  const Vec3 wall{0.150f, 0.146f, 0.138f};
  const Vec3 cap{0.185f, 0.180f, 0.170f};
  float z = z0;
  int i = 0;
  while (z < z1 - 0.25f) {
    float seg = 7.0f + 3.0f * (float)((i * 7) % 4) / 4.0f;
    // Never let the last panel overshoot the requested end: at the junction
    // an unclipped segment ran straight across the side road.
    if (seg > z1 - z) seg = z1 - z;
    if (seg < 0.5f) break;
    float h = 1.50f + 0.26f * (float)((i * 5) % 3) / 3.0f;
    float cz = z + seg * 0.5f;
    // Concrete footing strip, sunk a little into the verge, carries the wall.
    AddBox({x, 0.015f, cz}, {0.160f, 0.065f, seg * 0.5f + 0.02f},
           {0.215f, 0.205f, 0.190f}, kMatConcrete);
    AddBox({x, h * 0.5f, cz}, {0.11f, h * 0.5f, seg * 0.5f}, wall, kMatBlockWall);
    AddBox({x, h + 0.045f, cz}, {0.17f, 0.045f, seg * 0.5f}, cap, kMatRoof);
    if ((i % 3) == 1) {
      AddBox({x, 0.015f, z}, {0.235f, 0.065f, 0.235f},
             {0.215f, 0.205f, 0.190f}, kMatConcrete);
      AddBox({x, 1.05f, z}, {0.17f, 1.05f, 0.17f}, cap, kMatPaint);
      AddBox({x, 2.14f, z}, {0.22f, 0.05f, 0.22f}, cap, kMatRoof);
    }
    if ((i % 2) == 0) {
      // Clipped garden hedge: overlapping leafy lobes with an uneven top and a
      // dark mulch strip at the foot, so it grows out of the lawn instead of
      // reading as one green capsule laid on it.
      float hx = x + mirror * (0.95f + 0.55f * (float)((i * 3) % 3) / 3.0f);
      float hz0 = z + 0.45f, hz1 = z + seg - 0.25f;
      float hl = hz1 - hz0;
      if (hl > 0.8f) {
        int nl = 3 + (int)(hl / 2.3f);
        if (nl > 10) nl = 10;
        const Vec3 hedgeCol{0.062f, 0.098f, 0.060f};
        unsigned int hs = (unsigned int)(i * 131 + (int)(x * 17.0f + z * 11.0f));
        for (int k = 0; k < nl; k++) {
          float f = ((float)k + 0.5f) / (float)nl;
          float hh = 0.50f + 0.15f * Hash01(hs + (unsigned int)k * 17u);
          float rr = 0.46f + 0.12f * Hash01(hs + (unsigned int)k * 29u);
          float rz = std::max(rr, hl / (float)nl * 0.78f);
          float lx = hx + (Hash01(hs + (unsigned int)k * 43u) - 0.5f) * 0.16f;
          float lz = hz0 + f * hl;
          AddLump({lx, hh * 0.84f, lz}, {rr, hh, rz}, 7, 4,
                  Vec3Scale(hedgeCol, 0.84f + 0.30f * Hash01(hs + (unsigned int)k * 61u)),
                  kMatLeaf, hs + (unsigned int)k * 97u, 0.22f, 0.42f);
        }
        AddLump({hx, 0.015f, (hz0 + hz1) * 0.5f},
                {0.64f, 0.065f, hl * 0.5f + 0.18f}, 8, 3,
                {0.058f, 0.058f, 0.042f}, kMatGround, hs + 7u, 0.16f, 0.0f);
      }
    }
    z += seg + 0.35f;
    i++;
  }
}

static void AddStreetLight(const PoleSpec &p, float side) {
  float armY = p.height - 2.35f;
  Vec3 a = PoleAxisAt(p, armY);
  float r = TrunkRadius(p, armY);
  const Vec3 armCol{0.205f, 0.210f, 0.215f};
  AddBox({a.x + side * (r + 0.02f), armY, a.z}, {0.055f, 0.11f, 0.075f},
         armCol, kMatMetal);
  // Two-segment outreach arm with a slight upward sweep to the lantern.
  Vec3 p0{a.x + side * r, armY, a.z};
  Vec3 p1{a.x + side * 0.78f, armY + 0.11f, a.z};
  Vec3 p2{a.x + side * 1.58f, armY + 0.34f, a.z};
  Vec3 p3{a.x + side * 2.20f, armY + 0.42f, a.z};
  AddCylinder(p0, p1, 0.050f, 0.046f, 8, armCol, kMatMetal);
  AddCylinder(p1, p2, 0.046f, 0.040f, 8, armCol, kMatMetal);
  AddCylinder(p2, p3, 0.040f, 0.036f, 8, armCol, kMatMetal);
  // LED lantern: cast housing with cooling fins over a glass lens and the
  // luminous panel underneath.
  const float hx = p3.x + side * 0.16f;
  AddBox({hx, p3.y - 0.02f, a.z}, {0.28f, 0.060f, 0.150f}, armCol, kMatMetal);
  for (int f = 0; f < 4; f++)
    AddBox({hx - side * 0.10f + side * 0.075f * f, p3.y + 0.055f, a.z},
           {0.022f, 0.022f, 0.130f}, armCol, kMatMetal);
  AddBox({hx, p3.y - 0.062f, a.z}, {0.245f, 0.016f, 0.135f},
         {0.160f, 0.160f, 0.155f}, kMatMetal);
  AddBox({hx, p3.y - 0.090f, a.z}, {0.23f, 0.028f, 0.120f},
         {0.88f, 0.68f, 0.42f}, kMatGlow);
}
static void AddVendingMachine(float x, float z, float face) {
  // Concrete pad and a low plinth under the cabinet so it stands on the verge.
  AddBox({x, 0.0f, z}, {0.52f, 0.065f, 0.42f}, {0.330f, 0.320f, 0.300f},
         kMatConcrete);
  AddBox({x, 0.05f, z}, {0.50f, 0.070f, 0.40f}, {0.185f, 0.180f, 0.170f},
         kMatConcrete);
  AddBox({x, 0.84f, z}, {0.42f, 0.74f, 0.32f}, {0.185f, 0.150f, 0.120f},
         kMatMetal);
  AddBox({x + face * 0.46f, 0.86f, z}, {0.03f, 0.58f, 0.26f},
         {0.88f, 0.93f, 1.00f}, kMatGlow);
  AddBox({x + face * 0.45f, 0.24f, z}, {0.03f, 0.12f, 0.24f},
         {0.30f, 0.26f, 0.22f}, kMatMetal);
  AddLump({x, 0.015f, z + 0.30f}, {0.58f, 0.06f, 0.26f}, 8, 3,
          {0.058f, 0.055f, 0.044f}, kMatGround, 0x77u, 0.25f, 0.0f);
}

static void AddWheelieBin(float x, float z, const Vec3 &body, unsigned int seed,
                          bool flip) {
  // Small pad, a dark patch of dirt, then the bin with lid, handle and wheels.
  AddBox({x, 0.0f, z}, {0.36f, 0.055f, 0.36f}, {0.330f, 0.320f, 0.300f},
         kMatConcrete);
  AddLump({x, 0.02f, z}, {0.55f, 0.065f, 0.50f}, 8, 3,
          {0.056f, 0.055f, 0.043f}, kMatGround, seed, 0.22f, 0.0f);
  float lean = flip ? 1.0f : -1.0f;
  AddBox({x, 0.21f, z}, {0.205f, 0.16f, 0.215f}, Vec3Scale(body, 0.82f), kMatPaint);
  AddBox({x, 0.46f, z}, {0.245f, 0.28f, 0.255f}, body, kMatPaint);
  AddBox({x + lean * 0.02f, 0.77f, z}, {0.275f, 0.055f, 0.285f},
         Vec3Scale(body, 0.72f), kMatPaint);
  AddBox({x + lean * 0.28f, 0.86f, z}, {0.035f, 0.030f, 0.24f},
         {0.120f, 0.118f, 0.112f}, kMatMetal);
  for (float s : {-0.21f, 0.21f})
    AddCylinder({x + lean * 0.24f, 0.12f, z + s}, {x + lean * 0.29f, 0.12f, z + s},
                0.10f, 0.10f, 10, {0.030f, 0.030f, 0.032f}, kMatCable);
}
// A broadleaf street or garden tree. Smooth ellipsoid blobs read as rubber
// under sunlight, so the crown is built from foliage instead: a flared, crooked
// trunk, bent main limbs with secondary branches, and hundreds of small leaf
// cards spread over overlapping lobes. Every card is a pointed four-vertex
// leaf with its own green tint and a shading normal bent toward the crown, so
// the canopy lights as one soft mass while the silhouette stays ragged.
static float TreeRand(unsigned int &s) {
  s = s * 1664525u + 1013904223u;
  return (float)((s >> 8) & 0x00ffffffu) / 16777216.0f;
}

static Vec3 TreeRandUnit(unsigned int &s) {
  float z = TreeRand(s) * 2.0f - 1.0f;
  float a = TreeRand(s) * 6.2831853f;
  float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
  return {r * std::cos(a), z, r * std::sin(a)};
}

static Vec3 RotateAbout(const Vec3 &v, const Vec3 &axis, float ang) {
  const float c = std::cos(ang), sn = std::sin(ang);
  return Vec3Add(Vec3Add(Vec3Scale(v, c), Vec3Scale(Vec3Cross(axis, v), sn)),
                 Vec3Scale(axis, Vec3Dot(axis, v) * (1.0f - c)));
}

static void AddLeafCard(const Vec3 &base, const Vec3 &tip, const Vec3 &side,
                        float halfW, const Vec3 &color, const Vec3 &shadeN) {
  const Vec3 axis = Vec3Sub(tip, base);
  const Vec3 shoulder = Vec3Add(base, Vec3Scale(axis, 0.42f));
  const Vec3 s1 = Vec3Add(shoulder, Vec3Scale(side, halfW));
  const Vec3 s2 = Vec3Add(shoulder, Vec3Scale(side, -halfW));
  unsigned int s = (unsigned int)gVerts.size();
  PushVert(base, shadeN, color, kMatLeaf);
  PushVert(s1, shadeN, color, kMatLeaf);
  PushVert(tip, shadeN, color, kMatLeaf);
  PushVert(s2, shadeN, color, kMatLeaf);
  gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
  gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
}

static void AddLeafSpray(const Vec3 &c, const Vec3 &out, float R,
                         const Vec3 &leafCol, float shade, int leaves,
                         unsigned int &rs) {
  for (int i = 0; i < leaves; i++) {
    const Vec3 base = Vec3Add(c, Vec3Scale(TreeRandUnit(rs), R * 0.40f));
    Vec3 dir = Vec3Add(
        Vec3Add(Vec3Scale(out, 0.55f), Vec3Scale(TreeRandUnit(rs), 0.85f)),
        Vec3{0.0f, -0.16f - 0.22f * TreeRand(rs), 0.0f});
    dir = Vec3Norm(dir);
    const float len = R * (0.60f + 0.62f * TreeRand(rs));
    const Vec3 tip = Vec3Add(base, Vec3Scale(dir, len));
    Vec3 side = Vec3PerpTo(dir);
    side = RotateAbout(side, dir, TreeRand(rs) * 6.2831853f);
    const float halfW = len * (0.15f + 0.085f * TreeRand(rs));
    const Vec3 leafN = Vec3Cross(dir, side);
    const Vec3 shadeN =
        Vec3Norm(Vec3Add(Vec3Scale(leafN, 0.45f), Vec3Scale(out, 0.70f)));
    float tone = (0.72f + 0.54f * TreeRand(rs)) * shade;
    Vec3 col = Vec3Scale(leafCol, tone);
    const float pick = TreeRand(rs);
    if (pick < 0.05f)
      col = Vec3Add(Vec3Scale(col, 0.55f), Vec3{0.052f, 0.036f, 0.010f});
    else if (pick < 0.15f)
      col = Vec3Add(Vec3Scale(col, 0.86f), Vec3{0.020f, 0.012f, 0.0f});
    col.x *= 0.86f + 0.30f * TreeRand(rs);
    AddLeafCard(base, tip, side, halfW, col, shadeN);
  }
}

static void AddFoliageLobe(const Vec3 &c, float rx, float ry, int sprays,
                           float cardR, const Vec3 &leafCol, unsigned int &rs,
                           bool nearTree) {
  // A recessed dark mass inside the lobe: gaps between the cards then read as
  // shade deep in the crown instead of showing sky through the tree.
  AddLump(c, {rx * 0.54f, ry * 0.54f, rx * 0.54f}, nearTree ? 8 : 6,
          nearTree ? 5 : 4,
          Vec3Scale(leafCol, 0.40f), kMatLeaf, (unsigned int)rs ^ 0x9e37u,
          0.20f, 0.50f);
  const float kGolden = 2.39996323f;
  for (int k = 0; k < sprays; k++) {
    const float t = ((float)k + 0.5f) / (float)sprays;
    const float y = 1.0f - 2.0f * t;
    const float rr = std::sqrt(std::max(0.0f, 1.0f - y * y));
    const float a = (float)k * kGolden + TreeRand(rs) * 0.60f;
    Vec3 dir{rr * std::cos(a), y, rr * std::sin(a)};
    dir = Vec3Norm(Vec3Add(dir, Vec3Scale(TreeRandUnit(rs), 0.24f)));
    const float rf = 1.0f - 0.36f * TreeRand(rs);
    const Vec3 p{c.x + dir.x * rx * rf, c.y + dir.y * ry * rf,
                 c.z + dir.z * rx * rf};
    // Outer and upper leaves catch more sun; stray tone per spray keeps the
    // canopy from reading as one flat green sheet.
    const float upShade = 0.80f + 0.30f * (0.5f + 0.5f * dir.y);
    const float stray = 0.88f + 0.24f * TreeRand(rs);
    const int leaves = nearTree ? 5 + (int)(TreeRand(rs) * 3.0f)
                                : 3 + (int)(TreeRand(rs) * 3.0f);
    AddLeafSpray(p, dir, cardR * (0.84f + 0.38f * TreeRand(rs)), leafCol,
                 upShade * stray, leaves, rs);
  }
}

static void AddTree(float cx, float cz, float th, float spread, float g,
                    unsigned int seed, bool nearTree) {
  unsigned int rs = seed * 2654435761u + 0x2545f491u;
  // Per-tree habit: some narrow and upright, some broad and spreading.
  const float habit = TreeRand(rs);
  const float crownW =
      spread * (habit < 0.30f ? 0.82f : (habit > 0.72f ? 1.16f : 1.0f));
  const float crownBase = th * (0.32f + 0.06f * TreeRand(rs));
  const float crownH = th * (0.60f + 0.05f * TreeRand(rs));
  const float crownTop = crownBase + crownH;
  const Vec3 bark{0.118f, 0.100f, 0.082f};
  const Vec3 barkDark{0.070f, 0.060f, 0.050f};
  const float hue = Hash01(seed + 71u);
  const Vec3 leafCol{0.048f + 0.048f * g + 0.030f * hue, 0.080f + 0.060f * g,
                     0.028f + 0.020f * g + 0.012f * hue};
  const float leanX = (TreeRand(rs) - 0.5f) * 0.55f;
  const float leanZ = (TreeRand(rs) - 0.5f) * 0.55f;
  const float twist = TreeRand(rs) * 6.2831853f;
  const float kTwoPi = 6.2831853f;
  const float trunkR = spread * 0.085f + 0.055f;
  // Flared root collar, then a gently crooked trunk.
  AddCylinder({cx, -0.32f, cz}, {cx, 0.32f, cz}, spread * 0.17f + 0.10f,
              trunkR * 1.10f, 10, barkDark, kMatBark);
  const Vec3 p1{cx + leanX * 0.35f + (TreeRand(rs) - 0.5f) * 0.10f,
                crownBase * 0.52f,
                cz + leanZ * 0.35f + (TreeRand(rs) - 0.5f) * 0.10f};
  const Vec3 fork{cx + leanX, crownBase * 0.94f, cz + leanZ};
  AddCylinder({cx, 0.26f, cz}, p1, trunkR * 1.02f, trunkR * 0.84f, 9, bark,
              kMatBark);
  AddCylinder(p1, fork, trunkR * 0.84f, trunkR * 0.72f, 8, bark, kMatBark);
  // Mulch / soil mound blends the root flare into the lawn.
  AddLump({cx, 0.02f, cz}, {spread * 0.34f, 0.085f, spread * 0.34f}, 8, 3,
          {0.060f, 0.058f, 0.042f}, kMatGround, seed + 3u, 0.22f, 0.0f);

  struct Lobe { Vec3 c; float r, ry; };
  Lobe lobes[14];
  int lobeCount = 0;
  const float cardR =
      nearTree ? 0.36f + 0.07f * spread : 0.95f + 0.12f * spread;
  const int limbs = nearTree ? 5 + (int)(TreeRand(rs) * 3.0f)
                             : 4 + (int)(TreeRand(rs) * 2.0f);
  for (int k = 0; k < limbs; k++) {
    const float a = twist + kTwoPi * (float)k / (float)limbs +
                    0.42f * (TreeRand(rs) - 0.5f);
    const float reach = crownW * (0.46f + 0.26f * TreeRand(rs));
    const float rise = crownH * (0.30f + 0.28f * TreeRand(rs));
    const Vec3 lb{fork.x, fork.y - 0.10f * (float)k, fork.z};
    const Vec3 lt{fork.x + std::cos(a) * reach, fork.y + rise,
                  fork.z + std::sin(a) * reach};
    const Vec3 lm =
        Vec3Add(Vec3Scale(Vec3Add(lb, lt), 0.5f),
                Vec3{(TreeRand(rs) - 0.5f) * reach * 0.16f, rise * 0.10f,
                     (TreeRand(rs) - 0.5f) * reach * 0.16f});
    AddCylinder(lb, lm, trunkR * 0.58f, trunkR * 0.34f, 7, bark, kMatBark);
    AddCylinder(lm, lt, trunkR * 0.34f, trunkR * 0.15f, 6, bark, kMatBark);
    // One side branch forks off each limb and disappears into the foliage.
    const float a2 =
        a + (k & 1 ? 1.0f : -1.0f) * (0.55f + 0.5f * TreeRand(rs));
    const Vec3 sb = Vec3Add(lb, Vec3Scale(Vec3Sub(lt, lb), 0.48f));
    const float sreach = crownW * (0.25f + 0.16f * TreeRand(rs));
    const Vec3 st{sb.x + std::cos(a2) * sreach,
                  sb.y + crownH * (0.18f + 0.12f * TreeRand(rs)),
                  sb.z + std::sin(a2) * sreach};
    AddCylinder(sb, st, trunkR * 0.24f, trunkR * 0.07f, 5, bark, kMatBark);
    const float lr = crownW * (0.42f + 0.16f * TreeRand(rs));
    const float lry = crownH * (0.24f + 0.08f * TreeRand(rs));
    Vec3 lc{lt.x, lt.y + lr * 0.18f, lt.z};
    if (lc.y > crownTop - lry * 0.70f) lc.y = crownTop - lry * 0.70f;
    if (lobeCount < 12) lobes[lobeCount++] = {lc, lr, lry};
  }
  // A top crown lobe and a few low skirt lobes break the lollipop outline.
  lobes[lobeCount++] = {{fork.x + leanX * 0.4f,
                         crownBase + crownH * (0.68f + 0.06f * TreeRand(rs)),
                         fork.z + leanZ * 0.4f},
                        crownW * (0.46f + 0.10f * TreeRand(rs)),
                        crownH * (0.26f + 0.05f * TreeRand(rs))};
  const int skirt = nearTree ? 2 : 1;
  for (int k = 0; k < skirt && lobeCount < 14; k++) {
    const float a = twist + 1.9f +
                    kTwoPi * ((float)k + 0.37f) / (float)skirt +
                    0.5f * (TreeRand(rs) - 0.5f);
    const float d = crownW * (0.44f + 0.22f * TreeRand(rs));
    const float lr = crownW * (0.30f + 0.10f * TreeRand(rs));
    lobes[lobeCount++] = {{fork.x + std::cos(a) * d,
                           crownBase + crownH * (0.16f + 0.10f * TreeRand(rs)),
                           fork.z + std::sin(a) * d},
                          lr, lr * 0.85f};
  }
  for (int k = 0; k < lobeCount; k++) {
    const Lobe &L = lobes[k];
    int sprays = nearTree ? 46 : 15;
    sprays = (int)((float)sprays * (0.82f + 0.34f * (L.r / crownW)));
    AddFoliageLobe(L.c, L.r, L.ry, sprays, cardR, leafCol, rs, nearTree);
  }
}

static void AddTreeline() {
  const int kCount = 64;
  for (int i = 0; i < kCount; i++) {
    float a = (float)i * 2.3999632f;               
    float rad = 200.0f + 95.0f * (float)((i * 7) % 5) / 5.0f;
    float cx = std::sin(a) * rad * 1.25f;
    float cz = 90.0f + std::cos(a) * rad;
    float th = 8.5f + 8.5f * (float)((i * 13) % 7) / 7.0f;
    float spread = 2.5f + 1.9f * (float)((i * 5) % 4) / 4.0f;
    float g = 0.55f + 0.45f * (float)((i * 11) % 5) / 5.0f;
    AddTree(cx, cz, th, spread, g, 0x100u + (unsigned int)i * 37u, false);
  }
  // a low ridge of hills behind the trees, so the skyline is not a hard line
  for (int i = 0; i < 26; i++) {
    float a = (float)i * 0.2417f + 0.3f;
    float rad = 330.0f + 40.0f * (float)((i * 3) % 4);
    float cx = std::sin(a) * rad * 1.5f;
    float cz = 90.0f + std::cos(a) * rad;
    float hh = 26.0f + 16.0f * (float)((i * 9) % 5) / 5.0f;
    AddBox({cx, hh * 0.30f, cz}, {hh * 1.7f, hh * 0.30f, hh * 1.2f},
           {0.215f, 0.185f, 0.175f}, kMatLeaf);
  }
}

// Garden trees in the back lots behind the houses, so the roofline has real
// crowns standing behind it instead of a bare skyline. Lots that already hold
// a house, or that lie on the side street, are skipped.
static void AddGardenTrees() {
  int placed = 0;
  for (int i = 0; i < 32 && placed < 14; i++) {
    const float z = 7.0f + 6.4f * (float)i;
    if (z > 170.0f) break;
    if (std::fabs(z - kCrossZ) < 8.0f) continue;
    const bool right = (i % 2) == 0;
    const float x = right ? 21.5f + 3.1f * (float)((i * 5) % 3)
                          : -20.0f - 3.0f * (float)((i * 7) % 3);
    if (!HouseSiteClear(x, z, 3.4f, 3.4f)) continue;
    const float th = 7.6f + 1.9f * (float)((i * 3) % 4);
    const float spread = 2.5f + 0.7f * (float)((i * 11) % 3);
    const float g = 0.68f + 0.32f * (float)((i * 13) % 5) / 5.0f;
    AddTree(x, z, th, spread, g, 0x51u + (unsigned int)i * 97u, true);
    placed++;
  }
}
// ------------------------------------------------------------ cross street
// A second street meets the corridor at kCrossZ: a road with its own kerbs and
// centre line, a line of poles down each footpath, houses on both sides and its
// own conductors, then spans tying its poles back into the corridor's. It is
// laid out in the corridor's frame and rotated into place by PushVert.
static void BuildCrossStreet(const std::vector<PoleSpec> &lineA,
                             const std::vector<PoleSpec> &lineB) {
  const float z0 = -62.0f, z1 = 62.0f;
  // Local Z runs along the side street (world X). The side street stops at
  // the corridor deck edge so the two carriageways meet without overlapping.
  const float kCrossDeckCut = kRoadHalf + 0.05f;
  const float kCrossPaintCut = kRoadHalf + 0.10f;
  std::vector<PoleSpec> nearLine, farLine;
  BeginCrossFrame(kRoadX, kCrossZ);

  {
    const Vec3 n{0.0f, 1.0f, 0.0f};
    // Same colour as the corridor deck so the two overlapping surfaces at the
    // junction read as one continuous road instead of a patchwork seam.
    const Vec3 road{0.085f, 0.086f, 0.092f};
    // The side street's carriageway runs up to each edge of the corridor's
    // deck and stops there. The corridor road itself covers the junction
    // square, so no part of the junction is drawn twice on the same plane.
    for (int seg = 0; seg < 2; seg++) {
      float za = seg ? kCrossDeckCut : z0;
      float zb = seg ? z1 : -kCrossDeckCut;
      unsigned int s = (unsigned int)gVerts.size();
      PushVert({-kRoadHalf, kRoadY, za}, n, road, kMatRoad);
      PushVert({kRoadHalf, kRoadY, za}, n, road, kMatRoad);
      PushVert({kRoadHalf, kRoadY, zb}, n, road, kMatRoad);
      PushVert({-kRoadHalf, kRoadY, zb}, n, road, kMatRoad);
      gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
      gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
    }
    // Concrete slab footways up both sides of the side street, broken at the
    // mouth of the junction like the corridor's own footways.
    {
      const Vec3 walk{0.420f, 0.410f, 0.390f};
      for (int e = 0; e < 2; e++) {
        const float xs = e ? kRoadHalf + 0.05f : -kRoadHalf - 0.05f;
        const float xe = e ? xs + 1.0f : xs - 1.0f;
        for (int seg = 0; seg < 2; seg++) {
          const float a = seg ? 5.4f : z0;
          const float b = seg ? z1 : -5.4f;
          unsigned int fs = (unsigned int)gVerts.size();
          PushVert({xs, kRoadY, a}, n, walk, kMatPaving);
          PushVert({xe, kRoadY, a}, n, walk, kMatPaving);
          PushVert({xe, kRoadY, b}, n, walk, kMatPaving);
          PushVert({xs, kRoadY, b}, n, walk, kMatPaving);
          gIdx.push_back(fs); gIdx.push_back(fs + 1); gIdx.push_back(fs + 2);
          gIdx.push_back(fs); gIdx.push_back(fs + 2); gIdx.push_back(fs + 3);
        }
      }
    }
    // Kerbs run up to the mouth of the junction and stop, the way the
    // corridor's own kerbs now stop on either side of it.
    for (int e = 0; e < 2; e++) {
      float xc = e ? kRoadHalf + 0.16f : -kRoadHalf - 0.16f;
      for (int seg = 0; seg < 2; seg++) {
        float a = seg ? 5.0f : z0;
        float b = seg ? z1 : -5.0f;
        AddBox({xc, kKerbTopY * 0.5f, (a + b) * 0.5f},
               {0.16f, kKerbTopY * 0.5f, (b - a) * 0.5f},
               {0.400f, 0.392f, 0.375f}, kMatKerb);
      }
    }
    const Vec3 paint{0.800f, 0.804f, 0.780f};
    for (float z = z0; z < z1; z += 7.0f) {
      // Keep the 3 m dash out of the corridor carriageway.
      if (z + 3.0f > -kCrossDeckCut && z < kCrossDeckCut) continue;
      unsigned int ds = (unsigned int)gVerts.size();
      PushVert({-0.09f, kPaintY, z}, n, paint, kMatLine);
      PushVert({0.09f, kPaintY, z}, n, paint, kMatLine);
      PushVert({0.09f, kPaintY, z + 3.0f}, n, paint, kMatLine);
      PushVert({-0.09f, kPaintY, z + 3.0f}, n, paint, kMatLine);
      gIdx.push_back(ds); gIdx.push_back(ds + 1); gIdx.push_back(ds + 2);
      gIdx.push_back(ds); gIdx.push_back(ds + 2); gIdx.push_back(ds + 3);
    }
    // Edge lines, laid the way the corridor's are: a solid strip just inside
    // each kerb, broken across the mouth of the junction.
    for (int e = 0; e < 2; e++) {
      float xl = e ? kRoadHalf - 0.40f : -kRoadHalf + 0.26f;
      for (int seg = 0; seg < 2; seg++) {
        float a = seg ? kCrossPaintCut : z0;
        float b = seg ? z1 : -kCrossPaintCut;
        unsigned int es = (unsigned int)gVerts.size();
        PushVert({xl, kPaintY, a}, n, paint, kMatLine);
        PushVert({xl + 0.14f, kPaintY, a}, n, paint, kMatLine);
        PushVert({xl + 0.14f, kPaintY, b}, n, paint, kMatLine);
        PushVert({xl, kPaintY, b}, n, paint, kMatLine);
        gIdx.push_back(es); gIdx.push_back(es + 1); gIdx.push_back(es + 2);
        gIdx.push_back(es); gIdx.push_back(es + 2); gIdx.push_back(es + 3);
      }
    }
  }

  for (int i = 0; i <= 10; i++) {
    float z = -56.0f + 11.2f * i;
    if (std::fabs(z) < 10.0f) continue;   // leave the junction mouth clear
    PoleSpec np{-6.0f, z, 12.0f, (i % 2) == 0, i == 2,
                0.09f * ((i * 7) % 3 - 1), 0.07f * ((i * 5) % 3 - 1)};
    if (i == 1 || i == 7) np.model = kPoleSteelModel;
    else if (i == 4) np.model = kPoleWoodModel;
    else if (i == 6) np.model = kPoleHFrameModel;
    np.variant = i * 4 + 2;
    nearLine.push_back(np);
    PoleSpec fp{5.4f, z, 11.5f, (i % 2) == 1, i == 6,
                0.07f * ((i * 3) % 3 - 1), 0.06f * ((i * 11) % 3 - 1)};
    if (i == 3 || i == 9) fp.model = kPoleSteelModel;
    else if (i == 6) fp.model = kPoleWoodModel;
    else if (i == 8) fp.model = kPoleHFrameModel;
    fp.variant = i * 4 + 4;
    farLine.push_back(fp);
  }
  for (const PoleSpec &p : nearLine) AddPole(p, true);
  for (const PoleSpec &p : farLine) AddPole(p, true);
  for (int i = 0; i < (int)nearLine.size(); i += 2)
    AddStreetLight(nearLine[i], 1.0f);

  // houses down both footpaths, set back behind their own low walls. A lot is
  // left empty where the corridor's own houses already stand, because two boxes
  // sharing a wall face z-fight into blocks of one wall tint and then another.
  for (int i = 0; i < 7; i++) {
    float z = -54.0f + 18.0f * i;
    if (std::fabs(z) < 13.0f) continue;
    const float w0 = 5.0f + 1.2f * (float)(i % 3);
    const float d0 = 5.4f + 1.0f * (float)((i * 5) % 3);
    if (HouseSiteClear(-14.0f - 1.6f * (float)(i % 3), z, w0, d0))
      AddHouse(-14.0f - 1.6f * (float)(i % 3), z, w0, d0,
               3.2f + 0.8f * (float)((i * 7) % 3), 1.0f);
    const float w1 = 5.2f + 1.1f * (float)((i * 3) % 3);
    const float d1 = 5.6f + 0.9f * (float)((i * 7) % 3);
    if (HouseSiteClear(15.0f + 1.8f * (float)(i % 2), z + 3.0f, w1, d1))
      AddHouse(15.0f + 1.8f * (float)(i % 2), z + 3.0f, w1, d1,
               3.0f + 0.9f * (float)((i * 5) % 3), -1.0f);
  }
  // Its own low walls and clipped hedges, set back from the kerbs up both
  // footpaths and broken only at the mouth of the junction.
  for (int seg = 0; seg < 2; seg++) {
    float a = seg ? 14.0f : z0;
    float b = seg ? z1 : -14.0f;
    AddPropertyLine(-10.2f, a, b, -1.0f);
    AddPropertyLine(11.6f, a, b, 1.0f);
  }

  // its own conductors, comms bundles and loose spans, pole to pole
  for (const std::vector<PoleSpec> *line : {&nearLine, &farLine}) {
    for (int i = 0; i + 1 < (int)line->size(); i++) {
      const PoleSpec &p = (*line)[i];
      const PoleSpec &q = (*line)[i + 1];
      for (int i = 0; i < 4; i++)
        AddWire(ArmInsulatorTop(p, i), ArmInsulatorTop(q, i), 0.30f,
                0.030f, 12, kCable, kMatCable);
      AddWire(PoleTopInsulatorTop(p), PoleTopInsulatorTop(q), 0.38f, 0.035f, 12,
              kCableOld, kMatCable);
      for (int i = 0; i < 4; i++)
        AddWire(Arm2InsulatorTop(p, i), Arm2InsulatorTop(q, i), 0.34f,
                0.027f, 12, kCableOld, kMatCable);
      for (float reach : kTopSpools)
        AddWire(TopBracketInsulatorTop(p, reach), TopBracketInsulatorTop(q, reach),
                0.28f, 0.022f, 10, kCable, kMatCable);
      for (int k = 0; k < 14; k++) {
        float u0 = (float)k * 0.37f;  u0 -= std::floor(u0);
        float u1 = (float)k * 0.61f + 0.23f; u1 -= std::floor(u1);
        float u2 = (float)k * 0.83f;  u2 -= std::floor(u2);
        AddWire(TelecomBracketTop(p, (u0 * 2.0f - 1.0f) * 0.96f),
                TelecomBracketTop(q, (u1 * 2.0f - 1.0f) * 0.96f), 0.22f + 0.30f * u2,
                0.019f + 0.010f * u2, 9, (k % 4 == 0) ? kCable : kCableOld,
                kMatCable);
      }
      for (int k = 0; k < 5; k++) {
        float u0 = (float)k * 0.41f + 0.07f; u0 -= std::floor(u0);
        float h = 5.4f + 2.1f * u0;
        const Vec3 pa = PoleAxisAt(p, h);
        const Vec3 pb = PoleAxisAt(q, h);
        AddWire(PoleSurfaceToward(p, h, pb), PoleSurfaceToward(q, h, pa), 0.36f,
                0.009f, 9, kCableOld, kMatCable);
      }
    }
    AddTelecomBundle(TelecomBracketTop((*line)[0], 0.35f),
                     TelecomBracketTop((*line)[1], 0.35f), 5, 0.024f, 11, kCable);
  }
  // horizontal spans straight across the side road between the two lines
  for (int i = 0; i < (int)nearLine.size(); i++) {
    const PoleSpec &p = nearLine[i];
    const PoleSpec &q = farLine[i % farLine.size()];
    for (int k = 0; k < 6; k++) {
      float u = (float)k / 6.0f;
      float h = 4.6f + 4.0f * u;
      const Vec3 pa = PoleAxisAt(p, h);
      const Vec3 pb = PoleAxisAt(q, h);
      AddWire(PoleSurfaceToward(p, h, pb), PoleSurfaceToward(q, h, pa),
              0.32f + 0.14f * (float)(k % 3),
              0.009f + 0.005f * (float)((k + i) % 3), 10,
              (k % 2 == 0) ? kCable : kCableOld, kMatCable);
    }
  }
  AddTangleSpans(nearLine, farLine, 0x97u);

  EndCrossFrame();

  // ---- tie the cross street into the corridor itself
  auto nearestPole = [](const std::vector<PoleSpec> &line, float z) {
    const PoleSpec *best = &line[0];
    for (const PoleSpec &p : line)
      if (std::fabs(p.z - z) < std::fabs(best->z - z)) best = &p;
    return best;
  };
  struct Tie { float lx, lz; const std::vector<PoleSpec> *line; float mz; };
  const Tie ties[4] = {{-6.0f, -14.0f, &lineA, 51.6f},
                       {-6.0f, 14.0f, &lineA, 64.0f},
                       {5.4f, -14.0f, &lineB, 52.5f},
                       {5.4f, 14.0f, &lineB, 68.0f}};
  for (const Tie &t : ties) {
    const PoleSpec &mp = *nearestPole(*t.line, t.mz);
    for (int k = 0; k < 5; k++) {
      float h = 4.7f + 0.85f * (float)k;
      Vec3 a{kRoadX + t.lz, h, kCrossZ - t.lx};
      Vec3 b = PoleAxisAt(mp, h);
      AddWire(a, b, 0.28f + 0.06f * (float)(k % 3), 0.013f, 12, kCableOld,
              kMatCable);
    }
  }
  // and a service drop off every cross pole that has a roof within reach
  for (const std::vector<PoleSpec> *line : {&nearLine, &farLine}) {
    for (const PoleSpec &p : *line) {
      Vec3 from{kRoadX + p.z, 5.35f, kCrossZ - p.x};
      int best = -1;
      float bestD = 1e9f;
      for (size_t k = 0; k < gDropAnchors.size(); k++) {
        const Vec3 &q = gDropAnchors[k];
        float d = std::sqrt((q.x - from.x) * (q.x - from.x) +
                            (q.z - from.z) * (q.z - from.z));
        if (d > 3.0f && d < bestD) { bestD = d; best = (int)k; }
      }
      if (best < 0 || bestD > 20.0f) continue;
      AddCylinder({from.x, from.y - 0.07f, from.z},
                  {from.x, from.y + 0.07f, from.z}, 0.026f, 0.026f, 6, kMetal,
                  kMatMetal);
      AddWire(from, gDropAnchors[best], 0.50f, 0.017f, 13, kCableOld,
              kMatCable);
    }
  }
}

static void BuildSceneGeometry() {
  gVerts.clear();
  gIdx.clear();
  gLineA.clear();
  gLineB.clear();
  gDropAnchors.clear();
  {
    unsigned int s = (unsigned int)gVerts.size();
    Vec3 n{0, 1, 0};
    PushVert({-430, kGroundY, -300}, n, kGravel, kMatGround);
    PushVert({430, kGroundY, -300}, n, kGravel, kMatGround);
    PushVert({430, kGroundY, 880}, n, kGravel, kMatGround);
    PushVert({-430, kGroundY, 880}, n, kGravel, kMatGround);
    gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
    gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
  }

  std::vector<PoleSpec> lineA;
  for (int i = 0; i < 15; i++) {
    PoleSpec p{-3.4f, 2.0f + 12.4f * i, 12.0f,
               ((i % 2) == 1) || i == 2 || i == 6, i == 3 || i == 9,
               0.10f * ((i * 7) % 3 - 1), 0.08f * ((i * 5) % 3 - 1)};
    // A real street mixes spun-concrete, steel-tube, timber and H-frame poles;
    // spread them so the nearest poles in view already show several models.
    if (i == 2 || i == 7 || i == 12) p.model = kPoleSteelModel;
    else if (i == 5 || i == 11) p.model = kPoleWoodModel;
    else if (i == 3 || i == 9) p.model = kPoleHFrameModel;
    p.variant = i * 5 + 1;
    lineA.push_back(p);
  }
  for (const PoleSpec &p : lineA) AddPole(p, true);
  {
    static const int boxes[4] = {1, 5, 9, 13};
    AddWhiteBoxRun(lineA, boxes, 4);
  }
  gLineA = lineA;
  for (int i = 0; i < (int)lineA.size(); i += 2) AddStreetLight(lineA[i], 1.0f);
  // Street furniture the eye expects on a Japanese residential road: cast-iron
  // manhole covers in each lane and grated gutter inlets beside the kerb.
  {
    const Vec3 iron{0.075f, 0.072f, 0.068f};
    const Vec3 ironHi{0.110f, 0.105f, 0.098f};
    for (int i = 0; i < 6; i++) {
      float z = -150.0f + 52.0f * (float)i + (float)(i % 2) * 23.0f;
      float mx = kRoadX + ((i % 2) ? 0.95f : -0.95f);
      AddCylinder({mx, kRoadY - 0.02f, z}, {mx, kRoadY + 0.006f, z}, 0.33f, 0.33f, 20, iron, kMatMetal);
      AddCylinder({mx, kRoadY + 0.006f, z}, {mx, kRoadY + 0.012f, z}, 0.27f, 0.27f, 20, ironHi, kMatMetal);
      AddCylinder({mx, kRoadY + 0.012f, z}, {mx, kRoadY + 0.014f, z}, 0.20f, 0.20f, 20, iron, kMatMetal);
    }
    for (int i = 0; i < 7; i++) {
      float z = -140.0f + 44.0f * (float)i;
      float gx = kRoadX + kRoadHalf - 0.28f;
      AddBox({gx, kRoadY + 0.004f, z}, {0.17f, 0.004f, 0.30f}, iron, kMatMetal);
      for (int k = -3; k <= 3; k++)
        AddBox({gx + 0.17f * 0.0f + (float)k * 0.045f, kRoadY + 0.009f, z}, {0.009f, 0.005f, 0.28f},
               ironHi, kMatMetal);
    }
  }
  for (int i = 0; i + 1 < (int)lineA.size(); i++) {
    const PoleSpec &p = lineA[i];
    const PoleSpec &q = lineA[i + 1];
    // Conductors run level from pole to pole: same attachment height at both
    // ends, no catenary dip between them.
    for (int i = 0; i < 4; i++)
      AddWire(ArmInsulatorTop(p, i), ArmInsulatorTop(q, i), 0.34f,
              0.032f, 14, kCable, kMatCable);
    AddWire(PoleTopInsulatorTop(p), PoleTopInsulatorTop(q), 0.42f, 0.037f, 14,
            kCableOld, kMatCable);
    for (int i = 0; i < 4; i++)
      AddWire(Arm2InsulatorTop(p, i), Arm2InsulatorTop(q, i), 0.38f,
              0.028f, 12, kCable, kMatCable);
    for (float reach : kTopSpools)
      AddWire(TopBracketInsulatorTop(p, reach), TopBracketInsulatorTop(q, reach),
              0.30f, 0.024f, 12, kCable, kMatCable);
  }

  for (int i = 0; i + 1 < (int)lineA.size(); i++) {
    const PoleSpec &p = lineA[i];
    const PoleSpec &q = lineA[i + 1];
    // The comms bundle: twenty-six thin cables at their own spacings, plus a
    // lower row that peels off toward the far side of the street.
    for (int k = 0; k < 26; k++) {
      float fk = (float)k;
      float u0 = fk * 0.37f;  u0 -= std::floor(u0);
      float u1 = fk * 0.61f + 0.23f; u1 -= std::floor(u1);
      float u3 = fk * 0.83f;  u3 -= std::floor(u3);
      Vec3 a = TelecomBracketTop(p, (u0 * 2.0f - 1.0f) * 0.96f);
      Vec3 b = TelecomBracketTop(q, (u1 * 2.0f - 1.0f) * 0.96f);
      float r = 0.019f + 0.011f * u3;
      AddWire(a, b, 0.22f + 0.34f * u3, r, 10, (k % 5 == 0) ? kCable : kCableOld,
              kMatCable);
    }
    for (int k = 0; k < 5; k++) {
      float fk = (float)k;
      float u0 = fk * 0.53f + 0.11f; u0 -= std::floor(u0);
      float u1 = fk * 0.71f + 0.37f; u1 -= std::floor(u1);
      float u2 = fk * 0.43f; u2 -= std::floor(u2);
      Vec3 a = TelecomBracketTop(p, (u0 * 2.0f - 1.0f) * 0.74f);
      Vec3 b = TelecomBracketTop(q, (u1 * 2.0f - 1.0f) * 0.74f);
      a.y -= 0.26f; b.y -= 0.26f;
      AddWire(a, b, 0.30f + 0.30f * u2, 0.013f + 0.008f * u2, 10, kCable,
              kMatCable);
    }
    // Loose spans strung pole to pole at no particular height: the
    // half-abandoned cables that make the skyline above these streets messy.
    // Their far ends land at a different height, so they cross each other.
    for (int k = 0; k < 7; k++) {
      float fk = (float)k;
      float u0 = fk * 0.41f + 0.07f; u0 -= std::floor(u0);
      float u1 = fk * 0.57f + 0.43f; u1 -= std::floor(u1);
      float u2 = fk * 0.23f + 0.51f; u2 -= std::floor(u2);
      float u3 = fk * 0.89f + 0.31f; u3 -= std::floor(u3);
      float h = 5.55f + 1.95f * u0;
      float h2 = std::min(h + (u1 - 0.5f) * 1.1f, q.height - 0.45f);
      const Vec3 pa = PoleAxisAt(p, h);
      const Vec3 pb = PoleAxisAt(q, h2);
      const Vec3 pbAxis = PoleAxisAt(q, h);
      const Vec3 paAxis = PoleAxisAt(p, h2);
      AddWire(PoleSurfaceToward(p, h, pbAxis), PoleSurfaceToward(q, h2, paAxis),
              0.35f + 0.55f * u2, 0.008f + 0.008f * u3, 12, kCableOld,
              kMatCable);
    }
  }
  AddPylon(48.0f, 140.0f, 26.0f);
  AddPylon(-60.0f, 172.0f, 31.0f);
  std::vector<PoleSpec> lineB;
  for (int i = 0; i < 12; i++) {
    PoleSpec p{8.6f, 6.0f + 15.5f * i, 11.5f, ((i % 2) == 0) || i == 3, i == 1,
               0.09f * ((i * 11) % 3 - 1), 0.07f * ((i * 3) % 3 - 1)};
    if (i == 2 || i == 8) p.model = kPoleWoodModel;
    else if (i == 4 || i == 10) p.model = kPoleSteelModel;
    else if (i == 3) p.model = kPoleHFrameModel;
    p.variant = i * 5 + 3;
    lineB.push_back(p);
  }
  for (const PoleSpec &p : lineB) AddPole(p, true);
  {
    static const int boxes[3] = {1, 5, 9};
    AddWhiteBoxRun(lineB, boxes, 3);
  }
  gLineB = lineB;
  for (int i = 0; i + 1 < (int)lineB.size(); i++) {
    const PoleSpec &p = lineB[i];
    const PoleSpec &q = lineB[i + 1];
    for (int i = 0; i < 4; i++)
      AddWire(ArmInsulatorTop(p, i), ArmInsulatorTop(q, i), 0.30f,
              0.030f, 12, kCableOld, kMatCable);
    AddWire(PoleTopInsulatorTop(p), PoleTopInsulatorTop(q), 0.40f, 0.035f, 12,
            kCableOld, kMatCable);
    for (int i = 0; i < 4; i++)
      AddWire(Arm2InsulatorTop(p, i), Arm2InsulatorTop(q, i), 0.36f,
              0.028f, 12, kCableOld, kMatCable);
    for (float reach : kTopSpools)
      AddWire(TopBracketInsulatorTop(p, reach), TopBracketInsulatorTop(q, reach),
              0.28f, 0.022f, 12, kCableOld, kMatCable);
  }
  for (int i = 0; i < 4; i++) {
    const PoleSpec &p = lineB[i];
    const PoleSpec &q = lineA[i + 1];
    AddWire(ArmInsulatorTop(p, 2), ArmInsulatorTop(q, 2),
            0.32f, 0.028f, 16, kCable, kMatCable);
  }
  // a few more level spans thrown across the street between the two lines
  for (int i = 0; i < 5; i++) {
    const PoleSpec &p = lineB[i];
    const PoleSpec &q = lineA[(i * 3 + 2) % lineA.size()];
    for (int i = 0; i < 4; i++)
      AddWire(Arm2InsulatorTop(p, i), Arm2InsulatorTop(q, i), 0.34f,
              0.017f, 16, kCableOld, kMatCable);
  }
  AddTangleSpans(lineB, lineA, 0x73u);
  AddTangleSpans(lineA, lineB, 0x51u);

  // ---- the horizontal web above the corridor. Spans strung straight across,
  // bay after bay, at every height the two lines actually carry: the wires
  // running away from the eye converge, and it is these cross runs that make
  // the sky above a street read as wired rather than as two rows of masts.
  {
    auto nearestOnB = [&lineB](float z) {
      const PoleSpec *best = &lineB[0];
      for (const PoleSpec &p : lineB)
        if (std::fabs(p.z - z) < std::fabs(best->z - z)) best = &p;
      return best;
    };
    for (int i = 0; i + 1 < (int)lineA.size(); i++) {
      const PoleSpec &a = lineA[i];
      const PoleSpec &b = *nearestOnB(a.z);
      const float topH = std::min(a.height, b.height) - 0.45f;
      for (int k = 0; k < 9; k++) {
        const float u = (float)k / 9.0f;
        float h = 4.15f + 4.6f * u + 0.16f * std::sin((float)i * 1.9f + u * 6.0f);
        h = std::min(h, topH);
        const Vec3 pa = PoleAxisAt(a, h);
        const Vec3 pb = PoleAxisAt(b, h);
        Vec3 p = PoleSurfaceToward(a, h, pb);
        Vec3 q = PoleSurfaceToward(b, h, pa);
        // A little scatter keeps the runs off each other, but it has to stay
        // well inside the shaft radius or the end pulls away from the pole.
        p.z += 0.025f * (float)((k + i) % 5) - 0.05f;
        q.z -= 0.025f * (float)((k * 2 + i) % 5) - 0.05f;
        AddWire(p, q, 0.09f + 0.05f * (float)(k % 3),
                0.008f + 0.006f * (float)((k + i) % 3), 12,
                (k % 3 == 0) ? kCable : kCableOld, kMatCable);
      }
      // a fat static wire right across the tops, every other bay
      if ((i % 2) == 0) {
        AddWire(PoleTopInsulatorTop(a), PoleTopInsulatorTop(b), 0.06f, 0.026f, 16,
                kCableOld, kMatCable);
        AddWire(TopBracketInsulatorTop(a, kTopSpools[1]),
                TopBracketInsulatorTop(b, kTopSpools[1]), 0.05f, 0.021f, 16,
                kCable, kMatCable);
      }
      // Diagonals across the street: each one lands on a different bay on the
      // far line and at its own height, so the cross runs cross each other at
      // odd angles instead of forming a neat ladder.
      for (int k = 0; k < 4; k++) {
        unsigned int hs = (unsigned int)(i * 59 + k * 23) + 13u;
        int bj = (int)i - 2 + (int)(Hash01(hs) * 6.0f);
        bj = ((bj % (int)lineB.size()) + (int)lineB.size()) % (int)lineB.size();
        const PoleSpec &b2 = lineB[bj];
        float h1 = 3.4f + 5.2f * Hash01(hs * 7u + 1u);
        float h2 = 3.4f + 5.2f * Hash01(hs * 13u + 5u);
        h1 = std::min(h1, a.height - 0.55f);
        h2 = std::min(h2, b2.height - 0.55f);
        const Vec3 p1 = PoleSurfaceToward(a, h1, PoleAxisAt(b2, h1));
        const Vec3 q1 = PoleSurfaceToward(b2, h2, PoleAxisAt(a, h2));
        AddWire(p1, q1, 0.30f + 0.55f * Hash01(hs * 3u + 7u),
                0.006f + 0.006f * Hash01(hs * 5u + 3u), 16,
                (k % 4 == 0) ? kCable : kCableOld, kMatCable);
      }
    }
  }

  for (int i = 0; i < 8; i++) {
    float z = -4.0f + 19.0f * i + 3.0f * ((i * 7) % 3);
    float d = 5.2f + 1.2f * ((i * 5) % 3);
    float w = 4.6f + 1.4f * ((i * 3) % 3);
    // Keep the whole house behind the left property line: the fence walls sit
    // at x = -10.2 and x = -9.0, so a house whose street face reached past
    // them poked through the wall and read as a see-through fence panel.
    if (ClearOfCrossRoad(z, d))
      AddHouse(-10.9f - w * 0.5f - 2.0f * (i % 3), z, w, d,
               3.2f + 0.9f * ((i * 7) % 3), 1.0f);
  }
  for (int i = 0; i < 6; i++) {
    float z = 8.0f + 21.0f * i + 2.5f * ((i * 5) % 3);
    float d = 5.4f + 1.1f * ((i * 7) % 3);
    float w = 4.8f + 1.5f * ((i * 3) % 3);
    // Same on the right: the fence sits at x = 13.0, so the street face has to
    // stay at or past x = 14.9 or the front wall grows out through the fence.
    if (ClearOfCrossRoad(z, d))
      AddHouse(14.9f + w * 0.5f + 2.0f * (i % 3), z, w, d,
               3.1f + 1.0f * ((i * 5) % 3), -1.0f);
  }
  // After the corridor's houses, so the crossing street knows which lots are
  // already taken.
  BuildCrossStreet(lineA, lineB);
  // The corridor's property lines run straight through the second street's
  // carriageway. Break each one only where the side road's asphalt crosses it,
  // so the walls still line both streets but the junction runs open kerb to
  // kerb instead of carrying a fence across the road.
  const float crossMouth = kRoadHalf + 0.55f;
  AddPropertyLine(-9.0f, -14.0f, kCrossZ - crossMouth, -1.0f);
  AddPropertyLine(-9.0f, kCrossZ + crossMouth, 168.0f, -1.0f);
  AddPropertyLine(13.0f, -8.0f, kCrossZ - crossMouth, 1.0f);
  AddPropertyLine(13.0f, kCrossZ + crossMouth, 176.0f, 1.0f);
  AddVendingMachine(-7.4f, 30.0f, 1.0f);
  AddVendingMachine(11.6f, 96.0f, -1.0f);
  // Wheelie bins beside the walls, on their own pads.
  AddWheelieBin(-8.2f, 33.0f, {0.090f, 0.130f, 0.100f}, 0x811u, false);
  AddWheelieBin(-8.3f, 33.9f, {0.120f, 0.120f, 0.130f}, 0x812u, true);
  AddWheelieBin(12.2f, 92.6f, {0.150f, 0.130f, 0.085f}, 0x813u, false);
  AddWheelieBin(12.1f, 91.6f, {0.090f, 0.130f, 0.100f}, 0x814u, true);
  AddWheelieBin(-8.2f, 101.0f, {0.095f, 0.125f, 0.105f}, 0x815u, false);
  AddWheelieBin(12.2f, 42.0f, {0.120f, 0.120f, 0.130f}, 0x816u, true);
  AddGardenTrees();
  AddTreeline();
  for (int i = 0; i + 1 < (int)lineA.size(); i++) {
    const PoleSpec &p = lineA[i];
    const PoleSpec &q = lineA[i + 1];
    AddTelecomBundle(TelecomBracketTop(p, 0.28f), TelecomBracketTop(q, 0.28f),
                     i * 2 + 1, 0.027f, 12, kCable);
    AddTelecomBundle(TelecomBracketTop(p, -0.84f), TelecomBracketTop(q, -0.84f),
                     i * 2 + 2, 0.027f, 12, kCable);
    if ((i % 2) == 0)
      AddTelecomBundle(TelecomBracketTop(p, 0.62f), TelecomBracketTop(q, 0.62f),
                       i * 2 + 13, 0.024f, 12, kCableOld);
  }
  for (int i = 0; i + 1 < (int)lineB.size(); i++) {
    const PoleSpec &p = lineB[i];
    const PoleSpec &q = lineB[i + 1];
    AddTelecomBundle(TelecomBracketTop(p, -0.40f), TelecomBracketTop(q, -0.40f),
                     i * 3 + 40, 0.024f, 10, kCableOld);
    // the far line carries its own fat comms bundle
    for (int k = 0; k < 12; k++) {
      float fk = (float)k;
      float u0 = fk * 0.37f + 0.13f; u0 -= std::floor(u0);
      float u1 = fk * 0.61f + 0.29f; u1 -= std::floor(u1);
      float u2 = fk * 0.31f; u2 -= std::floor(u2);
      AddWire(TelecomBracketTop(p, (u0 * 2.0f - 1.0f) * 0.96f),
              TelecomBracketTop(q, (u1 * 2.0f - 1.0f) * 0.96f), 0.0f,
              0.018f + 0.008f * u2, 10, kCableOld, kMatCable);
    }
  }
  for (int i = 0; i < 5; i++) {
    const PoleSpec &p = lineB[i];
    const PoleSpec &q = lineA[i + 1];
    AddTelecomBundle(TelecomBracketTop(p, -0.25f), TelecomBracketTop(q, -0.25f),
                     i * 5 + 77, 0.022f, 14, kCable);
  }
  for (int side = 0; side < 2; side++) {
    const PoleSpec &p = lineA[side == 0 ? 3 : 9];
    int best = -1;
    float bestD = 1e9f;
    for (size_t k = 0; k < gDropAnchors.size(); k++) {
      const Vec3 &q = gDropAnchors[k];
      float d = std::sqrt((q.x - p.x) * (q.x - p.x) + (q.z - p.z) * (q.z - p.z));
      if (d < bestD && d > 3.0f) { bestD = d; best = (int)k; }
    }
    if (best >= 0) {
      const Vec3 &a = gDropAnchors[best];
      AddWire(PoleAxisAt(p, 5.4f), a, 0.55f, 0.024f, 12, kCableOld, kMatCable);
      AddWire(ArmInsulatorTop(p, 2), a, 0.48f, 0.024f, 12,
              kCableOld, kMatCable);
    }
    Vec3 ja = PoleAxisAt(p, 3.05f);
    float jr = TrunkRadius(p, 3.05f);
    AddBox({ja.x - jr - 0.06f, 3.10f, ja.z}, {0.16f, 0.10f, 0.12f}, kMetal,
           kMatMetal);
    Vec3 stubEnd{ja.x - jr - 0.10f, 2.45f, ja.z};
    AddCylinder({ja.x - jr, 3.05f, ja.z}, stubEnd, 0.09f, 0.09f, 8, kMetal,
                kMatMetal);
    AddCylinder(stubEnd, {stubEnd.x - 0.04f, 2.30f, stubEnd.z}, 0.075f, 0.105f,
                8, kMetal, kMatMetal); 
    if (best >= 0) {
      AddWire({stubEnd.x - 0.04f, 2.24f, stubEnd.z}, gDropAnchors[best], 0.42f,
              0.019f, 8, kCableOld, kMatCable);
    } else {
      AddWire({stubEnd.x - 0.04f, 2.24f, stubEnd.z},
              {ja.x - jr - 0.02f, 2.86f, ja.z}, 0.16f, 0.019f, 8, kCableOld,
              kMatCable);
    }
  }
  // Service drops from every pole that has a house within reach: one lead
  // and its clevis, so the poles are tied into the roofs the way they are on
  // a real street rather than only at the two hand-picked poles above.
  for (const std::vector<PoleSpec> *line : {&lineA, &lineB}) {
    for (const PoleSpec &p : *line) {
      int best = -1;
      float bestD = 1e9f;
      for (size_t k = 0; k < gDropAnchors.size(); k++) {
        const Vec3 &q = gDropAnchors[k];
        float d = std::sqrt((q.x - p.x) * (q.x - p.x) +
                            (q.z - p.z) * (q.z - p.z));
        if (d > 4.0f && d < bestD) { bestD = d; best = (int)k; }
      }
      if (best < 0 || bestD > 20.0f) continue;
      Vec3 from = PoleAxisAt(p, 5.35f);
      from.x += PoleRoadSide(p) * 0.12f;
      AddCylinder({from.x, from.y - 0.07f, from.z},
                  {from.x, from.y + 0.07f, from.z}, 0.026f, 0.026f, 6, kMetal,
                  kMatMetal);
      AddWire(from, gDropAnchors[best], 0.52f, 0.017f, 14, kCableOld,
              kMatCable);
    }
  }
  {
    Vec3 n{0, 1, 0};
    const float z0 = -200.0f, z1 = 520.0f;
    Vec3 road{0.085f, 0.086f, 0.092f};
    Vec3 edge{0.420f, 0.410f, 0.390f};
    Vec3 paint{0.800f, 0.804f, 0.780f};   // white thermoplastic, not bone
    // Extend the deck 0.05 m into the verge on each side so it buries the
    // hairline crack that adjacent meshes leave at their shared edge.
    unsigned int s = (unsigned int)gVerts.size();
    PushVert({kRoadX - kRoadHalf - 0.05f, kRoadY, z0}, n, road, kMatRoad);
    PushVert({kRoadX + kRoadHalf + 0.05f, kRoadY, z0}, n, road, kMatRoad);
    PushVert({kRoadX + kRoadHalf + 0.05f, kRoadY, z1}, n, road, kMatRoad);
    PushVert({kRoadX - kRoadHalf - 0.05f, kRoadY, z1}, n, road, kMatRoad);
    gIdx.push_back(s); gIdx.push_back(s + 1); gIdx.push_back(s + 2);
    gIdx.push_back(s); gIdx.push_back(s + 2); gIdx.push_back(s + 3);
    for (int e = 0; e < 2; e++) {
      // The road deck reaches 0.05 m into the verge; the footway strip starts
      // at that edge and breaks at the side street so the junction is all road.
      float xs = e ? kRoadX + kRoadHalf + 0.05f : kRoadX - kRoadHalf - 0.05f;
      float xe = e ? xs + 0.95f : xs - 0.95f;
      for (int seg = 0; seg < 2; seg++) {
        float a = seg ? kCrossZ + kRoadHalf : z0;
        float b = seg ? z1 : kCrossZ - kRoadHalf;
        unsigned int es = (unsigned int)gVerts.size();
        PushVert({xs, kRoadY, a}, n, edge, kMatPaving);
        PushVert({xe, kRoadY, a}, n, edge, kMatPaving);
        PushVert({xe, kRoadY, b}, n, edge, kMatPaving);
        PushVert({xs, kRoadY, b}, n, edge, kMatPaving);
        gIdx.push_back(es); gIdx.push_back(es + 1); gIdx.push_back(es + 2);
        gIdx.push_back(es); gIdx.push_back(es + 2); gIdx.push_back(es + 3);
      }
    }
    // Kerbs stop at the cross street and pick up again on its far side, so
    // the junction has an open mouth instead of a kerb running through it.
    const float kGate = 5.6f;
    for (int e = 0; e < 2; e++) {
      float sgn = e ? 1.0f : -1.0f;
      float xc = (e ? kRoadX + kRoadHalf : kRoadX - kRoadHalf) + sgn * 0.16f;
      for (int seg = 0; seg < 2; seg++) {
        float a = seg ? kCrossZ + kGate : z0;
        float b = seg ? z1 : kCrossZ - kGate;
        AddBox({xc, kKerbTopY * 0.5f, (a + b) * 0.5f},
               {0.16f, kKerbTopY * 0.5f, (b - a) * 0.5f},
               {0.400f, 0.392f, 0.375f}, kMatKerb);
      }
    }
    // Cast-iron manhole covers down the crown of the road, set flush with the
    // asphalt, each with a darker recessed centre so the rim catches the sun.
    for (int i = 0; i < 11; i++) {
      float mz = 14.0f + 34.0f * (float)i + 2.4f * (float)((i * 7) % 3);
      float mx = kRoadX + 1.35f * (float)((i * 5) % 3 - 1) * 0.5f;
      AddCylinder({mx, kRoadY + 0.001f, mz}, {mx, kRoadY + 0.004f, mz}, 0.345f,
                  0.345f, 18, {0.105f, 0.100f, 0.096f}, kMatMetal);
      AddCylinder({mx, kRoadY + 0.004f, mz}, {mx, kRoadY + 0.006f, mz}, 0.300f,
                  0.300f, 18, {0.080f, 0.076f, 0.073f}, kMatMetal);
      for (int b = 0; b < 6; b++) {
        float ba = (float)b * 0.5236f;
        AddBox({mx + std::cos(ba) * 0.18f, kRoadY + 0.008f,
                mz + std::sin(ba) * 0.18f},
               {0.075f, 0.004f, 0.012f}, {0.115f, 0.110f, 0.104f}, kMatMetal);
      }
    }
    // Storm drains at the gutter, with a couple of bars proud of the frame.
    for (int i = 0; i < 14; i++) {
      float dz = 3.0f + 27.0f * (float)i + 1.7f * (float)((i * 5) % 3);
      if (std::fabs(dz - kCrossZ) < kGate) continue;
      for (int e = 0; e < 2; e++) {
        float dx = e ? kRoadX + kRoadHalf - 0.34f : kRoadX - kRoadHalf + 0.34f;
        AddBox({dx, kRoadY + 0.012f, dz}, {0.22f, 0.014f, 0.40f},
               {0.120f, 0.116f, 0.110f}, kMatMetal);
        for (int b = -2; b <= 2; b++)
          AddBox({dx, kRoadY + 0.024f, dz + 0.15f * (float)b},
                 {0.20f, 0.008f, 0.024f}, {0.075f, 0.072f, 0.068f}, kMatMetal);
      }
    }
    // Weeds pushing up through the gutter line: the verge is never mown in
    // these corridors, and a hard clean kerb reads as a render.
    {
      unsigned int seed = 2166136261u;
      for (float wz = -12.0f; wz < 396.0f; wz += 3.2f) {
        for (int e = 0; e < 2; e++) {
          seed = seed * 1664525u + 1013904223u;
          float r1 = (float)((seed >> 8) & 1023u) / 1023.0f;
          float wx = (e ? kRoadX + kRoadHalf : kRoadX - kRoadHalf)
                     + (e ? 1.0f : -1.0f) * (0.50f + 0.55f * r1);
          if (r1 < 0.30f) continue;
          if (std::fabs(wz - kCrossZ) < 6.2f) continue;
          AddWeedTuft(wx, wz + 0.6f * (r1 - 0.5f), seed);
        }
      }
    }
    for (float z = -60.0f; z < 400.0f; z += 8.0f) {
      if (z + 3.0f > kCrossZ - kRoadHalf - 0.2f && z < kCrossZ + kRoadHalf + 0.2f)
        continue;
      unsigned int ds = (unsigned int)gVerts.size();
      PushVert({kRoadX - 0.09f, kPaintY, z}, n, paint, kMatLine);
      PushVert({kRoadX + 0.09f, kPaintY, z}, n, paint, kMatLine);
      PushVert({kRoadX + 0.09f, kPaintY, z + 3.0f}, n, paint, kMatLine);
      PushVert({kRoadX - 0.09f, kPaintY, z + 3.0f}, n, paint, kMatLine);
      gIdx.push_back(ds); gIdx.push_back(ds + 1); gIdx.push_back(ds + 2);
      gIdx.push_back(ds); gIdx.push_back(ds + 2); gIdx.push_back(ds + 3);
    }
    for (int e = 0; e < 2; e++) {
      float xl = e ? kRoadX + kRoadHalf - 0.40f : kRoadX - kRoadHalf + 0.26f;
      for (int seg = 0; seg < 2; seg++) {
        float a = seg ? kCrossZ + 5.6f : z0;
        float b = seg ? z1 : kCrossZ - 5.6f;
        unsigned int es = (unsigned int)gVerts.size();
        PushVert({xl, kPaintY, a}, n, paint, kMatLine);
        PushVert({xl + 0.14f, kPaintY, a}, n, paint, kMatLine);
        PushVert({xl + 0.14f, kPaintY, b}, n, paint, kMatLine);
        PushVert({xl, kPaintY, b}, n, paint, kMatLine);
        gIdx.push_back(es); gIdx.push_back(es + 1); gIdx.push_back(es + 2);
        gIdx.push_back(es); gIdx.push_back(es + 2); gIdx.push_back(es + 3);
      }
    }
  }

  glGenVertexArrays(1, &gObjVao);
  glGenBuffers(1, &gObjVbo);
  glGenBuffers(1, &gObjIbo);
  glBindVertexArray(gObjVao);
  glBindBuffer(GL_ARRAY_BUFFER, gObjVbo);
  glBufferData(GL_ARRAY_BUFFER, gVerts.size() * sizeof(ObjVertex), gVerts.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gObjIbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, gIdx.size() * sizeof(unsigned int), gIdx.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(6 * sizeof(float)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(9 * sizeof(float)));
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(10 * sizeof(float)));
  glBindVertexArray(0);
  gObjIndexCount = (int)gIdx.size();
  gCasterIdx.clear();
  gCasterIdx.reserve(gIdx.size());
  for (size_t i = 0; i + 2 < gIdx.size(); i += 3) {
    bool flatReceiver = true;
    for (int k = 0; k < 3; k++) {
      const ObjVertex &v = gVerts[gIdx[i + (size_t)k]];
      if (std::fabs(v.y) > 0.06f || std::fabs(v.ny) < 0.9f) {
        flatReceiver = false;
        break;
      }
    }
    if (flatReceiver) continue;
    gCasterIdx.push_back(gIdx[i]);
    gCasterIdx.push_back(gIdx[i + 1]);
    gCasterIdx.push_back(gIdx[i + 2]);
  }
  gShadowIndexCount = (int)gCasterIdx.size();

  glGenVertexArrays(1, &gShadowVao);
  glGenBuffers(1, &gShadowIbo);
  glBindVertexArray(gShadowVao);
  glBindBuffer(GL_ARRAY_BUFFER, gObjVbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gShadowIbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, gCasterIdx.size() * sizeof(unsigned int),
               gCasterIdx.data(), GL_STATIC_DRAW);
  for (int a = 0; a < 5; a++) glEnableVertexAttribArray((GLuint)a);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)0);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(3 * sizeof(float)));
  glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(6 * sizeof(float)));
  glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(9 * sizeof(float)));
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, sizeof(ObjVertex), (void *)(10 * sizeof(float)));
  glBindVertexArray(0);
}

// ------------------------------------------------------------------- sky mesh
static const int kDomeRings = 24, kDomeSeg = 32, kDomeRadius = 400;
static void BuildSkyMesh() {
  std::vector<float> verts;
  std::vector<unsigned int> idx;
  for (int r = 0; r <= kDomeRings; r++) {
    float phi = (float)r / kDomeRings * 3.14159265f;
    float cy = std::cos(phi), cr = std::sin(phi);
    for (int s = 0; s <= kDomeSeg; s++) {
      float th = (float)s / kDomeSeg * 3.14159265f * 2.0f;
      float x = cr * std::cos(th), y = cy, z = cr * std::sin(th);
      verts.push_back(x); verts.push_back(y); verts.push_back(z);
    }
  }
  for (int r = 0; r < kDomeRings; r++)
    for (int s = 0; s < kDomeSeg; s++) {
      unsigned int i0 = (unsigned int)(r * (kDomeSeg + 1) + s);
      unsigned int i1 = i0 + (unsigned int)(kDomeSeg + 1);
      idx.push_back(i0); idx.push_back(i0 + 1); idx.push_back(i1);
      idx.push_back(i0 + 1); idx.push_back(i1 + 1); idx.push_back(i1);
    }
  gSkyIndexCount = (int)idx.size();
  glGenVertexArrays(1, &gSkyVao);
  glGenBuffers(1, &gSkyVbo);
  glGenBuffers(1, &gSkyIbo);
  glBindVertexArray(gSkyVao);
  glBindBuffer(GL_ARRAY_BUFFER, gSkyVbo);
  glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gSkyIbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
  glBindVertexArray(0);
}

static GLuint gHudVao = 0, gHudVbo = 0, gHudEbo = 0, gHudInstVbo = 0;
static size_t gHudInstCapacity = 0;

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

static void RenderHUD() {
  char line1[128];
  std::snprintf(line1, sizeof(line1), "FPS: %d   Scene 3   Release 1 v0.9", gFps);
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
  gSimTime = 0.0;
  gResultsShown = false;
  gFusedDone = false;
  gFps = 0;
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
  glClearColor(0.09f, 0.045f, 0.02f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  char big[96], timeLine[128], hint[96];
  char frameLine[160], gpuLine[128];
  std::snprintf(big, sizeof(big), "SCORE : %.0f", gResultsScore);
  std::snprintf(timeLine, sizeof(timeLine), "Time : %.1fs   Average FPS : %.1f",
                gResultsElapsed, gResultsFps);
  std::snprintf(hint, sizeof(hint), "Scene 3 score");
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

// -------------------------------------------------------------- render passes
static Mat4 gProj;

static void DrawSky(const Mat4 &view, const Vec3 &eye, double timeSec) {
  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glUseProgram(gSkyProg.handle);
  glBindVertexArray(gSkyVao);
  glUniformMatrix4fv(gSkyProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  Mat4 m;
  Mat4Identity(m);
  m[0] = kDomeRadius; m[5] = kDomeRadius; m[10] = kDomeRadius;
  m[12] = eye.x; m[13] = eye.y; m[14] = eye.z;
  glUniformMatrix4fv(gSkyProg.loc("uModel"), 1, GL_FALSE, m.data());
  glUniform3f(gSkyProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  Vec3 sd = SunDir();
  glUniform3f(gSkyProg.loc("uSunDir"), sd.x, sd.y, sd.z);
  glUniform1f(gSkyProg.loc("uTime"), (float)timeSec);
  glUniform1f(gSkyProg.loc("uHdrOut"), gPost.ready ? 1.0f : 0.0f);
  glDrawElementsInstanced(GL_TRIANGLES, gSkyIndexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glDepthMask(GL_TRUE);
  glEnable(GL_DEPTH_TEST);
}

static void DrawGrid(const Mat4 &view, const Vec3 &eye, double timeSec) {
  (void)timeSec;
  Mat4 vp;
  Mat4Multiply(vp, gProj, view);
  Mat4 model;
  Mat4Identity(model);
  glUseProgram(gObjProg.handle);
  glBindVertexArray(gObjVao);
  glDisable(GL_CULL_FACE);
  glUniformMatrix4fv(gObjProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
  glUniformMatrix4fv(gObjProg.loc("uModel"), 1, GL_FALSE, model.data());
  glUniform3f(gObjProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  Vec3 sd = SunDir();
  glUniform3f(gObjProg.loc("uSunDir"), sd.x, sd.y, sd.z);
  glUniform1f(gObjProg.loc("uTime"), (float)timeSec);
  glUniform1f(gObjProg.loc("uRoadX"), kRoadX);
  glUniform1f(gObjProg.loc("uHdrOut"), gPost.ready ? 1.0f : 0.0f);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyCube);
  glUniform1i(gObjProg.loc("uSkyEnvTex"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glUniform1i(gObjProg.loc("uShadowMap"), 1);
  glActiveTexture(GL_TEXTURE0);
  glUniformMatrix4fv(gObjProg.loc("uLightVP"), 1, GL_FALSE, gLightVP.data());
  glUniform2f(gObjProg.loc("uShadowTexel"), 1.0f / (float)gShadowTexSize,
              1.0f / (float)gShadowTexSize);
  glUniform1f(gObjProg.loc("uShadowBias"), gShadowBias);
  glUniform1f(gObjProg.loc("uShadowNoffset"), 0.02f);
  glUniform1f(gObjProg.loc("uShadowEnabled"), gShadowReady ? 1.0f : 0.0f);
  glUniform1f(gObjProg.loc("uShadowRange"), gShadowFar - gShadowNear);
  glUniform1f(gObjProg.loc("uEnvMaxLod"), 8.0f);
  glDrawElementsInstanced(GL_TRIANGLES, gObjIndexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
}


// ----------------------------------------------------------- sky cubemap
static GLuint LinkSourceProgram(const char *vsSrc, const char *fsSrc,
                                const char *label) {
  GLuint vs = CompileShader(GL_VERTEX_SHADER, vsSrc, label);
  GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fsSrc, label);
  GLuint prog = glCreateProgram();
  glAttachShader(prog, vs);
  glAttachShader(prog, fs);
  glLinkProgram(prog);
  GLint ok = 0;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
    std::fprintf(stderr, "pole scene: %s failed:\n%s\n", label, log);
  }
  glDeleteShader(vs);
  glDeleteShader(fs);
  return prog;
}

static void CreateSkyEnvResources() {
  glGenTextures(1, &gSkyCube);
  glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyCube);
  for (int i = 0; i < 6; i++)
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA16F, kEnvSize,
                 kEnvSize, 0, GL_RGBA, GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

  glGenRenderbuffers(1, &gSkyEnvDepth);
  glBindRenderbuffer(GL_RENDERBUFFER, gSkyEnvDepth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kEnvSize, kEnvSize);
  glGenFramebuffers(1, &gSkyEnvFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, gSkyEnvFbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                            gSkyEnvDepth);
  gSkyEnvReady = true;
  for (int i = 0; i < 6 && gSkyEnvReady; i++) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, gSkyCube, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      gSkyEnvReady = false;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!gSkyEnvReady)
    std::fprintf(stderr, "pole scene: sky cubemap unavailable, reflections fall back to sky\n");
  else
    std::printf("Reflections: %dx%d linear sky cubemap\n", kEnvSize, kEnvSize);
}

// ------------------------------------------------------- sun shadow map
static const char *kShadowVert = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uLightVP;
void main() {
    gl_Position = uLightVP * vec4(aPos, 1.0);
}
)GLSL";

static const char *kShadowFrag = R"GLSL(
#version 330 core
void main() {}
)GLSL";

// Bounding box of the scene's world corners in light space. z is flipped to a
// positive depth because a look-at view looks down its own -z.
static void LightBox(const Mat4 &lightView, float box[6]) {
  float l = 1e30f, r = -1e30f, b = 1e30f, t = -1e30f, n = 1e30f, f = -1e30f;
  for (int i = 0; i < 8; i++) {
    const Vec3 c{(i & 1) ? kShadowMax.x : kShadowMin.x, (i & 2) ? kShadowMax.y : kShadowMin.y,
                 (i & 4) ? kShadowMax.z : kShadowMin.z};
    const float x = lightView[0] * c.x + lightView[4] * c.y + lightView[8] * c.z + lightView[12];
    const float y = lightView[1] * c.x + lightView[5] * c.y + lightView[9] * c.z + lightView[13];
    const float z = lightView[2] * c.x + lightView[6] * c.y + lightView[10] * c.z + lightView[14];
    l = std::min(l, x); r = std::max(r, x);
    b = std::min(b, y); t = std::max(t, y);
    n = std::min(n, -z); f = std::max(f, -z);
  }
  box[0] = l; box[1] = r; box[2] = b; box[3] = t; box[4] = n; box[5] = f;
}

static Mat4 ShadowLightView(const Vec3 &sunDir) {
  const Vec3 center = Vec3Scale(Vec3Add(kShadowMin, kShadowMax), 0.5f);
  const float radius = 0.5f * Vec3Len(Vec3Sub(kShadowMax, kShadowMin)) + 2.0f;
  Mat4 view;
  Mat4LookAt(view, Vec3Add(center, Vec3Scale(Vec3Norm(sunDir), radius)), center,
             {0.0f, 1.0f, 0.0f});
  return view;
}

static void UpdateLightMatrix(const Vec3 &sunDir) {
  const Mat4 lightView = ShadowLightView(sunDir);
  float box[6];
  LightBox(lightView, box);
  // As the sun drops the light-space footprint of the fixed world box grows.
  // Fit the texel to the current footprint so the map always covers the
  // corridor instead of clipping its far end at sunset.
  const float side = std::max(box[1] - box[0], box[3] - box[2]);
  gShadowTexelWorld = std::max(side / (float)gShadowTexSize, 0.005f);
  const float texel = gShadowTexelWorld;
  const float l = std::floor(box[0] / texel) * texel;
  const float b = std::floor(box[2] / texel) * texel;
  const float r = l + (float)gShadowTexSize * texel;
  const float t = b + (float)gShadowTexSize * texel;
  const float zn = box[4] - 2.0f, zf = box[5] + 2.0f;
  gShadowNear = zn;
  gShadowFar = zf;
  Mat4 lightProj;
  Mat4Ortho(lightProj, l, r, b, t, zn, zf);
  Mat4Multiply(gLightVP, lightProj, lightView);
  // One texel of depth, in the [0,1] units the shader compares against.
  gShadowBias = texel / std::max(zf - zn, 1.0f);
}

static void CreateShadowResources(const Vec3 &sunDir) {
  float box[6];
  LightBox(ShadowLightView(sunDir), box);
  const float side = std::max(box[1] - box[0], box[3] - box[2]);
  GLint maxTex = 4096;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
  int size = 1024;
  while ((float)size < side / kShadowTexelTarget && size < 8192 && size * 2 <= maxTex)
    size *= 2;
  gShadowTexSize = std::min(size, (int)maxTex);
  gShadowTexelWorld = std::max(side / (float)gShadowTexSize, 0.005f);

  glGenTextures(1, &gShadowTex);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, gShadowTexSize, gShadowTexSize,
               0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  // Plain depth fetch in the fragment shader: no hardware compare, no mips.
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
  const float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);

  glGenFramebuffers(1, &gShadowFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, gShadowFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, gShadowTex, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  gShadowReady = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!gShadowReady)
    std::fprintf(stderr, "lain scene: shadow map unavailable, falling back to no shadows\n");
  else
    std::printf("Shadows: %dx%d sun map, %.1f cm per texel over %.0f m, %d caster triangles\n",
                gShadowTexSize, gShadowTexSize, gShadowTexelWorld * 100.0f, side,
                gShadowIndexCount / 3);
}

// The map is re-rendered every frame the sun moves: the light direction is
// live now, so the shadows have to follow it as the sun goes down.
static void RenderShadowMap(const Vec3 &sunDir) {
  if (!gShadowReady || !gShadowProg) return;
  // Once the disc is below the horizon there is no direct sun to shadow.
  if (sunDir.y < -0.022f) return;
  // The sun moves slowly between frames, so re-render the map only when its
  // direction has changed enough to matter. A capture or restart time jump
  // moves it by far more than the threshold and refreshes immediately.
  if (gShadowLastSunValid) {
    const float dx = sunDir.x - gShadowLastSun.x;
    const float dy = sunDir.y - gShadowLastSun.y;
    const float dz = sunDir.z - gShadowLastSun.z;
    if (dx * dx + dy * dy + dz * dz < 6.0e-7f) return;
  }
  UpdateLightMatrix(sunDir);
  gShadowLastSun = sunDir;
  gShadowLastSunValid = true;

  // The post pipeline leaves the window's scissor rectangle enabled. The
  // shadow map is not the window, so clear and draw it with scissor off, then
  // put the previous state back.
  const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
  if (scissor) glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, gShadowFbo);
  glViewport(0, 0, gShadowTexSize, gShadowTexSize);
  glClearDepth(1.0);
  glClear(GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glEnable(GL_POLYGON_OFFSET_FILL);
  glPolygonOffset(1.5f, 4.0f);

  glUseProgram(gShadowProg);
  glUniformMatrix4fv(gShadowLightVpLoc, 1, GL_FALSE, gLightVP.data());
  glBindVertexArray(gShadowVao);
  glDrawElementsInstanced(GL_TRIANGLES, gShadowIndexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);

  glDisable(GL_POLYGON_OFFSET_FILL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  if (scissor) glEnable(GL_SCISSOR_TEST);
}

// ------------------------------------------------------- shadow map debug dump
// --dump-shadow-map FILE writes the map the corridor is shaded from, as a 16-bit
// PGM (0 = nearest the sun, 1 = background). It is a fixed grid over a fixed
// world box, so the printed numbers are everything needed to read a texel back
// into the world; the dump is written once, from whichever frame comes first.
static void DumpShadowMap() {
  if (!gDumpShadowPath || !gShadowReady) return;
  static bool dumped = false;
  if (dumped) return;
  dumped = true;

  const size_t n = (size_t)gShadowTexSize * (size_t)gShadowTexSize;
  std::vector<float> depth(n, 1.0f);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depth.data());
  glBindTexture(GL_TEXTURE_2D, 0);

  std::FILE *f = std::fopen(gDumpShadowPath, "wb");
  if (!f) {
    std::fprintf(stderr, "pole scene: cannot write shadow map %s\n", gDumpShadowPath);
    return;
  }
  std::fprintf(f, "P5\n%d %d\n65535\n", gShadowTexSize, gShadowTexSize);
  std::vector<unsigned char> row((size_t)gShadowTexSize * 2);
  float lo = 1.0f, hi = 0.0f;
  size_t covered = 0;
  for (int y = gShadowTexSize - 1; y >= 0; y--) { // PGM rows start at the top
    for (int x = 0; x < gShadowTexSize; x++) {
      float d = depth[(size_t)y * gShadowTexSize + x];
      if (!(d >= 0.0f)) d = 0.0f;
      if (d > 1.0f) d = 1.0f;
      const unsigned int v = (unsigned int)(d * 65535.0f + 0.5f);
      row[(size_t)x * 2] = (unsigned char)((v >> 8) & 0xFFu);
      row[(size_t)x * 2 + 1] = (unsigned char)(v & 0xFFu);
      if (d < 1.0f) {
        covered++;
        lo = std::min(lo, d);
        hi = std::max(hi, d);
      }
    }
    std::fwrite(row.data(), 1, row.size(), f);
  }
  std::fclose(f);

  const Vec3 sun = SunDir();
  std::printf("Shadow map dumped: %s (%dx%d, 16-bit PGM, 0 = nearest the sun, "
              "1 = background, first row is light-space +y)\n",
              gDumpShadowPath, gShadowTexSize, gShadowTexSize);
  std::printf("  sun (%.3f, %.3f, %.3f), %.1f cm per texel over the fixed world box "
              "x[%.0f %.0f] y[%.0f %.0f] z[%.0f %.0f]\n",
              sun.x, sun.y, sun.z, gShadowTexelWorld * 100.0f, kShadowMin.x, kShadowMax.x,
              kShadowMin.y, kShadowMax.y, kShadowMin.z, kShadowMax.z);
  std::printf("  light-space depth %.1f .. %.1f m, %d caster triangles, "
              "%.1f%% of texels hold geometry (depth %.4f .. %.4f)\n",
              gShadowNear, gShadowFar, gShadowIndexCount / 3,
              100.0 * (double)covered / (double)n, lo, hi);
  std::fflush(stdout);
}

static void RenderSkyEnv(const Vec3 &eye, double timeSec) {
  if (!gSkyEnvReady || !gSkyProg.handle) return;
  // The sky and sun change slowly; refresh the cubemap at about 10 Hz.
  if (gSkyEnvLastT > -1e20 && std::fabs(timeSec - gSkyEnvLastT) < 0.10) return;
  gSkyEnvLastT = timeSec;
  static const GLenum faces[6] = {
      GL_TEXTURE_CUBE_MAP_POSITIVE_X, GL_TEXTURE_CUBE_MAP_NEGATIVE_X,
      GL_TEXTURE_CUBE_MAP_POSITIVE_Y, GL_TEXTURE_CUBE_MAP_NEGATIVE_Y,
      GL_TEXTURE_CUBE_MAP_POSITIVE_Z, GL_TEXTURE_CUBE_MAP_NEGATIVE_Z};
  static const Vec3 fwd[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
  static const Vec3 up[6] = {{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};

  Vec3 sd = SunDir();
  Mat4 proj;
  Mat4Perspective(proj, 90.0f, 1.0f, 0.1f, 2000.0f);

  glBindFramebuffer(GL_FRAMEBUFFER, gSkyEnvFbo);
  glViewport(0, 0, kEnvSize, kEnvSize);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glUseProgram(gSkyProg.handle);
  glBindVertexArray(gSkyVao);
  Mat4 model;
  Mat4Identity(model);
  model[0] = kDomeRadius; model[5] = kDomeRadius; model[10] = kDomeRadius;
  model[12] = eye.x; model[13] = eye.y; model[14] = eye.z;
  glUniformMatrix4fv(gSkyProg.loc("uModel"), 1, GL_FALSE, model.data());
  glUniform3f(gSkyProg.loc("uEyePos"), eye.x, eye.y, eye.z);
  glUniform3f(gSkyProg.loc("uSunDir"), sd.x, sd.y, sd.z);
  glUniform1f(gSkyProg.loc("uTime"), (float)timeSec);
  glUniform1f(gSkyProg.loc("uHdrOut"), 1.0f);

  for (int i = 0; i < 6; i++) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, faces[i],
                           gSkyCube, 0);
    Mat4 view;
    Mat4LookAt(view, eye, Vec3Add(eye, fwd[i]), up[i]);
    Mat4 vp;
    Mat4Multiply(vp, proj, view);
    glUniformMatrix4fv(gSkyProg.loc("uViewProj"), 1, GL_FALSE, vp.data());
    glDrawElementsInstanced(GL_TRIANGLES, gSkyIndexCount,
                            GL_UNSIGNED_INT, nullptr, 1);
  }
  glBindTexture(GL_TEXTURE_CUBE_MAP, gSkyCube);
  glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  glEnable(GL_CULL_FACE);
  glEnable(GL_DEPTH_TEST);
}

static void WriteScreenshotPPM(const char *path);

static void RenderScene() {
  // Paused time (menu open, including the focus-loss pause) is removed from
  // the clock, so the scene holds its frame and the run keeps its time.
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

  static double lastFrame = -1.0;
  if (lastFrame < 0.0) lastFrame = now;
  double rawDt = now - lastFrame;
  double dt = rawDt;
  lastFrame = now;
  if (dt > 0.1) dt = 0.1; // clamp hitches
  if (!paused) gSimTime += dt;

  // A screenshot run can name an absolute scene time; jump the clock forward
  // to it, so a capture at e.g. 30 s does not depend on how many frames the
  // host managed to draw before it.
  if (!paused && !gShotTimes.empty() && gNextShot < gShotTimes.size() &&
      gSimTime < (double)gShotTimes[gNextShot]) {
    gSimTime = (double)gShotTimes[gNextShot];
  }

  float t = (float)gSimTime;
  if (gAutoCam) UpdateAutoCamera(t);
  Vec3 eye = gAutoCam ? gCamPos : OrbitCamPos();

  Mat4 view;
  {
    const Vec3 corridorLook{-0.45f, 5.5f, gCamPos.z + 26.0f};
    // At the cross street the shot looks down each arm of the junction before
    // the dolly picks the corridor up again.
    const Vec3 look =
        gAutoCam ? CrossLookPoint(t, eye, corridorLook) : corridorLook;
    Mat4LookAt(view, eye, look, {0, 1, 0});
  }
  float aspect = (float)gWindowWidth / (float)gWindowHeight;
  Mat4Perspective(gProj, 52.0f, aspect, 0.1f, 900.0f);

  // Sun shadows and the material-reflection environment are rendered before
  // the camera target is bound. Neither takes the eye as an input.
  if (!paused) gGpu.Begin(); // paused frames are not part of the GPU average
  RenderShadowMap(SunDir());
  DumpShadowMap();
  RenderSkyEnv(eye, gSimTime);

  const bool hdr = postproc::Begin(gPost, gWindowWidth, gWindowHeight);
  glViewport(0, 0, hdr ? postproc::RenderWidth(gPost) : gWindowWidth,
             hdr ? postproc::RenderHeight(gPost) : gWindowHeight);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  DrawGrid(view, eye, gSimTime);
  DrawSky(view, eye, gSimTime);
  if (hdr) postproc::End(gPost, gPostSettings, t);
  if (!paused) {
    gGpu.End();
    gGpu.Collect();
  }
  if (gWarmRender) {
    // Hidden warm-up frame: the loading card is drawn over it next.
    lastFrame = -1.0;
    glBindVertexArray(0);
    return;
  }
  RenderHUD();
  if (paused) DrawPauseMenu();
  if (benchpause::TakeCapture()) {
    benchpause::SaveCapture("electrobench-capture", gWindowWidth, gWindowHeight);
  }

  if (!paused && gScreenshotPath && gNextShot < gShotTimes.size() &&
      gSimTime >= (double)gShotTimes[gNextShot]) {
    WriteScreenshotPPM(gScreenshotPath);
    gNextShot++;
    if (gNextShot >= gShotTimes.size()) {
      SDL_Quit();
      std::exit(0);
    }
  }

  SDL_GL_SwapWindow(gWindow);

  if (paused) return; // statistics and timers only count running frames

  gFrame++;
  gFrameAccum++;
  gStats.Add(rawDt);
  if (gTimingsVerbose && now - gFpsTimer >= 1.0)
    std::printf("  [timings] scene 3: %d frames in %.2fs, %.2f ms/frame, GPU %.2f ms\n",
                gFrameAccum, now - gFpsTimer,
                1000.0 * (now - gFpsTimer) / (gFrameAccum > 0 ? gFrameAccum : 1),
                gGpu.LastMs());
  if (now - gFpsTimer >= 1.0) {
    double inst = gFrameAccum / (now - gFpsTimer);
    gFps = (int)std::lround(inst);
    gFrameAccum = 0;
    gFpsTimer = now;
    char title[256];
    std::snprintf(title, sizeof(title), "%s - FPS : %d", gName, gFps);
    SDL_SetWindowTitle(gWindow, title);
  }
  if (gShotTimes.empty() && (now - gStartTime) * 1000.0 >= 45000.0) {
    double elapsed = now - gStartTime;
    double fps = (double)gFrame / elapsed;
    double score = fps * fps * 2.0;
    std::printf("Benchmark Results - Time : %.1fs, Average FPS : %.1f, Score : %.0f\n",
                elapsed, fps, score);
    gStats.Print("scene 3");
    if (gGpu.Samples() > 0)
      std::printf("GPU timing (scene 3): average %.2f ms/frame, CPU submit %.2f ms/frame\n",
                  gGpu.AverageMs(),
                  1000.0 / (fps > 0.0 ? fps : 1.0) - gGpu.AverageMs());
    std::fflush(stdout);
    runreport::recordSceneResult(2, score, fps, gStats, gGpu, gWindowWidth,
                                 gWindowHeight);
    if (gStandaloneScene) runreport::finalizeRun("scene3", score);
    gFusedPoleScore = score;
    gFusedPoleFps = fps;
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
  }
  return !gShotTimes.empty();
}

int PoleSceneParseArgs(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--shot-times") && i + 1 < argc) {
      if (!ParseShotTimes(argv[++i])) {
        std::fprintf(stderr, "Bad --shot-times list: %s\n", argv[i]);
        return EXIT_FAILURE;
      }
    } else if (!std::strcmp(argv[i], "--width") && i + 1 < argc) {
      gWindowWidthOverride = std::atoi(argv[++i]);
    } else if (!std::strcmp(argv[i], "--dump-shadow-map") && i + 1 < argc) {
      gDumpShadowPath = argv[++i];
    }
  }
  return EXIT_SUCCESS;
}

void PoleSceneSetScreenshot(const char *path) { gScreenshotPath = path; }
void PoleSceneSetShotTime(float t) {
  if (gShotTimes.empty()) gShotTimes.push_back(t);
}
void PoleSceneSetStandalone(bool standalone) { gStandaloneScene = standalone; }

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

// ------------------------------------------------------------------- setup
static void Setup() {
  gStats.Reset();
  gGpu.Init();
  BuildSkyMesh();
  BuildSceneGeometry();
  BuildFontAtlas();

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

  gSkyProg = LinkProgram(resolveAssetPath("shaders/lain/sky_vert.glsl").c_str(),
                         resolveAssetPath("shaders/lain/sky_frag.glsl").c_str());
  gObjProg = LinkProgram(resolveAssetPath("shaders/lain/object_vert.glsl").c_str(),
                         resolveAssetPath("shaders/lain/object_frag.glsl").c_str());
  gHudProg = LinkProgram(resolveAssetPath("shaders/dusk/hud_vert.glsl").c_str(),
                         resolveAssetPath("shaders/lain/hud_frag.glsl").c_str());

  gShadowProg = LinkSourceProgram(kShadowVert, kShadowFrag, "sun shadow");
  gShadowLightVpLoc = glGetUniformLocation(gShadowProg, "uLightVP");
  CreateShadowResources(SunDir());
  UpdateLightMatrix(SunDir());
  CreateSkyEnvResources();

  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glClearColor(0.60f, 0.30f, 0.10f, 1.0f);

  gPostSettings.exposure = 0.90f;
  gPostSettings.bloom = 0.022f;
  gPostSettings.threshold = 1.60f;
  gPostSettings.knee = 0.60f;
  gPostSettings.aberration = 0.0f;
  gPostSettings.vignette = 0.22f;
  gPostSettings.grain = 0.018f;
  // The flare ghosts were reading as pale sheets of glass over the sky.
  gPostSettings.flare = 0.30f;
  // A street at sunset: focus a few poles down the road so the nearest pole
  // and the far haze both fall off, the way a 35 mm photo of a street does.
  gPostSettings.nearPlane = 0.1f;
  gPostSettings.farPlane = 900.0f;
  gPostSettings.dofFocus = 28.0f;
  gPostSettings.dofStrength = 4.0f;
  gPostSettings.dofFar = 0.30f;
  gPostSettings.lensDirt = 0.45f;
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

int RunPoleScene(bool *gaveUpOut) {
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
  gWindowWidth = winW;
  gWindowHeight = winH;
  bool msaa = true;
  for (int attempt = 0; attempt < 2; attempt++) {
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, msaa ? 1 : 0);
    SDL_GL_SetAttribute(SDL_GL_SAMPLES, msaa ? 4 : 0);
    gWindow = SDL_CreateWindow(gName, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                               winW, winH,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE
                               | BenchCreateFullscreenFlag());
    if (!gWindow) {
      // Some drivers expose no 4x-multisample visual at all, and then the
      // window never comes up rather than the context failing: retry once
      // without MSAA before giving up on the scene.
      if (attempt == 0) {
        std::printf("No multisampled visual (%s) - retrying without MSAA\n",
                    SDL_GetError());
        std::fflush(stdout);
        msaa = false;
        continue;
      }
      std::fprintf(stderr, "Window could not be created! SDL_Error: %s\n", SDL_GetError());
      return EXIT_FAILURE;
    }
    gContext = SDL_GL_CreateContext(gWindow);
    if (gContext) break;
    SDL_DestroyWindow(gWindow);
    gWindow = nullptr;
    msaa = false;
  }
  if (!gContext) {
    std::printf("Lain scene: OpenGL 3.3 core context unavailable — skipping this scene\n");
    std::fflush(stdout);
    SDL_Quit();
    if (gaveUpOut) *gaveUpOut = true;
    return 1;
  }
  BenchApplyDesktopFullscreen(gWindow);
  if (!gWindowedMode) {
    int dw = gWindowWidth, dh = gWindowHeight;
    SDL_GetWindowSize(gWindow, &dw, &dh);
    if (dw > 0 && dh > 0) {
      gWindowWidth = dw;
      gWindowHeight = dh;
    }
  }
  glViewport(0, 0, gWindowWidth, gWindowHeight);
  int samples = 0;
  SDL_GL_GetAttribute(SDL_GL_SAMPLES, &samples);
  std::printf("Antialiasing: %dx MSAA%s\n", samples, samples > 1 ? "" : " (unavailable)");
  std::printf("Display: %s %dx%d | capture with Win+PrtScr, or --screenshot FILE\n",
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
    loadingCard.Draw(gWindowWidth, gWindowHeight, 0.35, 3, 3,
                     "LAIN", 0.95f, 0.78f, 0.46f);
    SDL_GL_SwapWindow(gWindow);
  }

  Setup();

  gStartTime = NowSeconds();
  gFpsTimer = gStartTime;
  gSimTime = 0.0;
  benchpause::ResetAll();

  if (loadingScreen) {
    gWarmRender = true;
    gSimTime = 10.0;
    RenderScene();
    gWarmRender = false;
    glFinish();
    auto onLoadingResize = [](int w, int h) { ChangeSize(w, h); };
    const bool loaded = loading_card::FinishLoading(
        loadingCard, gWindow, gWindowWidth, gWindowHeight, loadingStart,
        3, 3, "LAIN", 0.95f, 0.78f, 0.46f, onLoadingResize);
    loadingCard.Shutdown();
    if (!loaded) {
      SDL_GL_DeleteContext(gContext);
      SDL_DestroyWindow(gWindow);
      SDL_Quit();
      return 2;
    }
    gStartTime = NowSeconds();
    gFpsTimer = gStartTime;
    gSimTime = 0.0;
    gSkyEnvLastT = -1e30;
    gResultsShown = false;
    gFusedDone = false;
    gQuit = false;
    gFrame = 0;
    gFps = 0;
    gFrameAccum = 0;
    gStats.Reset();
    gGpu.lastMs = 0.0;
    gGpu.totalMs = 0.0;
    gGpu.samples = 0;
    gGpu.head = 0;
    gGpu.pending = 0;
    benchpause::ResetAll();
    SDL_SetWindowTitle(gWindow, gName);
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

// ElectroBench -- scene 1: Armory of the Abyss.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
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
#include "../lib/hud_font.hxx" // shared smooth HUD font (also declares the PNG decoder)
#include "../lib/loading_card.hxx"

// ------------------------------------------------------------------ constants
#define NAME "ElectroBench - Scene 1 (Armory of the Abyss)"
#define WIDTH 1366
#define HEIGHT 768
#define BENCH_MILLISECONDS 60000

static const int kShadowSize = 2048;
static const int kGunCount = 264; // 250+ weapons in two counter-rotating helices
static const int kGunsPerStrand = kGunCount / 2;
static const float kPi = 3.14159265358979f;

// Armory of the Abyss layout.
static const int kScannerRings = 5;
static const float kScannerRingY[kScannerRings] = {10.0f, 22.0f, 33.75f, 46.0f, 56.0f};
static const float kScannerRadius = 5.15f;
static const float kShaftRadius = 11.5f;
static const float kShaftHeight = 64.0f;
static const float kWaterLevel = 0.12f;
static const float kHelixTurnRate = 0.22f;   // rad/s, opposite sign per strand
static const float kConveyorSpeed = 0.42f;    // m/s, weapons rise through the gates
static const float kGunYMin = 2.4f;
static const float kGunYSpan = 52.0f;
static const float kGunTurns = 5.0f;          // helix windings per strand
static const float kMacroHeroTime = 46.0f;    // hero crosses the middle gate
static const float kGunScale = 1.65f;         // MP5 model scale, large enough to read from the floor
static const float kGunLength = 0.62f * kGunScale;
static const float kGunCentreY = 0.11f * kGunScale; // mesh centre above its origin
static const float kCollapseStart = 54.2f;   // first weapon lets go of the helix
static const float kCollapseStagger = 2.3f;  // spread of release times
static const float kCollapseGravity = 15.0f; // m/s^2
static const int kRainDrops = 1400;          // falling streaks drawn around the eye

// ------------------------------------------------------------ tiny math utils
struct Vec3 {
  float x, y, z;
};

static inline Vec3 V3(float x, float y, float z) { return {x, y, z}; }
static inline Vec3 V3Add(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 V3Sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline Vec3 V3Scale(const Vec3 &a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float V3Dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 V3Cross(const Vec3 &a, const Vec3 &b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static inline Vec3 V3Norm(const Vec3 &v) {
  float len = std::sqrt(V3Dot(v, v));
  if (len <= 1e-8f) return {0.0f, 0.0f, 0.0f};
  return {v.x / len, v.y / len, v.z / len};
}
static inline Vec3 V3Lerp(const Vec3 &a, const Vec3 &b, float t) {
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

static float SmoothStep01(float u) {
  if (u < 0.0f) u = 0.0f;
  if (u > 1.0f) u = 1.0f;
  return u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
}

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
  float f = 1.0f / std::tan(fovYDeg * kPi / 360.0f);
  m[0] = f / aspect;
  m[5] = f;
  m[10] = (zFar + zNear) / (zNear - zFar);
  m[11] = -1.0f;
  m[14] = (2.0f * zFar * zNear) / (zNear - zFar);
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

static void Mat4LookAt(Mat4 &m, const Vec3 &eye, const Vec3 &center, const Vec3 &up) {
  Vec3 f = V3Norm(V3Sub(center, eye));
  Vec3 s = V3Norm(V3Cross(f, up));
  Vec3 u = V3Cross(s, f);
  Mat4Identity(m);
  m[0] = s.x;   m[4] = s.y;   m[8]  = s.z;
  m[1] = u.x;   m[5] = u.y;   m[9]  = u.z;
  m[2] = -f.x;  m[6] = -f.y;  m[10] = -f.z;
  m[12] = -V3Dot(s, eye);
  m[13] = -V3Dot(u, eye);
  m[14] = V3Dot(f, eye);
}

// Translation * rotation about Y * rotation about X * scale.
static void Mat4Model(Mat4 &m, const Vec3 &pos, float yaw, float roll,
                      const Vec3 &scale) {
  float c = std::cos(yaw), s = std::sin(yaw);
  float cr = std::cos(roll), sr = std::sin(roll);
  Mat4Identity(m);
  m[0] = c * scale.x;
  m[4] = s * sr * scale.y;
  m[8] = -s * cr * scale.z;
  m[12] = pos.x;
  m[1] = 0.0f;
  m[5] = cr * scale.y;
  m[9] = sr * scale.z;
  m[13] = pos.y;
  m[2] = s * scale.x;
  m[6] = -c * sr * scale.y;
  m[10] = c * cr * scale.z;
  m[14] = pos.z;
  m[15] = 1.0f;
}

// ------------------------------------------------------------------- helpers
static char *ReadTextFile(const char *filename) {
  return readAssetTextMalloc(filename);
}

static double NowSeconds() {
  return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

// ------------------------------------------------------------ shader plumbing
struct Program {
  GLuint handle = 0;
  std::vector<std::pair<std::string, GLint>> cache;

  GLint loc(const char *name) {
    for (auto &u : cache)
      if (u.first == name) return u.second;
    GLint l = glGetUniformLocation(handle, name);
    cache.emplace_back(name, l);
    return l;
  }
  void f1(const char *n, float v) { glUniform1f(loc(n), v); }
  void i1(const char *n, int v) { glUniform1i(loc(n), v); }
  void v2(const char *n, float a, float b) { glUniform2f(loc(n), a, b); }
  void v3(const char *n, const Vec3 &v) { glUniform3f(loc(n), v.x, v.y, v.z); }
  void m4(const char *n, const Mat4 &m) { glUniformMatrix4fv(loc(n), 1, GL_FALSE, m.data()); }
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

// ---------------------------------------------------------------- textures
static GLuint LoadPngTexture(const char *path, bool srgb) {
  std::vector<unsigned char> bytes;
  if (!readAssetBinary(path, bytes)) {
    std::fprintf(stderr, "Cannot read texture %s\n", path);
    std::exit(EXIT_FAILURE);
  }
  unsigned char *rgba = nullptr;
  unsigned w = 0, h = 0;
  unsigned err = lodepng_decode_memory(&rgba, &w, &h, bytes.data(), bytes.size(),
                                       LCT_RGBA, 8);
  if (err != 0 || !rgba) {
    std::fprintf(stderr, "Cannot decode texture %s (%u)\n", path, err);
    std::exit(EXIT_FAILURE);
  }
  // These OBJ UVs are authored against the PNG as stored (v = 0 is the top
  // row), so upload the rows in file order. Flipping them mirrored every map
  // vertically and put each atlas island on the wrong part of the gun, which
  // made the texture look pasted on instead of wrapped around the model.
  std::vector<unsigned char> px((size_t)w * h * 4);
  std::memcpy(px.data(), rgba, (size_t)w * h * 4);
  std::free(rgba);

  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, (GLsizei)w,
               (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
#ifdef GL_TEXTURE_MAX_ANISOTROPY_EXT
  if (GLEW_EXT_texture_filter_anisotropic) {
    GLfloat maxAniso = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                    maxAniso < 8.0f ? maxAniso : 8.0f);
  }
#endif
  return tex;
}

// ------------------------------------------------------------------- meshes
struct Mesh {
  GLuint vao = 0, vbo = 0, ebo = 0;
  int vertexCount = 0;
  int indexCount = 0;
};

// Interleaved: position(3), normal(3), tangent(4), uv(2) -- 12 floats.
// The vertices are welded per (position, uv, normal, material) corner, so the
// mesh has to be drawn through the index buffer built alongside them; drawing
// the array in order would connect corners from unrelated triangles.
//
// The MP5 is a multi-material model: five parts, each with its own six maps.
// Triangles are grouped by material into contiguous index ranges, and each
// range is drawn with that part's textures (still instanced over the rings).
struct GunMaterial {
  GLuint base = 0, normal = 0, metal = 0, height = 0, ao = 0, rough = 0;
};

struct GunSubMesh {
  int indexOffset = 0;
  int indexCount = 0;
  int material = 0;
};

struct GunMesh {
  GLuint vao = 0, vbo = 0, ebo = 0;
  int vertexCount = 0;
  int indexCount = 0;
  float length = 0.55f;
  std::vector<GunSubMesh> submeshes;
  std::vector<GunMaterial> materials;
  std::vector<std::string> materialNames;
  // Local-space shift and yaw of each part at full explosion (exploded view).
  std::vector<Vec3> partShift;
  std::vector<float> partYaw;
};

static GunMesh LoadGunMesh(const char *path, float targetLength) {
  std::string content;
  if (!readAssetText(path, content)) {
    std::fprintf(stderr, "Cannot open OBJ %s\n", path);
    std::exit(EXIT_FAILURE);
  }
  std::vector<Vec3> positions;
  std::vector<float> uvs;   // 2 per entry
  std::vector<Vec3> normals;
  struct Tri { int p[3]; int t[3]; int n[3]; int mat; };
  std::vector<Tri> tris;
  std::vector<std::string> materialNames;
  std::map<std::string, int> materialIndex;
  std::string currentMaterial;

  auto materialFor = [&](const std::string &name) {
    auto it = materialIndex.find(name);
    if (it != materialIndex.end()) return it->second;
    int index = (int)materialNames.size();
    materialIndex.emplace(name, index);
    materialNames.push_back(name);
    return index;
  };

  char line[1024];
  // The OBJ comes from disk or the embedded copy; walk it line by line.
  const char *cursor = content.c_str();
  while (*cursor) {
    size_t len = 0;
    while (cursor[len] && cursor[len] != '\n' && len + 1 < sizeof(line)) len++;
    std::memcpy(line, cursor, len);
    line[len] = '\0';
    const char *next = cursor + len;
    while (*next && *next != '\n') next++;
    if (*next == '\n') next++;
    cursor = next;
    if (line[0] == 'v' && line[1] == ' ') {
      float x, y, z;
      if (std::sscanf(line, "v %f %f %f", &x, &y, &z) == 3) positions.push_back(V3(x, y, z));
    } else if (line[0] == 'v' && line[1] == 't') {
      float u, v;
      if (std::sscanf(line, "vt %f %f", &u, &v) == 2) { uvs.push_back(u); uvs.push_back(v); }
    } else if (line[0] == 'v' && line[1] == 'n') {
      float x, y, z;
      if (std::sscanf(line, "vn %f %f %f", &x, &y, &z) == 3) normals.push_back(V3(x, y, z));
    } else if (line[0] == 'u' && std::strncmp(line, "usemtl", 6) == 0) {
      char name[128] = {0};
      std::sscanf(line + 6, " %127[^\r\n]", name);
      currentMaterial = name;
    } else if (line[0] == 'f' && line[1] == ' ') {
      int vi[4] = {0, 0, 0, 0}, ti[4] = {0, 0, 0, 0}, ni[4] = {0, 0, 0, 0};
      int count = 0;
      const char *p = line + 2;
      while (*p && count < 4) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n' || *p == '\r') break;
        int a = 0, b = 0, c = 0;
        int got = std::sscanf(p, "%d/%d/%d", &a, &b, &c);
        if (got == 1) got = std::sscanf(p, "%d//%d", &a, &c);
        if (got == 1) { b = 0; c = 0; }
        vi[count] = a - 1;
        ti[count] = b - 1;
        ni[count] = c - 1;
        count++;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
      }
      // Faces before any usemtl still belong somewhere; give them the first
      // material so the draw loop never sees an unknown index.
      if (materialNames.empty() && currentMaterial.empty()) currentMaterial = "MP5 Part 1";
      const int mat = materialFor(currentMaterial);
      for (int k = 1; k + 1 < count; k++) {
        Tri t;
        t.p[0] = vi[0]; t.p[1] = vi[k]; t.p[2] = vi[k + 1];
        t.t[0] = ti[0]; t.t[1] = ti[k]; t.t[2] = ti[k + 1];
        t.n[0] = ni[0]; t.n[1] = ni[k]; t.n[2] = ni[k + 1];
        t.mat = mat;
        tris.push_back(t);
      }
    }
  }

  if (positions.empty() || tris.empty()) {
    std::fprintf(stderr, "OBJ %s has no usable geometry\n", path);
    std::exit(EXIT_FAILURE);
  }
  Vec3 mn = positions[0], mx = positions[0];
  for (const Vec3 &p : positions) {
    mn.x = std::fmin(mn.x, p.x); mn.y = std::fmin(mn.y, p.y); mn.z = std::fmin(mn.z, p.z);
    mx.x = std::fmax(mx.x, p.x); mx.y = std::fmax(mx.y, p.y); mx.z = std::fmax(mx.z, p.z);
  }
  const float cx = (mn.x + mx.x) * 0.5f;
  const float cz = (mn.z + mx.z) * 0.5f;
  const float scale = targetLength / std::fmax(mx.z - mn.z, 1e-5f);
  // The MP5 is modelled along Z with the muzzle at -Z. Rotate -90 degrees
  // about Y ((-z, y, x)) so the barrel points along +X like the old UZI mesh
  // did, then centre it and sit it on y = 0.
  auto xf = [&](const Vec3 &p) {
    return V3(-(p.z - cz) * scale, (p.y - mn.y) * scale, (p.x - cx) * scale);
  };
  auto xfN = [](const Vec3 &n) { return V3Norm(V3(-n.z, n.y, n.x)); };

  GunMesh mesh;
  mesh.length = targetLength;
  mesh.materialNames = materialNames;
  mesh.materials.resize(materialNames.size());

  // Group by material so each part is one contiguous index range.
  std::stable_sort(tris.begin(), tris.end(),
                   [](const Tri &a, const Tri &b) { return a.mat < b.mat; });

  std::vector<float> out;
  std::vector<unsigned int> indices;
  std::map<std::tuple<int, int, int, int>, int> index;
  std::vector<Vec3> tanAccum;
  std::vector<Vec3> bitAccum;
  int lastMaterial = -1;
  int rangeStart = 0;

  for (const Tri &tri : tris) {
    if (tri.mat != lastMaterial) {
      if (lastMaterial >= 0)
        mesh.submeshes.push_back(
            {rangeStart, (int)indices.size() - rangeStart, lastMaterial});
      lastMaterial = tri.mat;
      rangeStart = (int)indices.size();
    }

    Tri c = tri;
    std::swap(c.p[1], c.p[2]);
    std::swap(c.t[1], c.t[2]);
    std::swap(c.n[1], c.n[2]);

    Vec3 p[3], n[3];
    float uv[3][2];
    for (int i = 0; i < 3; i++) {
      p[i] = xf(positions[c.p[i]]);
      n[i] = (c.n[i] >= 0 && c.n[i] < (int)normals.size()) ? xfN(normals[c.n[i]]) : V3(0, 1, 0);
      uv[i][0] = (c.t[i] >= 0) ? uvs[(size_t)c.t[i] * 2 + 0] : 0.0f;
      uv[i][1] = (c.t[i] >= 0) ? uvs[(size_t)c.t[i] * 2 + 1] : 0.0f;
    }

    Vec3 e1 = V3Sub(p[1], p[0]);
    Vec3 e2 = V3Sub(p[2], p[0]);
    float du1 = uv[1][0] - uv[0][0], dv1 = uv[1][1] - uv[0][1];
    float du2 = uv[2][0] - uv[0][0], dv2 = uv[2][1] - uv[0][1];
    float det = du1 * dv2 - du2 * dv1;
    Vec3 t = V3(1.0f, 0.0f, 0.0f), b = V3(0.0f, 0.0f, 1.0f);
    if (std::fabs(det) > 1e-12f) {
      const float r = 1.0f / det;
      t = V3Scale(V3Sub(V3Scale(e1, dv2), V3Scale(e2, dv1)), r);
      b = V3Scale(V3Sub(V3Scale(e2, du1), V3Scale(e1, du2)), r);
    }

    for (int i = 0; i < 3; i++) {
      // The material is part of the weld key: two parts that share a UV seam
      // must not share vertices, or one of them would inherit the other's
      // texture coordinates.
      auto key = std::make_tuple(c.p[i], c.t[i], c.n[i], c.mat);
      auto it = index.find(key);
      int idx;
      if (it == index.end()) {
        idx = (int)(out.size() / 12);
        index.emplace(key, idx);
        out.push_back(p[i].x); out.push_back(p[i].y); out.push_back(p[i].z);
        out.push_back(n[i].x); out.push_back(n[i].y); out.push_back(n[i].z);
        out.push_back(t.x); out.push_back(t.y); out.push_back(t.z);
        out.push_back(0.0f); // handedness, patched below
        out.push_back(uv[i][0]); out.push_back(uv[i][1]);
        tanAccum.push_back(V3(0, 0, 0));
        bitAccum.push_back(V3(0, 0, 0));
      } else {
        idx = it->second;
      }
      tanAccum[idx] = V3Add(tanAccum[idx], t);
      bitAccum[idx] = V3Add(bitAccum[idx], b);
      indices.push_back((unsigned int)idx);
    }
  }
  if (lastMaterial >= 0)
    mesh.submeshes.push_back({rangeStart, (int)indices.size() - rangeStart, lastMaterial});

  for (size_t i = 0; i < tanAccum.size(); i++) {
    Vec3 n = V3((out[i * 12 + 3]), out[i * 12 + 4], out[i * 12 + 5]);
    Vec3 t = V3Sub(tanAccum[i], V3Scale(n, V3Dot(n, tanAccum[i])));
    t = V3Norm(t);
    if (V3Dot(t, t) < 1e-6f) {
      t = V3Norm(V3Cross(n, V3(0.0f, 1.0f, 0.0f)));
      if (V3Dot(t, t) < 1e-6f) t = V3Norm(V3Cross(n, V3(1.0f, 0.0f, 0.0f)));
    }
    float w = V3Dot(V3Cross(n, t), bitAccum[i]) < 0.0f ? -1.0f : 1.0f;
    out[i * 12 + 6] = t.x;
    out[i * 12 + 7] = t.y;
    out[i * 12 + 8] = t.z;
    out[i * 12 + 9] = w;
  }

  mesh.vertexCount = (int)(out.size() / 12);
  mesh.indexCount = (int)indices.size();
  glGenVertexArrays(1, &mesh.vao);
  glGenBuffers(1, &mesh.vbo);
  glGenBuffers(1, &mesh.ebo);
  glBindVertexArray(mesh.vao);
  glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
  glBufferData(GL_ARRAY_BUFFER, out.size() * sizeof(float), out.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(unsigned int),
               indices.data(), GL_STATIC_DRAW);
  const GLsizei stride = 12 * sizeof(float);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, (void *)(6 * sizeof(float)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, (void *)(10 * sizeof(float)));
  glBindVertexArray(0);
  return mesh;
}

// "MP5 Part 1" -> "Part1", "MP5 Mag" -> "Mag": the texture file stems.
static std::string MaterialStem(const std::string &name) {
  std::string s = name;
  if (s.rfind("MP5 ", 0) == 0) s = s.substr(4);
  std::string out;
  for (char c : s)
    if (c != ' ') out += c;
  return out;
}

// position(3), normal(3), uv(2) -- 8 floats. The triangles are indexed so every
// mesh is drawn through the instanced indexed path.
static Mesh UploadMesh(const std::vector<float> &v) {
  Mesh mesh;
  mesh.vertexCount = (int)(v.size() / 8);
  std::vector<unsigned int> idx((size_t)mesh.vertexCount);
  for (int i = 0; i < mesh.vertexCount; i++) idx[(size_t)i] = (unsigned int)i;
  mesh.indexCount = (int)idx.size();
  glGenVertexArrays(1, &mesh.vao);
  glGenBuffers(1, &mesh.vbo);
  glGenBuffers(1, &mesh.ebo);
  glBindVertexArray(mesh.vao);
  glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
  glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int),
               idx.data(), GL_STATIC_DRAW);
  const GLsizei stride = 8 * sizeof(float);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void *)(6 * sizeof(float)));
  glBindVertexArray(0);
  return mesh;
}

static Mesh BuildDisc(float radius, int rings, int segments) {
  std::vector<float> v;
  for (int r = 0; r < rings; r++) {
    float r0 = radius * (float)r / (float)rings;
    float r1 = radius * (float)(r + 1) / (float)rings;
    for (int s = 0; s < segments; s++) {
      float a0 = 2.0f * kPi * (float)s / (float)segments;
      float a1 = 2.0f * kPi * (float)(s + 1) / (float)segments;
      auto push = [&](float x, float z) {
        v.push_back(x); v.push_back(0.0f); v.push_back(z);
        v.push_back(0.0f); v.push_back(1.0f); v.push_back(0.0f);
        v.push_back(x * 0.5f); v.push_back(z * 0.5f);
      };
      float c0 = std::cos(a0), s0 = std::sin(a0);
      float c1 = std::cos(a1), s1 = std::sin(a1);
      // counter-clockwise seen from above, so the slab faces +Y
      push(r0 * c0, r0 * s0);
      push(r1 * c1, r1 * s1);
      push(r1 * c0, r1 * s0);
      push(r0 * c0, r0 * s0);
      push(r0 * c1, r0 * s1);
      push(r1 * c1, r1 * s1);
    }
  }
  return UploadMesh(v);
}

// Brutalist shaft: a tall concrete cylinder with twelve deep pilasters
// projecting into the shaft and a gallery ledge every eight metres. Both are
// real geometry so the beam light rakes across them at grazing angles.
static float ShaftRadiusAt(float a, float y) {
  float sector = a / (2.0f * kPi) * 12.0f + 0.5f;
  float f = sector - std::floor(sector) - 0.5f;
  float ar = std::fabs(f);
  float t = (ar - 0.10f) / 0.10f;
  t = std::min(std::max(t, 0.0f), 1.0f);
  float pil = 1.0f - t * t * (3.0f - 2.0f * t); // 1 at rib centre, 0 outside
  float inset = 0.85f * pil;
  // Gallery ledges every 8 m: 0.60 m tall lips with a chamfered edge.
  float g = (y - 0.20f) / 8.0f;
  float gy = g - std::floor(g);
  float rise = std::min(std::max(gy / 0.010f, 0.0f), 1.0f);
  float fall = 1.0f - std::min(std::max((gy - 0.072f) / 0.012f, 0.0f), 1.0f);
  rise = rise * rise * (3.0f - 2.0f * rise);
  fall = fall * fall * (3.0f - 2.0f * fall);
  float ledge = rise * fall;
  inset += 0.50f * ledge * (0.35f + 0.65f * pil);
  return kShaftRadius - inset;
}

static Vec3 ShaftPoint(float a, float y) {
  float r = ShaftRadiusAt(a, y);
  return V3(std::cos(a) * r, y, std::sin(a) * r);
}

static Mesh BuildShaftWall(float height, int segments, int tiers) {
  std::vector<float> v;
  const float eps = 0.004f;
  auto push = [&](float a, float y) {
    Vec3 p = ShaftPoint(a, y);
    Vec3 pa = V3Sub(ShaftPoint(a + eps, y), ShaftPoint(a - eps, y));
    Vec3 py = V3Sub(ShaftPoint(a, y + eps), ShaftPoint(a, y - eps));
    Vec3 n = V3Norm(V3Cross(pa, py)); // inward
    v.push_back(p.x); v.push_back(p.y); v.push_back(p.z);
    v.push_back(n.x); v.push_back(n.y); v.push_back(n.z);
    v.push_back(a / (2.0f * kPi)); v.push_back(y / 8.0f);
  };
  for (int t = 0; t < tiers; t++) {
    float y0 = height * (float)t / (float)tiers;
    float y1 = height * (float)(t + 1) / (float)tiers;
    for (int s = 0; s < segments; s++) {
      float a0 = 2.0f * kPi * (float)s / (float)segments;
      float a1 = 2.0f * kPi * (float)(s + 1) / (float)segments;
      push(a0, y0); push(a0, y1); push(a1, y1);
      push(a0, y0); push(a1, y1); push(a1, y0);
    }
  }
  return UploadMesh(v);
}

// Unit emitter band for the scanner rings: radius 1, y = -1..1, outward
// normals, u around the ring and v across the band.
static Mesh BuildRingBand(int segments) {
  std::vector<float> v;
  for (int s = 0; s < segments; s++) {
    float a0 = 2.0f * kPi * (float)s / (float)segments;
    float a1 = 2.0f * kPi * (float)(s + 1) / (float)segments;
    float u0 = (float)s / (float)segments;
    float u1 = (float)(s + 1) / (float)segments;
    auto push = [&](float a, float y, float u) {
      float c = std::cos(a), si = std::sin(a);
      v.push_back(c); v.push_back(y); v.push_back(si);
      v.push_back(c); v.push_back(0.0f); v.push_back(si);
      v.push_back(u); v.push_back(y * 0.5f + 0.5f);
    };
    push(a0, -1.0f, u0); push(a1, -1.0f, u1); push(a1, 1.0f, u1);
    push(a0, -1.0f, u0); push(a1, 1.0f, u1); push(a0, 1.0f, u0);
  }
  return UploadMesh(v);
}

// Unit open cylinder (radius 1, y = 0..1, outward normals) used for the
// central beam core and its additive halo. u around, v up.
static Mesh BuildBeamCylinder(int segments) {
  std::vector<float> v;
  for (int s = 0; s < segments; s++) {
    float a0 = 2.0f * kPi * (float)s / (float)segments;
    float a1 = 2.0f * kPi * (float)(s + 1) / (float)segments;
    float u0 = (float)s / (float)segments;
    float u1 = (float)(s + 1) / (float)segments;
    auto push = [&](float a, float y, float u) {
      float c = std::cos(a), si = std::sin(a);
      v.push_back(c); v.push_back(y); v.push_back(si);
      v.push_back(c); v.push_back(0.0f); v.push_back(si);
      v.push_back(u); v.push_back(y);
    };
    push(a0, 0.0f, u0); push(a0, 1.0f, u0); push(a1, 1.0f, u1);
    push(a0, 0.0f, u0); push(a1, 1.0f, u1); push(a1, 0.0f, u1);
  }
  return UploadMesh(v);
}

// ---- impact splash resources -------------------------------------------
// The splash crown shaders (shaders/dusk/splash_crown_*.glsl) are shared with
// scene 2. They sample a tileable foam texture: three noise channels holding
// billows, torn lace and fine vertical fibres.
static const int kFoamSize = 256;

static float SplashHash01(int x, int y, int seed) {
  unsigned int h = (unsigned int)(x * 374761393u + y * 668265263u + seed * 1442695041u);
  h = (h ^ (h >> 13)) * 1274126177u;
  h = h ^ (h >> 16);
  return (h & 0x7fffffffu) / (float)0x7fffffffu;
}

static float SplashValueNoise(float u, float v, int seed) {
  int xi = (int)std::floor(u), yi = (int)std::floor(v);
  float xf = u - (float)xi, yf = v - (float)yi;
  float u2 = xf * xf * (3.0f - 2.0f * xf);
  float v2 = yf * yf * (3.0f - 2.0f * yf);
  float a = SplashHash01(xi, yi, seed), b = SplashHash01(xi + 1, yi, seed);
  float c = SplashHash01(xi, yi + 1, seed), d = SplashHash01(xi + 1, yi + 1, seed);
  return a + (b - a) * u2 + (c - a) * v2 + (a - b - c + d) * u2 * v2;
}

static float SplashMod(float x, float m) {
  float t = x / m;
  return (t - std::floor(t)) * m;
}

static float SplashTileableFbm(float u, float v, int octaves, float baseFreq, int seed) {
  float sum = 0.0f, amp = 0.5f, freq = baseFreq;
  for (int o = 0; o < octaves; o++) {
    float x = u * freq, y = v * freq;
    float n00 = SplashValueNoise(x, y, seed);
    float n10 = SplashValueNoise(x - freq, y, seed);
    float n01 = SplashValueNoise(x, y - freq, seed);
    float n11 = SplashValueNoise(x - freq, y - freq, seed);
    float bx = SplashMod(x, freq), by = SplashMod(y, freq);
    float nx = n00 + (n10 - n00) * bx;
    float ny = n01 + (n11 - n01) * bx;
    float n = nx + (ny - nx) * by;
    sum += n * amp;
    amp *= 0.5f;
    freq *= 2.0f;
  }
  return sum;
}

static GLuint CreateFoamTexture() {
  std::vector<unsigned char> px(kFoamSize * kFoamSize * 4);
  for (int y = 0; y < kFoamSize; y++) {
    for (int x = 0; x < kFoamSize; x++) {
      float u = x / (float)kFoamSize, v = y / (float)kFoamSize;
      float billow = SplashTileableFbm(u, v, 5, 7.0f, 303);
      float ridge = SplashTileableFbm(u, v, 4, 5.0f, 404);
      ridge = 1.0f - std::fabs(2.0f * ridge - 1.0f);   // thin torn lace
      float fibre = SplashTileableFbm(u * 0.32f, v, 5, 9.0f, 505);
      auto byte = [](float val) {
        return (unsigned char)std::lround(std::fmin(1.0f, std::fmax(0.0f, val)) * 255.0f);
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
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kFoamSize, kFoamSize, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, px.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glGenerateMipmap(GL_TEXTURE_2D);
  return tex;
}

// ------------------------------------------------------------------- state
static SDL_Window *gWindow = nullptr;
static SDL_GLContext gContext = nullptr;
static int gWindowWidth = WIDTH, gWindowHeight = HEIGHT;
static int gWindowWidthOverride = 0;
static float gSimStart = 0.0f; // --start-time: jump the clock for still captures

static postproc::Pipeline gPost;
static postproc::Settings gPostSettings;

static Program gGunProg, gFloorProg, gWallProg, gBeamProg, gEmissiveProg,
    gRingProg, gShadowProg, gHudProg, gSplashCrownProg, gRainProg;

static GunMesh gGun;
static GLuint gGunInstanceVbo = 0; // matrix + explosion factor per gun
static Mesh gFloor, gWall, gRingBand, gBeamCyl;
static GLuint gSplashCrownVao = 0, gSplashCrownVbo = 0, gSplashCrownEbo = 0;
static GLuint gSplashCrownInstVbo = 0;
static size_t gSplashCrownInstCapacity = 0;
static int gSplashCrownIndexCount = 0;
static GLuint gFoamTex = 0;
static GLuint gFontTex = 0;
static GLuint gShadowFbo = 0, gShadowTex = 0;
static GLuint gReflectFbo = 0, gReflectTex = 0, gReflectDepth = 0;
static int gReflectW = 0, gReflectH = 0;

static GLuint gHudVao = 0, gHudVbo = 0, gHudEbo = 0, gHudInstVbo = 0;
static size_t gHudInstCapacity = 0;
static GLuint gRainVao = 0, gRainEbo = 0;

struct GunInstance {
  float angle0;    // helix phase at t = 0 (includes the winding)
  float radius;
  float y0;        // conveyor phase 0..kGunYSpan
  float turnSign;  // +1 or -1: the two strands counter-rotate
  float yawOffset;
  float roll;
};

static std::vector<GunInstance> gGuns;
static int gHeroGun = 0; // tracked by the macro shot

struct GunPose {
  Vec3 pos;      // model origin (bottom of the magazine), centred vertically
  float yaw;
  float roll;
  float explode; // 0 assembled .. 1 fully separated inside a scanner gate
};

static GunPose GunPoseAt(int index, float t);

struct CamState {
  Vec3 eye;
  Vec3 target;
  float fov;
  Mat4 view, proj, viewProj;
};

static CamState gCam;

struct Frame {
  float t;
  Vec3 keyDir;
  Vec3 keyColor;
  Vec3 beamColor;
  Vec3 ringColor;
  float ringY[kScannerRings];
  Vec3 skyAmb, groundAmb, glowAmb;
  Mat4 lightVP;
};

static Frame gFrameState;

// ----------------------------------------------------------------- run state
static double gSimTime = 0.0;
static double gStartTime = 0.0, gFpsTimer = 0.0, gSmoothFps = 0.0;
static int gFrameCount = 0, gFps = 0, gFrameAccum = 0;
static bool gQuit = false, gFusedDone = false, gStandaloneScene = false;
static bool gWarmRender = false;
static const char *gScreenshotPath = nullptr;
static std::vector<float> gShotTimes;
static size_t gNextShot = 0;
static bool gResultsShown = false;
static double gResultsElapsed = 0.0, gResultsFps = 0.0, gResultsScore = 0.0;
static double gResultsShownAt = 0.0;
static const double kResultsScreenSeconds = 8.0;
double gFusedOgScore = 0.0; // read by main.cxx for the combined results screen
double gFusedOgFps = 0.0;
static framestats::Stats gStats;
static framestats::GpuTimer gGpu;

static void RenderHUD();
static void RenderResults();
static void RenderText(float x, float y, const char *text, float scale);
static void DrawPauseMenu();
static void RestartBenchmark();
static void WriteScreenshotPPM(const char *path);

// 60 s camera script for the Armory of the Abyss:
//   0-15 s  Reflection Sweep : skim just above the flooded basin, looking up
//   15-40 s Helix Ascent     : spiral up through the core and the gates
//   40-52 s Macro Inspection : track the hero weapon through the middle gate
//   52-60 s Drop             : plunge back down to the basin
static void SweepAscentCamera(float t, Vec3 &eye, Vec3 &target, float &fov) {
  if (t <= 15.0f) {
    float u = std::min(std::max(t / 15.0f, 0.0f), 1.0f);
    float eu = SmoothStep01(u);
    float a = 3.60f - 1.80f * eu;
    // Skim below the outer weapon ring (radii 3.55..4.65) instead of outside
    // it: the low MP5s pass closer overhead. Ends at r = 4.2, where the helix
    // ascent picks the camera up.
    float r = 4.5f - 0.3f * eu;
    eye = V3(std::cos(a) * r, kWaterLevel + 0.14f + 0.02f * std::sin(t * 1.3f),
             std::sin(a) * r);
    float ta = a + 0.75f;
    target = V3(std::cos(ta) * 1.6f, 2.3f + 0.5f * eu, std::sin(ta) * 1.6f);
    fov = 78.0f - 4.0f * eu;
    return;
  }
  // Helix ascent: continues from the end of the sweep and spirals up the
  // core, staying inside the weapon rings so they sweep past the lens.
  // The angles and the climb are tuned so that at t = 40 s the camera sits
  // just inside the hero's ring at the hero's azimuth and height, handing over
  // to the macro shot without a cut. (The sweep turns 103 degrees to meet it.)
  float u = std::min(std::max((t - 15.0f) / 25.0f, 0.0f), 1.0f);
  float e = SmoothStep01(u);
  float a = 1.80f + (t - 15.0f) * 0.58f;
  float r = 4.2f - 3.2f * e; // starts at the sweep's r = 4.2
  float y = 0.27f + 31.4f * e;
  eye = V3(std::cos(a) * r, y, std::sin(a) * r);
  float e2 = e * e, e4 = e2 * e2, e8 = e4 * e4, e16 = e8 * e8;
  float lead = a + (0.75f + 0.10f * e) * (1.0f - e16) + 0.35f * e16;
  float tr = 1.6f + 0.7f * e16;
  float ty = y + 0.4f + 2.2f * (1.0f - e) * (1.0f - e) - 0.45f * e16;
  target = V3(std::cos(lead) * tr, ty, std::sin(lead) * tr);
  fov = 74.0f - 10.0f * e + 6.0f * std::sin(u * kPi);
}

static void MacroCamera(float t, Vec3 &eye, Vec3 &target, float &fov) {
  GunPose hero = GunPoseAt(gHeroGun, t);
  Vec3 centre = V3Add(hero.pos, V3(0.0f, kGunCentreY, 0.0f));
  float ha = std::atan2(hero.pos.z, hero.pos.x);
  Vec3 radial = V3(std::cos(ha), 0.0f, std::sin(ha));
  Vec3 barrel = V3(std::cos(hero.yaw), 0.0f, std::sin(hero.yaw));
  float mu = std::min(std::max((t - 40.0f) / 12.0f, 0.0f), 1.0f);
  float em = SmoothStep01(mu);
  // Stand inside the weapon ring (between the core and the hero) and look
  // outward: the hero is seen in profile against the rotating far helix.
  float orbit = 0.22f - 0.34f * em;
  float dist = (1.35f - 0.20f * em) * kGunScale;
  Vec3 dir = V3Add(V3Scale(radial, -std::cos(orbit)), V3Scale(barrel, std::sin(orbit)));
  // Eye just below the receiver's centre line so the scanner ring passes
  // through the lower third of the frame as the hero climbs through it.
  eye = V3Add(centre, V3Add(V3Scale(dir, dist),
                            V3(0.0f, (-0.02f + 0.03f * std::sin(t * 0.9f)) * kGunScale,
                               0.0f)));
  target = V3Add(centre, V3Add(V3Scale(barrel, 0.03f * kGunScale), V3(0.0f, 0.02f, 0.0f)));
  fov = 38.0f - 5.0f * em;
}

static void DropCamera(float t, Vec3 &eye, Vec3 &target, float &fov) {
  float u = std::min(std::max((t - 52.0f) / 8.0f, 0.0f), 1.0f);
  float fall = u * u;
  // Start at the macro camera's azimuth so the hand-off does not cut through
  // the central beam: pull out across the shaft first, then tip the nose down
  // at the basin once there is room.
  float a = 0.0874f + (t - 51.0f) * 0.55f;
  // Pull out to just under the outer weapon ring (r = 4.4), not past it as
  // before (6.0), so the closing frames stay close to the MP5s and their
  // wrecks in the basin.
  float r = 2.3f + 2.1f * SmoothStep01(u);
  float y = 37.0f - (37.0f - 0.75f) * fall;
  eye = V3(std::cos(a) * r, y, std::sin(a) * r);
  float tiltDown = SmoothStep01((t - 52.2f) / 1.2f);
  Vec3 across = V3(std::cos(a + 1.0f) * 2.9f, y - 0.6f, std::sin(a + 1.0f) * 2.9f);
  Vec3 down = V3(std::cos(a + 0.3f) * 0.5f, 0.35f, std::sin(a + 0.3f) * 0.5f);
  Vec3 tg = V3Lerp(across, down, tiltDown);
  // Fall looking straight down at the basin, then level out across the water
  // so the last frames mirror the whole shaft again.
  float lookUp = SmoothStep01((u - 0.80f) / 0.20f);
  Vec3 upT = V3(std::cos(a + 0.9f) * 1.3f, 3.4f, std::sin(a + 0.9f) * 1.3f);
  target = V3Lerp(tg, upT, lookUp);
  fov = 44.0f + 14.0f * SmoothStep01(u);
}

// Blend two eye positions around the shaft in cylindrical coordinates so the
// halfway point never cuts through the axis and the beam.
static Vec3 BlendEyeCyl(const Vec3 &a, const Vec3 &b, float w) {
  float ra = std::sqrt(a.x * a.x + a.z * a.z), rb = std::sqrt(b.x * b.x + b.z * b.z);
  float aa = std::atan2(a.z, a.x), ab = std::atan2(b.z, b.x);
  float da = ab - aa;
  while (da > kPi) da -= 2.0f * kPi;
  while (da < -kPi) da += 2.0f * kPi;
  float r = ra + (rb - ra) * w;
  float ang = aa + da * w;
  return V3(std::cos(ang) * r, a.y + (b.y - a.y) * w, std::sin(ang) * r);
}

static void EvalCamera(float t, Vec3 &eye, Vec3 &target, float &fov) {
  if (t < 40.0f) {
    SweepAscentCamera(t, eye, target, fov);
    return;
  }
  if (t < 41.5f) {
    Vec3 e0, t0, e1, t1;
    float f0, f1;
    SweepAscentCamera(t, e0, t0, f0);
    MacroCamera(t, e1, t1, f1);
    float w = SmoothStep01((t - 40.0f) / 1.5f);
    eye = BlendEyeCyl(e0, e1, w);
    target = V3Lerp(t0, t1, w);
    fov = f0 + (f1 - f0) * w;
    return;
  }
  if (t <= 51.0f) {
    MacroCamera(t, eye, target, fov);
    return;
  }
  if (t < 53.0f) {
    Vec3 e0, t0, e1, t1;
    float f0, f1;
    MacroCamera(t, e0, t0, f0);
    DropCamera(t, e1, t1, f1);
    float w = SmoothStep01((t - 51.0f) / 2.0f);
    eye = BlendEyeCyl(e0, e1, w);
    target = V3Lerp(t0, t1, w);
    fov = f0 + (f1 - f0) * w;
    return;
  }
  DropCamera(t, eye, target, fov);
}

static void BuildLayout() {
  gGuns.clear();
  int best = 0;
  float bestD = 1e9f;
  for (int s = 0; s < 2; s++) {
    float turn = s ? -1.0f : 1.0f;
    for (int k = 0; k < kGunsPerStrand; k++) {
      float u = ((float)k + 0.5f) / (float)kGunsPerStrand;
      GunInstance g;
      g.turnSign = turn;
      g.angle0 = turn * (2.0f * kPi * kGunTurns * u) + (s ? kPi : 0.0f);
      g.radius = (s == 0 ? 3.05f : 4.10f) +
                 0.55f * std::sin(u * 23.0f + (s ? 2.1f : 0.7f));
      g.y0 = u * kGunYSpan;
      g.yawOffset = 0.06f * std::sin(u * 41.0f + (float)s);
      g.roll = (s ? -1.0f : 1.0f) * (0.16f + 0.10f * std::sin(u * 31.0f));
      gGuns.push_back(g);
      if (s == 0) {
        float yAt = kGunYMin + std::fmod(g.y0 + kConveyorSpeed * kMacroHeroTime, kGunYSpan);
        float d = std::fabs(yAt - kScannerRingY[2]);
        if (d < bestD) {
          bestD = d;
          best = (int)gGuns.size() - 1;
        }
      }
    }
  }
  // Put the tracked weapon on the outer strand so the macro camera can back
  // off far enough to frame the larger model without entering the beam halo.
  gGuns[best].radius = 4.35f;
  gHeroGun = best;
}

static float GunHash(int index) {
  float x = std::sin((float)index * 127.1f + 311.7f) * 43758.5453f;
  return x - std::floor(x);
}

// One weapon's place and time in the end-of-scene collapse.
struct GunImpact {
  float releaseT; // when the weapon lets go of the helix
  float tHit;     // seconds of fall
  float time;     // releaseT + tHit: when it hits the water
  float yRel;     // height of the model origin at release
  float x, z;     // where it hits the basin
  float speed;    // impact speed in m/s
  float seed;     // stable splash seed for this weapon
};

static GunImpact GunImpactAt(int index) {
  const GunInstance &g = gGuns[index];
  const float h1 = GunHash(index * 3 + 1);
  const float h2 = GunHash(index * 3 + 2);
  const float h3 = GunHash(index * 3 + 3);
  GunImpact im;
  im.releaseT = kCollapseStart + kCollapseStagger * h1;
  const float yConv = kGunYMin +
      std::fmod(g.y0 + kConveyorSpeed * im.releaseT, kGunYSpan);
  im.yRel = yConv - kGunCentreY;
  const float h = std::max(im.yRel - kWaterLevel, 0.4f);
  im.tHit = std::sqrt(2.0f * h / kCollapseGravity);
  im.time = im.releaseT + im.tHit;
  const float thetaHit = g.angle0 + g.turnSign * kHelixTurnRate * im.time;
  im.x = std::cos(thetaHit) * g.radius;
  im.z = std::sin(thetaHit) * g.radius;
  im.speed = kCollapseGravity * im.tHit;
  im.seed = h2 * 11.3f + h3 * 7.1f + (float)index * 0.37f;
  return im;
}

static GunPose GunPoseAt(int index, float t) {
  const GunInstance &g = gGuns[index];
  const GunImpact im = GunImpactAt(index);
  // Explode inside any scanner ring: full separation in the inner 0.45 m,
  // easing back together over the next 0.90 m of travel.
  auto ringExplode = [](float y) {
    float e = 0.0f;
    for (int i = 0; i < kScannerRings; i++) {
      float d = std::fabs(y - kScannerRingY[i]);
      float k = 1.0f - SmoothStep01((d - 0.45f) / 0.90f);
      if (k > e) e = k;
    }
    return std::min(std::max(e, 0.0f), 1.0f);
  };
  const float theta = g.angle0 + g.turnSign * kHelixTurnRate * t;
  GunPose p;
  if (t <= im.releaseT) {
    float y = kGunYMin + std::fmod(g.y0 + kConveyorSpeed * t, kGunYSpan);
    p.pos = V3(std::cos(theta) * g.radius, y - kGunCentreY, std::sin(theta) * g.radius);
    p.yaw = theta + g.turnSign * (kPi * 0.5f) + g.yawOffset;
    p.roll = g.roll;
    p.explode = ringExplode(y);
    return p;
  }
  // End of the show: the weapon lets go of the helix, tumbles down and
  // bursts into its parts where it hits the flooded basin.
  const float fallT = t - im.releaseT;
  const float ft = std::min(fallT, im.tHit);
  const float h2 = GunHash(index * 3 + 2);
  const float h3 = GunHash(index * 3 + 3);
  float y = im.yRel - 0.5f * kCollapseGravity * ft * ft;
  if (y < kWaterLevel) y = kWaterLevel;
  p.pos = V3(std::cos(theta) * g.radius, y, std::sin(theta) * g.radius);
  // Tumble as it drops: roll end over end, drift a little in yaw.
  const float spin = (h2 < 0.5f ? -1.0f : 1.0f) * (2.6f + 2.0f * h3);
  p.yaw = theta + g.turnSign * (kPi * 0.5f) + g.yawOffset + (h3 - 0.5f) * 2.2f * ft;
  p.roll = g.roll + spin * ft;
  p.explode = ringExplode(im.yRel + kGunCentreY);
  if (fallT >= im.tHit) {
    const float after = fallT - im.tHit;
    // Burst on impact: the five parts loosen a little, and the wreck sinks
    // into the water until only its upper faces are left showing.
    const float burst = SmoothStep01(after / 0.10f);
    if (0.32f * burst > p.explode) p.explode = 0.32f * burst;
    p.pos.y = kWaterLevel - 0.105f * SmoothStep01(after / 0.45f);
  }
  return p;
}

static void UpdateFrame(float t) {
  gFrameState.t = t;
  // Cold top key light. Its direction stays fixed in the world so the
  // shadow map covers the whole shaft and the weapons' shadows stay put.
  gFrameState.keyDir = V3Norm(V3(0.50f, 0.68f, 0.54f));
  gFrameState.keyColor = V3Scale(V3(0.82f, 0.90f, 1.0f), 2.9f);
  gFrameState.beamColor = V3(0.55f, 0.80f, 1.0f);
  gFrameState.ringColor = V3(0.48f, 0.80f, 1.0f);
  for (int i = 0; i < kScannerRings; i++)
    gFrameState.ringY[i] = kScannerRingY[i];
  gFrameState.skyAmb = V3(0.050f, 0.062f, 0.086f);
  gFrameState.groundAmb = V3(0.030f, 0.036f, 0.048f);
  gFrameState.glowAmb = V3(0.30f, 0.46f, 0.62f);

  Mat4 proj, view;
  Vec3 centre = V3(0.0f, 30.0f, 0.0f);
  Vec3 eye = V3Add(centre, V3Scale(gFrameState.keyDir, 70.0f));
  Mat4Ortho(proj, -22.0f, 22.0f, -22.0f, 22.0f, 1.0f, 160.0f);
  Mat4LookAt(view, eye, centre, V3(0.0f, 1.0f, 0.0f));
  Mat4Multiply(gFrameState.lightVP, proj, view);
}

static void UploadFrameUniforms(Program &p) {
  p.v3("uEye", gCam.eye);
  p.v3("uKeyDir", gFrameState.keyDir);
  p.v3("uKeyColor", gFrameState.keyColor);
  p.v3("uBeamColor", gFrameState.beamColor);
  p.v3("uRingColor", gFrameState.ringColor);
  glUniform1fv(p.loc("uRingY"), kScannerRings, gFrameState.ringY);
  p.v3("uSkyAmb", gFrameState.skyAmb);
  p.v3("uGroundAmb", gFrameState.groundAmb);
  p.v3("uGlowAmb", gFrameState.glowAmb);
  p.m4("uLightVP", gFrameState.lightVP);
  p.v2("uShadowTexel", 1.0f / (float)kShadowSize, 1.0f / (float)kShadowSize);
  p.f1("uTime", gFrameState.t);
  p.f1("uWaterLevel", kWaterLevel);
  p.v2("uReflectTexel", 1.0f / (float)std::max(gReflectW, 1),
       1.0f / (float)std::max(gReflectH, 1));
}

// --------------------------------------------------------------- render bits
// One instance per weapon, rebuilt once a frame: 16 floats of model matrix
// plus (explosion factor, 0, 0, 0). All 264 weapons are five instanced draws
// (one per MP5 part), with the part's explosion shift as a uniform.
static void UploadGunInstances() {
  // Reuse one CPU-side buffer so the frame upload does not allocate.
  static std::vector<float> data;
  if (data.capacity() < gGuns.size() * 20) data.reserve(gGuns.size() * 20);
  data.clear();
  const float t = gFrameState.t;
  for (int i = 0; i < (int)gGuns.size(); i++) {
    GunPose gp = GunPoseAt(i, t);
    Mat4 model;
    Mat4Model(model, gp.pos, gp.yaw, gp.roll, V3(1, 1, 1));
    data.insert(data.end(), model.begin(), model.end());
    data.push_back(gp.explode);
    data.push_back(0.0f);
    data.push_back(0.0f);
    data.push_back(0.0f);
  }
  glBindBuffer(GL_ARRAY_BUFFER, gGunInstanceVbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(data.size() * sizeof(float)),
                  data.data());
}

static void BindGunMaterial(const GunMaterial &mat) {
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, mat.base);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, mat.normal);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, mat.metal);
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, mat.height);
  glActiveTexture(GL_TEXTURE4);
  glBindTexture(GL_TEXTURE_2D, mat.ao);
  glActiveTexture(GL_TEXTURE5);
  glBindTexture(GL_TEXTURE_2D, mat.rough);
  glActiveTexture(GL_TEXTURE0);
}

static void DrawGunParts(Program &prog) {
  for (const GunSubMesh &sm : gGun.submeshes) {
    prog.v3("uPartShift", gGun.partShift[sm.material]);
    prog.f1("uPartYaw", gGun.partYaw[sm.material]);
    BindGunMaterial(gGun.materials[sm.material]);
    glDrawElementsInstanced(
        GL_TRIANGLES, sm.indexCount, GL_UNSIGNED_INT,
        (void *)((size_t)sm.indexOffset * sizeof(unsigned int)),
        (GLsizei)gGuns.size());
  }
}

static void DrawGuns(const Mat4 &viewProj, bool reflection) {
  (void)reflection;
  glUseProgram(gGunProg.handle);
  gGunProg.m4("uViewProj", viewProj);
  glBindVertexArray(gGun.vao);
  DrawGunParts(gGunProg);
  glBindVertexArray(0);
}

// Horizontal scanner rings at each exploded-assembly gate.
static void DrawScannerRings(const Mat4 &viewProj) {
  glUseProgram(gRingProg.handle);
  UploadFrameUniforms(gRingProg);
  gRingProg.m4("uViewProj", viewProj);
  gRingProg.v3("uColor", gFrameState.ringColor);
  gRingProg.f1("uIntensity", 1.35f);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gRingBand.vao);
  glDrawElementsInstanced(GL_TRIANGLES, gRingBand.indexCount,
                          GL_UNSIGNED_INT, nullptr, kScannerRings);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
}

// Emissive core of the central beam.
static void DrawBeamCore(const Mat4 &viewProj) {
  glUseProgram(gEmissiveProg.handle);
  UploadFrameUniforms(gEmissiveProg);
  gEmissiveProg.m4("uViewProj", viewProj);
  Mat4 model;
  Mat4Model(model, V3(0.0f, 0.05f, 0.0f), 0.0f, 0.0f,
            V3(0.085f, kShaftHeight - 0.2f, 0.085f));
  gEmissiveProg.m4("uModel", model);
  gEmissiveProg.v3("uColor", gFrameState.beamColor);
  gEmissiveProg.v3("uEye", gCam.eye);
  gEmissiveProg.f1("uIntensity", 8.5f);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gBeamCyl.vao);
  glDrawElementsInstanced(GL_TRIANGLES, gBeamCyl.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
}

// Additive volumetric halo around the beam column.
static void DrawBeamHalo(const Mat4 &viewProj) {
  glUseProgram(gBeamProg.handle);
  UploadFrameUniforms(gBeamProg);
  gBeamProg.m4("uViewProj", viewProj);
  Mat4 model;
  Mat4Model(model, V3(0.0f, 0.05f, 0.0f), 0.0f, 0.0f,
            V3(1.00f, kShaftHeight - 0.2f, 1.00f));
  gBeamProg.m4("uModel", model);
  gBeamProg.v3("uColor", gFrameState.beamColor);
  gBeamProg.v3("uEye", gCam.eye);
  gBeamProg.f1("uIntensity", 0.18f);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gBeamCyl.vao);
  glDrawElementsInstanced(GL_TRIANGLES, gBeamCyl.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
}

// Falling rain streaks. The vertex stage builds one line segment per drop from
// gl_InstanceID and the index (head/tail), wrapped around the eye.
static void DrawRain(const Mat4 &viewProj) {
  glUseProgram(gRainProg.handle);
  UploadFrameUniforms(gRainProg);
  gRainProg.m4("uViewProj", viewProj);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gRainVao);
  glDrawElementsInstanced(GL_LINES, 2, GL_UNSIGNED_INT, nullptr, kRainDrops);
  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
}

// Small water splash where each weapon hits the basin at the end of the show.
// The crown and its jet come from the scene 2 splash shaders, scaled down to
// the size of a weapon.
static void DrawGunSplashes(const Mat4 &viewProj, float t) {
  // Gather every active crown and jet into one instance list, then draw the
  // whole set with a single instanced call.
  static std::vector<float> inst;
  inst.clear();
  const float life = 1.05f;
  const float ySurf = kWaterLevel;
  for (int i = 0; i < (int)gGuns.size(); i++) {
    const GunImpact im = GunImpactAt(i);
    const float age = t - im.time;
    if (age < 0.0f || age > life) continue;
    const float k = age / life;
    // Shorter falls hit slower, so their splash is smaller.
    const float strength = std::min(0.85f, 0.50f + 0.010f * im.speed);
    const float size = 0.80f + 0.25f * std::min(im.speed / 35.0f, 1.0f);
    auto pushInstance = [&](float radius, float height, float rise,
                            float alpha, float jet) {
      inst.push_back(im.x);
      inst.push_back(ySurf);
      inst.push_back(im.z);
      inst.push_back(radius);
      // No ball to keep water out of: a zero-radius sphere far below the basin.
      inst.push_back(im.x);
      inst.push_back(-100.0f);
      inst.push_back(im.z);
      inst.push_back(0.0f);
      inst.push_back(height);
      inst.push_back(rise);
      inst.push_back(alpha);
      inst.push_back(jet);
      inst.push_back(im.seed);
      inst.push_back(0.0f);
      inst.push_back(0.0f);
      inst.push_back(0.0f);
    };

    // Crown: a small bowl of water rises fast, then drops back.
    const float rise = SmoothStep01(k / 0.14f) * (1.0f - SmoothStep01((k - 0.34f) / 0.60f));
    if (rise > 0.001f) {
      const float baseR = (0.22f + 0.34f * std::sqrt(k)) * size;
      const float height = (0.30f + 0.011f * im.speed) * strength * size;
      const float alpha = strength * 0.90f * (1.0f - SmoothStep01((k - 0.72f) / 0.28f));
      pushInstance(baseR, height, rise, alpha, 0.0f);
    }

    // Jet: a thin central spout that follows a beat later.
    const float jAge = age - 0.18f;
    const float jLife = 0.80f;
    if (jAge > 0.0f && jAge < jLife) {
      const float jk = jAge / jLife;
      const float jRise = SmoothStep01(jk / 0.30f) * (1.0f - SmoothStep01((jk - 0.45f) / 0.55f));
      const float baseR = (0.22f + 0.34f * std::sqrt(k)) * size;
      const float height = (0.30f + 0.011f * im.speed) * strength * size;
      pushInstance(baseR * 0.58f, height * 1.35f, jRise,
                   strength * 0.85f * (1.0f - 0.55f * jk), 1.0f);
    }
  }
  if (inst.empty()) return;

  glUseProgram(gSplashCrownProg.handle);
  gSplashCrownProg.m4("uViewProj", viewProj);
  gSplashCrownProg.v3("uEyePos", gCam.eye);
  gSplashCrownProg.v3("uSunDir", V3Norm(gFrameState.keyDir));
  gSplashCrownProg.f1("uTime", t);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gFoamTex);

  // Water is a thin sheet: draw both sides, blend, do not hide what is behind.
  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(gSplashCrownVao);
  glBindBuffer(GL_ARRAY_BUFFER, gSplashCrownInstVbo);
  const size_t bytes = inst.size() * sizeof(float);
  if (bytes > gSplashCrownInstCapacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, inst.data(), GL_DYNAMIC_DRAW);
    gSplashCrownInstCapacity = bytes;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, inst.data());
  }
  glDrawElementsInstanced(GL_TRIANGLES, gSplashCrownIndexCount,
                          GL_UNSIGNED_INT, nullptr,
                          (GLsizei)(inst.size() / 16));

  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
}

// ------------------------------------------------------------------ targets
static void CreateShadowTarget() {
  glGenTextures(1, &gShadowTex);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, kShadowSize, kShadowSize,
               0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  glGenFramebuffers(1, &gShadowFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, gShadowFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                         gShadowTex, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    std::fprintf(stderr, "Scene 1: shadow framebuffer incomplete\n");
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void DestroyReflectionTarget() {
  if (gReflectFbo) glDeleteFramebuffers(1, &gReflectFbo);
  if (gReflectTex) glDeleteTextures(1, &gReflectTex);
  if (gReflectDepth) glDeleteRenderbuffers(1, &gReflectDepth);
  gReflectFbo = gReflectTex = gReflectDepth = 0;
  gReflectW = gReflectH = 0;
}

static void CreateReflectionTarget(int w, int h) {
  DestroyReflectionTarget();
  gReflectW = w > 1 ? w : 1;
  gReflectH = h > 1 ? h : 1;

  glGenTextures(1, &gReflectTex);
  glBindTexture(GL_TEXTURE_2D, gReflectTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, gReflectW, gReflectH, 0, GL_RGBA,
               GL_FLOAT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  glGenRenderbuffers(1, &gReflectDepth);
  glBindRenderbuffer(GL_RENDERBUFFER, gReflectDepth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, gReflectW, gReflectH);

  glGenFramebuffers(1, &gReflectFbo);
  glBindFramebuffer(GL_FRAMEBUFFER, gReflectFbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         gReflectTex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER,
                            gReflectDepth);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    std::fprintf(stderr, "Scene 1: reflection framebuffer incomplete\n");
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// ------------------------------------------------------------------- setup
static void BuildFontAtlas() {
  gFontTex = LoadHudFontTexture();
}

static void Setup() {
  BuildLayout();
  BuildFontAtlas();

  gGun = LoadGunMesh(resolveAssetPath("assets/MP5.obj").c_str(), kGunLength);
  // Each material part carries its own six-map set (base colour, normal,
  // metallic, height, AO, roughness). The stems come from the MTL's material
  // names: "MP5 Part 1" -> MP5_Part1_*.png.
  for (size_t i = 0; i < gGun.materialNames.size(); i++) {
    const std::string stem = MaterialStem(gGun.materialNames[i]);
    const std::string prefix = "assets/MP5_" + stem + "_";
    GunMaterial &mat = gGun.materials[i];
    mat.base = LoadPngTexture(resolveAssetPath((prefix + "BaseColor.png").c_str()).c_str(), true);
    mat.normal = LoadPngTexture(resolveAssetPath((prefix + "Normal.png").c_str()).c_str(), false);
    mat.metal = LoadPngTexture(resolveAssetPath((prefix + "Metallic.png").c_str()).c_str(), false);
    mat.height = LoadPngTexture(resolveAssetPath((prefix + "Height.png").c_str()).c_str(), false);
    mat.ao = LoadPngTexture(resolveAssetPath((prefix + "AO.png").c_str()).c_str(), false);
    mat.rough = LoadPngTexture(resolveAssetPath((prefix + "Roughness.png").c_str()).c_str(), false);
  }
  // Exploded view: how each of the five MP5 parts separates at full explosion
  // (local +X is the muzzle). The receiver stays put; the stock draws back,
  // the barrel group slides forward, the fore-end lifts, the magazine drops.
  gGun.partShift.assign(gGun.materialNames.size(), V3(0, 0, 0));
  gGun.partYaw.assign(gGun.materialNames.size(), 0.0f);
  for (size_t i = 0; i < gGun.materialNames.size(); i++) {
    const std::string stem = MaterialStem(gGun.materialNames[i]);
    if (stem == "Part1") {            // stock
      gGun.partShift[i] = V3(-0.27f, 0.07f, 0.02f);
      gGun.partYaw[i] = 0.14f;
    } else if (stem == "Part2") {     // barrel / handguard group
      gGun.partShift[i] = V3(0.27f, 0.02f, 0.0f);
      gGun.partYaw[i] = 0.0f;
    } else if (stem == "Part3") {     // receiver core
      gGun.partShift[i] = V3(0.0f, 0.005f, 0.0f);
      gGun.partYaw[i] = 0.0f;
    } else if (stem == "Part4") {     // fore-end / top cover
      gGun.partShift[i] = V3(0.04f, 0.17f, -0.04f);
      gGun.partYaw[i] = -0.08f;
    } else if (stem == "Mag") {       // magazine
      gGun.partShift[i] = V3(-0.03f, -0.23f, 0.03f);
      gGun.partYaw[i] = 0.14f;
    }
    gGun.partShift[i] = V3Scale(gGun.partShift[i], kGunScale);
  }
  glGenBuffers(1, &gGunInstanceVbo);
  glBindVertexArray(gGun.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gGunInstanceVbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(gGuns.size() * 20 * sizeof(float)),
               nullptr, GL_DYNAMIC_DRAW);
  for (int i = 0; i < 4; i++) {
    glEnableVertexAttribArray(4 + i);
    glVertexAttribPointer(4 + i, 4, GL_FLOAT, GL_FALSE, 20 * sizeof(float),
                          (void *)(i * 4 * sizeof(float)));
    glVertexAttribDivisor(4 + i, 1);
  }
  glEnableVertexAttribArray(8);
  glVertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, 20 * sizeof(float),
                        (void *)(16 * sizeof(float)));
  glVertexAttribDivisor(8, 1);
  glBindVertexArray(0);
  gFloor = BuildDisc(12.4f, 48, 160);
  gWall = BuildShaftWall(kShaftHeight, 168, 192);
  gRingBand = BuildRingBand(128);
  gBeamCyl = BuildBeamCylinder(64);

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
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        (void *)(2 * sizeof(float)));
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

  gGunProg = LinkProgram(resolveAssetPath("shaders/armory/uzi_vert.glsl").c_str(),
                         resolveAssetPath("shaders/armory/uzi_frag.glsl").c_str());
  gFloorProg = LinkProgram(resolveAssetPath("shaders/armory/mesh_vert.glsl").c_str(),
                           resolveAssetPath("shaders/armory/floor_frag.glsl").c_str());
  gWallProg = LinkProgram(resolveAssetPath("shaders/armory/mesh_vert.glsl").c_str(),
                          resolveAssetPath("shaders/armory/wall_frag.glsl").c_str());
  gBeamProg = LinkProgram(resolveAssetPath("shaders/armory/mesh_vert.glsl").c_str(),
                          resolveAssetPath("shaders/armory/beam_frag.glsl").c_str());
  gEmissiveProg = LinkProgram(resolveAssetPath("shaders/armory/mesh_vert.glsl").c_str(),
                              resolveAssetPath("shaders/armory/emissive_frag.glsl").c_str());
  gRingProg = LinkProgram(resolveAssetPath("shaders/armory/ring_vert.glsl").c_str(),
                          resolveAssetPath("shaders/armory/ring_frag.glsl").c_str());
  gShadowProg = LinkProgram(resolveAssetPath("shaders/armory/shadow_vert.glsl").c_str(),
                            resolveAssetPath("shaders/armory/shadow_frag.glsl").c_str());
  gHudProg = LinkProgram(resolveAssetPath("shaders/dusk/hud_vert.glsl").c_str(),
                         resolveAssetPath("shaders/armory/hud_frag.glsl").c_str());

  // Impact splashes reuse the scene 2 splash crown shaders.
  gSplashCrownProg = LinkProgram(resolveAssetPath("shaders/dusk/splash_crown_vert.glsl").c_str(),
                                 resolveAssetPath("shaders/dusk/splash_crown_frag.glsl").c_str());
  gRainProg = LinkProgram(resolveAssetPath("shaders/armory/rain_vert.glsl").c_str(),
                          resolveAssetPath("shaders/armory/rain_frag.glsl").c_str());
  glGenVertexArrays(1, &gRainVao);
  glGenBuffers(1, &gRainEbo);
  glBindVertexArray(gRainVao);
  static const unsigned int kRainIdx[2] = {0u, 1u};
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gRainEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kRainIdx), kRainIdx, GL_STATIC_DRAW);
  glBindVertexArray(0);
  glUseProgram(gRingProg.handle);
  gRingProg.f1("uRingRadius", kScannerRadius);
  gRingProg.f1("uRingHalfHeight", 0.045f);
  gFoamTex = CreateFoamTexture();
  {
    const int kSeg = 96, kBand = 14;
    std::vector<float> grid;
    std::vector<unsigned int> idx;
    for (int b = 0; b <= kBand; b++)
      for (int sIdx = 0; sIdx <= kSeg; sIdx++) {
        grid.push_back((float)sIdx / (float)kSeg);
        grid.push_back((float)b / (float)kBand);
      }
    for (int b = 0; b < kBand; b++)
      for (int sIdx = 0; sIdx < kSeg; sIdx++) {
        unsigned int i0 = (unsigned int)(b * (kSeg + 1) + sIdx);
        idx.push_back(i0); idx.push_back(i0 + kSeg + 1); idx.push_back(i0 + 1);
        idx.push_back(i0 + 1); idx.push_back(i0 + kSeg + 1); idx.push_back(i0 + kSeg + 2);
      }
    gSplashCrownIndexCount = (int)idx.size();
    glGenVertexArrays(1, &gSplashCrownVao);
    glGenBuffers(1, &gSplashCrownVbo);
    glBindVertexArray(gSplashCrownVao);
    glBindBuffer(GL_ARRAY_BUFFER, gSplashCrownVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(grid.size() * sizeof(float)),
                 grid.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &gSplashCrownEbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gSplashCrownEbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(idx.size() * sizeof(unsigned int)),
                 idx.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
    // One 16-float instance record per crown or jet: centre+radius, ball,
    // shape (height, rise, alpha, jet), misc (seed, foot).
    glGenBuffers(1, &gSplashCrownInstVbo);
    glBindBuffer(GL_ARRAY_BUFFER, gSplashCrownInstVbo);
    gSplashCrownInstCapacity = std::max<size_t>(gGuns.size() * 2, 1) * 16 * sizeof(float);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gSplashCrownInstCapacity, nullptr,
                 GL_DYNAMIC_DRAW);
    for (int a = 0; a < 4; a++) {
      glEnableVertexAttribArray((GLuint)(1 + a));
      glVertexAttribPointer((GLuint)(1 + a), 4, GL_FLOAT, GL_FALSE,
                            16 * sizeof(float), (void *)((size_t)a * 4 * sizeof(float)));
      glVertexAttribDivisor((GLuint)(1 + a), 1);
    }
    glBindVertexArray(0);
  }
  glUseProgram(gSplashCrownProg.handle);
  glUniform1i(gSplashCrownProg.loc("uFoamTex"), 0);

  CreateShadowTarget();
  CreateReflectionTarget(gWindowWidth / 2, gWindowHeight / 2);

  // texture units: 0-5 the UZI maps, 6 the shadow map, 7 the reflection
  glUseProgram(gGunProg.handle);
  glUniform1i(gGunProg.loc("uBaseColor"), 0);
  glUniform1i(gGunProg.loc("uNormalMap"), 1);
  glUniform1i(gGunProg.loc("uMetallicMap"), 2);
  glUniform1i(gGunProg.loc("uHeightMap"), 3);
  glUniform1i(gGunProg.loc("uAOMap"), 4);
  glUniform1i(gGunProg.loc("uRoughnessMap"), 5);
  glUniform1i(gGunProg.loc("uShadowMap"), 6);
  gGunProg.f1("uParallax", 0.0020f);
  glUniform1i(gGunProg.loc("uReflect"), 0);

  glUseProgram(gFloorProg.handle);
  glUniform1i(gFloorProg.loc("uReflectTex"), 7);
  glUniform1i(gFloorProg.loc("uShadowMap"), 6);
  glUseProgram(0);

  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glClearColor(0.002f, 0.003f, 0.005f, 1.0f);

  gPostSettings.exposure = 1.22f;
  gPostSettings.bloom = 0.048f;
  gPostSettings.threshold = 1.30f;
  gPostSettings.knee = 0.60f;
  gPostSettings.aberration = 0.0065f;
  gPostSettings.vignette = 0.30f;
  gPostSettings.grain = 0.018f;
  gPostSettings.flare = 0.0f;
  // An armory lit by strips: focus down the hall, a whisper of blur on the
  // nearest girders, and the lens stays clean in the dark.
  gPostSettings.nearPlane = 0.05f;
  gPostSettings.farPlane = 140.0f;
  gPostSettings.dofFocus = 9.0f;
  gPostSettings.dofStrength = 2.5f;
  gPostSettings.dofFar = 0.30f;
  gPostSettings.lensDirt = 0.18f;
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
    std::printf("Camera: HDR target unavailable - drawing the in-shader response\n");
  }
  std::fflush(stdout);
}

// -------------------------------------------------------------------- frame
static void UpdateCamera(float t) {
  Vec3 eye, target;
  float fov;
  EvalCamera(t, eye, target, fov);

  // a little hand-held drift so the dolly never feels keyframed
  eye.x += 0.006f * std::sin(t * 0.83f);
  eye.y += 0.004f * std::sin(t * 1.27f + 1.1f);
  target.x += 0.004f * std::sin(t * 0.61f + 2.0f);

  gCam.eye = eye;
  gCam.target = target;
  gCam.fov = fov;

  float aspect = (float)gWindowWidth / (float)gWindowHeight;
  Mat4LookAt(gCam.view, eye, target, V3(0, 1, 0));
  Mat4Perspective(gCam.proj, fov, aspect, 0.05f, 140.0f);
  Mat4Multiply(gCam.viewProj, gCam.proj, gCam.view);
}

static void RenderShadowMap() {
  // post.hxx leaves the scissor test enabled with the window's rectangle. That
  // rectangle belongs to the window, not to this 2048-square target: it clipped
  // every gun and the depth clear to the bottom-left corner of the map, so the
  // rest of the map kept the depths of the first frame and the MP5 shadows
  // stayed where the carousel started instead of turning with the guns.
  const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
  if (scissor) glDisable(GL_SCISSOR_TEST);

  glBindFramebuffer(GL_FRAMEBUFFER, gShadowFbo);
  glViewport(0, 0, kShadowSize, kShadowSize);
  glClear(GL_DEPTH_BUFFER_BIT);
  glUseProgram(gShadowProg.handle);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_FRONT);
  glEnable(GL_POLYGON_OFFSET_FILL);
  glPolygonOffset(2.0f, 4.0f);

  gShadowProg.m4("uLightVP", gFrameState.lightVP);
  glBindVertexArray(gGun.vao);
  DrawGunParts(gShadowProg);
  glBindVertexArray(0);

  glDisable(GL_POLYGON_OFFSET_FILL);
  glCullFace(GL_BACK);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (scissor) glEnable(GL_SCISSOR_TEST);
}

static void RenderReflection() {
  // Same story as the shadow map: this target is not the window's size, so the
  // window's scissor rectangle must not clip the mirrored frame (and its clear).
  const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
  if (scissor) glDisable(GL_SCISSOR_TEST);

  // Mirror about the water surface plane y = kWaterLevel.
  Mat4 mirror;
  Mat4Identity(mirror);
  mirror[5] = -1.0f;
  mirror[13] = 2.0f * kWaterLevel;
  Mat4 reflectView, reflectVP;
  Mat4Multiply(reflectView, gCam.view, mirror);
  Mat4Multiply(reflectVP, gCam.proj, reflectView);

  glBindFramebuffer(GL_FRAMEBUFFER, gReflectFbo);
  glViewport(0, 0, gReflectW, gReflectH);
  glClearColor(0.002f, 0.003f, 0.005f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  // mirroring flips the winding
  glFrontFace(GL_CW);

  glUseProgram(gWallProg.handle);
  UploadFrameUniforms(gWallProg);
  gWallProg.f1("uReflectPass", 1.0f);
  Mat4 identity;
  Mat4Identity(identity);
  gWallProg.m4("uModel", identity);
  gWallProg.m4("uViewProj", reflectVP);
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gWall.vao);
  glDrawElementsInstanced(GL_TRIANGLES, gWall.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);

  glUseProgram(gGunProg.handle);
  UploadFrameUniforms(gGunProg);
  gGunProg.i1("uReflect", 1);
  // The mirrored frame samples the shadow map too; unit 6 is otherwise only
  // bound in the main pass, so the first reflection drew unshadowed guns.
  glActiveTexture(GL_TEXTURE6);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glActiveTexture(GL_TEXTURE0);
  DrawGuns(reflectVP, true);
  gGunProg.i1("uReflect", 0);

  DrawBeamCore(reflectVP);
  DrawScannerRings(reflectVP);
  DrawGunSplashes(reflectVP, (float)gSimTime);
  DrawRain(reflectVP);

  glBindVertexArray(0);
  glEnable(GL_CULL_FACE);
  glFrontFace(GL_CCW);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (scissor) glEnable(GL_SCISSOR_TEST);
}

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
  if (dt > 0.1) dt = 0.1;
  if (!paused) gSimTime += dt;

  const float t = (float)gSimTime;
  UpdateCamera(t);
  UpdateFrame(t);
  UploadGunInstances();

  // ---- shadow map ------------------------------------------------------
  if (!paused) gGpu.Begin(); // paused frames are not part of the GPU average
  RenderShadowMap();

  // ---- planar reflection ----------------------------------------------
  RenderReflection();

  // ---- main HDR pass ---------------------------------------------------
  const bool hdr = postproc::Begin(gPost, gWindowWidth, gWindowHeight);
  glViewport(0, 0, hdr ? postproc::RenderWidth(gPost) : gWindowWidth,
             hdr ? postproc::RenderHeight(gPost) : gWindowHeight);
  glClearColor(0.002f, 0.003f, 0.005f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  glActiveTexture(GL_TEXTURE6);
  glBindTexture(GL_TEXTURE_2D, gShadowTex);
  glActiveTexture(GL_TEXTURE7);
  glBindTexture(GL_TEXTURE_2D, gReflectTex);

  // brutalist shaft wall
  glUseProgram(gWallProg.handle);
  UploadFrameUniforms(gWallProg);
  gWallProg.f1("uReflectPass", 0.0f);
  {
    Mat4 identity;
    Mat4Identity(identity);
    gWallProg.m4("uModel", identity);
    gWallProg.m4("uViewProj", gCam.viewProj);
  }
  glDisable(GL_CULL_FACE);
  glBindVertexArray(gWall.vao);
  glDrawElementsInstanced(GL_TRIANGLES, gWall.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);
  glEnable(GL_CULL_FACE);

  // flooded mirror basin at the water level
  Mat4 mirror;
  Mat4Identity(mirror);
  mirror[5] = -1.0f;
  mirror[13] = 2.0f * kWaterLevel;
  Mat4 reflectView, reflectVP;
  Mat4Multiply(reflectView, gCam.view, mirror);
  Mat4Multiply(reflectVP, gCam.proj, reflectView);
  glUseProgram(gFloorProg.handle);
  UploadFrameUniforms(gFloorProg);
  {
    Mat4 model;
    Mat4Identity(model);
    model[13] = kWaterLevel;
    gFloorProg.m4("uModel", model);
    gFloorProg.m4("uViewProj", gCam.viewProj);
  }
  gFloorProg.m4("uReflectVP", reflectVP);
  glBindVertexArray(gFloor.vao);
  glDrawElementsInstanced(GL_TRIANGLES, gFloor.indexCount,
                          GL_UNSIGNED_INT, nullptr, 1);

  // scanner rings and the central beam
  DrawScannerRings(gCam.viewProj);
  DrawBeamCore(gCam.viewProj);

  // the 264 weapons
  glUseProgram(gGunProg.handle);
  UploadFrameUniforms(gGunProg);
  DrawGuns(gCam.viewProj, false);

  // impact splashes on the basin, then the additive beam halo and the rain
  // (both drawn without depth writes)
  DrawGunSplashes(gCam.viewProj, t);
  DrawBeamHalo(gCam.viewProj);
  DrawRain(gCam.viewProj);

  glBindVertexArray(0);
  if (hdr) postproc::End(gPost, gPostSettings, t);
  if (!paused) {
    gGpu.End();
    gGpu.Collect();
  }
  if (gWarmRender) {
    // The hidden warm-up frame has exercised the scene and post pipelines;
    // the loading card is drawn over it next. Do not count it.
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

  gFrameCount++;
  gFrameAccum++;
  gStats.Add(rawDt);
  if (gTimingsVerbose && now - gFpsTimer >= 1.0)
    std::printf("  [timings] scene 1: %d frames in %.2fs, %.2f ms/frame, GPU %.2f ms\n",
                gFrameAccum, now - gFpsTimer,
                1000.0 * (now - gFpsTimer) / (gFrameAccum > 0 ? gFrameAccum : 1),
                gGpu.LastMs());
  if (now - gFpsTimer >= 1.0) {
    double inst = gFrameAccum / (now - gFpsTimer);
    gFps = (int)std::lround(inst);
    gSmoothFps = gSmoothFps > 0.0 ? gSmoothFps * 0.8 + inst * 0.2 : inst;
    gFrameAccum = 0;
    gFpsTimer = now;
    char title[256];
    std::snprintf(title, sizeof(title), "%s - FPS : %d", NAME, gFps);
    SDL_SetWindowTitle(gWindow, title);
  }

  if (gShotTimes.empty() &&
      (now - gStartTime) * 1000.0 >= (double)BENCH_MILLISECONDS) {
    double elapsed = now - gStartTime;
    double fps = (double)gFrameCount / elapsed;
    double score = fps * fps * 2.0;
    std::printf("Benchmark Results - Time : %.1fs, Average FPS : %.1f, Score : %.0f\n",
                elapsed, fps, score);
    gStats.Print("scene 1");
    if (gGpu.Samples() > 0)
      std::printf("GPU timing (scene 1): average %.2f ms/frame, CPU submit %.2f ms/frame\n",
                  gGpu.AverageMs(),
                  1000.0 / (fps > 0.0 ? fps : 1.0) - gGpu.AverageMs());
    std::fflush(stdout);
    runreport::recordSceneResult(0, score, fps, gStats, gGpu, gWindowWidth,
                                 gWindowHeight);
    if (gStandaloneScene) runreport::finalizeRun("scene1", score);
    gFusedOgScore = score;
    gFusedOgFps = fps;
    gResultsElapsed = elapsed;
    gResultsFps = fps;
    gResultsScore = score;
    gResultsShownAt = now;
    gResultsShown = true;
  }
}
// ------------------------------------------------------------------ HUD text
static float TextWidth(const char *text, float scale) {
  return HudFontTextWidth(text, scale);
}

static void RenderText(float x, float y, const char *text, float scale) {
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
  gHudProg.v2("uResolution", (float)gWindowWidth, (float)gWindowHeight);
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
  char line[128];
  std::snprintf(line, sizeof(line), "FPS : %d   SCENE 1   ARMORY OF THE ABYSS", gFps);
  RenderText(16.0f, 14.0f, line, 2.0f);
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
  gSimTime = (double)gSimStart;
  gResultsShown = false;
  gFusedDone = false;
  gFps = 0;
  gSmoothFps = 0.0;
  gFrameCount = 0;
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
  std::snprintf(timeLine, sizeof(timeLine),
                "Time : %.1fs   Average FPS : %.1f", gResultsElapsed, gResultsFps);
  std::snprintf(hint, sizeof(hint), "Scene 1 - Armory of the Abyss");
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

  const float cx = 0.5f * (float)gWindowWidth;
  const float cy = 0.5f * (float)gWindowHeight;
  RenderText(cx - TextWidth(big, 6.0f) * 0.5f, cy - 40.0f, big, 6.0f);
  RenderText(cx - TextWidth(timeLine, 2.0f) * 0.5f, cy + 28.0f, timeLine, 2.0f);
  RenderText(cx - TextWidth(hint, 2.0f) * 0.5f, cy + 58.0f, hint, 2.0f);
  // Narrow windows take a smaller face rather than running off the edge.
  const float frameScale = std::min(
      2.0f, ((float)gWindowWidth - 40.0f) /
                std::max(TextWidth(frameLine, 1.0f), 1.0f));
  RenderText(cx - TextWidth(frameLine, frameScale) * 0.5f, cy + 92.0f,
             frameLine, frameScale);
  const float gpuScale = std::min(
      2.0f, ((float)gWindowWidth - 40.0f) /
                std::max(TextWidth(gpuLine, 1.0f), 1.0f));
  RenderText(cx - TextWidth(gpuLine, gpuScale) * 0.5f, cy + 126.0f,
             gpuLine, gpuScale);
  if (runreport::compareValid()) {
    char cmp[160];
    runreport::formatCompare(cmp, sizeof(cmp));
    const float cmpScale = std::min(
        2.0f, ((float)gWindowWidth - 40.0f) / std::max(TextWidth(cmp, 1.0f), 1.0f));
    RenderText(cx - TextWidth(cmp, cmpScale) * 0.5f, cy + 166.0f, cmp, cmpScale);
  }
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

int GunSceneParseArgs(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--shot-times") && i + 1 < argc) {
      if (!ParseShotTimes(argv[++i])) {
        std::fprintf(stderr, "Bad --shot-times list: %s\n", argv[i]);
        return EXIT_FAILURE;
      }
    } else if (!std::strcmp(argv[i], "--width") && i + 1 < argc) {
      gWindowWidthOverride = std::atoi(argv[++i]);
    } else if (!std::strcmp(argv[i], "--start-time") && i + 1 < argc) {
      gSimStart = (float)std::atof(argv[++i]);
    }
  }
  return EXIT_SUCCESS;
}

void GunSceneSetScreenshot(const char *path) { gScreenshotPath = path; }
void GunSceneSetShotTime(float t) {
  if (gShotTimes.empty()) gShotTimes.push_back(t);
}
void GunSceneSetStandalone(bool standalone) { gStandaloneScene = standalone; }

static void WriteScreenshotPPM(const char *path) {
  const int w = gWindowWidth, h = gWindowHeight;
  std::vector<unsigned char> rgb((size_t)w * h * 3);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
  char resolved[1024];
  if (const char *pct = std::strchr(path, '%')) {
    const char *after = pct + 1;
    if (*after == 'd' || *after == 'i') after++; // accept %d as well as a bare %
    std::snprintf(resolved, sizeof(resolved), "%.*s%zu%s",
                  (int)(pct - path), path, gNextShot, after);
    path = resolved;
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
  std::printf("Screenshot written: %s\n", path);
  std::fflush(stdout);
}

// ------------------------------------------------------ scene entry point
int RunGunScene(bool *gaveUpOut) {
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
    gWindow = SDL_CreateWindow(NAME, SDL_WINDOWPOS_UNDEFINED,
                               SDL_WINDOWPOS_UNDEFINED, winW, winH,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN |
                                   SDL_WINDOW_RESIZABLE |
                                   BenchCreateFullscreenFlag());
    if (!gWindow) {
      // Some drivers expose no 4x-multisample visual at all, and then the
      // window never comes up rather than the context failing: retry once
      // without MSAA before giving up on the scene. (The scene renders into
      // its own MSAA HDR target anyway, so the window samples are only a
      // fallback for the direct-to-window path.)
      if (attempt == 0) {
        std::printf("No multisampled visual (%s) - retrying without MSAA\n",
                    SDL_GetError());
        std::fflush(stdout);
        msaa = false;
        continue;
      }
      std::fprintf(stderr, "Window could not be created! SDL_Error: %s\n",
                   SDL_GetError());
      return EXIT_FAILURE;
    }
    gContext = SDL_GL_CreateContext(gWindow);
    if (gContext) break;
    SDL_DestroyWindow(gWindow);
    gWindow = nullptr;
    msaa = false;
  }
  if (!gContext) {
    std::printf("Electro range scene: OpenGL 3.3 core context unavailable - "
                "skipping this scene\n");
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
  std::printf("Display: %s %dx%d | capture with Win+PrtScr, or --screenshot FILE "
              "(outputs a ppm file)\n",
              gWindowedMode ? "windowed" : "borderless fullscreen", gWindowWidth,
              gWindowHeight);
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
                gpuVendor ? gpuVendor : "(unknown)",
                gpuVersion ? gpuVersion : "(unknown)");
  }

  // The loading card lives in the scene's own GL 3.3 context, so Setup()
  // compiles the shaders and loads the assets while the card is already on
  // screen. Automated captures (--screenshot / --shot-times) skip both the
  // card and the warm-up frame and go straight to the scene.
  const bool skipLoading = gScreenshotPath != nullptr || !gShotTimes.empty();
  loading_card::Renderer loadingCard;
  const bool loadingScreen = !skipLoading && loadingCard.Init();
  const double loadingStart = loading_card::NowSeconds();
  if (loadingScreen) {
    loadingCard.Draw(gWindowWidth, gWindowHeight, 0.35, 1, 3,
                     "ARMORY OF THE ABYSS", 1.00f, 0.62f, 0.28f);
    SDL_GL_SwapWindow(gWindow);
  }

  Setup();

  gStartTime = NowSeconds();
  gFpsTimer = gStartTime;
  gSimTime = (double)gSimStart;
  gResultsShown = false;
  gFusedDone = false;
  gQuit = false;
  gFrameCount = 0;
  gFrameAccum = 0;
  gStats.Reset();
  gGpu.Init();
  gFps = 0;
  gSmoothFps = 0.0;
  benchpause::ResetAll();

  if (loadingScreen) {
    // One real frame at the collapse (splashes active) warms every shader,
    // target and buffer without showing the frame or timing it.
    gWarmRender = true;
    gSimTime = 57.5;
    RenderScene();
    gWarmRender = false;
    glFinish();
    auto onLoadingResize = [](int w, int h) {
      glViewport(0, 0, w, h);
      CreateReflectionTarget(w / 2, h / 2);
    };
    const bool loaded = loading_card::FinishLoading(
        loadingCard, gWindow, gWindowWidth, gWindowHeight, loadingStart,
        1, 3, "ARMORY OF THE ABYSS", 1.00f, 0.62f, 0.28f,
        onLoadingResize);
    loadingCard.Shutdown();
    if (!loaded) {
      SDL_GL_DeleteContext(gContext);
      SDL_DestroyWindow(gWindow);
      SDL_Quit();
      gWindow = nullptr;
      gContext = nullptr;
      return 2;
    }
    gStartTime = NowSeconds();
    gFpsTimer = gStartTime;
    gSimTime = (double)gSimStart;
    gResultsShown = false;
    gFusedDone = false;
    gQuit = false;
    gFrameCount = 0;
    gFrameAccum = 0;
    gStats.Reset();
    gGpu.lastMs = 0.0;
    gGpu.totalMs = 0.0;
    gGpu.samples = 0;
    gGpu.head = 0;
    gGpu.pending = 0;
    gFps = 0;
    gSmoothFps = 0.0;
    benchpause::ResetAll();
    SDL_SetWindowTitle(gWindow, NAME);
  }

  SDL_Event event;
  while (!gQuit && !gFusedDone) {
    while (SDL_PollEvent(&event) != 0) {
      if (event.type == SDL_QUIT) {
        gQuit = true;
      } else if (event.type == SDL_KEYDOWN) {
        if (gResultsShown) {
          if (event.key.keysym.sym == SDLK_ESCAPE) gQuit = true;
        } else {
          benchpause::OnKeyDown(event.key.keysym.sym);
        }
      } else if (event.type == SDL_WINDOWEVENT) {
        if (event.window.event == SDL_WINDOWEVENT_RESIZED) {
          gWindowWidth = event.window.data1;
          gWindowHeight = event.window.data2;
          if (gWindowHeight < 1) gWindowHeight = 1;
          glViewport(0, 0, gWindowWidth, gWindowHeight);
          CreateReflectionTarget(gWindowWidth / 2, gWindowHeight / 2);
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
  gWindow = nullptr;
  gContext = nullptr;
  if (gQuit) return 2;
  return 0;
}

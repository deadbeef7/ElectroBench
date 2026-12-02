// =============================================================================
// ElectroBench -- the Vita's first-launch shader prewarm.
//
// Both scenes compile their programs with SceShaccCg the first time they start,
// and on the console that is the whole of the wait before the first frame: the
// raymarched sea and sky alone keep one core busy for the better part of a
// minute each, and scene 2 pays again the moment scene 1 ends. Nothing was on
// screen while it happened, so a fresh install looked hung for minutes.
//
// This runs the complete set once, before the first scene starts: every stage
// the two scenes and the HDR camera will ask for, in one pass, with a segmented
// bar that fills as each stage finishes. Each compiled program goes straight to
// the shader cache (shader_cache.hxx), so the scenes then link from disk and
// every later launch is instant. Entries already in the cache - including the
// ones packed into the VPK - are checked and skipped, so this screen is a blink
// once the cache is warm.
//
// The compiles are serial by construction: vitaGL compiles inside
// glCompileShader on the GL thread (it creates the GXM program and hands it to
// the shader patcher), and sceShaccCg is a library call that runs on the calling
// core. Two in flight at once would mean two threads inside vitaGL's global
// shader/patcher tables and Sony's compiler, which this port cannot do safely;
// the spare cores go to the scenes' texture and geometry generation instead
// (jobs.hxx), which overlaps this pass.
//
// The stage list below mirrors the compile sites exactly - scene1.cxx Setup,
// scene2.cxx Setup and CreateSunShadowResources, postproc::Init - because a
// stage is cached under a hash of its source and stage type: a source read
// differently here would simply be compiled a second time. Keep them in step.
// =============================================================================

#include <GL/glew.h>
#include <SDL2/SDL.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "../lib/asset_path.hxx"
#include "post.hxx"          // the camera's shader sources
#include "shader_cache.hxx"

void VitaLog(const char *fmt, ...);

namespace prewarm {
namespace {

inline double NowMillis(void) {
  return (double)SDL_GetPerformanceCounter() * 1000.0 /
         (double)SDL_GetPerformanceFrequency();
}

struct Entry {
  std::string src;
  GLenum type;
  const char *label;
  char name[40];  // cache file name: the hash of src + stage
};

inline std::string ReadSource(const std::string &path) {
  FILE *f = std::fopen(path.c_str(), "rb");
  if (!f) return std::string();
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  std::string out;
  if (size > 0) {
    out.resize((size_t)size);
    const size_t got = std::fread(&out[0], 1, out.size(), f);
    out.resize(got);
  }
  std::fclose(f);
  return out;
}

inline void AddFile(std::vector<Entry> *list, const char *path, GLenum type,
                    const char *label) {
  std::string src = ReadSource(resolveAssetPath(path));
  if (src.empty()) {
    VitaLog("prewarm: cannot read %s - skipping it (a scene will report it)", path);
    return;
  }
  Entry e;
  e.src = std::move(src);
  e.type = type;
  e.label = label;
  shadercache::NameFor(e.name, sizeof(e.name), e.src.c_str(), type);
  list->push_back(std::move(e));
}

inline void AddSource(std::vector<Entry> *list, const char *src, GLenum type,
                      const char *label) {
  Entry e;
  e.src = src;
  e.type = type;
  e.label = label;
  shadercache::NameFor(e.name, sizeof(e.name), src, type);
  list->push_back(std::move(e));
}

// Every shader stage the port compiles, in the order the scenes want them.
inline std::vector<Entry> BuildList(void) {
  std::vector<Entry> all;

  // Scene 1 (scene1.cxx Setup).
  AddFile(&all, "shaders/ps14/sea_vert.glsl", GL_VERTEX_SHADER, "scene 1 sea vertex");
  AddFile(&all, "shaders/ps14/sea_frag.glsl", GL_FRAGMENT_SHADER, "scene 1 sea fragment");
  AddFile(&all, "shaders/ps14/sky_vert.glsl", GL_VERTEX_SHADER, "scene 1 sky vertex");
  AddFile(&all, "shaders/ps14/sky_frag.glsl", GL_FRAGMENT_SHADER, "scene 1 sky fragment");
  AddFile(&all, "shaders/ps14/hud_vert.glsl", GL_VERTEX_SHADER, "HUD vertex");
  AddFile(&all, "shaders/ps14/hud_frag.glsl", GL_FRAGMENT_SHADER, "scene 1 HUD fragment");

  // Scene 2 (scene2.cxx Setup, and CreateSunShadowResources for the shadow map).
  AddFile(&all, "shaders/pole/sky_vert.glsl", GL_VERTEX_SHADER, "scene 2 sky vertex");
  AddFile(&all, "shaders/pole/sky_frag.glsl", GL_FRAGMENT_SHADER, "scene 2 sky fragment");
  AddFile(&all, "shaders/pole/object_vert.glsl", GL_VERTEX_SHADER, "scene 2 object vertex");
  AddFile(&all, "shaders/pole/object_frag.glsl", GL_FRAGMENT_SHADER, "scene 2 object fragment");
  AddFile(&all, "shaders/ps14/hud_vert.glsl", GL_VERTEX_SHADER, "HUD vertex");
  AddFile(&all, "shaders/pole/hud_frag.glsl", GL_FRAGMENT_SHADER, "scene 2 HUD fragment");
  AddFile(&all, "shaders/pole/shadow_vert.glsl", GL_VERTEX_SHADER, "sun shadow vertex");
  AddFile(&all, "shaders/pole/shadow_frag.glsl", GL_FRAGMENT_SHADER, "sun shadow fragment");

  // The HDR camera (post.hxx postproc::Init).
  AddSource(&all, postproc::kFullscreenVert, GL_VERTEX_SHADER, "camera fullscreen vertex");
  AddSource(&all, postproc::kDownFrag, GL_FRAGMENT_SHADER, "camera bloom downsample");
  AddSource(&all, postproc::kUpFrag, GL_FRAGMENT_SHADER, "camera bloom upsample");
  AddSource(&all, postproc::kFinalFrag, GL_FRAGMENT_SHADER, "camera composite");

  // One program per source+stage: the HUD vertex shader is shared by both
  // scenes, and compiling it twice would only cost another minute of wait.
  std::vector<Entry> unique;
  for (size_t i = 0; i < all.size(); i++) {
    bool seen = false;
    for (size_t j = 0; j < unique.size(); j++) {
      if (std::strcmp(unique[j].name, all[i].name) == 0) {
        seen = true;
        break;
      }
    }
    if (!seen) unique.push_back(std::move(all[i]));
  }
  return unique;
}

// The progress screen: a dark frame and one segment per stage, filled as the
// stages finish. Everything it needs compiles in milliseconds, and it draws
// with the same #version 100 subset the camera already uses.
struct Bar {
  GLuint prog = 0, vao = 0, vbo = 0;
  GLint centerLoc = -1, halfLoc = -1, colorLoc = -1;
  SDL_Window *window = nullptr;

  static GLuint Compile(GLenum type, const char *src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = GL_FALSE;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    return ok ? sh : 0;
  }

  bool Start(SDL_Window *win) {
    static const char *kVert =
        "#version 100\n"
        "attribute vec2 aPos;\n"
        "uniform vec2 uCenter;\n"
        "uniform vec2 uHalf;\n"
        "void main() { gl_Position = vec4(uCenter + aPos * uHalf, 0.0, 1.0); }\n";
    static const char *kFrag =
        "#version 100\n"
        "precision mediump float;\n"
        "uniform vec4 uColor;\n"
        "void main() { gl_FragColor = uColor; }\n";
    const GLuint vs = Compile(GL_VERTEX_SHADER, kVert);
    const GLuint fs = Compile(GL_FRAGMENT_SHADER, kFrag);
    if (!vs || !fs) {
      if (vs) glDeleteShader(vs);
      if (fs) glDeleteShader(fs);
      return false;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPos");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
      glDeleteProgram(prog);
      prog = 0;
      return false;
    }
    centerLoc = glGetUniformLocation(prog, "uCenter");
    halfLoc = glGetUniformLocation(prog, "uHalf");
    colorLoc = glGetUniformLocation(prog, "uColor");
    static const float kQuad[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
    glBindVertexArray(0);
    window = win;
    return centerLoc >= 0 && halfLoc >= 0 && colorLoc >= 0;
  }

  void Segment(float cx, float cy, float hx, float hy, float r, float g,
               float b) const {
    glUniform2f(centerLoc, cx, cy);
    glUniform2f(halfLoc, hx, hy);
    glUniform4f(colorLoc, r, g, b, 1.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }

  // `done` stages finished; the next one is highlighted while it compiles.
  void Show(int done, int total) {
    if (!prog || total <= 0) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.020f, 0.018f, 0.030f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glUseProgram(prog);
    glBindVertexArray(vao);
    const float x0 = -0.55f, x1 = 0.55f, y = -0.72f, hy = 0.030f;
    const float seg = (x1 - x0) / (float)total;
    const float gap = seg * 0.12f;
    for (int i = 0; i < total; i++) {
      const float sx0 = x0 + (float)i * seg + gap;
      const float sx1 = x0 + (float)(i + 1) * seg - gap;
      if (i < done) {
        Segment((sx0 + sx1) * 0.5f, y, (sx1 - sx0) * 0.5f, hy, 0.95f, 0.55f, 0.16f);
      } else if (i == done) {
        Segment((sx0 + sx1) * 0.5f, y, (sx1 - sx0) * 0.5f, hy, 0.42f, 0.26f, 0.12f);
      } else {
        Segment((sx0 + sx1) * 0.5f, y, (sx1 - sx0) * 0.5f, hy, 0.13f, 0.12f, 0.16f);
      }
    }
    glBindVertexArray(0);
    glUseProgram(0);
    if (window) SDL_GL_SwapWindow(window);
  }

  void Stop(void) {
    if (prog) glDeleteProgram(prog);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);
    prog = 0;
    vbo = vao = 0;
  }
};

// Compiles one stage into the cache. A hit - on the card or in the VPK - is
// loaded and thrown away again: the scenes build the program they need, this
// pass only makes sure the program is on disk.
inline bool CompileEntry(const Entry &e) {
  GLuint sh = glCreateShader(e.type);
  if (shadercache::Load(sh, e.src.c_str(), e.type)) {
    glDeleteShader(sh);
    return true;
  }
  const char *src = e.src.c_str();
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = GL_FALSE;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (ok) {
    shadercache::Save(sh, e.src.c_str(), e.type);
  } else {
    char log[2048] = {0};
    glGetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
    VitaLog("prewarm: %s shader %s failed to compile: %s", 
            e.type == GL_VERTEX_SHADER ? "vertex" : "fragment", e.label, log);
  }
  glDeleteShader(sh);
  return ok != GL_FALSE;
}

}  // namespace

// Runs once per launch, on the first scene's context. Safe to call from either
// scene's start-up: later calls return immediately.
void Run(SDL_Window *window) {
  static bool ran = false;
  if (ran) return;
  ran = true;

  const double started = NowMillis();
  std::vector<Entry> list = BuildList();
  if (list.empty()) {
    VitaLog("prewarm: no shader sources found - the scenes will compile as before");
    return;
  }
  const int total = (int)list.size();
  Bar bar;
  const bool drawing = bar.Start(window);
  if (!drawing) VitaLog("prewarm: progress screen unavailable - compiling silently");
  bar.Show(0, total);
  VitaLog("prewarm: checking %d shader stages", total);

  int failed = 0;
  for (int i = 0; i < total; i++) {
    bar.Show(i, total);
    const double stageStart = NowMillis();
    const bool ok = CompileEntry(list[i]);
    if (!ok) failed++;
    VitaLog("prewarm: %d/%d %s - %s in %.0f ms", i + 1, total, list[i].label,
            ok ? "ready" : "FAILED", NowMillis() - stageStart);
  }
  bar.Show(total, total);
  bar.Stop();
  VitaLog("prewarm: %d stages in %.1f s (%d failed)", total,
          (NowMillis() - started) / 1000.0, failed);
}

}  // namespace prewarm


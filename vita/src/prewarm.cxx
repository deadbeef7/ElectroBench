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

// One program: the two stage sources, the label the bar shows and whether the
// link is made with the camera's aPos binding (post.hxx's fullscreen quad).
struct Prog {
  std::string vs, fs;
  const char *label;
  bool bindPos;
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

inline bool ReadFile(const char *path, std::string *out) {
  *out = ReadSource(resolveAssetPath(path));
  if (out->empty()) {
    VitaLog("prewarm: cannot read %s - skipping it (a scene will report it)", path);
    return false;
  }
  return true;
}

inline void AddFileProgram(std::vector<Prog> *list, const char *vsPath,
                           const char *fsPath, const char *label) {
  Prog p;
  if (!ReadFile(vsPath, &p.vs) || !ReadFile(fsPath, &p.fs)) return;
  p.label = label;
  p.bindPos = false;
  list->push_back(std::move(p));
}

inline void AddSourceProgram(std::vector<Prog> *list, const char *vs,
                             const char *fs, const char *label) {
  Prog p;
  p.vs = vs;
  p.fs = fs;
  p.label = label;
  p.bindPos = true;  // post.hxx binds aPos to 0 before linking
  list->push_back(std::move(p));
}

// Every program the port links, in the order the scenes want them. The pair
// list has to mirror the scenes exactly: the cache key is both stage sources.
inline std::vector<Prog> BuildList(void) {
  std::vector<Prog> all;

  // Scene 1 (scene1.cxx Setup).
  AddFileProgram(&all, "shaders/ps14/sea_vert.glsl", "shaders/ps14/sea_frag.glsl",
                 "scene 1 sea");
  AddFileProgram(&all, "shaders/ps14/sky_vert.glsl", "shaders/ps14/sky_frag.glsl",
                 "scene 1 sky");
  AddFileProgram(&all, "shaders/ps14/hud_vert.glsl", "shaders/ps14/hud_frag.glsl",
                 "scene 1 HUD");

  // Scene 2 (scene2.cxx Setup, and CreateSunShadowResources for the shadow map).
  AddFileProgram(&all, "shaders/pole/shadow_vert.glsl", "shaders/pole/shadow_frag.glsl",
                 "sun shadow");
  AddFileProgram(&all, "shaders/pole/sky_vert.glsl", "shaders/pole/sky_frag.glsl",
                 "scene 2 sky");
  AddFileProgram(&all, "shaders/pole/object_vert.glsl", "shaders/pole/object_frag.glsl",
                 "scene 2 objects");
  AddFileProgram(&all, "shaders/ps14/hud_vert.glsl", "shaders/pole/hud_frag.glsl",
                 "scene 2 HUD");

  // The HDR camera (post.hxx postproc::Init).
  AddSourceProgram(&all, postproc::kFullscreenVert, postproc::kDownFrag,
                   "camera bloom downsample");
  AddSourceProgram(&all, postproc::kFullscreenVert, postproc::kUpFrag,
                   "camera bloom upsample");
  AddSourceProgram(&all, postproc::kFullscreenVert, postproc::kFinalFrag,
                   "camera composite");

  std::vector<Prog> unique;
  for (size_t i = 0; i < all.size(); i++) {
    bool seen = false;
    for (size_t j = 0; j < unique.size(); j++) {
      if (unique[j].vs == all[i].vs && unique[j].fs == all[i].fs) {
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

// Compiles one stage into the stage cache. Textured stages report a miss
// there (see shader_cache.hxx) and are compiled from source every time; the
// program cache below is what makes later launches skip that.
inline GLuint CompileStage(GLenum type, const std::string &src, const char *label) {
  GLuint sh = glCreateShader(type);
  if (shadercache::Load(sh, src.c_str(), type)) return sh;
  const char *text = src.c_str();
  glShaderSource(sh, 1, &text, nullptr);
  glCompileShader(sh);
  GLint ok = GL_FALSE;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048] = {0};
    glGetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
    VitaLog("prewarm: %s stage failed to compile: %s", label, log);
    glDeleteShader(sh);
    return 0;
  }
  shadercache::Save(sh, src.c_str(), type);
  return sh;
}

// Builds one program into the program cache, or restores the whole-program
// blob an earlier launch saved. The blob carries both GXM programs and the
// vertex attribute bindings, which is what the per-stage blobs are missing.
inline bool BuildProgram(const Prog &e, bool *fromCache) {
  if (fromCache) *fromCache = false;
  GLuint prog = glCreateProgram();
  if (prog && shadercache::LoadProgram(prog, e.vs.c_str(), e.fs.c_str())) {
    glDeleteProgram(prog);
    if (fromCache) *fromCache = true;
    return true;
  }
  if (prog) glDeleteProgram(prog);

  GLuint v = CompileStage(GL_VERTEX_SHADER, e.vs, e.label);
  GLuint f = CompileStage(GL_FRAGMENT_SHADER, e.fs, e.label);
  if (!v || !f) {
    if (v) glDeleteShader(v);
    if (f) glDeleteShader(f);
    return false;
  }
  prog = glCreateProgram();
  glAttachShader(prog, v);
  glAttachShader(prog, f);
  if (e.bindPos) glBindAttribLocation(prog, 0, "aPos");
  glLinkProgram(prog);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = GL_FALSE;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (ok) {
    shadercache::SaveProgram(prog, e.vs.c_str(), e.fs.c_str());
  } else {
    char log[2048] = {0};
    glGetProgramInfoLog(prog, sizeof(log) - 1, nullptr, log);
    VitaLog("prewarm: %s program failed to link: %s", e.label, log);
  }
  glDeleteProgram(prog);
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
  std::vector<Prog> list = BuildList();
  if (list.empty()) {
    VitaLog("prewarm: no shader sources found - the scenes will compile as before");
    return;
  }
  const int total = (int)list.size();
  Bar bar;
  const bool drawing = bar.Start(window);
  if (!drawing) VitaLog("prewarm: progress screen unavailable - compiling silently");
  bar.Show(0, total);
  VitaLog("prewarm: checking %d programs", total);

  int failed = 0, fromCache = 0, compiled = 0;
  for (int i = 0; i < total; i++) {
    bar.Show(i, total);
    const double stageStart = NowMillis();
    bool cached = false;
    const bool ok = BuildProgram(list[i], &cached);
    if (!ok) {
      failed++;
    } else if (cached) {
      fromCache++;
    } else {
      compiled++;
    }
    VitaLog("prewarm: %d/%d %s - %s in %.0f ms (%s)", i + 1, total,
            list[i].label, ok ? "ready" : "FAILED", NowMillis() - stageStart,
            cached ? "program cache hit"
                   : ok ? "compiled, saved for the next launch" : "compile failed");
  }
  bar.Show(total, total);
  bar.Stop();
  VitaLog("prewarm: %d programs in %.1f s (%d from the program cache, "
          "%d compiled, %d failed)", total, (NowMillis() - started) / 1000.0,
          fromCache, compiled, failed);
}

}  // namespace prewarm


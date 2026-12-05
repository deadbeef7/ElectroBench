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
#include "font_atlas.hxx"    // the HUD font the bar prints its log with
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
  // The log the bar prints beside itself: the same 8x8 HUD font the scenes
  // draw with, as a white-on-transparent atlas sampled by a plain quad.
  GLuint textProg = 0, textVao = 0, textVbo = 0, fontTex = 0;
  GLint textAtlasLoc = -1, textColorLoc = -1;
  int pxW = 960, pxH = 544;
  std::vector<std::string> logLines;
  std::vector<unsigned char> logFailed;
  std::string status;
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
    SDL_GetWindowSize(win, &pxW, &pxH);
    StartText();
    return centerLoc >= 0 && halfLoc >= 0 && colorLoc >= 0;
  }

  void StartText(void) {
    static const char *kVert =
        "#version 100\n"
        "attribute vec2 aPos;\n"
        "attribute vec2 aUv;\n"
        "varying vec2 vUv;\n"
        "void main() { vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
    static const char *kFrag =
        "#version 100\n"
        "precision mediump float;\n"
        "varying vec2 vUv;\n"
        "uniform sampler2D uAtlas;\n"
        "uniform vec4 uColor;\n"
        "void main() { gl_FragColor = vec4(uColor.rgb, uColor.a * texture2D(uAtlas, vUv).a); }\n";
    const GLuint vs = Compile(GL_VERTEX_SHADER, kVert);
    const GLuint fs = Compile(GL_FRAGMENT_SHADER, kFrag);
    if (!vs || !fs) {
      if (vs) glDeleteShader(vs);
      if (fs) glDeleteShader(fs);
      return;
    }
    textProg = glCreateProgram();
    glAttachShader(textProg, vs);
    glAttachShader(textProg, fs);
    glBindAttribLocation(textProg, 0, "aPos");
    glBindAttribLocation(textProg, 1, "aUv");
    glLinkProgram(textProg);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(textProg, GL_LINK_STATUS, &ok);
    if (!ok) {
      glDeleteProgram(textProg);
      textProg = 0;
      return;
    }
    textAtlasLoc = glGetUniformLocation(textProg, "uAtlas");
    textColorLoc = glGetUniformLocation(textProg, "uColor");
    std::vector<unsigned char> px((size_t)kFontAtlasW * kFontAtlasH * 4);
    FontAtlasFillRGBA(px.data(), px.size());
    glGenTextures(1, &fontTex);
    glBindTexture(GL_TEXTURE_2D, fontTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kFontAtlasW, kFontAtlasH, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenVertexArrays(1, &textVao);
    glGenBuffers(1, &textVbo);
    glBindVertexArray(textVao);
    glBindBuffer(GL_ARRAY_BUFFER, textVbo);
    const GLsizei stride = 4 * (GLsizei)sizeof(float);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride,
                          (void *)(2 * sizeof(float)));
    glBindVertexArray(0);
  }

  void SetStatus(const char *text) { status = text ? text : ""; }

  void AddLine(const std::string &line, bool failed) {
    logLines.push_back(line);
    logFailed.push_back(failed ? 1 : 0);
    if (logLines.size() > 8) {
      logLines.erase(logLines.begin());
      logFailed.erase(logFailed.begin());
    }
  }

  // One run of text, left edge and baseline in clip space, `scale` being the
  // multiple of the atlas' 8x8 glyph cell.
  void Text(float x, float y, float scale, const char *text, float r, float g,
            float b) {
    if (!textProg || !fontTex || !text) return;
    static std::vector<float> buf;
    buf.clear();
    const float gw = 2.0f * (float)kFontAtlasCell * scale / (float)pxW;
    const float gh = 2.0f * (float)kFontAtlasCell * scale / (float)pxH;
    float pen = x;
    for (const char *p = text; *p; p++) {
      const unsigned char c = (unsigned char)*p;
      if (!FontAtlasHasGlyph(c)) {
        pen += gw * 0.75f;
        continue;
      }
      float uv[4];
      FontAtlasGlyphUV(c, uv);
      // Clip-space y grows upward while the atlas' first row is the top of the
      // glyph, so the top edge of the quad takes v0 and the bottom takes v1.
      // (The scene HUDs raster in pixel space, y down, and so map them the
      // other way round.)
      const float u0 = uv[0], v0 = uv[1], u1 = uv[2], v1 = uv[3];
      const float x0 = pen, x1 = pen + gw, y0 = y, y1 = y + gh;
      const float quad[24] = {
          x0, y0, u0, v1, x1, y0, u1, v1, x1, y1, u1, v0,
          x0, y0, u0, v1, x1, y1, u1, v0, x0, y1, u0, v0,
      };
      buf.insert(buf.end(), quad, quad + 24);
      pen += gw;
    }
    if (buf.empty()) return;
    glUseProgram(textProg);
    glUniform1i(textAtlasLoc, 0);
    glUniform4f(textColorLoc, r, g, b, 1.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, fontTex);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(textVao);
    glBindBuffer(GL_ARRAY_BUFFER, textVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(buf.size() * sizeof(float)),
                 buf.data(), GL_DYNAMIC_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(buf.size() / 4));
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glUseProgram(0);
  }

  void DrawLog(void) {
    if (!textProg) return;
    Text(-0.90f, 0.76f, 2.0f, "ELECTROBENCH - COMPILING SHADERS", 0.75f,
         0.74f, 0.80f);
    if (!status.empty()) {
      Text(-0.90f, 0.62f, 1.7f, status.c_str(), 0.95f, 0.55f, 0.16f);
    }
    const float lineH = 2.0f * (float)kFontAtlasCell * 1.4f / (float)pxH;
    float y = 0.46f;
    for (size_t i = 0; i < logLines.size(); i++) {
      const bool bad = logFailed[i] != 0;
      Text(-0.90f, y, 1.4f, logLines[i].c_str(), bad ? 0.95f : 0.62f,
           bad ? 0.32f : 0.63f, bad ? 0.28f : 0.68f);
      y -= lineH * 1.6f;
    }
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
    DrawLog();
    if (window) SDL_GL_SwapWindow(window);
  }

  void Stop(void) {
    if (prog) glDeleteProgram(prog);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);
    if (textProg) glDeleteProgram(textProg);
    if (textVbo) glDeleteBuffers(1, &textVbo);
    if (textVao) glDeleteVertexArrays(1, &textVao);
    if (fontTex) glDeleteTextures(1, &fontTex);
    prog = 0;
    vbo = vao = 0;
    textProg = textVbo = textVao = fontTex = 0;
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
  if (GLuint c = shadercache::MemLoadProgram(e.vs.c_str(), e.fs.c_str())) {
    if (fromCache) *fromCache = true;
    return true;
  }
  GLuint prog = glCreateProgram();
  if (prog && shadercache::LoadProgram(prog, e.vs.c_str(), e.fs.c_str())) {
    shadercache::MemSaveProgram(e.vs.c_str(), e.fs.c_str(), prog);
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
    shadercache::MemSaveProgram(e.vs.c_str(), e.fs.c_str(), prog);
  } else {
    char log[2048] = {0};
    glGetProgramInfoLog(prog, sizeof(log) - 1, nullptr, log);
    VitaLog("prewarm: %s program failed to link: %s", e.label, log);
    glDeleteProgram(prog);
  }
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
  char line[160];
  for (int i = 0; i < total; i++) {
    std::snprintf(line, sizeof(line), "%d/%d  %s...", i + 1, total,
                  list[i].label);
    bar.SetStatus(line);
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
    std::snprintf(line, sizeof(line), "%d/%d %s - %s (%.0f ms)", i + 1, total,
                  list[i].label,
                  cached ? "cache hit" : ok ? "compiled" : "FAILED",
                  NowMillis() - stageStart);
    bar.AddLine(line, !ok);
  }
  std::snprintf(line, sizeof(line), "done - %d from cache, %d compiled, %d failed",
                fromCache, compiled, failed);
  bar.SetStatus(line);
  bar.Show(total, total);
  bar.Stop();
  VitaLog("prewarm: %d programs in %.1f s (%d from the program cache, "
          "%d compiled, %d failed)", total, (NowMillis() - started) / 1000.0,
          fromCache, compiled, failed);
}

}  // namespace prewarm


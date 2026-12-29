// ElectroBench - loading card drawn inside the GL 3.3 scene context.
//
// The card is shown by each scene before its benchmark starts. Setup() runs
// while the first card frame is on screen, and one warm-up frame of the real
// scene is rendered under it before the card finishes. The loading wait cannot
// be skipped with a key; only closing the window ends it early.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <GL/glew.h>
#include <SDL2/SDL.h>

#include "hud_font.hxx"
#include "card_font.hxx"

namespace loading_card {

inline constexpr double kSeconds = 5.0;

inline double NowSeconds() {
  return (double)SDL_GetPerformanceCounter() /
         (double)SDL_GetPerformanceFrequency();
}

inline float TextWidthRaw(const char *text, float px, float tracking) {
  const float s = px / (float)kCardFontPx;
  float w = 0.0f;
  for (const char *p = text; *p; ++p) {
    const unsigned char c = (unsigned char)*p;
    w += CardFontHasGlyph(c) ? CardFontAdvance(c)
                             : (float)kCardFontPx * 0.40f;
    if (p[1]) w += tracking * (float)kCardFontPx;
  }
  return w * s;
}

inline float FitPx(const char *text, float px, float maxWidth) {
  const float w = TextWidthRaw(text, px, 0.0f);
  if (w <= 0.0f || w <= maxWidth) return px;
  return px * (maxWidth / w);
}

struct Renderer {
  GLuint prog = 0;
  GLuint vao = 0, vbo = 0, ebo = 0, instVbo = 0;
  GLuint whiteTex = 0, fontTex = 0;
  GLint locResolution = -1, locTex = -1;
  size_t instCapacity = 0;
  std::vector<float> solids, glyphs, overlay;

  GLuint CompileShader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      char log[1024];
      glGetShaderInfoLog(s, (GLsizei)sizeof(log), nullptr, log);
      std::fprintf(stderr, "Loading card shader error: %s\n", log);
      glDeleteShader(s);
      return 0;
    }
    return s;
  }

  bool Init() {
    static const char *kVert =
        "#version 330 core\n"
        "layout(location=0) in vec2 aPos;\n"
        "layout(location=1) in vec2 aUV;\n"
        "layout(location=2) in vec4 iRect;\n"
        "layout(location=3) in vec4 iColor;\n"
        "layout(location=4) in vec4 iUV;\n"
        "uniform vec2 uResolution;\n"
        "out vec2 vUV;\n"
        "out vec4 vColor;\n"
        "void main() {\n"
        "  vec2 px = mix(iRect.xy, iRect.zw, aPos);\n"
        "  vec2 ndc = vec2(px.x / uResolution.x * 2.0 - 1.0,\n"
        "                  1.0 - px.y / uResolution.y * 2.0);\n"
        "  gl_Position = vec4(ndc, 0.0, 1.0);\n"
        "  vUV = iUV.xy + aUV * (iUV.zw - iUV.xy);\n"
        "  vColor = iColor;\n"
        "}\n";
    static const char *kFrag =
        "#version 330 core\n"
        "in vec2 vUV;\n"
        "in vec4 vColor;\n"
        "uniform sampler2D uTex;\n"
        "out vec4 fragColor;\n"
        "void main() {\n"
        "  float a = texture(uTex, vUV).a;\n"
        "  fragColor = vec4(vColor.rgb, vColor.a * a);\n"
        "}\n";
    GLuint vs = CompileShader(GL_VERTEX_SHADER, kVert);
    GLuint fs = CompileShader(GL_FRAGMENT_SHADER, kFrag);
    if (!vs || !fs) {
      if (vs) glDeleteShader(vs);
      if (fs) glDeleteShader(fs);
      return false;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
      char log[1024];
      glGetProgramInfoLog(prog, (GLsizei)sizeof(log), nullptr, log);
      std::fprintf(stderr, "Loading card program link error: %s\n", log);
      glDeleteProgram(prog);
      prog = 0;
      return false;
    }
    locResolution = glGetUniformLocation(prog, "uResolution");
    locTex = glGetUniformLocation(prog, "uTex");

    fontTex = LoadHudFontTexture();
    glGenTextures(1, &whiteTex);
    glBindTexture(GL_TEXTURE_2D, whiteTex);
    const unsigned char white[4] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    static const float kQuad[16] = {0.0f, 0.0f, 0.0f, 0.0f,
                                    1.0f, 0.0f, 1.0f, 0.0f,
                                    1.0f, 1.0f, 1.0f, 1.0f,
                                    0.0f, 1.0f, 0.0f, 1.0f};
    static const unsigned int kIdx[6] = {0, 1, 2, 0, 2, 3};
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ebo);
    glGenBuffers(1, &instVbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kIdx), kIdx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          (void *)(2 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, instVbo);
    instCapacity = 128 * 12 * sizeof(float);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)instCapacity, nullptr,
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float),
                          (void *)0);
    glVertexAttribDivisor(2, 1);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float),
                          (void *)(4 * sizeof(float)));
    glVertexAttribDivisor(3, 1);
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float),
                          (void *)(8 * sizeof(float)));
    glVertexAttribDivisor(4, 1);
    glBindVertexArray(0);
    return true;
  }

  void Shutdown() {
    if (instVbo) glDeleteBuffers(1, &instVbo);
    if (ebo) glDeleteBuffers(1, &ebo);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (vao) glDeleteVertexArrays(1, &vao);
    if (whiteTex) glDeleteTextures(1, &whiteTex);
    if (fontTex) glDeleteTextures(1, &fontTex);
    if (prog) glDeleteProgram(prog);
    instVbo = ebo = vbo = vao = whiteTex = fontTex = prog = 0;
  }

  static void PushInstance(std::vector<float> &out, float x0, float y0,
                           float x1, float y1, float r, float g, float b,
                           float a, float u0, float v0, float u1, float v1) {
    out.push_back(x0); out.push_back(y0); out.push_back(x1); out.push_back(y1);
    out.push_back(r);  out.push_back(g);  out.push_back(b);  out.push_back(a);
    out.push_back(u0); out.push_back(v0); out.push_back(u1); out.push_back(v1);
  }

  void PushRect(std::vector<float> &out, float x, float y, float w, float h,
                float r, float g, float b, float a) {
    PushInstance(out, x, y, x + w, y + h, r, g, b, a, 0.0f, 0.0f, 1.0f, 1.0f);
  }

  void PushText(std::vector<float> &out, float x, float yTop,
                const char *text, float px, float tracking, float r, float g,
                float b, float a) {
    const float s = px / (float)kCardFontPx;
    float pen = x;
    for (const char *p = text; *p; ++p) {
      const unsigned char c = (unsigned char)*p;
      if (!CardFontHasGlyph(c)) {
        pen += (float)kCardFontPx * 0.40f * s;
        continue;
      }
      float uv[4];
      CardFontGlyphUV(c, uv);
      const float x0 = pen - (float)kCardFontPadX * s;
      const float x1 = x0 + (float)kCardFontCellW * s;
      const float y0 = yTop;
      const float y1 = yTop + (float)kCardFontCellH * s;
      PushInstance(out, x0, y0, x1, y1, r, g, b, a, uv[0], uv[1], uv[2], uv[3]);
      pen += CardFontAdvance(c) * s;
      if (p[1]) pen += tracking * px;
    }
  }

  void DrawBatch(const std::vector<float> &data, GLuint tex) {
    if (data.empty()) return;
    const size_t bytes = data.size() * sizeof(float);
    glBindBuffer(GL_ARRAY_BUFFER, instVbo);
    if (bytes > instCapacity) {
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, data.data(),
                   GL_DYNAMIC_DRAW);
      instCapacity = bytes;
    } else {
      glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, data.data());
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUseProgram(prog);
    glUniform1i(locTex, 0);
    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr,
                            (GLsizei)(data.size() / 12));
  }

  void Draw(int w, int h, double elapsed, int sceneNo, int sceneCount,
            const char *title, float ar, float ag, float ab) {
    if (!prog || w <= 0 || h <= 0) return;
    const float W = (float)w, H = (float)h;
    const float cx = 0.5f * W, cy = 0.5f * H;
    const float progFrac = (float)std::fmin(
        std::fmax(elapsed / kSeconds, 0.0), 1.0);

    solids.clear();
    glyphs.clear();
    overlay.clear();

    // Vertical gradient with a faint tint of the coming scene at the top.
    const int kStrips = 24;
    const float topR = 0.018f + ar * 0.012f;
    const float topG = 0.022f + ag * 0.012f;
    const float topB = 0.038f + ab * 0.012f;
    for (int i = 0; i < kStrips; i++) {
      const float t0 = (float)i / (float)kStrips;
      const float t1 = (float)(i + 1) / (float)kStrips;
      const float tm = 0.5f * (t0 + t1);
      PushRect(solids, 0.0f, t0 * H, W, (t1 - t0) * H,
               topR + (0.006f - topR) * tm,
               topG + (0.008f - topG) * tm,
               topB + (0.014f - topB) * tm, 1.0f);
    }

    char tag[48], status[64];
    std::snprintf(tag, sizeof(tag), "SCENE %d / %d", sceneNo, sceneCount);
    std::snprintf(status, sizeof(status), "LOADING %d%%",
                  (int)(progFrac * 100.0f));

    PushText(glyphs,
             cx - TextWidthRaw("ELECTROBENCH", 20.0f, 0.22f) * 0.5f,
             cy - 168.0f, "ELECTROBENCH", 20.0f, 0.22f,
             0.42f, 0.54f, 0.64f, 1.0f);
    PushText(glyphs, cx - TextWidthRaw(tag, 21.0f, 0.12f) * 0.5f,
             cy - 128.0f, tag, 21.0f, 0.12f, ar, ag, ab, 1.0f);
    const float titlePx = FitPx(title, 68.0f, 0.86f * W);
    PushText(glyphs,
             cx - TextWidthRaw(title, titlePx, 0.03f) * 0.5f,
             cy - 96.0f, title, titlePx, 0.03f,
             0.88f, 0.94f, 0.99f, 1.0f);

    // Progress track and accent fill.
    const float barW = W * 0.5f < 560.0f ? W * 0.5f : 560.0f;
    const float barX = cx - barW * 0.5f, barY = cy + 36.0f, barH = 6.0f;
    PushRect(solids, barX, barY, barW, barH,
             0.10f, 0.13f, 0.17f, 1.0f);
    const float fillW = barW * progFrac;
    if (fillW > 0.0f)
      PushRect(solids, barX, barY, fillW, barH, ar, ag, ab, 0.95f);

    PushText(glyphs, cx - TextWidthRaw(status, 17.0f, 0.10f) * 0.5f,
             cy + 58.0f, status, 17.0f, 0.10f,
             0.50f, 0.62f, 0.72f, 1.0f);

    // Ease in from black and out to black so the cut to the scene is soft.
    float fade = 0.0f;
    if (elapsed < 0.30) fade = 1.0f - (float)(elapsed / 0.30);
    const double left = kSeconds - elapsed;
    if (left < 0.30) fade = 1.0f - (float)(left / 0.30);
    if (fade > 1.0f) fade = 1.0f;
    if (fade > 0.0f) PushRect(overlay, 0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, fade);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.006f, 0.008f, 0.014f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glBindVertexArray(vao);
    glUseProgram(prog);
    glUniform2f(locResolution, W, H);
    DrawBatch(solids, whiteTex);
    DrawBatch(glyphs, fontTex);
    DrawBatch(overlay, whiteTex);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glActiveTexture(GL_TEXTURE0);
  }
};

// Draws the loading card until its five seconds are over. The wait is fixed:
// ESC, Enter and Space are consumed and ignored. Only closing the window ends
// it early. `startTime` is the loading_card::NowSeconds() value from when the
// first card frame went up, so Setup and the warm-up frame count toward it.
template <typename ResizeFn>
inline bool FinishLoading(Renderer &renderer, SDL_Window *win, int &w, int &h,
                          double startTime, int sceneNo, int sceneCount,
                          const char *title, float ar, float ag, float ab,
                          ResizeFn onResize) {
  bool quit = false;
  for (;;) {
    SDL_Event event;
    while (SDL_PollEvent(&event) != 0) {
      if (event.type == SDL_QUIT) {
        quit = true;
      } else if (event.type == SDL_WINDOWEVENT &&
                 event.window.event == SDL_WINDOWEVENT_RESIZED) {
        w = event.window.data1;
        h = event.window.data2;
        if (h < 1) h = 1;
        onResize(w, h);
      }
      // Keyboard events are ignored here: the loading card cannot be skipped.
    }
    if (quit) return false;
    const double elapsed = NowSeconds() - startTime;
    renderer.Draw(w, h, elapsed, sceneNo, sceneCount, title, ar, ag, ab);
    SDL_GL_SwapWindow(win);
    if (elapsed >= kSeconds) break;
    SDL_Delay(1);
  }
  // Drop keys pressed during loading so they cannot open the pause menu.
  SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
  return true;
}

} // namespace loading_card

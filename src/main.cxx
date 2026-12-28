// ElectroBench -- the harness.
//
// This file owns the command line, the three scene entry points and the final
// results screen. It contains no scene geometry any more: scene 1 now lives in
// src/scene1.cxx (OpenGL 3.3 core, like scenes 2-3), which is why the only
// fixed-function code left here is the results card, drawn in its own small
// OpenGL 2.1 compatibility context after the three scenes have finished.

#include "../lib/asset_path.hxx"
#include "../lib/hardware.hxx"
#include "../lib/runreport.hxx"
#include "../lib/benchpause.hxx"
#include "../lib/util.hxx" // owns the lodepng definitions the scenes decode with
#include "../lib/card_font.hxx"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <GL/glew.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>
#ifndef SDL_GL_SAMPLES
#define SDL_GL_SAMPLES SDL_GL_MULTISAMPLESAMPLES
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

SDL_Window *window;
SDL_GLContext glContext;

const char *gShotPath = nullptr;
float gShotTime = 3.0f;
int gWinW = 1280, gWinH = 720;
bool gWindowedMode = false;

// -------------------------------------------------------------- window setup
// Asking for borderless fullscreen in SDL_CreateWindow is the path the display
// server presents cleanly: a window born fullscreen never shows a torn frame,
// where one switched over while the scene is already drawing can.
// macOS only applies that flag to the first window a process creates. The
// benchmark destroys the scene-1 window and opens fresh ones for scenes 2 and 3,
// and those kept the fullscreen bit while staying at their 1280x720 creation
// size, so they came up windowed. Later Apple windows are therefore created as
// ordinary windows and switched over after their GL context exists, which macOS
// does honour. Scene 1 keeps the create-fullscreen path: switching it afterwards
// is what used to make it tear.
static bool gCreatedFirstWindow = false;

Uint32 BenchCreateFullscreenFlag() {
  if (gWindowedMode) return 0u;
#if defined(__APPLE__)
  if (!gCreatedFirstWindow) {
    gCreatedFirstWindow = true;
    return (Uint32)SDL_WINDOW_FULLSCREEN_DESKTOP;
  }
  return 0u;
#else
  return (Uint32)SDL_WINDOW_FULLSCREEN_DESKTOP;
#endif
}

void BenchApplyDesktopFullscreen(SDL_Window *win) {
  if (!win || gWindowedMode) return;
  if (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) {
#if defined(__APPLE__)
    // The flag alone is not enough here: macOS sets it on windows it never
    // stretched. Only a window that really covers its display is done.
    int w = 0, h = 0;
    const int display = SDL_GetWindowDisplayIndex(win);
    SDL_Rect bounds;
    if (display < 0 || SDL_GetDisplayBounds(display, &bounds) != 0) return;
    SDL_GetWindowSize(win, &w, &h);
    if (w >= bounds.w && h >= bounds.h) return;
    SDL_SetWindowFullscreen(win, 0);  // leave the mode it only thinks it is in
#else
    return;
#endif
  }
#if defined(__APPLE__)
  const int attempts = 2;
#else
  const int attempts = 1;
#endif
  for (int attempt = 0; attempt < attempts; attempt++) {
    if (attempt > 0) {
      SDL_ShowWindow(win);
      SDL_PumpEvents();
    }
    if (SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP) != 0) {
      std::fprintf(stderr, "ElectroBench: could not enter borderless fullscreen: %s\n",
                   SDL_GetError());
      return;
    }
    const Uint32 deadline = SDL_GetTicks() + 1000;
    for (;;) {
#if defined(__APPLE__)
      int w = 0, h = 0;
      SDL_GetWindowSize(win, &w, &h);
      const int display = SDL_GetWindowDisplayIndex(win);
      SDL_Rect bounds;
      const bool stretched = display >= 0 &&
                             SDL_GetDisplayBounds(display, &bounds) == 0 &&
                             w >= bounds.w && h >= bounds.h;
      if (stretched) return;
#else
      const Uint32 flags = SDL_GetWindowFlags(win);
      if (flags & SDL_WINDOW_FULLSCREEN) return;
#endif
      if (SDL_GetTicks() >= deadline) break;
      SDL_PumpEvents();
      SDL_Delay(2);
    }
  }
}

// ------------------------------------------------------------- scene entry
int RunGunScene(bool *gaveUpOut);              // scene 1 (GL 3.3 range)
extern double gFusedOgScore;                   // scene 1's final score
extern double gFusedOgFps;
int  GunSceneParseArgs(int argc, char **argv);
void GunSceneSetScreenshot(const char *path);
void GunSceneSetShotTime(float t);
void GunSceneSetStandalone(bool standalone);

int RunOceanScene(bool *gaveUpOut);            // scene 2 (GL 3.3 ocean)
extern double gFusedTideScore;
extern double gFusedTideFps;
int  OceanSceneParseArgs(int argc, char **argv);
void OceanSceneSetScreenshot(const char *path);
void OceanSceneSetShotTime(float t);
void OceanSceneSetStandalone(bool standalone);

int RunPoleScene(bool *gaveUpOut);             // scene 3 (GL 3.3 power lines)
extern double gFusedPoleScore;
extern double gFusedPoleFps;
int  PoleSceneParseArgs(int argc, char **argv);
void PoleSceneSetScreenshot(const char *path);
void PoleSceneSetShotTime(float t);
void PoleSceneSetStandalone(bool standalone);

bool gTimingsVerbose = false; // read by every scene (see lib/framestats.hxx)

static bool gResultsOnly = false;
static bool gSceneOnly = false;
static bool gPoleOnly = false;
static bool gOgOnly = false;
static bool gFusedTideRan = false;
static bool gFusedPoleRan = false;

// ------------------------------------------------------------------ results
// Results card and loading screen text: the anti-aliased Michroma atlas in
// assets/fonts/mw2_card.png (metrics in lib/card_font.hxx). The GL 3.3
// scenes draw their HUDs from the same atlas (lib/hud_font.hxx); only the GL
// calls differ, because these windows use the GL 2.1 fixed-function path.
static bool gCardFontInit = false;
static GLuint gCardFontTex = 0;

static void EnsureCardFontTexture() {
  if (gCardFontInit) return;
  gCardFontInit = true;
  const std::string resolved = resolveAssetPath("assets/fonts/mw2_card.png");
  std::vector<unsigned char> bytes;
  if (!readAssetBinary(resolved, bytes)) return;
  unsigned char *rgba = nullptr;
  unsigned w = 0, h = 0;
  const unsigned err = lodepng_decode_memory(&rgba, &w, &h, bytes.data(),
                                             bytes.size(), LCT_RGBA, 8);
  if (err != 0 || !rgba) return;
  if ((int)w == kCardFontW && (int)h == kCardFontH) {
    glGenTextures(1, &gCardFontTex);
    glBindTexture(GL_TEXTURE_2D, gCardFontTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint wrapMode = GLEW_VERSION_1_2 ? GL_CLAMP_TO_EDGE : GL_CLAMP;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapMode);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapMode);
  }
  std::free(rgba);
}

// yTop is the top of the glyph cell; tracking is extra space after each glyph
// as a fraction of the pixel size.
static void CardTextRaw(float x, float yTop, const char *text, float px,
                        float tracking) {
  EnsureCardFontTexture();
  if (!gCardFontTex || px <= 0.0f) return;
  const float s = px / (float)kCardFontPx;
  glEnable(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, gCardFontTex);
  glBegin(GL_QUADS);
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
    glTexCoord2f(uv[0], uv[1]); glVertex2f(x0, y0);
    glTexCoord2f(uv[2], uv[1]); glVertex2f(x1, y0);
    glTexCoord2f(uv[2], uv[3]); glVertex2f(x1, y1);
    glTexCoord2f(uv[0], uv[3]); glVertex2f(x0, y1);
    pen += CardFontAdvance(c) * s;
    if (p[1]) pen += tracking * px;
  }
  glEnd();
}

static float CardTextWidthRaw(const char *text, float px, float tracking) {
  const float s = px / (float)kCardFontPx;
  float w = 0.0f;
  for (const char *p = text; *p; ++p) {
    const unsigned char c = (unsigned char)*p;
    w += CardFontHasGlyph(c) ? CardFontAdvance(c) : (float)kCardFontPx * 0.40f;
    if (p[1]) w += tracking * (float)kCardFontPx;
  }
  return w * s;
}

static void CardText(float x, float yTop, const char *text, float px) {
  CardTextRaw(x, yTop, text, px, 0.0f);
}

static float CardTextWidth(const char *text, float px) {
  return CardTextWidthRaw(text, px, 0.0f);
}

// Top y for a text line whose capital letters are centred on capCentreY.
static float CardYCaps(float capCentreY, float px) {
  return capCentreY -
         ((float)kCardFontBaseline - 0.5f * (float)kCardFontCap) * px /
             (float)kCardFontPx;
}

// Shrinks the pixel size only as far as needed to keep the line inside maxWidth.
static float CardFitPx(const char *text, float px, float maxWidth) {
  const float w = CardTextWidth(text, px);
  if (w <= 0.0f || w <= maxWidth) return px;
  return px * (maxWidth / w);
}

static double NowSeconds() {
  return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

static void FillRect(float x, float y, float w, float h, float r, float g,
                     float b, float a) {
  glDisable(GL_TEXTURE_2D);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glColor4f(r, g, b, a);
  glBegin(GL_QUADS);
  glVertex2f(x, y);
  glVertex2f(x + w, y);
  glVertex2f(x + w, y + h);
  glVertex2f(x, y + h);
  glEnd();
}

struct ResultsRow {
  const char *label;
  double score;
  double fps;
  bool ran;
  float r, g, b;
};

static void DrawFrameGraph(float x, float y, float w, float h,
                           const std::vector<float> &frames, float cr, float cg,
                           float cb) {
  FillRect(x, y, w, h, 0.055f, 0.070f, 0.100f, 1.0f);
  if (frames.empty() || w < 2.0f || h < 2.0f) return;
  double sum = 0.0;
  for (float f : frames) sum += f;
  const double avgMs = (sum / (double)frames.size()) * 1000.0;
  double ymax = avgMs * 3.0;
  if (ymax < 1.0) ymax = 1.0;
  const int cols = (int)w;
  const size_t n = frames.size();
  for (int c = 0; c < cols; c++) {
    size_t a = (size_t)((double)c * (double)n / (double)cols);
    size_t b = (size_t)((double)(c + 1) * (double)n / (double)cols);
    if (b <= a) b = a + 1;
    if (b > n) b = n;
    if (a >= n) break;
    double slice = 0.0;
    size_t cnt = 0;
    for (size_t k = a; k < b; k++) {
      slice += frames[k];
      cnt++;
    }
    if (cnt == 0) continue;
    double frac = ((slice / (double)cnt) * 1000.0) / ymax;
    if (frac > 1.0) frac = 1.0;
    if (frac < 0.0) frac = 0.0;
    float bh = (float)(frac * h);
    if (bh < 0.5f) bh = 0.5f;
    FillRect(x + (float)c, y + h - bh, 1.0f, bh, cr, cg, cb, 0.85f);
  }
  double avgFrac = avgMs / ymax;
  if (avgFrac > 1.0) avgFrac = 1.0;
  FillRect(x, y + h - (float)(avgFrac * h), w, 1.0f, 1.0f, 1.0f, 1.0f, 0.30f);
  char lbl[48];
  std::snprintf(lbl, sizeof(lbl), "0..%.0f ms", ymax);
  glColor4f(0.45f, 0.55f, 0.65f, 0.9f);
  CardText(x + 6.0f, y + 3.0f, lbl, 12.0f);
}

static void RenderResults(bool savedFlash, const char *savedFile) {
  // Windows CI runs on the built-in GDI OpenGL 1.1 driver. Skip the calls
  // that need GL 1.2/1.3/2.0 there so the card still renders instead of
  // calling a null entry point.
  if (GLEW_VERSION_2_0) glUseProgram(0);
  glMatrixMode(GL_PROJECTION);
  glPushMatrix();
  glLoadIdentity();
  glOrtho(0.0, (double)gWinW, (double)gWinH, 0.0, -1.0, 1.0);
  glMatrixMode(GL_MODELVIEW);
  glPushMatrix();
  glLoadIdentity();

  glDisable(GL_DEPTH_TEST);
  glDisable(GL_LIGHTING);

  if (GLEW_VERSION_1_3) glActiveTexture(GL_TEXTURE0);
  glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDisable(GL_TEXTURE_2D);

  glClearColor(0.012f, 0.012f, 0.022f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  ResultsRow rows[3] = {
      {"Scene 1  Abyss", gFusedOgScore, gFusedOgFps,
       gFusedOgScore > 0.0, 1.00f, 0.62f, 0.28f},
      {"Scene 2  Dusk", gFusedTideScore, gFusedTideFps,
       gFusedTideRan, 0.36f, 0.76f, 1.00f},
      {"Scene 3  Lain", gFusedPoleScore, gFusedPoleFps,
       gFusedPoleRan, 0.95f, 0.78f, 0.46f},
  };

  int scenesRan = 0;
  double sum = 0.0, maxScore = 1.0;
  for (const ResultsRow &row : rows) {
    if (!row.ran) continue;
    scenesRan++;
    sum += row.score;
    if (row.score > maxScore) maxScore = row.score;
  }

  char big[96], hint[128], explain[160], explain2[160];
  if (scenesRan > 1) {
    std::snprintf(big, sizeof(big), "AVERAGE SCORE : %.0f", sum / scenesRan);
  } else {
    double only = 0.0;
    for (const ResultsRow &row : rows) {
      if (row.ran) only = row.score;
    }
    std::snprintf(big, sizeof(big), "SCORE : %.0f", only);
  }
  std::snprintf(hint, sizeof(hint), "S  save results image      ESC  exit");
  std::snprintf(explain, sizeof(explain),
                "Score = average FPS x average FPS x 2: twice the frames per second, "
                "squared.");
  std::snprintf(explain2, sizeof(explain2),
                "Higher is better. Compare runs at the same resolution; 1%% low "
                "and GPU times print to the console.");

  const float cx = 0.5f * (float)gWinW;
  const float cy = 0.5f * (float)gWinH;

  // The card is laid out as one centred block: title, score, two explanation
  // lines, the three score rows, then the key hint. Keeping the block centred
  // keeps the margins balanced at any window height.
  const float blockH = 500.0f;
  const float top = cy - 0.5f * blockH;

  const float titleTrack = 0.16f;
  glColor4f(0.44f, 0.58f, 0.68f, 1.0f);
  CardTextRaw(cx - CardTextWidthRaw("ELECTROBENCH", 34.0f, titleTrack) * 0.5f,
              top - 6.0f, "ELECTROBENCH", 34.0f, titleTrack);
  glColor4f(0.72f, 0.93f, 1.0f, 1.0f);
  const float bigPx = CardFitPx(big, 58.0f, 0.88f * (float)gWinW);
  CardText(cx - CardTextWidth(big, bigPx) * 0.5f, top + 36.0f, big, bigPx);

  if (runreport::compareValid()) {
    char cmp[160];
    runreport::formatCompare(cmp, sizeof(cmp));
    const bool up = runreport::compareDeltaPct() >= 0.0;
    glColor4f(up ? 0.50f : 0.95f, up ? 0.88f : 0.52f, up ? 0.58f : 0.52f, 1.0f);
    const float cmpPx = CardFitPx(cmp, 19.0f, 0.88f * (float)gWinW);
    CardText(cx - CardTextWidth(cmp, cmpPx) * 0.5f, top + 92.0f, cmp, cmpPx);
  }

  glColor4f(0.48f, 0.60f, 0.70f, 1.0f);
  const float explainPx = CardFitPx(explain, 17.0f, 0.90f * (float)gWinW);
  const float explain2Px = CardFitPx(explain2, 17.0f, 0.90f * (float)gWinW);
  CardText(cx - CardTextWidth(explain, explainPx) * 0.5f, top + 118.0f,
           explain, explainPx);
  CardText(cx - CardTextWidth(explain2, explain2Px) * 0.5f, top + 146.0f,
           explain2, explain2Px);

  const float labelX = cx - 398.0f;
  const float barX = cx - 82.0f;
  const float barW = 260.0f;
  const float barH = 18.0f;
  const float valueX = barX + barW + 26.0f;
  const float rowPx = 22.0f;
  for (int i = 0; i < 3; i++) {
    const float y = top + 180.0f + (float)i * 46.0f;
    const float rowTextY = CardYCaps(y + 11.0f, rowPx);
    const ResultsRow &row = rows[i];
    glColor4f(0.60f, 0.72f, 0.82f, 1.0f);
    if (row.ran) CardText(labelX, rowTextY, row.label, rowPx);

    FillRect(barX, y + 2.0f, barW, barH, 0.10f, 0.13f, 0.17f, 1.0f);
    if (row.ran) {
      float fraction = (float)(row.score / maxScore);
      if (fraction > 1.0f) fraction = 1.0f;
      FillRect(barX, y + 2.0f, barW * fraction, barH, row.r, row.g, row.b, 0.92f);
      char value[64];
      std::snprintf(value, sizeof(value), "%.0f  (%.1f FPS)", row.score, row.fps);
      glColor4f(0.82f, 0.90f, 0.96f, 1.0f);
      CardText(valueX, rowTextY, value, rowPx);
    } else {
      glColor4f(0.38f, 0.42f, 0.48f, 1.0f);
      CardText(barX + 8.0f, CardYCaps(y + 11.0f, 18.0f), "did not run", 18.0f);
    }
  }

  // Frame-time graphs: one panel per scene, colored like its row. The data is
  // the raw per-frame time series each scene handed over when it finished.
  {
    const float cardW = 796.0f;
    const float gap = 18.0f;
    const float panelW = (cardW - 2.0f * gap) / 3.0f;
    const float panelY = top + 330.0f;
    const float panelH = 92.0f;
    for (int i = 0; i < 3; i++) {
      const float px = cx - 0.5f * cardW + (float)i * (panelW + gap);
      const ResultsRow &row = rows[i];
      const std::vector<float> &series = runreport::frameSeries()[i];
      char title[96];
      if (row.ran && !series.empty()) {
        std::snprintf(title, sizeof(title), "%s  %.1f ms avg", row.label,
                      row.fps > 0.0 ? 1000.0 / row.fps : 0.0);
      } else {
        std::snprintf(title, sizeof(title), "%s  frame time", row.label);
      }
      glColor4f(row.ran ? 0.74f : 0.40f, row.ran ? 0.82f : 0.44f,
                row.ran ? 0.90f : 0.50f, 1.0f);
      const float titlePx = CardFitPx(title, 16.0f, panelW);
      CardText(px, top + 306.0f, title, titlePx);
      if (row.ran && !series.empty()) {
        DrawFrameGraph(px, panelY, panelW, panelH, series, row.r, row.g, row.b);
      } else {
        FillRect(px, panelY, panelW, panelH, 0.055f, 0.070f, 0.100f, 1.0f);
        glColor4f(0.38f, 0.42f, 0.48f, 1.0f);
        CardText(px + 8.0f, panelY + 7.0f, "no frame data", 14.5f);
      }
    }
  }

  glColor4f(savedFlash ? 0.55f : 0.38f, savedFlash ? 0.90f : 0.48f,
             savedFlash ? 0.55f : 0.55f, 1.0f);
  CardText(cx - CardTextWidth(hint, 19.0f) * 0.5f, top + 446.0f, hint, 19.0f);
  if (savedFlash && savedFile != nullptr) {
    char savedMsg[320];
    std::snprintf(savedMsg, sizeof(savedMsg), "%s written", savedFile);
    glColor4f(0.55f, 0.90f, 0.60f, 1.0f);
    const float sPx = CardFitPx(savedMsg, 16.0f, 0.90f * (float)gWinW);
    CardText(cx - CardTextWidth(savedMsg, sPx) * 0.5f, top + 472.0f,
             savedMsg, sPx);
  }

  glEnable(GL_DEPTH_TEST);
  glMatrixMode(GL_PROJECTION);
  glPopMatrix();
  glMatrixMode(GL_MODELVIEW);
  glPopMatrix();
  glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
}

// Opens the small compatibility-profile window the results card is drawn in.
static void OpenResultsWindow() {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                      SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
  SDL_GL_SetAttribute(SDL_GL_SAMPLES, 0);

  window = SDL_CreateWindow("ElectroBench - Results", SDL_WINDOWPOS_UNDEFINED,
                            SDL_WINDOWPOS_UNDEFINED, gWinW, gWinH,
                            SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN |
                                BenchCreateFullscreenFlag());
  if (!window) {
    std::fprintf(stderr, "Results window could not be created! SDL_Error: %s\n",
                 SDL_GetError());
    std::exit(EXIT_FAILURE);
  }
  glContext = SDL_GL_CreateContext(window);
  if (!glContext) {
    // GDI generic OpenGL on Windows only offers 1.1, which ignores the 2.1
    // request. Retry with SDL's default attributes so the card can still draw.
    SDL_GL_ResetAttributes();
    glContext = SDL_GL_CreateContext(window);
  }
  if (!glContext) {
    std::fprintf(stderr, "Results context could not be created! SDL Error: %s\n",
                 SDL_GetError());
    std::exit(EXIT_FAILURE);
  }
  BenchApplyDesktopFullscreen(window);
  SDL_GL_SetSwapInterval(0);
  SDL_GetWindowSize(window, &gWinW, &gWinH);
  glViewport(0, 0, gWinW, gWinH);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  glOrtho(0.0, (double)gWinW, (double)gWinH, 0.0, -1.0, 1.0);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
  glewInit();
  gCardFontInit = false;
  gCardFontTex = 0;
}

// Writes the finished results card to electrobench-results.png. The window is
// a compatibility-profile context, so the pixels are read straight from the
// back buffer the card was just drawn into and flipped (GL rows are bottom-up).
static bool SaveResultsImage(const char *path) {
  std::vector<unsigned char> rgb((size_t)gWinW * gWinH * 3);
  std::vector<unsigned char> flipped((size_t)gWinW * gWinH * 3);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadBuffer(GL_BACK);
  glReadPixels(0, 0, gWinW, gWinH, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
  const size_t rowBytes = (size_t)gWinW * 3;
  for (int y = 0; y < gWinH; y++)
    std::memcpy(&flipped[(size_t)y * rowBytes],
                &rgb[(size_t)(gWinH - 1 - y) * rowBytes], rowBytes);
  unsigned err = lodepng_encode24_file(path, flipped.data(), (unsigned)gWinW,
                                       (unsigned)gWinH);
  if (err) {
    std::fprintf(stderr, "Could not save results image: %s\n",
                 lodepng_error_text(err));
    return false;
  }
  std::printf("Results image written: %s\n", path);
  std::fflush(stdout);
  return true;
}

// autoSavePath is for --results-only: render the card once, write it and return
// without waiting for a key press.
static void RunResultsScreen(const char *autoSavePath) {
  OpenResultsWindow();
  if (autoSavePath != nullptr) {
    RenderResults(false, nullptr);
    SaveResultsImage(autoSavePath);
    return;
  }
  const double start = NowSeconds();
  SDL_Event event;
  bool quit = false;
  bool saveRequested = false;
  bool savedFlash = false;
  std::string savedFile;
  while (!quit) {
    while (SDL_PollEvent(&event) != 0) {
      if (event.type == SDL_QUIT) quit = true;
      if (event.type == SDL_KEYDOWN) {
        if (event.key.keysym.sym == SDLK_ESCAPE) quit = true;
        if (event.key.keysym.sym == SDLK_s) saveRequested = true;
      }
    }
    RenderResults(savedFlash, savedFlash ? savedFile.c_str() : nullptr);
    if (saveRequested) {
      saveRequested = false;
      // Dated name so repeated saves do not overwrite each other.
      savedFile = std::string("electrobench-results-") + runreport::fileStamp() + ".png";
      savedFlash = SaveResultsImage(savedFile.c_str());
    }
    SDL_GL_SwapWindow(window);
    if (NowSeconds() - start >= 10.0) quit = true;
  }
}

// ----------------------------------------------------------- loading screen
static const double kSceneLoadingSeconds = 5.0;

static void DrawLoadingCard(int sceneNo, int sceneCount, const char *title,
                            float ar, float ag, float ab, double elapsed) {
  const float W = (float)gWinW, H = (float)gWinH;
  const float cx = 0.5f * W, cy = 0.5f * H;

  glDisable(GL_DEPTH_TEST);
  glDisable(GL_LIGHTING);
  if (GLEW_VERSION_1_3) glActiveTexture(GL_TEXTURE0);
  glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
  glDisable(GL_TEXTURE_2D);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glClearColor(0.006f, 0.008f, 0.014f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);

  // Vertical gradient with a faint tint of the coming scene at the top.
  glShadeModel(GL_SMOOTH);
  glBegin(GL_QUADS);
  glColor3f(0.018f + ar * 0.012f, 0.022f + ag * 0.012f, 0.038f + ab * 0.012f);
  glVertex2f(0.0f, 0.0f);
  glVertex2f(W, 0.0f);
  glColor3f(0.006f, 0.008f, 0.014f);
  glVertex2f(W, H);
  glVertex2f(0.0f, H);
  glEnd();
  glShadeModel(GL_FLAT);

  const float prog = (float)std::fmin(std::fmax(elapsed / kSceneLoadingSeconds,
                                               0.0),
                                      1.0);
  char tag[48], status[64];
  std::snprintf(tag, sizeof(tag), "SCENE %d / %d", sceneNo, sceneCount);
  std::snprintf(status, sizeof(status), "LOADING %d%%", (int)(prog * 100.0f));

  glColor4f(0.42f, 0.54f, 0.64f, 1.0f);
  CardTextRaw(cx - CardTextWidthRaw("ELECTROBENCH", 20.0f, 0.22f) * 0.5f,
              cy - 168.0f, "ELECTROBENCH", 20.0f, 0.22f);

  glColor4f(ar, ag, ab, 1.0f);
  CardTextRaw(cx - CardTextWidthRaw(tag, 21.0f, 0.12f) * 0.5f, cy - 128.0f,
              tag, 21.0f, 0.12f);

  const float titlePx = CardFitPx(title, 68.0f, 0.86f * W);
  glColor4f(0.88f, 0.94f, 0.99f, 1.0f);
  CardTextRaw(cx - CardTextWidthRaw(title, titlePx, 0.03f) * 0.5f, cy - 96.0f,
              title, titlePx, 0.03f);

  // Progress track and accent fill.
  const float barW = W * 0.5f < 560.0f ? W * 0.5f : 560.0f;
  const float barX = cx - barW * 0.5f, barY = cy + 36.0f, barH = 6.0f;
  FillRect(barX, barY, barW, barH, 0.10f, 0.13f, 0.17f, 1.0f);
  const float fill = barW * prog;
  if (fill > 0.0f) FillRect(barX, barY, fill, barH, ar, ag, ab, 0.95f);

  glColor4f(0.50f, 0.62f, 0.72f, 1.0f);
  CardTextRaw(cx - CardTextWidthRaw(status, 17.0f, 0.10f) * 0.5f,
              cy + 58.0f, status, 17.0f, 0.10f);

  glColor4f(0.32f, 0.38f, 0.45f, 1.0f);
  CardTextRaw(cx - CardTextWidthRaw("ESC to skip", 14.0f, 0.06f) * 0.5f,
              H - 52.0f, "ESC to skip", 14.0f, 0.06f);

  // Ease in from black and out to black so the cut to the scene is soft.
  float fade = 0.0f;
  if (elapsed < 0.30) fade = 1.0f - (float)(elapsed / 0.30);
  const double left = kSceneLoadingSeconds - elapsed;
  if (left < 0.30) fade = 1.0f - (float)(left / 0.30);
  if (fade > 0.0f) FillRect(0.0f, 0.0f, W, H, 0.0f, 0.0f, 0.0f, fade);
}

// Opens a short-lived GL 2.1 compatibility window and shows the loading card
// for the next scene for five seconds. Returns false only when the user closed
// the window. If no compatibility context exists, the scene starts at once.
static bool ShowLoadingScreen(int sceneNo, int sceneCount, const char *title,
                              float ar, float ag, float ab) {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                      SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
  SDL_GL_SetAttribute(SDL_GL_SAMPLES, 0);

  // Ordinary window first (never the create-fullscreen path, which belongs to
  // scene 1 on macOS); switch it to borderless fullscreen once it exists.
  window = SDL_CreateWindow("ElectroBench - Loading", SDL_WINDOWPOS_UNDEFINED,
                            SDL_WINDOWPOS_UNDEFINED, gWinW, gWinH,
                            SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
  if (!window) {
    SDL_GL_ResetAttributes();
    return true;
  }
  glContext = SDL_GL_CreateContext(window);
  if (!glContext) {
    SDL_GL_ResetAttributes();
    glContext = SDL_GL_CreateContext(window);
  }
  if (!glContext) {
    SDL_DestroyWindow(window);
    window = nullptr;
    SDL_GL_ResetAttributes();
    return true;
  }
  BenchApplyDesktopFullscreen(window);
  SDL_GL_SetSwapInterval(0);
  SDL_GetWindowSize(window, &gWinW, &gWinH);
  glViewport(0, 0, gWinW, gWinH);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  glOrtho(0.0, (double)gWinW, (double)gWinH, 0.0, -1.0, 1.0);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
  glewInit();
  gCardFontInit = false;
  gCardFontTex = 0;

  bool quit = false, skip = false;
  const double start = NowSeconds();
  for (;;) {
    const double elapsed = NowSeconds() - start;
    if (elapsed >= kSceneLoadingSeconds || skip) break;
    SDL_Event event;
    while (SDL_PollEvent(&event) != 0) {
      if (event.type == SDL_QUIT) quit = true;
      if (event.type == SDL_KEYDOWN) {
        const SDL_Keycode key = event.key.keysym.sym;
        if (key == SDLK_ESCAPE || key == SDLK_RETURN || key == SDLK_SPACE)
          skip = true;
      }
    }
    if (quit) break;
    DrawLoadingCard(sceneNo, sceneCount, title, ar, ag, ab, elapsed);
    SDL_GL_SwapWindow(window);
    SDL_Delay(1);
  }

  SDL_GL_DeleteContext(glContext);
  glContext = nullptr;
  SDL_DestroyWindow(window);
  window = nullptr;
  // Destroying the loading window queues a focus-lost event for it. Drop all
  // queued events now; otherwise the scene that starts next would read that
  // stale event and open its pause menu at frame one.
  SDL_PumpEvents();
  SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
  SDL_GL_ResetAttributes();   // the scene asks for its own 3.3 core attributes
  gCardFontInit = false;
  gCardFontTex = 0;
  return !quit;
}

// ------------------------------------------------------------------ console
// Windows -mwindows builds are GUI-subsystem programs: launched from cmd they
// have no console and printf/fprintf go nowhere. Attach to the parent console
// and point stdout/stderr at it, unless a stream was redirected to a file or
// pipe (then the inherited handle is kept and redirection still works).
#if defined(_WIN32)
static bool StreamIsRedirected(HANDLE h) {
  if (h == NULL || h == INVALID_HANDLE_VALUE) return false;
  const DWORD type = GetFileType(h);
  return type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE;
}

static void EnsureConsoleOutput() {
  if (GetConsoleWindow() != NULL) return;  // already has a console
  const bool outRedirected = StreamIsRedirected(GetStdHandle(STD_OUTPUT_HANDLE));
  const bool errRedirected = StreamIsRedirected(GetStdHandle(STD_ERROR_HANDLE));
  if (outRedirected && errRedirected) return;
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;  // no parent console
  if (!outRedirected) std::freopen("CONOUT$", "w", stdout);
  if (!errRedirected) std::freopen("CONOUT$", "w", stderr);
}
#else
static void EnsureConsoleOutput() {}
#endif

// --------------------------------------------------------------------- help
static void PrintHelp(FILE *out) {
  std::fputs(
"ElectroBench - a three-scene OpenGL 3.3 benchmark for old and modern PCs.\n"
"\n"
"USAGE\n"
"  ElectroBench [options]\n"
"\n"
"  Run from the repository root (or a folder with shaders/ and assets/) so the\n"
"  shaders and models are found; the current folder wins over the executable\n"
"  folder when it contains shaders/. With no options ElectroBench runs all\n"
"  three scenes in order at 1280x720 borderless fullscreen, prints per-scene\n"
"  results, then shows the fused results card. A five-second loading card\n"
"  (title, scene name and progress bar) comes before each scene; automated\n"
"  capture runs (--screenshot or --shot-times) skip it.\n"
"\n"
"SCENES\n"
"  1  Armory of the Abyss   60 s  264 MP5s in a helical core above a flooded mirror basin\n"
"  2  Dusk Ocean            45 s  ocean, sky reflections and cloud light transport\n"
"  3  Lain                  45 s  power-line corridor under a sun that lowers to an afterglow\n"
"\n"
"OPTIONS\n"
"  Help\n"
"    -h, --help             Show this help text and exit.\n"
"\n"
"  Scene selection\n"
"    (no flag)              Run scenes 1, 2 and 3, then show the fused results card.\n"
"    --og-only              Run only scene 1 (Armory of the Abyss), then exit.\n"
"    --scene-only           Run only scene 2 (Dusk Ocean), then exit.\n"
"    --pole-only            Run only scene 3 (Lain), then exit.\n"
"    --scenes LIST          Run only the listed scenes in order, e.g.\n"
"                           --scenes 1,3 runs scenes 1 and 3 and shows the\n"
"                           results card for that set.\n"
"\n"
"  Window\n"
"    --windowed             Run in a normal window, not borderless fullscreen.\n"
"                           --screenshot and --width turn this on for you.\n"
"    --width N              Set the scene window width to N pixels; the scene\n"
"                           height follows its 16:9 aspect ratio. Also sets the\n"
"                           results card width.\n"
"    --height N             Set the results card window height to N pixels.\n"
"\n"
"  Screenshots and capture (+ bunch of debug shit) \n"
"    --screenshot FILE      Write a frame straight from the framebuffer at the\n"
"                           shot time (PPM, P6) and stop after the last shot.\n"
"                           Scene 1 also accepts % or %d in FILE for the shot\n"
"                           index, e.g. shot_%.ppm or shot_%d.ppm.\n"
"    --shot-time S          Time in seconds for the single --screenshot shot\n"
"                           (default 3). Scenes start at 0 s unless --start-time.\n"
"    --shot-times T1,T2,... Comma-separated times: write several frames in one\n"
"                           run at those scene times, then stop.\n"
"    --start-time T         Scene 1 only: start the scene clock at T seconds\n"
"                           (jumps ahead, e.g. for a still capture).\n"
"    --results-only         Do not run the scenes: draw the results card with\n"
"                           fixed sample scores. With --screenshot FILE it is\n"
"                           written to FILE as PNG, else to\n"
"                           electrobench-results-<date>_<time>.png.\n"
"    --dump-env             Scene 2 only: write the sky cubemap faces once as\n"
"                           /tmp/env_<face>.ppm (faces x X y Y z Z).\n"
"    --dump-shadow-map FILE Scene 3 only: write the sun shadow map once as a\n"
"                           16-bit PGM and print the sun and world box values.\n"
"\n"
"  Output and diagnostics\n"
"    --history              Print the saved run history (best run per mode and\n"
"                           resolution, then the latest runs) and exit.\n"
"    --json FILE            Write this run's results to FILE as JSON: scores,\n"
"                           frame-time statistics, hardware info and the\n"
"                           change from the previous run.\n"
"    --timings              Print a live per-second frame-time line while a\n"
"                           scene runs (in addition to the end statistics).\n"
"    --trace-assets         Print every resolved asset path as it loads.\n"
"\n"
"  Every run prints the version, the resolved shader paths, the display mode,\n"
"  the renderer, each scene's time / average FPS / score, frame-time\n"
"  statistics (1% low, p99, p99.9, GPU timer when the driver has it) and the\n"
"  fused scores.\n"
"\n"
"ENVIRONMENT VARIABLES\n"
"  ELECTROBENCH_MSAA=N      HDR antialiasing sample count: 4 selects hardware\n"
"                           MSAA. Default (unset) uses custom 2x SSAA (4 samples\n"
"                           per pixel).\n"
"\n"
"CONTROLS\n"
"  ESC                      Loading card: skip the remaining wait.\n"
"  ESC                      Scene: open the pause menu (Resume / Restart /\n"
"                           Quit). In the pause menu: resume.\n"
"  Space                    Scene: pause or resume (same pause menu).\n"
"  Up / Down, Enter         Pause menu: pick Resume, Restart or Quit.\n"
"  F12                      Scene: save the current frame as\n"
"                           electrobench-capture-<date>_<time>.png.\n"
"  S                        On the results card: save\n"
"                           electrobench-results-<date>_<time>.png.\n"
"  The scene clock stops and the GPU timer is skipped while the pause menu is\n"
"  open. Losing window focus opens the menu too, except in automated capture\n"
"  runs (--screenshot or --shot-times). Results card: ESC closes, and it also\n"
"  closes by itself after a few seconds.\n"
"\n"
"SCORE\n"
"  score = average FPS squared x 2. The fused results card shows the\n"
"  average of the scene scores.\n"
"\n"
"ASSETS\n"
"  Shaders and assets are packed into the executable, so it runs without the\n"
"  shaders/ and assets/ folders. A shaders/ or assets/ folder in the current\n"
"  folder or next to the exe still takes priority, so edits need no rebuild.\n"
"\n"
"HARDWARE\n"
"  On start ElectroBench prints the CPU, thread count, RAM and OS. The GPU\n"
"  renderer, vendor and driver version print when the first GL context is up.\n"
"  All of it goes into the --json file.\n"
"\n"
"HISTORY AND JSON\n"
"  Each finished run (all scenes, or a single-scene run) is saved to the\n"
"  per-user data folder as history.tsv (the console prints the path) and is\n"
"  compared with the previous run of the same mode and resolution. The\n"
"  console and the results card show the change, e.g. \"vs last run: +5.2%\".\n"
"  The results card also draws a frame-time graph for each scene.\n"
"\n"
"EXIT STATUS\n"
"  0  Finished normally (also when ESC quit during scene 1).\n"
"  1  Failure: bad option value, SDL/GL setup failed, or no OpenGL 3.3 core\n"
"     context on this device.\n"
"\n"
"WINDOWS CMD OUTPUT\n"
"  The -mwindows builds attach to the calling cmd console so these lines show\n"
"  in cmd. Redirecting (ElectroBench.exe --help > file.txt) still works.\n"
"\n"
"EXAMPLES\n"
"  ElectroBench\n"
"  ElectroBench --windowed\n"
"  ElectroBench --og-only --screenshot shot.ppm --shot-time 6\n"
"  ElectroBench --scene-only --width 960 --screenshot frame.ppm --shot-times 6,20,38\n"
"  ElectroBench --pole-only --width 1280 --screenshot shot.ppm --shot-times 6,30,36\n"
"  ElectroBench --results-only --screenshot results.png\n"
"  ElectroBench --scenes 1,3\n"
"  ElectroBench --history\n"
"  ElectroBench --help\n",
      out);
}

// --------------------------------------------------------------------- main
int main(int argc, char **argv) {
  EnsureConsoleOutput();
  bool helpRequested = false;
  bool historyRequested = false;
  bool badArgs = false;
  bool autoCapture = false; // --screenshot or --shot-times: no focus pause
  int scenesMask = 0; // --scenes: bit 0/1/2 = scenes 1/2/3
  for (int i = 1; i < argc; i++) {
    std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      helpRequested = true;
    } else if (arg == "--screenshot" && i + 1 < argc) {
      gShotPath = argv[++i];
      gWindowedMode = true;
      autoCapture = true;
    } else if (arg == "--shot-times" && i + 1 < argc) {
      ++i; // parsed by the scenes; only marks this as an automated capture
      autoCapture = true;
    } else if (arg == "--windowed") {
      gWindowedMode = true;
    } else if (arg == "--shot-time" && i + 1 < argc) {
      gShotTime = (float)atof(argv[++i]);
    } else if (arg == "--width" && i + 1 < argc) {
      gWinW = atoi(argv[++i]);
      gWindowedMode = true;
    } else if (arg == "--height" && i + 1 < argc) {
      gWinH = atoi(argv[++i]);
    } else if (arg == "--og-only") {
      gOgOnly = true;
    } else if (arg == "--scene-only") {
      gSceneOnly = true;
    } else if (arg == "--pole-only") {
      gPoleOnly = true;
    } else if (arg == "--trace-assets") {
      assetTraceFlag() = true;
    } else if (arg == "--timings") {
      gTimingsVerbose = true;
    } else if (arg == "--results-only") {
      gResultsOnly = true;
    } else if (arg == "--scenes" && i + 1 < argc) {
      const char *list = argv[++i];
      int mask = 0;
      bool ok = *list != '\0';
      for (const char *p = list; *p && ok;) {
        if (*p < '1' || *p > '3') {
          ok = false;
          break;
        }
        mask |= 1 << (*p - '1');
        p++;
        if (*p == ',') {
          p++;
          if (*p == '\0') ok = false;
        } else if (*p != '\0') {
          ok = false;
        }
      }
      if (!ok) {
        std::fprintf(stderr,
                     "ElectroBench: bad --scenes list '%s' (example: --scenes 1,3)\n",
                     list);
        badArgs = true;
      } else {
        scenesMask = mask;
      }
    } else if (arg == "--scenes") {
      std::fprintf(stderr, "ElectroBench: --scenes needs a list, e.g. --scenes 1,3\n");
      badArgs = true;
    } else if (arg == "--history") {
      historyRequested = true;
    } else if (arg == "--json" && i + 1 < argc) {
      runreport::jsonPath() = argv[++i];
    }
  }

  if (helpRequested) {
    PrintHelp(stdout);
    std::fflush(stdout);
    return 0;
  }
  if (badArgs) return EXIT_FAILURE;
  if (historyRequested) {
    runreport::printHistory(stdout);
    std::fflush(stdout);
    return 0;
  }

  if (GunSceneParseArgs(argc, argv) != EXIT_SUCCESS) return EXIT_FAILURE;
  if (OceanSceneParseArgs(argc, argv) != EXIT_SUCCESS) return EXIT_FAILURE;
  if (PoleSceneParseArgs(argc, argv) != EXIT_SUCCESS) return EXIT_FAILURE;

  benchpause::SetFocusPause(!autoCapture);
  const bool showLoading = !autoCapture; // shots start at once, no loading card

  if (gShotPath != nullptr) {
    GunSceneSetScreenshot(gShotPath);
    OceanSceneSetScreenshot(gShotPath);
    PoleSceneSetScreenshot(gShotPath);
    GunSceneSetShotTime(gShotTime);
    OceanSceneSetShotTime(gShotTime);
    PoleSceneSetShotTime(gShotTime);
  }

  std::printf("ElectroBench version 0.9 build aghhh IDK HOW MUCH BUILDS (Release) (2026-12-25)\n");
  hardware::printStartup(stdout);
  {
    static const char *kKey[] = {
        "shaders/armory/uzi_frag.glsl", "shaders/dusk/sea_frag.glsl",
        "shaders/lain/object_frag.glsl"};
    char *b = SDL_GetBasePath();
    std::printf("Assets: exe dir %s| cwd wins over the exe dir when it has shaders/\n",
                b ? b : "(unknown)");
    SDL_free(b);
    for (int i = 0; i < 3; i++) {
      const std::string resolved = resolveAssetPath(kKey[i]);
      const char *where = assetFileExists(resolved) ? resolved.c_str()
                                                    : "(embedded in executable)";
      std::printf("  %-32s %7ld bytes  %s\n", kKey[i], assetSizeOf(resolved), where);
    }
    std::printf("  %zu files (%llu bytes) packed into this executable\n",
                embeddedAssetCount(), embeddedAssetBytes());
  }
  if (assetTraceSelected())
    std::printf("Assets: (--trace-assets) every resolved path is printed as it loads\n");
  std::fflush(stdout);

  if (gResultsOnly) {
    // Layout/screenshot check for the card: fixed sample scores so the numbers
    // exercise the full width of the rows without running the scenes.
    gFusedOgScore = 1234.0;
    gFusedOgFps = 61.2;
    gFusedTideRan = true;
    gFusedTideScore = 421.0;
    gFusedTideFps = 9.6;
    gFusedPoleRan = true;
    gFusedPoleScore = 907.0;
    gFusedPoleFps = 24.3;
    runreport::seedSampleForLayout();
    std::string defaultResults =
        std::string("electrobench-results-") + runreport::fileStamp() + ".png";
    RunResultsScreen(gShotPath != nullptr ? gShotPath : defaultResults.c_str());
    SDL_Quit();
    return 0;
  }

  if (gPoleOnly) {
    PoleSceneSetStandalone(true);
    if (showLoading &&
        !ShowLoadingScreen(3, 3, "LAIN", 0.95f, 0.78f, 0.46f)) {
      SDL_Quit();
      return 0;
    }
    bool gaveUp = false;
    int rc = RunPoleScene(&gaveUp);
    if (rc == 1) {
      std::fprintf(stderr, "ElectroBench: no OpenGL 3.3 core context on this device - "
                           "the lain (scene 3) scene cannot run here\n");
      return EXIT_FAILURE;
    }
    return 0;
  }

  if (gSceneOnly) {
    OceanSceneSetStandalone(true);
    if (showLoading &&
        !ShowLoadingScreen(2, 3, "DUSK OCEAN", 0.36f, 0.76f, 1.00f)) {
      SDL_Quit();
      return 0;
    }
    bool gaveUp = false;
    int rc = RunOceanScene(&gaveUp);
    if (rc == 1) {
      std::fprintf(stderr, "ElectroBench: no OpenGL 3.3 core context on this device - "
                           "the ocean scene cannot run here\n");
      return EXIT_FAILURE;
    }
    return 0;
  }

  // --scenes picks a subset; no flag runs all three.
  const bool runGun = scenesMask ? (scenesMask & 1) != 0 : true;
  const bool runOcean = scenesMask ? (scenesMask & 2) != 0 : true;
  const bool runPole = scenesMask ? (scenesMask & 4) != 0 : true;

  if (runGun) {
    // ---- scene 1: the range -----------------------------------------------
    std::printf("Scene 1/3 : Armory of the Abyss (GL 3.3)\n");
    std::fflush(stdout);
    if (showLoading &&
        !ShowLoadingScreen(1, 3, "ARMORY OF THE ABYSS", 1.00f, 0.62f, 0.28f)) {
      SDL_Quit();
      return 0;
    }
    GunSceneSetStandalone(gOgOnly);
    bool gaveUpGun = false;
    int rcGun = RunGunScene(&gaveUpGun);
    if (rcGun == 2) {
      std::printf("ElectroBench: quit during scene 1\n");
      return 0;
    }
    if (rcGun != 0) {
      std::fprintf(stderr, "ElectroBench: no OpenGL 3.3 core context on this device - "
                           "scene 1 (and the rest of the benchmark) requires it\n");
      return EXIT_FAILURE;
    }
    if (gOgOnly) return 0;
  }

  // ---- scenes 2-3, each recreating the window with a GL 3.3 core context --
  if (runOcean) {
    bool gaveUp = false;
    std::printf("Scene 2/3 : Dusk Ocean (GL 3.3)\n");
    std::fflush(stdout);
    if (showLoading &&
        !ShowLoadingScreen(2, 3, "DUSK OCEAN", 0.36f, 0.76f, 1.00f)) {
      SDL_Quit();
      return 0;
    }
    int rc = RunOceanScene(&gaveUp);
    if (rc == 2) return 0;
    if (rc == 0) gFusedTideRan = true;
  }

  if (runPole) {
    bool gaveUpPole = false;
    std::printf("Scene 3/3 : Lain (GL 3.3)\n");
    std::fflush(stdout);
    if (showLoading &&
        !ShowLoadingScreen(3, 3, "LAIN", 0.95f, 0.78f, 0.46f)) {
      SDL_Quit();
      return 0;
    }
    int rcPole = RunPoleScene(&gaveUpPole);
    if (rcPole == 2) return 0;
    if (rcPole == 0) gFusedPoleRan = true;
  }

  std::printf("Fused Results");
  if (runGun) std::printf(" - Abyss : %.0f", gFusedOgScore);
  if (runOcean) std::printf(" - Ocean : %.0f", gFusedTideScore);
  if (runPole) std::printf(" - Power lines : %.0f", gFusedPoleScore);
  std::printf("\n");
  std::fflush(stdout);
  {
    double fusedScore = 0.0;
    int fusedRan = 0;
    for (int i = 0; i < 3; i++) {
      if (!runreport::results()[i].ran) continue;
      fusedScore += runreport::results()[i].score;
      fusedRan++;
    }
    if (fusedRan > 0) {
      fusedScore /= fusedRan;
      // History mode names the scene set, so a subset compares only with
      // earlier runs of the same set (one scene uses scene1/2/3).
      std::string mode;
      if (runGun && runOcean && runPole) {
        mode = "all";
      } else if (runGun + runOcean + runPole == 1) {
        mode = runGun ? "scene1" : (runOcean ? "scene2" : "scene3");
      } else {
        std::string list;
        if (runGun) list += "1";
        if (runOcean) { if (!list.empty()) list += ","; list += "2"; }
        if (runPole) { if (!list.empty()) list += ","; list += "3"; }
        mode = "scenes " + list;
      }
      runreport::finalizeRun(mode.c_str(), fusedScore);
    }
  }

  RunResultsScreen(nullptr);
  SDL_Quit();
  return 0;
}

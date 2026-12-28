// Shared pause menu, paused scene clock and F12 capture state for the three
// PC scenes.
//
// ESC or Space opens the pause menu (Resume / Restart / Quit) and stops the
// benchmark clock. Losing window focus opens it too, so Alt-Tab does not
// count as benchmark time, except in automated capture runs (--screenshot or
// --shot-times) where focus pause is switched off. Each scene calls Clock()
// once per frame and draws the menu with its own text renderer through
// DrawMenu().
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <GL/glew.h>
#include <SDL2/SDL.h>

#include "runreport.hxx"
#include "card_font.hxx"

// PNG writer owned by main.cxx's lodepng definitions (the scenes only take
// the decoder declarations themselves).
unsigned lodepng_encode24_file(const char *filename, const unsigned char *image,
                              unsigned w, unsigned h);
const char *lodepng_error_text(unsigned code);

namespace benchpause {

struct State {
  bool menu = false;    // pause menu overlay visible; scene clock is stopped
  int sel = 0;          // 0 Resume, 1 Restart, 2 Quit
  bool restart = false; // one-shot request taken by the scene
  bool quit = false;    // one-shot request taken by the scene
  bool capture = false; // one-shot F12 request taken by the scene
  bool focusPause = true; // open the menu when the window loses focus
  double shift = 0.0;   // total seconds spent paused, removed from the clock
  double lastReal = -1.0;
};

inline State &state() {
  static State s;
  return s;
}

inline double RealNow() {
  return (double)SDL_GetPerformanceCounter() /
         (double)SDL_GetPerformanceFrequency();
}

// Automated capture runs (--screenshot / --shot-times) switch focus pause off
// so that an unattended run cannot stop on a focus-loss event. The setting is
// kept across ResetAll().
inline void SetFocusPause(bool on) { state().focusPause = on; }

// Starts a scene run with a running clock and no menu.
inline void ResetAll() {
  State &s = state();
  s.menu = false;
  s.sel = 0;
  s.restart = false;
  s.quit = false;
  s.capture = false;
  s.shift = 0.0;
  s.lastReal = -1.0;
}

// Benchmark clock in seconds with the paused spans removed. Call once per
// frame with the real clock: while the menu is open the result stays frozen.
inline double Clock(double real) {
  State &s = state();
  if (s.lastReal < 0.0) s.lastReal = real;
  if (s.menu) s.shift += real - s.lastReal;
  s.lastReal = real;
  return real - s.shift;
}

inline double EffectiveNow() { return RealNow() - state().shift; }

inline void OpenMenu() {
  State &s = state();
  s.menu = true;
  s.sel = 0;
}
inline void CloseMenu() {
  State &s = state();
  s.menu = false;
  s.sel = 0;
}

// Window lost focus: stop the clock and show the menu so the run resumes only
// when the player picks Resume (or restarts or quits). Does nothing when focus
// pause is off (automated capture runs).
inline void OnFocusLost() {
  if (!state().focusPause) return;
  if (!state().menu) OpenMenu();
}

inline void OnKeyDown(int sym) {
  State &s = state();
  switch (sym) {
    case SDLK_ESCAPE:
    case SDLK_SPACE:
      if (s.menu) CloseMenu(); else OpenMenu();
      break;
    case SDLK_UP:
    case SDLK_w:
      if (s.menu) s.sel = (s.sel + 2) % 3;
      break;
    case SDLK_DOWN:
    case SDLK_s:
      if (s.menu) s.sel = (s.sel + 1) % 3;
      break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
      if (s.menu) {
        if (s.sel == 1) {
          s.menu = false;
          s.sel = 0;
          s.restart = true;
        } else if (s.sel == 2) {
          s.quit = true;
        } else {
          CloseMenu();
        }
      }
      break;
    case SDLK_F12:
      s.capture = true;
      break;
    default:
      break;
  }
}

inline bool TakeRestart() {
  const bool v = state().restart;
  state().restart = false;
  return v;
}
inline bool TakeQuit() {
  const bool v = state().quit;
  state().quit = false;
  return v;
}
inline bool TakeCapture() {
  const bool v = state().capture;
  state().capture = false;
  return v;
}

inline float TextWidth(const char *text, float scale) {
  // Same proportional Michroma metrics the scenes draw with.
  return CardFontTextWidth(text, CardFontPxForScale(scale));
}

// Opaque dark panel behind the menu text; restores the GL scissor and clear
// colour it borrows so the scene's own pass is unaffected.
inline void DrawPanel(int winW, int winH, int pw, int ph, int &px, int &py) {
  if (pw > winW - 24) pw = winW - 24;
  if (ph > winH - 24) ph = winH - 24;
  if (pw < 1) pw = 1;
  if (ph < 1) ph = 1;
  px = (winW - pw) / 2;
  py = (winH - ph) / 2;
  const GLboolean hadScissor = glIsEnabled(GL_SCISSOR_TEST);
  GLint oldBox[4] = {0, 0, 0, 0};
  if (hadScissor) glGetIntegerv(GL_SCISSOR_BOX, oldBox);
  GLfloat oldClear[4];
  glGetFloatv(GL_COLOR_CLEAR_VALUE, oldClear);
  glEnable(GL_SCISSOR_TEST);
  glScissor(px, winH - (py + ph), pw, ph);
  glClearColor(0.020f, 0.032f, 0.055f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glClearColor(oldClear[0], oldClear[1], oldClear[2], oldClear[3]);
  if (hadScissor) glScissor(oldBox[0], oldBox[1], oldBox[2], oldBox[3]);
  else glDisable(GL_SCISSOR_TEST);
}

// Draws the menu through the scene's text renderer:
// draw(x, y, text, scale).
template <typename DrawFn>
inline void DrawMenu(int winW, int winH, DrawFn draw) {
  const State &s = state();
  if (!s.menu) return;
  int px = 0, py = 0;
  DrawPanel(winW, winH, 600, 310, px, py);
  const float cx = 0.5f * (float)winW;

  const char *title = "PAUSED";
  const float tScale = 3.0f;
  draw(cx - TextWidth(title, tScale) * 0.5f, (float)py + 22.0f, title, tScale);

  static const char *kOpts[3] = {"Resume", "Restart", "Quit"};
  for (int i = 0; i < 3; i++) {
    char line[32];
    std::snprintf(line, sizeof(line), "%s %s", i == s.sel ? ">" : " ", kOpts[i]);
    const float sc = 2.4f;
    draw(cx - TextWidth(line, sc) * 0.5f, (float)py + 96.0f + (float)i * 40.0f,
         line, sc);
  }
  const char *h1 = "Up/Down: select    Enter: choose";
  const char *h2 = "ESC / Space: resume    F12: screenshot";
  const float hs = 1.6f;
  draw(cx - TextWidth(h1, hs) * 0.5f, (float)py + 240.0f, h1, hs);
  draw(cx - TextWidth(h2, hs) * 0.5f, (float)py + 268.0f, h2, hs);
}

// Saves the current back buffer as a timestamped PNG in the working folder,
// e.g. electrobench-capture-2026-12-25_09-15-30.png.
inline bool SaveCapture(const char *prefix, int w, int h) {
  if (w <= 0 || h <= 0) return false;
  const size_t rowBytes = (size_t)w * 3;
  std::vector<unsigned char> rgb((size_t)h * rowBytes);
  std::vector<unsigned char> flipped((size_t)h * rowBytes);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadBuffer(GL_BACK);
  glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
  for (int y = 0; y < h; y++)
    std::memcpy(&flipped[(size_t)y * rowBytes],
                &rgb[(size_t)(h - 1 - y) * rowBytes], rowBytes);
  const std::string path =
      std::string(prefix) + "-" + runreport::fileStamp() + ".png";
  const unsigned err = lodepng_encode24_file(path.c_str(), flipped.data(),
                                             (unsigned)w, (unsigned)h);
  if (err) {
    std::fprintf(stderr, "Could not save screenshot: %s\n",
                 lodepng_error_text(err));
    return false;
  }
  std::printf("Screenshot written: %s\n", path.c_str());
  std::fflush(stdout);
  return true;
}

} // namespace benchpause

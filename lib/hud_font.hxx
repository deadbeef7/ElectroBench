// ElectroBench - scene HUD text on the shared Michroma atlas.
//
// The three GL 3.3 scenes draw their HUD, pause menu and per-scene results in
// the same squared Michroma atlas that main.cxx uses for the results card
// (assets/fonts/mw2_card.png, metrics in lib/card_font.hxx). This header
// loads the atlas PNG as a GL texture and builds the glyph quads; the scenes
// upload and draw them through their HUD shaders.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <GL/glew.h>

#include "asset_path.hxx"
#include "card_font.hxx"

// lodepng decoder: main.cxx owns the definitions, the scenes only decode.
enum LodePNGColorType {
  LCT_GREY = 0,
  LCT_RGB = 2,
  LCT_PALETTE = 3,
  LCT_GREY_ALPHA = 4,
  LCT_RGBA = 6
};
unsigned lodepng_decode_memory(unsigned char **out, unsigned *w, unsigned *h,
                               const unsigned char *in, size_t insize,
                               LodePNGColorType colorType, unsigned bitdepth);

// Loads assets/fonts/mw2_card.png as the HUD glyph texture.
inline GLuint LoadHudFontTexture() {
  const std::string resolved = resolveAssetPath("assets/fonts/mw2_card.png");
  std::vector<unsigned char> bytes;
  if (!readAssetBinary(resolved, bytes)) {
    std::fprintf(stderr, "Cannot read HUD font %s (not on disk and not packed "
                         "into this executable)\n", resolved.c_str());
    std::exit(EXIT_FAILURE);
  }
  unsigned char *rgba = nullptr;
  unsigned w = 0, h = 0;
  const unsigned err = lodepng_decode_memory(&rgba, &w, &h, bytes.data(),
                                             bytes.size(), LCT_RGBA, 8);
  if (err != 0 || !rgba) {
    std::fprintf(stderr, "Cannot decode HUD font %s (%u)\n", resolved.c_str(),
                 err);
    std::exit(EXIT_FAILURE);
  }
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, rgba);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  std::free(rgba);
  return tex;
}

// Width of a line in pixels at a scene text scale.
inline float HudFontTextWidth(const char *text, float scale) {
  return CardFontTextWidth(text, CardFontPxForScale(scale));
}

// Appends the glyph quads for one line of text to `buf` as x, y, u, v floats.
// y is the top of the glyph cell; the pen starts at x. Returns the pen x after
// the last glyph.
inline float HudFontBuildQuads(std::vector<float> &buf, float x, float y,
                               const char *text, float scale) {
  const float px = CardFontPxForScale(scale);
  const float s = px / (float)kCardFontPx;
  const float cellH = (float)kCardFontCellH * s;
  float pen = x;
  auto push = [&](float qx, float qy, float u, float v) {
    buf.push_back(qx);
    buf.push_back(qy);
    buf.push_back(u);
    buf.push_back(v);
  };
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
    const float y0 = y, y1 = y + cellH;
    push(x0, y0, uv[0], uv[1]);
    push(x1, y0, uv[2], uv[1]);
    push(x1, y1, uv[2], uv[3]);
    push(x0, y0, uv[0], uv[1]);
    push(x1, y1, uv[2], uv[3]);
    push(x0, y1, uv[0], uv[3]);
    pen += CardFontAdvance(c) * s;
  }
  return pen;
}

// Appends one instance record per glyph for the instanced HUD draw: eight
// floats, x0, y0, x1, y1, u0, v0, u1, v1. Same placement as the quad builder.
inline float HudFontBuildInstances(std::vector<float> &buf, float x, float y,
                                   const char *text, float scale) {
  const float px = CardFontPxForScale(scale);
  const float s = px / (float)kCardFontPx;
  const float cellH = (float)kCardFontCellH * s;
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
    const float y0 = y, y1 = y + cellH;
    buf.push_back(x0);
    buf.push_back(y0);
    buf.push_back(x1);
    buf.push_back(y1);
    buf.push_back(uv[0]);
    buf.push_back(uv[1]);
    buf.push_back(uv[2]);
    buf.push_back(uv[3]);
    pen += CardFontAdvance(c) * s;
  }
  return pen;
}

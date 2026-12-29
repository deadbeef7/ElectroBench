// ElectroBench - shared text font atlas.
//
// Baked from Michroma Regular (SIL Open Font License 1.1, Vernon Adams)
// at 64 px into assets/fonts/mw2_card.png; the license text ships beside it
// as assets/fonts/Michroma-OFL.txt. Michroma is a squared, wide display face
// in the spirit of the Bank Gothic / ITC Conduit lettering of Call of Duty:
// Modern Warfare 2 (2009). Every piece of ElectroBench text uses this atlas:
// main.cxx draws the GL 2.1 results card, and the three GL 3.3 scenes draw
// their loading cards, HUD, pause menu and per-scene results through the
// scene shaders (see lib/hud_font.hxx and lib/loading_card.hxx).
//
// Layout: 8 columns x 12 rows of 130x78 cells (96 printable ASCII glyphs,
// 32..126) in a 2048x1024 RGBA8 texture. Every glyph is drawn with its pen
// origin at (padX, baseline) inside its cell, so drawing a cell at scale s
// puts the pen at x + padX*s and the baseline at yTop + baseline*s.
#pragma once

static const int kCardFontPx = 64;        // glyphs were baked at this pixel size
static const int kCardFontCols = 8;
static const int kCardFontCellW = 130;
static const int kCardFontCellH = 78;
static const int kCardFontW = 2048;
static const int kCardFontH = 1024;
static const int kCardFontPadX = 5;       // pen origin inside the cell
static const int kCardFontBaseline = 61;    // baseline row inside the cell
static const int kCardFontAscent = 58;      // tallest glyph top above baseline
static const int kCardFontDescent = 14;     // deepest glyph bottom below baseline
static const int kCardFontCap = 48;         // capital letter height

// Advance width of each glyph in 1/16 pixel units at kCardFontPx.
static const unsigned short kCardFontAdvance16[96] = {
    288, 288, 384, 768, 1072, 1936, 1216, 224,
    384, 384, 704, 704, 224, 512, 224, 512,
    976, 976, 976, 976, 1024, 976, 976, 992,
    976, 992, 224, 224, 704, 704, 704, 928,
    1120, 1088, 1056, 1072, 1104, 896, 864, 1088,
    1088, 288, 864, 1008, 832, 1408, 1168, 1072,
    992, 1072, 1040, 1072, 960, 1056, 1024, 1664,
    1088, 1088, 1024, 416, 512, 416, 544, 544,
    480, 784, 816, 784, 816, 784, 528, 800,
    800, 224, 336, 704, 288, 1232, 800, 800,
    816, 816, 496, 800, 656, 800, 800, 1120,
    816, 784, 736, 480, 224, 480, 704, 896,
};

inline bool CardFontHasGlyph(int c) { return c >= 32 && c <= 126; }

inline float CardFontAdvance(int c) {
  if (!CardFontHasGlyph(c)) return (float)kCardFontPx * 0.40f;
  return (float)kCardFontAdvance16[c - 32] / 16.0f;
}

// Advance width of a whole line in pixels at font pixel size `px`.
inline float CardFontTextWidth(const char *text, float px) {
  const float s = px / (float)kCardFontPx;
  float w = 0.0f;
  for (const char *p = text; *p; ++p) {
    const unsigned char c = (unsigned char)*p;
    w += CardFontHasGlyph(c) ? CardFontAdvance(c) : (float)kCardFontPx * 0.40f;
  }
  return w * s;
}

// Scene HUD text scale unit: 1.0 is the old 8 px glyph cell, now drawn about
// 9 px tall so the HUD lines, pause menu and per-scene results keep their
// former visual weight.
inline float CardFontPxForScale(float scale) { return 9.0f * scale; }

// UV rect [u0 v0 u1 v1] of the whole glyph cell for ASCII char c (32..126).
// Cell borders are fully transparent (3 px padding), so LINEAR filtering
// cannot bleed the neighbouring glyph into the quad.
inline void CardFontGlyphUV(int c, float uv[4]) {
  uv[0] = uv[1] = uv[2] = uv[3] = 0.0f;
  if (!CardFontHasGlyph(c)) return;
  const int g = c - 32;
  const int col = g % kCardFontCols, row = g / kCardFontCols;
  uv[0] = (float)(col * kCardFontCellW) / (float)kCardFontW;
  uv[1] = (float)(row * kCardFontCellH) / (float)kCardFontH;
  uv[2] = (float)((col + 1) * kCardFontCellW) / (float)kCardFontW;
  uv[3] = (float)((row + 1) * kCardFontCellH) / (float)kCardFontH;
}


// ElectroBench - shared text font atlas.
//
// Baked from Rajdhani SemiBold (SIL Open Font License 1.1, Indian Type
// Foundry) at 64 px into assets/fonts/rajdhani_card.png; the license text
// ships beside it as assets/fonts/Rajdhani-OFL.txt. Every piece of ElectroBench
// text uses this atlas: main.cxx draws the GL 2.1 results card and loading
// screens, and the three GL 3.3 scenes draw their HUD, pause menu and
// per-scene results through the scene HUD shaders (see lib/hud_font.hxx).
//
// Layout: 16 columns x 6 rows of 61x65 cells (96 printable ASCII glyphs,
// 32..126) in a 1024x512 RGBA8 texture. Every glyph is drawn with its pen
// origin at (padX, baseline) inside its cell, so drawing a cell at scale s
// puts the pen at x + padX*s and the baseline at yTop + baseline*s.
#pragma once

static const int kCardFontPx = 64;        // glyphs were baked at this pixel size
static const int kCardFontCols = 16;
static const int kCardFontCellW = 61;
static const int kCardFontCellH = 65;
static const int kCardFontW = 1024;
static const int kCardFontH = 512;
static const int kCardFontPadX = 7;       // pen origin inside the cell
static const int kCardFontBaseline = 51;    // baseline row inside the cell
static const int kCardFontAscent = 48;      // tallest glyph top above baseline
static const int kCardFontDescent = 11;     // deepest glyph bottom below baseline
static const int kCardFontCap = 42;         // capital letter height

// Advance width of each glyph in 1/16 pixel units at kCardFontPx.
static const unsigned short kCardFontAdvance16[96] = {
    240, 240, 352, 688, 528, 752, 624, 192,
    304, 304, 416, 560, 208, 320, 208, 416,
    544, 336, 496, 512, 544, 512, 528, 416,
    544, 528, 208, 208, 560, 560, 560, 480,
    768, 560, 560, 560, 576, 496, 464, 560,
    592, 256, 528, 560, 464, 736, 592, 560,
    544, 576, 560, 560, 448, 576, 528, 816,
    544, 528, 512, 320, 416, 320, 512, 384,
    288, 528, 528, 416, 528, 512, 336, 528,
    528, 240, 240, 464, 240, 800, 528, 512,
    528, 528, 336, 448, 352, 528, 464, 704,
    448, 480, 448, 320, 224, 320, 560, 608,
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
// 10.5 px tall so the HUD lines, pause menu and per-scene results keep their
// former visual weight.
inline float CardFontPxForScale(float scale) { return 10.5f * scale; }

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


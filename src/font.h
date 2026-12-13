// TrueType reader + exact-area anti-aliased rasterizer.
// Glyph outlines are drawn unhinted at the exact size, the same way Java2D fills a glyph outline (Processing's stext()).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Accumulation rasterizer: lines and quadratic curves, nonzero fill, exact pixel-area coverage.
class Raster {
 public:
  Raster(int w, int h);
  void moveTo(float x, float y);
  void lineTo(float x, float y);
  void quadTo(float cx, float cy, float x, float y);
  void close();
  void toAlpha(uint8_t* out) const;   // w*h bytes
  int w, h;
 private:
  void line(float x0, float y0, float x1, float y1);
  std::vector<float> acc;
  float sx = 0, sy = 0, px = 0, py = 0;
};

struct GlyphBitmap { int w = 0, h = 0, x = 0, y = 0; std::vector<uint8_t> alpha; };   // x, y: top-left relative to the pen

class Font {
 public:
  bool load(const std::string& path, int index = 0);   // .ttf, .otf with TrueType outlines, .ttc (index)
  int glyphIndex(uint32_t codepoint) const;
  float advance(int glyph, float size) const;          // pixels
  // Fills the glyph's outline with the pen at (penX, penY) inside a fresh bitmap (penX/Y are the sub-pixel phase, 0..1)
  GlyphBitmap raster(int glyph, float size, float penX, float penY) const;
  bool hasGlyph(uint32_t cp) const { return glyphIndex(cp) != 0; }
  float ascentRatio = 0.75f, descentRatio = 0.25f;     // Processing's PFont ascent/descent ('d' and 'p' at 96 px) / size
  std::string name;
  int unitsPerEm = 1000;
 private:
  struct Pt { float x, y; bool on; };
  void outline(int glyph, std::vector<std::vector<Pt>>& contours, int depth = 0) const;
  bool glyphBounds(int glyph, float& xMin, float& yMin, float& xMax, float& yMax) const;
  uint32_t table(const char* tag) const;
  std::vector<uint8_t> data;
  uint32_t base = 0, glyf = 0, loca = 0, hmtx = 0, cmapSub = 0;
  int numGlyphs = 0, numHMetrics = 0, locaFormat = 0, cmapFormat = 0;
};

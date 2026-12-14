// TrueType / OpenType (CFF) reader + exact-area anti-aliased rasterizer.
// Glyph outlines are drawn unhinted at the exact size, the same way Java2D fills a glyph outline (Processing's stext()).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Accumulation rasterizer: lines, quadratic and cubic curves, nonzero fill, exact pixel-area coverage.
class Raster {
 public:
  Raster(int w, int h);
  void moveTo(float x, float y);
  void lineTo(float x, float y);
  void quadTo(float cx, float cy, float x, float y);
  void cubicTo(float ax, float ay, float bx, float by, float x, float y);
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
  bool load(const std::string& path, int index = 0);   // UTF-8 path; .ttf, .otf (TrueType or CFF outlines), .ttc (index)
  int glyphIndex(uint32_t codepoint) const;
  float advance(int glyph, float size) const;          // pixels
  // Fills the glyph's outline with the pen at (penX, penY) inside a fresh bitmap (penX/Y are the sub-pixel phase, 0..1)
  GlyphBitmap raster(int glyph, float size, float penX, float penY) const;
  bool hasGlyph(uint32_t cp) const { return glyphIndex(cp) != 0; }
  float ascentRatio = 0.75f, descentRatio = 0.25f;     // Processing's PFont ascent/descent ('d' and 'p' at 96 px) / size
  std::string name;
  int unitsPerEm = 1000;
 private:
  struct Pt { float x, y; bool on; bool cubic = false; };   // cubic: one of the two control points of a CFF curve
  void outline(int glyph, std::vector<std::vector<Pt>>& contours, int depth = 0) const;
  bool glyphBounds(int glyph, float& xMin, float& yMin, float& xMax, float& yMax) const;
  uint32_t table(const char* tag) const;
  // CFF ("PostScript") outlines. Every read is bounds-checked, so damaged data cannot read outside the table.
  struct CffIndex { uint32_t count = 0, offs = 0, base = 0, end = 0; int offSize = 0; };
  struct CffRun;
  bool tablesInFile();
  bool loadCff(uint32_t off);
  bool cffIndex(uint32_t at, CffIndex& ix) const;
  bool cffItem(const CffIndex& ix, uint32_t i, uint32_t& a, uint32_t& b) const;
  bool cffDict(uint32_t a, uint32_t b, int op, std::vector<double>& out) const;
  CffIndex cffLocalSubrs(uint32_t dictA, uint32_t dictB) const;
  int cffFontDict(int glyph) const;
  bool cffExec(CffRun& r, uint32_t a, uint32_t b, int depth) const;
  void cffOutline(int glyph, std::vector<std::vector<Pt>>& contours) const;
  uint32_t cff = 0, cffEnd = 0, cffSelect = 0;
  CffIndex cffGlyphs, cffGlobal;
  std::vector<CffIndex> cffLocal;                      // one per font dict (a single one when the font is not CID-keyed)
  std::vector<uint8_t> data;
  uint32_t base = 0, glyf = 0, loca = 0, hmtx = 0, cmapSub = 0;
  int numGlyphs = 0, numHMetrics = 0, locaFormat = 0, cmapFormat = 0;
};

#include "font.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// ---------------- Raster (signed-area accumulation, like font-rs) ----------------

Raster::Raster(int w_, int h_) : w(w_), h(h_), acc((size_t)(w_ + 3) * h_, 0.f) {}

void Raster::moveTo(float x, float y) { close(); sx = px = x; sy = py = y; }
void Raster::lineTo(float x, float y) { line(px, py, x, y); px = x; py = y; }
void Raster::close() { if (px != sx || py != sy) line(px, py, sx, sy); px = sx; py = sy; }

void Raster::quadTo(float cx, float cy, float x, float y) {
  float ddx = px - 2 * cx + x, ddy = py - 2 * cy + y;
  float dev = ddx * ddx + ddy * ddy;
  int n = dev < 0.01f ? 1 : 1 + (int) std::floor(std::sqrt(std::sqrt(dev * 40.0f)));   // ~0.02 px flattening error
  float x0 = px, y0 = py;
  for (int i = 1; i <= n; i++) {
    float t = (float) i / n, mt = 1 - t;
    lineTo(mt * mt * x0 + 2 * mt * t * cx + t * t * x, mt * mt * y0 + 2 * mt * t * cy + t * t * y);
  }
}

void Raster::cubicTo(float ax, float ay, float bx, float by, float x, float y) {
  // the larger second difference of the control points bounds the distance between the curve and its chords
  float ux = px - 2 * ax + bx, uy = py - 2 * ay + by, vx = ax - 2 * bx + x, vy = ay - 2 * by + y;
  float dev = std::sqrt(std::max(ux * ux + uy * uy, vx * vx + vy * vy));
  int n = 1 + (int) std::floor(std::sqrt(dev * 0.75f / 0.02f));   // ~0.02 px flattening error
  float x0 = px, y0 = py;
  for (int i = 1; i <= n; i++) {
    float t = (float) i / n, mt = 1 - t, c0 = mt * mt * mt, c1 = 3 * mt * mt * t, c2 = 3 * mt * t * t, c3 = t * t * t;
    lineTo(c0 * x0 + c1 * ax + c2 * bx + c3 * x, c0 * y0 + c1 * ay + c2 * by + c3 * y);
  }
}

void Raster::line(float x0, float y0, float x1, float y1) {
  if (y0 == y1) return;
  float dir = 1;
  if (y0 > y1) { dir = -1; std::swap(x0, x1); std::swap(y0, y1); }
  float dxdy = (x1 - x0) / (y1 - y0);
  float x = x0;
  if (y0 < 0) { x -= y0 * dxdy; y0 = 0; }
  if (y1 > h) y1 = (float) h;
  int stride = w + 3;
  for (int y = (int) y0; y < (int) std::ceil(y1); y++) {
    float* row = &acc[(size_t) y * stride];
    float dy = std::min((float) (y + 1), y1) - std::max((float) y, y0);
    float xnext = x + dxdy * dy;
    float d = dy * dir;
    float xa = std::max(0.f, std::min(x, xnext)), xb = std::max(0.f, std::max(x, xnext));
    float xaf = std::floor(xa); int xai = (int) xaf;
    float xbc = std::ceil(xb); int xbi = (int) xbc;
    if (xai > w + 1) xai = w + 1;
    if (xbi <= xai + 1) {
      float xmf = 0.5f * (x + xnext) - xaf;
      row[xai] += d - d * xmf;
      if (xai + 1 < stride) row[xai + 1] += d * xmf;
    } else {
      float s = 1.0f / (xb - xa);
      float x0f = xa - xaf;
      float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
      float x1f = xb - xbc + 1;
      float am = 0.5f * s * x1f * x1f;
      row[xai] += d * a0;
      if (xbi == xai + 2) row[xai + 1] += d * (1 - a0 - am);
      else {
        float a1 = s * (1.5f - x0f);
        row[xai + 1] += d * (a1 - a0);
        for (int xi = xai + 2; xi < xbi - 1 && xi < stride; xi++) row[xi] += d * s;
        float a2 = a1 + (xbi - xai - 3) * s;
        if (xbi - 1 < stride) row[xbi - 1] += d * (1 - a2 - am);
      }
      if (xbi < stride) row[xbi] += d * am;
    }
    x = xnext;
  }
}

void Raster::toAlpha(uint8_t* out) const {
  int stride = w + 3;
  for (int y = 0; y < h; y++) {
    float a = 0;
    const float* row = &acc[(size_t) y * stride];
    for (int x = 0; x < w; x++) {
      a += row[x];
      float c = std::min(std::fabs(a), 1.0f);
      out[(size_t) y * w + x] = (uint8_t) (c * 255.0f + 0.5f);
    }
  }
}

// ---------------- TrueType ----------------

static inline uint16_t u16(const uint8_t* p) { return (uint16_t) (p[0] << 8 | p[1]); }
static inline int16_t s16(const uint8_t* p) { return (int16_t) u16(p); }
static inline uint32_t u32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }

uint32_t Font::table(const char* tag) const {
  const uint8_t* d = data.data() + base;
  int n = u16(d + 4);
  for (int i = 0; i < n; i++) {
    const uint8_t* rec = d + 12 + 16 * i;
    if (memcmp(rec, tag, 4) == 0) return u32(rec + 8);
  }
  return 0;
}

bool Font::load(const std::string& path, int index) {
  FILE* f = nullptr;
  std::wstring wide(path.size() + 1, L'\0');
  if (!MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wide[0], (int) wide.size())) return false;
  if (_wfopen_s(&f, wide.c_str(), L"rb") != 0 || !f) return false;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  data.resize(n);
  size_t got = fread(data.data(), 1, n, f); fclose(f);
  if ((long) got != n || n < 12) return false;
  base = 0; cff = 0;
  if (memcmp(data.data(), "ttcf", 4) == 0) {
    int count = (int) u32(&data[8]);
    if (index >= count) return false;
    base = u32(&data[12 + 4 * index]);
  }
  uint32_t head = table("head"), maxp = table("maxp"), hhea = table("hhea"), cmap = table("cmap");
  glyf = table("glyf"); loca = table("loca"); hmtx = table("hmtx");
  if (!head || !maxp || !hhea || !cmap || !hmtx) return false;
  if (!glyf || !loca) {   // no TrueType outlines: an OpenType font with CFF ones
    if (!tablesInFile() || !loadCff(table("CFF "))) return false;
  }
  unitsPerEm = u16(&data[head + 18]);
  locaFormat = s16(&data[head + 50]);
  numGlyphs = u16(&data[maxp + 4]);
  numHMetrics = u16(&data[hhea + 34]);
  // cmap: prefer full Unicode (3,10 / format 12), then BMP (3,1 / format 4), then platform 0
  int nsub = u16(&data[cmap + 2]); int best = -1;
  for (int i = 0; i < nsub; i++) {
    const uint8_t* r = &data[cmap + 4 + 8 * i];
    int plat = u16(r), enc = u16(r + 2); uint32_t off = cmap + u32(r + 4);
    int fmt = u16(&data[off]);
    int score = (plat == 3 && enc == 10 && fmt == 12) ? 4 : (plat == 0 && fmt == 12) ? 3 : (plat == 3 && enc == 1 && fmt == 4) ? 2 : (plat == 0 && fmt == 4) ? 1 : 0;
    if (score > best && score > 0) { best = score; cmapSub = off; cmapFormat = fmt; }
  }
  if (best < 0) return false;
  name = path;
  // Processing's PFont: ascent = height of 'd', descent = depth of 'p', measured on whole pixels at 96 px
  float x0, y0, x1, y1;
  if (glyphBounds(glyphIndex('d'), x0, y0, x1, y1)) ascentRatio = std::ceil(y1 * 96.0f / unitsPerEm) / 96.0f;
  if (glyphBounds(glyphIndex('p'), x0, y0, x1, y1)) descentRatio = std::round(-y0 * 96.0f / unitsPerEm) / 96.0f;   // 21/96 for Lexend, as Processing reports
  return true;
}

int Font::glyphIndex(uint32_t cp) const {
  const uint8_t* t = &data[cmapSub];
  if (cmapFormat == 4) {
    if (cp > 0xFFFF) return 0;
    int segX2 = u16(t + 6);
    const uint8_t* ends = t + 14; const uint8_t* starts = ends + segX2 + 2;
    const uint8_t* deltas = starts + segX2; const uint8_t* ranges = deltas + segX2;
    int lo = 0, hi = segX2 / 2 - 1;
    while (lo <= hi) {
      int mid = (lo + hi) / 2;
      if (u16(ends + 2 * mid) < cp) lo = mid + 1; else hi = mid - 1;
    }
    int i = lo; if (i >= segX2 / 2) return 0;
    uint16_t start = u16(starts + 2 * i);
    if (cp < start) return 0;
    uint16_t delta = u16(deltas + 2 * i), range = u16(ranges + 2 * i);
    if (range == 0) return (uint16_t) (cp + delta);
    const uint8_t* g = ranges + 2 * i + range + 2 * (cp - start);
    uint16_t gid = u16(g);
    return gid ? (uint16_t) (gid + delta) : 0;
  }
  if (cmapFormat == 12) {
    uint32_t n = u32(t + 12);
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
      uint32_t mid = (lo + hi) / 2;
      const uint8_t* g = t + 16 + 12 * mid;
      if (cp < u32(g)) hi = mid; else if (cp > u32(g + 4)) lo = mid + 1;
      else return (int) (u32(g + 8) + (cp - u32(g)));
    }
  }
  return 0;
}

float Font::advance(int g, float size) const {
  if (g >= numHMetrics) g = numHMetrics - 1;
  return u16(&data[hmtx + 4 * g]) * size / unitsPerEm;
}

static uint32_t glyphOffset(const std::vector<uint8_t>& d, uint32_t loca, uint32_t glyf, int fmt, int g, uint32_t& len) {
  uint32_t a, b;
  if (fmt == 0) { a = u16(&d[loca + 2 * g]) * 2u; b = u16(&d[loca + 2 * g + 2]) * 2u; }
  else { a = u32(&d[loca + 4 * g]); b = u32(&d[loca + 4 * g + 4]); }
  len = b - a;
  return glyf + a;
}

// Widens lo..hi to the turning points of a cubic (one axis), where its derivative a t^2 + b t + c is 0.
static void cubicRange(double p0, double p1, double p2, double p3, float& lo, float& hi) {
  double a = p3 - 3 * p2 + 3 * p1 - p0, b = 2 * (p2 - 2 * p1 + p0), c = p1 - p0;
  double root[2]; int n = 0;
  if (std::fabs(a) < 1e-9) { if (b != 0) root[n++] = -c / b; }
  else {
    double d = b * b - 4 * a * c;
    if (d >= 0) { d = std::sqrt(d); root[n++] = (-b + d) / (2 * a); root[n++] = (-b - d) / (2 * a); }
  }
  for (int i = 0; i < n; i++) {
    double t = root[i], m = 1 - t;
    if (t <= 0 || t >= 1) continue;
    float v = (float) (m * m * m * p0 + 3 * m * m * t * p1 + 3 * m * t * t * p2 + t * t * t * p3);
    lo = std::min(lo, v); hi = std::max(hi, v);
  }
}

bool Font::glyphBounds(int g, float& xMin, float& yMin, float& xMax, float& yMax) const {
  if (g <= 0 || g >= numGlyphs) return false;
  if (cff) {   // no stored box: take it from the curves (their control points can lie outside the glyph)
    std::vector<std::vector<Pt>> cons;
    cffOutline(g, cons);
    xMin = yMin = 1e30f; xMax = yMax = -1e30f;
    for (auto& c : cons) for (size_t i = 0; i < c.size(); i++) {
      if (c[i].on) {
        xMin = std::min(xMin, c[i].x); xMax = std::max(xMax, c[i].x); yMin = std::min(yMin, c[i].y); yMax = std::max(yMax, c[i].y);
        continue;
      }
      const Pt &p0 = c[i - 1], &p1 = c[i], &p2 = c[i + 1], &p3 = c[i + 2];   // curves are always stored as on, off, off, on
      cubicRange(p0.x, p1.x, p2.x, p3.x, xMin, xMax);
      cubicRange(p0.y, p1.y, p2.y, p3.y, yMin, yMax);
      i++;
    }
    return xMin <= xMax;
  }
  uint32_t len; uint32_t off = glyphOffset(data, loca, glyf, locaFormat, g, len);
  if (len == 0) return false;
  xMin = s16(&data[off + 2]); yMin = s16(&data[off + 4]); xMax = s16(&data[off + 6]); yMax = s16(&data[off + 8]);
  return true;
}

void Font::outline(int g, std::vector<std::vector<Pt>>& out, int depth) const {
  if (g < 0 || g >= numGlyphs || depth > 8) return;
  if (cff) { cffOutline(g, out); return; }
  uint32_t len; uint32_t off = glyphOffset(data, loca, glyf, locaFormat, g, len);
  if (len == 0) return;
  const uint8_t* p = &data[off];
  int nc = s16(p);
  if (nc >= 0) {
    const uint8_t* ends = p + 10;
    int npts = nc ? u16(ends + 2 * (nc - 1)) + 1 : 0;
    const uint8_t* q = ends + 2 * nc;
    q += 2 + u16(q);   // instructions
    std::vector<uint8_t> flags(npts);
    for (int i = 0; i < npts;) {
      uint8_t fl = *q++; flags[i++] = fl;
      if (fl & 8) { int r = *q++; while (r-- > 0 && i < npts) flags[i++] = fl; }
    }
    std::vector<Pt> pts(npts);
    int v = 0;
    for (int i = 0; i < npts; i++) {
      uint8_t fl = flags[i];
      if (fl & 2) { int dx = *q++; v += (fl & 16) ? dx : -dx; }
      else if (!(fl & 16)) { v += s16(q); q += 2; }
      pts[i].x = (float) v; pts[i].on = (fl & 1) != 0;
    }
    v = 0;
    for (int i = 0; i < npts; i++) {
      uint8_t fl = flags[i];
      if (fl & 4) { int dy = *q++; v += (fl & 32) ? dy : -dy; }
      else if (!(fl & 32)) { v += s16(q); q += 2; }
      pts[i].y = (float) v;
    }
    int start = 0;
    for (int c = 0; c < nc; c++) {
      int end = u16(ends + 2 * c);
      out.emplace_back(pts.begin() + start, pts.begin() + end + 1);
      start = end + 1;
    }
  } else {
    const uint8_t* q = p + 10;
    for (;;) {
      uint16_t fl = u16(q), gi = u16(q + 2); q += 4;
      float dx, dy;
      if (fl & 1) { dx = s16(q); dy = s16(q + 2); q += 4; } else { dx = (int8_t) q[0]; dy = (int8_t) q[1]; q += 2; }
      float a = 1, b = 0, c = 0, d = 1;
      if (fl & 8) { a = d = s16(q) / 16384.0f; q += 2; }
      else if (fl & 0x40) { a = s16(q) / 16384.0f; d = s16(q + 2) / 16384.0f; q += 4; }
      else if (fl & 0x80) { a = s16(q) / 16384.0f; b = s16(q + 2) / 16384.0f; c = s16(q + 4) / 16384.0f; d = s16(q + 6) / 16384.0f; q += 8; }
      std::vector<std::vector<Pt>> sub;
      outline(gi, sub, depth + 1);
      for (auto& con : sub) {
        for (auto& pt : con) { float x = pt.x, y = pt.y; pt.x = a * x + c * y + ((fl & 2) ? dx : 0); pt.y = b * x + d * y + ((fl & 2) ? dy : 0); }
        out.push_back(con);
      }
      if (!(fl & 0x20)) break;
    }
  }
}

// ---------------- CFF (OpenType fonts with PostScript outlines) ----------------
// Adobe Technical Notes #5176 (CFF) and #5177 (Type 2 charstrings). Hints are skipped: glyphs are drawn unhinted.

// Checks, before anything is read from them, that every table lies inside the file and the fixed-size parts are complete.
bool Font::tablesInFile() {
  const size_t size = data.size();
  if ((size_t) base + 12 > size) return false;
  int n = u16(&data[base + 4]);
  if ((size_t) base + 12 + 16 * n > size) return false;
  static const struct { const char* tag; uint32_t least; } need[] = { { "CFF ", 4 }, { "head", 54 }, { "maxp", 6 }, { "hhea", 36 }, { "hmtx", 4 }, { "cmap", 4 } };
  uint32_t at[6] = {}, length[6] = {};
  for (int i = 0; i < n; i++) {
    const uint8_t* rec = &data[base + 12 + 16 * i];
    uint32_t off = u32(rec + 8), len = u32(rec + 12);
    if ((uint64_t) off + len > size) return false;
    for (int k = 0; k < 6; k++) if (memcmp(rec, need[k].tag, 4) == 0) {
      if (length[k] || len < need[k].least) return false;   // a repeated or truncated table
      at[k] = off; length[k] = len;
    }
  }
  for (uint32_t len : length) if (!len) return false;
  cffEnd = at[0] + length[0];
  uint32_t metrics = u16(&data[at[3] + 34]);
  return metrics > 0 && metrics * 4 <= length[4];
}

bool Font::cffIndex(uint32_t at, CffIndex& ix) const {
  ix = CffIndex();
  if ((size_t) at + 2 > cffEnd) return false;
  ix.count = u16(&data[at]);
  if (ix.count == 0) { ix.end = at + 2; return true; }
  if ((size_t) at + 3 > cffEnd) return false;
  ix.offSize = data[at + 2]; ix.offs = at + 3;
  if (ix.offSize < 1 || ix.offSize > 4) return false;
  uint64_t objects = (uint64_t) ix.offs + (uint64_t) (ix.count + 1) * ix.offSize;
  if (objects > cffEnd) return false;
  ix.base = (uint32_t) objects - 1;   // offsets count from the byte before the objects
  uint32_t a;
  return cffItem(ix, ix.count - 1, a, ix.end);
}

bool Font::cffItem(const CffIndex& ix, uint32_t i, uint32_t& a, uint32_t& b) const {
  if (i >= ix.count) return false;
  auto offset = [&](uint32_t k) { uint32_t v = 0; for (int j = 0; j < ix.offSize; j++) v = v << 8 | data[ix.offs + k * ix.offSize + j]; return v; };
  uint64_t lo = (uint64_t) ix.base + offset(i), hi = (uint64_t) ix.base + offset(i + 1);
  if (lo > hi || hi > cffEnd) return false;
  a = (uint32_t) lo; b = (uint32_t) hi;
  return true;
}

// Finds one operator in a DICT (two-byte operators are 0x0C00 | second byte) and returns its operands.
bool Font::cffDict(uint32_t a, uint32_t b, int op, std::vector<double>& out) const {
  out.clear();
  while (a < b) {
    int c = data[a++];
    if (c <= 21) {
      if (c == 12) { if (a >= b) return false; c = 0x0C00 | data[a++]; }
      if (c == op) return true;
      out.clear();
    } else if (c == 28) { if (b - a < 2) return false; out.push_back(s16(&data[a])); a += 2; }
    else if (c == 29) { if (b - a < 4) return false; out.push_back((int32_t) u32(&data[a])); a += 4; }
    else if (c == 30) {   // real number: packed decimal digits. None of the operators read here uses one.
      while (a < b && (data[a] & 15) != 15 && (data[a] >> 4) != 15) a++;
      a++; out.push_back(0);
    }
    else if (c >= 32 && c <= 246) out.push_back(c - 139);
    else if (c >= 247 && c <= 254) {
      if (a >= b) return false;
      int d = data[a++];
      out.push_back(c <= 250 ? (c - 247) * 256 + d + 108 : -(c - 251) * 256 - d - 108);
    }
  }
  return false;
}

Font::CffIndex Font::cffLocalSubrs(uint32_t dictA, uint32_t dictB) const {
  CffIndex ix; std::vector<double> v;
  if (!cffDict(dictA, dictB, 18, v) || v.size() < 2 || v[0] < 0 || v[1] < 0) return ix;   // Private: size, offset
  double a = cff + v[1], b = a + v[0];
  if (b > cffEnd) return ix;
  if (!cffDict((uint32_t) a, (uint32_t) b, 19, v) || v.empty()) return ix;                // Subrs: offset from the Private DICT
  double at = a + v[0];
  if (at < 0 || at > cffEnd || !cffIndex((uint32_t) at, ix)) return CffIndex();
  return ix;
}

bool Font::loadCff(uint32_t off) {
  cff = off;
  if ((size_t) off + 4 > cffEnd || data[off] != 1) return false;
  CffIndex names, tops, strings; uint32_t a, b;
  if (!cffIndex(off + data[off + 2], names) || !cffIndex(names.end, tops) || !cffIndex(tops.end, strings) || !cffIndex(strings.end, cffGlobal)) return false;
  if (!cffItem(tops, 0, a, b)) return false;
  std::vector<double> v;
  auto offsetOf = [&](int op, uint32_t& at) {
    if (!cffDict(a, b, op, v) || v.empty() || v[0] <= 0 || off + v[0] >= cffEnd) return false;
    at = off + (uint32_t) v[0];
    return true;
  };
  uint32_t at;
  if (cffDict(a, b, 0x0C06, v) && !v.empty() && v[0] != 2) return false;   // CharstringType: only Type 2 exists in OpenType
  if (!offsetOf(17, at) || !cffIndex(at, cffGlyphs)) return false;         // CharStrings
  cffLocal.clear(); cffSelect = 0;
  if (offsetOf(0x0C24, at)) {                                              // FDArray: CID-keyed, as most CJK fonts are
    CffIndex fds;
    if (!cffIndex(at, fds) || !offsetOf(0x0C25, cffSelect)) return false;  // FDSelect
    for (uint32_t i = 0; i < fds.count; i++) {
      uint32_t fa, fb;
      if (!cffItem(fds, i, fa, fb)) return false;
      cffLocal.push_back(cffLocalSubrs(fa, fb));
    }
  } else cffLocal.push_back(cffLocalSubrs(a, b));
  return true;
}

int Font::cffFontDict(int g) const {
  if (!cffSelect) return 0;
  size_t p = cffSelect, n = cffEnd;
  if (data[p] == 0) return p + 1 + g < n ? data[p + 1 + g] : -1;
  if (data[p] != 3 || p + 3 > n) return -1;
  size_t ranges = u16(&data[p + 1]);
  if (p + 5 + 3 * ranges > n) return -1;
  size_t lo = 0, hi = ranges;   // last range whose first glyph is <= g
  while (lo < hi) { size_t mid = (lo + hi) / 2; if (u16(&data[p + 3 + 3 * mid]) <= g) lo = mid + 1; else hi = mid; }
  return lo ? data[p + 3 + 3 * (lo - 1) + 2] : -1;
}

struct Font::CffRun {
  std::vector<std::vector<Pt>>& out;
  const CffIndex& local;
  float st[48] = {}; int n = 0;   // operand stack
  float x = 0, y = 0;
  int hints = 0, steps = 0;
  bool widthSeen = false, done = false;

  void move(float dx, float dy) { x += dx; y += dy; out.emplace_back(); out.back().push_back({ x, y, true }); }
  void line(float dx, float dy) { x += dx; y += dy; if (!out.empty()) out.back().push_back({ x, y, true }); }
  void curve(float ax, float ay, float bx, float by, float cx, float cy) {
    if (out.empty()) return;
    auto& c = out.back();
    x += ax; y += ay; c.push_back({ x, y, false, true });
    x += bx; y += by; c.push_back({ x, y, false, true });
    x += cx; y += cy; c.push_back({ x, y, true });
  }
  // The first stack-clearing operator may carry the glyph's width before its own operands; returns where those start.
  int args(bool extra) { int from = !widthSeen && extra ? 1 : 0; widthSeen = true; return from; }
  void stems() { args((n & 1) != 0); hints += n / 2; n = 0; }
};

bool Font::cffExec(CffRun& r, uint32_t a, uint32_t b, int depth) const {
  if (depth > 10) return false;
  float* s = r.st;
  while (a < b && !r.done) {
    if (++r.steps > 200000) return false;
    int c = data[a++];
    if (c >= 32 || c == 28) {   // operand
      if (r.n >= 48) return false;
      float v;
      if (c == 28) { if (b - a < 2) return false; v = s16(&data[a]); a += 2; }
      else if (c <= 246) v = (float) (c - 139);
      else if (c == 255) { if (b - a < 4) return false; v = (int32_t) u32(&data[a]) / 65536.0f; a += 4; }
      else { if (a >= b) return false; int d = data[a++]; v = (float) (c <= 250 ? (c - 247) * 256 + d + 108 : -(c - 251) * 256 - d - 108); }
      s[r.n++] = v;
      continue;
    }
    int n = r.n, i = 0;
    switch (c) {
      case 1: case 3: case 18: case 23: r.stems(); break;        // hstem, vstem, hstemhm, vstemhm
      case 19: case 20:                                          // hintmask, cntrmask (may follow implicit vstems)
        r.stems();
        if (b - a < (uint32_t) (r.hints + 7) / 8) return false;
        a += (r.hints + 7) / 8;
        break;
      case 21: i = r.args(n > 2); if (n - i < 2) return false; r.move(s[i], s[i + 1]); r.n = 0; break;   // rmoveto
      case 22: i = r.args(n > 1); if (n - i < 1) return false; r.move(s[i], 0); r.n = 0; break;          // hmoveto
      case 4:  i = r.args(n > 1); if (n - i < 1) return false; r.move(0, s[i]); r.n = 0; break;          // vmoveto
      case 5: for (; i + 2 <= n; i += 2) r.line(s[i], s[i + 1]); r.n = 0; break;                         // rlineto
      case 6: case 7: {                                          // hlineto, vlineto: alternating directions
        bool horizontal = c == 6;
        for (; i < n; i++, horizontal = !horizontal) horizontal ? r.line(s[i], 0) : r.line(0, s[i]);
        r.n = 0; break;
      }
      case 8: case 24:                                           // rrcurveto, rcurveline
        for (; i + 6 <= n; i += 6) r.curve(s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
        if (c == 24 && i + 2 <= n) r.line(s[i], s[i + 1]);
        r.n = 0; break;
      case 25:                                                   // rlinecurve
        for (; i + 8 <= n; i += 2) r.line(s[i], s[i + 1]);
        if (i + 6 <= n) r.curve(s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
        r.n = 0; break;
      case 26: case 27: {                                        // vvcurveto, hhcurveto
        float d = 0;
        if (n & 1) d = s[i++];
        for (; i + 4 <= n; i += 4, d = 0) {
          if (c == 26) r.curve(d, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
          else r.curve(s[i], d, s[i + 1], s[i + 2], s[i + 3], 0);
        }
        r.n = 0; break;
      }
      case 30: case 31: {                                        // vhcurveto, hvcurveto: alternating start tangents
        bool horizontal = c == 31;
        for (; i + 4 <= n; i += 4, horizontal = !horizontal) {
          float last = n - i == 5 ? s[i + 4] : 0;
          if (horizontal) r.curve(s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
          else r.curve(0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
        }
        r.n = 0; break;
      }
      case 10: case 29: {                                        // callsubr, callgsubr
        if (n < 1) return false;
        const CffIndex& subrs = c == 10 ? r.local : cffGlobal;
        int k = (int) s[--r.n] + (subrs.count < 1240 ? 107 : subrs.count < 33900 ? 1131 : 32768);
        uint32_t sa, sb;
        if (k < 0 || !cffItem(subrs, (uint32_t) k, sa, sb) || !cffExec(r, sa, sb, depth + 1)) return false;
        break;
      }
      case 11: return true;                                      // return
      case 14: r.args(n == 1 || n == 5); r.done = true; return true;   // endchar
      case 12: {
        if (a >= b) return false;
        int e = data[a++];
        if (e == 0) {}                                           // dotsection: an old hint
        else if (e == 34 && n >= 7) {                            // hflex
          r.curve(s[0], 0, s[1], s[2], s[3], 0); r.curve(s[4], 0, s[5], -s[2], s[6], 0);
        } else if (e == 35 && n >= 13) {                         // flex
          r.curve(s[0], s[1], s[2], s[3], s[4], s[5]); r.curve(s[6], s[7], s[8], s[9], s[10], s[11]);
        } else if (e == 36 && n >= 9) {                          // hflex1
          r.curve(s[0], s[1], s[2], s[3], s[4], 0); r.curve(s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
        } else if (e == 37 && n >= 11) {                         // flex1
          float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
          bool horizontal = std::fabs(dx) > std::fabs(dy);
          r.curve(s[0], s[1], s[2], s[3], s[4], s[5]);
          r.curve(s[6], s[7], s[8], s[9], horizontal ? s[10] : -dx, horizontal ? -dy : s[10]);
        } else return false;                                     // arithmetic, storage and conditional operators are not supported
        r.n = 0; break;
      }
      default: return false;
    }
  }
  return true;
}

void Font::cffOutline(int g, std::vector<std::vector<Pt>>& out) const {
  uint32_t a, b; int fd = cffFontDict(g);
  if (g < 0 || fd < 0 || fd >= (int) cffLocal.size() || !cffItem(cffGlyphs, (uint32_t) g, a, b)) return;
  CffRun r{ out, cffLocal[fd] };
  if (!cffExec(r, a, b, 0)) out.clear();
  // a moveto with nothing drawn after it is invisible and must not count towards the glyph's size
  out.erase(std::remove_if(out.begin(), out.end(), [](const std::vector<Pt>& c) { return c.size() < 2; }), out.end());
}

GlyphBitmap Font::raster(int g, float size, float penX, float penY) const {
  GlyphBitmap bm;
  std::vector<std::vector<Pt>> cons;
  outline(g, cons);
  if (cons.empty()) return bm;
  float s = size / unitsPerEm;
  float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
  for (auto& c : cons) for (auto& p : c) {
    float x = penX + p.x * s, y = penY - p.y * s;
    minX = std::min(minX, x); maxX = std::max(maxX, x); minY = std::min(minY, y); maxY = std::max(maxY, y);
  }
  if (!(minX > -1e6f && minY > -1e6f && maxX < 1e6f && maxY < 1e6f)) return bm;   // damaged CFF data can give any coordinate
  bm.x = (int) std::floor(minX) - 1; bm.y = (int) std::floor(minY) - 1;
  bm.w = (int) std::ceil(maxX) - bm.x + 1; bm.h = (int) std::ceil(maxY) - bm.y + 1;
  if (bm.w <= 0 || bm.h <= 0 || bm.w > 4096 || bm.h > 4096) { bm.w = bm.h = 0; return bm; }
  Raster r(bm.w, bm.h);
  auto X = [&](const Pt& p) { return penX + p.x * s - bm.x; };
  auto Y = [&](const Pt& p) { return penY - p.y * s - bm.y; };
  for (auto& c : cons) {
    size_t n = c.size(); if (n < 2) continue;
    // start on an on-curve point (or the midpoint of the first two off-curve points)
    size_t first = 0; while (first < n && !c[first].on) first++;
    float startX, startY;
    if (first == n) { startX = (X(c[0]) + X(c[1])) * 0.5f; startY = (Y(c[0]) + Y(c[1])) * 0.5f; first = 0; }
    else { startX = X(c[first]); startY = Y(c[first]); }
    r.moveTo(startX, startY);
    bool haveCtrl = false; float cx = 0, cy = 0;
    for (size_t k = 1; k <= n; k++) {
      const Pt& p = c[(first + k) % n];
      float x = X(p), y = Y(p);
      if (p.cubic) {   // CFF contours start on the curve, so both control points and the end follow in order
        const Pt &q = c[(first + k + 1) % n], &e = c[(first + k + 2) % n];
        r.cubicTo(x, y, X(q), Y(q), X(e), Y(e));
        k += 2;
      } else if (p.on) {
        if (haveCtrl) r.quadTo(cx, cy, x, y); else r.lineTo(x, y);
        haveCtrl = false;
      } else {
        if (haveCtrl) { float mx = (cx + x) * 0.5f, my = (cy + y) * 0.5f; r.quadTo(cx, cy, mx, my); }
        cx = x; cy = y; haveCtrl = true;
      }
    }
    if (haveCtrl) r.quadTo(cx, cy, startX, startY);
    r.close();
  }
  bm.alpha.resize((size_t) bm.w * bm.h);
  r.toAlpha(bm.alpha.data());
  return bm;
}

#include "font.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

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
  if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  data.resize(n);
  size_t got = fread(data.data(), 1, n, f); fclose(f);
  if ((long) got != n || n < 12) return false;
  base = 0;
  if (memcmp(data.data(), "ttcf", 4) == 0) {
    int count = (int) u32(&data[8]);
    if (index >= count) return false;
    base = u32(&data[12 + 4 * index]);
  }
  uint32_t head = table("head"), maxp = table("maxp"), hhea = table("hhea"), cmap = table("cmap");
  glyf = table("glyf"); loca = table("loca"); hmtx = table("hmtx");
  if (!head || !maxp || !hhea || !cmap || !glyf || !loca || !hmtx) return false;   // CFF outlines are not supported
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

bool Font::glyphBounds(int g, float& xMin, float& yMin, float& xMax, float& yMax) const {
  if (g <= 0 || g >= numGlyphs) return false;
  uint32_t len; uint32_t off = glyphOffset(data, loca, glyf, locaFormat, g, len);
  if (len == 0) return false;
  xMin = s16(&data[off + 2]); yMin = s16(&data[off + 4]); xMax = s16(&data[off + 6]); yMax = s16(&data[off + 8]);
  return true;
}

void Font::outline(int g, std::vector<std::vector<Pt>>& out, int depth) const {
  if (g < 0 || g >= numGlyphs || depth > 8) return;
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
      if (p.on) {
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

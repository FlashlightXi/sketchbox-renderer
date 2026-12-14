// Sketchbox: Processing-style drawing for C++ sketches.
// A sketch is one .cpp file that defines setup() and draw() (and optionally seek()). Sketchbox compiles it,
// runs it in the preview window, and exports it to video on the graphics card.
//
//   #include "sketchbox.h"
//   void setup() { size(1920, 1080); setLength(600); }
//   void draw()  { background(17); fill(255, 0, 0); rect(100 + frame(), 100, 200, 50, 8); }
//
// Coordinates are pixels from the top-left corner, like Processing. Colours are 0xAARRGGBB (see color()).
#pragma once
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>

typedef uint32_t color;

struct PImage { int id = -1; int width = 0, height = 0; bool ok() const { return id >= 0 && width > 0 && height > 0; } };
struct PFont { int id = -1; bool ok() const { return id >= 0; } };

enum SbConst {
  CORNER = 0, CENTER = 3,               // rectMode / imageMode / textAlign
  LEFT = 37, RIGHT = 39,                // textAlign horizontal
  TOP = 101, BOTTOM = 102, BASELINE = 0 // textAlign vertical
};

// Function table the host fills in (shared between Sketchbox.exe and sketch DLLs; change SB_API_VERSION when it changes).
#define SB_API_VERSION 3
struct SbApi {
  int version;
  void (*size)(int w, int h);
  void (*setLength)(int frames);
  void (*setFrameRate)(float fps);
  int (*frame)();
  int (*width)();
  int (*height)();
  double (*millis)();
  void (*background)(color c);
  void (*fill)(color c);
  void (*noFill)();
  void (*stroke)(color c);
  void (*noStroke)();
  void (*strokeWeight)(float w);
  void (*rectMode)(int m);
  void (*imageMode)(int m);
  void (*rect)(float x, float y, float w, float h, float tl, float tr, float br, float bl);
  void (*ellipse)(float x, float y, float w, float h);
  void (*line)(float x1, float y1, float x2, float y2);
  void (*image)(PImage img, float x, float y);
  void (*tint)(color c);
  void (*noTint)();
  PFont (*loadFont)(const char* pathOrSystemName);
  int (*fontHas)(PFont f, uint32_t codepoint);
  void (*textFont)(PFont f, float size);
  void (*textAlign)(int h, int v);
  void (*text)(const char* utf8, float x, float y);
  float (*textWidth)(const char* utf8);
  float (*textAscent)();
  float (*textDescent)();
  PImage (*loadImage)(const char* path);
  PImage (*resizeImage)(PImage img, int w, int h);    // returns a new image (area-averaged when shrinking)
  PImage (*roundImage)(PImage img, float radius);     // returns a copy with rounded, anti-aliased corners
  const char* (*loadText)(const char* path, int* length);   // whole file; valid until the next call
  const char* (*sketchPath)();                        // folder of the sketch, with a trailing slash
  void (*println)(const char* utf8);
  void (*clip)(float x, float y, float w, float h);   // draw only inside this rectangle (w <= 0: no clipping)
  void (*triangle)(float x1, float y1, float x2, float y2, float x3, float y3);
  void (*textSize)(float size);
  void (*freeImage)(PImage img);
  void (*preloadImages)(const char* const* paths, int n);   // decode many files at once on all CPU cores
  void (*pixelDensity)(int d);                        // render d pixels per unit: size(1920,1080) + pixelDensity(2) = 4K video
  int (*getPixelDensity)();
};

#ifndef SB_HOST
// ---------------- sketch side ----------------
extern SbApi* sb;

inline color color4(int r, int g, int b, int a = 255) {
  auto c = [](int v) { return (uint32_t) (v < 0 ? 0 : v > 255 ? 255 : v); };
  return c(a) << 24 | c(r) << 16 | c(g) << 8 | c(b);
}
inline color gray(int v, int a = 255) { return color4(v, v, v, a); }
inline color hexColor(uint32_t rgb, int a = 255) { return (color) ((uint32_t) (a < 0 ? 0 : a > 255 ? 255 : a) << 24 | (rgb & 0xFFFFFF)); }
inline float red(color c) { return (float) ((c >> 16) & 255); }
inline float green(color c) { return (float) ((c >> 8) & 255); }
inline float blue(color c) { return (float) (c & 255); }
inline float alpha(color c) { return (float) (c >> 24); }
inline color withAlpha(color c, float a) { return color4((int) red(c), (int) green(c), (int) blue(c), (int) a); }   // Processing's fill(c, a)
inline color lerpColor(color a, color b, float t) {
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  auto L = [t](float x, float y) { return (int) std::round(x + (y - x) * t); };
  return color4(L(red(a), red(b)), L(green(a), green(b)), L(blue(a), blue(b)), L(alpha(a), alpha(b)));
}

// Processing-style math
const float PI = 3.14159265358979f, TWO_PI = 6.28318530717959f, HALF_PI = 1.57079632679490f;
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float map(float v, float a, float b, float c, float d) { return c + (d - c) * ((v - a) / (b - a)); }
inline float constrain(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline int constrain(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Drawing (all colours: 0xAARRGGBB; the gray/r,g,b overloads build one)
inline void size(int w, int h) { sb->size(w, h); }
// Same layout, more pixels: size(1920, 1080); pixelDensity(2); renders and exports 3840x2160.
// width()/height(), coordinates, text sizes and image sizes stay in the size() units; resizeImage() keeps d times the pixels.
inline void pixelDensity(int d) { sb->pixelDensity(d); }
inline int displayDensity() { return sb->getPixelDensity(); }
inline void setLength(int frames) { sb->setLength(frames); }      // number of frames in the video (seek bar + export length)
inline void frameRate(float fps) { sb->setFrameRate(fps); }       // preview and video frame rate (default 60)
inline int frame() { return sb->frame(); }                        // frame being drawn: 0 .. length-1
inline int width() { return sb->width(); }
inline int height() { return sb->height(); }
inline double millis() { return sb->millis(); }
inline void background(color c) { sb->background(c); }
inline void background(float g) { sb->background(gray((int) g)); }
inline void background(int g) { sb->background(gray(g)); }
inline void background(int r, int g, int b) { sb->background(color4(r, g, b)); }
inline void fill(color c) { sb->fill(c); }               // a colour: 0xAARRGGBB, color4(), hexColor() ...
inline void fill(int g) { sb->fill(gray(g)); }             // like Processing: fill(255) is white
inline void fill(float g) { sb->fill(gray((int) g)); }
inline void fill(double g) { sb->fill(gray((int) g)); }
inline void fill(color c, float a) { sb->fill(withAlpha(c, a)); }
inline void fill(int g, float a) { sb->fill(gray(g, (int) a)); }
inline void fill(int r, int g, int b, float a = 255) { sb->fill(color4(r, g, b, (int) a)); }
inline void noFill() { sb->noFill(); }
inline void stroke(color c) { sb->stroke(c); }
inline void stroke(int g) { sb->stroke(gray(g)); }
inline void stroke(float g) { sb->stroke(gray((int) g)); }
inline void stroke(double g) { sb->stroke(gray((int) g)); }
inline void stroke(color c, float a) { sb->stroke(withAlpha(c, a)); }
inline void stroke(int g, float a) { sb->stroke(gray(g, (int) a)); }
inline void stroke(int r, int g, int b, float a = 255) { sb->stroke(color4(r, g, b, (int) a)); }
inline void noStroke() { sb->noStroke(); }
inline void strokeWeight(float w) { sb->strokeWeight(w); }
inline void rectMode(int m) { sb->rectMode(m); }
inline void imageMode(int m) { sb->imageMode(m); }
inline void rect(float x, float y, float w, float h) { sb->rect(x, y, w, h, 0, 0, 0, 0); }
inline void rect(float x, float y, float w, float h, float r) { sb->rect(x, y, w, h, r, r, r, r); }
inline void rect(float x, float y, float w, float h, float tl, float tr, float br, float bl) { sb->rect(x, y, w, h, tl, tr, br, bl); }
inline void ellipse(float x, float y, float w, float h) { sb->ellipse(x, y, w, h); }
inline void triangle(float x1, float y1, float x2, float y2, float x3, float y3) { sb->triangle(x1, y1, x2, y2, x3, y3); }
inline void textSize(float s) { sb->textSize(s); }
inline void line(float x1, float y1, float x2, float y2) { sb->line(x1, y1, x2, y2); }
inline void image(PImage img, float x, float y) { if (img.ok()) sb->image(img, x, y); }
inline void tint(color c) { sb->tint(c); }
inline void tint(int g, float a) { sb->tint(gray(g, (int) a)); }
inline void noTint() { sb->noTint(); }
inline void clip(float x, float y, float w, float h) { sb->clip(x, y, w, h); }
inline void noClip() { sb->clip(0, 0, 0, 0); }

// Text: fonts are .ttf or .otf files (path relative to the sketch folder) or installed font names ("Segoe UI").
// text() places strings at exact sub-pixel positions.
inline PFont loadFont(const std::string& p) { return sb->loadFont(p.c_str()); }
inline bool fontHas(PFont f, uint32_t cp) { return sb->fontHas(f, cp) != 0; }
inline void textFont(PFont f, float size) { sb->textFont(f, size); }
inline void textAlign(int h, int v = BASELINE) { sb->textAlign(h, v); }
inline void text(const std::string& s, float x, float y) { sb->text(s.c_str(), x, y); }
inline float textWidth(const std::string& s) { return sb->textWidth(s.c_str()); }
inline float textAscent() { return sb->textAscent(); }
inline float textDescent() { return sb->textDescent(); }

// Images: .jpg / .png / .bmp / .gif (path relative to the sketch folder)
inline PImage loadImage(const std::string& p) { return sb->loadImage(p.c_str()); }
inline PImage resizeImage(PImage img, int w, int h) { return img.ok() ? sb->resizeImage(img, w, h) : img; }
inline PImage roundImage(PImage img, float r) { return img.ok() ? sb->roundImage(img, r) : img; }
inline void freeImage(PImage img) { if (img.ok()) sb->freeImage(img); }   // free a big original after making smaller copies
// Decode many images in parallel; the following loadImage() calls for these paths return instantly.
inline void preloadImages(const std::vector<std::string>& paths) {
  std::vector<const char*> p; for (auto& s : paths) p.push_back(s.c_str());
  sb->preloadImages(p.data(), (int) p.size());
}

// Files
inline std::string sketchPath() { return sb->sketchPath(); }
inline std::string loadText(const std::string& p) { int n = 0; const char* t = sb->loadText(p.c_str(), &n); return t ? std::string(t, n) : std::string(); }
inline std::vector<std::string> loadStrings(const std::string& p) {
  std::string t = loadText(p); std::vector<std::string> out; size_t a = 0;
  if (t.empty()) return out;
  while (a <= t.size()) {
    size_t b = t.find('\n', a); if (b == std::string::npos) b = t.size();
    std::string ln = t.substr(a, b - a); if (!ln.empty() && ln.back() == '\r') ln.pop_back();
    if (!(b == t.size() && ln.empty())) out.push_back(ln);
    a = b + 1;
  }
  return out;
}
inline void println(const std::string& s) { sb->println(s.c_str()); }

// The sketch defines these (seek is optional: called after a jump so smoothed values can snap to the new frame).
void setup();
void draw();
void seek(int frame);

#ifndef SB_NO_ENTRY
SbApi* sb = nullptr;
extern "C" __declspec(dllexport) int sb_version() { return SB_API_VERSION; }
extern "C" __declspec(dllexport) void sb_bind(SbApi* api) { sb = api; }
extern "C" __declspec(dllexport) void sb_setup() { setup(); }
extern "C" __declspec(dllexport) void sb_draw() { draw(); }
extern "C" __declspec(dllexport) void sb_seek(int f) { seek(f); }
// seek() is optional: without one, a default that does nothing is linked in
void sb_default_seek(int) {}
#pragma comment(linker, "/alternatename:?seek@@YAXH@Z=?sb_default_seek@@YAXH@Z")
#endif
#endif

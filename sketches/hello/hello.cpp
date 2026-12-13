#include "sketchbox.h"

PFont font;

// Runs once when the sketch starts.
void setup() {
  size(1920, 1080);      // video size in pixels
  frameRate(60);
  setLength(10 * 60);    // 10 seconds of video
  font = loadFont("Segoe UI");   // an installed font, or a .ttf in this sketch's data folder
}

// Runs for every frame. frame() counts 0, 1, 2 ... up to the length.
void draw() {
  background(17);
  float t = frame() / 60.0f;
  noStroke();
  for (int i = 0; i < 12; i++) {
    float a = t * 1.5f + i * TWO_PI / 12;
    fill(lerpColor(hexColor(0x4F8CFF), hexColor(0x3FB950), i / 11.0f));
    ellipse(960 + cos(a) * 320, 600 + sin(a) * 220, 70, 70);
  }
  fill(255);
  textFont(font, 72);
  textAlign(CENTER, CENTER);
  text("Hello, Sketchbox", width() / 2, 240);
  fill(140);
  textFont(font, 30);
  text("frame " + std::to_string(frame()), width() / 2, 980);
}

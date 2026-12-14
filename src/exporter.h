// Video export without ffmpeg: canvas -> NV12 (shader) -> an encoder -> MP4.
// NVIDIA: NVENC straight from GPU memory (only the compressed stream is read back).
// Anything else: Windows' own H.264 encoder (Media Foundation), hardware if the PC has one, else on the CPU.
#pragma once
#include <string>

namespace exporter {

enum Encoder { AUTO = 0, WINDOWS = 1, CPU = 2 };   // AUTO: NVENC when there is one

struct Options {
  std::string output;          // .mp4 path (UTF-8)
  float fps = 60;
  int quality = 19;            // NVENC constant quality (lower = better); mapped to 0-100 for the others
  Encoder encoder = AUTO;
  bool hevc = true;            // NVENC only: HEVC encodes ~14% faster than H.264 and makes smaller files
};

bool start(int width, int height, const Options& o, std::string& err);
void pushFrame();              // call after each frame is drawn (canvas complete)
bool finish(std::string& err); // flushes the encoder and writes the MP4 index; false if anything failed
const char* encoderName();     // of the export started last
bool hasNvenc();               // can AUTO use NVENC on this PC?

}  // namespace exporter

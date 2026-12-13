// Video export: canvas -> NV12 on the GPU -> async readback -> ffmpeg (NVENC) on a writer thread.
#pragma once
#include <string>

namespace exporter {

struct Options {
  std::string output;          // .mp4 path
  std::string ffmpeg = "ffmpeg";
  float fps = 60;
  int quality = 19;            // NVENC -cq (lower = better); libx264 -crf when NVENC is missing
};

bool start(int width, int height, const Options& o, std::string& err);
void pushFrame();              // call after each frame is drawn (canvas complete)
bool finish(std::string& err); // waits for the encoder; false if ffmpeg failed
bool usingNvenc();

}  // namespace exporter

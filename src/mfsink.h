// Fallback export for PCs without NVENC: Windows' Media Foundation encodes H.264 and writes the MP4.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct IMFSinkWriter;

class MfSink {
 public:
  // quality: 0-100
  // hardware: allow the PC's hardware encoder (Intel Quick Sync, AMD, ...); otherwise Microsoft's CPU one
  bool open(const std::string& utf8Path, int width, int height, double fps, bool hardware, int quality, std::string& err);
  bool push(const uint8_t* nv12);   // width * height * 3/2 bytes, copied; blocks while the encoder is behind
  bool close();

 private:
  void run();
  IMFSinkWriter* writer_ = nullptr;
  unsigned long stream_ = 0;
  size_t bytes_ = 0;
  int width_ = 0;
  long long frameTime_ = 0, frames_ = 0;
  std::thread thread_;
  std::mutex mu_;
  std::condition_variable cv_, cvFree_;
  std::deque<std::vector<uint8_t>> queue_, free_;
  bool done_ = false, failed_ = false;
};

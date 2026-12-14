// Minimal MP4 writer for one H.264 or HEVC video track (no B-frames), fed with the encoder's Annex B packets.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

class Mp4Writer {
 public:
  bool open(const std::string& utf8Path, int width, int height, double fps, bool hevc);
  bool addFrame(const uint8_t* annexB, size_t size, bool keyframe);   // one access unit
  bool close();                                                       // writes the index; false if anything failed

 private:
  FILE* f_ = nullptr;
  bool failed_ = false, hevc_ = false;
  int w_ = 0, h_ = 0;
  uint32_t timescale_ = 60000, delta_ = 1000, perChunk_ = 60;
  uint64_t mdatStart_ = 0, pos_ = 0;
  std::vector<uint8_t> vps_, sps_, pps_, sample_;
  std::vector<uint32_t> sizes_, keys_;
  std::vector<uint64_t> chunks_;
  void put(const void* p, size_t n);
};

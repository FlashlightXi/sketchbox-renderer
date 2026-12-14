#include "mp4.h"
#include <cmath>
#include <cstring>
#include <windows.h>

namespace {
using Buf = std::vector<uint8_t>;
void u8(Buf& b, uint32_t v) { b.push_back((uint8_t) v); }
void u16(Buf& b, uint32_t v) { u8(b, v >> 8); u8(b, v); }
void u32(Buf& b, uint32_t v) { u16(b, v >> 16); u16(b, v); }
void u64(Buf& b, uint64_t v) { u32(b, (uint32_t) (v >> 32)); u32(b, (uint32_t) v); }
void zeros(Buf& b, int n) { b.insert(b.end(), n, 0); }
void str(Buf& b, const char* s) { b.insert(b.end(), s, s + strlen(s)); }
void bytes(Buf& b, const Buf& s) { b.insert(b.end(), s.begin(), s.end()); }
Buf box(const char* type, const Buf& body) { Buf b; u32(b, (uint32_t) body.size() + 8); str(b, type); bytes(b, body); return b; }
// HEVC decoder configuration (hvcC); the profile/level bytes are copied out of the SPS
Buf hevcConfig(const Buf& vps, const Buf& sps, const Buf& pps) {
  Buf r;   // SPS without emulation prevention bytes
  for (size_t i = 0; i < sps.size() && r.size() < 16; i++) if (!(i >= 2 && sps[i] == 3 && sps[i - 1] == 0 && sps[i - 2] == 0)) r.push_back(sps[i]);
  r.resize(16);
  Buf c; u8(c, 1);
  c.insert(c.end(), r.begin() + 3, r.begin() + 15);    // profile space/tier/idc, compatibility, constraints, level
  u16(c, 0xF000); u8(c, 0xFC); u8(c, 0xFD); u8(c, 0xF8); u8(c, 0xF8); u16(c, 0);   // 4:2:0, 8-bit
  u8(c, 0x0F); u8(c, 3);                                 // one temporal layer, 4-byte lengths, three arrays
  auto array = [&](int type, const Buf& nal) { u8(c, 0x80 | type); u16(c, 1); u16(c, (uint32_t) nal.size()); bytes(c, nal); };
  array(32, vps); array(33, sps); array(34, pps);
  return c;
}
void matrix(Buf& b) { const uint32_t m[9] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000 }; for (uint32_t v : m) u32(b, v); }
}  // namespace

void Mp4Writer::put(const void* p, size_t n) {
  if (!failed_ && fwrite(p, 1, n, f_) != n) failed_ = true;
  pos_ += n;
}

bool Mp4Writer::open(const std::string& path, int width, int height, double fps, bool hevc) {
  wchar_t wide[MAX_PATH * 4];
  if (!MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide, MAX_PATH * 4)) return false;
  if (_wfopen_s(&f_, wide, L"wb") != 0 || !f_) return false;
  setvbuf(f_, nullptr, _IOFBF, 1 << 20);
  failed_ = false; hevc_ = hevc; w_ = width; h_ = height; pos_ = 0;
  timescale_ = (uint32_t) llround(fps * 1000); delta_ = 1000;
  perChunk_ = (uint32_t) (fps + 0.5); if (perChunk_ < 1) perChunk_ = 1;
  vps_.clear(); sps_.clear(); pps_.clear(); sizes_.clear(); keys_.clear(); chunks_.clear();
  Buf head, ftyp; str(ftyp, "isom"); u32(ftyp, 0x200); str(ftyp, hevc ? "isomiso2hvc1mp41" : "isomiso2avc1mp41");
  head = box("ftyp", ftyp);
  put(head.data(), head.size());
  mdatStart_ = pos_;
  Buf mdat; u32(mdat, 1); str(mdat, "mdat"); u64(mdat, 0);   // 64-bit size, patched in close()
  put(mdat.data(), mdat.size());
  return true;
}

bool Mp4Writer::addFrame(const uint8_t* d, size_t n, bool keyframe) {
  sample_.clear();
  auto startCode = [&](size_t i, size_t& len) {
    if (i + 3 <= n && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) { len = 3; return true; }
    if (i + 4 <= n && d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 0 && d[i + 3] == 1) { len = 4; return true; }
    return false;
  };
  size_t i = 0, len = 0;
  while (i < n && !startCode(i, len)) i++;
  while (i < n) {
    size_t a = i + len, b = a, next = 0;
    while (b < n && !startCode(b, next)) b++;
    if (b > a) {
      // parameter sets go in the header (avcC / hvcC), access unit delimiters are dropped
      int type = hevc_ ? (d[a] >> 1) & 63 : d[a] & 31;
      Buf* set = hevc_ ? (type == 32 ? &vps_ : type == 33 ? &sps_ : type == 34 ? &pps_ : nullptr) : (type == 7 ? &sps_ : type == 8 ? &pps_ : nullptr);
      if (set) { if (set->empty()) set->assign(d + a, d + b); }
      else if (type != (hevc_ ? 35 : 9)) { u32(sample_, (uint32_t) (b - a)); sample_.insert(sample_.end(), d + a, d + b); }
    }
    i = b; len = next;
  }
  if (sizes_.size() % perChunk_ == 0) chunks_.push_back(pos_);
  sizes_.push_back((uint32_t) sample_.size());
  if (keyframe) keys_.push_back((uint32_t) sizes_.size());
  put(sample_.data(), sample_.size());
  return !failed_;
}

bool Mp4Writer::close() {
  if (!f_) return false;
  uint64_t mdatSize = pos_ - mdatStart_;
  uint32_t count = (uint32_t) sizes_.size();
  uint32_t duration = count * delta_;
  if (count && sps_.size() >= 4 && !pps_.empty() && (!hevc_ || !vps_.empty())) {
    Buf config;
    if (hevc_) config = box("hvcC", hevcConfig(vps_, sps_, pps_));
    else {
      Buf avcC;
      u8(avcC, 1); u8(avcC, sps_[1]); u8(avcC, sps_[2]); u8(avcC, sps_[3]); u8(avcC, 0xFF);
      u8(avcC, 0xE1); u16(avcC, (uint32_t) sps_.size()); bytes(avcC, sps_);
      u8(avcC, 1); u16(avcC, (uint32_t) pps_.size()); bytes(avcC, pps_);
      if (sps_[1] >= 100) { u8(avcC, 0xFD); u8(avcC, 0xF8); u8(avcC, 0xF8); u8(avcC, 0); }   // 4:2:0, 8-bit
      config = box("avcC", avcC);
    }

    Buf colr; str(colr, "nclx"); u16(colr, 1); u16(colr, 1); u16(colr, 1); u8(colr, 0);   // BT.709, limited range

    Buf avc1; zeros(avc1, 6); u16(avc1, 1); zeros(avc1, 16); u16(avc1, w_); u16(avc1, h_);
    u32(avc1, 0x480000); u32(avc1, 0x480000); u32(avc1, 0); u16(avc1, 1); zeros(avc1, 32); u16(avc1, 24); u16(avc1, 0xFFFF);
    bytes(avc1, config); bytes(avc1, box("colr", colr));

    Buf stsd; u32(stsd, 0); u32(stsd, 1); bytes(stsd, box(hevc_ ? "hvc1" : "avc1", avc1));
    Buf stts; u32(stts, 0); u32(stts, 1); u32(stts, count); u32(stts, delta_);
    Buf stss; u32(stss, 0); u32(stss, (uint32_t) keys_.size()); for (uint32_t k : keys_) u32(stss, k);
    uint32_t tail = count % perChunk_, chunkCount = (uint32_t) chunks_.size();
    Buf stsc; u32(stsc, 0);
    if (tail && chunkCount > 1) { u32(stsc, 2); u32(stsc, 1); u32(stsc, perChunk_); u32(stsc, 1); u32(stsc, chunkCount); u32(stsc, tail); u32(stsc, 1); }
    else { u32(stsc, 1); u32(stsc, 1); u32(stsc, tail ? tail : perChunk_); u32(stsc, 1); }
    Buf stsz; u32(stsz, 0); u32(stsz, 0); u32(stsz, count); for (uint32_t s : sizes_) u32(stsz, s);
    Buf co64; u32(co64, 0); u32(co64, chunkCount); for (uint64_t o : chunks_) u64(co64, o);

    Buf stbl; bytes(stbl, box("stsd", stsd)); bytes(stbl, box("stts", stts)); bytes(stbl, box("stss", stss));
    bytes(stbl, box("stsc", stsc)); bytes(stbl, box("stsz", stsz)); bytes(stbl, box("co64", co64));

    Buf url; u32(url, 1);
    Buf dref; u32(dref, 0); u32(dref, 1); bytes(dref, box("url ", url));
    Buf vmhd; u32(vmhd, 1); zeros(vmhd, 8);
    Buf minf; bytes(minf, box("vmhd", vmhd)); bytes(minf, box("dinf", box("dref", dref))); bytes(minf, box("stbl", stbl));

    Buf mdhd; u32(mdhd, 0); u32(mdhd, 0); u32(mdhd, 0); u32(mdhd, timescale_); u32(mdhd, duration); u16(mdhd, 0x55C4); u16(mdhd, 0);
    Buf hdlr; u32(hdlr, 0); u32(hdlr, 0); str(hdlr, "vide"); zeros(hdlr, 12); str(hdlr, "VideoHandler"); u8(hdlr, 0);
    Buf mdia; bytes(mdia, box("mdhd", mdhd)); bytes(mdia, box("hdlr", hdlr)); bytes(mdia, box("minf", minf));

    Buf tkhd; u32(tkhd, 3); u32(tkhd, 0); u32(tkhd, 0); u32(tkhd, 1); u32(tkhd, 0); u32(tkhd, duration); zeros(tkhd, 8);
    u16(tkhd, 0); u16(tkhd, 0); u16(tkhd, 0); u16(tkhd, 0); matrix(tkhd); u32(tkhd, (uint32_t) w_ << 16); u32(tkhd, (uint32_t) h_ << 16);
    Buf trak; bytes(trak, box("tkhd", tkhd)); bytes(trak, box("mdia", mdia));

    Buf mvhd; u32(mvhd, 0); u32(mvhd, 0); u32(mvhd, 0); u32(mvhd, timescale_); u32(mvhd, duration); u32(mvhd, 0x10000); u16(mvhd, 0x100);
    zeros(mvhd, 10); matrix(mvhd); zeros(mvhd, 24); u32(mvhd, 2);
    Buf moov; bytes(moov, box("mvhd", mvhd)); bytes(moov, box("trak", trak));
    Buf all = box("moov", moov);
    put(all.data(), all.size());
    Buf size; u64(size, mdatSize);
    if (_fseeki64(f_, (long long) mdatStart_ + 8, SEEK_SET) != 0 || fwrite(size.data(), 1, 8, f_) != 8) failed_ = true;
  } else failed_ = true;
  if (fclose(f_) != 0) failed_ = true;
  f_ = nullptr;
  return !failed_;
}

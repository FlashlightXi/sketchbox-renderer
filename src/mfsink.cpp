#include "mfsink.h"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <codecapi.h>
#include <cstring>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace {
const size_t MAX_QUEUED = 8;

// the colours our shader produces: BT.709, limited range
void describe(IMFMediaType* t, const GUID& format, int w, int h, double fps) {
  t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  t->SetGUID(MF_MT_SUBTYPE, format);
  MFSetAttributeSize(t, MF_MT_FRAME_SIZE, w, h);
  MFSetAttributeRatio(t, MF_MT_FRAME_RATE, (UINT32) (fps * 1000 + 0.5), 1000);
  MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
  t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
  t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
  t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
  t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
}
}  // namespace

bool MfSink::open(const std::string& path, int w, int h, double fps, bool hardware, int quality, std::string& err) {
  static bool started = false;
  if (!started) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // already done by the app; harmless otherwise
    if (FAILED(MFStartup(MF_VERSION))) { err = "Windows Media Foundation is not available"; return false; }
    started = true;
  }
  wchar_t wide[MAX_PATH * 4];
  if (!MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide, MAX_PATH * 4)) { err = "bad output path"; return false; }
  DeleteFileW(wide);

  IMFAttributes* attr = nullptr;
  MFCreateAttributes(&attr, 4);
  attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware ? TRUE : FALSE);
  // throttling stays on: WriteSample then waits for the encoder instead of queueing frames until memory runs out
  attr->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
  HRESULT hr = MFCreateSinkWriterFromURL(wide, nullptr, attr, &writer_);
  attr->Release();

  IMFMediaType *out = nullptr, *in = nullptr;
  IMFAttributes* enc = nullptr;
  if (SUCCEEDED(hr)) hr = MFCreateMediaType(&out);
  if (SUCCEEDED(hr)) {
    describe(out, MFVideoFormat_H264, w, h, fps);
    double bitrate = w * (double) h * fps * 0.08;               // 4K60 ~ 40 Mbit/s, used if quality mode is ignored
    out->SetUINT32(MF_MT_AVG_BITRATE, (UINT32) (bitrate < 80e6 ? bitrate : 80e6));
    out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    hr = writer_->AddStream(out, &stream_);
  }
  if (SUCCEEDED(hr)) hr = MFCreateMediaType(&in);
  if (SUCCEEDED(hr)) {
    describe(in, MFVideoFormat_NV12, w, h, fps);
    in->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
    MFCreateAttributes(&enc, 3);
    enc->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
    enc->SetUINT32(CODECAPI_AVEncCommonQuality, quality);
    enc->SetUINT32(CODECAPI_AVEncCommonQualityVsSpeed, 33);
    hr = writer_->SetInputMediaType(stream_, in, enc);
    if (FAILED(hr)) hr = writer_->SetInputMediaType(stream_, in, nullptr);
  }
  if (SUCCEEDED(hr)) hr = writer_->BeginWriting();
  if (out) out->Release();
  if (in) in->Release();
  if (enc) enc->Release();
  if (FAILED(hr)) {
    if (writer_) { writer_->Release(); writer_ = nullptr; }
    char b[96]; snprintf(b, sizeof(b), "the Windows H.264 encoder could not start (0x%08lX)", (unsigned long) hr);
    err = b; return false;
  }
  width_ = w; bytes_ = (size_t) w * h * 3 / 2;
  frameTime_ = (long long) (10000000.0 / fps + 0.5);   // 100 ns units
  frames_ = 0; done_ = false; failed_ = false; queue_.clear(); free_.clear();
  thread_ = std::thread(&MfSink::run, this);
  return true;
}

void MfSink::run() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  for (;;) {
    std::vector<uint8_t> frame;
    {
      std::unique_lock<std::mutex> lk(mu_);
      cv_.wait(lk, [&] { return !queue_.empty() || done_; });
      if (queue_.empty()) break;
      frame.swap(queue_.front()); queue_.pop_front();
    }
    IMFMediaBuffer* buf = nullptr; IMFSample* sample = nullptr; BYTE* p = nullptr;
    HRESULT hr = MFCreateMemoryBuffer((DWORD) bytes_, &buf);
    if (SUCCEEDED(hr)) hr = buf->Lock(&p, nullptr, nullptr);
    if (SUCCEEDED(hr)) { memcpy(p, frame.data(), bytes_); buf->Unlock(); buf->SetCurrentLength((DWORD) bytes_); hr = MFCreateSample(&sample); }
    if (SUCCEEDED(hr)) {
      sample->AddBuffer(buf);
      sample->SetSampleTime(frames_ * frameTime_);
      sample->SetSampleDuration(frameTime_);
      hr = writer_->WriteSample(stream_, sample);
      frames_++;
    }
    if (sample) sample->Release();
    if (buf) buf->Release();
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (FAILED(hr)) failed_ = true;
      free_.push_back(std::move(frame));
    }
    cvFree_.notify_one();
  }
  CoUninitialize();
}

bool MfSink::push(const uint8_t* nv12) {
  std::vector<uint8_t> frame;
  {
    std::unique_lock<std::mutex> lk(mu_);
    cvFree_.wait(lk, [&] { return queue_.size() < MAX_QUEUED || failed_; });
    if (failed_) return false;
    if (!free_.empty()) { frame.swap(free_.front()); free_.pop_front(); }
  }
  frame.assign(nv12, nv12 + bytes_);
  { std::lock_guard<std::mutex> lk(mu_); queue_.push_back(std::move(frame)); }
  cv_.notify_one();
  return true;
}

bool MfSink::close() {
  if (!writer_) return false;
  { std::lock_guard<std::mutex> lk(mu_); done_ = true; }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
  if (FAILED(writer_->Finalize())) failed_ = true;
  writer_->Release(); writer_ = nullptr;
  return !failed_;
}

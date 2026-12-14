#include "exporter.h"
#include "engine.h"
#include "mp4.h"
#include "mfsink.h"
#include "third_party/nvcodec/nvEncodeAPI.h"
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace exporter {

// ---------------- the few CUDA driver functions used (nvcuda.dll ships with the NVIDIA driver)
typedef int CUresult;
typedef int CUdevice;
typedef struct CUctx_st* CUcontext;
typedef struct CUgraphicsResource_st* CUgraphicsResource;
typedef struct CUarray_st* CUarray;
typedef unsigned long long CUdeviceptr;
struct CUDA_MEMCPY2D {
  size_t srcXInBytes, srcY; int srcMemoryType; const void* srcHost; CUdeviceptr srcDevice; CUarray srcArray; size_t srcPitch;
  size_t dstXInBytes, dstY; int dstMemoryType; void* dstHost; CUdeviceptr dstDevice; CUarray dstArray; size_t dstPitch;
  size_t WidthInBytes, Height;
};
#define CU_FUNCS(X) \
  X(cuInit, "cuInit", (unsigned)) \
  X(cuGLGetDevices, "cuGLGetDevices_v2", (unsigned*, CUdevice*, unsigned, int)) \
  X(cuCtxCreate, "cuCtxCreate_v2", (CUcontext*, unsigned, CUdevice)) \
  X(cuCtxDestroy, "cuCtxDestroy_v2", (CUcontext)) \
  X(cuCtxPushCurrent, "cuCtxPushCurrent_v2", (CUcontext)) \
  X(cuCtxPopCurrent, "cuCtxPopCurrent_v2", (CUcontext*)) \
  X(cuCtxSynchronize, "cuCtxSynchronize", (void)) \
  X(cuMemAllocPitch, "cuMemAllocPitch_v2", (CUdeviceptr*, size_t*, size_t, size_t, unsigned)) \
  X(cuMemFree, "cuMemFree_v2", (CUdeviceptr)) \
  X(cuMemcpy2D, "cuMemcpy2D_v2", (const CUDA_MEMCPY2D*)) \
  X(cuGraphicsGLRegisterImage, "cuGraphicsGLRegisterImage", (CUgraphicsResource*, unsigned, unsigned, unsigned)) \
  X(cuGraphicsMapResources, "cuGraphicsMapResources", (unsigned, CUgraphicsResource*, void*)) \
  X(cuGraphicsUnmapResources, "cuGraphicsUnmapResources", (unsigned, CUgraphicsResource*, void*)) \
  X(cuGraphicsSubResourceGetMappedArray, "cuGraphicsSubResourceGetMappedArray", (CUarray*, CUgraphicsResource, unsigned, unsigned)) \
  X(cuGraphicsUnregisterResource, "cuGraphicsUnregisterResource", (CUgraphicsResource))
#define CU_DECL(name, sym, args) static CUresult (__stdcall* name) args = nullptr;
CU_FUNCS(CU_DECL)

static NV_ENCODE_API_FUNCTION_LIST nv = {};

static bool loadApis(std::string& err) {
  static bool ok = false;
  if (ok) return true;
  HMODULE cuda = LoadLibraryA("nvcuda.dll"), enc = LoadLibraryA("nvEncodeAPI64.dll");
  if (!cuda || !enc) { err = "video export needs an NVIDIA GPU and driver (nvcuda.dll / nvEncodeAPI64.dll not found)"; return false; }
#define CU_LOAD(name, sym, args) name = (CUresult (__stdcall*) args) GetProcAddress(cuda, sym); if (!name) { err = "NVIDIA driver is missing " sym; return false; }
  CU_FUNCS(CU_LOAD)
  typedef NVENCSTATUS (NVENCAPI* CreateFn)(NV_ENCODE_API_FUNCTION_LIST*);
  typedef NVENCSTATUS (NVENCAPI* MaxFn)(uint32_t*);
  CreateFn create = (CreateFn) GetProcAddress(enc, "NvEncodeAPICreateInstance");
  MaxFn maxVersion = (MaxFn) GetProcAddress(enc, "NvEncodeAPIGetMaxSupportedVersion");
  uint32_t have = 0;
  if (!create || !maxVersion || maxVersion(&have) != NV_ENC_SUCCESS || have < ((NVENCAPI_MAJOR_VERSION << 4) | NVENCAPI_MINOR_VERSION)) {
    err = "the NVIDIA driver is too old for this encoder; update it"; return false;
  }
  nv.version = NV_ENCODE_API_FUNCTION_LIST_VER;
  if (create(&nv) != NV_ENC_SUCCESS || cuInit(0) != 0) { err = "could not initialise NVENC"; return false; }
  ok = true;
  return true;
}

// RGB -> NV12 (BT.709, limited range) in one pass: rows 0..H-1 = Y, rows H..H*3/2-1 = interleaved U,V (2x2 averaged).
// Output row r of the R8 target is NV12 memory row r; the canvas is stored bottom-up, so source row = H-1-y.
static const char* VS = R"(#version 330 core
void main() { vec2 p = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0); gl_Position = vec4(p, 0.0, 1.0); })";
static const char* FS = R"(#version 330 core
uniform sampler2D uSrc; uniform ivec2 uSize;
out float oV;
vec3 px(int x, int y) { return texelFetch(uSrc, ivec2(x, uSize.y - 1 - y), 0).rgb; }
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
void main() {
  int x = int(gl_FragCoord.x), r = int(gl_FragCoord.y);
  if (r < uSize.y) { oV = (16.0 + 219.0 * luma(px(x, r))) / 255.0; return; }
  int cy = (r - uSize.y) * 2, cx = (x / 2) * 2;
  vec3 c = (px(cx, cy) + px(cx + 1, cy) + px(cx, cy + 1) + px(cx + 1, cy + 1)) * 0.25;
  float y = luma(c);
  float v = (x & 1) == 0 ? (c.b - y) / 1.8556 : (c.r - y) / 1.5748;
  oV = (128.0 + 224.0 * v) / 255.0;
})";

static GLuint compile(GLenum t, const char* src) {
  GLuint s = glCreateShader(t); glShaderSource(s, 1, &src, nullptr); glCompileShader(s);
  GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { char b[2048]; glGetShaderInfoLog(s, sizeof(b), nullptr, b); engine::log(std::string("nv12 shader: ") + b); }
  return s;
}

static GLuint s_prog = 0, s_vao = 0, s_fbo[2], s_tex[2];
static GLint s_uSrc = -1, s_uSize = -1;
static int s_w = 0, s_h = 0;

// Two NV12 textures: the one drawn for the previous frame is copied while the GPU draws the next one.
static CUgraphicsResource s_res[2];
static const int SLOTS = 8;
struct Slot {
  CUdeviceptr mem = 0; size_t pitch = 0;
  NV_ENC_REGISTERED_PTR reg = nullptr;
  NV_ENC_INPUT_PTR mapped = nullptr;
  NV_ENC_OUTPUT_PTR out = nullptr;
  bool busy = false;              // submitted and not yet written
};
static Slot s_slot[SLOTS];
static CUcontext s_ctx = nullptr;
static void* s_enc = nullptr;
static Mp4Writer s_mp4;
static std::thread s_writer;
static std::mutex s_mu;
static std::condition_variable s_cv, s_cvFree;
static std::deque<int> s_queue;
static bool s_done = false;
static std::string s_error;
static int s_drawn = 0, s_sent = 0, s_next = 0;
static bool s_useMf = false;
static std::string s_name;
// Media Foundation path: the NV12 image is read back through a ring of pixel buffers
static const int RING = 4;
static GLuint s_pbo[RING];
static GLsync s_fence[RING];
static int s_head = 0, s_inFlight = 0;
static MfSink s_mf;

const char* encoderName() { return s_name.c_str(); }

bool hasNvenc() {
  std::string err; unsigned count = 0; CUdevice dev = 0;
  return loadApis(err) && cuGLGetDevices(&count, &dev, 1, 1) == 0 && count > 0;
}

static void fail(const std::string& what, int code) {
  std::lock_guard<std::mutex> lk(s_mu);
  if (s_error.empty()) {
    s_error = what + " (error " + std::to_string(code) + ")";
    if (s_enc) { const char* d = nv.nvEncGetLastErrorString(s_enc); if (d && *d) s_error += std::string(": ") + d; }
  }
}
static bool failed() { std::lock_guard<std::mutex> lk(s_mu); return !s_error.empty(); }

static void writerLoop() {
  cuCtxPushCurrent(s_ctx);
  for (;;) {
    int i;
    {
      std::unique_lock<std::mutex> lk(s_mu);
      s_cv.wait(lk, [] { return !s_queue.empty() || s_done; });
      if (s_queue.empty()) break;
      i = s_queue.front(); s_queue.pop_front();
    }
    NV_ENC_LOCK_BITSTREAM lock = { NV_ENC_LOCK_BITSTREAM_VER };
    lock.outputBitstream = s_slot[i].out;
    NVENCSTATUS r = nv.nvEncLockBitstream(s_enc, &lock);   // blocks until this frame is encoded
    if (r == NV_ENC_SUCCESS) {
      bool key = lock.pictureType == NV_ENC_PIC_TYPE_IDR;
      if (!s_mp4.addFrame((const uint8_t*) lock.bitstreamBufferPtr, lock.bitstreamSizeInBytes, key)) fail("could not write the video file", 0);
      nv.nvEncUnlockBitstream(s_enc, s_slot[i].out);
    } else fail("the encoder did not return a frame", r);
    { std::lock_guard<std::mutex> lk(s_mu); s_slot[i].busy = false; }
    s_cvFree.notify_one();
  }
  CUcontext c; cuCtxPopCurrent(&c);
}

static bool openEncoder(int w, int h, const Options& o, std::string& err) {
  unsigned count = 0; CUdevice dev = 0;
  if (cuGLGetDevices(&count, &dev, 1, 1 /* all */) != 0 || !count) { err = "OpenGL is not running on the NVIDIA GPU (set Sketchbox to 'High performance' in Windows graphics settings)"; return false; }
  if (cuCtxCreate(&s_ctx, 4 /* blocking sync */, dev) != 0) { s_ctx = nullptr; err = "could not create a CUDA context"; return false; }

  NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS open = { NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER };
  open.deviceType = NV_ENC_DEVICE_TYPE_CUDA; open.device = s_ctx; open.apiVersion = NVENCAPI_VERSION;
  NVENCSTATUS r = nv.nvEncOpenEncodeSessionEx(&open, &s_enc);
  if (r != NV_ENC_SUCCESS) { err = "could not open an NVENC session (error " + std::to_string(r) + ")"; return false; }

  NV_ENC_PRESET_CONFIG preset = { NV_ENC_PRESET_CONFIG_VER };
  preset.presetCfg.version = NV_ENC_CONFIG_VER;
  const GUID codec = o.hevc ? NV_ENC_CODEC_HEVC_GUID : NV_ENC_CODEC_H264_GUID;
  r = nv.nvEncGetEncodePresetConfigEx(s_enc, codec, NV_ENC_PRESET_P1_GUID, NV_ENC_TUNING_INFO_HIGH_QUALITY, &preset);
  if (r != NV_ENC_SUCCESS) { err = "NVENC preset not available (error " + std::to_string(r) + ")"; return false; }

  NV_ENC_CONFIG cfg = preset.presetCfg;
  cfg.profileGUID = o.hevc ? NV_ENC_HEVC_PROFILE_MAIN_GUID : NV_ENC_H264_PROFILE_HIGH_GUID;
  cfg.gopLength = 250;
  cfg.frameIntervalP = 1;                                  // no B-frames: frames are stored in display order
  cfg.rcParams.rateControlMode = NV_ENC_PARAMS_RC_VBR;
  cfg.rcParams.averageBitRate = 0;
  cfg.rcParams.maxBitRate = 0;
  cfg.rcParams.vbvBufferSize = 0;
  cfg.rcParams.targetQuality = (uint8_t) o.quality;
  cfg.rcParams.enableLookahead = 0;
  NV_ENC_CONFIG_H264_VUI_PARAMETERS vui = {};              // same layout for HEVC
  vui.videoSignalTypePresentFlag = 1;
  vui.videoFormat = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
  vui.videoFullRangeFlag = 0;
  vui.colourDescriptionPresentFlag = 1;
  vui.colourPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
  vui.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
  vui.colourMatrix = NV_ENC_VUI_MATRIX_COEFFS_BT709;
  if (o.hevc) {
    cfg.encodeCodecConfig.hevcConfig.idrPeriod = cfg.gopLength;
    cfg.encodeCodecConfig.hevcConfig.chromaFormatIDC = 1;
    cfg.encodeCodecConfig.hevcConfig.hevcVUIParameters = vui;
  } else {
    cfg.encodeCodecConfig.h264Config.idrPeriod = cfg.gopLength;
    cfg.encodeCodecConfig.h264Config.chromaFormatIDC = 1;
    cfg.encodeCodecConfig.h264Config.h264VUIParameters = vui;
  }

  NV_ENC_INITIALIZE_PARAMS init = { NV_ENC_INITIALIZE_PARAMS_VER };
  init.encodeGUID = codec; init.presetGUID = NV_ENC_PRESET_P1_GUID; init.tuningInfo = NV_ENC_TUNING_INFO_HIGH_QUALITY;
  init.encodeWidth = w; init.encodeHeight = h; init.darWidth = w; init.darHeight = h;
  init.frameRateNum = (uint32_t) (o.fps * 1000 + 0.5f); init.frameRateDen = 1000;
  init.enablePTD = 1; init.encodeConfig = &cfg;
  r = nv.nvEncInitializeEncoder(s_enc, &init);
  if (r != NV_ENC_SUCCESS) { const char* d = nv.nvEncGetLastErrorString(s_enc); err = std::to_string(w) + "x" + std::to_string(h) + " is not supported by the encoder: " + (d ? d : ""); return false; }

  for (Slot& s : s_slot) {
    if (cuMemAllocPitch(&s.mem, &s.pitch, w, (size_t) h * 3 / 2, 16) != 0) { err = "out of GPU memory"; return false; }
    NV_ENC_REGISTER_RESOURCE reg = { NV_ENC_REGISTER_RESOURCE_VER };
    reg.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR; reg.resourceToRegister = (void*) s.mem;
    reg.width = w; reg.height = h; reg.pitch = (uint32_t) s.pitch; reg.bufferFormat = NV_ENC_BUFFER_FORMAT_NV12; reg.bufferUsage = NV_ENC_INPUT_IMAGE;
    if ((r = nv.nvEncRegisterResource(s_enc, &reg)) != NV_ENC_SUCCESS) { err = "could not register a frame buffer (error " + std::to_string(r) + ")"; return false; }
    s.reg = reg.registeredResource;
    NV_ENC_CREATE_BITSTREAM_BUFFER bb = { NV_ENC_CREATE_BITSTREAM_BUFFER_VER };
    if ((r = nv.nvEncCreateBitstreamBuffer(s_enc, &bb)) != NV_ENC_SUCCESS) { err = "could not create an output buffer (error " + std::to_string(r) + ")"; return false; }
    s.out = bb.bitstreamBuffer;
  }
  for (int i = 0; i < 2; i++)
    if (cuGraphicsGLRegisterImage(&s_res[i], s_tex[i], GL_TEXTURE_2D, 1 /* read only */) != 0) { err = "could not share the canvas with the encoder"; return false; }
  return true;
}

static void closeEncoder() {
  for (int i = 0; i < 2; i++) if (s_res[i]) { cuGraphicsUnregisterResource(s_res[i]); s_res[i] = nullptr; }
  for (Slot& s : s_slot) {
    if (s.mapped) nv.nvEncUnmapInputResource(s_enc, s.mapped);
    if (s.reg) nv.nvEncUnregisterResource(s_enc, s.reg);
    if (s.out) nv.nvEncDestroyBitstreamBuffer(s_enc, s.out);
    if (s.mem) cuMemFree(s.mem);
    s = Slot();
  }
  if (s_enc) { nv.nvEncDestroyEncoder(s_enc); s_enc = nullptr; }
  if (s_ctx) { cuCtxDestroy(s_ctx); s_ctx = nullptr; }
}

static bool startNvenc(int w, int h, const Options& o, std::string& err) {
  if (!loadApis(err)) return false;
  if (!openEncoder(w, h, o, err)) { closeEncoder(); return false; }
  CUcontext c; cuCtxPopCurrent(&c);
  if (!s_mp4.open(o.output, w, h, o.fps, o.hevc)) { cuCtxPushCurrent(s_ctx); closeEncoder(); err = "could not create " + o.output; return false; }
  s_writer = std::thread(writerLoop);
  s_name = o.hevc ? "GPU encoder (NVENC HEVC)" : "GPU encoder (NVENC H.264)";
  return true;
}

bool start(int w, int h, const Options& o, std::string& err) {
  s_w = w; s_h = h; s_drawn = 0; s_sent = 0; s_next = 0; s_head = 0; s_inFlight = 0; s_done = false; s_error.clear(); s_queue.clear();
  if (!s_prog) {
    s_prog = glCreateProgram();
    glAttachShader(s_prog, compile(GL_VERTEX_SHADER, VS)); glAttachShader(s_prog, compile(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(s_prog);
    s_uSrc = glGetUniformLocation(s_prog, "uSrc"); s_uSize = glGetUniformLocation(s_prog, "uSize");
    glGenVertexArrays(1, &s_vao);
    glGenTextures(2, s_tex); glGenFramebuffers(2, s_fbo);
    glGenBuffers(RING, s_pbo);
  }
  for (int i = 0; i < 2; i++) {
    glBindTexture(GL_TEXTURE_2D, s_tex[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h * 3 / 2, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_tex[i], 0);
  }
  glBindTexture(GL_TEXTURE_2D, 0);

  std::string why;
  s_useMf = false;
  if (o.encoder != AUTO || !startNvenc(w, h, o, why)) {
    bool hardware = o.encoder != CPU;
    int quality = o.quality <= 16 ? 85 : o.quality <= 19 ? 75 : 60;
    if (!s_mf.open(o.output, w, h, o.fps, hardware, quality, err)) { if (!why.empty()) err += " (NVENC: " + why + ")"; return false; }
    s_useMf = true;
    for (int i = 0; i < RING; i++) {
      glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[i]);
      glBufferData(GL_PIXEL_PACK_BUFFER, (size_t) w * h * 3 / 2, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    s_name = hardware ? "Windows H.264 encoder" : "CPU encoder (Windows H.264)";
    if (!why.empty()) engine::log("export: NVENC not used: " + why);
  }
  engine::log("export: " + s_name + " -> " + o.output);
  return true;
}

// hands the oldest finished readback to the Media Foundation writer
static void drainOne(bool wait) {
  if (s_inFlight == 0) return;
  int tail = (s_head - s_inFlight + RING) % RING;
  GLenum r = glClientWaitSync(s_fence[tail], GL_SYNC_FLUSH_COMMANDS_BIT, wait ? 5000000000ull : 0);
  if (r == GL_TIMEOUT_EXPIRED && !wait) return;
  glDeleteSync(s_fence[tail]); s_fence[tail] = nullptr;
  glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[tail]);
  void* p = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (size_t) s_w * s_h * 3 / 2, GL_MAP_READ_BIT);
  if (p) { if (!s_mf.push((const uint8_t*) p)) fail("the Windows encoder stopped accepting frames", 0); glUnmapBuffer(GL_PIXEL_PACK_BUFFER); }
  else fail("could not read a frame back", 0);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  s_inFlight--;
}

// copies NV12 texture t into a free slot and submits it to the encoder
static void submit(int t) {
  Slot& s = s_slot[s_next];
  { std::unique_lock<std::mutex> lk(s_mu); s_cvFree.wait(lk, [&] { return !s.busy; }); }
  cuCtxPushCurrent(s_ctx);
  if (s.mapped) { nv.nvEncUnmapInputResource(s_enc, s.mapped); s.mapped = nullptr; }
  CUarray arr = nullptr;
  CUresult cr = cuGraphicsMapResources(1, &s_res[t], nullptr);
  if (cr == 0) {
    cr = cuGraphicsSubResourceGetMappedArray(&arr, s_res[t], 0, 0);
    if (cr == 0) {
      CUDA_MEMCPY2D m = {};
      m.srcMemoryType = 3 /* array */; m.srcArray = arr;
      m.dstMemoryType = 2 /* device */; m.dstDevice = s.mem; m.dstPitch = s.pitch;
      m.WidthInBytes = s_w; m.Height = (size_t) s_h * 3 / 2;
      cr = cuMemcpy2D(&m);
      if (cr == 0) cr = cuCtxSynchronize();
    }
    cuGraphicsUnmapResources(1, &s_res[t], nullptr);
  }
  if (cr != 0) fail("could not copy a frame to the encoder", cr);
  else {
    NV_ENC_MAP_INPUT_RESOURCE map = { NV_ENC_MAP_INPUT_RESOURCE_VER };
    map.registeredResource = s.reg;
    NVENCSTATUS r = nv.nvEncMapInputResource(s_enc, &map);
    if (r != NV_ENC_SUCCESS) fail("could not map a frame", r);
    else {
      s.mapped = map.mappedResource;
      NV_ENC_PIC_PARAMS pic = { NV_ENC_PIC_PARAMS_VER };
      pic.inputBuffer = s.mapped; pic.bufferFmt = NV_ENC_BUFFER_FORMAT_NV12;
      pic.inputWidth = s_w; pic.inputHeight = s_h; pic.inputPitch = (uint32_t) s.pitch;
      pic.outputBitstream = s.out; pic.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
      pic.inputTimeStamp = s_sent; pic.frameIdx = s_sent;
      r = nv.nvEncEncodePicture(s_enc, &pic);
      if (r != NV_ENC_SUCCESS) fail("encoding failed", r);   // no B-frames or lookahead, so every frame produces output
      else {
        { std::lock_guard<std::mutex> lk(s_mu); s.busy = true; s_queue.push_back(s_next); }
        s_cv.notify_one();
        s_next = (s_next + 1) % SLOTS; s_sent++;
      }
    }
  }
  CUcontext c; cuCtxPopCurrent(&c);
}

void pushFrame() {
  if (failed()) return;
  int t = s_drawn & 1;
  glBindFramebuffer(GL_FRAMEBUFFER, s_fbo[t]);
  glViewport(0, 0, s_w, s_h * 3 / 2);
  glDisable(GL_BLEND);
  glUseProgram(s_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, engine::canvasTexture());
  // the canvas asks for mipmaps (for the preview); until they exist it reads as black, so sample level 0 only here
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glUniform1i(s_uSrc, 0);
  glUniform2i(s_uSize, s_w, s_h);
  glBindVertexArray(s_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  if (s_useMf) {
    if (s_inFlight == RING) drainOne(true);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[s_head]);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, s_w, s_h * 3 / 2, GL_RED, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    s_fence[s_head] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    s_head = (s_head + 1) % RING; s_inFlight++;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glFlush();
  s_drawn++;
  if (s_useMf) drainOne(false);
  else if (s_drawn >= 2) submit(t ^ 1);
}

bool finish(std::string& err) {
  if (s_useMf) {
    while (s_inFlight > 0) drainOne(true);
    if (!s_mf.close()) fail("could not finish the video file", 0);
    if (!s_error.empty()) { err = s_error; return false; }
    return true;
  }
  if (s_drawn >= 1 && !failed()) submit((s_drawn - 1) & 1);
  cuCtxPushCurrent(s_ctx);
  NV_ENC_PIC_PARAMS eos = { NV_ENC_PIC_PARAMS_VER };
  eos.encodePicFlags = NV_ENC_PIC_FLAG_EOS;
  nv.nvEncEncodePicture(s_enc, &eos);
  { std::lock_guard<std::mutex> lk(s_mu); s_done = true; }
  s_cv.notify_all();
  if (s_writer.joinable()) s_writer.join();
  closeEncoder();
  if (!s_mp4.close()) fail("could not finish the video file", 0);
  if (!s_error.empty()) { err = s_error; return false; }
  return true;
}

}  // namespace exporter

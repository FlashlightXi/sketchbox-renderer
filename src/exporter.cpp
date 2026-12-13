#include "exporter.h"
#include "engine.h"
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdlib>

namespace exporter {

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

static GLuint s_prog = 0, s_vao = 0, s_tex = 0, s_fbo = 0;
static GLint s_uSrc = -1, s_uSize = -1;
static int s_w = 0, s_h = 0;
static size_t s_frameBytes = 0;
static const int RING = 4;
static GLuint s_pbo[RING];
static GLsync s_fence[RING];
static int s_head = 0, s_inFlight = 0;

static HANDLE s_proc = nullptr, s_pipe = nullptr;
static std::thread s_writer;
static std::mutex s_mu;
static std::condition_variable s_cv, s_cvFree;
static std::deque<std::vector<uint8_t>> s_queue, s_free;
static bool s_done = false, s_broken = false, s_nvenc = false;
static const size_t MAX_QUEUED = 8;

bool usingNvenc() { return s_nvenc; }

static GLuint compile(GLenum t, const char* src) {
  GLuint s = glCreateShader(t); glShaderSource(s, 1, &src, nullptr); glCompileShader(s);
  GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { char b[2048]; glGetShaderInfoLog(s, sizeof(b), nullptr, b); engine::log(std::string("nv12 shader: ") + b); }
  return s;
}

static bool runQuiet(const std::string& cmd) {
  STARTUPINFOA si = { sizeof(si) }; PROCESS_INFORMATION pi = {};
  si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
  std::string c = cmd;
  if (!CreateProcessA(nullptr, &c[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
  WaitForSingleObject(pi.hProcess, 30000);
  DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
  return code == 0;
}

static void writerLoop() {
  for (;;) {
    std::vector<uint8_t> buf;
    {
      std::unique_lock<std::mutex> lk(s_mu);
      s_cv.wait(lk, [] { return !s_queue.empty() || s_done; });
      if (s_queue.empty()) break;
      buf.swap(s_queue.front()); s_queue.pop_front();
    }
    size_t off = 0;
    while (off < buf.size() && !s_broken) {
      DWORD wrote = 0;
      if (!WriteFile(s_pipe, buf.data() + off, (DWORD) std::min<size_t>(buf.size() - off, 1 << 20), &wrote, nullptr)) { s_broken = true; break; }
      off += wrote;
    }
    { std::lock_guard<std::mutex> lk(s_mu); s_free.push_back(std::move(buf)); }
    s_cvFree.notify_one();
  }
}

bool start(int w, int h, const Options& o, std::string& err) {
  s_w = w; s_h = h; s_frameBytes = (size_t) w * h * 3 / 2;
  s_done = false; s_broken = false; s_head = 0; s_inFlight = 0;
  s_queue.clear(); s_free.clear();
  if (!s_prog) {
    s_prog = glCreateProgram();
    glAttachShader(s_prog, compile(GL_VERTEX_SHADER, VS)); glAttachShader(s_prog, compile(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(s_prog);
    s_uSrc = glGetUniformLocation(s_prog, "uSrc"); s_uSize = glGetUniformLocation(s_prog, "uSize");
    glGenVertexArrays(1, &s_vao);
    glGenTextures(1, &s_tex); glGenFramebuffers(1, &s_fbo);
    glGenBuffers(RING, s_pbo);
  }
  glBindTexture(GL_TEXTURE_2D, s_tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h * 3 / 2, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_tex, 0);
  for (int i = 0; i < RING; i++) {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[i]);
    glBufferData(GL_PIXEL_PACK_BUFFER, s_frameBytes, nullptr, GL_STREAM_READ);
    s_fence[i] = nullptr;
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

  s_nvenc = runQuiet("\"" + o.ffmpeg + "\" -hide_banner -loglevel error -f lavfi -i color=s=256x256:d=0.1 -c:v h264_nvenc -f null -");
  char q[32]; snprintf(q, sizeof(q), "%d", o.quality);
  char sz[64]; snprintf(sz, sizeof(sz), "%dx%d", w, h);
  char fps[32]; snprintf(fps, sizeof(fps), "%g", o.fps);
  std::string enc = s_nvenc ? std::string("-c:v h264_nvenc -preset p1 -profile:v high -rc vbr -cq ") + q + " -b:v 0"
                            : std::string("-c:v libx264 -preset veryfast -crf ") + q;
  // The colour tags must be on the input as well as the output: with output-only tags ffmpeg 7 inserts a CPU
  // colour conversion and NVENC drops from ~230 to ~58 fps.
  const std::string tags = " -colorspace bt709 -color_primaries bt709 -color_trc bt709 -color_range tv";
  std::string cmd = "\"" + o.ffmpeg + "\" -y -hide_banner -loglevel error -f rawvideo -pix_fmt nv12 -s " + sz + " -r " + fps + tags +
                    " -i - -an " + enc + (s_nvenc ? "" : " -pix_fmt yuv420p") + tags + " \"" + o.output + "\"";
  SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) { err = "could not create pipe"; return false; }
  SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOA si = { sizeof(si) }; PROCESS_INFORMATION pi = {};
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
  si.hStdInput = rd; si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  if (!CreateProcessA(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    CloseHandle(rd); CloseHandle(wr); err = "could not start ffmpeg (is it on PATH?)"; return false;
  }
  CloseHandle(rd); CloseHandle(pi.hThread);
  s_proc = pi.hProcess; s_pipe = wr;
  s_writer = std::thread(writerLoop);
  engine::log(std::string("export: ") + (s_nvenc ? "NVENC" : "libx264 (no NVENC found)") + " -> " + o.output);
  return true;
}

// copies the oldest finished readback to the writer queue
static void drainOne(bool wait) {
  if (s_inFlight == 0) return;
  int tail = (s_head - s_inFlight + RING) % RING;
  GLenum r = glClientWaitSync(s_fence[tail], GL_SYNC_FLUSH_COMMANDS_BIT, wait ? 5000000000ull : 0);
  if (r == GL_TIMEOUT_EXPIRED && !wait) return;
  glDeleteSync(s_fence[tail]); s_fence[tail] = nullptr;
  std::vector<uint8_t> buf;
  {
    std::unique_lock<std::mutex> lk(s_mu);
    s_cvFree.wait(lk, [] { return s_queue.size() < MAX_QUEUED || s_broken; });
    if (!s_free.empty()) { buf.swap(s_free.front()); s_free.pop_front(); }
  }
  buf.resize(s_frameBytes);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[tail]);
  void* p = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, s_frameBytes, GL_MAP_READ_BIT);
  if (p) { memcpy(buf.data(), p, s_frameBytes); glUnmapBuffer(GL_PIXEL_PACK_BUFFER); }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  { std::lock_guard<std::mutex> lk(s_mu); s_queue.push_back(std::move(buf)); }
  s_cv.notify_one();
  s_inFlight--;
}

void pushFrame() {
  if (s_inFlight == RING) drainOne(true);
  glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
  glViewport(0, 0, s_w, s_h * 3 / 2);
  glDisable(GL_BLEND);
  glUseProgram(s_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, engine::canvasTexture());
  glUniform1i(s_uSrc, 0);
  glUniform2i(s_uSize, s_w, s_h);
  glBindVertexArray(s_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, s_pbo[s_head]);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, s_w, s_h * 3 / 2, GL_RED, GL_UNSIGNED_BYTE, nullptr);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  s_fence[s_head] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  s_head = (s_head + 1) % RING; s_inFlight++;
  drainOne(false);
}

bool finish(std::string& err) {
  while (s_inFlight > 0) drainOne(true);
  { std::lock_guard<std::mutex> lk(s_mu); s_done = true; }
  s_cv.notify_all();
  if (s_writer.joinable()) s_writer.join();
  CloseHandle(s_pipe); s_pipe = nullptr;
  WaitForSingleObject(s_proc, INFINITE);
  DWORD code = 1; GetExitCodeProcess(s_proc, &code); CloseHandle(s_proc); s_proc = nullptr;
  if (s_broken || code != 0) { err = "ffmpeg failed (exit code " + std::to_string(code) + ")"; return false; }
  return true;
}

}  // namespace exporter

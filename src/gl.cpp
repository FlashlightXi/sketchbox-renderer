#include "gl.h"
#include <cstdio>

#define SB_DEFINE(ret, name, args) PFN_##name name = nullptr;
SB_GL_FUNCS(SB_DEFINE)
#undef SB_DEFINE

typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int*);
typedef BOOL (WINAPI *PFN_wglSwapIntervalEXT)(int);
static PFN_wglSwapIntervalEXT s_swapInterval = nullptr;

#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001

bool glCreateContextFor(HWND hwnd, HDC* outDc, HGLRC* outRc) {
  HDC dc = GetDC(hwnd);
  PIXELFORMATDESCRIPTOR pfd = {};
  pfd.nSize = sizeof(pfd); pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA; pfd.cColorBits = 32; pfd.cAlphaBits = 8;
  int pf = ChoosePixelFormat(dc, &pfd);
  if (!pf || !SetPixelFormat(dc, pf, &pfd)) return false;
  HGLRC tmp = wglCreateContext(dc);
  if (!tmp) return false;
  wglMakeCurrent(dc, tmp);
  auto create = (PFN_wglCreateContextAttribsARB) wglGetProcAddress("wglCreateContextAttribsARB");
  HGLRC rc = tmp;
  if (create) {
    int attrs[] = { WGL_CONTEXT_MAJOR_VERSION_ARB, 3, WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                    WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB, 0 };
    HGLRC core = create(dc, nullptr, attrs);
    if (core) { wglMakeCurrent(nullptr, nullptr); wglDeleteContext(tmp); wglMakeCurrent(dc, core); rc = core; }
  }
  bool ok = true;
#define SB_LOAD(ret, name, args) name = (PFN_##name) wglGetProcAddress(#name); if (!name) { fprintf(stderr, "missing GL function %s\n", #name); ok = false; }
  SB_GL_FUNCS(SB_LOAD)
#undef SB_LOAD
  s_swapInterval = (PFN_wglSwapIntervalEXT) wglGetProcAddress("wglSwapIntervalEXT");
  *outDc = dc; *outRc = rc;
  return ok;
}

void glSetSwapInterval(int interval) { if (s_swapInterval) s_swapInterval(interval); }

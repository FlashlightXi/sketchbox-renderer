// Minimal OpenGL 3.3 core loader + WGL context (no external libraries).
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#include <cstddef>
#include <cstdint>

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;
typedef struct __GLsync *GLsync;
typedef uint64_t GLuint64;

#define GL_ARRAY_BUFFER 0x8892
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_STREAM_DRAW 0x88E0
#define GL_STREAM_READ 0x88E1
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_R8 0x8229
#define GL_RED 0x1903
#define GL_RGBA8 0x8058
#define GL_MAP_READ_BIT 0x0001
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 0x00000001
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_BGRA 0x80E1
#define GL_FUNC_ADD 0x8006
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_LINEAR_MIPMAP_LINEAR 0x2703

#define SB_GL_FUNCS(X) \
  X(GLuint, glCreateShader, (GLenum)) \
  X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
  X(void, glCompileShader, (GLuint)) \
  X(void, glGetShaderiv, (GLuint, GLenum, GLint*)) \
  X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
  X(GLuint, glCreateProgram, (void)) \
  X(void, glAttachShader, (GLuint, GLuint)) \
  X(void, glLinkProgram, (GLuint)) \
  X(void, glGetProgramiv, (GLuint, GLenum, GLint*)) \
  X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
  X(void, glUseProgram, (GLuint)) \
  X(GLint, glGetUniformLocation, (GLuint, const GLchar*)) \
  X(void, glUniform1i, (GLint, GLint)) \
  X(void, glUniform2f, (GLint, GLfloat, GLfloat)) \
  X(void, glUniform2i, (GLint, GLint, GLint)) \
  X(void, glGenBuffers, (GLsizei, GLuint*)) \
  X(void, glBindBuffer, (GLenum, GLuint)) \
  X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum)) \
  X(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void*)) \
  X(void, glGenVertexArrays, (GLsizei, GLuint*)) \
  X(void, glBindVertexArray, (GLuint)) \
  X(void, glEnableVertexAttribArray, (GLuint)) \
  X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
  X(void, glVertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void*)) \
  X(void, glVertexAttribDivisor, (GLuint, GLuint)) \
  X(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) \
  X(void, glGenFramebuffers, (GLsizei, GLuint*)) \
  X(void, glBindFramebuffer, (GLenum, GLuint)) \
  X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
  X(GLenum, glCheckFramebufferStatus, (GLenum)) \
  X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
  X(void, glActiveTexture, (GLenum)) \
  X(void, glTexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
  X(void, glTexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
  X(void*, glMapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield)) \
  X(GLboolean, glUnmapBuffer, (GLenum)) \
  X(GLsync, glFenceSync, (GLenum, GLbitfield)) \
  X(GLenum, glClientWaitSync, (GLsync, GLbitfield, GLuint64)) \
  X(void, glDeleteSync, (GLsync)) \
  X(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
  X(void, glDeleteBuffers, (GLsizei, const GLuint*)) \
  X(void, glDeleteFramebuffers, (GLsizei, const GLuint*)) \
  X(void, glGenerateMipmap, (GLenum))

#define SB_DECLARE(ret, name, args) typedef ret (APIENTRY *PFN_##name) args; extern PFN_##name name;
SB_GL_FUNCS(SB_DECLARE)
#undef SB_DECLARE

// Creates a GL 3.3 core context on hwnd (a hidden window is fine). Returns false on failure.
bool glCreateContextFor(HWND hwnd, HDC* outDc, HGLRC* outRc);
void glSetSwapInterval(int interval);

// Cross-platform OpenGL ES 3.0 header and dynamic loader.
// - Linux & Android: uses the system / NDK <GLES3/gl3.h> directly.
// - Windows (_WIN32): declares the strict GLES 3.0 subset used by the engine and resolves every
//   entry point at runtime via SDL_GL_GetProcAddress (no external GL loader or ANGLE DLL needed).
#pragma once

#include <string>

#if !defined(_WIN32)
#include <GLES3/gl3.h>

namespace thps {
inline bool gl_load_functions(std::string* /*err*/ = nullptr) { return true; }
}  // namespace thps

#else  // _WIN32

#include <cstddef>
#include <cstdint>

#define THPS_GL_CALL __stdcall
#define THPS_GL_CALLP THPS_GL_CALL *

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef void GLvoid;
typedef signed char GLbyte;
typedef short GLshort;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef unsigned int GLuint;
typedef float GLfloat;
typedef float GLclampf;
typedef std::ptrdiff_t GLintptr;
typedef std::ptrdiff_t GLsizeiptr;
typedef char GLchar;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_NONE 0
#define GL_NO_ERROR 0
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_LEQUAL 0x0203
#define GL_ONE 1
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_CONSTANT_ALPHA 0x8003
#define GL_BACK 0x0405
#define GL_CW 0x0900
#define GL_CCW 0x0901
#define GL_CULL_FACE 0x0B44
#define GL_DEPTH_TEST 0x0B71
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_VIEWPORT 0x0BA2
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_PACK_ALIGNMENT 0x0D05
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_UNSIGNED_INT 0x1405
#define GL_FLOAT 0x1406
#define GL_DEPTH_COMPONENT 0x1902
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_VERSION 0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_REPEAT 0x2901
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_FUNC_ADD 0x8006
#define GL_FUNC_REVERSE_SUBTRACT 0x800B
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STREAM_DRAW 0x88E0
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_COMPONENT24 0x81A6

#define THPS_GL_LIST(X)                                                                                                  \
  X(void, ActiveTexture, (GLenum texture))                                                                               \
  X(void, AttachShader, (GLuint program, GLuint shader))                                                                 \
  X(void, BindBuffer, (GLenum target, GLuint buffer))                                                                    \
  X(void, BindFramebuffer, (GLenum target, GLuint framebuffer))                                                          \
  X(void, BindRenderbuffer, (GLenum target, GLuint renderbuffer))                                                        \
  X(void, BindSampler, (GLuint unit, GLuint sampler))                                                                    \
  X(void, BindTexture, (GLenum target, GLuint texture))                                                                  \
  X(void, BindVertexArray, (GLuint array))                                                                               \
  X(void, BlendColor, (GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha))                                         \
  X(void, BlendEquation, (GLenum mode))                                                                                  \
  X(void, BlendFunc, (GLenum sfactor, GLenum dfactor))                                                                   \
  X(void, BufferData, (GLenum target, GLsizeiptr size, const void* data, GLenum usage))                                  \
  X(void, BufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const void* data))                            \
  X(GLenum, CheckFramebufferStatus, (GLenum target))                                                                     \
  X(void, Clear, (GLbitfield mask))                                                                                      \
  X(void, ClearColor, (GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha))                                         \
  X(void, ClearDepthf, (GLfloat d))                                                                                      \
  X(void, ColorMask, (GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha))                                  \
  X(void, CompileShader, (GLuint shader))                                                                                \
  X(GLuint, CreateProgram, (void))                                                                                       \
  X(GLuint, CreateShader, (GLenum type))                                                                                 \
  X(void, CullFace, (GLenum mode))                                                                                       \
  X(void, DeleteBuffers, (GLsizei n, const GLuint* buffers))                                                             \
  X(void, DeleteFramebuffers, (GLsizei n, const GLuint* framebuffers))                                                   \
  X(void, DeleteProgram, (GLuint program))                                                                               \
  X(void, DeleteRenderbuffers, (GLsizei n, const GLuint* renderbuffers))                                                 \
  X(void, DeleteSamplers, (GLsizei count, const GLuint* samplers))                                                       \
  X(void, DeleteShader, (GLuint shader))                                                                                 \
  X(void, DeleteTextures, (GLsizei n, const GLuint* textures))                                                           \
  X(void, DeleteVertexArrays, (GLsizei n, const GLuint* arrays))                                                         \
  X(void, DepthFunc, (GLenum func))                                                                                      \
  X(void, DepthMask, (GLboolean flag))                                                                                   \
  X(void, Disable, (GLenum cap))                                                                                         \
  X(void, DrawArrays, (GLenum mode, GLint first, GLsizei count))                                                         \
  X(void, DrawBuffers, (GLsizei n, const GLenum* bufs))                                                                  \
  X(void, DrawElements, (GLenum mode, GLsizei count, GLenum type, const void* indices))                                  \
  X(void, Enable, (GLenum cap))                                                                                          \
  X(void, EnableVertexAttribArray, (GLuint index))                                                                       \
  X(void, Finish, (void))                                                                                                \
  X(void, FramebufferRenderbuffer, (GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer))   \
  X(void, FramebufferTexture2D, (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level))       \
  X(void, FrontFace, (GLenum mode))                                                                                      \
  X(void, GenBuffers, (GLsizei n, GLuint* buffers))                                                                      \
  X(void, GenFramebuffers, (GLsizei n, GLuint* framebuffers))                                                            \
  X(void, GenRenderbuffers, (GLsizei n, GLuint* renderbuffers))                                                          \
  X(void, GenSamplers, (GLsizei count, GLuint* samplers))                                                                \
  X(void, GenTextures, (GLsizei n, GLuint* textures))                                                                    \
  X(void, GenVertexArrays, (GLsizei n, GLuint* arrays))                                                                  \
  X(GLenum, GetError, (void))                                                                                            \
  X(void, GetIntegerv, (GLenum pname, GLint* data))                                                                      \
  X(void, GetProgramInfoLog, (GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog))                        \
  X(void, GetProgramiv, (GLuint program, GLenum pname, GLint* params))                                                   \
  X(void, GetShaderInfoLog, (GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog))                          \
  X(void, GetShaderiv, (GLuint shader, GLenum pname, GLint* params))                                                     \
  X(const GLubyte*, GetString, (GLenum name))                                                                            \
  X(GLint, GetUniformLocation, (GLuint program, const GLchar* name))                                                     \
  X(GLboolean, IsEnabled, (GLenum cap))                                                                                  \
  X(void, LinkProgram, (GLuint program))                                                                                 \
  X(void, PixelStorei, (GLenum pname, GLint param))                                                                      \
  X(void, PolygonOffset, (GLfloat factor, GLfloat units))                                                                \
  X(void, ReadBuffer, (GLenum src))                                                                                      \
  X(void, ReadPixels, (GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void* pixels))       \
  X(void, RenderbufferStorage, (GLenum target, GLenum internalformat, GLsizei width, GLsizei height))                    \
  X(void, SamplerParameteri, (GLuint sampler, GLenum pname, GLint param))                                                \
  X(void, Scissor, (GLint x, GLint y, GLsizei width, GLsizei height))                                                    \
  X(void, ShaderSource, (GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length))                \
  X(void, TexImage2D, (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border,    \
                       GLenum format, GLenum type, const void* pixels))                                                  \
  X(void, TexParameteri, (GLenum target, GLenum pname, GLint param))                                                     \
  X(void, TexSubImage2D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height,       \
                          GLenum format, GLenum type, const void* pixels))                                               \
  X(void, Uniform1f, (GLint location, GLfloat v0))                                                                       \
  X(void, Uniform1i, (GLint location, GLint v0))                                                                         \
  X(void, Uniform2f, (GLint location, GLfloat v0, GLfloat v1))                                                           \
  X(void, Uniform3f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2))                                               \
  X(void, Uniform4f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3))                                   \
  X(void, Uniform4fv, (GLint location, GLsizei count, const GLfloat* value))                                             \
  X(void, UniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose, const GLfloat* value))                  \
  X(void, UseProgram, (GLuint program))                                                                                  \
  X(void, VertexAttrib3f, (GLuint index, GLfloat x, GLfloat y, GLfloat z))                                               \
  X(void, VertexAttribPointer, (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,             \
                                const void* pointer))                                                                    \
  X(void, Viewport, (GLint x, GLint y, GLsizei width, GLsizei height))

#define THPS_GL_DECL(ret, name, args) \
  using PFNTHPS_GL_##name = ret(THPS_GL_CALLP) args; \
  extern PFNTHPS_GL_##name thps_gl##name;
THPS_GL_LIST(THPS_GL_DECL)
#undef THPS_GL_DECL

#define glActiveTexture thps_glActiveTexture
#define glAttachShader thps_glAttachShader
#define glBindBuffer thps_glBindBuffer
#define glBindFramebuffer thps_glBindFramebuffer
#define glBindRenderbuffer thps_glBindRenderbuffer
#define glBindSampler thps_glBindSampler
#define glBindTexture thps_glBindTexture
#define glBindVertexArray thps_glBindVertexArray
#define glBlendColor thps_glBlendColor
#define glBlendEquation thps_glBlendEquation
#define glBlendFunc thps_glBlendFunc
#define glBufferData thps_glBufferData
#define glBufferSubData thps_glBufferSubData
#define glCheckFramebufferStatus thps_glCheckFramebufferStatus
#define glClear thps_glClear
#define glClearColor thps_glClearColor
#define glClearDepthf thps_glClearDepthf
#define glColorMask thps_glColorMask
#define glCompileShader thps_glCompileShader
#define glCreateProgram thps_glCreateProgram
#define glCreateShader thps_glCreateShader
#define glCullFace thps_glCullFace
#define glDeleteBuffers thps_glDeleteBuffers
#define glDeleteFramebuffers thps_glDeleteFramebuffers
#define glDeleteProgram thps_glDeleteProgram
#define glDeleteRenderbuffers thps_glDeleteRenderbuffers
#define glDeleteSamplers thps_glDeleteSamplers
#define glDeleteShader thps_glDeleteShader
#define glDeleteTextures thps_glDeleteTextures
#define glDeleteVertexArrays thps_glDeleteVertexArrays
#define glDepthFunc thps_glDepthFunc
#define glDepthMask thps_glDepthMask
#define glDisable thps_glDisable
#define glDrawArrays thps_glDrawArrays
#define glDrawBuffers thps_glDrawBuffers
#define glDrawElements thps_glDrawElements
#define glEnable thps_glEnable
#define glEnableVertexAttribArray thps_glEnableVertexAttribArray
#define glFinish thps_glFinish
#define glFramebufferRenderbuffer thps_glFramebufferRenderbuffer
#define glFramebufferTexture2D thps_glFramebufferTexture2D
#define glFrontFace thps_glFrontFace
#define glGenBuffers thps_glGenBuffers
#define glGenFramebuffers thps_glGenFramebuffers
#define glGenRenderbuffers thps_glGenRenderbuffers
#define glGenSamplers thps_glGenSamplers
#define glGenTextures thps_glGenTextures
#define glGenVertexArrays thps_glGenVertexArrays
#define glGetError thps_glGetError
#define glGetIntegerv thps_glGetIntegerv
#define glGetProgramInfoLog thps_glGetProgramInfoLog
#define glGetProgramiv thps_glGetProgramiv
#define glGetShaderInfoLog thps_glGetShaderInfoLog
#define glGetShaderiv thps_glGetShaderiv
#define glGetString thps_glGetString
#define glGetUniformLocation thps_glGetUniformLocation
#define glIsEnabled thps_glIsEnabled
#define glLinkProgram thps_glLinkProgram
#define glPixelStorei thps_glPixelStorei
#define glPolygonOffset thps_glPolygonOffset
#define glReadBuffer thps_glReadBuffer
#define glReadPixels thps_glReadPixels
#define glRenderbufferStorage thps_glRenderbufferStorage
#define glSamplerParameteri thps_glSamplerParameteri
#define glScissor thps_glScissor
#define glShaderSource thps_glShaderSource
#define glTexImage2D thps_glTexImage2D
#define glTexParameteri thps_glTexParameteri
#define glTexSubImage2D thps_glTexSubImage2D
#define glUniform1f thps_glUniform1f
#define glUniform1i thps_glUniform1i
#define glUniform2f thps_glUniform2f
#define glUniform3f thps_glUniform3f
#define glUniform4f thps_glUniform4f
#define glUniform4fv thps_glUniform4fv
#define glUniformMatrix4fv thps_glUniformMatrix4fv
#define glUseProgram thps_glUseProgram
#define glVertexAttrib3f thps_glVertexAttrib3f
#define glVertexAttribPointer thps_glVertexAttribPointer
#define glViewport thps_glViewport

namespace thps {
bool gl_load_functions(std::string* err = nullptr);
}  // namespace thps

#endif  // _WIN32

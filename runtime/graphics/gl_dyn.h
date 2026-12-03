/* GL entry points from the current context's own driver (SDL_GL_GetProcAddress, set up by hotd3_gl_load): the
 * system's, or a custom OpenGL ES driver the launcher installed (--gl-driver), never libGLESv3's exports, which
 * always belong to the system driver. Included once, by d3d8_backend_gles.c, after <GLES3/gl3.h>. */
#define HOTD3_GL_FUNCS(X) \
    X(glActiveTexture) \
    X(glAttachShader) \
    X(glBindBuffer) \
    X(glBindFramebuffer) \
    X(glBindRenderbuffer) \
    X(glBindTexture) \
    X(glBindVertexArray) \
    X(glBlendFunc) \
    X(glBlitFramebuffer) \
    X(glBufferData) \
    X(glBufferSubData) \
    X(glCheckFramebufferStatus) \
    X(glClear) \
    X(glClearColor) \
    X(glClearDepthf) \
    X(glClearStencil) \
    X(glClientWaitSync) \
    X(glColorMask) \
    X(glCompileShader) \
    X(glCreateProgram) \
    X(glCreateShader) \
    X(glCullFace) \
    X(glDeleteBuffers) \
    X(glDeleteSync) \
    X(glDeleteTextures) \
    X(glDeleteVertexArrays) \
    X(glDepthFunc) \
    X(glDepthMask) \
    X(glDepthRangef) \
    X(glDisable) \
    X(glDisableVertexAttribArray) \
    X(glDrawArrays) \
    X(glDrawElements) \
    X(glEnable) \
    X(glEnableVertexAttribArray) \
    X(glFenceSync) \
    X(glFramebufferRenderbuffer) \
    X(glFrontFace) \
    X(glGenBuffers) \
    X(glGenFramebuffers) \
    X(glGenRenderbuffers) \
    X(glGenTextures) \
    X(glGenVertexArrays) \
    X(glGetFloatv) \
    X(glGetIntegerv) \
    X(glGetInternalformativ) \
    X(glGetProgramInfoLog) \
    X(glGetProgramiv) \
    X(glGetShaderInfoLog) \
    X(glGetShaderiv) \
    X(glGetString) \
    X(glGetUniformLocation) \
    X(glInvalidateFramebuffer) \
    X(glLinkProgram) \
    X(glMapBufferRange) \
    X(glPixelStorei) \
    X(glRenderbufferStorage) \
    X(glRenderbufferStorageMultisample) \
    X(glScissor) \
    X(glShaderSource) \
    X(glStencilFunc) \
    X(glStencilMask) \
    X(glStencilOp) \
    X(glTexParameterf) \
    X(glTexParameteri) \
    X(glTexStorage2D) \
    X(glTexSubImage2D) \
    X(glUniform1f) \
    X(glUniform1fv) \
    X(glUniform1i) \
    X(glUniform1iv) \
    X(glUniform3fv) \
    X(glUniform4f) \
    X(glUniform4fv) \
    X(glUniformMatrix4fv) \
    X(glUnmapBuffer) \
    X(glUseProgram) \
    X(glVertexAttrib2f) \
    X(glVertexAttrib4f) \
    X(glVertexAttribPointer) \
    X(glViewport) \

#define HOTD3_GL_DECLARE(n) static __typeof__(&n) p_##n;
HOTD3_GL_FUNCS(HOTD3_GL_DECLARE)

static void* (*g_gl_proc)(const char*);
static void* (*g_gl_current)(void);

/* the missing entry points' count (0 when the driver has them all) */
int hotd3_gl_load(void* (*proc)(const char*), void* (*current)(void))
{
    int missing = 0;
    g_gl_proc = proc, g_gl_current = current;
#define HOTD3_GL_LOAD(n) if (!(p_##n = (__typeof__(p_##n))proc(#n))) missing++, fprintf(stderr, "[d3d8gl] missing " #n "\n");
    HOTD3_GL_FUNCS(HOTD3_GL_LOAD)
    return missing;
}

#define glActiveTexture p_glActiveTexture
#define glAttachShader p_glAttachShader
#define glBindBuffer p_glBindBuffer
#define glBindFramebuffer p_glBindFramebuffer
#define glBindRenderbuffer p_glBindRenderbuffer
#define glBindTexture p_glBindTexture
#define glBindVertexArray p_glBindVertexArray
#define glBlendFunc p_glBlendFunc
#define glBlitFramebuffer p_glBlitFramebuffer
#define glBufferData p_glBufferData
#define glBufferSubData p_glBufferSubData
#define glCheckFramebufferStatus p_glCheckFramebufferStatus
#define glClear p_glClear
#define glClearColor p_glClearColor
#define glClearDepthf p_glClearDepthf
#define glClearStencil p_glClearStencil
#define glClientWaitSync p_glClientWaitSync
#define glColorMask p_glColorMask
#define glCompileShader p_glCompileShader
#define glCreateProgram p_glCreateProgram
#define glCreateShader p_glCreateShader
#define glCullFace p_glCullFace
#define glDeleteBuffers p_glDeleteBuffers
#define glDeleteSync p_glDeleteSync
#define glDeleteTextures p_glDeleteTextures
#define glDeleteVertexArrays p_glDeleteVertexArrays
#define glDepthFunc p_glDepthFunc
#define glDepthMask p_glDepthMask
#define glDepthRangef p_glDepthRangef
#define glDisable p_glDisable
#define glDisableVertexAttribArray p_glDisableVertexAttribArray
#define glDrawArrays p_glDrawArrays
#define glDrawElements p_glDrawElements
#define glEnable p_glEnable
#define glEnableVertexAttribArray p_glEnableVertexAttribArray
#define glFenceSync p_glFenceSync
#define glFramebufferRenderbuffer p_glFramebufferRenderbuffer
#define glFrontFace p_glFrontFace
#define glGenBuffers p_glGenBuffers
#define glGenFramebuffers p_glGenFramebuffers
#define glGenRenderbuffers p_glGenRenderbuffers
#define glGenTextures p_glGenTextures
#define glGenVertexArrays p_glGenVertexArrays
#define glGetFloatv p_glGetFloatv
#define glGetIntegerv p_glGetIntegerv
#define glGetInternalformativ p_glGetInternalformativ
#define glGetProgramInfoLog p_glGetProgramInfoLog
#define glGetProgramiv p_glGetProgramiv
#define glGetShaderInfoLog p_glGetShaderInfoLog
#define glGetShaderiv p_glGetShaderiv
#define glGetString p_glGetString
#define glGetUniformLocation p_glGetUniformLocation
#define glInvalidateFramebuffer p_glInvalidateFramebuffer
#define glLinkProgram p_glLinkProgram
#define glMapBufferRange p_glMapBufferRange
#define glPixelStorei p_glPixelStorei
#define glRenderbufferStorage p_glRenderbufferStorage
#define glRenderbufferStorageMultisample p_glRenderbufferStorageMultisample
#define glScissor p_glScissor
#define glShaderSource p_glShaderSource
#define glStencilFunc p_glStencilFunc
#define glStencilMask p_glStencilMask
#define glStencilOp p_glStencilOp
#define glTexParameterf p_glTexParameterf
#define glTexParameteri p_glTexParameteri
#define glTexStorage2D p_glTexStorage2D
#define glTexSubImage2D p_glTexSubImage2D
#define glUniform1f p_glUniform1f
#define glUniform1fv p_glUniform1fv
#define glUniform1i p_glUniform1i
#define glUniform1iv p_glUniform1iv
#define glUniform3fv p_glUniform3fv
#define glUniform4f p_glUniform4f
#define glUniform4fv p_glUniform4fv
#define glUniformMatrix4fv p_glUniformMatrix4fv
#define glUnmapBuffer p_glUnmapBuffer
#define glUseProgram p_glUseProgram
#define glVertexAttrib2f p_glVertexAttrib2f
#define glVertexAttrib4f p_glVertexAttrib4f
#define glVertexAttribPointer p_glVertexAttribPointer
#define glViewport p_glViewport

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <android/native_window_jni.h>
#include <pthread.h>
#include <string.h>

static GLuint shader(GLenum type, const char *source) {
  GLuint value = glCreateShader(type);
  glShaderSource(value, 1, &source, NULL);
  glCompileShader(value);
  GLint compiled = 0;
  glGetShaderiv(value, GL_COMPILE_STATUS, &compiled);
  return compiled ? value : 0;
}

static int triangle(int vertex_bindings) {
  GLuint vertex = shader(GL_VERTEX_SHADER, "#version 300 es\nlayout(location=0) in vec2 p; void main() { gl_Position=vec4(p,0,1); }");
  GLuint fragment = shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float; out vec4 c; void main() { c=vec4(0,1,0,1); }");
  if (!vertex || !fragment) return 0;
  GLuint program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  if (!linked) return 0;
  glUseProgram(program);
  static const GLfloat vertices[] = {-.25f, -.25f, .25f, -.25f, 0, .25f};
  GLuint buffer, array;
  glGenVertexArrays(1, &array);
  glBindVertexArray(array);
  glGenBuffers(1, &buffer);
  glBindBuffer(GL_ARRAY_BUFFER, buffer);
  glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
  if (vertex_bindings) {
    glBindVertexBuffer(0, buffer, 0, 2 * sizeof(GLfloat));
    glVertexAttribFormat(0, 2, GL_FLOAT, GL_FALSE, 0);
    glVertexAttribBinding(0, 0);
    glVertexAttribIFormat(1, 1, GL_INT, 0);
    glVertexBindingDivisor(0, 0);
  } else {
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
  }
  glEnableVertexAttribArray(0);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glDeleteVertexArrays(1, &array);
  return glGetError() == GL_NO_ERROR;
}

static int texture_buffer(const char *whole, const char *range) {
  PFNGLTEXBUFFEREXTPROC tex_buffer = (PFNGLTEXBUFFEREXTPROC)eglGetProcAddress(whole);
  PFNGLTEXBUFFERRANGEEXTPROC tex_buffer_range = (PFNGLTEXBUFFERRANGEEXTPROC)eglGetProcAddress(range);
  if (!tex_buffer || !tex_buffer_range) return 0;
  const GLubyte data[] = {16, 32, 64, 128};
  GLuint buffer, texture;
  glGenBuffers(1, &buffer);
  glBindBuffer(GL_ARRAY_BUFFER, buffer);
  glBufferData(GL_ARRAY_BUFFER, sizeof data, data, GL_STATIC_DRAW);
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_BUFFER_EXT, texture);
  tex_buffer(GL_TEXTURE_BUFFER_EXT, GL_R8, buffer);
  tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R8, buffer, 0, sizeof data);
  glDeleteTextures(1, &texture);
  glDeleteBuffers(1, &buffer);
  return glGetError() == GL_NO_ERROR;
}

static const char *check_texture_buffers(int count) {
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  if ((major > 3 || (major == 3 && minor >= 2)) && !texture_buffer("glTexBuffer", "glTexBufferRange"))
    return "native EGL did not expose the ES 3.2 texture buffer commands";
  for (int i = 0; i < count; i++) {
    const char *extension = (const char *)glGetStringi(GL_EXTENSIONS, i);
    if (!extension) continue;
    if (!strcmp(extension, "GL_EXT_texture_buffer") && !texture_buffer("glTexBufferEXT", "glTexBufferRangeEXT"))
      return "native EGL did not expose GL_EXT_texture_buffer";
    if (!strcmp(extension, "GL_OES_texture_buffer") && !texture_buffer("glTexBufferOES", "glTexBufferRangeOES"))
      return "native EGL did not expose GL_OES_texture_buffer";
  }
  return NULL;
}

static const char *draw(ANativeWindow *window) {
  if (eglGetDisplay((EGLNativeDisplayType)1) != EGL_NO_DISPLAY || eglGetError() != EGL_BAD_PARAMETER || eglGetError() != EGL_SUCCESS)
    return "native EGL did not report a non-default display";
  EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL)) return "native eglInitialize failed";
  if (!eglBindAPI(EGL_OPENGL_ES_API)) return "native eglBindAPI failed";
  EGLConfig config;
  EGLint count = 0;
  const EGLint attributes[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                               EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
  if (!eglChooseConfig(display, attributes, &config, 1, &count) || count != 1) return "native eglChooseConfig failed";
  EGLint type = 0;
  if (!eglGetConfigAttrib(display, config, EGL_SURFACE_TYPE, &type) || !(type & EGL_WINDOW_BIT)) return "config has no window bit";
  const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
  if (context == EGL_NO_CONTEXT) return "native context creation failed";
  EGLint too_many[259];
  for (int i = 0; i < 258; i += 2) {
    too_many[i] = EGL_RENDER_BUFFER;
    too_many[i + 1] = EGL_BACK_BUFFER;
  }
  too_many[258] = EGL_NONE;
  if (eglCreateWindowSurface(display, config, window, too_many) != EGL_NO_SURFACE || eglGetError() != EGL_BAD_ATTRIBUTE)
    return "native EGL accepted more than 128 window attributes";
  for (int i = 0; i < 258; i += 2) {
    too_many[i] = EGL_RED_SIZE;
    too_many[i + 1] = 8;
  }
  if (eglChooseConfig(display, too_many, &config, 1, &count) || eglGetError() != EGL_BAD_ATTRIBUTE)
    return "native EGL accepted more than 128 config attributes";
  too_many[256] = EGL_NONE;
  if (!eglChooseConfig(display, too_many, NULL, 0, &count) || count < 1)
    return "native EGL rejected 128 config attributes";
  const EGLint invalid_colorspace[] = {EGL_GL_COLORSPACE_KHR, -1, EGL_NONE};
  EGLSurface bad = eglCreateWindowSurface(display, config, window, invalid_colorspace);
  if (bad != EGL_NO_SURFACE || eglGetError() != EGL_BAD_ATTRIBUTE) return "native EGL accepted an invalid window colorspace";
  const EGLint pbuffer_attributes[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_GL_COLORSPACE_KHR, EGL_GL_COLORSPACE_SRGB_KHR, EGL_NONE};
  EGLSurface pbuffer = eglCreatePbufferSurface(display, config, pbuffer_attributes);
  EGLint srgb_error = eglGetError();
  int srgb = pbuffer != EGL_NO_SURFACE;
  if (srgb) eglDestroySurface(display, pbuffer);
  const EGLint srgb_attributes[] = {EGL_GL_COLORSPACE_KHR, EGL_GL_COLORSPACE_SRGB_KHR, EGL_NONE};
  EGLSurface target = eglCreateWindowSurface(display, config, window, srgb_attributes);
  if (eglGetError() != srgb_error || (target != EGL_NO_SURFACE) != srgb)
    return "native EGL colorspace result differs from the driver's pbuffer";
  if (!srgb) target = eglCreateWindowSurface(display, config, window, NULL);
  if (target == EGL_NO_SURFACE || !eglMakeCurrent(display, target, target, context)) return "native eglMakeCurrent failed";
  EGLint colorspace = 0;
  if (srgb && (!eglQuerySurface(display, target, EGL_GL_COLORSPACE_KHR, &colorspace) || colorspace != EGL_GL_COLORSPACE_SRGB_KHR))
    return "native EGL ignored the sRGB window colorspace";
  if (eglGetCurrentContext() != context || eglGetCurrentSurface(EGL_DRAW) != target) return "native EGL current state was lost";
  EGLint width = 0, height = 0;
  if (!eglQuerySurface(display, target, EGL_WIDTH, &width) || !eglQuerySurface(display, target, EGL_HEIGHT, &height)
      || width != 64 || height != 64) return "native EGL window geometry was lost";
  PFNGLCLEARCOLORPROC clear_color = (PFNGLCLEARCOLORPROC)eglGetProcAddress("glClearColor");
  if (!clear_color || eglGetProcAddress("glApksimUnknownExtension")) return "native eglGetProcAddress did not resolve GLES";
  GLint extensions = 0;
  GLint minor = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  if (!glGetString(GL_VERSION) || extensions <= 0 || !glGetStringi(GL_EXTENSIONS, 0)) return "native GLES queries did not see ES3";
  const char *texture_error = check_texture_buffers(extensions);
  if (texture_error) return texture_error;
  clear_color(0, 0, 1, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, width, height / 2);
  clear_color(1, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, width, height);
  if (!triangle(minor >= 1) || !eglSwapBuffers(display, target)) return "native EGL did not draw and swap its frame";
  if (!eglReleaseThread() || eglGetCurrentContext() != EGL_NO_CONTEXT || glGetString(GL_VERSION))
    return "native EGL did not clear its thread state";
  if (!eglDestroySurface(display, target) || !eglDestroyContext(display, context) || !eglTerminate(display))
    return "native EGL teardown failed";
  return "ok";
}

typedef struct { ANativeWindow *window; const char *result; } Frame;

static void *render_thread(void *arg) {
  Frame *frame = arg;
  frame->result = draw(frame->window);
  ANativeWindow_release(frame->window);
  return NULL;
}

JNIEXPORT jstring JNICALL Java_dev_apksim_replacedfixture_NativeEglActivity_render(JNIEnv *env, jclass klass, jobject surface) {
  ANativeWindow *window = ANativeWindow_fromSurface(env, surface);
  if (!window) return (*env)->NewStringUTF(env, "native window creation failed");
  Frame frame = {.window = window};
  pthread_t thread;
  if (pthread_create(&thread, NULL, render_thread, &frame)) {
    ANativeWindow_release(window);
    return (*env)->NewStringUTF(env, "native EGL thread creation failed");
  }
  if (pthread_join(thread, NULL)) return (*env)->NewStringUTF(env, "native EGL thread join failed");
  return (*env)->NewStringUTF(env, frame.result);
}

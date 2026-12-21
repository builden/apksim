// Public Android native window and graphics ABI. NativeWindows owns the opaque window handle,
// and NativeEgl supplies shared EGL/GLES entrypoints when a graphics backend is enabled.
#include <errno.h>
#include <jni.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "elfloader.h"

typedef struct ANativeWindow ANativeWindow;
typedef struct {
  int32_t width, height, stride, format;
  void *bits;
  uint32_t reserved[6];
} WindowBuffer;  // ANativeWindow_Buffer
typedef struct { int32_t left, top, right, bottom; } WindowRect;  // ARect

static JavaVM *vm;
static jclass helper;
static jclass egl_helper;
static jmethodID m_gl_resolve;
static jmethodID m_from_surface, m_acquire, m_release, m_width, m_height, m_format, m_geometry, m_lock, m_post;
static pthread_key_t attach_key;
static pthread_once_t attach_once = PTHREAD_ONCE_INIT;
static int attach_key_error;

static void detach_thread(void *unused) {
  (void)unused;
  (*vm)->DetachCurrentThread(vm);
}

static void make_key(void) { attach_key_error = pthread_key_create(&attach_key, detach_thread); }

void nativewindow_init(void *jenv) {
  JNIEnv *env = jenv;
  if (helper) return;
  (*env)->GetJavaVM(env, &vm);
  jclass c = (*env)->FindClass(env, "dev/apksim/video/NativeWindows");
  if (c) {
    const struct { jmethodID *id; const char *name, *signature; } methods[] = {
      {&m_from_surface, "fromSurface", "(Landroid/view/Surface;)J"},
      {&m_acquire, "acquire", "(J)V"}, {&m_release, "release", "(J)V"},
      {&m_width, "width", "(J)I"}, {&m_height, "height", "(J)I"}, {&m_format, "format", "(J)I"},
      {&m_geometry, "setBuffersGeometry", "(JIII)I"}, {&m_lock, "lock", "(J[I)J"},
      {&m_post, "unlockAndPost", "(J)I"},
    };
    for (size_t i = 0; i < sizeof methods / sizeof methods[0]; i++) {
      *methods[i].id = (*env)->GetStaticMethodID(env, c, methods[i].name, methods[i].signature);
      if (!*methods[i].id) break;
    }
    if (!(*env)->ExceptionCheck(env)) helper = (*env)->NewGlobalRef(env, c);
    (*env)->DeleteLocalRef(env, c);
  }
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionDescribe(env);
  c = (*env)->FindClass(env, "dev/apksim/gl/NativeEgl");
  if (c) {
    m_gl_resolve = (*env)->GetStaticMethodID(env, c, "resolve", "(Ljava/lang/String;Ljava/lang/String;)J");
    if (m_gl_resolve) egl_helper = (*env)->NewGlobalRef(env, c);
    (*env)->DeleteLocalRef(env, c);
  }
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionDescribe(env);
}

static JNIEnv *env_for_call(void) {
  if (!helper) return NULL;
  JNIEnv *env = NULL;
  jint status = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
  if (status == JNI_OK) return env;
  if (status != JNI_EDETACHED) return NULL;
  pthread_once(&attach_once, make_key);
  if (attach_key_error || (*vm)->AttachCurrentThreadAsDaemon(vm, (void **)&env, NULL) != JNI_OK) return NULL;
  if (pthread_setspecific(attach_key, (void *)1) == 0) return env;
  (*vm)->DetachCurrentThread(vm);
  return NULL;
}

static ANativeWindow *from_surface(JNIEnv *env, jobject surface) {
  if (!helper || !env || !surface) return NULL;
  jlong id = (*env)->CallStaticLongMethod(env, helper, m_from_surface, surface);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionDescribe(env);
    return NULL;
  }
  return (ANativeWindow *)(uintptr_t)id;
}

static void change_ref(ANativeWindow *window, jmethodID method) {
  JNIEnv *env = env_for_call();
  if (!env || !window) return;
  (*env)->CallStaticVoidMethod(env, helper, method, (jlong)(uintptr_t)window);
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionDescribe(env);
}

static void acquire(ANativeWindow *window) { change_ref(window, m_acquire); }
static void release(ANativeWindow *window) { change_ref(window, m_release); }

static int query(ANativeWindow *window, jmethodID method) {
  JNIEnv *env = env_for_call();
  if (!env || !window) return -EINVAL;
  jint result = (*env)->CallStaticIntMethod(env, helper, method, (jlong)(uintptr_t)window);
  if (!(*env)->ExceptionCheck(env)) return result;
  (*env)->ExceptionDescribe(env);
  return -EINVAL;
}

static int width(ANativeWindow *window) { return query(window, m_width); }
static int height(ANativeWindow *window) { return query(window, m_height); }
static int format(ANativeWindow *window) { return query(window, m_format); }
static int post(ANativeWindow *window) { return query(window, m_post); }

static int geometry(ANativeWindow *window, int32_t w, int32_t h, int32_t f) {
  JNIEnv *env = env_for_call();
  if (!env || !window) return -EINVAL;
  jint result = (*env)->CallStaticIntMethod(env, helper, m_geometry, (jlong)(uintptr_t)window, w, h, f);
  if (!(*env)->ExceptionCheck(env)) return result;
  (*env)->ExceptionDescribe(env);
  return -EINVAL;
}

static int lock_buffer(ANativeWindow *window, WindowBuffer *buffer, WindowRect *dirty) {
  JNIEnv *env = env_for_call();
  if (!env || !window || !buffer) return -EINVAL;
  jintArray out = (*env)->NewIntArray(env, 3);
  if (!out) {
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    return -ENOMEM;
  }
  jlong bits = (*env)->CallStaticLongMethod(env, helper, m_lock, (jlong)(uintptr_t)window, out);
  jint values[3];
  if (bits > 0 && !(*env)->ExceptionCheck(env)) (*env)->GetIntArrayRegion(env, out, 0, 3, values);
  (*env)->DeleteLocalRef(env, out);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionDescribe(env);
    return -EINVAL;
  }
  if (bits <= 0) return bits ? (int)bits : -EINVAL;
  *buffer = (WindowBuffer){.width = values[0], .height = values[1], .stride = values[0], .format = values[2],
                           .bits = (void *)(uintptr_t)bits};
  // A software window hands the producer the whole buffer. The caller redraws the expanded rectangle.
  if (dirty) *dirty = (WindowRect){0, 0, buffer->width, buffer->height};
  return 0;
}

void *nativewindow_lookup(const char *name) {
  if (!strcmp(name, "ANativeWindow_fromSurface")) return from_surface;
  if (!strcmp(name, "ANativeWindow_acquire")) return acquire;
  if (!strcmp(name, "ANativeWindow_release")) return release;
  if (!strcmp(name, "ANativeWindow_getWidth")) return width;
  if (!strcmp(name, "ANativeWindow_getHeight")) return height;
  if (!strcmp(name, "ANativeWindow_getFormat")) return format;
  if (!strcmp(name, "ANativeWindow_setBuffersGeometry")) return geometry;
  if (!strcmp(name, "ANativeWindow_lock")) return lock_buffer;
  if (!strcmp(name, "ANativeWindow_unlockAndPost")) return post;
  return nativeactivity_lookup(name);
}

static void *get_proc(const char *name) { return name ? nativeegl_lookup(name) : NULL; }

void *nativeegl_lookup(const char *name) {
  if (!egl_helper || (strncmp(name, "egl", 3) && strncmp(name, "gl", 2))) return NULL;
  if (!strcmp(name, "eglGetProcAddress")) return nativeegl_lookup("eglGetDisplay") ? get_proc : NULL;
  static struct { const char *name, *signature; _Atomic(void *) address; } table[] = {
    {"eglBindAPI", "II"}, {"eglChooseConfig", "IPPPIP"}, {"eglCreateContext", "PPPPP"},
    {"eglCreatePbufferSurface", "PPPP"}, {"eglCreateWindowSurface", "PPPPP"}, {"eglDestroyContext", "IPP"},
    {"eglDestroySurface", "IPP"}, {"eglGetConfigAttrib", "IPPIP"}, {"eglGetConfigs", "IPPIP"},
    {"eglGetCurrentContext", "P"}, {"eglGetCurrentDisplay", "P"}, {"eglGetCurrentSurface", "PI"},
    {"eglGetDisplay", "PP"}, {"eglGetError", "I"}, {"eglInitialize", "IPPP"}, {"eglMakeCurrent", "IPPPP"},
    {"eglQueryAPI", "I"}, {"eglQueryContext", "IPPIP"}, {"eglQueryString", "PPI"}, {"eglQuerySurface", "IPPIP"},
    {"eglReleaseThread", "I"}, {"eglSurfaceAttrib", "IPPII"}, {"eglSwapBuffers", "IPP"}, {"eglSwapInterval", "IPI"},
    {"eglTerminate", "IP"}, {"eglWaitClient", "I"}, {"eglWaitGL", "I"}, {"eglWaitNative", "II"},
    #include "gles-core.inc"
    {"glTexBuffer", "VIII"}, {"glTexBufferRange", "VIIIJJ"},
    {"glTexBufferEXT", "VIII"}, {"glTexBufferRangeEXT", "VIIIJJ"},
    {"glTexBufferOES", "VIII"}, {"glTexBufferRangeOES", "VIIIJJ"},
  };
  for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
    if (strcmp(table[i].name, name)) continue;
    void *address = atomic_load(&table[i].address);
    if (address) return address;
    JNIEnv *env = env_for_call();
    if (!env) return NULL;
    jstring symbol = (*env)->NewStringUTF(env, name);
    jstring signature = symbol ? (*env)->NewStringUTF(env, table[i].signature) : NULL;
    jlong bits = signature ? (*env)->CallStaticLongMethod(env, egl_helper, m_gl_resolve, symbol, signature) : 0;
    if (symbol) (*env)->DeleteLocalRef(env, symbol);
    if (signature) (*env)->DeleteLocalRef(env, signature);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionDescribe(env);
      return NULL;
    }
    address = (void *)(uintptr_t)bits;
    if (address) atomic_store(&table[i].address, address);
    return address;
  }
  return NULL;
}

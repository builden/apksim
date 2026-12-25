#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>

static jlong fail(JNIEnv *env, const char *message) {
  (*env)->ThrowNew(env, (*env)->FindClass(env, "java/lang/AssertionError"), message);
  return 0;
}

typedef struct { ANativeWindow *window; int result; } Post;

static void *post_on_worker(void *arg) {
  Post *post = arg;
  post->result = ANativeWindow_unlockAndPost(post->window);
  ANativeWindow_release(post->window);
  return NULL;
}

JNIEXPORT jlong JNICALL Java_dev_apksim_replacedfixture_NativeWindowActivity_render(
    JNIEnv *env, jclass klass, jobject surface, jint width, jint height, jint color, jboolean replacement) {
  ANativeWindow *window = ANativeWindow_fromSurface(env, surface);
  if (!window) return fail(env, "ANativeWindow_fromSurface returned NULL");
  ANativeWindow *same = ANativeWindow_fromSurface(env, surface);
  if (window != same) return fail(env, "one Surface gave two native windows");
  ANativeWindow_release(same);
  ANativeWindow_acquire(window);
  ANativeWindow_release(window);
  if (ANativeWindow_getWidth(window) != width || ANativeWindow_getHeight(window) != height)
    return fail(env, "native window dimensions differ from the holder");

  void *lib = dlopen("libnativewindow.so", RTLD_NOW);
  if (!lib || !dlsym(lib, "ANativeWindow_getWidth")) return fail(env, "libnativewindow has no width query");
  dlclose(lib);
  int format = replacement ? WINDOW_FORMAT_RGB_565 : WINDOW_FORMAT_RGBX_8888;
  if (ANativeWindow_setBuffersGeometry(window, 0, 11, format) >= 0
      || ANativeWindow_setBuffersGeometry(window, replacement ? 8192 : 4096, 4096, format) != 0
      || ANativeWindow_setBuffersGeometry(window, 23, 11, format) != 0
      || ANativeWindow_setBuffersGeometry(window, 5, 5, -1) != -EINVAL
      || ANativeWindow_setBuffersGeometry(window, 16385, 1, format) != -EINVAL
      || ANativeWindow_setBuffersGeometry(window, 8192, 4097, format) != -EINVAL
      || ANativeWindow_getFormat(window) != format)
    return fail(env, "unexpected buffer geometry result");

  ANativeWindow_Buffer buffer;
  ARect dirty = {1, 1, 3, 4};
  if (ANativeWindow_lock(window, &buffer, &dirty) != 0) return fail(env, "could not lock native window");
  if (buffer.width != 23 || buffer.height != 11 || buffer.stride < buffer.width || buffer.format != format
      || !buffer.bits || dirty.left != 0 || dirty.top != 0 || dirty.right != 23 || dirty.bottom != 11)
    return fail(env, "native window buffer has incorrect bounds or layout");
  ANativeWindow_Buffer second;
  if (ANativeWindow_lock(window, &second, NULL) >= 0 || ANativeWindow_setBuffersGeometry(window, 5, 5, format) >= 0)
    return fail(env, "locked window accepted a second lock or a resize");

  for (int y = 0; y < buffer.height; y++) {
    for (int x = 0; x < buffer.width; x++) {
      size_t i = (size_t)y * buffer.stride + x;
      if (replacement) {
        ((uint16_t *)buffer.bits)[i] = 0x001f;
      } else {
        uint8_t *p = (uint8_t *)buffer.bits + i * 4;
        p[0] = (uint32_t)color >> 16;
        p[1] = (uint32_t)color >> 8;
        p[2] = color;
        p[3] = 0;  // RGBX is opaque even when its unused byte is zero.
      }
    }
  }
  if (replacement) {
    Post post = {.window = window, .result = -1};
    pthread_t worker;
    ANativeWindow_acquire(window);
    if (pthread_create(&worker, NULL, post_on_worker, &post) != 0) {
      ANativeWindow_release(window);
      return fail(env, "could not start native window worker");
    }
    if (pthread_join(worker, NULL) != 0 || post.result != 0) return fail(env, "native window worker could not post pixels");
  } else if (ANativeWindow_unlockAndPost(window) != 0) {
    return fail(env, "could not post native window pixels");
  }
  if (ANativeWindow_setBuffersGeometry(window, 0, 0, 0) != 0 || ANativeWindow_getWidth(window) != width
      || ANativeWindow_getHeight(window) != height)
    return fail(env, "reset did not restore native window dimensions");
  if (replacement) {
    if (ANativeWindow_lock(window, &buffer, NULL)) return fail(env, "could not lock the last frame");
    ANativeWindow_release(window);
    ANativeWindow *again = ANativeWindow_fromSurface(env, surface);
    if (!again || again == window) return fail(env, "reopening the surface revived an abandoned buffer");
    if (ANativeWindow_unlockAndPost(window) != -ENODEV) return fail(env, "lost the lock after the last release");
    int default_width = ANativeWindow_getFormat(again) == WINDOW_FORMAT_RGB_565 ? 8192 : 4096;
    if (ANativeWindow_setBuffersGeometry(again, default_width, 4096, 0) ||
        ANativeWindow_setBuffersGeometry(again, default_width, 4097, 0) != -EINVAL)
      return fail(env, "buffer size ignored the surface format");
    ANativeWindow_release(again);
    return 0;
  }
  if (ANativeWindow_lock(window, &buffer, NULL) != 0) return fail(env, "second frame could not be locked");
  return (jlong)(uintptr_t)window;
}

JNIEXPORT void JNICALL Java_dev_apksim_replacedfixture_NativeWindowActivity_checkDetached(
    JNIEnv *env, jclass klass, jlong handle) {
  ANativeWindow *window = (ANativeWindow *)(uintptr_t)handle;
  int posted = ANativeWindow_unlockAndPost(window);
  ANativeWindow_release(window);
  if (posted >= 0) fail(env, "detached window accepted a late post");
}

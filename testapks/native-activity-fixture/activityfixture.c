#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct {
  int started, resumed, has_window;
} State;

static const uint8_t marker = 42;

static void start(ANativeActivity *activity) {
  State *state = activity->instance;
  if (state->started) abort();
  state->started = 1;
}

static void resume(ANativeActivity *activity) {
  State *state = activity->instance;
  if (!state->started || state->resumed) abort();
  state->resumed = 1;
}

static void pause_activity(ANativeActivity *activity) {
  State *state = activity->instance;
  if (!state->resumed) abort();
  state->resumed = 0;
}

static void stop(ANativeActivity *activity) {
  State *state = activity->instance;
  if (!state->started || state->resumed) abort();
  state->started = 0;
}

static void *save(ANativeActivity *activity, size_t *size) {
  (void)activity;
  uint8_t *saved = malloc(1);
  if (!saved) abort();
  *saved = marker;
  *size = 1;
  return saved;
}

static void draw(ANativeActivity *activity, ANativeWindow *window) {
  State *state = activity->instance;
  if (!state->resumed || state->has_window) abort();
  state->has_window = 1;
  if (ANativeWindow_setBuffersGeometry(window, 0, 0, WINDOW_FORMAT_RGBX_8888)) abort();
  ANativeWindow_Buffer buffer;
  if (ANativeWindow_lock(window, &buffer, NULL)) abort();
  for (int y = 0; y < buffer.height; ++y) {
    uint32_t *row = (uint32_t *)buffer.bits + y * buffer.stride;
    for (int x = 0; x < buffer.width; ++x) row[x] = 0xff40a010;
  }
  if (ANativeWindow_unlockAndPost(window)) abort();
  __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", "window posted");
}

static void destroy_window(ANativeActivity *activity, ANativeWindow *window) {
  State *state = activity->instance;
  if (!state->has_window || !window) abort();
  state->has_window = 0;
}

static void destroy(ANativeActivity *activity) {
  State *state = activity->instance;
  if (state->has_window || state->started) abort();
  free(state);
  __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", "native destroyed");
}

jint JNI_OnLoad(JavaVM *vm, void *reserved) {
  (void)vm;
  (void)reserved;
  abort();  // A NativeActivity's platform load does not call JNI_OnLoad.
}

void ANativeActivity_onCreate(ANativeActivity *activity, void *saved, size_t size) {
  if (!activity->vm || !activity->env || !activity->clazz || !activity->assetManager ||
      !activity->internalDataPath || !activity->externalDataPath || activity->sdkVersion < 28 ||
      (saved ? size != 1 || *(uint8_t *)saved != marker : size != 0)) abort();
  JNIEnv *env = activity->env;
  jclass type = (*env)->GetObjectClass(env, activity->clazz);
  jmethodID get_loader = (*env)->GetMethodID(env, type, "getClassLoader", "()Ljava/lang/ClassLoader;");
  jobject loader = (*env)->CallObjectMethod(env, activity->clazz, get_loader);
  jclass loader_class = (*env)->FindClass(env, "java/lang/ClassLoader");
  jmethodID find = (*env)->GetMethodID(env, loader_class, "findClass", "(Ljava/lang/String;)Ljava/lang/Class;");
  jvalue name[] = {{.l = (*env)->NewStringUTF(env, "android/app/NativeActivity")}};
  if (!(*env)->IsSameObject(env, type, (*env)->CallObjectMethod(env, loader, find, name[0].l)) ||
      !(*env)->IsSameObject(env, type, (*env)->CallObjectMethodA(env, loader, find, name))) abort();
  activity->instance = calloc(1, sizeof(State));
  if (!activity->instance) abort();
  activity->callbacks->onStart = start;
  activity->callbacks->onResume = resume;
  activity->callbacks->onPause = pause_activity;
  activity->callbacks->onStop = stop;
  activity->callbacks->onSaveInstanceState = save;
  activity->callbacks->onNativeWindowCreated = draw;
  activity->callbacks->onNativeWindowDestroyed = destroy_window;
  activity->callbacks->onDestroy = destroy;
  __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", saved ? "native restored" : "native entry");
}

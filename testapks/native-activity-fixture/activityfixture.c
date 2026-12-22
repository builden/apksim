#include <android/configuration.h>
#include <android/input.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct {
  int started, resumed, has_window;
  int touch_down;
  ANativeWindow *window;
  AInputQueue *input;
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

static void paint(ANativeWindow *window, uint32_t color) {
  ANativeWindow_Buffer buffer;
  if (ANativeWindow_lock(window, &buffer, NULL)) abort();
  for (int y = 0; y < buffer.height; ++y) {
    uint32_t *row = (uint32_t *)buffer.bits + y * buffer.stride;
    for (int x = 0; x < buffer.width; ++x) row[x] = color;
  }
  if (ANativeWindow_unlockAndPost(window)) abort();
}

static void draw(ANativeActivity *activity, ANativeWindow *window) {
  State *state = activity->instance;
  if (!state->resumed || state->has_window) abort();
  state->has_window = 1;
  state->window = window;
  if (ANativeWindow_setBuffersGeometry(window, 0, 0, WINDOW_FORMAT_RGBX_8888)) abort();
  paint(window, 0xff40a010);
  __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", "window posted");
}

static int input_ready(int fd, int events, void *data) {
  (void)fd;
  State *state = data;
  if (!(events & ALOOPER_EVENT_INPUT) || !state->input || !AInputQueue_hasEvents(state->input)) abort();
  AInputEvent *event;
  while (AInputQueue_getEvent(state->input, &event) >= 0) {
    if (AInputQueue_preDispatchEvent(state->input, event)) continue;
    int handled = 0;
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION && state->window) {
      if (AMotionEvent_getPointerCount(event) != 1 || AMotionEvent_getPointerId(event, 0) != 0 ||
          AInputEvent_getSource(event) != AINPUT_SOURCE_TOUCHSCREEN ||
          AMotionEvent_getEventTime(event) < AMotionEvent_getDownTime(event)) abort();
      const float x = AMotionEvent_getX(event, 0), y = AMotionEvent_getY(event, 0);
      if (x != AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, 0) ||
          x <= 0 || x >= ANativeWindow_getWidth(state->window) ||
          y <= 0 || y >= ANativeWindow_getHeight(state->window)) abort();
      const int action = AMotionEvent_getAction(event);
      if (action == AMOTION_EVENT_ACTION_DOWN) state->touch_down = 1;
      if (action == AMOTION_EVENT_ACTION_UP) {
        if (!state->touch_down) abort();
        state->touch_down = 0;
        paint(state->window, 0xff2074ee);
        __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", "touch accepted");
      }
      handled = 1;
    }
    AInputQueue_finishEvent(state->input, event, handled);
  }
  return 1;
}

static void create_input(ANativeActivity *activity, AInputQueue *queue) {
  State *state = activity->instance;
  ALooper *looper = ALooper_forThread();
  if (state->input || !looper || !queue) abort();
  state->input = queue;
  AInputQueue_attachLooper(queue, looper, ALOOPER_POLL_CALLBACK, input_ready, state);
}

static void destroy_input(ANativeActivity *activity, AInputQueue *queue) {
  State *state = activity->instance;
  if (state->input != queue) abort();
  AInputQueue_detachLooper(queue);
  state->input = NULL;
}

static void destroy_window(ANativeActivity *activity, ANativeWindow *window) {
  State *state = activity->instance;
  if (!state->has_window || !window) abort();
  state->has_window = 0;
  state->window = NULL;
}

static void destroy(ANativeActivity *activity) {
  State *state = activity->instance;
  if (state->has_window || state->started || state->input) abort();
  free(state);
  __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", "native destroyed");
}

jint JNI_OnLoad(JavaVM *vm, void *reserved) {
  (void)vm;
  (void)reserved;
  abort();  // A NativeActivity's platform load does not call JNI_OnLoad.
}

static void check_configuration(AAssetManager *manager) {
  AConfiguration *config = AConfiguration_new();
  if (!config) abort();
  char language[3] = {1, 1, '.'}, country[3] = {1, 1, '.'};
  AConfiguration_getLanguage(config, language);
  AConfiguration_getCountry(config, country);
  if (language[0] || language[1] || country[0] || country[1]) abort();
  AConfiguration_fromAssetManager(config, manager);
  AConfiguration_getLanguage(config, language);
  AConfiguration_getCountry(config, country);
  AConfiguration_delete(config);
  if (language[2] != '.' || country[2] != '.') abort();
  __android_log_print(ANDROID_LOG_INFO, "nativeactivityfixture", "native locale %c%c-%c%c",
                      language[0], language[1], country[0], country[1]);
}

void ANativeActivity_onCreate(ANativeActivity *activity, void *saved, size_t size) {
  if (!activity->vm || !activity->env || !activity->clazz || !activity->assetManager ||
      !activity->internalDataPath || !activity->externalDataPath || activity->sdkVersion < 28 ||
      (saved ? size != 1 || *(uint8_t *)saved != marker : size != 0)) abort();
  check_configuration(activity->assetManager);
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
  activity->callbacks->onInputQueueCreated = create_input;
  activity->callbacks->onInputQueueDestroyed = destroy_input;
  activity->callbacks->onDestroy = destroy;
  __android_log_write(ANDROID_LOG_INFO, "nativeactivityfixture", saved ? "native restored" : "native entry");
}

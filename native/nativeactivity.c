// The NDK's native_activity.h ABI, with the same windows and assets as other APK libraries.
#include <jni.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "elfloader.h"
#include "nativeinput.h"

typedef struct Activity Activity;
typedef struct Window Window;
typedef struct { int32_t left, top, right, bottom; } Rect;
typedef struct {
  void (*start)(Activity *);
  void (*resume)(Activity *);
  void *(*save)(Activity *, size_t *);
  void (*pause)(Activity *);
  void (*stop)(Activity *);
  void (*destroy)(Activity *);
  void (*focus)(Activity *, int);
  void (*window_created)(Activity *, Window *);
  void (*window_resized)(Activity *, Window *);
  void (*window_redraw)(Activity *, Window *);
  void (*window_destroyed)(Activity *, Window *);
  void (*input_created)(Activity *, void *);
  void (*input_destroyed)(Activity *, void *);
  void (*content_rect)(Activity *, const Rect *);
  void (*configuration)(Activity *);
  void (*low_memory)(Activity *);
} Callbacks;

struct Activity {
  Callbacks *callbacks;
  JavaVM *vm;
  JNIEnv *env;
  jobject clazz;
  char *internal, *external;
  int32_t sdk;
  void *instance, *asset_manager;
  char *obb;
};
_Static_assert(sizeof(Activity) == 80 && sizeof(Callbacks) == 128, "NDK NativeActivity LP64 ABI");

typedef struct {
  Activity activity;
  Callbacks callbacks;
  jobject assets;
  Window *window;
  NativeInput *input;
  int width, height;
} State;

static jclass bridge;
static jmethodID command;

static void throw_error(JNIEnv *env, const char *type, const char *detail) {
  if (!(*env)->ExceptionCheck(env)) (*env)->ThrowNew(env, (*env)->FindClass(env, type), detail);
}

static char *copy_path(JNIEnv *env, jstring path) {
  if (!path || (*env)->ExceptionCheck(env)) return NULL;
  const char *value = (*env)->GetStringUTFChars(env, path, NULL);
  if (!value) return NULL;
  char *copy = strdup(value);
  (*env)->ReleaseStringUTFChars(env, path, value);
  if (!copy) throw_error(env, "java/lang/OutOfMemoryError", "NativeActivity path");
  return copy;
}

static void free_state(JNIEnv *env, State *state) {
  (*env)->DeleteGlobalRef(env, state->activity.clazz);
  (*env)->DeleteGlobalRef(env, state->assets);
  free(state->activity.internal);
  free(state->activity.external);
  free(state->activity.obb);
  free(state);
}

JNIEXPORT jlong JNICALL Java_dev_apksim_ShadowSimNativeActivity_create(JNIEnv *env, jclass type, jlong module,
    jstring function, jobject real, jstring internal, jstring obb, jstring external, jint sdk, jobject assets, jbyteArray saved) {
  const char *name = (*env)->GetStringUTFChars(env, function, NULL);
  if (!name) return 0;
  void (*entry)(Activity *, void *, size_t) = elf_find((Module *)module, name);
  if (!entry) throw_error(env, "java/lang/UnsatisfiedLinkError", name);
  (*env)->ReleaseStringUTFChars(env, function, name);
  if (!entry) return 0;
  if (!bridge) {
    command = (*env)->GetStaticMethodID(env, type, "windowCommand", "(Landroid/app/NativeActivity;III)V");
    if (!command) return 0;
    bridge = (*env)->NewGlobalRef(env, type);
    if (!bridge) return 0;
  }
  State *state = calloc(1, sizeof *state);
  if (!state) {
    throw_error(env, "java/lang/OutOfMemoryError", "NativeActivity state");
    return 0;
  }
  Activity *activity = &state->activity;
  activity->callbacks = &state->callbacks;
  activity->env = env;
  activity->sdk = sdk;
  (*env)->GetJavaVM(env, &activity->vm);
  activity->internal = copy_path(env, internal);
  activity->external = copy_path(env, external);
  activity->obb = copy_path(env, obb);
  if (!(*env)->ExceptionCheck(env)) activity->clazz = (*env)->NewGlobalRef(env, real);
  if (!(*env)->ExceptionCheck(env)) state->assets = (*env)->NewGlobalRef(env, assets);
  if ((*env)->ExceptionCheck(env)) {
    free_state(env, state);
    return 0;
  }
  void *(*asset_manager)(JNIEnv *, jobject) = assets_lookup("AAssetManager_fromJava");
  activity->asset_manager = asset_manager(env, state->assets);
  if ((*env)->ExceptionCheck(env)) {
    free_state(env, state);
    return 0;
  }
  jsize size = saved ? (*env)->GetArrayLength(env, saved) : 0;
  jbyte *data = size ? (*env)->GetByteArrayElements(env, saved, NULL) : NULL;
  if (size && !data) {
    free_state(env, state);
    return 0;
  }
  entry(activity, data, (size_t)size);
  if (data) (*env)->ReleaseByteArrayElements(env, saved, data, JNI_ABORT);
  if ((*env)->ExceptionCheck(env)) {
    free_state(env, state);
    return 0;
  }
  return (jlong)state;
}

static void release_window(Window *window) {
  void (*release)(Window *) = nativewindow_lookup("ANativeWindow_release");
  release(window);
}

static void destroy_window(State *state) {
  Window *window = state->window;
  if (!window) return;
  state->window = NULL;
  if (state->callbacks.window_destroyed) state->callbacks.window_destroyed(&state->activity, window);
  release_window(window);
}

static void destroy_input(State *state) {
  NativeInput *input = state->input;
  if (!input) return;
  state->input = NULL;
  if (state->callbacks.input_destroyed) state->callbacks.input_destroyed(&state->activity, input);
  nativeinput_destroy(input);
}

JNIEXPORT void JNICALL Java_dev_apksim_ShadowSimNativeActivity_destroy(JNIEnv *env, jclass c, jlong handle) {
  State *state = (State *)handle;
  if (!state) return;
  destroy_window(state);
  destroy_input(state);
  if (state->callbacks.destroy) state->callbacks.destroy(&state->activity);
  free_state(env, state);
}

JNIEXPORT jboolean JNICALL Java_dev_apksim_ShadowSimNativeActivity_connectInput(JNIEnv *env, jclass c, jlong handle) {
  State *state = (State *)handle;
  if (!state || !state->callbacks.input_created) return JNI_FALSE;
  if (state->input) return JNI_TRUE;
  state->input = nativeinput_create();
  if (!state->input) {
    throw_error(env, "java/lang/IllegalStateException", "Could not create NativeActivity input queue");
    return JNI_FALSE;
  }
  state->callbacks.input_created(&state->activity, state->input);
  return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_dev_apksim_ShadowSimNativeActivity_disconnectInput(JNIEnv *env, jclass c, jlong handle) {
  State *state = (State *)handle;
  if (state) destroy_input(state);
}

JNIEXPORT jboolean JNICALL Java_dev_apksim_ShadowSimNativeActivity_motion(JNIEnv *env, jclass c, jlong handle,
    jint device, jint source, jint action, jint flags, jint buttons, jint meta, jint edges, jlong down, jlong time,
    jintArray pointers, jfloatArray coordinates) {
  State *state = (State *)handle;
  return state && state->input
    ? nativeinput_motion(env, state->input, device, source, action, flags, buttons, meta, edges, down, time,
                         pointers, coordinates) : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_dev_apksim_ShadowSimNativeActivity_lifecycle(JNIEnv *env, jclass c, jlong handle, jint event, jboolean focus) {
  State *state = (State *)handle;
  if (!state) return;
  Callbacks *callbacks = &state->callbacks;
  if (event == 6) {
    if (callbacks->focus) callbacks->focus(&state->activity, focus);
    return;
  }
  void (*events[])(Activity *) = {
    callbacks->start, callbacks->resume, callbacks->pause, callbacks->stop, callbacks->configuration, callbacks->low_memory,
  };
  if (event >= 0 && event < (int)(sizeof events / sizeof events[0]) && events[event]) events[event](&state->activity);
}

JNIEXPORT jbyteArray JNICALL Java_dev_apksim_ShadowSimNativeActivity_save(JNIEnv *env, jclass c, jlong handle) {
  State *state = (State *)handle;
  if (!state || !state->callbacks.save) return NULL;
  size_t size = 0;
  void *data = state->callbacks.save(&state->activity, &size);
  jbyteArray saved = data && size <= INT_MAX ? (*env)->NewByteArray(env, (jsize)size) : NULL;
  if (saved && size) (*env)->SetByteArrayRegion(env, saved, 0, (jsize)size, data);
  free(data);
  return saved;
}

JNIEXPORT void JNICALL Java_dev_apksim_ShadowSimNativeActivity_surface(JNIEnv *env, jclass c, jlong handle, jobject surface,
    jint event, jint width, jint height) {
  State *state = (State *)handle;
  if (!state) return;
  if (event == 3) {
    destroy_window(state);
    return;
  }
  Window *(*from_surface)(JNIEnv *, jobject) = nativewindow_lookup("ANativeWindow_fromSurface");
  Window *window = from_surface(env, surface);
  if (!window) return;
  if (!width || !height) {
    int (*get_width)(Window *) = nativewindow_lookup("ANativeWindow_getWidth");
    int (*get_height)(Window *) = nativewindow_lookup("ANativeWindow_getHeight");
    width = get_width(window);
    height = get_height(window);
  }
  Activity *activity = &state->activity;
  Callbacks *callbacks = &state->callbacks;
  if (state->window != window) {
    destroy_window(state);
    state->window = window;
    state->width = width;
    state->height = height;
    if (callbacks->window_created) callbacks->window_created(activity, window);
  } else {
    release_window(window);
    if (event == 1 && (state->width != width || state->height != height)) {
      state->width = width;
      state->height = height;
      if (callbacks->window_resized) callbacks->window_resized(activity, window);
    }
  }
  if (event == 2 && callbacks->window_redraw) callbacks->window_redraw(activity, window);
}

JNIEXPORT void JNICALL Java_dev_apksim_ShadowSimNativeActivity_contentRect(JNIEnv *env, jclass c, jlong handle,
    jint left, jint top, jint right, jint bottom) {
  State *state = (State *)handle;
  if (state && state->callbacks.content_rect)
    state->callbacks.content_rect(&state->activity, &(Rect){left, top, right, bottom});
}

static void window_command(Activity *activity, int what, int value, int remove) {
  JavaVM *vm = activity->vm;
  JNIEnv *env = NULL;
  int attached = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) == JNI_EDETACHED;
  if (attached && (*vm)->AttachCurrentThreadAsDaemon(vm, (void **)&env, NULL) != JNI_OK) return;
  if (!env) return;
  jvalue args[] = {{.l = activity->clazz}, {.i = what}, {.i = value}, {.i = remove}};
  (*env)->CallStaticVoidMethodA(env, bridge, command, args);
  if (attached) (*vm)->DetachCurrentThread(vm);
}

static void finish(Activity *a) { window_command(a, 0, 0, 0); }
static void set_format(Activity *a, int32_t format) { window_command(a, 1, format, 0); }
static void set_flags(Activity *a, uint32_t add, uint32_t remove) { window_command(a, 2, add, remove); }

void *nativeactivity_lookup(const char *name) {
  if (!strcmp(name, "ANativeActivity_finish")) return finish;
  if (!strcmp(name, "ANativeActivity_setWindowFormat")) return set_format;
  if (!strcmp(name, "ANativeActivity_setWindowFlags")) return set_flags;
  return nativeinput_lookup(name);
}

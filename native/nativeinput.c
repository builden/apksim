// A NativeActivity's unbatched motion events, delivered through the NDK's input queue and looper ABI.
#include "nativeinput.h"
#include "elfloader.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// shortcut: drop submissions at the queue limit, revisit if apps need batched motion delivery.
enum { MAX_POINTERS = 32, AXES = 64, VALUES = AXES + 2, INPUT_LIMIT = 256, EVENT_INPUT = 1, MOTION = 2 };

typedef struct InputEvent {
  struct InputEvent *next;
  int device, source, action, flags, buttons, meta, edges, count;
  int64_t down, time;
  jint pointers[2 * MAX_POINTERS];
  jfloat coordinates[];
} InputEvent;

struct NativeInput {
  pthread_mutex_t mutex;
  int read_fd, write_fd, count;
  void *looper;
  InputEvent *head, *tail, *in_flight;
};

NativeInput *nativeinput_create(void) {
  NativeInput *queue = calloc(1, sizeof *queue);
  if (!queue) return NULL;
  int fd[2];
  if (pipe(fd)) {
    free(queue);
    return NULL;
  }
  if (fcntl(fd[0], F_SETFL, O_NONBLOCK) || fcntl(fd[1], F_SETFL, O_NONBLOCK)
      || fcntl(fd[0], F_SETFD, FD_CLOEXEC) || fcntl(fd[1], F_SETFD, FD_CLOEXEC)
      || pthread_mutex_init(&queue->mutex, NULL)) {
    close(fd[0]);
    close(fd[1]);
    free(queue);
    return NULL;
  }
  queue->read_fd = fd[0];
  queue->write_fd = fd[1];
  return queue;
}

static void detach_locked(NativeInput *queue) {
  if (!queue->looper) return;
  int (*remove_fd)(void *, int) = alooper_lookup("ALooper_removeFd");
  void (*release)(void *) = alooper_lookup("ALooper_release");
  remove_fd(queue->looper, queue->read_fd);
  release(queue->looper);
  queue->looper = NULL;
}

static void detach(NativeInput *queue) {
  pthread_mutex_lock(&queue->mutex);
  detach_locked(queue);
  pthread_mutex_unlock(&queue->mutex);
}

static void attach(NativeInput *queue, void *looper, int ident, int (*callback)(int, int, void *), void *data) {
  int (*add_fd)(void *, int, int, int, int (*)(int, int, void *), void *) = alooper_lookup("ALooper_addFd");
  void (*acquire)(void *) = alooper_lookup("ALooper_acquire");
  pthread_mutex_lock(&queue->mutex);
  detach_locked(queue);
  if (add_fd(looper, queue->read_fd, ident, EVENT_INPUT, callback, data) >= 0) {
    acquire(looper);
    queue->looper = looper;
  }
  pthread_mutex_unlock(&queue->mutex);
}

static void free_events(InputEvent *event) {
  while (event) {
    InputEvent *next = event->next;
    free(event);
    event = next;
  }
}

void nativeinput_destroy(NativeInput *queue) {
  detach(queue);
  close(queue->read_fd);
  close(queue->write_fd);
  free_events(queue->head);
  free_events(queue->in_flight);
  pthread_mutex_destroy(&queue->mutex);
  free(queue);
}

// One byte makes the fd readable until the consumer takes the final pending event.
static int notify(int fd) {
  ssize_t n;
  do n = write(fd, "i", 1); while (n < 0 && errno == EINTR);
  return n == 1;
}

jboolean nativeinput_motion(JNIEnv *env, NativeInput *queue, jint device, jint source, jint action, jint flags,
    jint buttons, jint meta, jint edges, jlong down, jlong time, jintArray pointers, jfloatArray coordinates) {
  int pointers_length = (*env)->GetArrayLength(env, pointers);
  int count = pointers_length / 2;
  if (count <= 0 || count > MAX_POINTERS || pointers_length != 2 * count
      || (*env)->GetArrayLength(env, coordinates) != count * VALUES) return JNI_FALSE;
  InputEvent *event = malloc(sizeof *event + (size_t)count * VALUES * sizeof(jfloat));
  if (!event) return JNI_FALSE;
  *event = (InputEvent){.device = device, .source = source, .action = action, .flags = flags,
                        .buttons = buttons, .meta = meta, .edges = edges, .count = count, .down = down, .time = time};
  (*env)->GetIntArrayRegion(env, pointers, 0, pointers_length, event->pointers);
  (*env)->GetFloatArrayRegion(env, coordinates, 0, count * VALUES, event->coordinates);
  if ((*env)->ExceptionCheck(env)) {
    free(event);
    return JNI_FALSE;
  }
  pthread_mutex_lock(&queue->mutex);
  int queued = queue->count < INPUT_LIMIT && (queue->head || notify(queue->write_fd));
  if (queued) {
    if (queue->tail) queue->tail->next = event;
    else queue->head = event;
    queue->tail = event;
    queue->count++;
  }
  pthread_mutex_unlock(&queue->mutex);
  if (!queued) free(event);
  return queued ? JNI_TRUE : JNI_FALSE;
}

static int has_events(NativeInput *queue) {
  pthread_mutex_lock(&queue->mutex);
  int pending = queue->head != NULL;
  pthread_mutex_unlock(&queue->mutex);
  return pending;
}

static int get_event(NativeInput *queue, InputEvent **out) {
  pthread_mutex_lock(&queue->mutex);
  InputEvent *event = queue->head;
  if (event) {
    queue->head = event->next;
    if (!queue->head) {
      queue->tail = NULL;
      char byte;
      while (read(queue->read_fd, &byte, 1) < 0 && errno == EINTR) {}
    }
    event->next = queue->in_flight;
    queue->in_flight = event;
  }
  pthread_mutex_unlock(&queue->mutex);
  *out = event;
  return event ? 0 : -11;  // Android EAGAIN.
}

static int pre_dispatch(NativeInput *queue, InputEvent *event) {
  (void)queue;
  (void)event;
  return 0;  // The queue carries motion events, which do not pre-dispatch to the IME.
}

static void finish(NativeInput *queue, InputEvent *event, int handled) {
  (void)handled;
  pthread_mutex_lock(&queue->mutex);
  InputEvent **at = &queue->in_flight;
  while (*at && *at != event) at = &(*at)->next;
  if (*at) {
    *at = event->next;
    queue->count--;
    free(event);
  }
  pthread_mutex_unlock(&queue->mutex);
}

static int type(const InputEvent *event) { return MOTION; }
static int device(const InputEvent *event) { return event->device; }
static int source(const InputEvent *event) { return event->source; }
static int action(const InputEvent *event) { return event->action; }
static int flags(const InputEvent *event) { return event->flags; }
static int buttons(const InputEvent *event) { return event->buttons; }
static int meta(const InputEvent *event) { return event->meta; }
static int edges(const InputEvent *event) { return event->edges; }
static int64_t down(const InputEvent *event) { return event->down; }
static int64_t time_ns(const InputEvent *event) { return event->time; }
static size_t pointers(const InputEvent *event) { return (size_t)event->count; }
static size_t history(const InputEvent *event) { return 0; }
static int pointer_id(const InputEvent *event, size_t i) { return i < pointers(event) ? event->pointers[2 * i] : -1; }
static int tool_type(const InputEvent *event, size_t i) { return i < pointers(event) ? event->pointers[2 * i + 1] : 0; }
static float axis(const InputEvent *event, int axis, size_t i) {
  return i < pointers(event) && axis >= 0 && axis < AXES ? event->coordinates[i * VALUES + axis] : 0;
}
static float raw_x(const InputEvent *event, size_t i) { return i < pointers(event) ? event->coordinates[i * VALUES + AXES] : 0; }
static float raw_y(const InputEvent *event, size_t i) { return i < pointers(event) ? event->coordinates[i * VALUES + AXES + 1] : 0; }
static float x(const InputEvent *event, size_t i) { return axis(event, 0, i); }
static float y(const InputEvent *event, size_t i) { return axis(event, 1, i); }
static float pressure(const InputEvent *event, size_t i) { return axis(event, 2, i); }
static float size(const InputEvent *event, size_t i) { return axis(event, 3, i); }
static float touch_major(const InputEvent *event, size_t i) { return axis(event, 4, i); }
static float touch_minor(const InputEvent *event, size_t i) { return axis(event, 5, i); }
static float tool_major(const InputEvent *event, size_t i) { return axis(event, 6, i); }
static float tool_minor(const InputEvent *event, size_t i) { return axis(event, 7, i); }
static float orientation(const InputEvent *event, size_t i) { return axis(event, 8, i); }

void *nativeinput_lookup(const char *name) {
  static const struct { const char *name; void *fn; } table[] = {
    {"AInputQueue_attachLooper", attach}, {"AInputQueue_detachLooper", detach},
    {"AInputQueue_hasEvents", has_events}, {"AInputQueue_getEvent", get_event},
    {"AInputQueue_preDispatchEvent", pre_dispatch}, {"AInputQueue_finishEvent", finish},
    {"AInputEvent_getType", type}, {"AInputEvent_getDeviceId", device}, {"AInputEvent_getSource", source},
    {"AMotionEvent_getAction", action}, {"AMotionEvent_getFlags", flags}, {"AMotionEvent_getButtonState", buttons},
    {"AMotionEvent_getMetaState", meta}, {"AMotionEvent_getEdgeFlags", edges},
    {"AMotionEvent_getDownTime", down}, {"AMotionEvent_getEventTime", time_ns}, {"AMotionEvent_getHistorySize", history},
    {"AMotionEvent_getPointerCount", pointers}, {"AMotionEvent_getPointerId", pointer_id}, {"AMotionEvent_getToolType", tool_type},
    {"AMotionEvent_getX", x}, {"AMotionEvent_getY", y}, {"AMotionEvent_getRawX", raw_x}, {"AMotionEvent_getRawY", raw_y},
    {"AMotionEvent_getPressure", pressure}, {"AMotionEvent_getSize", size}, {"AMotionEvent_getAxisValue", axis},
    {"AMotionEvent_getTouchMajor", touch_major}, {"AMotionEvent_getTouchMinor", touch_minor},
    {"AMotionEvent_getToolMajor", tool_major}, {"AMotionEvent_getToolMinor", tool_minor},
    {"AMotionEvent_getOrientation", orientation},
  };
  for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) if (!strcmp(table[i].name, name)) return table[i].fn;
  return NULL;
}

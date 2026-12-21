#include <errno.h>
#include <time.h>

// A native initializer that outlasts both startup watchdogs without using CPU.
__attribute__((constructor)) static void stall(void) {
  struct timespec remaining = {.tv_sec = 120};
  while (nanosleep(&remaining, &remaining) == -1 && errno == EINTR) {}
}

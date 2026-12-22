#include <jni.h>

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
  (void)vm;
  (void)reserved;
  static int calls;
  return calls++ ? JNI_VERSION_1_6 : ONLOAD_VERSION;
}

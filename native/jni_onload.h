#pragma once
#include <jni.h>

#include "elfloader.h"

// ElfLoader serializes Java loads. A recursive load from JNI_OnLoad can succeed while its outer load is in progress.
static inline int jni_onload(JNIEnv *env, JavaVM *vm, Module *module, jobject *active_loader, jobject loader) {
  if (!module->jni_onload_done) {
    module->jni_onload_done = 1;
    module->jni_onload_version = JNI_VERSION_1_6;
    jint (JNICALL *onload)(JavaVM *, void *) = elf_find_in_group(module, "JNI_OnLoad");
    if (onload) {
      jobject outer = *active_loader;
      *active_loader = loader;
      startup_trace("jni-onload", "begin", module, (const void *)onload, NULL, 0);
      jint version = onload(vm, NULL);
      startup_trace("jni-onload", "end", module, (const void *)onload, NULL, version);
      *active_loader = outer;
      module->jni_onload_version = version;
    }
  }
  jint version = module->jni_onload_version;
  if (version == JNI_VERSION_1_2 || version == JNI_VERSION_1_4 || version == JNI_VERSION_1_6) return 1;
  if (!(*env)->ExceptionCheck(env)) {
    char error[192];
    snprintf(error, sizeof error, "JNI_OnLoad returned 0x%08x in %s", (unsigned)version, module->name);
    jclass type = (*env)->FindClass(env, "java/lang/UnsatisfiedLinkError");
    if (type) (*env)->ThrowNew(env, type, error);
  }
  return 0;
}

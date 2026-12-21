#pragma once

#include <jni.h>

typedef struct NativeInput NativeInput;

NativeInput *nativeinput_create(void);
void nativeinput_destroy(NativeInput *queue);
jboolean nativeinput_motion(JNIEnv *env, NativeInput *queue, jint device, jint source, jint action, jint flags,
    jint buttons, jint meta, jint edges, jlong down, jlong time, jintArray pointers, jfloatArray coordinates);
void *nativeinput_lookup(const char *name);

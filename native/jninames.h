// ClassLoader.loadClass called by native code with a class name as JNI spells it ("a/b/C", "[I"). ART's loaders take it,
// the JDK's refuse it, so a call of theirs by either CallObjectMethod or CallNonvirtualObjectMethod, in all three forms,
// goes to dev.apksim.JniNames. Both JNI bridges (jnibridge.c, linux/jnibridge_linux.c) include this file.
#pragma once
#include <jni.h>
#include <string.h>

static struct jni_names_state {
  jclass cls, elf_loader;
  jmethodID find_class, dex_find_class, find_slashed;
  jmethodID load, load_protected, load_inherited;  // JniNames'
  // The calls they stand for: ClassLoader.loadClass(String) and (String, boolean), and the second as the class path's
  // loader (what SomeClass.class.getClassLoader() answers) overrides it, whose id native code gets from its class.
  jmethodID public_id, protected_id, app_protected_id;
} jni_names;

// False, and nothing is redirected, if any of it is missing.
static int jni_names_init(JNIEnv *env, jclass elf_loader) {
  const char *load = "(Ljava/lang/String;)Ljava/lang/Class;", *resolve = "(Ljava/lang/String;Z)Ljava/lang/Class;";
  const char *by_name = "(Ljava/lang/ClassLoader;Ljava/lang/String;)Ljava/lang/Class;";
  const char *by_name_resolve = "(Ljava/lang/ClassLoader;Ljava/lang/String;Z)Ljava/lang/Class;";
  jclass names = (*env)->FindClass(env, "dev/apksim/JniNames"), loader = (*env)->FindClass(env, "java/lang/ClassLoader");
  jclass dex = (*env)->FindClass(env, "dalvik/system/BaseDexClassLoader");
  if (!names || !loader || !dex) return 0;
  jmethodID system = (*env)->GetStaticMethodID(env, loader, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
  jobject app = system ? (*env)->CallStaticObjectMethodA(env, loader, system, NULL) : NULL;
  if (!app) return 0;
  struct jni_names_state s = {0};
  if (!(s.load = (*env)->GetStaticMethodID(env, names, "load", by_name)) ||
      !(s.load_protected = (*env)->GetStaticMethodID(env, names, "loadProtected", by_name_resolve)) ||
      !(s.load_inherited = (*env)->GetStaticMethodID(env, names, "loadInherited", by_name_resolve)) ||
      !(s.public_id = (*env)->GetMethodID(env, loader, "loadClass", load)) ||
      !(s.protected_id = (*env)->GetMethodID(env, loader, "loadClass", resolve)) ||
      !(s.app_protected_id = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, app), "loadClass", resolve)) ||
      !(s.find_class = (*env)->GetMethodID(env, loader, "findClass", load)) ||
      !(s.dex_find_class = (*env)->GetMethodID(env, dex, "findClass", load)) ||
      !(s.find_slashed = (*env)->GetStaticMethodID(env, elf_loader, "findSlashedFromNative", by_name)) ||
      !(s.elf_loader = (*env)->NewGlobalRef(env, elf_loader)) ||
      !(s.cls = (*env)->NewGlobalRef(env, names))) return 0;
  jni_names = s;
  return 1;
}

// Whether m takes the second argument, resolve.
static int jni_names_resolves(jmethodID m) { return m == jni_names.protected_id || m == jni_names.app_protected_id; }

static int jni_names_loads(jmethodID m) {
  return m && (m == jni_names.public_id || jni_names_resolves(m) || m == jni_names.find_class || m == jni_names.dex_find_class);
}

// As JniNames.is.
static int jni_names_is(JNIEnv *env, jstring name) {
  const char *s = name ? (*env)->GetStringUTFChars(env, name, NULL) : NULL;
  if (!s) return 0;
  int is = s[0] == '[' || strchr(s, '/') != NULL;
  (*env)->ReleaseStringUTFChars(env, name, s);
  return is;
}

// Whether the call m of loader, one of jni_names_loads, is JniNames': then *found is what it answers (or it threw). For
// any other name the caller makes its own. The arguments are the call's: args[1] is read only if m takes a second one.
static int jni_names_load(JNIEnv *env, jobject loader, jmethodID m, int nonvirtual, const jvalue *args, jobject *found) {
  jobject name = args[0].l;
  if (m == jni_names.find_class || m == jni_names.dex_find_class) {
    if (nonvirtual) return 0;
    jvalue call[] = {{.l = loader}, {.l = name}};
    *found = (*env)->CallStaticObjectMethodA(env, jni_names.elf_loader, jni_names.find_slashed, call);
    return *found || (*env)->ExceptionCheck(env);
  }
  jmethodID by;
  if (m == jni_names.public_id && !nonvirtual) {
    by = jni_names.load;  // takes any name
  } else if (!jni_names_is(env, name)) {
    return 0;
  } else {
    // ClassLoader's own (String, boolean) method is what super.loadClass is to a loader; its (String) one calls that.
    by = nonvirtual && m == jni_names.protected_id ? jni_names.load_inherited : jni_names.load_protected;
  }
  jvalue ours[] = {{.l = loader}, {.l = name}, {.z = jni_names_resolves(m) ? args[1].z : JNI_FALSE}};
  *found = (*env)->CallStaticObjectMethodA(env, jni_names.cls, by, ours);
  return 1;
}

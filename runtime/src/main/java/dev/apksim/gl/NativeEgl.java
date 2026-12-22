package dev.apksim.gl;

import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import dev.apksim.video.NativeWindows;
import java.lang.foreign.Arena;
import java.lang.foreign.FunctionDescriptor;
import java.lang.foreign.Linker;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.ValueLayout;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.util.Arrays;
import java.util.concurrent.ConcurrentHashMap;

import static dev.apksim.gl.ShadowSimEGL14.handle;
import static dev.apksim.gl.ShadowSimEGL14.ptr;

/** Native EGL uses the same contexts, window pbuffers and serialized GLES calls as the Java bindings. */
final class NativeEgl {
  private static final ThreadLocal<Integer> EGL_ERROR = new ThreadLocal<>();

  private static final class Upcalls {
    static final Linker LINKER = Linker.nativeLinker();
    static final ConcurrentHashMap<String, MemorySegment> ENTRIES = new ConcurrentHashMap<>();
    static final MethodHandle CALL;
    static final MethodHandle FAILURE;

    static {
      try {
        MethodHandles.Lookup lookup = MethodHandles.lookup();
        CALL = lookup.findStatic(NativeEgl.class, "call",
            MethodType.methodType(Object.class, String.class, String.class, Object[].class));
        FAILURE = lookup.findStatic(NativeEgl.class, "failure",
            MethodType.methodType(Object.class, String.class, char.class, Throwable.class));
      } catch (ReflectiveOperationException e) {
        throw new ExceptionInInitializerError(e);
      }
    }
  }

  private NativeEgl() {}

  /** Only the signatures supplied by the native import table can reach this method. */
  static long resolve(String name, String signature) {
    if (!Gl.has(name)) return 0;
    return Upcalls.ENTRIES.computeIfAbsent(name, key -> {
      FunctionDescriptor descriptor = Gl.descriptor(signature);
      MethodType type = descriptor.toMethodType();
      MethodHandle call = MethodHandles.insertArguments(Upcalls.CALL, 0, key, signature)
          .asCollector(Object[].class, type.parameterCount()).asType(type);
      MethodHandle failure = MethodHandles.insertArguments(Upcalls.FAILURE, 0, key, signature.charAt(0))
          .asType(MethodType.methodType(type.returnType(), Throwable.class));
      return Upcalls.LINKER.upcallStub(MethodHandles.catchException(call, Throwable.class, failure), descriptor, Arena.global());
    }).address();
  }

  private static Object failure(String name, char kind, Throwable error) {
    System.err.println("[apksim] " + name + ": " + error);
    if (name.startsWith("egl")) EGL_ERROR.set(EGL14.EGL_BAD_ACCESS);
    return switch (kind) {
      case 'P' -> MemorySegment.NULL;
      case 'F' -> 0f;
      case 'B' -> (byte) 0;
      case 'J' -> 0L;
      case 'I' -> 0;
      default -> null;
    };
  }

  private static Object call(String name, String signature, Object[] args) {
    return switch (name) {
      case "eglGetDisplay" -> {
        if (((MemorySegment) args[0]).address() != 0) {
          EGL_ERROR.set(EGL14.EGL_BAD_PARAMETER);
          yield MemorySegment.NULL;
        }
        yield ptr(ShadowSimEGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY));
      }
      case "eglGetError" -> {
        Integer error = EGL_ERROR.get();
        EGL_ERROR.remove();
        yield error != null ? error : Gl.call(name, signature, args);
      }
      case "eglChooseConfig" -> chooseConfig(args);
      case "eglGetConfigAttrib" -> configAttribute(args);
      case "eglCreateWindowSurface" -> createWindow(args);
      case "eglMakeCurrent" -> integer(ShadowSimEGL14.eglMakeCurrent(display(args[0]), surface(args[1]), surface(args[2]),
          handle(EGLContext.class, ((MemorySegment) args[3]).address())));
      case "eglSwapBuffers" -> integer(ShadowSimEGL14.eglSwapBuffers(display(args[0]), surface(args[1])));
      case "eglDestroySurface" -> integer(ShadowSimEGL14.eglDestroySurface(display(args[0]), surface(args[1])));
      case "eglTerminate" -> integer(ShadowSimEGL14.eglTerminate(display(args[0])));
      case "eglReleaseThread" -> integer(ShadowSimEGL14.eglReleaseThread());
      default -> Gl.call(name, signature, args);
    };
  }

  private static int integer(boolean result) { return result ? EGL14.EGL_TRUE : EGL14.EGL_FALSE; }

  private static EGLDisplay display(Object arg) { return handle(EGLDisplay.class, ((MemorySegment) arg).address()); }

  private static EGLSurface surface(Object arg) { return handle(EGLSurface.class, ((MemorySegment) arg).address()); }

  private static int chooseConfig(Object[] args) {
    MemorySegment attrs = (MemorySegment) args[1];
    int[] attributes = null;
    if (attrs.address() != 0) {
      attributes = attributes(attrs);
      if (attributes == null) {
        EGL_ERROR.set(EGL14.EGL_BAD_ATTRIBUTE);
        return EGL14.EGL_FALSE;
      }
    }
    try (Arena arena = Arena.ofConfined()) {
      args[1] = arena.allocateFrom(ValueLayout.JAVA_INT, ShadowSimEGL14.pbufferConfig(attributes, 0));
      return (int) Gl.call("eglChooseConfig", "IPPPIP", args);
    }
  }

  private static int[] attributes(MemorySegment pointer) {
    int[] values = new int[257];
    MemorySegment source = pointer.reinterpret((long) values.length * Integer.BYTES);
    for (int i = 0; i < values.length; i += 2) {
      values[i] = source.getAtIndex(ValueLayout.JAVA_INT, i);
      if (values[i] == EGL14.EGL_NONE) return Arrays.copyOf(values, i + 1);
      if (i + 1 < values.length) values[i + 1] = source.getAtIndex(ValueLayout.JAVA_INT, i + 1);
    }
    return null;
  }

  private static int configAttribute(Object[] args) {
    int result = (int) Gl.call("eglGetConfigAttrib", "IPPIP", args);
    if (result != EGL14.EGL_FALSE && (int) args[2] == EGL14.EGL_SURFACE_TYPE) {
      MemorySegment value = ((MemorySegment) args[3]).reinterpret(Integer.BYTES);
      int type = value.get(ValueLayout.JAVA_INT, 0);
      if ((type & EGL14.EGL_PBUFFER_BIT) != 0) value.set(ValueLayout.JAVA_INT, 0, type | EGL14.EGL_WINDOW_BIT);
    }
    return result;
  }

  private static MemorySegment createWindow(Object[] args) {
    NativeWindows.EglTarget target = NativeWindows.eglTarget(((MemorySegment) args[2]).address());
    if (target == null) {
      EGL_ERROR.set(EGL14.EGL_BAD_NATIVE_WINDOW);
      return MemorySegment.NULL;
    }
    MemorySegment attrs = (MemorySegment) args[3];
    int[] attributes = attrs.address() == 0 ? null : attributes(attrs);
    if (attrs.address() != 0 && attributes == null) {
      EGL_ERROR.set(EGL14.EGL_BAD_ATTRIBUTE);
      return MemorySegment.NULL;
    }
    return ptr(ShadowSimEGL14.createWindowSurface(display(args[0]),
        handle(EGLConfig.class, ((MemorySegment) args[1]).address()), target.attachment(), target.width(), target.height(),
        true, attributes, 0));
  }
}

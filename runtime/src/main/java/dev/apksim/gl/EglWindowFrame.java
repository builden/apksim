package dev.apksim.gl;

import android.graphics.Bitmap;
import android.graphics.SurfaceTexture;
import android.opengl.EGL14;
import android.opengl.GLES30;
import dev.apksim.video.VideoSurfaces;
import java.lang.foreign.Arena;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.ValueLayout;

/** Copies the default framebuffer of an EGL window pbuffer into the view showing it. */
record EglWindowFrame(SurfaceTexture texture, int width, int height) {
  Bitmap read(MemorySegment display, MemorySegment surface) {
    if (VideoSurfaces.viewOf(texture) == null
        || !display.equals(Gl.call("eglGetCurrentDisplay", "P"))
        || !surface.equals(Gl.call("eglGetCurrentSurface", "PI", EGL14.EGL_DRAW))) return null;

    MemorySegment context = (MemorySegment) Gl.call("eglGetCurrentContext", "P");
    MemorySegment read = (MemorySegment) Gl.call("eglGetCurrentSurface", "PI", EGL14.EGL_READ);
    boolean separateRead = !read.equals(surface);
    try (Arena arena = Arena.ofConfined()) {
      MemorySegment value = arena.allocate(ValueLayout.JAVA_INT);
      if ((int) Gl.call("eglQueryContext", "IPPIP", display, context, EGL14.EGL_CONTEXT_CLIENT_VERSION, value) == 0) return null;
      int version = value.get(ValueLayout.JAVA_INT, 0);
      if (version < 2) return null;
      if (separateRead && (int) Gl.call("eglMakeCurrent", "IPPPP", display, surface, surface, context) == 0) return null;
      try {
        return readPixels(arena, value, version >= 3);
      } finally {
        if (separateRead) Gl.call("eglMakeCurrent", "IPPPP", display, surface, read, context);
      }
    }
  }

  private Bitmap readPixels(Arena arena, MemorySegment value, boolean es3) {
    int framebufferTarget = es3 ? GLES30.GL_READ_FRAMEBUFFER : GLES30.GL_FRAMEBUFFER;
    int framebuffer = integer(value, es3 ? GLES30.GL_READ_FRAMEBUFFER_BINDING : GLES30.GL_FRAMEBUFFER_BINDING);
    int alignment = integer(value, GLES30.GL_PACK_ALIGNMENT);
    int rowLength = es3 ? integer(value, GLES30.GL_PACK_ROW_LENGTH) : 0;
    int skipRows = es3 ? integer(value, GLES30.GL_PACK_SKIP_ROWS) : 0;
    int skipPixels = es3 ? integer(value, GLES30.GL_PACK_SKIP_PIXELS) : 0;
    int buffer = es3 ? integer(value, GLES30.GL_PIXEL_PACK_BUFFER_BINDING) : 0;
    MemorySegment pixels = arena.allocate((long) width * height * Integer.BYTES, Integer.BYTES);

    Gl.call("glBindFramebuffer", "VII", framebufferTarget, 0);
    int readBuffer = es3 ? integer(value, GLES30.GL_READ_BUFFER) : 0;
    try {
      pixelStore(GLES30.GL_PACK_ALIGNMENT, 4);
      if (es3) {
        Gl.call("glBindBuffer", "VII", GLES30.GL_PIXEL_PACK_BUFFER, 0);
        Gl.call("glReadBuffer", "VI", GLES30.GL_BACK);
        pixelStore(GLES30.GL_PACK_ROW_LENGTH, 0);
        pixelStore(GLES30.GL_PACK_SKIP_ROWS, 0);
        pixelStore(GLES30.GL_PACK_SKIP_PIXELS, 0);
      }
      Gl.call("glReadPixels", "VIIIIIIP", 0, 0, width, height, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, pixels);
    } finally {
      if (es3) {
        pixelStore(GLES30.GL_PACK_SKIP_PIXELS, skipPixels);
        pixelStore(GLES30.GL_PACK_SKIP_ROWS, skipRows);
        pixelStore(GLES30.GL_PACK_ROW_LENGTH, rowLength);
        Gl.call("glReadBuffer", "VI", readBuffer);
        Gl.call("glBindBuffer", "VII", GLES30.GL_PIXEL_PACK_BUFFER, buffer);
      }
      pixelStore(GLES30.GL_PACK_ALIGNMENT, alignment);
      Gl.call("glBindFramebuffer", "VII", framebufferTarget, framebuffer);
    }

    return VideoSurfaces.rgbaBitmap(pixels, width, height, true, false);
  }

  private static int integer(MemorySegment value, int name) {
    Gl.call("glGetIntegerv", "VIP", name, value);
    return value.get(ValueLayout.JAVA_INT, 0);
  }

  private static void pixelStore(int name, int value) {
    Gl.call("glPixelStorei", "VII", name, value);
  }
}

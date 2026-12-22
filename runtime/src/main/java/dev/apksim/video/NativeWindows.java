package dev.apksim.video;

import android.graphics.Bitmap;
import android.graphics.SurfaceTexture;
import android.view.Surface;
import android.view.SurfaceView;
import java.lang.foreign.Arena;
import java.lang.foreign.MemorySegment;
import java.nio.ByteOrder;
import java.nio.ShortBuffer;
import java.util.HashMap;
import java.util.Map;

/** Window ownership and software buffers for the NDK bridge in native/nativewindow.c. */
public final class NativeWindows {
  private static final int RGBA_8888 = 1, RGBX_8888 = 2, RGB_565 = 4;
  // Android errno values.
  private static final int NO_MEMORY = -12, BUSY = -16, NO_DEVICE = -19, INVALID = -22;
  private static final long MAX_BUFFER_BYTES = 64L << 20;

  private record Geometry(int width, int height, int format) {
    long bytes() { return (long) width * height * (format == RGB_565 ? 2 : 4); }
  }

  private static final class Window {
    final SurfaceTexture texture;
    final VideoSurfaces.Entry entry;
    int references = 1;
    int width, height, format;
    Arena arena;
    MemorySegment pixels;
    Geometry locked;

    Window(SurfaceTexture texture, VideoSurfaces.Entry entry) {
      this.texture = texture;
      this.entry = entry;
    }

    boolean attached() { return VideoSurfaces.entry(texture) == entry; }

    Geometry geometry() {
      int pixelFormat = format != 0 ? format : entry.view instanceof SurfaceView ? RGBX_8888 : RGBA_8888;
      if (width > 0) return new Geometry(width, height, pixelFormat);
      int[] size = VideoSurfaces.bufferSize(texture);
      return size != null ? new Geometry(size[0], size[1], pixelFormat)
          : new Geometry(entry.view.getWidth(), entry.view.getHeight(), pixelFormat);
    }

    void closeBuffer() {
      if (arena != null) arena.close();
      arena = null;
      pixels = null;
    }
  }

  private static final Map<Long, Window> WINDOWS = new HashMap<>();
  private static long nextWindow;

  private NativeWindows() {}

  static synchronized long fromSurface(Surface surface) {
    if (surface == null || !surface.isValid()) return 0;
    SurfaceTexture texture = VideoSurfaces.textureOf(surface);
    VideoSurfaces.Entry entry = VideoSurfaces.entry(texture);
    if (entry == null) return 0;
    for (var pair : WINDOWS.entrySet()) {
      Window window = pair.getValue();
      if (window.entry == entry && window.references > 0) {
        window.references++;
        return pair.getKey();
      }
    }
    long handle = ++nextWindow;
    WINDOWS.put(handle, new Window(texture, entry));
    return handle;
  }

  static synchronized void acquire(long handle) {
    Window window = WINDOWS.get(handle);
    if (window != null && window.references > 0) window.references++;
  }

  static synchronized void release(long handle) {
    Window window = WINDOWS.get(handle);
    if (window == null || window.references <= 0) return;
    if (--window.references == 0 && window.locked == null) close(handle, window);
  }

  private static void close(long handle, Window window) {
    WINDOWS.remove(handle);
    window.closeBuffer();
  }

  private static Window attached(long handle) {
    Window window = WINDOWS.get(handle);
    return window != null && window.references > 0 && window.attached() ? window : null;
  }

  /** An EGL surface keeps the attachment after the app releases its original native window reference. */
  public record EglTarget(VideoSurfaces.Attachment attachment, int width, int height) {}

  public static synchronized EglTarget eglTarget(long handle) {
    Window window = attached(handle);
    if (window == null) return null;
    Geometry geometry = window.geometry();
    VideoSurfaces.Attachment attachment = VideoSurfaces.attachment(window.texture);
    return attachment != null && window.attached() && geometry.width > 0 && geometry.height > 0
        ? new EglTarget(attachment, geometry.width, geometry.height) : null;
  }

  static synchronized int width(long handle) {
    Window window = attached(handle);
    return window == null ? NO_DEVICE : window.geometry().width;
  }

  static synchronized int height(long handle) {
    Window window = attached(handle);
    return window == null ? NO_DEVICE : window.geometry().height;
  }

  static synchronized int format(long handle) {
    Window window = attached(handle);
    return window == null ? NO_DEVICE : window.geometry().format;
  }

  static synchronized int setBuffersGeometry(long handle, int width, int height, int format) {
    Window window = attached(handle);
    if (window == null) return NO_DEVICE;
    if (window.locked != null) return BUSY;
    if (width < 0 || height < 0 || (width == 0) != (height == 0)
        || format != 0 && format != RGBA_8888 && format != RGBX_8888 && format != RGB_565) return INVALID;
    Geometry geometry = new Geometry(width, height, format);
    if (width > 16384 || height > 16384 || geometry.bytes() > MAX_BUFFER_BYTES) return INVALID;
    window.width = width;
    window.height = height;
    window.format = format;
    return 0;
  }

  /** Returns the native buffer address or an Android errno. The lock keeps memory alive until the caller posts it. */
  static synchronized long lock(long handle, int[] out) {
    Window window = attached(handle);
    if (window == null) return NO_DEVICE;
    if (window.locked != null) return BUSY;
    Geometry geometry = window.geometry();
    if (geometry.width <= 0 || geometry.width > 16384 || geometry.height <= 0 || geometry.height > 16384) return INVALID;
    long bytes = geometry.bytes();
    if (bytes > MAX_BUFFER_BYTES) return INVALID;
    if (window.pixels == null || window.pixels.byteSize() != bytes) {
      window.closeBuffer();
      Arena arena = Arena.ofShared();
      try {
        window.pixels = arena.allocate(bytes, 4);
        window.arena = arena;
      } catch (OutOfMemoryError exhausted) {
        arena.close();
        return NO_MEMORY;
      }
    }
    out[0] = geometry.width;
    out[1] = geometry.height;
    out[2] = geometry.format;
    window.locked = geometry;
    return window.pixels.address();
  }

  static synchronized int unlockAndPost(long handle) {
    Window window = WINDOWS.get(handle);
    if (window == null || window.locked == null) return INVALID;
    try {
      if (window.references == 0 || !window.attached()) return NO_DEVICE;
      Geometry geometry = window.locked;
      Bitmap picture = geometry.format == RGB_565 ? rgb565(window.pixels, geometry)
          : VideoSurfaces.rgbaBitmap(window.pixels, geometry.width, geometry.height, false, geometry.format == RGBX_8888);
      if (VideoSurfaces.publish(window.texture, window.entry, picture)) {
        dev.apksim.StartupTrace.surfaceSubmitted("software");
        return 0;
      }
      picture.recycle();
      return NO_DEVICE;
    } catch (OutOfMemoryError exhausted) {
      return NO_MEMORY;
    } finally {
      window.locked = null;
      if (window.references == 0) close(handle, window);
    }
  }

  private static Bitmap rgb565(MemorySegment pixels, Geometry geometry) {
    ShortBuffer rgb = pixels.asByteBuffer().order(ByteOrder.LITTLE_ENDIAN).asShortBuffer();
    int[] argb = new int[geometry.width * geometry.height];
    for (int i = 0; i < argb.length; i++) {
      int p = rgb.get() & 0xffff;
      int r = (p >>> 11) * 255 / 31, g = ((p >>> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31;
      argb[i] = 0xff000000 | (r << 16) | (g << 8) | b;
    }
    return Bitmap.createBitmap(argb, geometry.width, geometry.height, Bitmap.Config.ARGB_8888);
  }
}

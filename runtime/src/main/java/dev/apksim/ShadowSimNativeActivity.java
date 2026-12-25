package dev.apksim;

import android.app.NativeActivity;
import android.content.res.AssetManager;
import android.os.MessageQueue;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceView;
import android.view.ViewGroup;
import java.nio.file.Path;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.annotation.RealObject;

/** Uses the normal NativeActivity lifecycle with an APKSim-backed surface for the taken window. */
@Implements(NativeActivity.class)
public class ShadowSimNativeActivity extends TestActivities.ShadowSimActivity {
  private static final int START = 0, RESUME = 1, PAUSE = 2, STOP = 3, CONFIGURATION = 4, LOW_MEMORY = 5, FOCUS = 6;
  private static final int CREATED = 0, CHANGED = 1, REDRAW = 2, DESTROYED = 3;
  private static final int MOTION_AXES = 64;

  @RealObject private NativeActivity real;
  private String loadError;
  private SurfaceView windowView;
  private boolean inputConnected;

  @Implementation
  protected long loadNativeCode(String path, String function, MessageQueue queue, String internal, String obb,
                                String external, int sdk, AssetManager assets, byte[] state, ClassLoader loader,
                                String libraryPath) {
    loadError = null;
    ClassLoader caller = real.getClass().getClassLoader();
    String previous = Watchdog.beginNativeLoad(Path.of(path));
    try {
      long module = ElfLoader.loadFile(path, caller == ElfLoader.class.getClassLoader() ? null : loader, false);
      return create(module, function, real, internal, obb, external, sdk, assets, state);
    } catch (UnsatisfiedLinkError error) {
      loadError = error.getMessage() != null ? error.getMessage() : error.toString();
      return 0;
    } finally {
      Watchdog.endNativeLoad(previous);
    }
  }

  @Implementation
  protected String getDlError() {
    String error = loadError;
    loadError = null;
    return error;
  }

  @Implementation
  protected void unloadNativeCode(long h) {
    inputConnected = false;
    if (windowView != null) windowView.setOnTouchListener(null);
    destroy(h);
  }
  @Implementation protected void onStartNative(long h) { lifecycle(h, START, false); }
  @Implementation
  protected void onResumeNative(long h) {
    // Install the backing layer after subclasses set their content, before the first layout.
    ViewGroup content = real.findViewById(android.R.id.content);
    if (windowView == null) {
      windowView = new SurfaceView(real);
      windowView.getHolder().addCallback(real);
      // Touches that reach the surface have passed through Android's normal view dispatch.
      windowView.setOnTouchListener((view, event) -> inputConnected && dispatchMotion(h, event));
    }
    if (windowView.getParent() != content) {
      if (windowView.getParent() instanceof ViewGroup old) old.removeView(windowView);
      content.addView(windowView, 0, new ViewGroup.LayoutParams(-1, -1));
    }
    lifecycle(h, RESUME, false);
  }

  private static boolean dispatchMotion(long handle, MotionEvent event) {
    int count = event.getPointerCount();
    int[] pointers = new int[count * 2];
    float[] coordinates = new float[count * (MOTION_AXES + 2)];
    MotionEvent.PointerCoords axes = new MotionEvent.PointerCoords();
    for (int i = 0; i < count; i++) {
      pointers[2 * i] = event.getPointerId(i);
      pointers[2 * i + 1] = event.getToolType(i);
      int offset = i * (MOTION_AXES + 2);
      event.getPointerCoords(i, axes);
      for (int axis = 0; axis < MOTION_AXES; axis++) coordinates[offset + axis] = axes.getAxisValue(axis);
      coordinates[offset + MOTION_AXES] = event.getRawX(i);
      coordinates[offset + MOTION_AXES + 1] = event.getRawY(i);
    }
    return motion(handle, event.getDeviceId(), event.getSource(), event.getAction(), event.getFlags(),
                  event.getButtonState(), event.getMetaState(), event.getEdgeFlags(),
                  event.getDownTimeNanos(), event.getEventTimeNanos(), pointers, coordinates);
  }
  @Implementation protected void onPauseNative(long h) { lifecycle(h, PAUSE, false); }
  @Implementation protected void onStopNative(long h) { lifecycle(h, STOP, false); }
  @Implementation protected void onConfigurationChangedNative(long h) { lifecycle(h, CONFIGURATION, false); }
  @Implementation protected void onLowMemoryNative(long h) { lifecycle(h, LOW_MEMORY, false); }
  @Implementation protected void onWindowFocusChangedNative(long h, boolean focus) { lifecycle(h, FOCUS, focus); }
  @Implementation protected byte[] onSaveInstanceStateNative(long h) { return save(h); }
  @Implementation protected void onInputQueueCreatedNative(long h, long frameworkQueue) {
    inputConnected = connectInput(h);
  }
  @Implementation protected void onInputQueueDestroyedNative(long h, long frameworkQueue) {
    inputConnected = false;
    disconnectInput(h);
  }
  @Implementation protected void onSurfaceCreatedNative(long h, Surface s) { surface(h, s, CREATED, 0, 0); }
  @Implementation protected void onSurfaceChangedNative(long h, Surface s, int format, int width, int height) {
    surface(h, s, CHANGED, width, height);
  }
  @Implementation protected void onSurfaceRedrawNeededNative(long h, Surface s) { surface(h, s, REDRAW, 0, 0); }
  @Implementation protected void onSurfaceDestroyedNative(long h) { surface(h, null, DESTROYED, 0, 0); }
  @Implementation protected void onContentRectChangedNative(long h, int x, int y, int width, int height) {
    contentRect(h, x, y, x + width, y + height);
  }

  // The NDK controls are callable from an app's native worker.
  static void windowCommand(NativeActivity activity, int command, int value, int remove) {
    activity.runOnUiThread(() -> {
      if (activity.isDestroyed()) return;
      switch (command) {
        case 0 -> activity.finish();
        case 1 -> activity.getWindow().setFormat(value);
        case 2 -> activity.getWindow().setFlags(value & ~remove, value | remove);
      }
    });
  }

  private static native long create(long module, String function, NativeActivity activity, String internal,
                                    String obb, String external, int sdk, AssetManager assets, byte[] state);
  private static native void destroy(long handle);
  private static native boolean connectInput(long handle);
  private static native void disconnectInput(long handle);
  private static native boolean motion(long handle, int device, int source, int action, int flags, int buttons,
                                       int meta, int edges, long down, long time, int[] pointers, float[] coordinates);
  private static native void lifecycle(long handle, int event, boolean focus);
  private static native byte[] save(long handle);
  private static native void surface(long handle, Surface surface, int event, int width, int height);
  private static native void contentRect(long handle, int left, int top, int right, int bottom);
}

package dev.apksim.replacedfixture;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.os.Bundle;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/** Renders frames to Android views through the NDK's public native window API. */
public final class NativeWindowActivity extends Activity {
  private long detached;

  @Override protected void onCreate(Bundle state) {
    super.onCreate(state);
    System.loadLibrary("windowfixture");
    show(false);
  }

  private void show(boolean replacement) {
    SurfaceView view = new SurfaceView(this);
    view.getHolder().addCallback(new SurfaceHolder.Callback() {
      private boolean drawn;

      @Override public void surfaceCreated(SurfaceHolder holder) {}
      @Override public void surfaceDestroyed(SurfaceHolder holder) {}

      @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (drawn) return;
        drawn = true;
        int color = replacement ? Color.BLUE : Color.RED;
        long window = render(holder.getSurface(), width, height, color, replacement);
        // A posted buffer reaches its view at the next vsync.
        view.postOnAnimation(() -> {
          assertColor(view, color);
          if (replacement) {
            checkDetached(detached);
            view.postOnAnimation(() -> {
              assertColor(view, Color.BLUE);
              Say.line("native window posted RGB 565 after replacement and discarded the old buffer");
              finishAndRemoveTask();
            });
          } else {
            detached = window;
            Say.line("native window posted RGBX and restored the view geometry");
            view.post(() -> show(true));
          }
        });
      }
    });
    setContentView(view);
  }

  private static void assertColor(SurfaceView view, int color) {
    Bitmap pixel = Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888);
    try {
      Canvas canvas = new Canvas(pixel);
      canvas.translate(-view.getWidth() / 2f, -view.getHeight() / 2f);
      view.draw(canvas);
      if (pixel.getPixel(0, 0) != color) throw new AssertionError("native window color did not reach the view");
    } finally {
      pixel.recycle();
    }
  }

  private static native long render(Surface surface, int width, int height, int color, boolean replacement);
  private static native void checkDetached(long window);
}

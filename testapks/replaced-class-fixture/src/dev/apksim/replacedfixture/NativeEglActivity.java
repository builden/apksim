package dev.apksim.replacedfixture;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.os.Bundle;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/** Checks a frame drawn and presented entirely by code using the Android NDK. */
public final class NativeEglActivity extends Activity implements SurfaceHolder.Callback {
  private SurfaceView view;
  private boolean drawn;

  @Override protected void onCreate(Bundle state) {
    super.onCreate(state);
    System.loadLibrary("eglfixture");
    view = new SurfaceView(this);
    view.getHolder().setFixedSize(64, 64);
    view.getHolder().addCallback(this);
    setContentView(view);
  }

  @Override public void surfaceCreated(SurfaceHolder holder) {}
  @Override public void surfaceDestroyed(SurfaceHolder holder) {}

  @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
    if (drawn) return;
    drawn = true;
    String result = render(holder.getSurface());
    if (!"ok".equals(result)) throw new AssertionError(result);
    // The window keeps its last frame for the next vsync even after EGL teardown.
    view.postOnAnimation(this::checkFrame);
  }

  private void checkFrame() {
    Bitmap pixels = Bitmap.createBitmap(1, view.getHeight(), Bitmap.Config.ARGB_8888);
    try {
      Canvas canvas = new Canvas(pixels);
      canvas.translate(-view.getWidth() / 2f, 0);
      view.draw(canvas);
      if (pixels.getPixel(0, pixels.getHeight() / 3) != Color.BLUE
          || pixels.getPixel(0, pixels.getHeight() / 2) != Color.GREEN
          || pixels.getPixel(0, pixels.getHeight() * 2 / 3) != Color.RED) {
        throw new AssertionError("native EGL frame did not reach the view in framebuffer order");
      }
    } finally {
      pixels.recycle();
    }
    Say.line("native EGL presented an ES3 frame to the view");
    view.postOnAnimation(this::finishAndRemoveTask);
  }

  private static native String render(Surface surface);
}

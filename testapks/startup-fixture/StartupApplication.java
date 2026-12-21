package dev.apksim.startupfixture;

import android.app.Application;

public final class StartupApplication extends Application {
  @Override public void onCreate() {
    super.onCreate();
    System.loadLibrary("startupfixture");
  }
}

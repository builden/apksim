package dev.apksim.manifestfixture;

import android.app.Application;
import android.content.Context;
import java.io.File;

public class App extends Application {
  private String atAttach;

  @Override
  protected void attachBaseContext(Context base) {
    super.attachBaseContext(base);
    atAttach = Application.getProcessName() + " " + getApplicationInfo().processName;
  }

  @Override
  public void onCreate() {
    super.onCreate();
    Facts.say("process at attachBaseContext", atAttach);
    Facts.say("factory class loader for application", Factory.applicationUsedFactoryLoader);
    Facts.say("factory class loader in context", getClassLoader() instanceof Factory.FixtureClassLoader);
    Facts.say("factory class loader calls", Facts.count("factory.classLoader"));
    Facts.say("factory data visible in application", new File(getDataDir(), Factory.DATA_MARKER).isFile());
    Facts.say("onCreate.providers", Facts.count("TwoNames") + " own, " + Facts.count("OtherProvider") + " of :other");
  }
}

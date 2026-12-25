package dev.apksim.manifestfixture;

import android.app.Application;
import android.content.Context;
import android.content.pm.PackageManager;
import java.io.File;

public class App extends Application {
  private String atAttach;
  private String property;

  @Override
  protected void attachBaseContext(Context base) {
    property = property(base);
    super.attachBaseContext(base);
    atAttach = Application.getProcessName() + " " + getApplicationInfo().processName;
  }

  /** Asked of the base context, as this one has no package manager yet. */
  private static String property(Context base) {
    PackageManager pm = base.getPackageManager();
    String pkg = base.getPackageName();
    try {
      return pm.getProperty(pkg + ".where", pkg).getString() + " and " + pm.queryServiceProperty(pkg + ".where").size() + " of a service, of "
          + pm.getPackageInfo(pkg, PackageManager.GET_SIGNING_CERTIFICATES).applicationInfo.packageName + ", signed by another: "
          + (pm.hasSigningCertificate(pkg, new byte[32], PackageManager.CERT_INPUT_SHA256)
              || pm.hasSigningCertificate(android.os.Process.myUid(), new byte[32], PackageManager.CERT_INPUT_SHA256));
    } catch (PackageManager.NameNotFoundException | RuntimeException e) {
      return e.toString();
    }
  }

  @Override
  public void onCreate() {
    super.onCreate();
    Facts.say("process at attachBaseContext", atAttach);
    Facts.say("factory class loader for application", Factory.applicationUsedFactoryLoader);
    Facts.say("factory class loader in context", getClassLoader() instanceof Factory.FixtureClassLoader);
    Facts.say("factory class loader calls", Facts.count("factory.classLoader"));
    Facts.say("factory data visible in application", new File(getDataDir(), Factory.DATA_MARKER).isFile());
    Facts.say("property before attachBaseContext", property);
    Facts.say("onCreate.providers", Facts.count("TwoNames") + " own, " + Facts.count("OtherProvider") + " of :other");
  }
}

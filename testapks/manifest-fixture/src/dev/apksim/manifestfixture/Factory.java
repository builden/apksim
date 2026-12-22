package dev.apksim.manifestfixture;

import android.app.Activity;
import android.app.AppComponentFactory;
import android.app.Application;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.ContentProvider;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import java.io.File;
import java.io.IOException;

/** Makes Main through a constructor with an argument, as a dependency-injection library's factory does. */
public class Factory extends AppComponentFactory {
  static final String DATA_MARKER = "factory-startup-data";
  static boolean applicationUsedFactoryLoader;
  private FixtureClassLoader classLoader;

  static final class FixtureClassLoader extends ClassLoader {
    FixtureClassLoader(ClassLoader parent) {
      super(parent);
    }
  }

  @Override
  public ClassLoader instantiateClassLoader(ClassLoader cl, ApplicationInfo info) {
    Facts.made("factory.classLoader");
    try {
      new File(info.dataDir, DATA_MARKER).createNewFile();
    } catch (IOException e) {
      throw new IllegalStateException("write factory data", e);
    }
    classLoader = new FixtureClassLoader(cl);
    return classLoader;
  }

  /** Counts the app's own components: a simulator may make a stand-in of its own through the app's factory. */
  private static void made(String kind, String name) {
    if (name.startsWith("dev.apksim.manifestfixture.")) Facts.made("factory." + kind);
  }

  @Override
  public Application instantiateApplication(ClassLoader cl, String name) 
      throws InstantiationException, IllegalAccessException, ClassNotFoundException {
    made("application", name);
    if (name.startsWith("dev.apksim.manifestfixture.")) {
      applicationUsedFactoryLoader = classLoader != null && cl == classLoader;
    }
    return super.instantiateApplication(cl, name);
  }

  @Override
  public Activity instantiateActivity(ClassLoader cl, String name, Intent intent) 
      throws InstantiationException, IllegalAccessException, ClassNotFoundException {
    made("activity", name);
    return name.equals(Main.class.getName()) ? new Main("injected") : super.instantiateActivity(cl, name, intent);
  }

  @Override
  public ContentProvider instantiateProvider(ClassLoader cl, String name) 
      throws InstantiationException, IllegalAccessException, ClassNotFoundException {
    made("provider", name);
    return name.equals(TwoNames.class.getName()) ? new TwoNames("injected") : super.instantiateProvider(cl, name);
  }

  @Override
  public Service instantiateService(ClassLoader cl, String name, Intent intent) 
      throws InstantiationException, IllegalAccessException, ClassNotFoundException {
    made("service", name);
    return name.equals(MainService.class.getName()) ? new MainService("injected") : super.instantiateService(cl, name, intent);
  }

  @Override
  public BroadcastReceiver instantiateReceiver(ClassLoader cl, String name, Intent intent) 
      throws InstantiationException, IllegalAccessException, ClassNotFoundException {
    made("receiver", name);
    return name.equals(MainReceiver.class.getName()) ? new MainReceiver("injected") : super.instantiateReceiver(cl, name, intent);
  }
}

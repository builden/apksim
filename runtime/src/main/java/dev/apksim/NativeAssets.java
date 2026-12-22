package dev.apksim;

import android.content.res.AssetFileDescriptor;
import android.content.res.AssetManager;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import org.robolectric.res.android.CppAssetManager2;
import org.robolectric.res.android.ResTable_config;
import org.robolectric.shadows.ShadowArscAssetManager10;
import org.robolectric.util.ReflectionHelpers;
import org.robolectric.util.ReflectionHelpers.ClassParameter;

/**
 * The Java side of libandroid's asset calls for loaded ELF code (native/assets.c: AAssetManager_open, openDir,
 * AAsset_openFileDescriptor): what an app's AssetManager answers, read through its Java API, so native code sees the
 * same assets as the app's Java code (the APK, split APKs, the framework's). Only called from native code; a missing
 * asset or folder is null, as AAssetManager_open's NULL.
 */
final class NativeAssets {
  private NativeAssets() {}

  /** The two language bytes followed by the two region bytes, including Android's packed three-letter codes. */
  static int configurationLocale(AssetManager am) {
    // AssetManager holds this monitor when applying a resource configuration.
    synchronized (am) {
      CppAssetManager2 manager = ReflectionHelpers.callStaticMethod(ShadowArscAssetManager10.class,
          "NdkAssetManagerForJavaObject", ClassParameter.from(AssetManager.class, am));
      ResTable_config config = ReflectionHelpers.callInstanceMethod(manager, "GetConfiguration");
      return (config.language[0] & 0xff) << 24 | (config.language[1] & 0xff) << 16
          | (config.country[0] & 0xff) << 8 | (config.country[1] & 0xff);
    }
  }

  /** The whole asset, or null when there is none (or it is a folder). */
  static byte[] read(AssetManager am, String name) {
    try (InputStream in = am.open(name, AssetManager.ACCESS_BUFFER)) {
      return in.readAllBytes();
    } catch (IOException | RuntimeException e) {
      return null;
    }
  }

  /**
   * The files (not subfolders) in an asset folder, by name, as AAssetDir_getNextFileName lists them; empty for a folder
   * with none, as a device's openDir gives an empty AAssetDir.
   */
  static String[] files(AssetManager am, String dir) {
    String[] names;
    try {
      names = am.list(dir);
    } catch (IOException | RuntimeException e) {
      return new String[0];
    }
    if (names == null) return new String[0];
    String prefix = dir.isEmpty() || dir.endsWith("/") ? dir : dir + "/";
    ArrayList<String> files = new ArrayList<>(names.length);
    for (String n : names) {
      String[] sub;
      try {
        sub = am.list(prefix + n);
      } catch (IOException | RuntimeException e) {
        sub = null;
      }
      if (sub == null || sub.length == 0) files.add(n);  // an asset folder is never empty in an APK
    }
    return files.toArray(new String[0]);
  }

  /**
   * A stored (uncompressed) asset's AssetFileDescriptor, still open: native code dups its descriptor, reads its start
   * and length, then closes it. Null for a compressed asset, as on a device, or a missing one.
   */
  static AssetFileDescriptor fd(AssetManager am, String name) {
    AssetFileDescriptor afd = null;
    try {
      afd = am.openFd(name);
      FileDescriptor fd = afd.getFileDescriptor();
      if (fd != null && fd.valid()) return afd;
    } catch (IOException | RuntimeException e) {
      // compressed or missing
    }
    if (afd != null) {
      try {
        afd.close();
      } catch (IOException e) {
        // nothing to keep
      }
    }
    return null;
  }
}

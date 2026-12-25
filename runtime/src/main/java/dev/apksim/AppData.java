package dev.apksim;

import android.content.Context;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import org.robolectric.RuntimeEnvironment;

/** The process's persistent data folder, visible before the app's component factory runs. */
final class AppData {
  private record Slot(Path path, boolean fresh, Path wiped, String wipeId) {}

  private static Slot prepared;

  private AppData() {}

  static synchronized void prepare() throws IOException {
    if (prepared != null) return;
    String pkg = System.getProperty("apksim.package");
    Path root = Path.of(System.getProperty("apksim.cacheRoot"));
    Path data = Storage.dataDir(root, pkg);
    // A process restart keeps its slot. Android Studio may request a new wipe of the slot and its device state.
    boolean fresh = Boolean.getBoolean("apksim.fresh") && !Restarts.restarted();
    String wipe = System.getProperty("apksim.avdWipe");
    Path wiped = wipe == null ? null : root.resolve("avd-wipes").resolve(pkg).resolve(
        System.getProperty("apksim.avdName", "avd") + "@" + data.getFileName());
    if (wiped != null && (!Files.exists(wiped) || !Files.readString(wiped).equals(wipe))) fresh = true;
    if (fresh) Storage.clearDataDir(data);
    // A task restore, an adb update and am force-stop keep the app's latest writes.
    if (Restarts.restoreId() == null && !Updates.justInstalled() && !Restarts.stopped()) SlotDevice.seedDataFiles(data);

    // Keep Robolectric's ApplicationInfo path stable while backing it with the slot from the first app callback.
    Path link = RuntimeEnvironment.getTempDirectory().getBasePath().resolve(pkg + "-dataDir");
    Storage.deleteTree(link);
    Files.createSymbolicLink(link, data);
    prepared = new Slot(data, fresh, wiped, wipe);
    // Serve uses this line to clean up even if the app fails before entering its first activity.
    if (System.getProperty("apksim.dataSlots") != null) {
      System.err.println("[apksim] data slot " + data + " pid " + ProcessHandle.current().pid());
    }
  }

  static synchronized Path take(Context app) throws IOException {
    prepare();
    Slot slot = prepared;
    SlotDevice.take(slot.path(), slot.fresh(), app);
    if (slot.fresh() && slot.wiped() != null) {
      Files.createDirectories(slot.wiped().getParent());
      Files.writeString(slot.wiped(), slot.wipeId());
    }
    SysFiles.seed();
    return slot.path();
  }
}

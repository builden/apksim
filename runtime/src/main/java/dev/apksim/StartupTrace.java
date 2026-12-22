package dev.apksim;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.concurrent.atomic.AtomicBoolean;

/** The Java milestones in the append-only journal read by scripts/diagnose-startup.py. */
public final class StartupTrace {
  private static final String FILE = System.getenv("APKSIM_STARTUP_TRACE");
  private static final AtomicBoolean SURFACE_SUBMITTED = new AtomicBoolean();

  private StartupTrace() {}

  static void timing(String stage) {
    if (FILE == null || FILE.isEmpty()) return;
    switch (stage) {
      case "jvm-main", "apk-indexed", "framework-ready", "activity-resumed", "first-frame" -> append(stage, "-");
      default -> { }
    }
  }

  public static void surfaceSubmitted(String backend) {
    if (FILE != null && !FILE.isEmpty() && SURFACE_SUBMITTED.compareAndSet(false, true)) {
      append("native-surface-submitted", backend);
    }
  }

  private static void append(String stage, String detail) {
    // The Java thread ID is in its own domain. The native records carry the host and JVM crash thread IDs.
    String line = System.nanoTime() + "\t" + ProcessHandle.current().pid() + "\tjava:"
        + Thread.currentThread().threadId() + "\t0\t" + stage + "\tinstant\t-\t0\t-\t-\t" + detail + "\t0\n";
    try {
      Files.writeString(Path.of(FILE), line, StandardOpenOption.CREATE, StandardOpenOption.APPEND);
    } catch (IOException | IllegalArgumentException | SecurityException ignored) {
      // Diagnostics are optional and must not change the outcome of a launch.
    }
  }
}

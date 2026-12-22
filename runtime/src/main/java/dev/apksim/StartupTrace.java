package dev.apksim;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

/** The Java milestones in the append-only journal read by scripts/diagnose-startup.py. */
public final class StartupTrace {
  private static final String FILE = System.getenv("APKSIM_STARTUP_TRACE");
  private static final boolean ENABLED = FILE != null && !FILE.isEmpty();
  private static final AtomicBoolean SURFACE_SUBMITTED = new AtomicBoolean();
  private static final AtomicInteger NAMED_MILESTONES = new AtomicInteger();
  private static final int NAMED_MILESTONE_LIMIT = 128;

  private StartupTrace() {}

  static void timing(String stage) {
    if (!ENABLED) return;
    switch (stage) {
      case "jvm-main", "apk-indexed", "framework-ready", "first-frame" -> append(stage, "-");
      default -> { }
    }
  }

  static void javaLibraryLoaded(Path library) {
    if (ENABLED) namedMilestone("java-library-loaded", library.getFileName().toString());
  }

  static void activityResumed(android.app.Activity activity) {
    if (ENABLED) namedMilestone("activity-resumed", activity.getClass().getName());
  }

  public static void surfaceSubmitted(String backend) {
    if (ENABLED && SURFACE_SUBMITTED.compareAndSet(false, true)) {
      append("native-surface-submitted", backend);
    }
  }

  private static void namedMilestone(String stage, String name) {
    int count = NAMED_MILESTONES.getAndIncrement();
    if (count < NAMED_MILESTONE_LIMIT) {
      // App-supplied names must fit one field of the journal even when they contain line breaks.
      String detail = name.substring(0, Math.min(name.length(), 256)).replaceAll("[\\p{C}\\p{Zl}\\p{Zp}]", "?");
      append(stage, detail);
    } else if (count == NAMED_MILESTONE_LIMIT) {
      append("trace-limit", "java-milestones");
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

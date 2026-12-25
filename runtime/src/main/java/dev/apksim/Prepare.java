package dev.apksim;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.LinkedHashSet;
import java.util.Set;
import java.util.concurrent.ForkJoinPool;
import java.util.regex.Pattern;

/**
 * {@code apksim --prepare [OPTIONS] APP.apk} (with {@code --instrument TEST.apk}: the pair): fills what the first run of
 * these APKs on a machine would fill, without running any of their code. That is the APK's cache entry (the decoded manifest,
 * the extracted {@code .so} files, inflated DEX files and resource table) and every class of every DEX file
 * translated into its pack ({@link ClassCache}). {@code --prepare-startup} fills partial packs for just the
 * startup hints and the classes in an optional {@code --prepare-profile} file.
 *
 * <p>For test runs of many processes (instrument.py --isolate, --shards): started together on an empty cache, each
 * translates the same classes itself, in a JVM that has compiled nothing yet, and so on its first test's clock (a large
 * app's first test: 22 s against 11). One process translating them all, in DEX order, with the translator compiled after the first few
 * thousand, takes ~0.1 ms of CPU a class. The packs land one DEX file at a time, and test processes look again for
 * what they miss ({@link ClassCache#valid}), so it may run beside them.
 *
 * <p>A pack remembers that it was filled whole, so a second call costs a JVM's start and opening the files. Two calls at
 * once do not both translate: the second waits for the first's lock and finds its packs (for a minute, then it fills
 * them itself; a listing waits 5 s and leaves them to the first, which may be a stopped process).
 */
final class Prepare {
  private Prepare() {}

  private static volatile Thread filling;

  /** {@code --prepare}. With {@code -e log true}, or as a worker that lists it first, the process lists the suite as well ({@link #beside}). */
  static boolean requested() {
    return Boolean.getBoolean("apksim.prepare");
  }

  /** The whole process: the APKs are opened as a launch opens them, their caches filled, and nothing is run. */
  static void main(String[] args) throws Exception {
    Timing.detail("prepare-enter");
    MappedClassPath.install(true);
    Path apk = Path.of(args[0]).toAbsolutePath();
    // Nothing is guessed or defined ahead of a first frame that never comes, and an APK with no launcher activity (a
    // library's test APK) is as good as any.
    System.setProperty("apksim.speculate", "false");
    System.setProperty("apksim.loadAhead", "false");
    String test = System.getProperty("apksim.instrument");
    if (test == null && System.getProperty("apksim.activity") == null) System.setProperty("apksim.noActivity", "true");
    Storage.initScratch();
    Timing.detail("prepare-cache-start");
    AppClasses app = Main.prepareApk(apk, ApkCache.start(Path.of(System.getProperty("apksim.cacheRoot")), apk));
    if (app == null) return;  // it said why, and ended the process
    boolean ok = fill(app, test == null ? null : AppClasses.installTest(Path.of(test).toAbsolutePath(), app), false);
    Storage.deleteScratch();
    Standby.halt(ok ? 0 : 1);
  }

  /** Fills the caches on a thread of its own while this process lists the suite; {@link #await} before its result. */
  static void beside(AppClasses app, AppClasses tests) {
    Thread t = new Thread(() -> fill(app, tests, true), "apksim-prepare");
    t.setDaemon(true);
    filling = t;
    t.start();
  }

  /** Waits for the fill, half a minute at most: its packs land one by one, and the listing must not hang or time out for it. */
  static void await() throws InterruptedException {
    if (filling == null) return;
    filling.join(30_000);
    if (filling.isAlive()) System.err.println("[apksim] prepare: stopped after 30 s, the rest is translated on demand");
  }

  /**
   * Fills the caches for the app and, in a test run, its test APK; a line on stderr says what there was to do. Never
   * fails the process it runs in (a listing): what could not be filled is filled on demand, as without it.
   */
  static boolean fill(AppClasses app, AppClasses tests, boolean beside) {
    long t0 = System.nanoTime();
    try {
      ElfLoader.libraryDir();
      Timing.detail("prepare-native");
      String result = Boolean.getBoolean("apksim.prepareStartup") ? startup(app) : all(app, tests, beside);
      Timing.detail("prepare-translated");
      String dexError = AppClasses.flushDexCache();
      if (!beside && dexError != null) throw new IOException(dexError);
      Timing.detail("prepare-dex-flushed");
      if (!beside) {
        if (!ClassCache.flush()) throw new IOException("could not save the class cache");
        Timing.detail("prepare-classes-flushed");
      }
      System.err.printf("[apksim] prepare: %s (%d ms)%n", result, (System.nanoTime() - t0) / 1_000_000);
      return true;
    } catch (IOException | RuntimeException | LinkageError e) {
      System.err.println("[apksim] prepare: stopped, the rest is translated on demand: " + e);
      return false;
    }
  }

  private static String all(AppClasses app, AppClasses tests, boolean beside) throws IOException {
    int[] n = app.translateAll(beside);
    int classes = n[0], packs = n[1], dexes = app.dexFiles().size();
    if (tests != null) {
      n = tests.translateAll(beside);
      classes += n[0];
      packs += n[1];
      dexes += tests.dexFiles().size();
    }
    return packs == 0 ? "the caches of " + dexes + " DEX files are filled already"
        : classes + " classes of " + packs + " of " + dexes + " DEX files translated";
  }

  private static String startup(AppClasses app) throws IOException {
    Set<String> hints = new LinkedHashSet<>(app.startupHints());
    String profile = System.getProperty("apksim.prepareProfile");
    String profileMatch = profile == null ? "" : addProfileClasses(app, hints, Storage.absolute(profile));
    if (hints.isEmpty()) return "APK cache ready; no compatible startup class hints";
    return prepareClasses(app, hints) + " of " + hints.size() + " startup classes ready" + profileMatch;
  }

  private static int prepareClasses(AppClasses app, Set<String> hints) {
    int defaultWorkers = hints.size() < 1024 ? 1 : 2;
    int limit = Math.min(hints.size(), Runtime.getRuntime().availableProcessors());
    int workers = Math.min(limit, Integer.getInteger("apksim.prepareThreads", defaultWorkers));
    if (workers > 1) {
      try (var pool = new ForkJoinPool(workers, p -> {
        var worker = ForkJoinPool.defaultForkJoinWorkerThreadFactory.newThread(p);
        worker.setName("apksim-prepare-" + worker.threadId());
        return worker;
      }, null, false)) {
        // Finish every translation before the caller flushes its class cache.
        return pool.submit(() -> (int) hints.parallelStream().filter(app::prepareClass).count()).join();
      }
    }
    int ready = 0;
    for (String name : hints) {
      if (app.prepareClass(name)) ready++;
    }
    return ready;
  }

  /** Adds the class rules from a recorded startup profile without changing the launch-ahead hints. */
  private static String addProfileClasses(AppClasses app, Set<String> hints, Path profile) throws IOException {
    if (!Files.isRegularFile(profile)) throw new IOException("not a profile file: " + profile);
    int rules = 0, matched = 0;
    // A merged profile can retain flags on class rules. Method and array rules define no class to prepare.
    var classRule = Pattern.compile("[HSP]*L([^;]+);");
    try (var reader = Files.newBufferedReader(profile)) {
      for (String line; (line = reader.readLine()) != null; ) {
        var rule = classRule.matcher(line.strip());
        if (!rule.matches()) continue;
        rules++;
        String name = rule.group(1);
        if (app.hasClass(name)) {
          hints.add(name);
          matched++;
        }
      }
    }
    if (matched == 0) throw new IOException("no class rules in the profile match this APK: " + profile);
    return " (profile matched " + matched + " of " + rules + " class rules)";
  }
}

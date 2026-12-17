/*-------------------------------------------------------------------------
 *
 * Parent orchestrator for Java multiuser index/heap crash-consistency.
 *
 * Each round uses a new process for every engine lifetime:
 *   1. initdb (CLI)
 *   2. setup JVM — schema, wrapup, process exit
 *   3. crash JVM — SIGKILL or write-interceptor kill (no wrapup)
 *   4. recover JVM — cold start on that datadir, VACUUM, consistency checks,
 *      then process exit without wrapup/re-init
 *
 * Recover never wrapup+initialize in the same JVM. If recover init FATALs
 * with a missing Ami xid, that is a crash-recovery failure: Ami was
 * committed at initdb and must not be overwritten with 0. The suite stops.
 *
 * If Ami is not committed after initdb, that is also fatal for the suite
 * (not a retry). Setup/crash Ami halt is likewise not retried with a new
 * datadir.
 *
 * The Gradle test JVM never loads the engine.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Duration;
import java.time.Instant;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Random;
import java.util.concurrent.TimeUnit;

public final class IndexHeapCrashHarness {

    public static final class Config {
        public Path repoRoot;
        public Path weaver_engine;
        public long seed = Instant.now().getEpochSecond();
        public int rounds = 25;
        public Integer durationSec;
        public int startN = 24;
        public int maxId = 48;
        public int burst = 400;
        /** Concurrent backends in the crash JVM. Each connection is its own thread. */
        public int clients = 4;
        public int timeoutSec = 90;
        public boolean includeWrites = true;
        public boolean keepOnFail;
        public String scenarioFilter;
        public boolean smoke;
        public int recoverJvmAttempts = 5;
        public IndexHeapCrashSupport.Scenario[] scenarioPool;

        public static Config smoke() {
            Config c = new Config();
            c.smoke = true;
            c.rounds = 3;
            c.startN = 12;
            c.maxId = 24;
            c.burst = 80;
            c.clients = 2;
            c.includeWrites = false;
            c.scenarioPool = IndexHeapCrashSupport.Scenario.timedOnly();
            String clients = System.getProperty("weaver.crash.clients");
            if (clients != null && !clients.isBlank()) {
                c.clients = Math.max(1, Integer.parseInt(clients));
            }
            return c;
        }

        public static Config longRun() {
            return fromSystemProperties(new Config());
        }

        public static Config fromSystemProperties(Config defaults) {
            Config c = defaults;
            String v;
            if ((v = System.getProperty("weaver.crash.seed")) != null) {
                c.seed = Long.parseLong(v);
            }
            if ((v = System.getProperty("weaver.crash.rounds")) != null) {
                c.rounds = Integer.parseInt(v);
            }
            if ((v = System.getProperty("weaver.crash.duration.sec")) != null && !v.isBlank()) {
                c.durationSec = Integer.parseInt(v);
            }
            if ((v = System.getProperty("weaver.crash.timeout.sec")) != null) {
                c.timeoutSec = Integer.parseInt(v);
            }
            if ((v = System.getProperty("weaver.crash.scenario")) != null && !v.isBlank()) {
                c.scenarioFilter = v;
            }
            if ((v = System.getProperty("weaver.crash.include.writes")) != null) {
                c.includeWrites = v.equals("1") || Boolean.parseBoolean(v);
            }
            if ((v = System.getProperty("weaver.crash.keep")) != null) {
                c.keepOnFail = v.equals("1") || Boolean.parseBoolean(v);
            }
            if ((v = System.getProperty("weaver.crash.recover.jvms")) != null) {
                c.recoverJvmAttempts = Integer.parseInt(v);
            }
            if ((v = System.getProperty("weaver.crash.clients")) != null && !v.isBlank()) {
                c.clients = Math.max(1, Integer.parseInt(v));
            }
            if ("1".equals(System.getProperty("weaver.crash.smoke"))) {
                c.smoke = true;
                if (System.getProperty("weaver.crash.rounds") == null) {
                    c.rounds = 3;
                }
                c.startN = 12;
                c.maxId = 24;
                c.burst = 80;
                if (System.getProperty("weaver.crash.clients") == null) {
                    c.clients = 2;
                }
                if (System.getProperty("weaver.crash.include.writes") == null) {
                    c.includeWrites = false;
                }
                if (c.scenarioPool == null) {
                    c.scenarioPool = IndexHeapCrashSupport.Scenario.timedOnly();
                }
            }
            return c;
        }
    }

    /** How the write-interceptor should kill a child, or null for a timed SIGKILL. */
    private static final class Inject {
        final String on;
        final String path;
        final int after;
        final int minBytes;

        Inject(String on, String path, int after, int minBytes) {
            this.on = on;
            this.path = path;
            this.after = after;
            this.minBytes = minBytes;
        }
    }

    private IndexHeapCrashHarness() {
    }

    public static void main(String[] args) throws Exception {
        Config c = Config.longRun();
        for (String a : args) {
            if ("--smoke".equals(a)) {
                c = Config.smoke();
            }
        }
        System.exit(run(c));
    }

    public static int run(Config cfg) throws Exception {
        resolvePaths(cfg);
        Path initdb = cfg.weaver_engine.resolve("bin/initdb");
        if (!Files.isExecutable(initdb)) {
            System.err.println("missing " + initdb + "; run: cmake --build build_test --target weaverdb");
            return 1;
        }
        Path injector = injectorLib(cfg.weaver_engine);
        boolean hasInjector = injector != null;
        if (cfg.includeWrites && !hasInjector) {
            System.err.println("write-interceptor library missing; timed SIGKILL only");
            cfg.includeWrites = false;
        }

        Random rng = new Random(cfg.seed);
        Instant start = Instant.now();
        System.out.println("index_heap_crash_java: seed=" + cfg.seed
                + " rounds=" + cfg.rounds
                + " weaver_engine=" + cfg.weaver_engine
                + " injector=" + (hasInjector ? 1 : 0)
                + " mode=multiuser shadowlog=on recover_jvms=" + cfg.recoverJvmAttempts
                + " clients=" + cfg.clients
                + (cfg.smoke ? " smoke=1" : ""));

        int completed = 0;
        for (int round = 1; round <= cfg.rounds; round++) {
            if (cfg.durationSec != null
                    && Duration.between(start, Instant.now()).getSeconds() >= cfg.durationSec) {
                System.out.println("duration cap " + cfg.durationSec + "s reached after "
                        + completed + " rounds");
                break;
            }
            IndexHeapCrashSupport.Scenario scenario = pickScenario(cfg, rng);
            int rc = runRound(cfg, rng, round, 0, scenario, injector);
            if (rc != 0) {
                return rc;
            }
            completed++;
            System.out.println("OK round " + round);
        }
        System.out.println("index_heap_crash_java: OK seed=" + cfg.seed + " rounds=" + completed);
        return 0;
    }

    static void resolvePaths(Config cfg) {
        if (cfg.repoRoot == null) {
            String prop = System.getProperty("weaver.repo.root");
            Path user = Path.of(System.getProperty("user.dir")).toAbsolutePath();
            cfg.repoRoot = prop != null ? Path.of(prop).toAbsolutePath()
                    : "connect17".equals(user.getFileName().toString()) ? user.getParent() : user;
        }
        if (cfg.weaver_engine == null) {
            Path test = cfg.repoRoot.resolve("build_test/weaver");
            cfg.weaver_engine = Files.isDirectory(test) ? test : cfg.repoRoot.resolve("build/weaver");
        }
    }

    private static int runRound(Config cfg, Random rng, int round, int retry,
            IndexHeapCrashSupport.Scenario scenario, Path injector) throws Exception {
        Path datadir = Files.createTempDirectory("weaver-ihc-java-");
        Path workdir = Files.createTempDirectory("weaver-ihc-java-sql-");
        boolean keep = false;
        try {
            System.out.println("-- round " + round + " scenario=" + scenario.name().toLowerCase(Locale.ROOT)
                    + (retry > 0 ? " retry=" + retry : "") + " --");
            int init = runProcess(new ProcessBuilder(cfg.weaver_engine.resolve("bin/initdb").toString(),
                    "-D", datadir.toString()),
                    workdir.resolve("initdb.out"), cfg.timeoutSec);
            if (init != 0) {
                System.err.println(read(workdir.resolve("initdb.out")));
                System.err.println("FAIL: initdb exited " + init);
                keep = cfg.keepOnFail;
                return 1;
            }
            syncFilesystem();

            System.out.println("  Ami check JVM after initdb");
            int ami = spawnWorker(cfg, datadir, workdir, "amicheck", scenario, cfg.seed + round,
                    null, false, injector);
            String amiOut = read(workdir.resolve("amicheck.out"));
            System.out.print(amiOut);
            if (!amiOut.contains("IHC: AMI_OK")
                    || (ami != 0 && !completedThenHotspotAbort(ami, amiOut, "IHC: AMI_OK"))) {
                dump(workdir, "amicheck");
                System.err.println("FAIL: Ami xid 512 not committed after initdb; ending tests");
                keep = true;
                return IndexHeapCrashSupport.RecoverCode.BOOTSTRAP_XID.exit;
            }
            if (ami != 0) {
                System.out.println("  note: amicheck JVM aborted after AMI_OK (HotSpot compiler); continuing");
            }
            syncFilesystem();

            int setup = spawnWorker(cfg, datadir, workdir, "setup", scenario, cfg.seed + round,
                    null, false, injector);
            System.out.println("  setup rc=" + setup);
            String setupOut = read(workdir.resolve("setup.out"));
            System.out.print(setupOut);
            if (setup != 0 && !completedThenHotspotAbort(setup, setupOut, "IHC: SETUP_OK")) {
                dump(workdir, "setup");
                if (isAmiHalt(setup, setupOut)) {
                    System.err.println("FAIL: Ami xid 512 not committed at setup after initdb; ending tests");
                    keep = true;
                    return IndexHeapCrashSupport.RecoverCode.BOOTSTRAP_XID.exit;
                }
                keep = cfg.keepOnFail;
                return 1;
            }
            if (setup != 0) {
                System.out.println("  note: setup JVM aborted after SETUP_OK (HotSpot compiler); continuing");
            }
            syncFilesystem();

            Path gate = workdir.resolve("crash.gate");
            Files.deleteIfExists(gate);
            long crashSeed = cfg.seed + round * 17L + retry * 1009L;
            Inject crashInject = scenario.usesWrites() ? injectFor(scenario, crashSeed) : null;
            Process crash = startWorker(cfg, datadir, workdir, "crash", scenario,
                    crashSeed, gate, crashInject, injector);
            boolean ready = waitReady(crash, gate, Duration.ofSeconds(Math.min(cfg.timeoutSec, 20)));
            if (!ready) {
                if (crash.isAlive()) {
                    crash.destroyForcibly();
                    crash.waitFor(5, TimeUnit.SECONDS);
                }
                dump(workdir, "crash");
                String crashOut = read(workdir.resolve("crash.out"));
                if (isAmiHalt(crashExit(crash), crashOut)) {
                    System.err.println("FAIL: Ami xid 512 missing in crash JVM after initdb; ending tests");
                    keep = true;
                    return IndexHeapCrashSupport.RecoverCode.BOOTSTRAP_XID.exit;
                }
                keep = cfg.keepOnFail;
                System.err.println("FAIL: crash worker died before ready");
                return 1;
            }
            if (scenario.usesWrites()) {
                if (!crash.waitFor(cfg.timeoutSec, TimeUnit.SECONDS)) {
                    crash.destroyForcibly();
                    crash.waitFor(5, TimeUnit.SECONDS);
                }
            } else {
                double delay = 0.4 + rng.nextInt(1200) / 1000.0;
                System.out.println("  crash mode=timed delay=" + String.format(Locale.ROOT, "%.3f", delay)
                        + "s (after ready)");
                Thread.sleep((long) (delay * 1000));
                crash.destroyForcibly();
                crash.waitFor(5, TimeUnit.SECONDS);
            }
            System.out.println("  child exited rc=" + crash.exitValue());
            String crashOut = read(workdir.resolve("crash.out"));
            if (engineStdlog()) {
                System.out.print(crashOut);
            }
            if (isCrashWorkloadFailure(crashOut)) {
                if (!engineStdlog()) {
                    System.err.print(crashOut);
                }
                dump(workdir, "crash");
                System.err.println("FAIL: crash workload hit a duplicate key and stopped");
                keep = cfg.keepOnFail;
                return 1;
            }
            Thread.sleep(150);
            syncFilesystem();

            if ("recover_kill".equals(scenario.base())) {
                int nested = killDuringRecover(cfg, rng, datadir, workdir, scenario, injector);
                if (nested != 0) {
                    keep = cfg.keepOnFail;
                    return nested;
                }
                syncFilesystem();
            }

            int recoverJvms = Math.max(1, cfg.recoverJvmAttempts);
            String lastRecoverOut = "";
            int lastRecoverRc = 1;
            for (int rj = 1; rj <= recoverJvms; rj++) {
                String stem = "recover." + rj;
                System.out.println("  recover JVM " + rj + "/" + recoverJvms
                        + " (new process, same datadir)");
                lastRecoverRc = spawnWorker(cfg, datadir, workdir, "recover", scenario,
                        cfg.seed + round * 31L + retry * 17L + rj * 13L, null, false, injector,
                        stem);
                lastRecoverOut = read(workdir.resolve(stem + ".out"));
                System.out.print(lastRecoverOut);
                if (lastRecoverOut.contains("IHC: CONSISTENT")
                        && (lastRecoverRc == 0
                        || completedThenHotspotAbort(lastRecoverRc, lastRecoverOut, "IHC: CONSISTENT"))) {
                    if (unrepairedSplit(lastRecoverOut)) {
                        highlightTornSplit(workdir, lastRecoverOut);
                        System.err.println("FAIL: unrepaired btree split after recovery");
                        keep = cfg.keepOnFail;
                        return 1;
                    }
                    String structure = structureFailure(datadir);
                    if (structure != null) {
                        System.err.println(structure);
                        keep = cfg.keepOnFail;
                        return 1;
                    }
                    if (lastRecoverRc != 0) {
                        System.out.println("  note: recover JVM aborted after CONSISTENT (HotSpot compiler); treating as ok");
                    }
                    return 0;
                }
                if (isAmiHalt(lastRecoverRc, lastRecoverOut)) {
                    dump(workdir, stem);
                    System.err.println("FAIL: Ami xid 512 was committed after initdb but missing after crash; ending tests");
                    keep = true;
                    return IndexHeapCrashSupport.RecoverCode.BOOTSTRAP_XID.exit;
                }
                if (isInitHalt(lastRecoverRc, lastRecoverOut, "IHC: recover vacuum")) {
                    if (rj < recoverJvms) {
                        System.out.println("  recover JVM " + rj
                                + " died at init; starting a new JVM on the same datadir");
                        continue;
                    }
                    dump(workdir, stem);
                    System.err.println("FAIL: recover init failed after " + recoverJvms
                            + " new JVMs on the crashed datadir (not retrying initdb)");
                    keep = cfg.keepOnFail;
                    return 1;
                }
                dump(workdir, stem);
                highlightTornSplit(workdir, lastRecoverOut);
                System.err.println("FAIL: recover did not confirm index/heap consistency");
                keep = cfg.keepOnFail;
                return 1;
            }
            dump(workdir, "recover." + recoverJvms);
            highlightTornSplit(workdir, lastRecoverOut);
            System.err.println("FAIL: recover did not confirm index/heap consistency");
            keep = cfg.keepOnFail;
            return 1;
        } finally {
            if (!keep) {
                deleteQuiet(datadir);
                deleteQuiet(workdir);
            } else {
                System.err.println("keeping datadir " + datadir + " workdir " + workdir);
            }
        }
    }

    private static IndexHeapCrashSupport.Scenario pickScenario(Config cfg, Random rng) {
        if (cfg.scenarioFilter != null && !cfg.scenarioFilter.isBlank()) {
            return IndexHeapCrashSupport.Scenario.parse(cfg.scenarioFilter);
        }
        IndexHeapCrashSupport.Scenario[] pool = cfg.scenarioPool;
        if (pool == null || pool.length == 0) {
            pool = cfg.includeWrites
                    ? IndexHeapCrashSupport.Scenario.all()
                    : IndexHeapCrashSupport.Scenario.timedOnly();
        }
        return pool[rng.nextInt(pool.length)];
    }

    /**
     * Ami xid 512 is written by a successful initdb and must never be
     * overwritten with 0. Missing Ami is fatal for the suite.
     */
    private static boolean isAmiHalt(int rc, String out) {
        if (out != null) {
            if (out.contains("IHC: BOOTSTRAP_XID")
                    || IndexHeapCrashSupport.containsIgnoreCase(out, "this should not be happening")
                    || IndexHeapCrashSupport.containsIgnoreCase(out, "Ami xid 512")) {
                return true;
            }
        }
        return rc == IndexHeapCrashSupport.RecoverCode.BOOTSTRAP_XID.exit;
    }

    /**
     * Worker printed {@code marker} then the HotSpot compiler aborted the
     * process (Zulu 25 C1 LinearScan SIGSEGV). The role already finished.
     */
    private static boolean completedThenHotspotAbort(int rc, String out, String marker) {
        if (out == null || marker == null || !out.contains(marker)) {
            return false;
        }
        return rc == 134 || rc == 139 || rc == 133;
    }

    /**
     * Child died before the engine reached {@code startedMarker}.
     * Recover: parent starts a new JVM on the same datadir.
     * Ami missing is handled by {@link #isAmiHalt(int, String)} first.
     */
    private static boolean isInitHalt(int rc, String out, String startedMarker) {
        boolean reached = out != null && startedMarker != null && out.contains(startedMarker);
        if (reached) {
            return false;
        }
        if (out != null && IndexHeapCrashSupport.containsIgnoreCase(out, "SYSTEM HALT")) {
            return true;
        }
        return rc == 134 || rc == 6;
    }

    private static int crashExit(Process crash) {
        try {
            return crash.exitValue();
        } catch (IllegalThreadStateException e) {
            return 1;
        }
    }

    private static void syncFilesystem() {
        try {
            Process p = new ProcessBuilder("sync")
                    .redirectOutput(ProcessBuilder.Redirect.DISCARD)
                    .redirectError(ProcessBuilder.Redirect.DISCARD)
                    .start();
            p.waitFor(10, TimeUnit.SECONDS);
        } catch (Exception ignored) {
        }
    }

    private static int spawnWorker(Config cfg, Path datadir, Path workdir, String role,
            IndexHeapCrashSupport.Scenario scenario, long seed, Path gate, boolean injectWrites,
            Path injector) throws Exception {
        return spawnWorker(cfg, datadir, workdir, role, scenario, seed, gate, injectWrites, injector, role);
    }

    private static int spawnWorker(Config cfg, Path datadir, Path workdir, String role,
            IndexHeapCrashSupport.Scenario scenario, long seed, Path gate, boolean injectWrites,
            Path injector, String outStem) throws Exception {
        Process p = startWorker(cfg, datadir, workdir, role, scenario, seed, gate, null, injector, outStem);
        if (!p.waitFor(cfg.timeoutSec, TimeUnit.SECONDS)) {
            p.destroyForcibly();
            p.waitFor(5, TimeUnit.SECONDS);
            dump(workdir, outStem);
            System.err.println("FAIL: " + role + " worker timed out");
            return 1;
        }
        return p.exitValue();
    }

    private static Process startWorker(Config cfg, Path datadir, Path workdir, String role,
            IndexHeapCrashSupport.Scenario scenario, long seed, Path gate, Inject inject,
            Path injector) throws IOException {
        return startWorker(cfg, datadir, workdir, role, scenario, seed, gate, inject, injector, role);
    }

    private static Process startWorker(Config cfg, Path datadir, Path workdir, String role,
            IndexHeapCrashSupport.Scenario scenario, long seed, Path gate, Inject inject,
            Path injector, String outStem) throws IOException {
        Path java = Path.of(System.getProperty("java.home"), "bin", "java");
        List<String> cmd = new ArrayList<>();
        cmd.add(java.toString());
        cmd.add("--enable-native-access=ALL-UNNAMED");
        cmd.add("-Djava.library.path=" + cfg.weaver_engine.resolve("lib"));
        cmd.add("-Xmx512m");
        /* Zulu 25 C1 SIGSEGVs in LinearScan on this 2.7k-byte JDK method. */
        cmd.add("-XX:CompileCommand=quiet");
        cmd.add("-XX:CompileCommand=exclude,jdk.internal.classfile.impl.StackMapGenerator::processBlock");
        String stdlog = System.getProperty("weaver.crash.stdlog");
        if (stdlog != null && !stdlog.isBlank()) {
            cmd.add("-Dweaver.crash.stdlog=" + stdlog);
        }
        String traceIndex = System.getProperty("weaver.crash.trace_index");
        if (traceIndex != null && !traceIndex.isBlank()) {
            cmd.add("-Dweaver.crash.trace_index=" + traceIndex);
        }
        String cp = System.getProperty("java.class.path");
        if (cp != null && !cp.isBlank()) {
            cmd.add("-cp");
            cmd.add(cp);
        }
        cmd.add("org.weaverdb.IndexHeapCrashWorker");
        cmd.add(role);
        cmd.add(datadir.toAbsolutePath().toString());
        cmd.add("--scenario=" + scenario.name());
        cmd.add("--seed=" + seed);
        cmd.add("--startN=" + cfg.startN);
        cmd.add("--maxId=" + cfg.maxId);
        cmd.add("--burst=" + cfg.burst);
        cmd.add("--clients=" + cfg.clients);
        if (gate != null) {
            cmd.add("--gate=" + gate.toAbsolutePath());
        }
        cmd.add("--trace=" + workdir.resolve(outStem + ".trace").toAbsolutePath());

        ProcessBuilder pb = new ProcessBuilder(cmd);
        pb.directory(cfg.repoRoot.toFile());
        pb.redirectErrorStream(true);
        pb.redirectOutput(workdir.resolve(outStem + ".out").toFile());
        pb.environment().remove("DYLD_INSERT_LIBRARIES");
        pb.environment().remove("DYLD_FORCE_FLAT_NAMESPACE");
        pb.environment().remove("LD_PRELOAD");
        pb.environment().remove("WEAVER_CRASH_AFTER_WRITES");
        pb.environment().remove("WEAVER_CRASH_MIN_BYTES");
        pb.environment().remove("WEAVER_CRASH_GATE");
        pb.environment().remove("WEAVER_CRASH_ON");
        pb.environment().remove("WEAVER_CRASH_PATH");
        String lib = cfg.weaver_engine.resolve("lib").toString();
        prependEnv(pb, "DYLD_LIBRARY_PATH", lib);
        prependEnv(pb, "LD_LIBRARY_PATH", lib);
        if (inject != null && injector != null && gate != null) {
            System.out.println("  crash mode=" + inject.on
                    + " after=" + inject.after
                    + " min_bytes=" + inject.minBytes
                    + (inject.path != null ? " path=" + inject.path : "")
                    + " injector=" + injector);
            pb.environment().put("WEAVER_CRASH_AFTER_WRITES", Integer.toString(inject.after));
            pb.environment().put("WEAVER_CRASH_MIN_BYTES", Integer.toString(inject.minBytes));
            pb.environment().put("WEAVER_CRASH_ON", inject.on);
            pb.environment().put("WEAVER_CRASH_GATE", gate.toAbsolutePath().toString());
            if (inject.path != null) {
                pb.environment().put("WEAVER_CRASH_PATH", inject.path);
            }
            if (isDarwin()) {
                pb.environment().put("DYLD_INSERT_LIBRARIES", injector.toString());
            } else {
                pb.environment().put("LD_PRELOAD", injector.toString());
            }
        } else if (gate != null) {
            pb.environment().put("WEAVER_CRASH_GATE", gate.toAbsolutePath().toString());
        }
        return pb.start();
    }

    /**
     * Rotate kills on shadow-log fsync. Other write scenarios keep the
     * large-write SIGKILL the older harness used.
     */
    private static Inject injectFor(IndexHeapCrashSupport.Scenario scenario, long seed) {
        Random r = new Random(seed);
        if ("rotate".equals(scenario.base())) {
            return new Inject("fsync", "weaver_shadowlog", 8 + r.nextInt(40), 1);
        }
        return new Inject("write", null, 40 + r.nextInt(80), 8192);
    }

    /**
     * One SIGKILL of a recover JVM while it is replaying the crashed datadir.
     * The following recover JVM is the one that must reach the invariants.
     * The final recover JVM decides whether Ami xid 512 survived. A kill
     * during replay can itself observe a torn read; that is not a suite stop.
     */
    private static int killDuringRecover(Config cfg, Random rng, Path datadir, Path workdir,
            IndexHeapCrashSupport.Scenario scenario, Path injector) throws Exception {
        Path gate = workdir.resolve("recover.kill.gate");
        Files.writeString(gate, "ready\n");
        Inject inject = injector == null ? null : new Inject("write", null, 2 + rng.nextInt(6), 4096);
        System.out.println("  nested recover kill");
        Process rec = startWorker(cfg, datadir, workdir, "recover", scenario,
                cfg.seed + rng.nextInt(10000), gate, inject, injector, "recover.kill");
        if (inject == null) {
            Thread.sleep(200 + rng.nextInt(800));
            if (rec.isAlive()) {
                rec.destroyForcibly();
            }
        }
        if (!rec.waitFor(cfg.timeoutSec, TimeUnit.SECONDS)) {
            rec.destroyForcibly();
            rec.waitFor(5, TimeUnit.SECONDS);
        }
        String out = read(workdir.resolve("recover.kill.out"));
        System.out.println("  nested recover kill rc=" + crashExit(rec));
        if (engineStdlog()) {
            System.out.print(out);
        }
        return 0;
    }

    private static String structureFailure(Path datadir) {
        try {
            return IndexHeapCrashSupport.checkDatadirStructure(datadir);
        } catch (IOException e) {
            return "FAIL: datadir structure check: " + e.getMessage();
        }
    }

    /**
     * split-torn is a sibling pointer past EOF. "possible missing split right"
     * is logged for every new page during recover and is not, by itself, a
     * failed round. TORN_CART in the crash JVM log stays diagnostic.
     */
    private static boolean unrepairedSplit(String recoverOut) {
        if (recoverOut == null) {
            return false;
        }
        if (recoverOut.contains("split-torn")) {
            return true;
        }
        for (String line : recoverOut.split("\\R")) {
            if (line.contains("missing split right") && !line.contains("possible")) {
                return true;
            }
        }
        return false;
    }

    private static boolean waitReady(Process p, Path gate, Duration limit) throws InterruptedException {
        Instant deadline = Instant.now().plus(limit);
        while (Instant.now().isBefore(deadline)) {
            if (Files.isRegularFile(gate)) {
                return true;
            }
            if (!p.isAlive()) {
                return false;
            }
            Thread.sleep(50);
        }
        return Files.isRegularFile(gate);
    }

    private static Path injectorLib(Path weaver_engine) {
        String ext = isDarwin() ? "dylib" : "so";
        Path p = weaver_engine.resolve("lib/libweaver_crash_injector." + ext);
        return Files.isRegularFile(p) ? p : null;
    }

    /**
     * The crash child is supposed to run until SIGKILL. A unique-index
     * error aborts that connection; treating the exit as a crash hides
     * the failure behind a recover attempt.
     */
    private static boolean isCrashWorkloadFailure(String out) {
        if (out == null || out.isBlank()) {
            return false;
        }
        return out.contains("IHC: FAIL")
                || IndexHeapCrashSupport.containsIgnoreCase(out, "Cannot insert a duplicate key")
                || IndexHeapCrashSupport.containsIgnoreCase(out, "duplicate key during crash workload");
    }

    private static boolean engineStdlog() {
        String v = System.getProperty("weaver.crash.stdlog", "FALSE");
        return !v.isBlank() && Character.toUpperCase(v.charAt(0)) == 'T';
    }

    private static boolean isDarwin() {
        return System.getProperty("os.name", "").toLowerCase(Locale.ROOT).contains("mac");
    }

    private static void prependEnv(ProcessBuilder pb, String key, String value) {
        String cur = pb.environment().get(key);
        pb.environment().put(key, cur == null || cur.isBlank() ? value : value + ":" + cur);
    }

    private static int runProcess(ProcessBuilder pb, Path out, int timeoutSec)
            throws Exception {
        pb.redirectErrorStream(true);
        pb.redirectOutput(out.toFile());
        Process p = pb.start();
        if (!p.waitFor(timeoutSec, TimeUnit.SECONDS)) {
            p.destroyForcibly();
            p.waitFor(5, TimeUnit.SECONDS);
            return 124;
        }
        return p.exitValue();
    }

    private static String read(Path p) throws IOException {
        if (!Files.isRegularFile(p)) {
            return "";
        }
        return Files.readString(p, StandardCharsets.UTF_8);
    }

    /** Pull split-unit / split-torn lines so a non-atomic CriticalIO persist is obvious. */
    private static void highlightTornSplit(Path workdir, String recoverOut) {
        try {
            String crashOut = read(workdir.resolve("crash.out"));
            List<String> hits = new ArrayList<>();
            for (String src : new String[] { crashOut, recoverOut == null ? "" : recoverOut }) {
                for (String line : src.split("\\R")) {
                    if (line.contains("split-torn")
                            || line.contains("TORN_CART")
                            || line.contains("split-incomplete")
                            || line.contains("split-unit persist")
                            || line.contains("split-unit begin")
                            || line.contains("split-unit end")
                            || line.contains("missing split right")
                            || line.contains("FLUSH: equal-gen recopy")
                            || line.contains("FLUSH: log recopy")
                            || line.contains("FLUSH: sync recopy")
                            || line.contains("FLUSH: log-write")
                            || line.contains("FLUSH: LogBuffers end")) {
                        hits.add(line);
                    }
                }
            }
            if (hits.isEmpty()) {
                return;
            }
            if (hits.size() > 80) {
                System.err.println("... " + (hits.size() - 80) + " earlier FLUSH/split lines omitted ...");
                hits = hits.subList(hits.size() - 80, hits.size());
            }
            System.err.println("---- torn split / CriticalIO unit ----");
            for (String line : hits) {
                System.err.println(line);
            }
            if (recoverOut != null && recoverOut.contains("split-torn")) {
                System.err.println("FAIL: btree split did not persist left/right/sibling as one CriticalIO write");
            }
        } catch (IOException ignored) {
        }
    }

    private static void dump(Path workdir, String role) {
        try {
            System.err.println("---- " + role + " output ----");
            System.err.println(read(workdir.resolve(role + ".out")));
            System.err.println("---- " + role + " trace ----");
            System.err.println(read(workdir.resolve(role + ".trace")));
        } catch (IOException ignored) {
        }
    }

    private static void deleteQuiet(Path dir) {
        if (dir == null || !Files.exists(dir)) {
            return;
        }
        try (var walk = Files.walk(dir)) {
            walk.sorted((a, b) -> b.getNameCount() - a.getNameCount())
                    .forEach(p -> {
                        try {
                            Files.deleteIfExists(p);
                        } catch (IOException ignored) {
                        }
                    });
        } catch (IOException ignored) {
        }
    }
}

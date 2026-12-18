package org.weaverdb;

import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.concurrent.TimeUnit;
import org.junit.jupiter.api.Assertions;

/**
 * Startup failures for a missing, unset, empty, non-database, or
 * already-open data directory. Each case runs in its own JVM so a native
 * {@code exit()} fails the test instead of killing the suite.
 */
public final class DatadirStartupCases {

    private DatadirStartupCases() {
    }

    public static void missingDirectory() throws Exception {
        Path root = repo();
        Path work = Files.createTempDirectory("weaver-datadir-missing-");
        Path missing = work.resolve("a").resolve("b").resolve("nodir");
        try {
            Outcome out = run(root, "missing", missing.toString(), 30);
            assertAlive(out);
            assertMentions(out, missing.toString(), "does not exist", "initdb");
            assertNotLock(out);
            Assertions.assertFalse(Files.exists(missing), "startup must not create the data directory");
        } finally {
            deleteTree(work);
        }
    }

    public static void unsetDatadir() throws Exception {
        Path root = repo();
        Path work = Files.createTempDirectory("weaver-datadir-unset-");
        try {
            Outcome out = run(root, "unset", "", 30);
            assertAlive(out);
            assertMentions(out, "No data directory is set", "initdb");
            assertNotLock(out);
            Assertions.assertFalse(out.output.contains("(null)"), out.output);
        } finally {
            deleteTree(work);
        }
    }

    public static void emptyDirectory() throws Exception {
        Path root = repo();
        Path work = Files.createTempDirectory("weaver-datadir-empty-");
        Path empty = work.resolve("empty");
        Files.createDirectory(empty);
        try {
            Outcome out = run(root, "empty", empty.toString(), 30);
            assertAlive(out);
            assertMentions(out, empty.toString(), "empty", "initdb");
            assertNotLock(out);
            try (var listing = Files.list(empty)) {
                Assertions.assertEquals(0, listing.count(), "empty data directory gained files");
            }
        } finally {
            deleteTree(work);
        }
    }

    public static void nonDatabaseDirectory() throws Exception {
        Path root = repo();
        Path work = Files.createTempDirectory("weaver-datadir-nondb-");
        Path dir = work.resolve("notdb");
        Files.createDirectory(dir);
        Files.writeString(dir.resolve("notes.txt"), "not a database\n");
        try {
            Outcome out = run(root, "nondb", dir.toString(), 30);
            assertAlive(out);
            assertMentions(out, dir.toString(), "not a WeaverDB database", "WEAVER_VERSION", "initdb");
            assertNotLock(out);
            Assertions.assertFalse(Files.exists(dir.resolve("LOCK")));
            Assertions.assertTrue(Files.exists(dir.resolve("notes.txt")));
        } finally {
            deleteTree(work);
        }
    }

    public static void concurrentUse() throws Exception {
        Path root = repo();
        Path work = Files.createTempDirectory("weaver-datadir-inuse-");
        Path data = work.resolve("data");
        Process holder = null;
        Thread pump = null;
        StringBuilder holderOut = new StringBuilder();
        try {
            NativeBuild.initdb(root.resolve("build_test/weaver/bin/initdb"), data, 90);
            holder = start(root, "hold", data.toString());
            pump = pump(holder, holderOut);
            long pid = waitForHolding(holder, holderOut, 60);
            Outcome out = run(root, "challenge", data.toString(), 30);
            assertAlive(out);
            assertMentions(out, "in use by process " + pid);
            Assertions.assertTrue(out.output.contains("STARTUP ERROR java.lang.IllegalStateException:"), out.output);
            Assertions.assertFalse(out.output.contains("does not exist"), out.output);
            Assertions.assertFalse(out.output.toLowerCase().contains("initdb"), out.output);
            Assertions.assertFalse(out.output.contains("System is Exiting"), out.output);
            Assertions.assertTrue(Files.isRegularFile(data.resolve("LOCK")), "holder lock was removed");
        } finally {
            if (holder != null) {
                try {
                    holder.getOutputStream().close();
                } catch (Exception ignored) {
                }
                if (!holder.waitFor(30, TimeUnit.SECONDS)) {
                    holder.destroyForcibly();
                    holder.waitFor(5, TimeUnit.SECONDS);
                }
            }
            if (pump != null) {
                pump.join(2_000);
            }
            deleteTree(work);
        }
        if (holder != null) {
            Assertions.assertEquals(0, holder.exitValue(), holderOut.toString());
            Assertions.assertTrue(holderOut.toString().contains("HOLDER STOPPED"), holderOut.toString());
        }
    }

    private static void assertAlive(Outcome out) {
        Assertions.assertEquals(0, out.code, "JVM did not stay alive after startup failure\n" + out.output);
        Assertions.assertTrue(out.output.contains("STARTUP ERROR java.lang.IllegalStateException:"), out.output);
        Assertions.assertTrue(out.output.contains("JVM ALIVE"), out.output);
        Assertions.assertTrue(out.output.contains("JVM CONTINUED"), out.output);
    }

    private static void assertMentions(Outcome out, String... phrases) {
        for (String phrase : phrases) {
            Assertions.assertTrue(out.output.contains(phrase),
                    "missing \"" + phrase + "\"\n" + out.output);
        }
    }

    private static void assertNotLock(Outcome out) {
        Assertions.assertFalse(out.output.contains("in use"), out.output);
        Assertions.assertFalse(out.output.contains("LOCK"), out.output);
        Assertions.assertFalse(out.output.contains("System is Exiting"), out.output);
    }

    private static Path repo() throws Exception {
        Path root = Path.of(System.getProperty("weaver.repo.root", "..")).toAbsolutePath().normalize();
        NativeBuild.assertCurrent(root);
        return root;
    }

    private static Outcome run(Path root, String mode, String datadir, int timeoutSeconds) throws Exception {
        Process child = start(root, mode, datadir);
        String output = read(child, timeoutSeconds);
        int code;
        if (child.isAlive()) {
            child.destroyForcibly();
            child.waitFor(5, TimeUnit.SECONDS);
            code = 4;
            output = output + "\nstartup child timed out";
        } else {
            code = child.exitValue();
        }
        return new Outcome(code, output);
    }

    private static Process start(Path root, String mode, String datadir) throws Exception {
        Path lib = root.resolve("build_test/weaver/lib");
        List<String> cmd = new ArrayList<>();
        cmd.add(Path.of(System.getProperty("java.home"), "bin", "java").toString());
        cmd.add("--enable-native-access=ALL-UNNAMED");
        cmd.add("-Djava.library.path=" + lib);
        cmd.add("-cp");
        cmd.add(System.getProperty("java.class.path"));
        cmd.add("org.weaverdb.DatadirStartupChild");
        cmd.add(mode);
        if (!datadir.isEmpty()) {
            cmd.add(datadir);
        }
        ProcessBuilder pb = new ProcessBuilder(cmd);
        pb.environment().remove("WEAVERDATA");
        pb.environment().put("LD_LIBRARY_PATH", lib.toString());
        pb.redirectErrorStream(true);
        return pb.start();
    }

    private static long waitForHolding(Process holder, StringBuilder buf, int timeoutSeconds) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(timeoutSeconds);
        while (holder.isAlive() && System.nanoTime() < deadline) {
            String text = snapshot(buf);
            int mark = text.indexOf("HOLDING ");
            if (mark >= 0) {
                int start = mark + "HOLDING ".length();
                int end = start;
                while (end < text.length() && Character.isDigit(text.charAt(end))) {
                    end++;
                }
                if (end > start) {
                    return Long.parseLong(text.substring(start, end));
                }
            }
            Thread.sleep(30);
        }
        holder.destroyForcibly();
        throw new AssertionError("holder did not start\n" + snapshot(buf));
    }

    private static Thread pump(Process process, StringBuilder buf) {
        Thread pump = new Thread(() -> {
            try (InputStream in = process.getInputStream()) {
                in.transferTo(new java.io.OutputStream() {
                    @Override
                    public void write(int b) {
                        synchronized (buf) {
                            buf.append((char) b);
                        }
                    }

                    @Override
                    public void write(byte[] b, int off, int len) {
                        synchronized (buf) {
                            buf.append(new String(b, off, len, StandardCharsets.UTF_8));
                        }
                    }
                });
            } catch (Exception ignored) {
            }
        }, "datadir-holder-pump");
        pump.setDaemon(true);
        pump.start();
        return pump;
    }

    private static String snapshot(StringBuilder buf) {
        synchronized (buf) {
            return buf.toString();
        }
    }

    private static String read(Process process, int timeoutSeconds) throws Exception {
        StringBuilder buf = new StringBuilder();
        Thread pump = pump(process, buf);
        process.waitFor(timeoutSeconds, TimeUnit.SECONDS);
        pump.join(2_000);
        return snapshot(buf);
    }

    private static void deleteTree(Path root) {
        try {
            if (!Files.exists(root)) {
                return;
            }
            try (var walk = Files.walk(root)) {
                walk.sorted(Comparator.reverseOrder()).forEach(path -> {
                    try {
                        Files.deleteIfExists(path);
                    } catch (Exception ignored) {
                    }
                });
            }
        } catch (Exception ignored) {
        }
    }

    private static final class Outcome {
        final int code;
        final String output;

        Outcome(int code, String output) {
            this.code = code;
            this.output = output;
        }
    }
}

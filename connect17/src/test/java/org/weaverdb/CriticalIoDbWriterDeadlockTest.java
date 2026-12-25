/*-------------------------------------------------------------------------
 *
 * Regression tests for DBWriter / CriticalIO hold deadlock (issue #30).
 *
 * Drives the native weaver_dbwriter_cio_test helper across all write-group
 * state paths where cart->cioHolds > 0 previously deadlocked DBWriter holding
 * cart->checkpoint, and verifies PRIMED preservation, CriticalIORelease()
 * wakeup signaling, and FlushAllDirtyBuffers() responsiveness.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.TimeUnit;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.Timeout;

public class CriticalIoDbWriterDeadlockTest {

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void readyWithZeroWaitTimeoutDoesNotDeadlock() throws Exception {
        runCase("ready_waittime_zero");
    }

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void readyUnfriendlyWakesOnCriticalIoRelease() throws Exception {
        runCase("ready_unfriendly_signal");
    }

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void primedPreservesStateAndWakesOnCriticalIoRelease() throws Exception {
        runCase("primed_preserves_state_and_signals");
    }

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void flushAllDirtyBuffersWhileWaitingOnCriticalIo() throws Exception {
        runCase("flush_while_waiting_cio");
    }

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void primedWithZeroSyncTimeoutDoesNotDeadlock() throws Exception {
        runCase("primed_synctimeout_zero");
    }

    private static void runCase(String testCase) throws Exception {
        Path repoRoot = Path.of(System.getProperty("weaver.repo.root",
                Path.of(System.getProperty("user.dir")).toAbsolutePath().getParent().toString()));
        Path weaverEngine = repoRoot.resolve("build_test/weaver");
        Path bin = weaverEngine.resolve("bin/weaver_dbwriter_cio_test");
        Path initdbBin = weaverEngine.resolve("bin/initdb");
        Assertions.assertTrue(Files.isExecutable(bin),
                "build_test/weaver missing weaver_dbwriter_cio_test; run: cmake --build build_test --target weaverdb");
        Assertions.assertTrue(Files.isExecutable(initdbBin),
                "build_test/weaver missing initdb; run: cmake --build build_test --target weaverdb");

        Path datadir = Files.createTempDirectory("weaver-cio-" + testCase + "-");
        boolean failed = true;
        try {
            initdb(weaverEngine, datadir);
            ProcessBuilder pb = new ProcessBuilder(bin.toString(), "-D", datadir.toString(), testCase);
            pb.environment().put("LD_LIBRARY_PATH", libraryPath(weaverEngine));
            pb.redirectErrorStream(true);
            Process process = pb.start();
            String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
            Assertions.assertTrue(process.waitFor(30, TimeUnit.SECONDS),
                    "weaver_dbwriter_cio_test " + testCase + " timed out:\n" + output);
            Assertions.assertEquals(0, process.exitValue(),
                    "weaver_dbwriter_cio_test " + testCase + " failed:\n" + output);
            failed = false;
        } finally {
            if (!failed) {
                deleteTree(datadir);
            } else {
                System.err.println("keeping datadir " + datadir);
            }
        }
    }

    private static void initdb(Path weaverEngine, Path datadir) throws Exception {
        ProcessBuilder pb = new ProcessBuilder(weaverEngine.resolve("bin/initdb").toString(), "-D", datadir.toString());
        pb.environment().put("LD_LIBRARY_PATH", libraryPath(weaverEngine));
        pb.redirectErrorStream(true);
        Process process = pb.start();
        String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        Assertions.assertTrue(process.waitFor(60, TimeUnit.SECONDS), "initdb timed out");
        Assertions.assertEquals(0, process.exitValue(), "initdb failed:\n" + output);
    }

    private static String libraryPath(Path weaverEngine) {
        String lib = weaverEngine.resolve("lib").toString();
        String existing = System.getenv("LD_LIBRARY_PATH");
        if (existing == null || existing.isEmpty()) {
            return lib;
        }
        return lib + ":" + existing;
    }

    private static void deleteTree(Path root) throws IOException {
        if (!Files.exists(root)) {
            return;
        }
        try (var walk = Files.walk(root)) {
            walk.sorted((a, b) -> b.compareTo(a)).forEach(path -> {
                try {
                    Files.deleteIfExists(path);
                } catch (IOException e) {
                    throw new RuntimeException(e);
                }
            });
        }
    }
}

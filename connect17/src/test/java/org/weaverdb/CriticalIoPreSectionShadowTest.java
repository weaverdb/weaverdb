/*-------------------------------------------------------------------------
 *
 * Regression test for CriticalIO pre-section buffer mutations (issue #34).
 *
 * Drives weaver_dbwriter_cio_test pre_section_shadow_capture to verify that
 * heap_mark4update, heap_update, heap_delete, sequence updates, and
 * catalog in-place updates capture the unmodified pre-image in bufHdr->shadow at
 * pinned_generation before mutating bufHdr->data, and that AdvanceBufferIO
 * produces a valid checksummed shadow page.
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

public class CriticalIoPreSectionShadowTest {

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void preSectionMutationsCaptureShadowPreImage() throws Exception {
        runCase("pre_section_shadow_capture");
    }

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void advanceBufferWaitsForWriteLock() throws Exception {
        runCase("advance_buffer_locking");
    }

    @Test
    @Timeout(value = 1, unit = TimeUnit.MINUTES)
    public void softwareCowFreezesOnWriteLock() throws Exception {
        runCase("software_cow_read_vs_write");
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
            ProcessBuilder pb = new ProcessBuilder(
                    bin.toString(), "-D", datadir.toString(), testCase);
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

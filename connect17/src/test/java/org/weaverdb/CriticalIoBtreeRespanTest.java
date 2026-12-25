/*-------------------------------------------------------------------------
 *
 * Regression tests for CriticalIO framing in lazy_respan_blobs (issue #35)
 * and multi-page B-tree operations at depth 0 (issue #36):
 *   - _bt_tryroot() via _bt_wait_unique() on an empty unique index
 *   - btbuild() with fastindexbuild=false under a small buffer pool
 *   - _bt_processqueue() with a deferred unique index under a small buffer pool
 *   - _bt_reap() 3-page unlink and _bt_fixroot() at depth 0
 *   - lazy_respan_blobs() with multi-segment blobs under a small buffer pool
 *
 * Drives weaver_dbwriter_cio_test with trace_index=true and buffers=64 so
 * any unframed multi-page B-tree write, torn split cart, or buffer-pool
 * exhaustion from overly broad CriticalIO sections fails the test.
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

public class CriticalIoBtreeRespanTest {

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void btreeEmptyUniqueRootFramesRootAndMeta() throws Exception {
        runCase("btree_empty_unique_root", false);
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void btreeSlowBuildSmallPoolNoTornCartOrBufferExhaustion() throws Exception {
        runCase("btree_slow_build_small_pool", false);
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void btreeDeferredQueueSmallPoolNoTornCartOrBufferExhaustion() throws Exception {
        runCase("btree_deferred_queue_small_pool", false);
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void btreeReapUnlinkAndFixrootFramedAtDepthZero() throws Exception {
        runCase("btree_reap_unlink", false);
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void lazyRespanBlobsSmallPoolStaysPairedAndBounded() throws Exception {
        runCase("lazy_respan_blobs_small_pool", true);
    }

    private static void runCase(String testCase, boolean allowPipelineBlobDepth0) throws Exception {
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
            Assertions.assertTrue(process.waitFor(60, TimeUnit.SECONDS),
                    "weaver_dbwriter_cio_test " + testCase + " timed out:\n" + output);
            Assertions.assertEquals(0, process.exitValue(),
                    "weaver_dbwriter_cio_test " + testCase + " failed:\n" + output);
            Assertions.assertFalse(output.contains("TORN_CART"),
                    "TORN_CART observed in " + testCase + ":\n" + output);
            assertNoUnexpectedCriticalIoWarnings(testCase, output, allowPipelineBlobDepth0);
            failed = false;
        } finally {
            if (!failed) {
                deleteTree(datadir);
            } else {
                System.err.println("keeping datadir " + datadir);
            }
        }
    }

    private static void assertNoUnexpectedCriticalIoWarnings(
            String testCase, String output, boolean allowPipelineBlobDepth0) {
        for (String line : output.split("\n")) {
            if (!line.contains("CriticalIO depth")) {
                continue;
            }
            /*
             * Pipelined blob segment writes in write_pipeline_segment_blob
             * are tracked separately under issue #38.
             */
            if (allowPipelineBlobDepth0 && line.contains("writing cio_blob_t")) {
                continue;
            }
            Assertions.fail("Unexpected CriticalIO warning in " + testCase + ": " + line);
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

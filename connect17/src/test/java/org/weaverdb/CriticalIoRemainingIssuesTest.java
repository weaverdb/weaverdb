/*-------------------------------------------------------------------------
 *
 * Regression tests for remaining CriticalIO framing issues (#37, #38, #39, #40):
 *   - pgvector HNSW build, on-disk insert, and vacuum (including separate
 *     element/neighbor pages in MarkDeleted) under buffers=64 (issue #37)
 *   - pgvector IVFFlat multi-page list build, multi-page list header build,
 *     on-disk page append insert, and vacuum under buffers=64 (issue #37)
 *   - pipelined blob segment writes and tail forward-pointer updates in
 *     write_pipeline_segment_blob under buffers=64 (issue #38)
 *   - full VACUUM heap compaction (vc_scanheap, vc_repair_frag, vc_vacheap)
 *     and weaver_class / weaver_attribute / weaver_statistic stats updates
 *     (vc_updstats) under buffers=64 (issue #39)
 *   - CREATE SCHEMA, multi-parent INHERITS (weaver_ipl), and multi-page
 *     CLUSTER (rebuildheap) under buffers=64 (issue #40)
 *
 * Drives weaver_dbwriter_cio_test with trace_index=true and buffers=64 so
 * any unframed multi-page write, CriticalIO depth warning, torn cart, or
 * buffer-pool exhaustion from unbounded CriticalIO sections fails the test.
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

public class CriticalIoRemainingIssuesTest {

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void pgvectorHnswSmallPoolBoundedAndFramed() throws Exception {
        runCase("pgvector_hnsw_small_pool");
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void pgvectorIvfflatSmallPoolBoundedAndFramed() throws Exception {
        runCase("pgvector_ivfflat_small_pool");
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void pipelineBlobWritesSmallPoolFramed() throws Exception {
        runCase("pipeline_blob_writes_small_pool");
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void fullVacuumCompactionAndStatsFramed() throws Exception {
        runCase("full_vacuum_compaction_and_stats");
    }

    @Test
    @Timeout(value = 2, unit = TimeUnit.MINUTES)
    public void catalogSchemaInheritAndClusterFramed() throws Exception {
        runCase("catalog_schema_inherit_cluster");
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
            Assertions.assertTrue(process.waitFor(90, TimeUnit.SECONDS),
                    "weaver_dbwriter_cio_test " + testCase + " timed out:\n" + output);
            Assertions.assertEquals(0, process.exitValue(),
                    "weaver_dbwriter_cio_test " + testCase + " failed:\n" + output);
            Assertions.assertFalse(output.contains("TORN_CART"),
                    "TORN_CART observed in " + testCase + ":\n" + output);
            for (String line : output.split("\n")) {
                if (line.contains("CriticalIO depth")) {
                    Assertions.fail("Unexpected CriticalIO warning in " + testCase + ": " + line);
                }
            }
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

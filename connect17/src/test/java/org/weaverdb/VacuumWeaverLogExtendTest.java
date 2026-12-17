/*-------------------------------------------------------------------------
 *
 *
 * Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 * All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.Timeout;

/**
 * Database vacuum records a transaction low water mark. The next engine
 * start truncates weaver_log to the page that holds that mark. Later
 * weaver_variable reservations must extend weaver_log again, and rows committed
 * on both sides of the truncate must stay visible.
 *
 * Each SQL step is a new weaver_embed_sql process. VacuumTransactionLog
 * runs only while that process starts the engine.
 */
public class VacuumWeaverLogExtendTest {

    private static final int BLCKSZ = 8192;
    private static final int STATUS_PER_BLOCK = BLCKSZ * 4;
    private static final Pattern ID = Pattern.compile("id = \"(\\d+)\"");

    @Test
    @Timeout(value = 4, unit = TimeUnit.MINUTES)
    public void pruneTruncateThenReservationExtendsLog() throws Exception {
        Path repoRoot = Path.of(System.getProperty("weaver.repo.root",
                Path.of(System.getProperty("user.dir")).toAbsolutePath().getParent().toString()));
        Path weaver_engine = repoRoot.resolve("build_test/weaver");
        Assertions.assertTrue(Files.isExecutable(weaver_engine.resolve("bin/weaver_embed_sql")),
                "build_test/weaver missing weaver_embed_sql; run: cmake --build build_test --target weaverdb");
        Assertions.assertTrue(Files.isExecutable(weaver_engine.resolve("bin/initdb")),
                "build_test/weaver missing initdb; run: cmake --build build_test --target weaverdb");

        Path datadir = Files.createTempDirectory("weaver-vaclog-");
        boolean failed = true;
        try {
            initdb(weaver_engine, datadir);
            sql(weaver_engine, datadir, "create table vac_mark (id int4);\ninsert into vac_mark values (1);\n");

            sql(weaver_engine, datadir, repeatSelect(70000) + "insert into vac_mark values (2);\nset prune system;\n");
            long grown = pgLogSize(datadir);
            Assertions.assertTrue(grown > BLCKSZ,
                    "weaver_log should grow past one block before vacuum truncates it, size=" + grown);

            Header before = readHeader(datadir);
            Assertions.assertTrue(before.lowWater / STATUS_PER_BLOCK > before.baseline / STATUS_PER_BLOCK,
                    "prune should record a low water on a later weaver_log block, baseline="
                            + before.baseline + " low=" + before.lowWater);

            String afterTruncate = sql(weaver_engine, datadir,
                    "select id from vac_mark order by id;\n"
                            + "insert into vac_mark values (3);\n"
                            + "select id from vac_mark order by id;\n");
            Assertions.assertEquals(BLCKSZ, pgLogSize(datadir),
                    "engine start after prune should truncate weaver_log to one block");
            Header truncated = readHeader(datadir);
            Assertions.assertEquals(before.lowWater, truncated.baseline,
                    "truncate should raise the weaver_log baseline to the pruned low water");
            Assertions.assertEquals(List.of(1, 2, 1, 2, 3), ids(afterTruncate),
                    "rows committed before the truncate, and the insert after it, must stay visible");

            String extended = sql(weaver_engine, datadir, repeatSelect(40000)
                    + "insert into vac_mark values (4);\n"
                    + "select id from vac_mark order by id;\n");
            long extendedSize = pgLogSize(datadir);
            Assertions.assertTrue(extendedSize > BLCKSZ,
                    "a later weaver_variable reservation should extend the truncated weaver_log, size=" + extendedSize);
            Assertions.assertEquals(List.of(1, 2, 3, 4), ids(extended),
                    "the commit written after weaver_log was extended must be visible");

            String restarted = sql(weaver_engine, datadir, "select id from vac_mark order by id;\n");
            Assertions.assertEquals(List.of(1, 2, 3, 4), ids(restarted),
                    "rows written after the truncate must survive the next engine start");

            sql(weaver_engine, datadir, repeatSelect(70000) + "insert into vac_mark values (5);\nset prune system;\n");
            Header second = readHeader(datadir);
            Assertions.assertTrue(second.lowWater / STATUS_PER_BLOCK > second.baseline / STATUS_PER_BLOCK,
                    "second prune should again record a low water past the current baseline");

            String truncatedAgain = sql(weaver_engine, datadir, "select id from vac_mark order by id;\n");
            Assertions.assertEquals(BLCKSZ, pgLogSize(datadir),
                    "engine start after the second prune should truncate weaver_log again");
            Assertions.assertEquals(List.of(1, 2, 3, 4, 5), ids(truncatedAgain),
                    "rows committed across the first truncate and later extend must survive the second truncate");
            failed = false;
        } finally {
            if (!failed) {
                deleteTree(datadir);
            } else {
                System.err.println("keeping datadir " + datadir);
            }
        }
    }

    private static String repeatSelect(int count) {
        StringBuilder sql = new StringBuilder(count * 10);
        for (int i = 0; i < count; i++) {
            sql.append("select 1;\n");
        }
        return sql.toString();
    }

    private static void initdb(Path weaver_engine, Path datadir) throws Exception {
        ProcessBuilder pb = new ProcessBuilder(weaver_engine.resolve("bin/initdb").toString(), "-D", datadir.toString());
        pb.environment().put("LD_LIBRARY_PATH", libraryPath(weaver_engine));
        pb.redirectErrorStream(true);
        Process process = pb.start();
        String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        Assertions.assertTrue(process.waitFor(60, TimeUnit.SECONDS), "initdb timed out");
        Assertions.assertEquals(0, process.exitValue(), "initdb failed:\n" + output);
    }

    private static String sql(Path weaver_engine, Path datadir, String statements) throws Exception {
        Path script = Files.createTempFile(datadir, "sql-", ".sql");
        Files.writeString(script, statements);
        ProcessBuilder pb = new ProcessBuilder(
                weaver_engine.resolve("bin/weaver_embed_sql").toString(),
                "-D", datadir.toString(),
                "template1");
        pb.environment().put("LD_LIBRARY_PATH", libraryPath(weaver_engine));
        pb.redirectInput(script.toFile());
        pb.redirectErrorStream(true);
        Process process = pb.start();
        String output = new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        Assertions.assertTrue(process.waitFor(3, TimeUnit.MINUTES), "weaver_embed_sql timed out:\n" + tail(output));
        Assertions.assertEquals(0, process.exitValue(), "weaver_embed_sql failed:\n" + tail(output));
        Assertions.assertFalse(output.contains("ERROR:"), "SQL error:\n" + tail(output));
        Assertions.assertFalse(output.contains("FATAL"), "engine fatal:\n" + tail(output));
        Assertions.assertFalse(output.contains("bad buffer"), "transaction log read failed:\n" + tail(output));
        Assertions.assertFalse(output.contains("cannot extend"), "weaver_log extend failed:\n" + tail(output));
        return output;
    }

    private static String libraryPath(Path weaver_engine) {
        String lib = weaver_engine.resolve("lib").toString();
        String existing = System.getenv("LD_LIBRARY_PATH");
        if (existing == null || existing.isEmpty()) {
            return lib;
        }
        return lib + ":" + existing;
    }

    private static long pgLogSize(Path datadir) throws IOException {
        return Files.size(datadir.resolve("weaver_log"));
    }

    private static Header readHeader(Path datadir) throws IOException {
        byte[] variable = Files.readAllBytes(datadir.resolve("weaver_variable"));
        Assertions.assertTrue(variable.length >= BLCKSZ * 2, "weaver_variable is shorter than two blocks");
        ByteBuffer header = ByteBuffer.wrap(variable).order(ByteOrder.LITTLE_ENDIAN);
        Header parsed = new Header();
        parsed.baseline = header.getLong(BLCKSZ);
        parsed.lowWater = header.getLong(BLCKSZ + 32);
        return parsed;
    }

    private static List<Integer> ids(String output) {
        List<Integer> ids = new ArrayList<>();
        Matcher matcher = ID.matcher(output);
        while (matcher.find()) {
            ids.add(Integer.parseInt(matcher.group(1)));
        }
        return ids;
    }

    private static String tail(String output) {
        if (output.length() <= 4000) {
            return output;
        }
        return output.substring(output.length() - 4000);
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

    private static final class Header {
        long baseline;
        long lowWater;
    }
}

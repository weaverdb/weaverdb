package org.weaverdb;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.extension.ExtendWith;

/**
 * JNI {@code close()} used to write the connection manager after
 * {@code WDestroyConnection} freed it. These cases keep that path honest
 * in-process and in a child JVM whose exit status survives a native abort.
 */
@ExtendWith(InstallNative.class)
public class JniCloseTest {

    @Test
    public void closeExecuteHelperAndRepeatedCycles() throws Exception {
        try (DBReference conn = DBReference.connect("template1")) {
            Assertions.assertTrue(conn.getClass().getName().contains("BaseWeaverConnection"),
                    conn.getClass().getName());
            try (Statement s = conn.statement("select 1")) {
                Output<Integer> out = s.linkOutput(1, Integer.class);
                s.execute();
                Assertions.assertTrue(s.fetch());
                Assertions.assertEquals(1, out.get());
            }
        }
        for (int i = 0; i < 20; i++) {
            DBReference conn = DBReference.connect("template1");
            conn.close();
            conn.close();
            Assertions.assertFalse(conn.isValid());
            conn.cancel();
        }
        try (DBReference conn = DBReference.connect("template1")) {
            DBReference helper = conn.helper();
            helper.close();
            Assertions.assertFalse(helper.isValid());
        }
    }

    @Test
    public void childJvmSurvivesClose() throws Exception {
        Path root = Path.of(System.getProperty("weaver.repo.root", "..")).toAbsolutePath().normalize();
        NativeBuild.assertCurrent(root);
        Path work = Files.createTempDirectory("weaver-jni-close-");
        Path data = work.resolve("data");
        try {
            NativeBuild.initdb(root.resolve("build_test/weaver/bin/initdb"), data, 60);
            Outcome out = runChild(root, data, 90);
            Assertions.assertEquals(0, out.code,
                    "JNI close aborted or failed the child JVM\n" + out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD close-once ok"), out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD execute-then-close ok"), out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD helper-close ok"), out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD after-close calls ok"), out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD foreign-close ok"), out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD churn rounds=80"), out.output);
            Assertions.assertTrue(out.output.contains("JVM ALIVE"), out.output);
            Assertions.assertTrue(out.output.contains("CLOSE CHILD done"), out.output);
        } finally {
            deleteTree(work);
        }
    }

    private static Outcome runChild(Path root, Path data, int timeoutSeconds) throws Exception {
        Path lib = root.resolve("build_test/weaver/lib");
        List<String> cmd = new ArrayList<>();
        cmd.add(Path.of(System.getProperty("java.home"), "bin", "java").toString());
        cmd.add("--enable-native-access=ALL-UNNAMED");
        cmd.add("-Djava.library.path=" + lib);
        cmd.add("-cp");
        cmd.add(System.getProperty("java.class.path"));
        cmd.add("org.weaverdb.JniCloseChild");
        cmd.add("jni");
        cmd.add(data.toString());
        ProcessBuilder pb = new ProcessBuilder(cmd);
        pb.environment().put("LD_LIBRARY_PATH", lib.toString());
        /* glibc abort on heap damage so a regression cannot exit 0. */
        pb.environment().put("MALLOC_CHECK_", "3");
        pb.redirectErrorStream(true);
        Process child = pb.start();
        String output = read(child, timeoutSeconds);
        int code;
        if (child.isAlive()) {
            child.destroyForcibly();
            child.waitFor(5, TimeUnit.SECONDS);
            code = 4;
            output = output + "\nclose child timed out";
        } else {
            code = child.exitValue();
        }
        return new Outcome(code, output);
    }

    private static String read(Process process, int timeoutSeconds) throws Exception {
        ByteArrayOutputStream buf = new ByteArrayOutputStream();
        Thread pump = new Thread(() -> {
            try (InputStream in = process.getInputStream()) {
                in.transferTo(buf);
            } catch (Exception ignored) {
            }
        }, "jni-close-pump");
        pump.start();
        process.waitFor(timeoutSeconds, TimeUnit.SECONDS);
        pump.join(2_000);
        return buf.toString(StandardCharsets.UTF_8);
    }

    private static void deleteTree(Path root) throws Exception {
        if (!Files.exists(root)) {
            return;
        }
        try (var walk = Files.walk(root)) {
            walk.sorted((a, b) -> b.compareTo(a)).forEach(path -> {
                try {
                    Files.deleteIfExists(path);
                } catch (Exception ignored) {
                }
            });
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

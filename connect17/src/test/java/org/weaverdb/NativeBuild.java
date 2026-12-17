package org.weaverdb;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.concurrent.TimeUnit;

/**
 * The battle tests run whatever weaverdb and libweaver are already in
 * build_test/weaver. Gradle writes BUILD_COMMIT after it builds those
 * binaries, and initdb is killed if it does not finish.
 */
public final class NativeBuild {

    private NativeBuild() {
    }

    public static void assertCurrent(Path repo) throws Exception {
        Path stamp = repo.resolve("build_test/weaver/BUILD_COMMIT");
        if (!Files.isRegularFile(stamp)) {
            throw new IllegalStateException("missing " + stamp
                    + "; build weaver and weaverdb before running tests");
        }
        String built = Files.readString(stamp).trim();
        String head = gitHead(repo);
        if (!built.equals(head)) {
            throw new IllegalStateException("native build " + built
                    + " does not match HEAD " + head
                    + "; rebuild build_test/weaver before running tests");
        }
    }

    /**
     * initdb in its own session, so a bootstrap spin can be killed with
     * the weaverdb child instead of being waited on forever.
     */
    public static void initdb(Path initdb, Path data, int timeoutSeconds) throws Exception {
        ProcessBuilder init = new ProcessBuilder(sessionCommand(initdb, data));
        init.redirectErrorStream(true);
        Process proc = init.start();
        String output = read(proc, timeoutSeconds);
        if (proc.isAlive()) {
            killGroup(proc.pid());
            proc.destroyForcibly();
            proc.waitFor(5, TimeUnit.SECONDS);
            throw new IllegalStateException("initdb timed out\n" + output);
        }
        int rc = proc.exitValue();
        if (rc != 0) {
            throw new IllegalStateException("initdb failed " + rc + "\n" + output);
        }
    }

    private static String gitHead(Path repo) throws Exception {
        Process proc = new ProcessBuilder("git", "-C", repo.toString(), "rev-parse", "HEAD").start();
        String head = read(proc, 10).trim();
        if (!proc.waitFor(5, TimeUnit.SECONDS) || proc.exitValue() != 0 || head.isEmpty()) {
            throw new IllegalStateException("git rev-parse HEAD failed in " + repo);
        }
        return head;
    }

    /**
     * Linux has setsid(1). macOS does not; /usr/bin/perl is on the base
     * system. setsid(2) runs only when this process is not already a group
     * leader, then exec keeps that pid as the leader killGroup signals.
     */
    private static List<String> sessionCommand(Path initdb, Path data) {
        String bin = initdb.toString();
        String dir = data.toString();
        if (onPath("setsid")) {
            return List.of("setsid", bin, "-D", dir);
        }
        if (!Files.isExecutable(Path.of("/usr/bin/perl"))) {
            throw new IllegalStateException("initdb needs setsid or /usr/bin/perl to start in its own process group");
        }
        return List.of("/usr/bin/perl", "-e",
                "use POSIX qw(setsid); if (getpgrp() != $$) { setsid() or die \"setsid: $!\"; } exec @ARGV or die \"exec: $!\";",
                bin, "-D", dir);
    }

    private static boolean onPath(String name) {
        String path = System.getenv("PATH");
        if (path == null) {
            return false;
        }
        for (String dir : path.split(File.pathSeparator)) {
            if (!dir.isEmpty() && Files.isExecutable(Path.of(dir, name))) {
                return true;
            }
        }
        return false;
    }

    private static void killGroup(long pid) throws Exception {
        new ProcessBuilder("kill", "-KILL", "--", "-" + pid).start().waitFor(2, TimeUnit.SECONDS);
    }

    private static String read(Process process, int timeoutSeconds) throws Exception {
        ByteArrayOutputStream buf = new ByteArrayOutputStream();
        Thread pump = new Thread(() -> {
            try (InputStream in = process.getInputStream()) {
                in.transferTo(buf);
            } catch (Exception ignored) {
            }
        }, "native-build-pump");
        pump.setDaemon(true);
        pump.start();
        process.waitFor(timeoutSeconds, TimeUnit.SECONDS);
        pump.join(2_000);
        return buf.toString(StandardCharsets.UTF_8);
    }
}

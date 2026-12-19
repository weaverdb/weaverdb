package org.weaverdb;

import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.concurrent.TimeUnit;
import java.util.jar.JarFile;
import org.junit.jupiter.api.Assertions;

/**
 * Native loader cases that run in a child JVM with no {@code java.library.path}
 * for the CMake build and with {@code LD_LIBRARY_PATH} unset.
 */
public final class NativeLoadCases {

    private NativeLoadCases() {
    }

    public static void bundledFatJarQuery(String backend) throws Exception {
        Path fatJar = requiredFile("weaver.test.fat.jar");
        assertJarContainsNatives(fatJar);
        Path work = Files.createTempDirectory("weaver-native-fat-");
        try {
            Path cache = work.resolve("cache");
            Path data = work.resolve("data");
            initdb(data);
            Outcome out = run(backend, classpath(fatJar, extraBindingJar()), cache, null, "query", data, 60);
            assertQuery(out, "bundled");
            assertExtracted(cache, out);
        } finally {
            deleteTree(work);
        }
    }

    public static void explicitOverrideQuery(String backend) throws Exception {
        Path work = Files.createTempDirectory("weaver-native-override-");
        try {
            Path override = work.resolve("override");
            Files.createDirectories(override);
            copyBuildLibs(override);
            Path cache = work.resolve("cache");
            Path data = work.resolve("data");
            initdb(data);
            Path fatJar = requiredFile("weaver.test.fat.jar");
            Outcome out = run(backend, classpath(fatJar, extraBindingJar()), cache, override, "query", data, 60);
            assertQuery(out, "override");
            Assertions.assertTrue(out.output.contains(override.toAbsolutePath().toString()), out.output);
            Assertions.assertFalse(Files.exists(cache.resolve(NativeLoader.platformId())),
                    "override must not extract into the cache\n" + out.output);
        } finally {
            deleteTree(work);
        }
    }

    public static void concurrentAndRepeatedExtraction(String backend) throws Exception {
        Path fatJar = requiredFile("weaver.test.fat.jar");
        Path work = Files.createTempDirectory("weaver-native-concurrent-");
        try {
            Path cache = work.resolve("cache");
            Files.createDirectories(cache);
            int n = 4;
            List<Process> children = new ArrayList<>();
            for (int i = 0; i < n; i++) {
                children.add(start(backend, classpath(fatJar, extraBindingJar()), cache, null, "extract", null));
            }
            for (Process child : children) {
                Outcome out = finish(child, 60);
                Assertions.assertEquals(0, out.code, out.output);
                Assertions.assertTrue(out.output.contains("EXTRACT OK"), out.output);
                Assertions.assertTrue(out.output.contains("LOAD SOURCE bundled"), out.output);
            }
            Path extracted = extractedDir(cache);
            Assertions.assertTrue(Files.isRegularFile(extracted.resolve(NativeLoader.mappedName("weaver"))),
                    "missing extracted libweaver in " + extracted);
            long firstSize = Files.size(extracted.resolve(NativeLoader.mappedName("weaver")));

            Outcome again = run(backend, classpath(fatJar, extraBindingJar()), cache, null, "extract", null, 60);
            Assertions.assertEquals(0, again.code, again.output);
            Assertions.assertTrue(again.output.contains("EXTRACT OK"), again.output);
            Assertions.assertEquals(firstSize, Files.size(extracted.resolve(NativeLoader.mappedName("weaver"))));
        } finally {
            deleteTree(work);
        }
    }

    public static void classifierJarQuery(String backend) throws Exception {
        Path classifier = requiredFile("weaver.test.classifier.jar");
        assertJarContainsNatives(classifier);
        Path work = Files.createTempDirectory("weaver-native-classifier-");
        try {
            Path services = work.resolve("services");
            copyServices(services);
            Path cache = work.resolve("cache");
            Path data = work.resolve("data");
            initdb(data);
            List<Path> cp = new ArrayList<>();
            cp.add(classifier);
            cp.addAll(connect17Classes());
            cp.add(services);
            Path binding = extraBindingJar();
            if (binding != null) {
                cp.add(binding);
            }
            Outcome out = run(backend, cp, cache, null, "query", data, 60);
            assertQuery(out, "bundled");
            assertExtracted(cache, out);
        } finally {
            deleteTree(work);
        }
    }

    public static void classifierJarOnModulePath(String backend) throws Exception {
        Path classifier = requiredFile("weaver.test.classifier.jar");
        Path work = Files.createTempDirectory("weaver-native-classifier-jpms-");
        try {
            Path services = work.resolve("services");
            copyServices(services);
            Path cache = work.resolve("cache");
            Path data = work.resolve("data");
            initdb(data);
            List<String> cmd = baseCommand(backend, cache, null);
            cmd.set(1, "--enable-native-access=ALL-UNNAMED");
            cmd.add("--module-path");
            cmd.add(classifier.toString());
            cmd.add("--add-modules");
            cmd.add("ALL-MODULE-PATH");
            cmd.add("-cp");
            StringBuilder cp = new StringBuilder();
            for (Path path : connect17Classes()) {
                if (cp.length() > 0) {
                    cp.append(java.io.File.pathSeparator);
                }
                cp.append(path.toAbsolutePath());
            }
            cp.append(java.io.File.pathSeparator).append(services.toAbsolutePath());
            Path binding = extraBindingJar();
            if (binding != null) {
                cp.append(java.io.File.pathSeparator).append(binding.toAbsolutePath());
            }
            cp.append(java.io.File.pathSeparator).append(testClasses());
            cmd.add(cp.toString());
            cmd.add("org.weaverdb.loaderchild.NativeLoadChild");
            cmd.add("query");
            cmd.add(data.toString());
            Outcome out = exec(cmd, 60);
            assertQuery(out, "bundled");
            assertExtracted(cache, out);
        } finally {
            deleteTree(work);
        }
    }

    public static void fatJarOnModulePath(String backend) throws Exception {
        if (!"jni".equals(backend)) {
            return;
        }
        Path fatJar = requiredFile("weaver.test.fat.jar");
        Path work = Files.createTempDirectory("weaver-native-jpms-");
        try {
            Path cache = work.resolve("cache");
            Path data = work.resolve("data");
            initdb(data);
            List<String> cmd = baseCommand(backend, cache, null);
            cmd.add("--module-path");
            cmd.add(fatJar.toString());
            cmd.add("--add-modules");
            cmd.add("org.weaverdb");
            cmd.add("-cp");
            cmd.add(testClasses().toString());
            cmd.add("org.weaverdb.loaderchild.NativeLoadChild");
            cmd.add("query");
            cmd.add(data.toString());
            Outcome out = exec(cmd, 60);
            assertQuery(out, "bundled");
            assertExtracted(cache, out);
        } finally {
            deleteTree(work);
        }
    }

    private static void assertQuery(Outcome out, String source) {
        Assertions.assertEquals(0, out.code, "child JVM failed\n" + out.output);
        Assertions.assertTrue(out.output.contains("QUERY OK 1"), out.output);
        Assertions.assertTrue(out.output.contains("JVM ALIVE"), out.output);
        Assertions.assertTrue(out.output.contains("LOAD SOURCE " + source), out.output);
        Assertions.assertFalse(out.output.contains("java.library.path="
                + repo().resolve("build_test/weaver/lib")), out.output);
    }

    private static void assertExtracted(Path cache, Outcome out) throws Exception {
        Path extracted = extractedDir(cache);
        Path engine = extracted.resolve(NativeLoader.mappedName("weaver"));
        Assertions.assertTrue(Files.isRegularFile(engine), "expected extracted " + engine + "\n" + out.output);
        Assertions.assertTrue(out.output.contains(engine.toAbsolutePath().toString()), out.output);
        if (!WeaverRuntime.factory().requiresForeignMemory()
                && System.getProperty("weaver.test.force.ffm") == null) {
            /* Child backend is selected independently; JNI children print a JNI path. */
        }
        if (out.output.contains("JNI PATH ") && !out.output.contains("JNI PATH null")) {
            Path jni = extracted.resolve(NativeLoader.mappedName("weaver_jni"));
            Assertions.assertTrue(Files.isRegularFile(jni), "expected extracted " + jni + "\n" + out.output);
        }
    }

    private static Path extractedDir(Path cache) throws Exception {
        String version = rootProjectVersion();
        return cache.resolve(version).resolve(NativeLoader.platformId());
    }

    private static String rootProjectVersion() throws Exception {
        Path fatJar = requiredFile("weaver.test.fat.jar");
        try (JarFile jar = new JarFile(fatJar.toFile())) {
            var entry = jar.getJarEntry("org/weaverdb/natives/VERSION");
            Assertions.assertNotNull(entry, "fat jar missing natives VERSION");
            try (InputStream in = jar.getInputStream(entry)) {
                return new String(in.readAllBytes(), StandardCharsets.UTF_8).trim();
            }
        }
    }

    private static void assertJarContainsNatives(Path jarPath) throws Exception {
        String platform = NativeLoader.platformId();
        String engine = "org/weaverdb/natives/" + platform + "/" + NativeLoader.mappedName("weaver");
        String jni = "org/weaverdb/natives/" + platform + "/" + NativeLoader.mappedName("weaver_jni");
        try (JarFile jar = new JarFile(jarPath.toFile())) {
            Assertions.assertNotNull(jar.getJarEntry(engine), jarPath + " missing " + engine);
            Assertions.assertNotNull(jar.getJarEntry(jni), jarPath + " missing " + jni);
        }
    }

    private static List<Path> classpath(Path fatJar, Path bindingJar) {
        List<Path> cp = new ArrayList<>();
        cp.add(fatJar);
        if (bindingJar != null) {
            cp.add(bindingJar);
        }
        return cp;
    }

    private static Path extraBindingJar() {
        String connect21 = System.getProperty("weaver.test.connect21.jar");
        if (connect21 != null && !connect21.isBlank()) {
            return Path.of(connect21);
        }
        String connect25 = System.getProperty("weaver.test.connect25.jar");
        if (connect25 != null && !connect25.isBlank()) {
            return Path.of(connect25);
        }
        return null;
    }

    private static List<Path> connect17Classes() {
        List<Path> paths = new ArrayList<>();
        String classes = System.getProperty("weaver.test.connect17.classes");
        Assertions.assertNotNull(classes, "weaver.test.connect17.classes");
        for (String entry : classes.split(java.io.File.pathSeparator)) {
            if (!entry.isBlank()) {
                paths.add(Path.of(entry));
            }
        }
        return paths;
    }

    private static void copyServices(Path dest) throws Exception {
        Path resources = Path.of(requiredProperty("weaver.test.connect17.resources"));
        Path from = resources.resolve("META-INF/services/org.weaverdb.WeaverRuntimeFactory");
        Path to = dest.resolve("META-INF/services/org.weaverdb.WeaverRuntimeFactory");
        Files.createDirectories(to.getParent());
        Files.copy(from, to, StandardCopyOption.REPLACE_EXISTING);
    }

    private static void copyBuildLibs(Path dest) throws Exception {
        Path lib = repo().resolve("build_test/weaver/lib");
        Files.copy(lib.resolve(NativeLoader.mappedName("weaver")),
                dest.resolve(NativeLoader.mappedName("weaver")), StandardCopyOption.REPLACE_EXISTING);
        Files.copy(lib.resolve(NativeLoader.mappedName("weaver_jni")),
                dest.resolve(NativeLoader.mappedName("weaver_jni")), StandardCopyOption.REPLACE_EXISTING);
    }

    private static void initdb(Path data) throws Exception {
        NativeBuild.initdb(repo().resolve("build_test/weaver/bin/initdb"), data, 90);
    }

    private static Outcome run(
            String backend, List<Path> jars, Path cache, Path override, String mode, Path data, int timeout)
            throws Exception {
        return finish(start(backend, jars, cache, override, mode, data), timeout);
    }

    private static Process start(
            String backend, List<Path> jars, Path cache, Path override, String mode, Path data)
            throws Exception {
        List<String> cmd = baseCommand(backend, cache, override);
        cmd.add("-cp");
        cmd.add(joinClasspath(jars));
        cmd.add("org.weaverdb.loaderchild.NativeLoadChild");
        cmd.add(mode);
        if (data != null) {
            cmd.add(data.toString());
        }
        return launch(cmd);
    }

    private static List<String> baseCommand(String backend, Path cache, Path override) {
        List<String> cmd = new ArrayList<>();
        cmd.add(Path.of(System.getProperty("java.home"), "bin", "java").toString());
            cmd.add("--enable-native-access=org.weaverdb,ALL-UNNAMED");
        cmd.add("-Dweaver.native.backend=" + backend);
        cmd.add("-Dweaver.native.tmpdir=" + cache.toAbsolutePath());
        if (override != null) {
            cmd.add("-Dweaver.native.path=" + override.toAbsolutePath());
        }
        return cmd;
    }

    private static String joinClasspath(List<Path> jars) throws Exception {
        StringBuilder sb = new StringBuilder();
        for (Path path : jars) {
            if (sb.length() > 0) {
                sb.append(java.io.File.pathSeparator);
            }
            sb.append(path.toAbsolutePath());
        }
        sb.append(java.io.File.pathSeparator).append(testClasses());
        return sb.toString();
    }

    /**
     * Only the test output that contains {@link NativeLoadChild}. The parent
     * Gradle classpath also has main resources with bundled natives, which
     * would hide a classifier-jar load.
     */
    private static Path testClasses() {
        String configured = System.getProperty("weaver.test.child.classpath");
        if (configured != null && !configured.isBlank()) {
            return Path.of(configured);
        }
        try {
            return Path.of(org.weaverdb.loaderchild.NativeLoadChild.class
                    .getProtectionDomain().getCodeSource().getLocation().toURI());
        } catch (Exception e) {
            throw new IllegalStateException("cannot locate NativeLoadChild", e);
        }
    }

    private static Outcome exec(List<String> cmd, int timeoutSeconds) throws Exception {
        return finish(launch(cmd), timeoutSeconds);
    }

    private static Process launch(List<String> cmd) throws Exception {
        ProcessBuilder pb = new ProcessBuilder(cmd);
        pb.environment().remove("LD_LIBRARY_PATH");
        pb.environment().remove("DYLD_LIBRARY_PATH");
        pb.environment().remove("DYLD_FALLBACK_LIBRARY_PATH");
        pb.environment().remove("WEAVERDATA");
        pb.redirectErrorStream(true);
        return pb.start();
    }

    private static Outcome finish(Process child, int timeoutSeconds) throws Exception {
        String output = read(child, timeoutSeconds);
        int code;
        if (child.isAlive()) {
            child.destroyForcibly();
            child.waitFor(5, TimeUnit.SECONDS);
            code = 4;
            output = output + "\nnative-load child timed out";
        } else {
            code = child.exitValue();
        }
        return new Outcome(code, output);
    }

    private static String read(Process process, int timeoutSeconds) throws Exception {
        StringBuilder buf = new StringBuilder();
        Thread pump = new Thread(() -> {
            try (InputStream in = process.getInputStream()) {
                buf.append(new String(in.readAllBytes(), StandardCharsets.UTF_8));
            } catch (Exception ignored) {
            }
        }, "native-load-pump");
        pump.setDaemon(true);
        pump.start();
        process.waitFor(timeoutSeconds, TimeUnit.SECONDS);
        pump.join(2_000);
        synchronized (buf) {
            return buf.toString();
        }
    }

    private static Path repo() {
        return Path.of(System.getProperty("weaver.repo.root", "..")).toAbsolutePath().normalize();
    }

    private static Path requiredFile(String property) {
        Path path = Path.of(requiredProperty(property));
        Assertions.assertTrue(Files.isRegularFile(path), "missing " + property + "=" + path);
        return path;
    }

    private static String requiredProperty(String property) {
        String value = System.getProperty(property);
        Assertions.assertNotNull(value, "missing system property " + property);
        Assertions.assertFalse(value.isBlank(), "empty system property " + property);
        return value;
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

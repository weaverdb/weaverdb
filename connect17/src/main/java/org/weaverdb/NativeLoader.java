/*-------------------------------------------------------------------------
 *
 *	NativeLoader.java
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
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import java.util.Locale;
import java.util.Properties;
import java.util.concurrent.TimeUnit;

/**
 * Loads {@code libweaver} and, for the JNI binding, {@code libweaver_jni}.
 *
 * <p>Order:
 * <ol>
 *   <li>Explicit {@code weaver.native.path} (properties or system property),
 *       then {@code java.library.path} when the libraries are present there.</li>
 *   <li>Android: {@code System.loadLibrary}, matching the APK layout.</li>
 *   <li>Classifier-jar resources under
 *       {@code /org/weaverdb/natives/&lt;os&gt;-&lt;arch&gt;/} from
 *       {@code natives-&lt;os&gt;-&lt;arch&gt;}, extracted to a versioned cache
 *       directory. The main {@code weaver} jar is Java-only.</li>
 *   <li>{@code System.loadLibrary} fallback.</li>
 * </ol>
 *
 * <p>{@code libweaver} is always loaded before {@code libweaver_jni}. Both are
 * loaded by absolute path when a directory or cache copy is used, so the JNI
 * library resolves {@code libweaver} even if the CMake build {@code lib/}
 * directory is absent.
 */
public final class NativeLoader {

    /** Directory that already contains {@code libweaver} (and {@code libweaver_jni}). */
    public static final String PATH_PROPERTY = "weaver.native.path";

    /** Override for the extraction cache root. Default is {@code ~/.weaverdb/native}. */
    public static final String TMPDIR_PROPERTY = "weaver.native.tmpdir";

    static final String RESOURCE_ROOT = "org/weaverdb/natives/";

    private static final Object LOAD_LOCK = new Object();
    private static boolean engineLoaded;
    private static boolean jniLoaded;
    private static String loadedEnginePath;
    private static String loadedJniPath;
    private static String loadSource;

    private NativeLoader() {
    }

    /**
     * Load {@code libweaver} for the FFM binding.
     */
    public static void loadEngine(Properties props) {
        synchronized (LOAD_LOCK) {
            if (engineLoaded) {
                return;
            }
            load(props, false, defaultJniLibrary(props));
        }
    }

    /**
     * Load {@code libweaver} then {@code libweaver_jni} for the JNI binding.
     *
     * @param jniLibrary {@code System.loadLibrary} name, default {@code weaver_jni}
     */
    public static void loadJni(Properties props, String jniLibrary) {
        synchronized (LOAD_LOCK) {
            if (jniLoaded) {
                return;
            }
            String library = jniLibrary == null || jniLibrary.isBlank()
                    ? defaultJniLibrary(props)
                    : jniLibrary;
            load(props, true, library);
        }
    }

    /** Absolute path of the loaded {@code libweaver}, or {@code null} after {@code loadLibrary}. */
    public static String loadedEnginePath() {
        return loadedEnginePath;
    }

    /** Absolute path of the loaded {@code libweaver_jni}, or {@code null} after {@code loadLibrary}. */
    public static String loadedJniPath() {
        return loadedJniPath;
    }

    /**
     * How the libraries were found: {@code override}, {@code java.library.path},
     * {@code android}, {@code classifier}, or {@code loadLibrary}.
     */
    public static String loadSource() {
        return loadSource;
    }

    /**
     * Normalized platform id used in resource and cache paths, for example
     * {@code linux-x86_64}.
     */
    public static String platformId() {
        return platformId(System.getProperty("os.name", ""), System.getProperty("os.arch", ""));
    }

    static String platformId(String osName, String osArch) {
        String os = osName == null ? "" : osName.toLowerCase(Locale.ROOT);
        String arch = osArch == null ? "" : osArch.toLowerCase(Locale.ROOT);
        String osKey;
        if (os.contains("linux")) {
            osKey = "linux";
        } else if (os.contains("mac") || os.contains("darwin")) {
            osKey = "macos";
        } else if (os.contains("windows")) {
            osKey = "windows";
        } else {
            throw unsupportedPlatform(osName, osArch);
        }
        String archKey;
        if (arch.equals("amd64") || arch.equals("x86_64") || arch.equals("x86-64")) {
            archKey = "x86_64";
        } else if (arch.equals("aarch64") || arch.equals("arm64")) {
            archKey = "aarch64";
        } else {
            throw unsupportedPlatform(osName, osArch);
        }
        String id = osKey + "-" + archKey;
        if (!isSupportedPlatform(id)) {
            throw unsupportedPlatform(osName, osArch);
        }
        return id;
    }

    static boolean isSupportedPlatform(String platform) {
        return "linux-x86_64".equals(platform)
                || "linux-aarch64".equals(platform)
                || "macos-aarch64".equals(platform)
                || "windows-x86_64".equals(platform);
    }

    /**
     * Maven classifier that carries natives for {@code platform}, for example
     * {@code natives-linux-x86_64}.
     */
    public static String classifierFor(String platform) {
        return "natives-" + platform;
    }

    /** Classifier jar required on this JVM, for example {@code natives-linux-x86_64}. */
    public static String requiredClassifier() {
        return classifierFor(platformId());
    }

    static Path cacheDirectory(String version, String platform) throws IOException {
        Path root = cacheRoot();
        Path dir = root.resolve(sanitize(version)).resolve(platform);
        Files.createDirectories(dir);
        return dir;
    }

    private static void load(Properties props, boolean jni, String jniLibrary) {
        List<String> tried = new ArrayList<>();

        Path override = explicitDirectory(props);
        if (override != null) {
            tried.add(PATH_PROPERTY + "=" + override);
            if (tryLoadFromDirectory(override, jni, jniLibrary, "override")) {
                return;
            }
        }

        Path libraryPathDir = findOnJavaLibraryPath(jni, jniLibrary);
        if (libraryPathDir != null) {
            tried.add("java.library.path=" + libraryPathDir);
            if (tryLoadFromDirectory(libraryPathDir, jni, jniLibrary, "java.library.path")) {
                return;
            }
        } else {
            tried.add("java.library.path (libraries not present)");
        }

        if (WeaverRuntime.isAndroidRuntime()) {
            loadLibraryFallback(jni, jniLibrary, tried);
            loadSource = "android";
            markLoaded(jni);
            return;
        }

        UnsatisfiedLinkError classifierError = null;
        try {
            if (tryLoadClassifier(jni, jniLibrary, tried)) {
                return;
            }
        } catch (UnsatisfiedLinkError e) {
            classifierError = e;
        }

        try {
            loadLibraryFallback(jni, jniLibrary, tried);
            loadSource = "loadLibrary";
            markLoaded(jni);
        } catch (UnsatisfiedLinkError fallback) {
            UnsatisfiedLinkError error = new UnsatisfiedLinkError(
                    failureMessage(jni, tried, classifierError, fallback));
            error.addSuppressed(fallback);
            if (classifierError != null) {
                error.addSuppressed(classifierError);
            }
            throw error;
        }
    }

    private static boolean tryLoadFromDirectory(Path dir, boolean jni, String jniLibrary, String source) {
        Path engine = dir.resolve(mappedName("weaver"));
        if (!Files.isRegularFile(engine)) {
            return false;
        }
        Path jniLib = dir.resolve(jniFileName(jniLibrary));
        if (jni && !Files.isRegularFile(jniLib)) {
            return false;
        }
        loadAbsolute(engine);
        loadedEnginePath = engine.toAbsolutePath().normalize().toString();
        if (jni) {
            loadAbsolute(jniLib);
            loadedJniPath = jniLib.toAbsolutePath().normalize().toString();
        }
        loadSource = source;
        markLoaded(jni);
        return true;
    }

    private static boolean tryLoadClassifier(boolean jni, String jniLibrary, List<String> tried) {
        String platform;
        try {
            platform = platformId();
        } catch (UnsatisfiedLinkError e) {
            tried.add("classifier (" + e.getMessage() + ")");
            throw e;
        }
        String classifier = classifierFor(platform);
        String engineResource = RESOURCE_ROOT + platform + "/" + mappedName("weaver");
        String jniResource = RESOURCE_ROOT + platform + "/" + jniFileName(jniLibrary);
        tried.add("classifier " + classifier + " resource /" + engineResource);
        if (jni) {
            tried.add("classifier " + classifier + " resource /" + jniResource);
        }
        if (!hasResource(engineResource)
                || (jni && !hasResource(jniResource))) {
            tried.add("missing classifier jar " + classifier);
            return false;
        }

        Path cache;
        Path enginePath;
        Path jniPath = null;
        try {
            cache = cacheDirectory(nativeVersion(), platform);
            enginePath = extractLibrary(engineResource, cache.resolve(mappedName("weaver")));
            if (jni) {
                jniPath = extractLibrary(jniResource, cache.resolve(jniFileName(jniLibrary)));
            }
        } catch (IOException e) {
            UnsatisfiedLinkError error = new UnsatisfiedLinkError(
                    "Failed to extract WeaverDB native libraries from classifier "
                            + classifier + ": " + e.getMessage());
            error.initCause(e);
            throw error;
        }
        return tryLoadPaths(enginePath, jni ? jniPath : null, "classifier");
    }

    private static boolean tryLoadPaths(Path engine, Path jniLib, String source) {
        if (!Files.isRegularFile(engine)) {
            return false;
        }
        boolean jni = jniLib != null;
        if (jni && !Files.isRegularFile(jniLib)) {
            return false;
        }
        loadAbsolute(engine);
        loadedEnginePath = engine.toAbsolutePath().normalize().toString();
        if (jni) {
            loadAbsolute(jniLib);
            loadedJniPath = jniLib.toAbsolutePath().normalize().toString();
        }
        loadSource = source;
        markLoaded(jni);
        return true;
    }

    private static Path extractLibrary(String resource, Path dest) throws IOException {
        Path dir = dest.getParent();
        Files.createDirectories(dir);
        Path lockFile = dir.resolve(".extract.lock");
        try (FileChannel channel = FileChannel.open(lockFile,
                StandardOpenOption.CREATE, StandardOpenOption.WRITE);
                FileLock lock = lockWithRetry(channel)) {
            try {
                if (alreadyExtracted(resource, dest)) {
                    return dest;
                }
                Path tmp = dir.resolve(dest.getFileName().toString() + ".tmp."
                        + ProcessHandle.current().pid() + "." + Thread.currentThread().getId());
                String hash;
                try (InputStream in = openResource(resource)) {
                    if (in == null) {
                        throw new IOException("missing classpath resource /" + resource);
                    }
                    MessageDigest digest = sha256Digest();
                    try (DigestInputStream din = new DigestInputStream(in, digest);
                            OutputStream out = Files.newOutputStream(tmp,
                                    StandardOpenOption.CREATE,
                                    StandardOpenOption.TRUNCATE_EXISTING,
                                    StandardOpenOption.WRITE)) {
                        din.transferTo(out);
                    }
                    hash = HexFormat.of().formatHex(digest.digest());
                }
                try {
                    moveReplace(tmp, dest);
                    return dest;
                } catch (java.nio.file.AccessDeniedException locked) {
                    /*
                     * On Windows, a DLL mapped by another running JVM cannot be
                     * overwritten in place. Place this distinct build under a
                     * content-addressed subdirectory keeping the exact filename.
                     */
                    Path versionedDir = dir.resolve(hash.substring(0, 16));
                    Files.createDirectories(versionedDir);
                    Path versionedDest = versionedDir.resolve(dest.getFileName());
                    if (Files.isRegularFile(versionedDest) && hash.equals(sha256(versionedDest))) {
                        Files.deleteIfExists(tmp);
                        return versionedDest;
                    }
                    moveReplace(tmp, versionedDest);
                    return versionedDest;
                }
            } finally {
                cleanupTempFiles(dir, dest.getFileName().toString());
            }
        }
    }

    private static void moveReplace(Path src, Path dest) throws IOException {
        try {
            Files.move(src, dest, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
        } catch (AtomicMoveNotSupportedException e) {
            Files.move(src, dest, StandardCopyOption.REPLACE_EXISTING);
        }
    }

    private static MessageDigest sha256Digest() throws IOException {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 not available", e);
        }
    }

    private static FileLock lockWithRetry(FileChannel channel) throws IOException {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(30);
        IOException last = null;
        while (System.nanoTime() < deadline) {
            try {
                FileLock lock = channel.tryLock();
                if (lock != null) {
                    return lock;
                }
            } catch (java.nio.channels.OverlappingFileLockException e) {
                last = new IOException("overlapping extract lock", e);
            }
            try {
                Thread.sleep(20);
            } catch (InterruptedException ie) {
                Thread.currentThread().interrupt();
                throw new IOException("interrupted waiting for native extract lock", ie);
            }
        }
        throw new IOException("timed out waiting for native extract lock", last);
    }

    private static boolean alreadyExtracted(String resource, Path dest) throws IOException {
        if (!Files.isRegularFile(dest)) {
            return false;
        }
        try (InputStream in = openResource(resource)) {
            if (in == null) {
                return false;
            }
            String resourceHash = sha256(in);
            String fileHash = sha256(dest);
            return resourceHash.equals(fileHash);
        }
    }

    private static void cleanupTempFiles(Path dir, String prefix) {
        try (DirectoryStream<Path> stream = Files.newDirectoryStream(dir, prefix + ".tmp.*")) {
            for (Path leftover : stream) {
                try {
                    Files.deleteIfExists(leftover);
                } catch (IOException ignored) {
                }
            }
        } catch (IOException ignored) {
        }
    }

    private static void loadLibraryFallback(boolean jni, String jniLibrary, List<String> tried) {
        tried.add("System.loadLibrary(weaver)");
        UnsatisfiedLinkError engineError = null;
        try {
            System.loadLibrary("weaver");
        } catch (UnsatisfiedLinkError e) {
            engineError = e;
            if (!jni) {
                throw e;
            }
            /* JNI historically loaded only weaver_jni; keep going so that path still works. */
        }
        if (jni) {
            tried.add("System.loadLibrary(" + jniLibrary + ")");
            try {
                System.loadLibrary(jniLibrary);
            } catch (UnsatisfiedLinkError e) {
                if (engineError != null) {
                    e.addSuppressed(engineError);
                }
                throw e;
            }
        }
        loadedEnginePath = null;
        loadedJniPath = null;
    }

    private static void loadAbsolute(Path library) {
        System.load(library.toAbsolutePath().normalize().toString());
    }

    private static void markLoaded(boolean jni) {
        engineLoaded = true;
        if (jni) {
            jniLoaded = true;
        }
    }

    private static Path explicitDirectory(Properties props) {
        String value = null;
        if (props != null) {
            value = props.getProperty(PATH_PROPERTY);
        }
        if (value == null || value.isBlank()) {
            value = System.getProperty(PATH_PROPERTY);
        }
        if (value == null || value.isBlank()) {
            return null;
        }
        return Path.of(value).toAbsolutePath().normalize();
    }

    private static Path findOnJavaLibraryPath(boolean jni, String jniLibrary) {
        String raw = System.getProperty("java.library.path");
        if (raw == null || raw.isBlank()) {
            return null;
        }
        String engineName = mappedName("weaver");
        String jniName = jniFileName(jniLibrary);
        for (String entry : raw.split(java.io.File.pathSeparator)) {
            if (entry.isBlank()) {
                continue;
            }
            Path dir = Path.of(entry);
            if (!Files.isRegularFile(dir.resolve(engineName))) {
                continue;
            }
            if (jni && !Files.isRegularFile(dir.resolve(jniName))) {
                continue;
            }
            return dir.toAbsolutePath().normalize();
        }
        return null;
    }

    private static boolean hasResource(String resource) {
        try (InputStream in = openResource(resource)) {
            return in != null;
        } catch (IOException ignored) {
            return false;
        }
    }

    static InputStream openResource(String resource) {
        String absolute = resource.startsWith("/") ? resource : "/" + resource;
        String relative = absolute.substring(1);
        InputStream in = NativeLoader.class.getResourceAsStream(absolute);
        if (in != null) {
            return in;
        }
        Module module = NativeLoader.class.getModule();
        if (module != null && module.isNamed()) {
            try {
                in = module.getResourceAsStream(relative);
                if (in != null) {
                    return in;
                }
            } catch (IOException ignored) {
            }
        }
        in = fromClassLoader(NativeLoader.class.getClassLoader(), relative);
        if (in != null) {
            return in;
        }
        in = fromClassLoader(Thread.currentThread().getContextClassLoader(), relative);
        if (in != null) {
            return in;
        }
        in = fromClassLoader(ClassLoader.getSystemClassLoader(), relative);
        if (in != null) {
            return in;
        }
        in = ClassLoader.getSystemResourceAsStream(relative);
        if (in != null) {
            return in;
        }
        in = fromModuleLayer(ModuleLayer.boot(), module, relative);
        if (in != null) {
            return in;
        }
        if (module != null && module.getLayer() != null && module.getLayer() != ModuleLayer.boot()) {
            in = fromModuleLayer(module.getLayer(), module, relative);
            if (in != null) {
                return in;
            }
        }
        return null;
    }

    private static InputStream fromClassLoader(ClassLoader cl, String relative) {
        if (cl == null) {
            return null;
        }
        return cl.getResourceAsStream(relative);
    }

    private static InputStream fromModuleLayer(ModuleLayer layer, Module self, String relative) {
        if (layer == null) {
            return null;
        }
        for (Module other : layer.modules()) {
            if (other == self) {
                continue;
            }
            try {
                InputStream in = other.getResourceAsStream(relative);
                if (in != null) {
                    return in;
                }
            } catch (IOException ignored) {
            }
        }
        return null;
    }

    static String nativeVersion() {
        try (InputStream in = openResource(RESOURCE_ROOT + "VERSION")) {
            if (in != null) {
                String text = new String(in.readAllBytes()).trim();
                if (!text.isEmpty()) {
                    return text;
                }
            }
        } catch (IOException ignored) {
        }
        Package pkg = NativeLoader.class.getPackage();
        if (pkg != null && pkg.getImplementationVersion() != null
                && !pkg.getImplementationVersion().isBlank()) {
            return pkg.getImplementationVersion();
        }
        String impl = System.getProperty("weaver.native.version");
        if (impl != null && !impl.isBlank()) {
            return impl;
        }
        return "dev";
    }

    private static Path cacheRoot() throws IOException {
        String override = System.getProperty(TMPDIR_PROPERTY);
        if (override != null && !override.isBlank()) {
            Path dir = Path.of(override).toAbsolutePath().normalize();
            Files.createDirectories(dir);
            return dir;
        }
        String home = System.getProperty("user.home");
        if (home != null && !home.isBlank()) {
            Path dir = Path.of(home, ".weaverdb", "native");
            try {
                Files.createDirectories(dir);
                if (Files.isWritable(dir)) {
                    return dir;
                }
            } catch (IOException ignored) {
            }
        }
        Path fallback = Path.of(System.getProperty("java.io.tmpdir"), "weaverdb-native");
        Files.createDirectories(fallback);
        return fallback;
    }

    static String mappedName(String library) {
        return System.mapLibraryName(library);
    }

    static String jniFileName(String jniLibrary) {
        if (jniLibrary.contains("/") || jniLibrary.contains("\\") || jniLibrary.endsWith(".so")
                || jniLibrary.endsWith(".dylib") || jniLibrary.endsWith(".jnilib")
                || jniLibrary.endsWith(".dll")) {
            return Path.of(jniLibrary).getFileName().toString();
        }
        return mappedName(jniLibrary);
    }

    private static String defaultJniLibrary(Properties props) {
        if (props != null) {
            String library = props.getProperty("library");
            if (library != null && !library.isBlank()) {
                return library;
            }
        }
        return "weaver_jni";
    }

    private static String sha256(InputStream in) throws IOException {
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            try (DigestInputStream din = new DigestInputStream(in, digest)) {
                din.transferTo(OutputStream.nullOutputStream());
            }
            return HexFormat.of().formatHex(digest.digest());
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 not available", e);
        }
    }

    private static String sha256(Path file) throws IOException {
        try (InputStream in = Files.newInputStream(file)) {
            return sha256(in);
        }
    }

    private static String sanitize(String version) {
        String cleaned = version.replaceAll("[^A-Za-z0-9._-]", "_");
        return cleaned.isEmpty() ? "dev" : cleaned;
    }

    private static UnsatisfiedLinkError unsupportedPlatform(String osName, String osArch) {
        return new UnsatisfiedLinkError(
                "Unsupported WeaverDB native platform os.name=" + osName
                        + " os.arch=" + osArch
                        + ". Supported platforms: linux-x86_64, linux-aarch64, macos-aarch64, windows-x86_64"
                        + " (Linux builds are glibc; musl is not supported).");
    }

    private static String failureMessage(
            boolean jni, List<String> tried, UnsatisfiedLinkError bundled, UnsatisfiedLinkError fallback) {
        StringBuilder sb = new StringBuilder();
        sb.append("Unable to load WeaverDB native libraries");
        if (jni) {
            sb.append(" (libweaver then libweaver_jni)");
        } else {
            sb.append(" (libweaver)");
        }
        sb.append(". os.name=").append(System.getProperty("os.name"));
        sb.append(" os.arch=").append(System.getProperty("os.arch"));
        try {
            sb.append(" platform=").append(platformId());
        } catch (UnsatisfiedLinkError e) {
            sb.append(" platform=unsupported");
        }
        try {
            String platform = platformId();
            String classifier = classifierFor(platform);
            sb.append(". Add the classifier jar ").append(classifier);
            sb.append(" (org.weaverdb:weaverdb:<version>:").append(classifier);
            sb.append(", file weaver-<version>-").append(classifier).append(".jar)");
            sb.append(" to the classpath or module path");
        } catch (UnsatisfiedLinkError ignored) {
            sb.append(". This platform has no WeaverDB classifier jar");
        }
        sb.append(". Tried: ");
        sb.append(String.join("; ", tried));
        if (bundled != null && bundled.getMessage() != null) {
            sb.append(". Classifier load: ").append(bundled.getMessage());
        }
        if (fallback != null && fallback.getMessage() != null) {
            sb.append(". loadLibrary: ").append(fallback.getMessage());
        }
        sb.append(". Or set ").append(PATH_PROPERTY).append(" or java.library.path.");
        return sb.toString();
    }
}

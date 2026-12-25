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

import java.util.Iterator;
import java.util.Locale;
import java.util.ServiceLoader;

/**
 * Selects one {@link WeaverRuntimeFactory} for the process.
 *
 * <p>Chooses the highest {@link WeaverRuntimeFactory#builtFor() builtFor} version
 * that is {@linkplain WeaverRuntimeFactory#isSupported() supported} on the
 * running JVM. Android always skips FFM bindings and does not touch
 * {@code Runtime.version()} (absent there); it uses the first supported JNI
 * factory instead. Override with {@code -Dweaver.native.backend=jni} or
 * {@code -Dweaver.native.backend=ffm}.
 */
public final class WeaverRuntime {

    /** System property that forces {@code jni}, {@code ffm}, or {@code auto}. */
    public static final String BACKEND_PROPERTY = "weaver.native.backend";

    private static final Object LOCK = new Object();
    private static volatile WeaverRuntimeFactory selected;

    /**
     * Set when {@link #runningJavaVersion()} runs. Tests use this to confirm
     * Android selection never resolves {@code java.lang.Runtime.Version}.
     */
    static boolean versionProbeAttempted;

    private WeaverRuntime() {
    }

    /**
     * Runtime binding chosen for this process.
     */
    public static WeaverRuntimeFactory factory() {
        WeaverRuntimeFactory current = selected;
        if (current == null) {
            synchronized (LOCK) {
                current = selected;
                if (current == null) {
                    current = loadFactory();
                    selected = current;
                }
            }
        }
        return current;
    }

    /**
     * Clears the cached factory selection. Intended for tests that set
     * {@link #BACKEND_PROPERTY} before first use in a fresh JVM.
     */
    static void resetFactorySelection() {
        synchronized (LOCK) {
            selected = null;
            versionProbeAttempted = false;
        }
    }

    public static boolean isAndroidRuntime() {
        String vendor = System.getProperty("java.vendor", "");
        String vmName = System.getProperty("java.vm.name", "");
        String runtimeName = System.getProperty("java.runtime.name", "");
        if (containsIgnoreCase(vendor, "android")
                || containsIgnoreCase(vmName, "dalvik")
                || containsIgnoreCase(runtimeName, "android")) {
            return true;
        }
        try {
            Class.forName("android.os.Build");
            return true;
        } catch (ClassNotFoundException | LinkageError ignored) {
            return false;
        }
    }

    private static WeaverRuntimeFactory loadFactory() {
        BackendPreference preference = BackendPreference.fromProperty(
                System.getProperty(BACKEND_PROPERTY, "auto"));
        boolean android = isAndroidRuntime();

        // Android has no java.lang.Runtime.Version. Detect that before any
        // version probe so D8/R8 and ART never resolve the missing type.
        if (!android) {
            try {
                Object runningVersion = runningJavaVersion();
                ServiceLoader<WeaverRuntimeFactory> loader =
                        ServiceLoader.load(WeaverRuntimeFactory.class);
                Iterator<WeaverRuntimeFactory> it = loader.iterator();
                WeaverRuntimeFactory winner = null;
                while (true) {
                    WeaverRuntimeFactory candidate = nextCandidate(it);
                    if (candidate == null) {
                        break;
                    }
                    if (!accepts(candidate, preference, false)) {
                        continue;
                    }
                    if (compareToRunning(candidate.builtFor(), runningVersion) > 0) {
                        continue;
                    }
                    if (winner == null
                            || compareVersions(winner.builtFor(), candidate.builtFor(), runningVersion.getClass()) < 0) {
                        winner = candidate;
                    }
                }
                if (winner != null) {
                    return winner;
                }
            } catch (Throwable ignored) {
                /* fall through to first usable factory */
            }
        }

        ServiceLoader<WeaverRuntimeFactory> factories =
                ServiceLoader.load(WeaverRuntimeFactory.class);
        Iterator<WeaverRuntimeFactory> it = factories.iterator();
        while (true) {
            WeaverRuntimeFactory candidate = nextCandidate(it);
            if (candidate == null) {
                break;
            }
            if (accepts(candidate, preference, android)) {
                return candidate;
            }
        }
        throw new IllegalStateException(
                "No WeaverRuntimeFactory available for preference="
                        + preference
                        + " android="
                        + android);
    }

    /**
     * Advances a {@link ServiceLoader} iterator, skipping providers that cannot
     * be loaded on the current JVM (for example, a Java 25 jar on Java 17/21).
     */
    private static WeaverRuntimeFactory nextCandidate(Iterator<WeaverRuntimeFactory> it) {
        while (true) {
            try {
                if (!it.hasNext()) {
                    return null;
                }
                return it.next();
            } catch (java.util.ServiceConfigurationError | LinkageError ignored) {
                /* skip incompatible provider and keep scanning */
            }
        }
    }

    /**
     * {@code Runtime.version()}, resolved by name.
     *
     * <p>A direct call would put {@code java.lang.Runtime.Version} in this
     * class file. Android's {@code android.jar} and runtime do not have that
     * type, so D8/R8 warn and ART can throw {@code NoSuchMethodError} or
     * {@code NoClassDefFoundError} when the referencing method is verified.
     * {@link #loadFactory()} does not call this on Android.
     */
    private static Object runningJavaVersion() throws ReflectiveOperationException {
        versionProbeAttempted = true;
        return Runtime.class.getMethod("version").invoke(null);
    }

    /**
     * {@code Runtime.Version.parse(builtFor).compareTo(runningVersion)}.
     * Positive when {@code builtFor} is newer than the running JVM.
     */
    private static int compareToRunning(String builtFor, Object runningVersion)
            throws ReflectiveOperationException {
        Class<?> versionType = runningVersion.getClass();
        Object required = versionType.getMethod("parse", String.class).invoke(null, builtFor);
        return (Integer) versionType.getMethod("compareTo", versionType)
                .invoke(required, runningVersion);
    }

    private static int compareVersions(String left, String right, Class<?> versionType)
            throws ReflectiveOperationException {
        Object leftVer = versionType.getMethod("parse", String.class).invoke(null, left);
        Object rightVer = versionType.getMethod("parse", String.class).invoke(null, right);
        return (Integer) versionType.getMethod("compareTo", versionType)
                .invoke(leftVer, rightVer);
    }

    private static boolean accepts(
            WeaverRuntimeFactory candidate, BackendPreference preference, boolean android) {
        if (!candidate.isSupported()) {
            return false;
        }
        if (android && candidate.requiresForeignMemory()) {
            return false;
        }
        return switch (preference) {
            case AUTO -> true;
            case JNI -> !candidate.requiresForeignMemory();
            case FFM -> candidate.requiresForeignMemory();
        };
    }

    private static boolean containsIgnoreCase(String value, String fragment) {
        return value.toLowerCase(Locale.ROOT).contains(fragment);
    }

    private enum BackendPreference {
        AUTO,
        JNI,
        FFM;

        static BackendPreference fromProperty(String raw) {
            if (raw == null || raw.isBlank() || "auto".equalsIgnoreCase(raw)) {
                return AUTO;
            }
            if ("jni".equalsIgnoreCase(raw)) {
                return JNI;
            }
            if ("ffm".equalsIgnoreCase(raw)) {
                return FFM;
            }
            throw new IllegalArgumentException(
                    "Unsupported " + BACKEND_PROPERTY + " value: " + raw
                            + " (expected auto, jni, or ffm)");
        }
    }
}

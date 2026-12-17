/*-------------------------------------------------------------------------
 *
 *	WeaverInitializer.java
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

import java.time.Duration;
import java.util.Iterator;
import java.util.Locale;
import java.util.Properties;
import java.util.ServiceLoader;
import java.util.concurrent.TimeoutException;

/**
 * Starts and stops the native WeaverDB backend.
 *
 * <p>Call sites use this class only. A {@link WeaverInitializerFactory} is
 * chosen at first use from the highest {@link WeaverInitializerFactory#builtFor()
 * builtFor} version that is {@linkplain WeaverInitializerFactory#isSupported()
 * supported} on the running JVM. Android always selects the JNI factory.
 *
 * <p>Override with {@code -Dweaver.native.backend=jni} or
 * {@code -Dweaver.native.backend=ffm} when a test needs a specific path.
 */
public final class WeaverInitializer {

    /** System property that forces {@code jni}, {@code ffm}, or {@code auto}. */
    public static final String BACKEND_PROPERTY = "weaver.native.backend";

    private static final Object LOCK = new Object();
    private static volatile WeaverInitializerFactory selected;

    private WeaverInitializer() {
    }

    /**
     * Initialize the native backend using the factory selected for this JVM.
     */
    public static void initialize(Properties props) throws UnsatisfiedLinkError {
        factory().initialize(props);
    }

    public static void shutdown(Duration timeout) throws TimeoutException {
        factory().shutdown(timeout);
    }

    public static void forceShutdown() {
        factory().forceShutdown();
    }

    public static boolean isBackendLoaded() {
        return factory().isBackendLoaded();
    }

    /**
     * Factory chosen for this process. Useful for diagnostics and tests.
     */
    public static WeaverInitializerFactory factory() {
        WeaverInitializerFactory current = selected;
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
     * {@link #BACKEND_PROPERTY} before the first initialize call in a fresh JVM.
     */
    static void resetFactorySelection() {
        synchronized (LOCK) {
            selected = null;
        }
    }

    private static WeaverInitializerFactory loadFactory() {
        BackendPreference preference = BackendPreference.fromProperty(
                System.getProperty(BACKEND_PROPERTY, "auto"));
        boolean android = isAndroidRuntime();

        try {
            Runtime.Version runningVersion = Runtime.version();
            ServiceLoader<WeaverInitializerFactory> loader =
                    ServiceLoader.load(WeaverInitializerFactory.class);
            WeaverInitializerFactory winner = null;
            for (WeaverInitializerFactory candidate : loader) {
                if (!accepts(candidate, preference, android)) {
                    continue;
                }
                if (Runtime.Version.parse(candidate.builtFor()).compareTo(runningVersion) > 0) {
                    continue;
                }
                if (winner == null || winner.builtFor().compareTo(candidate.builtFor()) < 0) {
                    winner = candidate;
                }
            }
            if (winner != null) {
                return winner;
            }
        } catch (Throwable ignored) {
            /* fall through to first usable factory */
        }

        ServiceLoader<WeaverInitializerFactory> factories =
                ServiceLoader.load(WeaverInitializerFactory.class);
        Iterator<WeaverInitializerFactory> it = factories.iterator();
        while (it.hasNext()) {
            WeaverInitializerFactory candidate = it.next();
            if (accepts(candidate, preference, android)) {
                return candidate;
            }
        }
        throw new IllegalStateException(
                "No WeaverInitializerFactory available for preference="
                        + preference
                        + " android="
                        + android);
    }

    private static boolean accepts(
            WeaverInitializerFactory candidate, BackendPreference preference, boolean android) {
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

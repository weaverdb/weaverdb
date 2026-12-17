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

package org.weaverdb.direct;

import java.lang.foreign.Arena;
import java.lang.foreign.FunctionDescriptor;
import java.lang.foreign.Linker;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.SymbolLookup;
import java.lang.foreign.ValueLayout;
import java.lang.invoke.MethodHandle;
import java.time.Duration;
import java.time.Instant;
import java.util.Properties;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import org.weaverdb.DBReferenceManager;
import org.weaverdb.WeaverInitializer;
import org.weaverdb.WeaverInitializerFactory;

/**
 * FFM-based {@link WeaverInitializerFactory} for Java 25+ (non-Android).
 *
 * <p>Prefer {@link WeaverInitializer} at call sites; it selects this factory
 * automatically when the running JVM supports it. Direct use remains valid for
 * FFM-only helpers such as {@link #getJavaFunctionInvoker()}.
 */
public class DirectWeaverInitializer implements WeaverInitializerFactory {

    private static boolean loaded;

    private static MethodHandle initWeaverBackend;
    private static MethodHandle wrapupWeaverBackend;
    private static MethodHandle registerJavaInvoker;

    // Strong reference to the JavaFunctionInvoker so the upcall stub (registered
    // via Arena.global()) remains reachable for the lifetime of the process.
    // This is critical for thread safety and lifetime correctness of FFM upcalls.
    private static volatile JavaFunctionInvoker javaFunctionInvoker;

    private static final Object LINK_LOCK = new Object();

    public DirectWeaverInitializer() {
    }

    private static void ensureLinked() {
        if (initWeaverBackend != null) {
            return;
        }
        synchronized (LINK_LOCK) {
            if (initWeaverBackend != null) {
                return;
            }
            System.loadLibrary("weaver");
            Linker linker = Linker.nativeLinker();
            SymbolLookup lookup = SymbolLookup.loaderLookup();

            initWeaverBackend = linker.downcallHandle(
                    lookup.find("initweaverbackend").orElseThrow(),
                    FunctionDescriptor.of(ValueLayout.JAVA_BOOLEAN, ValueLayout.ADDRESS));

            wrapupWeaverBackend = linker.downcallHandle(
                    lookup.find("wrapupweaverbackend").orElseThrow(),
                    FunctionDescriptor.ofVoid());

            registerJavaInvoker = linker.downcallHandle(
                    lookup.find("WRegisterJavaFunctionInvoker").orElseThrow(),
                    FunctionDescriptor.ofVoid(ValueLayout.ADDRESS));
        }
    }

    private static synchronized void init(String database) {
        ensureLinked();
        try (Arena arena = Arena.ofConfined()) {
            boolean success = (boolean) initWeaverBackend.invokeExact(arena.allocateFrom(database));
            if (!success) {
                throw new UnsatisfiedLinkError("environment not valid, see db log");
            }

            // Register FFM upcall-based Java function invoker.
            // We keep a strong reference to the invoker instance so the upcall
            // stub (created with Arena.global()) stays valid for the life of the process.
            try {
                javaFunctionInvoker = new JavaFunctionInvoker();
                MemorySegment stub = javaFunctionInvoker.createUpcallStub();
                registerJavaInvoker.invokeExact(stub);
            } catch (Throwable t) {
                System.err.println("Warning: Failed to register Java function invoker via FFM. "
                        + "LANGUAGE 'java' functions may fall back to legacy JNI or be unavailable: " + t);
                javaFunctionInvoker = null;
            }
        } catch (Throwable e) {
            throw new RuntimeException(e);
        }
    }

    private static synchronized void close() {
        ensureLinked();
        try {
            wrapupWeaverBackend.invokeExact();
        } catch (Throwable e) {
            throw new RuntimeException(e);
        }
    }

    @Override
    public String builtFor() {
        return "25";
    }

    @Override
    public boolean isSupported() {
        if (WeaverInitializer.isAndroidRuntime()) {
            return false;
        }
        try {
            // Touch the panama packages without loading libweaver yet.
            Class.forName("java.lang.foreign.Linker");
            return true;
        } catch (ClassNotFoundException | LinkageError e) {
            return false;
        }
    }

    @Override
    public boolean requiresForeignMemory() {
        return true;
    }

    @Override
    public void initialize(Properties props) throws UnsatisfiedLinkError {
        if (loaded) {
            return;
        }

        StringBuilder vars = new StringBuilder();
        java.util.Enumeration<?> it = props.keys();
        while (it.hasMoreElements()) {
            String key = it.nextElement().toString();
            vars.append(key).append("=").append(props.getProperty(key)).append(";");
        }

        init(vars.toString());
        loaded = true;
    }

    @Override
    public void shutdown(Duration timeout) throws TimeoutException {
        if (!loaded) {
            return;
        }
        Instant start = Instant.now();
        boolean wasInterrupted = false;

        try {
            while (DBReferenceManager.hasLiveConnections() && start.plus(timeout).isAfter(Instant.now())) {
                TimeUnit.SECONDS.sleep(1);
            }
            if (DBReferenceManager.hasLiveConnections()) {
                throw new TimeoutException("close timeout exceeded.  Live connections still active");
            } else {
                close();
                loaded = false;
            }
        } catch (InterruptedException ie) {
            wasInterrupted = true;
        } finally {
            if (wasInterrupted) {
                Thread.currentThread().interrupt();
            }
        }
    }

    @Override
    public void forceShutdown() {
        if (!loaded) {
            return;
        }
        close();
        loaded = false;
    }

    @Override
    public boolean isBackendLoaded() {
        return loaded;
    }

    /**
     * Returns the JavaFunctionInvoker currently registered for FFM upcalls, if any.
     *
     * <p>Thread-safety note: The returned instance is intended to be called from
     * native database threads via the upcall mechanism. The implementation uses
     * a ConcurrentHashMap for MethodHandle caching and is otherwise stateless
     * per invocation.
     */
    public static JavaFunctionInvoker getJavaFunctionInvoker() {
        return javaFunctionInvoker;
    }
}

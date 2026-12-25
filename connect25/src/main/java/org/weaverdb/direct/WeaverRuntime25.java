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
import org.weaverdb.DBReference;
import org.weaverdb.NativeLoader;
import org.weaverdb.WeaverRuntime;
import org.weaverdb.WeaverRuntimeFactory;

/**
 * Java 25 FFM binding: {@code libweaver} via panama plus {@link DirectWeaverConnection}.
 */
public class WeaverRuntime25 implements WeaverRuntimeFactory {

    private static final Object STATE_LOCK = new Object();
    private static volatile boolean loaded;
    private static volatile boolean linked;

    private static MethodHandle initWeaverBackend;
    private static MethodHandle startupError;
    private static MethodHandle wrapupWeaverBackend;
    private static MethodHandle registerJavaInvoker;

    // Strong reference to the JavaFunctionInvoker and its single global upcall stub
    // so restarts reuse the stub instead of leaking a new Arena.global() stub each time.
    private static volatile JavaFunctionInvoker javaFunctionInvoker;
    private static volatile MemorySegment javaFunctionInvokerStub;

    private static final Object LINK_LOCK = new Object();

    private static void ensureLinked() {
        ensureLinked(null);
    }

    private static void ensureLinked(Properties props) {
        if (linked) {
            return;
        }
        synchronized (LINK_LOCK) {
            if (linked) {
                return;
            }
            NativeLoader.loadEngine(props);
            Linker linker = Linker.nativeLinker();
            SymbolLookup lookup = SymbolLookup.loaderLookup();

            initWeaverBackend = linker.downcallHandle(
                    lookup.find("initweaverbackend").orElseThrow(),
                    FunctionDescriptor.of(ValueLayout.JAVA_BOOLEAN, ValueLayout.ADDRESS));

            startupError = linker.downcallHandle(
                    lookup.find("weaver_startup_error").orElseThrow(),
                    FunctionDescriptor.of(ValueLayout.ADDRESS));

            wrapupWeaverBackend = linker.downcallHandle(
                    lookup.find("wrapupweaverbackend").orElseThrow(),
                    FunctionDescriptor.ofVoid());

            registerJavaInvoker = linker.downcallHandle(
                    lookup.find("WRegisterJavaFunctionInvoker").orElseThrow(),
                    FunctionDescriptor.ofVoid(ValueLayout.ADDRESS));

            linked = true;
        }
    }

    private static synchronized void init(String database, Properties props) {
        ensureLinked(props);
        try (Arena arena = Arena.ofConfined()) {
            boolean success = (boolean) initWeaverBackend.invokeExact(arena.allocateFrom(database));
            if (!success) {
                throw new IllegalStateException(readStartupError());
            }

            try {
                if (javaFunctionInvoker == null) {
                    JavaFunctionInvoker invoker = new JavaFunctionInvoker();
                    javaFunctionInvokerStub = invoker.createUpcallStub();
                    javaFunctionInvoker = invoker;
                }
                registerJavaInvoker.invokeExact(javaFunctionInvokerStub);
            } catch (Throwable t) {
                System.err.println("Warning: Failed to register Java function invoker via FFM. "
                        + "LANGUAGE 'java' functions may fall back to legacy JNI or be unavailable: " + t);
                javaFunctionInvoker = null;
                javaFunctionInvokerStub = null;
            }
        } catch (IllegalStateException e) {
            throw e;
        } catch (Throwable e) {
            throw new RuntimeException(e);
        }
    }

    private static String readStartupError() {
        try {
            MemorySegment seg = (MemorySegment) startupError.invokeExact();
            if (seg == null || seg.address() == 0L) {
                return "environment not valid, see db log";
            }
            String text = seg.reinterpret(4096).getString(0);
            if (text == null || text.isEmpty()) {
                return "environment not valid, see db log";
            }
            return text;
        } catch (Throwable t) {
            return "environment not valid, see db log";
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
        if (WeaverRuntime.isAndroidRuntime()) {
            return false;
        }
        try {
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
        synchronized (STATE_LOCK) {
            if (loaded) {
                return;
            }

            StringBuilder vars = new StringBuilder();
            java.util.Enumeration<?> it = props.keys();
            while (it.hasMoreElements()) {
                String key = it.nextElement().toString();
                vars.append(key).append("=").append(props.getProperty(key)).append(";");
            }

            init(vars.toString(), props);
            loaded = true;
        }
    }

    @Override
    public void shutdown(Duration timeout) throws TimeoutException {
        if (!loaded) {
            return;
        }
        Instant start = Instant.now();
        boolean wasInterrupted = false;

        try {
            while (DirectWeaverConnection.hasLiveConnections() && start.plus(timeout).isAfter(Instant.now())) {
                TimeUnit.SECONDS.sleep(1);
            }
            synchronized (STATE_LOCK) {
                if (!loaded) {
                    return;
                }
                if (DirectWeaverConnection.hasLiveConnections()) {
                    throw new TimeoutException("close timeout exceeded.  Live connections still active");
                } else {
                    close();
                    loaded = false;
                }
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
        synchronized (STATE_LOCK) {
            if (!loaded) {
                return;
            }
            close();
            loaded = false;
        }
    }

    @Override
    public boolean isBackendLoaded() {
        return loaded;
    }

    @Override
    public DBReference connect(String database) {
        return DirectWeaverConnection.connectAnonymously(database, new StreamingTransformer25());
    }

    @Override
    public DBReference connectUser(String username, String password, String database) {
        return DirectWeaverConnection.connectUser(username, password, database, new StreamingTransformer25());
    }

    @Override
    public boolean hasLiveConnections() {
        return DirectWeaverConnection.hasLiveConnections();
    }

    /**
     * Returns the JavaFunctionInvoker currently registered for FFM upcalls, if any.
     */
    public static JavaFunctionInvoker getJavaFunctionInvoker() {
        return javaFunctionInvoker;
    }
}

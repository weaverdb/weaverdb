/*-------------------------------------------------------------------------
 *
 *	JniWeaverInitializer.java
 *
 * Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 * All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb.base;

import java.time.Duration;
import java.time.Instant;
import java.util.Properties;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import org.weaverdb.NativeLoader;

/**
 * Shared JNI native backend used by the Java 17 and Java 21 runtime bindings.
 * Not a {@link org.weaverdb.WeaverRuntimeFactory} itself; keep the class name
 * stable for {@code Java_org_weaverdb_base_JniWeaverInitializer_*} symbols.
 */
public final class JniWeaverInitializer {

    private static final Object STATE_LOCK = new Object();
    private static volatile boolean loaded;

    private JniWeaverInitializer() {
    }

    private static synchronized native void init(String database);

    private static synchronized native void close();

    public static void initialize(Properties props) throws UnsatisfiedLinkError {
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

            String library = props.getProperty("library");
            if (library == null) {
                library = "weaver_jni";
            }
            try {
                init(vars.toString());
            } catch (UnsatisfiedLinkError us) {
                NativeLoader.loadJni(props, library);
                init(vars.toString());
            }

            loaded = true;
        }
    }

    public static void shutdown(Duration timeout) throws TimeoutException {
        if (!loaded) {
            return;
        }
        Instant start = Instant.now();
        boolean wasInterrupted = false;

        try {
            while (BaseWeaverConnection.hasLiveConnections() && start.plus(timeout).isAfter(Instant.now())) {
                TimeUnit.SECONDS.sleep(1);
            }
            synchronized (STATE_LOCK) {
                if (!loaded) {
                    return;
                }
                if (BaseWeaverConnection.hasLiveConnections()) {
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

    public static void forceShutdown() {
        synchronized (STATE_LOCK) {
            if (!loaded) {
                return;
            }
            close();
            loaded = false;
        }
    }

    public static boolean isBackendLoaded() {
        return loaded;
    }
}

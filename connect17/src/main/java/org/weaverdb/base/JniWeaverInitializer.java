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
import org.weaverdb.DBReferenceManager;
import org.weaverdb.WeaverInitializerFactory;

/**
 * Classic JNI {@link WeaverInitializerFactory}. Used on Java 17/21 and Android,
 * and whenever {@code -Dweaver.native.backend=jni} is set.
 */
public class JniWeaverInitializer implements WeaverInitializerFactory {

    private static boolean loaded;

    public JniWeaverInitializer() {
    }

    private static synchronized native void init(String database);

    private static synchronized native void close();

    @Override
    public String builtFor() {
        return "17";
    }

    @Override
    public boolean isSupported() {
        return true;
    }

    @Override
    public boolean requiresForeignMemory() {
        return false;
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

        String library = props.getProperty("library");
        if (library == null) {
            library = "weaver_jni";
        }
        try {
            init(vars.toString());
        } catch (UnsatisfiedLinkError us) {
            System.loadLibrary(library);
            init(vars.toString());
        }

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
}

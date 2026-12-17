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
import java.util.Properties;
import java.util.concurrent.TimeoutException;

/**
 * Starts and stops the native WeaverDB backend.
 *
 * <p>Delegates to the {@link WeaverRuntimeFactory} selected by {@link WeaverRuntime},
 * so lifecycle and connections always use the same binding.
 */
public final class WeaverInitializer {

    /** @see WeaverRuntime#BACKEND_PROPERTY */
    public static final String BACKEND_PROPERTY = WeaverRuntime.BACKEND_PROPERTY;

    private WeaverInitializer() {
    }

    public static void initialize(Properties props) throws UnsatisfiedLinkError {
        WeaverRuntime.factory().initialize(props);
    }

    public static void shutdown(Duration timeout) throws TimeoutException {
        WeaverRuntime.factory().shutdown(timeout);
    }

    public static void forceShutdown() {
        WeaverRuntime.factory().forceShutdown();
    }

    public static boolean isBackendLoaded() {
        return WeaverRuntime.factory().isBackendLoaded();
    }

    /**
     * Runtime binding chosen for this process.
     */
    public static WeaverRuntimeFactory factory() {
        return WeaverRuntime.factory();
    }

    public static boolean isAndroidRuntime() {
        return WeaverRuntime.isAndroidRuntime();
    }
}

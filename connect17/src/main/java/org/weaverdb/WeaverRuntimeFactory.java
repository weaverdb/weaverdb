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

import java.time.Duration;
import java.util.Properties;
import java.util.concurrent.TimeoutException;

/**
 * Single SPI for a WeaverDB Java binding: native backend lifecycle and
 * connections. Discovered with {@link java.util.ServiceLoader} and selected by
 * {@link WeaverRuntime} so init and connect always share one winner.
 */
public interface WeaverRuntimeFactory {

    /**
     * Lowest Java feature version this binding targets (for example {@code "17"},
     * {@code "21"}, or {@code "25"}).
     */
    String builtFor();

    /**
     * Whether this binding can run on the current JVM. FFM bindings return
     * false on Android and when the Foreign Function API is unavailable.
     */
    boolean isSupported();

    /**
     * True when this binding talks to native code through the Foreign Function
     * &amp; Memory API rather than classic JNI.
     */
    boolean requiresForeignMemory();

    void initialize(Properties props) throws UnsatisfiedLinkError;

    void shutdown(Duration timeout) throws TimeoutException;

    void forceShutdown();

    boolean isBackendLoaded();

    DBReference connect(String database);

    DBReference connectUser(String username, String password, String database);

    boolean hasLiveConnections();
}

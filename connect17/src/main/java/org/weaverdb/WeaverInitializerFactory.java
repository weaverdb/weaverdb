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
 * SPI for starting and stopping the native WeaverDB backend.
 *
 * <p>Implementations are discovered with {@link java.util.ServiceLoader} and
 * selected by {@link WeaverInitializer} from the running Java version
 * (Android always uses the JNI implementation).
 */
public interface WeaverInitializerFactory {

    /**
     * Lowest Java feature version this factory targets (for example {@code "17"}
     * or {@code "25"}). Same selection rules as {@link DBReferenceFactory#builtFor()}.
     */
    String builtFor();

    /**
     * Whether this factory can run on the current JVM. FFM factories return
     * false on Android and when the Foreign Function API is unavailable.
     */
    boolean isSupported();

    /**
     * True when this factory talks to native code through the Foreign Function
     * &amp; Memory API rather than classic JNI.
     */
    boolean requiresForeignMemory();

    void initialize(Properties props) throws UnsatisfiedLinkError;

    void shutdown(Duration timeout) throws TimeoutException;

    void forceShutdown();

    boolean isBackendLoaded();
}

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

/**
 * Compatibility façade for FFM-only helpers. Prefer {@link org.weaverdb.WeaverInitializer}
 * and {@link org.weaverdb.WeaverRuntime} at call sites; the Java 25 binding is
 * {@link WeaverRuntime25}.
 */
public final class DirectWeaverInitializer {

    private DirectWeaverInitializer() {
    }

    /**
     * Returns the JavaFunctionInvoker currently registered for FFM upcalls, if any.
     */
    public static JavaFunctionInvoker getJavaFunctionInvoker() {
        return WeaverRuntime25.getJavaFunctionInvoker();
    }
}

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

package org.weaverdb.base;

import java.time.Duration;
import java.util.Properties;
import java.util.concurrent.TimeoutException;
import org.weaverdb.DBReference;
import org.weaverdb.WeaverRuntimeFactory;

/**
 * Java 17 JNI binding: classic {@code weaver_jni} plus {@link BaseWeaverConnection}.
 */
public class WeaverRuntime17 implements WeaverRuntimeFactory {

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
        JniWeaverInitializer.initialize(props);
    }

    @Override
    public void shutdown(Duration timeout) throws TimeoutException {
        JniWeaverInitializer.shutdown(timeout);
    }

    @Override
    public void forceShutdown() {
        JniWeaverInitializer.forceShutdown();
    }

    @Override
    public boolean isBackendLoaded() {
        return JniWeaverInitializer.isBackendLoaded();
    }

    @Override
    public DBReference connect(String database) {
        return BaseWeaverConnection.connectAnonymously(database, new StreamingTransformer17());
    }

    @Override
    public DBReference connectUser(String username, String password, String database) {
        return BaseWeaverConnection.connectUser(username, password, database, new StreamingTransformer17());
    }

    @Override
    public boolean hasLiveConnections() {
        return BaseWeaverConnection.hasLiveConnections();
    }
}

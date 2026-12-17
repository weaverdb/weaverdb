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
 * Java 21 JNI binding: same native backend as {@link WeaverRuntime17}, with the
 * Java 21 streaming transformer on {@link BaseWeaverConnection}.
 */
public class WeaverRuntime21 implements WeaverRuntimeFactory {

    @Override
    public String builtFor() {
        return "21";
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
        return BaseWeaverConnection.connectAnonymously(database, new StreamingTransformer21());
    }

    @Override
    public DBReference connectUser(String username, String password, String database) {
        return BaseWeaverConnection.connectUser(username, password, database, new StreamingTransformer21());
    }

    @Override
    public boolean hasLiveConnections() {
        return BaseWeaverConnection.hasLiveConnections();
    }
}

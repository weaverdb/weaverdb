/*-------------------------------------------------------------------------
 *
 * A ServiceLoader candidate newer than any JVM these tests run on.
 * Version selection must skip it; otherwise the highest builtFor string
 * ("99") would win over the Java 17 JNI factory.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import java.time.Duration;
import java.util.Properties;
import java.util.concurrent.TimeoutException;

public class FutureRuntimeFactory implements WeaverRuntimeFactory {

    @Override
    public String builtFor() {
        return "99";
    }

    @Override
    public boolean isSupported() {
        return !WeaverRuntime.isAndroidRuntime();
    }

    @Override
    public boolean requiresForeignMemory() {
        return false;
    }

    @Override
    public void initialize(Properties props) {
        throw new UnsupportedOperationException();
    }

    @Override
    public void shutdown(Duration timeout) throws TimeoutException {
        throw new UnsupportedOperationException();
    }

    @Override
    public void forceShutdown() {
        throw new UnsupportedOperationException();
    }

    @Override
    public boolean isBackendLoaded() {
        return false;
    }

    @Override
    public DBReference connect(String database) {
        throw new UnsupportedOperationException();
    }

    @Override
    public DBReference connectUser(String username, String password, String database) {
        throw new UnsupportedOperationException();
    }

    @Override
    public boolean hasLiveConnections() {
        return false;
    }
}

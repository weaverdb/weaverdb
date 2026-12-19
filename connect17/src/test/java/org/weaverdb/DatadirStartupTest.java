package org.weaverdb;

import org.junit.jupiter.api.Test;

/**
 * JNI startup failures. The child JVM is still alive after each error.
 */
public class DatadirStartupTest {

    @Test
    public void missingDirectory() throws Exception {
        DatadirStartupCases.missingDirectory();
    }

    @Test
    public void unsetDatadir() throws Exception {
        DatadirStartupCases.unsetDatadir();
    }

    @Test
    public void emptyDirectory() throws Exception {
        DatadirStartupCases.emptyDirectory();
    }

    @Test
    public void nonDatabaseDirectory() throws Exception {
        DatadirStartupCases.nonDatabaseDirectory();
    }

    @Test
    public void concurrentUse() throws Exception {
        DatadirStartupCases.concurrentUse();
    }
}

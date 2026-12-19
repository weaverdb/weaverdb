package org.weaverdb.direct;

import org.junit.jupiter.api.Test;

/**
 * FFM startup failures. Same cases as the JNI suite, on the Java 25 binding.
 */
public class DatadirStartupTest {

    @Test
    public void missingDirectory() throws Exception {
        org.weaverdb.DatadirStartupCases.missingDirectory();
    }

    @Test
    public void unsetDatadir() throws Exception {
        org.weaverdb.DatadirStartupCases.unsetDatadir();
    }

    @Test
    public void emptyDirectory() throws Exception {
        org.weaverdb.DatadirStartupCases.emptyDirectory();
    }

    @Test
    public void nonDatabaseDirectory() throws Exception {
        org.weaverdb.DatadirStartupCases.nonDatabaseDirectory();
    }

    @Test
    public void concurrentUse() throws Exception {
        org.weaverdb.DatadirStartupCases.concurrentUse();
    }
}

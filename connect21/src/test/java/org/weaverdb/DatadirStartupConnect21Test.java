package org.weaverdb;

import org.junit.jupiter.api.Test;

/**
 * Java 21 JNI startup failures. The native check is the same one connect17 uses.
 */
public class DatadirStartupConnect21Test {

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

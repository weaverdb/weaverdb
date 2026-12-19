package org.weaverdb;

import org.junit.jupiter.api.Test;

/**
 * Java 21 JNI native loading from bundled jars. Reuses the connect17 cases.
 */
public class NativeLoadConnect21Test {

    @Test
    public void bundledFatJarQuery() throws Exception {
        NativeLoadCases.bundledFatJarQuery("jni");
    }

    @Test
    public void explicitOverrideQuery() throws Exception {
        NativeLoadCases.explicitOverrideQuery("jni");
    }

    @Test
    public void concurrentAndRepeatedExtraction() throws Exception {
        NativeLoadCases.concurrentAndRepeatedExtraction("jni");
    }

    @Test
    public void classifierJarQuery() throws Exception {
        NativeLoadCases.classifierJarQuery("jni");
    }
}

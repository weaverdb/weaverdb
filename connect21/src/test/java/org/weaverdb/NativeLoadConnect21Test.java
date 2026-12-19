package org.weaverdb;

import org.junit.jupiter.api.Test;

/**
 * Java 21 JNI native loading from classifier jars. Reuses the connect17 cases.
 */
public class NativeLoadConnect21Test {

    @Test
    public void classifierJarQuery() throws Exception {
        NativeLoadCases.classifierJarQuery("jni");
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
    public void missingClassifierJar() throws Exception {
        NativeLoadCases.missingClassifierJar("jni");
    }

    @Test
    public void classifierJarOnModulePath() throws Exception {
        NativeLoadCases.classifierJarOnModulePath("jni");
    }
}

package org.weaverdb;

import org.junit.jupiter.api.Test;

/**
 * JNI native loading from classifier jars, an override directory, and the
 * missing-classifier error path.
 */
public class NativeLoadTest {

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

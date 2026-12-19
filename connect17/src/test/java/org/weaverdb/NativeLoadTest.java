package org.weaverdb;

import org.junit.jupiter.api.Test;

/**
 * JNI native loading from the fat jar, an override directory, and a classifier jar.
 */
public class NativeLoadTest {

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

    @Test
    public void fatJarOnModulePath() throws Exception {
        NativeLoadCases.fatJarOnModulePath("jni");
    }

    @Test
    public void classifierJarOnModulePath() throws Exception {
        NativeLoadCases.classifierJarOnModulePath("jni");
    }
}

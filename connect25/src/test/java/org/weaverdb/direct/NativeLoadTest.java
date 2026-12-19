package org.weaverdb.direct;

import org.junit.jupiter.api.Test;
import org.weaverdb.NativeLoadCases;

/**
 * FFM native loading from the fat jar, an override directory, and a classifier jar.
 */
public class NativeLoadTest {

    @Test
    public void bundledFatJarQuery() throws Exception {
        NativeLoadCases.bundledFatJarQuery("ffm");
    }

    @Test
    public void explicitOverrideQuery() throws Exception {
        NativeLoadCases.explicitOverrideQuery("ffm");
    }

    @Test
    public void concurrentAndRepeatedExtraction() throws Exception {
        NativeLoadCases.concurrentAndRepeatedExtraction("ffm");
    }

    @Test
    public void classifierJarQuery() throws Exception {
        NativeLoadCases.classifierJarQuery("ffm");
    }

    @Test
    public void classifierJarOnModulePath() throws Exception {
        NativeLoadCases.classifierJarOnModulePath("ffm");
    }
}

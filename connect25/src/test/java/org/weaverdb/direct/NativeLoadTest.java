package org.weaverdb.direct;

import org.junit.jupiter.api.Test;
import org.weaverdb.NativeLoadCases;

/**
 * FFM native loading from classifier jars, an override directory, and the
 * missing-classifier error path.
 */
public class NativeLoadTest {

    @Test
    public void classifierJarQuery() throws Exception {
        NativeLoadCases.classifierJarQuery("ffm");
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
    public void missingClassifierJar() throws Exception {
        NativeLoadCases.missingClassifierJar("ffm");
    }

    @Test
    public void classifierJarOnModulePath() throws Exception {
        NativeLoadCases.classifierJarOnModulePath("ffm");
    }
}

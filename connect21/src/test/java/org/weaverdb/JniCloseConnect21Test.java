package org.weaverdb;

import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.extension.ExtendWith;

/**
 * Same JNI close cases on the Java 21 factory.
 */
@ExtendWith(InstallNative.class)
public class JniCloseConnect21Test {

    @Test
    public void closeExecuteHelperAndRepeatedCycles() throws Exception {
        new JniCloseTest().closeExecuteHelperAndRepeatedCycles();
    }

    @Test
    public void childJvmSurvivesClose() throws Exception {
        new JniCloseTest().childJvmSurvivesClose();
    }
}

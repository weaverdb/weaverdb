/*-------------------------------------------------------------------------
 *
 * Confirms connect17 alone selects the JNI Java 17 runtime binding.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;

public class WeaverInitializerSelectionTest {

    @Test
    public void selectsJniRuntimeWithoutConnect21Or25() {
        WeaverRuntime.resetFactorySelection();
        WeaverRuntime.versionProbeAttempted = false;
        Assertions.assertFalse(WeaverRuntime.isAndroidRuntime());
        WeaverRuntimeFactory factory = WeaverRuntime.factory();
        Assertions.assertTrue(WeaverRuntime.versionProbeAttempted);
        Assertions.assertEquals("17", factory.builtFor());
        Assertions.assertFalse(factory.requiresForeignMemory());
        Assertions.assertTrue(factory.isSupported());
        Assertions.assertTrue(factory instanceof org.weaverdb.base.WeaverRuntime17);
    }

    @Test
    public void androidSkipsJavaVersionProbeAndSelectsJni() {
        String vendor = System.getProperty("java.vendor");
        WeaverRuntime.resetFactorySelection();
        WeaverRuntime.versionProbeAttempted = false;
        try {
            System.setProperty("java.vendor", "The Android Project");
            Assertions.assertTrue(WeaverRuntime.isAndroidRuntime());
            WeaverRuntimeFactory factory = WeaverRuntime.factory();
            Assertions.assertFalse(WeaverRuntime.versionProbeAttempted);
            Assertions.assertEquals("17", factory.builtFor());
            Assertions.assertFalse(factory.requiresForeignMemory());
            Assertions.assertTrue(factory instanceof org.weaverdb.base.WeaverRuntime17);
        } finally {
            if (vendor == null) {
                System.clearProperty("java.vendor");
            } else {
                System.setProperty("java.vendor", vendor);
            }
            WeaverRuntime.resetFactorySelection();
        }
    }
}

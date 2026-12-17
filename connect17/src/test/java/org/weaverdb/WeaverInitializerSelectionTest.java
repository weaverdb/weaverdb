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
        WeaverRuntimeFactory factory = WeaverRuntime.factory();
        Assertions.assertEquals("17", factory.builtFor());
        Assertions.assertFalse(factory.requiresForeignMemory());
        Assertions.assertTrue(factory.isSupported());
        Assertions.assertTrue(factory instanceof org.weaverdb.base.WeaverRuntime17);
    }
}

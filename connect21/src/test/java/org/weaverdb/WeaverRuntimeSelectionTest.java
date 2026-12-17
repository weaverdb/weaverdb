/*-------------------------------------------------------------------------
 *
 * Confirms connect21 selects the Java 21 JNI runtime binding.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;

public class WeaverRuntimeSelectionTest {

    @Test
    public void selectsJava21Runtime() {
        WeaverRuntimeFactory factory = WeaverRuntime.factory();
        Assertions.assertEquals("21", factory.builtFor());
        Assertions.assertFalse(factory.requiresForeignMemory());
        Assertions.assertTrue(factory.isSupported());
        Assertions.assertTrue(factory instanceof org.weaverdb.base.WeaverRuntime21);
    }
}

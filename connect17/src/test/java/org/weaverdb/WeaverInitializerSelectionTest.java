/*-------------------------------------------------------------------------
 *
 * Confirms connect17 alone selects the JNI initializer factory.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;

public class WeaverInitializerSelectionTest {

    @Test
    public void selectsJniFactoryWithoutConnect25() {
        WeaverInitializerFactory factory = WeaverInitializer.factory();
        Assertions.assertEquals("17", factory.builtFor());
        Assertions.assertFalse(factory.requiresForeignMemory());
        Assertions.assertTrue(factory.isSupported());
        Assertions.assertTrue(factory instanceof org.weaverdb.base.JniWeaverInitializer);
    }
}

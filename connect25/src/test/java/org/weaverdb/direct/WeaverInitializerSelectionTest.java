/*-------------------------------------------------------------------------
 *
 * Confirms Java 25 + connect25 selects the FFM initializer factory.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb.direct;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.weaverdb.WeaverInitializer;
import org.weaverdb.WeaverInitializerFactory;

public class WeaverInitializerSelectionTest {

    @Test
    public void selectsFfmFactoryOnJava25() {
        Assertions.assertFalse(WeaverInitializer.isAndroidRuntime());
        WeaverInitializerFactory factory = WeaverInitializer.factory();
        Assertions.assertEquals("25", factory.builtFor());
        Assertions.assertTrue(factory.requiresForeignMemory());
        Assertions.assertTrue(factory.isSupported());
        Assertions.assertTrue(factory instanceof DirectWeaverInitializer);
    }
}

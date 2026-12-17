/*-------------------------------------------------------------------------
 *
 * Confirms Java 25 + connect25 selects the FFM runtime binding.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb.direct;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;
import org.weaverdb.WeaverRuntime;
import org.weaverdb.WeaverRuntimeFactory;

public class WeaverInitializerSelectionTest {

    @Test
    public void selectsFfmRuntimeOnJava25() {
        Assertions.assertFalse(WeaverRuntime.isAndroidRuntime());
        WeaverRuntimeFactory factory = WeaverRuntime.factory();
        Assertions.assertEquals("25", factory.builtFor());
        Assertions.assertTrue(factory.requiresForeignMemory());
        Assertions.assertTrue(factory.isSupported());
        Assertions.assertTrue(factory instanceof WeaverRuntime25);
    }
}

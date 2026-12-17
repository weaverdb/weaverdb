/*-------------------------------------------------------------------------
 *
 *
 * Copyright (c) 2000-2024, Myron Scott  <myron@weaverdb.org>
 *
 * All rights reserved.
 * Use of this source code is governed by a BSD-style
 * license that can be found in the LICENSE file.
 *
 *-------------------------------------------------------------------------
 */


package org.weaverdb;

import static org.junit.jupiter.api.Assertions.assertNotNull;


public class TestVersioning {

    @org.junit.jupiter.api.Test
    public void testAutoMethod() throws Exception {
        // lack of loading will result in NPE
        boolean fa = DBReferenceManager.hasLiveConnections();
        assertNotNull(fa);
        assertNotNull(WeaverRuntime.factory());
        org.junit.jupiter.api.Assertions.assertEquals("21", WeaverRuntime.factory().builtFor());
    }
}

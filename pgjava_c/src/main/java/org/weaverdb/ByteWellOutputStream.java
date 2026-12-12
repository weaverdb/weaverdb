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

/*
 * ByteWellOutputStream.java
 *
 * Created on September 14, 2004, 8:24 PM
 */

package org.weaverdb;

import java.io.ByteArrayOutputStream;
import java.util.Arrays;
/**
 *
 * @author  mscott
 */
public class ByteWellOutputStream extends ByteArrayOutputStream {
    
    public ByteWellOutputStream() {
        super(32568);
    }

    public byte[] getByteWell() {
        byte[] pass = Arrays.copyOf(buf, count);
        count = 0;
        return pass;
    }
}

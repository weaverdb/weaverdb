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

import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandleInfo;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
public class JavaFunctionsTest {

    @org.junit.jupiter.api.Test
    public void testAutoMethod() throws Exception {
        MethodHandle handle = MethodHandles.lookup().findVirtual(Integer.class, "toString", MethodType.methodType(String.class));
        System.out.println(handle.toString());
        System.out.println(handle.type().toString());
        System.out.println(handle.type().toMethodDescriptorString());
        System.out.println(handle.type().descriptorString());
        System.out.println(handle.describeConstable().get().toString());
        MethodHandleInfo info = MethodHandles.lookup().revealDirect(handle);
        System.out.println(info.getMethodType().toMethodDescriptorString());
        System.out.println(info.getName());
        System.out.println(info.getDeclaringClass().descriptorString());
        System.out.println(info.getMethodType().descriptorString());
        System.out.println(info.getReferenceKind());
        System.out.println(MethodHandleInfo.referenceKindToString(info.getReferenceKind()));
    }
}

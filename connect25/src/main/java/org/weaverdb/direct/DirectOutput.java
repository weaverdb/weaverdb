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
package org.weaverdb.direct;

import java.lang.foreign.Arena;
import java.lang.foreign.Linker;
import java.lang.foreign.MemorySegment;
import java.lang.foreign.ValueLayout;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.nio.charset.StandardCharsets;
import org.weaverdb.ExecutionException;

/**
 *
 */
class DirectOutput<T> {
    private final static MethodHandle transferOut;
    
    static {
        MethodHandles.Lookup lookup = MethodHandles.lookup();
        MethodHandle temp = null;
        try {
            temp = lookup.findVirtual(DirectOutput.class, "transferOut", MethodType.methodType(int.class, MemorySegment.class, int.class, MemorySegment.class, int.class));
        } catch (IllegalAccessException | NoSuchMethodException ia) {

        }
        transferOut = temp;
    }
    
    private final int index;
    private final TransferType type;
    private MemorySegment upcall;
    private String column;
    private T value;
    private ExecutionException transferError;

    DirectOutput(int index, Class<T> type) {
        this.index = index;
        this.type = TransferType.type(type);
        if (this.type == null) {
            throw new IllegalArgumentException("unsupported bind type: " + type);
        }
    }
    
    int getType() {
        return type.getType();
    }
    
    private int transferOut(MemorySegment user, int type, MemorySegment var, int varSize) {
        try {
            if (varSize < 0) {
                value = null;
                return 0;
            }
            var = var.reinterpret(varSize);
            if (type == DirectWeaverConnection.META) {
                column = new String(var.toArray(ValueLayout.JAVA_BYTE), StandardCharsets.UTF_8);
            } else {
                value = (T)this.type.read(type, var, varSize);
            }
            return varSize;
        } catch (ExecutionException ee) {
            value = null;
            transferError = ee;
            return DirectWeaverConnection.PIPING_ERROR;
        }
    }
    
    T get() {
        return value;
    }
    
    protected void set(T value) {
        this.value = value;
    }
    
    MemorySegment createUpcallStub(Arena arena) {
        MethodHandle target = getTransferFunction().bindTo(this);
        this.upcall = Linker.nativeLinker().upcallStub(target, DirectWeaverConnection.TRANSFER_DESC, arena);
        return this.upcall;
    }
    
    MethodHandle getTransferFunction() {
        return transferOut;
    }
    
    String getName() {
        return column;
    }
    
    int getIndex() {
        return index;
    }
    
    void reset() throws ExecutionException {
        value = null;
        transferError = null;
    }

    void checkError() throws ExecutionException {
        ExecutionException err = transferError;
        transferError = null;
        if (err != null) {
            throw err;
        }
    }
    
    void deactivate() {
       
    }
}

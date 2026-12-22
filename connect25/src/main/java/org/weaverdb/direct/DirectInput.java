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
import static java.lang.foreign.ValueLayout.JAVA_BYTE;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.nio.charset.StandardCharsets;
import org.weaverdb.ExecutionException;
import org.weaverdb.WeaverObjectLoader;

/**
 *
 */
class DirectInput<T> {    
    private static final MethodHandle transferIn;
    
    static {
        MethodHandles.Lookup lookup = MethodHandles.lookup();
        MethodHandle temp = null;
        try {
            temp = lookup.findVirtual(DirectInput.class, "transferIn", MethodType.methodType(int.class, MemorySegment.class, int.class, MemorySegment.class, int.class));
        } catch (IllegalAccessException | NoSuchMethodException ia) {

        }
        transferIn = temp;
    }
    
    private final String name;
    private final TransferType type;
    private MemorySegment upcall;
    private String column;
    private T value;
    private byte[] cachedBytes;
    private ExecutionException transferError;

    DirectInput(String name, Class<T> type) {
        this.name = name;
        this.type = TransferType.type(type);
        if (this.type == null) {
            throw new IllegalArgumentException("unsupported bind type: " + type);
        }
    }
    
    int getType() {
        return type.getType();
    }
    
    private int transferIn(MemorySegment user, int type, MemorySegment var, int varSize) {
        try {
            // Fixed-size writes unbox (Integer.intValue and friends). A null
            // binding must return NULL_VALUE before that, matching JNI transferin.
            if (value == null) {
                return DirectWeaverConnection.NULL_VALUE;
            }
            // WeaverConnection probes BYTEA/TEXT/etc with NULL + LENGTH_QUERY_OP
            // before allocating the transfer buffer (see PassInValue / ExtractBytes).
            if (varSize == DirectWeaverConnection.LENGTH_QUERY_OP
                    || var.equals(MemorySegment.NULL)) {
                if (this.type == TransferType.JAVA) {
                    byte[] serialized = WeaverObjectLoader.java_in(value);
                    cachedBytes = serialized;
                    return serialized == null ? -1 : serialized.length;
                }
                if (value instanceof byte[] bytes) {
                    return bytes.length;
                }
                if (value instanceof String s) {
                    byte[] utf8 = s.getBytes(StandardCharsets.UTF_8);
                    cachedBytes = utf8;
                    return utf8.length;
                }
                return 1;
            }
            if (varSize == DirectWeaverConnection.NULL_CHECK_OP) {
                return value != null ? 1 : -1;
            }
            // Native pointers arrive as zero-length segments; expand like DirectOutput.
            var = var.reinterpret(varSize);
            if (cachedBytes != null && (this.type == TransferType.STRING || this.type == TransferType.JAVA)) {
                if (cachedBytes.length > varSize) {
                    throw new ExecutionException("value exceeds transfer buffer");
                }
                MemorySegment.copy(cachedBytes, 0, var, JAVA_BYTE, 0, cachedBytes.length);
                return cachedBytes.length;
            }
            return this.type.write(value, type, var, varSize);
        } catch (ExecutionException ee) {
            this.transferError = ee;
            return DirectWeaverConnection.TRUNCATION_VALUE;
        }
    }
    
    MemorySegment createUpcallStub(Arena arena) {
        MethodHandle target = getTransferFunction().bindTo(this);
        this.upcall = Linker.nativeLinker().upcallStub(target, DirectWeaverConnection.TRANSFER_DESC, arena);
        return this.upcall;
    }
    
    MethodHandle getTransferFunction() {
        return transferIn;
    }
    
    void set(T value) {
        this.value = value;
        this.cachedBytes = null;
        this.transferError = null;
    }
    
    T get() {
        return value;
    }
    
    String getName() {
        return column;
    }
    
    void reset() {
        value = null;
        cachedBytes = null;
        transferError = null;
    }

    void clearError() {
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

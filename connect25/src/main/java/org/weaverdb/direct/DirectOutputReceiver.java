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

import java.io.IOException;
import java.lang.foreign.MemorySegment;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.nio.ByteBuffer;
import java.nio.channels.WritableByteChannel;
import java.util.function.Supplier;
import org.weaverdb.ExecutionException;


class DirectOutputReceiver<T extends WritableByteChannel> extends DirectOutput<WritableByteChannel> {
    private final static MethodHandle transfer;
    
    static {
        MethodHandles.Lookup lookup = MethodHandles.lookup();
        MethodHandle temp = null;
        try {
            temp = lookup.findVirtual(DirectOutputReceiver.class, "transfer", MethodType.methodType(int.class, MemorySegment.class, int.class, MemorySegment.class, int.class));
        } catch (IllegalAccessException | NoSuchMethodException ia) {

        }
        transfer = temp;
    }

    private final Supplier<T> type;

    DirectOutputReceiver(int index, Supplier<T> type) throws ExecutionException {
        super(index, WritableByteChannel.class);
        this.type = type;
    }
    
    T transform() throws ExecutionException {
        return (T)get();
    }
    
    @Override
    void reset() throws ExecutionException {
        set(type.get());
    }
    
    private int transfer(MemorySegment user, int type, MemorySegment var, int varSize) {
        WritableByteChannel w = super.get();

        if (type == DirectWeaverConnection.META) {
            return varSize < 0 ? 0 : varSize;
        }
        if (varSize < 0 || var == null || var.address() == 0) {
            try {
                if (w != null && w.isOpen()) {
                    w.close();
                }
            } catch (IOException io) {
            }
            return -1;
        }
        try {
            ByteBuffer bb = var.reinterpret(varSize).asByteBuffer();
            int size = 0;
            while (size < varSize) {
                int wrote = w.write(bb);
                if (wrote < 0) {
                    return -1;
                }
                size += wrote;
            }
            return size;
        } catch (IOException io) {
            return -1;
        }
    }

    @Override
    MethodHandle getTransferFunction() {
        return transfer;
    }
    
    
}

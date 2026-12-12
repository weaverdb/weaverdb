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

package org.weaverdb.base;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.channels.Channels;
import java.nio.channels.WritableByteChannel;
import org.weaverdb.ExecutionException;
import org.weaverdb.WeaverObjectLoader;

/**
 *
 * @author  mscott
 */
class BoundOutput<T> extends Bound<T> {

    private final int index;
    private String columnName;
    private Object value;
    private WritableByteChannel channel;

    BoundOutput(int index, Class<T> type) throws ExecutionException {
        super(type);
        this.index = index;
    }
    
    String getName() {
        return columnName;
    }
    
    int getIndex() {
        return index;
    }
    
    void reset() throws ExecutionException {
        value = null;
        channel = null;
    }
    
    void set(T value) {
        this.value = value;
        if (value instanceof WritableByteChannel writable) {
            this.channel = writable;
        } else if (value instanceof OutputStream os) {
            this.channel = Channels.newChannel(os);
        } else {
            this.channel = null;
        }
    }

    T get() throws ExecutionException {
        
        if (value == null) {
            return null;
        }
        try {
            switch (getType()) {
                case Stream:
                case Direct:
                    throw new ExecutionException("streaming type is has no value");
                case BLOB:
                    return getTypeClass().cast(new java.io.ByteArrayInputStream((byte[]) value));
                case Character:
                    if (value instanceof String text) {
                        if (text.isEmpty()) {
                            return null;
                        }
                        return getTypeClass().cast(text.charAt(0));
                    }
                    return getTypeClass().cast(value);
                case Date:
                    if (getTypeClass() == java.time.Instant.class) {
                        java.time.Instant instant = value instanceof java.time.Instant i
                                ? i
                                : ((java.util.Date) value).toInstant();
                        return getTypeClass().cast(instant);
                    }
                    if (value instanceof java.time.Instant instant) {
                        return getTypeClass().cast(java.util.Date.from(instant));
                    }
                    return getTypeClass().cast(value);
                case Java:
                    return getTypeClass().cast(WeaverObjectLoader.java_out((byte[]) value));
                default:
                    return getTypeClass().cast(value);
            }
        } catch (ClassCastException exp) {
            throw new ExecutionException("type cast exception", exp);
        }
    }
    
    boolean isNull() {
        return value == null;
    }

    private int pipeOut(java.nio.ByteBuffer data) throws IOException {
        if (value == null) {
            return -1;
        }

        if (data == null) { // close op
            channel.close();
            return -1;
        }
        int consumed = 0;
        while (data.hasRemaining()) {
            int part = channel.write(data);
            if (part >= 0) {
                consumed += part;
            } else {
                return part;
            }
        }
        return consumed;
    }
}

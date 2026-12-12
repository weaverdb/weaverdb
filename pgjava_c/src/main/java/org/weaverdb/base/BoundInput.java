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

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.channels.Channels;
import java.nio.channels.ReadableByteChannel;
import org.weaverdb.ExecutionException;
import org.weaverdb.WeaverObjectLoader;

/**
 *
 * @author  mscott
 */
class BoundInput<T> extends Bound<T> {

    private final String name;
    private Object value;
    private ReadableByteChannel channel;

    BoundInput(String name, Class<T> type) throws ExecutionException {
        super(type);
        this.name = name;
    }  
  
    String getName() {
        return name;
    }

    void setChannel(java.nio.channels.ReadableByteChannel value) {
        this.value = value;
        this.channel = value;
    }
    
    void set(T value) throws ExecutionException {        
        if ( value == null ) {
            this.value = null;
            this.channel = null;
            return;
        }
        
        switch (getType()) {
            case BLOB:
            case Binary:
                if (value instanceof InputStream is) {
                    this.value = readStreamBytes(is);
                } else if (value instanceof ByteArrayOutputStream baos) {
                    this.value = baos.toByteArray();
                } else if (value instanceof byte[]) {
                    this.value = value;
                } else {
                    throw new ExecutionException("invalid type conversion for " + getType() + " from " + value.getClass().getName());
                }
                break;
            case Direct:
            case Stream:
                this.value = value;
                this.channel = value instanceof ReadableByteChannel readable
                        ? readable
                        : value instanceof InputStream inputStream
                            ? Channels.newChannel(inputStream)
                            : null;
                break;
            case Character:
                if (value instanceof Character character) {
                    this.value = character;
                } else {
                    throw new ExecutionException("invalid type conversion for Character from " + value.getClass().getName());
                }
                break;

            case String:
                this.value = value;
                break;
            case Boolean:
                if (value instanceof Boolean) {
                    this.value = value;
                } else if (value instanceof Integer sb) {
                    this.value = (sb != 0);
                } else {
                    throw new ExecutionException("invalid type conversion for Boolean from " + value.getClass().getName());
                }
                break;
            case Integer:
                if (value instanceof Boolean sb) {
                    this.value = (sb) ? 1 : 0;
                } else if (value instanceof Integer) {
                    this.value = value;
                } else {
                    throw new ExecutionException("invalid type conversion for Integer from " + value.getClass().getName());
                }
                break;

            case Date:
                if (value instanceof java.util.Date) {
                    this.value = value;
                } else if (value instanceof java.time.Instant instant) {
                    this.value = java.util.Date.from(instant);
                } else {
                    throw new ExecutionException("invalid type conversion for Date from " + value.getClass().getName());
                }
                break;
            case Long:
                if (value instanceof java.lang.Long) {
                    this.value = value;
                } else {
                    throw new ExecutionException("invalid type conversion for Long from " + value.getClass().getName());
                }
                break;
            case Java:
                byte[] binary = WeaverObjectLoader.java_in(value);
                this.value = binary;
                break;
            case Double:
                if (value instanceof Double) {
                    this.value = value;
                } else {
                    throw new ExecutionException("invalid type conversion for Double from " + value.getClass().getName());
                }
                break;
            case Float:
                if (value instanceof Float) {
                    this.value = value;
                } else {
                    throw new ExecutionException("invalid type conversion for Float from " + value.getClass().getName());
                }
                break;
            default:
            {
                throw new ExecutionException("invalid type conversion for " + getType().toString() + " from " + value.getClass().getName());
            }
        }
    }

    void setObject(Object obj) throws ExecutionException {
        try {
            set(getTypeClass().cast(obj));
        } catch (ClassCastException cast) {
            throw new ExecutionException(cast);
        }
    }

    private static byte[] readStreamBytes(InputStream is) {
        try {
            return is.readAllBytes();
        } catch (IOException ioe) {
            return new byte[0];
        }
    }

    private int pipeIn(java.nio.ByteBuffer data) throws IOException {
        if (data == null) {
            return value != null ? 1 : -1;  // null check
        }
        if (channel == null) {
            return -1;
        }
        return channel.read(data);
    }
}

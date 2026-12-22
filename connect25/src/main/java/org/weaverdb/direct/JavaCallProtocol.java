package org.weaverdb.direct;

import java.lang.foreign.MemorySegment;
import java.lang.foreign.ValueLayout;
import java.nio.charset.StandardCharsets;

/**
 * Defines the binary protocol used for FFM upcall-based Java function invocation
 * (replacing the old JNI path for LANGUAGE 'java' functions).
 *
 * This is the contract between the native WeaverDB engine (C) and the Java invoker.
 *
 * Versioning: The first 4 bytes of the argBlock can eventually carry a protocol version.
 * For v1 we keep things extremely simple.
 */
public final class JavaCallProtocol {

    private JavaCallProtocol() {}

    // ====================== Type Tags (match Weaver type Oids where sensible) ======================

    public static final int TAG_INT4       = DirectWeaverConnection.INT;
    public static final int TAG_INT8       = DirectWeaverConnection.LONG;
    public static final int TAG_FLOAT8     = DirectWeaverConnection.DOUBLE;
    public static final int TAG_BOOL       = DirectWeaverConnection.BOOLEAN;
    public static final int TAG_VARCHAR    = DirectWeaverConnection.STRING;
    public static final int TAG_JAVA_OBJECT= DirectWeaverConnection.JAVA;

    // Special internal tags
    public static final int TAG_NULL       = -1;
    public static final int TAG_NEED_MORE  = -98;   // Result needs a larger buffer (required byte size in length field)
    public static final int TAG_ERROR      = -99;   // Error reported from Java (message in payload)

    // ====================== Arg Block Format (v1) ======================
    //
    // Layout:
    //   [int32 numArgs]
    //   for each arg:
    //       [int32 typeTag]
    //       [int32 lengthInBytes]     // for primitives usually 4/8, for JAVA_OBJECT = serialized length
    //       [bytes data]
    //
    // Strings (VARCHAR) are sent as UTF-8 bytes (no trailing null required).
    // JAVA_OBJECT uses the same serialization format as WeaverObjectLoader.java_in / java_out.
    //
    // The result block uses the exact same format but for exactly one value (numArgs is always 1 or 0 for void).

    public static final int HEADER_SIZE = 4; // numArgs

    /* Packed protocol fields are not naturally aligned. */
    private static final ValueLayout.OfInt INT4 = ValueLayout.JAVA_INT.withByteAlignment(1);
    private static final ValueLayout.OfLong INT8 = ValueLayout.JAVA_LONG.withByteAlignment(1);
    private static final ValueLayout.OfDouble FLOAT8 = ValueLayout.JAVA_DOUBLE.withByteAlignment(1);

    public static int writeInt4(MemorySegment buf, long offset, int value) {
        buf.set(INT4, offset, value);
        return 4;
    }

    public static int writeInt8(MemorySegment buf, long offset, long value) {
        buf.set(INT8, offset, value);
        return 8;
    }

    public static int writeFloat8(MemorySegment buf, long offset, double value) {
        buf.set(FLOAT8, offset, value);
        return 8;
    }

    public static int writeBool(MemorySegment buf, long offset, boolean value) {
        buf.set(ValueLayout.JAVA_BOOLEAN, offset, value);
        return 1;
    }

    public static int writeBytes(MemorySegment buf, long offset, byte[] data) {
        MemorySegment.copy(data, 0, buf, ValueLayout.JAVA_BYTE, offset, data.length);
        return data.length;
    }

    // ====================== Simple Reader Helpers ======================

    public static int readInt4(MemorySegment buf, long offset) {
        return buf.get(INT4, offset);
    }

    public static long readInt8(MemorySegment buf, long offset) {
        return buf.get(INT8, offset);
    }

    public static double readFloat8(MemorySegment buf, long offset) {
        return buf.get(FLOAT8, offset);
    }

    public static boolean readBool(MemorySegment buf, long offset) {
        return buf.get(ValueLayout.JAVA_BOOLEAN, offset);
    }

    public static byte[] readBytes(MemorySegment buf, long offset, int length) {
        byte[] out = new byte[length];
        MemorySegment.copy(buf, ValueLayout.JAVA_BYTE, offset, out, 0, length);
        return out;
    }

    public static String readString(MemorySegment buf, long offset, int length) {
        byte[] bytes = readBytes(buf, offset, length);
        return new String(bytes, StandardCharsets.UTF_8);
    }

    // =====================================================================
    // Error and growth signaling support between Java and C
    // =====================================================================

    /**
     * Writes a TAG_NEED_MORE header informing C of the exact buffer size
     * required to receive the staged result without re-executing the method.
     */
    public static void writeNeedMore(MemorySegment resultOut, int requiredBytes) {
        if (resultOut == null || resultOut.byteSize() < 12) {
            return;
        }
        writeInt4(resultOut, 0, 1);
        writeInt4(resultOut, 4, TAG_NEED_MORE);
        writeInt4(resultOut, 8, requiredBytes);
    }

    /**
     * Writes an error result into the given buffer using the protocol.
     * Truncates long error messages to fit the available buffer space.
     * The C side will turn this into a proper elog(ERROR).
     */
    public static void writeError(MemorySegment resultOut, String message) {
        if (resultOut == null || resultOut.byteSize() < 12) {
            return;
        }
        if (message == null) message = "Unknown Java error";

        byte[] msgBytes = message.getBytes(StandardCharsets.UTF_8);
        int maxPayload = (int) Math.min(msgBytes.length, resultOut.byteSize() - 12);

        writeInt4(resultOut, 0, 1);
        long off = 4;
        writeInt4(resultOut, off, TAG_ERROR); off += 4;
        writeInt4(resultOut, off, maxPayload); off += 4;
        if (maxPayload > 0) {
            MemorySegment.copy(msgBytes, 0, resultOut, ValueLayout.JAVA_BYTE, off, maxPayload);
        }
    }

}

/*-------------------------------------------------------------------------
 *
 * Packed bit codec matching bytea_to_bit / bit_to_bytea.
 *
 *-------------------------------------------------------------------------
 */

package org.weaverdb.vector.pg;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.BitSet;
import java.util.Objects;

/**
 * Encode/decode bit embeddings as native-endian {@code byte[]} for SQL
 * {@code bytea_to_bit} / {@code bit_to_bytea}.
 * <p>
 * Layout: {@code int32 bit_length | MSB-first packed bits}
 * (same packing as PostgreSQL varbit / InitBitVector).
 */
public final class BitVector {

    private BitVector() {}

    /**
     * Encode bits from a boolean array (index 0 = MSB of first data byte).
     */
    public static byte[] encode(boolean... bits) {
        if (bits == null || bits.length == 0) {
            throw new IllegalArgumentException("bit length must be at least 1");
        }
        int bytes = (bits.length + 7) / 8;
        byte[] out = new byte[Integer.BYTES + bytes];
        ByteBuffer.wrap(out).order(ByteOrder.nativeOrder()).putInt(bits.length);
        for (int i = 0; i < bits.length; i++) {
            if (bits[i]) {
                out[Integer.BYTES + (i >>> 3)] |= (byte) (0x80 >>> (i & 7));
            }
        }
        return out;
    }

    /**
     * Encode from a {@link BitSet}; bits {@code 0..bitLength-1} are used
     * with bit 0 as the MSB of the first packed byte.
     */
    public static byte[] encode(BitSet bits, int bitLength) {
        Objects.requireNonNull(bits, "bits");
        if (bitLength < 1) {
            throw new IllegalArgumentException("bit length must be at least 1");
        }
        int bytes = (bitLength + 7) / 8;
        byte[] out = new byte[Integer.BYTES + bytes];
        ByteBuffer.wrap(out).order(ByteOrder.nativeOrder()).putInt(bitLength);
        for (int i = bits.nextSetBit(0); i >= 0 && i < bitLength; i = bits.nextSetBit(i + 1)) {
            out[Integer.BYTES + (i >>> 3)] |= (byte) (0x80 >>> (i & 7));
        }
        return out;
    }

    /** Decode to a boolean array (index 0 = MSB of first data byte). */
    public static boolean[] decode(byte[] blob) {
        if (blob == null || blob.length < Integer.BYTES) {
            throw new IllegalArgumentException("bytea too short for bit length header");
        }
        int bitLength = ByteBuffer.wrap(blob).order(ByteOrder.nativeOrder()).getInt();
        if (bitLength < 1) {
            throw new IllegalArgumentException("bit length must be at least 1");
        }
        int bytes = (bitLength + 7) / 8;
        if (blob.length != Integer.BYTES + bytes) {
            throw new IllegalArgumentException("bytea length does not match bit length");
        }
        boolean[] out = new boolean[bitLength];
        for (int i = 0; i < bitLength; i++) {
            out[i] = (blob[Integer.BYTES + (i >>> 3)] & (0x80 >>> (i & 7))) != 0;
        }
        return out;
    }

    public static int bitLength(byte[] blob) {
        if (blob == null || blob.length < Integer.BYTES) {
            throw new IllegalArgumentException("bytea too short for bit length header");
        }
        return ByteBuffer.wrap(blob).order(ByteOrder.nativeOrder()).getInt();
    }
}

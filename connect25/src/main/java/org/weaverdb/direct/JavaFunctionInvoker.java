package org.weaverdb.direct;

import java.lang.foreign.Arena;
import java.lang.foreign.FunctionDescriptor;
import java.lang.foreign.Linker;
import java.lang.foreign.MemorySegment;
import java.lang.invoke.MethodHandle;
import java.lang.invoke.MethodHandles;
import java.lang.invoke.MethodType;
import java.util.concurrent.ConcurrentHashMap;
import org.weaverdb.WeaverObjectLoader;
import static java.lang.foreign.ValueLayout.ADDRESS;
import static java.lang.foreign.ValueLayout.JAVA_INT;

/**
 * FFM-based invoker for WeaverDB Java stored procedures / functions (LANGUAGE 'java').
 *
 * LONG-TERM STRATEGY:
 *   This is the primary mechanism for Java function execution when using the
 *   FFM runtime selected by WeaverRuntime on Java 25+. The legacy JNI path in the
 *   C backend is retained only for backward compatibility.
 *
 * THREAD SAFETY & ARENA LIFETIME NOTES (critical for upcalls):
 *
 * - This object is called via FFM upcall from native database threads.
 *   These threads are not Java threads initially; the JVM attaches them as needed.
 *
 * - The upcall stub is created with Arena.global() (see createUpcallStub) to
 *   ensure it remains valid for the entire process lifetime.
 *
 * - Concurrent calls from multiple database threads are possible and expected.
 *   The MethodHandle cache uses ConcurrentHashMap. The rest of the invoke path
 *   is stateless per call (except for object serialization via WeaverObjectLoader).
 *
 * - Do not capture or close the Arena used for the upcall stub yourself.
 *
 * This class is responsible for:
 * - Receiving upcalls from the native engine when a Java function needs to be executed.
 * - Caching MethodHandles for target methods for performance.
 * - Performing the actual invocation using MethodHandles (no reflection after initial lookup).
 *
 * The native side (via FFM upcall stub) will call into the method exposed by createUpcallStub().
 */
public final class JavaFunctionInvoker {

    private static final Linker LINKER = Linker.nativeLinker();

    // Cache: key = "className.methodName:descriptor"
    private final ConcurrentHashMap<String, MethodHandle> methodCache = new ConcurrentHashMap<>();

    // Staged oversized result per thread so C can retry with a larger buffer
    // without re-executing side-effecting Java methods.
    private final ThreadLocal<byte[]> pendingResult = new ThreadLocal<>();

    private final MethodHandles.Lookup lookup = MethodHandles.publicLookup();

    private MethodHandle resolveHandle(String classStr, String methodStr, String descStr, int isStaticFlag) {
        try {
            Class<?> clazz = Class.forName(classStr);
            MethodType fullMt = MethodType.fromMethodDescriptorString(descStr, clazz.getClassLoader());
            /*
             * FunctionInstaller stores the JVM descriptor without a receiver.
             * SQL nargs is one larger than the descriptor for instance methods.
             */
            if (isStaticFlag == 1) {
                try {
                    return lookup.findStatic(clazz, methodStr, fullMt);
                } catch (NoSuchMethodException | IllegalAccessException e) {
                    return lookup.findVirtual(clazz, methodStr, fullMt);
                }
            }
            try {
                return lookup.findVirtual(clazz, methodStr, fullMt);
            } catch (NoSuchMethodException | IllegalAccessException e) {
                return lookup.findStatic(clazz, methodStr, fullMt);
            }
        } catch (RuntimeException e) {
            throw e;
        } catch (Exception e) {
            throw new RuntimeException("Failed to resolve Java function handle: "
                    + classStr + "." + methodStr + ":" + descStr, e);
        }
    }

    /**
     * === Java Call Protocol v1 (defined in JavaCallProtocol) ===
     *
     * Upcall signature (seen by native code):
     *   int invoke(
     *       MemorySegment classNameUtf8,
     *       MemorySegment methodNameUtf8,
     *       MemorySegment methodDescriptorUtf8,
     *       int isStatic,
     *       MemorySegment argData,
     *       int argDataLen,
     *       MemorySegment resultOut,
     *       int resultOutLen
     *   )
     *
     * Return codes:
     *   0  = complete result written into resultOut
     *   1  = resultOut too small; TAG_NEED_MORE with required byte size written
     *        and full result staged on this thread for a drain call (argData == NULL, argDataLen == 0)
     *  -1  = Java exception; TAG_ERROR written into resultOut
     *
     * See JavaCallProtocol.java for the exact binary layout.
     */
    private int invoke(
            MemorySegment className,      // const char* (null-terminated UTF-8)
            MemorySegment methodName,     // const char* (null-terminated UTF-8)
            MemorySegment methodDesc,     // const char* (null-terminated UTF-8)
            int isStaticFlag,
            MemorySegment argData,        // const char* raw arg block (NULL/len=0 to drain staged result)
            int argDataLen,
            MemorySegment resultOut,      // char* writable result buffer
            int resultOutLen
    ) {
        try {
            if (resultOutLen > 0) {
                resultOut = resultOut.reinterpret(resultOutLen);
            }

            if (argData == null || argData.address() == 0L || argDataLen == 0) {
                byte[] staged = pendingResult.get();
                if (staged == null) {
                    throw new IllegalStateException("No staged Java function result available");
                }
                if (staged.length <= resultOutLen) {
                    JavaCallProtocol.writeBytes(resultOut, 0, staged);
                    pendingResult.remove();
                    return 0;
                }
                JavaCallProtocol.writeNeedMore(resultOut, staged.length);
                return 1;
            }

            pendingResult.remove();

            if (argDataLen > 0) {
                argData = argData.reinterpret(argDataLen);
            }
            String classStr = className.reinterpret(4096).getString(0).replace('/', '.');
            methodName = methodName.reinterpret(4096);
            methodDesc = methodDesc.reinterpret(4096);
            String methodStr = methodName.getString(0);
            String descStr = methodDesc.getString(0);

            String cacheKey = classStr + "." + methodStr + ":" + descStr + ":" + isStaticFlag;

            MethodHandle mh = methodCache.computeIfAbsent(cacheKey,
                    key -> resolveHandle(classStr, methodStr, descStr, isStaticFlag));

            // Always parse the actual number of arguments sent from C (includes receiver for instance methods)
            int numArgsFromProtocol = JavaCallProtocol.readInt4(argData, 0);
            Object[] allArgs = parseArguments(argData, argDataLen, numArgsFromProtocol);

            if (isStaticFlag != 1 && allArgs.length == 0) {
                throw new IllegalStateException("Instance method called with no receiver argument");
            }
            Object result = mh.invokeWithArguments(allArgs);

            return writeResultOrStage(resultOut, resultOutLen, result);

        } catch (Throwable t) {
            pendingResult.remove();
            String msg = t.getClass().getSimpleName() + ": " + t.getMessage();
            if (t.getCause() != null) {
                msg += " (caused by " + t.getCause().getClass().getSimpleName() + ")";
            }
            try {
                if (resultOutLen > 0 && resultOut.byteSize() < resultOutLen) {
                    resultOut = resultOut.reinterpret(resultOutLen);
                }
                JavaCallProtocol.writeError(resultOut, msg);
            } catch (Throwable ignored) {
                /* result buffer unusable; C still sees rc != 0 */
            }
            return -1;
        }
    }

    /**
     * Parses arguments from the protocol block.
     * @param argData        the serialized argument data (per JavaCallProtocol)
     * @param len            length of the block
     * @param maxToParse     maximum number of arguments to parse (use 0 or negative for "all available")
     */
    private Object[] parseArguments(MemorySegment argData, int len, int maxToParse) {
        if (len < 4) return new Object[0];

        int numArgs = JavaCallProtocol.readInt4(argData, 0);
        if (numArgs <= 0) return new Object[0];
        int toParse = (maxToParse > 0) ? Math.min(numArgs, maxToParse) : numArgs;
        Object[] args = new Object[toParse];
        long offset = 4;

        for (int i = 0; i < args.length; i++) {
            if (offset + 8 > len) {
                throw new IllegalArgumentException("Truncated Java call argument header at arg " + i);
            }

            int tag = JavaCallProtocol.readInt4(argData, offset); offset += 4;
            int valueLen = JavaCallProtocol.readInt4(argData, offset); offset += 4;
            if (valueLen < 0 || offset + valueLen > len) {
                throw new IllegalArgumentException("Invalid Java call argument length " + valueLen + " at arg " + i);
            }

            switch (tag) {
                case JavaCallProtocol.TAG_INT4:
                    if (offset + 4 > len) throw new IllegalArgumentException("Truncated INT4 argument");
                    args[i] = JavaCallProtocol.readInt4(argData, offset);
                    offset += 4;
                    break;
                case JavaCallProtocol.TAG_INT8:
                    if (offset + 8 > len) throw new IllegalArgumentException("Truncated INT8 argument");
                    args[i] = JavaCallProtocol.readInt8(argData, offset);
                    offset += 8;
                    break;
                case JavaCallProtocol.TAG_FLOAT8:
                    if (offset + 8 > len) throw new IllegalArgumentException("Truncated FLOAT8 argument");
                    args[i] = JavaCallProtocol.readFloat8(argData, offset);
                    offset += 8;
                    break;
                case JavaCallProtocol.TAG_BOOL:
                    if (offset + 1 > len) throw new IllegalArgumentException("Truncated BOOL argument");
                    args[i] = JavaCallProtocol.readBool(argData, offset);
                    offset += 1;
                    break;
                case JavaCallProtocol.TAG_VARCHAR:
                    args[i] = JavaCallProtocol.readString(argData, offset, valueLen);
                    offset += valueLen;
                    break;
                case JavaCallProtocol.TAG_JAVA_OBJECT:
                    byte[] serialized = JavaCallProtocol.readBytes(argData, offset, valueLen);
                    args[i] = WeaverObjectLoader.java_out(serialized);
                    offset += valueLen;
                    break;
                case JavaCallProtocol.TAG_NULL:
                    args[i] = null;
                    break;
                default:
                    offset += valueLen;
                    args[i] = null;
            }
        }
        return args;
    }

    private int writeResultOrStage(MemorySegment resultOut, int resultOutLen, Object result) {
        if (result == null) {
            return emitFixedOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_NULL, 0, null);
        }
        if (result instanceof Integer) {
            return emitFixedOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_INT4, 4, result);
        }
        if (result instanceof Long) {
            return emitFixedOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_INT8, 8, result);
        }
        if (result instanceof Double || result instanceof Float) {
            return emitFixedOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_FLOAT8, 8, result);
        }
        if (result instanceof Boolean) {
            return emitFixedOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_BOOL, 1, result);
        }
        if (result instanceof String s) {
            byte[] utf8 = s.getBytes(java.nio.charset.StandardCharsets.UTF_8);
            return emitBytesOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_VARCHAR, utf8);
        }
        byte[] serialized = WeaverObjectLoader.java_in(result);
        if (serialized == null) {
            throw new IllegalArgumentException("Cannot serialize " + result.getClass().getName()
                    + " as a Java SQL value (not Serializable?)");
        }
        return emitBytesOrStage(resultOut, resultOutLen, JavaCallProtocol.TAG_JAVA_OBJECT, serialized);
    }

    private int emitFixedOrStage(MemorySegment resultOut, int resultOutLen, int tag, int payloadLen, Object value) {
        int needed = 12 + payloadLen;
        if (needed <= resultOutLen) {
            writeFixed(resultOut, tag, payloadLen, value);
            return 0;
        }
        byte[] staged = new byte[needed];
        writeFixed(MemorySegment.ofArray(staged), tag, payloadLen, value);
        pendingResult.set(staged);
        JavaCallProtocol.writeNeedMore(resultOut, needed);
        return 1;
    }

    private static void writeFixed(MemorySegment dest, int tag, int payloadLen, Object value) {
        JavaCallProtocol.writeInt4(dest, 0, 1);
        JavaCallProtocol.writeInt4(dest, 4, tag);
        JavaCallProtocol.writeInt4(dest, 8, payloadLen);
        switch (tag) {
            case JavaCallProtocol.TAG_NULL:
                break;
            case JavaCallProtocol.TAG_INT4:
                JavaCallProtocol.writeInt4(dest, 12, (Integer) value);
                break;
            case JavaCallProtocol.TAG_INT8:
                JavaCallProtocol.writeInt8(dest, 12, (Long) value);
                break;
            case JavaCallProtocol.TAG_FLOAT8:
                double d = (value instanceof Float f) ? f.doubleValue() : (Double) value;
                JavaCallProtocol.writeFloat8(dest, 12, d);
                break;
            case JavaCallProtocol.TAG_BOOL:
                JavaCallProtocol.writeBool(dest, 12, (Boolean) value);
                break;
            default:
                throw new IllegalStateException("Unexpected fixed tag " + tag);
        }
    }

    private int emitBytesOrStage(MemorySegment resultOut, int resultOutLen, int tag, byte[] payload) {
        int needed = 12 + payload.length;
        if (needed <= resultOutLen) {
            writeBytesBlock(resultOut, tag, payload);
            return 0;
        }
        byte[] staged = new byte[needed];
        writeBytesBlock(MemorySegment.ofArray(staged), tag, payload);
        pendingResult.set(staged);
        JavaCallProtocol.writeNeedMore(resultOut, needed);
        return 1;
    }

    private static void writeBytesBlock(MemorySegment dest, int tag, byte[] payload) {
        JavaCallProtocol.writeInt4(dest, 0, 1);
        JavaCallProtocol.writeInt4(dest, 4, tag);
        JavaCallProtocol.writeInt4(dest, 8, payload.length);
        if (payload.length > 0) {
            JavaCallProtocol.writeBytes(dest, 12, payload);
        }
    }

    /**
     * Creates the upcall stub that can be passed to native code via WRegisterJavaFunctionInvoker.
     *
     * The resulting function pointer must match this exact C signature:
     *
     *   int invoker(
     *       const char *className,   // null-terminated UTF-8
     *       const char *methodName,
     *       const char *methodDesc,
     *       int         isStatic,    // 1 = static, 0 = instance
     *       const char *argData,     // binary block per JavaCallProtocol v1
     *       int         argDataLen,
     *       char       *resultOut,   // writable buffer
     *       int         resultOutLen
     *   );
     *
     * See also: JavaCallProtocol.java for the arg/result block layout.
     */
    public MemorySegment createUpcallStub() {
        MethodHandle target;
        try {
            target = MethodHandles.lookup()
                    .findVirtual(JavaFunctionInvoker.class, "invoke",
                            MethodType.methodType(int.class,
                                    MemorySegment.class, MemorySegment.class, MemorySegment.class,
                                    int.class, MemorySegment.class, int.class, MemorySegment.class, int.class))
                    .bindTo(this);
        } catch (NoSuchMethodException | IllegalAccessException e) {
            throw new RuntimeException("Failed to create invoker upcall", e);
        }

        FunctionDescriptor desc = FunctionDescriptor.of(
                JAVA_INT,
                ADDRESS,   // className   (const char*)
                ADDRESS,   // methodName  (const char*)
                ADDRESS,   // methodDesc  (const char*)
                JAVA_INT,  // isStatic
                ADDRESS,   // argData     (const char* raw argument block per JavaCallProtocol)
                JAVA_INT,  // argDataLen
                ADDRESS,   // resultOut   (char* writable buffer for result per JavaCallProtocol)
                JAVA_INT   // resultOutLen
        );

        // IMPORTANT: We use Arena.global() here because this upcall stub must remain
        // valid for the entire lifetime of the database process and can be invoked
        // at any time from native database threads (which may be different from
        // Java threads).
        //
        // Arena.ofAuto() is NOT safe for long-lived upcalls — the arena (and thus
        // the validity of the stub) can be collected by the GC at unpredictable times.
        //
        // Arena.global() ensures the stub lives until the JVM shuts down, which
        // matches the required lifetime for a database embedded in a long-running
        // Java process.
        return LINKER.upcallStub(target, desc, Arena.global());
    }

    // Convenience for testing / future direct Java usage
    public static JavaFunctionInvoker getDefault() {
        return new JavaFunctionInvoker();
    }
}

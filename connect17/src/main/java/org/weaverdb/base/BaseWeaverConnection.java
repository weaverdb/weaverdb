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
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.ref.PhantomReference;
import java.lang.ref.ReferenceQueue;
import java.nio.channels.Channels;
import java.nio.channels.WritableByteChannel;
import java.util.Collection;
import java.util.HashMap;
import java.util.Map;
import java.util.Optional;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Supplier;

import java.util.logging.Level;
import java.util.logging.Logger;
import org.weaverdb.DBReference;
import org.weaverdb.ExecutionException;
import org.weaverdb.Input;
import org.weaverdb.Output;
import org.weaverdb.Statement;
import org.weaverdb.StreamingTransformer;

class BaseWeaverConnection implements DBReference {
    
    private static final Logger   LOGGING = Logger.getLogger("Connection");
    
    public final static int bindString = 2;
    public final static int bindDouble = 3;
    public final static int bindFloat = 9;
    public final static int bindShort = 8;
    public final static int bindInteger = 1;
    public final static int bindBinary = 6;
    public final static int bindBLOB = 7;
    public final static int bindCharacter = 4;
    public final static int bindBoolean = 5;
    public final static int bindDate = 12;
    public final static int bindLong = 13;
    public final static int bindFunction = 20;
    public final static int bindSlot = 30;
    public final static int bindJava = 40;
    public final static int bindText = 41;
    public final static int bindStream = 42;
    public final static int bindDirect = 43;
    public final static int bindNull = 0;
    
    private final long nativePointer;
    private final AtomicBoolean isOpen = new AtomicBoolean(true);
    private final StreamingTransformer transformer;
    private final boolean subConnection;
    private final ConnectionGuard guard;
    
    private long transactionId;
    
    private final Map<Long, StatementRef> liveStatements = new ConcurrentHashMap<>();
    private static final Map<Long, ConnectionRef> liveConnections = new ConcurrentHashMap<>();
    private final ReferenceQueue<Statement> statements = new ReferenceQueue<>();
    private static final ReferenceQueue<BaseWeaverConnection> connections = new ReferenceQueue<>();
        
    private BaseWeaverConnection(long nativePointer) {
        this.nativePointer = nativePointer;
        this.transformer = null;
        this.subConnection = true;
        this.guard = ConnectionGuard.create();
    }

    private BaseWeaverConnection(String username, String password, String database, StreamingTransformer version) {
        nativePointer = connectToDatabaseWithUsername(username, password, database);
        this.transformer = version;
        this.subConnection = false;
        this.guard = ConnectionGuard.create();
    }
    
    private BaseWeaverConnection(String db, StreamingTransformer version) {
        nativePointer = connectToDatabaseAnonymously(db);
        this.transformer = version;
        this.subConnection = false;
        this.guard = ConnectionGuard.create();
    }
    
    static BaseWeaverConnection connectAnonymously(String db, StreamingTransformer version) {
        return registerConnection(new BaseWeaverConnection(db, version));
    }
    
    static BaseWeaverConnection connectUser(String username, String password, String database, StreamingTransformer version) {
        return registerConnection(new BaseWeaverConnection(username, password, database, version));
    }

    private static BaseWeaverConnection registerConnection(BaseWeaverConnection connect) {
        closeDiscardedConnections();
        if (connect.isValid()) {
            liveConnections.put(connect.nativePointer, new ConnectionRef(connect, connections));
            return connect;
        }
        try {
            connect.close();
        } catch (ExecutionException ee) {
            LOGGING.log(Level.WARNING, "Error disposing connection", ee);
        }
        return null;
    }
    
    private static void closeDiscardedConnections() {
        ConnectionRef ref = (ConnectionRef)connections.poll();
        while (ref != null) {
            ref = liveConnections.remove(ref.link);
            if (ref != null && ref.dispose()) {
                LOGGING.log(Level.FINE, "disposing unclosed connection");
                disposeConnection(ref.link);
            }
            ref = (ConnectionRef)connections.poll();
        }
    }
    
    @Override
    public boolean isValid() {
        return nativePointer != 0 && isOpen.get();
    }

    private long connectToDatabaseAnonymously(String db) {
        return connectToDatabase(null, null, db);
    }
    
    private long connectToDatabaseWithUsername(String name, String password, String database) {
        return connectToDatabase(name, password, database);
    }

    private long connectToDatabase(String name, String password, String database) {
        try {
            return grabConnection(name, password, database);
        } catch (ExecutionException ee) {
            return 0L;
        }
    }

    @Override
    public void close() throws ExecutionException {
        /*
         * Close may run on another thread. Destroy rebinds a Java helper
         * when canJump is false, and does not join a JVM carrier.
         */
        if (transformer != null) {
            transformer.close();
        }
        dispose();
    }

    private synchronized void dispose() throws ExecutionException {
        if (nativePointer != 0 && isOpen.compareAndSet(true, false)) {
            ConnectionRef ref = liveConnections.remove(nativePointer);
            if (ref != null && ref.dispose()) {
                disposeConnection(nativePointer);
            }
        } else {
            isOpen.set(false);
        }
    }

    @Override
    public DBReference helper() throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            if (nativePointer == 0) {
                throw new ExecutionException("could not create sub connection");
            }
            if (subConnection) {
                throw new ExecutionException("a sub-connection cannot spawn children");
            }
            long created = connectSubConnection();
            if (created == 0) {
                throw new ExecutionException("could not create sub connection");
            }
            BaseWeaverConnection helper = new BaseWeaverConnection(created);
            liveConnections.put(created, new ConnectionRef(helper, connections));
            return helper;
        }
    }

    private ConnectionGuard.Use enter() {
        return guard.enter();
    }

    private ConnectionGuard.Use use() throws ExecutionException {
        ConnectionGuard.Use claim = enter();
        if (!isOpen.get()) {
            claim.close();
            throw new ExecutionException("connection closed");
        }
        return claim;
    }

    private <T> Input<T> guardedInput(Input.Setter<T> setter) {
        return new Input<>(value -> {
            try (ConnectionGuard.Use ignored = enter()) {
                setter.value(value);
            }
        });
    }

    private <T> Output<T> guardedOutput(Supplier<String> name, Output.Getter<T> getter, int index) {
        return new Output<>(() -> {
            try (ConnectionGuard.Use ignored = enter()) {
                return name.get();
            }
        }, () -> {
            try (ConnectionGuard.Use ignored = enter()) {
                return getter.value();
            }
        }, index);
    }

    public String idDatabaseRoots() {
        return "Weaver";
    }

    @Override
    public long begin() throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            if (transactionId == 0) {
                transactionId = beginTransaction();
                return transactionId;
            } else {
                throw new ExecutionException("transaction already active");
            }
        }
    }

    public void prepare() throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            prepareTransaction();
        }
    }

    @Override
    public void cancel() throws ExecutionException {
        /*
         * Callable from another thread while the owner is inside a statement.
         * The native cancel only raises the env flag.
         */
        if (nativePointer == 0) {
            return;
        }
        cancelTransaction();
    }

    @Override
    public void abort() {
        try (ConnectionGuard.Use ignored = enter()) {
            if (!isOpen.get()) {
                throw new ExecutionException("connection closed");
            }
            abortTransaction();
        } catch ( ExecutionException exp ) {
            throw new RuntimeException(exp);
        } finally {
            transactionId = 0;
        }
    }

    @Override
    public void commit() throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            try {
                commitTransaction();
            } finally {
                transactionId = 0;
            }
        }
    }

    @Override
    public void start() throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            beginProcedure();
        }
    }

    @Override
    public void end() throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            endProcedure();
        }
    }
    
    @Override
    public Statement statement(String stmt) throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            StatementRef ref = (StatementRef)statements.poll();
            while (ref != null) {
                disposeStatement(ref.link);
                ref = (StatementRef)statements.poll();
            }

            WeaverStatement s = new WeaverStatement(stmt);
            liveStatements.put(s.link, new StatementRef(s, statements));
            return s;
        }
    }
    
    @Override
    public void stream(String stmt) throws ExecutionException {
        try (ConnectionGuard.Use ignored = use()) {
            StatementRef ref = (StatementRef)statements.poll();
            while (ref != null) {
                disposeStatement(ref.link);
                ref = (StatementRef)statements.poll();
            }
            streamExec(stmt);
        }
    }
    
    @Override
    public long execute(String statement) throws ExecutionException {
        long result;
        try (Statement s = statement(statement)) {
            result = s.execute();
        }
        return result;
    }
    
    private synchronized void disposeStatement(long link) {
        if (isValid()) {
            StatementRef ref = liveStatements.remove(link);
            if (ref != null && ref.dispose()) {
                LOGGING.log(Level.FINE, "disposing unclosed statement");
                dispose(link);
            }
        }
    }
    
    @Override
    public long transaction() {
        try (ConnectionGuard.Use ignored = enter()) {
            if (nativePointer == 0) {
                return -1L;
            }
            if (transactionId == 0) {
                return getTransactionId();
            } else {
                return transactionId;
            }
        }
    }
    
    static boolean hasLiveConnections() {
        return !liveConnections.isEmpty();
    }
    
    private native long grabConnection(String name, String password, String connect) throws ExecutionException;
    private native long connectSubConnection() throws ExecutionException;
    private static native void disposeConnection(long link);
    private native void dispose(long link);

    private native long prepareStatement(String theStatement) throws ExecutionException;
    private native long executeStatement(long link, BoundInput[] args) throws ExecutionException;
    private native boolean fetchResults(long link, BoundOutput[] args) throws ExecutionException;

    private native void prepareTransaction() throws ExecutionException;
    private native void cancelTransaction();
    private native long beginTransaction() throws ExecutionException;
    private native void commitTransaction() throws ExecutionException;
    private native void abortTransaction() throws ExecutionException;
    private native void beginProcedure() throws ExecutionException;
    private native void endProcedure() throws ExecutionException;

    private native long getTransactionId();
    private native long getCommandId(long link);

    private native void streamExec(String statement) throws ExecutionException;

    private final int pipeOut(byte[] data) throws IOException {
        if (os != null) {
            os.write(data);
            os.flush();
        }
        return data.length;
    }

    private final int pipeIn(byte[] data) throws IOException {
        if (is != null) {
            return is.read(data, 0, data.length);
        } else {
            return data.length;
        }
    }
    
    OutputStream os;
    InputStream is;

    @Override
    public void setStandardOutput(OutputStream out) {
        try (ConnectionGuard.Use ignored = enter()) {
            os = out;
        }
    }

    @Override
    public void setStandardInput(InputStream in) {
        try (ConnectionGuard.Use ignored = enter()) {
            is = in;
        }
    }
    
    private class WeaverStatement implements Statement {
        private final long  link;
        private final String raw;
        private boolean executed = false;
        private boolean closed = false;

        private WeaverStatement(String statement) throws ExecutionException {
            link = prepareStatement(statement);
            if (link == 0) {
                throw new ExecutionException("statement parsing error");
            }
            raw = statement;
        }

        BaseWeaverConnection getConnection() {
            return BaseWeaverConnection.this;
        }

        private BoundOutput[] outputLinks() {
            if (outputLinks == null) {
                outputLinks = outputs.values().toArray(BoundOutput[]::new);
            }
            return outputLinks;
        }

        private BoundInput[] inputLinks() {
            if (inputLinks == null) {
                inputLinks = inputs.values().toArray(BoundInput[]::new);
            }
            return inputLinks;
        }
        
        private final Map<Integer,BoundOutput> outputs = new HashMap<>();
        private final Map<String,BoundInput> inputs = new HashMap<>();
        private BoundOutput[] outputLinks;
        private BoundInput[] inputLinks;
            
        @Override
        public <T> Output<T> linkOutput(int index, Class<T> type)  throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                BoundOutput<T> bo = new BoundOutput<>(index, type);
                Optional.ofNullable(outputs.put(index, bo)).ifPresent(BoundOutput::deactivate);
                outputLinks = null;
                return guardedOutput(bo::getName, bo::get, bo.getIndex());
            }
        }
        
        @Override
        public <T> Input<T> linkInput(String name, Class<T> type)  throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                BoundInput<T> bi = new BoundInput<>(name, type);
                Optional.ofNullable(inputs.put(name, bi)).ifPresent(BoundInput::deactivate);
                inputLinks = null;
                return guardedInput(bi::set);
            }
        }
        
        @Override
        public <T> Input<T> linkInputChannel(String name, Input.Channel<T> transform) throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                BoundInputChannel<T> channel = new BoundInputChannel<>(transformer, name, transform);
                Optional.ofNullable(inputs.put(name, channel)).ifPresent(BoundInput::deactivate);
                inputLinks = null;
                return guardedInput(channel::put);
            }
        }
        
        @Override
        public <T> Input<T> linkInputStream(String name, Input.Stream<T> transform) throws ExecutionException {
            return linkInputChannel(name, (T value,WritableByteChannel w)->transform.transform(value, Channels.newOutputStream(w)));
        }
        
        @Override
        public <T> Output<T> linkOutputChannel(int index, Output.Channel<T> transform) throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                BoundOutputChannel<T> channel = new BoundOutputChannel<>(transformer, index, transform);
                Optional.ofNullable(outputs.put(index, channel)).ifPresent(BoundOutput::deactivate);
                outputLinks = null;
                return guardedOutput(channel::getName, channel::transform, channel.getIndex());
            }
        }
        
        @Override
        public <T> Output<T> linkOutputStream(int index, Output.Stream<T> transform) throws ExecutionException {
            return linkOutputChannel(index, (src) -> transform.transform(Channels.newInputStream(src)));
        }
        
        @Override
        public <T extends WritableByteChannel> Output<T> linkOutputChannel(int index, Supplier<T> cstor) throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                BoundOutputReceiver<T> receiver = new BoundOutputReceiver<>(index, cstor);
                Optional.ofNullable(outputs.put(index, receiver)).ifPresent(BoundOutput::deactivate);
                outputLinks = null;
                return guardedOutput(receiver::getName, receiver::value, receiver.getIndex());
            }
        }
        
        @Override
        public boolean fetch() throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                if (!executed) {
                    execute();
                }
                if (closed) {
                    return false;
                }

                for (BoundOutput out : outputs.values()) {
                    out.reset();
                }
                return fetchResults(link, outputLinks());
            }
        }
        
        @Override
        public Collection<Output<?>> outputs() {
            try (ConnectionGuard.Use ignored = enter()) {
                List<Output<?>> values = new ArrayList<>(outputs.size());
                for (BoundOutput out : outputs.values()) {
                    values.add(guardedOutput(out::getName, out::get, out.getIndex()));
                }
                values.sort((i1,i2)->Integer.compare(i1.getIndex(), i2.getIndex()));
                return values;
            }
        }
        
        @Override
        public Collection<Input<?>> inputs() {
            try (ConnectionGuard.Use ignored = enter()) {
                List<Input<?>> values = new ArrayList<>(inputs.size());
                for (BoundInput in : inputs.values()) {
                    values.add(guardedInput(in::set));
                }
                return values;
            }
        }
        
        @Override
        public long execute() throws ExecutionException {
            try (ConnectionGuard.Use ignored = enter()) {
                long processed = 0;

                try {
                    processed = executeStatement(link, inputLinks());
                } finally {
                    executed = true;
                }

                return processed;
            }
        }
        
        @Override
        public boolean isValid() {
            try (ConnectionGuard.Use ignored = enter()) {
                return link != 0 && isOpen.get();
            }
        }
        
        @Override
        public long command() {
            try (ConnectionGuard.Use ignored = enter()) {
                return BaseWeaverConnection.this.getCommandId(link);
            }
        }

        @Override
        public void close() {
            try (ConnectionGuard.Use ignored = enter()) {
                if (!closed) {
                    dispose();
                    closed = true;
                }
            }
        }

        private void dispose() {
            if (link != 0) {
                disposeStatement(link);
            }
        }
        
        public long getIdentity() {
            return link;
        }

        @Override
        public String toString() {
            return raw;
        }
    }
    
    private static class StatementRef extends PhantomReference<Statement> {
        
        private final long link;
        private final AtomicBoolean disposed = new AtomicBoolean(false);

        public StatementRef(WeaverStatement referent, ReferenceQueue<? super Statement> q) {
            super(referent, q);
            link = referent.link;
        }
        
        public boolean dispose() {
            return disposed.compareAndSet(false, true);
        }
    }
    
    private static class ConnectionRef extends PhantomReference<BaseWeaverConnection> {
        
        private final long link;
        private final AtomicBoolean disposed = new AtomicBoolean(false);

        public ConnectionRef(BaseWeaverConnection referent, ReferenceQueue<? super BaseWeaverConnection> q) {
            super(referent, q);
            link = referent.nativePointer;
        }
        
        public boolean dispose() {
            return disposed.compareAndSet(false, true);
        }
    }
}

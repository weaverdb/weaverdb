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

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;
import org.weaverdb.DBReference;
import org.weaverdb.ExecutionException;
import org.weaverdb.Input;
import org.weaverdb.Output;
import org.weaverdb.Statement;

/**
 * Platform-thread ownership on the FFM binding. The streaming case schedules
 * work on virtual threads and must still complete on the owning platform thread.
 */
public class ThreadOwnershipTest {

    @BeforeAll
    public static void setup() throws Throwable {
        DirectInitTest.setup();
    }

    @Test
    public void sameThreadAndHelperAndStreamWork() throws Exception {
        try (DBReference conn = DBReference.connect("template1")) {
            assertSelectOne(conn);
            try (DBReference child = conn.helper()) {
                Assertions.assertTrue(child.isValid());
                assertSelectOne(child);
            }
        }
        try (DBReference conn = DBReference.connect("test")) {
            conn.execute("create schema threadguard25");
            conn.execute("create table threadguard25/foo (bar blob)");
            try (Statement s = conn.statement("insert into threadguard25/foo (bar) values ($stream)")) {
                s.linkInputStream("stream", (String value, OutputStream sink) -> {
                    try (DataOutputStream out = new DataOutputStream(sink)) {
                        out.writeUTF(value);
                    }
                }).set("thread-owner");
                s.execute();
            }
            try (Statement s = conn.statement("select bar from threadguard25/foo")) {
                Output<String> value = s.linkOutputStream(1, (InputStream source) -> {
                    try (DataInputStream in = new DataInputStream(source)) {
                        return in.readUTF();
                    }
                });
                Assertions.assertTrue(s.fetch());
                Assertions.assertEquals("thread-owner", value.get());
            }
        }
    }

    @Test
    public void wrongThreadOnConnectionAndStatementThrows() throws Exception {
        String owner = Thread.currentThread().getName();
        try (DBReference conn = DBReference.connect("template1")) {
            Throwable execute = callOn("intruder-execute", () -> conn.execute("select 1"));
            assertWrongThread(execute, owner, "intruder-execute");
            assertSelectOne(conn);

            try (Statement s = conn.statement("select 1")) {
                Output<Integer> out = s.linkOutput(1, Integer.class);
                Throwable statementUse = callOn("intruder-statement", s::execute);
                assertWrongThread(statementUse, owner, "intruder-statement");
                s.execute();
                Throwable fetch = callOn("intruder-fetch", s::fetch);
                assertWrongThread(fetch, owner, "intruder-fetch");
                Assertions.assertTrue(s.fetch());
                Throwable read = callOn("intruder-output", out::get);
                assertWrongThread(read, owner, "intruder-output");
                Assertions.assertEquals(1, out.get());
            }
            try (Statement s = conn.statement("select $n")) {
                Input<Integer> in = s.linkInput("n", Integer.class);
                Throwable write = callOn("intruder-input", () -> in.set(1));
                assertWrongThread(write, owner, "intruder-input");
                in.set(1);
                Output<Integer> out = s.linkOutput(1, Integer.class);
                s.execute();
                Assertions.assertTrue(s.fetch());
                Assertions.assertEquals(1, out.get());
            }
            AtomicReference<Throwable> status = new AtomicReference<>();
            Thread peek = new Thread(() -> {
                try {
                    if (!conn.isValid()) {
                        status.set(new IllegalStateException("isValid was false"));
                    }
                } catch (Throwable t) {
                    status.set(t);
                }
            }, "intruder-isvalid");
            peek.start();
            peek.join(20_000);
            Assertions.assertFalse(peek.isAlive());
            Assertions.assertNull(status.get());
        }
    }

    @Test
    public void helperHandoffBindsTheWorker() throws Exception {
        try (DBReference conn = DBReference.connect("template1")) {
            DBReference helper = conn.helper();
            CountDownLatch ready = new CountDownLatch(1);
            CountDownLatch release = new CountDownLatch(1);
            AtomicReference<Throwable> workerError = new AtomicReference<>();
            Thread worker = new Thread(() -> {
                try (helper) {
                    assertSelectOne(helper);
                    ready.countDown();
                    if (!release.await(20, TimeUnit.SECONDS)) {
                        throw new IllegalStateException("release timed out");
                    }
                } catch (Throwable t) {
                    workerError.set(t);
                    ready.countDown();
                }
            }, "helper-worker");
            worker.start();
            Assertions.assertTrue(ready.await(20, TimeUnit.SECONDS));
            Assertions.assertNull(workerError.get());
            Throwable parentUse = callOn("intruder-helper", () -> helper.execute("select 1"));
            assertWrongThread(parentUse, "helper-worker", "intruder-helper");
            helper.close();
            Assertions.assertFalse(helper.isValid());
            release.countDown();
            worker.join(20_000);
            Assertions.assertFalse(worker.isAlive());
            Assertions.assertNull(workerError.get());
            assertSelectOne(conn);
        }
    }

    @Test
    public void workerCanOpenItsOwnHelper() throws Exception {
        String owner = Thread.currentThread().getName();
        try (DBReference conn = DBReference.connect("template1")) {
            Throwable foreign = callOn("helper-caller", () -> conn.helper().close());
            assertWrongThread(foreign, owner, "helper-caller");
            assertSelectOne(conn);
            try (DBReference child = conn.helper()) {
                ExecutionException nested = Assertions.assertThrows(ExecutionException.class, child::helper);
                Assertions.assertTrue(nested.getMessage().contains("sub-connection"), nested.getMessage());
            }
        }
    }

    @Test
    public void helperCloseFromAnotherThread() throws Exception {
        try (DBReference conn = DBReference.connect("template1")) {
            DBReference unused = conn.helper();
            Assertions.assertTrue(unused.isValid());
            Throwable closed = callOn("helper-closer", unused::close);
            Assertions.assertNull(closed);
            Assertions.assertFalse(unused.isValid());
            DBReference used = conn.helper();
            AtomicReference<Throwable> workerError = new AtomicReference<>();
            Thread worker = new Thread(() -> {
                try {
                    assertSelectOne(used);
                } catch (Throwable t) {
                    workerError.set(t);
                }
            }, "helper-user");
            worker.start();
            worker.join(20_000);
            Assertions.assertFalse(worker.isAlive());
            Assertions.assertNull(workerError.get());
            used.close();
            Assertions.assertFalse(used.isValid());
            assertSelectOne(conn);
        }
    }

    @Test
    public void cancelOnIdleConnectionLeavesItUsable() throws Exception {
        try (DBReference conn = DBReference.connect("template1")) {
            conn.cancel();
            assertSelectOne(conn);
            Throwable other = callOn("idle-cancel", conn::cancel);
            Assertions.assertNull(other);
            assertSelectOne(conn);
        }
    }

    @Test
    public void cancelAndCloseFromAnotherThreadStaySafe() throws Exception {
        DBReference conn = DBReference.connect("template1");
        Throwable cancel = callOn("cancel-other", conn::cancel);
        Assertions.assertNull(cancel);
        Throwable close = callOn("close-other", conn::close);
        Assertions.assertNull(close);
        Assertions.assertFalse(conn.isValid());
    }

    private static void assertSelectOne(DBReference conn) throws Exception {
        try (Statement s = conn.statement("select 1")) {
            Output<Integer> out = s.linkOutput(1, Integer.class);
            s.execute();
            Assertions.assertTrue(s.fetch());
            Assertions.assertEquals(1, out.get());
        }
    }

    private static void assertWrongThread(Throwable thrown, String owner, String caller) {
        Assertions.assertTrue(thrown instanceof IllegalStateException, String.valueOf(thrown));
        String msg = thrown.getMessage();
        Assertions.assertNotNull(msg);
        Assertions.assertTrue(msg.contains("owned by a different thread"), msg);
        Assertions.assertTrue(msg.contains("owner \"" + owner + "\""), msg);
        Assertions.assertTrue(msg.contains("caller \"" + caller + "\""), msg);
        Assertions.assertTrue(msg.contains("helper()"), msg);
        Assertions.assertTrue(msg.contains("separate connection"), msg);
    }

    private static Throwable callOn(String name, ThrowingRunnable work) throws InterruptedException {
        AtomicReference<Throwable> thrown = new AtomicReference<>();
        Thread thread = new Thread(() -> {
            try {
                work.run();
            } catch (Throwable t) {
                thrown.set(t);
            }
        }, name);
        thread.start();
        thread.join(20_000);
        Assertions.assertFalse(thread.isAlive(), name + " did not finish");
        return thrown.get();
    }

    @FunctionalInterface
    private interface ThrowingRunnable {
        void run() throws Exception;
    }
}

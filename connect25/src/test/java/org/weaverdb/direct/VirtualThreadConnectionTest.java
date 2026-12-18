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

import java.io.ByteArrayOutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import java.util.concurrent.locks.LockSupport;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;
import org.weaverdb.DBReference;
import org.weaverdb.Output;
import org.weaverdb.Statement;

/**
 * One virtual thread owns the connection and blocks between calls so the
 * carrier can change. Other virtual threads stay runnable so the scheduler
 * has somewhere else to put that carrier.
 */
public class VirtualThreadConnectionTest {

    @BeforeAll
    public static void setup() throws Throwable {
        DirectInitTest.setup();
    }

    @Test
    public void virtualThreadHopsCarriersAcrossCalls() throws Exception {
        Set<Long> ownerCarriers = ConcurrentHashMap.newKeySet();
        Set<Long> helperCarriers = ConcurrentHashMap.newKeySet();
        AtomicReference<Throwable> error = new AtomicReference<>();
        CountDownLatch noiseStop = new CountDownLatch(1);
        Thread[] noise = new Thread[16];
        for (int i = 0; i < noise.length; i++) {
            noise[i] = Thread.ofVirtual().name("vt-noise-" + i).start(() -> {
                while (noiseStop.getCount() > 0) {
                    LockSupport.parkNanos(200_000L);
                }
            });
        }
        Thread owner = Thread.ofVirtual().name("vt-owner").start(() -> {
            try {
                try (DBReference conn = DBReference.connect("template1")) {
                    hop(ownerCarriers);
                    conn.begin();
                    hop(ownerCarriers);
                    conn.execute("select 1");
                    hop(ownerCarriers);
                    try (Statement s = conn.statement("select $n")) {
                        s.linkInput("n", Integer.class).set(7);
                        Output<Integer> out = s.linkOutput(1, Integer.class);
                        hop(ownerCarriers);
                        s.execute();
                        hop(ownerCarriers);
                        Assertions.assertTrue(s.fetch());
                        Assertions.assertEquals(7, out.get());
                    }
                    hop(ownerCarriers);
                    conn.commit();
                    hop(ownerCarriers);
                    ByteArrayOutputStream sink = new ByteArrayOutputStream();
                    conn.setStandardOutput(sink);
                    hop(ownerCarriers);
                    conn.stream("select 1 as one");
                    DBReference helper = conn.helper();
                    AtomicReference<Throwable> helperError = new AtomicReference<>();
                    Thread helperThread = Thread.ofVirtual().name("vt-helper").start(() -> {
                        try (helper) {
                            hop(helperCarriers);
                            try (Statement s = helper.statement("select 4")) {
                                Output<Integer> out = s.linkOutput(1, Integer.class);
                                hop(helperCarriers);
                                s.execute();
                                hop(helperCarriers);
                                Assertions.assertTrue(s.fetch());
                                Assertions.assertEquals(4, out.get());
                            }
                            hop(helperCarriers);
                        } catch (Throwable t) {
                            helperError.set(t);
                        }
                    });
                    helperThread.join(20_000);
                    Assertions.assertFalse(helperThread.isAlive());
                    if (helperError.get() != null) {
                        throw helperError.get();
                    }
                    hop(ownerCarriers);
                    conn.execute("select 1");
                }
            } catch (Throwable t) {
                error.set(t);
            }
        });
        owner.join(30_000);
        noiseStop.countDown();
        for (Thread thread : noise) {
            thread.join(5_000);
        }
        Assertions.assertFalse(owner.isAlive());
        if (error.get() != null) {
            throw new AssertionError(error.get().getMessage(), error.get());
        }
        if (Files.exists(Path.of("/proc/thread-self"))) {
            Assertions.assertTrue(ownerCarriers.size() >= 2,
                    "owner carriers " + ownerCarriers);
            Assertions.assertTrue(helperCarriers.size() >= 2,
                    "helper carriers " + helperCarriers);
        }
    }

    private static void hop(Set<Long> carriers) throws Exception {
        carriers.add(carrier());
        Thread.sleep(1);
        LockSupport.parkNanos(TimeUnit.MILLISECONDS.toNanos(1));
        Thread.yield();
        carriers.add(carrier());
    }

    /**
     * Linux kernel tid of the mounted carrier. It changes when a virtual
     * thread hops. Other platforms still run the calls; they just cannot
     * see the carrier id.
     */
    private static long carrier() throws Exception {
        Path stat = Path.of("/proc/thread-self/stat");
        if (!Files.exists(stat)) {
            return Thread.currentThread().threadId();
        }
        String text = Files.readString(stat);
        int space = text.indexOf(' ');
        return Long.parseLong(space < 0 ? text.trim() : text.substring(0, space));
    }
}

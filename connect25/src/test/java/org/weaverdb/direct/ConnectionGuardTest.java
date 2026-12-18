package org.weaverdb.direct;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;

public class ConnectionGuardTest {

    @Test
    public void anotherThreadEntersAfterTheCallReturns() throws Exception {
        ConnectionGuard guard = ConnectionGuard.create();
        try (ConnectionGuard.Use ignored = guard.enter()) {
            Assertions.assertNotNull(ignored);
        }
        AtomicReference<Throwable> error = new AtomicReference<>();
        Thread next = new Thread(() -> {
            try (ConnectionGuard.Use ignored = guard.enter()) {
                Assertions.assertNotNull(ignored);
            } catch (Throwable t) {
                error.set(t);
            }
        }, "guard-next");
        next.start();
        next.join(20_000);
        Assertions.assertFalse(next.isAlive());
        Assertions.assertNull(error.get());
    }

    @Test
    public void overlappingCallNamesBothThreads() throws Exception {
        ConnectionGuard guard = ConnectionGuard.create();
        CountDownLatch held = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        Thread holder = new Thread(() -> {
            try (ConnectionGuard.Use ignored = guard.enter()) {
                held.countDown();
                if (!release.await(20, TimeUnit.SECONDS)) {
                    throw new IllegalStateException("release timed out");
                }
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }, "guard-holder");
        holder.start();
        Assertions.assertTrue(held.await(20, TimeUnit.SECONDS));
        IllegalStateException thrown = Assertions.assertThrows(IllegalStateException.class, guard::enter);
        String msg = thrown.getMessage();
        Assertions.assertTrue(msg.contains("in use by thread \"guard-holder\""), msg);
        Assertions.assertTrue(msg.contains("caller \"" + Thread.currentThread().getName() + "\""), msg);
        release.countDown();
        holder.join(20_000);
        Assertions.assertFalse(holder.isAlive());
        try (ConnectionGuard.Use ignored = guard.enter()) {
            Assertions.assertNotNull(ignored);
        }
    }
}

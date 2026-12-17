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

/**
 * Java thread that may call into one connection.
 * A top-level connection is bound to the thread that opened it.
 * A helper stays unbound until the first real use, so the creating
 * thread can hand it to a worker before anyone calls it.
 */
final class ConnectionGuard {

    private volatile Thread owner;

    private ConnectionGuard(Thread owner) {
        this.owner = owner;
    }

    static ConnectionGuard boundToCaller() {
        return new ConnectionGuard(Thread.currentThread());
    }

    static ConnectionGuard unbound() {
        return new ConnectionGuard(null);
    }

    void enter() {
        Thread current = Thread.currentThread();
        Thread owned = owner;
        if (owned == current) {
            return;
        }
        if (owned == null) {
            synchronized (this) {
                if (owner == null) {
                    owner = current;
                    return;
                }
                owned = owner;
            }
            if (owned == current) {
                return;
            }
        }
        throw misuse(owned, current);
    }

    private static IllegalStateException misuse(Thread owned, Thread current) {
        return new IllegalStateException(
                "connection is owned by a different thread: owner \""
                        + owned.getName() + "\" id=" + threadId(owned)
                        + ", caller \"" + current.getName() + "\" id=" + threadId(current)
                        + ". A DBReference cannot be shared across threads. "
                        + "Call helper() for a sub-connection, or open a separate connection.");
    }

    @SuppressWarnings("deprecation")
    private static long threadId(Thread thread) {
        return thread.getId();
    }
}

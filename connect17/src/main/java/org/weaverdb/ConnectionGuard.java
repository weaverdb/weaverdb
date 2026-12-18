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

package org.weaverdb;

/**
 * One native call at a time. The claim lasts for that call and is released
 * when it returns, so the next call may come from another Java thread.
 * The engine attaches the env on each entry. Shared by the JNI and FFM
 * connections.
 */
public final class ConnectionGuard {

    private Thread holder;
    private int depth;

    public static ConnectionGuard create() {
        return new ConnectionGuard();
    }

    public Use enter() {
        Thread current = Thread.currentThread();
        synchronized (this) {
            Thread held = holder;
            if (held != null && held != current) {
                throw inUse(held, current);
            }
            holder = current;
            depth++;
        }
        return new Use();
    }

    private void leave() {
        Thread current = Thread.currentThread();
        synchronized (this) {
            if (holder != current || depth <= 0) {
                return;
            }
            depth--;
            if (depth == 0) {
                holder = null;
            }
        }
    }

    public final class Use implements AutoCloseable {
        private boolean open = true;

        @Override
        public void close() {
            if (!open) {
                return;
            }
            open = false;
            leave();
        }
    }

    private static IllegalStateException inUse(Thread held, Thread current) {
        return new IllegalStateException(
                "connection is in use by thread \"" + held.getName()
                        + "\", caller \"" + current.getName()
                        + "\". One native call runs at a time.");
    }
}

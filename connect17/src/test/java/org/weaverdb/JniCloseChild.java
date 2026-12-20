package org.weaverdb;

import java.util.Properties;
import org.weaverdb.Output;
import org.weaverdb.Statement;

/**
 * Child JVM for {@link JniCloseTest}. A heap smash in JNI close shows up as a
 * non-zero status and never reaches {@code JVM ALIVE}.
 */
public final class JniCloseChild {

    private JniCloseChild() {
    }

    public static void main(String[] args) throws Exception {
        if (args.length != 2) {
            System.err.println("usage: JniCloseChild <jni|ffm> <datadir>");
            System.exit(2);
        }
        String mode = args[0];
        String datadir = args[1];
        System.setProperty(WeaverRuntime.BACKEND_PROPERTY, mode);
        boot(datadir);
        System.out.println("CLOSE CHILD start mode=" + mode
                + " factory=" + WeaverRuntime.factory().getClass().getName());

        closeOnce();
        executeThenClose();
        helperClose();
        cancelAndCallAfterClose();
        closeFromAnotherThread();
        repeatedOpenClose(80);

        System.out.println("JVM ALIVE");
        System.out.flush();
        WeaverInitializer.forceShutdown();
        System.out.println("CLOSE CHILD done");
    }

    private static void boot(String datadir) throws Exception {
        Properties props = new Properties();
        props.setProperty("datadir", datadir);
        props.setProperty("stdlog", "TRUE");
        props.setProperty("disable_crc", "TRUE");
        props.setProperty("index_corruption", "IGNORE");
        props.setProperty("heap_corruption", "IGNORE");
        /* Test-only. Production DBWriter sync wait stays 5000ms. */
        props.setProperty("synctimeout", "1000");
        WeaverInitializer.initialize(props);
    }

    private static void closeOnce() throws Exception {
        DBReference conn = DBReference.connect("template1");
        if (conn == null || !conn.isValid()) {
            throw new IllegalStateException("template1 connect failed");
        }
        conn.close();
        if (conn.isValid()) {
            throw new IllegalStateException("connection still valid after close");
        }
        conn.close();
        System.out.println("CLOSE CHILD close-once ok");
    }

    private static void executeThenClose() throws Exception {
        DBReference conn = DBReference.connect("template1");
        Statement stmt = conn.statement("select 1");
        Output<Integer> out = stmt.linkOutput(1, Integer.class);
        stmt.execute();
        if (!stmt.fetch() || out.get() == null || out.get() != 1) {
            throw new IllegalStateException("select 1 failed");
        }
        conn.close();
        stmt.close();
        stmt.close();
        System.out.println("CLOSE CHILD execute-then-close ok");
    }

    private static void helperClose() throws Exception {
        try (DBReference conn = DBReference.connect("template1")) {
            DBReference helper = conn.helper();
            helper.close();
            helper.close();
            if (helper.isValid()) {
                throw new IllegalStateException("helper still valid after close");
            }
            try (Statement s = conn.statement("select 1")) {
                Output<Integer> out = s.linkOutput(1, Integer.class);
                s.execute();
                if (!s.fetch() || out.get() == null || out.get() != 1) {
                    throw new IllegalStateException("parent unusable after helper close");
                }
            }
        }
        System.out.println("CLOSE CHILD helper-close ok");
    }

    private static void cancelAndCallAfterClose() throws Exception {
        DBReference conn = DBReference.connect("template1");
        Statement stmt = conn.statement("select 1");
        conn.close();
        conn.cancel();
        if (conn.transaction() != -1L) {
            throw new IllegalStateException("transaction after close was " + conn.transaction());
        }
        try {
            stmt.execute();
            throw new IllegalStateException("execute after close succeeded");
        } catch (ExecutionException expected) {
            if (expected.getMessage() == null || !expected.getMessage().contains("closed")) {
                throw expected;
            }
        }
        stmt.close();
        System.out.println("CLOSE CHILD after-close calls ok");
    }

    private static void closeFromAnotherThread() throws Exception {
        DBReference conn = DBReference.connect("template1");
        Thread closer = new Thread(() -> {
            try {
                conn.close();
            } catch (Exception e) {
                throw new RuntimeException(e);
            }
        }, "jni-close-other");
        closer.start();
        closer.join(20_000);
        if (closer.isAlive()) {
            throw new IllegalStateException("close from another thread hung");
        }
        if (conn.isValid()) {
            throw new IllegalStateException("connection still valid after foreign close");
        }
        conn.cancel();
        System.out.println("CLOSE CHILD foreign-close ok");
    }

    private static void repeatedOpenClose(int rounds) throws Exception {
        for (int i = 0; i < rounds; i++) {
            DBReference conn = DBReference.connect("template1");
            try (Statement s = conn.statement("select 1")) {
                s.execute();
                s.fetch();
            }
            conn.close();
            /* Reuse heap so a write into the freed manager is more likely to abort. */
            byte[][] junk = new byte[32][];
            for (int j = 0; j < junk.length; j++) {
                junk[j] = new byte[65536];
            }
        }
        System.out.println("CLOSE CHILD churn rounds=" + rounds);
    }
}

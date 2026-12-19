package org.weaverdb;

import java.util.Properties;

/**
 * Child JVM for {@link DatadirStartupCases}. A native {@code exit()} shows
 * up as a non-zero status and never reaches {@code JVM ALIVE}.
 */
public final class DatadirStartupChild {

    private DatadirStartupChild() {
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 1) {
            System.out.println("usage: DatadirStartupChild <mode> [datadir]");
            System.exit(1);
        }
        String mode = args[0];
        String path = args.length > 1 ? args[1] : "";
        if ("hold".equals(mode)) {
            hold(path);
            return;
        }

        Properties props = new Properties();
        switch (mode) {
            case "missing", "empty", "nondb", "challenge" -> props.setProperty("datadir", path);
            case "unset" -> {
                /* no datadir property and no WEAVERDATA */
            }
            default -> {
                System.out.println("unknown mode " + mode);
                System.exit(1);
            }
        }

        try {
            WeaverInitializer.initialize(props);
            System.out.println("STARTUP UNEXPECTED SUCCESS");
            System.exit(5);
        } catch (Throwable t) {
            System.out.println("STARTUP ERROR " + t.getClass().getName() + ": " + t.getMessage());
            Throwable cause = t.getCause();
            if (cause != null) {
                System.out.println("STARTUP CAUSE " + cause.getClass().getName() + ": " + cause.getMessage());
            }
            System.out.println("JVM ALIVE");
            Thread extra = new Thread(() -> System.out.println("JVM CONTINUED"));
            extra.start();
            extra.join();
        }
    }

    private static void hold(String path) throws Exception {
        Properties props = new Properties();
        props.setProperty("datadir", path);
        props.setProperty("stdlog", "TRUE");
        props.setProperty("disable_crc", "TRUE");
        props.setProperty("index_corruption", "IGNORE");
        props.setProperty("heap_corruption", "IGNORE");
        /* Test-only. Production DBWriter sync wait stays 5000ms. */
        props.setProperty("synctimeout", "1000");
        WeaverInitializer.initialize(props);
        System.out.println("HOLDING " + ProcessHandle.current().pid());
        System.out.flush();
        while (System.in.read() >= 0) {
            /* wait until the parent closes stdin */
        }
        WeaverInitializer.forceShutdown();
        System.out.println("HOLDER STOPPED");
    }
}

package org.weaverdb.loaderchild;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Properties;
import org.weaverdb.DBReference;
import org.weaverdb.NativeLoader;
import org.weaverdb.Output;
import org.weaverdb.Statement;
import org.weaverdb.WeaverInitializer;
import org.weaverdb.WeaverRuntime;

/**
 * Child JVM for native-loader tests. Lives outside {@code org.weaverdb} so a
 * JPMS launch can put the fat jar on the module path without a split package.
 */
public final class NativeLoadChild {

    private NativeLoadChild() {
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 1) {
            System.out.println("usage: NativeLoadChild <extract|query|missing> [datadir]");
            System.exit(1);
        }
        String mode = args[0];
        boolean ffm = WeaverRuntime.factory().requiresForeignMemory();
        Properties props = new Properties();
        if ("extract".equals(mode)) {
            if (ffm) {
                NativeLoader.loadEngine(props);
            } else {
                NativeLoader.loadJni(props, "weaver_jni");
            }
            printLoad();
            System.out.println("EXTRACT OK");
            return;
        }
        if ("missing".equals(mode)) {
            try {
                if (ffm) {
                    NativeLoader.loadEngine(props);
                } else {
                    NativeLoader.loadJni(props, "weaver_jni");
                }
                System.out.println("MISSING UNEXPECTED SUCCESS");
                System.exit(5);
            } catch (Throwable t) {
                System.out.println("LOAD ERROR " + t.getClass().getName() + ": " + t.getMessage());
                System.out.println("JVM ALIVE");
            }
            return;
        }
        if (!"query".equals(mode) || args.length < 2) {
            System.out.println("usage: NativeLoadChild query <datadir>");
            System.exit(1);
        }
        Path datadir = Path.of(args[1]);
        if (!Files.isDirectory(datadir)) {
            System.out.println("missing datadir " + datadir);
            System.exit(2);
        }
        props.setProperty("datadir", datadir.toString());
        props.setProperty("stdlog", "TRUE");
        props.setProperty("disable_crc", "TRUE");
        props.setProperty("index_corruption", "IGNORE");
        props.setProperty("heap_corruption", "IGNORE");
        /* Test-only. Production DBWriter sync wait stays 5000ms. */
        props.setProperty("synctimeout", "1000");
        WeaverInitializer.initialize(props);
        printLoad();
        try (DBReference conn = DBReference.connect("template1");
                Statement s = conn.statement("select 1")) {
            Output<Integer> out = s.linkOutput(1, Integer.class);
            s.execute();
            if (!s.fetch() || out.get() == null || out.get() != 1) {
                System.out.println("QUERY FAILED");
                System.exit(3);
            }
        }
        System.out.println("QUERY OK 1");
        WeaverInitializer.forceShutdown();
        System.out.println("JVM ALIVE");
    }

    private static void printLoad() {
        System.out.println("LOAD SOURCE " + NativeLoader.loadSource());
        System.out.println("ENGINE PATH " + NativeLoader.loadedEnginePath());
        System.out.println("JNI PATH " + NativeLoader.loadedJniPath());
        System.out.println("PLATFORM " + NativeLoader.platformId());
        System.out.println("BACKEND " + WeaverRuntime.factory().builtFor());
    }
}

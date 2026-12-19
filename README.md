# WeaverDB

**Embedded PostgreSQL-derived SQL plus pgvector, inside your Java or Android app. No server process.**

Website: [weaverdb.github.io](https://weaverdb.github.io/)

WeaverDB is an embeddable database engine written in C and derived from PostgreSQL. It runs in the same process as your application and is used from Java through JNI (Java 17+) or FFM (Java 25) bindings. A port of [pgvector](https://github.com/pgvector/pgvector) with HNSW and IVFFlat indexes is built in, so relational data and vector search live in one embedded store. The Android AAR is built from the companion repository [weaver_android](https://github.com/weaverdb/weaver_android).

> **Status: stabilizing.** WeaverDB does not have the development and reliability testing of modern PostgreSQL and should not be considered production-ready yet. Crash-recovery durability work is ongoing. See [Project status](#project-status).

## Why WeaverDB

- **In-process.** The engine runs as threads inside your JVM or Android app. There is no separate database server to install, start or connect to over a socket.
- **PostgreSQL-derived SQL.** Tables, transactions, joins, subqueries and indexes in a PostgreSQL dialect (based on PostgreSQL ~7).
- **Vector search built in.** `vector`, `halfvec`, `sparsevec` and `bit` types, L2 (`<->`), cosine (`<=>`) and inner-product (`<#>`) distances, and HNSW and IVFFlat indexes.
- **Multithreaded.** Each connection runs on its own thread in one process, and a single writer thread writes changes to disk.
- **Java all the way.** SQL functions can be written in Java (`LANGUAGE 'java'`).
- **Two Java bindings.** JNI for Java 17 and newer, and FFM (the Foreign Function & Memory API) for Java 25.

## Getting started

The same initialization and connection code works on Java 17, 21 and 25 and on Android. No binaries are published to a public Maven repository yet, so start by building from source.

### 1. Build

```sh
git clone https://github.com/weaverdb/weaverdb.git
cd weaverdb
mkdir build_test && cmake -S . -B build_test && cmake --build build_test
./gradlew build
```

This writes the native libraries to `build_test/weaver/lib` (`libweaver` and `libweaver_jni`) and the `initdb` tool to `build_test/weaver/bin`. The Java jars are written under each module's `build/libs`. The `connect17` jar (`weaver-1.1.0.jar`) is Java-only. Native libraries for the build platform ship in a classifier jar next to it, for example `weaver-1.1.0-natives-linux-x86_64.jar`.

### 2. Create a data directory

```sh
build_test/weaver/bin/initdb -D "$PWD/testdb"
```

### 3. Add the jars

Put `connect17` (`connect17/build/libs/weaver-1.1.0.jar`) and the matching classifier jar (for example `weaver-1.1.0-natives-linux-x86_64.jar`) on your classpath, plus `connect21` on Java 21 or `connect25` on Java 25 if you want that version's binding. The loader extracts the classifier natives on first use. You can still point at a directory of libraries with `-Djava.library.path=...` or `-Dweaver.native.path=...`:

```sh
java -cp <jars> QuickStart
```

`WeaverInitializer` picks the right native binding for the running Java version and platform automatically. On Java 25, when the FFM binding is selected, add `--enable-native-access=ALL-UNNAMED`. Supported classifier platforms are `natives-linux-x86_64`, `natives-linux-aarch64`, and `natives-macos-aarch64` (glibc on Linux). If the classifier for the current platform is missing, startup fails and names that classifier.

### 4. Run SQL

```java
import java.util.Properties;
import org.weaverdb.DBReference;
import org.weaverdb.Input;
import org.weaverdb.Output;
import org.weaverdb.Statement;
import org.weaverdb.WeaverInitializer;

public class QuickStart {
    public static void main(String[] args) throws Exception {
        Properties prop = new Properties();
        prop.setProperty("datadir", System.getProperty("user.dir") + "/testdb");

        WeaverInitializer.initialize(prop);

        // Connects as the anonymous user: no username or password.
        try (DBReference conn = DBReference.connect("template1")) {
            conn.execute("create table example (id int4, name varchar)");

            try (Statement ins = conn.statement(
                    "insert into example (id, name) values ($id, $name)")) {
                Input<Integer> id = ins.linkInput("id", Integer.class);
                Input<String> name = ins.linkInput("name", String.class);
                id.set(1);
                name.set("Tom");
                ins.execute();
            }

            try (Statement sel = conn.statement(
                    "select id, name from example where id = $id")) {
                Output<Integer> id = sel.linkOutput(1, Integer.class);
                Output<String> name = sel.linkOutput(2, String.class);
                Input<Integer> selector = sel.linkInput("id", Integer.class);
                selector.set(1);
                sel.execute();
                while (sel.fetch()) {
                    System.out.println(id.get() + ": " + name.get());
                }
            }
        }

        WeaverInitializer.forceShutdown();
    }
}
```

`DBReference.connect("template1")` opens an anonymous connection, with no username or password, to the default database. Anonymous connections are allowed unless `allow_anonymous` is set to false. Each connection belongs to one thread of use; use `helper()` to get a sub-connection rather than sharing one.

More examples: [WeaverSample.java](connect17/src/main/java/org/weaverdb/sample/WeaverSample.java) and [Java functions over FFM](connect25/src/main/java/org/weaverdb/direct/example/README.md).

### Android

The Android AAR is built from the companion repository [weaver_android](https://github.com/weaverdb/weaver_android), which is being updated to match current `main`. It is not published with Maven coordinates yet. Add it to your app. Android uses the same `WeaverInitializer.initialize(prop)` call and the same anonymous `DBReference.connect(database)` as the JVM. This repository can also cross-build the native engine for Android with `abuild.sh` and the NDK. Whether the AAR meets Google Play's 16 KB page-size requirement still needs to be verified.

## Vector search

Vectors are stored in ordinary tables and queried with SQL. This example uses an anonymous connection:

```java
// Anonymous connection: no username or password.
try (DBReference conn = DBReference.connect("template1")) {
    conn.execute("create table docs (id int, title varchar, emb vector)");
    conn.execute("insert into docs values (1, 'alpha', '[1,0,0]')");
    conn.execute("insert into docs values (2, 'beta',  '[0,1,0]')");
    conn.execute("insert into docs values (3, 'gamma', '[0,0,1]')");

    conn.execute("create index docs_emb_hnsw on docs "
            + "using hnsw (emb vector_l2_ops) with (m = 8, ef_construction = 32)");

    try (Statement s = conn.statement(
            "select id, title from docs order by emb <-> '[1,0,0]' limit 2")) {
        Output<Integer> id = s.linkOutput(1, Integer.class);
        Output<String> title = s.linkOutput(2, String.class);
        s.execute();
        while (s.fetch()) {
            System.out.println(id.get() + ": " + title.get());
        }
    }
}
```

Use `<=>` for cosine distance and `<#>` for negative inner product. IVFFlat indexes are created with `using ivfflat (emb vector_l2_ops) with (lists = ...)`. The SQL in this example follows the pgvector tests in `connect25/src/test`.

## Features

| Area | Details |
|---|---|
| Engine | C, PostgreSQL ~7 derived, thread per connection, single writer thread, in-process vacuum scheduler |
| SQL | PostgreSQL dialect of the ~7 era; transactions with `begin()`, `commit()` and `abort()` on `DBReference` |
| Vectors | pgvector port: `vector`, `halfvec`, `sparsevec`, `bit`; HNSW and IVFFlat indexes |
| Java bindings | JNI (`connect17`, Java 17+), Java 21 connector (`connect21`), FFM (`connect25`, Java 25) |
| Java functions | `LANGUAGE 'java'` SQL functions; FFM upcalls on the Java 25 path |
| C interface | A C interface is also provided |
| Crash safety | Write groups with shadow logging; crash-consistency tests and a long-running crash test (`indexHeapCrashLong`) |
| Platforms | macOS (primary), Linux x86_64 and aarch64, Android (NDK cross-build and companion AAR); Windows not supported |

## Build from source

Requirements:

- CMake 4.2.1 or newer
- A C99 compiler (Clang or GCC), bison and flex
- JDK 17 or newer; the FFM module needs JDK 25. The full test run uses JDK 17, 21 and 25.
- Linux or macOS

On current `main`:

```sh
git clone https://github.com/weaverdb/weaverdb.git
cd weaverdb
mkdir build_test && cmake -S . -B build_test && cmake --build build_test
./gradlew build
```

The CMake step builds the native engine into `build_test/weaver`. The CMake target for the backend program is `weaverdb` (formerly `postgres`). Gradle builds the native targets again as needed and builds the Java modules.

A single entry point, `./gradlew check`, that builds the native engine and runs the unit and integration tests is on the `cursor/gradle-single-entry-e56d` branch and is not merged into `main` yet. Once merged, it will be the recommended command. See `BUILDING.md` on that branch, which still uses the old module name `pgjava_c` because that branch predates the rename to `connect17`. On `main`, the long crash test can be run with `./gradlew :connect17:indexHeapCrashLong`.

Publish the Java modules to the local repository `build/repo` with `./gradlew publish`. The Maven version is set once, as `version` in the root `build.gradle` (currently `1.1.0`). To pack natives for several platforms into classifier jars, stage them under `natives-staging/<os>-<arch>/` (or `-Pweaver.natives.dir=...`) before the `connect17` `nativesJars` task.

## Comparison

Only verifiable facts are listed. Benchmark results are not published yet.

| | WeaverDB | H2 | SQLite (Room on Android) | embedded-postgres (Zonky) | ObjectBox |
|---|---|---|---|---|---|
| Model | In-process engine, C | Pure Java, embedded or server mode | In-process library, C | Real PostgreSQL binaries run as a separate process | In-process object database |
| Query language | PostgreSQL-derived SQL | SQL, with a PostgreSQL compatibility mode | SQL | PostgreSQL SQL | Object queries, no SQL |
| Java access | Custom `DBReference` API; no JDBC driver yet | JDBC | JDBC / Android APIs | JDBC | Object API |
| Vector search | pgvector types, HNSW and IVFFlat | No vector type in its documented data types | Via extensions such as sqlite-vec | PostgreSQL extensions such as pgvector | On-device vector search |
| Android | Companion AAR | Runs on the JVM | Built into Android | Server binaries | Supported |
| License | BSD-style | EPL / MPL | Public domain | Apache-2.0 | Apache-2.0 (Java repo) |

## Project status

- The engine is being stabilized. Crash-recovery durability fixes are in progress.
- The SQL dialect is based on PostgreSQL ~7 and lacks later PostgreSQL features. C extensions are not supported; Java functions are available instead.
- Networking code is mostly removed or non-functional.
- Nothing is published to a public Maven repository yet.
- Developed in spare time by Myron Scott.

## Platforms

| Platform | Status |
|---|---|
| macOS (Darwin) | Primary development target |
| Linux | Supported for native + JNI/FFM builds (x86_64 and aarch64) |
| Android | Cross-build via `abuild.sh` / NDK (`x86`, `x86_64`, `arm64-v8a`, `armeabi-v7a`); AAR built from [weaver_android](https://github.com/weaverdb/weaver_android) |
| Windows | Not supported: POSIX-only runtime and LP64 `long`/pointer assumptions |

On-disk page layouts are endian-sensitive; databases are not portable across endianness.

## Authors

Myron Scott <myron@weaverdb.org>

## License

BSD-style license. See [LICENSE](LICENSE) for details. Portions are derived from PostgreSQL and carry the PostgreSQL / University of California permission notice, which must be kept in copies and binary distributions.

## Acknowledgments

- [PostgreSQL](https://www.postgresql.org)
- [pgvector](https://github.com/pgvector/pgvector)

See [weaver/README](weaver/README) for the historical README.

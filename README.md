# WeaverDB

**Embedded PostgreSQL-derived SQL plus pgvector, inside your Java or Android app. No server process.**

Website: [weaverdb.org](https://weaverdb.org/)

WeaverDB is an embeddable database engine written in C and derived from PostgreSQL. It runs in the same process as your application and is used from Java through JNI (Java 17+) or FFM (Java 25) bindings. A port of [pgvector](https://github.com/pgvector/pgvector) with HNSW and IVFFlat indexes is built in, so relational data and vector search live in one embedded store. The Android AAR is built from the companion repository [weaver_android](https://github.com/weaverdb/weaver_android).

> **Status: stabilizing.** WeaverDB does not have the development and reliability testing of modern PostgreSQL and should not be considered production-ready yet. Crash-recovery durability work is ongoing. See [Project status](#project-status).

## Why WeaverDB

- **In-process.** The engine runs as threads inside your JVM or Android app. There is no separate database server to install, start or connect to over a socket.
- **PostgreSQL-derived SQL.** Tables, transactions, joins, subqueries and indexes in a PostgreSQL dialect (based on PostgreSQL ~7).
- **Vector search built in.** `vector`, `halfvec`, `sparsevec` and `varbit` types, L2 (`<->`), cosine (`<=>`) and inner-product (`<#>`) distances, and HNSW and IVFFlat indexes.
- **Multithreaded.** Each connection runs on its own thread in one process, and writer threads write changes to disk.
- **Java all the way.** SQL functions can be written in Java (`LANGUAGE 'java'`).
- **Two Java bindings.** JNI for Java 17 and newer, and FFM (the Foreign Function & Memory API) for Java 25.

## Getting started

The same initialization and connection code works on Java 17, 21 and 25. JVM jars (`org.weaverdb:weaverdb`, `org.weaverdb:connect21`, `org.weaverdb:connect25`) are not on Maven Central, so start by building from source.

### 1. Build

```sh
git clone https://github.com/weaverdb/weaverdb.git
cd weaverdb
mkdir build_test && cmake -S . -B build_test && cmake --build build_test
./gradlew assemble
```

This writes the native libraries to `build_test/weaver/lib` (`libweaver` and `libweaver_jni`) and the `initdb` tool to `build_test/weaver/bin`. The Java jars are written under each module's `build/libs`. The `connect17` jar (`weaver-1.1.0.jar`) is Java-only. Native libraries for the build platform ship in a classifier jar next to it, for example `weaver-1.1.0-natives-linux-x86_64.jar`.

`./gradlew assemble` compiles the Java modules and packs the classifier jar. `./gradlew build` also runs the tests, which need the native engine and `initdb` under `build_test/weaver`, so run the CMake step above first. The Java sources of `connect17`, `connect21` and `connect25` compile on current `main`, test sources included.

### 2. Create a data directory

```sh
build_test/weaver/bin/initdb -D "$PWD/testdb"
```

A missing, empty or unset data directory fails startup with an error that names the path and tells you to run `initdb`. The JVM stays alive.

### 3. Add the jars

Put `connect17` (`connect17/build/libs/weaver-1.1.0.jar`) and the matching classifier jar (for example `weaver-1.1.0-natives-linux-x86_64.jar`) on your classpath, plus `connect21` (`connect21/build/libs/weaver21-1.1.0.jar`) on Java 21 or `connect25` (`connect25/build/libs/weaver25-1.1.0.jar`) on Java 25 if you want that version's binding. The loader extracts the classifier natives on first use. You can still point at a directory of libraries with `-Djava.library.path=...` or `-Dweaver.native.path=...`:

```sh
java -cp connect17/build/libs/weaver-1.1.0.jar:connect17/build/libs/weaver-1.1.0-natives-linux-x86_64.jar:. QuickStart
```

`WeaverInitializer` picks the right native binding for the running Java version and platform automatically. With only the `connect17` jar, Java 21 uses the Java 17 JNI binding. On Java 25, when the FFM binding is selected, add `--enable-native-access=ALL-UNNAMED`. Supported classifier platforms are `natives-linux-x86_64`, `natives-linux-aarch64`, and `natives-macos-aarch64` (glibc on Linux). If the classifier for the current platform is missing, startup fails and names that classifier.

### 4. Run SQL

```java
import java.util.Properties;
import org.weaverdb.DBReference;
import org.weaverdb.FetchSet;
import org.weaverdb.WeaverInitializer;

public class QuickStart {
    public static void main(String[] args) throws Exception {
        Properties prop = new Properties();
        prop.setProperty("datadir", System.getProperty("user.dir") + "/testdb");

        WeaverInitializer.initialize(prop);

        // Connects as the anonymous user: no username or password.
        try (DBReference conn = DBReference.connect("template1")) {
            conn.execute("create table example (id int4, name varchar)");
            conn.execute("insert into example values (1, 'Tom')");

            try (var rows = FetchSet.builder(conn)
                    .parse("select id, name from example")
                    .execute()) {
                rows.forEach(r -> System.out.println(
                        r.get(0).get() + ": " + r.get(1).get()));
            }
        }

        WeaverInitializer.forceShutdown();
    }
}
```

`FetchSet.Row.get(int)` is 0-based: `r.get(0)` is the first column. Bound inputs and typed outputs are also available on `Statement`:

```java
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
```

`DBReference.connect("template1")` opens an anonymous connection, with no username or password, to the default database. Anonymous connections are allowed unless `allow_anonymous` is set to false. One native call runs at a time. Between calls another thread may use the connection. A second thread that enters during a call throws `IllegalStateException`. `helper()` opens a sub-connection.

More examples: [WeaverSample.java](connect17/src/main/java/org/weaverdb/sample/WeaverSample.java) and [Java functions over FFM](connect25/src/main/java/org/weaverdb/direct/example/README.md).

### Android

The Android AAR is built from [weaver_android](https://github.com/weaverdb/weaver_android). Current `main` of that repository requires minSdk 34, ships `arm64-v8a` and `x86_64`, embeds the `connect17` API, and starts the engine through `DBHome`. Its `weaverdb` submodule is pinned at WeaverDB `1.0.2` (`5a3b4d8`), not current WeaverDB `main` (`1.1.0`).

Maven Central currently publishes `org.weaverdb.android:dbhome` versions `1.0`, `1.0.1`, `1.0.2` and `1.0.2-debug` (latest files dated 13 July 2025). The published `1.0.2` AAR is the older library: minSdk 27, ELF LOAD segments aligned to 4 KB, `libweaver.so` without `libweaver_jni.so`, and a POM that depends on appcompat, material and commons-compress. weaver_android `main` says the current AAR is not on Maven Central yet. This repository can also cross-build the native engine for Android with `abuild.sh` and the NDK.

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

Use `<=>` for cosine distance and `<#>` for negative inner product. IVFFlat indexes are created with `using ivfflat (emb vector_l2_ops) with (lists = ...)`. Bit vectors in the tests use `varbit` values such as `'B100'`. The SQL in this example follows the pgvector tests in `connect17/src/test` and `connect25/src/test`.

## Features

| Area | Details |
|---|---|
| Engine | C, PostgreSQL ~7 derived, thread per connection, writer threads, in-process vacuum |
| SQL | PostgreSQL dialect of the ~7 era; transactions with `begin()`, `commit()` and `abort()` on `DBReference` |
| Vectors | pgvector port: `vector`, `halfvec`, `sparsevec`, `varbit`; HNSW and IVFFlat indexes |
| Java bindings | JNI (`connect17`, Java 17+), Java 21 connector (`connect21`), FFM (`connect25`, Java 25) |
| Java functions | `LANGUAGE 'java'` SQL functions; FFM upcalls on the Java 25 path |
| C interface | A C interface is also provided (`WeaverInterface.h`; `weaver_embed_sql`) |
| Crash safety | Write groups with shadow logging; crash-consistency tests and a long-running crash test (`indexHeapCrashLong`) |
| Platforms | Linux x86_64 and aarch64, macOS aarch64, Android (NDK cross-build and companion AAR); Windows and Intel macOS not supported for the JVM loader |

## Build from source

Requirements:

- CMake 4.2.1 or newer
- A C99 compiler (Clang or GCC), bison and flex
- JDK 17, 21 and 25 to assemble every Java module. The FFM module needs JDK 25. `connect17` tests launch on JDK 25.
- Linux or macOS (JVM native classifier platforms: Linux x86_64, Linux aarch64, macOS aarch64)

On current `main`:

```sh
git clone https://github.com/weaverdb/weaverdb.git
cd weaverdb
mkdir build_test && cmake -S . -B build_test && cmake --build build_test
./gradlew assemble
```

The CMake step builds the native engine into `build_test/weaver`. The CMake target for the backend program is `weaverdb` (formerly `postgres`). Gradle builds the native targets again as needed and builds the Java modules.

A single entry point, `./gradlew check`, that builds the native engine and runs the unit and integration tests is on the `cursor/gradle-single-entry-e56d` branch and is not merged into `main` yet. Once merged, it will be the recommended command. See `BUILDING.md` on that branch, which still uses the old module name `pgjava_c` because that branch predates the rename to `connect17`. On `main`, the long crash test can be run with `./gradlew :connect17:indexHeapCrashLong`. `./gradlew compileJava compileTestJava` compiles `connect17`, `connect21` and `connect25`, test sources included — verified on Ubuntu 24.04 with JDK 17, 21 and 25, on current `main`. Running the test tasks themselves additionally needs the native engine and `initdb` under `build_test/weaver`, as described under [Getting started](#getting-started).

Publish the Java modules to the local repository `build/repo` with `./gradlew publish`. That local publication is not a Maven Central release. The Maven version is set once, as `version` in the root `build.gradle` (currently `1.1.0`). Planned JVM coordinates in the build are `org.weaverdb:weaverdb`, `org.weaverdb:connect21` and `org.weaverdb:connect25`. To pack natives for several platforms into classifier jars, stage them under `natives-staging/<os>-<arch>/` (or `-Pweaver.natives.dir=...`) before the `connect17` `nativesJars` task.

## Comparison

Only verifiable facts are listed. Benchmark results are not published yet.

| | WeaverDB | H2 | SQLite (Room on Android) | embedded-postgres (Zonky) | ObjectBox |
|---|---|---|---|---|---|
| Model | In-process engine, C | Pure Java, embedded or server mode | In-process library, C | Real PostgreSQL binaries run as a separate process | In-process object database |
| Query language | PostgreSQL-derived SQL | SQL, with a PostgreSQL compatibility mode | SQL | PostgreSQL SQL | Object queries, no SQL |
| Java access | Custom `DBReference` API; no JDBC driver yet | JDBC | JDBC / Android APIs | JDBC | Object API |
| Vector search | pgvector types, HNSW and IVFFlat | No vector type in its documented data types | Via extensions such as sqlite-vec | PostgreSQL extensions such as pgvector | On-device vector search |
| Android | Companion AAR | Runs on the JVM | Built into Android | Server binaries | Supported |
| License | BSD 3-Clause | EPL 1.0 / MPL 2.0 | Public domain | Apache-2.0 | Apache-2.0 Java bindings; native libraries use the ObjectBox Binary License |

## Project status

- The engine is being stabilized. Crash-recovery durability fixes are in progress.
- The SQL dialect is based on PostgreSQL ~7 and lacks later PostgreSQL features. C extensions are not supported; Java functions are available instead.
- Networking code is mostly removed or non-functional.
- JVM artifacts are not published to Maven Central. An older Android AAR (`org.weaverdb.android:dbhome:1.0.2`) is on Maven Central; the current weaver_android AAR is not.
- Developed in spare time by Myron Scott.

## Platforms

| Platform | Status |
|---|---|
| macOS aarch64 | JVM native classifier platform; primary development target |
| Linux | Supported for native + JNI/FFM builds (x86_64 and aarch64, glibc) |
| Android | Cross-build via `abuild.sh` / NDK (`x86`, `x86_64`, `arm64-v8a`, `armeabi-v7a`); AAR built from [weaver_android](https://github.com/weaverdb/weaver_android) (`arm64-v8a`, `x86_64` on current main) |
| Windows | Not supported: POSIX-only runtime and LP64 `long`/pointer assumptions |
| macOS x86_64 | Not a supported JVM native platform |

On-disk page layouts are endian-sensitive; databases are not portable across endianness.

## Authors

Myron Scott <myron@weaverdb.org>

## License

BSD 3-Clause license. See [LICENSE](LICENSE) for details. Portions are derived from PostgreSQL and carry the PostgreSQL / University of California permission notice, which must be kept in copies and binary distributions.

## Acknowledgments

- [PostgreSQL](https://www.postgresql.org)
- [pgvector](https://github.com/pgvector/pgvector)

See [weaver/README](weaver/README) for the historical README.

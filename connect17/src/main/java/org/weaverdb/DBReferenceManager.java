
package org.weaverdb;

/**
 * Connection façade over the {@link WeaverRuntimeFactory} selected by
 * {@link WeaverRuntime}.
 *
 * @author myronscott
 */
public class DBReferenceManager {

    /**
     * Connect and retrieve a reference to a database in the current Weaver instance.
     * Weaver must be loaded and initialized before this call will work.
     *
     * @see WeaverInitializer#initialize(java.util.Properties)
     * @param database name of the database to connect to
     * @return open database reference
     */
    public static DBReference connect(String database) {
        return WeaverRuntime.factory().connect(database);
    }

    public static DBReference connect(String name, String password, String database) {
        return WeaverRuntime.factory().connectUser(name, password, database);
    }

    public static boolean hasLiveConnections() {
        return WeaverRuntime.factory().hasLiveConnections();
    }
}

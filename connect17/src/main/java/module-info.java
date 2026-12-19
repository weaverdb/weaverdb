
module org.weaverdb {
    requires java.logging;
    exports org.weaverdb;
    // Native libraries live in this module (fat jar) or in a classifier jar
    // whose packages are opened as an automatic module. Opening this package
    // lets other modules read /org/weaverdb/natives/ when needed.
    opens org.weaverdb.natives;
    uses org.weaverdb.WeaverRuntimeFactory;
    provides org.weaverdb.WeaverRuntimeFactory with org.weaverdb.base.WeaverRuntime17;
}


module org.weaverdb {
    requires java.logging;
    exports org.weaverdb;
    uses org.weaverdb.WeaverRuntimeFactory;
    provides org.weaverdb.WeaverRuntimeFactory with org.weaverdb.base.WeaverRuntime17;
}

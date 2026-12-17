
module org.weaverdb {
    requires java.logging;
    exports org.weaverdb;
    uses org.weaverdb.WeaverInitializerFactory;
    provides org.weaverdb.WeaverInitializerFactory with org.weaverdb.base.JniWeaverInitializer;
}

add_library(weaver_jni SHARED 
	WeaverStmtManager.c 
	BaseWeaverConnection.c 
	WeaverValueExtractor.c
)

if (WIN32)
    target_link_libraries(weaver_jni PRIVATE weaver -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
else()
    target_link_libraries(weaver_jni PRIVATE weaver Threads::Threads)
endif()
target_compile_definitions(weaver_jni PRIVATE WEAVER_JAVA LIB_EXTERN=extern)
target_include_directories(weaver_jni PRIVATE ${JNI_INCLUDE_DIRS})

if (APPLE)
    target_link_options(weaver_jni PRIVATE
        -fvisibility=hidden
        -exported_symbols_list ${CMAKE_CURRENT_SOURCE_DIR}/clang_mapfile.txt)
    # libweaver_jni DT_NEEDED is libweaver. @loader_path finds it next to
    # this dylib after the jar extracts both into the same cache directory.
    set_target_properties(weaver_jni PROPERTIES
        BUILD_RPATH "@loader_path"
        INSTALL_RPATH "@loader_path"
        BUILD_WITH_INSTALL_RPATH TRUE)
elseif (WIN32)
    target_link_options(weaver_jni PRIVATE
        -fvisibility=hidden
        -static-libgcc)
    set_target_properties(weaver_jni PROPERTIES
        PREFIX ""
        OUTPUT_NAME "weaver_jni"
        RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib
        LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib
        ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib)
    target_sources(weaver_jni PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/weaver_jni.def)
else()
    target_link_options(weaver_jni PRIVATE
        -fvisibility=hidden
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/mapfile.txt")
    # $ORIGIN keeps libweaver resolvable when the libraries are loaded by
    # absolute path from a cache dir and the CMake build lib/ is absent.
    set_target_properties(weaver_jni PROPERTIES
        BUILD_RPATH "\$ORIGIN"
        INSTALL_RPATH "\$ORIGIN"
        BUILD_WITH_INSTALL_RPATH TRUE)
endif()

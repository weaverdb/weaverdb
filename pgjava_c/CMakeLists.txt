
add_library(weaver_jni SHARED 
	WeaverStmtManager.c 
	BaseWeaverConnection.c 
	WeaverValueExtractor.c
)

target_link_libraries(weaver_jni PRIVATE weaver Threads::Threads)
target_compile_definitions(weaver_jni PRIVATE WEAVER_JAVA LIB_EXTERN=extern)
target_include_directories(weaver_jni PRIVATE ${JNI_INCLUDE_DIRS})

if (APPLE)
    target_link_options(weaver_jni PRIVATE
        -fvisibility=hidden
        -exported_symbols_list ${CMAKE_CURRENT_SOURCE_DIR}/clang_mapfile.txt)
else()
    target_link_options(weaver_jni PRIVATE
        -fvisibility=hidden
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/mapfile.txt")
endif()

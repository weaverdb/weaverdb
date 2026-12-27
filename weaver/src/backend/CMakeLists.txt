add_subdirectory(utils/simd)
add_subdirectory(access)
add_subdirectory(bootstrap)
add_subdirectory(catalog)
add_subdirectory(commands)
add_subdirectory(env)
add_subdirectory(executor)
add_subdirectory(lib)
add_subdirectory(libpq)
add_subdirectory(main)
add_subdirectory(nodes)
add_subdirectory(optimizer)
add_subdirectory(parser)
add_subdirectory(postmaster)
add_subdirectory(regex)
add_subdirectory(rewrite)
add_subdirectory(storage)
add_subdirectory(tcop)
add_subdirectory(utils)

add_library(weaver_engine STATIC 
    ##  access ##
    $<TARGET_OBJECTS:common> 
    $<TARGET_OBJECTS:hash>
    $<TARGET_OBJECTS:heap>
    $<TARGET_OBJECTS:index>
    $<TARGET_OBJECTS:nbtree>
    $<TARGET_OBJECTS:pgvector>
    $<TARGET_OBJECTS:transam>

    $<TARGET_OBJECTS:catalog>
    $<TARGET_OBJECTS:commands>
    $<TARGET_OBJECTS:env>
    $<TARGET_OBJECTS:executor>
    $<TARGET_OBJECTS:lib>
    $<TARGET_OBJECTS:libpq>
    $<TARGET_OBJECTS:nodes>
    ##  optimizer ##
    $<TARGET_OBJECTS:path> 
    $<TARGET_OBJECTS:plan>
    $<TARGET_OBJECTS:prep>
    $<TARGET_OBJECTS:util>

    $<TARGET_OBJECTS:parser>
    $<TARGET_OBJECTS:regex>
    $<TARGET_OBJECTS:rewrite>
    ##  storage ##
    $<TARGET_OBJECTS:buffer> 
    $<TARGET_OBJECTS:file>
    $<TARGET_OBJECTS:ipc>
    $<TARGET_OBJECTS:lmgr>
    $<TARGET_OBJECTS:page>
    $<TARGET_OBJECTS:smgr>

    $<TARGET_OBJECTS:tcop>
    ##  utils ##
    $<TARGET_OBJECTS:adt> 
    $<TARGET_OBJECTS:cache>
    $<TARGET_OBJECTS:error>
    $<TARGET_OBJECTS:fmgr>
    $<TARGET_OBJECTS:utils_hash>
    $<TARGET_OBJECTS:init>
    $<TARGET_OBJECTS:lzf>
    $<TARGET_OBJECTS:misc>
    $<TARGET_OBJECTS:mmgr>
    $<TARGET_OBJECTS:sort>
    $<TARGET_OBJECTS:time>

    $<TARGET_OBJECTS:fmgrtab>  
    $<TARGET_OBJECTS:version>  
)

if (WIN32)
    target_sources(weaver_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/port/win32.c)
endif()

add_library(weaver SHARED empty.c)

# WCancel -> JavaInterruptRunningThread -> JNI_GetCreatedJavaVMs (java.c).
# Darwin ld pulls archive members via the export list. ELF needs
# --whole-archive, and both need libjvm for that symbol.
if (APPLE)
    target_link_libraries(weaver PRIVATE weaver_engine JNI::JVM)
elseif (WIN32)
    target_link_libraries(weaver PRIVATE
        -Wl,--whole-archive weaver_engine -Wl,--no-whole-archive
        JNI::JVM ws2_32)
else()
    target_link_libraries(weaver PRIVATE
        -Wl,--whole-archive weaver_engine -Wl,--no-whole-archive
        JNI::JVM)
endif()

target_link_libraries(weaver PUBLIC Threads::Threads)
if (NOT WIN32)
    target_link_libraries(weaver PUBLIC m)
endif()

# Export maps differ by object format: Mach-O uses -exported_symbols_list with
# underscored names; ELF uses a GNU version script; PE uses a .def file.
target_compile_definitions(weaver PRIVATE LIB_EXTERN=extern)
if (APPLE)
    target_link_options(weaver PRIVATE
        -fvisibility=hidden
        -exported_symbols_list ${CMAKE_CURRENT_SOURCE_DIR}/clang_mapfile.txt)
elseif (WIN32)
    target_link_options(weaver PRIVATE
        -fvisibility=hidden
        -static-libgcc
        -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
    set_target_properties(weaver PROPERTIES
        PREFIX ""
        OUTPUT_NAME "weaver"
        RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib
        LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib
        ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib)
    target_sources(weaver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/weaver.def)
else()
    # ELF-like toolchains: use a GNU version script.
    target_link_options(weaver PRIVATE
        -fvisibility=hidden
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/mapfile.txt")
endif()

target_include_directories(weaver_engine INTERFACE ../include/interface)
target_include_directories(weaver INTERFACE ../include/interface)

add_executable(weaverdb 
    $<TARGET_OBJECTS:main> 
    $<TARGET_OBJECTS:bootstrap> 
    $<TARGET_OBJECTS:postmaster>
)

if (WIN32)
    target_link_libraries(weaverdb PRIVATE weaver_engine Threads::Threads JNI::JVM ws2_32)
    target_link_options(weaverdb PRIVATE -static-libgcc -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
else()
    target_link_libraries(weaverdb PRIVATE weaver_engine Threads::Threads m JNI::JVM)
endif()

add_custom_command(
    TARGET weaver_engine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${PROJECT_BINARY_DIR}/weaver/include/
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/../include/interface/WeaverInterface.h ${PROJECT_BINARY_DIR}/weaver/include/
    COMMAND ${CMAKE_COMMAND} -E copy  ${CMAKE_CURRENT_SOURCE_DIR}/../include/interface/connectionutil.h ${PROJECT_BINARY_DIR}/weaver/include/
    BYPRODUCTS ${PROJECT_BINARY_DIR}/weaver/include/WeaverInterface.h ${PROJECT_BINARY_DIR}/weaver/include/connectionutil.h
)

set_target_properties(weaver_engine PROPERTIES 
    PUBLIC_HEADER ../include/interface/WeaverInterface.h ../include/interface/connectionutil.h
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
    OUTPUT_NAME "weaver_engine"
    XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY ""
)


cmake_minimum_required(VERSION 4.2.1)

project("weaverdb" C)

if (WIN32)
    message(FATAL_ERROR
        "Windows is not currently a supported native build platform for WeaverDB. "
        "The engine assumes POSIX APIs (pthread, SysV/private shm, Unix paths) and "
        "LP64 long/pointer sizes. See README.md for supported platforms.")
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE on)
set(CMAKE_C_STANDARD 99)

# Single-config generators (Makefiles, Ninja) read CMAKE_BUILD_TYPE.
# Default to Debug only when the caller did not choose one, so
# -DCMAKE_BUILD_TYPE=Release stays optimized and leaves asserts off.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    message(STATUS "CMAKE_BUILD_TYPE not set; defaulting to Debug")
    set(CMAKE_BUILD_TYPE Debug CACHE STRING
        "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        "Debug" "Release" "RelWithDebInfo" "MinSizeRel")
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/weaver/lib)

find_package(Threads REQUIRED)
find_package(JNI REQUIRED COMPONENTS JVM)

if (ANDROID)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-z,max-page-size=16384")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,-z,max-page-size=16384")
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -Wl,-z,max-page-size=16384")
endif()

add_compile_definitions(PG_EXTERN=)

if (APPLE OR CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    # Match historical GNU89 inline expectations still present in some headers.
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fgnu89-inline")
endif()

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Expose POSIX/BSD APIs (strdup, etc.) under C99 on glibc.
    add_compile_definitions(LINUX _GNU_SOURCE)
endif()

add_subdirectory(weaver)
add_subdirectory(connect17)

# Tests load this tree with --target weaverdb. These are not link
# dependencies of the server binary, but they have to land in weaver/.
add_dependencies(weaverdb weaver_jni initdb weaver_id weaver_version)

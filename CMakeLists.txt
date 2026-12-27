cmake_minimum_required(VERSION 4.2.1)

project("weaverdb" C)

if (WIN32 AND NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR
        "WeaverDB Windows builds require x86_64 (LLP64). 32-bit Windows is not supported.")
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

if (WIN32)
    # Cross builds cannot use the host FindJNI JVM library. Headers come from
    # the host JDK; jni_md.h is the Windows one in weaver/src/include/port/win32.
    if (NOT JNI_INCLUDE_DIRS)
        if (DEFINED ENV{JAVA_HOME})
            set(JNI_INCLUDE_DIRS "$ENV{JAVA_HOME}/include")
        elseif (EXISTS "/usr/lib/jvm/java-21-openjdk-amd64/include")
            set(JNI_INCLUDE_DIRS "/usr/lib/jvm/java-21-openjdk-amd64/include")
        endif()
    endif()
    if (NOT JNI_INCLUDE_DIRS)
        message(FATAL_ERROR "Windows builds need JAVA_HOME or JNI_INCLUDE_DIRS for JNI headers.")
    endif()
    list(APPEND JNI_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/weaver/src/include/port/win32")
    set(WEAVER_WIN_JDK_LIB "")
    if (DEFINED ENV{WEAVER_WINDOWS_JDK} AND EXISTS "$ENV{WEAVER_WINDOWS_JDK}/lib/jvm.lib")
        set(WEAVER_WIN_JDK_LIB "$ENV{WEAVER_WINDOWS_JDK}/lib/jvm.lib")
    elseif (EXISTS "/tmp/jdkwin/jdk-21.0.13.1+2/lib/jvm.lib")
        set(WEAVER_WIN_JDK_LIB "/tmp/jdkwin/jdk-21.0.13.1+2/lib/jvm.lib")
    endif()
    if (NOT TARGET JNI::JVM)
        add_library(JNI::JVM UNKNOWN IMPORTED)
        if (WEAVER_WIN_JDK_LIB)
            set_target_properties(JNI::JVM PROPERTIES IMPORTED_LOCATION "${WEAVER_WIN_JDK_LIB}")
        else()
            # Delay-load fallback: Java functions are resolved from the process JVM.
            set_target_properties(JNI::JVM PROPERTIES IMPORTED_LOCATION "")
        endif()
    endif()
    include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR}/weaver/src/include/port/win32)
    # MinGW/MSVC default off_t and lseek() to 32-bit long. WeaverDB file
    # offsets, WAL, and relation sizes are 64-bit.
    add_compile_definitions(WIN32 _WIN32 WIN32_LEAN_AND_MEAN _FILE_OFFSET_BITS=64)
    if (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(
            -Wformat
            -Werror=pointer-to-int-cast
            -Werror=int-to-pointer-cast)
    elseif (MSVC)
        add_compile_options(/we4311 /we4312 /we4302)
    endif()
    # DLL output names: Java's System.mapLibraryName("weaver") is weaver.dll.
    set(CMAKE_SHARED_LIBRARY_PREFIX "")
else()
    find_package(JNI REQUIRED COMPONENTS JVM)
endif()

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

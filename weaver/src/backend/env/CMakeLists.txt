

get_property(BUILDTIME GLOBAL PROPERTY BUILDTIME)

add_library(env OBJECT env.c dbwriter.c poolsweep.c freespace.c 
	vacuumlazy.c bitmapset.c 
	weaver_crc.c analyze.c dolhelper.c delegatedscan.c 
	WeaverConnection.c FieldTransfer.c connectionutil.c
)

add_dependencies(env fmgrtab)

target_compile_definitions(env PRIVATE
    BUILDTIME=${BUILDTIME}
    # Export visibility is controlled by Mach-O export lists / ELF version scripts
    # on the shared library targets; keep declarations as plain extern here.
    LIB_EXTERN=extern
)
target_include_directories(env PRIVATE ${JNI_INCLUDE_DIRS} ../access/pgvector)

if (CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_compile_definitions(env PRIVATE ANDROID NOCUSERID)
elseif (CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
    # Avoid deprecated cuserid().
    target_compile_definitions(env PRIVATE NOCUSERID)
endif()

# create the executable
add_library(libpq OBJECT be-dumpdata.c be-pqexec.c portal.c portalbuf.c 
	auth.c hba.c crypt.c password.c 
	pqcomm.c pqformat.c pqpacket.c pqsignal.c util.c
)

if (CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_compile_definitions(libpq PRIVATE ANDROID NOCRYPT)
elseif (CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_compile_definitions(libpq PRIVATE NOCUSERID)
elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # glibc moved crypt() to libcrypt; networking auth is largely unused here.
    target_compile_definitions(libpq PRIVATE NOCRYPT)
elseif (WIN32)
    target_compile_definitions(libpq PRIVATE NOCRYPT NOCUSERID)
endif()

add_dependencies(libpq fmgrtab)
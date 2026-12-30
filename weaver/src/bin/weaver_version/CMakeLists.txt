

add_executable(weaver_version 
    weaver_version.c     
    $<TARGET_OBJECTS:version>  
)

if (WIN32)
    target_sources(weaver_version PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../backend/port/win32.c)
    target_link_libraries(weaver_version PRIVATE -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic ws2_32)
    target_link_options(weaver_version PRIVATE -static-libgcc)
endif()


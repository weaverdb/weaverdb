

add_executable(weaver_id
    weaver_id.c     
)

if (WIN32)
    target_sources(weaver_id PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../backend/port/win32.c)
    target_link_libraries(weaver_id PRIVATE -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic ws2_32)
    target_link_options(weaver_id PRIVATE -static-libgcc)
endif()


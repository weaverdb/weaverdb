

add_executable(weaver_id
    weaver_id.c     
)

if (WIN32)
    target_sources(weaver_id PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../backend/port/win32.c)
    target_include_directories(weaver_id PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include/port/win32)
    target_link_libraries(weaver_id PRIVATE ws2_32)
endif()


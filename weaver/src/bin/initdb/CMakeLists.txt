get_property(INSTALL GLOBAL PROPERTY INSTALL)
get_property(INSTL_EXE_OPTS GLOBAL PROPERTY INSTALL_EXE_OPTS)

if (WIN32)
    add_executable(initdb initdb.c)
    target_link_libraries(initdb PRIVATE Threads::Threads)
else()
    add_custom_command(
        OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/initdb
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/initdb.sh
        COMMAND sed -e 's/__MULTIBYTE__/${MULTIBYTE}/g' < initdb.sh > ${CMAKE_CURRENT_BINARY_DIR}/initdb
        COMMAND ${INSTALL} ${INSTL_EXE_OPTS} ${CMAKE_CURRENT_BINARY_DIR}/initdb ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/initdb
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    )

    add_custom_target(initdb ALL DEPENDS ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/initdb)
endif()

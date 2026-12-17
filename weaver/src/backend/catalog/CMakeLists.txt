
get_property(BKIOPTS GLOBAL PROPERTY BKIOPTS)
get_property(CONFIGFILE GLOBAL PROPERTY CONFIGFILE)

set(TEMPLATEDIR ${CMAKE_ARCHIVE_OUTPUT_DIRECTORY})

file(MAKE_DIRECTORY ${TEMPLATEDIR})

set(GENBKI ./genbki.sh)

set(GLOBALBKI_SRCS weaver_database.h weaver_variable.h weaver_shadow.h weaver_group.h weaver_log.h)

set(LOCALBKI_SRCS weaver_proc.h weaver_type.h weaver_attribute.h weaver_class.h 
                 weaver_inherits.h weaver_index.h weaver_statistic.h 
                 weaver_operator.h weaver_opclass.h weaver_am.h weaver_amop.h weaver_amproc.h 
                 weaver_language.h 
                 weaver_schema.h weaver_trigger.h weaver_extent.h weaver_extstore.h 
                 weaver_aggregate.h weaver_ipl.h weaver_inheritproc.h 
                 weaver_rewrite.h weaver_listener.h weaver_description.h indexing.h 
                )

list(TRANSFORM GLOBALBKI_SRCS PREPEND ../../include/catalog/)
list(TRANSFORM LOCALBKI_SRCS PREPEND ../../include/catalog/)

add_custom_command(
    OUTPUT global1.bki.source global1.description local1_template1.bki.source local1_template1.description
    DEPENDS ${GLOBALBKI_SRCS} ${LOCALBKI_SRCS}
    COMMAND chmod 755 ${GENBKI}
    COMMAND env CONFIGFILE=${CONFIGFILE} CPP=${CMAKE_C_COMPILER} sh ${GENBKI} ${BKIOPTS} ${GLOBALBKI_SRCS} > ${CMAKE_CURRENT_BINARY_DIR}/global1.bki.source 2> ${CMAKE_CURRENT_BINARY_DIR}/global1.description
    COMMAND env CONFIGFILE=${CONFIGFILE} CPP=${CMAKE_C_COMPILER} sh ${GENBKI} ${BKIOPTS} ${LOCALBKI_SRCS} > ${CMAKE_CURRENT_BINARY_DIR}/local1_template1.bki.source 2> ${CMAKE_CURRENT_BINARY_DIR}/local1_template1.description
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
)

add_custom_command( 
    OUTPUT ${TEMPLATEDIR}/global1.bki.source ${TEMPLATEDIR}/global1.description ${TEMPLATEDIR}/local1_template1.bki.source ${TEMPLATEDIR}/local1_template1.description
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/global1.bki.source ${CMAKE_CURRENT_BINARY_DIR}/global1.description ${CMAKE_CURRENT_BINARY_DIR}/local1_template1.bki.source ${CMAKE_CURRENT_BINARY_DIR}/local1_template1.description
    COMMAND ${CMAKE_COMMAND} -E copy global1.bki.source ${TEMPLATEDIR}/global1.bki.source
    COMMAND ${CMAKE_COMMAND} -E copy global1.description ${TEMPLATEDIR}/global1.description
    COMMAND ${CMAKE_COMMAND} -E copy local1_template1.bki.source ${TEMPLATEDIR}/local1_template1.bki.source
    COMMAND ${CMAKE_COMMAND} -E copy local1_template1.description ${TEMPLATEDIR}/local1_template1.description
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

add_library(catalog OBJECT catalog.c heap.c index.c indexing.c weaver_aggregate.c weaver_operator.c weaver_proc.c weaver_type.c
    ${TEMPLATEDIR}/global1.bki.source 
    ${TEMPLATEDIR}/global1.description 
    ${TEMPLATEDIR}/local1_template1.bki.source 
    ${TEMPLATEDIR}/local1_template1.description
)

# Test-only driver for CriticalIO / DBWriter concurrency regressions.
# Links weaver_engine directly so it can hold/release CriticalIO locks while
# exercising the real DBWriter and SyncWriter threads. Not a production tool.

if (NOT DEFINED BLCKSZ)
	set(BLCKSZ 8192)
endif()

add_executable(weaver_dbwriter_cio_test
	dbwriter_cio_test.c
	shadow_probe.c
	btree_reap_helper.c
	remaining_cio_helper.c
)

target_link_libraries(weaver_dbwriter_cio_test PRIVATE
	weaver_engine
	Threads::Threads
	m
	JNI::JVM
)

target_compile_definitions(weaver_dbwriter_cio_test PRIVATE
	LIB_EXTERN=
	BLCKSZ=${BLCKSZ}
)

target_include_directories(weaver_dbwriter_cio_test PRIVATE
	${CMAKE_SOURCE_DIR}/weaver/src/include/interface
	${CMAKE_SOURCE_DIR}/weaver/src/include
	${CMAKE_BINARY_DIR}/weaver/src/include
)

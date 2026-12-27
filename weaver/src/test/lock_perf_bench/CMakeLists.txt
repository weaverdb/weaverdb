# Test-only lock/CriticalIO performance benchmark. Not a production tool.

if (NOT DEFINED BLCKSZ)
	set(BLCKSZ 8192)
endif()

add_executable(weaver_lock_perf_bench EXCLUDE_FROM_ALL weaver_lock_perf_bench.c)

target_link_libraries(weaver_lock_perf_bench PRIVATE weaver Threads::Threads m)

target_compile_definitions(weaver_lock_perf_bench PRIVATE
	LIB_EXTERN=
	BLCKSZ=${BLCKSZ}
)

target_include_directories(weaver_lock_perf_bench PRIVATE
	${CMAKE_SOURCE_DIR}/weaver/src/include/interface
)

if (APPLE)
	set(_bench_rpath "@loader_path/../lib")
else()
	set(_bench_rpath "\$ORIGIN/../lib")
endif()

set_target_properties(weaver_lock_perf_bench PROPERTIES
	BUILD_RPATH "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
	INSTALL_RPATH "${_bench_rpath}"
	BUILD_WITH_INSTALL_RPATH FALSE
)

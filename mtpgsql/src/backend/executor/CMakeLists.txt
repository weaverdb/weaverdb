
# collect up the source files
file(GLOB SRC_FILES "*.c")

add_library(executor OBJECT ${SRC_FILES})
add_dependencies(executor fmgrtab)

target_include_directories(executor PRIVATE ${JNI_INCLUDE_DIRS})

# SIMD helpers for high-impact acceleration in executor (aggs, scans, etc.)
target_link_libraries(executor PRIVATE simd)

# pgvector headers so executor/plan code can see vector types / index AM declarations
# (port-stubs intentionally *not* added here to avoid shadowing real headers like utils/varbit.h)
target_include_directories(executor PRIVATE ../access/pgvector)
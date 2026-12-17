
add_library(fmgr OBJECT fmgr.c)
add_dependencies(fmgr fmgrtab)
target_include_directories(fmgr PRIVATE ${JNI_INCLUDE_DIRS})

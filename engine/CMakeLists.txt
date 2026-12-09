# salvor-engine: the TestDisk/PhotoRec core, built without ncurses, plus Salvor's own
# entry point. In M0 it only proves the core compiles and links as one program; the
# broker, workers and JSON Lines protocol arrive in M1.

set(TD_ROOT "${PROJECT_SOURCE_DIR}/third_party/testdisk")
set(TD_SRC "${TD_ROOT}/src")
if(NOT EXISTS "${TD_SRC}/Makefile.am")
  message(FATAL_ERROR "third_party/testdisk is empty. Run: git submodule update --init")
endif()

include(cmake/TestDiskConfig.cmake)
include(cmake/TestDiskSources.cmake)
testdisk_engine_sources("${TD_SRC}" TD_CORE_SOURCES)
list(LENGTH TD_CORE_SOURCES _td_count)
message(STATUS "TestDisk core: ${_td_count} source files from Makefile.am")

# Upstream code, compiled as one object library so every object gets linked: an
# unresolved symbol anywhere in the core fails the build (the link test).
add_library(testdisk_core OBJECT ${TD_CORE_SOURCES})
target_include_directories(testdisk_core PUBLIC "${TD_CONFIG_DIR}" "${TD_SRC}")
target_compile_definitions(testdisk_core PUBLIC HAVE_CONFIG_H)
# Upstream's ~1,400 warnings would bury ours; they're upstream's to fix.
target_compile_options(testdisk_core PRIVATE -w)

add_executable(salvor-engine src/main.c)
target_link_libraries(salvor-engine PRIVATE testdisk_core ${TD_LIBRARIES})
target_compile_definitions(salvor-engine PRIVATE "SALVOR_VERSION=\"${SALVOR_VERSION}\"")
target_compile_options(salvor-engine PRIVATE -Wall -Wextra)

add_test(NAME engine-version COMMAND salvor-engine --version)
set_tests_properties(engine-version PROPERTIES PASS_REGULAR_EXPRESSION "TestDisk/PhotoRec core")
add_test(NAME engine-list-disks COMMAND salvor-engine --list-disks)

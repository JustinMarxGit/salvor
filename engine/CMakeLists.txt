# salvor-engine: the TestDisk/PhotoRec core, built without ncurses, plus Salvor's own
# code: the JSON Lines protocol the GUI talks (docs/protocol.md) and drive facts the
# core doesn't collect.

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
# 64-bit file offsets where off_t is 32 bits by default (mingw-w64, even on 64-bit
# Windows): otherwise an image over 2 GiB fails fstat() and doesn't open, and reads
# past 2 GiB fail. Upstream's configure does the same (AC_SYS_LARGEFILE). Set for every
# file, ours included, so all of them agree on off_t and struct stat.
include(CheckTypeSize)
check_type_size("off_t" TD_SIZEOF_OFF_T)
if(TD_SIZEOF_OFF_T EQUAL 4)
  target_compile_definitions(testdisk_core PUBLIC _FILE_OFFSET_BITS=64)
endif()
# Upstream's ~1,400 warnings would bury ours; they're upstream's to fix.
target_compile_options(testdisk_core PRIVATE -w)

# fidentify, upstream's own, for salvor-engine fidentify (and Identify files in the app):
# its main() is renamed so it can share the executable.
add_library(testdisk_fidentify OBJECT "${TD_SRC}/fidentify.c")
target_link_libraries(testdisk_fidentify PRIVATE testdisk_core)
target_compile_definitions(testdisk_fidentify PRIVATE main=fidentify_main)
target_compile_options(testdisk_fidentify PRIVATE -w)

# TestDisk's and PhotoRec's own command lines (salvor-engine testdisk ..., photorec ...),
# upstream's mains renamed the same way. The engine defines need_to_stop once for both
# (main.c), so their Ctrl+C still stops the core (fork: NEED_TO_STOP_DEFINED_ELSEWHERE).
add_library(testdisk_cli OBJECT "${TD_SRC}/testdisk.c" "${TD_SRC}/phmain.c")
target_link_libraries(testdisk_cli PRIVATE testdisk_core)
target_compile_definitions(testdisk_cli PRIVATE NEED_TO_STOP_DEFINED_ELSEWHERE)
set_source_files_properties("${TD_SRC}/testdisk.c" PROPERTIES COMPILE_DEFINITIONS main=testdisk_main)
set_source_files_properties("${TD_SRC}/phmain.c" PROPERTIES COMPILE_DEFINITIONS main=photorec_main)
target_compile_options(testdisk_cli PRIVATE -w)

# cJSON (MIT), vendored in third_party/cjson.
add_library(cjson STATIC "${PROJECT_SOURCE_DIR}/third_party/cjson/cJSON.c")
target_include_directories(cjson PUBLIC "${PROJECT_SOURCE_DIR}/third_party/cjson")
if(UNIX)
  target_link_libraries(cjson PUBLIC m)
endif()

if(WIN32)
  set(_engine_platform src/platform_windows.c src/child_windows.c)
else()
  set(_engine_platform src/platform_linux.c src/child_linux.c)
  find_package(Threads REQUIRED)
  set(_engine_threads Threads::Threads)
endif()
add_executable(salvor-engine
  src/main.c src/changes.c src/commit.c src/disktools.c src/reread.c src/staging.c src/deepscan.c src/files.c src/found.c src/fixvideo.c src/fixmp4.c src/hooks.c src/imageformat.c src/jobs.c src/partitions.c src/protocol.c src/repair.c src/image.c src/rebuild.c src/rebuild_files.c src/rebuild_jpeg.c src/rebuild_pdf.c src/rebuild_movie.c src/rebuild_chain.c src/rebuild_png.c src/rebuild_ogg.c src/rebuild_flac.c src/rebuild_mp3.c src/rebuild_ts.c src/rebuild_zip.c src/rebuild_sqlite.c src/rebuild_7z.c src/rebuild_lzma.c src/rebuild_rar.c src/serve.c src/sources.c
  ${_engine_platform})
# zlib unpacks and checks ZIP-based files when they are rebuilt from pieces.
find_package(ZLIB REQUIRED)
target_link_libraries(salvor-engine PRIVATE testdisk_core testdisk_fidentify testdisk_cli cjson ${TD_LIBRARIES} ZLIB::ZLIB ${_engine_threads})
target_compile_definitions(salvor-engine PRIVATE
  "SALVOR_VERSION=\"${SALVOR_VERSION}\"" "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\"")
# FAAD2 (GPL-2.0-or-later) tells where each AAC frame ends, for Fix a video file on MP4
# and MOV videos with AAC sound. Optional: without it, such a copy keeps the picture and
# leaves the sound out.
option(SALVOR_WITH_FAAD "Read AAC sound in Fix a video file (needs FAAD2)" ON)
if(SALVOR_WITH_FAAD)
  find_path(FAAD_INCLUDE_DIR neaacdec.h)
  find_library(FAAD_LIBRARY NAMES faad faad2)
  if(FAAD_INCLUDE_DIR AND FAAD_LIBRARY)
    message(STATUS "FAAD2: ${FAAD_LIBRARY}")
    target_include_directories(salvor-engine PRIVATE "${FAAD_INCLUDE_DIR}")
    target_link_libraries(salvor-engine PRIVATE "${FAAD_LIBRARY}")
    target_compile_definitions(salvor-engine PRIVATE SALVOR_HAVE_FAAD=1)
  else()
    # Every build Salvor ships has it; a build without it must say so.
    message(FATAL_ERROR "FAAD2 not found (Arch: faad2; Debian and Ubuntu: libfaad-dev; MSYS2: "
      "mingw-w64-ucrt-x86_64-faad2). Configure with -DSALVOR_WITH_FAAD=OFF to build without it: "
      "Fix a video file then leaves AAC sound out of MP4 and MOV copies.")
  endif()
endif()
# libarchive (BSD-2-Clause) unpacks RAR 4 and RAR 5 files, so a RAR archive rebuilt from
# pieces is proven by each file's CRC-32. Optional: without it, only files kept as they
# are (not packed) and volume parts can be checked across a break.
option(SALVOR_WITH_LIBARCHIVE "Unpack RAR files when rebuilding them (needs libarchive)" ON)
if(SALVOR_WITH_LIBARCHIVE)
  find_package(LibArchive)
  if(LibArchive_FOUND)
    message(STATUS "libarchive: ${LibArchive_LIBRARIES} (${LibArchive_VERSION})")
    target_link_libraries(salvor-engine PRIVATE LibArchive::LibArchive)
    target_compile_definitions(salvor-engine PRIVATE SALVOR_HAVE_LIBARCHIVE=1)
  else()
    message(FATAL_ERROR "libarchive not found (Arch: libarchive; Debian and Ubuntu: libarchive-dev; "
      "MSYS2: mingw-w64-ucrt-x86_64-libarchive). Configure with -DSALVOR_WITH_LIBARCHIVE=OFF to build "
      "without it: a RAR archive in pieces is then rebuilt only where its files are stored, not packed.")
  endif()
endif()
target_compile_options(salvor-engine PRIVATE -Wall -Wextra)
# The 7z rebuild unpacks up to 16 GiB while it tries pieces: optimised in debug builds too,
# or its tests take minutes. It counts bytes, not time, so the results are the same.
set_source_files_properties(src/rebuild_7z.c src/rebuild_lzma.c PROPERTIES
  COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
install(TARGETS salvor-engine RUNTIME DESTINATION "${SALVOR_ENGINE_INSTALL_DIR}")

add_test(NAME engine-version COMMAND salvor-engine --version)
set_tests_properties(engine-version PROPERTIES PASS_REGULAR_EXPRESSION "TestDisk/PhotoRec core")
add_test(NAME engine-list-disks COMMAND salvor-engine --list-disks)

# Drives a real engine over the protocol, with disk images made on the fly.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME engine-protocol
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_protocol.py"
            "$<TARGET_FILE:salvor-engine>")
  # salvor-engine fidentify, as upstream's and with --json.
  add_test(NAME engine-identify
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_identify.py"
            "$<TARGET_FILE:salvor-engine>")
  # salvor-engine testdisk / photorec: TestDisk's and PhotoRec's own command lines.
  add_test(NAME engine-cli
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_cli.py"
            "$<TARGET_FILE:salvor-engine>")
  # Deep scans of images made in the test, in worker processes, with Stop.
  add_test(NAME engine-deepscan
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_deepscan.py"
            "$<TARGET_FILE:salvor-engine>")
  # Rebuild: files in shuffled pieces, put back together after a deep scan. The slowest
  # tests by far, so each class of test_rebuild.py is a test of its own, for ctest to run
  # side by side. Every class must be here: engine-rebuild-groups fails for one left out.
  set(_rebuild_groups RebuildTests PhotoTests DocumentTests PdfTests MovieTests ChainTests
    RecordingTests ArchiveTests DatabaseTests SevenZipTests SevenZipTiny4kTests
    SevenZipTiny512Tests RarTests FreeSpaceTests)
  foreach(_group IN LISTS _rebuild_groups)
    string(REGEX REPLACE "Tests$" "" _name "${_group}")
    string(TOLOWER "${_name}" _name)
    add_test(NAME "engine-rebuild-${_name}"
      COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_rebuild.py"
              "$<TARGET_FILE:salvor-engine>" "${_group}")
  endforeach()
  add_test(NAME engine-rebuild-groups
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_rebuild.py"
            --groups ${_rebuild_groups})
  # Fix a video file: MKV and WebM videos left unfinished or damaged, made to play and seek.
  add_test(NAME engine-fixvideo
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_fixvideo.py"
            "$<TARGET_FILE:salvor-engine>")
  # Files: folders listed and files copied out of FAT, ext4 and NTFS images.
  add_test(NAME engine-files
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_files.py"
            "$<TARGET_FILE:salvor-engine>")
  # Commit and undo: reviewed changes written to images, with a backup, and refusals.
  add_test(NAME engine-commit
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_commit.py"
            "$<TARGET_FILE:salvor-engine>")
  # Partitions: Analyse, Quick and Deeper Search, the list's rules, a table staged then written.
  add_test(NAME engine-partitions
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_partitions.py"
            "$<TARGET_FILE:salvor-engine>")
  # Repair: boot sectors checked, copied, rebuilt; FAT, root folder and MFT repairs; ext
  # backup superblocks; MBR boot code. All staged on images, never written.
  add_test(NAME engine-repair
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_repair.py"
            "$<TARGET_FILE:salvor-engine>")
  # Create image: a partition or the whole drive copied byte for byte, carried on after a
  # stop; refusals. No other tools needed, so it runs on Windows too.
  add_test(NAME engine-image
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_image.py"
            "$<TARGET_FILE:salvor-engine>")
  # Disk tools: a drive's geometry, sector size, /safe and /direct reaching every
  # request; the sector viewer; a partition at an offset; header.log. mkfs.vfat for the
  # offset tests, O_DIRECT where the test folder takes it.
  add_test(NAME engine-disk-tools
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_disk_tools.py"
            "$<TARGET_FILE:salvor-engine>")
  # The system re-reads a written table on a loop device. Root only, with
  # SALVOR_LOOP_TESTS=1 (CI's re-read job); skipped everywhere else.
  add_test(NAME engine-reread-loop
    COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tests/engine/test_reread_loop.py"
            "$<TARGET_FILE:salvor-engine>")
endif()

# The staging disk on its own: writes kept as changes, reads that see them.
add_executable(test-staging "${PROJECT_SOURCE_DIR}/tests/engine/test_staging.c" src/staging.c src/changes.c)
target_include_directories(test-staging PRIVATE src "${TD_CONFIG_DIR}" "${TD_SRC}")
target_compile_definitions(test-staging PRIVATE HAVE_CONFIG_H)
target_link_libraries(test-staging PRIVATE cjson)
target_compile_options(test-staging PRIVATE -Wall -Wextra)
add_test(NAME engine-staging COMMAND test-staging)

# After a write the system can't re-read in one go: its partitions against the new
# table, from a fake sysfs folder, and the steps between them.
add_executable(test-reread "${PROJECT_SOURCE_DIR}/tests/engine/test_reread.c" src/reread.c)
target_include_directories(test-reread PRIVATE src)
target_link_libraries(test-reread PRIVATE cjson)
target_compile_options(test-reread PRIVATE -Wall -Wextra)
add_test(NAME engine-reread COMMAND test-reread)

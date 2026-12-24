# Source list for the engine, read from TestDisk's own src/Makefile.am, so a file
# upstream adds is built here too without anyone remembering to add it.
#
# The engine is the union of the testdisk and photorec programs, built without
# ncurses, minus the files that can't share one executable as they are:
#   testdisk.c, phmain.c  both define main() and need_to_stop; engine/CMakeLists.txt
#                         builds them on their own with main() renamed, for
#                         salvor-engine testdisk and photorec (engine/src/main.c
#                         defines need_to_stop)
#   partgptro.c           PhotoRec's read-only GPT writer; we keep testdisk's partgptw.c
# fidentify.c is not in either list: engine/CMakeLists.txt builds it on its own, with
# its main() renamed, for salvor-engine fidentify.

# Value of make variable NAME in CONTENT, with $(OTHER) references expanded.
# An undefined variable expands to nothing, as in make.
function(_td_make_var content name out)
  if(NOT content MATCHES "(^|\n)${name}[ \t]*=([^\n]*)")
    set(${out} "" PARENT_SCOPE)
    return()
  endif()
  set(value "${CMAKE_MATCH_2}")
  while(value MATCHES "\\$\\(([A-Za-z_][A-Za-z0-9_]*)\\)")
    set(ref "${CMAKE_MATCH_1}")
    _td_make_var("${content}" "${ref}" sub)
    string(REPLACE "$(${ref})" "${sub}" value "${value}")
  endwhile()
  set(${out} "${value}" PARENT_SCOPE)
endfunction()

function(testdisk_engine_sources src_dir out)
  set(makefile "${src_dir}/Makefile.am")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${makefile}")
  file(READ "${makefile}" mk)
  string(REPLACE "\r" "" mk "${mk}")     # a Windows checkout may have CRLF line ends
  string(REPLACE "\\\n" " " mk "${mk}")   # join continued lines

  set(sources "")
  foreach(var testdisk_SOURCES photorec_C_SOURCES)
    _td_make_var("${mk}" ${var} raw)
    if(raw STREQUAL "")
      message(FATAL_ERROR "TestDisk's Makefile.am no longer defines ${var}. "
                          "Update engine/cmake/TestDiskSources.cmake.")
    endif()
    separate_arguments(words UNIX_COMMAND "${raw}")
    foreach(word IN LISTS words)
      if(word MATCHES "\\.c$")
        list(APPEND sources "${word}")
      endif()
    endforeach()
  endforeach()

  list(REMOVE_DUPLICATES sources)
  foreach(excluded testdisk.c phmain.c partgptro.c)
    if(NOT excluded IN_LIST sources)
      message(FATAL_ERROR "Expected ${excluded} in TestDisk's sources; upstream changed. "
                          "Check engine/cmake/TestDiskSources.cmake.")
    endif()
  endforeach()
  list(REMOVE_ITEM sources testdisk.c phmain.c partgptro.c)
  list(SORT sources)

  list(TRANSFORM sources PREPEND "${src_dir}/")
  foreach(file IN LISTS sources)
    if(NOT EXISTS "${file}")
      message(FATAL_ERROR "Makefile.am lists ${file}, which does not exist")
    endif()
  endforeach()
  set(${out} "${sources}" PARENT_SCOPE)
endfunction()

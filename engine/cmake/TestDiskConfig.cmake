# Finds TestDisk's libraries and writes its config.h with CMake: the same macros its
# autotools build defines on this machine. A macro missing here quietly switches a
# feature off, so tools/check_config_parity.py compares the two in CI.
#
# The header and function lists are read from TestDisk's configure.ac, so checks
# upstream adds are made here too. The rest mirrors configure.ac by hand.
#
# Expects TD_ROOT. Sets TD_CONFIG_DIR (holds config.h) and TD_LIBRARIES.

include(CheckCSourceCompiles)
include(CheckFunctionExists)
include(CMakePushCheckState)

set(TD_CONFIG_DIR "${CMAKE_CURRENT_BINARY_DIR}/testdisk-config")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TD_ROOT}/configure.ac")
file(READ "${TD_ROOT}/configure.ac" _td_ac)
string(REPLACE "\r" "" _td_ac "${_td_ac}")   # a Windows checkout may have CRLF line ends

set(_td_defs "")
macro(_td_define name value)
  string(APPEND _td_defs "#define ${name} ${value}\n")
endmacro()

# "sys/mount.h" -> HAVE_SYS_MOUNT_H, the way autoconf names it
function(_td_have_name item out)
  string(TOUPPER "HAVE_${item}" name)
  string(REGEX REPLACE "[^A-Z0-9_]" "_" name "${name}")
  set(${out} "${name}" PARENT_SCOPE)
endfunction()

# Every item of every "MACRO([a b c]" call in configure.ac, in order
function(_td_ac_items macro out)
  string(REGEX MATCHALL "${macro}\\(\\[[^]]*\\]" calls "${_td_ac}")
  set(items "")
  foreach(call IN LISTS calls)
    string(REGEX REPLACE "^${macro}\\(\\[" "" call "${call}")
    string(REGEX REPLACE "]$" "" call "${call}")
    string(REPLACE "\n" " " call "${call}")
    separate_arguments(words UNIX_COMMAND "${call}")
    list(APPEND items ${words})
  endforeach()
  list(REMOVE_DUPLICATES items)
  set(${out} "${items}" PARENT_SCOPE)
endfunction()

# Like autoconf, every compile check below starts with the defines found so far
# (autoconf's confdefs.h): ntfs-3g's headers, for one, only include <time.h> when
# HAVE_TIME_H is set, and fail without it.
macro(_td_check_compiles source result)
  set(_td_saved_target_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)   # compile only, like AC_COMPILE_IFELSE
  check_c_source_compiles("${_td_defs}${source}" ${result})
  set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_td_saved_target_type}")
endmacro()
macro(_td_check_links source result)                 # like AC_LINK_IFELSE
  check_c_source_compiles("${_td_defs}${source}" ${result})
endmacro()

# autoconf's default includes for compile checks
set(_td_default_includes [=[
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <stdint.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
]=])

cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)
set(CMAKE_REQUIRED_QUIET ON)

# ---- identity (AC_INIT, TESTDISKDATE) ----------------------------------------------
if(NOT _td_ac MATCHES "AC_INIT\\(\\[([^]]*)\\],\\[([^]]*)\\],\\[([^]]*)\\]\\)")
  message(FATAL_ERROR "Can't read AC_INIT from ${TD_ROOT}/configure.ac")
endif()
set(TD_PACKAGE "${CMAKE_MATCH_1}")
set(TD_VERSION "${CMAKE_MATCH_2}")
set(TD_BUGREPORT "${CMAKE_MATCH_3}")
if(NOT _td_ac MATCHES "TESTDISKDATE=\"([^\"]*)\"")
  message(FATAL_ERROR "Can't read TESTDISKDATE from ${TD_ROOT}/configure.ac")
endif()
set(TD_DATE "${CMAKE_MATCH_1}")
_td_define(PACKAGE "\"${TD_PACKAGE}\"")
_td_define(PACKAGE_BUGREPORT "\"${TD_BUGREPORT}\"")
_td_define(PACKAGE_NAME "\"${TD_PACKAGE}\"")
_td_define(PACKAGE_STRING "\"${TD_PACKAGE} ${TD_VERSION}\"")
_td_define(PACKAGE_TARNAME "\"${TD_PACKAGE}\"")
_td_define(PACKAGE_URL "\"\"")
_td_define(PACKAGE_VERSION "\"${TD_VERSION}\"")
_td_define(VERSION "\"${TD_VERSION}\"")
_td_define(TESTDISKDATE "\"${TD_DATE}\"")
_td_define(_GNU_SOURCE 1)
_td_define(STDC_HEADERS 1)
_td_define(ENABLE_DFXML 1)

# ---- target ------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  _td_define(TARGET_LINUX 1)
elseif(CMAKE_SYSTEM_NAME MATCHES "BSD$")
  _td_define(TARGET_BSD 1)
elseif(CMAKE_SYSTEM_NAME STREQUAL "SunOS")
  _td_define(TARGET_SOLARIS 1)
endif()
if(CMAKE_C_BYTE_ORDER STREQUAL "LITTLE_ENDIAN")
  _td_define(TESTDISK_LSB 1)
elseif(CMAKE_C_BYTE_ORDER STREQUAL "BIG_ENDIAN")
  _td_define(WORDS_BIGENDIAN 1)   # AC_C_BIGENDIAN
endif()

# ---- headers -------------------------------------------------------------------------
# autoconf checks its default-include headers first, and sys/wait.h for
# AC_HEADER_SYS_WAIT; then configure.ac's own lists, in order.
set(_td_headers stdio.h stdlib.h string.h inttypes.h stdint.h strings.h sys/stat.h
                sys/types.h unistd.h sys/wait.h)
_td_ac_items(AC_CHECK_HEADERS _td_listed_headers)
list(APPEND _td_headers ${_td_listed_headers})
list(APPEND _td_headers sys/mount.h)   # checked without a [list] in configure.ac
list(REMOVE_DUPLICATES _td_headers)
foreach(header IN LISTS _td_headers)
  _td_have_name("${header}" have)
  # configure.ac gives some headers their own includes instead of the defaults
  if(header MATCHES "^(winbase\\.h|winioctl\\.h|w32api/winioctl\\.h)$")
    set(prelude "")
    if(TD_HAVE_WINDEF_H)
      string(APPEND prelude "#include <windef.h>\n")
    endif()
    if(header STREQUAL "winbase.h")
      string(APPEND prelude "#include <stdarg.h>\n")
    endif()
  elseif(header MATCHES "^ext2fs/")
    set(prelude "#include <sys/types.h>\n")
  elseif(header STREQUAL "sys/mount.h")
    set(prelude "")
    if(TD_HAVE_SYS_PARAM_H)
      set(prelude "#include <sys/param.h>\n")
    endif()
  else()
    set(prelude "${_td_default_includes}")
  endif()
  _td_check_compiles("${prelude}#include <${header}>\nint main(void){return 0;}" TD_${have})
  if(TD_${have})
    _td_define(${have} 1)
  endif()
endforeach()

# ---- libraries (configure.ac's AC_CHECK_LIB blocks) ----------------------------------
set(TD_LIBRARIES "")
macro(_td_library var lib func header_ok)
  find_library(TD_${var}_LIBRARY ${lib})
  set(TD_HAVE_LIB${var} FALSE)
  if(TD_${var}_LIBRARY AND ${header_ok})
    set(CMAKE_REQUIRED_LIBRARIES ${TD_${var}_LIBRARY} ${ARGN})
    check_function_exists(${func} TD_LINKS_${var})
    set(CMAKE_REQUIRED_LIBRARIES "")
    if(TD_LINKS_${var})
      set(TD_HAVE_LIB${var} TRUE)
      list(APPEND TD_LIBRARIES ${TD_${var}_LIBRARY})
    endif()
  endif()
endmacro()

_td_library(COMERR com_err com_err TRUE)
if(TD_HAVE_LIBCOMERR)
  _td_define(HAVE_LIBCOMM_ERR 1)   # sic: upstream's spelling
endif()
_td_library(EXT2FS ext2fs ext2fs_open TD_HAVE_EXT2FS_EXT2FS_H ${TD_COMERR_LIBRARY})
if(TD_HAVE_LIBEXT2FS)
  _td_define(HAVE_LIBEXT2FS 1)
endif()
_td_library(JPEG jpeg jpeg_std_error TD_HAVE_JPEGLIB_H)
if(TD_HAVE_LIBJPEG)
  _td_define(HAVE_LIBJPEG 1)
endif()
set(_td_ntfs3g_headers FALSE)
if(TD_HAVE_NTFS_3G_ATTRIB_H AND TD_HAVE_NTFS_3G_VOLUME_H)
  set(_td_ntfs3g_headers TRUE)
endif()
_td_library(NTFS3G ntfs-3g ntfs_device_mount _td_ntfs3g_headers)
if(TD_HAVE_LIBNTFS3G)
  _td_define(HAVE_LIBNTFS3G 1)
endif()
_td_library(UUID uuid uuid_generate TRUE)
if(TD_HAVE_LIBUUID)
  _td_define(HAVE_LIBUUID 1)
endif()
_td_library(Z z compress2 TD_HAVE_ZLIB_H)
if(TD_HAVE_LIBZ)
  _td_define(HAVE_LIBZ 1)
endif()
if(SALVOR_WITH_EWF)
  _td_library(EWF ewf libewf_check_file_signature TD_HAVE_LIBEWF_H)
  if(NOT TD_HAVE_LIBEWF)
    message(FATAL_ERROR "SALVOR_WITH_EWF is on but libewf wasn't found "
                        "(or turn it off: -DSALVOR_WITH_EWF=OFF)")
  endif()
  _td_define(HAVE_LIBEWF 1)
  # configure.ac's checks of which libewf API this is (ewf.c picks its calls by them)
  _td_check_compiles("#include <libewf.h>\nint main(void){ libewf_get_bytes_per_sector(NULL,NULL); return 0; }"
                     TD_EWF_BPS_TWO_ARGS)
  if(TD_EWF_BPS_TWO_ARGS)
    _td_define(LIBEWF_GET_BYTES_PER_SECTOR_HAVE_TWO_ARGUMENTS 1)
  endif()
  _td_check_compiles("#include <libewf.h>\nint main(void){ libewf_get_media_size(NULL,NULL); return 0; }"
                     TD_EWF_SIZE_TWO_ARGS)
  if(TD_EWF_SIZE_TWO_ARGS)
    _td_define(LIBEWF_GET_MEDIA_SIZE_HAVE_TWO_ARGUMENTS 1)
  endif()
  _td_check_compiles("#include <libewf.h>\nint main(void){ if(sizeof(libewf_handle_t)) return 0; return 1; }"
                     TD_EWF_HANDLE_T)
  if(TD_EWF_HANDLE_T)
    _td_define(HAVE_LIBEWF_HANDLE_T 1)
  endif()
  # Newer libewf (libewf3, openSUSE's) has only these, not libewf_handle_read_random and
  # write_random (the fork's configure.ac checks them the same way: AC_CHECK_DECL).
  _td_check_compiles("#include <libewf.h>\nint main(void){ (void)libewf_handle_read_buffer_at_offset; return 0; }"
                     TD_EWF_READ_AT_OFFSET)
  if(TD_EWF_READ_AT_OFFSET)
    _td_define(HAVE_LIBEWF_HANDLE_READ_BUFFER_AT_OFFSET 1)
  endif()
  _td_check_compiles("#include <libewf.h>\nint main(void){ (void)libewf_handle_write_buffer_at_offset; return 0; }"
                     TD_EWF_WRITE_AT_OFFSET)
  if(TD_EWF_WRITE_AT_OFFSET)
    _td_define(HAVE_LIBEWF_HANDLE_WRITE_BUFFER_AT_OFFSET 1)
  endif()
endif()

# ---- functions -----------------------------------------------------------------------
# configure.ac checks most functions without extra libraries; a few inside a
# library's block, with that library.
_td_ac_items(AC_CHECK_FUNCS _td_functions)
list(APPEND _td_functions pread)   # checked without a [list] in configure.ac
foreach(func IN LISTS _td_functions)
  set(CMAKE_REQUIRED_LIBRARIES "")
  if(func MATCHES "^ext2fs_" AND TD_HAVE_LIBEXT2FS)
    set(CMAKE_REQUIRED_LIBRARIES ${TD_EXT2FS_LIBRARY} ${TD_COMERR_LIBRARY})
  elseif(func MATCHES "^uuid_" AND TD_HAVE_LIBUUID)
    set(CMAKE_REQUIRED_LIBRARIES ${TD_UUID_LIBRARY})
  endif()
  _td_have_name("${func}" have)
  check_function_exists(${func} TD_${have})
  if(TD_${have})
    _td_define(${have} 1)
  endif()
endforeach()
set(CMAKE_REQUIRED_LIBRARIES "")

# ---- iconv (AM_ICONV) ----------------------------------------------------------------
set(_td_iconv_test "#include <stdlib.h>\n#include <iconv.h>\nint main(void){iconv_t cd=iconv_open(\"\",\"\");iconv(cd,NULL,NULL,NULL,NULL);iconv_close(cd);return 0;}")
_td_check_links("${_td_iconv_test}" TD_ICONV_IN_LIBC)
set(_td_have_iconv ${TD_ICONV_IN_LIBC})
if(NOT TD_ICONV_IN_LIBC)
  find_library(TD_ICONV_LIBRARY iconv)
  if(TD_ICONV_LIBRARY)
    set(CMAKE_REQUIRED_LIBRARIES ${TD_ICONV_LIBRARY})
    _td_check_links("${_td_iconv_test}" TD_ICONV_IN_LIBICONV)
    set(CMAKE_REQUIRED_LIBRARIES "")
    if(TD_ICONV_IN_LIBICONV)
      set(_td_have_iconv TRUE)
      list(APPEND TD_LIBRARIES ${TD_ICONV_LIBRARY})
    endif()
  endif()
endif()
if(_td_have_iconv)
  _td_define(HAVE_ICONV 1)
  _td_check_compiles("#include <stdlib.h>\n#include <iconv.h>\nextern size_t iconv(iconv_t cd, char **inbuf, size_t *inbytesleft, char **outbuf, size_t *outbytesleft);\nint main(void){return 0;}" TD_ICONV_NO_CONST)
  if(TD_ICONV_NO_CONST)
    _td_define(ICONV_CONST "")
  else()
    _td_define(ICONV_CONST const)
  endif()
endif()

# ---- types (AC_CHECK_TYPE: always defined, 1 or 0) ------------------------------------
foreach(type off64_t paddr_t)
  string(TOUPPER "HAVE_${type}" have)
  _td_check_compiles("${_td_default_includes}int main(void){if(sizeof(${type}))return 0;return 0;}" TD_${have})
  if(TD_${have})
    _td_define(${have} 1)
  else()
    _td_define(${have} 0)
  endif()
endforeach()

# ---- struct members (AC_CHECK_MEMBERS, AC_STRUCT_ST_BLOCKS) ---------------------------
# Default includes, like configure.ac. (struct tm.tm_gmtoff therefore fails there too:
# the defaults don't include <time.h>. Parity matters more than the right answer.)
foreach(member "struct stat|st_blksize" "struct stat|st_rdev" "struct stat|st_blocks" "struct tm|tm_gmtoff")
  string(REPLACE "|" ";" parts "${member}")
  list(GET parts 0 aggregate)
  list(GET parts 1 field)
  string(TOUPPER "HAVE_${aggregate}_${field}" have)
  string(REPLACE " " "_" have "${have}")
  _td_check_compiles("${_td_default_includes}int main(void){static ${aggregate} a;if(a.${field})return 0;return 0;}" TD_${have})
  if(TD_${have})
    _td_define(${have} 1)
  endif()
endforeach()
if(TD_HAVE_STRUCT_STAT_ST_BLOCKS)
  _td_define(HAVE_ST_BLOCKS 1)
endif()
if(TD_HAVE_LIBEXT2FS)
  foreach(field set_option read_blk64 write_blk64)
    string(TOUPPER "HAVE_STRUCT_STRUCT_IO_MANAGER_${field}" have)
    _td_check_compiles("#include <sys/types.h>\n#include <ext2fs/ext2_fs.h>\n#include <ext2fs/ext2fs.h>\nint main(void){static struct struct_io_manager a;if(a.${field})return 0;return 0;}" TD_${have})
    if(TD_${have})
      _td_define(${have} 1)
    endif()
  endforeach()
endif()

# ---- ntfs-3g API variants --------------------------------------------------------------
if(TD_HAVE_LIBNTFS3G)
  _td_check_compiles("#include <stdlib.h>\n#include <ntfs-3g/volume.h>\n#include <ntfs-3g/attrib.h>\nint main(void){ntfs_mbstoucs(NULL,NULL);return 0;}" TD_NTFS_MBSTOUCS_TWO_ARGS)
  if(TD_NTFS_MBSTOUCS_TWO_ARGS)
    _td_define(NTFS_MBSTOUCS_HAVE_TWO_ARGUMENTS 1)
  endif()
  foreach(variant "INT|int" "UL|unsigned long")
    string(REPLACE "|" ";" parts "${variant}")
    list(GET parts 0 suffix)
    list(GET parts 1 ctype)
    _td_check_compiles("#include <ntfs-3g/types.h>\n#include <ntfs-3g/device.h>\nstatic int io_ioctl(struct ntfs_device *dev, ${ctype} request, void *argp){(void)dev;(void)request;(void)argp;return -1;}\nstruct ntfs_device_operations ops = { .ioctl = &io_ioctl };\nint main(void){return 0;}" TD_NTFS_IOCTL_${suffix})
    if(TD_NTFS_IOCTL_${suffix})
      _td_define(NTFS_DEVICE_OPERATIONS_IOCTL_${suffix} 1)
    endif()
  endforeach()
endif()

cmake_pop_check_state()

# configure.ac always defines _FORTIFY_SOURCE 2; keep a value the build already set,
# and leave it out of unoptimised builds, where glibc only warns about it.
string(APPEND _td_defs [=[
#if defined(__GNUC__) && defined(__OPTIMIZE__) && !defined(_FORTIFY_SOURCE)
#define _FORTIFY_SOURCE 2
#endif
]=])

file(CONFIGURE OUTPUT "${TD_CONFIG_DIR}/config.h" @ONLY CONTENT [=[
/* config.h for the TestDisk/PhotoRec core, generated by Salvor's
   engine/cmake/TestDiskConfig.cmake. Do not edit. */
#ifndef SALVOR_TESTDISK_CONFIG_H
#define SALVOR_TESTDISK_CONFIG_H
@_td_defs@#endif
]=])

message(STATUS "TestDisk core ${TD_VERSION}: config.h with libraries: ${TD_LIBRARIES}")

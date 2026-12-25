cmake_minimum_required(VERSION 3.25)

# VERSION is the single source of the version number. It may carry a test suffix
# (0.1.0-test.1); project() only takes the X.Y.Z part.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" SALVOR_VERSION LIMIT_COUNT 1)
string(STRIP "${SALVOR_VERSION}" SALVOR_VERSION)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" SALVOR_VERSION_CORE "${SALVOR_VERSION}")
if(NOT SALVOR_VERSION_CORE)
  message(FATAL_ERROR "VERSION must start with X.Y.Z, found '${SALVOR_VERSION}'")
endif()

project(salvor
  VERSION ${SALVOR_VERSION_CORE}
  DESCRIPTION "Data recovery built on TestDisk and PhotoRec"
  HOMEPAGE_URL "https://github.com/JustinMarxGit/salvor"
  LANGUAGES C)

option(SALVOR_BUILD_ENGINE "Build salvor-engine (the TestDisk/PhotoRec core)" ON)
option(SALVOR_BUILD_APP "Build the salvor app (needs Qt 6.8 or newer)" ON)
# libewf is LGPL-3.0-or-later: it can be combined with TestDisk since the fork rewrote
# its four GPL-2.0-only headers (docs/testdisk-fork.md). On by default on Linux; off on
# Windows, where MSYS2 has no libewf package yet.
if(WIN32)
  set(_salvor_ewf_default OFF)
else()
  set(_salvor_ewf_default ON)
endif()
option(SALVOR_WITH_EWF "Read EnCase (.E01) images through libewf" ${_salvor_ewf_default})
# No ReiserFS file browsing: libreiserfs is unmaintained and ReiserFS left Linux in 6.13.
# Partition search and Deep scan still handle ReiserFS without it.
set(SALVOR_UPDATER "self" CACHE STRING
  "How this build updates: self (AppImage, Windows), packaged (distro packages), off")
set_property(CACHE SALVOR_UPDATER PROPERTY STRINGS self packaged off)
# For running the app from its build folder: it falls back to the engine built beside it.
# Off by default, so a package neither carries its build path nor runs whatever is at
# that path on someone else's computer. The dev and release presets turn it on.
option(SALVOR_ENGINE_FROM_BUILD "Let the app use the engine in its build folder (development)" OFF)

include(GNUInstallDirs)
enable_testing()

# The GUI only talks to an engine from its own build (docs/protocol.md, hello). The
# timestamp honours SOURCE_DATE_EPOCH, so distro builds stay reproducible.
set(SALVOR_BUILD_ID "${SALVOR_VERSION}")
# The commit: from git in a checkout; from SOURCE_COMMIT in a source tarball
# (tools/make_source_tarball.sh), which may be unpacked inside some other git checkout,
# such as a packaging repository, whose commit isn't Salvor's.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      OUTPUT_VARIABLE _salvor_sha OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE _salvor_git ERROR_QUIET)
    if(NOT _salvor_git EQUAL 0)
      unset(_salvor_sha)
    endif()
  endif()
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/SOURCE_COMMIT")
  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/SOURCE_COMMIT" _salvor_sha LIMIT_COUNT 1 REGEX "^[0-9a-f]+$")
  string(SUBSTRING "${_salvor_sha}" 0 12 _salvor_sha)
endif()
if(_salvor_sha)
  string(APPEND SALVOR_BUILD_ID "+${_salvor_sha}")
endif()
string(TIMESTAMP _salvor_stamp "%Y%m%d%H%M%S" UTC)
string(APPEND SALVOR_BUILD_ID ".${_salvor_stamp}")
message(STATUS "Salvor build ${SALVOR_BUILD_ID}")

# The engine is a helper the app starts, not a command for users' PATH. Windows and
# the AppImage keep it beside the app.
if(WIN32)
  set(SALVOR_ENGINE_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
else()
  set(SALVOR_ENGINE_INSTALL_DIR "${CMAKE_INSTALL_LIBEXECDIR}/salvor")
endif()

if(SALVOR_BUILD_ENGINE)
  add_subdirectory(engine)
endif()

if(SALVOR_BUILD_APP)
  enable_language(CXX)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  add_subdirectory(app)
endif()

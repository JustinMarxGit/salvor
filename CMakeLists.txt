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
# Off until the four GPL-2.0-only headers in TestDisk are rewritten: libewf is
# LGPL-3.0-or-later and can't be combined with them. See the plan's Licensing section.
option(SALVOR_WITH_EWF "Read EnCase (.E01) images through libewf" OFF)
# No ReiserFS file browsing: libreiserfs is unmaintained and ReiserFS left Linux in 6.13.
# Partition search and Deep scan still handle ReiserFS without it.
set(SALVOR_UPDATER "self" CACHE STRING
  "How this build updates: self (AppImage, Windows), packaged (distro packages), off")
set_property(CACHE SALVOR_UPDATER PROPERTY STRINGS self packaged off)

include(GNUInstallDirs)
enable_testing()

if(SALVOR_BUILD_ENGINE)
  add_subdirectory(engine)
endif()

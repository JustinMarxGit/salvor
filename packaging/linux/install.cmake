# SPDX-License-Identifier: GPL-3.0-or-later
# What a Linux install adds beside the programs: the desktop file and icons, the
# AppStream entry for software centres, the man page and the polkit policy for the
# admin prompt. Included from app/CMakeLists.txt; tools/check_install.py checks the result.

set(_linux "${PROJECT_SOURCE_DIR}/packaging/linux")
set(SALVOR_APP_ID "io.github.justinmarxgit.salvor")

# The engine as this install places it: the policy and the man page name it, and pkexec
# matches the policy only if the app asks for exactly this path.
cmake_path(ABSOLUTE_PATH SALVOR_ENGINE_INSTALL_DIR BASE_DIRECTORY "${CMAKE_INSTALL_PREFIX}" NORMALIZE
  OUTPUT_VARIABLE _engine_dir)
cmake_path(APPEND _engine_dir "salvor-engine" OUTPUT_VARIABLE SALVOR_ENGINE_FULL_PATH)

# AppStream's releases, newest first, from CHANGELOG.md's "## 1.2.3 (2026-01-31)" lines.
# A test build (1.2.3-test.4) is a development release, and AppStream writes it
# 1.2.3~test.4 so that it sorts before 1.2.3.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/CHANGELOG.md")
file(STRINGS "${PROJECT_SOURCE_DIR}/CHANGELOG.md" _changelog_versions REGEX "^## [0-9]")
set(SALVOR_APPSTREAM_RELEASES "")
foreach(_line IN LISTS _changelog_versions)
  if(NOT _line MATCHES "^## ([0-9]+\\.[0-9]+\\.[0-9]+)(-test\\.([0-9]+))? \\(([0-9]+-[0-9]+-[0-9]+)\\)$")
    message(FATAL_ERROR "CHANGELOG.md: expected \"## 1.2.3 (YYYY-MM-DD)\" or \"## 1.2.3-test.4 (YYYY-MM-DD)\", not \"${_line}\"")
  endif()
  set(_date "${CMAKE_MATCH_4}")
  if(CMAKE_MATCH_2)
    set(_version "${CMAKE_MATCH_1}~test.${CMAKE_MATCH_3}")
    set(_tag "v${CMAKE_MATCH_1}-test.${CMAKE_MATCH_3}")
    set(_type "development")
  else()
    set(_version "${CMAKE_MATCH_1}")
    set(_tag "v${CMAKE_MATCH_1}")
    set(_type "stable")
  endif()
  string(APPEND SALVOR_APPSTREAM_RELEASES
    "    <release version=\"${_version}\" date=\"${_date}\" type=\"${_type}\">\n"
    "      <url type=\"details\">https://github.com/JustinMarxGit/salvor/releases/tag/${_tag}</url>\n"
    "    </release>\n")
endforeach()

# SOURCE_DATE_EPOCH, when set, keeps the man page's date the same on every build.
string(TIMESTAMP SALVOR_MAN_DATE "%Y-%m-%d" UTC)

set(_generated "${CMAKE_CURRENT_BINARY_DIR}/linux")
configure_file("${_linux}/${SALVOR_APP_ID}.metainfo.xml.in" "${_generated}/${SALVOR_APP_ID}.metainfo.xml" @ONLY)
configure_file("${_linux}/${SALVOR_APP_ID}.policy.in" "${_generated}/${SALVOR_APP_ID}.policy" @ONLY)
configure_file("${_linux}/salvor.1.in" "${_generated}/salvor.1" @ONLY)

install(FILES "${_linux}/salvor.desktop" DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
foreach(_size 16 24 32 48 64 128 256 512)
  install(FILES "${PROJECT_SOURCE_DIR}/app/resources/icons/salvor-${_size}.png"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps" RENAME salvor.png)
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/app/resources/icons/salvor.svg"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
install(FILES "${_generated}/${SALVOR_APP_ID}.metainfo.xml" DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo")
install(FILES "${_generated}/salvor.1" DESTINATION "${CMAKE_INSTALL_MANDIR}/man1")
install(FILES "${_generated}/${SALVOR_APP_ID}.policy" DESTINATION "${CMAKE_INSTALL_DATADIR}/polkit-1/actions")

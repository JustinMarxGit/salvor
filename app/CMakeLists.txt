# SPDX-License-Identifier: GPL-3.0-or-later
# salvor: the window. Qt 6 + QML; talks to salvor-engine over JSON Lines.
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Test LinguistTools)
# The languages Salvor is translated into, besides English (docs/translating.md): each
# has its file, i18n/salvor_<code>.ts. English has i18n/salvor_en.ts, which holds only
# the English forms of the words that change with a number ("1 file", "2 files").
set(SALVOR_LANGUAGES "")
qt_standard_project_setup(REQUIRES 6.8 I18N_SOURCE_LANGUAGE en I18N_TRANSLATED_LANGUAGES ${SALVOR_LANGUAGES})

# libsodium checks the signatures on update feeds (src/updater/Minisign.cpp).
find_path(SODIUM_INCLUDE_DIR sodium.h)
find_library(SODIUM_LIBRARY NAMES sodium libsodium)
if(NOT SODIUM_INCLUDE_DIR OR NOT SODIUM_LIBRARY)
  message(FATAL_ERROR "The app needs libsodium, which checks update signatures: libsodium (Arch), "
    "libsodium-dev (Debian, Ubuntu) or mingw-w64-ucrt-x86_64-libsodium (MSYS2).")
endif()
add_library(salvor_sodium UNKNOWN IMPORTED)
set_target_properties(salvor_sodium PROPERTIES
  IMPORTED_LOCATION "${SODIUM_LIBRARY}"
  INTERFACE_INCLUDE_DIRECTORIES "${SODIUM_INCLUDE_DIR}")

# The parts of the updater that decide what to trust, kept apart so tests can use them.
add_library(salvor_updater_core STATIC
  src/updater/Minisign.cpp src/updater/Minisign.h
  src/updater/UpdateFeed.cpp src/updater/UpdateFeed.h
  src/updater/Version.cpp src/updater/Version.h
)
target_include_directories(salvor_updater_core PUBLIC src/updater)
target_link_libraries(salvor_updater_core PUBLIC Qt6::Core salvor_sodium)

# Where updates come from (docs/updates.md). A fork that publishes its own releases
# sets these and lists its own keys.
set(SALVOR_UPDATE_FEED_URL "https://github.com/JustinMarxGit/salvor/releases/download/feeds/{channel}.json"
  CACHE STRING "The signed update feeds; {channel} becomes stable or test")
set(SALVOR_RELEASES_URL "https://github.com/JustinMarxGit/salvor/releases/download/"
  CACHE STRING "Every update download must be <this>v<version>/<file>")
set(SALVOR_UPDATE_KEYS "${PROJECT_SOURCE_DIR}/packaging/update-keys.txt"
  CACHE FILEPATH "The minisign public keys that sign the update feeds")
if(NOT SALVOR_UPDATER MATCHES "^(self|packaged|off)$")
  message(FATAL_ERROR "SALVOR_UPDATER must be self, packaged or off, not '${SALVOR_UPDATER}'")
endif()
# The keys are compiled in: nothing at run time (a file, the environment) can add one.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SALVOR_UPDATE_KEYS}")
file(STRINGS "${SALVOR_UPDATE_KEYS}" _update_keys REGEX "^RW[A-Za-z0-9+/]+=*$")
set(SALVOR_UPDATE_KEY_LINES "")
foreach(_key IN LISTS _update_keys)
  string(APPEND SALVOR_UPDATE_KEY_LINES "    \"${_key}\",\n")
endforeach()
file(RELATIVE_PATH SALVOR_UPDATE_KEYS_FILE "${PROJECT_SOURCE_DIR}" "${SALVOR_UPDATE_KEYS}")
configure_file(src/updater/UpdateKeys.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/UpdateKeys.h" @ONLY)
list(LENGTH _update_keys _update_key_count)
message(STATUS "Updater: ${SALVOR_UPDATER}, ${_update_key_count} key(s) from ${SALVOR_UPDATE_KEYS_FILE}")

qt_add_executable(salvor WIN32
  src/main.cpp
  src/AppLog.cpp src/AppLog.h
  src/AppSettings.cpp src/AppSettings.h
  src/ButtonKeys.cpp src/ButtonKeys.h
  src/Desktop.cpp src/Desktop.h
  src/EngineClient.cpp src/EngineClient.h
  src/ToolLog.cpp src/ToolLog.h
  src/EngineConnection.cpp src/EngineConnection.h
  src/FileBrowserModel.cpp src/FileBrowserModel.h
  src/FormatCatalog.cpp src/FormatCatalog.h
  src/FoundFilesModel.cpp src/FoundFilesModel.h
  src/Identifier.cpp src/Identifier.h
  src/SearchFolders.cpp src/SearchFolders.h
  src/Languages.cpp src/Languages.h
  src/Licences.cpp src/Licences.h
  src/UserGuide.cpp src/UserGuide.h
  src/SearchIndex.cpp src/SearchIndex.h
  src/updater/SameDrive.cpp src/updater/SameDrive.h
  src/updater/UpdateHealth.cpp src/updater/UpdateHealth.h
  src/updater/Updater.cpp src/updater/Updater.h
  src/updater/UpdaterBuild.cpp
)
if(WIN32)
  # windres looks for the icon from the build folder, so the script gets its full path.
  set(SALVOR_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/salvor.ico")
  configure_file(salvor.rc.in "${CMAKE_CURRENT_BINARY_DIR}/salvor.rc" @ONLY)
  target_sources(salvor PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/salvor.rc" src/WindowsShell.cpp src/WindowsShell.h)
  target_link_libraries(salvor PRIVATE shell32 ole32)

  # The launcher a Windows copy starts from (docs/updates.md). Packaging names it
  # salvor.exe, above the app-<version> folders. Plain C and static, so it needs no DLLs.
  add_executable(salvor-launcher WIN32 launcher/launcher.c "${CMAKE_CURRENT_BINARY_DIR}/salvor.rc")
  target_compile_definitions(salvor-launcher PRIVATE UNICODE _UNICODE)
  target_link_libraries(salvor-launcher PRIVATE advapi32 user32)
  target_link_options(salvor-launcher PRIVATE -static)
endif()

set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(salvor
  URI Salvor
  VERSION 1.0
  QML_FILES
    qml/Main.qml
    qml/Theme.qml
    qml/components/Callout.qml
    qml/components/Disclosure.qml
    qml/components/DriveStrip.qml
    qml/components/Glyph.qml
    qml/components/HandCursor.qml
    qml/components/HelpMenu.qml
    qml/components/Led.qml
    qml/components/Logo.qml
    qml/components/PartitionMap.qml
    qml/components/SButton.qml
    qml/components/SCheck.qml
    qml/components/SChoice.qml
    qml/components/SSelect.qml
    qml/components/SectionLabel.qml
    qml/components/SField.qml
    qml/components/SourceRow.qml
    qml/components/SourcesPanel.qml
    qml/components/StatusBar.qml
    qml/components/Tag.qml
    qml/components/Toast.qml
    qml/components/TopBar.qml
    qml/components/UpdateBanner.qml
    qml/dialogs/ActivityDrawer.qml
    qml/dialogs/AddPartitionDialog.qml
    qml/dialogs/CommandLineDialog.qml
    qml/dialogs/FixVideoDialog.qml
    qml/dialogs/fixvideo.mjs
    qml/dialogs/IdentifyDialog.qml
    qml/dialogs/LicencesDialog.qml
    qml/dialogs/LoadBackupDialog.qml
    qml/dialogs/PartitionTypeDialog.qml
    qml/dialogs/PartitionTypeList.qml
    qml/dialogs/ReviewChangesDialog.qml
    qml/dialogs/UndoWriteDialog.qml
    qml/dialogs/TableTypeDialog.qml
    qml/dialogs/TreatAsDialog.qml
    qml/dialogs/SettingsDialog.qml
    qml/dialogs/UserGuideDialog.qml
    qml/found/FoundFileRow.qml
    qml/found/FoundFilesView.qml
    qml/found/SaveFoundDialog.qml
    qml/guide/guide.mjs
    qml/guide/GuideChoice.qml
    qml/guide/GuideCounts.qml
    qml/guide/GuideDriveStep.qml
    qml/guide/GuideHeading.qml
    qml/guide/GuideKindsStep.qml
    qml/guide/GuideNote.qml
    qml/guide/GuidePage.qml
    qml/guide/GuideResultsStep.qml
    qml/guide/GuideSearchStep.qml
    qml/guide/GuideSituationStep.qml
    qml/guide/GuideState.qml
    qml/pages/ComingTab.qml
    qml/pages/DeepScanTab.qml
    qml/pages/DeepScanMap.qml
    qml/pages/DeepScanSignatures.qml
    qml/pages/DeepScanTypes.qml
    qml/pages/DiskToolsTab.qml
    qml/pages/FilesTab.qml
    qml/pages/photorec.mjs
    qml/pages/OverviewTab.qml
    qml/pages/RebuildSettings.qml
    qml/pages/partitions.mjs
    qml/pages/PartitionsTab.qml
    qml/pages/PickSourcePage.qml
    qml/pages/repair.mjs
    qml/pages/RepairTab.qml
    qml/pages/image.mjs
    qml/pages/disktools.mjs
    qml/pages/CreateImageTab.qml
    qml/pages/SourcePage.qml
  RESOURCES
    resources/fonts/IBMPlexSans-Regular.ttf
    resources/fonts/IBMPlexSans-Medium.ttf
    resources/fonts/IBMPlexSans-SemiBold.ttf
    resources/fonts/IBMPlexMono-Regular.ttf
    resources/fonts/IBMPlexMono-Medium.ttf
    resources/fonts/IBMPlexMono-SemiBold.ttf
    resources/icons/salvor-256.png
    resources/format-categories.json
    resources/search-index.json
)

# Translations, built into the program under :/i18n (src/Languages.cpp). lupdate
# (cmake --build <dir> --target update_translations) brings the .ts files up to date
# with the words in the code; tools/check_i18n.py, run by ctest, says when it's needed.
qt_add_translations(salvor
  SOURCE_TARGETS salvor
  TS_FILE_DIR i18n
  TS_FILE_BASE salvor
  LUPDATE_OPTIONS -locations none)

# The user guide (docs/guide), one source for GitHub and Help → User guide, built in
# under :/guide (src/UserGuide.cpp).
set(SALVOR_GUIDE_PAGES README.md guided-recovery.md overview.md partitions.md files.md
  deep-scan.md repair.md create-image.md disk-tools.md fix-a-video.md settings.md)
list(TRANSFORM SALVOR_GUIDE_PAGES PREPEND "${PROJECT_SOURCE_DIR}/docs/guide/")
qt_add_resources(salvor user_guide
  PREFIX /guide
  BASE "${PROJECT_SOURCE_DIR}/docs/guide"
  FILES ${SALVOR_GUIDE_PAGES})

# Settings → About → Licences: what's built into every copy (src/Licences.cpp).
set_source_files_properties("${PROJECT_SOURCE_DIR}/LICENSE" PROPERTIES QT_RESOURCE_ALIAS GPL-3.0.txt)
set_source_files_properties("${PROJECT_SOURCE_DIR}/LICENSES/GPL-2.0-or-later.txt" PROPERTIES QT_RESOURCE_ALIAS GPL-2.0.txt)
set_source_files_properties("${PROJECT_SOURCE_DIR}/third_party/cjson/LICENSE" PROPERTIES QT_RESOURCE_ALIAS cJSON.txt)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/OFL.txt" PROPERTIES QT_RESOURCE_ALIAS IBM-Plex.txt)
set(SALVOR_LICENCES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/LICENSES/GPL-2.0-or-later.txt"
  "${PROJECT_SOURCE_DIR}/third_party/cjson/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/OFL.txt")
qt_add_resources(salvor licences PREFIX /licences FILES ${SALVOR_LICENCES})

# The generated QML type registrations include the headers by name.
target_include_directories(salvor PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(salvor PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2
  salvor_updater_core)

# Where the installed app finds the engine, relative to its own folder.
if(WIN32)
  set(_engine_rel ".")
else()
  file(RELATIVE_PATH _engine_rel "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBEXECDIR}/salvor")
endif()
target_compile_definitions(salvor PRIVATE
  "SALVOR_VERSION=\"${SALVOR_VERSION}\""
  "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\""
  "SALVOR_ENGINE_RELATIVE_DIR=\"${_engine_rel}\"")
string(TOUPPER "SALVOR_UPDATER_${SALVOR_UPDATER}" _updater_kind)
set(_updater_defines
  "SALVOR_UPDATE_FEED_URL=\"${SALVOR_UPDATE_FEED_URL}\""
  "SALVOR_RELEASES_URL=\"${SALVOR_RELEASES_URL}\""
  "${_updater_kind}")
target_compile_definitions(salvor PRIVATE ${_updater_defines})
if(TARGET salvor-engine)
  add_dependencies(salvor salvor-engine)
  if(SALVOR_ENGINE_FROM_BUILD)
    # Run from the build folder during development.
    target_compile_definitions(salvor PRIVATE "SALVOR_ENGINE_BUILD_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  endif()
endif()

install(TARGETS salvor
  BUNDLE DESTINATION .
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(UNIX AND NOT APPLE)
  include("${PROJECT_SOURCE_DIR}/packaging/linux/install.cmake")
endif()

# The updater's tests make up their own setup (keys, feed, install) and pass it in.
qt_add_executable(tst_updater
  "${PROJECT_SOURCE_DIR}/tests/app/tst_updater.cpp"
  src/AppLog.cpp src/AppSettings.cpp
  src/updater/SameDrive.cpp src/updater/UpdateHealth.cpp src/updater/Updater.cpp src/updater/UpdaterBuild.cpp
)
target_include_directories(tst_updater PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_definitions(tst_updater PRIVATE ${_updater_defines} "SALVOR_VERSION=\"${SALVOR_VERSION}\"")
target_link_libraries(tst_updater PRIVATE salvor_updater_core Qt6::Network Qt6::Qml Qt6::Test)
if(WIN32)
  target_link_libraries(tst_updater PRIVATE shell32)
  # The launcher test starts the launcher in front of copies of the test program.
  target_compile_definitions(tst_updater PRIVATE "SALVOR_LAUNCHER_PATH=\"$<TARGET_FILE:salvor-launcher>\"")
  add_dependencies(tst_updater salvor-launcher)
endif()
add_test(NAME app-updater COMMAND tst_updater)

# Settings come back after a restart.
qt_add_executable(tst_settings "${PROJECT_SOURCE_DIR}/tests/app/tst_settings.cpp" src/AppLog.cpp src/AppSettings.cpp)
target_include_directories(tst_settings PRIVATE src)
target_link_libraries(tst_settings PRIVATE Qt6::Qml Qt6::Test)
add_test(NAME app-settings COMMAND tst_settings)

# The user guide: every page is there, in the part of Markdown its window shows, and
# every link leads to a page.
qt_add_executable(tst_userguide "${PROJECT_SOURCE_DIR}/tests/app/tst_userguide.cpp" src/UserGuide.cpp src/UserGuide.h)
target_include_directories(tst_userguide PRIVATE src)
target_link_libraries(tst_userguide PRIVATE Qt6::Qml Qt6::Test)
qt_add_resources(tst_userguide tst_user_guide
  PREFIX /guide
  BASE "${PROJECT_SOURCE_DIR}/docs/guide"
  FILES ${SALVOR_GUIDE_PAGES})
target_compile_definitions(tst_userguide PRIVATE "SALVOR_GUIDE_DIR=\"${PROJECT_SOURCE_DIR}/docs/guide\"")
add_test(NAME app-userguide COMMAND tst_userguide)

# The licences: those built in, and a bundle's as tools/collect_licences.py writes them.
qt_add_executable(tst_licences "${PROJECT_SOURCE_DIR}/tests/app/tst_licences.cpp" src/Licences.cpp src/Licences.h)
target_include_directories(tst_licences PRIVATE src)
target_link_libraries(tst_licences PRIVATE Qt6::Qml Qt6::Test)
qt_add_resources(tst_licences tst_licence_texts PREFIX /licences FILES ${SALVOR_LICENCES})
add_test(NAME app-licences COMMAND tst_licences)

# testdisk.log: Create, Append and No log, and debug lines only with debug detail.
qt_add_executable(tst_toollog "${PROJECT_SOURCE_DIR}/tests/app/tst_toollog.cpp" src/ToolLog.cpp src/ToolLog.h)
target_include_directories(tst_toollog PRIVATE src)
target_link_libraries(tst_toollog PRIVATE Qt6::Core Qt6::Test)
add_test(NAME app-toollog COMMAND tst_toollog)

# Enter presses the focused button, as Space does.
# Translations: which one is used, and English's plural file under a translation that
# hasn't caught up (tests/app/i18n/salvor_de.ts, only for this test).
qt_add_executable(tst_languages "${PROJECT_SOURCE_DIR}/tests/app/tst_languages.cpp" src/Languages.cpp src/Languages.h)
target_include_directories(tst_languages PRIVATE src)
target_link_libraries(tst_languages PRIVATE Qt6::Qml Qt6::Test)
# lrelease is run directly: qt_add_lrelease's QM_OUTPUT_DIRECTORY needs Qt 6.9, and the
# English file's own output location belongs to the app's translations.
set(SALVOR_TEST_QM_DIR "${CMAKE_CURRENT_BINARY_DIR}/test-i18n")
add_custom_command(
  OUTPUT "${SALVOR_TEST_QM_DIR}/salvor_en.qm" "${SALVOR_TEST_QM_DIR}/salvor_de.qm"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${SALVOR_TEST_QM_DIR}"
  COMMAND Qt6::lrelease -silent "${CMAKE_CURRENT_SOURCE_DIR}/i18n/salvor_en.ts"
          -qm "${SALVOR_TEST_QM_DIR}/salvor_en.qm"
  COMMAND Qt6::lrelease -silent "${PROJECT_SOURCE_DIR}/tests/app/i18n/salvor_de.ts"
          -qm "${SALVOR_TEST_QM_DIR}/salvor_de.qm"
  DEPENDS i18n/salvor_en.ts "${PROJECT_SOURCE_DIR}/tests/app/i18n/salvor_de.ts" Qt6::lrelease
  VERBATIM)
add_custom_target(tst_languages_qm
  DEPENDS "${SALVOR_TEST_QM_DIR}/salvor_en.qm" "${SALVOR_TEST_QM_DIR}/salvor_de.qm")
add_dependencies(tst_languages tst_languages_qm)
target_compile_definitions(tst_languages PRIVATE "SALVOR_TEST_QM_DIR=\"${SALVOR_TEST_QM_DIR}\"")
add_test(NAME app-languages COMMAND tst_languages)
set_tests_properties(app-languages PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Translations: no plural made by hand, and English's plural file matches the code
# (tools/check_i18n.py).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME i18n COMMAND Python3::Interpreter -I "${PROJECT_SOURCE_DIR}/tools/check_i18n.py"
    --lupdate "$<TARGET_FILE:Qt6::lupdate>")
endif()

qt_add_executable(tst_buttonkeys "${PROJECT_SOURCE_DIR}/tests/app/tst_buttonkeys.cpp" src/ButtonKeys.cpp src/ButtonKeys.h)
target_include_directories(tst_buttonkeys PRIVATE src)
target_link_libraries(tst_buttonkeys PRIVATE Qt6::Quick Qt6::Qml Qt6::Test)
add_test(NAME app-buttonkeys COMMAND tst_buttonkeys)
set_tests_properties(app-buttonkeys PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# File types by category: every format the engine lists finds its categories.
qt_add_executable(tst_formats "${PROJECT_SOURCE_DIR}/tests/app/tst_formats.cpp" src/FormatCatalog.cpp src/FormatCatalog.h)
target_include_directories(tst_formats PRIVATE src)
target_compile_definitions(tst_formats PRIVATE
  "SALVOR_FORMAT_CATALOG=\"${CMAKE_CURRENT_SOURCE_DIR}/resources/format-categories.json\"")
if(TARGET salvor-engine)
  target_compile_definitions(tst_formats PRIVATE "SALVOR_ENGINE_PATH=\"$<TARGET_FILE:salvor-engine>\"")
endif()
target_link_libraries(tst_formats PRIVATE Qt6::Core Qt6::Test)
add_test(NAME app-formats COMMAND tst_formats)

# The guided recovery's choices (qml/guide/guide.mjs), run in Qt's JavaScript engine.
qt_add_executable(tst_guide "${PROJECT_SOURCE_DIR}/tests/app/tst_guide.cpp" src/FormatCatalog.cpp src/FormatCatalog.h)
target_include_directories(tst_guide PRIVATE src)
target_compile_definitions(tst_guide PRIVATE
  "SALVOR_GUIDE_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/guide/guide.mjs\""
  "SALVOR_FORMAT_CATALOG=\"${CMAKE_CURRENT_SOURCE_DIR}/resources/format-categories.json\"")
if(TARGET salvor-engine)
  target_compile_definitions(tst_guide PRIVATE "SALVOR_ENGINE_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  add_dependencies(tst_guide salvor-engine)
endif()
target_link_libraries(tst_guide PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-guide COMMAND tst_guide)

# photorec.cfg and photorec.sig as the Deep scan tab reads them (qml/pages/photorec.mjs).
qt_add_executable(tst_photorecfiles "${PROJECT_SOURCE_DIR}/tests/app/tst_photorecfiles.cpp")
target_compile_definitions(tst_photorecfiles PRIVATE
  "SALVOR_PHOTOREC_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/pages/photorec.mjs\"")
if(TARGET salvor-engine)
  target_compile_definitions(tst_photorecfiles PRIVATE "SALVOR_ENGINE_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  add_dependencies(tst_photorecfiles salvor-engine)
endif()
target_link_libraries(tst_photorecfiles PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-photorecfiles COMMAND tst_photorecfiles)

# The Partitions tab's rules (qml/pages/partitions.mjs).
qt_add_executable(tst_partitionlist "${PROJECT_SOURCE_DIR}/tests/app/tst_partitionlist.cpp")
target_compile_definitions(tst_partitionlist PRIVATE
  "SALVOR_PARTITIONS_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/pages/partitions.mjs\"")
target_link_libraries(tst_partitionlist PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-partitionlist COMMAND tst_partitionlist)

# The Repair tab's rules (qml/pages/repair.mjs, which uses partitions.mjs).
qt_add_executable(tst_repairrules "${PROJECT_SOURCE_DIR}/tests/app/tst_repairrules.cpp")
target_compile_definitions(tst_repairrules PRIVATE
  "SALVOR_REPAIR_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/pages/repair.mjs\"")
target_link_libraries(tst_repairrules PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-repairrules COMMAND tst_repairrules)
# Fix a video file's rules (qml/dialogs/fixvideo.mjs).
qt_add_executable(tst_fixvideo "${PROJECT_SOURCE_DIR}/tests/app/tst_fixvideo.cpp")
target_compile_definitions(tst_fixvideo PRIVATE
  "SALVOR_FIXVIDEO_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/dialogs/fixvideo.mjs\"")
target_link_libraries(tst_fixvideo PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-fixvideo COMMAND tst_fixvideo)
# The Create image tab's rules (qml/pages/image.mjs).
qt_add_executable(tst_imagerules "${PROJECT_SOURCE_DIR}/tests/app/tst_imagerules.cpp")
target_compile_definitions(tst_imagerules PRIVATE
  "SALVOR_IMAGE_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/pages/image.mjs\"")
target_link_libraries(tst_imagerules PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-imagerules COMMAND tst_imagerules)
# The Disk tools tab's rules (qml/pages/disktools.mjs).
qt_add_executable(tst_disktools "${PROJECT_SOURCE_DIR}/tests/app/tst_disktools.cpp")
target_compile_definitions(tst_disktools PRIVATE
  "SALVOR_DISKTOOLS_MODULE=\"${CMAKE_CURRENT_SOURCE_DIR}/qml/pages/disktools.mjs\"")
target_link_libraries(tst_disktools PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-disktools COMMAND tst_disktools)

# Where recovered files may go, and the folders the guide makes.
qt_add_executable(tst_desktop "${PROJECT_SOURCE_DIR}/tests/app/tst_desktop.cpp"
  src/AppLog.cpp src/AppSettings.cpp src/Desktop.cpp src/SearchFolders.cpp src/updater/SameDrive.cpp)
target_include_directories(tst_desktop PRIVATE src)
target_compile_definitions(tst_desktop PRIVATE "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\"")
target_link_libraries(tst_desktop PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Test)
add_test(NAME app-desktop COMMAND tst_desktop)

# The found-files list over a found.jsonl, and the search folders it lives in.
qt_add_executable(tst_found "${PROJECT_SOURCE_DIR}/tests/app/tst_found.cpp" src/FoundFilesModel.cpp src/FoundFilesModel.h)
target_include_directories(tst_found PRIVATE src)
target_link_libraries(tst_found PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-found COMMAND tst_found)

# The Files tab's list: sorting, ticks kept across folders, find, tick by pattern.
qt_add_executable(tst_filebrowser "${PROJECT_SOURCE_DIR}/tests/app/tst_filebrowser.cpp"
  src/FileBrowserModel.cpp src/FileBrowserModel.h)
target_include_directories(tst_filebrowser PRIVATE src)
target_link_libraries(tst_filebrowser PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
add_test(NAME app-filebrowser COMMAND tst_filebrowser)

qt_add_executable(tst_searches "${PROJECT_SOURCE_DIR}/tests/app/tst_searches.cpp"
  src/AppLog.cpp src/AppSettings.cpp src/Desktop.cpp src/SearchFolders.cpp src/updater/SameDrive.cpp)
target_include_directories(tst_searches PRIVATE src)
target_compile_definitions(tst_searches PRIVATE "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\"")
target_link_libraries(tst_searches PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Test)
add_test(NAME app-searches COMMAND tst_searches)

# The window loads with the Qt this was built with. Some QML loads on one Qt and not on
# another (Qt 6.8 refused a cycle between two guide types that 6.12 allowed), and the
# packages' start checks would otherwise be the first to see it. A new copy opens on the
# guided recovery; the run saves a screenshot and quits (0), or exits 1 if the window
# doesn't load. Its settings, log and cache (where searches are tidied) stay in the
# build folder.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/app-starts")
add_test(NAME app-starts COMMAND salvor)
set_tests_properties(app-starts PROPERTIES ENVIRONMENT
  "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1;SALVOR_SCREENSHOT=${CMAKE_CURRENT_BINARY_DIR}/app-starts/window.png;SALVOR_SCREENSHOT_DELAY=1500;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/app-starts/config;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/app-starts/data;XDG_CACHE_HOME=${CMAKE_CURRENT_BINARY_DIR}/app-starts/cache")
# Any QML warning while it starts fails it, such as a function that clashes with a
# property of its type ("Final member enter is overridden"), which Qt then ignores.
set_tests_properties(app-starts PROPERTIES FAIL_REGULAR_EXPRESSION "qrc:/|is overridden|[Bb]inding loop")
if(TARGET salvor-engine)
  # As the other tests do: builds without SALVOR_ENGINE_FROM_BUILD don't look here themselves.
  set_property(TEST app-starts APPEND PROPERTY ENVIRONMENT "SALVOR_ENGINE=$<TARGET_FILE:salvor-engine>")
endif()

# A deep scan through EngineClient and the real engine: jobs, their end, Stop.
if(TARGET salvor-engine)
  qt_add_executable(tst_jobs "${PROJECT_SOURCE_DIR}/tests/app/tst_jobs.cpp"
    src/AppLog.cpp src/AppSettings.cpp src/EngineClient.cpp src/EngineConnection.cpp src/FormatCatalog.cpp
    src/ToolLog.cpp)
  target_include_directories(tst_jobs PRIVATE src)
  target_compile_definitions(tst_jobs PRIVATE
    "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\""
    "SALVOR_ENGINE_RELATIVE_DIR=\".\""
    "SALVOR_ENGINE_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  target_link_libraries(tst_jobs PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Test)
  if(WIN32)
    target_link_libraries(tst_jobs PRIVATE shell32)
  endif()
  add_dependencies(tst_jobs salvor-engine)
  add_test(NAME app-jobs COMMAND tst_jobs)

  # Partition search, pending changes, write and undo through the real engine.
  qt_add_executable(tst_partitions "${PROJECT_SOURCE_DIR}/tests/app/tst_partitions.cpp"
    src/AppLog.cpp src/AppSettings.cpp src/EngineClient.cpp src/EngineConnection.cpp src/FormatCatalog.cpp
    src/ToolLog.cpp)
  target_include_directories(tst_partitions PRIVATE src)
  target_compile_definitions(tst_partitions PRIVATE
    "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\""
    "SALVOR_ENGINE_RELATIVE_DIR=\".\""
    "SALVOR_ENGINE_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  target_link_libraries(tst_partitions PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Test)
  if(WIN32)
    target_link_libraries(tst_partitions PRIVATE shell32)
  endif()
  add_dependencies(tst_partitions salvor-engine)
  add_test(NAME app-partitions COMMAND tst_partitions)

  # Identify files through Identifier and the real engine's fidentify.
  qt_add_executable(tst_identify "${PROJECT_SOURCE_DIR}/tests/app/tst_identify.cpp"
    src/AppLog.cpp src/AppSettings.cpp src/EngineClient.cpp src/EngineConnection.cpp src/FormatCatalog.cpp
    src/Identifier.cpp src/ToolLog.cpp)
  target_include_directories(tst_identify PRIVATE src)
  target_compile_definitions(tst_identify PRIVATE
    "SALVOR_BUILD_ID=\"${SALVOR_BUILD_ID}\""
    "SALVOR_ENGINE_RELATIVE_DIR=\".\""
    "SALVOR_ENGINE_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  target_link_libraries(tst_identify PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Test)
  if(WIN32)
    target_link_libraries(tst_identify PRIVATE shell32)
  endif()
  add_dependencies(tst_identify salvor-engine)
  add_test(NAME app-identify COMMAND tst_identify)
endif()

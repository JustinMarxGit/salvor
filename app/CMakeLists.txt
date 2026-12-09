# SPDX-License-Identifier: GPL-3.0-or-later
# salvor: the window. Qt 6 + QML; talks to salvor-engine over JSON Lines.
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2)
qt_standard_project_setup(REQUIRES 6.8)

qt_add_executable(salvor WIN32
  src/main.cpp
  src/AppLog.cpp src/AppLog.h
  src/AppSettings.cpp src/AppSettings.h
  src/Desktop.cpp src/Desktop.h
  src/EngineClient.cpp src/EngineClient.h
  src/EngineConnection.cpp src/EngineConnection.h
  src/SearchIndex.cpp src/SearchIndex.h
)
if(WIN32)
  # windres looks for the icon from the build folder, so the script gets its full path.
  set(SALVOR_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/salvor.ico")
  configure_file(salvor.rc.in "${CMAKE_CURRENT_BINARY_DIR}/salvor.rc" @ONLY)
  target_sources(salvor PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/salvor.rc")
endif()

set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(salvor
  URI Salvor
  VERSION 1.0
  QML_FILES
    qml/Main.qml
    qml/Theme.qml
    qml/components/Callout.qml
    qml/components/Glyph.qml
    qml/components/HelpMenu.qml
    qml/components/Led.qml
    qml/components/Logo.qml
    qml/components/PartitionMap.qml
    qml/components/SButton.qml
    qml/components/SCheck.qml
    qml/components/SChoice.qml
    qml/components/SectionLabel.qml
    qml/components/SourceRow.qml
    qml/components/SourcesPanel.qml
    qml/components/StatusBar.qml
    qml/components/Tag.qml
    qml/components/Toast.qml
    qml/components/TopBar.qml
    qml/dialogs/ActivityDrawer.qml
    qml/dialogs/SettingsDialog.qml
    qml/pages/ComingTab.qml
    qml/pages/OverviewTab.qml
    qml/pages/PickSourcePage.qml
    qml/pages/SourcePage.qml
    qml/pages/StartPage.qml
  RESOURCES
    resources/fonts/IBMPlexSans-Regular.ttf
    resources/fonts/IBMPlexSans-Medium.ttf
    resources/fonts/IBMPlexSans-SemiBold.ttf
    resources/fonts/IBMPlexMono-Regular.ttf
    resources/fonts/IBMPlexMono-Medium.ttf
    resources/fonts/IBMPlexMono-SemiBold.ttf
    resources/icons/salvor-256.png
    resources/search-index.json
)

# The generated QML type registrations include the headers by name.
target_include_directories(salvor PRIVATE src)
target_link_libraries(salvor PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2)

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
if(TARGET salvor-engine)
  # Run from the build folder during development.
  target_compile_definitions(salvor PRIVATE "SALVOR_ENGINE_BUILD_PATH=\"$<TARGET_FILE:salvor-engine>\"")
  add_dependencies(salvor salvor-engine)
endif()

install(TARGETS salvor
  BUNDLE DESTINATION .
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(UNIX AND NOT APPLE)
  install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/salvor.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
  foreach(_size 16 24 32 48 64 128 256 512)
    install(FILES "resources/icons/salvor-${_size}.png"
      DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps" RENAME salvor.png)
  endforeach()
  install(FILES resources/icons/salvor.svg
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
endif()

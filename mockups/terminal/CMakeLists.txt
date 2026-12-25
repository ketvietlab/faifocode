# FaifoTerm mock: the standalone terminal restyled with the Faifo Qt kit (ketvietlab/faifo-qt).
# It links the real terminal from ../../core (PTY, libvterm session, view and tab), so it runs a
# real shell. It is a standalone project and is not part of the Lite or Pro build.
cmake_minimum_required(VERSION 3.24)
project(faifocode_terminal_mock VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Svg)
qt_standard_project_setup(REQUIRES 6.8)

set(faifocode_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")

# Share the FetchContent cache of the Lite and Pro builds (core/cmake/Dependencies.cmake); its
# default under this project's source directory would land outside the ignored /.cache/.
if(NOT DEFINED FETCHCONTENT_BASE_DIR)
    set(FETCHCONTENT_BASE_DIR "${faifocode_root}/.cache/fetchcontent"
        CACHE PATH "Shared FaifoCode FetchContent cache")
endif()

# The shipped terminal and the theme it takes its colours from, as core builds them for Lite and
# Pro: the kit, libvterm and Porto Faifo come with core's own pins. EXCLUDE_FROM_ALL builds only the
# libraries the mock links, never the editor.
set(FAIFOCODE_CM_BUILD_APP OFF CACHE BOOL "" FORCE)
set(FAIFOCODE_CM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FAIFOCODE_CM_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
add_subdirectory("${faifocode_root}/core" core EXCLUDE_FROM_ALL)

# The panes of a tab are the app's own (core/src/terminal_app/panes); the rest of the app's window
# is what this mock replaces.
set(faifoterm_panes "${faifocode_root}/core/src/terminal_app/panes")
qt_add_executable(faifocode_terminal_mock MACOSX_BUNDLE
    src/main.cpp
    src/GroupMenu.cpp
    src/GroupMenu.h
    src/GroupsWindow.cpp
    src/GroupsWindow.h
    src/InspectorProcessList.cpp
    src/InspectorProcessList.h
    src/InspectorWindow.cpp
    src/InspectorWindow.h
    src/MockGroups.cpp
    src/MockGroups.h
    src/MockLocations.cpp
    src/MockLocations.h
    src/MockProfiles.cpp
    src/MockProfiles.h
    src/ProfileColors.cpp
    src/ProfileColors.h
    src/ProfileForm.cpp
    src/ProfileForm.h
    src/ProfileListView.cpp
    src/ProfileListView.h
    src/ProfilePreview.cpp
    src/ProfilePreview.h
    src/ProfilesWindow.cpp
    src/ProfilesWindow.h
    src/ResumeNotice.cpp
    src/ResumeNotice.h
    src/SaveGroupDialog.cpp
    src/SaveGroupDialog.h
    src/TerminalMockWindow.cpp
    src/TerminalMockWindow.h
    "${faifoterm_panes}/TerminalPaneArea.cpp"
    "${faifoterm_panes}/TerminalPaneArea.h"
    "${faifoterm_panes}/TerminalPaneTree.cpp"
    "${faifoterm_panes}/TerminalPaneTree.h"
)
set_target_properties(faifocode_terminal_mock PROPERTIES OUTPUT_NAME "FaifoTermMock")

# Porto Faifo Sans and Mono 1.3.0 (SIL OFL 1.1), the release archives core/cmake/BundledFonts.cmake
# fetches.
get_property(porto_faifo_sans_dir GLOBAL PROPERTY FAIFOCODE_CM_PORTO_FAIFO_SANS_DIR)
qt_add_resources(faifocode_terminal_mock terminal_mock_fonts
    PREFIX "/fonts"
    BASE "${porto_faifo_sans_dir}/TTF"
    FILES
        "${porto_faifo_sans_dir}/TTF/PortoFaifoSans-Regular.ttf"
        "${porto_faifo_sans_dir}/TTF/PortoFaifoSans-Medium.ttf"
)
get_property(porto_faifo_mono_dir GLOBAL PROPERTY FAIFOCODE_CM_PORTO_FAIFO_MONO_DIR)
qt_add_resources(faifocode_terminal_mock terminal_mock_mono
    PREFIX "/fonts"
    BASE "${porto_faifo_mono_dir}/TTF"
    FILES "${porto_faifo_mono_dir}/TTF/PortoFaifoMono-Regular.ttf"
)
# The app icon, drawn for FaifoTerm and Lampion OS: Copyright 2026 Két Việt, SIL OFL 1.1
# (licence alongside).
qt_add_resources(faifocode_terminal_mock terminal_mock_assets
    PREFIX "/"
    BASE assets
    FILES assets/faifoterm.svg
)
qt_add_resources(faifocode_terminal_mock terminal_mock_demo
    PREFIX "/"
    FILES demo/commands.sh demo/demo.sh demo/resumed.sh demo/server.sh demo/log.sh demo/links.sh
)

target_compile_definitions(faifocode_terminal_mock PRIVATE PROJECT_VERSION="${PROJECT_VERSION}")
target_link_libraries(faifocode_terminal_mock PRIVATE FaifoCodeCM::terminal_ui FaifoQt::Widgets Qt6::Svg)

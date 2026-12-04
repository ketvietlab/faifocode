# KetPlus Terminal mock: the standalone terminal restyled with the Két Qt kit (ketvietlab/ket-qt).
# It links the real terminal from ../../core (PTY, libvterm session, view and tab), so it runs a
# real shell. It is a standalone project and is not part of the Lite or Pro build.
cmake_minimum_required(VERSION 3.24)
project(ketplus_terminal_mock VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Svg)
qt_standard_project_setup(REQUIRES 6.8)

set(ketplus_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")

# Share the FetchContent cache of the Lite and Pro builds (core/cmake/Dependencies.cmake); its
# default under this project's source directory would land outside the ignored /.cache/.
if(NOT DEFINED FETCHCONTENT_BASE_DIR)
    set(FETCHCONTENT_BASE_DIR "${ketplus_root}/.cache/fetchcontent"
        CACHE PATH "Shared KetPlus FetchContent cache")
endif()

# The shipped terminal and the theme it takes its colours from, as core builds them for Lite and
# Pro: the kit, libvterm and KÉT Sans come with core's own pins. EXCLUDE_FROM_ALL builds only the
# libraries the mock links, never the editor.
set(KETPLUS_CM_BUILD_APP OFF CACHE BOOL "" FORCE)
set(KETPLUS_CM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(KETPLUS_CM_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
add_subdirectory("${ketplus_root}/core" core EXCLUDE_FROM_ALL)

qt_add_executable(ketplus_terminal_mock MACOSX_BUNDLE src/main.cpp src/TerminalMockWindow.cpp
                  src/TerminalMockWindow.h)
set_target_properties(ketplus_terminal_mock PROPERTIES OUTPUT_NAME "KetPlusTerminalMock")

# KÉT Sans 1.1 (SIL OFL 1.1), the release archive core/cmake/KetFonts.cmake fetches.
get_property(ket_sans_dir GLOBAL PROPERTY KETPLUS_CM_KET_SANS_SOURCE_DIR)
qt_add_resources(ketplus_terminal_mock terminal_mock_fonts
    PREFIX "/fonts"
    BASE "${ket_sans_dir}/TTF"
    FILES
        "${ket_sans_dir}/TTF/KETSans-Regular.ttf"
        "${ket_sans_dir}/TTF/KETSans-Medium.ttf"
)
# KÉT Sans Mono 0.10.4 Medium (SIL OFL 1.1), committed once under core/assets/fonts.
get_property(ket_fonts_dir GLOBAL PROPERTY KETPLUS_CM_KET_FONTS_DIR)
qt_add_resources(ketplus_terminal_mock terminal_mock_mono
    PREFIX "/fonts"
    BASE "${ket_fonts_dir}"
    FILES "${ket_fonts_dir}/KETSansMono-Medium.ttf"
)
# The app icon from Két Symbol (CC BY 4.0, licence alongside), drawn for KetPlus Terminal and
# Lampion OS. Credit: "Két Symbol © 2026 Két Việt, CC BY 4.0".
qt_add_resources(ketplus_terminal_mock terminal_mock_assets
    PREFIX "/"
    BASE assets
    FILES assets/ketplus-terminal.svg
)
qt_add_resources(ketplus_terminal_mock terminal_mock_demo
    PREFIX "/"
    FILES demo/demo.sh
)

target_compile_definitions(ketplus_terminal_mock PRIVATE PROJECT_VERSION="${PROJECT_VERSION}")
target_link_libraries(ketplus_terminal_mock PRIVATE KetPlusCM::terminal_ui FaifoQt::Widgets Qt6::Svg)

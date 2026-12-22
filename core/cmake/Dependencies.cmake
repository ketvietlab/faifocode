if(NOT DEFINED FETCHCONTENT_BASE_DIR)
    set(FETCHCONTENT_BASE_DIR
        "${CMAKE_SOURCE_DIR}/.cache/fetchcontent"
        CACHE PATH "Shared FaifoCode FetchContent cache"
    )
endif()

include(FetchContent)

# Pin both projects so builds remain reproducible. They can be upgraded together: ketplus-syntax
# carries Lexilla and the lexer interface headers of this Scintilla release.
FetchContent_Declare(
    scintilla
    GIT_REPOSITORY https://github.com/mirror/scintilla.git
    GIT_TAG a1c86144eed9e3d2187e3a8b391d11ca909f00d2
)

# Which syntax a file gets, its Lexilla lexer and what each lexer style is; shared with the
# FaifoCode phone app so code reads the same on both.
FetchContent_Declare(
    ketplus_syntax
    GIT_REPOSITORY https://github.com/ketvietlab/ketplus-syntax.git
    GIT_TAG a70b21aaea0b28e19cce8709ae4929d29e8ed339
    GIT_SUBMODULES third_party/lexilla third_party/tree-sitter third_party/tree-sitter-typescript
                   third_party/tree-sitter-javascript
)
set(KETPLUS_SYNTAX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(KETPLUS_SYNTAX_BUILD_TOOLS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    libvterm
    GIT_REPOSITORY https://github.com/neovim/libvterm.git
    GIT_TAG 9d6d2112335080312ef8c36667fa717ded4f7daf
)

# Faifo Design tokens, Porto Faifo Symbols icons and Qt Widgets components (ADR 0035). The kit is
# linked statically, so its tests, examples and install rules stay off; an app that needs the QML
# module sets FAIFOQT_BUILD_QUICK before including core.
FetchContent_Declare(
    faifoqt
    GIT_REPOSITORY https://github.com/ketvietlab/faifo-qt.git
    GIT_TAG c7a54d6118d1913a8a0d6246fd457fe884fb4d7b # FaifoQt: step spinners at 60 Hz, one frame per clock step (PR #79)
    # Unlike the source-only dependencies above, the kit builds its own targets. Keep them in this
    # build tree: the shared cache is used by every build and edition at once.
    BINARY_DIR "${CMAKE_BINARY_DIR}/_deps/faifoqt-build"
)
set(FAIFOQT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FAIFOQT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FAIFOQT_INSTALL OFF CACHE BOOL "" FORCE)
if(NOT DEFINED FAIFOQT_BUILD_QUICK)
    set(FAIFOQT_BUILD_QUICK OFF CACHE BOOL "Build the Faifo QML module (FaifoQt::Quick)")
endif()

FetchContent_MakeAvailable(scintilla ketplus_syntax libvterm faifoqt)

# libvterm aborts the process when a reflowing resize pushes the cursor's wrapped line off the
# top of the screen with the cursor on that line's last row: the check that places the cursor at
# the top excludes the last row, so no position is found and resize_buffer() calls abort(). A
# terminal shrunk to a few rows under a long prompt hits it. Neovim's copy of libvterm includes
# the last row (src/nvim/vterm/screen.c); upstream is archived, so compile a copy with that
# fix. The pinned upstream file stays untouched in the shared dependency cache.
file(READ "${libvterm_SOURCE_DIR}/src/screen.c" libvterm_screen)
set(libvterm_reflow_cursor_upstream
    "if(old_row_start <= old_cursor.row && old_cursor.row < old_row_end) {")
set(libvterm_reflow_cursor_fixed
    "if(old_row_start <= old_cursor.row && old_cursor.row <= old_row_end) { /* FaifoCode: last row too (core/cmake/Dependencies.cmake) */")
string(FIND "${libvterm_screen}" "${libvterm_reflow_cursor_upstream}" libvterm_reflow_cursor_at)
if(libvterm_reflow_cursor_at EQUAL -1)
    message(FATAL_ERROR "libvterm's reflow cursor check changed; review the resize abort fix")
endif()
string(REPLACE "${libvterm_reflow_cursor_upstream}" "${libvterm_reflow_cursor_fixed}"
               libvterm_screen "${libvterm_screen}")
# When the top row of the screen continues a wrapped line whose start is in the scrollback, the
# same function walks up to row -1 and copies cells from before the buffer. Stop at row 0.
set(libvterm_reflow_top_upstream
    "while(REFLOW && old_lineinfo && old_row >= 0 && old_lineinfo[old_row].continuation)")
set(libvterm_reflow_top_fixed
    "while(REFLOW && old_lineinfo && old_row > 0 && old_lineinfo[old_row].continuation) /* FaifoCode: not above row 0 (core/cmake/Dependencies.cmake) */")
string(FIND "${libvterm_screen}" "${libvterm_reflow_top_upstream}" libvterm_reflow_top_at)
if(libvterm_reflow_top_at EQUAL -1)
    message(FATAL_ERROR "libvterm's reflow row walk changed; review the out-of-bounds read fix")
endif()
string(REPLACE "${libvterm_reflow_top_upstream}" "${libvterm_reflow_top_fixed}"
               libvterm_screen "${libvterm_screen}")
# The same function shifts rows down within the new screen and leaves the flags of the rows it
# shifted at the top. A row taken back from the scrollback then keeps a flag that says it continues
# the row above, and the next resize joins two separate lines. Clear it.
set(libvterm_reflow_pop_upstream
    "VTermPos pos = { .row = new_row };")
set(libvterm_reflow_pop_fixed
    "VTermPos pos = { .row = new_row };
      new_lineinfo[new_row] = (VTermLineInfo){ 0 }; /* FaifoCode: a line of its own (core/cmake/Dependencies.cmake) */")
string(FIND "${libvterm_screen}" "${libvterm_reflow_pop_upstream}" libvterm_reflow_pop_at)
if(libvterm_reflow_pop_at EQUAL -1)
    message(FATAL_ERROR "libvterm's scrollback backfill changed; review the joined lines fix")
endif()
string(REPLACE "${libvterm_reflow_pop_upstream}" "${libvterm_reflow_pop_fixed}"
               libvterm_screen "${libvterm_screen}")
set(libvterm_screen_copy "${CMAKE_CURRENT_BINARY_DIR}/libvterm/screen.c")
if(EXISTS "${libvterm_screen_copy}")
    file(READ "${libvterm_screen_copy}" libvterm_screen_written)
endif()
if(NOT libvterm_screen_written STREQUAL libvterm_screen)
    file(WRITE "${libvterm_screen_copy}" "${libvterm_screen}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${libvterm_SOURCE_DIR}/src/screen.c")

add_library(faifocode_vterm STATIC
    "${libvterm_SOURCE_DIR}/src/encoding.c"
    "${libvterm_SOURCE_DIR}/src/keyboard.c"
    "${libvterm_SOURCE_DIR}/src/mouse.c"
    "${libvterm_SOURCE_DIR}/src/parser.c"
    "${libvterm_SOURCE_DIR}/src/pen.c"
    "${libvterm_screen_copy}"
    "${libvterm_SOURCE_DIR}/src/state.c"
    "${libvterm_SOURCE_DIR}/src/unicode.c"
    "${libvterm_SOURCE_DIR}/src/vterm.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/terminal/VtermLineInfo.c"
)
target_include_directories(faifocode_vterm
    PUBLIC "${libvterm_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/libvterm_generated"
        "${libvterm_SOURCE_DIR}/src"
)
set_target_properties(faifocode_vterm PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

set(scintilla_qt_dir "${scintilla_SOURCE_DIR}/qt/ScintillaEditBase")

# Scintilla's Qt port reports the viewport's position in its parent as the client rectangle,
# while its painting and hit testing assume a client origin of 0 (as the Win32 port does). A
# viewport moved down by setViewportMargins, as the editor breadcrumb does, then skips painting
# the lines under the margin. Compile a copy whose client rectangle starts at the origin; the
# pinned upstream file stays untouched in the shared dependency cache.
file(READ "${scintilla_qt_dir}/PlatQt.cpp" scintilla_platqt)
# A Windows clone with core.autocrlf checks the file out with CRLF; the match below is on LF.
string(REPLACE "\r\n" "\n" scintilla_platqt "${scintilla_platqt}")
set(scintilla_client_upstream
    "PRectangle Window::GetClientPosition() const\n{\n\t// The client position is the window position\n\treturn GetPosition();\n}")
set(scintilla_client_origin
    "PRectangle Window::GetClientPosition() const\n{\n\t// FaifoCode: client coordinates start at the origin (core/cmake/Dependencies.cmake).\n\treturn wid ? PRectFromQRect(window(wid)->rect()) : PRectangle(0, 0, 1000, 1000);\n}")
string(FIND "${scintilla_platqt}" "${scintilla_client_upstream}" scintilla_client_at)
if(scintilla_client_at EQUAL -1)
    message(FATAL_ERROR "Scintilla's Window::GetClientPosition changed; review the client-origin fix")
endif()
string(REPLACE "${scintilla_client_upstream}" "${scintilla_client_origin}" scintilla_platqt
               "${scintilla_platqt}")
set(scintilla_platqt_copy "${CMAKE_CURRENT_BINARY_DIR}/scintilla/PlatQt.cpp")
if(EXISTS "${scintilla_platqt_copy}")
    file(READ "${scintilla_platqt_copy}" scintilla_platqt_written)
endif()
if(NOT scintilla_platqt_written STREQUAL scintilla_platqt)
    file(WRITE "${scintilla_platqt_copy}" "${scintilla_platqt}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${scintilla_qt_dir}/PlatQt.cpp")

set(scintilla_sources
    "${scintilla_platqt_copy}"
    "${scintilla_qt_dir}/PlatQt.h"
    "${scintilla_qt_dir}/ScintillaEditBase.cpp"
    "${scintilla_qt_dir}/ScintillaEditBase.h"
    "${scintilla_qt_dir}/ScintillaQt.cpp"
    "${scintilla_qt_dir}/ScintillaQt.h"
)

set(scintilla_engine_sources
    AutoComplete.cxx
    CallTip.cxx
    CaseConvert.cxx
    CaseFolder.cxx
    CellBuffer.cxx
    ChangeHistory.cxx
    CharacterCategoryMap.cxx
    CharacterType.cxx
    CharClassify.cxx
    ContractionState.cxx
    DBCS.cxx
    Decoration.cxx
    Document.cxx
    EditModel.cxx
    Editor.cxx
    EditView.cxx
    Geometry.cxx
    Indicator.cxx
    KeyMap.cxx
    LineMarker.cxx
    MarginView.cxx
    PerLine.cxx
    PositionCache.cxx
    RESearch.cxx
    RunStyles.cxx
    ScintillaBase.cxx
    Selection.cxx
    Style.cxx
    UndoHistory.cxx
    UniConversion.cxx
    UniqueString.cxx
    ViewStyle.cxx
    XPM.cxx
)

list(TRANSFORM scintilla_engine_sources PREPEND "${scintilla_SOURCE_DIR}/src/")
list(APPEND scintilla_sources ${scintilla_engine_sources})

add_library(faifocode_scintilla STATIC ${scintilla_sources})
target_include_directories(faifocode_scintilla
    PUBLIC
        "${scintilla_qt_dir}"
        "${scintilla_SOURCE_DIR}/include"
        "${scintilla_SOURCE_DIR}/src"
)
target_compile_definitions(faifocode_scintilla
    PUBLIC EXPORT_IMPORT_API=
    PRIVATE SCINTILLA_QT=1
)
target_link_libraries(faifocode_scintilla PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Core5Compat)
set_target_properties(faifocode_scintilla PROPERTIES POSITION_INDEPENDENT_CODE ON)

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
    GIT_TAG d2aaafeb812600d0dc7742d520749f9e263c09f7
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
    GIT_TAG 1129e6184f7280577070be04668a32d1332ef1e6 # FaifoQt: dialogs and toasts above native children on X11 (PR #83)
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

# libvterm's upstream is archived, so compile copies of screen.c with seven resize fixes and of
# state.c with a text fix and a scroll fix. The pinned upstream files stay untouched in the shared
# dependency cache.
file(READ "${libvterm_SOURCE_DIR}/src/screen.c" libvterm_screen)
file(READ "${libvterm_SOURCE_DIR}/src/state.c" libvterm_state)
function(faifocode_fix_libvterm name upstream fixed)
    string(FIND "${libvterm_${name}}" "${upstream}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "libvterm's ${name}.c changed; review the fix for: ${upstream}")
    endif()
    string(REPLACE "${upstream}" "${fixed}" patched "${libvterm_${name}}")
    set(libvterm_${name} "${patched}" PARENT_SCOPE)
endfunction()
# A resize aborts the process when a reflowing resize pushes the cursor's wrapped line off the
# top of the screen with the cursor on that line's last row: the check that places the cursor at
# the top excludes the last row, so no position is found and resize_buffer() calls abort(). A
# terminal shrunk to a few rows under a long prompt hits it. Neovim's copy of libvterm includes
# the last row (src/nvim/vterm/screen.c).
faifocode_fix_libvterm(screen
    "if(old_row_start <= old_cursor.row && old_cursor.row < old_row_end) {"
    "if(old_row_start <= old_cursor.row && old_cursor.row <= old_row_end) { /* FaifoCode: last row too (core/cmake/Dependencies.cmake) */")
# When the top row continues a wrapped line whose start is in the scrollback, the same function
# walks up to row -1 and copies cells from before the buffer. Stop at row 0.
faifocode_fix_libvterm(screen
    "while(REFLOW && old_lineinfo && old_row >= 0 && old_lineinfo[old_row].continuation)"
    "while(REFLOW && old_lineinfo && old_row > 0 && old_lineinfo[old_row].continuation) /* FaifoCode: not above row 0 (core/cmake/Dependencies.cmake) */")
# The same function shifts rows down within the new screen and leaves the flags of the rows it
# shifted at the top. A row taken back from the scrollback then keeps a flag that says it continues
# the row above, and the next resize joins two separate lines. Clear it.
faifocode_fix_libvterm(screen
    "VTermPos pos = { .row = new_row };"
    "VTermPos pos = { .row = new_row };
      new_lineinfo[new_row] = (VTermLineInfo){ 0 }; /* FaifoCode: a line of its own (core/cmake/Dependencies.cmake) */")
# Copying a line whose text ends in the last column leaves the same function on the row below the
# line, so a cursor on that row was moved to the end of the line and the next output joined it. A
# prompt under a line as wide as the window hits it on any resize. Stay within the line's own rows.
faifocode_fix_libvterm(screen
    "if(old_cursor.row == old_row && old_cursor.col >= old_col) {"
    "if(old_row <= old_row_end && old_cursor.row == old_row && old_cursor.col >= old_col) { /* FaifoCode: this line's rows (core/cmake/Dependencies.cmake) */")
# Of a wrapped line that no longer fits at the top, the same function sends only the first row to the
# scrollback and drops the others. Send the whole line.
faifocode_fix_libvterm(screen
    "      break;
    }

    for(new_row = new_row_start, old_row = old_row_start;"
    "      old_row = old_row_end; /* FaifoCode: the whole line (core/cmake/Dependencies.cmake) */
      break;
    }

    for(new_row = new_row_start, old_row = old_row_start;")
# The rows that line leaves free may stay blank, since the scrollback only gives back rows that fit.
# The screen then moves up by them, and a cursor at the top would leave it.
faifocode_fix_libvterm(screen
    "new_cursor.row -= (new_row + 1);"
    "new_cursor.row -= (new_row + 1);
    if(new_cursor.row < 0) new_cursor.row = 0; /* FaifoCode: stay on the screen (core/cmake/Dependencies.cmake) */")
# Rows of the primary screen that a resize moves to the scrollback are read from the screen that
# shows. Behind vim that is the alternate one, so its text replaced the shell's output. resize()
# sets the buffer again when it is done.
faifocode_fix_libvterm(screen
    "resize_buffer(screen, 0, new_rows, new_cols, !altscreen_active, fields);"
    "screen->buffer = screen->buffers[BUFIDX_PRIMARY]; /* FaifoCode: see core/cmake/Dependencies.cmake */
  resize_buffer(screen, 0, new_rows, new_cols, !altscreen_active, fields);")
# Text that starts with ASCII and text that starts with another character are decoded by two UTF-8
# decoders. A character cut in two by the end of a read is started by one and finished by the other,
# and shows as two replacement characters. Use one decoder for both.
faifocode_fix_libvterm(state
    "    !(bytes[eaten] & 0x80) ? &state->encoding[state->gl_set] :"
    "    /* FaifoCode: one decoder for all UTF-8 (core/cmake/Dependencies.cmake) */
    state->vt->mode.utf8 && state->encoding[state->gl_set].enc == state->encoding_utf8.enc ? &state->encoding_utf8 :
    !(bytes[eaten] & 0x80) ? &state->encoding[state->gl_set] :")
# A scroll moves the flags that say which rows continue a line before it hands the rows that leave the
# screen to the scrollback, so of rows that leave together all but the last have lost theirs, and
# copied text joins or splits their lines. Hand over the rows first.
faifocode_fix_libvterm(state
    "  // Update lineinfo if full line"
    "  /* FaifoCode: before the flags move (core/cmake/Dependencies.cmake) */
  int scrolled = state->callbacks && state->callbacks->scrollrect &&
    (*state->callbacks->scrollrect)(rect, downward, rightward, state->cbdata);

  // Update lineinfo if full line")
faifocode_fix_libvterm(state
    "  if(state->callbacks && state->callbacks->scrollrect)
    if((*state->callbacks->scrollrect)(rect, downward, rightward, state->cbdata))
      return;"
    "  if(scrolled)
    return;")
# Resume saves the shell's output also while vim shows the alternate screen (#613), and only screen.c
# knows the layout of VTermScreen. Declared in core/src/terminal/VtermLineInfo.h.
string(APPEND libvterm_screen [[

/* FaifoCode: a cell of the primary screen, whichever one shows (core/cmake/Dependencies.cmake) */
int faifocode_vterm_primary_cell(VTermScreen *screen, VTermPos pos, VTermScreenCell *cell)
{
  ScreenCell *shown = screen->buffer;
  screen->buffer = screen->buffers[BUFIDX_PRIMARY];
  int found = vterm_screen_get_cell(screen, pos, cell);
  screen->buffer = shown;
  return found;
}
]])
foreach(name IN ITEMS screen state)
    set(copy "${CMAKE_CURRENT_BINARY_DIR}/libvterm/${name}.c")
    set(written "")
    if(EXISTS "${copy}")
        file(READ "${copy}" written)
    endif()
    if(NOT written STREQUAL libvterm_${name})
        file(WRITE "${copy}" "${libvterm_${name}}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY
        CMAKE_CONFIGURE_DEPENDS "${libvterm_SOURCE_DIR}/src/${name}.c")
endforeach()

add_library(faifocode_vterm STATIC
    "${libvterm_SOURCE_DIR}/src/encoding.c"
    "${libvterm_SOURCE_DIR}/src/keyboard.c"
    "${libvterm_SOURCE_DIR}/src/mouse.c"
    "${libvterm_SOURCE_DIR}/src/parser.c"
    "${libvterm_SOURCE_DIR}/src/pen.c"
    "${CMAKE_CURRENT_BINARY_DIR}/libvterm/screen.c"
    "${CMAKE_CURRENT_BINARY_DIR}/libvterm/state.c"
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

# Two fixes to Scintilla's Qt platform layer, applied to a copy.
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
# Its fonts also collapse every weight above 500 to Bold and the rest to Normal. Pass the weight
# through, so bold code in a family without a Bold face (Porto Faifo Mono) is drawn with its real
# Medium face and not one Qt emboldens (ADR 0134).
set(scintilla_weight_upstream "pfont->setBold(static_cast<int>(fp.weight) > 500);")
set(scintilla_weight_passed "pfont->setWeight(static_cast<QFont::Weight>(fp.weight));")
string(FIND "${scintilla_platqt}" "${scintilla_weight_upstream}" scintilla_weight_at)
if(scintilla_weight_at EQUAL -1)
    message(FATAL_ERROR "Scintilla's font weight mapping changed; review the weight fix")
endif()
string(REPLACE "${scintilla_weight_upstream}" "${scintilla_weight_passed}" scintilla_platqt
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

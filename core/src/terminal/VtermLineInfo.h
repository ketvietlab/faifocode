#pragma once

#include <vterm.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether `row` of the primary screen continues the wrapped line above it. libvterm's
// vterm_state_get_lineinfo answers for the screen that shows, which may be the alternate one.
int faifocode_vterm_primary_row_continues(const VTermState* state, int row);

// Says that `row` of the primary screen continues the line above it.
void faifocode_vterm_continue_primary_row(VTermState* state, int row);

// Whether the last column was just written. The cursor stays on it until the next character, which
// goes to the next row.
int faifocode_vterm_cursor_after_last_column(const VTermState* state);

// Whether the parser is between two sequences, so bytes written now are not read as part of one.
int faifocode_vterm_between_sequences(const VTerm* vt);

// vterm_screen_get_cell for the primary screen, also while the alternate one shows. It is part of
// the patched screen.c (core/cmake/Dependencies.cmake).
int faifocode_vterm_primary_cell(VTermScreen* screen, VTermPos pos, VTermScreenCell* cell);

#ifdef __cplusplus
}
#endif

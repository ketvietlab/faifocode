#pragma once

#include <vterm.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether `row` of the primary screen continues the wrapped line above it. libvterm's
// vterm_state_get_lineinfo answers for the screen that shows, which may be the alternate one.
int faifocode_vterm_primary_row_continues(const VTermState* state, int row);

// Whether the last column was just written. The cursor stays on it until the next character, which
// goes to the next row.
int faifocode_vterm_cursor_after_last_column(const VTermState* state);

#ifdef __cplusplus
}
#endif

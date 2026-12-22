#pragma once

#include <vterm.h>

#ifdef __cplusplus
extern "C" {
#endif

// Whether `row` of the primary screen continues the wrapped line above it. libvterm's
// vterm_state_get_lineinfo answers for the screen that shows, which may be the alternate one.
int faifocode_vterm_primary_row_continues(const VTermState* state, int row);

#ifdef __cplusplus
}
#endif

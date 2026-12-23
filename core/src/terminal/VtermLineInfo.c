#include "VtermLineInfo.h"

#include "vterm_internal.h"

int faifocode_vterm_primary_row_continues(const VTermState* state, int row) {
    return state->lineinfos[BUFIDX_PRIMARY][row].continuation;
}

int faifocode_vterm_cursor_after_last_column(const VTermState* state) { return state->at_phantom; }

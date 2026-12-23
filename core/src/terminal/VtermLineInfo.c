#include "VtermLineInfo.h"

#include "vterm_internal.h"

int faifocode_vterm_primary_row_continues(const VTermState* state, int row) {
    return state->lineinfos[BUFIDX_PRIMARY][row].continuation;
}

void faifocode_vterm_continue_primary_row(VTermState* state, int row) {
    if (row > 0 && row < state->rows)
        state->lineinfos[BUFIDX_PRIMARY][row].continuation = 1;
}

int faifocode_vterm_cursor_after_last_column(const VTermState* state) { return state->at_phantom; }

int faifocode_vterm_between_sequences(const VTerm* vt) {
    return vt->parser.state == NORMAL && !vt->parser.in_esc;
}

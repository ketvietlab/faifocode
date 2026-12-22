#include "VTermRows.h"

#include "vterm_internal.h"

int faifocode_vterm_primary_row_continues(const VTerm* vt, int row) {
    const VTermState* state = vt->state;
    if (!state || row < 0 || row >= state->rows)
        return 0;
    return state->lineinfos[BUFIDX_PRIMARY][row].continuation;
}

int faifocode_vterm_between_sequences(const VTerm* vt) {
    return vt->parser.state == NORMAL && !vt->parser.in_esc;
}

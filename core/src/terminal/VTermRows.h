#pragma once

#include <vterm.h>

// What the terminal needs from libvterm that its public header does not offer.
#ifdef __cplusplus
extern "C" {
#endif

// Whether `row` of the primary screen continues the line above it. vterm_state_get_lineinfo()
// answers for the alternate screen while a program shows that one.
int faifocode_vterm_primary_row_continues(const VTerm* vt, int row);

// Whether the parser is between two sequences, so bytes written now are not read as part of one.
int faifocode_vterm_between_sequences(const VTerm* vt);

#ifdef __cplusplus
}
#endif

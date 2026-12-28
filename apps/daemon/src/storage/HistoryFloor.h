#pragma once

// ADR 2026-12-28 (team refresh, delete history): rows at or before a conversation's floor are
// gone for every reader from the moment the refresh commits, while a worker still deletes them.
// Appended to the WHERE clause of a query over `table` (its name or alias). The unary plus
// keeps the term out of the choice of index: a query must seek as it did without a floor.
#define FAIFOCODE_ABOVE_HISTORY_FLOOR(table)                                                       \
    " AND +" table ".cursor > COALESCE((SELECT f.cursor FROM session_history_floor f WHERE "        \
    "f.session_id = " table ".session_id AND f.generation = " table ".generation), 0) "

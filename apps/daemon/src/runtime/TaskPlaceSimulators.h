#pragma once

#include "runtime/TaskPlaceRemoval.h"

namespace faifocode::daemon::task_places {

// The iOS simulators among a task's places, by UDID. One goes through `simctl delete` only, when
// it is shut down and its name starts with the task's: never by its folder.
[[nodiscard]] teams::places::Outcome
removeSimulator(const teams::places::Place& place, const QString& taskName, const Machine& machine);

} // namespace faifocode::daemon::task_places

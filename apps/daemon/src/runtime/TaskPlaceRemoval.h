#pragma once

#include "teams/TeamTaskPlaces.h"

namespace faifocode::daemon::task_places {

// What the removal is told about this computer; tests name others.
struct Machine final {
    QString home;
    // FaifoCode's own data: nothing in it, and nothing that holds it, is removed.
    QString data;
    // The command that manages simulators, and the folder they are kept in. No command: none.
    QStringList simctl;
    QString simulators;
};
[[nodiscard]] Machine thisMachine(const QString& data);

// Removes the places that are proven to be the task's, hold no work and are used by nobody, and
// says of each other one why it stays. Every check runs again on every call. A folder is renamed
// before it is deleted, so what is left of an interrupted removal is known by the name recorded
// for it. Blocks for as long as the deletion takes: never on the event loop.
[[nodiscard]] QList<teams::places::Outcome> remove(const teams::places::Request& request,
                                                   const Machine& machine);

} // namespace faifocode::daemon::task_places

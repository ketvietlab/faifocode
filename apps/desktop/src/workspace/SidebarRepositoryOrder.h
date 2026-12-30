#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::sidebar_order {

// T-58: the order the user dragged the sidebar's unpinned repositories into, by canonical path
// (SidebarRepositoryPins::key). Kept per machine in QSettings (`sidebar/repositoryOrder`);
// desktop only, never sent to a phone. Nothing is stored until the first move, and a path is
// never forgotten, so a repository that left the list returns to its place. Read from the
// settings each time, so that one window never writes back another's older order.
[[nodiscard]] QStringList paths(const QString& machineId);
// Stores `shown`, the paths of the repositories on screen, in their new order.
void arrange(const QStringList& shown, const QString& machineId);
// Once an order is stored, puts the paths it does not have at its end, in the order given.
// Returns the order.
QStringList includeNew(const QStringList& keys, const QString& machineId);

// `stored` with the places the paths of `shown` hold refilled in the order of `shown`; the
// others keep theirs. A path of `shown` that is not stored is added at the end first.
[[nodiscard]] QStringList rearranged(QStringList stored, const QStringList& shown);

} // namespace faifocode::sidebar_order

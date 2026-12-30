// What the sidebar saves for one machine. This computer keeps the keys it always had,
// `sidebar/<name>`; another machine's are `sidebar/machines/<id>/<name>`, move with its id and
// go with the machine.
#pragma once

#include <QString>

namespace faifocode::sidebar_machine {

inline const QString kThisComputer = QStringLiteral("local");

[[nodiscard]] QString settingKey(const QString& machineId, const QString& name);
// The id changed and the machine is the same one. This computer's keys never move.
void moveSettings(const QString& from, const QString& to);
void removeSettings(const QString& machineId);

} // namespace faifocode::sidebar_machine

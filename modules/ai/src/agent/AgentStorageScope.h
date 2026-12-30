// Where the settings an agent workspace keys by path are saved. Each machine's workbench has its
// own scope, so two machines with the same folder never read each other's lists or drafts. An
// empty scope is this computer and keeps the keys it always had.
#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::agent_storage {

// `agent/<name>`, or `agent/machines/<scope>/<name>` for another machine.
[[nodiscard]] QString key(const QString& scope, const QString& name);
// The `agent/<name>` groups of this computer and of every other machine.
[[nodiscard]] QStringList groups(const QString& name);
// Forgets what was saved for another machine; never this computer's.
void remove(const QString& scope);

} // namespace faifocode::agent_storage

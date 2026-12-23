#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::daemon {

// The entries that decide where `path` leads: every folder and link on the way and what it ends
// at, each named by the real folder that holds it. Replacing any of them may make `path` lead
// elsewhere. Where the way ends at a name that does not exist, that name is the last of them,
// since something may be made there.
[[nodiscard]] QStringList pathSteps(const QString& path);

} // namespace faifocode::daemon

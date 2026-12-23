#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::daemon {

// The entries that decide where `path` leads: every link followed on the way, `path` itself
// included, each named by the real folder that holds it. Where the way ends at a name that does
// not exist, that name is the last of them, since a link may be made there.
[[nodiscard]] QStringList linksOnPath(const QString& path);

} // namespace faifocode::daemon

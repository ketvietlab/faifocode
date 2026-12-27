#pragma once

#include <QDateTime>
#include <QString>

#include <functional>

class QFile;

namespace faifocode::git {

// Sets a file's modification time; tests stand in one that cannot.
using SetModificationTime = std::function<bool(QFile&, const QDateTime&)>;

// Copies a Git index to `target`, which must not exist, keeping its modification time. Git reads a
// file again when its cached mtime is not older than the index file's own, so a copy with a newer
// mtime would hide a same-size change made in the moment the index was written. The copy's time
// is never newer than the source's; when that cannot be done, nothing is left at `target` and the
// result is false.
[[nodiscard]] bool copyGitIndex(const QString& source, const QString& target,
                                const SetModificationTime& setTime = {});

} // namespace faifocode::git

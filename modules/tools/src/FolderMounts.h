#pragma once

#include <QByteArray>
#include <QString>

namespace faifocode::git {

// Why nothing may be deleted in `folder`: another folder or disk is mounted at or in it, whose
// contents a recursive removal, `git worktree remove` too, would delete. Empty when nothing is,
// and always on Windows, where it is not checked. Run off the UI or daemon event loop.
[[nodiscard]] QString mountRefusal(const QString& folder);

// The first mount at or in `folder`, by Linux's /proc/self/mountinfo; empty when there is none.
// A folder of the same disk that is mounted a second time has the device number of its
// surroundings, so only this table tells.
[[nodiscard]] QString mountIn(const QByteArray& mountinfo, const QString& folder);

} // namespace faifocode::git

#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <optional>

namespace faifocode {

// `path` with the NTFS junctions in it replaced by what they lead to, so a folder reached
// through one has the same identity as the folder itself. It is for comparing paths only: file
// operations and safety checks take the path as written. Only junctions between local drives
// are followed; a path on a network or mapped drive, a link that leads nowhere and every path on
// other systems come back unchanged.
[[nodiscard]] QString followJunctions(const QString& path);
// The same for a Git common directory. A `.git` that is itself a junction stays `.git` in the
// folder that holds it, so only the junctions above it are followed.
[[nodiscard]] QString followGitDirectory(const QString& path);
// The same for stored paths, with the ones that name one folder merged in their first place.
[[nodiscard]] QStringList followJunctions(const QStringList& paths);

// nullopt is unreadable or unknown. An empty string is known to be outside Git.
[[nodiscard]] std::optional<QString> discoverSidebarRepository(const QString& path);

// Resolve an existing navigation origin without changing its stored path. Keep an empty
// placement and unavailable origins, including deleted worktrees with a recorded owner.
[[nodiscard]] QString sidebarRepositoryKey(const QString& path);

// Where a team is listed: its saved placement, or the repository it works in when it has none.
// A placement whose folder is gone gives way to that repository while the repository's own folder
// is there, so a checkout that moved keeps its team in view. Known no-repository (empty) stays.
// Nothing is saved: a folder that comes back takes its team back. Both paths must be on this
// computer; the result still goes through sidebarRepositoryKey().
[[nodiscard]] QString teamSidebarRepository(const std::optional<QString>& placement,
                                            const QString& repository);
// The same for a team document, with its `sidebar_repository` and `repository`.
[[nodiscard]] QString teamSidebarRepository(const QJsonObject& team);

} // namespace faifocode

#pragma once

#include <QString>
#include <optional>

namespace faifocode {

// nullopt is unreadable or unknown. An empty string is known to be outside Git.
[[nodiscard]] std::optional<QString> discoverSidebarRepository(const QString& path);

// Resolve an existing navigation origin without changing its stored path. Keep an empty
// placement and unavailable origins, including deleted worktrees with a recorded owner.
[[nodiscard]] QString sidebarRepositoryKey(const QString& path);

} // namespace faifocode

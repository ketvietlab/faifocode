#pragma once

#include "git/GitTypes.h"

#include <QByteArray>

namespace faifocode::git_parser {

[[nodiscard]] GitSnapshot parseStatus(const QByteArray& output, const QString& repositoryRoot,
                                      bool localPaths = true);
[[nodiscard]] QVector<GitWorktree>
parseWorktrees(const QByteArray& output, const QString& currentRoot, bool localPaths = true);

} // namespace faifocode::git_parser

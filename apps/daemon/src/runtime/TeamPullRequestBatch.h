// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/TeamCoordinator.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

#include <atomic>

namespace faifocode::daemon::team_pull_requests {

// The GraphQL query that reads every numbered pull request of one repository at once, with
// the fields `gh pr view` reads for a monitored pull request. Aliases are `p<index>`.
[[nodiscard]] QString batchQuery(const QList<qint64>& numbers);
// The facts in a GraphQL answer to `batchQuery`, keyed by the URL asked at each index. A
// pull request the answer does not name, or names with an unreadable state, is left out.
[[nodiscard]] QHash<QString, teams::PullRequestFact> parseBatch(const QByteArray& json,
                                                                const QStringList& urls);
// Reads GitHub pull requests with one `gh api graphql` request per repository (up to 50
// pull requests each) instead of one `gh pr view` per pull request. What it could not read,
// such as a pull request on another host or a repository that did not answer in time, is
// left out so the caller can ask it one by one. No workflow runs: the check rollup only.
[[nodiscard]] QHash<QString, teams::PullRequestFact>
askBatch(const QStringList& urls, const QString& program, int timeoutMs,
         const std::atomic_bool* cancelled = nullptr);

} // namespace faifocode::daemon::team_pull_requests

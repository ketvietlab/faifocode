// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/TeamCoordinator.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

#include <atomic>

namespace faifocode::daemon::team_pull_requests {

// The bytes `gh api graphql` answers on `host` to the `fields`, which are its `-f` values. Also
// when GitHub reported errors for a part of the query: the rest of the data is in the answer.
// Nothing without an answer in time.
[[nodiscard]] QByteArray graphQl(const QString& program, const QString& host,
                                 const QStringList& fields, int timeoutMs,
                                 const std::atomic_bool* cancelled);

// The GraphQL query that reads every numbered pull request of one repository at once, with
// the fields `gh pr view` reads for a monitored pull request. Aliases are `p<index>`.
[[nodiscard]] QString batchQuery(const QList<qint64>& numbers);
// The facts in a GraphQL answer to `batchQuery`, keyed by the URL asked at each index. A
// pull request the answer does not name, or names with an unreadable state, is left out, and so
// is one with an error in a field that identifies it. One whose checks were not read whole has
// no check rollup at all, unlike one without checks, whose counts are zero.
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

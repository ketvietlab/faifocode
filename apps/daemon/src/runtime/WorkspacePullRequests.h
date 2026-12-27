// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>

namespace faifocode::daemon::teams {
struct PullRequestFact;
struct Team;
} // namespace faifocode::daemon::teams

namespace faifocode::daemon::team_pull_requests {
class WorkflowRunMemory;
}

namespace faifocode::daemon::workspace_pull_requests {

struct Link final {
    QString url;
    QString repository;
    QString branch;
    QString base;
    QString taskId;
    QString pinnedHead;
};

// A team passes its recorded links, each tethered to the owning task's checkout.
// A conversation passes a checkout and uses exact-head GitHub discovery. `reason` is `gh_missing`
// or `gh_signed_out` when this machine's GitHub CLI is why nothing could be read. `runs` keeps the
// workflow runs between reads.
[[nodiscard]] QJsonObject read(const QString& checkout, QList<Link> links,
                               const std::atomic_bool* cancelled, const QString& program = {},
                               team_pull_requests::WorkflowRunMemory* runs = nullptr);
[[nodiscard]] QStringList scopeKey(const QString& checkout, const QList<Link>& links);
[[nodiscard]] QList<Link> teamLinks(const teams::Team& team);
[[nodiscard]] QList<Link> pinLinks(const QList<Link>& links);
// The monitor supplies only links whose repository, branch and base it pinned. `readAt` is when
// GitHub was asked; each row carries it as `read_at`, so that two snapshots naming one pull
// request at different commits can tell which is newer.
[[nodiscard]] QJsonArray project(const QList<Link>& pinned,
                                 const QHash<QString, teams::PullRequestFact>& facts,
                                 const QDateTime& readAt);
// `rows` with what a read could not tell filled in from `previous`: the review and the conflict
// only while the pull request is at the same commit, the comments in any case. A row read before
// the one in `previous` changes nothing.
[[nodiscard]] QJsonArray keepKnown(const QJsonArray& previous, QJsonArray rows);
[[nodiscard]] QJsonArray mergeRows(const QJsonArray& previous, const QJsonArray& updates);
// The snapshot after a read, given the one before it. A read that could not start keeps the rows,
// as stale. One that could not read some pull requests keeps the rows of those alone. Neither
// keeps a row of a commit that the checkout has left. `unanswered` then names the linked pull
// requests without a row, so that a reader can tell one that was not read from one that is gone.
[[nodiscard]] QJsonObject settleRead(const QJsonObject& previous, QJsonObject result);
[[nodiscard]] QJsonObject mergeTeamMonitor(const QJsonObject& snapshot, const QList<Link>& links,
                                           const QStringList& queried, const QJsonArray& rows);
// Whether two snapshots say the same, whenever each was read.
[[nodiscard]] bool sameFacts(const QJsonObject& first, const QJsonObject& second);

} // namespace faifocode::daemon::workspace_pull_requests

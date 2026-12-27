// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QMutex>
#include <QString>

#include <optional>

namespace faifocode::daemon::teams {
struct PullRequestFact;
}

namespace faifocode::daemon::team_pull_requests {

// The workflow runs last read for each pull request. Only `actions/runs` tells a run's attempt, one
// request per pull request, while a batched read tells the state of every run of the head. The runs
// read before are given again only while the batch says the same of each of them: the same runs,
// states, conclusions and times of change. Shared by the workers that read pull requests.
class WorkflowRunMemory final {
  public:
    // What a batch does not show, such as the pull requests a run belongs to, is read again after
    // this long.
    explicit WorkflowRunMemory(qint64 keepMs = 10 * 60 * 1000) : keepMs_(keepMs) {}

    // The runs of `fact`, a batch's answer for the pull request at `route`, or nothing when they
    // have to be read.
    [[nodiscard]] std::optional<QJsonArray> find(const QString& route,
                                                 const teams::PullRequestFact& fact);
    void keep(const QString& route, const teams::PullRequestFact& fact);

  private:
    struct Entry final {
        QString head;
        QString state;
        QString base;
        QJsonArray runs;
        qint64 readAt{0};
    };
    const qint64 keepMs_;
    QMutex mutex_;
    QHash<QString, Entry> entries_;
};

} // namespace faifocode::daemon::team_pull_requests

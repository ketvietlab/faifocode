// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "app/PullRequestsPane.h"

#include <QJsonArray>

namespace faifocode::remote {
class DaemonClient;
}

namespace faifocode {

// The rows of a pull_requests.get reply; a row that names no pull request is left out.
[[nodiscard]] QList<WorkspacePullRequest> readWorkspacePullRequests(const QJsonArray& rows);

class WorkspacePullRequestFeed final : public QObject {
    Q_OBJECT

  public:
    explicit WorkspacePullRequestFeed(remote::DaemonClient* daemon, QObject* parent);
    void select(const QString& kind, const QString& id, const QString& label);
    void refresh();
    [[nodiscard]] const WorkspacePullRequests& snapshot() const { return snapshot_; }

  signals:
    void changed();
    // The daemon answered for the selected scope; `changed` came first if it said something new.
    void answered();

  private:
    void publish(WorkspacePullRequests snapshot);

    remote::DaemonClient* daemon_;
    QString kind_;
    QString id_;
    WorkspacePullRequests snapshot_;
    quint64 selection_{};
    bool pending_{false};
};

} // namespace faifocode

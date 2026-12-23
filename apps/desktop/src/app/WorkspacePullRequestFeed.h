// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "app/PullRequestsPane.h"

#include <QJsonArray>
#include <QPointer>

namespace faifocode::remote {
class DaemonClient;
}

namespace faifocode {

// The rows of a pull_requests.get reply; a row that names no pull request is left out.
[[nodiscard]] QList<WorkspacePullRequest> readWorkspacePullRequests(const QJsonArray& rows);

class WorkspacePullRequestFeed final : public QObject {
    Q_OBJECT

  public:
    // `machine` names the Linux machine whose daemon this is (ADR 0144); empty for This Mac.
    // `daemon` may be null: that machine's connection is gone.
    WorkspacePullRequestFeed(remote::DaemonClient* daemon, QObject* parent,
                             const QString& machine = {});
    // `checkout` is where a conversation works now. Another one has other pull requests, so the
    // rows of the previous one are dropped at once.
    void select(const QString& kind, const QString& id, const QString& label,
                const QString& checkout = {});
    void refresh();
    [[nodiscard]] const WorkspacePullRequests& snapshot() const { return snapshot_; }

  signals:
    void changed();
    // The daemon answered for the selected scope; `changed` came first if it said something new.
    void answered();

  private:
    void publish(WorkspacePullRequests snapshot);
    void disconnected();
    [[nodiscard]] bool isReady() const;
    [[nodiscard]] QString disconnectedNotice() const;
    [[nodiscard]] QString reasonNotice(const QString& reason) const;

    QPointer<remote::DaemonClient> daemon_;
    QString machine_;
    QString checkout_;
    QString kind_;
    QString id_;
    WorkspacePullRequests snapshot_;
    quint64 selection_{};
    bool pending_{false};
};

} // namespace faifocode

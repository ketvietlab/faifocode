// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionModel.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>

#include <functional>
#include <optional>

class QTimer;

namespace faifocode::attention {

// Reads the pull requests of the scopes it follows through the daemon's pull_requests.get, one
// at a time and seldom: the daemon keeps the answers, bounds the GitHub reads and reports a
// change itself. It only reads. A scope that could not be read keeps its last rows as stale.
class PullRequestTracker final : public QObject {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& reply, const QString& error)>;
    using Call = std::function<void(const QString& kind, const QString& id, Reply reply)>;

    explicit PullRequestTracker(QObject* parent = nullptr);

    void setCall(Call call) { call_ = std::move(call); }
    void setReady(bool ready);
    void follow(const QList<FollowedScope>& scopes);
    // pull_requests.changed of the daemon: read that scope again now.
    void noteChanged(const QString& kind, const QString& id);
    [[nodiscard]] QList<PullRequestScope> scopes() const;

    // Asks for the most overdue scope, if any is due; the timer calls it.
    void step();
    void setClockForTesting(std::function<qint64()> now) { now_ = std::move(now); }

    static constexpr int kStepMs = 5000;
    static constexpr qint64 kTeamMs = 3 * 60 * 1000;
    static constexpr qint64 kCheckoutMs = 5 * 60 * 1000;
    // An answer the daemon is still reading comes with its notice; this only covers a lost one.
    static constexpr qint64 kLoadingMs = 30 * 1000;

  signals:
    void changed();

  private:
    struct Followed final {
        FollowedScope scope;
        QList<WorkspacePullRequest> rows;
        bool stale{false};
        qint64 due{0};
        quint64 request{0};
        bool pending{false};
    };

    [[nodiscard]] qint64 now() const;
    void ask(Followed& followed);
    void accept(const QString& key, quint64 request, const QJsonObject& reply,
                const QString& error);

    Call call_;
    std::function<qint64()> now_;
    QElapsedTimer clock_;
    QTimer* timer_;
    // In the order followed, teams first.
    QList<Followed> followed_;
    quint64 nextRequest_{0};
    bool ready_{false};
};

} // namespace faifocode::attention

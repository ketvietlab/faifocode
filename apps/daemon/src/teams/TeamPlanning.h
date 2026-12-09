#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace faifocode::daemon::teams::planning {

enum class State {
    empty,
    draft,
    waitingOwner,
    waitingReview,
    changesRequested,
    approved,
    merging,
    mergeFailed,
    merged,
};

// No plan body or provider transcript is stored here. Paths/branches are derived from the
// persisted identity, not read from a client payload or a journal string.
struct Round final {
    QString id;
    qint64 number{0};
    qint64 revision{0};
    State state{State::empty};
    QString integrationBranch;
    QString repositoryId;
    QString baseCommit;
    QString commit;
    QString worktree;
    QString startRequestId;
    qint64 startTeamRevision{-1};
    QJsonArray writeReceipts;

    [[nodiscard]] QString branch(qint64 teamId) const;
    [[nodiscard]] QString path() const;
};

[[nodiscard]] Round create(qint64 number, const QString& integrationBranch);
[[nodiscard]] QJsonObject toJson(const Round& round);
[[nodiscard]] QJsonObject summary(const Round& round, qint64 teamId);
[[nodiscard]] std::optional<Round> fromJson(const QJsonValue& value);

} // namespace faifocode::daemon::teams::planning

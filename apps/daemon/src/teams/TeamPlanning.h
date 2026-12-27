#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace faifocode::daemon::teams::planning {

inline constexpr QLatin1StringView standardWorkflow{"standard"};
inline constexpr QLatin1StringView specDrivenWorkflow{"spec_driven"};
inline constexpr QLatin1StringView workflowKey{"planning_workflow"};

[[nodiscard]] bool validWorkflow(const QJsonValue& choice);
inline constexpr QLatin1StringView sddVersionKey{"planning_sdd_version"};
inline constexpr QLatin1StringView sddHistoryKey{"check_history"};

[[nodiscard]] bool validSddVersion(const QJsonValue& workflow, const QJsonValue& version);
[[nodiscard]] bool canStartSddVersion(const QJsonValue& version);
[[nodiscard]] int sddVersion(const QJsonObject& record);
[[nodiscard]] QJsonObject sddRecordAt(const QJsonObject& record, const QJsonValue& revision);
[[nodiscard]] QJsonObject sddDetails(QJsonObject record, qint64 number);
[[nodiscard]] QJsonObject newSpecDrivenRound(const QJsonValue& version = QJsonValue::Undefined);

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
    // A scope grant is revision-specific and independent of the review verdict.
    QString scopeCommit;
    QString author;
    QString reviewer;
    QString pullRequest;
    QString reviewRequest;
    int reviewPasses{0};
    QString reviewedCommit;
    QJsonArray findings;
    QString mergeCommit;
    QString mergeError;
    QJsonObject mergeBlock;
    QJsonArray actionReceipts;
    QStringList continuingTasks;
    QJsonObject impacts;
    QString repository;

    [[nodiscard]] QString branch(qint64 teamId) const;
    [[nodiscard]] QString path() const;
};

struct PullRequest final {
    QString url;
    QString repositoryId;
    QString headRepositoryId;
    QString baseBranch;
    QString headBranch;
    QString head;
    QString state;
    QString mergeCommit;
    QString error;
    bool mergeRequested{false};
};

// Whether the pull request is in the repository and comes from that repository's own branch, not
// from a fork's branch of the same name. A fact that is missing is not a match.
[[nodiscard]] bool fromBranch(const PullRequest& fact, const QString& repositoryId,
                              const QString& branch);
[[nodiscard]] bool matchesPullRequest(const Round& round, qint64 teamId, const PullRequest& fact);
[[nodiscard]] bool matches(const Round& round, qint64 teamId, const PullRequest& fact);
[[nodiscard]] bool approved(const Round& round);
void invalidateReview(Round& round);

[[nodiscard]] Round create(qint64 number, const QString& integrationBranch);
[[nodiscard]] QJsonObject toJson(const Round& round);
[[nodiscard]] QJsonObject summary(const Round& round, qint64 teamId);
[[nodiscard]] std::optional<Round> fromJson(const QJsonValue& value);

} // namespace faifocode::daemon::teams::planning

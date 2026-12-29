#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode {

class TeamCommands;

// ADR 0114: the desktop's copy of the daemon's teams. The daemon owns every team; this cache
// reads them once (team.list), then follows team.changed and team.removed so a team created on
// another client appears without a reload. Every change goes back through the daemon.
class TeamDirectory final : public QObject {
    Q_OBJECT

  public:
    // `error` is empty on success; `result` is the daemon's payload either way.
    using Reply = std::function<void(const QJsonObject& result, const QString& error)>;
    using Transport =
        std::function<void(const QString& type, const QJsonObject& payload, Reply reply)>;

    explicit TeamDirectory(QObject* parent = nullptr);

    void setTransport(Transport transport);
    // ADR 0144: the Linux machine whose daemon owns these teams. Its paths are never resolved
    // on This Mac, and its team ids are numbered apart from every other machine's.
    void setMachine(const QString& id, const QString& name);
    [[nodiscard]] bool onMachine() const noexcept { return !machineId_.isEmpty(); }
    // A Linux machine's teams while its daemon cannot take a change: shown as last known.
    [[nodiscard]] bool isReadOnly() const noexcept { return onMachine() && !available_; }
    // Why nothing can be changed now; empty while the daemon takes requests.
    [[nodiscard]] QString unavailableReason() const;
    // A repository as the sidebar groups it, on the machine that has it.
    [[nodiscard]] QString repositoryKey(const QString& path) const;
    // Where the drafts of a team's decision answers are kept (QSettings).
    [[nodiscard]] QString decisionDraftsKey(const QString& teamId) const;
    // Only a daemon that advertises teams/1 has teams. Turning it off forgets them.
    void setAvailable(bool available);
    [[nodiscard]] bool isAvailable() const noexcept { return available_; }
    // T-23: a daemon that advertises teams.cleanup/1 removes worktrees in the background
    // (team.worktree.cleanup); without it the page removes them one request at a time.
    void setCleanupAvailable(bool available) { cleanupAvailable_ = available; }
    [[nodiscard]] bool cleanupAvailable() const noexcept { return cleanupAvailable_; }
    // teams.refresh/1: Refresh team… and Past rounds…; an older engine shows neither.
    void setRefreshSupported(bool supported) { refreshSupported_ = supported; }
    [[nodiscard]] bool refreshSupported() const noexcept { return refreshSupported_; }
    // teams.refresh_handover/1: the refresh dialog has the user read the handover first.
    void setRefreshDraftSupported(bool supported) { refreshDraftSupported_ = supported; }
    [[nodiscard]] bool refreshDraftSupported() const noexcept { return refreshDraftSupported_; }
    // teams.refresh_worktrees/1: Refresh team… lists the worktrees it may remove.
    void setRefreshWorktreesSupported(bool supported) { refreshWorktrees_ = supported; }
    [[nodiscard]] bool refreshWorktreesSupported() const noexcept { return refreshWorktrees_; }
    // teams.leader_handover/1: the leader's "Hand over to a new context…".
    [[nodiscard]] static bool leaderHandoverUnderWay(const QString& state);
    void setLeaderHandoverSupported(bool supported) { leaderHandoverSupported_ = supported; }
    [[nodiscard]] bool leaderHandoverSupported() const noexcept { return leaderHandoverSupported_; }
    // team.worktrees.list, and team.delete takes the worktrees to remove.
    void setWorktreeChoiceSupported(bool supported) { choosesWorktrees_ = supported; }
    [[nodiscard]] bool worktreeChoiceSupported() const noexcept { return choosesWorktrees_; }
    // team.delete can stop the members' conversations and delete them (delete_conversations).
    void setConversationDeletionSupported(bool supported) { deletesConversations_ = supported; }
    [[nodiscard]] bool conversationDeletionSupported() const noexcept {
        return deletesConversations_;
    }
    void setPlanningSupported(bool supported);
    [[nodiscard]] bool planningSupported() const noexcept { return planningSupported_; }
    void setPlanDocumentSupported(bool supported);
    [[nodiscard]] bool planDocumentSupported() const noexcept { return planDocumentSupported_; }
    // The engine plans by pull request (teams.planning_pr/1): the Markdown plan is read-only.
    void setPlanPullRequestSupported(bool supported);
    void setPlanningSddSupported(bool supported);
    void setPlanningSddV2Supported(bool supported);
    void setSddFollowUpSupported(bool supported) noexcept { sddFollowUpSupported_ = supported; }
    [[nodiscard]] bool sddFollowUpSupported() const noexcept { return sddFollowUpSupported_; }
    // The engine computes the planning view (teams.planning_view/1).
    void setPlanningViewSupported(bool supported);
    [[nodiscard]] bool planningViewSupported() const noexcept {
        return planPullRequestSupported_ && planningViewSupported_;
    }
    void addPlanningWorkflow(QJsonObject& payload, const QString& workflow) const;
    [[nodiscard]] bool planningSddSupported() const noexcept {
        return planPullRequestSupported_ && planningSddSupported_;
    }
    [[nodiscard]] bool planningSddV2Supported() const noexcept {
        return planningSddSupported() && planningSddV2Supported_;
    }
    [[nodiscard]] bool planPullRequestSupported() const noexcept {
        return planPullRequestSupported_;
    }
    // The engine takes and keeps each role's context limit (teams.context_limits/1). An older one
    // drops the limits of team.create without a word, so New team does not offer them there.
    void setContextLimitsSupported(bool supported);
    [[nodiscard]] bool contextLimitsSupported() const noexcept { return contextLimitsSupported_; }
    // team.create takes leader_handover_tokens (teams.leader_handover_limit/1).
    void setHandoverLimitSupported(bool supported);
    [[nodiscard]] bool handoverLimitSupported() const noexcept { return handoverLimitSupported_; }
    // The engine holds the leader to its limit only once planning is over
    // (teams.leader_limit_after_planning/1).
    void setLeaderAfterPlanningSupported(bool supported);
    [[nodiscard]] bool leaderAfterPlanningSupported() const noexcept {
        return leaderAfterPlanningSupported_;
    }
    // The engine takes max_rounds 0, Unlimited review passes (teams.review_unlimited/1). An
    // older one refuses it, so it is not offered there.
    void setReviewUnlimitedSupported(bool supported);
    [[nodiscard]] bool reviewUnlimitedSupported() const noexcept {
        return reviewUnlimitedSupported_;
    }
    // The cleanup run of a team whose summary the user closed; a later run shows its own.
    [[nodiscard]] qint64 dismissedCleanup(const QString& teamId) const {
        return dismissedCleanups_.value(teamId, 0);
    }
    void dismissCleanup(const QString& teamId, qint64 run) {
        dismissedCleanups_.insert(teamId, run);
    }
    // ADR 0115: the daemon went away. The teams last read stay, marked stale, so the sidebar
    // keeps each team's members together until the daemon is back and the list is read again.
    // Requests fail meanwhile.
    void setDisconnected();
    [[nodiscard]] bool isStale() const noexcept { return stale_; }
    // Whether teams() is all the daemon has: its list was read since it last became available.
    [[nodiscard]] bool isListed() const noexcept { return available_ && listed_; }
    // Whether the sidebar groups conversations by team: teams that are current or stale.
    [[nodiscard]] bool hasTeams() const noexcept { return available_ || stale_; }

    void refresh();
    static constexpr int firstRetryMs = 1000;
    static constexpr int longestRetryMs = 30000;
    void setFirstRetryForTesting(int milliseconds) { retryDelayMs_ = firstRetry_ = milliseconds; }
    void applyEvent(const QString& type, const QJsonObject& payload);
    // Sends a team request; a "team" in the answer updates the cache at once.
    void request(const QString& type, const QJsonObject& payload, Reply reply = {});
    // The commands the user's controls send: each shows at once that it was taken and is
    // sent once (TeamCommands.h). Shared by the team page, its dialogs and the window.
    [[nodiscard]] TeamCommands* commands();

    // Sends the user's answers, `{decision_id, answer}` each, and shows them as answered at once:
    // every read below leaves those decisions out of what waits. The ones the daemon refuses, or
    // all of them when it cannot be reached, wait again with decisionRefusal() saying why
    // (TeamDirectoryDecisions.cpp). Answers already on their way are not sent again.
    void answerDecisions(const QString& teamId, const QJsonArray& answers, Reply reply = {});
    [[nodiscard]] bool isAnswering(const QString& teamId, const QString& decisionId) const;
    // Answers on their way for longer than TeamCommands::stillWaitingMs.
    [[nodiscard]] bool answersWaitLong(const QString& teamId) const;
    // Why the last answers sent for this team were refused; empty once new ones are sent.
    [[nodiscard]] QString decisionRefusal(const QString& teamId) const {
        return decisionRefusals_.value(teamId);
    }

    [[nodiscard]] QList<QJsonObject> teams() const;
    [[nodiscard]] QList<QJsonObject> teams(const QString& repository) const;
    [[nodiscard]] QList<QJsonObject> sidebarTeams(const QString& repository) const;
    // Every team under its normalized sidebar repository, in teams() order. One pass resolves
    // each team's path once; the sidebar builds every repository group from it.
    [[nodiscard]] QHash<QString, QList<QJsonObject>> sidebarTeamsByRepository() const;
    [[nodiscard]] std::optional<QJsonObject> team(const QString& teamId) const;
    // The team a conversation (its daemon session id) belongs to.
    [[nodiscard]] std::optional<QJsonObject> teamOf(const QString& sessionId) const;

    struct PlanningProgress {
        QString text;
        bool busy{false};
    };
    [[nodiscard]] static PlanningProgress planningProgress(const QJsonObject& team);
    [[nodiscard]] static QString normalizedRepository(const QString& path);
    [[nodiscard]] static QJsonObject member(const QJsonObject& team, const QString& sessionId);
    [[nodiscard]] static int count(const QJsonObject& team, const QString& role);

  signals:
    void changed();
    void planningSupportChanged();
    void contextLimitsSupportChanged();
    void reviewUnlimitedSupportChanged();
    // T-23: the daemon says a team's cleanup of worktrees moved on; its storage is read again.
    void storageChanged(const QString& teamId);
    // A handover that was under way ended without one; the leader kept its context.
    void leaderHandoverFailed(const QString& teamName, const QString& reason);

  private:
    void checkPlanningDelivery();
    void removeTeam(const QString& id);
    void store(const QJsonObject& received);
    // Answers on their way: the decisions, and how many wait for the user without them.
    struct Answering final {
        QString command;
        QStringList decisions;
        int left{0};
    };
    void finishAnswers(const QString& teamId, const QString& command, const QJsonObject& result,
                       const QString& error);
    // `team` as the user sees it: with the answers on their way.
    [[nodiscard]] QJsonObject shown(const QJsonObject& team) const;

    Transport transport_;
    TeamCommands* commands_{nullptr};
    QString machineId_;
    QString machineName_;
    bool available_{false};
    bool stale_{false};
    bool listed_{false};
    // The daemon answered and does not have teams, unlike one that is away.
    bool unsupported_{false};
    bool cleanupAvailable_{false};
    bool refreshSupported_{false};
    bool refreshDraftSupported_{false};
    bool leaderHandoverSupported_{false};
    bool deletesConversations_{false};
    bool choosesWorktrees_{false};
    bool refreshWorktrees_{false};
    bool planningSupported_{false};
    bool planDocumentSupported_{false};
    bool planPullRequestSupported_{false};
    bool planningSddSupported_{false};
    bool planningViewSupported_{false};
    bool planningSddV2Supported_{false};
    bool sddFollowUpSupported_{false};
    bool contextLimitsSupported_{false};
    bool handoverLimitSupported_{false};
    bool reviewUnlimitedSupported_{false};
    bool leaderAfterPlanningSupported_{false};
    QHash<QString, qint64> dismissedCleanups_;
    // A list that failed is asked for again, later each time: the daemon may still be
    // starting, and without the list the sidebar would show a team's members as loose
    // conversations until something else changed.
    int retryDelayMs_{firstRetryMs};
    int listRequest_{0};
    int firstRetry_{firstRetryMs};
    // As the daemon last said; what is read goes through shown().
    QHash<QString, QJsonObject> teams_;
    QHash<QString, QList<Answering>> answering_;
    QHash<QString, QString> decisionRefusals_;
    bool planningPollScheduled_{false};
    QSet<QString> planningRequests_;
};

} // namespace faifocode

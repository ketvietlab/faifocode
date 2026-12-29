// ADR 2026-12-28: a team refresh closes a round. Done work moves off the board, developers
// and reviewers start new contexts, and the leader hands over to one (ADR 2026-12-29).
#include "teams/LeaderHandover.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamPlanningView.h"
#include "teams/TeamRounds.h"
#include "teams/TeamRules.h"

#include "storage/LocalJournal.h"

#include <QJsonDocument>

#include <algorithm>
#include <limits>

namespace faifocode::daemon::teams {
namespace {

// Both bounds of a page: well under what an answer to a paired device may hold (ADR 0115).
constexpr int maximumRoundPage = 50;
constexpr qsizetype maximumRoundPageBytes = 256 * 1024;
constexpr qsizetype maximumStayingListed = 50;

bool refreshes(const Member& member) {
    return member.role == role::developer || member.role == role::reviewer;
}

QJsonObject blocker(const QString& kind, const QString& taskId = {},
                    const QString& sessionId = {}) {
    QJsonObject json{{QStringLiteral("kind"), kind}};
    if (!taskId.isEmpty())
        json.insert(QStringLiteral("task_id"), taskId);
    if (!sessionId.isEmpty())
        json.insert(QStringLiteral("session_id"), sessionId);
    return json;
}

QJsonObject header(const TeamRoundRecord& round) {
    return {{QStringLiteral("round"), round.round},
            {QStringLiteral("started_at"), round.startedAt},
            {QStringLiteral("refreshed_at"), round.closedAt},
            {QStringLiteral("tasks"), round.tasks},
            {QStringLiteral("decisions"), round.decisions},
            {QStringLiteral("history_deleted"), round.historyDeleted}};
}

// Adds rows to a page until one of its bounds is reached.
class Page final {
  public:
    explicit Page(const int limit)
        : limit_(std::clamp(limit <= 0 ? maximumRoundPage : limit, 1, maximumRoundPage)) {}
    [[nodiscard]] int limit() const { return limit_; }
    // False when the row belongs to the next page; `cursor` is what reads on from this one.
    bool add(const QJsonObject& row, const qint64 cursor) {
        const qsizetype bytes = QJsonDocument(row).toJson(QJsonDocument::Compact).size();
        if (rows_.size() >= limit_ ||
            (!rows_.isEmpty() && bytes_ + bytes > maximumRoundPageBytes)) {
            more_ = true;
            return false;
        }
        bytes_ += bytes;
        next_ = cursor;
        rows_.append(row);
        return true;
    }
    void write(QJsonObject& answer, const QString& key) const {
        answer.insert(key, rows_);
        answer.insert(QStringLiteral("has_more"), more_);
        if (more_)
            answer.insert(QStringLiteral("next_before"), next_);
    }

  private:
    int limit_;
    qsizetype bytes_{0};
    qint64 next_{0};
    bool more_{false};
    QJsonArray rows_;
};

} // namespace

QJsonArray TeamCoordinator::refreshBlockers(const qint64 teamId) const {
    QJsonArray blockers;
    const Team* team = this->team(teamId);
    if (!team)
        return blockers;
    for (const Task& task : team->tasks) {
        if (task.state == state::inProgress)
            blockers.append(blocker(QStringLiteral("task_in_progress"), task.id));
        else if (task.state == state::inReview)
            blockers.append(blocker(QStringLiteral("task_in_review"), task.id));
    }
    // What an open draft itself keeps queued waits for the new round (ADR 2026-12-29).
    const bool holding = handover::isDraft(team->leaderHandover) || refreshing_.contains(teamId);
    bool pending = holding || !team->held.isEmpty() || !team->outbox.isEmpty();
    if (pending && !holding)
        blockers.append(blocker(QStringLiteral("messages_pending")));
    for (const Member& member : team->members) {
        const auto conversation = host_->teamConversation(member.sessionId);
        if (!conversation)
            continue;
        if (conversation->runState == QStringLiteral("waiting_for_input"))
            blockers.append(
                blocker(QStringLiteral("member_waiting_approval"), {}, member.sessionId));
        else if (!conversation->idle)
            blockers.append(blocker(QStringLiteral("member_running"), {}, member.sessionId));
        if (conversation->backgroundJobs)
            blockers.append(blocker(QStringLiteral("background_job"), {}, member.sessionId));
        if (!pending && !journal_
                             ->agentMessagesTo(member.sessionId, conversation->generation,
                                               {QStringLiteral("queued"), QStringLiteral("held"),
                                                QStringLiteral("releasing")})
                             .isEmpty())
            blockers.append(blocker(QStringLiteral("messages_pending"), {}, member.sessionId));
    }
    if (team->planningPullRequestOpen() || host_->planMergeRunning(teamId))
        blockers.append(blocker(QStringLiteral("plan_merging")));
    const auto run = cleanups_.constFind(teamId);
    const bool cleaning =
        (run != cleanups_.cend() && (!run->removing.isEmpty() || !run->waiting.isEmpty())) ||
        std::ranges::any_of(
            placeCleanups_,
            [teamId](const PlaceCleanup& cleanup) { return cleanup.teamId == teamId; }) ||
        std::ranges::any_of(team->tasks, [this](const Task& task) {
            return !task.worktree.isEmpty() && worktreeRemovals_.contains(task.worktree);
        });
    if (cleaning)
        blockers.append(blocker(QStringLiteral("worktree_cleanup")));
    // Only local rows: a provider thread that cannot be deleted yet must not block for ever.
    if (std::ranges::any_of(journal_->historyCutStatus(teamId),
                            [](const HistoryCutStatus& cut) { return !cut.providerOnly; }))
        blockers.append(blocker(QStringLiteral("history_deletion_running")));
    return blockers;
}

QJsonObject TeamCoordinator::refreshState(const qint64 teamId) const {
    const Team* team = this->team(teamId);
    if (!team)
        return {};
    const rounds::Split split = rounds::split(*team);
    const QJsonArray blockers = refreshBlockers(teamId);
    const auto closed = journal_->teamRounds(teamId, 0, 1);
    QJsonArray staying;
    for (const auto& [id, reason] : split.stayingTasks) {
        if (staying.size() >= maximumStayingListed)
            break;
        staying.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("reason"), reason}});
    }
    QJsonObject state{{QStringLiteral("round"), closed.isEmpty() ? 0 : closed.first().round},
                      {QStringLiteral("available"), blockers.isEmpty()},
                      {QStringLiteral("blockers"), blockers},
                      {QStringLiteral("archive"),
                       QJsonObject{{QStringLiteral("tasks"), split.tasks.size()},
                                   {QStringLiteral("decisions"), split.decisions.size()}}},
                      {QStringLiteral("stay"),
                       QJsonObject{{QStringLiteral("tasks"), staying},
                                   {QStringLiteral("tasks_total"), split.stayingTasks.size()},
                                   {QStringLiteral("decisions"), split.next.decisions.size()}}},
                      {QStringLiteral("fresh_members"),
                       QJsonObject{{QStringLiteral("developers"), team->count(role::developer)},
                                   {QStringLiteral("reviewers"), team->count(role::reviewer)}}}};
    // Present only while something is left of an earlier delete.
    if (const auto cuts = journal_->historyCutStatus(teamId); !cuts.isEmpty()) {
        QJsonArray sessions;
        for (const HistoryCutStatus& cut : cuts) {
            if (sessions.size() >= maximumStayingListed)
                break;
            sessions.append(QJsonObject{
                {QStringLiteral("session_id"), cut.sessionId},
                {QStringLiteral("reason"),
                 cut.providerOnly ? QStringLiteral("provider") : QStringLiteral("draining")}});
        }
        state.insert(QStringLiteral("history_deletion"),
                     QJsonObject{{QStringLiteral("sessions_total"), cuts.size()},
                                 {QStringLiteral("sessions"), sessions}});
    }
    return state;
}

TeamCoordinator::Refreshed TeamCoordinator::refreshRefusal(const qint64 teamId,
                                                           const qint64 expectedRevision,
                                                           const QJsonObject& chosen) const {
    const Team* team = this->team(teamId);
    if (!team)
        return {.result = {.error = TeamError{QStringLiteral("team_not_found"),
                                              QStringLiteral("The team no longer exists.")}}};
    if (!sawTeam(*team, expectedRevision))
        return {.result = {.error = TeamError{QStringLiteral("stale_team"),
                                              QStringLiteral("The team changed meanwhile. Look "
                                                             "at it again.")}}};
    const bool draft = handover::isDraft(team->leaderHandover);
    const QString draftState = team->leaderHandover.value(QStringLiteral("state")).toString();
    QJsonArray blockers = refreshBlockers(teamId);
    if (draft && (draftState == handover::requested || draftState == handover::writing))
        blockers.append(
            blocker(QStringLiteral("handover_writing"), {},
                    team->leaderHandover.value(QStringLiteral("session_id")).toString()));
    if (!blockers.isEmpty())
        return {.result = {.error = TeamError{QStringLiteral("team_busy"),
                                              QStringLiteral("The team is still working.")}},
                .blockers = blockers};
    const bool drafted = draft && draftState == handover::drafted;
    if (!chosen.isEmpty()) {
        if (!draft)
            return {
                .result = {.error = TeamError{QStringLiteral("draft_not_found"),
                                              QStringLiteral("There is no such handover draft.")}}};
        if (!drafted ||
            chosen.value(QStringLiteral("draft_id")).toString() !=
                team->leaderHandover.value(QStringLiteral("draft_id")).toString() ||
            chosen.value(QStringLiteral("revision")).toInteger(-1) !=
                team->leaderHandover.value(QStringLiteral("revision")).toInteger())
            return {.result = {.error = TeamError{
                                   QStringLiteral("stale_draft"),
                                   QStringLiteral("The handover changed. Read it again.")}}};
    }
    return {.result = {.error = std::nullopt, .teamId = teamId}};
}

TeamCoordinator::Refreshed TeamCoordinator::refresh(const qint64 teamId,
                                                    const qint64 expectedRevision,
                                                    const QString& actor, const bool deleteHistory,
                                                    const RefreshWrites& writes,
                                                    const QJsonObject& chosen) {
    if (auto refused = refreshRefusal(teamId, expectedRevision, chosen); !refused.result.ok())
        return refused;
    Team* team = mutableTeam(teamId);
    const bool draft = handover::isDraft(team->leaderHandover);
    const bool drafted = draft && team->leaderHandover.value(QStringLiteral("state")).toString() ==
                                      handover::drafted;

    const Team before = *team;
    rounds::Split split = rounds::split(before);
    const auto closed = journal_->teamRounds(teamId, 0, 1);
    const TeamRoundRecord round{.teamId = teamId,
                                .round = closed.isEmpty() ? 1 : closed.first().round + 1,
                                .startedAt =
                                    closed.isEmpty() ? before.createdAt : closed.first().closedAt,
                                .closedAt = nowIso(),
                                .actor = actor,
                                .teamRevision = before.revision,
                                .updatesThrough = journal_->newestTeamUpdate(teamId),
                                .tasks = static_cast<int>(split.tasks.size()),
                                .decisions = static_cast<int>(split.decisions.size()),
                                .historyDeleted = deleteHistory};
    QList<TeamRoundItem> items;
    for (const Task& task : std::as_const(split.tasks))
        items.append({.teamId = teamId,
                      .round = round.round,
                      .kind = QStringLiteral("task"),
                      .number = rounds::number(task.id),
                      .itemId = task.id,
                      .document = toJson(task),
                      .placesLeft = rounds::placesLeft(task)});
    for (const Decision& decision : std::as_const(split.decisions))
        items.append({.teamId = teamId,
                      .round = round.round,
                      .kind = QStringLiteral("decision"),
                      .number = rounds::number(decision.id),
                      .itemId = decision.id,
                      .document = toJson(decision)});

    QStringList fresh;
    QHash<QString, QString> notes;
    for (const Member& member : before.members) {
        if (refreshes(member)) {
            fresh.append(member.sessionId);
            split.next.contexts.remove(member.sessionId);
            notes.insert(member.sessionId,
                         QStringLiteral("The team started a new round: earlier tasks and chat are "
                                        "closed. Read team_get before you act."));
        } else if (member.role == role::leader) {
            notes.insert(member.sessionId,
                         QStringLiteral("The team's board moved to round %1. Done tasks and closed "
                                        "decisions are archived, and Updates before now belong to "
                                        "the earlier round. team_tasks task_id=<id> still reads an "
                                        "archived task.")
                             .arg(round.round + 1));
        }
    }

    // The leader goes to a new context with the new round, in the same transaction: with the
    // note the user read, or by writing one after it.
    QJsonObject reviewed;
    if (drafted) {
        reviewed = roundHandover(
            split.next, before.leaderHandover.value(QStringLiteral("note")).toString(),
            before.leaderHandover.value(QStringLiteral("written_by")).toString(),
            before.leaderHandover.value(QStringLiteral("edited")).toBool());
        split.next.leaderHandover.insert(QStringLiteral("state"), handover::deliver);
        split.next.leaderHandover.insert(QStringLiteral("round"), round.round);
        split.next.leaderHandover.remove(QStringLiteral("turn"));
    } else {
        // A failed draft gives way to the handover after the refresh.
        if (draft)
            split.next.leaderHandover = {};
        if (stageLeaderHandover(split.next, handover::fromTeamRefresh))
            split.next.leaderHandover.insert(QStringLiteral("round"), round.round);
    }
    *team = split.next;
    const QList<Update> updates{
        {.kind = QStringLiteral("refreshed"),
         .text = say(team->language,
                     QT_TRANSLATE_NOOP("Team", "The team was refreshed: round %1 is closed."))
                     .arg(round.round),
         .taskId = {},
         .actionable = false,
         .data = {{QStringLiteral("round"), round.round}}}};
    const auto within = [&](QString* error) {
        if (!journal_->writeTeamRound(round, items, error))
            return false;
        if (round.updatesThrough > 0 &&
            !journal_->markTeamUpdatesDigested(teamId, round.updatesThrough)) {
            *error = journal_->errorString();
            return false;
        }
        for (auto note = notes.cbegin(); note != notes.cend(); ++note)
            if (!journal_->writeTeamRoundNote(teamId, note.key(), note.value(), error))
                return false;
        if (drafted && !journal_->writeTeamRoundHandover(teamId, round.round, reviewed, error))
            return false;
        return !writes || writes(*team, round.round, round.tasks, fresh, error);
    };
    if (auto refused = commit(*team, before, actor, updates, false, within, split.tasks))
        return {.result = {.error = refused}};
    for (const Member& member : before.members)
        cancelWait(member.sessionId);
    stalls_.remove(teamId);
    return {.result = {.error = std::nullopt, .teamId = teamId},
            .round = round.round,
            .tasks = round.tasks,
            .members = fresh};
}

QJsonObject TeamCoordinator::roundsJson(const qint64 teamId, const qint64 before,
                                        const int limit) const {
    const int size = std::clamp(limit <= 0 ? 20 : limit, 1, maximumRoundPage);
    auto found = journal_->teamRounds(teamId, before, size + 1);
    const bool more = found.size() > size;
    if (more)
        found.removeLast();
    QJsonArray list;
    for (const TeamRoundRecord& round : std::as_const(found)) {
        QJsonObject entry = header(round);
        entry.insert(QStringLiteral("has_handover"),
                     journal_->teamRoundHandover(teamId, round.round).has_value());
        list.append(entry);
    }
    return {{QStringLiteral("rounds"), list}, {QStringLiteral("has_more"), more}};
}

std::optional<QJsonObject> TeamCoordinator::roundJson(const qint64 teamId, const qint64 number,
                                                      const QString& section, const qint64 before,
                                                      const int limit) const {
    const auto round = journal_->teamRound(teamId, number);
    if (!round)
        return std::nullopt;
    QJsonObject answer{{QStringLiteral("round"), header(*round)},
                       {QStringLiteral("section"), section}};
    if (const auto handover = journal_->teamRoundHandover(teamId, number))
        answer.insert(QStringLiteral("handover"), *handover);
    Page page(limit);
    if (section == QStringLiteral("updates")) {
        const auto previous = journal_->teamRound(teamId, number - 1);
        const qint64 floor = previous ? previous->updatesThrough : 0;
        const qint64 end = round->updatesThrough + 1;
        if (round->updatesThrough > 0)
            for (const TeamUpdateRecord& update : journal_->teamUpdates(
                     teamId, false, page.limit() + 1, before > 0 ? std::min(before, end) : end)) {
                if (update.id <= floor ||
                    !page.add({{QStringLiteral("id"), update.id},
                               {QStringLiteral("at"), update.at},
                               {QStringLiteral("actor"), update.actor},
                               {QStringLiteral("kind"), update.kind},
                               {QStringLiteral("task_id"), update.taskId},
                               {QStringLiteral("text"), boundedText(update.text)},
                               {QStringLiteral("data"), boundedData(update.data)},
                               {QStringLiteral("actionable"), update.actionable}},
                              update.id))
                    break;
            }
    } else {
        const bool tasks = section == QStringLiteral("tasks");
        const auto* current = tasks ? team(teamId) : nullptr;
        for (const TeamRoundItem& item : journal_->teamRoundItems(
                 teamId, number, tasks ? QStringLiteral("task") : QStringLiteral("decision"),
                 before, page.limit() + 1)) {
            auto row = tasks ? summaryJson(archivedTaskFromJson(item.document)) : item.document;
            if (current) {
                const auto planningRound = planning_view::taskRound(*current, item.itemId);
                if (planningRound > 0)
                    row.insert("planning_round", planningRound);
            }
            if (!page.add(row, item.number))
                break;
        }
    }
    page.write(answer, section);
    return answer;
}

std::optional<std::pair<Task, qint64>> TeamCoordinator::archivedTask(const qint64 teamId,
                                                                     const QString& taskId) const {
    const auto item = journal_->teamRoundItem(teamId, QStringLiteral("task"), taskId);
    if (!item)
        return std::nullopt;
    return std::pair{archivedTaskFromJson(item->document), item->round};
}

void TeamCoordinator::loadArchivedDependencies(Team& team, const QSet<QString>& archiving) const {
    QSet<QString> missing;
    for (const auto& task : std::as_const(team.tasks))
        for (const auto& dependency : task.dependsOn)
            if (!std::as_const(team).task(dependency))
                missing.insert(dependency);
    team.archivedDoneDependencies.clear();
    for (const auto& dependency : missing)
        if (archiving.contains(dependency) || archivedTaskState(team.id, dependency) == state::done)
            team.archivedDoneDependencies.insert(dependency);
}

QString TeamCoordinator::archivedTaskState(const qint64 teamId, const QString& taskId) const {
    const auto item = journal_->teamRoundItem(teamId, QStringLiteral("task"), taskId);
    return item ? item->document.value("state").toString() : QString{};
}

std::optional<TeamError> TeamCoordinator::archivedRefusal(const qint64 teamId,
                                                          const QStringList& taskIds) const {
    const Team* team = this->team(teamId);
    if (!team)
        return std::nullopt;
    for (const QString& id : taskIds) {
        if (id.isEmpty() || team->task(id))
            continue;
        if (const auto archived = archivedTask(teamId, id))
            return TeamError{QStringLiteral("task_archived"),
                             QStringLiteral("%1 was archived in round %2; it is read only.")
                                 .arg(id)
                                 .arg(archived->second)};
    }
    return std::nullopt;
}

} // namespace faifocode::daemon::teams

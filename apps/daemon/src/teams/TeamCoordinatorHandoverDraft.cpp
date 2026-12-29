// ADR 2026-12-29 (refresh handover draft): the note the leader writes, and the user reads and
// edits, before a team refresh. It is the leader_handover record with its own source; the
// team takes no work while it is open.
#include "teams/LeaderHandover.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRounds.h"

#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QUuid>

namespace faifocode::daemon::teams {
namespace {

constexpr int maximumBoardRows = 40;
constexpr qsizetype maximumBoardTitle = 200;
constexpr qsizetype maximumBoardOwner = 80;

// Cut between characters, so the answers stay within their sizes.
QString cut(const QString& text, qsizetype length) {
    if (text.size() <= length)
        return text;
    if (text.at(length - 1).isHighSurrogate())
        --length;
    return text.left(length);
}

QString field(const QJsonObject& record, const char* name) {
    return record.value(QLatin1String(name)).toString();
}

TeamCoordinator::DraftResult refused(const char* code, const char* message) {
    return {
        .result = {.error = TeamError{QString::fromLatin1(code), QString::fromLatin1(message)}}};
}

} // namespace

bool TeamCoordinator::sawTeam(const Team& team, const qint64 expectedRevision) {
    if (team.revision == expectedRevision)
        return true;
    const QJsonObject& record = team.leaderHandover;
    return handover::isDraft(record) &&
           record.value(QStringLiteral("quiet_to")).toInteger() == team.revision &&
           expectedRevision >= record.value(QStringLiteral("quiet_since")).toInteger() &&
           expectedRevision < team.revision;
}

void TeamCoordinator::stampDraft(Team& team, const Team& before) {
    if (!handover::isDraft(team.leaderHandover) || team.leaderHandover == before.leaderHandover)
        return;
    const bool quiet =
        handover::isDraft(before.leaderHandover) &&
        before.leaderHandover.value(QStringLiteral("quiet_to")).toInteger() == before.revision;
    team.leaderHandover.insert(
        QStringLiteral("quiet_since"),
        quiet ? before.leaderHandover.value(QStringLiteral("quiet_since")).toInteger()
              : before.revision);
    team.leaderHandover.insert(QStringLiteral("quiet_to"), team.revision);
}

bool TeamCoordinator::heldForDraft(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    if (team && refreshing_.contains(team->id))
        return true;
    if (!team || !handover::isDraft(team->leaderHandover))
        return false;
    // A draft of a leader that is gone holds nothing.
    const Member* leader = team->memberWithRole(role::leader);
    return leader && leader->sessionId == field(team->leaderHandover, "session_id");
}

QJsonObject TeamCoordinator::boardPreview(const Team& team) const {
    QJsonArray tasks;
    QJsonArray decisions;
    int openTasks = 0;
    int openDecisions = 0;
    for (const Task& task : team.tasks) {
        if (task.state == state::done || ++openTasks > maximumBoardRows)
            continue;
        const Member* owner = team.member(task.owner);
        tasks.append(QJsonObject{
            {QStringLiteral("id"), task.id},
            {QStringLiteral("title"), cut(task.title, maximumBoardTitle)},
            {QStringLiteral("state"), task.state},
            {QStringLiteral("owner"), owner ? cut(owner->name, maximumBoardOwner) : QString()}});
    }
    for (const Decision& decision : team.decisions) {
        if (decision.state != QStringLiteral("open") || ++openDecisions > maximumBoardRows)
            continue;
        decisions.append(
            QJsonObject{{QStringLiteral("id"), decision.id},
                        {QStringLiteral("title"), cut(decision.question, maximumBoardTitle)}});
    }
    return {{QStringLiteral("tasks"), tasks},
            {QStringLiteral("decisions"), decisions},
            {QStringLiteral("tasks_total"), openTasks},
            {QStringLiteral("decisions_total"), openDecisions}};
}

QJsonObject TeamCoordinator::roundHandover(const Team& team, const QString& note,
                                           const QString& writtenBy, const bool edited) const {
    return {{QStringLiteral("note"), note},
            {QStringLiteral("written_by"), writtenBy},
            {QStringLiteral("edited"), edited},
            {QStringLiteral("board"), boardPreview(team)}};
}

TeamCoordinator::DraftResult TeamCoordinator::prepareDraft(const qint64 teamId,
                                                           const qint64 expectedRevision) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return refused("team_not_found", "The team no longer exists.");
    if (!sawTeam(*team, expectedRevision))
        return refused("stale_team", "The team changed meanwhile. Look at it again.");
    const bool draft = handover::isDraft(team->leaderHandover);
    const QString current = field(team->leaderHandover, "state");
    // Only a draft that failed is asked again.
    if (handover::underWay(current))
        return refused("handover_pending", "The leader is already handing over.");
    // The note of the last refresh waits for the leader's first turn of this round.
    if (current == handover::deliver)
        return refused("handover_pending", "The leader has not received the last handover yet.");
    const Member* leader = team->memberWithRole(role::leader);
    if (!leader)
        return refused("team_not_found", "The team has no leader.");
    if (const QJsonArray blockers = refreshBlockers(teamId); !blockers.isEmpty()) {
        DraftResult busy = refused("team_busy", "The team is still working.");
        busy.blockers = blockers;
        return busy;
    }
    const Team before = *team;
    QJsonObject record{
        {QStringLiteral("state"), handover::requested},
        {QStringLiteral("source"), handover::fromRefreshDraft},
        {QStringLiteral("session_id"), leader->sessionId},
        {QStringLiteral("draft_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("revision"), 0},
        {QStringLiteral("written_by"), QStringLiteral("none")},
        {QStringLiteral("edited"), false},
        {QStringLiteral("started_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    if (!host_->holdsContext(leader->sessionId)) {
        record.insert(QStringLiteral("state"), handover::failed);
        record.insert(QStringLiteral("error_code"), QStringLiteral("no_context"));
        record.insert(QStringLiteral("error"),
                      QStringLiteral("The leader has no context to hand over yet."));
    }
    // A retry keeps counting the quiet revisions of the draft it replaces.
    if (draft)
        for (const char* key : {"quiet_since", "quiet_to"})
            record.insert(QLatin1String(key), before.leaderHandover.value(QLatin1String(key)));
    team->leaderHandover = record;
    if (auto failure = commit(*team, before, QStringLiteral("user"), {}))
        return {.result = {.error = failure}};
    return {.result = {.teamId = teamId}};
}

std::optional<QJsonObject> TeamCoordinator::draftJson(const qint64 teamId) const {
    const Team* team = this->team(teamId);
    if (!team || !handover::isDraft(team->leaderHandover))
        return std::nullopt;
    return QJsonObject{
        {QStringLiteral("draft"), handover::draftView(team->leaderHandover)},
        {QStringLiteral("note"), field(team->leaderHandover, "note")},
        {QStringLiteral("written_note"), field(team->leaderHandover, "written_note")},
        {QStringLiteral("board"), boardPreview(rounds::split(*team).next)}};
}

TeamCoordinator::DraftResult TeamCoordinator::saveDraft(const qint64 teamId, const QString& draftId,
                                                        const qint64 revision,
                                                        const QString& note) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return refused("team_not_found", "The team no longer exists.");
    if (!handover::isDraft(team->leaderHandover) ||
        field(team->leaderHandover, "draft_id") != draftId)
        return refused("draft_not_found", "There is no such handover draft.");
    const QString current = field(team->leaderHandover, "state");
    if (current == handover::requested || current == handover::writing)
        return refused("draft_writing", "The leader is still writing.");
    if (team->leaderHandover.value(QStringLiteral("revision")).toInteger() != revision)
        return refused("stale_draft", "The handover changed. Read it again.");
    if (note.toUtf8().size() > handover::maximumNoteBytes)
        return refused("note_too_large", "The handover is longer than 16 KiB.");
    const Team before = *team;
    QJsonObject& record = team->leaderHandover;
    record.insert(QStringLiteral("state"), handover::drafted);
    record.insert(QStringLiteral("note"), note);
    record.insert(QStringLiteral("revision"), revision + 1);
    const bool fromLeader = !field(record, "written_note").isEmpty();
    record.insert(QStringLiteral("edited"), note != field(record, "written_note"));
    record.insert(QStringLiteral("written_by"), fromLeader       ? QStringLiteral("leader")
                                                : note.isEmpty() ? QStringLiteral("none")
                                                                 : QStringLiteral("user"));
    record.remove(QStringLiteral("error"));
    record.remove(QStringLiteral("error_code"));
    record.remove(QStringLiteral("turn"));
    if (auto failure = commit(*team, before, QStringLiteral("user"), {}))
        return {.result = {.error = failure}};
    return {.result = {.teamId = teamId}};
}

TeamCoordinator::DraftResult TeamCoordinator::discardDraft(const qint64 teamId,
                                                           const QString& draftId) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return refused("team_not_found", "The team no longer exists.");
    if (!handover::isDraft(team->leaderHandover) ||
        field(team->leaderHandover, "draft_id") != draftId)
        return refused("draft_not_found", "There is no such handover draft.");
    const QString stopped = field(team->leaderHandover, "state") == handover::writing
                                ? field(team->leaderHandover, "session_id")
                                : QString();
    const Team before = *team;
    team->leaderHandover = {};
    if (auto failure = commit(*team, before, QStringLiteral("user"), {}))
        return {.result = {.error = failure}};
    unstoredHandovers_.remove(teamId);
    return {.result = {.teamId = teamId}, .stopped = stopped};
}

} // namespace faifocode::daemon::teams

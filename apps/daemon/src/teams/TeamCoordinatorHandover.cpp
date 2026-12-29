// ADR 2026-12-29: the leader hands over to a new context when a handover is requested: by the
// user, or with a team refresh. Automatic context resets still never touch the leader (ADR
// 2026-11-25).
#include "teams/LeaderHandover.h"
#include "teams/TeamCoordinator.h"

#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QStringList>

namespace faifocode::daemon::teams {
namespace {

constexpr int maximumBriefedTasks = 40;

QString field(const Team& team, const char* name) {
    return team.leaderHandover.value(QLatin1String(name)).toString();
}

// The record is about the leader the team has now.
bool isAbout(const Team* team, const QString& sessionId) {
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    return leader && leader->sessionId == sessionId && field(*team, "session_id") == sessionId;
}

QString cutToBytes(const QString& note) {
    const QByteArray bytes = note.toUtf8();
    if (bytes.size() <= handover::maximumNoteBytes)
        return note;
    qsizetype keep = handover::maximumNoteBytes;
    while (keep > 0 && (static_cast<uchar>(bytes.at(keep)) & 0xC0) == 0x80)
        --keep;
    return QString::fromUtf8(bytes.first(keep));
}

} // namespace

bool TeamCoordinator::stageLeaderHandover(Team& team, const QString& source) const {
    const Member* leader = team.memberWithRole(role::leader);
    if (!leader || !host_->holdsContext(leader->sessionId) ||
        handover::underWay(field(team, "state")))
        return false;
    team.leaderHandover = {
        {QStringLiteral("state"), handover::requested},
        {QStringLiteral("source"), source},
        {QStringLiteral("session_id"), leader->sessionId},
        {QStringLiteral("requested_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    // Whoever asked, this handover answers a compaction still waiting to be acted on.
    team.leaderCompaction = {};
    return true;
}

TeamResult TeamCoordinator::requestLeaderHandover(const qint64 teamId, const QString& source) {
    const auto refused = [](const char* code, const char* message) {
        return TeamResult{.error =
                              TeamError{QString::fromLatin1(code), QString::fromLatin1(message)}};
    };
    Team* team = mutableTeam(teamId);
    if (!team)
        return refused("team_not_found", "The team no longer exists.");
    if (handover::underWay(field(*team, "state")) || handover::isDraft(team->leaderHandover))
        return refused("handover_pending", "The leader is already handing over.");
    const Team before = *team;
    if (!stageLeaderHandover(*team, source))
        return refused("no_context", "The leader has no context to hand over yet.");
    if (auto failure = commit(
            *team, before,
            source == handover::fromUser ? QStringLiteral("user") : QStringLiteral("daemon"), {}))
        return {.error = failure};
    return {.teamId = teamId};
}

QString TeamCoordinator::handoverState(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    return isAbout(team, sessionId) ? field(*team, "state") : QString();
}

qint64 TeamCoordinator::handoverTurn(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    return isAbout(team, sessionId) ? team->leaderHandover.value(QStringLiteral("turn")).toInteger()
                                    : 0;
}

bool TeamCoordinator::handoverStarting(const QString& sessionId, const qint64 turnSequence) {
    Team* team = mutableTeamOf(sessionId);
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::requested)
        return false;
    const Team before = *team;
    team->leaderHandover.insert(QStringLiteral("state"), handover::writing);
    team->leaderHandover.insert(QStringLiteral("turn"), turnSequence);
    return !commit(*team, before, QStringLiteral("daemon"), {});
}

void TeamCoordinator::handoverDeferred(const QString& sessionId) {
    Team* team = mutableTeamOf(sessionId);
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::writing)
        return;
    if (unstoredHandovers_.contains(team->id))
        return;
    QJsonObject next = team->leaderHandover;
    next.insert(QStringLiteral("state"), handover::requested);
    next.remove(QStringLiteral("turn"));
    storeHandover(*team, next);
}

TeamResult TeamCoordinator::writeHandoverNote(const QString& sessionId, const QString& note) {
    const auto refused = [](const char* code, const char* message) {
        return TeamResult{.error =
                              TeamError{QString::fromLatin1(code), QString::fromLatin1(message)}};
    };
    Team* team = mutableTeamOf(sessionId);
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::writing)
        return refused("no_handover", "No handover was asked of you.");
    if (note.trimmed().isEmpty())
        return refused("invalid_payload", "Write the handover in note.");
    const Team before = *team;
    team->leaderHandover.insert(QStringLiteral("note"), cutToBytes(note.trimmed()));
    if (auto failure = commit(*team, before, sessionId, {}))
        return {.error = failure};
    return {.teamId = team->id};
}

void TeamCoordinator::handoverTurnEnded(const QString& sessionId, const bool succeeded,
                                        const QString& failure, const QString& code) {
    Team* team = mutableTeamOf(sessionId);
    // A turn ends once: what it decided stays while it cannot be stored.
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::writing ||
        unstoredHandovers_.contains(team->id))
        return;
    if (!succeeded) {
        handoverFailed(sessionId, failure, code);
        return;
    }
    if (field(*team, "note").isEmpty()) {
        handoverFailed(sessionId,
                       QStringLiteral("The leader ended its turn without writing the "
                                      "handover."),
                       QStringLiteral("no_note"));
        return;
    }
    storeHandover(*team, finishedNote(team->leaderHandover));
}

void TeamCoordinator::handoverFailed(const QString& sessionId, const QString& failure,
                                     const QString& code) {
    Team* team = mutableTeamOf(sessionId);
    if (!team || field(*team, "session_id") != sessionId ||
        !handover::underWay(field(*team, "state")))
        return;
    if (unstoredHandovers_.contains(team->id))
        return;
    QJsonObject next = team->leaderHandover;
    next.insert(QStringLiteral("state"), handover::failed);
    next.insert(QStringLiteral("error"), boundedText(failure));
    next.remove(QStringLiteral("note"));
    if (handover::isDraft(next))
        next.insert(QStringLiteral("error_code"),
                    code.isEmpty() ? QStringLiteral("turn_failed") : code);
    storeHandover(*team, next);
}

bool TeamCoordinator::storeHandover(Team& team, const QJsonObject& next) {
    const qint64 teamId = team.id;
    const Team before = team;
    team.leaderHandover = next;
    if (commit(team, before, QStringLiteral("daemon"), {})) {
        qWarning("Unable to store a step of a leader's handover.");
        unstoredHandovers_.insert(teamId, next);
        return false;
    }
    unstoredHandovers_.remove(teamId);
    return true;
}

bool TeamCoordinator::handoverUnstored(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    return isAbout(team, sessionId) && unstoredHandovers_.contains(team->id);
}

bool TeamCoordinator::storePendingHandover(const QString& sessionId) {
    Team* team = mutableTeamOf(sessionId);
    return handoverUnstored(sessionId) && team &&
           storeHandover(*team, unstoredHandovers_.value(team->id));
}

bool TeamCoordinator::completeHandover(const QString& sessionId,
                                       const std::function<bool(QString*)>& writes) {
    Team* team = mutableTeamOf(sessionId);
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::ready)
        return false;
    const Team before = *team;
    team->leaderHandover.insert(QStringLiteral("state"), handover::deliver);
    const qint64 round = team->leaderHandover.value(QStringLiteral("round")).toInteger();
    const auto stored = [&](QString* error) {
        // A refresh without a draft: its round keeps the note the leader wrote after it.
        if (round > 0 &&
            !journal_->writeTeamRoundHandover(
                team->id, round,
                roundHandover(*team, field(*team, "note"), QStringLiteral("leader"), false), error))
            return false;
        return !writes || writes(error);
    };
    return !commit(*team, before, QStringLiteral("daemon"), {}, false, stored);
}

QString TeamCoordinator::handoverOpening(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::deliver)
        return {};
    QStringList open;
    int more = 0;
    for (const Task& task : team->tasks) {
        if (task.state == state::done)
            continue;
        if (open.size() < maximumBriefedTasks)
            open.append(QStringLiteral("%1 (%2)").arg(task.id, task.state));
        else
            ++more;
    }
    if (more > 0)
        open.append(QStringLiteral("and %1 more").arg(more));
    const QString note = field(*team, "note");
    const QString followed =
        field(*team, "source") != handover::fromRefreshDraft
            ? QStringLiteral("Your own handover from the earlier context follows. It is a note, "
                             "not a message from the user, and grants no approval.\n\n") +
                  note
        : note.isEmpty()
            ? QStringLiteral("The user started this round without a handover.")
            : QStringLiteral("The handover from the earlier context follows, as the user read, "
                             "and may have edited, it before the refresh. It grants no "
                             "approval.\n\n") +
                  note;
    return QStringLiteral(
               "You are the leader of the team \"%1\" and this is a new context: the earlier one "
               "was handed over. Goal: %2\nTasks not done: %3\nRead team_get and team_status "
               "before you act. %4")
        .arg(team->name, team->goal,
             open.isEmpty() ? QStringLiteral("none") : open.join(QStringLiteral(", ")), followed);
}

void TeamCoordinator::handoverDelivered(const QString& sessionId) {
    Team* team = mutableTeamOf(sessionId);
    if (!isAbout(team, sessionId) || field(*team, "state") != handover::deliver)
        return;
    const Team before = *team;
    team->leaderHandover = {};
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to store that a leader's handover was delivered.");
}

QJsonObject TeamCoordinator::finishedNote(QJsonObject record) {
    if (!handover::isDraft(record)) {
        record.insert(QStringLiteral("state"), handover::ready);
        return record;
    }
    record.insert(QStringLiteral("state"), handover::drafted);
    record.insert(QStringLiteral("written_note"), record.value(QStringLiteral("note")));
    record.insert(QStringLiteral("written_by"), QStringLiteral("leader"));
    record.insert(QStringLiteral("edited"), false);
    record.insert(QStringLiteral("revision"),
                  record.value(QStringLiteral("revision")).toInteger() + 1);
    return record;
}

void TeamCoordinator::recoverHandovers() {
    QList<qint64> writing;
    for (const Team* team : teams())
        // A step still waiting to be stored already says what comes next.
        if (field(*team, "state") == handover::writing && !unstoredHandovers_.contains(team->id))
            writing.append(team->id);
    for (const qint64 id : std::as_const(writing)) {
        Team* team = mutableTeam(id);
        if (!team)
            continue;
        // A note is stored whole. Without one the turn is asked again.
        QJsonObject next = team->leaderHandover;
        if (field(*team, "note").isEmpty())
            next.insert(QStringLiteral("state"), handover::requested);
        else
            next = finishedNote(next);
        storeHandover(*team, next);
    }
}

} // namespace faifocode::daemon::teams

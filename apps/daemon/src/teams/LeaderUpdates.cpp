#include "teams/LeaderUpdates.h"

#include "storage/LocalJournal.h"

#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace faifocode::daemon::teams::leader_updates {
namespace {

// What only informs the leader goes out alone after this long.
constexpr qint64 infoAloneMs = 10 * 60 * 1000;

TeamError refusal(const QString& message) { return {QStringLiteral("invalid_payload"), message}; }

bool movedTo(const TeamUpdateRecord& update, const QString& state) {
    return update.kind == "state" && update.data.value("to").toString() == state;
}

bool cleanVerdict(const TeamUpdateRecord& update) {
    return update.kind == "verdict" && update.data.value("verdict") == "no_findings";
}

// 0 (off), or whole minutes.
bool validSeconds(const double seconds) {
    return seconds >= 0 && seconds <= LeaderHolds::maximumSeconds && std::fmod(seconds, 60) == 0;
}

} // namespace

std::optional<TeamError> read(const QJsonValue& value, LeaderHolds* holds) {
    static const QString routine = QStringLiteral("hold_seconds");
    static const QString reply = QStringLiteral("reply_hold_seconds");
    static const QString info = QStringLiteral("info_rides");
    const QJsonObject object = value.toObject();
    if (!value.isObject() || object.size() != 3 || !object.value(info).isBool() ||
        !object.contains(routine) || !object.contains(reply))
        return refusal(QStringLiteral("Leader updates need hold_seconds, reply_hold_seconds and "
                                      "info_rides, and nothing else."));
    for (const QString& key : {routine, reply}) {
        const double seconds = object.value(key).toDouble(-1);
        // Half a minute is worth it only for what the leader asked for.
        if (!validSeconds(seconds) && !(key == reply && seconds == 30))
            return refusal(QStringLiteral("%1 is 0 (off) or whole minutes, in seconds up to %2; "
                                          "reply_hold_seconds may be 30.")
                               .arg(key)
                               .arg(LeaderHolds::maximumSeconds));
    }
    *holds = {.routineSeconds = object.value(routine).toInt(),
              .replySeconds = object.value(reply).toInt(),
              .infoRides = object.value(info).toBool()};
    return std::nullopt;
}

QJsonObject toJson(const LeaderHolds& holds) {
    return {{QStringLiteral("hold_seconds"), holds.routineSeconds},
            {QStringLiteral("reply_hold_seconds"), holds.replySeconds},
            {QStringLiteral("info_rides"), holds.infoRides}};
}

QJsonValue stored(const std::optional<LeaderHolds>& holds) {
    return holds ? QJsonValue(toJson(*holds)) : QJsonValue(QJsonValue::Null);
}

std::optional<LeaderHolds> fromStored(const QJsonValue& value) {
    LeaderHolds holds;
    return read(value, &holds) ? std::nullopt : std::optional(holds);
}

Class classOf(const Team& team, const TeamUpdateRecord& update) {
    if (update.actor == "user")
        return Class::Now;
    if (update.kind == "pull_request_linked" || movedTo(update, state::ready))
        return Class::Info;
    if (update.kind == "merge_observed")
        // The last merge leaves the leader the whole goal to close.
        return std::all_of(team.tasks.cbegin(), team.tasks.cend(),
                           [](const Task& task) { return task.state == state::done; })
                   ? Class::Routine
                   : Class::Info;
    if (cleanVerdict(update)) {
        // Nothing to do about it until the task can be merged, which has an update of its own.
        const Task* task = team.task(update.taskId);
        return task && task->state == state::ready &&
                       (!task->mergeOffered || task->leaderMayMerge ||
                        team.mergePolicy == role::leader)
                   ? Class::Info
                   : Class::Routine;
    }
    if (update.kind == "idle_developer" || update.kind == "merge_ready" ||
        update.kind == "review_requested" || movedTo(update, state::inProgress) ||
        movedTo(update, state::inReview) || movedTo(update, state::done))
        return Class::Routine;
    return Class::Now;
}

qint64 delayMs(const TeamUpdateRecord& update, const Class kind, const LeaderHolds& holds) {
    if (kind == Class::Now)
        return 0;
    if (kind == Class::Info && holds.infoRides)
        return infoAloneMs;
    if (holds.routineSeconds > 0)
        return qint64{holds.routineSeconds} * 1000;
    return update.kind == "pull_request_linked" || update.kind == "merge_observed" ? 0 : settleMs;
}

qint64 delayMs(const Team& team, const AgentMessageRecord& message, const LeaderHolds& holds) {
    const Member* leader = team.memberWithRole(role::leader);
    if (!leader || leader->sessionId != message.toSession || message.fromSession.isEmpty() ||
        !team.member(message.fromSession) || message.urgent || message.expectReply ||
        message.delivery.startsWith("user_authorized:"))
        return 0;
    return message.kind == "notice"  ? qint64{holds.routineSeconds} * 1000
           : message.kind == "reply" ? qint64{holds.replySeconds} * 1000
                                     : 0;
}

qint64 leftMs(const qint64 sinceMs, const qint64 delay, const qint64 nowMs) {
    return std::clamp<qint64>(sinceMs + delay - nowMs, 0, delay);
}

} // namespace faifocode::daemon::teams::leader_updates

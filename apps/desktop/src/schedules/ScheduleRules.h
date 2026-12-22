#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace faifocode {

// Desktop editor shape for a schedule rule, the one the daemon's ScheduleRule.h parses.
// The editor reads and writes only this shape and leaves any other object untouched:
//   once      {kind, at: "YYYY-MM-DDTHH:mm", time_zone}
//   daily     {kind, time: "HH:mm", time_zone}
//   weekdays  {kind, time, time_zone}
//   weekly    {kind, days: ["mon".."sun"], time, time_zone}
//   interval  {kind, every_hours: 1..24, anchor: "YYYY-MM-DDTHH:mm", time_zone}
struct ScheduleRule final {
    QString kind;
    QString at;
    QString time;
    QStringList days;
    int everyHours{0};
    QString anchor;
    QString timezone;
};

// Fields the edit dialog can change. The target stays the stored document's target.
struct ScheduleEdit final {
    QString name;
    QString prompt;
    ScheduleRule rule;
    QString busyPolicy;
    QString missedPolicy;
    // Non-empty when the stored rule is not the shape above. The update sends it back.
    QString preservedRule;
};

struct EditIssue final {
    QString code;
    QString message;
    QString field;

    [[nodiscard]] bool ok() const { return code.isEmpty(); }
};

[[nodiscard]] QStringList scheduleDayKeys();

// Empty when `rule` is not the editor's shape (unknown kind or extra keys).
[[nodiscard]] std::optional<ScheduleRule> scheduleRuleFromText(const QString& rule);
[[nodiscard]] QString scheduleRuleText(const ScheduleRule& rule);
// When the rule runs next after `now`, in its own zone, by the daemon's arithmetic
// (daemon::schedule::nextRunAfter); a one-time rule's moment even when it has passed. An interval
// starts at its anchor. Its offset is the one to name beside the rule's time, which may be on the
// other side of a summer time change. Invalid when the zone, the time or the interval is.
[[nodiscard]] QDateTime scheduleRuleMoment(const ScheduleRule& rule, const QDateTime& now);
[[nodiscard]] QString scheduleRuleSummary(const QString& rule,
                                          const QDateTime& now = QDateTime::currentDateTimeUtc());

// `createdBy` is "user" or a conversation id. A conversation target then reads
// "#8116" or "#8116 · agent-created", matching the schedules mock.
[[nodiscard]] QString scheduleTargetLabel(const QJsonObject& target, const QString& createdBy = {});
// "Asia/Ho_Chi_Minh (GMT+7)".
[[nodiscard]] QString scheduleZoneLabel(const QString& timezone);
// The time in `timezone`. `nameZone` adds that zone's offset: "14/11 08:00 (GMT+7)".
[[nodiscard]] QString scheduleWhenLabel(const QString& iso, const QString& timezone,
                                        bool nameZone = false);
[[nodiscard]] QString scheduleRunLabel(const QJsonObject& run, const QString& timezone = {},
                                       bool nameZone = false);
[[nodiscard]] QString scheduleLastLabel(const QJsonObject& schedule, const QJsonObject& latestRun,
                                        bool nameZone = false);
[[nodiscard]] QString scheduleCreatedByLabel(const QString& createdBy);
[[nodiscard]] QString scheduleBusyLabel(const QString& policy);
[[nodiscard]] QString scheduleMissedLabel(const QString& policy);

// Same codes as faifocode::schedule. `field` is name, prompt, rule, busy_policy or missed_policy.
[[nodiscard]] EditIssue validateScheduleEdit(const QJsonObject& schedule, const ScheduleEdit& edit);
// `target` is included only for a team start, so an empty prompt still validates.
[[nodiscard]] QJsonObject scheduleUpdatePayload(const QJsonObject& schedule,
                                                const ScheduleEdit& edit);

// Daemon `error_message`, with a fallback when `not_implemented` arrives without one.
[[nodiscard]] QString scheduleFailureText(const QJsonObject& result, const QString& error);

} // namespace faifocode

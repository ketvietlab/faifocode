#pragma once

#include "teams/TeamRiskPolicy.h"
#include <QJsonObject>
#include <QList>
#include <QString>
#include <optional>

namespace faifocode::daemon::teams::review_policy {

// Version 1: evidence and closure conditions are references/codes, never raw output.
struct Finding final {
    QString id;
    QString severity{QStringLiteral("unknown")};
    QString impact{QStringLiteral("unknown")};
    QString scope{QStringLiteral("unknown")};
    QString evidence;
    QString closeWhen;
    bool mandatoryRule{true};
    QString status{QStringLiteral("open")};
    QString actor;
    QString reason;
    QString owner;
    QString resolvedRevision;
    QString receipt;
    QString at;
};

struct Record final {
    QString revision;
    QString reviewer;
    int round{0};
    bool legacy{false};
    QList<Finding> findings;
};

struct Resolution final {
    QString id;
    QString status;
    QString reason;
    QString owner;
    // accept_findings, handed_over: the task that takes the finding over and the criterion it
    // gets for it.
    QString task;
    QString criterion;
};
struct Request final {
    QString action;
    qint64 teamRevision{-1};
    qint64 taskRevision{-1};
    QString head;
    QString receipt;
    int confidence{-1};
    QList<Resolution> resolutions;
};
[[nodiscard]] std::optional<Request> request(const QString& json);
// Host attestation is independent of the command; the coordinator also fences live state.
[[nodiscard]] std::optional<Record> resolve(const Record& record, const Request& request,
                                            const risk::VerifiedEvidence& receipt,
                                            const QString& actor, const QString& at);
[[nodiscard]] bool code(const QString& value);
[[nodiscard]] bool revision(const QString& value);
[[nodiscard]] bool blocks(const Finding& finding);
[[nodiscard]] bool blocks(const Record& record);
[[nodiscard]] bool deferrable(const Finding& finding);
[[nodiscard]] bool leaderVerifiable(const Finding& finding);
// A finding the owner's last review pass records instead of sending the task back: p2 or nit,
// known behaviour or preference impact, no mandatory rule. Never p0/p1, unknown, a requirement
// or a required check.
[[nodiscard]] bool minor(const Finding& finding);
// A finding the leader may close without a reviewer verdict once the task has had its review
// passes: p2 or nit, known impact and scope, no mandatory rule. Never p0, p1 or unknown.
[[nodiscard]] bool leaderAcceptable(const Finding& finding);
// accept_findings: every named finding becomes `handed_over` (to resolution.task) or
// `accepted`, recorded with the actor, reason, head and time. Nothing when a named finding is
// not open, or not leaderAcceptable for a leader, or when a finding still blocks afterwards.
// The user (actor `user`), who owns the team, closes findings of any severity.
[[nodiscard]] std::optional<Record> leaderAccept(const Record& record, const Request& request,
                                                 const QString& actor, const QString& at);
// A task id such as T-3.
[[nodiscard]] bool taskReference(const QString& value);
// Findings the task's developer may close by fixing them (developer_fixes_minor): structured,
// at least one open, and every one of them leaderAcceptable.
[[nodiscard]] bool developerFixable(const Record& record);
// A developer that fixed every open p2/nit finding of a review on a later commit: each becomes
// `fixed_by_developer` at that commit. Nothing when the record is legacy, was given for that
// same commit, or has a finding that is not leaderAcceptable (any p0, p1, unknown or
// mandatory rule keeps the next review pass).
[[nodiscard]] std::optional<Record> developerFixes(const Record& record, const QString& head,
                                                   const QString& actor, const QString& at);
// Whether the record is one developerFixes() made for this head.
[[nodiscard]] bool fixedByDeveloper(const std::optional<Record>& record, const QString& head);
// The record as the last allowed pass leaves it: every open minor finding is
// `accepted_at_limit`. Nothing when it is legacy or another finding still blocks.
[[nodiscard]] std::optional<Record> acceptedAtLimit(const Record& record);
[[nodiscard]] QJsonObject toJson(const Record& record);
[[nodiscard]] std::optional<Record> fromJson(const QJsonValue& value);
// Input has no resolution fields. The daemon supplies reviewer, round and revision. A finding's
// `evidence` is optional: a digest is kept as it is, other text is stored only as its SHA-256,
// and a finding without any refers to `review`, the reply it came in.
[[nodiscard]] std::optional<QList<Finding>> report(const QJsonObject& value,
                                                   const QString& review = {});
// Missing/malformed structured findings remain a blocking legacy record.
[[nodiscard]] std::optional<Record> reply(const QString& text, const QString& revision,
                                          const QString& reviewer, int round, bool findingsVerdict);

} // namespace faifocode::daemon::teams::review_policy

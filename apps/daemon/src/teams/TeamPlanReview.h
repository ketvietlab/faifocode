// SPDX-License-Identifier: MPL-2.0
// The owner's optional review of a plan before merging it: one record per planning round and
// pull request head (docs/decisions/2026-12-29-team-plan-review.md).
#pragma once

#include <QJsonObject>
#include <QString>

namespace faifocode::daemon::teams {

namespace plan_review {
// The capability that says `plan_reviews` of a team is kept and the offer tool exists.
inline const QString capability = QStringLiteral("teams.plan_review/1");
// The kind of the decision that offers it; its first choice asks for the review.
inline const QString decisionKind = QStringLiteral("plan_review");
inline const QString offered = QStringLiteral("offered");
inline const QString declined = QStringLiteral("declined");
inline const QString queued = QStringLiteral("queued");
inline const QString reviewing = QStringLiteral("reviewing");
inline const QString reviewed = QStringLiteral("reviewed");
inline const QString noVerdict = QStringLiteral("no_verdict");
inline const QString failed = QStringLiteral("failed");
inline const QString cancelled = QStringLiteral("cancelled");
// The newest records a team keeps.
inline constexpr qsizetype maximumRecords = 20;
} // namespace plan_review

struct PlanReview final {
    qint64 number{0};
    QString head;
    QString url;
    QString state{plan_review::offered};
    QString decisionId;
    // The reviewer and the request its review is bound to, while it is reviewing.
    QString reviewer;
    QString message;
    // The message that tells the leader how it ended.
    QString report;
    bool noFindings{false};
    // How many findings the reply graded; -1 when it did not say in a readable way.
    int findings{-1};
    QString text;
    int missingVerdicts{0};
    // Its head is no longer the pull request's: kept as history, not as the current result.
    bool superseded{false};

    // Nothing more can happen to it, and its head may be offered again.
    [[nodiscard]] bool spent() const {
        return state == plan_review::cancelled || state == plan_review::failed ||
               state == plan_review::noVerdict;
    }
    [[nodiscard]] bool pending() const {
        return state == plan_review::offered || state == plan_review::queued ||
               state == plan_review::reviewing;
    }
};

inline QJsonObject toJson(const PlanReview& review) {
    QJsonObject json{{QStringLiteral("number"), review.number},
                     {QStringLiteral("head_commit"), review.head},
                     {QStringLiteral("pull_request"), review.url},
                     {QStringLiteral("state"), review.state},
                     {QStringLiteral("decision_id"), review.decisionId}};
    if (!review.reviewer.isEmpty())
        json.insert(QStringLiteral("reviewer"), review.reviewer);
    if (!review.message.isEmpty())
        json.insert(QStringLiteral("message"), review.message);
    if (!review.report.isEmpty())
        json.insert(QStringLiteral("report"), review.report);
    if (review.state == plan_review::reviewed) {
        json.insert(QStringLiteral("verdict"),
                    review.noFindings ? QStringLiteral("no_findings") : QStringLiteral("findings"));
        json.insert(QStringLiteral("findings"), review.findings);
        json.insert(QStringLiteral("text"), review.text);
    }
    if (review.superseded)
        json.insert(QStringLiteral("superseded"), true);
    if (review.missingVerdicts > 0)
        json.insert(QStringLiteral("missing_verdicts"), review.missingVerdicts);
    return json;
}

inline PlanReview planReviewFromJson(const QJsonObject& json) {
    return {.number = json.value(QStringLiteral("number")).toInteger(),
            .head = json.value(QStringLiteral("head_commit")).toString(),
            .url = json.value(QStringLiteral("pull_request")).toString(),
            .state = json.value(QStringLiteral("state")).toString(),
            .decisionId = json.value(QStringLiteral("decision_id")).toString(),
            .reviewer = json.value(QStringLiteral("reviewer")).toString(),
            .message = json.value(QStringLiteral("message")).toString(),
            .report = json.value(QStringLiteral("report")).toString(),
            .noFindings =
                json.value(QStringLiteral("verdict")).toString() == QStringLiteral("no_findings"),
            .findings = json.value(QStringLiteral("findings")).toInt(-1),
            .text = json.value(QStringLiteral("text")).toString(),
            .missingVerdicts = json.value(QStringLiteral("missing_verdicts")).toInt(),
            .superseded = json.value(QStringLiteral("superseded")).toBool()};
}

} // namespace faifocode::daemon::teams

// ADR 0132, ADR 0114 §2: whether a finding needs another review pass is decided from the
// severities the reviewer states in its faifocode-findings-v1 block, never from its prose. A
// verdict that comes without a readable block is kept on the review slot, and the same reviewer
// is asked once for the block alone. Every way that question can end records the kept verdict.
#include "teams/TeamCoordinator.h"

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

// The answer adds severities; it may not take back what the verdict said. A verdict that named
// more serious findings or mandatory rules, in its prose or in an unreadable block, stays
// without them. Prose is only ever a reason to keep findings blocking.
bool softens(const review_policy::Record& record, const KeptVerdict& verdict) {
    int serious = 0;
    int mandatory = 0;
    for (const review_policy::Finding& finding : record.findings) {
        const QString& severity = finding.severity;
        if (severity == QStringLiteral("p0") || severity == QStringLiteral("p1") ||
            severity == QStringLiteral("unknown"))
            ++serious;
        if (finding.mandatoryRule)
            ++mandatory;
    }
    return serious < verdict.serious || mandatory < verdict.mandatory;
}

} // namespace

QString TeamCoordinator::severityBlockGuide() {
    return QStringLiteral(
        "The team reads severities only from this block, one entry for each open finding:\n"
        "```faifocode-findings-v1\n"
        "{\"version\":1,\"findings\":[{\"id\":\"f1\",\"severity\":\"p2\","
        "\"impact\":\"behavior\",\"scope\":\"task\",\"close_when\":\"regression_passes\","
        "\"mandatory_rule\":false}]}\n"
        "```\n"
        "- severity: p0 (critical), p1 (high), p2 (medium or low), nit, or unknown.\n"
        "- impact: requirement, required_check, behavior, preference or unknown.\n"
        "- scope: task, outside_task or unknown.\n"
        "- mandatory_rule: true when the finding breaks a rule that allows no exception.\n"
        "- id and close_when: short codes of lowercase letters, digits and underscores, starting "
        "with a letter. Use prose_line_width_80 only for a nonmandatory line-width finding in "
        "prose of this task, and owner_accepts_outside_preference only for a nonmandatory p2 "
        "preference outside the task.\n"
        "Write exactly one block and no other fields. Without a valid block every finding "
        "blocks, minor ones too, and its fix costs another review pass.");
}

QString TeamCoordinator::severitiesText(const Team& team, const Task& task,
                                        const KeptVerdict& verdict) {
    return QStringList{
        QStringLiteral("Team %1: your review of %2 \"%3\" (round %4) has no "
                       "faifocode-findings-v1 block the team can read.")
            .arg(team.name, task.id, task.title)
            .arg(task.round),
        QStringLiteral("Do not review again. The verdict, the round and the head commit %1 stay "
                       "as they are. Reply with only the block, giving each open finding of that "
                       "review the severity you meant when you wrote it. This is asked once.")
            .arg(verdict.head),
        verdict.noFindings
            ? QStringLiteral("If that review has no open finding, reply with an empty findings "
                             "list.")
            : QStringLiteral("The findings list cannot be empty: the verdict was findings."),
        QString{},
        severityBlockGuide(),
        QString{},
        QStringLiteral("Your review was:"),
        QString{},
        verdict.text}
        .join(QLatin1Char('\n'));
}

std::optional<review_policy::Record> TeamCoordinator::severitiesOf(const KeptVerdict& verdict,
                                                                   const QString& answer,
                                                                   const Task& task,
                                                                   const QString& reviewer) {
    if (verdict.head != task.headCommit)
        return std::nullopt;
    auto record =
        review_policy::reply(answer, verdict.head, reviewer, task.round, !verdict.noFindings);
    if (!record || record->legacy || softens(*record, verdict))
        return std::nullopt;
    return record;
}

bool TeamCoordinator::severitiesStillComing(const Team& team, const ReviewSlot& slot,
                                            const QString& requestState) {
    if (!requestState.isEmpty())
        return requestState == QStringLiteral("queued") || requestState == QStringLiteral("held");
    // Not sent yet: it waits in the outbox, or for a paused team to go on.
    const auto waits = [&slot](const QJsonArray& messages) {
        return std::any_of(messages.cbegin(), messages.cend(), [&slot](const QJsonValue& value) {
            return value.toObject().value(QStringLiteral("id")).toString() == slot.message;
        });
    };
    return waits(team.outbox) || waits(team.held);
}

void TeamCoordinator::severitiesRequestFailed(const QString& reviewerSession,
                                              const QString& messageId, const QString& reason) {
    if (planReviewFinished(reviewerSession, messageId, {}, false, reason))
        return;
    const Team* team = teamOf(reviewerSession);
    const ReviewSlot* slot = team ? team->reviewSlot(reviewerSession) : nullptr;
    if (slot && slot->ungraded && !messageId.isEmpty() && slot->message == messageId)
        recordReview(reviewerSession, messageId, {}, false, reason, std::nullopt);
}

} // namespace faifocode::daemon::teams

#pragma once

#include <QString>

namespace faifocode::daemon::teams {

// T-75 (ADR 0114 §7): the line a review verdict adds to Updates, which the leader reads in
// its next digest, the team page shows and the phone receives.
namespace verdict_line {

// What a review reply says about its findings, by severity.
struct Severities final {
    int high{0};
    int medium{0};
    int low{0};
    int nit{0};
    // The reply named findings by severity, though all of them may be settled.
    bool stated{false};

    [[nodiscard]] bool any() const { return high + medium + low + nit > 0; }
};

// Counts the open findings of a review reply, one per line that starts with a finding's id and
// its severity ("- **H1, High.** …", "- **L1 (Low), file:4:** …", "**M1 — Medium — …**") or
// with its severity alone ("- **Low**, `file:4`: …"). An id is counted once. A finding marked
// fixed ("L1 — Low — fixed", "✅ L2 …") is not counted. A reply without such lines counts the
// lines that name a severity before a colon ("web/cart.ts:4 high: no total."), but not a
// summary of counts ("High: 0, Medium: 1"). Critical counts as High.
[[nodiscard]] Severities count(const QString& reply);

// What a review says against skipping another review: how many serious findings (p0, p1, High,
// Critical or of unknown severity) and mandatory rules it names, in its prose or in a block that
// may be unreadable. It counts too many rather than too few: any mention of such a severity is
// one, wherever it stands and whatever emphasis or JSON spacing surrounds it, unless the line says
// there is none ("no P0 or P1", "High: 0") or that the finding is settled ("H1 — High — fixed").
// A mandatory rule counts unless its value is false or the text says there is none. Used only to
// refuse a milder answer, never to grade a finding.
struct Grave final {
    int serious{0};
    int mandatory{0};
};
[[nodiscard]] Grave grave(const QString& review);

// "0 High, 0 Medium, 6 Low, 3 Nit", or "severity not stated" when the reply named none.
[[nodiscard]] QString counts(const Severities& severities,
                             const QString& language = QStringLiteral("en"));

struct Verdict final {
    QString taskId;
    QString pullRequest;
    int round{0};
    int limit{0};
    QString reviewer;
    bool findings{false};
    // The leader decides next: the round limit was reached with findings.
    bool atLimit{false};
    // The findings do not block: the task is ready all the same.
    bool ready{false};
    // The reviewer gave no usable severities, also when asked for them.
    bool ungraded{false};
    // The task names no full commit, so no severity can be bound to what was reviewed.
    bool unknownCommit{false};
    // Every finding is p2 or nit, and the developer's fix makes the task ready by itself.
    bool developerCloses{false};
    QString reply;
    QString language{QStringLiteral("en")};
};

// "Verdict on T-61 (PR https://…/pull/12), round 1 of 2 by Reviewer: findings (0 High,
// 0 Medium, 6 Low, 3 Nit). Back to its developer; decide on any finding outside the task's
// scope."
[[nodiscard]] QString text(const Verdict& verdict);

} // namespace verdict_line
} // namespace faifocode::daemon::teams

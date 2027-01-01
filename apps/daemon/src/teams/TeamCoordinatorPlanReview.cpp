// SPDX-License-Identifier: MPL-2.0
// The owner's optional review of a plan (docs/decisions/2026-12-29-team-plan-review.md): the
// leader offers it for the pull request's head, the owner's choice is a decision, and the
// review shares the reviewers' slots without being a task.
#include "agents/ReviewVerdict.h"
#include "agents/UntrustedText.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRules.h"

#include <QPointer>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

constexpr qsizetype planFindingsBytes = 6 * 1024;
constexpr const char* requestChoice = QT_TRANSLATE_NOOP("Team", "Request review");
constexpr const char* ownChoice = QT_TRANSLATE_NOOP("Team", "I'll review it myself");

TeamError refusal(const QString& code, const QString& message) { return {code, message}; }

QString clipped(const QString& text) {
    const QByteArray bytes = text.trimmed().toUtf8();
    if (bytes.size() <= planFindingsBytes)
        return text.trimmed();
    QString prefix = QString::fromUtf8(bytes.left(planFindingsBytes));
    while (prefix.endsWith(QChar::ReplacementCharacter))
        prefix.chop(1);
    return prefix;
}

} // namespace

std::optional<TeamError> TeamCoordinator::planReviewRefusal(const QString& leaderSession,
                                                            const qint64 number,
                                                            const QString& head) const {
    static const QRegularExpression commit(QStringLiteral("\\A[0-9a-f]{40}\\z"));
    const Team* team = teamOf(leaderSession);
    const Member* leader = team ? team->memberWithRole(role::leader) : nullptr;
    if (!leader || leader->sessionId != leaderSession)
        return refusal(QStringLiteral("role_forbidden"),
                       QStringLiteral("Only the team's leader offers a plan review."));
    if (!team->planningPullRequestOpen())
        return refusal(QStringLiteral("forbidden"),
                       QStringLiteral("No planning by pull request is open."));
    if (number != team->planNumber)
        return refusal(QStringLiteral("stale_revision"),
                       QStringLiteral("Read the current Planning round with team_get."));
    if (!commit.match(head).hasMatch())
        return refusal(QStringLiteral("invalid_payload"),
                       QStringLiteral("Set \"head_commit\" to the full 40-character head commit."));
    if (team->count(role::reviewer) == 0)
        return refusal(QStringLiteral("no_reviewer"),
                       QStringLiteral("The team has no reviewer. Tell the user the plan is ready "
                                      "to review and merge."));
    Team copy = *team;
    const PlanReview* record = copy.planReview(number, head);
    // An offer still open is returned as it is; a choice made or a review done is not asked twice.
    if (record && !record->spent() && record->state != plan_review::offered)
        return refusal(QStringLiteral("already_offered"),
                       QStringLiteral("The user already answered for head %1 (%2). Offer again "
                                      "after you push a new head.")
                           .arg(head.left(12), record->state));
    return std::nullopt;
}

void TeamCoordinator::offerPlanReview(const QString& leaderSession, const qint64 number,
                                      const QString& head, PlanReviewOffered done) {
    if (const auto refused = planReviewRefusal(leaderSession, number, head))
        return done(refused, {});
    const Team* team = teamOf(leaderSession);
    const qint64 teamId = team->id;
    const auto notOpen = refusal(
        QStringLiteral("pull_request_not_open"),
        QStringLiteral("FaifoCode found no open pull request of the plan branch. Push, open it "
                       "and offer again."));
    const auto read = [self = QPointer<TeamCoordinator>(this), teamId, leaderSession, number, head,
                       done, notOpen] {
        const Team* current = self ? self->team(teamId) : nullptr;
        if (!current || current->planPullRequest.isEmpty())
            return done(notOpen, {});
        const QString url = current->planPullRequest;
        self->host_->askPullRequests(*current, {url},
                                     [self, leaderSession, number, head, url, done,
                                      notOpen](const QHash<QString, PullRequestFact>& facts) {
                                         if (!self)
                                             return;
                                         const auto fact = facts.constFind(url);
                                         if (fact == facts.cend() || !fact->error.isEmpty() ||
                                             fact->state != QStringLiteral("open"))
                                             return done(notOpen, {});
                                         self->raisePlanReview(leaderSession, number, head, *fact,
                                                               done);
                                     });
    };
    if (!team->planPullRequest.isEmpty())
        return read();
    host_->askPullRequestLinks(*team,
                               {Task{.id = QStringLiteral("plan"), .branch = team->planBranch()}},
                               [self = QPointer<TeamCoordinator>(this), teamId,
                                read](const QHash<QString, PullRequestLink>& links) {
                                   if (!self)
                                       return;
                                   self->applyPullRequestLinks(teamId, links);
                                   read();
                               });
}

void TeamCoordinator::raisePlanReview(const QString& leaderSession, const qint64 number,
                                      const QString& head, const PullRequestFact& fact,
                                      const PlanReviewOffered& done) {
    // The team can have moved on while GitHub was read.
    if (const auto refused = planReviewRefusal(leaderSession, number, head))
        return done(refused, {});
    Team* team = mutableTeam(teamOf(leaderSession)->id);
    const QString url = team->planPullRequest;
    const Task plan{.id = QStringLiteral("plan"), .branch = team->planBranch()};
    if (fact.headBranch != team->planBranch() || fact.baseBranch != team->integrationBranch ||
        fact.fromFork == std::optional(true) || !fact.originId || fact.originId->isEmpty() ||
        fact.repositoryId != *fact.originId ||
        fact.originRepository != taskScope(*team, plan).repository)
        return done(refusal(QStringLiteral("pull_request_not_open"),
                            QStringLiteral("%1 is not the plan's pull request.").arg(url)),
                    {});
    if (fact.headCommit != head)
        return done(refusal(QStringLiteral("stale_head"),
                            QStringLiteral("%1 is at head %2, not %3. Push first, then offer the "
                                           "pushed head.")
                                .arg(url, fact.headCommit.left(12), head.left(12))),
                    {});
    if (PlanReview* open = team->planReview(number, head); open && !open->spent())
        return done(std::nullopt, open->decisionId);
    const Team before = *team;
    QList<Update> updates;
    planHeadMoved(*team, head, updates);
    const QString question =
        say(team->language,
            QT_TRANSLATE_NOOP("Team", "Do you want the reviewer to review plan %1 before you "
                                      "merge it?"))
            .arg(number);
    const QString context =
        say(team->language, QT_TRANSLATE_NOOP("Team", "Pull request: %1\nHead: %2"))
            .arg(url, head.left(12));
    const QStringList choices{say(team->language, requestChoice), say(team->language, ownChoice)};
    const QString id = raiseDecision(*team, plan_review::decisionKind, question, context, choices,
                                     choices.first(), {}, QStringLiteral("daemon"))
                           .id;
    team->planReviews.append({.number = number, .head = head, .url = url, .decisionId = id});
    while (team->planReviews.size() > plan_review::maximumRecords)
        team->planReviews.removeFirst();
    updates.append(
        {.kind = QStringLiteral("decision_raised"),
         .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 waits for the user: %2"))
                     .arg(id, question),
         .data = {{QStringLiteral("decision_id"), id}},
         .actor = QStringLiteral("daemon")});
    if (const auto failed = commit(*team, before, leaderSession, updates))
        return done(failed, {});
    done(std::nullopt, id);
}

void TeamCoordinator::planReviewAnswered(Team& team, const QString& decisionId,
                                         const bool requested) {
    for (PlanReview& review : team.planReviews)
        if (review.decisionId == decisionId && review.state == plan_review::offered)
            review.state = requested ? plan_review::queued : plan_review::declined;
}

void TeamCoordinator::cancelPlanReview(Team& team, PlanReview& review, const QString& reason,
                                       QList<Update>& updates) {
    dropQueuedMessage(team, review.message);
    review.state = plan_review::cancelled;
    review.reviewer.clear();
    review.message.clear();
    Decision* decision = team.decision(review.decisionId);
    if (!decision || decision->state != QStringLiteral("open"))
        return;
    decision->state = QStringLiteral("withdrawn");
    decision->reason = reason;
    decision->answeredAt = nowIso();
    updates.append({.kind = QStringLiteral("decision_withdrawn"),
                    .text = say(team.language, QT_TRANSLATE_NOOP("Team", "%1 withdrawn: %2"))
                                .arg(review.decisionId, reason),
                    .actor = QStringLiteral("daemon")});
}

void TeamCoordinator::reconcilePlanReviews(Team& team, QList<Update>& updates) {
    for (PlanReview& review : team.planReviews) {
        if (!review.pending())
            continue;
        if (!team.planningPullRequestOpen() || review.number != team.planNumber ||
            review.url != team.planPullRequest)
            cancelPlanReview(team, review,
                             say(team.language, QT_TRANSLATE_NOOP("Team", "The plan moved on.")),
                             updates);
        else if (team.count(role::reviewer) == 0)
            cancelPlanReview(
                team, review,
                say(team.language, QT_TRANSLATE_NOOP("Team", "The team has no reviewer.")),
                updates);
        else if (review.state == plan_review::reviewing && !team.member(review.reviewer)) {
            // Its reviewer left: another one takes it from the start.
            dropQueuedMessage(team, review.message);
            review.state = plan_review::queued;
            review.reviewer.clear();
            review.message.clear();
        }
    }
}

void TeamCoordinator::planHeadMoved(Team& team, const QString& head, QList<Update>& updates) {
    bool moved = false;
    for (PlanReview& review : team.planReviews) {
        if (review.number != team.planNumber)
            continue;
        const bool superseded = review.head != head;
        moved = moved || superseded != review.superseded || (superseded && review.pending());
        review.superseded = superseded;
        if (review.pending() && superseded)
            cancelPlanReview(team, review,
                             say(team.language, QT_TRANSLATE_NOOP("Team", "The plan moved on.")),
                             updates);
    }
    // Stored only with an update: without one a restart would bring the old review back.
    if (moved)
        updates.append(
            {.kind = QStringLiteral("planning_pull_request"),
             .text = say(team.language, QT_TRANSLATE_NOOP("Team", "The plan's head is now %1."))
                         .arg(head.left(12)),
             .actor = QStringLiteral("daemon")});
}

QString TeamCoordinator::planReviewText(const Team& team, const PlanReview& review) {
    QStringList lines{
        QStringLiteral("Team %1: review plan %2 before its owner merges it.")
            .arg(untrusted::label(team.name), QString::number(review.number)),
        QStringLiteral("Pull request: %1").arg(untrusted::oneLine(review.url)),
        QStringLiteral("Branch: %1, against %2")
            .arg(untrusted::oneLine(team.planBranch()), untrusted::oneLine(team.integrationBranch)),
        QStringLiteral("Head commit: %1").arg(review.head),
        QStringLiteral("Repository: %1").arg(untrusted::escapedPath(team.repository)),
        QString{},
        QStringLiteral("Read the plan at that commit (git diff %1...%2, git show %2:<path>). "
                       "Check the goal, that it agrees with the code and the existing decision "
                       "records, gaps and contradictions, risks, the acceptance criteria and how "
                       "the work is split into tasks. This review is read-only: change no file, "
                       "check out nothing and run no tests.")
            .arg(team.integrationBranch, review.head)};
    if (review.missingVerdicts > 0)
        lines << QString{}
              << QStringLiteral("Your last reply had no verdict line, so it was not counted. "
                                "Review again and end with the verdict line.");
    lines << QString{}
          << QStringLiteral("Give each finding with file, line, severity and a one-line summary. "
                            "With findings, add the faifocode-findings-v1 block described below. "
                            "End with exactly one line: \"Verdict: findings\" or "
                            "\"Verdict: no findings\".")
          << QString{} << severityBlockGuide();
    return lines.join(QLatin1Char('\n'));
}

review_integrity::Scope TeamCoordinator::planReviewScope(const Team& team,
                                                         const PlanReview& review) {
    // No branch: the leader may commit on the plan branch while it is read, which is not the
    // reviewer's doing. Its own checkout is still checked.
    const Member* leader = team.memberWithRole(role::leader);
    return {.remoteDirectory = team.repository,
            .taskHead = review.head,
            .workingSession = leader ? leader->sessionId : QString{}};
}

void TeamCoordinator::startPlanReview(const qint64 teamId) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    const auto waiting =
        std::find_if(team->planReviews.cbegin(), team->planReviews.cend(),
                     [](const PlanReview& review) { return review.state == plan_review::queued; });
    if (waiting == team->planReviews.cend())
        return;
    const qsizetype index = waiting - team->planReviews.cbegin();
    // An idle reviewer; with none, the first one to finish takes it.
    QString reviewer;
    for (const ReviewSlot& slot : std::as_const(team->reviews)) {
        const Member* member = team->member(slot.reviewer);
        if (member && member->role == role::reviewer && slot.reviewing.isEmpty() &&
            !team->reviewingPlan(slot.reviewer) && !reviewDiffPending(teamId, slot.reviewer)) {
            reviewer = slot.reviewer;
            break;
        }
    }
    if (reviewer.isEmpty())
        return;
    const Team before = *team;
    PlanReview& review = team->planReviews[index];
    review.state = plan_review::reviewing;
    review.reviewer = reviewer;
    review.message = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QList<Update> updates{
        {.kind = QStringLiteral("review_requested"),
         .text = say(team->language, QT_TRANSLATE_NOOP("Team", "Plan %1 is in review."))
                     .arg(review.number),
         .actor = QStringLiteral("daemon")}};
    queueWithState(*team,
                   {.teamId = teamId,
                    .teamName = team->name,
                    .toSession = reviewer,
                    .kind = QStringLiteral("review"),
                    .body = planReviewText(*team, review),
                    .expectReply = true,
                    .id = review.message},
                   updates);
    if (!commit(*team, before, QStringLiteral("daemon"), updates))
        scheduleOutbox();
}

bool TeamCoordinator::planReviewFinished(const QString& reviewerSession, const QString& messageId,
                                         const QString& text, const bool noFindings,
                                         const QString& failure) {
    Team* team = mutableTeamOf(reviewerSession);
    const PlanReview* found = team ? team->planReviewOf(messageId) : nullptr;
    if (!found || found->state != plan_review::reviewing || found->reviewer != reviewerSession)
        return false;
    const qsizetype index = found - team->planReviews.constData();
    const Member* member = team->member(reviewerSession);
    const QString reviewerName = member ? member->name : QString{};
    const Team before = *team;
    PlanReview& review = team->planReviews[index];
    review.message.clear();
    const bool noVerdict = !noFindings && reviewVerdict(text) == ReviewVerdict::none;
    const QString shortHead = review.head.left(12);
    QString told;
    if (!failure.isEmpty()) {
        review.state = plan_review::failed;
        told = QStringLiteral("The review of plan %1 at %2 did not finish (%3). Tell the user; "
                              "you may offer it again.")
                   .arg(QString::number(review.number), shortHead, failure);
    } else if (noVerdict && ++review.missingVerdicts <= verdictRetries) {
        review.state = plan_review::queued;
        review.reviewer.clear();
    } else if (noVerdict) {
        review.state = plan_review::noVerdict;
        told = QStringLiteral("The review of plan %1 at %2 ended without a verdict. Tell the "
                              "user; you may offer it again.")
                   .arg(QString::number(review.number), shortHead);
    } else {
        review.state = plan_review::reviewed;
        review.noFindings = noFindings;
        review.text = clipped(text);
        review.missingVerdicts = 0;
        if (noFindings) {
            review.findings = 0;
        } else {
            const auto record = review_policy::reply(text, review.head, reviewerSession, 1, true);
            review.findings =
                record && !record->legacy ? static_cast<int>(record->findings.size()) : -1;
        }
        told = noFindings
                   ? QStringLiteral("%1 reviewed plan %2 at %3: no findings. Tell the user the "
                                    "plan is ready to merge.")
                         .arg(reviewerName, QString::number(review.number), shortHead)
                   : QStringLiteral("%1 reviewed plan %2 at %3 and has findings. Fix them or say "
                                    "why not, commit, push, tell the user what changed and offer "
                                    "the new head with team_planning_review_offer.\n\n%4")
                         .arg(reviewerName, QString::number(review.number), shortHead, review.text);
    }
    QList<Update> updates;
    if (!told.isEmpty()) {
        updates.append({.kind = QStringLiteral("verdict"),
                        .text = told.section(QLatin1Char('\n'), 0, 0),
                        .actor = QStringLiteral("daemon")});
        if (const Member* leader = team->memberWithRole(role::leader)) {
            review.report = QUuid::createUuid().toString(QUuid::WithoutBraces);
            queueWithState(*team,
                           {.teamId = team->id,
                            .teamName = team->name,
                            .toSession = leader->sessionId,
                            .kind = QStringLiteral("team"),
                            .body = told,
                            .id = review.report},
                           updates);
        }
    }
    if (!commit(*team, before, QStringLiteral("daemon"), updates))
        scheduleOutbox();
    return true;
}

// A request delivered before a restart can never be answered: the review waits again. One that
// is still on its way is left to arrive.
void TeamCoordinator::requeueInterruptedPlanReviews(const qint64 teamId) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    const Team before = *team;
    QStringList interrupted;
    for (qsizetype index = 0; index < team->planReviews.size(); ++index) {
        const PlanReview& review = std::as_const(*team).planReviews.at(index);
        if (review.state != plan_review::reviewing)
            continue;
        const auto request = journal_->agentMessage(review.message);
        // Failed: an earlier start marked it and stopped before storing the review.
        if (!request || (request->state != QStringLiteral("delivered") &&
                         request->state != QStringLiteral("answered") &&
                         request->state != QStringLiteral("failed")))
            continue;
        interrupted.append(review.message);
        PlanReview& waiting = team->planReviews[index];
        waiting.state = plan_review::queued;
        waiting.reviewer.clear();
        waiting.message.clear();
    }
    if (interrupted.isEmpty())
        return;
    // Marked first: a request that stays delivered would be requeued again, never sent twice.
    for (const QString& id : std::as_const(interrupted))
        if (auto request = journal_->agentMessage(id);
            request && request->state == QStringLiteral("delivered")) {
            request->state = QStringLiteral("failed");
            request->error = QStringLiteral("daemon_restart");
            if (!journal_->updateAgentMessage(*request))
                qWarning("Unable to mark the interrupted plan review request as failed.");
        }
    (void)commit(*team, before, QStringLiteral("daemon"), {});
}

} // namespace faifocode::daemon::teams

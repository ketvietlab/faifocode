// ADR 0114 §2: a reviewer of the team reviews each task on the engine of ADR 0067 — a `review`
// message with the verdict line — triggered by the task entering In review instead of by a
// finished turn, queued first in first out instead of skipped.
#include "agents/UntrustedText.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include "agents/ReviewVerdict.h"
#include "teams/TeamVerdictLine.h"

#include <QDir>
#include <QJsonObject>
#include <QPointer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

// Below the broker's 32 KiB message limit, leaving room for the criteria and the closing line.
constexpr qsizetype diffBytes = 24 * 1024;
constexpr qsizetype findingsBytes = 6 * 1024;
// The text of a kept verdict; the request for its severities repeats it, so it leaves room for
// the rest of that message.
constexpr qsizetype keptVerdictBytes = 20 * 1024;
// Below GitHub's 65,536 characters for one comment.
constexpr qsizetype commentBytes = 60 * 1024;

QString utf8Prefix(const QString& text, const qsizetype maximumBytes) {
    const QByteArray bytes = text.toUtf8();
    if (bytes.size() <= maximumBytes)
        return text;
    QString prefix = QString::fromUtf8(bytes.left(maximumBytes));
    // A cut inside a character decodes to U+FFFD; drop it.
    while (prefix.endsWith(QChar::ReplacementCharacter))
        prefix.chop(1);
    return prefix;
}

// The verdict of a whole reply, to be recorded later. Its text may be cut, and a cut text can
// read milder than the reply was, so everything that is decided from it is read here.
KeptVerdict keep(const QString& reply, const bool noFindings, const Task& task,
                 const QString& reviewer) {
    const verdict_line::Grave grave = verdict_line::grave(reply);
    return {.text = utf8Prefix(reply.trimmed(), keptVerdictBytes),
            .record =
                review_policy::reply(reply, task.headCommit, reviewer, task.round, !noFindings),
            .serious = grave.serious,
            .mandatory = grave.mandatory,
            .noFindings = noFindings,
            .head = task.headCommit};
}

// The first queued task that is still In review: the one the reviewer's next review is for.
const Task* nextInReview(const Team& team, const ReviewSlot& slot) {
    for (const QString& id : slot.queue)
        if (const Task* task = team.task(id); task && task->state == state::inReview)
            return task;
    return nullptr;
}

QString diffKey(const qint64 teamId, const QString& reviewer) {
    return QStringLiteral("%1/%2").arg(teamId).arg(reviewer);
}

bool onPullRequest(const Task& task) { return task.reviewPlace == place::pullRequest; }

// The "of n" a round shows: a task past a limit lowered after its last round shows its own
// round as the last one, not "round 2 of 1".
int shownLimit(const int limit, const int round) { return std::max(limit, round); }

// "3 of 5", or "3" for a pass without a limit.
QString roundOf(const int round, const int limit) {
    if (limit == noReviewCap)
        return QString::number(round);
    return QStringLiteral("%1 of %2").arg(round).arg(shownLimit(limit, round));
}

// T-40: a comment on a public pull request names no folder of this computer. The task's
// worktree, the team's repository and the home folder are replaced, longest first.
QString publicText(QString text, const Team& team, const Task& task) {
    // T-90: the task's own repository too, when it has one.
    QList<std::pair<QString, QString>> paths{{task.worktree, QStringLiteral("<task worktree>")},
                                             {team.repository, QStringLiteral("<repository>")},
                                             {QDir::homePath(), QStringLiteral("~")}};
    if (!task.repository.isEmpty())
        paths.append({task.repository, QStringLiteral("<repository>")});
    std::sort(paths.begin(), paths.end(),
              [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    for (const auto& [path, name] : paths) {
        const QString folder = QDir::cleanPath(path);
        if (folder.size() > 1)
            text.replace(folder, name);
    }
    return text;
}

// The owner's limit the running pass started with; the team's own for a pass an earlier build
// started.
int passLimit(const Team& team, const Task& task) {
    return recordedCap(task.passLimit, team.maxRounds);
}

} // namespace

int TeamCoordinator::roundLimit(const Team& team, const Task& task) {
    const int normal = recordedCap(task.roundLimit, team.maxRounds);
    return task.arbitrationHead == task.headCommit ? std::max(normal, task.arbitratedRound)
                                                   : normal;
}

QString TeamCoordinator::noVerdictQuestion(const QString& language, const int round,
                                           const int replies) {
    return say(language,
               QT_TRANSLATE_NOOP(
                   "Team", "Round %1: no verdict after %2 replies. The round is not counted; "
                           "restore the review prerequisites and explicitly request review again."))
        .arg(round)
        .arg(replies);
}

QString TeamCoordinator::roundLimitQuestion(const QString& language, const int round,
                                            const int maxRounds) {
    return say(language,
               QT_TRANSLATE_NOOP("Team", "Review round limit reached (%1 of %2) with findings."))
               .arg(round)
               .arg(maxRounds) +
           say(language,
               QT_TRANSLATE_NOOP("Team", " Leader arbitration with a reason is required; "
                                         "no further content round starts automatically."));
}

QString TeamCoordinator::reviewText(const Team& team, const Task& task,
                                    const std::optional<TaskDiff>& diff) {
    QStringList lines{QStringLiteral("Team %1: review task %2 \"%3\" (round %4).")
                          .arg(untrusted::label(team.name), task.id, untrusted::label(task.title))
                          .arg(roundOf(task.round, roundLimit(team, task))),
                      QStringLiteral("Branch: %1, against %2")
                          .arg(untrusted::oneLine(task.branch),
                               untrusted::oneLine(taskScope(team, task).integrationBranch)),
                      QStringLiteral("Worktree: %1").arg(untrusted::escapedPath(task.worktree))};
    if (const auto context = sddTaskContext(team, task); !context.isEmpty())
        lines << context;
    lines << placeLines(task);
    if (TeamCoordinator::recordsPullRequest(task))
        lines << QStringLiteral("Pull request: %1").arg(untrusted::oneLine(task.pullRequest));
    if (!task.headCommit.isEmpty())
        lines << QStringLiteral("Head commit: %1").arg(task.headCommit);
    if (!task.description.isEmpty())
        lines << QString{} << task.description;
    lines << QString{} << QStringLiteral("Acceptance criteria:");
    if (task.criteria.isEmpty())
        lines << QStringLiteral("(none written)");
    lines << steps::briefLines(task, false);
    lines << QString{};
    if (diff && diff->outsideBranch) {
        // T-38: work done in another worktree or repository, named by the hand to review.
        lines << (task.headCommit.isEmpty()
                      ? QStringLiteral("The branch has no commit of its own: review the pull "
                                       "request above.")
                      : QStringLiteral("The branch has no commit of its own: review the pull "
                                       "request above at its head commit."));
    } else if (!diff) {
        lines << QStringLiteral("The diff could not be read; read the branch in the worktree.");
    } else {
        QStringList files;
        for (const QString& file : diff->files)
            files.append(untrusted::escapedPath(file));
        lines << QStringLiteral("Changed files: %1")
                     .arg(files.isEmpty() ? QStringLiteral("none")
                                          : files.join(QStringLiteral(", ")));
        const QString shown = utf8Prefix(diff->diff.trimmed(), diffBytes);
        const QString quoted = shown.isEmpty() ? QString{} : untrusted::fencedDiff(shown);
        if (!quoted.isEmpty())
            lines << QString{} << quoted;
        else if (!shown.isEmpty())
            lines << QString{}
                  << QStringLiteral("The diff cannot be quoted safely in this message; read the "
                                    "changed files in the worktree.");
        if (shown.size() < diff->diff.trimmed().size())
            lines << QStringLiteral("The diff was shortened to fit one message; read the rest "
                                    "in the worktree.");
    }
    // The owner's limit is known to the reviewer, so its grading decides what the last pass does.
    if (task.round >= passLimit(team, task))
        lines << QString{}
              << QStringLiteral("This is the last review pass this team allows for the task "
                                "(Max review passes: %1). Grade each finding exactly. A p0 or p1 "
                                "finding, and any finding that breaks an acceptance criterion, a "
                                "required check or a mandatory rule, blocks the task. A p2 or nit "
                                "with behavior or preference impact and mandatory_rule false is "
                                "kept on the task and does not send it back.")
                     .arg(passLimit(team, task));
    if (task.missingVerdicts > 0)
        lines << QString{}
              << QStringLiteral("Your last reply to this round had no verdict line, so it was "
                                "not counted. Review again and end with the verdict line.");
    lines << QString{}
          << QStringLiteral("Read the developer's verification note with team_tasks for this "
                            "task. Check that the reported commands or CI runs cover the "
                            "acceptance criteria and match the head under review. Reuse "
                            "applicable results. Run only the specific checks whose evidence "
                            "is missing, unclear, stale or inappropriate, or that are needed "
                            "to investigate a concrete issue. Explain why you ran them and "
                            "report their results.");
    lines << QString{}
          << QStringLiteral("Review read-only against the criteria: say for each one whether it "
                            "is met, then each finding with file, line, severity and a one-line "
                            "summary. With findings, add the faifocode-findings-v1 block described "
                            "below. End with exactly one line: \"Verdict: findings\" or "
                            "\"Verdict: no findings\".");
    lines << QString{} << severityBlockGuide();
    // T-40: the place of this round, chosen when the task entered review.
    if (onPullRequest(task))
        lines << QString{}
              << QStringLiteral("This team reviews on the pull request: your reply, as you write "
                                "it, is posted as a review comment on %1, and the board keeps "
                                "only the verdict and the comment's link. Do not post it "
                                "yourself; the review stays read-only. The comment may be "
                                "public: write it in English, cite files by their path in the "
                                "repository, and name no folder of this computer and no "
                                "person.")
                     .arg(task.pullRequest);
    else if (team.reviewPlace == place::pullRequest)
        lines << QString{}
              << QStringLiteral("This team reviews on the pull request, but this task has no pull "
                                "request recorded, so this round is reviewed on the board: your "
                                "reply is the record.");
    return lines.join(QLatin1Char('\n'));
}

bool TeamCoordinator::reviewDiffPending(const qint64 teamId, const QString& reviewer) const {
    return reviewDiffs_.contains(diffKey(teamId, reviewer));
}

void TeamCoordinator::pumpReviews(const qint64 teamId) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    // A plan the owner waits on goes before the queued tasks, never into a running review.
    startPlanReview(teamId);
    team = mutableTeam(teamId);
    if (!team)
        return;
    // T-23: each idle reviewer takes the next task of its own queue.
    QStringList idle;
    for (const ReviewSlot& slot : std::as_const(team->reviews))
        if (slot.reviewing.isEmpty() && !slot.queue.isEmpty() &&
            !team->reviewingPlan(slot.reviewer) &&
            !reviewDiffs_.contains(diffKey(teamId, slot.reviewer)))
            idle.append(slot.reviewer);
    for (const QString& reviewer : std::as_const(idle)) {
        team = mutableTeam(teamId);
        const ReviewSlot* slot = team ? team->reviewSlot(reviewer) : nullptr;
        // A commit() below pumps again and may already have asked for this reviewer's diff.
        if (!slot || !team->member(reviewer) || !slot->reviewing.isEmpty() ||
            reviewDiffs_.contains(diffKey(teamId, reviewer)))
            continue;
        const Task* next = nextInReview(std::as_const(*team), *slot);
        if (!next) {
            // Every queued task left In review while it waited: the queue is emptied.
            const Team before = *team;
            team->reviewSlot(reviewer)->queue.clear();
            (void)commit(*team, before, QStringLiteral("daemon"), {});
            continue;
        }
        reviewDiffs_.insert(diffKey(teamId, reviewer));
        host_->askDiff(*team, *next,
                       [self = QPointer<TeamCoordinator>(this), teamId, reviewer, asked = *next,
                        repository = taskScope(*team, *next).repository,
                        integration = taskScope(*team, *next).integrationBranch](
                           const std::optional<TaskDiff>& diff) {
                           if (!self)
                               return;
                           self->reviewDiffs_.remove(diffKey(teamId, reviewer));
                           self->startReview(teamId, reviewer, asked, repository, integration,
                                             diff);
                       });
    }
}

void TeamCoordinator::startReview(const qint64 teamId, const QString& reviewerSession,
                                  const Task& asked, const QString& repository,
                                  const QString& integration, const std::optional<TaskDiff>& diff) {
    Team* team = mutableTeam(teamId);
    const ReviewSlot* slot = team ? team->reviewSlot(reviewerSession) : nullptr;
    const Member* reviewer = team ? team->member(reviewerSession) : nullptr;
    // The reviewer left, or took another review, while its diff was read.
    if (!slot || !reviewer || !slot->reviewing.isEmpty() || slot->queue.isEmpty() ||
        team->reviewingPlan(reviewerSession)) {
        if (team && !team->reviewingPlan(reviewerSession))
            pumpReviews(teamId);
        return;
    }
    // The diff is of one task's branch against the integration branch the team had. Another
    // task at the head of the queue, or another branch on either side, needs its own diff.
    const Task* next = nextInReview(std::as_const(*team), *slot);
    if (!next || next->id != asked.id || next->branch != asked.branch ||
        next->worktree != asked.worktree || next->baseCommit != asked.baseCommit ||
        next->headCommit != asked.headCommit || taskScope(*team, *next).repository != repository ||
        taskScope(*team, *next).integrationBranch != integration) {
        pumpReviews(teamId);
        return;
    }
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    const QString taskId = asked.id;
    const QString reviewerName = reviewer->name;
    ReviewSlot* taking = team->reviewSlot(reviewerSession);
    // The tasks queued before it left In review while they waited.
    while (!taking->queue.isEmpty() && taking->queue.takeFirst() != taskId) {
    }
    Task* task = team->task(taskId);
    // The limit was lowered while it waited: the leader decides, not another pass.
    if (QList<Update> limited; blockAtLoweredLimit(*team, *task, limited)) {
        commit(*team, before, QStringLiteral("daemon"), limited);
        return;
    }
    ++task->round;
    task->reviewer = reviewerSession;
    // T-40: the team's settings as the task enters this round; a change applies afterwards.
    const int cap = reviewCap(team->maxRounds);
    task->roundLimit = recordedRounds(
        task->arbitrationHead == task->headCommit ? std::max(cap, task->arbitratedRound) : cap);
    task->passLimit = recordedRounds(cap);
    task->reviewPlace = team->reviewPlace == place::pullRequest && recordsPullRequest(*task)
                            ? place::pullRequest
                            : place::board;
    const bool noPullRequest = team->reviewPlace == place::pullRequest && !onPullRequest(*task);
    task->reviewComment.clear();
    taking->reviewing = taskId;
    // Bound before it is sent: a review held while the team is paused, or one whose
    // message is still on its way, cannot be answered by another request.
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    taking->message = requestId;
    QString sent = (task->missingVerdicts > 0
                        ? QStringLiteral("Review round %1 sent to %2 again: the last reply had no "
                                         "verdict.")
                        : QStringLiteral("Review round %1 sent to %2."))
                       .arg(roundOf(task->round, roundLimit(*team, *task)), reviewerName);
    if (onPullRequest(*task))
        sent += QStringLiteral(" Its findings go to the pull request.");
    else if (noPullRequest)
        sent += QStringLiteral(" Reviewed on the board: the task has no pull request.");
    addHistory(*task, QStringLiteral("daemon"), QStringLiteral("review"), sent,
               {{QStringLiteral("round"), task->round},
                {QStringLiteral("reviewer"), reviewerName},
                {QStringLiteral("place"), task->reviewPlace}});
    const bool byLeader = reviewer->role == role::leader;
    QString body = reviewText(*team, *task, diff);
    if (byLeader)
        body = QStringLiteral("The team has no reviewer, so you review this task yourself, in "
                              "this conversation. This turn is a review: you may read, build and "
                              "test, but not change the work. The task's worktree is %1; read "
                              "and test it there by its path. Reply with the review and its "
                              "verdict line as a reviewer would; the team records it as yours.\n\n")
                   .arg(task->worktree) +
               body;
    const QString worktree = task->worktree;
    if (commit(
            *team, before, QStringLiteral("daemon"),
            {{.kind = QStringLiteral("review_requested"),
              .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 is in review (round %2)."))
                          .arg(taskId)
                          .arg(task->round),
              .taskId = taskId}}))
        return;
    // ADR 0140: the review reads the branch in the task's own worktree, which stays until the
    // work is merged; no worktree is made for the reviewer. A leader that reviews stays where
    // it is: it leads from its own checkout and reads the task's worktree by its path.
    wake(*team, {.teamId = team->id,
                 .teamName = team->name,
                 .toSession = reviewerSession,
                 .kind = QStringLiteral("review"),
                 .taskId = taskId,
                 .body = body,
                 .expectReply = true,
                 .id = requestId,
                 .pointAt = byLeader ? QString{} : worktree});
}

void TeamCoordinator::reviewFinished(const QString& reviewerSession, const QString& messageId,
                                     const QString& text, const bool noFindings,
                                     const QString& failure) {
    if (planReviewFinished(reviewerSession, messageId, text, noFindings, failure))
        return;
    // T-40: a verdict of a round on the pull request is posted there first, with the review
    // still bound, so a stale answer meanwhile is ignored as before.
    const Team* team = teamOf(reviewerSession);
    const ReviewSlot* slot = team ? team->reviewSlot(reviewerSession) : nullptr;
    const Task* task = slot && !slot->reviewing.isEmpty() ? team->task(slot->reviewing) : nullptr;
    const bool verdict = noFindings || reviewVerdict(text) != ReviewVerdict::none;
    // The severities of a verdict already posted are the board's, not a second comment.
    if (!task || slot->ungraded || task->state != state::inReview || !onPullRequest(*task) ||
        !failure.isEmpty() || !verdict || slot->message.isEmpty() || messageId != slot->message) {
        recordReview(reviewerSession, messageId, text, noFindings, failure, std::nullopt);
        return;
    }
    if (reviewComments_.contains(messageId))
        return;
    // No member's name in it: the comment may be on a public repository.
    const QString body =
        QStringList{QStringLiteral("**Team review of %1, round %2**")
                        .arg(task->id, roundOf(task->round, roundLimit(*team, *task))),
                    QString{}, utf8Prefix(publicText(text.trimmed(), *team, *task), commentBytes)}
            .join(QLatin1Char('\n'));
    // The request is answered and the answer is nowhere else: it is stored before GitHub is
    // asked, so a restart meanwhile records it (load()). Whether the comment was made is not
    // known then, and it is not posted twice.
    KeptVerdict posting = keep(text, noFindings, *task, reviewerSession);
    posting.posted = true;
    posting.commentError = QStringLiteral("daemon_restart");
    Team* stored = mutableTeam(team->id);
    const Team before = *stored;
    stored->reviewSlot(reviewerSession)->posting = std::move(posting);
    if (const auto failed = commit(*stored, before, QStringLiteral("daemon"), {}))
        qWarning("Unable to store a review verdict before posting it: %s",
                 qUtf8Printable(failed->message));
    // commit() may have replaced what the pointers above refer into.
    team = teamOf(reviewerSession);
    slot = team ? team->reviewSlot(reviewerSession) : nullptr;
    task = slot && slot->message == messageId ? team->task(slot->reviewing) : nullptr;
    if (!task)
        return;
    reviewComments_.insert(messageId);
    host_->askPostReviewComment(*team, *task, body,
                                [self = QPointer<TeamCoordinator>(this), reviewerSession, messageId,
                                 text, noFindings, failure](const ReviewComment& comment) {
                                    if (!self)
                                        return;
                                    self->reviewComments_.remove(messageId);
                                    self->recordReview(reviewerSession, messageId, text, noFindings,
                                                       failure, comment);
                                });
}

void TeamCoordinator::recordReview(const QString& reviewerSession, const QString& messageId,
                                   const QString& reply, const bool replyNoFindings,
                                   const QString& replyFailure,
                                   const std::optional<ReviewComment>& replyComment) {
    Team* team = mutableTeamOf(reviewerSession);
    const ReviewSlot* slot = team ? team->reviewSlot(reviewerSession) : nullptr;
    if (!slot || slot->reviewing.isEmpty())
        return;
    // Only the request this review was bound to answers it; an earlier or unrelated request
    // that ends now does not. Compatibility, and nothing else: a review that was in flight
    // in a journal written before reviews were bound has no id, and is matched as it was
    // then, by the reviewer and the task. No review started by this version is in that
    // state, held or sent.
    const bool unbound = slot->message.isEmpty();
    if (!unbound && messageId != slot->message)
        return;
    // The slot is a reviewer's, or the leader's while the team has no reviewer.
    const Member* member = team->member(reviewerSession);
    if (!member || (member->role != role::reviewer && member->role != role::leader))
        return;
    const bool byLeader = member->role == role::leader;
    const QString reviewerName = member->name;
    const Team before = *team;
    ReviewSlot* answered = team->reviewSlot(reviewerSession);
    const QString taskId = answered->reviewing;
    answered->reviewing.clear();
    answered->message.clear();
    // The answer to the request for a kept verdict's severities, or that request's failure,
    // records the kept verdict: it is never a review of its own.
    const std::optional<KeptVerdict> asked = std::exchange(answered->ungraded, std::nullopt);
    // A verdict whose comment was still being posted when the daemon stopped stands as well.
    const std::optional<KeptVerdict> posting = std::exchange(answered->posting, std::nullopt);
    const KeptVerdict* kept = asked                                ? &*asked
                              : posting && !replyFailure.isEmpty() ? &*posting
                                                                   : nullptr;
    const QString text = kept ? kept->text : reply;
    const bool noFindings = kept ? kept->noFindings : replyNoFindings;
    const QString failure = kept ? QString{} : replyFailure;
    const std::optional<ReviewComment> comment =
        !kept          ? replyComment
        : kept->posted ? std::optional(ReviewComment{kept->commentUrl, kept->commentError})
                       : std::nullopt;
    Task* task = team->task(taskId);
    QList<Update> updates;
    std::optional<TeamMessage> back;
    bool askAgain = false;
    // T-19: a reply without a verdict line is neither findings nor no findings.
    // A kept verdict had one; its stored text may be cut before that line.
    const bool noVerdict = !kept && !noFindings && reviewVerdict(text) == ReviewVerdict::none;
    if (task && task->state == state::inReview) {
        const QString findings = utf8Prefix(text.trimmed(), findingsBytes);
        const int round = task->round;
        const int limit = roundLimit(*team, *task);
        // T-40: on the pull request the board keeps the verdict and the comment's link; a
        // comment that could not be posted leaves the findings on the board, with why.
        const QString link = comment ? comment->url : QString{};
        if (comment)
            task->reviewComment = link;
        const auto verdictData = [&](const QString& verdict) {
            QJsonObject data{
                {QStringLiteral("verdict"),
                 noFindings ? QStringLiteral("no_findings") : QStringLiteral("findings")},
                {QStringLiteral("effective_outcome"), verdict},
                {QStringLiteral("round"), round},
                {QStringLiteral("place"), link.isEmpty() ? place::board : place::pullRequest}};
            if (!link.isEmpty())
                data.insert(QStringLiteral("comment_url"), link);
            else
                data.insert(QStringLiteral("text"), findings);
            if (comment && link.isEmpty())
                data.insert(QStringLiteral("comment_error"), comment->error);
            return data;
        };
        const auto where = [&] {
            if (!comment)
                return QString{};
            return link.isEmpty()
                       ? say(team->language,
                             QT_TRANSLATE_NOOP(
                                 "Team", " The comment could not be posted on the pull request "
                                         "(%1), so the findings are kept on the board."))
                             .arg(comment->error)
                       : say(team->language, QT_TRANSLATE_NOOP("Team", " On the pull request: %1"))
                             .arg(link);
        };
        bool cleanVerdict = noFindings;
        if (failure.isEmpty() && !noVerdict) {
            const KeptVerdict verdict =
                kept ? *kept : keep(text, noFindings, *task, reviewerSession);
            auto record = verdict.record;
            if (asked && replyFailure.isEmpty())
                if (auto graded = severitiesOf(verdict, reply, *task, reviewerSession))
                    record = std::move(graded);
            // Findings nobody can grade all block, so a minor one would cost a whole pass: the
            // same reviewer is asked once for the severities alone. The round goes on, and the
            // leader has nothing to do. A verdict without a full commit cannot be graded.
            if (!asked && record && record->legacy && review_policy::revision(task->headCommit)) {
                answered->reviewing = taskId;
                answered->message = QUuid::createUuid().toString(QUuid::WithoutBraces);
                answered->ungraded = verdict;
                answered->ungraded->posted = comment.has_value();
                answered->ungraded->commentUrl = comment ? comment->url : QString{};
                answered->ungraded->commentError = comment ? comment->error : QString{};
                addHistory(*task, QStringLiteral("daemon"), QStringLiteral("review"),
                           say(team->language,
                               QT_TRANSLATE_NOOP("Team", "Round %1: the verdict came without "
                                                         "readable severities. %2 is asked for "
                                                         "them once, in the same round."))
                               .arg(round)
                               .arg(reviewerName),
                           {{QStringLiteral("round"), round},
                            {QStringLiteral("reviewer"), reviewerName},
                            {QStringLiteral("place"), task->reviewPlace},
                            {QStringLiteral("asks"), QStringLiteral("severities")}});
                const TeamMessage ask{.teamId = team->id,
                                      .teamName = team->name,
                                      .toSession = reviewerSession,
                                      .kind = QStringLiteral("review"),
                                      .taskId = taskId,
                                      .body = severitiesText(*team, *task, *answered->ungraded),
                                      .expectReply = true,
                                      .id = answered->message,
                                      .pointAt = byLeader ? QString{} : task->worktree};
                if (!commit(*team, before, QStringLiteral("daemon"), {}))
                    wake(*team, ask);
                return;
            }
            task->missingVerdicts = 0;
            task->reviewFindings = std::move(record);
            cleanVerdict =
                task->reviewFindings ? !review_policy::blocks(*task->reviewFindings) : noFindings;
        }
        // The last pass the team's owner allows: findings that are p2 or nit and break no
        // requirement, required check or mandatory rule are kept on the task instead of
        // sending it around again. Anything else still blocks at the limit.
        bool acceptedAtLimit = false;
        if (!cleanVerdict && failure.isEmpty() && !noVerdict && task->reviewFindings &&
            round >= passLimit(*team, *task))
            if (const auto accepted = review_policy::acceptedAtLimit(*task->reviewFindings)) {
                task->reviewFindings = *accepted;
                cleanVerdict = acceptedAtLimit = true;
            }
        // Asked and still not readable: minor findings block too, and the team is told why.
        const bool unstructured = task->reviewFindings && task->reviewFindings->legacy;
        const bool ungraded = asked && unstructured;
        const bool unknownCommit = unstructured && !review_policy::revision(task->headCommit);
        // Findings the developer closes by fixing them need no further pass, so they go back to
        // it at the limit too instead of waiting for the leader.
        const bool byDeveloper =
            !cleanVerdict && failure.isEmpty() && !noVerdict && developerCloses(*team, *task);
        // T-75 (ADR 0114 §7): every verdict is a line for the leader. At the round limit the
        // same line is the `round_limit` warning, so the leader reads it once. Findings below
        // the limit go straight back to the task's owner, who starts a turn for them: that
        // line is context for the leader's next digest, not a reason to start one.
        const auto told = [&](const bool withFindings, const bool atLimit) {
            updates.append(
                {.kind = atLimit ? QStringLiteral("round_limit") : QStringLiteral("verdict"),
                 .text = verdict_line::text(
                     {.taskId = taskId,
                      .pullRequest = task->pullRequest,
                      .round = round,
                      .limit = limit == noReviewCap ? 0 : shownLimit(limit, round),
                      .reviewer = reviewerName,
                      .findings = withFindings,
                      .atLimit = atLimit,
                      .ready = cleanVerdict,
                      .ungraded = ungraded,
                      .unknownCommit = unknownCommit,
                      .developerCloses = byDeveloper,
                      .reply = text,
                      .language = team->language}),
                 .taskId = taskId,
                 .actionable = atLimit || !withFindings || task->owner.isEmpty(),
                 .data = {{QStringLiteral("verdict"), withFindings ? QStringLiteral("findings")
                                                                   : QStringLiteral("no_findings")},
                          {QStringLiteral("round"), round},
                          {QStringLiteral("reviewer"), reviewerName}}});
        };
        if (!failure.isEmpty()) {
            task->round = std::max(0, task->round - 1);
            task->reviewBlock = QStringLiteral("review_interrupted");
            addHistory(*task, QStringLiteral("daemon"), QStringLiteral("review_interrupted"),
                       QStringLiteral("Review interrupted; no content round counted."),
                       {{QStringLiteral("round"), round},
                        {QStringLiteral("content_round_counted"), false}});
            task->resumeState = state::inProgress;
            task->question =
                say(team->language,
                    QT_TRANSLATE_NOOP("Team", "The review of round %1 did not finish (%2). Hand "
                                              "the task to review again, or hand it over."))
                    .arg(round)
                    .arg(failure);
            applyMove(*team, *task, state::blocked, QStringLiteral("daemon"), task->question,
                      updates);
        } else if (noVerdict) {
            // Not counted: the round is asked again, as the same round, a bounded number of
            // times; then the leader is asked once.
            --task->round;
            ++task->missingVerdicts;
            askAgain = task->missingVerdicts <= verdictRetries;
            addHistory(
                *task, reviewerSession, QStringLiteral("verdict"),
                (askAgain
                     ? say(team->language,
                           QT_TRANSLATE_NOOP("Team",
                                             "Round %1: no verdict. The reply had no verdict "
                                             "line; the round is not counted and the "
                                             "reviewer is asked again."))
                     : say(team->language,
                           QT_TRANSLATE_NOOP("Team", "Round %1: no verdict again. The round is not "
                                                     "counted; the leader decides.")))
                    .arg(round),
                {{QStringLiteral("verdict"), verdictName(ReviewVerdict::none)},
                 {QStringLiteral("round"), round},
                 {QStringLiteral("text"), findings}});
            if (askAgain) {
                // The same reviewer is asked again, first.
                answered->queue.removeAll(taskId);
                answered->queue.prepend(taskId);
            } else {
                // One line for the leader: the blocked task says why.
                task->resumeState = state::inProgress;
                task->reviewBlock = QStringLiteral("no_verdict");
                task->question = noVerdictQuestion(team->language, round, task->missingVerdicts);
                applyMove(*team, *task, state::blocked, QStringLiteral("daemon"), task->question,
                          updates);
            }
        } else if (cleanVerdict) {
            addHistory(
                *task, reviewerSession, QStringLiteral("verdict"),
                (noFindings
                     ? say(team->language, QT_TRANSLATE_NOOP("Team", "Round %1: no findings."))
                           .arg(round)
                 : acceptedAtLimit
                     ? say(team->language,
                           QT_TRANSLATE_NOOP("Team", "Round %1: minor findings only, kept on the "
                                                     "task at the last review pass."))
                           .arg(round)
                     : say(team->language,
                           QT_TRANSLATE_NOOP("Team", "Round %1: nonblocking findings."))
                           .arg(round)) +
                    where(),
                verdictData(noFindings        ? QStringLiteral("no_findings")
                            : acceptedAtLimit ? QStringLiteral("accepted_at_limit")
                                              : QStringLiteral("nonblocking_findings")));
            applyMove(
                *team, *task, state::ready, QStringLiteral("daemon"),
                noFindings ? say(team->language, QT_TRANSLATE_NOOP("Team", "reviewed, no findings"))
                : acceptedAtLimit
                    ? say(team->language,
                          QT_TRANSLATE_NOOP("Team", "last review pass, minor findings only"))
                    : say(team->language,
                          QT_TRANSLATE_NOOP("Team", "reviewed, nonblocking preferences only")),
                updates);
            told(!noFindings, false);
            // Without a record the task does not stay Ready: commit() blocks it.
            if (!completion::seal(*team, *task, byLeader ? "leader_review" : "independent_review",
                                  reviewerSession,
                                  host_->completionRepository(*team, *task).value_or(QString{})))
                qWarning("Team %lld: %s was not accepted: the verdict is not from its reviewer.",
                         static_cast<long long>(team->id), qUtf8Printable(task->id));
            offerMerges(*team, updates);
        } else {
            addHistory(
                *task, reviewerSession, QStringLiteral("verdict"),
                say(team->language, QT_TRANSLATE_NOOP("Team", "Round %1: findings.")).arg(round) +
                    (ungraded
                         ? say(team->language,
                               QT_TRANSLATE_NOOP("Team", " No usable severities, also when asked "
                                                         "again: every finding blocks."))
                         : QString{}) +
                    where(),
                verdictData(QStringLiteral("findings")));
            if (round >= limit && !byDeveloper) {
                // Past the limit the leader decides (ADR 0114 §2); with one round, after it.
                task->resumeState = state::inProgress;
                task->reviewBlock = QStringLiteral("round_limit");
                task->question =
                    roundLimitQuestion(team->language, round, shownLimit(limit, round));
                if (!link.isEmpty())
                    task->question +=
                        say(team->language, QT_TRANSLATE_NOOP("Team", " The findings: %1"))
                            .arg(link);
                told(true, true);
                applyMove(*team, *task, state::blocked, QStringLiteral("daemon"), task->question,
                          updates);
            } else {
                told(true, false);
                applyMove(
                    *team, *task, state::inProgress, QStringLiteral("daemon"),
                    say(team->language, QT_TRANSLATE_NOOP("Team", "review round %1 found issues"))
                        .arg(round),
                    updates);
                back = TeamMessage{
                    .teamId = team->id,
                    .teamName = team->name,
                    .toSession = task->owner,
                    .kind = QStringLiteral("review"),
                    .taskId = taskId,
                    .body =
                        QStringList{
                            QStringLiteral("Team %1: the review of %2 \"%3\" (round %4) found "
                                           "issues.")
                                .arg(team->name, taskId, task->title, roundOf(round, limit)),
                            QString{},
                            link.isEmpty()
                                ? findings
                                : QStringLiteral("The findings are in the review comment %1:\n\n%2")
                                      .arg(link, findings),
                            QString{},
                            byDeveloper
                                ? QStringLiteral(
                                      "Every finding is p2 or nit, and this team lets you close "
                                      "them. Fix all of them on a new commit, run the task's "
                                      "checks "
                                      "again, mark every criterion met, and move the task to "
                                      "in_review with team_task_update and a note that names the "
                                      "new commit with the checks you ran on it and their "
                                      "results: it becomes Ready without another review.")
                                : QStringLiteral("Fix them, commit, and move the task to in_review "
                                                 "again with team_task_update.")}
                            .join(QLatin1Char('\n'))};
            }
        }
    }
    if (commit(*team, before, QStringLiteral("daemon"), updates))
        return;
    // commit() sent the next review of this reviewer, or the same one asked again.
    if (back)
        wake(*team, *back);
}

} // namespace faifocode::daemon::teams

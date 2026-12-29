// T-23: a team has up to three reviewers (ADR 0114 §2). Each task in review goes to one of
// them: the reviewer of its last round while that one is on the team, else the one with the
// least to do. An idle slot can take queued work from the busiest other one. A reviewer that leaves
// hands its reviews over. With no reviewer the leader holds the one slot and reviews in its own
// conversation, until a reviewer joins and takes it over.
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"
#include "teams/TeamRules.h"

#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

// What a reviewer has to do: the review in flight, a plan's among them, and the queue.
qsizetype reviewLoad(const Team& team, const ReviewSlot& slot) {
    return slot.queue.size() + (slot.reviewing.isEmpty() ? 0 : 1) +
           (team.reviewingPlan(slot.reviewer) ? 1 : 0);
}

ReviewSlot* leastLoaded(Team& team, const QString& except = {}) {
    ReviewSlot* chosen = nullptr;
    for (ReviewSlot& slot : team.reviews)
        if (slot.reviewer != except &&
            (!chosen || reviewLoad(team, slot) < reviewLoad(team, *chosen)))
            chosen = &slot;
    return chosen;
}

} // namespace

void TeamCoordinator::queueReview(Team& team, const Task& task) {
    if (team.reviewPending(task.id))
        return;
    ReviewSlot* slot = team.reviewSlot(task.reviewer);
    if (!slot)
        slot = leastLoaded(team);
    if (slot)
        slot->queue.append(task.id);
    else
        team.reviewQueue.append(task.id);
}

bool TeamCoordinator::developerCloses(const Team& team, const Task& task) {
    const Member* developer = team.member(task.owner);
    return team.developerFixesMinor && developer && developer->role == role::developer &&
           task.round >= 1 && task.reviewFindings &&
           review_policy::developerFixable(*task.reviewFindings);
}

bool TeamCoordinator::fixVerified(const Team& team, const Task& task) const {
    static const QRegularExpression commits(QStringLiteral("\\b[0-9a-f]{7,40}\\b"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression word(QStringLiteral("\\p{L}"));
    // A commit alone records no check.
    const auto names = [&task](QString text) {
        bool named = false;
        for (auto it = commits.globalMatch(text); it.hasNext() && !named;)
            named = task.headCommit.startsWith(it.next().captured(), Qt::CaseInsensitive);
        return named && text.remove(commits).contains(word);
    };
    // Only a recorded note counts: team_task_update records its note just before it moves the
    // task, while the question it also takes is kept nowhere when a task goes to review.
    for (qsizetype index = task.history.size() - 1; index >= 0; --index) {
        const HistoryEntry& entry = task.history.at(index);
        if (entry.kind == QStringLiteral("verdict"))
            return false;
        if (entry.kind == QStringLiteral("note") && entry.actor == task.owner &&
            names(wholeHistoryText(team.id, task.id, index).value_or(entry.text)))
            return true;
    }
    return false;
}

bool TeamCoordinator::closeMinorFixes(Team& team, Task& task, const QString& actor,
                                      QList<Update>& updates) {
    if (task.owner != actor || !developerCloses(team, task))
        return false;
    const QString at = nowIso();
    const auto fixed =
        review_policy::developerFixes(*task.reviewFindings, task.headCommit, actor, at);
    if (!fixed)
        return false;
    const QString reviewed = task.reviewFindings->revision;
    task.reviewFindings = *fixed;
    addHistory(task, actor, QStringLiteral("findings_resolved"),
               say(team.language, QT_TRANSLATE_NOOP("Team", "P2 findings fixed by the developer "
                                                            "and checked again; no further review "
                                                            "pass.")),
               {{QStringLiteral("route"), QStringLiteral("developer_verified_fix")},
                {QStringLiteral("reviewed_revision"), reviewed},
                {QStringLiteral("revision"), task.headCommit},
                {QStringLiteral("resolutions"),
                 review_policy::toJson(*fixed).value(QStringLiteral("findings"))},
                {QStringLiteral("at"), at}});
    applyMove(team, task, state::ready, actor,
              say(team.language, QT_TRANSLATE_NOOP("Team", "p2 findings fixed by the developer")),
              updates);
    // Without a record the task does not stay Ready: commit() blocks it.
    if (!completion::seal(team, task, QStringLiteral("developer_verified_fix"), actor,
                          host_->completionRepository(team, task).value_or(QString{})))
        qWarning("Team %lld: %s was not accepted: not its developer's to close.",
                 static_cast<long long>(team.id), qUtf8Printable(task.id));
    offerMerges(team, updates);
    return true;
}

void TeamCoordinator::dropReview(Team& team, const QString& taskId) {
    team.reviewQueue.removeAll(taskId);
    for (ReviewSlot& slot : team.reviews) {
        slot.queue.removeAll(taskId);
        if (slot.reviewing == taskId) {
            slot.reviewing.clear();
            slot.message.clear();
            slot.ungraded.reset();
            slot.posting.reset();
        }
    }
}

void TeamCoordinator::reviewerJoined(Team& team, const QString& sessionId) {
    if (team.reviewSlot(sessionId))
        return;
    team.reviews.append({.reviewer = sessionId});
    // What waited while the team had no reviewer is this one's now.
    team.reviews.last().queue = team.reviewQueue;
    team.reviewQueue.clear();
}

bool TeamCoordinator::rebalanceReviewQueues(Team& team) {
    const auto& reviews = std::as_const(team.reviews);
    if (reviews.size() < 2)
        return false;
    const auto idle = std::find_if(reviews.cbegin(), reviews.cend(), [&](const ReviewSlot& slot) {
        return reviewLoad(std::as_const(team), slot) == 0;
    });
    if (idle == reviews.cend())
        return false;
    const qsizetype idleIndex = idle - reviews.cbegin();
    // The busiest first; equal loads keep the team's order.
    QList<qsizetype> sources;
    for (qsizetype index = 0; index < reviews.size(); ++index)
        if (index != idleIndex)
            sources.append(index);
    std::stable_sort(sources.begin(), sources.end(), [&](qsizetype left, qsizetype right) {
        return reviewLoad(std::as_const(team), reviews.at(left)) >
               reviewLoad(std::as_const(team), reviews.at(right));
    });
    for (const qsizetype sourceIndex : std::as_const(sources))
        if (moveQueuedReview(team, sourceIndex, idleIndex))
            return true;
    return false;
}

bool TeamCoordinator::moveQueuedReview(Team& team, qsizetype sourceIndex, qsizetype idleIndex) {
    const ReviewSlot& source = std::as_const(team.reviews).at(sourceIndex);
    bool keepNext = source.reviewing.isEmpty();
    for (qsizetype i = 0; i < source.queue.size(); ++i) {
        const QString& id = source.queue.at(i);
        const Task* task = std::as_const(team).task(id);
        if (!task || task->state != state::inReview || id == source.reviewing)
            continue;
        // If the source has no review in flight, it can take its own first task.
        // Its diff may already be on the way.
        if (keepNext) {
            keepNext = false;
            continue;
        }
        // A later round or a retry stays with the reviewer that already saw the task.
        if (task->reviewer == source.reviewer)
            continue;
        const QString moved = team.reviews[sourceIndex].queue.takeAt(i);
        team.reviews[idleIndex].queue.append(moved);
        return true;
    }
    return false;
}

void TeamCoordinator::reviewerLeft(Team& team, const QString& sessionId) {
    const ReviewSlot* leaving = team.reviewSlot(sessionId);
    if (!leaving)
        return;
    const ReviewSlot slot = *leaving;
    team.reviews.removeIf([&](const ReviewSlot& entry) { return entry.reviewer == sessionId; });
    QStringList handed = slot.queue;
    if (!slot.reviewing.isEmpty()) {
        // The review it had not finished is sent again as the same round, first.
        if (Task* task = team.task(slot.reviewing); task && task->state == state::inReview) {
            task->round = std::max(0, task->round - 1);
            task->missingVerdicts = 0;
        }
        handed.removeAll(slot.reviewing);
        handed.prepend(slot.reviewing);
    }
    for (Task& task : team.tasks)
        if (task.reviewer == sessionId)
            task.reviewer.clear();
    if (handed.isEmpty())
        return;
    if (ReviewSlot* other = leastLoaded(team)) {
        // The review in flight goes first; the rest keep their order behind the other's.
        if (!slot.reviewing.isEmpty())
            other->queue.prepend(handed.takeFirst());
        other->queue.append(handed);
    } else {
        team.reviewQueue = handed + team.reviewQueue;
    }
}

void TeamCoordinator::syncLeaderReview(Team& team) {
    const Member* leader = team.memberWithRole(role::leader);
    if (!leader)
        return;
    const QString session = leader->sessionId;
    const bool reviews = team.count(role::reviewer) == 0 && leaderReviews(team);
    if (reviews && !team.reviewSlot(session))
        reviewerJoined(team, session);
    else if (!reviews && team.reviewSlot(session))
        reviewerLeft(team, session);
}

bool TeamCoordinator::leaderReviews(const Team& team) const {
    const Member* leader = team.memberWithRole(role::leader);
    const auto found = leader ? candidate(leader->sessionId) : std::nullopt;
    return found && !rules::leaderCanReview(team, found->provider);
}

QString TeamCoordinator::reviewerFor(const Team& team, const QString& sessionId) {
    if (team.reviews.size() == 1)
        return team.reviews.first().reviewer;
    // A developer's reviewer: the one with its task in review, else the one of its last round.
    QStringList found;
    for (const Task& task : team.tasks) {
        if (task.owner != sessionId || task.state == state::done)
            continue;
        QString reviewer;
        if (const ReviewSlot* slot = team.reviewSlotOf(task.id))
            reviewer = slot->reviewer;
        else if (team.reviewSlot(task.reviewer))
            reviewer = task.reviewer;
        if (!reviewer.isEmpty() && !found.contains(reviewer))
            found.append(reviewer);
    }
    return found.size() == 1 ? found.first() : QString{};
}

} // namespace faifocode::daemon::teams

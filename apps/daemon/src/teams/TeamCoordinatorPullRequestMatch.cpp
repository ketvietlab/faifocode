// SPDX-License-Identifier: MPL-2.0
// ADR 0118: which pull request is a task's, and whether it still carries the work the task was
// accepted for when the leader is told to merge it.
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QRegularExpression>
#include <QTimer>

namespace faifocode::daemon::teams {
namespace {

const QString pullRequestKind = QStringLiteral("pull_request");

bool isFullCommit(const QString& text) {
    static const QRegularExpression commit(QStringLiteral("\\A[0-9a-f]{40}\\z"));
    return commit.match(text).hasMatch();
}

bool answered(const PullRequestFact& fact) {
    return fact.error.isEmpty() && !fact.state.isEmpty() && isFullCommit(fact.headCommit) &&
           fact.fromFork.has_value();
}

// Why an open pull request that was read does not carry the accepted work; empty when it does.
QString mismatch(const Team& team, const Task& task, const PullRequestFact& fact) {
    const QString url = task.pullRequest.trimmed();
    if (fact.fromFork.value_or(true))
        return QStringLiteral("%1 comes from a fork, so others can change it at any time, and %2 "
                              "is not offered for merging. Record the pull request of the task's "
                              "own branch %3 with team_task_update.")
            .arg(url, task.id, task.branch);
    // Work in another repository than the task's has a base branch of its own.
    const QString integration = taskScope(team, task).integrationBranch;
    if (task.acceptance && fact.repositoryId == task.acceptance->repositoryId &&
        fact.baseBranch != integration)
        return QStringLiteral("%1 goes into %2, not into %3, so %4 is not offered for merging. "
                              "Change its base branch.")
            .arg(url, fact.baseBranch, integration, task.id);
    if (fact.headCommit != task.headCommit)
        return QStringLiteral("%1 is at %2, but %3 was accepted at %4, so it is not offered for "
                              "merging. Have the accepted commit pushed, or have the task handed "
                              "to review again at the commit of the pull request.")
            .arg(url, fact.headCommit.left(12), task.id, task.headCommit.left(12));
    return {};
}

} // namespace

QString TeamCoordinator::lastPullRequestNote(const Task& task) {
    for (auto it = task.history.crbegin(); it != task.history.crend(); ++it)
        if (it->kind == pullRequestKind)
            return it->text;
    return {};
}

QString TeamCoordinator::pinnedMerge(const Task& task) {
    // The leader may paste this in a shell.
    static const QRegularExpression plain(QStringLiteral("\\Ahttps://[A-Za-z0-9._/-]+\\z"));
    const QString url = task.pullRequest.trimmed();
    return QStringLiteral("Merge only the accepted commit: gh pr merge %1 --match-head-commit %2 "
                          "(and the merge method).")
        .arg(plain.match(url).hasMatch() ? url : QStringLiteral("<pull request>"), task.headCommit);
}

void TeamCoordinator::askBeforeMerge(const qint64 teamId, const QString& url) {
    auto& pending = pullRequestWakes_[teamId];
    if (!pending.contains(url.trimmed()))
        pending.append(url.trimmed());
    // After the change that asked for it is stored. A check under way asks again when it ends.
    QTimer::singleShot(0, this, [this, teamId] { checkPullRequests(teamId); });
}

bool TeamCoordinator::pullRequestCarriesWork(Team& team, Task& task, const PullRequestFacts* fresh,
                                             const bool askMissing, QList<Update>& updates) {
    const QString url = task.pullRequest.trimmed();
    if (!fresh || !fresh->contains(url)) {
        if (!fresh || askMissing)
            askBeforeMerge(team.id, url);
        return false;
    }
    // A newer answer is on its way: this one was asked for before the task was ready.
    if (pullRequestWakes_.value(team.id).contains(url))
        return false;
    const PullRequestFact fact = fresh->value(url);
    // The pull request's own state is told where it is read (applyPullRequestFacts).
    if (fact.state == QStringLiteral("merged") || fact.state == QStringLiteral("closed"))
        return false;
    const QString problem =
        answered(fact)
            ? mismatch(team, task, fact)
            : QStringLiteral("%1 could not be read, so %2 is not offered for merging yet. It is "
                             "asked again at each check. Until then, merge it only after seeing "
                             "for yourself that its head is the accepted commit %3.")
                  .arg(url, task.id, task.headCommit);
    if (problem.isEmpty())
        return true;
    if (lastPullRequestNote(task) == problem)
        return false;
    addHistory(task, QStringLiteral("daemon"), pullRequestKind, problem,
               {{QStringLiteral("pull_request"), url},
                {QStringLiteral("head_commit"), fact.headCommit},
                {QStringLiteral("error"), fact.error}});
    updates.append({.kind = QStringLiteral("pull_request_unchecked"),
                    .text = QStringLiteral("%1: %2").arg(task.id, problem),
                    .taskId = task.id,
                    .actionable = true});
    return false;
}

void TeamCoordinator::withdrawMovedOffers(Team& team, const PullRequestFacts& facts) {
    for (Task& task : team.tasks) {
        const auto fact = facts.constFind(task.pullRequest.trimmed());
        if (task.state != state::ready || !task.mergeOffered || fact == facts.cend() ||
            fact->state != QStringLiteral("open") || !answered(*fact))
            continue;
        if (const QString problem = mismatch(team, task, *fact); !problem.isEmpty())
            withdrawMergeOffer(team, task, problem);
    }
}

void TeamCoordinator::applyPullRequestLinks(const qint64 teamId,
                                            const QHash<QString, PullRequestLink>& links) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    const Team before = *team;
    QList<Update> updates;
    if (const auto plan = links.constFind(QStringLiteral("plan")); plan != links.cend())
        linkPlanPullRequest(*team, *plan, updates);
    for (Task& task : team->tasks) {
        const auto link = links.constFind(task.id);
        // Only a task still without one: the person's own record is never replaced. The answer is
        // for the branches that were asked about.
        if (link == links.cend() || task.state == state::done ||
            !task.pullRequest.trimmed().isEmpty() || link->branch != task.branch ||
            link->integration != taskScope(*team, task).integrationBranch)
            continue;
        if (!link->url.isEmpty()) {
            task.pullRequest = link->url;
            const QString text = QStringLiteral("%1 was opened from branch %2 and is linked.")
                                     .arg(task.pullRequest, task.branch);
            addHistory(task, QStringLiteral("daemon"), pullRequestKind, text,
                       {{QStringLiteral("pull_request"), task.pullRequest},
                        {QStringLiteral("state"), QStringLiteral("open")}});
            updates.append({.kind = QStringLiteral("pull_request_linked"),
                            .text = QStringLiteral("%1: %2").arg(task.id, text),
                            .taskId = task.id,
                            .actionable = true});
            continue;
        }
        const QString last = lastPullRequestNote(task);
        // A remote that does not answer is noted once and wakes nobody.
        const QString note =
            link->unanswered
                ? QStringLiteral("GitHub did not answer whether branch %1 has a pull request. It "
                                 "is asked again at each check.")
                      .arg(task.branch)
                : QStringLiteral("No pull request is linked. %1 Or record the right one with "
                                 "team_task_update.")
                      .arg(link->problem);
        if (last == note || (link->unanswered && !last.isEmpty()) ||
            (!link->unanswered && link->problem.isEmpty()))
            continue;
        addHistory(task, QStringLiteral("daemon"), pullRequestKind, note);
        updates.append({.kind = QStringLiteral("pull_request_unchecked"),
                        .text = QStringLiteral("%1: %2").arg(task.id, note),
                        .taskId = task.id,
                        .actionable = !link->unanswered});
    }
    if (updates.isEmpty())
        return;
    if (commit(*team, before, QStringLiteral("daemon"), updates))
        qWarning("Unable to record the pull requests of team %lld.",
                 static_cast<long long>(teamId));
}

} // namespace faifocode::daemon::teams

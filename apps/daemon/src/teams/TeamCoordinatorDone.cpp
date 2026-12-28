// ADR 0118: a task is done when its pull request is merged on the remote, or when the leader
// closes it by hand. Git's own rule (TeamCoordinatorMerges.cpp) stays for tasks merged locally.
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QDateTime>
#include <QDir>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

const QString pullRequestKind = QStringLiteral("pull_request");

bool isPullRequestUrl(const QString& text) {
    static const QRegularExpression url(QStringLiteral("^https?://\\S+$"));
    return url.match(text.trimmed()).hasMatch();
}

bool isCommit(const QString& text) {
    static const QRegularExpression commit(QStringLiteral("^[0-9a-fA-F]{7,40}$"));
    return commit.match(text.trimmed()).hasMatch();
}

// The state the board last saw the task's pull request in, from its history entries.
QString lastPullRequestState(const Task& task) {
    for (auto it = task.history.crbegin(); it != task.history.crend(); ++it)
        if (it->kind == pullRequestKind &&
            !it->data.value(QStringLiteral("state")).toString().isEmpty())
            return it->data.value(QStringLiteral("state")).toString();
    return {};
}

} // namespace

bool TeamCoordinator::recordsPullRequest(const Task& task) {
    return isPullRequestUrl(task.pullRequest);
}

void TeamCoordinator::setPullRequestPeriod(const int periodMs, const int minimumGapMs) {
    pullRequestPeriod_ = periodMs;
    pullRequestGap_ = minimumGapMs;
    pullRequestCheckedAt_.clear();
    if (pullRequestTimer_)
        pullRequestTimer_->setInterval(periodMs);
}

void TeamCoordinator::wakePullRequest(const qint64 teamId, const QString& route) {
    const Team* current = team(teamId);
    if (!current)
        return;
    auto& pending = pullRequestWakes_[teamId];
    for (const auto& task : current->tasks) {
        const auto url = task.pullRequest.trimmed();
        if (task.state != state::done && url.compare(route, Qt::CaseInsensitive) == 0 &&
            !pending.contains(url))
            pending.append(url);
    }
    schedulePullRequestWake(teamId);
}

void TeamCoordinator::schedulePullRequestWake(const qint64 teamId) {
    if (pullRequestWakes_.value(teamId).isEmpty() || pullRequestChecks_.contains(teamId) ||
        pullRequestWakeTimers_.contains(teamId))
        return;
    pullRequestWakeTimers_.insert(teamId);
    QTimer::singleShot(3000, this, [this, teamId] {
        pullRequestWakeTimers_.remove(teamId);
        checkPullRequests(teamId);
    });
}

void TeamCoordinator::checkPullRequests(const qint64 teamId) {
    if (!pullRequestTimer_) {
        // One timer for every team: a merge made while nobody reads the team is still seen.
        pullRequestTimer_ = new QTimer(this);
        pullRequestTimer_->setInterval(pullRequestPeriod_);
        connect(pullRequestTimer_, &QTimer::timeout, this, [this] {
            const QList<qint64> ids = teams_.keys();
            for (const qint64 id : ids)
                checkPullRequests(id);
        });
        pullRequestTimer_->start();
    }
    const Team* team = this->team(teamId);
    if (!team || pullRequestChecks_.contains(teamId))
        return;
    host_->watchPullRequests(*team);
    QStringList urls;
    for (const Task& task : team->tasks)
        if (task.state != state::done && isPullRequestUrl(task.pullRequest) &&
            !urls.contains(task.pullRequest.trimmed()))
            urls.append(task.pullRequest.trimmed());
    // T-3: a task with work and a branch but no pull request may have one a workflow opened.
    QList<Task> unlinked;
    for (const Task& task : team->tasks)
        if (task.state != state::done && task.state != state::todo &&
            task.pullRequest.trimmed().isEmpty() && !task.branch.trimmed().isEmpty())
            unlinked.append(task);
    // Planning by pull request: the plan branch's pull request is found and watched as a
    // task's is, under the reserved id "plan" (task ids are T-<n>).
    if (team->planningPullRequestOpen()) {
        if (team->planPullRequest.isEmpty())
            unlinked.append(Task{.id = QStringLiteral("plan"), .branch = team->planBranch()});
        else if (!urls.contains(team->planPullRequest))
            urls.append(team->planPullRequest);
    }
    auto& pending = pullRequestWakes_[teamId];
    pending.removeIf([&urls](const QString& url) { return !urls.contains(url); });
    QStringList priority;
    while (!pending.isEmpty() && priority.size() < maxPullRequestsPerCheck)
        priority.append(pending.takeFirst());
    if (pending.isEmpty())
        pullRequestWakes_.remove(teamId);
    if (urls.isEmpty() && unlinked.isEmpty())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto last = pullRequestCheckedAt_.constFind(teamId);
    const bool poll = last == pullRequestCheckedAt_.cend() || now - *last >= pullRequestGap_;
    if (!poll && priority.isEmpty())
        return;
    if (poll)
        pullRequestCheckedAt_.insert(teamId, now);
    if (poll && !unlinked.isEmpty() && !pullRequestLinks_.contains(teamId)) {
        pullRequestLinks_.insert(teamId);
        host_->askPullRequestLinks(*team, unlinked,
                                   [self = QPointer<TeamCoordinator>(this),
                                    teamId](const QHash<QString, PullRequestLink>& links) {
                                       if (!self)
                                           return;
                                       self->pullRequestLinks_.remove(teamId);
                                       self->applyPullRequestLinks(teamId, links);
                                   });
    }
    if (urls.isEmpty())
        return;
    // Bounded: one request per pull request, at most a page of them per check. The page starts
    // where the last check stopped asking, in sorted order and wrapping around, so the board is
    // gone through in turn and a pull request that never answers (it ends its batch) is asked
    // again only after every other one was: each check asks at least one, so every pull
    // request is asked within as many checks as there are pull requests.
    std::sort(urls.begin(), urls.end());
    const QString cursor = pullRequestCursor_.value(teamId);
    const int start =
        static_cast<int>(std::lower_bound(urls.cbegin(), urls.cend(), cursor) - urls.cbegin()) %
        static_cast<int>(urls.size());
    QStringList page = priority;
    int scanned = 0;
    if (poll) {
        for (; scanned < urls.size() && page.size() < maxPullRequestsPerCheck; ++scanned) {
            const QString& url = urls.at((start + scanned) % urls.size());
            if (!page.contains(url))
                page.append(url);
        }
    }
    const QString afterPage = urls.at((start + scanned) % urls.size());
    pullRequestChecks_.insert(teamId);
    host_->askPullRequests(*team, page,
                           [self = QPointer<TeamCoordinator>(this), teamId, page, afterPage,
                            poll](const QHash<QString, PullRequestFact>& facts) {
                               if (!self)
                                   return;
                               self->pullRequestChecks_.remove(teamId);
                               // A batch that stopped early leaves the rest out or cut short: the
                               // next check starts at the first one it did not ask all of.
                               QString next = afterPage;
                               for (const QString& url : page)
                                   if (const auto fact = facts.constFind(url);
                                       fact == facts.cend() || fact->cutShort) {
                                       next = url;
                                       break;
                                   }
                               if (poll)
                                   self->pullRequestCursor_.insert(teamId, next);
                               self->applyPullRequestFacts(teamId, facts);
                               self->schedulePullRequestWake(teamId);
                           });
}

void TeamCoordinator::askToCloseMerged(Team& team, const Task& task, const PullRequestFact& fact,
                                       QList<Update>& updates) {
    if (!sddArchiveRound(team, task.id).isEmpty())
        return;
    // Asked once per task: an answer to keep it open leaves it to the leader.
    for (const Decision& decision : std::as_const(team.decisions))
        if (decision.kind == decision_kind::mergedUnverified && decision.taskId == task.id)
            return;
    const QString question =
        say(team.language,
            QT_TRANSLATE_NOOP("Team", "%1 \"%2\": its pull request is merged, but the merge could "
                                      "not be verified against the reviewed work. Close the "
                                      "task?"))
            .arg(task.id, task.title);
    const QString context =
        say(team.language,
            QT_TRANSLATE_NOOP("Team", "%1 is merged as %2 from head %3 into %4. The head the "
                                      "review accepted is %5. Closing records your completion "
                                      "override; keeping it open leaves it to the leader, "
                                      "through another review."))
            .arg(fact.url, fact.mergeCommit.left(12), fact.headCommit.left(12), fact.baseBranch,
                 task.headCommit.left(12));
    const QStringList choices{say(team.language, QT_TRANSLATE_NOOP("Team", "Close the task")),
                              say(team.language, QT_TRANSLATE_NOOP("Team", "Keep it open"))};
    const QString id = raiseDecision(team, decision_kind::mergedUnverified, question, context,
                                     choices, {}, task.id, QStringLiteral("daemon"))
                           .id;
    updates.append(
        {.kind = QStringLiteral("decision_raised"),
         .text = say(team.language, QT_TRANSLATE_NOOP("Team", "%1 waits for the user: %2"))
                     .arg(id, question),
         .taskId = task.id,
         .data = {{QStringLiteral("decision_id"), id}}});
}

void TeamCoordinator::observePullRequestCi(const Team& team, const Task& task,
                                           const PullRequestFact& fact,
                                           QHash<QString, PullRequestCi>& observations,
                                           QList<Update>& updates) {
    if ((fact.checkRollup.isEmpty() && fact.workflowRuns.isEmpty()) ||
        fact.url.compare(task.pullRequest.trimmed(), Qt::CaseInsensitive) != 0 ||
        fact.headCommit.size() != 40 || !isCommit(fact.headCommit) ||
        fact.headBranch != task.branch ||
        fact.baseBranch != taskScope(team, task).integrationBranch)
        return;
    auto& current = observations[task.id];
    if (current.url != fact.url || current.head != fact.headCommit)
        current = {.url = fact.url, .head = fact.headCommit};
    if (!fact.checkRollup.isEmpty() && fact.checkRollup != current.checks) {
        current.checks = fact.checkRollup;
        updates.append({.kind = QStringLiteral("pull_request_checks"),
                        .text = QStringLiteral("%1: pull request checks changed.").arg(task.id),
                        .taskId = task.id,
                        .data = {{QStringLiteral("head_commit"), current.head},
                                 {QStringLiteral("counts"), current.checks}}});
    }

    for (const auto& entry : fact.workflowRuns) {
        const QJsonObject run = entry.toObject();
        const QString id = run.value("run_id").toString();
        const int attempt = run.value("attempt").toInt();
        const QString updated = run.value("updated_at").toString();
        const QString status = run.value("status").toString();
        const QJsonObject previous = current.runs.value(id);
        const int prevAttempt = previous.value("attempt").toInt();
        const QString prevStatus = previous.value("status").toString();
        const QString prevUpdated = previous.value("updated_at").toString();
        static const QStringList phases{"requested", "queued",      "waiting",
                                        "pending",   "in_progress", "completed"};
        if (attempt < prevAttempt || (previous.isEmpty() && updated <= current.oldestUpdate) ||
            (attempt == prevAttempt &&
             (updated < prevUpdated ||
              (updated == prevUpdated && phases.indexOf(status) < phases.indexOf(prevStatus)) ||
              (prevStatus == "completed" && status != "completed") ||
              (prevStatus == "in_progress" && status != "in_progress" && status != "completed"))))
            continue;
        const bool changed = attempt != prevAttempt || status != prevStatus ||
                             run.value("conclusion") != previous.value("conclusion");
        current.runs.insert(id, run);
        if (!changed)
            continue;
        auto data = run;
        data.remove(QStringLiteral("pull_request_number"));
        data.insert(QStringLiteral("head_commit"), current.head);
        updates.append({.kind = QStringLiteral("workflow_run"),
                        .text = QStringLiteral("%1: workflow run %2 (attempt %3) is %4.")
                                    .arg(task.id, id, QString::number(attempt), status),
                        .taskId = task.id,
                        .data = std::move(data)});
    }
    while (current.runs.size() > 256) {
        const auto oldest = std::min_element(
            current.runs.cbegin(), current.runs.cend(), [](const auto& left, const auto& right) {
                return left.value("updated_at").toString() < right.value("updated_at").toString();
            });
        current.oldestUpdate = oldest->value("updated_at").toString();
        current.runs.erase(oldest);
    }
}

TeamCoordinator::AcceptedWork TeamCoordinator::readAcceptedWork(const Team& team, const Task& task,
                                                                const bool withCheckout) const {
    AcceptedWork now;
    const auto origin = host_->completionRepository(team, task);
    now.unread = !origin;
    now.changed = origin && *origin != task.acceptance->repositoryId;
    if (now.changed || !withCheckout)
        return now;
    const Team scope = taskScope(team, task);
    now.head = host_->taskCommit(scope, task);
    if (now.head.isEmpty()) {
        // No commit is also what a deleted branch gives. Only its absence counts: ownHead() is
        // empty for work the integration branch already has, too.
        now.changed = host_->branchExists(scope, task) == std::optional<bool>(false);
        now.unread = true;
    }
    if (const auto dirty = host_->hasUncommittedWork(task.worktree)) {
        now.changed = now.changed || *dirty;
    } else {
        // The repository answers and the checkout is not there: it was removed. When neither
        // answers, their disk may only be away for now.
        now.changed = now.changed || (!now.unread && !host_->worktreeExists(task.worktree));
        now.unread = true;
    }
    return now;
}

void TeamCoordinator::applyPullRequestFacts(const qint64 teamId,
                                            const QHash<QString, PullRequestFact>& facts) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return;
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    QList<Update> updates;
    bool finished = false;
    auto observations = pullRequestCi_.value(teamId);
    for (Task& task : team->tasks) {
        const auto fact = facts.constFind(task.pullRequest.trimmed());
        if (task.state == state::done || fact == facts.cend())
            continue;
        observePullRequestCi(*team, task, *fact, observations, updates);
        const auto archiveRound = sddArchiveRound(*team, task.id);
        auto archive = archiveRound.value("archive").toObject();
        const bool archiveMatches = sddArchiveFactMatches(*team, task, *fact);
        const auto storeArchiveStatus = [&](const QString& status) {
            if (archive.value("state") != status) {
                archive.insert("state", status);
                setSddArchive(*team, task.id, archive);
                updates.append({.kind = "sdd_archive_checked",
                                .text = status == "in_progress"
                                            ? "Verified the archive pull request."
                                            : "The archive pull request needs reconciliation.",
                                .taskId = task.id});
            }
        };
        if (!archive.isEmpty() && task.state == state::ready && fact->state == "open")
            storeArchiveStatus(archiveMatches ? "in_progress" : "conflict");
        if (fact->state == QStringLiteral("merged")) {
            // Do not retain a Team copy across finishTask(): it shares tasks;
            // a later mutable traversal would detach and strand the audit entry.
            const QString integration = taskScope(*team, task).integrationBranch;
            const bool accepted = completion::valid(*team, task);
            const AcceptedWork now =
                accepted ? readAcceptedWork(*team, task, true) : AcceptedWork{};
            const bool changed = now.changed || now.movedFrom(task.headCommit);
            const bool mismatched =
                !accepted || !completion::canFinish(*team, task) || !archiveMatches ||
                fact->headCommit != task.headCommit || fact->headBranch != task.branch ||
                fact->baseBranch != integration || fact->url != task.pullRequest.trimmed() ||
                !risk::evidenceId(task.acceptance->repositoryId) ||
                fact->repositoryId != task.acceptance->repositoryId ||
                !isCommit(fact->mergeCommit) || fact->mergeCommit.size() != 40;
            // The merge is the accepted work as far as git told; the next check asks the rest.
            if (!mismatched && !changed && now.unread)
                continue;
            if (mismatched || changed) {
                if (!archive.isEmpty())
                    storeArchiveStatus("conflict");
                const QString note = QStringLiteral("Merged PR is not verified completion at the "
                                                    "accepted head, repository and integration; "
                                                    "fresh review/proof or explicit user action "
                                                    "is required.");
                if (lastPullRequestNote(task) != note) {
                    addHistory(
                        task, QStringLiteral("daemon"), pullRequestKind, note,
                        {{QStringLiteral("reason"), QStringLiteral("completion_unverified")}});
                    updates.append({.kind = QStringLiteral("pull_request_unchecked"),
                                    .text = note,
                                    .taskId = task.id,
                                    .actionable = true});
                }
                if (accepted && changed)
                    invalidateAcceptance(*team, task, note, updates);
                askToCloseMerged(*team, task, *fact, updates);
                continue;
            }
            const QString commit = fact->mergeCommit;
            const QJsonObject evidence{{"pull_request", task.pullRequest},
                                       {"merge_commit", commit},
                                       {"accepted_head", task.headCommit},
                                       {"accepted_branch", task.branch},
                                       {"integration_branch", integration},
                                       {"repository_id", task.acceptance->repositoryId},
                                       {"acceptance_source", task.acceptance->source}};
            if (!task.worktree.isEmpty())
                task.mergedWorktreeCleanup = mergedWorktreeRecord(
                    *team, task, evidence, host_->cleanupWorktreeIdentity(task.worktree));
            if (!archive.isEmpty()) {
                archive.insert("state", "archived");
                archive.insert("pull_request", task.pullRequest);
                archive.insert("merge_commit", commit);
                setSddArchive(*team, task.id, archive, true);
                updates.append({.kind = "sdd_archived",
                                .text = "Verified the archive at the merged commit.",
                                .taskId = task.id,
                                .data = fact->archiveEvidence});
            }
            finishTask(
                *team, task, QStringLiteral("daemon"),
                commit.isEmpty()
                    ? QStringLiteral("%1 is merged").arg(task.pullRequest)
                    : QStringLiteral("%1 is merged as %2").arg(task.pullRequest, commit.left(12)),
                QStringLiteral("merged"), evidence, updates);
            finished = true;
            continue;
        }
        // T-3: a pull request that is open again after it was closed wakes the leader.
        const QString seen = lastPullRequestState(task);
        if (fact->state == QStringLiteral("open") && seen == QStringLiteral("closed")) {
            const QString text = QStringLiteral("%1 is open again.").arg(task.pullRequest);
            addHistory(task, QStringLiteral("daemon"), pullRequestKind, text,
                       {{QStringLiteral("pull_request"), task.pullRequest},
                        {QStringLiteral("state"), QStringLiteral("open")}});
            updates.append({.kind = QStringLiteral("pull_request_changed"),
                            .text = QStringLiteral("%1: %2").arg(task.id, text),
                            .taskId = task.id,
                            .actionable = true});
            continue;
        }
        // A task that waits to be offered: offerMerges says why it cannot be.
        if (fact->state.isEmpty() && task.state == state::ready &&
            (!task.mergeOffered || permissionWaits(*team, task)))
            continue;
        // Open: nothing to say. Closed unmerged or unknown: said once, until the reason changes.
        QString note;
        if (fact->state == QStringLiteral("closed"))
            note = QStringLiteral("%1 was closed without being merged; the leader decides what "
                                  "happens to the task.")
                       .arg(task.pullRequest);
        else if (fact->state.isEmpty())
            note = QStringLiteral("Could not check %1: %2")
                       .arg(task.pullRequest,
                            fact->error.isEmpty() ? QStringLiteral("no answer") : fact->error);
        if (note.isEmpty() || lastPullRequestNote(task) == note)
            continue;
        addHistory(task, QStringLiteral("daemon"), pullRequestKind, note,
                   {{QStringLiteral("pull_request"), task.pullRequest},
                    {QStringLiteral("state"), fact->state}});
        updates.append({.kind = QStringLiteral("pull_request_unchecked"),
                        .text = QStringLiteral("%1: %2").arg(task.id, note),
                        .taskId = task.id,
                        .actionable = fact->state == QStringLiteral("closed")});
    }
    bool planDone = false;
    if (team->planningPullRequestOpen())
        if (const auto plan = facts.constFind(team->planPullRequest); plan != facts.cend())
            planDone = applyPlanFact(*team, *plan, updates);
    // The tasks this answer lets merge, those a merged one was in the way of among them.
    withdrawMovedOffers(*team, facts, updates);
    offerMerges(*team, updates, &facts, finished);
    observations.removeIf([team](const auto& entry) {
        const auto* task = std::as_const(*team).task(entry.key());
        return !task || task->state == state::done ||
               task->pullRequest.trimmed().compare(entry.value().url, Qt::CaseInsensitive) != 0;
    });
    if (updates.isEmpty()) {
        pullRequestCi_.insert(teamId, std::move(observations));
        return;
    }
    if (finished)
        noteGoalReached(*team, updates);
    const bool sddChanged =
        team->planSdd != before.planSdd || team->planSddHistory != before.planSddHistory;
    if (commit(*team, before, QStringLiteral("daemon"), updates, sddChanged)) {
        qWarning("Unable to record the pull requests of team %lld.",
                 static_cast<long long>(teamId));
        return;
    }
    pullRequestCi_.insert(teamId, std::move(observations));
    if (planDone)
        planMerged(teamId);
}

TeamResult TeamCoordinator::closeTask(const qint64 teamId, const QString& taskId,
                                      const QString& evidence, const QString& note,
                                      const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = TeamError{QStringLiteral("team_not_found"),
                                   QStringLiteral("The team no longer exists.")},
                .teamId = teamId};
    if (actorRole(*team, actor) != role::leader)
        return {.error = TeamError{QStringLiteral("role_forbidden"),
                                   QStringLiteral("Only the team's leader closes a task.")},
                .teamId = teamId};
    const Task* found = std::as_const(*team).task(taskId);
    if (!found)
        return {.error = TeamError{QStringLiteral("task_not_found"),
                                   QStringLiteral("The team has no task %1.").arg(taskId)},
                .teamId = teamId};
    if (found->state == state::done)
        return {.error = TeamError{QStringLiteral("invalid_transition"),
                                   QStringLiteral("%1 is done already.").arg(taskId)},
                .teamId = teamId};
    const QString proof = evidence.trimmed();
    if (!isPullRequestUrl(proof) && !isCommit(proof))
        return {.error = TeamError{QStringLiteral("invalid_payload"),
                                   QStringLiteral("Give a pull request URL or a commit (7 to 40 "
                                                  "hexadecimal characters) as the evidence.")},
                .teamId = teamId};
    if (note.trimmed().isEmpty())
        return {.error = TeamError{QStringLiteral("invalid_payload"),
                                   QStringLiteral("Say in a note why the task is done.")},
                .teamId = teamId};
    if (!completion::canFinish(*team, *found))
        return {.error = TeamError{QStringLiteral("review_required"),
                                   QStringLiteral("Obtain exact-head acceptance before requesting "
                                                  "verified completion.")},
                .teamId = teamId};
    const auto clean = host_->hasUncommittedWork(found->worktree);
    if (!clean || *clean ||
        host_->taskCommit(taskScope(*team, *found), *found) != found->headCommit ||
        host_->completionRepository(*team, *found) != found->acceptance->repositoryId)
        return {.error = TeamError{QStringLiteral("stale_revision"),
                                   QStringLiteral("The accepted checkout or repository origin "
                                                  "changed or cannot be read; try again, or "
                                                  "obtain fresh proof or review.")},
                .teamId = teamId};
    if (proof != found->headCommit && proof != found->pullRequest.trimmed())
        return {.error = TeamError{QStringLiteral("unverified_completion"),
                                   QStringLiteral("A caller's URL or hash is not merge proof; "
                                                  "name the accepted head or recorded PR.")},
                .teamId = teamId};
    const Team before = *team;
    Task* task = team->task(taskId);
    QList<Update> updates;
    addHistory(
        *task, actor, QStringLiteral("completion_requested"), note.trimmed(),
        {{QStringLiteral("requested_evidence"), proof}, {QStringLiteral("verified_merge"), false}});
    if (auto error = commit(*team, before, actor, updates))
        return {.error = error, .teamId = teamId};
    QTimer::singleShot(0, this, [this, teamId] { checkMerged(teamId); });
    return {.error = std::nullopt, .teamId = teamId};
}

void TeamCoordinator::finishTask(Team& team, Task& task, const QString& actor,
                                 const QString& reason, const QString& kind,
                                 const QJsonObject& data, QList<Update>& updates) {
    // Nothing waits for a task that is done: its merge decisions, its place with the reviewer
    // and a review of it in flight, whose answer reviewFinished then ignores.
    for (Decision& decision : team.decisions)
        if (decision.kind == QStringLiteral("merge") && decision.taskId == task.id &&
            decision.state == QStringLiteral("open")) {
            decision.state = QStringLiteral("withdrawn");
            decision.reason =
                say(team.language, QT_TRANSLATE_NOOP("Team", "%1 is done.")).arg(task.id);
            decision.answeredAt = nowIso();
        }
    dropReview(team, task.id);
    task.question.clear();
    const qsizetype stateUpdate = updates.size();
    applyMove(team, task, state::done, actor, reason, updates);
    updates[stateUpdate].data.insert(QStringLiteral("completion"), kind);
    if (kind == QStringLiteral("merged")) {
        // The state change is routine. The observation wakes the leader when the merge changes
        // what it can do next: a task waited for this one, or no open task is left. Any other
        // merge is a line in its next digest.
        updates[stateUpdate].actionable = false;
        bool waitedFor = false;
        bool openLeft = false;
        for (const Task& other : team.tasks) {
            if (other.id == task.id || other.state == state::done)
                continue;
            openLeft = true;
            waitedFor =
                waitedFor || (other.dependsOn.contains(task.id) && team.dependenciesDone(other) &&
                              !team.planningHolds(other) && !team.planningRequiresRelease(other));
        }
        updates.append({.kind = QStringLiteral("merge_observed"),
                        .text = QStringLiteral("%1 was automatically closed after the merge: %2")
                                    .arg(task.id, reason),
                        .taskId = task.id,
                        .actionable = waitedFor || !openLeft ||
                                      (!task.mergedWorktreeCleanup.isEmpty() &&
                                       task.mergedWorktreeCleanup.value("state") != "removed"),
                        .actor = actor});
    }
    addHistory(task, actor, kind, reason, data);
    // T-90: the owner does not stay in the worktree of work that is in. It moves to its task
    // in progress, another open task, or the team's repository (relocationHome), once the
    // change is stored and its turn allows.
    if (const auto conversation = task.owner.isEmpty() || task.worktree.isEmpty()
                                      ? std::nullopt
                                      : host_->teamConversation(task.owner);
        conversation && team.member(task.owner) &&
        QDir::cleanPath(conversation->worktree) == QDir::cleanPath(task.worktree)) {
        const Relocation move{.session = task.owner, .from = task.worktree};
        if (!team.relocations.contains(move))
            team.relocations.append(move);
        QTimer::singleShot(0, this, [this, teamId = team.id, session = task.owner] {
            settleRelocations(teamId, session, {});
        });
    }
}

void TeamCoordinator::noteGoalReached(const Team& team, QList<Update>& updates) {
    const bool allDone = !team.tasks.isEmpty() &&
                         std::all_of(team.tasks.cbegin(), team.tasks.cend(),
                                     [](const Task& task) { return task.state == state::done; });
    if (!allDone)
        return;
    // The digest cuts this line at 400 characters; the whole rule is in the leader's instructions.
    QString text =
        say(team.language,
            QT_TRANSLATE_NOOP("Team", "Every task is done. Run the full test suite once on %1 "
                                      "with every merge (if already run, only failed and related "
                                      "tests), give new failures to a member as a new task, then "
                                      "report to the user once what it contains; merging it "
                                      "onward is the user's."))
            .arg(team.integrationBranch);
    // ADR 0140: nothing removes these by itself, and no later merge will mention them.
    if (const QStringList left = mergedWorktreesLeft(team); !left.isEmpty())
        text += QLatin1Char(' ') +
                say(team.language,
                    QT_TRANSLATE_NOOP("Team", "First remove the worktrees of the merged work with "
                                              "team_task_cleanup: %1."))
                    .arg(left.join(QStringLiteral(", ")));
    updates.append({.kind = QStringLiteral("goal_reached"),
                    .text = text,
                    .actionable = true,
                    .actor = QStringLiteral("daemon")});
}

} // namespace faifocode::daemon::teams

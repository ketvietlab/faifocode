// ADR 0114: the team store and the membership rules.
#include "teams/TeamCoordinator.h"
#include "teams/TeamPlanningView.h"

#include "SidebarRepository.h"
#include "teams/LeaderUpdates.h"
#include "teams/TeamBranchNames.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamContextReset.h"
#include "teams/TeamSddConvergence.h"
#include "teams/TeamStart.h"

#include <QDateTime>
#include <QDir>
#include <QTimeZone>
#include <QTimer>

#include "storage/LocalJournal.h"

#include <algorithm>

namespace faifocode::daemon::teams {
namespace {

TeamError journalError(const QString& message) {
    return {QStringLiteral("journal_error"),
            message.isEmpty() ? QStringLiteral("The journal refused the change.") : message};
}

TeamError notFound() {
    return {QStringLiteral("team_not_found"), QStringLiteral("The team no longer exists.")};
}

// A start time that has not fired yet. A disabled or missing schedule already fired
// (or was removed); cancel clears startAt, so that team is not armed either.
bool startStillArmed(const LocalJournal& journal, const Team& team) {
    if (!team.startWaiting || team.startAt.isEmpty() || team.startScheduleId.isEmpty())
        return false;
    const auto row = journal.schedule(team.startScheduleId);
    return row && row->enabled;
}

int roleOrder(const QString& role) {
    return role == role::leader ? 0 : role == role::developer ? 1 : 2;
}

// ADR 0116 §4: stamps each part of `team` that differs from `before` with the team's new
// revision, so a phone's change is refused only when the part it acts on moved.
void stampChanges(Team& team, const Team& before) {
    const auto settings = [](const Team& one) {
        return QJsonArray{one.name,
                          one.goal,
                          one.integrationBranch,
                          one.mergePolicy,
                          one.paused,
                          one.pausedReason,
                          one.turnBudget,
                          leader_updates::stored(one.leaderHolds),
                          one.maxRounds,
                          one.reviewPlace,
                          one.language,
                          one.provider,
                          one.contextReset,
                          one.contextResetTurns,
                          one.contextResetIdleMinutes,
                          one.contextResetTokens,
                          one.leaderCompactTokens,
                          one.reviewerCompactTokens,
                          one.leaderHandoverTokens,
                          one.executionPolicy,
                          one.planning,
                          one.planningByPullRequest,
                          one.planNumber,
                          one.planningWorkflowPreference};
    };
    team.settingsRevision =
        settings(team) == settings(before) ? before.settingsRevision : team.revision;
    const auto members = [](const Team& one) {
        QJsonArray list;
        for (const Member& member : one.members)
            list.append(toJson(member));
        return list;
    };
    team.membersRevision =
        members(team) == members(before) ? before.membersRevision : team.revision;
    for (Task& task : team.tasks) {
        const Task* old = before.task(task.id);
        task.changedRevision = old ? old->changedRevision : team.revision;
        if (old && toJson(task) != toJson(*old))
            task.changedRevision = team.revision;
    }
    for (Decision& decision : team.decisions) {
        const Decision* old = before.decision(decision.id);
        decision.changedRevision = old ? old->changedRevision : team.revision;
        if (old && toJson(decision) != toJson(*old))
            decision.changedRevision = team.revision;
    }
}

} // namespace

TeamCoordinator::TeamCoordinator(LocalJournal* journal, TeamHostPort* host, QObject* parent)
    : QObject(parent), journal_(journal), host_(host) {
    if (host_)
        host_->coordinatorCreated(this);
}

TeamCoordinator::~TeamCoordinator() = default;

void TeamCoordinator::load() {
    // A journal that could not be read is not a journal without teams: say so, so a client
    // asks again instead of showing none.
    bool read = false;
    const QList<QJsonObject> documents = journal_->teamDocuments(&read);
    loaded_ = read;
    if (!read) {
        qWarning("Unable to read the teams from the journal.");
        return;
    }
    teams_.clear();
    teamBySession_.clear();
    // Teams whose version 1 acceptances were judged, with the revision they were read at.
    QHash<qint64, qint64> upgraded;
    const auto fromDocument = [this, &upgraded](const QJsonObject& document) {
        Team team = teamFromJson(document);
        loadArchivedDependencies(team);
        // Before anything else touches the team: they are judged against what was stored.
        if (completion::upgrade(team))
            upgraded.insert(team.id, team.revision);
        return team;
    };
    for (const QJsonObject& document : documents) {
        Team team = fromDocument(document);
        if (team.id <= 0)
            continue;
        // Earlier versions noted every retried move of a conversation; drop the repeats once.
        qsizetype dropped = 0;
        for (Task& task : team.tasks)
            dropped += collapseRepeatedWorktreeHistory(task, [this, &team, &task] {
                return journal_->teamHistoryTextEntries(team.id, task.id);
            });
        if (dropped > 0) {
            QString error;
            ++team.revision;
            if (!journal_->saveTeam(team.id, team.revision - 1, toJson(team), team.memberSessions(),
                                    &error)) {
                qWarning("Unable to drop repeated history of team %lld: %s",
                         static_cast<long long>(team.id), qUtf8Printable(error));
                team = fromDocument(document);
            }
        }
        if (const auto* plan = team.lastMergedPlan();
            plan && !team.planning && !team.planningDocument) {
            const auto needsReleaseRepair = [plan](const Task& task) {
                return task.state == state::todo && task.owner.isEmpty() &&
                       task.planningRound == plan->id && task.planningRelease.isEmpty();
            };
            if (std::any_of(team.tasks.cbegin(), team.tasks.cend(), needsReleaseRepair)) {
                // Earlier versions held even newly created tasks. The journal orders creation
                // and merge by event ID, including tasks that were edited after creation.
                const auto created = journal_->tasksCreatedAfterPlanningMerge(team.id, plan->id);
                for (Task& task : team.tasks)
                    if (needsReleaseRepair(task) && created.contains(task.id))
                        task.planningRelease = plan->id;
            }
        }
        for (const Member& member : team.members)
            teamBySession_.insert(member.sessionId, team.id);
        teams_.insert(team.id, std::move(team));
    }
    const QList<qint64> ids = teams_.keys();
    for (const qint64 id : ids)
        restoreDocumentPlanning(id);
    // The broker's in-memory turn origins are gone after restart. A delivered request
    // cannot finish, so release its slot through the normal interrupted-review path.
    for (const qint64 id : ids)
        requeueInterruptedPlanReviews(id);
    for (const qint64 id : ids) {
        const auto savedReviews = this->team(id)->reviews;
        for (const ReviewSlot& slot : savedReviews) {
            if (slot.reviewing.isEmpty() || slot.message.isEmpty())
                continue;
            auto request = journal_->agentMessage(slot.message);
            if (slot.ungraded) {
                // The verdict is known; only its severities were asked for. Unless that
                // request can still be answered, the verdict is recorded without them.
                if (severitiesStillComing(*this->team(id), slot,
                                          request ? request->state : QString{}))
                    continue;
            } else if (slot.posting) {
                // Its comment was being posted: the verdict is recorded from the slot.
            } else if (!request || request->kind != QStringLiteral("review") ||
                       !request->fromSession.isEmpty() || request->toSession != slot.reviewer ||
                       (request->state != QStringLiteral("delivered") &&
                        // Answered, and the answer never reached the board: it is gone.
                        request->state != QStringLiteral("answered"))) {
                continue;
            }
            const QString reason = QStringLiteral("daemon_restart");
            reviewFinished(slot.reviewer, slot.message, {}, false, reason);
            const ReviewSlot* current = this->team(id)->reviewSlot(slot.reviewer);
            if (current && current->message == slot.message)
                continue; // The journal refused the board change; retry on the next load.
            if (!request || request->state != QStringLiteral("delivered"))
                continue;
            request->state = QStringLiteral("failed");
            request->error = reason;
            if (!journal_->updateAgentMessage(*request))
                qWarning("Unable to mark the interrupted team review request as failed.");
        }
    }
    // What the upgrade above decided is stored once, and a Ready task whose acceptance does not
    // hold is blocked now, not at the next unrelated change of its team.
    for (const qint64 id : ids) {
        Team* team = mutableTeam(id);
        if (!team)
            continue;
        const bool stale =
            std::any_of(team->tasks.cbegin(), team->tasks.cend(), [team](const Task& task) {
                return task.state == state::ready && !completion::valid(*team, task);
            });
        const Team before = *team;
        if (!stale && upgraded.value(id, -1) != team->revision) {
            Team recovery = before;
            if (!refreshSddConvergence(recovery, [this, id](const QString& task) {
                    return archivedTaskState(id, task) == state::done;
                }))
                continue;
        }
        if (const auto error = commit(*team, before, QStringLiteral("daemon"), {}))
            qWarning("Unable to store the checked acceptances of team %lld: %s",
                     static_cast<long long>(id), qUtf8Printable(error->message));
    }
    // Resume queued work and rebalance teams saved before idle slots took queued reviews.
    for (const qint64 id : ids) {
        Team* team = mutableTeam(id);
        if (!team || !team->reviewsWaiting())
            continue;
        const Team before = *team;
        if (rebalanceReviewQueues(*team) && !commit(*team, before, QStringLiteral("daemon"), {}))
            continue; // commit() already pumped the saved queues.
        pumpReviews(id);
    }
    // ADR 0118: work merged while the daemon was stopped is reconciled now.
    for (const qint64 id : ids) {
        checkPullRequests(id);
    }
    // T-28: what was decided before the daemon stopped and not sent yet is sent now.
    for (const qint64 id : ids)
        if (const Team* team = this->team(id)) {
            if (!team->outbox.isEmpty())
                scheduleOutbox();
            if (const Member* leader = team->memberWithRole(role::leader);
                leader && journal_->teamDigestIsDue(id, leader->sessionId))
                scheduleDigest(id);
        }
    // T-32: a handover answered before the daemon stopped moves its previous owner now.
    settleStoredRelocations();
}

QList<const Team*> TeamCoordinator::teams(const QString& repository) const {
    QList<const Team*> result;
    for (auto it = teams_.cbegin(); it != teams_.cend(); ++it)
        if (repository.isEmpty() || it->repository == repository)
            result.append(&it.value());
    std::sort(result.begin(), result.end(),
              [](const Team* left, const Team* right) { return left->id < right->id; });
    return result;
}

const Team* TeamCoordinator::team(const qint64 teamId) const {
    const auto it = teams_.constFind(teamId);
    return it == teams_.cend() ? nullptr : &it.value();
}

const Team* TeamCoordinator::teamOf(const QString& sessionId) const {
    const auto it = teamBySession_.constFind(sessionId);
    return it == teamBySession_.cend() ? nullptr : team(it.value());
}

Team* TeamCoordinator::mutableTeam(const qint64 teamId) {
    const auto it = teams_.find(teamId);
    return it == teams_.end() ? nullptr : &it.value();
}

Team* TeamCoordinator::mutableTeamOf(const QString& sessionId) {
    const auto it = teamBySession_.constFind(sessionId);
    return it == teamBySession_.cend() ? nullptr : mutableTeam(it.value());
}

QJsonObject TeamCoordinator::teamJson(const Team& team) const {
    QJsonObject json = toJson(team);
    json.insert(QStringLiteral("planning_recovery_available"), true);
    json.insert(QStringLiteral("shared_rules_max_bytes"), maximumSharedRulesBytes);
    json.remove(QStringLiteral("planning_rounds"));
    json.remove(QStringLiteral("plan_sdd_history"));
    json.remove(QStringLiteral("plan_switch_worktree"));
    json.remove(QStringLiteral("plan_switch_source"));
    json.remove(QStringLiteral("leader_compaction"));
    // The handover note is for the leader's next context: clients see only where it stands.
    if (!team.leaderHandover.isEmpty()) {
        QJsonObject handover = team.leaderHandover;
        for (const char* key : {"note", "written_note", "quiet_since", "quiet_to"})
            handover.remove(QLatin1String(key));
        json.insert(QStringLiteral("leader_handover"), handover);
    }
    json.remove(QStringLiteral("plan_sdd"));
    json.remove("standard_plan_history");
    json.remove("tracks_standard_plan");
    json.remove("standard_plan_tasks");
    json.insert("planning_view",
                planning_view::summary(team, [this, id = team.id](const QString& task) {
                    return archivedTaskState(id, task);
                }));
    if (team.planningByPullRequest && team.planNumber > 0) {
        if (team.planningPullRequestOpen())
            json.insert("planning_repository_switch", true);
        json.insert(planning::workflowKey, team.planSdd.isEmpty() ? planning::standardWorkflow
                                                                  : planning::specDrivenWorkflow);
        if (!team.planSdd.isEmpty()) {
            auto projection = team.planSdd;
            projection.remove("artifacts");
            projection.remove("baselines");
            projection.remove("repository_id");
            projection.remove("repository");
            projection.remove("task_links");
            projection.remove("validation");
            projection.remove(planning::sddHistoryKey);
            projection.remove("checked_artifacts");
            projection.remove("checked_baselines");
            projection.remove("convergence");
            projection.remove("convergence_manifest");
            projection.remove("handoff");
            if (!projection.take("amendment").toObject().value("preview").toObject().isEmpty())
                projection.insert("amendment_preview", true);
            if (const auto request = approvedSddHandoffRequest(team); !request.isEmpty()) {
                projection.insert("handoff_request",
                                  QJsonObject{{"state", request.value("state")}});
            } else {
                projection.remove("handoff_request");
            }
            if (const auto queued = sddDispatchQueue(team); !queued.isEmpty())
                projection.insert("dispatch_queue", queued);
            json.insert("plan_sdd", projection);
        }
    }
    json.remove(QStringLiteral("plan_markdown"));
    json.remove(QStringLiteral("draft_plan_at_start"));
    // Another machine's window cannot check these folders. Present only while the sidebar lists
    // the team elsewhere than its placement says: the folder is gone, or is a linked worktree of
    // the repository named here. Never saved.
    if (const auto placement = team.sidebarRepository.value_or(team.repository);
        !placement.isEmpty())
        if (const auto shown = sidebarRepositoryKey(
                teamSidebarRepository(team.sidebarRepository, team.repository));
            shown != QDir::cleanPath(placement))
            json.insert(QStringLiteral("sidebar_repository_shown"), shown);
    const auto* activeRound = team.activePlanningRound();
    if (activeRound) {
        auto round = planning::summary(*activeRound, team.id);
        if (activeRound->state == planning::State::merging)
            round.insert(QStringLiteral("merge_recovery_available"),
                         host_->canResumePlanningMerge(team.id));
        json.insert(QStringLiteral("planning_round"), round);
    } else {
        json.insert(QStringLiteral("planning_round"), QJsonValue(QJsonValue::Null));
    }
    const auto* merged = team.planningDocument ? nullptr : team.lastMergedPlan();
    json.insert(QStringLiteral("last_merged_plan"), QJsonValue(QJsonValue::Null));
    if (merged) {
        auto summary = planning::summary(*merged, team.id);
        if (!activeRound) {
            QJsonArray options;
            for (const Task& task : team.tasks)
                if (team.canDecideMergedImpact(task, *merged))
                    options.append(task.id);
            summary.insert(QStringLiteral("impact_options"), options);
        }
        json.insert(QStringLiteral("last_merged_plan"), summary);
    }
    if (!activeRound && merged) {
        const auto inQueue = [merged](const QJsonArray& queue) {
            return std::any_of(queue.begin(), queue.end(), [merged](const auto& value) {
                return value.toObject().value("id").toString() == merged->id;
            });
        };
        QString handoff;
        if (const auto message = journal_->agentMessage(merged->id)) {
            if (message->state == "delivered" || message->state == "answered")
                handoff = QStringLiteral("notified");
            else if (message->state == "held")
                handoff = QStringLiteral("held");
            else if (message->state == "failed" || message->state == "expired")
                handoff = QStringLiteral("failed");
            else
                handoff = QStringLiteral("preparing");
        } else if (inQueue(team.held)) {
            handoff = QStringLiteral("held");
        } else if (inQueue(team.outbox)) {
            handoff = QStringLiteral("preparing");
        }
        if (!handoff.isEmpty())
            json.insert(QStringLiteral("planning_handoff"), handoff);
    }
    // The daemon's own bookkeeping: clients see what was sent as the members' turns.
    json.remove(QStringLiteral("outbox"));
    QJsonArray members;
    QList<Member> ordered = team.members;
    std::stable_sort(ordered.begin(), ordered.end(), [](const Member& left, const Member& right) {
        return roleOrder(left.role) < roleOrder(right.role);
    });
    for (const Member& member : ordered) {
        QJsonObject entry = toJson(member);
        int contextLimit = 0;
        if (const auto conversation = host_->teamConversation(member.sessionId)) {
            contextLimit = context_reset::appliedContextLimit(
                team, member.sessionId, conversation->provider, conversation->thread);
            entry.insert(QStringLiteral("number"), conversation->number);
            entry.insert(QStringLiteral("session_generation"), conversation->generation);
            entry.insert(QStringLiteral("title"), conversation->title);
            entry.insert(QStringLiteral("provider"), conversation->provider);
            entry.insert(QStringLiteral("model"), conversation->model);
            entry.insert(QStringLiteral("effort"), conversation->effort);
            entry.insert(QStringLiteral("idle"), conversation->idle);
            // Whether the reviewers' limit applies under `never`, where not every review has it.
            if (const QString task = context_reset::unfinishedReviewTask(team, member.sessionId,
                                                                         conversation->thread);
                !task.isEmpty())
                entry.insert(QStringLiteral("unfinished_review_task"), task);
        }
        entry.insert(QStringLiteral("context_limit_tokens"), contextLimit);
        QString current;
        for (const Task& task : team.tasks)
            if (task.owner == member.sessionId && task.state == state::inProgress)
                current = task.id;
        entry.insert(QStringLiteral("current_task"), current);
        members.append(entry);
    }
    json.insert(QStringLiteral("members"), members);
    const QString leaderIntegration = host_->leaderIntegrationBranch(team);
    json.insert(QStringLiteral("leader_integration_branch"), leaderIntegration);
    // The leader works on its own copy of that branch.
    if (!leaderIntegration.isEmpty()) {
        json.insert(QStringLiteral("leader_branch"), activeRound
                                                         ? activeRound->branch(team.id)
                                                         : branch_names::leaderBranch(team.id));
    }
    json.remove(QStringLiteral("next_task"));
    json.remove(QStringLiteral("next_decision"));
    // ADR 0115: a summary. History, held messages and old decisions grow with time; clients
    // read them with team.task.get and team.decision.list.
    QJsonArray tasks;
    const auto planningTasks = planning_view::taskRounds(team);
    for (const Task& task : team.tasks) {
        auto entry = summaryJson(task);
        const auto number = planningTasks.value(task.id);
        if (number > 0)
            entry.insert("planning_round", number);
        tasks.append(entry);
    }
    json.insert(QStringLiteral("tasks"), tasks);
    json.remove(QStringLiteral("held"));
    json.insert(QStringLiteral("held_count"), team.held.size());
    if (const auto waiting = leaderWaiting_.constFind(team.id); waiting != leaderWaiting_.cend())
        json.insert(QStringLiteral("leader_waiting"),
                    QJsonObject{{QStringLiteral("count"), waiting->count},
                                {QStringLiteral("due_at"),
                                 QDateTime::fromMSecsSinceEpoch(waiting->dueAt, QTimeZone::UTC)
                                     .toString(Qt::ISODateWithMs)}});
    // A verdict that is not on its task yet is the daemon's working state.
    QJsonArray reviews = json.value(QStringLiteral("reviews")).toArray();
    for (QJsonValueRef value : reviews) {
        QJsonObject slot = value.toObject();
        slot.remove(QStringLiteral("ungraded"));
        slot.remove(QStringLiteral("posting"));
        value = slot;
    }
    json.insert(QStringLiteral("reviews"), reviews);
    QJsonArray decisions;
    qsizetype answered = 0;
    for (auto it = team.decisions.crbegin(); it != team.decisions.crend(); ++it) {
        const bool open = it->state == QStringLiteral("open");
        if (!open && answered >= summaryAnsweredDecisions)
            continue;
        answered += open ? 0 : 1;
        decisions.prepend(toJson(*it));
    }
    json.insert(QStringLiteral("decisions"), decisions);
    json.insert(QStringLiteral("decisions_total"), team.decisions.size());
    return json;
}

QJsonObject TeamCoordinator::directoryJson(const Team& team) const {
    QJsonObject json = teamJson(team);
    json.remove(QStringLiteral("tasks"));
    json.remove(QStringLiteral("decisions"));
    // The directory says how a plan's review stands; the findings stay with the team.
    if (QJsonArray reviews = json.value(QStringLiteral("plan_reviews")).toArray();
        !reviews.isEmpty()) {
        for (auto entry : reviews) {
            QJsonObject review = entry.toObject();
            review.remove(QStringLiteral("text"));
            review.remove(QStringLiteral("message"));
            entry = review;
        }
        json.insert(QStringLiteral("plan_reviews"), reviews);
    }
    json.insert(QStringLiteral("tasks_total"), team.tasks.size());
    json.insert(QStringLiteral("directory"), true);
    return json;
}

QList<TeamUpdateRecord> TeamCoordinator::updateRecords(const qint64 teamId,
                                                       const bool undigestedOnly, const int limit,
                                                       const qint64 beforeId,
                                                       const qint64 fromId) const {
    // Updates written before the bounds can hold thousands of paths.
    QList<TeamUpdateRecord> updates =
        journal_->teamUpdates(teamId, undigestedOnly, limit, beforeId, {}, fromId);
    for (TeamUpdateRecord& update : updates) {
        update.text = boundedText(std::move(update.text));
        update.data = boundedData(std::move(update.data));
    }
    return updates;
}

QJsonArray TeamCoordinator::updatesJson(const qint64 teamId, const int limit, const qint64 beforeId,
                                        const QString& planningRound) const {
    QJsonArray updates;
    // ADR 2026-12-28: what a refresh closed is read with its round.
    qint64 floor = 0;
    if (planningRound.isEmpty())
        if (const auto closed = journal_->teamRounds(teamId, 0, 1); !closed.isEmpty())
            floor = closed.first().updatesThrough;
    for (const TeamUpdateRecord& update : journal_->teamUpdates(
             teamId, false, std::clamp(limit, 1, maximumPage), beforeId, planningRound))
        if (update.id > floor)
            updates.append(QJsonObject{{QStringLiteral("id"), update.id},
                                       {QStringLiteral("at"), update.at},
                                       {QStringLiteral("actor"), update.actor},
                                       {QStringLiteral("kind"), update.kind},
                                       {QStringLiteral("task_id"), update.taskId},
                                       {QStringLiteral("text"), boundedText(update.text)},
                                       {QStringLiteral("data"), boundedData(update.data)},
                                       {QStringLiteral("actionable"), update.actionable}});
    return updates;
}

std::optional<Candidate> TeamCoordinator::candidate(const QString& sessionId) const {
    const auto conversation = host_->teamConversation(sessionId);
    if (!conversation)
        return std::nullopt;
    const Team* current = teamOf(sessionId);
    return Candidate{.sessionId = sessionId,
                     .repository = host_->conversationRepository(sessionId),
                     .provider = conversation->provider,
                     .executionPolicy = conversation->executionPolicy,
                     .teamId = current ? current->id : 0};
}

QString TeamCoordinator::quiescenceReason(const Team& team) {
    if (team.tasks.isEmpty() || team.openDecisions() != 0)
        return {};
    bool waiting = false;
    bool waitingOnDependencies = false;
    for (const Task& task : team.tasks) {
        if (task.state == state::done)
            continue;
        if (task.state == state::todo && !team.dependenciesDone(task)) {
            waitingOnDependencies = true;
            continue;
        }
        if (task.state != state::blocked || task.externalWaitQuestion.isEmpty() ||
            task.externalWaitQuestion != task.question)
            return {};
        waiting = true;
    }
    if (waiting)
        return QStringLiteral("waiting_for_external_event");
    return waitingOnDependencies ? QString{} : QStringLiteral("tasks_done");
}

std::optional<TeamError> TeamCoordinator::commit(Team& team, const Team& before,
                                                 const QString& actor, const QList<Update>& updates,
                                                 const bool atomicUpdates,
                                                 const std::function<bool(QString*)>& within,
                                                 const QList<Task>& newlyArchived) {
    // Preserve the last persisted placement of legacy teams before execution scope changes.
    // A caller cannot relocate an already known sidebar placement through settings updates.
    team.sidebarRepository = before.sidebarRepository.value_or(before.repository);
    // T-69: a team being deleted asks the user nothing more.
    if (deleting_.contains(team.id))
        team.decisions = before.decisions;
    const auto routine = [](const Update& update) {
        return update.kind == QStringLiteral("idle_developer") ||
               update.kind == QStringLiteral("goal_reached") ||
               (update.kind == QStringLiteral("state") &&
                update.data.value(QStringLiteral("to")).toString() == state::done &&
                update.data.value(QStringLiteral("completion")).toString() ==
                    QStringLiteral("merged"));
    };
    if (!updates.isEmpty()) {
        const Member* leader = team.memberWithRole(role::leader);
        const bool needsLeader =
            std::any_of(updates.cbegin(), updates.cend(), [&](const Update& update) {
                const QString& source = update.actor.isEmpty() ? actor : update.actor;
                return update.actionable && !routine(update) &&
                       (!leader || source != leader->sessionId);
            });
        team.quiescedReason = needsLeader || atomicUpdates ? QString{} : quiescenceReason(team);
    }
    team.revision = before.revision + 1;
    team.changedAt = nowIso();
    stampDraft(team, before);
    // A commit that changes what a Ready task was accepted for withdraws that acceptance.
    QList<Update> committedUpdates = updates;
    const bool resumesQueued = enqueueDependencyResumes(team, before, committedUpdates);
    const bool atomicJournal =
        atomicUpdates || resumesQueued ||
        std::any_of(committedUpdates.cbegin(), committedUpdates.cend(), [](const Update& update) {
            return update.kind == QStringLiteral("assignment_ready");
        });
    QSet<QString> archiving;
    for (const auto& task : newlyArchived)
        if (task.state == state::done)
            archiving.insert(task.id);
    loadArchivedDependencies(team, archiving);
    refreshAcceptances(team, committedUpdates);
    refreshSddConvergence(team, [&](const QString& task) {
        return archiving.contains(task) || archivedTaskState(team.id, task) == state::done;
    });
    reconcilePlanReviews(team, committedUpdates);
    rebalanceReviewQueues(team);
    stampChanges(team, before);
    bool actionable = false;
    QList<TeamUpdateRecord> records;
    for (const Update& update : committedUpdates) {
        const bool wakesLeader =
            update.actionable && (team.quiescedReason.isEmpty() || !routine(update));
        actionable = actionable || wakesLeader;
        records.append({.teamId = team.id,
                        .at = team.changedAt,
                        .actor = update.actor.isEmpty() ? actor : update.actor,
                        .kind = update.kind,
                        .taskId = update.taskId,
                        .text = boundedText(update.text),
                        .data = boundedData(update.data),
                        .actionable = wakesLeader});
    }
    QString error;
    if (!journal_->saveTeam(team.id, before.revision, toJson(team), team.memberSessions(), &error,
                            atomicJournal ? records : QList<TeamUpdateRecord>{}, within)) {
        team = before;
        return journalError(error);
    }
    saveWholeHistoryTexts(team);
    for (const QString& session : before.memberSessions())
        teamBySession_.remove(session);
    for (const QString& session : team.memberSessions())
        teamBySession_.insert(session, team.id);
    if (!atomicJournal)
        for (const auto& record : records)
            (void)journal_->appendTeamUpdate(record);
    emit teamChanged(directoryJson(team));
    if (actionable)
        scheduleDigest(team.id);
    else if (leaderWaiting_.contains(team.id))
        noteLeaderWaiting(team.id); // paused, perhaps
    if (resumesQueued) {
        for (const auto& update : committedUpdates) {
            if (update.kind != "dependencies_ready")
                continue;
            const auto session = update.data.value("session_id").toString();
            if (const auto wait = waits_.constFind(session);
                wait != waits_.cend() && wait->taskId == update.taskId)
                cancelWait(session);
        }
    }
    if (resumesQueued ||
        (!team.outbox.isEmpty() &&
         std::any_of(committedUpdates.cbegin(), committedUpdates.cend(), [](const Update& update) {
             return update.kind == "state" || update.kind == "dependencies_changed";
         })))
        scheduleOutbox();
    if (team.reviewsWaiting())
        pumpReviews(team.id);
    return std::nullopt;
}

void TeamCoordinator::saveWholeHistoryTexts(Team& team) {
    for (Task& task : team.tasks)
        for (qsizetype index = 0; index < task.history.size(); ++index) {
            HistoryEntry& entry = task.history[index];
            if (entry.wholeText.isEmpty())
                continue;
            // A text the journal could not keep reads as its cut, which says what it lost.
            (void)journal_->saveTeamHistoryText(team.id, task.id, index, entry.wholeText);
            entry.wholeText.clear();
        }
}

std::optional<QString> TeamCoordinator::wholeHistoryText(const qint64 teamId, const QString& taskId,
                                                         const qsizetype entry) const {
    return journal_->teamHistoryText(teamId, taskId, entry);
}

QSet<qsizetype> TeamCoordinator::wholeHistoryEntries(const qint64 teamId,
                                                     const QString& taskId) const {
    return journal_->teamHistoryTextEntries(teamId, taskId);
}

void TeamCoordinator::addHistory(Task& task, const QString& actor, const QString& kind,
                                 const QString& text, const QJsonObject& data) {
    HistoryEntry entry{.at = nowIso(), .actor = actor, .kind = kind, .text = text, .data = data};
    if (text.size() > maximumHistoryText) {
        // T-36: the document keeps the cut text as people read it; the journal keeps the
        // whole text once the change is saved (commit()), and only an agent's page says so.
        entry.wholeText = text.left(maximumWholeHistoryText);
        entry.text = boundedText(text);
    }
    entry.data = boundedData(std::move(entry.data));
    task.history.append(std::move(entry));
}

Decision& TeamCoordinator::raiseDecision(Team& team, const QString& kind, const QString& question,
                                         const QString& context, const QStringList& choices,
                                         const QString& recommended, const QString& taskId,
                                         const QString& raisedBy) {
    Decision decision;
    decision.id = QStringLiteral("D-%1").arg(team.nextDecision++);
    decision.kind = kind;
    decision.question = question;
    decision.context = context;
    decision.choices = choices;
    decision.recommended = recommended;
    decision.taskId = taskId;
    decision.raisedBy = raisedBy;
    decision.raisedAt = nowIso();
    team.decisions.append(decision);
    return team.decisions.last();
}

QString storeTeamStart(LocalJournal& journal, const Team& team, const TeamStartPlan& plan,
                       QString* error);

TeamResult TeamCoordinator::create(Team draft, const QString& actor, const QJsonObject& startAt,
                                   const QDateTime& now) {
    QList<Candidate> candidates;
    for (Member& member : draft.members) {
        member.name = member.name.trimmed();
        if (member.role != role::developer)
            member.lane.clear();
        if (const auto found = candidate(member.sessionId))
            candidates.append(*found);
    }
    draft.name = draft.name.trimmed();
    draft.goal = draft.goal.trimmed();
    if (auto refused = rules::validGoal(draft.goal))
        return {.error = refused};
    if (auto refused = rules::canCreate(draft, candidates))
        return {.error = refused};
    draft.sidebarRepository = host_->sidebarRepositoryAtCreation(draft.repository);
    const QString createdAt = nowIso();
    draft.createdAt = createdAt;
    draft.changedAt = createdAt;
    draft.reviews.clear();
    draft.reviewQueue.clear();
    for (Member& member : draft.members) {
        member.joinedAt = createdAt;
        if (member.role == role::reviewer)
            reviewerJoined(draft, member.sessionId);
    }
    syncLeaderReview(draft);
    draft.tasks.clear();
    draft.lastRoutingDecision.reset();
    draft.decisions.clear();
    draft.held = {};
    draft.automaticTurns = 0;
    draft.nextTask = 1;
    draft.nextDecision = 1;
    draft.settingsRevision = 1;
    draft.membersRevision = 1;
    TeamStartPlan startPlan;
    if (!startAt.isEmpty()) {
        TeamStartRequest request;
        if (const auto invalid = parseTeamStart(startAt, &request))
            return {.error = TeamError{invalid->code, invalid->message}};
        const QDateTime clock = now.isValid() ? now : QDateTime::currentDateTimeUtc();
        if (const auto invalid = planTeamStart(request, clock, &startPlan))
            return {.error = TeamError{invalid->code, invalid->message}};
        draft.startWaiting = true;
        draft.startAt = request.at;
        draft.startTimeZone = request.timeZone;
    }
    QString error;
    const auto id =
        journal_->insertTeam(draft.repository, toJson(draft), draft.memberSessions(), &error);
    if (!id)
        return {.error = journalError(error)};
    draft.id = *id;
    draft.revision = 1;
    for (const Member& member : draft.members)
        teamBySession_.insert(member.sessionId, draft.id);
    teams_.insert(draft.id, draft);
    (void)journal_->appendTeamUpdate(
        {.teamId = draft.id,
         .at = createdAt,
         .actor = actor,
         .kind = QStringLiteral("team_created"),
         .text = say(draft.language, QT_TRANSLATE_NOOP("Team", "Team %1 created with %2 members."))
                     .arg(draft.name)
                     .arg(draft.members.size())});
    if (draft.startWaiting) {
        const QString scheduleId = storeTeamStart(*journal_, draft, startPlan, &error);
        if (scheduleId.isEmpty()) {
            (void)journal_->deleteTeam(draft.id);
            teams_.remove(draft.id);
            for (const QString& session : draft.memberSessions())
                teamBySession_.remove(session);
            return {.error = journalError(error)};
        }
        Team& stored = teams_[draft.id];
        const Team before = stored;
        stored.startScheduleId = scheduleId;
        if (const auto failed = commit(stored, before, actor, {})) {
            // The schedule row is already in the journal. Drop the team with it, or the
            // caller's discarded member conversations leave an orphan team behind.
            const qint64 id = draft.id;
            const QStringList sessions = draft.memberSessions();
            QString ignored;
            (void)journal_->deleteTeam(id, &ignored);
            teams_.remove(id);
            for (const QString& session : sessions)
                teamBySession_.remove(session);
            return {.error = failed};
        }
        if (host_)
            host_->schedulesChanged();
    } else {
        emit teamChanged(directoryJson(draft));
        startLeader(draft.id);
    }
    if (const Member* leader = draft.memberWithRole(role::leader))
        emit leaderIntegrationChanged(leader->sessionId);
    return {.teamId = draft.id};
}

TeamResult TeamCoordinator::update(const qint64 teamId, const QJsonObject& changes,
                                   const QString& actor,
                                   const PlanningRepositoryCheckout* prepared) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    QList<Update> updates;
    if (changes.value("planning") == false && changes.contains("expected_revision") &&
        changes.value("expected_revision").toInteger(-1) != team->revision)
        return {.error = TeamError{"stale_revision",
                                   "Planning changed. Review the current round before ending it."}};
    const bool switchPlanning = changes.value("planning_switch") == true;
    if (switchPlanning) {
        if (!prepared)
            return {.error = TeamError{"planning_conflict",
                                       "Use the Planning repository switch command."}};
        static const QSet<QString> fields{"team_id",   "repository",      "integration_branch",
                                          "reason",    "planning_switch", "expected_revision",
                                          "documents", "preview_id"};
        for (auto it = changes.constBegin(); it != changes.constEnd(); ++it)
            if (!fields.contains(it.key()))
                return {.error =
                            TeamError{"invalid_payload", "Send the Planning destination alone."}};
        if (!team->planningPullRequestOpen() || !changes.contains("repository"))
            return {.error = TeamError{"planning_conflict",
                                       "There is no open PR Planning round to switch."}};
    }
    if (team->planning &&
        (team->hasManagedPlanning() || (team->planningPullRequestOpen() && !switchPlanning)) &&
        (changes.contains(QStringLiteral("repository")) ||
         changes.contains(QStringLiteral("integration_branch"))))
        return {.error = TeamError{QStringLiteral("planning_conflict"),
                                   QStringLiteral("The active Planning round pins the repository "
                                                  "and integration branch.")}};
    if (changes.contains(QStringLiteral("name"))) {
        const QString name = changes.value(QStringLiteral("name")).toString().trimmed();
        if (auto invalid = rules::validName(name, QStringLiteral("The team")))
            return {.error = invalid};
        team->name = name;
    }
    if (changes.contains(QStringLiteral("goal"))) {
        const QString goal = changes.value(QStringLiteral("goal")).toString().trimmed();
        if (auto invalid = rules::validGoal(goal)) {
            *team = before;
            return {.error = invalid};
        }
        team->goal = goal;
    }
    // T-90: a new repository is checked with its integration branch, so both change together.
    if (changes.contains(QStringLiteral("repository"))) {
        if (auto invalid = changeRepository(*team, changes, actor, updates, prepared)) {
            *team = before;
            return {.error = invalid};
        }
        if (switchPlanning && updates.isEmpty())
            return {.teamId = teamId};
    } else if (changes.contains(QStringLiteral("integration_branch"))) {
        const QString branch =
            changes.value(QStringLiteral("integration_branch")).toString().trimmed();
        if (auto invalid = rules::validBranch(branch)) {
            *team = before;
            return {.error = invalid};
        }
        // Lanes and merges are checked against it: a team that has one changes it, not drops it.
        if (branch.isEmpty() && !team->integrationBranch.isEmpty()) {
            *team = before;
            return {.error = TeamError{QStringLiteral("invalid_payload"),
                                       QStringLiteral("The integration branch can be changed, "
                                                      "not removed.")}};
        }
        team->integrationBranch = branch;
    }
    if (changes.contains(QStringLiteral("language"))) {
        const QString language = changes.value(QStringLiteral("language")).toString();
        if (auto invalid = rules::validLanguage(language)) {
            *team = before;
            return {.error = invalid};
        }
        if (language != team->language)
            updates.append(
                {.kind = QStringLiteral("language"),
                 .text =
                     say(language, QT_TRANSLATE_NOOP("Team", "Content language preference: %1."))
                         .arg(::faifocode::remote::team_language::nativeName(language)),
                 .data = {{QStringLiteral("from"), team->language},
                          {QStringLiteral("to"), language}}});
        team->language = language;
    }
    if (changes.contains(QStringLiteral("merge_policy"))) {
        const QString policy = changes.value(QStringLiteral("merge_policy")).toString();
        if (policy != role::leader && policy != QStringLiteral("user")) {
            *team = before;
            return {.error =
                        TeamError{QStringLiteral("invalid_payload"),
                                  QStringLiteral("Who merges tasks is \"leader\" or \"user\".")}};
        }
        if (policy != team->mergePolicy) {
            const QString text =
                policy == role::leader
                    ? say(team->language,
                          QT_TRANSLATE_NOOP("Team", "The leader merges reviewed tasks."))
                    : say(team->language,
                          QT_TRANSLATE_NOOP("Team", "The user merges reviewed tasks."));
            // It applies to the tasks that wait for their merge too (ADR 0114 §5). A leader told
            // to merge one must hear that it may not any more.
            const bool withdrawn = withdrawMergeOffers(*team, text);
            updates.append({.kind = QStringLiteral("merge_policy"),
                            .text = text,
                            .actionable = withdrawn && policy != role::leader,
                            .data = {{QStringLiteral("from"), team->mergePolicy},
                                     {QStringLiteral("to"), policy}}});
        }
        team->mergePolicy = policy;
    }
    if (changes.contains(QStringLiteral("leader_writes_requirements")))
        team->leaderWritesRequirements =
            changes.value(QStringLiteral("leader_writes_requirements")).toBool(true);
    // T-40: both apply to tasks that enter review afterwards; a review in flight keeps the
    // rounds and the place it started with.
    if (changes.contains(QStringLiteral("max_rounds"))) {
        int rounds = 0;
        if (auto invalid =
                rules::validReviewRounds(changes.value(QStringLiteral("max_rounds")), &rounds)) {
            *team = before;
            return {.error = invalid};
        }
        if (rounds != team->maxRounds)
            updates.append(
                {.kind = QStringLiteral("review_rounds"),
                 .text =
                     rounds == unlimitedReviewRounds
                         ? say(team->language,
                               QT_TRANSLATE_NOOP("Team", "Max review passes: Unlimited"))
                         : say(team->language, QT_TRANSLATE_NOOP("Team", "Max review passes: %1"))
                               .arg(rounds),
                 .data = {{QStringLiteral("from"), team->maxRounds},
                          {QStringLiteral("to"), rounds}}});
        team->maxRounds = rounds;
    }
    if (changes.contains(QStringLiteral("review_place"))) {
        QString place;
        if (auto invalid =
                rules::validReviewPlace(changes.value(QStringLiteral("review_place")), &place)) {
            *team = before;
            return {.error = invalid};
        }
        if (place != team->reviewPlace)
            updates.append(
                {.kind = QStringLiteral("review_place"),
                 .text =
                     place == place::pullRequest
                         ? say(team->language,
                               QT_TRANSLATE_NOOP("Team", "Reviews are written on the task's pull "
                                                         "request."))
                         : say(team->language,
                               QT_TRANSLATE_NOOP("Team", "Reviews are written on the board.")),
                 .data = {{QStringLiteral("from"), team->reviewPlace},
                          {QStringLiteral("to"), place}}});
        team->reviewPlace = place;
    }
    if (changes.contains(QStringLiteral("developer_fixes_minor"))) {
        bool allowed = true;
        if (auto invalid = rules::validDeveloperFixesMinor(
                changes.value(QStringLiteral("developer_fixes_minor")), &allowed)) {
            *team = before;
            return {.error = invalid};
        }
        if (allowed != team->developerFixesMinor)
            updates.append(
                {.kind = QStringLiteral("developer_fixes_minor"),
                 .text = allowed
                             ? say(team->language,
                                   QT_TRANSLATE_NOOP("Team", "A developer fixes p2 findings and "
                                                             "verifies them without another "
                                                             "review pass."))
                             : say(team->language,
                                   QT_TRANSLATE_NOOP("Team", "Every fix of review findings goes "
                                                             "through another review pass.")),
                 .data = {{QStringLiteral("from"), team->developerFixesMinor},
                          {QStringLiteral("to"), allowed}}});
        team->developerFixesMinor = allowed;
    }
    if (changes.contains(QStringLiteral("turn_budget"))) {
        if (auto invalid =
                changeTurnBudget(*team, changes.value(QStringLiteral("turn_budget")), updates)) {
            *team = before;
            return {.error = invalid};
        }
    }
    if (changes.contains(QStringLiteral("leader_updates"))) {
        if (auto invalid = changeLeaderUpdates(
                *team, changes.value(QStringLiteral("leader_updates")), updates)) {
            *team = before;
            return {.error = invalid};
        }
    }
    if (auto invalid = changePlanning(*team, changes, actor, updates)) {
        *team = before;
        return {.error = invalid};
    }
    if (auto invalid = changeContextReset(*team, changes, updates)) {
        *team = before;
        return {.error = invalid};
    }
    if (changes.contains(QStringLiteral("paused"))) {
        const bool paused = changes.value(QStringLiteral("paused")).toBool();
        if (paused != team->paused) {
            team->paused = paused;
            team->pausedReason = paused ? QStringLiteral("user") : QString{};
            if (!paused) {
                team->automaticTurns = 0; // The user acted on the team (ADR 0114, point 2).
                for (Decision& decision : team->decisions)
                    if (decision.kind == QStringLiteral("budget") &&
                        decision.state == QStringLiteral("open")) {
                        decision.state = QStringLiteral("withdrawn");
                        decision.reason =
                            say(team->language, QT_TRANSLATE_NOOP("Team", "The team was resumed."));
                        decision.answeredAt = nowIso();
                    }
            }
            updates.append(
                {.kind = paused ? QStringLiteral("paused") : QStringLiteral("resumed"),
                 .text = paused ? say(team->language,
                                      QT_TRANSLATE_NOOP("Team", "Automatic turns paused."))
                                : say(team->language,
                                      QT_TRANSLATE_NOOP("Team", "Automatic turns resumed."))});
        }
    }
    // After every other change: a task the same update withdraws is not offered.
    if (before.mergePolicy != team->mergePolicy)
        offerMerges(*team, updates);
    const bool resumed = before.paused && !team->paused;
    const bool planned = before.planning && !team->planning;
    const bool opened = !before.planning && team->planning;
    if (auto failed = commit(*team, before, actor, updates, switchPlanning))
        return {.error = failed};
    if (before.repository != team->repository ||
        before.integrationBranch != team->integrationBranch ||
        before.planningPullRequestOpen() != team->planningPullRequestOpen())
        if (const Member* leader = team->memberWithRole(role::leader))
            emit leaderIntegrationChanged(leader->sessionId);
    if (planned)
        planningEnded(teamId);
    if (switchPlanning)
        planNotes_.remove(teamId);
    if (opened || switchPlanning)
        planningOpened(teamId);
    if (resumed) {
        const Team* current = this->team(teamId);
        const bool waiting = current && current->startWaiting && !current->leaderStarted;
        if (!waiting) {
            releaseHeld(teamId);
            if (const Team* resumedTeam = this->team(teamId)) {
                QStringList members;
                for (const Member& member : resumedTeam->members)
                    members.append(member.sessionId);
                host_->releaseTeamHeldMessages(members);
            }
        } else if (host_) {
            host_->scheduledTeamMayStart(teamId);
        }
        scheduleDigest(teamId);
    }
    if (before.leaderHolds != team->leaderHolds)
        leaderHoldsChanged(teamId);
    if (const Team* current = this->team(teamId)) {
        // An immediate team starts when its goal arrives. A scheduled team whose once
        // fire already passed without a goal starts the same way. A team still armed,
        // or one whose start was cancelled, waits. A paused team, or one whose start
        // run is still queued, waits for resume to promote that run.
        const bool waitingForManualStart = current->startWaiting && current->startAt.isEmpty();
        const bool startQueued = journal_->queuedScheduleRun(current->startScheduleId).has_value();
        if (!current->leaderStarted && !current->paused && !waitingForManualStart &&
            !startStillArmed(*journal_, *current) && !startQueued)
            startLeader(teamId);
    }
    return {.teamId = teamId};
}

bool TeamCoordinator::startLeader(const qint64 teamId) {
    Team* team = mutableTeam(teamId);
    if (!team || team->leaderStarted || team->goal.isEmpty())
        return false;
    const Member* leader = team->memberWithRole(role::leader);
    if (!leader)
        return false;
    const Team before = *team;
    team->leaderStarted = true;
    team->startWaiting = false;
    team->startAt.clear();
    team->startTimeZone.clear();
    team->startScheduleId.clear();
    if (commit(*team, before, QStringLiteral("daemon"), {}))
        return false;
    QStringList members;
    QStringList sessions;
    for (const Member& member : team->members) {
        sessions.append(member.sessionId);
        const auto conversation = host_->teamConversation(member.sessionId);
        const QString number = conversation ? conversation->number : QString{};
        members << QStringLiteral("- #%1 %2, %3%4")
                       .arg(number, member.name, member.role,
                            member.role == role::developer
                                ? QStringLiteral(", lane %1").arg(member.lane)
                                : QString{});
    }
    QStringList body{QStringLiteral("Team %1 is ready and you lead it.").arg(team->name),
                     QStringLiteral("Goal: %1").arg(team->goal),
                     QStringLiteral("Integration branch: %1")
                         .arg(team->integrationBranch.isEmpty() ? QStringLiteral("HEAD")
                                                                : team->integrationBranch),
                     QStringLiteral("Members:"), members.join(QLatin1Char('\n'))};
    // ADR 0114: a mention in the goal points at context; nobody was messaged for it.
    if (const QStringList numbers = rules::goalMentions(team->goal); !numbers.isEmpty()) {
        // Bounded, so the turn fits in one message beside the goal (rules::maximumGoalBytes).
        QStringList mentioned;
        for (const QString& number :
             numbers.first(std::min<qsizetype>(numbers.size(), rules::maximumListedMentions))) {
            const auto conversation = host_->conversationByNumber(number);
            QString title = conversation ? conversation->title : QString{};
            if (title.size() > rules::maximumMentionTitleCharacters)
                title = title.left(rules::maximumMentionTitleCharacters - 1) + QChar(0x2026);
            mentioned << (conversation ? QStringLiteral("- #%1 %2").arg(number, title)
                                       : QStringLiteral("- #%1 (no conversation with this number "
                                                        "on this computer)")
                                             .arg(number));
        }
        if (numbers.size() > rules::maximumListedMentions)
            mentioned << QStringLiteral("- and %1 more; their numbers are in the goal.")
                             .arg(numbers.size() - rules::maximumListedMentions);
        body << QString{} << QStringLiteral("Conversations the goal mentions:")
             << mentioned.join(QLatin1Char('\n'))
             << QStringLiteral("You may ask them for context through agent messaging "
                               "(agents_send). Creating the team sent them nothing.");
    }
    body << QString{}
         << (team->planningPullRequestOpen() ? planningInstructions(*team)
             : team->draftPlanAtStart && team->planningDocument
                 ? QStringLiteral("Discuss the goal with the user and record the next work in the "
                                  "team Markdown plan using team_plan_read and team_plan_write. "
                                  "Use the plan to split the work into ordinary tasks and assign "
                                  "them using the team's usual task tools.")
             : team->activePlanningRound()
                 ? QStringLiteral(
                       "The owner opened managed Planning. Discuss scope, write the "
                       "English Markdown artifact with team_planning_write, and present it "
                       "with team_planning_present. Share the plan Markdown link in this chat. "
                       "Then wait for the owner to lock and finalize the plan in chat. Do not "
                       "create "
                       "or assign implementation tasks "
                       "before the verified plan PR merge.")
             : team->planning
                 ? QStringLiteral("The user plans the work with you first. Discuss the goal: "
                                  "ask what you need, then propose the tasks and their steps. "
                                  "Create no task until the user ends planning.")
                 : QStringLiteral("Plan the work: one task per deliverable, its work as steps "
                                  "with their criteria and its lane (team_task_create), then "
                                  "assign it (team_task_assign)."));
    wake(*team, {.teamId = team->id,
                 .teamName = team->name,
                 .toSession = leader->sessionId,
                 .kind = QStringLiteral("team"),
                 .body = body.join(QLatin1Char('\n'))});
    releaseHeld(teamId);
    // Messages the host held while the team was paused before this start.
    if (host_)
        host_->releaseTeamHeldMessages(sessions);
    return true;
}

std::optional<TeamError>
TeamCoordinator::remove(const qint64 teamId, const QList<QPair<QString, qint64>>& conversations) {
    if (const auto refused = deletionRefusal(teamId))
        return refused;
    const Team* team = this->team(teamId);
    QList<ScheduleRecord> removedSchedules;
    if (const auto rows = journal_->schedules(ScheduleFilter{.teamId = QString::number(teamId)})) {
        for (const ScheduleRecord& row : *rows)
            if (row.target.kind == QLatin1String("team") ||
                row.target.kind == QLatin1String("team_start"))
                removedSchedules.append(row);
    } else if (!journal_->errorString().isEmpty()) {
        return journalError(journal_->errorString());
    }
    QString error;
    if (!journal_->deleteTeam(teamId, &error, conversations))
        return journalError(error);
    if (host_)
        host_->schedulesDeleted(removedSchedules);
    const QString repository = team->repository;
    for (const QString& session : team->memberSessions()) {
        cancelWait(session);
        teamBySession_.remove(session);
    }
    teams_.remove(teamId);
    deleting_.remove(teamId);
    delete digestTimers_.take(teamId);
    idleSince_.remove(teamId);
    leaderWaiting_.remove(teamId);
    delete stallTimers_.take(teamId);
    stalls_.remove(teamId);
    pullRequestCi_.remove(teamId);
    planNotes_.remove(teamId);
    pullRequestWakes_.remove(teamId);
    emit teamRemoved(QString::number(teamId), repository);
    return std::nullopt;
}

TeamResult TeamCoordinator::addMember(const qint64 teamId, Member member, const QString& actor) {
    return addMembers(teamId, {std::move(member)}, actor);
}

TeamResult TeamCoordinator::addMembers(const qint64 teamId, QList<Member> members,
                                       const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    if (members.isEmpty())
        return {.error = TeamError{QStringLiteral("invalid_payload"),
                                   QStringLiteral("Name a member to add.")}};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    QList<Update> updates;
    // T-4: each member is checked against the team as it grows; a refusal leaves it as it was.
    for (Member& member : members) {
        const auto found = candidate(member.sessionId);
        std::optional<TeamError> refused;
        if (!found)
            refused = TeamError{QStringLiteral("invalid_payload"),
                                QStringLiteral("The conversation no longer exists.")};
        member.name = member.name.trimmed();
        if (!refused)
            refused = rules::canAddMember(*team, member, *found);
        if (refused) {
            *team = before;
            return {.error = refused};
        }
        member.joinedAt = nowIso();
        team->members.append(member);
        if (member.role == role::reviewer)
            reviewerJoined(*team, member.sessionId);
        updates.append({.kind = QStringLiteral("member_added"),
                        .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 joined as %2."))
                                    .arg(member.name, roleName(team->language, member.role)),
                        .data = {{QStringLiteral("session_id"), member.sessionId}}});
    }
    syncLeaderReview(*team);
    // An empty role filled again lifts the pause it caused (ADR 0114, point 4).
    if (team->paused && team->pausedReason == QStringLiteral("empty_role") &&
        team->count(role::leader) == 1 && team->count(role::reviewer) >= 1 &&
        team->count(role::developer) >= 1) {
        team->paused = false;
        team->pausedReason.clear();
        for (Decision& decision : team->decisions)
            if (decision.kind == QStringLiteral("empty_role") &&
                decision.state == QStringLiteral("open")) {
                decision.state = QStringLiteral("withdrawn");
                decision.reason =
                    say(team->language, QT_TRANSLATE_NOOP("Team", "The role was filled."));
            }
    }
    if (auto failed = commit(*team, before, actor, updates))
        return {.error = failed};
    return {.teamId = teamId};
}

TeamResult TeamCoordinator::updateMember(const qint64 teamId, const QString& sessionId,
                                         const QString& lane, const QString& actor,
                                         const QString& reason) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    Member* member = team->member(sessionId);
    if (!member || member->role != role::developer)
        return {.error = TeamError{QStringLiteral("not_member"),
                                   QStringLiteral("Only a developer of the team has a lane.")}};
    // T-10: a lane is only a name, so a change names the new one.
    const QString name = lane.trimmed();
    if (name.isEmpty())
        return {.error =
                    TeamError{QStringLiteral("invalid_payload"), QStringLiteral("Name the lane.")}};
    const QString oldLane = member->lane;
    if (name == oldLane)
        return {.teamId = teamId};
    member->lane = name;
    const QString text =
        say(team->language, QT_TRANSLATE_NOOP("Team", "Lane of %1: %2 → %3.%4"))
            .arg(member->name,
                 oldLane.isEmpty() ? say(team->language, QT_TRANSLATE_NOOP("Team", "(none)"))
                                   : oldLane,
                 name,
                 reason.isEmpty()
                     ? QString{}
                     : say(team->language, QT_TRANSLATE_NOOP("Team", " Reason: ")) + reason);
    const QJsonObject data{{QStringLiteral("session_id"), sessionId},
                           {QStringLiteral("lane"), name},
                           {QStringLiteral("old_lane"), oldLane},
                           {QStringLiteral("reason"), reason}};
    // ADR 0114 §4: in the history of every open task of the lanes it touches.
    for (Task& task : team->tasks)
        if (task.state != state::done &&
            (task.owner == sessionId || task.lane == oldLane || task.lane == name))
            addHistory(task, actor, QStringLiteral("lane"), text, data);
    QList<Update> updates{{.kind = QStringLiteral("lane_changed"), .text = text, .data = data}};
    if (auto failed = commit(*team, before, actor, updates))
        return {.error = failed};
    return {.teamId = teamId};
}

void TeamCoordinator::unassignTasksOf(Team& team, const QString& sessionId, const QString& actor,
                                      const QString& reason, QList<Update>& updates) {
    team.relocations.removeIf(
        [&sessionId](const Relocation& move) { return move.session == sessionId; });
    for (Task& task : team.tasks) {
        if (task.owner != sessionId || task.state == state::done)
            continue;
        task.owner.clear();
        task.assignmentHeld = false;
        if (task.state != state::todo) {
            addHistory(task, actor, QStringLiteral("state"),
                       QStringLiteral("%1 → %2: %3")
                           .arg(stateName(team.language, task.state),
                                stateName(team.language, state::todo), reason),
                       {{QStringLiteral("from"), task.state}, {QStringLiteral("to"), state::todo}});
            task.state = state::todo;
            task.acceptance.reset();
            withdrawMergeOffer(team, task, reason);
        }
        addHistory(task, actor, QStringLiteral("owner"),
                   say(team.language, QT_TRANSLATE_NOOP("Team", "Unassigned: %1")).arg(reason),
                   {{QStringLiteral("from"), sessionId}, {QStringLiteral("to"), QString{}}});
        updates.append(
            {.kind = QStringLiteral("task_unassigned"),
             .text = say(team.language, QT_TRANSLATE_NOOP("Team", "%1 is unassigned: %2"))
                         .arg(task.id, reason),
             .taskId = task.id,
             .actionable = true});
    }
}

TeamResult TeamCoordinator::removeMember(const qint64 teamId, const QString& sessionId,
                                         const QString& actor) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return {.error = notFound()};
    // Before any pointer into the team: the copy shares its lists until they detach.
    const Team before = *team;
    if (auto refused = rules::canRemoveMember(*team, sessionId))
        return {.error = refused};
    // The last reviewer leaves only if the leader can review in its place.
    if (team->member(sessionId)->role == role::reviewer && team->count(role::reviewer) == 1) {
        const Member* leader = team->memberWithRole(role::leader);
        const auto found = leader ? candidate(leader->sessionId) : std::nullopt;
        if (auto refused = rules::leaderCanReview(*team, found ? found->provider : QString{}))
            return {.error = refused};
    }
    const QString name = team->member(sessionId)->name;
    QList<Update> updates;
    cancelWait(sessionId);
    unassignTasksOf(*team, sessionId, actor, QStringLiteral("%1 left the team").arg(name), updates);
    // T-23: a reviewer's reviews go to the other one, or to the leader when it was the last.
    reviewerLeft(*team, sessionId);
    team->members.removeIf([&](const Member& member) { return member.sessionId == sessionId; });
    syncLeaderReview(*team);
    updates.prepend(
        {.kind = QStringLiteral("member_removed"),
         .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 left the team.")).arg(name),
         .data = {{QStringLiteral("session_id"), sessionId}}});
    if (auto failed = commit(*team, before, actor, updates))
        return {.error = failed};
    return {.teamId = teamId};
}

void TeamCoordinator::conversationDeleted(const QString& sessionId) {
    Team* team = mutableTeamOf(sessionId);
    if (!team)
        return;
    const Team before = *team;
    const Member* member = team->member(sessionId);
    const QString role = member->role;
    const QString name = member->name;
    cancelWait(sessionId);
    QList<Update> updates;
    unassignTasksOf(*team, sessionId, QStringLiteral("daemon"),
                    QStringLiteral("%1 was deleted").arg(name), updates);
    team->members.removeIf([&](const Member& entry) { return entry.sessionId == sessionId; });
    updates.prepend(
        {.kind = QStringLiteral("member_removed"),
         .text = say(team->language, QT_TRANSLATE_NOOP("Team", "%1 was deleted and left the team."))
                     .arg(name),
         .data = {{QStringLiteral("session_id"), sessionId}}});
    // The reviews it had go to the other reviewer, or wait for the next one, the review in
    // flight first.
    reviewerLeft(*team, sessionId);
    syncLeaderReview(*team);
    // Without a reviewer the leader reviews, if its agent can; only then is the role not empty.
    if (team->count(role) == 0 && !(role == role::reviewer && leaderReviews(*team))) {
        const QString empty = roleName(team->language, role);
        team->paused = true;
        team->pausedReason = QStringLiteral("empty_role");
        raiseDecision(
            *team, QStringLiteral("empty_role"),
            say(team->language,
                QT_TRANSLATE_NOOP("Team", "The team has no %1. Add one or delete the team?"))
                .arg(empty),
            say(team->language,
                QT_TRANSLATE_NOOP("Team",
                                  "%1 was deleted. The team is paused until the role is filled."))
                .arg(name),
            {say(team->language, QT_TRANSLATE_NOOP("Team", "Add a %1")).arg(empty),
             say(team->language, QT_TRANSLATE_NOOP("Team", "Delete the team"))},
            say(team->language, QT_TRANSLATE_NOOP("Team", "Add a %1")).arg(empty), {},
            QStringLiteral("daemon"));
        updates.append(
            {.kind = QStringLiteral("paused"),
             .text = say(team->language, QT_TRANSLATE_NOOP("Team", "Paused: the team has no %1."))
                         .arg(empty),
             .actionable = false});
    }
    if (commit(*team, before, QStringLiteral("daemon"), updates))
        qWarning("Unable to record that %s left its team.", qUtf8Printable(sessionId));
}

std::optional<TeamError> TeamCoordinator::archiveRefusal(const QString& sessionId) const {
    const Team* team = teamOf(sessionId);
    if (!team)
        return std::nullopt;
    // A developer, or one of several reviewers, can be removed; the leader and the last reviewer
    // stay as long as the team does.
    const Member* member = team->member(sessionId);
    const QString role = member ? member->role : QString{};
    if (role == role::leader)
        return TeamError{QStringLiteral("team_member"),
                         QStringLiteral("This conversation leads team %1, and a team keeps its "
                                        "leader. Delete the team before archiving it.")
                             .arg(team->name)};
    // The last reviewer stays while the leader could not review in its place.
    if (role == role::reviewer && team->count(role::reviewer) <= 1 && !leaderReviews(*team))
        return TeamError{QStringLiteral("team_member"),
                         QStringLiteral("This conversation reviews for team %1, and its leader "
                                        "cannot review in its place. Give the team another "
                                        "reviewer, or delete it, before archiving this "
                                        "conversation.")
                             .arg(team->name)};
    return TeamError{QStringLiteral("team_member"),
                     QStringLiteral("This conversation is on team %1. Remove it from the team "
                                    "before archiving it.")
                         .arg(team->name)};
}

} // namespace faifocode::daemon::teams

// ADR 0140: the leader's team_task_cleanup. It removes the worktrees of merged tasks through the
// team's cleanup run (TeamCoordinatorCleanup.cpp), so they go one after another off the event
// loop and each meets every check again. Nothing here starts by itself: no timer, no retry and
// no start of the daemon removes a worktree. A task keeps one record of it:
//   ready    merged and verified, still on disk
//   removing handed to Git; found after a restart, the next call finishes it
//   kept     a check refused, with the reason; the next call checks again
//   removed  gone
#include "teams/TeamCoordinator.h"
#include "teams/TeamWorkplaces.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QMap>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <utility>

namespace faifocode::daemon::teams {
namespace {

constexpr qsizetype maximumTasks = 200;

QString keyOf(const qint64 teamId, const QString& taskId) {
    return QString::number(teamId) + QLatin1Char('/') + taskId;
}

bool isGone(const QString& path) {
    const QFileInfo checkout(path);
    return !checkout.exists() && !checkout.isSymLink();
}

// The entry that made a done task done, when that was a merge this daemon verified.
const HistoryEntry* mergeOf(const Task& task) {
    for (auto entry = task.history.crbegin(); entry != task.history.crend(); ++entry) {
        if (entry->kind == "user_completion_override" || entry->kind == "closed" ||
            (entry->kind == "state" && entry->data.value("to") == state::done))
            return nullptr;
        if (entry->kind == "merged")
            return entry->actor == "daemon" ? &*entry : nullptr;
    }
    return nullptr;
}

// What the leader does about a worktree that stays. The host answers in words, so this reads
// them; an answer it does not know goes to the user, who can look at the folder.
QString nextStep(const QString& reason) {
    struct Step final {
        const char* phrase;
        const char* next;
    };
    static constexpr const char* again = "Call team_task_cleanup again once it has ended.";
    static constexpr const char* close =
        "Ask the member who started it, or the user, to close it; then call again.";
    static constexpr const char* save =
        "Ask the task's owner to commit and push the work or say it can go; then call again.";
    static constexpr Step steps[] = {
        {"background command", close},
        {"did not end", close},
        {"as its working directory", close},
        {"as their working directory", close},
        {"also works in", "Wait until that task is done, then call again."},
        {"reported as shared",
         "Leave it to the others who use it. Once nobody does, report it with shared false, then "
         "call again."},
        {"is running", again},
        {"job has ended", again},
        {"waits for", again},
        {"once it is idle", again},
        {"once the conversation is idle", again},
        {"being removed", again},
        {"in time", "Call team_task_cleanup again."},
        {"timed out", "Call team_task_cleanup again."},
        {"could not be recorded", "Call team_task_cleanup again."},
        {"could not be moved out", "Call team_task_cleanup again once that conversation is idle."},
        {"uncommitted", save},
        {"untracked", save},
        {"ignored", save},
        {"no remote branch", save},
        {"not pushed", save},
    };
    for (const Step& step : steps)
        if (reason.contains(QLatin1String(step.phrase), Qt::CaseInsensitive))
            return QString::fromLatin1(step.next);
    return QStringLiteral("Tell the user, who can look at the folder and remove it from the team "
                          "page.");
}

QJsonObject refusedOutcome(const QString& reason) {
    return {{QStringLiteral("state"), QStringLiteral("refused")},
            {QStringLiteral("reason"), reason}};
}

QJsonObject keptOutcome(const QString& reason) {
    return {{QStringLiteral("state"), QStringLiteral("kept")},
            {QStringLiteral("reason"), reason},
            {QStringLiteral("next"), nextStep(reason)}};
}

QJsonObject removedOutcome(const QString& note = {}) {
    QJsonObject outcome{{QStringLiteral("state"), QStringLiteral("removed")}};
    if (!note.isEmpty())
        outcome.insert(QStringLiteral("note"), note);
    return outcome;
}

} // namespace

struct TeamCoordinator::MergedCleanupCall final {
    qint64 teamId{0};
    // What the free space is read for, before and after.
    QStringList paths;
    bool simulators{false};
    QMap<QString, qint64> space;
    QStringList waiting;
    QJsonArray removed;
    QJsonArray kept;
    QJsonArray refused;
    QJsonArray pending;
    CleanupAnswer done;

    void add(const QString& taskId, QJsonObject outcome) {
        waiting.removeAll(taskId);
        const QString state = outcome.take(QStringLiteral("state")).toString();
        outcome.insert(QStringLiteral("task_id"), taskId);
        (state == QStringLiteral("removed")   ? removed
         : state == QStringLiteral("kept")    ? kept
         : state == QStringLiteral("refused") ? refused
                                              : pending)
            .append(outcome);
    }
};

bool TeamCoordinator::isLeader(const Team& team, const QString& actor) {
    const Member* leader = team.memberWithRole(role::leader);
    return leader && leader->sessionId == actor;
}

qint64 TeamCoordinator::mergedAtMs(const Task& task, const qint64 otherwise) {
    const HistoryEntry* merge = mergeOf(task);
    if (!merge && otherwise > 0)
        return otherwise;
    const auto at =
        merge ? QDateTime::fromString(merge->at, Qt::ISODateWithMs) : QDateTime::currentDateTime();
    return at.isValid() ? at.toMSecsSinceEpoch() : QDateTime::currentMSecsSinceEpoch();
}

QStringList TeamCoordinator::mergedWorktreesLeft(const Team& team) {
    QStringList left;
    for (const Task& task : team.tasks)
        if (task.state == state::done && !task.worktree.isEmpty() &&
            (task.mergedWorktreeCleanup.isEmpty()
                 ? mergeOf(task) != nullptr && !isGone(task.worktree)
                 : task.mergedWorktreeCleanup.value("state") != QStringLiteral("removed")))
            left.append(task.id);
    return left;
}

QJsonObject TeamCoordinator::mergedWorktreeRecord(const Team& team, const Task& task,
                                                  const QJsonObject& evidence,
                                                  const QString& identity) {
    auto record = evidence;
    record.insert("path", task.worktree);
    record.insert("repository", taskScope(team, task).repository);
    record.insert("identity", identity);
    record.insert("state", "ready");
    return record;
}

// What the history of a task without a record proves of its merge; empty when it does not.
QJsonObject TeamCoordinator::mergeEvidence(const Team& team, const Task& task) {
    const HistoryEntry* merge = mergeOf(task);
    if (!merge)
        return {};
    const QJsonObject evidence = merge->data;
    const auto scope = taskScope(team, task);
    const QString commit = evidence.value("merge_commit").toString();
    const QString repository = evidence.value("repository_id").toString();
    const bool isHash = commit.size() == 40 && std::ranges::all_of(commit, [](const QChar value) {
                            return (value >= QLatin1Char('0') && value <= QLatin1Char('9')) ||
                                   (value >= QLatin1Char('a') && value <= QLatin1Char('f'));
                        });
    if (!isHash || !risk::evidenceId(repository) || !recordsPullRequest(task) ||
        evidence.value("pull_request") != task.pullRequest ||
        evidence.value("accepted_head") != task.headCommit ||
        evidence.value("accepted_branch") != task.branch ||
        evidence.value("integration_branch") != scope.integrationBranch ||
        evidence.value("acceptance_source").toString().isEmpty())
        return {};
    return evidence;
}

// A task merged before the daemon kept a record of its worktree gets one now, when its history
// proves the merge and the folder is the one it worked in.
QJsonObject TeamCoordinator::recordFromHistory(const Team& team, const Task& task,
                                               const CheckoutFacts& facts) {
    const QJsonObject evidence = mergeEvidence(team, task);
    if (evidence.isEmpty() || facts.repositoryId != evidence.value("repository_id").toString() ||
        facts.head != task.headCommit)
        return {};
    const QJsonObject record = mergedWorktreeRecord(team, task, evidence, facts.identity);
    bool dated = false;
    const qint64 born = facts.identity.section(QLatin1Char('|'), -1).toLongLong(&dated);
    const auto mergedAt = QDateTime::fromString(mergeOf(task)->at, Qt::ISODateWithMs);
    // A checkout created after the merge cannot be the one the task worked in, even at the same
    // branch and head.
    return dated && mergedAt.isValid() && born <= mergedAt.toMSecsSinceEpoch() ? record
                                                                               : QJsonObject{};
}

bool TeamCoordinator::updateMergedWorktree(const qint64 teamId, const QString& taskId,
                                           const QJsonObject& previous, const QJsonObject& next) {
    Team* team = mutableTeam(teamId);
    if (!team)
        return false;
    const Team before = *team;
    Task* task = team->task(taskId);
    if (!task || task->state != state::done || task->mergedWorktreeCleanup != previous)
        return false;
    if (previous == next)
        return true;
    task->mergedWorktreeCleanup = next;
    return !commit(*team, before, QStringLiteral("daemon"), {});
}

// Gives those of `ids` that have no record theirs, saved once for all of them. The answer says
// why one stays without.
QHash<QString, QString> TeamCoordinator::recordMerges(const qint64 teamId, const QStringList& ids,
                                                      const QHash<QString, CheckoutFacts>& facts) {
    QHash<QString, QString> refused;
    Team* team = mutableTeam(teamId);
    const Team before = *team;
    QStringList recorded;
    for (const QString& id : ids) {
        Task* task = team->task(id);
        if (!task || task->state != state::done || !task->mergedWorktreeCleanup.isEmpty())
            continue;
        const QJsonObject record = recordFromHistory(before, *task, facts.value(id));
        if (record.isEmpty()) {
            refused.insert(id, QStringLiteral("%1 was not closed by a merge FaifoCode verified. "
                                              "The user removes its worktree from the team page.")
                                   .arg(id));
            continue;
        }
        task->mergedWorktreeCleanup = record;
        recorded.append(id);
    }
    if (!recorded.isEmpty() && commit(*team, before, QStringLiteral("daemon"), {}))
        for (const QString& id : std::as_const(recorded))
            refused.insert(id, {}); // Not saved, which the next call tries again.
    return refused;
}

void TeamCoordinator::keepMergedWorktree(const qint64 teamId, const QString& taskId,
                                         const QString& actor, const QString& reason) {
    const Team* team = this->team(teamId);
    const Task* task = team ? team->task(taskId) : nullptr;
    if (!task || task->mergedWorktreeCleanup.isEmpty())
        return;
    const QJsonObject previous = task->mergedWorktreeCleanup;
    // Asked again with the same answer, nothing is written.
    if (previous.value("state") == QStringLiteral("kept") && previous.value("reason") == reason)
        return;
    auto next = previous;
    next.insert("state", "kept");
    next.insert("reason", reason);
    next.insert("at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    next.insert("by", actor);
    // Unsaved, the answer still says it and the next call checks again.
    (void)updateMergedWorktree(teamId, taskId, previous, next);
}

void TeamCoordinator::cleanupMerged(const qint64 teamId, const QStringList& taskIds,
                                    const bool allMerged, const QString& actor,
                                    CleanupAnswer done) {
    const Team* board = team(teamId);
    if (!board || !isLeader(*board, actor)) {
        done(TeamError{QStringLiteral("role_forbidden"),
                       QStringLiteral("Only the team's leader cleans up after a merge.")},
             {});
        return;
    }
    QStringList ids;
    for (const QString& id : taskIds)
        if (!id.trimmed().isEmpty() && !ids.contains(id.trimmed()))
            ids.append(id.trimmed());
    if (ids.isEmpty() != allMerged || ids.size() > maximumTasks) {
        done(
            TeamError{QStringLiteral("invalid_payload"),
                      QStringLiteral("Give either task_ids, one to %1 of them, or all_merged true.")
                          .arg(maximumTasks)},
            {});
        return;
    }
    if (allMerged) {
        const QStringList left = mergedWorktreesLeft(*board);
        for (const Task& task : board->tasks)
            if (left.contains(task.id) || unreadCleanups_.contains(keyOf(teamId, task.id)) ||
                (task.state == state::done && !task.mergedWorktreeCleanup.isEmpty() &&
                 placesLeft(task)))
                ids.append(task.id);
        ids.append(archivedExpiredLogs(teamId));
        for (const QString& key : unreadCleanups_.keys()) {
            const QString id = key.section(QLatin1Char('/'), 1);
            if (key == keyOf(teamId, id) && !board->task(id) && !ids.contains(id))
                ids.append(id);
        }
    }
    auto call = std::make_shared<MergedCleanupCall>();
    call->teamId = teamId;
    call->waiting = ids;
    call->done = std::move(done);
    // Those merged before a record was kept: Git is asked about them, off the event loop.
    QList<Task> unrecorded;
    for (const QString& id : std::as_const(ids)) {
        const Task* onBoard = board->task(id);
        const auto archived = onBoard ? std::nullopt : archivedTask(teamId, id);
        if (!onBoard && !archived)
            continue;
        const Task& task = onBoard ? *onBoard : archived->first;
        // An archived task has no worktree left to record.
        if (onBoard && task.state == state::done && task.mergedWorktreeCleanup.isEmpty() &&
            !mergeEvidence(*board, task).isEmpty())
            unrecorded.append(task);
        call->paths.append(QFileInfo(taskScope(*board, task).repository).path());
        for (const QJsonValue& value : task.workplaces) {
            const QJsonObject place = value.toObject();
            if (!workplaces::isLeft(place))
                continue;
            if (place.value("kind") == QStringLiteral("simulator"))
                call->simulators = true;
            else
                call->paths.append(place.value("path").toString());
        }
    }
    call->paths.removeDuplicates();
    mergedCleanupCalls_.append(call);
    // From here, not from the first removal: the leader waits for all of it. The removals go on
    // without the caller; a later call reads their outcome.
    QTimer::singleShot(mergedCleanupWait_, this,
                       [this, late = std::weak_ptr<MergedCleanupCall>(call)] {
                           if (const auto call = late.lock(); call && call->done)
                               answerMergedCleanup(call);
                       });
    const auto start = [guard = QPointer<TeamCoordinator>(this), teamId, ids, actor,
                        call](const QHash<QString, CheckoutFacts>& facts) {
        if (guard)
            guard->startMergedCleanup(teamId, ids, actor, call, facts);
    };
    host_->askFreeSpace(call->paths, call->simulators,
                        [guard = QPointer<TeamCoordinator>(this), team = *board, unrecorded, call,
                         start](const QMap<QString, qint64>& space) {
                            if (!guard)
                                return;
                            call->space = space;
                            if (unrecorded.isEmpty())
                                start({});
                            else
                                guard->host_->askCheckouts(team, unrecorded, start);
                        });
}

void TeamCoordinator::startMergedCleanup(const qint64 teamId, const QStringList& ids,
                                         const QString& actor,
                                         const std::shared_ptr<MergedCleanupCall>& call,
                                         const QHash<QString, CheckoutFacts>& facts) {
    const Team* board = team(teamId);
    if (!board || !isLeader(*board, actor)) {
        mergedCleanupCalls_.removeAll(call);
        if (const CleanupAnswer done = std::exchange(call->done, nullptr))
            done(TeamError{QStringLiteral("role_forbidden"),
                           QStringLiteral("Only the team's leader cleans up after a merge.")},
                 {});
        return;
    }
    // Held back until all of them are started, so that the first outcomes do not answer alone.
    // Without it the call was answered already, and its outcomes are kept for the next one.
    CleanupAnswer done = std::exchange(call->done, nullptr);
    const auto tell = [&](const QString& id, const QJsonObject& outcome) {
        // A refusal is about the moment it was asked, so it is not kept.
        if (done || outcome.value("state") != QStringLiteral("refused"))
            noteCleanupOutcome(teamId, id, true, outcome);
    };
    const auto inRun = [this, teamId](const QString& id) {
        const auto run = cleanups_.constFind(teamId);
        return cleansPlaces(teamId, id) ||
               (run != cleanups_.cend() && (run->removing == id || run->waiting.contains(id)));
    };
    QStringList start;
    QStringList placesOnly;
    QStringList asked;
    for (const QString& id : std::as_const(ids))
        // Another call's removal can have told this one meanwhile.
        if (call->waiting.contains(id) && !inRun(id))
            asked.append(id);
    const QHash<QString, QString> refused = recordMerges(teamId, asked, facts);
    for (const QString& id : std::as_const(asked)) {
        // What an earlier call did not wait for is said once before the task is tried again.
        if (const QJsonObject unread = unreadCleanups_.take(keyOf(teamId, id)); !unread.isEmpty()) {
            tell(id, unread);
            continue;
        }
        const Task* task = team(teamId)->task(id);
        const auto archived = task ? std::nullopt : archivedTask(teamId, id);
        if (archived)
            task = &archived->first;
        if (!task) {
            tell(id, refusedOutcome(QStringLiteral("There is no task %1.").arg(id)));
            continue;
        }
        if (task->state != state::done) {
            tell(id, refusedOutcome(QStringLiteral("%1 is not done.").arg(id)));
            continue;
        }
        // A task left the board only once its worktree was gone.
        if (archived || task->mergedWorktreeCleanup.value("state") == QStringLiteral("removed")) {
            // Also with nothing to remove: what is shared or elsewhere is listed with its reason.
            placesOnly.append(id);
            continue;
        }
        if (const auto without = refused.constFind(id); without != refused.cend()) {
            tell(id, without->isEmpty()
                         ? keptOutcome(QStringLiteral("The cleanup could not be recorded."))
                         : refusedOutcome(*without));
            continue;
        }
        start.append(id);
    }
    if (!start.isEmpty())
        queueCleanup(teamId, start, actor);
    for (const QString& id : std::as_const(placesOnly))
        cleanPlaces({.teamId = teamId, .taskId = id, .actor = actor, .outcome = removedOutcome()});
    call->done = std::move(done);
    if (call->waiting.isEmpty() && call->done)
        answerMergedCleanup(call);
}

void TeamCoordinator::answerMergedCleanup(const std::shared_ptr<MergedCleanupCall>& call) {
    mergedCleanupCalls_.removeAll(call);
    for (const QString& id : std::as_const(call->waiting))
        call->pending.append(QJsonObject{{QStringLiteral("task_id"), id}});
    QJsonObject answer{{QStringLiteral("removed"), call->removed},
                       {QStringLiteral("kept"), call->kept},
                       {QStringLiteral("refused"), call->refused},
                       {QStringLiteral("pending"), call->pending}};
    // Whom to ask what else there is: a list nobody confirmed is not the whole list.
    QJsonArray notReported;
    const Team* team = this->team(call->teamId);
    for (const QJsonArray& tasks : {call->removed, call->kept}) {
        for (const QJsonValue& value : tasks) {
            const QString id = value.toObject().value(QStringLiteral("task_id")).toString();
            const Task* task = team ? team->task(id) : nullptr;
            const auto archived = team && !task ? archivedTask(call->teamId, id) : std::nullopt;
            if (archived)
                task = &archived->first;
            QStringList names;
            for (const QString& session : task ? workplaces::unconfirmed(*task) : QStringList{})
                if (const Member* member = team->member(session))
                    names.append(member->name);
            if (!names.isEmpty())
                notReported.append(
                    QJsonObject{{QStringLiteral("task_id"), id},
                                {QStringLiteral("members"), QJsonArray::fromStringList(names)}});
        }
    }
    if (!notReported.isEmpty())
        answer.insert(QStringLiteral("not_reported"), notReported);
    if (!call->pending.isEmpty())
        answer.insert(QStringLiteral("note"),
                      QStringLiteral("Pending tasks are still being cleaned up. Call "
                                     "team_task_cleanup with them again for the outcome."));
    host_->askFreeSpace(
        call->paths, call->simulators,
        [done = std::exchange(call->done, nullptr), answer,
         before = call->space](const QMap<QString, qint64>& after) mutable {
            QJsonArray space;
            for (auto it = after.cbegin(); it != after.cend(); ++it)
                if (before.contains(it.key()))
                    space.append(
                        QJsonObject{{QStringLiteral("volume"), it.key()},
                                    {QStringLiteral("free_bytes_before"), before.value(it.key())},
                                    {QStringLiteral("free_bytes_after"), it.value()}});
            if (!space.isEmpty()) {
                answer.insert(QStringLiteral("space"), space);
                answer.insert(QStringLiteral("space_note"),
                              QStringLiteral("Approximate: other work uses these disks too, and "
                                             "some give space back later."));
            }
            done(std::nullopt, answer);
        });
}

// A worktree of the cleanup run has its outcome: every call that waits for it learns it. One
// the leader asked for that no call waits for anymore is kept for the next call.
void TeamCoordinator::noteCleanupOutcome(const qint64 teamId, const QString& taskId,
                                         const bool byLeader, const QJsonObject& outcome) {
    bool told = false;
    const auto calls = mergedCleanupCalls_;
    for (const auto& call : calls) {
        if (call->teamId != teamId || !call->waiting.contains(taskId))
            continue;
        told = true;
        call->add(taskId, outcome);
        if (call->waiting.isEmpty() && call->done)
            answerMergedCleanup(call);
    }
    // One left unfinished is not over: the next call finishes it instead of hearing this again.
    if (!told && byLeader && outcome.value("state") != QStringLiteral("unfinished"))
        unreadCleanups_.insert(keyOf(teamId, taskId), outcome);
}

void TeamCoordinator::mergedRemovalEnded(const qint64 teamId, const QString& taskId,
                                         const QString& actor, const TeamResult& result,
                                         const QString& note) {
    const bool byLeader = actor != QStringLiteral("user");
    // The leader's cleanup goes on with the task's other places, whatever came of the worktree.
    const auto ended = [&](const QJsonObject& outcome) {
        if (byLeader)
            cleanPlaces({.teamId = teamId, .taskId = taskId, .actor = actor, .outcome = outcome});
        else
            noteCleanupOutcome(teamId, taskId, byLeader, outcome);
    };
    if (result.ok()) {
        ended(removedOutcome(note));
        return;
    }
    const QString reason = result.error->message;
    const Team* team = this->team(teamId);
    const Task* task = team ? team->task(taskId) : nullptr;
    if (byLeader && task && isGone(task->worktree)) {
        ended({{QStringLiteral("state"), QStringLiteral("unfinished")},
               {QStringLiteral("reason"),
                QStringLiteral("The folder is gone, but the removal is not recorded yet: %1")
                    .arg(reason)}});
        return;
    }
    if (byLeader)
        keepMergedWorktree(teamId, taskId, actor, reason);
    ended(keptOutcome(reason));
}

// Tries once more the moves of conversations out of `path`, then says why one still stands
// there; empty when none does.
void TeamCoordinator::settleMovesOut(const qint64 teamId, const QString& path, PointDone done) {
    const auto sessionsIn = [this, teamId, path] {
        QStringList sessions;
        if (const Team* team = this->team(teamId))
            for (const Relocation& move : team->relocations)
                if (move.from == path && !sessions.contains(move.session))
                    sessions.append(move.session);
        return sessions;
    };
    const QStringList sessions = sessionsIn();
    if (sessions.isEmpty()) {
        done({});
        return;
    }
    struct Moves final {
        qsizetype waiting{0};
        QStringList errors;
    };
    auto moves = std::make_shared<Moves>();
    moves->waiting = sessions.size();
    for (const QString& session : sessions)
        settleRelocations(teamId, session,
                          [guard = QPointer<TeamCoordinator>(this), moves, path, sessionsIn,
                           done](const QString& error) {
                              if (!error.isEmpty())
                                  moves->errors.append(error);
                              if (--moves->waiting > 0 || !guard)
                                  return;
                              if (sessionsIn().isEmpty())
                                  done({});
                              else if (moves->errors.isEmpty())
                                  done(QStringLiteral("The move of a conversation out of %1 could "
                                                      "not be recorded.")
                                           .arg(path));
                              else
                                  done(QStringLiteral("A conversation could not be moved out of "
                                                      "%1: %2")
                                           .arg(path, moves->errors.join(QLatin1Char(' '))));
                          });
}

// One line for a digest that is sent anyway, at most three times for a task: which merged work
// still has its worktree on disk.
QStringList TeamCoordinator::addWorktreeReminder(TeamMessage& digest) const {
    constexpr int maximumReminders = 3;
    constexpr qsizetype maximumNamed = 12;
    const Team* team = this->team(digest.teamId);
    if (!team)
        return {};
    QStringList left;
    int remaining = 0;
    for (const Task& task : team->tasks) {
        const QString state = task.mergedWorktreeCleanup.value("state").toString();
        const int reminded = task.mergedWorktreeCleanup.value("reminded").toInt();
        if (task.state != state::done || task.worktree.isEmpty() || reminded >= maximumReminders ||
            (state != QStringLiteral("ready") && state != QStringLiteral("kept")))
            continue;
        if (left.size() < maximumNamed)
            left.append(task.id);
        else
            ++remaining;
    }
    if (left.isEmpty())
        return {};
    QString named = left.join(QStringLiteral(", "));
    if (remaining > 0)
        named += QStringLiteral(" and %1 more").arg(remaining);
    digest.body += QLatin1Char('\n') +
                   QStringLiteral("Merged work with its worktree still on disk: %1. Remove it with "
                                  "team_task_cleanup.")
                       .arg(named);
    return left;
}

void TeamCoordinator::noteDigestReminders(const QString& sessionId, const QStringList& reminders) {
    Team* team = reminders.isEmpty() ? nullptr : mutableTeamOf(sessionId);
    if (!team)
        return;
    const Team before = *team;
    bool changed = false;
    for (const auto& id : reminders)
        if (Task* task = team->task(id); task && task->state == state::done) {
            const int count = task->mergedWorktreeCleanup.value("reminded").toInt();
            if (count < 3) {
                task->mergedWorktreeCleanup.insert("reminded", count + 1);
                changed = true;
            }
        }
    if (changed)
        (void)commit(*team, before, QStringLiteral("daemon"), {});
}

} // namespace faifocode::daemon::teams

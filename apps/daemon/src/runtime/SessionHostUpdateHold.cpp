// The one gate that stops new work while Windows replaces FaifoCode's package (ADR 2026-12-08).
// Everything that starts work asks it before taking the work: turns, managed jobs and their
// wakes, queued agent messages, schedules and requests from paired devices.
#include "runtime/SessionHost.h"

#include "agents/AgentBroker.h"
#include "runtime/ManagedTaskBridge.h"
#include "schedule/JournalScheduleStore.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCoordinator.h"

#include <algorithm>

namespace faifocode::daemon {

QStringList SessionHost::updateBlockers() const {
    const auto turns =
        std::count_if(sessions_.cbegin(), sessions_.cend(), [](const Session& session) {
            const QString& state = session.stored.state;
            return session.startingTurn || state == QStringLiteral("starting") ||
                   state == QStringLiteral("running") ||
                   state == QStringLiteral("waiting_for_input") ||
                   state == QStringLiteral("stopping");
        });
    QStringList blockers;
    if (turns == 1)
        blockers.append(QStringLiteral("1 agent turn is running."));
    else if (turns > 1)
        blockers.append(QStringLiteral("%1 agent turns are running.").arg(turns));
    if (managedTasks_ && managedTasks_->hasExecutions())
        blockers.append(QStringLiteral("A background job is running."));
    if (std::any_of(sessions_.cbegin(), sessions_.cend(),
                    [](const Session& session) { return hasLiveBackgroundTasks(session); }))
        blockers.append(QStringLiteral("An agent has a background task running."));
    if (providerForks_ > 0 || !forksInFlight_.isEmpty())
        blockers.append(QStringLiteral("A conversation is being forked."));
    if (teamChecksPending())
        blockers.append(QStringLiteral("A team check is running."));
    // Deleting worktrees runs beside this thread, and a team's cleanup asks Git between two.
    if (!workspaceWorktreesBeingRemoved_.isEmpty() || (teams_ && teams_->removalsOpen()))
        blockers.append(QStringLiteral("Worktrees are being removed."));
    // What only memory remembers would be lost with the process (ADR 2026-12-08).
    if (*worktreesBeingAdded_ > 0)
        blockers.append(QStringLiteral("A worktree is being created."));
    if (managedTasks_ && managedTasks_->startingSetups())
        blockers.append(QStringLiteral("A worktree is being set up."));
    if (!planningOperations_.isEmpty())
        blockers.append(QStringLiteral("A team plan is being saved."));
    return blockers;
}

std::shared_ptr<void> SessionHost::noteWorktreeBeingAdded() {
    ++*worktreesBeingAdded_;
    return {nullptr, [count = worktreesBeingAdded_](void*) { --*count; }};
}

bool SessionHost::holdForUpdate() {
    if (!updateBlockers().isEmpty())
        return false;
    updateHeld_ = true;
    return true;
}

void SessionHost::releaseUpdateHold() {
    if (!updateHeld_)
        return;
    updateHeld_ = false;
    // Take up what waited: queued messages and schedules that came due. Job wakes stay
    // pending in their bridge, whose poll delivers them.
    if (agents_ != nullptr)
        agents_->resume();
    noteSchedulesChanged();
}

QJsonObject SessionHost::heldForUpdateError() {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), QStringLiteral("daemon_restarting")},
            {QStringLiteral("error_message"),
             QStringLiteral("FaifoEngine is installing an update. Try again in a moment.")}};
}

std::optional<QJsonObject> SessionHost::remoteRequestRefusal() {
    remoteRequest_.start();
    if (updateHeld_)
        return heldForUpdateError();
    return std::nullopt;
}

bool SessionHost::hasQueuedAgentMessages() const {
    return journal_ != nullptr && !journal_->sessionsWithQueuedAgentMessages().isEmpty();
}

std::optional<QDateTime> SessionHost::nextScheduledRunAt() const {
    std::optional<QDateTime> earliest;
    if (journal_ == nullptr)
        return earliest;
    for (const auto& schedule : JournalScheduleStore(journal_).schedules()) {
        if (!schedule.enabled)
            continue;
        const QDateTime due = QDateTime::fromString(schedule.nextRunAt, Qt::ISODate);
        if (due.isValid() && (!earliest || due < *earliest))
            earliest = due;
    }
    return earliest;
}

} // namespace faifocode::daemon

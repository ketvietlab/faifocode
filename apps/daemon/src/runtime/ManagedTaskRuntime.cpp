#include "runtime/ManagedTaskRuntime.h"
#include "core/PathLinks.h"
#include "runner/entry/RemoteJobPort.h"
#include "runner/entry/RemoteLiveTasks.h"
#include "runtime/executor/LinuxJobContainment.h"
#include "runtime/executor/NativeJobClient.h"
#include "storage/RemoteJobRows.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QScopedValueRollback>
#include <QSet>
#include <QUuid>
#if !defined(Q_OS_WIN)
#include <unistd.h>
#endif

namespace faifocode::daemon {
namespace {
// QFileInfo::ownerId() is -2 on Windows: job directories are restricted by their access list.
uint effectiveUserId() {
#if defined(Q_OS_WIN)
    return static_cast<uint>(-2);
#else
    return ::geteuid();
#endif
}
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}
bool terminal(const QString& state) {
    return state == "completed" || state == "failed" || state == "cancelled" ||
           state == "timed_out" || state == "interrupted";
}
} // namespace

ManagedTaskRuntime::ManagedTaskRuntime(BackgroundTaskLedger ledger, QString directory,
                                       QString executor, QObject* parent)
    : QObject(parent), ledger_(std::move(ledger)), directory_(std::move(directory)),
      executor_(std::move(executor)) {
    timer_.setInterval(250);
    connect(&timer_, &QTimer::timeout, this, [this] { pump(); });
    maintenance_.setInterval(60 * 60 * 1000);
    connect(&maintenance_, &QTimer::timeout, this, [this] { maintain(); });
}

void ManagedTaskRuntime::setCallbacks(Changed changed, Permission permission, ChildStart childStart,
                                      ChildStop childStop) {
    changed_ = std::move(changed);
    permission_ = std::move(permission);
    childStart_ = std::move(childStart);
    childStop_ = std::move(childStop);
}

ManagedTaskRuntime::~ManagedTaskRuntime() {
    shutdownGitHub();
    setRemoteJobs(nullptr);
}

void ManagedTaskRuntime::setRemoteJobs(runner::entry::RemoteJobPort* port) {
    if (remoteJobs_)
        remoteJobs_->setPorts({});
    remoteJobs_ = port;
    if (!remoteJobs_)
        return;
    const auto failReserved = [this](const QString& id, const QString& code) {
        const auto live = live_.value(id);
        if (!live || terminal(live->record.value("state").toString()))
            return;
        BackgroundTaskChange failed;
        failed.state = "failed";
        failed.reason = "spawn_failed";
        failed.errorCode = code;
        failed.neverLaunched = true;
        apply(id, failed);
    };
    // The remote record changed the task: read it again and publish it.
    const auto remoteChanged = [this](const QString& id) {
        const auto task = ledger_.runtimeTask(id);
        if (task.contains("error_code"))
            return;
        if (const auto live = live_.value(id)) {
            live->record = task;
            if (terminal(task.value("state").toString())) {
                live_.remove(id);
                if (live_.isEmpty())
                    timer_.stop();
            }
        }
        if (changed_)
            changed_(task);
    };
    const auto launchCheck = [this](const QString& id) {
        return launchCheck_ ? launchCheck_(ledger_.runtimeTask(id)) : QString();
    };
    remoteJobs_->setPorts({failReserved, remoteChanged, launchCheck});
    runner::entry::readStartedAgain(live_, ledger_.database(), remoteChanged);
}

bool ManagedTaskRuntime::initialize(QString* error) {
    const QFileInfo existing(directory_);
    if (existing.exists() && (existing.isSymLink() || existing.canonicalFilePath() != directory_ ||
                              existing.ownerId() != effectiveUserId())) {
        if (error)
            *error = "The existing background directory has an unexpected path or owner.";
        return false;
    }
    if (!QDir().mkpath(directory_) ||
        !QFile::setPermissions(directory_,
                               QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
        if (error)
            *error = "Unable to create the private background execution directory.";
        return false;
    }
    const QFileInfo root(directory_);
    if (root.isSymLink() || root.canonicalFilePath() != directory_ ||
        root.ownerId() != effectiveUserId()) {
        if (error)
            *error = "The background execution directory must be canonical and owner-controlled.";
        return false;
    }
    const auto recovered = ledger_.nonterminal();
    if (!recovered.value("ok").toBool()) {
        if (error)
            *error = recovered.value("error_message").toString();
        return false;
    }
    for (const auto value : recovered.value("tasks").toArray()) {
        auto live = std::make_shared<LiveTask>();
        live->record = value.toObject();
        const auto id = live->record.value("task_id").toString();
        live_.insert(id, live);
    }
    // Defer callbacks until SessionHost has finished constructing and attached its ports.
    const auto recoveredIds = live_.keys();
    QTimer::singleShot(0, this, [this, recoveredIds] {
        for (const auto& id : recoveredIds) {
            const auto live = live_.value(id);
            if (!live)
                continue;
            if (live->record.value("kind") == "process") {
                reconcileProcess(id);
            } else if (live->record.value("kind") == "github") {
                finishGitHub(id, {.state = "interrupted",
                                  .reason = "daemon_restarted",
                                  .cleanupConfirmed = true,
                                  .neverLaunched = true,
                                  .result = {{"outcome", "interrupted"}}});
            } else if (childStop_) {
                // Stop the linked child through the provider pipeline. Its inference
                // may have started before the crash; never submit its prompt again.
                childStop_(live->record);
            }
        }
        if (!live_.isEmpty())
            timer_.start();
        pump();
        maintain();
        maintenance_.start();
    });
    return true;
}

void ManagedTaskRuntime::maintain() {
    const auto result = ledger_.prune(QDateTime::currentMSecsSinceEpoch());
    if (!result.value("ok").toBool()) {
        qWarning("Unable to prune background task metadata.");
        return;
    }
    const auto cleanup = result.value("output_cleanup").toArray();
    int removed = 0;
    for (const auto& value : cleanup) {
        const auto id = value.toString();
        // Task identities are generated by the registry, never supplied paths.
        if (QUuid(id).isNull())
            continue;
        const auto path = directory_ + '/' + id;
        const QFileInfo file(path);
        if (path_links::isLink(path))
            continue;
        if (!file.exists() ||
            (file.isDir() && file.canonicalFilePath() == path &&
             file.ownerId() == effectiveUserId() && path_links::removeRecursively(path)))
            if (ledger_.outputRemoved(id))
                ++removed;
    }
    // Drain an old backlog in bounded transactions without waiting an hour for
    // each 100 jobs. Yield between batches so provider/IPC work can proceed.
    if (result.value("pruned").toInt() == 100 || (cleanup.size() == 100 && removed > 0))
        QTimer::singleShot(100, this, [this] { maintain(); });
}

void ManagedTaskRuntime::start(const BackgroundTaskIntent& intent, const QJsonObject& execution,
                               Done done) {
    const auto retry = ledger_.retry(intent);
    if (!retry.value("ok").toBool() || !retry.value("task").isNull()) {
        done(retry);
        return;
    }
    // A job that runs on a runner needs no executor or containment on this machine.
    if (intent.runsOn) {
        if (!permission_)
            done(failure("permission_unavailable",
                         "The background permission broker is unavailable."));
        else
            done(accept(intent, execution));
        return;
    }
    if (intent.kind == "process") {
#if !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX) && !defined(Q_OS_WIN)
        done(failure("containment_unavailable", "A verified process executor is required."));
        return;
#endif
#ifdef Q_OS_WIN
        // cmd.exe would run the first line and silently drop the rest.
        const auto shell = execution.value("shell_command").toString();
        if (shell.contains('\n') || shell.contains('\r')) {
            done(failure("invalid_execution",
                         "explicit_shell_command runs with cmd.exe on Windows, which takes one "
                         "line: join commands with && or &, or pass argv."));
            return;
        }
#endif
        if (!QFileInfo(executor_).isExecutable()) {
            done(failure("executor_unavailable",
                         "The managed background executor is not installed."));
            return;
        }
    } else if (intent.kind == "github" && !githubMonitor_.read) {
        done(failure("executor_unavailable", "The GitHub monitor is unavailable."));
        return;
    } else if (intent.kind == "agent" && (!childStart_ || !childStop_)) {
        done(failure("executor_unavailable", "The managed child executor is unavailable."));
        return;
    }
    if (!permission_) {
        done(failure("permission_unavailable", "The background permission broker is unavailable."));
        return;
    }
#ifdef Q_OS_LINUX
    if (intent.kind == "process") {
        executor::linuxContainmentAvailableAsync(
            executor_, this,
            [this, intent, execution, done = std::move(done)](bool available, QString error) {
                if (!available)
                    done(failure("containment_unavailable", error));
                else
                    done(accept(intent, execution));
            });
        return;
    }
#endif
    done(accept(intent, execution));
}

QJsonObject ManagedTaskRuntime::accept(const BackgroundTaskIntent& intent,
                                       const QJsonObject& execution) {
    if (intent.startReplyDeadline && intent.startReplyDeadline->hasExpired())
        return failure("admission_timeout", "Task admission did not finish. Retry the same key.");
    // create() rechecks the current generation, quotas and retry key after
    // asynchronous admission; no workload/permission is launched by the probe.
    auto acceptedIntent = intent;
#ifdef Q_OS_LINUX
    if (intent.kind == "process")
        acceptedIntent.containmentMode = "cgroup_v2";
#endif
    if (intent.runsOn)
        acceptedIntent.containmentMode = "remote"; // nothing of it runs on this machine
    const auto reply = ledger_.create(acceptedIntent);
    if (!reply.value("ok").toBool() || reply.value("reused").toBool())
        return reply;
    const auto id = reply.value("task").toObject().value("task_id").toString();
    auto live = std::make_shared<LiveTask>();
    live->record = reply.value("task").toObject();
    live->execution = execution;
    live_.insert(id, live);
    timer_.start();
    // The durable accepted reply exists before requesting approval or spawning work.
    QTimer::singleShot(0, this, [this, id] {
        const auto live = live_.value(id);
        if (!live || live->record.value("state") != "queued")
            return;
        publish(id);
        permission_(live->record, live->execution);
    });
    return reply;
}

bool ManagedTaskRuntime::apply(const QString& id, const BackgroundTaskChange& change) {
    const auto live = live_.value(id);
    if (!live)
        return false;
    const auto reply = ledger_.change(id, live->record.value("revision").toInteger(), change);
    live->persistenceError = reply.value("error_code").toString();
    if (!reply.value("ok").toBool())
        return false; // Preserve ownership; a failed persistence operation cannot declare cleanup.
    live->record = reply.value("task").toObject();
    publish(id);
    if (terminal(live->record.value("state").toString())) {
        live->execution = {};
        if (live->executor) {
            live->executor->acknowledge();
            live->executor->deleteLater();
        }
        live_.remove(id);
        if (live_.isEmpty())
            timer_.stop();
    }
    return true;
}

void ManagedTaskRuntime::publish(const QString& id) {
    const auto live = live_.value(id);
    if (live && changed_)
        changed_(live->record);
}

void ManagedTaskRuntime::permissionResolved(const QString& id, bool granted) {
    const auto live = live_.value(id);
    if (!live || live->record.value("state") != "queued")
        return;
    BackgroundTaskChange change;
    if (granted &&
        remote_job_rows::phaseOf(ledger_.database(), id) == remote_job_rows::Phase::Reserved) {
        change.state = "queued";
        change.permissionApproved = true;
        if (remoteJobs_ && apply(id, change))
            remoteJobs_->submit(id, live->execution);
        else if (!remoteJobs_) {
            change = {};
            change.state = "failed";
            change.reason = "spawn_failed";
            change.errorCode = "runner_unavailable";
            change.neverLaunched = true;
            apply(id, change);
        }
        return;
    }
    if (granted) {
        change.state = "queued";
        change.permissionApproved = true;
    } else {
        change.state = "failed";
        change.reason = "permission_denied";
        change.neverLaunched = true;
    }
    if (apply(id, change))
        pump();
}

void ManagedTaskRuntime::pump() {
    if (pumping_)
        return;
    QScopedValueRollback guard(pumping_, true);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (const auto& id : live_.keys()) {
        auto live = live_.value(id);
        if (live && !live->pendingExecutorEvent.isEmpty()) {
            const auto pending = live->pendingExecutorEvent;
            observeProcess(id, pending);
            live = live_.value(id);
        }
        if (!live)
            continue;
        const qint64 createdAt = live->record.value("created_at").toInteger();
        const qint64 timeoutMs = live->record.value("timeout_ms").toInteger();
        if (live->github &&
            (live->github->terminalResult || live->record.value("state") == "stopping")) {
            pumpGitHub(id, now);
            continue;
        }
        if (now >= createdAt + timeoutMs) {
            stopTask(id, "timed_out");
            continue;
        }
        if (live->github)
            pumpGitHub(id, now);
        // An approved job still queued well before its timeout: tell its owner once, and why,
        // instead of leaving it to guess (ADR 0127 §7a).
        // Nobody waits for a worktree setup, so its owner is not woken about its place either.
        if (!live->queuedNoticed && live->record.value("state") == "queued" &&
            !live->record.value("execution").toObject().contains("worktree_setup") &&
            live->record.value("permission_approved").toBool() &&
            now >= createdAt + BackgroundTaskLedger::queuedNoticeAfterMs(timeoutMs))
            live->queuedNoticed = ledger_.noticeQueued(id, now).value("queued").toBool();
    }
    // Bounds the work of one pump; claims that remain eligible start on the next one.
    for (int admitted = 0; admitted < 16; ++admitted) {
        const auto reply = ledger_.claimNext();
        const auto record = reply.value("task").toObject();
        if (!reply.value("ok").toBool() || record.isEmpty())
            break;
        const auto id = record.value("task_id").toString();
        const auto live = live_.value(id);
        if (!live)
            break; // A recovered or external record must be reconciled before execution.
        live->record = record;
        publish(id);
        if (record.value("kind") == "process")
            startProcess(id);
        else if (record.value("kind") == "github")
            startGitHub(id);
        else if (childStart_ && !reply.value("resume").toBool())
            childStart_(record, live->execution);
    }
}

QJsonObject ManagedTaskRuntime::stop(const QString& id, const BackgroundTaskOwner& owner,
                                     bool localAdministration) {
    const auto authorized = ledger_.get(id, owner, localAdministration);
    if (!authorized.value("ok").toBool())
        return authorized;
    const auto state = authorized.value("task").toObject().value("state").toString();
    if (terminal(state) || state == "stopping")
        return authorized;
    stopTask(id, "cancelled");
    return ledger_.get(id, owner, localAdministration);
}

void ManagedTaskRuntime::stopTask(const QString& id, const QString& reason) {
    const auto live = live_.value(id);
    if (!live || live->record.value("state") == "stopping")
        return;
    if (remote_job_rows::phaseOf(ledger_.database(), id) == remote_job_rows::Phase::Started) {
        if (reason != "timed_out" && remoteJobs_) // the runner keeps the job's time
            (void)remoteJobs_->stop(id);
        return;
    }
    BackgroundTaskChange change;
    change.state = "stopping";
    change.terminalTarget = reason;
    change.reason = reason;
    if (!apply(id, change))
        return;
    if (live->record.value("kind") == "github") {
        if (live->github)
            live->github->cancelled->store(true);
        if (live->github && live->github->reading)
            return;
        finishStoppedGitHub(id, reason);
        return;
    }
    live->execution = {};
    if (live->executor) {
        live->executor->stop(reason);
    } else if (live->record.value("kind") == "agent" &&
               !live->record.value("execution_identity").toObject().isEmpty()) {
        if (childStop_)
            childStop_(live->record);
    } else {
        change = {};
        change.state = reason;
        change.reason = reason;
        change.cleanupConfirmed = true;
        change.neverLaunched = true;
        apply(id, change);
    }
}

void ManagedTaskRuntime::cancelOwner(const BackgroundTaskOwner& owner, const QString& reason) {
    QString error;
    ledger_.holdOwner(owner, reason, &error);
    QSet<QString> descendants;
    for (const auto& id : live_.keys()) {
        const auto record = live_.value(id)->record;
        if ((record.value("owner_session_id") == owner.sessionId &&
             record.value("owner_generation").toInteger() == owner.generation) ||
            (record.value("root_owner_session_id") == owner.sessionId &&
             record.value("root_owner_generation").toInteger() == owner.generation))
            descendants.insert(id);
    }
    // Intermediate managed children share a root quota but still have their own
    // ownership subtrees. Closing one must reclaim nested children too.
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& id : live_.keys()) {
            if (!descendants.contains(id) &&
                descendants.contains(live_.value(id)->record.value("parent_task_id").toString())) {
                descendants.insert(id);
                changed = true;
            }
        }
    }
    for (const auto& id : descendants)
        stopTask(id, "cancelled");
}

void ManagedTaskRuntime::childChanged(const QString& id, const BackgroundTaskChange& change) {
    apply(id, change);
    pump();
}

QJsonObject ManagedTaskRuntime::reserveChild(const QString& id) {
    const auto live = live_.value(id);
    if (!live)
        return failure("task_not_found", "The managed child intent is no longer active.");
    const auto reply = ledger_.reserveChild(id, live->record.value("revision").toInteger());
    if (reply.value("ok").toBool()) {
        live->record = reply.value("task").toObject();
        publish(id);
    }
    return reply;
}

QJsonObject ManagedTaskRuntime::parkChild(const QString& id) {
    const auto live = live_.value(id);
    if (!live)
        return failure("task_not_found", "The managed child is no longer active.");
    if (live->record.value("parked").toBool())
        return {{"ok", true}, {"task", live->record}};
    const auto reply = ledger_.park(id, live->record.value("revision").toInteger(), true);
    if (reply.value("ok").toBool()) {
        live->record = reply.value("task").toObject();
        publish(id);
    }
    return reply;
}

QJsonObject ManagedTaskRuntime::resumeChild(const QString& id) {
    const auto live = live_.value(id);
    if (!live)
        return failure("task_not_found", "The managed child is no longer active.");
    if (!live->record.value("parked").toBool())
        return {{"ok", true}, {"task", live->record}};
    const auto reply = ledger_.readyToResume(id, live->record.value("revision").toInteger());
    if (reply.value("ok").toBool()) {
        live->record = reply.value("task").toObject();
        pump();
    }
    return reply;
}
} // namespace faifocode::daemon

// ADR 2026-12-22 (worktree setup on demand): a setup as a managed job. It is queued by the user or
// for a team's task, and checked when its turn comes: the approval must still be stored, and a
// team's setup needs the member's own permission once its worktree changed.
#include "runner/entry/RemoteJobPort.h"
#include "runner/entry/RunsOnRequest.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <QUuid>

namespace faifocode::daemon {
namespace {
// Setups wait for each other on this machine. Waiting takes nothing from a setup's own time,
// which its configuration limits, but a job nobody lets start does not stay for ever.
constexpr qint64 longestWaitMs = 24LL * 60 * 60 * 1000;

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

bool terminal(const QJsonObject& task) { return task.value("ended_at").isDouble(); }

QJsonObject setupOf(const QJsonObject& task) {
    return task.value("execution").toObject().value("worktree_setup").toObject();
}

BackgroundTaskOwner ownerOf(const QJsonObject& task) {
    return {
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
}

QString titleOf(const setup::SetupPlan& plan) {
    const auto folder = QFileInfo(plan.worktree.root).fileName();
    const auto title = plan.config.setup.isEmpty()
                           ? (!plan.test   ? QStringLiteral("Build %1")
                              : plan.build ? QStringLiteral("Build and test %1")
                                           : QStringLiteral("Test %1"))
                       : plan.build && plan.test ? QStringLiteral("Set up, build and test %1")
                       : plan.build              ? QStringLiteral("Set up and build %1")
                       : plan.test               ? QStringLiteral("Set up and test %1")
                                                 : QStringLiteral("Set up %1");
    return title.arg(folder).left(200);
}
} // namespace

void ManagedTaskBridge::queueSetup(const setup::SetupPlan& plan, const SetupRun& run, Done done) {
    // A setup runs commands, asked for or automatic; an update in progress would cut them off.
    if (host_->heldForUpdate()) {
        done(SessionHost::heldForUpdateError());
        return;
    }
    const auto session = host_->sessions_.constFind(run.owner.sessionId);
    if (session == host_->sessions_.cend() || session->stored.generation != run.owner.generation) {
        done(failure("stale_owner", "The task owner generation changed."));
        return;
    }
    const auto& stored = session->stored;
    const auto digest = plan.approval.digest();
    const auto tag = QString::fromLatin1(
        QCryptographicHash::hash((run.key + u'\n' + digest).toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(12));
    const qint64 runMs = qint64(plan.config.timeoutMinutes) * 60 * 1000;
    QJsonObject spec{{"client_request_id", run.key},
                     {"kind", "process"},
                     {"title", titleOf(plan)},
                     // A Runner keeps the job's time itself.
                     {"timeout_ms", plan.remote() ? runMs : longestWaitMs + runMs},
                     // A person sees the state of what they started; a team's member is told only
                     // of a failure.
                     {"on_completion", run.automatic ? "resume_on_failure" : "notify"},
                     {"execution_spec",
                      QJsonObject{{"explicit_shell_command",
                                   setup::driverScript(plan, {.tag = tag, .fresh = run.fresh})},
                                  {"cwd", plan.worktree.root},
                                  {"env_delta", QJsonObject{}}}}};
    if (plan.labels)
        spec.insert("runs_on", QJsonArray::fromStringList(*plan.labels));
    const auto root = plan.worktree.root;
    ManagedTaskContext context{run.owner,
                               root,
                               stored.adapter,
                               stored.model,
                               stored.effort,
                               [root](const QString& candidate) { return candidate == root; },
                               {}};
    context.executionPolicy = stored.executionPolicy;
    auto admitted = validateManagedTask(runner::entry::normalizedRequest(spec), context);
    if (!admitted.error.isEmpty()) {
        done(failure(admitted.errorCode, admitted.error));
        return;
    }
    if (admitted.intent.runsOn) {
        const auto refused =
            remoteJobs_ ? remoteJobs_->admit(admitted.intent, admitted.execution)
                        : failure("runner_unavailable", "No runner is available to this machine.");
        if (!refused.isEmpty()) {
            done(refused);
            return;
        }
    }
    QStringList commands;
    for (const auto& step : plan.steps)
        commands.append(step.run);
    // Only this function writes it: a job that carries it runs what a stored approval names.
    admitted.intent.executionMetadata.insert(
        "worktree_setup",
        QJsonObject{{"worktree", root},
                    {"git_directory", plan.worktree.gitDirectory},
                    {"identity", plan.worktree.identity},
                    {"base_ref", plan.base->ref},
                    {"base_commit", plan.base->commit},
                    {"runs_on", plan.labels ? QJsonValue(QJsonArray::fromStringList(*plan.labels))
                                            : QJsonValue()},
                    {"build", plan.build},
                    {"test", plan.test},
                    {"automatic", run.automatic},
                    {"commands", commands.join(u'\n').left(4096)}, // for a question about it
                    {"run_timeout_ms", runMs},
                    {"digest", digest},
                    {"tag", tag}});
    const QPointer<ManagedTaskBridge> guard(this);
    runtime_->start(admitted.intent, admitted.execution,
                    [guard, root, done = std::move(done)](const QJsonObject& reply) {
                        if (!reply.value("ok").toBool() || !guard) {
                            done(reply);
                            return;
                        }
                        done({{"ok", true},
                              {"reused", reply.value("reused").toBool()},
                              {"job", guard->setupJob(root)}});
                    });
}

// Asked when a job leaves the queue, for this machine or for a Runner; empty when it may start,
// and for every job that is no setup.
QString ManagedTaskBridge::setupLaunchProblem(const QJsonObject& task) const {
    const auto recorded = setupOf(task);
    if (recorded.isEmpty())
        return {};
    if (!approvals_.holds(recorded.value("digest").toString()))
        return QStringLiteral("approval_withdrawn");
    if (setup::worktreeIdentity(recorded.value("git_directory").toString()) !=
        recorded.value("identity").toString())
        return QStringLiteral("worktree_replaced");
    if (recorded.value("automatic").toBool())
        return {}; // admitSetup decides
    const auto owner = host_->sessions_.constFind(task.value("owner_session_id").toString());
    const bool mayRun =
        owner != host_->sessions_.cend() &&
        (owner->stored.executionPolicy == "ask" || owner->stored.executionPolicy == "full");
    return mayRun ? QString() : QStringLiteral("permission_denied");
}

// The stored approval covers a team's setup in a worktree that still is what its base commit
// holds. Its member may have begun meanwhile: from then on the commands meet that work, and the
// member's own permission decides, as it does for a command the member runs.
bool ManagedTaskBridge::admitSetup(const QJsonObject& task,
                                   ManagedTaskRuntime::LaunchAnswer answer) {
    using Launch = ManagedTaskRuntime::Launch;
    const auto recorded = setupOf(task);
    if (!recorded.value("automatic").toBool())
        return false;
    const auto id = task.value("task_id").toString();
    const auto decide = [this, id, session = task.value("owner_session_id").toString(),
                         answer = std::move(answer)](const bool untouched) {
        const auto owner = host_->sessions_.constFind(session);
        const auto policy =
            owner == host_->sessions_.cend() ? QString() : owner->stored.executionPolicy;
        // It leaves the queue again after a question only when the user allowed it.
        const bool allowed = setupQuestions_.contains(id);
        if (untouched || policy == "full" || (policy == "ask" && allowed)) {
            answer(Launch::Start);
        } else if (policy == "ask") {
            setupQuestions_.insert(id);
            answer(Launch::Ask);
        } else {
            answer(Launch::Refuse);
        }
    };
    const QPointer<ManagedTaskBridge> guard(this);
    // Git reads the whole worktree here, so never on the event loop.
    setupReads_.start([guard, decide, worktree = recorded.value("worktree").toString(),
                       commit = recorded.value("base_commit").toString()] {
        const bool untouched = setup::untouchedSince(worktree, commit);
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, decide, untouched] {
                if (guard)
                    decide(untouched);
            },
            Qt::QueuedConnection);
    });
    return true;
}

void ManagedTaskBridge::keepTeamSetup(const std::shared_ptr<setup::SetupPlan>& plan) {
    if (plan && !plan->worktree.root.isEmpty())
        teamSetups_.insert(plan->worktree.root, plan);
}

// Asked before a task's assignment is sent to its owner. The answer comes once the job is queued,
// or is known not to be, so the member is told what happens. Reading the plan and asking whether
// this machine can hold a job are done off the event loop; the assignment waits for them in the
// team's outbox, and nothing else does.
void ManagedTaskBridge::startTeamSetup(const QString& sessionId, const QString& worktree,
                                       const QString& baseCommit, TeamSetupSaid done) {
    const auto session = host_->sessions_.constFind(sessionId);
    const auto root = QFileInfo(worktree).canonicalFilePath();
    if (!error_.isEmpty() || root.isEmpty() || session == host_->sessions_.cend() ||
        host_->workspaceWorktreeRemovalPending(root)) {
        done({});
        return;
    }
    // Another assignment of the task got here first, such as one it was handed over from.
    if (const auto starting = teamSetupsStarting_.find(root);
        starting != teamSetupsStarting_.end()) {
        starting->append([this, sessionId, worktree, baseCommit, done = std::move(done)] {
            startTeamSetup(sessionId, worktree, baseCommit, done);
        });
        return;
    }
    const BackgroundTaskOwner owner{sessionId, session->stored.generation, {}};
    const auto brief = QStringLiteral(
        "\n\nSetup: the commands of .faifocode/worktree.yaml, which the user approved, run in this "
        "worktree as a background job of this conversation. Start your work now and do not wait or "
        "poll for it: you are woken with its log only if it fails.");
    if (const auto latest = latestSetup(root);
        !latest.isEmpty() &&
        setupOf(latest).value("identity") ==
            setup::worktreeIdentity(setupOf(latest).value("git_directory").toString())) {
        const bool own = latest.value("owner_session_id") == sessionId &&
                         latest.value("owner_generation").toInteger() == owner.generation;
        // One that a restart ended did not finish: its owner was woken for it, a new one was not.
        const bool finished = terminal(latest) && (own || latest.value("state") != "interrupted");
        if (finished || !setupOf(latest).value("automatic").toBool()) {
            done({}); // it was set up, or a person is at it
            return;
        }
        if (own) {
            done(brief);
            return;
        }
        // Handed over: the job that would wake the previous owner makes way for one of the new.
        if (!terminal(latest))
            (void)runtime_->stop(latest.value("task_id").toString(), ownerOf(latest), true);
    }
    teamSetupsStarting_.insert(root, {});
    const QPointer<ManagedTaskBridge> guard(this);
    const auto queued = [guard, root, brief, done = std::move(done)](const bool ok) {
        if (!guard)
            return;
        const auto waiting = guard->teamSetupsStarting_.take(root);
        done(ok ? brief : QString());
        for (const auto& next : waiting)
            next();
    };
    // What the base commit holds stays the same; whether its folders are there may not.
    if (const auto plan = teamSetups_.value(root);
        plan && (plan->ok() || plan->configState != setup::ConfigFile::State::Found) &&
        plan->worktree.identity == setup::worktreeIdentity(plan->worktree.gitDirectory)) {
        queueTeamSetup(*plan, owner, queued);
        return;
    }
    setupReads_.start([guard, root, baseCommit, owner, queued] {
        auto plan = std::make_shared<setup::SetupPlan>(
            setup::buildPlan({.worktree = root, .baseCommit = baseCommit}));
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, root, plan, owner, queued] {
                if (!guard)
                    return;
                if (!guard->host_->workspaceWorktreeRemovalPending(root))
                    guard->keepTeamSetup(plan);
                guard->queueTeamSetup(*plan, owner, queued);
            },
            Qt::QueuedConnection);
    });
}

// Answers whether the setup was queued. Without an approval it is left out, and the user is told
// once.
void ManagedTaskBridge::queueTeamSetup(const setup::SetupPlan& plan,
                                       const BackgroundTaskOwner& owner,
                                       std::function<void(bool)> done) {
    using State = setup::ConfigFile::State;
    const auto root = plan.worktree.root;
    if (root.isEmpty() || host_->workspaceWorktreeRemovalPending(root) ||
        (plan.base && plan.configState == State::Missing) || plan.errorCode == u"no_setup") {
        done(false);
        return;
    }
    const auto tell = [&](const QString& state, const QString& body) {
        if (approvals_.tellOnce(plan.approval, QDateTime::currentMSecsSinceEpoch()))
            host_->appendAgentNotice(
                owner.sessionId, owner.generation,
                {{"kind", "worktree_setup"}, {"state", state}, {"body", body}});
        done(false);
    };
    const auto source =
        plan.base ? QStringLiteral("%1 (%2)").arg(plan.base->label, plan.base->commit.left(9))
                  : QString();
    if (plan.approval.content.isEmpty()) {
        qWarning("A team task's worktree setup could not be read: %s", qPrintable(plan.error));
        done(false);
        return;
    }
    if (plan.errorCode == u"unsupported_platform") {
        tell("unsupported", QStringLiteral("This worktree was not set up. %1").arg(plan.error));
        return;
    }
    if (!plan.ok()) {
        tell("invalid", QStringLiteral("This worktree was not set up: "
                                       ".faifocode/worktree.yaml from %1 cannot be used. %2")
                            .arg(source, plan.error));
        return;
    }
    if (!approvals_.holds(plan.approval.digest())) {
        tell("not_approved",
             QStringLiteral("This worktree was not set up: .faifocode/worktree.yaml from %1 is not "
                            "approved on this computer. Choose “Set up or test…” in this "
                            "conversation's menu to read and approve it once. FaifoCode then sets "
                            "up every new task's worktree of this repository by itself.")
                 .arg(source));
        return;
    }
    const QPointer<ManagedTaskBridge> guard(this);
    queueSetup(plan,
               {.owner = owner,
                .key = "team-setup-" + QUuid::createUuid().toString(QUuid::WithoutBraces),
                .automatic = true},
               [guard, owner, done = std::move(done)](const QJsonObject& reply) {
                   const bool ok = reply.value("ok").toBool();
                   if (!ok && guard)
                       guard->host_->appendAgentNotice(
                           owner.sessionId, owner.generation,
                           {{"kind", "worktree_setup"},
                            {"state", "not_started"},
                            {"body", QStringLiteral("This worktree was not set up: %1")
                                         .arg(reply.value("error_message").toString())}});
                   done(ok);
               });
}

QJsonObject ManagedTaskBridge::askingSetup(const QString& worktree) const {
    const auto latest = latestSetup(worktree);
    const bool asks = !latest.isEmpty() && !terminal(latest) &&
                      setupQuestions_.contains(latest.value("task_id").toString()) &&
                      !latest.value("permission_approved").toBool();
    return asks ? latest : QJsonObject{};
}

bool ManagedTaskBridge::setupAsks(const QString& sessionId, const QString& worktree) const {
    return askingSetup(worktree).value("owner_session_id") == sessionId;
}

void ManagedTaskBridge::dropSetupQuestion(const QString& worktree) {
    if (const auto asking = askingSetup(worktree); !asking.isEmpty())
        (void)runtime_->stop(asking.value("task_id").toString(), ownerOf(asking), true);
}

void ManagedTaskBridge::endSetup(const QString& worktree, std::function<void()> then) {
    if (const auto starting = teamSetupsStarting_.find(worktree);
        starting != teamSetupsStarting_.end()) {
        starting->append([this, worktree, then = std::move(then)] { endSetup(worktree, then); });
        return;
    }
    teamSetups_.remove(worktree);
    const auto latest = latestSetup(worktree);
    if (latest.isEmpty() || terminal(latest)) {
        then();
        return;
    }
    const auto id = latest.value("task_id").toString();
    if (remoteJobs_ && remoteJobs_->stop(id)) {
        then(); // a Runner works on its own copy
        return;
    }
    setupEnds_.insert(id, std::move(then));
    (void)runtime_->stop(id, ownerOf(latest), true);
    // `setupChanged` goes on once every process of it is gone. One that cannot be confirmed gone
    // does not keep the worktree for ever: Git still refuses a folder it cannot remove.
    constexpr int longestEndMs = 60'000;
    const auto goOn = [this, id] {
        if (const auto next = setupEnds_.take(id))
            next();
    };
    if (ledger_.runtimeTask(id).value("state") != "stopping")
        goOn();
    else
        QTimer::singleShot(longestEndMs, this, goOn);
}

void ManagedTaskBridge::setupChanged(const QJsonObject& task) {
    if (!terminal(task))
        return;
    const auto id = task.value("task_id").toString();
    setupQuestions_.remove(id);
    if (const auto then = setupEnds_.take(id))
        then();
}

// What a member needs to act on a setup that failed, without another request: where it stopped
// and the end of its log. Data for the prompt, like the rest of the record.
QJsonObject ManagedTaskBridge::withSetupLog(QJsonObject record) const {
    const auto id = record.value("task_id").toString();
    const auto task = ledger_.runtimeTask(id);
    const auto recorded = setupOf(task);
    if (recorded.isEmpty() || record.contains("event"))
        return record;
    constexpr qsizetype longestTail = 6000;
    const auto output = runtime_->output(id, ownerOf(task), {}, true, true);
    const auto text = output.value("output").toString();
    record.insert("worktree", recorded.value("worktree"));
    record.insert("commands_from", QString::fromLatin1(setup::configPath));
    record.insert("log_tail", text.right(longestTail));
    return record;
}
} // namespace faifocode::daemon

// ADR 2026-12-22 (worktree setup on demand): preview, start and status of a worktree's setup, and
// the check of the approved facts at the moment a job gets its slot or its Runner.
#include "runner/entry/RemoteJobPort.h"
#include "runner/entry/RunsOnRequest.h"
#include "runtime/ManagedTaskBridge.h"
#include "runtime/SessionHost.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QSqlError>
#include <QSqlQuery>
#include <QSysInfo>

namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

bool terminal(const QJsonObject& task) { return task.value("ended_at").isDouble(); }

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

setup::SetupRequest requestOf(const QJsonObject& recorded) {
    setup::SetupRequest request;
    request.worktree = recorded.value("worktree").toString();
    request.baseRef = recorded.value("base_ref").toString();
    request.build = recorded.value("build").toBool();
    request.test = recorded.value("test").toBool();
    if (recorded.value("runs_on").isArray()) {
        QStringList labels;
        for (const auto value : recorded.value("runs_on").toArray())
            labels.append(value.toString());
        request.labels = labels;
    }
    return request;
}
} // namespace

bool ManagedTaskBridge::isSetupCommand(const QString& type) {
    return type == "session.setup.preview" || type == "session.setup.start" ||
           type == "session.setup.status" || type == "session.setup.stop";
}

// The newest setup job of a worktree, whichever conversation started it. Finished jobs are kept
// for seven days, and only a person opening the setup asks.
QJsonObject ManagedTaskBridge::latestSetup(const QString& worktree) const {
    QSqlQuery query(ledger_.database());
    query.prepare("SELECT task_id FROM managed_jobs WHERE "
                  "json_extract(record,'$.execution.worktree_setup.worktree')=? "
                  "ORDER BY sequence DESC LIMIT 1");
    query.addBindValue(worktree);
    if (!query.exec()) {
        qWarning("The setup jobs could not be read: %s", qPrintable(query.lastError().text()));
        return {};
    }
    if (!query.next())
        return {};
    const auto id = query.value(0).toString();
    query.finish();
    return ledger_.runtimeTask(id);
}

QJsonObject ManagedTaskBridge::setupJob(const QString& worktree) const {
    const auto task = latestSetup(worktree);
    if (task.isEmpty())
        return {};
    const auto recorded = task.value("execution").toObject().value("worktree_setup").toObject();
    const BackgroundTaskOwner owner{
        task.value("owner_session_id").toString(), task.value("owner_generation").toInteger(), {}};
    const auto id = task.value("task_id").toString();
    auto& log = setupLogs_[worktree];
    if (log.taskId != id)
        log = {id, {}, setup::ProgressReader(recorded.value("tag").toString())};
    // Bounded per call; the next status goes on from the cursor.
    for (int page = 0; page < 32; ++page) {
        const auto output = runtime_->output(id, owner, log.cursor, true);
        const auto text = output.value("output").toString();
        if (!output.value("ok").toBool() || text.isEmpty())
            break;
        log.reader.feed(text.toUtf8());
        log.cursor = output.value("next_cursor").toString();
    }
    QJsonObject reply{{"ok", true}, {"task", task}};
    if (remoteJobs_)
        reply = remoteJobs_->withPlacement(reply);
    const auto placed = reply.value("task").toObject();
    return {{"task_id", id},
            {"title", task.value("title")},
            {"state", task.value("state")},
            {"reason", task.value("reason")},
            {"live", !terminal(task)},
            {"owner_session_id", owner.sessionId},
            {"owner_generation", owner.generation},
            {"created_at", task.value("created_at")},
            {"ended_at", task.value("ended_at")},
            {"placement", placed.value("placement")},
            {"runner", placed.value("runner")},
            {"digest", recorded.value("digest")},
            {"base_ref", recorded.value("base_ref")},
            {"runs_on", recorded.value("runs_on")},
            {"build", recorded.value("build")},
            {"test", recorded.value("test")},
            {"identity", recorded.value("identity")},
            {"progress", setup::progressJson(log.reader.progress())}};
}

void ManagedTaskBridge::setupCommand(const QJsonObject& request, Done done) {
    if (!error_.isEmpty()) {
        done(failure("registry_unavailable", error_));
        return;
    }
    SessionHost::Session* session = nullptr;
    if (const auto refused = host_->checkedSession(request, &session); !refused.isEmpty()) {
        done(refused);
        return;
    }
    const auto type = request.value("message_type").toString();
    const auto payload = request.value("payload").toObject();
    // Trying a job again is about that job's worktree, which the conversation may have left.
    const auto earlier = payload.value("setup_task_id").toString();
    QJsonObject recorded;
    const bool ofConversation = !payload.contains("setup_task_id");
    if (!ofConversation) {
        const auto task = ledger_.runtimeTask(earlier);
        recorded = task.value("execution").toObject().value("worktree_setup").toObject();
        if (recorded.isEmpty() || task.value("owner_session_id") != session->stored.id) {
            done(failure("task_not_found", "This conversation has no such setup."));
            return;
        }
    }
    const auto revision = payload.value("expected_context_revision");
    if (ofConversation && !revision.isUndefined() &&
        revision.toInteger(-1) != session->stored.contextRevision) {
        done(failure("stale_context", "The conversation moved to another worktree."));
        return;
    }
    const auto worktree = QFileInfo(ofConversation ? session->stored.worktreePath
                                                   : recorded.value("worktree").toString())
                              .canonicalFilePath();
    if (worktree.isEmpty()) {
        done(failure("invalid_worktree",
                     ofConversation ? "This conversation's worktree is not on this machine."
                                    : "The worktree of this setup is no longer on this machine."));
        return;
    }
    if (type == "session.setup.status") {
        done({{"ok", true},
              {"worktree_path", worktree},
              {"context_revision", session->stored.contextRevision},
              {"job", setupJob(worktree)}});
        return;
    }
    if (type == "session.setup.stop") {
        // Any conversation of the worktree may stop its setup, as its own job.
        const auto task = latestSetup(worktree);
        const auto id = payload.value("task_id").toString();
        if (task.isEmpty() || task.value("task_id") != id) {
            done(failure("task_not_found", "That setup is not this worktree's newest one."));
            return;
        }
        const BackgroundTaskOwner owner{task.value("owner_session_id").toString(),
                                        task.value("owner_generation").toInteger(),
                                        {}};
        if (const auto code = remoteJobs_ ? remoteJobs_->stop(id) : std::nullopt; code) {
            if (!code->isEmpty()) {
                done(failure(*code, "The Runner's job cannot be stopped now."));
                return;
            }
        } else if (const auto stopped = runtime_->stop(id, owner, true);
                   !stopped.value("ok").toBool()) {
            done(stopped);
            return;
        }
        done({{"ok", true}, {"job", setupJob(worktree)}});
        return;
    }
    if (setupReadsPending_ >= 16) {
        done(failure("setup_busy", "Other worktrees are being read. Try again."));
        return;
    }
    setup::SetupRequest wanted;
    wanted.worktree = worktree;
    wanted.baseRef = payload.value("base_ref").toString();
    wanted.build = payload.value("build").toBool();
    wanted.test = payload.value("test").toBool();
    if (payload.contains("runs_on") && !payload.value("runs_on").isNull()) {
        const auto labels =
            runner::entry::readRunsOn({{"kind", "process"}, {"runs_on", payload.value("runs_on")}});
        if (!labels.ok()) {
            done(failure(labels.errorCode, labels.error));
            return;
        }
        wanted.labels = labels.runsOn;
    }
    const BackgroundTaskOwner owner{session->stored.id, session->stored.generation, {}};
    const auto context = session->stored.contextRevision;
    const QPointer<ManagedTaskBridge> guard(this);
    ++setupReadsPending_;
    // Git and file reads stay off the event loop; the answer is checked against the session again.
    setupReads_.start([guard, wanted, owner, context, type, payload, ofConversation,
                       identity = recorded.value("identity").toString(), done = std::move(done)] {
        auto plan = std::make_shared<setup::SetupPlan>(setup::buildPlan(wanted));
        const auto state = setup::localState(*plan);
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, plan, state, owner, context, type, payload, ofConversation, identity, done] {
                if (!guard)
                    return;
                --guard->setupReadsPending_;
                const auto current = guard->host_->sessions_.constFind(owner.sessionId);
                if (current == guard->host_->sessions_.cend() ||
                    current->stored.generation != owner.generation ||
                    (ofConversation && current->stored.contextRevision != context)) {
                    done(failure("stale_context", "The conversation moved to another worktree."));
                    return;
                }
                if (!ofConversation && plan->worktree.identity != identity) {
                    done(failure("invalid_worktree",
                                 "The worktree of this setup is no longer on this machine."));
                    return;
                }
                if (type == "session.setup.start") {
                    guard->startSetup(*plan, state, owner, payload, done);
                    return;
                }
                done(guard->setupPreview(*plan, state, current->stored.executionPolicy, context));
            },
            Qt::QueuedConnection);
    });
}

QJsonObject ManagedTaskBridge::setupPreview(const setup::SetupPlan& plan,
                                            const setup::SetupState& state, const QString& policy,
                                            qint64 contextRevision) const {
    auto reply = setup::planJson(plan);
    reply.insert("ok", true);
    reply.insert("context_revision", contextRevision);
    reply.insert("machine", QSysInfo::machineHostName());
    // Setup steps that finished on this machine and still count; a Runner says it in its log.
    if (plan.ok() && !plan.remote())
        reply.insert("finished",
                     QJsonObject{{"completed", state.completed}, {"total", state.total}});
    const auto job = setupJob(plan.worktree.root);
    if (!job.isEmpty() && job.value("identity") == plan.worktree.identity)
        reply.insert("job", job);
    if (policy != "ask" && policy != "full")
        reply.insert("refusal", "This conversation is read-only. Change its permission to run "
                                "commands in this worktree.");
    return reply;
}

void ManagedTaskBridge::startSetup(const setup::SetupPlan& plan, const setup::SetupState& state,
                                   const BackgroundTaskOwner& owner, const QJsonObject& payload,
                                   Done done) {
    const auto& stored = host_->sessions_.constFind(owner.sessionId)->stored;
    const auto policy = stored.executionPolicy;
    if (policy != "ask" && policy != "full") {
        done(failure("permission_denied", "This conversation is read-only."));
        return;
    }
    const auto previewed = [&](QJsonObject refused) {
        refused.insert("preview", setupPreview(plan, state, policy, stored.contextRevision));
        return refused;
    };
    if (!plan.ok()) {
        done(previewed(failure(plan.errorCode, plan.error)));
        return;
    }
    const auto key = payload.value("client_request_id").toString();
    if (key.isEmpty() || payload.value("digest").toString().isEmpty()) {
        done(failure("invalid_request", "A setup needs a request key and the approved digest."));
        return;
    }
    // The digest is the approval: anything that changed since it was shown needs another one.
    if (payload.value("digest").toString() != plan.digest) {
        done(previewed(failure("approval_changed", "The setup changed since you approved it.")));
        return;
    }
    if (host_->workspaceWorktreeRemovalPending(plan.worktree.root)) {
        done(failure("repository_busy", "This worktree is being removed."));
        return;
    }
    if (const auto latest = latestSetup(plan.worktree.root);
        !latest.isEmpty() && !terminal(latest) && latest.value("client_request_id") != key) {
        auto refused = failure("setup_running", "This worktree's setup is already running.");
        refused.insert("job", setupJob(plan.worktree.root));
        done(refused);
        return;
    }
    const bool fresh = payload.value("fresh").toBool();
    const auto tag = QString::fromLatin1(
        QCryptographicHash::hash((key + u'\n' + plan.digest).toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(12));
    QJsonObject spec{{"client_request_id", key},
                     {"kind", "process"},
                     {"title", titleOf(plan)},
                     {"timeout_ms", qint64(plan.config.timeoutMinutes) * 60 * 1000},
                     // A person asked for this and sees its state; the agent's turn is not resumed.
                     {"on_completion", "notify"},
                     {"execution_spec", QJsonObject{{"explicit_shell_command",
                                                     setup::driverScript(plan, {tag, fresh})},
                                                    {"cwd", plan.worktree.root},
                                                    {"env_delta", QJsonObject{}}}}};
    if (plan.labels)
        spec.insert("runs_on", QJsonArray::fromStringList(*plan.labels));
    const auto root = plan.worktree.root;
    ManagedTaskContext context{owner,
                               root,
                               stored.adapter,
                               stored.model,
                               stored.effort,
                               [root](const QString& candidate) { return candidate == root; },
                               {}};
    context.executionPolicy = policy;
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
    // Only this path writes it: a job that carries it was approved by its digest.
    admitted.intent.executionMetadata.insert(
        "worktree_setup",
        QJsonObject{{"worktree", root},
                    {"identity", plan.worktree.identity},
                    {"base_ref", plan.base->ref},
                    {"base_commit", plan.base->commit},
                    {"runs_on", plan.labels ? QJsonValue(QJsonArray::fromStringList(*plan.labels))
                                            : QJsonValue()},
                    {"build", plan.build},
                    {"test", plan.test},
                    {"digest", plan.digest},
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

// A setup can wait long for its slot or its Runner. What it was approved for is read again just
// before it leaves the queue; empty when nothing changed, and for every other job.
QString ManagedTaskBridge::setupLaunchProblem(const QJsonObject& task) const {
    const auto recorded = task.value("execution").toObject().value("worktree_setup").toObject();
    if (recorded.isEmpty())
        return {};
    const auto owner = host_->sessions_.constFind(task.value("owner_session_id").toString());
    if (owner == host_->sessions_.cend() ||
        (owner->stored.executionPolicy != "ask" && owner->stored.executionPolicy != "full"))
        return QStringLiteral("permission_denied");
    const auto plan = setup::buildPlan(requestOf(recorded));
    if (!plan.ok() || plan.digest != recorded.value("digest").toString())
        return QStringLiteral("setup_changed");
    return {};
}
} // namespace faifocode::daemon

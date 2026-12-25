#include "runtime/ManagedTaskBridge.h"
#include "RetiredProviders.h"
#include "core/PathLinks.h"
#include "providers/ProviderAdapter.h"
#include "runner/entry/RemoteJobPort.h"
#include "runner/entry/RunsOnRequest.h"
#include "runtime/ApprovalQuestion.h"
#include "runtime/ManagedTaskSpec.h"
#include "runtime/SessionHost.h"
#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <utility>

namespace faifocode::daemon {
namespace {
QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QJsonObject startReply(QJsonObject reply, bool grace) {
    if (!reply.value("ok").toBool())
        return reply;
    reply.insert("accepted", true);
    if (!grace)
        return reply;
    const auto task = reply.value("task").toObject();
    const bool inlined =
        task.value("completion").toObject().value("reason") == "inline_start_reply";
    reply.insert("delivery", inlined ? "inline" : "background");
    if (inlined)
        reply.insert("output_reference", task.value("task_id"));
    return reply;
}
// Why a task with runs_on cannot be created now; empty when it can, and for a local task.
QJsonObject remoteRefusal(runner::entry::RemoteJobPort* port, const BackgroundTaskIntent& intent,
                          const QJsonObject& execution) {
    if (!intent.runsOn)
        return {};
    if (!port)
        return failure("runner_unavailable", "No runner is available to this machine.");
    return port->admit(intent, execution);
}
} // namespace

ManagedTaskBridge::ManagedTaskBridge(SessionHost* host)
    : QObject(host), host_(host), ledger_(host->journal_->backgroundTasks()),
      approvals_(ledger_.database()) {
    setupReads_.setMaxThreadCount(2);
    connect(host_, &SessionHost::eventReady, this, [this](const QJsonObject& event) {
        recordChildEvent(event);
        const auto type = event.value("event_type").toString();
        if (type == "user.message" || type == "turn.completed" || type == "runtime.error" ||
            type == "approval.resolved" || type == "question.answered" || type == "session.deleted")
            ensurePolling();
    });
    connect(host_, &SessionHost::teamEvent, this, [this] { ensurePolling(); });
}

ManagedTaskBridge::~ManagedTaskBridge() {
    setupReads_.waitForDone(); // its Git reads are bounded
    for (auto it = startReplies_.cbegin(); it != startReplies_.cend(); ++it)
        ledger_.releaseStartReply(it.key());
}

void ManagedTaskBridge::ensurePolling() {
    // Event bursts must not push back an already scheduled delivery poll.
    if (!timer_.isActive())
        timer_.start();
}

void ManagedTaskBridge::setRemoteJobs(runner::entry::RemoteJobPort* port) {
    remoteJobs_ = port;
    if (runtime_)
        runtime_->setRemoteJobs(port);
}

bool ManagedTaskBridge::initialize(QString* error) {
    if (!host_->journal_->isOpen()) {
        error_ = "The background registry's journal is unavailable.";
        *error = error_;
        return false;
    }
    auto directory = QFileInfo(host_->journal_->databasePath()).absoluteDir().canonicalPath();
    if (host_->journal_->databasePath() == ":memory:") {
        memoryDirectory_ = std::make_unique<QTemporaryDir>();
        directory = QFileInfo(memoryDirectory_->path()).canonicalFilePath();
    }
#ifdef Q_OS_WIN
    const QString executorName = QStringLiteral("/faifocode_job_executor.exe");
#else
    const QString executorName = QStringLiteral("/faifocode_job_executor");
#endif
    runtime_ = std::make_unique<ManagedTaskRuntime>(
        ledger_, directory + "/background-jobs",
        QCoreApplication::applicationDirPath() + executorName, this);
    runtime_->setCallbacks([this](const QJsonObject& task) { changed(task); },
                           [this](const QJsonObject& task, const QJsonObject& execution) {
                               requestPermission(task, execution);
                           },
                           [this](const QJsonObject& task, const QJsonObject& execution) {
                               createChild(task, execution);
                           },
                           [this](const QJsonObject& task) { stopChild(task); });
    if (!approvals_.initialize(&error_)) {
        *error = error_;
        return false;
    }
    runtime_->setLaunchCheck([this](const QJsonObject& task) { return setupLaunchProblem(task); });
    runtime_->setLaunchGate(
        [this](const QJsonObject& task, ManagedTaskRuntime::LaunchAnswer answer) {
            const auto admit = [this, task, answer] { return admitSetup(task, answer); };
            // The job keeps its slot while the team's Git brings its checkout up to date.
            const auto directory = task.value("execution").toObject().value("cwd").toString();
            if (host_->waitForCheckoutMove(directory, [admit, answer] {
                    if (!admit())
                        answer(ManagedTaskRuntime::Launch::Start);
                }))
                return true;
            return admit();
        });
    auto* streams = host_->githubStreams();
    runtime_->setGitHubMonitor(
        {.read =
             [](const QJsonObject& execution, const std::atomic_bool* cancelled) {
                 return team_pull_requests::readJob(execution, {}, cancelled);
             },
         .watch =
             [streams](const QString& id, const QJsonObject& execution,
                       std::function<void()> wake) {
                 streams->watchJob(id, team_pull_requests::jobPullRequest(execution),
                                   std::move(wake));
             },
         .unwatch = [streams](const QString& id) { streams->unwatchJob(id); }});
    if (!runtime_->initialize(&error_)) {
        *error = error_;
        return false;
    }
    timer_.setInterval(500);
    const auto recoveredWakes = ledger_.recoverDispatchingWakes();
    if (!recoveredWakes.value("ok").toBool()) {
        error_ = recoveredWakes.value("error_message").toString();
        *error = error_;
        return false;
    }
    connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
    timer_.start();
    // Children that ended before this version kept their conversations in every list.
    if (const int archived = archiveEndedCleanupChildren())
        qInfo("managed tasks: archived %d verified cleanup conversations", archived);
    return true;
}

void ManagedTaskBridge::command(const QJsonObject& request, const QString& clientId, Done done,
                                bool agentCaller, std::optional<AgentMutationGrant> origin) {
    const auto type = request.value("message_type").toString();
    if (!error_.isEmpty()) {
        done(failure("registry_unavailable", error_));
        return;
    }
    SessionHost::Session* session = nullptr;
    const auto error = host_->checkedSession(request, &session);
    // Existing local administration can inspect retained generations, including
    // cleanup incidents whose conversation has been deleted. Never grant this to
    // an agent credential or the remote control transport.
    const bool localAdministration = !agentCaller && clientId != "cloud-control-v2";
    if (!error.isEmpty() &&
        (!localAdministration || type == "session.task.start" || type == "session.task.continue" ||
         request.value("session_id").toString().isEmpty() ||
         request.value("session_generation").toInteger() <= 0)) {
        done(error);
        return;
    }
    if (!error.isEmpty())
        session = nullptr;
    const BackgroundTaskOwner owner =
        session ? BackgroundTaskOwner{session->stored.id, session->stored.generation,
                                      session->stored.turnId}
                : BackgroundTaskOwner{request.value("session_id").toString(),
                                      request.value("session_generation").toInteger(),
                                      {}};
    const auto payload = request.value("payload").toObject();
    if (agentCaller && (type == "session.task.start" || type == "session.task.continue" ||
                        type == "session.task.stop")) {
        const auto authenticated =
            session && origin ? session->mutationOrigin.authorize(origin->credential,
                                                                  owner.sessionId, owner.generation)
                              : std::nullopt;
        if (!authenticated || session->stored.state != "running" || session->startingTurn ||
            session->stopRequested || session->interruptPending ||
            authenticated->turn != session->stored.currentTurnSequence) {
            done(failure("stale_origin", "The invocation mutation origin expired."));
            return;
        }
        origin->snapshot = *authenticated;
    }
    if (type == "session.task.start" || type == "session.task.continue") {
        start(request, owner, std::move(done), std::move(origin));
        return;
    }
    if (type == "session.task.list") {
        const auto listed = ledger_.list(owner, payload.value("cursor").toString(),
                                         payload.value("limit").toInt(50), localAdministration);
        done(remoteJobs_ ? remoteJobs_->withPlacement(listed) : listed);
        return;
    }
    const auto id = payload.value("task_id").toString();
    const auto authorized = ledger_.get(id, owner, localAdministration);
    if (!authorized.value("ok").toBool()) {
        // Legacy snapshots remain a drain-only route, never registry authority.
        if ((type == "session.task.stop" || type == "session.task.output") &&
            authorized.value("error_code") == "task_not_found" && session) {
            for (const auto value : session->backgroundTasks) {
                if (value.toObject().value("task_id") == id) {
                    host_->backgroundTaskCommand(request, std::move(done));
                    return;
                }
            }
        }
        done(authorized);
        return;
    }
    const auto remote = [&](const std::optional<QString>& code) {
        done(code->isEmpty() ? ledger_.get(id, owner, localAdministration)
                             : failure(*code, "The remote job cannot take this change now."));
    };
    if (type == "session.task.get")
        done(remoteJobs_ ? remoteJobs_->withPlacement(authorized) : authorized);
    else if (const auto code =
                 type == "session.task.stop" && remoteJobs_ ? remoteJobs_->stop(id) : std::nullopt)
        remote(code);
    else if (type == "session.task.stop")
        done(runtime_->stop(id, owner, localAdministration));
    else if (type == "session.task.output") {
        const auto cursor = payload.value("cursor").toString();
        const auto tail = payload.value("tail");
        if ((!tail.isUndefined() && !tail.isBool()) || (tail.toBool() && !cursor.isEmpty()))
            done(failure("invalid_request", "Choose a tail read or pass an output cursor."));
        else
            done(runtime_->output(id, owner, cursor, localAdministration, tail.toBool()));
    } else
        done(failure("unknown_command", "Unknown managed task operation."));
}

void ManagedTaskBridge::start(const QJsonObject& request, const BackgroundTaskOwner& owner,
                              Done done, std::optional<AgentMutationGrant> origin) {
    auto arguments = request.value("payload").toObject();
    const auto mode = arguments.value("_faifocode_start_reply");
    arguments.remove("_faifocode_start_reply");
    if (host_->heldForUpdate()) {
        done(SessionHost::heldForUpdateError());
        return;
    }
    if (!mode.isUndefined() && mode != "grace_v1") {
        done(failure("invalid_request", "Unknown managed start reply mode."));
        return;
    }
    const bool grace = mode == "grace_v1";
    // A continue (ADR 0143) is admitted as an agent job on the earlier job's child.
    const bool continuation = request.value("message_type") == "session.task.continue";
    const auto deadline =
        grace ? std::optional{QDeadlineTimer(startReplyGraceMs_, Qt::PreciseTimer)} : std::nullopt;
    const auto payload = continuation ? arguments : runner::entry::normalizedRequest(arguments);
    BackgroundTaskIntent retryIntent;
    retryIntent.owner = owner;
    retryIntent.requestPayload = continuation ? managedContinueRequest(payload) : payload;
    retryIntent.clientRequestId = payload.value("client_request_id").toString();
    retryIntent.specFingerprint = QCryptographicHash::hash(
        QJsonDocument(payload).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    runner::entry::prepareRetry(retryIntent);
    const auto retry = ledger_.retry(retryIntent);
    const auto reusedReply = [this, grace](const QJsonObject& reply) {
        const auto id = reply.value("task").toObject().value("task_id").toString();
        const auto waiter = startReplies_.constFind(id);
        if (grace && waiter != startReplies_.cend() && !waiter->deadline.hasExpired())
            return failure("start_in_progress",
                           "The original start is still waiting. Retry the same key if needed.");
        return startReply(reply, grace);
    };
    if (!retry.value("ok").toBool() || !retry.value("task").isNull()) {
        done(reusedReply(retry));
        return;
    }
    const auto current = host_->sessions_.constFind(owner.sessionId);
    if (current == host_->sessions_.cend() || current->stored.generation != owner.generation) {
        done(failure("stale_owner", "The task owner generation changed."));
        return;
    }
    const auto policy = origin ? origin->snapshot.executionPolicy : current->stored.executionPolicy;
    if (payload.value("kind") == "process" && policy == "read-only") {
        done(failure("permission_denied",
                     "Native process jobs cannot enforce this owner's read-only policy."));
        return;
    }
    const auto cwd = QFileInfo(host_->executionDirectory(*current)).canonicalFilePath();
    ManagedTaskContext context{owner,
                               cwd,
                               current->stored.adapter,
                               current->stored.model,
                               current->stored.effort,
                               [cwd](const QString& candidate) {
                                   return !cwd.isEmpty() &&
                                          (candidate == cwd || candidate.startsWith(cwd + '/')) &&
                                          path_links::resolvesInside(candidate, cwd);
                               },
                               {}};
    context.executionPolicy = policy;
    context.pinGitHubRepository = team_pull_requests::pinnedRepository;
    // One timer spans asynchronous admission and the accepted job's remaining grace.
    auto pending = std::make_shared<Done>(std::move(done));
    const auto answer = [pending](const QJsonObject& reply) {
        if (auto callback = std::exchange(*pending, {}))
            callback(reply);
    };
    auto acceptedId = std::make_shared<QString>();
    const auto canReplyToOrigin = [this, owner, origin] {
        if (!origin)
            return true;
        const auto current = host_->sessions_.constFind(owner.sessionId);
        return current != host_->sessions_.cend() &&
               current->stored.generation == owner.generation &&
               current->mutationOrigin.authorize(origin->credential, owner.sessionId,
                                                 owner.generation) &&
               current->stored.state == "running" && !current->startingTurn &&
               !current->stopRequested && !current->interruptPending &&
               current->stored.currentTurnSequence == origin->snapshot.turn;
    };
    if (deadline) {
        QTimer::singleShot(
            static_cast<int>(deadline->remainingTime()), Qt::PreciseTimer, this,
            [this, acceptedId, pending = std::weak_ptr<Done>(pending)] {
                if (!acceptedId->isEmpty()) {
                    finishStartReply(*acceptedId);
                } else if (const auto slot = pending.lock()) {
                    if (auto callback = std::exchange(*slot, {}))
                        callback(failure("admission_timeout",
                                         "Task admission did not finish. Retry the same key."));
                }
            });
    }
    auto submit = [this, owner, payload, context, answer, canReplyToOrigin, deadline, reusedReply,
                   acceptedId, continuation](const QJsonArray& catalog) mutable {
        if (deadline && deadline->hasExpired()) {
            answer(
                failure("admission_timeout", "Task admission did not finish. Retry the same key."));
            return;
        }
        const auto current = host_->sessions_.constFind(owner.sessionId);
        if (current == host_->sessions_.cend() || current->stored.generation != owner.generation) {
            answer(failure("stale_owner", "The task owner generation changed."));
            return;
        }
        // An update may have taken hold while the catalog was read.
        if (host_->heldForUpdate()) {
            answer(SessionHost::heldForUpdateError());
            return;
        }
        // Catalog lookup may finish after completion/review/new-turn/Stop. A queued
        // request must still prove its original credential immediately before admission.
        if (!canReplyToOrigin()) {
            answer(failure("stale_origin", "The originating turn ended before task acceptance."));
            return;
        }
        context.authorizeAgent = [catalog](const QString&, const QString& model,
                                           const QString& effort) {
            for (const auto value : catalog) {
                const auto candidate = value.toObject();
                if (candidate.value("id").toString() != model &&
                    candidate.value("model").toString() != model)
                    continue;
                if (effort.isEmpty())
                    return true;
                for (const auto value : candidate.value("efforts").toArray())
                    if (value.toObject().value("id") == effort)
                        return true;
            }
            return model.isEmpty() && effort.isEmpty() && !catalog.isEmpty();
        };
        auto admitted = continuation ? admitContinuation(payload, context)
                                     : validateManagedTask(payload, context);
        // ADR 0143 §2-§4: forks and nesting depth; a new child's id is reserved now.
        const bool agent = admitted.error.isEmpty() && admitted.intent.kind == "agent";
        const auto agentRefused =
            agent ? agentRefusal(owner, admitted.execution, continuation) : QJsonObject{};
        if (agent && agentRefused.isEmpty() && !continuation && !admitted.intent.runsOn) {
            const auto reserved = reserveAgentChild(owner);
            for (auto it = reserved.begin(); it != reserved.end(); ++it) {
                admitted.intent.executionMetadata.insert(it.key(), it.value());
                admitted.execution.insert(it.key(), it.value());
            }
        }
        if (!admitted.error.isEmpty())
            answer(failure(admitted.errorCode, admitted.error));
        else if (!agentRefused.isEmpty())
            answer(agentRefused);
        else if (host_->workspaceWorktreeRemovalPending(admitted.execution.value("cwd").toString()))
            answer(failure("repository_busy",
                           "This worktree is being removed. Choose another worktree."));
        // A person at the Ask permission decides on what they read, so a command that cannot be
        // shown in full is not asked about.
        else if (context.executionPolicy == "ask" && admitted.intent.kind == "process" &&
                 !fitsApprovalQuestion(admitted.intent.title, admitted.execution))
            answer(failure("command_too_long_to_review",
                           "This command and its environment are too long to show in full in the "
                           "approval question. Put the command in a script file in the workspace "
                           "and start that file instead."));
        else if (const auto refused =
                     remoteRefusal(remoteJobs_, admitted.intent, admitted.execution);
                 !refused.isEmpty())
            answer(refused);
        else {
            admitted.intent.startReplyDeadline = deadline;
            runtime_->start(
                admitted.intent, admitted.execution,
                [this, owner, answer = Done(answer), canReplyToOrigin, deadline, reusedReply,
                 acceptedId](QJsonObject reply) mutable {
                    if (!reply.value("ok").toBool() || reply.value("reused").toBool()) {
                        answer(reusedReply(reply));
                        return;
                    }
                    const auto task = reply.value("task").toObject();
                    if (task.value("execution").toObject().contains("reserved_child_session_id")) {
                        // The facts go with whichever reply answers the start.
                        const auto facts = agentStartFacts(task);
                        prepareAgent(task);
                        if (!facts.isEmpty())
                            answer = [answer, facts](const QJsonObject& reply) {
                                auto extended = reply;
                                if (extended.value("ok").toBool())
                                    for (auto it = facts.begin(); it != facts.end(); ++it)
                                        extended.insert(it.key(), it.value());
                                answer(extended);
                            };
                    }
                    if (!deadline || deadline->hasExpired() || !canReplyToOrigin()) {
                        answer(startReply(reply, deadline.has_value()));
                        return;
                    }
                    *acceptedId = reply.value("task").toObject().value("task_id").toString();
                    ledger_.reserveStartReply(*acceptedId, *deadline);
                    startReplies_.insert(*acceptedId, {owner, *deadline, answer});
                });
        }
    };
    if (continuation || payload.value("kind") != "agent") {
        submit({});
        return;
    }
    const auto selected =
        payload.value("execution_spec").toObject().value("provider").toString(context.provider);
    if (retired_providers::contains(selected)) {
        answer(
            failure(retired_providers::errorCode(), retired_providers::message(selected, false)));
        return;
    }
    auto* target = host_->availableProvider(selected);
    if (!target) {
        answer(failure("provider_unavailable", host_->missingProviderMessage(selected)));
        return;
    }
    host_->catalogCache_.get(
        selected, [target](auto callback) { target->configurationCatalog(std::move(callback)); },
        [guard = QPointer<ManagedTaskBridge>(this), submit, answer](const QJsonObject& result,
                                                                    const QString& error) mutable {
            if (!guard)
                return;
            if (!error.isEmpty())
                answer(failure("catalog_unavailable",
                               "The selected provider catalog is unavailable."));
            else
                submit(result.value("catalog").toArray());
        });
}

void ManagedTaskBridge::finishStartReply(const QString& id) {
    auto waiter = startReplies_.take(id);
    if (!waiter.done)
        return;
    ledger_.releaseStartReply(id);
    auto reply = ledger_.get(id, waiter.owner, false);
    if (reply.value("ok").toBool())
        reply.insert("reused", false);
    waiter.done(startReply(reply, true));
}
} // namespace faifocode::daemon

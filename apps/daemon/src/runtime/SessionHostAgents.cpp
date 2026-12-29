#include "agents/UntrustedText.h"
#include "runtime/SessionHost.h"

#include "agents/AgentInstructions.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ProviderAdapter.h"
#include "providers/compat/ProviderCapabilities.h"

#include <QJsonArray>
#include <QUuid>

namespace faifocode::daemon {
namespace {

QJsonObject internalRequest(const QString& type, const QString& sessionId, const qint64 generation,
                            const QJsonObject& payload) {
    return {{QStringLiteral("protocol_version"), protocol::currentVersion},
            {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("message_type"), type},
            {QStringLiteral("sent_at"), protocol::timestamp()},
            {QStringLiteral("session_id"), sessionId},
            {QStringLiteral("session_generation"), generation},
            {QStringLiteral("payload"), payload}};
}

// What clients show for a delivered message: its text, so older clients still read it.
QString displayText(const QJsonObject& origin) {
    QStringList bodies;
    for (const QJsonValue& value : origin.value(QStringLiteral("agent_messages")).toArray())
        bodies.append(value.toObject().value(QStringLiteral("body")).toString());
    return bodies.join(QStringLiteral("\n\n"));
}

} // namespace

void SessionHost::setAgentEndpoint(const QString& socketName, const QString& executable) {
    agentSocket_ = socketName;
    agentExecutable_ = executable;
}

QHash<QString, QJsonObject> SessionHost::agentTurnSenders() const {
    return agents_->automaticTurnSenders();
}

bool SessionHost::isAgentToken(const QString& token) const {
    return agents_->sessionForToken(token).has_value();
}

QJsonObject SessionHost::handleAgentCommand(const QString& token, const QString& type,
                                            const QJsonObject& payload) {
    return agents_->handle(token, type, payload);
}

void SessionHost::handleAgentCommandDeferred(const QString& token, const QString& type,
                                             const QJsonObject& payload, CommandCallback done) {
    if (type == "agents.team_repository_set" && payload.value("planning_switch") == true) {
        const auto owner = agents_->sessionForToken(token);
        const auto caller = owner ? agentConversation(owner->first) : std::nullopt;
        const auto* team = caller && teams_ ? teams_->teamOf(caller->sessionId) : nullptr;
        if (!team || caller->generation != owner->second) {
            done({{"ok", false},
                  {"error_code", "forbidden"},
                  {"error_message", "An authenticated Planning leader is required."}});
            return;
        }
        switchPlanningRepository(team->id, caller->sessionId, payload, std::move(done));
        return;
    }
    if (type == "agents.team_plan_read" || type == "agents.team_plan_write") {
        const auto owner = agents_->sessionForToken(token);
        const auto conversation = owner ? sessions_.constFind(owner->first) : sessions_.cend();
        const auto* team = owner && teams_ ? teams_->teamOf(owner->first) : nullptr;
        if (!team || conversation == sessions_.cend() ||
            conversation->stored.generation != owner->second) {
            done({{"ok", false},
                  {"error_code", "forbidden"},
                  {"error_message", "An authenticated team member is required."}});
            return;
        }
        teamPlanDocument(team->id, owner->first, type == "agents.team_plan_write", payload,
                         std::move(done));
        return;
    }
    const auto planning = QStringLiteral("agents.team_planning_");
    if (type.startsWith(planning)) {
        const auto owner = agents_->sessionForToken(token);
        if (!owner) {
            done({{"ok", false},
                  {"error_code", "forbidden"},
                  {"error_message", "An authenticated Planning leader is required."}});
            return;
        }
        planningTool(owner->first, owner->second, type.mid(planning.size()), payload,
                     std::move(done));
        return;
    }
    if (isManagedTaskCommand(type)) {
        const auto owner = agents_->sessionForToken(token);
        const auto caller = owner ? agentConversation(owner->first) : std::nullopt;
        if (!caller || caller->generation != owner->second) {
            done({{"ok", false},
                  {"error_code", "forbidden"},
                  {"error_message", "The agent owner generation expired."}});
            return;
        }
        auto arguments = payload;
        const auto credential = arguments.take(QLatin1String(mutationOriginField)).toString();
        std::optional<AgentMutationGrant> origin;
        if (type == "session.task.start" || type == "session.task.continue" ||
            type == "session.task.stop") {
            const auto current = sessions_.constFind(caller->sessionId);
            const auto snapshot = current == sessions_.cend()
                                      ? std::nullopt
                                      : current->mutationOrigin.authorize(
                                            credential, caller->sessionId, caller->generation);
            if (!snapshot) {
                if (const auto* target = provider(caller->provider);
                    target && !target->supportsManagedMutations()) {
                    done({{"ok", false},
                          {"error_code", "mutation_refresh_unavailable"},
                          {"error_message", QString("Managed mutations are unavailable for %1: "
                                                    "history and MCP refresh are not validated.")
                                                .arg(target->name())}});
                    return;
                }
                done({{"ok", false},
                      {"error_code", "stale_origin"},
                      {"error_message", "The invocation has no active mutation origin."}});
                return;
            }
            origin = AgentMutationGrant{*snapshot, credential};
        }
        managedTaskCommand({{"message_type", type},
                            {"session_id", caller->sessionId},
                            {"session_generation", caller->generation},
                            {"payload", arguments}},
                           "authenticated-agent", std::move(done), true, std::move(origin));
        return;
    }
    auto run = [this, token, type, payload, done = std::move(done)] {
        done(agents_->handle(token, type, payload));
    };
    // Only the caller the broker will accept has anything read for it.
    const auto owner = agents_->sessionForToken(token);
    const auto caller = owner ? agentConversation(owner->first) : std::nullopt;
    if (!caller || caller->generation != owner->second ||
        !type.startsWith(QStringLiteral("agents.team_task_"))) {
        run();
        return;
    }
    prepareTeamOperation(caller->sessionId, type.mid(7), payload, std::move(run));
}

QString SessionHost::agentToken(const QString& sessionId) {
    const auto it = sessions_.constFind(sessionId);
    return it == sessions_.cend() ? QString{} : agents_->tokenFor(sessionId, it->stored.generation);
}

AgentConversation SessionHost::agentConversationOf(const Session& session) const {
    const StoredSession& stored = session.stored;
    AgentConversation conversation;
    conversation.sessionId = stored.id;
    conversation.generation = stored.generation;
    conversation.number = journal_->conversationNumber(stored.id, stored.generation);
    conversation.title = stored.title;
    conversation.provider = stored.adapter;
    conversation.model = stored.model;
    conversation.worktree = stored.worktreePath;
    conversation.executionPolicy = stored.executionPolicy;
    conversation.state = stored.state;
    conversation.lastActivity = stored.lastTurnStartedAt;
    const QString& state = stored.state;
    const bool turnOpen = session.startingTurn || state == QStringLiteral("starting") ||
                          state == QStringLiteral("running") ||
                          state == QStringLiteral("waiting_for_input") ||
                          state == QStringLiteral("stopping");
    conversation.idle = !turnOpen && !hasLiveBackgroundTasks(session);
    const bool claude = stored.adapter == QStringLiteral("claude");
    // A stop was asked for but the provider has not ended the turn yet: it refuses a steer, and
    // the message would be lost. It waits for the next turn instead (ADR 0114 §11).
    const bool stopping =
        turnOpen && (session.stopRequested || state == QStringLiteral("stopping"));
    conversation.steerable = state == QStringLiteral("running") && !stopping &&
                             !stored.turnId.isEmpty() && (claude || !stored.threadId.isEmpty()) &&
                             providerSupports(stored.adapter, compat::capability::turnSteer);
    // What would be steered into a handover's turn waits for the new context.
    if (teams_ && (teams_->handoverState(stored.id) == teams::handover::writing ||
                   teams_->heldForDraft(stored.id)))
        conversation.steerable = false;
    if (!conversation.idle && !conversation.steerable)
        conversation.waitingOn =
            stopping ? QStringLiteral("its turn to stop")
            : state == QStringLiteral("waiting_for_input")
                ? QStringLiteral("an approval or an answer from the user")
            : session.startingTurn || state == QStringLiteral("starting") ||
                    (state == QStringLiteral("running") && stored.turnId.isEmpty())
                ? QStringLiteral("its turn to start")
            : state == QStringLiteral("running")
                ? QStringLiteral("a running turn that its provider cannot steer")
                : QStringLiteral("a background task (a command or wait it started)");
    return conversation;
}

std::optional<AgentConversation> SessionHost::agentConversation(const QString& sessionId) const {
    const auto it = sessions_.constFind(sessionId);
    if (it == sessions_.cend())
        return std::nullopt;
    return agentConversationOf(*it);
}

QList<AgentConversation> SessionHost::agentConversations() const {
    QList<AgentConversation> conversations;
    conversations.reserve(sessions_.size());
    for (const Session& session : sessions_)
        conversations.append(agentConversationOf(session));
    return conversations;
}

QString SessionHost::startAgentTurn(const QString& sessionId, const qint64 generation,
                                    const QString& providerText, const QJsonObject& origin,
                                    QString* errorCode) {
    const auto it = sessions_.constFind(sessionId);
    if (it == sessions_.cend() || it->stored.generation != generation)
        return QStringLiteral("The conversation no longer exists.");
    const QString worktree = it->stored.worktreePath;
    const QJsonObject result =
        startTurn(internalRequest(
                      QStringLiteral("session.start_turn"), sessionId, generation,
                      {{QStringLiteral("prompt"), providerText},
                       {QStringLiteral("display_text"), displayText(origin)},
                       {QStringLiteral("expected_context_revision"), it->stored.contextRevision}}),
                  true, origin);
    if (errorCode) {
        *errorCode = result.value(QStringLiteral("error_code")).toString();
        // Only the removal of its worktree refuses a turn this way before anything is
        // journaled, and it ends by itself: the caller keeps what it had to say.
        if (*errorCode == "repository_busy" && workspaceWorktreeRemovalPending(worktree))
            *errorCode = QStringLiteral("worktree_being_removed");
    }
    return result.value(QStringLiteral("ok")).toBool()
               ? QString{}
               : result.value(QStringLiteral("error_message")).toString();
}

// A new review agent: a read-only conversation in the same worktree whose first turn
// only introduces the role. Returns its session id, or empty with `error` set.
QString SessionHost::startReviewerConversation(const Session& working, const QString& provider,
                                               QString* error) {
    const QString number =
        journal_->conversationNumber(working.stored.id, working.stored.generation);
    const QString prompt =
        QStringLiteral(
            "FaifoCode made this conversation the reviewer of #%1 \"%2\" in %3. After each "
            "turn it finishes, you will receive that turn's changes to review. Reviews "
            "are read-only: you cannot edit files, run commands that change anything, "
            "push, merge or approve. Reply \"Ready.\" now.")
            .arg(number, untrusted::quotedLabel(working.stored.title),
                 untrusted::escapedPath(working.stored.worktreePath));
    const QJsonObject result =
        startTurn(internalRequest(
                      QStringLiteral("session.start_turn"), {}, -1,
                      {{QStringLiteral("prompt"), prompt},
                       {QStringLiteral("display_text"), QStringLiteral("Reviewer for #") + number},
                       {QStringLiteral("worktree_path"), working.stored.worktreePath},
                       {QStringLiteral("options"),
                        QJsonObject{{QStringLiteral("provider"), provider},
                                    {QStringLiteral("permission"), QStringLiteral("read-only")}}}}),
                  true);
    if (!result.value(QStringLiteral("ok")).toBool()) {
        *error = result.value(QStringLiteral("error_message")).toString();
        return {};
    }
    return result.value(QStringLiteral("session_id")).toString();
}

QString SessionHost::steerAgentTurn(const QString& sessionId, const qint64 generation,
                                    const QString& providerText, const QJsonObject& origin) {
    const auto it = sessions_.constFind(sessionId);
    if (it == sessions_.cend() || it->stored.generation != generation)
        return QStringLiteral("The conversation no longer exists.");
    const QJsonObject result =
        steer(internalRequest(
                  QStringLiteral("session.steer"), sessionId, generation,
                  {{QStringLiteral("prompt"), providerText},
                   {QStringLiteral("display_text"), displayText(origin)},
                   {QStringLiteral("expected_context_revision"), it->stored.contextRevision}}),
              {}, true, origin);
    // T-1: a team message steered into a running turn was delivered there; its task is not
    // the next wake's.
    if (result.value(QStringLiteral("ok")).toBool())
        forgetTeamWakeTasks(origin);
    return result.value(QStringLiteral("ok")).toBool()
               ? QString{}
               : result.value(QStringLiteral("error_message")).toString();
}

qint64 SessionHost::agentTurnSequence(const QString& sessionId) const {
    const auto it = sessions_.constFind(sessionId);
    return it == sessions_.cend() ? 0 : it->stored.currentTurnSequence;
}

void SessionHost::appendAgentNotice(const QString& sessionId, const qint64 generation,
                                    const QJsonObject& payload) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || it->stored.generation != generation)
        return;
    (void)appendEvent(*it, QStringLiteral("agent_message.state"), payload);
}

std::optional<agent_tools::Launch> SessionHost::agentLaunch(const QString& sessionId,
                                                            const qint64 generation) {
    if (agentSocket_.isEmpty() || agentExecutable_.isEmpty())
        return std::nullopt;
    const auto current = sessions_.constFind(sessionId);
    if (current == sessions_.cend() || current->stored.generation != generation)
        return std::nullopt;
    const auto bootstrap = current->mutationOrigin.bootstrap();
    return agent_tools::Launch{agentExecutable_, agentSocket_,
                               agents_->tokenFor(sessionId, generation), bootstrap.credential,
                               bootstrap.transportEpoch};
}

QString SessionHost::agentInstructions(const Session& session) const {
    if (agentSocket_.isEmpty() || agentExecutable_.isEmpty())
        return {};
    const auto* team = teams_ ? teams_->teamOf(session.stored.id) : nullptr;
    QString instructions = agent_messaging::toolInstructions();
    if (team)
        instructions += QLatin1Char('\n') +
                        agent_messaging::teamInstructions(team->member(session.stored.id)->role);
    return instructions;
}

void SessionHost::addAgentContext(Session& session, const QString& userText, QJsonArray& input,
                                  const bool userTurn) {
    if (userTurn) {
        if (const QString pending =
                agents_->takeForUserTurn(session.stored.id, session.stored.generation);
            !pending.isEmpty())
            input.prepend(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                      {QStringLiteral("text"), pending}});
    }
    if (const QString references = agents_->referenceBlock(session.stored.id, userText);
        !references.isEmpty())
        input.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                 {QStringLiteral("text"), references}});
}

QJsonObject SessionHost::heldAgentMessages(const QJsonObject& request, bool release) {
    Session* session = nullptr;
    const auto failure = checkedSession(request, &session);
    if (!failure.isEmpty())
        return failure;
    const auto payload = request.value("payload").toObject();
    const auto values = payload.value("message_ids").toArray();
    QStringList ids;
    for (const auto& value : values) {
        if (!value.isString() || value.toString().isEmpty() || value.toString().size() > 128)
            return {{"ok", false},
                    {"error_code", "invalid_held_batch"},
                    {"error_message", "Invalid message ID."}};
        ids.append(value.toString());
    }
    return release ? agents_->releaseHeldMessages(session->stored.id, session->stored.generation,
                                                  ids, request.value("message_id").toString())
                   : agents_->heldMessages(session->stored.id, session->stored.generation, ids);
}

} // namespace faifocode::daemon

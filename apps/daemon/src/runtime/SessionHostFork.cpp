#include "runtime/SessionHost.h"

#include "RetiredProviders.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/compat/ProviderCapabilities.h"
#include "runtime/CompactWindowPolicy.h"

#include <QPointer>
#include <QTimer>
#include <QUuid>

namespace faifocode::daemon {
namespace {

constexpr qsizetype maximumSessionIdLength = 128;

QJsonObject forkError(const QString& code, const QString& message) {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error_code"), code},
            {QStringLiteral("error_message"), message}};
}

} // namespace

void SessionHost::forkSession(const QJsonObject& request,
                              std::function<void(const QJsonObject&)> callback) {
    const QString messageId = request.value(QStringLiteral("message_id")).toString();
    const QJsonObject cached = journal_->commandResult(messageId);
    if (!cached.isEmpty()) {
        callback(cached);
        return;
    }
    // Not kept as the command's result: the same request works once the update is over.
    if (updateHeld_) {
        callback(heldForUpdateError());
        return;
    }
    const auto finish = [this, messageId, callback](const QJsonObject& result) {
        journal_->storeCommandResult(messageId, result);
        callback(result);
    };

    Session* source = nullptr;
    const QJsonObject failure = checkedSession(request, &source);
    if (!failure.isEmpty()) {
        finish(failure);
        return;
    }
    const QString adapter = source->stored.adapter;
    if (retired_providers::contains(adapter)) {
        finish(retired_providers::refusal(adapter, true));
        return;
    }
    if (!providerSupports(adapter, compat::capability::threadFork)) {
        finish(forkError(QStringLiteral("unsupported_provider_operation"),
                         QStringLiteral("This provider cannot fork a conversation.")));
        return;
    }
    if (source->stored.threadId.isEmpty()) {
        finish(forkError(QStringLiteral("nothing_to_fork"),
                         QStringLiteral("The conversation has no provider history to fork.")));
        return;
    }
    const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
    QString forkId = payload.value(QStringLiteral("fork_session_id")).toString().trimmed();
    if (forkId.isEmpty())
        forkId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (forkId.size() > maximumSessionIdLength || sessions_.contains(forkId) ||
        forksInFlight_.contains(forkId) ||
        !journal_->sessionTombstone(forkId, 1).sessionId.isEmpty()) {
        finish(forkError(QStringLiteral("invalid_session_id"),
                         QStringLiteral("fork_session_id must name a new session.")));
        return;
    }

    forkConversation(source->stored.id, source->stored.generation, {.forkId = forkId}, finish);
}

void SessionHost::forkConversation(const QString& sourceId, const qint64 sourceGeneration,
                                   const ForkOptions& options,
                                   std::function<void(const QJsonObject&)> finish) {
    const auto source = sessions_.constFind(sourceId);
    if (source == sessions_.cend() || source->stored.generation != sourceGeneration) {
        finish(forkError(QStringLiteral("session_not_found"),
                         QStringLiteral("The conversation no longer exists.")));
        return;
    }
    if (const auto restricted = repositoryPrefixDelivery_.checkTransfer(sourceId);
        !restricted.isEmpty()) {
        finish(forkError(QStringLiteral("restricted_repository_history"), restricted));
        return;
    }
    const QString adapter = source->stored.adapter;
    const QString forkId = options.forkId;
    const QJsonObject params{{QStringLiteral("threadId"), source->stored.threadId},
                             {QStringLiteral("cwd"), options.worktreePath.isEmpty()
                                                         ? source->stored.worktreePath
                                                         : options.worktreePath}};
    const QPointer<SessionHost> self(this);
    auto forked = [self, finish, sourceId, sourceGeneration,
                   options](const QJsonObject& result, const QString& providerError) {
        if (self.isNull())
            return;
        --self->providerForks_;
        if (!providerError.isEmpty()) {
            finish(forkError(QStringLiteral("provider_error"), providerError));
            return;
        }
        const QString threadId = result.value(QStringLiteral("thread"))
                                     .toObject()
                                     .value(QStringLiteral("id"))
                                     .toString();
        if (threadId.isEmpty()) {
            finish(forkError(QStringLiteral("provider_error"),
                             QStringLiteral("The provider returned no forked thread id.")));
            return;
        }
        self->storeFork(sourceId, sourceGeneration, options, threadId, finish);
    };
    if (adapter == QStringLiteral("claude")) {
        ProviderAdapter* const claude = provider(adapter);
        if (claude == nullptr) {
            finish(
                forkError(QStringLiteral("provider_unavailable"), missingProviderMessage(adapter)));
            return;
        }
        ++providerForks_;
        claude->call(QStringLiteral("thread/fork"), params, std::move(forked));
        return;
    }
    QJsonObject codexParams = params;
    QJsonObject config = context_harness::codexCompactConfig(source->stored.compactWindow);
    // The fork is a new conversation: its agent tools carry its own token (ADR 0027).
    if (const auto launch = agentLaunch(forkId, 1)) {
        const QJsonObject agentConfig = agent_tools::codexConfig(*launch);
        for (auto entry = agentConfig.constBegin(); entry != agentConfig.constEnd(); ++entry)
            config.insert(entry.key(), entry.value());
    }
    if (!config.isEmpty())
        codexParams.insert(QStringLiteral("config"), config);
    // And its own browser token.
    addBrowserTabChannel(codexParams, forkId, 1);
    codexParams.insert(QStringLiteral("ephemeral"), false);
    // History is copied from our journal; returning all provider turns can exceed
    // the shared transport limit and interrupt unrelated active conversations.
    codexParams.insert(QStringLiteral("excludeTurns"), true);
    ++providerForks_;
    adapter_->call(QStringLiteral("thread/fork"), codexParams, std::move(forked), [self, sourceId] {
        if (!self)
            return QStringLiteral("The session host has closed.");
        return self->repositoryPrefixDelivery_.checkTransfer(sourceId);
    });
}

struct SessionHost::PendingFork {
    std::unique_ptr<ForkCopy> copy;
    Session fork;
    QString sourceId;
    qint64 sourceGeneration{0};
    QString threadId;
    bool copiedActiveTurn{false};
    // The source's turn when the copy began, for "Forked from @agent/N at turn 14".
    qint64 sourceTurn{0};
    std::function<void(const QJsonObject&)> finish;
};

void SessionHost::storeFork(const QString& sourceId, const qint64 sourceGeneration,
                            const ForkOptions& options, const QString& threadId,
                            std::function<void(const QJsonObject&)> finish) {
    const QString& forkId = options.forkId;
    const auto source = sessions_.constFind(sourceId);
    if (source == sessions_.cend() || source->stored.generation != sourceGeneration) {
        finish(forkError(QStringLiteral("session_not_found"),
                         QStringLiteral("The conversation was deleted while it was forked.")));
        return;
    }
    auto pending = std::make_shared<PendingFork>();
    pending->sourceId = sourceId;
    pending->sourceGeneration = sourceGeneration;
    pending->threadId = threadId;
    pending->finish = std::move(finish);
    Session& fork = pending->fork;
    fork.stored = source->stored;
    fork.stored.id = forkId;
    fork.stored.generation = 1;
    fork.stored.threadId = threadId;
    fork.stored.turnId.clear();
    fork.stored.state = QStringLiteral("ready");
    // Other providers' threads stay with the source; switching the fork to one of them starts a
    // new thread from the handoff transcript instead of sharing the source's.
    fork.stored.providerThreads = QStringLiteral("{}");
    // A fork is a new conversation: it is not archived and does not inherit the source's
    // archive time, which would delete it with the source (ADR 0100).
    fork.stored.archivedAt.clear();
    // Its row starts without labels; the user tags the fork for what it becomes.
    fork.stored.tags.clear();
    fork.stored.awaitingReply = false;
    fork.stored.title = !options.title.isEmpty() ? options.title
                        : source->stored.title.isEmpty()
                            ? QStringLiteral("Fork")
                            : source->stored.title + QStringLiteral(" (fork)");
    // A managed fork in its own checkout (ADR 0143 §3) keeps the source's sidebar repository:
    // the checkout is a linked worktree of the same repository.
    if (!options.worktreePath.isEmpty())
        fork.stored.worktreePath = options.worktreePath;
    if (!options.executionPolicy.isEmpty())
        fork.stored.executionPolicy = options.executionPolicy;
    // The copy is the source at this instant, including a turn that is still running.
    pending->copiedActiveTurn = source->startingTurn ||
                                source->stored.state == QStringLiteral("starting") ||
                                source->stored.state == QStringLiteral("running") ||
                                source->stored.state == QStringLiteral("waiting_for_input") ||
                                source->stored.state == QStringLiteral("stopping");
    pending->sourceTurn = source->stored.currentTurnSequence;
    QString journalError;
    pending->copy = journal_->beginFork(sourceId, sourceGeneration, fork.stored, &journalError);
    if (!pending->copy) {
        pending->finish(forkError(QStringLiteral("journal_error"), journalError));
        return;
    }
    forksInFlight_.insert(forkId);
    advanceFork(pending);
}

void SessionHost::advanceFork(const std::shared_ptr<PendingFork>& pending) {
    QString journalError;
    switch (journal_->continueFork(*pending->copy, &journalError)) {
    case LocalJournal::ForkStep::Progress:
        // One bounded pass per event-loop turn keeps IPC and other sessions responsive.
        QTimer::singleShot(0, this, [this, pending] { advanceFork(pending); });
        return;
    case LocalJournal::ForkStep::Deferred:
        QTimer::singleShot(250, this, [this, pending] { advanceFork(pending); });
        return;
    case LocalJournal::ForkStep::Failed:
        abandonFork(pending, forkError(QStringLiteral("journal_error"), journalError));
        return;
    case LocalJournal::ForkStep::Copied:
        completeFork(pending);
        return;
    }
}

void SessionHost::abandonFork(const std::shared_ptr<PendingFork>& pending,
                              const QJsonObject& failure) {
    QString journalError;
    if (!journal_->abandonFork(*pending->copy, &journalError))
        qWarning("Fork staging cleanup deferred to the next start: %s",
                 qUtf8Printable(journalError));
    pending->copy.reset();
    forksInFlight_.remove(pending->fork.stored.id);
    scheduleHistoryPurge(0);
    pending->finish(failure);
}

void SessionHost::completeFork(const std::shared_ptr<PendingFork>& pending) {
    const QString& sourceId = pending->sourceId;
    const QString forkId = pending->fork.stored.id;
    const auto source = sessions_.constFind(sourceId);
    if (source == sessions_.cend() || source->stored.generation != pending->sourceGeneration) {
        abandonFork(pending,
                    forkError(QStringLiteral("session_not_found"),
                              QStringLiteral("The conversation was deleted while it was forked.")));
        return;
    }
    QString journalError;
    if (!journal_->finishFork(*pending->copy, pending->fork.stored, &journalError,
                              [this, sourceId, forkId](QString* error) {
                                  return mediaStore_.copySessionReferences(sourceId, forkId, error);
                              })) {
        abandonFork(pending, forkError(QStringLiteral("journal_error"), journalError));
        return;
    }
    pending->copy.reset();
    forksInFlight_.remove(forkId);
    scheduleActivityBackfill(0);
    const qint64 throughCursor = pending->fork.stored.lastCursor;
    auto it = sessions_.insert(forkId, pending->fork);
    sessionsByThread_.insert(pending->threadId, forkId);
    QString numberError;
    if (journal_->assignConversationNumber(forkId, it->stored.generation, &numberError).isEmpty())
        qWarning("Unable to number conversation %s: %s", qUtf8Printable(forkId),
                 qUtf8Printable(numberError));
    // Worded as the mock's "Forked from @agent/5208 at turn 14 · Cursor · Composer 2".
    QJsonObject forked{{QStringLiteral("from_session_id"), sourceId},
                       {QStringLiteral("from_session_generation"), pending->sourceGeneration},
                       {QStringLiteral("through_cursor"), throughCursor},
                       {QStringLiteral("provider"), it->stored.adapter},
                       {QStringLiteral("model"), it->stored.model}};
    if (const auto number = journal_->conversationNumber(sourceId, pending->sourceGeneration);
        !number.isEmpty())
        forked.insert(QStringLiteral("from_conversation_number"), number);
    if (pending->sourceTurn > 0)
        forked.insert(QStringLiteral("through_turn"), pending->sourceTurn);
    (void)appendEvent(*it, QStringLiteral("session.forked"), forked);
    // Only the copy is settled: inherited running rows and pending questions must not
    // make clients wait on a provider turn that belongs to the source conversation.
    if (pending->copiedActiveTurn)
        (void)appendEvent(*it, QStringLiteral("turn.completed"),
                          {{QStringLiteral("status"), QStringLiteral("interrupted")},
                           {QStringLiteral("reason"), QStringLiteral("fork_snapshot")}});
    pending->finish(
        {{QStringLiteral("ok"), true},
         {QStringLiteral("accepted"), true},
         {QStringLiteral("session_id"), forkId},
         {QStringLiteral("session_generation"), it->stored.generation},
         {QStringLiteral("worktree_path"), it->stored.worktreePath},
         {QStringLiteral("adapter"), it->stored.adapter},
         {QStringLiteral("title"), it->stored.title},
         {QStringLiteral("state"), it->stored.state},
         {QStringLiteral("current_turn_sequence"), it->stored.currentTurnSequence},
         {QStringLiteral("last_event_cursor"), it->stored.lastCursor},
         {QStringLiteral("last_seen_cursor"), it->stored.lastSeenCursor},
         {QStringLiteral("last_turn_started_at"), it->stored.lastTurnStartedAt},
         {QStringLiteral("number"), journal_->conversationNumber(forkId, it->stored.generation)},
         {QStringLiteral("forked_from_session_id"), sourceId}});
}

} // namespace faifocode::daemon

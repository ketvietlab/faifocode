#pragma once
#include "providers/ProviderAdapter.h"
#include "providers/compat/ProviderCapabilities.h"
#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QPair>
#include <QPointer>
#include <QSet>
#include <optional>
#include <utility>
class QProcess;
class QTimer;
namespace faifocode::daemon {
// Shared ACP stdio/session/transcript engine. Subclasses own CLI discovery, launch
// policy, catalogs and provider extensions; this class never authenticates a CLI.
class AcpAdapter : public ProviderAdapter {
    Q_OBJECT
    friend class ProviderStderrFloodTest;

  public:
    explicit AcpAdapter(QString label, QObject* parent = nullptr);
    ~AcpAdapter() override;
    bool isReady() const override;
    void call(const QString& method, const QJsonObject& params, Callback callback,
              DispatchGuard beforeDispatch = {}) override;
    void respond(const QJsonValue& requestId, const QJsonObject& result) override;
    void respondError(const QJsonValue& requestId, const QString& code,
                      const QString& message) override;
    void stop() override;
    void cancelUndispatchedTurn(const QString& session, const QString& epoch) override;
    [[nodiscard]] bool turnPreparationPending(const QString& session) const override;
    bool releaseSessionTransport(const QString& sessionId) override;
    [[nodiscard]] QStringList
    sessionsStandingIn(const std::function<bool(const QString&)>& within) const override;
    void closeIdleTransport(const QString& sessionId,
                            std::function<void(const QString&)> done) override;
    [[nodiscard]] bool ownsIsolatedSession(const QString& session) const {
        return sessionWorkers_.contains(session);
    }
    [[nodiscard]] bool compactSupported(const QString& session,
                                        const QString& threadId) const override;
    // How long a compaction waits for the loaded session to publish its commands.
    void setCompactCommandWait(int milliseconds) { compactCommandWaitMs_ = milliseconds; }

  protected:
    // Managed mutation support remains false until a concrete provider's history
    // and injected-MCP refresh are verified. A worker factory is not that proof.
    // A turn with a host transport epoch must never reuse another turn's MCP workers.
    virtual AcpAdapter* createSessionWorker() { return nullptr; }
    bool routeIsolatedCall(const QString& method, const QJsonObject& params, Callback& callback,
                           DispatchGuard& beforeDispatch);
    // Set process_ program/arguments; the engine owns channels, environment and signals.
    virtual void configureProcess() = 0;
    virtual QJsonObject clientCapabilities() const;
    // A provider may bootstrap a server at process launch instead of session setup.
    virtual QJsonArray sessionMcpServers(const QJsonArray& servers) const { return servers; }
    // Opt in to turn-bound permission IDs and strictly advertised one-time options.
    virtual bool strictPermissionRequests() const { return false; }
    // rawInput is provider-owned data, not a portable authenticated MCP identity.
    virtual bool autoApprovePermission(const QString&, const QJsonObject&) const { return false; }
    virtual QString initializationError(const QJsonObject&) const { return {}; }
    virtual QString responseError(const QJsonObject& error);
    virtual QString processFailure(const QString& fallback, std::optional<int>) { return fallback; }
    // Zero keeps the existing provider policy. The engine owns timeout settlement/cleanup.
    virtual int requestTimeoutMs(const QString&) const { return 0; }
    // The callback reports an empty error when launching is allowed.
    virtual void checkLaunch(std::function<void(const QString&)> done) { done({}); }
    // Called while the concrete adapter is alive by its explicit stop()/destructor.
    virtual void stopAuxiliaryProcesses() {}
    virtual void resetProviderState() {}
    // Receives the full session/new or session/load result (including model catalogs).
    // Session binding waits for done(), even when a provider cannot select a model.
    virtual void applySessionModel(const QString&, const QString&, const QJsonObject&,
                                   std::function<void()> done) {
        done();
    }
    // Providers with strict selection must be able to fail before any prompt is sent.
    virtual void prepareSessionModel(const QString& sessionId, const QString& model,
                                     const QJsonObject& result, Callback done) {
        applySessionModel(sessionId, model, result, [done = std::move(done)] { done({}, {}); });
    }
    // Translate host policy into the provider's advertised ACP mode identifier.
    virtual QString sessionPermissionMode(const QString&) const { return {}; }
    virtual QString sessionError(const QString& error) const { return error; }
    // ADR 2026-12-21-manual-compaction: the advertised command name (without "/") known to compact
    // this provider's session history. Empty until the provider's own evidence names one.
    virtual QString compactCommand() const { return {}; }
    virtual QString turnFailureMessage(const QString& error) const { return error; }
    virtual bool isFailureText(const QString&) const { return false; }
    virtual bool holdAssistantText(const QString&) const { return false; }
    virtual qint64 failureResetsAt(const QString&) const { return 0; }
    // Return true when a provider-specific server request was handled.
    virtual bool handleExtensionRequest(const QJsonObject&) { return false; }
    // Vendor notifications other than session/update; ignored unless a provider reads them.
    virtual void handleExtensionNotification(const QString&, const QJsonObject&) {}
    // session/new failed. Return true to repair the cause once (sign in with the advertised
    // method) and report through `done` whether to send it again.
    virtual bool recoverSession(std::function<void(bool retry)>) { return false; }
    struct QueuedCall final {
        QString method;
        QJsonObject params;
        Callback callback;
        DispatchGuard beforeDispatch;
    };

    struct TurnState final {
        QString faifocodeSessionId;
        QString acpSessionId;
        QString turnId;
        // The text of the turn so far is one message per stretch between tool calls, as
        // Codex and Claude report it: itemId and assistantText are the current stretch.
        QString itemId;
        QString assistantText;
        int textSegment{0};
        // The thought being reported as a state; its text is never kept.
        QString thoughtId;
        int thoughts{0};
        QString lastTextId;
        QString lastText;
        QString permission;
        bool heldAssistant{false};
        bool interrupted{false};
        QHash<QString, QJsonObject> toolItems;
    };

    void ensureStarted();
    void initialize();
    void startTurn(const QJsonObject& params, Callback callback, DispatchGuard beforeDispatch);
    void interruptTurn(const QJsonObject& params, Callback callback);
    // The turn's prompt, once its ACP session is bound (and, for a compaction, offers it).
    void beginPrompt(const QJsonObject& params, const QString& acpSessionId,
                     const Callback& callback, const DispatchGuard& beforeDispatch);
    void noteAvailableCommands(const QString& acpSessionId, const QJsonObject& update);
    // Calls `done` with an empty reason once the session advertises its compact command.
    void awaitCompactCommand(const QString& acpSessionId, std::function<void(const QString&)> done);
    void settleCompactWaits(const QString& acpSessionId, const QString& reason);
    [[nodiscard]] QString compactUnavailable() const;
    void ensureAcpSession(const QString& faifocodeSessionId, const QString& cwd,
                          const QString& resume, const QString& model, bool strictMode,
                          Callback callback);
    void applyConfigOptions(const QString& acpSessionId, QList<QPair<QString, QString>> options,
                            std::function<void()> done);
    QString sendPrompt(const TurnState& turn, const QJsonObject& params,
                       DispatchGuard beforeDispatch);
    void emitContextUsage(const QString& sessionId, const QJsonObject& source);
    void endTextSegment(TurnState& turn);
    void startThought(TurnState& turn);
    void endThought(TurnState& turn, const QString& status);
    void emitThought(const TurnState& turn, const QString& itemId, const QString& type,
                     const QString& status);
    void finishTurn(const QString& faifocodeSessionId, const QString& status,
                    const QString& errorMessage = {});
    static QString requestKey(const QJsonValue& id);
    void sendCall(const QString& method, const QJsonObject& params, Callback callback);
    void sendObject(const QJsonObject& object);
    void consumeStdout();
    void consumeLine(const QByteArray& line);
    virtual void handleSessionUpdate(const QJsonObject& params);
    void handlePermissionRequest(const QJsonValue& requestId, const QJsonObject& params);
    void handleStrictPermission(const QJsonValue& requestId, const QJsonObject& params);
    void respondStrictPermission(const QJsonValue& requestId, const QJsonObject& result);
    void cancelPermissions(const QString& sessionId = {});
    void sendPermissionOutcome(const QJsonValue& requestId, const QString& optionId = {});
    struct PermissionRequest {
        QJsonValue providerId;
        QString sessionId;
        QString turnId;
        QJsonArray options;
    };
    QHash<QString, PermissionRequest> permissions_;
    quint64 nextPermissionNumber_{1};
    void failPending(const QString& reason);
    void setReady(bool ready);
    void noteUnexpectedStop();
    // Append the bounded stderr tail to process failures.
    [[nodiscard]] QString stderrTail() const;
    [[nodiscard]] QJsonArray promptContent(const QJsonObject& params) const;

    QString label_;
    QProcess* process_{nullptr};
    QByteArray stdoutBuffer_;
    QByteArray stderrBuffer_;
    QHash<quint64, Callback> pending_;
    QHash<quint64, QTimer*> pendingTimers_;
    QHash<quint64, QString> pendingMethods_;
    compat::CapabilityNarrowing narrowing_;
    QList<QueuedCall> queued_;
    QHash<QString, QString> acpSessionByFaifoCode_;
    QHash<QString, QString> faifocodeByAcp_;
    QHash<QString, TurnState> turns_;
    // Whether the latest available_commands_update of each ACP session of this process names
    // compactCommand(); no entry until the session published one.
    QHash<QString, bool> advertisesCompact_;
    struct CompactWait final {
        QString acpSessionId;
        std::function<void(const QString&)> done;
    };
    QHash<quint64, CompactWait> compactWaits_;
    quint64 nextCompactWait_{1};
    int compactCommandWaitMs_{5000};
    QHash<QString, QJsonArray> permissionOptionsByRequest_;
    QHash<QString, QString> permissionBySession_;
    QSet<QString> startingSessions_;
    QSet<QString> cancelledPreparations_;
    // The dedicated worker accepts one host transport epoch.
    QString workerEpoch_;
    // The folder the worker was started for; its helpers stand there until it ends.
    QString workerFolder_;
    // Sessions given the FaifoCode browser server, with the file that signals their turn ends.
    QHash<QString, QString> browserSessions_;
    // ADR 0027: each conversation's faifocode_agents server and routing as SessionHost supplied
    // them, and the sessions whose ACP session received that server.
    QHash<QString, QJsonObject> agentServers_;
    // The browser tab's channel of each conversation, for its browser server.
    QHash<QString, QJsonObject> browserTabChannels_;
    QHash<QString, QString> agentInstructions_;
    QHash<QPair<QString, QString>, QByteArray> sentHostGuidance_;
    // A replacement worker can load the same native history on the next turn.
    AcpAdapter* guidanceOwner_{this};
    QSet<QString> agentSessions_;
    // Sessions given the FaifoComputer server (ADR 0030).
    QSet<QString> computerSessions_;
    quint64 nextRequestId_{1};
    quint64 nextTurnNumber_{1};
    bool starting_{false};
    bool ready_{false};
    bool stopping_{false};
    bool malformedOutput_{false};
    QTimer* restartTimer_{nullptr};
    QDeadlineTimer restartNotBefore_;
    int restartDelayMs_{0};
    bool checkingLaunch_{false};
    bool launchCleared_{false};
    bool isolatedWorker_{false};
    bool requireSessionLoad_{false};
    QHash<QString, QPointer<AcpAdapter>> sessionWorkers_;
    struct IsolatedRequest {
        QPointer<AcpAdapter> worker;
        QJsonValue originalId;
    };
    QHash<QString, IsolatedRequest> isolatedRequests_;
    bool respondIsolated(const QJsonValue& id, const QJsonObject& result, const QString& code = {},
                         const QString& message = {});
    void stopSessionWorkers();
};
} // namespace faifocode::daemon

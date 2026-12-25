#pragma once

#include "providers/compat/ProviderCapabilities.h"
#include "providers/compat/ProviderCompatibility.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>

#include <functional>

namespace faifocode::daemon {

// The surface SessionHost drives on every provider process: Codex, Claude, Cursor and Copilot.
// ACP providers and Claude translate their protocol into canonical journal events in the adapter.
// Codex forwards its app-server notifications (CodexAdapter::notificationReceived), which
// SessionHost projects; that and its browser-settings reload stay Codex-specific.
class ProviderAdapter : public QObject {
    Q_OBJECT

  public:
    using Callback = std::function<void(const QJsonObject&, const QString&)>;

    // Evaluated at the prompt write boundary, never on queue admission. A non-empty
    // result rejects the call before an owner reply can leave the daemon.
    using DispatchGuard = std::function<QString()>;

    using QObject::QObject;

    // The adapter name stored on a session: "codex", "claude", "cursor", "copilot" or
    // "antigravity".
    [[nodiscard]] virtual QString name() const = 0;
    [[nodiscard]] virtual bool isAvailable() const = 0;
    [[nodiscard]] virtual bool isReady() const = 0;
    [[nodiscard]] virtual QString executable() const = 0;
    // Shown when a session needs this provider and it is not installed.
    [[nodiscard]] virtual QString missingMessage() const = 0;
    [[nodiscard]] virtual bool supports(const QString& capability) const = 0;
    virtual void runtimeStatus(std::function<void(const compat::Runtime&)> callback) = 0;
    virtual void call(const QString& method, const QJsonObject& params, Callback callback,
                      DispatchGuard beforeDispatch = {}) = 0;
    virtual void configurationCatalog(Callback callback) = 0;
    virtual void respond(const QJsonValue& requestId, const QJsonObject& result) = 0;
    virtual void respondError(const QJsonValue& requestId, const QString& code,
                              const QString& message) = 0;
    virtual void stop() = 0;
    // Check again: look the CLI up now instead of after the discovery interval, so one that
    // was just installed is found by the same request.
    virtual void rediscoverExecutable() {}
    // Stop before the prompt write. A shared transport may need to drain a native
    // setup call before accepting another turn for the same conversation.
    virtual void cancelUndispatchedTurn(const QString&, const QString&) {}
    [[nodiscard]] virtual bool turnPreparationPending(const QString&) const { return false; }
    // Stop while a turn still starts. The daemon keeps that Stop for turn.started; a provider
    // that can already give up the start here does, so the prompt is never sent.
    virtual void stopStartingTurn(const QString&) {}
    // Release only a deleted conversation's dedicated transport. Shared adapters
    // have nothing to release; provider history cleanup remains a separate operation.
    virtual bool releaseSessionTransport(const QString&) { return true; }
    // The conversations whose dedicated process was started for a folder `within` accepts,
    // whichever folder the conversation works in now.
    [[nodiscard]] virtual QStringList
    sessionsStandingIn(const std::function<bool(const QString& folder)>&) const {
        return {};
    }
    // Ends one conversation's dedicated process between turns without holding the event loop.
    // `done` gets an empty text once the process has ended, otherwise why it still runs. A turn
    // that starts meanwhile releases the process itself, and the next one resumes its thread.
    virtual void closeIdleTransport(const QString&, std::function<void(const QString& kept)> done) {
        done({});
    }
    // Requires verified owned-transport drain and replacement MCP bootstrap.
    // Protocol load support or an adapter fixture alone cannot enable this.
    [[nodiscard]] virtual bool supportsManagedMutations() const { return false; }
    // ADR 2026-12-21-manual-compaction: whether this conversation's native thread takes a
    // compaction the user asks for. An ACP agent publishes its commands per session, so there the
    // answer is per thread too.
    [[nodiscard]] virtual bool compactSupported(const QString& /*sessionId*/,
                                                const QString& threadId) const {
        return !threadId.isEmpty() && supports(compat::capability::threadCompact);
    }

  signals:
    // Providers that emit normalized transcript events (Claude and ACP).
    void canonicalEvent(const QString& sessionId, const QString& type, const QJsonObject& payload);
    void requestReceived(const QJsonValue& requestId, const QString& method,
                         const QJsonObject& params);
    void stopped(const QString& reason);
    // compactSupported() may answer differently for this conversation now.
    void compactSupportChanged(const QString& sessionId);
};

} // namespace faifocode::daemon

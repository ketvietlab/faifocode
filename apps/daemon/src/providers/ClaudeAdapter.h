#pragma once

#include "providers/ProviderAdapter.h"
#include "providers/ProviderExecutable.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <functional>

class QProcess;
class QTimer;

namespace faifocode::daemon {

class ClaudeCredentials;

class ClaudeAdapter final : public ProviderAdapter {
    Q_OBJECT
    friend class ProviderStderrFloodTest;

  public:
    explicit ClaudeAdapter(const QString& executable = {}, QObject* parent = nullptr);
    ~ClaudeAdapter() override;

    [[nodiscard]] QString name() const override { return QStringLiteral("claude"); }
    [[nodiscard]] QString missingMessage() const override;
    [[nodiscard]] bool isAvailable() const override;
    // The bundled sidecar alone, which a dev build's agent updates copy.
    [[nodiscard]] static QString findBundledExecutable();
    // Looks the sidecar up again now, after an update replaced it.
    void rediscoverExecutable() { executable_.rediscoverNow(); }
    [[nodiscard]] bool isReady() const override;
    [[nodiscard]] QString executable() const override;

    void call(const QString& method, const QJsonObject& params, Callback callback,
              DispatchGuard beforeDispatch = {}) override;
    // The bundled sidecar: its staged SDK versions and the policy baseline capabilities.
    void runtimeStatus(std::function<void(const compat::Runtime&)> callback) override;
    [[nodiscard]] bool supports(const QString& capability) const override;
    void configurationCatalog(Callback callback) override;
    void respond(const QJsonValue& requestId, const QJsonObject& result) override;
    void respondError(const QJsonValue& requestId, const QString& code,
                      const QString& message) override;
    void stop() override;
    [[nodiscard]] bool supportsManagedMutations() const override { return true; }
    void setCredentials(ClaudeCredentials* credentials) { credentials_ = credentials; }

    [[nodiscard]] static QString missingSidecarMessage();
    [[nodiscard]] static QJsonArray modelCatalog();
    [[nodiscard]] static QJsonArray permissionProfiles();
    [[nodiscard]] static QString permissionMode(const QString& profile);

  signals:
    // The sidecar's provider.authentication source, when a query starts (#170).
    void authenticationObserved(const QString& source);

  private:
    struct QueuedCall final {
        QString method;
        QJsonObject params;
        Callback callback;
        DispatchGuard beforeDispatch;
    };

    void ensureStarted();
    void initialize();
    void sendCall(const QString& method, const QJsonObject& params, Callback callback,
                  DispatchGuard beforeDispatch = {});
    void sendObject(const QJsonObject& object);
    void consumeStdout();
    void consumeLine(const QByteArray& line);
    void failPending(const QString& reason);
    void setReady(bool ready);
    void noteUnexpectedStop();
    // The sidecar a dev build updated (AgentUpdatePlan.h) when there is one, else the bundled.
    [[nodiscard]] static QString findExecutable();
    [[nodiscard]] static QString findNode();
    [[nodiscard]] static bool sidecarLooksRunnable(const QString& indexPath);
    void configureProcess();

    ClaudeCredentials* credentials_{nullptr};
    ProviderExecutable executable_;
    QProcess* process_{nullptr};
    QByteArray stdoutBuffer_;
    QByteArray stderrBuffer_;
    QHash<quint64, Callback> pending_;
    QList<QueuedCall> queued_;
    quint64 nextRequestId_{1};
    bool starting_{false};
    bool ready_{false};
    bool stopping_{false};
    bool malformedOutput_{false};
    QTimer* restartTimer_{nullptr};
    QDeadlineTimer restartNotBefore_;
    QElapsedTimer readySince_;
    int restartDelayMs_{0};
};

} // namespace faifocode::daemon

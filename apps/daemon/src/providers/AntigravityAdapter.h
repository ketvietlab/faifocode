#pragma once

#include "providers/ProviderExecutable.h"
#include "providers/acp/AcpAdapter.h"
#include "providers/compat/ProviderVersionProbe.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QList>

class QProcess;
class QTimer;

namespace faifocode::daemon {

// The user-installed Google Antigravity CLI (`agy acp`). Sign-in stays with the CLI: FaifoCode
// never reads, copies or forwards its credentials, and starts the CLI itself, unmodified.
class AntigravityAdapter final : public AcpAdapter {
    Q_OBJECT
  public:
    explicit AntigravityAdapter(const QString& executable = {}, QObject* parent = nullptr);
    ~AntigravityAdapter() override;

    QString name() const override { return QStringLiteral("antigravity"); }
    QString executable() const override { return executable_.path(); }
    void rediscoverExecutable() override { executable_.rediscoverNow(); }
    QString missingMessage() const override { return missingExecutableMessage(); }
    bool isAvailable() const override;
    bool supports(const QString& capability) const override;
    void runtimeStatus(std::function<void(const compat::Runtime&)> done) override;
    void configurationCatalog(Callback done) override;
    void call(const QString& method, const QJsonObject& params, Callback done,
              DispatchGuard beforeDispatch = {}) override;

    [[nodiscard]] static QString findExecutable();
    [[nodiscard]] static QString missingExecutableMessage();
    [[nodiscard]] static QString notAuthenticatedMessage();
    [[nodiscard]] static QString installCommand();
    [[nodiscard]] static QString loginCommand() { return QStringLiteral("agy login"); }
    // Antigravity's own words for an exhausted quota or rate limit.
    [[nodiscard]] static bool looksLikeUsageLimit(const QString& message);
    [[nodiscard]] static bool looksLikeAuthError(const QString& message);
    // Provider output is untrusted; drop anything shaped like a Google key or token.
    [[nodiscard]] static QString safeExplanation(QString text);

  protected:
    AcpAdapter* createSessionWorker() override;
    void configureProcess() override;
    // A release below the manifest's minimum is not started (ADR 0015).
    void checkLaunch(std::function<void(const QString&)> done) override;
    QString initializationError(const QJsonObject& result) const override;
    QString responseError(const QJsonObject& error) override;
    QString processFailure(const QString& fallback, std::optional<int> exitCode) override;
    QString sessionError(const QString& error) const override;
    QString compactCommand() const override { return QStringLiteral("compact"); }
    QString turnFailureMessage(const QString& error) const override;
    int requestTimeoutMs(const QString& method) const override;
    void prepareSessionModel(const QString& sessionId, const QString& model,
                             const QJsonObject& result, Callback done) override;
    QString sessionPermissionMode(const QString& profile) const override;
    void stopAuxiliaryProcesses() override;
    void resetProviderState() override;

  private:
    void listModels(Callback done);
    void finishModelList(const QJsonArray& models, const QString& error);
    // `agy usage --json` (no quota) for the sessions that started or ended a turn, reported to
    // each as usage.limits. One read at a time; a fresh result is reused for a short while.
    void refreshUsage(const QString& sessionId);
    void finishUsage(const QJsonArray& limits);
    ProviderExecutable executable_;
    compat::ProviderVersionProbe* versionProbe_{nullptr};
    QHash<QString, QString> effortBySession_;
    QJsonArray cachedModels_;
    QDateTime modelsFetchedAt_;
    QProcess* modelProcess_{nullptr};
    QTimer* modelTimer_{nullptr};
    QList<Callback> modelWaiters_;
    // Session workers forward their events here; only this adapter reads usage.
    bool readsUsage_{true};
    QProcess* usageProcess_{nullptr};
    QTimer* usageTimer_{nullptr};
    QStringList usageWaiters_;
    QJsonArray cachedUsage_;
    QDateTime usageFetchedAt_;
};

} // namespace faifocode::daemon

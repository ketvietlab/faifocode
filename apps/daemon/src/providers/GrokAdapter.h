#pragma once

#include "providers/GrokCatalog.h"
#include "providers/ProviderExecutable.h"
#include "providers/acp/AcpAdapter.h"
#include "providers/compat/ProviderVersionProbe.h"

#include <QHash>

namespace faifocode::daemon {

// The user-installed xAI Grok Build CLI over ACP (ADR 2026-12-25-grok-build-provider). Sign-in
// stays with the CLI: FaifoCode never reads, copies or forwards its credentials, never passes
// `--trust` and always disables the CLI's self-update.
class GrokAdapter final : public AcpAdapter {
    Q_OBJECT
  public:
    explicit GrokAdapter(const QString& executable = {}, QObject* parent = nullptr);
    ~GrokAdapter() override;

    QString name() const override { return QStringLiteral("grok"); }
    QString executable() const override { return executable_.path(); }
    // Check again: the user may have installed, updated or signed in since.
    void rediscoverExecutable() override;
    QString missingMessage() const override;
    bool isAvailable() const override { return !executable().isEmpty(); }
    bool supports(const QString& capability) const override;
    // A resumed session was tried with a replaced MCP server in a new process.
    bool supportsManagedMutations() const override { return true; }
    void runtimeStatus(std::function<void(const compat::Runtime&)> done) override;
    // `ready` or `signed_out` as of the last runtimeStatus(), empty when not known.
    [[nodiscard]] QString signInState() const;
    [[nodiscard]] QString signInAccount() const;
    void configurationCatalog(Callback done) override;
    void call(const QString& method, const QJsonObject& params, Callback done,
              DispatchGuard beforeDispatch = {}) override;

    [[nodiscard]] static QString findExecutable();

  protected:
    AcpAdapter* createSessionWorker() override;
    void configureProcess() override;
    void checkLaunch(std::function<void(const QString&)> done) override;
    bool strictPermissionRequests() const override { return true; }
    // Full access: Grok Build still asks, and the host answers once per request.
    bool autoApprovePermission(const QString& sessionId, const QJsonObject&) const override {
        return permissionBySession_.value(sessionId) == QStringLiteral("danger-full-access");
    }
    QString initializationError(const QJsonObject& result) const override;
    bool recoverSession(std::function<void(bool retry)> done) override;
    QString responseError(const QJsonObject& error) override;
    QString processFailure(const QString& fallback, std::optional<int> exitCode) override;
    QString sessionError(const QString& error) const override;
    QString compactCommand() const override { return QStringLiteral("compact"); }
    QString turnFailureMessage(const QString& error) const override { return sessionError(error); }
    int requestTimeoutMs(const QString& method) const override;
    void prepareSessionModel(const QString& sessionId, const QString& model,
                             const QJsonObject& result, Callback done) override;
    void handleExtensionNotification(const QString& method, const QJsonObject& params) override;
    void stopAuxiliaryProcesses() override;
    void resetProviderState() override;

  private:
    void listModels(Callback done);
    void setSignInRefused(bool refused);

    ProviderExecutable executable_;
    compat::ProviderVersionProbe* versionProbe_;
    GrokProbe* probe_;
    QHash<QString, QString> effortBySession_;
    // From this process's initialize: how Grok Build would sign in.
    mutable QString authMethod_;
    // The last request was refused for want of a sign-in. A session worker reports it to the
    // adapter that owns it; only a completed turn, `authenticate` or Check again takes it back.
    bool authenticationRefused_{false};
    // A process from before Check again may still hold the refused sign-in.
    bool restartBeforeNextTurn_{false};
};

} // namespace faifocode::daemon

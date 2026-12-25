#include "providers/CopilotAdapter.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>

namespace faifocode::daemon {
namespace {
QString safeExplanation(QString text) {
    // Provider output is untrusted. Never journal credentials echoed by a CLI diagnostic.
    for (const auto* key : {"COPILOT_GITHUB_TOKEN", "GH_TOKEN", "GITHUB_TOKEN"}) {
        const QString token = qEnvironmentVariable(key);
        if (!token.isEmpty())
            text.replace(token, QStringLiteral("[redacted]"));
    }
    text.replace(QRegularExpression(QStringLiteral("(?:gh[pousr]_|github_pat_)[A-Za-z0-9_]+")),
                 QStringLiteral("[redacted]"));
    text.replace(QRegularExpression(QStringLiteral("(?i)(authorization\\s*[:=]\\s*)[^\\r\\n]+")),
                 QStringLiteral("\\1[redacted]"));
    text.remove(QRegularExpression(QStringLiteral("[\\x00-\\x08\\x0b\\x0c\\x0e-\\x1f\\x7f]")));
    return text.left(2000).trimmed();
}
} // namespace

struct CopilotAdapter::ManagedMcpFile final {
    QFile file{QDir::tempPath() + "/faifocode-copilot-mcp-" +
               QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json"};
    bool owned{false};
    ~ManagedMcpFile() {
        if (owned) {
            file.close();
            file.remove();
        }
    }
    QString fileName() const { return file.fileName(); }
    bool write(const QByteArray& data) {
        // Creation-time permissions also construct Windows ACLs. A later chmod
        // via setPermissions() alone does not restrict NTFS ACL inheritance.
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly,
                       QFileDevice::ReadOwner | QFileDevice::WriteOwner))
            return false;
        owned = true;
        const bool written = file.write(data) == data.size() && file.flush();
        file.close();
        return written;
    }
};

CopilotAdapter::CopilotAdapter(const QString& executable, QObject* parent)
    : AcpAdapter(QStringLiteral("GitHub Copilot"), parent), explicitPath_(executable),
      catalog_(new CopilotCatalog(this)) {
    auto environment = process_->processEnvironment();
    copilot_cli::disableSelfUpdate(environment);
    process_->setProcessEnvironment(environment);
    versionProbe_ = new compat::ProviderVersionProbe(
        compat::policy(QStringLiteral("copilot")),
        [](const QString& executable) {
            const auto context = copilot_cli::systemDiscoveryContext();
            const auto invocation =
                copilot_cli::versionInvocation(executable, context.platform, context.environment);
            return compat::ProviderVersionProbe::Invocation{
                invocation.program, invocation.arguments, invocation.nativeArguments,
                &copilot_cli::disableSelfUpdate, invocation.error};
        },
        this);
    refreshDiscovery();
}

CopilotAdapter::~CopilotAdapter() {
    pending_.clear();
    queued_.clear();
    stop();
}

void CopilotAdapter::refreshDiscovery() const {
    if (lastDiscovery_.isValid() && lastDiscovery_.elapsed() < 2000)
        return;
    discovery_ = copilot_cli::findExecutable(explicitPath_, copilot_cli::systemDiscoveryContext());
    lastDiscovery_.restart();
}

QString CopilotAdapter::executable() const {
    refreshDiscovery();
    return discovery_.executable;
}
bool CopilotAdapter::isAvailable() const { return !executable().isEmpty(); }
QString CopilotAdapter::missingMessage() const {
    refreshDiscovery();
    return discovery_.error.isEmpty() ? copilot_cli::missingExecutableMessage() : discovery_.error;
}

bool CopilotAdapter::supports(const QString& capability) const {
    if (narrowing_.removed(capability))
        return false;
    if (capability == compat::capability::turnInterrupt)
        return true;
    return ready_ && (capability == compat::capability::images ||
                      capability == compat::capability::threadResume);
}

void CopilotAdapter::runtimeStatus(std::function<void(const compat::Runtime&)> done) {
    // The capabilities are what ACP negotiated, not the manifest dialect's.
    QStringList capabilities;
    for (const auto capability : {compat::capability::turnInterrupt,
                                  compat::capability::threadResume, compat::capability::images})
        if (supports(QString(capability)))
            capabilities.append(QString(capability));
    if (!isAvailable()) {
        auto runtime = compat::missing(versionProbe_->policy());
        runtime.message = missingMessage();
        runtime.capabilities = capabilities;
        done(runtime);
        return;
    }
    versionProbe_->check(executable(),
                         [done = std::move(done), capabilities](const compat::Runtime& probed) {
                             auto runtime = probed;
                             runtime.capabilities = capabilities;
                             done(runtime);
                         });
}

void CopilotAdapter::configurationCatalog(Callback done) {
    catalog_->get(
        executable(), [done = std::move(done)](const QJsonObject& result, const QString& error) {
            done({{QStringLiteral("catalog"), result.value(QStringLiteral("data"))}}, error);
        });
}

void CopilotAdapter::call(const QString& method, const QJsonObject& params, Callback done,
                          DispatchGuard beforeDispatch) {
    if (routeIsolatedCall(method, params, done, beforeDispatch))
        return;
    if (method == QStringLiteral("model/list")) {
        catalog_->get(executable(), std::move(done));
        return;
    }
    if (method == QStringLiteral("turn/start")) {
        const auto error = prepareManagedMcpLaunch(params);
        if (!error.isEmpty()) {
            done({}, error);
            return;
        }
    }
    if (authenticationFailed_) {
        stop();
        authenticationFailed_ = false;
    }
    AcpAdapter::call(method, params, std::move(done), std::move(beforeDispatch));
}

QString CopilotAdapter::prepareManagedMcpLaunch(const QJsonObject& params) {
    const auto server = params.value("agentMcpServer").toObject();
    if (params.value("managedTransportEpoch").toString().isEmpty() || server.isEmpty())
        return {};
    if (process_->state() != QProcess::NotRunning) {
        if (server != managedMcpBootstrap_)
            return "mutation_refresh_unavailable: Copilot MCP launch context cannot change.";
        return {};
    }
    // Installed 1.0.112 discovers process-level MCP configuration before a prompt.
    // A session/new ACK alone did not initialize its request-injected stdio peer.
    // Keep credentials out of argv and retain one immutable file per owned worker.
    QJsonObject environment;
    for (const auto& value : server.value("env").toArray()) {
        const auto entry = value.toObject();
        environment.insert(entry.value("name").toString(), entry.value("value"));
    }
    const auto name = server.value("name").toString();
    if (name != "faifocode_agents" || server.value("command").toString().isEmpty())
        return "mutation_refresh_unavailable: Invalid Copilot managed MCP bootstrap.";
    const QJsonObject launch{{"command", server.value("command")},
                             {"args", server.value("args")},
                             {"env", environment},
                             {"tools", QJsonArray{"*"}}};
    const auto data = QJsonDocument(QJsonObject{{"mcpServers", QJsonObject{{name, launch}}}})
                          .toJson(QJsonDocument::Compact);
    auto file = std::make_unique<ManagedMcpFile>();
    if (!file->write(data))
        return "mutation_refresh_unavailable: Unable to prepare private Copilot MCP configuration.";
    managedMcpBootstrap_ = server;
    managedMcpFile_ = std::move(file);
    return {};
}

AcpAdapter* CopilotAdapter::createSessionWorker() { return new CopilotAdapter(executable()); }

QJsonArray CopilotAdapter::sessionMcpServers(const QJsonArray& servers) const {
    if (!managedMcpFile_)
        return servers;
    QJsonArray result;
    for (const auto& server : servers)
        if (server.toObject().value("name") != "faifocode_agents")
            result.append(server);
    return result;
}

void CopilotAdapter::checkLaunch(std::function<void(const QString&)> done) {
    const auto context = copilot_cli::systemDiscoveryContext();
    const auto invocation =
        copilot_cli::processInvocation(executable(), context.platform, context.environment,
                                       managedMcpFile_ ? managedMcpFile_->fileName() : QString{});
    if (!invocation.error.isEmpty()) {
        done(invocation.error);
        return;
    }
    versionProbe_->check(executable(), [done = std::move(done)](const compat::Runtime& runtime) {
        done(runtime.blocksLaunch() ? runtime.message : QString{});
    });
}

void CopilotAdapter::configureProcess() {
    const auto context = copilot_cli::systemDiscoveryContext();
    const auto invocation =
        copilot_cli::processInvocation(executable(), context.platform, context.environment,
                                       managedMcpFile_ ? managedMcpFile_->fileName() : QString{});
    process_->setProgram(invocation.program);
    process_->setArguments(invocation.arguments);
#ifdef Q_OS_WIN
    process_->setNativeArguments(invocation.nativeArguments);
#endif
}

void CopilotAdapter::authenticationFailed() {
    authenticationFailed_ = true;
    const auto failedProcess = process_->processId();
    QTimer::singleShot(0, this, [this, failedProcess] {
        if (authenticationFailed_ && process_->processId() == failedProcess)
            stop();
    });
}

QString CopilotAdapter::initializationError(const QJsonObject& result) const {
    return result.value(QStringLiteral("protocolVersion")).toInt(-1) == 1
               ? QString{}
               : QStringLiteral("GitHub Copilot requires ACP protocol version 1. Update Copilot "
                                "CLI and retry.");
}

QString CopilotAdapter::responseError(const QJsonObject& error) {
    const QString guidance = copilot_cli::authenticationGuidance({error, {}, std::nullopt});
    if (!guidance.isEmpty()) {
        authenticationFailed();
        return guidance;
    }
    QString explanation = error.value(QStringLiteral("message")).toString();
    if (explanation.isEmpty())
        explanation = error.value(QStringLiteral("data"))
                          .toObject()
                          .value(QStringLiteral("message"))
                          .toString();
    explanation = safeExplanation(explanation);
    return explanation.isEmpty() ? QStringLiteral("GitHub Copilot request failed.") : explanation;
}

QString CopilotAdapter::processFailure(const QString& fallback, std::optional<int> exitCode) {
    if (authenticationFailed_)
        return copilot_cli::notAuthenticatedMessage();
    const auto guidance =
        copilot_cli::authenticationGuidance({{}, QString::fromUtf8(stderrBuffer_), exitCode});
    if (!guidance.isEmpty()) {
        authenticationFailed_ = true;
        return guidance;
    }
    return safeExplanation(fallback);
}

QString CopilotAdapter::sessionError(const QString& error) const {
    if (authenticationFailed_)
        return copilot_cli::notAuthenticatedMessage();
    const auto guidance = copilot_cli::authenticationGuidance(
        {{{QStringLiteral("message"), error}}, {}, std::nullopt});
    return guidance.isEmpty() ? safeExplanation(error) : guidance;
}
QString CopilotAdapter::turnFailureMessage(const QString& error) const {
    return sessionError(error);
}

int CopilotAdapter::requestTimeoutMs(const QString& method) const {
    // A prompt may legitimately stream or wait for human approval indefinitely.
    // Killing this shared worker on a wall-clock turn deadline would disrupt other sessions.
    if (method == QStringLiteral("session/prompt"))
        return 0;
    // Cold MCP workers can take longer than the initial protocol handshake.
    if (method == QStringLiteral("session/new") || method == QStringLiteral("session/load"))
        return 120 * 1000;
    return 30 * 1000;
}
} // namespace faifocode::daemon

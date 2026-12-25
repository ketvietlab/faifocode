#include "providers/AntigravityAdapter.h"

#include "providers/AntigravityCatalog.h"
#include "providers/ProgramLaunch.h"
#include "providers/compat/ProviderCapabilities.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#if defined(Q_OS_WIN)
#include <qt_windows.h>
#endif

#include <utility>

namespace faifocode::daemon {
namespace {
constexpr qsizetype maximumModelListBytes = 256 * 1024;
constexpr int modelListTimeoutMs = 30 * 1000;
constexpr qint64 modelListCacheSeconds = 10 * 60;
// A turn that starts and ends within this reuses the read made when it started.
constexpr qint64 usageCacheMs = 20 * 1000;
// ACP's "Authentication required" error (the CLI asks for `agy login`).
constexpr int authenticationRequiredCode = -32000;

void configureHiddenProcess(QProcess* process) {
#if defined(Q_OS_WIN)
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments* arguments) { arguments->flags |= CREATE_NO_WINDOW; });
#else
    Q_UNUSED(process);
#endif
}

// The CLI replaces itself in the background while it runs. The processes FaifoCode starts leave
// it alone; the user's own `agy` and settings are untouched.
void disableSelfUpdate(QProcessEnvironment& environment) {
    environment.insert(QStringLiteral("AGY_CLI_DISABLE_AUTO_UPDATE"), QStringLiteral("true"));
}

// For every `agy` process FaifoCode starts: it reads their output.
QProcessEnvironment commandEnvironment() {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    environment.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    disableSelfUpdate(environment);
    return environment;
}

bool looksRunnable(const QFileInfo& info) {
    return info.exists() && info.isFile() && info.isExecutable();
}

QString errorText(const QJsonObject& error) {
    QString text = error.value(QStringLiteral("message")).toString();
    const QJsonValue data = error.value(QStringLiteral("data"));
    const QString detail = data.isString()
                               ? data.toString()
                               : data.toObject().value(QStringLiteral("message")).toString();
    if (!detail.isEmpty() && !text.contains(detail))
        text = text.isEmpty() ? detail : text + QStringLiteral(": ") + detail;
    return text;
}
} // namespace

AntigravityAdapter::AntigravityAdapter(const QString& executable, QObject* parent)
    : AcpAdapter(QStringLiteral("Google Antigravity"), parent),
      executable_(executable, &findExecutable) {
    modelTimer_ = new QTimer(this);
    modelTimer_->setSingleShot(true);
    connect(modelTimer_, &QTimer::timeout, this, [this] {
        if (modelProcess_ != nullptr)
            modelProcess_->kill();
    });
    usageTimer_ = new QTimer(this);
    usageTimer_->setSingleShot(true);
    connect(usageTimer_, &QTimer::timeout, this, [this] {
        if (usageProcess_ != nullptr)
            usageProcess_->kill();
    });
    // A turn spends the account's quota: read what is left once it ends.
    connect(this, &ProviderAdapter::canonicalEvent, this,
            [this](const QString& sessionId, const QString& type, const QJsonObject&) {
                if (readsUsage_ && type == QStringLiteral("turn.completed"))
                    refreshUsage(sessionId);
            });
    process_->setProcessEnvironment(commandEnvironment());
    versionProbe_ = new compat::ProviderVersionProbe(
        compat::policy(QStringLiteral("antigravity")),
        [](const QString& executable) {
            return compat::ProviderVersionProbe::Invocation{
                executable, {QStringLiteral("--version")}, {}, &disableSelfUpdate};
        },
        this);
}

AntigravityAdapter::~AntigravityAdapter() {
    // As for the other ACP adapters: the owner's callbacks may already be gone at shutdown.
    pending_.clear();
    queued_.clear();
    modelWaiters_.clear();
    stop();
}

QString AntigravityAdapter::findExecutable() {
    const QString fromEnv = qEnvironmentVariable("FAIFOCODE_ANTIGRAVITY_CLI");
    if (!fromEnv.isEmpty()) {
        const QFileInfo info(fromEnv);
        if (looksRunnable(info))
            return info.absoluteFilePath();
    }
    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("agy"));
    if (!fromPath.isEmpty())
        return fromPath;
    // The official installer puts `agy` in ~/.local/bin (%LOCALAPPDATA%\agy\bin on Windows),
    // which an app started from the Dock, the Start menu or a service manager usually does not
    // have on PATH.
    QStringList candidates;
#if defined(Q_OS_WIN)
    candidates.append(QDir::home().filePath(QStringLiteral(".local/bin/agy.exe")));
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        candidates.append(QDir(localAppData).filePath(QStringLiteral("agy/bin/agy.exe")));
        candidates.append(QDir(localAppData).filePath(QStringLiteral("Programs/agy/agy.exe")));
    }
#else
    candidates.append(QDir::home().filePath(QStringLiteral(".local/bin/agy")));
    candidates.append(QStringLiteral("/opt/homebrew/bin/agy"));
    candidates.append(QStringLiteral("/usr/local/bin/agy"));
#endif
    for (const QString& candidate : candidates) {
        const QFileInfo info(candidate);
        if (looksRunnable(info))
            return info.absoluteFilePath();
    }
    return {};
}

QString AntigravityAdapter::installCommand() {
#if defined(Q_OS_WIN)
    return QStringLiteral("irm https://antigravity.google/cli/install.ps1 | iex");
#else
    return QStringLiteral("curl -fsSL https://antigravity.google/cli/install.sh | bash");
#endif
}

QString AntigravityAdapter::missingExecutableMessage() {
    return QStringLiteral("Google Antigravity CLI was not found. Install it with `%1` (the "
                          "installer takes no version: you get the latest release), then retry.")
        .arg(installCommand());
}

QString AntigravityAdapter::notAuthenticatedMessage() {
    return QStringLiteral("Google Antigravity CLI needs sign-in. Run `agy login` in a terminal, "
                          "then retry.");
}

bool AntigravityAdapter::looksLikeAuthError(const QString& message) {
    static const QRegularExpression pattern(
        QStringLiteral(
            R"(authentication required|needs sign-in|not (?:signed|logged) in|unauthenticated|)"
            R"(please (?:run )?`?agy login|invalid_grant|credentials? (?:have |has )?expired)"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(message).hasMatch();
}

bool AntigravityAdapter::looksLikeUsageLimit(const QString& message) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(resource_exhausted|quota (?:exceeded|exhausted|reached)|out of credits|)"
                       R"(usage limit|rate limit(?:ed)?|weekly limit|too many requests)"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(message).hasMatch();
}

QString AntigravityAdapter::safeExplanation(QString text) {
    for (const auto* key : {"GEMINI_API_KEY", "GOOGLE_API_KEY", "GOOGLE_CLOUD_ACCESS_TOKEN"}) {
        const QString value = qEnvironmentVariable(key);
        if (value.size() >= 8)
            text.replace(value, QStringLiteral("[redacted]"));
    }
    // Google API keys, OAuth access and refresh tokens.
    text.replace(QRegularExpression(QStringLiteral(R"(AIza[0-9A-Za-z_\-]{30,})")),
                 QStringLiteral("[redacted]"));
    text.replace(QRegularExpression(QStringLiteral(R"(ya29\.[0-9A-Za-z_\-.]+)")),
                 QStringLiteral("[redacted]"));
    text.replace(QRegularExpression(QStringLiteral(R"(1//[0-9A-Za-z_\-]{20,})")),
                 QStringLiteral("[redacted]"));
    text.replace(QRegularExpression(QStringLiteral("(?i)(authorization\\s*[:=]\\s*)[^\\r\\n]+")),
                 QStringLiteral("\\1[redacted]"));
    text.remove(QRegularExpression(QStringLiteral("[\\x00-\\x08\\x0b\\x0c\\x0e-\\x1f\\x7f]")));
    return text.left(2000).trimmed();
}

bool AntigravityAdapter::isAvailable() const {
    const QString path = executable_.path();
    return !path.isEmpty() && looksRunnable(QFileInfo(path));
}

bool AntigravityAdapter::supports(const QString& capability) const {
    if (narrowing_.removed(capability))
        return false;
    if (capability == compat::capability::turnInterrupt)
        return true;
    return ready_ && (capability == compat::capability::images ||
                      capability == compat::capability::threadResume);
}

void AntigravityAdapter::runtimeStatus(std::function<void(const compat::Runtime&)> done) {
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

void AntigravityAdapter::checkLaunch(std::function<void(const QString&)> done) {
    if (!isAvailable()) {
        done(missingMessage());
        return;
    }
    versionProbe_->check(executable(), [done = std::move(done)](const compat::Runtime& runtime) {
        done(runtime.blocksLaunch() ? runtime.message : QString{});
    });
}

void AntigravityAdapter::configurationCatalog(Callback done) {
    listModels([done = std::move(done)](const QJsonObject& result, const QString& error) {
        done({{QStringLiteral("catalog"), result.value(QStringLiteral("data"))}}, error);
    });
}

void AntigravityAdapter::call(const QString& method, const QJsonObject& params, Callback done,
                              DispatchGuard beforeDispatch) {
    if (method == QStringLiteral("turn/start") && readsUsage_ && isAvailable()) {
        // A release below the minimum is not started, for its limits either.
        const QString sessionId = params.value(QStringLiteral("sessionId")).toString();
        versionProbe_->check(executable(), [this, sessionId](const compat::Runtime& runtime) {
            if (!runtime.blocksLaunch())
                refreshUsage(sessionId);
        });
    }
    if (routeIsolatedCall(method, params, done, beforeDispatch))
        return;
    if (method == QStringLiteral("model/list")) {
        listModels(std::move(done));
        return;
    }
    if (method == QStringLiteral("turn/start")) {
        if (!isAvailable()) {
            done({}, missingMessage());
            return;
        }
        effortBySession_.insert(params.value(QStringLiteral("sessionId")).toString(),
                                params.value(QStringLiteral("effort")).toString());
    }
    AcpAdapter::call(method, params, std::move(done), std::move(beforeDispatch));
}

AcpAdapter* AntigravityAdapter::createSessionWorker() {
    auto* worker = new AntigravityAdapter(executable());
    worker->cachedModels_ = cachedModels_;
    worker->modelsFetchedAt_ = modelsFetchedAt_;
    worker->effortBySession_ = effortBySession_;
    worker->readsUsage_ = false;
    return worker;
}

void AntigravityAdapter::configureProcess() {
    // The CLI as Google ships it, through its supported ACP entry point.
    process_->setProgram(executable());
    process_->setArguments({QStringLiteral("acp")});
}

QString AntigravityAdapter::initializationError(const QJsonObject& result) const {
    return result.value(QStringLiteral("protocolVersion")).toInt(-1) == 1
               ? QString{}
               : QStringLiteral("Google Antigravity requires ACP protocol version 1. Run "
                                "`agy update` and retry.");
}

QString AntigravityAdapter::responseError(const QJsonObject& error) {
    const QString text = errorText(error);
    // -32000 is also JSON-RPC's generic server error: only its sign-in wording counts.
    if (looksLikeAuthError(text) ||
        (error.value(QStringLiteral("code")).toInt() == authenticationRequiredCode &&
         text.contains(QStringLiteral("auth"), Qt::CaseInsensitive)))
        return notAuthenticatedMessage();
    const QString explanation = safeExplanation(text);
    if (looksLikeUsageLimit(explanation))
        return QStringLiteral("Google Antigravity usage limit reached: %1").arg(explanation);
    return explanation.isEmpty() ? QStringLiteral("Google Antigravity request failed.")
                                 : explanation;
}

QString AntigravityAdapter::processFailure(const QString& fallback, std::optional<int>) {
    const QString stderrText = QString::fromUtf8(stderrBuffer_);
    if (looksLikeAuthError(stderrText) || looksLikeAuthError(fallback))
        return notAuthenticatedMessage();
    return safeExplanation(fallback);
}

QString AntigravityAdapter::sessionError(const QString& error) const {
    if (looksLikeAuthError(error))
        return notAuthenticatedMessage();
    const QString explanation = safeExplanation(error);
    if (looksLikeUsageLimit(explanation) &&
        !explanation.startsWith(QStringLiteral("Google Antigravity usage limit reached")))
        return QStringLiteral("Google Antigravity usage limit reached: %1").arg(explanation);
    return explanation;
}

QString AntigravityAdapter::turnFailureMessage(const QString& error) const {
    return sessionError(error);
}

int AntigravityAdapter::requestTimeoutMs(const QString& method) const {
    // A prompt may stream or wait for an approval for as long as it takes.
    if (method == QStringLiteral("session/prompt"))
        return 0;
    // Starting the session also starts the MCP servers FaifoCode passes.
    if (method == QStringLiteral("session/new") || method == QStringLiteral("session/load"))
        return 120 * 1000;
    return 30 * 1000;
}

void AntigravityAdapter::prepareSessionModel(const QString& sessionId, const QString& model,
                                             const QJsonObject& result, Callback done) {
    const QString effort = effortBySession_.value(faifocodeByAcp_.value(sessionId));
    const auto selection = antigravity_catalog::selection(model, effort, result);
    if (!selection.error.isEmpty()) {
        done({}, selection.error);
        return;
    }
    applyConfigOptions(sessionId, selection.options, [done = std::move(done)] { done({}, {}); });
}

QString AntigravityAdapter::sessionPermissionMode(const QString& profile) const {
    return antigravity_catalog::permissionMode(profile);
}

void AntigravityAdapter::stopAuxiliaryProcesses() {
    modelTimer_->stop();
    if (modelProcess_ != nullptr && modelProcess_->state() != QProcess::NotRunning) {
        modelProcess_->kill();
        modelProcess_->waitForFinished(500);
    }
    finishModelList(antigravity_catalog::fallback(), {});
    usageTimer_->stop();
    if (usageProcess_ != nullptr && usageProcess_->state() != QProcess::NotRunning) {
        usageProcess_->kill();
        usageProcess_->waitForFinished(500);
    }
    usageProcess_ = nullptr;
    usageWaiters_.clear();
}

void AntigravityAdapter::resetProviderState() { effortBySession_.clear(); }

void AntigravityAdapter::listModels(Callback done) {
    if (!cachedModels_.isEmpty() && modelsFetchedAt_.isValid() &&
        modelsFetchedAt_.secsTo(QDateTime::currentDateTimeUtc()) < modelListCacheSeconds) {
        done({{QStringLiteral("data"), cachedModels_}}, {});
        return;
    }
    modelWaiters_.append(std::move(done));
    if (modelProcess_ != nullptr)
        return;
    if (!isAvailable() || !isProgramImage(executable())) {
        finishModelList({}, {});
        return;
    }
    auto* process = new QProcess(this);
    modelProcess_ = process;
    process->setProcessChannelMode(QProcess::SeparateChannels);
    configureHiddenProcess(process);
    process->setProcessEnvironment(commandEnvironment());
    process->setProgram(executable());
    process->setArguments({QStringLiteral("models")});
    auto output = std::make_shared<QByteArray>();
    connect(process, &QProcess::started, process, &QProcess::closeWriteChannel);
    connect(process, &QProcess::readyReadStandardOutput, this, [process, output] {
        output->append(process->readAllStandardOutput());
        if (output->size() > maximumModelListBytes) {
            output->clear();
            process->kill();
        }
    });
    connect(process, &QProcess::readyReadStandardError, process,
            [process] { process->readAllStandardError(); });
    connect(process, &QProcess::finished, this,
            [this, process, output](int exitCode, QProcess::ExitStatus status) {
                if (modelProcess_ != process)
                    return;
                modelTimer_->stop();
                modelProcess_ = nullptr;
                process->deleteLater();
                output->append(process->readAllStandardOutput());
                const QJsonArray models =
                    status == QProcess::NormalExit && exitCode == 0
                        ? antigravity_catalog::parseModelList(QString::fromUtf8(*output))
                        : QJsonArray{};
                if (!models.isEmpty()) {
                    cachedModels_ = models;
                    modelsFetchedAt_ = QDateTime::currentDateTimeUtc();
                }
                finishModelList(models, {});
            });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || modelProcess_ != process)
            return;
        modelTimer_->stop();
        modelProcess_ = nullptr;
        process->deleteLater();
        finishModelList({}, {});
    });
    modelTimer_->start(modelListTimeoutMs);
    process->start();
}

void AntigravityAdapter::finishModelList(const QJsonArray& models, const QString& error) {
    // A CLI that cannot list models (signed out, offline) still runs on its default model.
    const QJsonArray data = !models.isEmpty()          ? models
                            : !cachedModels_.isEmpty() ? cachedModels_
                            : isAvailable()            ? antigravity_catalog::fallback()
                                                       : QJsonArray{};
    const QList<Callback> waiters = std::exchange(modelWaiters_, {});
    for (const Callback& waiter : waiters)
        waiter({{QStringLiteral("data"), data}}, error);
}

void AntigravityAdapter::refreshUsage(const QString& sessionId) {
    if (sessionId.isEmpty())
        return;
    if (!cachedUsage_.isEmpty() && usageFetchedAt_.isValid() &&
        usageFetchedAt_.msecsTo(QDateTime::currentDateTimeUtc()) < usageCacheMs) {
        emit canonicalEvent(sessionId, QStringLiteral("usage.limits"),
                            {{QStringLiteral("limits"), cachedUsage_}});
        return;
    }
    if (!usageWaiters_.contains(sessionId))
        usageWaiters_.append(sessionId);
    if (usageProcess_ != nullptr || !isAvailable())
        return;
    auto* process = new QProcess(this);
    usageProcess_ = process;
    process->setProcessChannelMode(QProcess::SeparateChannels);
    configureHiddenProcess(process);
    process->setProcessEnvironment(commandEnvironment());
    process->setProgram(executable());
    process->setArguments({QStringLiteral("usage"), QStringLiteral("--json")});
    auto output = std::make_shared<QByteArray>();
    connect(process, &QProcess::started, process, &QProcess::closeWriteChannel);
    connect(process, &QProcess::readyReadStandardOutput, this, [process, output] {
        output->append(process->readAllStandardOutput());
        if (output->size() > maximumModelListBytes) {
            output->clear();
            process->kill();
        }
    });
    connect(process, &QProcess::readyReadStandardError, process,
            [process] { process->readAllStandardError(); });
    connect(process, &QProcess::finished, this,
            [this, process, output](int exitCode, QProcess::ExitStatus status) {
                if (usageProcess_ != process)
                    return;
                usageTimer_->stop();
                usageProcess_ = nullptr;
                process->deleteLater();
                output->append(process->readAllStandardOutput());
                finishUsage(status == QProcess::NormalExit && exitCode == 0
                                ? antigravity_catalog::usageLimits(*output)
                                : QJsonArray{});
            });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || usageProcess_ != process)
            return;
        usageTimer_->stop();
        usageProcess_ = nullptr;
        process->deleteLater();
        finishUsage({});
    });
    usageTimer_->start(modelListTimeoutMs);
    process->start();
}

void AntigravityAdapter::finishUsage(const QJsonArray& limits) {
    // Nothing read (signed out, offline, an older CLI): the sessions keep what they showed.
    const QStringList sessions = std::exchange(usageWaiters_, {});
    if (limits.isEmpty())
        return;
    cachedUsage_ = limits;
    usageFetchedAt_ = QDateTime::currentDateTimeUtc();
    for (const QString& sessionId : sessions)
        emit canonicalEvent(sessionId, QStringLiteral("usage.limits"),
                            {{QStringLiteral("limits"), limits}});
}

} // namespace faifocode::daemon

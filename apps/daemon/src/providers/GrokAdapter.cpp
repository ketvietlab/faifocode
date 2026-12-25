#include "providers/GrokAdapter.h"

#include "providers/GrokCli.h"
#include "providers/compat/ProviderCapabilities.h"

#include <QProcess>
#include <QProcessEnvironment>

namespace faifocode::daemon {
namespace {
// ACP codes as Grok Build 1.0.116 answers them.
constexpr int authenticationRequired = -32000;
constexpr int rateLimited = -32003;
} // namespace

GrokAdapter::GrokAdapter(const QString& executable, QObject* parent)
    : AcpAdapter(QStringLiteral("Grok Build"), parent),
      executable_(executable, &GrokAdapter::findExecutable),
      versionProbe_(new compat::ProviderVersionProbe(
          compat::policy(QStringLiteral("grok")),
          [](const QString& path) {
              const auto invocation =
                  grok_cli::processInvocation(path, grok_cli::versionArguments());
              return compat::ProviderVersionProbe::Invocation{invocation.program,
                                                              invocation.arguments};
          },
          this)),
      probe_(new GrokProbe(this)) {
    // A turn that worked proves the sign-in; a probe cannot tell an expired token from a good one.
    connect(this, &ProviderAdapter::canonicalEvent, this,
            [this](const QString&, const QString& type, const QJsonObject& payload) {
                if (type == QStringLiteral("turn.completed") &&
                    payload.value(QStringLiteral("status")) == QStringLiteral("completed"))
                    authenticationRefused_ = false;
            });
}

GrokAdapter::~GrokAdapter() {
    pending_.clear();
    queued_.clear();
    stop();
}

QString GrokAdapter::findExecutable() {
    return grok_cli::findExecutable({}, grok_cli::systemDiscoveryContext()).executable;
}

QString GrokAdapter::missingMessage() const {
    const auto found = grok_cli::findExecutable({}, grok_cli::systemDiscoveryContext());
    return found.error.isEmpty() ? grok_cli::missingExecutableMessage() : found.error;
}

void GrokAdapter::rediscoverExecutable() {
    executable_.rediscoverNow();
    probe_->invalidate();
    restartBeforeNextTurn_ = restartBeforeNextTurn_ || authenticationRefused_;
    authenticationRefused_ = false;
}

void GrokAdapter::setSignInRefused(const bool refused) {
    authenticationRefused_ = refused;
    static_cast<GrokAdapter*>(guidanceOwner_)->authenticationRefused_ = refused;
}

bool GrokAdapter::supports(const QString& capability) const {
    if (narrowing_.removed(capability))
        return false;
    const auto runtime = versionProbe_->cached(executable());
    return runtime ? runtime->supports(capability)
                   : versionProbe_->policy().baselineSupports(capability);
}

void GrokAdapter::runtimeStatus(std::function<void(const compat::Runtime&)> done) {
    versionProbe_->check(executable(), [this, done = std::move(done)](compat::Runtime runtime) {
        if (runtime.status == compat::SupportStatus::Missing && !runtime.blocksLaunch())
            runtime.message = missingMessage();
        runtime = narrowing_.apply(runtime);
        // Only a program that proved to be Grok Build is run as an agent.
        if (runtime.blocksLaunch()) {
            done(runtime);
            return;
        }
        probe_->get(runtime.executable,
                    [done, runtime](const grok_catalog::Agent&) { done(runtime); });
    });
}

QString GrokAdapter::signInState() const {
    const auto& agent = probe_->last();
    if (authenticationRefused_)
        return QStringLiteral("signed_out");
    if (!agent.answered)
        return {};
    return agent.authMethod.isEmpty() ? QStringLiteral("signed_out") : QStringLiteral("ready");
}

QString GrokAdapter::signInAccount() const {
    return probe_->last().authMethod == QStringLiteral("xai.api_key") ? QStringLiteral("API key")
                                                                      : QString();
}

void GrokAdapter::listModels(Callback done) {
    versionProbe_->check(executable(), [this, done = std::move(done)](
                                           const compat::Runtime& runtime) mutable {
        // No models: nothing offers an agent that cannot start.
        if (runtime.blocksLaunch()) {
            done({{QStringLiteral("data"), QJsonArray()}}, {});
            return;
        }
        probe_->get(runtime.executable, [done = std::move(done)](const grok_catalog::Agent& agent) {
            done({{QStringLiteral("data"),
                   agent.models.isEmpty() ? grok_catalog::fallbackModels() : agent.models}},
                 {});
        });
    });
}

void GrokAdapter::configurationCatalog(Callback done) {
    listModels([done = std::move(done)](const QJsonObject& result, const QString& error) {
        done({{QStringLiteral("catalog"), result.value(QStringLiteral("data"))}}, error);
    });
}

void GrokAdapter::call(const QString& method, const QJsonObject& params, Callback done,
                       DispatchGuard beforeDispatch) {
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
        // A process from before a sign-in would keep refusing.
        if ((authenticationRefused_ || restartBeforeNextTurn_) && turns_.isEmpty()) {
            stop();
            authenticationRefused_ = false;
            restartBeforeNextTurn_ = false;
        }
    }
    AcpAdapter::call(method, params, std::move(done), std::move(beforeDispatch));
}

AcpAdapter* GrokAdapter::createSessionWorker() {
    auto* worker = new GrokAdapter(executable());
    worker->effortBySession_ = effortBySession_;
    return worker;
}

void GrokAdapter::configureProcess() {
    const auto invocation = grok_cli::processInvocation(executable(), grok_cli::agentArguments());
    QProcessEnvironment environment = process_->processEnvironment();
    // Keeps a repository's hooks, MCP servers and instructions behind the user's trust even
    // when folder trust is turned off in the user's Grok configuration.
    environment.insert(QStringLiteral("GROK_FOLDER_TRUST"), QStringLiteral("1"));
    process_->setProcessEnvironment(environment);
    process_->setProgram(invocation.program);
    process_->setArguments(invocation.arguments);
}

void GrokAdapter::checkLaunch(std::function<void(const QString&)> done) {
    const QString path = executable();
    versionProbe_->check(
        path, [this, path, done = std::move(done)](const compat::Runtime& runtime) {
            if (path.isEmpty())
                done(missingMessage());
            else if (runtime.blocksLaunch())
                done(runtime.message);
            else
                done(grok_cli::processInvocation(path, grok_cli::agentArguments()).error);
        });
}

QString GrokAdapter::initializationError(const QJsonObject& result) const {
    if (result.value(QStringLiteral("protocolVersion")).toInt(-1) != 1)
        return QStringLiteral("Grok Build answered with an ACP version FaifoCode does not speak. "
                              "Install the tested version with `%1`.")
            .arg(grok_cli::installCommand());
    authMethod_ = grok_catalog::parseInitialize(result).authMethod;
    return {};
}

bool GrokAdapter::recoverSession(std::function<void(bool retry)> done) {
    // The vendor documents `authenticate` with the default method for a cached sign-in.
    if (!authenticationRefused_ || authMethod_.isEmpty())
        return false;
    setSignInRefused(false);
    sendCall(QStringLiteral("authenticate"), {{QStringLiteral("methodId"), authMethod_}},
             [this, done = std::move(done)](const QJsonObject&, const QString& error) {
                 setSignInRefused(!error.isEmpty());
                 done(error.isEmpty());
             });
    return true;
}

QString GrokAdapter::responseError(const QJsonObject& error) {
    const int code = error.value(QStringLiteral("code")).toInt();
    const QJsonValue data = error.value(QStringLiteral("data"));
    if (code == authenticationRequired ||
        data.toObject().value(QStringLiteral("http_status")).toInt() == 401) {
        setSignInRefused(true);
        return grok_cli::notAuthenticatedMessage();
    }
    const QString detail = grok_cli::safeExplanation(
        data.isString() ? data.toString()
                        : data.toObject().value(QStringLiteral("message")).toString());
    if (code == rateLimited)
        return QStringLiteral("Grok Build usage limit reached. %1").arg(detail).trimmed();
    QString explanation =
        grok_cli::safeExplanation(error.value(QStringLiteral("message")).toString());
    if (!detail.isEmpty())
        explanation = QStringLiteral("%1: %2").arg(explanation, detail);
    return explanation.isEmpty() ? QStringLiteral("Grok Build request failed.") : explanation;
}

QString GrokAdapter::processFailure(const QString& fallback, std::optional<int>) {
    return grok_cli::safeExplanation(fallback);
}

QString GrokAdapter::sessionError(const QString& error) const {
    return grok_cli::safeExplanation(error);
}

int GrokAdapter::requestTimeoutMs(const QString& method) const {
    // A prompt may stream or wait for an approval for as long as it takes.
    if (method == QStringLiteral("session/prompt"))
        return 0;
    // Without a usable token `authenticate` waits for a browser that never comes.
    if (method == QStringLiteral("authenticate"))
        return 15 * 1000;
    if (method == QStringLiteral("session/new") || method == QStringLiteral("session/load"))
        return 120 * 1000;
    return 30 * 1000;
}

void GrokAdapter::prepareSessionModel(const QString& sessionId, const QString& model,
                                      const QJsonObject& result, Callback done) {
    const QString faifocode = faifocodeByAcp_.value(sessionId);
    const auto selection =
        grok_catalog::select(result, sessionId, model, effortBySession_.value(faifocode));
    if (!selection.error.isEmpty()) {
        done({}, selection.error);
        return;
    }
    const auto applyEffort = [this, sessionId, effort = selection.effort, done = std::move(done)] {
        QList<QPair<QString, QString>> options;
        if (!effort.isEmpty())
            options.append({QStringLiteral("reasoning_effort"), effort});
        applyConfigOptions(sessionId, options, [done] { done({}, {}); });
    };
    if (selection.setModel.isEmpty()) {
        applyEffort();
        return;
    }
    sendCall(QStringLiteral("session/set_config_option"), selection.setModel,
             [applyEffort, done](const QJsonObject&, const QString& error) {
                 if (error.isEmpty())
                     applyEffort();
                 else
                     done({}, QStringLiteral("Grok Build could not select the requested model: %1")
                                  .arg(error));
             });
}

void GrokAdapter::handleExtensionNotification(const QString& method, const QJsonObject& params) {
    if (method != QStringLiteral("_x.ai/session_notification"))
        return;
    const QJsonObject update = params.value(QStringLiteral("update")).toObject();
    const QString session =
        faifocodeByAcp_.value(params.value(QStringLiteral("sessionId")).toString());
    if (!turns_.contains(session) ||
        update.value(QStringLiteral("sessionUpdate")) != QStringLiteral("retry_state") ||
        update.value(QStringLiteral("type")) != QStringLiteral("retrying"))
        return;
    // It retries for a long time on its own; say so, and Stop ends it.
    emit canonicalEvent(
        session, QStringLiteral("runtime.error"),
        {{QStringLiteral("message"),
          QStringLiteral("Grok Build is retrying (attempt %1 of %2): %3")
              .arg(update.value(QStringLiteral("attempt")).toInt())
              .arg(update.value(QStringLiteral("max_retries")).toInt())
              .arg(grok_cli::safeExplanation(update.value(QStringLiteral("reason")).toString()))},
         {QStringLiteral("will_retry"), true}});
}

void GrokAdapter::stopAuxiliaryProcesses() { probe_->stop(); }

void GrokAdapter::resetProviderState() { authMethod_.clear(); }

} // namespace faifocode::daemon

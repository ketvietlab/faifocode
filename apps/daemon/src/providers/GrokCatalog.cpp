#include "providers/GrokCatalog.h"

#include "platform/ProcessTree.h"
#include "providers/GrokCli.h"
#include "providers/ProviderFrameValidation.h"

#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace faifocode::daemon {
namespace grok_catalog {
namespace {

QString bounded(const QJsonValue& value) { return value.toString().left(maximumTextLength); }

QString effortLabel(const QString& effort) {
    if (effort == QStringLiteral("xhigh"))
        return QStringLiteral("Extra high");
    return effort.left(1).toUpper() + effort.mid(1);
}

QJsonArray permissionProfiles() {
    return {QJsonObject{{QStringLiteral("id"), QStringLiteral("workspace-write")},
                        {QStringLiteral("label"), QStringLiteral("Ask for permission")},
                        {QStringLiteral("description"),
                         QStringLiteral("Grok Build asks before edits and most commands; reading "
                                        "and a few harmless commands run without asking")},
                        {QStringLiteral("elevated"), false}},
            QJsonObject{{QStringLiteral("id"), QStringLiteral("danger-full-access")},
                        {QStringLiteral("label"), QStringLiteral("Full access")},
                        {QStringLiteral("description"),
                         QStringLiteral("Approve Grok Build's edits and commands without asking; "
                                        "a team reviewer needs this")},
                        {QStringLiteral("elevated"), true}}};
}

QJsonObject entry(const QString& id, const QString& label, const QString& description,
                  const bool isDefault, const QJsonArray& efforts, const QString& defaultEffort) {
    QJsonArray choices;
    QJsonArray reasoning;
    for (const auto& value : efforts) {
        const QString effort = value.toString();
        choices.append(QJsonObject{{QStringLiteral("id"), effort},
                                   {QStringLiteral("label"), effortLabel(effort)},
                                   {QStringLiteral("model"), id}});
        reasoning.append(QJsonObject{{QStringLiteral("reasoningEffort"), effort}});
    }
    const bool slider = efforts.size() > 1;
    const QString display = label.isEmpty() ? id : label;
    return {{QStringLiteral("id"), id},
            {QStringLiteral("model"), id},
            {QStringLiteral("provider"), QStringLiteral("grok")},
            {QStringLiteral("label"), display},
            {QStringLiteral("displayName"), display},
            {QStringLiteral("description"), description},
            {QStringLiteral("hidden"), false},
            {QStringLiteral("isDefault"), isDefault},
            {QStringLiteral("efforts"), choices},
            {QStringLiteral("default_effort"), slider ? defaultEffort : QString()},
            {QStringLiteral("supportedReasoningEfforts"), slider ? reasoning : QJsonArray{}},
            {QStringLiteral("defaultReasoningEffort"), slider ? defaultEffort : QString()},
            {QStringLiteral("permissions"), permissionProfiles()},
            {QStringLiteral("defaultPermission"), QStringLiteral("workspace-write")}};
}

QJsonObject option(const QJsonObject& session, const QString& id) {
    for (const auto& value : session.value(QStringLiteral("configOptions")).toArray())
        if (value.toObject().value(QStringLiteral("id")) == id)
            return value.toObject();
    return {};
}

bool offers(const QJsonObject& option, const QString& value) {
    for (const auto& choice : option.value(QStringLiteral("options")).toArray())
        if (choice.toObject().value(QStringLiteral("value")) == value)
            return true;
    return false;
}

} // namespace

Agent parseInitialize(const QJsonObject& result) {
    Agent agent;
    if (result.value(QStringLiteral("protocolVersion")).toInt() != 1)
        return agent;
    agent.answered = true;
    const QJsonObject meta = result.value(QStringLiteral("_meta")).toObject();
    agent.authMethod = bounded(meta.value(QStringLiteral("defaultAuthMethodId")));
    const QJsonObject state = meta.value(QStringLiteral("modelState")).toObject();
    const QString current = state.value(QStringLiteral("currentModelId")).toString();
    const QJsonArray available = state.value(QStringLiteral("availableModels")).toArray();
    if (available.size() > maximumModels)
        return agent;
    QStringList seen;
    for (const auto& value : available) {
        const QJsonObject model = value.toObject();
        const QString id = bounded(model.value(QStringLiteral("modelId")));
        if (id.isEmpty() || seen.contains(id))
            continue;
        seen.append(id);
        const QJsonObject detail = model.value(QStringLiteral("_meta")).toObject();
        QJsonArray efforts;
        QString defaultEffort = bounded(detail.value(QStringLiteral("reasoningEffort")));
        const QJsonArray offered = detail.value(QStringLiteral("reasoningEfforts")).toArray();
        // The vendor lists the strongest first; the slider grows from left to right.
        for (qsizetype index = offered.size() - 1; index >= 0 && efforts.size() < 8; --index) {
            const QString effort =
                bounded(offered.at(index).toObject().value(QStringLiteral("value")));
            if (!effort.isEmpty())
                efforts.append(effort);
        }
        agent.models.append(entry(id, bounded(model.value(QStringLiteral("name"))),
                                  bounded(model.value(QStringLiteral("description"))),
                                  id == current, efforts, defaultEffort));
    }
    return agent;
}

QJsonArray fallbackModels() {
    return {
        entry(QStringLiteral("default"), QStringLiteral("Grok Build default"), {}, true, {}, {})};
}

Selection select(const QJsonObject& session, const QString& sessionId, const QString& model,
                 const QString& effort) {
    Selection selection;
    const QJsonObject models = option(session, QStringLiteral("model"));
    if (!model.isEmpty() && model != QStringLiteral("default") &&
        models.value(QStringLiteral("currentValue")) != model) {
        if (!offers(models, model)) {
            selection.error = QStringLiteral("Grok Build did not offer the selected model. "
                                             "Refresh models or choose the Grok Build default.");
            return selection;
        }
        selection.setModel = {{QStringLiteral("sessionId"), sessionId},
                              {QStringLiteral("configId"), QStringLiteral("model")},
                              {QStringLiteral("value"), model}};
    }
    // Sent after the model, whose efforts may differ from the current one's; the CLI drops a
    // value the model does not have.
    selection.effort = effort;
    return selection;
}
} // namespace grok_catalog

GrokProbe::GrokProbe(QObject* parent, const int timeoutMs, const int freshMs)
    : QObject(parent), process_(new QProcess(this)), timer_(new QTimer(this)), freshMs_(freshMs) {
    attachProcessTree(process_);
#ifdef Q_OS_WIN
    process_->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
#endif
    timer_->setSingleShot(true);
    timer_->setInterval(timeoutMs);
    connect(timer_, &QTimer::timeout, this, [this] { finish(); });
    connect(process_, &QProcess::started, this, [this] {
        const QJsonObject request{
            {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), 1},
            {QStringLiteral("method"), QStringLiteral("initialize")},
            {QStringLiteral("params"),
             QJsonObject{{QStringLiteral("protocolVersion"), 1},
                         {QStringLiteral("clientCapabilities"), QJsonObject{}}}}};
        process_->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    });
    connect(process_, &QProcess::readyReadStandardOutput, this, &GrokProbe::drain);
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish();
    });
    connect(process_, &QProcess::finished, this, [this] {
        drain();
        finish();
    });
}

GrokProbe::~GrokProbe() {
    waiters_.clear();
    process_->disconnect(this);
    killProcessTree(process_);
    if (process_->state() != QProcess::NotRunning)
        process_->waitForFinished(1000);
}

void GrokProbe::get(const QString& executable, Done done) {
    if (!running_ && executable == executable_ && !fresh_.hasExpired()) {
        done(agent_);
        return;
    }
    waiters_.append(std::move(done));
    if (running_)
        return;
    running_ = true;
    stale_ = false;
    executable_ = executable;
    agent_ = {};
    buffer_.clear();
    const auto invocation = grok_cli::processInvocation(executable, grok_cli::agentArguments());
    // The previous run may still be ending after it was killed.
    if (process_->state() != QProcess::NotRunning)
        process_->waitForFinished(1000);
    if (!invocation.error.isEmpty() || !directory_.isValid() ||
        process_->state() != QProcess::NotRunning) {
        finish();
        return;
    }
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GROK_FOLDER_TRUST"), QStringLiteral("1"));
    process_->setProcessEnvironment(environment);
    process_->setStandardErrorFile(QProcess::nullDevice());
    process_->setWorkingDirectory(directory_.path());
    process_->setProgram(invocation.program);
    process_->setArguments(invocation.arguments);
    timer_->start();
    process_->start();
}

void GrokProbe::stop() { finish(); }

void GrokProbe::invalidate() {
    fresh_.setRemainingTime(0);
    // A run already under way may have started before the change.
    stale_ = running_;
}

void GrokProbe::drain() {
    if (!running_)
        return;
    buffer_ += process_->readAllStandardOutput();
    if (buffer_.size() > grok_catalog::maximumOutputBytes) {
        finish();
        return;
    }
    qsizetype newline = 0;
    while (running_ && (newline = buffer_.indexOf('\n')) >= 0) {
        const QByteArray line = buffer_.left(newline).trimmed();
        buffer_.remove(0, newline + 1);
        if (!providerFrameHasValidControlBytes(line))
            continue;
        const QJsonObject message = QJsonDocument::fromJson(line).object();
        if (message.value(QStringLiteral("id")).toInt() != 1 ||
            message.contains(QStringLiteral("method")))
            continue; // Notifications; a probe answers no requests.
        agent_ = grok_catalog::parseInitialize(message.value(QStringLiteral("result")).toObject());
        finish();
    }
}

void GrokProbe::finish() {
    if (!running_)
        return;
    running_ = false;
    timer_->stop();
    if (process_->state() != QProcess::NotRunning)
        killProcessTree(process_);
    // A probe that got no answer is run again on the next request.
    fresh_.setRemainingTime(agent_.answered && !std::exchange(stale_, false) ? freshMs_ : 0);
    const auto waiters = std::exchange(waiters_, {});
    for (const auto& done : waiters)
        done(agent_);
}
} // namespace faifocode::daemon

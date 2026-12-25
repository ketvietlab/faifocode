#include "agent/ProviderRuntimeStatus.h"

#include "RetiredProviders.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderSetupGuide.h"

#include <QGuiApplication>
#include <QJsonObject>
#include <QPointer>

#include <utility>

namespace faifocode {

ProviderRuntimeStatus::ProviderRuntimeStatus(CodexAppServer* server, QObject* parent)
    : QObject(parent), server_(server) {
    state_ = {{QStringLiteral("gated"), server_->usesDaemon()}};
    connect(server_, &CodexAppServer::readyChanged, this, [this](const bool ready) {
        if (ready)
            refresh();
        else
            finishCheck(tr("FaifoEngine disconnected."));
    });
    // The guide sends the reader to a terminal; coming back reads the state again, so a
    // provider set up meanwhile is ready without a restart.
    if (qGuiApp != nullptr)
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
                [this](const Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive &&
                        !state_.value(QStringLiteral("setups")).toMap().isEmpty())
                        refresh();
                });
    // A daemon restart may bring a different provider CLI.
    connect(server_, &CodexAppServer::serverStopped, this, [this] {
        ++generation_;
        pending_ = false;
        providers_ = {};
        publish({{QStringLiteral("gated"), server_->usesDaemon()}});
        finishCheck(tr("FaifoEngine disconnected."));
    });
}

QVariantMap ProviderRuntimeStatus::stateFrom(const QJsonArray& providers,
                                             const QString& remoteHost) {
    QVariantMap capabilities;
    QVariantMap setups;
    for (const QJsonValue& value : providers) {
        const QJsonObject provider = value.toObject();
        const QString id = provider.value(QStringLiteral("provider")).toString();
        // An older FaifoEngine still reports a retired agent.
        if (id.isEmpty() || retired_providers::contains(id))
            continue;
        capabilities.insert(id, provider.value(QStringLiteral("capabilities")).toVariant());
        // A capacity or plan error is about one model and stays with its turn.
        const QVariantMap guide = provider_setup::guide(provider, {}, {}, remoteHost);
        if (!guide.isEmpty() && !guide.value(QStringLiteral("transient")).toBool())
            setups.insert(id, guide);
    }
    return {{QStringLiteral("gated"), true},
            {QStringLiteral("providers"), capabilities},
            {QStringLiteral("setups"), setups}};
}

bool ProviderRuntimeStatus::supports(const QString& provider, const QString& capability) const {
    if (!state_.value(QStringLiteral("gated")).toBool())
        return true;
    // Until the daemon answers, nothing optional is offered.
    return state_.value(QStringLiteral("providers"))
        .toMap()
        .value(provider)
        .toStringList()
        .contains(capability);
}

bool ProviderRuntimeStatus::refuses(const QString& provider, const QString& capability) const {
    const QVariantMap providers = state_.value(QStringLiteral("providers")).toMap();
    return providers.contains(provider) &&
           !providers.value(provider).toStringList().contains(capability);
}

QString ProviderRuntimeStatus::readyProvider(const QVariantMap& state, const QString& preferred) {
    const QString wanted = preferred.isEmpty() ? QStringLiteral("codex") : preferred;
    const QVariantMap providers = state.value(QStringLiteral("providers")).toMap();
    const QVariantMap setups = state.value(QStringLiteral("setups")).toMap();
    const auto ready = [&providers, &setups](const QString& provider) {
        return providers.contains(provider) && !setups.contains(provider);
    };
    if (!state.value(QStringLiteral("gated")).toBool() || providers.isEmpty() || ready(wanted))
        return wanted;
    for (const auto* provider : {"codex", "claude", "cursor", "copilot", "antigravity", "grok"})
        if (ready(QLatin1String(provider)))
            return QLatin1String(provider);
    return wanted;
}

bool ProviderRuntimeStatus::hasSetup(const QString& provider) const {
    return state_.value(QStringLiteral("setups")).toMap().contains(provider);
}

QVariantMap ProviderRuntimeStatus::turnGuide(const QString& provider, const QString& code,
                                             const QString& message, const QString& model) const {
    QJsonObject entry{{QStringLiteral("provider"), provider}};
    for (const QJsonValue& value : providers_)
        if (value.toObject().value(QStringLiteral("provider")).toString() == provider)
            entry = value.toObject();
    return provider_setup::guide(
        entry, {{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}, model,
        remoteHost_);
}

void ProviderRuntimeStatus::refresh(const bool recheck) {
    checkPending_ = checkPending_ || recheck;
    if (!server_->usesDaemon() || !server_->isAvailable()) {
        finishCheck(tr("FaifoEngine isn't connected."));
        return;
    }
    const quint64 generation = ++generation_;
    pending_ = true;
    server_->call(QStringLiteral("provider/runtimeStatus"), {{QStringLiteral("recheck"), recheck}},
                  [self = QPointer<ProviderRuntimeStatus>(this),
                   generation](const QJsonObject& result, const QString& error) {
                      if (!self || generation != self->generation_)
                          return;
                      self->pending_ = false;
                      if (!error.isEmpty()) {
                          self->finishCheck(self->server_->isReady()
                                                ? tr("FaifoEngine couldn't complete the check.")
                                                : tr("FaifoEngine isn't connected."));
                          return;
                      }
                      self->providers_ = result.value(QStringLiteral("providers")).toArray();
                      self->publish(stateFrom(self->providers_, self->remoteHost_));
                      self->finishCheck({});
                  });
}

void ProviderRuntimeStatus::finishCheck(const QString& error) {
    if (std::exchange(checkPending_, false))
        emit checked(error.isEmpty(), error);
}

void ProviderRuntimeStatus::publish(const QVariantMap& state) {
    if (state == state_)
        return;
    state_ = state;
    emit changed(state_);
}

} // namespace faifocode

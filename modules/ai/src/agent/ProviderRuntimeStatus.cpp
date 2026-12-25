#include "agent/ProviderRuntimeStatus.h"

#include "RetiredProviders.h"
#include "agent/AgentInstallGuide.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderSetupGuide.h"

#include <QDateTime>
#include <QGuiApplication>
#include <QJsonObject>
#include <QPointer>
#include <QSettings>

#include <utility>

namespace faifocode {
namespace {
constexpr int pollIntervalMs = 4000;
// After this the user has walked away; coming back to the window reads the state again.
constexpr qint64 pollForMs = 10 * 60 * 1000;

QString keptKey(const QString& provider) {
    return QStringLiteral("agents/keptVersion/") + provider;
}

} // namespace

ProviderRuntimeStatus::ProviderRuntimeStatus(CodexAppServer* server, QObject* parent)
    : QObject(parent), server_(server) {
    state_ = {{QStringLiteral("gated"), server_->usesDaemon()}};
    poll_.setInterval(pollIntervalMs);
    connect(&poll_, &QTimer::timeout, this, [this] {
        if (QDateTime::currentMSecsSinceEpoch() - typedAt_ > pollForMs)
            poll_.stop();
        else if (!pending_ && server_->usesDaemon() && server_->isAvailable())
            request({{QStringLiteral("rediscover"), true}});
    });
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
        checkingInstall_.clear();
        publish({{QStringLiteral("gated"), server_->usesDaemon()}});
        finishCheck(tr("FaifoEngine disconnected."));
    });
}

QVariantMap ProviderRuntimeStatus::keptVersions(const QJsonArray& providers) {
    QSettings settings;
    QVariantMap kept;
    for (const QJsonValue& value : providers) {
        const QString id = value.toObject().value(QStringLiteral("provider")).toString();
        if (settings.contains(keptKey(id)))
            kept.insert(id, settings.value(keptKey(id)));
    }
    return kept;
}

QVariantMap ProviderRuntimeStatus::stateFrom(const QJsonArray& providers, const QString& remoteHost,
                                             const QVariantMap& typed, const QVariantMap& kept) {
    QVariantMap capabilities;
    QVariantMap setups;
    QVariantMap installs;
    for (const QJsonValue& value : providers) {
        const QJsonObject provider = value.toObject();
        const QString id = provider.value(QStringLiteral("provider")).toString();
        // An older FaifoEngine still reports a retired agent.
        if (id.isEmpty() || retired_providers::contains(id))
            continue;
        capabilities.insert(id, provider.value(QStringLiteral("capabilities")).toVariant());
        // A capacity or plan error is about one model and stays with its turn.
        QVariantMap guide = provider_setup::guide(provider, {}, {}, remoteHost);
        if (guide.value(QStringLiteral("transient")).toBool())
            guide.clear();
        QVariantMap install = install_guide::card(provider, remoteHost);
        const QString phase = install.value(QStringLiteral("phase")).toString();
        if (phase == QStringLiteral("newer") &&
            kept.value(id).toString() == install.value(QStringLiteral("version")).toString())
            install.clear();
        if (!install.isEmpty() && typed.contains(id))
            install = install_guide::afterTyping(install, typed.value(id).toMap());
        // An expired sign-in, a rejected key and a limit stay with their own guide.
        const QString setupId = guide.value(QStringLiteral("id")).toString();
        const bool replaces = guide.isEmpty() || setupId == QStringLiteral("cli-missing") ||
                              setupId == QStringLiteral("cli-outdated") ||
                              setupId == QStringLiteral("signed-out") ||
                              setupId == QStringLiteral("claude-signed-out");
        if (!replaces)
            install.clear();
        // A newer version works; every other card holds the provider back.
        const bool blocks =
            !install.isEmpty() && install.value(QStringLiteral("phase")) != QStringLiteral("newer");
        if (blocks && guide.isEmpty())
            guide = {{QStringLiteral("id"), QStringLiteral("install-") + phase},
                     {QStringLiteral("provider"), id},
                     {QStringLiteral("name"), install.value(QStringLiteral("name"))},
                     {QStringLiteral("title"), install.value(QStringLiteral("title"))},
                     {QStringLiteral("badge"), install.value(QStringLiteral("badge"))},
                     {QStringLiteral("tone"), QStringLiteral("danger")},
                     {QStringLiteral("blocking"), true},
                     {QStringLiteral("composer"), true},
                     {QStringLiteral("primaryAction"), QString()}};
        if (install.isEmpty() && guide.isEmpty() && typed.contains(id)) {
            const QString readiness = provider.value(QStringLiteral("readiness"))
                                          .toObject()
                                          .value(QStringLiteral("state"))
                                          .toString();
            const QString from = typed.value(id).toMap().value(QStringLiteral("from")).toString();
            // An update or a newer version kept its sign-in.
            const bool updated =
                from == QStringLiteral("outdated") || from == QStringLiteral("newer");
            if (readiness == QStringLiteral("ready") ||
                (updated && readiness == QStringLiteral("unknown")))
                install = install_guide::ready(provider);
            else
                install = install_guide::unconfirmed(provider, remoteHost);
        }
        if (!install.isEmpty()) {
            installs.insert(id, install);
            if (!guide.isEmpty())
                guide.insert(QStringLiteral("install"), install);
        }
        if (!guide.isEmpty())
            setups.insert(id, guide);
    }
    return {{QStringLiteral("gated"), true},
            {QStringLiteral("providers"), capabilities},
            {QStringLiteral("setups"), setups},
            {QStringLiteral("installs"), installs}};
}

void ProviderRuntimeStatus::noteTyped(const QString& provider, const QString& command) {
    const QVariantMap card =
        state_.value(QStringLiteral("installs")).toMap().value(provider).toMap();
    QString from = card.value(QStringLiteral("phase")).toString();
    // Typed again while waiting: it is the same install.
    if (from == QStringLiteral("waiting") || from == QStringLiteral("notfound"))
        from = typed_.value(provider).toMap().value(QStringLiteral("from")).toString();
    typed_.insert(provider, QVariantMap{{QStringLiteral("from"), from},
                                        {QStringLiteral("command"), command},
                                        {QStringLiteral("checks"), 0}});
    typedAt_ = QDateTime::currentMSecsSinceEpoch();
    publishProviders();
}

void ProviderRuntimeStatus::checkInstall(const QString& provider) {
    checkingInstall_ = provider;
    refresh(true);
}

void ProviderRuntimeStatus::dismissInstall(const QString& provider) {
    const QVariantMap card =
        state_.value(QStringLiteral("installs")).toMap().value(provider).toMap();
    if (card.value(QStringLiteral("phase")) == QStringLiteral("newer"))
        QSettings().setValue(keptKey(provider), card.value(QStringLiteral("version")));
    typed_.remove(provider);
    publishProviders();
}

void ProviderRuntimeStatus::publishProviders() {
    if (!providers_.isEmpty())
        publish(stateFrom(providers_, remoteHost_, typed_, keptVersions(providers_)));
    updatePoll();
}

// Only while a card waits for something the user is doing in the terminal.
void ProviderRuntimeStatus::updatePoll() {
    const QVariantMap installs = state_.value(QStringLiteral("installs")).toMap();
    bool waiting = false;
    for (auto it = typed_.cbegin(); it != typed_.cend(); ++it) {
        const QString phase =
            installs.value(it.key()).toMap().value(QStringLiteral("phase")).toString();
        waiting = waiting || phase == QStringLiteral("waiting") ||
                  phase == QStringLiteral("notfound") || phase == QStringLiteral("detected");
    }
    if (!waiting)
        poll_.stop();
    else if (!poll_.isActive())
        poll_.start();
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
    // A Claude pair that cannot run has its card above the composer; the turn keeps the
    // daemon's words, not the guide of a damaged FaifoCode install.
    if (code == QStringLiteral("provider_unavailable") &&
        !install_guide::card(entry, remoteHost_).isEmpty() &&
        entry.value(QStringLiteral("provider")).toString() == QStringLiteral("claude"))
        return {};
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
    request({{QStringLiteral("recheck"), recheck}});
}

void ProviderRuntimeStatus::request(const QJsonObject& params) {
    const quint64 generation = ++generation_;
    pending_ = true;
    server_->call(QStringLiteral("provider/runtimeStatus"), params,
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
                      const QString checking = std::exchange(self->checkingInstall_, {});
                      if (!checking.isEmpty())
                          self->countCheck(checking);
                      self->publishProviders();
                      self->finishCheck({});
                  });
}

void ProviderRuntimeStatus::countCheck(const QString& provider) {
    QVariantMap typed = typed_.value(provider).toMap();
    // Nothing typed (Node.js, a remote machine, an update the user runs): remember the card
    // that was checked, so it can answer.
    if (typed.value(QStringLiteral("command")).toString().isEmpty()) {
        const QString phase = state_.value(QStringLiteral("installs"))
                                  .toMap()
                                  .value(provider)
                                  .toMap()
                                  .value(QStringLiteral("phase"))
                                  .toString();
        if (phase.isEmpty())
            return;
        typed.insert(QStringLiteral("from"), phase);
    }
    typed.insert(QStringLiteral("checks"), typed.value(QStringLiteral("checks")).toInt() + 1);
    typed_.insert(provider, typed);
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

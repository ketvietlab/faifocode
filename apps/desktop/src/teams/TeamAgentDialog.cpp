#include "teams/TeamAgentDialog.h"

#include "agent/ProviderDisplay.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include <tuple>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamAgentDialog", text); }

QVariantList modelsOf(const QVariantList& models, const QString& provider) {
    QVariantList result;
    for (const QVariant& value : models)
        if (value.toMap().value(QStringLiteral("provider")).toString() == provider &&
            !value.toMap().value(QStringLiteral("hidden")).toBool() &&
            (!provider_display::advertisesPermissions(provider) ||
             !value.toMap().value("permissions").toList().isEmpty()))
            result.append(value);
    return result;
}

bool providerEnabled(const QComboBox* providers, const int index) {
    const auto* items = qobject_cast<const QStandardItemModel*>(providers->model());
    return !items || !items->item(index) || items->item(index)->isEnabled();
}

QVariantMap entry(const QVariantList& models, const TeamAgent& agent) {
    for (const QVariant& value : modelsOf(models, agent.provider))
        if (value.toMap().value(QStringLiteral("model")).toString() == agent.model)
            return value.toMap();
    return {};
}

} // namespace

QJsonObject TeamAgent::json() const {
    QJsonObject result{{QStringLiteral("provider"), provider}};
    if (!model.isEmpty())
        result.insert(QStringLiteral("model"), model);
    if (!effort.isEmpty())
        result.insert(QStringLiteral("effort"), effort);
    return result;
}

QStringList team_agents::readyProviders(const QVariantList& models) {
    QStringList providers;
    for (const QVariant& value : models) {
        const QString provider = value.toMap().value(QStringLiteral("provider")).toString();
        // An older FaifoEngine still lists a retired agent's models.
        if (value.toMap().value("hidden").toBool() || retired_providers::contains(provider) ||
            (provider_display::advertisesPermissions(provider) &&
             value.toMap().value("permissions").toList().isEmpty()))
            continue;
        if (!provider.isEmpty() && !providers.contains(provider))
            providers.append(provider);
    }
    return providers;
}

QString team_agents::providerLabel(const QString& provider) {
    return provider_display::name(provider);
}

TeamAgent team_agents::defaultFor(const QVariantList& models, const QString& provider) {
    const QVariantList own = modelsOf(models, provider);
    if (own.isEmpty())
        return {};
    QVariantMap chosen = own.first().toMap();
    for (const QVariant& value : own)
        if (value.toMap().value(QStringLiteral("isDefault")).toBool())
            chosen = value.toMap();
    return {provider, chosen.value(QStringLiteral("model")).toString(),
            chosen.value(QStringLiteral("defaultReasoningEffort")).toString()};
}

TeamAgent team_agents::carried(const QVariantList& models, const TeamAgent& agent,
                               const TeamAgent& fallback) {
    if (!entry(models, agent).isEmpty())
        return agent;
    const TeamAgent own = defaultFor(models, agent.provider);
    return own.isEmpty() ? fallback : own;
}

QString team_agents::label(const QVariantList& models, const TeamAgent& agent) {
    if (agent.isEmpty())
        return tr("Choose an agent");
    const QVariantMap model = entry(models, agent);
    QStringList parts{providerLabel(agent.provider)};
    const QString name = model.value(QStringLiteral("displayName")).toString();
    if (!name.isEmpty() || !agent.model.isEmpty())
        parts.append(name.isEmpty() ? agent.model : name);
    if (!agent.effort.isEmpty())
        parts.append(agent.effort);
    return parts.join(QStringLiteral(" · "));
}

team_agents::Defaults team_agents::defaults(const QVariantList& models) {
    const QStringList ready = readyProviders(models);
    Defaults result;
    result.singleProvider = ready.size() <= 1;
    const QString lead = ready.contains(QStringLiteral("claude"))
                             ? QStringLiteral("claude")
                             : (ready.isEmpty() ? QString{} : ready.first());
    QString develop = lead;
    for (const QString& provider :
         {QStringLiteral("codex"), QStringLiteral("cursor"), QStringLiteral("copilot"),
          QStringLiteral("antigravity"), QStringLiteral("grok")})
        if (provider != lead && ready.contains(provider)) {
            develop = provider;
            break;
        }
    result.leader = defaultFor(models, lead);
    result.developer = defaultFor(models, develop);
    result.reviewer = defaultFor(models, QLatin1String(reviewerProvider));
    return result;
}

void team_agents::follow(QHash<QString, TeamAgent>& agents, const QVariantList& before,
                         const QVariantList& after) {
    const Defaults old = defaults(before);
    const Defaults now = defaults(after);
    const std::tuple<QString, TeamAgent, TeamAgent> roles[] = {
        {QStringLiteral("leader"), old.leader, now.leader},
        {QStringLiteral("developer"), old.developer, now.developer},
        {QStringLiteral("reviewer"), old.reviewer, now.reviewer}};
    for (const auto& [role, was, is] : roles)
        if (const auto agent = agents.find(role); agent != agents.end())
            *agent = *agent == was ? is : carried(after, *agent, is);
}

TeamAgentChooser::TeamAgentChooser(const QVariantList& models, const TeamAgent& current,
                                   const AgentChoice choice, QWidget* parent)
    : QWidget(parent), entries_(models), choice_(choice), providers_(new faifo::Select(this)),
      models_(new faifo::Select(this)), efforts_(new faifo::Select(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    providers_->setObjectName(QStringLiteral("teamAgentProvider"));
    models_->setObjectName(QStringLiteral("teamAgentModel"));
    efforts_->setObjectName(QStringLiteral("teamAgentEffort"));
    // As Model & context: each select has its label above. A member's dialog keeps model and
    // effort one below the other, so a long model name still fits a narrow card; a whole
    // team's dialog is wide and sets them side by side.
    auto* details = new QHBoxLayout;
    details->setContentsMargins(0, 0, 0, 0);
    for (auto [label, control, hint] : {std::tuple{tr("Provider"), providers_, QString{}},
                                        std::tuple{tr("Model"), models_, QString{}},
                                        std::tuple{tr("Effort"), efforts_, QString{}}}) {
        auto* row = new faifo::FieldRow(label, control, hint, this);
        row->setStacked(true);
        if (control == providers_)
            providerRow_ = row;
        if (choice == AgentChoice::team && control != providers_)
            details->addWidget(row, control == models_ ? 3 : 2);
        else
            layout->addWidget(row);
    }
    if (details->isEmpty())
        delete details;
    else
        layout->addLayout(details);
    fillProviders();
    select(current);
    connect(providers_, &QComboBox::currentIndexChanged, this, [this] {
        fillModels(team_agents::defaultFor(entries_, providers_->currentData().toString()).model);
        fillEfforts({});
    });
    connect(models_, &QComboBox::currentIndexChanged, this, [this] { fillEfforts({}); });
}

void TeamAgentChooser::fillProviders() {
    const QSignalBlocker block(providers_);
    providers_->clear();
    const QLatin1String claude(team_agents::reviewerProvider);
    const QStringList ready = team_agents::readyProviders(entries_);
    // T-3: a whole team's change lists every provider; one not set up says how to set it up.
    if (choice_ == AgentChoice::team) {
        for (const provider_display::Provider& known : provider_display::offered()) {
            const QString provider = QString::fromLatin1(known.id);
            if (provider == QStringLiteral("ketrouter"))
                continue;
            providers_->addItem(provider_display::choice(provider), provider);
            if (ready.contains(provider))
                continue;
            if (auto* items = qobject_cast<QStandardItemModel*>(providers_->model())) {
                QStandardItem* item = items->item(providers_->count() - 1);
                item->setEnabled(false);
                item->setToolTip(tr("Set up %1 in Settings → Agents first.")
                                     .arg(provider_display::name(provider)));
            }
        }
    }
    for (const QString& provider : choice_ == AgentChoice::team ? QStringList{} : ready) {
        const bool fullAccessOnly = team_agents::reviewsWithFullAccess(provider);
        if (choice_ != AgentChoice::member && provider != claude && !fullAccessOnly)
            continue;
        // The company first, from the one provider table ("Anthropic – Claude").
        providers_->addItem(provider_display::choice(provider), provider);
        // faifocode#295: listed, so the reviewer sees why it cannot be chosen.
        if (choice_ == AgentChoice::reviewer && fullAccessOnly)
            if (auto* items = qobject_cast<QStandardItemModel*>(providers_->model()))
                items->item(providers_->count() - 1)->setEnabled(false);
    }
    QString help;
    if (choice_ == AgentChoice::team) {
        help = tr("Only providers set up on this computer can be chosen.");
    } else if (choice_ != AgentChoice::member) {
        providers_->setEnabled(choice_ == AgentChoice::fullAccessReviewer &&
                               providers_->count() > 1);
        help = choice_ == AgentChoice::fullAccessReviewer
                   ? tr("Reviews with Full access; FaifoCode checks the branch after each review.")
                   : tr("The reviewer runs on Claude, which keeps a review read-only. Codex, "
                        "Antigravity and Grok Build can review only with Full access.");
        if (!hasChoice())
            help = tr("The reviewer needs Claude. Set up Claude in Settings → Agents.");
    }
    providerRow_->setHelp(help);
}

void TeamAgentChooser::select(const TeamAgent& current) {
    const QSignalBlocker block(providers_);
    int index = providers_->findData(current.provider);
    if (index < 0 || !providerEnabled(providers_, index))
        index = providers_->findData(QLatin1String(team_agents::reviewerProvider));
    if (index < 0 || !providerEnabled(providers_, index))
        for (index = 0; index < providers_->count() && !providerEnabled(providers_, index);)
            ++index;
    providers_->setCurrentIndex(index < providers_->count() ? index : 0);
    fillModels(current.model);
    fillEfforts(current.effort);
}

void TeamAgentChooser::setModels(const QVariantList& models) {
    setModels(models, team_agents::carried(models, agent(), agent()));
}

void TeamAgentChooser::setModels(const QVariantList& models, const TeamAgent& current) {
    entries_ = models;
    fillProviders();
    select(current);
    emit modelsChanged();
}

void TeamAgentChooser::fillModels(const QString& model) {
    const QSignalBlocker block(models_);
    models_->clear();
    for (const QVariant& value : modelsOf(entries_, providers_->currentData().toString())) {
        const QVariantMap entry = value.toMap();
        const QString id = entry.value(QStringLiteral("model")).toString();
        const QString name = entry.value(QStringLiteral("displayName")).toString();
        models_->addItem(name.isEmpty() ? id : name, id);
    }
    const int index = models_->findData(model);
    models_->setCurrentIndex(index >= 0 ? index : 0);
}

void TeamAgentChooser::fillEfforts(const QString& effort) {
    efforts_->clear();
    const QVariantMap model = entry(
        entries_, {providers_->currentData().toString(), models_->currentData().toString(), {}});
    for (const QVariant& value :
         model.value(QStringLiteral("supportedReasoningEfforts")).toList()) {
        const QString id = value.toMap().value(QStringLiteral("reasoningEffort")).toString();
        if (!id.isEmpty())
            efforts_->addItem(id, id);
    }
    const QString wanted = effort.isEmpty()
                               ? model.value(QStringLiteral("defaultReasoningEffort")).toString()
                               : effort;
    const int index = efforts_->findData(wanted);
    efforts_->setCurrentIndex(index >= 0 ? index : 0);
    efforts_->setEnabled(efforts_->count() > 1);
}

bool TeamAgentChooser::hasChoice() const {
    for (int index = 0; index < providers_->count(); ++index)
        if (providerEnabled(providers_, index))
            return true;
    return false;
}

TeamAgent TeamAgentChooser::agent() const {
    return {providers_->currentData().toString(), models_->currentData().toString(),
            efforts_->currentData().toString()};
}

faifo::Dialog* TeamAgentChooser::present(QWidget* anchor, const QString& role,
                                         const QVariantList& models, const TeamAgent& current,
                                         const AgentChoice choice,
                                         std::function<void(const TeamAgent&)> chosen) {
    auto* dialog = new faifo::Dialog(tr("Model & context · %1").arg(role), anchor);
    dialog->setObjectName(QStringLiteral("teamAgentDialog"));
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* chooser = new TeamAgentChooser(models, current, choice);
    dialog->setBody(chooser);
    dialog->setCardWidth(420);
    auto* cancel = dialog->addButton(tr("Cancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* use = dialog->addButton(tr("Use"), faifo::ButtonVariant::Primary);
    use->setObjectName(QStringLiteral("teamAgentUse"));
    use->setEnabled(chooser->hasChoice());
    QObject::connect(chooser, &TeamAgentChooser::modelsChanged, use,
                     [use, chooser] { use->setEnabled(chooser->hasChoice()); });
    QObject::connect(use, &QAbstractButton::clicked, dialog,
                     [dialog, chooser, chosen = std::move(chosen)] {
                         chosen(chooser->agent());
                         dialog->accept();
                     });
    dialog->open();
    return dialog;
}

} // namespace faifocode

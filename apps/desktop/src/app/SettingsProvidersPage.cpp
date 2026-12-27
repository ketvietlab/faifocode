#include "app/SettingsProvidersPage.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "RetiredProviders.h"
#include "agent/ProviderRuntimeStatus.h"
#include "agent/ProviderSetupGuide.h"
#include "app/AgentInstallPanel.h"
#include "app/ProviderSetupCard.h"
#include "app/SettingsClaudeAnalytics.h"
#include "app/SettingsIdleCompaction.h"
#include "app/SettingsRows.h"

#include <QAbstractButton>
#include <QClipboard>
#include <QDesktopServices>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

QLabel* textLabel(const QString& text, const QString& objectName, QWidget* parent) {
    auto* value = new QLabel(text, parent);
    value->setObjectName(objectName);
    value->setWordWrap(true);
    return value;
}

QLabel* selectableLabel(const QString& text, const QString& objectName, QWidget* parent) {
    auto* value = textLabel(text, objectName, parent);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return value;
}

QString versionText(const QJsonObject& provider) {
    const QJsonObject components = provider.value(QStringLiteral("components")).toObject();
    const QString claudeCode = components.value(QStringLiteral("claude_code")).toString();
    const QString version = provider.value(QStringLiteral("version")).toString();
    if (!claudeCode.isEmpty())
        return SettingsProvidersPage::tr("Agent SDK %1 · Claude Code %2")
            .arg(version.isEmpty() ? QStringLiteral("?") : version, claudeCode);
    return version.isEmpty() ? SettingsProvidersPage::tr("Unknown") : version;
}

faifo::BadgeTone statusTone(const QString& status) {
    if (status == QStringLiteral("supported") || status == QStringLiteral("bundled"))
        return faifo::BadgeTone::Success;
    if (status == QStringLiteral("outdated") || status == QStringLiteral("missing"))
        return faifo::BadgeTone::Danger;
    return faifo::BadgeTone::Warning;
}

} // namespace

SettingsProvidersPage::SettingsProvidersPage(Fetcher fetcher, QWidget* parent,
                                             SettingsClaudeCredentials::Requester credentials)
    : QWidget(parent), fetcher_(std::move(fetcher)) {
    setObjectName(QStringLiteral("settingsWorkspaceProviders"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 8, 24);
    layout->setSpacing(0);
    layout->addWidget(
        textLabel(tr("Providers"), QStringLiteral("settingsWorkspaceSectionTitle"), this));
    layout->addSpacing(7);
    layout->addWidget(textLabel(tr("The agents FaifoCode can run on this computer and the "
                                   "versions it finds. Set up only the ones you use."),
                                QStringLiteral("settingsWorkspaceIntro"), this));
    layout->addSpacing(20);
    // The mock's status row: the summary, then Check again beside it.
    auto* statusRow = new QHBoxLayout;
    statusRow->setSpacing(12);
    status_ = textLabel(tr("Checking provider versions…"), QStringLiteral("providersStatus"), this);
    statusRow->addWidget(status_);
    auto* recheck = new faifo::Button(tr("Check again"), faifo::ButtonVariant::Secondary, this);
    recheck->setControlSize(faifo::ControlSize::Small);
    recheck->setObjectName(QStringLiteral("providersRecheck"));
    statusRow->addWidget(recheck);
    statusRow->addStretch(1);
    layout->addLayout(statusRow);
    layout->addSpacing(20);
    list_ = new QWidget(this);
    listLayout_ = new QVBoxLayout(list_);
    listLayout_->setContentsMargins(0, 0, 0, 0);
    listLayout_->setSpacing(16);
    layout->addWidget(list_);
    layout->addSpacing(20);
    layout->addWidget(settings_rows::divider(this));
    layout->addSpacing(20);
    layout->addWidget(new SettingsIdleCompaction(credentials, this));
    layout->addSpacing(20);
    layout->addWidget(settings_rows::divider(this));
    layout->addSpacing(20);
    layout->addWidget(new SettingsClaudeCredentials(credentials, this));
    layout->addWidget(new SettingsClaudeAnalytics(std::move(credentials), this));
    layout->addStretch(1);

    connect(recheck, &QAbstractButton::clicked, this, [this] { refresh(true); });
    QTimer::singleShot(0, this, [this] { refresh(); });
}

QString SettingsProvidersPage::statusText(const QString& status) {
    if (status == QStringLiteral("supported") || status == QStringLiteral("bundled"))
        return tr("Ready");
    if (status == QStringLiteral("newer"))
        return tr("Newer than tested");
    if (status == QStringLiteral("outdated"))
        return tr("Update required");
    if (status == QStringLiteral("missing"))
        return tr("Not installed");
    return tr("Version unknown");
}

void SettingsProvidersPage::setInstallStatus(ProviderRuntimeStatus* status) {
    installs_ = status;
    if (status == nullptr)
        return;
    // The status polls while an install is waited for; this page then reads again.
    connect(status, &ProviderRuntimeStatus::changed, this, [this](const QVariantMap& state) {
        const QVariantMap cards = state.value(QStringLiteral("installs")).toMap();
        // A running Check again redraws when it answers.
        if (cards != drawn_ && !providers_.isEmpty() && checking_.isEmpty())
            refresh();
    });
    // The status asked FaifoEngine to check again; this page reads what it found. Queued: the
    // answer may come inside the click of a button the redraw deletes.
    connect(
        status, &ProviderRuntimeStatus::checked, this,
        [this] {
            if (!checking_.isEmpty())
                refresh();
        },
        Qt::QueuedConnection);
}

void SettingsProvidersPage::refresh(const bool recheck) {
    if (!fetcher_) {
        apply({}, tr("FaifoEngine is not available."));
        return;
    }
    const quint64 generation = ++generation_;
    status_->setText(tr("Checking provider versions…"));
    const QPointer<SettingsProvidersPage> guard(this);
    fetcher_(recheck, [this, guard, generation](const QJsonArray& providers, const QString& error) {
        if (guard.isNull() || generation != generation_)
            return;
        apply(providers, error);
    });
}

void SettingsProvidersPage::apply(const QJsonArray& providers, const QString& error) {
    // An older FaifoEngine still reports a retired agent.
    providers_ = {};
    for (const QJsonValue& value : providers)
        if (!retired_providers::contains(
                value.toObject().value(QStringLiteral("provider")).toString()))
            providers_.append(value);
    while (QLayoutItem* item = listLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (!error.isEmpty()) {
        checking_.clear(); // a later refresh is not this check's answer
        status_->setText(tr("Provider versions could not be checked: %1").arg(error));
        emit refreshed();
        return;
    }
    int attention = 0;
    int missing = 0;
    int installed = 0;
    const QSet<QString> checked = std::exchange(checking_, {});
    const QString remoteHost = installs_ ? installs_->remoteHost() : QString();
    const QVariantMap cards =
        ProviderRuntimeStatus::stateFrom(providers_, remoteHost,
                                         installs_ ? installs_->typed() : QVariantMap{},
                                         ProviderRuntimeStatus::keptVersions(providers_))
            .value(QStringLiteral("installs"))
            .toMap();
    drawn_ = installs_ ? installs_->state().value(QStringLiteral("installs")).toMap() : cards;
    for (const QJsonValue& value : std::as_const(providers_)) {
        const QJsonObject provider = value.toObject();
        const QString id = provider.value(QStringLiteral("provider")).toString();
        const QString status = provider.value(QStringLiteral("status")).toString();
        // A provider that cannot start a turn shows its setup guide (#170); a capacity or plan
        // error is about one model and never reaches Settings.
        QVariantMap guide = provider_setup::guide(provider, {}, {}, remoteHost);
        if (guide.value(QStringLiteral("transient")).toBool())
            guide.clear();
        // Not installed is a choice, and newer than tested still works: neither needs attention.
        if (status == QStringLiteral("missing"))
            ++missing;
        else {
            ++installed;
            if (!guide.isEmpty() || status == QStringLiteral("outdated") ||
                status == QStringLiteral("unknown"))
                ++attention;
        }

        auto* card = new QWidget(list_);
        card->setObjectName(QStringLiteral("providerRuntime-%1").arg(id));
        auto* column = new QVBoxLayout(card);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        // One line: the name, its status badge and version, and the update command to copy.
        auto* heading = new QHBoxLayout;
        heading->setSpacing(10);
        auto* name = textLabel(provider.value(QStringLiteral("name")).toString(),
                               QStringLiteral("settingsWorkspaceSubheading"), card);
        name->setWordWrap(false);
        heading->addWidget(name);
        const bool guided = !guide.isEmpty();
        const QVariantMap install = cards.value(id).toMap();
        const QString tone =
            (install.isEmpty() ? guide : install).value(QStringLiteral("tone")).toString();
        auto* badge =
            new faifo::Badge(!install.isEmpty() ? install.value(QStringLiteral("badge")).toString()
                             : guided           ? guide.value(QStringLiteral("badge")).toString()
                                                : statusText(status),
                             install.isEmpty() && !guided        ? statusTone(status)
                             : tone == QStringLiteral("danger")  ? faifo::BadgeTone::Danger
                             : tone == QStringLiteral("success") ? faifo::BadgeTone::Success
                             : tone == QStringLiteral("accent")  ? faifo::BadgeTone::Accent
                                                                 : faifo::BadgeTone::Warning,
                             card);
        badge->setObjectName(QStringLiteral("providerRuntimeStatus"));
        badge->setProperty("providerStatus", status);
        badge->setProperty("setupId", guide.value(QStringLiteral("id")));
        const QString message = provider.value(QStringLiteral("message")).toString();
        // Why a version is newer than tested is a detail; the badge carries it.
        if (status == QStringLiteral("newer"))
            badge->setToolTip(message);
        heading->addWidget(badge);
        if (!guided && status != QStringLiteral("missing")) {
            auto* version = selectableLabel(versionText(provider),
                                            QStringLiteral("providerRuntimeVersion"), card);
            version->setWordWrap(false);
            heading->addWidget(version);
        }
        heading->addStretch(1);
        const QString update = provider.value(QStringLiteral("update_command")).toString();
        if (!guided && !update.isEmpty() && status != QStringLiteral("bundled") &&
            status != QStringLiteral("missing")) {
            auto* copy =
                new faifo::Button(tr("Copy update command"), faifo::ButtonVariant::Ghost, card);
            copy->setControlSize(faifo::ControlSize::Small);
            copy->setObjectName(QStringLiteral("providerRuntimeUpdate"));
            copy->setProperty("command", update);
            copy->setToolTip(update);
            connect(copy, &QAbstractButton::clicked, this,
                    [update] { QGuiApplication::clipboard()->setText(update); });
            heading->addWidget(copy);
        }
        column->addLayout(heading);
        if (!install.isEmpty()) {
            auto* panel = new AgentInstallPanel(install, card);
            connect(panel, &AgentInstallPanel::typeRequested, this,
                    [this](const QString& provider, const QString& command) {
                        if (installs_)
                            installs_->noteTyped(provider, command);
                        emit typeInTerminalRequested(command);
                    });
            connect(panel, &AgentInstallPanel::checkRequested, this,
                    [this, panel](const QString& provider) {
                        checking_.insert(provider);
                        panel->setChecking(true);
                        if (installs_)
                            installs_->checkInstall(provider);
                        else
                            refresh(true);
                    });
            connect(panel, &AgentInstallPanel::dismissRequested, this,
                    [this](const QString& provider) {
                        if (installs_)
                            installs_->dismissInstall(provider);
                        refresh();
                    });
            connect(panel, &AgentInstallPanel::linkRequested, this,
                    &SettingsProvidersPage::linkRequested);
            // Setting up a provider that is not installed is optional: its card opens on
            // request, unless the user is already part way through it.
            const QString phase = install.value(QStringLiteral("phase")).toString();
            if (status == QStringLiteral("missing") && !checked.contains(id) &&
                (phase == QStringLiteral("install") || phase == QStringLiteral("node"))) {
                panel->setVisible(false);
                auto* show = new faifo::Button(tr("Set up"), faifo::ButtonVariant::Ghost, card);
                show->setControlSize(faifo::ControlSize::Small);
                show->setObjectName(QStringLiteral("providerRuntimeShowSetup"));
                show->setAccessibleName(
                    tr("Set up %1").arg(install.value(QStringLiteral("name")).toString()));
                connect(show, &QAbstractButton::clicked, card, [panel, show] {
                    panel->setVisible(true);
                    show->setVisible(false);
                });
                heading->addWidget(show);
            }
            column->addWidget(panel);
            listLayout_->addWidget(card);
            continue;
        }
        if (guided) {
            // The guide's facts, then the guide itself, as the mock's provider section.
            auto* facts = new QGridLayout;
            facts->setHorizontalSpacing(16);
            facts->setVerticalSpacing(4);
            facts->setColumnStretch(1, 1);
            int row = 0;
            for (const QVariant& entry : guide.value(QStringLiteral("rows")).toList()) {
                const QVariantList pair = entry.toList();
                facts->addWidget(textLabel(pair.value(0).toString(),
                                           QStringLiteral("settingsWorkspaceHelp"), card),
                                 row, 0, Qt::AlignTop);
                facts->addWidget(selectableLabel(pair.value(1).toString(),
                                                 QStringLiteral("providerRuntimeValue"), card),
                                 row++, 1);
            }
            column->addLayout(facts);
            auto* setup = new ProviderSetupCard(guide, card);
            if (checked.contains(id))
                setup->showStillFailing();
            connect(setup, &ProviderSetupCard::checkAgainRequested, this, [this, setup, id] {
                checking_.insert(id);
                setup->setChecking(true);
                refresh(true);
            });
            connect(setup, &ProviderSetupCard::typeInTerminalRequested, this,
                    &SettingsProvidersPage::typeInTerminalRequested);
            connect(setup, &ProviderSetupCard::actionRequested, this,
                    [this](const QString& action) {
                        emit sectionRequested(action.mid(QStringLiteral("settings/").size()));
                    });
            // Setting up a provider that is not installed is optional: its guide opens on
            // request, unless it was just checked again and is still not there.
            if (status == QStringLiteral("missing") && !checked.contains(id)) {
                setup->setVisible(false);
                auto* show =
                    new faifo::Button(tr("How to install"), faifo::ButtonVariant::Ghost, card);
                show->setControlSize(faifo::ControlSize::Small);
                show->setObjectName(QStringLiteral("providerRuntimeShowSetup"));
                connect(show, &QAbstractButton::clicked, card, [setup, show] {
                    setup->setVisible(true);
                    show->setVisible(false);
                });
                heading->addWidget(show);
            }
            column->addWidget(setup);
            listLayout_->addWidget(card);
            continue;
        }
        // The second line: where it runs from, in full on hover.
        const QString executable = provider.value(QStringLiteral("executable")).toString();
        if (!executable.isEmpty()) {
            auto* path = selectableLabel(executable, QStringLiteral("providerRuntimePath"), card);
            path->setWordWrap(false);
            path->setToolTip(executable);
            // A long path is cut at the card's edge rather than widening the page.
            path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            column->addWidget(path);
        }
        // The supported range matters only when this version is outside it or unknown.
        const QString minimum = provider.value(QStringLiteral("minimum")).toString();
        const QString newest = provider.value(QStringLiteral("newest_tested")).toString();
        if (!minimum.isEmpty() &&
            (status == QStringLiteral("outdated") || status == QStringLiteral("unknown")))
            column->addWidget(
                textLabel(tr("Supports %1 or newer · tested up to %2").arg(minimum, newest),
                          QStringLiteral("providerRuntimeRange"), card));
        if (!message.isEmpty() && status != QStringLiteral("newer"))
            column->addWidget(textLabel(message, QStringLiteral("settingsWorkspaceHelp"), card));
        listLayout_->addWidget(card);
    }
    // tools/ci/msix_smoke.ps1 waits for one of these lines as proof that FaifoEngine answered.
    status_->setText(attention == 1   ? tr("1 provider needs attention.")
                     : attention > 1  ? tr("%1 providers need attention.").arg(attention)
                     : installed == 0 ? tr("No agents are installed yet.")
                     : missing == 0   ? tr("All providers are ready.")
                                      : tr("All installed providers are ready."));
    emit refreshed();
}

} // namespace faifocode

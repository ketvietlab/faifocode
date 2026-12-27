#include "teams/SidebarAgentChangeDialog.h"

#include "agent/ProviderDisplay.h"

#include "FaifoBadge.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamProviderDialog.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QPointer>
#include <QScrollArea>
#include <QVBoxLayout>

namespace faifocode {

namespace {

QString tr(const char* text) {
    return QCoreApplication::translate("SidebarAgentChangeDialog", text);
}

QString countText(const char* singular, const char* plural, const int count) {
    return count == 1 ? tr(singular) : tr(plural).arg(count);
}

faifo::BadgeTone tone(const AgentChangeWhen when) {
    switch (when) {
    case AgentChangeWhen::NextMessage:
    case AgentChangeWhen::NextTurn:
        return faifo::BadgeTone::Info;
    case AgentChangeWhen::AfterThisTurn:
        return faifo::BadgeTone::Warning;
    case AgentChangeWhen::Unchanged:
        return faifo::BadgeTone::Neutral;
    case AgentChangeWhen::NeedsFullAccess:
    case AgentChangeWhen::CannotReview:
        break;
    }
    return faifo::BadgeTone::Danger;
}

QString badgeText(const AgentChangeWhen when) {
    switch (when) {
    case AgentChangeWhen::NextMessage:
        return tr("Next message");
    case AgentChangeWhen::NextTurn:
        return tr("Next turn");
    case AgentChangeWhen::AfterThisTurn:
        return tr("After this turn");
    case AgentChangeWhen::Unchanged:
        return tr("Unchanged");
    case AgentChangeWhen::NeedsFullAccess:
    case AgentChangeWhen::CannotReview:
        break;
    }
    return tr("Not switched");
}

// Why a reviewing member stays; this dialog never gives a team Full access.
QString heldReason(const AgentChangeWhen when, const QString& provider) {
    return when == AgentChangeWhen::NeedsFullAccess
               ? tr("%1 reviews only with Full access, which is not given here. Use Change "
                    "provider… on the team.")
                     .arg(provider)
               : tr("%1 cannot review.").arg(provider);
}

QString title(const AgentChangeRow& row) {
    return row.number.isEmpty() ? row.name : QStringLiteral("#%1 · %2").arg(row.number, row.name);
}

QString detail(const AgentChangeRow& row) {
    QStringList parts{row.member() ? row.teamName : tr("Conversation")};
    if (row.member())
        parts.append(team_roles::label(row.role));
    parts.append(provider_display::name(row.current.provider));
    if (row.running)
        parts.append(tr("running"));
    if (!row.pending.isEmpty())
        parts.append(tr("switches to %1 at its next turn")
                         .arg(provider_display::name(row.pending.provider)));
    return parts.join(QStringLiteral(" · "));
}

} // namespace

SidebarAgentChangeForm::SidebarAgentChangeForm(Services services, AgentChangeSelection selection,
                                               const QVariantList& models, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(std::move(selection)),
      models_(usable(models)), fields_(new QWidget(this)),
      chooser_(new TeamAgentChooser(models_, suggested(models_), AgentChoice::team, fields_)),
      blocked_(new faifo::Banner(faifo::BannerTone::Warning, {}, {}, fields_)),
      summary_(new faifo::Banner(faifo::BannerTone::Info, {}, {}, fields_)),
      results_(new QWidget(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* fields = new QVBoxLayout(fields_);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(team_page::px(12));
    fields->addWidget(chooser_);
    blocked_->setObjectName(QStringLiteral("agentChangeBlocked"));
    fields->addWidget(blocked_);

    auto* panel = new team_page::Panel(fields_);
    panel->setObjectName(QStringLiteral("agentChangeList"));
    auto* rows = new QVBoxLayout(panel);
    rows->setContentsMargins(1, 1, 1, 1);
    rows->setSpacing(0);
    for (const AgentChangeRow& entry : std::as_const(selection_.rows)) {
        auto* row = new team_page::Row(panel, rows->count() > 0);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(team_page::px(16), team_page::px(8), team_page::px(16),
                                 team_page::px(8));
        line->setSpacing(team_page::px(12));
        auto* choice =
            new faifo::Choice(title(entry), detail(entry), faifo::ToggleKind::Checkbox, row);
        choice->setObjectName(QStringLiteral("agentChangeRow_") + entry.key);
        choice->setChecked(true);
        auto* badge = new faifo::Badge({}, faifo::BadgeTone::Neutral, row);
        badge->setObjectName(QStringLiteral("agentChangeBadge_") + entry.key);
        line->addWidget(choice, 1);
        line->addWidget(badge, 0, Qt::AlignVCenter);
        rows->addWidget(row);
        choices_.insert(entry.key, choice);
        badges_.insert(entry.key, badge);
        connect(choice, &QAbstractButton::toggled, this, &SidebarAgentChangeForm::describe);
    }
    fields->addWidget(panel);

    summary_->setObjectName(QStringLiteral("agentChangeSummary"));
    fields->addWidget(summary_);
    layout->addWidget(fields_);
    results_->setObjectName(QStringLiteral("agentChangeResults"));
    results_->hide();
    layout->addWidget(results_);
    layout->addStretch(1);

    connect(chooser_->providers(), &QComboBox::currentIndexChanged, this,
            &SidebarAgentChangeForm::describe);
    connect(chooser_->modelSelect(), &QComboBox::currentIndexChanged, this,
            &SidebarAgentChangeForm::describe);
    // The effort select has no accessor; its changes reach the labels through this one.
    for (auto* select : chooser_->findChildren<faifo::Select*>())
        if (select != chooser_->providers() && select != chooser_->modelSelect())
            connect(select, &QComboBox::currentIndexChanged, this,
                    &SidebarAgentChangeForm::describe);
    describe();
}

QSize SidebarAgentChangeForm::minimumSizeHint() const {
    return {QWidget::minimumSizeHint().width(), 0};
}

QVariantList SidebarAgentChangeForm::usable(const QVariantList& models) const {
    const QStringList unusable = services_.unusable ? services_.unusable() : QStringList{};
    QVariantList result;
    for (const QVariant& model : models)
        if (!unusable.contains(model.toMap().value(QStringLiteral("provider")).toString()))
            result.append(model);
    return result;
}

TeamAgent SidebarAgentChangeForm::suggested(const QVariantList& models) const {
    QJsonArray members;
    for (const AgentChangeRow& row : selection_.rows)
        members.append(QJsonObject{{QStringLiteral("provider"), row.current.provider}});
    return team_agents::defaultFor(models,
                                   team_provider::suggested({{QStringLiteral("members"), members}},
                                                            team_agents::readyProviders(models)));
}

void SidebarAgentChangeForm::setModels(const QVariantList& models) {
    const QVariantList next = usable(models);
    if (next == models_ || showsResults_ || isSending())
        return;
    const TeamAgent current = chooser_->agent();
    const TeamAgent fresh = suggested(next);
    const bool untouched = current == suggested(models_);
    models_ = next;
    chooser_->setModels(next, untouched ? fresh : team_agents::carried(next, current, fresh));
    describe();
}

QSet<QString> SidebarAgentChangeForm::checked() const {
    QSet<QString> result;
    for (auto it = choices_.cbegin(); it != choices_.cend(); ++it)
        if (it.value()->isChecked())
            result.insert(it.key());
    return result;
}

AgentChangePlan SidebarAgentChangeForm::plan() const {
    return agentChangePlan(selection_, checked(), chooser_->agent());
}

bool SidebarAgentChangeForm::canSubmit() const {
    if (chooser_->agent().isEmpty() || isSending() || showsResults_)
        return false;
    const AgentChangePlan current = plan();
    return !current.conversations.isEmpty() || !current.teams.isEmpty();
}

void SidebarAgentChangeForm::describe() {
    const QString provider = provider_display::name(chooser_->agent().provider);
    const AgentChangePlan current = plan();
    const QSet<QString> chosen = checked();
    bool messages = false;
    bool turns = false;
    AgentChangeWhen held = AgentChangeWhen::Unchanged;
    for (const AgentChangeRow& row : std::as_const(selection_.rows)) {
        const AgentChangeWhen when = current.when.value(row.key);
        faifo::Badge* badge = badges_.value(row.key);
        badge->setText(badgeText(when));
        badge->setTone(tone(when));
        badge->setVisible(chosen.contains(row.key));
        if (!chosen.contains(row.key))
            continue;
        messages = messages || when == AgentChangeWhen::NextMessage;
        turns =
            turns || when == AgentChangeWhen::NextTurn || when == AgentChangeWhen::AfterThisTurn;
        if (when == AgentChangeWhen::NeedsFullAccess || when == AgentChangeWhen::CannotReview)
            held = when;
    }
    blocked_->setVisible(held != AgentChangeWhen::Unchanged || !lostProvider_.isEmpty());
    if (!lostProvider_.isEmpty()) {
        blocked_->setTitle(tr("%1 is no longer ready").arg(lostProvider_));
        blocked_->setMessage(tr("Nothing was changed. Check the agent, then press Change agent."));
    } else if (held != AgentChangeWhen::Unchanged) {
        blocked_->setTitle(tr("A reviewer stays on its agent"));
        blocked_->setMessage(heldReason(held, provider));
    }
    QStringList lines;
    if (messages)
        lines << tr("A conversation off a team switches with your next message to it. A turn that "
                    "a schedule, a job or another agent starts before that still runs on its "
                    "current agent.");
    if (turns)
        lines << tr("A team member switches at its next turn.");
    for (const QString& team : current.defaultChanges)
        lines << tr("The default agent of %1 changes to %2 too.").arg(team, provider);
    for (const QString& team : current.defaultKept)
        lines << tr("%1 keeps its default agent: not every member moves.").arg(team);
    if (messages || turns) {
        summary_->setTitle(tr("Each conversation starts a fresh context"));
        lines << tr("The new agent reads the conversation so far as a transcript. No running turn "
                    "is interrupted.");
    } else if (!current.teams.isEmpty()) {
        summary_->setTitle(tr("Only the team's default changes"));
    } else {
        summary_->setTitle(tr("Nothing to change"));
        lines << tr("No checked conversation moves to %1.").arg(provider);
    }
    summary_->setMessage(lines.join(QLatin1Char(' ')));
    emit changed();
}

void SidebarAgentChangeForm::submit() {
    if (!canSubmit())
        return;
    // A provider may have signed out since the list was last read.
    lostProvider_.clear();
    if (const QString chosenProvider = chooser_->agent().provider;
        services_.unusable && services_.unusable().contains(chosenProvider)) {
        lostProvider_ = provider_display::name(chosenProvider);
        const QVariantList listed = models_;
        setModels(listed);
        return;
    }
    sent_ = chooser_->agent();
    const AgentChangePlan current = plan();
    const QString provider = provider_display::name(sent_.provider);
    const QSet<QString> chosen = checked();
    const auto failed = [](const QString& reason) {
        return Result{.badge = tr("Not switched"),
                      .line = tr("Not switched: %1").arg(reason),
                      .tone = int(faifo::BadgeTone::Danger)};
    };
    // Lines nothing is sent for are settled now.
    for (const AgentChangeRow& row : std::as_const(selection_.rows)) {
        const AgentChangeWhen when = current.when.value(row.key);
        if (!chosen.contains(row.key))
            continue;
        if (when == AgentChangeWhen::Unchanged)
            outcomes_.insert(row.key, {.badge = badgeText(when),
                                       .line = tr("Already on %1").arg(provider),
                                       .tone = int(tone(when))});
        else if (when == AgentChangeWhen::NeedsFullAccess || when == AgentChangeWhen::CannotReview)
            outcomes_.insert(row.key, failed(heldReason(when, provider)));
    }
    // Counted before anything is sent: an answer may come at once.
    waiting_ = int(current.conversations.size() + current.teams.size());
    fields_->setEnabled(false);
    emit changed();
    const QPointer<SidebarAgentChangeForm> alive(this);

    for (const AgentChangeRow& row : std::as_const(selection_.rows)) {
        if (!current.conversations.contains(row.key))
            continue;
        services_.apply(row, sent_, [alive, key = row.key, provider, failed](const QString& error) {
            if (!alive)
                return;
            alive->outcomes_.insert(
                key, error.isEmpty()
                         ? Result{.badge = tr("Next message"),
                                  .line = tr("Switches to %1 with your next message").arg(provider),
                                  .tone = int(faifo::BadgeTone::Info),
                                  .moved = true}
                         : failed(error));
            alive->answered();
        });
    }

    for (const AgentChangeTeamRequest& request : current.teams) {
        QString name;
        for (const QJsonObject& team : std::as_const(selection_.teams))
            if (team.value(QStringLiteral("id")).toString() == request.teamId)
                name = team.value(QStringLiteral("name")).toString();
        const bool movesDefault = current.defaultChanges.contains(name);
        auto reply = [alive, request, provider, failed, name,
                      movesDefault](const QJsonObject& result, const QString& error) {
            if (!alive)
                return;
            QHash<QString, QJsonObject> members;
            for (const QJsonValue& value : result.value(QStringLiteral("results")).toArray())
                members.insert(value.toObject().value(QStringLiteral("session_id")).toString(),
                               value.toObject());
            const QString refusal = result.value(QStringLiteral("error_message")).toString();
            for (const QString& key : request.sessions) {
                // Shown as already there, whatever the whole team's request says of it.
                if (alive->outcomes_.contains(key))
                    continue;
                if (!error.isEmpty()) {
                    alive->outcomes_.insert(key, failed(refusal.isEmpty() ? error : refusal));
                    continue;
                }
                const QJsonObject member = members.value(key);
                const QString status = member.value(QStringLiteral("status")).toString();
                const bool moved = status == QStringLiteral("pending");
                const bool after = member.value(QStringLiteral("applies")).toString() ==
                                   QStringLiteral("after_current_turn");
                alive->outcomes_.insert(
                    key, {.badge = team_provider::resultBadge(member),
                          .line = team_provider::resultLine(member, alive->sent_.provider),
                          .tone = int(
                              moved ? (after ? faifo::BadgeTone::Warning : faifo::BadgeTone::Info)
                              : status == QStringLiteral("unchanged") ? faifo::BadgeTone::Neutral
                                                                      : faifo::BadgeTone::Danger),
                          .moved = moved});
            }
            if (movesDefault && error.isEmpty())
                alive->movedDefaults_.append(name);
            else if (movesDefault)
                alive->failedDefaults_.append(tr("The default agent of %1 was not changed: %2")
                                                  .arg(name, refusal.isEmpty() ? error : refusal));
            alive->answered();
        };
        const QString key = TeamCommands::key(request.teamId, QStringLiteral("provider"));
        if (!services_.teams->commands()->send(key, {}, QStringLiteral("team.provider.set"),
                                               request.payload, reply))
            reply({}, tr("The agent of %1 is already being changed.").arg(name));
    }
}

void SidebarAgentChangeForm::answered() {
    if (--waiting_ == 0)
        showResults();
}

void SidebarAgentChangeForm::showResults() {
    auto* layout = new QVBoxLayout(results_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(16));
    const QString provider = provider_display::name(sent_.provider);
    int moved = 0;
    int refused = 0;
    for (const Result& outcome : std::as_const(outcomes_)) {
        moved += outcome.moved ? 1 : 0;
        refused += outcome.tone == int(faifo::BadgeTone::Danger) ? 1 : 0;
    }
    QStringList lines;
    if (refused > 0)
        lines << countText("1 conversation was not switched; its line says why.",
                           "%1 conversations were not switched; their lines say why.", refused);
    for (const QString& team : std::as_const(movedDefaults_))
        lines << tr("The default agent of %1 is now %2.").arg(team, provider);
    lines << failedDefaults_;
    auto* banner =
        new faifo::Banner(refused > 0 || !failedDefaults_.isEmpty() ? faifo::BannerTone::Warning
                                                                    : faifo::BannerTone::Info,
                          moved == 0   ? tr("No conversation moves")
                          : moved == 1 ? tr("1 conversation moves to %1").arg(provider)
                                       : tr("%1 conversations move to %2").arg(moved).arg(provider),
                          lines.join(QLatin1Char(' ')), results_);
    banner->setObjectName(QStringLiteral("agentChangeDone"));
    layout->addWidget(banner);

    auto* panel = new team_page::Panel(results_);
    auto* rows = new QVBoxLayout(panel);
    rows->setContentsMargins(1, 1, 1, 1);
    rows->setSpacing(0);
    for (const AgentChangeRow& entry : std::as_const(selection_.rows)) {
        const auto outcome = outcomes_.constFind(entry.key);
        if (outcome == outcomes_.cend())
            continue;
        auto* row = new team_page::Row(panel, rows->count() > 0);
        auto* column = new QVBoxLayout(row);
        column->setContentsMargins(team_page::px(16), team_page::px(12), team_page::px(16),
                                   team_page::px(12));
        column->setSpacing(team_page::px(4));
        auto* name = new team_page::Text(title(entry), row, team_page::Text::Fit::Elide);
        name->setType(14, QFont::Medium);
        auto* badge = new faifo::Badge(outcome->badge, faifo::BadgeTone(outcome->tone), row);
        badge->setObjectName(QStringLiteral("agentChangeResultBadge_") + entry.key);
        auto* top = new QHBoxLayout;
        top->setSpacing(team_page::px(12));
        top->addWidget(name, 1);
        top->addWidget(badge, 0, Qt::AlignVCenter);
        column->addLayout(top);
        auto* line = new team_page::Text((entry.member() ? entry.teamName : tr("Conversation")) +
                                             QStringLiteral(" · ") + outcome->line,
                                         row);
        line->setObjectName(QStringLiteral("agentChangeResultLine_") + entry.key);
        line->setType(12);
        line->setTone(outcome->tone == int(faifo::BadgeTone::Danger)
                          ? QStringLiteral("danger")
                          : QStringLiteral("text-secondary"));
        column->addWidget(line);
        rows->addWidget(row);
    }
    layout->addWidget(panel);
    fields_->hide();
    results_->show();
    showsResults_ = true;
    emit resultsShown();
}

faifo::Dialog* SidebarAgentChangeForm::present(QWidget* anchor, Services services,
                                               AgentChangeSelection selection,
                                               const QVariantList& models) {
    const int count = int(selection.rows.size());
    auto* dialog = new faifo::Dialog(
        countText("Change agent for 1 conversation", "Change agent for %1 conversations", count),
        anchor);
    dialog->setObjectName(QStringLiteral("sidebarAgentChangeDialog"));
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* form = new SidebarAgentChangeForm(std::move(services), std::move(selection), models);
    QScrollArea* scroll = team_dialogs::scrolling(form, anchor);
    dialog->setBody(scroll);
    dialog->setCardWidth(560);
    const auto fit = [dialog, scroll, form] { team_dialogs::fitBody(dialog, scroll, form); };
    auto* cancel = dialog->addButton(tr("Cancel"));
    cancel->setObjectName(QStringLiteral("agentChangeCancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* send = dialog->addButton(tr("Change agent"), faifo::ButtonVariant::Primary);
    send->setObjectName(QStringLiteral("agentChangeAccept"));
    const auto label = [send, cancel, form] {
        send->setEnabled(form->canSubmit());
        // What is already sent is not withdrawn by closing.
        cancel->setText(form->isSending() ? tr("Close") : tr("Cancel"));
    };
    label();
    QObject::connect(form, &SidebarAgentChangeForm::changed, send, label);
    QObject::connect(form, &SidebarAgentChangeForm::changed, scroll, fit);
    QObject::connect(send, &QAbstractButton::clicked, form, &SidebarAgentChangeForm::submit);
    QObject::connect(form, &SidebarAgentChangeForm::resultsShown, dialog, [cancel, send, fit] {
        send->hide();
        cancel->setText(tr("Done"));
        fit();
    });
    dialog->open();
    fit();
    form->chooser()->providers()->setFocus();
    return dialog;
}

} // namespace faifocode

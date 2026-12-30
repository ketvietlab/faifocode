#include "teams/TeamLeaderUpdates.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoTextField.h"
#include "FaifoToast.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamLeaderHoldField.h"
#include "teams/TeamPageParts.h"

#include <QButtonGroup>
#include <QCoreApplication>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QScrollArea>
#include <QVBoxLayout>

#include <memory>

namespace faifocode {
namespace {

const QString kKey = QStringLiteral("leader_updates");

QString tr(const char* text) { return QCoreApplication::translate("TeamLeaderUpdates", text); }

} // namespace

bool holdsLeaderUpdates(const QJsonObject& team) { return team.contains(kKey); }

QString leaderUpdatesSummary(const QJsonObject& team) {
    const auto own = leader_updates::fromJson(team.value(kKey));
    return own ? leader_updates::summary(*own) : tr("As in Settings");
}

LeaderGathering leaderGathering(const QJsonObject& team) {
    const QJsonObject waiting = team.value(QStringLiteral("leader_waiting")).toObject();
    return {.count = waiting.value(QStringLiteral("count")).toInt(),
            .dueAt = QDateTime::fromString(waiting.value(QStringLiteral("due_at")).toString(),
                                           Qt::ISODateWithMs)};
}

QString LeaderGathering::title() const {
    return count == 1 ? tr("Gathering 1 update") : tr("Gathering %1 updates").arg(count);
}

QString LeaderGathering::nextTurn() const {
    // No update is held for longer than 15 minutes.
    const qint64 left = QDateTime::currentDateTimeUtc().secsTo(dueAt);
    if (!dueAt.isValid() || left < 0 || left > 16 * 60)
        return {};
    return tr("next turn at %1")
        .arg(QLocale().toString(dueAt.toLocalTime().time(), QLocale::ShortFormat));
}

QString LeaderGathering::explanation() const {
    QStringList parts{title()};
    if (const QString next = nextTurn(); !next.isEmpty())
        parts << next;
    return parts.join(QStringLiteral(", ")) + QStringLiteral(".\n") +
           tr("The leader reads them together, in one turn. A message from you starts it at once.");
}

faifo::Dialog* teamLeaderUpdates(QWidget* anchor, TeamDirectory* teams, const QJsonObject& listed) {
    const QString id = listed.value(QStringLiteral("id")).toString();
    // The menu may have been open while another client changed the team.
    const QJsonObject team = teams->team(id).value_or(listed);
    const QString name = team.value(QStringLiteral("name")).toString();
    const auto own = leader_updates::fromJson(team.value(kKey));

    auto* dialog = new faifo::Dialog(tr("Leader updates for %1").arg(name), anchor);
    dialog->setObjectName(QStringLiteral("teamLeaderUpdatesDialog"));
    // The kit's dialog hides when it finishes; this one is made for one change.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);

    auto* form = new QWidget;
    // A choice's least height is that of its narrowest shape, which is far taller than the one
    // it has here. The scroll area then takes the form's height at its real width.
    form->setMinimumHeight(1);
    auto* follow = new faifo::Choice(tr("Use the values from Settings"), tr("Reading them…"),
                                     faifo::ToggleKind::Radio, form);
    follow->setObjectName(QStringLiteral("teamLeaderUpdatesFollow"));
    auto* set = new faifo::Choice(tr("Set for this team"), {}, faifo::ToggleKind::Radio, form);
    set->setObjectName(QStringLiteral("teamLeaderUpdatesOwn"));
    auto* group = new QButtonGroup(form);
    group->addButton(follow);
    group->addButton(set);
    (own ? set : follow)->setChecked(true);

    auto* fields = new QWidget(form);
    auto* routine = new TeamLeaderHoldField(TeamLeaderHoldField::Kind::Routine,
                                            tr("Hold routine updates"), fields);
    routine->setObjectName(QStringLiteral("teamLeaderUpdatesRoutine"));
    auto* reply = new TeamLeaderHoldField(TeamLeaderHoldField::Kind::Reply,
                                          tr("Hold replies to the leader"), fields);
    reply->setObjectName(QStringLiteral("teamLeaderUpdatesReply"));
    auto* info =
        new faifo::Checkbox(tr("Send information-only updates with the next update"), fields);
    info->setObjectName(QStringLiteral("teamLeaderUpdatesInfo"));
    info->setWordWrap(true);
    const auto show = [routine, reply, info](const leader_updates::Values& values) {
        routine->load(values.routineSeconds);
        reply->load(values.replySeconds);
        info->setChecked(values.infoRides);
    };
    show(own.value_or(leader_updates::Values{}));
    auto* column = new QVBoxLayout(fields);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(team_page::px(12));
    column->addWidget(new faifo::FieldRow(
        tr("Hold routine updates"), routine,
        tr("Idle developers, tasks ready to merge, messages that need no reply."), fields));
    column->addWidget(new faifo::FieldRow(tr("Hold replies to the leader"), reply,
                                          tr("Answers to what the leader asked."), fields));
    column->addWidget(info);
    auto* applies = new QLabel(tr("Applies from the next update."), form);
    styleTeamFormText(applies, TeamFormText::Help);
    auto* failure = team_dialogs::banner(faifo::BannerTone::Danger, {}, {}, form);
    failure->setObjectName(QStringLiteral("teamLeaderUpdatesFailure"));
    failure->hide();
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(12));
    for (QWidget* part : {static_cast<QWidget*>(follow), static_cast<QWidget*>(set), fields,
                          static_cast<QWidget*>(applies), static_cast<QWidget*>(failure)})
        layout->addWidget(part);
    QScrollArea* scroll = team_dialogs::scrolling(form, anchor);
    dialog->setBody(scroll);
    dialog->setCardWidth(540);

    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    auto* save = dialog->addButton(tr("Save"), faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("teamLeaderUpdatesSave"));
    const auto saving = std::make_shared<bool>(false);
    const auto chosen = [=]() -> std::optional<leader_updates::Values> {
        if (follow->isChecked())
            return std::nullopt;
        return leader_updates::Values{routine->seconds(), reply->seconds(), info->isChecked()};
    };
    const auto refresh = [=] {
        form->setEnabled(!*saving);
        fields->setEnabled(set->isChecked());
        const auto values = chosen();
        const bool valid = !values || (values->routineSeconds >= 0 && values->replySeconds >= 0);
        save->setEnabled(!*saving && valid && values != own);
        team_dialogs::fitBody(dialog, scroll, form);
    };
    QObject::connect(group, &QButtonGroup::buttonClicked, dialog, refresh);
    for (TeamLeaderHoldField* hold : {routine, reply}) {
        QObject::connect(hold, &TeamLeaderHoldField::edited, dialog, refresh);
        QObject::connect(hold, &TeamLeaderHoldField::submitted, save, &QAbstractButton::click);
    }
    QObject::connect(info, &QAbstractButton::clicked, dialog, refresh);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);

    const QString key = TeamCommands::key(id, kKey);
    // A save that takes long says so on the button.
    teams->commands()->bind(save, key);
    const QPointer<QWidget> window(anchor->window());
    QObject::connect(save, &QAbstractButton::clicked, dialog, [=] {
        if (*saving || !save->isEnabled() || teams->commands()->isPending(key))
            return;
        const auto values = chosen();
        const QJsonValue value =
            values ? QJsonValue(leader_updates::toJson(*values)) : QJsonValue(QJsonValue::Null);
        failure->hide();
        *saving = true;
        refresh();
        const QPointer<faifo::Dialog> alive(dialog);
        teams->commands()->send(
            key, {}, QStringLiteral("team.update"),
            {{QStringLiteral("team_id"), id}, {kKey, value}},
            [=](const QJsonObject& result, const QString& error) {
                const QString message = result.value(QStringLiteral("error_message")).toString();
                const QString wrong = error.isEmpty() || message.isEmpty() ? error : message;
                if (alive && alive->isOpen()) {
                    *saving = false;
                    refresh();
                    if (!wrong.isEmpty()) {
                        failure->setMessage(
                            tr("%1 Your changes are still here; save again.").arg(wrong));
                        failure->show();
                        refresh();
                        save->setFocus();
                        return;
                    }
                    alive->accept();
                }
                if (window)
                    faifo::Toast::showMessage(
                        window,
                        wrong.isEmpty() ? tr("%1: leader updates saved").arg(name)
                                        : tr("%1: leader updates were not saved").arg(name),
                        wrong.isEmpty() ? faifo::ToastTone::Success : faifo::ToastTone::Neutral);
            });
    });

    // What following Settings means now; a team without its own values starts from them.
    const QPointer<faifo::Dialog> reading(dialog);
    teams->request(
        QStringLiteral("team.settings.get"), {}, [=](const QJsonObject& result, const QString&) {
            if (!reading)
                return;
            const auto settings = leader_updates::fromJson(
                result.value(QStringLiteral("settings")).toObject().value(kKey));
            follow->setDescription(settings ? leader_updates::summary(*settings) : QString{});
            if (settings && follow->isChecked())
                show(*settings);
            refresh();
        });
    dialog->open();
    refresh();
    team_dialogs::keepFitted(dialog, scroll, form);
    (own ? set : follow)->setFocus();
    return dialog;
}

} // namespace faifocode

#include "teams/TeamSharedRules.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoTextArea.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogBody.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QCoreApplication>
#include <QPointer>
#include <QScrollArea>
#include <QTextEdit>
#include <QVBoxLayout>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamSharedRules", text); }

} // namespace

faifo::Dialog* teamSharedRules(QWidget* anchor, TeamDirectory* teams, const QJsonObject& listed) {
    const QString id = listed.value("id").toString();
    const QJsonObject team = teams->team(id).value_or(listed);
    const auto revision = team.value("shared_rules_revision").toInteger();
    const auto maximum = team.value("shared_rules_max_bytes").toInteger();
    const QString saved = team.value("shared_rules").toString();
    const bool readOnly = !teams->isAvailable() || maximum <= 0;
    const QString key = TeamCommands::key(id, QStringLiteral("shared_rules"));

    auto* dialog = new faifo::Dialog(tr("Shared rules"), anchor);
    dialog->setObjectName(QStringLiteral("teamSharedRulesDialog"));
    dialog->setCardWidth(530);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);

    auto* form = new QWidget;
    auto* layout = new QVBoxLayout(form);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(8));
    layout->setSizeConstraint(QLayout::SetMinimumSize);
    auto* hint = new team_page::Text(
        tr("Version %1. Team members get these rules on their next turn. Save an empty field to "
           "clear them.")
            .arg(revision),
        form);
    hint->setWordWrap(true);
    hint->setTone(QStringLiteral("text-secondary"));
    layout->addWidget(hint);
    auto* field = new faifo::TextArea(form);
    field->setMinimumLines(4);
    field->setMaximumLines(7);
    auto* editor = field->editor();
    editor->setObjectName(QStringLiteral("teamSharedRulesText"));
    editor->setAccessibleName(tr("Shared rules"));
    editor->setPlainText(saved);
    editor->setReadOnly(readOnly);
    editor->setTabChangesFocus(true);
    layout->addWidget(field);
    auto* count = new team_page::Text({}, form);
    count->setObjectName(QStringLiteral("teamSharedRulesCount"));
    count->setTone(QStringLiteral("text-secondary"));
    count->setWordWrap(true);
    layout->addWidget(count);
    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(team_page::px(8));
    auto* scroll = team_dialogs::scrolling(form, anchor);
    column->addWidget(scroll);
    auto* failure =
        team_dialogs::banner(faifo::BannerTone::Danger, tr("Rules could not be saved"), {}, body);
    failure->setObjectName(QStringLiteral("teamSharedRulesFailure"));
    failure->hide();
    column->addWidget(failure);
    dialog->setBody(body);

    auto* cancel =
        dialog->addButton(readOnly ? tr("Close") : tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    if (readOnly) {
        count->setText(teams->unavailableReason());
    } else {
        auto* save = dialog->addButton(tr("Save"), faifo::ButtonVariant::Primary);
        save->setObjectName(QStringLiteral("teamSharedRulesSave"));
        const auto refresh = [=] {
            const QString text = editor->toPlainText();
            const auto bytes = text.toUtf8().size();
            count->setText(tr("%1 of %2 UTF-8 bytes").arg(bytes).arg(maximum));
            save->setText(editor->isReadOnly() ? tr("Saving…") : tr("Save"));
            save->setEnabled(bytes <= maximum && text.trimmed() != saved && !editor->isReadOnly());
        };
        QObject::connect(editor, &QTextEdit::textChanged, dialog, refresh);
        QObject::connect(save, &QAbstractButton::clicked, dialog, [=] {
            if (teams->commands()->isPending(key))
                return;
            failure->hide();
            const QString text = editor->toPlainText().trimmed();
            editor->setReadOnly(true);
            refresh();
            const QPointer<faifo::Dialog> alive(dialog);
            teams->commands()->send(
                key, {}, QStringLiteral("team.rules.update"),
                {{"team_id", id}, {"expected_rules_revision", revision}, {"shared_rules", text}},
                [=](const QJsonObject& reply, const QString& error) {
                    if (!alive || !alive->isOpen())
                        return;
                    const auto confirmed = reply.value("team").toObject();
                    if (error.isEmpty() && confirmed.value("shared_rules").toString() == text &&
                        confirmed.value("shared_rules_revision").toInteger() == revision + 1) {
                        alive->accept();
                        return;
                    }
                    const QString message = error.isEmpty()
                                                ? tr("FaifoEngine did not confirm the new rules.")
                                                : reply.value("error_message").toString(error);
                    failure->setMessage(message);
                    failure->show();
                    editor->setReadOnly(false);
                    refresh();
                    team_dialogs::fitBody(alive, scroll, form);
                    editor->setFocus();
                });
        });
        refresh();
    }
    dialog->open();
    team_dialogs::fitBody(dialog, scroll, form);
    team_dialogs::keepFitted(dialog, scroll, form);
    editor->setFocus();
    return dialog;
}

} // namespace faifocode

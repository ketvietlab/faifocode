#include "teams/TeamPage.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoTextArea.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QFileDialog>
#include <QPointer>
#include <QSaveFile>
#include <QTextEdit>
#include <QVBoxLayout>

namespace faifocode {

void TeamPage::buildPlanDocument() {
    auto* section = new faifo::Banner(faifo::BannerTone::Info, tr("Planning"), {}, column_);
    section->setObjectName("teamPlanDocument");
    auto* open = section->setAction(tr("Open plan"));
    open->setObjectName("teamPlanDocumentOpen");
    open->setEnabled(teams_->isAvailable());
    const auto key = commandKey("plan-document-read");
    teams_->commands()->bind(open, key, "open");
    auto* status = new team_page::Text({}, column_);
    status->setVisible(false);
    teams_->commands()->bindStatus(status, key);
    connect(open, &QAbstractButton::clicked, this, &TeamPage::openPlanDocument);
    layout_->addWidget(section);
    layout_->addWidget(status);
}

void TeamPage::openPlanDocument() {
    const QPointer<TeamPage> alive(this);
    const auto teamId = teamId_;
    teams_->commands()->send(
        commandKey("plan-document-read"), "open", "team.plan.get", {{"team_id", teamId}},
        [alive, teamId](const QJsonObject& plan, const QString& error) {
            if (!alive || alive->teamId_ != teamId || !error.isEmpty())
                return;
            const auto revision = plan.value("revision").toInteger(-1);
            if (revision < 0)
                return;
            // An engine that plans by pull request keeps this document read-only.
            const bool readOnly = alive->teams_->planPullRequestSupported();
            auto* dialog = new faifo::Dialog(
                readOnly ? alive->tr("Earlier team plan") : alive->tr("Team plan"), alive);
            dialog->setObjectName("teamPlanDocumentDialog");
            dialog->setCardWidth(690);
            auto* body = new QWidget;
            auto* layout = new QVBoxLayout(body);
            layout->setContentsMargins(0, 0, 0, 0);
            auto* input = new faifo::TextArea(body);
            auto* editor = input->editor();
            editor->setObjectName("teamPlanMarkdown");
            editor->setAccessibleName(alive->tr("Team plan Markdown"));
            editor->setPlainText(plan.value("markdown").toString());
            editor->setReadOnly(readOnly);
            editor->setPlaceholderText(alive->tr("# Plan\n\n## Next work"));
            layout->addWidget(input);
            auto* status = new team_page::Text({}, body);
            status->setObjectName("teamPlanSaveStatus");
            status->setTextFormat(Qt::PlainText);
            status->setWordWrap(true);
            const bool previousUnavailable = plan.value("previous_unavailable").toBool();
            status->setVisible(previousUnavailable);
            if (previousUnavailable)
                status->setText(alive->tr("The previous plan file could not be read."));
            layout->addWidget(status);
            dialog->setBody(body);
            auto* exportFile =
                dialog->addButton(alive->tr("Save as Markdown"), faifo::ButtonVariant::Secondary);
            auto* close = dialog->addButton(alive->tr("Close"), faifo::ButtonVariant::Secondary);
            connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
            connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
            connect(exportFile, &QAbstractButton::clicked, dialog, [dialog, editor, status] {
                const auto path = QFileDialog::getSaveFileName(
                    dialog, tr("Save plan as Markdown"), "team-plan.md", tr("Markdown (*.md)"));
                if (path.isEmpty())
                    return;
                const QByteArray markdown = editor->toPlainText().toUtf8();
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || file.write(markdown) != markdown.size() ||
                    !file.commit()) {
                    status->setText(tr("The Markdown file could not be saved."));
                    status->show();
                }
            });
            if (readOnly) {
                dialog->open();
                return;
            }
            auto* save = dialog->addButton(alive->tr("Save plan"), faifo::ButtonVariant::Primary);
            save->setObjectName("teamPlanSave");
            const QPointer<faifo::Dialog> liveDialog(dialog);
            auto* commands = alive->teams_->commands();
            const auto saveKey = TeamCommands::key(teamId, "plan-document-write");
            commands->bind(save, saveKey);
            commands->bindStatus(status, saveKey);
            connect(save, &QAbstractButton::clicked, dialog,
                    [commands, saveKey, teamId, revision, editor, liveDialog] {
                        editor->setReadOnly(true);
                        const bool started = commands->send(
                            saveKey, {}, "team.plan.save",
                            {{"team_id", teamId},
                             {"expected_revision", revision},
                             {"markdown", editor->toPlainText()}},
                            [liveDialog, editor](const QJsonObject&, const QString& failure) {
                                if (!liveDialog)
                                    return;
                                if (failure.isEmpty())
                                    liveDialog->accept();
                                else
                                    editor->setReadOnly(false);
                            });
                        if (!started)
                            editor->setReadOnly(false);
                    });
            dialog->open();
        });
}

} // namespace faifocode

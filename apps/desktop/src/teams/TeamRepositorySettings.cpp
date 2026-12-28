#include "teams/TeamRepositorySettings.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QPointer>
#include <QTextEdit>
#include <QVBoxLayout>

namespace faifocode {

namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamRepositorySettings", text); }

faifo::TextField* field(const QString& name, const QString& accessibleName, const QString& text,
                        QWidget* parent) {
    auto* edit = new faifo::TextField(parent);
    edit->setObjectName(name);
    edit->setAccessibleName(accessibleName);
    edit->setText(text);
    return edit;
}

void confirmDocuments(faifo::Dialog* anchor, const QJsonObject& preview,
                      std::function<void()> confirmed) {
    auto* dialog = new faifo::Dialog(tr("Confirm documents for the destination"), anchor);
    dialog->setObjectName("teamPlanningDocumentsPreview");
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* destination =
        new team_page::Text(tr("Copy to %1 on %2")
                                .arg(preview.value("repository").toString(),
                                     preview.value("integration_branch").toString()),
                            body);
    destination->setTextFormat(Qt::PlainText);
    destination->setWordWrap(true);
    layout->addWidget(destination);
    QStringList contents;
    for (const auto& entry : preview.value("documents").toArray()) {
        const auto document = entry.toObject();
        contents.append(document.value("path").toString() + "\n\n" +
                        document.value("text").toString());
    }
    auto* text = new faifo::TextArea(body);
    text->editor()->setObjectName("teamPlanningDocumentContents");
    text->editor()->setAccessibleName(tr("Selected document contents"));
    text->editor()->setPlainText(contents.join(QStringLiteral("\n\n")));
    text->editor()->setReadOnly(true);
    text->setMinimumLines(8);
    layout->addWidget(text);
    dialog->setBody(body);
    dialog->setCardWidth(620);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* copy = dialog->addButton(tr("Copy documents and switch"), faifo::ButtonVariant::Primary);
    copy->setObjectName("teamPlanningDocumentsConfirm");
    QObject::connect(copy, &QAbstractButton::clicked, dialog,
                     [dialog, confirmed = std::move(confirmed)] {
                         dialog->accept();
                         confirmed();
                     });
    dialog->open();
    cancel->setFocus();
}

} // namespace

faifo::Dialog* teamRepositorySettings(QWidget* anchor, TeamDirectory* teams,
                                      const QJsonObject& team) {
    const QString teamId = team.value(QStringLiteral("id")).toString();
    const QString repository = team.value(QStringLiteral("repository")).toString();
    const QString branch = team.value(QStringLiteral("integration_branch")).toString();
    const bool planning = team.value("planning_repository_switch").toBool();
    const auto revision = team.value("revision");
    auto* dialog = new faifo::Dialog(
        tr("Repository for %1").arg(team.value(QStringLiteral("name")).toString()), anchor);
    dialog->setObjectName(QStringLiteral("teamRepositoryDialog"));
    // The kit's dialog hides when it finishes; this one is made for one change.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(team_page::px(10));

    auto* pathLine = new QWidget(body);
    auto* pathLayout = new QHBoxLayout(pathLine);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(team_page::px(8));
    auto* path =
        field(QStringLiteral("teamRepositoryPath"), tr("Repository folder"), repository, pathLine);
    path->setPlaceholderText(teams->onMachine() ? QStringLiteral("/home/you/project")
                                                : QStringLiteral("/Users/you/dev/project"));
    auto* choose = new faifo::Button(tr("Choose…"), faifo::ButtonVariant::Ghost, pathLine);
    choose->setObjectName(QStringLiteral("teamRepositoryChoose"));
    pathLayout->addWidget(path, 1);
    pathLayout->addWidget(choose);
    // ADR 0144: This Mac's folder chooser cannot see the machine's folders.
    choose->setVisible(!teams->onMachine());
    QObject::connect(choose, &QAbstractButton::clicked, dialog, [dialog, path] {
        const QString chosen =
            QFileDialog::getExistingDirectory(dialog, tr("Choose the repository"), path->text());
        if (!chosen.isEmpty())
            path->setText(chosen);
    });
    layout->addWidget(new faifo::FieldRow(
        tr("Repository"), pathLine,
        tr("The main checkout of a Git repository. New tasks and tasks not started yet work "
           "there. Started tasks keep the repository, branch and worktree they began in; nothing "
           "on disk moves."),
        body));

    auto* integration =
        field(QStringLiteral("teamRepositoryBranch"), tr("Integration branch"), branch, body);
    integration->setPlaceholderText(QStringLiteral("integration"));
    layout->addWidget(new faifo::FieldRow(tr("Integration branch"), integration,
                                          tr("Its origin must have this branch. Fetch it first if "
                                             "it is new."),
                                          body));

    faifo::TextArea* documents = nullptr;
    if (planning) {
        layout->addWidget(new faifo::Banner(
            faifo::BannerTone::Info, tr("Start in a clean checkout"),
            tr("Planning stays open. Your current draft stays in its original checkout. "
               "The plan will need fresh checks in the destination."),
            body));
        documents = new faifo::TextArea(body);
        documents->setMinimumLines(2);
        documents->editor()->setObjectName("teamPlanningDocuments");
        documents->editor()->setAccessibleName(tr("Planning document paths"));
        documents->editor()->setPlaceholderText(QStringLiteral("docs/plan.md"));
        layout->addWidget(new faifo::FieldRow(
            tr("Documents to carry"), documents,
            tr("Optional. Enter one Markdown path per line from docs, specs or openspec. "
               "Leave blank to start clean."),
            body));
    }

    auto* reason = field(QStringLiteral("teamRepositoryReason"), tr("Reason"), {}, body);
    reason->setPlaceholderText(tr("Optional, shown in Updates"));
    layout->addWidget(new faifo::FieldRow(tr("Reason"), reason, {}, body));

    auto* refusal = new faifo::Banner(faifo::BannerTone::Danger, tr("Not saved"), {}, body);
    refusal->setObjectName(QStringLiteral("teamRepositoryRefusal"));
    refusal->hide();
    layout->addWidget(refusal);
    dialog->setBody(body);
    dialog->setCardWidth(560);

    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* save = dialog->addButton(planning ? tr("Switch repository") : tr("Save"),
                                   faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("teamRepositorySave"));
    const QString key = TeamCommands::key(teamId, QStringLiteral("repository"));
    teams->commands()->bind(save, key);
    if (documents)
        QObject::connect(documents, &faifo::TextArea::textChanged, dialog, [documents, save] {
            save->setText(documents->editor()->toPlainText().trimmed().isEmpty()
                              ? tr("Switch repository")
                              : tr("Preview documents"));
        });
    QObject::connect(
        save, &QAbstractButton::clicked, dialog,
        [dialog, teams, teamId, key, path, integration, reason, refusal, repository, branch,
         planning, revision, documents] {
            const QString chosen = path->text().trimmed();
            const QString chosenBranch = integration->text().trimmed();
            if (chosen == repository && chosenBranch == branch) {
                dialog->accept();
                return;
            }
            if (teams->commands()->isPending(key))
                return;
            QJsonObject payload{{QStringLiteral("team_id"), teamId},
                                {QStringLiteral("repository"), chosen},
                                {QStringLiteral("integration_branch"), chosenBranch}};
            if (planning) {
                payload.insert("planning_switch", true);
                payload.insert("expected_revision", revision);
            }
            if (!reason->text().trimmed().isEmpty())
                payload.insert(QStringLiteral("reason"), reason->text().trimmed());
            const QPointer<faifo::Dialog> alive(dialog);
            const auto report = [alive, refusal](const QJsonObject& result,
                                                 const QString& failure) {
                if (!alive)
                    return;
                const QString message = result.value(QStringLiteral("error_message")).toString();
                refusal->setMessage(message.isEmpty() ? failure : message);
                refusal->show();
            };
            const auto submit = [alive, teams, key, report](const QJsonObject& request) {
                if (alive)
                    teams->commands()->send(
                        key, {}, "team.update", request,
                        [alive, report](const QJsonObject& result, const QString& failure) {
                            if (!alive)
                                return;
                            if (failure.isEmpty())
                                alive->accept();
                            else
                                report(result, failure);
                        });
            };
            QJsonArray paths;
            if (documents)
                for (const auto& line : documents->editor()->toPlainText().split(u'\n'))
                    if (const auto name = line.trimmed(); !name.isEmpty())
                        paths.append(name);
            refusal->hide();
            if (paths.isEmpty()) {
                submit(payload);
                return;
            }
            payload.insert("documents", paths);
            teams->commands()->send(
                key, {}, "team.planning.repository.preview", payload,
                [alive, payload, report, submit](const QJsonObject& preview,
                                                 const QString& failure) mutable {
                    if (!alive)
                        return;
                    if (!failure.isEmpty() || preview.value("preview_id").toString().isEmpty()) {
                        report(preview,
                               failure.isEmpty() ? tr("The preview is unavailable.") : failure);
                        return;
                    }
                    payload.insert("preview_id", preview.value("preview_id"));
                    confirmDocuments(alive, preview, [submit, payload] { submit(payload); });
                });
        });
    dialog->open();
    return dialog;
}

} // namespace faifocode

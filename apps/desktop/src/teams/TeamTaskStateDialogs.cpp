#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamTaskForms.h"

#include <QButtonGroup>
#include <QJsonArray>
#include <QPointer>
#include <QVBoxLayout>

#include <memory>

// Change state and Close findings: the user's way past what the team's agents may do.

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

QJsonObject taskIn(const QJsonObject& team, const QString& taskId) {
    for (const auto& value : team.value(QStringLiteral("tasks")).toArray())
        if (value.toObject().value(QStringLiteral("id")).toString() == taskId)
            return value.toObject();
    return {};
}

Text* errorLine(QWidget* parent) {
    auto* error = new Text({}, parent);
    error->setObjectName(QStringLiteral("teamTaskFormError"));
    error->setTone(QStringLiteral("danger"));
    error->setVisible(false);
    return error;
}

void show(Text* error, const QString& message) {
    error->setText(message);
    error->setVisible(!message.isEmpty());
}

struct FindingRow final {
    QString id;
    faifo::Select* action{nullptr};
    faifo::TextField* criterion{nullptr};
};

} // namespace

QStringList TeamTaskForms::stateChanges(const QString& state) {
    QStringList changes;
    if (state.isEmpty() || state == QStringLiteral("done"))
        return changes;
    changes.append(QStringLiteral("done"));
    if (state != QStringLiteral("todo"))
        changes.append(QStringLiteral("todo"));
    if (state == QStringLiteral("todo") || state == QStringLiteral("in_progress"))
        changes.append(QStringLiteral("blocked"));
    return changes;
}

QList<QJsonObject> TeamTaskForms::openFindingsOf(const QJsonObject& task) {
    QList<QJsonObject> open;
    const QJsonObject record = task.value(QStringLiteral("review_findings")).toObject();
    if (record.value(QStringLiteral("legacy")).toBool(true) ||
        record.value(QStringLiteral("summary_only")).toBool())
        return open;
    for (const auto& value : record.value(QStringLiteral("findings")).toArray())
        if (value.toObject().value(QStringLiteral("status")).toString() == QStringLiteral("open"))
            open.append(value.toObject());
    return open;
}

faifo::Dialog* TeamTaskForms::openState(QWidget* anchor, TeamDirectory* teams,
                                        const QString& teamId, const QString& taskId) {
    const auto team = teams->team(teamId);
    const QJsonObject task = team ? taskIn(*team, taskId) : QJsonObject{};
    const QStringList changes = stateChanges(task.value(QStringLiteral("state")).toString());
    if (changes.isEmpty())
        return nullptr;
    auto* dialog = new faifo::Dialog(tr("Change the state of %1").arg(taskId), anchor);
    dialog->setObjectName(QStringLiteral("teamTaskStateDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // A finished dialog only hides: it goes, and the next opening builds a new one.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* fields = new QVBoxLayout(body);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(px(10));
    auto* group = new QButtonGroup(body);
    const auto choice = [&](const QString& state, const QString& title,
                            const QString& description) {
        if (!changes.contains(state))
            return;
        auto* option = new faifo::Choice(title, description, faifo::ToggleKind::Radio, body);
        option->setObjectName(QStringLiteral("teamTaskState_%1").arg(state));
        option->setProperty("state", state);
        group->addButton(option);
        fields->addWidget(option);
    };
    choice(QStringLiteral("done"), tr("Close the task"),
           tr("Done now, without a merge or a reviewer's verdict. Its branch is not merged; the "
              "history keeps your note."));
    choice(QStringLiteral("todo"), tr("Back to To do"),
           tr("Its owner lets go of it; the leader assigns it again."));
    choice(QStringLiteral("blocked"), tr("Block it"),
           tr("The work stops until someone answers your question."));
    group->buttons().first()->setChecked(true);
    auto* note = new faifo::TextArea(body);
    note->setObjectName(QStringLiteral("teamTaskStateNote"));
    note->setMinimumLines(3);
    note->setMaxLength(2000);
    auto* noteRow = new faifo::FieldRow(tr("Note"), note, {}, body);
    noteRow->setStacked(true);
    fields->addWidget(noteRow);
    auto* error = errorLine(body);
    fields->addWidget(error);
    const auto chosen = [group] {
        return group->checkedButton() ? group->checkedButton()->property("state").toString()
                                      : QString{};
    };
    const auto relabel = [chosen, note, noteRow] {
        const QString state = chosen();
        noteRow->setHelp(state == QStringLiteral("blocked") ? tr("The question that blocks it.")
                         : state == QStringLiteral("todo")  ? tr("Optional.")
                                                            : tr("Why it is done."));
        note->setPlaceholderText(state == QStringLiteral("blocked")
                                     ? tr("What must be answered before the work goes on?")
                                     : QString{});
    };
    QObject::connect(group, &QButtonGroup::buttonToggled, body, relabel);
    relabel();
    dialog->setBody(body);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* apply = dialog->addButton(tr("Change state"), faifo::ButtonVariant::Primary);
    apply->setObjectName(QStringLiteral("teamTaskStateApply"));
    const QString key = TeamCommands::key(teamId, QStringLiteral("task/%1/state").arg(taskId));
    teams->commands()->bind(apply, key);
    const QPointer<faifo::Dialog> asked(dialog);
    QObject::connect(apply, &QAbstractButton::clicked, dialog, [=] {
        const QString state = chosen();
        const QString text = note->text().trimmed();
        if (text.isEmpty() && state != QStringLiteral("todo")) {
            note->setInvalid(true);
            return show(error, state == QStringLiteral("blocked")
                                   ? tr("Write the question that blocks the task.")
                                   : tr("Write why the task is done."));
        }
        note->setInvalid(false);
        show(error, {});
        QJsonObject payload{{QStringLiteral("team_id"), teamId},
                            {QStringLiteral("task_id"), taskId},
                            {QStringLiteral("state"), state},
                            {QStringLiteral("note"), text}};
        if (state == QStringLiteral("done"))
            payload.insert(QStringLiteral("user_override"), true);
        teams->commands()->send(key, {}, QStringLiteral("team.task.move"), payload,
                                [asked, error](const QJsonObject&, const QString& refused) {
                                    if (!asked)
                                        return;
                                    show(error, refused);
                                    if (refused.isEmpty())
                                        asked->accept();
                                });
    });
    dialog->open();
    return dialog;
}

faifo::Dialog* TeamTaskForms::openFindings(QWidget* anchor, TeamDirectory* teams,
                                           const QString& teamId, const QString& taskId) {
    const auto team = teams->team(teamId);
    if (!team || taskIn(*team, taskId).isEmpty())
        return nullptr;
    auto* dialog = new faifo::Dialog(tr("Close the findings of %1").arg(taskId), anchor);
    dialog->setObjectName(QStringLiteral("teamTaskFindingsDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // A finished dialog only hides: it goes, and the next opening builds a new one.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    dialog->setCardWidth(640);
    auto* body = new QWidget;
    auto* fields = new QVBoxLayout(body);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(px(14));
    auto* intro = new Text(tr("Reading the findings…"), body);
    intro->setObjectName(QStringLiteral("teamTaskFindingsIntro"));
    intro->setTone(QStringLiteral("text-secondary"));
    fields->addWidget(intro);
    auto* list = new QWidget(body);
    auto* lines = new QVBoxLayout(list);
    lines->setContentsMargins(0, 0, 0, 0);
    lines->setSpacing(px(14));
    fields->addWidget(list);
    auto* note = new faifo::TextArea(body);
    note->setObjectName(QStringLiteral("teamTaskFindingsNote"));
    note->setMinimumLines(3);
    note->setMaxLength(2000);
    auto* noteRow = new faifo::FieldRow(
        tr("Note"), note, tr("Why these findings are closed. The history keeps it."), body);
    noteRow->setStacked(true);
    fields->addWidget(noteRow);
    auto* error = errorLine(body);
    fields->addWidget(error);
    dialog->setBody(body);
    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* apply = dialog->addButton(tr("Close findings"), faifo::ButtonVariant::Primary);
    apply->setObjectName(QStringLiteral("teamTaskFindingsApply"));
    apply->setEnabled(false);
    const QString key = TeamCommands::key(teamId, QStringLiteral("task/%1/findings").arg(taskId));
    teams->commands()->bind(apply, key);
    auto rows = std::make_shared<QList<FindingRow>>();
    const QPointer<faifo::Dialog> asked(dialog);

    // The team carries a summary only: the findings themselves come with the task.
    teams->request(
        QStringLiteral("team.task.get"),
        {{QStringLiteral("team_id"), teamId},
         {QStringLiteral("task_id"), taskId},
         {QStringLiteral("history_limit"), 1}},
        [=](const QJsonObject& result, const QString& refused) {
            if (!asked)
                return;
            const QList<QJsonObject> open =
                openFindingsOf(result.value(QStringLiteral("task")).toObject());
            if (!refused.isEmpty() || open.isEmpty()) {
                intro->setText(refused.isEmpty() ? tr("%1 has no open finding.").arg(taskId)
                                                 : refused);
                return;
            }
            intro->setText(tr("Accept each finding as it is, or hand it to another task, which "
                              "gets a criterion for it. Any severity; the reviewer's verdict "
                              "stays as it was."));
            const auto current = teams->team(teamId);
            for (const QJsonObject& finding : open) {
                FindingRow row{.id = finding.value(QStringLiteral("id")).toString()};
                auto* block = new QWidget(list);
                block->setObjectName(QStringLiteral("teamTaskFinding"));
                auto* column = new QVBoxLayout(block);
                column->setContentsMargins(0, 0, 0, 0);
                column->setSpacing(px(6));
                auto* title = new Text(
                    QStringLiteral("%1 · %2").arg(
                        row.id, finding.value(QStringLiteral("severity")).toString().toUpper()),
                    block);
                title->setType(13, QFont::Medium);
                column->addWidget(title);
                const QString closeWhen = finding.value(QStringLiteral("close_when")).toString();
                const QString evidence = finding.value(QStringLiteral("evidence")).toString();
                if (!closeWhen.isEmpty() || !evidence.isEmpty()) {
                    auto* detail = new Text(
                        closeWhen.isEmpty() ? evidence : tr("Close when: %1").arg(closeWhen),
                        block);
                    detail->setTone(QStringLiteral("text-secondary"));
                    column->addWidget(detail);
                }
                row.action = new faifo::Select(block);
                row.action->setObjectName(QStringLiteral("teamTaskFindingAction"));
                row.action->setAccessibleName(tr("What happens to %1").arg(row.id));
                row.action->addItem(tr("Accept it as it is"), QString{});
                if (current)
                    for (const auto& value : current->value(QStringLiteral("tasks")).toArray()) {
                        const QJsonObject other = value.toObject();
                        const QString id = other.value(QStringLiteral("id")).toString();
                        if (id != taskId && other.value(QStringLiteral("state")).toString() !=
                                                QStringLiteral("done"))
                            row.action->addItem(
                                tr("Hand it over to %1 · %2")
                                    .arg(id, other.value(QStringLiteral("title")).toString()),
                                id);
                    }
                column->addWidget(row.action);
                row.criterion = new faifo::TextField(block);
                row.criterion->setObjectName(QStringLiteral("teamTaskFindingCriterion"));
                row.criterion->setMaxLength(2000);
                row.criterion->setText(closeWhen);
                row.criterion->setPlaceholderText(tr("The criterion the other task gets"));
                row.criterion->setVisible(false);
                column->addWidget(row.criterion);
                QObject::connect(row.action, &QComboBox::currentIndexChanged, block,
                                 [action = row.action, criterion = row.criterion] {
                                     criterion->setVisible(
                                         !action->currentData().toString().isEmpty());
                                 });
                lines->addWidget(block);
                rows->append(row);
            }
            apply->setEnabled(true);
        });

    QObject::connect(apply, &QAbstractButton::clicked, dialog, [=] {
        const QString text = note->text().trimmed();
        if (text.isEmpty()) {
            note->setInvalid(true);
            return show(error, tr("Write why the findings are closed."));
        }
        note->setInvalid(false);
        QJsonArray findings;
        for (const FindingRow& row : *rows) {
            const QString target = row.action->currentData().toString();
            QJsonObject entry{{QStringLiteral("id"), row.id},
                              {QStringLiteral("status"), target.isEmpty()
                                                             ? QStringLiteral("accepted")
                                                             : QStringLiteral("handed_over")}};
            if (!target.isEmpty()) {
                const QString criterion = row.criterion->text().trimmed();
                if (criterion.isEmpty()) {
                    row.criterion->setInvalid(true);
                    return show(error,
                                tr("Write the criterion %1 gets for %2.").arg(target, row.id));
                }
                row.criterion->setInvalid(false);
                entry.insert(QStringLiteral("task"), target);
                entry.insert(QStringLiteral("criterion"), criterion);
            }
            findings.append(entry);
        }
        show(error, {});
        teams->commands()->send(key, {}, QStringLiteral("team.task.findings.close"),
                                {{QStringLiteral("team_id"), teamId},
                                 {QStringLiteral("task_id"), taskId},
                                 {QStringLiteral("findings"), findings},
                                 {QStringLiteral("note"), text}},
                                [asked, error](const QJsonObject&, const QString& refused) {
                                    if (!asked)
                                        return;
                                    show(error, refused);
                                    if (refused.isEmpty())
                                        asked->accept();
                                });
    });
    dialog->open();
    return dialog;
}

} // namespace faifocode

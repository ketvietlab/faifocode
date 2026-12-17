#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamTaskForms.h"

#include <QJsonArray>
#include <QPointer>
#include <QVBoxLayout>

// ADR 2026-12-09: removing one step of a task, with its criteria, after the user confirms.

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

} // namespace

faifo::Dialog* TeamTaskForms::openStepRemoval(QWidget* anchor, TeamDirectory* teams,
                                              const QString& teamId, const QString& taskId,
                                              const int step) {
    const auto team = teams->team(teamId);
    const QJsonObject task = team ? taskIn(*team, taskId) : QJsonObject{};
    const QJsonArray steps = task.value(QStringLiteral("steps")).toArray();
    if (step < 0 || step >= steps.size())
        return nullptr;
    const QString title = steps.at(step).toObject().value(QStringLiteral("title")).toString();
    QStringList criteria;
    for (const auto& value : task.value(QStringLiteral("criteria")).toArray())
        if (value.toObject().value(QStringLiteral("step")).toInt(-1) == step)
            criteria.append(value.toObject().value(QStringLiteral("text")).toString());

    auto* dialog =
        new faifo::Dialog(tr("Remove step %1 of %2?").arg(step + 1).arg(steps.size()), anchor);
    dialog->setObjectName(QStringLiteral("teamTaskStepRemoveDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // A finished dialog only hides: it goes, and the next opening builds a new one.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(px(10));
    auto* name = new Text(tr("Step %1 · %2").arg(step + 1).arg(title), body);
    name->setObjectName(QStringLiteral("teamTaskStepRemoveTitle"));
    name->setType(13, QFont::Medium);
    column->addWidget(name);
    auto* consequence = new Text(
        criteria.isEmpty()
            ? tr("The step leaves %1. The task's history keeps its title.").arg(taskId)
            : tr("The step and the criteria below leave %1. The task's history keeps them.")
                  .arg(taskId),
        body);
    consequence->setObjectName(QStringLiteral("teamTaskStepRemoveConsequence"));
    consequence->setTone(QStringLiteral("text-secondary"));
    column->addWidget(consequence);
    for (const QString& text : criteria) {
        auto* line = new Text(QStringLiteral("· ") + text, body);
        line->setTone(QStringLiteral("text-muted"));
        line->setType(12);
        column->addWidget(line);
    }
    auto* error = new Text({}, body);
    error->setObjectName(QStringLiteral("teamTaskFormError"));
    error->setTone(QStringLiteral("danger"));
    error->setVisible(false);
    column->addWidget(error);
    dialog->setBody(body);
    dialog->setCardWidth(500);

    auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* remove = dialog->addButton(tr("Remove step"), faifo::ButtonVariant::Danger);
    remove->setObjectName(QStringLiteral("teamTaskStepRemoveConfirm"));
    // One change to a task's steps at a time.
    const QString key = TeamCommands::key(teamId, QStringLiteral("task/%1/steps").arg(taskId));
    teams->commands()->bind(remove, key);
    const QPointer<faifo::Dialog> asked(dialog);
    QObject::connect(remove, &QAbstractButton::clicked, dialog, [=] {
        error->setVisible(false);
        teams->commands()->send(key, {}, QStringLiteral("team.task.step.remove"),
                                {{QStringLiteral("team_id"), teamId},
                                 {QStringLiteral("task_id"), taskId},
                                 {QStringLiteral("step"), step}},
                                [asked, error](const QJsonObject&, const QString& refused) {
                                    if (!asked)
                                        return;
                                    error->setText(refused);
                                    error->setVisible(!refused.isEmpty());
                                    if (refused.isEmpty())
                                        asked->accept();
                                });
    });
    dialog->open();
    return dialog;
}

} // namespace faifocode

// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningWorkflow.h"

#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoDialog.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"

#include <QHBoxLayout>
#include <QJsonObject>
#include <QPointer>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode::team_planning {
namespace {

using team_page::px;
using team_page::Text;
using Tr = TeamPage;

// Who does what, in order, for the chosen card.
QWidget* flowList(const bool specDriven, QWidget* parent) {
    auto* list = new QWidget(parent);
    list->setObjectName(QStringLiteral("teamPlanningFlow"));
    auto* rows = new QVBoxLayout(list);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(px(6));
    const QList<std::pair<QString, QString>> steps =
        specDriven
            ? QList<std::pair<
                  QString,
                  QString>>{{Tr::tr("Leader"),
                             Tr::tr("Writes the documents and asks you what is unclear.")},
                            {Tr::tr("Checks"),
                             Tr::tr("Missing or inconsistent parts are found before you read.")},
                            {Tr::tr("You"), Tr::tr("Merge the plan's pull request to approve it.")},
                            {Tr::tr("Team"),
                             Tr::tr("Works on the tasks; each requirement is checked at the end.")}}
            : QList<std::pair<QString, QString>>{
                  {Tr::tr("Leader"),
                   Tr::tr("Works out the plan with you and opens a pull request.")},
                  {Tr::tr("You"), Tr::tr("Merge the pull request to approve it.")},
                  {Tr::tr("Team"), Tr::tr("Works on the tasks the leader creates.")}};
    for (const auto& [who, what] : steps) {
        auto* row = new QWidget(list);
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        line->setSpacing(px(10));
        auto* name = new Text(who, row, Text::Fit::Elide);
        name->setType(13, QFont::DemiBold);
        name->setFixedWidth(px(58));
        line->addWidget(name, 0, Qt::AlignTop);
        auto* detail = new Text(what, row);
        detail->setType(13);
        detail->setTone(QStringLiteral("text-secondary"));
        line->addWidget(detail, 1);
        rows->addWidget(row);
    }
    return list;
}

QString problemSentence(const QString& code) {
    if (code == "wrong_head")
        return Tr::tr("The merged commit is not the checked revision.");
    if (code == "wrong_pull_request")
        return Tr::tr("The reported pull request is not the Planning pull request.");
    if (code == "wrong_repository" || code == "fork")
        return Tr::tr("The pull request does not come from the team's repository.");
    if (code == "wrong_branch")
        return Tr::tr("The pull request uses a different branch than Planning expects.");
    if (code == "closed")
        return Tr::tr("The pull request was closed without merging.");
    if (code == "draft")
        return Tr::tr("The pull request is still a draft.");
    if (code == "change_in_use")
        return Tr::tr("This change already belongs to another planning round.");
    if (code == "sdd_version_mismatch")
        return Tr::tr("This planning round uses a format the engine cannot verify.");
    // The engine may add codes; none of them is meant to be read by a person.
    return Tr::tr("Check the Planning documents in the pull request.");
}

} // namespace

WorkflowCards::WorkflowCards(QWidget* parent) : QWidget(parent) {
    setAccessibleName(Tr::tr("How should the leader plan?"));
    standard_ = new faifo::Choice(
        Tr::tr("Standard"),
        Tr::tr("The leader writes the plan its own way. Good for small or familiar work."),
        faifo::ToggleKind::Radio, this);
    standard_->setObjectName(QStringLiteral("teamPlanningWorkflowStandard"));
    specDriven_ = new faifo::Choice(
        Tr::tr("Spec-driven"),
        Tr::tr("The leader writes a specification, plan, checklist and task list. FaifoCode "
               "checks them before you approve and tracks delivery against them."),
        faifo::ToggleKind::Radio, this);
    specDriven_->setObjectName(QStringLiteral("teamPlanningWorkflowSpecDriven"));
    for (faifo::Choice* card : {standard_, specDriven_}) {
        card->setCheckable(true);
        card->setAutoExclusive(true);
        card->setAccessibleDescription(card->description());
        connect(card, &QAbstractButton::toggled, this, [this](const bool on) {
            if (on)
                emit workflowChanged(workflow());
        });
    }
    standard_->setChecked(true);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}

QSize WorkflowCards::sizeHint() const { return {px(540), heightForWidth(px(540))}; }

QSize WorkflowCards::minimumSizeHint() const { return {px(200), heightForWidth(px(540))}; }

int WorkflowCards::heightForWidth(const int width) const {
    if (stacked_ || width < px(500))
        return standard_->heightForWidth(width) + px(10) + specDriven_->heightForWidth(width);
    const int each = (width - px(10)) / 2;
    return qMax(standard_->heightForWidth(each), specDriven_->heightForWidth(each));
}

void WorkflowCards::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int height = heightForWidth(width());
    if (stacked_ || width() < px(500)) {
        for (faifo::Choice* card : {standard_, specDriven_}) {
            card->setMinimumSize(0, 0);
            card->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        }
        const int first = standard_->heightForWidth(width());
        standard_->setGeometry(0, 0, width(), first);
        specDriven_->setGeometry(0, first + px(10), width(), height - first - px(10));
    } else {
        const int each = (width() - px(10)) / 2;
        // Choice asks for its own height: both take the taller one.
        standard_->setFixedSize(each, height);
        specDriven_->setFixedSize(each, height);
        standard_->move(0, 0);
        specDriven_->move(width() - each, 0);
    }
    setFixedHeight(height);
}

QString WorkflowCards::workflow() const {
    return specDriven_->isChecked() ? QStringLiteral("spec_driven") : QStringLiteral("standard");
}

void WorkflowCards::setWorkflow(const QString& workflow) {
    (workflow == QStringLiteral("spec_driven") ? specDriven_ : standard_)->setChecked(true);
}

void openNewPlanning(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                     const QString& commandKey) {
    const auto team = teams->team(teamId);
    if (!team || team->value(QStringLiteral("planning")).toBool())
        return;
    auto* dialog = new faifo::Dialog(Tr::tr("New planning"), anchor);
    dialog->setObjectName(QStringLiteral("teamPlanningWorkflowDialog"));
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* fields = new QVBoxLayout(body);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(px(10));
    auto* question = new Text(Tr::tr("How should the leader plan?"), body);
    question->setType(12, QFont::DemiBold);
    question->setTone(QStringLiteral("text-secondary"));
    fields->addWidget(question);
    auto* cards = new WorkflowCards(body);
    cards->setObjectName(QStringLiteral("teamPlanningWorkflow"));
    cards->setStacked();
    if (team->value(QStringLiteral("planning_workflow_preference")).toString() ==
        QStringLiteral("spec_driven"))
        cards->setWorkflow(QStringLiteral("spec_driven"));
    fields->addWidget(cards);
    auto* steps = new QWidget(body);
    auto* stepsBox = new QVBoxLayout(steps);
    stepsBox->setContentsMargins(0, px(6), 0, 0);
    const auto describe = [steps, stepsBox](const QString& workflow) {
        while (QLayoutItem* item = stepsBox->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        stepsBox->addWidget(flowList(workflow == QStringLiteral("spec_driven"), steps));
    };
    describe(cards->workflow());
    QObject::connect(cards, &WorkflowCards::workflowChanged, steps, describe);
    fields->addWidget(steps);
    auto* status = new Text({}, body);
    status->setObjectName(QStringLiteral("teamPlanningDialogStatus"));
    status->setVisible(false);
    fields->addWidget(status);
    auto* cancel = dialog->addButton(Tr::tr("Cancel"), faifo::ButtonVariant::Ghost);
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* start = dialog->addButton(Tr::tr("Start planning"), faifo::ButtonVariant::Primary);
    start->setObjectName(QStringLiteral("teamPlanningWorkflowSubmit"));
    teams->commands()->bind(start, commandKey);
    teams->commands()->bindStatus(status, commandKey);
    // Spare height goes below the content, never between the question and the cards.
    fields->addStretch(1);
    auto* scroll = team_dialogs::scrolling(body, anchor);
    dialog->setBody(scroll);
    dialog->setCardWidth(600);
    // Wrapped lines make the body taller than its size hint says; it grows to them once it has
    // its width, up to the window's limit.
    const auto fit = [scroll, body] {
        QTimer::singleShot(0, scroll, [scroll, body] {
            const int wanted = body->layout()->totalHeightForWidth(scroll->viewport()->width());
            scroll->setMinimumHeight(qMin(wanted, scroll->maximumHeight()));
        });
    };
    QObject::connect(cards, &WorkflowCards::workflowChanged, scroll, fit);
    fit();
    QObject::connect(start, &QAbstractButton::clicked, dialog,
                     [teams, teamId, commandKey, dialog, cards] {
                         if (!teams->isAvailable() || !teams->planningSddSupported()) {
                             dialog->reject();
                             return;
                         }
                         const QPointer<faifo::Dialog> alive(dialog);
                         QJsonObject payload{{"team_id", teamId}, {"planning", true}};
                         teams->addPlanningWorkflow(payload, cards->workflow());
                         teams->commands()->send(commandKey, {}, "team.update", payload,
                                                 [alive](const QJsonObject&, const QString& error) {
                                                     if (alive && error.isEmpty())
                                                         alive->accept();
                                                 });
                     });
    dialog->open();
    cards
        ->findChild<faifo::Choice*>(cards->workflow() == QStringLiteral("spec_driven")
                                        ? QStringLiteral("teamPlanningWorkflowSpecDriven")
                                        : QStringLiteral("teamPlanningWorkflowStandard"))
        ->setFocus();
}

QString mergeBlockedText(const QString& code) {
    return Tr::tr("Merge verification blocked. %1").arg(problemSentence(code));
}

} // namespace faifocode::team_planning

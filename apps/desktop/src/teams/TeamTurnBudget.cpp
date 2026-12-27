#include "teams/TeamTurnBudget.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QPointer>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace faifocode {

namespace team_budget {

QString error(const QString& text, int* value) {
    static const QRegularExpression digits(QStringLiteral("^[0-9]{1,4}$"));
    const QString trimmed = text.trimmed();
    const int number = trimmed.toInt();
    if (!digits.match(trimmed).hasMatch() || number < fewest || number > most)
        return QCoreApplication::translate("TeamTurnBudget",
                                           "Automatic turns are a whole number from %1 to %2.")
            .arg(fewest)
            .arg(most);
    if (value)
        *value = number;
    return {};
}

void readGlobal(TeamDirectory* teams, QObject* context, std::function<void(int)> done) {
    if (!teams || !teams->isAvailable()) {
        done(standard);
        return;
    }
    const QPointer<QObject> alive(context);
    teams->request(QStringLiteral("team.settings.get"), {},
                   [alive, done = std::move(done)](const QJsonObject& result, const QString&) {
                       if (!alive)
                           return;
                       int budget = standard;
                       const QJsonValue value = result.value(QStringLiteral("settings"))
                                                    .toObject()
                                                    .value(QStringLiteral("turn_budget"));
                       if (value.isDouble() && value.toDouble() == unlimited)
                           budget = unlimited;
                       else if (!value.isDouble() ||
                                !error(QString::number(value.toInt()), &budget).isEmpty())
                           budget = standard;
                       done(budget);
                   });
}

QString usage(const QJsonObject& team) {
    if (team.value(QStringLiteral("turn_budget")).toInt(standard) == unlimited)
        return QCoreApplication::translate("TeamTurnBudget", "%1 automatic turns used, no limit")
            .arg(team.value(QStringLiteral("automatic_turns")).toInt());
    return QCoreApplication::translate("TeamTurnBudget", "%1 of %2 automatic turns used")
        .arg(team.value(QStringLiteral("automatic_turns")).toInt())
        .arg(team.value(QStringLiteral("turn_budget")).toInt(standard));
}

} // namespace team_budget

namespace {
constexpr int kNumberWidth = 72;
} // namespace

TeamTurnBudgetInput::TeamTurnBudgetInput(const QString& accessibleName, QWidget* parent)
    : QWidget(parent), field_(new faifo::TextField(this)),
      noLimit_(new faifo::Checkbox(tr("No limit"), this)) {
    field_->setAccessibleName(accessibleName);
    field_->setMaxLength(4);
    field_->setInputMethodHints(Qt::ImhDigitsOnly);
    field_->setText(QString::number(team_budget::standard));
    noLimit_->setObjectName(QStringLiteral("teamTurnBudgetNoLimit"));
    noLimit_->setAccessibleName(tr("%1: no limit").arg(accessibleName));
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(field_);
    row->addWidget(noLimit_);
    row->addStretch(1);
    setFocusProxy(field_);
    connect(field_, &QLineEdit::textEdited, this, &TeamTurnBudgetInput::edited);
    connect(noLimit_, &QAbstractButton::toggled, field_, &QWidget::setDisabled);
    connect(noLimit_, &QAbstractButton::clicked, this, [this] {
        limitChosen_ = true;
        emit limitChosen();
    });
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &TeamTurnBudgetInput::applyMetrics);
    applyMetrics();
}

void TeamTurnBudgetInput::applyMetrics() {
    field_->setFixedWidth(team_page::px(kNumberWidth));
    layout()->setSpacing(team_page::px(12));
    updateGeometry();
}

void TeamTurnBudgetInput::setBudget(const int budget) {
    limitChosen_ = false;
    noLimit_->setChecked(budget == team_budget::unlimited);
    if (budget != team_budget::unlimited)
        field_->setText(QString::number(budget));
    field_->setModified(false);
}

QString TeamTurnBudgetInput::error(int* budget) const {
    if (!noLimit_->isChecked())
        return team_budget::error(field_->text(), budget);
    if (budget)
        *budget = team_budget::unlimited;
    return {};
}

void TeamTurnBudgetInput::setProblem(const QString& message) {
    field_->setInvalid(!message.isEmpty());
    field_->setAccessibleDescription(message);
}

bool TeamTurnBudgetInput::isModified() const { return limitChosen_ || field_->isModified(); }

void TeamTurnBudgetInput::focusInput() {
    if (noLimit_->isChecked()) {
        noLimit_->setFocus();
        return;
    }
    field_->setFocus();
    field_->selectAll();
}

TeamTurnBudgetForm::TeamTurnBudgetForm(TeamDirectory* teams, const QJsonObject& team,
                                       QWidget* parent)
    : QWidget(parent), teams_(teams), teamId_(team.value(QStringLiteral("id")).toString()),
      budget_(team.value(QStringLiteral("turn_budget")).toInt(team_budget::standard)),
      input_(new TeamTurnBudgetInput(tr("Automatic turns"), this)) {
    setObjectName(QStringLiteral("teamTurnBudgetForm"));
    input_->field()->setObjectName(QStringLiteral("teamTurnBudget"));
    input_->setBudget(budget_);
    const int used = team.value(QStringLiteral("automatic_turns")).toInt();
    const bool budgetPaused =
        team.value(QStringLiteral("paused")).toBool() &&
        team.value(QStringLiteral("paused_reason")).toString() == QStringLiteral("budget");
    QString help = used == 1 ? tr("Applies from the next automatic turn. The 1 turn used stays "
                                  "counted")
                             : tr("Applies from the next automatic turn. The %1 turns used stay "
                                  "counted")
                                   .arg(used);
    help += budgetPaused ? tr("; a budget that leaves turns resumes the team.") : tr(".");
    row_ = new faifo::FieldRow(tr("Automatic turns"), input_, help, this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(row_);
    const auto recheck = [this] {
        if (!error_.isEmpty())
            showError(input_->error());
    };
    connect(input_, &TeamTurnBudgetInput::edited, this, recheck);
    connect(input_, &TeamTurnBudgetInput::limitChosen, this, recheck);
}

void TeamTurnBudgetForm::showError(const QString& message) {
    error_ = message;
    row_->setError(message);
    input_->setProblem(message);
}

void TeamTurnBudgetForm::submit(std::function<void()> saved) {
    int budget = 0;
    showError(input_->error(&budget));
    if (!error_.isEmpty()) {
        input_->field()->setFocus();
        return;
    }
    if (budget == budget_) {
        if (saved)
            saved();
        return;
    }
    const QString key = TeamCommands::key(teamId_, QStringLiteral("turn_budget"));
    if (teams_->commands()->isPending(key))
        return;
    const QPointer<TeamTurnBudgetForm> alive(this);
    setEnabled(false);
    teams_->commands()->send(
        key, {}, QStringLiteral("team.update"),
        {{QStringLiteral("team_id"), teamId_}, {QStringLiteral("turn_budget"), budget}},
        [alive, saved = std::move(saved)](const QJsonObject& result, const QString& failure) {
            if (!alive)
                return;
            alive->setEnabled(true);
            if (!failure.isEmpty()) {
                const QString message = result.value(QStringLiteral("error_message")).toString();
                alive->showError(message.isEmpty() ? failure : message);
                return;
            }
            if (saved)
                saved();
        });
}

faifo::Dialog* TeamTurnBudgetForm::present(QWidget* anchor, TeamDirectory* teams,
                                           const QJsonObject& team) {
    auto* dialog = new faifo::Dialog(
        tr("Automatic turns for %1").arg(team.value(QStringLiteral("name")).toString()), anchor);
    dialog->setObjectName(QStringLiteral("teamTurnBudgetDialog"));
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* form = new TeamTurnBudgetForm(teams, team);
    dialog->setBody(form);
    dialog->setCardWidth(480);
    auto* cancel = dialog->addButton(tr("Cancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* save = dialog->addButton(tr("Save"), faifo::ButtonVariant::Primary);
    save->setObjectName(QStringLiteral("teamTurnBudgetSave"));
    teams->commands()->bind(save, TeamCommands::key(team.value(QStringLiteral("id")).toString(),
                                                    QStringLiteral("turn_budget")));
    QObject::connect(save, &QAbstractButton::clicked, dialog,
                     [dialog, form] { form->submit([dialog] { dialog->accept(); }); });
    QObject::connect(form->budgetField(), &QLineEdit::returnPressed, save, &QAbstractButton::click);
    dialog->open();
    form->input()->focusInput();
    return dialog;
}

} // namespace faifocode

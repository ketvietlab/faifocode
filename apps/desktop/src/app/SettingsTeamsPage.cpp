#include "app/SettingsTeamsPage.h"

#include "FaifoAppearance.h"
#include "FaifoRecipes.h"
#include "FaifoTextField.h"
#include "app/SettingsLeaderUpdates.h"
#include "app/SettingsRows.h"
#include "teams/TeamTurnBudget.h"

#include <QLabel>
#include <QPointer>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

QLabel* textLabel(const QString& text, const QString& objectName, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(objectName);
    label->setWordWrap(true);
    return label;
}

} // namespace

SettingsTeamsPage::SettingsTeamsPage(Requester requester, QWidget* parent)
    : QWidget(parent), requester_(std::move(requester)),
      input_(new TeamTurnBudgetInput(tr("Automatic turns per team"), this)),
      error_(textLabel({}, QStringLiteral("teamsTurnBudgetError"), this)),
      saved_(team_budget::standard) {
    setObjectName(QStringLiteral("settingsWorkspaceTeams"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 8, 24);
    layout->setSpacing(0);
    layout->addWidget(
        textLabel(tr("Teams"), QStringLiteral("settingsWorkspaceSectionTitle"), this));
    layout->addSpacing(7);
    layout->addWidget(textLabel(
        tr("Agent teams work on their own: members start turns when a task, a review or a "
           "message reaches them. After a number of these automatic turns the team pauses and "
           "asks you whether to continue. With no limit it never pauses for them."),
        QStringLiteral("settingsWorkspaceIntro"), this));
    layout->addSpacing(14);
    input_->field()->setObjectName(QStringLiteral("teamsTurnBudget"));
    layout->addWidget(settings_rows::field(
        tr("Automatic turns per team"),
        tr("New teams start with this; change it for one team in its settings. Changing it here "
           "leaves existing teams as they are."),
        input_, this));
    error_->setVisible(false);
    layout->addSpacing(4);
    layout->addWidget(error_);
    layout->addSpacing(14);
    layout->addWidget(textLabel(tr("A whole number from %1 to %2. The default is %3.")
                                    .arg(team_budget::fewest)
                                    .arg(team_budget::most)
                                    .arg(team_budget::standard),
                                QStringLiteral("settingsWorkspaceHelp"), this));
    updates_ = new SettingsLeaderUpdates(requester_, this);
    layout->addWidget(updates_);
    layout->addStretch(1);
    paintError();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            &SettingsTeamsPage::paintError);
    connect(input_->field(), &QLineEdit::editingFinished, this, &SettingsTeamsPage::save);
    connect(input_, &TeamTurnBudgetInput::limitChosen, this, &SettingsTeamsPage::save);
    connect(input_, &TeamTurnBudgetInput::edited, this, [this] {
        if (error_->isVisible())
            showError(input_->error());
    });
}

QString SettingsTeamsPage::error() const {
    return error_->isVisible() ? error_->text() : QString{};
}

void SettingsTeamsPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refresh();
}

void SettingsTeamsPage::refresh() {
    if (!requester_ || pending_ || input_->field()->hasFocus())
        return;
    pending_ = true;
    const QPointer<SettingsTeamsPage> alive(this);
    requester_(QStringLiteral("team.settings.get"), {},
               [alive](const QJsonObject& result, const QString& error) {
                   if (alive)
                       alive->receive(result, error);
               });
}

void SettingsTeamsPage::save() {
    int budget = 0;
    const QString refusal = input_->error(&budget);
    showError(refusal);
    if (!refusal.isEmpty() || !requester_)
        return;
    if (pending_) {
        queuedSave_ = true;
        return;
    }
    if (budget == saved_)
        return;
    pending_ = true;
    const QPointer<SettingsTeamsPage> alive(this);
    requester_(QStringLiteral("team.settings.update"), {{QStringLiteral("turn_budget"), budget}},
               [alive](const QJsonObject& result, const QString& error) {
                   if (alive)
                       alive->receive(result, error);
               });
}

void SettingsTeamsPage::receive(const QJsonObject& result, const QString& error) {
    pending_ = false;
    const bool queued = std::exchange(queuedSave_, false);
    if (!error.isEmpty()) {
        const QString message = result.value(QStringLiteral("error_message")).toString();
        showError(message.isEmpty() ? error : message);
        return;
    }
    const QJsonObject settings = result.value(QStringLiteral("settings")).toObject();
    updates_->load(settings);
    const QJsonValue value = settings.value(QStringLiteral("turn_budget"));
    if (value.isDouble())
        saved_ = value.toInt();
    // The value the user left the field with while this was out is saved now, not replaced.
    if (queued) {
        save();
        return;
    }
    // A value typed while the daemon answered stays for the next save.
    if (!input_->field()->hasFocus())
        input_->setBudget(saved_);
    showError({});
}

void SettingsTeamsPage::showError(const QString& message) {
    error_->setText(message);
    error_->setVisible(!message.isEmpty());
    input_->setProblem(message);
}

void SettingsTeamsPage::paintError() {
    QPalette palette = error_->palette();
    palette.setColor(QPalette::WindowText,
                     faifo::fieldRowRecipe(faifo::Appearance::instance().theme()).error);
    error_->setPalette(palette);
}

} // namespace faifocode

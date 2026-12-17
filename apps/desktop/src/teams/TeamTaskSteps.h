#pragma once

#include <QJsonObject>
#include <QSet>
#include <QWidget>

class QBoxLayout;

namespace faifocode {

// ADR 2026-12-09: the steps of a task in its dialog. Each step shows its state, number, title,
// kind and met count; the step in progress shows its criteria and the others are folded until
// the user opens them. `opened` holds the steps the user toggled, kept by the dialog across
// its rebuilds. A task not done with more than one step offers to remove each.
class TeamTaskSteps final : public QWidget {
    Q_OBJECT

  public:
    TeamTaskSteps(const QJsonObject& task, QSet<int>* opened, QWidget* parent);

    [[nodiscard]] static bool hasSteps(const QJsonObject& task);
    // One criterion: its met mark (an icon, named for a screen reader) and its text.
    static void addCriterion(QBoxLayout* column, const QJsonObject& criterion, QWidget* parent);
    // "Step 2 of 4: title" for the step in progress, or empty.
    [[nodiscard]] static QString currentStepText(const QJsonObject& task);
    // How many of the task's steps are done, by the daemon's rule.
    [[nodiscard]] static int stepsDone(const QJsonObject& task);
    // Whether the daemon would let the user remove a step: the task is not done and keeps
    // another step.
    [[nodiscard]] static bool stepsRemovable(const QJsonObject& task);

  signals:
    // The user opened or folded a step; the dialog builds again.
    void toggled();
    // The user asked to remove the step at `index`, from 0; the dialog asks to confirm.
    void removeRequested(int index);
};

} // namespace faifocode

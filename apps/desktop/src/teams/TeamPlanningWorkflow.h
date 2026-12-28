// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>
#include <QWidget>

namespace faifo {
class Choice;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

namespace team_planning {

// How the leader plans: two cards with what each means, one chosen. New planning and the new
// team form show the same pair, and the engine gets the same field ("standard" or
// "spec_driven").
class WorkflowCards final : public QWidget {
    Q_OBJECT

  public:
    explicit WorkflowCards(QWidget* parent = nullptr);

    [[nodiscard]] QString workflow() const;
    void setWorkflow(const QString& workflow);

  signals:
    void workflowChanged(const QString& workflow);

  private:
    faifo::Choice* standard_;
    faifo::Choice* specDriven_;
};

// New planning: the cards and what happens next. Sends team.update under `commandKey`.
void openNewPlanning(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                     const QString& commandKey);

} // namespace team_planning
} // namespace faifocode

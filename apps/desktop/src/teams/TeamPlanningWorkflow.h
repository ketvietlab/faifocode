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
    // One under the other at any width, as in the New planning dialog.
    void setStacked() { stacked_ = true; }

    // Side by side with equal heights when there is room, stacked otherwise.
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override;

  signals:
    void workflowChanged(const QString& workflow);

  protected:
    void resizeEvent(QResizeEvent* event) override;

  private:
    bool stacked_{false};
    faifo::Choice* standard_;
    faifo::Choice* specDriven_;
};

// New planning: the cards and what happens next. Sends team.update under `commandKey`.
void openNewPlanning(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                     const QString& commandKey);

// Why a Planning merge is not verified, from the engine's merge_problem code, which is not
// meant to be read as it is.
QString mergeBlockedText(const QString& code);

} // namespace team_planning
} // namespace faifocode

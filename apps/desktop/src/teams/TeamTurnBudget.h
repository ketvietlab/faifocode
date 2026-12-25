#pragma once

#include <QJsonObject>
#include <QString>
#include <QWidget>

#include <functional>

namespace faifo {
class Checkbox;
class Dialog;
class FieldRow;
class TextField;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

// ADR 0114, open point 2: the automatic-turn budget. The daemon keeps the global value a new
// team starts from (Settings → Teams); each team keeps its own, changed while it runs.
namespace team_budget {

// The daemon's range (TeamRules validTurnBudget) and its value until the user changes it.
inline constexpr int fewest = 5;
inline constexpr int most = 200;
inline constexpr int standard = 40;
// What the daemon keeps for a team that never pauses for its turns.
inline constexpr int unlimited = 0;

// Empty when `text` is a whole number in the range, which goes to `value`; otherwise the
// daemon's refusal in the same words.
[[nodiscard]] QString error(const QString& text, int* value = nullptr);
// Reads the global value; a daemon without teams.settings/1 answers with the standard 40.
void readGlobal(TeamDirectory* teams, QObject* context, std::function<void(int)> done);
// "12 of 40 automatic turns used" for a team's read model, or "12 automatic turns used, no
// limit".
[[nodiscard]] QString usage(const QJsonObject& team);

} // namespace team_budget

// The control the three places share: a number of digits only, and "No limit" beside it. The
// number stays while no limit is chosen, and comes back when it is cleared.
class TeamTurnBudgetInput final : public QWidget {
    Q_OBJECT

  public:
    explicit TeamTurnBudgetInput(const QString& accessibleName, QWidget* parent = nullptr);

    [[nodiscard]] faifo::TextField* field() const { return field_; }
    [[nodiscard]] faifo::Checkbox* noLimit() const { return noLimit_; }
    // A number of the range, or team_budget::unlimited.
    void setBudget(int budget);
    // Empty when the input holds a budget, which goes to `budget`.
    [[nodiscard]] QString error(int* budget = nullptr) const;
    // Marks the number as refused; the words are the row's to show.
    void setProblem(const QString& message);
    // Whether the user typed a number or chose about the limit since setBudget().
    [[nodiscard]] bool isModified() const;
    // Focus on what can be changed: the number, or "No limit" while there is no number.
    void focusInput();

  signals:
    // The user typed.
    void edited();
    // The user chose or cleared "No limit".
    void limitChosen();

  private:
    void applyMetrics();

    faifo::TextField* field_;
    faifo::Checkbox* noLimit_;
    bool limitChosen_{false};
};

// A team's own budget, changed while it runs. The change applies from the next automatic
// turn and the turns used stay counted; one that leaves turns resumes a team the budget paused.
class TeamTurnBudgetForm final : public QWidget {
    Q_OBJECT

  public:
    TeamTurnBudgetForm(TeamDirectory* teams, const QJsonObject& team, QWidget* parent = nullptr);

    [[nodiscard]] faifo::TextField* budgetField() const { return input_->field(); }
    [[nodiscard]] TeamTurnBudgetInput* input() const { return input_; }
    [[nodiscard]] QString error() const { return error_; }
    // Checks the value and sends team.update; `saved` runs once the daemon took it.
    void submit(std::function<void()> saved);

    static faifo::Dialog* present(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team);

  private:
    void showError(const QString& message);

    TeamDirectory* teams_;
    QString teamId_;
    int budget_;
    TeamTurnBudgetInput* input_;
    faifo::FieldRow* row_;
    QString error_;
};

} // namespace faifocode

#pragma once

// T-40 (ADR 0114 §2): how a team reviews, in New team and in the team's Review settings.
// T-53: Max review passes per PR, one to five (two by default) before the leader decides on
// findings left, or Unlimited, which reviews until none blocks; and where the review is written: on
// the board, or as a comment on the task's pull request with the board keeping the verdict and the
// link. The daemon checks both and applies a change to tasks that enter review afterwards. Third,
// whether a developer closes a pass that found only minor findings without another one; the daemon
// reads it when the developer hands the fix back.
#include <QJsonObject>
#include <QString>
#include <QWidget>

namespace faifo {
class Checkbox;
class Dialog;
class SegmentedControl;
class Select;
} // namespace faifo

namespace faifocode {

class TeamDirectory;
class TeamField;

namespace team_review {

inline constexpr int standardRounds = 2;
inline constexpr int maximumRounds = 5;
// max_rounds of a team that reviews until no finding blocks.
inline constexpr int unlimitedRounds = 0;
inline const QString board = QStringLiteral("board");
inline const QString pullRequest = QStringLiteral("pull_request");

// "2 review passes on the board", for the rounds and place of `team`'s read model.
[[nodiscard]] QString summary(int rounds, const QString& place);
[[nodiscard]] QString summary(const QJsonObject& team);
// The team's values as the daemon keeps them; the standard ones for an older daemon.
[[nodiscard]] int rounds(const QJsonObject& team);
[[nodiscard]] QString place(const QJsonObject& team);
[[nodiscard]] bool developerFixesMinor(const QJsonObject& team);

} // namespace team_review

// The passes and the place side by side, as two cells of the form's grid, and under them the
// choice about minor findings; the same in New team and in the team's settings. Only there is
// `note`, when a change applies, and the choice's own label: New team's checkboxes have none.
class TeamReviewFields final : public QWidget {
    Q_OBJECT

  public:
    TeamReviewFields(int rounds, const QString& place, bool developerFixesMinor = true,
                     const QString& note = {}, QWidget* parent = nullptr);

    [[nodiscard]] int rounds() const;
    [[nodiscard]] QString place() const;
    [[nodiscard]] bool developerFixesMinor() const;
    void setValues(int rounds, const QString& place, bool developerFixesMinor);
    // Whether Unlimited is offered. A team that already has it shows it either way until the
    // engine is known not to take it.
    void setUnlimitedSupported(bool supported);
    void focusRounds();

  private:
    void updateHelp();
    void offerUnlimited(bool offered);

    faifo::Select* rounds_;
    faifo::SegmentedControl* place_;
    faifo::Checkbox* minor_;
    TeamField* roundsRow_;
    TeamField* placeRow_;
};

// The team's Review settings: sends team.update with the three values, and shows the daemon's
// refusal in its words; closes once the daemon took the change.
[[nodiscard]] faifo::Dialog* teamReviewSettings(QWidget* anchor, TeamDirectory* teams,
                                                const QJsonObject& team);

} // namespace faifocode

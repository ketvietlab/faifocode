#pragma once

#include "teams/TeamAgentDialog.h"
#include "teams/TeamGoal.h"

#include <QHash>
#include <QJsonObject>
#include <QVariantList>
#include <QWidget>

class QBoxLayout;
class QScrollArea;
class QLabel;

namespace faifo {
class Button;
class Checkbox;
class Choice;
class Dialog;
class FieldRow;
class Radio;
class SegmentedControl;
class Select;
class TextArea;
class TextField;
} // namespace faifo

namespace faifocode {

class TeamDeveloperRows;
class TeamDirectory;
class TeamReviewFields;

namespace team_dialogs {
// The body scrolls and the buttons stay: the card fits a 1024 x 640 window at 125 %.
[[nodiscard]] QScrollArea* scrolling(QWidget* form, QWidget* anchor);
} // namespace team_dialogs

// #465: a whole team in one dialog. One team.create; on a refusal the dialog stays open with
// what was typed and the error at the role it names.
class NewTeamForm final : public QWidget {
    Q_OBJECT

  public:
    NewTeamForm(TeamDirectory* teams, const QString& repository, const QVariantList& models,
                team_goal::ConversationDirectory conversations = {}, QWidget* parent = nullptr);

    [[nodiscard]] QJsonObject payload() const;
    [[nodiscard]] int memberCount() const;
    // Marks what is missing; true when the request can be sent.
    bool validate();
    // Sends team.create; `created` runs with the new team on success.
    void submit(std::function<void(const QJsonObject& team)> created);

    [[nodiscard]] faifo::TextField* nameField() const { return name_; }
    [[nodiscard]] faifo::TextArea* goalField() const { return goal_; }
    [[nodiscard]] faifo::TextField* budgetField() const { return budget_; }
    [[nodiscard]] faifo::Select* developerCount() const { return developers_; }
    [[nodiscard]] faifo::Select* languageField() const { return language_; }
    [[nodiscard]] TeamAgent agent(const QString& role) const { return agents_.value(role); }
    void setAgent(const QString& role, const TeamAgent& agent);
    [[nodiscard]] faifo::Button* agentButton(const QString& role) const {
        return agentButtons_.value(role);
    }
    [[nodiscard]] QString error(const QString& role) const { return errors_.value(role); }
    [[nodiscard]] QString hint() const;

    static faifo::Dialog* present(QWidget* anchor, TeamDirectory* teams, const QString& repository,
                                  const QVariantList& models,
                                  std::function<void(const QJsonObject& team)> created = {},
                                  team_goal::ConversationDirectory conversations = {});

  signals:
    void memberCountChanged(int count);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void chooseAgent(const QString& role);
    void showErrors(const QJsonObject& refusal);
    void clearErrors();
    void describePermissions();
    // The form follows the width of `viewport`, the scroll area it is shown in.
    void follow(QWidget* viewport);
    void fit();
    void setCompact(bool compact);

    TeamDirectory* teams_;
    QString repository_;
    QVariantList models_;
    faifo::TextField* name_;
    faifo::TextArea* goal_;
    TeamGoalEditor* goalEditor_;
    faifo::TextField* branch_;
    faifo::Radio* leaderMerges_;
    faifo::Radio* userMerges_;
    faifo::Select* permissions_;
    // T-56: the team's language; a choice the user made is kept over the goal's letters.
    faifo::Select* language_{nullptr};
    faifo::FieldRow* permissionsRow_{nullptr};
    // The team's own automatic turns, filled with Settings → Teams (ADR 0114, open point 2).
    faifo::TextField* budget_{nullptr};
    TeamReviewFields* review_{nullptr};
    // One to ten developers: a list, since ten segments do not fit a narrow card.
    faifo::Select* developers_;
    // T-23: zero to three reviewers; each reviews its own task at the same time.
    faifo::SegmentedControl* reviewers_;
    faifo::Checkbox* requirements_;
    // The leader plans with the user and creates no task until the user ends planning.
    faifo::Checkbox* planning_;
    QLabel* hint_;
    QLabel* error_;
    QHash<QString, TeamAgent> agents_;
    QHash<QString, faifo::Button*> agentButtons_;
    QHash<QString, faifo::FieldRow*> rows_;
    // By role, or "name" and "" for the dialog.
    QHash<QString, QString> errors_;
    // The rows that hold two controls side by side.
    QBoxLayout* columns_{nullptr};
    QBoxLayout* mergeRow_{nullptr};
    QBoxLayout* developerRow_{nullptr};
    QBoxLayout* reviewerRow_{nullptr};
    QWidget* viewport_{nullptr};
    bool fitting_{false};
};

// #465: one more developer, never an existing conversation (those join by drag or menu).
// T-23: or the team's second reviewer, chosen by Role as the mock's Add a member does.
class AddMemberForm final : public QWidget {
    Q_OBJECT

  public:
    AddMemberForm(TeamDirectory* teams, const QJsonObject& team, const QVariantList& models,
                  const QString& role = QStringLiteral("developer"), QWidget* parent = nullptr);

    [[nodiscard]] QJsonObject payload() const;
    bool validate();
    void submit(std::function<void()> added);
    // The chosen role has no room left: ten developers, or three reviewers.
    [[nodiscard]] bool isFull() const;
    // The team starts its members with Full access, so a Codex reviewer may join (faifocode#295).
    [[nodiscard]] bool fullAccessTeam() const;
    [[nodiscard]] bool canAdd(const QString& role) const;
    [[nodiscard]] QString role() const { return role_; }
    void setRole(const QString& role);
    [[nodiscard]] QString hint() const;
    [[nodiscard]] faifo::TextField* nameField() const { return name_; }
    [[nodiscard]] faifo::TextField* laneField() const { return lane_; }
    // T-4: how many developers one Add adds (1 to the room left), and their rows past one.
    [[nodiscard]] faifo::Select* countSelect() const { return count_; }
    [[nodiscard]] int developerCount() const;
    void setDeveloperCount(int count);
    [[nodiscard]] TeamDeveloperRows* developerRows() const { return rows_; }
    [[nodiscard]] QString error() const;
    void setAgent(const TeamAgent& agent);

    // `role` preselects Developer or Reviewer (the second one).
    static faifo::Dialog* present(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team,
                                  const QVariantList& models,
                                  const QString& role = QStringLiteral("developer"));

  signals:
    void roleChanged(const QString& role);
    void developerCountChanged(int count);
    void layoutChanged();

  protected:
    bool event(QEvent* event) override;

  private:
    void describe();

    TeamDirectory* teams_;
    QJsonObject team_;
    QVariantList models_;
    QString role_;
    // Each role keeps its own agent: a reviewer is on Claude.
    QHash<QString, TeamAgent> agents_;
    faifo::Choice* developerChoice_;
    faifo::Choice* reviewerChoice_;
    faifo::TextField* name_;
    faifo::TextField* lane_;
    faifo::Button* agentButton_;
    faifo::FieldRow* roleRow_;
    faifo::FieldRow* laneRow_;
    faifo::FieldRow* agentRow_;
    faifo::FieldRow* nameRow_;
    faifo::Select* count_;
    faifo::FieldRow* countRow_;
    TeamDeveloperRows* rows_;
    faifo::FieldRow* rowsRow_;
    QLabel* hint_;
    QLabel* error_;
};

} // namespace faifocode

#pragma once

#include "teams/TeamAgentDialog.h"
#include "teams/TeamGoal.h"
#include "teams/TeamTurnBudget.h"

#include <QHash>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QVariantList>
#include <QWidget>

class QLabel;
class QScrollArea;

namespace faifo {
class Button;
class Checkbox;
class Dialog;
class SegmentedControl;
class Select;
class TextArea;
class TextField;
} // namespace faifo

namespace faifocode {
namespace team_planning {
class WorkflowCards;
} // namespace team_planning

class TeamCheck;
class TeamDirectory;
class TeamField;
class TeamMembersFields;
class TeamReviewFields;

// #465: a whole team in one dialog. One team.create; on a refusal the dialog stays open with
// what was typed and the error at the field or role it names. Name and Goal take the whole
// width; short fields share a row, as many as fit (TeamFieldGrid); each role's count, agent and
// context limit are one row of the members table (TeamMembersFields).
class NewTeamForm final : public QWidget {
    Q_OBJECT

  public:
    NewTeamForm(TeamDirectory* teams, const QString& repository, const QVariantList& models,
                team_goal::ConversationDirectory conversations = {}, QWidget* parent = nullptr);

    [[nodiscard]] QJsonObject payload() const;
    [[nodiscard]] int memberCount() const;
    // Marks what is missing and goes to the first of it; true when the request can be sent.
    bool validate();
    // Sends team.create; `created` runs with the new team on success.
    void submit(std::function<void(const QJsonObject& team)> created);

    [[nodiscard]] faifo::TextField* nameField() const { return name_; }
    [[nodiscard]] faifo::TextArea* goalField() const { return goal_; }
    [[nodiscard]] faifo::TextField* budgetField() const;
    [[nodiscard]] TeamTurnBudgetInput* budgetInput() const { return budget_; }
    [[nodiscard]] faifo::Select* developerCount() const;
    [[nodiscard]] faifo::Select* languageField() const { return language_; }
    [[nodiscard]] TeamMembersFields* members() const { return members_; }
    [[nodiscard]] TeamAgent agent(const QString& role) const { return agents_.value(role); }
    void setAgent(const QString& role, const TeamAgent& agent);
    // A newer model list: an agent the user chose stays when the list still has it.
    void setModels(const QVariantList& models);
    [[nodiscard]] faifo::Button* agentButton(const QString& role) const;
    [[nodiscard]] QString error(const QString& role) const { return errors_.value(role); }
    // Advice about the plan of members, under their table; empty when there is none.
    [[nodiscard]] QString hint() const;

    static faifo::Dialog* present(QWidget* anchor, TeamDirectory* teams, const QString& repository,
                                  const QVariantList& models,
                                  std::function<void(const QJsonObject& team)> created = {},
                                  team_goal::ConversationDirectory conversations = {});

  signals:
    void memberCountChanged(int count);
    void modelsChanged(const QVariantList& models);

  private:
    TeamField* addField(const QString& key, TeamField* field);
    QWidget* settings();
    void chooseAgent(const QString& role);
    [[nodiscard]] bool fullAccess() const;
    // The roles the user has not chosen take the defaults of the list and the permissions.
    void followDefaults();
    // Shows `message` where `key` says: a field, a role's row, or "" for the whole form.
    void setError(const QString& key, const QString& message);
    void clearErrors();
    void showErrors(const QJsonObject& refusal);
    // Scrolls to the first field with an error, whole with its label and words.
    void revealError();
    void describeMerges();
    void describePermissions();
    void describePlanning();
    void advise();
    void describeBudget();

    TeamDirectory* teams_;
    QString repository_;
    QVariantList models_;
    faifo::TextField* name_;
    faifo::TextArea* goal_;
    TeamGoalEditor* goalEditor_;
    faifo::TextField* branch_{nullptr};
    // T-56: the team's language; a choice the user made is kept over the goal's letters.
    faifo::Select* language_{nullptr};
    faifo::Select* permissions_{nullptr};
    TeamReviewFields* review_{nullptr};
    // The leader, or the user.
    faifo::SegmentedControl* merges_{nullptr};
    // The team's own automatic turns, filled with Settings → Teams (ADR 0114, open point 2).
    TeamTurnBudgetInput* budget_{nullptr};
    // The leader plans with the user and creates no task until the user ends planning.
    faifo::Checkbox* planning_{nullptr};
    TeamCheck* planningCheck_{nullptr};
    team_planning::WorkflowCards* planningWorkflow_{nullptr};
    QWidget* planningWorkflowField_{nullptr};
    faifo::Checkbox* requirements_{nullptr};
    TeamMembersFields* members_{nullptr};
    QLabel* hint_;
    QLabel* error_;
    bool singleProvider_{false};
    QHash<QString, TeamAgent> agents_;
    // The roles whose agent the user chose; the others follow the defaults.
    QSet<QString> chosen_;
    // By what they send: "name", "goal", "turn_budget", "permissions", "merges".
    QHash<QString, TeamField*> fields_;
    // By field, by role, or "" for the whole form.
    QHash<QString, QString> errors_;
    // What the form scrolls in, once it is in a dialog.
    QPointer<QScrollArea> scroll_;
};

} // namespace faifocode

#pragma once

#include "teams/NewTeamForm.h"
#include "teams/TeamAgentDialog.h"

#include <QHash>
#include <QJsonObject>
#include <QSet>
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

namespace team_dialogs {
// The body scrolls and the buttons stay: the card fits a 1024 x 640 window at 125 %.
[[nodiscard]] QScrollArea* scrolling(QWidget* form, QWidget* anchor);
} // namespace team_dialogs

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
    [[nodiscard]] TeamAgent agent(const QString& role) const { return agents_.value(role); }
    // A newer model list: an agent the user chose stays when the list still has it.
    void setModels(const QVariantList& models);

    // `role` preselects Developer or Reviewer (the second one).
    static faifo::Dialog* present(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team,
                                  const QVariantList& models,
                                  const QString& role = QStringLiteral("developer"));

  signals:
    void roleChanged(const QString& role);
    void modelsChanged(const QVariantList& models);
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
    // Each role keeps its own agent; a role the user chose does not follow the defaults.
    QHash<QString, TeamAgent> agents_;
    QSet<QString> chosen_;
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

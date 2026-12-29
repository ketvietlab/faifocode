#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QWidget>

class QLabel;

namespace faifo {
class Banner;
class Button;
class Select;
} // namespace faifo

namespace faifocode {

class TeamContextLimitField;

// New team's members, one row for each role: how many, the model and effort they use, and the
// context limit beside them, each as wide as its content. A developer's turn and rest limits
// start from their defaults and are in the team's Context… settings. In a narrow dialog the
// limit goes under the model.
class TeamMembersFields final : public QWidget {
    Q_OBJECT

  public:
    explicit TeamMembersFields(QWidget* parent = nullptr);
    ~TeamMembersFields() override;

    [[nodiscard]] int developers() const;
    // 0 leaves the reviews to the leader.
    [[nodiscard]] int reviewers() const;
    [[nodiscard]] int total() const { return 1 + developers() + reviewers(); }

    void setAgentText(const QString& role, const QString& text);
    [[nodiscard]] faifo::Button* agentButton(const QString& role) const;
    // What the engine refused about a role's agent, under its row; empty clears it.
    void setAgentError(const QString& role, const QString& message);

    [[nodiscard]] TeamContextLimitField* limit(const QString& role) const;
    // What is said under a role's row: an error, a number's range, or who reviews.
    [[nodiscard]] QWidget* note(const QString& role) const;
    // An engine without teams.context_limits/1 ignores the limits of team.create, so they are
    // not offered and a line says so.
    void setLimitsSupported(bool supported);
    // An engine without teams.leader_handover_limit/1: the leader's handover is not offered.
    void setHandoverSupported(bool supported);
    [[nodiscard]] TeamContextLimitField* handover() const { return handover_; }
    // An alert by the limits: the leader's applies only once planning is over.
    void setLeaderAfterPlanning(bool supported);
    // Shows what is wrong with the limits and goes to the first one; false when there is one.
    bool checkLimits();
    // The limits for team.create: each role's own, a team without a reviewer with the default.
    // Empty when the engine does not take them.
    [[nodiscard]] QJsonObject limits() const;

    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override;
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

  signals:
    void countChanged();
    void agentRequested(const QString& role);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

  private:
    struct Row {
        QString role;
        QLabel* label{nullptr};
        // The leader's fixed count, or the choice of one.
        QWidget* count{nullptr};
        faifo::Button* agent{nullptr};
        // Names the limit under the model, where no column heading does.
        QLabel* limitLabel{nullptr};
        TeamContextLimitField* limit{nullptr};
        QLabel* note{nullptr};
        QString agentError;
    };

    [[nodiscard]] bool offersHandover() const { return supported_ && handoverSupported_; }
    // Whether the handover has a column of its own beside the limits.
    [[nodiscard]] bool beside(int width) const;
    // Whether the limits have a column of their own at this width.
    [[nodiscard]] bool wide(int width) const;
    int place(int width, bool apply) const;
    void refresh();
    void relayout();

    QLabel* heading_;
    QWidget* membersInfo_;
    QLabel* agentHeading_;
    QLabel* limitHeading_;
    QWidget* limitInfo_;
    faifo::Banner* afterPlanning_;
    QLabel* note_;
    faifo::Select* developers_;
    faifo::Select* reviewers_;
    // The leader's handover: its heading, help, field and what is said under it.
    QLabel* handoverHeading_;
    QWidget* handoverInfo_;
    TeamContextLimitField* handover_;
    QLabel* handoverNote_;
    bool handoverSupported_{false};
    QList<Row> rows_;
    bool leaderAfterPlanning_{false};
    bool supported_{true};
};

} // namespace faifocode

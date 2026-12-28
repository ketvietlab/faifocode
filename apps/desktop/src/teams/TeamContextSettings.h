#pragma once

#include "teams/TeamContextLimits.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QWidget>

namespace faifo {
class Banner;
class Dialog;
class FieldRow;
} // namespace faifo

namespace faifocode {

class TeamContextLimitField;
class TeamDirectory;

// A team's Context… settings (ADR 0114): when its leader and reviewers compact, and when its
// developers start a new context. Those are two different things, so each has its own section.
class TeamContextForm final : public QWidget {
    Q_OBJECT

  public:
    // `leaderAfterPlanning`: the engine holds the leader's limit only once planning is over.
    explicit TeamContextForm(const QJsonObject& team, bool leaderAfterPlanning = false,
                             QWidget* parent = nullptr);
    ~TeamContextForm() override;

    [[nodiscard]] TeamContextLimitField* limit(team_context::Kind kind) const {
        return limits_.value(kind);
    }
    [[nodiscard]] team_context::Limits draft() const;
    // The fields of team.update that go from what the team has to the draft.
    [[nodiscard]] QJsonObject changes() const;
    [[nodiscard]] bool isValid() const;
    // The draft is the defaults, for every limit the engine keeps.
    [[nodiscard]] bool isStandard() const;
    void restoreDefaults();
    void setFailure(const QString& message);

  signals:
    void changed();
    void submitted();

  protected:
    void resizeEvent(QResizeEvent* event) override;

  private:
    QWidget* section(const QString& title, const QString& caption);
    void add(team_context::Kind kind, const QString& label, const QString& name);
    void describe(team_context::Kind kind);
    void applyType();

    team_context::Limits saved_;
    team_context::Reset reset_;
    bool reviewed_;
    bool leaderAfterPlanning_;
    QHash<team_context::Kind, TeamContextLimitField*> limits_;
    QHash<team_context::Kind, faifo::FieldRow*> rows_;
    faifo::Banner* failure_;
};

// Opens the settings with what the engine keeps now. Closing the dialog while it saves does not
// stop the save; a toast on the window says how it ended.
faifo::Dialog* teamContextSettings(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team);

} // namespace faifocode

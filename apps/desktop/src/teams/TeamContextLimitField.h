#pragma once

#include "teams/TeamContextLimits.h"

#include <QWidget>

class QTimer;

namespace faifo {
class Select;
class TextField;
} // namespace faifo

namespace faifocode {

// One context limit: a few usual values, Native or Off, or a number typed beside the choice.
// Both controls keep the width their content needs, and every context size has the same one.
class TeamContextLimitField final : public QWidget {
    Q_OBJECT

  public:
    // `name` is what a screen reader calls it.
    TeamContextLimitField(team_context::Kind kind, const QString& name, QWidget* parent = nullptr);

    [[nodiscard]] team_context::Kind kind() const { return kind_; }
    // Starts a draft from what the team has.
    void setSaved(int value);
    // Shows `value` as a draft; what the team has stays.
    void load(int value);
    // The draft: 0 is Native or Off, -1 is not a usable number.
    [[nodiscard]] int value() const;
    [[nodiscard]] bool isValid() const;
    [[nodiscard]] bool isCustom() const;
    // Shows an unusable number as an error now, as submitting does; false when there is one.
    bool check();
    // What is wrong with the number once it was checked, and the range a typed one may have.
    [[nodiscard]] QString error() const;
    [[nodiscard]] QString range() const;
    // Whether the engine keeps this limit; without it the control says so and cannot be used.
    void setAvailable(bool available);
    [[nodiscard]] bool isAvailable() const { return available_; }
    // The draft has to stay below `ceiling`; 0 for none. Said at once, unlike a number's range.
    void setCeiling(int ceiling);
    // A typed number goes under the choice, for a narrow column.
    void setCompact(bool compact);
    // The width of the choice alone, what a compact field takes.
    [[nodiscard]] int choiceWidthHint() const;
    // The size with the number beside the choice, and the height with it under, whichever way
    // the field is laid out now.
    [[nodiscard]] QSize besideSizeHint() const;
    [[nodiscard]] int compactHeight() const;

    [[nodiscard]] faifo::Select* choice() const { return choice_; }
    [[nodiscard]] faifo::TextField* field() const { return field_; }
    // As wide with a listed choice as with a typed number, so a choice moves nothing.
    [[nodiscard]] QSize sizeHint() const override;

  signals:
    // The draft, its error or its range changed.
    void changed();
    // Enter in the number field.
    void submitted();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void chosen();
    void refresh();
    void applyMetrics();
    [[nodiscard]] bool overCeiling() const;

    team_context::Kind kind_;
    QString name_;
    int saved_;
    faifo::Select* choice_;
    faifo::TextField* field_;
    // An unfinished number is not an error yet: it shows after a pause, on leaving the field,
    // or when the form is submitted.
    QTimer* pause_;
    bool checked_{false};
    bool available_{true};
    bool fromList_{false};
    int ceiling_{0};
    bool compact_{false};
};

} // namespace faifocode

#pragma once

#include <QJsonObject>
#include <QString>
#include <QWidget>

#include <optional>

class QLabel;

namespace faifo {
class Select;
class TextField;
} // namespace faifo

namespace faifocode {

// How long what can wait is held for a team's leader (ADR 2026-12-30), as FaifoEngine keeps it:
// `leader_updates` of the settings, or of a team with its own.
namespace leader_updates {

struct Values final {
    int routineSeconds{120};
    int replySeconds{30};
    bool infoRides{true};
    bool operator==(const Values&) const = default;
};

[[nodiscard]] QJsonObject toJson(const Values& values);
// Nothing for null, and for what an engine without holds answers.
[[nodiscard]] std::optional<Values> fromJson(const QJsonValue& value);
// "2 minutes, replies 30 seconds, information-only together".
[[nodiscard]] QString summary(const Values& values);

} // namespace leader_updates

// One hold: Off, a few usual times, or a number of minutes typed beside the choice.
class TeamLeaderHoldField final : public QWidget {
    Q_OBJECT

  public:
    enum class Kind { Routine, Reply };
    // `name` is what a screen reader calls it.
    TeamLeaderHoldField(Kind kind, const QString& name, QWidget* parent = nullptr);

    // Shows `seconds`. A Custom… choice that already says so stays as it is.
    void load(int seconds);
    // The seconds chosen, or -1 while the typed number is not usable.
    [[nodiscard]] int seconds() const;
    [[nodiscard]] bool isCustom() const;
    // A number is being typed: it is not to be replaced.
    [[nodiscard]] bool isTyping() const;
    // Shows an unusable number as an error; false when there is one.
    bool check();
    [[nodiscard]] QString error() const { return error_; }

    [[nodiscard]] faifo::Select* choice() const { return choice_; }
    [[nodiscard]] faifo::TextField* field() const { return field_; }

  signals:
    // The choice or the typed text changed.
    void edited();
    // A choice was made, or the number field was left.
    void chosen();
    // Enter in the number field.
    void submitted();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void refresh();
    void applyMetrics();

    Kind kind_;
    faifo::Select* choice_;
    faifo::TextField* field_;
    // The range of a typed number, or what is wrong with it.
    QLabel* note_;
    QString error_;
    bool fromList_{false};
};

} // namespace faifocode

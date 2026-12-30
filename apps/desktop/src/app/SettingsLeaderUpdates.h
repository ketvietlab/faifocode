#pragma once

#include "teams/TeamLeaderHoldField.h"

#include <QJsonObject>
#include <QWidget>

#include <functional>

class QLabel;

namespace faifo {
class Button;
class Checkbox;
} // namespace faifo

namespace faifocode {

// Settings → Teams, "Leader updates" (ADR 2026-12-30): how long updates that can wait are held,
// so that they reach a leader together. Every team without its own values uses these, existing
// ones too. A choice is saved at once. Hidden while the engine does not say it keeps them.
class SettingsLeaderUpdates final : public QWidget {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& result, const QString& error)>;
    using Requester = std::function<void(const QString& type, const QJsonObject&, Reply)>;
    explicit SettingsLeaderUpdates(Requester requester, QWidget* parent = nullptr);

    // The `settings` of an answer to team.settings.get or team.settings.update.
    void load(const QJsonObject& settings);
    [[nodiscard]] QString error() const;

  private:
    void save();
    void receive(const QJsonObject& result, const QString& error);
    void display(const leader_updates::Values& values);
    void showError(const QString& message);

    Requester requester_;
    TeamLeaderHoldField* routine_;
    TeamLeaderHoldField* reply_;
    faifo::Checkbox* info_;
    faifo::Button* restore_;
    QLabel* error_;
    leader_updates::Values saved_;
    leader_updates::Values standard_;
    bool pending_{false};
};

} // namespace faifocode

#pragma once

#include "teams/TeamTurnBudget.h"

#include <QJsonObject>
#include <QWidget>

#include <functional>

class QLabel;

namespace faifo {
class TextField;
} // namespace faifo

namespace faifocode {

class SettingsLeaderUpdates;

// Settings → Teams (ADR 0114, open point 2): the automatic turns a new team starts with, and
// what is held for every team's leader (SettingsLeaderUpdates), which keeps itself. The
// daemon keeps the value, so a team created from a phone or by an agent gets it too; changing
// it changes no existing team. It applies when the field is left, like the page's other fields.
class SettingsTeamsPage final : public QWidget {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject& result, const QString& error)>;
    // Sends team.settings.get or team.settings.update to the daemon.
    using Requester = std::function<void(const QString& type, const QJsonObject&, Reply)>;
    explicit SettingsTeamsPage(Requester requester = {}, QWidget* parent = nullptr);

    [[nodiscard]] faifo::TextField* budgetField() const { return input_->field(); }
    [[nodiscard]] TeamTurnBudgetInput* input() const { return input_; }
    [[nodiscard]] QString error() const;
    void refresh();

  protected:
    void showEvent(QShowEvent* event) override;

  private:
    void save();
    void receive(const QJsonObject& result, const QString& error);
    void showError(const QString& message);
    void paintError();

    Requester requester_;
    TeamTurnBudgetInput* input_;
    QLabel* error_;
    SettingsLeaderUpdates* updates_;
    int saved_;
    bool pending_{false};
    // A save asked for while another request was out: sent once that one is answered, so a
    // value typed while the page was still reading is not lost.
    bool queuedSave_{false};
};

} // namespace faifocode

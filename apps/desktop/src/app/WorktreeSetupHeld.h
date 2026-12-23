#pragma once

#include <QJsonArray>
#include <QWidget>

#include <functional>

namespace faifocode {

// What the person approved for a repository, one row for each place with a way to withdraw it.
// The setup dialog shows it where it has no commands to show the approval with.
class WorktreeSetupHeld final : public QWidget {
  public:
    // A place is what a request has as `runs_on`: an array of Runner labels, null for this
    // computer.
    WorktreeSetupHeld(std::function<void(const QJsonValue&)> withdraw, QWidget* parent);
    // Hidden without a place.
    void showPlaces(const QJsonArray& places, const QString& machine);

  private:
    void add(const QJsonValue& place, const QString& machine);

    std::function<void(const QJsonValue&)> withdraw_;
    QJsonArray places_;
};

} // namespace faifocode

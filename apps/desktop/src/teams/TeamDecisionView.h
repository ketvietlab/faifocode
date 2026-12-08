#pragma once

#include <QJsonObject>
#include <QWidget>

namespace faifocode {

// Read-only presentation of daemon audit records. No route or finding here grants an action.
class TeamDecisionView final : public QWidget {
    Q_OBJECT
  public:
    TeamDecisionView(const QJsonObject& team, const QJsonObject& task, QWidget* parent = nullptr);
    [[nodiscard]] static bool hasDetails(const QJsonObject& task);
    // Whether the team page's decision trail lists the task: one not done with a route, a
    // blocked review or reviewer findings to read. A review round alone is no reason.
    [[nodiscard]] static bool onTrail(const QJsonObject& task);
    [[nodiscard]] static QString actorName(const QJsonObject& team, const QJsonValue& actor);
    [[nodiscard]] static QString routeLabel(const QJsonObject& decision);
    [[nodiscard]] static QString summary(const QJsonObject& team, const QJsonObject& decision);
    [[nodiscard]] static QString eventText(const QJsonObject& entry);
};

} // namespace faifocode

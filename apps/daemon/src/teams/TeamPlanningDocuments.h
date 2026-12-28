// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QJsonArray>
#include <QJsonObject>

namespace faifocode::daemon::teams::planning_view {

struct Documents {
    QJsonArray rows;
    QJsonArray groups;
    int ready{0};
    int total{0};
    int issues{0};
    QString state{"not_checked"};
};

[[nodiscard]] bool identifier(const QString& text);
[[nodiscard]] bool sourceIdentifier(const QString& text);
[[nodiscard]] Documents documents(const QJsonObject& record, int format);

} // namespace faifocode::daemon::teams::planning_view

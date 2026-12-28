// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QtTypes>

class QJsonObject;
class QString;
class QVBoxLayout;

namespace faifocode {
class TeamDirectory;

namespace team_planning {

void addDependencyAdvice(QVBoxLayout* layout, const QJsonObject& validation);
void readDependencyAdvice(QVBoxLayout* layout, TeamDirectory* teams, const QString& teamId,
                          qint64 round, const QJsonObject& sdd);

} // namespace team_planning
} // namespace faifocode

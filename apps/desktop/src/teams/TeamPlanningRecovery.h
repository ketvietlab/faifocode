// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>

class QWidget;

namespace faifocode {
class TeamDirectory;

namespace team_planning {
void openRecovery(QWidget* anchor, TeamDirectory* teams, const QString& teamId, qint64 round);
}
} // namespace faifocode

// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QString>
#include <QWidget>

namespace faifocode {

class TeamDirectory;

namespace team_planning {

// The team's planning rounds, newest first and already open on the newest one. A round and a
// check are picked from lists; nobody types a number.
void openHistory(QWidget* anchor, TeamDirectory* teams, const QString& teamId);

} // namespace team_planning
} // namespace faifocode

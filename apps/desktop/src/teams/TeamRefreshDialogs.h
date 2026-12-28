#pragma once

#include <QJsonObject>

class QScrollArea;
class QString;
class QVBoxLayout;
class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

class TeamDirectory;

// Refresh team… (teams.refresh/1): says what moves to a past round, what stays and what blocks,
// read from the engine while it is open, and sends team.refresh for the revision it showed.
faifo::Dialog* teamRefreshDialog(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team);

// Past rounds…: the rounds a refresh closed, with their tasks, decisions and Updates. Read-only.
faifo::Dialog* teamPastRoundsDialog(QWidget* anchor, TeamDirectory* teams, const QJsonObject& team);

namespace team_refresh {
// A dialog body that scrolls; `layout` takes its content.
QScrollArea* scrollBody(QWidget*& form, QVBoxLayout*& layout);
} // namespace team_refresh

} // namespace faifocode

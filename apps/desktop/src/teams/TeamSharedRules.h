#pragma once

class QJsonObject;
class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

class TeamDirectory;

faifo::Dialog* teamSharedRules(QWidget* anchor, TeamDirectory* teams, const QJsonObject& listed);

} // namespace faifocode

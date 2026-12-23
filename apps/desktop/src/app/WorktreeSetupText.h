#pragma once

#include <QJsonObject>
#include <QString>

namespace faifocode {

// Where a live setup job (session.setup.*'s `job`) is, in one line.
[[nodiscard]] QString setupLiveTitle(const QJsonObject& job);
// Why an ended one did not finish and what trying again does.
[[nodiscard]] QString setupFailure(const QJsonObject& job);

} // namespace faifocode

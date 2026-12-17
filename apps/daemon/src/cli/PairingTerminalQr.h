#pragma once

#include <QJsonObject>

namespace faifocode::cli {

[[nodiscard]] int pairingTerminalColumns();
// Prints the original link as a QR. Returns an error message or an empty string on success.
[[nodiscard]] QString printPairingTerminalQr(const QJsonObject& response);

} // namespace faifocode::cli

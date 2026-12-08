#pragma once

#include <QImage>
#include <QString>

namespace faifocode {

[[nodiscard]] QImage makePairingQrCode(const QString& value, int pixels);

} // namespace faifocode

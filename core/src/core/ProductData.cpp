#include "core/ProductData.h"

#include <QDir>
#include <QStandardPaths>

namespace faifocode {

QString productDataDirectory() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return base.isEmpty() ? QString() : QDir(base).filePath(QStringLiteral("Ketsuite/FaifoCode"));
}

} // namespace faifocode

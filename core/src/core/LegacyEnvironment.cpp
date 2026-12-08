#include "LegacyEnvironment.h"

#include <QByteArray>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace faifocode {

void importLegacyEnvironment() {
    const QString legacyPrefix = QStringLiteral("KETPLUS_");
    const QStringList names = QProcessEnvironment::systemEnvironment().keys();
    for (const QString& name : names) {
        if (!name.startsWith(legacyPrefix) || name.startsWith(QStringLiteral("KETPLUS_SYNTAX_")))
            continue;
        const QByteArray legacyName = name.toLocal8Bit();
        const QByteArray newName = "FAIFOCODE_" + name.mid(legacyPrefix.size()).toLocal8Bit();
        if (!qEnvironmentVariableIsSet(newName.constData()))
            qputenv(newName.constData(), qgetenv(legacyName.constData()));
        qunsetenv(legacyName.constData());
    }
}

} // namespace faifocode

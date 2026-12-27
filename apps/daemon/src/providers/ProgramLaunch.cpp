#include "providers/ProgramLaunch.h"

#if defined(Q_OS_WIN)
#include <QFile>
#include <QtEndian>

#include <qt_windows.h>
#endif

namespace faifocode::daemon {

void returnLaunchFailuresToCaller() {
#if defined(Q_OS_WIN)
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS);
#endif
}

bool isProgramImage(const QString& executable) {
#if defined(Q_OS_WIN)
    if (!executable.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
        return true;
    QFile file(executable);
    if (!file.open(QIODevice::ReadOnly))
        return true;
    constexpr qsizetype dosHeaderBytes = 64;
    constexpr qsizetype peOffsetAt = 0x3c;
    const QByteArray header = file.read(dosHeaderBytes);
    if (header.size() < dosHeaderBytes || !header.startsWith("MZ"))
        return false;
    const quint32 peOffset = qFromLittleEndian<quint32>(header.constData() + peOffsetAt);
    return file.seek(peOffset) && file.read(4) == QByteArray("PE\0\0", 4);
#else
    Q_UNUSED(executable)
    return true;
#endif
}

} // namespace faifocode::daemon

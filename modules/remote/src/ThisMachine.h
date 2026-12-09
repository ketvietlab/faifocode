#pragma once

#include <QCoreApplication>
#include <QString>

namespace faifocode::remote {

// The user's own computer, named the way its system names it: the machine picker's first
// entry, the Connections page and messages about this computer.
[[nodiscard]] inline QString thisMachineName() {
#if defined(Q_OS_MACOS)
    return QCoreApplication::translate("ThisMachine", "This Mac");
#elif defined(Q_OS_WIN)
    return QCoreApplication::translate("ThisMachine", "This PC");
#else
    return QCoreApplication::translate("ThisMachine", "This computer");
#endif
}

} // namespace faifocode::remote

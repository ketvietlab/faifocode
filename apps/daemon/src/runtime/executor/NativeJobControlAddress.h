#pragma once

#include <QString>

namespace faifocode::daemon::executor {
// macOS sockaddr_un has a short pathname bound. Job data paths can legitimately
// exceed it; only the control socket lives under this private, short root.
// On Windows the address is a named pipe, whose access list the server sets, and there is no
// directory to prepare.
QString controlAddress(const QString& directory, const QString& lease);
bool ensureControlDirectory(QString* error);
// Whether something is already at `address`; asking does not connect to it.
bool controlAddressExists(const QString& address);
} // namespace faifocode::daemon::executor

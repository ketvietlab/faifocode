#pragma once
#include <QString>
namespace faifocode::remote {
struct DaemonPaths final {
    // FAIFOCODE_DAEMON_DATA_DIR, else productDataDirectory() (core/LegacyAppData.h).
    static QString dataDirectory();
    // Moves the data directory from before the rename when no daemon holds its journal
    // (ADR 0141). Not with FAIFOCODE_DAEMON_DATA_DIR. Returns whether it is now the new one.
    static bool moveLegacyDataDirectory();
    static QString socket();
    // Where a daemon from before FaifoAgent listens (ADR 0141); empty when
    // FAIFOCODE_DAEMON_SOCKET names the socket. Remove one release after the rename.
    static QString legacySocket();
    static QString state();
    static QString token();
};
} // namespace faifocode::remote

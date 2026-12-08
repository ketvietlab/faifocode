#pragma once
#include <QString>
namespace faifocode::remote {
struct DaemonPaths final {
    static QString dataDirectory();
    static QString socket();
    // Where a daemon from before FaifoAgent listens (ADR 0141); empty when
    // FAIFOCODE_DAEMON_SOCKET names the socket. Remove one release after the rename.
    static QString legacySocket();
    static QString state();
    static QString token();
};
} // namespace faifocode::remote

#pragma once
#include <QString>
namespace faifocode::remote {
struct DaemonPaths final {
    // FAIFOCODE_DAEMON_DATA_DIR, else productDataDirectory() (core/ProductData.h).
    static QString dataDirectory();
    static QString socket();
    static QString state();
    static QString token();
};
} // namespace faifocode::remote

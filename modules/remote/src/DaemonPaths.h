#pragma once
#include <QString>
namespace faifocode::remote {
struct DaemonPaths final {
    static QString dataDirectory();
    static QString socket();
    static QString state();
    static QString token();
};
} // namespace faifocode::remote

#include "runner/link/LinkLog.h"

Q_LOGGING_CATEGORY(lcRunnerLink, "faifocode.daemon.runner.link")

#include "protocol/FrameRules.h"

namespace faifocode::daemon::runner::link {

QString loggableCode(const QJsonValue& code) {
    if (code.isString() && faifocode::runner::protocol::rules::isToken(code.toString(), 64))
        return code.toString();
    return QStringLiteral("unknown");
}

} // namespace faifocode::daemon::runner::link

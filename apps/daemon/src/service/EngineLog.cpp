#include "service/EngineLog.h"

#include <QList>
#include <QtLogging>

#include <cstdio>

namespace faifocode::daemon::engine_log {
namespace {

void write(const QtMsgType type, const QMessageLogContext& context, const QString& message) {
    const QByteArray line =
        stamped(qFormatLogMessage(type, context, message), QDateTime::currentDateTimeUtc());
    // One call per message, so lines from several threads stay whole.
    std::fwrite(line.constData(), 1, size_t(line.size()), stderr);
    std::fflush(stderr);
}

} // namespace

QByteArray stamped(const QString& message, const QDateTime& at) {
    const QByteArray time = at.toUTC().toString(Qt::ISODateWithMs).toLatin1() + ' ';
    QByteArray result;
    for (const QByteArray& line : message.toUtf8().split('\n'))
        result += time + line + '\n';
    return result;
}

void install() { qInstallMessageHandler(write); }

} // namespace faifocode::daemon::engine_log

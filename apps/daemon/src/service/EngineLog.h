#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace faifocode::daemon::engine_log {

// `message` as the engine writes it: every line of it starts with the time in UTC to the
// millisecond, so that a support log can be laid next to one from a phone in another time zone.
[[nodiscard]] QByteArray stamped(const QString& message, const QDateTime& at);

// Sends Qt's log messages to standard error in that form for the rest of the process. Only the
// service calls it: the engine's other modes keep an output that their callers read.
void install();

} // namespace faifocode::daemon::engine_log

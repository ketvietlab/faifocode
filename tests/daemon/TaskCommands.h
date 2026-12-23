#pragma once

#include <QJsonArray>
#include <QString>
#include <QStringList>

// The argv of the process jobs that managed task tests start. macOS and Linux run the system
// tools; Windows has none of them and runs TaskCommandFixture.cpp with the same effect.
namespace task_commands {

inline QJsonArray fixtureSteps([[maybe_unused]] const QStringList& steps) {
#if defined(Q_OS_WIN)
    QJsonArray argv{QStringLiteral(FAIFOCODE_TASK_COMMAND)};
    for (const auto& step : steps)
        argv.append(step);
    return argv;
#else
    return {};
#endif
}

// `posix` for /bin/sh, `windows` for the fixture's steps; both must do the same.
inline QJsonArray script([[maybe_unused]] const QString& posix,
                         [[maybe_unused]] const QStringList& windows) {
#if defined(Q_OS_WIN)
    return fixtureSteps(windows);
#else
    return {QStringLiteral("/bin/sh"), QStringLiteral("-c"), posix};
#endif
}

inline QJsonArray sleepFor(int seconds) {
#if defined(Q_OS_WIN)
    return fixtureSteps({QStringLiteral("sleep"), QString::number(seconds)});
#else
    return {QStringLiteral("/bin/sleep"), QString::number(seconds)};
#endif
}

// Writes `text` without a newline and exits 0. `text` holds no printf directive.
inline QJsonArray print(const QString& text) {
#if defined(Q_OS_WIN)
    return fixtureSteps({QStringLiteral("print"), text});
#else
    return {QStringLiteral("/usr/bin/printf"), text};
#endif
}

// A program that exits 0 and one that exits 1, both without output. As an executor, the second
// stands for one that dies before its first receipt.
inline QString succeedingProgram() {
#if defined(Q_OS_WIN)
    return QStringLiteral(FAIFOCODE_TASK_COMMAND);
#else
    return QStringLiteral("/usr/bin/true");
#endif
}
inline QString failingProgram() {
#if defined(Q_OS_WIN)
    return QStringLiteral(FAIFOCODE_TASK_COMMAND); // It exits 1 on the executor's arguments.
#else
    return QStringLiteral("/usr/bin/false");
#endif
}

} // namespace task_commands

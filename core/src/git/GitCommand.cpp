#include "git/GitCommand.h"

#include <QProcess>
#include <QTimer>

#include <memory>
#include <utility>

namespace faifocode {
namespace {

constexpr qsizetype maximumCommandOutput = 8 * 1024 * 1024;

struct CommandState final {
    QByteArray output;
    QByteArray error;
    bool completed{false};
    bool timedOut{false};
    bool outputTooLarge{false};
};

} // namespace

QProcess* startGitCommand(QObject* owner, const QString& executable, const QStringList& arguments,
                          const QString& workingDirectory, const int timeoutMilliseconds,
                          GitCommandCallback callback, const QProcessEnvironment& environment) {
    auto* process = new QProcess(owner);
    auto* timeout = new QTimer(process);
    auto state = std::make_shared<CommandState>();
    timeout->setSingleShot(true);

    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(workingDirectory);
    process->setProgram(executable);
    process->setArguments(arguments);
    process->setProcessChannelMode(QProcess::SeparateChannels);

    const auto collectOutput = [process, state] {
        state->output.append(process->readAllStandardOutput());
        state->error.append(process->readAllStandardError());
        if (state->output.size() + state->error.size() > maximumCommandOutput) {
            state->outputTooLarge = true;
            process->kill();
        }
    };
    QObject::connect(process, &QProcess::readyReadStandardOutput, process, collectOutput);
    QObject::connect(process, &QProcess::readyReadStandardError, process, collectOutput);
    QObject::connect(timeout, &QTimer::timeout, process, [process, state] {
        state->timedOut = true;
        process->kill();
    });

    auto finish = [process, timeout, state, callback = std::move(callback),
                   collectOutput](const int exitCode, const bool completedNormally) mutable {
        if (state->completed) {
            return;
        }
        state->completed = true;
        timeout->stop();
        collectOutput();
        if (state->timedOut) {
            state->error = QByteArray("Git command timed out.");
        } else if (state->outputTooLarge) {
            state->error = QByteArray("Git output exceeded the 8 MiB safety limit.");
        } else if (state->error.trimmed().isEmpty()) {
            if (!completedNormally) {
                state->error = process->errorString().toUtf8();
            } else if (exitCode != 0) {
                state->error = QStringLiteral("Git exited with code %1.").arg(exitCode).toUtf8();
            }
        }
        process->deleteLater();
        callback(exitCode, state->output, state->error,
                 completedNormally && !state->timedOut && !state->outputTooLarge);
    };

    QObject::connect(process, &QProcess::finished, owner,
                     [finish](const int exitCode, const QProcess::ExitStatus status) mutable {
                         finish(exitCode, status == QProcess::NormalExit);
                     });
    QObject::connect(process, &QProcess::errorOccurred, owner,
                     [finish](const QProcess::ProcessError error) mutable {
                         if (error == QProcess::FailedToStart) {
                             finish(-1, false);
                         }
                     });

    timeout->start(timeoutMilliseconds);
    process->start();
    return process;
}

} // namespace faifocode

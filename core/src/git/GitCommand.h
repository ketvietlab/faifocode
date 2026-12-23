#pragma once

#include "git/GitProcessEnvironment.h"

#include <QByteArray>
#include <QStringList>

#include <functional>

class QObject;
class QProcess;

namespace faifocode {

using GitCommandCallback = std::function<void(int exitCode, const QByteArray& output,
                                              const QByteArray& error, bool completedNormally)>;

// Starts one Git command without a shell and answers once, in the owner's thread, with everything
// it printed. The command is killed when it runs longer than the timeout or prints more than 8 MiB,
// and the callback then has completedNormally false and says why. The process is a child of
// `owner` and deletes itself after the answer. An empty working directory keeps this process's own.
QProcess* startGitCommand(QObject* owner, const QString& executable, const QStringList& arguments,
                          const QString& workingDirectory, int timeoutMilliseconds,
                          GitCommandCallback callback,
                          const QProcessEnvironment& environment = gitProcessEnvironment());

} // namespace faifocode

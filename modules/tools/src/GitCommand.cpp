#include "GitCommand.h"

#include "ProcessEnvironment.h"

#include <QProcess>
#include <QProcessEnvironment>

namespace faifocode::git {

GitAnswer runGit(const QString& directory, const QStringList& arguments, const int timeoutMs,
                 const bool cLocale, const git_inspection::Filters filters) {
    QProcess process;
    auto environment = tool_locations::processEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    if (cLocale)
        environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    const auto git = QStringLiteral("git");
    const auto command = git_inspection::prepare(git, directory, environment, arguments, filters);
    if (!command)
        return {{}, QStringLiteral("The repository's filters could not be turned off.")};
    process.start(git, *command);
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return {{}, QStringLiteral("Git could not start or did not answer in time.")};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const auto stderrOutput = process.readAllStandardError();
        const auto error = QString::fromUtf8(stderrOutput).trimmed();
        return {{},
                error.isEmpty() ? QStringLiteral("Git failed.") : error,
                stderrOutput,
                process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1};
    }
    return {process.readAllStandardOutput(), {}};
}

} // namespace faifocode::git

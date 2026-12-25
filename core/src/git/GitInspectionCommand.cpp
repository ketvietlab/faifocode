#include "git/GitInspectionCommand.h"

#include "core/GitInspection.h"

#include <QCoreApplication>

#include <utility>

namespace faifocode {
namespace {

// The repository, the folder and the callback of one inspection, handed from step to step.
struct Inspection {
    QObject* owner;
    QString executable;
    QStringList arguments;
    QString workingDirectory;
    int timeoutMilliseconds;
    GitCommandCallback callback;
};

void run(Inspection inspection, const QStringList& overrides) {
    startGitCommand(
        inspection.owner, inspection.executable,
        git_inspection::command(inspection.arguments, overrides), inspection.workingDirectory,
        inspection.timeoutMilliseconds,
        [callback = std::move(inspection.callback)](const int exitCode, const QByteArray& output,
                                                    const QByteArray& error, const bool completed) {
            callback(exitCode, output, gitInspectionError(error), completed);
        },
        gitInspectionEnvironment());
}

void readFilters(Inspection inspection, const bool scoped) {
    const QStringList query = git_inspection::filterQuery(inspection.arguments, scoped);
    QObject* const owner = inspection.owner;
    const QString executable = inspection.executable;
    const QString workingDirectory = inspection.workingDirectory;
    const int timeout = inspection.timeoutMilliseconds;
    startGitCommand(
        owner, executable, query, workingDirectory, timeout,
        [inspection = std::move(inspection), scoped](const int exitCode, const QByteArray& output,
                                                     const QByteArray& error,
                                                     const bool completed) {
            if (completed && scoped && exitCode == git_inspection::usageError) {
                readFilters(inspection, false);
                return;
            }
            const auto overrides = completed
                                       ? git_inspection::filterOverrides(exitCode, output, scoped)
                                       : std::nullopt;
            if (overrides) {
                run(inspection, *overrides);
                return;
            }
            // The command itself was not run, so its exit code cannot be passed on.
            inspection.callback(-1, {},
                                completed && exitCode == 0
                                    ? QCoreApplication::translate(
                                          "GitInspection",
                                          "A Git filter in this repository has a name FaifoCode "
                                          "cannot turn off, so its changes are not shown.")
                                          .toUtf8()
                                    : error,
                                false);
        },
        gitInspectionEnvironment());
}

} // namespace

QProcessEnvironment gitInspectionEnvironment() {
    QProcessEnvironment environment = gitProcessEnvironment();
    git_inspection::blockDownloads(environment);
    return environment;
}

QByteArray gitInspectionError(const QByteArray& error) {
    if (!git_inspection::lacksObject(error))
        return error;
    return QCoreApplication::translate(
               "GitInspection",
               "Git does not have all the file contents this view needs on this computer. In a "
               "partial clone, FaifoCode does not download them on its own: run git status or git "
               "diff in the terminal, then refresh.")
        .toUtf8();
}

void startGitInspection(QObject* owner, const QString& executable, const QStringList& arguments,
                        const QString& workingDirectory, const int timeoutMilliseconds,
                        GitCommandCallback callback) {
    Inspection inspection{
        owner, executable, arguments, workingDirectory, timeoutMilliseconds, std::move(callback)};
    if (git_inspection::needsFilterOverrides(arguments))
        readFilters(std::move(inspection), true);
    else
        run(std::move(inspection), {});
}

} // namespace faifocode

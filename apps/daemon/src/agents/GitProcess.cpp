#include "agents/GitProcess.h"

#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include <memory>

namespace faifocode::daemon {
namespace {
constexpr int gitTimeoutMs = 10'000;

struct Answer {
    bool ended{false}; // On its own, with exitCode.
    int exitCode{-1};
    QByteArray output;
};

void start(QObject* owner, const QString& directory, const QStringList& arguments,
           const QString& indexFile, std::function<void(const Answer&)> done) {
    auto* process = new QProcess(owner);
    process->setWorkingDirectory(directory);
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto& key : environment.keys())
        if (key.startsWith(QStringLiteral("GIT_"), Qt::CaseInsensitive))
            environment.remove(key);
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    if (!indexFile.isEmpty())
        environment.insert(QStringLiteral("GIT_INDEX_FILE"), indexFile);
    process->setProcessEnvironment(environment);
    auto finish = std::make_shared<std::function<void(const Answer&)>>(std::move(done));
    QObject::connect(process, &QProcess::finished, owner,
                     [process, finish](const int code, const QProcess::ExitStatus status) {
                         (*finish)({.ended = status == QProcess::NormalExit,
                                    .exitCode = code,
                                    .output = process->readAllStandardOutput()});
                         process->deleteLater();
                     });
    QObject::connect(process, &QProcess::errorOccurred, owner,
                     [process, finish](const QProcess::ProcessError error) {
                         if (error != QProcess::FailedToStart)
                             return;
                         (*finish)({});
                         process->deleteLater();
                     });
    QTimer::singleShot(gitTimeoutMs, process, [process] { process->kill(); });
    process->start(QStringLiteral("git"), arguments);
}

// One command and its answer, handed from step to step.
struct Inspection {
    QObject* owner;
    QString directory;
    QStringList arguments;
    QString indexFile;
    git_inspection::Filters filters;
    std::function<void(std::optional<QString>)> done;
};

void run(const Inspection& inspection, const QStringList& overrides) {
    start(inspection.owner, inspection.directory,
          git_inspection::command(inspection.arguments, overrides, inspection.filters),
          inspection.indexFile, [done = inspection.done](const Answer& answer) {
              done(answer.ended && answer.exitCode == 0
                       ? std::optional<QString>(QString::fromUtf8(answer.output))
                       : std::nullopt);
          });
}

void readFilters(const Inspection& inspection, const bool scoped) {
    start(inspection.owner, inspection.directory,
          git_inspection::filterQuery(inspection.arguments, scoped), {},
          [inspection, scoped](const Answer& answer) {
              if (answer.ended && scoped && answer.exitCode == git_inspection::usageError)
                  return readFilters(inspection, false);
              const auto overrides =
                  answer.ended
                      ? git_inspection::filterOverrides(answer.exitCode, answer.output, scoped)
                      : std::nullopt;
              if (overrides)
                  run(inspection, *overrides);
              else
                  inspection.done(std::nullopt);
          });
}
} // namespace

void runGit(QObject* owner, const QString& directory, const QStringList& arguments,
            std::function<void(std::optional<QString>)> done, const QString& indexFile,
            const git_inspection::Filters filters) {
    const Inspection inspection{owner, directory, arguments, indexFile, filters, std::move(done)};
    if (git_inspection::needsFilterOverrides(arguments, filters))
        readFilters(inspection, true);
    else
        run(inspection, {});
}

} // namespace faifocode::daemon

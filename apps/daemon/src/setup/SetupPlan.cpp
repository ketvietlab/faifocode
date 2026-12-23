#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSysInfo>

#include <utility>

namespace faifocode::daemon::setup {
namespace {
QString sha256(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString digestOf(const QJsonArray& facts) {
    return sha256(QJsonDocument(facts).toJson(QJsonDocument::Compact));
}

// A repository made again at the same place is another one.
QString repositoryIdentity(const WorktreeFacts& worktree) {
    const QDateTime born = QFileInfo(worktree.repository).birthTime();
    return worktree.repository + u'|' +
           (born.isValid() ? QString::number(born.toMSecsSinceEpoch()) : QStringLiteral("0"));
}

class Planner final {
  public:
    explicit Planner(const SetupRequest& request) : request_(request) {}

    SetupPlan build() {
        plan_.labels = request_.labels;
        plan_.build = request_.build;
        plan_.test = request_.test;
        const auto worktree = readWorktree(request_.worktree);
        if (!worktree) {
            refuse(QStringLiteral("not_a_worktree"),
                   QStringLiteral("This folder is not the root of a Git worktree."));
            return plan_;
        }
        plan_.worktree = *worktree;
        if (readConfig() && collectSteps() && checkPlaces())
            (void)checkPlatform();
        return plan_;
    }

  private:
    bool refuse(const QString& code, const QString& message, const int line = 0) {
        plan_.errorCode = code;
        plan_.error = message;
        plan_.errorLine = line;
        return false;
    }

    void chooseBase() {
        plan_.candidates = baseRefs(plan_.worktree);
        if (request_.baseRef.isEmpty()) {
            if (!plan_.candidates.isEmpty())
                plan_.base = plan_.candidates.constFirst();
        } else {
            for (const BaseRef& candidate : std::as_const(plan_.candidates))
                if (candidate.ref == request_.baseRef)
                    plan_.base = candidate;
            if (!plan_.base)
                plan_.base =
                    resolveBaseRef(plan_.worktree, request_.baseRef, QStringLiteral("chosen"));
        }
        if (request_.baseCommit.isEmpty())
            return;
        // A worktree cut from a detached HEAD has no ref; the commit names itself.
        if (!plan_.base)
            plan_.base = BaseRef{{}, request_.baseCommit.left(12), QStringLiteral("commit"), {}};
        plan_.base->commit = request_.baseCommit;
    }

    bool readConfig() {
        chooseBase();
        // Where it would run is known without a file, so that what was approved there before can
        // be named and withdrawn. No content is no approval.
        plan_.approval = {repositoryIdentity(plan_.worktree), sha256(QSysInfo::machineUniqueId()),
                          plan_.labels ? plan_.labels->join(u' ') : QString(), QString()};
        if (!plan_.base)
            return refuse(QStringLiteral("base_unavailable"),
                          QStringLiteral("The branch this worktree starts from was not found."));
        const ConfigFile file = readConfigFile(plan_.worktree, *plan_.base);
        plan_.configState = file.state;
        const QString name = QString::fromLatin1(configPath);
        if (file.state == ConfigFile::State::Missing)
            return refuse(QStringLiteral("config_missing"),
                          QStringLiteral("%1 has no %2.").arg(plan_.base->label, name));
        plan_.approval.content =
            file.state == ConfigFile::State::Found ? sha256(file.bytes) : file.blob;
        if (file.state == ConfigFile::State::Refused)
            return refuse(QStringLiteral("config_invalid"), file.error);
        const SetupConfigResult read = readSetupConfig(file.bytes);
        if (!read.ok())
            return refuse(QStringLiteral("config_invalid"), read.error, read.line);
        plan_.config = read.config;
        return true;
    }

    bool collectSteps() {
        const SetupConfig& config = plan_.config;
        if (request_.build && config.build.isEmpty())
            return refuse(QStringLiteral("no_build"),
                          QStringLiteral("The configuration has no build steps."));
        if (request_.test && config.test.isEmpty())
            return refuse(QStringLiteral("no_test"),
                          QStringLiteral("The configuration has no test steps."));
        plan_.steps = config.setup;
        if (request_.build)
            plan_.steps += config.build;
        if (request_.test)
            plan_.steps += config.test;
        return !plan_.steps.isEmpty() ||
               refuse(QStringLiteral("no_setup"),
                      QStringLiteral("There is no setup: choose build or test."));
    }

    // The configuration's own paths, as they are in this worktree now. The script checks the
    // directories again where and when a step runs.
    bool checkPlaces() {
        const QDir root(plan_.worktree.root);
        for (const SetupStep& step : std::as_const(plan_.steps)) {
            const QFileInfo place(root.filePath(step.directory));
            const QString directory = place.canonicalFilePath();
            if (directory.isEmpty() || !QFileInfo(directory).isDir())
                return refuse(QStringLiteral("directory_missing"),
                              QStringLiteral("“%1” runs in %2, which is not in this worktree.")
                                  .arg(step.name, step.directory),
                              step.line);
            if (!holds(plan_.worktree, place.filePath()))
                return refuse(QStringLiteral("outside_worktree"),
                              QStringLiteral("“%1” runs in %2, which leads out of this worktree.")
                                  .arg(step.name, step.directory),
                              step.line);
        }
        for (const QString& path : std::as_const(plan_.config.files)) {
            const QFileInfo file(root.filePath(path));
            if (file.exists() && !file.isFile())
                return refuse(QStringLiteral("not_a_file"),
                              QStringLiteral("%1, listed in “files”, is not a file.").arg(path));
            if (file.exists() && !holds(plan_.worktree, file.filePath()))
                return refuse(
                    QStringLiteral("outside_worktree"),
                    QStringLiteral("%1, listed in “files”, leads out of this worktree.").arg(path));
        }
        for (const QString& path : std::as_const(plan_.config.outputs))
            if (QFileInfo::exists(root.filePath(path)) &&
                !holds(plan_.worktree, root.filePath(path)))
                return refuse(QStringLiteral("outside_worktree"),
                              QStringLiteral("%1, listed in “outputs”, leads out of this worktree.")
                                  .arg(path));
        if (!plan_.remote())
            return true;
        // The Runner's progress file is FaifoCode's own: nothing of the worktree is there.
        const QFileInfo folder(root.filePath(QStringLiteral(".faifocode")));
        const QFileInfo state(root.filePath(QString::fromLatin1(remoteStatePath)));
        const bool folderTaken = folder.isSymLink() || (folder.exists() && !folder.isDir());
        if (folderTaken || state.exists() || state.isSymLink())
            return refuse(QStringLiteral("state_path_taken"),
                          QStringLiteral("Remove %1 from this worktree: a Runner keeps the "
                                         "setup's progress there.")
                              .arg(folderTaken ? QStringLiteral(".faifocode")
                                               : QString::fromLatin1(remoteStatePath)));
        return true;
    }

    // The commands and the script around them are for /bin/sh. Windows has none, and its managed
    // jobs take one line for cmd.exe, so nothing is offered for approval that could not run.
    bool checkPlatform() {
#ifdef Q_OS_WIN
        if (!plan_.remote())
            return refuse(QStringLiteral("unsupported_platform"),
                          QStringLiteral("These commands run with /bin/sh, which Windows does not "
                                         "have. Setup on this machine needs macOS or Linux; a "
                                         "Runner can run it."));
#endif
        return true;
    }

    const SetupRequest& request_;
    SetupPlan plan_;
};
} // namespace

QString SetupApproval::digest() const {
    return content.isEmpty()
               ? QString()
               : digestOf({QStringLiteral("approval-1"), repository, machine, target, content});
}

QString SetupPlan::setupKey() const {
    return digestOf({QStringLiteral("setup-1"), worktree.identity, approval.content});
}

SetupPlan buildPlan(const SetupRequest& request) { return Planner(request).build(); }

} // namespace faifocode::daemon::setup

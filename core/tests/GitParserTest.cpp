#include "git/GitParser.h"
#include "TestSymlink.h"
#include "git/GitRevisionContent.h"
#include "git/GitService.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QtTest>

#include <initializer_list>
#include <memory>

namespace {

QByteArray nulSeparated(const std::initializer_list<QByteArray>& records) {
    QByteArray output;
    for (const auto& record : records) {
        output.append(record);
        output.append('\0');
    }
    return output;
}

bool runGit(const QString& git, const QString& workingDirectory, const QStringList& arguments) {
    QProcess process;
    process.setProgram(git);
    process.setArguments(arguments);
    process.setWorkingDirectory(workingDirectory);
    process.start();
    return process.waitForStarted() && process.waitForFinished() && process.exitCode() == 0;
}

} // namespace

class GitParserTest final : public QObject {
    Q_OBJECT

  private slots:
    void parsesPorcelainV2Status();
    void machineRunnerKeepsTheSamePathLocalRepositoryUntouched();
    void machineRefreshesDoNotOverlap();
    void machineDiffsSkipWhatNobodyWaitsFor();
    void machineDiscardKeepsTheSamePathLocalFile();
    void machineDiscoveryCanRetryAfterBusy_data();
    void machineDiscoveryCanRetryAfterBusy();
    void theListCatchesUpWhenTheStatusAfterAStageFails_data();
    void theListCatchesUpWhenTheStatusAfterAStageFails();
    void theListCatchesUpWhenTheStatusAfterAMachineDiscardFails_data();
    void theListCatchesUpWhenTheStatusAfterAMachineDiscardFails();
    void theStatusAfterAStageIsNotRetriedForever_data();
    void theStatusAfterAStageIsNotRetriedForever();
    void changeNoticesDoNotUseUpTheTriesAfterAStage_data();
    void changeNoticesDoNotUseUpTheTriesAfterAStage();
    void noTryStartsOnceTheTimeAfterAStageIsUp();
    void theListSaysItIsOldWhenNoStatusAnswers();
    void aStageDuringAWaitingStatusIsShown_data();
    void aStageDuringAWaitingStatusIsShown();
    void aFailedRefreshWithoutAChangeIsNotRetried();
    void stagesLiteralPathsAndCommitsOnlyTheIndex();
    void parsesWorktreeList();
    void discoversWorktreesAndProducesDiffs();
    void diffsSymlinksAsLinks();
    void diffsUntrackedFilesWithDecomposedNames();
    void stopsPendingCommandsBeforeDestruction();
    void answersOnlyTheNewestDiffRequest();
    void refreshesWhenGitRunsOutsideFaifoCode();
    void diffsFilesBeforeTheFirstCommit();
    void stagesEditedRenameWithoutStagingRecreatedSource();
    void separatesStagedDeletionFromUntrackedReplacement();
    void fencesMutationsToTheSelectedRepository();
    void discardsWorkingTreeChangesOfATrackedFile();
    void readsTheStagedCopyForChangeMarkers();
    void rejectsMutationWhenNestedRepositoryDisappears();
    void rejectsConfiguredWorktreeOutsideWorkspace();
    void clearsPreviousWorktreesBeforeDiscoveringNewRoot();
    void reportsGitDiscoveryFailure();
    void diffsAMovedSubmoduleAsAGitlink();
    void previewReadsOnlyTheLatestRegularWorkingFile();
};

void GitParserTest::parsesPorcelainV2Status() {
    const QByteArray output = nulSeparated({
        "# branch.oid 0123456789abcdef",
        "# branch.head feature/git",
        "# branch.upstream origin/feature/git",
        "# branch.ab +2 -1",
        "1 .M N... 100644 100644 100644 aaaaa bbbbb src/main.cpp",
        "1 M. N... 100644 100644 100644 aaaaa bbbbb staged file.txt",
        "2 R. N... 100644 100644 100644 aaaaa bbbbb R100 new name.txt",
        "old name.txt",
        "? notes new.txt",
    });

    const auto snapshot = faifocode::git_parser::parseStatus(output, QStringLiteral("/repo"));
    QCOMPARE(snapshot.repositoryRoot,
             QDir::cleanPath(QFileInfo(QStringLiteral("/repo")).absoluteFilePath()));
    QCOMPARE(snapshot.head, QStringLiteral("0123456789abcdef"));
    QCOMPARE(snapshot.branch, QStringLiteral("feature/git"));
    QCOMPARE(snapshot.upstream, QStringLiteral("origin/feature/git"));
    QCOMPARE(snapshot.ahead, 2);
    QCOMPARE(snapshot.behind, 1);
    QCOMPARE(snapshot.files.size(), 4);
    QCOMPARE(snapshot.files.at(0).path, QStringLiteral("src/main.cpp"));
    QCOMPARE(snapshot.files.at(0).worktreeCode, QLatin1Char('M'));
    QVERIFY(!snapshot.files.at(0).hasStagedChange());
    QVERIFY(snapshot.files.at(0).hasUnstagedChange());
    QCOMPARE(snapshot.files.at(1).path, QStringLiteral("staged file.txt"));
    QCOMPARE(snapshot.files.at(1).indexCode, QLatin1Char('M'));
    QVERIFY(snapshot.files.at(1).hasStagedChange());
    QVERIFY(!snapshot.files.at(1).hasUnstagedChange());
    QCOMPARE(snapshot.files.at(2).path, QStringLiteral("new name.txt"));
    QCOMPARE(snapshot.files.at(2).originalPath, QStringLiteral("old name.txt"));
    QVERIFY(snapshot.files.at(3).untracked);
    QCOMPARE(snapshot.files.at(3).path, QStringLiteral("notes new.txt"));
    QVERIFY(!snapshot.files.at(3).hasStagedChange());
    QVERIFY(snapshot.files.at(3).hasUnstagedChange());
}

void GitParserTest::parsesWorktreeList() {
    const QByteArray output = nulSeparated({
        "worktree /repo",
        "HEAD 01234567",
        "branch refs/heads/main",
        "",
        "worktree /repo-feature",
        "HEAD abcdef01",
        "branch refs/heads/feature/git",
        "locked editing",
        "",
        "worktree /repo-detached",
        "HEAD fedcba98",
        "detached",
        "",
        "worktree /repo-locked",
        "HEAD 76543210",
        "branch refs/heads/locked",
        "locked",
        "",
    });

    const auto worktrees =
        faifocode::git_parser::parseWorktrees(output, QDir::cleanPath(QStringLiteral("/repo")));
    QCOMPARE(worktrees.size(), 4);
    QVERIFY(worktrees.at(0).current);
    QCOMPARE(worktrees.at(0).branch, QStringLiteral("main"));
    QCOMPARE(worktrees.at(1).branch, QStringLiteral("feature/git"));
    QVERIFY(worktrees.at(1).locked);
    QCOMPARE(worktrees.at(1).lockReason, QStringLiteral("editing"));
    QVERIFY(!worktrees.at(0).locked);
    QVERIFY(worktrees.at(2).detached);
    QCOMPARE(worktrees.at(2).head, QStringLiteral("fedcba98"));
    QVERIFY(worktrees.at(3).locked);
    QVERIFY(worktrees.at(3).lockReason.isEmpty());
}

void GitParserTest::discoversWorktreesAndProducesDiffs() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty()) {
        QSKIP("Git is not installed on this machine");
    }

    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString root = temporary.filePath(QStringLiteral("main"));
    // Git prints checkout and metadata paths verbatim. A POSIX checkout can
    // end in whitespace, including a line feed.
#ifdef Q_OS_WIN
    const QString linkedRoot = temporary.filePath(QStringLiteral("feature branch"));
#else
    const QString linkedRoot = temporary.filePath(QStringLiteral("feature branch \n "));
#endif
    QVERIFY(QDir().mkpath(root));
    QVERIFY(runGit(git, root, {QStringLiteral("init")}));

    QFile tracked(QDir(root).filePath(QStringLiteral("tracked.txt")));
    QVERIFY(tracked.open(QIODevice::WriteOnly));
    QCOMPARE(tracked.write("before\n"), 7);
    tracked.close();
    QVERIFY(runGit(git, root, {QStringLiteral("add"), QStringLiteral("tracked.txt")}));
    QVERIFY(runGit(git, root,
                   {QStringLiteral("-c"), QStringLiteral("user.name=FaifoCode Test"),
                    QStringLiteral("-c"), QStringLiteral("user.email=test@faifocode.invalid"),
                    QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Initial")}));
    QVERIFY(runGit(git, root, {QStringLiteral("branch"), QStringLiteral("feature/worktree")}));
    QVERIFY(runGit(git, root,
                   {QStringLiteral("worktree"), QStringLiteral("add"), linkedRoot,
                    QStringLiteral("feature/worktree")}));

    faifocode::GitService service;
    service.setWorkspacePath(root);
    QTRY_VERIFY_WITH_TIMEOUT(service.snapshot().isRepository(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(service.worktrees().size(), 2, 5000);
    QCOMPARE(service.snapshot().repositoryRoot, QFileInfo(root).canonicalFilePath());
    QVERIFY(service.worktrees().at(0).current);
    QCOMPARE(service.worktrees().at(1).branch, QStringLiteral("feature/worktree"));

    QVERIFY(tracked.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(tracked.write("after\n"), 6);
    tracked.close();
    service.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 1, 5000);

    QString trackedDiff;
    QString trackedError;
    bool trackedFinished = false;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString& path, const faifocode::GitDiffMode mode, const QString& diff,
                const QString& error) {
                if (path == tracked.fileName() && mode == faifocode::GitDiffMode::Combined) {
                    trackedDiff = diff;
                    trackedError = error;
                    trackedFinished = true;
                }
            });
    service.requestDiff(tracked.fileName());
    QTRY_VERIFY_WITH_TIMEOUT(trackedFinished, 5000);
    QVERIFY2(trackedError.isEmpty(), qPrintable(trackedError));
    QVERIFY(trackedDiff.contains(QStringLiteral("-before")));
    QVERIFY(trackedDiff.contains(QStringLiteral("+after")));

    QVERIFY(runGit(git, root, {QStringLiteral("add"), QStringLiteral("tracked.txt")}));
    QVERIFY(tracked.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(tracked.write("working\n"), 8);
    tracked.close();
    service.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(service.snapshot().files.at(0).hasStagedChange(), 5000);
    QVERIFY(service.snapshot().files.at(0).hasUnstagedChange());

    QString stagedDiff;
    QString unstagedDiff;
    bool stagedFinished = false;
    bool unstagedFinished = false;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString& path, const faifocode::GitDiffMode mode, const QString& diff,
                const QString&) {
                if (path != tracked.fileName()) {
                    return;
                }
                if (mode == faifocode::GitDiffMode::Staged) {
                    stagedDiff = diff;
                    stagedFinished = true;
                } else if (mode == faifocode::GitDiffMode::Unstaged) {
                    unstagedDiff = diff;
                    unstagedFinished = true;
                }
            });
    // Only the newest request is answered, so ask one at a time.
    service.requestDiff(tracked.fileName(), faifocode::GitDiffMode::Staged);
    QTRY_VERIFY_WITH_TIMEOUT(stagedFinished, 5000);
    service.requestDiff(tracked.fileName(), faifocode::GitDiffMode::Unstaged);
    QTRY_VERIFY_WITH_TIMEOUT(unstagedFinished, 5000);
    QVERIFY(stagedDiff.contains(QStringLiteral("-before")));
    QVERIFY(stagedDiff.contains(QStringLiteral("+after")));
    QVERIFY(unstagedDiff.contains(QStringLiteral("-after")));
    QVERIFY(unstagedDiff.contains(QStringLiteral("+working")));

    const QString untrackedPath = QDir(root).filePath(QStringLiteral("untracked.txt"));
    QFile untracked(untrackedPath);
    QVERIFY(untracked.open(QIODevice::WriteOnly));
    QCOMPARE(untracked.write("new\n"), 4);
    untracked.close();
    service.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 2, 5000);

    QString untrackedDiff;
    QString untrackedError;
    bool untrackedFinished = false;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString& path, const faifocode::GitDiffMode mode, const QString& diff,
                const QString& error) {
                if (path == untrackedPath && mode == faifocode::GitDiffMode::Unstaged) {
                    untrackedDiff = diff;
                    untrackedError = error;
                    untrackedFinished = true;
                }
            });
    service.requestDiff(untrackedPath, faifocode::GitDiffMode::Unstaged);
    QTRY_VERIFY_WITH_TIMEOUT(untrackedFinished, 5000);
    QVERIFY2(untrackedError.isEmpty(), qPrintable(untrackedError));
    QVERIFY2(untrackedDiff.contains(QStringLiteral("+new")), qPrintable(untrackedDiff));

    QVERIFY(QFileInfo(QDir(linkedRoot).filePath(".git")).isFile());
    QVERIFY(runGit(git, linkedRoot, {"switch", "--detach"}));
    service.setWorkspacePath(linkedRoot);
    QTRY_VERIFY_WITH_TIMEOUT(service.snapshot().isRepository(), 5000);
    QCOMPARE(service.snapshot().repositoryRoot, QFileInfo(linkedRoot).canonicalFilePath());
    QVERIFY(service.snapshot().branch.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(service.worktrees().size(), 2, 5000);
    QVERIFY(service.worktrees().at(1).current);
    QVERIFY(service.worktrees().at(1).detached);
}

void GitParserTest::diffsSymlinksAsLinks() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("Git is not installed.");

    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString root = temporary.filePath(QStringLiteral("repo"));
    const QString outside = temporary.filePath(QStringLiteral("outside.txt"));
    QVERIFY(QDir().mkpath(QDir(root).filePath(QStringLiteral("sub"))));
    QVERIFY(runGit(git, root, {QStringLiteral("init"), QStringLiteral("-q")}));
    const auto write = [](const QString& path, const QByteArray& contents) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
    };
    QVERIFY(write(QDir(root).filePath(QStringLiteral("sub/target.txt")), "target before\n"));
    QVERIFY(write(QDir(root).filePath(QStringLiteral("other.txt")), "other\n"));
    QVERIFY(write(outside, "outside\n"));
    const QString link = QDir(root).filePath(QStringLiteral("link.txt"));
    const QString outsideLink = QDir(root).filePath(QStringLiteral("outside-link.txt"));
    const QString firstLinkError =
        faifocode::test::createSymlink(QStringLiteral("sub/target.txt"), link);
    QVERIFY2(firstLinkError.isEmpty(), qPrintable(firstLinkError));
    const QString outsideLinkError = faifocode::test::createSymlink(outside, outsideLink);
    QVERIFY2(outsideLinkError.isEmpty(), qPrintable(outsideLinkError));
    QVERIFY(runGit(
        git, root,
        {QStringLiteral("config"), QStringLiteral("core.symlinks"), QStringLiteral("true")}));
    QVERIFY(runGit(git, root, {QStringLiteral("add"), QStringLiteral(".")}));
    QVERIFY(runGit(git, root,
                   {QStringLiteral("-c"), QStringLiteral("user.name=FaifoCode Test"),
                    QStringLiteral("-c"), QStringLiteral("user.email=test@faifocode.invalid"),
                    QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"),
                    QStringLiteral("Initial")}));

    // Retarget both links and change the old target, so a diff of the target would differ.
    QVERIFY(QFile::remove(link));
    const QString retargetError = faifocode::test::createSymlink(QStringLiteral("other.txt"), link);
    QVERIFY2(retargetError.isEmpty(), qPrintable(retargetError));
    QVERIFY(QFile::remove(outsideLink));
    const QString outsideRetargetError =
        faifocode::test::createSymlink(QStringLiteral("other.txt"), outsideLink);
    QVERIFY2(outsideRetargetError.isEmpty(), qPrintable(outsideRetargetError));
    QVERIFY(write(QDir(root).filePath(QStringLiteral("sub/target.txt")), "target after\n"));

    faifocode::GitService service;
    service.setWorkspacePath(root);
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 3, 5000);

    QHash<QString, QString> diffs;
    QHash<QString, QString> errors;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString& path, const faifocode::GitDiffMode, const QString& diff,
                const QString& error) {
                diffs.insert(path, diff);
                errors.insert(path, error);
            });
    // Only the newest request is answered, so ask one at a time.
    for (const QString& path : {link, outsideLink}) {
        service.requestDiff(path);
        QTRY_VERIFY_WITH_TIMEOUT(diffs.contains(path), 5000);
    }

    QVERIFY2(errors.value(link).isEmpty(), qPrintable(errors.value(link)));
    QVERIFY2(diffs.value(link).contains(QStringLiteral("-sub/target.txt")),
             qPrintable(diffs.value(link)));
    QVERIFY(diffs.value(link).contains(QStringLiteral("+other.txt")));
    QVERIFY(!diffs.value(link).contains(QStringLiteral("target after")));

    QVERIFY2(errors.value(outsideLink).isEmpty(), qPrintable(errors.value(outsideLink)));
    QVERIFY2(diffs.value(outsideLink).contains(QStringLiteral("+other.txt")),
             qPrintable(diffs.value(outsideLink)));
}

void GitParserTest::diffsUntrackedFilesWithDecomposedNames() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("Git is not installed.");

    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString root = QFileInfo(workspace.path()).canonicalFilePath();
    QVERIFY(runGit(git, root, {QStringLiteral("init"), QStringLiteral("-q")}));
    // Some tools write names decomposed (NFD); Git on macOS reports them precomposed (NFC).
    const QString name =
        QStringLiteral("t\u00e0i-li\u1ec7u.md").normalized(QString::NormalizationForm_D);
    const QString path = QDir(root).filePath(name);
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("xin chao\n"), 9);
    }

    faifocode::GitService service;
    service.setWorkspacePath(root);
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 1, 5000);
    QVERIFY(service.snapshot().files.at(0).untracked);

    QString diff;
    QString error;
    bool finished = false;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString&, const faifocode::GitDiffMode, const QString& output,
                const QString& message) {
                diff = output;
                error = message;
                finished = true;
            });
    service.requestDiff(path, faifocode::GitDiffMode::Unstaged);
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY2(diff.contains(QStringLiteral("+xin chao")), qPrintable(diff));
}

void GitParserTest::stopsPendingCommandsBeforeDestruction() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    QVERIFY(runGit(git, workspace.path(), {QStringLiteral("init"), QStringLiteral("-q")}));
    auto service = std::make_unique<faifocode::GitService>();
    service->setWorkspacePath(workspace.path());
    QTRY_VERIFY_WITH_TIMEOUT(!service->worktrees().isEmpty(), 5000);
    service->refresh();
    QList<QPointer<QProcess>> pending;
    for (auto* process : service->findChildren<QProcess*>()) {
        if (process->state() != QProcess::NotRunning) {
            QVERIFY(process->waitForStarted(5000));
            pending.append(process);
        }
    }
    QVERIFY(!pending.isEmpty());
    bool runningAtOwnerDestruction = false;
    connect(service.get(), &QObject::destroyed, this, [&runningAtOwnerDestruction, pending] {
        for (const auto& process : pending)
            runningAtOwnerDestruction |= process && process->state() != QProcess::NotRunning;
    });
    service.reset();
    // Producers must stop while the derived service's snapshot/worktree data still exists.
    QVERIFY(!runningAtOwnerDestruction);
    for (const auto& process : pending)
        QVERIFY(process.isNull());
}

void GitParserTest::diffsFilesBeforeTheFirstCommit() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("Git is not installed.");

    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    // Canonical, because a deleted file cannot be resolved through /var -> /private/var.
    const QString root = QFileInfo(workspace.path()).canonicalFilePath();
    QVERIFY(runGit(git, root, {QStringLiteral("init"), QStringLiteral("-q")}));
    const QString staged = QDir(root).filePath(QStringLiteral("staged.txt"));
    const QString removed = QDir(root).filePath(QStringLiteral("removed.txt"));
    for (const QString& path : {staged, removed}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("first\n"), 6);
    }
    // A tracked symlink whose target does not exist is still an entry on disk.
    const QString danglingLink = QDir(root).filePath(QStringLiteral("dangling-link"));
    const QString danglingError =
        faifocode::test::createSymlink(QStringLiteral("missing-target"), danglingLink);
    QVERIFY2(danglingError.isEmpty(), qPrintable(danglingError));
    QVERIFY(runGit(
        git, root,
        {QStringLiteral("config"), QStringLiteral("core.symlinks"), QStringLiteral("true")}));
    QVERIFY(runGit(git, root, {QStringLiteral("add"), QStringLiteral(".")}));
    // Staged, then deleted from the working tree: only the index still has it.
    QVERIFY(QFile::remove(removed));

    faifocode::GitService service;
    service.setWorkspacePath(root);
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 3, 5000);
    QCOMPARE(service.snapshot().head, QStringLiteral("(initial)"));

    QHash<QString, QString> diffs;
    QHash<QString, QString> errors;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString& path, const faifocode::GitDiffMode, const QString& diff,
                const QString& error) {
                diffs.insert(path, diff);
                errors.insert(path, error);
            });
    for (const QString& path : {staged, removed, danglingLink}) {
        service.requestDiff(path);
        QTRY_VERIFY_WITH_TIMEOUT(diffs.contains(path), 5000);
    }
    QVERIFY2(errors.value(danglingLink).isEmpty(), qPrintable(errors.value(danglingLink)));
    QVERIFY2(diffs.value(danglingLink).contains(QStringLiteral("new file mode 120000")),
             qPrintable(diffs.value(danglingLink)));
    QVERIFY(diffs.value(danglingLink).contains(QStringLiteral("+missing-target")));
    QVERIFY2(errors.value(staged).isEmpty(), qPrintable(errors.value(staged)));
    QVERIFY2(diffs.value(staged).contains(QStringLiteral("+first")),
             qPrintable(diffs.value(staged)));
    // Absent from both the working tree and the (empty) HEAD: no combined change.
    QVERIFY2(errors.value(removed).isEmpty(), qPrintable(errors.value(removed)));
    QVERIFY2(diffs.contains(removed) && diffs.value(removed).isEmpty(),
             qPrintable(diffs.value(removed)));
}

void GitParserTest::answersOnlyTheNewestDiffRequest() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("Git is not installed.");

    QTemporaryDir workspace;
    QTemporaryDir other;
    QVERIFY(workspace.isValid() && other.isValid());
    const QString root = QFileInfo(workspace.path()).canonicalFilePath();
    QVERIFY(runGit(git, root, {QStringLiteral("init"), QStringLiteral("-q")}));
    QVERIFY(runGit(git, other.path(), {QStringLiteral("init"), QStringLiteral("-q")}));
    const QString first = QDir(root).filePath(QStringLiteral("first.txt"));
    const QString second = QDir(root).filePath(QStringLiteral("second.txt"));
    for (const QString& path : {first, second}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("line\n"), 5);
    }

    faifocode::GitService service;
    service.setWorkspacePath(root);
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 2, 5000);

    QStringList answered;
    connect(&service, &faifocode::GitService::diffReady, &service,
            [&](const QString& path, const faifocode::GitDiffMode, const QString&, const QString&) {
                answered.append(path);
            });
    // An older reply arriving later would replace the diff the user asked for last.
    service.requestDiff(first, faifocode::GitDiffMode::Unstaged);
    service.requestDiff(second, faifocode::GitDiffMode::Unstaged);
    QTRY_COMPARE_WITH_TIMEOUT(answered.size(), 1, 5000);
    QTest::qWait(300);
    QCOMPARE(answered, QStringList{second});

    // A diff of the previous workspace never opens in the new one.
    answered.clear();
    service.requestDiff(first, faifocode::GitDiffMode::Unstaged);
    service.setWorkspacePath(other.path());
    QTest::qWait(500);
    QVERIFY(answered.isEmpty());
}

void GitParserTest::refreshesWhenGitRunsOutsideFaifoCode() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("Git is not installed.");

    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString root = QFileInfo(workspace.path()).canonicalFilePath();
    QVERIFY(runGit(git, root, {QStringLiteral("init"), QStringLiteral("-q")}));
    {
        QFile file(QDir(root).filePath(QStringLiteral("notes.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("notes\n"), 6);
    }

    faifocode::GitService service;
    service.setWorkspacePath(root);
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 1, 5000);
    QVERIFY(service.snapshot().files.at(0).untracked);

    // Like a terminal or an agent: Git runs without FaifoCode asking for a refresh.
    QVERIFY(runGit(git, root, {QStringLiteral("add"), QStringLiteral("notes.txt")}));
    QTRY_VERIFY_WITH_TIMEOUT(!service.snapshot().files.isEmpty() &&
                                 service.snapshot().files.at(0).hasStagedChange(),
                             5000);

    QVERIFY(runGit(git, root,
                   {QStringLiteral("-c"), QStringLiteral("user.name=FaifoCode Test"),
                    QStringLiteral("-c"), QStringLiteral("user.email=test@faifocode.invalid"),
                    QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"),
                    QStringLiteral("Initial")}));
    QTRY_VERIFY_WITH_TIMEOUT(service.snapshot().files.isEmpty(), 5000);
    QVERIFY(service.snapshot().head != QStringLiteral("(initial)"));

    QVERIFY(runGit(git, root,
                   {QStringLiteral("checkout"), QStringLiteral("-q"), QStringLiteral("-b"),
                    QStringLiteral("feature/watch")}));
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().branch, QStringLiteral("feature/watch"), 5000);
}

QTEST_MAIN(GitParserTest)
#include "GitParserTest.moc"

void GitParserTest::stagesLiteralPathsAndCommitsOnlyTheIndex() {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        QSKIP("git unavailable");
    QTemporaryDir repo;
    QVERIFY(repo.isValid());
    QVERIFY(runGit(git, repo.path(), {"init", "-q"}));
    QVERIFY(runGit(git, repo.path(), {"config", "user.name", "FaifoCode Test"}));
    QVERIFY(runGit(git, repo.path(), {"config", "user.email", "test@faifocode.invalid"}));
    QVERIFY(runGit(git, repo.path(), {"config", "commit.gpgsign", "false"}));
    QVERIFY(QDir().mkpath(repo.filePath("empty-hooks")));
    QVERIFY(runGit(git, repo.path(), {"config", "core.hooksPath", repo.filePath("empty-hooks")}));
    for (const QString name : {QStringLiteral("a[1].txt"), QStringLiteral("kept.txt")}) {
        QFile file(repo.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("content\n");
    }
    faifocode::GitService service;
    QSignalSpy finished(&service, &faifocode::GitService::mutationFinished);
    service.setWorkspacePath(repo.path());
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 2, 5000);
    service.stageFile(repo.filePath("../outside.txt"));
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.takeFirst().at(1).toBool());
    service.stageFile(repo.filePath("a[1].txt"));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
    QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
    finished.removeFirst();
    QTRY_VERIFY_WITH_TIMEOUT(service.snapshot().files.first().hasStagedChange(), 5000);
    service.unstageFile(repo.filePath("a[1].txt"));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
    QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
    finished.removeFirst();
    QVERIFY(QFile::exists(repo.filePath("a[1].txt")));
    QTRY_VERIFY_WITH_TIMEOUT(!service.snapshot().files.first().hasStagedChange(), 5000);
    service.stageFile(repo.filePath("a[1].txt"));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
    QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
    finished.removeFirst();
    QTRY_VERIFY_WITH_TIMEOUT(service.snapshot().files.first().hasStagedChange(), 5000);
    service.commitStaged("Commit only the selected file");
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
    QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 1, 5000);
    QCOMPARE(service.snapshot().files.first().path, QStringLiteral("kept.txt"));
    QVERIFY(service.snapshot().files.first().untracked);
}

namespace {

bool writeGitFixture(const QString& path, const QByteArray& content) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

bool commitGitFixture(const QString& git, const QDir& root) {
    return runGit(git, root.path(),
                  {"-c", "user.name=FaifoCode Test", "-c", "user.email=test@faifocode.invalid",
                   "-c", "commit.gpgsign=false", "commit", "-qm", "Initial"});
}

} // namespace

// Discard returns a tracked file to its staged text and leaves other files alone. New files
// go to the Trash, which this test does not exercise so it leaves the user's Trash untouched.
void GitParserTest::discardsWorkingTreeChangesOfATrackedFile() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(QFileInfo(temp.path()).canonicalFilePath());
    QVERIFY(runGit(git, root.path(), {"init", "-q"}));
    // Git for Windows converts line endings by default, and the bytes are compared below.
    QVERIFY(runGit(git, root.path(), {"config", "core.autocrlf", "false"}));
    QVERIFY(writeGitFixture(root.filePath("tracked.txt"), "committed\n"));
    QVERIFY(runGit(git, root.path(), {"add", "tracked.txt"}));
    QVERIFY(commitGitFixture(git, root));
    QVERIFY(writeGitFixture(root.filePath("tracked.txt"), "edited\n"));
    QVERIFY(writeGitFixture(root.filePath("other.txt"), "new\n"));

    faifocode::GitService service;
    QSignalSpy finished(&service, &faifocode::GitService::mutationFinished);
    service.setWorkspacePath(root.path());
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 2, 5000);
    service.discardFile(root.filePath("../outside.txt"));
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.takeFirst().at(1).toBool());

    service.discardFile(root.filePath("tracked.txt"));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
    QCOMPARE(finished.first().at(0).toString(), QStringLiteral("discard"));
    QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
    QFile file(root.filePath("tracked.txt"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("committed\n"));
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 1, 5000);
    QCOMPARE(service.snapshot().files.first().path, QStringLiteral("other.txt"));
}

void GitParserTest::machineRunnerKeepsTheSamePathLocalRepositoryUntouched() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    const QDir root(QFileInfo(directory.path()).canonicalFilePath());
    QVERIFY(runGit(git, root.path(), {"init", "-q"}));
    const auto filePath = root.filePath("notes.md");
    QVERIFY(writeGitFixture(filePath, "local copy\n"));
    QVERIFY(runGit(git, root.path(), {"add", "notes.md"}));
    QVERIFY(commitGitFixture(git, root));
    QFile index(root.filePath(".git/index"));
    QVERIFY(index.open(QIODevice::ReadOnly));
    const QByteArray localIndex = index.readAll();
    index.close();

    faifocode::GitService service;
    const QString metadata = root.filePath(".remote-metadata");
    QStringList mutation;
    service.setRunner([&](const QStringList& args, const QString& working,
                          faifocode::GitService::CommandCallback done) {
        QCOMPARE(working, root.path());
        const QByteArray rootLine = root.path().toUtf8() + '\n';
        if (args == QStringList{"rev-parse", "--show-toplevel"}) {
            done(0, rootLine, {}, true);
            return;
        }
        if (args == QStringList{"rev-parse", "--show-toplevel", "--absolute-git-dir"}) {
            done(0, rootLine + metadata.toUtf8() + '\n', {}, true);
            return;
        }
        QCOMPARE(args.mid(0, 4), (QStringList{"--git-dir", metadata, "--work-tree", root.path()}));
        if (args.at(4) == "status") {
            done(0, nulSeparated({"# branch.head phone-fixture", "? notes.md"}), {}, true);
        } else if (args.at(4) == "worktree") {
            done(0, nulSeparated({"worktree " + root.path().toUtf8()}), {}, true);
        } else if (args.at(4) == "add") {
            mutation = args.mid(4);
            done(0, {}, {}, true);
        } else {
            QFAIL("Unexpected Git command on the machine runner.");
        }
    });
    service.setWorkspacePath(root.path());
    QCOMPARE(service.snapshot().branch, QString("phone-fixture"));
    QCOMPARE(service.worktrees().value(0).path, root.path());
    QSignalSpy mutations(&service, &faifocode::GitService::mutationFinished);
    service.stageFile(filePath);
    QCOMPARE(mutation, (QStringList{"add", "--", ":(literal)notes.md"}));
    QCOMPARE(mutations.size(), 1);
    QVERIFY(mutations.first().at(1).toBool());
    QVERIFY(index.open(QIODevice::ReadOnly));
    QCOMPARE(index.readAll(), localIndex);
    QFile localFile(filePath);
    QVERIFY(localFile.open(QIODevice::ReadOnly));
    QCOMPARE(localFile.readAll(), QByteArray("local copy\n"));
}

void GitParserTest::machineRefreshesDoNotOverlap() {
    const QString root = QStringLiteral("/srv/repo");
    const QByteArray rootLine = root.toUtf8() + '\n';
    faifocode::GitService service;
    QList<faifocode::GitService::CommandCallback> statuses;
    service.setRunner([&](const QStringList& args, const QString&,
                          faifocode::GitService::CommandCallback done) {
        if (args.first() == "rev-parse")
            done(0, args.size() == 2 ? rootLine : rootLine + root.toUtf8() + "/.git\n", {}, true);
        else if (args.at(4) == "status")
            statuses.append(std::move(done));
        else
            done(0, nulSeparated({"worktree " + root.toUtf8()}), {}, true);
    });
    service.setWorkspacePath(root);
    QCOMPARE(statuses.size(), 1);
    // Changes keep arriving while a slow status runs: its answer still counts, and one more
    // status follows for all of them.
    for (int change = 0; change < 5; ++change)
        service.refresh();
    QCOMPARE(statuses.size(), 1);
    statuses.takeFirst()(0, nulSeparated({"# branch.head first"}), {}, true);
    QCOMPARE(service.snapshot().branch, QString("first"));
    QTRY_COMPARE(statuses.size(), 1);
    statuses.takeFirst()(0, nulSeparated({"# branch.head second"}), {}, true);
    QCOMPARE(service.snapshot().branch, QString("second"));
    QTest::qWait(50);
    QVERIFY(statuses.isEmpty());
    // A new folder does not wait for the previous one's status.
    service.refresh();
    QCOMPARE(statuses.size(), 1);
    service.setWorkspacePath(root);
    QCOMPARE(statuses.size(), 2);
    statuses.takeFirst()(0, nulSeparated({"# branch.head stale"}), {}, true);
    QVERIFY(service.snapshot().branch != QString("stale"));
    statuses.takeFirst()(0, nulSeparated({"# branch.head third"}), {}, true);
    QCOMPARE(service.snapshot().branch, QString("third"));
}

// Going down a list of files asks for a diff of each. A machine sends every one in full, so only
// two are on their way at a time and only the newest of the others is asked for.
void GitParserTest::machineDiffsSkipWhatNobodyWaitsFor() {
    const QString root = QStringLiteral("/srv/repo");
    const QByteArray rootLine = root.toUtf8() + '\n';
    faifocode::GitService service;
    QStringList asked;
    QList<faifocode::GitService::CommandCallback> diffs;
    service.setRunner([&](const QStringList& args, const QString&,
                          faifocode::GitService::CommandCallback done) {
        if (args.first() == "rev-parse") {
            done(0, args.size() == 2 ? rootLine : rootLine + root.toUtf8() + "/.git\n", {}, true);
        } else if (args.at(4) == "diff") {
            asked.append(args.last().section(u'/', -1).remove(":(literal)"));
            diffs.append(std::move(done));
        } else {
            done(0, args.at(4) == "status" ? nulSeparated({"# branch.head main"}) : QByteArray{},
                 {}, true);
        }
    });
    service.setWorkspacePath(root);
    QStringList shown;
    connect(&service, &faifocode::GitService::diffReady, this,
            [&shown](const QString& path, faifocode::GitDiffMode, const QString& diff,
                     const QString& error) {
                shown.append(path.section(u'/', -1) + ": " + (error.isEmpty() ? diff : error));
            });
    const auto ask = [&service, &root](const int from, const int to) {
        for (int file = from; file <= to; ++file)
            service.requestDiff(root + QStringLiteral("/%1.txt").arg(file));
    };

    ask(1, 10);
    QCOMPARE(asked, (QStringList{"1.txt", "2.txt"}));
    diffs.takeLast()(0, "second", {}, true);
    QCOMPARE(asked, (QStringList{"1.txt", "2.txt", "10.txt"}));
    QVERIFY(shown.isEmpty());
    diffs.takeLast()(0, "tenth", {}, true);
    QCOMPARE(shown, QStringList{"10.txt: tenth"});

    // One that fails or times out makes room as well, and the newest still ends in its error.
    ask(11, 13);
    QCOMPARE(asked.mid(3), QStringList{"11.txt"});
    diffs.takeFirst()(-1, {}, "no answer in time", false);
    QCOMPARE(asked.mid(3), (QStringList{"11.txt", "13.txt"}));
    diffs.takeLast()(-1, {}, "connection lost", false);
    QCOMPARE(shown.mid(1), QStringList{"13.txt: connection lost"});

    // Another folder: what waited is not asked for there.
    ask(14, 16);
    QCOMPARE(asked.mid(5), QStringList{"14.txt"});
    service.setWorkspacePath(root);
    while (!diffs.isEmpty())
        diffs.takeFirst()(0, "late", {}, true);
    QCOMPARE(asked.mid(5), QStringList{"14.txt"});
    QCOMPARE(shown.size(), 2);
    ask(17, 17);
    QCOMPARE(diffs.size(), 1);
    diffs.takeFirst()(0, "seventeenth", {}, true);
    QCOMPARE(shown.last(), QString("17.txt: seventeenth"));
}

// Discard Changes on a machine names the file and the revision that was shown; the local file at
// the same path is neither restored nor moved to this computer's Trash.
void GitParserTest::machineDiscardKeepsTheSamePathLocalFile() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    const QDir root(QFileInfo(directory.path()).canonicalFilePath());
    QVERIFY(runGit(git, root.path(), {"init", "-q"}));
    QVERIFY(writeGitFixture(root.filePath("notes.md"), "committed\n"));
    QVERIFY(runGit(git, root.path(), {"add", "notes.md"}));
    QVERIFY(commitGitFixture(git, root));
    QVERIFY(writeGitFixture(root.filePath("notes.md"), "local edit\n"));

    faifocode::GitService service;
    service.setRunner([&](const QStringList& args, const QString&,
                          faifocode::GitService::CommandCallback done) {
        const QByteArray rootLine = root.path().toUtf8() + '\n';
        if (args.contains("rev-parse"))
            done(0, args.contains("--absolute-git-dir") ? rootLine + "/machine/.git\n" : rootLine,
                 {}, true);
        else if (args.contains("status"))
            done(0,
                 nulSeparated({"# branch.head main", "1 .M N... 100644 100644 100644 a a notes.md",
                               "? new file.md", "? plain.md", "# faifocode.revision r-1 notes.md",
                               "# faifocode.revision r-2 new file.md"}),
                 {}, true);
        else
            done(0, {}, {}, true);
    });
    service.setWorkspacePath(root.path());
    QHash<QString, QString> revisions;
    for (const auto& file : service.snapshot().files)
        revisions.insert(file.path, file.revision);
    QCOMPARE(revisions.value("notes.md"), QString("r-1"));
    QCOMPARE(revisions.value("new file.md"), QString("r-2"));
    QCOMPARE(revisions.value("plain.md"), QString());

    QSignalSpy finished(&service, &faifocode::GitService::mutationFinished);
    // Without a machine that can discard, nothing falls back to this computer.
    service.discardFile(root.filePath("notes.md"), "r-1");
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.takeFirst().at(1).toBool());

    QStringList asked;
    QString refusal;
    service.setDiscarder(
        [&](const QString& repository, const QString& file, const QString& revision, auto done) {
            asked = {repository, file, revision};
            done(refusal);
        });
    service.discardFile(root.filePath("notes.md"));
    QVERIFY(asked.isEmpty());
    QVERIFY(!finished.takeFirst().at(1).toBool());
    service.discardFile(root.filePath("notes.md"), "r-1");
    QCOMPARE(asked, (QStringList{root.path(), "notes.md", "r-1"}));
    QVERIFY(finished.takeFirst().at(1).toBool());
    refusal = "The file changed.";
    service.discardFile(root.filePath("new file.md"), "r-2");
    QCOMPARE(finished.first().at(2).toString(), refusal);
    QVERIFY(!finished.first().at(1).toBool());

    QFile local(root.filePath("notes.md"));
    QVERIFY(local.open(QIODevice::ReadOnly));
    QCOMPARE(local.readAll(), QByteArray("local edit\n"));
}

void GitParserTest::machineDiscoveryCanRetryAfterBusy_data() {
    QTest::addColumn<bool>("scheduled");
    QTest::newRow("refresh-after-root-discovery-fails") << false;
    QTest::newRow("scheduled-refresh-after-metadata-discovery-fails") << true;
}

void GitParserTest::machineDiscoveryCanRetryAfterBusy() {
    QFETCH(bool, scheduled);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto root = directory.path();
    const QByteArray rootLine = root.toUtf8() + '\n';
    faifocode::GitService service;
    faifocode::GitService::CommandCallback busyReply;
    int discoveryCalls = 0;
    service.setRunner([&](const QStringList& args, const QString& working,
                          faifocode::GitService::CommandCallback done) {
        QCOMPARE(working, root);
        if (args.first() == "rev-parse") {
            if (++discoveryCalls == (scheduled ? 2 : 1)) {
                busyReply = std::move(done);
            } else {
                done(0, args.size() == 2 ? rootLine : rootLine + root.toUtf8() + "/.git\n", {},
                     true);
            }
        } else if (args.at(4) == "status") {
            done(0, nulSeparated({"# branch.head recovered"}), {}, true);
        } else if (args.at(4) == "worktree") {
            done(0, nulSeparated({"worktree " + root.toUtf8()}), {}, true);
        } else {
            QFAIL("Unexpected Git command on the machine runner.");
        }
    });
    QSignalSpy errors(&service, &faifocode::GitService::errorOccurred);
    service.setWorkspacePath(root);
    QVERIFY(busyReply);
    service.refresh();
    QCOMPARE(discoveryCalls, scheduled ? 2 : 1);
    busyReply(-1, {}, "Git is busy on this machine. Refresh and try again.", false);
    QCOMPARE(errors.size(), 1);
    QVERIFY(!service.snapshot().isRepository());
    if (scheduled)
        service.scheduleRefresh(0);
    else
        service.refresh();
    QTRY_COMPARE(service.snapshot().branch, QString("recovered"));
    QCOMPARE(service.worktrees().value(0).path, root);
}

namespace {
// A machine whose status command can fail: notes.md is changed, and staged once `git add` ran.
struct FailingStatusMachine {
    explicit FailingStatusMachine(const QString& root) : root_(root) {
        service.setRunner([this](const QStringList& args, const QString&,
                                 faifocode::GitService::CommandCallback done) {
            const QByteArray rootLine = root_.toUtf8() + '\n';
            if (args.first() == "rev-parse") {
                done(0, args.size() == 2 ? rootLine : rootLine + root_.toUtf8() + "/.git\n", {},
                     true);
            } else if (args.at(4) == "worktree") {
                done(0, nulSeparated({"worktree " + root_.toUtf8()}), {}, true);
            } else if (args.at(4) == "add") {
                staged = true;
                done(0, {}, {}, true);
            } else if (args.at(4) == "status") {
                ++statusCalls;
                if (silent) {
                    unanswered.append(std::move(done));
                    return;
                }
                if (failures > 0) {
                    --failures;
                    done(-1, {}, error, false);
                    return;
                }
                if (discarded) {
                    done(0, nulSeparated({"# branch.head work"}), {}, true);
                    return;
                }
                const QByteArray codes = staged ? "M." : ".M";
                done(0,
                     nulSeparated({"# branch.head work", "1 " + codes +
                                                             " N... 100644 100644 100644 " +
                                                             QByteArray(40, 'a') + ' ' +
                                                             QByteArray(40, 'b') + " notes.md"}),
                     {}, true);
            }
        });
        service.setWorkspacePath(root_);
    }

    [[nodiscard]] bool showsStaged() const {
        const auto& files = service.snapshot().files;
        return files.size() == 1 && files.first().hasStagedChange();
    }

    QString root_;
    bool staged{false};
    bool discarded{false};
    int failures{0};
    int statusCalls{0};
    // Status commands wait in `unanswered` for the test to answer them.
    bool silent{false};
    QList<faifocode::GitService::CommandCallback> unanswered;
    QByteArray error{"Git is busy on this machine. Refresh and try again."};
    faifocode::GitService service;
};
} // namespace

void GitParserTest::theListCatchesUpWhenTheStatusAfterAStageFails_data() {
    QTest::addColumn<QByteArray>("error");
    QTest::addColumn<int>("failures");
    QTest::addColumn<bool>("changeNotice");
    const QByteArray busy = "Git is busy on this machine. Refresh and try again.";
    const QByteArray late = "Git did not answer in time. The command may have run, or may "
                            "still run. Refresh before retrying.";
    // A change notice from the machine makes the window refresh once more.
    QTest::newRow("busy once") << busy << 1 << false;
    QTest::newRow("no answer once") << late << 1 << false;
    QTest::newRow("busy once, change announced") << busy << 1 << true;
    QTest::newRow("no answer once, change announced") << late << 1 << true;
    QTest::newRow("busy twice, change announced") << busy << 2 << true;
}

void GitParserTest::theListCatchesUpWhenTheStatusAfterAStageFails() {
    QFETCH(QByteArray, error);
    QFETCH(int, failures);
    QFETCH(bool, changeNotice);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    QCOMPARE(machine.service.snapshot().files.size(), 1);
    QVERIFY(!machine.showsStaged());

    QSignalSpy mutations(&machine.service, &faifocode::GitService::mutationFinished);
    machine.error = error;
    machine.failures = failures;
    machine.service.stageFile(directory.filePath("notes.md"));
    if (changeNotice)
        machine.service.scheduleRefresh();
    QCOMPARE(mutations.size(), 1);
    QVERIFY(mutations.first().at(1).toBool());
    QVERIFY(!machine.showsStaged());

    QTRY_VERIFY_WITH_TIMEOUT(machine.showsStaged(), 5000);
    // One status per failure and the one that worked: nothing goes on refreshing.
    const int calls = machine.statusCalls;
    QCOMPARE(calls, 1 + failures + 1);
    QTest::qWait(1500);
    QCOMPARE(machine.statusCalls, calls);
}

void GitParserTest::theListCatchesUpWhenTheStatusAfterAMachineDiscardFails_data() {
    QTest::addColumn<QString>("answer");
    QTest::newRow("discarded") << QString();
    // The machine can have discarded the file all the same.
    QTest::newRow("no answer in time")
        << "Git did not answer in time. The command may have run, or may "
           "still run. Refresh before retrying.";
}

void GitParserTest::theListCatchesUpWhenTheStatusAfterAMachineDiscardFails() {
    QFETCH(QString, answer);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    QCOMPARE(machine.service.snapshot().files.size(), 1);
    machine.service.setDiscarder([&](const QString&, const QString&, const QString&, auto done) {
        machine.discarded = true;
        done(answer);
    });
    QSignalSpy mutations(&machine.service, &faifocode::GitService::mutationFinished);
    machine.failures = 1;
    machine.service.discardFile(directory.filePath("notes.md"), "r-1");
    QCOMPARE(mutations.size(), 1);
    QCOMPARE(mutations.first().at(1).toBool(), answer.isEmpty());
    QCOMPARE(machine.service.snapshot().files.size(), 1);

    QTRY_VERIFY_WITH_TIMEOUT(machine.service.snapshot().files.isEmpty(), 5000);
    QCOMPARE(machine.statusCalls, 3);
}

void GitParserTest::theStatusAfterAStageIsNotRetriedForever_data() {
    QTest::addColumn<bool>("leaves");
    QTest::newRow("until a refresh works") << false;
    QTest::newRow("until the checkout is left") << true;
}

void GitParserTest::theStatusAfterAStageIsNotRetriedForever() {
    QFETCH(bool, leaves);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    QSignalSpy outdated(&machine.service, &faifocode::GitService::statusOutdatedChanged);
    const int before = machine.statusCalls;
    machine.failures = 1000;
    machine.service.stageFile(directory.filePath("notes.md"));
    QVERIFY(!machine.service.statusOutdated());

    // The refresh after the change and three more tries, then the list says it may be old.
    QTRY_COMPARE_WITH_TIMEOUT(outdated.size(), 1, 12'000);
    QVERIFY(machine.service.statusOutdated());
    QCOMPARE(machine.statusCalls - before, 4);
    QTest::qWait(1500);
    QCOMPARE(machine.statusCalls - before, 4);

    if (leaves) {
        machine.service.setWorkspacePath({});
        QVERIFY(!machine.service.statusOutdated());
        QCOMPARE(outdated.size(), 2);
        return;
    }
    // A refresh that fails later is a single try, and one that works clears the notice.
    machine.service.refresh();
    QCOMPARE(machine.statusCalls - before, 5);
    QTest::qWait(1500);
    QCOMPARE(machine.statusCalls - before, 5);
    QCOMPARE(outdated.size(), 1);
    machine.failures = 0;
    machine.service.refresh();
    QVERIFY(machine.showsStaged());
    QVERIFY(!machine.service.statusOutdated());
    QCOMPARE(outdated.size(), 2);
}

void GitParserTest::changeNoticesDoNotUseUpTheTriesAfterAStage_data() {
    QTest::addColumn<bool>("recovers");
    QTest::addColumn<int>("noticeEveryMs");
    QTest::addColumn<int>("refreshDelayMs");
    QTest::newRow("status keeps failing") << false << 200 << 0;
    QTest::newRow("status works once the notices stopped") << true << 200 << 0;
    // Each notice puts the refresh off again, so the only refreshes are the tries.
    QTest::newRow("notices closer than their refresh") << false << 100 << 400;
}

void GitParserTest::changeNoticesDoNotUseUpTheTriesAfterAStage() {
    QFETCH(bool, recovers);
    QFETCH(int, noticeEveryMs);
    QFETCH(int, refreshDelayMs);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    QSignalSpy outdated(&machine.service, &faifocode::GitService::statusOutdatedChanged);
    QTimer notices;
    connect(&notices, &QTimer::timeout, &machine.service,
            [&machine, refreshDelayMs] { machine.service.scheduleRefresh(refreshDelayMs); });
    machine.failures = 1000;
    QElapsedTimer sinceStage;
    sinceStage.start();
    machine.service.stageFile(directory.filePath("notes.md"));
    notices.start(noticeEveryMs);

    if (recovers) {
        QTest::qWait(1500);
        notices.stop();
        machine.failures = 0;
        QTRY_VERIFY_WITH_TIMEOUT(machine.showsStaged(), 5000);
        QVERIFY(outdated.isEmpty());
        return;
    }
    // The last try is due 1 + 2 + 4 seconds after the first failure, whatever came in between.
    QTRY_COMPARE_WITH_TIMEOUT(outdated.size(), 1, 12'000);
    // Coarse timers may fire 5% early.
    QVERIFY2(sinceStage.elapsed() >= 6600, qPrintable(QString::number(sinceStage.elapsed())));
    notices.stop();
    QTest::qWait(600);
    const int calls = machine.statusCalls;
    QTest::qWait(1500);
    QCOMPARE(machine.statusCalls, calls);
}

void GitParserTest::noTryStartsOnceTheTimeAfterAStageIsUp() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    machine.service.setChangeStatusBudget(2500);
    QSignalSpy outdated(&machine.service, &faifocode::GitService::statusOutdatedChanged);
    const int before = machine.statusCalls;
    machine.failures = 1000;
    machine.service.stageFile(directory.filePath("notes.md"));
    // The try after 1 second fails, and the next would be due 3 seconds after the stage.
    QTRY_COMPARE_WITH_TIMEOUT(outdated.size(), 1, 2500);
    QCOMPARE(machine.statusCalls - before, 2);
    QTest::qWait(3000);
    QCOMPARE(machine.statusCalls - before, 2);
    QVERIFY(machine.service.statusOutdated());
}

void GitParserTest::theListSaysItIsOldWhenNoStatusAnswers() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    machine.service.setChangeStatusBudget(1000);
    machine.silent = true;
    machine.service.stageFile(directory.filePath("notes.md"));
    QVERIFY(!machine.service.statusOutdated());
    // Change notices do not start another status beside the one that has not answered.
    QTimer notices;
    connect(&notices, &QTimer::timeout, &machine.service,
            [&machine] { machine.service.scheduleRefresh(0); });
    notices.start(200);
    QTRY_VERIFY_WITH_TIMEOUT(machine.service.statusOutdated(), 3000);
    notices.stop();
    QCOMPARE(machine.unanswered.size(), 1);
    // The client gives up on it in the end, and the refresh the notices asked for follows.
    machine.silent = false;
    machine.unanswered.takeFirst()(-1, {}, machine.error, false);
    QTRY_VERIFY(machine.showsStaged());
    QVERIFY(!machine.service.statusOutdated());
}

void GitParserTest::aStageDuringAWaitingStatusIsShown_data() {
    QTest::addColumn<bool>("answered");
    QTest::addColumn<int>("failures");
    QTest::newRow("the waiting status answers") << true << 0;
    QTest::newRow("the waiting status fails") << false << 0;
    QTest::newRow("the waiting status and the next one fail") << false << 1;
}

// A machine runs one refresh at a time, so the status after a stage may have to wait for one
// that was sent before it. That one's answer or failure says nothing about the stage.
void GitParserTest::aStageDuringAWaitingStatusIsShown() {
    QFETCH(bool, answered);
    QFETCH(int, failures);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    QSignalSpy outdated(&machine.service, &faifocode::GitService::statusOutdatedChanged);
    const int before = machine.statusCalls;
    machine.silent = true;
    machine.service.refresh();
    QCOMPARE(machine.unanswered.size(), 1);
    machine.service.stageFile(directory.filePath("notes.md"));
    for (int notice = 0; notice < 3; ++notice)
        machine.service.scheduleRefresh(0);
    QTest::qWait(50);
    QCOMPARE(machine.statusCalls - before, 1);

    machine.silent = false;
    machine.failures = failures;
    if (answered)
        machine.unanswered.takeFirst()(0, nulSeparated({"# branch.head work"}), {}, true);
    else
        machine.unanswered.takeFirst()(-1, {}, machine.error, false);
    QVERIFY(!machine.showsStaged());
    QTRY_VERIFY_WITH_TIMEOUT(machine.showsStaged(), 5000);
    const int calls = machine.statusCalls - before;
    QCOMPARE(calls, 2 + failures);
    QTest::qWait(1500);
    QCOMPARE(machine.statusCalls - before, calls);
    QVERIFY(outdated.isEmpty());
}

void GitParserTest::aFailedRefreshWithoutAChangeIsNotRetried() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FailingStatusMachine machine(directory.path());
    QSignalSpy outdated(&machine.service, &faifocode::GitService::statusOutdatedChanged);
    const int before = machine.statusCalls;
    machine.failures = 1;
    machine.service.refresh();
    QTest::qWait(1500);
    QCOMPARE(machine.statusCalls - before, 1);
    QVERIFY(outdated.isEmpty());
}

void GitParserTest::readsTheStagedCopyForChangeMarkers() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(QFileInfo(temp.path()).canonicalFilePath());
    QVERIFY(runGit(git, root.path(), {"init", "-q"}));
    QVERIFY(writeGitFixture(root.filePath(".gitignore"), "ignored.txt\n"));
    QVERIFY(writeGitFixture(root.filePath("tracked.txt"), "committed\n"));
    QVERIFY(runGit(git, root.path(), {"add", ".gitignore", "tracked.txt"}));
    QVERIFY(commitGitFixture(git, root));
    // The staged copy, not the commit, is the base: what is left to stage shows.
    QVERIFY(writeGitFixture(root.filePath("tracked.txt"), "staged\n"));
    QVERIFY(runGit(git, root.path(), {"add", "tracked.txt"}));
    QVERIFY(writeGitFixture(root.filePath("tracked.txt"), "edited\n"));
    QVERIFY(writeGitFixture(root.filePath("new.txt"), "new\n"));
    QVERIFY(writeGitFixture(root.filePath("ignored.txt"), "ignored\n"));

    faifocode::GitService service;
    QSignalSpy ready(&service, &faifocode::GitService::baseContentReady);
    service.setWorkspacePath(root.path());
    QTRY_COMPARE_WITH_TIMEOUT(service.snapshot().files.size(), 2, 5000);

    const auto request = [&](const QString& name) {
        ready.clear();
        service.requestBaseContent(root.filePath(name));
        if (ready.isEmpty() && !ready.wait(5000))
            return QList<QVariant>{};
        return ready.takeFirst();
    };
    auto reply = request(QStringLiteral("tracked.txt"));
    QCOMPARE(reply.value(1).toBool(), true);
    QCOMPARE(reply.value(2).toByteArray(), QByteArray("staged\n"));
    reply = request(QStringLiteral("new.txt"));
    QCOMPARE(reply.value(1).toBool(), true);
    QCOMPARE(reply.value(2).toByteArray(), QByteArray());
    reply = request(QStringLiteral("ignored.txt"));
    QCOMPARE(reply.value(1).toBool(), false);
    reply = request(QStringLiteral("../outside.txt"));
    QCOMPARE(reply.value(1).toBool(), false);
}

void GitParserTest::stagesEditedRenameWithoutStagingRecreatedSource() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(QFileInfo(temp.path()).canonicalFilePath());
    const QString oldName = QString::fromUtf8("cũ file.txt");
    const QString newName = QString::fromUtf8("mới file.txt");
    const QString oldPath = root.filePath(oldName);
    const QString newPath = root.filePath(newName);
    QVERIFY(runGit(git, root.path(), {"init", "-q"}));
    QVERIFY(runGit(git, root.path(), {"config", "core.precomposeUnicode", "true"}));
    QVERIFY(writeGitFixture(oldPath, "one\ntwo\nthree\nfour\nfive\n"));
    QVERIFY(runGit(git, root.path(), {"add", "--", oldName}));
    QVERIFY(commitGitFixture(git, root));
    QVERIFY(runGit(git, root.path(), {"mv", "--", oldName, newName}));
    QVERIFY(writeGitFixture(newPath, "one\ntwo\nthree\nfour\nfive\nnew line\n"));

    faifocode::GitService service;
    QSignalSpy diff(&service, &faifocode::GitService::diffReady);
    QSignalSpy mutations(&service, &faifocode::GitService::mutationFinished);
    service.setWorkspacePath(root.path());
    QTRY_COMPARE(service.snapshot().files.size(), 1);
    QCOMPARE(service.snapshot().files.first().originalPath, oldName);
    QCOMPARE(service.snapshot().files.first().path, newName);
    service.requestDiff(newPath, faifocode::GitDiffMode::Staged);
    QTRY_COMPARE(diff.size(), 1);
    QVERIFY(diff.first().at(2).toString().contains("similarity index 100%"));
    QVERIFY(diff.first().at(3).toString().isEmpty());

    service.stageFile(newPath);
    QTRY_COMPARE(mutations.size(), 1);
    auto result = mutations.takeFirst();
    QVERIFY2(result.at(1).toBool(), qPrintable(result.at(2).toString()));
    QTRY_VERIFY(!service.snapshot().files.first().hasUnstagedChange());
    QVERIFY(writeGitFixture(newPath, "one\ntwo\nthree\nfour\nfive\nnew line\nnext edit\n"));
    QVERIFY(writeGitFixture(oldPath, "untracked replacement\n"));
    service.refresh();
    QTRY_COMPARE(service.snapshot().files.size(), 2);
    service.stageFile(newPath);
    QTRY_COMPARE(mutations.size(), 1);
    result = mutations.takeFirst();
    QVERIFY2(result.at(1).toBool(), qPrintable(result.at(2).toString()));
    QTRY_VERIFY(service.snapshot().files.last().untracked);
    QCOMPARE(service.snapshot().files.last().path, oldName);
    QTRY_VERIFY(!service.snapshot().files.first().hasUnstagedChange());

    service.unstageFile(newPath);
    QTRY_COMPARE(mutations.size(), 1);
    result = mutations.takeFirst();
    QVERIFY2(result.at(1).toBool(), qPrintable(result.at(2).toString()));
    QTRY_VERIFY(!service.snapshot().files.first().hasStagedChange());
    QFile oldFile(oldPath);
    QVERIFY(oldFile.open(QIODevice::ReadOnly));
    QCOMPARE(oldFile.readAll(), QByteArray("untracked replacement\n"));
}

void GitParserTest::separatesStagedDeletionFromUntrackedReplacement() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString name = QStringLiteral("replacement file.txt");
    const QString path = root.filePath(name);
    QVERIFY(runGit(git, root.path(), {"init", "-q"}));
    QVERIFY(writeGitFixture(path, "original\n"));
    QVERIFY(runGit(git, root.path(), {"add", "--", name}));
    QVERIFY(commitGitFixture(git, root));
    QVERIFY(runGit(git, root.path(), {"rm", "--", name}));
    QVERIFY(writeGitFixture(path, "replacement\n"));

    faifocode::GitService service;
    QSignalSpy diff(&service, &faifocode::GitService::diffReady);
    service.setWorkspacePath(root.path());
    QTRY_COMPARE(service.snapshot().files.size(), 2);
    service.requestDiff(path, faifocode::GitDiffMode::Staged);
    QTRY_COMPARE(diff.size(), 1);
    auto result = diff.takeFirst();
    QVERIFY(result.at(3).toString().isEmpty());
    QVERIFY(result.at(2).toString().contains("-original"));
    QVERIFY(!result.at(2).toString().contains("+replacement"));

    service.requestDiff(path, faifocode::GitDiffMode::Unstaged);
    QTRY_COMPARE(diff.size(), 1);
    result = diff.takeFirst();
    QVERIFY(result.at(3).toString().isEmpty());
    QVERIFY(result.at(2).toString().contains("+replacement"));
    QVERIFY(!result.at(2).toString().contains("-original"));
}

void GitParserTest::fencesMutationsToTheSelectedRepository() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString selected = root.filePath("selected");
    const QString neighbor = root.filePath("neighbor");
    QVERIFY(QDir().mkpath(selected));
    QVERIFY(QDir().mkpath(neighbor));
    for (const auto& repo : {selected, neighbor}) {
        QVERIFY(runGit(git, repo, {"init", "-q"}));
        QVERIFY(writeGitFixture(QDir(repo).filePath("selected.txt"), "content\n"));
    }
    faifocode::GitService service;
    QSignalSpy mutations(&service, &faifocode::GitService::mutationFinished);
    service.setWorkspacePath(selected);
    QTRY_COMPARE(service.snapshot().files.size(), 1);

    const QByteArray gitDir = qgetenv("GIT_DIR");
    const QByteArray gitWorkTree = qgetenv("GIT_WORK_TREE");
    const auto restoreEnvironment = qScopeGuard([&] {
        if (gitDir.isNull())
            qunsetenv("GIT_DIR");
        else
            qputenv("GIT_DIR", gitDir);
        if (gitWorkTree.isNull())
            qunsetenv("GIT_WORK_TREE");
        else
            qputenv("GIT_WORK_TREE", gitWorkTree);
    });
    qputenv("GIT_DIR", QFile::encodeName(QDir(neighbor).filePath(".git")));
    qputenv("GIT_WORK_TREE", QFile::encodeName(neighbor));
    service.stageFile(QDir(selected).filePath("selected.txt"));
    QTRY_COMPARE(mutations.size(), 1);
    auto result = mutations.takeFirst();
    QVERIFY2(result.at(1).toBool(), qPrintable(result.at(2).toString()));
    QVERIFY(!QFile::exists(QDir(neighbor).filePath(".git/index")));
    QTRY_VERIFY(service.snapshot().files.first().hasStagedChange());

    // A reentrant workspace switch must not retarget a mutation already accepted.
    connect(&service, &faifocode::GitService::mutationRunningChanged, &service, [&](bool running) {
        if (running)
            service.setWorkspacePath(neighbor);
    });
    service.unstageFile(QDir(selected).filePath("selected.txt"));
    QTRY_COMPARE(service.snapshot().repositoryRoot, QFileInfo(neighbor).canonicalFilePath());
    QTRY_VERIFY(!service.mutationRunning());
    QCOMPARE(mutations.size(), 0);
    QVERIFY(service.snapshot().files.first().untracked);
}

void GitParserTest::rejectsMutationWhenNestedRepositoryDisappears() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QDir parent(temp.path());
    const QDir child(parent.filePath("child"));
    QVERIFY(parent.mkdir("child"));
    QVERIFY(runGit(git, parent.path(), {"init", "-q"}));
    QVERIFY(runGit(git, child.path(), {"init", "-q"}));
    const QString file = child.filePath("changed.txt");
    QVERIFY(writeGitFixture(file, "nested worktree change\n"));
    faifocode::GitService service;
    QSignalSpy mutations(&service, &faifocode::GitService::mutationFinished);
    service.setWorkspacePath(child.path());
    QTRY_COMPARE(service.snapshot().files.size(), 1);
    QVERIFY(parent.rename("child/.git", "moved-git"));

    service.stageFile(file);
    QTRY_COMPARE(mutations.size(), 1);
    QVERIFY(!mutations.first().at(1).toBool());
    QVERIFY(!mutations.first().at(2).toString().isEmpty());
    QVERIFY(!QFile::exists(parent.filePath(".git/index")));
}

void GitParserTest::rejectsConfiguredWorktreeOutsideWorkspace() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir selected;
    QTemporaryDir other;
    QVERIFY(selected.isValid() && other.isValid());
    QVERIFY(runGit(git, selected.path(), {"init", "-q"}));
    QVERIFY(runGit(git, other.path(), {"init", "-q"}));
    QVERIFY(runGit(git, selected.path(), {"config", "core.worktree", other.path()}));
    faifocode::GitService service;
    QSignalSpy errors(&service, &faifocode::GitService::errorOccurred);
    service.setWorkspacePath(selected.path());
    QTRY_COMPARE(errors.size(), 1);
    QVERIFY(!service.snapshot().isRepository());
    QVERIFY(service.worktrees().isEmpty());
}

void GitParserTest::clearsPreviousWorktreesBeforeDiscoveringNewRoot() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir first;
    QTemporaryDir second;
    QVERIFY(first.isValid() && second.isValid());
    QVERIFY(runGit(git, first.path(), {"init", "-q"}));
    QVERIFY(runGit(git, second.path(), {"init", "-q"}));
    faifocode::GitService service;
    service.setWorkspacePath(first.path());
    QTRY_COMPARE(service.worktrees().size(), 1);
    QSignalSpy changed(&service, &faifocode::GitService::worktreesChanged);
    service.setWorkspacePath(second.path());
    QCOMPARE(changed.size(), 1);
    QVERIFY(changed.first().first().value<QVector<faifocode::GitWorktree>>().isEmpty());
    QTRY_COMPARE(service.worktrees().size(), 1);
    QCOMPARE(service.worktrees().first().path, QFileInfo(second.path()).canonicalFilePath());
}

void GitParserTest::reportsGitDiscoveryFailure() {
    faifocode::GitService service;
    if (!service.isAvailable())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString absent = temp.filePath("missing");
    QSignalSpy errors(&service, &faifocode::GitService::errorOccurred);
    service.setWorkspacePath(absent);
    QTRY_COMPARE(errors.size(), 1);
    QVERIFY(!errors.first().first().toString().isEmpty());
    QVERIFY(!service.snapshot().isRepository());
}

void GitParserTest::diffsAMovedSubmoduleAsAGitlink() {
    const QString git = QStandardPaths::findExecutable("git");
    if (git.isEmpty())
        QSKIP("Git is not installed.");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir checkout(temp.filePath("checkout"));
    const QDir source(temp.filePath("module source"));
    QVERIFY(QDir().mkpath(checkout.path()));
    QVERIFY(QDir().mkpath(source.path()));
    QVERIFY(runGit(git, checkout.path(), {"init", "-q"}));
    QVERIFY(runGit(git, source.path(), {"init", "-q"}));
    QVERIFY(writeGitFixture(source.filePath("tracked.txt"), "original\n"));
    QVERIFY(runGit(git, source.path(), {"add", "--", "tracked.txt"}));
    QVERIFY(commitGitFixture(git, source));
    const QString module = QStringLiteral("module with space");
    QVERIFY(runGit(
        git, checkout.path(),
        {"-c", "protocol.file.allow=always", "submodule", "add", "--", source.path(), module}));
    QVERIFY(commitGitFixture(git, checkout));
    QVERIFY(runGit(git, checkout.path(), {"config", "diff.submodule", "diff"}));
    // Uncommitted work inside a submodule is not looked at; another commit there is a change.
    QVERIFY(writeGitFixture(checkout.filePath(module + "/tracked.txt"), "edited\n"));
    QVERIFY(runGit(git, checkout.filePath(module), {"add", "--", "tracked.txt"}));
    QVERIFY(commitGitFixture(git, QDir(checkout.filePath(module))));
    QVERIFY(writeGitFixture(checkout.filePath(module + "/tracked.txt"), "again\n"));

    faifocode::GitService service;
    QSignalSpy diff(&service, &faifocode::GitService::diffReady);
    service.setWorkspacePath(checkout.path());
    QTRY_COMPARE(service.snapshot().files.size(), 1);
    const auto status = service.snapshot().files.first();
    QCOMPARE(status.path, module);
    QVERIFY(status.hasUnstagedChange());
    QVERIFY(!status.hasStagedChange());
    service.requestDiff(checkout.filePath(module), faifocode::GitDiffMode::Unstaged);
    QTRY_COMPARE(diff.size(), 1);
    QVERIFY(diff.first().at(3).toString().isEmpty());
    QVERIFY(diff.first().at(2).toString().contains("Subproject commit"));
    QVERIFY(!diff.first().at(2).toString().contains("-dirty"));
}

void GitParserTest::previewReadsOnlyTheLatestRegularWorkingFile() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath("latest.md");
    QVERIFY(writeGitFixture(path, "# New working file\n"));
    faifocode::GitRevisionContent revision;
    QSignalSpy results(&revision, &faifocode::GitRevisionContent::ready);
    QSemaphore started;
    QSemaphore release;
    auto* pool = QThreadPool::globalInstance();
    const int originalThreadCount = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    pool->start([&] {
        started.release();
        release.acquire();
    });
    const auto restorePool = qScopeGuard([&] {
        release.release();
        pool->setMaxThreadCount(originalThreadCount);
        pool->waitForDone();
    });
    QVERIFY(started.tryAcquire(1, 5000));
    revision.load(temp.filePath("deleted.md"), faifocode::GitDiffMode::Unstaged);
    revision.load(path, faifocode::GitDiffMode::Unstaged);
    QCoreApplication::processEvents();
    QVERIFY(results.isEmpty()); // The UI can process events while the read is still queued.
    release.release();
    QTRY_COMPARE(results.size(), 1);
    auto result = results.takeFirst();
    QCOMPARE(result.at(0).toString(), QStringLiteral("# New working file\n"));
    QVERIFY(result.at(1).toString().isEmpty());

    revision.load(temp.path(), faifocode::GitDiffMode::Combined);
    QTRY_COMPARE(results.size(), 1);
    result = results.takeFirst();
    QVERIFY(result.at(0).toString().isEmpty());
    QVERIFY(!result.at(1).toString().isEmpty());
}

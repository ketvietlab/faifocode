#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerTrash.h"
#include "workspace/OwnerWorkspaceGit.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUrl>
#include <QUuid>
#include <QtTest>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>

using namespace faifocode::daemon;

namespace {

QJsonObject request(const QString& type, const QJsonObject& payload) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"payload", payload}};
}

QByteArray contents(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray gitOutput(const QString& root, const QStringList& arguments) {
    QProcess process;
    process.start("git", QStringList{"-C", root} + arguments);
    if (!process.waitForFinished(20'000) || process.exitCode() != 0)
        return "failed: " + process.readAllStandardError();
    return process.readAllStandardOutput().trimmed();
}

bool git(const QString& root, const QStringList& arguments) {
    return QProcess::execute("git", QStringList{"-C", root} + arguments) == 0;
}

bool createRepository(const QString& root) {
    return QDir().mkpath(root) && git(root, {"init", "-q", "-b", "main"}) &&
           git(root, {"config", "user.name", "Test Author"}) &&
           git(root, {"config", "user.email", "test@example.invalid"}) &&
           git(root, {"config", "commit.gpgsign", "false"}) &&
           writeFile(root + "/tracked.txt", "committed\n") && git(root, {"add", "tracked.txt"}) &&
           git(root, {"commit", "-qm", "Initial state"});
}

// What a machine window is shown: the revision of each entry, from the daemon's status reply.
QHash<QString, QString> shownRevisions(const QString& root) {
    const auto reply = runOwnerWorkspaceGit(
        {root},
        {{"path", root},
         {"arguments", QJsonArray{"--git-dir", root + "/.git", "--work-tree", root, "status",
                                  "--porcelain=v2", "-z", "--branch", "--untracked-files=all"}}});
    QHash<QString, QString> revisions;
    const auto output = QByteArray::fromBase64(reply.value("stdout_base64").toString().toLatin1());
    for (const auto& record : output.split('\0')) {
        if (!record.startsWith("# faifocode.revision "))
            continue;
        const auto value = record.mid(21);
        const auto space = value.indexOf(' ');
        revisions.insert(QString::fromUtf8(value.mid(space + 1)),
                         QString::fromLatin1(value.first(space)));
    }
    return revisions;
}

QJsonObject discard(const QString& root, const QString& file, const QString& revision) {
    return discardOwnerWorkspaceChange({root},
                                       {{"path", root}, {"file", file}, {"revision", revision}});
}

QString code(const QJsonObject& reply) { return reply.value("error_code").toString(); }

QJsonObject ask(SessionHost& host, const QJsonObject& command) {
    std::optional<QJsonObject> reply;
    host.handleCommandDeferred(command, "admin",
                               [&reply](const QJsonObject& value) { reply = value; });
    [&reply] { QTRY_VERIFY_WITH_TIMEOUT(reply.has_value(), 30'000); }();
    return reply.value_or(QJsonObject{});
}

} // namespace

// ADR 0144: Discard Changes, branches and new worktrees for the window of a machine's owner.
class OwnerGitActionsTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        base_ = QFileInfo(directory_->path()).canonicalFilePath();
        root_ = base_ + "/repo";
        QVERIFY(createRepository(root_));
    }

    void discardReturnsATrackedFileToItsStagedText() {
        QVERIFY(writeFile(root_ + "/tracked.txt", "staged\n"));
        QVERIFY(git(root_, {"add", "tracked.txt"}));
        QVERIFY(writeFile(root_ + "/tracked.txt", "edited\n"));
        const auto shown = shownRevisions(root_).value("tracked.txt");
        QVERIFY(!shown.isEmpty());
        const auto reply = discard(root_, "tracked.txt", shown);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(reply.value("error_message").toString()));
        QVERIFY(reply.value("changed").toBool());
        QVERIFY(!reply.value("trashed").toBool());
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("staged\n"));
        QCOMPARE(gitOutput(root_, {"diff", "--cached", "--name-only"}), QByteArray("tracked.txt"));

        QVERIFY(QFile::remove(root_ + "/tracked.txt"));
        const auto deleted = shownRevisions(root_).value("tracked.txt");
        QVERIFY2(deleted.endsWith("-absent"), qPrintable(deleted));
        QVERIFY(discard(root_, "tracked.txt", deleted).value("ok").toBool());
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("staged\n"));
    }

    void discardRefusesAFileThatChangedAfterItWasShown() {
        QVERIFY(writeFile(root_ + "/tracked.txt", "edited\n"));
        QVERIFY(writeFile(root_ + "/new.txt", "new\n"));
        const auto shown = shownRevisions(root_);
        // The same length, so only the revision can tell the two apart.
        QTest::qWait(20);
        QVERIFY(writeFile(root_ + "/tracked.txt", "EDITED\n"));
        QVERIFY(writeFile(root_ + "/new.txt", "NEW\n"));
        QCOMPARE(code(discard(root_, "tracked.txt", shown.value("tracked.txt"))),
                 QString("conflict"));
        QCOMPARE(code(discard(root_, "new.txt", shown.value("new.txt"))), QString("conflict"));
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("EDITED\n"));
        QCOMPARE(contents(root_ + "/new.txt"), QByteArray("NEW\n"));

        QVERIFY(QFile::remove(root_ + "/tracked.txt"));
        QCOMPARE(code(discard(root_, "tracked.txt", shown.value("tracked.txt"))),
                 QString("conflict"));
        QVERIFY(!QFile::exists(root_ + "/tracked.txt"));

        // Nothing left to discard is a change since it was shown as well.
        QVERIFY(git(root_, {"restore", "tracked.txt"}));
        QCOMPARE(code(discard(root_, "tracked.txt", shown.value("tracked.txt"))),
                 QString("conflict"));
        QCOMPARE(code(discard(root_, "tracked.txt", {})), QString("revision_required"));
    }

    // The file is not touched, but Discard would now overwrite it instead of moving it to the
    // Trash, or bring back another text than the one shown.
    void discardRefusesAFileWhoseStagedStateChangedAfterItWasShown() {
        QVERIFY(git(root_, {"rm", "-q", "--cached", "tracked.txt"}));
        QVERIFY(writeFile(root_ + "/tracked.txt", "only copy\n"));
        const auto untracked = shownRevisions(root_).value("tracked.txt");
        QVERIFY(!untracked.isEmpty());
        QVERIFY(git(root_, {"reset", "-q", "--", "tracked.txt"}));
        QCOMPARE(code(discard(root_, "tracked.txt", untracked)), QString("conflict"));
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("only copy\n"));

        // Another text is staged while the file stays as it is.
        const auto shown = shownRevisions(root_).value("tracked.txt");
        QVERIFY(writeFile(base_ + "/other.txt", "other\n"));
        const auto object = gitOutput(root_, {"hash-object", "-w", base_ + "/other.txt"});
        QVERIFY(git(root_, {"update-index", "--cacheinfo",
                            "100644," + QString::fromLatin1(object) + ",tracked.txt"}));
        QCOMPARE(code(discard(root_, "tracked.txt", shown)), QString("conflict"));
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("only copy\n"));

        // Shown again, it is accepted.
        const auto reply =
            discard(root_, "tracked.txt", shownRevisions(root_).value("tracked.txt"));
        QVERIFY2(reply.value("ok").toBool(), qPrintable(reply.value("error_message").toString()));
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("other\n"));
    }

    void discardStaysInsideTheCheckout() {
        const auto outside = base_ + "/outside.txt";
        QVERIFY(writeFile(outside, "outside\n"));
        QVERIFY(writeFile(root_ + "/tracked.txt", "edited\n"));
        const auto revision = shownRevisions(root_).value("tracked.txt");
        for (const QString& file :
             {QString(), QString("../outside.txt"), outside, QString("sub/../../outside.txt"),
              QString("./tracked.txt"), QString(".git/config"), QString("sub/.git/config"),
              QString("tracked.txt/"), QString(":(top)tracked.txt"), QString(":/"),
              QString("tracked.txt") + QChar(0) + "x"})
            QVERIFY2(code(discard(root_, file, revision)) == "invalid_path", qPrintable(file));
        // An option or a glob is only ever a file name.
        for (const QString& file :
             {QString("--staged"), QString("--source=HEAD~1"), QString("--pathspec-from-file=x"),
              QString("*.txt"), QString("tracked.tx?")})
            QVERIFY2(code(discard(root_, file, revision)) == "conflict", qPrintable(file));
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("edited\n"));
        QCOMPARE(contents(outside), QByteArray("outside\n"));

        const auto unregistered = base_ + "/other";
        QVERIFY(createRepository(unregistered));
        QCOMPARE(code(discardOwnerWorkspaceChange(
                     {root_},
                     {{"path", unregistered}, {"file", "tracked.txt"}, {"revision", "absent"}})),
                 QString("invalid_worktree"));
#ifndef Q_OS_WIN
        // A folder replaced by a link leads out of the checkout.
        QVERIFY(QDir().mkpath(base_ + "/elsewhere"));
        QVERIFY(writeFile(base_ + "/elsewhere/file.txt", "elsewhere\n"));
        QVERIFY(QFile::link(base_ + "/elsewhere", root_ + "/linked"));
        QCOMPARE(code(discard(root_, "linked/file.txt", revision)), QString("invalid_path"));
        QCOMPARE(contents(base_ + "/elsewhere/file.txt"), QByteArray("elsewhere\n"));
#endif
    }

    void discardTreatsOptionLikeNamesAsFiles() {
        for (const QString& name : {QString("--staged"), QString("-x y.txt"), QString("[a].txt")}) {
            QVERIFY(writeFile(root_ + '/' + name, "committed\n"));
            QVERIFY(git(root_, {"add", "--", ":(literal)" + name}));
        }
        QVERIFY(writeFile(root_ + "/a.txt", "committed\n"));
        QVERIFY(git(root_, {"add", "a.txt"}));
        QVERIFY(git(root_, {"commit", "-qm", "Names"}));
        QVERIFY(writeFile(root_ + "/a.txt", "kept\n"));
        for (const QString& name : {QString("--staged"), QString("-x y.txt"), QString("[a].txt")}) {
            QVERIFY(writeFile(root_ + '/' + name, "edited\n"));
            const auto reply = discard(root_, name, shownRevisions(root_).value(name));
            QVERIFY2(reply.value("ok").toBool(), qPrintable(name + ": " + code(reply)));
            QCOMPARE(contents(root_ + '/' + name), QByteArray("committed\n"));
        }
        QCOMPARE(contents(root_ + "/a.txt"), QByteArray("kept\n"));
    }

    void discardLeavesFilteredAndUnmergedFilesToATerminal() {
        QVERIFY(git(root_, {"config", "filter.test.smudge", "touch filter-ran"}));
        QVERIFY(writeFile(root_ + "/.gitattributes", "*.bin filter=lfs\n*.dat filter=test\n"));
        QVERIFY(writeFile(root_ + "/one.bin", "pointer\n"));
        QVERIFY(writeFile(root_ + "/two.dat", "stored\n"));
        QVERIFY(git(root_, {"-c", "filter.lfs.clean=cat", "-c", "filter.lfs.process=", "-c",
                            "filter.lfs.required=false", "add", "."}));
        QVERIFY(git(root_, {"commit", "-qm", "Filtered"}));
        QVERIFY(QFile::remove(root_ + "/filter-ran") || true);
        QVERIFY(writeFile(root_ + "/one.bin", "edited one\n"));
        QVERIFY(writeFile(root_ + "/two.dat", "edited two\n"));
        const auto shown = shownRevisions(root_);
        QCOMPARE(code(discard(root_, "one.bin", shown.value("one.bin"))),
                 QString("filter_required"));
        QCOMPARE(code(discard(root_, "two.dat", shown.value("two.dat"))),
                 QString("filter_required"));
        QVERIFY(!QFile::exists(root_ + "/filter-ran"));
        QCOMPARE(contents(root_ + "/one.bin"), QByteArray("edited one\n"));

        const auto conflicted = base_ + "/conflicted";
        QVERIFY(createRepository(conflicted));
        QVERIFY(git(conflicted, {"checkout", "-qb", "side"}));
        QVERIFY(writeFile(conflicted + "/tracked.txt", "side\n"));
        QVERIFY(git(conflicted, {"commit", "-qam", "Side"}));
        QVERIFY(git(conflicted, {"checkout", "-q", "main"}));
        QVERIFY(writeFile(conflicted + "/tracked.txt", "main\n"));
        QVERIFY(git(conflicted, {"commit", "-qam", "Main"}));
        QVERIFY(!git(conflicted, {"merge", "-q", "side"}));
        const auto merged = contents(conflicted + "/tracked.txt");
        QCOMPARE(code(discard(conflicted, "tracked.txt",
                              shownRevisions(conflicted).value("tracked.txt"))),
                 QString("unsupported_change"));
        QCOMPARE(contents(conflicted + "/tracked.txt"), merged);
    }

    // Only where the Trash can be pointed at a test folder.
    void discardMovesANewFileToTheMachinesTrash() {
#ifndef Q_OS_LINUX
        QSKIP("The Trash of this system cannot be redirected for a test.");
#else
        const auto previous = qgetenv("XDG_DATA_HOME");
        const bool hadPrevious = qEnvironmentVariableIsSet("XDG_DATA_HOME");
        QVERIFY(QDir().mkpath(base_ + "/data"));
        qputenv("XDG_DATA_HOME", QFile::encodeName(base_ + "/data"));
        const auto restore = qScopeGuard([&] {
            if (hadPrevious)
                qputenv("XDG_DATA_HOME", previous);
            else
                qunsetenv("XDG_DATA_HOME");
        });
        QVERIFY(QDir().mkpath(root_ + "/notes"));
        QVERIFY(writeFile(root_ + "/notes/new.txt", "keep me\n"));
        const auto reply =
            discard(root_, "notes/new.txt", shownRevisions(root_).value("notes/new.txt"));
        QVERIFY2(reply.value("ok").toBool(), qPrintable(reply.value("error_message").toString()));
        QVERIFY(reply.value("trashed").toBool());
        QVERIFY(!QFile::exists(root_ + "/notes/new.txt"));
        QCOMPARE(contents(base_ + "/data/Trash/files/new.txt"), QByteArray("keep me\n"));

        // A new file with the name of a staged deletion: the file goes, the deletion stays staged.
        QVERIFY(git(root_, {"rm", "-q", "tracked.txt"}));
        QVERIFY(writeFile(root_ + "/tracked.txt", "new again\n"));
        const auto both = discard(root_, "tracked.txt", shownRevisions(root_).value("tracked.txt"));
        QVERIFY2(both.value("ok").toBool(), qPrintable(both.value("error_message").toString()));
        QVERIFY(both.value("trashed").toBool());
        QVERIFY(!QFile::exists(root_ + "/tracked.txt"));
        QCOMPARE(contents(base_ + "/data/Trash/files/tracked.txt"), QByteArray("new again\n"));
        QCOMPARE(gitOutput(root_, {"diff", "--cached", "--name-status"}),
                 QByteArray("D\ttracked.txt"));
#endif
    }

    // The window has reported a failure by then, so the original has to stay.
    void aNewFileStaysWhenItsCopyToTheTrashTakesTooLong() {
        const auto home = base_ + "/slow-data";
        const auto file = root_ + "/large.bin";
        QVERIFY(writeFile(file, "only copy\n"));
        const QJsonObject change{{"path", root_},
                                 {"file", "large.bin"},
                                 {"revision", shownRevisions(root_).value("large.bin")}};
        const auto copy = [&home](const QString& path, const std::function<bool()>& mayRemove) {
#ifdef Q_OS_LINUX
            return copyFileToTrash(path, home, mayRemove);
#else
            Q_UNUSED(home)
            return mayRemove() && QFile::remove(path);
#endif
        };
        const QDeadlineTimer answerBy(ownerWorkspaceGitChangeMs + 3'000);
        bool copied = false;
        const auto late = discardOwnerWorkspaceChange(
            {root_}, change, answerBy,
            [&](const QString& path, const std::function<bool()>& mayRemove) {
                return copy(path, [&] {
                    // As long as a large file takes.
                    copied = true;
                    QTest::qSleep(int(answerBy.remainingTime()) + 100);
                    return mayRemove();
                });
            });
        QVERIFY2(copied, qPrintable(code(late)));
        QCOMPARE(code(late), QString("git_expired"));
        QCOMPARE(contents(file), QByteArray("only copy\n"));
        QVERIFY(QDir(home + "/Trash/files").entryList(QDir::Files).isEmpty());
        QVERIFY(QDir(home + "/Trash/info").entryList(QDir::Files).isEmpty());

        const auto inTime =
            discardOwnerWorkspaceChange({root_}, change, QDeadlineTimer(30'000), copy);
        QVERIFY2(inTime.value("ok").toBool(), qPrintable(code(inTime)));
        QVERIFY(!QFile::exists(file));
    }

    // A checkout on another disk, whose top folder the account cannot write.
    void aFileThatCannotBeRenamedIntoTheTrashIsCopied() {
#ifndef Q_OS_LINUX
        QSKIP("The freedesktop.org Trash is used on Linux only.");
#else
        const auto home = base_ + "/data";
        const auto file = root_ + "/new file.txt";
        const auto unchanged = [] { return true; };
        QVERIFY(writeFile(file, "first\n"));
        QVERIFY(copyFileToTrash(file, home, unchanged));
        QVERIFY(!QFile::exists(file));
        QCOMPARE(contents(home + "/Trash/files/new file.txt"), QByteArray("first\n"));
        const auto info = contents(home + "/Trash/info/new file.txt.trashinfo");
        QVERIFY2(info.startsWith("[Trash Info]\nPath=" + QUrl::toPercentEncoding(file, "/") +
                                 "\nDeletionDate="),
                 info.constData());
        QVERIFY(writeFile(file, "second\n"));
        QVERIFY(copyFileToTrash(file, home, unchanged));
        QCOMPARE(contents(home + "/Trash/files/new file.txt"), QByteArray("first\n"));
        QCOMPARE(contents(home + "/Trash/files/new file.txt.2"), QByteArray("second\n"));

        // Written while it was copied: the file stays and the Trash keeps nothing of it.
        QVERIFY(writeFile(file, "third\n"));
        QVERIFY(!copyFileToTrash(file, home, [] { return false; }));
        QCOMPARE(contents(file), QByteArray("third\n"));
        QCOMPARE(QDir(home + "/Trash/files").entryList(QDir::Files).size(), 2);
        QCOMPARE(QDir(home + "/Trash/info").entryList(QDir::Files).size(), 2);

        // A link is moved as a link; its target is not touched.
        QVERIFY(QFile::link(file, root_ + "/link"));
        QVERIFY(copyFileToTrash(root_ + "/link", home, unchanged));
        QVERIFY(QFileInfo(home + "/Trash/files/link").isSymLink());
        QCOMPARE(contents(file), QByteArray("third\n"));
        QVERIFY(!copyFileToTrash(root_, home, unchanged));
#endif
    }

    // Move to Trash in a machine window's Explorer takes whole folders.
    void aFolderThatCannotBeRenamedIntoTheTrashIsCopied() {
#ifndef Q_OS_LINUX
        QSKIP("The freedesktop.org Trash is used on Linux only.");
#else
        const auto home = base_ + "/folder-data";
        const auto folder = root_ + "/folder";
        const auto make = [&] {
            return QDir().mkpath(folder + "/deep/empty") && writeFile(folder + "/a.txt", "one\n") &&
                   writeFile(folder + "/deep/run.sh", "two\n") &&
                   QFile::setPermissions(folder + "/deep/run.sh",
                                         QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner) &&
                   (QFileInfo(folder + "/link").isSymLink() ||
                    QFile::link("a.txt", folder + "/link"));
        };
        const auto trashed = [&home] {
            return QDir(home + "/Trash/files").entryList(QDir::AllEntries | QDir::NoDotAndDotDot) +
                   QDir(home + "/Trash/info").entryList(QDir::Files);
        };
        QVERIFY(make());

        // Refused before anything is copied: too many entries, too many bytes.
        QVERIFY(copyItemToTrash(folder, home, {3, 1024}).contains("too large"));
        QVERIFY(copyItemToTrash(folder, home, {100, 5}).contains("too large"));
        // A folder that cannot be read, so its contents could not be copied.
        if (::geteuid() != 0) {
            QVERIFY(QFile::setPermissions(folder + "/deep", QFile::Permissions{}));
            QVERIFY(!copyItemToTrash(folder, home, {}).isEmpty());
            QVERIFY(QFile::setPermissions(folder + "/deep",
                                          QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
        // Written, or given a new file, after the copy: all of it stays.
        QVERIFY(copyItemToTrash(folder, home, {}, [&] {
                    writeFile(folder + "/a.txt", "newer\n");
                }).contains("changed"));
        QCOMPARE(contents(folder + "/a.txt"), QByteArray("newer\n"));
        QVERIFY(copyItemToTrash(folder, home, {}, [&] {
                    writeFile(folder + "/deep/late.txt", "late\n");
                }).contains("changed"));
        QCOMPARE(contents(folder + "/deep/late.txt"), QByteArray("late\n"));
        QCOMPARE(contents(folder + "/deep/run.sh"), QByteArray("two\n"));
        QCOMPARE(trashed(), QStringList{});

        QCOMPARE(copyItemToTrash(folder, home, {}), QString());
        QVERIFY(!QFileInfo::exists(folder));
        const auto copy = home + "/Trash/files/folder";
        QCOMPARE(contents(copy + "/a.txt"), QByteArray("newer\n"));
        QCOMPARE(contents(copy + "/deep/late.txt"), QByteArray("late\n"));
        QVERIFY(QFileInfo(copy + "/deep/run.sh").isExecutable());
        QVERIFY(QFileInfo(copy + "/deep/empty").isDir());
        QCOMPARE(QFileInfo(copy + "/link").readSymLink(), QString("a.txt"));
        QVERIFY(QFile::exists(home + "/Trash/info/folder.trashinfo"));

        // Written while the rest of the folder is being removed: the new text stays, and the Trash
        // keeps the complete copy.
        const auto busy = root_ + "/busy";
        const QStringList names{"1.txt", "2.txt", "3.txt"};
        QVERIFY(QDir().mkpath(busy));
        for (const auto& name : names)
            QVERIFY(writeFile(busy + '/' + name, "old\n"));
        QString written;
        int visited = 0;
        const auto writeAt = [&](const int visit) {
            visited = 0;
            return [&, visit](const QString& entry) {
                if (++visited != visit)
                    return;
                // The folder is renamed aside by now, and has its name again afterwards.
                written = busy + '/' + QFileInfo(entry).fileName();
                writeFile(entry, "written late\n");
            };
        };
        QVERIFY(copyItemToTrash(busy, home, {}, {}, writeAt(1)).contains("changed"));
        QCOMPARE(contents(written), QByteArray("written late\n"));
        QCOMPARE(QDir(busy).entryList(QDir::Files), names);
        QVERIFY(!QFileInfo::exists(home + "/Trash/files/busy"));
        QVERIFY(writeFile(written, "old\n"));

        QVERIFY(copyItemToTrash(busy, home, {}, {}, writeAt(2)).contains("changed"));
        QCOMPARE(visited, 2);
        QCOMPARE(contents(written), QByteArray("written late\n"));
        QCOMPARE(QDir(busy).entryList(QDir::Files).size(), 2);
        for (const auto& name : names)
            QCOMPARE(contents(home + "/Trash/files/busy/" + name), QByteArray("old\n"));
        QVERIFY(QFile::exists(home + "/Trash/info/busy.trashinfo"));

        // A program that writes to the old path during the removal starts a new item there. The
        // new text stays, and the old one is in the Trash.
        const auto saved = root_ + "/saved.txt";
        QVERIFY(writeFile(saved, "old\n"));
        QCOMPARE(copyItemToTrash(saved, home, {}, {},
                                 [&](const QString&) { writeFile(saved, "saved again\n"); }),
                 QString());
        QCOMPARE(contents(saved), QByteArray("saved again\n"));
        QCOMPARE(contents(home + "/Trash/files/saved.txt"), QByteArray("old\n"));

        // When the rest cannot have its name back, it is kept under the one the message gives.
        QVERIFY(QDir(busy).removeRecursively());
        QVERIFY(QDir().mkpath(busy));
        QVERIFY(writeFile(busy + "/1.txt", "old\n"));
        QString asideFile;
        const auto taken = copyItemToTrash(busy, home, {}, {}, [&](const QString& entry) {
            asideFile = entry;
            writeFile(entry, "written late\n");
            QDir().mkpath(busy);
        });
        const auto asideFolder = QFileInfo(asideFile).path();
        QVERIFY2(taken.contains(QFileInfo(asideFolder).fileName()), qPrintable(taken));
        QCOMPARE(contents(asideFile), QByteArray("written late\n"));
        QVERIFY(QDir(busy).isEmpty());
        QVERIFY(QDir(asideFolder).removeRecursively());
        const auto hidden = QDir(root_).entryList({".faifocode-trash-*"},
                                                  QDir::AllEntries | QDir::Hidden | QDir::System);
        QVERIFY2(hidden.isEmpty(), qPrintable(hidden.join(' ')));

        // Two names of one file: removing the first is not a change of the second.
        QVERIFY(QDir().mkpath(root_ + "/names"));
        QVERIFY(writeFile(root_ + "/names/one", "same\n"));
        QCOMPARE(::link(QFile::encodeName(root_ + "/names/one").constData(),
                        QFile::encodeName(root_ + "/names/two").constData()),
                 0);
        QCOMPARE(copyItemToTrash(root_ + "/names", home, {}), QString());
        QVERIFY(!QFileInfo::exists(root_ + "/names"));

        // A link to a folder is moved as a link.
        QVERIFY(make());
        QVERIFY(QFile::link(folder, root_ + "/folder-link"));
        QCOMPARE(copyItemToTrash(root_ + "/folder-link", home, {}), QString());
        QCOMPARE(contents(folder + "/a.txt"), QByteArray("one\n"));
        QVERIFY(QDir(folder).removeRecursively());
#endif
    }

    void branchesAndNewWorktreesComeFromTheRegisteredRepository() {
        QVERIFY(git(root_, {"branch", "feature/one"}));
        QVERIFY(git(root_, {"update-ref", "refs/remotes/origin/release", "HEAD"}));
        LocalJournal journal(base_ + "/journal.db");
        QVERIFY(journal.rememberWorktree(root_));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);

        const auto branches = ask(host, request("git.branches", {{"path", root_}}));
        QVERIFY2(branches.value("ok").toBool(),
                 qPrintable(branches.value("error_message").toString()));
        QCOMPARE(branches.value("repository_path").toString(), root_);
        QCOMPARE(branches.value("current").toString(), QString("main"));
        QVERIFY(branches.value("local").toArray().contains("feature/one"));
        QVERIFY(branches.value("remote").toArray().contains("origin/release"));

        QSignalSpy notices(&host, &SessionHost::noticeReady);
        const auto added = ask(
            host, request("git.worktree.add",
                          {{"path", root_}, {"branch", "topic/two"}, {"base", "refs/heads/main"}}));
        QVERIFY2(added.value("ok").toBool(), qPrintable(added.value("error_message").toString()));
        const auto path = added.value("path").toString();
        QCOMPARE(gitOutput(path, {"branch", "--show-current"}), QByteArray("topic/two"));
        QVERIFY(journal.worktreePaths().contains(path));
        QCOMPARE(gitOutput(root_, {"branch", "--show-current"}), QByteArray("main"));
        QTRY_VERIFY(std::any_of(notices.cbegin(), notices.cend(), [](const auto& notice) {
            return notice.first().toString() == "workspace.git.changed";
        }));
        // The new worktree answers for its repository too.
        QCOMPARE(ask(host, request("git.branches", {{"path", path}})).value("current").toString(),
                 QString("topic/two"));

        const auto before = gitOutput(root_, {"for-each-ref"});
        const auto refused = [&](const QString& branch, const QString& base) {
            return !ask(host, request("git.worktree.add",
                                      {{"path", root_}, {"branch", branch}, {"base", base}}))
                        .value("ok")
                        .toBool();
        };
        QVERIFY(refused("topic/two", "refs/heads/main"));
        QVERIFY(refused("--detach", "refs/heads/main"));
        QVERIFY(refused("bad..name", "refs/heads/main"));
        QVERIFY(refused("", "refs/heads/main"));
        QVERIFY(refused("topic/three", "refs/heads/missing"));
        QVERIFY(refused("topic/three", "--force"));
        QVERIFY(refused("topic/three", ""));
        QCOMPARE(gitOutput(root_, {"for-each-ref"}), before);

        const auto unregistered = base_ + "/other";
        QVERIFY(createRepository(unregistered));
        for (const QString& type : {QString("git.branches"), QString("git.worktree.add")})
            QCOMPARE(code(ask(host, request(type, {{"path", unregistered},
                                                   {"branch", "topic/x"},
                                                   {"base", "refs/heads/main"}}))),
                     QString("invalid_worktree"));
        QCOMPARE(gitOutput(unregistered, {"worktree", "list", "--porcelain"}).count("worktree "),
                 1);
    }

    void phonesCannotReachTheOwnersGitActions() {
        QVERIFY(writeFile(root_ + "/tracked.txt", "edited\n"));
        LocalJournal journal(base_ + "/journal.db");
        QVERIFY(journal.rememberWorktree(root_));
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const QJsonObject payload{{"path", root_},
                                  {"file", "tracked.txt"},
                                  {"revision", shownRevisions(root_).value("tracked.txt")},
                                  {"branch", "topic/phone"},
                                  {"base", "refs/heads/main"}};
        for (const QString& type : {QString("git.run"), QString("git.discard"),
                                    QString("git.branches"), QString("git.worktree.add")})
            QVERIFY2(code(host.handleCommand(request(type, payload), "cloud-control-v2")) ==
                         "forbidden",
                     qPrintable(type));
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("edited\n"));
        QVERIFY(gitOutput(root_, {"branch", "--list", "topic/phone"}).isEmpty());

        // The same Discard from the owner goes through.
        QVERIFY(ask(host, request("git.discard", payload)).value("ok").toBool());
        QCOMPARE(contents(root_ + "/tracked.txt"), QByteArray("committed\n"));
    }

  private:
    std::unique_ptr<QTemporaryDir> directory_;
    QString base_;
    QString root_;
};

QTEST_MAIN(OwnerGitActionsTest)
#include "OwnerGitActionsTest.moc"

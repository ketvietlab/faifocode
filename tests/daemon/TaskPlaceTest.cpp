// ADR 0140: the folders FaifoCode makes for a team task, and the removal of what a merged task
// leaves on this computer: every proof and every refusal, on real folders, Git repositories and
// processes. Simulators are managed by a script here, never by the real simctl.
#include "FolderMounts.h"
#include "LinkedWorktreeRemoval.h"
#include "runtime/TaskPlaceContents.h"
#include "runtime/TaskPlaceFolders.h"
#include "runtime/TaskPlaceRemoval.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace faifocode::daemon;
using teams::places::Made;
using teams::places::Outcome;
using teams::places::Place;
using teams::places::Request;

namespace {

const QString taskName = QStringLiteral("abc123-team4-t7");
const QString udid = QStringLiteral("0F2B9C1E-1111-2222-3333-0123456789AB");
constexpr const char* snooze = "--snooze";
constexpr const char* deleteOnly = "--delete";
constexpr const char* worktreeOnly = "--worktree";

bool write(const QString& path, const QByteArray& content = "content\n") {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) &&
           file.write(content) == content.size();
}

bool run(const QString& program, const QStringList& arguments, QByteArray* output = nullptr) {
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForFinished(60'000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        qWarning().noquote() << program << arguments << process.readAllStandardError();
        return false;
    }
    if (output)
        *output = process.readAllStandardOutput().trimmed();
    return true;
}

bool git(const QString& directory, const QStringList& arguments, QByteArray* output = nullptr) {
    return run(QStringLiteral("git"),
               QStringList{"-C", directory, "-c", "user.name=Test", "-c",
                           "user.email=test@example.com", "-c", "commit.gpgsign=false", "-c",
                           "protocol.file.allow=always", "-c", "init.defaultBranch=main"} +
                   arguments,
               output);
}

bool commitFile(const QString& checkout, const QString& name) {
    return write(QDir(checkout).filePath(name), name.toUtf8()) && git(checkout, {"add", "-A"}) &&
           git(checkout, {"commit", "-q", "-m", name});
}

} // namespace

class TaskPlaceTest final : public QObject {
    Q_OBJECT

  private:
    std::unique_ptr<QTemporaryDir> directory_;
    QString root_;
    QString repository_;
    task_places::Machine machine_;
    Made made_;

    QString at(const QString& name) const { return QDir(root_).filePath(name); }
    // Its commits are then known to be elsewhere.
    bool addRemote() const {
        return git(root_, {"clone", "-q", "--bare", repository_, at("origin.git")}) &&
               git(repository_, {"remote", "add", "origin", at("origin.git")}) &&
               git(repository_, {"fetch", "-q", "origin"});
    }

    Place place(const QString& path, const QString& kind = QStringLiteral("build"),
                const QString& id = QStringLiteral("W-9")) const {
        return {.id = id,
                .kind = kind,
                .path = path,
                .identity = task_places::identityOf(path),
                .marker = {},
                .trash = QStringLiteral(".trash-test-") + id,
                .resume = false,
                .keepUntilMs = 0};
    }
    Place own() const {
        Place place{.id = QStringLiteral("W-2"),
                    .kind = QStringLiteral("temp"),
                    .path = made_.path,
                    .identity = made_.pathIdentity,
                    .marker = made_.marker,
                    .trash = QStringLiteral(".trash-test-own"),
                    .resume = false,
                    .keepUntilMs = 0};
        return place;
    }
    Place ownLogs(const qint64 keepUntilMs) const {
        return {.id = QStringLiteral("W-3"),
                .kind = QStringLiteral("log"),
                .path = made_.logs,
                .identity = made_.logsIdentity,
                .marker = made_.marker,
                .trash = QStringLiteral(".trash-test-logs"),
                .resume = false,
                .keepUntilMs = keepUntilMs};
    }
    // Elsewhere, named after the task.
    QString named(const QString& end = QStringLiteral("build")) const {
        return at(QStringLiteral("elsewhere/") + taskName + QLatin1Char('-') + end);
    }
    Request request(const QList<Place>& places) const {
        return {.repository = repository_,
                .name = taskName,
                .mergedHead = {},
                .inUse = {},
                .places = places};
    }
    QList<Outcome> remove(const Request& asked) const {
        return task_places::remove(asked, machine_);
    }
    Outcome removeOne(const Place& one) const { return remove(request({one})).constFirst(); }

    static qint64 inDays(const int days) {
        return QDateTime::currentDateTimeUtc().addDays(days).toMSecsSinceEpoch();
    }

  private slots:
    void init() {
#ifndef Q_OS_UNIX
        QSKIP("FaifoCode makes and removes no task folders here.");
#endif
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        root_ = QFileInfo(directory_->path()).canonicalFilePath();
        repository_ = at("work/repo");
        QVERIFY(QDir().mkpath(repository_));
        QVERIFY(QDir().mkpath(at("home/Applications")));
        QVERIFY(QDir().mkpath(at("data")));
        QVERIFY(git(repository_, {"init", "-q"}));
        QVERIFY(commitFile(repository_, "first"));
        machine_ = {.home = at("home"), .data = at("data"), .simctl = {}, .simulators = {}};
        made_ = task_places::make(repository_, taskName);
        QCOMPARE(made_.error, QString());
    }

    // ---- The folders ----------------------------------------------------------------------

    void bothFoldersAreMadeBesideTheRepository() {
        QCOMPARE(made_.path, at("work/.faifocode-tasks/" + taskName));
        QCOMPARE(made_.logs, made_.path + "-logs");
        QVERIFY(made_.pathIdentity.known());
        QVERIFY(made_.logsIdentity.known());
        QVERIFY(made_.pathIdentity != made_.logsIdentity);
        QCOMPARE(task_places::markerIn(made_.path), made_.marker);
        QCOMPARE(task_places::markerIn(made_.logs), made_.marker);
        // Nobody else on the computer reads them.
        QCOMPARE(QFileInfo(made_.path).permissions() &
                     (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther),
                 QFile::Permissions());
        // The repository does not see them.
        QByteArray status;
        QVERIFY(git(repository_, {"status", "--porcelain"}, &status));
        QCOMPARE(status, QByteArray());
    }

    void theSameFoldersAreTakenAgainWithTheirMarkerOnly() {
        QVERIFY(write(made_.logs + "/run.log"));
        QVERIFY(QDir(made_.path).removeRecursively());
        const Made again = task_places::make(repository_, taskName, made_.marker);
        QCOMPARE(again.error, QString());
        QCOMPARE(again.marker, made_.marker);
        QCOMPARE(again.logsIdentity, made_.logsIdentity);
        QVERIFY(QFileInfo::exists(made_.logs + "/run.log"));
        // Without it, what is there is somebody else's.
        const Made other = task_places::make(repository_, taskName);
        QCOMPARE(other.path, QString());
        QVERIFY2(other.error.contains("already exists"), qPrintable(other.error));
    }

    void nothingIsMadeInsideAnotherRepository() {
        const QString inner = at("outer/inner");
        QVERIFY(QDir().mkpath(inner));
        QVERIFY(git(at("outer"), {"init", "-q"}));
        QVERIFY(git(inner, {"init", "-q"}));
        const Made made = task_places::make(inner, taskName);
        QCOMPARE(made.path, QString());
        QVERIFY2(made.error.contains("inside the repository"), qPrintable(made.error));
        QVERIFY(!QFileInfo::exists(at("outer/.faifocode-tasks")));
    }

    void aLinkInPlaceOfTheFolderIsRefused() {
        const QString other = at("other/repo");
        QVERIFY(QDir().mkpath(other));
        QVERIFY(QFile::link(at("home"), at("other/.faifocode-tasks")));
        const Made made = task_places::make(other, taskName);
        QCOMPARE(made.path, QString());
        QVERIFY2(made.error.contains("is not a folder"), qPrintable(made.error));
        QCOMPARE(QDir(at("home")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
                 QStringList{"Applications"});
    }

    // What a turn may write to is the folder that was made, not whatever stands at its path.
    void onlyTheFolderThatWasMadeIsKnown() {
        const auto known = [&] {
            return task_places::isMade(made_.path, made_.pathIdentity, made_.marker);
        };
        QVERIFY(known());
        QVERIFY(!task_places::isMade(made_.path, made_.pathIdentity, {}));
        QVERIFY(!task_places::isMade(made_.path, made_.logsIdentity, made_.marker));
        QVERIFY(QDir().rename(made_.path, at("moved")));
        QVERIFY(!known());
        // A link, even to the folder itself, and a folder with a copy of the marker.
        QVERIFY(QFile::link(at("moved"), made_.path));
        QVERIFY(!known());
        const Made again = task_places::make(repository_, taskName, made_.marker);
        QVERIFY2(again.error.contains("already exists"), qPrintable(again.error));
        QVERIFY(QFile::remove(made_.path));
        QVERIFY(run("/bin/cp", {"-R", at("moved"), made_.path}));
        QCOMPARE(task_places::markerIn(made_.path), made_.marker);
        QVERIFY(!known());
        QVERIFY(QDir(made_.path).removeRecursively());
        QVERIFY(QDir().rename(at("moved"), made_.path));
        QVERIFY(known());
        QVERIFY(QFile::remove(made_.path + "/.faifocode-task.json"));
        QVERIFY(!known());
    }

    // ---- What goes ------------------------------------------------------------------------

    void theTasksFolderGoesWithReadOnlyContentAndLinks() {
        QVERIFY(write(made_.path + "/build/a/b/object.o"));
        QVERIFY(write(made_.path + "/cache/module/file"));
        QVERIFY(QFile::setPermissions(made_.path + "/cache/module",
                                      QFile::ReadOwner | QFile::ExeOwner));
        QVERIFY(write(at("home/kept")));
        QVERIFY(QFile::link(at("home"), made_.path + "/link"));
        const Outcome outcome = removeOne(own());
        QVERIFY2(outcome.removed, qPrintable(outcome.reason));
        QVERIFY(!QFileInfo::exists(made_.path));
        QVERIFY(QFileInfo::exists(at("home/kept")));
        // The logs hold the folder of all tasks; it goes with the last of them.
        QVERIFY(QFileInfo::exists(made_.logs));
        QVERIFY(removeOne(ownLogs(0)).removed);
        QVERIFY(!QFileInfo::exists(at("work/.faifocode-tasks")));
    }

    void aFolderElsewhereGoesByItsName() {
        QVERIFY(write(named() + "/object.o"));
        const Outcome outcome = removeOne(place(named()));
        QVERIFY2(outcome.removed, qPrintable(outcome.reason));
        QVERIFY(!QFileInfo::exists(named()));
        QCOMPARE(
            QDir(at("elsewhere")).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
            QStringList());
    }

    void whatIsInsideTheTasksFolderNeedsNoName() {
        QVERIFY(write(made_.path + "/Product.app/Contents/Info.plist"));
        QVERIFY(write(made_.path + "/other/file"));
        // Alone it proves nothing: it is the folder around it that does.
        QVERIFY(!removeOne(place(made_.path + "/other")).removed);
        const QList<Outcome> outcomes =
            remove(request({place(made_.path + "/Product.app", "app", "W-5"), own()}));
        QCOMPARE(outcomes.size(), 2);
        for (const Outcome& outcome : outcomes)
            QVERIFY2(outcome.removed, qPrintable(outcome.id + ": " + outcome.reason));
    }

    void aPlaceThatIsGoneIsRemoved() {
        QVERIFY(write(named() + "/object.o"));
        const Place gone = place(named());
        QVERIFY(QDir(named()).removeRecursively());
        QVERIFY(removeOne(gone).removed);
        // On a disk that is not the one there now, it may still be.
        Place away = gone;
        away.identity.volume = QStringLiteral("another");
        QVERIFY(!removeOne(away).removed);
        QVERIFY2(removeOne(away).reason.contains("may not be mounted"),
                 qPrintable(removeOne(away).reason));
        away.identity.volume.clear();
        QVERIFY(!removeOne(away).removed);
    }

    // ---- What stays -----------------------------------------------------------------------

    void aPlaceWithoutProofStays_data() {
        QTest::addColumn<QString>("which");
        QTest::addColumn<QString>("reason");
        QTest::newRow("another name") << "name" << "does not start with";
        QTest::newRow("another daemon's label") << "label" << "does not start with";
        QTest::newRow("another task of ten") << "t70" << "does not start with";
        QTest::newRow("file") << "file" << "not a folder";
        QTest::newRow("link") << "link" << "not a folder";
        QTest::newRow("replaced") << "replaced" << "not the one that was recorded";
        QTest::newRow("home") << "home" << "holds the home folder";
        QTest::newRow("FaifoCode's data") << "data" << "own data";
        QTest::newRow("the repository") << "repository" << "repository";
        QTest::newRow("in another repository") << "nested" << "is inside the repository";
        QTest::newRow("installed app") << "app" << "Installed apps";
        QTest::newRow("open task") << "open" << "T-8 also works there";
        QTest::newRow("above an open task") << "above" << "T-8 also works there";
        QTest::newRow("trash name taken") << "taken" << "already exists";
    }
    void aPlaceWithoutProofStays() {
        QFETCH(QString, which);
        QFETCH(QString, reason);
        QString path = named();
        if (which == "name")
            path = at("elsewhere/build");
        else if (which == "label")
            path = at("elsewhere/zzz999-team4-t7-build");
        else if (which == "t70")
            path = at("elsewhere/" + taskName + "0-build");
        else if (which == "app")
            path = at("home/Applications/" + taskName + "-x.app");
        else if (which == "nested")
            path = repository_ + "-other/" + taskName + "-build";
        if (which == "file") {
            QVERIFY(write(path));
        } else if (which == "link") {
            QVERIFY(write(at("elsewhere/real/file")));
            QVERIFY(QFile::link(at("elsewhere/real"), path));
        } else {
            QVERIFY(write(path + "/file"));
        }
        if (which == "nested")
            QVERIFY(git(QFileInfo(path).path(), {"init", "-q"}));
        Request asked = request({place(path)});
        if (which == "home")
            machine_.home = path + "/me";
        if (which == "home")
            QVERIFY(QDir().mkpath(machine_.home));
        if (which == "data")
            machine_.data = path;
        if (which == "repository")
            asked.repository = path;
        if (which == "replaced")
            asked.places.first().identity.file = QStringLiteral("1");
        if (which == "open")
            asked.inUse.insert(path, QStringLiteral("T-8"));
        if (which == "above")
            asked.inUse.insert(path + "/sub", QStringLiteral("T-8"));
        if (which == "taken")
            QVERIFY(write(at("elsewhere/.trash-test-W-9/somebody")));
        const Outcome outcome = remove(asked).constFirst();
        QVERIFY(!outcome.removed);
        QVERIFY(!outcome.unfinished);
        QVERIFY2(outcome.reason.contains(reason), qPrintable(outcome.reason));
        QVERIFY(QFileInfo::exists(path));
        if (which == "taken")
            QVERIFY(QFileInfo::exists(at("elsewhere/.trash-test-W-9/somebody")));
        if (which == "link")
            QVERIFY(QFileInfo::exists(at("elsewhere/real/file")));
    }

    void theTasksFolderWithoutItsMarkerStays() {
        QVERIFY(write(made_.path + "/file"));
        QVERIFY(QFile::remove(made_.path + "/" + task_places::markerFile));
        QVERIFY2(removeOne(own()).reason.contains("marker"), qPrintable(removeOne(own()).reason));
        QVERIFY(QFileInfo::exists(made_.path + "/file"));
        // Another folder of that name, even with the marker copied into it.
        QVERIFY(QDir().rename(made_.path, at("moved")));
        QVERIFY(write(made_.path + "/" + task_places::markerFile,
                      QJsonDocument(QJsonObject{{"marker", made_.marker}}).toJson()));
        QVERIFY2(removeOne(own()).reason.contains("not the one that was recorded"),
                 qPrintable(removeOne(own()).reason));
        QVERIFY(QFileInfo::exists(made_.path));
    }

    void anUnreadableFolderStays() {
#ifdef Q_OS_UNIX
        if (::geteuid() == 0)
            QSKIP("root reads every folder.");
        const QString closed = named() + "/closed";
        QVERIFY(write(closed + "/file"));
        QCOMPARE(::chmod(QFile::encodeName(closed).constData(), 0), 0);
        const Outcome outcome = removeOne(place(named()));
        QCOMPARE(::chmod(QFile::encodeName(closed).constData(), 0700), 0);
        QVERIFY(!outcome.removed);
        QVERIFY2(outcome.reason.contains("could not be read"), qPrintable(outcome.reason));
        QVERIFY(QFileInfo::exists(closed + "/file"));
#endif
    }

    // ---- Logs -----------------------------------------------------------------------------

    void logsStayForTheirTime() {
        QVERIFY(write(made_.logs + "/run.log"));
        const Outcome early = removeOne(ownLogs(inDays(3)));
        QVERIFY(!early.removed);
        QVERIFY2(early.reason.startsWith("Logs stay until "), qPrintable(early.reason));
        QVERIFY(QFileInfo::exists(made_.logs + "/run.log"));
        QVERIFY(removeOne(ownLogs(inDays(-1))).removed);
        QVERIFY(!QFileInfo::exists(made_.logs));
    }

    void anEmptyLogFolderGoesAtOnce() {
        const Outcome outcome = removeOne(ownLogs(inDays(3)));
        QVERIFY2(outcome.removed, qPrintable(outcome.reason));
    }

    void aFolderThatHoldsLogsWaitsForThem() {
        QVERIFY(write(made_.path + "/logs/run.log"));
        Place logs = place(made_.path + "/logs", "log", "W-6");
        logs.keepUntilMs = inDays(3);
        QList<Outcome> outcomes = remove(request({own(), logs}));
        QVERIFY(!outcomes.at(0).removed);
        QVERIFY2(outcomes.at(0).reason.contains("the logs W-6"), qPrintable(outcomes.at(0).reason));
        QVERIFY(!outcomes.at(1).removed);
        QVERIFY(QFileInfo::exists(made_.path + "/logs/run.log"));
        logs.keepUntilMs = inDays(-1);
        outcomes = remove(request({own(), logs}));
        QVERIFY(outcomes.at(0).removed);
        QVERIFY(outcomes.at(1).removed);
    }

    void aFolderWithASharedPlaceStays_data() {
        QTest::addColumn<QString>("shared"); // As it was reported.
        QTest::addColumn<QString>("folder"); // Asked for; empty: the task's own.
        QTest::addColumn<bool>("removed");
        const QString own = ".faifocode-tasks/" + taskName;
        const QString other = "elsewhere/" + taskName + "-build";
        QTest::newRow("in the task's folder") << "work/" + own + "/cache" << "" << false;
        QTest::newRow("the task's folder") << "work/" + own << "" << false;
        QTest::newRow("in a named folder") << other + "/cache" << other << false;
        QTest::newRow("reached by a link elsewhere") << "link/cache" << "" << false;
        QTest::newRow("a link in the folder") << "work/" + own + "/out" << "" << false;
        QTest::newRow("gone") << "work/" + own + "/gone" << "" << true;
        QTest::newRow("beside it") << "work/" + own + "-other" << "" << true;
        QTest::newRow("around a folder with proof") << "elsewhere" << other << true;
    }
    void aFolderWithASharedPlaceStays() {
        QFETCH(QString, shared);
        QFETCH(QString, folder);
        QFETCH(bool, removed);
        QVERIFY(write(made_.path + "/cache/file"));
        QVERIFY(write(named() + "/cache/file"));
        QVERIFY(QDir().mkpath(made_.path + "-other"));
        QVERIFY(QFile::link(made_.path, at("link")));
        QVERIFY(QFile::link(at("home"), made_.path + "/out"));
        const Place asked = folder.isEmpty() ? own() : place(at(folder));
        Request request = this->request({asked});
        request.shared.insert(at(shared), "W-6 of T-3");
        const Outcome outcome = remove(request).constFirst();
        QCOMPARE(outcome.removed, removed);
        QCOMPARE(QFileInfo::exists(asked.path + "/cache/file"), !removed);
        if (!removed)
            QVERIFY2(outcome.reason.contains("W-6 of T-3 is there, which is reported as shared"),
                     qPrintable(outcome.reason));
    }

    // Without a proof of its own a folder does not go for the one around it, when that is shared.
    void whatIsInASharedFolderNeedsAProof() {
        const QString shared = made_.path + "/cache";
        QVERIFY(write(shared + "/module/file"));
        Request asked = request({own(), place(shared + "/module", "cache", "W-5")});
        asked.shared.insert(shared, "W-6 of T-3");
        for (const Outcome& outcome : remove(asked)) {
            QVERIFY(!outcome.removed);
            QVERIFY2(outcome.reason.contains("W-6 of T-3"), qPrintable(outcome.reason));
        }
        QVERIFY(QFileInfo::exists(shared + "/module/file"));
    }

    // ---- Git ------------------------------------------------------------------------------

    void aCheckoutGoesOnlyWhenNothingIsLost_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("reason"); // Empty: removed.
        QTest::newRow("clean") << "clean" << "";
        QTest::newRow("ignored build output") << "ignored" << "";
        QTest::newRow("modified") << "modified" << "uncommitted";
        QTest::newRow("untracked") << "untracked" << "uncommitted";
        QTest::newRow("hidden change") << "hidden" << "hides files";
        QTest::newRow("stash") << "stash" << "stashed";
        QTest::newRow("unpushed commit") << "unpushed" << "1 commit on no remote branch";
        QTest::newRow("unpushed branch") << "branch" << "1 commit on no remote branch";
        QTest::newRow("detached commit") << "detached" << "1 commit on no remote branch";
        QTest::newRow("merged head") << "merged" << "";
        QTest::newRow("after the merged head") << "after" << "1 commit on no remote branch";
        QTest::newRow("no remote") << "new" << "on no remote branch";
        QTest::newRow("holds a worktree elsewhere") << "worktree" << "holds the repository";
        QTest::newRow("shallow") << "shallow" << "";
        QTest::newRow("mirror") << "mirror" << "";
        QTest::newRow("bare with own commits") << "bare" << "on no remote branch";
        QTest::newRow("broken") << "broken" << "could not be read";
    }
    void aCheckoutGoesOnlyWhenNothingIsLost() {
        QFETCH(QString, state);
        QFETCH(QString, reason);
        QVERIFY(write(repository_ + "/.gitignore", "build/\n"));
        QVERIFY(commitFile(repository_, "second"));
        const QString clone = made_.path + "/deep/clone";
        Request asked = request({own()});
        QByteArray head;
        if (state == "new") {
            QVERIFY(QDir().mkpath(clone));
            QVERIFY(git(clone, {"init", "-q"}));
            QVERIFY(commitFile(clone, "only here"));
        } else if (state == "bare") {
            QVERIFY(git(root_, {"clone", "-q", "--bare", repository_, clone}));
        } else if (state == "mirror") {
            QVERIFY(git(root_, {"clone", "-q", "--mirror", repository_, clone}));
        } else if (state == "broken") {
            QVERIFY(write(clone + "/.git", "gitdir: /nowhere/at/all\n"));
        } else if (state == "shallow") {
            QVERIFY(git(root_, {"clone", "-q", "--depth", "1", "file://" + repository_, clone}));
        } else {
            QVERIFY(git(root_, {"clone", "-q", repository_, clone}));
        }
        if (state == "ignored")
            QVERIFY(write(clone + "/build/object.o"));
        else if (state == "modified")
            QVERIFY(write(clone + "/first", "changed"));
        else if (state == "untracked")
            QVERIFY(write(clone + "/new/file"));
        else if (state == "hidden")
            QVERIFY(git(clone, {"update-index", "--assume-unchanged", "first"}) &&
                    write(clone + "/first", "changed"));
        else if (state == "stash")
            QVERIFY(write(clone + "/first", "changed") && git(clone, {"stash", "push", "-q"}));
        else if (state == "unpushed" || state == "merged" || state == "after")
            QVERIFY(commitFile(clone, "local"));
        else if (state == "branch")
            QVERIFY(git(clone, {"switch", "-q", "-c", "side"}) && commitFile(clone, "local") &&
                    git(clone, {"switch", "-q", "-"}));
        else if (state == "detached")
            QVERIFY(git(clone, {"switch", "-q", "--detach"}) && commitFile(clone, "local"));
        else if (state == "worktree")
            QVERIFY(git(clone, {"worktree", "add", "-q", at("elsewhere/wt")}));
        if (state == "merged" || state == "after") {
            QVERIFY(git(clone, {"rev-parse", "HEAD"}, &head));
            asked.mergedHead = QString::fromLatin1(head);
        }
        if (state == "after")
            QVERIFY(commitFile(clone, "later"));
        const Outcome outcome = remove(asked).constFirst();
        QCOMPARE(outcome.removed, reason.isEmpty());
        QCOMPARE(QFileInfo::exists(clone), !reason.isEmpty());
        QVERIFY2(outcome.reason.contains(reason), qPrintable(outcome.reason));
    }

    // A mirror looks like a copy of its origin, also when a commit was made in it.
    void aMirrorGoesOnlyWhenItsOriginHasEverything_data() {
        QTest::addColumn<QStringList>("steps");
        QTest::addColumn<QString>("reason"); // Empty: removed.
        const QString own = "1 commit on no remote branch";
        QTest::newRow("branch of its own") << QStringList{"branch"} << own;
        QTest::newRow("tag of its own") << QStringList{"tag"} << own;
        QTest::newRow("detached commit") << QStringList{"detached"} << own;
        QTest::newRow("merged branch") << QStringList{"branch", "merged"} << "";
        QTest::newRow("older than its origin") << QStringList{"advance"} << "";
        QTest::newRow("older, branch of its own") << QStringList{"branch", "advance"} << own;
        QTest::newRow("pull request of its own") << QStringList{"pull"} << own;
        QTest::newRow("merged pull request") << QStringList{"pull", "merged"} << "";
        QTest::newRow("pull request its origin replaced") << QStringList{"pull", "replace"} << "";
        QTest::newRow("replaced pull request, branch of its own")
            << QStringList{"pull", "replace", "other"} << own;
        QTest::newRow("branch pushed since") << QStringList{"branch", "push"} << "";
        QTest::newRow("origin is away") << QStringList{"away"} << "origin of the mirror";
    }
    void aMirrorGoesOnlyWhenItsOriginHasEverything() {
        QFETCH(QStringList, steps);
        QFETCH(QString, reason);
        const QString mirror = made_.path + "/deep/mirror.git";
        QVERIFY(addRemote());
        QVERIFY(git(root_, {"clone", "-q", "--mirror", at("origin.git"), mirror}));
        QByteArray local;
        QVERIFY(git(mirror, {"commit-tree", "-p", "HEAD", "-m", "local", "HEAD^{tree}"}, &local));
        const QString commit = QString::fromLatin1(local);
        Request asked = request({own()});
        for (const QString& step : std::as_const(steps)) {
            if (step == "branch")
                QVERIFY(git(mirror, {"update-ref", "refs/heads/side", commit}));
            else if (step == "tag")
                QVERIFY(git(mirror, {"tag", "-a", "-m", "local", "v1", commit}));
            else if (step == "detached")
                QVERIFY(git(mirror, {"update-ref", "--no-deref", "HEAD", commit}));
            else if (step == "pull")
                QVERIFY(git(mirror, {"update-ref", "refs/pull/7/head", commit}));
            else if (step == "replace")
                // The origin has the commit, and no ref there names it any longer.
                QVERIFY(git(mirror, {"push", "-q", at("origin.git"), "refs/pull/7/head"}) &&
                        git(at("origin.git"), {"update-ref", "refs/pull/7/head", "HEAD"}));
            else if (step == "other")
                QVERIFY(git(mirror, {"commit-tree", "-p", "HEAD", "-m", "other", "HEAD^{tree}"},
                            &local) &&
                        git(mirror, {"update-ref", "refs/heads/side", QString(local)}));
            else if (step == "merged")
                asked.mergedHead = commit;
            else if (step == "advance")
                QVERIFY(commitFile(repository_, "later") &&
                        git(repository_, {"push", "-q", "origin", "HEAD"}));
            else if (step == "push")
                // On top of it, so that the origin names another commit than the mirror.
                QVERIFY(git(repository_, {"fetch", "-q", mirror, "side"}) &&
                        git(repository_, {"switch", "-q", "--detach", "FETCH_HEAD"}) &&
                        commitFile(repository_, "more") &&
                        git(repository_, {"push", "-q", "origin", "HEAD:refs/heads/side"}));
            else if (step == "away")
                QVERIFY(QDir().rename(at("origin.git"), at("away.git")));
        }
        QByteArray before;
        QVERIFY(git(mirror, {"for-each-ref"}, &before));
        const Outcome outcome = remove(asked).constFirst();
        QCOMPARE(outcome.removed, reason.isEmpty());
        QVERIFY2(outcome.reason.contains(reason), qPrintable(outcome.reason));
        QCOMPARE(QFileInfo::exists(mirror), !reason.isEmpty());
        if (reason.isEmpty())
            return;
        // One that stays was only read.
        QByteArray after;
        QVERIFY(git(mirror, {"for-each-ref"}, &after));
        QCOMPARE(after, before);
        QVERIFY(git(mirror, {"cat-file", "-e", commit}));
    }

    void aLinkedWorktreeGoesThroughGit() {
        const QString linked = made_.path + "/review";
        const QString other = at("elsewhere/other");
        QVERIFY(addRemote());
        QVERIFY(git(repository_, {"worktree", "add", "-q", "--detach", linked}));
        // A worktree on a disk that is away: nothing but the task's own is taken off the list.
        QVERIFY(git(repository_, {"worktree", "add", "-q", "--detach", other}));
        QVERIFY(QDir(other).removeRecursively());
        const Outcome outcome = removeOne(own());
        QVERIFY2(outcome.removed, qPrintable(outcome.reason));
        QByteArray list;
        QVERIFY(git(repository_, {"worktree", "list", "--porcelain"}, &list));
        QVERIFY(!list.contains("/review"));
        QVERIFY(list.contains("/elsewhere/other"));
    }

    void aLinkedWorktreeWithACommitOfItsOwnStays() {
        const QString linked = made_.path + "/review";
        QVERIFY(addRemote());
        QVERIFY(git(repository_, {"worktree", "add", "-q", "--detach", linked}));
        QVERIFY(commitFile(linked, "local"));
        const Outcome outcome = removeOne(own());
        QVERIFY(!outcome.removed);
        QVERIFY2(outcome.reason.contains("1 commit on no remote branch"),
                 qPrintable(outcome.reason));
        QVERIFY(QFileInfo::exists(linked + "/local"));
    }

    // ---- Processes ------------------------------------------------------------------------

    void aFolderInUseStays_data() {
        QTest::addColumn<QString>("use");
        QTest::newRow("working directory") << "cwd";
        QTest::newRow("open file") << "file";
        QTest::newRow("program") << "program";
    }
    void aFolderInUseStays() {
        QFETCH(QString, use);
        QVERIFY(write(made_.path + "/build/output"));
        QProcess process;
        if (use == "cwd") {
            process.setWorkingDirectory(made_.path + "/build");
            process.start("/bin/sleep", {"600"});
        } else if (use == "file") {
            process.start("/usr/bin/tail", {"-f", made_.path + "/build/output"});
        } else {
            // Not a program of the system: macOS ends a copy of one at once.
            const QString copy = made_.path + "/build/snooze";
            QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), copy));
            process.start(copy, {snooze, "600"});
        }
        QVERIFY(process.waitForStarted());
        if (use == "program") {
            QVERIFY(process.waitForReadyRead(20000));
            QCOMPARE(process.readAllStandardOutput(), QByteArray("ready\n"));
        }
        const Outcome outcome = removeOne(own());
        const QString pid = QString::number(process.processId());
        QCOMPARE(process.state(), QProcess::Running);
        QVERIFY(!outcome.removed);
        QVERIFY2(outcome.reason.startsWith("In use by ") && outcome.reason.contains(pid),
                 qPrintable(outcome.reason));
        // What it was started with is nobody's business.
        QVERIFY2(!outcome.reason.contains("600") || pid.contains("600"),
                 qPrintable(outcome.reason));
        QVERIFY(QFileInfo::exists(made_.path + "/build/output"));
        process.kill();
        QVERIFY(process.waitForFinished());
        const Outcome after = removeOne(own());
        QVERIFY2(after.removed, qPrintable(after.reason));
    }

    // ---- An interrupted removal -----------------------------------------------------------

    void anInterruptedRemovalGoesOnByItsRecordedName() {
        QVERIFY(write(made_.path + "/build/output"));
        Place one = own();
        const QString trash = QFileInfo(made_.path).path() + "/" + one.trash;
        QVERIFY(QDir().rename(made_.path, trash));
        // The marker can be deleted by then; the folder is known by its identity.
        QVERIFY(QFile::remove(trash + "/" + task_places::markerFile));
        one.resume = true;
        const Outcome outcome = removeOne(one);
        QVERIFY2(outcome.removed, qPrintable(outcome.reason));
        QVERIFY(!QFileInfo::exists(trash));
    }

    void aTrashNameOfAnotherFolderIsNotTouched() {
        Place one = own();
        const QString trash = QFileInfo(made_.path).path() + "/" + one.trash;
        QVERIFY(write(trash + "/somebody"));
        one.resume = true;
        const Outcome outcome = removeOne(one);
        QVERIFY(!outcome.removed);
        QVERIFY2(outcome.reason.contains("not the folder that was being removed"),
                 qPrintable(outcome.reason));
        QVERIFY(QFileInfo::exists(trash + "/somebody"));
        QVERIFY(QFileInfo::exists(made_.path));
    }

    // ---- Disks ----------------------------------------------------------------------------

    // The system gives a disk another device number when it is mounted again.
    void aFolderIsKnownAfterItsDiskWasMountedAgain() {
#ifdef Q_OS_MACOS
        // On the system's disk: macOS can refuse to mount an image that is on an external one.
        const QTemporaryDir images("/private/tmp/faifocode-disks-XXXXXX");
        QVERIFY(images.isValid());
        const auto at = [&](const QString& name) { return images.filePath(name); };
        const auto image = [&](const QString& name) {
            return run("/usr/bin/hdiutil", {"create", "-quiet", "-size", "8m", "-fs", "APFS",
                                            "-volname", name, at(name + ".dmg")});
        };
        const auto attach = [&](const QString& name) {
            return QDir().mkpath(at("mount-" + name)) &&
                   run("/usr/bin/hdiutil", {"attach", "-quiet", "-nobrowse", "-owners", "on",
                                            "-mountpoint", at("mount-" + name), at(name + ".dmg")});
        };
        const auto detach = [&](const QString& name) {
            return run("/usr/bin/hdiutil", {"detach", "-quiet", "-force", at("mount-" + name)});
        };
        const auto device = [&](const QString& path) {
            struct stat facts{};
            return ::stat(QFile::encodeName(path).constData(), &facts) == 0 ? facts.st_dev : 0;
        };
        if (!image("one") || !image("two") || !attach("one"))
            QSKIP("A disk image cannot be used here.");
        const auto away = qScopeGuard([&] {
            for (const QString& name : {QStringLiteral("one"), QStringLiteral("two")})
                if (device(at("mount-" + name)) != device(images.path()))
                    (void)detach(name);
        });
        const QString path = at("mount-one/" + taskName + "-build");
        QVERIFY(write(path + "/file"));
        const Place recorded = place(path);
        QVERIFY(recorded.identity.known());
        const auto before = device(path);

        QVERIFY(detach("one"));
        const Outcome unmounted = removeOne(recorded);
        QVERIFY(!unmounted.removed);
        QVERIFY2(unmounted.reason.contains("may not be mounted"), qPrintable(unmounted.reason));

        // The other disk takes the number the first one had.
        QVERIFY(attach("two"));
        QVERIFY(attach("one"));
        if (device(path) == before)
            QWARN("The disk got its old device number again; the check says less.");
        QCOMPARE(task_places::identityOf(path), recorded.identity);
        // A mount point itself is never a task's folder.
        const Outcome mount = removeOne(place(at("mount-two")));
        QVERIFY(!mount.removed);
        const Outcome outcome = removeOne(recorded);
        QVERIFY2(outcome.removed, qPrintable(outcome.reason));
#else
        QSKIP("Mounting a disk needs an administrator here.");
#endif
    }

    void aMountIsReadFromTheTable_data() {
        QTest::addColumn<QByteArray>("point");
        QTest::addColumn<QString>("found");
        QTest::newRow("in it") << QByteArray("/work/t7/mount") << "/work/t7/mount";
        QTest::newRow("at it") << QByteArray("/work/t7") << "/work/t7";
        QTest::newRow("around it") << QByteArray("/work") << "";
        QTest::newRow("another name") << QByteArray("/work/t70/mount") << "";
        QTest::newRow("with a space") << QByteArray("/work/t7/a\\040b") << "/work/t7/a b";
        QTest::newRow("with a backslash") << QByteArray("/work/t7/a\\134b") << "/work/t7/a\\b";
    }
    void aMountIsReadFromTheTable() {
        QFETCH(QByteArray, point);
        QFETCH(QString, found);
        const QByteArray table = "22 1 8:1 / / rw,relatime shared:1 - ext4 /dev/sda1 rw\n"
                                 "95 22 8:1 /srv/data " +
                                 point + " rw,relatime shared:1 - ext4 /dev/sda1 rw\n";
        QCOMPARE(faifocode::git::mountIn(table, "/work/t7"), found);
        QCOMPARE(faifocode::git::mountIn({}, "/work/t7"), QString());
    }

    // A folder of the same disk mounted in the task's: it has the same device number, so nothing
    // but the system's table keeps what is in it.
    void aMountOfTheSameDiskIsNotEntered() {
#ifdef Q_OS_LINUX
        const QString inside = made_.path + "/mount";
        QVERIFY(write(at("outside/file")));
        QVERIFY(write(made_.path + "/other/file"));
        QVERIFY(QDir().mkpath(inside));
        const QStringList mounted{"--dev-bind", "/", "/", "--bind", at("outside"), inside, "--"};
        // The mount is only there for the program that is run.
        const QString bwrap = QStandardPaths::findExecutable("bwrap");
        QByteArray devices;
        if (bwrap.isEmpty() ||
            !run(bwrap, mounted + QStringList{"stat", "-c", "%d", made_.path, inside}, &devices))
            QSKIP("A folder cannot be mounted here without an administrator.");
        QCOMPARE(devices.split('\n').value(0), devices.split('\n').value(1));
        QByteArray said;
        QVERIFY(run(
            bwrap,
            mounted + QStringList{QCoreApplication::applicationFilePath(), deleteOnly, made_.path},
            &said));
        const QByteArray reason = "Another folder or disk is mounted at " + inside.toUtf8() + ".";
        QCOMPARE(said, "read: " + reason + "\ndelete: " + reason);
        QVERIFY(QFileInfo::exists(at("outside/file")));
        QVERIFY(QFileInfo::exists(made_.path + "/other/file"));
        // Without it, the folder goes.
        QVERIFY(removeOne(own()).removed);
        QVERIFY(QFileInfo::exists(at("outside/file")));
#else
        QSKIP("Elsewhere a mount has a device number of its own.");
#endif
    }

    // Git deletes what is mounted in a worktree, and says nothing of it in an ignored folder.
    void aWorktreeWithAMountStays() {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        QVERIFY(write(repository_ + "/.gitignore", "build/\n"));
        QVERIFY(commitFile(repository_, "second"));
        QVERIFY(addRemote());
#ifdef Q_OS_MACOS
        // On the system's disk: macOS can refuse to mount an image on or from an external one.
        const QTemporaryDir disk("/private/tmp/faifocode-disks-XXXXXX");
        QVERIFY(disk.isValid());
        const QString worktree = disk.filePath("wt");
#else
        const QString worktree = at("elsewhere/wt");
#endif
        const QString inside = worktree + "/build/mount";
        QVERIFY(git(repository_, {"worktree", "add", "-q", "--detach", worktree}));
        QVERIFY(QDir().mkpath(inside));
        // Keeping local changes, and discarding them as the user can.
        const QStringList removal{QCoreApplication::applicationFilePath(), worktreeOnly,
                                  repository_, worktree};
        const QByteArray reason = "Another folder or disk is mounted at " + inside.toUtf8() + ".";
        QByteArray said;
#ifdef Q_OS_LINUX
        const QString file = at("outside/file");
        QVERIFY(write(file));
        const QStringList mounted{"--dev-bind", "/", "/", "--bind", at("outside"), inside, "--"};
        const QString bwrap = QStandardPaths::findExecutable("bwrap");
        if (bwrap.isEmpty() || !run(bwrap, mounted + QStringList{"true"}))
            QSKIP("A folder cannot be mounted here without an administrator.");
        QVERIFY(run(bwrap, mounted + removal, &said));
#else
        const QString image = disk.filePath("disk.dmg");
        const QString file = inside + "/file";
        if (!run("/usr/bin/hdiutil",
                 {"create", "-quiet", "-size", "8m", "-fs", "APFS", "-volname", "inside", image}) ||
            !run("/usr/bin/hdiutil",
                 {"attach", "-quiet", "-nobrowse", "-owners", "on", "-mountpoint", inside, image}))
            QSKIP("A disk image cannot be used here.");
        auto away = qScopeGuard(
            [&] { (void)run("/usr/bin/hdiutil", {"detach", "-quiet", "-force", inside}); });
        QVERIFY(write(file));
        QVERIFY(run(removal.first(), removal.mid(1), &said));
#endif
        QCOMPARE(said, "keep: " + reason + "\ndiscard: " + reason);
        QVERIFY(QFileInfo::exists(file));
        QVERIFY(QFileInfo::exists(worktree + "/second"));
#ifdef Q_OS_MACOS
        away.dismiss();
        QVERIFY(run("/usr/bin/hdiutil", {"detach", "-quiet", "-force", inside}));
#endif
        // Without it, the worktree goes.
        QCOMPARE(faifocode::git::removeLinkedWorktree(repository_, worktree, {},
                                                      faifocode::git::IgnoredFiles::Remove),
                 QString());
        QVERIFY(!QFileInfo::exists(worktree));
#else
        QSKIP("Mounts are not looked for here.");
#endif
    }

    // ---- Simulators -----------------------------------------------------------------------

    void onlyAShutDownSimulatorOfTheTaskGoes_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("reason"); // Empty: removed.
        const QString own = taskName + "-iPhone";
        QTest::newRow("shut down") << "Shutdown" << own << "" << "";
        QTest::newRow("booted") << "Booted" << own << "" << "not shut down";
        QTest::newRow("shutting down") << "Shutting Down" << own << "" << "not shut down";
        QTest::newRow("another name") << "Shutdown" << "iPhone 17" << "" << "does not start with";
        QTest::newRow("another task") << "Shutdown" << taskName + "0-x" << ""
                                      << "does not start with";
        QTest::newRow("already gone") << "Shutdown" << own << "gone" << "";
        QTest::newRow("folder without entry") << "Shutdown" << own << "unlisted"
                                              << "the list of simulators does not have it";
        QTest::newRow("list fails") << "Shutdown" << own << "fails" << "could not be listed";
        QTest::newRow("list is cut") << "Shutdown" << own << "cut" << "could not be listed";
        QTest::newRow("delete fails") << "Shutdown" << own << "stuck" << "could not delete";
        QTest::newRow("disk is away") << "Shutdown" << own << "away" << "not mounted";
    }
    void onlyAShutDownSimulatorOfTheTaskGoes() {
        QFETCH(QString, state);
        QFETCH(QString, name);
        QFETCH(QString, mode);
        QFETCH(QString, reason);
        const QString other = QStringLiteral("11111111-1111-2222-3333-0123456789AB");
        const auto list = [&](const bool withIt) {
            QJsonArray devices{
                QJsonObject{{"udid", other}, {"name", "Somebody's iPhone"}, {"state", "Shutdown"}}};
            if (withIt)
                devices.append(QJsonObject{{"udid", udid}, {"name", name}, {"state", state}});
            return QJsonDocument(QJsonObject{{"devices", QJsonObject{{"iOS-27", devices}}}})
                .toJson();
        };
        // The folder of the simulators is a link to another disk, as people with little space
        // set it up.
        QVERIFY(QDir().mkpath(at("disk/Devices/" + other)));
        QVERIFY(QFile::link(at("disk/Devices"), at("home/Devices")));
        machine_.simulators = at("home/Devices");
        const bool there = mode != "gone";
        if (there)
            QVERIFY(write(at("disk/Devices/" + udid + "/device.plist")));
        if (mode == "away")
            QVERIFY(QDir().rename(at("disk"), at("disk-away")));
        const bool listed = there && mode != "unlisted";
        QVERIFY(write(at("list.json"), mode == "cut" ? list(true).first(20) : list(listed)));
        QVERIFY(write(at("after.json"), list(false)));
        QVERIFY(write(at("simctl.sh"), QStringLiteral("cd '%1' || exit 1\n"
                                                      "echo \"$*\" >> calls\n"
                                                      "case \"$1\" in\n"
                                                      "list) %2 cat list.json ;;\n"
                                                      "delete) %3 cp after.json list.json &&\n"
                                                      "  rm -r \"disk/Devices/$2\" ;;\n"
                                                      "esac\n")
                                           .arg(root_, mode == "fails" ? "exit 3;" : "",
                                                mode == "stuck" ? "exit 4;" : "")
                                           .toUtf8()));
        machine_.simctl = {"/bin/sh", at("simctl.sh")};
        const Place simulator{.id = "W-4",
                              .kind = "simulator",
                              .path = udid,
                              .identity = {},
                              .marker = {},
                              .trash = {},
                              .resume = false,
                              .keepUntilMs = 0};
        const Outcome outcome = removeOne(simulator);
        QCOMPARE(outcome.removed, reason.isEmpty());
        QVERIFY2(outcome.reason.contains(reason), qPrintable(outcome.reason));
        QFile calls(at("calls"));
        const QByteArray made = calls.open(QIODevice::ReadOnly) ? calls.readAll() : QByteArray{};
        QCOMPARE(made.contains("delete"), (reason.isEmpty() && there) || mode == "stuck");
        if (made.contains("delete"))
            QVERIFY(made.contains("delete " + udid.toUtf8() + "\n"));
        if (mode != "away")
            QVERIFY(QFileInfo::exists(at("disk/Devices/" + other)));
    }

    // It is not even looked at: simctl is not asked.
    void aSimulatorOthersUseStays() {
        machine_.simulators = at("home/Devices");
        QVERIFY(write(at("home/Devices/" + udid + "/device.plist")));
        QVERIFY(write(at("simctl.sh"), "touch '" + at("called").toUtf8() + "'\n"));
        machine_.simctl = {"/bin/sh", at("simctl.sh")};
        Request asked = request({place(udid.toLower(), "simulator")});
        asked.keptSimulators.insert(udid, "T-8 also uses it and is not done.");
        const Outcome outcome = remove(asked).constFirst();
        QVERIFY(!outcome.removed);
        QCOMPARE(outcome.reason, QStringLiteral("T-8 also uses it and is not done."));
        QVERIFY(!QFileInfo::exists(at("called")));
    }

    void withoutSimctlASimulatorStays() {
        Place simulator = place(udid, "simulator");
        QVERIFY(!removeOne(simulator).removed);
        QVERIFY2(removeOne(simulator).reason.contains("macOS only"),
                 qPrintable(removeOne(simulator).reason));
    }
};

int main(int argc, char** argv) {
    // A copy of this program that only stays, for the test of a program run from the folder.
    if (argc == 3 && std::strcmp(argv[1], snooze) == 0) {
        std::puts("ready");
        std::fflush(stdout);
        QThread::sleep(std::strtoul(argv[2], nullptr, 10));
        return 0;
    }
    QCoreApplication application(argc, argv);
    // And one that deletes a folder where the test cannot be: beside a mount of its own.
    if (argc == 3 && std::strcmp(argv[1], deleteOnly) == 0) {
        const QString folder = application.arguments().constLast();
        std::printf("read: %s\n", qPrintable(task_places::contentsOf(folder).error));
        std::printf("delete: %s\n", qPrintable(task_places::deleteTree(folder)));
        return 0;
    }
    if (argc == 4 && std::strcmp(argv[1], worktreeOnly) == 0) {
        using namespace faifocode::git;
        const QString repository = application.arguments().at(2);
        const QString worktree = application.arguments().at(3);
        const auto removal = [&](const LocalChanges changes) {
            return removeLinkedWorktree(repository, worktree, {}, IgnoredFiles::Remove, {},
                                        changes);
        };
        std::printf("keep: %s\n", qPrintable(removal(LocalChanges::Keep)));
        std::printf("discard: %s\n", qPrintable(removal(LocalChanges::Discard)));
        return 0;
    }
    TaskPlaceTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "TaskPlaceTest.moc"

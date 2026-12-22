// A repository reached through a folder link is the same repository. The link is an NTFS
// junction on Windows, which needs no administrator rights, and a symbolic link elsewhere.
#include "SidebarRepository.h"
#include "TestSymlink.h"
#include "core/PathLinks.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using faifocode::discoverSidebarRepository;
using faifocode::followJunctions;
using faifocode::sidebarRepositoryKey;
using namespace faifocode::daemon;

namespace {

QJsonObject command(const QString& type, const QJsonObject& payload = {}) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"sent_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"payload", payload}};
}

QJsonObject deferred(SessionHost& host, const QJsonObject& request) {
    const auto result = std::make_shared<QJsonObject>();
    host.handleCommandDeferred(request, QStringLiteral("admin"),
                               [result](const auto& reply) { *result = reply; });
    if (result->isEmpty())
        QTest::qWaitFor([&] { return !result->isEmpty(); }, 30'000);
    return *result;
}

QJsonObject worktreeListing(SessionHost& host, const LocalJournal& journal) {
    const auto session = journal.sessions().value(0);
    auto request = command(QStringLiteral("session.worktrees"));
    request.insert("session_id", session.id);
    request.insert("session_generation", session.generation);
    return deferred(host, request);
}

bool git(const QString& path, const QStringList& arguments) {
    return QProcess::execute(QStringLiteral("git"),
                             QStringList{"-C", path, "-c", "user.name=Fixture", "-c",
                                         "user.email=fixture@example.invalid", "-c",
                                         "commit.gpgsign=false"} +
                                 arguments) == 0;
}

} // namespace

class SidebarRepositoryJunctionTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        // The long name, past any link: /var on macOS, a short name on a Windows runner.
        root_ = faifocode::path_links::resolvedPath(directory_->path());
        QVERIFY(!root_.isEmpty());
        QVERIFY(QDir(root_).mkpath(QStringLiteral("real/repo/.git")));
        QVERIFY(QDir(root_).mkpath(QStringLiteral("real/repo/nested")));
        repository_ = root_ + QStringLiteral("/real/repo");
    }

    void cleanup() {
        // Removes the links themselves, never what they lead to.
        QVERIFY(faifocode::path_links::removeRecursively(root_));
        directory_.reset();
    }

    void linkToARepository() {
        const auto moved = link(QStringLiteral("moved"), repository_);
        QCOMPARE(sidebarRepositoryKey(repository_), repository_);
        QCOMPARE(sidebarRepositoryKey(moved), repository_);
        QCOMPARE(sidebarRepositoryKey(moved + QStringLiteral("/nested")), repository_);
        QCOMPARE(discoverSidebarRepository(moved), std::optional<QString>(repository_));
    }

    void linkAboveARepository() {
        const auto moved = link(QStringLiteral("moved"), root_ + QStringLiteral("/real"));
        QCOMPARE(sidebarRepositoryKey(moved + QStringLiteral("/repo")), repository_);
    }

    void linkIntoASubdirectory() {
        const auto nested = link(QStringLiteral("nested"), repository_ + QStringLiteral("/nested"));
        QCOMPARE(sidebarRepositoryKey(nested), repository_);
    }

    void linkToAnotherLink() {
        const auto first = link(QStringLiteral("first"), repository_);
        const auto second = link(QStringLiteral("second"), first);
        QCOMPARE(sidebarRepositoryKey(second), repository_);
    }

    void plainDirectoryThroughALink() {
        const auto real = root_ + QStringLiteral("/real/plain");
        QVERIFY(QDir().mkpath(real));
        const auto moved = link(QStringLiteral("moved"), real);
        QCOMPARE(sidebarRepositoryKey(moved), real);
    }

    void linkedWorktreeWhoseMetadataPathHasALink() {
        const auto moved = link(QStringLiteral("moved"), repository_);
        const auto metadata = repository_ + QStringLiteral("/.git/worktrees/feature");
        const auto checkout = root_ + QStringLiteral("/feature");
        QVERIFY(QDir().mkpath(metadata));
        QVERIFY(QDir().mkpath(checkout));
        write(metadata + QStringLiteral("/commondir"), "../..\n");
        // Written before the repository moved, so it still names the old path.
        write(checkout + QStringLiteral("/.git"),
              "gitdir: " + (moved + QStringLiteral("/.git/worktrees/feature")).toUtf8() + '\n');
        QCOMPARE(sidebarRepositoryKey(checkout), repository_);
    }

    void removedCheckoutBehindALink() {
        const auto moved = link(QStringLiteral("moved"), root_ + QStringLiteral("/real"));
        const auto gone = moved + QStringLiteral("/gone");
#ifdef Q_OS_WIN
        QCOMPARE(sidebarRepositoryKey(gone), root_ + QStringLiteral("/real/gone"));
#else
        QCOMPARE(sidebarRepositoryKey(gone), gone);
#endif
    }

    // Broken and cyclic links must come back at once, spelled as written.
    void brokenAndCyclicLinks() {
        const auto target = root_ + QStringLiteral("/gone");
        QVERIFY(QDir().mkpath(target));
        const auto broken = link(QStringLiteral("broken"), target);
        QVERIFY(QDir().rmdir(target));

        const auto other = root_ + QStringLiteral("/other");
        QVERIFY(QDir().mkpath(other));
        const auto first = link(QStringLiteral("cycleA"), other);
        QVERIFY(QDir().rmdir(other));
        link(QStringLiteral("other"), first);

        for (const auto& path : {broken, first, first + QStringLiteral("/child")}) {
            QCOMPARE(followJunctions(path), path);
            QCOMPARE(sidebarRepositoryKey(path), path);
            const auto found = discoverSidebarRepository(path);
            QVERIFY(!found || found->isEmpty());
        }
    }

    // Nothing to follow leaves every spelling as written, and a server is never asked.
    void pathsWithoutALinkKeepTheirSpelling() {
        const QStringList paths{repository_,
                                repository_.toUpper(),
                                repository_ + QStringLiteral("/missing/child"),
                                QStringLiteral("//server.invalid/share/repo"),
                                QStringLiteral("Z:/not/here"),
                                QStringLiteral("relative/path"),
                                QString{}};
        for (const auto& path : paths)
            QCOMPARE(followJunctions(path), path);
    }

    // Stored before the repository moved, under the path that is now a link.
    void storedPathsMergeInOrder() {
        const auto moved = link(QStringLiteral("moved"), repository_);
        const auto other = root_ + QStringLiteral("/real");
#ifdef Q_OS_WIN
        QCOMPARE(followJunctions(QStringList({moved, other, repository_})),
                 QStringList({repository_, other}));
#else
        QCOMPARE(followJunctions(QStringList({moved, other, moved})), QStringList({moved, other}));
#endif
    }

    // Saved before a folder above the repository moved, in a case the disk no longer has.
    void savedPathInAnotherCaseTakesTheCaseOnDisk() {
#ifndef Q_OS_WIN
        QSKIP("A symbolic link is already resolved by canonicalFilePath().");
#endif
        link(QStringLiteral("moved"), root_ + QStringLiteral("/real"));
        const auto saved = root_ + QStringLiteral("/moved/REPO");
        QCOMPARE(followJunctions(saved), repository_);
        QCOMPARE(followJunctions(saved + QStringLiteral("/Missing/child")),
                 repository_ + QStringLiteral("/Missing/child"));
        QCOMPARE(followJunctions(QStringList{saved, repository_}), QStringList{repository_});
        // A junction whose target was typed in another case.
        const auto shouted = link(QStringLiteral("shouted"), root_ + QStringLiteral("/REAL/Repo"));
        QCOMPARE(followJunctions(shouted), repository_);
    }

    void shortNamesStayAsWritten() {
#ifndef Q_OS_WIN
        QSKIP("Short 8.3 names are a Windows feature.");
#else
        const auto parent = root_ + QStringLiteral("/real/a long folder name");
        QVERIFY(QDir().mkpath(parent + QStringLiteral("/Repo")));
        wchar_t buffer[MAX_PATH] = {};
        const auto native = QDir::toNativeSeparators(parent).toStdWString();
        const DWORD length = GetShortPathNameW(native.c_str(), buffer, MAX_PATH);
        QVERIFY(length > 0 && length < MAX_PATH);
        const auto shortName =
            QDir::fromNativeSeparators(QString::fromWCharArray(buffer, length)).section(u'/', -1);
        if (shortName == QStringLiteral("a long folder name"))
            QSKIP("This volume does not create short names.");
        const auto written = root_ + QStringLiteral("/real/") + shortName;
        const auto moved = link(QStringLiteral("short"), written);
        QCOMPARE(followJunctions(moved + QStringLiteral("/REPO")),
                 written + QStringLiteral("/Repo"));
#endif
    }

    void removedRepositorySavedInAnotherCaseStaysRemovedUntilRestored() {
#ifndef Q_OS_WIN
        QSKIP("A symbolic link is already resolved by canonicalFilePath().");
#endif
        link(QStringLiteral("moved"), root_ + QStringLiteral("/real"));
        LocalJournal journal(root_ + QStringLiteral("/journal.sqlite3"));
        QVERIFY(journal.rememberWorktree(repository_));
        QVERIFY(journal.forgetWorkspaceRepository(root_ + QStringLiteral("/moved/REPO"), {}));
        CodexAdapter adapter(QStringLiteral("/nonexistent/faifocode-test-codex"));
        SessionHost host(&journal, &adapter);

        const auto hidden = host.handleCommand(command("workspace.list"), "admin");
        QCOMPARE(hidden.value("removed_repositories").toArray(), QJsonArray{repository_});
        QVERIFY(hidden.value("workspaces").toArray().isEmpty());
        QVERIFY(host.handleCommand(command("workspace.repository.restore", {{"path", repository_}}),
                                   "admin")
                    .value("ok")
                    .toBool());
        const auto shown = host.handleCommand(command("workspace.list"), "admin");
        QVERIFY(shown.value("removed_repositories").toArray().isEmpty());
        QCOMPARE(shown.value("workspaces").toArray().size(), 1);
    }

    // The junction is the Git directory itself: the repository stays the folder that holds it.
    void linkedGitDirectoryKeepsOneRepository() {
#ifndef Q_OS_WIN
        QSKIP("canonicalFilePath() already resolves a symbolic link, and that is unchanged.");
#endif
        const auto repository = commitRepository(QStringLiteral("real/checkout"));
        QVERIFY(!repository.isEmpty());
        const auto linked = root_ + QStringLiteral("/real/linked");
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "side", linked}));
        const auto metadata = root_ + QStringLiteral("/real/metadata");
        QVERIFY(QDir().rename(repository + QStringLiteral("/.git"), metadata));
        link(QStringLiteral("real/checkout/.git"), metadata);

        QCOMPARE(sidebarRepositoryKey(repository), repository);
        QCOMPARE(sidebarRepositoryKey(linked), repository);

        LocalJournal journal(root_ + QStringLiteral("/journal.sqlite3"));
        QVERIFY(journal.upsertSession(conversation(linked)));
        QVERIFY(journal.rememberWorktree(linked));
        QVERIFY(journal.rememberWorktreeRepository(linked, repository));
        CodexAdapter adapter(QStringLiteral("/nonexistent/faifocode-test-codex"));
        SessionHost host(&journal, &adapter);
        const auto page = worktreeListing(host, journal);
        QVERIFY2(page.value("ok").toBool(), qPrintable(page.value("error_message").toString()));
        QCOMPARE(page.value("repository_path").toString(), repository);
        QStringList listed;
        QString main;
        for (const auto& value : page.value("worktrees").toArray()) {
            const auto entry = value.toObject();
            listed.append(entry.value("worktree_path").toString());
            if (entry.value("main").toBool())
                main = listed.last();
        }
        listed.sort();
        QCOMPARE(listed, (QStringList{repository, linked}));
        QCOMPARE(main, repository);
    }

    // Saved paths are followed when they are read; looking at the list must not rewrite them.
    void listingWorktreesLeavesSavedRepositoryPaths() {
#ifndef Q_OS_WIN
        QSKIP("A symbolic link is already resolved by canonicalFilePath().");
#endif
        const auto repository = commitRepository(QStringLiteral("real/checkout"));
        QVERIFY(!repository.isEmpty());
        const auto linked = root_ + QStringLiteral("/real/linked");
        QVERIFY(git(repository, {"worktree", "add", "-q", "-b", "side", linked}));
        const auto moved = link(QStringLiteral("moved"), repository);

        LocalJournal journal(root_ + QStringLiteral("/journal.sqlite3"));
        QVERIFY(journal.upsertSession(conversation(moved)));
        for (const auto& path : {moved, linked}) {
            QVERIFY(journal.rememberWorktree(path));
            QVERIFY(journal.rememberWorktreeRepository(path, moved));
        }
        CodexAdapter adapter(QStringLiteral("/nonexistent/faifocode-test-codex"));
        SessionHost host(&journal, &adapter);
        const auto page = worktreeListing(host, journal);
        QVERIFY2(page.value("ok").toBool(), qPrintable(page.value("error_message").toString()));
        QCOMPARE(page.value("repository_path").toString(), repository);
        QCOMPARE(journal.worktreeRepositories().value(moved), moved);
        QCOMPARE(journal.worktreeRepositories().value(linked), moved);
    }

    void removingThroughALinkKeepsTheFolder() {
#ifndef Q_OS_WIN
        QSKIP("A symbolic link is already resolved by canonicalFilePath().");
#endif
        const auto repository = root_ + QStringLiteral("/real/checkout");
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(git(repository, {"init", "-q", "-b", "main"}));
        write(repository + QStringLiteral("/keep.txt"), "keep");
        QVERIFY(git(repository, {"add", "keep.txt"}));
        QVERIFY(git(repository, {"commit", "-qm", "Initial"}));
        const auto moved = link(QStringLiteral("moved"), repository);

        LocalJournal journal(root_ + QStringLiteral("/journal.sqlite3"));
        StoredSession session;
        session.id = QStringLiteral("old-conversation");
        session.worktreePath = moved;
        session.sidebarRepository = moved;
        session.adapter = QStringLiteral("codex");
        session.state = QStringLiteral("ready");
        QVERIFY(journal.upsertSession(session));
        QVERIFY(journal.rememberWorktree(moved));
        QVERIFY(journal.rememberWorktreeRepository(moved, moved));
        CodexAdapter adapter(QStringLiteral("/nonexistent/faifocode-test-codex"));
        SessionHost host(&journal, &adapter);

        const auto preview = command("workspace.repository.preview", {{"path", repository}});
        const auto plan = deferred(host, preview);
        QVERIFY2(plan.value("ok").toBool(), qPrintable(plan.value("error_message").toString()));
        QCOMPARE(plan.value("conversation_count").toInt(), 1);
        QVERIFY(plan.value("remove_worktrees").toArray().isEmpty());
        const auto removed =
            deferred(host, command("workspace.repository.remove",
                                   {{"path", repository}, {"plan", plan.value("plan")}}));
        QVERIFY2(removed.value("ok").toBool(),
                 qPrintable(removed.value("error_message").toString()));

        QVERIFY(journal.sessions().isEmpty());
        QVERIFY(QFileInfo(repository + QStringLiteral("/keep.txt")).isFile());
        QVERIFY(QFileInfo(repository + QStringLiteral("/.git")).isDir());
        QVERIFY(faifocode::path_links::isLink(moved));
        const auto catalog = host.handleCommand(command("workspace.list"), "admin");
        QCOMPARE(catalog.value("removed_repositories").toArray(), QJsonArray{repository});
        QVERIFY(catalog.value("workspaces").toArray().isEmpty());
    }

    void removedRepositoryStoredThroughALinkStaysRemovedUntilRestored() {
#ifndef Q_OS_WIN
        QSKIP("A symbolic link is already resolved by canonicalFilePath().");
#endif
        const auto moved = link(QStringLiteral("moved"), repository_);
        LocalJournal journal(root_ + QStringLiteral("/journal.sqlite3"));
        QVERIFY(journal.rememberWorktree(repository_));
        QVERIFY(journal.forgetWorkspaceRepository(moved, {}));
        CodexAdapter adapter(QStringLiteral("/nonexistent/faifocode-test-codex"));
        SessionHost host(&journal, &adapter);

        const auto hidden = host.handleCommand(command("workspace.list"), "admin");
        QCOMPARE(hidden.value("removed_repositories").toArray(), QJsonArray{repository_});
        QVERIFY(hidden.value("workspaces").toArray().isEmpty());
        QVERIFY(
            host.handleCommand(command("workspace.repository.restore", {{"path", moved}}), "admin")
                .value("ok")
                .toBool());
        const auto shown = host.handleCommand(command("workspace.list"), "admin");
        QVERIFY(shown.value("removed_repositories").toArray().isEmpty());
        QCOMPARE(shown.value("workspaces").toArray().size(), 1);
    }

  private:
    // A repository with one commit at root_/name; empty if Git failed.
    QString commitRepository(const QString& name) {
        const auto repository = root_ + u'/' + name;
        QFile file(repository + QStringLiteral("/keep.txt"));
        if (!QDir().mkpath(repository) || !git(repository, {"init", "-q", "-b", "main"}) ||
            !file.open(QIODevice::WriteOnly) || file.write("keep") != 4)
            return {};
        file.close();
        const bool committed =
            git(repository, {"add", "keep.txt"}) && git(repository, {"commit", "-qm", "Initial"});
        return committed ? repository : QString{};
    }

    static StoredSession conversation(const QString& checkout) {
        StoredSession session;
        session.id = QStringLiteral("old-conversation");
        session.worktreePath = checkout;
        session.adapter = QStringLiteral("codex");
        session.state = QStringLiteral("ready");
        return session;
    }

    QString link(const QString& name, const QString& target) {
        const auto path = root_ + u'/' + name;
        const auto error = faifocode::test::createFolderLink(target, path);
        if (!error.isEmpty())
            qFatal("%s", qUtf8Printable(error));
        return path;
    }

    static void write(const QString& path, const QByteArray& contents) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), contents.size());
    }

    std::unique_ptr<QTemporaryDir> directory_;
    QString root_;
    QString repository_;
};

QTEST_GUILESS_MAIN(SidebarRepositoryJunctionTest)

#include "SidebarRepositoryJunctionTest.moc"

// The checks FaifoEngine makes on its own run no program a repository names. Two of them keep
// its filters on purpose (core/GitInspection.h): is a worktree clean, and what does a reviewer
// get to see. Scripted fake providers only.
#include "AgentTestFixture.h"
#include "GitCommand.h"
#include "LinkedWorktreeRemoval.h"
#include "PlantedGit.h"
#include "TestPaths.h"
#include "agents/AgentBroker.h"
#include "agents/ReviewIntegrity.h"
#include "cloud/WorktreeBranches.h"
#include "runtime/ManagedTaskWorktree.h"
#include "runtime/TaskPlaceContents.h"
#include "runtime/TeamGit.h"
#include "setup/SetupGit.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QStandardPaths>
#include <QtTest>

using namespace faifocode::daemon;
using namespace agent_test;
using faifocode::test::PlantedGit;

namespace {

// The object id Git would give `content`; the test repositories use SHA-1.
QString blobId(const QByteArray& content) {
    return QString::fromLatin1(
        QCryptographicHash::hash("blob " + QByteArray::number(content.size()) + '\0' + content,
                                 QCryptographicHash::Sha1)
            .toHex());
}

bool hasObject(const QString& root, const QString& id) {
    return PlantedGit::git(root, {"cat-file", "-e", id});
}

QString trimmed(const QByteArray& output) { return QString::fromUtf8(output).trimmed(); }

// Which of the repository's programs, other than its filters, ran.
QStringList blockedOnesThatRan(const PlantedGit& planted) {
    QStringList names = planted.ran();
    names.removeAll(QStringLiteral("clean"));
    names.removeAll(QStringLiteral("smudge"));
    return names;
}

// A repository whose filter stores something else than its files have, with every other kind of
// program planted too, and a fresh worktree of it.
bool createFilteredWorktree(const PlantedGit& planted, const QString& root,
                            const QString& worktree) {
    if (!PlantedGit::createRepository(root) || !planted.plantStoringFilter(root) ||
        !PlantedGit::git(root, {"add", "--renormalize", "."}) ||
        !PlantedGit::git(root, {"commit", "-q", "-m", "filtered"}))
        return false;
    for (const char* kind : {"fsmonitor", "textconv", "diff-driver", "external-diff", "hook"})
        if (!planted.plant(root, QString::fromLatin1(kind)))
            return false;
    if (!PlantedGit::git(root, {"worktree", "add", "-q", "-b", "task", worktree}))
        return false;
    planted.forget();
    return true;
}

} // namespace

class GitInspectionCallersTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
#if defined(Q_OS_WIN)
        QSKIP("The planted programs are shell scripts.");
#endif
        QStandardPaths::setTestModeEnabled(true);
        PlantedGit::isolate();
    }

    void aTeamsDiffRunsNoProgramTheRepositoryNames_data() {
        QTest::addColumn<QString>("kind");
        for (const QString& kind : PlantedGit::kinds())
            QTest::newRow(qPrintable(kind)) << kind;
    }
    void aTeamsDiffRunsNoProgramTheRepositoryNames() {
        QFETCH(QString, kind);
        PlantedGit planted;
        const QString root = planted.path("harbor");
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(PlantedGit::change(root));
        QVERIFY(planted.plant(root, kind));
        PlantedGit::output(root, {"status", "--porcelain"});
        PlantedGit::output(root, {"diff"});
        QCOMPARE(planted.ran(), QStringList{kind});
        planted.forget();
        QVERIFY(PlantedGit::touch(root, 2));

        const auto status = team_git::inspect(root, {"status", "--porcelain"});
        const auto diff = team_git::inspect(root, {"diff"});
        QCOMPARE(planted.ran(), QStringList());
        QVERIFY(status && status->contains(" M edited.txt"));
        QVERIFY(diff && diff->contains("+two"));

        // `output` is unchanged: the team's own actions keep the repository's programs.
        (void)team_git::output(root, {"status", "--porcelain"});
        (void)team_git::output(root, {"diff"});
        QCOMPARE(planted.ran(), QStringList{kind});
    }

    void aFreshWorktreeOfAFilteredRepositoryIsClean() {
        PlantedGit planted;
        const QString root = planted.path("harbor");
        const QString worktree = planted.path("task");
        QVERIFY(createFilteredWorktree(planted, root, worktree));
        const QString head = trimmed(PlantedGit::output(worktree, {"rev-parse", "HEAD"}));

        QCOMPARE(team_git::hasUncommittedWork(worktree), std::optional<bool>(false));
        QVERIFY(setup::untouchedSince(worktree, head));
        // Refused for another reason than changes: nothing here is on a remote branch.
        faifocode::git::ProcessFolders nothingRuns;
        nothingRuns.readable = true;
        const QString refusal = faifocode::git::linkedWorktreeRefusal(
            worktree, faifocode::git::IgnoredFiles::Keep, nothingRuns);
        QVERIFY2(!refusal.contains("uncommitted", Qt::CaseInsensitive), qPrintable(refusal));
        const auto placeRefusal = [&] {
            return task_places::repositoryRefusal(worktree, false, worktree, head);
        };
        QCOMPARE(placeRefusal(), QString());
        std::optional<review_integrity::Snapshot> before;
        review_integrity::capture(this, {.worktree = worktree},
                                  [&](const auto& snapshot) { before = snapshot; });
        QTRY_VERIFY_WITH_TIMEOUT(before, 20000);
        QCOMPARE(
            before->statusHash,
            QString::fromLatin1(QCryptographicHash::hash({}, QCryptographicHash::Sha256).toHex()));
        QCOMPARE(blockedOnesThatRan(planted), QStringList());

        // An edit is still seen.
        QVERIFY(PlantedGit::write(worktree + "/edited.txt", "two\n"));
        QCOMPARE(team_git::hasUncommittedWork(worktree), std::optional<bool>(true));
        QVERIFY(!setup::untouchedSince(worktree, head));
        QVERIFY(placeRefusal().contains("uncommitted"));
        QCOMPARE(blockedOnesThatRan(planted), QStringList());
    }

    void theCleanupsGitRunsNoProgramTheRepositoryNames_data() {
        QTest::addColumn<QString>("kind");
        for (const QString& kind : PlantedGit::kinds())
            QTest::newRow(qPrintable(kind)) << kind;
    }
    void theCleanupsGitRunsNoProgramTheRepositoryNames() {
        QFETCH(QString, kind);
        PlantedGit planted;
        const QString root = planted.path("harbor");
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(PlantedGit::change(root));
        QVERIFY(planted.plant(root, kind));
        planted.forget();
        QVERIFY(PlantedGit::touch(root, 2));

        const auto status = faifocode::git::runGit(root, {"status", "--porcelain"});
        const auto diff = faifocode::git::runGit(root, {"diff"});
        QCOMPARE(planted.ran(), QStringList());
        QVERIFY2(status.output.contains(" M edited.txt"), qPrintable(status.error));
        QVERIFY2(diff.output.contains("+two"), qPrintable(diff.error));
    }

    void aTeamsDiffRunsNothingInsideASubmodule() {
        PlantedGit planted;
        const QString root = planted.path("harbor");
        const QString module = root + "/module";
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(planted.createSubmodule(root));
        QVERIFY(PlantedGit::git(module, {"commit", "-q", "-a", "-m", "next"}));
        QVERIFY(PlantedGit::git(module, {"config", "diff.planted.command",
                                         planted.program("submodule-diff", "exit 0\n")}));
        QVERIFY(PlantedGit::git(root, {"config", "diff.submodule", "diff"}));
        planted.forget();
        PlantedGit::output(root, {"diff", "HEAD"});
        QVERIFY(planted.ran().contains("submodule-diff"));
        planted.forget();

        for (const QStringList& arguments :
             {QStringList{"diff", "HEAD"}, QStringList{"diff-index", "-p", "HEAD"}}) {
            const auto diff = team_git::inspect(root, arguments);
            QCOMPARE(planted.ran(), QStringList());
            QVERIFY(diff && diff->contains("+Subproject commit"));
        }
    }

    // What a phone or another computer reads, and the facts read for a worktree's setup.
    void readingAPartialCloneStartsNoDownload() {
        PlantedGit planted;
        const QString root = planted.path("partial");
        QVERIFY(planted.createPartialClone(root));
        QVERIFY(planted.fetchWithProgram(root));
        planted.forget();
        PlantedGit::output(root, {"cat-file", "blob", "HEAD:edited.txt"});
        QCOMPARE(planted.ran(), QStringList{"remote"});
        planted.forget();

        const WorkspaceFileScope scope{"owner",      "workspace", "machine",
                                       "repository", "worktree",  root};
        const ReadOnlyWorkspaceFiles files(scope);
        const QString revision = files.revision();
        QVERIFY(!revision.isEmpty());
        const QJsonObject diff = files.diff({{"owner_subject_id", "owner"},
                                             {"workspace_id", "workspace"},
                                             {"machine_id", "machine"},
                                             {"repository_id", "repository"},
                                             {"worktree_id", "worktree"},
                                             {"revision", revision},
                                             {"path", "edited.txt"}});
        QCOMPARE(planted.ran(), QStringList());
        QVERIFY2(!diff.value("ok").toBool(), qPrintable(text(diff)));
        QVERIFY(!setup::runSetupGit(root, {"cat-file", "blob", "HEAD:edited.txt"}));
        QCOMPARE(planted.ran(), QStringList());
    }

    // The user asked for this worktree, so a partial clone may fetch what it needs.
    void aWorktreeOfAPartialCloneGetsItsFiles() {
        PlantedGit planted;
        const QString root = planted.path("partial");
        QVERIFY(planted.createPartialClone(root));
        QVERIFY(PlantedGit::git(
            root, {"config", "remote.origin.url", "file://" + planted.path("partial-source")}));
        const AddedWorktree added = addWorktree(root, "next", "main");
        QVERIFY2(!added.path.isEmpty(), qPrintable(added.message));
        QCOMPARE(PlantedGit::output(added.path, {"show", "HEAD:edited.txt"}), QByteArray("one\n"));
        QVERIFY(QFile::exists(added.path + "/edited.txt"));
    }

    void aFinishedJobsUntouchedWorktreeIsRemoved() {
        PlantedGit planted;
        const QString root = planted.path("harbor");
        QVERIFY(createFilteredWorktree(planted, root, planted.path("task")));
        const auto created = agent_worktree::create(root, "Look around", "0123456789ab");
        QVERIFY2(created.error.isEmpty(), qPrintable(created.error));
        QVERIFY(agent_worktree::settle(created.worktree).removed);
    }

    void aCleanCheckCountsWorkInsideSubmodules() {
        PlantedGit planted;
        const QString root = planted.path("harbor");
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(planted.createSubmodule(root));
        QCOMPARE(team_git::hasUncommittedWork(root), std::optional<bool>(true));
        const auto shown = team_git::inspect(root, {"status", "--porcelain"});
        QVERIFY(shown);
        QCOMPARE(*shown, QString());
    }

    void aReviewSeesAChangeMadeAsTheIndexWasWritten_data() {
        QTest::addColumn<bool>("indexRemoved");
        QTest::newRow("index copied") << false;
        QTest::newRow("no index yet") << true;
    }
    // A same-size edit that leaves the file's mtime as the index recorded it, in the moment the
    // index was written: only the index file's own time tells Git to read the file again.
    void aReviewSeesAChangeMadeAsTheIndexWasWritten() {
        QFETCH(bool, indexRemoved);
        const QDateTime moment = QDateTime::fromSecsSinceEpoch(1700000000);
        const auto setMoment = [&moment](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadWrite) &&
                   file.setFileTime(moment, QFileDevice::FileModificationTime);
        };
        PlantedGit planted;
        const QString root = planted.path("harbor");
        QVERIFY(PlantedGit::createRepository(root));
        // Without this, the change time (which no test can set) would also show the edit.
        QVERIFY(PlantedGit::git(root, {"config", "core.checkStat", "minimal"}));
        const QString racy = root + "/racy.txt";
        QVERIFY(PlantedGit::write(racy, "one\n"));
        QVERIFY(setMoment(racy));
        QVERIFY(PlantedGit::git(root, {"add", "racy.txt"}));
        QVERIFY(PlantedGit::git(root, {"commit", "-q", "-m", "racy"}));
        const QString index = root + "/.git/index";

        Fixture fixture;
        QVERIFY(fixture.open());
        const QString working = fixture.start("claude", "working", {}, root);
        const QString reviewer = fixture.start("claude", "reviewer", {}, root);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(working, "turn.completed"), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(reviewer, "turn.completed"), 1, 5000);
        QVERIFY(setMoment(index));
        const QJsonObject set = fixture.host->handleCommand(
            request("session.reviewer.set", {{"reviewer_session_id", reviewer}}, working, 1),
            "desktop-test");
        QVERIFY2(set.value("ok").toBool(), qPrintable(text(set)));
        const auto* broker = fixture.host->findChild<AgentBroker*>();
        QVERIFY(broker);
        QTRY_VERIFY_WITH_TIMEOUT(!broker->reviewBaselineForTest(working).isEmpty(), 20000);

        QVERIFY(PlantedGit::write(racy, "two\n"));
        QVERIFY(setMoment(racy));
        if (indexRemoved)
            QVERIFY(QFile::remove(index));
        else
            QVERIFY(setMoment(index));
        const auto indexBytes = [&index] {
            QFile file(index);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray before = indexBytes();

        QVERIFY(!fixture.start("claude", "Edit it", working, root).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(reviewer, "turn.completed"), 2, 10000);
        const QString body = fixture.payloads(reviewer, "user.message")
                                 .last()
                                 .value("agent_messages")
                                 .toArray()
                                 .first()
                                 .toObject()
                                 .value("body")
                                 .toString();
        QVERIFY2(body.contains("Changed files: racy.txt\n"), qPrintable(body));
        QVERIFY2(body.contains("+two"), qPrintable(body));
        QCOMPARE(indexBytes(), before);
        QCOMPARE(QFile::exists(index), !indexRemoved);
        if (!indexRemoved)
            QCOMPARE(QFileInfo(index).lastModified(), moment);
    }

    void aReviewerSeesOnlyWhatChangedInAFilteredWorktree() {
        PlantedGit planted;
        const QString root = planted.path("harbor");
        const QString worktree = planted.path("task");
        QVERIFY(createFilteredWorktree(planted, root, worktree));

        Fixture fixture;
        QVERIFY(fixture.open());
        const QString working = fixture.start("claude", "working", {}, worktree);
        const QString reviewer = fixture.start("claude", "reviewer", {}, worktree);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(working, "turn.completed"), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(reviewer, "turn.completed"), 1, 5000);
        planted.forget();
        const QJsonObject set = fixture.host->handleCommand(
            request("session.reviewer.set", {{"reviewer_session_id", reviewer}}, working, 1),
            "desktop-test");
        QVERIFY2(set.value("ok").toBool(), qPrintable(text(set)));
        const auto* broker = fixture.host->findChild<AgentBroker*>();
        QVERIFY(broker);
        QTRY_VERIFY_WITH_TIMEOUT(!broker->reviewBaselineForTest(working).isEmpty(), 20000);
        QVERIFY(PlantedGit::write(worktree + "/edited.txt", "two\n"));
        QVERIFY(PlantedGit::write(worktree + "/added.txt", "fresh\n"));
        QVERIFY(PlantedGit::touch(worktree, 3));
        QVERIFY(!fixture.start("claude", "Edit it", working, worktree).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(reviewer, "turn.completed"), 2, 10000);
        const QString body = fixture.payloads(reviewer, "user.message")
                                 .last()
                                 .value("agent_messages")
                                 .toArray()
                                 .first()
                                 .toObject()
                                 .value("body")
                                 .toString();
        QVERIFY2(body.contains("Changed files: added.txt (added), edited.txt\n"), qPrintable(body));
        // The stored form, as in any diff of this repository, not the converted one.
        QVERIFY2(body.contains("+TWO"), qPrintable(body));
        QCOMPARE(blockedOnesThatRan(planted), QStringList());

        // The snapshot kept the filter, so no file went into the repository as it is on disk.
        QVERIFY(hasObject(root, blobId("TWO\n")));
        for (const char* raw : {"two\n", "fresh\n", "same\n"})
            QVERIFY2(!hasObject(root, blobId(raw)) ||
                         PlantedGit::output(root, {"ls-tree", "-r", "HEAD~1"})
                             .contains(blobId(raw).toLatin1()),
                     raw);
    }
};

QTEST_GUILESS_MAIN(GitInspectionCallersTest)
#include "GitInspectionCallersTest.moc"

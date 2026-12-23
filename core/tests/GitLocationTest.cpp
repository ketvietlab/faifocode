#include "git/GitLocation.h"
#include "git/GitLocationParser.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <optional>

namespace faifocode {
namespace {

bool writeFile(const QString& path, const QByteArray& content, const bool executable = false) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return false;
    file.close();
    return !executable ||
           file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class GitLocationTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();

    void parsesCheckouts_data();
    void parsesCheckouts();
    void findsTheRootAsThePathSpellsIt();
    void overridesOnlyTheRepositorysOwnFilters();

    void locatesTheMainCheckout();
    void locatesThroughASymbolicLink();
    void locatesALinkedWorktree();
    void locatesABareRepositorysWorktree();
    void namesTheCommitOfADetachedHead();
    void answersOutsideARepository();
    void namesADamagedRepositoryWithoutItsStatus();
    void noticesAVanishedRepository();
    void runsNoProgramTheRepositoryNames();
    void listsWorktrees();

    void aSlowRepositoryBlocksNoOne();
    void aNewFolderReplacesTheQuestion();
    void aRepeatedQuestionIsAskedOnceMore();
    void closesWhileGitHangs();

  private:
    bool git(const QString& directory, const QStringList& arguments) const;
    bool createRepository(const QString& root) const;
    // A git that writes each call to calls.log and hangs for a folder named "slow".
    [[nodiscard]] QString scriptedGit() const;
    [[nodiscard]] QList<QByteArray> calls(const QByteArray& command) const;
    // Asks and waits for the answer.
    static std::optional<GitLocation> locate(GitLocationReader& reader, const QString& path);

    QString git_;
    std::unique_ptr<QTemporaryDir> temporary_;
    QString base_; // Canonical, as Git prints it.
};

void GitLocationTest::initTestCase() {
    git_ = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git_.isEmpty())
        QSKIP("Git is not installed.");
    // The developer's own Git config must not change what the tests see.
#if defined(Q_OS_WIN)
    qputenv("GIT_CONFIG_GLOBAL", "NUL"); // Git cannot open Qt's name for it, \\.\NUL.
#else
    qputenv("GIT_CONFIG_GLOBAL", QProcess::nullDevice().toUtf8());
#endif
    qputenv("GIT_CONFIG_NOSYSTEM", "1");
}

void GitLocationTest::init() {
    temporary_ = std::make_unique<QTemporaryDir>();
    QVERIFY(temporary_->isValid());
    base_ = QFileInfo(temporary_->path()).canonicalFilePath();
}

bool GitLocationTest::git(const QString& directory, const QStringList& arguments) const {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(git_, QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Test"),
                                    QStringLiteral("-c"),
                                    QStringLiteral("user.email=test@example.invalid")} +
                            arguments);
    const bool ok = process.waitForFinished(20000) && process.exitCode() == 0;
    if (!ok)
        qWarning() << arguments << process.readAllStandardError();
    return ok;
}

bool GitLocationTest::createRepository(const QString& root) const {
    return QDir().mkpath(root + QStringLiteral("/src")) &&
           git(root, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                      QStringLiteral("main")}) &&
           writeFile(root + QStringLiteral("/src/file.txt"), "one\n") &&
           git(root, {QStringLiteral("add"), QStringLiteral(".")}) &&
           git(root, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"),
                      QStringLiteral("first")});
}

QString GitLocationTest::scriptedGit() const {
    const QString script = base_ + QStringLiteral("/git.sh");
    const QByteArray body = "#!/bin/sh\necho \"$*\" >> '" + base_.toUtf8() +
                            "/calls.log'\ncase \"$*\" in */slow*) exec sleep 30;; esac\nexec '" +
                            git_.toUtf8() + "' \"$@\"\n";
    return writeFile(script, body, true) ? script : QString();
}

QList<QByteArray> GitLocationTest::calls(const QByteArray& command) const {
    QList<QByteArray> found;
    for (const QByteArray& line : readFile(base_ + QStringLiteral("/calls.log")).split('\n'))
        if (line.contains(command))
            found.append(line);
    return found;
}

std::optional<GitLocation> GitLocationTest::locate(GitLocationReader& reader, const QString& path) {
    QSignalSpy located(&reader, &GitLocationReader::located);
    reader.locate(1, path);
    if (!located.wait(20000))
        return std::nullopt;
    return located.constFirst().at(1).value<GitLocation>();
}

void GitLocationTest::parsesCheckouts_data() {
    QTest::addColumn<QByteArray>("output");
    QTest::addColumn<QString>("repository");
    QTest::addColumn<QString>("worktree");

    QTest::newRow("main") << QByteArray("/w/harbor\n/w/harbor/.git\n.git\n\n") << "harbor" << "";
    QTest::newRow("main, from a subfolder")
        << QByteArray("/w/harbor\n/w/harbor/.git\n../.git\nsrc/\n") << "harbor" << "";
    QTest::newRow("main, absolute")
        << QByteArray("/w/harbor\n/w/harbor/.git\n/w/harbor/.git\n\n") << "harbor" << "";
    QTest::newRow("linked") << QByteArray(
                                   "/w/login\n/w/harbor/.git/worktrees/login\n/w/harbor/.git\n\n")
                            << "harbor"
                            << "login";
    QTest::newRow("linked to a bare repository")
        << QByteArray("/w/login\n/w/harbor.git/worktrees/login\n/w/harbor.git\n\n") << "harbor"
        << "login";
    QTest::newRow("linked to a hidden bare repository")
        << QByteArray("/w/harbor/login\n/w/harbor/.bare/worktrees/login\n/w/harbor/.bare\n\n")
        << "harbor" << "login";
    QTest::newRow("submodule")
        << QByteArray("/w/harbor/kit\n/w/harbor/.git/modules/kit\n../.git/modules/kit\n\n") << "kit"
        << "";
    QTest::newRow("line break in a path")
        << QByteArray("/w/har\nbor\n/w/har\nbor/.git\n.git\n\n") << "" << "";
    QTest::newRow("nothing") << QByteArray() << "" << "";
}

void GitLocationTest::parsesCheckouts() {
    QFETCH(QByteArray, output);
    QFETCH(QString, repository);
    QFETCH(QString, worktree);
    const auto checkout = git_parser::parseCheckout(output);
    QCOMPARE(checkout.has_value(), !repository.isEmpty());
    if (checkout) {
        QCOMPARE(checkout->repository, repository);
        QCOMPARE(checkout->worktree, worktree);
    }
}

void GitLocationTest::findsTheRootAsThePathSpellsIt() {
    const auto root = [](const char* path, const char* prefix) {
        return git_parser::rootWithin(QLatin1String(path), QLatin1String(prefix));
    };
    QCOMPARE(root("/link", ""), QStringLiteral("/link"));
    QCOMPARE(root("/link/src/ui", "src/ui/"), QStringLiteral("/link"));
    // The link leads into the checkout, past its top folder.
    QCOMPARE(root("/sources", "src/"), QString());
    QCOMPARE(root("/other-src", "src/"), QString());
}

void GitLocationTest::overridesOnlyTheRepositorysOwnFilters() {
    const auto fields = [](const QByteArrayList& all) { return all.join('\0') + '\0'; };
    QCOMPARE(git_parser::repositoryFilterOverrides({}), QStringList());
    QCOMPARE(git_parser::repositoryFilterOverrides(
                 fields({"global", "filter.lfs.clean", "system", "filter.lfs.process"})),
             QStringList());

    const auto overrides = git_parser::repositoryFilterOverrides(
        fields({"global", "filter.lfs.clean", "local", "filter.my.tool.clean", "local",
                "filter.my.tool.smudge", "worktree", "filter.lfs.clean"}));
    QVERIFY(overrides);
    QCOMPARE(overrides->count(QStringLiteral("-c")), 8);
    QVERIFY(overrides->contains(QStringLiteral("filter.my.tool.clean=")));
    QVERIFY(overrides->contains(QStringLiteral("filter.my.tool.process=")));
    QVERIFY(overrides->contains(QStringLiteral("filter.my.tool.required=false")));
    QVERIFY(overrides->contains(QStringLiteral("filter.lfs.clean=")));

    // `-c filter.a=b.clean=` would set something else, so the status must not run at all.
    QVERIFY(!git_parser::repositoryFilterOverrides(fields({"local", "filter.a=b.clean"})));
}

void GitLocationTest::locatesTheMainCheckout() {
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(createRepository(root));
    GitLocationReader reader;

    auto location = locate(reader, root);
    QVERIFY(location);
    QCOMPARE(location->path, root);
    QCOMPARE(location->root, root);
    QCOMPARE(location->repository, QStringLiteral("harbor"));
    QCOMPARE(location->worktree, QString());
    QCOMPARE(location->branch, QStringLiteral("main"));
    QVERIFY(location->statusKnown);
    QVERIFY(!location->dirty);

    // An untracked file is a change, seen from any folder of the checkout.
    QVERIFY(writeFile(root + QStringLiteral("/new.txt"), "new\n"));
    location = locate(reader, root + QStringLiteral("/src"));
    QVERIFY(location);
    QCOMPARE(location->root, root);
    QCOMPARE(location->repository, QStringLiteral("harbor"));
    QCOMPARE(location->worktree, QString());
    QVERIFY(location->dirty);
}

void GitLocationTest::locatesThroughASymbolicLink() {
#if defined(Q_OS_WIN)
    QSKIP("QFile::link makes a shortcut file here, which Git does not follow.");
#else
    const QString root = base_ + QStringLiteral("/harbor");
    const QString alias = base_ + QStringLiteral("/alias");
    QVERIFY(createRepository(root));
    QVERIFY(QFile::link(root, alias));
    GitLocationReader reader;
    for (const QString& folder : {alias, alias + QStringLiteral("/src")}) {
        const auto location = locate(reader, folder);
        QVERIFY(location);
        QCOMPARE(location->path, folder);
        QCOMPARE(location->root, root);
        QCOMPARE(location->enteredRoot, alias);
    }
#endif
}

void GitLocationTest::locatesALinkedWorktree() {
    const QString root = base_ + QStringLiteral("/harbor");
    const QString linked = base_ + QStringLiteral("/harbor-login");
    QVERIFY(createRepository(root));
    QVERIFY(git(root, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"),
                       QStringLiteral("-b"), QStringLiteral("feature/login"), linked}));
    QVERIFY(writeFile(linked + QStringLiteral("/src/file.txt"), "changed\n"));

    GitLocationReader reader;
    const auto location = locate(reader, linked + QStringLiteral("/src"));
    QVERIFY(location);
    QCOMPARE(location->root, linked);
    QCOMPARE(location->repository, QStringLiteral("harbor"));
    QCOMPARE(location->worktree, QStringLiteral("harbor-login"));
    QCOMPARE(location->branch, QStringLiteral("feature/login"));
    QVERIFY(location->dirty);

    const auto main = locate(reader, root);
    QVERIFY(main);
    QCOMPARE(main->worktree, QString());
    QVERIFY(!main->dirty);
}

void GitLocationTest::locatesABareRepositorysWorktree() {
    const QString root = base_ + QStringLiteral("/source");
    const QString bare = base_ + QStringLiteral("/harbor.git");
    const QString linked = base_ + QStringLiteral("/review");
    QVERIFY(createRepository(root));
    QVERIFY(git(base_, {QStringLiteral("clone"), QStringLiteral("-q"), QStringLiteral("--bare"),
                        root, bare}));
    QVERIFY(git(bare, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"),
                       linked, QStringLiteral("main")}));
    GitLocationReader reader;
    const auto location = locate(reader, linked);
    QVERIFY(location);
    QCOMPARE(location->repository, QStringLiteral("harbor"));
    QCOMPARE(location->worktree, QStringLiteral("review"));

    // The bare repository itself has no checkout to name.
    const auto inside = locate(reader, bare);
    QVERIFY(inside);
    QVERIFY(!inside->isRepository());
}

void GitLocationTest::namesTheCommitOfADetachedHead() {
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(QDir().mkpath(root));
    QVERIFY(git(root, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"),
                       QStringLiteral("trunk")}));
    GitLocationReader reader;
    auto location = locate(reader, root);
    QVERIFY(location);
    QCOMPARE(location->branch, QStringLiteral("trunk"));
    QCOMPARE(location->head, QStringLiteral("(initial)"));

    QVERIFY(createRepository(root));
    QVERIFY(
        git(root, {QStringLiteral("checkout"), QStringLiteral("-q"), QStringLiteral("--detach")}));
    location = locate(reader, root);
    QVERIFY(location);
    QCOMPARE(location->branch, QString());
    QCOMPARE(location->head.size(), 40);
}

void GitLocationTest::answersOutsideARepository() {
    GitLocationReader reader;
    auto location = locate(reader, base_);
    QVERIFY(location);
    QCOMPARE(location->path, base_);
    QVERIFY(!location->isRepository());

    location = locate(reader, base_ + QStringLiteral("/missing"));
    QVERIFY(location);
    QVERIFY(!location->isRepository());

    GitLocationReader withoutGit(nullptr, base_ + QStringLiteral("/no-such-git"));
    location = locate(withoutGit, base_);
    QVERIFY(location);
    QVERIFY(!location->isRepository());
}

void GitLocationTest::namesADamagedRepositoryWithoutItsStatus() {
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(createRepository(root));
    QVERIFY(writeFile(root + QStringLiteral("/.git/index"), "not an index"));
    GitLocationReader reader;
    auto location = locate(reader, root);
    QVERIFY(location);
    QCOMPARE(location->repository, QStringLiteral("harbor"));
    QVERIFY(!location->statusKnown);
    QVERIFY(!location->dirty);

    // Without a readable HEAD it is no repository at all.
    QVERIFY(writeFile(root + QStringLiteral("/.git/HEAD"), "broken"));
    location = locate(reader, root);
    QVERIFY(location);
    QVERIFY(!location->isRepository());
}

void GitLocationTest::noticesAVanishedRepository() {
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(createRepository(root));
    GitLocationReader reader;
    auto location = locate(reader, root);
    QVERIFY(location);
    QVERIFY(location->isRepository());

    QVERIFY(QDir(root).removeRecursively());
    location = locate(reader, root);
    QVERIFY(location);
    QVERIFY(!location->isRepository());
}

void GitLocationTest::runsNoProgramTheRepositoryNames() {
#if defined(Q_OS_WIN)
    QSKIP("The planted program is a shell script.");
#endif
    const QString root = base_ + QStringLiteral("/harbor");
    const QString filterRan = base_ + QStringLiteral("/filter-ran");
    const QString monitorRan = base_ + QStringLiteral("/monitor-ran");
    const QString filter = base_ + QStringLiteral("/filter.sh");
    const QString monitor = base_ + QStringLiteral("/monitor.sh");
    QVERIFY(createRepository(root));
    QVERIFY(writeFile(filter, "#!/bin/sh\ntouch '" + filterRan.toUtf8() + "'\ncat\n", true));
    // It must not read its input: Git hands it the test's own pipe, which stays open.
    QVERIFY(writeFile(monitor, "#!/bin/sh\ntouch '" + monitorRan.toUtf8() + "'\nexit 1\n", true));
    QVERIFY(writeFile(root + QStringLiteral("/.gitattributes"), "* filter=planted\n"));
    QVERIFY(git(root, {QStringLiteral("add"), QStringLiteral(".")}));
    QVERIFY(git(root, {QStringLiteral("config"), QStringLiteral("filter.planted.clean"), filter}));
    QVERIFY(git(root, {QStringLiteral("config"), QStringLiteral("filter.planted.required"),
                       QStringLiteral("true")}));
    QVERIFY(git(root, {QStringLiteral("config"), QStringLiteral("core.fsmonitor"), monitor}));
    // Same size, new content: status has to read the file, which is when a clean filter runs.
    QVERIFY(writeFile(root + QStringLiteral("/src/file.txt"), "two\n"));

    // Prove that the plant works: a plain status runs both.
    QVERIFY(git(root, {QStringLiteral("--no-optional-locks"), QStringLiteral("status"),
                       QStringLiteral("--porcelain")}));
    QVERIFY(QFile::remove(filterRan));
    QVERIFY(QFile::remove(monitorRan));

    GitLocationReader reader;
    const auto location = locate(reader, root);
    QVERIFY(location);
    QVERIFY(location->statusKnown);
    QVERIFY(location->dirty);
    QVERIFY(!QFile::exists(filterRan));
    QVERIFY(!QFile::exists(monitorRan));
}

void GitLocationTest::listsWorktrees() {
    const QString root = base_ + QStringLiteral("/harbor");
    const QString linked = base_ + QStringLiteral("/harbor-login");
    QVERIFY(createRepository(root));
    QVERIFY(git(root, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"),
                       QStringLiteral("-b"), QStringLiteral("feature/login"), linked}));
    GitLocationReader reader;
    QSignalSpy listed(&reader, &GitLocationReader::worktreesListed);
    reader.listWorktrees(3, linked + QStringLiteral("/src"));
    QVERIFY(listed.wait(20000));
    QCOMPARE(listed.constFirst().at(0).toULongLong(), 3ULL);
    const auto worktrees = listed.constFirst().at(2).value<QVector<GitWorktree>>();
    QCOMPARE(worktrees.size(), 2);
    QCOMPARE(worktrees.at(0).path, root);
    QCOMPARE(worktrees.at(0).branch, QStringLiteral("main"));
    QVERIFY(!worktrees.at(0).current);
    QCOMPARE(worktrees.at(1).path, linked);
    QCOMPARE(worktrees.at(1).branch, QStringLiteral("feature/login"));
    QVERIFY(worktrees.at(1).current);

    listed.clear();
    reader.listWorktrees(3, base_);
    QVERIFY(listed.wait(20000));
    QVERIFY(listed.constFirst().at(2).value<QVector<GitWorktree>>().isEmpty());
}

void GitLocationTest::aSlowRepositoryBlocksNoOne() {
#if defined(Q_OS_WIN)
    QSKIP("The scripted git is a shell script.");
#endif
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(createRepository(root));
    GitLocationReader reader(nullptr, scriptedGit(), 3000);
    QSignalSpy located(&reader, &GitLocationReader::located);

    QElapsedTimer elapsed;
    elapsed.start();
    reader.locate(1, base_ + QStringLiteral("/slow"));
    reader.locate(2, root);
    QVERIFY2(elapsed.elapsed() < 100, "Asking must not wait for Git.");

    // The other tab gets its answer while the slow one is still being asked.
    QVERIFY(located.wait(2900));
    QCOMPARE(located.constFirst().at(0).toULongLong(), 2ULL);
    QVERIFY(located.constFirst().at(1).value<GitLocation>().isRepository());

    // The slow one is given up after its timeout and answers as a plain folder.
    QTRY_COMPARE_WITH_TIMEOUT(located.size(), 2, 10000);
    QCOMPARE(located.at(1).at(0).toULongLong(), 1ULL);
    QVERIFY(!located.at(1).at(1).value<GitLocation>().isRepository());
}

void GitLocationTest::aNewFolderReplacesTheQuestion() {
#if defined(Q_OS_WIN)
    QSKIP("The scripted git is a shell script.");
#endif
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(createRepository(root));
    GitLocationReader reader(nullptr, scriptedGit(), 20000);
    QSignalSpy located(&reader, &GitLocationReader::located);
    reader.locate(1, base_ + QStringLiteral("/slow"));
    QTRY_COMPARE(calls("/slow").size(), 1);
    reader.locate(1, root);
    QVERIFY(located.wait(10000));
    QCOMPARE(located.constFirst().at(1).value<GitLocation>().path, root);

    // A dropped question is not answered.
    reader.locate(1, base_ + QStringLiteral("/slow"));
    reader.forget(1);
    reader.locate(2, root);
    QTRY_COMPARE(located.size(), 2);
    QCOMPARE(located.at(1).at(0).toULongLong(), 2ULL);
    QTest::qWait(200);
    QCOMPARE(located.size(), 2);
}

void GitLocationTest::aRepeatedQuestionIsAskedOnceMore() {
#if defined(Q_OS_WIN)
    QSKIP("The scripted git is a shell script.");
#endif
    const QString root = base_ + QStringLiteral("/harbor");
    QVERIFY(createRepository(root));
    GitLocationReader reader(nullptr, scriptedGit());
    QSignalSpy located(&reader, &GitLocationReader::located);
    // Many commands finishing at once cost two reads, not twenty, and nothing runs after them.
    for (int finished = 0; finished < 20; ++finished)
        reader.locate(1, root);
    QTRY_COMPARE_WITH_TIMEOUT(located.size(), 2, 20000);
    QTest::qWait(1500);
    QCOMPARE(located.size(), 2);
    QCOMPARE(calls("rev-parse").size(), 2);
    QCOMPARE(calls("status").size(), 2);
}

void GitLocationTest::closesWhileGitHangs() {
#if defined(Q_OS_WIN)
    QSKIP("The scripted git is a shell script.");
#endif
    QElapsedTimer elapsed;
    {
        GitLocationReader reader(nullptr, scriptedGit(), 30000);
        reader.locate(1, base_ + QStringLiteral("/slow"));
        QTRY_COMPARE(calls("/slow").size(), 1);
        elapsed.start();
    }
    QVERIFY2(elapsed.elapsed() < 2000, "Closing must not wait for Git.");
}

} // namespace faifocode

QTEST_GUILESS_MAIN(faifocode::GitLocationTest)
#include "GitLocationTest.moc"

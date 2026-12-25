// What FaifoCode runs on its own to look at a repository starts no program that the repository
// names, and what the user asks for still does (core/GitInspection.h, docs/git.md).
#include "core/GitInspection.h"
#include "PlantedGit.h"
#include "git/GitLocation.h"
#include "git/GitRevisionContent.h"
#include "git/GitService.h"
#include "workspace/WorkspaceFileIndex.h"

#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

#include <algorithm>

namespace faifocode {
using test::PlantedGit;

namespace {

QByteArray fields(const QByteArrayList& all) { return all.join('\0') + '\0'; }

// Everything the app shows of a repository by itself.
struct View {
    GitSnapshot snapshot;
    QHash<QString, QString> diffs; // "<file> <mode>"
    QStringList errors;
    QByteArray base;
    QString staged;
    QStringList files;

    [[nodiscard]] QStringList changed() const {
        QStringList paths;
        for (const auto& file : snapshot.files)
            paths.append(file.path);
        return paths;
    }
};

bool look(const QString& root, View& view) {
    GitService service;
    QSignalSpy snapshots(&service, &GitService::snapshotChanged);
    QSignalSpy errors(&service, &GitService::errorOccurred);
    QSignalSpy diffs(&service, &GitService::diffReady);
    QSignalSpy bases(&service, &GitService::baseContentReady);
    service.setWorkspacePath(root);
    if (!QTest::qWaitFor([&] { return snapshots.size() + errors.size() > 0; }, 20000))
        return false;
    service.refresh();
    if (!QTest::qWaitFor([&] { return snapshots.size() + errors.size() > 1; }, 20000))
        return false;
    view.snapshot = service.snapshot();

    for (const QString& file :
         {QStringLiteral("edited.txt"), QStringLiteral("staged.txt"), QStringLiteral("module")}) {
        if (!QFileInfo::exists(root + u'/' + file))
            continue;
        for (const auto mode :
             {GitDiffMode::Combined, GitDiffMode::Staged, GitDiffMode::Unstaged}) {
            diffs.clear();
            service.requestDiff(root + u'/' + file, mode);
            if (!QTest::qWaitFor([&] { return !diffs.isEmpty(); }, 20000))
                return false;
            view.diffs.insert(file + u' ' + QString::number(static_cast<int>(mode)),
                              diffs.first().at(2).toString());
            if (const QString error = diffs.first().at(3).toString(); !error.isEmpty())
                view.errors.append(error);
        }
    }
    service.requestBaseContent(root + QStringLiteral("/staged.txt"));
    if (!QTest::qWaitFor([&] { return !bases.isEmpty(); }, 20000))
        return false;
    view.base = bases.first().at(2).toByteArray();
    for (const auto& error : errors)
        view.errors.append(error.first().toString());

    GitRevisionContent revision;
    QSignalSpy contents(&revision, &GitRevisionContent::ready);
    revision.load(root + QStringLiteral("/staged.txt"), GitDiffMode::Staged);
    if (!QTest::qWaitFor([&] { return !contents.isEmpty(); }, 20000))
        return false;
    view.staged = contents.first().at(0).toString();
    if (const QString error = contents.first().at(1).toString(); !error.isEmpty())
        view.errors.append(error);
    view.files = collectWorkspaceFiles(root).relativePaths;
    return true;
}

QString key(const char* file, const GitDiffMode mode) {
    return QStringLiteral("%1 %2").arg(QLatin1StringView(file)).arg(static_cast<int>(mode));
}

} // namespace

class GitInspectionTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
#if defined(Q_OS_WIN)
        qputenv("GIT_CONFIG_GLOBAL", "NUL");
#else
        PlantedGit::isolate();
#endif
    }

    void overridesOnlyTheRepositorysOwnFilters() {
        using git_inspection::filterOverrides;
        QCOMPARE(filterOverrides(1, {}), QStringList());
        QCOMPARE(filterOverrides(
                     0, fields({"global", "filter.lfs.clean", "system", "filter.lfs.process"})),
                 QStringList());

        const auto overrides = filterOverrides(
            0, fields({"global", "filter.lfs.clean", "local", "filter.my.tool.clean", "local",
                       "filter.my.tool.smudge", "worktree", "filter.lfs.clean"}));
        QVERIFY(overrides);
        QCOMPARE(overrides->count(QStringLiteral("-c")), 8);
        for (const char* setting :
             {"filter.my.tool.clean=", "filter.my.tool.smudge=", "filter.my.tool.process=",
              "filter.my.tool.required=false", "filter.lfs.clean="})
            QVERIFY2(overrides->contains(QLatin1StringView(setting)), setting);
    }

    void refusesWhatItCannotOverride() {
        using git_inspection::filterOverrides;
        // `-c filter.a=b.clean=` would set something else, so the command must not run at all.
        QVERIFY(!filterOverrides(0, fields({"local", "filter.a=b.clean"})));
        QVERIFY(!filterOverrides(0, fields({"local", "filter.a\nb.clean"})));
        QVERIFY(!filterOverrides(0, fields({"local", "filter.\xff.clean"})));
        QVERIFY(!filterOverrides(git_inspection::usageError, {}));
        QVERIFY(!filterOverrides(128, {}));
        // The user's own driver is left alone, whatever its name.
        QCOMPARE(filterOverrides(0, fields({"global", "filter.a=b.clean"})), QStringList());
    }

    // Git before 2.26 cannot say whose a driver is, and a repository can hand Git LFS programs
    // of its own.
    void blanksTheUsersFiltersWhenTheyMayRunTheRepositorysPrograms() {
        using git_inspection::filterOverrides;
        const auto unscoped = filterOverrides(0, fields({"filter.lfs.clean"}), false);
        QVERIFY(unscoped);
        QVERIFY(unscoped->contains(QStringLiteral("filter.lfs.clean=")));
        const auto extended = filterOverrides(
            0, fields({"global", "filter.lfs.clean", "local", "lfs.extension.x.clean"}));
        QVERIFY(extended);
        QVERIFY(extended->contains(QStringLiteral("filter.lfs.clean=")));
        QCOMPARE(filterOverrides(
                     0, fields({"global", "filter.lfs.clean", "global", "lfs.extension.x.clean"})),
                 QStringList());
    }

    void putsTheFlagsRightAfterTheCommand() {
        using namespace git_inspection;
        QCOMPARE(withoutPrograms({"-C", "status", "diff", "--", "show"}),
                 QStringList({"-C", "status", "diff", "--no-ext-diff", "--no-textconv",
                              "--ignore-submodules=dirty", "--", "show"}));
        QCOMPARE(withoutPrograms({"status", "-z"}, Filters::KeptForCleanCheck),
                 QStringList({"status", "-z"}));
        QCOMPARE(withoutPrograms({"diff", "a"}, Filters::KeptForReviewSnapshot),
                 QStringList({"diff", "--no-ext-diff", "--no-textconv", "a"}));
        QCOMPARE(withoutPrograms({"add", "-A"}), QStringList({"add", "-A"}));
        QCOMPARE(withoutPrograms({}), QStringList());
        // Only a caller that names its exception keeps the repository's filters.
        for (const char* command : {"status", "diff", "diff-index", "diff-files", "add"}) {
            QVERIFY2(needsFilterOverrides({QLatin1StringView(command)}), command);
            QVERIFY(
                !needsFilterOverrides({QLatin1StringView(command)}, Filters::KeptForCleanCheck));
        }
        QVERIFY(!needsFilterOverrides({"rev-parse", "status"}));
    }

    void lookingRunsNoProgramTheRepositoryNames_data() {
        QTest::addColumn<QString>("kind");
        for (const QString& kind : PlantedGit::kinds())
            QTest::newRow(qPrintable(kind)) << kind;
    }
    void lookingRunsNoProgramTheRepositoryNames() {
#if defined(Q_OS_WIN)
        QSKIP("The planted program is a shell script.");
#endif
        QFETCH(QString, kind);
        PlantedGit planted;
        const QString root = planted.path(QStringLiteral("harbor"));
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(PlantedGit::change(root));
        QVERIFY(planted.plant(root, kind));

        // The plant works: plain Git runs it.
        PlantedGit::output(root, {"status", "--porcelain"});
        PlantedGit::output(root, {"diff"});
        QCOMPARE(planted.ran(), QStringList{kind});
        planted.forget();
        QVERIFY(PlantedGit::touch(root, 2));

        View view;
        QVERIFY(look(root, view));
        GitLocationReader reader;
        QSignalSpy located(&reader, &GitLocationReader::located);
        reader.locate(1, root);
        QTRY_VERIFY_WITH_TIMEOUT(!located.isEmpty(), 20000);
        QCOMPARE(planted.ran(), QStringList());

        // And the view is still a real one.
        QCOMPARE(view.errors, QStringList());
        QCOMPARE(view.changed(), QStringList({"edited.txt", "staged.txt"}));
        QVERIFY(view.diffs.value(key("edited.txt", GitDiffMode::Unstaged)).contains("+two"));
        QVERIFY(view.diffs.value(key("staged.txt", GitDiffMode::Staged)).contains("+new"));
        QCOMPARE(view.base, QByteArray("new\n"));
        QCOMPARE(view.staged, QStringLiteral("new\n"));
        QVERIFY(view.files.contains(QStringLiteral("edited.txt")));
    }

    void lookingStaysOutsideSubmodules() {
#if defined(Q_OS_WIN)
        QSKIP("The planted program is a shell script.");
#endif
        PlantedGit planted;
        const QString root = planted.path(QStringLiteral("harbor"));
        const QString module = root + QStringLiteral("/module");
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(planted.createSubmodule(root));
        QVERIFY(PlantedGit::output(root, {"status", "--porcelain"}).contains(" M module"));
        QCOMPARE(planted.ran(), QStringList{"submodule-filter"});
        planted.forget();

        View view;
        QVERIFY(look(root, view));
        QCOMPARE(planted.ran(), QStringList());
        QCOMPARE(view.errors, QStringList());
        QCOMPARE(view.changed(), QStringList());

        // A submodule at another commit still shows.
        QVERIFY(PlantedGit::git(module, {"commit", "-q", "-a", "-m", "next"}));
        planted.forget();
        QVERIFY(look(root, view));
        QCOMPARE(planted.ran(), QStringList());
        QCOMPARE(view.changed(), QStringList{"module"});
        QVERIFY(view.diffs.value(key("module", GitDiffMode::Unstaged))
                    .contains(QStringLiteral("+Subproject commit")));
    }

    // Nothing is downloaded, and the reader learns why instead of seeing an empty diff.
    void lookingAtAPartialCloneStaysOffline() {
#if defined(Q_OS_WIN)
        QSKIP("The planted program is a shell script.");
#endif
        PlantedGit planted;
        const QString root = planted.path(QStringLiteral("partial"));
        QVERIFY(planted.createPartialClone(root));
        PlantedGit::output(root, {"diff", "--", "edited.txt"});
        QCOMPARE(planted.ran(), QStringList{"ssh"});
        planted.forget();

        View view;
        QVERIFY(look(root, view));
        QCOMPARE(planted.ran(), QStringList());
        QCOMPARE(view.changed(), QStringList{"edited.txt"});
        QVERIFY(!view.errors.isEmpty());
        for (const QString& error : std::as_const(view.errors))
            QVERIFY2(error.contains(QStringLiteral("partial clone")) &&
                         error.contains(QStringLiteral("terminal")),
                     qPrintable(error));

        // The list of changes needs contents too, to pair a staged rename.
        QVERIFY(PlantedGit::git(root, {"rm", "-q", "--cached", "edited.txt"}));
        QVERIFY(QFile::rename(root + QStringLiteral("/edited.txt"),
                              root + QStringLiteral("/renamed.txt")));
        QVERIFY(PlantedGit::git(root, {"add", "renamed.txt"}));
        planted.forget();
        GitService service;
        QSignalSpy errors(&service, &GitService::errorOccurred);
        service.setWorkspacePath(root);
        QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 20000);
        QVERIFY(errors.first().first().toString().contains(QStringLiteral("partial clone")));
        QCOMPARE(planted.ran(), QStringList());
    }

    void aFilterFromTheUsersOwnConfigurationStillRuns() {
#if defined(Q_OS_WIN)
        QSKIP("The planted program is a shell script.");
#endif
        PlantedGit planted;
        const QString root = planted.path(QStringLiteral("harbor"));
        const QString global = planted.path(QStringLiteral("gitconfig"));
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(PlantedGit::change(root));
        QVERIFY(PlantedGit::git(root, {"config", "--file", global, "filter.planted.clean",
                                       planted.program(QStringLiteral("mine"), "cat\n")}));
        qputenv("GIT_CONFIG_GLOBAL", global.toUtf8());
        const auto restore = qScopeGuard([] { PlantedGit::isolate(); });
        View view;
        QVERIFY(look(root, view));
        QCOMPARE(planted.ran(), QStringList{"mine"});
        QCOMPARE(view.changed(), QStringList({"edited.txt", "staged.txt"}));
    }

    void whatTheUserAsksForKeepsHooksAndFilters() {
#if defined(Q_OS_WIN)
        QSKIP("The planted program is a shell script.");
#endif
        PlantedGit planted;
        const QString root = planted.path(QStringLiteral("harbor"));
        QVERIFY(PlantedGit::createRepository(root));
        QVERIFY(PlantedGit::write(root + QStringLiteral("/edited.txt"), "two\n"));
        QVERIFY(planted.plantStoringFilter(root));
        QVERIFY(planted.plant(root, QStringLiteral("fsmonitor")));
        const QString hook = planted.program(QStringLiteral("pre-commit"), "exit 0\n");
        QVERIFY(QFile::copy(hook, root + QStringLiteral("/.git/hooks/pre-commit")));

        GitService service;
        QSignalSpy finished(&service, &GitService::mutationFinished);
        service.setWorkspacePath(root);
        QTRY_VERIFY_WITH_TIMEOUT(!service.snapshot().files.isEmpty(), 20000);
        QCOMPARE(planted.ran(), QStringList());

        service.stageFile(root + QStringLiteral("/edited.txt"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);
        QVERIFY2(finished.first().at(1).toBool(), qPrintable(finished.first().at(2).toString()));
        QVERIFY(planted.ran().contains(QStringLiteral("clean")));
        QVERIFY(planted.ran().contains(QStringLiteral("fsmonitor")));
        QCOMPARE(PlantedGit::output(root, {"cat-file", "blob", ":edited.txt"}),
                 QByteArray("TWO\n"));

        QTRY_VERIFY_WITH_TIMEOUT(
            std::ranges::any_of(service.snapshot().files,
                                [](const auto& file) { return file.hasStagedChange(); }),
            20000);
        planted.forget();
        service.commitStaged(QStringLiteral("Second"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 20000);
        QVERIFY2(finished.last().at(1).toBool(), qPrintable(finished.last().at(2).toString()));
        QVERIFY(planted.ran().contains(QStringLiteral("pre-commit")));
    }
};

} // namespace faifocode

QTEST_GUILESS_MAIN(faifocode::GitInspectionTest)
#include "GitInspectionTest.moc"

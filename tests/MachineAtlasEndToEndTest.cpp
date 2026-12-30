// SPDX-License-Identifier: MPL-2.0
#include "OpenedMachine.h"
#include "app/AtlasConversationPanel.h"
#include "app/SpotlightDialog.h"
#include "atlas/AtlasTab.h"
#include "core/WorkspaceFileSystem.h"
#include "editor/EditorWidget.h"
#include "machine/MachineAtlasCopies.h"
#include "remote/LinuxMachineModel.h"
#include "ssh/SshMachineStore.h"
#include "workspace/AtlasIndex.h"

#include <QAbstractButton>
#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QProcess>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

#include <cstdio>
#include <functional>
#include <memory>
#include <utility>

// docs/decisions/2026-12-22-linux-machine-atlas.md: the Atlases of a Linux machine's window are
// the machine's, shown from a copy that follows it. The daemon is a real faifoengine behind a
// loopback sshd. The viewer is a script that only notes how it was started, unless
// FAIFOCODE_E2E_KETATLAS names a real KetAtlas; then this needs a real display.
using namespace faifocode;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;
using Status = MachineAtlasCopy::Status;

namespace {

bool put(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}

QByteArray contents(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray manifest(const QByteArray& title) {
    return R"({"version":1,"title":")" + title +
           R"(","description":"Sign-in and the first project","screens":[)"
           R"({"id":"home","title":"Home","url":"./screens/home.html"},)"
           R"({"id":"done","title":"Done","url":"./screens/done.html"}],)"
           R"("flows":[{"id":"main","title":"Main","nodes":[{"id":"a","screen":"home"},)"
           R"({"id":"b","screen":"done"}],"edges":[{"from":"a","to":"b","label":"Continue"}]}]})";
}

QByteArray page(const QByteArray& text) {
    return "<!doctype html><body style='font:28px sans-serif;padding:48px'><h1>" + text +
           "</h1></body>";
}

// With FAIFOCODE_E2E_SCREENSHOTS set to a folder, saves what the user sees for the PR. A real
// display also has the web view, which grab() leaves out.
void screenshot(QWidget* widget, const QString& name) {
    const QString folder = qEnvironmentVariable("FAIFOCODE_E2E_SCREENSHOTS");
    if (folder.isEmpty() || widget == nullptr)
        return;
    // A toast names this run's temporary folder; it is not part of the flow.
    for (auto* child : widget->findChildren<QWidget*>())
        if (QByteArray(child->metaObject()->className()).contains("Toast"))
            child->hide();
    QTest::qWait(500);
    const auto shot = QGuiApplication::platformName() == "offscreen"
                          ? widget->grab()
                          : widget->screen()->grabWindow(widget->window()->winId());
    shot.save(QDir(folder).filePath(name + ".png"));
}

// One word for a Unix shell, whatever the path has in it.
QString quoted(QString path) {
    return u'\'' + path.replace(u'\'', QStringLiteral("'\\''")) + u'\'';
}

// What the trial on a real host adds to a checkout that people use: a note in a bundle, and a
// branch with its worktree. The names are this run's own, a name that is taken is left alone, and
// only what was made here is removed again.
class HostTrial final {
  public:
    using Run = std::function<bool(const QString& script)>;

    HostTrial(Run run, QString worktree, const QString& bundle,
              const QString& id = QUuid::createUuid().toString(QUuid::Id128).left(12))
        : run_(std::move(run)), worktree_(std::move(worktree)), branch_("atlas-trial-" + id),
          noteName_("trial-note-" + id + ".txt"), note_(bundle + u'/' + noteName_),
          other_(worktree_ + "-atlas-trial-" + id) {}
    ~HostTrial() {
        if (noted_ && !run_(QStringLiteral("rm -f %1").arg(quoted(note_))))
            qWarning() << "Left behind:" << note_;
        if (added_ && !run_(QStringLiteral("git -C %1 worktree remove --force %2 && "
                                           "git -C %1 branch -q -D %3")
                                .arg(quoted(worktree_), quoted(other_), quoted(branch_))))
            qWarning() << "Left behind:" << other_ << branch_;
    }
    Q_DISABLE_COPY_MOVE(HostTrial)

    [[nodiscard]] const QString& noteName() const { return noteName_; }
    [[nodiscard]] const QString& otherWorktree() const { return other_; }

    [[nodiscard]] bool note(const QByteArray& text) {
        // The first one must make the file: `set -C` does not write over one.
        const bool wrote = run_(QStringLiteral("%1printf %2 > %3")
                                    .arg(noted_ ? QString{} : QStringLiteral("set -C; "),
                                         QString::fromLatin1(text), quoted(note_)));
        noted_ = noted_ || wrote;
        return wrote;
    }
    [[nodiscard]] bool addWorktree() {
        added_ = run_(QStringLiteral("mkdir %2 || exit 1; "
                                     "git -C %1 branch %3 || { rmdir %2; exit 1; }; "
                                     "git -C %1 worktree add -q %2 %3 && exit 0; "
                                     "git -C %1 worktree remove --force %2; "
                                     "git -C %1 branch -q -D %3; rmdir %2; exit 1")
                          .arg(quoted(worktree_), quoted(other_), quoted(branch_)));
        return added_;
    }

  private:
    Run run_;
    QString worktree_;
    QString branch_;
    QString noteName_;
    QString note_;
    QString other_;
    bool noted_{false};
    bool added_{false};
};

} // namespace

class MachineAtlasEndToEndTest final : public QObject {
    Q_OBJECT

    QTemporaryDir settings_;
    QTemporaryDir workspace_;

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid() && workspace_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        // This Mac's daemon is never this user's running one.
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", QDir(settings_.path()).filePath("daemon").toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", QDir(settings_.path()).filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                QDir(settings_.path()).filePath("conversation-worktrees.sqlite").toUtf8());
        const auto real = qEnvironmentVariable("FAIFOCODE_E2E_KETATLAS");
        const auto cli = real.isEmpty() ? settings_.filePath("fake-ketatlas") : real;
        if (real.isEmpty()) {
            QVERIFY(put(cli, "#!/bin/sh\nprintf '%s\\n' \"$@\" > '" +
                                 settings_.filePath("arguments").toUtf8() + "'\nexec sleep 60\n"));
            QVERIFY(QFile::setPermissions(cli, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                                   QFileDevice::ExeOwner));
        }
        qputenv("FAIFOCODE_KETATLAS_CLI", cli.toUtf8());
    }

    void theWindowShowsTheMachinesAtlases() {
        SshFixture fixture;
        if (!fixture.start(true, false))
            QSKIP(qPrintable(fixture.skip));
        fixture.trust(fixture.hostKey);
        QVERIFY(QDir().mkpath(fixture.path("worktree")));
        const QString worktree = QFileInfo(fixture.path("worktree")).canonicalFilePath();
        const QString other = QFileInfo(worktree).path() + "/worktree-other";
        const QString bundle = worktree + "/design/app.ketatlas";
        git(worktree, {"init", "-q", "-b", "empty"});
        git(worktree, {"commit", "-q", "--allow-empty", "-m", "Start"});
        git(worktree, {"checkout", "-q", "-b", "design"});
        QVERIFY(put(bundle + "/atlas.json", manifest("Onboarding")));
        QVERIFY(put(bundle + "/screens/home.html", page("Home")));
        QVERIFY(put(bundle + "/screens/done.html", page("Done")));
        QVERIFY(QDir().mkpath(bundle + "/screens/later"));
        // Nothing outside the bundle comes with it.
        QVERIFY(put(worktree + "/secret.txt", "not for the copy"));
        QVERIFY(QFile::link("../../../secret.txt", bundle + "/screens/linked.txt"));
        git(worktree, {"add", "."});
        git(worktree, {"commit", "-q", "-m", "Design"});
        git(worktree, {"worktree", "add", "-q", "-b", "other", other, "empty"});
        QVERIFY(put(other + "/billing.ketatlas/atlas.json", manifest("Billing")));

        LoopbackDaemon daemon(fixture);
        QVERIFY(daemon.start());
        {
            SshMachineStore saved(fixture.path("machines.json"));
            QVERIFY(saved.add({"fixture", {}, 0}));
        }
        OpenedMachine opened(fixture.path("machines.json"), over(fixture), workspace_.path());
        opened.machines.model()->requestConnect(opened.machines.model()->machines().first().id);
        QTRY_VERIFY_WITH_TIMEOUT(opened.open(), patience);
        MainWindow& window = *opened.remote;
        const QString name = window.windowMachine().name;
        openConversation(window, worktree);
        if (QTest::currentTestFailed())
            return;

        // The list comes from the machine, not from this disk, where the path exists as well.
        auto* index = window.findChild<AtlasIndex*>();
        QVERIFY(index != nullptr && index->onMachine());
        QTRY_COMPARE_WITH_TIMEOUT(index->workspaceRoot(), worktree, patience);
        QTRY_COMPARE_WITH_TIMEOUT(index->atlases().size(), 1, patience);
        const auto atlas = index->atlases().first();
        QCOMPARE(atlas.title, "Onboarding");
        QCOMPARE(atlas.machineId, window.windowMachine().id);
        QCOMPARE(atlas.directory, bundle);
        QCOMPARE(atlas.screenCount, 2);
        auto* chat = window.findChild<AgentWorkspaceView*>("agentWorkspaceView");
        // A link to it in the transcript is read on the machine too.
        const auto linked = [chat] {
            return chat->inspectAtlasResult("design/app.ketatlas/atlas.json");
        };
        QTRY_VERIFY_WITH_TIMEOUT(linked().value("available").toBool(), patience);
        QCOMPARE(linked().value("title").toString(), QStringLiteral("Onboarding"));
        QCOMPARE(linked().value("screens").toInt(), 2);
        chat->requestProductNavigation("atlas");
        auto* panel = window.findChild<AtlasConversationPanel*>("conversationAtlasPanel");
        const auto rows = [panel] {
            return panel->findChildren<QWidget*>("conversationAtlasRow").size();
        };
        QTRY_COMPARE_WITH_TIMEOUT(rows(), 1, patience);
        screenshot(&window, "machine-atlas-conversation");

        // Opening one shows a copy of it, read only.
        window.findChild<QAction*>("newAtlasTabAction")->trigger();
        auto* tabs = window.findChild<QTabWidget*>("atlasWorkspaceTabs");
        QVERIFY(tabs != nullptr);
        auto* tab = qobject_cast<AtlasTab*>(tabs->currentWidget());
        QVERIFY(tab != nullptr);
        auto* grid = tab->findChild<QListWidget*>("atlasGrid");
        QTRY_COMPARE_WITH_TIMEOUT(grid->count(), 1, patience);
        screenshot(&window, "machine-atlas-library");
        QSignalSpy loaded(tab, &AtlasTab::loaded);
        QTest::mouseClick(grid->viewport(), Qt::LeftButton, Qt::NoModifier,
                          grid->visualItemRect(grid->item(0)).center());
        QTRY_VERIFY_WITH_TIMEOUT(!tab->atlasPath().isEmpty(), patience);
        const auto copy = MachineAtlasCopies::instance()->find(atlas.atlasId());
        QVERIFY(copy != nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(copy->status(), Status::Current, patience);
        QVERIFY(!copy->folder().startsWith(worktree));
        QCOMPARE(contents(copy->folder() + "/screens/home.html"), page("Home"));
        QVERIFY(!QFileInfo::exists(copy->folder() + "/screens/linked.txt"));
        QCOMPARE(copy->leftOut(), 1);
        const bool real = qEnvironmentVariableIsSet("FAIFOCODE_E2E_KETATLAS");
        if (real) {
            QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), patience);
        } else {
            const auto arguments = settings_.filePath("arguments");
            QTRY_VERIFY_WITH_TIMEOUT(contents(arguments).contains("--read-only"), patience);
            QVERIFY(contents(arguments).contains(copy->folder().toUtf8()));
            QVERIFY(!contents(arguments).contains(worktree.toUtf8()));
        }
        auto* notice = tab->findChild<QWidget*>("atlasCopyNotice");
        QVERIFY(notice != nullptr);
        const auto notices = [notice] {
            QStringList all;
            if (!notice->isHidden())
                for (const auto* label : notice->findChildren<QLabel*>())
                    all.append(label->text());
            return all.join(u'\n');
        };
        QTRY_VERIFY_WITH_TIMEOUT(notices().contains("Links and special files"), patience);
        QVERIFY(QFile::remove(bundle + "/screens/linked.txt"));
        QTRY_VERIFY_WITH_TIMEOUT(notice->isHidden(), patience);
        QVERIFY(copy->followed());
        screenshot(&window, "machine-atlas-open");

        // It follows edits on the machine: in place, by rename, and in a folder made later.
        const auto shows = [&copy](const QString& file, const QByteArray& bytes) {
            return QTest::qWaitFor([&] { return contents(copy->folder() + u'/' + file) == bytes; },
                                   patience);
        };
        QVERIFY(put(bundle + "/screens/home.html", page("Home, edited")));
        QVERIFY(shows("screens/home.html", page("Home, edited")));
        QVERIFY(put(bundle + "/screens/more/new.html", page("New")));
        QVERIFY(shows("screens/more/new.html", page("New")));
        QVERIFY(put(bundle + "/screens/more/new.html", page("Newer")));
        QVERIFY(shows("screens/more/new.html", page("Newer")));
        // The first file of a folder that was there, empty, when the Atlas was opened.
        QVERIFY(put(bundle + "/screens/later/first.html", page("First")));
        QVERIFY(shows("screens/later/first.html", page("First")));
        QVERIFY(put(bundle + "/next.json", manifest("Onboarding 2")));
        QCOMPARE(std::rename(qPrintable(bundle + "/next.json"), qPrintable(bundle + "/atlas.json")),
                 0);
        QTRY_COMPARE_WITH_TIMEOUT(copy->served().title, "Onboarding 2", patience);
        QTRY_COMPARE_WITH_TIMEOUT(index->atlases().value(0).title, "Onboarding 2", patience);
        if (real)
            screenshot(&window, "machine-atlas-followed");

        // The connection is lost: the copy stays, says so, and catches up afterwards.
        daemon.stop();
        QTRY_COMPARE_WITH_TIMEOUT(copy->status(), Status::Offline, patience);
        QTRY_VERIFY(notices().contains(name));
        screenshot(&window, "machine-atlas-offline");
        QVERIFY(put(bundle + "/screens/home.html", page("Edited while away")));
        QTest::qWait(500);
        QCOMPARE(contents(copy->folder() + "/screens/home.html"), page("Home, edited"));
        QCOMPARE(index->atlases().size(), 1);
        QVERIFY(daemon.start());
        QVERIFY(shows("screens/home.html", page("Edited while away")));
        QTRY_VERIFY_WITH_TIMEOUT(notice->isHidden(), patience);
        QTRY_COMPARE_WITH_TIMEOUT(linked().value("title").toString(),
                                  QStringLiteral("Onboarding 2"), patience);
        // And it follows again.
        QVERIFY(put(bundle + "/screens/home.html", page("Followed again")));
        QVERIFY(shows("screens/home.html", page("Followed again")));

        // A branch without the bundle, and back.
        git(worktree, {"add", "-A"});
        git(worktree, {"commit", "-q", "-m", "Edited"});
        git(worktree, {"checkout", "-q", "empty"});
        QVERIFY(!QFileInfo::exists(bundle));
        QTRY_COMPARE_WITH_TIMEOUT(copy->status(), Status::Gone, patience);
        QVERIFY(notices().contains("no longer"));
        QCOMPARE(contents(copy->folder() + "/screens/home.html"), page("Followed again"));
        git(worktree, {"checkout", "-q", "design"});
        QVERIFY(QFileInfo::exists(bundle));
        QTRY_COMPARE_WITH_TIMEOUT(copy->status(), Status::Current, patience);

        // Its source opens from the machine.
        window.findChild<QAction*>("spotlightAction")->trigger();
        QPointer<SpotlightDialog> quickOpen =
            window.window()->findChild<SpotlightDialog*>("spotlightDialog");
        QVERIFY(quickOpen != nullptr);
        emit quickOpen->entryActivated("file:" + bundle + "/screens/home.html");
        const auto source = [&window]() -> EditorWidget* {
            for (auto* editor : window.findChildren<EditorWidget*>())
                if (editor->document().filePath().endsWith("/screens/home.html"))
                    return editor;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(source() != nullptr, patience);
        QCOMPARE(source()->document().filePath(), bundle + "/screens/home.html");
        QVERIFY(source()->document().fileSystem() != nullptr);
        QCOMPARE(source()->document().fileSystem()->machineName(), name);
        if (quickOpen)
            quickOpen->close();

        // Another worktree of the machine has its own Atlases; the open one stays open.
        openConversation(window, other, "continue there");
        if (QTest::currentTestFailed())
            return;
        QTRY_COMPARE_WITH_TIMEOUT(index->workspaceRoot(), other, patience);
        QTRY_VERIFY_WITH_TIMEOUT(
            index->atlases().size() == 1 && index->atlases().first().title == "Billing", patience);
        QCOMPARE(tab->atlasPath(), bundle + "/atlas.json");
        QVERIFY(put(bundle + "/screens/home.html", page("From the other worktree")));
        QVERIFY(shows("screens/home.html", page("From the other worktree")));

        // More Atlases than one reply holds: the window says that some are missing.
        QVERIFY(!index->isPartial());
        const QByteArray description(2'000, 'd');
        for (int number = 0; number < 400; ++number)
            QVERIFY(put(other + QStringLiteral("/many/%1.ketatlas/atlas.json").arg(number),
                        R"({"version":1,"title":"Many","description":")" + description +
                            R"(","screens":[],"flows":[]})"));
        index->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(index->isPartial(), patience);
        QVERIFY(index->atlases().size() > 100 && index->atlases().size() < 401);

        // The machine got nothing but what this test wrote there.
        QCOMPARE(git(worktree, {"status", "--porcelain"}),
                 QByteArray("M design/app.ketatlas/screens/home.html"));
        // This Mac's window has none of it.
        QVERIFY(opened.mac->findChild<AtlasIndex*>()->atlases().isEmpty());
    }

    void theTrialRemovesOnlyWhatItMade_data() {
        QTest::addColumn<QString>("checkout");
        QTest::addColumn<QString>("atlas");
        QTest::newRow("plain") << "repo" << "app.ketatlas";
        QTest::newRow("shell characters") << "John's $(repo)" << "John's `app`.ketatlas";
    }
    void theTrialRemovesOnlyWhatItMade() {
#ifndef Q_OS_UNIX
        QSKIP("The trial's scripts are for a Unix shell.");
#else
        QFETCH(QString, checkout);
        QFETCH(QString, atlas);
        QTemporaryDir base;
        const QString worktree = base.filePath(checkout);
        const QString bundle = worktree + u'/' + atlas;
        const auto run = [](const QString& script) {
            return QProcess::execute("sh", {"-c", script}) == 0;
        };
        QVERIFY(put(bundle + "/atlas.json", manifest("App")));
        git(worktree, {"init", "-q", "-b", "main"});
        git(worktree, {"add", "."});
        git(worktree, {"commit", "-q", "-m", "App"});
        const auto state = [&] {
            return git(worktree, {"worktree", "list", "--porcelain"}) +
                   git(worktree, {"for-each-ref"}) +
                   git(worktree, {"status", "--porcelain", "-uall"});
        };

        // Someone else's note, worktree and branch have exactly these names.
        const QString theirs = bundle + "/trial-note-same.txt";
        const QString theirWorktree = worktree + "-atlas-trial-same";
        QVERIFY(put(theirs, "theirs"));
        git(worktree, {"worktree", "add", "-q", "-b", "atlas-trial-same", theirWorktree});
        QVERIFY(put(theirWorktree + "/unsaved.txt", "theirs"));
        auto before = state();
        {
            HostTrial trial(run, worktree, bundle, "same");
            QVERIFY(!trial.note("mine"));
            QVERIFY(!trial.addWorktree());
        }
        QCOMPARE(state(), before);
        QCOMPARE(contents(theirs), QByteArray("theirs"));
        QCOMPARE(contents(theirWorktree + "/unsaved.txt"), QByteArray("theirs"));

        // Only the branch is taken: the folder made for it goes, the branch stays.
        git(worktree, {"branch", "atlas-trial-branch"});
        before = state();
        {
            HostTrial trial(run, worktree, bundle, "branch");
            QVERIFY(!trial.addWorktree());
        }
        QCOMPARE(state(), before);
        QVERIFY(!QFileInfo::exists(worktree + "-atlas-trial-branch"));

        // With names of its own it leaves the checkout as it was.
        {
            HostTrial trial(run, worktree, bundle);
            QVERIFY(trial.note("one"));
            QVERIFY(trial.note("two"));
            QCOMPARE(contents(bundle + u'/' + trial.noteName()), QByteArray("two"));
            QVERIFY(trial.addWorktree());
            QVERIFY(put(trial.otherWorktree() + "/trial.ketatlas/atlas.json", manifest("Trial")));
            QVERIFY(state() != before);
        }
        QCOMPARE(state(), before);
        QCOMPARE(contents(theirs), QByteArray("theirs"));
#endif
    }

    // The same on a Linux host that is really elsewhere; skipped unless both are set:
    // FAIFOCODE_E2E_LINUX_SSH_CONFIG, an ssh_config whose host `fixture` reaches a running engine
    // and whose known_hosts has its key, and FAIFOCODE_E2E_LINUX_WORKTREE, a checkout there that
    // this test may commit to. Its largest bundle is opened.
    void aRealLinuxHostShowsItsLargestAtlas() {
        const auto config = qEnvironmentVariable("FAIFOCODE_E2E_LINUX_SSH_CONFIG");
        const auto worktree = qEnvironmentVariable("FAIFOCODE_E2E_LINUX_WORKTREE");
        if (config.isEmpty() || worktree.isEmpty())
            QSKIP("Name a Linux host to run this.");
        const auto onHost = [&config](const QString& script) {
            QProcess ssh;
            ssh.start("ssh", {"-F", config, "-T", "fixture", script});
            return ssh.waitForFinished(patience) && ssh.exitCode() == 0;
        };
        QTemporaryDir local;
        {
            SshMachineStore saved(local.filePath("machines.json"));
            QVERIFY(saved.add({"fixture", {}, 0}));
        }
        SshTunnel::Options options;
        options.knownHostsFile = local.filePath("known_hosts");
        options.sshArguments = {"-F", config};
        options.initialBackoffMilliseconds = 4'000; // Long enough to see the lost connection.
        OpenedMachine opened(
            local.filePath("machines.json"),
            [&options](const SshTarget& target) {
                return std::make_unique<SshTunnelLink>(target, options);
            },
            workspace_.path());
        opened.machines.model()->requestConnect(opened.machines.model()->machines().first().id);
        QTRY_VERIFY_WITH_TIMEOUT(opened.open(), patience);
        MainWindow& window = *opened.remote;
        openConversation(window, worktree);
        if (QTest::currentTestFailed())
            return;

        auto* index = window.findChild<AtlasIndex*>();
        QTRY_VERIFY_WITH_TIMEOUT(!index->atlases().isEmpty(), patience);
        AtlasDescriptor largest;
        for (const auto& atlas : index->atlases())
            if (atlas.size > largest.size)
                largest = atlas;
        QVERIFY(!QFileInfo::exists(largest.path)); // Not a path of this computer.
        window.findChild<QAction*>("newAtlasTabAction")->trigger();
        auto* tabs = window.findChild<QTabWidget*>("atlasWorkspaceTabs");
        auto* tab = qobject_cast<AtlasTab*>(tabs->currentWidget());
        QVERIFY(tab != nullptr);
        QSignalSpy loaded(tab, &AtlasTab::loaded);
        QElapsedTimer timer;
        timer.start();
        tab->openAtlas(largest);
        const auto copy = MachineAtlasCopies::instance()->find(largest.atlasId());
        QVERIFY(copy != nullptr);
        // An event loop, as in the app: QTest's waits sleep between looks at the events, and on a
        // real display each look takes only a few of them.
        QEventLoop copying;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &copying, [&] {
            if (copy->status() == Status::Current || timer.hasExpired(patience))
                copying.quit();
        });
        poll.start(50);
        copying.exec();
        QCOMPARE(copy->status(), Status::Current);
        qInfo() << "First copy:" << copy->files().size() << "files in" << timer.elapsed() << "ms";
        if (qEnvironmentVariableIsSet("FAIFOCODE_E2E_KETATLAS")) {
            QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), patience);
            qInfo() << "First view:" << timer.elapsed() << "ms";
        }

        HostTrial trial(onHost, worktree, largest.directory);
        const auto note = [&trial](const QByteArray& text) { return trial.note(text); };
        const auto shown = [&] { return contents(copy->folder() + u'/' + trial.noteName()); };
        const auto shows = [&shown](const QByteArray& text) {
            return QTest::qWaitFor([&] { return shown() == text; }, patience);
        };
        QVERIFY(note("one"));
        timer.start();
        QVERIFY(shows("one"));
        qInfo() << "An edit showed after" << timer.elapsed() << "ms";
        QVERIFY(note("two"));
        QVERIFY(shows("two"));

        // Only the tunnel's own ssh processes name this file.
        QCOMPARE(QProcess::execute("pkill", {"-f", options.knownHostsFile}), 0);
        QTRY_COMPARE_WITH_TIMEOUT(copy->status(), Status::Offline, patience);
        QCOMPARE(shown(), QByteArray("two"));
        QVERIFY(note("three"));
        QVERIFY(shows("three"));
        QTRY_COMPARE_WITH_TIMEOUT(copy->status(), Status::Current, patience);

        QVERIFY(trial.addWorktree());
        QVERIFY(onHost(QStringLiteral("mkdir %1 && printf %2 > %1/atlas.json")
                           .arg(quoted(trial.otherWorktree() + "/trial.ketatlas"),
                                R"('{"version":1,"title":"Trial","screens":[],"flows":[]}')")));
        // Named for this run: the host may still list the conversations of an earlier one.
        const auto run = QFileInfo(trial.otherWorktree()).fileName();
        openConversation(window, trial.otherWorktree(), "continue in " + run);
        if (QTest::currentTestFailed())
            return;
        const auto listed = [index] {
            for (const auto& atlas : index->atlases())
                if (atlas.title == "Trial")
                    return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(listed(), patience);
        QCOMPARE(tab->atlasPath(), largest.path);
        QVERIFY(note("four"));
        if (!copy->followed()) {
            // Too large to watch file by file, and Git reports only the checkout on screen: the
            // tab says so, and Refresh shows the change.
            auto* notice = tab->findChild<QWidget*>("atlasCopyNotice");
            QVERIFY(notice != nullptr && !notice->isHidden());
            QTest::qWait(3'000);
            QCOMPARE(shown(), QByteArray("three"));
            auto* refresh = notice->findChild<QAbstractButton*>();
            QVERIFY(refresh != nullptr);
            refresh->click();
        }
        QVERIFY(shows("four"));

        // Back in its worktree it catches up and follows again.
        QVERIFY(note("five"));
        openConversation(window, worktree, "continue after " + run);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(shows("five"));
        QTRY_VERIFY_WITH_TIMEOUT(copy->followed(), patience);
        QVERIFY(note("six"));
        QVERIFY(shows("six"));
    }

    void anOlderEngineIsNamed() {
        AtlasIndex index;
        index.setMachine("build box", [](const QString&, const AtlasIndex::Found& found) {
            found({}, "Update FaifoEngine on this machine.", false);
        });
        AtlasTab library(&index);
        library.resize(900, 600);
        library.show();
        index.setRoot("/srv/repo");
        auto* title = library.findChild<QLabel*>("atlasEmptyTitle");
        QTRY_COMPARE(title->text(), "The Atlases could not be read.");
        QCOMPARE(library.findChild<QLabel*>("atlasEmptyState")->text(),
                 "Update FaifoEngine on this machine.");
        QVERIFY(library.findChild<QWidget*>("atlasEmptyCreateButton")->isHidden());
        QVERIFY(library.findChild<QWidget*>("atlasRefreshButton") != nullptr);
    }
};

QTEST_MAIN(MachineAtlasEndToEndTest)
#include "MachineAtlasEndToEndTest.moc"

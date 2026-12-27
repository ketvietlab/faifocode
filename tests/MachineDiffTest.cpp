// The Git diff a machine's window waits for while its connection is lost (docs/git.md), against a
// stand-in for the machine's daemon.
#include "app/MainWindow.h"
#include "daemon/FakeSshLink.h"
#include "git/GitDiffView.h"
#include "git/GitService.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"
#include "ui/Theme.h"
#include "workspace/ActivityBar.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <memory>
#include <utility>

using namespace faifocode;

namespace {

constexpr auto otherCheckout = "/home/dev/app-fix";
constexpr auto notes = "/home/dev/app/notes.md";
constexpr auto plan = "/home/dev/app/plan.md";

QByteArray diffText(const QByteArray& added) {
    return "diff --git a/notes.md b/notes.md\n--- a/notes.md\n+++ b/notes.md\n"
           "@@ -1 +1 @@\n-before\n+" +
           added + "\n";
}

// A window of a machine with one changed file. Diffs wait until the test answers them.
struct OpenMachine {
    using Request = std::pair<QPointer<QLocalSocket>, QJsonObject>;

    QTemporaryDir directory;
    QString name{QStringLiteral("faifocode-diff-%1").arg(QCoreApplication::applicationPid())};
    remote::ssh::testing::FakeDaemon daemon{name};
    std::unique_ptr<remote::ssh::SshMachineStore> store;
    remote::ssh::testing::FakeLink* link{nullptr};
    std::unique_ptr<remote::ssh::SshMachineBackend> backend;
    ThemeManager theme{*qApp};
    std::unique_ptr<MainWindow> window;
    QList<Request> diffs;
    int diffsAsked{0};
    // Which Git command fails from now on, and with what.
    QString failing;
    QByteArray failure;

    static void reply(const Request& request, const int exitCode, const QByteArray& output,
                      const QByteArray& error = {}) {
        if (request.first)
            daemonAnswer(request, {{"ok", true},
                                   {"exit_code", exitCode},
                                   {"stdout_base64", QString::fromLatin1(output.toBase64())},
                                   {"stderr_base64", QString::fromLatin1(error.toBase64())}});
    }
    static void daemonAnswer(const Request& request, const QJsonObject& payload) {
        remote::ssh::testing::FakeDaemon::answer(request.first, request.second, payload);
    }

    bool git(QLocalSocket* socket, const QJsonObject& message) {
        if (message.value("message_type") != "git.run")
            return false;
        const QJsonObject payload = message.value("payload").toObject();
        const QByteArray path = payload.value("path").toString().toUtf8();
        QStringList arguments;
        for (const auto& argument : payload.value("arguments").toArray())
            arguments.append(argument.toString());
        const Request request{socket, message};
        const QString command =
            arguments.value(0) == "rev-parse" ? "rev-parse" : arguments.value(4);
        if (command == failing) {
            reply(request, 128, {}, failure);
        } else if (command == "rev-parse") {
            reply(request, 0, arguments.size() == 2 ? path + '\n' : path + '\n' + path + "/.git\n");
        } else if (command == "status") {
            const QByteArray hash(40, 'a');
            reply(request, 0,
                  "# branch.oid " + hash + '\0' + "# branch.head main" + '\0' +
                      "1 .M N... 100644 100644 100644 " + hash + ' ' + hash + " notes.md" + '\0');
        } else if (command == "diff" && arguments.last().endsWith("notes.md")) {
            ++diffsAsked;
            diffs.append(request);
        } else {
            reply(request, 0, {});
        }
        return true;
    }

    bool open() {
        daemon.features.append({QStringLiteral("fs/1"), QStringLiteral("git/1")});
        daemon.takes = [this](QLocalSocket* socket, const QJsonObject& message) {
            return git(socket, message);
        };
        const QByteArray content = "after\n";
        const auto digest = QString::fromLatin1(
            QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
        daemon.answers["fs.stat"] = {
            {"ok", true}, {"exists", true}, {"size", content.size()}, {"sha256", digest}};
        daemon.answers["fs.read"] = {{"ok", true},
                                     {"content_base64", QString::fromLatin1(content.toBase64())},
                                     {"sha256", digest}};
        const remote::ssh::SshTarget target{"devbox", "dev", 2222};
        store = std::make_unique<remote::ssh::SshMachineStore>(directory.filePath("machines.json"));
        if (!store->add(target))
            return false;
        auto fake = std::make_unique<remote::ssh::testing::FakeLink>(name);
        link = fake.get();
        backend =
            std::make_unique<remote::ssh::SshMachineBackend>(target, store.get(), std::move(fake));
        backend->connectToHost();
        if (!QTest::qWaitFor([this] { return ready(); }))
            return false;
        window = std::make_unique<MainWindow>(
            theme, WindowMachine{"fp-diff", "devbox", backend->daemonClient()});
        window->show();
        return QTest::qWaitFor([this] { return changedFiles() == 1; });
    }
    [[nodiscard]] bool ready() const {
        return backend->daemonClient() != nullptr && backend->daemonClient()->isReady();
    }
    [[nodiscard]] qsizetype changedFiles() const {
        return window->findChild<GitService*>()->snapshot().files.size();
    }
    void show(const ActivityBar::Mode mode) const {
        auto* bar = window->findChild<ActivityBar*>();
        bar->setMode(mode);
        emit bar->modeRequested(mode);
    }
    // As a click on the tab does; the file itself is not read again.
    void showTabOf(const QString& path) const {
        for (auto* tabs : window->findChildren<QTabWidget*>())
            for (int index = 0; index < tabs->count(); ++index)
                if (tabs->tabText(index) == QFileInfo(path).fileName())
                    tabs->setCurrentIndex(index);
    }
    [[nodiscard]] bool showsTabOf(const QString& path) const {
        const auto tabs = window->findChildren<QTabWidget*>();
        return std::any_of(tabs.cbegin(), tabs.cend(), [&path](const QTabWidget* each) {
            return each->isVisible() && each->currentIndex() >= 0 &&
                   each->tabText(each->currentIndex()) == QFileInfo(path).fileName();
        });
    }
    bool ask() {
        const int before = diffsAsked;
        window->openFileDiff(notes);
        return QTest::qWaitFor([&] { return diffsAsked == before + 1; });
    }
    bool lose() {
        diffs.clear();
        link->dropConnection();
        return QTest::qWaitFor([this] { return !ready(); });
    }
    bool comeBack() {
        link->open();
        return QTest::qWaitFor([this] { return ready(); });
    }
    [[nodiscard]] QString message() const { return window->statusBar()->currentMessage(); }
    [[nodiscard]] bool loading() const { return message().startsWith("Loading Git diff"); }
    [[nodiscard]] QList<GitDiffView*> views() const { return window->findChildren<GitDiffView*>(); }
};

} // namespace

class MachineDiffTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("conversation-worktrees.sqlite").toUtf8());
        // Never the engine this computer may be running.
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void itLoadsAgainOnTheScreenThatAsked_data() {
        QTest::addColumn<ActivityBar::Mode>("mode");
        QTest::newRow("Source Control") << ActivityBar::Mode::SourceControl;
        QTest::newRow("Agent Workspace") << ActivityBar::Mode::AgentWorkspace;
    }

    void itLoadsAgainOnTheScreenThatAsked() {
        QFETCH(ActivityBar::Mode, mode);
        OpenMachine machine;
        QVERIFY(machine.open());
        machine.show(mode);
        QVERIFY(machine.ask());
        QVERIFY(machine.loading());
        QVERIFY(machine.lose());
        QVERIFY2(machine.message().contains("devbox") && machine.message().contains("notes.md"),
                 qPrintable(machine.message()));
        QVERIFY(machine.comeBack());
        QTRY_COMPARE(machine.diffs.size(), 1);
        OpenMachine::reply(machine.diffs.takeFirst(), 0, diffText("after"));
        QTRY_COMPARE(machine.views().size(), 1);
        const auto* view = machine.views().constFirst();
        QCOMPARE(view->filePath(), QString(notes));
        QTRY_VERIFY(view->isVisible());
        const auto* details = machine.window->findChild<QWidget*>("agentDetailPane");
        QCOMPARE(details != nullptr && details->isAncestorOf(view),
                 mode == ActivityBar::Mode::AgentWorkspace);
        QVERIFY(!machine.loading());
        QTest::qWait(200);
        QCOMPARE(machine.diffsAsked, 2);
    }

    // Loading the diff may be what ends the connection, so it is not asked for without end.
    void aSecondLossIsReported() {
        OpenMachine machine;
        QVERIFY(machine.open());
        machine.show(ActivityBar::Mode::SourceControl);
        QVERIFY(machine.ask());
        QVERIFY(machine.lose() && machine.comeBack());
        QTRY_COMPARE(machine.diffsAsked, 2);
        QVERIFY(machine.lose());
        QVERIFY2(machine.message().startsWith("Unable to show Git diff"),
                 qPrintable(machine.message()));
        QVERIFY(machine.comeBack());
        QTRY_COMPARE(machine.changedFiles(), 1);
        QTest::qWait(200);
        QCOMPARE(machine.diffsAsked, 2);
        // The user may still ask, and starts afresh.
        QVERIFY(machine.ask());
        QVERIFY(machine.lose() && machine.comeBack());
        QTRY_COMPARE(machine.diffsAsked, 4);
    }

    void itIsForgottenOnceTheUserWentElsewhere_data() {
        QTest::addColumn<QString>("where");
        QTest::addColumn<bool>("beforeTheLoss");
        for (const char* where : {"tab", "screen", "checkout"}) {
            QTest::addRow("another %s, then the loss", where) << QString(where) << true;
            QTest::addRow("the loss, then another %s", where) << QString(where) << false;
        }
    }

    void itIsForgottenOnceTheUserWentElsewhere() {
        QFETCH(QString, where);
        QFETCH(bool, beforeTheLoss);
        OpenMachine machine;
        QVERIFY(machine.open());
        machine.show(ActivityBar::Mode::SourceControl);
        machine.window->openFile(plan);
        machine.window->openFile(notes);
        QVERIFY(machine.ask());
        const auto leave = [&] {
            if (where == "tab")
                machine.showTabOf(plan);
            else if (where == "screen")
                machine.show(ActivityBar::Mode::AgentWorkspace);
            else
                machine.window->setFileContextWorktree(otherCheckout);
        };
        if (beforeTheLoss)
            leave();
        QVERIFY(machine.lose());
        if (!beforeTheLoss)
            leave();
        QVERIFY(where != "tab" || machine.showsTabOf(plan));
        QVERIFY(machine.comeBack());
        QTRY_COMPARE(machine.changedFiles(), 1);
        QTest::qWait(300);
        QVERIFY(where != "tab" || machine.showsTabOf(plan));
        QCOMPARE(machine.diffsAsked, 1);
        QVERIFY(machine.views().isEmpty());
        QVERIFY2(!machine.loading() && !machine.message().contains("notes.md"),
                 qPrintable(machine.message()));
    }

    void aRepositoryThatCannotBeReadIsReported_data() {
        QTest::addColumn<QString>("command");
        QTest::addColumn<QByteArray>("error");
        QTest::addColumn<QString>("reported");
        QTest::addColumn<bool>("elsewhere");
        for (const bool elsewhere : {false, true}) {
            const char* where = elsewhere ? ", the user went elsewhere" : "";
            QTest::addRow("status fails%s", where)
                << "status" << QByteArray("fatal: index file corrupt") << "index file corrupt"
                << elsewhere;
            QTest::addRow("the repository is unreadable%s", where)
                << "rev-parse" << QByteArray("fatal: detected dubious ownership")
                << "dubious ownership" << elsewhere;
            QTest::addRow("the repository is gone%s", where)
                << "rev-parse"
                << QByteArray(
                       "fatal: not a git repository (or any of the parent directories): .git")
                << "no longer a Git repository" << elsewhere;
        }
    }

    void aRepositoryThatCannotBeReadIsReported() {
        QFETCH(QString, command);
        QFETCH(QByteArray, error);
        QFETCH(QString, reported);
        QFETCH(bool, elsewhere);
        OpenMachine machine;
        QVERIFY(machine.open());
        machine.show(ActivityBar::Mode::SourceControl);
        machine.window->openFile(plan);
        machine.window->openFile(notes);
        QVERIFY(machine.ask());
        QVERIFY(machine.lose());
        if (elsewhere)
            machine.showTabOf(plan);
        QVERIFY(!elsewhere || machine.showsTabOf(plan));
        QVERIFY(machine.message().contains("notes.md"));
        machine.failing = command;
        machine.failure = error;
        QStringList messages;
        connect(machine.window->statusBar(), &QStatusBar::messageChanged, this,
                [&messages](const QString& message) { messages.append(message); });
        QVERIFY(machine.comeBack());
        if (elsewhere) {
            // Git has answered once the promise to load the diff is taken back.
            QTRY_VERIFY2(!machine.message().contains("notes.md"), qPrintable(machine.message()));
            QTest::qWait(200);
            QVERIFY2(messages.filter("Git diff").isEmpty(), qPrintable(messages.join('\n')));
        } else {
            QTRY_VERIFY2(machine.message().startsWith("Unable to show Git diff") &&
                             machine.message().contains(reported),
                         qPrintable(machine.message()));
        }
        QCOMPARE(machine.diffsAsked, 1);
    }

    void aDiffAskedForWithoutAConnectionSaysSo() {
        OpenMachine machine;
        QVERIFY(machine.open());
        machine.show(ActivityBar::Mode::SourceControl);
        QVERIFY(machine.lose());
        machine.window->openFileDiff(notes);
        QVERIFY2(machine.message().contains("devbox is not connected"),
                 qPrintable(machine.message()));
    }

  private:
    QTemporaryDir settings_;
};

QTEST_MAIN(MachineDiffTest)
#include "MachineDiffTest.moc"

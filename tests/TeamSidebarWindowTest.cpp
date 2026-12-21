// T-89: in the real window, the + on a team folder in the sidebar opens Add a member. Against a
// scripted daemon on a private socket that offers teams/1, from the editor as well. Run with
// QT_QPA_PLATFORM=offscreen.
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"
#include "agent/AgentWorkspaceView.h"
#include "app/AgentWorktreeDialog.h"
#include "app/MainWindow.h"
#include "attention/AttentionBoard.h"
#include "attention/AttentionPage.h"
#include "teams/TeamPage.h"
#include "ui/Theme.h"
#include "workspace/SidebarRepositoryList.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

// Speaks the local framing protocol: a 4-byte big-endian length, then a JSON envelope.
class ScriptedDaemon final : public QObject {
  public:
    ScriptedDaemon(const QString& socketPath, QJsonObject teamList)
        : teamList_(std::move(teamList)) {
        QLocalServer::removeServer(socketPath);
        listening = server_.listen(socketPath);
        connect(&server_, &QLocalServer::newConnection, this, [this] {
            while (auto* socket = server_.nextPendingConnection())
                connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
        });
    }

    bool listening{false};
    QString removedRepository;
    int removals{0};
    // The commands it was sent.
    QStringList commands;
    // Closes every connection and takes no more, as an engine that stopped.
    void stop() {
        server_.close();
        for (auto* socket : buffers_.keys())
            socket->disconnectFromServer();
    }
    // The managed jobs of a session: in the list, and as the event that announces a change.
    void sendJobs(const QString& session, const QJsonArray& jobs) {
        ++cursor_;
        for (auto value : sessions) {
            auto row = value.toObject();
            if (row.value("session_id").toString() != session)
                continue;
            row.insert("background_tasks", jobs);
            row.insert("last_event_cursor", cursor_);
            value = row;
        }
        for (auto* socket : buffers_.keys())
            write(socket, {{"message_type", "session.event"},
                           {"session_id", session},
                           {"session_generation", 1},
                           {"cursor", cursor_},
                           {"payload", QJsonObject{{"event_type", "tasks.changed"},
                                                   {"data", QJsonObject{{"tasks", jobs}}}}}});
    }
    // Sessions listed to the desktop, and a repository only one of them runs in.
    QJsonArray sessions;
    QString otherRepository;

  private:
    void read(QLocalSocket* socket) {
        QByteArray& buffer = buffers_[socket];
        buffer.append(socket->readAll());
        while (buffer.size() >= 4) {
            const quint32 size = (quint32(uchar(buffer[0])) << 24U) |
                                 (quint32(uchar(buffer[1])) << 16U) |
                                 (quint32(uchar(buffer[2])) << 8U) | quint32(uchar(buffer[3]));
            if (buffer.size() < qsizetype(size) + 4)
                return;
            const QJsonObject envelope = QJsonDocument::fromJson(buffer.mid(4, size)).object();
            buffer.remove(0, qsizetype(size) + 4);
            const QString type = envelope.value("message_type").toString();
            commands.append(type);
            QJsonObject payload{{"ok", true}};
            if (type == "daemon.hello") {
                payload.insert("features", QJsonArray{"teams/1", "workspace.repository_remove/1"});
                payload.insert("capabilities", QJsonArray{"session.read"});
            } else if (type == "team.list")
                payload = teamList_;
            else if (type == "session.list")
                payload.insert("sessions", sessions);
            else if (type == "workspace.list" && !removedRepository.isEmpty())
                payload.insert("removed_repositories", QJsonArray{removedRepository});
            else if (type == "workspace.repository.preview") {
                payload = {
                    {"ok", true},
                    {"plan", "daemon-plan"},
                    {"conversation_count", 2},
                    {"team_count", 1},
                    {"remove_worktrees", QJsonArray{"/fixture/clean"}},
                    {"keep_worktrees", QJsonArray{QJsonObject{{"path", "/fixture/dirty"},
                                                              {"reason", "Untracked files"}}}}};
            } else if (type == "workspace.repository.remove" ||
                       type == "workspace.repository.restore") {
                const auto arguments = envelope.value("payload").toObject();
                const auto path = arguments.value("path").toString();
                if (type == "workspace.repository.remove" &&
                    arguments.value("plan") == "daemon-plan") {
                    removedRepository = path;
                    ++removals;
                    payload.insert("keep_worktrees",
                                   QJsonArray{QJsonObject{{"path", "/fixture/dirty"},
                                                          {"reason", "Untracked files"}}});
                    repositoryChanged(socket, path, true);
                } else if (type == "workspace.repository.restore" && path == removedRepository) {
                    removedRepository.clear();
                    repositoryChanged(socket, path, false);
                }
            }
            write(socket, {{"message_type", type + ".result"},
                           {"correlation_id", envelope.value("message_id")},
                           {"payload", payload}});
        }
    }
    static void repositoryChanged(QLocalSocket* socket, const QString& path, bool removed) {
        write(socket, {{"message_type", "workspace.repository.changed"},
                       {"payload", QJsonObject{{"path", path}, {"removed", removed}}}});
    }
    static void write(QLocalSocket* socket, const QJsonObject& envelope) {
        const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        const auto size = quint32(body.size());
        QByteArray frame(4, Qt::Uninitialized);
        frame[0] = char((size >> 24U) & 0xffU);
        frame[1] = char((size >> 16U) & 0xffU);
        frame[2] = char((size >> 8U) & 0xffU);
        frame[3] = char(size & 0xffU);
        socket->write(frame + body);
    }

    qint64 cursor_{0};
    QJsonObject teamList_;
    QLocalServer server_;
    QHash<QLocalSocket*, QByteArray> buffers_;
};

QJsonObject member(const QString& session, const QString& role, const QString& name) {
    return {{"session_id", session}, {"role", role}, {"name", name}};
}

QJsonObject team(const QString& repository) {
    return {{"id", "7"},
            {"name", "Shop"},
            {"repository", repository},
            {"members",
             QJsonArray{member("s-lead", "leader", "Lead"), member("s-dev1", "developer", "Dev 1"),
                        member("s-rev", "reviewer", "Review")}},
            {"revision", 1},
            {"decisions", QJsonArray{QJsonObject{{"id", "D-1"},
                                                 {"question", "Ship the new cart?"},
                                                 {"state", "open"},
                                                 {"raised_at", "2026-12-20T09:00:00.000Z"},
                                                 {"choices", QJsonArray{"Ship", "Hold"}}}}},
            {"open_decisions", 1}};
}

} // namespace

class TeamSidebarWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        faifo::Style::install(*qApp);
        faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    }

  private:
    template <typename Check> void withSidebarWindow(Check check, bool memberCheckout = false) {
        QTemporaryDir directory(QDir::tempPath() + QStringLiteral("/kpts-XXXXXX"));
        QVERIFY(directory.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
        const QStringList names{
            "FAIFOCODE_DAEMON_SOCKET",          "FAIFOCODE_DAEMON_STATE",
            "FAIFOCODE_DAEMON_TOKEN_FILE",      "FAIFOCODE_DISABLE_DAEMON_AUTOSTART",
            "FAIFOCODE_CONVERSATION_WORKTREES", "FAIFOCODE_DAEMON_EXECUTABLE"};
        QHash<QString, QByteArray> saved;
        for (const QString& name : names)
            saved.insert(name, qgetenv(name.toUtf8()));
        const auto restore = qScopeGuard([&] {
            for (const QString& name : names) {
                const QByteArray value = saved.value(name);
                value.isNull() ? qunsetenv(name.toUtf8()) : qputenv(name.toUtf8(), value);
            }
        });
        const QString socket = directory.filePath("d.sock");
        const QString token = directory.filePath("local.token");
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket.toUtf8());
        qputenv("FAIFOCODE_DAEMON_STATE", directory.filePath("journal.sqlite3").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        // Nothing is launched (autostart is off); a named executable makes the client connect.
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", QCoreApplication::applicationFilePath().toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                directory.filePath("worktrees.sqlite").toUtf8());
        QFile tokenFile(token);
        QVERIFY(tokenFile.open(QIODevice::WriteOnly));
        tokenFile.write(QByteArray(32, 't'));
        tokenFile.close();
        QVERIFY(tokenFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));

        const QString repository = directory.filePath("repo");
        QVERIFY(QDir().mkpath(repository));
        QCOMPARE(QProcess::execute("git", {"-C", repository, "init", "-q"}), 0);
        const QString canonical = QFileInfo(repository).canonicalFilePath();
        ScriptedDaemon daemon(socket, {{"ok", true}, {"teams", QJsonArray{team(canonical)}}});
        QVERIFY(daemon.listening);
        if (memberCheckout) {
            // Dev 1's conversation began in the team's repository; its task runs in a
            // checkout of another repository that nothing else in the sidebar names.
            const QString other = directory.filePath("other");
            QVERIFY(QDir().mkpath(other));
            QCOMPARE(QProcess::execute("git", {"-C", other, "init", "-q"}), 0);
            daemon.otherRepository = QFileInfo(other).canonicalFilePath();
            daemon.sessions = {QJsonObject{{"session_id", "s-dev1"},
                                           {"session_generation", 1},
                                           {"conversation_path", canonical},
                                           {"worktree_path", daemon.otherRepository},
                                           {"adapter", "codex"},
                                           {"state", "ready"},
                                           {"title", "Checkout task"},
                                           {"number", "1234"}}};
        }

        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(repository);
        window.resize(1280, 800);
        window.show();
        check(window, daemon, canonical);
    }

  private slots:
    void theSidebarPlusOpensAddMemberInTheWindow() {
        withSidebarWindow([](auto& window, auto&, const auto&) {
            // The editor, not the agent workspace: the sidebar lists the team before any
            // conversation view exists, and its + must still lead somewhere.
            QAbstractButton* add = nullptr;
            QTRY_VERIFY_WITH_TIMEOUT((add = window.template findChild<QAbstractButton*>(
                                          "productTeamFolderAdd")) != nullptr,
                                     10000);
            QVERIFY(add->isEnabled());
            QVERIFY(!faifocode::agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
            // Hovering the folder shows its +, as in the app.
            auto* branch = add->parentWidget();
            QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), branch->mapToGlobal(QPointF(4, 4)));
            QApplication::sendEvent(branch, &enter);
            QTRY_VERIFY(add->isVisible());
            auto* editor = window.template findChild<QWidget*>(QStringLiteral("editorSplit"));
            QVERIFY(editor && editor->isVisible());
            const int editorWidth = editor->width();
            add->click();
            QTRY_VERIFY(faifocode::agentDialogOpen(&window, QStringLiteral("addMemberDialog")));
            // Only the dialog opens: the agent pane stays closed and the editor keeps its width.
            QApplication::processEvents();
            auto* agent = window.template findChild<faifocode::AgentWorkspaceView*>();
            QVERIFY(agent == nullptr || !agent->isVisible());
            QVERIFY(editor->isVisible());
            QCOMPARE(editor->width(), editorWidth);
        });
    }

    // The team's decision is counted once, listed by its question and opened on the team page.
    // Listing and opening only read; an engine that stopped leaves the entry as last known.
    void attentionListsAndOpensATeamsDecision() {
        withSidebarWindow([](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                             const QString& repository) {
            using faifocode::attention::Board;
            auto& board = Board::instance();
            QTRY_COMPARE_WITH_TIMEOUT(board.total().needsReply, 1, 10000);
            QCOMPARE(board.repositoryCounts("local").value(repository).total(), 1);
            auto* item = window.findChild<QAbstractButton*>("sidebarAttention");
            QVERIFY(item);
            const auto facts = [&window] {
                return window.findChildren<QAbstractButton*>("attentionFact");
            };
            daemon.commands.clear();
            item->click();
            auto* page = window.findChild<faifocode::attention::Page*>();
            QVERIFY(page && page->isVisible());
            QVERIFY(item->isChecked());
            QCOMPARE(facts().size(), 1);
            QVERIFY(facts().first()->accessibleName().contains("Ship the new cart?"));
            if (const auto folder = qEnvironmentVariable("FAIFOCODE_ATTENTION_CAPTURE");
                !folder.isEmpty()) {
                QVERIFY(QDir().mkpath(folder));
                QTest::qWait(200);
                QVERIFY(window.grab().save(QDir(folder).filePath("window.png")));
            }
            facts().first()->click();
            QTRY_VERIFY(!window.findChild<faifocode::attention::Page*>());
            QVERIFY(!item->isChecked());
            auto* team = window.findChild<faifocode::TeamPage*>();
            QVERIFY(team && team->isVisible());
            QTRY_VERIFY(team->findChild<QWidget*>("teamDecision_D-1"));
            QTRY_VERIFY(
                team->findChild<QWidget*>("teamDecision_D-1")->isAncestorOf(window.focusWidget()));
            QCOMPARE(board.total().needsReply, 1);
            for (const QString& command : std::as_const(daemon.commands))
                QVERIFY2(!command.contains("answer") && !command.startsWith("turn.") &&
                             !command.contains("update") && !command.contains("message"),
                         qPrintable(command));

            daemon.stop();
            QTRY_VERIFY_WITH_TIMEOUT(!board.isOnline("local"), 10000);
            QCOMPARE(board.total().needsReply, 1);
        });
        // The window that reported them is gone.
        QCOMPARE(faifocode::attention::Board::instance().total().total(), 0);
    }

    // A failed job of a conversation that is not open: its fact opens the conversation and keeps
    // that job's log open. Another job's later success leaves it, its own replacement clears it.
    void attentionOpensAFailedJobsLog() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                using faifocode::attention::Board;
                auto& board = Board::instance();
                const auto job = [&daemon](const QString& id, const QString& title,
                                           const QString& state, const qint64 later) {
                    const qint64 at = QDateTime::currentMSecsSinceEpoch() + later;
                    return QJsonObject{{"task_id", id},
                                       {"schema_version", 1},
                                       {"revision", 1},
                                       {"kind", "process"},
                                       {"title", title},
                                       {"state", state},
                                       {"created_at", at},
                                       {"ended_at", at + 1},
                                       {"exit_code", state == "failed" ? 2 : 0},
                                       {"execution", QJsonObject{{"cwd", daemon.otherRepository}}}};
                };
                const auto jobs = [&board] {
                    QStringList ids;
                    for (const auto& entry : board.entries())
                        for (const auto& fact : entry.facts)
                            if (fact.kind == faifocode::attention::Kind::Job)
                                ids.append(fact.reference);
                    return ids;
                };
                const auto failed = job("job-1", "Run tests", "failed", 0);
                QTRY_VERIFY_WITH_TIMEOUT(board.isOnline("local"), 10000);
                daemon.sendJobs("s-dev1", {failed});
                QTRY_COMPARE_WITH_TIMEOUT(jobs(), QStringList{"job-1"}, 10000);
                window.findChild<QAbstractButton*>("sidebarAttention")->click();
                QAbstractButton* fact = nullptr;
                for (auto* button : window.findChildren<QAbstractButton*>("attentionFact"))
                    if (button->property("factId").toString() == "job/job-1")
                        fact = button;
                QVERIFY(fact);
                daemon.commands.clear();
                fact->click();
                auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
                QTRY_VERIFY(agent && agent->isVisible());
                QTRY_VERIFY(daemon.commands.contains("session.task.output"));
                // The conversation finishes loading behind it.
                QTest::qWait(500);
                QCOMPARE(agent->property("backgroundTaskOutput").toMap().value("taskId").toString(),
                         QStringLiteral("job-1"));
                QVERIFY(!daemon.commands.contains("session.start_turn"));

                daemon.sendJobs("s-dev1", {failed, job("job-2", "Build", "completed", 10)});
                QTest::qWait(300);
                QCOMPARE(jobs(), QStringList{"job-1"});
                daemon.sendJobs("s-dev1", {failed, job("job-3", "Run tests", "completed", 20)});
                QTRY_COMPARE(jobs(), QStringList{});
            },
            true);
    }

    // Selecting a team member whose task runs in a checkout of another repository highlights
    // the member under its team. That repository gets no group of its own: it appeared on
    // every selection of the member and vanished on the next, shifting the whole sidebar.
    void aMemberTaskCheckoutAddsNoRepositoryGroup() {
        withSidebarWindow(
            [](faifocode::MainWindow& window, ScriptedDaemon& daemon, const QString&) {
                auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
                QVERIFY(list);
                const auto row = [&]() -> QAbstractButton* {
                    for (auto* button : list->findChildren<QAbstractButton*>(
                             QStringLiteral("productConversationButton")))
                        if (button->property("conversationId").toString() == "s-dev1")
                            return button;
                    return nullptr;
                };
                const auto otherGroups = [&] {
                    int count = 0;
                    for (auto* group :
                         list->findChildren<QWidget*>(QStringLiteral("productRepositoryGroup")))
                        if (group->property("repositoryPath").toString() == daemon.otherRepository)
                            ++count;
                    return count;
                };
                QTRY_VERIFY_WITH_TIMEOUT(row() != nullptr, 10000);
                QCOMPARE(otherGroups(), 0);
                row()->click();
                QTRY_VERIFY_WITH_TIMEOUT(row() && row()->property("selectedConversation").toBool(),
                                         10000);
                // Let the selection's refreshes settle before reading the groups.
                QTest::qWait(300);
                QCOMPARE(otherGroups(), 0);
            },
            true);
    }

    void repositoryRemovalConfirmsDaemonPlanAndRefreshesTheSidebar() {
        withSidebarWindow([](faifocode::MainWindow& window, ScriptedDaemon& daemon,
                             const QString& repository) {
            auto* list = window.findChild<faifocode::SidebarRepositoryList*>();
            QVERIFY(list);
            std::unique_ptr<QMenu> menu;
            QAction* remove = nullptr;
            const auto menuAction = [&] {
                menu.reset(list->createRepositoryMenu(repository, &window));
                remove =
                    menu ? menu->findChild<QAction*>("productRepositoryRemoveAction") : nullptr;
                return remove != nullptr;
            };
            QTRY_VERIFY(menuAction());
            remove->trigger();
            faifo::Dialog* dialog = nullptr;
            QTRY_VERIFY((dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog")) &&
                        dialog->isOpen());
            auto* details = dialog->findChild<QLabel*>("repositoryRemovalDetails");
            QVERIFY(details);
            QVERIFY(details->text().contains("2 conversation(s) and 1 team(s)"));
            QVERIFY(details->text().contains("/fixture/clean"));
            QVERIFY(details->text().contains("/fixture/dirty"));
            QVERIFY(details->text().contains("Untracked files"));
            auto* cancel = dialog->findChild<faifo::Button*>("repositoryRemovalCancel");
            QVERIFY(cancel);
            QTRY_COMPARE(window.focusWidget(), cancel);
            auto* confirm = dialog->findChild<faifo::Button*>("repositoryRemovalConfirm");
            QVERIFY(confirm);
            QCOMPARE(confirm->variant(), faifo::ButtonVariant::Danger);
            cancel->click();
            QTRY_VERIFY(!window.findChild<faifo::Dialog*>("repositoryRemovalDialog"));
            QCOMPARE(daemon.removals, 0);
            QVERIFY(menuAction());
            remove->trigger();
            QTRY_VERIFY((dialog = window.findChild<faifo::Dialog*>("repositoryRemovalDialog")) &&
                        dialog->isOpen());
            dialog->findChild<faifo::Button*>("repositoryRemovalConfirm")->click();
            QTRY_COMPARE(daemon.removals, 1);
            QTRY_VERIFY(!menuAction());
            window.openFolder(repository);
            QTRY_VERIFY(menuAction());
        });
    }
};

QTEST_MAIN(TeamSidebarWindowTest)
#include "TeamSidebarWindowTest.moc"
